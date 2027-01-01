---
layout: default
title: Entity Model
locale: en
document_id: entity-model
permalink: /Docs/en/explanation/entity-and-property-model/
---

# Entity Model

Start with [choosing a representation](choosing-a-representation.md) if you are deciding between a property, a catalog and a separate entity. Once the entity is clear, decide [who can read or write each property](#property-runtime), [which clients receive it](../authority-and-networking/index.md#relationship-to-entity-and-property-state) and [what survives a restart](../persistence/index.md#relationship-to-entity-state).

For Engine changes, follow the path from metadata through `Source/Common/EntityProperties.h` to `Properties`, the callbacks and the serializer. The [exception safety contract](../../contributing/coding-contracts/exception-safety.md) covers allocation failure, lifecycle callbacks that destroy or relocate entities, and post-mutation checks.

## Ownership model

The engine owns the entity runtime and metadata/property mechanics. An embedding game project owns concrete prototype files, content IDs, scripts, and gameplay rules that use those mechanics.

Keep this document focused on reusable engine behavior. Put project-specific item/critter/map/location definitions and balancing notes in the embedding project's docs.

## Runtime entity types

`Source/Common/Entity.h` declares the core entity taxonomy through `///@ ExportEntity` annotations:

- `Game` — global engine/game state entity.
- `Player` — player-side entity/view contract.
- `Location` — world location entity with prototypes and time events.
- `Map` — map entity/view contract with prototypes and time events.
- `Critter` — character/NPC/player body entity with prototypes and time events.
- `Item` — item entity/view contract with prototypes, statics, abstract variants, and time events.

`EntityTypeDesc` stores metadata discovered/generated for each entity type:

- whether the type is exported or global;
- whether it has prototypes, statics, abstract entities, or holder entries;
- the `PropertyRegistrar` used by that type;
- exported methods and events;
- holder-entry sync/persistence policy.

For generated metadata and registration flow, see [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).

## Transient server transfer state

The server-only readonly script property `Critter.MapTransfersLocked` is a computed getter over
`Critter::IsMapTransfersLocked()`, not a stored, replicated or persisted entity property.
It is true while the native transfer-lock nesting counter is nonzero, including after an inner
transfer releases its own lock while an outer transfer is still active. Reading it requires cover
of the live critter and does not change that counter or acquire cover.

Use the value as a current-state check under the same cover immediately before a transfer.
A yield or cover release invalidates that observation; revalidate the entities and read again.
The getter is not a reservation and does not replace native transfer guards. To defer an operation,
release cover before waiting so the outer native stack can finish, then revalidate the full operation.

## Client attachment snapshots

Client scripts can call `Critter.GetAttachedCritterIds()` to copy the IDs from the latest replicated attachment snapshot. An ID remains in this list when its client-side critter entity is not loaded, including views of a critter off the map. `Game.GetCritter(id)` may therefore return null for an ID in the snapshot; `Game.GetCritters(...)` enumerates loaded views and is not a replacement for this list.

The returned array is independent: modifying it does not attach or detach a critter, and later attachment updates do not mutate an earlier array. An empty snapshot returns an empty array. The API preserves the received ordering and performs no entity lookup or additional server request. The embedding project owns any distinction between drivers, passengers or other attachment roles.

The native owner is `CritterView.GetAttachedCritters`; `Client_Critter_GetAttachedCritterIds` exposes its ID copy. `Player.Send_AddCritter` and `Player.Send_Attachments` supply the existing wire snapshot. `ClientCritterAttachedIdsSnapshotIncludesUnloadedIdsAndSurvivesListChanges` verifies unloaded IDs and copy independence.

After a map transfer restores attachments, the off-map group receives the master's updated snapshot. Delivery is ordered with group membership, controlled-critter identity and the recipient connection's queued map context. A bounded map viewer receives a fresh group and attachment snapshot on return, including mutations made during the view. `CritterGlobalAttachmentSnapshotsReachOnlyTheirGroupOnce` verifies actual packets, exact IDs, detach, privacy, duplicate suppression, view/return, connection swaps and controller changes. See [off-map attachment delivery](../authority-and-networking/index.md#off-map-attachment-delivery).

## Entity base class

`Entity` is the shared base for all runtime/prototype entities. It owns:

- a `Properties` instance;
- optional event callback lists;
- optional time-event data;
- optional inner-entity holder entries;
- destroying/destroyed state flags;
- intrusive-style reference counting through `AddRef()` / `Release()`.

Important accessors and mutation paths include:

- identity/type: `GetName()`, `GetId()`, `IsGlobal()`, `GetTypeName()`, `GetTypeNamePlural()`;
- property access: `GetProperties()`, `GetPropertiesForEdit()`, `GetValueAsInt()`, `GetValueAsAny()`, `SetValueAsInt()`, `SetValueAsAny()`;
- raw data snapshots: `StoreData()`, `RestoreData()`, `SetValueFromData()`;
- lifecycle state: `IsDestroying()`, `IsDestroyed()`, `MarkAsDestroying()`, `MarkAsDestroyed()`, and for server entities `IsUnloading()`, `MarkAsUnloading()`;
- ownership graph: `AddInnerEntity()`, `RemoveInnerEntity()`, `ClearInnerEntities()`;
- event dispatch: `SubscribeEvent()`, `UnsubscribeEvent()`, `FireEvent()`.

Do not bypass `Properties` when changing entity state. Property callbacks, overlay data, sync flags, persistence flags, and script-visible accessors depend on the property layer seeing the mutation.

## Generated property wrappers

`FO_ENTITY_PROPERTY(type, Name)` expands into a small typed accessor surface:

- `GetPropertyName()` returns the registered `Property*` by generated registration index;
- `GetName()` reads the typed value from `Properties`;
- `SetName()` writes through `Properties::SetValue()`;
- `IsNonEmptyName()` checks whether raw property data exists.

These accessors check neither the lock nor the life of the entity. Those that read are `noexcept`. `SetName()` runs the post-setters of the property, and what they throw is reported and does not reach the caller. On the server the caller must cover the entity, and the [`entity-lifetime` audit](../../contributing/coding-contracts/entity-lifetime.md) proves at build time that native code does so and does not go on with an entity that scripts may have destroyed. The audit does not see script code, so the script bridges check at run time: a script that accesses a property of an uncovered or destroyed entity gets an exception.

A lock covers an entity and what it holds, but not the holder of the entity. `ServerEntity::GetParent()` checks nothing and returns a holder that may be uncovered. Code may pass that handle on. Before it uses the data of the holder, it must check the cover with `ValidateEntityAccess()`, or with `EnsureEntitySynced()` when the cover has to survive a script call.

The item ownership resolvers in `ServerItemScriptMethods.cpp` are the reference pattern. `Item.GetMap()`, `Item.GetMapPosition()` and `Item.GetCritter()` check every holder on the way up, including the one they return, and throw when one of them is not covered.

`Source/Common/EntityProperties.h` defines the generated property wrapper classes:

- `GameProperties`
- `PlayerProperties`
- `ItemProperties`
- `CritterProperties`
- `MapProperties`
- `LocationProperties`

`EntityProperties` itself contributes common persistent fields:

- `CustomHolderId`
- `CustomHolderEntry`
- `ExplicitlyPersistent`

The generated wrapper classes are thin over `Properties`; the real storage, type information, sync/persistence flags, callbacks, and serialization decisions live in `Property`, `Properties`, and `PropertyRegistrar`.

Server-side AngelScript property getters copy non-virtual raw property data through `Properties::CopyRawData()` before converting it to script values. `Properties` has no lock of its own: the cover of the owning entity serializes every read and write of its storage, including bulk restore and borrowed raw-data spans. Property setter and post-setter callbacks run under the same cover.

Engine properties (`CoreProperty`) accept post-setters only: the engine stores them together with derived engine state, so `Property::AddSetter` rejects them and every script post-setter observes the committed state. Project-declared properties keep value-transforming setters.

A synchronized property must be `Mutable` or an engine property. An engine property synchronized without `Mutable`, such as `Map.RemovedStaticItemIds`, is written only by native engine code: scripts read it, and its sync and persistence follow the declared flags. A client-modifiable property must be `Mutable`.

Typed and script-facing property assignment rejects non-finite floating-point leaves before storage, including values nested in arrays, structs, and dictionary keys or values. The same validation runs again after setter callbacks mutate raw data, and document/text serialization rejects non-finite values if trusted binary restore or native code supplied a corrupted payload.

Numeric `Min = value` and `Max = value` metadata are enforced on every write.
Registration accepts signed integer and finite decimal literals only when they
fit the property's scalar base type, rejects duplicate bounds, enums, compound
records, dictionaries, and an inverted range, and applies the same bound to
every element of a plain numeric array. Assignment, raw restore, text/document
load, and setter-mutated payloads are clamped before comparison with stored
data. A write swallowed entirely by the range therefore produces no setter or
post-setter change notification. Non-finite validation still runs before float
clamping; NaN and infinity are errors, not values to coerce to an endpoint.

Property raw data storage is naturally aligned: the storage blob and `PropertyRawData` buffers start max-aligned, struct layout registration enforces field-offset alignment, and overlay/pod offsets follow each property's data alignment. Property readers therefore use plain typed loads with no unaligned-access shims or runtime alignment checks — sanitizer builds are the guard that flags any path violating the alignment contract. Raw payload equality is bytewise (`memory::compare`): the total byte length of a payload does not raise its alignment requirement.

An unchanged script property assignment is a no-op. `Properties::SetValue` validates/clamps, compares stored bytes, then returns before setters, post-setters, persistence, or client sync if equal. Every scripting backend and `SetAsInt`/`SetAsAny` use this path; reassigning cannot force a callback or resend. `SetValueFromData` instead applies a received network value unconditionally. Virtual properties have no stored value to compare. Native typed writes of string/`any_t` and vectors also do not make this equality comparison; raw payload comparison is bytewise, while native floating-point typed writes use `is_float_equal`.

Post-setters run in two groups, each from the newest registration to the oldest:

1. Engine post-setters that run no scripts, registered with `Property::AddQuietPostSetter`. On the server the first of them saves the value of a `Persistent` property. Another one sends a synchronized value to clients, except for `Item` properties.
2. Post-setters that may run scripts, registered with `Property::AddPostSetter`, among them every script post-setter. On the server the last of them sends the synchronized value of an `Item` property.

So when a script post-setter runs on the server, the value is already saved and, except for `Item` properties, already sent. A script that has to correct the value of a project property does it in a transforming setter, which gets the value by reference before it is stored. A script that has to hide an entity does it before it writes the public property. On the client every post-setter is in the second group, and those of the engine run before those of the scripts.

A setter or a post-setter of a property that a script or a client writes may destroy the entity. A transforming setter that does this ends the write with the exception `Property setter destroyed the entity before the value was stored`: nothing is stored, and no later setter or post-setter runs. A virtual property stores nothing, so its write ends there without an error. A post-setter that destroys the entity is the last one of that write: the value stays stored, and the writer gets no error. A write from native code runs its setters and post-setters under `WorldChangeBan`, so they [cannot destroy, create or move entities](../../how-to/scripting/lifecycle-and-concurrency.md#property-callbacks-that-cannot-change-the-world).

A server script may write most properties of an item while it covers only the item. A public property and `Hidden` need more, because the server tells other players about the change: the cover of the critter when the project shows the item to them, and the cover of the map when the item lies on it. Without this cover the write can throw after the value has been stored and saved.

`Properties::SetValueFromData` and the typed `Properties::SetValue` take a `report_callback_errors` flag. It is `false` by default: an exception from a setter or post-setter reaches the caller and the callbacks after it do not run. With `true` the exception is reported, the value is stored and the remaining callbacks run. The client passes `true` for a property received from the server, because the message has been read whole and the server owns the value: a faulty script handler costs its own reaction, not the connection or the other handlers. Data that does not fit the property is refused with an exception either way, and the client then closes the connection.

The generated setters of engine properties, such as `SetMapId()`, pass `true` as well: the engine writes them in the middle of its own operation, and a failed reaction must not leave this operation half done. The save and the send of a value are post-setters too, so the caller does not learn about their failure either. Code that must not go on without the save opens a `WorldChangeBan` and calls `Properties::SetValue()` itself, as the engine does for `LastEntityId`.

Components group qualified properties on the same owner, including Critter and Location. See [property components](../../how-to/content/prototype-format.md#property-components) for marker semantics, managed presence checks, inheritance and stored-name migrations.

## Property runtime

In a project declaration, write `///@ Property <Entity> <Side> <Type> <Name>` followed by the applicable flags. For example, the [visit counter](../../how-to/mechanics/persistent-state.md) uses `///@ Property Critter Common int32 VisitCount Mutable Persistent OwnerSync`. These choices answer independent questions.

| Decision | Declaration and effect |
| --- | --- |
| Which side has the property? | Choose `Server`, `Client` or `Common`. The client can read data shipped in a shared prototype even if the server never sends a property update. |
| Where does the value come from? | A constant can come from the prototype. `Mutable` allows runtime changes. A temporary mutable field cannot be initialized from prototype text. A `Virtual` property computes its value and takes neither persistence nor sync flags, even `NoSync`. |
| Who receives changes? | For a stored `Common` property with `Mutable`, choose exactly one of `NoSync` (independent values), `OwnerSync` or `PublicSync`. Leave all three off side-specific properties. |
| Can a client write back? | By default the server owns synchronized values. `ModifiableByClient` requires synchronization. `ModifiableByAnyClient` requires `PublicSync`. Both require `Mutable`. For an action with costs or permissions use a [validated request](../../how-to/mechanics/validated-action.md). |
| Can the server save it? | Add `Persistent` to a stored `Mutable` property on `Server` or `Common`. The entity itself must also be persistent. |
| Can a reference be absent? | `Nullable` applies to prototype or FixedType references. |
| Does the value name a script function? | Add `ScriptFuncType = callback(<result>, <arguments>)` to an `hstring` property on `Server` or `Common`. Server baking then rejects a name without a function of that signature. See [init scripts](../../how-to/content/prototype-format.md#init-scripts). |

`Source/Tools/MetadataBaker.cpp` and `PropertyRegistrar::RegisterProperty` in `Source/Common/Properties.cpp` validate these combinations. Native queries such as `IsServerOnly()`, `IsSynced()` and `IsTemporary()` describe the result. Do not copy `ServerOnly`, `Synced` or `Temporary` into declarations: an unknown flag stops the metadata bake with the file and line of the declaration. The Engine can also persist or synchronize its own `CoreProperty` values without granting scripts write access.

In `Source/Common/Properties.h`, the registrar owns the metadata and layout for one entity type. Each `Property` describes a field and its callbacks. Each entity has its own `Properties` storage, which may inherit a prototype base. `PropertyRawData` carries a value through conversion and callbacks.

Additional storage and callback rules apply.

- `NoDataBase` excludes a `Persistent` property from the server database while preserving its use in text and maps. With `FO_PERSISTENT_CRITTER_POSITION=OFF` (default `ON`), codegen applies this flag to the `CritterPosition` group of critter properties — `Hex`, `HexOffset`, `Elevation` and `Dir`.
- `NoPostSetter` refuses post-set callbacks: `Property::AddPostSetter` throws `Property does not accept post-setters`, so scripts of every backend cannot subscribe to such a property. The engine still adds its own callbacks, such as saving and synchronization, through `Property::AddQuietPostSetter` or by passing `ignore_restriction`. The flag marks the ID lists that the engine writes in the middle of its own changes: `Location.MapIds`, `Map.CritterIds`, `Map.ItemIds`, `Map.RemovedStaticItemIds`, `Critter.ItemIds`, `Item.InnerItemIds` and the `<Entry>Ids` list of a custom holder entry. It also marks `Game.LastEntityId`, whose save has to succeed before an ID of the new range is handed out.
- `Min` and `Max` declare the inclusive clamp range for a numeric scalar or plain numeric array.

### Renamed and removed fields

The server updates document keys individually. If a database document contains both the current top-level property name and an old alias, `MigrateDocument` and `LoadFromDocument` prefer the current key. Two old aliases resolving to the same property without that current key are an error. Duplicate resolved fields inside a `RefType` also fail.

Older documents can contain unknown keys. Loading skips them, including removed fields in nested `RefType` values and arrays. A top-level obsolete key may remain in storage. Rewriting an entire `RefType` drops its removed fields. Authored property text is stricter. `ApplyFromText()` rejects unknown names and duplicate resolved properties. It skips a retired name covered by an explicit `Remove` rule. Keep explicit [rename and removal rules](../../how-to/project/data-migrations.md) to carry values forward or retire names permanently.

## Base properties and overlays

An entity can read a default from its prototype and keep only local overrides in an overlay. When two entities of one kind differ, inspect the base, then the instance's own plain or complex data and any overlay entries. `CompareData()` can ignore temporary fields.

`StoreData(with_protected)` prepares a network snapshot. Both cache slots include `PublicSync` values. Only the protected slot includes `OwnerSync`. The filter uses `IsSynced()`, so side-specific fields, `NoSync` and unsynchronized constants stay out. Initial item snapshots apply this filter before sprite setup. Both sides therefore need matching prototype data for shared structure. `RemoveSyncedOverlayEntries()` lets restore replace synchronized overrides while preserving unrelated local values. See `PropertiesOverlayFiltersAndCopies` and `PropertiesOverlayPreservesUnsyncedLocalOverridesOnRestore` in `Source/Tests/Test_Properties.cpp`.

Proto-derived overlays keep the dense property index lazy: small overlays use a linear scan over their sorted entries, and `_overlayEntryIndex` is built only after the overlay entry count reaches the engine threshold. This avoids allocating an index sized to every registered property for the common low-entry overlay case while keeping dense lookup for larger overlays.

Overlay data offsets are naturally aligned. Each property gets an interior data alignment at registration (`Property::GetDataAlignment()`): plain values and POD arrays use the largest power of two dividing the base size (capped at `MAX_SERIALIZED_ALIGNMENT`), string arrays align to their u32 prefixes, ref-type payloads to `MAX_SERIALIZED_ALIGNMENT`, dicts to the strictest of their key/value/prefix alignments, and single strings stay byte-aligned. `AllocOverlayData` first best-fit searches freed holes and alignment paddings between existing entries and only extends the overlay tail (aligned) when no hole fits; `_overlayGarbageSize` tracks exactly the bytes inside the used range not owned by any entry, which lets the allocator skip the hole search when no hole can possibly fit. Capacity growth is re-evaluated after repacking because moving variable-size entries can shift the final aligned tail across the initially selected capacity boundary. Repack and rebuild-from-full lay entry data out in stable alignment-descending order, which minimizes padding (plain entries pack back-to-back; variable-size complex payloads may leave small aligned gaps accounted as garbage). The registrator's main POD block is aligned by construction (offsets are multiples of the property base size, section bases are multiples of 8), so `GetRawData()` always returns data aligned for its interior layout regardless of which storage backs it.

Complex property raw data also keeps its interior aligned. The layout contract lives in `Properties.h` and uses `alignment_for_size()`: inside a blob, every fixed-size item is placed at its natural alignment — u32 length/count prefixes at 4, POD keys/values/element runs at the largest power of two dividing their size (capped at `MAX_SERIALIZED_ALIGNMENT`), nested ref-type payloads at `MAX_SERIALIZED_ALIGNMENT`, ref-blob field payloads at the field's own data alignment; string bytes are unaligned, padding bytes are zero, and no padding follows the last item, so dict parsers still terminate on exact buffer exhaustion. All blob codecs mirror the same `align_up` steps: `PropertiesSerializer` (value/text), the AngelScript marshaling in `AngelScriptHelpers.cpp`, `DynamicRefTypeInstance` in `ScriptSystem.cpp`, the string-array codec in `Properties.h`, and the inbound validator in `ClientDataValidation.cpp` (which additionally rejects non-zero padding in untrusted client payloads). Since the blob start is aligned by storage and interiors follow the contract, fixed-size items can be read and written with direct typed access. Changing this layout is a client/server compatibility break: bump the compatibility version marker in `Common.h` and rebake resources.

`MAX_SERIALIZED_ALIGNMENT` (defined in `BasicCore.h`, currently 8) is the cap for this whole contract, chosen as a single compile-time constant rather than the platform-dependent `alignof(std::max_align_t)` (16 on x64 via `long double`, 8 on wasm) precisely so the serialized byte layout is identical on every target regardless of the platform's `max_align_t` or default `new` alignment. The contract stays sound only while every serialized scalar leaf fits within `MAX_SERIALIZED_ALIGNMENT`; because the layout later reads fixed-size items with direct typed access (`reinterpret_as<T>()`), an over-aligned leaf would produce a misaligned load (UB / sanitizer trap / hard fault on strict-alignment targets). This is pinned at compile time: the fundamental integer/float leaves are asserted in `BasicCore.h`, the hashed-string hash leaf in `Properties.h`, and every typed property accessor (`GetValue`/`GetValueFast`/`SetValue`) statically asserts `alignof(T) <= MAX_SERIALIZED_ALIGNMENT` at instantiation, so adding an over-aligned type (SIMD, `__int128`, `long double`, `alignas(16)`) anywhere on the serialized path fails the build instead of silently under-aligning. The current type grammar cannot express such a leaf — primitives are ≤ 8 bytes, `hstring` serializes as a 64-bit hash, and structs are compositions of those, so `alignof(struct)` never exceeds 8.

## Prototypes

`Source/Common/EntityProtos.h` defines prototype entities:

- `ProtoEntity` — base entity with `GetProtoId()` and `CollectionName`.
- `EntityWithProto` — mix-in for runtime entities that hold a reference to a `ProtoEntity`.
- `ProtoItem`, `ProtoCritter`, `ProtoMap`, `ProtoLocation` — typed prototype entities with their generated property wrappers.
- `ProtoCustomEntity` — custom prototype entity path.

Every thread reads prototypes without a lock, so nothing changes them after they are loaded. A script that writes a property of a prototype gets an exception. The same holds for a server `StaticItem`: one object stands for the item on every copy of its map.

`Source/Common/ProtoManager.*` owns prototype lookup and loading:

- `GetProtoItem()`, `GetProtoCritter()`, `GetProtoMap()`, `GetProtoLocation()`;
- generic `GetProtoEntity(type, pid)` and `GetProtoEntities(type)`;
- `AddProto()` for adding constructed prototypes;
- `LoadFromResources()` for loading baked/resource-backed prototype data.

Prototype loading is adjacent to resource baking. For authoring syntax, identity, inheritance, built-in property applicability, references, and migrations, see [Prototype Format](../../how-to/content/prototype-format.md) and its generated [property catalog](../../reference/prototype-format/properties.md). For baker orchestration, see [Baking Pipeline](../content-pipeline/baking.md).

## Inner entities and holders

Entities can hold other entities under named entries. Holder metadata lives in `EntityTypeDesc::HolderEntryDesc`:

- `TargetType` — what entity type the entry can hold;
- `Sync` — `NoSync`, `OwnerSync`, or `PublicSync`;
- `Persistent` — whether holder membership participates in persistence.

`Persistent` entries store children of persistent holders or Game; other entries stay temporary. Validate children and membership through unload/load. Critter children restore before `OnCritterPreLoad`; game callbacks restore or finish state.

On the server an entity leaves its old holder before it gets a new one: `ServerEntity::SetParent()` throws while the entity still has another holder.

Players receive the entities in a `PublicSync` entry of `Game` only when they log in. Later additions, changes and removals are not sent to players who are already online.

The common persistent fields `CustomHolderId` and `CustomHolderEntry` let custom entities record holder relationships. Custom types register all three common fields at the same indices as exported types, so `MakePersistent()` records explicit persistence on a custom entity like on any other entity. `EntityManagerApi` provides custom-entity creation, lookup, and destruction hooks:

- `CreateCustomInnerEntity()`
- `GetCustomEntity()`
- `DestroyEntity()`

A custom entity is published into the global registry only after its holder linkage is complete. Both publication paths — `EntityManager::CreateCustomInnerEntity()` and the inner-entity load path — bind the parent link, the nearest holder's `EntityLock` (or the engine's lock for engine-held entries), and `CustomHolderEntry` / `CustomHolderId` **before** calling `RegisterCustomEntity()`, which validates exactly that linkage and requires the holder lock to be held by the current thread. Registering first and linking afterwards would make the entity globally reachable while it still carries no lock. A custom entity never gets a lock of its own: it uses the lock of its holder and keeps the entity that this lock belongs to in memory.

That holder lock comes from whoever drives the publication. A runtime `CreateCustomInnerEntity()` runs under the caller's prepared cover. For an engine-held entry it takes the Game lock itself, but a script still needs `Game.Lock()`, because the script bridge checks the holder first. The world loader captures each fresh location/map/critter/item before descending into its inner entities. The engine singleton is the one holder that pre-exists the load, so `EntityManager::LoadEntities()` takes the engine's singleton lock itself around the engine-held inner-entity pass and releases it before restoring locations.

When changing holder behavior, inspect server/client entity managers and persistence paths in addition to `Entity.*`.

## Events and time events

`FO_ENTITY_EVENT(Name, Args...)` creates an `EntityEventWrapper` member. Event callbacks are priority-ordered and return `Entity::EventResult`:

- `ContinueChain`
- `StopChain`

Only a callback with an explicit result decides the chain: it stops it by returning `StopChain` or by throwing. A callback subscribed without one always returns `ContinueChain`; `Entity::FireEvent` reports a `StopChain` from it as a contract violation. A native subscriber that vetoes an event sets `EventCallbackData::HasExplicitResult`.

`EntityEventWrapper::Fire()` builds native call data differently for global and non-global entities: non-global events inject the entity as the first argument.

`Entity::TimeEventData` stores scheduled script callbacks, fire time, repeat duration, and script data. Entities that support time events are declared with the `HasTimeEvents` metadata flag in the `ExportEntity` annotations.

`TimeEventManager::CancelAllForEntity()` clears the entity's runtime time-event state before notifying the external dispatcher. A standard exception from one cancellation hook is reported independently and does not prevent the remaining cancellation notifications; the operation itself is `noexcept` so teardown cannot escape with half-notified timer state.

`StartTimeEvent()` rejects both destroyed and destroying entities, so finish or cancellation callbacks cannot re-arm work after entity teardown has started.

External dispatchers may measure a scheduled delay with a clock that advances differently from the engine frame clock, for example while `Common.DebugFrameTimeCapMs` clamps the frame time of a debugger or no-networking run. `TimeEventManager::FireAndAdvance()` rechecks the stored engine-clock `FireTime` before invoking script; an early dispatcher wake returns the remaining delay and keeps the callback pending.

## Releasing explicit critter persistence

`Critter.ReleaseExplicitPersistence(Map map)` releases a critter's explicit
persistence request while respecting its actual current map. The caller covers
the critter, the supplied map and every persistent child before the call. The
method validates that the supplied map is the current parent, that `MapId`
matches, and that the map contains this exact critter. It does not acquire
missing cover, relocate an entity or use a global-map fallback.

On a persistent current map, the method clears only the critter's
`ExplicitlyPersistent` flag. The body and its inventory keep their existing
database records and identities; independent explicit descendant requests remain
unchanged. On a temporary map, releasing the request uses the existing recursive
demotion path. A descendant with its own explicit request rejects that demotion
before any mutation. Other holder and `MakePersistent` semantics are unchanged.

The return type is `void`: normal return means the request was released or was
already absent. An already-released call validates the same entity graph and
otherwise changes nothing. Precondition rejections for a wrong map, unmapped
critter, missing cover or independent persistent descendant preserve flags,
membership and database records.
Precondition validation precedes the flag write. The ordinary property setter
and post-setter callbacks remain active. After that callback boundary, the method
revalidates lifetime, cover, exact map membership and independent descendant
intent before demotion. A callback can neither destroy nor relocate the entity, because
the write comes from native code, but it can change properties; a later
exception signals that release did not complete nominally and leaves the valid
state produced by that callback. This is the existing lifecycle `Basic`
guarantee, not rollback. Only precondition rejection promises unchanged state.
Ownership of the request remains the caller's responsibility: the Engine does
not identify which gameplay subsystem acquired it.

`CritterExplicitPersistenceRelease` in `Source/Tests/Test_EntityLifecycle.cpp`
checks real database membership and rejection controls.
`CritterExplicitPersistenceReleaseSurvivesHolderRestart` uses a file-backed JSON
holder across two server instances and checks the original body and item IDs.
An individual `UnloadCritter` is a different operation: it makes a critter with
only inherited persistence explicitly persistent before the critter leaves the map.

## Serialization relationships

Entity state is serialized through property data, not by hand-copying entity fields:

- raw binary property snapshots: `Entity::StoreData()` / `RestoreData()` and `Properties::StoreData()` / `RestoreData()`;
- full property data: `Properties::StoreAllData()` / `RestoreAllData()`;
- text/document conversion: `Properties::SaveToText()`, `ApplyFromText()`, and `PropertiesSerializer.*`.

When text/document loading converts numeric property values, the serializer rejects values that do not fit the target primitive width instead of wrapping or producing infinity.

The binary restore paths (`RestoreData`, `RestoreAllData`) likewise validate the snapshot against the registrator layout before copying: property indices outside the registrator table, oversized blocks, and out-of-bounds POD `(start_pos, len)` sections are rejected with a throw rather than written, so a corrupted or hostile snapshot fails closed instead of overflowing the property storage.

Persistence backends store `AnyData::Document` records. For database commit/recovery details, see [Persistence](../persistence/).

## Tests to inspect

Relevant tests include:

- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntityProtos.cpp`
- `Source/Tests/Test_LocationAndEntityMgmt.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- property/metadata tests such as `Test_Properties.cpp` and `Test_EngineMetadata.cpp` when available in the checkout.

## Change routing

- Entity base, events, holders, time-event storage: `Source/Common/Entity.*`.
- Generated property wrapper classes: `Source/Common/EntityProperties.*`.
- Prototype entity classes: `Source/Common/EntityProtos.*`.
- Prototype lookup/loading: `Source/Common/ProtoManager.*`.
- Property storage and flags: `Source/Common/Properties.*`.
- Property document/text conversion: `Source/Common/PropertiesSerializer.*`.
- Generated metadata and registration: [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).
- Persistence: [Persistence](../persistence/).
- Network replication and command buffers: [Networking](../authority-and-networking/).

## Validation checklist

1. Build the smallest target that compiles generated entity/property code.
2. Run entity lifecycle/prototype tests relevant to the changed type.
3. Run property/metadata tests when property flags, registration, or serialization changes.
4. If a property is synced, validate client/server replication paths and update [Networking](../authority-and-networking/) if behavior changes.
5. If a property is persistent, validate database save/load paths and update [Persistence](../persistence/) if behavior changes.
6. If a property or method is script-visible, validate generated script API and update [Nullability.md](../../../Nullability.md) where applicable.

## Value migrations and map overrides

Value migrations use `MigrationRule Property <Owner> Transform <Property> <Function>` on an existing Persistent property. `PropertiesSerializer::MigrateDocument` stages detached values against the unchanged original database document before entity property loading; successful changed fields enter the database queue after all callbacks finish. Stored-name rules use `Property <Owner> Rename <Old> <New>` with an existing destination. The canonical key wins when both names exist. See the [Managed C# document migration contract](../../how-to/scripting/managed-csharp.md#document-property-migrations). Use `///@ MigrationRule Property Critter Remove MyPropOld` without a replacement to retire a deleted property. Metadata finalization and baking reject a property still declared under that name on the same owner, including RefType fields. Document and property-text loading skip its old value; historical top-level database keys may remain. Keep the rule as a permanent name tombstone. Property and Proto share the action grammar: Rename/Transform have five parts and Remove has four; an extra Remove argument is rejected.

AngelScript binds the same rules with `T&inout` and `const DatabaseDocument&inout`; see [its migration contract](../../how-to/scripting/style-and-refactoring.md#document-migrations).

Dynamic map authoring must not override stored Common or Client configuration that has no existing synchronization channel. The map authoring validator compares effective values with the prototype, including zero/false/empty values and constant project properties without `Persistent`. See [map property overrides](../../how-to/content/map-format.md#property-overrides).

Item `NoBlock`, `ShootThru`, and `LightThru` updates recache the complete registered client footprint, including nondrawn mesh cells and expanded prototype lines.
