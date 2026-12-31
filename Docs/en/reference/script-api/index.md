---
title: Generated API Reference
document_id: generated-api-index
locale: en
generated: true
---

# Generated API Reference

> Generated reference. Do not edit these pages directly. The canonical input is [`Docs/generated/api.json`](../../../generated/api.json), produced from the engine's native codegen metadata parser.

This reference describes the declarations in the model's `engine-native-codegen` scope. The current inventory is available to embedding projects as an `experimental`, revision-pinned API; no broad stable compatibility promise is implied.

| Reference | Symbols | Coverage |
| --- | --- | --- |
| [Native script methods](methods.md) | 1114 | Native methods exported to scripts. |
| [Entity properties](properties.md) | 125 | Generated entity property contracts. |
| [Engine events](events.md) | 116 | Server, client, common, and mapper events. |
| [Script types](types.md) | 968 | Entities, enums, value types, reference types, fields, and methods. |
| [Engine settings](settings.md) | 362 | Read-only engine settings grouped by domain. |
| [Migration rules](migrations.md) | 24 | Native metadata migration declarations. |

## Find a declaration

Choose the receiver, then the declaration group. Check **Runtime** on the individual row for the roles that can use it. A dash means there is no separate group for this receiver. Also check **Applies to** on shared methods and the bindings generated for your project.

See [Scripting](../../explanation/scripting-runtime/) for a lookup on both sides of a connection and [Metadata](../metadata/) for the inputs to code generation.

| Receiver | Methods | Events | Properties |
| --- | --- | --- | --- |
| <code>Critter</code> | [client](methods.md#group-method-client-critter-9909bc1fac) · [server](methods.md#group-method-server-critter-bb0aa8e914) | [server](events.md#group-event-server-critter-ec6a771c23) | [Critter](properties.md#group-property-critter-b4b3d8927a) |
| <code>Entity</code> | [client](methods.md#group-method-client-entity-8ff5c6e040) · [server](methods.md#group-method-server-entity-31b2cd940a) | – | – |
| <code>Game</code> | [client](methods.md#group-method-client-game-4ce7d2e258) · [common](methods.md#group-method-common-game-ab04446c71) · [mapper](methods.md#group-method-mapper-game-3b7ef1648e) · [server](methods.md#group-method-server-game-cf0e9b0f11) | [client](events.md#group-event-client-game-dc8d6b5523) · [mapper](events.md#group-event-mapper-game-930de6f34a) · [server](events.md#group-event-server-game-c7d83d636e) | [Game](properties.md#group-property-game-1adbaba355) |
| <code>ImGui</code> | [client](methods.md#group-method-client-imgui-2791b47759) · [common](methods.md#group-method-common-imgui-fead77be1b) | – | [ImGui](properties.md#group-property-imgui-a04bb70dd6) |
| <code>Item</code> | [client](methods.md#group-method-client-item-47850c7f4b) · [server](methods.md#group-method-server-item-8d32c45fb2) | [server](events.md#group-event-server-item-72a74c2903) | [Item](properties.md#group-property-item-6022c89015) |
| <code>Location</code> | [server](methods.md#group-method-server-location-cc988b677b) | [server](events.md#group-event-server-location-7a8778e0e8) | [Location](properties.md#group-property-location-aae3079cab) |
| <code>Map</code> | [client](methods.md#group-method-client-map-12e72877b6) · [server](methods.md#group-method-server-map-e29496482a) | [server](events.md#group-event-server-map-2873173f4b) | [Map](properties.md#group-property-map-7690b48d24) |
| <code>Player</code> | [server](methods.md#group-method-server-player-35356f2433) | [server](events.md#group-event-server-player-e1c621f0ad) | [Player](properties.md#group-property-player-b180ec4f7a) |

## Model quality

| Signal | Count |
| --- | --- |
| Addressable symbols | 2709 |
| Symbols with descriptions | 2709 |
| Symbols missing descriptions | 0 |
| Symbols without source provenance | 14 |
| Metadata source files | 45 |
| Explicit contract declarations | 21 |
| Explicitly classified symbols | 2709 |
| Unclassified default symbols | 0 |

## Stability labels

| Label | Symbols |
| --- | --- |
| <code>experimental</code> | 2708 |
| <code>internal</code> | 1 |

## Scope contract

The complete current inventory is <code>experimental</code> since <code>2022.1.0.wip</code>. The declaration pins 2709 stable IDs with SHA-256 <code>286593a1fe6e355c67c5aa2eee2c5f6a26ddf096a7a5f5df0f45e5d21f76fbb6</code>; any symbol addition, removal, or stable-ID change fails generation until an owner reviews and updates both pins.

The native-codegen surface is offered for evaluation only, and stays revision-pinned until supported release lines exist.<br>SymbolCount and InventorySha256 force owner review of every addition, removal or stable-ID change

Contract source: [Source/Common/Common.h:15](https://github.com/cvet/fonline/blob/master/Source/Common/Common.h#L15)

## Scope

Included:

- native script enums, value types, reference types, entities, properties, methods, and events
- engine settings parsed from ExportSettings
- native migration rules
- source-authored API contracts parsed from ApiContract

Excluded from the current model:

- project-authored script metadata, including remote calls
- CMake options and stage helpers
- BuildTools command-line interfaces
- package layouts and native extension ABI details

Project-facing CMake declarations are intentionally outside this model; use the separate [generated CMake project-interface reference](../cmake/index.md).

The main BuildTools command line is also outside this model; use the separate [parser-backed CLI reference](../buildtools/index.md).

Package declarations and payloads use their own runtime-consumed contract; use the separate [package interface reference](../packages/index.md).

Source links follow the repository's `master` branch. The path and line stored in the canonical JSON are the generated provenance record; revision-pinned links remain part of the publication roadmap.
