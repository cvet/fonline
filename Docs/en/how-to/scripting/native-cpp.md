---
layout: default
title: Native C++ Scripting
locale: en
document_id: native-cpp-scripting
permalink: /Docs/en/how-to/scripting/native-cpp.html
---

# Native C++ Scripting

> Engine-owned guide to the Native script backend; game modules and policy belong to the embedding project.

Native scripting runs game logic written as C++20 modules. The baker compiles the modules of a project into one library per role, and the server, client and Mapper load the library of their role at startup. A module works with the same entities, properties, events and remote calls as AngelScript and Managed C# scripts, through an API generated from the baked metadata.

## Contract status

The backend is optional and experimental: `FO_NATIVE_SCRIPTING` is `OFF` by default. It is independent of `FO_ANGELSCRIPT_SCRIPTING` and `FO_MANAGED_SCRIPTING`, and it normally runs beside one of them. All enabled backends see the same events and global script functions, so a project can move one subsystem at a time.

A library belongs to one bake. The engine refuses a library that another ABI, engine compatibility version, role, manifest or bake produced, so libraries are rebuilt with the resources and are never exchanged between builds.

Do not confuse native scripts with [Native Extensions](../native-extensions.md):

| | Native script module | Native extension |
| --- | --- | --- |
| Compiled by | The resource baker, into a role library | The engine build, into the applications |
| Reaches the engine through | The generated `NativeApi` module and a C boundary | Engine headers and types |
| A change needs | A rebake; also a relink where the library is linked statically | An application rebuild |
| Suits | Game logic that must be fast or strongly typed | New engine capabilities, third-party libraries, platform services |

Use this guide beside:

- [Choose a Script Backend](../../explanation/scripting-runtime/choosing-a-backend.md) for the comparison of the backends;
- [Scripting Runtime](../../explanation/scripting-runtime/index.md) for the backend-neutral dispatch layer;
- [Script Lifecycle and Concurrency](lifecycle-and-concurrency.md) for entity cover and lifetime rules shared by every backend;
- [Remote Calls](../../reference/scripting/remote-calls.md#native-module-binding-contract) for declarations, limits and authority.

## Enable the backend

1. Turn the option on in the project `CMakeLists.txt`:

   ```cmake
   SetOption(FO_NATIVE_SCRIPTING ON)
   ```

2. Add the module folders to the `Metadata` pack, so the `///@` declarations of the modules join the metadata, and list the `NativeScript` baker in a pack over the same folders:

   ```ini
   [ResourcePack]
   Name = Metadata
   InputDirs = Scripts
   Bakers = Metadata

   [ResourcePack]
   Name = Scripts
   InputDirs = Scripts
   Bakers = Managed NativeScript
   ```

   One pack may serve the Managed and the Native baker. A build without the backend has no `NativeScript` baker and skips it, and its Metadata baker ignores module files.

3. Initialize the settings of the `NativeScript` group and `Script.OverrunReportMs`, one threshold for every script backend, in the main config, as for every other settings group.

| Setting | Meaning |
| --- | --- |
| `Script.OverrunReportMs` | Milliseconds of execution or entity-lock wait after which a callback is reported; `0` disables the report. |
| `NativeScript.CMake` | CMake command that builds the libraries. Empty uses the CMake that configured the engine. |
| `NativeScript.ConfigureArgs` | Configure arguments that replace the defaults. Empty repeats the generator, platform, toolset and compiler of the engine build. |
| `NativeScript.BuildConfig` | Build configuration of the libraries, `RelWithDebInfo` by default. |
| `NativeScript.GeneratedDir` | Directory of the generated project and its build tree. Empty uses `GeneratedSource/NativeScripts` of the build. |
| `NativeScript.SdkDir` | Directory of the SDK headers, relative to the main config. |
| `NativeScript.PrebuiltDir` | Directory with libraries built elsewhere. See [Reuse prebuilt libraries](#reuse-prebuilt-libraries). |

### Toolchain

The libraries need CMake 3.28 or newer and a compiler with C++ module scanning:

| Host compiler | Generator |
| --- | --- |
| MSVC | Visual Studio, or Ninja in a developer environment |
| Clang | Ninja |
| GCC 14 or newer | Ninja |

An engine build whose generator cannot build C++ modules, such as Unix Makefiles or NMake Makefiles, hands the libraries to Ninja with the same compiler, so the host needs Ninja. The `ClangCL` toolset of Visual Studio cannot build the modules, and the engine refuses AppleClang for a library that is linked statically. When Ninja builds with MSVC, run the baker in the developer environment of the build or name the arguments in `NativeScript.ConfigureArgs`.

## Write a module

A module is one `.cppm` or `.ixx` file. This server module counts logins and shows the count to every backend as a property:

```cpp
module;

#include <atomic>
#include <cstdint>

export module MyGame.LoginCounter;

import NativeApi;

///@ Property Game Server int32 LoginCount Virtual

#if SERVER

struct LoginCounterState
{
    std::atomic<int32_t> Count {};
};

export void LoginCounterInit(NativeApi::ModuleContext& ctx)
{
    LoginCounterState& state {ctx.GetModuleState<LoginCounterState>()};

    ctx.GetGame().OnPlayerLogin().Subscribe([&state](const auto& player, const auto& unlogined_player) {
        (void)player;
        (void)unlogined_player;

        state.Count.fetch_add(1, std::memory_order_relaxed);
    });

    ctx.SetPropertyGetter<NativeApi::GameProps::LoginCount>([&state](const auto& game) {
        (void)game;

        return state.Count.load(std::memory_order_relaxed);
    });
}

#endif
```

The rules of a module file:

- The file name without its extension, `<Stem>`, is a C++ identifier.
- The file declares `export module <Name>;`. The baker requires module names to be unique across all folders of the pack.
- The file exports `void <Stem>Init(NativeApi::ModuleContext&)` on one line. The initializer subscribes, binds and registers everything the module provides.
- `import NativeApi` does not export the standard headers behind the API. Include the ones the module uses in its global module fragment, between `module;` and `export module`.
- Metadata is declared with the script tags without a prefix, such as `///@ Property`, `///@ Event`, `///@ RemoteCall` and `///@ Setting`. `Export*` tags are reserved for engine sources. The generated API already contains what the modules declare.
- Folders have no meaning: the baker takes every module of its pack, wherever it lies.

Every warning in a library build is an error. MSVC builds at the warning level of the engine, and Clang and GCC with `-Wall -Wextra -Wconversion -Wno-sign-conversion -Wshadow`.

### Select roles

A module chooses its roles with preprocessor conditions, as the other backends do. The library of each role compiles it with `SERVER`, `CLIENT`, `MAPPER` or `BAKER` defined to 1. A module joins every role in which the line of its initializer is active:

| Initializer | Joins |
| --- | --- |
| Outside role conditions | Server, Client and Mapper |
| Under `#if SERVER`, `#if CLIENT` or `#if MAPPER` | That role |
| Under a condition that names `BAKER` | The Baker library, which the baker loads for the rest of the bake |

The baker evaluates `#if`, `#ifdef`, `#ifndef`, `#elif` and `#else` around the initializer and knows only the role macros. Other macros may guard the rest of the code. The bake fails when the initializer depends on another macro, when it is active in no role, when the module defines or undefines a role macro, and when its conditionals are unbalanced.

A role gets a library only when some module is active in it. Code of one side therefore never makes another side carry or require a library.

## Use the generated API

`NativeApi` is generated for each role from the metadata of the same bake. It names every member the role can reach, or the bake fails.

| Metadata | Native surface |
| --- | --- |
| Entity type | `class <Name>` derived from `NativeApi::Entity`, with `GetId()`, `GetName()`, `GetProtoId()`, `GetTypeName()`, `IsDestroying()` and `IsDestroyed()` |
| Global entity | `ctx.GetGame()`; for each custom entity type with prototypes `GetProto<Type>(pid)`, `CheckProto<Type>(pid)` and `GetProto<Type>s()`, for each fixed type `Get<Type>(pid)`, `Check<Type>(pid)` and `Get<Type>s()` |
| Fixed type | A class with read-only property getters |
| Holder entry | On the holder `Has<Entry>s()`, `Get<Entry>s()` and `Get<Entry>(id)`; in the Server role also `Add<Entry>`, which creates an inner entity |
| Property | `Get<Name>()`, and `Set<Name>(value)` for a mutable property |
| Component | `Has<Component>()`, and its members as `Get<Component>_<Property>()` |
| Method | A member function with the declared arguments; a mutable argument is a reference |
| Event | `On<Name>()` has `Subscribe` and `Unsubscribe`. Script-declared events also have `Fire` |
| Remote call | `ctx.Send_<Name>`, `ctx.SendToObservers_<Name>`, `ctx.Bind_<Name>` and `ctx.Loopback_<Name>` |
| Setting | `ctx.GetSettings().Get_<Group>_<Key>()`, read-only |
| Engine RefType | `class <Name>` derived from `NativeApi::RefObject`; `ctx.Create<Name>()` when the type has a factory |
| Script RefType with fields | `struct <Name>` with the fields and `==` |
| Enum, value type | `enum class`, and `struct` with the declared fields |

Engine names win a collision. A property accessor takes the `Property` suffix when an identity query, a method or an event of its class already uses its name: `Critter::SetDir()` is the engine method, and `SetDirProperty()` writes the property.

A property without `Mutable` has no setter. The identifiers of a holder entry and the holder link of a custom entity stay with the engine.

The vector types `ipos`, `ipos16`, `ipos8`, `isize`, `fpos` and `fsize` and the time types `timespan`, `nanotime` and `synctime` carry the arithmetic of the engine. `ToTimespan()` and `ToDuration()` convert to and from `std::chrono`. `std::hash` covers `HString` and entity wrappers.

The Baker role has no engine and no entities. Its API holds only enums, value types, hashes and script functions.

### Handle values and references

Values cross the boundary as copies: strings as `std::string`, arrays as `std::vector`, dictionaries as `std::map` and hashed strings as `NativeApi::HString`.

An entity wrapper holds a reference to the entity. It keeps the object in memory but does not keep the entity alive in the game. Identity queries such as `GetId()` still answer for a destroyed entity, while its properties, methods, events and inner entities are refused with `ScriptError`. Of the event operations only `Unsubscribe` still works. Check `IsDestroyed()` where the entity may have been destroyed. A default-constructed or null wrapper converts to `false`.

Two kinds of RefType behave differently:

- An object of an **engine RefType** is shared by reference. It crosses only as a single argument or result. Arrays, dictionaries, mutable arguments, properties, remote calls and results of library functions refuse it.
- A value of a **script RefType with fields** is a copy. It crosses alone, in arrays and in dictionaries, through calls, events, script functions, properties and remote calls. Mutable arguments and results of library functions refuse it. A null instance arrives with default fields.

`NativeApi::ReadProperties<Props...>(entity)` reads several plain properties of one entity in one host call. A property is plain when it is a number, `bool`, an enum, a hashed string or the name of a prototype or fixed type.

### Report failures

A failure in the library or a refused host call surfaces as `NativeApi::ScriptError`. An exception that leaves a callback becomes an engine exception at the boundary. An exception that leaves an inbound remote-call handler is logged on a server, which keeps running, and reported on a client.

## Subscribe, call and compute

Subscribe to an engine notification such as `game.OnPlayerLogin()`. Keep the token from `Subscribe` and pass it to `Unsubscribe` on the same entity and event. The host checks the subscription owner. Each native subscription has its own token. Removing all subscriptions from C# or AngelScript leaves native handlers in place.

For a `///@ Event` declaration, `Fire` takes the declared arguments. An entity handler receives the owner as an additional first argument. A global handler receives only the declared arguments. A handler returns `void` or `NativeApi::EventResult`. `Subscribe` accepts an optional `NativeApi::EventPriority`. On `StopChain`, dispatch skips the remaining handlers and `Fire` returns `true`. Mutable arguments travel by non-const reference. The caller receives the final values even when the chain stops, including an empty map if a handler cleared it.

Script functions connect the backends:

| Member of `ModuleContext` | Purpose |
| --- | --- |
| `MakeScriptFunc(name, fn)` | Wraps a callable for an engine API that takes a script function, such as a time event |
| `MakeGlobalScriptFunc(name, fn)` | Also registers it by name, so scripts of every backend find it |
| `FindScriptFunc<R(Args...)>(name)` | Finds a function of any backend; the result is null when none matches |

A function made by `MakeScriptFunc` lives while a copy of its `ScriptFunc` exists or the engine keeps it. A function made by `MakeGlobalScriptFunc` stays registered until the engine shuts down. Register the callbacks that persistent data names in this way. `MakeScriptFunc` works at any time except inside a gameplay hook, but the host refuses `MakeGlobalScriptFunc` once the module initializers have run.

Property callbacks name the property by its generated tag `<Owner>Props::<Property>`:

| Member of `ModuleContext` | The callback |
| --- | --- |
| `SetPropertyGetter<Prop>(fn)` | Computes a virtual property on every read. The property must have no getter yet. |
| `AddPropertySetter<Prop>(fn)` | Receives the entity and the incoming value by reference and may change the value before it is stored. |
| `AddPropertyPostSetter<Prop>(fn)` | Runs after the value is stored. |

An engine property accepts post-setters only, and a property with the `NoPostSetter` flag accepts none. Property callbacks can be added only while the library initializes.

Every callback is a script entry. On a server it gets its own nested synchronization context, so the cover rules of [server entity synchronization](lifecycle-and-concurrency.md#server-entity-synchronization) apply to native code as well.

On a server some property callbacks [cannot change the world](lifecycle-and-concurrency.md#property-callbacks-that-cannot-change-the-world): every getter, and the setters and post-setters that run because the engine itself writes the value. They may read and write properties and call clients. An attempt to create, move or destroy an entity, to lock an entity that the calling code has not covered or to give locks away fails with `ScriptError`. The setters and post-setters of a value that a script writes or a client sends have no such limit. The limit also holds for the destructors of captured objects and of module state, because the engine may release them in the middle of its own work.

## Keep state in the engine

One library serves every engine of its process, for example several test engines or the embedded clients of a server. Keep mutable state in `ctx.GetModuleState<T>()`. It returns one `T` per engine, created on first use and released when that engine shuts down.

- Do not keep entity wrappers, `ScriptFunc` copies or hashed strings in static storage. Keep them in locals, captures and module state.
- Make hashed constants with `ctx.Hash()` of the same engine, which registers the text with that engine.
- Synchronize shared state yourself. Callbacks run on whichever engine thread fires them.

## Order initialization

The library initializes after the other backends have loaded and before the engine runs the module initializers. The modules of a role initialize in the order of their module names.

Work that must run among the module initializers of all backends goes into `ctx.AddInitFunc(name, priority, fn)`. Initializers run in ascending priority. The Managed `Initialize`, which runs the `[ModuleInit]` methods, has priority 0, so a negative priority runs before it and a positive one after it. The host refuses an initializer that is added later or that has arguments or a result.

## Handle remote calls

For an outbound call the context has `Send_<Name>(target, args...)`. A server module also gets `SendToObservers_<Name>(critter, args...)`, the counterpart of `ObserversClientCall`. For an inbound call it has `Bind_<Name>(fn)`, where `fn` receives the nullable caller and then the arguments, and `Loopback_<Name>(caller, args...)`, which runs the handler in-process.

On a server `Send_<Name>` needs no lock of the player or critter it is called for, and nothing is sent when no client is connected. `SendToObservers_<Name>` needs the cover of the critter and refuses a critter that is being destroyed.

The library may claim a call that an AngelScript or C# source declares, because those backends register their handlers as fallbacks. A second claim fails, and so does a claim after the module initializers have run. A call that a native module declares must be bound by the library of the receiving role, otherwise that server or client does not start.

## Own a gameplay hook

A Server library can answer the questions that the server asks on hot paths. While the library initializes, the generated setter claims a hook of `ServerEngine::Hooks`:

| Setter | Function |
| --- | --- |
| `SetCritterVisibilityHook` | `fn(map, observer, target)` returns the visibility mode of a critter |
| `SetItemVisibilityHook` | `fn(map, observer, item)` returns whether the item is visible |
| `SetViewMapCritterVisibilityHook` | `fn(map, context, hex, target)` does the same for a map view |
| `SetViewMapItemVisibilityHook` | `fn(map, context, hex, item)` does the same for a map view |
| `SetInventoryItemVisibilityHook` | `fn(item)` returns whether observers see an item of a critter inventory |

- A hook has one owner. A second claim fails, whether it comes from the library or from a native extension.
- A hook only reads. The host refuses writes, entity creation, events, remote calls, script functions and every method that is not exported as `ReadOnly`. It runs under the locks of the server code that asks, so it can read properties only of entities that this code covers.
- The hook receives entities by `const` reference, valid until it returns, and runs on any server thread.
- `NativeApi::Geometry` computes hex distances and direction angles without host calls.

An unowned map or map-view hook admits every subject in full. Without an owner of the inventory hook, observers see no inventory items. See [Server Runtime](../../explanation/runtime/server.md) for the place of the hooks in the server.

## Build the libraries

`BakeResources` builds the libraries; there is no separate compile target. The `NativeScript` baker runs after the Metadata baker and writes a CMake project into `NativeScript.GeneratedDir`:

| File | Contents |
| --- | --- |
| `CMakeLists.txt` | One library target per role that has modules |
| `<Role>/NativeApi.cppm` | The generated API of the role |
| `<Role>/NativeScriptEntry.cpp` | The entry point that runs the initializers |
| `<Role>/NativeScriptInputs.txt` | The inputs key of the role, a hash of the generated texts, the modules and the SDK |

The result is a resource `NativeScripts/NativeScripts-<role>/<Pack>.<Role>.<Target>.<dll|so|dylib>`. `<Target>` is the platform and architecture of the baker as packages name them, such as `Windows-win64` or `Linux-x64`. The metadata of each runtime role records that the bake built its library.

Libraries keep their symbols in every configuration. The PDB of a Windows client library goes to `NativeScripts/ClientSymbols-server/`, which packaging moves into the `ClientSymbols` of the server package.

### Reuse prebuilt libraries

A host without the C++ toolchain can bake with libraries built elsewhere from the same sources. Point `NativeScript.PrebuiltDir` at a directory laid out by `buildtools.py native-scripts-build`. A role whose library there carries the inputs key of the current bake takes that library, and any other role builds as usual. Add `--baker` to that build when the project has Baker modules.

## Load and verify

The server, client and Mapper load their library after the other backends. The baker loads its own once the libraries are built.

- A role whose metadata records a library does not start without it.
- A role without a recorded library runs no native scripts and ignores a leftover library.
- An executable built without the backend refuses resources that need a library.

The library is copied to `<cache>/NativeScripts/<content hash>/` and loaded from there, so a running process does not block the next bake. It is never unloaded: a rebake takes effect at the next start of the process.

## Link a library statically

`FO_NATIVE_SCRIPTING_STATIC_ROLES` lists the roles (`Client`, `Server`, `Mapper`) whose library is linked into the executables of that role. Web, iOS and Android cannot load libraries, so `Client` is always in the list there.

1. Bake on a desktop host.
2. Configure the executables with `FO_NATIVE_SCRIPTS_GENERATED_DIR` pointing at the generated project of that bake. Without it the build looks in its own `GeneratedSource/NativeScripts`. A named directory without a generated project fails the configuration.
3. Build the executables. Rebuild them after every bake that changes the modules or the metadata.

The generated project may come from a bake on another host; its modules compile from the checkout that is being configured. On Linux, BuildTools configures such a build with Ninja Multi-Config.

One executable links at most one role. The embedded clients of a server, the client of the Mapper and the unit tests load their libraries from the resources, and the baker always loads its own.

The text of the modules in the Client library is part of the metadata version, so the handshake recognizes a client whose linked library comes from another bake. A desktop client replaces its runtime through the updater, a Web client asks the player to reload the page, and an Android or iOS client asks for an application update. Changes in a server-only branch do not affect that version. Server and Mapper modules are outside it, so build a linking server or Mapper from the generated project of its own bake.

## Package other targets

A bake builds the libraries of its own host target. A package for another target takes them from three BuildTools commands:

1. `native-scripts-export` copies the generated project of the bake.
2. `native-scripts-build <platform>` builds it with the toolchain of the target on a suitable host.
3. `native-scripts-install` adds the libraries to the baked output before packaging.

The commands and their options are in [Native script libraries of other targets](../../../../BuildTools/README.md#native-script-libraries-of-other-targets). `native-scripts-build --sanitizer address|undefined` builds libraries for a server with that sanitizer, so a sanitizer run covers module code.

Packaging keeps only the library of the package target and fails when a role that needs one has none. An executable that links a role records it in `<target>.native-scripts` beside itself, and packaging then leaves out the baked library of that role. [Packaging and Release](../release/packaging.md) covers client payloads, signing and symbols.

## Know the limits

- Native code cannot be patched in a running process. Live patching exists only in the Managed backend, so keep logic that may need a live fix there.
- The engine does not sandbox a library. It runs with the rights of the process, and a memory error in a module can damage the whole process.
- The client library is delivered to players. Do not put server rules or secrets into a module that joins the Client role.
- A library cannot supply the migrator function of a `Transform` migration rule. Write it in AngelScript or Managed C#; see [Data Migrations](../project/data-migrations.md).
- Remote calls, methods and events that use a dictionary of arrays are left out of the generated API. Properties of that type work.
- Every call into the engine crosses the boundary. A subsystem gains most when it computes a lot between calls.

## Diagnose problems

| Symptom | Cause and action |
| --- | --- |
| `Native script module exports no initializer` | The file has no one-line exported `<Stem>Init`; check that its name matches the file stem |
| `Native script module initializer is defined for no role` | Its role condition is never active, or only `BAKER` could enable it |
| `Native script library configuration failed` or `build failed` | Read the CMake output above the message in the bake log |
| `Native script library is not built for this target` | The resources hold libraries of other targets; build and install the missing one |
| `Native script library the resources were baked with is missing` | The library was lost after the bake; bake or package again |
| `Native script library uses another ABI version`, `is built from other metadata` or `is built in another bake than its metadata` | Rebake, and rebuild every executable that links the library |

The log line `Native scripting: <role> library started from <origin>` confirms the start. A callback that exceeds `Script.OverrunReportMs` is logged as `native <kind> <name>`. Debug module code with the native debugger of the platform, using the symbols of the same build; see [Debugging](../../troubleshooting/debugging.md).

## Understand the boundary

This section is for engine contributors. The library depends on two SDK headers and includes no engine header or layout:

| Part | Responsibility |
| --- | --- |
| `Sdk/NativeScriptAbi.h` | The C contract: the host function table `FONativeScriptHostApi`, the library description `FONativeScriptModuleInfo` and the entry point `FONativeScriptGetModuleInfo` |
| `Sdk/NativeScriptSdk.h` | The library side: value encoding, references, events, script functions and the module context, on the standard library only |
| `NativeScriptManifest.*` | `BuildNativeScriptManifest(meta, role)`: every member a role can reach, in a deterministic order, with a hash of the names and signatures |
| `NativeScriptHost.*` | The engine side of the host table |
| `NativeScriptValues.*`, `NativeScriptPropertyCodec.*` | Encoding of values, properties and script RefTypes |
| `NativeScriptBackend.*` | The checks of a library before its code runs, its start and its shutdown |
| `NativeScripting.*` | Finding, caching and loading a library |
| `Source/Tools/NativeScriptBaker.*` | The generator, the role analysis and the library build |
| `Source/Applications/NativeScriptLinkedLibrary.cpp` | The entry of a statically linked library |

Members are addressed by their index in the manifest. `FO_NATIVE_SCRIPT_ABI_VERSION` is hashed into `FO_COMPATIBILITY_VERSION`; raise it with every change of the C contract. `NativeScriptBackend::Start` checks the size of the description and the ABI version before it reads the other fields.

Encoded values use the wire format of remote calls:

| Value | Encoding |
| --- | --- |
| Number | Little-endian bytes |
| `bool` | One byte |
| Enum | Its underlying integer |
| Hashed string | `uint64` hash |
| String | `int32` length and the bytes |
| Value type | Its fields in declaration order |
| Array | `int32` count and the elements |
| Dictionary | `int32` count and the key and value pairs |
| Entity, prototype or fixed type in a call | `uint64` handle |
| Prototype or fixed type in a property | Name hash |
| Script function, engine RefType object | `uint64` handle |
| Script RefType with fields | Its fields in registrar order, each encoded as a property of its type |

A handle that the host writes into a result carries a reference the library adopts. A handle in callback arguments is borrowed for the call. A `PassOwnership` result hands over the reference that the engine created; any other object result gets its own.

Hot paths avoid the encoding. A plain property crosses as its stored bytes through `GetPlainProperty`, `SetPlainProperty` and `GetPlainProperties`. A hook receives up to four borrowed entities and four integers in `FONativeHookArgs` and returns a 64-bit integer.

The remote-call wire keeps a script RefType as serialized raw data, so the host re-encodes the arguments of a remote call that carries one.

A generated Linux library links with `-Bsymbolic`, and a Linux executable exports the initializers of the role it links. A library of another role in the same process therefore binds to its own definitions.

## Validate a change

1. Bake. The log reports `Native script library <path> built` for each role that was rebuilt.
2. Start every affected role from the baked output and look for the start line in its log.
3. Exercise the module through project tests, including its interaction with the scripts of the other backend.
4. Build and start each package target and each platform that links the library statically.
5. For a change of the backend itself, run the engine unit tests with the `[native]` tag. `Source/Tests/Test_NativeScripting.cpp` covers the manifest, the generator, the SDK against the host in-process and the refusal of incompatible libraries.

`buildtools.py validate native-scripting-server` and `native-scripting-client` build the Linux applications with the backend on. They compile the backend, not the modules of a project.

## Source paths inspected

- `Source/Scripting/Native/`
- `Source/Tools/NativeScriptBaker.cpp`
- `Source/Tools/MetadataBaker.cpp`
- `Source/Tools/Baker.cpp`
- `Source/Applications/NativeScriptLinkedLibrary.cpp`
- `Source/Server/ServerHooks.h`
- `Source/Common/Settings.inc`
- `Source/Tests/Test_NativeScripting.cpp`
- `BuildTools/cmake/stages/Init.cmake`
- `BuildTools/cmake/stages/Codegen.cmake`
- `BuildTools/cmake/stages/CoreLibs.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/buildtools.py`
- `BuildTools/native_script_libraries.py`
- `BuildTools/package.py`
