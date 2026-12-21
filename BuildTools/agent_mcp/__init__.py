"""Engine-owned MCP stdio gateway to applications that run the FOnline agent interface.

Run ``python Engine/BuildTools/agent_mcp --help``. The gateway turns the tools an application registers
into MCP tools, adds endpoint, operation, event, resource and launch tools, and loads project modules
through ``--project-module``; see Docs/en/how-to/project/agent-mcp.md. It is a development and operations
tool and is never part of a shipped game.
"""

GATEWAY_VERSION = "1.0.0"
