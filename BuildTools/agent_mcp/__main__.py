import sys
from pathlib import Path

BUILD_TOOLS = Path(__file__).resolve().parents[1]

# Run as a directory, the package directory itself would shadow top-level imports with its own modules
if Path(sys.path[0] or ".").resolve() == Path(__file__).resolve().parent:
    sys.path.pop(0)

if str(BUILD_TOOLS) not in sys.path:
    sys.path.insert(0, str(BUILD_TOOLS))

from agent_mcp.cli import main  # noqa: E402

if __name__ == "__main__":
    raise SystemExit(main())
