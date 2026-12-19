"""Per-request control of an MCP call: cancellation, deadline and progress notifications."""

from __future__ import annotations

import threading
import time
from typing import Any, Callable

from agent_mcp.registry import ToolFailure


JSONRPC_VERSION = "2.0"
REQUEST_CANCELLED = -32800

Notify = Callable[[dict[str, Any]], None]


class CallCancelled(Exception):
    """The MCP client cancelled the request; the gateway sends no response for it."""


class DeadlineExceeded(ToolFailure):
    """The call deadline passed; reported as a tool result with isError set."""


class CallControl:
    """Cancellation, deadline and progress token of one MCP request.

    The dispatcher thread cancels; the executing thread observes the flag, waits on the event and reports
    progress. Every member is safe to use from both.
    """

    def __init__(
        self,
        *,
        request_id: Any = None,
        method: str = "",
        progress_token: str | int | None = None,
        timeout_ms: int | None = None,
        notify: Notify | None = None,
    ) -> None:
        self.request_id = request_id
        self.method = method
        self.progress_token = progress_token
        self.cancel_event = threading.Event()
        self.cancel_reason = ""
        self._notify = notify
        self._lock = threading.Lock()
        self._deadline: float | None = None if timeout_ms is None else time.monotonic() + max(int(timeout_ms), 0) / 1000.0
        self._last_progress: float | None = None

    # Cancellation and deadline

    @property
    def cancelled(self) -> bool:
        return self.cancel_event.is_set()

    @property
    def deadline(self) -> float | None:
        """time.monotonic() value at which the call expires, or None without a deadline."""
        with self._lock:
            return self._deadline

    @property
    def expired(self) -> bool:
        deadline = self.deadline
        return deadline is not None and time.monotonic() >= deadline

    def remaining_seconds(self) -> float | None:
        deadline = self.deadline
        return None if deadline is None else max(deadline - time.monotonic(), 0.0)

    def limit_deadline(self, timeout_ms: int) -> None:
        """Bring the deadline forward to timeout_ms from now; a later deadline never replaces an earlier one."""
        candidate = time.monotonic() + max(int(timeout_ms), 0) / 1000.0

        with self._lock:
            if self._deadline is None or candidate < self._deadline:
                self._deadline = candidate

    def cancel(self, reason: str = "") -> None:
        self.cancel_reason = reason
        self.cancel_event.set()

    def raise_if_stopped(self) -> None:
        """CallCancelled after a cancellation, DeadlineExceeded after the deadline; otherwise nothing."""
        if self.cancelled:
            raise CallCancelled(self.cancel_reason or "request cancelled")

        if self.expired:
            raise DeadlineExceeded("call deadline exceeded")

    def wait(self, seconds: float) -> bool:
        """Sleep up to seconds, never past the deadline; True when the call was cancelled meanwhile."""
        remaining = self.remaining_seconds()
        return self.cancel_event.wait(max(seconds if remaining is None else min(seconds, remaining), 0.0))

    # Progress

    def report_progress(self, progress: float, total: float | None = None, message: str | None = None) -> bool:
        """Send notifications/progress when the request carries a progress token; returns whether it was sent.

        MCP requires progress to increase with every notification, so a value that does not exceed the last sent
        one is dropped.
        """
        if self.progress_token is None or self._notify is None or self.cancelled:
            return False

        value = float(progress)

        with self._lock:
            if self._last_progress is not None and value <= self._last_progress:
                return False

            self._last_progress = value

        params: dict[str, Any] = {"progressToken": self.progress_token, "progress": value}

        if total is not None:
            params["total"] = float(total)

        if message:
            params["message"] = str(message)

        self._notify({"jsonrpc": JSONRPC_VERSION, "method": "notifications/progress", "params": params})
        return True


def progress_token_of(params: dict[str, Any]) -> str | int | None:
    meta = params.get("_meta")
    token = meta.get("progressToken") if isinstance(meta, dict) else None

    if isinstance(token, bool) or not isinstance(token, (str, int)):
        return None

    return token
