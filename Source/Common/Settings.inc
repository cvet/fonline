// FOnline Engine
// SPDX-License-Identifier: MIT

#if !defined(SETTING) || !defined(SETTING_GROUP) || !defined(SETTING_GROUP_END)
#error SETTING or SETTING_GROUP or SETTING_GROUP_END not defined
#endif

///@ ExportSettings Common
SETTING_GROUP(Common, virtual BaseSettings)
SETTING(string, Common, GameName, "FOnline"); // Game name, used in logs and window title
SETTING(string, Common, GameVersion, "0.0.0"); // Game version, used in logs and window title
SETTING(string, Common, UnpackagedSubConfig); // Config applied in unpackaged builds
SETTING(bool, Common, Packaged); // If yes, then the packaging was done (read only)
SETTING(bool, Common, AsyncLogWrite, false); // If true, log messages are written to file and console from a dedicated background thread
SETTING(bool, Common, NonInteractive, false); // If true, system error dialogs log the error and request a failed exit without waiting for user input
SETTING(bool, Common, FatalOnReportedError, false); // If true, an unattended process requests a failed exit on any reported error, as automated test and agent-driven runs need; if false it only logs a reported non-fatal error and keeps serving other clients, a fatal error always requests a failed exit
SETTING(bool, Common, ReportedErrorDialog, true); // If false, a running interactive application logs non-fatal reports without opening the system error dialog. Fatal and startup reports keep their usual dialog policy
SETTING(vector<string>, Common, SecretSettingTokens, "secret", "token", "password", "apikey", "dbstorage"); // Case-insensitive substrings that mark a setting name as a credential whose value is masked as "***" in command-line override logs
SETTING(string, Common, UserWritablePath); // Read only. Writable data root for everything written at runtime - log, cache, resource overlay, self-updated binaries, server database. Resolved at startup before anything is read from disk and therefore NOT settable from a config file: the command line names it, otherwise an INSTALLED marker beside the executable selects the per-OS user data dir plus the project name (Windows %LOCALAPPDATA% else %APPDATA%; macOS/iOS ~/Library/Application Support; Linux/Android $XDG_DATA_HOME else ~/.local/share), and without a marker everything stays relative to the working directory. Read-only base resources stay where they are with this dir layered on top
SETTING(string, Common, ResourcesPath, "Resources"); // Application resources directory; server client-distribution packs use its Client subdirectory
SETTING(string, Common, CachePath, "Cache"); // Cache directory
SETTING(string, Common, PlatformBinariesPath, "PlatformBinaries"); // Per-platform client runtime binaries directory served by the updater
SETTING_GROUP_END(Common);

///@ ExportSettings Common
SETTING_GROUP(AngelScript, virtual BaseSettings)
SETTING(int32_t, AngelScript, OverrunReportTime); // Time in milliseconds to report AngelScript execution or entity-lock wait overrun, 0 to disable
SETTING(bool, AngelScript, DebuggerEnabled, false); // If true, AngelScript debugger endpoint is enabled
SETTING(string, AngelScript, DebuggerBindHost, "127.0.0.1"); // AngelScript debugger TCP bind host
SETTING(vector<string>, AngelScript, MutableGlobalsAllowedNamespaces); // AngelScript namespaces (matched as prefixes) whose module-level globals may be mutable (everywhere else const-only)
SETTING(vector<string>, AngelScript, AttributedFunctionDirectCallAllowedNamespaces); // AngelScript namespaces (matched as prefixes) whose functions may call attributed functions ([[Event]], [[TimeEvent]], etc.) directly instead of going through the runtime dispatcher
SETTING(vector<string>, AngelScript, ExtraDirectCallBlockingAttributes); // Project-defined attribute names that should also block direct AngelScript-to-AngelScript calls in addition to the engine's built-in dispatcher-bound list
SETTING_GROUP_END(AngelScript);

///@ ExportSettings Common
SETTING_GROUP(ManagedScript, virtual BaseSettings)
SETTING(int32_t, ManagedScript, OverrunReportTime); // Time in milliseconds to report managed script execution or entity-lock wait overrun, 0 to disable
SETTING(bool, ManagedScript, InteropProbeOnStart, false); // If true, every native-to-managed transport the runtime can use is checked once scripts start, one INTEROP-TRANSPORT log line per check; qualifies a client no test suite runs on, such as a browser or a device
SETTING(bool, ManagedScript, InterpreterOnly, false); // If true, managed scripts run through the Mono interpreter although the platform has a JIT, so an interpreter-only target such as Web can be measured on a desktop; the first script backend of the process decides for all of them
SETTING(bool, ManagedScript, DeepTrackEntityWrappers, false); // If true, every managed entity wrapper is also tracked weakly so shutdown can name the wrappers that still hold a native entity reference; costs a dictionary write per wrapper, while the live wrapper count shutdown reports is always kept
SETTING(vector<string>, ManagedScript, Assemblies, "FOnline"); // Managed script assemblies to build
SETTING(string, ManagedScript, ProjectName, "FOnline"); // Managed project base name
SETTING(string, ManagedScript, TargetFramework, "net10.0"); // Managed project target framework
SETTING(string, ManagedScript, MsBuild, "dotnet msbuild"); // Managed msbuild command
SETTING(vector<string>, ManagedScript, Dirs, "Engine/Source/Scripting/Managed/CoreScripts", "Scripts"); // Managed script source directories, top-level .cs files of each are compiled in place
SETTING(string, ManagedScript, GeneratedDir); // Directory for generated managed scripts and project files (empty targets the build GeneratedSource/Managed directory)
SETTING(vector<string>, ManagedScript, ExtraSources); // Extra managed source files as 'assembly,target,path' entries
SETTING(vector<string>, ManagedScript, ExtraReferences); // Extra managed assembly references as 'assembly,target,reference' entries
SETTING(vector<string>, ManagedScript, Analyzers); // Roslyn analyzer project paths referenced by the generated managed project, so their diagnostics run in the script build
SETTING(vector<string>, ManagedScript, AnalyzerPackages); // Roslyn analyzer NuGet packages as 'name,version' entries, version is mandatory and must be exact
SETTING(vector<string>, ManagedScript, AdditionalFiles); // Analyzer configuration file paths passed to the script compilation as AdditionalFiles
SETTING(string, ManagedScript, AnalysisLevel); // Analysis level of the generated managed project, empty keeps the SDK default
SETTING(string, ManagedScript, AnalysisMode); // Analysis mode of the generated managed project, empty keeps the SDK default
SETTING(bool, ManagedScript, DisableAnalyzers, false); // If true, the script compilation skips every Roslyn analyzer, trading the diagnostics gate for build time; the managed host is never analyzed
SETTING(bool, ManagedScript, ClientDebugSymbols, true); // If false, the Client assembly ships without debug symbols, so players receive no source paths, local names or line numbers; the bake keeps its portable PDB for offline symbolization
SETTING(vector<string>, ManagedScript, DefineConstants); // Conditional compilation symbols every script target defines besides TRACE and its role symbol, such as one that keeps development tools out of a shipping build
SETTING(int32_t, ManagedScript, DataSectionStringLength, 0); // String literals of the script assemblies longer than this many characters are stored in the data section instead of the user string heap, which holds at most 16 MB per assembly; 0 keeps every literal in the heap
SETTING(bool, ManagedScript, BakerDryRun, false); // If true, managed baker writes stub markers instead of compiling assemblies
SETTING(string, ManagedScript, PatchPointWeaver); // Patch point weaver project path; when set, the script build gives every eligible script method a patch point, so a running process can replace its body (ScriptPatches)
SETTING(bool, ManagedScript, ServerPatchesEnabled, false); // If true, the server applies script patches (ScriptPatches.Apply); the woven patch points cost the same either way
SETTING(bool, ManagedScript, ClientPatchesEnabled, false); // If true, a client applies the script patches its server sends; each client reads its own config
SETTING_GROUP_END(ManagedScript);

