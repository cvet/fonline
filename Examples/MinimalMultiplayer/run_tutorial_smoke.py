#!/usr/bin/env python3

from __future__ import annotations

import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parent
BUILDTOOLS_ROOT = ROOT.parents[1] / "BuildTools"
if not BUILDTOOLS_ROOT.is_dir():
    BUILDTOOLS_ROOT = ROOT / "Engine" / "BuildTools"
if not BUILDTOOLS_ROOT.is_dir():
    raise RuntimeError("unable to locate Engine BuildTools")
sys.path.insert(0, str(BUILDTOOLS_ROOT))

import gameplay_test_runner  # noqa: E402
import docs_metadata  # noqa: E402
import secure_channel_key  # noqa: E402


# Throwaway local secure-channel identity that the config reads beside itself; never a production key
CHANNEL_SECRET = Path("Workspace/TutorialChannel.key")
CHANNEL_PUBLIC = Path("Workspace/TutorialChannel.pub")


REQUIRED_REMOTE_CALL_IDS = {
    "script.remote-call.server.EnterWorld",
    "script.remote-call.server.CollectSupply",
    "script.remote-call.server.FinishSmoke",
    "script.remote-call.client.WorldReady",
    "script.remote-call.client.SupplyCollected",
    "script.remote-call.client.SmokeComplete",
}


def decode_metadata(data: bytes) -> dict[str, list[list[str]]]:
    return docs_metadata.decode_metadata(data)


def remote_call_arguments_are_well_formed(entry: list[str]) -> bool:
    # Each argument is type, nullability, name, the count of its limits and a selector/value pair per limit
    index = 3
    while index < len(entry):
        if len(entry) - index < 4 or not (entry[index + 3].isdigit() and entry[index + 3].isascii()):
            return False
        index += 4 + int(entry[index + 3]) * 2
        if index > len(entry):
            return False
    return True


def verify_metadata(metadata_paths: list[Path]) -> bool:
    calls: dict[str, list[tuple[str, tuple[str, ...]]]] = {}
    property_sides: set[str] = set()
    try:
        for path in metadata_paths:
            sections = decode_metadata(path.read_bytes())
            target_entries = sections.get("Target")
            if target_entries not in ([["Server"]], [["Client"]]):
                raise ValueError(f"metadata has no unambiguous Server/Client target: {path}")
            metadata_side = target_entries[0][0].lower()
            for entry in sections.get("RemoteCall", []):
                if len(entry) < 3 or entry[2] not in {"In", "Out"} or not remote_call_arguments_are_well_formed(entry):
                    raise ValueError(f"malformed RemoteCall entry: {path}")
                target = metadata_side if entry[2] == "In" else ("client" if metadata_side == "server" else "server")
                call_id = f"script.remote-call.{target}.{entry[0]}"
                contract = (target, entry[0], entry[1], *entry[3:])
                calls.setdefault(call_id, []).append((metadata_side, contract))
            if any("SuppliesCollected" in entry for entry in sections.get("Property", [])):
                property_sides.add(metadata_side)
    except (OSError, UnicodeDecodeError, ValueError) as error:
        print(f"[tutorial-smoke] unable to verify baked metadata: {error}", file=sys.stderr)
        return False

    invalid_ids = []
    for call_id in sorted(REQUIRED_REMOTE_CALL_IDS):
        evidence = calls.get(call_id, [])
        sides = {side for side, _ in evidence}
        contracts = {contract for _, contract in evidence}
        if sides != {"server", "client"} or len(evidence) != 2 or len(contracts) != 1:
            invalid_ids.append(call_id)
    if invalid_ids:
        print(f"[tutorial-smoke] missing or inconsistent remote calls: {', '.join(invalid_ids)}", file=sys.stderr)
        return False
    if property_sides != {"server", "client"}:
        print("[tutorial-smoke] SuppliesCollected property is not present on both metadata sides", file=sys.stderr)
        return False

    print("[tutorial-smoke] remote calls and replicated persistent property verified")
    return True


def main() -> int:
    if len(sys.argv) != 6:
        print(
            "usage: run_tutorial_smoke.py <server-executable> <client-executable> <main-config> "
            "<server-metadata> <client-metadata>",
            file=sys.stderr,
        )
        return 2

    server = Path(sys.argv[1]).resolve()
    client = Path(sys.argv[2]).resolve()
    config = Path(sys.argv[3]).resolve()
    metadata_paths = [Path(value).resolve() for value in sys.argv[4:]]

    if not verify_metadata(metadata_paths):
        return 1

    secure_channel_key.ensure_key_pair(config.parent / CHANNEL_SECRET, config.parent / CHANNEL_PUBLIC)
    return gameplay_test_runner.main(
        [
            "--manifest",
            str(ROOT / "tutorial-smoke.json"),
            "--value",
            f"server={server}",
            "--value",
            f"client={client}",
            "--value",
            f"config={config}",
            "--report",
            str(ROOT / "Workspace/tutorial-smoke-report.json"),
        ]
    )


if __name__ == "__main__":
    raise SystemExit(main())
