---
layout: default
title: Persistence
locale: en
document_id: persistence
permalink: /Docs/en/explanation/persistence/
---

# Persistence

**The default `Server.DbStorage` is `Memory`** (`Source/Common/Settings.inc`). An unload and reload can work in the same process while a restart loses the entire database. For a first restart test, use a build with `FO_DATABASE_JSON` and an isolated `JSON <directory>` shared by both runs. Follow the [two-phase sandbox test](../../how-to/mechanics/persistent-state.md#test-route).

If a value disappears, trace [the entity and its property](#relationship-to-entity-state) before debugging [the commit queue](#commit-queue). For recovery after a failed write, inspect [both operation logs](#recovery-logs-and-panic-policy). For a planned restore, distinguish [database snapshots and server snapshots](#backend-consistent-snapshots).

`DataBase-Json.cpp` uses `fs::write_file` to publish a complete JSON record on insert or update. The helper stages each record in a unique sibling file. SQLite snapshot restore uses the same atomic helper for its scratch database before opening it for restore.

## Ownership model

The engine owns the reusable database abstraction, backend implementations, and source-backed recovery boundaries. [Backup and Recovery](../../how-to/release/backup-and-recovery.md) defines the provider-neutral backup/restore procedure; an embedding project owns deployment choices, connection strings, provider tooling, schedules, retention, RPO/RTO, data migration policy, and production authority.

Do not put live credentials, production connection strings, or host-specific recovery steps in this engine document.

## Graceful shutdown and entity ownership

Persistent entity-holder properties describe durable ownership. `ServerEngine::Shutdown` must leave those IDs and custom-entity documents intact. `EntityManager::DestroyAllEntities` clears runtime inner references while the registry still retains every entity, then drops parent links and registry ownership. This is distinct from ordinary `DestroyCustomEntity`, which updates holder IDs and deletes documents. The distinction applies to Game-owned trees and custom children of standard holders alike. `ServerShutdownPreservesPersistentCustomEntityTreesAcrossRestarts` exercises the boundary through two real file-backed restarts; a live-world read before shutdown is not durability evidence.

## Public database facade

`Source/Server/DataBase.h` defines the public facade `DataBase`. It wraps a `DataBaseImpl` backend and exposes collection/document operations:

- state/metrics: `InValidState()`, `GetDbRequestsPerMinute()`, `GetDbRequestsTotal()`;
- enumeration: `GetAllIds()`, `GetAllIntIds()`, `GetAllStringIds()`;
- reads: `Get()`, `GetMany()`, `Valid()`;
- writes: `Insert()`, `TryInsert()`, `Update()`, `UpdateFields()` (several fields of one record as one change), `CompareExchange()`, `Delete()`;
- exchange in shared storage: `CompareExchangeStored()`;
- commit control: `StartCommitChanges()`, `WaitCommitChanges()`, `ClearChanges()`;
- backend snapshot: `CreateSnapshot()` and `RestoreSnapshot(bytes)`;
- debug UI: `DrawGui()`.

`ConnectToDataBase()` constructs the facade from settings, connection info, collection schemas, and a panic callback. JSON and `SQLite` use the trimmed entire remainder after the provider name as their storage directory, so `JSON C:/Game Data/world` and `SQLite C:/Game Data/world` preserve internal spaces. Do not put literal quote characters around that remainder. Empty directories fail; Memory and Mongo retain their token grammar.

`GetMany(collection, ids)` reads several records of one collection through one backend `GetRecords()` request and returns documents aligned with the requested ids: a missing record produces an empty document and a repeated id repeats the same result. Each document follows the `Get()` contract, with pending commit operations overlaid; only a record committed during the batch read is fetched again. A commit stops being overlaid when its backend write completes and it leaves the pending queue. If that occurs after a read fetched the old record but before it checked the queue, the affected record is fetched again; unaffected records are not. `Get()` itself uses the same path for one id.

A failed write moves its change from the queue to the pending log, where a read or a listing does not see it. Both therefore throw while the backend is failed, including when the failure happens after they started.

Active readers share a record generation, with each backend request capturing its own expected generation. Commit advances it under the same lock that removes the pending operation. Another reader cannot replace an invalidated read's evidence of that commit. The tracking entry is removed only when its last reader leaves, so completed historical records do not accumulate. `DataBaseConditionalReadCannotBorrowAnotherReadersCommitMarker` pins the two-reader/commit ordering as well as CAS refusal of the old value.

`GetAllIds(collection)` and its typed `GetAllIntIds()` / `GetAllStringIds()` variants enumerate backend keys with pending inserts and deletes overlaid in queue order, matching what `Get()` can read. A pending delete removes a listed key; a pending insert adds it. If an insert or delete for that collection commits while backend keys are being listed, the listing is retried. Updates do not change the key set. `DataBaseGetAllDocumentIdsAppliesPendingInsertsAndDeletes` and `DataBaseGetAllDocumentIdsRelistsKeysCommittedDuringListing` cover the overlay and concurrent commit.

## Conditional mutations

`TryInsert(collection, id, document)` returns `false` when the logical record already exists. `CompareExchange(collection, id, key, expected, desired)` changes an existing field only when its typed value equals `expected`; a missing record, missing field or mismatch returns `false` without queuing a write. Both include pending inserts, updates and deletes in the condition. Invalid collection/key types, empty insert documents and non-finite desired values still throw.

One producer mutex per `DataBaseImpl` holds the condition check and enqueue together and serializes them with ordinary inserts/updates/deletes, `RestoreSnapshot()` and `ClearChanges()`. The commit thread takes only its existing queue/backend locks. A `true` result means an operation entered the logical queue, not that it was durably committed: `StartCommitChanges()` enables processing and `WaitCommitChanges()` retains its existing failure/recovery limits. This is neither a cross-instance/cross-process transaction nor a backend-native Mongo/SQLite compare-and-swap. Consumers must keep a single owning instance for records needing this guarantee, or use the stored exchange below.

Server scripts expose `Game.DbTryInsertRecord(collection, id, keyValues)` and `Game.DbCompareExchangeRecordString(collection, id, key, expected, desired)` for both integer and string ids. These string-field methods validate collection/id, nonempty insert values/key and UTF-8 before delegating to the shared database path. They require no live entity cover. Existing `DbInsertRecord` duplicate-error behavior is unchanged.

### Exchange between server processes

`CompareExchangeStored(collection, id, key, expected, desired)` replaces one string field in the storage itself. Use it when several server processes share one database and a record must have a single owner. `true` means the storage holds `desired`. `false` means the storage holds another value and nothing changed.

An empty `expected` matches a missing record, a missing field and an empty string. The exchange creates a missing record. An empty `desired` releases the owner and keeps the record. A field of another type never matches.

The call first waits until every change queued before it reaches the storage. A process that sees a released owner therefore also sees all data written before the release. The exchange itself never enters the commit queue or the operation log. A replay after a failure would overwrite an exchange made meanwhile by another process.

The call throws `DataBaseException` before `StartCommitChanges()`, on a failed backend and on a storage error. After a storage error the outcome is unknown and the database enters its normal failure and recovery path. Read the record again after recovery before relying on either value.

Mongo decides the winner in one server-side update. SQLite uses a `BEGIN IMMEDIATE` transaction and waits up to five seconds for another writer. JSON and Memory exchange atomically only inside one process, so one process must own such storage.

The exchange protects the field, not the rest of the data. Each process must still write only the records it owns, and entity ids must not collide between processes.

Server scripts call `Game.DbCompareExchangeStoredString(collection, id, key, expected, desired)` with an integer or string id. The call blocks until the storage answers, so keep it out of frequent paths.

### Servers sharing one database

Several server processes may use one Mongo or SQLite database when each owns a separate part of it. Three settings separate them:

| Setting | Meaning |
| --- | --- |
| `Server.GameRecordId` | Record of the `Game` collection that holds the global properties and the inner entities of `Game`. Default `1`. |
| `Server.EntityIdFloor` | Lowest entity id of the server. Default `0`. |
| `Server.EntityIdLimit` | Exclusive upper bound of its entity ids. `0` leaves the range open. |

Give every process its own `GameRecordId` and a range that does not overlap the others. Set `Server.EntityStartId` inside the range. Startup fails with `ServerInitException` when `GameRecordId` is not positive or `EntityStartId` lies outside the range. The record id and the range must not change after the server has stored data.

A server allocates ids only inside its range and throws when the range is exhausted. It loads persistent locations only inside the range, so each process restores its own world. An entity of another range that a script loads by id keeps that id and does not move the allocation.

On startup a server reads the other `Game` records and takes the latest stored synchronized time. A world therefore never reads a time written by another world as the future at the moment it starts. History record ids start above `EntityIdFloor`. A snapshot restore skips both steps.

The settings separate identities only. Database collections stay shared. The project decides which process writes each record, for example with the [exchange above](#exchange-between-server-processes).

## Collections and keys

The database layer stores `AnyData::Document` values in named collections.

`DataBaseImpl` validates documents recursively before queuing inserts or updates and rejects non-finite `Float64` values in nested documents and arrays. JSON and BSON conversion applies the same rule in both directions, so invalid floating-point data fails at the persistence boundary instead of entering storage or runtime state.

Core types:

- `DataBaseKeyType` — `IntId` or `String`.
- `DataBaseStringKeyEscaping` — `Raw`, `File`, or `Hex`.
- `DataBaseKey` — `variant<ident_t, string>`.
- `DataBaseCollection` — map from `DataBaseKey` to `AnyData::Document`.
- `DataBaseCollectionSchema` — pair of collection name and key type.
- `DataBaseCollectionSchemas` — list of collection schemas used at initialization.

`DataBaseImpl::ValidateCollectionKey()` enforces that collection schemas and record IDs agree. When adding a new persistent collection, add the schema at the server/entity-manager layer and validate all backend implementations.

## Backend interface

`DataBaseImpl` is the backend base class. Backends must implement:

- `GetStringKeyEscaping()`;
- `GetAllRecordIds()`;
- `EnsureCollection()`;
- `GetRecord()`;
- `InsertRecord()`;
- `UpdateRecord()`;
- `DeleteRecord()`;
- `CompareExchangeRecord()`, atomic against other processes when the storage allows it. The default field rule is shared as `ExchangeDocumentField()`.

Backends can override:

- `GetRecords()` for a batched read. Mongo uses `_id: {$in: [...]}` chunks of at most 1000 ids with matching batch size/limit, SQLite uses one `key IN (...)` statement per 1000 ids, and Memory/JSON read the batch under one storage lock. The base implementation falls back to one `GetRecord()` per id;
- `CreateSnapshotData()` and `RestoreSnapshotData()` when the backend can represent its whole content as bytes;
- `TryReconnect()`;
- `DrawGui()`;
- test hooks such as `OnCommitOperationWrittenToOpLog()` and `OnPendingChangesRestored()`.

Provider factories live in adjacent guarded headers and source pairs:

- `DataBaseMemory::Create()` in `DataBase-Memory.h`, always available;
- `DataBaseJson::Create()` in `DataBase-Json.h`, with `FO_DATABASE_JSON`;
- `DataBaseSQLite::Create()` in `DataBase-SQLite.h`, with `FO_DATABASE_SQLITE`;
- `DataBaseMongo::Create()` in `DataBase-Mongo.h`, with `FO_DATABASE_MONGO`.

`DataBase.cpp` owns dispatch, commit/recovery, keys and metrics. It includes every provider header unconditionally; a disabled provider has no declarations or implementation. `DataBaseSerialization.h/.cpp` owns the neutral JSON/CBOR document conversion. See [component selection](../../how-to/build/project-configuration.md#optional-native-components).

## Commit queue

Writes are represented as commit operations:

- `Insert`
- `Update`
- `Delete`

`DataBaseImpl` queues pending commit operations and processes them through commit-thread machinery:

- `StartCommitChanges()` schedules/starts commit processing;
- `WaitCommitChanges()` waits for the queue to drain, or returns early with an error in the log when the backend fails;
- `ClearChanges()` clears pending state, except that the backend may still finish the change it is already writing;
- `CommitNextChange()` applies one operation;
- `CommitThreadEntry()` runs the background loop.

The public `DataBase` facade forwards write calls into this machinery. Backend write implementations should remain focused on durable record operations, while shared logic handles scheduling, operation logs, panic/retry policy, and metrics.

## Backend-consistent snapshots

`DataBase::CreateSnapshot()` returns the whole database content as bytes and `RestoreSnapshot(bytes)` puts such a content back. The database never names a file, creates a directory, or decides where a snapshot lives: storing the bytes is the caller's business. Shared `DataBaseImpl` logic requires an active commit thread for a capture, drains the pending commit queue, rejects a failed backend, then blocks new `Insert()` / `Update()` / `Delete()` producers until the backend operation returns or throws. A restore requires an already drained queue and blocks producers the same way. Concurrent snapshot operations serialize. Reads may continue, subject to the backend's own storage lock.

A backend without a byte representation throws `DataBaseException` in both directions, so an unsupported backend fails loudly instead of returning an empty snapshot. These operations do not select slot names, publish packages, write manifests, capture Engine/runtime state, or authorize a save; those policies belong to the embedding session controller. The caller must first stop gameplay/runtime producers and materialize any exact state that needs to enter the commit queue.

`DbSQLite::CreateSnapshotData()` serializes the database with `sqlite3_serialize()` while holding the source storage lock, so the bytes are the exact page image the database would have on disk with WAL content folded in. `RestoreSnapshotData()` writes those bytes to a scratch file `Storage.snapshot-restore` in the storage directory, opens it read-only and copies it into the live storage with the online-backup API. The scratch file is removed afterwards. A deserialized in-memory source would not work, because copying into a WAL destination needs the file of the source.

`ServerEngine::CreateSnapshot()` composes these bytes with format-4 runtime state under whole-world quiescence. Named time events, their issued-id boundary and restorable movements (including leases) are serialized; delegate callbacks, unfinished script work and unsupported owners block capture. Native projects can add eligibility diagnostics for their own state. See [server pause and snapshots](../runtime/server.md#initialization-and-server-jobs) for ownership, restore ordering and strict format validation. This remains separate from atomic slot publication and does not serialize transport or arbitrary project memory.

`DataBaseSnapshotDrainsAndBlocksNewProducers` pins the shared commit/producer barrier. `SQLiteDataBaseSnapshotRoundTripsThroughBytes` pins pending-write inclusion, later-source-mutation exclusion, a restore that survives a reconnect, loading the same bytes into another storage, and rejection of empty or damaged bytes.

## Recovery logs and panic policy

`DataBaseImpl::RecoveryLogHandle` owns an operation-log file:

- `GetPath()`;
- `GetLinesCount()`;
- `GetTextSize()`;
- `GetContent()`;
- `Append()`;
- `Truncate()`.

`DataBaseImpl` can keep pending and committed change logs:

- `_pendingChangesLog`
- `_committedChangesLog`

When operation logging is enabled, `DataBase.OpLogPath` must be non-empty. The configured path owns the pending log; the committed-progress path is derived by replacing `.oplog` with `-committed.oplog`. `InitializeOpLogs()` does not enforce that suffix, so keep the conventional `.oplog` name and verify that the derived path is distinct rather than relying on an arbitrary filename.

Recovery requires the committed log to be an exact prefix of a nonempty pending log, and resumes at that prefix boundary. Once every command has durable progress, cleanup truncates and syncs the pending log **before** truncating the committed log. An empty pending log marks a retired generation: a surviving committed log is interrupted cleanup, not commands to replay. Startup and in-process reconnect finish that cleanup (syncing the empty pending log again first) before reusing the pending journal. A longer or mismatched progress log is still an error when pending commands remain. If truncation or sync fails in-process, the cleanup phase remains latched; failed-backend commits must finish it before appending new pending commands, so a new generation cannot inherit the previous progress prefix.

This ordering keeps progress available if pending retirement fails or the process stops before it becomes durable. It does not automatically repair journals left by the old committed-first cleanup order: a nonempty pending log with missing progress may still need operator recovery from a consistent backup. Do not discard either journal to force startup. Before rolling back to a runtime that lacks retired-generation handling, let recovery finish and stop the server with both logs empty; otherwise that runtime rejects the progress-only cleanup state.

Recovery/panic settings include:

- `_pendingChangesPanicThreshold`
- `_panicShutdownTimeout`
- `_reconnectRetryPeriod`
- `_panicCallback`

Relevant methods:

- `InitializeOpLogs()`;
- `RestorePendingChanges()`;
- `StartPanic()`;
- `TryReconnect()`.

While commits are active, a failed read wakes the commit thread, so an idle database reconnects without waiting for the next write. `DataBase.ReconnectRetryPeriod` spaces out failed attempts. A panic releases the callers of `WaitCommitChanges()` and `CreateSnapshot()`. The changes still queued at that moment are not saved, and stopping the commit thread does not retry them.

When changing commit durability, validate failed-write recovery and pending-log restoration, not only successful writes.

## Backend-specific notes

- JSON backend: file/directory-oriented storage and string-key escaping suitable for filesystem paths. A listing throws when it cannot open the directory of the collection.
- SQLite backend: enabled only when the build has `FO_DATABASE_SQLITE`, which is server-only — clients link no embedded database. Every collection is a table inside one `Storage.sqlite` file, journalled in WAL mode, SQLite allocates through the engine memory system via `SQLITE_CONFIG_MALLOC`, and `CreateSnapshot()` returns the serialized page image rather than copying the live files.
- Mongo backend: enabled only when the build has `FO_DATABASE_MONGO`; only this provider owns the BSON conversion and allocator setup, in `DataBase-Mongo.cpp`. A server error while a record is read for replay fails the recovery; it does not pass for a missing record.
- Memory backend: useful for tests and non-durable runtime paths.

`DocumentToBson()` and `BsonToDocument()` are private Mongo helpers. JSON uses ordinary JSON text and SQLite uses CBOR BLOBs through `DataBaseSerialization`. `GetDbKeyType()` reports whether a runtime key is integer- or string-backed.

## Storage formats and upgrade boundary

JSON files contain ordinary UTF-8 objects; SQLite record BLOBs contain CBOR objects. Both preserve signed Int64 (including limits and values above 2^53), finite Float64, Bool, String, Array and Dict, including embedded NUL in strings/keys. Null/binary, unsigned overflow, non-object roots, malformed/truncated input and trailing CBOR bytes fail. Limits: 64 MiB per record and 64 nesting levels. CBOR SAX validation checks types/depth/declared lengths before DOM allocation; validation precedes writes.

Use empty JSON/SQLite storage: old EJSON/BSON has no reader/converter. Preserve old binaries/storage for rollback. Mongo BSON/Memory semantics and SQLite tables/keys/WAL/snapshots remain unchanged; Engine snapshots require metadata/binaries matching the current compatibility marker in `Source/Common/Common.h`. [Components](../../how-to/build/project-configuration.md#optional-native-components) defines provider selection; [backup/recovery](../../how-to/release/backup-and-recovery.md) defines consistent sets. Guarded `Test_DataBase.cpp` checks codecs, reopen/update/delete and recovery.

## Relationship to entity state

### A counter across two server processes

Follow `VisitCount` in `Examples/MechanicsSandbox/Scripts/Tests/Test_PersistentState.fos`. The test writes three visits **before** calling `map.GetLocation().MakePersistent(true)`. The second server finds the same count on a creature restored with the map. Here is why the order works.

1. **Live state.** `Persistent` on the [property](../entity-and-property-model/index.md#property-runtime) makes it eligible for storage. While the critter is temporary, assigning the counter changes its live value. `ServerEngine::OnSaveEntityValue` in `Source/Server/Server.cpp` skips the database update.
2. **First record.** `EntityManager::MakePersistentRecursive` in `Source/Server/EntityManager.cpp` visits persistent children before their holder. It queues an insert for each newly persistent entity and updates the holder's restore index. The critter document now carries the count. `IsPersistent()` reports the entity's state, even while the insert is pending.
3. **Later writes.** A changed counter on that persistent critter now queues a field update. Database reads can already see pending writes. A successful read, a client update or a reply to the player cannot certify a durable commit.
4. **Restart.** The server follows the saved holder IDs. `LoadEntityDoc` handles migration, then `LoadCritter` constructs from the current prototype, applies the document and restores inventory and inner entities. On success, `OnCritterPreLoad` runs before map attachment. At initialization, `OnCritterInit` receives `firstTime == false`. Initializing the counter unconditionally here would erase the restored value. [Compare the hooks on each load path](../../how-to/mechanics/persistent-state.md#persistence-and-migration).

A failed critter restore reports the error and avoids saving holder ID lists pruned to the partial graph. A missing child can therefore be restored on a retry. Successful pre-load handlers and explicit migrations can still write changes.

### Why changing a prototype can change an old save

`StoreEntityDoc` records the prototype ID. `PropertiesSerializer::SaveToDocument` in `Source/Common/PropertiesSerializer.cpp` omits fields equal to that prototype. Without a base, it omits all-zero plain values and empty complex payloads. Later property updates write the changed key individually, even when returning to the prototype value.

Suppose the prototype starts with a count of zero. Compare these old saves before changing its default to five.

| Old document | Count after reload with the new prototype |
| --- | --- |
| Key omitted at insertion | 5, inherited from the current prototype |
| Explicit zero after a change back to zero | 0, read from the document |
| Stored count of three | 3, read from the document |

This is a migration test to add when a default changes. A property `Transform` runs on a stored key, so it cannot initialize a missing key by itself. Decide how old entities should behave and [test the migration](../../how-to/project/data-migrations.md) with both sparse and explicit records. The native tests `PropertiesSaveToDocumentSkipsDefaultAndBaseValues` and `DocumentMigratorsUseOriginalContextAndCommitTogether` cover serialization and migration staging in `Source/Tests/Test_Properties.cpp`.

## Metrics and diagnostics

`GetDbRequestsPerMinute()` reports recent database request volume using per-second buckets; a batch counts once per backend `GetRecords()` call, regardless of its record count. Backend failures and reconnect attempts are tracked in `DataBaseImpl` state.

`DrawGui()` is available at both facade and backend levels for debug/inspection UI.

## Tests to inspect

Relevant tests include:

- `Source/Tests/Test_DataBase.cpp`
- entity-management tests such as `Test_LocationAndEntityMgmt.cpp` when persistence affects saved entities;
- backend-specific tests when enabled by build options.

The hidden `MongoDataBaseRecoversAfterIsolatedServerRestart` test requires `FO_TEST_MONGO_URI` (loopback) and `FO_TEST_MONGO_CONTROL` (an isolated writable directory). A coordinator waits for `ready`, stops its owned mongod, writes `stopped`, waits for `spilled`, restarts that instance and writes `restarted`; `complete` confirms replay and reopen.

The hidden `MongoDataBaseExchangeHasOneWinnerAcrossConnections` test requires only `FO_TEST_MONGO_URI` of a disposable instance.

## Change routing

- Public facade and shared commit/recovery logic: `Source/Server/DataBase.h` and `Source/Server/DataBase.cpp`.
- JSON backend: `Source/Server/DataBase-Json.cpp`.
- SQLite backend: `Source/Server/DataBase-SQLite.cpp`.
- Mongo-only BSON allocator/conversion: `Source/Server/DataBase-Mongo.cpp`, `InitializeBsonMemory()`, `DocumentToBson()`, and `BsonToDocument()`; Mongo-specific operations stay in `Source/Server/DataBase-Mongo.cpp`.
- Memory backend: `Source/Server/DataBase-Memory.cpp`.
- Entity/property serialization: [Entity Model](../entity-and-property-model/) and `PropertiesSerializer.*`.
- Build feature toggles: [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).
- Backup sets, oplog limits, isolated restore, and disaster-recovery drills: [Backup and Recovery](../../how-to/release/backup-and-recovery.md). Deployment stop/rollback sequencing: [Release Operations](../../how-to/release/operations.md). Provider choice, schedules, retention, RPO/RTO, concrete migrations, and production authority remain project-owned.

## Validation checklist

1. Run `Source/Tests/Test_DataBase.cpp` or the embedding project's equivalent database test target.
2. Validate insert, update, delete, get, valid, and ID enumeration for every affected backend.
3. Validate integer-key and string-key collections when changing key handling.
4. Validate commit queue drain with `StartCommitChanges()` / `WaitCommitChanges()`.
5. Validate operation-log restore after a simulated failed commit when durability/recovery behavior changes.
6. Validate that an enabled `DataBase.OpLogPath` is non-empty and that replacing `.oplog` with `-committed.oplog` produces a distinct committed-log path.
7. For snapshot changes, prove pending changes are included, later source mutations are excluded, a restore survives a reconnect, the same bytes load into another storage, and empty or damaged bytes are rejected.
8. Validate entity save/load paths when persistent property semantics change.
9. Never put production credentials or live connection strings into repository docs or tests.