///@ ExportSettings Common
SETTING_GROUP(NativeScript, virtual BaseSettings)
SETTING(int32_t, NativeScript, OverrunReportTime); // Time in milliseconds to report native script callback execution or entity-lock wait overrun, 0 to disable
SETTING(string, NativeScript, CMake); // CMake command that builds the native script libraries (empty uses the CMake that configured the engine)
SETTING(vector<string>, NativeScript, ConfigureArgs); // Configure arguments of the native script project replacing the defaults (empty repeats the generator, platform, toolset and compiler of the engine build)
SETTING(string, NativeScript, BuildConfig, "RelWithDebInfo"); // Build configuration of the native script libraries
SETTING(string, NativeScript, GeneratedDir); // Directory for the generated native script project and its build tree (empty targets the build GeneratedSource/NativeScripts directory)
SETTING(string, NativeScript, SdkDir, "Engine/Source/Scripting/Native/Sdk"); // Native script SDK directory the generated project compiles against, relative to the main config
SETTING(string, NativeScript, PrebuiltDir); // Directory of libraries built elsewhere in the native-scripts-build layout, relative to the main config; a role whose library there has the inputs key of this bake takes it instead of building (empty builds every role)
SETTING_GROUP_END(NativeScript);

///@ ExportSettings Common
SETTING_GROUP(Network, virtual BaseSettings)
SETTING(int32_t, Network, ServerPort, 4000); // Server port number
SETTING(int32_t, Network, WebSocketPort, 4001); // WebSockets port for server listen and client connect
SETTING(int32_t, Network, NetBufferSize, 4096); // Network buffer size
SETTING(int32_t, Network, UdpPortOffset, 0); // UDP port offset relative to ServerPort
SETTING(int32_t, Network, UdpPacketSize, 1200); // Target UDP payload budget in bytes
SETTING(int32_t, Network, UdpWindowSize, 1048576); // Most unacknowledged bytes a reliable UDP sender keeps on the way; the send window adapts to the link below it
SETTING(int32_t, Network, UdpResendMargin, 150); // Least time in milliseconds a reliable UDP packet waits beyond the measured round trip before it is resent
SETTING(int32_t, Network, UdpMaxResendTimeout, 5000); // Longest time in milliseconds a reliable UDP packet waits before it is resent, including the doubled waits of a packet resent again
SETTING(int32_t, Network, UdpConnectRetry, 500); // UDP connect retry timeout in milliseconds
SETTING(int32_t, Network, UdpConnectTimeout, 4000); // UDP connect timeout in milliseconds before failing transport bootstrap
SETTING(int32_t, Network, UdpSendUpdateInterval, 16); // UDP send tick interval in milliseconds
SETTING(int32_t, Network, UdpRedundancy, 1); // Number of previous UDP packets redundantly resent with new data that fits the send window
SETTING(int32_t, Network, UpdateFileMaxPortionSize, 1000000); // Maximum update file portion size in bytes
SETTING(bool, Network, FastUpdateEnabled, false); // If true, the updater may use UDP fast transport when the server advertises endpoints
SETTING(int32_t, Network, FastUpdateChunkSize, 1024); // Fast updater UDP payload chunk size in bytes, supported range 1..60 KiB
SETTING(int32_t, Network, FastUpdateRequestTimeout, 750); // Fast updater request timeout in milliseconds
SETTING(int32_t, Network, FastUpdateMaxRetries, 2); // Fast updater additional retries per endpoint
SETTING(int32_t, Network, FastUpdateMaxSockets, 4); // Maximum concurrent UDP sockets used by the fast updater, clamped to 1..64; sockets share the highest-priority endpoint until retry failover
SETTING(bool, Network, UpdateManifestSignatureRequired, false); // Require an Ed25519-signed updater descriptor before trusting resource or native-binary metadata
SETTING(vector<string>, Network, UpdateManifestTrustedPublicKeys); // Trusted updater signing keys as key-id:public-key-hex entries
SETTING(int64_t, Network, UpdateManifestMinimumReleaseSequence, 1); // Reject signed updater descriptors below this monotonic release sequence
SETTING(bool, Network, SecuredWebSockets, false); // If true, secured WebSockets are enabled
SETTING(bool, Network, DisableTcpNagle, true); // If true, TCP Nagle algorithm is disabled
SETTING(bool, Network, DisableZlibCompression, false); // If true, Zlib compression is disabled
SETTING(bool, Network, DisableInterthreadCommunication, false); // If true, server does not register the in-process interthread listener; clients in the same process fall through to TCP/UDP
SETTING(int32_t, Network, ArtificalLags, 0); // Artificial lags in milliseconds, applied to both directions
SETTING(int32_t, Network, ArtificalLagsJitter, 0); // Extra per-batch random delay in milliseconds on top of the artificial lag, emulating stalls
SETTING(int32_t, Network, LinkDelayWindowMs, 30000); // How far back in milliseconds the usual transit of a link is remembered; a message's lateness is its transit over the median usual one
SETTING(int32_t, Network, LinkDelayRebaseMs, 3000); // A link whose every message was late for this many milliseconds got slower for good: its new transit becomes the usual one. For the server a client's message is late by no more than its connection's longest silence within this time
SETTING(int32_t, Network, MoveLateCatchUpMinMs, 150); // A movement plan that arrived later than the link's usual transit by at least this many milliseconds is played from where it would be by now; such messages never count as usual
SETTING(int32_t, Network, MoveLateCatchUpMaxMs, 10000); // Upper bound in milliseconds on how far ahead a late movement plan is placed
SETTING(int32_t, Network, MovePlanJoinMaxSteps, 3); // A received movement plan whose first steps the receiver's critter has already walked is joined where the critter stands, up to this many steps in, instead of walking back to its start; 0 disables
SETTING(bool, Network, MoveSyncTrace, false); // If true, server and client write one MOVESYNC log line per movement synchronization event, as stable key=value fields for offline analysis; too verbose for production
SETTING(string, Network, CompatibilityVersion); // Compatibility version (read only)
SETTING(string, Network, ForceCompatibilityVersion, ""); // Custom compatability version
SETTING(string, Network, ForceMetadataVersion, ""); // Custom metadata version, for simulating a client baked apart from the server
SETTING_GROUP_END(Network);

