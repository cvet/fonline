---
layout: default
title: Переход на новые имена настроек движка
locale: ru
document_id: engine-settings-migration
permalink: /Docs/ru/how-to/migration/engine-settings.html
---

# Переход на новые имена настроек движка
<!-- docs-translation: {"document_id":"engine-settings-migration","locale":"ru","source_path":"Docs/en/how-to/migration/engine-settings.md","source_sha256":"76af9450d8c210ea0da25073056191402a982fce042bee2429ee0324968fb22e"} -->
Версия `2026.1.308-dev` заново делит настройки движка на группы. Одна группа — один предмет и один получатель: в клиентский профиль попадают только группы `Common` и `Client`.
Имена, которых здесь нет, не изменились. Старое имя движок не принимает и печатает замену, поэтому забытая строка не потеряет значение молча.

## Порядок работы

1. **Исходное состояние.** Сохраните запечённые профили старой сборки: файлы `<конфиг>.fomain-server`, `<конфиг>.fomain-client`, `<конфиг>.fomain-embedded-server` и `<конфиг>.fomain-embedded-client`, по комплекту на главный конфиг, где `<конфиг>` — это `(Root)`, и на каждый sub-config.
2. **Имена.** Замените имена из первой таблицы в основном конфиге, в sub-config, командных строках, профилях запуска, сценариях CI и собственных инструментах. Ищите и экранированную запись `Group\.Name` в регулярных выражениях. Настройки,
   которые ваш проект объявил внутри группы движка, сохраняют имена.
