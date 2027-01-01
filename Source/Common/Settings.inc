// FOnline Engine
// SPDX-License-Identifier: MIT

#if !defined(SETTING) || !defined(SETTING_GROUP) || !defined(SETTING_GROUP_END)
#error SETTING or SETTING_GROUP or SETTING_GROUP_END not defined
#endif

// A group has one subject and one recipient: Common goes to both sides, Client to the client and the tools, Mapper to the tools alone,
// Server to the server and the build; only Common and Client groups reach a player

///@ ExportSettings Common
SETTING_GROUP(Common, virtual BaseSettings)
SETTING(string, Common, GameName, "FOnline"); // Game name, used in the window title, the server health file, the agent host and the installer
SETTING(string, Common, GameVersion, "0.0.0"); // Game version, used in logs, the server health file and the installer
SETTING(vector<string>, Common, Languages, "engl"); // Languages the game is built in, as 'language' or 'language:parent' entries, a parent before its children: a text a language lacks comes from its parent, or from the first language when it names none; the first one also replaces a saved language that is no longer built
SETTING(string, Common, UnpackagedSubConfig); // Sub-config an unpackaged application applies when the command line names neither a config nor a sub-config
SETTING(bool, Common, Packaged); // Read only. If true, the application runs from a package: its config is embedded and its packs are read from ResourcesPath; otherwise it reads the project config and the baked directories of Baking.BakeOutput
SETTING(bool, Common, AsyncLogWrite, false); // If true, log messages are written to file and console from a dedicated background thread
SETTING(bool, Common, NonInteractive, false); // If true, system error dialogs log the error and request a failed exit without waiting for user input
SETTING(bool, Common, FatalOnReportedError, false); // If true, an unattended process requests a failed exit on any reported error, as automated test and agent-driven runs need; if false it only logs a reported non-fatal error and keeps serving other clients, a fatal error always requests a failed exit
SETTING(bool, Common, ReportedErrorDialog, true); // If false, a running interactive application logs non-fatal reports without opening the system error dialog. Fatal and startup reports keep their usual dialog policy
SETTING(vector<string>, Common, SecretSettingTokens, "secret", "token", "password", "apikey"); // Case-insensitive substrings that mark the name of a setting, an agent argument or an entity property as a credential, shown as "***" in the command-line log, in agent answers and in the agent audit
SETTING(string, Common, UserWritablePath); // Read only. Writable data root for everything written at runtime - log, cache, resource overlay, self-updated binaries, server database. Resolved at startup before anything is read from disk and therefore NOT settable from a config file: the command line names it, otherwise an INSTALLED marker beside the executable selects the per-OS user data dir plus the project name (Windows %LOCALAPPDATA% else %APPDATA%; macOS/iOS ~/Library/Application Support; Linux/Android $XDG_DATA_HOME else ~/.local/share), and without a marker everything stays relative to the working directory. Read-only base resources stay where they are with this dir layered on top
SETTING(string, Common, ResourcesPath, "Resources"); // Application resources directory; server client-distribution packs use its Client subdirectory
SETTING(string, Common, CachePath, "Cache"); // Cache directory, which also holds the local config with the player's saved options
SETTING(string, Common, PlatformBinariesPath, "PlatformBinaries"); // Per-platform client runtime binaries directory served by the updater
SETTING(int32_t, Common, DebugFrameTimeCapMs, 100); // Longest game-time step of one frame in milliseconds while a debugger is attached or the server runs without networking; the rest of a longer stall is cut out of game time, 0 to disable
SETTING_GROUP_END(Common);

///@ ExportSettings Common
SETTING_GROUP(Script, virtual BaseSettings)
SETTING(int32_t, Script, OverrunReportMs); // Time in milliseconds a script entry or its wait for an entity lock may take before it is reported, in every scripting backend, 0 to disable; debug builds never report
SETTING(bool, Script, ManagedInteropProbeOnStart, false); // If true, every native-to-managed transport the runtime can use is checked once scripts start, one INTEROP-TRANSPORT log line per check; qualifies a client no test suite runs on, such as a browser or a device
SETTING(bool, Script, ManagedInterpreterOnly, false); // If true, managed scripts run through the Mono interpreter although the platform has a JIT, so an interpreter-only target such as Web can be measured on a desktop; the first script backend of the process decides for all of them
SETTING(bool, Script, ManagedDeepTrackEntityWrappers, false); // If true, every managed entity wrapper is also tracked weakly so shutdown can name the wrappers that still hold a native entity reference; costs a dictionary write per wrapper, while the live wrapper count shutdown reports is always kept
SETTING(bool, Script, ManagedServerPatchesEnabled, false); // If true, the server applies script patches (ScriptPatches.Apply); the woven patch points cost the same either way
SETTING(bool, Script, ManagedClientPatchesEnabled, false); // If true, a client applies the script patches its server sends; each client reads its own config
SETTING_GROUP_END(Script);

///@ ExportSettings Common
SETTING_GROUP(AngelScript, virtual BaseSettings)
SETTING(bool, AngelScript, DebuggerEnabled, false); // If true, the AngelScript debugger endpoint listens and scripts are compiled with line information and without optimization, so they run slower
SETTING(string, AngelScript, DebuggerBindHost, "127.0.0.1"); // AngelScript debugger TCP bind host
SETTING(vector<string>, AngelScript, MutableGlobalsAllowedNamespaces); // AngelScript namespaces (matched as prefixes) whose module-level globals may be mutable (everywhere else const-only)
SETTING(vector<string>, AngelScript, AttributedFunctionDirectCallAllowedNamespaces); // AngelScript namespaces (matched as prefixes) whose functions may call attributed functions ([[Event]], [[TimeEvent]], etc.) directly instead of going through the runtime dispatcher
SETTING(vector<string>, AngelScript, ExtraDirectCallBlockingAttributes); // Project-defined attribute names that should also block direct AngelScript-to-AngelScript calls in addition to the engine's built-in dispatcher-bound list
SETTING_GROUP_END(AngelScript);