///@ ExportSettings Server
SETTING_GROUP(ServerNetwork, virtual NetworkSettings)
SETTING(bool, ServerNetwork, DisableNetworking, false); // If true, server networking listeners are not started
SETTING(bool, ServerNetwork, EnableUdp, false); // If true, UDP listener is enabled for native clients
SETTING(bool, ServerNetwork, RejectUdpConnections, false); // If true, UDP listener silently drops incoming Connect packets so clients fall back to TCP (debug aid)
SETTING(bool, ServerNetwork, UpdateFilesInMemory, false); // If true, updater files are served from memory, otherwise from disk
SETTING(int32_t, ServerNetwork, ClientPingTime, 10000); // Client ping time in milliseconds
SETTING(int32_t, ServerNetwork, InactivityDisconnectTime, 60000); // Inactivity disconnect time in milliseconds (0 = unlimited)
SETTING(int32_t, ServerNetwork, HandshakeTimeout, 15000); // Absolute time from transport creation through secure/application handshake in milliseconds (0 = unlimited)
SETTING(int32_t, ServerNetwork, LoginTimeout, 300000); // Maximum pre-login connection lifetime without a handshake or newly served update-file bytes in milliseconds (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxMessageSize, 1048576); // Max single inbound message size in bytes (0 = unlimited); rejected at the header
SETTING(int32_t, ServerNetwork, MaxBufferedInputSize, 4194304); // Max total unread input bytes retained per connection (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxRemoteCallPayloadSize, 1048576); // Runtime cap for a decoded remote-call payload (0 = structural per-call cap only)
SETTING(int32_t, ServerNetwork, MaxPropertyDataSize, 8); // Max data size of one client property write in bytes (0 = limited by the message size only)
SETTING(int32_t, ServerNetwork, MaxMessagesPerProcessPass, 256); // Max messages drained per connection per worker job pass (0 = unlimited)
SETTING(int32_t, ServerNetwork, RemoteCallWarningTimeMs, 1000); // Warning age for unfinished RPCs or ready input frames (0 = disabled)
SETTING(int32_t, ServerNetwork, RemoteCallDisconnectTimeMs, 30000); // Disconnect age for unfinished RPCs or ready input frames (0 = disabled)
SETTING(int32_t, ServerNetwork, RemoteCallWarningIntervalMs, 10000); // Repeat warning interval per connection (0 = once per violating episode)
SETTING(int32_t, ServerNetwork, MaxPendingRemoteCalls, 256); // Concurrent accepted RPC handlers per connection; the next call disconnects (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxUdpReorderAhead, 1024); // Max UDP packets buffered ahead of the next expected sequence (0 = unlimited)
SETTING(int32_t, ServerNetwork, MaxConnections, 1000); // Max simultaneous connections incl. unlogined (0 = unlimited); over this, new connections are rejected at accept
SETTING(int32_t, ServerNetwork, MaxPreLoginConnections, 100); // Max simultaneous connections that have not logged in (0 = unlimited); over this, new connections are rejected before session allocation
SETTING(int32_t, ServerNetwork, MaxPlayers, 900); // Max simultaneous logined players (0 = unlimited); over this, new connections are rejected at accept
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
SETTING(int32_t, ServerNetwork, ListenRetryTime, 30000); // Time in milliseconds to keep retrying a listener whose port is still held by the previous process (0 = do not retry)
SETTING(int32_t, ServerNetwork, ListenRetryDelay, 500); // Delay in milliseconds between listener bind attempts
SETTING(string, ServerNetwork, WssPrivateKey, ""); // WebSocket Secure private key
SETTING(string, ServerNetwork, WssCertificate, ""); // WebSocket Secure certificate
SETTING(string, ServerNetwork, ChannelSecretKey, ""); // Secure channel static X25519 secret key, 64 hex digits; every server needs it, in-process connections included
SETTING_GROUP_END(ServerNetwork);

///@ ExportSettings Client
SETTING_GROUP(ClientNetwork, virtual NetworkSettings)
SETTING(string, ClientNetwork, ServerHost, "127.0.0.1"); // Server host address
SETTING(string, ClientNetwork, WebSocketHost, "localhost"); // WebSockets server host for client connect
SETTING(int32_t, ClientNetwork, PingPeriod, 2000); // Ping period in milliseconds
SETTING(int32_t, ClientNetwork, PingTimeout, 30000); // Time in milliseconds the secure channel handshake or a ping may stay unanswered while nothing at all arrives from the server before the connection counts as lost (0 = wait for ever)
SETTING(bool, ClientNetwork, UseUdp, false); // If true, UDP native transport is used instead of TCP
SETTING(bool, ClientNetwork, RequireInterthreadTransport, false); // If true, a missing in-process listener fails connection instead of trying UDP/TCP
SETTING(int32_t, ClientNetwork, ProxyType, 0); // Proxy type
SETTING(string, ClientNetwork, ProxyHost, ""); // Proxy host address
SETTING(int32_t, ClientNetwork, ProxyPort, 8080); // Proxy port number
SETTING(string, ClientNetwork, ProxyUser, ""); // Proxy username
SETTING(string, ClientNetwork, ProxyPass, ""); // Proxy password
SETTING(bool, ClientNetwork, DebugNet, false); // If true, network debugging is enabled
SETTING(vector<string>, ClientNetwork, ChannelServerKeys); // Pinned secure channel server public keys, 64 hex digits each; all are offered at once, so the next key can be pinned ahead of a rotation
SETTING_GROUP_END(ClientNetwork);

