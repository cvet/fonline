---
layout: default
title: Release Operations
locale: en
document_id: release-operations
permalink: /Docs/en/how-to/release/operations.html
---

# Release Operations

This guide covers reusable FOnline server lifecycle, readiness, rollout, shutdown, and rollback. [Packaging and Release](packaging.md) owns artifacts; [Persistence](../../explanation/persistence/) owns database mechanics; [Backup and Recovery](backup-and-recovery.md) owns the provider-neutral recovery procedure; the game owns infrastructure, data policy, objectives, and incidents.

## Rollout decision

Run the foreground headless binary under a real supervisor. A detached daemon's
parent exits before the child completes startup, so its successful parent exit
is not readiness evidence. Readiness requires `Start server complete!` and a
project-owned functional probe; a merely live process is explicitly not ready.

Stop gracefully with `SIGTERM` on POSIX or `SERVICE_CONTROL_STOP` for the
Windows service and wait for `Server stopped!`. The worker drain setting bounds
only the first worker-pool drain, not the total stop timeout. Rollback is a new
controlled deployment of one data-compatible immutable artifact/config/data
unit through the same readiness gate. Never mix binaries, resources, config,
or data from incompatible release units.

## Establish the operating boundary

The Engine emits binaries, not service accounts, supervisors, containers, traffic/TLS/firewall policy, database clusters, backups, alerts, or on-call policy. Version those in the project.

An immutable release unit contains the accepted server binary, baked resources/config, client packs, native updater payloads, and manifest. Keep writable state outside it when atomic replacement or rollback retention requires that split.

The optional health file uses an executable-derived name below the same
writable root as the log. The read-only `Common.UserWritablePath` is resolved
before the log or config is opened, from `--Common.UserWritablePath` or the
executable's `INSTALLED` marker; when non-empty it roots the log, health file,
cache, resource overlay, self-updated binaries, and server database. Set the
working directory and any writable-path override explicitly; launch
environments need not choose the same locations.

## Choose the server process

| Binary | Runtime behavior | Operational use |
|---|---|---|
| `<Game>_Server` | Windowed server with the application frontend | Local development and attended diagnosis |
| `<Game>_ServerHeadless` | Foreground, no rendering; waits until quit or startup failure | Preferred process under an external supervisor or container |
| `<Game>_ServerService` | Windows-only SCM integration; reports `RUNNING` after `ServerEngine::IsStarted()`, stops cleanly on startup failure, and handles `SERVICE_CONTROL_STOP` | A project-qualified native Windows service route |
| `<Game>_ServerDaemon` | Non-Windows process calls `fork()`, closes standard streams and calls `setsid()` in the child; the current app ignores the returned failure flag and can continue in the original process when `fork()` fails | Legacy detached launch requiring project qualification, PID ownership, and child monitoring |

Prefer the foreground headless binary under a supervisor. The daemon's parent exits before the child completes startup, so successful launch exit is not readiness evidence; it writes no PID file and implements no manager protocol.

