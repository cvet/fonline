---
layout: default
title: Remote Calls
locale: en
document_id: remote-calls
permalink: /Docs/en/reference/scripting/remote-calls.html
---

# Remote Calls

> Engine-owned reference. This page defines the reusable FOnline remote-call contract. Each embedding project owns its concrete calls, authorization rules, generated call catalog, and compatibility policy.

## Purpose

A remote call (RPC) sends one message in one direction. Use it for an intent such as “activate this device” or a one-time result such as “request refused”. A reply needs its own declaration. Put the current state in [synchronized properties](../../explanation/authority-and-networking/index.md#relationship-to-entity-and-property-state) so that a later observer can reconstruct the view without replaying old calls.

A call needs a common `///@ RemoteCall` declaration, matching baked metadata on both sides, a generated sender and a handler on the receiving side. The [validated action](../../how-to/mechanics/validated-action.md) shows all four in a client/server test.

### When a client can send

1. Wait for `Game.OnConnected`. On successful handshake, `ClientEngine::Net_OnConnect` creates the current player view and fires this event. Before connection or after disconnect, `ClientEngine::HandleOutboundRemoteCall` throws `VerificationException` (`Remote call requires an established client connection`, call name) before buffering. AngelScript gets a script exception and Managed gets `NativeCallException : InvalidOperationException`. No call is replayed in a later session.
2. **Check login separately.** Both `ServerEngine::ProcessNotLoggedInPlayer` after the handshake and `ProcessPlayer` dispatch `RemoteCall`. The supplied `Player` identifies the sender even before account login. A gameplay handler must check the project's authentication and authorization conditions before acting.
3. Wait for the state your request needs. In `Examples/MinimalMultiplayer/Scripts/Tutorial.fos`, `OnConnected` sends `EnterWorld` to create the tutorial session. Automation waits for both `WorldReady` and `OnMapLoaded` before collecting a supply. This example creates a fresh player record and supplies no account verification policy.

An outbound RPC checks the payload length before starting a frame. A write failure discards only the unfinished frame. Completed messages stay queued and a rejected attempt to start a second frame leaves the active frame intact.

## Source paths inspected

- `Source/Tools/MetadataBaker.cpp`
- `Source/Common/EngineBase.cpp`
- `Source/Common/MetadataRegistration.cpp`
- `Source/Common/Common.cpp`
- `Source/Common/Settings.inc`
- `Source/Common/NetBuffer.cpp`
- `Source/Common/ClientDataValidation.h`
- `Source/Common/ClientDataValidation.cpp`
- `Source/Client/Client.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/Critter.cpp`
- `Examples/MinimalMultiplayer/Scripts/Tutorial.fos`
- `Source/Scripting/AngelScript/AngelScriptRemoteCalls.cpp`
- `Source/Scripting/AngelScript/AngelScriptAttributes.cpp`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Scripting/Managed/CoreScripts/RemoteCall.cs`
- `Source/Scripting/Managed/CoreScripts/RemoteCallScriptFuncs.cs`
- `Source/Tools/ManagedScriptBaker.cpp`
- `Source/Scripting/Native/NativeScriptHost.cpp`
- `Source/Tools/NativeScriptBaker.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_AngelScriptAttributes.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_NativeScripting.cpp`
- `Source/Scripting/Managed/Tests/BootstrapScenarios.cs`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_NetBuffer.cpp`
- `BuildTools/docs_metadata.py`
- `BuildTools/tests/test_docs_metadata.py`
- `Examples/MinimalProject/Scripts/Starter.fos`
- `Examples/MinimalProject/run_starter_smoke.py`

## Direction and runtime surface

The declaration target names the receiving side.

| Target | Sending side | Outbound surface | Receiving handler |
| --- | --- | --- | --- |
| `Server` | client | `player.ServerCall.Name(args...)` | `[[ServerRemoteCall]] void Namespace::Name(Player player, args...)` |
| `Client` | server | `player.ClientCall.Name(args...)`, `cr.PlayerClientCall.Name(args...)` or `cr.ObserversClientCall.Name(args...)` | `[[ClientRemoteCall]] void Namespace::Name(args...)` |

For a `Server` target, the receiving handler gets the calling `Player` as its first argument. That argument is supplied by the engine and is not written in the `///@ RemoteCall` declaration. A `Client` target handler receives only the declared arguments.

`Player.ClientCall` targets that player's client. `Critter.PlayerClientCall` routes through the player associated with the critter. `Critter.ObserversClientCall` sends one call to every observer of the critter: the players whose critters currently see it, plus map spectators selected for its ID and hex by `GetSpectatorPlayersForSend`. The critter's own player is never an observer, members of the critter's off-map group are not observers, and a critter without observers sends nothing. The caller object is part of routing; it is not serialized as a declared argument.

The server routes `PlayerClientCall` and `ClientCall` with the owner audience and `ObserversClientCall` with the observer audience; the observer audience requires a critter caller and otherwise throws `Observer remote call requires a critter caller`. The Engine does not filter an observer payload: a call that names an item or other state must send only what every observer may learn, for example an item for which `Item.IsPublic()` is true.

`ClientCall` and `PlayerClientCall` need no lock of the player or the critter: the Engine holds the player for the time of the call and uses only its connection. A critter without a player sends nothing. `ObserversClientCall` reads who sees the critter, so it needs the cover of that critter and refuses one that is being destroyed.

The mapper side does not support remote calls. `[[AdminRemoteCall]]` belongs to the separate admin-command path and is not declared as `///@ RemoteCall Admin` or emitted in project remote-call catalogs.

The transport contract is shared, while authoring syntax and current type coverage differ. The table compares the language backends; [Native module binding contract](#native-module-binding-contract) covers C++ modules:

| Concern | AngelScript | Managed C# |
| --- | --- | --- |
| Inbound marker | `[[ServerRemoteCall]]` / `[[ClientRemoteCall]]` | `[ServerRemoteCall]` / `[ClientRemoteCall]` |
| Outbound call | generated `player.ServerCall.Name(...)`, `player.ClientCall.Name(...)`, `cr.PlayerClientCall.Name(...)`, or `cr.ObserversClientCall.Name(...)` | the same generated property and typed method names |
| Handler lookup | declaration file stem selects the matching namespace | assembly discovery selects an attributed static method by call name; no file-stem namespace rule |
| Handler return | `void`; `[[Async]]` uses AngelScript suspension | `void`, `Task`, or `Task<T>`; task completion/fault is observed and a `Task<T>` value is ignored because the wire call has no result |
| Current collection coverage | arrays, dictionaries, and dictionaries of arrays supported by the AngelScript serializer | scalars and arrays only; dictionaries are rejected until the Managed bridge adds them |

Every backend uses the same baked `RemoteCallDesc`, native hostile-input validation, byte format, per-argument limits, routing, and authority boundary. Backend parity means one network contract with explicitly documented capability differences, not two incompatible protocols.

## Declaration grammar

Declare each contract once in script source visible to metadata baking:

```angelscript
///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, [MaxBytes 512] string reason)
```

The grammar is:

```text
///@ RemoteCall (Server|Client) Name([Argument [, ...]])

Argument := [ '[' Limit [, Limit ...] ']' ] Type[?] argument
Limit    := [Node '.'] (MaxBytes | MaxCount) (N | Group.Name)
Node     := Key | Value | Item | Value.Item
```

A limit without a node applies to the argument itself. A node names the values the limit applies to, each on its own:

| Argument type | `MaxCount` | `MaxBytes` |
| --- | --- | --- |
| `T` (string or ref type) | - | `MaxBytes`: the value |
| `T[]` | `MaxCount`: the array | `MaxBytes`: the whole array; `Item.MaxBytes`: each item |
| `K=>V` | `MaxCount`: the dictionary | `MaxBytes`: the whole dictionary; `Key.MaxBytes`: each key; `Value.MaxBytes`: each value |
| `K=>V[]` | `MaxCount`: the dictionary; `Value.MaxCount`: each nested array | `MaxBytes`: the whole dictionary; `Key.MaxBytes`: each key; `Value.MaxBytes`: each nested array; `Value.Item.MaxBytes`: each item of a nested array |

For a string, `MaxBytes` includes the 4-byte length prefix. The `RequestRename` limit above leaves **252 UTF-8 bytes** for the name. A collection's `MaxBytes` includes its 4-byte count prefix and all serialized entries. `MaxCount` counts elements. For a dictionary of arrays, use `Value.MaxCount` for each nested array and `Value.Item.MaxBytes` for each variable-size element inside it. A fixed-size element already has a wire size.

```angelscript
///@ RemoteCall Server SubmitLines([MaxCount 200, Item.MaxBytes 4096] string[] lines)
///@ RemoteCall Server SubmitTags([MaxCount 16, Key.MaxBytes 64, Value.MaxCount 8, Value.Item.MaxBytes 128] string=>string[] tags)
```

Rules enforced by `MetadataBaker` include:

- the target is exactly `Server` or `Client`;
- the name is followed by parentheses;
- every argument type resolves through engine metadata;
- every argument has a name;
- arguments are comma-separated;
- `?` is recorded separately from the resolved type.
- an argument may start with a bracketed list of its own limits; each limit must name a node the argument type has, as in the table above, and appears at most once per argument. `MaxCollectionSize` and limits such as `Item.MaxCount` are unknown and fail the bake;
- a limit value is a positive integer or the `Group.Name` of an integer setting that the call's receiving side has: an engine setting or a `///@ Setting` whose [role](../settings/configuration-and-data-sources.md#recipients-of-a-group) or target is `Common` or that side; when the bake configuration sets that setting, its value must be a positive integer too;
- `0` is rejected, and an omitted limit leaves that node without its own limit;
- a `Server` call must bound every level of every argument: each collection declares `MaxCount`, a nested array also `Value.MaxCount`, and each string or ref-type value declares `MaxBytes` at its own node, such as `Item.MaxBytes` for the items of `string[]`. A whole-argument `MaxBytes` does not replace them; on a collection it only narrows the bound they give. Only a `Client` call, which the trusted server sends, may leave a node unbounded;
- nothing may follow the closing parenthesis. Limits written there before per-argument limits existed fail the bake with a message that names the new form.

Names are registered in inbound and outbound maps and must be unique within each direction on a runtime side. Treat the call name, target, argument order, type, and nullability as one network contract.

## AngelScript file and namespace contract

For an AngelScript declaration the baker stores only the source file name, such as `AccountUi.fos`, as the subsystem hint. The AngelScript binder removes the extension and resolves the receiving function in the matching namespace. A Managed C# declaration is bound by name, so its hint is just `cs` and no source file name reaches either side's metadata:

```angelscript
// AccountUi.fos
namespace AccountUi
{

///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, [MaxBytes 512] string reason)

#if SERVER

[[ServerRemoteCall]]
void RequestRename(Player player, string name)
{
    // Authorize and validate before changing server state.
}

#endif

#if CLIENT

[[ClientRemoteCall]]
void RenameResult(bool accepted, string reason)
{
    // Update client presentation only.
}

#endif

}
```

For this file, the required namespace is `AccountUi`. Renaming or moving a script without keeping the file stem, namespace, declarations, and handlers aligned causes binding to fail. The runtime reports the expected declaration when an inbound handler is missing.

Handlers must use the attribute for their receiving side. The validator rejects a handler with the opposite attribute, an attributed function with no matching inbound declaration, and a normal direct call to a remote-call handler. Send through the generated caller surface instead:

```angelscript
// Client to server.
player.ServerCall.RequestRename("Ranger");

// Server to one player's client.
player.ClientCall.RenameResult(true, "");
```

## Managed C# binding contract

Use the same declarations in a `.cs` file in the Managed resource pack. The baker generates the typed `RemoteCaller` methods and entity properties listed above. Keep the declarations visible to both sides and compile each handler only on its receiving side. The example shows binding signatures. Implement authorization and game rules in the server body.

`RemoteCallScriptFuncs` discovers attributed static methods by name across the assembly. It accepts both public and nonpublic methods. The [Engine analyzers](../../how-to/project/engine-contract-analyzers.md) require `internal` (`FOENTRY002`) and a declaration of the cover the dispatcher supplies for the server's `Player` (`FOSYNC003`). `[RequiresCover]` records that precondition. Only synchronization calls acquire cover.

```csharp
namespace Game.Scripts;

using FOnline;

///@ RemoteCall Server RequestRename([MaxBytes 256] string name)
///@ RemoteCall Client RenameResult(bool accepted, [MaxBytes 512] string reason)

public static class AccountUi
{
#if SERVER
    [ServerRemoteCall]
    internal static void RequestRename([RequiresCover] Player player, string name)
    {
        // Authorize and validate before changing server state
    }
#endif

#if CLIENT
    [ClientRemoteCall]
    internal static void RenameResult(bool accepted, string reason)
    {
        // Update client presentation only
    }
#endif
}
```

Send the request on the client and the reply on the server using the generated methods.

```csharp
#if CLIENT
player.ServerCall.RequestRename("Ranger");
#endif

#if SERVER
player.ClientCall.RenameResult(true, "");
#endif
```

`FOnline.RemoteCall.Send(...)` remains a low-level named entry point used by the generated surface and diagnostics; project gameplay should prefer the generated method so C# compilation checks the argument list. `RemoteCall.Loopback(...)` is diagnostic/test-only and does not prove a real peer, authentication, or transport path.

## Native module binding contract

With `FO_NATIVE_SCRIPTING`, a declaration may sit in a native module (`.cppm` or `.ixx`, see [Native C++ Scripting](../../how-to/scripting/native-cpp.md)). The generated `NativeApi::ModuleContext` of each role carries `Send_<Name>(target, args...)` for an outbound call, whose first argument routes it: a player or, on a server, also a critter; and `Bind_<Name>(fn)` and `Loopback_<Name>(caller, args...)` for an inbound one; `fn` receives the nullable caller entity, then the declared arguments. `Send_<Name>` sends with the owner audience. A server module also gets `SendToObservers_<Name>(critter, args...)` for every client call, the counterpart of `ObserversClientCall`, with the same observer set and payload rule. A native declaration takes the same per-argument limits as the other backends: the server checks every inbound payload against them before the library handler runs, and a client checks the inbound calls that declare limits.

A call declared in a native module takes its handler from the native library of the receiving role, which binds it while it initializes. A Server or Client library that leaves such an inbound call without a handler fails `NativeScriptBackend::Start`, since otherwise the first call a peer sends would fail on arrival. The Managed backend refuses a `[ServerRemoteCall]` or `[ClientRemoteCall]` method for such a call, because it would never run. A library may still claim the handler of a call declared in a `.fos` or `.cs` source with `Bind_<Name>`, as both language backends register theirs as fallbacks. It can do so only until the module initializers have run; a later `Bind_<Name>` throws.

## Arguments and serialization

The shared wire format handles metadata-resolved primitives, integer-backed enums, `string`, `hstring`, registered reference types, fixed-layout structs, arrays, dictionaries, and dictionaries of arrays. The AngelScript bridge covers that complete list. The current Managed bridge accepts scalar values and arrays, and accepts only dynamic managed ref types; it rejects dictionaries, dictionary-of-array shapes, and native-only ref wrappers. The native bridge accepts scalar values, arrays and dictionaries, and accepts only script ref types with fields. The generated `NativeApi` omits a call that takes a dictionary of arrays or an Engine ref type, so a module can neither send nor bind it. A type being known to metadata is therefore not by itself a complete backend or transport test: compile/bake both sides and exercise the call through every shipped scripting backend and intended network path.

Use [Nullability.md](../../../Nullability.md) for the `T?` rules. The declaration is authoritative: the receiving handler must reproduce each argument's type and nullability exactly. Do not use nullable syntax to stand in for an optional field with domain-specific meaning; define that meaning explicitly in the protocol.

Keep payloads bounded and purpose-specific. In particular:

- prefer compact identifiers and re-resolve server-owned entities on receipt;
- impose project-owned length/count limits on strings and collections;
- avoid sending large state snapshots when an identifier and revision are sufficient;
- add an explicit request or correlation ID when more than one response may be outstanding;
- introduce a new call or a versioned payload when old and new clients cannot interpret the same signature.

For every untrusted client-to-server call, bound every level of every argument: `MaxCount` is the largest legitimate element count of a collection, and `MaxBytes` the largest legitimate serialized size of a string or ref-type value, including its length prefix. Each node is bounded only by its own declaration: `Item.MaxBytes` limits every item separately, so a long item is rejected even when the rest of the array is short, and `Value.MaxCount` of a dictionary of arrays is independent of the dictionary's own `MaxCount`.

Name a setting instead of a literal when the bound is already project configuration, for example `[MaxCount ClientLogs.BatchMaxEntries, Item.MaxBytes 16384] string[] entries`. The receiving side reads the current value from its own settings, so sub-configurations and command-line overrides apply. The server checks every inbound call's setting-backed limits when networking starts and the client does so when its engine is created; a value that is not a positive integer stops startup instead of disconnecting the peers that send the call. Settings are immutable configuration, so the startup check also covers each later read.

Because the bake rejects a `Server` call with an unbounded node, every call a client can send has a structural body ceiling. A `Client` node without a declared limit is unbounded; the receiving client still validates the shape of what it reads.

```angelscript
///@ RemoteCall Server SubmitBatch(int64 sessionId, [MaxCount Batch.MaxEntries, Item.MaxBytes 4096, MaxBytes 65536] string[] entries)
```

## Authority and failure handling

A client-to-server remote call is a request, not proof that an action is allowed. The server handler should derive caller identity from the engine-supplied `Player`, then validate authentication state, ownership, entity validity, current gameplay state, resource costs, rate limits, and any project-specific authorization before mutation.

Do not accept a player or owner identifier from the payload as a substitute for the calling `Player`. Resolve payload identifiers under the normal synchronization/entity-access contract and re-check state after any yield before using captured entities. Keep client handlers presentation-oriented; authoritative state remains on the server.

On the server, `ServerEngine::Process_RemoteCall()` rejects a negative or current-frame-exceeding payload size and resolves the declared call before allocating or copying its body. Unknown calls therefore cannot force body allocation. An unknown call, a bad size, a payload over either limit and a payload the validator refuses all raise `ClientDataValidationException`, which the player job treats as a malformed frame: it logs one warning, hard-disconnects that connection with `ProtocolError` and does not call the exception reporter, which would end a headless server for every other player (`ServerRejectsForgedRemoteCallWithoutExceptionReport`). The server derives a call's structural body ceiling from its arguments: a fixed-size value contributes its wire size, a string or ref-type value its `MaxBytes`, and a collection its count prefix plus `MaxCount` times its largest entry, where an entry of a dictionary of arrays is a key plus a nested array bounded the same way by `Value.MaxCount` and `Value.MaxBytes`. A declared `MaxBytes` of a whole collection or nested array narrows the counted size. Baked metadata always bounds a `Server` call; only a hand-built descriptor with an unbounded node leaves the call without a structural body ceiling. The effective byte ceiling is the smaller of that derived value and the server-wide `ServerNetwork.MaxRemoteCallPayloadSize` (default 1 MiB, `0` disables it), and both are checked before the body is allocated. The derived value defines legitimate protocol shape; the global value remains a hostile-input safety ceiling.

The server then runs `ValidateInboundRemoteCallData()` before acquiring the calling `Player` cover or invoking the handler. The validator resolves every argument's limits first, so a configuration fault is never blamed on the peer, then walks the metadata shape, checks enum/hash/reference data, rejects negative or over-limit collection counts, proves minimum remaining bytes before iterating a collection, rejects a key, value, item, nested array or argument whose serialized size exceeds its `MaxBytes`, and requires complete payload consumption. The AngelScript decoder independently enforces each count before reserve or construction, including nested dictionary arrays, and each size limit after reading its node. The Managed decoder uses the shared `RemoteCall::ReadSimple` reader, repeats the array count check before building a managed `List<T>`, the item size check after each item and the argument size check after each argument, requires complete consumption, and invokes the attributed handler inside the backend context. A native library decodes the payload in its generated code, so on a client the host runs `ValidateInboundRemoteCallData()` for a call that declares limits before the library handler. On a server, a fault raised inside the handler itself, for example a script exception the payload provoked, is written to the log as an error with the call name and caller and is not reported, so one peer cannot end a headless server with it; the next call is served normally (`AngelScriptServerSurvivesRemoteCallHandlerFaultWithoutExceptionReport`). A client still reports a handler fault. Property writes and the movement and other gameplay messages follow the same rule for forged values: the sender is disconnected and nothing is reported ([Networking](../../explanation/authority-and-networking/)). These transport checks do not replace domain validation. Log failures with enough call/caller context to diagnose them without logging secrets or full untrusted payloads.

## Runtime monitoring and disconnection

The server monitors each connection independently with these `ServerNetwork` settings:

| Setting | Default | Meaning |
| --- | --- | --- |
| `RemoteCallWarningTimeMs` | `1000` | Warn when an unfinished inbound RPC or a complete queued input frame reaches this age. |
| `RemoteCallTimeoutMs` | `30000` | Disconnect that client when either age reaches this threshold. |
| `RemoteCallWarningPeriodMs` | `10000` | Minimum period between warnings on one connection; `0` warns once per continuous violating episode. |
| `MaxPendingRemoteCalls` | `256` | Maximum accepted unfinished handlers on one connection; reject the next call and disconnect before invoking it. |

Zero disables each age reaction or the pending-count ceiling independently.
Setting both age thresholds and the pending ceiling to zero disables tracking.
Negative values are rejected at server startup. The warning threshold need not
be lower than the disconnect threshold; disconnection takes precedence.

An independent watchdog samples monotonic time about every 100 ms. It does not
need entity cover or a free script worker. After framing and payload-size checks,
an invocation starts before argument validation and acquisition of the caller's cover, and ends when its handler
actually completes: synchronously, after a Managed `Task` succeeds, faults or
cancels, or after an AngelScript suspended context returns. These diagnostic
invocation IDs are local to the connection and do not replace application
request IDs. Completion still says nothing about delivery of a separate reply.

Native monitoring uses the opaque `RpcRuntimeCallId` for invocation identity and
the existing player entity `ident_t` for `CallerId`; these IDs cannot be mixed
implicitly. A zero invocation ID denotes no tracked call.

Queue age starts when the **last byte** makes the oldest waiting input frame
complete. Partial delivery alone is not queued work. The framing reader owns
this decision; inspecting it does not consume input. All high-level message
kinds participate, including messages waiting behind a running RPC. Arrival
history is bounded to 4096 segments; coalescing conservatively keeps the newer
timestamp, so it can delay a report rather than invent an older arrival.

Warnings include the peer, known caller, invocation name/ID, cause, age, pending
count, buffered bytes, started/finished counts and per-method counts. For an
input-queue report, `queued_call_hash` identifies the queued RPC when available;
`last_dispatch` and `stats_call` describe already dispatched work and must not
be mistaken for that queued method. Arguments and credentials are not logged.
Choose thresholds for legitimate long-running handlers as well as abuse.

Enforcement records `DisconnectReason::RpcRuntimeLimit` and closes the transport.
It uses `NetworkServerConnection::RequestDisconnect()` without waiting for
send/receive callbacks that may themselves be waiting for a script-owned lock.
Ordinary `Disconnect()` / `DropAsyncCallbacks()` still quiesce callbacks before
owner destruction. Transport-only closure can defer disconnect notification,
including for interthread peers; watchdog accounting stops immediately.
It does not preempt executing code, cancel arbitrary tasks or roll back game
changes. Completion owners hold detached connection state and a weak transport
reference; disconnect/teardown clears pending records as abandoned, and late
completion safely releases its owner. New connections have fresh state.

## Baked metadata

`MetadataBaker` emits one binary metadata file per target. A remote-call record contains:

```text
name, source-file hint, In|Out, type, nullable marker, argument name, limit count, selector, value, ..., ...
```

For a `Server` target, server metadata records `In` and client metadata records `Out`. For a `Client` target, those directions are reversed. Every argument is its type, nullable marker and name, then the number of its declared limits and a selector/value pair for each, such as `Item.MaxBytes 4096`. Pairs follow the order of the grammar table, whole-argument limits first. A value is a positive decimal literal or a `Group.Name` setting that the receiving side resolves at runtime. Registration rejects a selector the argument type does not have. The metadata file version identifies this layout, so files baked with the older call-level `Limits` trailer are refused as stale before registration. Registration turns valid records into `RemoteCallDesc` entries. AngelScript registers caller methods and binds the file/namespace handlers; the Managed baker generates typed caller methods and the Managed runtime binds attributed assembly methods by name.

The source hint is the declaration file name for AngelScript and native modules (`.fos`, `.cppm`, `.ixx`) or the token `cs` for Managed C#. Metadata carries neither a repository-relative path nor a line number. For Managed declarations search the project's sources by the call name.

## Generate a project catalog

Run from the **game project root** after [baking both targets](../../how-to/build/generated-content.md) together. The example assumes an Engine checkout under `Engine/` and the metadata pack under `Baking/Metadata/`. If your build writes packs under a build tree, use the actual paths relative to `--root` in both commands. The generator reads the baked files directly.

```bash
python Engine/BuildTools/docs_metadata.py \
  --root . \
  --metadata Baking/Metadata/Metadata.fometa-server \
  --metadata Baking/Metadata/Metadata.fometa-client \
  --write
```

By default it writes these project-owned artifacts:

- `Docs/generated/project-remote-calls.json` for tools and AI retrieval;
- `Docs/generated/project-remote-calls.md` for GitHub Pages and human browsing.

Each call receives a stable ID of the form `script.remote-call.<target>.<name>` and the status `project-owned`. This status is an ownership boundary, not a promise that a game maintains backward compatibility for the call.

Review three things in the output.

- Check that `summary.paired_remote_call_count` equals `summary.remote_call_count` and that the expected calls are present. The generator validates the binary format, UTF-8 and argument limit tokens. It rejects duplicate inputs or calls, missing counterparts and differences in source hint, ordered argument names, types, nullability or limits. Pairing alone cannot establish that the rest of the metadata matches.
- Inspect `arguments[].limits`. Each selector such as `Item.MaxBytes` maps to a number or a setting name. The declaration in JSON and Markdown uses bracketed limits. Check a named setting's effective value separately.
- Check the backend and caller or handler syntax. A Managed signature omits the declaring C# type and return type because metadata stores neither. Input paths and SHA-256 hashes identify the files used for the catalog.

Run the following check in project CI after baking. It compares both generated files with fresh output from the same input paths.

```bash
python Engine/BuildTools/docs_metadata.py \
  --root . \
  --metadata Baking/Metadata/Metadata.fometa-server \
  --metadata Baking/Metadata/Metadata.fometa-client \
  --check
```

`--allow-unpaired` exists for diagnostics when only one side is available. Do not use it for a published production catalog: an unpaired record cannot prove that sender and receiver agree.

## Compatibility and release practice

Project-authored remote calls are baked project metadata and are intentionally outside the engine-native [generated API model](../../../generated/api.json). A game should check in its generated catalog, diff it during review, and deploy matching client/server project revisions.

Renaming a call, changing its target, reordering arguments, changing an argument type/nullability, or changing an argument limit, including the setting it names, is a network-contract change. Changing the value of a setting that a limit names changes the contract without a rebake, so review such configuration changes the same way. Record the change in the embedding project's release notes and compatibility policy. Engine-level changes to remote-call transport, metadata shape, or registration must also follow the engine compatibility-version rule in [AGENTS.md](../../../../AGENTS.md#validation-routing).

## Troubleshooting

- `Remote call function not found`: in AngelScript check file stem versus namespace, side guards, handler name, and exact signature; in Managed C# check that the source entered the target assembly and that a matching attributed static method was discovered.
- `Remote call declared in a native module has no handler in the library`: bind the call with `Bind_<Name>` in a module of the receiving role. `Remote call declared in a native module takes its handler from the native library, not a managed method`: remove the Managed handler of that call.
- Attribute validation failure: use only the receiving-side `[[ServerRemoteCall]]` / `[[ClientRemoteCall]]` or `[ServerRemoteCall]` / `[ClientRemoteCall]` marker.
- Managed collection/ref-type rejection: reduce the declaration to scalars, arrays, and dynamic managed ref types, or keep that call on AngelScript until the Managed bridge supports the required shape.
- Duplicate registration: call names collide within one inbound or outbound side; rename one contract.
- Unpaired documentation record: server/client metadata came from different or incomplete bakes, or one file is stale.
- Missing or mismatched argument limits: rebake both targets with the same Engine/project revision; every argument record must carry its limit count and selector/value pairs, and both sides must agree.
- `unexpected tokens after ')'`: move each call-level `MaxBytes`/`MaxCollectionSize` onto the nodes it was meant to bound, as `[MaxBytes N] string text` or `[MaxCount N, Item.MaxBytes N] string[] lines`.
- `unknown argument limit`: `MaxCollectionSize` is now `MaxCount`; a limit on keys, values or items takes the `Key.`, `Value.`, `Item.` or `Value.Item.` prefix.
- `names no value of variable size or collection`: the node does not exist in the argument type or has a fixed size, for example `Item.MaxBytes` on `int32[]` or `MaxCount` on `string`.
- `needs MaxCount on every collection level`: add the missing count or node size the message names; a whole-argument `MaxBytes` does not bound the items of a `Server` call.
- `Remote call limit setting must hold a positive integer` at startup: the named setting is missing from the runtime configuration or holds zero, a negative number or text.
- Source link unavailable in generated output: `.fometa` stores only the source file hint; inspect the project source inventory instead of guessing a path.
- Runtime serialization failure: reduce the contract to known supported types and add a focused end-to-end transport test.

## Validation checklist

1. Keep each declaration common to the metadata inputs for both sides.
2. Implement the exact inbound signature under the correct side and attribute.
3. Run the project's normal resource bake; require warning-free AngelScript compilation and/or a clean Managed C# compile plus analyzer pass for every backend the project enables.
4. Generate and review the paired JSON/Markdown catalog from that bake.
5. Run `BuildTools/docs_metadata.py --check` with the same inputs in CI.
6. Exercise client-to-server authorization and server-to-client presentation through a real network or project integration test.
7. Test rejected permissions, stale identifiers, malformed domain values, global/per-argument payload limits, and outer plus nested collection limits.
8. Give every incompatible call change an explicit release/compatibility disposition.

The engine-owned AngelScript [minimal project](../../../../Examples/MinimalProject/README.md) proves declaration parsing, both inbound handler bindings, paired baked metadata, stable catalog IDs, and server lifecycle startup. `Test_ManagedScriptBaker` plus the Managed CoreScripts tests prove generated caller shape and managed handler registration/loopback. Neither replaces a game's real multiplayer transport and authorization tests.

## See also

- [Scripting](../../explanation/scripting-runtime/) - scripting runtime and callback ownership.
- [Nullability.md](../../../Nullability.md) - script nullability and remote-call signature matching.
- [GeneratedApiAndMetadata.md](../metadata/index.md) - codegen versus baked metadata ownership.
- [Networking](../../explanation/authority-and-networking/) - transport and connection model.
- [Baking Pipeline](../../explanation/content-pipeline/baking.md) - resource-pack and baker execution.