///@ ExportSettings Server
SETTING_GROUP(ManagedScript, virtual BaseSettings)
SETTING(string, ManagedScript, ProjectName, "FOnline"); // Base file name of the generated managed project
SETTING(string, ManagedScript, MsBuild, "dotnet msbuild"); // Managed msbuild command: a path to the executable, or a complete command when the value contains a space
SETTING(vector<string>, ManagedScript, Dirs, "Engine/Source/Scripting/Managed/CoreScripts", "Scripts"); // Managed script source directories, top-level .cs files of each are compiled in place
SETTING(string, ManagedScript, GeneratedDir); // Directory for generated managed scripts and project files (empty targets the build GeneratedSource/Managed directory)
SETTING(vector<string>, ManagedScript, ExtraSources); // Extra managed source files as 'target,path' entries; the target is Server, Client or Mapper, or * for all of them
SETTING(vector<string>, ManagedScript, ExtraReferences); // Extra managed assembly references as 'target,reference' entries; the target is Server, Client or Mapper, or * for all of them
SETTING(vector<string>, ManagedScript, Analyzers); // Roslyn analyzer project paths referenced by the generated managed project, so their diagnostics run in the script build
SETTING(vector<string>, ManagedScript, AnalyzerPackages); // Roslyn analyzer NuGet packages as 'name,version' entries, version is mandatory and must be exact
SETTING(vector<string>, ManagedScript, AdditionalFiles); // Analyzer configuration file paths passed to the script compilation as AdditionalFiles
SETTING(string, ManagedScript, AnalysisLevel); // Analysis level of the generated managed project, empty keeps the SDK default
SETTING(string, ManagedScript, AnalysisMode); // Analysis mode of the generated managed project, empty keeps the SDK default
SETTING(bool, ManagedScript, DisableAnalyzers, false); // If true, the script compilation skips every Roslyn analyzer, trading the diagnostics gate for build time; the managed host is never analyzed
SETTING(bool, ManagedScript, ClientDebugSymbols, true); // If false, the Client assembly ships without debug symbols, so players receive no source paths, local names or line numbers; the bake keeps its portable PDB for offline symbolization
SETTING(vector<string>, ManagedScript, DefineConstants); // Conditional compilation symbols every script target defines besides TRACE and its role symbol, such as one that keeps development tools out of a shipping build
SETTING(int32_t, ManagedScript, DataSectionStringLength, 0); // String literals of the script assemblies longer than this many characters are stored in the data section instead of the user string heap, which holds at most 16 MB per assembly; 0 keeps every literal in the heap
SETTING(string, ManagedScript, PatchPointWeaver); // Patch point weaver project path; when set, the script build gives every eligible script method a patch point, so a running process can replace its body (ScriptPatches)
SETTING_GROUP_END(ManagedScript);

///@ ExportSettings Server
SETTING_GROUP(NativeScript, virtual BaseSettings)
SETTING(string, NativeScript, CMake); // CMake command that builds the native script libraries (empty uses the CMake that configured the engine)
SETTING(vector<string>, NativeScript, ConfigureArgs); // Configure arguments of the native script project replacing the defaults (empty repeats the generator, platform, toolset and compiler of the engine build)
SETTING(string, NativeScript, BuildConfig, "RelWithDebInfo"); // Build configuration of the native script libraries
SETTING(string, NativeScript, GeneratedDir); // Directory for the generated native script project and its build tree (empty targets the build GeneratedSource/NativeScripts directory)
SETTING(string, NativeScript, SdkDir, "Engine/Source/Scripting/Native/Sdk"); // Native script SDK directory the generated project compiles against, relative to the main config
SETTING(string, NativeScript, PrebuiltDir); // Directory of libraries built elsewhere in the native-scripts-build layout, relative to the main config; a role whose library there has the inputs key of this bake takes it instead of building (empty builds every role)
SETTING_GROUP_END(NativeScript);

///@ ExportSettings Common
SETTING_GROUP(Network, virtual BaseSettings)
SETTING(int32_t, Network, ServerPort, 4000); // TCP port of the server, the base of its UDP port and the key of the in-process listener
SETTING(int32_t, Network, WebSocketPort, 4001); // WebSockets port for server listen and client connect
SETTING(bool, Network, SecuredWebSockets, false); // If true, secured WebSockets are enabled; both sides must agree
SETTING(int32_t, Network, NetBufferSize, 4096); // Initial size in bytes of the message buffers and of one socket read; buffers grow beyond it when a message needs more
SETTING(bool, Network, DisableTcpNagle, true); // If true, TCP Nagle algorithm is disabled
SETTING(bool, Network, DisableZlibCompression, false); // If true, the server sends its messages without Zlib compression (a client never compresses); it is not negotiated, so both sides must agree
SETTING(int32_t, Network, UdpPortOffset, 0); // UDP port offset relative to ServerPort
SETTING(int32_t, Network, UdpPacketSize, 1200); // Target UDP payload budget in bytes, at least 256
SETTING(int32_t, Network, UdpWindowSize, 1048576); // Most unacknowledged bytes a reliable UDP sender keeps on the way; the send window adapts to the link below it
SETTING(int32_t, Network, UdpResendMarginMs, 150); // Least time in milliseconds a reliable UDP packet waits beyond the measured round trip before it is resent
SETTING(int32_t, Network, UdpMaxResendTimeoutMs, 5000); // Longest time in milliseconds a reliable UDP packet waits before it is resent, including the doubled waits of a packet resent again
SETTING(int32_t, Network, UdpRedundancy, 1); // Number of previous UDP packets redundantly resent with new data that fits the send window
SETTING(int32_t, Network, UpdateFileMaxPortionSize, 1000000); // Maximum size in bytes of one portion of an update file the server sends
SETTING(bool, Network, FastUpdateEnabled, false); // If true, the updater may use UDP fast transport when the server advertises endpoints
SETTING(int32_t, Network, FastUpdateChunkSize, 1024); // Fast updater UDP payload chunk size in bytes, supported range 1..60 KiB
SETTING(int32_t, Network, FastUpdateRequestTimeoutMs, 750); // Time in milliseconds the fast updater waits for a chunk before it asks again
SETTING(int32_t, Network, FastUpdateMaxRetries, 2); // Fast updater additional retries per endpoint
SETTING(int32_t, Network, FastUpdateMaxSockets, 4); // Maximum concurrent UDP sockets used by the fast updater, clamped to 1..64; sockets share the highest-priority endpoint until retry failover
SETTING(bool, Network, UpdateManifestSignatureRequired, false); // Require an Ed25519-signed updater descriptor before trusting resource or native-binary metadata
SETTING(vector<string>, Network, UpdateManifestTrustedPublicKeys); // Trusted updater signing keys as key-id:public-key-hex entries
SETTING(int64_t, Network, UpdateManifestMinimumReleaseSequence, 1); // Reject signed updater descriptors below this monotonic release sequence
SETTING(int32_t, Network, LinkDelayWindowMs, 30000); // How far back in milliseconds the usual transit of a link is remembered; a message's lateness is its transit over the median usual one
SETTING(int32_t, Network, LinkDelayRebaseMs, 3000); // A link whose every message was late for this many milliseconds got slower for good: its new transit becomes the usual one. For the server a client's message is late by no more than its connection's longest silence within this time
SETTING(int32_t, Network, LinkDelayLateMs, 150); // A message that arrived later than the link's usual transit by at least this many milliseconds is late: it does not count as usual unless the whole link stays late for LinkDelayRebaseMs, and a movement plan it carries is played from where it would be by now
SETTING(string, Network, CompatibilityVersion); // Read only. Compatibility version of this build
SETTING(string, Network, ForceCompatibilityVersion, ""); // Compatibility version to present instead of the one of this build, for testing the update path
SETTING_GROUP_END(Network);