One failed start has an exit code of its own. The headless server and the daemon child end with `78` when the database belongs to a [server network](../../explanation/runtime/server-network.md#when-a-start-is-refused) that runs a newer build. The supervisor should install the present build then, not start the same one again. The daemon's parent has exited before, so this code reaches only a manager that follows the child.

The Windows helper registers fixed SCM name `FOnlineServer` as demand-start. Running the service executable without a recognized control flag registers or updates a command composed from the quoted executable path, the current command line, and `--server-service-start`. Registration and dispatcher selection share `CommandLineSettings::ServerServiceStart`; `--server-service-delete` removes the registration. Existing registrations with the previously unrecognized `--server-service` suffix require an administrator to update their startup command or recreate the registration. Registration alone does not prove service startup: qualify the command under SCM on the target Windows system. The helper configures no working directory, account, dependencies, recovery actions, or product-specific name.

## Define readiness and health

Process existence is liveness, not readiness. A reusable readiness gate requires all of these observations:

1. The process remains alive and has not reported startup failure.
2. The log reaches `Start server complete!` after runtime, world, scripts, and initial commit succeed.
3. A project-owned functional probe, such as a compatible client handshake/login, succeeds through the real network route.

With `Server.WriteHealthFile = True`, startup writes `Starting...` to `<executable>_Health.txt`; after `_started`, the periodic writer replaces it with version, time, load, connection, entity, job, rejection, and database metrics. `DB queued changes` and `DB oldest queued change age` show how far the storage is behind the game: both stay near zero on a healthy server, and an age that keeps growing means that a killed process loses everything the world did in that time. `DB changes in the recovery log` stays zero until the database fails. Then the queue moves to the recovery log on the disk of the server: a killed process no longer loses these changes, but the database does not have them yet. The log warns once `DataBase.QueueWarningSize` or `DataBase.QueueWarningAge` is exceeded. Therefore:

- `Starting...` is explicitly not ready;
- require the expected version and compatibility version, a parseable body, and a recent modification time;
- treat a stale file as unknown or unhealthy, not as proof that the process is dead;
- set `Server.HealthFilePeriodMs` to a positive project-qualified interval;
- expose the local file through a project-owned probe or sidecar when an orchestrator needs a network endpoint.

The Engine provides no HTTP health/drain endpoint or alert. Do not publish the file to an untrusted network.

## Prepare a deployment

Before changing a running environment:

1. Identify the exact game and Engine SHAs, package/config ID, artifact hashes, signing result, updater generation/runtime ABI, and database/schema compatibility.
2. Verify the artifact from its immutable store, scan its inventory for secrets, and stage it without modifying the active release.
3. Resolve target-time configuration and credentials on the target host according to [Security and Secrets](security-and-secrets.md).
4. Validate executable, resource, writable-directory, port, firewall, database, and service-account permissions without printing secrets.
5. For durable-state changes, follow [Backup and Recovery](backup-and-recovery.md): capture a backend-consistent backup/snapshot, preserve both recovery oplogs, and prove an isolated semantic restore. An Engine operation log is not a substitute for a backup.
6. Confirm the previous compatible artifact/config/data unit is still available and name the operator authorized to roll back.
7. Run the same start/readiness/smoke/stop sequence in a representative non-production environment.

Never point old and new servers at the same writable database concurrently. Servers share a database only as [nodes of a server network](#run-nodes-of-a-server-network), and all nodes have the same build.

## Roll out and verify

Use a staged rollout even when the final topology has one server:

1. Remove or isolate the instance from new traffic through project infrastructure. FOnline has no built-in drain protocol.
2. Request a graceful stop and wait for the process to exit; do not overwrite files used by a live process.
3. Activate the immutable release directory or versioned image and its matching configuration.
4. Start under a bounded restart policy; repeated startup failure is an incident.
5. Require the complete readiness gate. A Windows `SERVICE_RUNNING` state is useful first-party evidence, but still pair it with a functional probe.
6. Restore traffic gradually; watch restarts, health freshness, connections/rejections, jobs, the database queue, database/updater errors, and game indicators.
7. Record manifest, environment/config, run identity, timestamps, evidence, and disposition.

Before traffic returns, check [Client Runtime Split and Updater](../../explanation/runtime/client-updater.md). Unsupported updater generations require a new full client package.

## Stop safely

On Linux/macOS, send `SIGTERM` or `SIGINT` to headless or the daemon child; the loop converts the latched signal to quit. On Windows service use `SERVICE_CONTROL_STOP`. Forced termination bypasses Engine shutdown.

Windows console Ctrl+C and Ctrl+Break handling is installed unconditionally
after frontend initialization. The handler only latches a quit flag; each
application chooses safe exit points by servicing `IsQuitRequested()`. Custom
native loops that need cooperative early termination should poll
`IsQuitRequested()`. Batch tools and tests that do not observe quit can finish
their current work (no immediate cancellation guarantee). This does not handle
console close, logoff, system shutdown, or forced termination. A GUI process
without an attached console uses its normal window/application quit controls.

`ServerEngine::Shutdown()` stops networking/jobs, fires `OnFinish`, destroys entities/backends, gives unused entity ids back and flushes time, waits for database commits, closes the run of a network node, disconnects players, and logs `Server stopped!`.

`Server.ShutdownGraceMs` bounds only the first worker-pool drain. Then parked lock waiters are aborted and an unbounded wait resumes; scripts, `OnFinish`, backends, and commits can extend stop. Size manager timeout from measured worst case; forced kill may lose pending state.

Accept a graceful stop only when `Server stopped!` is present and the process exits successfully. Preserve logs and investigate a timeout or crash before replacing its evidence.

## Roll back

Rollback is a new controlled deployment, not a file copy over a running process:

1. Freeze rollout and remove the affected instance from traffic.
2. Preserve logs, health/crash evidence, release/config identity, and needed database state.
3. Stop the process gracefully and verify exit.
4. Decide whether binary/config rollback is data-compatible. If not, execute the tested [backup/restore](backup-and-recovery.md) or game-owned forward-fix procedure before starting the old server.
5. Activate the previous artifact with matching config/updater payloads and repeat readiness probes.
6. Restore traffic gradually, monitor, and record the incident and final release state.

Restore data only under project consistency/data-loss policy. Never mix binaries, baked resources, config, client packs, native updater payloads, or data from incompatible release units.

## Run nodes of a server network

The nodes of a [server network](../../explanation/runtime/server-network.md#running-a-network) work on one database. The steps above hold for each of them, with these additions:

- **Directory.** Give every node a `Common.UserWritablePath` of its own, on storage that outlives the process, the container and the release directory. It holds the recovery log and the token file `Node-<name>.tokens`, the only proof that an earlier run of this node is over. Never clean it between two starts.
- **Restart.** Start a crashed node again with the same `Server.NodeName` and the same directory. Until then nobody gets the parts of the world and the roles that it owns. On MongoDB this start waits 36 seconds for late writes of the ended process, so allow for that in the startup timeout of the supervisor.
- **Update.** Nodes of two builds never run together, so there is no rolling update. Stop all nodes, then start the new build with a higher `Server.BuildNumber`.
- **Rollback.** The database remembers the build number and refuses a lower one, also when no node runs. Stop all nodes, then start the older build with a higher `Server.BuildNumber` than the newer build has.
- **Health.** The health file of a node ends with the rows `Node name`, `Network`, `Node run`, `Node build`, `Owned parts`, `Owned roles` and `Waiting releases`, see [What an operator sees](../../explanation/runtime/server-network.md#what-an-operator-sees).
- **Stop.** A node that stops cleanly gives back everything and logs `Node <name> closed run <number>` before `Server stopped!`. The error `Node <name> leaves run <number> open` means that the database has not taken all changes or the end of the run. Start this node again with its directory, so that both are saved.

## Failure routing

| Observation | Route |
|---|---|
| Process exits before readiness or logs `Server startup failed, shutting down` | Keep traffic closed; inspect the first startup exception, config, resources, database, and permissions |
| Health file remains `Starting...` | Startup is incomplete; use logs and process state, not the file as a ready signal |
| Health file is stale after readiness | Check permissions/scheduling/writer diagnostics; keep state unknown until a functional probe passes |
| Daemon launch command exits zero but no ready child appears | Inspect the child log/process; parent exit is expected and is not startup evidence |
| Graceful stop exceeds the supervisor timeout | Keep evidence, inspect the last `Shutdown stage:` marker, database availability, and game `OnFinish`; do not assume `ShutdownGraceMs` is a total bound |
| New server is ready but clients cannot update or connect | Hold rollout and reconcile network, compatibility, updater generation/runtime ABI, and packaged client payloads |
| Rollback binary cannot read current durable state | Do not start it against production data; follow the game-owned migration/restore decision |
| Headless server exits with code `78` | The database belongs to a newer build; install that build, or raise `Server.BuildNumber` for an intended rollback |
| A start is refused because of a server network | The last error names the reason, and [When a start is refused](../../explanation/runtime/server-network.md#when-a-start-is-refused) the way out; do not delete the token file, the recovery log or network records on your own |

## Validate the runbook

Automate exact-package install, premature-readiness rejection, ready log/health transition, real handshake/login, graceful stop, `Server stopped!`, and successful exit. Inject startup and unavailable-database failures. For a server network also kill a node and start it again with its directory, and start an older build against the database.

Run [Examples/PackagingMatrix](../../../../Examples/PackagingMatrix/) plus project infrastructure/persistence lanes. Rehearse rollback with immutable artifacts and synthetic data.

## Source paths inspected

`Source/Applications/Server{App,HeadlessApp,ServiceApp,DaemonApp}.cpp`, `Source/Frontend/Application{Init,Headless}.cpp`, `Source/Essentials/Platform.cpp`, `Source/Server/Server.cpp`, `Source/Server/ServerNode.cpp`, `Source/Server/NodeDirectory.cpp`, `Source/Common/Settings.inc`, `BuildTools/cmake/stages/Applications.cmake`, `BuildTools/package.py`, `BuildTools/tests/test_docs_release_operations.py`, and `Examples/PackagingMatrix`.
