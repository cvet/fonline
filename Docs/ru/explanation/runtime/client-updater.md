---
layout: default
title: Разделение клиентской среды выполнения и обновление
locale: ru
document_id: client-updater
permalink: /Docs/ru/explanation/runtime/client-updater.html
---
<!-- docs-translation: {"document_id":"client-updater","locale":"ru","source_path":"Docs/en/explanation/runtime/client-updater.md","source_sha256":"e14044fe1c8bef1877a7e00a8879c61609746573710e7e74a0783d21d5c02d4f"} -->
# Разделение клиентской среды выполнения и обновление

> Документация движка по переиспользуемому ABI между клиентским host и runtime,
> протоколу обновления, контракту упаковки и восстановлению после сбоев. Имена
> бинарных файлов ниже приведены как примеры. Переопределения конфигурации,
> профили пакетов и каналы распространения принадлежат встраивающему проекту.

Нативный клиент поставляется как два артефакта:

- `<client-host>.exe` - тонкое host-приложение из [ClientApp.cpp](../../../../Source/Applications/ClientApp.cpp), которое должно сохранять совместимость между версиями runtime;
- соседняя runtime-библиотека (`<client-host>.dll` в Windows, `.so` в Linux или `.dylib` в macOS) - загружаемая среда выполнения из [ClientLib.cpp](../../../../Source/Applications/ClientLib.cpp), построенная сгенерированной CMake-целью `<ProjectDevName>_ClientLib` и содержащая игровой клиентский движок.

Host загружает runtime через стабильный C ABI из
[ClientRuntimeApi.h](../../../../Source/Client/ClientRuntimeApi.h). Если загрузить
библиотеку нельзя, используется встроенный клиент, слинкованный в host.

На платформах с разделёнными host/runtime сгенерированная цель
`<ProjectDevName>_Client` зависит от `<ProjectDevName>_ClientLib`. Post-build шаг
runtime-цели копирует результат под соседнее имя, производное от имени host.
Поэтому сборка host обновляет оба артефакта, а runtime можно собирать отдельно.
Для headless-целей действует та же зависимость.

**Поддержка платформ.** Разделение host/runtime строится только для Windows,
Linux и macOS. Именно для них `CanSelfUpdateNativeModules()` возвращает `true`,
а `static_assert` в начале `ClientLib.cpp` разрешает сборку. Web, iOS и Android
получают единый самодостаточный клиент: код движка статически включён в бинарный
файл, и ветка загрузки библиотеки в `RunEmbeddedOrLoadedClient()` не выполняется.
Условие CMake находится в
[Applications.cmake](../../../../BuildTools/cmake/stages/Applications.cmake), а
Android дополнительно использует `FO_BUILD_LIBRARY` для Java-loader SDL.

Механизм обновления ресурсов и runtime общий, но поколение updater версионируется
отдельно от игровой совместимости. Поэтому уже выпущенный host может получить
будущий runtime без пересборки самого host, пока сохранён их явный ABI-контракт.

## Статус контракта

Страница является основанным на исходном коде объяснением текущего поведения
host/runtime и updater. Версия C ABI, поколение сетевого протокола и версии
манифеста, подписанного descriptor и UDP-датаграммы - явные контракты совместимости. Настройки, сгенерированные package metadata и
документированные параметры командной строки сохраняют стабильность, указанную
в их владеющих справочниках. Native-классы, helper-функции, формат cache key и
реализация staging являются внутренними деталями движка, если
[индекс публичных контрактов](../../reference/public-contract/index.md) не говорит обратного. Проект должен
фиксировать точную ревизию Engine и заново проверять пакетные payload после
изменения этих деталей.

## Серверная часть updater

Клиентский updater обслуживается авторитетным сервером. При запуске packaged
server `ServerEngine` создаёт `UpdaterBackend` из `Source/Server/UpdaterBackend.*`.
Backend сканирует клиентские resource packs и native runtime, строит descriptor
для каждой целевой платформы (подписанный, если это настроено), отвечает на запросы
частей файла сообщениями `NetMessage::UpdateFileData`, отдаёт chunks необязательному
собственному UDP-зеркалу (`UpdaterFastServer`) и хранит внешние источники, которые
серверные скрипты публикуют для артефактов каталога.

Граница владения намеренная:

- [Серверная среда выполнения](server.md) описывает размещение `UpdaterBackend`, запуск сервера и обработку соединений;
- эта страница описывает ABI host/runtime, staging, promotion и переход через restart, проверки совместимости и наблюдаемый клиентом протокол updater.

Детали протокола и host/runtime остаются здесь, а серверный lifecycle и владение
менеджерами - в разделе о серверной среде выполнения.

## Проверенные пути исходного кода

- `Source/Applications/ClientApp.cpp`
- `Source/Applications/ClientLib.cpp`
- `Source/Client/ClientMainLoop.h`
- `Source/Client/ClientMainLoop.cpp`
- `Source/Client/ClientRuntimeApi.h`
- `Source/Client/ClientRuntimeApi.cpp`
- `Source/Client/ClientSessionMarker.h`
- `Source/Client/Updater.h`
- `Source/Client/Updater.cpp`
- `Source/Client/UpdaterFastClient.h`
- `Source/Client/UpdaterFastClient.cpp`
- `Source/Client/ContentUpdateTransport.h`
- `Source/Client/ContentUpdateTransport.cpp`
- `Source/Client/Client.cpp`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Server/UpdaterBackend.h`
- `Source/Server/UpdaterBackend.cpp`
- `Source/Server/UpdaterFastServer.h`
- `Source/Server/UpdaterFastServer.cpp`
- `Source/Server/Server.cpp`
- `Source/Server/Player.h`
- `Source/Server/Player.cpp`
- `Source/Server/ServerConnection.h`
- `Source/Server/ServerConnection.cpp`
- `Source/Common/Common.h`
- `Source/Common/ContentUpdater.cpp`
- `Source/Common/ContentUpdater.h`
- `Source/Common/FileSystem.cpp`
- `Source/Common/Settings.inc`
- `Source/Common/UpdateDescriptor.cpp`
- `Source/Essentials/BaseLogging.cpp`
- `Source/Scripting/ServerGlobalScriptMethods.cpp`
- `Source/Essentials/DiskFileSystem.h`
- `Source/Essentials/DiskFileSystem.cpp`
- `Source/Essentials/Platform.h`
- `Source/Essentials/Platform.cpp`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/codegen.py`
- `BuildTools/package.py`
- `BuildTools/msicreator/createmsi.py`
- `BuildTools/tests/test_package_resource_pack.py`
- `BuildTools/tests/test_package_zip_helpers.py`
- `Source/Tests/Test_ClientRuntimeApi.cpp`
- `Source/Tests/Test_ClientUpdater.cpp`
- `Source/Tests/Test_ContentUpdateTransport.cpp`
- `Source/Tests/Test_ContentUpdater.cpp`
- `Source/Tests/Test_DiskFileSystem.cpp`
- `Source/Tests/Test_Platform.cpp`
- `Source/Tests/Test_Settings.cpp`
- `Source/Tests/Test_UpdaterBackend.cpp`
- `ThirdParty/rpmalloc/rpmalloc/rpmalloc.c`

## Владение ресурсами Managed runtime

Mono и native interop shim входят в каждое managed application, а target-specific
class libraries Managed являются resource data под `ManagedRuntime/`. До запуска
Mono backend восстанавливает payload в writable content-addressed cache и
предпочитает его sibling fallback, который используют unpackaged tools. Поэтому
unpackaged client должен использовать resource bake своего target и pointer
width: сочетание x86 client с x64 bake заставляет CoreLib читать reflection data
с неверным stride. Packaging пересобирает каждый client pack с совпадающим target
runtime, поэтому packaged artifacts уже обеспечивают пару; изменения native
Mono/shim следуют native compatibility/restart rules, а class-library changes
доставляются с ресурсами.

## Двухуровневый запуск клиента

На платформах с self-update host сначала пытается загрузить bundled runtime.
Встроенный движок в host служит fallback, если соседней библиотеки нет или она
не загружается. Это одинаково для обычного и headless-клиента. Настройка
`Client.ForceEmbeddedRuntime`, переданная в командной строке до загрузки settings,
пропускает неявную библиотеку; явный `--ClientLibPath` всё равно имеет приоритет.
Какой бы модуль ни выполнял игру, он запускает единый двухстадийный updater UI:

Перед открытием журнала нового запуска host переименовывает существующий `<client>.log` в `<client>.prev.log` внутри writable root. Поэтому журнал предыдущего сбоя или зависания остаётся доступен для диагностики. Если другой процесс удерживает старый файл и переименование не удаётся, host записывает предупреждение и продолжает работу. Сохраняется один предыдущий запуск, а не архив журналов.

```text
<client-host> (host)
    │
    │  1. Resolve runtime path (`GetClientRuntimeLivePath()` from current exe name; a client with a
    │     writable root may select a persisted runtime bootstrap; --ClientLibPath overrides both)
    │  2. ApplyStagedBinaryUpdate(<runtime>) — promote pending `<runtime>-staging` over `<runtime>`
    │     (also recovers a crashed-mid-update install on first boot)
    │  3. platform::load_pinned_module(<runtime>) → FO_QueryClientRuntimeExports(...)
    │  4. Validate ClientRuntimeExports.Metadata (ABI; compatibility only when explicitly requested)
    │
    ▼
<live runtime module>                 ─── the running module (loaded DLL by default; host module on fallback / ForceEmbeddedRuntime)
    │
    │  RunClientRuntime: InitApp → resource Updater (UI) → ClientEngine → MainLoop
    │  If resource updater reports compat outdated and platform supports self-update:
    │     stage 2: binary Updater (UI) writes or verifies the module at `<runtime>-staging` / `<runtime>`
    │     return ClientRuntimeResult { ReloadRequested, RequestedRuntimePath = <runtime> }
    │
    └─► returns ClientRuntimeResult (Shutdown / ReloadRequested / FatalError)

No sibling DLL / it fails to load, or ForceEmbeddedRuntime is set:    ─── embedded fallback
    RunEmbeddedClient runs the same frame (ClientFrame) in the host module. After it
    signals ReloadRequested, the host tears down its own Application instance and goes
    to the restart step below.

Restart step (taken on either Case after ReloadRequested) — PromoteStagedReloadForRestart:
    The runtime has already published the update and started a new process, or asked the user to restart.
    The host repeats the publication: it runs ApplyStagedBinaryUpdate(RequestedRuntimePath), renaming `<runtime>-staging` over `<runtime>`
    when a staged file exists (rollback through `<runtime>.fobackup`). With a writable root it then persists
    that absolute runtime path in the bootstrap selector and EXITS. The update is applied on the
    next launch, which resolves the selector before settings and loads the promoted runtime as its
    single InitApp. The update is not applied in-process. See "Self-update applies in a new process"
    below for why.
```

`ApplyStagedBinaryUpdate` идемпотентен: при отсутствии `<live>-staging` он
возвращает `true` и ничего не меняет. Один код поэтому обслуживает восстановление
после падения на старте и promotion при выходе после обновления.

Встроенный клиент выполняется в двух случаях:

- bundled runtime не загрузился; при явном `--ClientLibCompatibilityVersion` fallback разрешён только при совпадении с встроенным `FO_COMPATIBILITY_VERSION` host;
- `Client.ForceEmbeddedRuntime` передан без явного `--ClientLibPath`, поэтому host сразу выбирает embedded path.

Если DLL уже выполнялась, fallback невозможен. Недопустимый результат от неё считается `FatalError`, и host
завершается: запущенные ею копии engine остаются в процессе, и второй набор рядом с ними небезопасен.

`RunEmbeddedOrLoadedClient` использует условие
`requested_runtime.ExplicitPath || (!ForceEmbedded && CanSelfUpdateNativeModules(...))`
как для обычной, так и для headless-цели. Неявный bundled path рядом с executable
вычисляется под тем же capability guard: у Android и iOS нет пригодного
executable path для загружаемого sibling module. Поскольку runtime выбирается раньше
обычного чтения конфигурации, `Client.ForceEmbeddedRuntime` должен прийти как
`--Client.ForceEmbeddedRuntime`; значение только из `.fomain` или SubConfig не влияет на
этот pre-init выбор.

Загруженную по live path DLL нельзя безопасно заменить и снова загрузить в том
же процессе. Поэтому host только продвигает staged-файл и завершается. Новый
runtime получает ровно один `InitApp` уже в следующем процессе.

Обычная загрузка bundled DLL специально не сравнивает игровую compatibility
строку runtime со встроенной строкой старого host. Host в установленном клиенте
заморожен, а runtime обновляется; такое сравнение отвергало бы правильный новый
модуль. `--ClientLibCompatibilityVersion <version>` включает строгую проверку
только для тестов и явных probes. При несовпадении embedded fallback запрещён,
чтобы host не скрывал ошибку переходом на старый встроенный код.

Диагностика handoff пишется в обычный `<host>.log` через `logging::write`. Host создаёт
global data вызовом `global_data::create()`, открывает лог с truncation через
`logging::to_file(log_path, false)`, а затем держит дескриптор открытым во время вызова
runtime DLL. Host и DLL содержат независимые экземпляры engine global data и
собственные `std::ofstream`, но разделяют файл без exclusive lock. Каждый write
сначала выполняет seek-to-end (`write_sync`), поэтому записи не перетирают друг друга. Runtime
передаёт `AppInitFlags::AppendLogFile` в `InitApp`. Самые ранние строки
`FO_QueryClientRuntimeExports` и `RunClientRuntime` до создания global data DLL
могут попасть только в stdout, но host уже записывает полный load/accept/enter
handoff, а после `InitApp` runtime продолжает тот же файл.

После `ReloadRequested` embedded-модуль уничтожает `Application` через `ResetApp()`, а затем host
продвигает staged runtime и завершается. Игрового окна к этому моменту уже нет; следующий процесс
загружает продвинутую DLL и создаёт своё.

Runtime из DLL также освобождает `App` перед возвратом в host, поэтому SDL windows, renderers и другие
frontend-ресурсы закрывает создавший их модуль. Оба пути вызывают `ApplicationShutdownHook()`; проект
использует hook для остановки process-global интеграций, например crash handler. Затем DLL разрушает свои
global data, и ни один её поток не работает, когда host завершается. Host никогда не выгружает DLL, даже
отвергнутую: `platform::load_pinned_module` оставляет её в памяти, потому что её статическая инициализация
уже зарегистрировала в ней callbacks всего процесса.

Runtime из DLL записывает стадию завершения в session marker внутри writable root. Следующий запуск читает
его и сообщает о прежнем клиенте, который не закончил выход или ещё работает. Marker и имена журналов описаны
в [Лог-файлах среды выполнения и инструментов](../../reference/runtime/log-files.md).