///@ ExportSettings Server
SETTING_GROUP(ServerNetwork, virtual NetworkSettings)
SETTING(bool, ServerNetwork, DisableNetworking, false); // If true, the server opens no remote listeners and serves only clients of its own process; frame time is then capped by Common.DebugFrameTimeCapMs
SETTING(bool, ServerNetwork, DisableInterthreadTransport, false); // If true, server does not register the in-process interthread listener; clients in the same process fall through to TCP/UDP
SETTING(bool, ServerNetwork, EnableUdp, false); // If true, UDP listener is enabled for native clients
SETTING(int32_t, ServerNetwork, UdpUpdatePeriodMs, 16); // Longest wait of the UDP listener in milliseconds between passes that resend, acknowledge and send packets
SETTING(bool, ServerNetwork, UpdateFilesInMemory, false); // If true, updater files are served from memory, otherwise from disk
SETTING(int32_t, ServerNetwork, ConnectionProcessPeriodMs, 100); // Period in milliseconds at which the job of a connection, logged in or not, runs when no data wakes it; also the resolution of the handshake, login, inactivity and ping deadlines
SETTING(int32_t, ServerNetwork, PingPeriodMs, 10000); // Period in milliseconds of the pings the server sends to a client, above 0, and the time a client outside the server process has to answer one before it is disconnected; an update-file portion is sized to arrive in a quarter of it
SETTING(int32_t, ServerNetwork, InactivityTimeoutMs, 60000); // Time in milliseconds without any message from a client, pings included, after which it is disconnected (0 = unlimited)
SETTING(int32_t, ServerNetwork, HandshakeTimeoutMs, 15000); // Absolute time from transport creation through secure/application handshake in milliseconds (0 = unlimited)
SETTING(int32_t, ServerNetwork, LoginTimeoutMs, 300000); // Maximum pre-login connection lifetime without a handshake or newly served update-file bytes in milliseconds (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxMessageSize, 1048576); // Max single inbound message size in bytes (0 = unlimited); rejected at the header
SETTING(int32_t, ServerNetwork, MaxBufferedInputSize, 4194304); // Max total unread input bytes retained per connection, also the limit of one WebSocket frame (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxRemoteCallPayloadSize, 1048576); // Max size in bytes of a decoded remote-call payload; it takes effect only below MaxMessageSize (0 = the structural cap of each call only)
SETTING(int32_t, ServerNetwork, MaxPropertyDataSize, 8); // Max data size of one client property write in bytes (0 = limited by the message size only)
SETTING(int32_t, ServerNetwork, MaxMessagesPerProcessPass, 256); // Max messages drained per connection of a logged-in player per worker job pass (0 = unlimited)
SETTING(int32_t, ServerNetwork, RemoteCallWarningTimeMs, 1000); // Time in milliseconds a remote call may run, or a whole received message may wait, before a warning (0 = none)
SETTING(int32_t, ServerNetwork, RemoteCallTimeoutMs, 30000); // Time in milliseconds a remote call may run, or a whole received message may wait, before the client is disconnected (0 = never)
SETTING(int32_t, ServerNetwork, RemoteCallWarningPeriodMs, 10000); // Period in milliseconds of the repeated warning of one connection (0 = one warning per delay)
SETTING(int32_t, ServerNetwork, MaxPendingRemoteCalls, 256); // Concurrent accepted RPC handlers per connection; the next call disconnects (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxUdpReorderAhead, 1024); // Max UDP packets buffered ahead of the next expected sequence (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxConnections, 1000); // Max simultaneous connections including those not logged in (0 = unlimited); over this, new connections are rejected at accept. The UDP listener serves at most 4096 connections, 256 from one host, whatever the value
SETTING(int32_t, ServerNetwork, MaxPreLoginConnections, 100); // Max simultaneous connections that have not logged in (0 = unlimited); over this, new connections are rejected before session allocation
SETTING(int32_t, ServerNetwork, MaxPlayers, 900); // Max simultaneous logged-in players (0 = unlimited); over this, new connections are rejected at accept
SETTING(int32_t, ServerNetwork, NewConnectionRatePerSec, 20); // Max new connections accepted per source host per second (0 = unlimited); bursts above this are dropped at accept
SETTING(bool, ServerNetwork, FastUpdateServerEnabled, false); // If true, server shares update files over the UDP fast updater
SETTING(string, ServerNetwork, FastUpdateBindHost, "0.0.0.0"); // Bind host for UDP fast updater
SETTING(int32_t, ServerNetwork, FastUpdateBindPort, 0); // Bind port for UDP fast updater
SETTING(vector<string>, ServerNetwork, FastUpdateEndpoints); // Advertised UDP fast updater endpoints in host:port[:priority] format
SETTING(string, ServerNetwork, UpdateManifestSigningKey, ""); // Ed25519 key-id:public-key-hex:private-seed-hex; production must resolve it from a deployment secret
SETTING(int64_t, ServerNetwork, UpdateManifestReleaseSequence, 1); // Monotonic signed updater release sequence; bump for every published client release
SETTING(int32_t, ServerNetwork, FastUpdateCookieLifetimeSeconds, 60); // Address-bound fast-updater cookie validity, clamped to 5..300 seconds
SETTING(int32_t, ServerNetwork, FastUpdateChallengeRateLimit, 1024); // Maximum unauthenticated same-size cookie challenges emitted per second
SETTING(int32_t, ServerNetwork, FastUpdateGlobalRateLimit, 67108864); // Global authenticated fast-updater response budget in bytes per second
SETTING(int32_t, ServerNetwork, FastUpdateGlobalBurst, 67108864); // Global authenticated fast-updater response burst budget in bytes
SETTING(int32_t, ServerNetwork, FastUpdatePerAddressRateLimit, 8388608); // Per-address authenticated fast-updater response budget in bytes per second
SETTING(int32_t, ServerNetwork, FastUpdatePerAddressBurst, 8388608); // Per-address authenticated fast-updater response burst budget in bytes
SETTING(bool, ServerNetwork, UpdateSourceFeedbackEnabled, true); // Aggregate authenticated one-shot client source reports for advisory observability; never suppress providers automatically
SETTING(int32_t, ServerNetwork, UpdateSourceFeedbackMinReports, 5); // Minimum distinct client hosts before an advisory failure threshold is logged
SETTING(int32_t, ServerNetwork, UpdateSourceFeedbackFailurePercent, 60); // Failure percentage required for the advisory threshold log
SETTING(int32_t, ServerNetwork, UpdateSourceFeedbackWindowSeconds, 300); // Client source-feedback aggregation window in seconds
SETTING(int32_t, ServerNetwork, ListenRetryTimeoutMs, 30000); // Time in milliseconds to keep retrying a listener whose port is still held by the previous process (0 = do not retry)
SETTING(int32_t, ServerNetwork, ListenRetryPeriodMs, 500); // Period in milliseconds of the listener bind attempts
SETTING(string, ServerNetwork, WssPrivateKeyPath, ""); // Path to the private key file of secured WebSockets
SETTING(string, ServerNetwork, WssCertificatePath, ""); // Path to the certificate chain file of secured WebSockets
SETTING(string, ServerNetwork, ChannelSecretKey, ""); // Secure channel static X25519 secret key, 64 hex digits; every server needs it, in-process connections included
SETTING_GROUP_END(ServerNetwork);

