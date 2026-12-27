---
layout: default
title: First Automated Test
locale: en
document_id: first-test-tutorial
permalink: /Docs/en/tutorials/first-test.html
---

# First Automated Test

Make the server reject a missing item prototype and see the failure in the
test report. Use the same [Minimal Multiplayer](../../../Examples/MinimalMultiplayer/README.md)
project as in [First Content Change](first-content.md). An unmodified copy
also works. Complete [client setup](first-client.md#prerequisites) and
stop any manual client and server first.

## Test layers

`RunTutorialChecks` builds the programs and forces a bake before these checks.

| Step | Evidence | Limit |
|---|---|---|
| `run_tutorial_smoke.py` | Compares the six required remote calls across server and client metadata, including argument contracts. Finds `SuppliesCollected` in both property tables. | No check of the synchronization or persistence flags, or of `TutorialAccount`. |
| `content-test` | `TutorialContentTest` starts a server with networking disabled. `RunContentTest()` checks prototypes, the map size and work hex, then spawns and counts a guide and supply. | No client connects or resolves a translated name. |
| `server-client-interaction` | Under `TutorialSmoke` a headless client connects, enters the map, looks up the English name and requests a supply. Both processes report count 1 and complete the shutdown exchange. | The client observes a remote reply. Test property replication and the visible interface separately. |

## Run all layers

From the example root, run `py -3 validate.py` on Windows or
`python3 validate.py` on Linux. The equivalent preset commands are below.
Use the pair for your host.

```powershell
cmake --preset windows
cmake --build --preset windows-check
```

```bash
cmake --preset linux
cmake --build --preset linux-check
```

Check the exit code and the fresh `Workspace/tutorial-smoke-report.json`.
A metadata error stops the wrapper **before** the scenario runner writes a
report. An old JSON file may still describe a previous run.

## Add one content invariant

Append a separate section to
[`Content/StarterContent.fopro`](../../../Examples/MinimalMultiplayer/Content/StarterContent.fopro).

```ini
[ProtoItem]
$Name = TutorialBeacon
$Text engl = "Beacon"
$Text russ = "Маяк"
```

In [`Scripts/Tutorial.fos`](../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos),
add a constant beside `SupplyPid` in the `Tutorial` namespace.

```angelscript
const hstring BeaconPid = "TutorialBeacon".hstr();
```

Inside the existing server function `RunContentTest()`, insert one line
just after the `Game.CheckProtoItem(SupplyPid)` assertion. Keep all existing
checks, the success marker and the shutdown request.

```angelscript
verify(Game.CheckProtoItem(BeaconPid), "Tutorial beacon prototype is missing");
```

1. Run the validator. Expect `tutorial_content_test_passed` and `passed=2 failed=0`.
2. Change **only** the string literal in `BeaconPid` to `"TutorialBeaconMissing"`.
   Rerun and look for the assertion message, a failed `content-test` and a
   nonzero exit. The runner still attempts `server-client-interaction` after
   a failed scenario. Its success cannot rescue the suite.
3. Restore `"TutorialBeacon"` and run again. Require both scenarios to pass.
   The new assertion checks prototype availability. Spawning or displaying
   the beacon would need additional checks.

## Marker and timeout policy

[`tutorial-smoke.json`](../../../Examples/MinimalMultiplayer/tutorial-smoke.json)
allows 60 seconds per scenario. The interaction waits up to 20 seconds for
`tutorial_server_started` within that deadline before launching the client.
The runner checks each process's exit code and searches its output for
required and forbidden substrings without checking their order. Emit
distinct markers after verifying state. Use script assertions for exact
values, since `count=1` also matches `count=10`.

## Persistence scope

`SuppliesCollected` is a `PublicSync Persistent` critter property.
`TutorialAccount` is a server-only `Persistent` player property.
To exercise replication, observe the controlled critter's property on the
client after the server changes it, independently of `SupplyCollected(count)`.

To test [restart durability](../how-to/mechanics/persistent-state.md),
change both storage and world setup. This example uses `Server.DbStorage = Memory`.
Every `EnterWorld` creates a new login record and a fresh critter in a
temporary location. The `true` in `Game.CreateCritter(PlayerPid, true)` marks
the critter for player control. A `Persistent` property needs a persistent entity.

1. Choose durable test storage. With the new critter on its map, promote the
   location with `location.MakePersistent(true)`. Check `playerCritter.IsPersistent()`.
2. Collect a supply, record the critter ID and count, then shut down normally.
3. Restart on the same storage. Find that critter in the restored world and
   check its count before running any code that creates a replacement.

## Recovery

- **Metadata error** — inspect both files from one bake and compare call
  declarations before debugging the connection.
- **Scenario failure** — read `reasons`, `missing_markers` and `forbidden_markers`
  in that scenario's report alongside the labelled console output.
- **Map never loads** — trace `EnterWorld` and `SwitchCritter` on the server
  before changing timeouts.

See [Gameplay and Integration Testing](../how-to/testing/gameplay-and-integration.md)
for runner and cleanup rules, or [Testing](../contributing/testing/index.md)
for native Catch2 coverage.