///@ ExportSettings Client
SETTING_GROUP(Audio, virtual BaseSettings)
SETTING(bool, Audio, DisableAudio, false); // If true, audio is disabled
SETTING(int32_t, Audio, SoundVolume, 100); // Sound volume percentage
SETTING(int32_t, Audio, MusicVolume, 100); // Music volume percentage
SETTING(vector<string>, Audio, SoundFileExtensions, "wav", "ogg"); // Source extensions the sound-name index accepts; every baked payload is Ogg Vorbis whatever the extension says
SETTING(int32_t, Audio, MixRate, 44100); // Sample rate the engine mixes at before handing the stream to the device, which resamples if it runs at another one
SETTING_GROUP_END(Audio);

///@ ExportSettings Client
SETTING_GROUP(View, virtual BaseSettings)
SETTING(int32_t, View, ScreenWidth, 1024); // Screen width in pixels
SETTING(int32_t, View, ScreenHeight, 768); // Screen height in pixels
SETTING(int32_t, View, MonitorWidth); // Monitor width (read only)
SETTING(int32_t, View, MonitorHeight); // Monitor height (read only)
SETTING(bool, View, HideNativeCursor, false); // If true, native cursor is hidden
SETTING(int32_t, View, FadingDuration, 1000); // Fading duration in milliseconds
SETTING(int32_t, View, DepartedMapRetainTime, 0); // Milliseconds the client keeps processing a map it has left once the next map is placed, so scripts can draw a live departure; 0 destroys the map at once
SETTING(int32_t, View, MapArrivalFrameBudget, 0); // Least milliseconds per frame the client spends on an arriving map (its static items and the messages up to its placement), or as long as the rest of a slower frame took, so the departed map and the interface keep animating; 0 does the whole arrival in one frame
SETTING(bool, View, MapZoomEnabled); // Map view zooming
SETTING(bool, View, MapDirectDraw); // Draw map directly to main framebuffer (speed up rendering but disables zooming and make scrolling jumpy)
SETTING(float32_t, View, MapRenderTargetScale, 1.0f); // Fixed map/light/indoor-mask render-target scale relative to the logical screen; clamped to the device texture limit
SETTING(bool, View, DisableLighting); // Disables lighting for more performance
SETTING(bool, View, DisableFog); // Disables fog for more performance
SETTING(bool, View, DisableIndoorMask, false); // If true, MapView skips the _rtIndoorMask render pass (saves a sprite-draw + RT swap per frame). Use for projects without weather, or to debug-see weather through hidden roofs.
SETTING_GROUP_END(View);

///@ ExportSettings Common
SETTING_GROUP(Geometry, virtual BaseSettings)
SETTING(int32_t, Geometry, MapHexWidth, 32); // Hex/square width
SETTING(int32_t, Geometry, MapHexHeight, 16); // Hex/square height
SETTING(int32_t, Geometry, MapHexLineHeight, 12); // Hex/square line height
SETTING(int32_t, Geometry, MapTileStep, 2); // Tile step value
SETTING(int32_t, Geometry, MapRoofElevation, 98); // Roof tile 3D elevation, applied to every roof tile (a roof is just a tile lifted in 3D so it draws above the walls). Replaces the old 2D MapRoofOffs* raise; the flat tile/roof XY offset now lives on the BaseTile prototype Offset
SETTING(float32_t, Geometry, MapCameraAngle, 25.6589f); // Angle for critters moving/rendering
SETTING(bool, Geometry, MapFreeMovement, false); // If true, free movement on the map is enabled
SETTING(bool, Geometry, MapSmoothPath, true); // Enable pathfinding path smoothing
SETTING(string, Geometry, MapDataPrefix, "Geometry"); // Path and prefix for names used for geometry sprites
SETTING(bool, Geometry, CritterBlockHex, false); // If true, critters block hexes
SETTING(int32_t, Geometry, MaxPathFindLength, 400); // Maximum pathfinding length
SETTING(int32_t, Geometry, PathFindEnclosureProbe, 1024); // Hexes a path search may flood back from its target to prove it walled off, 0 to disable
SETTING(int32_t, Geometry, PathFindCritterDetour, 12); // Hexes of detour a path search trades for crossing one project-marked critter obstacle
SETTING_GROUP_END(Geometry);

///@ ExportSettings Common
SETTING_GROUP(SpriteMesh, virtual BaseSettings)
SETTING(bool, SpriteMesh, Enabled, false); // If true, polygonal sprite meshes are generated during image baking
SETTING(int32_t, SpriteMesh, AlphaThreshold, 0); // Minimum alpha excluded from sprite mesh geometry (0-254)
SETTING(int32_t, SpriteMesh, MaxTriangles, 4096); // Maximum triangle budget searched across whole-sprite, per-component, and detailed mesh candidates
SETTING(float32_t, SpriteMesh, AreaSavingsWeight, 32.0f); // Score awarded for removing a full frame area; one point offsets one submitted triangle
SETTING_GROUP_END(SpriteMesh);

///@ ExportSettings Common
SETTING_GROUP(Animation, virtual BaseSettings)
SETTING(CritterStateAnim, Animation, PreviewStateAnim, CritterStateAnim::None); // Project-selected preview state identifier
SETTING(CritterActionAnim, Animation, PreviewActionAnim, CritterActionAnim::None); // Project-selected preview action identifier
SETTING_GROUP_END(Animation);