///@ ExportSettings Client
SETTING_GROUP(ClientNetwork, virtual NetworkSettings)
SETTING(string, ClientNetwork, ServerHost, "127.0.0.1"); // Server host address of native clients
SETTING(string, ClientNetwork, WebSocketHost, "localhost"); // Server host address of web clients
SETTING(bool, ClientNetwork, RequireInterthreadTransport, false); // If true, a missing in-process listener fails connection instead of trying UDP/TCP
SETTING(bool, ClientNetwork, UseUdp, false); // If true, UDP native transport is tried before TCP; it ignores the proxy settings
SETTING(int32_t, ClientNetwork, UdpConnectRetryPeriodMs, 500); // Period in milliseconds of repeated UDP connect packets
SETTING(int32_t, ClientNetwork, UdpConnectTimeoutMs, 4000); // Time in milliseconds a UDP connect may take before the client falls back to TCP
SETTING(int32_t, ClientNetwork, PingPeriodMs, 2000); // Pause in milliseconds between the server's answer and the next ping of the client (0 = no pings)
SETTING(int32_t, ClientNetwork, PingTimeoutMs, 30000); // Time in milliseconds the secure channel handshake or a ping may stay unanswered while nothing at all arrives from the server before the connection counts as lost (0 = wait for ever)
SETTING(string, ClientNetwork, ProxyType, "None"); // Proxy the TCP connection goes through: None, Socks4, Socks5 or Http; empty is None
SETTING(string, ClientNetwork, ProxyHost, ""); // Proxy host address
SETTING(int32_t, ClientNetwork, ProxyPort, 8080); // Proxy port number
SETTING(string, ClientNetwork, ProxyUser, ""); // Socks5 proxy username
SETTING(string, ClientNetwork, ProxyPassword, ""); // Socks5 proxy password
SETTING(vector<string>, ClientNetwork, ChannelServerKeys); // Pinned secure channel server public keys, 64 hex digits each; all are offered at once, so the next key can be pinned ahead of a rotation
SETTING(bool, ClientNetwork, LogMessages, false); // If true, the type of every received message is written to the log
SETTING(int32_t, ClientNetwork, ArtificialLagMs, 0); // Emulated lag in milliseconds: every batch in each direction waits a random time from half of the value to the whole
SETTING(int32_t, ClientNetwork, ArtificialLagJitterMs, 0); // Extra per-batch random delay in milliseconds on top of the artificial lag, emulating stalls
SETTING(string, ClientNetwork, ForceMetadataVersion, ""); // Metadata version to present instead of the one of this client, for simulating a client baked apart from the server
SETTING_GROUP_END(ClientNetwork);

///@ ExportSettings Common
SETTING_GROUP(Movement, virtual BaseSettings)
SETTING(bool, Movement, FreeMovement, false); // If true, a path this side finds is straightened between its control points and may end at an offset inside the target hex; a received plan is followed as it is, whatever this value
SETTING(int32_t, Movement, MaxPathFindLength, 400); // Longest path in steps a search may return; a caller may only ask for less
SETTING(int32_t, Movement, PathFindEnclosureProbe, 1024); // Hexes a path search reaches before it floods back from its single target, and the most that flood may cover, to prove the target walled off; 0 to disable
SETTING(int32_t, Movement, PathFindCritterDetour, 12); // Hexes of detour a path search trades for crossing one project-marked critter obstacle
SETTING(int32_t, Movement, PlanJoinMaxSteps, 3); // A received movement plan whose first steps the receiver's critter has already walked is joined where the critter stands, up to this many steps in, instead of walking back to its start; 0 disables
SETTING(int32_t, Movement, LateCatchUpMaxMs, 10000); // Upper bound in milliseconds on how far ahead a late movement plan is placed; Network.LinkDelayLateMs decides which plan is late
SETTING(bool, Movement, SyncTrace, false); // If true, server and client write one MOVESYNC log line per movement synchronization event, as stable key=value fields for offline analysis; too verbose for production
SETTING_GROUP_END(Movement);

///@ ExportSettings Server
SETTING_GROUP(ServerMovement, virtual MovementSettings)
SETTING(int32_t, ServerMovement, UpdatePeriodMs, 50); // Critter movement-step job period in milliseconds
SETTING(int32_t, ServerMovement, FinishCatchUpMaxMs, 300); // Upper bound in milliseconds on the movement remainder a client-reported arrival may fast-forward; the effective allowance is the smaller of it and half the round trip, plus UpdatePeriodMs
SETTING(int32_t, ServerMovement, BridgeCatchUpMaxMs, 2000); // How much walking time in milliseconds a player's orders, stops and arrivals may place a critter away from where its movement had it; the amount used comes back at a quarter of real time. 0 makes the critter walk the way to a new plan's start as part of the plan, leaves stops where the server has them and passes over arrivals reported early
SETTING(int32_t, ServerMovement, BridgeReportHexes, 2); // Hexes the server has to add in front of a player's new plan to reach its start, walked at once or as part of the plan, from which the divergence is logged; 0 disables the report
SETTING_GROUP_END(ServerMovement);

///@ ExportSettings Client
SETTING_GROUP(ClientMovement, virtual MovementSettings)
SETTING(int32_t, ClientMovement, DirectMoveTraceSteps, 24); // Hexes a held direction is traced ahead as one plan; the next plan is traced before this one runs out
SETTING(int32_t, ClientMovement, DirectMoveExtendAheadSteps, 4); // A held direction's plan is followed by the next one once at most this many of its steps remain; must be below DirectMoveTraceSteps
SETTING(int32_t, ClientMovement, DirectMoveLeaseSteps, 4); // Hexes ahead of the player the server and the other players may run a held direction's plan; this bounds how far they walk on when the player's link stalls
SETTING(int32_t, ClientMovement, DirectMoveLeaseRenewSteps, 2); // The lease is renewed once at most this many of its steps are left ahead of the player; must be below DirectMoveLeaseSteps
SETTING(int32_t, ClientMovement, DirectMoveRetargetMinMs, 100); // Minimum time in milliseconds between re-plans of a held direction for turns smaller than DirectMoveRetargetImmediateAngle, and between attempts to leave a blocked hex
SETTING(int32_t, ClientMovement, DirectMoveRetargetImmediateAngle, 60); // A turn of a held direction of at least this many degrees is planned at once; smaller ones, the 45 degrees between adjacent keys included, wait out DirectMoveRetargetMinMs
SETTING(bool, ClientMovement, DirectMoveSlide, true); // If true, a held direction blocked ahead steps along the obstacle toward the direction instead of stopping at it
SETTING(float32_t, ClientMovement, CatchUpRate, 3.0f); // Playback rate at which another critter's late plan catches up with where it would be by now, instead of jumping there; must be above 1
SETTING(int32_t, ClientMovement, CatchUpSmoothMaxMs, 1500); // Largest lateness in milliseconds caught up smoothly; the rest of a later plan is skipped at once
SETTING_GROUP_END(ClientMovement);

