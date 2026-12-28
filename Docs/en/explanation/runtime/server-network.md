---
layout: default
title: Server Network
locale: en
document_id: server-network
permalink: /Docs/en/explanation/runtime/server-network.html
---

# Server Network

Several servers of one game can work on one shared database. Each of them, a *node*, keeps its own part of the world in memory. The Engine records which node owns what and never lets two nodes hold the same thing. Which node holds what, and when it changes hands, is decided by the project.

This page covers what exists today: ownership of parts of the world and of roles, loading and unloading of locations, `Game` values that belong to a node or to a role, and the rules for running nodes. Nodes do not talk to each other yet, a player cannot be passed from one node to another, and a node that has crashed keeps everything it owned until it starts again. [ADR-0008](../../contributing/decisions/0008-server-network-foundation.md) describes the complete design and the order of the next steps.

A server without a node name is a *single server*. It runs the same code, keeps the ownership in memory and sends no additional request to the database. Nothing on this page has to be done for it.

Read this page together with:

- [Server Runtime](server.md) for the start, the stop and the events of a server;
- [Persistence](../persistence/) for the storage contract that the ownership is built on;
- [Persistent State](../../how-to/mechanics/persistent-state.md) for what a stored entity is and when it comes back;
- [Scripting Lifecycle and Concurrency](../../how-to/scripting/lifecycle-and-concurrency.md) for entity cover in callbacks;
- [Release Operations](../../how-to/release/operations.md) for the process, its health file and its stop.

## Source paths inspected

- `Source/Server/ServerNode.h`
- `Source/Server/ServerNode.cpp`
- `Source/Server/NodeProtocol.h`
- `Source/Server/NodeProtocol.cpp`
- `Source/Server/NodeDirectory.h`
- `Source/Server/NodeDirectory.cpp`
- `Source/Server/Server.h`
- `Source/Server/Server.cpp`
- `Source/Server/EntityManager.h`
- `Source/Server/EntityManager.cpp`
- `Source/Server/MapManager.cpp`
- `Source/Server/Critter.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/CoreScripts/ScriptTask.cs`
- `Source/Common/Settings.inc`
- `Source/Tests/Test_NodeProtocol.cpp`
- `Source/Tests/Test_NodeDirectory.cpp`
- `Source/Tests/Test_ServerNetwork.cpp`
- `Source/Tests/Test_ServerOwnershipScripts.cpp`
- `Source/Tests/Fixtures/NetworkExample/Duties.cs`

## Parts of the world

The world is divided into parts. A part is loaded, unloaded and owned as a whole:

| Part | What belongs to it |
| --- | --- |
| A persistent location | Its maps with their items and NPCs, and everything inside those |
| A persistent critter that does not come back with a stored location | Its items and other inner entities. Every critter of a player is such a part, also while it stands on a map of a location |
| The record of a player | Only the record itself |

A part is in the memory of a node only while the shared database names this node as its owner:

- **Loading** claims the part first and reads its records afterwards. The claim is one conditional change, so when two nodes ask for the same part at the same moment, one of them gets it and the other one gets the answer `OtherNode`.
- **Unloading** saves the part and then gives it back. The node waits in the background until all changes of the part are stored, and only then does the claim go away. The next owner therefore always reads the last state, and for a short time after an unload the part still belongs to the node that has unloaded it. Parts go back in the order in which they were unloaded.
- **A new part** belongs to the node that has created it. Its claim travels to the database together with its first record.
- **A clean stop** gives back everything at once.

