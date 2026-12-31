---
layout: default
title: Migrate Engine Settings
locale: en
document_id: engine-settings-migration
permalink: /Docs/en/how-to/migration/engine-settings.html
---

# Migrate Engine Settings

Version `2026.1.312-dev` regroups the settings of the Engine. A group now covers one subject and has one recipient: a client profile carries only the `Common` and `Client` groups.
Names that are not listed here did not change. The Engine refuses every old name and prints the replacement, so a forgotten line cannot lose its value silently.

## Order of work

1. **Baseline.** Save the baked profiles of the old build. They are the files `<config>.fomain-server`, `<config>.fomain-client`, `<config>.fomain-embedded-server` and `<config>.fomain-embedded-client`, one set for the main config, where `<config>` is `(Root)`, and one for every sub-config.
2. **Names.** Replace the names of the first table in the main config, in sub-configs, command lines, launch profiles, CI scripts and your own tools. Search the escaped form `Group\.Name` in regular expressions as well. Settings that your project
   declares inside an Engine group keep their names.
3. **Values.** Convert the settings of the second table by hand.
4. **Code.** Use the new names in code: `Settings.Window.Width` in C# and AngelScript, `Settings->Window.Width` in Engine C++, `ctx.GetSettings().Get_Window_Width()` in a native script module. Client scripts no longer see a setting of a `Server` or
   `Mapper` group, and native client code reads zero there in a packaged client. Server scripts see no setting of a `Client` or `Mapper` group, and `Render` is a `Client` group now. See [recipients](#recipients).
5. **Bake and compare.** Bake every profile and compare it with the baseline. Only the lines that the tables explain may differ. The first bake after the update is a full one.
6. **Options of the players.** See [below](#options-saved-by-players).
7. **Servers that already run.** Compare the start arguments that live outside the package with the tables, and replace them between the stop of the old version and the start of the new one. Watch the first start until the server reports that it
   is ready. Restore the old arguments before a rollback: an old binary does not know the new names, takes them for settings of the project and runs with its defaults.

The network compatibility version changes, so every client takes one full update. Saved world data does not contain these names.

## New names

| Old name | New name |
| --- | --- |
| `Baking.BakeLanguages` | `Common.Languages` |
| `Baking.BundleCompressLevel` | `Packaging.BundleCompressLevel` |
| `Baking.Direct3DLevel9Shaders` | `Render.Direct3DLevel9` |
| `Baking.ModelAttachmentMaxExtent` | `Baking.ModelMaxExtent` |
| `Baking.ModelAttachmentMinExtent` | `Baking.ModelMinExtent` |
| `Baking.ResourcePackCompressLevel` | `Packaging.ResourcePackCompressLevel` |
| `Baking.ResourcePackMinCompressGain` | `Packaging.ResourcePackMinCompressGain` |
| `Client.ClientPropertiesPackData` | `Client.PropertyOverlay` |
| `Client.DefaultSplash` | `Updater.Splash` |
| `Client.DefaultSplashPack` | `Updater.SplashPack` |
| `Client.DirectMoveExtendAheadSteps` | `ClientMovement.DirectMoveExtendAheadSteps` |
| `Client.DirectMoveLeaseRenewSteps` | `ClientMovement.DirectMoveLeaseRenewSteps` |
| `Client.DirectMoveLeaseSteps` | `ClientMovement.DirectMoveLeaseSteps` |
| `Client.DirectMoveRetargetImmediateAngle` | `ClientMovement.DirectMoveRetargetImmediateAngle` |
| `Client.DirectMoveRetargetMinMs` | `ClientMovement.DirectMoveRetargetMinMs` |
| `Client.DirectMoveSlide` | `ClientMovement.DirectMoveSlide` |
| `Client.DirectMoveTraceSteps` | `ClientMovement.DirectMoveTraceSteps` |
| `Client.MoveCatchUpRate` | `ClientMovement.CatchUpRate` |
| `Client.MoveCatchUpSmoothMaxMs` | `ClientMovement.CatchUpSmoothMaxMs` |
| `Client.UpdaterInfoDelay` | `Updater.InfoDelayMs` |
| `Client.UpdaterSplashLayout` | `Updater.SplashLayout` |
| `ClientNetwork.DebugNet` | `ClientNetwork.LogMessages` |
| `ClientNetwork.PingPeriod` | `ClientNetwork.PingPeriodMs` |
| `ClientNetwork.PingTimeout` | `ClientNetwork.PingTimeoutMs` |
| `ClientNetwork.ProxyPass` | `ClientNetwork.ProxyPassword` |
| `DataBase.ReconnectRetryPeriod` | `DataBase.ReconnectRetryPeriodMs` |
| `Geometry.MapFreeMovement` | `Movement.FreeMovement` |
| `Geometry.MaxPathFindLength` | `Movement.MaxPathFindLength` |
| `Geometry.PathFindCritterDetour` | `Movement.PathFindCritterDetour` |
| `Geometry.PathFindEnclosureProbe` | `Movement.PathFindEnclosureProbe` |
| `Hex.ScrollBlockSize` | `Geometry.ScrollBorderBlockHexes` |
| `Hex.ScrollSpeed` | `View.MapScrollSpeed` |
| `Hex.ZoomSpeed` | `View.MapZoomSpeed` |
| `Input.DisableGamepad` | `Client.DisableGamepad` |
| `ManagedScript.ClientPatchesEnabled` | `Script.ManagedClientPatchesEnabled` |
| `ManagedScript.DeepTrackEntityWrappers` | `Script.ManagedDeepTrackEntityWrappers` |
| `ManagedScript.InteropProbeOnStart` | `Script.ManagedInteropProbeOnStart` |
| `ManagedScript.InterpreterOnly` | `Script.ManagedInterpreterOnly` |
| `ManagedScript.ServerPatchesEnabled` | `Script.ManagedServerPatchesEnabled` |
| `Network.ArtificalLags` | `ClientNetwork.ArtificialLagMs` |
| `Network.ArtificalLagsJitter` | `ClientNetwork.ArtificialLagJitterMs` |
| `Network.DisableInterthreadCommunication` | `ServerNetwork.DisableInterthreadTransport` |
| `Network.ForceMetadataVersion` | `ClientNetwork.ForceMetadataVersion` |
| `Network.MoveLateCatchUpMaxMs` | `Movement.LateCatchUpMaxMs` |
| `Network.MoveLateCatchUpMinMs` | `Network.LinkDelayLateMs` |
| `Network.MovePlanJoinMaxSteps` | `Movement.PlanJoinMaxSteps` |
| `Network.MoveSyncTrace` | `Movement.SyncTrace` |
| `Network.UdpConnectRetry` | `ClientNetwork.UdpConnectRetryPeriodMs` |
| `Network.UdpConnectTimeout` | `ClientNetwork.UdpConnectTimeoutMs` |
| `Network.UdpMaxResendTimeout` | `Network.UdpMaxResendTimeoutMs` |
| `Network.UdpResendMargin` | `Network.UdpResendMarginMs` |
| `Network.UdpSendUpdateInterval` | `ServerNetwork.UdpUpdatePeriodMs` |
| `Packaging.AppIcon` | `Packaging.MsiIcon` |
| `Render.AlwaysOnTop` | `Window.AlwaysOnTop` |
| `Render.Animation3dFPS` | `Render.ModelAndParticleFPS` |
| `Render.Animation3dSmoothTime` | `Model.AnimationBlendTimeMs` |
| `Render.CritterTurnAngle` | `Model.BodyTurnThreshold` |
| `Render.EggEllipseHeightExt` | `View.EggEllipseHeightExt` |
| `Render.EggEllipseWidthExt` | `View.EggEllipseWidthExt` |
| `Render.EggTransparencyTransitionFactor` | `View.EggTransparencyTransitionFactor` |
| `Render.FixedFPS` | `Render.FrameRateCap` |
| `Render.Fullscreen` | `Window.Fullscreen` |
| `Render.HeadlessWindow` | `Window.Hidden` |
| `Render.MapMaxElevation` | `View.MapMaxElevation` |
| `Render.ModelDisableShadows` | `Model.DisableShadows` |
| `Render.ModelLayerProperties` | `Mapper.CritterLayerProperties` |
| `Render.ModelShadowBlur` | `Model.ShadowBlur` |
| `Render.RecreateClientOnError` | `Client.RecreateOnError` |
| `Render.RenderDebug` | `Render.BackendDebug` |
| `Render.SpriteHitValue` | `Render.SpriteHitAlphaThreshold` |
| `Render.WindowCentered` | `Window.Centered` |
| `Render.WindowResizable` | `Window.Resizable` |
| `Server.CollapseLogOnStart` | `ServerWindow.CollapseLog` |
| `Server.ConnectionProcessPeriodMs` | `ServerNetwork.ConnectionProcessPeriodMs` |
| `Server.CritterMovingPeriodMs` | `ServerMovement.UpdatePeriodMs` |
| `Server.DbStorage` | `DataBase.Storage` |
| `Server.LockMaxWaitTime` | `ServerWindow.LockTimeoutMs` |
| `Server.MaxServerLogLines` | `ServerWindow.MaxLogRecords` |
| `Server.MoveBridgeCatchUpMaxMs` | `ServerMovement.BridgeCatchUpMaxMs` |
| `Server.MoveBridgeReportHexes` | `ServerMovement.BridgeReportHexes` |
| `Server.MoveFinishCatchUpMaxMs` | `ServerMovement.FinishCatchUpMaxMs` |
| `Server.ServerHeight` | `ServerWindow.Height` |
| `Server.ServerPropertiesPackData` | `Server.PropertyOverlay` |
| `Server.ServerWidth` | `ServerWindow.Width` |
| `Server.SyncPeriodMs` | `Server.SyncPointPeriodMs` |
| `ServerNetwork.HandshakeTimeout` | `ServerNetwork.HandshakeTimeoutMs` |
| `ServerNetwork.InactivityDisconnectTime` | `ServerNetwork.InactivityTimeoutMs` |
| `ServerNetwork.ListenRetryDelay` | `ServerNetwork.ListenRetryPeriodMs` |
| `ServerNetwork.ListenRetryTime` | `ServerNetwork.ListenRetryTimeoutMs` |
| `ServerNetwork.LoginTimeout` | `ServerNetwork.LoginTimeoutMs` |
| `ServerNetwork.RemoteCallDisconnectTimeMs` | `ServerNetwork.RemoteCallTimeoutMs` |
| `ServerNetwork.RemoteCallWarningIntervalMs` | `ServerNetwork.RemoteCallWarningPeriodMs` |
| `ServerNetwork.WssCertificate` | `ServerNetwork.WssCertificatePath` |
| `ServerNetwork.WssPrivateKey` | `ServerNetwork.WssPrivateKeyPath` |
| `Timer.DeltaTimeCap` | `Common.DebugFrameTimeCapMs` |
| `View.DepartedMapRetainTime` | `View.DepartedMapRetainMs` |
| `View.FadingDuration` | `View.FadingDurationMs` |
| `View.HideNativeCursor` | `Window.HideNativeCursor` |
| `View.MapArrivalFrameBudget` | `View.MapArrivalFrameBudgetMs` |
| `View.ScreenHeight` | `Window.Height` |
| `View.ScreenWidth` | `Window.Width` |
| `Web.BackgroundColor` | `Packaging.WebBackgroundColor` |
| `Web.LoadingImage` | `Packaging.WebLoadingImage` |

## Changed values

| Old name | New name | Value |
| --- | --- | --- |
| `ClientNetwork.ProxyType` | `ClientNetwork.ProxyType` | `0`, `1`, `2`, `3` become `None`, `Socks4`, `Socks5`, `Http` |
| `Render.ForceOpenGL`, `Render.ForceDirect3D`, `Render.ForceVulkan`, `Render.ForceSDLGpu` | `Render.Backend` | the one that is true becomes the word `OpenGL`, `Direct3D`, `Vulkan` or `SDLGpu`; delete the lines that are false; if none is true, write `Render.Backend =`, because the bake needs the line; an empty value is the preferred backend of the platform |
| `Render.ModelQuality` | `Model.Quality` | `0`, `1`, `2`, `3`, `4` become `Fixed`, `Automatic`, `Maximum`, `Balanced`, `Performance` |
| `Client.UpdaterInfoPos` | `Updater.InfoPosition` | a negative number becomes `Top`, `0` becomes `Center`, a positive number becomes `Bottom` |
| `Render.ModelSpriteMaxTextureWidth`, `Render.ModelSpriteMaxTextureHeight` | `Model.MaxSpriteTextureSize` | one number limits both sides; take the smaller one |
| `AngelScript.OverrunReportTime`, `ManagedScript.OverrunReportTime`, `NativeScript.OverrunReportTime` | `Script.OverrunReportMs` | one number for all script backends |
| `Server.FrameTimePeriodNs` | `Server.FrameTimePeriodUs` | microseconds instead of nanoseconds: divide by 1000; the default is 1000, it was 900 nanoseconds by mistake, so write `1000` in place of `900` |
| `Render.ModelProjFactor` | `Geometry.WorldUnitPixels` | the default is 32, it was 40; write your value if the line was missing |
| `DataBase.PanicShutdownTimeout` | `DataBase.PanicShutdownTimeoutMs` | the default is 20000, it was 5000 |
| `Hex.FullscreenMouseScroll`, `Hex.WindowedMouseScroll`, `Input.ConsoleHistorySize` | the same name in the group `Mapper` | only the Mapper reads them; a game whose scripts used them declares options of its own |
| `ManagedScript.ExtraSources`, `ManagedScript.ExtraReferences` | the same name | an entry is `target,path` or `target,reference`: remove the first field, the assembly; the target is `Server`, `Client`, `Mapper` or `*` |
| `ServerNetwork.ClientPingTime` | `ServerNetwork.PingPeriodMs` | must be above 0, the server refuses to start otherwise; the same holds for `Server.FrameTimePeriodUs` |
| `Auth.UriScheme`, which the packager read for the Windows installer | `Packaging.MsiUriScheme` | copy the value; every main config needs the line, and an empty value registers no link scheme; the Engine does not refuse `Auth.UriScheme`, keep it if your scripts read it |

A setting that takes a word accepts the exact word only, with the same capital letters. An empty value means the default. The bake checks every profile and stops at an unknown word.

## Settings that are gone

| Setting | What to do |
| --- | --- |
| `Geometry.MapHexWidth`, `Geometry.MapHexHeight`, `Geometry.MapHexLineHeight`, `Geometry.MapCameraAngle` | delete the lines; scripts still read the settings, and the values come from the CMake options `FO_MAP_HEX_WIDTH`, `FO_MAP_HEX_HEIGHT` and `FO_MAP_CAMERA_ANGLE` |
| `Agent.EmbeddedIndex` | delete the line; the server gives the number to its embedded clients |
| `Animation.PreviewStateAnim`, `Animation.PreviewActionAnim` | outside the game world a model rests in the first `Anim` entry of its description: put the resting pose first |
| `View.MonitorWidth`, `View.MonitorHeight` | call `Game.GetDisplaySize()` |
| `View.DisableIndoorMask` | the mask is drawn only when a weather effect reads it |
| `Render.Sleep` | `Render.FrameRateCap = 0` means no cap and gives up the processor after every frame |
| `Render.Brightness` | the setting coloured sprites and not the whole picture; set your own effect with `Game.SetEffect`, see [effects](../content/effect-format.md) |
| `Render.DefaultParticleDrawWidth`, `Render.DefaultParticleDrawHeight` | the baked bounds of a particle system give the size |
| `Render.ForceMetal` | there was no Metal renderer |
| `Render.ForceGlslEsProfile` | desktop OpenGL always loads the `glsl` shaders, a build with OpenGL ES loads the `glsl_es` ones |
| `Geometry.MapSmoothPath`, `Geometry.MapDataPrefix`, `Geometry.CritterBlockHex` | nothing read them; declare an own setting if your scripts did |
| `Hex.ScrollFixedDt` | the step of the camera is a constant of 10 ms |
| `Audio.SoundFileExtensions` | the list is fixed: the formats that the audio baker accepts |
| `ServerNetwork.RejectUdpConnections` | write `ServerNetwork.EnableUdp = False`; clients fall back to TCP the same way |
| `Server.NoStart` | the window of the server can stop the server |
| `DataBase.JsonIndent`, `DataBase.MongoEscapeChar` | constants of the storage format, with the former defaults |
| `Agent.PortStride`, `Agent.MaxQueuedOperations`, `Agent.MaxRunningOperations`, `Agent.MaxEvents` | constants of the agent host |
| `ManagedScript.Assemblies` | one assembly is built for each role |
| `ManagedScript.TargetFramework` | the framework is the one of the bundled runtime |
| `ManagedScript.BakerDryRun` | a test passes the flag to `BakingContext` |
| `Baking.IgnoreMissingBakerWarning` | a missing baker library is a warning in the log when a bake output exists |
| `Render.HeadBone`, `Render.LegBones`, `Render.CritterBodyTurnFactor`, `Render.CritterHeadTurnFactor` | write `RotationBone <bone> <share>` in the model descriptions |
| `View.DisableFog`, `CritterView.NameOffset` | the project draws fog and names; declare own settings if you need them |

## Recipients

These groups keep their names and change the profiles that carry them.

| Group | Was | Is |
| --- | --- | --- |
| `Baking`, `ManagedScript`, `NativeScript`, `SpriteMesh` | `Common` | `Server`: only the baker reads them |
| `Mapper` | `Client` | `Mapper`: only the Mapper and the viewers read it |
| `Render` | `Common` | `Client` |

The `Packaging` and `Android` groups are written into no profile. The packager reads them from the config of the project.

## Options saved by players

A player's `LocalSettings.focfg` keeps the names of the version that wrote it. An application skips an old name in this file with a warning and starts with the default. A packaged client skips an old name on its command line in the same way,
because a player's shortcut must not stop the game. To keep the choice of the player, copy the values once when the application starts: read the old line, set the new setting, write the new line beside the old one. The old line serves an earlier
version after a rollback. It disappears when the game saves the options again.

Do it in the native [`ApplicationInitHook`](../native-extensions.md), where the settings can still change: `GlobalSettings::GetLocalConfigCachePath()` gives the directory, `CacheStorage` reads and writes the entry `LOCAL_CONFIG_NAME`,
and `SetSettingValue()` sets the value. Skip a setting whose new name already stands in the file or on the command line. `Game.SetUserConfig` does not fit: it replaces the whole file and refuses an old name.

A value that a setting does not accept is skipped as well. The exception is `ClientNetwork.ProxyType`: a number that a player saved keeps its meaning until 31 December 2027, and an unknown word fails the connection, so the client never goes past the chosen proxy.

A server, a tool and an unpackaged application stop at an old name on the command line, and every application stops at one in a config. The check leaves the Engine on 31 December 2027. After that date an old name is an unknown setting of the
project.