///@ ExportSettings Common
SETTING_GROUP(Geometry, virtual BaseSettings)
SETTING(int32_t, Geometry, MapHexWidth); // Read only. Width of a hex or square in pixels, set by the build option FO_MAP_HEX_WIDTH
SETTING(int32_t, Geometry, MapHexHeight); // Read only. Height of a hex or square in pixels, set by the build option FO_MAP_HEX_HEIGHT
SETTING(int32_t, Geometry, MapHexLineHeight); // Read only. Distance in pixels between two lines of hexes or squares, derived from their height
SETTING(float32_t, Geometry, MapCameraAngle); // Read only. Angle in degrees between the camera and the ground, set by the build option FO_MAP_CAMERA_ANGLE
SETTING(float32_t, Geometry, WorldUnitPixels, 32.0f); // Screen pixels per 3D world unit; a unit is one hex wide when this equals MapHexWidth. Scales 3D models and in-scene particles
SETTING(int32_t, Geometry, MapTileStep, 2); // Hexes a floor or roof tile covers along each axis
SETTING(int32_t, Geometry, MapRoofElevation, 98); // Elevation every roof tile is drawn at in place of its own, in map pixels; on the screen the tile rises by this value times the cosine of MapCameraAngle
SETTING(int32_t, Geometry, ScrollBorderBlockHexes, 1); // Hexes on each side of the border line of a map's scroll area where nobody may walk; the line itself is always blocked, so 0 leaves a band one hex wide
SETTING_GROUP_END(Geometry);

///@ ExportSettings Client
SETTING_GROUP(Window, virtual BaseSettings)
SETTING(int32_t, Window, Width, 1024); // Window width in pixels at start; a web page and a mobile device decide it themselves
SETTING(int32_t, Window, Height, 768); // Window height in pixels at start; a web page and a mobile device decide it themselves
SETTING(bool, Window, Centered, true); // If true, the window opens in the middle of the screen, otherwise where the system puts it
SETTING(bool, Window, Resizable, false); // If true, the user can resize the window
SETTING(bool, Window, Fullscreen, false); // If true, the client window opens in borderless fullscreen mode; a mobile device is always fullscreen, a web page is as the browser has it
SETTING(bool, Window, AlwaysOnTop, false); // If true, the client window stays above all other windows from the start; Game.SetAlwaysOnTop changes it at runtime
SETTING(bool, Window, Hidden, false); // If true, the window is created but never shown, for off-screen rendering; a packaged run then opens no error dialog, and the Mapper ignores input
SETTING(bool, Window, HideNativeCursor, false); // If true, the system cursor is hidden over the client window, for a game that draws its own
SETTING_GROUP_END(Window);

///@ ExportSettings Client
SETTING_GROUP(View, virtual BaseSettings)
SETTING(int32_t, View, MapScrollSpeed, 1200); // Speed of manual map scrolling in screen pixels per second
SETTING(bool, View, MapZoomEnabled); // If true, the map view can be zoomed; MapDirectDraw turns it off
SETTING(int32_t, View, MapZoomSpeed, 100); // Zoom easing: thousandths of the remaining way to the target zoom covered every 10 milliseconds; 1000 and more zooms at once, 0 never zooms
SETTING(bool, View, MapDirectDraw); // If true, the map is drawn straight to the main framebuffer: faster, but it cannot be zoomed, scrolls in whole pixels and has no indoor mask
SETTING(float32_t, View, MapRenderTargetScale, 1.0f); // Fixed map/light/indoor-mask render-target scale relative to the logical screen, at least 1; clamped to the device texture limit
SETTING(int32_t, View, FadingDurationMs, 1000); // Time in milliseconds a critter or an item takes to appear on the map or to fade out of it
SETTING(int32_t, View, DepartedMapRetainMs, 0); // Milliseconds the client keeps processing a map it has left once the next map is placed, so scripts can draw a live departure; 0 destroys the map at once
SETTING(int32_t, View, MapArrivalFrameBudgetMs, 0); // Least milliseconds per frame the client spends on an arriving map (its static items and the messages up to its placement), or as long as the rest of a slower frame took, so the departed map and the interface keep animating; 0 does the whole arrival in one frame
SETTING(bool, View, DisableLighting); // If true, the map is drawn without its light sources, for speed
SETTING(int32_t, View, MapMaxElevation, 4096); // Max abs sprite elevation (px) used to size the scene depth range of a map view; smaller = more depth-buffer precision (less z-fighting), but sprites beyond it would be depth-clipped
SETTING(int32_t, View, EggEllipseWidthExt, 0); // Extra width in pixels of the transparency egg around a critter, added to the width of its sprite
SETTING(int32_t, View, EggEllipseHeightExt, 0); // Extra height in pixels of the transparency egg around a critter, added to the height of its sprite
SETTING(float32_t, View, EggTransparencyTransitionFactor, 0.9f); // Share of the egg's area, from 0 to 1, that stays fully transparent; the rest fades to opaque at its edge
SETTING_GROUP_END(View);

///@ ExportSettings Client
SETTING_GROUP(Model, virtual BaseSettings)
SETTING(string, Model, Quality, "Fixed"); // Detail and redraw rate of 3D critters: Fixed (also an empty value) draws each at its ordinary mesh and the common sprite rate, Maximum and Performance hold the finest and the coarsest level, Balanced lowers it as more critters are in view, Automatic also as frames get slower
SETTING(int32_t, Model, MaxSpriteTextureSize, 2048); // Largest width and height in texels of the scratch texture a model frame may take; a larger envelope is clamped and drawn cropped
SETTING(bool, Model, DisableShadows, false); // If true, models draw no projected shadows and reserve no frame space for them, for debugging and performance measurements
SETTING(float32_t, Model, ShadowBlur, 0.0f); // Blur radius of the projected model shadow in logical sprite pixels, up to 16; 0 keeps the hard-edged shadow
SETTING(int32_t, Model, AnimationBlendTimeMs, 150); // Cross-fade between two body animations of a model in milliseconds
SETTING(float32_t, Model, BodyTurnThreshold, 100.0f); // Degrees between the look and the body of a standing 3D critter, past which it turns its body in place; used by models with rotation bones
SETTING_GROUP_END(Model);

