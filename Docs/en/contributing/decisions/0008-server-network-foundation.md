---
layout: default
title: "ADR-0008: Server Network Foundation"
locale: en
document_id: adr-server-network-foundation
permalink: /Docs/en/contributing/decisions/0008-server-network-foundation.html
---

# ADR-0008: Server Network Foundation

- Status: accepted, storage contract and ownership implemented
- Date: 2026-12-26
- Owners: runtime, networking

## Context

One server process owns the whole world. At startup it loads every stored location. It
keeps global state in a single `Game` record, takes entity identifiers from a range
whose bound lives in that record, checks conditional database writes inside its own
process and looks for a connected player only among its own. Two servers on one database
would load the same entities, issue the same identifiers and overwrite each other, so
[Release Operations](../../how-to/release/operations.md) forbids that topology unless a
game proves it.

Embedding projects want to spread a world over several servers, each by its own
principle: by location, by region, by world copy or by role. That choice is game policy.
The needs behind it are the same in every such network: load and unload parts of the
world, move players, share global data, survive a failed server and control versions.
The Engine should supply them as primitives and leave the topology to the project.

## Decision

1. **Ownership comes first.** A part of the world is a top-level entity with all its
   content: a location with its maps and critters, or a character with its items. A
   node, which is one server process of the network, keeps a part in memory only while
   the shared database records the node as its owner. Loading starts with a claim;
   unloading ends with durable writes and a release. A role is ownership of a name that
   has no entity, and projects use roles to assign duties to nodes. A single server runs
   the same code with ownership kept in memory.
2. **The storage contract does not depend on the database product.** The network relies
   on five properties. Each backend provides them in its own way, and one common test
   suite proves them:
   - a conditional change of one record is visible to all nodes and durable once it is
     acknowledged;
   - a write is refused when the record carries a higher number than the writer has;
   - writes keep their order, so a crash leaves a prefix of the change sequence;
   - a barrier waits for all earlier writes or reports an error;
   - the backend declares whether several processes may open the storage.

   No step changes several records atomically, so the network needs neither transactions
   nor a particular deployment mode of a database.
3. **Nodes agree through one shared database and may work on a local copy.** A node
   writes to the shared database directly, or keeps a working copy of its parts in a
   local database and returns the changes. The mode applies to the whole node, because
   entities move between its parts. A return covers every change of the node up to one
   moment and takes effect through one conditional write. The barrier means the same in
   both modes: everything done before it is in the shared database.
4. **A failed node keeps its parts by default and can be released.** Each start of a
   node opens a numbered run, and only a clean stop, a restart or a forced release closes
   it. A failed node restarts from its recovery log or working copy. Instead of waiting,
   project code or an operator can release one part, one role or the whole node, and a
   project can enable release after a timeout. With that option on, a node that loses the
   shared database for the same time stops its game by itself.

   A forced release closes the run of the node and takes a new number from a counter that
   only grows. Every part held by that run gets the number stamped on each of its records
   before anyone reads the record again, including the same node after a restart. A claim
   reads the counter, checks that the run of the node is still open and only then raises
   the node's own number to the value it has read. A closed run therefore always has a
   lower number than the stamp: if its process wakes up, its writes are refused and it
   stops. The recovery log and working copy of a closed run are set aside and never
   applied.
5. **Nodes talk over a private, mutually authenticated link.** It carries transfer keys,
   copies of shared data, common time and typed messages that project scripts declare. A
   request whose link breaks ends with an explicit unknown outcome. Losing the link
   never changes ownership.
6. **A transfer moves a set of parts as a whole.** The source node asks the destination,
   which creates a one-time, short-lived transfer key for each player. The source
   unloads the set, waits for the barrier and passes ownership of the whole set with one
   conditional write. The client is redirected with the address and public key of the
   destination and its transfer key, and the destination verifies that key before it
   admits the player. A login through any node uses the same redirect to the owner.
7. **Shared data has one writer.** Other nodes hold read-only copies with version
   numbers and ask the writer for changes. Every server-side `Game` property declares
   whether it belongs to a node or is shared. A node does not start while a declaration
   is missing, even when it is the only one, because it can't know who joins it later.
8. **Different builds never run the world together.** The project gives each build a
   number that only grows, and the Engine adds a fingerprint of code, metadata, scripts
   and server resources. An older node does not start. A node with the same number and
   another fingerprint does not start either while a run of the current build is open. A
   newer node prepares without owning anything. Once enough newer nodes are ready, one
   conditional write switches the network to their build. The old nodes stop claiming,
   unload, release everything and exit; then one new node migrates the data. Old nodes
   learn about the switch from the shared database, so builds share only the format of
   the network record and of the ownership records. A node has no record of its own there:
   it is an entry of the network record, and one conditional change of this record opens
   the run of the node and declares its build. So a refused start declares nothing, and of
   two builds that start at the same moment only one gets in.
