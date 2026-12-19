"""Input-schema fragments shared by gateway and project tools."""

from __future__ import annotations

from typing import Any

from agent_client import MAX_WAIT_MS as HOST_MAX_WAIT_MS
from agent_mcp.session import MAX_EVENT_PAGE, MAX_POLL_INTERVAL_MS, MAX_WAIT_MS


def endpoint_property() -> dict[str, Any]:
    return {
        "endpointId": {
            "type": "string",
            "minLength": 1,
            "description": "Registered endpoint id from launch, discover, connect or endpoints; default is the selected or only endpoint.",
        }
    }


def call_properties() -> dict[str, Any]:
    return {
        "reason": {"type": "string", "maxLength": 1024, "description": "Recorded in the audit; operate tools require it."},
        "dryRun": {"type": "boolean", "description": "Ask a tool that supports it to only report what it would do."},
        **wait_properties(),
    }


def wait_properties() -> dict[str, Any]:
    """The two ways a tool call waits for its operation; a call passes at most one of them."""
    return {
        "waitMs": {
            "type": "integer",
            "minimum": 0,
            "maximum": HOST_MAX_WAIT_MS,
            "description": "Wait for a terminal status; default 10000. A running operation is returned as is.",
        },
        "timeoutMs": {
            "type": "integer",
            "minimum": 0,
            "maximum": MAX_WAIT_MS,
            "description": "Wait up to this long for a terminal status, forwarding progress; a running operation is returned with timedOut.",
        },
    }


def event_properties() -> dict[str, Any]:
    return {
        "limit": {"type": "integer", "minimum": 1, "maximum": MAX_EVENT_PAGE, "description": "Events per page; default 100."},
        "topics": {
            "type": "array",
            "items": {"type": "string", "minLength": 1, "maxLength": 128},
            "maxItems": 32,
            "description": "Topic filters; each matches the topic and its dotted children, for example operation.",
        },
        "waitMs": {
            "type": "integer",
            "minimum": 0,
            "maximum": HOST_MAX_WAIT_MS,
            "description": "Long-poll until a matching event arrives; default 0 returns at once.",
        },
    }


def readiness_properties() -> dict[str, Any]:
    return {
        "timeoutMs": {"type": "integer", "minimum": 0, "maximum": MAX_WAIT_MS, "description": "Readiness wait limit; default 60000."},
        "pollIntervalMs": {"type": "integer", "minimum": 0, "maximum": MAX_POLL_INTERVAL_MS},
        "requireFields": {
            "type": "array",
            "items": {"type": "string", "minLength": 1},
            "description": "Fields that must be truthy in the readiness document; replaces the project's default fields.",
        },
    }