///@ ExportSettings Client
SETTING_GROUP(Render, virtual WindowSettings, virtual ViewSettings, virtual GeometrySettings, virtual ModelSettings)
SETTING(string, Render, Backend, ""); // Graphics backend to use: OpenGL, Direct3D, Vulkan or SDLGpu; a backend this build lacks is an error, empty selects the preferred one of the platform, which a profile shared by several platforms needs
SETTING(bool, Render, BackendDebug, false); // If true, the graphics backend runs with its validation layer and error checks; always on in a debug build
SETTING(bool, Render, NullRenderer, false); // If true, nothing is drawn and no window is created, whatever Backend says
SETTING(bool, Render, AllowSoftwareRenderer, false); // If true, Direct3D may run on its software rasterizer when no hardware device is available
SETTING(bool, Render, Direct3DLevel9, false); // If true, Direct3D effects other than model ones are also baked for feature level 9.3 and a client built without 3D accepts such devices; an effect that does not fit level 9.3 fails the bake
SETTING(string, Render, SDLGpuDriver, ""); // Driver the SDLGpu backend must use, vulkan or metal; empty lets SDL pick one, a driver the machine lacks stops the start
SETTING(bool, Render, VSync, false); // If true, vertical synchronization is enabled and FrameRateCap is ignored
SETTING(int32_t, Render, FrameRateCap, 100); // Most frames per second at start, 0 for no cap; Game.SetFrameRateCap changes it at runtime. It has no effect where the display paces the frames: with VSync, on a web page and on a mobile device
SETTING(int32_t, Render, ModelAndParticleFPS, 30); // Redraws per second of a model or particle sprite, 0 redraws it every frame; Model.Quality sets the rate of map characters unless it is Fixed
SETTING(bool, Render, AtlasLinearFiltration, false); // If true, sprite atlases are sampled with linear filtering, otherwise pixel by pixel
SETTING(bool, Render, DrawWireframe, false); // If true, rendered sprite and particle triangle edges are overlaid for geometry debugging
SETTING(int32_t, Render, SpriteHitAlphaThreshold, 127); // A pixel of a sprite is hit by the cursor when its alpha is greater than this value (0-255)
SETTING(vector<string>, Render, ParticleWindResponses); // Particle effects drifted by the particle wind as 'path,response' entries; response is the finite non-negative share of the wind velocity, unlisted effects ignore the wind
SETTING(string, Render, CritterStubSpriteName, ""); // Fallback critter sprite, empty value uses built-in runtime dummy sprite
SETTING(string, Render, ItemStubSpriteName, ""); // Fallback item sprite, empty value uses built-in runtime dummy sprite
SETTING(string, Render, ImGuiColorStyle); // ImGui theme: Light, Classic or Dark; empty is Light
SETTING(string, Render, ImGuiDefaultEffect, "Effects/ImGui_Default.fofx"); // Shader effect for ImGui
SETTING(int32_t, Render, ImGuiFontTextureSize, 256); // Initial side of the ImGui font texture in pixels, a power of two; it grows when the glyphs need more
SETTING_GROUP_END(Render);

///@ ExportSettings Client
SETTING_GROUP(Audio, virtual BaseSettings)
SETTING(bool, Audio, DisableAudio, false); // If true, audio is disabled
SETTING(int32_t, Audio, SoundVolume, 100); // Sound volume percentage at start; Game.SetSoundVolume changes it at runtime
SETTING(int32_t, Audio, MusicVolume, 100); // Music volume percentage at start; Game.SetMusicVolume changes it at runtime
SETTING(int32_t, Audio, MixRate, 44100); // Sample rate the engine mixes at before handing the stream to the device, which resamples if it runs at another one
SETTING_GROUP_END(Audio);

///@ ExportSettings Client
SETTING_GROUP(Web, virtual BaseSettings)
SETTING(bool, Web, AutoResize, true); // If true, web screen resolution is recalculated on browser window resize
SETTING(int32_t, Web, ScreenHeightPercent, 75); // Web canvas height as a percentage of page height
SETTING(float32_t, Web, AspectFactor, 0.75f); // Web canvas height-to-width factor, width = height / factor
SETTING(float32_t, Web, HorizontalPosFactor, 0.5f); // Horizontal position factor in free page width, 0 = left, 0.5 = center, 1 = right; ignored in fullscreen
SETTING(float32_t, Web, VerticalPosFactor, 0.25f); // Vertical position factor in free page height, 0 = top, 0.5 = center, 1 = bottom; ignored in fullscreen
SETTING(int32_t, Web, MinWidth, 1024); // Minimum adaptive web width in pixels; a smaller page wins
SETTING(int32_t, Web, MinHeight, 768); // Minimum adaptive web height in pixels; a smaller page wins
SETTING(int32_t, Web, MaxWidth, 1920); // Maximum adaptive web width in pixels
SETTING(int32_t, Web, MaxHeight, 1080); // Maximum adaptive web height in pixels
SETTING_GROUP_END(Web);

///@ ExportSettings Server
SETTING_GROUP(SpriteMesh, virtual BaseSettings)
SETTING(bool, SpriteMesh, Enabled, false); // If true, polygonal sprite meshes are generated during image baking
SETTING(int32_t, SpriteMesh, AlphaThreshold, 0); // Maximum alpha excluded from sprite mesh geometry (0-254)
SETTING(int32_t, SpriteMesh, MaxTriangles, 4096); // Maximum triangle budget searched across whole-sprite, per-component, and detailed mesh candidates
SETTING(float32_t, SpriteMesh, AreaSavingsWeight, 32.0f); // Score awarded for removing a full frame area; one point offsets one submitted triangle
SETTING_GROUP_END(SpriteMesh);

///@ ExportSettings Server
SETTING_GROUP(Baking, virtual CommonSettings, virtual ScriptSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual NativeScriptSettings, virtual SpriteMeshSettings, virtual RenderSettings, virtual BaseSettings)
SETTING(bool, Baking, ForceBaking, false); // If true, the bake deletes its output and builds every pack again
SETTING(bool, Baking, FilterResources, false); // If true, resource packs contain only outputs reachable from authored resource references instead of every baked output
SETTING(bool, Baking, SingleThreadBaking, false); // If true, packs and files are baked one after another on one thread
SETTING(bool, Baking, PrebakeOnStartup, true); // If false, an unpackaged application starts on the resources already baked instead of running the baker first; for launching several processes from one freshly baked checkout
SETTING(string, Baking, BakeOutput, "Baking"); // Directory the baker writes its packs to and an unpackaged application reads them from
SETTING(vector<string>, Baking, IgnoreInputDirs); // Resource pack input directories left out of every pack, relative to the config declaring the pack; each must be an input of some pack
SETTING(vector<string>, Baking, ExcludeContent); // Glob patterns of resource pack input files left out of every pack and side, relative to the config declaring the pack; each must match an input file, and included content must not reference what they exclude
SETTING(vector<string>, Baking, RawCopyFileExtensions, "ttf", "ogv", "json", "ini"); // Extensions, without the dot, of the input files copied into a pack as they are
SETTING(vector<string>, Baking, ProtoFileExtensions, "fopro"); // Extensions, without the dot, of the files that hold prototypes; the Mapper saves a project's first map under the first one
SETTING(bool, Baking, AllowRepeatedProtoParents, true); // If false, a prototype reaching one ancestor through several $Parent entries fails baking; when allowed, a repeated ancestor contributes its fields only where it is first reached
SETTING(vector<string>, Baking, ProtoTextPacks, "Item:Items", "Critter:Critters", "Map:Maps", "Location:Locations"); // Text pack of each prototype type as Type:Pack: its `$Text` fields and the raw .fotxt entries the project text rules bind to its prototypes bake there
SETTING(vector<string>, Baking, ClientTextCollections); // Text collections baked into the client packs; every other collection is baked for the server alone, which delivers its entries to each client, in its language, ahead of the first message that carries their key
SETTING(vector<string>, Baking, BootstrapGameSettings); // Game settings an embedding project consumes before metadata is available (ApplicationInitHook and earlier); written to the binary config in full instead of as a sub-config delta
SETTING(int32_t, Baking, FootprintCoverage, 50); // Percent of a map cell an object's base must cover for the cell to join its footprint (1-100)
SETTING(bool, Baking, PreciseModelBounds, false); // If true, model bounds measure every skinned vertex; if false, per-bone envelope boxes produce a conservative superset far faster
SETTING(float32_t, Baking, ModelMinExtent, 0.01f); // Smallest distance in world units a model or its attachment must reach from its origin; below it the export sits in a smaller unit space than the engine
SETTING(float32_t, Baking, ModelMaxExtent, 50.0f); // Largest distance in world units a model or its attachment may reach from its origin; above it the export sits in a larger unit space and the client cannot build its sprite frame
SETTING(float32_t, Baking, AudioVorbisQuality, 0.5f); // Vorbis VBR quality audio baking encodes with, from -0.1 (smallest) to 1.0 (largest)
SETTING_GROUP_END(Baking);

