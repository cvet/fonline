---
layout: default
title: Resource Delivery on Demand
locale: en
document_id: resource-delivery
permalink: /Docs/en/explanation/runtime/resource-delivery.html
---

# Resource Delivery on Demand

> Engine-owned documentation for resources that a client installation lacks and a server sends while the game runs. The project decides which resources those are and when players wait for them.

A packaged client can leave out part of the pictures that maps use. The server keeps them and sends them over the game connection when a player comes near the places that need them. The client stores what it has received, so nothing is sent twice.

## Contract status

The baking settings, the server settings and the script methods named here are public contracts described by their generated references. The messages, the directory layout on both sides and the native classes are engine internals.

## How a resource travels

1. The bake chooses the resources by the rules of [on-demand resources](../content-pipeline/baking.md#on-demand-resources). Nothing is chosen by default.
2. [Packaging](../../how-to/release/packaging.md#resource-selection) moves them from the client packs to `OnDemand/` in the resource directory of the server package. The client gets a list of digests without names.
3. After every login the client tells the server which of these resources it holds.
4. The server sends what is missing, on a request from a script or because the player is being shown something that needs it.
5. The client checks each resource against its digest, uses it and writes it to disk.

An unpackaged server and client read everything from the baked directories, so nothing is delivered in development. Verify delivery with packages.

## What scripts do

Three server methods of `Player` control the delivery. Each takes an owner type and a list of owner names. The bake lists owners of the types in `Baking.OnDemandOwners`; for maps the type is `Map` and the name is the map prototype.

| Method | Use |
| --- | --- |
| `PreloadResources` | Sends in the background and does not wait. A later call replaces the owners of an earlier one. |
| `RequireResources` | Calls back once when the client has everything or the wait has ended otherwise. |
| `GetMissingResourcesSize` | Returns the bytes still to receive, or -1 until the client has told what it holds. |

Managed scripts can also await `RequireResourcesAsync`. The wait may take as long as the link of the player needs, so do not start it inside a remote call or an event that others wait for. After the wait, cover the entities again and check that the action is still possible.

| `ResourceWaitResult` | Meaning |
| --- | --- |
| `Received` | The client has everything. |
| `Failed` | The server could not read a resource, the client refused it repeatedly or has no memory for everything, or the client belongs to another build. |
| `Stalled` | The client received nothing for `ServerNetwork.ResourceDeliveryStallTime`. |
| `PlayerLeft` | The player disconnected or was not let in. |

A typical entry to a map calls `PreloadResources` when the player heads for the place and `RequireResources` just before the transfer. If the wait ends with anything but `Received` or `PlayerLeft`, the project may still let the player in: the pictures that are missing are drawn as stubs until they arrive.

An owner that needs nothing beyond the installation is complete at once. This also holds for a name the bake does not know.

## What the server sends by itself

A forgotten request does not leave a map with stubs. The server sends without a request:

- the resources of the map prototype, once the player starts loading the map;
- the picture of a map item, when the item appears in sight or its `PicMap` changes.

Resources a script waits for go first, then what the player sees, then what was preloaded. A player who watches a map before logging in is sent nothing and sees stubs.

The server never sends a resource because of the name a client gives. The resources of a map cover what is placed on it in plain sight. The picture of a `Hidden` item, or of one that lies in a container, is sent only when the server shows the item.

Delivery makes an installation smaller; it does not keep content secret. Prototypes, map data and sprite lists stay installed and still name the resources that are not.

## Pacing

Delivery shares the connection with the game, so it must not delay the game messages behind it.

- A portion has at most 32 KiB, and the next one leaves only while few bytes are on the way. The client reports how many bytes it has received.
- This window grows while portions arrive without a delay and halves when they start to queue. A transfer nobody waits for keeps the window smaller and allows less delay, but a single late portion, as after a lost packet, only stops its growth. The window halves once most of the last four portions are late, because a ping behind them is late as well.
- `ServerNetwork.ResourceDeliveryRate` limits the bytes per second for all players together; 0 removes the limit. Players are served in turn.

## What the client keeps

The client writes received resources to `Delivered/` beside its installed packs, in the writable directory when there is one. The files are complete resource packs of up to about 8 MiB that are never modified. Small ones are merged at a later start.

- Installed packs always win over this directory.
- A stored resource is used only when its digest belongs to the current build. The rest is removed by a merge.
- A damaged resource reads as an absent one, and the server sends it again.
- Without a usable disk the client keeps everything in memory for the session. A Web client always does. When the memory for it runs out, the oldest resources are dropped. The server sends such a resource once more if the player waits for it or was just coming to a place that shows it, and otherwise with its next use. A place that does not fit into the memory is therefore shown with stubs, and a wait for it ends as `Failed`.

An update that makes an installed resource a delivered one does not make players download it again. The client goes on reading it from the previous pack file while that file stays in place. The updater copies to `Delivered/` what would be lost: the resources of a file it replaces and those that only a patch holds. See [Client Updater](client-updater.md).

## Stubs and their limits

Until a picture arrives, a map item is drawn with the sprite of `Render.ItemStubSpriteName`. The client replaces it in place, without loading the map again. The footprint, the light and the size of the item come from its properties and from sprite geometry, which stay installed, so movement and visibility do not depend on the delivery. The client log counts the absent sprites and names the first ones: `Sprites are not here yet: 542, 'Scenery/Wall.png' and others`. If a sprite stays absent, check that the build contains it and that it is the picture of a map item.

Only pictures of map items are replaced this way. For anything else, wait with `RequireResources` before showing it, or keep it installed:

- Models, particles, sounds, fonts and effects are read once, and many of their readers treat an absent file as an error.
- The baked data of a map must be there before the map is loaded. The Engine does not check this yet, so do not put `Map` in `Baking.OnDemandReferences` unless every way onto the map waits for `Received`. Viewing a map without a critter and returning after a lost connection are such ways too.
- A picture used by the interface or named only in a script is not found by the bake. Declare it in a [forced inclusion](../content-pipeline/baking.md#forced-inclusion-for-opaque-runtime-names) row to keep it installed.

## Source paths inspected

- `Source/Common/OnDemandResources.h`
- `Source/Common/OnDemandResources.cpp`
- `Source/Server/ResourceDelivery.h`
- `Source/Server/ResourceDelivery.cpp`
- `Source/Server/Player.cpp`
- `Source/Scripting/ServerPlayerScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/ResourceDelivery.cs`
- `Source/Client/DeliveredResources.h`
- `Source/Client/DeliveredResources.cpp`
- `Source/Client/ResourceReceiver.h`
- `Source/Client/ResourceReceiver.cpp`
- `Source/Client/MapView.cpp`
- `Source/Client/Updater.cpp`

## Validation

`Source/Tests/Test_ResourceDelivery.cpp` covers the server and complete sessions over every transport, `Source/Tests/Test_DeliveredResources.cpp` the store, `Source/Tests/Test_OnDemandResources.cpp` the index and the digests. For a release, also check with packages:

1. A new installation enters a map that needs delivery and sees no stubs after the wait.
2. The same client enters again after a restart and receives nothing.
3. A client of the previous release updates and does not receive what it had installed.
4. Movement stays responsive during a transfer on a slow link.

## See Also

- [Baking Pipeline](../content-pipeline/baking.md#on-demand-resources)
- [Packaging and Release](../../how-to/release/packaging.md)
- [Client Runtime Split and Updater](client-updater.md)
- [Server Runtime](server.md)