///@ ExportSettings Common
SETTING_GROUP(Render, virtual ViewSettings, virtual GeometrySettings, virtual AnimationSettings)
SETTING(int32_t, Render, Animation3dSmoothTime, 150); // 3D animation smooth time in milliseconds
SETTING(int32_t, Render, Animation3dFPS, 30); // 3D animation frames per second
SETTING(string, Render, HeadBone); // Head bone name (Todo: move HeadBone to fo3d settings)
SETTING(vector<string>, Render, LegBones); // Leg bone names (Todo: move LegBones to fo3d settings)
SETTING(vector<string>, Render, ModelLayerProperties); // Critter properties feeding model layers, as "<PropertyName>=<LayerIndex>" pairs; tools use them to dress a prototype the way the game does
SETTING(bool, Render, WindowCentered, true); // If true, window is centered
SETTING(bool, Render, WindowResizable, false); // If true, window is resizable
SETTING(bool, Render, HeadlessWindow, false); // If true, window is created hidden for off-screen rendering
SETTING(bool, Render, NullRenderer, false); // If true, null renderer is used
SETTING(bool, Render, ForceOpenGL, false); // If true, OpenGL is forced
SETTING(bool, Render, ForceDirect3D, false); // If true, Direct3D is forced
SETTING(bool, Render, ForceMetal, false); // If true, Metal is forced
SETTING(bool, Render, ForceVulkan, false); // If true, Vulkan is forced
SETTING(bool, Render, ForceSDLGpu, false); // If true, SDL_GPU backend is forced
SETTING(bool, Render, ForceGlslEsProfile, false); // If true, GLSL ES profile is forced
SETTING(bool, Render, AllowSoftwareRenderer, false); // If true, a software rasterizer may stand in when no hardware device is available
SETTING(string, Render, SDLGpuDriver, ""); // Preferred SDL_GPU driver name (vulkan / metal / direct3d12), empty lets SDL pick
SETTING(bool, Render, RenderDebug, false); // If true, render debugging is enabled
SETTING(bool, Render, DrawWireframe, false); // If true, rendered sprite and particle triangle edges are overlaid for geometry debugging
SETTING(bool, Render, VSync, false); // If true, vertical synchronization is enabled
SETTING(bool, Render, AlwaysOnTop, false); // If true, window is always on top
SETTING(bool, Render, Fullscreen, false); // If true, fullscreen mode is enabled
SETTING(int32_t, Render, Brightness, 0); // Brightness value
SETTING(int32_t, Render, Sleep, -1); // Per-frame sleep in milliseconds when FixedFPS is 0 (0 yields, -1 to disable)
SETTING(int32_t, Render, FixedFPS, 100); // Frame rate cap, takes precedence over Sleep (0 to disable)
SETTING(float32_t, Render, CritterTurnAngle, 100.0f); // Critter turn angle
SETTING(float32_t, Render, CritterBodyTurnFactor, 0.6f); // Critter body turn factor
SETTING(float32_t, Render, CritterHeadTurnFactor, 0.4f); // Critter head turn factor
SETTING(float32_t, Render, ModelProjFactor, 40.0f); // Screen px per 3D world unit (1 unit = 1 hex = 1 m); scales 3D models and in-scene particles
SETTING(int32_t, Render, ModelSpriteMaxTextureWidth, 2048); // Max GPU scratch-texture width a 3D model sprite may allocate; larger envelopes clamp and draw cropped
SETTING(int32_t, Render, ModelSpriteMaxTextureHeight, 2048); // Max GPU scratch-texture height a 3D model sprite may allocate; larger envelopes clamp and draw cropped
SETTING(bool, Render, ModelDisableShadows, false); // If true, models draw no projected shadows and reserve no frame space for them, for debugging and performance measurements
SETTING(int32_t, Render, ModelQuality, 0); // Map character quality: 0 fixed, 1 automatic, 2 maximum, 3 balanced, 4 performance
SETTING(float32_t, Render, ModelShadowBlur, 0.0f); // Blur radius of the projected 3D model shadow in logical sprite pixels; 0 keeps the hard-edged shadow
SETTING(int32_t, Render, MapMaxElevation, 4096); // Max abs sprite elevation (px) used to size the scene depth range of a map view; smaller = more depth-buffer precision (less z-fighting), but sprites beyond it would be depth-clipped
SETTING(int32_t, Render, EggEllipseWidthExt, 0); // Transparency egg ellipse extra width in pixels added to logical sprite/view width
SETTING(int32_t, Render, EggEllipseHeightExt, 0); // Transparency egg ellipse extra height in pixels added to logical sprite/view height
SETTING(float32_t, Render, EggTransparencyTransitionFactor, 0.9f); // Fraction of egg mask kept fully transparent before linear fade to opaque
SETTING(bool, Render, AtlasLinearFiltration, false); // If true, atlas linear filtration is enabled
SETTING(int32_t, Render, DefaultParticleDrawWidth, 128); // Default particle draw width
SETTING(int32_t, Render, DefaultParticleDrawHeight, 128); // Default particle draw height
SETTING(vector<string>, Render, ParticleWindResponses); // Particle effects drifted by the particle wind as 'path,response' entries; response is the finite non-negative share of the wind velocity, unlisted effects ignore the wind
SETTING(bool, Render, RecreateClientOnError, false); // If true, client is recreated on error
SETTING(string, Render, ImGuiColorStyle); // ImGui theme: Light, Classic, Dark
SETTING(string, Render, ImGuiDefaultEffect, "Effects/ImGui_Default.fofx"); // Shader effect for ImGui
SETTING(int32_t, Render, ImGuiFontTextureSize, 256); // Minimum ImGui texture size
SETTING(int32_t, Render, SpriteHitValue, 127); // If alpha is greather then hit test is passed
SETTING(string, Render, CritterStubSpriteName, ""); // Fallback critter sprite, empty value uses built-in runtime dummy sprite
SETTING(string, Render, ItemStubSpriteName, ""); // Fallback item sprite, empty value uses built-in runtime dummy sprite
SETTING_GROUP_END(Render);

///@ ExportSettings Client
SETTING_GROUP(Web, virtual RenderSettings)
SETTING(bool, Web, AutoResize, true); // If true, web screen resolution is recalculated on browser window resize
SETTING(string, Web, LoadingImage, ""); // Loading image path for web page, relative to main fomain file
SETTING(string, Web, BackgroundColor, "rgb(0, 0, 0)"); // Background color for the web page around the game screen
SETTING(int32_t, Web, ScreenHeightPercent, 75); // Web canvas height as a percentage of page height
SETTING(float32_t, Web, AspectFactor, 0.75f); // Web canvas height-to-width factor, width = height / factor
SETTING(float32_t, Web, HorizontalPosFactor, 0.5f); // Horizontal position factor in free page width, 0 = left, 0.5 = center, 1 = right
SETTING(float32_t, Web, VerticalPosFactor, 0.25f); // Vertical position factor in free page height, 0 = top, 0.5 = center, 1 = bottom
SETTING(int32_t, Web, MinWidth, 1024); // Minimum adaptive web width in pixels
SETTING(int32_t, Web, MinHeight, 768); // Minimum adaptive web height in pixels
SETTING(int32_t, Web, MaxWidth, 1920); // Maximum adaptive web width in pixels
SETTING(int32_t, Web, MaxHeight, 1080); // Maximum adaptive web height in pixels
SETTING_GROUP_END(Web);