///@ ExportSettings Server
SETTING_GROUP(Packaging, virtual BaseSettings)
SETTING(int32_t, Packaging, ResourcePackCompressLevel, 1); // Compression level of the resource packs, on the zlib scale whatever the codec: 0 stores, 9 is the strongest
SETTING(int32_t, Packaging, ResourcePackMinCompressGain, 5); // Percent a blob must give back before it is compressed rather than stored as it is
SETTING(int32_t, Packaging, BundleCompressLevel, 1); // Compression level of the distribution bundles, on the zlib scale whatever the codec: 0 stores, 9 is the strongest
SETTING(string, Packaging, CodeSigningHook, ""); // Executable that signs a Windows file, called once per packaged exe and dll; empty signs nothing
SETTING(string, Packaging, MsiIcon, ""); // ICO file the installed game shows in the Windows list of programs; the icon of the executable is the build option FO_APP_ICON
SETTING(string, Packaging, MsiUpgradeCode, ""); // Windows MSI installer upgrade GUID, must never change once an MSI has shipped
SETTING(string, Packaging, MsiUriScheme, ""); // URI scheme the installer registers for the game, so that a link opens the client with --DeepLinkUri <link>; empty registers none
SETTING(string, Packaging, WebLoadingImage, ""); // Loading image of the web page, relative to the main config
SETTING(string, Packaging, WebBackgroundColor, "rgb(0, 0, 0)"); // Background color of the web page around the game screen
SETTING_GROUP_END(Packaging);

///@ ExportSettings Server
SETTING_GROUP(Android, virtual BaseSettings)
SETTING(string, Android, PackageName, "com.fonline.app"); // Application id of the package
SETTING(int32_t, Android, VersionCode, 1); // Integer version, which must grow with every published package
SETTING(int32_t, Android, MinSdk, 23); // Lowest Android API level the package installs on
SETTING(int32_t, Android, TargetSdk, 35); // API level the application is written for
SETTING(int32_t, Android, CompileSdk, 35); // API level of the SDK the package is compiled with
SETTING(string, Android, ScreenOrientation, "landscape"); // Value of android:screenOrientation of the activity
SETTING(string, Android, Icon, ""); // Optional project PNG launcher icon; empty preserves the platform launcher
SETTING(string, Android, Keystore, ""); // Keystore file that signs a release package, relative to the main config; the four signing settings are set together or left empty
SETTING(string, Android, KeystorePassword, ""); // Password of the keystore, best given as a $TARGET_ENV or $TARGET_FILE reference, which the packager resolves
SETTING(string, Android, KeyAlias, ""); // Alias of the signing key
SETTING(string, Android, KeyPassword, ""); // Password of the signing key, best given as a $TARGET_ENV or $TARGET_FILE reference, which the packager resolves
SETTING_GROUP_END(Android);

///@ ExportSettings Server
SETTING_GROUP(DataBase, virtual CommonSettings)
SETTING(string, DataBase, Storage, "Memory"); // Database of the world: Memory, 'JSON <directory>', 'SQLite <directory>' or 'Mongo <uri> <database>'; the value may hold credentials and is always shown as "***"
SETTING(bool, DataBase, OpLogEnabled, true); // If true, changes the database fails to write are kept in the oplog and replayed once it is back; if false, the first failed write shuts the server down
SETTING(string, DataBase, OpLogPath, "DbPendingChanges.oplog"); // Path of the pending database changes oplog under the writable root; the committed replay progress is kept beside it, with -committed before the extension
SETTING(int32_t, DataBase, ReconnectRetryPeriodMs, 1000); // Database backend retry period in milliseconds while oplog mode is active
SETTING(int32_t, DataBase, PanicOpLogSizeThreshold, 10000000); // Size in bytes of the oplog at which the server gives up on the database and shuts down (0 = at the first failed write)
SETTING(int32_t, DataBase, PanicShutdownTimeoutMs, 20000); // Graceful shutdown timeout in milliseconds after database panic callback before forced termination; leave it above Server.ShutdownGraceMs
SETTING(vector<string>, DataBase, CustomCollections); // Database collections the project adds for itself, as 'name:Int' or 'name:Str' entries by the type of their record key
SETTING_GROUP_END(DataBase);

///@ ExportSettings Common
SETTING_GROUP(Agent, virtual BaseSettings)
SETTING(bool, Agent, Enabled, false); // If true and this build compiles the agent interface into the application role, the application starts its agent host
SETTING(string, Agent, Host, "127.0.0.1"); // Agent host bind address; an address beyond loopback requires Agent.Tokens
SETTING(int32_t, Agent, Port, 0); // Agent host port, 0 selects a free port reported through the endpoint file; embedded client N of a server listens N ports above a fixed one
SETTING(int32_t, Agent, EmbeddedIndex); // Read only. One-based index a server gives each of its embedded clients, 0 for every other application
SETTING(string, Agent, EndpointDir); // Directory for the endpoint file of each running host, named after its role and process; empty writes none
SETTING(vector<string>, Agent, Tokens); // Access tokens as 'label:scope,scope:secret' entries; keep secrets in $TARGET_ENV or $TARGET_FILE references. Empty admits loopback peers with the whole scope cap
SETTING(vector<string>, Agent, Scopes, "observe", "control", "develop", "operate"); // Runtime scope cap of the host, which only narrows the scopes the build compiled into the role; it must keep observe
SETTING(int32_t, Agent, MaxConnections, 4); // Simultaneous agent connections the host serves, at least 1
SETTING(int32_t, Agent, OperateCallsPerMinute, 30); // Operate tool calls each token label may start per minute, dry runs included; 0 removes the limit
SETTING(string, Agent, AuditFile); // Append-only JSON lines journal of audited calls; empty keeps audit records in the log and events only
SETTING(bool, Agent, AuditEveryCall, false); // If true, every tool call is audited, not only develop and operate calls; production servers with the operate scope should enable it
SETTING(string, Agent, ReportFile); // Batch applications (Baker, script compilers) write their JSON lines run report here; empty writes none
SETTING_GROUP_END(Agent);

