"""Run reports of batch applications: the JSON lines an application writes to Agent.ReportFile."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

REPORT_MAX_BYTES = 64 * 1024 * 1024
DEFAULT_EVENT_LIMIT = 200
MAX_EVENT_LIMIT = 2000


class ReportError(ValueError):
    pass


def read_run_report(path: Path, topics: list[str] | None = None, limit: int = DEFAULT_EVENT_LIMIT) -> dict[str, Any]:
    """Summarize a run report: header, result, diagnostics and the newest events, optionally of some topics only.

    A report without a result line belongs to a run that is still going or a process that ended abnormally.
    """
    if not path.is_file():
        return {"path": str(path), "exists": False}

    size = path.stat().st_size

    if size > REPORT_MAX_BYTES:
        raise ReportError(f"run report is larger than {REPORT_MAX_BYTES} bytes: {path}")

    header: dict[str, Any] | None = None
    result: dict[str, Any] | None = None
    events: list[dict[str, Any]] = []
    diagnostics: list[dict[str, Any]] = []
    topic_counts: dict[str, int] = {}
    malformed = 0

    with path.open("r", encoding="utf-8", errors="replace") as stream:
        for raw in stream:
            line = raw.strip()

            if not line:
                continue

            try:
                record = json.loads(line)
            except json.JSONDecodeError:
                # Only the last line can be cut short by a process that died while writing it
                malformed += 1
                continue

            kind = record.get("type") if isinstance(record, dict) else None

            if kind == "report":
                header = record
            elif kind == "result":
                result = record
            elif kind == "event":
                topic = str(record.get("topic", ""))
                topic_counts[topic] = topic_counts.get(topic, 0) + 1

                if topic == "diagnostic" and isinstance(record.get("data"), dict):
                    diagnostics.append(record["data"])

                if not topics or topic in topics:
                    events.append(record)
            else:
                malformed += 1

    if header is None:
        raise ReportError(f"file is not an agent run report: {path}")

    limit = max(0, min(int(limit), MAX_EVENT_LIMIT))
    dropped = max(len(events) - limit, 0)

    return {
        "path": str(path),
        "exists": True,
        "app": header.get("app", {}),
        "protocolVersion": header.get("protocolVersion"),
        "startedAt": header.get("startedAt"),
        "complete": result is not None,
        "result": result,
        "topicCounts": topic_counts,
        "diagnostics": diagnostics[:limit],
        "events": events[dropped:],
        "eventsOmitted": dropped,
        "malformedLines": malformed,
    }