///@ ExportSettings Server
SETTING_GROUP(Android, virtual BaseSettings)
SETTING(string, Android, PackageName, "com.fonline.app"); // Android application package name for packaging tools
SETTING(int32_t, Android, VersionCode, 1); // Android application version code for packaging tools
SETTING(int32_t, Android, MinSdk, 23); // Android minimum supported SDK level for packaging tools
SETTING(int32_t, Android, TargetSdk, 35); // Android target SDK level for packaging tools
SETTING(int32_t, Android, CompileSdk, 35); // Android compile SDK level for packaging tools
SETTING(string, Android, ScreenOrientation, "landscape"); // Android activity screen orientation for packaging tools
SETTING(string, Android, Icon, ""); // Optional project PNG launcher icon; empty preserves the platform launcher
SETTING(string, Android, Keystore, ""); // Android release signing keystore path for packaging tools
SETTING(string, Android, KeystorePassword, ""); // Android release signing keystore password for packaging tools
SETTING(string, Android, KeyAlias, ""); // Android release signing key alias for packaging tools
SETTING(string, Android, KeyPassword, ""); // Android release signing key password for packaging tools
SETTING_GROUP_END(Android);

///@ ExportSettings Server
SETTING_GROUP(Packaging, virtual AndroidSettings, virtual WebSettings)
SETTING(string, Packaging, CodeSigningHook, ""); // Windows code signing hook executable path for packaging tools
SETTING(string, Packaging, AppIcon, ""); // Windows application ICO source path for packaging tools
SETTING(string, Packaging, MsiUpgradeCode, ""); // Windows MSI installer upgrade GUID for packaging tools, must never change once an MSI has shipped
SETTING_GROUP_END(Packaging);

///@ ExportSettings Common
SETTING_GROUP(Timer, virtual BaseSettings)
SETTING(int32_t, Timer, DeltaTimeCap, 100); // Frame delta time cap in milliseconds
SETTING_GROUP_END(Timer);

///@ ExportSettings Common
SETTING_GROUP(Baking, virtual CommonSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual NativeScriptSettings, virtual SpriteMeshSettings, virtual AnimationSettings, virtual BaseSettings)
SETTING(bool, Baking, ForceBaking, false); // If true, baking of all packs are forced
SETTING(bool, Baking, FilterResources, false); // If true, resource packs contain only outputs reachable from authored resource references instead of every baked output
SETTING(bool, Baking, SingleThreadBaking, false); // If true, single-threaded baking is enabled
SETTING(bool, Baking, IgnoreMissingBakerWarning, false); // If true, missing baker warning is suppressed when stale baked resources already exist
SETTING(bool, Baking, PrebakeOnStartup, true); // If false, an unpackaged application starts on the resources already baked instead of running the baker first; for launching several processes from one freshly baked checkout
SETTING(vector<string>, Baking, IgnoreInputDirs); // Resource pack input directories left out of every pack, relative to the config declaring the pack; each must be an input of some pack
SETTING(vector<string>, Baking, ExcludeContent); // Glob patterns of resource pack input files left out of every pack and side, relative to the config declaring the pack; each must match an input file, and included content must not reference what they exclude
SETTING(bool, Baking, PreciseModelBounds, false); // If true, model bounds measure every skinned vertex; if false, per-bone envelope boxes produce a conservative superset far faster
SETTING(float32_t, Baking, ModelAttachmentMinExtent, 0.01f); // Smallest world extent a directly attached model may reach; below it the export sits in a smaller unit space than the engine
SETTING(float32_t, Baking, ModelAttachmentMaxExtent, 50.0f); // Largest world extent a directly attached model may reach; above it the export sits in a larger unit space and the client cannot build its sprite frame
SETTING(vector<string>, Baking, RawCopyFileExtensions, "ttf", "ogv", "json", "ini"); // Raw copy file extensions
SETTING(int32_t, Baking, FootprintCoverage, 50); // Percent of a map cell an object's base must cover for the cell to join its footprint (1-100)
SETTING(float32_t, Baking, AudioVorbisQuality, 0.5f); // Vorbis VBR quality audio baking encodes with, from -0.1 (smallest) to 1.0 (largest)
SETTING(bool, Baking, Direct3DLevel9Shaders, false); // If true, Direct3D effects other than model ones also carry level 9.3 code and a build without 3D accepts feature level 9.3 devices; an effect that does not fit level 9.3 fails the bake
SETTING(vector<string>, Baking, ProtoFileExtensions, "fopro"); // Authored proto container extensions
SETTING(bool, Baking, AllowRepeatedProtoParents, true); // If false, a prototype reaching one ancestor through several $Parent entries fails baking; when allowed, a repeated ancestor contributes its fields only where it is first reached
SETTING(vector<string>, Baking, BakeLanguages, "engl"); // Bake languages
SETTING(vector<string>, Baking, ProtoTextPacks, "Item:Items", "Critter:Critters", "Map:Maps", "Location:Locations"); // Text pack of each prototype type as Type:Pack: its `$Text` fields and the raw .fotxt entries the project text rules bind to its prototypes bake there
SETTING(vector<string>, Baking, ClientTextCollections); // Text collections baked into the client packs; every other collection is baked for the server alone, which delivers its entries to each client, in its language, ahead of the first message that carries their key
SETTING(string, Baking, BakeOutput, "Baking"); // Bake output directory
SETTING(int32_t, Baking, ResourcePackCompressLevel, 1); // Compression level of the resource packs, on the zlib scale whatever the codec: 0 stores, 9 is the strongest
SETTING(int32_t, Baking, ResourcePackMinCompressGain, 5); // Percent a blob must give back before it is deflated rather than stored as it is
SETTING(int32_t, Baking, BundleCompressLevel, 1); // Compression level of the distribution bundles and the executable's Embedded resource pack, on the zlib scale whatever the codec: 0 stores, 9 is the strongest
SETTING(vector<string>, Baking, BootstrapGameSettings); // Game settings an embedding project consumes before metadata is available (ApplicationInitHook and earlier); written to the binary config in full instead of as a sub-config delta
SETTING_GROUP_END(Baking);