///@ ExportSettings Mapper
SETTING_GROUP(Mapper, virtual BakingSettings)
SETTING(string, Mapper, StartMap, ""); // Map opened at startup
SETTING(int32_t, Mapper, StartHexX, -1); // Hex column the start map opens at; if either coordinate is below 1, the map opens at its WorkHex
SETTING(int32_t, Mapper, StartHexY, -1); // Hex row the start map opens at; if either coordinate is below 1, the map opens at its WorkHex
SETTING(bool, Mapper, FullscreenMouseScroll, true); // If true, the cursor at the edge of a fullscreen window scrolls the map
SETTING(bool, Mapper, WindowedMouseScroll, false); // If true, the cursor at the edge of a normal window scrolls the map
SETTING(int32_t, Mapper, ConsoleHistorySize, 100); // Commands the console remembers
SETTING(vector<string>, Mapper, CritterLayerProperties); // Critter properties feeding model layers, as "<PropertyName>=<LayerIndex>" pairs; the Mapper and the viewers use them to dress a prototype the way the game does
SETTING(string, Mapper, ParticlePreviewEffect, ""); // Particle resource to preview after opening the start map
SETTING(int32_t, Mapper, ParticlePreviewSeed, 0); // Random seed of the startup particle preview, for a particle runtime that takes one
SETTING(float32_t, Mapper, ParticlePreviewScale, 1.0f); // Scale for the startup particle preview, from 0.01 to 100
SETTING(bool, Mapper, ParticlePreviewPrewarm, false); // If true, prewarm the startup particle preview
SETTING(string, Mapper, SparkEditorSource, ""); // Raw .spark source opened directly in the SPARK particle editor at Mapper startup; it must be one of the indexed raw sources
SETTING_GROUP_END(Mapper);

///@ ExportSettings Client
SETTING_GROUP(Updater, virtual BaseSettings)
SETTING(string, Updater, Splash); // Picture shown while the client connects and updates, empty for none
SETTING(string, Updater, SplashPack); // Resource pack that holds the picture
SETTING(string, Updater, SplashLayout, "Fit"); // Placement of the picture on the screen: Fit, Stretch, Fill or Center; empty is Fit
SETTING(string, Updater, InfoPosition, "Center"); // Place of the progress text: Top and Bottom are the middle of that half of the screen, Center is the middle of the whole; empty is Center
SETTING(int32_t, Updater, InfoDelayMs, 1000); // Time in milliseconds before the progress text appears
SETTING_GROUP_END(Updater);

///@ ExportSettings Client
SETTING_GROUP(Client, virtual CommonSettings, virtual ScriptSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual BakingSettings, virtual ClientNetworkSettings, virtual ClientMovementSettings, virtual AudioSettings, virtual RenderSettings, virtual WebSettings, virtual AgentSettings, virtual UpdaterSettings)
SETTING(string, Client, Language, "engl"); // Language the client starts with; a server uses it as its default text language
SETTING(bool, Client, PropertyOverlay, true); // If true, an entity with a prototype stores only the properties that differ from it, which saves memory and slows access down
SETTING(bool, Client, DisableGamepad, false); // If true, gamepad support is disabled
SETTING(bool, Client, RecreateOnError, false); // If true, an error that leaves the client main loop shuts the client engine down and the next frame starts a new one; otherwise the same client goes on with the next frame
SETTING(bool, Client, ForceEmbeddedRuntime, false); // If true, the client host runs the embedded engine instead of loading the bundled runtime DLL first (an explicit --ClientLibPath still loads a DLL); only the command line sets it, because the host reads it before any config
SETTING_GROUP_END(Client);

///@ ExportSettings Server
SETTING_GROUP(ServerWindow, virtual BaseSettings)
SETTING(int32_t, ServerWindow, Width, 800); // Width in pixels of the windowed server
SETTING(int32_t, ServerWindow, Height, 600); // Height in pixels of the windowed server
SETTING(bool, ServerWindow, CollapseLog, false); // If true, the log panel of the windowed server starts collapsed
SETTING(int32_t, ServerWindow, MaxLogRecords, 1000); // Log records the windowed server keeps for its log panel
SETTING(int32_t, ServerWindow, LockTimeoutMs, 100); // Time in milliseconds the windowed server waits for the world to stop before it draws a hang notice instead of the state (0 = unlimited)
SETTING_GROUP_END(ServerWindow);

///@ ExportSettings Server
SETTING_GROUP(Server, virtual CommonSettings, virtual ScriptSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual BakingSettings, virtual ServerNetworkSettings, virtual ServerMovementSettings, virtual GeometrySettings, virtual DataBaseSettings, virtual AgentSettings, virtual ServerWindowSettings, virtual PackagingSettings, virtual AndroidSettings)
SETTING(int32_t, Server, WorkerThreads, 0); // Worker thread count for entity processing, 0 takes one less than the processor has cores; ignored with SingleThreadedLogic
SETTING(bool, Server, SingleThreadedLogic, false); // If true, all game logic runs on one worker thread and scripts need no explicit entity synchronization
SETTING(int32_t, Server, SyncPointPeriodMs, 10); // Period in milliseconds of the point where an outside lock can stop the world
SETTING(int32_t, Server, FrameTimePeriodUs, 1000); // Period in microseconds of the job that advances the frame time, above 0; every run takes the Game lock exclusively
SETTING(int32_t, Server, ShutdownGraceMs, 5000); // Grace period in milliseconds for in-flight worker jobs to drain on shutdown before parked entity-lock waiters are force-aborted
SETTING(bool, Server, PropertyOverlay, true); // If true, an entity with a prototype stores only the properties that differ from it, which saves memory and slows access down
SETTING(string, Server, ProtoMapGridType, "Dynamic"); // Shared prototype field storage: Static, Chunked or Dynamic; empty is Dynamic
SETTING(string, Server, MapInstanceGridType, "Dynamic"); // Runtime map field storage: Static, Chunked or Dynamic; empty is Dynamic
SETTING(int64_t, Server, EntityStartId, 10000000001); // Ids the server generates are above this value; ids written in maps must not exceed it
SETTING(int64_t, Server, EntityIdReserveBatch, 1000); // Entity IDs reserved per persisted-counter bump, so a new entity does not force a DB write of the last-id marker every time
SETTING(bool, Server, WriteHealthFile, false); // If true, the server keeps a text file with its state, <executable>_Health.txt under the writable root
SETTING(int32_t, Server, HealthFilePeriodMs, 300); // Period in milliseconds at which the health file is rewritten
SETTING(int32_t, Server, AutoStartClientOnServer, 0); // Number of embedded clients to auto-spawn on server startup; 0 disables the feature
SETTING_GROUP_END(Server);

#undef SETTING
#undef SETTING_GROUP
#undef SETTING_GROUP_END