An NPC of a stored location belongs to the location and cannot be loaded by its id. When a persistent NPC leaves its stored location, it becomes a part of its own, and it is claimed before anything about it changes. The transfer throws, and the NPC stays where it is, when the database does not answer. The [record of the critter](../persistence/#where-a-critter-comes-back) says to which of the two kinds it belongs.

Entities that are not persistent belong to no part. They live and die with the node that has created them.

## Choosing what a node loads

At its start a server asks the scripts about every stored location with the event `Game.OnLocationStartupLoad(locId, locPid, load)`. A handler sets `load` to false to leave the location in the database. It may also load, change or destroy stored locations itself, and the start goes on with what it finds then. A location that another node owns is skipped without a question to that node, and the start goes on. A line at the end of the restore says how many locations were left and how many of them belong to other nodes.

Without a handler a node takes every location that is free. The event also exists on a single server: a location that was left can be loaded later. One stored location that cannot be restored stops the whole start, and a handler that sets `load` to false for it lets the server start without it.

At run time parts are moved by the scripts:

| Method | Effect |
| --- | --- |
| `Game.LoadLocation(locId, result)` | Claims and loads a stored location with its content |
| `Game.UnloadLocation(loc)` | Saves the location with its content, removes it from memory and gives it back |
| `Game.LoadCritter(crId, forPlayer, result)` | Claims and loads a stored critter |
| `Game.UnloadCritter(cr)` | Saves the critter, removes it from memory and gives it back |
| `Game.GetPartOwner(id)` | Name of the node that owns the location, the critter or the player; empty when it is free, and always empty on a single server |
| `Game.LoadLocationAsync`, `Game.LoadCritterAsync` | The same work in a server job, with the answer in a callback. C# code can await `ScriptTask.LoadLocation` and `ScriptTask.LoadCritter` instead |
| `Game.LoadCritter(crId, forPlayer)` | The older form without `result`: it returns the critter, and every refusal is an exception |

`Game.UnloadLocation` refuses with an exception, and changes nothing, when the location is not persistent, is not initialized yet, is being destroyed, or has a critter of a player on one of its maps, also of a player who is offline. Move these critters out first. From the moment when `Game.OnLocationUnload` runs, nothing can enter the location any more, while its handlers may still take out of it what has to stay in the game. They cannot stop the unload, and a request to destroy the location is ignored there. In `Game.OnCritterUnload` it is too late to take an NPC out: its transfer throws.

A player record is claimed by the login and given back by the logout. When it belongs to another node, `Game.LoginPlayerToExistentRecord` throws and the connection stays usable, so the project can tell the client to try again or to connect elsewhere.

## Answers

Every method that claims something reports an `OwnershipResult`:

| Answer | Meaning | What to do |
| --- | --- | --- |
| `Granted` | The part is loaded by this call, or the role belongs to this node | Go on |
| `AlreadyLoaded` | The entity is already in the memory of this node | Take it by its id |
| `OtherNode` | Another node owns it | Let that node do the work, or ask again later |
| `NotFound` | No such entity is stored, the id belongs to something of another kind, or scripts have destroyed the entity while it was loading | Forget the id |
| `Rejected` | The stored entity cannot be restored, a script has refused it, or it is an NPC that belongs to a stored location | Look into the log |
| `Busy` | Another job of this node is working on it right now | Ask again a little later. The asynchronous forms do this themselves and never report it |
| `Unavailable` | The database gave no usable answer | Nothing has changed in memory, a later attempt may succeed |

`Granted` is not the only good answer: after `AlreadyLoaded` the entity is here too. In both cases find it by its id, synchronize it, and expect that it may be gone again by then.

A claim costs a few requests to the database, one after the other: a load on a node six to eight, a refusal two or three. The synchronous forms hold the calling job with its whole entity cover for this time. Use the asynchronous forms when many players may be waiting for the same entities, and always in C# code behind an `await`, which runs on the main worker of the server. The callback runs once and without entity cover. After `await` lock what you need, the entity cover from before it may be gone or not.

An asynchronous request holds one thread of the server as long as the database is silent. For a crowd ask for a few entities, and for the next ones from the callback. Nobody tells a script that another node has given something back: after `OtherNode` ask again with a pause of a second or more, because every attempt is a line in the log.

When the server stops, open requests get no answer. A C# method that waits for one does not go on, not even with its `finally` block.

## Roles

A role is a name that one node at most holds. Use one for work that has to be done in one place: the auction, the world clock, the only spawner of a boss.

- `Game.ClaimRole(role)` returns `Granted` when the node holds the role now, also when it has held it before. `Game.ClaimRoleAsync`, and `ScriptTask.ClaimRole` in C#, do the same in a server job.
- `Game.HasRole(role)` tells whether this node holds the role, without a request. `Game.GetRoleOwner(role)` names the node that holds it, and is always empty on a single server. Do not compare it with the name of the node to find out whether the role is here: on a single server both are empty, so the answer is yes for every role.
- `Game.ReleaseRole(role)` gives it back after the changes made so far are stored. It throws for a role that this node does not hold, and inside of the two events below.
- `Game.OnRoleClaim(role)` runs when the node starts to hold a role, so at every start of the node again: look whether the content of the role exists before you create it. For a role that is claimed during the start the event runs after `Game.OnStart`, when everything of this node is loaded. For a role that comes later its content may still lie in the database, so load it by its id first. When a handler throws, the role stays with the node, and nobody does its work: give such a role back from a time event. `Game.OnRoleRelease(role)` runs before the role goes back, `HasRole` is still true inside.

A role belongs to the node until it is released or the node stops cleanly. It is not a lease: a slow node, or one that has lost the database for some time, keeps its roles. A name has at most 128 bytes, does not begin with `_` and is not `Node`. The Engine does not know which roles a project has, so a misspelt name is one more role that nobody notices: keep every name in one constant.

On a single server every claim is granted, so scripts that work with roles need no second version.

## Events on each path

| Path | Events in their order |
| --- | --- |
| Server start, the location is loaded | `OnLocationStartupLoad`, `OnCritterPreLoad` for each NPC, `OnLocationInit` and the init events of its maps, NPCs and items with `firstTime == false` |
| Server start, the location is left | `OnLocationStartupLoad` |
| `Game.LoadLocation` | `OnCritterPreLoad` for each NPC, the same init events, `OnLocationLoad` |
| `Game.UnloadLocation` | `OnLocationUnload`, then `OnCritterUnload` for each NPC. No `...Finish` event, because nothing is destroyed |
| `Game.ClaimRole` at run time | `OnRoleClaim` before the call returns, not again for a role that was held already |
| `Game.ReleaseRole` | `OnRoleRelease` |
| Clean stop | `OnFinish`, none of the events above |

NPCs of a location get no `OnCritterLoad`. Code that restores something belongs into the init events with `firstTime == false`, which run on every path. A script that keeps its own data about maps or items of a location drops it in `OnLocationUnload`.

A C# handler of `OnLocationStartupLoad` should return `EventResult`. A fault in a handler that returns nothing is logged, and the start goes on with the value that `load` had, which may load a location that belongs elsewhere.

## Values of `Game`

A property of `Game` is one value on a single server. In a network somebody has to be responsible for it, so every `Server` and `Common` property of `Game` declares its scope, stored or not:

```text
///@ Property Game Server int32 DayNumber Mutable Persistent Scope = World
///@ Property Game Server int32 VisitsToday Mutable Scope = Node
///@ EntityHolder Server Game TradeRoute TradeRoute Persistent Scope = World
```

| Scope | Meaning |
| --- | --- |
| `Scope = Node` | Every node has its own value and its own record |
| `Scope = <Role>` | The node that holds the role has the value. On other nodes reading and writing throw with the names of the property and of the role, and their clients see the default of a synchronized value |

A holder entry of `Game` takes the same flag, and the entities that it holds follow it. `Client` and `Virtual` properties and the properties of other entities have no scope. A node does not start while a scope is missing, and the log names every such property. A single server accepts properties without a scope and never refuses access to a value.

A role that gives its name to a value is special. It has to be claimed before `Game.OnInit` ends, and it is kept until the server stops, because its values and entities are loaded together with the world. The entities are there from `Game.OnStart` on, and there a handler creates what is missing: an entity that `Game.OnInit` puts on a stored list of `Game` makes the start fail. Claim it with `Game.ClaimRole`: an asynchronous claim runs after the start, when it is too late for such a role. This rule holds on a single server too, so a project finds a late claim before it has a network.

The database of a single server becomes the database of a network with the first start of a node. The values of a role are taken over from the single server when the role is held for the first time. Values with `Scope = Node` begin with their defaults on every node, and so do the lists of entities that such an entry holds: a warning at the first start names a list that nobody loads any more. The synchronized time of a new node goes on from the latest one that is stored. When the scope of a stored property changes later, its value lies in another record, and the project has to move it in a migration while no node runs. A document migrator of `Game` sees only the values of one record in a network: those of the node or those of one role.

## Generating the world

`Game.OnGenerateWorld` runs once for a database. In a network the first node generates the world, and the start of any other node is refused with `World is being generated by another node, start again when it is ready` until everything is stored. When only one of the nodes can generate the world, for example because this needs a certain role, the handler returns `StopChain` on the others: their start fails and leaves nothing behind, and the right to generate the world is free again.

A node that dies while the generated world is being stored leaves a part of it in the database. Its next start finds that out and refuses with `Database has only a part of the generated world`, and the other nodes stay refused as before. Nobody has played in this world yet, so delete the database and start again.

## Example

Two nodes keep one game: Alpha the world, Beta a harbor that goes with a role of its own. The project config describes a server that keeps everything:

```ini
Server.DbStorage = SQLite /srv/sample/world
Sample.KeepsWorld = True
Sample.KeepsHarbor = True
```

All nodes start from one package, so the command line tells each of them what it is:

```bash
./Sample_ServerHeadless --Server.NodeName Alpha --Common.UserWritablePath /srv/sample/alpha --Sample.KeepsHarbor False
./Sample_ServerHeadless --Server.NodeName Beta --Common.UserWritablePath /srv/sample/beta --Sample.KeepsWorld False --Network.ServerPort 4001
```

The scripts in C#:

```csharp
///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

namespace Sample;

using System.Threading.Tasks;
using FOnline;

#if SERVER

public static class Duties
{
    private const string World = "World";
    private const string Harbor = "Location/Harbor";

    [ModuleInit]
    internal static void InitDuties()
    {
        Game.OnInit.Subscribe(ClaimDuties, EventPriority.High);
        Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority.High);
        Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
        Game.OnRoleClaim.Subscribe(StartDuty);
    }

    [Event]
    internal static EventResult ClaimDuties()
    {
        bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult.Granted) &&
                     (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult.Granted);
        return ready ? EventResult.ContinueChain : EventResult.StopChain;
    }

    // Another node would create its own content only, and nobody generates a world twice
    [Event]
    internal static EventResult AllowNewWorld()
    {
        return Game.HasRole(World) ? EventResult.ContinueChain : EventResult.StopChain;
    }

    [Event]
    internal static EventResult ChooseLocation(ident locId, hstring locPid, ref bool load)
    {
        load = Game.HasRole(locPid == "Harbor".hstr() ? Harbor : World);
        return EventResult.ContinueChain;
    }

    // Runs after OnStart, so everything that belongs to this node is loaded
    [Event]
    internal static void StartDuty(string role)
    {
        if (role == World) {
            Game.StartTimeEvent(new timespan(1800, TimePlace.Seconds), new timespan(1800, TimePlace.Seconds), NextDay);
        }
        else if (role == Harbor && Game.GetLocation("Harbor".hstr()) == null) {
            Game.CreateLocation("Harbor".hstr()).MakePersistent(true);
        }
    }

    [TimeEvent]
    internal static void NextDay()
    {
        Game.DayNumber++;
    }

    // A travelling NPC is in the memory of one node only
    public static async Task WelcomeGuest(ident guestId)
    {
        if (await ScriptTask.LoadCritter(guestId, false) == OwnershipResult.OtherNode) {
            Game.Log($"Guest {guestId} is with another node");
            return;
        }

        Critter? guest = Game.GetCritter(guestId);

        if (guest != null && await Sync.Lock(guest)) {
            Game.Log($"Guest {guest.Name} is here");
        }
    }
}

#endif
```

The same in AngelScript:

```angelscript
///@ Setting Server bool Sample.KeepsWorld
///@ Setting Server bool Sample.KeepsHarbor
///@ Property Game Server int32 DayNumber Mutable Scope = World Persistent

const string World = "World";
const string Harbor = "Location/Harbor";
const hstring HarborPid = "Harbor".hstr();

[[ModuleInit]]
void InitDuties()
{
    Game.OnInit.Subscribe(ClaimDuties, EventPriority::High);
    Game.OnGenerateWorld.Subscribe(AllowNewWorld, EventPriority::High);
    Game.OnLocationStartupLoad.Subscribe(ChooseLocation);
    Game.OnRoleClaim.Subscribe(StartDuty);
}

[[Event]]
EventResult ClaimDuties()
{
    bool ready = (!Settings.Sample.KeepsWorld || Game.ClaimRole(World) == OwnershipResult::Granted) &&
                 (!Settings.Sample.KeepsHarbor || Game.ClaimRole(Harbor) == OwnershipResult::Granted);
    return ready ? EventResult::ContinueChain : EventResult::StopChain;
}

// Another node would create its own content only, and nobody generates a world twice
[[Event]]
EventResult AllowNewWorld()
{
    return Game.HasRole(World) ? EventResult::ContinueChain : EventResult::StopChain;
}

[[Event]]
EventResult ChooseLocation(ident locId, hstring locPid, bool& load)
{
    load = Game.HasRole(locPid == HarborPid ? Harbor : World);
    return EventResult::ContinueChain;
}

// Runs after OnStart, so everything that belongs to this node is loaded
[[Event]]
void StartDuty(string role)
{
    if (role == World) {
        Game.StartTimeEvent(timespan(1800, 3), timespan(1800, 3), NextDay); // The unit 3 is a second
    }
    else if (role == Harbor && Game.GetLocation(HarborPid) == null) {
        Game.CreateLocation(HarborPid).MakePersistent(true);
    }
}

[[TimeEvent]]
void NextDay()
{
    Game.DayNumber = Game.DayNumber + 1;
}

// A travelling NPC is in the memory of one node only
void WelcomeGuest(ident guestId)
{
    Game.LoadCritterAsync(guestId, false, OnGuestLoaded);
}

[[Async]]
void OnGuestLoaded(ident guestId, OwnershipResult result)
{
    if (result == OwnershipResult::OtherNode) {
        Game.Log("Guest " + guestId + " is with node " + Game.GetPartOwner(guestId));
        return;
    }

    Critter? guest = Game.GetCritter(guestId);

    if (guest != null && Game.TrySyncEntity(guestId)) {
        Game.Log("Guest " + guest.Name + " is here");
    }
}
```

The project adds the prototypes and a second handler of `OnGenerateWorld`, which creates the other locations of the world. What happens then:

1. **Empty database.** Start Alpha first, because it creates the world. A Beta that comes first is stopped by `AllowNewWorld`: its start ends with `Generate world script failed` and leaves nothing behind. While Alpha generates the world, Beta is refused as well.
2. **First start of Beta.** It is asked about every location and leaves all of them. Then `StartDuty` creates the harbor as a new part of Beta. `Game.GetLocation` looks only into the memory of this node, which is enough here, because nobody loads or creates a harbor without its role. A node that claims the role later has to load the stored harbor first.
3. **Restarts.** Alpha leaves the harbor in the database, whether Beta is up or down. Beta loads the harbor and nothing else. `OnRoleClaim` runs at every start again, so `StartDuty` looks for the harbor before it creates one.
4. **Values.** A script on Beta that reads `Game.DayNumber` gets an exception with the names `DayNumber` and `World`.

Without the arguments the same scripts are a single server with both duties. When its database becomes the one of the network, the two nodes divide the locations, and Alpha goes on with the stored day.

The AngelScript callback also tells which node has the guest. Code behind an `await` in C# runs on the main worker, where this additional request would hold up the whole server.

## Running a network

Settings of a node:

| Setting | Meaning |
| --- | --- |
| `Server.NodeName` | Name of the node: latin letters, digits, `-` and `_`, at most 64. Empty for a single server |
| `Server.BuildNumber` | Number of the build. A lower number than the one in the database is refused |
| `Server.DbStorage` | The same database for all nodes. SQLite needs an absolute path and works for nodes on one machine only |
| `Common.UserWritablePath` | The directory of the node. It holds the recovery log and the proof that an earlier run of this node is over |

Rules:

1. **One build for all nodes.** They need the same server executable and the same resources: the start compares a fingerprint of both. So all nodes of a network run on one platform. A node of another build is refused as long as another node has an open run of the present build. To update, stop all nodes cleanly, then start the new build with a higher `Server.BuildNumber`.
2. **A directory of its own for every node.** Two processes in one directory are refused. Keep the directory with the node and never copy it to another machine while the node may be running. `Alpha` and `alpha` are two nodes, but their files have the same name on Windows and macOS, so choose names that differ in more than the case.
3. **Start a crashed node again with the same name and the same directory.** It continues its earlier run: it replays its recovery log, takes the parts that the scripts load again, and gives back the others at the end of its start. On MongoDB it waits 36 seconds before that, because a write of the ended process may arrive so late.
4. **No single server on the database of a network.** After the first start of a node a server without `Server.NodeName` is refused.
5. **Snapshots belong to a single server.** A node neither creates nor restores one.

A node that finds out that its run is over, because somebody has deleted or replaced the network record, ends its process at once without saving: another node may own its parts by then.

### When a start is refused

| Last error of the log | Reason and way out |
| --- | --- |
| `Server network needs a scope of every Game property` | The lines before it name the properties |
| `Node of a network needs a database that several servers can open, SQLite by an absolute path` | Choose such a database, see [the storage contract](../persistence/#the-storage-contract) |
| `Lock file of the node is held by another process or can't be opened` | Another process works in this directory, or the server has no access to it. Stop the other process, give this node a directory of its own, or give the server access |
| `Token file of the node is damaged` | When the line ends with `Can't read the file`, give the server access to the file. Otherwise something has changed it: keep a copy, delete the file and start again. When the start is refused then because of an open run, go on as with a lost directory |
| `Another server runs with this Server.NodeName or has crashed in another directory` | Two servers have the same name: give this one a name of its own. Or the node has moved or lost its directory: start it with its old directory, and when that is gone, see below |
| `Nodes of another build still have open runs` | Stop the listed nodes cleanly, or start this node with their build. When a line before it says that a run stays open for the changes in the recovery log, start this node once more with its earlier build first |
| `Nodes with the same build number but another executable or other resources still have open runs` | The same as above. The two fingerprints in the message show that the builds differ although their numbers do not |
| `Network runs a newer build` | Install the present build. When the network has to go back to an older one, stop all nodes cleanly and give the older build a higher `Server.BuildNumber` than the present one has. The headless server and the child process of the daemon end with exit code 78, so a supervisor that follows the process can tell this case from a failure |
| `Recovery log was left by a server without Server.NodeName` | The directory belonged to a single server until now, and the changes in its log are not in the database. Start the server once more without `Server.NodeName` and stop it cleanly, then start the node |
| `Recovery log belongs to a run that is over or to a single server, set the file aside to start without its changes` | The network has gone on without the changes in this log, so they are not in the database and cannot be added any more. Set the log aside and look into it before anything else |
| `Recovery log has changes of an earlier start, but DataBase.OpLogEnabled is off` | Start the node once with the setting on |
| `World is being generated by another node, start again when it is ready` | Start again after the other node is ready |
| `Run of the node is not opened, the database or the token file has failed` and `World can't be generated, the database has not answered` | The errors before it name the failure. Start again when it is gone |
| `Network record is broken or has an unknown format` | Something has changed the record `Network`, or a newer Engine has written it. Without a newer Engine, go on as with a lost directory |
| `Database has only a part of the generated world` | See [Generating the world](#generating-the-world) |
| `Database belongs to a server network, Server.NodeName is required` | A single server was started on the database of a network |

When the directory of a crashed node is lost for ever, its parts stay reserved for it. The way out as long as a forced release does not exist: stop all other nodes cleanly, wait a minute, delete the record `Network` of the collection `NetworkState` and nothing else, then start the nodes again. The changes that were only in the lost recovery log are gone. Do the same after a restore from a [backup](../../how-to/release/backup-and-recovery.md). Never delete the collection `NetworkCounters`: numbers of entities would be issued twice.

### What an operator sees

The health file has the rows `Node name`, `Network`, `Node run`, `Node build`, `Owned parts`, `Owned roles` and `Waiting releases` on a node, and none of them on a single server. The agent tool `server.status` returns the same values in `stats.node`. `Waiting releases` that do not go down for minutes mean that the database does not take the changes.

## Collections in the database

| Collection | Content | Written by scripts |
| --- | --- | --- |
| `NetworkState` | One record with all nodes, their runs and the build | No |
| `NetworkParts` | One record for every owned part: node and run | No |
| `NetworkRoles` | One record for every held role: node and run | No |
| `NetworkCounters` | Numbers of entities, of history records and of runs | No |
| `NetworkNodeValues` | `Game` values with `Scope = Node`, one record for every node | Like `Game` |
| `NetworkRoleValues` | `Game` values with `Scope = <Role>`, one record for every role | Like `Game` |

`Game.Db*` methods refuse to write into the first four collections, on a single server too; reading is allowed. Reading a record of a part that another node owns is possible, and it shows the last stored state, which may be older than the memory of the owner. Writing into it is a mistake that the Engine does not notice yet.

## Limits

- A failed node is not replaced. Its parts and roles wait for its next start.
- A player changes nodes only by leaving one and logging in on another.
- Every node has a clock of its own. The synchronized times of two nodes can differ by several seconds, so a time that is stored in a part can lie in the future of the node that loads it next.
- Nodes share nothing but the database. A project that needs messages between nodes has to wait for the node link or bring its own.

## Tests

- `Test_NodeProtocol.cpp` searches all orders of the steps of several nodes, with crashes and lost answers, for two owners of one part.
- `Test_ServerNode.cpp` runs the ownership of one process against a database that fails at chosen moments.
- `Test_ServerNetwork*.cpp` start several complete servers on one database, move parts between them and kill them. `Test_ServerPartOwnership.cpp` does it in a random order.
- `Test_ServerOwnershipScripts.cpp` and `Test_ManagedScriptOwnership.cpp` call the methods of this page from AngelScript and from C#, and run the example.
- `test_server_node_crash.py` kills real processes that share a database, each with the ownership, the directory and the recovery log of a node. It kills the database too.

[Testing](../../contributing/testing/) tells how to run them.