### Self-update применяется в новом процессе

Native self-update не применяется внутри текущего процесса. Когда updater подготовил
native-модули, `SyncClientResources` из
[ClientMainLoop.cpp](../../../../Source/Client/ClientMainLoop.cpp) публикует их
(`PublishStagedClientRuntime` выполняет `ApplyStagedBinaryUpdate` и записывает selector
клиента с writable root), снова запускает тот же исполняемый файл с той же командной
строкой (`RelaunchClient` из
[ClientRelaunch.cpp](../../../../Source/Client/ClientRelaunch.cpp)) и завершается.
Runtime возвращает `ReloadRequested`, а `PromoteStagedReloadForRestart` из
[ClientApp.cpp](../../../../Source/Applications/ClientApp.cpp) повторяет идемпотентную
публикацию и завершает host. Новый процесс загружает обновлённый модуль как
единственный `InitApp`. При изменении конфигурации движка (`SettingsRestartRequired`)
перезапуск такой же, но без публикации.

- **Перезапуск выполняет runtime, а не host.** Установленные host не обновляются, и
  перезапуск внутри host до них бы не дошёл. Первое же обновление, скачанное runtime
  с этим кодом, применяется само.
- **Передача.** Новый процесс получает переменную окружения `FO_CLIENT_RELAUNCH` с
  идентификатором и временем запуска прежнего, а `WaitForRelaunchingClient` до 15 секунд
  ждёт его выхода, прежде чем открыть общие файлы. Host ждёт до открытия журнала. Runtime
  ждёт ещё раз перед `InitApp` ради прежних host, которые этого не умеют. Такой host
  открывает журнал, пока его держит старый процесс, поэтому предыдущий журнал может не
  сохраниться.
- **Предел.** Та же переменная считает перезапуски подряд, вход в игру сбрасывает счёт.
  После трёх клиент останавливается: обновление явно не применяется.
- **Приглашение.** Если предел достигнут, публикация не удалась или платформа не может
  запустить процесс, `Updater::ShowRestartPrompt` оставляет экран обновления с просьбой
  перезапустить клиент, пока его не закроют. Если во встроенном шрифте нет нужных букв,
  текст показывает системное окно.

У headless-клиента нет ожидающего пользователя, поэтому он не перезапускается и не
показывает приглашение, а сразу возвращает результат, после чего host продвигает файл и
выходит. Нужна именно проверка `App->IsHeadless()` во время работы, так как
`FO_HEADLESS_APP` относится к app-target и не задаётся при компиляции `ClientLib`.

Перезагрузка внутри процесса небезопасна по двум независимым причинам:

1. **Устаревший модуль.** Загруженный runtime остаётся в памяти до конца процесса. Повторная загрузка того же
   пути `<live>` после замены файла вернёт прежний модуль, и runtime фактически не обновится.
2. **Второй `InitApp`.** `InitApp`
   ([Frontend/ApplicationInit.cpp](../../../../Source/Frontend/ApplicationInit.cpp)) защищён статическим
   `std::once_flag` модуля и `FO_STRONG_ASSERT(first_call)`. Даже для другого модуля второй `InitApp` в том же
   процессе падает при повторной инициализации SDL: не создаётся окно, а аудиопоток прежнего `App` обращается к
   разрушенному состоянию.

Новый процесс загружает продвинутый runtime как первый и единственный `InitApp`, а его compatibility уже
совпадает с server, поэтому он синхронизирует ресурсы и входит в игру без нового staging.

Host никогда не доставляется через updater, поэтому дефект в нём не исправит ни server, ни обновление DLL:
такому клиенту нужна ручная переустановка полного пакета. Границу безопасности образуют две проверки версии.
Server отвергает клиента другого поколения updater до передачи native-модулей, а host не загружает runtime с
другим host/runtime ABI.

Для клиента с writable root после promotion host проверяет, что путь абсолютный,
basename совпадает с runtime и отсутствуют newline/NUL, и записывает путь в selector
`<writable root>/<runtime><ext>.path`. При следующем старте host с тем же writable root
читает selector до settings и принимает его, если существует live или staging файл.
Некорректный selector не блокирует запуск, а возвращает клиента к runtime из install
directory. Portable-клиент selector не использует.

## Интерфейс командной строки host

```text
<client-host>                                                           # bundled runtime, default compatibility
<client-host> --ClientLibPath <path>                                    # explicit runtime, default compatibility
<client-host> --ClientLibPath <path> --ClientLibCompatibilityVersion <ver>  # explicit runtime, no embedded fallback if ver != built-in
```

Имя bundled runtime вычисляется из basename текущего executable функцией
`GetCurrentClientRuntimeLibraryName()`, с fallback на `FO_DEV_NAME`, если
`platform::get_exe_path()` недоступен. Live path равен
`GetClientRuntimeLivePath() = <exe_dir>/<library_name><ext>`, а platform extension
даёт `GetClientRuntimeLibraryExtension()`. Поэтому переименованные или параллельные host
получают свои sibling runtime (`MyAlt.exe` и `MyAlt.dll`) без config patch.
Сгенерированная runtime-цель также копирует canonical output под host-derived
alias, чтобы unpackaged build использовал тот же путь.

## ABI среды выполнения

[ClientRuntimeApi.h](../../../../Source/Client/ClientRuntimeApi.h) - единственный
контракт между host и runtime. Обе стороны согласуют:

- `FO_CLIENT_RUNTIME_HOST_ABI_VERSION = 3`; версия меняется при изменении layout структур или обязательного lifecycle host, а ABI 3 закрепляет promote-and-exit и отклоняет ABI 2;
- `ClientRuntimeMetadata` с именем runtime, build hash и игровой compatibility version;
- `ClientRuntimeExports`, возвращаемый `FO_QueryClientRuntimeExports(host_abi_version, *exports)`;
- `ClientRuntimeResult` со значениями `Shutdown`, `ReloadRequested` и `FatalError`.

После staging runtime выставляет `ResultKind = ReloadRequested` и заполняет
`RequestedRuntimePath`. Host не загружает этот путь снова в текущем процессе:
он продвигает staged-файл, выходит и оставляет загрузку следующему запуску.

Runtime пишет новый модуль как `<live>-staging`, где `<live>` равен
`Updater::GetRuntimeLivePath()` и включает platform extension. Для portable это
`<exe_dir>/<runtime-name>.dll`, для installed -
`<UserWritablePath>/<runtime-name>.dll`. После полного download и проверки hash
updater пытается немедленно заменить live-файл; если он locked, staging остаётся
до прохода host. `RequestedRuntimePath` всегда обозначает итоговый live path, а
не staging. Rename выполняется через `MakeClientRuntimeStagingPath`, после чего
host выходит, и модуль загружает только новый процесс.