///@ ExportSettings Client
SETTING_GROUP(CritterView, virtual ViewSettings, virtual GeometrySettings, virtual TimerSettings)
SETTING(int32_t, CritterView, NameOffset, 0); // Name offset value
SETTING_GROUP_END(CritterView);

///@ ExportSettings Client
SETTING_GROUP(Hex, virtual ViewSettings, virtual GeometrySettings, virtual CritterViewSettings)
SETTING(int32_t, Hex, ScrollFixedDt, 10); // Scroll fixed delta time in milliseconds
SETTING(int32_t, Hex, ScrollSpeed, 1200); // Scroll speed in pixels per second
SETTING(int32_t, Hex, ZoomSpeed, 100); // Speed of zooming
SETTING(bool, Hex, FullscreenMouseScroll, true); // If true, fullscreen mouse scroll is enabled
SETTING(bool, Hex, WindowedMouseScroll, false); // If true, windowed mouse scroll is enabled
SETTING(int32_t, Hex, ScrollBlockSize, 1); // Blocked hexes around scroll block line
SETTING_GROUP_END(Hex);

///@ ExportSettings Server
SETTING_GROUP(DataBase, virtual CommonSettings)
SETTING(bool, DataBase, OpLogEnabled, true); // If true, pending database changes are mirrored to oplog for recovery; if false, any database write failure causes immediate panic
SETTING(string, DataBase, OpLogPath, "DbPendingChanges.oplog"); // Pending database changes oplog path; committed replay progress path is derived as this value plus -committed
SETTING(int32_t, DataBase, ReconnectRetryPeriod, 1000); // Database backend retry period in milliseconds while oplog mode is active
SETTING(int32_t, DataBase, PanicOpLogSizeThreshold, 10000000); // Pending database changes file size threshold in bytes after which panic is triggered
SETTING(int32_t, DataBase, PanicShutdownTimeout, 5000); // Graceful shutdown timeout in milliseconds after database panic callback before forced termination
SETTING(int32_t, DataBase, JsonIndent, 4); // JSON backend indentation, 0 for compact output
SETTING(string, DataBase, MongoEscapeChar, ":"); // Single character used to replace dots in Mongo document keys
SETTING(vector<string>, DataBase, CustomCollections); // Space-separated user-defined database collections in format CollectionName:Int or CollectionName:Str
SETTING_GROUP_END(DataBase);

///@ ExportSettings Common
SETTING_GROUP(Agent, virtual BaseSettings)
SETTING(bool, Agent, Enabled, false); // If true and this build compiles the agent interface into the application role, the application starts its agent host
SETTING(string, Agent, Host, "127.0.0.1"); // Agent host bind address; an address beyond loopback requires Agent.Tokens
SETTING(int32_t, Agent, Port, 0); // Agent host port, 0 selects a free port reported through the endpoint file
SETTING(int32_t, Agent, PortStride, 1); // With a fixed Agent.Port, embedded client N of a server listens on Port + N * PortStride
SETTING(int32_t, Agent, EmbeddedIndex, 0); // Read only. One-based index a server gives each of its embedded clients, 0 for every other application
SETTING(string, Agent, EndpointDir); // Directory for the endpoint file of each running host, named after its role and process; empty writes none
SETTING(vector<string>, Agent, Tokens); // Access tokens as 'label:scope,scope:secret' entries; keep secrets in $TARGET_ENV or $TARGET_FILE references. Empty admits loopback peers with the whole scope cap
SETTING(vector<string>, Agent, Scopes, "observe", "control", "develop", "operate"); // Runtime scope cap of the host, which only narrows the scopes the build compiled into the role
SETTING(string, Agent, AuditFile); // Append-only JSON lines journal of audited calls; empty keeps audit records in the log and events only
SETTING(bool, Agent, AuditEveryCall, false); // If true, every tool call is audited, not only develop and operate calls; production servers with the operate scope should enable it
SETTING(int32_t, Agent, OperateCallsPerMinute, 30); // Operate tool calls each token label may start per minute, dry runs included; 0 removes the limit
SETTING(int32_t, Agent, MaxConnections, 4); // Simultaneous agent connections the host serves
SETTING(int32_t, Agent, MaxQueuedOperations, 64); // Tool calls waiting for the main loop or the worker before new ones are rejected
SETTING(int32_t, Agent, MaxRunningOperations, 32); // Started and unfinished operations, such as asynchronous script tools, at which new main-loop and worker calls are rejected
SETTING(int32_t, Agent, MaxEvents, 2048); // Events the host retains for events/read cursors
SETTING(string, Agent, ReportFile); // Batch applications (Baker, script compilers) write their JSON lines run report here; empty writes none
SETTING_GROUP_END(Agent);

///@ ExportSettings Client
SETTING_GROUP(Input, virtual BaseSettings)
SETTING(bool, Input, DisableGamepad, false); // If true, gamepad support is disabled
SETTING(int32_t, Input, ConsoleHistorySize, 100); // Console history size
SETTING_GROUP_END(Input);

///@ ExportSettings Client
SETTING_GROUP(Mapper, virtual BakingSettings)
SETTING(string, Mapper, StartMap, ""); // Start map name
SETTING(int32_t, Mapper, StartHexX, -1); // Start hex X coordinate
SETTING(int32_t, Mapper, StartHexY, -1); // Start hex Y coordinate
SETTING(string, Mapper, ParticlePreviewEffect, ""); // Particle resource to preview after opening the start map
SETTING(int32_t, Mapper, ParticlePreviewSeed, 0); // Seed used when the selected runtime supports seeded startup preview
SETTING(float32_t, Mapper, ParticlePreviewScale, 1.0f); // Scale for the startup particle preview
SETTING(bool, Mapper, ParticlePreviewPrewarm, false); // If true, prewarm the startup particle preview
SETTING(string, Mapper, SparkEditorSource, ""); // Raw .spark source opened directly in the SPARK particle editor at Mapper startup; it must be one of the indexed raw sources
SETTING_GROUP_END(Mapper);