3. **Значения.** Настройки из второй таблицы переведите вручную.
4. **Код.** Пишите в коде новые имена: `Settings.Window.Width` в C# и AngelScript, `Settings->Window.Width` в C++ движка, `ctx.GetSettings().Get_Window_Width()` в нативном модуле скриптов. Клиентские скрипты больше не видят настроек из групп `Server` и
   `Mapper`, а нативный код клиента прочитает там ноль в упакованном клиенте. Серверные скрипты не видят настроек из групп `Client` и `Mapper`, а `Render` теперь относится к `Client`. См. [получатели](#получатели).
5. **Запекание и сравнение.** Запеките каждый профиль и сравните его с сохранённым. Отличаться могут только строки, которые объясняют таблицы. Первое запекание после обновления — полное.
6. **Выбор игроков.** См. [ниже](#настройки-сохранённые-игроками).
7. **Уже работающие серверы.** Сравните с таблицами аргументы запуска, которые хранятся вне пакета, и замените их между остановкой старой версии и запуском новой. При первом запуске дождитесь сообщения о готовности сервера. Перед откатом
   верните старые аргументы: старая программа не знает новых имён, принимает их за настройки проекта и работает со своими умолчаниями.

Версия сетевой совместимости меняется, поэтому каждый клиент получает одно полное обновление. В сохранённых данных мира этих имён нет.

## Новые имена

| Старое имя | Новое имя |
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

## Изменённые значения

| Старое имя | Новое имя | Значение |
| --- | --- | --- |
| `ClientNetwork.ProxyType` | `ClientNetwork.ProxyType` | `0`, `1`, `2`, `3` становятся `None`, `Socks4`, `Socks5`, `Http` |
| `Render.ForceOpenGL`, `Render.ForceDirect3D`, `Render.ForceVulkan`, `Render.ForceSDLGpu` | `Render.Backend` | включённая становится словом `OpenGL`, `Direct3D`, `Vulkan` или `SDLGpu`; строки со значением false удалите; если не включена ни одна, напишите `Render.Backend =`: без этой строки запекание остановится; пустое значение означает предпочтительный backend платформы |
| `Render.ModelQuality` | `Model.Quality` | `0`, `1`, `2`, `3`, `4` становятся `Fixed`, `Automatic`, `Maximum`, `Balanced`, `Performance` |
| `Client.UpdaterInfoPos` | `Updater.InfoPosition` | отрицательное число становится `Top`, `0` — `Center`, положительное — `Bottom` |
| `Render.ModelSpriteMaxTextureWidth`, `Render.ModelSpriteMaxTextureHeight` | `Model.MaxSpriteTextureSize` | одно число ограничивает обе стороны; возьмите меньшее |
| `AngelScript.OverrunReportTime`, `ManagedScript.OverrunReportTime`, `NativeScript.OverrunReportTime` | `Script.OverrunReportMs` | одно число для всех script backend |
| `Server.FrameTimePeriodNs` | `Server.FrameTimePeriodUs` | микросекунды вместо наносекунд: разделите на 1000; умолчание 1000, было 900 наносекунд по ошибке, поэтому вместо `900` напишите `1000` |
| `Render.ModelProjFactor` | `Geometry.WorldUnitPixels` | умолчание 32, было 40; если строки не было, впишите своё значение |
| `DataBase.PanicShutdownTimeout` | `DataBase.PanicShutdownTimeoutMs` | умолчание 20000, было 5000 |
| `Hex.FullscreenMouseScroll`, `Hex.WindowedMouseScroll`, `Input.ConsoleHistorySize` | то же имя в группе `Mapper` | их читает только Mapper; игра, скрипты которой их использовали, объявляет собственные настройки |
| `ManagedScript.ExtraSources`, `ManagedScript.ExtraReferences` | имя прежнее | запись имеет вид `target,path` или `target,reference`: уберите первое поле, имя сборки; цель — `Server`, `Client`, `Mapper` или `*` |
| `ServerNetwork.ClientPingTime` | `ServerNetwork.PingPeriodMs` | должно быть больше 0, иначе сервер не запустится; то же верно для `Server.FrameTimePeriodUs` |
| `Auth.UriScheme`, из которой упаковщик брал схему для установщика Windows | `Packaging.MsiUriScheme` | скопируйте значение; строка нужна в каждом главном конфиге, пустое значение не регистрирует схему; `Auth.UriScheme` движок не отвергает, оставьте её, если её читают ваши скрипты |

Настройка, значение которой — слово, принимает только точное слово, с теми же заглавными буквами. Пустое значение означает умолчание. Запекание проверяет каждый профиль и останавливается на неизвестном слове.

## Удалённые настройки

| Настройка | Что делать |
| --- | --- |
| `Geometry.MapHexWidth`, `Geometry.MapHexHeight`, `Geometry.MapHexLineHeight`, `Geometry.MapCameraAngle` | удалите строки; скрипты по-прежнему читают эти настройки, а значения приходят из параметров CMake `FO_MAP_HEX_WIDTH`, `FO_MAP_HEX_HEIGHT` и `FO_MAP_CAMERA_ANGLE` |
| `Agent.EmbeddedIndex` | удалите строку; номер даёт сервер своим встроенным клиентам |
| `Animation.PreviewStateAnim`, `Animation.PreviewActionAnim` | вне игрового мира модель стоит в первой записи `Anim` своего описания: поставьте позу покоя первой |
| `View.MonitorWidth`, `View.MonitorHeight` | вызывайте `Game.GetDisplaySize()` |
| `View.DisableIndoorMask` | маска рисуется, только если её читает эффект погоды |
| `Render.Sleep` | `Render.FrameRateCap = 0` означает отсутствие предела и уступает процессор после каждого кадра |
| `Render.Brightness` | настройка меняла цвет спрайтов, а не всей картинки; задайте свой эффект через `Game.SetEffect`, см. [эффекты](../content/effect-format.md) |
| `Render.DefaultParticleDrawWidth`, `Render.DefaultParticleDrawHeight` | размер дают запечённые границы системы частиц |
| `Render.ForceMetal` | рендера Metal не было |
| `Render.ForceGlslEsProfile` | настольный OpenGL всегда загружает шейдеры `glsl`, а сборка с OpenGL ES — `glsl_es` |
| `Geometry.MapSmoothPath`, `Geometry.MapDataPrefix`, `Geometry.CritterBlockHex` | движок их не читал; если читали ваши скрипты, объявите собственную настройку |
| `Hex.ScrollFixedDt` | шаг камеры — константа 10 мс |
| `Audio.SoundFileExtensions` | список постоянный: форматы, которые принимает запекатель звука |
| `ServerNetwork.RejectUdpConnections` | напишите `ServerNetwork.EnableUdp = False`; клиенты так же переходят на TCP |
| `Server.NoStart` | остановить сервер можно в окне сервера |
| `DataBase.JsonIndent`, `DataBase.MongoEscapeChar` | константы формата хранения с прежними умолчаниями |
| `Agent.PortStride`, `Agent.MaxQueuedOperations`, `Agent.MaxRunningOperations`, `Agent.MaxEvents` | константы агентского хоста |
| `ManagedScript.Assemblies` | для каждой роли собирается одна сборка |
| `ManagedScript.TargetFramework` | framework задаёт встроенная среда исполнения |
| `ManagedScript.BakerDryRun` | тест передаёт признак в `BakingContext` |
| `Baking.IgnoreMissingBakerWarning` | отсутствие библиотеки запекателя при готовом результате — предупреждение в журнале |
| `Render.HeadBone`, `Render.LegBones`, `Render.CritterBodyTurnFactor`, `Render.CritterHeadTurnFactor` | напишите `RotationBone <кость> <доля>` в описаниях моделей |
| `View.DisableFog`, `CritterView.NameOffset` | туман и имена рисует проект; при необходимости объявите собственные настройки |

## Получатели

Эти группы сохраняют имена, но попадают в другие профили.

| Группа | Было | Стало |
| --- | --- | --- |
| `Baking`, `ManagedScript`, `NativeScript`, `SpriteMesh` | `Common` | `Server`: их читает только запекатель |
| `Mapper` | `Client` | `Mapper`: её читают только Mapper и программы просмотра |
| `Render` | `Common` | `Client` |

Группы `Packaging` и `Android` не попадают ни в один профиль. Упаковщик читает их из конфига проекта.

## Настройки, сохранённые игроками

`LocalSettings.focfg` на машине игрока хранит имена той версии, которая его записала. Старое имя в этом файле приложение пропускает с предупреждением и берёт умолчание. Упакованный клиент так же пропускает старое имя в своей командной строке,
потому что ярлык игрока не должен останавливать игру. Чтобы сохранить выбор игрока, один раз перенесите значения при запуске приложения: прочитайте старую строку, задайте новую настройку и допишите новую строку рядом со старой. Старая строка
нужна прежней версии после отката. Она исчезнет, когда игра снова сохранит настройки.

Делайте это в нативном [`ApplicationInitHook`](../native-extensions.md), пока настройки ещё можно менять: папку даёт `GlobalSettings::GetLocalConfigCachePath()`, запись `LOCAL_CONFIG_NAME` читает и пишет `CacheStorage`, значение задаёт
`SetSettingValue()`. Пропустите настройку, новое имя которой уже есть в файле или в командной строке. `Game.SetUserConfig` не подходит: он заменяет весь файл и не принимает старое имя.

Так же пропускается значение, которого настройка не принимает. Исключение — `ClientNetwork.ProxyType`: число, которое сохранил игрок, сохраняет смысл до 31 декабря 2027 года, а на неизвестном слове подключение завершается ошибкой, поэтому клиент никогда не идёт мимо выбранного прокси.

Сервер, инструмент и неупакованное приложение на старом имени в командной строке останавливаются, а старое имя в конфиге останавливает любое приложение. Проверка уйдёт из движка 31 декабря 2027 года. После этой даты старое имя — неизвестная
настройка проекта.
