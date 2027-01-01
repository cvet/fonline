---
layout: default
title: Networking
locale: en
document_id: networking
permalink: /Docs/en/explanation/authority-and-networking/
---

# Networking

For gameplay, follow a [validated action](../../how-to/mechanics/validated-action.md) from client intent to server decision. Use [remote calls](../../reference/scripting/remote-calls.md) for individual messages, [property replication](#relationship-to-entity-and-property-state) for state a viewer needs on arrival and [movement authority](#player-movement-authority) for predicted motion.

For connection failures, start with the [disconnect reason](#disconnect-reasons), then check [transport selection](#transport-selection) and the [secure channel](#secure-channel). The sections below trace the message buffers, hash delivery and connection lifetimes on each side.

## Ownership model

The engine owns the secure channel, transport abstractions, message framing, ordered UDP behavior, and client/server connection interfaces. An embedding project owns deployment topology, pinned production keys, rotation and operational policy, and game-specific command usage.

Do not document project-specific hosts, ports, or release infrastructure here.

## Source paths inspected

- `Source/Common/NetBuffer.h`
- `Source/Common/NetBuffer.cpp`
- `Source/Common/NoiseProtocol.h`
- `Source/Common/NoiseProtocol.cpp`
- `Source/Common/SecureChannel.h`
- `Source/Common/SecureChannel.cpp`
- `Source/Common/NetworkUdp.h`
- `Source/Common/NetworkUdp.cpp`
- `Source/Common/Settings.inc`
- `Source/Common/LinkDelay.cpp`
- `Source/Essentials/TimeRelated.h`
- `Source/Tests/Test_LinkDelay.cpp`
- `Source/Client/NetworkClient.h`
- `Source/Client/NetworkClient-Interthread.cpp`
- `Source/Client/NetworkClient-Sockets.cpp`
- `Source/Client/NetworkClient-UdpSockets.cpp`
- `Source/Server/NetworkServer.h`
- `Source/Server/NetworkServer-Interthread.cpp`
- `Source/Server/NetworkServer-UdpSockets.cpp`
- `Source/Server/NetworkServer-Asio.cpp`
- `Source/Server/NetworkServer-WebSockets.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/Player.cpp`
- `Source/Server/Critter.cpp`
- `Source/Server/Map.cpp`
- `Source/Server/Item.cpp`
- `Source/Client/Client.cpp`
- `Source/Server/ServerConnection.h`
- `Source/Server/ServerConnection.cpp`
- `Source/Tests/Test_NetworkUdp.cpp`
- `Source/Tests/Test_NetworkClient.cpp`
- `Source/Tests/Test_NetworkServer.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp`
- `Source/Tests/Test_Cryptography.cpp`
- `Source/Tests/Test_NoiseProtocol.cpp`
- `Source/Tests/Test_SecureChannel.cpp`

## Secure channel

Every connection, including an in-process interthread connection, carries an ordered stream of sealed frames before any `NetMessage::Handshake` or updater data. The engine implements `Noise_NK_25519_ChaChaPoly_BLAKE2b` (Noise revision 34): the client has no pre-login identity, while the server proves possession of a static X25519 secret whose public half the client pins. The one-round-trip handshake derives fresh per-direction session keys. Network observers and forged servers cannot read or inject gameplay or updater messages; a party controlling the client process can still extract its session keys and send through a genuine session, so server-side authority and inbound validation remain necessary.

The same `SecureChannel` runs over TCP, ordered UDP, WebSocket and interthread transports. WebSocket pinning is independent of the Web PKI used by WSS. The server-to-client stream is compressed before sealing; the client-to-server stream, which carries logins and tokens, is not compressed. Every frame has a big-endian 16-bit length and one Noise message. Transport payloads contain at most 65,519 plaintext bytes plus a 16-byte authentication tag. A frame with an invalid length is rejected before its body is buffered. The ordered UDP sequence/acknowledgement header remains outside the channel and cannot inject authenticated payloads. Connection shutdown, UDP-to-TCP fallback and reconnect start fresh channels; there is no plaintext fallback.

There is one bounded exception to the no-plaintext-session rule: the server recognizes the frozen first-message signature of a client predating the secure channel and sends only a fixed legacy handshake answer with `updater_outdated` (compressed when configured). That client then closes; no gameplay or updater exchange follows in plaintext. Other malformed input still takes the secure-channel rejection path. This refusal is marked `FO_TEMPORARY_COMPAT(PreChannelClient, "2026-12-31")` at its implementation, state, and tests, and follows the [temporary-compatibility removal gate](../../reference/native/essentials.md#temporary-compatibility). `Test_SecureChannel.cpp` pins the reply through hand-driven and real TCP/UDP connections.

| Frame | Sender | Body |
|---|---|---|
| Offer | Client | Count from 1 to `SecureChannel::MAX_OFFERED_KEYS` (4), then a first NK message for each pinned server key |
| Answer | Server | Selected offer index and the second NK message; a server that opens none disconnects |
| Transport | Either side | One authenticated Noise transport message |

Both handshake messages have empty payloads and use the fixed `SecureChannel::PROLOGUE`. Each offered pin has its own ephemeral key. Offering the old and next pins together permits a staged key rotation without a second handshake. Nonces advance per direction; replayed, reordered, dropped and reflected frames fail authentication. A channel error is a `NoiseException` (or derived `SecureChannelException`) and closes the connection. The server latches receive-path rejection for its owning worker to disconnect with `ProtocolError`, logging a warning rather than treating an unauthenticated stranger as an engine exception.

| Setting | Owner | Contract |
|---|---|---|
| `ServerNetwork.ChannelSecretKey` | Server | Required static X25519 secret, exactly 64 hex digits, even if external networking is disabled; a missing or malformed value prevents startup |
| `ClientNetwork.ChannelServerKeys` | Client | One to four pinned public keys, each exactly 64 hex digits; an empty or invalid list prevents connection |

`BuildTools/secure_channel_key.py generate <secret-file>` creates a new owner-readable secret file without overwriting one and prints its public key; `public <secret-file>` derives the public half of an existing key. Never bake a production secret into a client or repository config. Use target-host provisioning such as `$TARGET_FILE{...}` for the server value, publish only the public pin to clients, and follow [Security and Secrets](../../how-to/release/security-and-secrets.md). For rotation, ship both pins first, switch the server's secret, then remove the old pin after old clients are retired. The engine test fixture has its own deterministic key pair; that fixture is not a production identity.

## Message buffers

`Source/Common/NetBuffer.h` defines the shared binary message layer:

- `NetBuffer` — common storage, growth, and raw copy support; confidentiality and integrity belong to `SecureChannel` outside the message buffer.
- `NetOutBuffer` — write/framing helper for outgoing messages.
- `NetInBuffer` — read/framing helper for incoming messages.

Important constant: `NETMSG_SIGNATURE = 0x011E9422`, the marker at the start of each framed message inside the channel.

`NetOutBuffer` responsibilities:

- append raw bytes via `Push()`;
- write arithmetic/enums/plain property types through typed `Write()`;
- write strings and hashed strings;
- write property data blocks with `WritePropsData()`;
- frame messages with `StartMsg()`/`EndMsg()`; `AbortMsg()` discards only the unfinished tail. A failed header write aborts the new frame without changing earlier frames; a rejected second start leaves the active frame intact.
- reset the output with `ResetBuf()`, clearing the bytes and cancelling an unfinished frame.

`ServerConnection::WriteMsg()` owns one message under the output lock. Serialization or finalization failure aborts it before unlocking; completed queued messages survive, and the next message can be written. Dispatch remains after unlocking. A failure behind the queue does not reach the code that sends either: when a batch cannot be compressed or sealed, or the transport refuses the dispatch, the failure is reported and the connection is latched as broken. No later batch leaves, because the client could not read it, and the job that owns the connection disconnects with `ProtocolError`.

`NetInBuffer` responsibilities:

- accumulate incoming bytes with `AddData()`;
- determine when a full message needs processing with `NeedProcess()`;
- read typed values, strings, and hashed strings;
- read property data with `ReadPropsData()`;
- parse message IDs with `ReadMsg()`;
- expose `GetUnreadSize()` for only the current framed message and `GetBufferedUnreadSize()` for all retained input;
- require exact consumption of the current frame before `ShrinkReadBuf()` or the next `NeedProcess()` advances past it;
- shrink/reset read buffers after processing.

Property synchronization and entity state transfer should go through these helpers instead of hand-rolled byte layouts.

`NetBuffer::GrowBuf` checks the requested final byte length and each capacity doubling with `checked_*` before resizing. A zero-sized initial buffer grows normally; arithmetic overflow raises `OverflowException` while preserving buffered bytes and positions. Peer-length and current-frame validation below still applies before allocation or decoding.

<a id="inbound-hardening-untrusted-client-server"></a>

## Inbound hardening (untrusted client → server)

The server treats all inbound bytes as hostile. Several complementary layers guard against resource-exhaustion and malformed input:

- **Length-before-allocation rule.** Any peer-declared length/count must be validated against the bytes actually remaining in the *current frame* before allocation or iteration. `NetInBuffer::Read<string>()` and `NetInBuffer::ReadPropsData()` reject (`NetBufferException`) when the declared length exceeds `GetUnreadSize()`, so a tiny message cannot borrow bytes from the next coalesced frame or amplify into a multi-GB allocation. Inbound remote-call decoding uses a read-only `data_reader`: string bytes are bounds-checked as a borrowed view before constructing the owned string, while array, dict, and dict-of-array counts are charged against the remaining payload using each value type's minimum wire size before `Reserve()`, container creation, or a count-driven loop. The server-side content validator performs the same count preflight.
- **Maximum message size.** `NetInBuffer::SetMaxMsgLen(len)` sets an upper bound on a single framed message; `NeedProcess()` throws `UnknownMessageException` (→ hard disconnect) at the header when `msg_len` exceeds it, before the receive buffer accumulates the payload. The server sets this from `ServerNetwork.MaxMessageSize` (0 = unlimited); the client leaves it unset so large server→client sync still works. All server-inbound messages are small control messages, so the default cap is well above any legitimate value.
- **Maximum retained input.** `NetInBuffer::SetMaxBufLen(len)` caps total unread bytes retained across coalesced or partial frames, so a peer cannot grow the receive buffer by never completing a message. The server applies `ServerNetwork.MaxBufferedInputSize` (default 4 MiB) to TCP, UDP, interthread, and WebSocket input; the value must be `0` (unlimited) or at least `MaxMessageSize`, otherwise server startup fails. `AddData()` reports overflow on the network thread, while `ServerConnection` latches it once and the owning worker hard-disconnects the peer without recursively taking the transport lock.
- **Remote-call structural limits.** Each argument of a `///@ RemoteCall` declares its own limits in brackets: `MaxCount` for a collection and `MaxBytes` for a string or ref-type value, addressed to the argument itself or, with `Key.`, `Value.`, `Item.` or `Value.Item.`, to each of its keys, values or items. The bake requires a limit on every level of a `Server` call, and metadata carries each argument's declared limits. The server resolves the call name before allocating its body; the native validator and each enabled scripting decoder enforce every count before reserve or container creation and every size after reading its value. AngelScript covers arrays, dictionaries, and nested dictionary arrays; the Managed C# bridge uses the same wire reader but supports scalar and array arguments only; the Native backend supports scalars, arrays and dictionaries, but not dictionaries of arrays. Unknown calls are rejected before body allocation. See [Remote Calls](../../reference/scripting/remote-calls.md#declaration-grammar) for the grammar and the complete backend matrix.
- **Remote-call runtime ceiling.** `ServerNetwork.MaxRemoteCallPayloadSize` (default 1 MiB) is the server-wide decoded-RPC ceiling. The effective payload ceiling is the smaller of this nonzero setting and the bound the call's arguments add up to through their own `MaxBytes` / `MaxCount` limits; that structural bound is the semantic protocol boundary, not a replacement for the global hostile-input limit.
- **Property write ceiling.** `ServerNetwork.MaxPropertyDataSize` (default 8 bytes, the largest scalar; `0` leaves only `MaxMessageSize`) caps the data of one client property write. `Process_Property()` checks it before it reads the rest of the message and refuses a larger size as a malformed frame; a negative value fails the server start.
- **Per-pass message budget.** The server drains at most `ServerNetwork.MaxMessagesPerProcessPass` messages per connection per worker-job pass, then yields; the periodic player job reschedules, so leftover buffered messages drain on the next pass and one flooding connection cannot monopolize a worker thread shared with world jobs.
- **UDP reorder window.** `UdpTransportOptions.MaxReorderAhead` (server: `ServerNetwork.MaxUdpReorderAhead`) bounds how far ahead of the next expected sequence the out-of-order reassembly map (`_receivedPackets`) buffers; payloads beyond the window are dropped (the sender retransmits), so a peer that never sends the in-order packet cannot grow the map without limit.
- **Malformed peer frames stay operational noise at every stage of a session.** A `NetBufferException` (including `UnknownMessageException` and `ClientDataValidationException`) raised while `NotLoggedInPlayerJob()` or `PlayerJob()` reads its connection's input means the peer broke the framing, whether that happens before the handshake, after it, or after login. The job logs one warning with the remote host/port plus the exception's message and context values, hard-disconnects that connection with `ProtocolError`, and does not invoke the global exception reporter. Before login, an `UnknownMessageException` logs only the host and port. In non-interactive mode the reporter ends the application on any report, and the public handshake is enough to reach these jobs, so a reported frame fault would let one peer end a headless server for every other connection. `ClientDataValidationException` derives from `NetBufferException`: a remote call naming a call the server does not declare, carrying a negative or oversized length or failing `ValidateInboundRemoteCallData()`, and a property write failing `ValidateInboundPropertyData()`, end that connection the same way. A first application message other than `Handshake` is also rejected as a protocol error: the incomplete input is discarded before the peer is disconnected. Other exception types, including internal verification failures, still reach the reporter. A `Ping` is exactly the answer flag and the sender clock; a shorter or longer frame is rejected this way, so the same-length rule for every fixed-layout message is enforced by `NetInBuffer` and not by the handler. The `NetBufferException` context values are captured before the buffer is reset, so the warning shows the real read position, frame end and buffered end. `ServerRejectsMalformedPreHandshakePayloadWithoutExceptionReport`, `ServerRejectsNonHandshakeFirstMessageWithoutExceptionReport` and `ServerRejectsMalformedPingAfterHandshakeWithoutExceptionReport` in `Source/Tests/Test_ClientServerIntegration.cpp` and `PlayerMalformedPingDisconnectsOnlyThatPlayerWithoutExceptionReport` in `Source/Tests/Test_EntityLifecycle.cpp` pin the rule, and `ServerRejectsForgedRemoteCallWithoutExceptionReport` pins it for forged remote calls.
- **Values in gameplay messages are checked as frames too.** A handler that reads a value a peer chose and hands it to code that treats it as an invariant refuses it first as a malformed frame: the same warning, the same `ProtocolError` disconnect, no exception report. `ProcessPlayer()` and `ProcessNotLoggedInPlayer()` raise `UnknownMessageException` for a well-framed message the session may not send: a server-to-client message, `Handshake` after the handshake, or a property or movement message before login. A [remote call](../../reference/scripting/remote-calls.md#when-a-client-can-send) is allowed after the handshake even before login.
- **Property writes.** `Process_Property()` rejects an unknown property index or entity kind, a disabled or virtual property, an unauthorized write or data larger than the configured nonzero `ServerNetwork.MaxPropertyDataSize`. See [write permissions](#relationship-to-entity-and-property-state). The server synchronizes the relevant entities and rechecks the target relationship. A `MapItem` must be a non-hidden item on a map hex. A `CritterItem` or `ChosenItem` must be a non-hidden inventory item of that critter. `Chosen`, `ChosenItem`, `Map` and `Location` follow the controlled critter. A vanished target or a relationship that went stale during synchronization results in a logged, ignored update.
- **Movement.** The movement handlers call `ValidateInboundSenderStamp()` (the sender clock must fit the native clock range; `ServerConnection::RegisterSenderTime()` checks it for `Ping`, `Move`, `MoveLease` and `StopMove`), `ValidateInboundMoveLease()` (finite, within the range a plan can have, positive for a renewal), `ValidateInboundMovePlan()` (control steps ordered and ending with the plan, every step staying on the map from the start hex, no more steps than `Geometry.MaxPathFindLength`, a straight way from one control step to the next, and no control steps for a plan without steps) and `ValidateInboundDir()` (an angle normalized to 0 through 359), all before the value is used. Requests that only name an unknown map or critter, a blocked or unreachable path or a position off the plan are not malformed: they are logged and ignored or corrected as before. A movement order for a critter the player does not control is answered with a [refusal](#movement-orders-are-numbered-and-refusals-are-answered) when the player sees that critter, and dropped without a trace otherwise. A condition no peer value can cause, such as a missing property registrar, stays an internal verification failure and is reported. `ServerRejectsForgedGameplayMessagesWithoutExceptionReport` in `Source/Tests/Test_ClientServerIntegration.cpp` sends one forged message per handler class next to an independent live session.

The per-type *content* validator (`ClientDataValidation.*`, invoked for client property writes and inbound remote-call payloads) is the complementary layer: it enforces finite floats, valid UTF-8, rejection of embedded NUL bytes in strings (a NUL is valid UTF-8 but never legitimate client text and is dangerous for C-string/log/DB consumers), non-negative sizes, count-to-payload consistency, enum/hash/proto resolution, and the declared remote-call collection ceiling. Absolute input and flood ceilings still live in the buffer/transport layer above.

## Hashes

Network buffers can serialize `hstring` values: `NetOutBuffer` writes the 64-bit hash, and `NetInBuffer` resolves it back to a string through a `hash_resolver`.

When changing hash serialization, inspect both generated metadata/hash registration and runtime network consumers.

### Hashed string delivery

Client and server build their hash storages independently. A client's baked packs carry only what the client
itself uses: client metadata, its prototype records and their hashed values, the strings of the map-bin it
loads, text keys, sprite paths, model names and client-compiled script literals. They carry no server strings:
neither `ProtoBaker` nor `MapBaker` copies a server-only property value, a critter or dynamic-item override or a
hidden static item's strings into a client pack. Every other hash a client receives reaches it with the message
that carries it.

The server delivers those strings itself. `OutboundHashCollector` (`Source/Server/OutboundHashes.*`) walks the
synced properties of each entity a `Player::Send_*` serializes, a changed property in `Send_Property` and the
arguments of an outbound remote call, including hashes inside structs, arrays, dictionaries and reference
types. The sender notes each hash with `NetOutBuffer::NoteHash`; `WriteHashedString` notes the hashes written
directly. Every server connection owns a `NetHashDelivery` seeded with the hashes a client resolves by itself
(outbound remote-call names, engine prototype ids and the plain hashed values of their shared properties).
When a message ends, `NetOutBuffer::EndMsg` places a `NetMessage::HashList` with the strings this connection
has not received yet in front of it, so the client learns them before it reads the message. An aborted message
discards its pending strings. A string is sent to a connection once. `HashList` is a count followed by
length-prefixed strings; `ClientEngine` and `Updater` register each one through `hash_resolver::to_hashed_string`.

A hash in data the collector does not see still fails on the client. `NetInBuffer::ReadHashedString` resolves
the raw hash through the supplied `hash_resolver`; when that fails, the resolver's failure handler sees the raw
`hstring::hash_t`, the input buffer is reset, and `ReadHashedString` throws a regular `NetBufferException`. The
same handler covers lazy resolves, such as converting raw replicated property data into script values. The
client then writes `NetMessage::UnresolvedHash` and performs one immediate pending-output flush, and
`ClientConnection::Process` turns a buffer failure into a normal disconnect.

The report is a diagnostic, not a delivery channel. `ServerEngine::RegisterClientReportedHash` answers only a
hash this connection was sent or resolves by itself, re-sending that one string to the reporter alone and
logging the missed delivery; nothing is stored or broadcast. A hash the server never sent to the reporter is
logged, at most a thousand distinct ones per process, and left unanswered, so a peer cannot probe the server's
strings. Each connection writes at most four report warnings of either kind, so a peer cannot flood the log
by repeating a report; later reports are still answered. Reports are read before and after login, and a
hard-disconnected connection is checked for a pending report before cleanup.
`ServerAnswersUnresolvedHashOnlyForHashesItSent`, `ServerBoundsUnresolvableHashReportsPerConnection`,
`ServerConnectionBoundsHashReportLogs`, `OutboundHashCollector` and `NetHashDelivery` in `Source/Tests` pin these
rules.

### Server text delivery

Text collections outside `Baking.ClientTextCollections` are baked for the server alone and reach a
client entry by entry. The same collector finds each `TextPackKey` of such a collection in what a message
carries, and the connection's `NetTextDelivery` places a `NetMessage::TextList` with the entries the
client lacks, in its language, between the `HashList` and the message. `TextList` is a replace flag and a
count, then per entry the four key hashes, a variant count and the length-prefixed variants. The client
reports its language with `NetMessage::SendLanguage`, at most once a frame; a change re-sends every
delivered entry as one replacing list. A connection gets ten changes a minute, and a request over that
waits for the next minute instead of dropping the client. The
[text guide](../../how-to/content/text-and-localization.md#server-text-collections) owns the authoring
contract; `OutboundHashCollectorFindsServerTextKeys` and `NetTextDelivery` pin the wire rules.

## Client connection abstraction

`Source/Client/NetworkClient.h` defines `NetworkClientConnection`.

Compressed client/server traffic is one continuous zlib stream flushed with `Z_SYNC_FLUSH`; transport reads may split or coalesce its bytes and are not independent compressed packets. Malformed input cannot be skipped or resynchronized inside the same connection. `stream_decompressor` reports peer-stream failures as `DecompressException`, and `ClientConnection` treats that as a protocol failure: it logs the error, disconnects, and resets its buffers and decompressor so a later reconnect starts from a clean stream. It does not retry the same bytes, continue on the poisoned stream, or reinterpret decompression failure as a UDP-to-TCP fallback condition.

The public surface is transport-neutral:

- `IsConnecting()` / `IsConnected()`;
- byte counters: `GetBytesSend()`, `GetBytesReceived()`;
- `CheckStatus(for_write)`;
- `SendData()`;
- `ReceiveData()`;
- `Disconnect()`.

One `ReceiveData()` call takes everything the transport holds. The socket transport reads until the socket is empty or a pass has collected 1 MiB: a browser yields one WebSocket message per read, so stopping at a partly filled buffer would tie the receive rate to the frame rate. Bytes that arrived before a closure or an error are returned first, and the next call reports the failure.

Factory methods choose transport implementation:

- `CreateInterthreadConnection()`
- `CreateSocketsConnection()`
- `CreateUdpSocketsConnection()`

Concrete files include:

- `NetworkClient-Interthread.cpp`
- `NetworkClient-Sockets.cpp`
- `NetworkClient-UdpSockets.cpp`

The client runtime should depend on the abstract connection interface where possible; transport-specific behavior belongs in the implementation files.

## Server connection abstraction

`Source/Server/NetworkServer.h` defines two server-side abstractions:

- `NetworkServerConnection` — one accepted/active connection.
- `NetworkServer` — listening server lifecycle.

`NetworkServerConnection` owns callback registration and dispatch:

- `SetAsyncCallbacks(send, receive, disconnect)`;
- `Dispatch()`;
- `RequestDisconnect()`;
- `Disconnect()`;
- `GetHost()` / `GetPort()`;
- `IsDisconnected()`.

The settings, the address of the peer and the time of creation are fixed when the connection is created, so any thread may read them. A transport of your own passes the address to the base constructor `NetworkServerConnection(settings, {.Host = host, .Port = port})`; without it the host is empty and the port is zero.

The send callback returns outgoing bytes **by value**, and each transport owns the buffer handed to its socket. A borrowed sender buffer can be refilled by another dispatch or freed during disconnect while an I/O thread is still compressing or sending it. `Disconnect()` clears the callback under the same lock used for invocation, so teardown waits for any in-flight pull and later transport ticks cannot reach a disappearing sender.

`RequestDisconnect()` marks the connection disconnected and requests transport
closure without acquiring send/receive callback locks. The independent
[RPC watchdog](../../reference/scripting/remote-calls.md#runtime-monitoring-and-disconnection)
uses it because an in-flight callback may wait for an output buffer whose owner
is blocked on script entity cover. Ordinary `Disconnect()` still waits for
callbacks and consumes pending disconnect notification once transport closure
finishes. Same-thread re-entry from `DisconnectImpl()` leaves this work to the
outer close. Notification after a transport-only request may be deferred until
ordinary cleanup; interthread peers do not guarantee a return close notification.
Owners must still quiesce callbacks before destruction. The
`NetworkTransportClosureDoesNotWaitForCallbacks` tests cover blocked send/receive,
nested closure, waiting full cleanup and single notification.

`NetworkServer` keeps weak references to every accepted connection. `Shutdown()` first closes registration
against concurrent accepts, snapshots and disconnects all still-live connections, and only then invokes the
transport-specific listener/io-context shutdown and thread join. A connection accepted concurrently with
shutdown is either included in that snapshot or rejected and disconnected by `TrackConnection()`; it cannot
escape between the accept callback and io-thread teardown. Repeated `Shutdown()` calls are no-ops.

The listener releases its port in `Shutdown()`. The `NetworkServer` object itself stays with its io context until the
engine is destroyed, because a TCP connection that is still held somewhere owns a socket of that context. Whoever starts
a `NetworkServer` outside the engine keeps it at least as long as its connections.

`ServerConnection` is the session layer above the transport: buffers, secure channel, activity times and update-file
transfer. It guards all this state itself, so a thread that keeps a reference to the connection
(`Player::HoldConnection()`) may use it without the entity lock of the player. When a player logs in again while the old
session still exists, `Player::SwapConnection()` exchanges the connections of the old and the new `Player`, and other
threads may be sending at that moment. The `Player::Send_*` methods therefore use the connection only under the
connection lock of the player, which they take themselves. This is why a script needs no entity lock for
[`ClientCall` and `PlayerClientCall`](../../reference/scripting/remote-calls.md).

The server runtime bounds admission and lifetime before login:

- `ServerNetwork.HandshakeTimeout` is an absolute deadline from transport creation through the secure and application handshakes. Incoming progress cannot refresh it;
- `ServerNetwork.LoginTimeout` limits time without meaningful pre-login progress (0 disables it). The handshake and
  newly served update-file bytes count as progress, while successful authentication ends pre-login tracking;
  repeated ranges, empty updater requests, remote calls (including failed authentication attempts), and transport
  pings do not count. Served ranges are tracked per connection as a bounded set: past 1024 disjoint ranges a new
  one absorbs the gap to its neighbour, so peer-chosen offsets cannot grow it. This lets a legitimate updater
  continue while preventing messages that do not advance authentication or transfer state from retaining an
  unauthenticated slot;
- `ServerNetwork.InactivityDisconnectTime` limits silence between any inbound messages;
- `ServerNetwork.MaxPreLoginConnections` caps sessions before `ServerConnection`, RPC state, `Player`, and worker-job allocation. `MaxConnections` and `MaxPlayers` independently cap total connections and logged-in players;
- `ServerNetwork.NewConnectionRatePerSec` caps accepts from one source in each one-second window. The source-state table also refuses new identities at its fixed capacity.

The defaults are 15000 milliseconds for the absolute handshake, 300000 milliseconds between login progress, 60000 milliseconds for inbound silence, 100 pre-login sessions, 900 logged-in players, 1000 total connections, and 20 new connections per source each second. The separate pre-login ceiling preserves the remaining total capacity for established players. Zero retains the explicit unlimited configuration for each setting.

A connection that completed its handshake, including a pre-login updater connection, is also dropped when it stops answering pings. `ServerNetwork.ClientPingTime` sets the interval; if the previous ping remains unanswered when the next one is due, the server records `PingTimeout` and hard-disconnects the connection. The in-process interthread transport opts out of this watchdog because its peer lifetime is explicit through the callback channel and a busy shared process can delay both ends together; closing either interthread endpoint still disconnects its peer immediately. It is still pinged for latency measurement, but a late answer merely postpones the next ping. `NeedPing()` schedules both transports; `NeedsPingWatchdog()` selects the disconnect policy. A ping waits behind whatever the connection queued before it, so the server sizes updater responses to the link and does not apply this watchdog or the inactivity limit while the peer still takes such a response, see [resumable file transfer](../runtime/client-updater.md#resumable-file-transfer).

The server pairs `RegisterPingRequest` with `RegisterPingAnswer` and smooths the measured round trip in `GetRoundTrip()`. Unpaired answers are ignored. The client answers from its frame loop, so the value includes client scheduling and is not pure wire latency. It is zero before the first answer. A modified client can hold its answers back and raise the value, so whatever the server grants by it needs a limit of its own.

### Player movement authority

`Game.OnPlayerMovementAuthority(player, cr, ref allowed)` governs movement,
direction, stop reconciliation, lease renewal and arrival reports. `allowed`
starts true only when `cr` is the player's selected actor. An embedding game
must explicitly grant an indirect target and apply its driver/owner policy;
attachment alone grants nothing. `StopChain`, a throwing handler or an unchanged
false value denies the request. Keep this synchronous query free of world mutations.
`OnPlayerMoveCritter` still validates speed and `OnPlayerDirCritter` still validates
direction; neither grants indirect control by itself.

Native requests snapshot authority before changing synchronization cover and retain
the player, selected actor, target and map across callbacks.
They recheck identity, map membership, connection state and revisions of selection
and attachment. The game itself is asked when a request starts, inside each movement
step commit and once after that step; other callbacks only trigger these engine
rechecks. Detaching and reattaching, or switching away and back, invalidates
the original request. Player plans retain both revisions. Control revisions come
from one engine-wide sequence, so logging in with the same persistent player ID
yields a new revision and cannot adopt an old plan.
Another authorized player cannot renew or finish that plan. The movement job
rechecks authority and retires the plan when permission, the driver link or the
session is lost. Script-initiated NPC movement has no player authority owner.
Before each message the packet loop checks that the player still owns the
connection it reads, so a connection displaced by reconnect is never read again.
Movement and direction policies also preserve a replacement plan created by a
callback by checking its movement revision before applying the original request.

`ServerMovementAuthority` exercises encrypted packets, owner and
passenger controls, processing barriers and revocation.
`ServerMovementSessionIdentity` logs out and restores the same persistent player
record, and verifies that the new session gets another control revision and cannot
own the old plan.

### The client reports a movement it finished predicting

The client starts predicting its own movement before its `SendCritterMove` reaches the server. An interrupted plan already sends `SendStopCritterMove` with its final position. When a plan plays to its end, the locally predicted critter, including an indirectly controlled target, sends `SendCritterMoveFinished` with map and critter ids, the plan's end hex, and final position and direction. `Process_MoveFinished` checks that the report names the current plan and reconciles through the same path and blocking checks as a stop. The end hex identifies the plan because the initiating client does not receive the server's `CritterMove` id.

The view captures the plan's local origin before `StopMoving()` clears its server revision. Completion of a server-supplied NPC plan does not report an arrival. A plan the server returns for the player's own order counts as local and reports one.

The maximum fast-forward is `min(round trip / 2, Server.MoveFinishCatchUpMaxMs) + Server.CritterMovingPeriodMs`; without a measured round trip only the movement period applies. An early, stale, invalid, or superseded report is rejected. What an accepted report is ahead by comes out of the [allowance](../runtime/server.md#what-a-player-may-claim) that all claims of a client share, so a run of early arrivals gains no more than any other claim. The connection's message order ensures arrival reconciliation completes before an action request behind it is processed. Ordinary arrival sends no redundant position broadcast; a correction is broadcast only if the reconciled hex differs from the plan's end hex. See [Server Runtime](../runtime/server.md#an-arrival-the-client-predicted-is-reconciled-before-the-request-behind-it).

A **held direction** uses one far-traced, leased plan. `SendCritterMove` carries its order number and lease in projected path distance; the server and observers stop at that boundary. While held, `SendCritterMoveLease {map, critter, plan number, lease distance, sender ms}` renews a few steps ahead. The server adjusts for its projected start distance from the client's and forwards `CritterMoveLease {critter, movement revision, lease distance, progress distance, sender ms}`; observers require the matching revision ([ClientRuntime.md](../runtime/client.md#held-direction-movement)). Like clicks, this shares a timeline. Uplink stalls stop remote copies at the lease; disconnect stops the server plan. A release arriving after that end reconciles along the player's finished plan ([ServerRuntime.md](../runtime/server.md#movement-and-authoritative-state)).

**Lateness:** `SendCritterMove`, `SendStopCritterMove`, `SendCritterMoveLease`, `CritterMove`, `CritterMoveLease` and both `Ping` directions end with sender monotonic milliseconds. `LinkDelayEstimator` measures excess over the median transit in `Network.LinkDelayWindowMs`; idle pings preserve the pre-stall baseline. Plans late by at least `Network.MoveLateCatchUpMinMs` catch up ([ClientRuntime.md](../runtime/client.md#late-plans-catch-up)), and the server gives a renewal the time its plan has waited at the lease, however short. A stamp is only its sender's word, so the server counts a client's message as late by no more than the longest silence of its connection within the last `Network.LinkDelayRebaseMs` (`LinkSilenceTracker`). Messages of one connection never overtake each other, so any message ends a silence, stamped or not. One silence accounts for [a few orders](../runtime/server.md#what-a-player-may-claim) that take back steps already made. Stamps outside ±9223372036854 ms raise `Sender timestamp is outside the native clock range` before sample mutation; lateness is clamped to 0…9223372036854 ms for native nanosecond storage. `CritterMove` also carries the start offset, the server movement revision, the lease (zero plays to the end), whether its recipient ordered the plan, and the [order and refusal numbers](#movement-orders-are-numbered-and-refusals-are-answered). These fields changed movement/Ping wire formats and compatibility.

Movement and lease transport stamps use `nanotime::now()` at encoding, in the same clock domain as Ping. Pausing or clamping `GameTime` must not appear as excess network transit. Movement elapsed time and lease progress still use the simulation clock; transport stamping does not advance them or change the wire layout.

### Movement orders are numbered and refusals are answered

A client counts its movement orders. `SendCritterMove` and `SendStopCritterMove` carry the order's number, the number of the last refusal the client knows of and, for a move, the lease. The server keeps the newest number it has processed (`Player::SetLastMoveOrder()`), and every `CritterMove`, `CritterPos` and `CritterMoveSpeed` names that number to its recipient. A state with a lower number than the client's last order to the critter was sent before the server read that order. The server still has to carry the order out or refuse it, so the client passes the state over. A teleport always applies.

The client carries an order out without waiting for the server. An order carried out as given therefore gets no answer, and every other order for a critter the player sees gets one:

- A **refusal** has a number of its own. The client applies it even when it has given a newer order since. The newer order then arrives with an old refusal number, and the server confirms its result to the player.
- A refusal also ends the direction the player held until then. The client has left that direction, and nothing would renew its lease.
- An order without [authority](#player-movement-authority) is answered only within the session, controlled critter and map it was sent for. The answer covers the controlled critter or one it sees, so asking about a hidden critter tells nothing.
- After a teleport within the map the first order has to start at the critter's hex. One that starts elsewhere was given before the player saw the teleport, and the server refuses it. An order from the right hex shows that the player knows the place and lifts this rule, even if the game refuses the order.

`Player::SwapConnection()` moves both counters with the connection, because the client behind it keeps counting. `ServerAnswersOrdersItDoesNotCarryOut` covers these rules on the server, `NewerOrderOutlivesWhatTheServerDidBeforeIt` and `TeleportOnTheWayPutsEveryoneInOnePlace` on both sides.

### Movement synchronization trace

`Network.MoveSyncTrace` (off by default, too verbose for production) makes the server and every client write
one `MOVESYNC` log line per movement synchronization event, so the three views of one critter — where the
server holds it, where its own client draws it, and where another client sees it — can be laid side by side
after a run. The line is a format rather than prose, written by `TraceMoveSync` (`Movement.h`):

```text
MOVESYNC side=<srv|cl> ev=<event> t=<monotonic µs> st=<synchronized ms> [viewer=<chosen id>] key=value…
```

Monotonic `t` aligns processes on one machine. Cross-machine `st` latency is approximate because time-sync delivery lags. `viewer` identifies each client, including embedded clients sharing a log. Stable trace fields follow; the corresponding movement/network handlers own each event.

| Side | Event | Fields |
| --- | --- | --- |
| srv | `move_req` | `cr player client_start server_hex steps bridge caught_up claim_ms joined truncated speed late_ms catchup_ms rtt_ms` |
| srv | `move_start` | `cr revision start end start_off end_off whole_ms offset_ms lease_ms speed was_moving initiator observed` |
| srv | `lease_req` | `cr revision seq lease_ms late_ms catchup_ms elapsed_ms` |
| srv | `step` | `cr revision hex elapsed_ms runtime_ms observed` |
| srv | `stop` | `cr revision reason hex off broadcast elapsed_ms runtime_ms` |
| srv | `stopmove_req` | `cr client_hex server_hex reconciled final_hex after_end claim_ms accepted late_ms rtt_ms` |
| srv | `finish_req` | `cr reported_end client_hex server_hex remaining_ms allowed_ms claim_ms rtt_ms outcome` |
| srv | `speed_change` | `cr revision old_speed speed hex elapsed_ms runtime_ms rebased_ms whole_ms` |
| srv | `send` | `cr to own kind(move\|pos\|teleport) hex [end offset_ms] [off for pos] [order refusal except for teleport]` |
| cl | `move_send`, `stop_send`, `finish_send`, `lease_send` | acting client requests; move and stop: `order`; lease: `cr seq lease_dist` |
| cl | `lease_recv` | `cr revision lease_ms late_ms behind_ms catchup_ms` |
| cl | `hold` | `cr own on elapsed_ms` |
| cl | `frames` | `n ms max_ms` |
| cl | `dir_plan` | `cr reason(start\|turn\|extend\|resume) dir speed steps slid hex` |
| cl | `move_recv`, `pos_recv`, `teleport_recv` | `cr own …`; position: `jump err_px`; movement: `start_off end_off joined lease_ms late_ms ahead_ms catchup_ms smooth_ms`; both: `order refusal` |
| cl | `outdated_recv` | `cr kind(move\|pos\|speed) order last_order` |
| cl | `speed_recv` | `cr own old_speed speed hex elapsed_ms rebased_ms whole_ms` |
| cl | `step`, `arrive` | displayed hex and plan end; `arrive` also `off_before off_after` around the stop re-split |
| cl | `in`, `out` | `cr own hex`, plus `moving` on `in` |
| cl | project `mark`, `input` | `label=begin:<name>` / `end:<name>`; `state=<keys or stick> pattern_ms` |

On `move_start`, `observed=1` marks a plan that had a player or spectator watching when the server scheduled it. Find the `stop` event with the same `cr` and `revision`. Compare `elapsed_ms` (progress processed by the server) with `runtime_ms` (time on the plan clock, limited by any active lease). The clock can run past `whole_ms`. Check the step history and stop reason before attributing a gap to a delayed worker.

Not every route has a `stop` event. A route that another one replaces, or that a transfer or an attachment ends, has none: take its last `step`, or the next `move_start` with `was_moving=1`. After a `speed_change` compare with the `whole_ms` of that event. On a player's own stop, `hex` and `elapsed_ms` describe the place the player reported and the server accepted. `observed` on `step` tells whether a player saw the critter at that step, so a route seen only on part of its way can be judged by that part.

`joined` counts traversed prefix steps; `caught_up` counts the missing steps the server walked at once before the plan, and `bridge` those it put in front of the plan; `server_hex` is the position before either. `claim_ms` is the walking time between the reported place and the one the critter's movement had then, which the [allowance](../runtime/server.md#what-a-player-may-claim) pays for. On `stopmove_req`, `accepted=0` says that the allowance did not cover the claim. `late_ms` exceeds usual transit; on `move_req`, `catchup_ms` is the time the new plan starts with on its clock. On `lease_recv`, `behind_ms` is how far the copy was behind the critter. Zero `lease_ms` runs to the end; `hold on=1` waits at the lease. `after_end=1` reconciles a finished player plan. On `speed_change`, `runtime_ms - elapsed_ms` is way the critter still owes; its clock keeps it at the new speed. `outdated_recv` reports a state the client passed over because of a newer order of its own; `refusal` other than `0` numbers a refusal. `own=1` corrects the recipient's chosen critter. `jump` is hex displacement; `err_px` is drawn-position error. Normalization can change the hex without moving the picture. Between `out` and `in`, the old position is unknown. Login `in` identifies the chosen viewer. Movement runs once per frame: frame starvation is host evidence, not synchronization evidence.

`finish_req` outcomes are `accepted`, `not_moving`, `attached`, `stale_plan`, `too_early`, `over_allowance`, `invalidated`, `superseded`, `rejected` and `reconcile_failed`. `BuildTools/move_sync_analysis.py` merges server and client logs, cuts them into scenarios and reports convergence, lag and corrections; see [Analyse movement synchronization traces](../../how-to/project/content-and-diagnostics-tools.md#analyse-movement-synchronization-traces). Scenario marks, harnesses and acceptance thresholds belong to embedding tools. Keep this verbose trace disabled in production.

### Disconnect reasons

Every close records its cause in `DisconnectReason`, and `HardDisconnect(reason)` requires callers to choose one:

| Reason | Cause |
|---|---|
| `None` | still connected |
| `ClientClosed` | the transport reported that the peer disappeared; voluntary quit and lost network are indistinguishable here |
| `InactivityTimeout` | no inbound message before `InactivityDisconnectTime` |
| `PingTimeout` | the previous ping was not answered |
| `LoginTimeout` | the absolute handshake deadline or progress-based pre-login deadline expired |
| `ProtocolError` | malformed/unexpected data, output that could not be built or handed to the transport, or failed connection publication |
| `UpdaterError` | invalid update-file request |
| `ServerShutdown` | orderly server stop, also for sessions before login |
| `ScriptRequest` | `Player.HardDisconnect()` from script |
| `LoginFailed` | login rolled back after a server-side failure |
| `ReplacedByReconnect` | a new login for the same account replaced this session |
| `RpcRuntimeLimit` | an unfinished inbound RPC, ready input queue or pending-handler count reached its configured limit |

The first recorded reason wins, preventing the transport's later generic `ClientClosed` callback from overwriting the specific cause. The reason appears in the closed-connection log and is available to `OnPlayerLogout` handlers through `Player.GetDisconnectReason()`. `ServerConnectionRecordsWhyItWasDisconnected` pins this contract.

The end of a session wins over a new login of the same player. Once the server has begun to log a player out or to destroy it, a login to that player throws `Existing player is logging out and cannot reconnect`, and the new connection closes with `LoginFailed`. The client has to connect and log in again after the logout is complete.

`ServerConnectionHandshakeTimeoutIsAbsolute`, `ServerDisconnectsPreLoginConnectionAfterLoginTimeout`, and `ServerEngineConnectionAcceptPredicates` cover the admission deadlines and population boundaries, while
`NetworkServerInterthreadCopiedListenerRejectsAfterShutdown`, `ServerConnectionPingsEveryTransportButWatchdogsOnlyRemotePeers`, and the transport shutdown tests cover accepted connection ownership, concurrent accept rejection, and the interthread watchdog exemption.

On the client side, `ClientConnection` also bounds silence. During secure-channel handshaking, or while a ping is outstanding, receiving no bytes for `ClientNetwork.PingTimeout` milliseconds (default 30000; zero disables the timeout) takes the ordinary disconnect path. Any incoming bytes count as progress, avoiding a false timeout during a large update portion; debugger sessions suppress this watchdog. A reconnect clears the pending ping. `Source/Tests/Test_ClientUpdater.cpp` covers a silent updater server.

Server-side connection owners must call `DropAsyncCallbacks()` before destruction. It clears send, receive, and disconnect callbacks under their locks and waits for a callback already in progress, including a disconnect notification racing transport teardown (`Source/Server/ServerConnection.cpp`).

`NetworkServer` starts transport-specific servers through factories:

- `StartInterthreadServer()`;
- `StartUdpSocketsServer()`;
- `StartAsioServer()` when `FO_HAVE_ASIO` is enabled;
- `StartWebSocketsServer()` when `FO_HAVE_WEB_SOCKETS` is enabled;
- `CreateDummyConnection()` for tests/special paths.

The listen ports and the client connect endpoint are configured per transport:

- **TCP** listens on `Network.ServerPort`; **UDP** on `Network.ServerPort + Network.UdpPortOffset`.
- **WebSocket(S)** listens on `Network.WebSocketPort`.
- The client connects plain TCP/UDP to `ClientNetwork.ServerHost`:`Network.ServerPort`, and
  WebSocket(S) to `ClientNetwork.WebSocketHost`:`Network.WebSocketPort` — so the WebSocket endpoint
  can keep a hostname (for its TLS certificate) while the TCP/UDP endpoint can be a raw IP, letting a
  native client connect without DNS resolution.

Each endpoint is configured explicitly: the WebSocket host and port are independent settings, not
derived from `ServerHost` / `ServerPort`.

Socket diagnostics must not use `std::error_code::message()`, `std::system_error::what()`, `strerror()`,
or `FormatMessage()` directly because those APIs return text in the host OS locale. Route socket failures
through `net_sockets::error_text()` instead. It maps common network conditions to stable English names and
always retains the native category and numeric code; unknown conditions use the English fallback
`Network error (<category>:<code>)`. Listener startup exceptions must also add the transport and port so
an occupied TCP or WebSocket endpoint is actionable without relying on localized system text.

Concrete files include:

- `NetworkServer-Interthread.cpp`
- `NetworkServer-UdpSockets.cpp`
- `NetworkServer-Asio.cpp`
- `NetworkServer-WebSockets.cpp`

### Async transport connection lifetime & threading

The socket-based server connections (`Asio`, `WebSockets`) run their io loop on a dedicated thread while
the engine worker pool drives `Dispatch()`/`Disconnect()` on the connection from other threads, so the
connection wrapper's lifetime must be disciplined:

- **The wrapper must never be dereferenced by an io-thread callback after the engine drops it.** The Asio
  transport gets this for free by capturing `shared_from_this()` in every async read/write handler. The
  WebSockets transport wires its persistent websocketpp handlers post-construction (a `Start()` method,
  because `weak_from_this()` is unusable in the constructor) and each handler locks a `weak_from_this()`
  before touching the wrapper; an unguarded raw `this` capture permits use-after-free.
- **Transport close-state changes must run on its I/O thread.** The WebSockets backend uses
  `asio::post(connection->get_raw_socket().get_executor(), ...)` to enqueue `connection->close()` from
  both disconnect and wrapper destruction. The backend currently has one dedicated I/O thread, so close
  cannot overlap its read/termination handlers. Direct `close()` on an engine thread is unsafe: its state
  lock does not protect against the unlocked close-state writes in `terminate()`. The queued handler
  captures only the weak backend connection and locks it when executed; it never captures the wrapper
  or a strong backend owner. The Asio transport owns its socket directly, and a socket is not safe for
  concurrent use, so every write and close goes through `asio::dispatch(_socket.get_executor(), ...)`: it
  runs at once on the I/O thread and is queued from any other thread. The queue keeps the order, so a batch
  dispatched before a disconnect reaches the socket before the close, and `Shutdown()` queues the stop of the
  I/O loop behind the closes of its connections.
- **The wrapper must not extend the underlying connection's lifetime past its owning io_context.** The
  WebSockets backend connection has Asio timers and pending operations bound to the endpoint's io_context. Its
  wrapper therefore holds the connection **weak** and locks per use. A retained strong owner could destroy
  the backend after that context is gone, causing use-after-free during shutdown. The Asio wrapper owns its
  socket, so its `NetworkServer` has to outlive it.

### Output pacing and listener recovery

`Asio` and `WebSockets` keep at most one batch of a connection in flight. The next `SendCallback()` runs only
after the previous batch is written, so a peer that stops reading also stops the server from taking, sealing and
copying more data for it, and sealed chunks leave in the order they were produced. Untaken data stays in the
output buffer of `ServerConnection`, where the output limit of the updater counts it.

- **A dispatch during a write is remembered.** Both transports take the data appended meanwhile once the write
  completes, without waiting for another dispatch. `NetworkServerConnection` keeps this state for them:
  `StartOutput()` admits one writer at a time, `TakeOutput()` returns the next batch and stops the output when there
  is none or when it fails, and `StopOutput()` stops it when a later step fails. The WebSockets backend reports a completed write through
  `set_output_drained_handler()`, a local addition to the vendored websocketpp.
- **Ping replies do not accumulate.** While a write is pending, only the latest ping waits for its reply, which
  RFC 6455 section 5.5.3 allows. An idle connection answers at once.
- **A failed accept does not end the listener.** Running out of descriptors, for example, fails every accept until
  some are released. Both transports try again after 500 ms; the TCP one logs the first failure of a series and the
  recovery.
- **A certificate that cannot be loaded does not end the listener.** `ServerNetwork.WssCertificate` and
  `ServerNetwork.WssPrivateKey` are read again for each connection, so a renewed pair needs no restart. When the
  pair is missing, damaged or does not match, which happens while a renewal replaces the two files one after the
  other, new connections use the last pair that loaded. The failure and the recovery are logged once each. A pair
  that cannot be loaded at startup still prevents the server from starting.
- **Only the RFC 6455 handshake is accepted.** A request with another `Sec-WebSocket-Version`, or without one, gets
  `426 Upgrade Required` with `Sec-WebSocket-Version: 13`: `ServerNetwork.MaxBufferedInputSize` does not limit
  messages of the oldest draft. An HTTP request body is refused with `413` before it is read.

`NetworkServerAsioWritesDispatchedBatchBeforeItsClose` checks that order, and
`NetworkServerAsioPeerHangupDuringDispatchIsSafe` closes the peer while a worker keeps sending; run it under
ThreadSanitizer.

`Test_NetworkServer.cpp` covers each transport end-to-end (interthread, Asio accept-rearm and shutdown with an
accepted TCP connection, and a real websocketpp client that sends a frame then relies on server shutdown to
disconnect it). `NetworkServerWebSocketsQueuesCloseAcrossPeerAbortAndRetainedWrapper` also covers peer
abort, repeated disconnect, exactly one notification and a wrapper retained after endpoint destruction.
`NetworkServerWebSocketsRebindsPortLeftInTimeWaitByPreviousServer` makes an old listener close a real
connection first, proves with an independent bind probe that a POSIX kernel still reserves the port, and
then starts the real WebSocket server on that port; `NetworkServerWebSocketsRefusesPortHeldByIndependentListener`
keeps a live listener with and without `SO_REUSEADDR` as the owner that must still refuse it. The probe
precondition is POSIX-only because Windows never reserves the port, so on Windows the first case guards the
unchanged policy.
`NetworkServerWebSocketsHoldsNextBatchUntilPreviousIsWritten`, `NetworkServerWebSocketsDeliversEveryDispatchedBatchInOrder`
and `NetworkServerWebSocketsAnswersOnlyLatestPingWhileWriteIsPending` cover pacing with a peer that does not read.
`NetworkServerWebSocketsKeepsListeningWhileCertificateIsUnreadable` replaces the certificate files of a running
listener, and the two `...ResumesAcceptAfterDescriptorExhaustion` cases, which need Linux, take the last free
descriptor away from the process. UndefinedBehaviorSanitizer builds leave these two out: the sanitizer opens a pipe
to check a pointer and ends the process when no descriptor is free. MemorySanitizer builds leave the certificate case
out: LibreSSL takes random bytes from libc and hashes in assembler, and the sanitizer sees neither of them write.
Run these tests and the unchanged `SecureChannelRunsOverWebSockets` under ThreadSanitizer and
AddressSanitizer to check state serialization and lifetime separately.

## Ordered UDP transport

`Source/Common/NetworkUdp.h` implements an ordered/reliable payload layer over UDP.

Packet types:

- `Connect`
- `Challenge`
- `Accept`
- `Payload`
- `KeepAlive`
- `Disconnect`

UDP session admission starts with a stateless reachability check. An initial `Connect` has no cookie; the server answers with a 16-byte `Challenge` cookie authenticated by an ephemeral server secret and bound to the source host, source port, client salt and a ten-second monotonic-time bucket. The client echoes that cookie in its next `Connect`. The server accepts the current or previous bucket and allocates a transport only after validation, so a spoofed source cannot create session or pre-login application state. The packet version is 2; mismatched UDP peers time out and use the existing TCP fallback.

Allocation is also bounded before it happens: the UDP server retains at most 4,096 sessions globally (or a lower positive `ServerNetwork.MaxConnections`) and 256 sessions per source host. A receive pass handles at most 256 datagrams before connection sending and cleanup run, and an application-rejected connection is never inserted into the session maps. These transport ceilings remain active when application admission settings are unlimited.

`UdpTransportOptions` controls:

- `MaxPayload`
- `MaxPendingBytes`
- `MaxReorderAhead`
- `ResendMargin` (`timespan`)
- `MaxResendTimeout` (`timespan`)
- `ConnectRetry` (`timespan`)
- `Redundancy`

The resend timeout adapts to the measured link. An acknowledgement that retires a packet sent only once gives a round-trip sample, measured from the packet's send to the acknowledgement's arrival; when it retires several such packets, the newest one is used. A packet that was resent gives no sample (Karn's rule), because the acknowledgement cannot tell which copy arrived. The samples are smoothed as in RFC 6298: the smoothed round trip moves by 1/8 of each new sample's difference and its variation by 1/4. A packet is resent after the smoothed round trip plus four variations, but at least `ResendMargin` beyond the smoothed round trip, and never later than `MaxResendTimeout`. The margin floor matters on a slow link that holds a steady queue: its samples barely vary, and without the floor a small delay would resend the whole queue. Before the first sample the timeout is one second, clamped to `[ResendMargin, MaxResendTimeout]`. Every further timeout of the same packet doubles its wait up to `MaxResendTimeout`, so a stalled link is not flooded with copies. `Reset()` forgets the estimate. Servers and clients take the bounds from `Network.UdpResendMargin` and `Network.UdpMaxResendTimeout` in milliseconds; the channel rejects a margin that is not positive or exceeds the maximum with `NetworkUdpException`, and the UDP server checks them before it starts listening.

The timeout is only the fallback for the end of a stream and for a dead link. A packet is resent at once when at least three packets sent after it have arrived, so one loss costs a round trip and does not stop the stream. The count follows the order of sends, not sequence numbers, so a lost resend is found in the same way.

`UdpSendWindow` bounds the bytes in flight. It starts at 64 KiB, never exceeds `MaxPendingBytes` (`Network.UdpWindowSize`) and changes at most once per round trip:

- it doubles while it holds the stream back and grows by a quarter after the first sign of congestion;
- it stops growing when the round trip exceeds the shortest one of the last 10-20 seconds by 40 ms, and shrinks at 80 ms;
- it shrinks when more than 10% of the round's bytes and at least three packets were lost. Rarer loss is taken for noise of a radio link;
- it halves when at least three packets time out with no delivery after them. The floor is 16 KiB.

Sends are spread over the round trip instead of leaving as one burst, because the receiving client reads its socket once per frame. `CanAcceptPayload()` and `NeedSend()` therefore depend on the time. The UDP client and server ask the system for socket buffers of twice `Network.UdpWindowSize`; the system may grant less. `Redundancy` copies accompany only new data that left completely, because a stream held by the window reveals its losses through later packets.

The packet header acknowledges 32 packets past the cumulative sequence. A `KeepAlive` continues these bits in its payload for up to 2,048 more packets, least significant bit first, and always carries at least one byte. A peer built before this extension ignores a `KeepAlive` payload, so the packet version stays 2. Until a peer sends such a payload, the sender assumes that it reports only the header bits: it doesn't resend packets past them until they are reported, and it limits the rate to 2.5 MiB/s with bursts of 32 KiB, which fit a default socket buffer.

`UdpPacketInfo` carries parsed packet data:

- packet type;
- session ID;
- sequence number;
- acknowledgement sequence;
- acknowledgement bitmask;
- extra value;
- payload bytes: stream data, or further acknowledgement bits in a `KeepAlive`.

`UdpOrderedChannel` owns session state and reliable ordering:

- session state: `GetSessionId()`, `HasSession()`, `SetSessionId()`, `Reset()`;
- output readiness: `NeedSend()`, `CanAcceptPayload()`;
- packet creation/resend: `PrepareOutput()`;
- incoming sequence handling and round-trip samples: `HandleIncomingPayload()`, which takes the arrival time;
- ordered delivery: `HasReadyData()`, `ExtractReadyData()`;
- disconnect: `MakeDisconnectPacket()`.

Standalone helpers:

- `MakeUdpConnectPacket()`
- `MakeUdpChallengePacket()`
- `MakeUdpAcceptPacket()`
- `TryParseUdpPacket()`

When changing UDP behavior, validate cookie admission, session and receive-pass ceilings, acknowledgement handling, pending-byte limits, resend timing and its round-trip estimate, the send window and pacing on lossy and slow links (`NetworkUdp::BulkThroughput`), a peer that reports only the header bits, packet parsing, disconnect handling, and redundant tail packets.

## Relationship to entity and property state

First check the [property declaration](../entity-and-property-model/index.md#property-runtime), then the recipient. `Player` builds an initial snapshot with `StoreData(owned)`. Later, the server's `OnSend*Value` post-setters route individual changes. A client entering view later receives the current snapshot. It needs no replay of prior changes.

| Subject | Recipient of `OwnerSync` | Recipient of `PublicSync` |
| --- | --- | --- |
| `Player` | That player's client | Same client |
| `Critter` | Its controlling player, if any | Controller and current observers |
| Direct inventory item | Controller if the item can be sent | Controller and observers allowed by the inventory visibility rule |
| Dynamic item on a map hex | None | Players who see the item and eligible map spectators |
| `Map` or `Location` | None | Players and spectators on the corresponding map or maps |
| `Game` | None | Connected players receiving global state |

`Item::CanSendItem` excludes hidden items. Observers receive an inventory item only if the optional `CheckInventoryItemVisibility(item)` rule permits it. The default is private. `ServerEngine::OnSendItemValue` skips static items, items without an ID, unplaced items and items inside other items. An item's project-defined owner ID gives its holder no network privileges. Custom entities use [holder-entry rules](../entity-and-property-model/index.md#inner-entities-and-holders).

**Writes from clients** have a separate permission check. `Player`, `Chosen` and `ChosenItem` accept a synchronized property with `ModifiableByClient` or `ModifiableByAnyClient`. Public targets require both `PublicSync` and `ModifiableByAnyClient`. The usual client property path has no custom-entity write route. During a client write, the server suppresses an immediate echo of that entity and property to the sender. If the game needs an explicit acceptance or refusal, send a request and a separate reply.

**Check both deliveries.** In the [device example](../../how-to/mechanics/validated-action.md), let another player observe an activation and a third enter afterwards. Both should see the updated `DeviceActivations`. Only the controller should receive the actor's `ActionEnergy`. Neither observer should receive the server's `DeviceOwnerId` or the caller's reply. This extends the sandbox test, which uses one client.

## Transport selection

The client may opt in to `ClientNetwork.RequireInterthreadTransport`: a missing in-process listener immediately fails connection instead of opening any socket transport. The default is false. This is an embedded-client transport constraint, independent of server authentication. [Client runtime](../runtime/client.md#server-connection-and-message-dispatch) describes the connection result; [server runtime](../runtime/server.md#native-admission-hooks) owns the separate native pre-login and per-message admission hooks.

The source tree supports several connection families:

- interthread transports for in-process/test-style communication;
- socket transports;
- UDP socket transports backed by `UdpOrderedChannel`;
- ASIO server support when built with `FO_HAVE_ASIO`;
- WebSocket server support when built with `FO_HAVE_WEB_SOCKETS`.

Build availability is controlled by compile-time feature toggles and platform dependencies. For build toggles and package workflow, see [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).

### A listener that cannot bind is retried before the startup gives up

A restart races the process it replaces for its ports, and a socket that frees itself within seconds
can still be held when the new server has already loaded its world. Failing on the first attempt would
throw that work away. Each remote listener is therefore started through
`ServerEngine::StartConnectionServer`, which retries until `ServerNetwork.ListenRetryTime` runs out,
waiting `ServerNetwork.ListenRetryDelay` between attempts.

Past the deadline the original exception is rethrown and the startup fails, because a server nobody
can reach is not a started server — the retries buy the losing side of the race some time, they do
not turn a dead port into an acceptable state. The interthread transport is not part of this: it
binds nothing another process could hold, so a failure there is a defect rather than a race.
Every retry line names the failure it follows, so a refusal that changes between attempts is visible in the log.

The retries cannot outwait a port that the previous process left in `TIME_WAIT`. A POSIX kernel keeps the
local port of a connection the old server closed first reserved for tens of seconds and refuses a bind
without `SO_REUSEADDR` with `Address already in use`, although no process owns the port. The plain TCP
listener's acceptor already sets the option, and the WebSocket listener sets it before `listen` on every
platform except Windows. A socket still in `LISTEN` keeps refusing the bind whatever options its owner
chose, so an occupied port stays an error. Windows never blocks a bind on `TIME_WAIT`, and there two
sockets that both set `SO_REUSEADDR` share the port of a live listener, so the WebSocket listener keeps
the default option on that platform.

A predecessor built without this rule leaves `TIME_WAIT` sockets that carry no `SO_REUSEADDR`, and one
new listener with the option does not bypass them. The first restart over such a predecessor may still
wait for those sockets to expire; neither a different port nor an unbounded retry is a remedy.

## Tests to inspect

Relevant tests include:

- `Source/Tests/Test_NetworkUdp.cpp`
- `Source/Tests/Test_NetworkClient.cpp`
- `Source/Tests/Test_NetworkServer.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp` for the in-process client/server handshake and connection-event path.

## Change routing

`NetMessage::CritterInventory` (93) replaces the inventory that an observer sees. It carries the critter id and a `uint32` count, then the id, prototype, public properties and visible inner entities of each item. An empty replacement clears the last visible item. The server sends it after a visible item enters or leaves the inventory, after an item's `Hidden` changes and on `Item.RefreshVisibility()`. The owner never receives this message. Separate messages tell the owner about every added and removed item, and ordinary property updates deliver the changed values.

Between two replacements an observer receives a changed `PublicSync` property of an item only while the [inventory visibility rule](../runtime/server.md#bounded-map-views) admits that item. A write that changes the rule's answer neither adds the item to the observer's view nor removes it. After such writes call `Item.RefreshVisibility()` once. The replacement covers every item of the critter. `InventoryVisibilityChangesReachObserversWithTheNextRefresh` checks this delivery over a real connection.

- Binary framing and hash serialization: `Source/Common/NetBuffer.*`.
- Encryption and peer authentication: `Source/Common/SecureChannel.*` and `Source/Common/NoiseProtocol.*`.
- Ordered UDP behavior: `Source/Common/NetworkUdp.*`.
- Client transport abstraction and implementations: `Source/Client/NetworkClient*`.
- Server transport abstraction and implementations: `Source/Server/NetworkServer*`.
- Entity/property replication semantics: [Entity Model](../entity-and-property-model/) and generated metadata/property code.
- Build feature toggles: [Build Workflow](../../how-to/build/) and [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).

## Validation checklist

1. Run UDP, client, and server network tests relevant to the changed transport.
2. Validate both connect/accept and disconnect paths.
3. Validate partial receives and message framing when changing `NetInBuffer` / `NetOutBuffer`.
4. Validate hash resolution and hashed string delivery across client and server builds.
5. Validate property synchronization when message layout or property-data serialization changes.
6. Validate platform-specific transport availability when touching ASIO/WebSocket/socket code.

## Off-map attachment delivery

`AddCritter` and `CritterAttachments` both carry the attached flag, the master ID and the full list of attached IDs, in that order. The client sets `AttachMaster` before `IsAttached` so attachment callbacks can resolve the master when an already attached rider enters view. A player who logs in or reconnects while attached, for example seated in a vehicle, therefore resolves the master for movement control without a later update; `AddCritterCarriesAttachmentState` in `Source/Tests/Test_ServerEntityLifetime.cpp` checks the snapshot. The master may enter view later. Map transfer temporarily detaches riders, sends initial world data and restores the links. The restored master's snapshot must then reach the receiving clients.

When the transfer leaves the current map, `MapManager::Transfer` detaches the riders silently, removes the master from the view and only then announces the riders. A client therefore sees the master finishing before `IsAttached` drops and can tell a departing seat from a dismount: `CritterHexView` keeps the rider mounted on a fading master. If the transfer is interrupted after the detach, the announcement still goes out on exit, together with the master's own snapshot when it stayed in place. A transfer inside one map announces the detach at once.

Local-map recipients follow critter visibility and spectators. Off the map, `Critter.SendAndBroadcast_Attachments` sends to the source's current `OffMapGroup`. Its own player receives one copy; the group path pins player handles and excludes that player and duplicates. The membership shared lock stays held through enqueue, ordering these snapshots before a member's removal and next map load.

The off-map path uses `Player.Send_Attachments` with its internal recipient guard. Under the connection lock it requires both the expected controlled critter and a last successfully queued `LoadMap` that selected no map. A player pinned before a controller switch cannot receive the old group's later snapshot. `Send_LoadMap` invalidates its transient context before writing and publishes the new ID only after its output accessor completes. A failed attempt leaves the context unknown. `SwapConnection` moves that context with its connection, including rollback, so a new connection remains unknown until its first successful map load.

A bounded map viewer receives no off-map attachment updates. `ReturnFromViewMap` restores the controlled critter; the project then covers its group and calls `SendOffMapGroupInfo`. That call adds the other members before sending everyone's current attachment state, restoring changes made during the view without another mutation. Generic initial info retains its existing cover and leaves group fan-out to scripts. Managed `Sync.LockPlayerCritterInitialInfoGraph` prepares the complete return graph.

Off-map delivery changes no wire or save format. See [client snapshots](../entity-and-property-model/index.md#client-attachment-snapshots). `CritterGlobalAttachmentSnapshotsReachOnlyTheirGroupOnce` checks encrypted packets, identities, privacy, deduplication and view return in `Source/Tests/Test_ServerMoveReconciliation.cpp`. The getter test checks independent copies with unloaded IDs.