**Авторизация staged runtime.** Если задана `Network.UpdateManifestSignatureRequired`, а staged-файл является самим runtime, updater до попытки promotion записывает рядом точную копию проверенного [подписанного descriptor](#подписанный-конверт-descriptor) как `<live>-staging.auth` (`MakeClientRuntimeAuthorizationPath`). Если запись не удалась, staged-файл удаляется и обновление завершается ошибкой; успешная немедленная замена удаляет sidecar. Promotion, отложенный до host, защищён trust root, заданным при компиляции host. Host, собранный с `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED=1`, читает sidecar и доверяет перечисленным через запятую записям `key-id:public-key-hex` из `FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS` (хотя бы одной, без повторяющихся id) с нижней границей `FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE`. Ключи `FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS` добавляются, только если host не packaged или собран с `FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS=1`; этот переключатель нужен для публичного тестового ключа в packaged-тестах без секретов и в release-сборках должен оставаться выключенным. Затем `VerifyContentUpdateStagedBinaryAuthorization` требует, чтобы конверт называл точный binary target host и содержал запись `ClientBinaries`, имя которой совпадает с локальным или packaged именем файла runtime, а размер и SHA-256 - со staged-файлом.

При отказе host пишет `Client runtime: staged DLL authorization rejected for <path>`, удаляет staged DLL, её sidecar `.auth` и staged-компаньоны `.pdb` и продолжает работу с доверенным live runtime; неудачным promotion считается только неудачное удаление. Host удаляет `.auth` после успешного promotion или когда staged-файла нет. Он проверяет скомпилированный минимум, а не сохранённое состояние защиты от отката, потому что выполняется раньше заменяемых settings и кода runtime. Engine CMake не определяет эти макросы (проверка выключена, списки ключей пусты). Держите макрос host и настройку runtime согласованными: host, требующий авторизации, отбрасывает каждый staged runtime без sidecar, и следующий запуск скачивает его снова. Замороженный host не сможет получить новые ключи, поэтому при компиляции в него нужно включить все ключи, которым будут доверять его settings. Runtime выполняет ту же проверку со своими скомпилированными macros, когда публикует обновление перед автоматическим перезапуском.

**Изоляция модуля Linux.** Runtime `.so` должен загружаться через `dlopen`, даже
когда host экспортирует собственные символы движка через `-rdynamic`. Поэтому
`AddSharedApplication` в
[Build.cmake](../../../../BuildTools/cmake/helpers/Build.cmake) связывает engine
runtime с `-Wl,-Bsymbolic`: global data, allocator и logging разрешаются внутри
модуля, а не в копии host. Во всех конфигурациях без санитайзера тот же макрос
добавляет `-Wl,-z,defs`: символ, которого в модуле нет, останавливает линковку, а
не привязывается к копии host. Кроме того, `(FOnline Patch)` в vendored rpmalloc не
навязывает initial-exec TLS для Linux; иначе `dlopen` может завершиться ошибкой
`cannot allocate memory in static TLS block`. C ABI копирует строки на границе,
поэтому владение allocation остаётся внутри создавшего её модуля.

**Native update не несёт символов.** Client-side filter работает только в
binaries mode, когда runtime действительно обновляется, и принимает файл
`UpdateFileTarget::ClientBinaries`, basename которого равен `<runtime_name>` или
начинается с `<runtime_name>.`. Server payload содержит только stripped runtime
library, поэтому рядом с ней ничего не staged, а клиент с актуальным runtime не
получает native-файлов. Unstripped binaries и PDB каждой распространяемой client
build остаются в каталоге `ClientSymbols/` server package (см. «Упаковка» ниже);
stripped client сообщает module offsets, которые
[`symbolize_stack.py`](../../reference/helper-cli/commands.md#entry-helper-cli-symbolize-stack-3fc5a73901)
разрешает по этому каталогу.

## Протокол updater

Протокол версионируется константой `FO_UPDATER_VERSION = 6` из
[Common.h](../../../../Source/Common/Common.h). Поколение меняется при изменении
wire format или когда lifecycle старого updater/host больше нельзя безопасно
продолжать. Эта генерация требует защищённый канал до любого сообщения updater;
клиент без канала не может обновить себя через него. Сервер отвергает его открытый поток без ответа, поэтому игроку нужно установить актуальный полный клиент. Все сообщения между updater и игровым сервером идут внутри защищённого канала. Байты файлов вне канала получают два необязательных ускорителя: [быстрое UDP-зеркало](#быстрая-передача-по-udp) и [внешние транспорты распространения](#внешние-транспорты-распространения). Им не доверяют: клиент принимает их байты только после сверки с hashes descriptor, полученного по каналу. Игровая
`Settings.CompatibilityVersion` независима. Это дайджест разобранных объявлений codegen (`FO_COMPATIBILITY_VERSION`), поэтому она меняется при изменении этих объявлений, а не с каждой сборкой.

Форматы descriptor имеют собственные версии в [ContentUpdater.h](../../../../Source/Common/ContentUpdater.h): манифест - `ContentUpdateManifestVersion = 6` (`FUPD`), подписанный конверт - `ContentUpdateSignedDescriptorVersion = 1` (`FUSG`), UDP-датаграмма - `ContentUpdateDatagramVersion = 2` (`UUPD`). Клиент отвергает любую другую версию как невалидный descriptor или датаграмму, поэтому меняйте их вместе с поколением updater: тогда старый клиент получит `updater_outdated`, а не descriptor, который он не может разобрать.

### Handshake

| Направление | Поле | Тип | Назначение |
|-------------|------|-----|------------|
| client → server | `CompatibilityVersion` | `string` | игровая совместимость |
| client → server | `MetadataVersion` | `string` | версия запечённых metadata; empty, пока у updater нет собственных ресурсов |
| client → server | `updater_version` | `uint32` | `FO_UPDATER_VERSION` |
| client → server | `binary_target` | `string` | например, `Windows-win64` или `Android-arm64` из `GetCurrentBinaryUpdateTargetName()` |
| server → client | `compatibility_outdated` | `bool` | несовпадение игровой версии |
| server → client | `updater_outdated` | `bool` | несовпадение `FO_UPDATER_VERSION`, протокол непригоден |
| server → client | `metadata_outdated` | `bool` | client resources запечены из другой ревизии |
| server → client | `MetadataVersion` | `string` | версия metadata, которую сейчас использует server |

Всё рукопожатие и обновление проходят внутри аутентифицированного [защищённого канала](../authority-and-networking/#защищённый-канал). Поколение 6 передаёт манифест версии 6, при необходимости внутри подписанного конверта, с SHA-256 каждого файла, внешними источниками и их report tickets и таблицами сегментов для быстрой передачи, вместе с заголовками пакетов `.fores` и запросами ограниченных диапазонов из поколения 5. Старые поколения не могут интерпретировать такой descriptor; несовместимый клиент должен получить новый полный пакет. После установления канала `updater_outdated == true` фатален для соединения; `compatibility_outdated == true` блокирует игру, но updater ещё может доставить ресурсы и native module.

`metadata_outdated == true` означает, что binaries совпадают, а baked data — нет.
Server и client обязаны использовать metadata из одной bake, потому что entity
payload адресует properties по registration order этих metadata. Несовпадение —
дефект build или deployment, а не поддерживаемый compatibility mode; см.
[Версию metadata](../../reference/metadata/#версия-metadata).

Updater не позволяет запустить client engine с несовместимыми данными:

1. Сначала он подключается, сообщает версию текущих packs (empty при fresh install)
   и синхронизирует все объявленные файлы.
2. Затем он повторно читает версию локальных packs. Если она не совпадает с
   server, updater возвращает `UpdaterResult::MetadataMismatch`, а `ClientEngine`
   не создаётся. Unpackaged dev server без distributed resources нечего проверять,
   поэтому он пропускает этот шаг.
3. Только после проверки создаётся client и отправляет собственный handshake.

Если server redeploy произошёл между sync и client handshake, server сообщает
новое несовпадение, client выбрасывает `ResourcesOutdatedException`, а host снова
запускает sync. Unpackaged client не имеет updater и сообщает mismatch через
обычный exception path.

Повреждённый pre-handshake payload, который не декодируется из buffer, считается
невалидными handshake data. Сервер пишет warning с remote endpoint и выполняет
hard disconnect без exception stack trace. Ошибки decode после handshake идут
через обычный exception-reporting path.

### Начальные данные

`InitData` отправляется один раз после успешного handshake: длина descriptor (`uint32`), bytes descriptor, global properties и synchronized time. Оба читателя, `Updater::Net_OnInitData` и проверка актуальности игрового клиента `ClientEngine::Net_OnInitData`, отвергают объявленную длину больше `ContentUpdateMaxDescriptorSize` (64 MiB + 256 bytes) или выходящую за пределы полученного сообщения ещё до выделения буфера. Пустой descriptor означает, что сервер ничего не распространяет, как unpackaged dev server: resource pass завершается, а binaries pass сообщает `ServerMissingNativeUpdate`.

При `Network.UpdateManifestSignatureRequired = True` descriptor является [подписанным конвертом](#подписанный-конверт-descriptor) вокруг [манифеста](#формат-манифеста); при значении движка по умолчанию `False` это сам манифест. Updater разбирает и проверяет весь descriptor до обработки любой записи, поэтому повреждённый или недоверенный descriptor ничего не меняет на disk. Ошибка пишет `Invalid content update descriptor: <reason>` и завершает updater с `Failed`. Игровой клиент повторяет проверку, а в packaged-режиме сверяет каждый объявленный resource pack с локальным и для устаревшего выбрасывает `ResourcesOutdatedException`.

Общие gameplay-resource entries входят в descriptor любого target. Записи `UpdateFileTarget::ClientBinaries` добавляются только для `binary_target` из handshake; запись конкретного target заменяет общую запись с тем же target и путём, поэтому платформа может поставлять собственную сборку resource pack. Затем client фильтрует binary entries по basename runtime, полученному из host. Поэтому `<client-host>.exe` выбирает `<client-host>.dll`, а `<alternate-host>.exe` - `<alternate-host>.dll`, даже если CPU/OS target один. Resource entry, заголовок пакета которой противоречит размеру или hash, и любая запись, имя которой нельзя разместить внутри выходного каталога, завершают обновление ошибкой.

### Подписанный конверт descriptor

Конверт (`SignContentUpdateManifestDescriptor` / `VerifyContentUpdateManifestDescriptor`) устроен так:

| Поле | Тип | Значение |
|------|-----|----------|
| `signature` / `version` | `uint32` / `uint16` | `ContentUpdateSignedDescriptorSignature` (`FUSG`) / `ContentUpdateSignedDescriptorVersion = 1` |
| `key_id` | `uint32` | ненулевой id, выбирающий один доверенный публичный ключ |
| `release_sequence` | `uint64` | ненулевой номер выпуска; сравнивается с настроенным минимумом и наибольшим локально принятым выпуском |
| `binary_target` | `uint16` длина + bytes | target из handshake, например `Windows-win64`, не длиннее 64 bytes; пуст только у descriptor без native-файлов |
| `manifest_size`, `manifest` | `uint32` + bytes | от 1 byte до 64 MiB точных bytes манифеста |
| `ed25519_signature` | 64 bytes | подпись Ed25519 всех предшествующих bytes |

Проверка идёт в таком порядке: границы размера и заголовок, нулевой или меньший минимума номер выпуска, неизвестный key id, подпись и затем сам манифест. Target конверта должен совпадать с `GetCurrentBinaryUpdateTargetName()` клиента. Единственное исключение - пустой target у манифеста без записей `ClientBinaries`: так сервер подписывает общий descriptor только с ресурсами и отдаёт его target без native payload. Поэтому манифест с native-кодом никогда не совпадает с wildcard, как и авторизация staged runtime.

Сервер читает `ServerNetwork.UpdateManifestSigningKey` как `key-id:public-key-hex:private-seed-hex`, а клиенты читают каждую запись `Network.UpdateManifestTrustedPublicKeys` как `key-id:public-key-hex`. Key id - ненулевое десятичное `uint32`; публичный ключ Ed25519 и private seed - по 64 шестнадцатеричных символа в любом регистре. При обязательной подписи загрузка каталога завершается `UpdaterException`, если signing key отсутствует или повреждён, `ServerNetwork.UpdateManifestReleaseSequence` не положителен, доверенная запись некорректна или повторяет id либо id и публичного ключа signing key нет в доверенном наборе. Клиент считает ошибкой descriptor некорректную или повторяющуюся доверенную запись и неположительный `Network.UpdateManifestMinimumReleaseSequence`.

После проверки updater и игровой клиент записывают выпуск в состояние защиты от отката через `AcceptContentUpdateReleaseSequence`. Состояние хранится в `UpdaterTrust/` под `Common.UserWritablePath` как markers `release-<N>.accepted` с содержимым `FONLINE_CONTENT_UPDATE_TRUST_V1` и номером. Под `acceptance.lock` (эксклюзивное открытие в Windows, `flock` в POSIX) функция находит наибольший корректный marker:

- равный ему выпуск принимается без записи;
- меньший выпуск отвергается (`Content update release sequence was rolled back or could not be persisted`);
- больший выпуск публикуется через уникальный pending-файл, flush, атомарный rename и, в POSIX, sync каталога.

Marker, имя которого разбирается, а содержимое нет, переименовывается в `.release-<N>.accepted.corrupt-<pid>-<n>` и игнорируется; нераспознанные имена тоже игнорируются. Ошибка lock, чтения или записи отвергает descriptor, поэтому при нечитаемом состоянии доверия обновление отклоняется. Portable-клиент хранит `UpdaterTrust/` относительно рабочего каталога; новый каталог снова начинает с настроенного минимума.

### Формат манифеста

Манифест (`SerializeContentUpdateManifest` / `DeserializeContentUpdateManifest`) начинается с полей:

| Поле | Тип | Значение |
|------|-----|----------|
| `signature` / `version` | `uint32` / `uint16` | `ContentUpdateManifestSignature` (`FUPD`) / `ContentUpdateManifestVersion = 6` |
| `catalog_generation` | `uint64` | generation серверного каталога; его повторяют отчёты об источниках |
| `fast_update_enabled` | `uint8` | `0` или `1`; сервер разрешает быструю UDP-передачу для этого descriptor |
| `self_hosted_server_enabled` | `uint8` | `0` или `1`; справочный флаг собственного зеркала сервера; клиенты используют только список endpoints |
| `session_id` | `uint32` | ненулевой id сессии быстрой передачи для каталога; различает каталоги и не является секретом |
| `chunk_size` | `uint32` | размер chunk быстрой передачи; от 1 до 61 440 bytes, если быстрая передача включена |
| `segment_size` | `uint32` | bytes, которые покрывает один hash сегмента; целое число chunks, не больше 4 MiB, если быстрая передача включена |
| `endpoints` | `uint32` число + `{ uint16 длина + host, uint16 port, int32 priority }` | не больше 64 UDP-зеркал; host не длиннее 255 bytes, port ненулевой |
| `files` | `uint32` число + записи | не больше 65 536 |

Каждая запись файла:

| Поле | Тип | Значение |
|------|-----|----------|
| `file_index` | `uint32` | назначенный сервером индекс, уникальный в манифесте; используется в `GetUpdateFile`, UDP-запросах и отчётах об источниках |
| `name` | `uint16` длина + bytes | client-relative path от 1 до 1024 bytes |
| `size` | `uint64` | полный размер файла |
| `hash` | `uint64` | `PackHash` из заголовка базы `.fores` для ресурсов; FNV-1a всего файла для native payload |
| `sha256` | 32 bytes | SHA-256 всего файла, окончательная проверка приёмки |
| `target` | `UpdateFileTarget` (`uint8`) | `ClientResources` или `ClientBinaries` |
| `pack_header` | семь `uint64`, два `uint32`, два `uint16` | заголовок базы `.fores`: `PackHash`, `ContentHash`, диапазоны каталога и данных, codec, число записей и версия; нули для native payload |
| `segment_hashes` | `uint32` число + значения `uint64` | FNV-1a каждого сегмента быстрой передачи; ровно по одному на сегмент при включённой быстрой передаче, иначе пусто; не больше 1 048 576 |
| `sources` | `uint32` число + записи | не больше 16 [внешних источников](#внешние-транспорты-распространения) |

Источник содержит `provider`, `source_key`, `transport` и `locator` как `uint16` длина + bytes, затем `int32` priority, `int64` expiry и 16-байтный report token. Идентификаторы состоят из 1-64 символов `[A-Za-z0-9._-]` и начинаются с буквы или цифры. Locator - непрозрачная строка от 1 byte до 8 KiB без управляющих символов. Expiry - неотрицательное значение `Game.SynchronizedTime` в миллисекундах; ноль означает отсутствие срока. Пара `(provider, source_key)` уникальна в пределах файла, а сериализованные источники одного файла занимают не больше 64 KiB. Provider `fonline` в любом регистре и с любым суффиксом `fonline.` зарезервирован за доставкой движка. Источники хранятся в каноническом порядке: по убыванию priority, затем по provider, key, transport, locator и expiry.

Строки не могут быть пустыми, флаги принимают только `0` или `1`, targets должны быть известны. Имена файлов должны быть относительными нормализованными путями: без начального разделителя, обратной косой черты и двоеточия, без пустых компонентов, `.` и `..`. Лишние bytes в конце отвергаются. Сервер применяет те же проверки при сериализации манифеста, поэтому нарушение срывает построение каталога. Размером сегмента сервер берёт наибольшее целое число chunks, которое помещается в 1 MiB, поэтому таблицы сегментов занимают около 8 bytes на MiB файлов: пакет в 600 MB добавляет к каждому рукопожатию меньше 5 KB. От `Network.FastUpdateChunkSize` таблицы зависят только этим округлением.

### Внешние транспорты распространения

Внешняя доставка - слой ускорения, а не замена игрового канала. Серверные скрипты прикрепляют готовый источник к артефакту текущего каталога (см. [backend](#серверная-сторона-updaterbackend)); до этого манифесты не содержат источников, и клиенты используют прежние маршруты. Регистрация, обновление, удаление или истечение источника, как и сбой provider, никогда не убирают артефакт из `GetUpdateFile`.

Для каждого файла updater пробует по порядку:

1. внешние источники манифеста по priority;
2. [быстрый UDP-путь](#быстрая-передача-по-udp), если он применим и надёжной частичной загрузки нет;
3. игровой канал: маршрут каталога и диапазонов `.fores`, если локальная база читается, иначе весь файл через `GetUpdateFile`.

Внешний или быстрый маршрут скачивает весь артефакт, даже если маршрут диапазонов передал бы меньше.

Клиентские gameplay-скрипты не могут реализовать транспорт: updater работает до `ClientEngine` и до того, как ресурсы с этими скриптами станут актуальны. Вместо этого проект реализует native engine hook `SetupContentUpdateTransportsHook(ContentUpdateTransportRegistry&, GlobalSettings&)`; без объявления `///@ EngineHook` codegen создаёт пустую заглушку. Каждый экземпляр `Updater` владеет своим реестром и вызывает hook из конструктора, поэтому встроенные клиенты и параллельные экземпляры движка изолированы. Если hook выбрасывает исключение, сессия остаётся без внешних транспортов (`External updater transports are unavailable for this session: setup failure`).

`ContentUpdateTransportRegistry::Register` отвергает пустое имя, пустую factory и повторное имя. Factory получает `ContentUpdateTransportRequest` с источником, описанием файла и путём кандидата. Она возвращает `ContentUpdateTransportDownload`, который updater ведёт через `Process`, опрашивает через `GetStatus` (`InProgress`, `Succeeded`, `Failed`) и `GetDownloadedBytes` и останавливает через `Cancel`. Детали протокола, например HTTPS ranges, redirects или реализация torrent, принадлежат транспорту; движок оставляет за собой порядок источников, окончательную проверку целостности, promotion и fallback.

Updater пропускает источник, если его provider или transport уже отказал в этой сессии либо его expiry ненулевой и не позже synchronized time. Имя транспорта без зарегистрированной factory пропускается до конца сессии (`External updater skipped unsupported transport ...`). Factory, выбросившая исключение, отключает свой provider на сессию, а factory, вернувшая null, отказывается только от этого источника. Транспорт пишет только в выбранный движком файл-кандидат `~<name>.__external.<source_index>` рядом с надёжным temp-файлом `~<name>` и не может продвинуть файл.

При `Succeeded` updater проверяет точный размер и SHA-256, перемещает кандидата на место `~<name>` (заменяя надёжную частичную загрузку) и завершает файл обычным путём без повторного вычисления SHA-256: FNV или `PackHash`, затем замена ресурса или native staging. Ошибка на этом этапе прерывает обновление. При `Failed`, исключении из `Process` или несовпадении размера либо SHA-256 updater удаляет кандидата и открывает circuit сессии для provider, так что его оставшиеся источники сразу пропускаются для этого и следующих файлов. Затем выбор продолжается со следующего кандидата. Логи (`External updater started/completed/failed for '<file>' from provider '<p>' source '<k>'`) никогда не содержат locator, в котором могут быть подписанные query-данные.

После проверенного успеха или окончательной ошибки клиент отправляет `NetMessage::ReportUpdateSource`: `catalog_generation` (`uint64`), индекс файла (`int32`), 16-байтный report token источника и результат `uint8` (`Success`, `TransportFailure` или `IntegrityFailure`). Locator, текст provider, текст ошибки и локальные пути не передаются, а при нулевом generation или пустом token отчёт не отправляется вовсе. Сервер персонализирует tokens для каждого соединения. Каждый handshake updater начинает ненулевую feedback session, а каждый token - это HMAC-SHA-256, усечённый до 16 bytes, от id сессии, catalog generation, id файла и всех полей источника на случайном секрете процесса. Недопустимое значение результата разрывает соединение с `UpdaterError`. Token, уже использованный в этом соединении или сверх 256 запоминаемых соединением, игнорируется. Затем backend требует текущий generation, совпадение пересчитанного token и неистёкший источник.

Отчёты носят **только рекомендательный характер**. При `ServerNetwork.UpdateSourceFeedbackEnabled` сервер ведёт для каждого источника окно с последним результатом не более 256 различных отправителей. Ключом служит remote host, поэтому повторные подключения с одного адреса учитываются один раз. Когда отчитались хотя бы `UpdateSourceFeedbackMinReports` hosts, а доля отказов достигла `UpdateSourceFeedbackFailurePercent`, сервер пишет одно предупреждение за окно (`Content update source '<provider>'/'<key>' file <id> reached <failures>/<total> distinct-client failures; ...`) и, тоже один раз за окно, вызывает событие `Game.OnContentUpdateSourceDegraded(generation, fileId, provider, sourceKey, failureCount, reportCount)`. Сам движок из-за отчётов никогда не меняет источники каталога, не фильтрует descriptors и не подавляет provider: каждый клиент уже выполнил локальный fallback, а будущие клиенты продолжают получать источник, пока publisher не удалит или не обновит его либо он не будет удалён по истечении срока. Отчёты приходят от клиентов, поэтому обработчику следует считать событие поводом проверить источник со стороны сервера.

### Возобновляемая передача файла

Клиент последовательно управляет одной передачей:

```text
client → server: GetUpdateFile  { file_index: uint32, start_offset: uint64, requested_size: uint64, expected_hash: uint64 }
server → client: UpdateFileData { update_portion: int32, raw bytes[update_portion] }
```

Сервер ограничивает portion настройкой `Network.UpdateFileMaxPortionSize` (по умолчанию 1 000 000 bytes) и отвергает неверные границы, несовпадение ожидаемого hash и ошибку чтения. Клиент запрашивает остаток ограниченного диапазона. Полная загрузка файла возобновляется от размера временного файла после reconnect без server-side состояния; ресурсный диапазон охватывает каталог либо целый закодированный ресурс, но не бинарную дельту внутри него.

В пределах этого ограничения сервер подбирает размер каждого response по доставке предыдущего, `ServerConnection::TakeUpdatePortionSize()`. Ping сервера стоит в той же queue, что и updater responses, и должен получить ответ до следующего ping (см. [ping watchdog](../authority-and-networking/index.md#абстракция-серверного-соединения)), поэтому response рассчитывается так, чтобы при измеренной скорости уйти за четверть `ServerNetwork.PingPeriodMs`. Клиент запрашивает следующую portion только после получения предыдущей, поэтому время от постановки response в queue до следующего запроса ограничивает его доставку сверху. Первый response соединения проверяет канал размером `ServerConnection::UPDATE_PORTION_PROBE_SIZE` (16 KiB), и ниже этого размера ограничение не опускается. Response полного размера меняет размер в обе стороны; более короткий хвост только уменьшает его, и только если пришёл с опозданием. За один шаг размер не более чем удваивается относительно response, который действительно дошёл: маленький response помещается в буферы канала и доходит за одну круговую задержку, поэтому по одному его времени канал выглядит намного быстрее настоящего. Размер сохраняется для connection между файлами. Клиент, запросивший больше, просто дозапрашивает остаток, поэтому протокол не меняется.

Если канал замедлился, пока response в пути, ответ на ping всё равно может задержаться дольше `ServerNetwork.PingPeriodMs`. Поэтому transport сообщает, когда peer последний раз принял данные из очереди, `NetworkServerConnection::GetLastDeliveryTime()`: ordered UDP — по подтверждениям, TCP — по частям batch, которые приняла система. Пока updater response отдан и это время свежее одного ping interval, `ServerConnection::IsUpdateDelivering()` удерживает ping watchdog и ограничение неактивности. Доставку одного response по-прежнему ограничивает `ServerNetwork.LoginTimeoutMs`, поэтому медленными подтверждениями нельзя занимать slot вечно. WebSocket transport не сообщает о частичной доставке и полагается только на размер response. Успешный login прекращает действие этого правила.

Когда первый `UpdateFileData` поставлен в очередь, сервер фиксирует plaintext output ceiling этого pre-login connection на уровне уже ожидающих bytes плюс один максимальный response и небольшой запас (`ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE`, 1024 bytes) под ping answers и time syncs, которые делят эту queue. Transport может удерживать один sealed batch, пока ожидает эта ограниченная plaintext queue, но следующий updater response, который в неё не помещается, завершает connection с `UpdaterError`. Успешный login снимает updater-only ceiling до отправки обычного player state.

Updater connection участвует и в общем протоколе connection stages. После
`InitData` сервер может отправить `NetMessage::HashList` с message id 122, чтобы
передать строки для ранее неизвестных runtime hashes. Updater записывает их в
своё hash storage и продолжает transfer. `HashList` не является payload файла и
не меняет state machine `GetUpdateFile` / `UpdateFileData`.

Серверная валидация в
[UpdaterBackend.cpp](../../../../Source/Server/UpdaterBackend.cpp):

- `file_index` вне range или отсутствие каталога приводит к warning и `HardDisconnect`;
- `update_file_max_portion_size <= 0` считается ошибкой конфигурации и приводит к warning и `HardDisconnect`;
- `start_offset` или `requested_size` за пределами файла либо `expected_hash`, отличный от объявленного, приводит к warning и `HardDisconnect`;
- ошибка чтения disk-mode payload приводит к записи в log и `HardDisconnect`. Disk mode читает закрытую копию из снимка каталога, поэтому pack, заменённый под работающим сервером, не может попасть к клиенту под hash, объявленным для прежнего;
- `UpdateFileData`, который превысил бы фиксированный pre-login output ceiling, приводит к warning и `HardDisconnect`.

Причина каждого такого разрыва — `UpdaterError`.

Загрузки целых файлов, то есть native files и полные замены resource packs, пишутся во временный файл `~<name>` в выходном каталоге. После завершения updater проверяет объявленный hash (FNV-1a всего файла или физический `PackHash` пакета) и SHA-256 и только затем продвигает файл. Завершённая загрузка по игровому каналу, не прошедшая любую из проверок, удаляется и запрашивается ещё раз с нулевого offset; повторное несовпадение прерывает обновление, а не зацикливает его. Перед выбором маршрута для файла updater удаляет устаревшие sidecar-файлы `~<name>.__external.*` и `~<name>.__fastupd.*` и старые частичные загрузки с digest в имени `~<name>.__sha256.*`. Полный temp-файл, прошедший обе проверки, продвигается без загрузки, а частичный temp `.fores`, префикс которого не совпадает с объявленным заголовком базы, удаляется, а не докачивается.

Для `.fores` updater сравнивает логический `ContentHash` выбранной пары base/patch с descriptor, получает актуальный каталог, повторно использует локальные ресурсы по hash и размеру и скачивает лишь отсутствующие закодированные bytes. Append публикует полный каталог и footer после проверки payload; прерванный хвост может возобновить уже проверенные payload. Если итоговый patch достигнет размера полного pack или превысит его, либо base отсутствует или негодна, скачивается и проверяется полная замена. См. [формат пакетов ресурсов](../../../ResourcePackFormat.md).

До подключения updater по частям проверяет каждую локальную пару, не доказанную для текущей file identity: физический `PackHash` базы и hashes payload в зафиксированном patch. `ResourcePairVerifier` ограничивает объём работы за шаг, чтобы экран продолжал обновляться. Cache хранит path, size, mtime и identity пары; изменившийся файл проверяется снова. Повреждённая база заменяется полной загрузкой, повреждённый patch payload скачивается повторно. Отдельный cache `(size, mtime, hash)` с ключом `<basename>-<path-hash>.hash` остаётся для native files. После успешной синхронизации пересоздаётся удаляемый `Resources.foindex`; его ошибка не делает авторитетные пары непригодными. Web пропускает постоянный cache и этот этап проверки.

Backward-compatible fallback отсутствует: client и server обязаны совпадать по
`FO_UPDATER_VERSION`.

Updater держит lock writable resource directory на протяжении всего запуска. Второй клиент с тем же каталогом ждёт и повторяет попытку, не соревнуясь за запись. Под lock восстанавливаются прерванные замены `.fobackup`; полная база продвигается только после проверки physical hash и каталога, а patch удаляется только после успешного продвижения. Append записывает и flush-ит payload и полный каталог до commit footer, поэтому ошибка оставляет прежний commit читаемым. Перед `ResourcesReady` повторно сверяются все объявленные ресурсы, затем — metadata. Packs фиксируются независимо; частичный набор не допускается в игру, но общего atomic switch и rollback всех packs нет. Ошибка обработчика обновления означает `Failed`, даже если вызванный ею disconnect случился при наличии ожидаемых файлов; действительно молчащий сервер ограничен `ClientNetwork.PingTimeoutMs`. Сбой транспорта после ответа сервера на рукопожатие, например ошибка отправки UDP посреди скачивания, идёт тем же путём: `ClientConnection` сам не открывает сессию заново, потому что новое соединение — это новая серверная сессия со своим списком обновления.

Сессию заново открывает updater. При разрыве после handshake, когда список или файлы ещё не получены, он закрывает файлы на запись, сбрасывает принятый список и подключается снова, как при обычном запуске начиная с UDP. Новая сессия присылает свой список, а байты на диске докачиваются с теми же проверками, что и после перезапуска клиента. Lock каталога между сессиями сохраняется. После пяти попыток подряд, не сохранивших ничего нового, updater завершается с `ConnectionFailed`. Пауза перед каждой следующей попыткой растёт на секунду, а любые сохранённые байты начинают счёт заново. Самое первое подключение, которое не удалось, по-прежнему сразу завершает запуск, как и ошибка самого клиента, например заполненный диск. После `ConnectionFailed` сохранённые байты остаются на диске для следующего запуска.

Соединение может закончиться и тогда, когда файл идёт мимо него. Внешний источник и UDP-зеркало обходят соединение, а сервер закрывает соединение, которое в течение `ServerNetwork.LoginTimeoutMs` не продвинулось ко входу. Updater в этом случае докачивает такой файл (`Client updater: connection was lost while '<file>' is delivered without it, continuing`) и переходит к следующим файлам, маршруту которых сервер не нужен. Заново он подключается только перед шагом, которому нужен сервер, или при сбое ускоренной передачи. Новое рукопожатие приносит новый список обновления, и он заменяет план: файлы, завершённые в этом запуске, пропускаются, отказавшие providers и быстрые передачи остаются отключёнными, а частичный файл продолжается с временного. Если файлов не осталось, запуск успешно завершается без нового подключения. Пока соединения нет, отчёты об источниках отбрасываются, потому что их tokens принадлежат ему.

### Быстрая передача по UDP

Быстрый updater - необязательный ускоритель для целых файлов. Клиент использует его для файла, только если выполнены все условия:

- `Network.FastUpdateEnabled` включён на клиенте;
- манифест устанавливает `fast_update_enabled`, содержит хотя бы один endpoint, размер chunk от 1 до 61 440 bytes и hashes сегментов для файла;
- надёжной частичной загрузки файла нет.

Сервер объявляет быструю передачу, если включён `Network.FastUpdateEnabled`, `Network.FastUpdateChunkSize` лежит в этом диапазоне, а `ServerNetwork.FastUpdateEndpoints` даёт хотя бы одну корректную запись `host:port[:priority]`. Размер chunk вне диапазона пишет `Fast updater is disabled because chunk size ...`, а некорректная запись endpoint пишет `Skip invalid fast updater endpoint` и пропускается. Endpoints упорядочиваются по убыванию priority. Список endpoints объявляется в настроенном виде независимо от того, отвечает ли на нём зеркало. Клиенты, обращающиеся к молчащему endpoint, ждут timeout и переходят на fallback, поэтому оставляйте список пустым, пока его не обслуживает зеркало.

`UpdaterFastClient` открывает столько UDP-сокетов, сколько разрешает `Network.FastUpdateMaxSockets` (ограничено 1..64), но не больше числа chunks файла, и выдаёт каждому сокету случайный ненулевой client nonce из LibreSSL `RAND_bytes`. Первый запрос chunk идёт на endpoint с наибольшим priority. После timeout (`Network.FastUpdateRequestTimeoutMs`, не меньше 1 ms) или ошибки отправки повторы перебирают список endpoints по кругу. Chunk можно запросить `(Network.FastUpdateMaxRetries + 1) × число endpoints` раз с насыщением на `INT32_MAX`, после чего передача считается неудачной. Файл, в котором больше 4 194 304 chunks, быстрым путём не идёт. Каждый tick сначала разбирает полученные датаграммы и только потом применяет timeouts, поэтому ответ, пришедший вовремя, не отбрасывается из-за запоздавшего tick.

Типы датаграмм: запрос chunk, cookie challenge и данные chunk. Запрос содержит id сессии, индекс файла, индекс chunk, client nonce и cookie со сроком действия. У первого запроса сокета нет действительного cookie, поэтому зеркало отвечает `CookieChallenge` того же layout. Он повторяет эти поля и добавляет 16-байтный cookie: усечённый HMAC-SHA-256 от remote host и port, id сессии, nonce и срока действия на случайном серверном секрете процесса. Клиент проверяет повторённые поля, запоминает cookie для этого сокета и снова запрашивает chunk. Первый challenge в попытке бесплатный, а ещё один для того же chunk расходует её. Поэтому endpoint, который шлёт одни challenges, уступает chunk следующему endpoint, а в итоге - игровому каналу. Зеркало отдаёт данные только для cookie, который прошёл сравнение за постоянное время, не истёк и не уходит в будущее дальше своего срока жизни.

Датаграмма данных должна совпадать с сессией, файлом и индексом chunk, а также с размером chunk из манифеста, и её payload должен давать hash из её заголовка. Этот hash ловит только повреждение при передаче: его приносит сама датаграмма. Клиент также пропускает датаграмму с chunk, которого он не запрашивал, и датаграмму с адреса, у которого он не просил этот chunk с последнего отказа сегмента; запоздавший ответ спрошенного endpoint засчитывается. Имена endpoints разрешаются в адреса один раз на файл. Hash сегмента из descriptor находит зеркало с другим содержимым раньше, чем придёт весь файл. Клиент собирает сегмент в памяти и дописывает его в один частичный файл `<временный файл>.__fastupd.part` в порядке файла и только после совпадения hash. Запросы не уходят дальше двух сегментов от записанного префикса, что ограничивает память. Сегмент с неверным hash запрашивается заново целиком у следующего endpoint и расходует попытку всех своих chunks; когда попытки кончаются, передача завершается ошибкой `Fast updater segment hash mismatch`. Каждый сегмент стоит одной записи без сброса на диск, поэтому tick клиента успевает отвечать на ping сервера и во время большой передачи. Когда все сегменты записаны, частичный файл сбрасывается на диск и закрывается. `AssembleFile` проверяет его размер и FNV-1a или `PackHash`, переименовывает его во временный файл и передаёт обычному завершению, которое проверяет и SHA-256. Hash сегмента - это FNV-1a, намеренную подделку он не остановит, поэтому последнее слово за SHA-256. Если он отвергает файл, updater выбрасывает загрузку и запрашивает файл у сервера с нулевого offset. Сбой файловой системы прерывает обновление. `UpdaterFastClient` умеет продолжать частичный файл с проверенного префикса, но updater удаляет частичные файлы до выбора маршрута, поэтому каждый запуск начинает быстрый путь с первого сегмента.

Если отказывает отправка, истекает timeout или ломается приём, запись, сборка либо проверка, updater пишет `Fast updater failed for '<file>': <reason>`. Он заново проверяет частичный файл по сегментам, копирует проверенный префикс во временный файл, удаляет частичный файл и запрашивает остаток через `GetUpdateFile`. Ошибка настройки пишет `Fast updater failed to start for ...` и переходит к игровому каналу. Клиентские логи содержат `Fast updater started for ...` и `Fast updater completed for ...`, поэтому тесты отличают UDP-путь от fallback.

`UpdaterFastServer`, встроенное зеркало, запускается, если включены `Network.FastUpdateEnabled` и `ServerNetwork.FastUpdateServerEnabled`, backend объявляет быструю передачу, а `ServerNetwork.FastUpdateBindPort` положителен. Зеркало привязывается к `FastUpdateBindHost:FastUpdateBindPort` и пишет `Fast updater UDP mirror started on ...`. Ошибка bind, отсутствие корректного endpoint или незаданный порт bind пишут `Fast updater UDP mirror is disabled because ...`. `ServerEngine` опрашивает зеркало из main-worker job каждую миллисекунду, до 64 датаграмм за опрос. Chunks читаются через `UpdaterBackend::ReadFastUpdateChunk`, поэтому оба режима хранения отдают те же bytes, hashes и индексы файлов, что и игровой канал.

Зеркало отбрасывает запросы чужой сессии. Запрос без действительного cookie получает только challenge; их число глобально ограничено `ServerNetwork.FastUpdateChallengeRateLimit` в секунду в пределах 1..1 000 000. Strong assert не даёт challenge превысить размер запроса, поэтому неаутентифицированный трафик никогда не усиливается. Аутентифицированный запрос до любого чтения файла расходует `FastUpdateChunkSize + 64` bytes сначала из token bucket адреса, затем из глобального (`FastUpdatePerAddressRateLimit`/`FastUpdatePerAddressBurst`, `FastUpdateGlobalRateLimit`/`FastUpdateGlobalBurst`, каждое ограничено 1..`INT32_MAX`). Buckets адресов не больше 4096; когда таблица заполнена, освобождаются buckets, простаивающие пять минут, а запрос, которому всё равно не нашлось места, отбрасывается. `FastUpdateCookieLifetimeSeconds` ограничен 5..300 секундами. Зеркало выключено по умолчанию, а публичная эксплуатация по-прежнему требует firewall и мониторинга трафика.

## Серверная сторона: `UpdaterBackend`

[UpdaterBackend.h](../../../../Source/Server/UpdaterBackend.h) принадлежит `ServerEngine` как `optional`, а собственное UDP-зеркало хранится отдельно как `optional<UpdaterFastServer>`. Backend создаёт только packaged server, и каталог загружается один раз, в стартовом job клиентских packs. В unpackaged dev server `_updaterBackend` пуст, поэтому запросы `GetUpdateFile` и `ReportUpdateSource` получают `HardDisconnect`: серверу нечего отдавать.

Текущий native interface является внутренней частью движка, а не стабильным
public API:

```cpp
auto GetUpdateDescriptor(string_view binary_target_name, int64_t current_synchronized_time_ms, uint64_t feedback_session_id = 0, nptr<const vector<string>> offered_providers = nullptr) -> shared_ptr<const vector<uint8_t>>;
auto GetContentUpdateProviders(string_view binary_target_name, int64_t current_synchronized_time_ms) -> vector<string>;
auto BeginContentUpdateFeedbackSession() -> uint64_t;
auto GetFastUpdateSessionId() const noexcept -> uint32_t;
auto IsFastUpdateEnabled() const noexcept -> bool;
auto GetContentUpdateCatalogGeneration() const noexcept -> uint64_t;
auto GetContentUpdateCatalog() const -> vector<refcount_ptr<ContentUpdateArtifact>>;
auto AcquireContentUpdateArtifact(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256) const -> shared_ptr<ContentUpdateArtifactLease>;
auto UpsertContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, ContentUpdateSource source) -> bool;
auto RemoveContentUpdateSource(uint64_t generation, uint32_t file_id, const Sha256Digest& expected_sha256, string_view provider, string_view source_key) -> bool;
auto ClearContentUpdateSources(uint64_t generation, string_view provider) -> bool;
auto GetContentUpdateSource(uint64_t generation, uint32_t file_id, string_view provider, string_view source_key, int64_t current_synchronized_time_ms, int64_t feedback_window_ms) -> refcount_nptr<ContentUpdateSourceState>;
auto ReportContentUpdateSourceResult(uint64_t generation, uint32_t file_id, const ContentUpdateSourceReportToken& report_token, uint64_t feedback_session_id, ContentUpdateSourceResult result, uint64_t reporter_id, int64_t current_synchronized_time_ms, const ContentUpdateSourceFeedbackPolicy& policy) -> ContentUpdateSourceFeedbackOutcome;
void LoadFromClientResources(const GlobalSettings& settings, string_view server_metadata_version);
void ProcessUpdateFile(ptr<Player> player, int32_t update_file_max_portion_size);
auto ProcessContentUpdateSourceReport(ptr<Player> player, int64_t current_synchronized_time_ms, const ServerSettings& settings) -> ContentUpdateSourceFeedbackOutcome;
auto ReadFastUpdateChunk(uint32_t file_index, uint32_t chunk_index, vector<uint8_t>& data, uint64_t& chunk_hash) const -> bool;
```

`GetUpdateDescriptor` возвращает общий неизменяемый снимок. Handshake удерживает этого владельца, пока `Player::Send_InitData` записывает borrowed view `const_span<uint8_t>` на него, поэтому параллельное изменение источников не может сделать bytes недействительными или смешать две версии descriptor. Caller не должен хранить view дольше владельца.

- `LoadFromClientResources` открывает `<Common.ResourcesPath>/Client/<pack>.fores` для каждого pack из `GetClientResourcePacks()`, кроме `Embedded`, и перечисляет `<Common.PlatformBinariesPath>/<target>/` для файлов конкретных target. По умолчанию это `PlatformBinaries/`, соседний с `Resources/` в package layout. Файл с именем client pack там предлагается как `ClientResources` и заменяет общий pack для этого target; все остальные файлы предлагаются как `ClientBinaries`. Файл target публикуется под своим именем файла.
- Каждая запись хранит размер, hash FNV-1a или `PackHash`, SHA-256, заголовок ресурса и, при быстрой передаче, hashes сегментов. Memory mode держит bytes всё время работы сервера. Disk mode при построении каталога копирует каждый файл в закрытый снимок `<temp>/fonline-content-update-snapshots/catalog-<id>-<attempt>/`, вычисляет hashes по этой копии и отдаёт из неё все portions, chunks и leases. Оба режима разбирают заголовок ресурса из сохранённых bytes и не открывают исходный path повторно. Поэтому запись в исходный path или его замена не меняют bytes за объявленным hash и не сводят `PackHash` одного pack с payload другого. Вместо RAM размером с packs disk mode требует временного места на диске под один полный каталог.
- Корень снимка содержит версионированный `owner.lock` под эксклюзивной блокировкой ОС, пока последний storage object или lease не освободит владельца; затем корень удаляется. Перед загрузкой в disk mode ограниченный scavenger проверяет корни с marker. Удавшийся захват lock доказывает, что владельца больше нет, и такой корень удаляется (`Removed orphaned content update snapshot`); заблокированные корни и нераспознанные каталоги сохраняются. Так убираются остатки после падения без удаления снимков, которые ещё обслуживает другой процесс.
- Каждая загрузка получает ненулевой возрастающий generation. Счётчик ведётся в экземпляре backend и поэтому начинается заново с перезапуском сервера. Id артефактов непрозрачны в пределах generation. Publisher привязывает работу к generation, id файла и ожидаемому SHA-256; устаревший generation, неизвестный id или несовпадение digest возвращают `false`, а не прикрепляют источник к другим bytes.
- `AcquireContentUpdateArtifact` возвращает `ContentUpdateArtifactLease` - native-границу publisher. Lease удерживает bytes в памяти или storage снимка и даёт вызовы `Read(offset, span)` с проверкой границ, поэтому расширениям не нужны серверные пути, а API одинаков в обоих режимах.
- Внешние источники не зависят от provider. Идентичность upsert - `(provider, sourceKey)`; удаление дополнительно привязано к digest, а очистка всего provider - к generation. Общий validator применяет [лимиты манифеста](#формат-манифеста) до публикации и при нарушении выбрасывает исключение. Идентичный upsert проходит успешно без изменений. Существенное изменение перестраивает и проверяет затронутые descriptors до commit каталога и сброса отчётов об этом источнике, поэтому неудачная перестройка сохраняет опубликованный источник и его состояние. Provider должен сериализовать свои изменения одной пары `(provider, sourceKey)`.
- Изменения источников копируют состояние каталога. Изменение файла конкретного target перестраивает descriptors только его targets, а изменение общего файла - все, потому что общие файлы входят в каждый target. Неизвестный target получает только общий descriptor, подписанный с пустым target.
- Каждый handshake updater начинает в своём соединении ненулевую feedback session. Без внешних источников `GetUpdateDescriptor` возвращает кэшированный raw или подписанный descriptor и не выполняет работы для отдельного соединения. С источниками он захватывает каталог под `_catalogLocker`, а затем вне lock клонирует манифест, вставляет report tokens соединения, оставляет источники только предложенных providers в предложенном порядке и подписывает результат.
- Если descriptor предлагал бы источники, handshake сначала вызывает событие `Game.OnContentUpdateSourceSelect(notLoggedInPlayer, binaryTarget, providers)` с различными именами providers: сначала с наибольшим приоритетом источника, при равных приоритетах по алфавиту. Обработчики правят список по ссылке: клиент получает источники только оставшихся в нём providers и пробует их в порядке списка. Для этого descriptor этого клиента содержит новые приоритеты источников, а опубликованные не меняются. Имя без источников ни на что не влияет. Игрок ещё не вошёл, поэтому обработчику доступны лишь данные соединения, например `GetHost()`. `binaryTarget` - это строка, которую прислал клиент: сервер гарантирует только правильный UTF-8 без NUL и длину не больше 64 байт, а иначе разрывает соединение. Событие выбирает маршруты, а не файлы: с пустым списком клиент получит те же файлы через UDP-зеркало или игровой канал. Оно срабатывает при каждом подключении, в том числе уже обновлённого игрового клиента, поэтому обработчик обязан быть дешёвым.
- `expiresAt` задаётся в миллисекундах `Game.SynchronizedTime`, ноль означает отсутствие срока. Handshake передаёт текущее synchronized time, и истёкшие источники удаляются до построения его descriptor. Отчёт об истёкшем источнике игнорируется даже до следующей очистки.
- Серверные скрипты используют `Game.GetContentUpdateCatalog()`, который возвращает неизменяемые объекты `ContentUpdateArtifact` (generation, id файла, имя, target, размер, hash, SHA-256 в виде hex в нижнем регистре и binary targets), а также `Game.UpsertContentUpdateSource(generation, fileId, expectedSha256, provider, sourceKey, transport, locator, priority, expiresAt)`, `Game.RemoveContentUpdateSource(generation, fileId, expectedSha256, provider, sourceKey)` и `Game.ClearContentUpdateSources(generation, provider)`; см. [методы скриптов](../../reference/script-api/methods.md). `Game.GetContentUpdateSource(generation, fileId, provider, sourceKey)` возвращает неизменяемый снимок `ContentUpdateSourceState` одного опубликованного источника: SHA-256, transport, locator, priority, срок и число отчётов и отказов в текущем окне. Для устаревшего поколения, неизвестного или истёкшего источника результат - null, поэтому publisher не нуждается в собственной копии реестра. Некорректная строка SHA-256 вызывает script exception. `Game.OnContentUpdateCatalogReady(generation)` ([события скриптов](../../reference/script-api/events.md)) срабатывает в packaged server после инициализации модулей и до `OnInit`, поэтому обработчик может поставить фоновую публикацию в очередь. Его результат игнорируется и не задерживает готовность сервера.
- Регистрация источников меняет только объявленные маршруты ускорения. `GetUpdateFile` остаётся доступным, пока publishers готовят данные, и после любого внешнего сбоя.
- `VerifyClientResourcesMetadata` монтирует client packs и сравнивает их metadata version с версией, загруженной server. Server исполняет packs из `Common.ResourcesPath`, но распространяет packs из его подкаталога `Client/`, поэтому deployment только одной стороны завершает startup с `UpdaterException`, где названы обе версии.

## Настройки

| Настройка | Область | Назначение |
|-----------|---------|------------|
| `Network.UpdateFileMaxPortionSize` | top-level | максимум bytes в одном `UpdateFileData`; медленный канал получает меньшие responses, рассчитанные по `ServerNetwork.PingPeriodMs`; влияет на throughput и память message, default 1 000 000 |
| `ServerNetwork.UpdateFilesInMemory` | top-level и `[SubConfig]` | `True` держит packaged payload в RAM, `False` читает portions с disk; default `False` |
| `ClientNetwork.ForceMetadataVersion` | top-level | только для tests: переопределяет metadata version, сообщаемую client, чтобы смоделировать mismatch без второй bake; в shipped configs должна быть empty |
| `Common.PlatformBinariesPath` | top-level | каталог чтения и package staging target-specific runtime, default `PlatformBinaries` |
| `Common.UserWritablePath` | common | **Read-only** writable root для всех runtime-записей: logs, cache, resource overlay, self-updated binaries, состояние доверия updater и server database. Он разрешается до чтения config и не задаётся в нём: `--Common.UserWritablePath <path>` указывает путь; иначе marker `INSTALLED` рядом с executable выбирает per-OS user-data directory плюс имя проекта; при отсутствии обоих значение остаётся пустым и пути считаются от working directory. |
| `Network.UpdateManifestSignatureRequired` | top-level | требует, чтобы descriptor в `InitData` был подписанным конвертом; тогда серверу нужны корректные signing key и номер выпуска, а клиенты отвергают raw-манифест; default `False` |
| `Network.UpdateManifestTrustedPublicKeys` | top-level | доверенные записи `key-id:public-key-hex` с уникальными id; несколько id позволяют ротацию ключей, а signing key сервера должен совпадать с одной из записей; default пуст |
| `Network.UpdateManifestMinimumReleaseSequence` | top-level | положительная нижняя граница подписанных выпусков; клиенты также сохраняют наибольший принятый выпуск в `UpdaterTrust/` и отвергают меньшие; default 1 |
| `ServerNetwork.UpdateManifestSigningKey` | top-level | активный ключ Ed25519 в виде `key-id:public-key-hex:private-seed-hex`; это секрет deployment: берите его из хранилища секретов, а не из распространяемого config; default пуст |
| `ServerNetwork.UpdateManifestReleaseSequence` | top-level | положительный номер выпуска в каждом подписанном descriptor; увеличивайте его для каждого опубликованного выпуска клиента; default 1 |
| `Network.FastUpdateEnabled` | top-level | включает объявление (server) и использование (client) быстрого UDP-пути; default `False` |
| `Network.FastUpdateChunkSize` | top-level | payload UDP chunk в bytes, 1..61 440; значение вне диапазона отключает объявление; default 1024 |
| `Network.FastUpdateRequestTimeoutMs` | top-level | ожидание клиента в миллисекундах до повтора запроса chunk; default 750 |
| `Network.FastUpdateMaxRetries` | top-level | дополнительные попытки на endpoint до перехода клиента на игровой канал; default 2 |
| `Network.FastUpdateMaxSockets` | top-level | число одновременных клиентских UDP-сокетов, ограниченное 1..64 и числом chunks файла; default 4 |
| `ServerNetwork.FastUpdateServerEnabled` | top-level | запускает встроенное UDP-зеркало в packaged server; default `False` |
| `ServerNetwork.FastUpdateBindHost` / `ServerNetwork.FastUpdateBindPort` | top-level | адрес bind зеркала; неположительный port оставляет зеркало остановленным, а port вне 1..65535 оставляет флаг манифеста `self_hosted_server_enabled` ложным; defaults `0.0.0.0` / 0 |
| `ServerNetwork.FastUpdateEndpoints` | top-level | объявляемые UDP endpoints в виде `host:port[:priority]`, больший priority первым; default пуст |
| `ServerNetwork.FastUpdateCookieLifetimeSeconds` | top-level | срок жизни cookie зеркала, ограничен 5..300 секундами; default 60 |
| `ServerNetwork.FastUpdateChallengeRateLimit` | top-level | глобальное число cookie challenges в секунду, ограничено 1..1 000 000; default 1024 |
| `ServerNetwork.FastUpdateGlobalRateLimit` / `ServerNetwork.FastUpdateGlobalBurst` | top-level | глобальный бюджет аутентифицированных ответов: bytes в секунду и bytes burst; defaults 67 108 864 / 67 108 864 |
| `ServerNetwork.FastUpdatePerAddressRateLimit` / `ServerNetwork.FastUpdatePerAddressBurst` | top-level | бюджет аутентифицированных ответов одному host: bytes в секунду и bytes burst; defaults 8 388 608 / 8 388 608 |
| `ServerNetwork.UpdateSourceFeedbackEnabled` | top-level | собирает одноразовые клиентские отчёты об источниках для рекомендательного предупреждения; никогда не подавляет источник и не влияет на fallback клиента; default `True` |
| `ServerNetwork.UpdateSourceFeedbackMinReports` | top-level | число различных клиентских hosts до рекомендательного предупреждения, ограничено 2..64; default 5 |
| `ServerNetwork.UpdateSourceFeedbackFailurePercent` | top-level | доля отказов для рекомендательного предупреждения, ограничена 1..100; default 60 |
| `ServerNetwork.UpdateSourceFeedbackWindowSeconds` | top-level | окно агрегации, ограничено 1..86 400 секундами; default 300 |

Автоматического выбора memory/disk mode в C++ нет. Проект задаёт режим явно для
каждого окружения и подтверждает его нагрузочными измерениями.

Host проверяет staged runtime до чтения любых settings, поэтому его trust root задаётся определениями времени компиляции из `Common.h`: `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED` (по умолчанию `0`), `FO_UPDATE_MANIFEST_TRUSTED_PUBLIC_KEYS` (по умолчанию пусто), `FO_UPDATE_MANIFEST_MIN_RELEASE_SEQUENCE` (по умолчанию `1`), `FO_UPDATE_MANIFEST_DEVELOPMENT_PUBLIC_KEYS` (по умолчанию пусто) и `FO_UPDATE_MANIFEST_ALLOW_PACKAGED_DEVELOPMENT_KEYS` (по умолчанию `0`). См. [авторизацию staged runtime](#abi-среды-выполнения).

## Writable data установленного и portable-клиента

Portable build хранит cache, log и self-update относительно working directory. Это подходит для zip, распакованного пользователем в writable directory. Windows MSI по умолчанию ставится в `%LOCALAPPDATA%`, но installed build всё ещё может оказаться в read-only каталоге после явного выбора `Program Files` или под `/usr/...`, поэтому записи должны уйти в отдельный per-user root.

`ResolveWritableRoot(args)` из `Source/Frontend/ApplicationInit.cpp` определяет этот root независимо от settings: log, cache и local-config cache сами могут находиться под ним, поэтому ни один прочитанный с disk файл не должен выбирать их расположение. Resolution выполняется до поиска config и открытия log. Приоритеты:

1. **`--Common.UserWritablePath <path>` в command line**. Аргументы сканируются напрямую до settings parser. Так Android передаёт platform internal storage, а test изолирует run. Config file не может задать этот path. Значение `*` запрашивает тот же per-user directory, что и marker.
2. **Marker `INSTALLED` рядом с executable** выбирает per-OS base через `platform::get_user_data_base()`: Windows `%LOCALAPPDATA%` с fallback на `%APPDATA%`, macOS/iOS `~/Library/Application Support`, Linux `$XDG_DATA_HOME` либо `~/.local/share`; затем добавляется `FO_NICE_NAME`. Compile-time project name нужен потому, что config-значение `Common.GameName` ещё неизвестно.
3. **Иначе portable**: root остаётся пустым, а writable paths считаются от working directory — той же базы, из которой ищутся main config и относительные resource/cache directories.

Resolution идемпотентен и создаёт выбранный root. Если root нельзя определить или создать, записывается warning и процесс безопасно возвращается к working directory. После загрузки имён settings `LoadAppSettings` также создаёт внутри root cache и client-resource-overlay subdirectories. Если этот cache directory создать нельзя, startup завершается с `SettingsException`. Разрешённое значение доступно всем приложениям, включая server, как read-only `Common.UserWritablePath`.

Через `fs::make_writable_path(UserWritablePath, relative)` в writable root попадают cache, log, состояние доверия updater (`UpdaterTrust/`), resource patches и self-updated native runtime. `GetClientResources()` выбирает для каждого логического pack один effective source: writable полную базу при её наличии, иначе read-only installed/APK базу, и только привязанный к ней writable `Pack.patch.fores`. Порядок настроенных packs сохраняется. Gameplay и updater проверяют одинаковую metadata version из этого вида. Splash выбирается с тем же writable-first правилом; повреждённый splash журналируется и пропускается, но не останавливает обновление, которое должно его исправить. Packaged-режим и выбор resource root
в updater читают уже загруженный снимок `Common.Packaged`; из него же caller передаёт
явный режим монтирования в файловую систему. Прямые проверки marker исполняемого
файла остаются только в application bootstrap.
`Updater.SplashLayout` задаёт раскладку заставки в первом кадре и во всех кадрах прогресса.
`Fit` (по умолчанию) целиком вписывает изображение по центру с сохранением пропорций. `Stretch`
растягивает изображение по двум осям. `Fill` заполняет область просмотра с сохранением пропорций
и обрезает края. `Center` центрирует изображение в исходном размере и обрезает выходящие за края части.
`Updater.InfoPosition` задаёт место текста о ходе обновления: `Top` и `Bottom` ставят его в середину
своей половины области просмотра, `Center` (по умолчанию) — в середину всей области. Текст появляется
через `Updater.InfoDelayMs` миллисекунд после старта. Регистр слов обеих настроек важен, другие слова
запекание отклоняет. Если неизвестное слово всё же дошло до клиента, апдейтер пишет предупреждение
и берёт значение по умолчанию.

Этот же precedence является путём восстановления после смены `METADATA_FILE_VERSION`:
новый runtime считает нечитаемый старый install pack не имеющим локальной metadata
version, скачивает текущий pack в writable overlay, успешно перечитывает overlay и
только затем строит `ClientEngine`. Строгий отказ от старого layout не ослабляется.
Если updater не может завершить починку, клиент выходит с сообщением `Client update
failed. Please install the latest full client package.` вместо `MetadataOutdatedException`
из старта gameplay или ошибочного отчёта о сбое native-модулей.

Native runtime установленного клиента также обновляется в writable root.
`Updater::_binaryDir` равен `<root>` для installed и exe directory для portable.
Файл `<root>/<runtime_name><ext>` имеет рядом `-staging`. Self-update не
отключается для installed-клиента на Windows/Linux/macOS.

Host выбирает runtime до settings, поэтому runtime возвращает writable live path
в `ClientRuntimeResult::RequestedRuntimePath`.
Host проверяет absolute path и basename, продвигает файл, получает путь selector
через `MakeClientRuntimeBootstrapPath()`, записывает его через
`WriteClientRuntimeBootstrapTarget()` и завершается. Следующий `INSTALLED` startup читает selector из
`<writable root>/<runtime><ext>.path`
до settings. Он принимает только корректный путь, для которого существует live
или staging. Missing, oversized, relative, newline/NUL-containing,
wrong-basename и stale selectors возвращают host к install-dir runtime.
`--ClientLibPath` остаётся последним explicit override. Root из
`--Common.UserWritablePath` выбирает те же layout и selector, что и marker. Portable-клиент selector
не читает и не пишет.

Bootstrap selectors публикуют полный проверенный путь через `fs::write_file` без общего фиксированного имени `.tmp`. Недопустимая цель или ошибка публикации сохраняет прежний выбор. Новые читатели получают полный новый selector, а уже открытый читатель сохраняет прежний.

Installed mode включается marker-файлом `INSTALLED` рядом с executable; сам marker
выбирает per-user layout, если command line не задал другой root. Portable zip не
имеет marker. Android marker не нужен: launcher передаёт platform directory через
command line. MSI packager добавляет marker только во временный Wix payload и
удаляет перед продолжением, поэтому соседние Raw/Zip артефакты остаются portable.

## Упаковка

[package.py](../../../../BuildTools/package.py) обслуживает обе стороны:

- client package содержит host и runtime с одинаковым basename рядом, например `<client-host>.exe` и `<client-host>.dll`;
- соседние обычные и headless client runtime не считаются dependency companions: generic DLL/DSO scan исключает все Engine-owned input и alias `Client`/`ClientLib` и `ClientHeadless`/`ClientLibHeadless`, после чего packager копирует только явно запрошенные variants под packaged basenames; оставшийся headless build output не попадает в обычный portable, ZIP или MSI payload, а token `Headless` по-прежнему добавляет явную headless-пару;
- server package размещает доступные runtime в `<Common.PlatformBinariesPath>/<binary_target>/<output_name><runtime_ext>`, чтобы клиенты других платформ могли обновиться;
- Managed resource payload пересобирается для каждого распространяемого client target и размещается под `PlatformBinaries/<target>/`; если несколько native binary variants разделяют updater target, один target-wide pack получает payload наименее квалифицированной подходящей entry, обычно default Release, а независимо собранные эквивалентные CoreLib не обязаны быть byte-identical;
- Windows Client с `Wix` строит обязательный MSI из staged Raw payload, временно добавляет `INSTALLED`, по умолчанию ставит клиент в `%LOCALAPPDATA%\<FO_NICE_NAME>`, то есть в тот же каталог, который marker выбирает как writable root, регистрирует выбранный путь и URI scheme через HKCU и падает при отсутствии toolset или ошибке generator; Windows `light` повторяется один раз с `-sval` только для точного сообщения о недоступности Windows Installer service, а прочие linker/ICE failures и failed fallback остаются фатальными;
- client binaries поставляются без символов: client package и каждый server-staged payload `PlatformBinaries/<target>/` не содержат PDB, а каждый ELF client binary проходит `llvm-strip` или `strip` либо инструмент из `FO_STRIP`; без strip tool упаковка падает. Переименованные runtime DLL и host exe сохраняют patched CodeView `RSDS` с именами `<runtime_dll>.pdb` и `<host_name>.pdb` без пути build-машины, поэтому разработчик, положивший рядом подходящий PDB, получает символы DbgHelp; неудачный patch RSDS считается ошибкой;
- server package хранит client symbols: `package_client_symbols` копирует unstripped binaries и PDB каждой staged client build entry в `ClientSymbols/<entry>/`, а `package_managed_client_symbols` копирует client assembly и её portable PDB из `Assemblies/ClientSymbols-server/`, который managed baker пишет, а упаковка исключает из всех resource packs, в `ClientSymbols/Managed/`. `package_native_client_symbols` копирует unstripped клиентские библиотеки нативных скриптов и PDB, которые бейкер нативных скриптов пишет в `NativeScripts/ClientSymbols-server/`, в `ClientSymbols/NativeScripts/`, а каждый payload пака скриптов под `PlatformBinaries/<target>/` несёт только stripped библиотеку своей цели. Этот каталог никто не загружает и никакой update channel не раздаёт; храните его с server package той же сборки, потому что только эти файлы разрешают frames `<module>+0x<offset>` и таблицу build id `Modules:` от stripped client.

Bundled runtime и server-staged runtime проходят тот же package-time patch, что и
обычные executable: embedded resources, internal config и packaged mark.
Все варианты клиента получают один internal config. Embedded zip создаётся с
фиксированными timestamp и permissions, поэтому bundled runtime и соответствующий
server payload остаются byte-identical при раздельной упаковке Server/Client.

Incremental baker может touch неизменившийся output, но content-identical repack
не должен менять FNV descriptor hash и заставлять пользователей скачивать pack
заново. Client packs записываются как `.fores` из отсортированных нормализованных путей без timestamps. Packager проверяет каталог и каждый декодированный payload по длине и content hash. `Embedded` остаётся ZIP и проходит CRC-проверку в памяти до patch binary. Дефектный artifact останавливает упаковку до публикации. См. [test_package_resource_pack.py](../../../../BuildTools/tests/test_package_resource_pack.py) и [test_package_zip_helpers.py](../../../../BuildTools/tests/test_package_zip_helpers.py).

Packaging может передать reuse детерминированных resource archives
принадлежащему проекту helper из `FO_RESOURCE_ARCHIVE_CACHE_HELPER`. Helper
получает операции `restore`, `store` и `release` с ключом содержимого и
compression и минимального выигрыша; miss или явно недоступный optional cache переходят к локальному созданию. Восстановленный `.fores` всё равно проходит полную проверку payload, поэтому caching не ослабляет проверку updater.

Internal config patch area имеет фиксированную движком ёмкость 40000 bytes;
подключаемые проекты не могут менять её размер. Перед записью bootstrap config
`package.py` читает реальный reserved marker из binary.

`build_runtime_update_target_name` образует `Windows-win64`, `Linux-x64`,
`Linux-arm64`, `macOS-arm64`, `Android-arm64` и другие targets. Profiling получает
`_Profiling`. Для
`FO_BINARY_OUTPUT_POSTFIX`, например `Steam`, каждый payload получает `_Steam`,
чтобы варианты не перезаписывались. `extract_binary_entry_postfix` сначала
удаляет как порядок packager (`-Profiling_X-Debug`), так и фактическое имя
multi-config CMake (`-Debug_Profiling_X`), включая именованные release- и
sanitizer-конфигурации, а затем извлекает необязательный postfix. Посторонние
или некорректные каталоги `Client-*` пропускаются и не прерывают корректную
упаковку. Совпадающая package declaration обязана явно задать тот же postfix
через `POSTFIX`: package-wide fallback нет. Client packager отражает
suffix в `bin_out_name`, `PACKAGED_BUILD_NAME` совпадает с именем server payload,
а `Updater.cpp::remap_runtime_name` выбирает правильный runtime. Legacy Win7 target
нормализуется к обычному Windows target, поэтому отдельность обеспечивает именно
explicit postfix.

## Практики встраивающего проекта

Настройки updater следует считать измеряемым release-решением, а не значениями,
которые можно скопировать из другой игры. Держите
`Network.UpdateFileMaxPortionSize` и `ServerNetwork.UpdateFilesInMemory` явными в
каждом deployment profile. Перед изменением измеряйте throughput, peak resident
memory, конкурентную нагрузку updater, disk latency и reconnect. Production может
держать payload в памяти, а development и staging читать его с disk, но release
record должен указывать фактически проверенный путь.

Portable и installed clients требуют разных acceptance lanes. Installed lane
проверяет первый native update, запись selector, загрузку при следующем запуске,
fallback для corrupt/stale selector и второе обновление при locked runtime.
Portable lane доказывает, что selector не читается и не пишется, а sibling runtime
остаётся self-contained. Наличие settings в `.fomain` само по себе не доказывает,
что эти сценарии работают; нужны executable package/updater tests.

Variant identity должна совпадать в package declaration, generated binary name,
`POSTFIX`, `PACKAGED_BUILD_NAME`, server payload и client runtime remapping.
Каждый распространяемый postfix проверяется отдельно, включая отсутствие
clobber между вариантами. Web, Android и iOS должны иметь отдельный store/manual
replacement workflow и не смешиваться с native module self-update Windows,
Linux и macOS.

Минимальный набор project-owned release tests:

- outdated runtime доходит до promotion, exit и нового процесса, который сам входит в игру;
- corrupt resource/native binary, missing resource pack и отсутствие target payload на server завершаются предсказуемо;
- interrupted transfer возобновляется, stale staging восстанавливается, repeated outdated launch не зацикливается, invalid selector безопасно отклоняется;
- postfix-варианты не конфликтуют, а client symbols из server package разрешают отчёт stripped client, если пакет их хранит;
- при включённой подписи descriptor проверены корректный выпуск, откат ниже сохранённого выпуска, неверный ключ или target и отказ host в promotion изменённого staged runtime;
- при включённых внешних источниках или быстром UDP сбой источника или зеркала приводит к переходу на игровой канал;
- тестируется точный release package profile и directory server payload, а не только development build tree.

[Внутренний реестр evidence внешних проектов](https://github.com/cvet/fonline/blob/master/Docs/generated/external-project-evidence/index.md)
показывает, какие практики наблюдаются в поддерживаемых играх. Это сравнительное,
не нормативное evidence: переиспользуемый контракт определяют эта страница и
исходный код Engine.

### Граница подписи и доверия

Загруженный native runtime является исполняемым кодом. Transport encryption,
descriptor hashes и atomic promotion обнаруживают повреждение передачи и помогают
recovery, но не подтверждают identity издателя. При `Network.UpdateManifestSignatureRequired`
движок дополнительно аутентифицирует каталог обновления: конверт Ed25519 связывает
размер, hashes и SHA-256 каждого объявленного файла с доверенным ключом, сохранённая
нижняя граница отвергает старые выпуски, а host, собранный с тем же trust root,
повторяет проверку перед promotion staged runtime. Это доказывает клиенту
происхождение каталога, но не подтверждает издателя binaries для операционной
системы. Проект отвечает за authenticated distribution, code signing, timestamp,
защиту ключей (включая signing key descriptor), revocation и incident response. Подробная граница описана в
[Безопасности и секретах](../../how-to/release/security-and-secrets.md) и
[Упаковке и выпуске](../../how-to/release/packaging.md).

Подписывать нужно окончательные patched host/runtime до archive или installer.
После signing проверяются signature и timestamp, а descriptor hashes связываются
с этими точными bytes. Acceptance запускает packaged server и подтверждает, что
его `PlatformBinaries/<target>/` byte-for-byte совпадает с одобренным артефактом.
Нельзя подписать один файл, а под тем же release identity обслуживать более
позднюю repackaged или config-patched копию.

Ротируйте ключи descriptor поэтапно. Сначала выпустите settings и host,
скомпилированный с pins, которые доверяют и старому, и новому key id. Подписывайте
новым ключом только после того, как не останется используемых базовых клиентов,
доверяющих лишь старому ключу. Pins в host меняются только с полным пакетом клиента,
потому что updater никогда не заменяет host. Увеличивайте
`ServerNetwork.UpdateManifestReleaseSequence` для каждого опубликованного выпуска.

### Матрица приёмки выпуска

| Ветка | Обязательное evidence |
|-------|-----------------------|
| Native portable client | загрузка sibling runtime, resource update, native update, restart, выполнение при следующем запуске, resume, rollback/staging recovery |
| Native installed client | read-only install, writable overlay, validation/persistence selector, native update, corrupt-selector fallback, повторное обновление |
| Variant/postfix | уникальные package/server names, совпадающий runtime remap, отсутствие cross-variant clobber |
| Client symbols | ни PDB, ни ELF symbol table в client packages и server payloads, `ClientSymbols/` совпадает с каждым поставленным binary и client assembly, отчёт stripped client разрешается через `symbolize_stack.py`, проверка signature после final patch |
| Web / Android / iOS | resource update где доступен, явный unsupported-native-update result, инструкция store/manual replacement |
| Packaged server | точный release profile, полный resource list, payload каждого target, memory/disk mode, missing-payload failure |
| Подписанные descriptors | корректный выпуск принят; откат ниже сохранённого выпуска, неизвестный ключ и чужой target отвергнуты; изменённый staged runtime отброшен host; состояние доверия хранится в writable root |
| Внешние источники / быстрый UDP | проверенная внешняя загрузка, fallback при сбое provider без повторных timeouts, рекомендательное предупреждение по отчётам, завершённая быстрая передача, fallback быстрой передачи с докачкой по игровому каналу, обрыв соединения во время внешней или UDP-передачи, предупреждения об отключённом зеркале |
| Compatibility break | тексты отказа updater generation/runtime ABI, full-client reinstall, rollback и support instructions |

## Жизненный цикл

```text
<client-host> main
    ├── ResolveRequestedClientRuntime(args)              # Path + CompatibilityVersion + ExplicitPath
    │
    ├── RunClientFromLibrary(args, requested, marker)    # CASE 2: bundled runtime exists
    │     ├── ApplyStagedBinaryUpdate(requested.Path)    # promote <requested>-staging (no-op when missing)
    │     │     (a host built with FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED verifies `.auth` first)
    │     ├── platform::load_pinned_module + FO_QueryClientRuntimeExports
    │     ├── Validate exports + metadata
    │     ├── exports.Run(argc, argv, &result)           # DLL drives RunClientRuntime:
    │     │     ├── single Updater (UI) connects to the server. The connect result picks the mode:
    │     │     │     ├── Success         → resources mode → sync ClientResources, finish ResourcesReady
    │     │     │     └── CompatibilityOutdated:
    │     │     │             ├── if !CanSelfUpdate    → finish PlatformUnsupported, caller shows store msg
    │     │     │             └── else                  → binaries mode → write ClientBinaries to
    │     │     │                                          `<live>-staging` (+ `.auth` when signed), try immediate promote, or verify `<live>`,
    │     │     │                                          finish BinariesStaged
    │     │     ├── Both modes verify the InitData descriptor first; an invalid one finishes Failed
    │     │     ├── On BinariesStaged: publish the runtime, start a new process (or hold the restart prompt),
    │     │     │     set ResultKind = ReloadRequested, RequestedRuntimePath
    │     │     ├── On SettingsRestartRequired: start a new process (or hold the prompt), no reload request
    │     │     ├── On any other non-success result: ShowUpdaterFailure(result, shortage) and quit
    │     │     └── DLL tears down its App and global data; the module stays loaded
    │     └── If ResultKind == ReloadRequested: PromoteStagedReloadForRestart
    │           └── ApplyStagedBinaryUpdate(requested path), then exit
    │
    └── If the DLL is missing or was rejected (CASE 1):
          if the requested compatibility version is not the host's: return false
          RunEmbeddedClient(args)                        # the same run in the host module
          (same single-Updater flow as the DLL; host module's App.reset() runs after
           ReloadRequested before the host promotes the runtime and exits)
          if ResultKind == ReloadRequested → promote staged runtime, then exit
```

Один экземпляр `Updater` обслуживает resource и native-binary sync. Он сам
выбирает mode по результату connect; отдельного `BinaryUpdater`, stage-specific
constructor или headless variant нет. Splash UI общий, а terminal state доступен
через `Updater::GetResult()` как `UpdaterResult`.

`UpdaterResult::ConnectionFailed` отделяет недоступный или перезапускающийся server от дефекта self-update клиента. Этим состоянием заканчивается неуспешный initial connect, а также disconnect при незавершённых files, когда попытки переподключения исчерпаны. Disconnect во время внешней или UDP-передачи саму передачу не прерывает. `ShowUpdaterFailure` всегда пишет terminal result в log и сообщает игроку, что server может быть offline/restarting, а `IsUpdaterFailureReportable()` подавляет crash report, чтобы обычная остановка server не создавала по отчёту на каждого client. Остальные updater failures остаются reportable; например, `MetadataMismatch` является deployment defect, хотя игроку тоже предлагается повторить позже.

`UpdaterResult::NotEnoughDiskSpace` означает, что на томе нет места для обновления, а установленный клиент исправен. Updater завершается с ним, если не прошла проверка места перед дозаписью patch или загрузкой целого файла, а также если не удалось создать каталог, временный файл, patch или продвинуть файл и при этом система сообщает о заполненном томе либо свободно меньше нужного объёма плюс 1 МиБ. Запись, которая не удалась по другой причине, остаётся `Failed`. `Updater::GetDiskShortage()` содержит каталог, требуемый и доступный объём в байтах. Требуемый объём учитывает все оставшиеся файлы: для файлов, patch которых ещё не рассчитан, верхней границей служит размер целого пакета, поэтому игроку достаточно освободить место один раз. Message box просит освободить место и никогда не советует переустановку, а `IsUpdaterFailureReportable()` не пропускает этот результат в crash reporter. Подтверждённые байты остаются на диске до следующего запуска.

До начала загрузки клиент проверяет, сколько байтов должно поместиться одновременно. Исходный пакет, патч, частичная загрузка или замена файла могут изменить итоговый объём. Сохраняются проверки перед записью. Размеры целых пакетов служат верхней границей для ещё не рассчитанных патчей только в сообщении об ошибке. Если свободный объём известен, клиент вычитает его и округляет разницу вверх до целых МиБ. Если измерения нет, он указывает весь необходимый объём.

Чтобы показать перевод до загрузки обычных пакетов, включите коллекцию текстов `Updater` в пакет `Embedded` с помощью обработчика `Text` и добавьте `Updater` в `Baking.ClientTextCollections`. Ключи:

| Где | Ключи |
|-----|-------|
| Экран обновления | `CheckLocalFiles`, `CheckUpdates`, `ConnectToServer`, `ConnectionEstablished`, `ConnectionFailure`, `CantConnectToServer`, `Reconnecting` (`{attempt}`, `{total}`), `WaitingForAnotherClient`, `FilesystemError`, `UpdateDescriptorError`, `MirrorDownload`, `MirrorFallback`, `FastDownload`, `FastFallback`, `MegabytesUnit`, `RestartRequired` |
| Итоговое окно | `UpdateFailed`, `UpdaterOutdated`, `ServerMissingNativeUpdate` (`{target}`), `UpdateFromStore`, `ReloadPage` (Web), `MetadataMismatch`, `ServerUnavailable`, `NotEnoughDiskSpace` |
| Окно о нехватке места | `FreeDiskSpace` (сколько ещё освободить), `RequiredDiskSpace` (сколько требуется всего), оба с `{mb}` и `{volume}` |

Адрес полного клиента принадлежит проекту, поэтому указывайте его в текстах проекта. Экран обновления рисует только встроенным шрифтом: строка, для которой в нём нет букв, показывается там на английском. Окна используют системные шрифты и всегда показывают перевод. Среда выполнения читает `Embedded.Updater.<Client.Language>.fotxt-bin` из исполняемого файла. Если языка или ключа нет либо у загрузчика ещё нет настроек клиента, доступна встроенная подсказка на английском.

То же сообщение игрок видит, когда место кончилось вне updater. `ClientFrame` перехватывает `DiskSpaceException`, которое бросает распаковка managed runtime, managed assemblies или библиотеки нативных скриптов при создании клиента, и завершает работу без crash report. Runtime host показывает его, если из-за нехватки места не удалось продвинуть подготовленный runtime или записать bootstrap-файл.

`CanSelfUpdateNativeModules(GetCurrentUpdatePlatform())` разрешает binary update
для Windows, Linux и macOS. Web не имеет сопоставимого module mechanism, Android
включает runtime в APK, а iOS запрещает произвольный `dlopen`. При outdated
compatibility на этих платформах updater возвращает `PlatformUnsupported`, client
показывает просьбу обновиться через app store, а на Web — перезагрузить страницу, и
завершается вместо бесконечной попытки подключиться к игре. Client со статически
слинкованной native script library тоже считается compatibility outdated, если library
запечена не вместе с metadata version сервера из ответа на handshake.

## Проверка

| Симптом | Первый сигнал и действие |
|---------|--------------------------|
| Host не находит runtime и fallback невозможен либо не удалась починка ресурсов | message box сообщает `Client update failed. Please install the latest full client package.` |
| Server выключен, перезапускается или недоступен | message box `Can't connect to the server. It may be offline or restarting, please try again later.`, log `Client updater: connection failed`, затем terminal result `ConnectionFailed`; crash report намеренно не создаётся |
| Соединение оборвалось посреди обновления | экран обновления показывает `Connection lost, reconnecting (attempt N of 5)`, log — `Client updater: connection lost, reconnecting in N ms`; запуск продолжается сам или заканчивается `ConnectionFailed` |
| На томе нет места для обновления или для распаковки script runtime | message box `Not enough disk space (C:). Free up another N MB and start the game again.`, log `Client updater: not enough disk space`, затем terminal result `NotEnoughDiskSpace` либо `Client runtime: can't start, DiskSpaceException`; crash report намеренно не создаётся |
| Поколение updater не совпадает | server log `Connected client X has outdated updater version Y`; message box клиента `Client updater is incompatible with this server. Please install the latest full client package.` |
| Gameplay version outdated на self-update platform | ответ на connect — `CompatibilityOutdated`; updater переходит в native binary mode, подготавливает и публикует runtime, запускает новый процесс, возвращает `ReloadRequested`; host выходит |
| Gameplay version outdated в Web/iOS/Android | message box `Client outdated, please update via your app store` (Web: `Client outdated, please reload the page`), затем exit без native self-update; статическая native script library из другой bake сначала пишет в log `Linked native script library comes from another bake than the server metadata` |
| Неверный file index/offset/hash | server warning `Wrong file index ...` или `Wrong update file offset ...` (второе также при несовпадении hash или диапазона), затем disconnect |
| Client data не совпадает с server data | server log `Connected client X runs metadata version A while the server runs B`; updater log называет local version, server version и resource directory. Найдите каталог из другой bake |
| Server распространяет resources, на которых сам не работает | startup server завершается с `Distributed client resources were baked apart from the server resources`, называя оба resource directories и обе версии |
| Resources старше текущего metadata format | metadata-header startup failure: `does not start with the metadata file marker`, `file version does not match the engine` или `carries no version`; выполните full rebake |
| Server не имеет target payload | `Server doesn't provide a native client update for binary target <target>` |
| Длина descriptor отвергнута | client log `Rejected invalid content update descriptor length: ...`: объявленный descriptor больше 64 MiB + 256 bytes или полученного сообщения; updater завершается с `Failed` |
| Подписанный descriptor невалиден, недоверен или предназначен другому target | client log `Invalid content update descriptor: <reason>`, например `Unknown content update descriptor signing key`, `Invalid content update descriptor signature` или `Content update descriptor binary target mismatch`; updater завершается с `Failed` до использования записей. Сравните доверенные ключи клиента с signing key сервера |
| Подписанный выпуск ниже границы доверия | `Content update descriptor release sequence is below the trusted minimum` либо `Content update release sequence was rolled back or could not be persisted` для сохранённой границы или недоступного для записи `UpdaterTrust/`; увеличьте `ServerNetwork.UpdateManifestReleaseSequence` или исправьте writable root |
| Packaged server не запускается при включённой подписи | `UpdaterException` при загрузке каталога: signing key отсутствует или повреждён, номер выпуска не положителен, доверенная запись некорректна или signing key отсутствует в `Network.UpdateManifestTrustedPublicKeys` |
| Host отбрасывает staged runtime | host log `Client runtime: staged DLL authorization rejected for <path>`, затем `discarded unauthorized staged DLL ...`; проверьте `<live>-staging.auth`, скомпилированные в host key ids и минимум, target descriptor, а также имя, размер и SHA-256 staged DLL. Если host собран с проверкой, а runtime не пишет sidecar, загрузка повторяется при каждом запуске |
| Сбой внешнего источника | client log `External updater failed for '<file>' from provider '<p>' source '<k>': <reason>`; оставшиеся источники этого provider пропускаются до конца сессии, а файл продолжает загружаться по UDP или игровому каналу. Server log `Content update source ... reached <n>/<m> distinct-client failures` носит рекомендательный характер; скриптам о том же сообщает `Game.OnContentUpdateSourceDegraded` |
| Быстрый UDP перешёл на fallback или не запустился | client log `Fast updater failed for ...` или `Fast updater failed to start for ...`, затем передача через `GetUpdateFile`; server log `Fast updater UDP mirror is disabled because ...` или `Fast updater is disabled because chunk size ...` |
| Остался staging | следующий startup выполняет `ApplyStagedBinaryUpdate` до load runtime |
| Linux каждый раз пишет `LoadModule failed` | проверить `-Wl,-Bsymbolic` и отсутствие initial-exec TLS; standalone `dlopen` выявит `cannot allocate memory in static TLS block`; silent embedded fallback иначе создаёт update loop |
| Update завершился и ждёт на screen | client не смог перезапуститься сам, причину называет строка `Client relaunch:` или `Client runtime: failed to ...` в его log. Закройте его и запустите снова. Runtime старше автоматического перезапуска ждёт здесь всегда |
| Client stack trace содержит frames `<module>+0x<offset>` и `Assembly!0x<token>+IL_0x<offset>`, за которыми идёт таблица `Modules:` | ожидаемо для stripped client: символов у него нет, а message box показывает только ошибку. Разрешите отчёт server package той же сборки: `python BuildTools/symbolize_stack.py <log> --symbols <server-package>/ClientSymbols`. Engine module без символов в выводе принадлежит другой сборке; system libraries остаются неразрешёнными |

Локальная приёмка:

1. Соберите и запустите generated unit-test target проекта. `Test_ClientRuntimeApi.cpp` проверяет ABI, exports/results, билет и предел перезапусков, публикацию runtime, selector round-trip, validation, live selection, staging и fallback; `Test_ClientUpdater.cpp` — раскладку splash, недоступный или молчащий server, directory lock, восстановление backup и запись selector; `Test_ClientServerIntegration.cpp` выполняет обновления с живым server; `Test_UpdaterBackend.cpp` — формат descriptor и platform-specific packs; `Test_ContentUpdater.cpp` — SHA-256, round trip и повреждённый ввод манифеста, подписанные descriptors и состояние отката, авторизацию staged runtime, report tickets, лимиты источников, датаграммы, быстрый клиент и зеркало, а также storage, снимки, leases, источники и отчёты backend; `Test_ContentUpdateTransport.cpp` — реестр транспортов, lifecycle загрузки, отклонённые и неизвестные транспорты и изоляцию исключений; `Test_DiskFileSystem.cpp` — parity hash и writable path; `Test_Platform.cpp` — user data base; `Test_Settings.cpp` — inheritance `UpdateFilesInMemory` и read-only `Common.UserWritablePath`; application-config tests покрывают CLI/marker resolution, раннее размещение log/config и fail-safe creation.
2. Соберите generated client host. На native platform зависимость должна построить runtime alias рядом с host. Отдельно соберите runtime target для isolated validation.
3. Запустите host с bundled runtime и подтвердите DLL happy path, resource update и вход в игру.
4. Запустите с `--ClientLibPath <path>` и валидным alternate runtime.
5. Добавьте `--ClientLibCompatibilityVersion <other>` и удалите runtime: host обязан завершиться без embedded fallback.
6. Укажите invalid path без strict compatibility: host должен перейти на embedded client.
7. Соберите project-owned packaged server и проверьте `PlatformBinaries/<target>/<name><ext>` и полный список `.fores` баз ресурсов.
8. Прервите network mid-download и подключитесь снова: `GetUpdateFile` должен продолжить с размера `~<name>` без полной загрузки. Частичный `.fores`, префикс которого больше не совпадает с объявленным заголовком базы, вместо этого начинается с нуля.
9. Соедините client со старой `FO_COMPATIBILITY_VERSION` и новый server. Client должен заменить `<live>` файлом `<live>-staging` и выйти без load, а новый процесс — сам загрузить promoted runtime и войти в игру. С `--Network.ForceCompatibilityVersion <other>` обновление не применяется никогда: после трёх перезапусков client обязан остановиться на приглашении.
10. Убейте host во время binary download. При restart полный staging продвигается, а неполный temp продолжается обычным updater session.
11. Для installed smoke добавьте `INSTALLED`, запустите без writable-path CLI override и проверьте per-OS root плюс `FO_NICE_NAME`, cache/log/overlay, selector и повторный launch. Прогоните и обновление resource pack, и обновление native runtime: после перезапуска gameplay обязан читать обновлённый writable pack, а не замороженный аналог из install directory. Затем испортите selector и подтвердите fallback к install-dir runtime.
12. Быстрый UDP: задайте `Network.FastUpdateEnabled = True`, `ServerNetwork.FastUpdateServerEnabled = True`, положительный `ServerNetwork.FastUpdateBindPort` и соответствующую запись `ServerNetwork.FastUpdateEndpoints`. Server пишет `Fast updater UDP mirror started on ...`, а client - `Fast updater started for ...` и `Fast updater completed for ...`. Заблокируйте порт посреди передачи и убедитесь, что после `Fast updater failed for ...` передача через `GetUpdateFile` завершается с корректными hashes.
13. Авторизация staged runtime: соберите host с `FO_UPDATE_MANIFEST_SIGNATURE_REQUIRED=1` и trust root, совпадающим с settings, включите `Network.UpdateManifestSignatureRequired` и держите live runtime заблокированным, чтобы promotion выполнил host. Убедитесь, что `<live>-staging.auth` содержит подписанный descriptor и что promotion его удаляет. На изолированных копиях измените descriptor, target, key id, нижнюю границу выпуска или bytes staged DLL и убедитесь, что host пишет `staged DLL authorization rejected` и сохраняет live runtime.
14. Внешний транспорт: зарегистрируйте тестовый транспорт через `SetupContentUpdateTransportsHook`, опубликуйте источник из `Game.OnContentUpdateCatalogReady` и убедитесь в появлении `External updater completed for ...`. Заставьте транспорт отказать или вернуть повреждённые bytes и убедитесь, что provider пропускается до конца сессии, а файл приходит другим маршрутом.

Project release gate должен дополнительно запускать точные updater pipeline tests
для распространяемых package profiles: missing/corrupt packs, binary corruption,
server missing payload, repeated outdated launches, selector на каждой
поддерживаемой OS, postfix isolation, staging promotion, client symbols и restart.

## Обновление полной конфигурации

Перед инициализацией упакованный клиент читает выбранный `.fomain-client`
из `Metadata`. `--config` упаковщика выбирает соответствующий профиль движка/bootstrap `.fomain-embedded-client` для встраивания в бинарник.
Архив сохраняет метаданные своей стороны, общие файлы и один конфиг. Серверная
поставка разделяет ресурсы запуска с `.fomain-server` и раздачи с `.fomain-client`.
[Конфигурация и источники данных](../../reference/settings/configuration-and-data-sources.md#скачиваемая-конфигурация-клиента)
определяют файл, приоритеты и проверки.

После проверки ресурсов и metadata `Updater::FinishResourcesUpdate` сравнивает
скачанный файл с сохранённым ресурсным текстом. Неизменный текст повторно не
разбирается. Изменённый профиль один раз применяется к чистому кандидату;
`ApplyAppSettingsOverrides` восстанавливает local preferences, сохранённые CLI
operations и auto в обычном порядке запуска. Сохранённая настройка, которую новый
профиль не принимает, и упразднённое или доступное только для чтения имя в командной строке
[пропускаются с предупреждением](../../reference/settings/configuration-and-data-sources.md#настройки-только-для-чтения-и-упразднённые-имена)
и не срывают обновление. Если профиль выбирает другой cache
path, где preferences ещё нет, действуют текущие, а `PreserveLocalConfig`
переносит их туда.

`GlobalSettings::HasEngineSettingsChanges` сравнивает типизированные поля движка и
объявления resource packs. Отличие возвращает `UpdaterResult::SettingsRestartRequired`:
клиент запускает новый процесс или показывает приглашение, headless-клиент завершается. Перед выходом persistent writes
сбрасываются. Native-модули не продвигаются; этот успешный переход конфигурации
не считается падением.

При равных движковых настройках `ApplyGameSettings` заменяет только custom/game
values, удаляет отсутствующие значения, увеличивает generation custom settings и
сохраняет новый ресурсный текст. Storage существующих native-полей не меняется.
Updater возвращает `ResourcesReady`; persistent writes сбрасываются, а Web ждёт
завершения flush до создания ClientEngine с новыми игровыми настройками в том же процессе. Комментарии, порядок строк и эквивалентные native
literals не вызывают restart. CLI сохраняет приоритет над preferences и ресурсами.

Replay arguments владеют строками, сохраняют повторные/append operations и живут
независимо от исходного argv. Явные native startup overrides сохраняются без
повторного вызова проектных initialization hooks. Уже созданные такими hooks
службы сохраняют свои экземпляры; позднее создаваемый движок читает обновлённые
игровые настройки. Пересоберите и переупакуйте согласованные native-клиенты и
runtime libraries, затем проверьте game-only и native-change пути на каждой
поставляемой платформе. Новых wire, metadata или resource formats нет.

Только живой updater знает прежний cache path; ручная offline-замена ресурсов
по-прежнему требует явного переноса preferences. При абсолютном installed
resource path writable overlay остаётся в `<UserWritablePath>/Resources`.

Первая строка профиля содержит native compatibility version его bake. Пересоберите
все native-роли, выполните общий rebake и поставляйте новый native runtime вместе с
этими ресурсами; платформам без native self-update нужен новый bundle.

Optional bootstrap standalone-клиента проверяет комментарий native-совместимости
профиля до разбора настроек. Поэтому native-first update может перезапуститься
на embedded fallback, пока старые ресурсные настройки ожидают синхронизации.
Серверный bootstrap читает base packs без клиентских writable replacements.

Встроенные игровые клиенты при interthread-соединении используют общую клиентскую раздачу, включая её managed runtime pack. Их handshake запрашивает общее описание обновлений; обычные сетевые игровые клиенты и все updater-соединения сохраняют платформенное описание. В обоих случаях хеши ресурсов проверяются относительно выбранного описания.

## См. также

- [Упаковка и выпуск](../../how-to/release/packaging.md) - payload, signing, compatibility, rollout и rollback gates.
- [Процесс сборки](../../how-to/build/) - переиспользуемые точки входа build/package.
- [Архитектура движка](../architecture/) - владение engine, application и build layers.
- [Нативная отладка и отладка AngelScript](../../troubleshooting/debugging.md) - выбор host/runtime binary для debugger.
- Release-документация встраивающего проекта - его package profiles и альтернативные distribution channels.
