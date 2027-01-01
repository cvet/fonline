---
layout: default
title: First Content Change
locale: en
document_id: first-content-tutorial
permalink: /Docs/en/tutorials/first-content.html
---

# First Content Change

Rename an item in two languages without changing its identity or the
server script. Start with a passing [First Playable Client](first-client.md)
and stop both manual processes. Paths below are relative to the
[Minimal Multiplayer](../../../Examples/MinimalMultiplayer/README.md) project.

## Locate the owning sources

Trace the displayed name backwards from the panel.

| Stop | What to look for |
|---|---|
| [`Scripts/Tutorial.fos`](../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos) | The server sends `SupplyPid` in `WorldReady`. The client calls `Game.GetText` with the `Items` pack and that ID. |
| [`FOnlineMinimalMultiplayer.fomain`](../../../Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain) | `Baking.ProtoTextPacks` maps `Item:Items`. `Baking.ClientTextCollections = Items` makes the collection available to the client. The `Texts` pack runs `ProtoText` over `Content` and `Maps`. |
| [`Content/StarterContent.fopro`](../../../Examples/MinimalMultiplayer/Content/StarterContent.fopro) | The `TutorialSupply` prototype owns both names. The `Protos` pack reads the same file for the item definition. |

[`Maps/TutorialMap.fomap`](../../../Examples/MinimalMultiplayer/Maps/TutorialMap.fomap)
defines the map, size and work hex. `EnterWorld` and `RunContentTest` each
spawn their own supply. Adding an item to the map file as well would change
the number of items. No map or config edit is needed here.

## Rename the tutorial item

Keep `$Name` unchanged. Replace the two `$Text` values in the existing
`TutorialSupply` section so it reads as follows.

```ini
[ProtoItem]
$Name = TutorialSupply
$Text engl = "Emergency cache"
$Text russ = "Аварийный контейнер"
```

`Baking.BakeLanguages = engl russ` uses English as the normalization base.
The strings `engl` and `russ` are this project's language identifiers.
Change the required client marker from `tutorial_client_content=Signal cache`
to the following string in both [`tutorial-smoke.json`](../../../Examples/MinimalMultiplayer/tutorial-smoke.json)
and [`package-smoke.json`](../../../Examples/MinimalMultiplayer/package-smoke.json).

```json
"tutorial_client_content=Emergency cache"
```

## Bake and verify

Run `py -3 validate.py` on Windows or `python3 validate.py` on Linux from
the example root. Require exit code 0. Look for these messages in the
labelled process output and the final summary.

```text
[gameplay-test] scenario content-test: passed
tutorial_client_content=Emergency cache
tutorial_server_supply_collected=1
[gameplay-test] summary: suite=minimal-multiplayer-tutorial status=passed scenarios=2 passed=2 failed=0
```

`validate.py` exercises `tutorial-smoke.json`. To check the packaged copy
as well, follow the [package checks](../../../Examples/MinimalMultiplayer/README.md#validate-native-packages).
They run the second manifest against packaged binaries.

To check Russian, repeat the [visible launch](first-client.md#start-the-visible-client)
and append `-Client.Language russ` **only to the client command**.
Look for `tutorial_client_content=Аварийный контейнер` and the new name
in the panel. The English Space prompt is a script literal and stays
unchanged. This one-run override leaves the default English smoke checks
intact.

## Add content safely

1. Put new prototypes and maps in directories covered by the appropriate
   resource packs. Change `generate_config.py` and regenerate the config if
   the selection needs to change.
2. Choose a stable `$Name`. Renaming a stored identity needs a
   [migration plan](../how-to/project/data-migrations.md).
3. Supply the intended translation for each language and check whether the
   client needs the collection.
4. Choose whether the map file or a script creates each object.
5. [Extend the content test](first-test.md) and check the consuming client.

For the full contracts, see [Prototype Format](../how-to/content/prototype-format.md),
[Map Format](../how-to/content/map-format.md) and
[Text and Localization](../how-to/content/text-and-localization.md).

## Recovery

- **Unknown prototype** — check `Baking.ProtoFileExtensions` and the
  `Protos` pack's input directories and patterns.
- **Old name** — check the `Texts` pack in
  `Build/<host>/Baking/Baking.report.json` and the working directory of
  the client. Keep edits in the source files.
- **Content test passes but the client marker fails** — compare the
  language, collection, prototype ID and exact expected text in the manifest.
  The server test counts items without looking up their display names.

Continue with [First Automated Test](first-test.md).