///@ ExportSettings Client
SETTING_GROUP(Client, virtual CommonSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual BakingSettings, virtual ClientNetworkSettings, virtual AudioSettings, virtual ViewSettings, virtual RenderSettings, virtual GeometrySettings, virtual TimerSettings, virtual HexSettings, virtual InputSettings, virtual CritterViewSettings, virtual MapperSettings, virtual WebSettings, virtual AgentSettings)
SETTING(int32_t, Client, UpdaterInfoDelay, 1000); // Updater info delay in milliseconds
SETTING(int32_t, Client, UpdaterInfoPos, 0); // Updater info position (<1 - top, 0 - center, >1 - bottom)
SETTING(string, Client, DefaultSplash); // Default splash screen
SETTING(string, Client, DefaultSplashPack); // Default splash pack
SETTING(string, Client, UpdaterSplashLayout, "Fit"); // Updater splash layout: Fit, Stretch, Fill, or Center
SETTING(bool, Client, ClientPropertiesPackData, true); // If true, client entities with prototypes use overlay property storage
SETTING(bool, Client, ForceEmbeddedRuntime, false); // If true, the client host runs the embedded engine instead of loading the bundled runtime DLL first (an explicit --ClientLibPath still loads a DLL); read from the command line at host startup, before settings are otherwise resolved
SETTING(string, Client, Language, "engl"); // Language setting
SETTING(int32_t, Client, DirectMoveTraceSteps, 24); // Hexes a held direction is traced ahead as one plan; the next plan is traced before this one runs out
SETTING(int32_t, Client, DirectMoveExtendAheadSteps, 4); // A held direction's plan is followed by the next one once at most this many of its steps remain; must be below DirectMoveTraceSteps
SETTING(int32_t, Client, DirectMoveLeaseSteps, 4); // Hexes ahead of the player the server and the other players may run a held direction's plan; this bounds how far they walk on when the player's link stalls
SETTING(int32_t, Client, DirectMoveLeaseRenewSteps, 2); // The lease is renewed once at most this many of its steps are left ahead of the player; must be below DirectMoveLeaseSteps
SETTING(int32_t, Client, DirectMoveRetargetMinMs, 100); // Minimum time in milliseconds between re-plans of a held direction for turns smaller than DirectMoveRetargetImmediateAngle
SETTING(int32_t, Client, DirectMoveRetargetImmediateAngle, 60); // A turn of a held direction of at least this many degrees is planned at once; smaller ones, the 45 degrees between adjacent keys included, wait out DirectMoveRetargetMinMs
SETTING(bool, Client, DirectMoveSlide, true); // If true, a held direction blocked ahead steps along the obstacle toward the direction instead of stopping at it
SETTING(float32_t, Client, MoveCatchUpRate, 3.0f); // Playback rate at which another critter's late plan catches up with where it would be by now, instead of jumping there
SETTING(int32_t, Client, MoveCatchUpSmoothMaxMs, 1500); // Largest lateness in milliseconds caught up smoothly; the rest of a later plan is skipped at once
SETTING_GROUP_END(Client);

///@ ExportSettings Server
SETTING_GROUP(Server, virtual CommonSettings, virtual AngelScriptSettings, virtual ManagedScriptSettings, virtual BakingSettings, virtual ServerNetworkSettings, virtual AudioSettings, virtual RenderSettings, virtual GeometrySettings, virtual TimerSettings, virtual DataBaseSettings, virtual WebSettings, virtual PackagingSettings, virtual AgentSettings)
SETTING(string, Server, DbStorage, "Memory"); // Database storage type
SETTING(bool, Server, ServerPropertiesPackData, true); // If true, server entities with prototypes use overlay property storage
SETTING(bool, Server, NoStart, false); // If true, server start is disabled
SETTING(int32_t, Server, AutoStartClientOnServer, 0); // Number of embedded clients to auto-spawn on server startup; 0 disables the feature
SETTING(int32_t, Server, ServerWidth, 800); // Server window width in pixels (test bench host before any client is spawned)
SETTING(int32_t, Server, ServerHeight, 600); // Server window height in pixels (test bench host before any client is spawned)
SETTING(bool, Server, CollapseLogOnStart, false); // If true, log is collapsed on start
SETTING(int32_t, Server, MaxServerLogLines, 1000); // Maximum server log lines in UI
SETTING(int32_t, Server, LockMaxWaitTime, 100); // Maximum lock wait time in milliseconds
SETTING(int32_t, Server, WorkerThreads, 0); // Worker thread count for entity processing (0 = auto)
SETTING(bool, Server, SingleThreadedLogic, false); // If true, all game logic runs on one worker thread and scripts need no explicit entity synchronization
SETTING(bool, Server, WriteHealthFile, false); // If true, health file is written
SETTING(string, Server, ProtoMapGridType, "Dynamic"); // Shared prototype field storage: Static, Chunked or Dynamic
SETTING(string, Server, MapInstanceGridType, "Dynamic"); // Runtime map field storage: Static, Chunked or Dynamic
SETTING(int64_t, Server, EntityStartId, 10000000001); // Entity start ID
SETTING(int64_t, Server, EntityIdReserveBatch, 1000); // Entity IDs reserved per persisted-counter bump, so a new entity does not force a DB write of the last-id marker every time
SETTING(int32_t, Server, SyncPeriodMs, 10); // Sync-point job period in milliseconds (100 FPS by default)
SETTING(int32_t, Server, FrameTimePeriodNs, 900); // Frame-time update job period in nanoseconds
SETTING(int32_t, Server, ConnectionProcessPeriodMs, 100); // Player / unlogined-player connection job re-poll period between data-arrival wakes, in milliseconds
SETTING(int32_t, Server, CritterMovingPeriodMs, 50); // Critter movement-step job period in milliseconds
SETTING(int32_t, Server, MoveBridgeReportHexes, 2); // Async-fix bridge length in hexes from which the client/server movement divergence is logged; 0 disables the report
SETTING(int32_t, Server, MoveBridgeCatchUpMaxMs, 2000); // How much walking time in milliseconds a player's orders, stops and arrivals may place a critter away from where its movement had it; the amount used comes back at a quarter of real time. 0 makes the critter walk the way to a new plan's start as part of the plan, leaves stops where the server has them and passes over arrivals reported early
SETTING(int32_t, Server, MoveFinishCatchUpMaxMs, 300); // Upper bound in milliseconds on the movement remainder a client-reported arrival may fast-forward; the effective allowance is also capped by the connection round trip
SETTING(int32_t, Server, HealthFilePeriodMs, 300); // Health-file refresh job period in milliseconds
SETTING(int32_t, Server, ShutdownGraceMs, 5000); // Grace period in milliseconds for in-flight worker jobs to drain on shutdown before parked entity-lock waiters are force-aborted
SETTING_GROUP_END(Server);

#undef SETTING
#undef SETTING_GROUP
#undef SETTING_GROUP_END
