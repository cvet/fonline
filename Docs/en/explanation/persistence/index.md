---
layout: default
title: Persistence
locale: en
document_id: persistence
permalink: /Docs/en/explanation/persistence/
---

# Persistence

This document explains the server-side database abstraction, the contract every storage keeps, the collection/key model, commit queue, conditional changes, record marks, entity id blocks, backend-consistent snapshots, recovery logs, and backend implementations.

Use it when changing `Source/Server/DataBase*`, `Source/Server/IdSequence.*`, database settings, entity save/load code, or persistence tests.

`DataBase-Json.cpp` publishes complete inserted and updated JSON records through `fs::write_file`, which stages each record in a unique sibling file. SQLite snapshot restore uses the same atomic helper for its unpublished scratch database before opening it for restore.

## Ownership model

The engine owns the reusable database abstraction, backend implementations, and source-backed recovery boundaries. [Backup and Recovery](../../how-to/release/backup-and-recovery.md) defines the provider-neutral backup/restore procedure; an embedding project owns deployment choices, connection strings, provider tooling, schedules, retention, RPO/RTO, data migration policy, and production authority.

Do not put live credentials, production connection strings, or host-specific recovery steps in this engine document.

## Graceful shutdown and entity ownership

Persistent entity-holder properties describe durable ownership. `ServerEngine::Shutdown` must leave those IDs and custom-entity documents intact. `EntityManager::DestroyAllEntities` clears runtime inner references while the registry still retains every entity, then drops parent links and registry ownership. This is distinct from ordinary `DestroyCustomEntity`, which updates holder IDs and deletes documents. The distinction applies to Game-owned trees and custom children of standard holders alike. `ServerShutdownPreservesPersistentCustomEntityTreesAcrossRestarts` exercises the boundary through two real file-backed restarts; a live-world read before shutdown is not durability evidence.

## Public database facade

`Source/Server/DataBase.h` defines the public facade `DataBase`. It wraps a `DataBaseImpl` backend and exposes collection/document operations:

- state/metrics: `InValidState()`, `IsShared()`, `GetOldWritesTime()`, `GetQueueState()`, `GetDbRequestsPerMinute()`, `GetDbRequestsTotal()`;
- enumeration: `GetAllIds()`, `GetAllIntIds()`, `GetAllStringIds()`;
- reads: `Get()`, `GetMany()`, `Valid()`;
- queued writes: `Insert()`, `Update()`, `UpdateFields()` (several fields of one record as one change), `Delete()`;
- [conditional changes](#conditional-mutations): `TryInsert()`, `TryUpdate()`, `TryDelete()`, `CompareExchange()`, `AdvanceCounter()`, `RewindCounter()`;
- [record marks](#record-marks): `GetWriterNumber()`, `RaiseWriterNumber()`, `GetRecordMark()`, `GetKnownMark()`, `MarkRecords()`, `SetRefusalCallback()`;
- [steps of a start](#steps-of-a-start): `InitializeOpLogs()`, `RestorePendingChanges()`;
- commit control: `StartCommitChanges()`, `WaitCommitChanges()`, `ClearChanges()`;
- backend snapshot: `CreateSnapshot()` and `RestoreSnapshot(bytes)`;
- debug UI: `DrawGui()`.

`ConnectToDataBase()` constructs the facade from settings, connection info, collection schemas, and a panic callback. JSON and `SQLite` use the trimmed entire remainder after the provider name as their storage directory, so `JSON C:/Game Data/world` and `SQLite C:/Game Data/world` preserve internal spaces. Do not put literal quote characters around that remainder. Empty directories fail; Memory and Mongo retain their token grammar. The function connects and creates the missing collections, and nothing else: the recovery log is a matter of the [steps of a start](#steps-of-a-start).

`GetMany(collection, ids)` reads several records of one collection through one backend `GetRecords()` request and returns documents aligned with the requested ids: a missing record produces an empty document and a repeated id repeats the same result. Each document follows the `Get()` contract, with queued changes overlaid; only a record written during the batch read is fetched again. A change stops being overlaid when the storage has it and it leaves the queue. If that occurs after a read fetched the old record but before it checked the queue, the affected record is fetched again; unaffected records are not. `Get()` itself uses the same path for one id.

A failed write moves its change from the queue to the pending log, where a read or a listing does not see it. Both therefore throw while the backend is failed, including when the failure happens after they started.

Active readers share a record generation, with each backend request capturing its own expected generation. Every change that reaches the storage advances it, under the same lock that removes the change from the queue. The state of a record is kept only while the record has queued changes or somebody reads or changes it, so completed records do not accumulate. `DataBaseGetDocumentRereadsChangeCommittedAfterItsFetch` and `DataBaseGetDocumentsRereadsOnlyRecordsCommittedDuringRead` pin the order.

`GetAllIds(collection)` and its typed `GetAllIntIds()` / `GetAllStringIds()` variants enumerate backend keys with pending inserts and deletes overlaid in queue order, matching what `Get()` can read. A pending delete removes a listed key; a pending insert adds it. If an insert or delete for that collection commits while backend keys are being listed, the listing is retried. Updates do not change the key set. `DataBaseGetAllDocumentIdsAppliesPendingInsertsAndDeletes` and `DataBaseGetAllDocumentIdsRelistsKeysCommittedDuringListing` cover the overlay and concurrent commit.

### Steps of a start

Reads and [conditional changes](#conditional-mutations) work as soon as the storage is connected. Queued changes wait until the owner of the storage has gone through these steps:

1. `InitializeOpLogs()` opens the recovery log and returns `true` when it has changes that the storage lacks. A command that nobody can read, or two files that contradict each other, end this step before anything is written. After an exception both files are closed again, so this step has to be repeated before the next one.
2. `RestorePendingChanges()` writes these changes into the storage. When there are some, or when a request has failed since the connection, it first asks the storage whether it is ready. After an exception the changes are still in the log, and the step may be repeated.
3. `RestoreSnapshot()`, when the content has to be replaced. It is refused before the log is restored, because the changes in the log belong to the replaced content.
4. `StartCommitChanges()` starts the queue. It refuses a log that is not restored, and the first two steps are refused after it.

With `DataBase.OpLogEnabled` off, the first step returns `false` without looking for a file, and the second does nothing.

A storage may still execute the last writes of a process that is gone, and they would come after the changes of the log or of the new process. `GetOldWritesTime()` tells how long this can last: 36 seconds for Mongo and zero for the other backends. The server therefore waits for this time between the first two steps when its log has changes, and a [node](../runtime/server-network.md) after every end that was not clean. Native code that opens a storage on its own has to do the same.

`DataBaseCommitsNeedARestoredLog`, `DataBaseRestoreMayBeRepeatedAfterAFailure` and `DataBaseSnapshotRestoreNeedsARestoredLog` cover these rules.

## The storage contract

A project, the entity code and a network of servers rely on the same promises of every backend, and none of them depends on the chosen product:

1. **Order.** Queued changes reach the storage in the order of the calls, each of them whole. A crash of the process, of the database server or of the machine leaves a beginning of that history: when a change is lost, everything queued after it is lost too.
2. **Barrier.** `WaitCommitChanges()` waits for the changes queued before the call. It returns `true` when the storage has them and no crash can take them back, and `false` when they have not reached the storage: the backend fails, the queue was thrown away, or nobody writes it yet.
3. **Conditional changes.** The condition and the write are one step inside the storage. Every process sees the result, and it survives a crash once the call has returned.
4. **Marks.** A record can carry a number, and a writer with a lower number is refused.
5. **Sharing.** `IsShared()` tells whether several processes may keep the storage open. It is `true` for Mongo, for SQLite with an absolute directory on one machine, and for a named Memory storage inside one process. JSON, an unnamed Memory storage and SQLite with a relative directory belong to one server: a relative directory is another one for every process with a writable root of its own. This describes the storage and permits nothing by itself. Two servers that load the same world would change the same entities, so only the nodes of a [server network](../runtime/server-network.md) may run on one database, because each of them owns its part of the world.

There is no transaction over several records. An operation that changes several of them has to choose an order in which every beginning is acceptable.

`Test_DataBaseContract.cpp` runs one suite against every backend of the build, so a new backend is finished when it passes the same tests. `BuildTools/tests/test_database_crash.py` kills a writing process, and the Mongo server too, and checks that the stored records are a beginning of the written history and hold everything that was acknowledged.

## Conditional mutations

`TryInsert(collection, id, document)` returns `false` when the record already exists. `TryUpdate(collection, id, expected, changes)` and `TryDelete(collection, id, expected)` succeed only when the record exists and has every field of `expected` with an equal typed value; an empty `expected` asks for the existence alone. `CompareExchange(collection, id, key, expected, desired)` is the same for one field: a missing record, missing field or mismatch returns `false`. Invalid collection/key types, empty insert documents and non-finite values still throw.

The storage itself checks the condition, so the winner of a race is the same for all threads and all processes that share the storage. A `true` result is durable. An exception leaves the outcome unknown: read the record again before the next decision. Reads fail until the storage has recovered, and after that they show only what no crash can take back, so the record tells the outcome. Values are compared exactly, floating-point numbers too.

Changes of one record keep the order of their calls, queued or conditional. A conditional change waits for the queued changes made before it. A queued change made after it waits until it is finished, and so does everything queued behind that change.

Rivals for a new record must all use `TryInsert()`. An ordinary `Insert()` expects none and treats an existing record as a failure of the storage.

`DataBaseChangeOrder` says when the change may reach the storage:

- `AfterQueue`, the default, waits for every change queued before the call. Together they are "barrier, then a conditional write": no crash can keep the conditional change and lose an earlier one.
- `PastQueue` waits only for the queued changes of the same record. It suits records nothing else depends on, such as counters.

Until `StartCommitChanges()` nothing can wait for the queue. A conditional change made during the start of a server therefore goes past it and stays in the storage even when the start fails; it throws when the record itself already has queued changes.

`AdvanceCounter(collection, id, amount, min_value)` adds `amount` to the field `Value` of a record, creates the record when needed, and returns the last number that was taken before, not less than `min_value`. `RewindCounter()` gives the end of the last taken range back when nobody has taken more since. Both go past the queue.

A conditional change costs a round trip and waits for the queue, so do not use it where one owner writes the record anyway: `Valid()` and `Insert()` inside the same lock do the same without waiting. Never call one while holding a lock that other work needs and expect the database to be fast.

Server scripts expose `Game.DbTryInsertRecord(collection, id, keyValues)` and `Game.DbCompareExchangeRecordString(collection, id, key, expected, desired)` for both integer and string ids, with the default order. These string-field methods validate collection/id, nonempty insert values/key and UTF-8 before delegating to the shared database path. They require no live entity cover. Existing `DbInsertRecord` duplicate-error behavior is unchanged.

## Record marks

A process that lost its part of the data must not write there any more, even when it does not know about the loss yet. Every writer has a number, zero until `RaiseWriterNumber()` raises it, and `MarkRecords(collection, ids, mark)` stamps records with the number of the new owner. From then on the storage refuses a change whose writer has a lower number. Numbers and marks only grow. `GetRecordMark()` reads the mark of a record from the storage. `GetKnownMark()` returns the highest mark that this process has met on it, without a request.

A single server never raises its number, and its own records have no marks. The first start of a [node](../runtime/server-network.md) marks the `Game` record, and when a node generates the world, this record has the field `_Incomplete` from the first change on: `true` until the whole world is stored, `false` after that. By the mark or by the field a single server recognizes the database of a network and refuses to start on it.

The first refusal ends the queue of the refused process for good: nothing of it is written, neither to the storage nor to the recovery log, because the records belong to somebody else. `SetRefusalCallback()` receives the event instead of the panic callback; without a callback a refusal is a panic.

The mark is kept in the record as the field `_WriterMark`. Reads never return it, and a document that brings it is rejected. A record that is deleted and inserted again keeps the mark this process knows.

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

The engine owns the collections `Game` and `History`, one collection for every entity type, and the collections of a [server network](../runtime/server-network.md#collections-in-the-database). Of the latter a single server has only `NetworkCounters`; `NetworkState`, `NetworkParts`, `NetworkRoles`, `NetworkNodeValues` and `NetworkRoleValues` appear with the first node. `DataBase.CustomCollections` can't take any of these names, on a single server either. `Game.Db*` methods refuse to write into `NetworkState`, `NetworkParts`, `NetworkRoles` and `NetworkCounters`, because their records tell which server may write what. Reading them is allowed.

## Backend interface

`DataBaseImpl` is the backend base class. Backends must implement:

- `IsShared()`;
- `GetStringKeyEscaping()`;
- `GetAllRecordIds()`;
- `EnsureCollection()`;
- `GetRecords()`: reads the given records of one collection and returns an empty document for an absent one. Mongo sends `_id: {$in: [...]}` chunks of at most 1000 ids with matching batch size/limit, SQLite uses one `key IN (...)` statement per 1000 ids, and Memory/JSON read the batch under one storage lock. It has to throw when it cannot tell whether a record exists;
- `WriteRecords()`: applies a batch in order, each write whole. It stops before a refused write and soon after a write that found no record, may return early, and counts a write as applied only when no crash can take it back. A throw means that nobody knows how many writes are applied;
- `WriteRecordIf()`: one conditional write, visible to every process and durable;
- `WriteMarks()`: raises the marks of existing records;
- `TryReconnect()`: returns `true` when the storage takes changes again and no crash can take back anything it already has. It is called before every replay of the recovery log.

Backends can override:

- `GetOldWritesTime()` when the storage may still execute writes of a process that is gone, zero by default;
- `CreateSnapshotData()` and `RestoreSnapshotData()` when the backend can represent its whole content as bytes;
- `MakeStoredDocument()` when a read returns something else than was written, as Mongo does with the names it has to escape;
- `DrawGui()`;
- test hooks such as `OnWaitForChanges()`, `OnChangesWrittenToOpLog()` and `OnPendingChangesRestored()`.

A backend that keeps a record as one document gets the semantics of marks, partial results and conditions from `ApplyWrite()`, `ApplyWriteIf()` and `RaiseDocumentMark()`.

Provider factories live in adjacent guarded headers and source pairs:

- `DataBaseMemory::Create()` in `DataBase-Memory.h`, always available;
- `DataBaseJson::Create()` in `DataBase-Json.h`, with `FO_DATABASE_JSON`;
- `DataBaseSQLite::Create()` in `DataBase-SQLite.h`, with `FO_DATABASE_SQLITE`;
- `DataBaseMongo::Create()` in `DataBase-Mongo.h`, with `FO_DATABASE_MONGO`.

`DataBase.cpp` owns dispatch, commit/recovery, keys and metrics. It includes every provider header unconditionally; a disabled provider has no declarations or implementation. `DataBaseSerialization.h/.cpp` owns the neutral JSON/CBOR document conversion, `DataBaseRecoveryLog.h/.cpp` the file of one recovery log. See [component selection](../../how-to/build/project-configuration.md#optional-native-components).

## Commit queue

Writes are represented as commit operations:

- `Insert`
- `Update`
- `Delete`

`DataBaseImpl` keeps the queued changes in memory, and one commit thread passes them to the backend in batches of at most `DataBase.CommitBatchSize`:

- `StartCommitChanges()` starts the processing. Until then the commit thread sleeps, even after a failed read or conditional change: recovery begins with the start, or the owner closes the database instead;
- `WaitCommitChanges()` is the barrier of the contract; changes queued during the wait do not prolong it;
- `ClearChanges()` clears pending state, except that the backend may still finish the changes it is already writing. A conditional change that waits for the dropped ones throws;
- `CommitPendingChanges()` writes one batch and removes from the queue what the storage has;
- `CommitThreadEntry()` runs the background loop.

Neighbouring changes of the same record are passed on as one write, because the storage changes a record in one step anyway. Changes that have others between them are never merged: a crash between the merged and the skipped place would break the order.

An update or a delete that finds no record is a mistake of its caller, not a failure of the storage. The queue goes on without it and reports `Database change found no record`, at most once a minute together with the total count. The report names the last change the storage had taken by then. A Mongo command with several deletes only tells how many records it has found, so there the absent record may stand before the named one. An insert of an existing record is a failure: the storage contradicts the server.

The public `DataBase` facade forwards write calls into this machinery. Backend write implementations should remain focused on durable record operations, while shared logic handles scheduling, operation logs, panic/retry policy, and metrics.

## Entity id blocks

Several servers of one database must never hand out the same entity id, so ids come from a counter in the storage. `IdSequence` takes `Server.EntityIdReserveBatch` ids at once with `AdvanceCounter()` from the engine-owned collection `NetworkCounters`. `ServerEngine::EntityIds` serves entities and `ServerEngine::HistoryIds` the records of `Historical` properties; each has a counter of its own.

The first block is taken with the first id, or at the end of the server start when nothing has needed an id until then. When less than half of a block is left, a job of the worker pool takes the next one, so a registration normally waits for no database. With the database away, entities can still be created until the taken ids run out. An outage can begin when only half of a block is left, so keep the block at least twice as large as what a server needs for the longest outage it should survive.

`Game.LastEntityId` and `Game.HistoryRecordsId` hold the upper bound of the ids that may be in use. The bound is saved before the first id of a block is handed out. An older build that knows only this property therefore continues above every used id, and a newer build that comes back starts from the same bound. This holds while one server at a time works with the database; several servers of one database rely on the counters alone. An orderly stop and a snapshot give the unused rest of the blocks back with `RewindCounter()`; a crash loses it, which costs numbers and nothing else.

## Backend-consistent snapshots

`DataBase::CreateSnapshot()` returns the whole database content as bytes and `RestoreSnapshot(bytes)` puts such a content back. The database never names a file, creates a directory, or decides where a snapshot lives: storing the bytes is the caller's business. Shared `DataBaseImpl` logic requires an active commit thread for a capture, drains the pending commit queue, rejects a failed backend, then blocks new queued and conditional changes until the backend operation returns or throws. A restore requires an already drained queue and a [restored recovery log](#steps-of-a-start) and blocks producers the same way; afterwards every registered collection is ensured again, because an older snapshot can miss one. Concurrent snapshot operations serialize. Reads may continue, subject to the backend's own storage lock.

A backend without a byte representation throws `DataBaseException` in both directions, so an unsupported backend fails loudly instead of returning an empty snapshot. These operations do not select slot names, publish packages, write manifests, capture Engine/runtime state, or authorize a save; those policies belong to the embedding session controller. The caller must first stop gameplay/runtime producers and materialize any exact state that needs to enter the commit queue.

`DbSQLite::CreateSnapshotData()` serializes the database with `sqlite3_serialize()` while holding the source storage lock, so the bytes are the exact page image the database would have on disk with WAL content folded in. `RestoreSnapshotData()` writes those bytes to a scratch file `Storage.snapshot-restore` in the storage directory, opens it read-only and copies it into the live storage with the online-backup API. The scratch file is removed afterwards. A deserialized in-memory source would not work, because copying into a WAL destination needs the file of the source.

`ServerEngine::CreateSnapshot()` composes these bytes with format-4 runtime state under whole-world quiescence. Named time events, their issued-id boundary and restorable movements (including leases) are serialized; delegate callbacks, unfinished script work and unsupported owners block capture. Native projects can add eligibility diagnostics for their own state. See [server pause and snapshots](../runtime/server.md#initialization-and-server-jobs) for ownership, restore ordering and strict format validation. This remains separate from atomic slot publication and does not serialize transport or arbitrary project memory.

`DataBaseSnapshotDrainsAndBlocksNewProducers` pins the shared commit/producer barrier. `SQLiteDataBaseSnapshotRoundTripsThroughBytes` pins pending-write inclusion, later-source-mutation exclusion, a restore that survives a reconnect, loading the same bytes into another storage, and rejection of empty or damaged bytes.

## Recovery logs and panic policy

`DataBaseRecoveryLog` owns the file of one recovery log. It opens the file exclusively and reads it once; after that the content is known in memory:

- `GetPath()`;
- `GetPortions()`;
- `GetCommandsCount()`;
- `GetTextSize()`;
- `Append()`;
- `Truncate()`.

A portion is what one `Append()` wrote: the header `batch <count> <checksum>` and the commands, one per line. A crash in the middle of an append can leave any part of it on the disk. Whatever cannot be read at the end of the file is therefore dropped with a warning when the log is opened, since nobody was told that it was saved. Damage that is followed by another portion is not a trace of a crash and stops the start. The commands of an earlier engine have no headers; they are read as portions of one command, also when new portions follow them.

`DataBaseImpl` can keep pending and committed change logs:

- `_pendingChangesLog`
- `_committedChangesLog`

When operation logging is enabled, `DataBase.OpLogPath` must be non-empty. The configured path owns the pending log; the committed-progress path is derived by replacing `.oplog` with `-committed.oplog`. `InitializeOpLogs()` does not enforce that suffix, so keep the conventional `.oplog` name and verify that the derived path is distinct rather than relying on an arbitrary filename.

After a failed write the changes go to the pending log. The commit thread also saves there what has been queued since, each time before it tries to reconnect: an attempt may take long, and a crash would lose everything that is only in memory.

Nobody knows how much of a failed batch the storage has taken. The replay first asks the backend with `TryReconnect()` to confirm that nothing it holds can still be lost; a start with a pending log does the same and stops, with the log untouched, when the storage is not ready. The replay then goes on in steps. A step joins whole portions until it has at least 256 commands, because an outage leaves many small portions and every step waits for the disk twice. When a step is stored, its commands are appended to the committed log as one portion.

Only the first step can have been stored in part, by the failed batch or by an interrupted replay. `CountAppliedChanges()` finds that part in the records: it looks for the longest beginning of the step after which every record would look exactly as it is stored, and the replay continues from there. When no beginning explains the stored records, the storage contradicts the log and recovery stops for an operator. The later steps are written without the check. A newer version may join more commands into a step, but never fewer: its first step has to contain everything that the replay of an older version could have stored.

Recovery requires the committed log to repeat the beginning of a nonempty pending log, in whole portions, and resumes at that boundary. Once every command has durable progress, cleanup truncates and syncs the pending log **before** truncating the committed log. An empty pending log marks a retired generation: a surviving committed log is interrupted cleanup, not commands to replay. Startup and in-process reconnect finish that cleanup (syncing the empty pending log again first) before reusing the pending journal. A longer or mismatched progress log is still an error when pending commands remain. If truncation or sync fails in-process, the cleanup phase remains latched; failed-backend commits must finish it before appending new pending commands, so a new generation cannot inherit the previous progress prefix.

This ordering keeps progress available if pending retirement fails or the process stops before it becomes durable. It does not automatically repair journals left by the old committed-first cleanup order: a nonempty pending log with missing progress may still need operator recovery from a consistent backup. Do not discard either journal to force startup. Before rolling back to a runtime that lacks retired-generation handling or portions, let recovery finish and stop the server with both logs empty; otherwise that runtime rejects them.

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

While commits are active, a failed read wakes the commit thread, so an idle database reconnects without waiting for the next write. `DataBase.ReconnectRetryPeriod` spaces out failed attempts. A storage that answers but fails the replay again and again is given up after five attempts in a row that get no further; progress inside a step counts. An attempt that finds the storage not ready is not counted, so a server may stay away for as long as the pending log has room. A panic releases the callers of `WaitCommitChanges()` and `CreateSnapshot()`. The commit thread still saves the queue to the pending log, also while it is being stopped, and the next start replays it. The queued changes are lost only when the log is disabled or cannot be written.

With the operation log disabled, a failed write of queued changes is a panic at once, because nothing can keep them. A conditional change that fails loses nothing of the queue. The queue then waits until the storage is connected again, since that change may still be on its way and has to keep its place.

When changing commit durability, validate failed-write recovery and pending-log restoration, not only successful writes.

## Backend-specific notes

- JSON backend: file/directory-oriented storage and string-key escaping suitable for filesystem paths. `Storage.lock` keeps a second server out of the directory. Every record is written to a sibling file, synced and renamed. The directory of a collection is synced before the batch goes on to another collection and at the end of the batch, because changes of two directories may reach the disk in any order. A read or a listing throws when it cannot look into the directory, so an unreachable disk does not pass for absent records. After a failure the storage counts as ready when all its directories sync and a small file `Storage.probe` can be written and deleted, which a full or read-only disk refuses.
- SQLite backend: enabled only when the build has `FO_DATABASE_SQLITE`, which is server-only — clients link no embedded database. Every collection is a table inside one `Storage.sqlite` file, journalled in WAL mode with `synchronous=FULL`; a batch is one transaction, and reads use a connection of their own, so they do not wait for a write. Several processes of one machine may work with the file, and a write waits up to 30 seconds for the transaction of another process before it fails. SQLite allocates through the engine memory system via `SQLITE_CONFIG_MALLOC`, and `CreateSnapshot()` returns the serialized page image rather than copying the live files.
- Mongo backend: see [Mongo](#mongo) below.
- Memory backend: useful for tests and non-durable runtime paths. `Memory` is private to the server; `Memory <name>` is shared by all connections of the process that use the name and disappears with the last of them. `DataBaseMemory::SetWriteHook()` lets a test decide the fate of every change of a named storage: the storage takes it, refuses it with an error, takes it and loses the answer, or loses the change itself while the writer believes that it is stored, as if the process had died.

### Mongo

The backend is enabled only when the build has `FO_DATABASE_MONGO`; only this provider owns the BSON conversion and allocator setup, in `DataBase-Mongo.cpp`. Reads, the queue and conditional changes use three connections, so they do not wait for each other.

**Durability.** A batch becomes ordered `insert`, `update` and `delete` commands, one per run of equal type and collection. All commands of a batch go to one server, because a new primary could lack the changes before them, and only the last command waits until nothing of the batch can be lost. A standalone server is asked for its journal (`w: 1`, `j: true`); asked for a majority, it answers before the journal is on the disk. A replica set is asked for the majority and the journal, unless the connection string sets another `w`. Behind a router nobody can tell whether the server is still the same, so there every command waits.

**Connection string.** An unacknowledged write concern and a read preference other than `primary` are refused at connect. The wait for the journal cannot be switched off. The driver never repeats a write on its own, whatever the string says, because the shared logic has to learn about every lost answer. The connections that write read with the concern `local`: they look at records of a batch that the other servers may not have yet. A `socketTimeoutMS` below 65 seconds stays as it is, and then a write that is only slow becomes a lost answer.

**Lost answers.** The server gives a write up after 30 seconds, and the backend waits 65 seconds for its answer, because a replica set may need that limit twice. A read waits no longer, so a server that hangs cannot keep the storage from a new primary. A write without an answer may still be running. When the same server process answers again, the storage therefore stays unavailable for another 36 seconds, reads included, until the write must be over. A restarted server and another server that has become the primary know nothing of the write, so they are not waited for. Behind a router the process is unknown, and the wait always takes place. After that each connection repeats an empty write that returns only when the journal and the majority have everything written before it, and all three connections have to reach the same server. The bundled driver is patched to drop unsent data when it closes a connection; otherwise the operating system could deliver a write after this wait.

**Replay.** A server error while a record is read for replay fails the recovery; it does not pass for a missing record.

**Indexes.** Do not add unique indexes to the collections of the engine. An insert that violates one looks like an insert of an existing record.

`DocumentToBson()` and `BsonToDocument()` are private Mongo helpers. JSON uses ordinary JSON text and SQLite uses CBOR BLOBs through `DataBaseSerialization`. `GetDbKeyType()` reports whether a runtime key is integer- or string-backed.

## Storage formats and upgrade boundary

JSON files contain ordinary UTF-8 objects; SQLite record BLOBs contain CBOR objects. Both preserve signed Int64 (including limits and values above 2^53), finite Float64, Bool, String, Array and Dict, including embedded NUL in strings/keys. Null/binary, unsigned overflow, non-object roots, malformed/truncated input and trailing CBOR bytes fail. Limits: 64 MiB per record and 64 nesting levels. CBOR SAX validation checks types/depth/declared lengths before DOM allocation; validation precedes writes.

Use empty JSON/SQLite storage: old EJSON/BSON has no reader/converter. Preserve old binaries/storage for rollback. Mongo BSON/Memory semantics and SQLite tables/keys/WAL/snapshots remain unchanged; Engine snapshots require metadata/binaries matching the current compatibility marker in `Source/Common/Common.h`. [Components](../../how-to/build/project-configuration.md#optional-native-components) defines provider selection; [backup/recovery](../../how-to/release/backup-and-recovery.md) defines consistent sets. Guarded `Test_DataBase.cpp` checks codecs, reopen/update/delete and recovery.

## Relationship to entity state

Persistence stores documents; entity state reaches those documents through property serialization and server entity-management code.

A stored location or critter is restored completely or not at all. A failed restoration names every missing or damaged record in the log and changes none, so the same load can be repeated once the records are repaired. Successful pre-load handlers and explicit migrations still persist their changes normally. The order of the restoration is described in [Server Runtime](../runtime/server.md#entity-ownership-and-persistence).

### Where a critter comes back

A critter comes back either with its location or alone, by its id. The field `_InLocation` in its record tells which of the two it is:

| `_InLocation` | Meaning |
| --- | --- |
| `true` | The critter comes back with its location. Loading it by its id is refused |
| `false` | The critter is loaded by its id, like every critter of a player. Its location comes back without it |
| No such field | An older record. The list `CritterIds` of its map decides |

The Engine writes the field with every new critter record and whenever a critter begins or ceases to come back with a location. A critter gets into the list of the map first and gets `true` after that; on the way out it gets `false` before the list forgets it. A crash between the two steps therefore never makes a critter look separate that a location brings back. The record has the last word: when it says `false`, names another map, or is gone, the location comes back without this critter and removes it from the list with a warning in the log.

When a [migration rule](../../how-to/project/data-migrations.md) `Remove` takes away the prototype of a map or of its location, this place never comes back. The critters stored with it can then be loaded by their ids, and the Engine writes `false` into their records. A `Transform` rule that drops such a prototype does not have this effect, and its critters stay refused: use `Remove` for maps and locations.

A project that edits stored records itself, in a migration or with a tool, has to change both places: whoever adds a critter to `CritterIds` of a stored map or removes it there also sets `_InLocation` of the critter. A new critter record may do without the field, then the list of the map decides.

Relevant entity/property concepts from [Entity Model](../entity-and-property-model/):

- persistent property flags;
- temporary property exclusion;
- base/overlay property data;
- `ExplicitlyPersistent`;
- custom holder IDs/entries;
- prototype-derived runtime state.

Do not add database-specific assumptions to `Entity` or `Properties` unless all backends and tests can support the behavior.

## Metrics and diagnostics

`GetDbRequestsPerMinute()` reports recent database request volume using per-second buckets; a batched read counts once per backend `GetRecords()` call regardless of its record count, and every change counts once when the storage has it. Backend failures and reconnect attempts are tracked in `DataBaseImpl` state.

`GetQueueState()` tells how far the storage is behind the server:

| Field | Meaning | Health file | Agent operation `server.status` |
|---|---|---|---|
| `PendingChanges` | Queued changes. They are only in memory, so a crash of the process loses exactly these. | `DB queued changes` | `dbQueuedChanges` |
| `OldestChangeAge` | How long the oldest of them has been waiting. | `DB oldest queued change age` | `dbOldestQueuedChangeMs` |
| `LoggedChanges` | Changes in the recovery log that a failed storage has not taken yet. A crash does not lose them. | `DB changes in the recovery log` | `dbLoggedChanges` |

During a failure the first two numbers stay small, because the queue moves to the log, and the third one grows. All of them belong on a dashboard.

The server warns in the log when the queue reaches `DataBase.QueueWarningSize` changes or its oldest change waits for `DataBase.QueueWarningAge` milliseconds, repeats the warning at most once a minute, and reports when the database has caught up. Zero switches a limit off.

`DrawGui()` is available at both facade and backend levels for debug/inspection UI.

## Tests to inspect

Relevant tests include:

- `Source/Tests/Test_DataBase.cpp` for the shared core and the peculiarities of single backends;
- `Source/Tests/Test_DataBaseContract.cpp` for the contract of all backends; Mongo joins when `FO_TEST_MONGO_URI` names a disposable server;
- `Source/Tests/Test_DataBaseRecoveryLog.cpp` for the file of a recovery log;
- `Source/Tests/Test_IdSequence.cpp` for id blocks of several servers on one storage;
- `Source/Tests/Test_ServerNetwork.cpp` for several complete servers on one storage, and for the number of requests of a single server;
- `BuildTools/tests/test_database_crash.py` for killed and frozen processes. It needs `FO_TEST_UNIT_TEST_BINARY`, and `FO_TEST_MONGOD_BINARY` for the Mongo part, which starts a server of its own;
- `BuildTools/tests/test_server_node_crash.py` for killed nodes of a [server network](../runtime/server-network.md), each with a recovery log of its own. It needs the same variables;
- entity-management tests such as `Test_LocationAndEntityMgmt.cpp` when persistence affects saved entities;
- backend-specific tests when enabled by build options.

The hidden `MongoDataBaseRecoversAfterIsolatedServerRestart` test requires `FO_TEST_MONGO_URI` (loopback) and `FO_TEST_MONGO_CONTROL` (an isolated writable directory). A coordinator waits for `ready`, stops its owned mongod, writes `stopped`, waits for `spilled`, restarts that instance and writes `restarted`; `complete` confirms replay and reopen.

## Change routing

- Public facade and shared commit/recovery logic: `Source/Server/DataBase.h` and `Source/Server/DataBase.cpp`.
- File format of the recovery log: `Source/Server/DataBaseRecoveryLog.h` and `Source/Server/DataBaseRecoveryLog.cpp`.
- Entity and history id blocks: `Source/Server/IdSequence.h` and `Source/Server/IdSequence.cpp`.
- JSON backend: `Source/Server/DataBase-Json.cpp`.
- SQLite backend: `Source/Server/DataBase-SQLite.cpp`.
- Mongo-only BSON allocator/conversion: `Source/Server/DataBase-Mongo.cpp`, `InitializeBsonMemory()`, `DocumentToBson()`, and `BsonToDocument()`; Mongo-specific operations stay in `Source/Server/DataBase-Mongo.cpp`.
- Memory backend: `Source/Server/DataBase-Memory.cpp`.
- Entity/property serialization: [Entity Model](../entity-and-property-model/) and `PropertiesSerializer.*`.
- Build feature toggles: [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).
- Backup sets, oplog limits, isolated restore, and disaster-recovery drills: [Backup and Recovery](../../how-to/release/backup-and-recovery.md). Deployment stop/rollback sequencing: [Release Operations](../../how-to/release/operations.md). Provider choice, schedules, retention, RPO/RTO, concrete migrations, and production authority remain project-owned.

## Validation checklist

1. Run `Source/Tests/Test_DataBase.cpp` and `Source/Tests/Test_DataBaseContract.cpp` or the embedding project's equivalent database test target, with every backend you change compiled in.
2. Validate insert, update, delete, get, valid, and ID enumeration for every affected backend.
3. Validate integer-key and string-key collections when changing key handling.
4. Validate commit queue drain with `StartCommitChanges()` / `WaitCommitChanges()`, including the answer of the barrier when the storage fails.
5. Validate operation-log restore after a simulated failed commit when durability/recovery behavior changes, and run `BuildTools/tests/test_database_crash.py`.
6. Validate that an enabled `DataBase.OpLogPath` is non-empty and that replacing `.oplog` with `-committed.oplog` produces a distinct committed-log path.
7. For snapshot changes, prove pending changes are included, later source mutations are excluded, a restore survives a reconnect, the same bytes load into another storage, and empty or damaged bytes are rejected.
8. Validate entity save/load paths when persistent property semantics change.
9. Never put production credentials or live connection strings into repository docs or tests.