9. **Policy stays in the project.** The project decides which node owns what, when
   players move, how long to wait for a failed node, how often a working copy is
   returned and which data is shared. The Engine names no topology and no database
   product.
10. **Delivery is staged.** The order is storage contract, ownership, failed nodes and
    build switch, link, player transfer, working copy. Shared entities beyond `Game`
    properties and reliable delivery of values between nodes follow with the first game
    system that needs them. Until a stage lands, the current single-server rules stay in
    force.

## Consequences

- Almost every failure reduces to one question, who owns the part, and the shared
  database always holds the answer.
- The shared database stays a common point of failure. A working copy lets a node keep
  playing through an outage unless release after a timeout is enabled, but logins,
  transfers and new claims wait.
- A forced release loses what the failed node had not written: its queue in direct mode,
  or everything since the last return with a working copy. The return interval is
  therefore a loss limit that the project chooses.
- Collapsing repeated changes of one field in the write queue would break the write
  order, so direct mode gains speed from ordered batches. A return may collapse changes,
  because it takes effect as a whole.
- Server scripts can no longer assume that every character is in the same process. A
  lookup that finds nothing may mean another node, and remote access is always an
  explicit message.
- One location cannot be split between nodes, so the most crowded map is still limited by
  one process.
- A transfer keeps what unloading and loading keep today: persistent properties. Timers,
  movement and temporary properties do not move.
- The transfer message changes the client protocol. A new message does not change the
  compatibility version by itself, so the version marker is raised together with it.
  Clients receive only the next address, a public key and their own transfer key, never
  the composition of the network.

## Rejected alternatives

### Build ownership on database transactions

Rejected because not every backend has them, and some need a special deployment mode. A
conditional change of one record is enough.

### Give every node its own database without a shared one

Rejected because claims, logins and build switches would have no place to agree. Moving a
character would become a copy between databases, which can duplicate or lose it when it is
interrupted.

### Take over a silent node automatically by default

Rejected because silence does not prove that the node is dead, and its latest changes may
still be on its machine. A project can enable this where the loss is acceptable.

### Run two builds side by side

Rejected because calls and data would need a compatibility check for every pair of
builds, and a part migrated while loading cannot return to the older one.

### Require a gateway between clients and nodes

Rejected because it adds latency and another point of failure. A project can still place
one in front of a node, which the Engine sees as an ordinary address.

### Hide remote entities behind the local API

Rejected because a network request inside an ordinary lookup hides delay and failure from
the caller. Access to another node must be visible in the code.

### Split one map between nodes

Rejected because scripts and entity locks are designed for entities in the memory of one
process. Showing neighbors as copies would require rewriting both.

### Require a message broker or a coordination service

Rejected because every project would have to operate one more service. Ownership and the
link stay behind interfaces, so a project can replace the implementation.

## Verification

The storage contract is implemented, together with entity ids that servers of one database
take in blocks from a common counter. Runs, ownership of parts and roles, loading and
unloading of locations and the scope of `Game` values are implemented too, and
[Server Network](../../explanation/runtime/server-network.md) describes them. Until the
stage of failed nodes and the build switch lands, a crashed node keeps its parts until it
starts again, and a node of another build is refused while another node has an open run
of the present one. A stage is complete only with its own evidence:

- storage contract: `Test_DataBaseContract.cpp` runs one suite for every backend. It
  covers refused writes and, for shareable backends, conditional changes from two
  connections at once. `test_database_crash.py` kills the server process and the database
  at random points of the write sequence;
- ownership, return and transfer: a state-machine test without a network or a database
  goes through different orders of events. For ownership this is `Test_NodeProtocol.cpp`;
- network: several servers in one process fail at every step of a transfer, a return and
  a build switch, and the test proves that no part is loaded twice, identifiers stay
  unique and the sum of values does not change. For ownership these are
  `Test_ServerNetwork.cpp` and, with processes that are killed, `test_server_node_crash.py`;
- single server: the existing server and persistence tests pass.

The record itself is checked with `python BuildTools/docs_prepare.py` and
`python BuildTools/docs_validate.py`.

## Related documents

- [Persistence](../../explanation/persistence/)
- [Server Runtime](../../explanation/runtime/server.md)
- [Server Network](../../explanation/runtime/server-network.md)
- [Networking](../../explanation/authority-and-networking/)
- [Release Operations](../../how-to/release/operations.md)
- [Backup and Recovery](../../how-to/release/backup-and-recovery.md)
- [ADR-0002](0002-public-api-stability-contract.md)
- [ADR-0007](0007-agent-interface-for-engine-applications.md)
