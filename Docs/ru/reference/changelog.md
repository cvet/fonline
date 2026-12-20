---
layout: default
title: История изменений движка
locale: ru
document_id: engine-changelog
permalink: /Docs/ru/reference/changelog.html
---

# История изменений движка
<!-- docs-translation: {"document_id":"engine-changelog","locale":"ru","source_path":"Docs/en/reference/changelog.md","source_sha256":"90af18a46741555a89e978aa62c9c068273d246377fa8c3cd3d94d9ab9ab7153"} -->
Здесь ведутся значимые для разработчиков изменения FOnline и заметки о миграции на русском и английском. Текущую версию разработки задаёт [VERSION](https://github.com/cvet/fonline/blob/master/VERSION). [Правила версий и выпусков](../how-to/release/versioning.md) определяют CalVer, даты выпусков, неизменяемые теги и границы совместимости.

## Unreleased

### Добавлено

- Опциональный backend Native scripting под `FO_NATIVE_SCRIPTING` (по умолчанию `OFF`) — третий скриптовый backend рядом с AngelScript и Managed C#, построенный по модели Managed: модули C++20 проекта собираются в библиотеку на роль, которую движок загружает и проверяет, а не содержит скрипты в себе. `Source/Scripting/Native/` содержит C-границу (`Sdk/NativeScriptAbi.h`), SDK стороны библиотеки (`Sdk/NativeScriptSdk.h`, только стандартная библиотека), манифест, хост, кодек значений, backend (`ScriptSystemBackend::NATIVE_BACKEND_INDEX`) и загрузчик. Server, Client и Mapper запускают свою библиотеку после остальных backend; бейкер загружает библиотеку Baker до конца запекания.
- `NativeScriptBaker` (`Source/Tools/NativeScriptBaker.*`, имя бейкера `NativeScript`, порядок 3) генерирует модуль `NativeApi` каждой роли из запечённых метаданных, включая объявленное в скриптах, вместе с единицей входа и проектом CMake. Он собирает модули `*.cppm` и `*.ixx` своего пакета в любых каталогах в ресурсы `NativeScripts/NativeScripts-<role>/<Pack>.<Role>.<Target>.<dll|so|dylib>`, где `<Target>` — `<Platform>-<Arch>` сборки бейкера в именовании пакетов, например `Windows-win64` или `Linux-x64`. Библиотека каждой роли компилирует модули с `SERVER`, `CLIENT`, `MAPPER` или `BAKER`, равным 1, и модуль входит в каждую роль, чей макрос оставляет активной строку его инициализатора: безусловный инициализатор входит в Server, Client и Mapper, а библиотека Baker берёт только инициализатор под условием, называющим `BAKER`. Сгенерированный проект разрешает пути модулей и SDK относительно `FO_NATIVE_SCRIPT_SOURCE_DIR`, по умолчанию корня запечённого проекта, и называет разделяемую библиотеку по `FO_NATIVE_SCRIPT_TARGET`, который выводится из цели компилятора, если не задан, поэтому сборка перенесённого проекта на другом хосте даёт библиотеку этого хоста. Библиотеки компилируются с уровнем предупреждений сборки движка, и любое предупреждение, как и для скриптов Managed, проваливает сборку. Группа настроек `NativeScript` (`CMake`, `ConfigureArgs`, `BuildConfig`, `GeneratedDir`, `SdkDir`) входит в `BakingSettings`; codegen записывает toolchain сборки движка в `FO_NATIVE_SCRIPT_CMAKE_*` и `FO_NATIVE_SCRIPT_CXX_COMPILER`, подставляя Ninja вместо генератора, который не умеет собирать модули C++, например Unix Makefiles или NMake Makefiles.
- Библиотека принимается только с версией ABI, `FO_COMPATIBILITY_VERSION`, ролью, хешем манифеста и запеканием (`FONativeScriptModuleInfo::MetadataVersion`) загружающего её движка. `FO_NATIVE_SCRIPT_ABI_VERSION` входит в хеш версии совместимости. Метаданные каждой runtime-цели записывают в секции `NativeScript`, что запекание собрало библиотеку для роли этой цели; такая роль без своей библиотеки не стартует, а сборка без backend отказывается от этих ресурсов.
- `ModuleContext::AddInitFunc(name, priority, fn)` добавляет инициализатор модуля через функцию хоста `AddInitFunc` из `FO_NATIVE_SCRIPT_ABI_VERSION` 4. Он выполняется вместе с инициализаторами модулей остальных backend по возрастанию приоритета, где у Managed `Initialize` с его методами `[ModuleInit]` приоритет 0, а хост принимает его только во время инициализации библиотеки.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 5 сокращает горячие пути границы. Скалярное свойство, которое манифест помечает простым (`NativeScriptManifestProperty::PlainSize`: числа, `bool`, перечисления, `hstring` и имена прототипов и fixed types), пересекает `GetPlainProperty` и `SetPlainProperty` своими хранимыми байтами, и сгенерированные аксессоры идут этим путём. Remote calls передаются идентификатором манифеста (`NativeScriptManifestRemoteCall::Id`) вместо хеша имени; помощники SDK, которые отправляют, привязывают и замыкают их на себя, становятся защищёнными членами, которые вызывает сгенерированный `ModuleContext`. Функция, созданная `MakeScriptFunc`, живёт, пока жива копия её `ScriptFunc`, и возвращается через `ReleaseScriptFunc` с последней копией, а движок, который её хранит, держит долю из `NativeScriptFuncRegistry`; функция из `MakeGlobalScriptFunc` остаётся зарегистрированной до остановки. Значения обычного вызова остаются во встроенных буферах с обеих сторон, а `data_writer` принимает размер резерва, по умолчанию `BUF_RESERVE_SIZE`.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 6 открывает прототипы, fixed types и записи держателей. Манифест перечисляет fixed types после типов сущностей (`NativeScriptManifestEntity::Id`, `IsFixedType`) со свойствами только для чтения и добавляет `NativeScriptManifestHolderEntry`. `GetProto` и `GetProtos` находят прототипы и записи fixed types по имени, упорядоченные по имени; `GetInnerEntities`, `GetInnerEntity` и только серверный `CreateInnerEntity` доходят до внутренних сущностей. Сгенерированная глобальная сущность получает `GetProto<Type>`, `CheckProto<Type>` и `GetProto<Type>s` для пользовательских типов сущностей и `Get<Fixed>`, `Check<Fixed>` и `Get<Fixed>s` для fixed types, а держатель — `Has<Entry>s`, `Get<Entry>s`, `Get<Entry>(id)` и, на сервере, `Add<Entry>`. Свойство доступно для записи, только если оно изменяемое, как в Managed: core-свойства вроде `<Entry>Ids` и `CustomHolderId` теряют сгенерированные сеттеры.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 8 передаёт через границу изменяемые аргументы событий. Манифест оставляет события с изменяемыми аргументами, а сгенерированные типы событий записывают их как неконстантные ссылки. Результат обратного вызова события содержит int32-результат цепочки, если он есть у обработчика, а затем изменяемые аргументы, которые хост записывает в переменные кода, запустившего событие; `FireEvent` принимает приёмник для изменяемых аргументов в том виде, в каком их оставили обработчики, и `Fire` библиотеки читает их обратно в переданные по ссылке переменные.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 9 передаёт объекты RefType движка. Манифест добавляет `NativeScriptManifestRefType` и методы RefType (`NativeScriptManifestMethod::OnRefType`); хост добавляет `AddRefObjectRef`, `ReleaseRefObjectRef`, `CreateRefObject` и `CallRefObjectMethod` с непрозрачным дескриптором `FONativeRefObject`. Сгенерированный API получает для каждого RefType класс, производный от `NativeApi::RefObject`, с аксессорами полей `Get<Field>`/`Set<Field>` и `ModuleContext::Create<Type>()` для RefType с фабрикой, поэтому методы движка, события и script functions, принимающие RefType вроде `TimeEventContext` или `MovingContext`, доходят до библиотек. Контейнеры, изменяемые аргументы, свойства, remote calls и результаты функций библиотеки объекты RefType не принимают.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 10 передаёт значения RefType скриптов с полями копиями: поля в порядке регистратора, каждое в кодировке свойства своего типа. Манифест добавляет `NativeScriptManifest::ValueRefTypes`, а сгенерированный API получает для каждого структуру с полями, `==`, `EncodeValue` и `DecodeValue` — вложенные типы первыми. Вызовы, события, script functions, свойства и remote calls принимают такие значения одиночными, в массивах и в словарях; изменяемые аргументы и результаты функций библиотеки их не принимают. Хост перекодирует аргументы remote call с таким значением между кодировкой библиотеки и сериализованными сырыми данными провода remote calls. Кодек значений свойств переезжает из `NativeScriptHost.cpp` в `NativeScriptPropertyCodec`, а `NativeScriptValueStorage` и `EncodeNativeScriptValue` получают `EngineMetadata`, который разрешает хеши и имена перечислений.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 11 передаёт в `SendRemoteCall` аудиторию исходящего remote call (`FO_NATIVE_REMOTE_CALL_OWNER` или `FO_NATIVE_REMOTE_CALL_OBSERVERS`). Серверный модуль для каждого клиентского вызова получает рядом с `Send_<Name>` метод `SendToObservers_<Name>(critter, args...)` — нативный аналог `ObserversClientCall`. Клиентская библиотека проверяет входящий вызов, объявляющий пределы, через `ValidateInboundRemoteCallData` до того, как её обработчик декодирует payload, как это делают декодеры других бэкендов; для этого `ClientDataValidation` переезжает из `Source/Server/` в `Source/Common/`.
- `FO_NATIVE_SCRIPT_ABI_VERSION` 7 добавляет обратные вызовы свойств. `SetPropertyGetter`, `AddPropertySetter` и `AddPropertyPostSetter` подключают к свойству из манифеста геттер, сеттеры и пост-сеттеры движка, пока библиотека инициализируется; геттер требует виртуального свойства без геттера, а свойство движка принимает только пост-сеттеры. Сгенерированные псевдонимы `<Owner>Props::<Property>` для `Detail::PropertyTag` называют свойство для `ModuleContext::SetPropertyGetter<Prop>`, `AddPropertySetter<Prop>` и `AddPropertyPostSetter<Prop>`, а хеш манифеста учитывает, виртуальное ли свойство и принадлежит ли оно движку.
- События, script functions и входящие remote calls библиотеки выполняются через `BaseEngine::RunScriptContext()` в зоне трассировки `Script`, а `NativeScript.OverrunReportTime` сообщает о превышении времени выполнения и ожидания блокировки сущностей так же, как одноимённые настройки AngelScript и Managed. Сбой нативного входящего обработчика уходит в `BaseEngine::ReportRemoteCallHandlerFault()`. Настройки доступны библиотеке только для чтения, типизированный геттер разбирает их текст один раз на движок, а `ModuleContext::GetModuleState<T>()` хранит по одному объекту состояния на движок.
- Сгенерированный `NativeApi` даёт имя каждому члену своего манифеста или проваливает запекание. Аксессор свойства, чьё имя уже занято запросом идентичности сущности, методом или событием его класса, получает суффикс `Property`, поэтому методы движка вроде `Critter::SetDir()` сохраняют свои имена; маркер компонента читается как `Has<Component>()`. `Entity::GetName()` возвращает имя движка через функцию хоста `GetEntityName` из `FO_NATIVE_SCRIPT_ABI_VERSION` 3, а механика ссылок обёрток сущностей переезжает в `Detail::EntityAccess` и освобождает для сгенерированных членов имена вроде `GetHandle()` и `GetHost()`. Векторные типы и типы времени движка несут арифметику своих аналогов в движке, `ToTimespan()` и `ToDuration()` переводят в `std::chrono` и обратно, а `std::hash` покрывает `HString` и обёртки сущностей.
- `FO_NATIVE_SCRIPTING_STATIC_ROLES` (`Client` принудительно на Web, iOS и Android) линкует библиотеки ролей сгенерированного проекта, на который указывает `FO_NATIVE_SCRIPTS_GENERATED_DIR`, в приложения каждой перечисленной роли (`Client`, `Server`, `Mapper`), по одной роли на исполняемый файл; остальные роли процесса загружают свои библиотеки из ресурсов. BuildTools конфигурирует Linux-сборку с Ninja Multi-Config, когда её окружение задаёт `FO_NATIVE_SCRIPTING_STATIC_ROLES`. Сгенерированная библиотека Linux линкуется с `-Bsymbolic`, поэтому никогда не выполняет инициализаторы модулей, которые экспортирует исполняемый файл с другой слинкованной ролью. Приложения компилируют `Source/Applications/NativeScriptLinkedLibrary.cpp`, чью `GetLinkedNativeScriptLibrary` движок передаёт в `InitNativeScripting`. У сгенерированного проекта без модулей роли её библиотеки нет, и эта роль нативных скриптов не выполняет. Обе опции входят в документированный интерфейс проекта CMake. Указанный каталог без сгенерированного проекта проваливает configure. Линкующий бинарь записывает свою роль в `<target>.native-scripts`, и `package.py` не кладёт запечённую библиотеку этой роли ни в пакет, ни в клиентские нагрузки. Текст модулей `Common` и `Client` входит в версию метаданных, поэтому рукопожатие признаёт устаревшим клиент, чья слинкованная библиотека запечена не вместе с метаданными сервера (`IsNativeScriptLibraryOutdated`).
- Со встроенным backend Metadata baker читает script-теги исходников `.cppm` и `.ixx` так же, как `.fos` и `.cs` (`ResourceExtensions::Cppm`, `ResourceExtensions::Ixx`), а сгенерированные проекты Managed определяют `NATIVE_SCRIPTING`.
- `BaseEngine::RemoteCallHandlerMode` (`Strict`, `Fallback`, `OverrideFallback`) заменяет флаг `replace` у `SetRemoteCallHandler`; оба скриптовых backend регистрируют входящие remote-call handlers как fallback, поэтому нативная библиотека может занять такой вызов, а повторная authoritative claim завершается ошибкой. Remote call, объявленный в нативном модуле, получает handler из библиотеки принимающей роли: `NativeScriptBackend::Start` отклоняет Server- или Client-библиотеку, оставившую такой входящий вызов без handler, а Managed backend отклоняет для него метод `[ServerRemoteCall]` или `[ClientRemoteCall]`, который никогда бы не выполнился. `ResourceExtensions::IsNativeScriptModule()` определяет исходники нативных модулей для Metadata и Native bakers.
- `RunBakerCommand` (`Baker.h`) запускает команду инструмента бейкера с выводом в лог; ею пользуются бейкеры Managed и Native.
- `Test_NativeScripting.cpp` проверяет манифест, генератор, SDK против хоста в одном процессе, отказ несовместимым библиотекам и библиотеке, оставившей remote call своего модуля без handler. `buildtools.py validate` получает цели `native-scripting-server` и `native-scripting-client`, конфигурируемые с `FO_NATIVE_SCRIPTING=ON`.
- BuildTools собирает нативные библиотеки скриптов цели пакета, отличной от хоста bake, из сгенерированного проекта этого bake: `buildtools.py native-scripts-export` копирует сгенерированные исходники без их дерева сборки (по умолчанию проект, который пишет бейкер: `NativeScript.GeneratedDir`, иначе проект toolset-сборки), `native-scripts-build <platform>` собирает библиотеки runtime-ролей для `linux`, `win64`, `win32`, `win64-win7` или `win32-win7` тулчейном этой платформы и проверяет импорты Windows 7 у библиотеки `-win7`, а `native-scripts-install` копирует их в выпечку и вносит в `Resources.usage.json`. Логика находится в `BuildTools/native_script_libraries.py`, её покрывает `tests/test_native_script_libraries.py`.
- Бейкер пишет ключ входов каждой роли, `<Role>/NativeScriptInputs.txt` (`MakeNativeScriptRoleInputs`): хеш сгенерированных API и точки входа, текстов модулей по именам модулей и текстов SDK по именам файлов, с нормализованными окончаниями строк, без путей и тулчейна. `native-scripts-build` кладёт его рядом с каждой библиотекой как `<library>.inputs`, а `native-scripts-install` в выпечку его не переносит. `NativeScript.PrebuiltDir` указывает каталог с такой раскладкой: устаревшая роль, чья библиотека там несёт ключ этого bake, берёт её вместо сборки, поэтому хост без тулчейна C++ печёт с библиотеками, собранными в другом месте из тех же исходников.
- `native-scripts-build --sanitizer address|undefined` собирает библиотеки для сервера, собранного с этим санитайзером, в отдельном дереве сборки; Windows принимает только `address`. `--baker` собирает и библиотеку Baker для бейкера, который берёт разложенные библиотеки, а `native-scripts-install` в выпечку её не переносит.
- `ServerEngine::Hooks` (`ServerHooks`, `Source/Server/ServerHooks.*`) хранит игровые правила, которые сервер спрашивает на горячих путях: `CheckCritterVisibility`, `CheckItemVisibility`, `CheckViewMapCritterVisibility` и `CheckViewMapItemVisibility`; у каждого не больше одного владельца, назначаемого при инициализации сервера, и таблица запечатывается до запуска инициализаторов модулей. Хук без владельца допускает всё полностью. `FO_NATIVE_SCRIPT_ABI_VERSION` 12 позволяет библиотеке роли Server владеть ими: хост добавляет `SetHook` с каталогом хуков `FO_NATIVE_HOOK_*` (`GetNativeScriptHooks()`), типизированными аргументами вызова (`FONativeHookArgs`) и целым результатом, а сгенерированный `ModuleContext::Set<Name>Hook(fn)` занимает хук, пока библиотека инициализируется. Движок одалживает сущности вызова без ссылки. Хук работает только на чтение: хост отклоняет запись, создание сущностей, события, remote calls, script functions и методы, не экспортированные как `ReadOnly`. `///@ ExportMethod ReadOnly` (`MethodDesc::ReadOnly`) помечает такие запросы; его несёт `Critter.IsMoving`, а новый `Map.TraceShootableLine(fromHex, toHex, preBlockHex)` трассирует линию выстрела. `NativeApi::Geometry` даёт расстояние и углы направления сетки движка, простые value types вроде `mpos` читаются как их байты, а генератор сверяет их размер с раскладкой движка. `GetPlainProperties` и `NativeApi::ReadProperties<Props...>(entity)` читают несколько простых свойств одной сущности одним вызовом хоста; внутри хука чтение одолженных сущностей пропускает проверку доступа, которую движок уже сделал.

### Изменено

- `buildtools.py format-source` применяет исправление `fix_fos_nullable_suffix` и к файлам `.cs`, поэтому проход форматтера больше не отрывает `?` от nullable-типа C#; тернарник с литералом в условии (`null ? a : b`) остаётся как есть.
- Упаковка не кладёт каталоги ресурсов `-baker` в пакеты Server и Client.
- BuildTools настраивает Web и Android генератором Ninja Multi-Config на Linux так же, как на Windows, потому что статически линкуемой нативной библиотеке скриптов нужны модули C++; Linux-фичи хоста `web-packages` и `android-packages` ставят `ninja-build`. Настройка Android передаёт `clang-scan-deps` из NDK как `CMAKE_CXX_COMPILER_CLANG_SCAN_DEPS`: иначе CMake предпочёл бы версионный `clang-scan-deps` хоста из `PATH`, который не читает предкомпилированные заголовки компилятора NDK.
- Страница «Скриптовый runtime» описывает backend Native и контракт его библиотек.
- Устаревший клиент Web просит игрока перезагрузить страницу, а не обновиться через магазин приложений.
- Упаковка оставляет в паках ресурсов только библиотеку нативных скриптов цели своего пакета и падает, если у роли с запечёнными библиотеками нет библиотеки этой цели; пакеты Web, Android и iOS библиотек не берут. Общие клиентские паки серверного пакета библиотек не содержат, каждый payload пака скриптов под `PlatformBinaries/<target>/` несёт библиотеку своей цели, а `-expect-client-runtime` требует этот payload. Клиентские библиотеки уходят без символов, как клиентские бинарники, библиотека Windows называет свой PDB без пути машины сборки, а `ClientSymbols/NativeScripts/` серверного пакета хранит клиентские библиотеки с символами и PDB, по которым `symbolize_stack.py` разбирает их кадры.
- Bake собирает библиотеку роли времени выполнения только для модулей этой роли или Common, а метаданные записывают только собранные роли. Проект только с модулями Server не собирает библиотек Client и Mapper, поэтому его клиенты библиотек не загружают, а клиентским пакетам они не нужны.
- Сгенерированный проект нативных скриптов оставляет символы в каждой конфигурации: PDB у MSVC и GNU build id у остальных, а бейкер пишет PDB клиентской библиотеки Windows в `NativeScripts/ClientSymbols-server/`.
- Migration Guard читает модули нативных скриптов `.cppm` и `.ixx` паков `Metadata` как скриптовые исходники, как и `MetadataBaker`.
- Группа хоста Linux `common-packages` устанавливает `ninja-build`, который нужен бейкеру нативных скриптов, когда настроенный генератор не собирает модули C++.
- Упаковка запускает `Packaging.CodeSigningHook` на клиентской нативной библиотеке скриптов Windows до того, как её resource pack запечатает байты, как и на остальных разложенных binaries Windows.

### Исправлено

- Сериализация свойств и `Properties` читают и пишут однобайтовые и двухбайтовые перечисления по знаковости их базового типа; отрицательное значение перечисления `int8` или `int16` падало на приведении к беззнаковому типу.
- Сгенерированная точка входа библиотеки роли называет контекст модулей, только когда у роли есть модули, поэтому MSVC больше не сообщает о неиспользуемом контексте предупреждением C4100, на котором падала сборка библиотеки с предупреждениями как ошибками.

### Миграция

- С выключенным backend видимый скриптам API, Managed ABI, схемы ресурсов и сохранённые данные не меняются. Каждый главный конфиг, который инициализирует все настройки Engine, как поставляемые примеры, должен добавить `NativeScript.OverrunReportTime`, `NativeScript.CMake`, `NativeScript.ConfigureArgs`, `NativeScript.BuildConfig = RelWithDebInfo`, `NativeScript.GeneratedDir`, `NativeScript.SdkDir = Engine/Source/Scripting/Native/Sdk` и `NativeScript.PrebuiltDir`: config baker отвергает конфиг, оставивший их неинициализированными, с `Uninitialized server setting NativeScript.CMake`. Сгенерированные конфиги `ContentShowcase`, `MechanicsSandbox`, `MinimalMultiplayer` и `PackagingMatrix` перегенерированы их `generate_config.py`. Версия совместимости теперь хеширует версию нативного ABI и новую группу настроек, поэтому пересоберите клиенты и серверы вместе и перепеките ресурсы, как при любом изменении совместимости.
- `METADATA_FILE_VERSION` равна 8 из-за секции метаданных `NativeScript`: перепеките все наборы ресурсов, движок отклоняет более старый пакет с вердиктом о перепекании.
- Хосты Linux снова запускают `prepare-host-workspace` с `common-packages`: группа сменила версию, чтобы установить `ninja-build`.
- Проект, модули нативных скриптов которого объявляют сохраняемые идентификаторы, обновляет манифест Migration Guard через `--update-manifest`, потому что эти объявления теперь в него входят.
- Нативные вызовы `BaseEngine::SetRemoteCallHandler(name, handler, replace)` передают `RemoteCallHandlerMode::OverrideFallback` там, где передавался `replace = true`.
- `///@ RemoteCall` в нативном модуле принимает пределы аргументов, как любое другое объявление, и вызов `Server` ограничивает каждый уровень своих аргументов. Сгенерированный `Send_<Name>` отправляет с аудиторией владельца, а серверный `SendToObservers_<Name>` — с аудиторией наблюдателей и, как `ObserversClientCall`, должен передавать только то, что может узнать каждый наблюдатель. Библиотека, собранная под более старый ABI, не загружается с `Native script library uses another ABI version`, поэтому пересоберите её повторным bake.
- Чтобы включить backend, задайте `FO_NATIVE_SCRIPTING=ON`, добавьте папки модулей во входы пакета Metadata и укажите бейкер `NativeScript` в пакете над теми же папками; сборка без backend этот бейкер пропускает, поэтому он может делить пакет с бейкером Managed. Модуль `<Stem>.cppm` объявляет `export module <Name>;`, импортирует `NativeApi` и экспортирует `void <Stem>Init(NativeApi::ModuleContext&)` одной строкой под `#if SERVER`, `#if CLIENT`, `#if MAPPER` или `#if BAKER`, выбирая свои роли. Бейкер собирает библиотеки CMake 3.28 или новее и toolchain, сканирующим именованные модули: MSVC с генератором Visual Studio, GCC 14 или новее с Ninja либо Clang с Ninja; сборка Ninja с MSVC запускает бейкер в своём окружении разработчика или задаёт `NativeScript.ConfigureArgs`. Бейкер, настроенный генератором Makefile, собирает библиотеки через Ninja, поэтому его хосту нужен Ninja в `PATH`; без него configure завершается ошибкой.
- Клиенты Web, iOS и Android линкуют свою библиотеку статически: сначала bake на desktop-хосте, затем configure клиента с `FO_NATIVE_SCRIPTS_GENERATED_DIR`, указывающим на сгенерированный проект.
- Linux-хостам, собирающим Web или Android через BuildTools, нужен Ninja. Группы `web-packages` и `android-packages` сменили версию, поэтому следующий запуск `prepare-host-workspace` с любой из этих фич ставит `ninja-build`; каталог сборки, настроенный Unix Makefiles, BuildTools сбрасывает сам.
- Хуки движка `CheckCritterVisibilityHook`, `CheckItemVisibilityHook`, `CheckViewMapCritterVisibilityHook` и `CheckViewMapItemVisibilityHook` удалены, и codegen их отклоняет. Перенесите каждое правило в `ServerInitHook` как `server->Hooks.SetCritterVisibility(owner, fn)` и соседние вызовы, где `fn` принимает аргументы старого хука без сервера, или в нативный скриптовый модуль роли Server как `ctx.Set<Name>Hook(fn)`. Проект, которому нужны все четыре правила, проверяет `server->Hooks.HasAllVisibilityHooks()` в `ServerInitHook`, потому что хук без владельца допускает всё. Нативные скриптовые библиотеки пересобираются под ABI 12.


## Current - 2026-12-20

### Исправлено

- Agent host: `AgentHost.h` снова компилируется с анализом потоковой безопасности Clang. В объявлении `CountLiveConnectionsLocked()`, добавленном в 2026.1.234-dev, требование `FO_TSA_REQUIRES(_locker)` стояло после завершающего типа возврата. В этой позиции Clang разбирает атрибут сразу и ещё не видит член `_locker`, поэтому любая сборка Clang с этим заголовком падала с `use of undeclared identifier '_locker'`. Теперь объявление использует тип возврата в начале, как остальные вспомогательные методы под блокировкой; поведение не меняется.
- Репозиторий: скомпилированный байт-код Python (`*.pyc`) исключён из Git.

### Миграция

- Миграция проекта не требуется: API, настройки, протокол и форматы данных не меняются. Проектам, закреплённым на 2026.1.234-dev или 2026.1.235-dev и собираемым Clang, нужно обновиться, чтобы сборка проходила.

## 2026.1.235-dev - 2026-12-20

### Исправлено

- Если в Windows не удаётся прочитать контекст потока, Mono даёт потоку продолжить работу и снова приостанавливает его перед сканированием стека. Это позволяет пройти точку, где контекст недоступен. При непрерывных отказах в течение пяти секунд процесс по-прежнему завершается для защиты управляемой памяти.
- При пересборке Mono из исходников результаты для разных целевых платформ .NET теперь сохраняются отдельно, даже если родительская сборка задаёт `ArtifactsPath`.

### Миграция

- Пересоберите приложения для Windows с обновлённой средой Mono. Новый маркер кеша запускает пересборку из исходников. Если используете готовую среду Windows, замените её до компоновки. Менять скрипты, сохранения и протокол не требуется.

## 2026.1.234-dev - 2026-12-19

### Исправлено

- Agent host: соединение, закрытое пиром, сразу освобождает своё место в `Agent.MaxConnections`. Раньше оно занимало место, пока цикл приёма в следующий раз не убирал завершённые соединения, поэтому клиент, который закрывал одно соединение и сразу открывал следующее, например шлюз с короткими чтениями, получал `-32002` `Too many agent connections`, хотя открытых соединений было меньше лимита. На лимите host теперь до 500 мс ждёт закрывающееся соединение и лишь затем отказывает; `status.connections` считает только открытые соединения.

### Миграция

- Миграция проекта не требуется: настройки, сообщения протокола и коды ошибок не меняются. Клиенты, которые повторяли попытку после `Too many agent connections` при переподключении, могут убрать этот повтор.

## 2026.1.233-dev - 2026-12-19

### Добавлено

- Серверный метод `Critter.LeaveOffMapGroup()` выделяет существо вне карты в отдельную группу. Нужно покрыть всю исходную группу. Одиночка остаётся в своей группе. При отделении срабатывает `OnOffMapCritterOut` без нового входа на карту, а клиент перестаёт видеть бывших участников.

### Миграция

- Менять существующие вызовы и сохранения не нужно. Перед использованием нового метода обновите привязки скриптов и пересоберите сервер. Если проект ведёт отдельный учёт поездок, после отделения зарегистрируйте новую поездку.

## 2026.1.232-dev - 2026-12-18

### Добавлено

- Agent host: `resources/read` принимает `afterSeq` и `waitMs` (не больше 60000 мс), ждёт более новой версии ресурса и сообщает `timedOut`; `initialize` сообщает `capabilities.resourceWait`.
- Agent host: настройка `Agent.MaxRunningOperations` (по умолчанию 32) ограничивает число выполняющихся операций основного цикла и рабочего потока (`-32002`); `AgentHost::CancelOperation` и `Game.AgentCancelOperation` завершают операцию статусом `cancelled`.
- Managed agent tools: `AgentToolCall.CancellationToken`, `ThrowIfCancelRequested()` и `WaitUntilAsync(condition, timeoutMs, progressMessage)` для инструментов, которые завершаются по наблюдаемому эффекту на клиенте, в mapper и на сервере; `[AgentTool]` в сборке mapper задокументирован и покрыт тестом.
- Managed agent tools: `AgentToolCall.CreateDetached(dryRun, reason)` запускает метод tool в процессе без операции host — для игровых тестов и tools, составленных из других tools; `RequestCancel()` отменяет такой вызов, а каждый вызов хранит свои последние `Progress` и `ProgressMessage`.
- `BakingContext::ReportDiagnostic(file, line, severity, code, text)` даёт нативным и проектным запекателям структурированные диагностики: событие агента `diagnostic`, счётчики отчёта и `Diagnostics.Errors`/`Diagnostics.Warnings` в отчёте запекания.
- `BakingContext::ReportStep(step)` называет долгий шаг запекателя для пакетного приложения, которое его запускает, через новую функцию `Step` из `BakingContextOptions`; контекст без неё пропускает шаг. `BatchAppAgent::ReportProgress` публикует `baker.progress` для пакетного приложения без `MasterBaker`.
- Правила запекания текстов: `RawTextSource.Context` передаёт привязчику исходных текстов контекст запекателя, который читает файл, и привязчик сообщает о находке в содержимом у самой записи через `BakingContext::ReportDiagnostic`.
- Сервер в каждой точке синхронизации забирает перерасходы скриптов, публикует `server.script_overrun` и хранит последние 16 в `server.status` как `recentScriptOverruns`; лог по-прежнему сообщает о них агрегированными строками о превышениях.
- Agent MCP gateway: параллельная обработка запросов с `notifications/cancelled` и `notifications/progress`; `timeoutMs` у сгенерированных инструментов приложений и `fo_call`; `read_resource` ждёт более новой версии, когда host сообщает `resourceWait`.
- Проектные модули Agent MCP gateway: сроки, отмена и ход в `ToolContext` (`deadline`, `raise_if_cancelled`, `report_progress`), `start_operation`/`await_operation`, проектные команды под владением шлюза с захватом вывода (`run_command`), именованные курсоры событий по эндпоинтам (`next_events`), `wait_resource`, `timeout_ms` у инструмента, наблюдатели вызовов для журналов сеанса с аннотациями инструмента, `set_app_tool_namer` для имён инструментов приложений по правилу и `registry.project_root`; обратные вызовы хода и отмена по тайм-ауту в `agent_mcp.runner`; `AgentClient.capabilities`.
- Agent host Mapper: `mapper.export {path}` (scope `develop`) записывает текст показанной карты, нормализованный так же, как при сохранении, в относительный путь с расширением файла карт под `Common.UserWritablePath`, не меняя файл карты, её имя и признак несохранённых изменений. Скрипты Mapper читают текстовую форму свойства через `Game.GetEntityProperty(entity, propName)`, парный к `Game.SetEntityProperty`, и показ скрытых спрайтов через `Game.IsMapperHiddenSpritesVisible()`.
- Agent MCP gateway: `fo_launch` принимает `selectEndpoint` с ролью приложения, например `client`, и выбирает первый запущенный endpoint этой роли вместо первого endpoint; рецепт клиентского сценария задаёт его, чтобы хостовые инструменты, которые есть и у сервера, и у его клиентов, по умолчанию доходили до клиента.

### Изменено

- Agent MCP gateway: запуск по рецепту сохраняет `subConfigs` рецепта и применяет `subConfigs` вызова после них, как уже объединял `settings` по ключам; раньше список вызова заменял список рецепта.
- Снимки: `frontend.capture` при null-рендерере отказывает, а не возвращает пустое изображение; headless-сервер задаёт `Render.NullRenderer` своим встроенным клиентам, которые им и рисуют, чтобы их скрипты знали, что кадров нет. `Game.SaveScreenshot` и `Game.CaptureScreenshot` там по-прежнему возвращают пустую цель, поэтому игровой код, прикладывающий снимок, работает.
- Операция, отмену которой запросил собеседник, завершается статусом `cancelled`, а не `failed`; managed-инструмент, результат которого не сериализуется, теперь проваливает операцию, а не остаётся `running`.
- Логи шлюза следуют нативному правилу записываемого корня (`Common.UserWritablePath`); `stop_process` возвращает `finalLog`; CLI шлюза пишет в stderr в UTF-8.
- `FOENTRY002` относит `[AgentTool]` к атрибутам регистрации: метод инструмента агента должен быть объявлен `internal`, как и другие методы, которые движок находит через отражение.

### Исправлено

- Разбор диагностик агента снимает все ведущие теги лога, поэтому путь файла больше не сохраняет префикс времени при включённых тегах.
- `viewer.select` в GeometryViewer читает `dir` как индекс направления карты, который схема ограничивает числом направлений карты, и выбирает прототип в этом направлении. Раньше индекс передавался дальше как градусы, и любой индекс выбирал угол, ближайший к 0 градусов.
- Вьюеры анимаций, частиц и геометрии отмечают цель предпросмотра ориентацией рендерера (`RenderTexture::FlippedHeight`) и показывают её по этому флагу. `frontend.capture` вьюера на рендерере с перевёрнутой по вертикали целью, например OpenGL, возвращал предпросмотр вверх ногами.
- Agent MCP runner: `wait_ready` сохраняет свою ошибку `endpoint not ready`, когда шлюз умирает во время диагностики готовности. Раньше разорванный канал или оборванная строка JSON от шлюза подменяли эту ошибку; теперь диагностика сообщает `process list unavailable` с типом ошибки.
- `run_command` в Agent MCP gateway задаёт команде `PYTHONUTF8=1` и `PYTHONIOENCODING=utf-8`, если `env` их не задаёт. Дочерний Python в Windows писал перенаправленный вывод в кодовой странице локали, и хвост `output` в UTF-8 искажал текст вне ASCII.
- `wait_ready {processId}` в Agent MCP gateway сначала ждёт в пределах своего `timeoutMs` endpoint, которые запуск ещё не опубликовал, и перечисляет так и не опубликованные в `missingEndpoints`. Процесс, чей старт пережил ожидание `launch`, например вьюер с предварительным запеканием ресурсов, получал отказ `no endpoints to wait for`.
- `frontend.input` во встроенный клиент делает его окно активным (`Application::FindChildWindow` находит дочернее окно по интерфейсу окна). Встроенный клиент, чьё окно не было активным, на следующем кадре вызывал `OnInputLost`, поэтому текстовое поле теряло фокус, полученный щелчком, и набранный текст никуда не попадал.
- ManagedScriptBaker записывает свои этапы в отчёт о запуске как `baker.progress`: `metadata` и `scripts` для каждого пакета, затем `compile Server`, `compile Client` и `compile Mapper` для каждой пересобираемой цели. Раньше в его отчёте не было хода, и клиент, следивший за многоминутной компиляцией скриптов, не видел ни одного этапа.
- Нативный аудит `smart-pointer-ast` больше не считает новыми сырыми указателями объявления, которые порождает компилятор: поле, хранящее `this` в лямбде с его захватом, и преобразование лямбды без захвата в указатель на функцию раньше валили `--diff-base` на каждой такой лямбде, добавленной изменением.

### Миграция

- Основные конфиги, которые перечисляют группу `Agent` явно, добавляют `Agent.MaxRunningOperations`; примеры движка перечисляют её со значением по умолчанию `32`.
- Проектный модуль шлюза, который ждал хода или отмены операции хоста собственным опросом, может перейти на API сроков, отмены и хода `ToolContext`; прежний код модуля продолжает работать.

## 2026.1.231-dev - 2026-12-18

### Добавлено

- `Common.ReportedErrorDialog` (`bool`, по умолчанию `true`) позволяет отключить системное окно при нефатальной ошибке в работающем интерактивном приложении. Запись в журнал и вызов обработчиков исключений сохраняются. При значении по умолчанию для показа окна по-прежнему нужен флаг `AppInitFlags::ShowMessageOnException`. При фатальной ошибке и до создания приложения окно открывается, если включён флаг или приложение не упаковано. Настройка не влияет на неинтерактивные процессы и прямые вызовы `Application::ShowErrorMessage`.

### Миграция

- Миграция данных и API проекта не требуется. Каждый основной конфиг с перечнем настроек `Common`, как в поставляемых примерах, должен добавить `Common.ReportedErrorDialog` после `Common.FatalOnReportedError`: выпечка конфига отклоняет конфиг с неинициализированной экспортируемой настройкой сообщением `Uninitialized server setting Common.ReportedErrorDialog`. Значение по умолчанию сохраняет окно для любого приложения; клиент, которому нельзя останавливаться на пережитой ошибке, задаёт в своём поставляемом профиле `Common.ReportedErrorDialog = False`. Имя настройки входит в генерируемую версию совместимости, поэтому клиент, собранный до этого изменения, отклоняется как устаревший и получает новую сборку через обновлялку; ручной маркер совместимости в `Common.h` не меняется.

## 2026.1.230-dev - 2026-12-17

### Изменено

- Строки лога о превышениях времени script агрегируются по entry. Первое превышение entry по-прежнему записывается сразу как `Script execution overrun` / `Script lock wait overrun`; его повторы подсчитываются и записываются одной строкой `Script overrun repeats: <entry> (repeats: <n> in <window>, execution overruns: <n>, lock wait overruns: <n>, execution: <max>, lock wait: <max>, total: <max>)`, когда закрывается их окно. Окно начинается с одной минуты и удваивается после каждой сводки entry, которое продолжает превышать порог, до пятнадцати минут, а окно без повторов возвращает entry к немедленной записи. `BaseEngine::ReportScriptOverrun(entry, execution, lockWait, total, reportTime)` владеет строкой лога для обоих script backend, а `BaseEngine::FlushScriptOverrunLog()` двигает окна из `FrameAdvance`. Буфер и событие `OnScriptOverrun` не изменились.
- Handler серверного удалённого вызова, бросивший исключение, записывается вместе со stack trace handler после строки ошибки `Remote call '<name>' handler failed for caller '<caller>': <exception>`.
- Периодический time event, callback которого бросил исключение, записывается предупреждением `Time event <name> stopped due to exception (entity type <type> id <ident>, repeat period <period>)`; event по-прежнему удаляется.
- `Disconnected player <name> <ident> (reason <reason>, host <ip>:<port>)` несёт id игрока, причину отключения и адрес соединения.
- Загрузка карты клиентом называет карту: `Start load map <pid> <ident>` и `Map loaded <pid> <ident>`.
- `Connected client ... has outdated compatibility version ...` записывается на уровне warning; `Critical database failure` и `Database is not in valid state ...` — на уровне error.

### Миграция

- Инструмент, считающий превышения по строкам лога, теперь видит первое вхождение и одну строку сводки на окно; чтобы сохранять число вхождений, прибавляйте значение `repeats:` строк `Script overrun repeats`. Синтаксический анализатор, ожидающий имя игрока в конце строки `Disconnected player`, должен игнорировать добавленные поля в скобках.

## 2026.1.229-dev - 2026-12-17

### Исправлено

- Сборка через Xcode выпускает архивы LibreSSL. `libcrypto.a`, `libssl.a` и `libtls.a` собираются только из входов object-библиотек, а генератор Xcode архивирует статическую библиотеку, лишь когда её цель сама компилирует исходник, поэтому серверное приложение macOS (`LF_ServerDaemon`) не линковалось: не находились `ThirdParty/LibreSSL/{crypto,ssl,tls}/Release/lib*.a`. С генератором Xcode `BuildTools/cmake/stages/ThirdParty.cmake` теперь даёт каждой из трёх целей однострочный исходник-якорь в каталоге сборки. Остальные генераторы не затронуты.

### Миграция

- Миграция проекта не требуется. Меняется только проект Xcode, создаваемый для сборок серверной библиотеки macOS и iOS; за пределами каталога сборки ничего не пишется.

## 2026.1.228-dev - 2026-12-17

### Исправлено

- Запуск модульных тестов даёт каждому прогону собственный корень пользовательских данных. `BuildTools/cmake/RunTestExecutable.cmake` направляет `XDG_DATA_HOME` для test executable в `<build-dir>/Testing/UserData`, поэтому хранилища настроек `<name>.Tests` (например, `GeometryViewer.Tests`) больше не делятся между одновременными прогонами тестов одного пользователя на одном хосте. Раньше два sanitizer-задания на собственной машине оба переписывали `~/.local/share/<product>/GeometryViewer.Tests`, и в каждом из них `GeometryViewerKeepsItsViewAndLastSelectionInTheSettingsStore` падал, когда сохранённый вид перезаписывали между сохранением и восстановлением. Windows сохраняет реестровое хранилище, которое это изменение не изолирует.

### Миграция

- Миграция проекта не требуется. Меняется только запуск test executable командой `RunUnitTests`; за пределами каталога сборки ничего не пишется, а данные в прежнем пользовательском тестовом хранилище остаются неиспользуемыми.

## 2026.1.227-dev - 2026-12-17

### Исправлено

- Тесты документации ожидают текущие размеры перечней: 2641 явный контрактный символ в модели движка (`BuildTools/tests/test_docs_api.py`), 5557 сгенерированных описаний всего и 2644 в домене `api` (`BuildTools/tests/test_docs_description_translations.py`). Подстраиваемая повторная отправка UDP заменила одну настройку двумя и добавила их описания, поэтому проверка документации падала на старых числах. Изменены только тесты; поведение движка не меняется.

### Миграция

- Миграция проекта не требуется. Изменились только тесты документации.

## 2026.1.226-dev - 2026-12-16

### Изменено

- Надёжный канал UDP ждёт перед повторной отправкой столько, сколько нужно измеренному каналу, а не фиксированные 150 мс. `UdpOrderedChannel` берёт замер круговой задержки из каждого подтверждения, которое снимает пакет, отправленный один раз, пропускает повторно отправленные пакеты (правило Карна) и сглаживает замеры как в RFC 6298. Пакет отправляется повторно через сглаженную круговую задержку плюс четыре разброса, но не раньше, чем через `Network.UdpResendMargin` сверх сглаженной задержки, и не позже `Network.UdpMaxResendTimeout`; каждая следующая повторная отправка того же пакета удваивает его ожидание вплоть до этого предела, а первое ожидание до замеров равно одной секунде в тех же границах. Раньше на канале, очередь которого держала 64-КиБ окно отправки дольше 150 мс, каждый пакет из очереди отправлялся снова каждые 150 мс, и копии не давали очереди опустеть. В модульной модели канала 10 КБ/с с окном 32 пакета передача 20 КБ занимала в 33 раза больше пакетов и 40,8 с вместо 2,0 с. `Network.UdpResendTimeout` удалена. Нативный API: `UdpTransportOptions::ResendMargin` и `UdpTransportOptions::MaxResendTimeout` заменяют `ResendTimeout`, `UdpOrderedChannel::HandleIncomingPayload()` принимает время прихода, а `ValidateUdpTransportOptions()` отвергает неположительный запас или запас больше предела исключением `NetworkUdpException`; UDP-сервер проверяет границы до начала приёма соединений.

### Миграция

- **Вводящая версия и область.** Подстраиваемая повторная отправка UDP входит в версию, которая заменит заголовок `Current` этой записи, поверх `2026.1.225-dev`. Она затрагивает общие `UdpOrderedChannel`, `UdpTransportOptions` и `ValidateUdpTransportOptions()` (`Source/Common/NetworkUdp.h`), UDP-сервер (`Source/Server/NetworkServer-UdpSockets.cpp`) и UDP-клиент (`Source/Client/NetworkClient-UdpSockets.cpp`) на каждой платформе, которая использует UDP, и общие настройки `Network.UdpResendMargin` и `Network.UdpMaxResendTimeout`, которые заменяют `Network.UdpResendTimeout`. TCP, WebSockets и межпоточный транспорт, рукопожатие UDP, формат пакета и `UDP_PACKET_VERSION` 2, а также остальные настройки UDP не меняются.
- **`Network.UdpResendTimeout`.** Прежний смысл: число миллисекунд `int32`, по умолчанию `150` (значения меньше `1` считались `1`), которое каждый неподтверждённый пакет ждал перед каждой повторной отправкой. Новый смысл: `Network.UdpResendMargin` (`int32`, миллисекунды, по умолчанию `150`) — наименьшее ожидание сверх сглаженной круговой задержки, а `Network.UdpMaxResendTimeout` (`int32`, миллисекунды, по умолчанию `5000`) ограничивает каждое ожидание, включая удвоенные ожидания пакета, отправляемого снова, и односекундное ожидание до первого замера. Единица измерения, надёжный порядок, окно отправки, `Network.UdpRedundancy` и формат подтверждений сохраняют смысл. Равные значения двух настроек закрепляют каждое ожидание на этом значении, то есть дают прежний фиксированный таймер.
- **Обнаружение.** Основной конфиг, который инициализирует каждую экспортируемую настройку, как это делают поставляемые примеры, проваливает запекание конфига с `Uninitialized server setting Network.UdpResendMargin`, такой же строкой для `Network.UdpMaxResendTimeout` и соответствующими строками `Uninitialized client setting`. Оставшаяся `Network.UdpResendTimeout` появляется в журнале запекания только как `Unknown setting`, а нативный или скриптовый код, читающий `Settings.Network.UdpResendTimeout`, больше не компилируется. Неположительный запас или запас больше предела останавливает запуск сервера исключением `NetworkUdpException` (`UDP resend margin must be positive and not exceed the maximum resend timeout`); клиент сообщает о том же исключении и подключается по TCP. Найдите `UdpResendTimeout` в основном конфиге, профилях, подконфигах, командных строках запуска и скриптах, чтобы доказать, что больше нигде она не используется.
- **Шаги.** В каждом конфиге, профиле, подконфиге и командной строке, где задана `Network.UdpResendTimeout = <значение>`, напишите `Network.UdpResendMargin = <значение>` и добавьте `Network.UdpMaxResendTimeout = 5000`; основной конфиг, сохранявший значение по умолчанию, пишет `Network.UdpResendMargin = 150` и `Network.UdpMaxResendTimeout = 5000`, как четыре конфига примеров. Чтобы сохранить прежний фиксированный таймер, задайте обеим настройкам прежнее значение. Нативный код, который собирает `UdpTransportOptions`, задаёт `ResendMargin` и `MaxResendTimeout` вместо `ResendTimeout` и передаёт время прихода в `UdpOrderedChannel::HandleIncomingPayload()`. Пересоберите сервер и каждый клиент, затем перезапеките конфиги и ресурсы, чтобы у сервера и клиентов была общая новая версия совместимости.
- **Данные, сеть и откат.** Сохранённые данные, `MigrationRule`, идентичность Managed ABI, протокол обновлятора и формат ресурсов не меняются. Имена настроек входят в генерируемую версию совместимости, поэтому клиент, собранный до этого изменения, отклоняется как устаревший и получает новую сборку через обновлятор; ручной маркер совместимости в `Common.h` не меняется, потому что формат UDP на проводе тот же. Откат движка требует вернуть в конфиги `Network.UdpResendTimeout` вместо двух новых настроек.
- **Приёмка.** `NetworkUdp::AdaptiveResend` проверяет тайм-аут после первого замера, запас сверх устойчивой и быстрой круговой задержки, правило Карна, удвоение для отдельного пакета вплоть до предела, отказ для неверных границ и передачу через узкое место, которая отправляет каждый пакет один раз, тогда как равные границы отправляют очередь повторно. `NetworkUdp::OrderedChannel` покрывает односекундное ожидание до первого замера, а интеграционные тесты UDP-клиента и сервера работают на новых настройках.

## 2026.1.225-dev - 2026-12-16

### Исправлено

- Сервер подбирает размер каждого ответа обновлятора по тому, как быстро до клиента дошёл предыдущий, чтобы ответ уходил за четверть `ServerNetwork.ClientPingTime`. Раньше каждый ответ занимал весь `Network.UpdateFileMaxPortionSize`; на канале, который не успевал доставить такой ответ за интервал пинга, пинг сервера ждал за ним, и сервер отключал скачивающего клиента по `PingTimeout`. Первый ответ соединения проверяет канал размером 16 КиБ (`ServerConnection::UPDATE_PORTION_PROBE_SIZE`), а ограничение размера остаётся между этим размером и `Network.UpdateFileMaxPortionSize`. Нативный API: `ServerConnection::TakeUpdatePortionSize()`.

### Миграция

- Миграция проекта не требуется. Сообщения протокола и настройки не изменились, а клиент и раньше дозапрашивал остаток диапазона после более короткого ответа, поэтому уже установленные клиенты скачивают обновление через исправленный сервер без обновления клиента. `Network.UpdateFileMaxPortionSize` остаётся верхней границей ответа; на быстром канале ответы достигают её за несколько запросов.

## 2026.1.224-dev - 2026-12-16

### Исправлено

- При загрузке карты по кадрам клиент отвечает на пинги и обрабатывает ответы даже за отложенными игровыми сообщениями. Загрузка дольше интервала пинга не обрывает соединение, пока клиент продолжает обслуживать сеть.

### Миграция

- Миграция проекта не требуется. Формат сообщений, настройки тайм-аутов и порядок игровых сообщений не изменились.

## 2026.1.223-dev - 2026-12-16

### Исправлено

- `Client.Language`, сохранённый в локальном конфиге (`LocalSettings.focfg`), применяется, только если его объявляет `Baking.BakeLanguages`. Раньше клиент принимал любой сохранённый код без проверки, поэтому код, которого нет в сборке (например, переименованный в проекте), запускал клиент вообще без текстов. Теперь клиент пишет в лог `Saved language '<code>' is not baked, using '<code>'` и переходит на первый язык `Baking.BakeLanguages`. Значение `--Client.Language` из командной строки по-прежнему переопределяет локальный конфиг и не проверяется.

### Миграция

- Миграция проекта не требуется: сохранённый язык, который собирает сборка, применяется как раньше. Проект, переименовывающий или убирающий код языка, по-прежнему переписывает сохранённый код в своём стартовом хуке, чтобы сохранить выбор игрока; без этого игрок получает первый язык `Baking.BakeLanguages`.

## 2026.1.222-dev - 2026-12-16

### Добавлено

- Клиентская настройка `View.DepartedMapRetainTime` (миллисекунды, по умолчанию `0`). При положительном значении смена карты не уничтожает покидаемую карту, а сохраняет её как покинутую: её сущности продолжают двигаться по полученным путям и проигрывать анимации, камера остаётся там, где её последний раз видел игрок, `OnScreenScroll` для неё не вызывается, а выбранный персонаж на ней начинает обычное затухание. Движок уничтожает её, когда после `PlaceToGameComplete` истекает время удержания, при следующей смене карты, при отключении и при завершении работы.
- Клиентские `Game.HasDepartedMap`, `Game.DepartedMap`, `Game.ReleaseDepartedMap()`, `Map.IsDeparted()` и `Critter.IsOnDepartedMap()`. Обработчик отличает покинутую карту и её существ от текущих, даже если у них один ID сущности, а скрипт рисует покинутую карту через `Map.DrawMap()` для живого перехода и может завершить удержание раньше; карта уничтожается перед своей следующей обработкой, вне скриптового вызова. Нативный API: `ClientEngine::GetDepartedMap()`, `ClientEngine::ReleaseDepartedMap()`, `MapView::MarkDeparted()` и `MapView::IsDeparted()`.
- Клиентская настройка `View.MapArrivalFrameBudget` (миллисекунды на кадр, по умолчанию `0`). При положительном значении клиент создаёт статические предметы прибывающей карты и разбирает сообщения до её `PlaceToGameComplete` с этим сроком на кадр или столько, сколько занял остаток более медленного кадра, поэтому долгая загрузка карты распределяется на несколько кадров, а покинутая карта и интерфейс продолжают анимироваться. Сообщения после смены карты ждут, пока карта не получит все статические предметы, и после этого срабатывает `OnMapLoad`. Нативный API: `MapView::StartStaticDataLoading()`, `MapView::ContinueStaticDataLoading()`, `MapView::IsStaticDataLoading()` и `ClientConnection::SetInboundDeadline()`.
- Документация: руководство по клиентскому runtime описывает [покинутую карту](../explanation/runtime/client.md#покинутая-карта) и [бюджет прибытия на карту](../explanation/runtime/client.md#бюджет-прибытия-на-карту).

### Изменено

- `ClientEngine::CleanupSpriteCache()` чистит `CritterFramesCache`, только когда нет ни текущей, ни покинутой карты, потому что представления существ на карте заимствуют из него кадры.
- `MapView::LoadStaticData()` заменён на `StartStaticDataLoading()` и `ContinueStaticDataLoading()`. `Net_OnLoadMap` теперь читает пользовательские сущности локации и карты до создания статических предметов, а `OnMapLoad` в любом случае срабатывает после статических предметов.

### Исправлено

- Ход, завершившийся на покинутой карте, больше не сообщает серверу о прибытии. Если выбранный персонаж шёл в момент ухода с карты на глобальную, конец этого хода на удерживаемой карте вызывал `No current map` в `ClientEngine::Net_SendMoveFinished`, а после перехода на другую карту называл существо покинутой карты на новой.

### Миграция

- Изменения контента, скриптов и сохранённых данных не требуются: при значении по умолчанию `View.DepartedMapRetainTime = 0` смена карты, как и прежде, сразу уничтожает карту. Проект, включающий удержание, проверяет свои обработчики событий отрисовки карты, событий анимации существ и обратных вызовов сущностей карты: теперь они вызываются и для покинутой карты и её существ, пока `Game.CurMap` уже новая карта; покинутая копия выбранного персонажа имеет тот же ID сущности, что и новый выбранный персонаж.
- Нативный код, вызывавший `MapView::LoadStaticData()`, вызывает `StartStaticDataLoading()`, а затем `ContinueStaticDataLoading(std::nullopt)`. Проект, включающий `View.MapArrivalFrameBudget`, проверяет свои покадровые обработчики на `Game.CurMap` без выбранного персонажа и с частью статических предметов между `OnPreLoadMap` и `OnMapLoad`.

## 2026.1.221-dev - 2026-12-15

### Исправлено

- Тест прогресса серверного агента ждёт, пока скрипт сообщит прогресс: операция становится выполняемой чуть раньше сообщения, и проверка падала на медленном раннере. Тест пакетного агента объявляет пустой пакет ресурсов: сборка с отладочным выводом AngelScript читает список пакетов до первого этапа.

### Миграция

- Изменений в проектах, контенте и сохранённых данных не требуется.

## 2026.1.220-dev - 2026-12-15

### Исправлено

- Исходники интерфейса агентов из `2026.1.218-dev` приведены к форматированию репозитория, и проверка форматирования проходит.
- Значения JSON, созданные из другого значения JSON, объявляются пустыми скобками и присваиваются. Фигурные скобки давали массив из одного элемента на Clang 20 и новее, из-за чего `app.info` и тесты инструментов агента падали. Управляемые пробы build-tools подменяют `AgentTools`, а охранник настроек тестов viewer очищает и `ListWidth`.

### Миграция

- Изменений в проектах, контенте и сохранённых данных не требуется.

## 2026.1.219-dev - 2026-12-15

### Исправлено

- `AgentHost::RegisterTool` регистрирует инструмент без схемы входа на любом компиляторе. Схема по умолчанию — пустой объект, которому добавляется ключ `type`; прежняя инициализация фигурными скобками давала массив на libstdc++ и отклоняла `app.info`.
- Страница выведенного из эксплуатации русского маршрута `Examples/AiControlSample/README.ru.md` удалена: язык её отрисовки не мог совпасть с локалью маршрута, и проверка отрисованной документации падала.

### Миграция

- Изменений в проектах, контенте и сохранённых данных не требуется.

## 2026.1.218-dev - 2026-12-13

### Добавлено

- Интерфейс агентов для каждой включённой роли приложения ([ADR-0007](../contributing/decisions/0007-agent-interface-for-engine-applications.md)). Agent host, принадлежащий движку (`Source/Common/AgentHost.h/.cpp`, класс `AgentHost`), говорит на FOnline Agent Protocol `fonline-agent/1`: NDJSON JSON-RPC 2.0 поверх TCP на loopback с handshake `initialize`, `ping`, `status`, `tools/list`, `tools/call`, `operations/get`, `operations/cancel`, `resources/list`, `resources/read` и `events/read`. Tools объявляют один scope (`observe`, `control`, `develop`, `operate`) и контекст выполнения (`Immediate`, `MainLoop`, `Worker`); вызовы становятся операциями с прогрессом, отменой и событиями завершения; вызовы `develop` и `operate` аудируются до выполнения, вызовы `operate` требуют причину и ограничены по частоте для каждой метки токена (`-32006`), а нативная политика вызовов (`AgentHost::SetCallPolicy`, тип `AgentCallPolicy`) может отклонить любой вызов с причиной (`-32003`) до аудита и выполнения. Встроенные tools: `app.info`, `app.status` и `app.log` (последние 256 строк лога) на каждом host; `app.settings` (текущие значения, `Server.DbStorage` и имена, похожие на секретные, замаскированы) и деструктивный `app.quit` с `dryRun` на host каждого приложения, `control` у клиентов, mapper и viewers (кроме встроенных клиентов) и `operate` у сервера, без него, если маска сборки не содержит этот scope; `frontend.capture` (PNG цели отрисовки сцены, а во viewers — цели предпросмотра, inline или под `Common.UserWritablePath`), `frontend.window` и `frontend.window_set` на host клиента, mapper и viewers; `client.state` на host клиента и mapper и `frontend.input` (упорядоченные события мыши, колеса, клавиш и текста через `ClientEngine::ProcessInputEvent`) на host клиента; `mapper.maps`, `mapper.open`, `mapper.select`, `mapper.place`, `mapper.delete` и `mapper.save` у mapper; `viewer.state` и `viewer.select` у viewers анимаций, частиц и геометрии; `baker.status` и `baker.cancel` у Baker; `server.status`, `server.players`, `server.maps` и `server.entity` на сервере. Канонический контракт — `BuildTools/AgentProtocol.json`, из которого `BuildTools/docs_agent_protocol.py` генерирует [справочник Agent Protocol](agent-protocol/index.md). Руководства: [Agent Protocol](../how-to/agent-protocol.md), [Встраивание agent host в приложения движка](../how-to/project/agent-host.md) и [Подключение ИИ-клиентов через MCP gateway агентов](../how-to/project/agent-mcp.md).
- Параметр CMake `FO_AGENT_INTERFACE_ROLES` (строка, по умолчанию пустая) с записями `Role[:scopes]`, разделёнными пробелами или точками с запятой, по ролям `Client`, `Server`, `Mapper`, `Viewers` и `Baker`. На Windows, Linux и macOS он устанавливает `FO_HAVE_AGENT_INTERFACE`, `FO_HAVE_AGENT_<ROLE>` и `FO_AGENT_<ROLE>_SCOPES` (observe `1`, control `2`, develop `4`, operate `8`; `observe` добавляется всегда) и линкует новую `AgentLib` в перечисленные клиентскую, серверную и baker-библиотеки. `Mapper` и `Viewers` требуют `Client`; неизвестная роль или scope либо роль, указанная дважды, прерывают конфигурацию. `Baker` охватывает Baker, ASCompiler и ManagedScriptBaker.
- Группа настроек `Agent` в наборах настроек клиента и сервера: `Agent.Enabled`, `Agent.Host`, `Agent.Port`, `Agent.PortStride`, `Agent.EmbeddedIndex` (только для чтения), `Agent.EndpointDir`, `Agent.Tokens`, `Agent.Scopes`, `Agent.AuditFile`, `Agent.AuditEveryCall`, `Agent.OperateCallsPerMinute`, `Agent.MaxConnections`, `Agent.MaxQueuedOperations`, `Agent.MaxEvents` и `Agent.ReportFile`.
- Клиентские и серверные скриптовые методы `Game.AgentAvailable`, `Game.AgentRegisterTool`, `Game.AgentRegisterResource`, `Game.AgentPublishResource`, `Game.AgentPushEvent`, `Game.AgentReportProgress`, `Game.AgentCompleteOperation`, `Game.AgentFailOperation`, `Game.AgentIsCancelRequested`, `Game.AgentGetCallInfo`, `Game.AgentSetReady` и `Game.AgentGetStatus` (`Client_Game_Agent*` и `Server_Game_Agent*`).
- Agent host сервера: `ServerEngine::GetAgentHost()`, создаётся в конструкторе, запускается в `InitDoneJob`, останавливается в `Shutdown` до `OnFinish` и освобождается после него. Вызовы main loop выполняются в задаче пула воркеров нового типа `WorkerJobType::Agent`, которую пул никогда не удерживает, поэтому агенты продолжают работать, пока симуляция на паузе. `server.status` возвращает `sessionState`, `simulationPaused` и статистику, снимаемую раз в секунду; `server.players`, `server.maps` и `server.entity` читают игроков без сетевых адресов, карты с их счётчиками и нестандартные текстовые свойства одной сущности, маскируя значения свойств с именами по `Common.SecretSettingTokens`, и сами берут покрытие каждой сущности в задаче агента.
- Agent host клиента: `ClientEngine::GetAgentHost()`, создаётся до инициализации клиентских модулей, запускается после неё, обслуживается раз в кадр перед `OnLoop` и освобождается после `OnFinish`. Mapper создаёт свой host с ролью `Mapper` и обслуживает вызовы main loop в `MapperEngine::MapperMainLoop` перед `OnLoop`. Viewers анимаций, частиц и геометрии создают движок с новым `ClientAgentRole::Viewer`, поэтому их скрипты не видят host, и запускают host роли `Viewers` через `ClientEngine::StartViewerAgentHost`, когда viewer создан; каждый кадр обслуживает вызовы main loop до отрисовки. Без роли `Viewers` они выбрасывают `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`) при запуске, если установлен `Agent.Enabled`. Серверные приложения дают каждому встроенному клиенту `Agent.EmbeddedIndex`, начиная с единицы; фиксированный `Agent.Port` смещается на `Agent.EmbeddedIndex * Agent.PortStride`.
- Декларативные tools Managed C# в CoreScripts (`Source/Scripting/Managed/CoreScripts/AgentTools.cs`): `AgentToolAttribute` и `AgentToolScope` превращают статический метод сборки роли в tool, схема входа которого строится из параметров, `AgentToolArgAttribute` описывает и сужает один аргумент, параметр `AgentToolCall` получает вызов, возвращаемое значение сериализуется с именами членов в camelCase, а `AgentToolException` завершает операцию ошибкой как ожидаемый исход. `Initializator.Initialize` проверяет объявления до инициализаторов модулей и регистрирует их после них, если `Game.AgentAvailable` равно `true`; неверное объявление останавливает инициализацию с `InvalidOperationException`. См. [Объявление tools атрибутами в Managed C#](../how-to/project/agent-host.md#объявление-tools-атрибутами-в-managed-c).
- `RegisterAgentAppTools` (`AgentHost.h`) регистрирует `app.settings` и `app.quit` на host приложения; `GlobalSettings::IsSecretSettingName` стал публичным, а `GlobalSettings::CollectSettingTexts` возвращает все настройки текстом с замаскированными секретными значениями; `ClientEngine::CaptureScreen` возвращает последний завершённый кадр, усреднённый до максимальной стороны, и обслуживает `Game.SaveScreenshot` и `Game.CaptureScreenshot`; `ClientEngine::CaptureTexture` делает то же для любой текстуры отрисовки.
- Пакетные приложения роли `Baker` ([руководство](../how-to/project/agent-host.md#пакетные-приложения)): при заданном `Agent.ReportFile` Baker, ASCompiler и ManagedScriptBaker пишут отчёт о запуске в формате JSON lines (заголовок `report`, строки `event` в форме событий host, одна строка `result` со `status` `succeeded`, `failed` или `cancelled`, счётчиками диагностик и сводкой), сбрасывая его на диск построчно; строки компиляторов вида `file(line[,column]): error|warning [code]: text` становятся событиями `diagnostic`. Baker с `Agent.Enabled` поднимает живой host с `baker.status`, `baker.cancel` (разрушительный, `dryRun`) и событиями `baker.progress` и `baker.finished`. Сборка без роли `Baker` выбрасывает `AgentInterfaceException`, когда какая-либо из этих настроек его запрашивает. Новый native API: `AgentReport`, `ParseAgentDiagnostic` и `MakeAgentLogEvent` (`AgentHost.h`), `BatchAppAgent` (`Source/Tools/BatchAppAgent.h`), а также `MasterBaker::SetProgressCallback` с `MasterBakerProgress`, `MasterBaker::RequestCancel` и `MasterBaker::GetFailureMessage`. Шлюз добавляет `fo_report` для отчётов о запуске и стандартную роль запуска `baker`.
- Защита релиза `BuildTools/agent_release_guard.py`: `config --cmake-cache <file> --allow <roles|none>` отвергает конфигурацию, чей `FO_AGENT_INTERFACE_ROLES` превышает разрешённые роли и scopes, а `binaries <paths> --expect <roles|none>` отвергает упакованные бинарники, чей маркер сборки агентов отличается от ожидаемых ролей, или любой host в поставляемом клиенте; пути без единого бинарника тоже не проходят. Каждый бинарник, который линкует host, несёт маркер `FONLINE-AGENT-INTERFACE roles=<Role>=<mask>+...;`, который идентичность host также сообщает как `buildMarker`. См. [Host вне поставляемых клиентов](../how-to/project/agent-host.md#host-вне-поставляемых-клиентов).
- `AgentInterfaceException`, объявленное в каждой сборке, и `tcp_server::local_port()`, который сообщает привязанный порт, включая выбранный системой после прослушивания порта `0`.
- `BuildTools/agent_client.py` (эталонный клиент), `BuildTools/agent_mcp` (MCP gateway, который создаёт по одному MCP tool на каждый tool приложения и запускает каждую роль приложения), `Examples/AgentSample` (нейтральный к проекту пример host и smoke), домен contract diff `agent-protocol` и их тесты.
- Решение записано в [ADR-0007](../contributing/decisions/0007-agent-interface-for-engine-applications.md).

### Изменено

- Серверное чтение изображений (`Game.LoadImage`, `ServerImage.GetSize`, `ServerImage.GetColor`) описано в разделе [Чтение собранных изображений на сервере](../how-to/content/image-format.md#read-baked-images-on-the-server); поведение не изменилось.
- Описание `Common.FatalOnReportedError` называет запуски под управлением агентов вместо запусков AI-control; сама настройка не изменилась.
- Инвентарь native-codegen `ApiContract` меняется с `SymbolCount=2603` на `2633` с новым `InventorySha256` (добавлены 24 скриптовых метода агентов и 15 настроек `Agent.*`, удалены 9 скриптовых методов AiControl).
- `MasterBaker` больше не перемещается конструктором, потому что хранит флаг отмены; создавайте его на месте.

### Исправлено

- WebSocket-сервер отклоняет рукопожатие клиента, который не запросил подпротокол `binary`. `NetworkServer_WebSockets::OnValidate` выбирает подпротокол перегрузкой с `error_code` и возвращает `false` с предупреждением, где указан адрес клиента, поэтому клиент получает ответ HTTP 400, а `OnFail` сообщает об отклонённом рукопожатии. Раньше бросающая перегрузка выбрасывала `Selected subprotocol was not requested by the client` из `_server.run()`, и `Run()` через `report_and_continue` перезапускал весь цикл ввода-вывода на каждого такого клиента, не записывая его адрес. Клиенты, запросившие `binary`, принимаются как прежде. Маркер совместимости не менялся: соответствующий клиент ведёт себя так же.

### Удалено

- Клиентский listener и протокол AiControl: параметр CMake `FO_AI_CONTROL`, определение компиляции `FO_HAVE_AI_CONTROL`, `Source/Client/AiControlListener.h/.cpp` (`AiControlListener`, `AiControlListenerConfig`, `AiControlCommand`, `AiControlCommandResult`, `AiControlCommandHandler`, `AiControlException`), `ClientEngine::GetAiControl()`, клиентские скриптовые методы `Game.AiControlAvailable`, `Game.AiControlStart`, `Game.AiControlStop`, `Game.AiControlIsRunning`, `Game.AiControlPullCommand`, `Game.AiControlSetObservation`, `Game.AiControlPushEvent`, `Game.AiControlCompleteCommand` и `Game.AiControlGetStatus`, а также модульные тесты `AiControlListener*`.
- Инструменты AiControl: `BuildTools/ai_control_client.py`, `BuildTools/ai_control_mcp`, `BuildTools/AiControlProtocol.json`, `BuildTools/docs_ai_control_protocol.py`, `Docs/generated/ai-control-protocol.json`, домен contract diff `ai-control-protocol` и исполняемые файлы `Examples/AiControlSample`. Старые адреса документации остаются указателями legacy route.

### Миграция

Записи ниже относятся к каждому проекту, который использовал что-либо, появившееся вместе с AiControl listener в `2026.1.133-dev` или позже, начиная с этой версии и до текущей. Они заменяют поверхность за один шаг: старых имён не остаётся, и каждое старое использование падает при конфигурации, компиляции, запекании или подключении. Маркер сетевой совместимости не меняется (`FO_COMPATIBILITY_VERSION` прежний), сохранённые данные не меняются и `MigrationRule` не нужен, форматы ресурсов не меняются; метаданные каждой роли меняются, поэтому пересоберите все роли и перезапеките все ресурсы и конфиги из одной ревизии. Проекту, который никогда не использовал AiControl, нужно лишь объявить группу настроек `Agent` (запись 5) и пересобраться.

- **1. Параметр CMake `FO_AI_CONTROL` и определение `FO_HAVE_AI_CONTROL` → `FO_AGENT_INTERFACE_ROLES` и определения ролей.**
  - Было: `FO_AI_CONTROL` (`BOOL`, по умолчанию `OFF`) компилировал listener в клиентские сборки и сборки Mapper для Windows, Linux и macOS и устанавливал `FO_HAVE_AI_CONTROL=1`. Стало: `FO_AGENT_INTERFACE_ROLES` перечисляет роли; `FO_AI_CONTROL=ON` соответствует `Client Mapper` со всеми scopes, а `OFF` — пустому значению. Поставляемые клиенты по-прежнему ничего не несут: не включайте в их значение `Client`. Сервер и другие роли — новый выбор, а не перевод старого параметра.
  - До: `SetOption(FO_AI_CONTROL ${PROJECT_AI_CONTROL})`. После: `if(PROJECT_AGENT_INTERFACE)` + `SetOption(FO_AGENT_INTERFACE_ROLES "Client Mapper Server")` + `endif()` или передача строкового параметра проекта. Native-проверки меняются с `#if FO_HAVE_AI_CONTROL` на `#if FO_HAVE_AGENT_CLIENT` (или `FO_HAVE_AGENT_SERVER`, `FO_HAVE_AGENT_MAPPER`).
  - Обнаружение: `git grep -nE "FO_AI_CONTROL|FO_HAVE_AI_CONTROL"` по файлам CMake, presets, CI workflows и native-исходникам. `SetOption` и `SetOptionValues` останавливают конфигурацию сообщением `SetOption: FO_AI_CONTROL was removed. List the roles that carry the agent host in FO_AGENT_INTERFACE_ROLES as Role[:scopes] entries, for example Client; leave Client out of shipping clients` (или в форме `SetOptionValues:`). Не перечисляйте `Viewers` или `Baker` ради замены чего-либо: `Viewers` добавляет host только viewers, а `Baker` добавляет только отчёты пакетных запусков и host Baker. Запись кеша `-DFO_AI_CONTROL=ON` не отклоняется; CMake лишь перечисляет её под `Manually-specified variables were not used by the project`. `#if FO_HAVE_AI_CONTROL` молча компилируется как ложь, потому что неопределённый макрос равен `0`, поэтому для него единственное средство обнаружения — grep.
- **2. Native API listener → `AgentHost`.**
  - Было: `ClientEngine::GetAiControl()` возвращал `AiControlListener`; `RegisterCommandHandler(type, handler)` со слотами `AiControlCommand` (`TargetId`, `ItemId`, `AuxId`, `X`, `Y`, `ScreenX`, `ScreenY`, `IntArg`, `StringArg`, `Append`, `ParamsJson`) и `AiControlCommandResult {Success, Message}`; пустой тип был запасным обработчиком; обработчики выполнялись раз в кадр перед `OnLoop`. Стало: `ClientEngine::GetAgentHost()` или `ServerEngine::GetAgentHost()` возвращает `nptr<AgentHost>`, равный null, пока `Agent.Enabled` выключен. Каждый тип команды становится одним tool: `AgentToolDesc` (имя, заголовок, описание, группа, JSON-схема входа, один scope, контекст выполнения, флаги) и `AgentToolHandler`, который получает `AgentCall` (`OperationId`, `ToolName`, `ArgumentsJson`, `ActorJson`, `Reason`, `TokenLabel`, `DryRun`) и возвращает `optional<AgentToolResult>` (`Success`, `ResultJson`, `Error`); пустой результат оставляет операцию выполняющейся до `CompleteOperation`. Запасного tool нет: неизвестное имя tool host отклоняет с `-32004` (`Tool not found: <name>`). Tools `MainLoop` сохраняют прежний момент выполнения раз в кадр перед `OnLoop`. `AiControlException` становится `AgentInterfaceException`. Полный пример `ClientInitHook` есть в [руководстве по agent host](../how-to/project/agent-host.md#register-tools-natively).
  - Обнаружение: `git grep -nE "AiControl(Listener|ListenerConfig|Command|CommandResult|CommandHandler|Exception)|GetAiControl\(|AiControlListener\.h"` по `SourceExt/` и другому native-коду. Компилятор останавливается на отсутствующем заголовке `AiControlListener.h` или отсутствующем члене `GetAiControl` (MSVC `C1083`/`C2039`, Clang `file not found`/`no member named 'GetAiControl'`).
- **3. Клиентские скриптовые методы `Game.AiControl*` → `Game.Agent*`.**
  - `Game.AiControlAvailable` → `Game.AgentAvailable` (теперь `true` только когда роль скомпилирована и `Agent.Enabled` запустил host, а не просто при компиляции). `Game.AiControlStart(host, port, token, maxQueuedCommands, maxEvents)` и `Game.AiControlStop()` → удалены; движок запускает и останавливает host по настройкам `Agent.*` (запись 5). `Game.AiControlIsRunning()` → `Game.AgentAvailable`. `Game.AiControlSetObservation(json)` → один раз `Game.AgentRegisterResource(uri, descriptorJson)`, затем `Game.AgentPublishResource(uri, json)` с полным документом. `Game.AiControlPushEvent(json)` → `Game.AgentPushEvent(topic, dataJson)` с явной темой через точку. `Game.AiControlPullCommand(...)` и `Game.AiControlCompleteCommand(commandSeq, success, message)` → по одному `Game.AgentRegisterTool(name, descriptorJson, handler)` на тип команды, чей `handler(uint64 operationId, string argumentsJson)` завершает вызов через `Game.AgentCompleteOperation(operationId, resultJson)` или `Game.AgentFailOperation(operationId, error)`. `Game.AiControlGetStatus()` → `Game.AgentGetStatus()`.
  - Инварианты: обработчики по-прежнему выполняются в потоке клиентского цикла между вызовами скриптов; наблюдения и события по-прежнему JSON-объекты; каждая принятая команда или вызов по-прежнему завершается ровно один раз. Изменилось: слоты команд больше не декодируются, поэтому tool объявляет свои аргументы в `inputSchema`, а host проверяет их до вызова обработчика; прежняя последовательность команды `uint32` становится id операции `uint64`.
  - Серверная роль получает те же методы (`Server_Game_Agent*`).
  - Обнаружение: `git grep -nE "Game\.AiControl[A-Za-z]+"` по скриптам AngelScript и Managed C#. Компиляция AngelScript останавливается с `No matching symbol '<name>'` или `'<name>' is not a member of '<type>'`; Managed C# — с `CS0117` (`'Game' does not contain a definition for 'AiControlStart'`). Полный скриптовый tool есть в [руководстве по agent host](../how-to/project/agent-host.md#register-tools-from-scripts).
- **4. Строковый протокол AiControl → `fonline-agent/1`.**
  - Старые методы → новые: `auth` → `initialize` с `protocolVersion` `fonline-agent/1`, запрошенными `scopes` и секретом в `params.token` (один раз на соединение); `ping` → `ping`; `status` → `status` или tool `app.status`; `observe` → `resources/read` ресурса проекта, заменившего наблюдение; `events` → `events/read` с курсором последовательности, фильтрами тем и `waitMs`; `act` → `tools/call` tool проекта, заменившего тип команды, затем `operations/get` или события `operation.*`. События `command_completed` → результаты операций и `operation.completed`; события `runtime_exception` → `app.log`. Порт по умолчанию `43011` убран: `Agent.Port = 0` выбирает свободный порт, о котором сообщает endpoint-файл в `Agent.EndpointDir`. Алиасов нет: старый клиент получает ошибки JSON-RPC, потому что первым должен идти `initialize`.
  - Обнаружение: `git grep -nE "\"method\"\s*:\s*\"(auth|observe|act)\"|43011|FONLINE_AI_TOKEN"` по инструментам и тестам проекта. Подробности wire: [методы Agent Protocol](agent-protocol/methods.md).
- **5. Проектные настройки `AiControl.*` → группа движка `Agent`.**
  - Проекты объявляли собственные настройки (`///@ Setting` с именами вроде `AiControl.Enabled`, `Host`, `Port`, `PortStride`, `Token`, `MaxQueuedCommands`, `MaxEvents`, `ObservationInterval`) и передавали их в `Game.AiControlStart`. Сопоставьте их с `Agent.Enabled`, `Agent.Host`, `Agent.Port`, `Agent.PortStride`, `Agent.Tokens` (`label:scope,scope:secret`; храните секрет в `$TARGET_ENV{NAME}` или `$TARGET_FILE{path}`), `Agent.MaxQueuedOperations` и `Agent.MaxEvents`; интервал наблюдения остаётся выбором проекта, когда вызывать `Game.AgentPublishResource`. Затем удалите проектные объявления и их ключи в конфигах.
  - Каждый главный конфиг, перечисляющий настройки, должен объявить всю группу, с этими значениями по умолчанию, если проект не выбрал другие:

    ```ini
    Agent.Enabled = False
    Agent.Host = 127.0.0.1
    Agent.Port = 0
    Agent.PortStride = 1
    Agent.EmbeddedIndex = 0
    Agent.EndpointDir =
    Agent.Tokens =
    Agent.Scopes = observe control develop operate
    Agent.AuditFile =
    Agent.AuditEveryCall = False
    Agent.OperateCallsPerMinute = 30
    Agent.MaxConnections = 4
    Agent.MaxQueuedOperations = 64
    Agent.MaxEvents = 2048
    Agent.ReportFile =
    ```

  - Обнаружение: config baker пишет `Uninitialized server setting Agent.<Name>` и `Uninitialized client setting Agent.<Name>` для каждого отсутствующего ключа и завершается ошибкой `Main config baking error`. Оставшиеся ключи удалённой проектной настройки записываются в лог как `Unknown setting AiControl.<Name> = <value>`; найдите их через `git grep -nE "^\s*AiControl\." -- "*.fomain"`.
- **6. Порты агентов встроенных клиентов переходят в движок.**
  - Было: проектный `ClientStartupSettingsHook` вычислял порт для каждого встроенного клиента (например, базовый порт плюс индекс клиента) для `Game.AiControlStart`. Стало: сервер задаёт `Agent.EmbeddedIndex`, начиная с единицы, до вызова hook, а фиксированный `Agent.Port` смещается на `Agent.EmbeddedIndex * Agent.PortStride`; с `Agent.Port = 0` каждый host пишет `client-<pid>-<index>.json`. Удалите проектное вычисление портов; hook не должен записывать `Agent.EmbeddedIndex`. Держите `Agent.Enabled` выключенным в настройках viewers анимаций, частиц и геометрии, которые отклоняют его при запуске. Настройки и auth identity, которые hook задаёт для других целей, не затрагиваются.
  - Обнаружение: проверьте `ClientStartupSettingsHook` на вычисление портов из `client_index`.
- **7. Переименования BuildTools и примера.**
  - `BuildTools/ai_control_client.py` → `BuildTools/agent_client.py`: команды `ping`, `status`, `observe`, `events`, `act` → `ping`, `status`, `read <uri>`, `events`, `call <tool> --arguments <json>`, а также `endpoints`, `info`, `tools`, `operation`, `cancel` и `resources`; переменная токена — `FONLINE_AGENT_TOKEN` (`--token-env` остаётся).
  - `BuildTools/ai_control_mcp` → `BuildTools/agent_mcp`: запуск `python3 Engine/BuildTools/agent_mcp --project-root . ...`; проектные модули импортируют `agent_mcp.registry` и `agent_mcp.schemas` вместо `ai_control_mcp.*`; `context.observe`/`context.act` становятся `context.read_resource`/`context.call`/`context.call_result`; tools приложений генерируются из каждого host, а профили, готовность и launch-рецепты задаются вызовами registry. См. [руководство по gateway](../how-to/project/agent-mcp.md), раздел «Проектные модули».
  - `BuildTools/AiControlProtocol.json` → `BuildTools/AgentProtocol.json`; `BuildTools/docs_ai_control_protocol.py` → `BuildTools/docs_agent_protocol.py`; `Docs/generated/ai-control-protocol.json` → `Docs/generated/agent-protocol.json`; страницы справочника в `Docs/en/reference/agent-protocol/`; домен contract diff `ai-control-protocol` → `agent-protocol`; `Examples/AiControlSample` → `Examples/AgentSample` (`agent_sample.py`, `run_smoke.py`, `validate.py`).
  - Обнаружение: `git grep -nE "ai_control_client|ai_control_mcp|AiControlProtocol\.json|docs_ai_control_protocol|ai-control-protocol|AiControlSample"` по инструментам, задачам и CI проекта. Python падает с `No such file or directory` или `ModuleNotFoundError: No module named 'ai_control_mcp'`.
- **8. Порядок и приёмка.** Обновите значение CMake (запись 1), перегенерируйте и пересоберите каждую роль, перенесите native-код (запись 2) и скрипты (запись 3), объявите группу `Agent` (запись 5), перезапеките конфиги и ресурсы, затем переведите инструменты (записи 4 и 7). Приёмка: конфигурация с `FO_AI_CONTROL` падает с сообщением выше; шаблоны grep ничего не находят; каждая роль компилируется и запекается; сборка для разработки отвечает на `python BuildTools/agent_client.py --endpoint-dir <dir> call app.status` для каждой включённой роли и каждого tool проекта; конфигурация поставляемого клиента без `Client` сообщает `Game.AgentAvailable == false`. Откат — полный возврат к предыдущей ревизии движка с её конфигами и сборками; смешанные наборы ресурсов не поддерживаются.
- Менять проект, контент и сохранённые данные не нужно. Собственный WebSocket-клиент обязан указывать `binary` среди запрашиваемых подпротоколов.


## 2026.1.217-dev - 2026-12-12

### Изменено

- Плоские существа и плоские динамические предметы рисуются полосами земли. `MapView` режет такую картинку на горизонтальные полосы, по одной на строку земли текущего кадра, и сортирует каждую полосу вместе со стоящими спрайтами строки, которую она покрывает. Поэтому часть трупа или добычи, лежащая перед стеной, статуей или аркой, больше не закрывается частями их картинки, нависающими над строками перед их гексом, а труп, упавший от камеры, по-прежнему не закрывает существ, стоящих на покрытых им строках. Новые `DrawOrderType::GroundCritter` (`20`) и `GroundItem` (`21`) сортируются в группе стоящих спрайтов перед стоящими предметами своей строки, а добыча лежит поверх трупа своей строки. `MapView::DrawHexCritter` рисует плоское существо полосами `GroundCritter` вместо одного спрайта `FlatCritter`, а `MapSpriteList::GetItemDrawOrder` называет `GroundItem` для динамического плоского предмета, а `MapView::DrawHexItem` рисует его, включая его копии `DrawMultihexLines` и `DrawMultihexMesh`, полосами `GroundItem`. Каждая полоса сохраняет исходный гекс, поэтому свет, опорная глубина, скрытие и запросы гекса сущности остаются как у целой картинки. Правило полос задают `MapSprite::SetGroundBand`, `GetClipY`, `GetClipMapY`, `IsClipYOrigin`, `GetGroundBandShifts` и `MapSpriteList::IsGroundBandDrawOrder`. `SpriteManager::DrawSprites` пересекает вертикальное отсечение с горизонтальным, пишет для полосы постоянную глубину и рисует картинку, которую нельзя резать, один раз через полосу в центре гекса. `MapView::GetItemAtScreen` учитывает вертикальное отсечение, а `MapView::GetCritterAtScreen` сравнивает плоское существо через полосу под указателем. Статичные плоские предметы, скриптовые спрайты `MapSpriteHolder` и значения существующих элементов `DrawOrderType` не меняются. Маркер совместимости не меняется: порядок — только клиентское представление.
- Документация: руководство по рендерингу описывает [полосы земли плоских спрайтов](../explanation/rendering/index.md#полосы-земли-плоских-спрайтов), а руководства по представлению предметов и формату прототипов описывают динамический предмет с `DrawFlatten` как полосы земли.
- Примеры задают наборы текстов прототипов. В MinimalMultiplayer клиент получает общедоступную коллекцию Items для названия сигнального контейнера. Исправлены переходы к разделам об отрисовке и временной совместимости.

### Миграция

- Изменения контента, скриптов и сохранённых данных не требуются. Проверьте видимый порядок: часть трупа или динамического плоского предмета на ближней экранной строке теперь рисуется поверх стоящего спрайта дальней строки, картинка которого нависает над ней, как это делает стоящий спрайт той ближней строки. Слой тумана, добавленный на `FlatCritter` или `FlatItemAfterLight`, рисуется до полос земли, поэтому трупы и добыча теперь ложатся поверх него; добавьте его на более поздний порядок, если он должен их покрывать. Нативный код, сравнивавший порядок рисования спрайта карты существа или предмета с `FlatCritter` или `FlatItemAfterLight`, теперь получает `GroundCritter` или `GroundItem`, а код, обходящий спрайты карты такой сущности, находит по спрайту на полосу через `HexView::GetExtraMapSprites`.

- При обновлении конфигурации примера укажите Baking.ProtoTextPacks для используемых типов прототипов. Добавляйте Items в Baking.ClientTextCollections только при открытом содержимом всех записей. Пересоберите ресурсы сервера и клиента вместе. Миграция сохранений и протокола не нужна.

## 2026.1.216-dev - 2026-12-11

### Добавлено

- Серверный `Critter.ObserversClientCall.<Name>(args...)` отправляет вызов `///@ RemoteCall Client` каждому наблюдателю существа: игрокам, чьи существа сейчас его видят, и зрителям его карты. Собственный игрок существа никогда не считается наблюдателем, участники его группы вне карты наблюдателями не являются, а существо без наблюдателей ничего не отправляет. AngelScript регистрирует его как `CritterObserversRemoteCaller`; Managed C# генерирует `ObserversClientCall => new RemoteCaller(this, true)` рядом с `PlayerClientCall`. В нативном коде `BaseEngine::SendRemoteCall` и `HandleOutboundRemoteCall` принимают `RemoteCallAudience` (`Owner` или `Observers`, `Source/Common/Common.h`), сервер доставляет `Observers` через новый `Critter::Broadcast_RemoteCall`, а аудитория наблюдателей без существа в роли вызывающей стороны выбрасывает `Observer remote call requires a critter caller`. Движок не фильтрует payload.
- Серверный `Item.IsPublic()` сообщает `Item::CanSendItem(true)`: предмет не скрыт и лежит на гексе карты или в слоте существа, у которого записи `Critter.CritterSlotEnabled` и `Critter.CritterSlotSendData` равны `true`. Проект решает с его помощью, может ли payload для наблюдателей называть предмет.
- Клиентское событие `Game.OnCritterItemMoved(Critter cr, Item? item, CritterItemSlot fromSlot, CritterItemSlot toSlot, bool localCall)`. `Net_OnCritterMoveItem` вызывает его после применения смены слота, о которой сообщил сервер, с `item`, равным null, когда этот клиент не может видеть предмет, и после этого снова обновляет представление существа; обновление публичного инвентаря его не вызывает. `Critter.MoveItemLocally` вызывает его один раз для перемещённого предмета с установленным `localCall`, а для предсказанного выбрасывания — с `toSlot`, равным `Outside`, пока предмет ещё находится в инвентаре.
- Клиентский `Critter.FadeUp()` перезапускает появление существа на карте с полной прозрачности; для существа вне представления карты он ничего не делает.
- Клиентский `Map.GetCrittersAtScreenPos(ipos pos, int32 extraRange)` возвращает каждое видимое существо карты, чей прямоугольник представления, расширенный на `extraRange`, содержит экранную позицию, сверху вниз и включая выбранное существо. Отрицательный `extraRange` выбрасывает `Extra range arg is negative`. Нативно: `MapView::GetCrittersAtScreen` и `MapView::IsCritterHit`.
- Серверный нативный `MapManager::NextOffMapGroupRevision` берёт ревизии групп вне карты из одного монотонного счётчика движка.
- Посаженные седоки: описание модели объявляет `Seat <bone>` и `SeatIk <seat> <chain> <target>`, тело седока — `IkChain <name> <start> <mid> <end>`, а клиентские скрипты вызывают `Critter.MountCritter(rider, seatBone)` / `Critter.UnmountCritter(rider)`, чтобы нарисовать собственную модель прикреплённого криттера на месте в том же кадре атласа и с той же тенью. Седок сохраняет анимацию, слои и колбэки; перечисленные конечности сгибаются к целям места двухкостным IK из ozz. `Critter.IsMounted()` сообщает состояние. Посадка кончается вместе с прикреплением.
- `SteerBone <bone> <axis> <max-degrees>` поворачивает до шести костей вокруг собственной оси на угол руления, выведенный из курса, который модели ещё нужно довернуть; `Critter.GetSteerAngle()` сообщает его. `ModelAnimationRuntimePose` получает процедурные повороты в пространстве сустава, `SolveTwoBoneIk` и предел в восемь процедурных поворотов.
- CMake-опция `FO_PERSISTENT_CRITTER_POSITION` (по умолчанию `ON`). При `OFF` сервер не хранит `Hex`, `HexOffset`, `Elevation` и `Dir` существа в базе данных и игнорирует ранее сохранённые значения при загрузке, поэтому движение существа больше не пишет обновление в базу на каждом шаге. Свойства остаются `Persistent`, поэтому загрузка текста и карт не меняется.
- Флаг свойства `NoDataBase`: `Persistent`-свойство, которое документы базы данных и запись post-setter пропускают, а текст и карты по-прежнему его содержат (`Property::IsDataBaseStored`). Флаг тега `///@ ExportProperty` `CritterPosition` превращается в него по определению `FO_PERSISTENT_CRITTER_POSITION` при кодогенерации.

### Изменено

- Глобальная карта стала нейтральной группой вне карты. Переименования в скриптах: `Critter.TransferToGlobal()` в `TransferOffMap()`, `TransferToGlobalWithGroup(Critter[] group)` в `TransferOffMapWithGroup(Critter[] group)`, `TransferToGlobalGroup(Critter globalCr)` в `TransferToOffMapGroup(Critter groupCr)`, `GetGlobalMapCritterIds(uint64& revision)` в `GetOffMapGroupIds(uint64& revision)`, `SendGlobalMapGroupInfo()` в `SendOffMapGroupInfo()`, а серверные события `Game.OnGlobalMapCritterIn(Critter cr)` и `Game.OnGlobalMapCritterOut(Critter cr)` в `Game.OnOffMapCritterIn` и `Game.OnOffMapCritterOut`. Переименования Managed `Sync`: `WidenCritterWithGlobalMapGroup` в `WidenCritterWithOffMapGroup`, `WidenForTransferToGlobalBatch` в `WidenForTransferOffMapBatch` и `WidenForTransferToGlobalGroup` в `WidenForTransferToOffMapGroup` (каждый с обеими перегрузками), а `IsGlobalMapGroupSnapshotCurrent(cr, tripId, revision, memberIds)` в `IsOffMapGroupSnapshotCurrent(cr, revision, memberIds)`. Нативные переименования: `GlobalMapGroup` в `OffMapGroup`, `Critter::GetGlobalMapGroup`, `GetGlobalMapGroupIds` и `GetRawGlobalMapGroup` в `GetOffMapGroup`, `GetOffMapGroupIds` и `GetRawOffMapGroup`, `MapManager::TransferToGlobal` и `RegroupOnGlobalMap` в `TransferOffMap` и `RegroupOffMap`, клиентские `ClientEngine::GetGlobalMapCritter(s)` в `GetOffMapCritter(s)`. В остальном поведение переноса, перегруппировки, доставки и покрытия не меняется.
- У группы вне карты нет идентификатора поездки. `OffMapGroup::AddMember(cr, revision)` и `RemoveMember(cr, revision)` принимают ревизию, которую `MapManager` берёт из монотонного счётчика движка, поэтому ревизия группы меняется при каждом изменении состава и никогда не равна ревизии, сообщённой ранее для этой или любой другой группы; неизменная ревизия `GetOffMapGroupIds` поэтому доказывает ту же группу с тем же составом. Существо без группы сообщает ревизию `0`. Переносы вне карты больше ничего не выделяют в singleton `Game`. Скриптовые исключения `Critter is not on global map` и `Global critter is not on global map` теперь звучат как `Critter is on a map` (`SendOffMapGroupInfo`) и `Group critter is on a map` (`TransferToOffMapGroup`), а нативные проверки называют `off-map group`, например `Critter has no off-map group`.
- Серверный `Map.GetCritterOnHex(mpos hex, CritterFindType findType)` требует тип поиска и возвращает первое подходящее существо. Удалённый `Map.GetCritterOnHex(mpos hex)` предпочитал живое существо и при его отсутствии возвращал мёртвое.
- Клиентский `Map.GetCritterAtScreenPos(pos, extraRange)` сохраняет точное попадание по пикселю; его повтор с расширенным диапазоном теперь пропускает только выбранное существо, потому что в движке нет состояния жизни, по которому можно пропускать мёртвых.
- `Critter.IsPlayerOffline` — свойство `Common PublicSync`, не `Mutable`, которое поддерживает сервер: `true`, пока у управляемого игроком существа нет присоединённого игрока (`MarkIsForPlayer`, а также `DetachPlayer` после разрыва связи), и `false`, когда игрок присоединяется (`AttachPlayer` до установки связи) и когда `UnmarkIsForPlayer` снимает флаг игрока. Раньше это было клиентское свойство, которое устанавливали `AddCritter` и действия `Connect`/`Disconnect`. Клиентский `Critter.IsOffline()` сохраняет смысл.
- Сообщение `CritterMoveItem` передаёт прежний и текущий слоты и id перемещённого предмета вместо действия и снимка предмета. Id равен нулю, когда получатель не владелец, а предмет не публичный; наблюдатель также получает публичный инвентарь существа. Совпадающие слоты обозначают обновление, которое сервер отправляет, когда предмет в слоте, отличном от `Inventory`, добавляется, удаляется или скрывается. Нативные `Critter::SendAndBroadcast_MoveItem(item, prevSlot)`, `Critter::Send_MoveItem(fromCr, item, prevSlot)` и `Player::Send_MoveItem(fromCr, movedItem, prevSlot)` теряют аргумент действия.
- `AddCritter` больше не передаёт байт состояния и флаг отключения; клиент читает `IsPlayerOffline` из синхронизируемых свойств.
- `CritterItemSlot` называет только `Inventory = 0` и `Outside = 255`. Настройки слотов `Critter.CritterSlotEnabled` (`true true`), `Critter.CritterSlotSendData` (`false true`) и `Critter.CritterSlotMultiItem` (`true false`) сохраняют значения по умолчанию и по-прежнему включают слот `1`, который проекты теперь называют сами.
- `CritterFindType` стал обычным перечислением взаимоисключающих значений `Any = 0`, `Players = 1` и `NonPlayers = 2` вместо флагов `0x10` и `0x20`; `NonPlayers` — переименованный `Npc`, и каждый запрос существ фильтрует только по принадлежности игроку.
- `EngineInfoMessage` сохраняет `None = 0` и `NetLoginScriptFail = 1048` — единственное значение, которое отправляет движок. Проекты объявляют значения, которые используют.
- Сгенерированные enum свойств перенумерованы там, где удалённые свойства стояли перед другими значениями: 27 значений `CritterProperty` (например `Dir` с `10` на `9`, `ControlledByPlayer` с `19` на `15`, `VisualOffset` с `37` на `32`), 11 значений `ItemProperty` (например `TileLayer` с `45` на `44`, `DrawFlatten` с `47` на `46`, `Colorize` с `52` на `50`) и 6 значений `MapProperty` (от `MapDayColor` с `19` на `16` до `ManualScroll` с `23` на `20`). Значения `GameProperty`, `LocationProperty` и `PlayerProperty` сохраняют номера.
- Mapper отказывается ставить существо на гекс, где у любого существа задано `PathfindingObstacle`, с ошибкой `Hex is already occupied by a critter that blocks pathfinding`; раньше он отказывал для гекса с любым немёртвым существом.
- GUI сервера больше не показывает состояние существа в подписях и строке `Condition`.
- Маркер совместимости меняется с `0 0 97` на `0 0 98`: меняются форматы `AddCritter` и `CritterMoveItem`, удаляется сообщение `CritterAction` и меняются enum свойств.
- Анализатор sync-cover для Managed читает объявление extension method и для сокращённой формы вызова `receiver.Method()`: `[RequiresCover]` на параметре `this` требует покрытия получателя, `[PassesCover]` на `this` возвращает получателя, а `[return: ProvidesCover]`, `[return: ReturnsParent]` и `[return: ReturnsAncestor]` применяются к сокращённому вызову. Для сокращённой формы эти объявления игнорировались, поэтому её результаты считались непокрытыми. `[ProvidesCover]` на `this` по-прежнему учитывается только в статической форме `Helper(receiver)`. Это покрывает самопроверка анализатора `a reduced extension call keeps the cover contract of its declaration`.
- Документация: страницы о runtime, сети, модели сущностей, картах и движении, рендеринге, безопасности исключений, тестировании, жизненном цикле, Managed C#, удалённых вызовах, формате карт, интерактивном Mapper и sync-cover описывают группы вне карты, удалённые вызовы наблюдателям, `OnCritterItemMoved`, `IsPlayerOffline` и отсутствие состояния жизни в движке. Страница клиентского runtime описывает idle-проигрывание 3D как выбор `OnCritterAnimationPlaybackInit` с `CritterAnimationFlags::Freeze`, что и делает исходный код; прежде она описывала заморозку по состоянию, которую исходный код уже не реализовал. Рецепты equip-slot и long-action и их исходники в `Examples/MechanicsSandbox` объявляют `CritterItemSlot::Main` и проектное свойство `Incapacitated`.

### Удалено

- Действия существ: `enum CritterAction` (`None = 0`, `MoveItem = 2`, `SwapItems = 3`, `DropItem = 5`, `Knockout = 16`, `StandUp = 17`, `Dead = 19`, `Connect = 20`, `Disconnect = 21`, `Respawn = 22`, `Refresh = 23`), серверный `Critter.Action(CritterAction action, int32 actionData, AbstractItem? contextItem)`, клиентский `Game.OnCritterAction(bool localCall, Critter cr, CritterAction action, int32 actionData, AbstractItem? contextItem)`, `NetMessage::CritterAction` (`91`) и нативные `Critter::Send_Action`, `Broadcast_Action`, `SendAndBroadcast_Action`, `Player::Send_Action`, `CritterHexView::Action` и `ClientEngine::Net_OnCritterAction` вместе с клиентским сбросом представления после смерти.
- Состояние жизни: `enum CritterCondition` (`Alive = 0`, `Knockout = 1`, `Dead = 2`), свойство `Critter.Condition` и его правило `Property Critter Rename Cond Condition`, серверный `Critter.SetCondition(CritterCondition cond, CritterActionAnim actionAnim, AbstractItem? contextItem)`, серверные и клиентские `Critter.IsAlive()`, `IsKnockout()` и `IsDead()`, значения `CritterFindType` `NonDead = 0x01`, `Dead = 0x02`, `NonDeadPlayers = 0x11`, `DeadPlayers = 0x12`, `NonDeadNpc = 0x21` и `DeadNpc = 0x22`, `MovingState::NotAlive = 12` и нативный `MapView::GetNonDeadCritter`.
- `CritterItemSlot::Main = 1`.
- Идентификаторы поездок: `Critter.GlobalMapTripId` и `Game.LastGlobalMapTripId`.
- Время суток: `Game.GlobalDayTime`, `Map.FixedDayTime`, `Map.DayColorTime` и `Map.DayColor`, правила `Property Map Rename CurDayTime FixedDayTime` и `Property Map Rename DayTime DayColorTime` и элементы управления временем суток в Mapper (numpad `+` и `-`, строка `Time` и кнопки `Time +1h` и `Time -1h` в Controls, `MapperEngine::ShiftDayTimeWithWrap`).
- Данные представления предметов: `Item.PicInv`, `Item.NoHighlight` и правило `Property Item Rename IsNoHighlight NoHighlight`.
- Уровни дистанции: `Critter.ShowCritterDist1`, `ShowCritterDist2` и `ShowCritterDist3`, события с `Critter.OnCritterAppearedDist1` по `OnCritterAppearedDist3` и с `Critter.OnCritterDisappearedDist1` по `OnCritterDisappearedDist3` и нативные группы видимости (`Critter::AddCrIntoVisGroup1`–`3`, `RemoveCrFromVisGroup1`–`3`).
- 33 значения `EngineInfoMessage`: `NetWrongLogin = 1001`, `NetWrongPass = 1002`, `NetPlayerAlready = 1003`, `NetPlayerInGame = 1004`, `NetConnection = 1007`, `NetConnError = 1008`, `NetConnSuccess = 1010`, `NetHexesBusy = 1012`, `NetDisconnByDemand = 1013`, `NetConnFail = 1018`, `NetStartLocFail = 1020`, `NetStartMapFail = 1021`, `NetStartCoordFail = 1022`, `NetBdError = 1023`, `NetWrongNetProto = 1024`, `NetDataTransErr = 1025`, `NetNetMsgErr = 1026`, `NetSetProtoErr = 1027`, `NetLoginOk = 1028`, `NetDifferentLang = 1030`, `NetManySymbols = 1031`, `NetBeginEndSpaces = 1032`, `NetTwoSpace = 1033`, `NetBanned = 1034`, `NetNameWrongChars = 1035`, `NetPassWrongChars = 1036`, `NetFailToLoadIface = 1037`, `NetFailRunStartScript = 1038`, `NetLanguageNotSupported = 1039`, `NetKnockKnock = 1041`, `NetBannedIp = 1043`, `NetTimeLeft = 1045`, `NetBan = 1046`, `NetBanReason = 1047`, `KickedFromGame = 5000` и `ServerLog = 5001`.
- Клиентский `Game.DrawMiniMap(int32 zoom, int32 x, int32 y, int32 w, int32 h)` и его нативные `ClientEngine::DrawMiniMap` и `LmapPrepareMap`.

### Миграция

- Область и порядок. Каждая запись ниже действует с этой версии, первой после `2026.1.215-dev`, и относится к backend AngelScript и Managed C# и к ролям сервера, клиента и Mapper на всех платформах; нативные расширения, вызывающие изменённые функции движка, затронуты там, где это указано. Сначала выполните записи о скриптах, метаданных и контенте, затем один раз для всех — запись о регенерации, пересборке и пересборке ресурсов. Старое использование каждого удалённого или переименованного скриптового символа не компилируется: AngelScript сообщает `'<Name>' is not a member of '<Type>'` для удалённого свойства или события (например `'Condition' is not a member of 'Critter'`), `No matching symbol '<Name>'` для удалённого метода или значения enum и `Identifier '<Enum>' is not a data type` для удалённого типа enum в объявлении; Managed C# сообщает `CS1061` или `CS0117` (`'<Type>' does not contain a definition for '<Name>'`) и `CS0246` для удалённых типов enum. Нативные вызовы не компилируются. Удалённые ключи свойств в авторских прототипах и картах прерывают сборку ресурсов или загрузку с `Failed to load unknown property <Key>` и затем `Failed to parse properties`, если проект не объявил такое свойство. Ключ сохранённого документа без свойства при загрузке игнорируется, поэтому сохранённые данные переживают обновление только через объявление проекта с тем же именем, типом и именами значений enum.
- Описания моделей `LFMODINF` переходят на схему 6, маркер совместимости — на 0.0.97: пересоберите бейкер и runtime вместе и принудительно перезапеките все описания моделей. Правки существующих описаний не нужны; файлы схемы 5 отклоняются с `Unsupported baked model description schema`.
- `Critter.GetBonePos` у модели, нарисованной внутри другой модели, проецирует через рисующий корень; смысл существующих вызовов не меняется, потому что так вложены только посаженные модели.
- При значении по умолчанию `ON` миграция не требуется: хранение не меняется. Проект, выключивший опцию, не должен полагаться на позицию восстановленных существ карты; они загружаются в позиции по умолчанию, и проект размещает их явно.
- Действия существ. Найдите использования по чувствительному к регистру шаблону `\bCritterAction\b` (он не совпадает с `CritterActionAnim`), а также `OnCritterAction`, `.Action(` у серверных существ, `Send_Action`, `Broadcast_Action` и `NetMessage::CritterAction` в скриптах и нативных расширениях. `Critter.Action(action, data, item)` был серверной рассылкой, вызывавшей клиентский `OnCritterAction` у собственного игрока существа и у каждого наблюдателя; сам движок также отправлял `MoveItem`, `SwapItems`, `DropItem` и `Refresh` при смене слотов, `Knockout`, `StandUp`, `Dead` и `Respawn` из `SetCondition` и `Connect` и `Disconnect` для игроков. Замените каждое проектное действие объявленным клиентским удалённым вызовом и отправьте его обеим аудиториям, до которых доходила рассылка, передавая id существа, потому что вызывающая сторона не сериализуется: объявите `///@ RemoteCall Client CritterActed(ident crId, int32 action, int32 actionData)`, замените `cr.Action(action, data, null);` на `cr.PlayerClientCall.CritterActed(cr.Id, action, data); cr.ObserversClientCall.CritterActed(cr.Id, action, data);` и перенесите тело обработчика `OnCritterAction` в `[[ClientRemoteCall]] void CritterActed(ident crId, int32 action, int32 actionData)` (Managed: `[ClientRemoteCall] internal static void CritterActed(ident crId, int action, int actionData)`), который начинается с `Critter? cr = Game.GetCritter(crId);` и завершается, если результат равен null. Сохраните номера действий как константы проекта или enum проекта (`///@ Enum <ProjectEnum> <Name> = <Value>`). Замените контекстный предмет его id и отправляйте его наблюдателям, только если для него `Item.IsPublic()` истинно, как делал движок; владелец может получить любой id. Клиентский обработчик больше не получает `localCall`: локально предсказанное действие — прямой вызов той же функции проекта. Действия со слотами переходят в `Game.OnCritterItemMoved` (запись ниже), а `Connect`/`Disconnect` — в `IsPlayerOffline` (запись ниже). Сброса представления после смерти больше нет: проект, который делал труп плоским после анимации смерти, задаёт `Critter.DrawFlatten` на сервере, а клиентский callback этого свойства пересортирует спрайт существа, либо вызывает `Critter.RefreshView()` на клиенте; появление при возрождении — это `Critter.FadeUp()`, а затем `Critter.RefreshView()`.
- Состояние жизни. Найдите `CritterCondition`, `.Condition`, `SetCondition`, `IsAlive`, `IsDead`, `IsKnockout`, `NonDead`, `DeadNpc`, `DeadPlayers`, `CritterFindType::Dead`, `CritterFindType.Dead`, `NotAlive`, `GetNonDeadCritter` и ключ `Condition` в исходниках `.fopro`, `.foproto` и `.fomap`. У движка больше нет состояния жизни: поиск пути (`PathfindingObstacle`), плоская отрисовка (`DrawFlatten`), движение и видимость от него никогда не зависели, а `MovingState::NotAlive` никогда не выдавался, поэтому удалите ветви сравнения с ним. Проект, сохраняющий это состояние, объявляет его со старыми именами, что сохраняет и записанные значения, потому что значения enum хранятся по имени: `///@ Enum CritterCondition Alive = 0`, `///@ Enum CritterCondition Knockout = 1`, `///@ Enum CritterCondition Dead = 2` и `///@ Property Critter Common CritterCondition Condition Mutable Persistent PublicSync` (свойство движка было `Common Persistent` и доходило до клиентов в `AddCritter`; `PublicSync` заменяет этот путь). Базам, где ещё есть ключ `Cond`, нужно также `///@ MigrationRule Property Critter Rename Cond Condition`. Замените `cr.SetCondition(CritterCondition::Dead, anim, item);` на `cr.Condition = CritterCondition::Dead;` плюс уведомление проекта из предыдущей записи; запись уже имеющегося значения по-прежнему ничего не меняет. Замените `cr.IsAlive()`, `cr.IsKnockout()` и `cr.IsDead()` сравнениями со свойством проекта на обеих сторонах. Проект, которому не нужно сохранённое состояние, может объявить вместо этого любое другое свойство, как рецепт long-action делает с `///@ Property Critter Server bool Incapacitated Mutable`.
- Типы поиска существ. `CritterFindType` сохраняет `Any` и `Players` и переименовывает `Npc` в `NonPlayers`; `Players` становится `1`, `NonPlayers` равно `2`, а удалённые значения сочетали их с фильтром жизни. Замените `CritterFindType::Npc` и `CritterFindType.Npc` на `NonPlayers`; проект, хранящий значение по имени, добавляет `///@ MigrationRule Enum CritterFindType Npc NonPlayers`. Обращайтесь к значениям по имени: сырые `16` и `32` или побитовое сочетание значений больше ничего не отбирают и сообщают `Unknown critter find type`. Замените `NonDead` на `Any`, `NonDeadPlayers` на `Players` и `NonDeadNpc` на `NonPlayers`, а также `Dead`, `DeadPlayers` и `DeadNpc`, затем отфильтруйте результат по свойству проекта, например `map.GetCritters(CritterFindType::Any)` с пропуском существ, у которых `Condition` равно `Dead`. Это относится к каждому запросу с `findType`: серверным `Critter.GetCritters`, `Game.GetCritters`, `Map.GetCritter`, `GetCritterOnHex`, `GetCritters`, `GetCrittersInPath`, `GetCrittersInRadius`, `GetCrittersOnHex`, `GetCrittersWhoSeeHex` и `GetCrittersWhoSeePath`, клиентским `Game.GetCritters`, `Map.GetCritterInRadius`, `GetCritterOnHex`, `GetCritters`, `GetCrittersInPath`, `GetCrittersInRadius`, `GetCrittersOnHex` и `GetCrittersWithBlockInPath` и к `Game.GetCritterOnHex` и `GetCrittersOnHex` в Mapper. Найдите типы поиска, построенные из чисел (приведения `CritterFindType(`, `0x01`, `0x02`, `0x11`, `0x12`, `0x21`, `0x22`): компилятор их принимает, но движок принимает только именованные значения, поэтому замените каждое именованным значением и фильтром проекта.
- `Map.GetCritterOnHex`. Замените серверный `map.GetCritterOnHex(hex)` на `map.GetCritterOnHex(hex, CritterFindType::Any)`, если подходит любое существо. Чтобы сохранить прежнее предпочтение живого существа, возьмите `map.GetCrittersOnHex(hex, CritterFindType::Any)` и выберите первое существо, не мёртвое по свойству проекта, а иначе первое. Старые вызовы не компилируются с `No matching signatures to 'Map::GetCritterOnHex(mpos)'` в AngelScript и `CS7036` в Managed C#.
- Выбор на экране. `Map.GetCritterAtScreenPos(pos, extraRange)` сохраняет сигнатуру; его повтор теперь возвращает мёртвое существо там, где раньше пропускал его, поэтому результаты меняются только для попадания расширенным диапазоном в существо, которое проект считает мёртвым. Чтобы по-прежнему пропускать такие существа, вызовите `Map.GetCritterAtScreenPos(pos)` для точного попадания и, если он вернул null, переберите `Map.GetCrittersAtScreenPos(pos, extraRange)` сверху и возьмите первое существо, которое не является `Game.Chosen` и не мёртво по свойству проекта.
- `CritterItemSlot::Main`. Найдите `CritterItemSlot::Main`, `CritterItemSlot.Main`, значение `Main` у ключей `CritterSlot` в авторском контенте и нативные использования. Объявите `///@ Enum CritterItemSlot Main = 1` один раз в скриптовых метаданных проекта (в исходнике AngelScript или Managed C# пакетов сервера, клиента и Mapper; это показывает рецепт EquipSlot в `Examples/MechanicsSandbox`), после чего код и контент компилируются и собираются без изменений. Без объявления скрипты не компилируются, авторское `CritterSlot = Main` прерывается с `Error parsing property CritterSlot`, а сохранённый предмет в слоте `Main` не загружается с `Unable to load property CritterSlot`, потому что значения enum хранятся по имени. Нативный код использует локальную константу, например `constexpr CritterItemSlot MAIN_SLOT {static_cast<CritterItemSlot>(1)};`. Номер `1`, настройки слотов и поведение экипировки не меняются; не придавайте номеру `1` другой смысл.
- Группы вне карты. Переименуйте каждое использование по парам из раздела «Изменено» в скриптах (`TransferToGlobal`, `TransferToGlobalWithGroup`, `TransferToGlobalGroup`, `GetGlobalMapCritterIds`, `SendGlobalMapGroupInfo`, `OnGlobalMapCritterIn`, `OnGlobalMapCritterOut`), в вызовах Managed `Sync` (`WidenCritterWithGlobalMapGroup`, `WidenForTransferToGlobalBatch`, `WidenForTransferToGlobalGroup`, `IsGlobalMapGroupSnapshotCurrent`) и в нативных расширениях (`GlobalMapGroup`, `GetGlobalMapGroup`, `GetRawGlobalMapGroup`, `GetGlobalMapCritter`, `RegroupOnGlobalMap`); аргументы, требования покрытия и результаты не меняются. Удалите аргумент `tripId` у `IsGlobalMapGroupSnapshotCurrent` и каждое чтение `Critter.GlobalMapTripId` и `Game.LastGlobalMapTripId`, которые были только серверными и никогда не сохранялись. Код, сравнивавший идентификаторы поездок, чтобы доказать ту же поездку, сравнивает вместо этого снимки ревизий: два существа находятся в одной группе ровно тогда, когда `GetOffMapGroupIds` сообщает для обоих одну и ту же ненулевую ревизию, а у группы с неизменной ревизией тот же состав. Обновите тесты и инструменты, сверяющие тексты исключений из раздела «Изменено». Преобразование данных не требуется.
- Время суток. Найдите `GlobalDayTime`, `FixedDayTime`, `DayColorTime` и `DayColor` (но не `MapDayColor` и `GlobalDayColor`, которые остаются) и ключи `DayTime`, `CurDayTime`, `FixedDayTime`, `DayColorTime` и `DayColor` в `[ProtoMap]` и секциях карт. Движок никогда не интерпретировал эти значения; только Mapper сдвигал `GlobalDayTime`. Проект, который их использует, объявляет их со старыми именами, типами и флагами, что сохраняет и записанные значения: `///@ Property Game Common int32 GlobalDayTime Mutable PublicSync Persistent`, `///@ Property Map Common int32 FixedDayTime Mutable PublicSync Persistent`, `///@ Property Map Common int32[] DayColorTime Mutable PublicSync Persistent` и `///@ Property Map Common uint8[] DayColor Mutable PublicSync Persistent`, а также `///@ MigrationRule Property Map Rename CurDayTime FixedDayTime` и `///@ MigrationRule Property Map Rename DayTime DayColorTime`, если карты или базы ещё используют старые ключи. Цвета суток по-прежнему применяются через клиентский `Map.SetDayColors`. Проект, которому нужны удалённые элементы управления Mapper, предоставляет их своими скриптами Mapper.
- `Item.PicInv` и `Item.NoHighlight`. Движок никогда не читал эти свойства. Проект, который их использует, объявляет `///@ Property Item Common hstring PicInv Mutable PublicSync Persistent Resource` и `///@ Property Item Common bool NoHighlight Mutable PublicSync Persistent`, а также `///@ MigrationRule Property Item Rename IsNoHighlight NoHighlight` для контента или данных, где ещё используется `IsNoHighlight`; иначе удалите эти ключи из прототипов и карт.
- Уровни дистанции. Найдите `ShowCritterDist`, `OnCritterAppearedDist` и `OnCritterDisappearedDist`. Правила движка `///@ MigrationRule Property Critter Remove ShowCritterDist1`, `2` и `3` отбрасывают сохранённые значения и авторские ключи при загрузке, поэтому преобразование данных не требуется, а значения не сохраняются. Заменяющего события нет: проект, которому нужны уровни дистанции, сохраняет подписчиков `Critter.OnCritterAppeared` и `OnCritterDisappeared` и заново оценивает `Game.GetDistance(watcher, other)` для отслеживаемых существ из `Game.OnCritterMoved`, храня свои пороги в свойствах с другими именами.
- `EngineInfoMessage`. Каждое удалённое значение, которое проект ещё отправляет или принимает, объявите в метаданных проекта с прежним номером, например `///@ Enum EngineInfoMessage NetWrongLogin = 1001`; транспорт остаётся непрозрачным, а номера сохраняют смысл. Никогда не придавайте удалённому номеру другой смысл.
- `Game.DrawMiniMap`. Замены нет. Проект рисует собственный обзор, например через `Game.DrawPrimitive` по `Map.IsHexMovable` и позициям существ.
- `IsPlayerOffline` и действия соединения. Клиентский код, реагировавший на действия `Connect` и `Disconnect`, регистрирует клиентский обработчик свойства `CritterProperty::IsPlayerOffline` или читает `Critter.IsOffline()`. Серверные скрипты теперь могут читать `Critter.IsPlayerOffline`; оно не `Mutable`, поэтому присваивание не компилируется. `IsPlayerOffline` не сохраняется и не требует преобразования.
- Перемещение предметов. Клиентские обработчики действий `MoveItem`, `SwapItems`, `DropItem` и `Refresh` переходят в `Game.OnCritterItemMoved(cr, item, fromSlot, toSlot, localCall)`: `fromSlot` — прежний `actionData` у `MoveItem`, `toSlot` заменяет чтение слота предмета, обмен сообщает только о перемещённом предмете (вытесненный предмет теперь находится в `fromSlot`), предсказанное выбрасывание сообщает `toSlot`, равный `Outside`, а обновление публичного инвентаря событие не вызывает, поэтому работу, нужную только при обновлении, держите в callback свойств или коде представления. Нативные вызовы `SendAndBroadcast_MoveItem`, `Critter::Send_MoveItem` и `Player::Send_MoveItem` убирают аргумент действия и для обновления передают `item->GetCritterSlot()` как прежний слот.
- Анализатор sync-cover. Проекты, вызывающие в сокращённой форме extension methods, у которых параметр `this` несёт `[RequiresCover]`, теперь могут получить `FOSYNC002` для непокрытого получателя; покройте получателя, как любой другой аргумент с `[RequiresCover]`. Результаты сокращённых вызовов extension methods с `[return: ProvidesCover]`, `[return: ReturnsParent]` или `[return: ReturnsAncestor]` либо с получателем `[PassesCover]` теперь считаются покрытыми, что может снять диагностики. `[ProvidesCover]` на `this` по-прежнему требует статической формы вызова. Поведение во время выполнения не меняется.
- Нативный API. Расширения, вызывающие `BaseEngine::SendRemoteCall` или переопределяющие `HandleOutboundRemoteCall`, добавляют аргумент `RemoteCallAudience` (`RemoteCallAudience::Owner` сохраняет прежнюю маршрутизацию). Код, использовавший перечисленные выше удалённые нативные функции, заменяет их так, как описывают скриптовые записи; `MapView::GetCritterAtScreen` принимает `ignore_chosen` вместо `ignore_dead_and_chosen`. Удалённые и добавленные символы меняют инвентарь `ApiContract` native-codegen с `SymbolCount=2692` на `2595` с новым `InventorySha256`.
- Номера enum свойств. Обращайтесь к значениям `CritterProperty`, `ItemProperty` и `MapProperty` по имени. Найдите в скриптах, инструментах и авторских данных числовые значения этих enum, например приведения из целых или числа в таблицах проекта, и замените каждое именем; собранные прототипы и карты пересоздаёт полная пересборка ресурсов.
- Регенерация, совместимость и откат. После записей о скриптах и контенте перегенерируйте нативную кодогенерацию и скриптовый API, пересоберите каждую нативную роль (сервер, клиент, Mapper и инструменты), пересоберите оба скриптовых backend, перегенерируйте метаданные проекта и выполните принудительную полную пересборку каждого пакета ресурсов. Маркер совместимости меняется с `0 0 97` на `0 0 98`, поэтому клиенты, серверы и собранные ресурсы по разные стороны границы отвергают друг друга; разворачивайте и откатывайте согласованные бинарные файлы и ресурсы вместе. Сохранённые данные не требуют преобразования сверх названных выше объявлений проекта: идентичности, оставшиеся числовые значения enum, номера `Item.CritterSlot` и имена сохранённых свойств не меняются. Сделайте резервную копию базы перед первым запуском новой сборки и храните её для отката на предыдущую.
- Приёмка. Старое использование отказывает до начала игры: скрипты с удалённым или переименованным символом не компилируются, а авторские удалённые ключи прерывают сборку ресурсов. Незатронутое использование сохраняет результаты: запросы `Any`, `Players` и `Npc`, настройки слотов, переносы, перегруппировка и удалённые вызовы владельцу ведут себя как прежде. Новое использование покрывают модульные тесты движка для удалённых вызовов наблюдателям, `Item.IsPublic`, `OnCritterItemMoved`, выбора на экране, `IsPlayerOffline`, ревизий групп вне карты (`OffMapGroupRevisionsChangeWithMembershipAndNeverRepeat`) и отката переноса, сценарии equip-slot и long-action в `Examples/MechanicsSandbox` и самопроверки анализатора. Проект подтверждает миграцию сохранением предыдущей сборки с экипированными предметами в `Main` и всеми объявленными свойствами проекта, которое новая сборка загружает и сохраняет снова.

## 2026.1.215-dev - 2026-12-11

### Изменено

- Исходные текстовые пакеты `.fotxt` используют синтаксис конфигурации движка вместо синтаксиса фигурных скобок `{Key1}{Key2}{Text}`: текстовый файл — обычный `ConfigFile` без секций, читаемый с `ConfigFileOption::CollectEntries`, а каждая логическая строка — запись `Key1 [Key2 [Key3]] = "Text"`. Части ключа разделяются пробелами, допускается не больше трёх частей, и часть не может содержать `"` или табуляцию (`#` начинает комментарий). Значение в кавычках продолжается до первой неэкранированной кавычки, которая должна завершать логическую строку, не считая комментария, и сохраняет начальные и конечные пробелы; значение без кавычек продолжается до неэкранированного `#` и обрезается по краям. Текст никогда не пересекает физический перевод строки: перевод строки внутри текста записывается как `\n`, а длинная запись переносится продолжением `ConfigFile` — конечным ` \`, который соединяет обрезанные строки одним пробелом. Значения декодируют escape-последовательности `$Text` прототипов через `StringEscaping::DecodeString` (`\n`, `\"`, `\\`; `\r` отбрасывается; прочие остаются буквальными). Пустые строки и строки, первый непробельный символ которых `#`, являются комментариями, метка порядка байтов пропускается, а возврат каретки в конце строки отбрасывается. Повторяющиеся ключи остаются упорядоченными вариантами в порядке файла и не заменяют друг друга. Заголовок `[Section]` (`Text file declares a section, text files have no sections`), дописывание `Key += Value` (`Text entry appends with '+=', write the whole text in one entry`), строка, не являющаяся записью ключ-значение (`Text entry is not a 'Key1 Key2 Key3 = "Text"' line`), и буквальный перевод строки внутри кавычек (`Quoted text value is not closed, a line break inside a text is written as \n`) проваливают запекание. Новая свободная функция `ParseFotxt(source, source_name)` в `Source/Common/TextPack.h` возвращает записи `FotxtEntry` (`Key1`, `Key2`, `Key3`, декодированное `Value`, `Line`) и на первой некорректной записи бросает `TextPackException` с именем файла и строкой записи; тогда файл не добавляет ни одной записи. `TextPack::LoadFromString(const string&, string_view) -> bool` заменён на `TextPack::LoadFromFotxt(string_view source, string_view collection, string_view source_name)`, который бросает исключение вместо возврата `false`.
- Текстовые пакеты прототипов задаёт новая настройка `Baking.ProtoTextPacks` (`vector<string>` из элементов `Type:Pack`, по умолчанию `Item:Items Critter:Critters Map:Maps Location:Locations`) вместо зашитой маршрутизации: Item, Critter, Map и Location в `Items`, `Critters`, `Maps` и `Locations`, а любой другой неэкспортируемый тип сущности с прототипами в `Protos`. `ProtoTextBaker` запекает тексты прототипа в пакет его типа и создаёт для каждого языка ровно названные пакеты, поэтому `Protos` больше не создаётся, если проект не направил в него какой-либо тип. Несколько типов могут делить один пакет. Запасного пакета нет: прототип сущности с собственными или унаследованными текстами, для типа которого сопоставление не задано, проваливает запекание. Новая статическая функция `ProtoTextBaker::ParseTextPacks(declarations) -> map<string, string>` разбирает настройку, деля каждый элемент по первому `=` и обрезая обе стороны.
- `ProtoTextBaker` объединяет поля `$Text` прототипов с записями каждого исходного файла `<Pack>.<Language>.fotxt` своего ресурсного пакета, которые привязчик исходных записей проекта привязывает к прототипам: такая запись становится собственным текстом привязанного прототипа (после переименований proto `MigrationRule`) для языка файла, где привязанные `Key2` и `Key3` служат подключами `$Text`, где бы ни лежал файл. Она наследуется по `$Parent` так же, как `$Text`, повтор ключа добавляет вариант, а запечённый ключ не меняется: `{Pack}{Proto}{Key2}{Key3}` с пакетом, который `Baking.ProtoTextPacks` задаёт для типа. Остальные записи файла, чей пакет входит в названные пакеты, добавляются в этот пакет без изменений; остальные записи прочих файлов остаются за `TextBaker`. Время изменения исходных файлов участвует в инкрементальной проверке выходов. Запись, привязанная к прототипу, который исключает `Baking.ExcludeContent`, не попадает ни в один пакет и ошибкой не является. Своего соглашения о ключах у Engine нет: без привязчика ни одна исходная запись не является текстом прототипа.
- `ParseFotxt` принимает до четырёх частей ключа, чтобы соглашение проекта могло назвать прототип перед его `Key2` и `Key3`; `FotxtEntry` получает `Key4`. Новая функция `TextPack::LoadFromFotxtEntries(vector<FotxtEntry>, collection, source_name)` загружает разобранные записи, и она, и `LoadFromFotxt` отклоняют четвёртую часть с `Text entry key has more than three parts`, поэтому её может иметь только запись, которую привязчик привязывает к прототипу или отбрасывает; пять и больше частей отклоняет `ParseFotxt` с `Text entry key has more than four parts`.
- Когда один ресурсный пакет запрашивает и `Text`, и `ProtoText`, `TextBaker` пропускает исходные файлы пакетов `Baking.ProtoTextPacks`, которые пишет только `ProtoTextBaker`, и оставляет `ProtoTextBaker` записи всех остальных файлов, которые привязчик привязывает к прототипам. Без `ProtoText` в ресурсном пакете `TextBaker` запекает эти пакеты как обычные исходные пакеты, а запись, привязанная к прототипу, проваливает запекание с `Prototype text needs the ProtoText baker in the same resource pack`, если прототип не исключён. Оба бейкера не берут записи, которые привязчик отбрасывает. `BakingContextOptions::RequestedBakers` и `BakingContext::IsBakerRequested` открывают бейкерам список запрошенных бейкеров.
- `BuildTools/fo_formats.py` переносит `ParseFotxt`, `Baking.ProtoTextPacks`, правила запекания текстов и слияние привязанных записей. `parse_fotxt` читает файл через существующий порт `ConfigFile` (`iter_config_lines`, `parse_config_key_value`) с не более чем четырьмя частями ключа, `parse_text_pack` и `load_fotxt_entries` принимают три, как `LoadFromFotxt`, а каждая некорректная запись сообщается как `MALFORMED_ENTRY` с диагностикой движка, при этом корректные записи всё равно возвращаются; `TextEntry` получает `key3` и `key4`. Сопоставление читают `parse_proto_text_packs`, `project_proto_text_packs` и `ENGINE_SETTING_DEFAULTS['Baking.ProtoTextPacks']`. `TextBakingRules`, `RawTextBinding`, `TextPackOutput` и `load_text_rules(path)` повторяют нативные правила: функция `register_text_rules(rules)` модуля проекта регистрирует те же привязчик и фильтры, что и его `SetupBakersHook`, а `protos --text-rules MODULE.py` загружает этот модуль. Тексты прототипов вынесены из `ResolvedPrototype`: `collect_prototype_texts(prototypes, raw_packs, languages, text_packs=..., rules=..., migrations=...)`, `load_project_prototype_texts` и `project_prototype_text_packs` (каждый исходный файл из двух частей имени в пакетах ProtoText) собирают `$Text` и привязанные записи, `prototype_text_entries(prototype, texts, languages)` разрешает их с наследованием, а `bake_prototype_text_packs` объединяет пакеты с проверками пересечений. `project_text_packs` оставляет пакеты `Baking.ProtoTextPacks` функции `project_prototype_text_packs` в ресурсном пакете, который также запрашивает `ProtoText`, а `project_text_baker_packs` и `text_baker_entries` применяют отбор записей `TextBaker` через правила. Команда `protos` выводит `texts` по языкам как списки `{key2, key3, text, path, line}` и добавляет `warnings`; команда `text` читает файл так же, как `ParseFotxt`, и выводит `key3` и `key4`.
- `BuildTools/check_text_packs.py` читает файлы через `fo_formats.parse_fotxt`, поэтому его находки `parse-error` содержат диагностику движка, и записывает ключи в строках отчёта, выводе JSON и baseline так же, как в файле: `Key1 [Key2 [Key3 [Key4]]]` через одиночные пробелы вместо `{Key1}{Key2}`, причём четвёртая часть встречается только в записях, которые соглашение проекта привязывает к прототипам.
- `Baking.ServerTextCollections` заменена на `Baking.ClientTextCollections` с обратным смыслом. Настройка (`vector<string>`, по умолчанию пустая) перечисляет коллекции текстов, которые записываются в клиентские пакеты `<ResourcePack>.<Collection>.<Language>.fotxt-bin`; каждая не перечисленная коллекция запекается только для сервера как `.fotxt-bin-server` (`BakingContext::IsServerOnlyTextCollection`, его используют `GetTextOutputName` и `WriteTextPack`), поэтому новая коллекция не попадает к клиентам, пока проект её не перечислит, а пустой список по умолчанию не отдаёт ни одной. Сервер больше не читает список: `Server` берёт имена своих коллекций текстов из запечённых файлов `*.fotxt-bin-server`, загружает эти пакеты для каждого языка бейка рядом с клиентскими, поэтому знает все тексты, и сливает язык по умолчанию в свой стартовый пакет. Доставка `NetMessage::TextList` серверной записи перед первым сообщением, несущим её типизированный `TextPackKey`, `NetMessage::SendLanguage` и `OnServerTextsReplaced` работают как прежде. `MasterBaker` записывает `ClientTextCollections` в выбор содержимого, поэтому смена списка перезапекает все пакеты. Четыре примера конфигурации, руководство по текстам, пояснение об авторитете и сети, пояснение о запекании, контракт text-format и справочник API следуют новой настройке.

### Добавлено

- `ConfigFileOption::CollectEntries` и `ConfigFile::GetEntries()` в `Source/Common/ConfigFile.h`. С этой опцией `ConfigFile` дополнительно записывает каждую логическую строку сохраняемой секции в порядке файла как пассивную запись `ConfigFileEntry` (`Section`, `Key`, `Value`, `Line`, `Kind`), где `ConfigFileEntryKind` — `KeyValue`, `AppendValue` или `Malformed`. В отличие от карт ключей записи сохраняют каждый повторённый ключ. Некорректная строка (без ключа или `=`, либо заголовок без `]` или с пустым именем) имеет пустой ключ и всю обрезанную строку в качестве значения, `Line` — первая физическая строка продолженной строки, строки из одного комментария записями не являются, а записи пропущенных вложенных секций отбрасываются. `GetEntries()` бросает исключение, если опция не задана. Без опции разбор и карты ключей не меняются.
- `BuildTools/convert_fotxt_syntax.py` конвертирует исходные файлы `.fotxt` с синтаксиса фигурных скобок в однострочные записи, а с `--check` перечисляет файлы, которые всё ещё его используют. Его покрывают справочник вспомогательных CLI, workflow validate и `BuildTools/tests/test_convert_fotxt_syntax.py`.
- Ошибки запекания для текстов прототипов в исходных файлах: привязанная к прототипу запись, повторяющая язык, `Key2` и `Key3` поля `$Text` того же прототипа, проваливает запекание с `Text file <file> line <n> repeats text <language> <Key2> <Key3> already declared by prototype <name> as $Text`; привязка к типу, которому `Baking.ProtoTextPacks` не задаёт пакета, — с `Text file <file> line <n> binds to prototype type <Type> that Baking.ProtoTextPacks maps to no text pack`; привязка без загруженного прототипа своего типа — с `Text file <file> line <n> binds to unknown prototype <Type> <Name>`, если прототип не исключён; другая запись пакета текстов прототипов, повторяющая ключ текста прототипа, — с `Raw text entries of pack <Pack> language <language> repeat prototype text keys`; прототип сущности с текстами, для типа которого нет пакета, — с `Prototype <Type> <Name> has texts but Baking.ProtoTextPacks names no text pack for its type`; а элемент `Baking.ProtoTextPacks` не в виде `Type:Pack`, повторно названный тип или тип, не являющийся типом сущности с прототипами, — с `Baking.ProtoTextPacks entry is not Type:Pack`, `Baking.ProtoTextPacks names a type twice` или `Baking.ProtoTextPacks names a type that is not an entity type with prototypes`. Исходный файл на языке вне `Baking.BakeLanguages` пропускается с предупреждением `Unsupported language <language> in text file <file>`.
- `ExcludedContent` в `Source/Tools/ExcludedContent.h`: `MasterBaker` собирает то, что `Baking.ExcludeContent` исключает из каждого ресурсного пакета, файлы по имени без расширения и прототипы, которые объявляют их файлы `Baking.ProtoFileExtensions`, по типу и имени, а также по одному имени в `ProtoNames` (`CollectExcludedContent`, `IsProtoExcluded`, `IsProtoNameExcluded`), и передаёт это каждому бейкеру (`BaseBaker::SetExcludedContent`); так же поступает `BakerDataSource` по требованию, а проверка замыкания исключённого содержимого читает ту же коллекцию. `TextBaker` и `ProtoTextBaker` не пускают запись, привязанную к исключённому прототипу, ни в один пакет без ошибки. `BakingContext::GetExcludedContentWriteTime()` возвращает самое позднее время изменения исключённого файла, которое участвует в проверках текстовых выходов `TextBaker`, `ProtoTextBaker` и проектных бейкеров текстов.
- Правила запекания текстов в `Source/Tools/TextBakingRules.h`. Проект решает в коде, какие исходные записи являются текстами прототипов и какие записанные записи пакет не берёт; он регистрирует правила на `BakingContext::GetTextRules()`, обычно в `SetupBakersHook`, и все контексты бейкеров ресурсного пакета делят их. `TextBakingRules::SetRawTextBinder(RawTextBinder)` задаёт единственный привязчик, который отвечает на каждую `FotxtEntry` с её `RawTextSource` (`Pack`, `Language`, `Path`) значением `RawTextBinding`: `RawTextKind::PackText` (запись своего пакета), `RawTextKind::ProtoText` с `ProtoType`, `ProtoName`, `Key2` и `Key3` или `RawTextKind::Dropped`. `TextBakingRules::AddTextFilter(name, TextFilter)` добавляет именованный фильтр, который получает `TextPackOutput` (`Collection`, `Language`, `ServerOnly`, `Excluded`), `TextPackKey` записи и её текст и возвращает `false`, чтобы запись не попала в пакет. Пустой или второй привязчик, пустой фильтр, повторное имя фильтра и привязка к прототипу без типа или имени бросают `TextBakingRulesException`. Новая `BakingContext::WriteTextPack(collection, language, pack)` — единая точка, через которую каждый бейкер текстов (`TextBaker`, `ProtoTextBaker` и проектные бейкеры текстов) записывает пакет, называя его через `GetTextOutputName`; она применяет все фильтры к каждому записываемому языковому пакету, добавляет число убранных каждым фильтром записей в счётчик отчёта запекания `TextFilter.<Name>.<Collection>.<Language>` и пишет об этом в лог. `TextPack::EraseIf(predicate)` убирает записи, которые выбирает предикат, и возвращает их число.
- Руководство по текстам описывает [исходный синтаксис](../how-to/content/text-and-localization.md#raw-fotxt-syntax), его диагностику, `Baking.ProtoTextPacks`, привязчик исходных записей и контракт слияния привязанных записей, а также [исключённое содержимое и фильтры текстов](../how-to/content/text-and-localization.md#исключённое-содержимое-и-фильтры-текстов), а справочник формата текстов фиксирует новые правила синтаксиса, маршрутизации пакетов, привязчика, слияния, исключённого содержимого и проверки.
- Индекс назначений движения на серверной карте. `Map.IsMoveDestination(hex, findType, ignoreCr)` отвечает, не идёт ли к гексу другое существо карты, не обходя её существ: существо занимает конечный гекс активного движения, который регистрирует `Critter::SetMoving` и освобождает `Critter::StopMoving`, и один необязательный скриптовый резерв, который ставит `Critter.ReserveMoveDestination(hex)` и снимает `Critter.ClearMoveDestinationReservation()`. `Map::AddCritter` и `Map::RemoveCritter` держат индекс точным при переходах, телепортах и уничтожении; у индекса своя блокировка, потому что назначения меняются под покрытием одного только занимающего существа. См. [индекс назначений движения](../explanation/maps-and-movement.md#индекс-назначений-движения).

### Миграция

- **Вводящая версия и область.** Изменение входит в версию, которая заменит заголовок `Current` этой записи, поверх `2026.1.213-dev`. Оно затрагивает роль `Baker` (`TextBaker`, `ProtoTextBaker`, `MasterBaker`, `BakingContext`, новые `ExcludedContent` и `TextBakingRules`), общий читатель `TextPack`, которым пользуется каждый инструмент, загружающий исходные `.fotxt`, общий парсер `ConfigFile` (одна дополнительная опция), загрузку текстовых пакетов в `Server`, новую настройку запекания `Baking.ProtoTextPacks`, настройку запекания `Baking.ClientTextCollections`, которая заменяет `Baking.ServerTextCollections`, и модули BuildTools `fo_formats.py` и `check_text_packs.py`. Формат запечённого `.fotxt-bin`, поиск текста и ключи во время выполнения, клиент и бэкенды скриптов, протокол доставки текстов и сохранённые данные не меняются; какие пакеты создаёт `ProtoTextBaker`, определяет настройка.
- **Синтаксис исходного `.fotxt`.** Прежний смысл: `{Key1}{Key2}{Text}`, где строка без `{` пропускалась, синтаксиса комментариев не было, текст продолжался до первой `}` без экранирования `}`, его переводы строк (включая возвраты каретки CRLF) сохранялись, а текст не декодировался. Новый смысл: `Key1 Key2 = "Text"`, как описано выше. Кортеж ключей, имя коллекции, порядок записей, порядок вариантов и запечённый текст для конвертированного файла не меняются с одним исключением: многострочный текст файла с CRLF раньше сохранял `\r\n` внутри запечённого значения, а теперь запекается с `\n`, потому что возврат каретки в конце строки отбрасывается, а `\r` декодируется в пустоту. Обнаружение: `python Engine/BuildTools/convert_fotxt_syntax.py --check <каталоги или файлы>` перечисляет каждый неконвертированный файл и завершается с кодом 1; запекание прерывается на первой неконвертированной записи с `Text entry uses the removed brace syntax, write it as 'Key1 Key2 Key3 = "Text"'`. Преобразование: запустите `python Engine/BuildTools/convert_fotxt_syntax.py <каталоги или файлы>` для каждого каталога с исходными `.fotxt`, включая пакеты текстов прототипов и любой файл с текстами прототипов. До: `{Greeting}{}{Hello "friend"}` и `{Quest}{Short}{Line one` / `line two}`; после: `Greeting = "Hello \"friend\""` и `Quest Short = "Line one\nline two"`. Конвертер выдаёт однострочные записи: он экранирует `\` и `"`, записывает каждый перевод строки многострочного текста двумя символами `\n` и отбрасывает возвраты каретки внутри него, поэтому литеральная `\n` в старом значении становится `\\n` и по-прежнему запекается как обратная косая черта и `n`. Сохранённые строки комментариев копируются без изменений, кроме завершающей обратной косой черты продолжения: конвертер её удаляет и сообщает об этом, потому что такой комментарий теперь поглотил бы следующую запись. Строки, которые старый парсер пропускал, становятся комментариями `#`, а текст вне скобок записи, который старый парсер игнорировал, удаляется; о том и другом сообщается построчно. Ключ с пробелом, табуляцией, `"`, `#` или `=`, пустой первый ключ, незакрытое поле и отсутствующее второе поле или текст останавливают конвертацию этого файла с ошибкой и оставляют его без изменений; перепишите такие записи вручную. Конвертированный файл не меняется, поэтому команда идемпотентна. Отсутствие старого синтаксиса доказывают `--check` с кодом 0 и запекание, загружающее каждый пакет.
- **Записи `.fotxt`, написанные вручную.** Текстовый файл следует грамматике `ConfigFile`, поэтому запись — одна логическая строка. Перевод строки внутри текста записывайте как `\n`; буквальный перевод строки внутри кавычек завершается ошибкой `Quoted text value is not closed, a line break inside a text is written as \n`. Длинную запись переносите конечным ` \`, который соединяет строки одним пробелом и не добавляет перевода строки. Заголовок `[Section]` и строка `Key += Value` проваливают запекание; пишите текст целиком в одной записи, а полный ключ повторяйте только для добавления варианта.
- **`TextPack::LoadFromString`.** Удалён. Нативный код, загружавший исходный текст, вызывает `text_pack.LoadFromFotxt(source, collection, source_name)` вместо `if (!text_pack.LoadFromString(source, collection)) { ... }`; имя коллекции теперь обязательно (пустое имя бросает `Text pack collection name is empty`), а ошибка бросает `TextPackException` вместо возврата `false`. Код, которому нужны записи без `TextPack`, вызывает `ParseFotxt`. Обнаружение: `git grep -n "LoadFromString"` в `Source/`, `SourceExt/` и нативных расширениях; старый вызов больше не компилируется. `LoadFromBinaryData`, `LoadFromMap` и `LoadFromResources` не меняются.
- **Текстовые пакеты прототипов.** Прежний смысл: прототипы Item, Critter, Map и Location запекали `$Text` в `Items`, `Critters`, `Maps` и `Locations`, любой другой неэкспортируемый тип сущности с прототипами — в `Protos`, и `Protos` создавался всегда. Новый смысл: `Baking.ProtoTextPacks` задаёт пакет каждого типа, значение движка по умолчанию охватывает только четыре встроенных типа, и создаются только названные пакеты. Проект, чьи собственные типы сущностей имеют `$Text` и полагались на запасной `Protos`, добавляет их в свою основную конфигурацию, сохраняя прежнее имя пакета, чтобы ключи и поиск во время выполнения остались прежними: `Baking.ProtoTextPacks = Item:Items Critter:Critters Map:Maps Location:Locations Gizmo:Protos`, по одному элементу `Type:Protos` на каждый такой тип. Обнаружение: запекание проваливается с `Prototype <Type> <Name> has texts but Baking.ProtoTextPacks names no text pack for its type`, а `fo_formats.py protos` сообщает `MISSING_TEXT_PACK`. Проекту, чьи собственные типы не имеют текстов, ничего менять не нужно; если ни один тип не направлен в `Protos`, пустой пакет `Protos` больше не запекается.
- **Тексты прототипов в исходных файлах.** Новая возможность; существующие исходные файлы сохраняют смысл, потому что без привязчика каждая исходная запись остаётся в пакете, который называет её файл. Проект, которому нужны тексты прототипов в исходных файлах, выбирает своё соглашение о ключах и регистрирует привязчик в `SetupBakersHook`: `ctx->GetTextRules().SetRawTextBinder(...)`, возвращающий `RawTextKind::ProtoText` с типом, именем, `Key2` и `Key3`, которые он читает из записи, например из `Item Knife Desc = "..."`. Привязанная запись может лежать в любом исходном текстовом файле ресурсного пакета, который запекает прототипы; её ключ во время выполнения не меняется. Остальные записи файла пакета `Baking.ProtoTextPacks` остаются вспомогательными ключами пакета; такая запись, повторяющая ключ текста прототипа, проваливает запекание с `Raw text entries of pack <Pack> language <language> repeat prototype text keys` и должна быть привязана (или удалена). Привязанная запись, повторяющая язык, `Key2` и `Key3` поля `$Text` того же прототипа, проваливает запекание: удалите одно из двух объявлений, а унаследованное значение родителя переопределяйте у потомка. Привязанная запись в ресурсном пакете без `ProtoText` проваливает запекание; перенесите её к прототипам. После изменения одного лишь привязчика запустите принудительное запекание (`Baking.ForceBaking`), потому что инкрементальная проверка видит время изменения файлов, а не код правил. Поиск: `fo_formats.py protos --text-rules <module>` с модулем, повторяющим привязчик, сообщает `TEXT_COLLISION`, `UNMAPPED_TEXT_TYPE`, `UNKNOWN_TEXT_PROTO`, `RAW_TEXT_INTERSECTION` и `MALFORMED_ENTRY` в `issues`.
- **API `fo_formats.py`.** `ResolvedPrototype.texts` и `ResolvedPrototype.text_sources` удалены; один раз вызовите `load_project_prototype_texts(config, prototypes)` (или `collect_prototype_texts(prototypes, raw_packs, languages, text_packs=parse_proto_text_packs(...), rules=load_text_rules(...))` над пакетами `parse_fotxt`; передавайте `rules=` в обе функции, когда проект привязывает исходные записи к прототипам), а затем `prototype_text_entries(prototype, texts, languages)` для каждого разрешённого прототипа или `bake_prototype_text_packs(resolved, texts, languages)` для объединённых пакетов и их замечаний. `PROTO_TEXT_PACKS`, `PROTO_TEXT_FALLBACK_PACK`, `PROTO_TEXT_PACK_NAMES` и код `AMBIGUOUS_TEXT_PROTO` удалены: читайте сопоставление через `project_proto_text_packs(config)` или `parse_proto_text_packs(declarations)`; `proto_text_pack(source, text_packs)` принимает сопоставление. `TextEntry` получает `key3` и `key4` (передавайте `text`, `path` и `line` по имени), `TextPack` — `path`, а некорректные записи сообщаются с кодом `MALFORMED_ENTRY` и диагностикой движка. Инструменты, читающие JSON `protos`, должны читать `texts[<language>]` как список `{key2, key3, text, path, line}` и могут читать `warnings`; записи JSON `text` добавляют `key4`. Обнаружение: `git grep -n "\.texts\b\|text_sources\|prototype_text_entries\|PROTO_TEXT_\|AMBIGUOUS_TEXT_PROTO"` в инструментах проекта.
- **Ключи `check_text_packs.py`.** Baseline и инструменты, сопоставляющие ключи находок, должны переписать `{Key1}{Key2}` как `Key1 Key2` (а `{Key1}{}` — как `Key1`); иначе старые записи больше не подавляют свои находки, и о каждой сообщается как о `stale-exemption`. Имена правил и номера строк не меняются.
- **Потребители `ConfigFile`.** Миграция не нужна: `ConfigFileOption::CollectEntries` включается явно, а существующие опции, секции и карты ключей сохраняют смысл.
- **Порядок регенерации и запекания.** Конвертируйте все исходные `.fotxt` и обновите baseline `check_text_packs.py`, если он есть, пересоберите `Baker` и каждого нативного потребителя `TextPack`, запустите `python Engine/BuildTools/check_text_packs.py`, если проект его использует, затем перезапеките все ресурсные пакеты с текстами или прототипами. Время изменения исходных файлов инвалидирует затронутые текстовые пакеты и пакеты прототипов, поэтому ручная очистка кэша не нужна.
- **Данные, сеть и откат.** Сохранённые данные, `MigrationRule`, сохранения, маркер сетевой совместимости, идентичность Managed ABI, апдейтер и схема ресурсов не меняются; запечённые текстовые пакеты сохраняют двоичный формат и, для конвертированного ввода без новых пересечений, содержимое. Смешение версий важно только при запекании: старый бейкер не читает конвертированные файлы, а новый отвергает файлы с фигурными скобками. Откат — восстановление прежней ревизии Engine вместе с исходными файлами до конвертации.
- **`Baking.ClientTextCollections`.** Прежний смысл: `Baking.ServerTextCollections = A B` перечисляла коллекции, запекаемые только для сервера, а любая другая коллекция шла в клиентские пакеты. Новый смысл: `Baking.ClientTextCollections = X Y` перечисляет коллекции, записываемые в клиентские пакеты, а каждая другая запекается только для сервера; пустой список не отправляет клиентам ни одной коллекции, что безопасно для новой коллекции. Обнаружение: главная конфигурация без `Baking.ClientTextCollections` роняет bake сообщением `Uninitialized server setting Baking.ClientTextCollections`, оставшийся `Baking.ServerTextCollections` попадает в журнал только как `Unknown setting`, а управляемый скрипт, читающий `Settings.Baking.ServerTextCollections`, больше не компилируется. Шаги: в главном конфиге и каждом профиле замените ключ на `Baking.ClientTextCollections` со всеми коллекциями, которые клиентские скрипты, GUI или маппер ищут в клиентских пакетах (прежний клиентский набор — это все коллекции проекта за вычетом прежнего серверного списка); в управляемом коде проверяйте `Settings.Baking.ClientTextCollections.Contains(collection)` с обратной полярностью; перезапеките все пакеты ресурсов, потому что список входит в выбор бейка; неперечисленная коллекция работает у игрока только через типизированный `TextPackKey`, который доставляет сервер, поэтому перечислите коллекцию, которую клиент читает по ключу, собранному им самим. Данные, сеть и откат: сохранённые данные, `MigrationRule`, маркер сетевой совместимости, идентичность Managed ABI и формат запечённых файлов не меняются; старые клиент и сервер обмениваются тем же `NetMessage::TextList`; откат конфигурации и Engine возвращает прежнее разделение.
- **Исключённое содержимое и фильтры текстов.** Прежний смысл: каждый текстовый пакет запекал каждую запись, в том числе записи с ключом содержимого, которое `Baking.ExcludeContent` исключает из профиля. Новый смысл: запись, которую привязчик привязывает к исключённому прототипу, не попадает ни в один пакет и ошибкой не является, а фильтры текстов, которые проект добавляет через `TextBakingRules::AddTextFilter`, не пускают отвергнутые ими записи в каждый пакет, записываемый через `BakingContext::WriteTextPack`; `IsProtoNameExcluded(*output.Excluded, key.Key1.as_str())` проверяет первую часть ключа по исключённым прототипам и записям любого типа. Без фильтров ничего не убирается, поэтому менять проект не обязательно. Обнаружение: проектный бейкер текстов, который записывает пакеты через `WriteData(GetTextOutputName(...))`, а не через `WriteTextPack`, фильтры обходит. Шаги: добавьте фильтр для каждого пакета, первая часть ключа которого называет запись-владельца, чьи тексты должны уходить вместе с ней; записывайте проектные текстовые пакеты через `WriteTextPack`; перезапеките затронутые пакеты. Данные, сеть и откат: сохранённые данные, `MigrationRule`, маркер сетевой совместимости, идентичность Managed ABI и формат запечённых файлов не меняются; записи не пускаются только при запекании, а откат правил проекта и Engine возвращает прежние пакеты.
- **Приёмка.** Неконвертированный файл должен проваливать запекание с диагностикой удалённого синтаксиса фигурных скобок, буквальный перевод строки внутри кавычек, заголовок секции и строка `+=` должны проваливать его со своей диагностикой, конвертированные пакеты должны запекаться в те же тексты, что и раньше (кроме исключения для многострочных текстов с CRLF), запись, которую привязчик проекта привязывает к прототипу, должна доходить до названного прототипа и его потомков на каждом настроенном языке под неизменным ключом времени выполнения, что проверяется поиском текста проекта или в видимом клиенте, каждый тип проекта с текстами должен быть назван в `Baking.ProtoTextPacks`, а запекание профиля с `Baking.ExcludeContent` должно не пускать ни в один пакет привязанные записи исключённых прототипов без ошибки запекания и не пускать записи, которые отвергают фильтры текстов проекта, что показывают счётчики отчёта `TextFilter.*`, а когда `Baking.ClientTextCollections` перечисляет лишь часть коллекций, неперечисленные должны запекаться как `.fotxt-bin-server`, не попадать в клиентские пакеты и клиентский набор ресурсов и всё равно доходить до игрока через типизированную доставку `TextPackKey` сервером.
- Проектам миграция не нужна: методы новые, существующие движение, сохранение и сетевые форматы не меняются, а резерв — состояние времени выполнения, которое не сохраняется. Скрипты, которые обходили `Map.GetCritters` ради конечных гексов чужого движения, могут перейти на `Map.IsMoveDestination`; планировщик, учитывавший ещё и свои поставленные в очередь назначения, резервирует их через `Critter.ReserveMoveDestination`. Новые экспорты входят в `FO_COMPATIBILITY_VERSION`, поэтому сервер и клиент пересобираются из этой ревизии Engine вместе; существующие имена в скриптах, идентификаторы и сохранённые данные сохраняют смысл.

## 2026.1.214-dev - 2026-12-10

### Исправлено

- Проверка push для `2026.1.212-dev` остановилась на двух проверках, которые всё ещё ждали прежние формы `RemoteCall`. Дымовая проверка учебного примера `MinimalMultiplayer` и стартовая проверка `MinimalProject` считали некорректной каждую запечённую запись метаданных `RemoteCall`, потому что ожидали аргументы из трёх полей; теперь они принимают записи `type, nullable, name, limit count` с парами селектора и значения. `BuildTools/tests/test_docs_scripting_foundations.py` ждал отдельные сообщения `Negative array size` и `Negative dict size`, теперь ждёт проверку `Negative collection size` из `ClientDataValidation.cpp`.
- В baseline безопасности исключений не было строк для двух вспомогательных функций ветра частиц из `2026.1.213-dev`, поэтому `exception-safety --require-classified` падал с двумя ошибками markerless. `ApplyEffekseerExternalVelocity` классифицирована как `NoThrow` (простой установщик на живом дескрипторе), `ParticleSystem::ApplyWind` — как `Strong` (бэкенд проверяет скорость до сохранения).
- В сгенерированных конфигурациях примеров `MinimalMultiplayer`, `ContentShowcase`, `PackagingMatrix` и `MechanicsSandbox` не хватало настройки `Render.ParticleWindResponses`, добавленной в `2026.1.213-dev`; они перегенерированы, а закреплённые числа в `test_docs_api.py` (2694 явных контрактных символа) и `test_docs_description_translations.py` (5480 записей) обновлены под новую настройку.
- Руководство по текстам и справочник формата текстов утверждали, что секции fixed type с `HasProtos` дают тексты `Protos`. `ProtoTextBaker` не регистрирует fixed type для текстов прототипов ни до, ни после этого изменения, поэтому такие секции текста не дают; документация теперь говорит об этом, и `fo_formats` этому соответствует.

### Миграция

- Меняются только дымовые скрипты примеров, сгенерированные конфигурации примеров, тесты build-tools и baseline безопасности исключений; API, форматы и ресурсы Engine остаются прежними, миграция проектов не нужна.

## 2026.1.213-dev - 2026-12-09

### Добавлено

- Ветер частиц. `ParticleManager::SetWind(velocity)` задаёт ветер в мировых единицах карты в секунду (+X — вправо по экрану, +Y — вверх, +Z — к камере); клиентские скрипты задают его сразу для частиц спрайтов и моделей через `Game.SetParticleWind(float32 x, float32 y, float32 z)`, неконечная компонента вызывает исключение. Новая настройка `Render.ParticleWindResponses` перечисляет затронутые эффекты записями `path,response`, где response — конечная неотрицательная доля ветра; ошибочные или повторные записи прерывают создание менеджера частиц. Частицы такого эффекта, уже живущие в мире, сносятся на `wind * response` поверх собственного движения, а новые по-прежнему рождаются у эмиттера; в штиль снос прекращается без возврата частиц. `ParticleSystem::SetWindTransform` переводит ветер в пространство размещения системы, а частицы модели получают пространство позы корня с наклоном камеры атласа и масштабом позы.
- `ParticleRuntimeSystem::SetExternalVelocity(velocity)` сносит частицы в мировом пространстве в единицах размещения в секунду. Effekseer применяет её через новый `(FOnline Patch)` `Manager::SetExternalVelocity`: скорость прибавляется к глобальному смещению частиц с привязкой `NotBind`, `NotBind_Root` или `WhenCreating`, поэтому привязанные к родителю частицы движутся только с ним; SPARK сдвигает живые частицы перед каждым шагом симуляции.

### Миграция

- Проектам миграция не нужна: `Render.ParticleWindResponses` по умолчанию пуста, ветер начинается с нуля, поэтому частицы ведут себя как раньше. Собственный backend `ParticleRuntimeSystem` должен реализовать новый чисто виртуальный `SetExternalVelocity`. Код, создающий `ParticleSystem`, проходит через `ParticleManager::CreateParticle`, сигнатура которого не изменилась.

## 2026.1.212-dev - 2026-12-09

### Изменено

- Структурные пределы `///@ RemoteCall` перенесены с вызова целиком на части его аргументов. Аргумент может начинаться со списка пределов в квадратных скобках; каждый — `MaxCount N` (число элементов коллекции) или `MaxBytes N` (сериализованный размер в байтах вместе с 4-байтовым префиксом длины или количества), при необходимости после узла: `Item.` — каждый элемент массива, `Key.` и `Value.` — каждый ключ и значение словаря, `Value.Item.` — каждый элемент вложенного массива; например `[MaxCount 256, Item.MaxBytes 4096] string[] entries` или `[MaxCount 16, Key.MaxBytes 64, Value.MaxCount 8, Value.Item.MaxBytes 128] string=>string[] tags`. Предел без узла ограничивает сам аргумент, а у коллекции его `MaxBytes` сужает предел, который дают количества. Узел должен существовать в типе аргумента и содержать значение переменного размера. Вызов `Server` должен ограничивать каждый уровень: каждая коллекция и вложенный массив объявляют своё количество, а каждое значение-строка или ref type — собственный `MaxBytes`, поэтому у каждого вызова, который отправляет клиент, есть предел тела; вызов `Client` может оставлять узлы без предела. Значение — положительное целое число или `Group.Name` целочисленной настройки движка либо `///@ Setting`, доступной принимающей стороне; получатель читает эту настройку из своей конфигурации выполнения, поэтому подконфигурации и переопределения из командной строки действуют. Сервер выводит из этих пределов предел тела вызова и проверяет его до выделения памяти вместе с `ServerNetwork.MaxRemoteCallPayloadSize`; validator и оба scripting decoder проверяют каждое количество и размер каждого ключа, значения, элемента и вложенного массива. Сервер проверяет пределы-настройки всех входящих вызовов в `InitNetworkingJob`, клиент — в конструкторе своего движка; настройка, в которой нет положительного целого, останавливает запуск с `SettingsException`.
- Native API: `RemoteCallDesc::MaxPayloadSize` и `RemoteCallDesc::MaxCollectionSize` заменены на `RemoteCallDesc::ArgLimits` — по одной записи `RemoteCallArgLimits` на аргумент с `RemoteCallNodeLimits` `Arg`, `Key`, `Value` и `Item`, каждая из которых содержит `MaxBytes` и `MaxCount` — записи `RemoteCallLimit` с числом `Value` или `SettingName`. Типы и функции удалённых вызовов переходят из `Common.h` и `EngineBase.h` в модуль `RemoteCall.h`, который заменяет `RemoteCallWire.h`; его функции находятся в `namespace RemoteCall`. Добавлены `RemoteCall::ResolveLimit`, `RemoteCall::ResolveArgLimits` (в `RemoteCallArgBounds`), `RemoteCall::GetMaxPayloadSize`, `RemoteCall::FindLimit`, `RemoteCall::IsArgBounded`, `RemoteCall::HasFixedWireSize`, `RemoteCall::ParseLimitValue`, `RemoteCall::LIMIT_SELECTORS` и `BaseEngine::VerifyInboundRemoteCallLimits`; `GetRemoteCallSimpleValueMinWireSize`, `WriteRemoteCallSimple` и `ReadRemoteCallSimple` становятся `RemoteCall::GetSimpleValueMinWireSize`, `RemoteCall::WriteSimple` и `RemoteCall::ReadSimple`; `ValidateInboundRemoteCallData` принимает `GlobalSettings` принимающей стороны.
- Метаданные: запись каждого аргумента `RemoteCall` — `type, nullable, name, limit count`, за которыми идёт пара `selector, value` на каждый объявленный предел, например `Item.MaxBytes 4096`; trailer `Limits` уровня вызова удалён. `METADATA_FILE_VERSION` равна 7, маркер совместимости увеличен. `BuildTools/docs_metadata.py` выдаёт схему версии 4: каждый элемент `arguments[]` содержит `limits` — объект из объявленного selector в целое число или имя настройки, объект `limits` уровня вызова и колонка `Limits` в Markdown удалены, а объявление записывает пределы аргументов в квадратных скобках.

### Исправлено

- `BuildTools/docs_metadata.py` отказывал на каждом удалённом вызове Managed C# с `RemoteCall subsystem hint has an unsupported script extension: cs`. Начиная с `2026.1.196-dev` baker сохраняет для объявления Managed только backend `cs` вместо имени исходного файла, а декодер по-прежнему узнавал вызовы Managed по суффиксу файла `.cs`. Теперь подсказка `cs` означает Managed C#, имя файла `.fos` — AngelScript; любая другая подсказка по-прежнему отклоняется.

### Миграция

1. Появилось в этой версии, после `2026.1.211-dev`. Затрагивает каждое объявление `///@ RemoteCall` с `MaxBytes` или `MaxCollectionSize` после `)` и каждое объявление `///@ RemoteCall Server` с аргументом-строкой, ref type или коллекцией в исходниках AngelScript и Managed C#, native-код, который читает `RemoteCallDesc::MaxPayloadSize` / `MaxCollectionSize`, собирает `RemoteCallDesc` или вызывает `ValidateInboundRemoteCallData`, записанные вручную записи метаданных `RemoteCall` в тестах и потребителей сгенерированного JSON `project-remote-calls`.
2. Прежний смысл: `MaxBytes N` ограничивал всё сериализованное тело, а `MaxCollectionSize N` — число элементов каждого уровня каждой коллекции вызова; `0` или отсутствие означали отсутствие предела. Новый смысл: каждый предел ограничивает один узел одного аргумента. `MaxBytes` всего аргумента сохраняет единицу измерения (сериализованные байты вместе с префиксами длины и количества); `MaxCount` заменяет `MaxCollectionSize` и ограничивает только названный уровень, поэтому внешний словарь и его вложенные массивы получают отдельные количества (`MaxCount`, `Value.MaxCount`); `Key.MaxBytes`, `Value.MaxBytes`, `Item.MaxBytes` и `Value.Item.MaxBytes` ограничивают каждый ключ, значение или элемент отдельно. Кодирование на проводе не меняется. У вызова `Client` отсутствие по-прежнему означает отсутствие предела, но вызов `Server` больше не может оставить ни один уровень без предела, `MaxBytes` всего аргумента больше не ограничивает коллекцию вызова `Server`, а `0` в исходнике отклоняется. Вызов, все аргументы которого имеют фиксированный размер, теперь ограничен своим точным размером без объявлений. Форма уровня вызова и общее количество удалены, потому что общий бюджет позволял короткому полю занимать запас длинного и было неясно, относится предел к коллекции или к каждому её элементу.
3. Обнаружение: `grep -rnE '///@ RemoteCall .*(\) *(MaxBytes|MaxCollectionSize)|MaxCollectionSize)'` по всем каталогам скриптовых исходников, включая сгенерированные и тестовые. Предел после `)` проваливает запекание с `Invalid RemoteCall codegen tag: unexpected tokens after ')', declare limits per argument as [MaxCount N, Item.MaxBytes N] before its type`; `MaxCollectionSize` — с `unknown argument limit`; предел у узла, которого нет в типе или у которого фиксированный размер, — с `names no value of variable size or collection`. Вызов `Server` с неограниченным уровнем проваливает запекание с `Invalid RemoteCall codegen tag: a Server remote call needs MaxCount on every collection level and MaxBytes on every string or ref-type value` и называет вызов и первый такой аргумент; кандидатов перечисляет `grep -rnE '///@ RemoteCall Server .*(string|any|\[\]|=>)'`. Native-потребители не компилируются из-за удалённых полей, а метаданные, запечённые прежним Engine, отклоняются с `Baked metadata file version does not match the engine, resources must be rebaked`. Проект без совпадений и без native-кода удалённых вызовов затрагивает только перезапекание.
4. Преобразование: удалите options после `)`. Переименуйте `MaxCollectionSize` в `MaxCount` у каждого аргумента-коллекции, который он должен был ограничивать; у словаря массивов добавьте `Value.MaxCount` для вложенных массивов. Разделите прежний бюджет `MaxBytes` между аргументами по наибольшему допустимому сериализованному размеру каждого и уберите его, если все аргументы имеют фиксированный размер. Задайте каждому значению-строке или ref type вызова `Server` собственный `MaxBytes`: `[MaxBytes N]` у аргумента-строки, `Item.MaxBytes` у элементов `string[]` или массива ref type, `Key.MaxBytes` / `Value.MaxBytes` у ключей и значений словаря, `Value.Item.MaxBytes` у элементов вложенных массивов; размер строки считайте в байтах UTF-8 плюс 4-байтовый префикс длины, а не в символах. Например, `///@ RemoteCall Server Submit(int64 id, string[] lines) MaxBytes 65536 MaxCollectionSize 256` становится `///@ RemoteCall Server Submit(int64 id, [MaxCount 256, Item.MaxBytes 4096, MaxBytes 65528] string[] lines)`, `///@ RemoteCall Server Ping(int32 id) MaxBytes 4` — `///@ RemoteCall Server Ping(int32 id)`, а неограниченный `///@ RemoteCall Server Say(string text)` — `///@ RemoteCall Server Say([MaxBytes 4096] string text)`. Если предел повторяет настроенное значение, укажите настройку: `[MaxCount Batch.MaxEntries, Item.MaxBytes 4096] string[] lines`; это должна быть целочисленная настройка движка или `///@ Setting` с целью `Common` либо принимающей стороной. Native-код: подключайте `RemoteCall.h` вместо `RemoteCallWire.h` и вызывайте `RemoteCall::WriteSimple`, `RemoteCall::ReadSimple` и `RemoteCall::GetSimpleValueMinWireSize` вместо `WriteRemoteCallSimple`, `ReadRemoteCallSimple` и `GetRemoteCallSimpleValueMinWireSize`; замените `call.MaxPayloadSize` на `RemoteCall::GetMaxPayloadSize(call, settings)`, где пустой результат означает отсутствие предела; читайте пределы аргумента через `RemoteCall::ResolveArgLimits(call.ArgLimits[i], settings)`, у результата которого `Arg.MaxBytes`, `Arg.MaxCount`, `Key.MaxBytes`, `Value.MaxBytes`, `Value.MaxCount` и `Item.MaxBytes` равны `0`, если предела нет; давайте каждому собранному вручную `RemoteCallDesc` ровно одну запись `ArgLimits` на аргумент; передавайте настройки принимающей стороны новым последним аргументом `ValidateInboundRemoteCallData`. Записанные вручную записи метаданных теряют хвост `"Limits", "0", "0"` и получают после типа, nullability и имени каждого аргумента число пределов и их пары, например `"0"` или `"1", "MaxCount", "8"`. Инструменты, читающие сгенерированный каталог, читают `arguments[].limits` по selector вместо `limits` уровня вызова.
5. Пересоберите Engine и baker, перезапеките серверные и клиентские метаданные из одних исходников, перегенерируйте каталог удалённых вызовов командой `python Engine/BuildTools/docs_metadata.py --root . --metadata <server .fometa> --metadata <client .fometa> --write`, затем скомпилируйте оба scripting backend и все роли.
6. Сохранённые данные не меняются; миграция данных и `MigrationRule` не нужны.
7. Раскладка метаданных изменилась и маркер совместимости увеличен, поэтому сервер и клиент должны быть из одной revision Engine и одного запекания и разворачиваются вместе. Имена вызовов, порядок, типы и nullability аргументов и их кодирование на проводе не меняются. Откат — прежний Engine с прежними объявлениями и запеканием.
8. Приёмка: старый синтаксис и вызов `Server` с неограниченным уровнем проваливают запекание; количество, ключ, значение, элемент, вложенный массив или аргумент сверх своего предела отклоняются с `ClientDataValidationException` и отключают только своего отправителя; предел-настройка следует конфигурации выполнения; настройка без положительного целого останавливает запуск сервера и клиента.

## 2026.1.211-dev - 2026-12-09

### Исправлено

- Любой запрос update-файла и любой remote call обновляли часы прогресса до входа для `ServerNetwork.LoginTimeout`, поэтому peer мог бессрочно удерживать неаутентифицированное место, повторяя один дешёвый диапазон updater или неудачный вызов аутентификации. Теперь прогрессом считаются только рукопожатие и байты update-файлов, которые соединению ещё не передавались; успешная аутентификация по-прежнему завершает отслеживание до входа. `ServerConnection::RegisterUpdateFileProgress()` хранит переданные диапазоны соединения упорядоченным ограниченным набором: после 1024 несмежных диапазонов новый поглощает промежуток до соседа, поэтому выбранные пиром смещения не увеличивают ни память, ни стоимость запроса. Это покрывают `ServerConnectionCountsOnlyNewUpdateBytesAsLoginProgress` и `ServerConnectionBoundsServedUpdateRanges`.

### Миграция

- Миграция проектов не требуется. Сценарий до входа, который держит соединение повторными remote call, например несколькими неудачными попытками аутентификации, теперь должен завершиться в пределах `ServerNetwork.LoginTimeout` от рукопожатия или последних новых данных обновления; увеличьте настройку, если экран входа проекта держит соединение дольше.

## 2026.1.210-dev - 2026-12-09

### Исправлено

- Проверка публикации предыдущего шага остановилась ещё на двух проверках, которые идут после уже исправленных. `Check formatting` нашла два файла, которые `clang-format` переписывает (лямбда `log_stale_update` в `ServerEngine::Process_Property()` и пустая строка в `Test_ModelAnimationPoseProcedural.cpp`), а `Validate documentation` запустила `validate_project_interface.cmake`, который всё ещё ждал 64 опции CMake вместо 65, которые даёт `FO_PERSISTENT_CRITTER_POSITION`. Оба места исправлены; baseline безопасности исключений сохраняет прежние хеши, потому что аудит не учитывает разметку.

### Миграция

- Меняются только форматирование и тест инструментов сборки; API, форматы и ресурсы движка остаются прежними, поэтому проектам миграция не нужна.

## 2026.1.209-dev - 2026-12-09

### Изменено

- Обновлена зависимость `glob` инструмента `BuildTools/angelscript-debugger` (Dependabot #262). Обновление было влито отдельным коммитом без шага версии, поэтому проверка публикации master (`master must increment minor by one`) на нём падала; этот шаг несёт приращение версии.

### Исправлено

- `Validate documentation` падала на тесте формата моделей после добавления описаний `Seat`, `SeatIk`, `IkChain` и `SteerBone`: тест всё ещё закреплял 33 группы токенов и 60 токенов парсера. Теперь он ожидает 37 и 64.
- Проверка раскладки нативных исходников отклоняла трёхстрочный комментарий в `Source/Tests/Test_PathFinding.cpp`; он сокращён до предела в две строки.
- Нативные аудиты остановились на шаге с седоками: `exception-safety --require-classified` нашёл 31 неклассифицированное или изменённое тело, а аудит умных указателей — сравнение двух обёрток через `.get()` в `ModelInstance::UnmountModel`. Строки базовой линии пересчитаны для функций посадки, IK, рулёжки и цены пути, сравнение использует сами обёртки.
- Аудит умных указателей отклонил `ServerEngine::Process_Property()` после шага проверки прав на запись свойств: `target_cr = controlled_cr` читался как присваивание сырого указателя в `refcount_nptr`, потому что `controlled_cr` был объявлен через `auto`. Теперь тип `refcount_nptr<Critter>` указан явно, а строка `Process_Property` в baseline безопасности исключений несёт новый хеш тела с прежним уровнем `Basic`.
- `test_docs_api.py` и `test_docs_description_translations.py` закрепляли число символов API и сгенерированных описаний (2690 явных контрактных символов, 5475 записей); ограничения предавторизационных сессий предыдущего шага доводят их до 2692 и 5477, а опция CMake шага о постоянной позиции существа поднимает инвентарь описаний до 5478 (88 записей CMake), а `test_docs_cmake.py` — до 65 опций.

### Миграция

- Меняются только модульные тесты, базовые линии аудитов и зависимость инструмента разработчика; API, форматы и ресурсы движка остаются прежними, поэтому проектам миграция не нужна.

## 2026.1.208-dev - 2026-12-09

### Исправлено

- `Process_Property()` записывал клиентское свойство в криттера, предмет, карту или локацию, которые задание игрока не покрывало: задание удерживает только игрока и его управляемого криттера, поэтому запись в другого криттера, предмет, карту или локацию гонялась с worker, владевшим ими. Теперь обработчик синхронизирует игрока вместе с целью и картой и локацией, к которым цель относится, и заново проверяет заявленную связь перед записью; цель, изменившаяся за это время, становится записанным в журнал и игнорируемым устаревшим обновлением.
- Запись `MapItem` принимала любой предмет по идентификатору, в том числе предмет в инвентаре криттера или скрытый от игроков, поэтому клиент, узнавший идентификатор чужого предмета, мог менять его свойства `ModifiableByAnyClient`. Теперь предмет должен быть видимым предметом на гексе своей карты.
- Проверки метаданных свойства (отключено, виртуальное, не синхронизируется, не public sync, недоступно клиенту для записи) теперь выполняются до поиска цели, поэтому запрещённая запись отклоняется, даже если её цели уже нет.

### Миграция

- Миграция проектов не требуется. Клиент, который записывал свойства `ModifiableByAnyClient` предметов на карте через идентификатор предмета из инвентаря или в скрытые предметы на карте, теперь видит, что такие записи игнорируются и записываются в журнал как устаревшие обновления.

## 2026.1.207-dev - 2026-12-08

### Добавлено

- `ServerNetwork.HandshakeTimeout` (по умолчанию 15000 мс) задаёт абсолютный срок от создания транспорта до завершения рукопожатий защищённого канала и приложения. Ничто его не продлевает, поэтому peer, так и не завершивший рукопожатие, освобождает место до входа за секунды, а не за минуты, которые `LoginTimeout` допускает между шагами аутентификации и обновления. Истечение записывает `DisconnectReason::LoginTimeout`; ноль отключает срок. Его покрывает `ServerConnectionHandshakeTimeoutIsAbsolute`.
- `ServerNetwork.MaxPreLoginConnections` (по умолчанию 100) ограничивает сессии, ещё не выполнившие вход. Сверх лимита новое соединение отклоняется при accept, до выделения `ServerConnection`, RPC state, `Player` и worker job, поэтому неаутентифицированные peer не занимают ёмкость, оставленную для вошедших игроков. Строка журнала об отказе теперь сообщает также число соединений до входа и лимит.

### Изменено

- Значения допуска сервера по умолчанию ограничены: `ServerNetwork.InactivityDisconnectTime` 0 → 60000 мс, `LoginTimeout` 0 → 300000 мс, `MaxConnections` 0 → 1000, `MaxPlayers` 0 → 900 и `NewConnectionRatePerSec` 0 → 20. Раньше сервер с настройками по умолчанию бессрочно держал любое число молчащих сокетов до входа. Ноль по-прежнему выбирает политику без ограничения для каждой настройки.
- `ServerEngine::ShouldAcceptConnection` принимает текущее число соединений до входа и лимит до входа после прежних аргументов соединений и игроков.
- Часы активности и прогресса входа соединения стартуют при создании его транспорта, а не при первом проходе worker.

### Исправлено

- Таблица частоты подключений по источникам ничего не отклоняла при заполнении: после удаления окон прошедших секунд она всё равно вставляла каждый новый источник, поэтому различные источники в пределах одной секунды увеличивали её без ограничения. При фиксированной ёмкости 50000 источников она теперь отклоняет новые identities источников до смены их окна; известные источники сохраняют свои окна.

### Миграция

- Проекты, полагавшиеся на неограниченные значения по умолчанию, явно задают нужные значения в конфигурации; `0` возвращает прежнее поведение без ограничения для каждой настройки. Проверьте серверы, рассчитанные на более чем 900 игроков или 1000 соединений, нагрузочные тесты и фермы ботов, открывающие более 20 соединений в секунду или более 100 сессий до входа с одного хоста, и клиентов, чьё рукопожатие может длиться дольше 15 секунд.
- Обработчики `DisconnectReason::LoginTimeout` теперь видят и истёкший срок рукопожатия; значение и его номер не изменились.
- Вызывающие `ServerEngine::ShouldAcceptConnection` передают число соединений до входа и `ServerNetwork.MaxPreLoginConnections`.

## 2026.1.206-dev - 2026-12-08

### Исправлено

- Подключённый клиент мог заполнить журнал сервера через `NetMessage::UnresolvedHash`. Каждый отчёт о хеше, который соединение могло разрешить, писал предупреждение `could not resolve delivered hash`, а к таким хешам относится всё, что запечено в пакеты клиента, поэтому повтор одного значения писал строку на каждое сообщение без ограничения. Отчёты о хешах, которые сервер никогда не отправлял, уже ограничивались 1000 различных значений на сервер, но одно соединение могло заполнить этот набор в одиночку. Теперь `ServerConnection::TryRegisterHashReportLog` даёт каждому соединению четыре предупреждения об отчётах, общие для обоих видов; последующие отчёты по-прежнему обрабатываются, а на доставленный хеш по-прежнему приходит его строка, но в журнал они ничего не пишут. Бюджет покрывают `ServerConnectionBoundsHashReportLogs` и `ServerBoundsUnresolvableHashReportsPerConnection`.
- `ServerConnectionBoundsQueuedUpdaterOutput` ожидал второй ответ апдейтера в начале следующей пачки транспорта, но ответ на пинг, поставленный в очередь раньше, уходит первым, поэтому тест всегда падал на идентификаторе сообщения. Теперь он сначала читает этот ответ на пинг.

### Миграция

- Миграция проектов не требуется: протокол и ответы не изменились, отбрасываются только повторные предупреждения об отчётах одного соединения. При диагностике доставки, потерявшей хеш, смотрите первые предупреждения соединения.

## 2026.1.205-dev - 2026-12-08

### Добавлено

- Скорость воспроизведения и вес позы для анимаций спрайтов. `Sprite::SetSpeed(speed)` задаёт множитель темпа (конечный, `>= 0`; `1` сохраняет авторский темп, `0` держит позу), который сохраняется и для следующих вызовов `Play`; `SpriteSheet` умножает на него прошедшее время кадров. `Sprite::SetWeight(weight)` задаёт долю `0..1` позы клипа поверх позы покоя для спрайтов, у которых она есть, например скелетных спрайтов проекта; базовая реализация и `SpriteSheet` его игнорируют. Оба значения по умолчанию равны `1`.
- Клиентские `Item.SetAnimSpeed(float32 speed)` и `Item.SetAnimWeight(float32 weight)` передают значения спрайту предмета на карте и сохраняют их при смене картинки, как `ItemHexView` уже сохраняет фазу и направление; скриптовая ошибка отклоняет неконечную или отрицательную скорость и вес вне `0..1`. Предметы вне вида карты оба вызова игнорируют.

### Миграция

- Проектам миграция не нужна: существующие спрайты сохраняют скорость и вес `1`, поэтому воспроизведение не меняется. Фабрика спрайтов проекта может переопределить `SetSpeed`/`SetWeight`, чтобы их поддержать.

## 2026.1.204-dev - 2026-12-08

### Изменено

- Провайдер SQLite в `Server.DbStorage` называется `SQLite` вместо `DbSQLite`, как и `JSON`, `Mongo` и `Memory`: файловая база SQLite настраивается как `SQLite <directory>`. `DbSQLite <directory>` больше не распознаётся и завершается ошибкой `Wrong storage options`.

### Исправлено

- Учётные данные MongoDB больше не попадают в стартовую диагностику. `Server.DbStorage` содержит всю строку подключения (`Mongo mongodb://user:password@host/... <database>`), и её могли напечатать три пути: журнал переопределений командной строки писал `Set Server.DbStorage to <value>`, `ConnectToDataBase` журналировал первое слово любого значения как провайдер и помещал всё значение в исключение `Wrong storage options`, а `DbMongo` копировал в `DbMongo Failed to parse URI` сообщение драйвера о разборе, которое может цитировать хост и значения параметров. `Common.SecretSettingTokens` теперь включает `dbstorage`, а `GlobalSettings::IsSecretSettingName` маскирует `Server.DbStorage`, даже если проект заменяет этот список. `ConnectToDataBase` журналирует только известные имена провайдеров `JSON`, `SQLite`, `Mongo` и `Memory` и бросает `Wrong storage options` без значения. Ошибка разбора URI Mongo несёт только домен и код ошибки драйвера. Юнит-тесты проводят canary-учётные данные через каждый путь и проверяют, что они не попадают ни в журнал, ни в сообщение исключения.

### Миграция

- Замените `DbSQLite <directory>` на `SQLite <directory>` в каждом значении `Server.DbStorage`: в конфигах, sub-config, командных строках и запусках тестов и инструментов. Каталог хранилища и его `Storage.sqlite` остаются как есть и не требуют преобразования.
- Маскирование не требует миграции. Проект, который задаёт собственный `Common.SecretSettingTokens`, сохраняет маскирование `Server.DbStorage`, не перечисляя его. Отклонённую строку хранилища диагностируйте по её настроенному значению, а не по журналу; ошибка разбора URI Mongo сообщает домен и код ошибки libmongoc.

## 2026.1.203-dev - 2026-12-07

### Исправлено

- Штатный клиент updater мог быть отключён с `UpdaterError`, когда в очереди его соединения ещё ждал ответ на ping в момент записи полноразмерного ответа `UpdateFileData`. Потолок исходящей очереди до входа в игру, введённый вместе с ограничением очереди, фиксировался ровно на уровне уже ожидающих байт плюс один максимальный ответ, но ответ на `Ping` и `TimeSync`, которые сервер пишет в ту же plaintext-очередь, учитываются в нём, поэтому ответ полного размера порции выходил за потолок на несколько десятков байт, если транспорт ещё не запечатал их (интеграционный тест `ClientUpdaterKeepsConfirmedBytesWhenTheUdpServerDropsAndResumesOnTheNextRun` падал на медленных раннерах). Теперь потолок оставляет ещё `ServerConnection::UPDATE_OUTPUT_CONTROL_RESERVE` (1024 байта) под такие служебные сообщения; клиент, который продолжает писать служебные сообщения сверх запаса, и второй ответ, который не помещается, по-прежнему отключаются. Юнит-тест ограничения очереди проверяет обе стороны: ожидающее служебное сообщение рядом с полным ответом принимается, а превышающее запас отклоняется.

### Миграция

- Миграция проектов не требуется: протокол, настройки и сохранённые данные не изменились, потолок только до входа в игру становится на 1024 байта больше.

## 2026.1.202-dev - 2026-12-07

### Исправлено

- `validate_package_interface.cmake` всё ещё ожидал шесть целей пакета, но изменение геометрии спрайтов добавило в `PackageInterface.json` цель `GeometryViewer`, и `Validate documentation` падал с `Unexpected package interface dimensions`. Проверка теперь ожидает семь целей.

### Миграция

- Меняется только тест сборки; API, форматы и ресурсы Engine остаются прежними, проекту миграция не нужна.

## 2026.1.201-dev - 2026-12-07

### Исправлено

- Клиент мог заставить сервер удерживать неограниченный объём памяти до входа в игру, отправляя запросы обновления и не читая ответы: каждый ответ `UpdateFileData` размером до `Network.UpdateFileMaxPortionSize` байт добавлялся в plaintext-буфер вывода соединения без потолка. Теперь первый ответ фиксирует потолок такого соединения до входа на уровне уже ожидающих байт плюс один максимальный ответ (`ServerConnection::QueueUpdateFileData`), транспорт может держать ещё одну запечатанную пачку, пока ждёт, а ответ, который не помещается, пишет предупреждение и закрывает соединение с `UpdaterError`, а не увеличивает буфер. `NetOutBuffer` получил необязательную максимальную длину, которая проверяется до любого роста, а успешный вход снимает потолок, действующий только для обновления, до записи состояния игрока. Это же изменение не оставляет в буфере вывода наполовину записанный заголовок сообщения, отклонённого в самом начале: `OutBufAccessor` откатывает его, и следующее сообщение этого соединения начинается чисто.

### Миграция

- Миграция проектов не требуется: протокол, настройки и сохранённые данные не изменились. Клиент, который запрашивает следующую порцию только после получения предыдущей, как штатный updater, потолка не достигает. Код, вызывающий `Player::Send_UpdateFileData` напрямую, теперь передаёт предел порции и обязан обработать результат `bool`: он равен `false`, когда ответ не поместился.

## 2026.1.200-dev - 2026-12-07

### Исправлено

- Unity-сборка юнит-тестов падала на неоднозначном `MakeClientEngine`: `Test_AngelScriptClientServerIntegration.cpp` и `Test_ClientServerIntegration.cpp` подключают `TestClientServerIntegration` в область файла, и когда unity-пакеты сгруппировали их перед тестами клиентского движка, неквалифицированный однопараметрический вызов в `Test_ClientEngine.cpp`, `Test_ModelMeshGenerationException.cpp` и `Test_AngelScriptClientEngine.cpp` подходил под оба помощника. Вызовы теперь квалифицированы `ClientEngineTests::`, как это уже делают интеграционные тесты.
- Тест инвентаря переводов описаний всё ещё ожидал число записей до документов и записей API геометрии спрайтов; теперь он ожидает 5461 запись (`api` 2687, `image-format` 255, `map-format` 224, `package` 71, `prototype-format` 202).
- Тесты документации отстали от документации геометрии спрайтов: устаревшие маршруты `Docs/FrontendAndRendering.md`, `Docs/BakingPipeline.md`, `Docs/MapperManual.md` и `Docs/MapperTools.md` теперь содержат новые разделы (Single-angle sprite loading, Strips of items with sprite geometry, Sprite geometry index, Sprite geometry items с подразделами, Geometry viewer), которых требуют их тесты маршрутов; тест модели API ожидает 2684 явных контрактных символа (2683 experimental, 1 internal), а тест кэша формата изображений сверяет переформулированную фразу о ключе кэша (хешированный путь, `AtlasType` и индекс запечённого направления).
- В сгенерированных конфигах примеров Minimal Multiplayer, Content Showcase, Packaging Matrix и Mechanics Sandbox не хватало нового параметра `Baking.FootprintCoverage`, поэтому их `generate_config.py --check` считал их устаревшими. Они пересозданы собственными генераторами.
- `CritterPreviewSprite.cpp` задавал размер набора слоёв через `MODEL_LAYERS_COUNT`, который `Rendering.h` объявлял только в сборках с 3D-моделями, поэтому пример со сборкой `FO_ENABLE_3D=0` (Linux-проверки Minimal Multiplayer и Mechanics Sandbox) останавливался на `ClientLib`. Теперь константа берётся из всегда определённого `FO_MODEL_LAYERS_COUNT` и объявлена в любой сборке; ограничения только для моделей остались под `FO_ENABLE_3D`.
- Пять нативных файлов, оставшихся неотформатированными после изменения геометрии спрайтов (`Test_Mapper.cpp`, `Test_ServerMapOperations.cpp`, `Test_SpriteGeometry.cpp`, `GeometryViewer.h`, `Mapper.cpp`), отформатированы через `format-source`, и `Check formatting` не видит расхождений.

### Миграция

- Меняются юнит-тесты, форматирование нативных файлов, конфиги примеров, устаревшие маршруты документации и одна константа только для сборки; API, форматы и ресурсы Engine остаются прежними, проекту миграция не нужна.

## 2026.1.199-dev - 2026-12-07

### Добавлено

- Геометрия объектов для спрайтов `.fofrm`. Корневой `GeometryBox = Width Depth Height` в мировых единицах карты, хотя бы с одной секцией `[DirAngle N]` (градусы `0..359` в терминах `mdir`, до 255 на дескриптор), выпекается в один спрайт, направления которого — углы по возрастанию. Новый baker `SpriteGeometry` считает футпринт карты для каждого угла и пишет один индекс `SpriteGeometry/<PackName>.foinfo` на пак ресурсов. `Baking.FootprintCoverage` (по умолчанию `50`, допустимо `1..100`) — процент площади клетки карты, который должно покрыть основание бокса, чтобы клетка вошла в футпринт.
- Необязательный yaw бокса fofrm: `GeometryBox = Width Depth Height [Yaw]`. `Yaw` — конечный угол в градусах в конвенции `mdir` (по часовой стрелке, по умолчанию `0`), нормализуемый в диапазон от `0` включительно до `360` исключительно. Это постоянный поворот основания бокса относительно направления взгляда, поэтому рисунки, у которых земной прямоугольник стоит криво, сохраняют ключи углов, равные направлению: основание `[DirAngle A]` стоит под углом `A + Yaw`, и эту основу используют поиск футпринта, покрытие, полосы, слои бокса и футпринта в Mapper и предупреждения Mapper, а Inspector Mapper показывает строку `Box yaw` для повёрнутого бокса. `SpriteGeometryBox` получает `Yaw`, а `SpriteGeometryHelper` — `NormalizeBoxYaw`; индекс `SpriteGeometry` хранит yaw необязательным четвёртым числом `GeometryBox`, записываемым только когда он не равен `0`.
- Направленный `Game.LoadMapSprite(hstring picMap, mdir dir)` на клиенте. Для картинки с геометрией спрайта он грузит угол, обслуживающий `dir`, по тому же правилу ближайшего угла, что и у предмета, так что скриптовое превью показывает угол направления, а не ближайший к 0. `Map.DrawMapSprite` добавляет экранный сдвиг этого угла к `Offset` holder, как `ItemHexView` для размещённого предмета, поэтому призрак, нарисованный на гексе, совпадает с предметом. Картинка без геометрии игнорирует `dir`. Native: `ClientEngine::AnimLoad(name, atlas, dir)` и `ClientEngine::AnimGetScreenShift(animId)`.
- `Item.Dir` — сохраняемое направление `mdir` предметов карты со значением по умолчанию из прототипа. Для скриптов оно только читается: меняется лишь через `Map.AddItem(hex, dir, ...)` и `Game.MoveItem(item, map, hex, dir)` — новые перегрузки. Сообщение `AddItemOnMap` несёт направление.
- Скриптовое API футпринта: `Item.GetFootprintHexes()` (сервер и клиент), `Map.GetItemFootprintHexes(proto, hex, dir)` (сервер и клиент), `Map.GetStaticItemFootprintHexes(staticItem)` (сервер), `Game.GetSpriteAngles(picMap)` и `Game.ResolveSpriteAngle(picMap, dir)` (все стороны) и серверные перегрузки `Game.GetDistance` для существа и `StaticItem` в обоих порядках. Native `GeometryHelper::GetDistanceToHexes` возвращает дистанцию до ближайшего гекса набора.
- Серверный `Item.GetFootprintHexes()` отдаёт футпринт и статического предмета, в том числе предмета из `Game.GetStaticItemsForProtoMap` без живой карты, потому что загрузка статической карты назначает футпринт до регистрации предмета. В Managed C# `StaticItem` наследует метод от `AbstractItem`: нового метода нет и скрипты менять не нужно; у `StaticItem` в AngelScript методов нет, он читает футпринт через `Map.GetStaticItemFootprintHexes`. Изменилось только описание метода.
- `Game.GetContactHexes(a, b, aHex, bHex)` для тех же пар аргументов, что у `GetDistance`, на сервере и клиенте. Метод возвращает значение `GetDistance` и два гекса, между которыми оно измерено: гекс футпринта или гекс тела существа, ближайший к другой стороне, либо один общий гекс при пересечении сущностей. `GetDistance` считается по тем же контактам. Опираются на него native `GeometryHelper::FindNearestHexes` и `GeometryHelper::GetBodyContactHex`.
- Native `ItemFootprint` разрешает футпринт предмета для сервера, клиента и загрузки статических карт. `ResourceManager::LoadSprite(path, atlas, dir)` загружает один угол спрайта с геометрией.
- Полосовая отрисовка стоящих предметов с геометрией спрайта. `ItemFootprint::GetStrips(metadata, picMap, hex, dir, mapSize)` возвращает по одному `ItemStrip {Hex, Left, Right}` на каждую выпеченную полосу (ничего без геометрии или для угла с одной полосой), `ItemHexView::GetStrips(hex)` применяет его только к стоящим предметам с пригодным для региона спрайтом (не к тайлам, крышам, предметам с `DrawFlatten`, моделям и direct-draw спрайтам; правило тайлов и плоских предметов — `ItemFootprint::IsCutIntoStrips`), а `MapView::DrawHexItem` создаёт по одному отсечённому map sprite на полосу на экранной позиции исходного поля; сортировка, свет и прозрачное «яйцо» работают по собственному гексу полосы. `MapSprite::SetClipX`, `GetClipX`, `GetClipMapX` и `ResetClipX` хранят диапазон `[left, right)` пикселей карты от центра гекса. `SpriteManager::DrawSprites` рисует его одним квадом региона текущего кадра через новую перегрузку `AtlasSprite::FillRegionData` с цветами левого и правого краёв, `AtlasSprite::FindAtlasFrame` разрешает спрайт-лист в его текущий атласный кадр, `AtlasSprite::FindRegionDrawable` добавляет решение по `IsRegionDrawable`, которым пользуются путь отсечения карты и полосы, модели, direct-draw спрайты и другие спрайты, непригодные для региона (`AtlasSprite::IsRegionDrawable`), не получают полос и игнорируют диапазон, а `MapView::GetItemAtScreen` отбрасывает пиксели вне диапазона. `SpriteGeometryHelper::GetWalkOrder` стал публичным.
- Поворот предметов с геометрией спрайта в Mapper. `R` и `Shift+R` и кнопка Rotate в Controls переводят выбранные предметы на следующий или предыдущий выпеченный угол одной записью отмены, которая воспроизводит ровно повёрнутые предметы, а в режиме размещения выбирают `Dir` размещаемого предмета (`MapperEngine::RotateSelectedItems`, `CanRotateItems`, `PlaceItemDir`).
- Слои геометрии спрайтов в Mapper. `SpriteGeometryOverlay` строит слои бокса, футпринта (проценты покрытия; занятые, задетые гексы и гексы за пределами карты), полос и разнесённых полос (`SpriteGeometryLayer`); они включаются в меню View и в Controls и рисуются между картой и интерфейсом; их подписи ImGui рисуются поверх скриптового интерфейса. Inspector показывает выпеченные, заданный и действующий углы, источник футпринта и сдвиг, предупреждает о ручном футпринте `MultihexLines` (подпись `Manual MultihexLines`) и о спрайте, выходящем за проекцию бокса более чем на 25% (одна строка консоли для одного выбранного предмета, одна сводка для группового выбора, если предупреждения есть больше чем у одного предмета, включая `Game.SelectEntities`; сводка печатается, когда заканчивается внешняя пачка), а палитра показывает каждый угол активного прототипа. Вместе сделанные выборы образуют пачку (`MapperEngine::BeginSelectionBatch`, `EndSelectionBatch`; пачки вкладываются). `RunSelectionBatch(body)` выполняет тело как одну пачку и при успехе завершает её явно, поэтому ошибки распространяются, а упавшее тело не оставляет ожидающего состояния. `SpriteGeometryOverlay::BuildAngle` строит те же слои для угла прототипа без карты.
- Переиспользуемый API геометрии спрайтов для инструментов. `SpriteGeometryOverlay` живёт в клиентской библиотеке (`Source/Client/SpriteGeometryOverlay.*`), поэтому Mapper и GeometryViewer пользуются одной реализацией. `BuildPicture(metadata, picture, angleIndex, boxOverride, coverageOverride, layers)` строит слои угла картинки без предмета и без карты, а переопределение пересчитывает угол алгоритмом бейкера (`SpriteGeometryHelper::ComputeAngle` для бокса и процента `Baking.FootprintCoverage`); `ResolvePicture` возвращает всю `SpriteGeometry` картинки с каждым углом, пересчитанным так же. `BuildProto` добавляет ручной футпринт `MultihexLines` прототипа и правило полос для тайла и плоского предмета (`ItemFootprint::IsCutIntoStrips`); `GetProtoWarnings`, `GetProtoInfoRows` и `GetProtoSpriteOffset` описывают прототип с его `Offset` и сдвигом угла, а строки сведений добавляют строки `Offset` и `Strips`. `EngineMetadata::GetSpriteGeometries` перечисляет зарегистрированные геометрии, отсортированные по имени картинки. `ItemFootprint::GetAngleStrips(picMap, angle, hex, mapSize)` возвращает полосы явного угла, и `GetStrips` теперь передаёт ему выпеченный угол. `SpriteGeometryHelper::GetBoxError(box)` — единое правило допустимости `GeometryBox`: им пользуются парсер fofrm, переопределения наложения и примерка, а `SpriteGeometryHelper::NormalizeBoxYaw` приводит yaw в диапазон. Недопустимое переопределение выбрасывается из `BuildPicture` и `ResolvePicture` и не доходит до бейкера.
- GeometryViewer — программа и окно Mapper, показывающие геометрию спрайта картинки или прототипа предмета. Он перечисляет картинки с `GeometryBox` и прототипы, `PicMap` которых его имеет, рисует слои бокса, футпринта с покрытием, полос и разнесённых полос на сетке гексов с масштабом, перемещением и переключением углов, вписывает показанную геометрию в вид при выборе и по `Reset view`, показывает покрытие гекса по щелчку, а для прототипа применяет его `Dir`, `Offset`, ручной футпринт `MultihexLines` и правило полос и показывает предупреждения, которые вызывает игра. Режим примерки пересчитывает каждый угол для другого `Width`, `Depth`, `Height`, `Yaw` и порога покрытия, показывает разницу футпринта с запечённым (действующий футпринт прототипа с ручным футпринтом `MultihexLines`, поэтому такой прототип разницы не даёт), печатает строку `GeometryBox =` для fofrm и копирует её, а также возвращает запечённые значения; файлы он не пишет. Автономная цель `<DevName>_GeometryViewer` создаётся с `FO_BUILD_MAPPER` рядом с остальными viewer, пишет в `Binaries/GeometryViewer-<platform>/` и имеет цель пакета `GeometryViewer` (`NoRes`, Windows и Linux). Mapper владеет `GeometryViewer`, показывает его в `Windows -> Geometry viewer` и передаёт выбор кнопкой **Open in Geometry Viewer** для активного прототипа палитры с направлением размещения и для выбранного предмета с его `Dir` (предмет со своим `PicMap` сохраняет правила прототипа). Слои, масштаб, вкладка, ширина списка и последний выбор сохраняются в хранилище настроек `GeometryViewer`. Его описывают руководство по просмотру анимации и частиц, руководства по Mapper и руководство по формату изображений.
- Фигура GeometryViewer. На гекс сетки viewer можно поставить настоящего криттера, чтобы увидеть, как он перекрывается со спрайтом предмета в игре: показывается только порядок отрисовки, без прозрачного «яйца». Прототип криттера выбирается из списка с фильтром и показывается так, как его показывает Animation Viewer (`CritterPreviewSprite::LoadIdle`: слои модели из `Render.ModelLayerProperties`, пара покоя `Animation.PreviewStateAnim`/`PreviewActionAnim`, смещение спрайта), а криттер без арта заменяется силуэтом. Фигура смотрит в одну из шести сторон и берётся по проверке попадания её нарисованного спрайта обычным нажатием левой кнопки (силуэт, по его форме; без `Ctrl`), а пока кнопка зажата, идёт за мышью. Как у криттера, у неё есть пиксельное смещение внутри гекса: перетаскивание сначала меняет смещение, а за границей гекса (16 пикселей в ширину, 8 вверх или вниз) фигура переходит в соседний гекс, и смещение сохраняет остаток по `GeometryHelper::NormalizeHexOffset`. Кнопки `Move` и клавиши `Q E A D Z C` двигают её по гексам в центр гекса (`Shift` поворачивает). Гекс фигуры внутри действующего футпринта предмета, где криттер стоять не может, обводится красным и перечёркивается. Пока фигура показана, viewer рисует полосы предмета и фигуру, отсортированные ключом клиента `MapSpriteList::MakeDrawOrderPos` (`GeometryViewer::BuildDrawOrder`; новый `MapSpriteList::GetItemDrawOrder` даёт слот порядка отрисовки предмета, им пользуется и `MapView`), поэтому тайлы и плоские предметы остаются под криттером. Видимость, криттер, направление, гекс и смещение (`FigureOffsetX`, `FigureOffsetY`, при загрузке нормализуются) сохраняются в хранилище настроек `GeometryViewer`. Конструктор `GeometryViewer` принимает `CritterFramesCache`; `CritterPreviewSprite::GetModelLayers` — единственное место чтения `Render.ModelLayerProperties`.
- `SettingsStorage` ведёт отдельное хранилище `<name>.Tests`, пока выполняются модульные тесты (`IsTestingInProgress`), поэтому ни один модульный тест viewer, Mapper или самого хранилища не читает и не перезаписывает то, что сохранили инструменты разработчика.
- Документация: [выбор способа построения предметов карты](../explanation/content-pipeline/choosing-item-presentation.md) сравнивает два поддерживаемых способа построить предмет карты, без геометрии спрайта и с ней, по осям картинки и стороны, футпринта, сортировки и перекрытия, дистанции и взаимодействия, поддержки в Mapper и вьюверах, цены авторинга и перехода между способами. Руководство по [формату прототипов](../how-to/content/prototype-format.md#свойства-представления-предмета) теперь описывает свойства предмета `PicMap`, `Offset`, `Dir`, `MultihexLines` с кодированием значения, `MultihexMesh`, `DrawFlatten` и нарисованные копии футпринта, а также как собрать многосторонний предмет без геометрии. Руководства по изображениям, рендерингу, картам, Mapper и вьюверам называют ручной футпринт ручным футпринтом `MultihexLines` и описывают картинку без геометрии как полноценный способ; Mapper и GeometryViewer показывают такой футпринт строкой `Footprint source`: `Manual MultihexLines`, а их предупреждение называет его ручным футпринтом `MultihexLines`.

### Изменено

- Футпринт предмета карты — начальный гекс, развёрнутые от него линии и гексы `MultihexMesh` с теми же линиями. Линии берутся из `MultihexLines` предмета, если он непуст, иначе из угла геометрии спрайта, ближайшего к `Dir`. Гексы за краем карты пропускаются. Движок ставит предмет на любой допустимый гекс и больше не судит о размещении.
- Поворот предмета — перестановка: `Game.MoveItem` с другим `dir` на тот же или другой гекс убирает предмет и добавляет его снова с обычными событиями ухода и появления. Футпринт регистрируется заново при смене `PicMap` или `MultihexLines` на сервере и при смене `PicMap` на клиенте; сервер пропускает это, пока карта уничтожается.
- `GetDistance` с предметом меряет от ближайшего гекса футпринта, а не от начального гекса, — намеренное изменение смысла при неизменных сигнатурах. Радиус multihex существа по-прежнему вычитается.
- Клиент декодирует и загружает только направление разрешённого угла, кэширует спрайты по пути, атласу и направлению и добавляет экранный сдвиг угла только к отрисовываемому offset.
- `ImageImport::FrameCollection::Dirs` теперь вектор с флагом, отмечающим дескрипторы DirAngle, поэтому коллекция вмещает до 255 направлений. `ResourceManager` получает `EngineMetadata`, а `MapView::AddReceivedItem`, `ItemManager::CreateItemOnHex`, `ItemManager::MoveItem` и `Map::AddItem` принимают направление.
- Маркер совместимости — `0 0 96`: формат `AddItemOnMap` и новое свойство `Item.Dir` меняют сетевой контракт и metadata.
- Одинаковые соприкасающиеся триггеры карты, которые действуют как один триггер, при сравнении данных теперь игнорируют и `Dir`: направление — часть размещения, как `Hex` и `MultihexMesh`. Два одинаковых триггера с разным направлением объединяются, а соприкосновение проверяется по их футпринтам.
- `HexView::GetVisibleMapSpriteAtHex` и `IsMapSpriteVisibleAtHex` возвращают полосу предмета, нарисованного полосами, на гексе этой полосы, поэтому `Map.GetVisibleItemOnHex` и `Item.GetSpriteMapAnchor` принимают такие гексы. При ручном футпринте `MultihexLines` полосы по-прежнему следуют линиям бокса, а футпринт поля следует ему, поэтому `GetVisibleItemOnHex` возвращает null на гексе полосы вне этого футпринта, а `GetSpriteMapAnchor` его всё же принимает. Предметы без геометрии, тайлы, крыши и плоские предметы рисуются как раньше.
- Mapper обновляет анимацию предмета и заново регистрирует футпринт после правки `Dir` или `PicMap`. Слияние, разбиение и сканирование слияния мультигексов читают линии футпринта по `Dir` предмета через `ItemFootprint::GetLines`, а предметы с разным `Dir` никогда не сливаются. Предпросмотр палитры кэшируется по картинке и углу, а `MapperEngine::GetPreviewSprite`, `CreateItem` и `ApplyEntityPropertyText` получили направление и аргументы соседей, нужные новым инструментам.
- Поворот в Mapper (`R`, `Shift+R`, кнопка Rotate) пропускает тайлы, как и режим размещения, потому что движок не может разместить тайл под углом. Щелчок по полосе предмета выбирает предмет на его собственном гексе и никогда не отделяет часть меша на гексе полосы.
- Руководство по рендерингу описывает стоящий ключ сортировки `MapSpriteList::MakeDrawOrderPos` как `[group 6][row 24][layer 4][sub-layer 8][hex X 22]`, что и строит код.
- `ImageBaker` и `SpriteGeometryBaker` регистрируют индекс `SpriteInfo/<PackName>.foinfo` и `SpriteGeometry/<PackName>.foinfo` пака без подходящих исходников со временем записи `NO_SOURCES_INPUT_WRITE_TIME` (`1`) вместо `0`. `BakerDataSource` считает `0` недоступным временем записи, поэтому открытие такого пустого индекса, например пака Embedded без единой картинки, падало с `Baked output file write time is not available` и останавливало Mapper и остальные инструменты, читающие выпеченные ресурсы по требованию. Пустой индекс по-прежнему публикуется и выпекается один раз, а существующий остаётся актуальным. `SpriteGeometryBaker` также больше не читает прежний индекс через общие выпеченные файлы при выпечке по требованию: это чтение разрешало тот самый индекс, который выпекался, и рекурсия доходила до переполнения стека, когда выход отсутствовал или устарел. Прежний индекс сравнивается только из выхода пака при полной выпечке. Изменений в проектах не требуется.
- Animation Viewer читает `Render.ModelLayerProperties` через `CritterPreviewSprite::GetModelLayers`. Он передаёт модели полный набор слоёв (раньше передавалось ровно столько значений, сколько требовал наибольший индекс, и модель читала за концом набора), а индекс вне слоёв модели записывается в журнал и пропускается. Проект с корректным сопоставлением разницы не увидит.

### Удалено

- `Map.CheckPlaceForItem` в обеих перегрузках, `(mpos, hstring)` и `(mpos, ProtoItem)`, и native `Map::IsValidPlaceForItem`.

### Миграция

- `Map.CheckPlaceForItem` удалён из серверного скриптового API обоих backend в обеих перегрузках, `(mpos hex, hstring pid)` и `(mpos hex, ProtoItem proto)`. Ищите использования в скриптах по `CheckPlaceForItem`. Диагностика компиляции — обычная ошибка отсутствующего члена каждого backend: AngelScript сообщает `No matching signatures to 'Map::CheckPlaceForItem(...)'` с типами аргументов вызова, Managed C# — `CS1061` (`'Map' does not contain a definition for 'CheckPlaceForItem'`). Native-код, вызывающий `Map::IsValidPlaceForItem`, не компилируется. Удалённая проверка возвращала `true`, когда выполнялось `IsHexMovable(hex)` и на клетках `MultihexLines` прототипа, пройденных от `hex` (сам начальный гекс и клетки за краем карты исключены), не стояло существ любого типа поиска; она не учитывала `MultihexMesh`, геометрию спрайта и направление. Перегрузка с `hstring` бросала исключение для неизвестного id прототипа, как `Game.GetProtoItem(pid)`. Преобразуйте каждый вызов в три шага. Сначала для перегрузки с `hstring` получите `ProtoItem proto = Game.GetProtoItem(pid)`; перегрузке с `ProtoItem` разрешение не нужно. Затем передайте направление, в котором предмет будет стоять, обычно собственный `proto.Dir` прототипа. Затем замените проверку. До: `map.CheckPlaceForItem(hex, pid)`. После, эквивалентно удалённой проверке для прототипа без `MultihexMesh` и без геометрии спрайта, где футпринт за пределами начального гекса — ровно его клетки линий, в AngelScript: `mpos[] fp = map.GetItemFootprintHexes(proto, hex, proto.Dir); bool ok = map.IsHexMovable(fp[0]); for (uint i = 1; ok && i < fp.length(); i++) { ok = map.GetCrittersOnHex(fp[i], CritterFindType::Any).length() == 0; }`, а в Managed C#: `List<mpos> fp = map.GetItemFootprintHexes(proto, hex, proto.Dir); bool ok = map.IsHexMovable(fp[0]); for (int i = 1; ok && i < fp.Count; i++) { ok = map.GetCrittersOnHex(fp[i], CritterFindType.Any).Count == 0; }`. Для прототипа с mesh или геометрией клетки за начальным гексом включают и их, поэтому тот же код строже — это новый футпринт. Отдельный более строгий вариант, не эквивалентный старой проверке, дополнительно требует `map.IsHexMovable(fp[i])` для каждого гекса футпринта. Native-код использует `ItemFootprint::GetHexes(*engine, *proto, hex, dir, map->GetSize())` с теми же проверками. Удаление проверки не меняет сохранённые данные.
- `Map.AddItem(hex, dir, protoId)`, `Map.AddItem(hex, dir, proto)` и `Game.MoveItem(item, map, hex, dir)` — новые перегрузки, существующие вызовы сохраняют смысл. `Map.AddItem` без `dir` использует `Dir` прототипа (перегрузки с картой свойств — `Dir` итоговых свойств), а `Game.MoveItem(item, map, hex)` сохраняет текущий `Dir` предмета. Передавайте направление, когда от него зависит футпринт, и поворачивайте через `Game.MoveItem(item, map, sameHex, newDir)`. Native-вызовы `Map::AddItem`, `ItemManager::CreateItemOnHex` и `ItemManager::MoveItem` добавляют аргумент `mdir`, а `MapView::AddReceivedItem` принимает `dir` после `hex`; компилятор отклоняет каждый старый вызов.
- `GetDistance` с предметом теперь меряет от ближайшего гекса футпринта. Сигнатуры не меняются, поэтому ни ошибка компиляции, бейка или загрузки не укажет на затронутый код; это намеренное изменение смысла существующих вызовов. Результаты существующих вызовов меняются для каждого предмета с `MultihexLines`, `MultihexMesh` или выпеченной геометрией спрайта: существо у края широкого предмета теперь близко там, где дистанция до начального гекса была большой. У предмета без всего этого в футпринте только начальный гекс, поэтому его результаты не меняются. Затронуты перегрузки предмет—предмет, существо—предмет, предмет—существо, гекс—предмет и предмет—гекс в `Game.GetDistance` и клиентских аналогах; радиус multihex существа по-прежнему вычитается. Найдите затронутые вызовы поиском по скриптам `GetDistance(` и оставьте те, где аргумент — `Item` или `StaticItem`; затем выясните, у каких прототипов и предметов карт непустой `MultihexLines` или `MultihexMesh` либо у `PicMap` есть `GeometryBox`. Пересмотрите проверки досягаемости, дальности, взаимодействия и ИИ, использующие эти результаты. Сохранённые данные не меняются.
- `Item.Dir` — новое сохраняемое свойство `Common` со значением по умолчанию из прототипа. Сохранённые предметы без него загружаются со значением по умолчанию, поэтому конвертация данных и операции `MigrationRule` сверх центрального маркера не нужны. Перегенерируйте скриптовые bindings и metadata и пересоберите все роли.
- `Item.Dir` получает ординал `19` сгенерированного enum `ItemProperty`, поэтому каждое значение `ItemProperty`, начиная с прежнего `19`, растёт на единицу (например, `AlwaysHideSprite` с `26` до `27`, `TriggerScript` с `37` до `38`). Ссылайтесь на свойства предметов по сгенерированным именам. Найдите в скриптах, инструментах и авторском контенте сырые числовые значения `ItemProperty`, например приведения из целых или числа в пользовательских таблицах, и замените каждое именем enum. Выпеченные прототипы и карты пересобирает полный перебейк; маркер совместимости разделяет старые бинарники и ресурсы.
- fofrm `GeometryBox` и `[DirAngle N]` аддитивны, дескрипторы без них выпекаются как прежде. Бейк завершается ошибкой с именем дескриптора для: некорректного `GeometryBox` или секции `DirAngle`, дескриптора, смешивающего углы с секциями `HexDir`/`SquareDir`, корневыми кадрами или `Source`, корневых `FrameDurations` или `FrameIndices` рядом с углами и `Source`, `Frame` или `Frames`, разрешающихся в дескриптор с DirAngle. Добавляйте `GeometryBox` и секции `[DirAngle N]` только к картинкам, которые вы решили строить с геометрией, и ссылайтесь на отдельные изображения вместо дескриптора с DirAngle; картинка, построенная без геометрии, изменений не требует.
- fofrm `GeometryBox` принимает необязательное четвёртое число — yaw. Дескрипторы без него сохраняют смысл и выпекают прежний индекс, а `GeometryVersion` остаётся `1`. Yaw, не являющийся конечным числом, или пятое число завершают бейк ошибкой `FOFRM GeometryBox requires three positive finite numbers and an optional finite yaw` с именем дескриптора. Индекс `SpriteGeometry` с боксом с yaw содержит четыре числа в строке `GeometryBox`, и читатель, собранный до этого изменения, его отклоняет, поэтому перепечите индекс и поставляйте его вместе с бинарниками, которые его читают. Свойства, сообщения и маркер совместимости не меняются, скрипты и карты не требуют конверсии.
- `Game.LoadMapSprite(hstring, mdir)` — новая перегрузка, а существующие `LoadMapSprite(string)` и `LoadMapSprite(hstring)` сохраняют смысл: они показывают угол, ближайший к 0, и не несут экранного сдвига, поэтому `Map.DrawMapSprite` рисует их дескрипторы ровно как прежде. Переходите на направленную перегрузку там, где скрипт показывает превью картинки с геометрией спрайта, а углы читайте через `Game.GetSpriteAngles`. Кеш освобождённых дескрипторов `ClientEngine` теперь ключуется именем, атласом и индексом угла; тип `_ifaceAnimationsCache` внутренний. Свойства, сообщения, запечённые данные и маркер совместимости не меняются, скрипты не требуют конверсии.
- `.fofrm` с `GeometryBox` и `[DirAngle N]` должен покрываться индексом `SpriteGeometry` на каждой стороне, которая его загружает: сервере, клиенте и Mapper. Добавьте `SpriteGeometry` в список `Bakers` пака ресурсов над теми же входами и поставляйте этот пак на эти стороны. Он может быть отдельным паком от того, что выпекает изображения, как и `ModelInfo`; это не обязан быть тот же пак. Без индекса загрузчик не знает геометрии пути и читает выпеченный спрайт целиком. Дескриптор, у которого число углов не `1` и не `GameSettings::MAP_DIR_COUNT`, тогда падает при загрузке с `Sprite file direction count is unsupported`, а дескриптор ровно с `GameSettings::MAP_DIR_COUNT` углов молча загружается как hex-направления, так что картинка и футпринт неверны без всякой ошибки. Все стороны должны загружать индексы одного бейка. Смена `Baking.FootprintCoverage` перебейкивает индекс. Проект без `GeometryBox` не имеет геометрии, строит предметы без геометрии и сохраняет поведение обычного спрайта.
- `ImageImport::FrameCollection::Dirs` меняется с фиксированного массива из `MAX_DIRS_MINUS_ONE` (`7`) последовательностей на `vector<FrameSequence>`, который стартует пустым, а коллекция получает `bool Angular`, по умолчанию `false`. `Main` остаётся направлением ноль, а `Dirs` содержит направления с первого. Старый код компилируется без изменений, в этом и опасность: индексная запись вроде `collection.Dirs[direction - 1] = ...` или `collection.Dirs[n].Frames.emplace_back(...)` в пустой вектор — неопределённое поведение, а индексное чтение отсутствующего направления выходит за границы. Компилятор ничего не сообщает, поэтому сбой проявится при бейке или как порча памяти. Ищите в собственных загрузчиках и расширениях `FrameCollection`, `.Dirs[` и `.Dirs =`. Загрузчик, заполняющий направления по индексу, вызывает `collection.Dirs.resize(ImageImport::MAX_DIRS_MINUS_ONE)` до первой индексной записи, как встроенные загрузчики FRM, ART, SPR и FOFRM, либо `resize(count - 1)` для другого числа направлений. Обход диапазоном и `Dirs.size()` работают как прежде. Хвостовые пустые последовательности допустимы, а разрыв перед заполненным направлением завершает бейк ошибкой `Image collection contains a direction gap`. Предел — 254 дополнительных направления, 255 вместе с `Main`; его проверяет `ImageImport::GetDirectionCount` с `Image collection exceeds the direction limit`. `Angular` отмечает коллекцию, собранную из секций `[DirAngle N]`. Только тогда число направлений может отличаться от `1` и `GameSettings::MAP_DIR_COUNT`; все остальные загрузчики оставляют `false`, поэтому другое число падает с `Image collection direction count is unsupported`. FOFRM `Source`, `Frame` или `Frames`, разрешающиеся в `Angular`-коллекцию, отклоняются. Перекомпилируйте собственные загрузчики с выбранными заголовками и прогоните каждый на многонаправленном входе в тестах бейка: только прогон выявит пропущенный `resize`. `ResourceManager` получает `EngineMetadata` (или `nullptr`, когда его нет) и может вызывать `LoadSprite(path, atlas, dir)`. Сохранённые данные не меняются.
- Маркер совместимости растёт с `0 0 94` до `0 0 96`. Пересоберите все native-роли, перегенерируйте скриптовые metadata и принудительно перебейте ресурсы целиком; не смешивайте клиент, сервер и выпеченные ресурсы по разные стороны границы. Откатывайте совпадающие бинарники и ресурсы вместе. Сообщение `AddItemOnMap` получило направление, поэтому клиент и сервер по разные стороны границы не общаются. Контейнер спрайтов сохраняет layout и версию `4` предыдущего шага; у нового индекса своя `GeometryVersion`, сейчас `1`.
- Приёмка. Старое использование падает до игры: скрипты с `Map.CheckPlaceForItem` не компилируются, а некорректные дескрипторы не выпекаются. Нетронутое использование сохраняет результаты: предметы без геометрии сохраняют футпринт и дистанции. Новое использование покрыто целевыми тестами baker, индекса, разрешения футпринта, поворота как перестановки, дистанций и загрузки одного угла, а также полным набором native-тестов.
- GeometryViewer, общий API `SpriteGeometryOverlay` (`BuildPicture`, `ResolvePicture`, `BuildProto`, `GetProtoWarnings`, `GetProtoInfoRows`, `EngineMetadata::GetSpriteGeometries`, `ItemFootprint::GetAngleStrips`, `SpriteGeometryHelper::GetBoxError`) и тестовое хранилище `SettingsStorage` аддитивны и не требуют миграции проекта. `SpriteGeometryOverlay` добавлен в этом же шаге под именем `MapperGeometryOverlay` до любого опубликованного релиза, поэтому ни одно опубликованное имя не меняется и переименовывать нечего. Свойства, сообщения, сериализованные и запечённые данные и маркер совместимости не меняются. Проект, собираемый с `FO_BUILD_MAPPER`, теперь собирает и `<DevName>_GeometryViewer`, а в интерфейсе пакетов появляется ещё одна необязательная цель `GeometryViewer`; существующие вызовы `DefinePackage` сохраняют смысл. Native test rigs, которые читают имя `SettingsStorage` во время прогона тестов, теперь видят пустое хранилище `<name>.Tests`, а не собственные настройки разработчика; тест, зависевший от сохранённого значения разработчика, должен сохранять его сам.
- Полосовая отрисовка и инструменты Mapper меняют только представление. Свойства, сообщения, сериализованные форматы и выпеченные данные не меняются, кроме индекса `SpriteGeometry`, названного выше; маркер совместимости остаётся `0 0 96`, а скриптам и картам преобразование не нужно. Native-код, вызывающий `MapperEngine::GetPreviewSprite(fname)`, не компилируется, пока не передаст направление (`mdir {}` для картинки без геометрии); `AtlasSprite::FillRegionData` получает дополнительную перегрузку с цветами левого и правого краёв без значений по умолчанию, так что существующие вызовы не меняются, а новые параметры `CreateItem` и `ApplyEntityPropertyText` имеют значения по умолчанию. Найдите вызовы `GetPreviewSprite(` в расширениях Mapper; для вызова с одним аргументом компилятор сообщает `error C2660` (MSVC), `too few arguments to function call, expected 2, have 1` (Clang) или `no matching function for call to 'MapperEngine::GetPreviewSprite(...)'` (GCC), а исправление — передать `proto->GetDir()` (или предпросматриваемое направление) вторым аргументом. Ключ `MapperEngine::PreviewSprites` меняется с `hstring` на `pair<hstring, int32_t>`, то есть картинка и индекс угла направления, поэтому native-код, читающий или заполняющий кэш, должен строить такой ключ. Приёмка: предметы без геометрии рисуются как раньше, а предмет с геометрией рисует ту же картинку полосами, чьи стыки не дают ни зазора, ни нахлёста.
- Только документация: новое руководство и дополнения формата прототипов не меняют ни свойства, ни сообщения, ни сериализованные и запечённые данные, ни API, ни маркер совместимости, поэтому изменений проекта не требуется. Ни один способ построить предмет карты не обязателен: игра сохраняет способ, который использует для каждого семейства предметов.

## 2026.1.198-dev - 2026-12-06

### Исправлено

- Обработчики смены языка и неразрешённого хеша на сервере в `Server.cpp` получали guard выходного буфера из фабрик `WriteBuf()` и `WriteMsg()` в `auto`-локальных переменных с фигурными скобками; Clang сообщает об этом как об освобождении незахваченной блокировки под `-Werror,-Wthread-safety-analysis`, и все сборки Linux с Clang 20 останавливались на `ServerLib`. Теперь они создают `ServerConnection::OutBufAccessor` напрямую, как остальные отправители и существующая заметка о миграции.
- Четырнадцать проверок юнит-тестов бейкера падали в сборке покрытия. `Test_BakerSetup.cpp` создавал `nlohmann::json report` через фигурные скобки из значения `nlohmann::json`, что даёт массив из одного элемента, поэтому каждый `report.at(...)` выбрасывал исключение. `Test_ProtoBaker.cpp` передавал `ProtoBaker` метаданные только одной стороны, хотя фильтр секций сторон читает все три, а новый тест фиксированного типа не имел байткода скрипта, который требует серверная выпечка AngelScript. Теперь тесты присваивают отчёт `nlohmann::json`, инициализированному по умолчанию, добавляют метаданные всех трёх сторон и тривиальный серверный скрипт.
- Списки атрибутов в `engine-contract-analyzers.md`, `style-and-refactoring.md` и `managed-csharp.md` (английском и русском) всё ещё называли удалённый атрибут `AnimCallback`.

### Миграция

- Меняются документация, два файла юнит-тестов и два внутренних вызова в `Server.cpp`; API, форматы и ресурсы Engine остаются прежними, проекту миграция не нужна.

## 2026.1.197-dev - 2026-12-06

### Добавлено

- Клиентские методы `Game.PlaySoundLoop`, `Game.StopSound` и `Game.IsMusicPlaying` управляют непрерывными звуковыми эффектами и сообщают состояние воспроизведения музыки. См. [Аудио](../how-to/content/audio.md#воспроизведение-эффектов).

### Исправлено

- Непрерывный повтор заполняет текущий буфер микшера и воспроизводит поток Vorbis с первого кадра PCM.
- В FOnline Fat буквы `Ё` и `ё` есть в контурах TrueType и в растровом наборе родного размера. Оба глифа сохраняют ширину шага исходных букв.
- Старый адрес руководства по анимации моделей ведёт к разделу о событиях в клипах. Тесты документации учитывают текущие атрибуты AngelScript и полный набор переводов генерируемых описаний.

### Миграция

- Существующие вызовы, форматы ресурсов и сохранённые данные работают с прежними входами. Пересоберите клиент и запеките скрипты, чтобы подключить новые методы звука. Запускайте непрерывный эффект через `Game.PlaySoundLoop` и сохраняйте его дескриптор для `Game.UpdateSound` или `Game.StopSound`. Метод `Game.IsMusicPlaying` проверяет состояние музыкальной дорожки. Для однократного воспроизведения музыки оставьте нулевой интервал, а для паузы между повторами используйте значение больше одной миллисекунды.
- Запеките и распространите ресурсы, чтобы обновлённый FOnline Fat был доступен по прежнему пути.

## 2026.1.196-dev - 2026-12-06

### Добавлено

- `Baking.ExcludeContent` выбирает контент профиля с точностью до файла. Каждая запись — resource glob, который сопоставляется с путём входного файла относительно конфига, объявившего его pack; совпавший файл не доходит ни до одного baker, и ни одна сторона не получает его outputs. Запись, не совпавшая ни с одним входом, проваливает bake, а после bakers `MasterBaker` падает с `Included content references content the profile excludes`, если строка запечённого server proto или map pack называет исключённый прототип или файл. Поставочная sub-config теперь может оставить тестовый и авторский контент вне поставки, не перенося его в отдельный входной каталог. Bake записывает итоговые входы packs и исключения в `Resources.content-selection` и пересобирает всё с причиной `content_selection_changed`, если следующий запуск выбирает иначе.
- `ManagedScript.ClientDebugSymbols` (по умолчанию `True`). `False` собирает клиентскую assembly скриптов с отдельным portable PDB, который не попадает ни в один resource pack, и в поставляемом клиенте не остаётся путей к исходникам, имён локальных переменных и номеров строк; Server и Mapper сохраняют встроенный PDB. Bake пишет этот PDB и копию assembly в `Assemblies/ClientSymbols-server/` для offline-символизации.
- `ManagedScript.DefineConstants` перечисляет символы условной компиляции, которые каждая цель скриптов определяет помимо `TRACE` и символа своей роли. Поставочный sub-config может очистить символ, охраняющий инструменты разработки, и тогда этот код не попадёт в assemblies Server, Client и Mapper. Запись, которая не является идентификатором C# или повторяет `TRACE`, `SERVER`, `CLIENT` или `MAPPER`, проваливает bake; managed host этих символов не получает.
- Stack trace сборки без символов остаётся разрешимым offline. Нативный кадр без символов выглядит как `<module>+0x<offset>`, managed-кадр сборки без отладочной информации — как `<assembly>!0x<token>+IL_0x<offset>`, а таблица `Modules:` после trace перечисляет каждый такой модуль один раз с его CodeView GUID и age, GNU build id или MVID. `stack_trace::has_own_symbols()` сообщает, разрешает ли запущенный binary собственный код; без символов message box ошибки показывает только сообщение, а журнал и exception callback сохраняют trace.
- `BuildTools/symbolize_stack.py` разрешает такой отчёт по каталогам binaries, PDB и assemblies той же сборки и выводит кадры с функцией, файлом и строкой: нативные — через `llvm-symbolizer`, включая встроенные вызовы, managed — из portable PDB сборки с указанным MVID.
- Server packages хранят client symbols в `ClientSymbols/`. `ClientSymbols/<entry>/` содержит unstripped binaries и PDB каждой client build entry, которую пакет размещает, а `ClientSymbols/Managed/` — клиентскую assembly и её PDB из `Assemblies/ClientSymbols-server/`. Этот каталог никто не загружает и никакой update channel не раздаёт.
- `Baking.ServerTextCollections` перечисляет коллекции текстов, которые запекаются только для сервера, например реплики диалогов и сюжетный текст, до которого игрок ещё не дошёл. Перечисленная коллекция записывается как `<ResourcePack>.<TextPack>.<Language>.fotxt-bin-server`, и этот файл не попадает ни в один пакет клиента или маппера. Сервер отправляет клиенту каждую запись прямо перед первым сообщением, аргументы удалённого вызова, синхронизируемые свойства или обновления свойств которого несут её `TextPackKey`, на языке, который сообщил клиент, и один раз за соединение. Клиент читает доставленные записи обычными `Game.GetText`, `GetTextCount` и `IsTextPresent` и вызывает `OnServerTextsReplaced`, когда смена языка заново прислала их. Клиент сообщает язык, на котором закончился кадр, а соединению доступно десять смен в минуту; запрос сверх них ждёт следующей минуты, а не разрывает соединение. Обмен несут `NetMessage::SendLanguage`, `NetMessage::TextList` и `NetTextDelivery`; бейкеры текстов называют выходы через `BakingContext::GetTextOutputName`, а `TextPack::LoadFromResources` принимает загружаемое расширение, по умолчанию `TEXT_PACK_EXT`. Изменение списка пересобирает все ресурсы, как изменение `Baking.ExcludeContent`. См. [серверные коллекции текстов](../how-to/content/text-and-localization.md#серверные-коллекции-текстов).

### Изменено

- `FixedType`, объявленный для одной стороны, держит свои строки на этой стороне. `ProtoBaker` пропускает его секции в pack других сторон, а `ProtoTextBaker` — когда сервер не объявляет тип; секция типа, который не объявляет ни одна сторона, по-прежнему приводит к `Invalid proto section name`. `MetadataBaker` записывает свойство или поле `RefType` объявляющей стороны, ссылающееся на такой тип, в metadata других сторон как `hstring`, поэтому имя типа до них не доходит; свойство `Common` с типом side-only `FixedType` приводит к `property type is not declared for the property side`.
- Клиентская assembly скриптов больше не несёт ссылок SourceLink на репозиторий, встроенных неотслеживаемых исходников и ревизии исходников в informational version.
- Client packages и server-staged payloads `PlatformBinaries` не содержат PDB, а `package.py` снимает символы с каждого ELF client binary через `llvm-strip`, `strip` или инструмент из `FO_STRIP`. Executables и runtime DLL сохраняют CodeView record, который называет их PDB без пути build-машины.
- Client updater загружает native-файлы только в binaries mode. Он больше не восстанавливает отсутствующий host PDB при resource sync, а native update ничего не размещает рядом с runtime.
- Символизация на Linux читает только отладочную информацию, поэтому stripped module остаётся `<module>+0x<offset>`, а не получает ближайшее имя из dynamic symbol table; Windows по той же причине отвергает имена DbgHelp из export tables. Linux линкуется с `--build-id`.
- Удалённый вызов Managed C# записывает в подсказку подсистемы `cs` вместо имени исходного файла, поэтому клиентские metadata больше не перечисляют файл скрипта каждого вызова. Объявления AngelScript сохраняют имя файла, нужное их binder.
- Клиентские паки больше не несут серверных строк. `ProtoBaker` пишет в клиентский pack только строки значений свойств клиентской стороны, а `MapBaker` не включает в `fomap-bin-client` строки существ, динамических предметов, server-only значений и скрытых статических предметов. Остальные строки доставляет сервер: `OutboundHashCollector` находит hash в синхронизируемых свойствах сущностей, обновлениях свойств и аргументах исходящих удалённых вызовов, а `NetOutBuffer::EndMsg` ставит перед сообщением `NetMessage::HashList` со строками, которых соединение ещё не получало. Каждая строка приходит соединению один раз.
- На `NetMessage::UnresolvedHash` сервер отвечает только для hash, который сообщившее соединение получило или разрешает само, и отправляет эту одну строку только ему. Hash, который сервер не отправлял, записывается в журнал и остаётся без ответа, поэтому клиент больше не может читать строки сервера, сообщая произвольные hash. Коллекция `HashReports`, её рассылка подключённым клиентам и отправка заявленных строк при рукопожатии удалены.
- `OutboundHashCollector` принимает серверные коллекции текстов и заполняет `OutboundRefs` — hash и серверные ключи текстов сообщения: `CollectEntityRefs`, `CollectPropertyRefs` и `CollectRemoteCallRefs` заменяют методы `Collect*Hashes`, а `NoteOutboundRefs` отмечает и то и другое в начатом сообщении.

### Исправлено

- Наблюдатель больше не получает предмет, которого не видит на криттере. `Player::Send_MoveItem` и `Player::Send_Action` передают перемещённый или контекстный предмет, только если для него выполняется `Item::CanSendItem(true)`, поэтому быстрые слоты, гаджеты и становящиеся скрытыми предметы не раскрываются через смену слота и действия. Формат сообщения прежний: флаг предмета просто ложен.

### Миграция

- Добавьте в главный конфиг `Baking.ExcludeContent =`, `Baking.ServerTextCollections =`, `ManagedScript.ClientDebugSymbols = True` и `ManagedScript.DefineConstants =`: config baker сообщает о настройке, которую главный конфиг не инициализирует. Пересоберите ресурсы. Проект теперь может объявлять side-only каталоги `FixedType`, на которые ссылаются свойства только своей стороны. Эти настройки не меняют ни ABI, ни форматы ресурсов.
- Храните каталог `ClientSymbols/` каждого server package, клиенты которого доходят до игроков: их отчёты разрешаются только символами той же сборки. Упаковке Linux и Android клиентов нужен `llvm-strip` или `strip` в `PATH` либо `FO_STRIP`. Чтобы отлаживать упакованный клиент, положите рядом с его binary подходящий PDB из `ClientSymbols/`. Проект, задающий `ManagedScript.ClientDebugSymbols = False`, пересобирает ресурсы; упаковка сама выносит client symbols из всех packs.
- Маркер совместимости увеличен: сервер и клиенты должны быть из одного bake, потому что клиентский pack без серверных строк рассчитывает на их доставку сервером, а клиент сообщает свой язык через `NetMessage::SendLanguage` и читает серверные тексты из `NetMessage::TextList`. Пересоберите ресурсы. Коллекция базы данных `HashReports` больше не читается, её можно удалить. Проект, объявлявший отправляемые сервером литералы скриптов на клиенте только ради разрешения их hash, может оставить или удалить эти объявления.
- Прежде чем перечислить коллекцию в `Baking.ServerTextCollections`, сделайте так, чтобы сервер отправлял каждый её ключ типизированным `TextPackKey`: аргументом удалённого вызова, синхронизируемым свойством или значением внутри них. Ключ, который клиент строит из идентификаторов или читает изнутри строки, текста не находит. Если скрипт хранит доставленные тексты дольше смены языка, получите их заново в `OnServerTextsReplaced`. Нативный код, вызывающий `OutboundHashCollector`, передаёт в конструктор серверные коллекции текстов и пользуется методами `Collect*Refs` вместе с `NoteOutboundRefs`.

## 2026.1.195-dev - 2026-12-05

### Добавлено

- Авторские события клипов анимации. Стек анимации FBX может нести пользовательское строковое свойство `AnimationEvents` с записями `Имя[:Кость]@Секунды`; `ModelSourceLoader` проверяет их (грамматику токенов, время внутри клипа, наличие кости в исходнике), runtime-риг хранит их вместе с клипом, а `ModelAnimationInfo.foinfo` хранит события каждой пары как доли цикла в порядке проигрывания, зеркально для обратной привязки. См. [Анимация моделей](../how-to/content/model-animation.md#авторские-события-клипа).
- Клиентское скриптовое событие `OnCritterAnimationEvent(cr, eventName, boneName)`: отрисованная модель криттера дошла до авторского события клипа. До событий доходит только текущий трек; пока играет movement-слой, событие с костью из `Render.LegBones` приходит от трека передвижения, остальные — от трека тела.
- Общий скриптовый метод `Game.GetModelAnimEventPhases(modelName, state, action, eventName)`: доли цикла, на которых запечённая пара доходит до событий одного имени.

### Изменено

- `Critter.GetBodyAngle` возвращает угол, под которым отрисована модель, с учётом разворота модели, идущей спиной. Раньше он возвращал направление движения вопреки своему описанию.
- Runtime-риг (`LFOZZRIG`) переходит на схему 2: каждый клип несёт список событий после архивов анимации и перестановки суставов. Данные model-info схемы 1 отклоняются и требуют перезапекания.

### Удалено

- `Critter.AddAnimCallback`, скриптовый атрибут `AnimCallback` в обоих бэкендах и нативные `ModelAnimationCallback`/`ModelInstance::AddAnimationCallback`/`SetAnimationCallbacks`/`TakeAnimationCallbacks`/`ClearAnimationCallbacks`. Момент, на который реагирует скрипт, принадлежит клипу: разметьте его событием и подпишитесь на `OnCritterAnimationEvent`. Нативный код, которому нужны события одной модели, использует `ModelInstance::SetAnimationEventCallback`. `IsModelAnimationCallbackReached` заменён на `IsModelAnimationTimeReached`, который принимает время события вместо нормализованной доли.

### Миграция

- Перезапеките все ресурсы моделей: файлы model-info, запечённые до этого изменения, отклоняются проверкой схемы.
- Замените каждый `cr.AddAnimCallback(state, action, normalizedTime, Func)` событием, размеченным в клипе на этом моменте: добавьте `AnimationEvents` в стек анимации FBX (в конвейере Blender — метку Action, которую пишет экспорт), затем подпишитесь на `Game.OnCritterAnimationEvent` и разбирайте событие по имени. Уберите `[AnimCallback]` с бывших колбэков; оставшийся атрибут или вызов не компилируется. Время, заданное на пару state/action, становится временем клипа, который эта пара играет; обратная привязка встречает его на `duration - time` без отдельного значения.
- Код, который использовал `Critter.GetBodyAngle` как направление движения криттера, идущего спиной, должен сам вернуть разворот (`+180`) или брать направление гекса движения; коду, которому нужен угол отрисованного тела, менять ничего не нужно.
- Нативные вызовы удалённых методов колбэков `ModelInstance` переходят на `SetAnimationEventCallback(function<void(hstring, hstring)>)`; колбэк получает имя события и кость вместо замыкания на пару state/action.

## 2026.1.194-dev - 2026-12-05

### Исправлено

- Задание `Check formatting` ступени проверки достижимости UDP останавливалось на `git diff --exit-code`: два условия `return` в `TryParseUdpPacket` были перенесены вручную там, где форматтер держит их в одной строке. Теперь они отформатированы, поведение не меняется.
- `ServerAttachedMasterMovementAuthority` после запроса поворота в покое ждал ровно одно событие направления, но согласование остановки предыдущей остановки запускает то же событие, поэтому счётчик уже был равен одному или двум, и ожидание истекало во всех заданиях юнит-тестов. Теперь поворот ожидается по его действию — мастер принимает запрошенное направление, которого не создаёт ни одно прежнее событие.
- Шаг, добавивший `Client.UpdaterSplashLayout`, оставил пять проверок красными. База exception-safety не покрывала `GetUpdaterSplashRect` и `Updater::DrawSplash` и хранила старые хеши `Updater::Process` и `Updater::Updater`: две новые строки классифицированы как `Strong` и `Basic`, две обновлённые сохраняют свои уровни. В сгенерированных конфигурациях `ContentShowcase`, `MechanicsSandbox`, `MinimalMultiplayer` и `PackagingMatrix` не было нового параметра, они перегенерированы их `generate_config.py`; это же исправляет проверку устаревшей конфигурации в заданиях примеров Windows и Linux, тест матрицы упаковки и тест Mechanics Sandbox. `test_docs_api.py` ожидал на один явный символ контракта и один экспериментальный символ меньше, чем добавляет параметр.

### Миграция

- Меняются одно форматирование нативного кода, юнит-тесты, строки базы аудита и перегенерированные конфигурации примеров; API, форматы и ресурсы Engine остаются прежними, проекту миграция не нужна.

## 2026.1.193-dev - 2026-12-05

### Добавлено

- `Client.UpdaterSplashLayout` задаёт раскладку заставки при старте и в кадрах прогресса. Допустимые значения с учётом регистра: `Fit`, `Stretch`, `Fill` и `Center`.

### Миграция

- В существующих конфигурациях по умолчанию применяется пропорциональный `Fit`. Чтобы заполнить область просмотра с пропорциональным кадрированием, задайте `Client.UpdaterSplashLayout = Fill`. Форматы сохранений и версии протокола апдейтера сохраняются.

## 2026.1.192-dev - 2026-12-05

### Исправлено

- `FO_CI_TOKEN` мог уйти за пределы CI-зеркала и кэша workspace через перенаправление. `BuildTools/buildtools.py` прикреплял bearer-токен обычным заголовком запроса, а стандартный обработчик перенаправлений urllib копирует такие заголовки на каждый адрес перенаправления, поэтому зеркало или кэш, ответившие перенаправлением на upstream или чужой хост, отправляли токен туда. Теперь токен прикрепляется заголовком, который не переносится при перенаправлении, и только когда origin запроса (схема, хост и порт) совпадает с origin `FO_DOWNLOAD_MIRROR` или `FO_WORKSPACE_CACHE`. Сравнение не учитывает регистр букв и учётные данные в адресе и считает опущенный порт по умолчанию явным, поэтому `https://Mirror:443/` и `https://mirror/` — один origin, а другой порт или схема на том же хосте — нет. Обработчик перенаправлений, который используют все загрузки и выгрузки, убирает `Authorization` из перенаправленного запроса и возвращает его, только если перенаправление остаётся в том же origin. `BuildTools/test_buildtools.py` покрывает сравнение origin и оба случая перенаправления, а workflow validate теперь запускает его вместе с регрессиями инструментов упаковки и сборки; раньше CI его не выполнял. Руководства по сборке, непрерывной интеграции и настройке рабочей станции описывают правило точного origin.

### Миграция

- Миграция не требуется. Зеркало или кэш workspace, которые перенаправляют на другой origin и рассчитывали получить там `FO_CI_TOKEN`, должны принимать запросы без него или отдавать содержимое из собственного origin.

## 2026.1.191-dev - 2026-12-04

### Изменено

- Задания `documentation-site` и `documentation-publish` workflow validate закрепляют каждый внешний action на полном SHA commit с точным release tag в inline comment: `actions/checkout` v6.1.0, `ruby/setup-ruby` v1.348.0, `actions/setup-node` v4.4.0, `actions/upload-artifact` v4.6.2, `actions/upload-pages-artifact` v3.0.1 и `actions/deploy-pages` v4.0.5. Перемещённый upstream tag больше не может подменить код, который собирает и публикует сайт документации с правом записи в Pages. `BuildTools/docs_validate.py` отклоняет action в этих заданиях без полного SHA commit или без комментария с tag `vX.Y.Z`, а руководство по публикации сайта описывает, как брать pin из upstream tag.

### Миграция

- Миграция не требуется: изменились только собственный CI workflow Engine, его валидатор документации и руководство по публикации. Закреплённый action обновляется правкой SHA вместе с комментарием tag.

## 2026.1.190-dev - 2026-12-04

### Исправлено

- Linux-сервер не собирался после проверки достижимости UDP: `NetworkServer_UdpSockets::CanCreateSession` нёс `FO_TSA_REQUIRES(_connectionsLocker)` после замыкающего возвращаемого типа, где Clang разрешает аргумент атрибута до того, как видны члены класса, и сообщает `use of undeclared identifier '_connectionsLocker'`. На этом остановились все задания validate, которые собирают сервер, юнит-тесты и санитайзеры. Теперь объявление возвращает `bool` в ведущей позиции, как у `GenerateSessionId`, а определение сохраняет замыкающий тип.
- Базовая линия exception-safety следует изменениям, сдвинувшим тела функций без обновления классификации: слиянию привязки к loopback (8583efc091), коммиту вьюера анимаций (eeb5746707), проверке достижимости UDP (9a543c9d17) и ограничению числа потоков Ogg (574006fa18). Первые два опубликованы коммитом c7065a60bd без ступени версии, и эта ступень их записывает. Конструктор отладчика сохраняет `Basic` с прежней причиной: к loopback переехал только литерал резерва. Пять изменённых функций вьюера анимаций сохраняют уровни и причины, а новый `MakeAnimationListOrder` — `Strong`: он строит локальный результат из константных входов, и `numeric_cast` индексов — его единственные точки исключения. В коде UDP семь изменённых тел сохраняют уровни, а новые или сменившие подпись `MakeUdpConnectPacket`, `MakeUdpChallengePacket`, `MakeConnectCookie`, `IsConnectCookieValid`, `CanCreateSession` и конструктор сервера — `Strong`: каждый проверяет входы или строит локальный результат до любой мутации. Два изменённых тела `VideoClip` сохраняют уровни: `DecodePacket` остаётся `Basic`, конструктор — `Strong`.
- Не хватало записи о влиянии на контракт для маркера совместимости UDP (`MigrationRule Version` с 92 на 93), поэтому шаг `Classify generated contract changes` задания документации блокировался. Теперь `Docs/contract-change-dispositions.json` её содержит.
- `ServerAttachedMasterMovementAuthority` больше не читает направление и гекс движущегося мастера после события. Проход движения сервера на каждом проходе поворачивает криттера, которым не управляет игрок, вдоль маршрута и ведёт его по маршруту, поэтому под нагрузкой тест читал мастера после следующего прохода: 78 из 2000 прогонов неизменённого теста отказали на этих двух проверках. Поворот теперь запрашивается в покое, значением, которое не совпадает ни с умолчанием, ни с маршрутом, а отказанный отчёт о прибытии подтверждается неизменной ревизией движения.

### Миграция

- Меняются базовая линия аудита, записи о влиянии на контракт, позиция одного атрибута в объявлении и один юнит-тест; API, форматы и ресурсы Engine остаются прежними, проекту миграция не нужна.

## 2026.1.189-dev - 2026-12-04

### Исправлено

- Видеоклип с более чем десятью логическими потоками Ogg завершает создание исключением `VideoClipException` вместо инициализации состояния потока за пределами фиксированной таблицы декодера из десяти записей. Таблица теперь фиксированный массив, состояния потоков освобождаются вместе с клипом, поэтому клип больше не теряет буферы своих логических потоков. `Test_VideoClip.cpp`, первый нативный тест видео, закрепляет отклонение одиннадцатого логического потока и файла без заголовков Theora.

### Миграция

- Миграция не требуется: корректный клип и раньше содержал не более десяти логических потоков. Руководство по видео называет этот предел, а контракт видео перечисляет `Test_VideoClip.cpp` и по-прежнему считает декодирование и воспроизведение не покрытыми нативными тестами.

## 2026.1.188-dev - 2026-12-04

### Изменено

- UDP-транспорт допускает сессию только после проверки достижимости без серверного состояния. Первый `Connect` не содержит cookie, сервер отвечает `Challenge` с 16-байтовым HMAC-cookie, привязанным к хосту и порту источника, client salt и десятисекундному интервалу монотонного времени; клиент возвращает cookie в следующем `Connect`. Сервер принимает текущий и предыдущий интервал и создаёт сессию только после проверки, поэтому поддельный адрес источника больше не создаёт состояние сессии или приложения до входа. Клиент следует за адресом сервера, ответившего на challenge, и принимает `Accept` только от него. Разбор пакета отвергает неизвестные флаги, ненулевое reserved-поле и пакеты `Connect`, `Challenge` и `Accept` с полями, которые их тип не использует. Версия UDP-пакета — 2, маркер совместимости повышен.

- UDP-сервер ограничивает выделение до его начала: не более 4096 сессий (или меньшее положительное `ServerNetwork.MaxConnections`), 256 сессий на один хост источника и 256 датаграмм за один проход приёма. Соединение, отклонённое приложением, не попадает в карты сессий. Эти пределы действуют и при `ServerNetwork.MaxConnections`, равном `0`.

### Миграция

- Пересоберите клиент и сервер вместе: маркер совместимости изменился, а UDP peer с прежней версией пакета дожидается timeout и использует существующий fallback на TCP. Миграция данных, скриптов и настроек не требуется. Сервер, которому нужно более 4096 одновременных UDP-сессий или более 256 с одного хоста источника, например общего адреса NAT, теперь отклоняет лишние.

## 2026.1.187-dev - 2026-12-04

### Исправлено

- Smoke-серверы `Examples/MinimalProject` и `Examples/NativeExtensionSample` падали при запуске на чистом checkout. Неупакованный сервер стартует с нулевыми настройками, а в обеих конфигурациях не было `ServerNetwork.ChannelSecretKey` (он нужен любому серверу, включая внутрипроцессные соединения, даже при `ServerNetwork.DisableNetworking = True`), а также `Server.ProtoMapGridType` и `Server.MapInstanceGridType`, у которых нет допустимого нулевого значения. Теперь обе конфигурации их задают, а цели `ProvisionStarterChannelKey` и `ProvisionNativeExtensionChannelKey` перед каждой выпечкой создают временный локальный ключ канала в игнорируемом `Workspace/`. Их smoke-запускатели останавливаются с подсказкой, если ключа нет.
- `Examples/MinimalProject/run_starter_smoke.py` декодировал `Metadata.fometa-*`, не пропуская фиксированный заголовок файла, и падал с `truncated metadata while reading section 0 name`. Теперь он проверяет маркер файла и пропускает заголовок перед чтением секций.

### Документация

- Руководство по созданию проекта, обучающий материал первого проекта и README примеров указывают, что неупакованный сервер стартует с нулевыми настройками, перечисляют настройки сеток карт и ключа канала, нужные минимальной конфигурации, описывают локальный ключ канала и отмечают, что в репозитории движка нет `.gitmodules`.

### Миграция

1. Вводится в 2026.1.187-dev; прежний диапазон ревизий — 2026.1.186-dev и ранее. Затрагивает только примеры движка и руководство по созданию проекта; API движка, форматы файлов и поведение во время работы не менялись.
2. Ничего не удалено и не заменено.
3. Обнаружение: конфигурация проекта, скопированная из прежних примеров, падает при запуске сервера с `Secure channel key must be 64 hexadecimal digits` (`ServerNetwork.ChannelSecretKey`) или `Unknown server map grid type` (`Server.ProtoMapGridType`).
4. Преобразование: добавьте `Server.ProtoMapGridType = Dynamic`, `Server.MapInstanceGridType = Dynamic` и `ServerNetwork.ChannelSecretKey = $TARGET_FILE{<файл секрета>}`, а секрет создайте командой `python BuildTools/secure_channel_key.py ensure-pair <файл секрета> <публичный файл>` до первого запуска.
5. Перепекать и пересобирать сверх обычного не требуется.
6. Миграция сохранённых данных не нужна.
7. Маркер сетевой совместимости не меняется.
8. Приёмка: `python validate.py` в `Examples/MinimalProject`, проверки документации и `BuildTools/tests/test_docs_examples.py`.

## 2026.1.186-dev - 2026-12-04

### Добавлено

- В списке анимаций вьюера появились флажок `Sort by name` и поле `Search`. Сортировка устойчивая, без учёта регистра, по показываемой метке `State / Action`; поиск оставляет анимации, метка которых содержит введённый текст (без учёта регистра, пробелы по краям игнорируются), а если таких нет, показывает `No animations match`. Оба только меняют порядок или скрывают строки: индекс анимации, по которому идёт воспроизведение и подсветка играющей строки, не меняется. Флажок сортировки сохраняется вместе с остальными переключателями вьюера (`SortAnimations`); текст поиска не сохраняется.

### Миграция

- API, форматы и ресурсы Engine не меняются: изменение ограничено инструментом `AnimationViewer`, а в его файле настроек появляется один необязательный ключ, которого в старых файлах просто нет, поэтому проекту миграция не нужна.


## 2026.1.185-dev - 2026-12-04

### Исправлено

- Пустое значение `AngelScript.DebuggerBindHost` привязывает endpoint отладчика AngelScript к loopback, а не ко всем интерфейсам. Протокол отладчика не аутентифицирует клиентов, поэтому пустое переопределение больше не открывает TCP endpoint и UDP discovery в сеть. Стандартное значение Engine по-прежнему `127.0.0.1`; все интерфейсы слушает только явное `0.0.0.0` или `*`.

### Миграция

- Проектам со стандартным или явно заданным адресом миграция не требуется. Конфигурация, которая принимала удалённые подключения отладчика через пустой `AngelScript.DebuggerBindHost`, должна явно задать `0.0.0.0` в пределах доверенной сети из руководства по отладке.

## 2026.1.184-dev - 2026-12-04

### Исправлено

- Шлюзы документации приведены к изменению отсечения моделей, после слияния которого остались позади два тестовых модуля инструментов сборки. `test_docs_model_format.py` закреплял счётчики парсера до появления `CutVolume` и `Sever` (32 группы токенов и 59 токенов парсера вместо 33 и 60), не включал снятую директиву `Cut` в удалённые устаревшие директивы и цитировал заголовок `## Cut volumes` и правило о 36 вершинах, которых переписанное руководство больше не содержит. `test_docs_description_translations.py` закреплял опись описаний в 5393 записях с 147 в домене model-format вместо 5396 и 150. На первом из этих тестов остановилось задание `Validate documentation` проверки push.

### Миграция

- API, форматы и ресурсы Engine не меняются: меняются только ожидаемые значения тестов инструментов сборки, поэтому проекту миграция не нужна.

## 2026.1.183-dev - 2026-12-03

### Изменено

- Отсечение моделей перестроено вокруг двух новых директив `.fo3d`. `CutVolume <volume> <layer-list|All> <shape-list|All>` (префикс `~` у layer убирает его из списка, как в `All-~Layers::Backpack`) удаляет геометрию внутри запечённых примитивов: `ModelInfoBaker` определяет каждую выбранную shape как box (все вершины в углах её локальных bounds) или осевой ellipsoid и записывает примитив в запечённое описание, поэтому клиент больше не загружает cut-файлы. `Sever <bone> <layer-list|All>` отделяет skin поддерева кости: вершина принадлежит поддереву, если ему принадлежит не меньше половины её skin weight, пересекающие границу треугольники разрезаются по ней на совпадающие вершины обеих сторон, и каждая вершина сохраняет влияния только своей стороны. Разрезанный mesh остаётся индексированным, получает одну интерполированную вершину на разрезанное ребро, кэшируется по композиции в `ModelManager`, и без back-face culling рисуется только вскрытый batch. Стандартные effects `3D_Skinned` и `3D_NormalMapping` закрашивают обратные грани как внутреннюю сторону и отбрасывают фрагменты тела и тени под плоскостью земли у модели с активным cut или sever (допуск, `0.04` единицы модели, передаётся в `GroundPosition.w`).
- `MODEL_DESCRIPTION_SCHEMA_VERSION` равен 6: link хранит примитивы cut-объёмов и sever вместо записей cut.

### Исправлено

- Box-формы отсечения никогда ничего не удаляли: bounds считались с перепутанными минимумом и максимумом, одна проверка вершины сравнивала `z > BBoxMax.z`, а transform формы не учитывался. Box, экспортированный с 24 вершинами, считался сферой с радиусом в половину протяжённости по X.
- Unskin оставлял вершину, все влияния которой лежали на другой стороне, привязанной к этой стороне, потому что ветка переназначения была недостижима; после разделения частей вершина тянулась. Кроме того, он пропускал целый batch без одной из пары костей.
- Объём, который пересекал лишь середину треугольника, ничего не резал, потому что проверялись только вершины; такой треугольник теперь делится, пока вершина не окажется внутри.
- Отсечение больше не разворачивает индексы каждого mesh в batch и не умножает число вершин в три-четыре раза.

### Миграция

1. Вводится в 2026.1.183-dev; прежний диапазон ревизий — 2026.1.182-dev и ранее. Затрагивает каждый `.fo3d` с `Cut`, формат запечённого описания модели и клиентские ресурсы, запечённые прежним Engine.
2. Удалено: `Cut <file> <layers> <shapes> <unskin-bone-1|-> <unskin-bone-2|-> <unskin-shape|~shape|->`. Тип формы брался из числа запечённых вершин (36 вершин — box, любое другое — сфера с радиусом в половину протяжённости по X), а две кости со сферой переносили влияния через границу. Замены: `CutVolume <file> <layers> <shapes>` для удаления геометрии и `Sever <bone> <layers>` для разделения skin. Пути файлов, раскрытие `All` для layers (все layers, кроме объявляющего), списки через дефис и имена shapes сохраняют смысл.
3. Обнаружение: `rg -n "^\s*(Root\s+)?Cut\s" --glob "*.fo3d"`; непереведённое описание останавливает `BakeResources` в `ModelInfoBaker` как неизвестный token. Shape, которая не box и не ellipsoid, даёт `Cut shape is neither a box nor an ellipsoid`, плоская — `Cut shape is flat along an axis`, skinned — `Cut shape must be a static mesh`, неизвестная кость sever — `Bone for token not found in model`.
4. Преобразование: `Cut F L S - - -` превращается в `CutVolume F L S`. `Cut F L S B1 B2 U` превращается в `CutVolume F L S` и `Sever <кость поддерева> L`, где кость поддерева — корень части, которую unskin shape уводила прочь; удалите unskin shape из файла объёма или перечислите cut shapes явно, потому что `All` теперь включает все drawable shapes. Перепроверьте box-формы, созданные под прежний путь box: теперь они удаляют геометрию.
5. Перепеките ресурсы (`BakeResources`); изменение `MODEL_DESCRIPTION_SCHEMA_VERSION` отклоняет прежние запечённые описания с `Unsupported baked model description schema`. Пересоберите клиент.
6. Миграция сохранённых данных не нужна.
7. Маркер сетевой совместимости не меняется: сервер и клиент уже требуют ресурсы одной выпечки. Смешанные наборы старого клиента и новых ресурсов отклоняются проверкой схемы.
8. Приёмка: `RunUnitTests` (`[cut]` и случаи выпекателя моделей), чистый `BakeResources` и видимая проверка каждой анимации отсечения с attachments и без них.

## 2026.1.182-dev - 2026-12-03

### Добавлено

- Добавлен корневой ключ FOFRM `Effect = <путь>.fofx`: картинка несёт собственный эффект отрисовки. Baker записывает путь в ресурс спрайта, а клиент привязывает загруженный эффект к спрайту и ко всем кадрам листа, поэтому картинка рисуется с ним на карте, в Mapper и в GUI. Учитывается только собственный ключ дескриптора; ссылки `Frame`, `Frames` и `Source` приносят пиксели, но не свой эффект. Ключ допустим только в корне и должен указывать путь `.fofx`; отсутствующий файл эффекта даёт ошибку при загрузке спрайта в клиенте.
- Добавлено ресурсное свойство `Item.SpriteEffect`: явный оверрайд эффекта для спрайта на карте одного предмета. Он сильнее FOFRM `Effect` картинки и эффекта по умолчанию прохода предмета (тайл, крыша, плоский или обычный); пустое значение оставляет их. Клиент разрешает его при создании вида предмета и заново при каждом изменении свойства, поэтому он переживает пересоздание предмета, перезагрузку карты и рантайм-статику, а скрипт может задать или снять его на лету. Отсутствующий ресурс эффекта ломает выпечку, как любое свойство `Resource`.

### Изменено

- Спрайты карты выбирают эффект так: `SpriteEffect` предмета, затем эффект ресурса спрайта, затем эффект прохода сущности. Скриптовые значения эффекта, адресованные сущности, попадают в эффект, которым она действительно рисуется.
- `Game.SetEffect` больше не перепривязывает эффект отрисовки одного предмета или криттера: `GenericSprite` и `CritterSprite` принимают только общий слот (subtype `0`), любой другой subtype бросает исключение, а не молча ничего не делает для отсутствующей сущности. Предмет выбирает свой эффект через свойство `SpriteEffect`.
- Ресурсы спрайтов переходят на версию 4: после числа направлений заголовок содержит длину пути эффекта uint16 и его байты. `MigrationRule Version` продвигается с 91 на 92, что заодно пересобирает все эффекты, чтобы их info-артефакт получил `[EffectVertexInputs]`.
- Запекание теперь проверяет эффекты отрисовки, назначенные ресурсами. После запекания всех паков каждый корневой FOFRM `Effect` авторских дескрипторов должен существовать в выпеченном выводе и читать только вершинные входы `Vertex2D`; значения `Item.SpriteEffect` проверяются так же при валидации прототипов и карт. Несовпадение ломает запекание, называя дескриптор или прототип, эффект и первый неподходящий вход. `EffectBaker` записывает живые вершинные входы каждого прохода в новую секцию `[EffectVertexInputs]` артефакта `.fofx-N-info`, а `Effect` картинки теперь объявленная зависимость ресурса, поэтому `Baking.FilterResources` оставляет эффект в поставляемых паках.

### Исправлено

- Задание регрессий инструментов сборки пропускает проверку формата Android на Clang без `-Wformat-signedness`. Его первый запуск на hosted-раннере остановился в группе runtime: `test_android_curve_diagnostic_matches_variadic_argument` перешёл с закреплённого `clang-20` на Clang 18 раннера, который отвергает сам параметр, поэтому отказали все три цели Android, а группы упаковки и документации не выполнились. Проверка теперь убеждается, что компилятор принимает параметр, и иначе пропускается.
- Нативные аудиты и шлюзы документации принимают изменение эффекта спрайта. Базовая линия exception-safety несёт 88 заново выведенных тел, девять новых строк и одно изменение уровня и теряет снятую `ImageImport::CheckEnabled`; `AudioBaker::IsBakeableExtension` теперь `NoThrow`, поскольку отказ отключённого импортера убран. Имя сериализатора SPARK снова литерал: аудит аллокатора отвергает построенный для него явный `std::string`; тест снимков и счётчики описи описаний следуют переименованной константе и перегенерированным справочникам.

### Миграция

- Пересоберите baker, клиенты и инструменты вместе и принудительно перепеките все изображения: ресурсы спрайтов версии 3 отклоняются явной ошибкой версии.
- FOFRM `Effect` больше не отклоняется маркером `FofrmRetiredEffect`. Дескриптор, в котором осталась старая строка `Effect`, теперь применяет этот эффект; уберите строку, если картинка должна рисоваться эффектом потребителя.
- Замените `Game.SetEffect(EffectType.GenericSprite, itemId, path)` записью `Item.SpriteEffect` (пустое значение возвращает эффект картинки или прохода) и уберите вызовы для отдельных криттеров: у криттеров нет свойства эффекта сущности. Вызов общего слота с subtype `0` не меняется.
- Для `Item.SpriteEffect` миграция данных не требуется: свойство новое и по умолчанию пустое. Перегенерируйте управляемый API и перепеките ресурсы, чтобы свойство дошло до скриптов и выпеченных прототипов.
- Базовые линии аудитов, тест инструментов сборки и счётчики документации миграции проекта не требуют.

## 2026.1.181-dev - 2026-12-02

### Изменено

- Неинтерактивный процесс (`Common.NonInteractive` или любое headless-приложение) больше не завершается на каждый записанный отчёт об ошибке. Решает новая настройка `Common.FatalOnReportedError` (`bool`, по умолчанию `false`): при `false` нефатальный отчёт, после которого код продолжает работу, например исключение скриптового обработчика, переданное в `exceptions::report_and_continue`, пишется в лог со стеком и прерывает только вызвавшее его действие, так что одно упавшее действие больше не отключает всех игроков. Фатальная ошибка (`report_and_exit`, `FO_STRONG_ASSERT`, сбой запуска) и любая ошибка до создания приложения по-прежнему завершают процесс. При `true` любой записанный отчёт запрашивает завершение с ошибкой, как раньше для автоматических тестов и запусков AI-control; общий запускатель AiControl ставит её вместе с `Common.NonInteractive`. Прямые вызовы `Application::ShowErrorMessage` не менялись.

### Исправлено

- Снова загружается персонаж, в сохранённом списке владельца которого есть custom-сущность с прототипом, снятым правилом `///@ MigrationRule Proto <Type> Remove <Name>`. `EntityManager::RestoreCustomEntity` считал пустой документ, которым обозначено намеренное удаление, нечитаемой записью, поэтому вся загрузка существа завершалась ошибкой `Critter data base loading error`, а `Game.LoadCritter` бросал исключение при входе. Снятая запись теперь пропускается молча, как снятое существо, предмет, карта или локация: из списка владельца уходит только её id, соседи и сам владелец загружаются как обычно, укороченный список сохраняется. По-настоящему отсутствующая или нечитаемая запись по-прежнему проваливает загрузку и оставляет сохранённые списки владельца без изменений.

### Миграция

- Миграция данных и API не требуется. Сохранение, которое раньше не загружалось из-за снятого прототипа custom-сущности, теперь загружается без этой записи; правило `Proto <Type> Remove` остаётся постоянной меткой. Каждая основная конфигурация, перечисляющая настройки `Common`, как поставляемые примеры, должна добавить `Common.FatalOnReportedError` после `Common.NonInteractive`: бейкер конфигурации отклоняет конфигурацию с неинициализированной экспортируемой настройкой ошибкой `Uninitialized server setting Common.FatalOnReportedError`. Поведение меняется у каждого неинтерактивного процесса, где настройка не задана: записанная нефатальная ошибка его больше не завершает. Проект, чьи автоматические тесты, запуски AI-control или CI рассчитывали на такой выход, должен поставить для них `Common.FatalOnReportedError = True` (общий запускатель AiControl Engine так и делает); `Common.NonInteractive` не менялась. Маркер сетевой совместимости не менялся.

## 2026.1.180-dev - 2026-12-01

### Добавлено

- `Map.ManualScroll` (`ScrollDirection`) и `Map.ManualScrollSpeed` (`int32`) — свойства карты клиента и Mapper (`Client Mutable`): направления ручной прокрутки, которым представление карты следует каждый кадр, и скорость в пикселях в секунду, с которой оно им следует. Новое представление карты начинает с `ManualScroll = None` и `ManualScrollSpeed`, равной настройке `Hex.ScrollSpeed`, поэтому скрипт, не записывающий ни одно из свойств, прокручивает карту как раньше. Ноль останавливает ручную прокрутку, скорость должна быть нулём или больше. Настройки остаются только для чтения, поэтому проект даёт игроку регулируемую скорость прокрутки записью свойства. Ни одно из свойств не сохраняется и не передаётся по сети, оба занимают два последних индекса свойств Map, поэтому номера всех существующих свойств Map не меняются.

### Удалено

- `Map.GetManualScroll()` и `Map.SetManualScroll(ScrollDirection dirs)` заменены свойством `Map.ManualScroll`. Флаги `ScrollDirection`, их покадровое потребление представлением карты и значение по умолчанию `None` сохраняют смысл; доступ изменился только с двух скриптовых методов на одно свойство. Нативные `MapView::GetManualScroll()` и `MapView::SetManualScroll(ScrollDirection)` сохранили имена как методы доступа к свойству, но `SetManualScroll` больше не `noexcept`.

### Миграция

- Затронуты скрипты клиента и Mapper, вызывающие `Map.GetManualScroll()` или `Map.SetManualScroll(...)`: они есть по 2026.1.179-dev включительно и удалены в 2026.1.180-dev. Серверных скриптов это не касается: этих методов у них не было.
- Обнаружение: найдите в управляемых скриптах `GetManualScroll(` и `SetManualScroll(`. Непереведённый вызов не компилируется в ролях клиента и Mapper с ошибкой `CS1061` (`'Map' does not contain a definition for 'GetManualScroll'`); проекту без таких вызовов ничего менять не нужно.
- До и после: `map.SetManualScroll(directions);` становится `map.ManualScroll = directions;`, а `ScrollDirection current = map.GetManualScroll();` — `ScrollDirection current = map.ManualScroll;`. Чтобы изменить скорость, присвойте `map.ManualScrollSpeed = pixelsPerSecond;`.
- Порядок: обновите скрипты, пересоздайте управляемый API, затем пересоберите и перевыпеките клиент и Mapper из одной сборки.
- Конвертация сохранённых данных, `MigrationRule` и смена сетевого маркера не нужны: оба свойства имеют область `Client`, не сохраняются и не передаются, индексы существующих свойств Map не меняются. Используйте бинарные файлы клиента и Mapper, сгенерированные привязки и выпечку из одной сборки.
- Приёмка: непереведённый вызов `GetManualScroll` или `SetManualScroll` падает при компиляции, а скрипты, не трогающие ручную прокрутку, сохраняют результаты.

## 2026.1.179-dev - 2026-12-01

### Исправлено

- Оставшиеся регрессионные тесты инструментов сборки выполняются в проверочном workflow. 86 из 205 файлов в `BuildTools/tests/` (инструментарий managed, runtime и платформ, упаковки и сборки, документации; 954 тестов) не были названы ни в одном шаге workflow, поэтому их изменения попадали на master, не выполняясь там. Новое задание `buildtools-regressions` запускает их четырьмя группами `python3 -m pytest -q` на `ubuntu-24.04`; тест, для которого нет нужного инструмента, по-прежнему пропускает себя.

- Юнит-тесты слушателя AiControl снова берут следующий порт, когда другой процесс занял текущий. Повтор сравнивал `what()`, где перед сообщением стоят имя исключения и строки контекста, с голым сообщением, поэтому никогда не срабатывал: занятый тестовый порт валит набор с `Address already in use` вместо перехода к следующему.

### Миграция

- Проектам миграция не нужна: изменились только проверочный workflow, его описание в руководстве по тестированию и повтор с новым портом в одном помощнике юнит-тестов движка.

## 2026.1.178-dev - 2026-12-01

### Исправлено

- Спрайт карты с нулевой альфой доступен для явного вызова `Map.DrawEntitySprite` с независимым эффектом и цветом. Обычная отрисовка и запросы видимости считают его невидимым. Явно скрытые спрайты скрыты в обоих проходах, а предметы с выбором скрытого спрайта остаются доступны курсору.

### Миграция

- Миграция данных, API и настроек не требуется. Скрипты с независимым эффектом могут рисовать сущность с нулевой альфой карты, если её спрайт явно не скрыт.

## 2026.1.177-dev - 2026-12-01

### Исправлено

- Отсрочка паники потока коммитера базы данных получила код. 2026.1.147-dev объявил это изменение, но оно не попало на master вместе с теми заметками: коммитер по-прежнему паниковал при первом же пробуждении на отказавшем backend с неактивными коммитами, и ложное пробуждение между отказом и запросом остановки заканчивалось `Database panic shutdown timed out`, что дважды завершало весь прогон юнит-тестов в CI. Коммитер теперь ждёт до десяти миллисекунд запрос остановки или начала периода коммитов и только затем паникует; отказ, который никто не останавливает, по-прежнему приводит к панике. Тихое закрытие закреплено тестом `DataBaseStopRequestOutrunsThePanicOfAFailureMetWhileCommitsAreInactive`.

- Автономный редактор Effekseer снова линкуется с zlib на MSVC. Обновление zlib переименовало статическую импортную библиотеку из `zs.lib` в `libzs.lib` (`libzsd.lib` в Debug), а `ThirdParty/Effekseer/CMakeLists.txt` по-прежнему передавал старые имена libpng и линковке просмотрщика, редактора материалов и рендерера, поэтому сборка редактора завершалась ошибкой `LNK1181: cannot open input file "zs.lib"`. Имена снова соответствуют CMake zlib, а `BuildTools/tests/test_effekseer_zlib_library_names.py` связывает их в проверочном workflow.

### Миграция

- Проектам миграция не нужна: изменились только отсрочка паники потока коммитера базы данных при остановке и имена библиотек для линковки вспомогательной сборки редактора Effekseer.


## 2026.1.176-dev - 2026-11-30

### Добавлено

- `Game.SetMouseGrab(bool enable)` позволяет скриптам клиента и Mapper запрашивать ограничение курсора, пока у окна есть фокус. Курсор удерживается в видимой области отрисовки, в том числе при наличии чёрных полос. Клиент также удерживает курсор при ручной прокрутке карты. Запрос применяется сразу, изменения окна и фокуса обновляют границы захвата.

### Миграция

- Миграция проекта, изменение ABI, маркера совместимости или формата ресурсов не требуются. Метод дополняет скриптовый API.

## 2026.1.175-dev - 2026-11-30

### Исправлено

- Русское руководство формата модели снова ссылается на раздел русской страницы рендеринга о флаге тени модели. Ссылка несла английский якорь `sprite-and-model-atlas-geometry`, которого на русской странице нет, и `Build documentation site` падал в `docs_site_artifact.py` с `model-format-guide:ru: local fragment is missing`.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Изменился только якорь одной ссылки на русской странице.

## 2026.1.174-dev - 2026-11-30

### Изменено

- Аудит документации в браузере обрезает полностраничные снимки-доказательства до первых 134217728 пикселей устройства, если страница выше, поэтому длинный changelog больше не валит `Build documentation site` ошибкой `Unable to capture screenshot`. Все проверки макета по-прежнему охватывают всю страницу, а отчёт перечисляет каждый обрезанный снимок в `clipped_screenshots`. `npm test` в `BuildTools/docs-browser` теперь проверяет и бюджет снимков.

### Миграция

- Миграция проекта и изменение совместимости не требуются. В отчёте браузера появилось поле `clipped_screenshots`, а снимок-доказательство страницы выше бюджета показывает только её первые строки.

## 2026.1.173-dev - 2026-11-30

### Изменено

- Нормализация пробелов в вендорном файле больше не несёт маркер `(FOnline Patch)`. Удаление конечных пробелов upstream, которые `git diff --check` отвергает в изменённой строке, не является локальным изменением; маркер остаётся за отличиями, меняющими поведение кода upstream. Файлы SDL, Dear ImGui и glslang с таким маркером теряют его, правило записано в руководстве по сторонним зависимостям.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Строки upstream не меняются, удаляются только комментарии-маркеры. Аудит вендорного дерева относительно upstream принимает отличие в конечных пробелах без маркера.

## 2026.1.172-dev - 2026-11-30

### Изменено

- FreeType обновлён с 2.14.3 до 2.15.0 — последний релиз. Список модулей движка сохраняет смысл, его двенадцать строк параметров заново применены к новому upstream-файлу `ftoption.h`. Релиз добавляет поддержку таблиц Open Font Format Edition 5 (`VARC` — вариативные композиты, шрифты с более чем 65 536 глифами), использует память кучи вместо фиксированного пула для крупных сглаженных глифов и улучшает интерпретатор TrueType версии 40. Вариативные композитные глифы остаются включёнными, как в upstream; оси вариативных шрифтов остаются выключенными. Экспериментальный драйвер HVF из релиза обрезан вместе с `mkfile`; манифест обрезки теперь перечисляет и `.clang-format`, который копия всегда отбрасывала. Релиз содержит исправления CVE-2026-50811 и CVE-2026-95512; движок не собирает ни один из этих путей кода.

### Миграция

- Миграция проекта не требуется. Глифы растеризуются через аллокатор движка, как прежде; крупный сглаженный глиф теперь берёт буфер растеризации из кучи, а не из фиксированного пула.

## 2026.1.171-dev - 2026-11-30

### Изменено

- xwin обновлён с 0.9.0 до 0.10.0 — последний релиз. С 0.9.0 подготовка дерева Windows SDK падает на текущих манифестах Microsoft: splat `x86` останавливался с `unable to find SDK libs for 'x86'`, splat `x86_64` — с `unable to find x86_64 headers for Win11SDK_10.0.26100`. 0.10.0 читает исправленные пути манифестов и завершает оба splat; дополнительно он устанавливает заголовки OneCoreUAP для каждой архитектуры и добавляет символические ссылки для ещё нескольких отладочных библиотек.

### Миграция

- Миграция проекта не требуется. Один раз выполните `prepare-workspace xwin`, чтобы заменить дерево: preparer удаляет прежние каталоги `xwin`, `xwin-tool` и `xwin-extra` и скачивает закреплённый релиз.

## 2026.1.170-dev - 2026-11-30

### Исправлено

- Cross-сборка `win32` через clang-cl падала в `StackTrace.cpp`. `stack_trace::save_resume_point` на x86 — naked-функция, а clang-cl отклоняет оператор C++ перед её блоком ассемблера (`non-ASM statement in naked function is not supported`). В сборках clang этого оператора больше нет; сборка MSVC не меняется.

### Миграция

- Миграция не требуется.

## 2026.1.169-dev - 2026-11-30

### Изменено

- Emscripten обновлён с 6.0.8 до 7.0.1 — последний стабильный релиз. Инструментарий переходит с LLVM 22 на LLVM 23 (libc++ с 22.1.8 на 23.1.3), а минимальные версии браузеров по умолчанию повышаются с Chrome 85, Firefox 79 и Safari 15.0 до Chrome 93, Firefox 92 и Safari 15.4. Движок не задаёт собственного минимума, поэтому Web-клиент с настройками по умолчанию теперь требует эти браузеры; минимальная версия Node.js остаётся 18.3.

### Исправлено

- Два vendored-файла не проходили новый инструментарий. Выровненное выделение памяти в Effekseer выбирало свой fallback для Emscripten в 4.0 и новее, потому что upstream проверяет только `__EMSCRIPTEN_minor__ < 38`, а версии начиная с 4.0 сообщают minor version 0; fallback теперь ограничен Emscripten до 3.38 и объявляет вызываемый `malloc`. `overflow()` полуцелых чисел GLM возводил в квадрат `volatile float` одним выражением — несеквенированный доступ, который Clang теперь отмечает в каждой единице трансляции, включающей заголовок; значение читается один раз на выражение.

### Миграция

- Миграция проекта не требуется. Один раз выполните `prepare-workspace emscripten`, чтобы заменить workspace 6.0.8. Маркер браузерного рантайма не называет SDK, поэтому уже подготовленная Web lane сохраняет managed-рантайм, собранный прежним SDK; удалите её каталог сборки `Workspace/build-web-client-Release` или маркеры `CLONED_*`, `BUILT_*` и `READY_*` в его подкаталоге `dotnet`, чтобы пересобрать рантайм с 7.0.1.

## 2026.1.168-dev - 2026-11-30

### Изменено

- Android NDK обновлён с r29 (29.0.14206865) до r30 (30.0.16248370) — последний LTS-релиз. r30 переводит LLVM с clang-r563880c на clang-r574158c, поднимает максимальный API level sysroot'ов NDK до 37 и приносит исправления компилятора, в том числе segfault рантайма при LTO с вложенными обработчиками исключений, зависание компилятора с `-O3` на ARM и неверную компиляцию с участием ссылок и указателей. Компилятор по-прежнему сообщает clang 21.0.0, native API level движка остаётся 23.

### Исправлено

- Managed-рантайм не собирался для Android с r30. Инструмент смещений Mono в dotnet/runtime разбирает заголовки с Android-target triple без версии API (например, `aarch64---android`), а заголовки r30 отвергают такой target ошибкой `Unversioned target triples are not supported!`. Сборка рантайма теперь патчит инструмент на target'ы обёрток NDK с API level (`aarch64-linux-android21`, `armv7a-linux-androideabi21`, `i686-linux-android21`, `x86_64-linux-android21`) и на явный поиск в sysroot NDK, потому что Android-target сам не добавляет корни включения. Нативные shim рантайта также получали 126 предупреждений о совместимости с C++ от Clang из r30; они остаются кодом на C и освобождены от них через проверяемые опции в собственном списке предупреждений upstream. Маркер Android-рантайма называет эти патчи, поэтому каждая Android lane пересобирает рантайм следующей сборкой.

### Миграция

- Миграция проекта не требуется. Один раз выполните `prepare-workspace android-ndk`, чтобы заменить workspace r29; managed-рантайм каждой Android lane пересобирается следующей сборкой. `setup-mono` теперь удаляет и маркеры своей версии рантайма, записанные для выведенного из оборота набора исходных патчей, поэтому такой маркер больше не заставляет следующую сборку пропустить рантайм.

## 2026.1.167-dev - 2026-11-30

### Изменено

- Android SDK command-line tools обновлены со сборки 15859902 (22.0) до 16111833 (23.0) — новейшего стабильного пакета официального репозитория. Подготовка SDK скачивает `commandlinetools-<host>-16111833_latest.zip` и устанавливает те же `platform-tools`, build-tools 36.0.0 и platform android-35, что и раньше.

### Исправлено

- Подготовка SDK не могла скачать command-line tools на macOS. Начиная со сборки 15859902 архивы публикуются отдельно на каждую архитектуру — `commandlinetools-mac_arm64-<build>_latest.zip` и `commandlinetools-mac_x86_64-<build>_latest.zip`, — а имя архива собиралось с host tag `mac`; теперь tag следует архитектуре хоста.

### Миграция

- Миграция проекта не требуется. Один раз выполните `prepare-workspace android-sdk` — он заменит workspace, подготовленный предыдущей сборкой.

## 2026.1.166-dev - 2026-11-30

### Изменено

- dotnet/runtime обновлён с v10.0.12 до v10.0.15 — исходник managed-рантайма (Mono), который линкуют приложения с managed-скриптингом, и библиотек классов, которые они поставляют. Pin покрывает сервисные релизы 10.0.13, 10.0.14 и 10.0.15 с их исправлениями безопасности и остальными исправлениями .NET. До subset'а этого движка доходят исправление сборки с последним MSVC, беззнаковая обработка 4-ГБ указателей браузерного рантайма, исправление интерпретатора Mono для неверно компилируемого `newobj`, цель которого присваивает через алиасные byref-аргументы, поддержка OpenSSL 4 в криптографическом shim и исправление молчаливых ошибок `fsync` на Unix. Тринадцать исходных патчей движка применяются к новому tag'у без изменений; subset рантайма, аргументы CMake и layout опубликованного дерева остаются прежними. Tag по-прежнему объявляет patch-версию 13, поэтому сборки, собранные из исходников, сообщают в строках версии `10.0.13`.

### Миграция

- Миграция проекта и изменение совместимости не требуются; managed-исходники компилируются без изменений. Маркеры рантайма содержат tag, поэтому следующая сборка каждого host/target lane клонирует и собирает v10.0.15 вместо повторного использования дерева, подготовленного из предыдущего tag'а.

## 2026.1.165-dev - 2026-11-30

### Исправлено

- `buildtools.py setup-mono` оставлял в workspace маркеры другой версии рантайма. После смены pin рантайма устаревший ready-маркер предыдущей версии оставался рядом с деревом, опубликованным из нового tag'а, поэтому следующая сборка предыдущей версии сообщала, что рантайм готов, и линковала новое дерево. Теперь команда удаляет маркеры clone, build и ready всех остальных версий до проверки готовности рантайма; файлы, не являющиеся маркерами, не трогаются.

### Миграция

- Миграция проекта не требуется. Workspace, в котором ещё остались маркеры другой версии рантайма, теряет их при следующем запуске `setup-mono` без пересборки.

## 2026.1.164-dev - 2026-11-30

### Безопасность

- zlib обновлён с 1.3.2 до 1.4: исправлены переполнение буфера в `gzwrite` (CVE-2026-85091), уязвимости minizip и переполнение extra-поля Zip64, добавлены исправления память-безопасности после `inflateSync`, `inflatePrime`, `deflatePrime`, `inflateBack` и `gzseek`. Исправление `contrib/infback9` (CVE-2026-4738) вне vendored payload. Движок сохраняет CMake-значения no-tests, static-only и no-install. API, значения по умолчанию и сжатый выход не меняются, сборка по умолчанию остаётся на уровне C89 и не требует флага C11 atomics в MSVC, а `z_off_t` снова по умолчанию `long` — ни один вызов движка и проекта его не использует.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Потоки, архивы и resource packs, созданные предыдущими версиями, декодируются без изменений, поскольку вывод deflate для тех же входных данных и настроек совпадает побайтово. Нативные расширения, которым на native Windows нужны 64-битные смещения `gzseek` и `gztell`, должны определить `_FILE_OFFSET_BITS=64`; в движке такого кода нет.

## 2026.1.163-dev - 2026-11-30

### Изменено

- unordered_dense обновлён с 4.9.2 до 5.3.3. Библиотека переходит на групповой индекс с проверкой SSE2/NEON и ограниченным поиском для неблагоприятных ключей и переименовывает внутренние точки входа хеша: `detail::wyhash::hash` разделён на `detail::hash_bytes` для байтовых диапазонов и `detail::hash_int` для целых. Хеширование движка вызывает их напрямую; внутренний alias `hashing_ex` удалён. Alias'ы `segmented_map` и `segmented_set` получили нетиповой шаблонный параметр, поэтому больше не могут быть template template argument; концепция `map_collection` распознаёт map из unordered_dense через структурное требование. Set и map построены на одном шаблоне класса, поэтому перегрузка для alias'а map может вывести void в качестве mapped type из set; перегрузки `copy_hold_ref` берут тип holder'а из контейнера, что отбрасывает такой вывод. Заголовок в vendored-копии сохраняет совместимый с 4.8.1 байтовый хеш, потому что движок сохраняет и передаёт хеши строк, и сохраняет два исправления предупреждений MSVC, поэтому значения хешей не меняются.

### Исправлено

- Хешеры указательных типов движка (`ptr`, `nptr`, `unique_ptr`, `refcount_ptr`, `shared_ptr` и их nullable- и удаляющие варианты) вызывали `ptr_hash` неполным именем извне пространства имён движка. Вызов находился только через argument-dependent lookup, поэтому хеширование указателя на тип, объявленный вне этого пространства имён (например, в анонимном или проектном), не компилировалось; теперь вызов квалифицирован.

### Миграция

- Миграция данных проекта не требуется: значения хешей, сохранённые хеши `hstring` и хеши в сетевом обмене не меняются. Проба старый/новый по байтовым длинам от 0 до 1000, целым значениям и строковым funnels библиотеки даёт одинаковые результаты, а тесты `HashedString` фиксируют сохранённые значения. Специализации через `FO_DECLARE_TYPE_HASHER` и `FO_DECLARE_TYPE_HASHER_EXT` не требуют изменений. Нативные расширения, вызывавшие `hashing_ex::hash` напрямую, должны использовать `ankerl::unordered_dense::detail::hash_bytes` для байтовых диапазонов и `ankerl::unordered_dense::detail::hash_int` для целых. Upstream удалил `bucket_type::standard`/`big` и седьмой шаблонный параметр `BucketContainer` у `map` и `set`; движок не использует ни то, ни другое.

## 2026.1.162-dev - 2026-11-30

### Изменено

- vkd3d обновлён с 2.1 до 2.2. libvkd3d-shader получает целочисленные выражения в атрибутах HLSL, проход векторизации скалярного произведения, начальную поддержку пространств имён, `isfinite()`, `GetDimensions()` и `.mips[][]`, разбор операндов `this` в tokenized program format, инструкции `texm3x2*` и `texm3x3*`, а также опции компиляции global flags, IEEE 754 и `packoffset` для shader API 2.2. Effect baker по-прежнему запрашивает shader API 2.1. Сохранены исправления импорта/экспорта для статической библиотеки, защита `<unistd.h>` для MSVC и динамической индексации constant buffer; лексер и парсер HLSL перегенерированы, заголовки grammar и IDL теперь берутся из официального release-архива 2.2, а список source движка следует переименованию `utf8.c` в `string.c`.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Движок по-прежнему запрашивает shader API 2.1 и те же цели Direct3D; исходники эффектов, настройки, сохранённые данные и сетевые форматы не меняются. Скомпилированные данные эффектов создаёт resource bake, поэтому после обновления выполните полную выпечку, чтобы обновить выходы Direct3D; тесты `EffectBaker*` и полная выпечка повторно проверяют генерацию bytecode и кода level 9.

## 2026.1.161-dev - 2026-11-30

### Изменено

- glslang и SPIRV-Cross обновлены вместе, как одна граница Vulkan SDK, с 1.4.357.0 до 1.4.363.0. glslang приносит релизы 16.5.0 и 16.6.0: `GL_EXT_split_barrier`, `GL_QCOM_multiple_wait_queues`, `GL_QCOM_image_processing3`, `GL_EXT_function_control_attributes`, `GL_EXT_cooperative_matrix_maintenance1` и `GL_EXT_optional_input_attachment_index`, более строгие проверки аргументов `abortEXT` и `printf`, свёртку bit cast и гиперболических функций, исправления неопределённых сдвигов, рекурсии макросов, нескольких out-of-bounds read и iomapper. SPIRV-Cross приносит поддержку long vector и conservative depth в GLSL, исправления порядка `row_major` у push-constant, объявлений undef-блоков и zero-initializer переменных цикла в HLSL, эмуляцию depth clip в Metal, зарезервированные имена типов и исправление stride массивов структур. Сохранены исправление затенения имени для MSVC `/W4` и CMake-значения no-tests/no-install.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Исходники эффектов, формат эффектов, настройки, сохранённые данные и сетевые форматы не меняются. Скомпилированные данные эффектов создаёт resource bake, поэтому после обновления выполните полную выпечку, чтобы обновить выходы SPIR-V и Direct3D; тесты `EffectBaker*` повторно проверяют генерацию Direct3D bytecode и кода level 9.

## 2026.1.160-dev - 2026-11-30

### Безопасность

- LibreSSL обновлён с 4.3.2 до 4.4.1: исправлены out-of-bounds read при TLSv1.2 renegotiation и совместимость с peers, отправляющими более 32 signature algorithms. Все десять существующих build/platform и const-correctness patches сохранены.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Настройки TLS и Noise, сертификаты и сохранённые данные сохраняют свои значения; secure-channel и реальные network reconnect paths проверяются повторно.

## 2026.1.159-dev - 2026-11-30

### Изменено

- Tracy обновлён с 0.13.1 до 0.15.0: переработка lock events, deadlock detection и улучшения profiling UI. Upstream теперь отключает profiling по умолчанию, поэтому прежний default-off patch удалён.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Profiling остаётся opt-in в текущих presets и отключён по умолчанию. Конфигурации enabled и disabled проверяются раздельно.

## 2026.1.158-dev - 2026-11-30

### Изменено

- Dear ImGui обновлён с 1.92.9b до 1.93.0: новая отрисовка ImDrawList, исправления font/backend и table regressions. Защита от NaN weights в новых таблицах сохранена.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Объявления GUI и настройки сохраняют свои значения. `ImDrawListFlags` слит с `ImDrawFlags`; устаревшие имена недоступны при `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`, которую задаёт конфигурация движка, поэтому потребители custom ImDrawList читают `Flags` как `ImDrawFlags` и заменяют `ImDrawListFlags_AntiAliasedLines` на `ImDrawFlags_AALines`. Линии наложения Animation Viewer переведены в этом же шаге. Потребители custom ImDrawList должны учитывать и документированные half-pixel различия вместо legacy offsets; native GUI и embedded-client проверки повторяются.

## 2026.1.157-dev - 2026-11-30

### Изменено

- SDL обновлён с 3.4.14 до 3.4.20: исправления Windows relative-mouse, Vulkan binding, Android audio/input и контроллеров. Граница Android Java glue сохранена; заголовок ревизии и его шаблон несут ревизию официального release-архива.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Настройки ввода, окон, звука и рендеринга сохраняют свои значения; повторно проверяются нативное клиентское взаимодействие и все клиентские платформенные сборки.

## 2026.1.156-dev - 2026-11-30

### Изменено

- Effekseer обновлён с 1.80.6 до 1.80.8. Source-first Editor, общие zlib/libpng/Ogg/Vorbis, English-only ресурсы и Latin font subset сохранены; upstream `size_t` draw-index offset conversion заменяет прежнее локальное форматирование/cast.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Существующие `.efk` и `.efkproj` сохраняют форматы и значения; повторно проверяются embedded-client effects и standalone Editor.

## 2026.1.155-dev - 2026-11-30

### Безопасность

- mongo-c-driver обновлён с 2.4.0 до 2.5.9, включая CVE-2026-129939: значения URI скрываются в ошибках и журналах. Патчи cross-build, pruning, packaging и protocol consistency сохранены, а upstream handshake grouping заменяет прежний патч против расхода памяти препроцессором MSVC.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Настройки MongoDB и сохранённые записи сохраняют свои значения. Проверка журналов на ранее раскрытые credentials выполняется как обычная security hygiene, а не как миграция данных.

## 2026.1.154-dev - 2026-11-30

### Изменено

- SQLite обновлён с 3.53.4 до официальной amalgamation 3.54.1. Опубликованные SHA3-256 и source id проверены, сохранённые исходники остаются байт-идентичными upstream, а конфигурация аллокатора движка сохраняется в CMake.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Существующие файлы БД, схемы и сохранённые записи сохраняют свои значения; повторно проверяются reconnect, snapshot и persistence tests.

## 2026.1.153-dev - 2026-11-30

### Изменено

- meshoptimizer обновлён с 1.2 до 1.3: стабильный permissive simplification, исправления геометрических границ и оптимизации кодеков. Полное upstream core сохранено, включая новые экспериментальные remesher и генерацию нормалей.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Существующие модели и форматы выпечки сеток сохраняют свои значения; перед принятием повторно проверяются детерминированная выпечка и mesh tests.

## 2026.1.152-dev - 2026-11-30

### Изменено

- Закрепление `llvm-libunwind` обновлено с 23.1.1 до 23.1.6. Сохраняемое содержимое `libunwind/` между этими релизами байт-идентично, поэтому изменения исходников или локальных патчей не требуются.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Поведение stack walking и crash reporting не меняется; нативные потребители пересобираются и тестируются для подтверждения границы зависимости.

## 2026.1.151-dev - 2026-11-30

### Безопасность

- ufbx обновлён с 0.23.0 до 0.23.1: исправлены переполнения буфера и целых чисел, выходы за границы памяти, обработка усечённого DEFLATE и загрузка внешних файлов из XML geometry cache на malformed inputs.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Существующие FBX/model assets и форматы выпечки моделей не меняются; достаточно пересобрать потребителей и модели.

## 2026.1.150-dev - 2026-11-30

### Безопасность

- libpng обновлён с 1.6.58 до 1.6.59: исправлены use-after-free CVE-2026-46675 после неполного zTXt, iTXt или iCCP decompression, а также ошибки выделения памяти и сборки CMake upstream.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Существующие PNG-ресурсы и форматы выпечки не меняются; достаточно пересобрать потребителей и ресурсы.

## 2026.1.149-dev - 2026-11-30

### Изменено

- `earcut.hpp` обновлён с 3.2.3 до 3.2.4. Используемые upstream имена `bMinX` и `diagMinX` заменяют два прежних `(FOnline Patch)` против shadowing в bbox, поэтому поставляемый заголовок теперь совпадает с upstream точно.

### Миграция

- Миграция проекта и изменение совместимости не требуются. Геометрия спрайтовых сеток и детерминированный результат сохраняются, а удалённые локальные патчи больше не содержат смысловых отличий для повторного применения.

## 2026.1.148-dev - 2026-11-30

### Изменено

- В writer версии Engine добавлен режим `--allow-unpublished-baseline` для baseline точного локального `HEAD`, когда `origin/master` является его предком; валидация и проверки опубликованной истории сохраняются без публикации локальной работы.

### Миграция

- Режим локального baseline не требует миграции проекта и не меняет совместимость. Обычная публикация продолжает использовать baseline fetched `origin/master`; локальные коммиты зависимостей могут использовать явный режим без изменения remote refs.

## 2026.1.147-dev - 2026-11-30

### Изменено

- Поставляемый фреймворк тестов Catch2 обновлён с 3.15.3 до официальных release assets 3.16.1.

### Миграция

- Catch2 3.16.1 не требует миграции проекта. Имена и фильтры тестов, интеграция reporter, нативные API, сохранённые данные, маркер совместимости и форматы ресурсов не меняются.

## 2026.1.146-dev - 2026-11-30

### Исправлено

- Оси суставов в Animation Viewer и их константы заключены в `FO_ENABLE_3D`. Стрелки читают `ModelAxisTips`, тип трёхмерной модели, поэтому конфигурация без 3D-моделей не могла собрать просмотрщик.
- Сборка managed-обёрток сущностей при остановке заканчивается после прохода, который не финализировал ни одной обёртки. Обёртка, которую всё ещё удерживает корень, заставляла выполнять каждый проход сборки, пока не исчерпается пятисекундный бюджет, и backend с большой кучей сообщал `Managed finalizer queue did not drain within the shutdown budget`, хотя очередь финализаторов опустошалась в каждом проходе. Теперь каждое ожидание очереди финализаторов получает бюджет целиком, новый проход не начинается после исчерпания бюджета, а таймаут остаётся для очереди, которая не опустошается.
- `BuildTools/tests/test_managed_shutdown.py` выполняется в рабочем процессе validate. У регрессий сборки managed-обёрток и очистки статиков не было шага в рабочем процессе, поэтому опубликованный цикл попал в master, не выполнившись там.
- Согласована таблица exception-safety после #242. У семи функций рядом со строкой текущего тела осталась строка тела, которого больше нет, и у двух изменённых тел не хватало хеша, поэтому `native_safety_audit.py exception-safety --require-classified` сообщал на master девять ошибок и задание «Check formatting» отказывало. Устаревшие строки удалены; хеши колбэков `EndRendering` из `EffekseerExtension.cpp` и функции `AnimationViewer::DrawOverlays` обновлены без изменения уровня и основания.
- Перегенерированы конфигурация примера, модель API и сгенерированные справочные страницы. Настройка мягкой тени пришла без `Examples/MechanicsSandbox/FOnlineMechanicsSandbox.fomain`, из-за чего оба валидатора примеров останавливались на `stale generated config`; якоря строк справочника API и якоря с дайджестом контракта страниц формата карты следуют за `Common.h`.

### Миграция

- Проектам миграция не нужна: изменились только сборка managed-обёрток сущностей при остановке и условная сборка Animation Viewer. Журнал, который сообщал таймаут вместе с обёртками `still reachable`, после обновления сообщает только эти обёртки. Базовые скрипты компилируются в каждую managed-роль при запекании, поэтому запеките managed-роли заново; условие Animation Viewer касается только сборки без 3D-моделей, её нужно пересобрать. Строки таблицы, конфигурация примера и сгенерированные страницы не меняют API.

## 2026.1.145-dev - 2026-11-30

### Добавлено

- Добавлена настройка `Render.ModelShadowBlur` — радиус размытия проекционной тени 3D-модели в логических пикселях спрайта; по умолчанию `0` сохраняет тень с жёстким краем. При заданном радиусе factory спрайтов модели рисует только теневые проходы в mask target и накладывает mask на scratch frame новым engine-внутренним эффектом `ModelShadow_Blur`, который размывает её в том же draw фиксированной гауссианой 9x9, читаемой 25 билинейными выборками, перед проходами тела. Радиус больше `4` рисует mask в `ceil(radius / 4)` раз грубее вместо расширения ядра, поэтому любой радиус стоит одного дополнительного переключения target и тех же выборок на пиксель frame. `RenderEffect::ShadowPassesOnly` оставляет только отмеченные теневые проходы, а `RenderEffect::IsPassDrawn` — единое правило выбора прохода для всех бэкендов, а сборка без 3D рисует каждый проход; рамки frame и crop спрайта резервируют по `1.25` радиуса вокруг projected shadow. Отрицательный или не конечный радиус означает жёсткий край, радиус ограничен значением `16`.

### Исправлено

- Спрайты моделей и частиц оставляли незаписанной однопиксельную рамку своего места в атласе, поэтому линейно фильтруемый увеличенный спрайт подмешивал то, что прежний occupant этого места там оставил; при зуме это видно как кайма или линия вдоль края спрайта. Обе factory спрайтов теперь копируют кадр на его место одним batch (`SpriteManager::DrawRenderTargetCopies` с `MakeAtlasPlaceCopies`), который заодно повторяет краевые тексели кадра в рамку.
- Спрайт-режим Animation Viewer рисовал запечённый кадр в render target, который ImGui смешивал второй раз, из-за чего полупрозрачные пиксели — в том числе размытая тень — показывались с квадратом альфы. Теперь кадр заменяет пиксели target (`SpriteManager::DrawSpriteSizeUnblended`) и смешивается один раз; крест корня и диагностические оверлеи рисуются линиями ImGui вокруг изображения.
- Исправлено падение `BakerDataSource` по запросу (Animation Viewer, Particle Viewer, Mapper) с ошибкой `Baked output file write time is not available` при индексации проекта, в котором у пака с baker'ом `Image` нет ни одной картинки. Поставляемый пак `Embedded` потерял единственную картинку, когда шрифт по умолчанию стал TrueType-гарнитурой, поэтому любой проект с документированной раскладкой `Bakers = Image Effect RawCopy` падал, как только описание модели запрашивало sprite info всех паков. Sprite info пака с `Image` теперь актуален по отпечатку пака, даже если в нём нет картинок; это же перестаёт отдавать устаревшие записи паку, потерявшему последнюю картинку. Выход, актуальный по отпечатку и не имеющий входного времени, сообщает время записи самого файла; выход, актуальность которого зависит от временных меток, по-прежнему требует входное время, а сообщение об ошибке называет путь.
- Бэкенд Vulkan рисовал все проходы эффекта модели, даже когда draw отключал теневые проходы. Теперь он, как бэкенды Direct3D, OpenGL и SDL GPU, спрашивает `RenderEffect::IsPassDrawn`.

### Миграция

- Рамка атласа и однопроходное размытие тени меняют только рендеринг: настроек, форматов, протокола и ABI это не касается. `Effects/ModelShadow_Blur.fofx` изменён ещё раз, поэтому перезапеките pack `Core` вместе с бинарниками. `SpriteManager::DrawTexture` и `SpriteManager::DrawRenderTarget` сохраняют поведение; нативный код, который пишет отрисованный спрайт на страницу атласа, подаёт `MakeAtlasPlaceCopies` через `DrawRenderTargetCopies`, чтобы рамка была заполнена.
- Миграция проекта не требуется. Настройка по умолчанию равна `0`, поэтому существующие конфигурации сохраняют тень с жёстким краем; задайте `Render.ModelShadowBlur` в конфигурации проекта и перезапеките ресурсы, чтобы pack `Core` содержал `Effects/ModelShadow_Blur.fofx`. Контракт `ShadowPass` эффектов модели не меняется. В нативном коде `ModelInstance::DrawSpriteFrame` принимает необязательный выбор `ModelSpritePasses`, а `CalculateModelSpriteLayout` — завершающий радиус размытия тени; прежние вызовы сохраняют поведение благодаря аргументам по умолчанию. Тестовые fixtures, заглушающие default effects по имени, должны добавить `ModelShadow_Blur`. Сетевой протокол, маркер `MigrationRule Version`, Managed ABI и схема ресурсов не меняются; в сгенерированной поверхности настроек появляется новая настройка, поэтому перегенерируйте bindings и откатывайте вместе конфигурацию, binaries и bakes.

## 2026.1.144-dev - 2026-11-29

### Исправлено

- Записи ступени 2026.1.143-dev перенесены под её собственную версию и UTC-дату коммита, 2026-11-29. При слиянии #241 они были добавлены к датированным записям, которые были текущими до него, поэтому проверка публикации не могла сопоставить версию и её записи.

### Миграция

- Проектам миграция не нужна: изменились только журналы изменений на английском и русском. Записи о TrueType и Animation Viewer, которые то же слияние поставило второй раз над записями 2026.1.141-dev, там убраны; каждая из них остаётся один раз, в 2026.1.141-dev.

## 2026.1.143-dev - 2026-11-29

### Исправлено

- Движок возвращает нативные ссылки managed-обёрток сущностей при остановке каждого скриптового backend. Ссылки освобождаются, даже если общая куча Mono ещё удерживает managed-объекты. Backend считает обёртки каждой сущности на самой сущности и держит для всех них одну нативную ссылку, поэтому создание или финализация обёртки сущности, которую уже удерживают другие обёртки, стоит одного атомарного обновления и не трогает общий счётчик ссылок сущности, а блокировку backend берут только первая обёртка и последняя финализация.
- Восстановлены нативные проверки движка: два комментария сокращены до двух строк, цикл по сырым указателям и прямое приведение `.get()` в коде триггеров карты и его тесте заменены, комментарий растеризатора глифов сокращён до двух строк, обновлена таблица exception-safety для изменённых функций триггеров карты, наблюдателей, осей моделей, Animation Viewer, проекта скриптов и закрытия managed, а также для новых и изменённых функций шрифтов FreeType.

### Миграция

- Перегенерируйте и скомпилируйте все managed-роли соответствующим Baker. Повторно выпеките ресурсы и замените нативный runtime вместе с managed-сборками. Загрузчик отклоняет старые entry assemblies с ошибкой `Managed core method not found in entry assembly`, если в них отсутствует обязательный метод жизненного цикла. При откате возвращайте нативный runtime и соответствующую выпечку вместе. Контракты сохранений, сетевой совместимости и форматов выпеченных ресурсов сохраняются.
- Сгенерированные дескрипторы неглобальных событий теперь удерживают владельца и являются managed-структурами. Получайте дескриптор у сущности в момент подписки или отписки. Если C# выдаёт `CS8377` для дескриптора в generic-коде с ограничением `unmanaged`, храните сущность в managed-коде и получайте дескриптор по мере необходимости. Раскладка дескрипторов глобальных событий сохраняется.
- Исправления нативных проверок меняют только комментарии, тест и таблицу аудита, поэтому миграция проектов не требуется.

## 2026.1.142-dev - 2026-11-28

### Исправлено

- Контрольные списки проверки в руководствах о выборе представления игровых данных, выборе backend для скриптов, сопровождении проекта с помощью ИИ-агентов и создании репозитория игры стали обычными списками. Их флажки задач попадали на сайт документации отключёнными элементами формы без подписи и заваливали браузерный аудит доступности во всех профилях на обоих языках.

### Миграция

- Проекты не требуют миграции: изменилась только разметка списков на восьми страницах документации. Сайт документации собирается из тех же исходников; API, конфигурация, формат ресурсов и сохранения не затронуты.

## 2026.1.141-dev - 2026-11-28

### Добавлено

- Добавлены TrueType-гарнитуры через FreeType. `Game.BindFont` принимает упорядоченный список fallback-гарнитур (заменяя сигнатуру с путём, см. «Удалено»), размер в пикселях, `FontOptions` и диапазоны предзагрузки; остальные буквы растризуются по требованию. TrueType-раскладка выполняется по одному glyph на codepoint с простым кернингом, без complex shaping.
- Встроенный шрифт по умолчанию. `FontManager::BindDefaultFont(bool skip_if_loaded)` привязывает `FontDefaults::Default` (`Fonts/FOnline-Regular.ttf`) размером `FontDefaults::DefaultPixelSize` (`10`) к `FontType::Default` с обычным хинтингом, контуром в один пиксель для `FontFlag::Bordered`, диапазонами предзагрузки `32-126`, `160-255` и `1024-1279` и `AtlasType::IfaceSprites`. Конструкторы `ClientEngine` и `MapperEngine` вызывают его сразу после `LoadDefaultSprites`, а `Updater` вызывает его вместо прежней привязки `.fofnt`, поэтому голый исполняемый файл рисует текст до запуска любого скрипта. Уже привязанный слот не трогается, а скрипт, привязывающий `FontType::Default`, заменяет шрифт. Лицо лежит в пакете Embedded (`Resources/Embedded/Fonts/FOnline-Regular.ttf`, 726636 байт, около 290 КБ в сжатом виде, 2922 глифа, включая знак рубля); проект переопределяет его, поставляя собственный `Fonts/FOnline-Regular.ttf` в пакете ресурсов, предоставляющем этот путь, или привязывая другие лица через `Game.BindFont`. `ResourceUsage` перечисляет лицо как используемый ресурс `Engine default font`.
- Цветные TrueType-лица. FreeType собран с `TT_CONFIG_OPTION_COLOR_LAYERS`, поэтому лицо со слоями `COLR` версии 0 поверх палитры `CPAL` (`FontFace::IsColored()`) растеризуется с `FT_LOAD_COLOR | FT_LOAD_NO_HINTING`, всегда со сглаживанием; опции `Monochrome`, `Hinting`, `ForceAutoHint` и `Embolden` к нему не применяются. `RasterizedGlyph::Colors` несёт цвета с прямой альфой, лист глифов их сохраняет (обычные глифы остаются нейтральным серым 128, который шейдер шрифта удваивает в цвет текста), а вариант с обводкой сохраняет цвета глифов под обводкой.
- `BuildTools/bitmap_font_to_ttf.py` преобразует дескриптор `.fofnt` с изображением или бинарный BMFont v3 `.fnt` в TrueType-лицо. Один пиксель bitmap равен 100 единицам шрифта, а родной размер — `LineHeight + YAdvance` (вне диапазона 1..255 отклоняется). Одноцветный шрифт встраивает 8-битный страйк `EBDT`/`EBLC` в родном размере, который FreeType рисует пиксель в пиксель, и контуры, трассированные по покрытию глифов, для всех остальных размеров, а пустая программа `prep` не даёт FreeType автоматически хинтовать лицо; многоцветный шрифт становится слоями `COLR` v0 поверх `CPAL`, по одному слою на каждый различный цвет пикселя. Результат побайтово одинаков между запусками. `--check` преобразует в памяти и завершается ошибкой, когда выходной файл отсутствует или отличается от свежего преобразования. Нужны `fontTools`, Pillow, `numpy` и `potracer` (закоммиченные лица получены с fontTools 4.68.0, Pillow 12.3.0, numpy 2.5.1, potracer 0.0.4); `BuildTools/tests/test_bitmap_font_to_ttf.py` покрывает синтетические одноцветный и двухцветный шрифты, детерминизм, `--check` и `--style`, а workflow `validate` ставит эти версии и запускает его.
- Исходные bitmap-источники поставляемых лиц (`Default`, `Big`, `Fat`, `Thin`, `Special`, `OldDefault`, `Numbers`, `BigNumbers`, `SandNumbers` в виде `.fofnt` и `.png`) хранятся вне Engine, в репозитории `fonline-historical-stuff` (папка `FontSources`); это указатель для происхождения, а не зависимость сборки, и ни один путь Engine на них не ссылается. `.gitattributes` помечает `*.ttf` как бинарные, а `*.fofnt` как текст с LF.
- Сгенерированные лица: `Resources/Embedded/Fonts/FOnline-Regular.ttf` и `Resources/Core/Fonts/FOnline-Big.ttf`, `FOnline-Fat.ttf`, `FOnline-Thin.ttf`, `FOnline-Special.ttf`, `FOnline-Old.ttf`, `FOnline-Numbers.ttf`, `FOnline-BigNumbers.ttf` и `FOnline-SandNumbers.ttf`; три числовых лица цветные.
- Контракт font-format (`BuildTools/FontFormatInterface.json`, `BuildTools/docs_font_format.py`) получает правила авторинга для конвертера и его `--check`, выводимые из кода привязку шрифта по умолчанию, значение ёмкости Embedded по умолчанию, флаги загрузки цветных лиц и перечень поставляемых лиц, а также записи `font-format.binding.default-font`, `.default-font-override`, `.embedded-capacity`, `.truetype-only`, `.format.truetype-colored`, `.format.bitmap-source`, `.rendering.colored-glyphs` и `.validation.converter-current`. Сгенерированная модель содержит 45 записей на семи страницах, а каждое новое описание переведено на русский.
- Animation Viewer рисует локальные стрелки X (красная), Y (зелёная) и Z (синяя) каждой отмеченной кости и привязки, поэтому видны направление выброса привязанного эффекта (его локальная Y) и наклон кости, а кости, которые есть только у присоединённой модели (кость дыма печки), показывает в разделе `Bones of attached models` вместе с их привязками, а не теряет из дерева. `ModelInstance::GetBoneSpriteAxes` и `ModelAttachPoint::SpriteAxes` возвращают систему координат сустава в пикселях спрайта (`ModelAxisTips`).

### Изменено

- Парсер метаданных native codegen (`BuildTools/codegen.py`, `docs_api.py`) читает описание поля struct у `ExportValueType` из комментария в конце строки члена или из строк комментария прямо над ним, помимо строк `// fieldName: description` перед тегом, которые остаются единственной формой для alias и strong type. Описание одного поля в обеих формах является ошибкой. `FontOptions` использует форму с комментарием у члена. Только документация: хеш совместимости не меняется.
- Engine рисует текст только TrueType-лицами. В `FontManager` не осталось загрузчика bitmap-шрифтов, масштабирования при привязке и преобразования в серый, а поля `BakeScale`/`MakeGray` шрифта удалены.
- `Baking.RawCopyFileExtensions` по умолчанию равен `ttf ogv json ini` (было `fofnt bmfc fnt ttf ogv json ini`). Пять примеров `.fomain` и три примера `generate_config.py` используют `ttf acm ogg wav ogv json ini`. `RawCopyBaker` больше не определяет изображение, названное в дескрипторе шрифта, как зависимость ресурса.
- `FO_EMBEDDED_DATA_CAPACITY` по умолчанию равен `400000` (было `200000`) в `BuildTools/cmake/stages/Init.cmake` и `BuildTools/cmake/ProjectInterface.json`, чтобы пакет Embedded вмещал шрифт по умолчанию. Сгенерированный справочник CMake и README BuildTools обновлены.
- `Game.BindFont` сохраняет единственную экспортируемую перегрузку и сгенерированный идентификатор символа `script.method.client.Game.BindFont`, но сигнатура меняется с `(FontType font, string fontFname, float32 defaultScale = 1.0f)` на `(FontType font, string[] faceFnames, int32 pixelSize, FontOptions options, int32[] preloadRanges)`. В API добавляются enum `FontHinting` и тип-значение `FontOptions`, поэтому инвентарь `ApiContract` native-codegen меняется с `SymbolCount=2622` на `2634` с новым `InventorySha256`.
- Примеры скриптов `ContentShowcase` и `MinimalMultiplayer` больше не привязывают шрифт по умолчанию сами.
- Руководство по шрифтам, справочник, страницы отрисовки, клиента, запекания, тестирования и инструментов на обоих языках описывают конвейер только на TrueType.
- Нативные тестовые стенды, строящие клиент, Mapper или updater, добавляют шрифт по умолчанию через `AddDefaultFont()`, а фикстурный шрифт скриптов — TrueType-лицо.

### Удалено

- Загрузчик текстовых дескрипторов `.fofnt` (`FontManager::BindFoFont`), загрузчик бинарного BMFont v3 `.fnt` (`FontManager::BindBmfFont`), `FontManager::BuildFont` и помощники масштабирования и серого при привязке (`BakeFontScale`, `ResolveFontScale`).
- Скриптовая перегрузка `Game.BindFont(FontType font, string fontFname, float defaultScale = 1.0)`; остаётся только `Game.BindFont(FontType font, string[] faceFnames, int pixelSize, FontOptions options, int[] preloadRanges)`.
- `FontDefaults::Updater` (`Fonts/Default.fofnt`); его заменяют `FontDefaults::Default` и `FontDefaults::DefaultPixelSize`.
- `RawCopyBaker::CollectResourceDependencies` и его сбор зависимостей изображений шрифтов; записи `fofnt`, `bmfc` и `fnt` в значении `Baking.RawCopyFileExtensions` по умолчанию.
- Поставляемые файлы `Resources/Core/Fonts/`: `Default.fofnt`, `Default.png`, `Big.fofnt`, `Big.png`, `BigNumbers.fofnt`, `BigNumbers.png`, `Fat.fofnt`, `Fat.png`, `Numbers.fofnt`, `Numbers.png`, `OldDefault.fofnt`, `OldDefault.png`, `SandNumbers.fofnt`, `SandNumbers.png`, `Special.fofnt`, `Special.png`, `Thin.fofnt`, `Thin.png` (вынесены из Engine, вместе с копиями `Default.fofnt` и `Default.png` из `Embedded`, в репозиторий `fonline-historical-stuff`, папка `FontSources`, как источники конвертера), а также `CourierNewSmall.fnt`, `CourierNewSmall_0.png`, `CourierNewSmall.bmfc`, `DefaultExt.fnt`, `DefaultExt_0.png`, `Settings.bmfc` (удалены без преобразования: Courier New — коммерческий шрифт, а `DefaultExt` дублировал `Default`).
- Коллекции `fofnt_fields` и `bmfont_rules` модели font-format и сгенерированные страницы `fofnt.md` и `bmfont.md` в `Docs/en/reference/font-format/`, `Docs/ru/reference/font-format/` и `Docs/generated/font-format/`.

### Исправлено

- Юнит-тесты Engine снова проходят после изменений триггеров и TrueType: фикстуры карт триггеров компилируют собственный байткод скриптов, а скрипт клиентского движка передаёт список шрифтов в `Game.BindFont` в пробе отклонения.
- В тесте инвентаря helper CLI учтён параметр `--require-yaml-front-matter`: закреплённое в нём число аргументов относилось к предыдущей ревизии и останавливало задание документации.
- Базовая линия exception-safety обновлена под изменения триггеров карты, Animation Viewer, переключателя анализаторов и шрифтов TrueType: удалённые и изменившие сигнатуру функции перенесены или выведены заново, каждая новая функция несёт свой уровень.
- Исходники триггеров карты и согласования движения отформатированы `format-source`.
- Задание форматирования снова проходит: три комментария уложены в две строки, поиск групп триггеров выбирает два списка по индексу вместо перебора сырых указателей, а тест движения помечает подписку идентификатором триггера вместо приведения обёртки к сырьевому указателю.
- Шрифты TrueType попадают во встроенный пакет MechanicsSandbox: его генератор всё ещё перечислял снятые растровые форматы шрифтов, поэтому клиент примера не мог привязать шрифт по умолчанию.

### Миграция

- Перегенерируйте bindings и metadata: `Game.BindFont` принимает только сигнатуру со списком гарнитур (overload с путём удалён ниже) под тем же стабильным ID. Проверьте покрытие `ttf` в ресурсных пакетах и перепеките их: `Baking.RawCopyFileExtensions` теперь включает это расширение по умолчанию. Преобразование сохранений и сетевого протокола не требуется.
- Базовая версия master `2026.1.140-dev` до следующей версии master. Удаляемые контракты доступны с `2022.1.0.wip`. Применяйте эту запись к проекту один раз, в порядке ниже. Затронутые роли: нативный код и скрипты (AngelScript и Managed C#) Client, Mapper и updater, конфигурация Baker, нативные расширения и нативные тестовые стенды, пакеты ресурсов и файлы `.fomain`. Код только сервера и сохранённые данные не затронуты.
- Обнаружение. Ищите в скриптах проекта, нативных исходниках, файлах `.fomain` и генераторах, авторском содержимом и списках ресурсов: `rg -n "BindFont\s*\(" Scripts SourceExt`; `rg -n -i "\.fofnt|\.fnt\b|\.bmfc|BindFoFont|BindBmfFont|FontDefaults::Updater|Fonts/Default" .`; `rg -n "RawCopyFileExtensions" -g "*.fomain" -g "generate_config.py" .`; `rg -n "FO_EMBEDDED_DATA_CAPACITY" .`; `git ls-files | rg "\.(fofnt|fnt|bmfc)$"`. Проект, не совпавший ни с одним из них и не поставляющий путь `Resources/Core/Fonts` по имени, не использует удалённые контракты. Динамические пути шрифтов (запись `ResourceSet.Files` в `.foinfo`, строка конфигурации) находит тот же поиск по `Fonts/`.
- `Game.BindFont(font, path, defaultScale)` удалён. В перегенерированном API такой перегрузки нет, поэтому каждый вызов с путём (два или три аргумента) обрывается при компиляции или запекании скрипта: AngelScript сообщает, что ни одна сигнатура `Game::BindFont` не подходит под вызов, а Managed C# — что нет перегрузки `BindFont`, принимающей эти аргументы (CS1501 или CS1503). Старое поведение ни во что не компилируется. До и после (слот `Big`, рисуемый в 0.8 от родного размера 26 пикселей, и слот по умолчанию):

  ```angelscript
  // Before
  Game.BindFont(FontType::Default, "Fonts/Default.fofnt");
  Game.BindFont(FontType::Big, "Fonts/Big.fofnt", 0.8f);

  // After: the Default line is deleted (the Engine binds it); the face path is a TrueType face from the table below,
  // the pixel size is the native size times the old scale (26 * 0.8 = 20.8, rounded to 21), the other arguments are neutral
  int[] ranges = {32, 126, 160, 255, 1024, 1279};
  string[] big = {"Fonts/FOnline-Big.ttf"};
  Game.BindFont(FontType::Big, big, 21, FontOptions(), ranges);
  ```

  ```csharp
  // After (Managed C#; the regenerated project API is authoritative for the exact parameter types)
  Game.BindFont(FontType.Big, new[] { "Fonts/FOnline-Big.ttf" }, 21, new FontOptions(), new[] { 32, 126, 160, 255, 1024, 1279 });
  ```

  Допустимые входные значения сохраняют смысл: значение слота, атлас (`AtlasType::IfaceSprites`) и семантика повторной привязки (заменяет слот, очищает кэшированные раскладки) не меняются. Параметра масштаба эквивалента нет: привязывайте в желаемом размере в пикселях. Лицо, преобразованное из bitmap, точно в родном размере и масштабируется трассированными контурами в других размерах (цветное лицо масштабирует свою пиксельную сетку), поэтому прежнее уменьшение по площади и новая отрисовка различаются, и каждый слот с масштабом нужно проверить визуально. Передавайте диапазоны предзагрузки для каждой кодовой точки, которую слот не должен растеризовать лениво, и `FontOptions()`, если не нужны хинтинг, ширина обводки (`FontFlag::Bordered` теперь требует `OutlineWidth` больше нуля) или кернинг.
- Поддержка `.fofnt`, `.fnt` и `.bmfc` в runtime удалена; поставляемые лица заменены. Нативный код, вызывавший `FontManager::BindFoFont` или `BindBmfFont`, не компилируется: привязывайте TrueType-лицо через `FontManager::BindTrueTypeFont`. Путь `.fofnt` или `.fnt`, переданный в список лиц, обрывает привязку: `Font file not found`, если файл не доставлен (по умолчанию он больше не копируется raw-copy), и `FreeType could not open the font`, если доставлен. Лица-заменители с родными размерами в пикселях (привязывайте в этом размере, чтобы воспроизвести прежнюю компоновку):

  - `Fonts/Default.fofnt` (копии в Core и Embedded) становится `Fonts/FOnline-Regular.ttf`, родной размер 10, в пакете Embedded, и привязывается Engine;
  - `Fonts/Big.fofnt` становится `Fonts/FOnline-Big.ttf`, 26; `Fonts/Fat.fofnt` становится `Fonts/FOnline-Fat.ttf`, 20 (проектный масштаб `0.8` — размер 16 пикселей); `Fonts/Thin.fofnt` становится `Fonts/FOnline-Thin.ttf`, 28; `Fonts/Special.fofnt` становится `Fonts/FOnline-Special.ttf`, 12; `Fonts/OldDefault.fofnt` становится `Fonts/FOnline-Old.ttf`, 12;
  - `Fonts/Numbers.fofnt`, `Fonts/BigNumbers.fofnt` и `Fonts/SandNumbers.fofnt` становятся цветными `Fonts/FOnline-Numbers.ttf` (17), `Fonts/FOnline-BigNumbers.ttf` (24) и `Fonts/FOnline-SandNumbers.ttf` (13); цветное лицо рисуется собственными цветами, умноженными на цвет текста, а нейтральный серый цвет текста (128, 128, 128) показывает их как задумано;
  - у `CourierNewSmall.fnt`, `DefaultExt.fnt` и обоих файлов `.bmfc` замены нет. Поставляйте TrueType-лицо с подходящей лицензией для слота с моноширинным или расширенным набором глифов либо преобразуйте собственный bitmap-шрифт. Проект, владеющий bitmap-шрифтами, запускает `python BuildTools/bitmap_font_to_ttf.py SOURCE.fofnt OUTPUT.ttf --family "Name"` (бинарный BMFont `.fnt` тоже принимается) и запускает ту же команду с `--check` с этим источником в своей валидации, храня источники вне каждого пакета ресурсов. Собственные bitmap-источники Engine в дереве Engine не лежат (см. «Добавлено»).
- `FontDefaults::Updater` удалён. Нативный код, называвший его, не компилируется; используйте `FontDefaults::Default` (`Fonts/FOnline-Regular.ttf`) и `FontDefaults::DefaultPixelSize`, смысл которых — шрифт движка по умолчанию в пакете Embedded. Нативные тестовые стенды и любой код, строящий `ClientEngine`, `MapperEngine` или `Updater` над собственным источником ресурсов, должны предоставлять `FontDefaults::Default`: конструкторы привязывают его, а отсутствующее лицо бросает `Font file not found`.
- Значение `Baking.RawCopyFileExtensions` по умолчанию изменено. `.fomain` или генератор, явно задающий значение, сохраняет его, поэтому удаляйте `fofnt`, `bmfc` и `fnt` только когда такие файлы не поставляются; `ttf` оставьте. Проект, полагавшийся на значение по умолчанию для доставки `.fofnt`, `.bmfc` или `.fnt`, больше их не получает, что и задумано. При `Baking.FilterResources` изображение шрифта больше не сохраняется через упоминание его дескриптора: дескриптор не разбирается.
- Значение `FO_EMBEDDED_DATA_CAPACITY` по умолчанию увеличено до `400000`. Проект, явно задающий `FO_EMBEDDED_DATA_CAPACITY` или хранящий его в кэше, сохраняет своё значение и должен убедиться, что сжатый пакет Embedded (около 290 КБ со шрифтом по умолчанию) в него помещается; при сохранении шрифта по умолчанию используйте кратное `10000` значение не меньше `400000`. После изменения выполните повторную конфигурацию.
- Порядок шагов: обновите скрипты, нативный код, файлы `.fomain` и генераторы, как выше; преобразуйте или замените собственные bitmap-шрифты проекта и запустите `--check` конвертера; перенастройте проект (значение ёмкости по умолчанию и изменённое значение настройки по умолчанию — входы конфигурации и codegen); перегенерируйте API скриптов, управляемые привязки и метаданные; пересоберите Client, Mapper, Baker, нативные расширения и модульные тесты; принудительно перезапеките и разверните ресурсы сервера и клиента из одного запекания (`ForceBakeResources`); переупакуйте. Откатывайте бинарные файлы и ресурсы вместе.
- Сохранённые данные: нет. Не вводятся ни свойства сущностей, ни операции `MigrationRule`, ни преобразование сохранённых документов или сохранений.
- Совместимость: ручной маркер `MigrationRule Version` этим изменением не повышается и остаётся `0.0.90`. Не меняются ни сетевые сообщения, ни сериализация, ни схема ресурсов (`SpriteResource` v3 и контейнер raw-copy-ресурсов не меняются), ни формат updater, ни Managed ABI (`9`), ни ABI хоста клиентского runtime (`3`). Удалённый экспорт скрипта и изменённое значение `Baking.RawCopyFileExtensions` по умолчанию хешируются codegen в `FO_COMPATIBILITY_VERSION`, поэтому клиент, сервер и набор ресурсов, собранные до и после изменения, отвергают друг друга без ручного повышения. Разворачивайте соответствующие бинарные файлы и ресурсы вместе.
- Приёмка: скрипт, по-прежнему вызывающий удалённую перегрузку, не компилируется и не запекается до начала игры; проект без использования шрифтов сохраняет результаты и получает шрифт по умолчанию; перенесённые слоты привязываются, измеряют и рисуют в выбранных размерах в пикселях. Запустите проверки шрифтов и документации (`python BuildTools/docs_font_format.py --check`, `python BuildTools/tests/test_docs_font_format.py`, `python BuildTools/tests/test_bitmap_font_to_ttf.py`), нативные модульные тесты и визуальную проверку клиента: обычный, обведённый, цветной и локализованный текст для каждого привязанного слота. Нативная сборка и визуальные проверки — отдельные gate, а не эта документационная запись.
- У `ModelAttachPoint` появился член `SpriteAxes` перед `ParentIndex`; нативный код, который собирает структуру позиционной или упорядоченной designated-инициализацией, добавляет член. Скрипты, форматы контента, API среды выполнения и маркер совместимости не меняются.

## 2026.1.140-dev - 2026-11-27

### Добавлено

- Добавлена настройка `ManagedScript.DisableAnalyzers`, по умолчанию `False`. При `True` сгенерированный проект скриптов получает `RunAnalyzers=false`: компиляция скриптов не запускает ни один Roslyn-анализатор (правила `CA*` SDK, правила `IDE*`, включённые в сборку, анализаторы проекта и пакеты анализаторов), и их диагностики перестают гейтить bake. Проект меняет этот гейт на время сборки: в измеренной сборке скриптов Last Frontier одно правило занимает около 96% компиляции, а пропуск анализа сокращает одну конфигурацию примерно с 16 минут до менее минуты. Managed host не анализируется никогда, а смена значения перегенерирует проект скриптов, поэтому скрипты перекомпилируются в обе стороны.

### Миграция

- Проекты не требуют миграции. Значение по умолчанию `False` ничего нового не добавляет, поэтому существующие сборки анализируются как раньше. Проект, который выставил `ManagedScript.DisableAnalyzers = True` ради быстрого локального профиля, обязан держать отдельный гейт, анализирующий скрипты, например шаг CI с запуском анализаторов или релизный sub-config, возвращающий `False`, потому что bake с `True` не сообщает диагностик анализаторов.

## 2026.1.139-dev - 2026-11-26

### Добавлено

- Добавлен отдельный бенчмарк `StaticTriggerWalkStepCost`: он проводит существо со следом 0 и 2 по открытой земле, полосам в 360 и 3600 клеток, цепочке одинаковых и цепочке разных соприкасающихся предметов и ряду крупных одинаковых блоков и печатает строки `TRIGGER_STEP_COST` в наносекундах на шаг.

### Исправлено

- Триггеры карты срабатывают по всему следу существа. `Map::VerifyTrigger()` смотрел только на клетку под центром существа, поэтому техника и другое существо с `Multihex` больше 0 не могли задеть предмет, чьи клетки лежат в следе, но не под центром, например полосу выхода на глобальную карту у клеток, куда след войти не может. Теперь вход в триггер происходит, когда любая клетка следа легла на него, а прежде ни одна не лежала, а выход — когда на нём не осталось ни одной клетки следа; одинаковые триггеры, соприкасающиеся клетками (тот же прототип и те же свойства, кроме `Hex` и `MultihexMesh`), считаются одним триггером. Это относится и к статическим, и к динамическим триггерам.

### Миграция

- Миграция данных проектов не требуется. `OnStaticItemWalk`, `TriggerScript` и `OnCritterWalk` теперь срабатывают по триггеру, а не по клетке: шаг между двумя клетками одного триггера или между одинаковыми соприкасающимися триггерами больше не даёт выход с последующим входом, а существо с `Multihex` больше 0 получает триггеры в любой точке следа, а не только под центром. Проверьте обработчики, которые считают входы по клеткам или полагают, что `cr.Hex` лежит на триггере, и контент, где триггер стоит в следе существа, который его запускать не должен. Публичный API, маркер совместимости и формат ресурсов не изменились.

## 2026.1.138-dev - 2026-11-26

### Добавлено

- В `BuildTools/markdown_links.py` добавлен параметр `--require-yaml-front-matter`: он сообщает о значении front matter, содержащем `: ` вне кавычек, — именно такую форму YAML читает как вторую пару ключа и значения; дефект находится до сборки сайта. Задание форматирования движка включает его.

### Исправлено

- Английский и русский заголовки страницы качества проекта взяты в кавычки, поэтому их front matter разбирается и сайт документации собирается.
- Фикстура набора ресурсов в модульном тесте ConfigBaker собирается с шаблоном включения метаданных, переданным аргументом форматирования.
- Комментарий `Map::IsHexOffsetSettled` сокращён до двух строк, чтобы аудит комментариев проекта-внедрения его принимал.
- Базовая линия exception-safety обновлена под закрепление смещения гекса: семь изменённых тел сохраняют `Basic` с текущим хешем тела, `Map::IsHexOffsetSettled` классифицирован как `Strong`, поэтому `exception-safety --require-classified` снова проходит.
- Конфигурации четырёх публичных примеров (`MechanicsSandbox`, `MinimalMultiplayer`, `ContentShowcase`, `PackagingMatrix`) перегенерированы их генераторами и несут новое значение `ServerNetwork.MaxPropertyDataSize` по умолчанию — 8 байт.

### Миграция

- Миграция проекта не требуется: изменились только документация, параметр проверки документации, комментарий, сгенерированные конфигурации примеров, базовая линия exception-safety и код тестов. Включайте `--require-yaml-front-matter` там, где генератор сайта разбирает front matter; сообщённое значение нужно взять в кавычки.

## 2026.1.137-dev - 2026-11-26

### Исправлено

- Сервер приводит смещение гекса остановленного криттера к своему гексу. Криттер, остановленный между двумя шагами (смерть, прерывание), сохранял отставание плана, которое может заходить в соседний гекс, а следующий план наследовал его как конечное смещение. Клиент при завершении плана переносит такое смещение на соседний гекс, поэтому остановленный криттер, особенно труп после скольжения при смерти, рисовался и брался в работу на гекс дальше от того гекса, по которому сервер проверял дистанцию. `StopCritterMoving` теперь сбрасывает смещение, выходящее за свой гекс, а план, закончившийся с таким смещением, отправляет клиентам итоговую позицию
- В трассу `MOVESYNC` добавлены смещения гекса: `start_off`/`end_off` у `move_start` и `move_recv`, `off` у `stop`, серверного `send kind=pos` и `pos_recv`, `off_before`/`off_after` у `arrive`

### Миграция

- Проекты не требуют миграции. Криттер, остановившийся между двумя шагами, теперь сохраняет смещение внутри своего гекса, поэтому проект, читавший прежнее смещение остановленного криттера, увидит `0,0` вместо значения, заходившего в соседний гекс. Строки трассы `MOVESYNC` получили новые поля; разборщики пар `key=value` не затронуты.

## 2026.1.136-dev - 2026-11-26

### Изменено

- Значение по умолчанию `ServerNetwork.MaxPropertyDataSize` снижено с 65536 до 8 байт, размера самого большого скалярного значения свойства. Клиентская запись свойства с большим объявленным размером отклоняется как некорректный frame до чтения остальной части сообщения, поэтому по умолчанию клиент не может передать большой объём данных через доступное для записи свойство. `0` по-прежнему оставляет только `ServerNetwork.MaxMessageSize`.

### Миграция

- Проект, в котором клиент может записывать строку, массив, словарь или структуру крупнее 8 байт, должен задать в главном конфиге `ServerNetwork.MaxPropertyDataSize` не меньше самой большой такой записи; проекту, где клиент пишет только скаляры, изменения не нужны. Чтобы предел оставался как можно строже, задайте размер самого большого клиентского свойства. Поставляемые примеры задают настройку явно.

## 2026.1.135-dev - 2026-11-25

### Исправлено

- При копировании JSON-ответов в тестах AiControl сохраняется объект, поэтому проверки протокола, команд и остановки проверяют реальные ответы.
- Выравнивание справки подкоманд native safety audit согласовано между поддерживаемыми версиями Python; справочник helper CLI перегенерирован.

### Миграция

- Миграция проектов не требуется: изменены только тесты и оформление справки CLI; поведение и синтаксис команд не изменились.

## 2026.1.134-dev - 2026-11-25

### Исправлено

- Рукопожатие поставляемого libmongoc и запрос пользовательского callback в OIDC явно сравнивают указатели с `NULL`, чтобы сборка сервера под Windows проходила с MSVC 19.52. После исправления валидатора BSON оба преобразования всё ещё останавливали эту сборку с `C4047`.
- В девяти комментариях `BuildTools` и примера стенда скриптовых тестов сняты точки в конце, чтобы аудит комментариев проекта-внедрения снова проходил.

### Миграция

- Миграция проекта не требуется. Рукопожатие сообщает об оркестраторе Kubernetes только при заданном `KUBERNETES_SERVICE_HOST`, а кэш OIDC сообщает о пользовательском callback только когда он установлен, как и на остальных компиляторах. API времени выполнения, маркер совместимости и формат ресурсов не меняются.

## 2026.1.133-dev - 2026-11-25

### Добавлено

- Добавлен раздел документации «Жизненный цикл проекта» (`Docs/en/how-to/project/`, русское зеркало в `Docs/ru`) для игровой команды, встраивающей Engine: [Жизненный цикл проекта](../how-to/project/index.md), подготовка рабочей станции, создание репозитория, руководство по рабочему пространству VS Code для расширений FOnline Tools и отладчика AngelScript, проверки качества, тесты проекта, непрерывная интеграция, миграции данных, версии и выпуски и необязательный шаблон сопровождения с ИИ-агентами. Добавлены [устранение проблем настройки проекта](../troubleshooting/setup.md), [файлы журналов среды выполнения и инструментов](runtime/log-files.md), [выбор бэкенда скриптов](../explanation/scripting-runtime/choosing-a-backend.md), [выбор представления игровых данных](../explanation/entity-and-property-model/choosing-a-representation.md) и страница для разработчиков инструментов [сопровождение расширений VS Code для FOnline](../contributing/tooling/vscode-extensions.md). Руководство [обновление Engine во встраивающем проекте](../how-to/migration/engine-upgrade.md) дополнено командами Git, фиксирующими три идентичности Engine, перечнем записей changelog для пропущенного диапазона, поиском влияния на потребителей, рекомендациями по разбиению длинных диапазонов и скелетом плана обновления.
- Добавлены `BuildTools/find-python.sh` и `BuildTools/find-python.cmd`. Обёртки BuildTools (`build`, `validate`, `toolset`, `format-source`, `setup-mono`, `setup-env`) используют их, чтобы выбрать интерпретатор, удовлетворяющий новому минимуму версии Python.
- Добавлен `npm test` в `BuildTools/fonline-tools` и `BuildTools/angelscript-debugger`: тесты разбора облегчённого JSON для FOnline Tools и тесты выбора цели для отладчика рядом с существующими тестами адаптера.
- Добавлены три задачи AI-оценки для сценариев VS Code, настройки проекта и обновления Engine и шесть записей реестра внешних проектов.
- Добавлены принадлежащие Engine инструменты для игровых проектов; у каждого есть документированная точка расширения для проекта, тесты и страница в разделе [Жизненный цикл проекта](../how-to/project/index.md): `BuildTools/markdown_links.py` (проверка ссылок и якорей Markdown, её же использует `docs_validate.py`), `BuildTools/format_content.py` и `buildtools.py format-content` (форматирование `.fomain`, прототипов и по желанию `.fos` с отказом при любом изменении смысла), `BuildTools/fo_formats.py` (читатели конфигурации, пакетов ресурсов, унаследованных прототипов, текстовых пакетов и тегов `MigrationRule`, точные относительно Engine), `BuildTools/migration_guard.py`, `BuildTools/native_source_audit.py` (аудиты аллокаторов, умных указателей и локальных переменных) и `BuildTools/native_safety_audit.py` (охват сущностей и безопасность исключений) с baseline движка в `BuildTools/audit_baselines/`, `BuildTools/check_script_bindings.py`, `BuildTools/check_angelscript_hygiene.py` и режим `--comments` в `check_native_source_layout.py`, `BuildTools/check_text_packs.py`, `BuildTools/move_sync_analysis.py`, `buildtools.py managed-project-path`, `BuildTools/project_version.py`, `release_preflight.py`, `artifact_checksums.py`, `engine_upgrade_report.py` и ядро MCP-адаптера `BuildTools/ai_control_mcp` с регистрацией проектных инструментов.
- Добавлены анализаторы контрактов движка `FOENTRY001`-`FOENTRY003`, `FOVERIFY001`-`FOVERIFY003` и `FOSTATIC001` в `FOnline.Analyzers` с приёмочной пробой и проверкой соответствия CoreScripts.
- Добавлен копируемый пример обвязки скриптовых тестов `Examples/GameplayTestHarness/ScriptTests` для AngelScript и Managed C# с фиксированным контрактом маркера `[Testing] COMPLETE status=...` для `gameplay_test_runner.py`.
- Стадия Applications копирует `<DEV>_BakerLib` рядом с каждым исполняемым файлом клиента и сервера, выполняющим предварительную сборку ресурсов при запуске. `CopyTargetRuntimeToTarget` прерывает configure при повторном запросе той же пары, а он и `CopyRuntimeToTarget` стали документированными helper-командами проекта.
- Добавлен необязательный нативный listener AiControl для клиентов разработки (`FO_AI_CONTROL`, по умолчанию выключен; нативный код проверяет производное определение компиляции `FO_HAVE_AI_CONTROL`, равное `1` только в Windows, Linux и macOS): `AiControlListener` принадлежит клиентской среде выполнения, слушает loopback по умолчанию, отказывается от не-loopback хоста без непустого токена, ограничивает очереди и строки и позволяет проекту регистрировать обработчики команд через `RegisterCommandHandler`; они выполняются раз за кадр перед `OnLoop`, между скриптовыми вызовами, а `Game.AiControlPullCommand` берёт только команды, которые не забрал ни один обработчик. Клиентский скриптовый API получил `Game.AiControlAvailable`, `AiControlStart`, `AiControlStop`, `AiControlIsRunning`, `AiControlPullCommand`, `AiControlSetObservation`, `AiControlPushEvent`, `AiControlCompleteCommand` и `AiControlGetStatus`. У `tcp_server::listen` появился параметр `reuse_addr`, у `tcp_socket` — `set_nonblocking`.
- Добавлены `Game.LoadImage` и серверный тип `ServerImage` (`GetSize`, `GetColor`) для чтения пикселей собранных однокадровых изображений.
- Добавлен раздел документации «Создание игровых механик» (`Docs/ru/how-to/mechanics/`, английский оригинал в `Docs/en`): указатель, рецепты [постоянного состояния персонажа](../how-to/mechanics/persistent-state.md), [проверяемого запроса действия](../how-to/mechanics/validated-action.md) и [временного эффекта, переживающего перезапуск](../how-to/mechanics/timed-effect.md), а также сквозная страница [о блокировке нескольких сущностей для одного действия](../how-to/mechanics/cover-transactions.md). Каждый рецепт описывает, чем владеет движок, что переживает перезапуск и какие ловушки есть, и цитирует только код, который запускает его песочница.
- Добавлен `Examples/MechanicsSandbox`: AngelScript-пример с модулем на каждый рецепт, тестами harness, двухфазным сценарием перезапуска на JSON-базе, проверкой validated action с настоящим headless-клиентом и формами Managed C#, которые проверяются тестами соответствия, но не компилируются. Добавлен `BuildTools/mechanics_recipes.py` (помощник `helper-cli.mechanics-recipes`, `--check`): он проверяет манифест рецептов, структуру страниц, русские зеркала, дословные фрагменты кода и символы API по `Docs/generated/api.json`. `validate.yml` запускает `test_mechanics_recipes.py` и `test_mechanics_sandbox.py`.
- Добавлены три задачи AI-оценки для рецептов временного эффекта, проверяемого действия и транзакции cover и четыре записи внешних свидетельств о происхождении рецептов.
- `native_safety_audit.py exception-safety` проверяет функции без зоны. Аудит сканирует каждое определение без зоны, префикса экспорта и строки baseline и называет те, где есть `throw`, `FO_VERIFY_AND_THROW`, `FO_STRONG_ASSERT`, `FO_VALIDATE_ENTITY`, `numeric_cast` или `safe_alloc`, либо вызов функции, которую baseline классифицирует как `Strong`, `Basic` или `None`. Список выводится как предупреждение; новый параметр `audit --require-classified` превращает его в ошибку, а новый параметр `update --add-markerless` добавляет неклассифицированные строки для названных функций. Workflow `validate` движка запускает аудит с `--require-classified`.
- В workflow `validate` движка добавлена job `examples`. На `ubuntu-24.04` и `windows-2025` она связывает каждый пример с рабочей копией, запускает `Examples/MinimalMultiplayer/validate.py` и `Examples/MechanicsSandbox/validate.py` (конфигурация, сборка, принудительное запекание и smoke-сценарии) и выгружает отчёты smoke упавшего варианта; `job: examples` выбирает её вручную.
- В раздел [Создание игровых механик](../how-to/mechanics/index.md) добавлено ещё семь рецептов, каждый проверен в рантайме в `Examples/MechanicsSandbox` и снабжён формой Managed C#: [поведение предмета, выбираемое данными](../how-to/mechanics/data-driven-item.md), [экипировка в слот по одному общему правилу](../how-to/mechanics/equip-slot.md), [производные характеристики](../how-to/mechanics/derived-stats.md), [положить и взять между персонажем и контейнером](../how-to/mechanics/container-transfer.md), [триггер, отправляющий персонажа на другую карту](../how-to/mechanics/map-transition.md), [патрулирование NPC с наблюдением](../how-to/mechanics/npc-patrol.md) и [прерываемое длительное действие](../how-to/mechanics/long-action.md). В песочнице появилось 24 сценария (всего 32): пары перезапуска, отрицательные контроли и проверки подделанного ввода через настоящий headless-клиент, а также третий слот персонажа, включаемый через `Critter.CritterSlotEnabled`. Добавлены две задачи AI-оценки для них.
- Добавлена настройка `Mapper.SparkEditorSource`. Она называет raw-источник `.spark`, который Mapper при запуске открывает прямо в редакторе частиц SPARK; имя, не входящее в проиндексированные raw-источники, завершает запуск ошибкой проверки. Документация, конфигурация `MinimalMultiplayer` и профиль скриншотов уже называли эту настройку, но самой настройки не было, поэтому каждый их запуск предупреждал `Unknown setting`.
- Теперь вызывается серверное событие `Player.OnLogout`, и добавлено `Player.OnCritterSwitched(cr, prevCr)`. Движок вызывает `OnLogout`, когда соединение игрока разорвано, сразу после `Game.OnPlayerLogout` и до отсоединения критера и карты обзора игрока, а `OnCritterSwitched` — после `Game.OnPlayerCritterSwitched`, когда игрок берёт под управление критера, уже управляя другим. Они дают скрипту подписку на конкретного игрока рядом с глобальными событиями `Game`; у обоих есть производитель в движке (`ServerEngine::ProcessPlayer()`, `ServerEngine::SwitchPlayerCritter()`).
- Добавлена настройка `ServerNetwork.MaxPropertyDataSize` (по умолчанию 65536 байт, `0` оставляет только `ServerNetwork.MaxMessageSize`) для данных одной клиентской записи свойства. `Process_Property()` использовал фиксированный предел `0xFFFF` байт; теперь он читает настройку, поэтому запись ровно в 64 КиБ принимается, а большая по-прежнему идёт по пути некорректного frame. Отрицательное значение не даёт серверу запуститься, как и у остальных размерных пределов `ServerNetwork`.

### Изменено

- `SetOption` и `SetOptionValues` на этапе configure отвергают имена `FO_`, не являющиеся объявленными опциями. Снятые имена приводят к ошибке прямо в вызове с указанием замены (`FO_MONO_SCRIPTING` → `FO_MANAGED_SCRIPTING`, `FO_BUILD_EDITOR` → `FO_BUILD_MAPPER`, `FO_DISABLE_UNQLITE` → `FO_DATABASE_SQLITE`, `FO_INTERNAL_CONFIG_CAPACITY` удалена); любое другое необъявленное имя `FO_` отвергается сразу после объявления опций на стадии Init. Имена без префикса `FO_` не проверяются. `SetOption(FO_BINARY_OUTPUT_POSTFIX ...)` теперь действует, а не перекрывается предопределённым пустым значением.
- `prepare-workspace.sh`, `prepare-mac-workspace.sh` и `prepare-win-workspace.ps1` передают все возможности в `buildtools.py prepare-host-workspace`, который теперь отклоняет имя, не поддерживаемое host-системой (код выхода 2, с перечнем допустимых имён), а не отбрасывает его и не делает ничего. `linux` и `packages` больше не являются именами возможностей; `wix` и `msi-packages` работают через обёртки. `prepare-host-workspace macos` задокументирован как только проверка host-системы.
- `BuildTools/buildtools.py` требует Python 3.12 или новее: более старый интерпретатор останавливается с понятным сообщением, `host-check` проверяет версию на любой host-системе, а обёртки пропускают неподходящий интерпретатор.
- FOnline Tools читает `tasks.json` как облегчённый JSON, который принимает VS Code (комментарии, завершающие запятые, ведущий BOM), и сообщает об ошибке разбора как `FOnline Tools: Cannot parse <path>: <reason>`, а не показывает пустое меню. Список горячих клавиш перестраивается из текущих файлов при каждом нажатии. `processId` в конфигурации attach `fos` для AngelScript теперь фильтрует обнаруженные цели: при одном совпадении attach идёт без выбора. Оба пакета расширений проходят typecheck; удалены устаревший отслеживаемый `fonline-tools/out/`, скрипты `compile` и никогда не настроенный скрипт `lint` отладчика с его зависимостями.
- В `CMakePresets.json` примеров `Examples/MinimalProject`, `MinimalMultiplayer`, `NativeExtensionSample` и `ContentShowcase` объявлена схема `"version": 3`. Они использовали схему 8, которую CMake читает только начиная с 3.28, хотя каждый объявляет минимумом CMake 3.22; все используемые ими возможности пресетов входят в схему 3.
- В `CMakeLists.txt` пяти примеров вместо удалённого `FO_MONO_SCRIPTING` указан `FO_MANAGED_SCRIPTING`, из `.fomain` примеров `MinimalProject` и `NativeExtensionSample` удалён игнорируемый ключ `RecursiveInput`, а из закреплённого workflow шаблона репозитория убрана неизвестная возможность `showcase-display-packages`.
- В `Examples/MinimalProject/.gitignore` исключён `/Engine/`, а README примера, руководство «Первый headless-проект» и их английские пары описывают junction или symlink `Engine`, нужный при запуске примера внутри репозитория Engine. Руководство описывало копию `Workspace/validation-project`, которую `validate.py` не создаёт.
- `check_native_source_layout.py` распознаёт автономный нативный пример (`SourceExt/NativeExtensionCore.h` и его тест) и при проверке из корня его собственного репозитория, а не только из корня Engine.
- Удалены неиспользуемый `BuildTools/cmake/helpers/RunAndLog.cmake` и устаревшая строка `*.fodlg` корневого `.gitattributes`.
- Эталонный клиент AiControl требует токен для не-loopback endpoint: `AiControlClient` принимает `token`, авторизует каждое соединение, выбрасывает `AuthorizationError` при отклонённом токене и закрывает соединение после тайм-аута или некорректного обмена. Параметр командной строки `--allow-remote` без токена теперь завершается с кодом 1.
- `docs_validate.py`, `docs_ai_eval.py` и `docs_ai_model_eval.py` используют общую проверку ссылок. Slug заголовков сохраняет один дефис на пробел (`A / B` даёт `a--b`), как GitHub Pages.
- Конфигурация читается грамматикой нативного `ConfigFile` в одном месте (`fo_formats`): `foconfig.py` стал тонким слоем над ним, поэтому упаковка учитывает `#` в кавычках, `+=`, продолжения строк и суффиксы заголовков, а перевод страницы и вертикальная табуляция по краю строки больше не открывают секцию и не продолжают строку. Упаковка передаёт читателю весь текст конфигурации.
- Относительные пути в config, запечённом в packaged application, например `$TARGET_FILE{Workspace/Server.key}`, теперь разрешаются от каталога исполняемого файла приложения на Windows, Linux и macOS, а не от рабочего каталога, поэтому Windows service, запущенный в `System32`, или Linux daemon, запущенный в `/`, читает тот же файл. Правило для `SetupInternalConfig()`, `SetupResourceConfig()` и поиска `Common.ResourcesPath` в пакете задаёт `GetEmbeddedConfigDir()` в `Source/Common/Settings.cpp`. Абсолютные пути, авторские config, значения командной строки и кэш local config разрешаются как раньше.
- Добавлен `DataBase::GetDbRequestsTotal()` — монотонный счётчик запросов, и число запросов пакетного чтения проверяется по нему: окно за минуту отбрасывает запросы старше минуты, поэтому на медленном хосте значение могло уменьшиться между двумя чтениями. Тест вложенной синхронизации нескольких сущностей ждёт на точках встречи, а не крутится в цикле, и считает взаимоблокировкой только долгую остановку, поэтому нагрузка хоста больше его не роняет.
- `native_safety_audit.py exception-safety` отвергает строку baseline, у которой есть уровень, а статус по-прежнему `unclassified`: по умолчанию это предупреждение, с `--require-classified` — ошибка. В таком состоянии были сорок строк Engine; каждый уровень сверен с телом, пять исправлены (`AnimationViewerApp` и `ParticleViewerApp` получили `NoThrow`, оба `DrawDebugToggles` и `ModelInformation::GetAvailableAnimations` получили `NoThrow`, а два помощника `InputBufferView` сохранили `NoThrow` с причиной, называющей проверяемое приведение), и все сорок получили статус `annotated`.
- Генераторы конфигураций `MinimalMultiplayer`, `ContentShowcase` и `PackagingMatrix` переводят enum-дефолты `Settings.inc` в целые числа функциями `parse_enum_constants()` и `resolve_enum_constant()` из `BuildTools/example_config_settings.py`, взятыми из ветки fork-audit; неразрешимый enumerator завершает генератор ошибкой. Явные переопределения `Animation.PreviewStateAnim` и `Animation.PreviewActionAnim` удалены, сгенерированные конфигурации не меняются. Фиксированные ключи secure channel для разработки и проектное копирование библиотеки Baker из ветки не взяты: примеры сохраняют пары ключей, создаваемые в `Workspace/`, а библиотеку Baker копирует стадия Applications.
- Удалён `string_view_nt`, представление строки с завершающим нулём. Движок объявляет константу как `constexpr string` там, где её использованию нужно значение вида `std::string` или завершающий нуль (зарезервированные ключи документа, селектор web-canvas, имена managed-host), а остальные константы оставляет `string_view`; соседние константы сохраняют один тип. Помощники, принимавшие терминированное представление, принимают `const string&` или `const char*`.
### Удалено

- Удалены шесть серверных событий, которые движок объявлял, но никогда не вызывал: `Critter.OnTalk`, `Critter.OnBarter`, `Map.OnCheckLook`, `Map.OnCheckTrapLook`, `Player.OnGetAccess` и `Player.OnAllowCommand`. Это были хуки прежней реализации диалогов, бартера и видимости, которой в движке больше нет; скриптовая подписка компилировалась и никогда не вызывалась. Событие `Player.OnLogout` остаётся и теперь вызывается (см. «Добавлено»). Проект, которому нужен такой хук, объявляет собственное событие через `///@ Event` и вызывает его из кода, которому принадлежит действие. У каждого события, которое объявляет движок, теперь есть источник в движке.
- Каждый шаг конфигурации, сборки и скрипта CMake в `BuildTools/tests` выполняется с одним общим таймаутом `CMAKE_TIMEOUT_SECONDS` из `BuildTools/tests/_timeouts.py`: 600 секунд, если переменная окружения `FO_TEST_CMAKE_TIMEOUT` не задаёт другое положительное число секунд. Прежние пределы от 30 до 240 секунд в отдельных файлах давали ложные ошибки на загруженном хосте; неверное значение переменной останавливает сбор тестов, а не заменяется значением по умолчанию.
- `Examples/MechanicsSandbox/run_mechanics_smoke.py` создаёт пару ключей канала через `secure_channel_key.ensure_key_pair`, а не через собственную копию той же логики.
### Исправлено

- `AbortMessage` и `StatusMessage` сохраняют точку с запятой в тексте; шесть сообщений, включая ошибку устаревшей опции базы данных, теряли её. Конфигурация репозитория без первого коммита больше не печатает ошибку `git rev-parse` перед запасным хэшем сборки.
- `$ENV{...}` и `$FILE{...}` в аргументах каталогов с префиксом `+` (`--Common.ResourcesPath`, `--Common.CachePath` и подобных) разрешаются без ведущего `+`, который раньше дописывался к пути буквально.
- `docs_ai_model_review.py` разрешает корень до проверки выхода пути за его пределы, поэтому корень в короткой (8.3) или неканонической форме больше не отклоняет корректные пути прогонов внутри корня; защита от выхода покрыта тестом.
- Исправлены руководства, описывавшие инструменты Engine как проектные, утверждение о BOM в `format_files` (он удаляет BOM), сопоставление nullability обработчиков (AngelScript игнорирует `?` при сопоставлении обработчиков, поэтому паритет проверяет `check_script_bindings.py`), утверждение о порядке `required_markers` (проверяется только наличие), несуществующий `Game.YieldAsync` (API — `ScriptTask.Delay`) и диапазон снятых `FOSYNC006`/`FOSYNC007`; из примеров MinimalMultiplayer и ContentShowcase удалены входы пакетов с удалёнными AngelScript CoreScripts.
- Исправлено описание расширения cover синхронизации. `Game.SyncWiden` оставляет удерживаемые блокировки на месте только для сущности, уже покрытой собственной цепочкой родителей; для любой другой `SyncEntities` освобождает удерживаемые блокировки и захватывает расширенный набор, поэтому ранее прочитанное нужно перепроверять. Руководство по Managed C# утверждало, что удерживаемые сущности не освобождаются, описание API `Game.SyncWiden` говорило «на месте», а комментарий `Sync.Widen` ссылался на несуществующий документ.
- `MinimalMultiplayer`, `ContentShowcase` и `PackagingMatrix` получают одноразовую пару ключей защищённого канала. Их сгенерированные конфигурации оставляли `ServerNetwork.ChannelSecretKey` пустым, а сервер отвергает такой ключ при старте. Теперь каждый пример читает секрет из своего игнорируемого `Workspace/` через `$TARGET_FILE{...}` и запекает публичный ключ через `$FILE{...}`; пару создают CMake-цель перед `BakeResources` и smoke-раннеры, а проверки пакетов кладут секрет рядом с упакованным сервером только на время запуска. `BuildTools/secure_channel_key.py` получил команду `ensure-pair <secret> <public>`, которая сохраняет существующий секрет.
- `Animation.PreviewStateAnim` и `Animation.PreviewActionAnim` в сгенерированных конфигурациях `MinimalMultiplayer`, `ContentShowcase` и `PackagingMatrix` теперь записаны целыми числами. Enum-настройки читаются как целые числа, поэтому запись именем перечислителя не позволяла применить конфигурацию.
- `Game.UnloadCritter` сохраняет запись в базе для NPC, постоянного только через карту или локацию. Снятие с карты понижало такого криттера и удаляло его запись, поэтому последующий `Game.LoadCritter` завершался ошибкой «Critters document not found». Теперь `ServerEngine::UnloadCritter` сначала делает эту постоянность явной, как уже обещало руководство по серверной среде выполнения.
- Запись, которую создаёт `Game.LoginPlayerToNewRecord`, хранит имя игрока в `_Name`. Новый игрок, у которого все сохраняемые свойства остались по умолчанию, давал пустой документ, а база отвергает его с «Cannot insert empty document»; `Game.LoginPlayerToExistentRecord` уже восстанавливал имя из `_Name`.
- `ItemHexView::SetAnimPhase` сохраняет фазу анимации предмета только после того, как спрайт её принял. Нечисловая фаза заставляла `SpriteSheet::SetPhase` бросить исключение после записи `_animPhase`, и каждый следующий `RefreshAnim` заново применял отвергнутое значение. Базовая линия exception-safety пересчитана для 38 функций, изменённых обновлением движения и воспроизведения.
- Перегрузка `Game.Sync(entity)` для одной сущности теперь пропускает уничтоженную сущность, как уже делали перегрузки для двух и трёх сущностей и для массива. У неё не было `AllowDestroyedEntityArgs`, поэтому сущность, уничтоженная между проверкой вызывающего и вызовом, вызывала ошибку на границе скрипта вместо пустого cover, а управляемый `Sync.Lock(Entity)` в этом окне мог бросить исключение вместо возврата `false` из проверки после захвата.
- `Player.SetName` (нативный `Player::SetName`) теперь сохраняет новое имя в записи базы данных, если у игрока она есть. Раньше `_Name` записывал только `Game.LoginPlayerToNewRecord`, поэтому `Game.LoginPlayerToExistentRecord` восстанавливал имя, которое было у игрока при создании записи. `LoginPlayerToExistentRecord` теперь восстанавливает `_Name` до регистрации игрока, поэтому чтение имени ничего не записывает; у игроков временной сессии записи нет, для них ничего не меняется.
- Восстановление snapshot теперь перезапускает time events до событий инициализации: таймеры глобальной сущности движка до `Game.OnInit`, таймеры сущностей после загрузки сущностей мира и до `OnLocationInit`, `OnMapInit`, `OnCritterInit` и `OnItemInit` с `firstTime == false` (`EntityManager::LoadEntities()` больше не вызывает события инициализации, их вызывает `InitLoadedEntities()`). Обработчик инициализации, перезапускавший таймер за проверкой `CountTimeEvent(...) == 0`, не находил таймер и добавлял второй рядом с восстановленным.
- Поддельный удалённый вызов на сервере теперь отклоняется отключением только отправителя, а не завершением headless-сервера. Неизвестное имя вызова, отрицательная или чрезмерная длина payload, payload сверх предела или не прошедший `ValidateInboundRemoteCallData()` вызывали исключение, которое job игрока передавал exception reporter, а тот завершает headless-приложение; теперь они вызывают `ClientDataValidationException`, наследующее `NetBufferException` и идущее путём нарушения формата кадра (одно предупреждение, жёсткое отключение этого соединения с `ProtocolError`). Запись свойства, не прошедшая `ValidateInboundPropertyData()`, идёт тем же путём. Сбой внутри серверного handler удалённого вызова, например script exception, спровоцированное payload, пишется в log как ошибка с именем вызова и вызывающей стороной и больше не передаётся reporter (`ServerEngine::ReportRemoteCallHandlerFault()` переопределяет виртуальный `BaseEngine::ReportRemoteCallHandlerFault()`, поведение которого по умолчанию по-прежнему сообщает об исключении, как это делает клиент).
- Остальные значения, которые пир может подделать в корректно оформленном серверном сообщении, теперь отклоняются отключением одного отправителя, а не завершением безголового сервера. Тип сообщения, который сессия отправлять не вправе (`ProcessPlayer()` и `ProcessNotLoggedInPlayer()`), запрос `Process_Property()` с неизвестным индексом свойства или видом сущности, отключённым, виртуальным или недоступным клиенту для записи свойством либо данными больше 64 КиБ, штамп часов отправителя вне диапазона нативных часов в `Ping`, `Move`, `MoveLease` или `StopMove` (его проверял `LinkDelayEstimator`), продление движения, не являющееся конечным, выходящее за диапазон плана или нулевое при продлении, неупорядоченные контрольные шаги или не завершающие план, план, уходящий за карту (оба случая проверял `MovingContext`), и угол направления вне 0–359 вызывали `GenericException` или ошибку верификации, которую задание игрока передавало в exception reporter. Теперь это `UnknownMessageException` или `ClientDataValidationException` (новые `ValidateInboundSenderStamp()`, `ValidateInboundMoveLease()`, `ValidateInboundMovePlan()` и `ValidateInboundDir()` в `Source/Server/ClientDataValidation.h`), и они идут по пути нарушения формата кадра. `Process_Move()` также отбрасывает план, который после моста от серверного гекса критера стал бы длиннее, чем адресуют 16-битные контрольные шаги, вместо сбоя числового приведения.
- Отказ в перемещении предмета теперь происходит до того, как предмет покидает владельца. `ItemManager::MoveItem` отсоединял предмет и лишь затем проверял место назначения, поэтому `Game.MoveItem(bag, bag)` или перемещение внутрь содержимого самого контейнера бросали "Container cannot be placed inside itself" и оставляли предмет без владельца; перемещение на карту со статическим предметом или на гекс за границей карты вело себя так же. Проверка цикла контейнеров теперь `Item::ValidateCanContain()`, проверки размещения на карте - `Map::ValidateCanAddItem()`; перегрузки для предмета и контейнера вызывают их до `RemoveItemHolder()`, а `Item::AddItemToContainer()` и `Map::AddItem()` продолжают их вызывать.
- Классифицированы 100 функций движка без зоны, которые новое сканирование назвало способными бросить исключение, среди них `GlobalMapGroup::BroadcastAttachments` (`Basic`), `Player::HasPlayerMovementControl` (`NoThrow`) и `CritterHexView::UpdateAnimFrame` (`Strong`). Раньше функция без зоны проверялась только после того, как её называла строка baseline, поэтому у этих функций не было уровня. Каждая новая строка имеет статус `annotated` и причину; четыре строки содержат заметку ревью о теоретической точке выброса.
- Команда junction для PowerShell в README примеров и учебниках записана как `New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)`: PowerShell 7 отвергает относительную цель junction, а Windows PowerShell 5.1 принимает.
- Из вызовов `AddItem` в `Examples/MinimalMultiplayer/Scripts/Tutorial.fos` убран удалённый аргумент количества предметов, который больше не соответствовал скриптовому API и ломал запекание; генераторы `MinimalMultiplayer`, `ContentShowcase` и `PackagingMatrix` запекают конфигурации примеров в общий пакет `Metadata`, как ожидает шаг упаковки (`Baking/Metadata/<config>.fomain-client|server`). `MinimalMultiplayer` теперь конфигурируется, запекается и проходит smoke и упакованный smoke на хосте Windows; два других примера только сконфигурированы, без запекания.
- В `ServerEngine::MakePlayerMovementAuthority` проверяется непустой actor вместо разыменования nullable-дескриптора в тернарном операторе, который отвергает аудит smart-pointer.
- Тест `test_silent_peer_times_out_and_the_next_call_reconnects` адаптера AiControl MCP стал детерминированным. Peer удерживал первый запрос фиксированную секунду при сроке 0,3 секунды, а повторно подключающийся вызов получал тот же короткий срок, поэтому нагруженный хост его проваливал. Теперь peer удерживает запрос, пока тест его не отпустит, у повторного вызова щедрый срок, а тест дополнительно проверяет тип тайм-аута и то, что второй вызов открыл новое соединение.
- Интегрирована ветка fork-audit `fix/forks-audit-20261108` (21 коммит, `c5101d149a..ef89118d2e`; её заметки сохранены в [отдельном разделе](#ветка-fork-audit-20261117-dev-fixforks-audit-20261108-2026-11-08)). Master получает её исправление загрузок текстур SDL_GPU (ограниченные порции отправки и staging ring на 32 МБ не более чем с четырьмя ring'ами в полёте, ожидание простоя которого проверяется), масштабирование координат мыши по плотности пикселей окна, завершение прерванной очистки журналов восстановления БД, ленивое разрешение всегда устаревающих output'ов `ConfigBaker` через `BakerDataSource`, учёт точного написания записанных output'ов Baker для sweep устаревшего регистра, `Critter.IsModel` без предупреждения при отключённой поддержке 3D и удаление неиспользуемого lambda из `ScriptSystem::FindFunc`. `SDLGpu_Texture::UpdateTextureRegion()` также освобождает отдельный transfer buffer для крупной загрузки на любом пути выхода; в ветке он утекал, если отображение буфера или открытие copy pass завершались ошибкой. `Net_OnCritterMoveItem()` сохраняет `CritterView::ApplyAuthoritativeItemSlotMove()` из master, но теперь вызывает его до обновления представления и `OnCritterAction`, заменяет публичный инвентарь невыбранного криттера даже пустым снимком и больше не возвращает detached action-context item в прежний слот после callback. Отказ в шаге на гекс, занятый другим криттером, затухание перекрывающих спрайтов, визуальное перемещение предметов и ограничение дельты кадра полёта удалены ещё в самой ветке и в master не попадают.
- Разбирать положения вида `file(line,column):` в `native_source_audit.py smart-pointer-ast`. `clang-query` печатает их для базы компиляции, собранной драйвером MSVC, а аудит принимал только `file:line:column:`, поэтому аудит отбрасывал каждое совпадение такого запуска и ничего не сообщал. Разбор вынесен в проверяемую функцию (`raw_pointer_ast.parse_query_locations`): она принимает обе формы и сообщает о положении один раз, даже если его назвали несколько привязок одного совпадения; записанный вывод clang-query покрывает обе формы, смешанный запуск, путь с пробелами и скобками, пути вне области и некорректные положения.
- Оставлять конструктор со списком инициализации на ручную проверку в `native_safety_audit.py exception-safety update --migrate-signatures`. Список входит в сигнатуру, а не в хеш тела, поэтому замена `member {Make(value)}` на `member {Make(value, false)}` сохраняла хеш тела и переносила прежнюю классификацию на новую сигнатуру так, будто изменился только тип параметра. Сигнатура с двоеточием вне любых скобок теперь печатает `note: cannot migrate signature for ...` и сохраняет свою строку; оператор области видимости и двоеточие внутри круглых или квадратных скобок (условное выражение в аргументе по умолчанию) по-прежнему переносятся. Тесты используют конструктор, разобранный самим аудитом.
### Документация

- В руководствах по стилю и жизненному циклу скриптов исправлены имена настроек AngelScript: `AngelScript.MutableGlobalsAllowedNamespaces`, `AngelScript.AttributedFunctionDirectCallAllowedNamespaces` и `AngelScript.ExtraDirectCallBlockingAttributes`; руководства, документационный тест и набор AI-оценки всё ещё использовали удалённые написания `Script.*`.
- Указано, что `Settings.CompatibilityVersion` — дайджест разобранных объявлений codegen, а не значение, меняющееся с каждой сборкой; описан журнал `RunUnitTests` (`<build-dir>/Testing/<target>-<config>.log`, запуск через `RunTestExecutable.cmake`); указано, какие виды правил миграции читаются (`Property`, `Proto`, `Enum`; `Version` — маркер); указано, что `.foinfo` требует `Baking.ProtoFileExtensions`; утверждения о неизвестных настройках согласованы; `Baking.IgnoreInputDirs` добавлен в руководство по сборке ресурсов; указано, что `format-source` форматирует только `.cpp`, `.h` и `.cs`; устаревшие примеры `./linux.sh` в README BuildTools заменены на `build.sh`.
- Исправлено описание `Item.ContainerStack`: свойство выбирает предметы внутри контейнера и ничего не объединяет. В описаниях `Critter.TransferToMap` и руководстве по жизненному циклу указано, что перемещение на другую карту требует cover и location карты назначения, а callback триггера статического предмета, выполняющийся внутри шага ходьбы без этого cover, откладывает перемещение в `[[Async]]` time event криттера. В руководство по стилю AngelScript добавлен раздел известных ловушек: возвращать значение после `catch`, а не изнутри него, и не класть nullable handle в список инициализации массива.
- В `Docs/translation-glossary.json` добавлены 13 терминов механик в формулировках русских страниц механик: recipe, sandbox, validated action request, timed effect, persistent, restart, deadline, time event, cover, widening, revalidation, restore hook и negative control.
- Описаны `FO_TEST_CMAKE_TIMEOUT` в руководстве по тестированию и в `BuildTools/README.md`, job `examples` в руководстве по тестированию и сканирование функций без зоны в [Аудитах нативной безопасности](../how-to/project/native-safety-audits.md). Хаб механик и README песочницы больше не утверждают, что Engine CI не запускает runtime-маршруты примеров.
- Описания из ветки fork-audit перенесены в руководство по клиентскому runtime (порядок слотов и снимки `Net_OnCritterMoveItem()`), руководства по сохранению данных и резервному копированию (порядок очистки журналов восстановления) и руководство по запеканию (output'ы с `ALWAYS_STALE_INPUT_WRITE_TIME`).
- Рецепты временного эффекта и патруля NPC и README песочницы обновлены под новый порядок восстановления снимка: сохранённые таймеры сущности появляются до её событий инициализации, поэтому проверка `CountTimeEvent` их видит.
### Миграция

- Базовая ревизия `60a5196608` (`2026.1.132-dev`) → `2026.1.133-dev`. Хранимые свойства, сетевой протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов не меняются, конвертация сохранённых данных не требуется. Новые скриптовые методы (`Game.AiControl*` на клиенте, `Game.LoadImage` и `ServerImage` на сервере) меняют сгенерированные метаданные и, следовательно, производный `CompatibilityVersion`: выполните reconfigure, пересоберите все нативные роли и библиотеки клиентской среды выполнения и запеките метаданные и скрипты вместе; смешанные сборки отклоняются, как и прежде. Центральный маркер `MigrationRule Version` `0.0.90` и идентичность Managed ABI не меняются.
- Выполните `rg -n "SetOption(Values)?\(" CMakeLists.txt cmake/` по корневому файлу проекта и подключаемым файлам и сравните каждое имя `FO_` со справочником опций CMake. Замените или удалите снятые имена по списку в разделе «Изменено», а принадлежащие проекту переменные, начинающиеся с `FO_`, переименуйте с префиксом проекта. Проект, задававший `FO_BUILD_EDITOR`, теперь падает на configure, пока строка не удалена или не заменена. `SetOption(FO_BINARY_OUTPUT_POSTFIX ...)` в проекте теперь меняет имя каталога бинарных файлов; удалите вызов, если это не задумано.
- Выполните `rg -n "prepare-(host-)?workspace|prepare-(win|mac)-workspace" .` по файлам CI и скриптам, удалите токены `linux` и `packages` и все возможности, которых нет в списке host-системы; в шаблонах репозиториев уберите `showcase-display-packages`. Установите Python 3.12 или новее на каждую машину, где запускается BuildTools.
- Проект, скопировавший `CMakePresets.json` примера, может оставить схему 8, если его минимальный CMake — 3.28 или новее, либо понизить её до наименьшей схемы, нужной его пресетам. Выполните `rg -n "RecursiveInput|Script\.(MutableGlobalsAllowedNamespaces|AttributedFunctionDirectCallAllowedNamespaces|ExtraDirectCallBlockingAttributes)"` по файлам `.fomain`: удалите `RecursiveInput` (ключ никогда не действовал) и пишите перечисленные настройки с префиксом `AngelScript.`.
- Проверьте `rg '"processId"' .vscode/launch.json`: `processId` в конфигурации attach для AngelScript теперь должен быть объявленным `<pid>:<port>` или быть удалён, чтобы сохранить окно выбора цели. Код, ссылавшийся на `RunAndLog.cmake` или `<DevName>_UnitTests.log` в каталоге сборки, должен читать `<build-dir>/Testing/<DevName>_UnitTests-<config>.log`.
- Проект, сохранивший собственную копию любого из перечисленных инструментов, должен удалить копию и её тесты и вызывать инструмент Engine из тонкой обёртки; страница в `Docs/ru/how-to/project/` содержит команду поиска, соответствие параметров и преобразование baseline. Сначала выполните `rg -n "CopyTargetRuntimeToTarget\([^)]*_BakerLib" CMakeLists.txt cmake/`: проект, который всё ещё сам копирует библиотеку baker, теперь падает на configure с сообщением, называющим строку. Проекты, подключающие `FOnline.Analyzers`, получают новые правила уровня Warning, что ломает сборку при `TreatWarningsAsErrors`; переименуйте старые ключи серьёзности с префиксом проекта по списку на странице анализаторов. Вызовы клиента или адаптера AiControl с `--allow-remote` без токена должны задать токен.
- Проект с собственным listener AiControl удаляет его (`Client_Game_AiControl*`, путь включения asio и define), задаёт `FO_AI_CONTROL` из проектной опции разработки и регистрирует набор команд через `RegisterCommandHandler` из `ClientInitHook`; codegen падает на дублирующихся скриптовых методах, пока старые не удалены. У `AiControlStart` нет аргумента `enabled`, он выбрасывает исключение вместо возврата false и отклоняет неположительные границы; у `AiControlPullCommand` новый выход `paramsJson`; наблюдения и события должны быть объектами JSON; поля команд проверяются по типам. Проект с собственными `Server_Game_LoadImage`/`GetImageColor` удаляет их и использует `img = Game.LoadImage(name); img.GetColor(pos)`. Поиск: `rg -n "AiControlStart|AiControlPullCommand|LoadImage|GetImageColor" Scripts SourceExt`. Проекты, скопировавшие `.fomain` примеров, убирают удалённые входы пакетов командой `git grep -n "AngelScript/CoreScripts\|Core.fos"`.
- Выполните `rg -n "\b(OnTalk|OnBarter|OnCheckLook|OnCheckTrapLook|OnAllowCommand|OnGetAccess)\b"` по `Scripts/` и `SourceExt/` и удалите каждую найденную подписку, отписку и обработчик: события никогда не вызывались, поэтому поведение не меняется. Проект, которому нужен такой хук, объявляет собственное событие через `///@ Event` и вызывает его сам; `Game.OnPlayerLogout` и `Player.OnLogout` не меняются. После удаления перегенерируйте метаданные проекта и managed-привязки.
- Раздел механик, `Examples/MechanicsSandbox` и `BuildTools/mechanics_recipes.py` не меняют сохранённые свойства, протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов и не требуют преобразования. Описание `Game.SyncWiden` изменено, русский каталог описаний обновлён вместе с ним. Проекты, копирующие сгенерированную конфигурацию примера, должны записывать `Animation.PreviewStateAnim` и `Animation.PreviewActionAnim` целыми числами. `Game.UnloadCritter` теперь сохраняет запись NPC, который был постоянным только через карту, и помечает криттера `ExplicitlyPersistent`; проект, выгружавший таких NPC ради удаления, должен вызывать `Game.DestroyCritter`. Новые записи игроков содержат ключ `_Name`; существующие записи преобразовывать не нужно.
- `Game.Sync(entity)` с уничтоженной сущностью больше не бросает исключение и не оставляет cover. Код, рассчитывавший на исключение, проверяет `IsDestroyed` под новым cover, как и для остальных перегрузок; вызовы находятся командами `rg -n "Game\.Sync\(" Scripts` и, для Managed C#, `rg -n "Sync\.Lock\(" Scripts`.
- Игрок, переименованный до этого изменения, сохраняет `_Name` своей записи до следующего `Player.SetName`; преобразование не требуется. Проект, который сам записывал `_Name` (`rg -n "_Name" Scripts SourceExt`), может удалить этот код.
- Сервер из пакета, у которого файл `$TARGET_FILE{...}` лежит относительно рабочего каталога, отличного от корня пакета, переносит файл в каталог исполняемого файла сервера или задаёт абсолютный путь; директивы находятся командой `rg -n "TARGET_FILE\{" --glob "*.fomain"`. Проверки примеров уже размещают секрет в `<корень серверного пакета>/Workspace/...`.
- Обработчики инициализации при восстановлении snapshot теперь видят восстановленные таймеры: перезапуск за проверкой `CountTimeEvent` оставляет один таймер, а обработчик, который останавливает или заменяет таймеры, затрагивает и восстановленные. Нативное расширение, вызывавшее `EntityManager::LoadEntities()` само, вызывает после него `InitLoadedEntities()`. Код перезапуска проверяется командой `rg -n "CountTimeEvent|StopTimeEvent" Scripts`.
- Серверный проект, рассчитывавший, что script exception в handler удалённого вызова завершит headless-сервер, находит ошибку в log; искать её можно командой `rg "Remote call .* handler failed" Logs`. Нативное расширение, перехватывающее `ClientDataValidationException`, не затронуто; перехватывающее `NetBufferException` вокруг валидации теперь получает и это исключение.
- Нативное расширение или тест, который отправляет сообщение движения с продлением, контрольными шагами, направлением или штампом отправителя вне этих диапазонов либо запись свойства, недоступную клиенту, теперь получает отключение вместо зарегистрированного исключения; клиент Engine их не отправляет. Найти такие отправители можно командой `rg -n "SendCritterMove|SendCritterDir|SendStopCritterMove|SendProperty" SourceExt Tests`.
- Скрипт, который ловил исключение отказавшего `Game.MoveItem` и затем чинил осиротевший предмет (`rg -n "MoveItem" Scripts`), больше этого не делает: предмет остаётся у прежнего владельца. Для успешного перемещения ничего не меняется.
- Проект, который запускает `exception-safety` для своих нативных scope, теперь может получить предупреждения о функциях без зоны, способных бросить исключение, но не имеющих строки в его baseline. Найдите их командой `python3 Engine/BuildTools/native_safety_audit.py exception-safety --scope SourceExt --config <config> --baseline <baseline> | rg "markerless function without a baseline row"`, добавьте строки через `update --add-markerless`, выведите уровень каждой и затем добавьте `--require-classified` в шаг CI. Тестовый хост, слишком медленный для CMake-фикстур, увеличивает `FO_TEST_CMAKE_TIMEOUT`, а не правит файлы тестов. Хранимые свойства, протокол, `MigrationRule Version`, Managed ABI и схема ресурсов не меняются.
- Задавайте `Mapper.SparkEditorSource` только raw-источником `.spark`, который индексирует Mapper; любое другое значение завершает запуск Mapper ошибкой.
- Проверьте baseline проекта командой `python3 Engine/BuildTools/native_safety_audit.py exception-safety --require-classified --scope SourceExt --config <config> --baseline <baseline>`: строки с уровнем и статусом `unclassified` теперь не проходят, поэтому задайте статус, сверив каждый уровень с телом.
- Интеграция fork-audit не меняет сохранённые документы, свойства, схемы ресурсов, сетевые сообщения, Managed ABI и маркер `MigrationRule Version`, который остаётся `0.0.90` (ветка сохраняла `0.0.88`); пересоберите все нативные роли и Baker. Примените [заметки о миграции ветки fork-audit](#ветка-fork-audit-20261117-dev-fixforks-audit-20261108-2026-11-08) вместе с этим обновлением. Проект, закреплённый на этой ветке (`VERSION` `2026.1.117-dev` из `fix/forks-audit-20261108`, например `ef89118d2e`), уже содержит их и вместо этого применяет записи master от `2026.1.117-dev` до этой. Журналы восстановления, оставленные старым порядком очистки «сначала committed», всё ещё могут требовать изолированной процедуры восстановления; откатывайтесь на runtime без обработки выведенного поколения только с обоими пустыми журналами. Клиентский скрипт, который хранит context item `OnCritterAction` после callback, теперь читает слот назначения, а не прежний, а невыбранный криттер, у которого ушёл последний публичный предмет, больше не показывает устаревшую экипировку; проверьте обработчики, которые находит `rg -n "OnCritterAction" Scripts`.
- Проект, который запускает `exception-safety update --migrate-signatures`, теперь видит конструкторы со списком инициализации в виде `note: cannot migrate signature for ...`, а прежний запуск переносил их строки. Найдите строки командой `python3 Engine/BuildTools/native_safety_audit.py exception-safety --scope SourceExt --config <config> --baseline <baseline>`, проверьте каждый конструктор и выведите строку заново вручную; формат baseline не меняется. Проекту, который собирает базу анализа драйвером MSVC, менять ничего не нужно, кроме новых находок: аудит теперь показывает объявления, которые прежде пропускал; один раз запустите `python3 Engine/BuildTools/native_source_audit.py smart-pointer-ast --scope SourceExt --compilation-database <каталог> --all` и разберите новые находки.
- Замените `string_view_nt` в нативных расширениях: константа становится `string_view`, а параметр или возвращаемое значение, которое попадает в C API, — `const char*`. Найти места можно командой `rg -n "string_view_nt" SourceExt`.

## 2026.1.132-dev - 2026-11-24

### Исправлено

- Группа настроек `Critter` экспортируется клиенту, а не только серверу. Клиент повторяет авторитетные перемещения предметов между слотами по `Critter.CritterSlotMultiItem`, но запечённые клиентские профили эту группу не содержали. Поэтому упакованный клиент стартовал с пустым списком, считал инвентарь одноместным слотом и после любого переноса в инвентарь перемещал все остальные предметы инвентаря в слот-источник. Проверки слотов в Mapper читают те же настройки.

### Миграция

- Перезапеките конфигурацию, чтобы профили `*.fomain-client` и `*.fomain-embedded-client` содержали `Critter.CritterSlotEnabled`, `Critter.CritterSlotSendData` и `Critter.CritterSlotMultiItem`. Ключи конфигурации и серверные значения не меняются. Сгенерированные идентификаторы API переходят с `setting.server.Critter.*` на `setting.common.Critter.*`, а клиентские скрипты и скрипты Mapper теперь могут читать эти неизменяемые настройки. ABI, форматы ресурсов и маркер совместимости не меняются.

## 2026.1.131-dev - 2026-11-23

### Изменено

- В writer версии Engine добавлен явный режим `--repair-baseline`, удаляющий из malformed fetched baseline только пустые заголовки `Current` с сохранением полной валидации кандидата и исторических заметок.

### Добавлено

- Опциональные Linux AppDir с `Portable` и настоящие артефакты `AppImage` на этапе упаковки: частные loader/GLIBC, проверка ELF closure, закреплённые инструменты, внешние writable data и управление временем жизни daemon. Обычная сборка приложений и byte identities native updater сохраняются.

### Миграция

- Исправление writer версий не требует миграции проекта и не меняет совместимость. Обычные обновления сохраняют строгую валидацию baseline и не используют `--repair-baseline`.
- Прежние package formats сохраняют свой workflow. Выбирайте `Portable` с artifact token либо `AppImage` в соответствующей Linux-среде упаковки. Read-only образам нужен внешний writable directory; проверяйте GUI, crypto, persistence и процессный lifecycle на целевых системах. Если native modules требуют более нового private runtime, заменяйте образ целиком; см. [упаковку](../how-to/release/packaging.md#portable-linux-runtime).

## 2026.1.130-dev - 2026-11-23

### Исправлено

- После выставления позы частицы прогреваются по всей иерархии модели. Эмиттеры внутри дочерней модели, например заплечной печки, прогреваются при появлении корневой модели на карте или в превью.
- Три проверки в поставляемом валидаторе BSON явно сравнивают указатели с `NULL`, чтобы он собирался с MSVC 19.52.
- Хэши прототипов в двух нативных тестах переноса криттеров объявлены как `hstring` для проверки явных типов локальных переменных.
- Сервер удерживает соединение, пока текущая сетевая задача не завершит обработку прочитанных данных. При смене сеанса старая задача завершает уже прочитанное сообщение, а следующие обрабатывает текущий сеанс.

### Миграция

- Миграция проекта не требуется. Пути привязок и форматы ресурсов моделей и частиц сохраняются. Проверки BSON по-прежнему требуют ненулевые указатели. API времени выполнения, маркер совместимости и формат ресурсов не меняются.
- Нативный код, который напрямую создаёт `Player`, передаёт соединение из `safe_alloc::make_shared<ServerConnection>`. API скриптов и сетевые форматы сохраняются.

## 2026.1.129-dev - 2026-11-22

### Исправлено

- Модель позируется до прогрева её частиц. `ModelInstance::PrewarmParticles` сам готовит раскладку кадра и позу костей крепления, потому что частицы в мировых координатах остаются там, где родились. Раньше критер, входящий на карту, прогревался сразу после `PlayAnim`, до любой позы, поэтому эффекты вроде дыма печки сначала рисовались на пустом месте и переходили к кости только после исчезновения прогретых частиц. `ModelSprite::Prewarm` больше не позирует модель отдельно.

### Миграция

- Миграция проекта не требуется; ABI, маркер совместимости и формат ресурсов не изменились. Код, вызывавший `PrewarmParticles` напрямую, больше не нуждается в предшествующих `PrepareFrameLayout` и `PoseSpriteFrame`; лишние вызовы безвредны.

## 2026.1.128-dev - 2026-11-19

### Исправлено

- Захват блокировки свойств сервера передаёт исключение отмены вызывающему коду. Если при остановке отменяется ожидание блокировки в фоновой задаче кадра, задача завершается без планирования следующего кадра.
- Когда drain при остановке превышает `Server.ShutdownGraceMs`, прерываются и ожидания на блокировке Game, как на блокировках сущностей. Раньше блокировка Game прерывалась, только если её разделяла пользовательская сущность, принадлежащая движку.
- Криттер остаётся на исходной карте или в исходной группе при ошибке подготовки назначения после обработчиков выхода. Перенос между картами проверяет карту назначения до поиска безопасного гекса и резервирует новый ID рейса на глобальной карте до снятия криттера.
- `Critter.TransferToGlobalGroup()` сохраняет группу и ID рейса криттера на глобальной карте, если обработчики выхода уничтожили лидера, перенесли его на карту или объединили группы. Раньше криттер покидал группу и получал новую одиночную группу с новым ID рейса. Смена группы на глобальной карте больше не резервирует ID рейса, а `MapManager::RegroupOnGlobalMap`, как и `MapManager::Transfer`, отклоняет криттера с заблокированными переносами между картами.
- Графический сервер сохраняет буфер журнала при снятии обработчиков в аварийной ветке. Если запись отложенной сводки повторов завершается ошибкой, сервер также выводит исходную причину остановки.

### Миграция

- Пересоберите нативные расширения, которые используют `Entity::LockForPropertyAccess` или `LockForPropertyAccessShared`. Оба метода захвата могут выбросить исключение; дайте отмене выйти из вызывающего кода и освобождайте блокировку только после успешного захвата. Методы освобождения остаются `noexcept`.
- Если обработчик `OnGlobalMapCritterOut` убирает лидера во время `Critter.TransferToGlobalGroup()`, скрипт теперь видит криттера в исходной группе. Проверьте группу криттера после вызова, если скрипт должен реагировать на несостоявшееся присоединение. Миграция ресурсов, сохранений и сетевого протокола не требуется.

## 2026.1.127-dev - 2026-11-17

### Изменено

- Клиентские скриптовые вызовы больше не уничтожают сущности. `ClientEngine::DeferTeardown` ставит в очередь удаления, запрошенные клиентским script API, а `ClientEngine::ProcessDeferredTeardown` выполняет их в начале следующего кадра клиента или маппера и при shutdown.
- `Critter.MoveItemLocally` с `CritterItemSlot.Outside` больше не уничтожает выброшенный предмет инвентаря внутри скриптового вызова. Предмет сразу покидает инвентарь криттера с `Ownership = Nowhere` и `CritterId = 0`, а отложенный teardown уничтожает его, поэтому скрипт, всё ещё удерживающий предмет, до этого видит его отсоединённым, а не уничтоженным.
- `Game.Disconnect` на клиенте запрашивает отключение: транспорт закрывается, сущности сессии уничтожаются и `OnDisconnected` срабатывает в начале следующего кадра. До этого `Game.IsConnected()` остаётся true, а `Game.Connect` в том же вызове по-прежнему переподключает после разбора сессии.
- `Map.UnloadRuntimeStaticItems` на клиенте сразу освобождает id; виды предметов остаются на карте до границы следующего кадра и уничтожаются там.
- Клиентское согласование слотов инвентаря после slot callbacks перепроверяет только принадлежность инвентарю, без проверок уничтожения, владельца и id криттера.
- Контракт описан в [жизненном цикле скриптов](../how-to/scripting/lifecycle-and-concurrency.md) и в инструкциях агентов движка.

### Миграция

- ABI, маркер совместимости и формат ресурсов не изменились. Клиентские скрипты, рассчитывавшие на немедленный эффект, должны дождаться следующего кадра. Выброшенный предмет по-прежнему сразу отсутствует в инвентаре криттера и в `Game.GetItem` после `MoveItemLocally`; код, проверявший у него `IsDestroyed` в том же кадре, должен проверять `Ownership == Nowhere`. После `Game.Disconnect` опрашивайте `Game.IsConnected()` или реагируйте на `OnDisconnected`, а не ожидайте разбора сессии в том же вызове. После `Map.UnloadRuntimeStaticItems` виды остаются доступными через `Map.GetItem` до следующего кадра, и до этого их id нельзя загрузить снова. Затронутый код находится поиском в клиентских скриптах вызовов `MoveItemLocally` с `CritterItemSlot.Outside`, `Game.Disconnect` и `UnloadRuntimeStaticItems` и проверкой операторов после каждого вызова. Редактирующие вызовы Mapper не изменились.

## 2026.1.126-dev - 2026-11-17

### Исправлено

- Исправлены проверки модели документации и интерфейса CMake с учётом `FO_MAX_CALL_ARGS`; проверяются значение по умолчанию, категория и влияние на выпечку.
- Убраны лишние удержание и проверка уничтожения криттера при клиентском согласовании слотов инвентаря: клиентские обработчики не уничтожают криттера.
- Проверенный указатель на участника движения используется для чтения версии его прикрепления; значение при отсутствии участника не изменилось.

### Миграция

- Миграция проекта не требуется; ABI, маркер совместимости и формат ресурсов не изменились.

## 2026.1.125-dev - 2026-11-16

### Исправлено

- Убраны лишние удержание и проверки времени жизни персонажа из клиентского обработчика перемещения предмета: клиентские обработчики действия не уничтожают персонажа.
- В русском руководстве по частицам восстановлен якорь `integration`, чтобы существующие ссылки на раздел интеграции работали на собранном сайте.
- В изолированной CMake-фикстуре параметров задан стандартный предел аргументов вызова; проверки числа переводимых описаний приведены к новому документированному параметру CMake.

### Миграция

- Миграция проекта не требуется; ABI, маркер совместимости и формат ресурсов не изменились.

## 2026.1.124-dev - 2026-11-16

### Добавлено

- Добавлена CMake-опция `FO_MAX_CALL_ARGS` (по умолчанию `16`, от 16 до 64): наибольшее число аргументов одного вызова сценария вместе с получателем (сущностью или клиентом). Она передаётся в кодогенерацию как define движка, и `MAX_CALL_ARGS` берёт её значение, поэтому проект, чьим экспортам нужно больше аргументов, поднимает её рядом с остальными `FO_*` опциями. См. [нативные расширения](../how-to/native-extensions.md).
- Добавлены `ImGuiExt::BeginOpaqueTextures` / `EndOpaqueTextures`: картинки ImGui между двумя маркерами рисуются без смешивания (`RenderEffect::DisableBlending`), потому что показанный render target хранит в alpha остаток смешивания, а не coverage.

### Исправлено

- Кадр встроенного клиента в окне host сервера рисуется без смешивания. Раньше он рисовался эффектом ImGui по умолчанию поверх чёрного прямоугольника, и каждый полупрозрачный слой клиента снижал alpha, поэтому окно показывало более тёмную картинку, чем клиент; теперь окно показывает те же цвета, что кадр клиента. Остальной вывод ImGui смешивается как обычно.
- Вызов сценария с числом аргументов больше, чем вмещает мост, стал ошибкой, а не переполнением памяти. Нативный экспорт сценария с более чем `FO_MAX_CALL_ARGS` параметров (получатель считается) не компилируется (`static_assert` в `NativeCall`), а путь managed-вызова с упаковкой аргументов выбрасывает `Managed method argument count exceeds bridge limit`, а не пишет за кадр вызова. Раньше экспорт с 17 параметрами получал произвольное значение в последнем аргументе.
- Состояние scissor и смешивания закрывается guard-объектами. `Application::EndFrame` (команды отрисовки ImGui), `SpriteManager::FlushBatch`, `DrawSpriteWireframe` и `DrawPoints` вызывают `DisableScissor` на любом выходе, поэтому сбой отрисовки больше не оставляет scissor включённым. `SpriteManager::DrawTexture` возвращает прежний `DisableBlending` эффекта после отрисовки, а не оставляет его выставленным для последующих использований того же эффекта.

### Миграция

- Базовая ревизия `2026.1.123-dev` и версия `2026.1.124-dev`. API, свойства, сериализация, сетевой и ресурсный форматы не меняются, перепекание не требуется. Опубликованные контракты не удаляются и не заменяются.
- Переконфигурируйте CMake и пересоберите native: кодогенерация теперь определяет `FO_MAX_CALL_ARGS` (по умолчанию `16`, прежний фиксированный предел), поэтому значение у существующих проектов не меняется.
- Нативный экспорт сценария проекта с более чем 16 параметрами, считая получателя `ptr<ServerEngine>` / `ptr<ClientEngine>` или сущность, теперь не компилируется. Передавайте связанные значения одним параметром `fpos32`, `isize32` или структурой либо поднимите `FO_MAX_CALL_ARGS` в CMake-файле проекта (от 16 до 64). Самый длинный список параметров ищите среди объявлений `///@ ExportMethod` проекта.
- Проект, полагавшийся на то, что `SpriteManager::DrawTexture` оставляет `DisableBlending` выставленным у эффекта сброса, должен выставлять флаг перед собственной отрисовкой.

## 2026.1.123-dev - 2026-11-15

### Исправлено

- Вершинный свет больше не применяется к спрайтам карты, которые рисуются до прохода света. `ItemHexView::SetupSprite` привязывал к свету своего гекса каждый предмет без `NoLightInfluence`, поэтому плоский статичный предмет (`DrawFlatten` вместе с `Static`, порядок `FlatItemPreLight`) освещался дважды: текстурой света, наложенной поверх него как на землю, и ещё раз светом гекса, подмешанным в цвет, как у стоячего объекта. Рядом с источником света такая лужа или бархан светились ярче окружающей земли. Спрайты с порядком рисования ниже `DrawOrderType::PreLight` теперь получают только свет из текстуры света, то есть освещаются так же, как тайлы. Спрайты после прохода света (стоячие предметы, динамические плоские предметы, криттеры, плоские тела) сохраняют вершинный свет.

### Миграция

- Базовая ревизия `2026.1.122-dev` и версия `2026.1.123-dev`. Миграция проекта не требуется: API, свойства, сериализация, сетевой и ресурсный контракты не меняются, а для самого этого изменения перепечь ресурсов не нужна. Плоские статичные предметы без `NoLightInfluence` теперь темнее и сливаются с землёй рядом с источниками света; проект, который добавлял `NoLightInfluence` таким прототипам только ради устранения свечения, может убрать флаг. Пересоберите клиентскую runtime-библиотеку и хост, чтобы получить изменение.

## 2026.1.122-dev - 2026-11-15

### Исправлено

- Счётчики регрессионной проверки переводов приведены к 360 описаниям частиц в сгенерированной модели; преобразование managed timespan отформатировано по правилам исходников.
- В интеграционных тестах клиента и сервера уточнено пространство имён helper запуска, чтобы unity-сборка не смешивала его с одноимённым helper серверных тестов.
- При исключении обновления кадра анимации индекс, спрайт и визуальные смещения восстанавливаются вместе, чтобы последующее обновление повторило кадр.
- В подробную диагностику shutdown добавлен managed-тип обёртки рядом с именем сущности и id: имя вроде `Player` больше не скрывает тип сущности.
- Зафиксировано решение по контракту native-extension для startup hook загружаемого клиентского runtime в диапазоне интеграции от 2026.1.118-dev до 2026.1.120-dev.
- В регрессионном тесте защищённого канала guard исходящего буфера создаётся напрямую: анализ блокировок Clang видит захват и освобождение. Транзакция сообщения и проверки теста не изменились.
- Опубликованный коммит `2026.1.120-dev` создан 2026-11-13 UTC; в сохранённом заголовке указано 2026-11-12. Это уточнение фиксирует расхождение без изменения опубликованной записи.

### Миграция

- Миграция проекта не требуется; маркер совместимости, ABI и формат ресурсов не изменились. Текст подробной диагностики теперь содержит типы обёрток. Пересоберите и запустите native-тесты с включённым анализом блокировок Clang.

## 2026.1.121-dev - 2026-11-15

### Добавлено

- Добавлены `Game.OnPlayerMovementAuthority` для игровой политики косвенного
  управления движением, привязки к костям и видимым копиям спрайтов
  и `MapSpriteHolder.DepthOffset`. Значения существующих `Elevation`
  и `GetBonePos` сохранены. См. [сетевую авторитетность](../explanation/authority-and-networking/index.md)
  и [подключение частиц](../how-to/content/particle-format.md#integration).
- Добавлен `Critter.GetLastMovingRevision` — ревизия движения, которую имел
  последний остановленный план.

### Исправлено

- Pipelines, pipeline layout и shader modules эффекта Vulkan освобождаются через
  отложенные очереди уничтожения слотов кадров, поэтому выгрузка эффекта при кадре
  в полёте больше не нарушает требование времени жизни pipeline и не останавливает
  устройство.
- Handle изображения Vulkan публикуются только после успешных создания, выделения
  памяти и привязки; staging command buffer вне pending сбрасывается до
  освобождения ресурсов, записанных неудачным созданием texture. Восстанавливаемый
  OOM при submit по-прежнему пробрасывается; остальные отказы submit и любой
  неудачный wait завершают процесс немедленным native-выходом без раскрутки
  очистки GPU или приложения.
- Клетка шага серверного движения и присутствие в поле карты фиксируются вместе,
  поэтому скриптовые реакции на шаг видят их уже перенесёнными. Post-setter или
  повторно входящее событие, уничтожившее либо переместившее криттера, или
  callback допуска, отклонивший зафиксированный шаг, останавливает движение без
  рассогласования клетки с картой.
- Видимые direct-криттеры подготавливаются до `OnRenderMap_BeforeSprites`,
  повторные рисования используют ту же позу. Следующие за костью независимые
  спрайты могут обновляться в этом событии; перепривязка projection частиц
  не продвигает время симуляции.
- После ошибки layout сохраняется согласованность размеров кадра и projection;
  время движения проверяется до замены принятых дорожек и событий завершения.
  Неудачная перестройка meshes отбрасывает частичные batches и допускает повтор
  через `StartMeshGeneration`.
- После ошибки кадра Mapper очищает сцену перед возвратом в application frame.
  Неожиданные исключения операций manager в runtime Effekseer завершают процесс,
  исключая продолжение незавершённой операции. Прежняя обработка ошибок ресурсов
  и render-callback сохраняется.
- Полная очередь запуска сервера формируется до исполнения: после ошибки стадии
  больше не запускаются задания, добавленные вслед за очисткой очереди.
- Выпечка границ Effekseer не зависит от случайного состояния процесса и порядка
  эффектов; явно заданный авторский seed сохраняется.
- Новые частицы модели размещаются после получения полной позы; живые границы
  Effekseer учитывают текущие частицы, а вращения остаются конечными при нулевых
  осях масштаба. Начальное положение сценических частиц задаётся до симуляции.
  События скорости дорожек учитываются на границах кадров, конечные позы и
  callback циклов сохраняют описанную фазовую семантику.
- Финализаторы Mono в браузере завершаются до освобождения backend; владелец
  Managed-списка удерживается при передаче native-массива. Хранилище браузера
  загружается до настроек, сборка browser zlib dispatch исправлена.

### Миграция

- Серверные ревизии подчиняются одному соглашению: `uint64` с именем `*Revision`,
  никогда не `0`, из единой последовательности движка, поэтому значение не
  повторяется между сущностями, сессиями и видами. `Critter.GetMovingUid()`
  (`uint32`, растёт на единицу при каждом старте или остановке плана) заменён на
  `Critter.GetMovingRevision()` (`uint64`, меняется при каждом старте или
  остановке плана, значения не последовательны). Старого метода больше нет:
  скрипты с ним не компилируются (неизвестный член). Найдите использования поиском
  `GetMovingUid`. Сравнивайте ревизии только на равенство; код, считавший
  `GetMovingUid() == saved + 1`, чтобы узнать только что остановленный план,
  использует `GetLastMovingRevision() == saved`, где `saved` — значение
  `GetMovingRevision()`, взятое, пока план был активен. Свойство скрипта, хранившее
  значение, не может быть `uint32`: у свойств нет `uint64`, используйте `int64` и
  явное преобразование. До: `uint id = cr.GetMovingUid(); ... cr.GetMovingUid() ==
  id + 1`. После: `ulong id = cr.GetMovingRevision(); ... cr.GetLastMovingRevision()
  == id`. Сообщения `CritterMove` и `CritterMoveLease` передают ревизию как
  `uint64` вместо `uint32`; маркер совместимости `0.0.90` уже разделяет эти
  стороны, поэтому пересоберите и перепеките все роли вместе и не смешивайте
  стороны соединения. Пересоздайте привязки и пересоберите все роли. Значение
  существует только во время работы и не хранится, поэтому сохранения и формат
  ресурсов не меняются.
- Свойства движка (`CoreProperty`, каждое `///@ ExportProperty`) принимают
  только post-setters. Регистрация преобразующего setter для такого свойства
  (native `Property::AddSetter`, handler AngelScript `Game.AddPropertySetter` со
  значением по ссылке или Managed handler с `ref T`) теперь бросает
  `Engine property accepts post-setters only` при инициализации модулей, до
  начала игры. Найдите такие регистрации поиском `AddPropertySetter(` и
  `AddSetter(` для перечислений свойств движка, чей handler принимает значение
  по ссылке. Перенесите каждую в реакцию после записи только с сущностью
  (Managed `Game.AddPropertyDeferredSetter` или overload `AddPropertySetter` только
  с сущностью), которая читает новое значение и выводит переход из доступного ей
  состояния; свойства, объявленные проектом, сохраняют преобразующие setters.
  Пересоздайте привязки и пересоберите все роли. Само это правило не меняет
  сохранения, ресурсы и сетевой маркер.
- Свойство движка теперь может синхронизироваться без `Mutable`; тогда его пишет
  native-код движка, а скрипты только читают. Так устроен `Map.RemovedStaticItemIds`,
  и pre-setter Engine, отклонявший укорачивающую запись, удалён: скриптовый код,
  присваивающий свойство или пишущий его через `SetAsAny`/`SetAsInt`, теперь
  не компилируется или отклоняется как неизменяемый. Замените такую запись
  вызовом `Map.RemoveStaticItem()`, единственного писателя; он добавляет id
  и возвращает `false` для уже удалённого. Поиском `RemovedStaticItemIds`
  по скриптам убедитесь, что других писателей нет. Пересоздайте привязки,
  пересоберите роли и перепеките метаданные. Сохранённые списки, их
  синхронизация и чтение сохраняют смысл, поэтому сохранения не требуют
  преобразования. Свойство, изменяемое клиентом, по-прежнему должно быть `Mutable`.
- При объединении базовой feature-ревизии `27067e77ac80daf7d0c88a2868224e44948662f2` с master `9af8dc5ff4a80fda232d2539e61c1d0a52f62942` маркер совместимости повышается с master `0.0.89` до `0.0.90`. Пересоберите все native-роли и заново соберите согласованные метаданные и ресурсы; не смешивайте клиент, сервер и ресурсы по разные стороны границы. Выполните промежуточные миграции master по порядку. Само объединение не добавляет преобразования сохранений.
- Независимый спрайт на изменяющейся кости обновляйте и заново прикрепляйте
  в `OnRenderMap_BeforeSprites`. Запросы кости сохраняют чтение готовой позы
  без продвижения времени; время скрытых и внеэкранных моделей сохраняется.
  Пересоберите native-роли и проверьте atlas/direct. Это исправление render-фазы
  не вводит преобразований сохранений или формата ресурсов.
- От Engine `56683c4737ebbb1386ae3365be49416ac1678432` (`2026.1.90-dev`)
  пересоздайте скриптовые привязки и метаданные, пересоберите согласованные
  сервер, клиент, Mapper, Baker и инструменты, полностью выпеките ресурсы и
  упакуйте роли вместе. Маркер совместимости меняется с `0.0.84` на `0.0.85`;
  не смешивайте стороны соединения и выпеченные метаданные по разные стороны
  границы. При откате восстанавливайте соответствующие бинарники и ресурсы
  вместе. Конвертация сохранений для этого изменения не требуется.
- По умолчанию управление движением разрешено выбранному персонажу. Для
  косвенного управления проект подписывается на `OnPlayerMovementAuthority` и
  применяет собственную политику; движок повторно проверяет текущие сессию,
  персонажа, карту и ревизию управления. Нативный
  `Player::HasPlayerMovementControl` удалён; нативные расширения используют то же
  событие. Повторно проверьте транспорт и присоединённые сущности обычными
  клиентами.
- При использовании частиц на костях учитывайте размещение после первой позы
  и расширенные живые границы; до получения позы рисование откладывается.
  `DepthOffset` — конечная поправка глубины в логических пикселях карты,
  по умолчанию нулевая; `Elevation` остаётся независимым. Проверьте слои и
  экранные точки на каждом поддерживаемом рендерере. Для браузера нужны новая
  сборка, проверка обычного выхода и сохранения настроек; прежние записи вне
  постоянного mount автоматически не переносятся.
- Полностью перезапеките существующие ресурсы Effekseer, чтобы заменить ранее
  рассчитанные границы. Фиксированный seed обеспечивает воспроизводимость, но не
  охватывает все траектории; проверьте рамки эффектов в характерных сценах.

## 2026.1.120-dev - 2026-11-12

### Добавлено

- `BuildTools/docs_engine_version.py --write-next --branch master --baseline-git-ref <fetched-master-sha>` записывает следующую master-версию в `VERSION` после подготовки обоих changelog. Он проверяет полный коммит полученной базовой ревизии, переход версии, обе датированные заметки миграции и неизменность текста и порядка предыдущих записей релизов, затем атомарно заменяет `VERSION`. Текущее значение должно быть базовой версией, следующей версией или точным неразрешённым конфликтом слияния `HEAD`/`origin/master`, подтверждённым стадиями индекса; устаревшие или сокращённые базовые ревизии, другие правки и входные данные, изменившиеся во время подготовки, отклоняются. Writer не публикует изменения и не заменяет проверки сборки, интеграции и валидации. Руководство по версиям также фиксирует, что при слиянии опубликованных историй предыдущая вершина master должна остаться на first-parent цепочке цели для проверки `--history`.

### Изменено

- Согласованы контракты feature-ветки для жизненного цикла, движения прикреплённых сущностей, воспроизведения, транзакций сообщений, Mapper и маркеров сборки с изменениями master в настройках, сохранении, синхронизации и больших картах. Приведённые ниже записи feature-ветки сохраняют исходные ревизии и детали миграции: их номера версий совпадают с независимой историей master.
- Завершена проверка сгенерированного API-контракта относительно точной базовой ревизии; исправлены native test helpers и очистка callback для unity-сборки и проверки жизненного цикла. Эти изменения не меняют поведение production runtime.
- Проверка полномочий движения прикреплённого контроллера выполняется запросом `Player::HasPlayerMovementControl` вместо вспомогательной функции серверного файла; решение для всех путей запросов движения не меняется. `Critter.GetAttachedCritterIds` указывает в `Since` свою первую master-версию, `2026.1.120-dev`.
- Клиентский `Net_OnCritterMoveItem` удерживает перемещаемого криттера от поиска до всех script callbacks и прекращает обработку, если callback его уничтожил. Снимки прикреплений не публикуются для криттера в процессе уничтожения.

### Миграция

- Объединены базовая ревизия feature-ветки `589756e6b368f1363b46b160b36a72911d3758b5` (`2026.1.101-dev`) и базовая ревизия master `54863a068c6c0dc73d0660a0147cfff601f74396` (`2026.1.119-dev`). Последовательно примените промежуточные заметки миграции master и записи feature-ветки ниже. Ручной маркер совместимости повышается с `0.0.88` master до `0.0.89`: сохранённая доставка прикреплений для глобальных групп, упорядоченные снимки, полномочия движения прикреплённого контроллера и отказ RPC меняют сетевое и runtime-поведение, которого нет в сборках master `0.0.88`. Клиент, сервер и ресурсы, собранные из master `2026.1.119-dev`, отклоняются этой ревизией, и наоборот. Само объединение не добавляет преобразование сохранённых документов.
- Заново сконфигурируйте и соберите затронутые native-роли, расширения и тесты, создайте согласованные метаданные и managed bindings, затем запеките и разверните серверные и клиентские ресурсы из одной ревизии. Проверьте настройки и пути ресурсов, покрытие владельцев при изменении постоянства, native-потребителей карт и запуск runtime-библиотеки. Откатывайте согласованный комплект бинарных файлов и ресурсов; не смешивайте поколения.

### Записи feature-ветки, сохранённые при объединении

#### Feature branch 2026.1.101-dev - 2026-11-02

##### Исправлено

- Запрошенный cut и gag-callback применяются в одном клиентском поиске пути. Допустимый маршрут через разрешённый gag больше не отбрасывается предварительным поиском без callback.

##### Миграция

- База `c811962f25ae6d551316b76996b5e69e7436fa7a` (`2026.1.100-dev`), новая версия `2026.1.101-dev`: пересоберите Client, Mapper и нативный тестовый host. Сигнатуры callback, координаты гексов, единицы cut, ошибки аргументов и быстрый путь для соседних гексов сохраняют смысл. Восстановлен поиск с положительным cut через разрешённые gag-предметы; преобразование исходников проекта, настроек, сохранённых данных и ресурсов не требуется.
- Нативный владелец карты обрабатывает точную цель при нулевом cut, нормализацию отрицательного cut и начало уже внутри радиуса cut. Отказ callback и сплошные препятствия остаются непроходимыми. Регрессия использует настоящий скриптовый экспорт и конвертацию callback на клиентской карте с полной стеной; игровая и визуальная приёмка проекта выполняются отдельно.
- Ручной маркер совместимости, Managed ABI, сетевой протокол, схемы ресурсов и формат updater не меняются. Сохраняются маркер `0.0.86`, Managed ABI `9`, SpriteResource v3 и snapshot format4. По-прежнему нужна обычная регенерация ревизии и метаданных; при переходе и откате используйте согласованный набор клиента, сервера и ресурсов.

#### Feature branch 2026.1.100-dev - 2026-11-02

##### Исправлено

- Самостоятельный output карты Mapper заканчивается ровно одним LF, сохраняя пустые разделители между секциями.
- При замене карты в контейнере с несколькими картами сохраняется разделитель перед следующей нетронутой секцией; соседние блоки остаются побайтно прежними.
- Документация заморозки Mapper и связанная с исходником проверка согласованы с нормализованной нулевой фазой API из `2026.1.98-dev`; поведение первого кадра при авторинге прежнее.

##### Миграция

- База `f083ca17d5a36d6be921bdd579e48ed556f7694d` (`2026.1.99-dev`) → `2026.1.100-dev`: пересоберите Mapper и native test host, затем повторно сохраните изменённые карты через нативный Mapper. Существующий вход карт, включая прежние пустые строки в конце, по-прежнему читается. Перенос скриптов проекта, настроек, исходников карт или сохранённых данных не требуется; смысл ID карт, значений свойств, порядка размещений и ссылок владения прежний.
- Нормализуется только выбранная карта. Нетронутый последний соседний блок сохраняет прежние байты EOF; не обрезайте весь контейнер и не нормализуйте его другим writer. Проверьте полный канонический diff и заново запеките оба output карты по штатному content workflow.
- API, сеть, managed ABI, схема ресурсов, формат updater и ручной marker совместимости не меняются. Native-регрессии покрывают возвращаемый текст, реальные пути записи на диск, замену первой/средней/последней карты контейнера, побайтное сохранение соседей, повторную загрузку и сохранение; это не квалифицирует другие платформы или весь контент карт встраивающего проекта.

#### Feature branch 2026.1.99-dev - 2026-11-02

##### Исправлено

- Конфигурационные Git-зависимости содержат только файлы, включая первую loose-ссылку ветки после `pack-refs`. Переконфигурация Visual Studio больше не сообщает о Git-каталоге как об отсутствующем файле (`MSB8064`).
- Маркеры native-сборок читают стабильный файл настроенного хеша отдельной цели. Прямая сборка Visual Studio с поздней переконфигурацией уже при первом запуске записывает ту же ревизию проекта, что сгенерированный заголовок и скомпилированный файл.

##### Миграция

- База `027a6b38a343658f383bab3ea613ef173cfc3d32` (`2026.1.98-dev`) → `2026.1.99-dev`: повторите configure и пересоберите затронутые native-цели. Перенос исходников проекта, настроек, контента или сохранённых данных не требуется; смысл identity ревизий проекта и Engine прежний. Обнаружение создания точной Git-ссылки сохраняется для обычных и связанных worktree.
- `WriteBuildHash.cmake` сохраняет прежний литеральный режим `BUILD_HASH` и добавляет взаимоисключающий `BUILD_HASH_INPUT_FILE`. Передайте ровно один непустой литерал либо существующий непустой файл; отсутствующий вход, каталог, пустое или неоднозначное значение отвергаются до изменения результата. Настроенный build helper сам выбирает файловый режим; литеральные вызовы менять не требуется.
- Сеть, managed ABI, схема ресурсов, формат updater и ручной marker совместимости не меняются. Marker остаётся `0.0.86`, Managed ABI `9`, SpriteResource v3 прежний. При откате configure возвращает старый helper; build/package-маркеры по-прежнему должны описывать сопровождаемые бинарники. Fixture-проверки Windows Visual Studio и Ninja отделены от полной сборки/bake проекта и приёмки других платформ.

#### Feature branch 2026.1.98-dev - 2026-11-02

##### Исправлено

- Сохранены циклическое, однократное и замороженное воспроизведение спрайтов при refresh и reentrant-выборе анимации. Введены явные API нормализованной фазы: native `Sprite.GetTime/SetTime` → `GetPhase/SetPhase`, script `Game.SetSpriteTime` → `Game.SetSpritePhase`, `Item.SetAnimTime` → `Item.SetAnimPhase`, а `OnCritterAnimationInit` → `OnCritterAnimationPlaybackInit` с ref `normalizedPosition`.
- Исходящий пакет прерывается при раскрутке writer или ошибке finalization; ранее завершённые пакеты сохраняются, блокировка буфера освобождается. Успешные пакеты сохраняют layout, типы, единицы и порядок полей.
- Владелец инвентаря, перемещаемый предмет и снимок peers удерживаются через синхронные post-setters; обработка останавливается при инвалидировании owner/item и пропускает peers, удалённых reentrant callbacks.
- Сохранён опубликованный контракт монотонного времени отправки движения; real-wire тесты расширены для payload ping, движения и lease, paused/clamped game time и задержанной отправки. Прежние receipts остаются привязанными к исходным sources.

##### Миграция

- База `7bda9a657966d8db2e4328b5402746036564756f` (`2026.1.97-dev`) → `2026.1.98-dev`: примените точные замены native, AngelScript и Managed из [миграции анимации спрайтов](../how-to/migration/script-owned-sprite-animations.md). Старые имена API/событий удалены; неперенесённые вызовы отвергаются компиляцией/bake. Aliases прежних имён и конверсия persisted data не вводятся. Игровые роли анимации и числовые identity сохраняют смысл.
- Перегенерируйте API, bindings и metadata; пересоберите затронутые роли client/server/Mapper/Baker/tests и расширения, затем полностью выпеките один согласованный комплект CoreScripts, assemblies, metadata и packs. Разворачивайте или откатывайте его вместе; смешанные поколения должны отвергаться.
- Ручной marker остаётся `0.0.86`: заменённые идентификаторы callable/события уже хэшируются codegen, а транзакционное восстановление буфера возвращает packet invariant без нового wire field или смены его смысла. Managed ABI `9` и SpriteResource v3 прежние. Повторно проверьте playback/phase, reentrant lifetimes слотов, восстановление после ошибки пакета и реальные transport clocks; окончательная native/build/bake/player-приёмка остаётся отдельной.

#### Feature branch 2026.1.97-dev - 2026-11-02

##### Добавлено

- Client-only `Critter.GetAttachedCritterIds()` возвращает копию полученных упорядоченных ID, включая выгруженные views. Изменение копии не меняет прикрепление или полномочия; `Game.GetCritter(id)` может вернуть null.

##### Исправлено

- После callback перепроверяются разрешение прикреплённого движения, controller/connection/map identity и leases, включая продление и остановку с нулевой скоростью.
- Глобальные снимки прикреплений упорядочены с членством группы и поставленным в очередь контекстом карты; после ограниченного обзора карты они обновляются без раскрытия чужих групп.
- Клиентские пути/cut криттеров используют канонический поиск и отвергают заблокированного соседа. Согласование исключительных слотов не вытесняет multi-item slots и не удерживает недействительные сущности через setter.
- Исходящий client RPC без соединения отклоняется до изменения пакета. Сохранённые destroyed handles допускаются только в существующий native coverage probe `Game.IsEntityLocked`, без захвата cover и ослабления обычной проверки аргументов.
- Индексы поиска уплотняются взаимно однозначной перестановкой позиций документов после существующего фильтра терминов. Сохраняются все документы, метаданные, термины, оценки и порядок вхождений при прежнем пределе размера для каждой локали.

##### Миграция

- База `efefc47f3ace19b4e45428a20c2a1b12fc7f7666` (`2026.1.96-dev`) → `2026.1.97-dev`: объединённый контракт lifecycle/прикреплений повышает manual marker с `0.0.85` до `0.0.86`. Сохранены входящие fault continuation, VisualOffset и исправления координат/сеток. По умолчанию координаты16-битные/4000; типы полей, единицы, ID/defaults, persistence и порядок пакетов сохраняют смысл. Managed ABI9, SpriteResource v3 и snapshot format4 не меняются; преобразование сохранённых данных не требуется.
- Перегенерируйте API/bindings/metadata; пересоберите native-расширения и Client/Server/Mapper/Baker/tests, затем полностью перепеките согласованные CoreScripts, assemblies и packs. Разворачивайте/откатывайте весь набор и отвергайте смешанные поколения. Обработчики движения допускают повторную оценку после callback; RPC ждёт соединения и отменяется/откладывается после отключения. Coverage probe не создаёт отсутствующий API backend.
- Проверьте paths/cut, slot lifetimes, порядок/privacy прикреплений, возврат из обзора, прикреплённое/реентерабельное движение, covers и save/restart через существующих владельцев. Прежние результаты остаются историческими до финальных native/player-проверок объединённого исходника.

## 2026.1.119-dev - 2026-11-10

### Исправлено

- `ClientStartupSettingsHook` теперь вызывается и из загружаемой библиотеки client runtime. `ClientLib.cpp` — runtime, который client host загружает по умолчанию, — создавал `ClientEngine` без hook, тогда как `ClientApp.cpp` (встроенный runtime), `ServerApp.cpp` и `ServerHeadlessApp.cpp` его вызывали; поэтому проект, менявший в нём startup-настройки клиента, видел изменение только во встроенном runtime. Загружаемый runtime теперь вызывает `ClientStartupSettingsHook(GetApp()->Settings, 1, false)` после синхронизации ресурсов и непосредственно перед созданием client, так же, как `ClientApp.cpp`.

### Миграция

- Базовая `2026.1.118-dev`, целевая `2026.1.119-dev`. Миграция проекта не требуется: контракты API, свойств, сериализации, сети и ресурсов не меняются, объявление hook и стандартная заглушка прежние. Проект, уже определяющий `ClientStartupSettingsHook`, теперь получает его вызов и в загружаемом runtime; hook, написанный только под встроенный runtime, стоит один раз пересмотреть, потому что он начинает действовать и в standalone client по умолчанию. Проект без hook сохраняет сгенерированную заглушку. Пересоберите библиотеку client runtime (`<Project>_ClientLib`) и host, чтобы получить исправление.

## 2026.1.118-dev - 2026-11-08

### Исправлено

- Пиксель карты, лежащий ровно на границе гекса вдали от начала координат, теперь разрешается так же, как тот же пиксель вблизи. `GetHexPosCoord()` округлял решёточные координаты через `double`, поэтому граничный пиксель в миллионах пикселей от начала мог выбрать другого соседа, чем его сдвинутая копия; это выявили карты с широкими координатами и тест `GetHexPosCoord far out on a large map`. Решёточные координаты, кубическое округление и проверка попадания теперь считаются точно в целых числах.

### Миграция

- Базовая версия `2026.1.117-dev` → `2026.1.118-dev`. Миграция проекта не требуется: контракты API, свойств, сериализации, сети и ресурсов не затрагиваются. Пиксель ровно на границе гекса может разрешиться в другую соседнюю клетку, чем раньше при округлении с плавающей точкой; теперь результат одинаков на любом расстоянии по карте. Пересоберите клиентскую и серверную роли, чтобы получить исправление.

## 2026.1.117-dev - 2026-11-08

### Исправлено

- Документационный тест безопасности выпуска приведён в соответствие с инициализацией настроек из нулевого профиля. `ResolveSettingValue()` получает режим выпечки параметром, поэтому его проверка target-директив читает `!baking_mode`; тест всё ещё ожидал прежнее выражение через поле и ронял задание документации на каждом коммите после `8b1a9d5547`. Поведение движка не меняется.

### Миграция

- Базовая версия `2026.1.116-dev` → `2026.1.117-dev`. Миграция проекта не требуется: меняется только ожидание документационного теста; контракты API, свойств, сериализации, сети и ресурсов не затрагиваются.

## Ветка fork-audit: 2026.1.117-dev (fix/forks-audit-20261108, 2026-11-08)

Эти заметки опубликованы как запись `Current` боковой ветки `fix/forks-audit-20261108` (база `c5101d149a`, `2026.1.116-dev`; вершина `ef89118d2e`), у которой `VERSION` был `2026.1.117-dev`. Этот идентификатор не совпадает с master-версией `2026.1.117-dev` выше. Master получает эти изменения в `2026.1.123-dev`, запись которой фиксирует, как попало каждое из них. Проект, закреплённый на этой ветке, уже содержит их и при переходе на master применяет записи master начиная с `2026.1.117-dev`.

### Исправлено

- Устранена потеря загрузок текстур SDL_GPU. Серия обновлений регионов многократно переиспользовала один transfer buffer внутри одного командного буфера, и Metal молча отбрасывал часть копий, оставляя области атласа прозрачными. Теперь загрузки отправляются ограниченными порциями, а transfer buffer отправляется до замены. Staging ring на 32 МБ не более чем с четырьмя ring'ами в полёте ограничивает память при загрузке карты вместо роста буфера на каждую загрузку.
- Координаты мыши масштабируются по плотности пикселей окна. SDL сообщает позиции указателя в точках окна, а renderer работает в пикселях, поэтому на 2x-дисплеях клики, наведение, колесо и относительное движение попадали вдвое ближе к левому верхнему углу. `SetMousePosition` переводит позицию обратно в точки.
- Авторитетные слоты экипировки выбранного криттера применяются до обновления его представления и вызова `OnCritterAction`; при переносе в одиночный слот вытесненный предмет перемещается в прежний слот. Невыбранные криттеры заменяют публичный инвентарь даже пустым снимком до обновления представления, поэтому перенос последнего публичного предмета очищает устаревшее отображение экипировки.
- Завершается прерванная очистка журналов восстановления БД. Очистка теперь выводит из обращения и синхронизирует pending-журнал до обрезки committed-progress; пустой pending-журнал при оставшемся committed-progress считается прерванной очисткой, а не поводом для replay. Если очистка не удалась внутри процесса, следующий commit после сбоя backend завершает её до добавления в pending-файл.
- Учитывается точное написание записанных baker-output'ов, поэтому sweep устаревшего регистра не может вернуть намеренно переименованный ресурс к старому имени. Всегда устаревающие output'ы `ConfigBaker` разрешаются лениво через `BakerDataSource`, а не падают с «Baked output is not current for its source inputs».
- Клиентский запрос модели криттера компилируется без предупреждения о неиспользуемой переменной при отключённой поддержке 3D; из `ScriptSystem::FindFunc` удалён неиспользуемый lambda.

### Изменено

- Встроенные примеры обновлены под текущий Engine: сгенерированные enum-дефолты настроек записываются числами, удалённый вход AngelScript `CoreScripts` больше не упоминается, `MinimalMultiplayer` вызывает `AddItem` без удалённого аргумента count, каждый пример объявляет собственную пару ключей secure channel для разработки, а server-таргеты получают runtime-библиотеку Baker.

### Миграция

- База `c5101d149a` (`2026.1.116-dev`) → `2026.1.117-dev`. Сохранённые документы, свойства, схемы ресурсов, сетевые сообщения и маркер `MigrationRule Version` не меняются; пересоберите все нативные роли и Baker. Существующие скрипты и конфиги проекта сохраняют смысл. Журналы, оставленные старым порядком очистки «сначала committed», всё ещё могут требовать изолированной процедуры восстановления, а откат на runtime без обработки выведенного поколения требует пустых журналов. Пакеты примеров нужно перепечь только если проект их использует.

## 2026.1.116-dev - 2026-11-08

### Исправлено

- Восстановлена сборка Linux-сервера. `EntityManager::ReserveRegistrationId()` объявлял атрибут `FO_TSA_EXCLUDES(_registryLock)` после завершающего возвращаемого типа, который clang не разбирает отложенно, поэтому объявленная ниже по классу блокировка считалась неизвестным идентификатором. MSVC атрибут игнорирует, из-за чего на Windows ошибка не проявлялась. Теперь у метода обычный возвращаемый тип, и атрибут разбирается после завершения класса.
- Комментарий класса `StaticMap` и комментарий теста `PathFindingCost` сокращены до двух строк по лимиту аудита стандарта комментариев.

### Миграция

- Базовая версия `2026.1.115-dev` → `2026.1.116-dev`. Миграция проекта не требуется: контракты API, свойств, сериализации, сети и ресурсов не меняются; изменены форма объявления и два комментария. Проектный baseline классификации безопасности исключений по телам функций не затронут, потому что тела функций не менялись.

## 2026.1.115-dev - 2026-11-08

### Исправлено

- Устранено зависание всего сервера между регистрацией сущности и singleton-блокировкой Game. Раз в `Server.EntityIdReserveBatch` id регистрация сохраняла следующую границу `LastEntityId`, удерживая реестр сущностей и ожидая блокировку Game, а владелец `Game.Lock()`, искавший сущность, ждал реестр. Оба потока останавливались, за ними вставали все последующие обращения к свойствам Game, поиски и регистрации сущностей, и пул воркеров вместе с обработкой соединений переставал работать. Теперь новый id резервируется до захвата реестра, граница сохраняется под блокировкой Game без реестра, а `FlushExactEntityId()` сначала захватывает блокировку Game. Порядок покрывает `ServerEntityIdReserveWaitsForGameLockOutsideRegistry`.
- Устранено зависание того же рода между соединением игрока и singleton-блокировкой Game. `Player::Send_LoginSuccess()` и `Player::Send_InitData()` удерживали соединение, пока ждали блокировку Game для кодирования глобальных значений, а поток внутри scope `GameLock`, записывавший публичное свойство Game или вызывавший клиента, ждал это соединение. Теперь глобальные значения кодируются до захвата соединения. Порядок покрывает `PlayerGlobalVarsAreCapturedBeforeTheConnectionIsTaken`.

### Миграция

- База `0d1a56de63` (`2026.1.114-dev`) → `2026.1.115-dev`. Миграция проекта не требуется: id сущностей остаются уникальными и монотонными, граница `LastEntityId` по-прежнему сохраняется раньше выдачи любого id её диапазона, а сохранённые документы, ID свойств, сетевые сообщения, Managed ABI, схемы ресурсов и маркер `MigrationRule Version` не меняются. `Server.EntityIdReserveBatch` должен быть положительным: нулевое или отрицательное значение раньше сохраняло границу ниже выданного id, а теперь отклоняет первую регистрацию с новым id. Пересоберите серверную роль, чтобы получить исправление.

## 2026.1.114-dev - 2026-11-06

### Исправлено

- Общее core-свойство `ExplicitlyPersistent` теперь регистрируется и для custom-типов сущностей. Custom-типы регистрировали только `CustomHolderId` и `CustomHolderEntry`, поэтому `MakePersistent()` с явным запросом, включая скриптовый `Entity.MakePersistent(bool)`, записывал флаг в следующее свойство custom-типа и падал или портил его.
- Перегенерированы справочники API, image-format, map-format и prototype-format, чьи ссылки на исходники устарели после замены лицензионных заголовков на SPDX.

### Миграция

- База `320c982767` (`2026.1.113-dev`) → `2026.1.114-dev`; центральный `MigrationRule Version` `0.0.87` → `0.0.88`. Каждый custom-тип получает persistent core-свойство `bool ExplicitlyPersistent` сразу после `CustomHolderEntry`, поэтому индекс регистрации каждого следующего свойства custom-типа сдвигается на единицу. Переконфигурируйте, пересоберите все native-роли и перезапеките метаданные и скрипты вместе; смешанные сборки и наборы ресурсов отклоняются проверкой совместимости. Сохранённые документы хранят поля по именам и конвертации не требуют: отсутствующее `ExplicitlyPersistent` читается как `false`. Скрипты, вызывающие `Entity.MakePersistent(bool)` для custom entities, теперь работают вместо отказа. Откатывайте бинарники и ресурсы вместе.

## 2026.1.113-dev - 2026-11-06

### Исправлено

- Список восстановления каждого владельца равен сущностям во владении, у которых есть собственная запись: списки карты, инвентаря криттера и вложенного контейнера для предметов, `Map.CritterIds` для криттеров не под управлением игрока, `Location.MapIds` для карт и постоянные записи владельца для пользовательских сущностей. Присоединение и отсоединение постоянной сущности, включение и отключение постоянства меняют список строго; временная сущность его не затрагивает. Включение постоянства создаёт записи потомков раньше записи владельца, а отключение удаляет запись владельца раньше записей потомков, поэтому прерванное изменение оставляет записи без ссылок, а не ссылки на отсутствующие записи.
- Доступ к владельцу списка восстановления сущности проверяется до изменения флагов, хранилища и списка восстановления. Отказ обоих направлений проверен с двумя рабочими потоками; предметы, криттеры, карты и пользовательские сущности проходят настоящие удаление, уничтожение и выгрузку/загрузку.

### Миграция

- База `8b32281d50` (`2026.1.112-dev`) → `2026.1.113-dev`. Аргумент и смысл `MakePersistent(bool)` сохранены. Перед вызовом покройте сущность и владельца её списка восстановления по полному native-графу: непосредственного владельца предмета, карту криттера не под управлением игрока, локацию карты и владельца пользовательской сущности. Проверьте вызовы, меняющие постоянство сущностей во владении, до внедрения. Без покрытия владельца `Entity access without sync` возникает до мутации. Native-вызывающим нужно то же покрытие.
- Пересоберите согласованные server/baker и native-потребителей, обновите справочник API и перезапеките скрипты проекта. ID свойств, объявленные документы, сетевые сообщения, маркер `MigrationRule Version`, Managed ABI и схемы ресурсов прежние. Свойства только для чтения `Map.ItemIds`, `Critter.ItemIds`, `Item.InnerItemIds`, `Map.CritterIds`, `Location.MapIds` и `<Entry>Ids` постоянных записей владельца больше не перечисляют временные сущности, в том числе у временных владельцев; читайте сущности во владении через runtime-методы вроде `Map.GetItems()`, `Critter.GetItems()` или `Location.GetMaps()`. Поиск: `rg -n 'ItemIds|CritterIds|MapIds|InnerItemIds' <project-source-dirs>`. Прежние отсутствующие записи остаются ошибками загрузки; автоматической очистки и починки нет. Сохраните согласованные бинарники/хранилище и проверяйте прежние несогласованные данные изолированным восстановлением. Откат использует предыдущие согласованные бинарники/данные без новой конвертации.

## 2026.1.112-dev - 2026-11-06

### Исправлено

- Плоские спрайты карты упорядочиваются по sub-layer раньше ряда. У плоского спрайта нет ground depth, поэтому ниже `DrawOrderType::NormalBegin` ключ порядка рисования теперь `[group 6][sub-layer 8][gap 4][hex Y 24][hex X 22]`: `Item.DrawOrderSubLayer` — слой рисования, который старше ряда гексов, а ряд и X упорядочивают только спрайты одного sub-layer. Раньше плоская декаль на более позднем ряду перекрывала плоскую метку с большим sub-layer на более раннем ряду, и декали земли проступали сквозь полосу метки везде, где их гекс шёл в порядке после клетки полосы. Ключ стоящих спрайтов не изменился. `Test_MapSprite.cpp` закрепляет оба порядка.

### Миграция

- Базовая ревизия `6ea95ac28d` (`2026.1.111-dev`) → `2026.1.112-dev`. Миграция исходников проекта, генерируемых моделей и сохранённых данных не требуется; хранимые свойства, сетевой протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов не меняются. Нужна пересборка клиента и Mapper; выпечка требуется только чтобы применить контент проекта, который теперь опирается на этот порядок. Плоские спрайты с разными sub-layer могут рисоваться в ином порядке, чем раньше: плоский спрайт с большим `DrawOrderSubLayer` теперь перекрывает меньший на любом ряду, а прежде — только на том же ряду. Спрайты с равным sub-layer сохраняют порядок «ряд, затем X». Проверьте плоские декали с ненулевым sub-layer (например плоский переносимый предмет с `+1`).

## 2026.1.111-dev - 2026-11-06

### Исправлено

- Depth сцены карты отсчитывается от верхней строки пикселей вида, а не от абсолютной глубины карты. `GeometryHelper::GetHexMapDepth(rawHex, hexOffset, elevation, originY)` даёт depth спрайта относительно этой строки с разностью строк в целых числах, `SpriteManager::DrawSprites` принимает строку начала отсчёта, а `MapView::DrawMap` задаёт ortho depth range каждый кадр по виду, а не по углам карты. Вдали от начала карты размером с континент depth в миллионы округляли смещение слоёв и наклон depth стоящих спрайтов, и direct-draw модели и частицы мерцали на стенах; теперь depth сохраняют точность маленькой карты.
- `GeometryHelper::GetHexPosCoord` переводит пиксели экрана и карты в клетки точно: квадратная геометрия решает свою ромбическую решётку в целых числах, поэтому пиксель на краю клетки округляется одинаково в любом месте карты, а гексагональная геометрия находит координаты решётки во `float64_t`. Пиксели в миллионах от начала большой карты больше не попадают у краёв в соседнюю клетку.
- `GeometryHelper::GetLineDirAngle` берёт разность векторов в целых числах до масштабирования, поэтому короткий вектор между далёкими позициями карты сохраняет свой угол.
- Смещение сегмента `MovingContext` возводится в квадрат во `float64_t`; сегмент длиннее примерно 46 000 пикселей раньше переполнял `int32`.
- `MapView::TraceLightLine` трассирует лучи света по номеру шага относительно гекса источника, поэтому лучи заканчиваются на тех же клетках, где бы ни стоял свет; накопитель float раньше уходил далеко на большой карте на величину до пятой части гекса.
- Прокрутка клиента ограничивается областью прокрутки по целочисленным краям относительно вида, поэтому камера далеко на большой карте больше не дрожит у границы области на величину до половины пикселя.
- Поворот тела `ModelInstance` остаётся в пределах одного оборота: завершённый поворот попадает точно в цель, а не добавляет 360 градусов за каждый круг.
- Полёт предмета заканчивается в начальном смещении плюс пройденное направление (`ItemHexView`); раньше конечная точка умножала начальное смещение на расстояние.
- `Map.GetHexScreenPosF` для гексов далеко от вида считается во `float64_t` до сужения экранного результата, а последний шаг симуляции границ SPARK определяется по номеру шага, а не по накопителю float.

### Миграция

- Базовая ревизия `b055b5da22` (`2026.1.110-dev`) → `2026.1.111-dev`. API, настройки, сетевой протокол, `MigrationRule Version`, Managed ABI, сохранённые данные и схемы ресурсов не меняются. Пересоберите все нативные роли. Нативный код, вызывающий `SpriteManager::DrawSprites`, передаёт строку начала отсчёта depth после области отрисовки (`MapView::GetMapDepthOriginY()` для вида карты). Пиксель точно на краю клетки, луч света около ничьей в полгекса и эффект SPARK, чья длительность симуляции попадает на границу шага, могут разрешиться иначе, чем раньше; перепеките ресурсы, чтобы обновить границы частиц.

## 2026.1.110-dev - 2026-11-06

### Изменено

- Тесты больших карт собираются с 16-битными координатами карты: `TraceIsTheSameAnywhereOnTheMap`, `VeryLongTracesReachTheirTargetAndStayInvariant`, `VeryLongSquareTracesFollowTheExactLine` и `PathFinding::RoutesMatchOnContinentSizedMaps` больше не подставляют в размер карты литерал за пределами диапазона `mcoord_t` в пропускаемой ветке широких координат, поэтому `LF_UnitTests` компилируется без `FO_MAP_WIDE_COORDS`.
- Ожидающее чтение запечённой карты в серверном кэше статических карт определяется по общему обещанию, а не по целому значению его адреса. Поведение не меняется.

### Миграция

- Базовая ревизия `9e096e8f6f` (`2026.1.109-dev`) → `2026.1.110-dev`. Меняются только тесты и внутренний токен кэша: настройки, API скриптов, сетевой протокол, маркер `MigrationRule Version`, Managed ABI, сохранённые данные и схемы ресурсов не затронуты, поэтому миграция проекта не требуется. Проекты с 16-битными координатами карты (`FO_MAP_WIDE_COORDS` выключен) собирают тесты `2026.1.109-dev` только с этим шагом; пересоберите все native-роли и тесты.

## 2026.1.109-dev - 2026-11-05

### Изменено

- Блоки `ChunkedTwoDimensionalGrid` индексируются двухуровневой таблицей: верхний уровень хранит по одному владельцу на 32x32 слота блоков, а таблица слотов выделяется при первой записи внутри неё. Сетка максимального размера карты больше не выделяет индекс блоков размером с карту (512 МБ для 128 000 ячеек по стороне при блоках по 16 ячеек). Адреса полей, чтение пустых ячеек и семантика изменения размера не меняются.
- Применённый свет каждого поля клиентской карты хранится в `MapView::Field::Light` вместо плотного буфера цветов на всю карту. `MapView::SetupSpriteLight(mspr, corner)` находит гекс спрайта и соседей по углу и записывает эти поля; `MapSprite::SetLight` теперь принимает три готовых указателя на свет. Resize в Mapper не требует прохода по свету каждой ячейки.
- Группы крыш на клиенте нумеруются по отслеживаемому множеству полей с крышами в прежнем порядке (сначала x, затем y); у карты без осевой области прокрутки очищаются только ранее заблокированные поля; представления за пределами нового размера карты удаляются по спискам представлений. Номера групп и заблокированные ячейки не меняются.
- Индекс блоков поиска пути занимает окно вокруг старта, которое допускает ограничение длины (`MaxLength` плюс контур мультигекса и кольцо цели, с обрезкой по карте), а не всю карту, поэтому поиск на карте размером с континент стоит столько же, сколько на маленькой; пробник замкнутости отдельно учитывает гексы, которые он заливает за пределами окна. Маршруты не меняются.
- Запечённое серверное содержимое proto-карты читается при первой надобности, а не при старте сервера. `MapManager::LoadFromResources()` только проверяет, что у каждого `.fomap-bin-server` есть proto-карта; `MapManager::GetStaticMap()` читает содержимое при первом использовании (экземпляр карты, `Map.LoadRuntimeStaticItems`, `Map.GenerateContent` или `Game.GetStaticItemsForProtoMap`) и кэширует его; одновременные первые запросы одной карты используют одно чтение. Повреждённый или отсутствующий файл карты сообщается в этот момент как `MapManagerException`, а не срывает старт.
- `LineTracer` трассирует линию во `float64_t` относительно её стартового гекса, в квадратной геометрии берёт каждую позицию из номера шага, а не из суммы шагов, а форма с углом и расстоянием пускает луч из гекса в начале карты с той же чётностью столбца, что у старта. Округление больше не зависит ни от того, где на карте лежит линия, ни от её длины: линия далеко на карте размером с континент проходит те же шаги, что и та же линия у начала координат, а квадратная линия длиной в десятки тысяч клеток остаётся на клетках, ближайших к её точному ходу. Раньше маршрут `FreeMovement`, выпрямляемый около координаты 120 000, мог уходить на долю гекса. В любом месте карты выпрямленный маршрут теперь может выбрать другой из двух почти равных гексов; результаты, достижимость и длины маршрутов поиска пути в остальном не меняются.

### Добавлено

- Добавлены математические константы `float64_t` `SQRT3_FLOAT64`, `SQRT3_X2_FLOAT64`, `RAD_TO_DEG_FLOAT64` и `DEG_TO_RAD_FLOAT64` рядом с их аналогами `float32_t` в `BasicCore.h`, а также `wrap_angle(angle)` в `SafeArithmetics.h`: он сворачивает угол в градусах любого вещественного типа целыми оборотами в [0, 360] (отрицательный целый оборот даёт 360).
- Добавлен `TwoDimensionalGrid::ClearArea(origin, size)`, реализованный статической, чанковой и динамической сетками. Он сбрасывает все ячейки обрезанного прямоугольника; сетка чанков освобождает полностью покрытые блоки и опустевшие таблицы слотов. `ChunkedTwoDimensionalGrid::GetAllocatedChunkCount()` сообщает число выделенных блоков.
- Добавлена загрузка содержимого других карт в экземпляр карты во время работы. Серверный и клиентский `Map.LoadRuntimeStaticItems(mapPid, destHex, idOffset)` копируют статические предметы proto-карты `mapPid` в карту как статические предметы времени выполнения так, что первый гекс источника попадает в `destHex`, и возвращают идентификаторы копий, каждый из которых — запечённый идентификатор плюс `idOffset` (перегрузка с `sourceHex` и `sourceSize` перед `idOffset` копирует только предметы этой области, и её первый гекс попадает в `destHex`); идентификатор, который переполняется, равен нулю, повторяется или уже занят на карте, отклоняет всю загрузку; `Map.UnloadRuntimeStaticItems(runtimeStaticItemIds)` удаляет их, а клиент освобождает оставшиеся пустыми блоки полей. Серверный `Map.GenerateContent(mapPid, destHex)` создаёт криттеров и динамические предметы proto-карты как сущности карты и возвращает их идентификаторы. Статические предметы времени выполнения участвуют во всех статических запросах, блокировке и триггерах наравне с запечёнными, не сохраняются и не могут попасть в `RemovedStaticItemIds`. Серверные `Game.LoadStaticMap(mapPid, asyncLoad)` и `Game.LoadStaticMaps(mapPids, asyncLoad)` заранее читают содержимое одной или нескольких proto-карт в вызывающем потоке или в рабочих потоках со сразу возвращающимся вызовом, `Game.UnloadStaticMap(mapPid)` освобождает его, когда ни один экземпляр карты его не использует, а `Game.IsStaticMapLoaded(mapPid)` сообщает о завершённом чтении.

### Миграция

- Базовая ревизия `90061a40d4` (`2026.1.108-dev`) → `2026.1.109-dev`; возвращается работа по большим картам, откаченная в `2026.1.103-dev`. Настройки, сетевой протокол, маркер `MigrationRule Version`, Managed ABI, сохранённые данные и схемы ресурсов не меняются; конвертация контента и сохранений не требуется. Скриптовый API только получает перечисленные выше методы. Пересоберите все нативные роли (Server, Client, Mapper, Baker и тесты) и перегенерируйте оба скриптовых бэкенда, потому что меняются шаблон сетки и раскладки `MapView` и `Map`. `StaticMap::ApplyItemToField()` становится приватным членом, `StaticMap::MergeFieldInto(hex, field)` добавляет предметы карты на гексе в другое поле, а `StaticMap::BuildFieldWithout()` больше не `const`, потому что оба отдают предметы карты как изменяемые.
- Запечённые карты больше не читаются при старте: первый экземпляр карты читает свой файл в создающем потоке, а ошибка в карте, которую никто не создаёт, остаётся незамеченной. Проект, полагавшийся на проверку всех запечённых карт при старте, может вызвать `Game.LoadStaticMap(mapPid, false)` для каждой из них в отдельной проверке. Нативный код, вызывавший `MapManager::GetStaticMap()` для отсутствующего файла, раньше получал проваленный поиск, теперь — `MapManagerException`.
- Нативный код: замените `mspr->SetLight(corner, map->GetLightData(), map->GetSize())` на `map->SetupSpriteLight(mspr, corner)`; `MapView::GetLightData()` удалён, и прежний вызов плотного буфера больше не компилируется. Найдите вызовы через `rg -n "GetLightData|SetLight\(" SourceExt` (или нативные корни проекта). Собственный наследник `TwoDimensionalGrid` должен реализовать `ClearArea`; чисто виртуальный метод сообщит об отсутствующем переопределении при компиляции.
- Владельцы приёмки: случаи `TwoDimensionalGrid` (индекс размером с континент, освобождение области, ограниченные циклы загрузки/выгрузки, `ClearArea` динамической и статической сеток), `ClientMaximumSizeMapLoadsWithoutMapSizedWork`, `PathFinding::RoutesMatchOnContinentSizedMaps`, `MapLoadsAndUnloadsContentOfOtherMaps`, `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps` и существующие случаи статических карт, удаления, крыш, света, прокрутки и hit-test.

## 2026.1.108-dev - 2026-11-05

### Изменено

- Исправлены тестовые фикстуры для чистых настроек metadata, монтирования ресурсов packaged viewer и переводов строк встроенного профиля в Windows и Linux.

### Миграция

- Миграция проекта не требуется: изменения затрагивают только тесты и сохраняют runtime, resource, ABI и сетевые контракты.

## 2026.1.107-dev - 2026-11-05

### Изменено

- Отделены начальные `SetupConfigAtPath`, `SetupInternalConfig`, `SetupResourceConfig` и `SetupDefaultSettings` от частичных `Apply*` overlays. Каждый setup требует чистого нулевого snapshot; повторный/смешанный setup отвергается до изменения, ошибка file/profile setup допускает повтор. Успешный setup не добавляет clear/default-проход.
- Packaged marker закрыт в application initialization. Runtime читает режим и identity из settings; C++ pack mounts получают явный режим первым аргументом, auto settings — runtime identity. Форматы config/metadata не меняются.
- После обновления ресурсного конфига перезапуск требуется только при изменении итоговых движковых настроек или объявлений пакетов. Игровые/custom значения, удалённые настройки и typed caches обновляются до создания ClientEngine; приоритет local/CLI/auto и storage native-полей сохраняются.
- Адресный отказ для прежних `Baking.ResourcesDir`, `Baking.CacheResources`, `Baking.PlatformBinaries`, `Baking.ClientResources` и `Baking.ServerResources` отмечен `FO_TEMPORARY_COMPAT(RetiredBakingDirectorySettings, "2026-12-31")` в реализации и проверках отказа. Маркер задаёт срок удаления этой диагностики и не добавляет runtime-работы или aliases старых имён.
- Упаковщик переносит строку `Common.ResourcesPath` главной секции в первую строку каждого встроенного профиля, чтобы bootstrap находил её сразу. Значение и порядок остальных строк сохраняются; полные ресурсные профили и исходные baked-файлы не меняются.
- Игровые interthread-клиенты запрашивают common resource descriptor своей общей раздачи; updater-соединения и сетевые игровые клиенты сохраняют выбор platform-specific payload. Проверки хешей и metadata остаются строгими.
- Разделены полные ресурсные профили (`.fomain-server/client`) и встроенные профили движка/bootstrap (`.fomain-embedded-server/client`). Executables и updater runtime modules получают embedded-профиль; загрузка ресурсов и настройки упаковки используют полный профиль. Для упаковки нужны оба выхода.
- Запуск применяет один полный профиль на нулевой объект: ресурсный при наличии, иначе бинарный. Bootstrap сканирует только зашитую `Common.ResourcesPath`; невыбранный профиль не разбирается и не применяется. Unpackaged-запуск применяет авторские config/sub-config без reference defaults. Local preferences, CLI и auto сохраняют порядок; CLI и auto вызываются по одному разу. Packaged sub-config сообщает `FO_VERIFY_AND_CONTINUE`.
- Config/ClientConfig bakers опускают типизированные нули и сохраняют все ненулевые объявленные game values. Resource config инициализирует чистые settings до overlays; повторные или неверные вызовы запрещены, debug полностью проверяет нулевые поля. Флаг чистоты и replacement copy/allocation успешной загрузки удалены; неудачный частичный Apply восстанавливает нулевой snapshot. Обычные Apply сохраняют overlay-семантику. Updater сравнивает исходный текст до валидации, проверяет изменённый профиль один раз и переносит preferences перед restart при смене cache path.
- Вместо `Baking.ServerResources` / `Baking.ClientResources` используется runtime-настройка `Common.ResourcesPath=Resources`. Server package хранит собственные паки в корне, клиентскую раздачу — в `Client`. CLI overrides и Android APK asset URI сохраняются. CMake-параметров каталога ресурсов нет.
- Metadata Setting содержит только имя/тип; удалены initial-value storage и применение в BaseEngine. Проверка полноты авторских значений сохраняется, включая явно пустые значения. Metadata file version повышена с 5 до 6.
- Резерв встроенного конфига увеличен с 20000 до 40000 байт; packager проверяет реальную ёмкость каждого бинарника.

### Миграция

- Переименуйте C++ `ApplyConfigAtPath`, `ApplyInternalConfig`, `ApplyResourceConfig` и `ApplyDefaultSettings` в соответствующие `Setup*`. Выбирайте один базовый источник до overlays; `ApplyConfigFile` остаётся для preferences и частичного ввода. Fixtures, читавшие root поверх defaults, должны сразу создаваться из root. Состояние полноты различает fresh/initialized/complete при прежнем смысле `HasCompleteConfig`. Пересоберите native consumers; смена API не добавляет metadata/serialized/network migration.
- Основной загрузчик использует существующий StandaloneClient для клиентских writable overlays; server/tool profiles читаются из base packs. Packaged embedded-клоны указывают на дочерний Client серверной раздачи. Диапазоны game integers и разрешение enum проверяются до фильтрации нулей.
- Baked-профили содержат комментарий native-совместимости. После native-first restart standalone-клиент откладывает прежние/несовместимые optional profiles и применяет embedded fallback с engine/bootstrap-настройками без разбора старых ключей; следующая синхронизация устанавливает соответствующий профиль. Aliases прежних имён и дополнительных Apply нет. При первом внедрении сохраните расположение кэша либо явно перенесите preferences до native-only перехода.
- Перенесите настройки каталогов в Common: `Common.ResourcesPath`, `Common.CachePath` (прежняя `Baking.CacheResources`) и `Common.PlatformBinariesPath`. Обновите авторские конфиги, generated/native readers, упаковку и CLI flags; прежние Baking keys отвергаются.
- База `3d56c1f3f9` (`2026.1.106-dev`) → `2026.1.107-dev`; центральный `MigrationRule Version` `0.0.86` → `0.0.87`. Повторите configure, пересоберите все native-роли/client runtime libraries, выполните один rebake metadata/config/scripts и переупакуйте все поставляемые targets. Metadata v5/трёхколоночный Setting отвергается. Конверсия persisted entities/properties не нужна; Managed ABI остаётся 9.
- Замените обе старые настройки и native/generated/CLI consumers на `Common.ResourcesPath`. Создайте серверную поставку заново: `<ResourcesPath>/` и `<ResourcesPath>/Client/`; обновляйте deployment/smoke paths совместно из одного bake. Content Showcase сохраняет `Resources-Baked` в авторском конфиге. Для rollback храните согласованный прежний native/resource комплект.
- Resource reader получает `ReadResourceConfig(const FileSystem& metadata, bool required)`. Caller монтирует Metadata view перед чтением. ApplicationInit сканирует каноническую строку embedded ResourcesPath перед поиском ресурсов; ResourceApply не читает binary. При переносе каталога обновите встроенный locator либо задайте CLI override. Выбранный профиль владеет всеми значениями, включая прежние metadata values.
- Задавайте все обязательные настройки, включая намеренные нули; фильтруйте только baked profiles. Строки `0`/`false`, непустые массивы и runtime directives сохраняют смысл. BootstrapGameSettings выбирает единственные игровые значения, включаемые в embedded config. Обновите fixtures, ожидающие неявные unpackaged defaults или metadata values; явные defaults применяйте только при необходимости fixture.
- Поставляйте совместимый native runtime до zero-based ресурсов. Native promotion/restart предшествует resource synchronization/restart; платформам без native self-update нужен новый bundle. Не выдавайте эти профили runtime, восстанавливающему defaults или metadata baseline. Offline-смена cache path требует явного переноса preferences; live updater сохраняет существующий destination.

## 2026.1.106-dev - 2026-11-04

### Исправлено

- Тест переводов генерируемых описаний согласован с существующим описанием `Game.SimulateTouchScroll`: 5003 переведённые записи в девятнадцати доменах, включая 2596 описаний API. Строгие проверки полноты, стабильных locator и отсутствующих переводов сохранены.

### Миграция

- Базовая ревизия `4375450b39` (`2026.1.105-dev`) → `2026.1.106-dev`. Миграция исходников проекта, контента, генерируемых моделей и сохранённых данных не требуется: обновление меняет только устаревшие ожидания теста и заметки о выпуске. Переведённое описание уже существует в source-owned каталоге. Runtime-декларации, существующие значения, владение, сетевой протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов остаются прежними; дополнительной границы пересборки или выпечки нет.

## 2026.1.105-dev - 2026-11-04

### Исправлено

- Изолированная фикстура coverage-companion загружает настоящие обёртки команд CMake перед стадией Applications. `AppendSourceProperty` теперь имеет ту же реализацию, что при обычной конфигурации; проверки повторного использования библиотек, профилей quick exit и instrumentation помощника хеширования пакетов ресурсов сохранены.

### Миграция

- Базовая ревизия `28b3a9b22a` (`2026.1.104-dev`) → `2026.1.105-dev`. Миграция исходников проекта, контента, генерируемого API и сохранённых данных не требуется: меняются только тестовая фикстура и её документация. Production-поведение CMake, runtime-декларации, существующие значения, владение, сетевой протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов остаются прежними. Выполните `python -m pytest BuildTools/tests/test_codecoverage_llvm_objects.py`; пять конфигураций платформ упражняют настоящую стадию CMake на хосте и не подтверждают runtime другой платформы. Дополнительной границы пересборки или выпечки нет.

## 2026.1.104-dev - 2026-11-04

### Исправлено

- Фиксированные ожидания API-теста согласованы с существующим экспортом `Game.SimulateTouchScroll`: 2593 source-owned символа, включая 2592 experimental и один internal. Независимая сверка inventory исходников и модели сохранена.

### Миграция

- Базовая ревизия `0bd0702354` (`2026.1.103-dev`) → `2026.1.104-dev`. Миграция исходников проекта, контента и сохранённых данных не требуется: обновление меняет только ожидания теста и заметки о выпуске. Runtime-декларации, генерируемые модели API, значения по умолчанию, единицы, идентификаторы, владение, сетевой протокол, `MigrationRule Version`, Managed ABI и схемы ресурсов остаются прежними; дополнительной границы пересборки или выпечки нет. Миграции предыдущих обновлений по-прежнему выполняются по порядку.

## 2026.1.103-dev - 2026-11-04

### Изменено

- Откачена интеграция больших карт, опубликованная как `2026.1.102-dev` (`82ac7d57fe`..`72c1be91a0`): она попала в master без ревью и возвращается pull request'ом. Исходники, скрипты, сгенерированные модели и документация снова соответствуют `2026.1.101-dev`.

### Миграция

- Базовая ревизия `72c1be91a0` (`2026.1.102-dev`) → `2026.1.103-dev`. Код, собранный на `2026.1.102-dev` и использующий `Map.LoadStaticItems`, `Map.UnloadStaticItems`, `Map.GenerateContent`, `Game.LoadStaticMap`, `Game.LoadStaticMapsAsync`, `Game.IsStaticMapLoaded`, `Game.UnloadStaticMap`, `Game.OnGenerateStaticItemIds`, `TwoDimensionalGrid::ClearArea` или `MapView::SetupSpriteLight`, не компилируется до принятия pull request; заметки `2026.1.101-dev` действуют без изменений. Пересоберите все нативные роли, перегенерируйте оба скриптовых бэкенда и перепеките ресурсы вместе; `MigrationRule Version` остаётся `0.0.86`, Managed ABI — `9`.

## 2026.1.102-dev - 2026-11-04

### Изменено

- Блоки `ChunkedTwoDimensionalGrid` индексируются двухуровневой таблицей: верхний уровень хранит по одному владельцу на 32x32 слота блоков, а таблица слотов выделяется при первой записи внутри неё. Сетка максимального размера карты больше не выделяет индекс блоков размером с карту (512 МБ для 128 000 ячеек по стороне при блоках по 16 ячеек). Адреса полей, чтение пустых ячеек и семантика изменения размера не меняются.
- Применённый свет каждого поля клиентской карты хранится в `MapView::Field::Light` вместо плотного буфера цветов на всю карту. `MapView::SetupSpriteLight(mspr, corner)` находит гекс спрайта и соседей по углу и записывает эти поля; `MapSprite::SetLight` теперь принимает три готовых указателя на свет. Resize в Mapper не требует прохода по свету каждой ячейки.
- Группы крыш на клиенте нумеруются по отслеживаемому множеству полей с крышами в прежнем порядке (сначала x, затем y); у карты без осевой области прокрутки очищаются только ранее заблокированные поля; представления за пределами нового размера карты удаляются по спискам представлений. Номера групп и заблокированные ячейки не меняются.
- Если у карты больше 65 536 блоков поиска, поиск пути индексирует блоки через хеш-таблицу вместо индекса размером с карту на каждый поиск. Меньшие карты сохраняют плотный индекс; маршруты не меняются.
- Запечённое серверное содержимое proto-карты читается при первой надобности, а не при старте сервера. `MapManager::LoadFromResources()` только проверяет, что у каждого `.fomap-bin-server` есть proto-карта; `MapManager::GetStaticMap()` читает содержимое при первом использовании (экземпляр карты, `Map.LoadStaticItems`, `Map.GenerateContent` или `Game.GetStaticItemsForProtoMap`) и кэширует его; одновременные первые запросы одной карты используют одно чтение. Повреждённый или отсутствующий файл карты сообщается в этот момент как `MapManagerException`, а не срывает старт.

### Добавлено

- Добавлен `TwoDimensionalGrid::ClearArea(origin, size)`, реализованный статической, чанковой и динамической сетками. Он сбрасывает все ячейки обрезанного прямоугольника; сетка чанков освобождает полностью покрытые блоки и опустевшие таблицы слотов. `ChunkedTwoDimensionalGrid::GetAllocatedChunkCount()` сообщает число выделенных блоков.
- Добавлена загрузка содержимого других карт в экземпляр карты во время работы. Серверный и клиентский `Map.LoadStaticItems(mapPid, offset)` копируют статические предметы proto-карты `mapPid` со сдвигом гексов на `offset` и возвращают идентификаторы копий (перегрузка с `sourceHex` и `sourceSize` копирует только предметы этой области, и её первый гекс попадает в `offset`), которые выбирают обработчики нового серверного и клиентского события `Game.OnGenerateStaticItemIds(map, mapPid, offset, itemIds)`; `Map.UnloadStaticItems(ids)` удаляет их, а клиент освобождает оставшиеся пустыми блоки полей. Серверный `Map.GenerateContent(mapPid, offset)` создаёт криттеров и динамические предметы proto-карты как сущности карты и возвращает их идентификаторы. Загруженные статические предметы участвуют во всех статических запросах, блокировке и триггерах наравне с запечёнными, не сохраняются и не могут попасть в `RemovedStaticItemIds`. Серверные `Game.LoadStaticMap(mapPid)` и `Game.UnloadStaticMap(mapPid)` заранее читают содержимое proto-карты и освобождают его, когда ни один экземпляр карты его не использует; `Game.LoadStaticMapsAsync(mapPids)` читает несколько карт в рабочих потоках и сразу возвращается, а `Game.IsStaticMapLoaded(mapPid)` сообщает о завершённом чтении.

### Миграция

- Базовая ревизия `20998dd3e8` (`2026.1.101-dev`) → `2026.1.102-dev`. Настройки, сетевой протокол, маркер `MigrationRule Version`, Managed ABI, сохранённые данные и схемы ресурсов не меняются; конвертация контента и сохранений не требуется. Скриптовый API только получает перечисленные выше методы и событие. Пересоберите все нативные роли (Server, Client, Mapper, Baker и тесты) и перегенерируйте оба скриптовых бэкенда, потому что меняются шаблон сетки, раскладки `MapView` и `Map` и список событий.
- Запечённые карты больше не читаются при старте: первый экземпляр карты читает свой файл в создающем потоке, а ошибка в карте, которую никто не создаёт, остаётся незамеченной. Проект, полагавшийся на проверку всех запечённых карт при старте, может вызвать `Game.LoadStaticMap(mapPid)` для каждой из них в отдельной проверке. Нативный код, вызывавший `MapManager::GetStaticMap()` для отсутствующего файла, раньше получал проваленный поиск, теперь — `MapManagerException`.
- Нативный код: замените `mspr->SetLight(corner, map->GetLightData(), map->GetSize())` на `map->SetupSpriteLight(mspr, corner)`; `MapView::GetLightData()` удалён, и прежний вызов плотного буфера больше не компилируется. Найдите вызовы через `rg -n "GetLightData|SetLight\(" SourceExt` (или нативные корни проекта). Собственный наследник `TwoDimensionalGrid` должен реализовать `ClearArea`; чисто виртуальный метод сообщит об отсутствующем переопределении при компиляции.
- Владельцы приёмки: случаи `TwoDimensionalGrid` (индекс размером с континент, освобождение области, ограниченные циклы загрузки/выгрузки, `ClearArea` динамической и статической сеток), `ClientMaximumSizeMapLoadsWithoutMapSizedWork`, `PathFinding::RoutesMatchOnContinentSizedMaps`, `MapLoadsAndUnloadsContentOfOtherMaps`, `ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps` и существующие случаи статических карт, удаления, крыш, света, прокрутки и hit-test.




## 2026.1.101-dev - 2026-11-03

### Исправлено

- Последовательности направлений native-импорта изображений хранятся в Engine `array`, устраняющем аварийное завершение GCC 13.3 при агрегатной инициализации FOFRM/FRM и их потребителей Baker/Mapper. Сохранены семь дополнительных направлений, пустые начальные значения, порядок, данные кадров и сериализация SpriteResource v3.
- Фабрика сервера fixture updater квалифицирована, чтобы обычная и unity-сборки native-тестов выбирали одни и те же ресурсы интеграции.

### Добавлено

- `Game.SimulateTouchScroll(pos, offsetPos)` передаёт агрегированный жест прокрутки через обычный путь клиентского ввода, обновляя `MousePos` и отправляя `OnTouchScroll` со знаковыми координатами в пикселях. Операция доступна скриптам Client/Mapper в обоих backend; встроенные события движка сохраняют скриптовую поверхность только для подписки.

### Миграция

- База `1ad91af9998feab93c63d6abc9932bcc4db21fdc` (`2026.1.100-dev`); новая версия `2026.1.101-dev`. Тип native-поля `ImageImport::FrameCollection::Dirs` заменён с `FrameSequence[MAX_DIRS_MINUS_ONE]` на `array<FrameSequence, MAX_DIRS_MINUS_ONE>`. `Main` остаётся нулевым направлением; семь дополнительных последовательностей сохраняют порядок, независимые длительности, движение/привязку, индексы общих кадров, владение при copy/move и пустое начальное состояние. Миграция хранилища направлений не меняет скриптовые API и авторские assets. Добавление симуляции прокрутки расширяет source-owned API inventory; перегенерируйте bindings и метаданные вместе с обоими скриптовыми backend.
- Найдите в собственных native-loader `FrameCollection`, `.Dirs`, ссылки на C-массив и неявные преобразования в указатель. Сохраните обход диапазона и доступ к элементам; для знакового ненулевого направления используйте `collection.Dirs[numeric_cast<size_t>(direction - 1)]`. Замените `FrameSequence* first = collection.Dirs;` на span с размером, где возможно, либо на `FrameSequence* first {collection.Dirs.data()};` только на конечной границе внешнего API. Перегрузка только для C-массива и старое неявное преобразование в указатель теперь не компилируются; совместимого преобразования нет. Перекомпилируйте собственные loader с выбранными заголовками, включая подключаемые через `ImageBaker::AddLoader`.
- Переконфигурируйте и пересоберите Baker, Mapper, native-тесты и затронутые расширения, перегенерируйте метаданные, затем запеките единый согласованный набор ресурсов клиента и сервера перед упаковкой. Layout native-записи зависит от ревизии: пересоберите бинарные расширения и заменяйте их вместе с host. Преобразование сохранений, переименование свойств/идентичностей, смена сетевого протокола, повышение маркера Managed ABI и смена схемы SpriteResource не требуются; `MigrationRule Version` остаётся `0.0.86`, Managed ABI — `9`, контейнер изображений — v3. С добавлением меняются генерируемый dense inventory методов и хеш содержимого ABI; метаданные, bindings и сборки должны происходить из одного bake. Сохраните резервную копию исполняемых файлов и ресурсов и откатывайте их вместе.
- Проверьте затронутые Fofrm/Frm translation units GCC 13.3, native-случаи импорта/преобразований/зависимостей изображений и неверных loader, затем обычные/unity native-тесты и bake встраиваемого проекта. Проверки компилятора не подтверждают runtime другой платформы и видимую приёмку проекта.

## 2026.1.100-dev - 2026-11-03

### Исправлено

- Native guard сетевых буферов создаются непосредственно, чтобы Clang Thread Safety Analysis связывал инициализацию фигурными скобками с захватом блокировки. Сохраняются ID сообщений, операции с данными, явные unlock/relock и прежнее время жизни именованного либо временного объекта полного выражения.
- Scoped lock DNS-поиска объявляется непосредственно для сборок с аннотированной libc++. В двух AngelScript test helpers явно указан локальный тип `data_writer`; после исправления include форматтера обновлены генерируемые ссылки API на строки исходников.
- Для слотов кадров Vulkan используется Engine `array`, устраняющий аварийное завершение GCC 13.3 при создании агрегатного контекста рендерера. Число слотов, начальное состояние и циклическая индексация сохраняются. В native-тестах логирования завершена инициализация платформенного пути пустого журнала фигурными скобками.
- Отдельное присваивание результата try-lock сохраняет связь захвата в анализаторе Clang для тестов синхронизации. Fixture отказа updater повреждает файл на месте, чтобы закреплённый reader получил изменённые байты; атомарная публикация корректно сохраняет снимок уже открытого reader.

### Миграция

- База `9d838ea0ab99895e2063da56fa128e3a36258546` (`2026.1.99-dev`); новая версия `2026.1.100-dev`. API не добавляются и не удаляются; преобразование сохранений не требуется. Содержимое буферов, ID сообщений, владение и поведение при раскрутке стека сохраняются; сетевой протокол, `MigrationRule Version` `0.0.86`, Managed ABI `9` и схемы ресурсов не меняются.
- В native-потребителях с guard из результата фабрики внутри фигурных скобок замените `auto output {connection->WriteMsg(message)};` на `ServerConnection::OutBufAccessor output {connection, message};`, `auto output {connection->WriteBuf()};` на `ServerConnection::OutBufAccessor output {connection, std::nullopt};`, а `auto input {connection->ReadBuf()};` на `ServerConnection::InBufAccessor input {connection};`. Эти существующие конструкторы и фабрики остаются доступны. Непосредственное создание устраняет диагностику Clang об освобождении незахваченной блокировки; подавлять её не следует. Для receiver-ссылки используйте `make_ptr(&connection)`. Сохраняйте временные guard временными до прежней границы полного выражения; см. [локальные переменные](../contributing/coding-contracts/local-variables.md#инициализация-через-фигурные-скобки).
- Переконфигурируйте и пересоберите затронутые native-приложения, тесты и собственные расширения, перегенерируйте метаданные и выпеките единый согласованный набор ресурсов клиента и сервера. Откатывайте исполняемые файлы вместе с соответствующими ресурсами.

## 2026.1.99-dev - 2026-11-03

### Изменено

- Удалён лимит размера поисковых индексов документации в байтах. Полные английский и русский индексы генерируются без ограничения объёма; состав документов, правила токенов и проверки поиска сохраняются.

- Опубликованная ветка нативного рефакторинга согласована с master `ac37c9d217b314b3f3a1f567f67be535cfe15cac` (`2026.1.98-dev`). Сохранены формат спрайтов v3, независимые временные шкалы направлений, преобразования и зависимости FOFRM, настраиваемые координаты карт, клиентская конфигурация пакетов и обработка ошибок Managed-событий без результата из master.
- Типы `checked_add/sub/mul/div` выводятся из одинаковых типов операндов; внутренние количества, размеры и общие индексы используют знаковые фиксированные типы. На границах контейнеров, внешних API и сериализации остаются проверяемые преобразования. Арифметика проверяется до изменения буфера, выделения памяти, рисования и деления.
- Обычные нативные записи остаются пассивными, их операции вынесены в свободные функции; поведение и владельцы времени жизни инкапсулированы в классах. Essentials, настройки и `ExportValueType` сохраняют API структур. Уточнены верхний публичный блок запросов и осмысленные `[[nodiscard]]`, смысловые интервалы и описания синхронизации. Определения переменных инициализируются скобками с сохранением выбора перегрузок, размера контейнеров и типов.

### Миграция

- Это шаг интеграции исходников с `2026.1.98-dev` на `2026.1.99-dev`. Пересоберите Server, Client, Mapper, Baker, тесты и собственные нативные расширения, регенерируйте метаданные и запеките согласованные ресурсы. При обновлении старого feature checkout применяются сохранённые входящие миграции спрайтов v3, FOFRM и конфигурации из версий 64–98 ниже; старые бинарники и метаданные нельзя смешивать с новыми ресурсами. Интеграция не добавляет конверсии сохранений, перенумерации свойств/идентичностей, сетевого формата, Managed ABI или ресурсной схемы сверх изменений master; `MigrationRule Version` остаётся `0.0.86`, Managed ABI — `9`. Откатывайте полный согласованный набор исполняемых файлов и ресурсов.
- Замените `checked_mul<int64_t>(a, b)` на `checked_mul(a, b)` после преобразования обоих операндов в `int64_t`; то же правило действует для add/sub/div. Явные аргументы арифметического шаблона и разные типы операндов дают ошибку вывода типов (MSVC C2672). Приведение после непроверенной операции не исправляет переполнение. Найдите старые вызовы в собственных native-корнях по `checked_(add|sub|mul|div)\s*<`; сохраняйте `numeric_cast` между разными числовыми типами. Целочисленное переполнение и неконечный floating-результат дают `OverflowException`, деление на ноль — `DivisionByZeroException`, в том числе в `Game.DivRem`. Конечный underflow, допустимые единицы и результаты сохраняются.
- Замените потребляющие вызовы `FileReader::GetStrNT/GetUInt8/GetInt8/GetBEUInt16/GetBEInt16/GetLEUInt16/GetLEInt16/GetBEUInt32/GetBEInt32/GetLEUInt32/GetLEInt32` соответствующими именами `Read*`. Старые имена больше не компилируются; продвижение позиции, проверки границ и интерпретация возвращаемых байтов сохраняются. Независимые запросы информации, например `GetCurDataSpan`, не переименовываются.
- Пересоберите потребителей записей спрайтов/импорта и используйте знаковый `int32_t` для нативных величин и общих индексов; сохраняйте `Size`, `Offset`, `Motion`, типизированную покадровую `Duration` и отдельные массивы кадров направлений из спрайтов v3. Количество остаётся 1–65535, размеры — положительными 16-битными; общий индекс должен быть неотрицательным и ссылаться на предыдущий кадр. Целые миллисекунды последовательности используют uint32 диапазон v3 с положительными длительностями кадров; прежние отказы по uint16 длительности v2 и насыщение ART больше не применяются. Проверяйте широкие произведения пикселей/байтов до выделения памяти. Итоговые ограничения формата и точного размера RGBA применяются после преобразований FOFRM: исходные кадры могут получить там холст, движение и длительность, а широкий PNG — уменьшиться до допустимого выходного размера. Беззнаковые размеры TGA из потока сохраняют установленный старший бит.
- Замените методы записей объявленными свободными функциями и откажитесь от прямого доступа к закрытым полям реализации; компиляция затронутых потребителей выявляет старые обращения. API настроек/value types, скриптовые типы и сигнатуры событий сохраняются. Инициализация скобками должна сохранять выбранный конструктор: конструктор vector/string по количеству сохраняется явно, если список иначе выбирает `initializer_list`, а копия JSON остаётся копией объекта. Существующие информационные `Get` сохраняют `[[nodiscard]]`; потребляющие и изменяющие методы остаются в блоке операций.
- Проверьте `SafeArithmetics`, буферы, импорт/ресурсы/анимацию изображений, обычную и AngelScript-сборки нативных тестов, генерируемые контракты и документацию; затем запеките и проверьте затронутый проект. Нативные Windows-проверки не подтверждают runtime-приёмку другой платформы или renderer.

## 2026.1.98-dev - 2026-11-02

### Исправлено

- Повреждённая native-загрузка updater восстанавливается в том же запуске: временный файл с неверным размером, hash или префиксом удаляется и запрашивается один раз с нуля, корректный префикс возобновляется; при отказе удаления или повторной ошибке обновление прерывается без замены. `///@ Enum <Name> <Entry> = -` отклоняется.

### Миграция

- База `d6742fb78664773f64f09d497243db08106aed35` (`2026.1.97-dev`), новая версия `2026.1.98-dev`: преобразование не требуется. Протокол, `MigrationRule Version` `0.0.86`, Managed ABI `9` и схемы ресурсов не меняются.

## 2026.1.97-dev - 2026-11-02

### Добавлено

- `ClientConfigBaker`, наследующий `ConfigBaker` в том же модуле, пишет полные клиентские настройки в прежние выходы `.fomain-client`. Общий пакет `Metadata` с обоими пекарями не содержит дублирующих компактных клиентских выходов.

### Изменено

- Удалён токен упаковки `OGL`. Клиентские пакеты Windows и runtime payloads, подготовленные сервером, больше не содержат бинарников `_OpenGL`; `package.py` отклоняет любой токен, отсутствующий в `BuildTools/PackageInterface.json`.
- Флаг запуска приложения переименован в `AppInitFlags::StandaloneClient`. Он отличает приложение клиента игрока, включая runtime DLL, от клиентских движков внутри сервера; правила окна и запуска сохраняются.

### Исправлено

- Несколько внешних снимков проверяются по закреплённым коммитам в двух checkout репозиториев. Текущий HEAD и грязные файлы не заменяют закреплённое содержимое; неизвестные репозитории, отсутствующие коммиты и исходники остаются ошибками.
- Выбранный клиентский или серверный конфиг читается из `Metadata` до инициализации приложения; нового выбора профиля и конфигурационного кэша нет.

### Миграция

- База `efefc47f3ace19b4e45428a20c2a1b12fc7f7666` (`2026.1.96-dev`); обновление `2026.1.97-dev`.
- Native-потребители запуска и раннего hook должны заменить `AppInitFlags::ClientMode` на `AppInitFlags::StandaloneClient`. Бит флага остаётся `0x01`; alias старого имени и дополнительных изменений ABI/сети нет.
- Сохранён `InitApp(args, flags)`: все приложения предпочитают ресурсный `.fomain-server`, а при его отсутствии — `.fomain-client`.
- Используйте общий пакет `Metadata` с `Bakers=Metadata Config ClientConfig`, пересоберите native-роли, выпеките и переупакуйте серверные и клиентские ресурсы вместе. Конфиги теперь лежат в `Baking/Metadata`; каждый архив сохраняет метаданные своей стороны вместе с выбранным конфигом. Сохраните прежний `--config`: в клиентские ресурсы входит только выбранный `.fomain-client`, в серверные — только выбранный `.fomain-server`. При отсутствии конфигов запуск сохраняет bootstrap; после синхронизации обновлятором объявленный конфиг обязателен. Несколько файлов приоритетного суффикса останавливают загрузку. Обычный `Bakers=Config` сохраняет выходы. Новых настроек и механизма выбора субконфига, преобразования сохранений не требуется.
- Уберите `OGL` из объявлений пакетов и выбирайте OpenGL через `--Render.ForceOpenGL 1` или локальную настройку; упаковка больше не вписывает настройки отдельного бинарника во вшитый конфиг. Установленный клиент `_OpenGL` не найдёт подготовленного runtime-обновления и должен быть заменён обычным клиентом.
- Совместимость runtime меняется с `0.0.85` на `0.0.86` для потребителей стартовой конфигурации. Host ABI и протокол обновлятора сохраняются. Сохраните приоритет пользовательских настроек и CLI; CLI и вычисляемые настройки применяются один раз. Встроенные настройки остаются только для чтения. Изменение скачанного клиентского конфига требует перезапуска до игры; неизменный текст позволяет продолжить запуск.
- Проверьте совпадение субконфига встроенного и ресурсного файлов, false/ноль/пустые значения, удалённые настройки, приоритеты, первый запуск, перезапуск после изменения и следующий запуск. Web/mobile отдельно подтверждают сохранение ресурсов и перезапуск.

## 2026.1.96-dev - 2026-11-02

### Исправлено

- Частично созданный Vulkan-буфер и выделенная для него память освобождаются при отказе выбора типа памяти, выделения памяти или привязки буфера. При отказе выходные дескрипторы вызывающего кода не меняются; владение передаётся только после успешной привязки.

### Миграция

- База `1ab76a88f25c1ee9116275768e227896c5d21039` (`2026.1.95-dev`) → `2026.1.96-dev`: преобразование исходников проекта, настроек, сохранённых данных и ресурсов не требуется. Пересоберите Client, Mapper и остальные цели с Vulkan-рендерером. Успешное выделение, отложенное освобождение готовых ресурсов, ABI, сетевой протокол, маркер совместимости и схемы ресурсов не меняются. При выборе новой ревизии Engine по-прежнему требуется обычная регенерация версии и метаданных; клиенты, серверы и ресурсы должны принадлежать одной согласованной ревизии.

## 2026.1.95-dev - 2026-11-01

### Исправлено

- CMake-тест интерфейса проекта теперь ожидает 62 настройки, объявленные текущим интерфейсом, включая `FO_MAP_MAX_SIZE` и `FO_MAP_WIDE_COORDS`. Сохранены точные количества стадий и helpers, проверка объявлений и их влияния на bake.
- Тест интерфейса native extensions теперь ожидает все 10 hooks, включая два существующих хука видимости при просмотре карты. Сохранены маршрутизация ролей и отказ для неполной пары роль/путь.

### Миграция

- База `c1b3f7114d8c7ec7299ab936fe3c36ee20726dd1` (`2026.1.94-dev`), новая версия `2026.1.95-dev`: преобразование исходников проекта, настроек, сохранённых данных или ресурсов не требуется. Исправления тестов не меняют runtime-контракты, ABI, сетевой протокол, маркер совместимости или схемы ресурсов. Проверьте текущие интерфейсы командами `cmake -P BuildTools/tests/validate_project_interface.cmake` и `cmake -P BuildTools/tests/validate_native_extension_interface.cmake`. При выборе новой ревизии Engine по-прежнему требуется штатная регенерация версии/метаданных; клиенты, серверы и ресурсы должны использовать одну согласованную ревизию.

## 2026.1.94-dev - 2026-11-01

### Исправлено

- Для управления именованными удержаниями симуляции используется scoped-владение mutex, позволяющее Clang проверить каждый захват и освобождение. Сохранены управление при старте, неблокирующая попытка под дренированной внешней блокировкой и `VerificationException`, когда управление занято.
- Конфигурации ContentShowcase и PackagingMatrix пересозданы из актуальных настроек Engine.
- Изолированный тест опций web/баз данных использует настоящие CMake helpers и задаёт значения размера карты по умолчанию, необходимые стадии project-options. В конструкторе Managed `mpos(string)` восстановлено каноническое форматирование.

- Изменение размера карты/сетки, вызывающее переполнение площади, отклоняется до изменения состояния карты; размеры статической сетки публикуются только вместе с заменяющими ячейками.

### Миграция

- База `27553fd71d553bb46c47d0c8e7de6b8e8e4301ca` (`2026.1.93-dev`), новая версия `2026.1.94-dev`: преобразование исходников проекта, настроек, сохранённых данных или ресурсов не требуется. Пересоберите все затронутые нативные роли (Server, Client, Mapper, Baker и тесты), поскольку шаблон сетки общий. Причины удержаний симуляции, владение паузой, поведение при старте, тип исключения и правила повторной попытки сохраняют прежний смысл; неудачная неблокирующая попытка захвата не меняет удержания. Значения по умолчанию в конфигурациях примеров сохранены. Центральный маркер `MigrationRule Version`, Managed ABI, сетевой протокол и схемы ресурсов этими исправлениями не меняются. Клиенты, серверы и запечённые ресурсы по-прежнему должны использовать одну настроенную ревизию Engine, как требует предыдущее обновление координат карты.

## 2026.1.93-dev - 2026-11-01

### Добавлено

- Добавлена CMake-опция `FO_MAP_WIDE_COORDS` (влияет на запекание, по умолчанию `OFF`). Со значением `ON` компоненты `mpos` и `msize` становятся знаковыми 32-битными вместо знаковых 16-битных. В нативном коде тип компоненты называется `mcoord_t`. Оба layout `ExportValueType` объявляют тип поля `mcoord`; `codegen.py` выводит из него `int16` или `int32` по engine define `FO_MAP_WIDE_COORDS` и включает выведенные layout в `FO_COMPATIBILITY_VERSION`. AngelScript регистрирует поля `mpos`/`msize` по этому layout метаданных, а сгенерированные структуры Managed C# следуют за ним (`short`/`int`).
- Добавлена CMake-опция `FO_MAP_MAX_SIZE` (влияет на запекание, по умолчанию `4000`), задающая `GameSettings::MAX_MAP_SIZE`. Значение должно быть от `200` до `32767`, диапазона координат `int16`, а с широкими координатами — до `4194304`. `4194304` — это `GameSettings::MAP_SIZE_LIMIT`, самая широкая сторона карты, которую упорядочивает клиентский ключ порядка отрисовки спрайтов: ключ хранит X ячейки в 22 битах, а экранную строку, не больше удвоенной стороны, — в 24 битах. Конфигурация отклоняет значение вне диапазона с `FO_MAP_MAX_SIZE must be an integer from 200 to <limit> (<reason>)`, а статические проверки в `Common.h` и `MapSprite.cpp` повторяют границы; ещё одна проверка удерживает пиксельные позиции в пределах половины диапазона `int32` для настроенного размера гекса.
- Добавлена CI-задача `wide-coords`, которая запускает validator `unit-tests` с `FO_MAP_WIDE_COORDS=ON`; задача `engine-update` запускает `BuildTools/tests/test_codegen_value_type_layouts.py`.

### Изменено

- Сгенерированные конструкторы Managed `mpos` и `msize` принимают аргументы `int` при любой ширине. 16-битные поля сужаются в checked-арифметике скриптов (`CheckForOverflowUnderflow`), поэтому аргумент вне диапазона бросает `OverflowException`; `mpos(string)` разбирает текст через тот же конструктор.
- Площадь карты и хранилища по карте больше не переполняют `int32` и 32-битный `size_t`: `isize::square()` становится `square<R>()`: вызывающий код задаёт тип результата, а площадь, перемноженная как `int64_t` через `checked_mul`, преобразуется в него через `numeric_cast<R>`, поэтому `square<int64_t>()` сохраняет площадь за пределами 32-битного диапазона на любой платформе, а более узкий тип её отклоняет. Места выделения памяти вызывают `square<size_t>()`: статические и чанковые двумерные сетки, буфер освещения гексов на клиенте, индекс блоков поиска пути (`checked_mul<int64_t>`), `Map.GetVisibleHexes` и буферы чтения рендерера бросают `OverflowException` для размера, который не помещается в `size_t`, вместо переполнения, а все конструкторы двумерных сеток (`DynamicTwoDimensionalGrid`, `StaticTwoDimensionalGrid`, `ChunkedTwoDimensionalGrid`) больше не `noexcept`: отрицательный размер теперь бросает исключение вместо записи в журнал и пустой сетки. Нативные вызовы задают нужный им тип. Индексы, выводимые из координат (ячейки и чанки сеток, освещение гексов, блоки поиска пути), считаются в `int64_t` и преобразуются через `numeric_cast<size_t>`, поэтому диапазон координат, который 32-битный `size_t` не может индексировать, обнаруживается вместо переполнения. Буфер освещения гексов на клиенте хранит одну запись на гекс вместо трёх, из которых читалась только первая треть. Отклонение цели пути считается в 64 битах. Ключ порядка отрисовки спрайтов остаётся 64-битным, но упакован как `[group 6][primary 24][layer 4][sub-layer 8][secondary 22]` вместо `[8][24][8][8][16]`; взаимный порядок всех ключей, которые движок формировал раньше, не меняется.
- Загрузка статической карты на сервере и создание `MapView` на клиенте отклоняют карту, чей `Size` не положителен (`Map size must be positive`) или превышает `GameSettings::MAX_MAP_SIZE` (`Map size exceeds the engine maximum`). Раньше предел соблюдало только изменение размера в Mapper.

### Миграция

- База `50e1ddb1ea7405d9b52ef44ec338fa4d473e4cac` (`2026.1.92-dev`); неопубликованное рабочее изменение — `2026.1.93-dev`. Затронутые роли: native Server, Client, Mapper, Baker и unit tests, `codegen.py`, backends AngelScript и Managed и CMake-интерфейс проекта.
- Сборки по умолчанию сохраняют 16-битные координаты. Нативный layout, байты сетевых сообщений, запечённые данные свойств, документы базы данных и схемы ресурсов не меняются. `FO_COMPATIBILITY_VERSION` всё равно меняется, потому что хешируется объявленный текст layout: пересоберите и разверните клиенты, серверы и ресурсы одной ревизии; смешанные старые и новые сборки не проходят проверку совместимости. Маркер `MigrationRule Version` остаётся `0.0.85`, Managed ABI `9` не меняется. Конвертация данных и `MigrationRule` не требуются, откат восстанавливает полный согласованный набор артефактов базовой ревизии.
- Предел размера карты: карта больше 4000 ячеек по стороне, созданная в обход Mapper, раньше загружалась; теперь она останавливает запуск сервера или загрузку карты на клиенте с `Map size exceeds the engine maximum`. Найдите такие карты командой `rg -n "^Size\s*=" --glob "*.fomap"` и сравните оба числа с пределом. Чтобы сохранить их, добавьте `SetOption(FO_MAP_MAX_SIZE <наибольшая сторона>)` в `CMakeLists.txt` проекта до `StartProjectGeneration()`, переконфигурируйте, пересоберите и заново запеките ресурсы. Значение вне допустимого диапазона останавливает компиляцию с `FO_MAP_MAX_SIZE is out of range`, `FO_MAP_MAX_SIZE exceeds the sprite draw-order key range` или `FO_MAP_MAX_SIZE exceeds the int32 pixel range for this hex size`.
- Нативный код: `GameSettings::MAX_MAP_SIZE` сохраняет имя и значение по умолчанию. Используйте `mcoord_t` вместо `int16_t` для координат карты и счётчиков циклов по её размерам, `numeric_cast<mcoord_t>` вместо `numeric_cast<int16_t>` при сужении в `mpos`/`msize` и `sizeof(mcoord_t) * 2` вместо литерала `4` для их размера. Кандидатов найдите командой `rg -n "int16_t" SourceExt` (или по нативным исходникам проекта) рядом с `mpos`, `msize`, `GetHex` и `GetSize`. Сборки по умолчанию продолжают компилировать старый код; с `FO_MAP_WIDE_COORDS=ON` компилятор сообщает о сужении компоненты в `int16_t`.
- Нативный код: замените `size.square()` на `size.square<size_t>()`, где площадь задаёт размер контейнера или буфера, и на `size.square<int64_t>()`, где это значение; внутри шаблона по типу размера пишите `size.template square<size_t>()`. Прежний вызов больше не компилируется, потому что тип результата нельзя вывести (MSVC `C2783`, GCC/Clang «couldn't deduce template parameter»), а преобразование бросает `OverflowException` для отрицательной площади или площади, которую заданный тип не вмещает. Вызовы находит `rg -n "\.square\(\)"`. Конструкторы сеток (`DynamicTwoDimensionalGrid`, `StaticTwoDimensionalGrid`, `ChunkedTwoDimensionalGrid`) больше не `noexcept` и бросают исключение для отрицательного размера; создавайте их там, где исключение может распространиться.
- Managed-скрипты: `new mpos((short)x, (short)y)` и `new msize((short)w, (short)h)` компилируются с прежним смыслом; приведения больше не нужны, а `new mpos(x, y)` с аргументами `int` теперь компилируется и бросает `OverflowException` для значения, которое не помещается в тип компоненты. Чтение поля в `int` работает при обеих ширинах; сохранение в `short` или передача в параметр `short` компилируется только с 16-битными координатами (иначе `CS0266`). `mpos(string)` по-прежнему бросает `FormatException` для нечислового текста и `OverflowException` для значения вне диапазона.
- Скрипты AngelScript видят поля `int16` или `int32` согласно выбору; конструктор `mpos(int x, int y)` сохраняет сигнатуру и проверку диапазона. Чтобы не зависеть от ширины, храните компоненты в локальных переменных `int`.
- Включение широких координат: добавьте `SetOption(FO_MAP_WIDE_COORDS ON)`, переконфигурируйте, пересоберите все native- и Managed-роли и заново запеките все ресурсы; опция входит в хеш конфигурации запекания, поэтому Baker пересобирает полный набор. Сетевые сообщения и запечённые данные свойств вырастают на четыре байта на позицию; сетки гексов не растут. Документы базы данных хранят координаты числами и загружаются без изменений. Возврат к 16 битам не загрузит ни одну сохранённую координату больше 32767, поэтому сохраните резервную копию базы данных до переключения для отката.
- Владельцы приёмки: `Map coordinates use the configured component width`, `MapManagerRejectsMapLargerThanEngineMaximum`, проверки сгенерированных типов в `Test_ManagedScriptBaker.cpp`, `test_codegen_value_type_layouts.py` и полный набор unit tests в обычной задаче `unit-tests` и в CI-задаче `wide-coords`.

## 2026.1.92-dev - 2026-11-01

### Добавлено

- Добавлено клиентское свойство `Critter.VisualOffset` (`ipos`, пиксели): изменяемое, несинхронизируемое и несохраняемое смещение, которое `CritterHexView::RefreshOffs` прибавляет к смещениям движения, дополнительным и анимационным смещениям map-спрайта криттера; клиент пересчитывает смещения в post-setter свойства. Клиентский скрипт может нарисовать криттера не там, где он логически стоит, например по плавной кривой полёта вдоль гексового пути, не меняя логическое состояние. Ноль рисует ровно так же, как раньше.

### Миграция

- База `680c444d1d54d5120e1cb87b080cbe14dd81a081` (`2026.1.91-dev`) → `2026.1.92-dev`: аддитивно; конверсия исходников и данных не нужна. Пересоберите все native-роли, тесты и Baker, затем запеките метаданные и все managed-роли одним комплектом. Новое свойство Critter зарегистрировано после `LightColor`, поэтому индекс в реестре каждого свойства Critter, объявленного после него, включая все свойства Critter встраивающего проекта, увеличивается на единицу; ручной маркер совместимости растёт с `0.0.84` до `0.0.85`, смешение старых и новых исполняемых файлов и ресурсов отвергается. Существующие скрипты, прототипы, карты и сохранения не затронуты: свойство клиентское, не сохраняется и не синхронизируется, по умолчанию ноль и ничего не меняет в отрисовке, пока скрипт его не задаст. Managed ABI `9` не меняется. Откат — совместно исполняемыми файлами и ресурсами.

## 2026.1.91-dev - 2026-10-31

### Исправлено

- Цепочка события больше не обрывается, когда падает Managed-обработчик без результата. `Native.InvokeEvent` и сгенерированный `AdaptInvoke` сообщали о сбое и возвращали `StopChain` для любого обработчика, поэтому `Entity::FireEvent` принимал упавший обработчик `void` или `Task` за решение и пропускал всех подписчиков с меньшим приоритетом. На клиенте первый упавший обработчик `Game.OnStart` удерживал подписчика, который подключается к серверу, и игрок оставался на чёрном экране. Обработчик без явного результата теперь возвращает `ContinueChain` после однократного отчёта о сбое; обработчик, возвращающий `EventResult`, по-прежнему завершает цепочку через `StopChain`. `Entity::FireEvent` сообщает о `StopChain` от callback-а без явного результата как о нарушении контракта, а `ServerEngine::FireEvent` и `ServerEntity::FireEvent` делегируют ему, а не повторяют цикл. См. [безопасность исключений](../contributing/coding-contracts/exception-safety.md).

### Миграция

- База `56683c4737ebbb1386ae3365be49416ac1678432` (`2026.1.90-dev`) → `2026.1.91-dev`: преобразование настроек, данных, ресурсов и сохранений не требуется. Пересоберите все native-роли и перепеките managed-скрипты, потому что меняются сгенерированные адаптеры событий. Managed-обработчик, объявленный без результата, больше не может отказать событию своим сбоем: о сбое сообщается один раз, а результат события остаётся `ContinueChain`, поэтому шлюзы входа, загрузки и запуска продолжают работу. Обработчик, который должен уметь отказать, возвращает `EventResult` или `Task<EventResult>`. Нативный C++-подписчик, возвращающий `StopChain`, должен задавать `EventCallbackData::HasExplicitResult`; без этого `Entity::FireEvent` сообщает о нарушении контракта и всё равно останавливает цепочку. Обработчики AngelScript сохраняют поведение, потому что их исключения по-прежнему доходят до `Entity::FireEvent`. Центральный маркер миграции, Managed ABI, раскладка кадра события и схемы ресурсов не меняются. Приёмка: выполните нативно `EventChainStopsOnlyForCallbacksWithExplicitResult` и тесты событий ManagedScriptBaker, затем запустите клиент, у которого обработчик `Game.OnStart` бросает исключение, и убедитесь, что подписчик подключения выполняется.

## 2026.1.90-dev - 2026-10-30

### Изменено

- `ServerEngine::ValidateServerSnapshotState` стал публичной статической предварительной проверкой. Встраивающий проект может применить к сохранённому `ServerSnapshotState` структурные проверки конструктора восстановления до остановки живой сессии; проверка не читает мир и не решает вопросы совместимости и идентичности контента, которые остаются проверками вызывающей стороны. `CreateSnapshot()` и восстановление снимка по-прежнему вызывают тот же валидатор.

### Исправлено

- Именованные `HoldSimulation(reason)` / `ReleaseSimulationHold(reason)` разрешены под уже дренированным внешним `Lock()` того же сервера вне main worker. Если управление занято, вызов под этим lock бросает `Simulation control is busy; retry after releasing the external lock` до изменения hold, а не ждёт контроллер, который сам может ждать этот lock; внешние вызывающие по-прежнему ждут. Callback quiescence, собственный `Lock()` main worker и обычные job/script-контексты по-прежнему отвергаются до захвата mutex. `Unlock()` теперь проверяет, что внешний lock принадлежит вызывающему серверу, а первый hold под совпадающим внешним lock дренирует мир через него без повторной блокировки. См. [контексты вызова и повтор при занятости](../explanation/runtime/server.md).
- Запрошенная подконфигурация в packaged-сборке отвергается без цикла с безусловным исключением, что убирает MSVC C4702 из `LoadAppSettings`; первое запрошенное имя по-прежнему попадает в сообщение.

### Миграция

База `f2a8756706384c0dfe5aa77cb03caf3a7ec04475` (`2026.1.89-dev`) → `2026.1.90-dev`: пересоберите native-роли и цель модульных тестов. Конвертация настроек, данных, ресурсов и сохранений не требуется. Код вне `ServerEngine` вызывает `ServerEngine::ValidateServerSnapshotState(state)` и перехватывает `ServerSnapshotException`; прежнего публичного написания не было. Контроллер, удерживавший внешний `Lock()`, раньше получал `Simulation control must be requested outside a server execution context` при изменении именованных hold; теперь он может менять hold под lock, но обязан обработать исключение занятости: освободить lock, затем повторить вызов или согласовать свои предшествующие изменения. Внешние, стартовые и отвергаемые контексты сохраняют поведение. Сетевой протокол, маркер совместимости `MigrationRule Version` `0.0.84`, Managed ABI `9`, поколение апдейтера и схема ресурсов не меняются; разворачивайте и откатывайте согласованный набор native-бинарников.

## 2026.1.89-dev - 2026-10-30

### Исправлено

- Первое сообщение приложения с типом, отличным от handshake, отклоняется как нарушение протокола без отчёта об исключении движка и влияния на другие соединения.
- В интеграционном тесте явно указано пространство имён серверного helper, чтобы вызов оставался однозначным в Unity-сборках. Проверка покрытия примеров больше не привязана к числам одного снимка документации; отчёт примеров пересоздан для текущего корпуса.

### Миграция

- База `522d825ef32dfdcd3889ffdba664f9f0dfee5293` (`2026.1.88-dev`) → `2026.1.89-dev`: пересоберите нативные роли сервера для изменения обработки неверного ввода. Допустимые сообщения, исходники проекта, настройки, данные, сохранения, ABI, сетевой протокол и форматы ресурсов не меняются; преобразование данных и парное развёртывание не требуются.

## 2026.1.88-dev - 2026-10-30

### Исправлено

- Перезапущенный сервер снова открывает WebSocket-порт на POSIX, пока закрытые соединения предыдущего процесса держат его в `TIME_WAIT`. `NetworkServer_WebSockets` теперь ставит `SO_REUSEADDR` перед `listen` на всех платформах, кроме Windows, поэтому штатная остановка и быстрый запуск больше не расходуют `ServerNetwork.ListenRetryTime` на `Address already in use (system:98)`. Живой listener, с этой опцией или без неё, по-прежнему отклоняет bind; Windows сохраняет значение по умолчанию, потому что там опция позволила бы второму процессу делить порт с живым listener. Каждая строка повтора `ServerEngine::StartConnectionServer` теперь оканчивается отказом, за которым следует. См. [повторы слушателя](../explanation/authority-and-networking/index.md#слушатель-который-не-может-занять-порт-повторяется-до-отказа-старта).

### Миграция

- База `e8eb12f279b70c73852bdc0fb1a24ae51b5927bc` (`2026.1.87-dev`) → `2026.1.88-dev`: преобразование исходников проекта, настроек, скриптов, контента и сохранённых данных не требуется: API, настройки, сообщения и форматы файлов не добавляются, не удаляются и не меняют смысл. Пересоберите все native-серверные роли с соответствующей ревизией Engine. Строки журнала повторов получают в конце суффикс `: <причина>` после прежнего текста, поэтому сопоставляйте их по префиксу. Центральный маркер миграции остаётся `0.0.84`, Managed ABI `9` и схемы ресурсов не меняются, а опция слушателя не входит в сетевой протокол, поэтому порядок развёртывания и откат не требуют согласованной пары. Сервер, собранный до этого шага, оставляет сокеты `TIME_WAIT` без `SO_REUSEADDR`, когда первым закрывает соединения, и один новый слушатель с опцией их не обходит: первый перезапуск поверх такой сборки может по-прежнему ждать их истечения, а другой порт или неограниченный повтор решением не являются. Приёмка: выполните `NetworkServerWebSockets*` и `SecureChannelRunsOverWebSockets` нативно на Linux и Windows, потому что регрессия `TIME_WAIT` может упасть только там, где ядро удерживает порт.

## 2026.1.87-dev - 2026-10-29

### Добавлено

- Добавлена перегрузка `Game.CreateItem(protoId, properties)` для `Dictionary<ItemProperty, any>`. Она применяет изменяемые переопределения, включая составные значения, к копии прототипа через `SetValueAsAnyProps` до `OnItemInit` и `InitScript`. Неизменяемые, отключённые и виртуальные ключи отклоняются до регистрации предмета; неизвестный прототип отклоняется до создания.
- Открыт `MapSpriteHolder.Elevation`, применяемый при прикреплении клиентского локального спрайта независимо от `Offset`.

### Исправлено

- Удалён неопубликованный обход фильтра снимков Common-свойств. Начальные пакеты предметов снова используют обычную фильтрацию PublicSync/OwnerSync и два кеша видимости; неизменяемые Common и NoSync исключены.
- Группы динамической крыши перестраиваются после изменения покрытия с сохранением выбранного скрываемого гекса. Очистка прежних групп читает отсутствующие ячейки блочной карты без выделения их памяти.

### Миграция

- База `f116c907c192b1ca3e243d1538705c831a7dd362` (`2026.1.86-dev`); неопубликованное рабочее изменение — `2026.1.87-dev`. Прежние целочисленные перегрузки `CreateItem` и `StoreData(with_protected)` сохраняют семантику. Замените неопубликованное имя `CreateItemWithInitialProperties` на `Game.CreateItem(pid, new Dictionary<ItemProperty, any> { [ItemProperty.Offset] = "7 -11" })`; старый метод удалён. Эта перегрузка проверяет Mutable через штатный setter свойств: задавайте неизменяемую структуру в общем прототипе. Обычные изменяемые целочисленные переопределения оставьте прежней целочисленной перегрузке. Native-инициализация предмета по-прежнему сбрасывает поля владения и размещения; для размещения результата вызовите `MoveItem`. Преобразование бизнес-данных шаблонов и снимков остаётся обязанностью проекта.
- `Entity::StoreData(with_protected)` и `Properties::StoreData(with_protected)` сохраняют обычную сигнатуру и семантику синхронизации. Удалите неопубликованный второй аргумент включения и зависимость от передачи несинхронизируемых Common. `PicMap`/`Offset` уже имеют PublicSync; несинхронизируемая структура должна совпадать в общих прототипах. Рабочий барьер совместимости остаётся `0.0.84`, чтобы прежний локальный экспериментальный набор артефактов не смешивался с исправленной сборкой.
- Перегенерируйте модели/справочники API и метаданные; пересоберите native Baker, сервер, клиент, Mapper и тесты, затем заново запеките все затронутые роли скриптов/ресурсов и упакуйте согласованный набор. Новое открытое поле меняет private/native layout держателя: не смешивайте старые объектные файлы и новые заголовки. Развёртывайте согласованные бинарники и ресурсы вместе; смешанные старые/новые артефакты должны отклоняться проверкой совместимости. Managed ABI `9` и схемы БД/ресурсов прежние; эти дополнения не требуют преобразования сохранений. Откат восстанавливает целый согласованный набор базы и прежние совместимые данные снимков/шаблонов проекта, если его миграции их изменили.
- Сохраните текущую реализацию `HasFactory`/`NativeRefTypeLifetime` из опубликованной `.29` и последующих исправлений: `new MapSpriteHolder()` вызывает native-фабрику, очистка отрисовки использует `StopDraw()`, затем `Dispose()`. Не возвращайте открытые `__Factory`, `__AddRef`, `__Release` или заменённый конструктор через временную обёртку. Согласование не добавляет нового API владения.
- Владельцы приёмки: `ServerItemCreationAnyPropertiesRespectMutability` (изменяемые скалярные/составные переопределения, изоляция прототипа и соседнего экземпляра, отказ неизменяемого ввода до регистрации), `PropertiesSnapshotNeverTransmitsUnsyncedProperties` (публичная/владельческая фильтрация, исключение неизменяемых Common и NoSync, хранение с прототипом и без него, чередование и инвалидирование кешей), `PropertiesOverlayFiltersAndCopies`, `MapViewDynamicRoofGroupsFollowCoverageChanges`, проверки конструкторов/владения Managed ref-type и проектные маршруты инициализации предмета, предпросмотра, миграции и восстановления.

## 2026.1.86-dev - 2026-10-29

### Исправлено

- Исправлена запись миграции замены `Client.UserWritablePath` в `Docs/contract-change-dispositions.json`. Она предписывала проектам передавать `--UserWritablePath <path>` — написание, которое `ResolveWritableRoot` никогда не распознавал: ранний поиск writable root сопоставляет только полностью квалифицированную опцию `Common.UserWritablePath`, поэтому неквалифицированный флаг принимался как посторонний custom setting, а процесс сохранял portable-раскладку относительно working directory. Запись теперь называет `--Common.UserWritablePath <path>`, как и справочник конфигурации, руководство по эксплуатации релиза и руководство по client updater. Неквалифицированный алиас не добавляется; поддерживаемые написания, `*`, marker установщика и portable-откат не изменены. Документационный тест теперь связывает поддерживаемое написание с `ResolveWritableRoot` и отклоняет неквалифицированное написание в английских и русских руководствах и в реестре.

### Миграция

База `47f2e992cd0dbbb1c3bad0f8ba52140d50a0c8c4` (`2026.1.85-dev`) → `2026.1.86-dev`: только исправление документации. Конверсия исходников, настроек, данных и сохранений не требуется. Найдите неквалифицированное написание в скриптах запуска, регистрациях служб, Android-лаунчерах и CI командой `rg -n --pcre2 '(?<![\w.])--?UserWritablePath\b'` и замените каждое вхождение на `--Common.UserWritablePath <path>` (или `-Common.UserWritablePath <path>`); `*` в качестве пути по-прежнему выбирает per-user каталог. Процесс, запущенный с неквалифицированным флагом, работал в раскладке working directory, поэтому записанные им данные остаются там: перенесите их осознанно до переключения, иначе процесс стартует с пустым writable root. Сетевой протокол, маркер совместимости `MigrationRule Version`, Managed ABI, поколение updater и схема ресурсов не меняются, поэтому смешанные развёртывания остаются совместимыми, а откат возвращает только прежний текст.

## 2026.1.85-dev - 2026-10-29

### Исправлено

- При неверном или обрезанном кадре пира после рукопожатия или после входа сервер теперь отключает только это соединение, а не сообщает об исключении движка. `NotLoggedInPlayerJob()` и `PlayerJob()` считают любое `NetBufferException` (включая `UnknownMessageException`) нарушением протокола этим пиром: одно предупреждение с remote host/port, сообщением и контекстными значениями исключения, затем жёсткое отключение с `ProtocolError`. В неинтерактивном и headless-режиме отчёт об исключении запрашивает завершение приложения, поэтому один кадр `Ping` без часов отправителя раньше останавливал весь сервер; остальные соединения и исключения других типов не затрагиваются, политика обработки исключений приложения не меняется.
- В контекстных значениях `NetBufferException` теперь настоящие позиция чтения, конец кадра и конец буферизованных данных. `NetInBuffer` и `NetOutBuffer` брали их после того, как `ResetBuf()` уже обнулил их, поэтому `Invalid read length`, `Invalid shrink pos`, `Invalid discard length`, `Incoming network message extends past buffered data` и `Property data count exceeds remaining buffer` печатали нули.

### Миграция

База `843a470bb47c20cb7be609e40c461646dbfdab66` (`2026.1.84-dev`) → `2026.1.85-dev`: серверная обработка неверных кадров пира и контекстные значения исключений. Пересоберите серверные роли и цель unit-тестов; конверсия клиента, исходников, настроек, данных, ресурсов и сохранений не нужна, API скриптов не меняется. Неверный `Ping` (и любое другое `NetBufferException` при чтении входа не вошедшего или вошедшего игрока) больше не доходит до exception reporter, поэтому мониторы логов, считающие консольные записи `NetBufferException` для нарушений формата кадра пиром, увидят вместо них предупреждение `Invalid network data from host <host>:<port>: <сообщение> (<контекст>)` (`Invalid handshake data` до завершения рукопожатия); внутренние исключения по-прежнему сообщаются. Обнаружение: ищите эти предупреждения в логах сервера; чтобы убедиться, что проект не зависит от прежнего поведения, найдите имя исключения в собственных мониторах. Маркер сетевой совместимости, runtime `0.0.82` и Managed ABI `9` не меняются; клиентские и серверные сборки одного набора совместимости работают вместе в любом порядке и откатываются независимо.

## 2026.1.84-dev - 2026-10-29

### Исправлено

- README BuildTools приведён в соответствие с текущим конвейером документации. Он называл 20 генерируемых контрактных моделей для `docs_description_translations.py`, хотя инструмент инвентаризирует 19 моделей из `MODEL_PATHS`; обещал последующий переход каталога описаний из `registered-translations-current` в `complete`, хотя закоммиченный каталог уже требует `complete`; и утверждал, что весь generated JSON и Markdown хранится в репозитории, хотя endpoints `llms`, общий manifest, индексы навигации и поиска и каталоги валидации — игнорируемые выходы, которые пересобирает `docs_prepare.py`, а публичные корневые endpoints лежат в `Workspace/Documentation/`. Обе редакции теперь называют фактическое число моделей и отделяют версионированные контрактные модели, справочники, изображения и переводы от этих build outputs. `test_docs_description_translations.py` сверяет число моделей, названное в обоих README, с `MODEL_PATHS`, а русский README несёт translation hash нового английского текста. Строгая проверка локализации, отклоняющая любой устаревший hash, не изменена.

### Миграция

База `c80e173595deea1853b93d70304e2c1c6d729162` (`2026.1.83-dev`) → `2026.1.84-dev`: исправление только документации и теста документации. Конверсия исходников, настроек, данных и сохранений не требуется, пересборка и развёртывание не нужны. Сетевой протокол, runtime `0.0.82`, Managed ABI `9`, поколение updater и схема ресурсов не меняются, поэтому смешанные развёртывания остаются совместимыми, а откат возвращает прежний текст.

## 2026.1.83-dev - 2026-10-29

### Добавлено

- Добавлены отдельные native-хуки `CheckViewMapCritterVisibilityHook` и `CheckViewMapItemVisibilityHook` с непрозрачным nullable-контекстом Entity и центром обзора. Начальный и последующий допуск динамических объектов используют одни хуки; режимы видимости существ сохраняются и отправляются. Политику null определяет проект; генерируемые заглушки допускают все объекты в пределах времени жизни/радиуса Engine. `Player.RefreshViewMapVisibility(map)` обновляет правила без перезагрузки карты. См. [ограниченный обзор](../explanation/runtime/server.md#ограниченный-обзор-карты).

### Миграция

- Этот шаг следует за `629ea6f569f7af460a41fc1d582dd948fdcc6a97` (`2026.1.82-dev`) в `2026.1.83-dev`. Во всех вызовах Managed C# и AngelScript замените `ViewMapArea(map, hex, radius)` на `ViewMapArea(map, hex, radius, context)`; null используйте только когда проектные хуки разрешают полный допуск. `ViewMap(map, hex)` остаётся отсоединённым полным обзором и передаёт null внутри. Удалите интеграцию неопубликованных `ViewMapAreaFilteredItems` / `RefreshViewMapItemFilter`: их селектор свойства и списки ID заменяются хуками с контекстом и `RefreshViewMapVisibility`, без aliases. Native-методы `Player::SetViewMap` / `Map::SetSpectatorArea` принимают `nptr<Entity>` после радиуса. Открытие и явное обновление требуют покрытия живого контекста. Хуки синхронно читают покрытое состояние без мутаций, callbacks, уступки управления и захвата блокировок; недостающее независимое покрытие получает отложенный native-dispatcher с проверкой идентичности подписки.
- Пересоберите затронутые native-роли, заново сгенерируйте оба скриптовых backend и запеките согласованные серверные/клиентские метаданные и сборки. Наличие хуков и форма API меняют автоматический runtime digest; центральный маркер миграции текущей правки — `0.0.83`, Managed ABI остаётся `9`. Сетевые сообщения и схемы ресурсов не меняются. Смешивание предыдущих бинарников/ресурсов не поддерживается; откат возвращает согласованный набор целиком. Контекст и подписки существуют только в рантайме, преобразование сохранённых данных не требуется. Объекты полного обзора теперь также проходят через хуки; переопределяющие их проекты должны явно задать поведение null.

## 2026.1.82-dev - 2026-10-28

### Исправлено

- Конфиг дистрибутива MinimalMultiplayer повторно сгенерирован с объявленным нативным значением `Baking.FilterResources = False`. Производный пример соответствует исходнику настроек и сохраняет поставку всех текущих выходов bake.

- В двух новых UDP-регрессиях явно выбран server factory фикстуры клиент-серверного взаимодействия: поиск helper’а больше не становится неоднозначным, когда Unity batch объединяет другие серверные фикстуры. Имена тестов, проверки и поведение runtime не меняются.

- Клиентский тайм-аут тишины в фикстуре докачки по UDP ограничен её окном опроса: потерянная негарантированная дейтаграмма отключения больше не заставляет ждать дольше теста. Production-тайм-ауты, пределы опроса и все проверки частичного файла и докачки не меняются.

### Миграция

База `59deea3d01c8ca7d306c83e7c65967bcc57d0270` (`2026.1.81-dev`) → `2026.1.82-dev`: преобразование исходников проекта, настроек и сохранений не требуется. Пример теперь явно фиксирует прежнее нативное значение по умолчанию; встраивающие проекты сохраняют выбранную политику фильтрации ресурсов. Проверьте производный пример командой `python Examples/MinimalMultiplayer/generate_config.py --check` и выполните `python BuildTools/tests/test_minimal_multiplayer_package.py`. Пересоберите нативную тестовую цель и выполните полный `RunUnitTests` в обычной и Unity-конфигурациях, включая обе UDP-регрессии. Перед упаковкой повторите конфигурацию, сборку и bake примера с соответствующей ревизией Engine: сгенерированные метаданные содержат версию движка. Runtime `0.0.82`, Managed ABI `9` и манифест отбора ресурсов `1` не меняются. Развёртывайте и откатывайте согласованные конфигурацию, бинарные файлы и bake вместе.

## 2026.1.81-dev - 2026-10-28

### Исправлено

- Установленная сессия UDP завершается как потеря соединения, если транспорт отказал после ответа сервера на рукопожатие. Раньше `ClientConnection` продолжал считать такую сессию устанавливающейся, поэтому ошибка отправки UDP посреди скачивания или игры открывала поверх неё новое соединение по TCP: сервер видел вторую сессию, игровой клиент падал с «Cur player is already set», а updater получал отказ «Update file list was already received» и завершался как `Failed`. Откат с UDP на TCP теперь действует только на этапе подключения — от подключения по UDP до ответа на рукопожатие. Более поздний сбой транспорта идёт обычным путём отключения: updater сообщает `ConnectionFailed`, сохраняет подтверждённые байты временного файла и докачивает их при следующем запуске. Собственная проверка updater «список файлов получен один раз за сессию» не изменена.

### Миграция

База `fcac7eb0824ea23a67fa4e2bd8804d4e03fdda98` (`2026.1.80-dev`) → `2026.1.81-dev`: исправление поведения подключения на стороне клиента. Конверсия исходников, настроек, данных и сохранений не требуется. Пересоберите и разверните клиентские роли; клиент без исправления продолжает работать с исправленным сервером и наоборот. Сетевой протокол, runtime `0.0.82`, Managed ABI `9`, поколение updater и схема ресурсов не меняются, поэтому смешанные развёртывания остаются совместимыми, а откат возвращает прежнее поведение.

## 2026.1.80-dev - 2026-10-28

### Исправлено

- Внутренним именам слота данных препроцессора и диагностических функций валидатора атрибутов AngelScript заданы отдельные имена единицы трансляции: её теперь можно объединять в Unity batch с backend и реализацией удалённых вызовов. Значение слота, текст объявления скрипта и привязка к исходной позиции сохраняют прежний смысл.

- Внутренние helper’ы тестов AngelScript получили различимые имена, а обращения к общим фикстурам явно выбирают владельца в Unity batches. Имена тестов, проверки и встроенные исходники скриптов сохранены; макросам тестов расширенных операций также заданы отдельные имена.

- Макросы памяти заголовков сокетов Windows SDK и их транзитивные раскрытия сохраняются после очистки макросов, позволяя поздним подключениям Asio компилироваться в Unity batches.

### Миграция

База `28c84c5d9d21f5a33b2122977314383842dfe414` (`2026.1.79-dev`) → `2026.1.80-dev`: пересоберите затронутые нативные цели AngelScript в обычной и Unity-конфигурации. Выполните полный `RunUnitTests` в обычной и Unity-сборке, чтобы весь список тестовых исходников и зависимая проверка ресурсов использовали соответствующий бэкенд. Пересоберите цели Windows и скомпилируйте настоящие заголовки сокетов SDK после очистки макросов Windows, включая Unity-сборки с поздним подключением Asio. Преобразование исходников проекта, настроек, сохранений и схемы ресурсов не требуется: меняются приватные имена C++ и доступность макросов заголовков Windows. Runtime `0.0.82` и Managed ABI `9` прежние; развёртывайте и откатывайте согласованную нативную ревизию и конфигурацию сборки вместе.

## 2026.1.79-dev - 2026-10-28

### Изменено

- Фильтрация ресурсов пакетов включается явно через `Baking.FilterResources = True`.
  По умолчанию `False` включает все доступные выходы текущих baker-ов без каталогов
  ресурсных корней. Свежесть манифеста, обязательные выходы и ограничения сторон
  пакетов и целевых приложений проверяются в обоих режимах.

### Исправлено

- Нормализованы фикстуры заголовков генератора WinAPI перед явным преобразованием в CRLF: тесты продолженных комментариев проверяют корректные LF- и CRLF-заголовки при любом окончании строк в checkout.

### Миграция

- База `a015f258b6e4cfe1c35e53f5439d7d6bf438276d` (`2026.1.78-dev`). Повторите
  конфигурацию, сборку и bake перед упаковкой. Для прежнего отбора по ссылкам
  задайте `Baking.FilterResources = True`; для поставки всех текущих выходов
  опустите настройку или задайте `False` и уберите каталоги корней, служившие
  только фильтрации. Данные FixedType по-прежнему используют `.foinfo`.
  Конверсия сохранений не нужна; версия манифеста `1`, runtime `0.0.82` и
  Managed ABI `9` прежние. Откат выполняется согласованными конфигурацией,
  бинарными файлами и запечёнными артефактами.
- Нативные вызовы `ResourceUsage::CreateManifest` передают явный boolean
  `filter_resources` после `build_hash` и `config_hash`, перед callbacks
  доступности и зависимостей. Значение `true` сохраняет прежний отбор.

## 2026.1.78-dev - 2026-10-28

### Исправлено

- В русском руководстве изображений сохранены fragment ID грамматики FOFRM и скриптовых анимаций криттеров; восстановлены ссылки из истории изменений и руководства корневого движения спрайтов.
- В реестре контрактов отражён опубликованный переход совместимости часов движения с runtime `0.0.81` на `0.0.82`, включая совместную пересборку, развёртывание и откат.

- Unity-фикстуры изолированы от параметров окружения CI; web/database-фикстуре передан обязательный корректный размер batch; проверенные счётчики корпуса примеров обновлены для нового примера сборки; пунктуация нового комментария теста нормализована; helper’ам нового теста видимости Map явно указаны пространства имён для Unity-компиляции.

- Выходы bin/obj управляемых инструментов сборки исключены из сайта документации; аудит артефакта отклоняет их публикацию, сохраняя авторские исходники инструментов.

- Сканирование SDK-макросов учитывает продолженные строки, комментарии и литералы C/C++, исключает похожий на директивы текст документации и сохраняет настоящие директивы после комментариев. Учтены физические переносы в raw-строках и числовые разделители; registry/header-регрессии выполняются в CI проверки обновления Engine. Правила отбора макросов, allowlist и формата вывода сохранены.

### Миграция

База `248465a278cadec22004b9c461c2f3be41659a5e` (`2026.1.77-dev`) → `2026.1.78-dev`: исправлены сканирование SDK-заголовков, регрессионные фикстуры CI и документация. Пересоберите генератор и выполните его registry/header-тесты; перегенерируйте сайт и пакет документации для ИИ, затем повторите целевые проверки Unity, временной совместимости и примеров. Обновляйте инвентарь SDK только по закреплённым metadata и SDK, сохраняя существующий allowlist. Конверсия исходников, настроек, данных или сохранений не нужна. Runtime `0.0.82` и Managed ABI `9` прежние; согласованные комплекты развёртывания и отката совместимы.

## 2026.1.77-dev - 2026-10-28

### Добавлено

- Добавлен серверный `Map.GetMovableHexesInSight(origin, radius)`; см. [контракт запроса](../explanation/maps-and-movement.md#трассировка-линий).

### Миграция

- База `9f07d5b17eb54b0f3b6adceffabbefddaeb603e5` (`2026.1.76-dev`) → `2026.1.77-dev`. API расширен; прежние значения и сохранения не меняются. Перегенерируйте привязки/метаданные, пересоберите native-роли и выпеките согласованные ресурсы. Унаследованный runtime `0.0.82` и Managed ABI `9` сохранены; бинарники, сборки и ресурсы обновляются и откатываются вместе.

## 2026.1.76-dev - 2026-10-28

### Добавлено

- Добавлена registry-backed генерация `Source/Essentials/WinApiUndef.inc` через `BuildTools/WinApiUndefGenerator/WinApiUndefGenerator.Cli.csproj`. Генератор читает официальный `Windows.Win32.winmd` и установленные SDK headers, добавляет только реальные macro aliases с PInvoke evidence или generic A/W alias, сохраняет macro-only записи и compile-proven allowlist, а активные `#undef` из allowlist удаляет. Повторная генерация даёт байт-идентичный результат. Закрепляйте версию metadata-пакета и записывайте её хэш.
- Добавлена отдельная job `unity` в `validate.yml` для независимой проверки CMake Unity-сборки. Job задаёт `FO_UNITY_BUILD=ON` и `FO_UNITY_BUILD_BATCH_SIZE=32`, запускает configure/build fixtures, а затем обычный validator `unit-tests`. Она выполняется при `all` и доступна вручную через `job: unity`. Существующая job `unit-tests` сохраняет независимые translation units, а bundled third-party targets не объединяются.
- Добавлена явно включаемая CMake Unity-сборка собственных core libraries и приложений. `FO_UNITY_BUILD=ON` выбирает режим `BATCH`; `FO_UNITY_BUILD_BATCH_SIZE` по умолчанию равен `32` и принимает только положительные десятичные целые. Обычные независимые translation units остаются режимом по умолчанию, а bundled third-party targets не объединяются. Повторяющиеся внутренние идентификаторы и протекание макросов между исходниками исправляются во владеющих исходниках, без исключения целых подсистем.

### Миграция

- База `6946ad2d1dc7b39487206d2015d1e24f63dea882` (`2026.1.75-dev`) → `2026.1.76-dev`: повторно настройте затронутые build directories. Существующие конфигурации сохраняют `FO_UNITY_BUILD=OFF`; для включения настройте проект с `-DFO_UNITY_BUILD=ON`, при необходимости задайте положительное `-DFO_UNITY_BUILD_BATCH_SIZE=<N>` и пересоберите затронутые targets. Используйте генератор при обновлении инвентаря макросов Win32, просмотрите сгенерированный файл и выполните Unity и обычную Windows-сборку. Callable APIs, сохранённые данные, resource schemas, runtime compatibility markers, Managed ABI и configuration hashes запекания не изменились; миграция исходников, сохранённых данных или runtime не требуется. Откат восстанавливает прежние ревизию Engine, входные данные генератора, конфигурации CI и сборки вместе.

## 2026.1.75-dev - 2026-10-27

### Исправлено

- Все три генератора конфигураций примеров получают runtime-owned настройки из native-констант `SettingNames`. Native lexical masker исключает комментарии и литералы, поэтому generated defaults больше не присваивают значения, которые задаёт инициализация runtime.
- Тесты Mapper удерживают выгруженные карты до завершающих проверок inspector, undo и redo, не читая уничтоженные карты через устаревшие ссылки.
- Добавлен `ScriptExceptions.OpenCaptureScope()` для намеренных failure-injection сценариев. Перехваченные сообщения сохраняют исходный текст и все внешние/глобальные счётчики исключений, но не вызывают native-уведомление и автоматическое завершение unattended-приложения. Перехват следует логическому async-потоку и заканчивается при Dispose; посторонние потоки и отложенные ошибки Task сохраняют обычную native-обработку.
- Регрессии регистрации и документации проверяют общий флаг запуска сервиса; пунктуация комментариев и оформление регрессионных тестов нормализованы без изменения соответствующего исполняемого кода.

### Миграция

База `56287b1974adcedd3d0a3ec641e9a9eb49ff5247` (`2026.1.74-dev`) → `2026.1.75-dev`: перегенерируйте каждый пример его `generate_config.py`, затем выполните `--check`. Существующим вызывающим конверсия исходников и сохранений не нужна; harness может явно перехватывать намеренно сообщаемые ошибки новым CoreScripts helper, сохраняя точные проверки и подтверждения исключений. Пересоберите native-роли и перепеките managed scripts/resources для согласованного развёртывания. Runtime `0.0.82`, Managed ABI `9`, существующие API и форматы данных не меняются относительно этой базы; откатывайте соответствующие binaries и ресурсы вместе.

## 2026.1.74-dev - 2026-10-27

### Исправлено

- Пакеты движения получают монотонное время отправки вместо времени кадра: ложная перемотка больше не телепортирует NPC в конечную точку маршрута.
- Убран лимит размера полного пакета документации для ИИ: changelog и владеющие руководства сохраняются целиком, без сокращений.

### Миграция

База `497af3a8d718fd7cd9074ac278a0021411c63bb6` (`2026.1.73-dev`) → `2026.1.74-dev`: пересоберите native-роли/тесты и перегенерируйте выходные файлы документации; конверсия исходников/данных не нужна. Сгенерированный манифест документации больше не публикует `full_context.max_bytes`; потребители не должны требовать это поле. Native/script API и layout данных не изменились; runtime повышен с `0.0.81` до `0.0.82`, Managed ABI `9` остаётся прежним. Развёртывание и откат выполняются согласованным комплектом.

## 2026.1.73-dev - 2026-10-26

### Миграция

База `00c3c4cf5207ec7080179e4c9d455221ff1149d4` (`2026.1.72-dev`) → `2026.1.73-dev`: изменены только комментарии; миграция не требуется.

## 2026.1.72-dev - 2026-10-26

### Исправлено

- Исправлены getters synctime на полном диапазоне и bytecode/lifetime/service assertions тестов.

### Миграция

- База `3cc3a490b8f5700a6370a4192f526bcaa1d04ab1` (`2026.1.71-dev`). Пересоберите/перепеките; конверсия исходников/данных не нужна. Единицы, API, форматы, runtime `0.0.81` и Managed ABI `9` прежние. Откат согласованными артефактами.

## 2026.1.71-dev - 2026-10-26

### Исправлено

- Исправлены noexcept libc++, типы, поиск, ссылки резервирования и defaults примера.

### Миграция

- От `4dc5c55f59240f45e0e2d9f9f2564261b3ffa471` (`2026.1.70-dev`). API/настройки/значения/форматы, runtime `0.0.81` и Managed ABI `9` прежние; без конверсии. Пересборка/генерация документации; откат согласованными артефактами.

## 2026.1.70-dev - 2026-10-26

### Исправлено

- Исправлены сдвиги камеры square, типизированный slot/cleanup handle результатов `ScriptFunc` и Git-зависимости build hash проекта, включая packed refs/worktrees. Snapshot fixtures используют runtime metadata; сохранены входящие isolation/shutdown checks.

### Миграция

- База `fa15b0b7c57535af600b4212e39e2c20fa2abe4d` (`2026.1.69-dev`) → `2026.1.70-dev`: переконфигурируйте, пересоберите native/расширения и перепеките ресурсы. Конверсия исходников/сохранений не нужна: borrow результатов, cover, координаты и identity скомпилированного Baker сохраняют смысл. Runtime `0.0.81`, Managed ABI `9`, persisted formats и wire-аргументы RPC не меняются.

## 2026.1.69-dev - 2026-10-26

### Миграция

База `6cff188c9b644732ab4e330c47a6cbdf739fcbcc` (`2026.1.68-dev`) → `2026.1.69-dev`: интегрированы FOFRM/ресурсы/время. Совместимость runtime становится `0.0.81`; Managed ABI остаётся `9`. Пересоберите и перепеките все роли, разворачивайте только согласованные артефакты. Значения сохранений и сетевые единицы сохраняют смысл.

- Кадры импорта заменяют Width/Height на `isize32 Size`, NextX/NextY — на `ipos32 Motion`. Размещение остаётся Offset: знаковые центры BAM и bbox/center SPR, включая общие кадры, задают размещение; дельты FRM/ART остаются движением. В FOFRM Move/FrameMoves заменяются на Motion/FrameMotions; старые ключи отклоняются до разрешения зависимостей. Пересоберите baker и перезапеките корни BAM/SPR; проверки сужения и layout SpriteResource v3 сохраняются.
- Native-переименования: GetCurSpr → GetCurrentSprite, GetSpr → GetSprite, GetDir → GetDirection, GetDirCount → GetDirectionCount, GetStateAnim/GetActionAnim → GetStateAnimation/GetActionAnimation, GetSprOffset(frame) → GetSpriteOffset(frame), RefreshParams → RefreshParameters, Sprite::SetDir и overrides → SetDirection. Обновите вызовы; GetCurrentDirection и API направления entity/model сохраняют имена. Размещение читает GetSpriteOffset(frame), движение — GetSpriteMotion().
- SpriteSheet.GetWholeTicks → GetDuration, DurationMs/GetDurationMs кадров → Duration/GetDuration (`timespan`). Интервалы моделей/частиц, MovingContext/look-ahead, FogLayer.TransitionDuration и UDP retry типизированы. Секунды Ozz/backend/GPU и миллисекунды JSON отчёта bake остаются граничными преобразованиями. Delay принимает timespan; дробные преобразования сохраняют точность, конструкторы AS проверяют переполнение.
- Замените целые FogLayer.TransitionDuration и числовые аргументы MovingContext.EvaluateProjectedHex: C# `new timespan(150, 2)` / `new timespan(100, 2)`, AS `timespan(150, 2)` / `timespan(100, 2)`. MovingContext.GetElapsedTime/GetWholeTime возвращают timespan; используйте его напрямую либо `nanoseconds / 1_000_000.0` (native `to_ms<float64_t>()`) для дробных миллисекунд. `milliseconds` отбрасывает доли. Старые числовые вызовы не проходят проверку типов; временные значения не требуют миграции сохранений.
- Привязки общих обрезанных кадров сохраняются в координатах холста по цепочке ссылок. Явная нулевая длительность native/script-последовательности сохраняет ручной выбор кадра; файловые таймлайны положительны. Обновления движущихся предметов с долями мс и двойная точность расчёта цикла модели сохраняют движение и конечную замороженную позу. Константы интервалов сохраняют значения/единицы; сборщики зависимостей стоят перед входами baker.
- Удалены TextureAnimation и native-проигрывание текстур; многокадровые текстуры моделей отвергаются. Сохраняются статические Texture/Parent, FOFRM Size и UV полного холста. Перезапеките LFMODINF schema 5; LFMODMSH/LFOZZRIG прежние.
- Полный bake сохраняет неиспользуемый арт и выпускает Resources.usage.json из типизированных Resource-корней, обязательных выходов и runtime-зависимостей. Упаковка требует согласованный manifest. Помечайте ресурсные свойства Resource; принудительно включайте пути script/GUI/config/непрозрачных форматов через обычные FixedType-массивы ресурсов, не конструкторы. Перед упаковкой выполните bake.

### FOFRM и миграция ресурсов

- Используйте PascalCase ключей/секций, `Key = Value` и продолжения с одним пробелом (без конечного слеша). Иные порядок/пробелы допустимы. Перенесите направление 0 в корень, разрешив конфликты полей; используйте `[HexDir 1]`..`[HexDir 5]` или `[SquareDir 1]`..`[SquareDir 7]` активной геометрии. Прежний порядок градусов hex 30/90/150/210/270/330 или square 45/90/135/180/225/270/315/0 соответствует индексам 0..N-1. Старые Dir/именованный ноль отклоняются до разрешения источников, без fallback.
- fps → Fps; Alias → Source, Effect удаляется. offs_x/offs_y и OffsetX/OffsetY заменяются на `Offset = X Y` с сохранением carry. frm/Frm/frm_N/Frm_N заменяются взаимоисключающими непустыми Frame/Frames; Count удаляется, активные ссылки/повторы/порядок сохраняются. Frame содержит один полный путь; имена с пробелами в Frames заключайте в кавычки. Старый формат отклоняет FO_TEMPORARY_COMPAT(FofrmLegacyDescriptor, "2026-12-31"); отказы Alias/Effect также ограничены 2026-12-31.
- NextX_N/NextY_N заменяются на FrameOffsets: одна пара знаковых int32 X Y на активную ссылку до разворачивания; отсутствующее поле означает нули. Пустые, неверные, выходящие за диапазон, несоответствующие числу ссылок и списки без ссылок запрещены. Offset и дочерние смещения кадра складываются один раз без накопления/изменения импортированных дельт; размещение дочерней последовательности отбрасывается, carry Offset сохраняется. Переполнение int32 запрещено. Size/FrameSizes меняет размер W H в 1..65535, смещения остаются в заданных пикселях.
- Source наследует целые коллекции/направления/размещение/движение/тайминг; корневые преобразования служат умолчанием всем направлениям. Массивы ссылок применяются до grid/разворачивания, FrameIndices — после. Frame/Frames по умолчанию считает 10 кадров/с по итоговым кадрам. Duration/FrameDurations — положительные миллисекунды; локальное время приоритетнее корневого, смена направления сохраняет фазу разных таймлайнов. Fps именованного направления и Fps0 запрещены; legacy-clock ноль нормализуется до 10 fps, положительные доли мс — до 1 мс. Прежние Color/Encoded/Bilinear сохраняют байты; Data/Normal исключают alpha crop и запрещают ColorSpace, Area не увеличивает изображение. Композиция/фильтры: [грамматика FOFRM](../how-to/content/image-format.md#fofrm-grammar).
- Корни FOFRM подавляют транзитивные входы между фильтрованными пакетами/overlay. Прямые ссылки game/model/UI/script на потреблённые изображения/промежуточные FOFRM замените отдельными корневыми обёртками; входы монтируйте явно. Фильтры выходов сохраняют зависимости; загрузчики NewName объявляют ResolveOutput. Пропуски/циклы и более 64 узлов FOFRM запрещены до преобразования. Отпечатки содержимого обновляют зависимости и SpriteInfo при прежнем stat, включая отложенную выпечку; удаление последней ссылки возвращает самостоятельный выход. Приватные `.baker-cache/Image/` snapshots не поставляются.
- Sprite v3/SpriteInfo2 требуют полной выпечки изображений. Общие пиксели сохраняют раздельное время/смещения/движение. Конечное продолжение ConfigFile одинаково работает у EOF и с переводом строки; пустые значения проверяет потребитель.

## 2026.1.68-dev - 2026-10-26

### Исправлено

- Регистрация Windows-службы записывает тот же параметр `server-service-start`, который читает точка входа службы. Для существующих регистраций с прежним нераспознаваемым суффиксом `--server-service` администратор должен обновить команду запуска либо пересоздать регистрацию обновлённой утилитой.

- Нативные потребители именованных аргументов используют общий разбор
  `CommandLineArgs`: пути runtime host, выбор конфига/subconfig, writable root,
  fork и флаги Windows-службы. `GetSettings()` сохраняет порядок повторов,
  `GetSettingValue(name, std::nullopt)` выбирает последнее явное значение.
  Раннее чтение теперь удаляет пробелы по краям имён опций так же, как обычное
  применение настроек.
  Встроенные имена используют константы `SettingNames`, сформированные из
  `Settings.inc` в `Common.h`; имена только для командной строки остаются в
  `CommandLineSettings`. Нативным потребителям нужно заменить
  `CommandLineSettings::CommonNonInteractive`, `CommonUserWritablePath` и
  `ClientForceEmbeddedRuntime` на соответствующие константы `SettingNames`.
  Идентификаторы констант настроек используют `Group_Name`, например
  `SettingNames::Common_NonInteractive`; нативные обращения с прежним слитным
  написанием `GroupName` нужно обновить. Имена ключей конфигурации с точкой
  и их значения сохраняются.

- Headless-приложения всегда сообщают о неинтерактивном режиме и записывают ошибку
  в лог перед запросом завершения с ошибкой, в том числе при `Common.NonInteractive = False`.
  `IsNonInteractiveMode()` доступна через `Application.h`; обработка сообщений
  находится в графической и headless-реализациях приложения.

- Раннее чтение `Common.NonInteractive` и `Client.ForceEmbeddedRuntime` использует
  общий поиск `CommandLineArgs::GetSettingValue`, сохраняя последнее вхождение,
  неявное значение флага и интерпретацию текста каждой вызывающей стороной.

- `Common.NonInteractive` устраняет блокировку автоматизированных запусков системными
  окнами ошибок. Сообщение и стек сохраняются в логе, затем выбирается путь завершения
  с ошибкой, соответствующий `Exit`, включая прямые вызовы и ошибки до создания приложения.

### Документация

- Сохранены проверенный бюджет полного AI-пакета и состав целых документов из ADR-0003; выдача перегенерируется после интеграции описания CLI и политики ошибок.

### Миграция

- Средствам автоматизированного запуска графических приложений следует передавать
  `--Common.NonInteractive True`. Headless-приложения не требуют флага. По умолчанию остаётся `False`; проект
  может включить режим в startup hook для агентских сессий. Изменение сетевого протокола,
  сохранённых данных или вызовов скриптов не требуется.

- База `5c32423c1f05f1c42aaa81b02497f4fec79afca7` (`2026.1.67-dev`) -> `2026.1.68-dev`. Перед развёртыванием совместно пересоберите native-приложения и пересоздайте API/metadata и baked resources. Существующие settings сохраняют значения и defaults; `Common.NonInteractive` является новой readonly boolean-настройкой с default `False`. Конверсия сохранённых данных не нужна; wire `0.0.80`, Managed ABI `9`, форматы ресурсов и client-host ABI не меняются. Откат возвращает согласованные прежние binaries и resources.
- Нативный startup использует `CommandLineArgs::GetSettingValue(name, implicit_value)` и упорядоченный `GetSettings(name)` с общими именами `CommandLineSettings`. Views заимствуют argv; вызывающая сторона сохраняет его владельца. Default scalar-значение — `"1"`; `std::nullopt` пропускает вхождения без значения. Явная пустая строка и отрицательные числа остаются значениями. Каждое вхождение config/sub-config по-прежнему требует значения; сохраняются порядок append/sub-config и первый допустимый writable root. Существующие script calls не удаляются и не переименовываются; проекты, использующие helpers, пересобираются с текущими headers. Автоматические graphical launchers передают non-interactive-флаг до создания процесса; config/startup hook начинает действовать только после загрузки settings. В этом режиме системные error dialogs заменены записью log/error trace и failed quit. Обычные графические запуски сохраняют модальные ошибки; headless-приложения всегда используют non-interactive-путь.

## 2026.1.67-dev - 2026-10-26

### Добавлено

- Независимый watchdog наблюдает незавершённые входящие серверные RPC и полные входные фреймы в очереди. Настройки `ServerNetwork.RemoteCallWarningTimeMs`, `RemoteCallDisconnectTimeMs`, `RemoteCallWarningIntervalMs`, `MaxPendingRemoteCalls` по умолчанию равны `1000`, `30000`, `10000`, `256`. Ноль независимо отключает реакцию по возрасту или предел допуска; отрицательные настройки отвергаются при запуске. Диагностика содержит идентификаторы/счётчики вызовов и готовность очереди без аргументов.

### Изменено

- RPC используют общее с ожидающими временными событиями владение завершением script backend. Managed-регистрация передаёт прямые `Task`-делегаты, включая `Task<T>`, приведённый к объявленному `Task`; wire-результат остаётся void, синхронные Action-adapters сохраняются. Detached-завершение RPC может учитываться без script pump; завершение таймера сохраняет скриптовый контекст. Teardown закрывает вход фоновых completion до освобождения backend. Отмена освобождает учёт, не становясь ошибкой скрипта.

### Миграция

- База `f29635c8dce0c3c4b39c30fd6d31ab0059f568db` (`2026.1.66-dev`) → `2026.1.67-dev`. Маркер runtime-совместимости `0.0.79` → `0.0.80`; пересоберите native-приложения/расширения и перепеките все роли скриптов с согласованными CoreScripts. Native `BaseEngine::RemoteCallHandler` получает четвёртый аргумент `shared_ptr<ScriptCallCompletion>`: сохраняйте его до завершения/отказа от отложенного native-обработчика. Обычный синхронный native-обработчик может его игнорировать. Интеграции backend используют `FuncCallData::Completion`; включать `CompletionOnAnyThread` можно только для detached callbacks. Старые присваивания обработчика с тремя аргументами отвергаются native-компилятором; compatibility shim не добавлен.
- Проверьте настройки отключения выше с учётом законных долгих обработчиков. Отключение закрывает транспорт с новым `DisconnectReason::RpcRuntimeLimit = 11`; оно не отменяет произвольные Tasks, не прерывает код и не откатывает игровые эффекты. Значения причин `0..10`, wire-аргументы RPC, сохранённые значения, ABI managed-генератора `9` и форматы ресурсов сохраняют смысл. Конверсия сохранённых данных не нужна. Публикуйте согласованные бинарные файлы/ресурсы вместе; несовместимые комплекты отвергаются идентификатором совместимости. Откат восстанавливает прежние согласованные бинарные файлы/ресурсы и конфигурацию вместе.

## 2026.1.66-dev - 2026-10-26

### Исправлено

- В `MigrationRule` для `Rename`, `Transform` и `Remove` разрешены legacy source-идентификаторы с whitespace, заключённые в двойные кавычки. Голая последовательность слов, пустые аргументы, незакрытые кавычки и replacement с whitespace отклоняются. Общий tokenizer остальных metadata-тегов не изменён.

### Изменено

- Запрещён whitespace в authored prototype ID после разрешения `$Name`/file-stem и до разрешения миграций, хеширования или проверки дубликатов. Слеш и знак доллара по-прежнему зарезервированы для адресации вложенных секций.

### Миграция

- Переименуйте authored prototype ID с whitespace и сохраните прежнее имя только как quoted source, например `///@ MigrationRule Proto Modifier Rename "Local knowledge" LocalKnowledge`. Обновите native и Python readers совместно, пересоздайте metadata и запеките согласованные ресурсы. Существующие сохранённые ID загружаются через эти правила; изменение runtime compatibility-marker или Managed ABI не требуется.

## 2026.1.65-dev - 2026-10-26

### Добавлено

- Добавлена native-пауза симуляции с независимым ручным, именованным и стартовым владением. Задачи таймеров/движений и кадровая обработка скриптов останавливаются, а обслуживание соединений, игроков и служебных задач продолжается. Полная quiescence сохраняет уже существующую паузу и отвергает повторный вход в управление до захвата mutex. Состояние жизненного цикла сессии доступно через native-запрос и health-вывод.
- Снимок формата `4` сохраняет именованные таймеры и движения персистентного мира: границу выданных id таймеров, конкретную сигнатуру callback, остаток задержки, карту, прогресс и лимит разрешённого движения. Исполнение восстанавливается на часах нового процесса без повторного события начала движения. Неподдерживаемые владельцы, delegate-callback и незавершённая Managed-работа блокируют снимок; native-проект может добавить собственную подсчитанную диагностику допустимости.
- Задержки удерживаемых типов worker сохраняются при подаче, пробуждении и отложенном повторном запуске; весь запрос удержания проверяется до изменения планировщика. Выданные id таймеров резервируются до стартовых callback, а исчерпание id отвергается вместо переполнения до нуля.

### Миграция

- При переходе с `2026.1.64-dev` пересоберите native-роли, заново сгенерируйте/выпеките согласованные ресурсы сервера/клиента и Managed-сборки. Маркер совместимости меняется с `78` на `79`; Managed ABI остаётся `9`. Обновляйте и откатывайте согласованные бинарники, сборки и ресурсы вместе.
- Native-потребитель снимков должен строго разбирать и заполнять формат `4`, включая `LastTimeEventId`, именованные `TimeEvents` и `CritterMovements` с лимитом движения. Формат `1` и донорские `2`/`3` отвергаются: явно конвертируйте контейнер проекта с согласованным миром либо создайте новый снимок согласованными ресурсами. Движок предоставляет состояние/байты, а не парсер контейнера. Неудачно восстановленную сессию необходимо уничтожить.
- Владельцы снимка должны быть достижимы обычным восстановлением персистентного мира; отсоединённые/временные владельцы и движение прикреплённых криттеров блокируют снимок. Проект не должен повторно создавать захваченные таймеры в init-callback и обязан добавить проверки собственного состояния, существующего только в памяти. Пауза является native-возможностью встраивания и не включается как игровая политика. Стартовое время заморожено через init/restore/start callback; долговременные именованные удержания явно восстанавливает контроллер проекта. Имеющиеся настройки, id скриптовых методов/событий и значения персистентных свойств сохраняют смысл.

## 2026.1.64-dev - 2026-10-26

### Исправлено

- Списки ID постоянных серверных держателей больше не изменяются в хранилище при отказе восстановления криттера. Частичный runtime-граф по-прежнему сокращается, но повторная загрузка сохраняет исходные постоянные ссылки и ошибку; восстановление отсутствующего дочернего документа возвращает весь граф. Успешные изменения pre-load и явные миграции продолжают сохраняться обычным образом.

### Миграция

- База `17b4dab02495de2f2877e552d7811dd48951fc41` (`2026.1.63-dev`) → `2026.1.64-dev`. Конверсия данных проекта не требуется: публичные API, схемы сохранений, форматы ресурсов, runtime compatibility `0.0.78` и Managed ABI `9` не изменились. Прежняя низкоуровневая семантика сокращения runtime-списков сохранена; только неуспешное восстановление верхнего уровня больше не записывает частичные списки. Пересобрать затронутые серверные роли и native-тесты, а для развёртывания использовать серверные и клиентские ресурсы одной согласованной выпечки. Откат восстанавливает прежние согласованные binaries и ресурсы вместе.

## 2026.1.63-dev - 2026-10-25

### Исправлено

- Проекты CMake могут не задавать `FO_APP_ICON`. Пустое значение больше не вызывает ошибку конфигурации `FO_APP_ICON not specified` и не создаёт ресурс значка; явный путь к значку сохраняет прежний сгенерированный ресурс.

### Миграция

- База `4588149fa4e4493ed6dddfea0a2fdf65d17c1f3e` (`2026.1.62-dev`) → `2026.1.63-dev`. Это расширение только конфигурации, а не изменение runtime, сети, сохранённых данных или ABI. Совместимость runtime остаётся `0.0.78`, Managed ABI `9` и версия контейнера спрайтов прежними. Конверсия сохранений не требуется. Откат восстанавливает согласованные предыдущие исходники CMake и сгенерированные справочники.
- Проекты, которые уже задают `FO_APP_ICON`, не нуждаются в изменении исходников или контента: выполните обычные reconfigure и rebuild, сохранив тот же абсолютный путь значка и ресурс `101 ICON`. Пример и validation-проект без значка теперь конфигурируются успешно и получают пустой `.rc` вместо `101 ICON ""`. Объявления ищутся через `rg -n "FO_APP_ICON" <project-cmake-and-interface-paths>`; прежняя ошибка была диагностикой configure `FO_APP_ICON not specified`. Не подставляйте значок другого проекта и не восстанавливайте удалённый ресурс только ради старого требования.
- Перегенерируйте модель CMake и справочники через `python BuildTools/docs_cmake.py --write`, затем выполните целевые тесты конфигурации/документации и полный contract diff. `test_actual_scaffold_configures_without_app_icon` запускает настоящий configure validation-проекта и проверяет отсутствие ресурса значка. Конфигурации с непустым значком требуют прежних проверок сборки и пакета. Маркер совместимости runtime, сетевой протокол, сохранённые свойства, схема ресурсов и идентичность updater не меняются.

## 2026.1.62-dev - 2026-10-24

### Исправлено

- Выполняющееся TimeEvent остаётся зарегистрированным и приостановленным во время managed await и AngelScript Yield. Изменения контекста и срок повтора применяются после окончательного завершения скрипта; отмена и очистка владельца исключают восстановление события поздним завершением. Сохраняется прежняя политика ошибок: явный `Repeat` контекста действует после ошибочного вызова, `Stop` имеет приоритет, а ошибка без явного перевзвода удаляет событие.

### Изменено

- Во все overloads `Game`/entity `CountTimeEvent` (callback и ID) Managed и AngelScript добавлен `bool excludeExecuting = false`. По умолчанию считаются все подходящие зарегистрированные записи; `true` исключает выполняющийся или приостановленный в `await`/`Yield` callback до финализации. Изменение и отмена по-прежнему обращаются к зарегистрированной записи.

### Миграция

- Собственные native-dispatcher используют `TimeEventManager::FireAndAdvance(entity, event_id)` вместо удалённого результата `FiredTimeEvent` и раздельной публичной пары `FireTimeEvent` / `PostFireTimeEvent`. Менеджер владеет приостановленным выполнением и финализацией; вызывающая сторона сохраняет блокировку владельца и повторно ставит задание с возвращённой optional-задержкой. Schedule/cancel hooks сохраняются до остановки всех производителей продолжений. Найти в собственных native sources `FiredTimeEvent`, `FireTimeEvent` и `PostFireTimeEvent`; прежние прямые вызовы не компилируются C++.

- Сигнатуры таймеров, ID, единицы, интервалы по умолчанию и форматы сохранений прежние. Исправлено преждевременное завершение: проверить код, который рассчитывал на перекрытие повторов или раннее удаление одноразового события. Пересобрать все затронутые native-роли, managed assemblies и согласованные ресурсы одной запеканкой. Конверсия сохранений не нужна. Runtime меняется с `0.0.77` на `0.0.78` для native/managed completion bridge; Managed ABI остаётся `9`. Смешанные старые/новые binaries или ресурсы не поддерживаются. База: `af0770a5ef98ef31fa57c448f27ed4ce3fa86ee4` (`2026.1.61-dev`); этот шаг — `2026.1.62-dev`.

- Проверить все вызовы `CountTimeEvent` (`rg -n "CountTimeEvent" <script-and-native-source-dirs>`). Singleton guards, активный статус и ожидание completion сохраняют включающий выполнение подсчёт по умолчанию. One-shot остаётся зарегистрированным до terminal completion, поэтому коалесцирование снимков явно исключает выполнение: Managed `owner.CountTimeEvent(Callback, excludeExecuting: true)` или `Game.CountTimeEvent(id, excludeExecuting: true)`; AngelScript `owner.CountTimeEvent(Callback, true)` или `Game.CountTimeEvent(id, true)`; native `manager.CountTimeEvent(entity, func_name, id, true)`. Рядом с выполняющимся снимком можно поставить отдельный one-shot. Старый scheduler сохранял повторяющиеся записи, но удалял one-shot после возврата первого вызова; ни одно значение флага не воспроизводит эту смешанную политику времени жизни целиком. Прежние аргументы, ID и единицы сохраняют смысл. Перед bake пересоздать оба backend и скомпилировать Server/Client/Mapper.

## 2026.1.61-dev - 2026-10-24

### Исправлено

- Сохранены дробные миллисекунды при перемещении спрайтов предметов: на клиентах с высокой частотой кадров больше не теряется часть перемещения на каждом обновлении.

### Изменено

- Отозваны предложенные в ПР #227 клиентские/мапперные `Map.BlockHex(mpos hex, bool full)` и `Map.UnblockHex(mpos hex)`. Серверные ручные блокировки не передаются клиентам, поэтому независимые локальные флаги не обеспечивают согласованный поиск пути и приводят к повторным серверным коррекциям движения. Локальные флаги, нативный setter и их тесты удалены: неполный механизм больше не предоставляется проектам.

### Миграция

- База `57424cb5d2ac132b1fa8ba83e353d07cb6ca75e0` (`2026.1.60-dev`) → `2026.1.61-dev`. Опубликованный API master не изменён; отзыв затрагивает только пользователей прежних вершин ПР #227 `9c8237b0520041e3de78d878829c25c59ed5e030` и `6f31a6404207310332a39703ef784f26b054e644`. Удалить клиентские/мапперные вызовы `Map.BlockHex` и `Map.UnblockHex` из AngelScript/managed-кода, а также нативные обращения к `MapView::SetHexManualBlock` и флагам `Field::ManualBlock` / `ManualBlockFull`. Замены клиентского API нет: будущий серверный механизм должен синхронизировать начальное состояние и обновления до предоставления проектам. Существующие серверные методы сохраняют поведение и не заменяют клиентские вызовы.
- Найти затронутые исходники командой `rg -n 'BlockHex|UnblockHex|SetHexManualBlock|ManualBlockFull' <project-source-dirs>` и проверить сторону каждого использования: клиентские/мапперные вызовы скриптов не компилируются с пересозданными bindings; нативные обращения не компилируются из-за отсутствующих объявлений. Пересоздать метаданные, пересобрать затронутые binaries и совместно перепечь соответствующие ресурсы клиента/маппера. Обычные препятствия предметов/карт и синхронизация их свойств прежние. Конверсия сохранённых данных и формата ресурсов не требуется; маркер runtime остаётся `0.0.77`, Managed ABI `9` и контейнер спрайтов v2 прежние. При откате восстанавливать binaries и baked-ресурсы вместе; прежние сборки ПР возвращают несинхронизированный API.


## 2026.1.60-dev - 2026-10-23

### Добавлено

- Добавлена перегрузка `Game.LoadCritter(crId, forPlayer, map)` для обоих scripting backends. Управляемый игроком криттер или NPC восстанавливается непосредственно на сохранённой карте, hex и направлении с прежним порядком preload/init/load, инвентарём, отказом дубликатам и сохранением восстанавливаемых записей при неудачной загрузке отсоединённого графа. Прежняя перегрузка с двумя аргументами сохраняет глобальную карту; обе перегрузки теперь объявляют существующую гарантию покрытия результата через `FO_PROVIDES_COVER`. Предварительное чтение сохранённого поля выполняется через `Game.DbGetRecord`. При локальном восстановлении `OnMapCritterIn` вызывается перед init; первичная видимость обрабатывается после init, поэтому созданные в нём подписки получают первые появления. Если callback переместил восстановленного криттера, локальное восстановление сообщает об отказе исключением, сохраняя его валидные последствия. Рассылка видимости предметов прекращается при уничтожении наблюдателя или его уходе с карты.
- Добавлены нативные `ServerEngine::OnPlayerPreLogin` до любого пути регистрации/reconnect и `OnPlayerPreProcess` перед каждым полным сообщением вошедшего игрока. Pre-login отказ или недействительный кандидат прекращают вход до мутации; per-message отказ, уничтожение, отключение или замена соединения прекращают dispatch; без подписчиков политика допуска не устанавливается.
- Добавлена opt-in настройка `ClientNetwork.RequireInterthreadTransport` (по умолчанию `false`): она требует внутрипроцессный listener и немедленно отклоняет подключение без него; выключенная настройка сохраняет прежний выбор транспорта.
- Host/interthread и dedicated/TCP проверяются двумя клиентами с одним gameplay worker: все 64 запроса изменения мира должны дойти до обработчиков без потерянных обновлений.

### Миграция

- При переходе с `2026.1.59-dev` пересоберите нативные роли и заново сгенерируйте/запеките серверные и клиентские script resources на одной ревизии Engine. Центральный compatibility marker повышен с `76` до `77` из-за границы допуска сообщений игрока и metadata новых API/настройки; клиенту и серверу нужны согласованные пересобранные ресурсы. Не смешивайте предыдущие binaries и baked metadata. Откат восстанавливает прежний согласованный комплект binaries, assemblies и ресурсов.
- Прежние методы, события, настройки, сохранённые свойства, числовые id, единицы таймеров, resource schema и Managed ABI `9` не удалены и не переосмыслены. `Game.LoadCritter(crId, forPlayer)` сохраняет загрузку на глобальную карту; преобразование сохранённых данных не требуется. Нативный `EntityManager::LoadCritter` теперь принимает `(cr_id, for_player, nptr<ident_t> stored_map_id, bool& is_error)`: обновите нативные вызовы, передав выходной borrow для сохранённого id карты либо `nullptr`, если он не нужен, перед последним флагом ошибки. Загрузчик записывает восстановленный id карты до очистки `MapId` отсоединённого криттера; более ранний отказ не меняет выход, а назначение проверяет вызывающий код. Нативный `ServerEngine::LoadCritter(cr_id, for_player, nptr<Map> map = nullptr)` теперь обрабатывает оба назначения; обычные вызовы с двумя аргументами используют отсутствие карты по умолчанию, а явная карта сохраняет восстановление на сохранённой карте. Обе скриптовые перегрузки предоставляют покрытие свежего криттера; только перегрузка с картой требует уже подготовленного покрытия целевой карты вызывающим кодом. Перегенерируйте bindings обоих backends, чтобы Managed-анализатор видел гарантию покрытия результата обеих перегрузок. Перекомпилируйте Managed-код: `FOSYNC015` теперь может отвергнуть лишний `Sync.Widen` уже покрытого результата. Если вызов только проверял время жизни, замените его проверкой `IsDestroyed`; сохраните захваты, нужные для других сущностей или после освобождения покрытия.
- Embedded-клиенты могут включить `ClientNetwork.RequireInterthreadTransport = True`; обычные клиенты оставляют false. Нативные расширения подписываются на события допуска непосредственно: это не `///@ EngineHook` entry points и не экспортированные события скриптов `Game.On*`. Pre-login отказ предшествует регистрации, работе с БД, замене соединения и login success; per-message отказ прекращает queued input до dispatch. Аутентификацией, допуском кампании и автоматическим восстановлением roster владеет проект. Необязательное использование ищется через `rg -n "RequireInterthreadTransport|OnPlayerPreLogin|OnPlayerPreProcess|LoadCritter" <project-source-paths>`; неиспользуемые hooks и restore API не требуют правок скриптов. Проекты с явной инициализацией всех настроек Engine должны добавить `ClientNetwork.RequireInterthreadTransport = False`, сохранив обычные сетевые клиенты; config baker отклоняет неинициализированную настройку.

## 2026.1.59-dev - 2026-10-23

### Исправлено

- Замороженный проектом выбор позы/движения сохраняет действие на слой 3D-locomotion, пока действие в очереди проигрывается независимо. Добавлена регрессия перекрывающихся выборов; сохранён контроль для замороженного действия в очереди.
- В fixture повторного входа в sprite cache используется явное mutable-заимствование ячейки наблюдателя. Время жизни наблюдаемой копии сохраняется без поля-ссылки класса.

### Документация

- Инструкции агентам переработаны в компактный вход с маршрутами и обязательными общими правилами. Подробные контракты native-кода, жизненного цикла, managed-кода, конфигурации и документации остаются в профильных руководствах.
- В английских руководствах и русских переводах уточнены смысловые группы кода, безопасность исключений, владение свойствами и временем жизни, представления неизменяемых данных и границы проверок.

### Миграция

- База `62102cfedbd165d9ce73c600f78cb4e5750afbdc` (`2026.1.58-dev`) → `2026.1.59-dev`. Новых API/настроек проекта или конверсии сохранений нет: существующие числовые идентификаторы, единицы и форматы прежние. Замороженный выбор позы/движения продолжает отключать визуальный слой locomotion, пока действие в очереди использует собственные параметры воспроизведения; логическое перемещение не меняется. Пересобрать затронутые клиенты/Mapper. Runtime `0.0.76`, Managed ABI `9` и sprite container v2 прежние. При обновлении с более ранних версий необходимо выполнить предыдущую миграцию ниже. Перегенерировать и проверить документацию; откат восстанавливает согласованные предыдущие binaries, документацию и версию вместе.

## 2026.1.58-dev - 2026-10-23

### Изменено

- Накопление дельт, проекция цикла, перенос фазы, выбор кадра и визуальная компенсация выделены в AnimationMovement. CritterHexView сохраняет состояние движения и привязки; арифметика, жизненный цикл, скриптовые API и форматы ресурсов прежние.

- Обычные смещения спрайтов хранятся в SpriteSheet::_sprOffset, покадровые дельты визуального переноса — в _sprMotion. SetFrame(offset, motion) записывает соответствующие поля; нативный GetSprOffset(frame) читает обычное смещение, а GetSprMotion() заменяет прежний span дельт GetSprOffset(). CritterHexView вычисляет накопленный перенос, компенсацию и фазу цикла по дельтам motion. Общие GetSpriteFrameOffset/GetSpriteFrameMotion и явные массивы offsets,motions предоставляют эти значения игровым скриптам.

- Абсолютные смещения кадров хранятся в SpriteSheet; используются исходные общие спрайты атласа без отдельной обёртки AtlasSprite для каждого смещения. Перемещения кадров, позиция света и логические опоры остаются независимыми.

- Перенести загрузку спрайтов, фабрики, кеши шаблонов/ошибок и инвалидацию в ResourceManager. Оставить SpriteManager отрисовку; выделить CritterFramesCache и модели превью Mapper. Сохранить независимое воспроизведение, повторные попытки, очистку и скриптовый API.

- Удалены настройки движка `View.GlobalDayColorTime` и `View.GlobalDayColor`: кривые суток принадлежат коду/контенту проекта, вычисленные цвета передаются через `Map.SetDayColors`.

- Перенести в проекты выбор воспроизведения и движения анимаций, позы превью, препятствия для пути, плоскую отрисовку персонажей, исторические игровые сообщения и тематические ресурсы/defaults. Native идентификаторы анимаций непрозрачны; параметры контекста/воспроизведения задаются явно. Android сохраняет значок платформы, если проект не указал свой.

- Перенесены из ResourceManager в скрипты проекта правила имён Fallout, опорных смещений, выбора кадров и склейки. Два специализированных события заменены на OnCritterAnimationSprite и общие операции чтения/создания 2D-спрайтов. Копии источников и кеш handle разделены по атласам.

### Исправлено

- Не отдавать квант планировщику в последнем коротком интервале precise_sleep: другой готовый поток мог задержать возврат на целый квант. Существующие пороги тестов сна сохранены; вытеснение потока ОС всё равно может задержать ожидание.

- WebSocket-регрессия завершения соединения ожидает callback победившего вызова Disconnect перед проверкой счётчика. Конкурирующие вызовы могут завершиться, пока IO-поток ещё сообщает об отключении; тест по-прежнему требует ровно один callback до и после остановки endpoint. Сетевой код не изменён.

- Тест вложенной синхронизации ограничивает время отсутствия прогресса и общую длительность, удерживая криттеров до завершения обоих потоков даже при остановке сервера по таймауту. Медленное продвижение больше не считается взаимоблокировкой; реализация синхронизации движка не менялась.

- Handle спрайта удаляется из активных до остановки ресурса, поэтому исключение Stop не оставляет его действительным. Прямой вызов сохраняет исключение остановки; cleanup резолвера диагностирует его, сохраняя результат резолвера либо исходное исключение.

- Правки свойств в Mapper применяются через нативные setter и post-setter после проверки всех затронутых предметов. Состояние изменений и история отмены остаются у редактируемой карты, если обработчик переключает карты, выгружает карту или удаляет другой затронутый предмет.

- Ключ кеша кадров персонажей теперь хранит полный кортеж модели, состояния и действия со штатным хешером; подстановка анимации не меняет ключ исходного запроса. При повторном входе в разрешение анимации возвращается уже вставленная запись кеша, включая сохранённое отсутствие анимации.

- Область ABI для возврата значений AngelScript сохраняется при исключении нативного вызова; явно освобождаются только принадлежащие вызову результаты-handle.

### Миграция

- Маркер runtime повышен с upstream `0.0.75` до `0.0.76` для переноса игровой политики и API в проект. Клиенты, сервер, metadata и ресурсы пересобираются и устанавливаются согласованным набором; смешанные артефакты должны отклоняться проверкой совместимости. Ниже сохранены миграции upstream 36–57, включая проверку свойств динамических предметов на картах и актуальные контракты файловой системы/сохранения данных.

- База `aafc7fe74bb8fa35e6395e04d8c6d2a66a91831a` (`2026.1.57-dev`), цель `2026.1.58-dev`. Полная [миграция скриптовых анимаций](../how-to/migration/script-owned-sprite-animations.md) описывает обе удалённые сигнатуры событий, замену нативного resolver, оба backend, владение, массивы, смещения, единицы длительности, поиск, сборку/bake и откат. Runtime `0.0.76`, контейнер sprite v2 и Managed ABI 9 прежние. Преобразование сохранений не нужно; смыслы enum остаются игровыми и не меняются.

## 2026.1.57-dev - 2026-10-20

### Документация

- Нормализованы нативные комментарии и проверки документации резервирования JSON/SQLite; описана грамматика пути и объединены заметки ClassExtension.

### Миграция

- База `6c88391e77d519885d54f8894d0781a7d0a14ee6` (`2026.1.56-dev`) → `2026.1.57-dev`. Существующие API, конфигурация, форматы данных/ресурсов и значения не меняются; сетевой маркер `0.0.75`, Managed ABI `9`. Преобразование не требуется. Перегенерируйте и проверьте документацию, пересоберите согласованные нативные метаданные/приложения и перепеките ресурсы. Откат возвращает предыдущие согласованные артефакты.

## 2026.1.56-dev - 2026-10-20

### Добавлено

- `fs::write_file_durable_new` эксклюзивно записывает новый файл с flush descriptor через существующие native path и stream primitives. Существующие имена сохраняются; атомарная публикация через stage остаётся контрактом `fs::write_file`/`fs::replace_file`.
- `DataBase::TryInsert` и типизированный `CompareExchange` действуют внутри одного экземпляра, видят pending-очередь и сериализуются с обычными мутациями, восстановлением snapshot и очисткой очереди. `Game.DbTryInsertRecord` и `Game.DbCompareExchangeRecordString` доступны с целочисленными и строковыми ключами в обоих скриптовых backend.

### Удалено

- Удалена неиспользуемая заготовка `ClassExtensionAttribute`. Она не связывала глобальную функцию с методом класса; в C# используются языковые extension methods, соответствующий тег AngelScript не планируется.

### Исправлено

- Отвергать встроенный NUL на всех границах файловых путей и неверный UTF-8 до native conversion на каждой платформе. Использовать общую проверку UTF-8 code points за один проход вместе с проверкой NUL, сохраняя запрет маркера ошибки U+FFFD и отвергая суррогатные кодировки; проверять также результат native-to-string. Учитывать ошибки I/O conversion и сохранять буквальные обратные слеши POSIX. Согласовать `noexcept` всех файловых операций с результатом, локально обрабатывая ошибки native conversion, создания/чтения собственного потока и итераторов. Неожиданные C++-исключения на внутренних границах STL возвращают результат отказа операции. Преобразования путей, standard-stream interop, чужие stream/visitor могут бросать; partial listing и hash до EOF сохраняются.
- Standalone archive-проба LibreSSL использует lean Windows headers, чтобы макросы WinCrypt не конфликтовали с X509 declarations; проверки AES, TLS, X509 и SRTP сохраняются при включённом и выключенном assembly.
- Поколения активных чтений БД не дают конкурентному читателю скрыть завершённый commit от более раннего чтения и допустить условную мутацию по устаревшему значению.
- JSON/SQLite сохраняют внутренние пробелы в каталоге хранилища, разбирая весь остаток после имени провайдера с удалением внешних пробелов, в том числе при внешних пробелах строки подключения.

### Миграция

- База `8af9a71307196a1937c79389e83036d2face5ceb` (`2026.1.55-dev`); обновление `2026.1.56-dev`. Существующие файловые helpers, обычные методы БД и допустимые строки подключения сохраняют смысл. Создание нового файла показывает имя во время записи и синхронизирует только содержимое; если читателям нужна готовая публикация, используйте приватный stage и атомарную замену. Успех условной операции ставит мутацию в очередь одного владеющего экземпляра; это не durable commit, межпроцессная транзакция или native backend CAS.
- Пересоберите native-потребителей/Baker и выпеките все скриптовые роли для согласования generated API/метаданных и assemblies. Потребители могут явно применять два новых метода; переименование существующих вызовов и автоматическое включение игровой функции не требуются. Для внутренних пробелов пути JSON/SQLite escaping не нужен; снятие буквальных кавычек не входит в грамматику подключения. Токены Memory/Mongo и диагностика отключённых провайдеров прежние.
- Преобразований entity/property, JSON/CBOR/BSON/oplog, snapshot, baked-resource или wire format нет. Ручной runtime marker меняется с `0.0.74` на `0.0.75`; Managed ABI `9` прежний; пересоздайте производные API/compatibility-метаданные и выкатывайте согласованные binaries/resources. Откат использует соответствующие прежние build/resources без преобразования данных. Проверьте native contention/pending/restore barriers, обе привязки, повторное открытие local providers с пробелами, файловые успехи и отказы на каждой заявленной платформе.
- Передавайте в filesystem полные пути без NUL в корректном UTF-8 на каждой платформе. Не-UTF-8 POSIX-имена больше не поддерживаются `fs`. Чистые преобразования теперь отвергают неверный путь через `filesystem_error`; результатные примитивы отказывают без обращения к префиксу. Пересоберите native consumers из-за exception specifications read/write/hash/comparison/listing. Операции с результатом теперь передают стандартные interop errors результатом отказа; чрезмерный размер полного чтения отвергается до выделения буфера. Engine terminate-on-OOM policy прежняя. Исключения visitor и потока вызывающего кода продолжают передаваться; корректные пути, пустые пути и гарантии публикации/durability сохраняются.

- Удалите `[ClassExtension]`; используйте стандартные extension methods C# и пересоберите скрипты с текущими CoreScripts. Компилятор отвергает удалённый атрибут. Немаркированные вспомогательные методы, атрибуты точек входа, биндинги, форматы данных/ресурсов, сетевой формат и ABI `9` не меняются. Преобразование или дополнительное повышение маркера совместимости не требуются. Откат возвращает предыдущие согласованные CoreScripts/сборки.

## 2026.1.55-dev - 2026-10-20

### Изменено

- Mapper и MapBaker отклоняют локальные несинхронизируемые переопределения Common или Client у динамических предметов, включая неизменяемые игровые свойства без `Persistent`. Проверяются серверный и клиентский наборы свойств, в том числе у скрытых предметов. Серверные свойства и контекст размещения разрешены; постоянная геометрия задаётся прототипом. Автоматическое слияние mesh действует только для статических предметов.
- Изменение `NoBlock`, `ShootThru` и `LightThru` пересчитывает все зарегистрированные клетки клиентского контура предмета.
- Автономная регрессионная проба LibreSSL выбирает облегчённые Windows-заголовки до заголовков OpenSSL; проверки OtherName, IP/mask и SRTP сохранены.

### Миграция

- База `d947827d42ab7a8a6c5f0c168cdea5680423ddf9` (`2026.1.54-dev`); результат `2026.1.55-dev`. Сетевая совместимость остаётся `0.0.74`; новых флагов свойств и сетевой раскладки нет.
- Перенесите отличающиеся несинхронизируемые значения Common или Client динамических размещений в прототипы или наследуемые варианты; для необходимых изменений во время игры используйте существующий канал синхронизации. Пересоберите затронутые нативные цели и ресурсы. Явные ноль, false и пустое значение считаются переопределениями. Статические размещения, серверные поля, имена, типы, умолчания и признаки сохранения не меняют смысла. Существующие сохранённые миры требуют штатного проектного разбора обновления контента; миграция исходника карты не является миграцией БД. Откат возвращает согласованные базовые бинарники и авторские ресурсы.

## 2026.1.54-dev - 2026-10-19

### Исправлено

- Сериализовано изменение состояния закрытия WebSocket с I/O-циклом backend. Disconnect и уничтожение обёртки ставят close в очередь, захватывая только слабую ссылку: прямой `close()` из потока движка больше не гоняется с завершением websocketpp. Native-проверка покрывает обрыв peer, повторный disconnect, однократное уведомление и обёртку, пережившую уничтожение listener.
- Восстановлена полная доставка AI-документации после превышения корпусом предела размера. Бюджетом владеет манифест; описание маршрута и тесты репозитория больше не дублируют его текущее значение. Состав документов, детерминированный UTF-8/LF и отказ при переполнении не меняются.
- При ошибке упаковки удаляется ZIP текущей target, включая нехватку места при записи ZIP и последующую ошибку установщика. Ошибка удаления выводится в журнал, не подменяя исходное исключение упаковки; поведение общего архива для строк только с `SingleZip` не меняется.
- В X509- и SRTP-парсерах встроенного LibreSSL сохраняется const у результатов поиска в строке. Парсер IP-ограничений использует отдельный изменяемый указатель для собственной копии. Устранены предупреждения текущих host headers без приведений, подавления диагностики и изменений crypto/API; нативные пробы проверяют OtherName, IP/mask, SRTP, AES и TLS с ASM и без него.

### Миграция

- База `d74075954cbf3742f0f717ff2b23ff309aa735a4` (`2026.1.53-dev`); обновление `2026.1.54-dev`. Перегенерируйте затронутые API-модели и справочники через `python BuildTools/docs_api.py --write`, `python BuildTools/docs_reference.py --write` и `python BuildTools/docs_public_api.py --write`, затем запустите `python BuildTools/docs_prepare.py`, проверьте через `python BuildTools/docs_validate.py`, затем соберите сайт через `python BuildTools/docs_site_build.py`. Бюджет доставки берётся из `ai_delivery.full_context.max_bytes` в `Docs/documentation-manifest.json`. `BuildTools/tests/test_docs_ai_delivery.py` сохраняет независимые проверки переполнения и детерминизма байтов; усекать документы или отключать ограничение нельзя. Файлы доставки остаются игнорируемыми результатами сборки и не требуют дополнительного коммита.
- Центральный маркер сетевой совместимости повышается с `0.0.73` до `0.0.74` для исправления WebSocket lifecycle. Перегенерируйте метаданные, пересоберите согласованные нативные клиент/сервер, Baker и тесты и перевыпеките scripts/resources; развёртывайте этот согласованный набор вместе. Проверка совместимости должна отклонять смешанные старые/новые артефакты. Нативные/script API, конфигурация, сохранения, схема ресурсов и Managed ABI `9` сохраняют прежний смысл; конверсия сохранений не нужна. Python-правка упаковки действует при следующем запуске; повторяйте его после устранения причины ошибки хранилища или установщика. Откат возвращает весь прежний согласованный набор артефактов, политику доставки и сохранение ZIP после ошибки без конверсии данных.


## 2026.1.53-dev - 2026-10-19

### Исправлено

- Сохраняются постоянные деревья custom entities при штатной остановке сервера. Runtime teardown освобождает внутренние ссылки singleton и зарегистрированных держателей до сброса родителей и владения реестра; обычное удаление custom entity не вызывается, сохранённые ID держателей не изменяются.

### Документация

- Уточнены компоненты свойств Critter, Location и других владельцев: bool-маркеры, поля с точкой, отключение наследования, Managed Has и миграция сохраняемых имён.

### Миграция

- База `2860bb2755621976d199883e254d66808a659ec1` (`2026.1.52-dev`) → рабочая правка `2026.1.53-dev`. Затронут путь `ServerEngine::Shutdown` → `EntityManager::DestroyAllEntities`, общий для скриптовых backend и провайдеров БД. Обычный игровой `DestroyCustomEntity` по-прежнему удаляет явно уничтоженную сущность и её детей.
- Callable API, настройки, свойства, идентичности, формат хранения, маркер сетевой совместимости (`0.0.73`) и Managed ABI (`9`) прежние; преобразование проектного кода или данных не требуется. Постоянные ID держателей и документы детей должны переживать остановку процесса. После смены версии/ревизии переконфигурируйте и пересоберите затронутые native-роли сервера/тестов, обновите метаданные и согласованно перезапеките ресурсы.
- Ранее удалённые документы нельзя восстановить по оставшимся вторичным индексам. Если данные уже потеряны, восстановите проверенную резервную копию по процедуре владеющего проекта; не удаляйте индексы, чтобы скрыть отсутствующие сущности. Откат требует согласованных бинарников/ресурсов и проверенной копии; предыдущая сборка сохраняет дефект удаления при остановке.
- Владелец приёмки: `ServerShutdownPreservesPersistentCustomEntityTreesAcrossRestarts` в `Source/Tests/Test_ServerEngine.cpp`. Он должен сохранять точные ID, дерево держателей и контрольные значения через две штатные перезагрузки на реальном JSON-хранилище, включая custom child постоянного NPC. Подключающие проекты также проверяют используемый backend и вход аккаунта на изолированной базе.

## 2026.1.52-dev - 2026-10-18

### Добавлено

- Серверное readonly-свойство `Critter.MapTransfersLocked` доступно в обоих скриптовых backend. Оно читает существующий native-счётчик вложенных блокировок под покрытием криттера, позволяя отложить перенос до вызова native-защиты. Хранимого свойства или новой блокировки нет; native-защита сохраняет окончательное решение.

### Миграция

- База `219fbd7568f2388f4a3b47e5a22fb38b8e259a0d` (`2026.1.51-dev`); обновление `2026.1.52-dev`. Пересоберите нативных потребителей и заново выпеките скрипты/ресурсы вместе для регенерации метаданных и Managed-привязок методов. Существующие скриптовые вызовы и значения входов сохраняют смысл; сохранённые данные, форматы ресурсов, версия миграции сети `0.0.73` и Managed ABI `9` не изменены. Конверсия сохранённых данных не требуется. Новый экспорт изменяет генерируемые отпечатки клиент/серверной совместимости и Managed-манифеста методов при неизменных версиях их схем. Пересобирайте и развёртывайте согласованные серверные и клиентские бинарники с заново выпеченными скриптами; не смешивайте артефакты базы и обновления. Rollback возвращает согласованные артефакты базы без конверсии данных.
- Читайте свойство под покрытием живого криттера непосредственно перед переносом, без yield или освобождения покрытия между проверкой и вызовом. Истинное значение временно: перед ожиданием освободите покрытие, после его повторного получения заново проверьте операцию. Getter не резервирует будущий перенос. Проверьте вложенные блокировки через `EntityManagerCppApi/MapTransfersLockedExportObservesNestedLocks` и продолжение переноса в embedding-проекте.
- Увеличить проверяемую ёмкость полного контекста документации на 16 КиБ, до 2 342 912 байт, чтобы сохранить полные накопленные примечания миграции. При превышении лимита генератор по-прежнему завершается ошибкой; эта правка ёмкости не усекает и не исключает документы. Runtime и сохранённые данные не затронуты.


## 2026.1.51-dev - 2026-10-18

### Исправлено

- Документы постоянных NPC и их инвентаря сохраняются при выгрузке криттера и очистке после ошибки восстановления. Явное уничтожение NPC по-прежнему удаляет его документы; принадлежность персонажа игроку больше не определяет удаление документа при снятии регистрации.
- Нативные регрессии проверяют выгрузку/загрузку постоянного NPC, принадлежность предметов инвентаря, окончательное уничтожение и восстановление после отсутствующего документа предмета.

### Миграция

- База `1f2f8e4e55b51899ba07ad83f9e05287d365a78f` (`2026.1.50-dev`); обновление `2026.1.51-dev`. Внутренняя нативная декларация в `Source/Server/EntityManager.h` меняется с `UnregisterCritter(ptr<Critter> cr)` на `UnregisterCritter(ptr<Critter> cr, bool delete_from_db)`. Найдите собственные нативные вызовы через `rg -n 'UnregisterCritter\(' Source <native-extension-directory>`: замените `UnregisterCritter(cr)` на `UnregisterCritter(cr, false)` для выгрузки/очистки после ошибки загрузки либо на `UnregisterCritter(cr, true)` только для окончательного уничтожения NPC. Прежний вызов с одним аргументом не компилируется; аргумента по умолчанию и совместимой перегрузки нет. Сохраните ограничение уничтожения только NPC и порядок очистки инвентаря. Смысл script API и незатронутых нативных вызовов прежний.
- Повторите конфигурацию и сборку нативного сервера и тестов; обновите метаданные ревизии обычным согласованным процессом Baker/ресурсов. Запустите `ServerUnloadLoadKeepsPersistentNpcAndItemRecordsUntilDestroy` и `ServerFailedNpcLoadKeepsRecoverableRecords`, проверяя зафиксированные документы криттера/предметов до выгрузки, после неё, после загрузки и после окончательного уничтожения. NPC уже должен быть явно постоянным; следование за игроком не переводит временную сущность в постоянную. Свойства, конфигурация, авторский контент, формат БД, схема ресурсов, Managed ABI `9` и runtime compatibility `0.0.73` не меняются. Прежние ID, принадлежность предметов и смысл временных сущностей сохраняются; конверсия сохранений не требуется, ранее удалённые документы исправление не восстанавливает.
- Развёртывайте согласованные пересобранные артефакты. Откат возвращает прежние бинарники/ресурсы без конверсии данных и возвращает дефект удаления документов NPC. Прежняя runtime-приёмка не подтверждает более новую базу Engine; этот локальный перенос истории не означает новую сборку, игровую квалификацию или публикацию.

## 2026.1.50-dev - 2026-10-18

### Исправлено

- ACM-потоки с нулевым заявленным числом сэмплов отклоняются до декодирования или записи выпеченного результата. Пути эффектов и музыки сохраняют ошибку с именем файла; регрессии загрузчика и Baker проверяют весь пакет и выбранный файл без создания результата для отвергнутого источника.

### Миграция

- База `370b268aa01099e731a2d93a8ae65222eb06c816` (`2026.1.49-dev`); обновление `2026.1.50-dev`. Пересоберите Baker с поддержкой ACM и нативные тесты, выполните `AudioBaker` и `AudioBakerAcm`; исправьте источник, отклонённый с `ACM stream declares no samples`, и повторно запеките затронутый ACM. У корректных непустых потоков сохраняются смысл сэмплов, частоты, выбора каналов по пути и дополнения усечённого тела нулевыми битами. Миграция скриптов, настроек, прототипов, сохранённых данных и схемы ресурсов не нужна. Сетевая совместимость `0.0.73`, Managed ABI `9` и границы updater не меняются; новых ограничений смешанных версий и порядка выкатки нет. Откат возвращает соответствующие прежние бинарники/ресурсы без преобразования данных и восстанавливает принятие некорректного пустого потока. Эти инструкции не утверждают, что нативная/runtime-приёмка уже выполнена.

## 2026.1.49-dev - 2026-10-17

### Исправлено

- Windows console Ctrl+C и Ctrl+Break после инициализации frontend запрашивают обычный выход приложения. Handler только устанавливает общий для процесса атомарный флаг; закрытие консоли, выход из системы, остановка ОС и принудительное завершение сохраняют прежнее поведение.
- Закреплён существующий read-only контракт startup `Common.UserWritablePath`: непустое присваивание из config отклоняется до подстановок и append-разбора, а пустое сгенерированное присваивание не сбрасывает разрешённый root.

### Миграция

- База `c7a19d2c833c3b16c741fb02cf170c14e5c251c5` (`2026.1.48-dev`); обновление `2026.1.49-dev`. Найдите авторские входы командой `rg -n 'Common\.UserWritablePath\s*=' --glob '*.fomain*' --glob '*.cfg'`. Удалите каждое непустое присваивание из main/sub-configs, записей local-config cache и исходников упакованного internal config; передавайте `--Common.UserWritablePath <path>` при запуске процесса. Непустое присваивание теперь вызывает `SettingsException: Writable root is resolved before settings` при runtime или baking. Просматривайте local cache через владеющий им инструмент конфигурации; непрозрачный cache-файл не является текстовым config. Пустые сгенерированные присваивания остаются допустимыми no-op. Приоритет CLI, `*`, выбор через installer marker и portable-поведение с пустым root не меняются.
- Пересоберите нативные приложения и Baker, затем выполните обычную выпечку для обновления метаданных ревизии и проверки упакованных configs. Проверьте разрешение CLI, пустые значения config, отказ main/sub/local-присваиваний и обычный shutdown после обоих console events в отдельном дочернем процессе/консоли. Windows service control и POSIX signals прежние; GUI-приложение без консоли использует обычное действие выхода. Изменений script API, persisted data, map/resource schema, network compatibility marker, runtime `0.0.73` и Managed ABI `9` не требуется. Откат — согласованные binaries/resources без преобразования сохранений.
- Обработка Windows console Ctrl+C и Ctrl+Break устанавливается безусловно после инициализации frontend. Handler только устанавливает флаг выхода; каждое приложение выбирает безопасные точки выхода, обслуживая `IsQuitRequested()`. Собственные native-циклы, которым нужен кооперативный ранний выход, должны опрашивать `IsQuitRequested()`. Batch-инструменты и тесты, не наблюдающие выход, могут завершить текущую работу (без гарантии немедленной отмены). POSIX signal setup и Windows service control не меняются. Subprocess-матрица проверяет оба Windows events для application-loop quit и deferred observation.

## 2026.1.48-dev - 2026-10-17

### Исправлено

- Первая альфа-маска 3D-спрайта подготавливается при обновлении спрайта до первого наведения или клика. Picking только читает готовую маску и запрашивает обновление; render update запускает последующие копии по запросу не чаще раза в 100 мс и каждый кадр опрашивает готовность незавершённого чтения. Это предотвращает выбор фонового предмета при холодной первой маске и поддерживает актуальность силуэта под курсором без копирования каждый кадр.
- Сгенерированная запись версии миграции API и справочники согласованы с опубликованным исходником `2026.1.47-dev`: `Source/Common/Common.h` уже объявляет `Version 0 0 73`, а производная модель ещё содержала `72`. Исправление документации не вводит дополнительного изменения совместимости runtime.

### Миграция

- База `617a0d6f1af16a6bcf3da951e5299ddf31c26158` (`2026.1.47-dev`); обновление `2026.1.48-dev`. Пересоберите нативных потребителей клиента/Mapper и тесты; выполните обычную выпечку проекта для обновления метаданных ревизии. Миграция скриптов, настроек, прототипов, выпеченных форматов и сохранённых данных не нужна: точный выбор по альфе и смысл всех прежних входных значений сохраняются. Сетевая совместимость `0.0.73` и Managed ABI `9` не меняются; новых ограничений смешанных версий и порядка выкатки нет. Откат возвращает базовые нативные бинарники без преобразования данных.
- Проверьте `ModelSpritePreparesItsHitMaskDuringRenderUpdate`, `ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels`, проверки повторов/перерисовок и первые клики с предварительным наведением и без него в отрисованном клиенте. Ограничьте срок кэша сущности под курсором встраивающей игры, чтобы найденный фоновый предмет не скрывал уже готовую маску. Появление окна взаимодействия проверяйте отдельно от отправки команды. Picking не добавляет выбор по прямоугольнику и ожидание GPU; асинхронный опрос готовности не зависит от интервала копирования 100 мс.

## 2026.1.47-dev - 2026-10-17

### Исправлено

- Измерение `ParseLargeConfig` вынесено из функционального `ConfigFile` в явно выбираемый кейс `ConfigFilePerformance` (`[!benchmark][config]`) по соглашению скрытых измерений `TextureAtlasLayoutPerformance` и `PropertiesPerformance`. Обычный функциональный запуск больше не повторяет его на каждом из 29 путей `SECTION`; `ConfigFilePerformance` сохраняет прежнее измерение `ParseLargeConfig` на входе `128x12`. Ускорение всего CI не измерялось и не заявляется.
- Незавершённый запрос `clear` для `work_thread` подтверждается worker'ом до осмотра очереди, dispatch или wait. Очередь jobs очищается, и `clear()` возвращается при любой форме очереди, включая пустую и содержащую только future-dated jobs, и через pause/resume; запрос, попавший вокруг раннего уведомления о подтверждении, больше не оставляет `clear()` спящим на done signal worker'а.

### Миграция

- База `d498fcf07d1425cf31e71b060fe8aeae87aeb37d` (`2026.1.46-dev`); следующее обновление `2026.1.47-dev`. Пересоберите тестовый исполняемый файл; функциональный фильтр `ConfigFile` по-прежнему выполняет те же 136 проверок. Для измерения производительности выбирайте `ConfigFilePerformance` или явный тег benchmark вместо непреднамеренного запуска измерений в `ConfigFile`. Поведение парсера, API, настройки, скрипты, контент, сохранения, сеть, система обновления, схема ресурсов, Managed ABI `9` и runtime `0.0.73` не изменены; только для этого исправления расписания тестов миграция игры/данных и повторная выпечка не требуются. Откат восстанавливает прежнюю раскладку тестов без преобразования данных. Черновик не означает публикацию.
- Пересоберите Essentials и нативных потребителей и тесты, которые его линкуют, включая focused-набор `WorkThread` с новой регрессией живости подтверждения `clear`. API, настройки, скрипты, контент, сохранения, сеть, система обновления, схема ресурсов, Managed ABI `9` и runtime `0.0.73` не изменены; конверсия данных и миграция формата ресурсов не требуются. Embedding-проекты выполняют обычное обновление revision-metadata и квалификацию bake для этой ревизии Engine: авторский контент не меняется, поэтому квалификация остаётся обычным проверочным шагом, а не миграцией формата. Rollback восстанавливает согласованные предыдущие артефакты без конверсии данных и возвращает дефект подтверждения `clear`. Черновик не означает публикацию или квалификацию выпуска.

## 2026.1.46-dev - 2026-10-17

### Исправлено

- Вложенный доступ к настройкам Managed и AngelScript использует общий разбор канонических путей. Полные runtime-ключи сохраняются; built-in настройки остаются read-only, Managed properties — get-only, а custom настройки AngelScript сохраняют setters.
- Пути групп AngelScript с подчёркиваниями различаются; конфликты property/group отклоняются до использования скриптом. Общий парсер отвергает пустые сегменты; Managed дополнительно проверяет коллизии экранированных C#-имён.
- Пути environment `FO_DOTNET_DIR` нормализуются только на Windows, сохраняя символы POSIX-пути и производные каталоги runtime, payload и stamp.
- Стадия полной записи строится от нативного родителя файлового пути, сохраняя буквальные ведущие пробелы, POSIX backslash и платформенное толкование пути. Обрезание пробелов и нормализация ресурсных разделителей больше не меняют дисковые имена.
- После успешной публикации cleanup освобождает владение именем стадии: завершившийся писатель не удаляет файл следующего писателя, занявшего то же имя.
- Добавлены проверки буквальных путей, отказа readonly cache/bootstrap, CRT readers без delete sharing и безопасности загруженных библиотек. Уточнена граница Windows: успешная замена атомарна, но открытый поток или образ может отклонить публикацию без изменения назначения.

### Миграция

- `a627da59d2b408e4b618b125bcd7766879c03d41` (`2026.1.45-dev`) → `2026.1.46-dev`: `Domain.Name` сохраняет `Settings.Domain.Name`; `Android.GradleDependency.Sample` теперь порождает вложенный доступ Managed; AngelScript сохраняет вложенный доступ с однозначными типами групп. `SettingsPath.A_B.Value` и `SettingsPath.A.B.Value` различаются. Пустые сегменты дают `Setting path` (Managed baker оборачивает её в `Managed setting`); исправьте авторский ключ. Конфликты namespace/property после экранирования C# также дают `Managed setting`. Смысл прежних корректных группированных путей сохраняется; AngelScript по-прежнему принимает корректные негруппированные custom настройки. Одинаковые канонические ключи Managed дедуплицируются.
- Внутренние типы AngelScript `GlobalSettingsGroup_*` теперь обрамляют сегменты их длинами. Замените явные сгенерированные типы прямым доступом: `GlobalSettingsGroup_Android_GradleDependency group = Settings.Android.GradleDependency; string value = group.Sample;` заменяется на `string value = Settings.Android.GradleDependency.Sample;`. Старые явные имена типов дают ошибку компиляции; алиасов нет. Перед пересборкой найдите `GlobalSettingsGroup_` в авторских скриптах.
- Повторите configure; пересоберите native-компоненты и Baker; регенерируйте и скомпилируйте Server/Client/Mapper, включая весь bytecode AngelScript; выполните полный, затем инкрементальный bake. Разворачивайте согласованные sources/assemblies/bytecode/resources; rollback восстанавливает предыдущий комплект. Переименование конфигурации и конверсия сохранений не нужны. Сигнатуры листовых свойств скриптов, ID, смысл значений конфигурации, save/wire форматы, Managed ABI `9` и runtime `0.0.73` сохраняются. См. [конфигурацию и источники данных](settings/configuration-and-data-sources.md).
- Native-сигнатуры строковой/байтовой `fs::write_file` и `fs::replace_file` сохраняются; переименование вызывающего кода, backend или роли не требуется. Прежнее написание пути сохраняет нативный смысл. Корректный относительный `" dir/data.bin"` записывается именно в этот каталог; POSIX `"/tmp/back\\slash/data.bin"` сохраняет буквальный backslash вместо разделителя.
- Повторите configure/сборку native-ролей и Baker, затем регенерацию и выпечку всех затронутых сторон с согласованной Engine-ревизией. Проверьте `DiskFileSystem`, `DiskFilePrimitives`, `CacheStorage`, `ClientRuntimeBootstrap*`, `NullRenderer`, включённый scripting backend и интеграционные bake/runtime. Windows-only тесты не квалифицируют POSIX-исполнение.
- `false` по-прежнему означает, что новый файл не опубликован: сохраняйте прежнее значение/selector, при необходимости закрывайте блокирующих читателей либо используйте delete-sharing `fs::disk_read_file`. Замена native loaded DLL images и CRT streams не обещается на любой Windows/файловой системе. Не добавляйте delete-then-rename или откат, который сам может отказать.
- Конверсия settings, properties, prototypes, saves, network, updater и resource schema не нужна; runtime `0.0.73`, Managed ABI `9`, сохраняемые значения и порядок успешного bake прежние. Атомарная видимость не обещает directory durability при отключении питания. Rollback возвращает согласованные бинарники/ресурсы 45-dev без конверсии сохранений и возвращает её отказ на буквальных путях. См. [Essentials](native/essentials.md#файловая-система-сжатие-сокеты-и-рабочие-потоки) и [baking](../explanation/content-pipeline/baking.md).

## 2026.1.45-dev - 2026-10-16

### Исправлено

- Генератор регистрации Managed C# callbacks свойств приведён к объявленному C++-профилю форматирования. Имена callbacks и байты генерируемого C# сохраняются.
- Null renderer допускает начало scissor за пределами render target, согласуя обрезку частично скрытых панелей GUI с GPU backend. Отрицательные размеры scissor и выход за границы текстуры при чтении/записи остаются ошибками.

- Из комментариев Windows-замены файлов убраны завершающие точки по правилам авторского текста; нативное поведение прежнее.

### Миграция

- База `5cc571ef888291d132de3fdab30ac0914a10ef48` (`2026.1.44-dev`); следующее обновление `2026.1.45-dev`. Конверсия API, настроек, скриптов, авторского контента, сохранений, runtime `0.0.73` и Managed ABI `9` не требуется.
- Переконфигурируйте и пересоберите инструменты и headless-приложения для новой версии Engine и исправления Null scissor; проверьте формат, существующую регрессию имён callbacks и `NullRenderer`. Откат использует согласованные артефакты 44-dev без преобразования сохранений и возвращает более строгую проверку начала scissor в Null. Черновик не означает публикацию или платформенную приёмку.

## 2026.1.44-dev - 2026-10-16

### Исправлено

- `fs::write_file` стал единственным атомарным helper полной записи строк и byte spans, включая NUL и пустой ввод. Эксклюзивный соседний временный файл, flush и атомарная замена сохраняют прежнее назначение при ошибке и поддерживают открытые readers/mapped DLLs. `disk_write_mode::create_new` отвергает существующий путь; алиаса `write_file_atomic` нет.
- Общий helper используется для кэша, managed staging, маркеров клиентской сессии/bootstrap, результатов/отчётов/отпечатков Baker, зависимостей частиц, JSON-записей и SQLite restore scratch. Ошибка публикации сохраняет кэш; явное удаление — `RemoveEntry`. Windows rename names завершаются NUL, а отдельная path probe не зависит от линковки Engine.
- Согласованы сводные решения по контрактам без удаления прежних записей аудита. Полные руководства и миграции сохранены в проверенном AI-пакете 2 MiB + 224 KiB; manifest, EN/RU-руководства и policy-тесты используют один предел. Обязательные начальные маршруты, состав и отказ при превышении не изменены.

### Миграция

- База: `1d88ee229d2d5208dd6c4c86814e032598a06e4c` (`2026.1.43-dev`). Это единое неопубликованное обновление объединяет локальные исправления атомарной записи и документацию; перед адаптацией примените опубликованные миграции до 43 включительно. Промежуточные локальные версии не являются этапами выпуска.
- Native-сигнатуры `fs::write_file(path, string_view)` и byte-span сохранены; запись теперь заменяет готовый файл целиком вместо обрезания назначения. Проверьте права родителя, symlinks, hard links и метаданные назначения. Для streaming/in-place с сохранением идентичности используйте `fs::disk_write_file`; проверяйте write и flush. WinApi/Posix `open_new_write_file` добавляет необязательный `exclusive=false`, сохраняя вызовы с двумя аргументами. Экспериментальные локальные вызовы `write_file_atomic` замените на `write_file`; второго helper и совместимого алиаса нет.
- Повторите configure/сборку Essentials, Common, Client, Server, Tools и Managed; перегенерируйте bindings, references, EN/RU, site/routes и AI, затем запеките ресурсы новым Baker. Проверьте filesystem/cache/database/selector/baking tests, публикацию с открытыми assembly readers и сохранение назначения при ошибке. `SetDataChecked == false` означает, что новое значение не зафиксировано; `SetString` журналирует ошибки. Для отката сохраняйте прежний полный пакет.
- Относительно опубликованной версии 43 нет преобразования managed callers, settings, prototypes, persisted properties, saves, network, updater или resource schema. Смысл JSON keys/content, selector validation, порядка successful markers и unchanged timestamps сохранён. Совместимость остаётся `0.0.73`, managed ABI identity — `9`, sprite container — v2. Атомарная видимость не обещает directory durability при потере питания. См. [Essentials](native/essentials.md#файловая-система-сжатие-сокеты-и-рабочие-потоки).

## 2026.1.43-dev - 2026-10-15

### Исправлено

- При отказе направления в согласовании активной/завершённой остановки отправляется авторитетный `CritterDir`; позиции прежние.

### Миграция

- `54f4e6393c60aad893dbd60b596a9b7c8088ba0c` (`2026.1.42-dev`) → `2026.1.43-dev`; совместимость `0.0.72` → `0.0.73`. Пересоберите baker/сервер/клиентов/Mapper; обновите метаданные, запеките и выложите серверные/клиентские ресурсы вместе. Формат и смысл пакетов/API, Managed ABI 9, позиции/направления и сохранения прежние; конверсия не нужна. Откат возвращает согласованные исходные binaries/ресурсы.

## 2026.1.42-dev - 2026-10-15

### Исправлено

- Серверный поиск пути с gag-проверкой отклоняет статические блокировки, в том числе когда на том же гексе стоит динамический gag. Удаление статики в экземпляре карты учитывается; разрешённые маршруты через динамические gag сохраняются.
- Проверка равной экранной строки исправлена для hex- и square-геометрии.

### Изменено

- Resize разреженной двумерной сетки обходит сохранённые ячейки вместо площади старой и новой карты; сохраняет значения пересечения и удаляет вышедшие за границы ячейки.

### Миграция

- База `eedcaa955ff4be79e43384766f7a47cbda0788d1` (`2026.1.41-dev`); обновление `2026.1.42-dev`. Пересоберите нативные потребители и выполните обычную выпечку для обновления метаданных ревизии. Исходники карт, запечённые форматы, скриптовые сигнатуры, конфигурация, сохранённые данные, runtime `0.0.72` и Managed ABI `9` прежние; преобразование данных не требуется.
- Смысл статической блокировки сохраняется: gag-предикат может разрешить динамический gag, но не обходит целую статическую преграду. Уберите обходные решения, опирающиеся на ошибочно разрешённые пути через стены; при фактическом удалении статического предмета используйте удаление в экземпляре карты. Проверьте заблокированную точную цель, массовую достижимость, динамические gag и переход после удаления. Откат возвращает согласованные бинарники/ресурсы базы без преобразования сохранений.

## 2026.1.41-dev - 2026-10-15

### Исправлено

- Исправлены ссылки/границы SPARK, C#-стиль/EOF, локальные типы, DB sort/POSIX startup; описан перенос lock.

### Миграция

- `c727e6f549fe54095e21dad4c272b99761083e0f` (40-dev) → 41-dev. API/конфигурация/данные, ABI 9, runtime 0.0.72 прежние. Пересоберите роли/runtime cache, перезапеките SPARK, обновите docs. Проверьте эти исправления и порядок эффектов. Откат: согласованные бинарники/docs/пакеты базы.

## 2026.1.40-dev - 2026-10-14

### Изменено

- Подходящие языковые пакеты добавляются до одной стабильной сортировки; ёмкость растёт геометрически, бинарные размеры ограничены. Сортировка выполняется только при успехе; отказ сохраняет исходное исключение и может оставить неотсортированные записи. Успешный повтор восстанавливает порядок.
- Нативный `TextPack::LoadFromBinaryData` и его helper добавления принимают `const_span<uint8_t>`; декодированные строки владеют своей памятью.
- Текстовые пакеты явно сортируются после успешной загрузки; единственный путь завершения не требует scope guard.
- Деструктор `scope_success` стал условно `noexcept`: исключение callback передаётся вызывающему коду при успешном выходе; при раскрутке стека callback пропускается.
- Исправлены документация и комментарии экспортов: безындексный `GetText` уже выбирает случайный вариант с равными вероятностями; выбор по индексу сохраняет порядок загрузки.
- Разделители Windows-пути из переменной окружения `FO_DOTNET_DIR` нормализуются перед обработкой CMake; приоритет кэша сохраняется. Проверки каталога сравнивают пути, а codegen fixtures подключают действующие определения helpers.

### Миграция

- База `92ee4cb67d66e586c026e181e576b830deb7112a` (`2026.1.39-dev`); обновление `2026.1.40-dev`. Из-за общего заголовка пересоберите все нативные потребители и Baker, обновите метаданные и выпеките ресурсы. Преобразование скриптов, конфигурации, контента или сохранений не нужно; раскладка текста, языковой фильтр, подстановка коллекции и порядок дублей прежние.
- Неверные размеры вызывают `DataReadingException` до выделения памяти; отказ загрузки не сортирует и не откатывает, чтение неотсортированного пакета отклоняется. Проверьте исключение/раскрутку/return guard, пакетную эквивалентность, повтор и настроенные языки. Совместимость `0.0.72`, Managed ABI 9 и схемы прежние; откат не требует преобразования сохранений.
- Перекомпилируйте нативные вызовы `TextPack::LoadFromBinaryData`; аргументы-векторы преобразуются неявно. Обновите явно типизированные указатели на метод под сигнатуру со span. Закодированные байты и скриптовые API прежние.

## 2026.1.39-dev - 2026-10-14

### Исправлено

- Отбор клиентских предметов карты учитывает переопределения `Static` и `Hidden` размещения. Нативная регрессия обоих направлений проверяет точные ID предметов.
- Полный корпус документации сохранён с проверенной прибавкой лимита на 32 KiB; состав документов и отказ при превышении сохранены.

### Миграция

- База: `48c437b01e85858e7c702c4be834dd647cd180cb` (`2026.1.38-dev`); следующая версия — `2026.1.39-dev`. Пересоберите Baker, заново запеките все карты и распространяйте согласованные серверные и клиентские пары. Сохранённые карты загрузят обновлённую статику. Конверсия API, конфигурации, бинарных/сетевых схем, managed ABI и сохранений не нужна; авторский смысл свойств размещения сохраняется. Откат возвращает прежние Baker/карты без конверсии сохранений.

## 2026.1.38-dev - 2026-10-14

### Исправлено

- Callbacks Managed C# регистрируют канонические имена компонентов (`Weapon.UseMode`), сохраняя обычные подчёркивания во всех перегрузках getter и setter.

### Миграция

- `4c594d1bef` (`2026.1.37-dev`) → `2026.1.38-dev`: пересоберите Baker; перевыпеките server/client/Mapper. Сигнатуры, IDs, сохранения, сетевые форматы, ABI `9` и runtime `0.0.72` неизменны. Выкатывайте согласованные сгенерированные исходники/сборки; откат возвращает прежний Baker/сборки. Миграция исходников/сохранений не нужна.

## 2026.1.37-dev - 2026-10-14

### Изменено

- Все исходники тестов зарегистрированы безусловно, а guards бэкендов находятся внутри translation units. Native-проверки движка, сущностей, карт, сети и rendering доступны обоим бэкендам; проверки AS-привязок выделены в `Test_AngelScript*` с общими header-фикстурами.
- Добавлены проверки настоящего ManagedScriptBaker/runtime bridge для server, client и Mapper: инициализация, события, передача аргументов и результатов, исключения и изоляция одновременно работающих серверов.

### Исправлено

- Managed-точки входа native-вызовов с `Dictionary<K,V>` регистрируются через существующий dictionary bridge вместо пропуска их сигнатур как неподдерживаемых; результаты callback-словарей копируются через accessor вызывающего, а managed-объекты удерживаются GC roots во время преобразования.
- Тест ASIO accept callback захватывает отчёт отдельного потока обработки исключения и ожидает его до восстановления глобального состояния тестов; намеренная диагностика больше не попадает в журнал следующих проверок логирования.
- CMake отслеживает packed/loose Git refs только файловыми зависимостями.
- Сторона EntityHolder фильтруется до проверки держателя; заглушки общего держателя сохраняются.
- Persistent-потомки Game и их постоянные потомки сохраняются; обычные остаются временными.

### Миграция

- База: `91d8bf21ac89e5342db17aab8e25332e049e900e` (`2026.1.36-dev`); следующая версия — `2026.1.37-dev`. Повторите конфигурацию сборки тестов после разделения исходников. В инструментах с путями к тестам используйте имена `Test_AngelScript*`, а в точечных фильтрах Catch2 — имена разделённых AS-cases с этим префиксом. Managed runtime tests требуют .NET SDK для настроенного target framework и комплект managed runtime. Пересоберите все включённые роли и проверьте оба бэкенда; обновите метаданные, справочники и маркеры запекания согласованными бинарниками. Конверсия игровых правил, script API, конфигурации, сохранений и сети не нужна: существующие dictionary-сигнатуры теперь используют свой прежний bridge. Managed ABI `9`, runtime `0.0.72`, спрайты v2, схемы ресурсов и сети сохраняют идентичность. Развёртывайте согласованные бинарники и runtime payload вместе; откат возвращает предыдущие согласованные бинарники без конверсии сохранений.
- Пересоберите сервер/baker и запеките метаданные. Согласуйте исторические ID потомков, которые не были сохранены. Декларации, формат документов и протокол не меняются.

## 2026.1.36-dev - 2026-10-13

### Исправлено

- В проверке аудио названы `Test_AudioBaker`, `Test_AudioBakerAcm` и `Test_AudioManager`; ACM требует `FO_AUDIO_ACM`.
- Двуязычный ADR согласован с датированным измерением AI delivery; документы включены целиком, лимит байтов сохранён.
- Шесть диаграмм переведены на LF без видимых изменений; четыре датированные записи проверки сохранены как исторические доказательства.

### Миграция

- `cd5c1168f8f4bdab63a2909ceacb049ba87e070a` (`2026.1.35-dev`) → `2026.1.36-dev`: только документация, генераторы и тесты. Конверсия API, скриптов, конфигурации, ресурсов, хранимых данных и БД не нужна. Смысл аудио, ABI `9`, runtime `0.0.72`, спрайты v2, схемы updater и сети прежние.
- Запустите `docs_audio.py --write`, `docs_diagrams.py --write`, затем `docs_prepare.py` из `BuildTools/`. Проверьте тесты документации аудио, диаграммы, хеши EN/RU, версию, site/routes и полный AI delivery. Метаданные кода, сборки и пакетов должны совпадать; принудительная перепечка не нужна. Native audio и слышимые проверки платформ выполняются отдельно. Откат возвращает документацию, генераторы и метаданные базы; сохранения не меняются.

## 2026.1.35-dev - 2026-10-12

### Исправлено

- Исправлены пустой return теста ImageBaker для GCC и nullable-формат; runtime прежний.
- API-проверки сохраняют равенство исходникам и явную классификацию: 2573 символа, 2572 experimental, один internal.
- Сокращены метки URL AI-пакета; полные документы, ссылки, состав и прежний лимит размера сохранены.

### Миграция

- База: `d5bef2f554019e4c6c45366a1f422c11e9229878` (`2026.1.34-dev`); далее `2026.1.35-dev`. Сохраните прежнее принятие владения, ACM и Arcanum. API, конфигурация, данные, sprite v2, ABI `9` и runtime `0.0.72` прежние.
- Пересоберите и запеките все роли; выполните format/API/native-тесты и `python BuildTools/docs_prepare.py` для ссылок, EN/RU, сайта и AI. Откат использует согласованные код, тесты и metadata базы 34; конверсии игры нет.

## 2026.1.34-dev - 2026-10-12

### Исправлено

- Первый загруженный sprite sheet независим от cached prototype. Усечение сокращает оба массива кадров; копирование ограничено размером назначения и задаёт размер/привязку нулевого кадра/направления.

### Миграция

- База `5170fa03ccdcc8efb6a592f9aba3baebfd544cb6` (`2026.1.33-dev`); новая версия `2026.1.34-dev`. Пересоберите native clients/Mapper и перезапустите. Конверсия scripts/config/content или БД не нужна: first/last selection, directional deltas, state/action tags и atlas sharing сохраняют смысл.
- Независимое проигрывание теперь соблюдается с первой загрузки. Усечение не сокращает последующие загрузки; LastFrame по-прежнему суммирует обе оси. Проверьте повторные загрузки, усечённые копии и видимые animation/directions/stop-start.
- Runtime `0.0.72`, Managed ABI 9 и sprite container v2 прежние. Запечённые изображения пригодны; обновите обычные generated metadata/bake markers, выкладывайте согласованные binaries. Откат возвращает baseline binaries без конверсии сохранений.

## 2026.1.33-dev - 2026-10-12

### Добавлено

- FOFRM `Alias` сохраняет направления, привязки, смещения и время бинарного источника. ART `$r=0..7` выбирает одну ротацию.

### Исправлено

- DAT 2.1 принимает имена с завершающим нулём и без него, нормализует регистр/слеши и читает флаги как биты. ART использует 8-битный заголовок, присутствующие палитры, таблицы по ротациям и ограниченные потоки raw/RLE с исходными правилами привязки.
- Исключения DAT, ZIP/embedded ZIP, cached-directory и вложенных изображений сохраняют причину и контекст источника. FileReader сообщает границы чтения; DAT отклоняет усечённые записи, неверные распакованные размеры и повреждённые окончания потоков.

- Пустые HTML-якоря исключены из ключевых слов документационного поиска; видимый текст, стабильные ID и примеры кода индексируются. Пересоберите site/search и AI delivery с прежними лимитами.

### Миграция

- Версия `2026.1.33-dev` следует за опубликованной `2026.1.32-dev`. База: `6875e109534e94657c37fed55c559550901e9313`. Включайте `FO_DATA_SOURCE_DAT` и `FO_IMAGE_ART` по необходимости; обе по умолчанию OFF. Выключенные источники указывают нужную опцию. Владельцы — `DataSource-Dat` и `ImageBaker-Art`; FOFRM использует `ImageImport::Context::Resolve`. PNG/TGA/FOFRM, callbacks и существующие опции компонентов прежние.
- `$r3`/`$R3` по-прежнему выбирают палитру 3. Замените донорский `Alias = Actor$r3.art` на `Alias = Actor$r=3.art`; тот же селектор работает в ссылках `frm`. Обычная композиция не требует конверсии; `Alias` нужен для полного набора источника. Другой FOFRM нельзя использовать как псевдоним. [Руководство по изображениям](../how-to/content/image-format.md#art) описывает проверку селектора, выбор запасной палитры, пределы холста/смещений, длительность до 65535 мс, выбор кадров при fps ноль и привязку по категориям; сохраняйте пути `art/critter/`, `art/monster/`, `art/unique_npc/`, `art/wall/`, `art/portal/` и `art/roof/`.
- Найдите входы через `rg --files -g '*.art' -g '*.dat' -g '*.fofrm'` и `rg -n 'Alias|\$[rR]=?[0-7]' <source-roots>`. Переконфигурируйте/пересоберите baker, затронутый native runtime и метаданные версии; принудительно перезапеките нужные пакеты через `BakeResources`. Замените outputs, перезапустите клиентов, визуально проверьте палитры, привязки, смещения, псевдонимы и обе геометрии карты.
- Обрабатывайте `DataSourceException` при неполном чтении cached-directory; исправьте DAT/ZIP и обновите индексы каталогов. Поиск отсутствующих файлов и владелец логирования прежние. Контейнер спрайта v2, runtime `0.0.72`, script ABI identity 9, схемы updater/пакетов, транспорт и хранимые данные не меняются относительно опубликованной базы. Конверсия БД/сохранений и проприетарные ресурсы не нужны. Выкладывайте согласованные ресурсы/бинарные файлы; откат восстанавливает оба набора вместе.


## 2026.1.32-dev - 2026-10-12

### Исправлено

- Нормализованы комментарии native RefType и bindings; runtime-токены и API прежние.
- Происхождение FOFRM Count привязано к загрузчику и чтению; ART отклоняется.
- Governance соблюдает опубликованный лимит 2 MiB + 192 KiB, полноту документов и отказ при превышении.
- Проверки переводов учитывают 4866 записей: 2576 API, 106 аудио, 79 CMake; пропуски и устаревшие переводы отклоняются.
- Восстановлены заголовок и якорь optional-archive providers.
- Исполняемая проверка CMake учитывает 58 опций.
- Managed `bin`/`obj` исключены из сайта; rendered-аудит сохраняет авторские исходники.
- Аннотации поиска ограничены 224 символами; слова полного документа и лимит байтов сохранены.

### Миграция

- База: `2026.1.31-dev`, `b197060d30d01ac74d7a203039a6bdb379c17948`. Сохраните владение RefType (29), требуемое принятие ACM (30), ограниченный обзор (31): ABI `9`, runtime `0.0.72`. Новых миграций скриптов, конфигурации, схем ресурсов и данных нет; runtime-семантика прежняя.
- Выполните `python BuildTools/docs_prepare.py` для моделей, EN/RU, фрагментов, сайта/маршрутов и AI; проверьте governance, происхождение, переводы и версию. Пересборка/упаковка использует `2026.1.32-dev`. Откат возвращает документацию/тесты базы 31 и согласованные сборки без изменения игры и владения.

## 2026.1.31-dev - 2026-10-11

### Добавлено

- `Player.ViewMapArea(map, hex, radius)` открывает живой фиксированный обзор области, сохраняя управление персонажем на глобальной карте. Динамические объекты фильтруются гексным расстоянием с включённой границей; появление и уход обновляются событиями движения и предметов. Клиент первоначально центрирует камеру и закрывает внешнюю область независимо от настройки обычного тумана.
- `Player.ReturnFromViewMap()` восстанавливает обычное отображение управляемого персонажа. Существующий отсоединённый `ViewMap` сохраняет полный административный обзор карты.

### Исправлено

- Камера ограниченного обзора поддерживает обычную прокрутку без переноса области видимости. Смена размера сохраняет положение камеры в авторских скролл-границах. Внешняя маска использует переопределяемый primitive-эффект тумана с плавным краем внутрь области и полной непрозрачностью снаружи.
- Ограниченный обзор карты учитывает авторские границы прокрутки камеры при центрировании, смене масштаба и размера экрана. Область видимости остаётся вокруг центрального гекса, даже когда камера останавливается у края карты.

### Миграция

Сетевое сообщение `ViewMap` теперь содержит `int32` радиус после центрального гекса (ноль для прежнего полного обзора). Сетевая совместимость повышена с `0.0.71` до `0.0.72`; обе стороны и метаданные скриптов пересобираются вместе. Миграция постоянных данных карты, предметов или персонажей не нужна: подписки и границы обзора существуют только в рантайме. Ограниченный обзор передаёт актуальные позиции при смене гекса и не передаёт будущие маршруты движения. Возврат требует полного графа начальной информации управляемого персонажа; состав глобальной группы отправляет проект под покрытием группы.

При подключении плавного края ограниченного обзора перепеките ресурсы, чтобы включить `Effects/Primitive_ViewAreaFog.fofx`. Проект может переопределить эффект, сохраняя полную непрозрачность внешней области. Для прокрутки нужны обычные обработчики ввода проекта на экране ограниченного обзора; центр и радиус видимости по-прежнему определяет сервер.

База: `e1a3815ff96c7d88f47314984e9d9242e37bc585` (`2026.1.30-dev`); эта обновлённая правка ограниченного просмотра — `2026.1.31-dev`. Сначала выполните предыдущую миграцию владения Managed RefType и пересоберите/перезапеките все роли вместе.

## 2026.1.30-dev - 2026-10-11

### Добавлено

- Опциональный встроенный импортёр Interplay ACM под `FO_AUDIO_ACM`, по умолчанию OFF. `AudioBaker-Acm.*` владеет состоянием unpacker на каждый декодер и соглашением Fallout о каналах; `AudioBaker` регистрирует загрузчик только при включённой опции. Регрессионные фикстуры декодера перенесены в Engine; проверяются автоматическое запекание Vorbis и запросы при выключенной опции.

### Миграция

- База: `2026.1.29-dev`, `3a366761742204d15aa86726cc23168c9b7ec81d`; версия этого изменения — `2026.1.30-dev`. Defaults WAV/Ogg, точные пути, воспроизведение, громкость и значения существующих исходников сохраняются. Импортёр относится только к Baker и не зависит от backend/platform; новая сторонняя библиотека не требуется.
- Проекты с локальным ACM-загрузчиком задают `SetOptionValues(FO_AUDIO_ACM ON)` перед `StartProjectGeneration`, удаляют его исходники/тесты из `AddEngineSources`, include и регистрацию `audio_baker->AddLoader(LoadAcmAudio, {"acm"})` из `SetupBakersHook`. Остальные проектные bakers/hooks сохраняются. Прямые пользователи декодера включают `AudioBaker-Acm.h` и используют `AudioBakerAcm::Decoder`, `AudioBakerAcm::DecoderException` и `AudioBakerAcm::Load(string_view, FileReader)`; объявления доступны только при включённой опции. Перед миграцией ищите `AcmDecoder`, `LoadAcmAudio`, `.acm` и `FO_AUDIO_ACM` в CMake, presets, окружении и нативных расширениях. Проекты только с WAV/Ogg оставляют OFF; миграция их исходников не требуется.
- Сохраните префикс `sound/music/` без учёта регистра для стерео ACM; остальные ACM-пути означают моно даже при стерео-заголовке. Частота исходника положительна, число PCM-сэмплов образует полные непустые кадры. Unpacker сохраняет исходную арифметику переполнения/дополнения; выход остаётся Vorbis по авторскому пути. Добавляйте `acm` в проектный `Audio.SoundFileExtensions`, только когда нужен каталог инспекции; default Engine остаётся `wav ogg`.
- Выполните реконфигурацию, пересоберите baker и затронутые нативные цели, затем запеките все пакеты с `Audio`. `FO_AUDIO_ACM` участвует в `FO_BAKING_CONFIG_HASH`: отсутствующий/изменённый fingerprint вызывает полное запекание и записывается только после успеха. При OFF запросы ACM для коллекции и отдельного пути падают до incremental skipping с `Audio importer is disabled; enable FO_AUDIO_ACM` и путём. Проверяйте тесты декодера, enabled/disabled bake, счётчики/пути/каналы реальных ACM-пакетов и воспроизведение в клиенте с активным устройством.
- Конвертации сохранённых сущностей/БД, migration rule, изменений сетевого marker (upstream `0.0.71`), схемы sprite/resource и host/runtime ABI нет. Поставляйте запечённый Vorbis по прежним путям. Откат восстанавливает прежний baker и проектные исходники/регистрацию загрузчика вместе, затем выполняет полное запекание; не смешивайте регистрации двух владельцев.

## 2026.1.29-dev - 2026-10-11

### Исправлено

- Managed C#-конструкторы с фабрикой создают пригодный нативный объект и разделяют учёт фабрики. Типы без фабрики не имеют публичного конструктора без аргументов; динамические DTO сохраняют обычное создание.
- Обёртки с подсчётом ссылок автоматически удерживают одну нативную ссылку. Фабрики и `PassOwnership` передают её; остальные результаты, аргументы callback/событий и элементы коллекций получают собственную. Забытое владение ставится в очередь очистки потока движка; shutdown очищает очередь и живые обёртки до сборки сущностей/unbind. Нативные вызовы удерживают обёртки.

### Добавлено

- Стандартное владение `IDisposable`/`using` скрывает `__Factory`, `__AddRef` и `__Release` из публичного managed API. Нативное действие `Dispose` без аргументов выполняется до возврата ссылки: `FogLayer.Dispose()` удаляет слой и закрывает обёртку одним вызовом.

### Миграция

- База: `6a1f03880a84e097cfedee6d331178aad89e390d` (`2026.1.28-dev`); сначала примените версии 26–28 ниже. Проверенные более ранние исходники `16f1608794` имеют дефект конструктора с нулевым указателем. Меняются все managed-роли; нативные/AngelScript-сигнатуры, ID, значения по умолчанию и схемы свойств/данных прежние.
- Замените `__Factory()` на `new`, уберите ручной `__AddRef()`, замените `__Release()` на `Dispose()`/`using`. Полученные от движка обёртки автоматически удерживают нативные объекты. C#-алиасы разделяют освобождение; независимые обёртки имеют собственное владение. Динамические DTO и обёртки без подсчёта ссылок не получают интерфейс.
- Найдите создание без аргументов `SpritePattern`, `FogLayer`, `VideoPlayback`, `TimeEventContext`, `MovingContext` и используйте создающие API. Скомпилируйте все роли для проверки алиасов и target-typed `new()`.
- Держите holder `Map.DrawMapSprite` до последнего отрисованного кадра, затем `StopDraw()` и `Dispose()`. Область `using` должна включать этот кадр; срок GC не определён. Прямой `fog.Dispose()` и `using` выполняют нативную очистку и закрытие обёртки; уберите прежние два шага. Повторный вызов и освобождение после shutdown безопасны. Получение указателя и boxed/packed-аргументы закрытой обёртки отклоняются. Ошибка очистки сохраняет владение для повторной попытки без повтора выполненного нативного действия.
- Пересоберите согласованные нативные компоненты и перевыпеките все роли с ABI identity `9`. Совместимость runtime меняется с `0.0.70` на `0.0.71`; бинарники/ресурсы и клиент/сервер обновляются вместе. Предыдущие неопубликованные ABI `8`/runtime `0.0.70` также требуют пересборки. Следуйте [порядку пересборки](../how-to/build/generated-content.md). Конверсия сохранённых данных и резервных копий не нужна.
- Откат пересобирает/перевыпекает прежние согласованные исходники для всех сторон, возвращая их ручное владение и поведение конструкторов. Прежние требования к компонентам, хранилищу, блокировкам выпечки, миграции документов и серверной сетке ниже сохраняются.
- Тесты генератора проверяют публичный API; тесты времени жизни — автоматическое получение ссылок, нативную очистку, GC, повторные попытки, алиасы, конструкторы, shutdown и изоляцию backend. Приёмка runtime проверяет свойства, отрисовку, `using`/освобождение и штатное завершение. См. [правила времени жизни и проверки](../how-to/scripting/managed-csharp.md).

## 2026.1.28-dev - 2026-10-11

### Исправлено

- Удалены лишние завершающие пустые строки из шести native-файлов запросов дисплея; локальные `hstring` в обработке метаданных и тестах объявлены явно. Оба const-контейнера, выбирающие прокси свойств только для чтения, и пояснения анализатору сохранены.
- Регрессия фрагментов согласована с проверенным корпусом из 470 примеров и 311 нормативных фрагментов; сокращены формулировки руководства по конфигурации и нормализованы четыре CMake-комментария. Полное нормативное покрытие и проверки отказов сохранены.
- Ссылки на владельцев импорта изображений и правила переноса пользовательских native-загрузчиков согласованы с выделенными модулями.

### Миграция

- База: `2026.1.27-dev`, `5ef9334595f45522c8d580c25e22ed4556ab137b`; сначала выполните её миграцию блокировок и сборочного glue. Эта очистка не меняет runtime, API, опции, ABI, форматы ресурсов/сохранений или сетевую совместимость (`0.0.70`). Повторите конфигурацию и пересоберите согласованные native-хосты и ролевые метаданные/скрипты для `2026.1.28-dev`; перегенерируйте EN/RU, фрагменты, сайт/маршруты и AI delivery. Проверьте форматирование, native/process-lock тесты и переход версии.

## 2026.1.27-dev - 2026-10-11

### Добавлено

- Перемещаемый `fs::exclusive_file_lock` и неблокирующий `fs::try_lock_file`: захват без усечения, Unicode/long paths, явное освобождение, передача владения и ненаследуемые native-дескрипторы. Web возвращает недоступную блокировку.

### Исправлено

- Канонический выходной каталог запекания защищён соседним file lock до удаления report/hash и до завершения записи отчётов. Отказ сохраняет прежние outputs даже при повторном использовании MasterBaker. Принудительная пересборка не удаляет inode блокировки.
- Компиляция ролей AngelScript и пакетов на порядке скриптов последовательна только при `AS_DEBUG`; diagnostic lock рабочего каталога защищает между Baker-процессами. Release сохраняет заданный параллелизм.
- Только native baker записывает скомпилированный resource build hash под output lock. Убрана незаблокированная запись CMake после завершения baker; генерация hash native binaries прежняя.

### Миграция

- Версия Engine — `2026.1.27-dev`, следующая minor после опубликованного master `2026.1.26-dev`. Повторите конфигурацию и сборку native bakers и метаданных версии, затем штатное запекание. Script bindings, network marker, sprite format, БД и сохранения не требуют конверсии.
- Оставляйте `<BakeOutput>.lock` рядом с выходным каталогом и `AS_DEBUG.lock` в рабочем каталоге. Игнорируйте эти производные файлы в проектах: наличие файла безопасно. Не удаляйте их для снятия contention; остановите или дождитесь владельца, проверьте права и повторите запуск. Отказы lock предшествуют изменениям outputs/report/hash; корни файловых систем запрещены как BakeOutput.
- `fs::try_lock_file` не создаёт родителей, не усекает содержимое и не ожидает. Незахваченный lock также означает недоступный путь или неподдерживаемый Web, а не только другого владельца. В POSIX exclusion advisory: участники должны использовать один inode. Держите владельца lock до завершения защищённой работы и отчётов.
- Debug-bake с AngelScript требует доступного для записи diagnostic lock; разные рабочие каталоги допускают независимое debug-запекание. Обычная Release-компиляция остаётся параллельной. Защита относится к MasterBaker, а не произвольным внешним процессам AngelScript.
- Пользовательские CMake wrappers не должны писать Resources.build-hash после возврата native Baker. Скомпилированный baker записывает его до освобождения lock; сохраняйте WriteBuildHash только для native binary markers. Контракт revision/hash остаётся привязанным к скомпилированным исходникам. При rollback возвращайте старый baker и build glue вместе и завершайте запекание до использования outputs.

## 2026.1.26-dev - 2026-10-11

### Изменено

- CMake `TemporaryCompat` задаёт срок ограничениям, включая неактивные ветки. Выбор БД не запрещён для Web.
- Проекты выбирают соседние модули архивов/БД/изображений под guards через положительные `SetOptionValues`; регистрация source/header безусловна. Memory и PNG/TGA/FOFRM обязательны. ZAR/TIL разделяют decoder под guard с сохранением порядка каналов.
- JSON-файлы используют обычный JSON, BLOB SQLite — CBOR, BSON принадлежит только Mongo. Внешние ZIP/BOS опциональны; Embedded/APK сохраняют zlib/minizip. Опции с отметкой влияния на бейкинг инвалидируют ресурсы независимо от ревизии проекта; БД и служебные опции исключены.

### Миграция

- В явных входах `temporary_compat.py` укажите `Engine/BuildTools/cmake` и файлы CMake проекта. Ограничения помечайте `TemporaryCompat(Id "YYYY-MM-DD")`; CI проверяет истечение срока, сохраняя воспроизводимость конфигурации.
- Предыдущая версия: `2026.1.25-dev`, `16f1608794eafeb6c05001b997071105dbc403b9`. [Выбор компонентов](../how-to/build/project-configuration.md#optional-native-components) перечисляет опции, роли, зависимости и диагностику; [persistence](../explanation/persistence/index.md#storage-formats-and-upgrade-boundary) задаёт новую схему/пределы.
- Удалите `FO_DISABLE_MONGO`/`FO_DISABLE_SQLITE` из CMake, presets, окружения и кеша (`cmake -UFO_DISABLE_MONGO -UFO_DISABLE_SQLITE ...`). Явно включите используемые `FO_DATABASE_JSON`, `FO_DATABASE_SQLITE`, `FO_DATABASE_MONGO`, `FO_DATA_SOURCE_DAT`, `FO_DATA_SOURCE_ZIP`, `FO_IMAGE_*` через `SetOptionValues`. Все optional defaults OFF; старые опции и выключенные компоненты завершаются ошибкой, без aliases/fallback.
- Найдите native-вызовы `ImageBaker::FrameShot`, `FrameSequence`, `FrameCollection`, `LoadFunc`, `MAX_DIRS_MINUS_ONE`: замените префикс на `ImageImport::`. Аргумент четыре loader становится `const ImageImport::Context&`; используйте `context.Files`, `context.Resolve(path)`. Необязательный аргумент три `AddLoader` задаёт выходное имя. Подключите соседние `DataBase-{Memory,Json,SQLite,Mongo}.h`; фабрики теперь `DataBaseMemory::Create`, `DataBaseJson::Create`, `DataBaseSQLite::Create`, `DataBaseMongo::Create`, инициализация — `DataBaseSQLite::InitializeRuntime`. BSON-конвертеры/инициализация allocator приватны Mongo.
- Используйте новые пустые каталоги JSON/SQLite. Для старых Extended JSON/BSON BLOB нет reader и миграции; для отката сохраните старые binaries/storage вместе. Mongo сохраняет представление. Правил преобразования entity/property нет; codecs сохраняют текущие AnyData по owning-документу persistence.
- Повторите configure, генерацию bindings/metadata, совместную сборку затронутых native-ролей, full bake и упаковку matching outputs. `Resources.baking-config-hash`/report `bakingConfigHash` независимы от `Resources.build-hash`; отсутствие/смена конфигурации бейкинга удаляет stale outputs. [Контракт отпечатка](../how-to/build/project-configuration.md#baking-configuration-fingerprint) учитывает геометрию, модели/эффекты, скрипты и частицы вместе с загрузчиками архивов/изображений. Совместимость `0.0.69` → `0.0.70`: смешанные binaries/snapshots запрещены; поставляйте matching client/server metadata, откатывайте полный комплект binaries/resources/storage. Протокол updater, идентификатор client-runtime ABI и версия baked sprites сохраняются.
- Перегенерируйте contracts/snippets, EN/RU, сайт/routes и AI delivery. Проверьте minimal/full suites БД/архивов/изображений/baker, reopen/recovery и ошибки выключенных компонентов; platform/runtime proof фиксируйте отдельно. Публикация не подразумевается.

## 2026.1.25-dev - 2026-10-10

### Исправлено

- При уничтожении существа связи снимаются без рассылки снимка attachments от участника, который уже уничтожается. Живые участники получают штатное уведомление, проверки состояния сущностей сохраняются.
- При финализации клиентского представления существа освобождается кеш идентификаторов прикреплённых существ; живые участники сохраняются, проверки очистки в деструкторе остаются. Native-регрессии охватывают обычное отсоединение, уничтожение любого участника, исходящие уведомления attachments и сообщения об исключениях.

### Миграция

- Повторите конфигурацию и сборку native-клиентов, серверов и unit-тестов, затем выпечку ресурсов проекта перед проверкой. Преобразование вызовов проекта или данных не требуется. Смысл API, настроек, сетевой совместимости `0.0.69`, ABI, схем ресурсов и сохранений не изменился; правило миграции не требуется.
- После интеграции обновления перегенерируйте фрагменты документации, состояние перевода, сайт, поиск, маршруты, оценку материалов для ИИ и AI delivery.

## 2026.1.24-dev - 2026-10-10

### Добавлено

- Клиентские скрипты получают размер рабочего стола и режимы монитора текущего окна через `Game.GetDisplaySize` и `Game.GetDisplayModes`. Из результатов SDL исключаются неверные и повторяющиеся размеры; при недоступности сведений возвращаются нулевые размеры или пустой список. Headless-окна и заглушки возвращают тот же признак недоступности.

### Миграция

- Предыдущая версия — `2026.1.23-dev`, ревизия `e08ca424e4f24561d6610686b2b9f9548b9365db`. Обновление конфигураций примеров сохранено; эти методы дисплея не требуют дополнительных преобразований настроек проекта.
- Смысл существующих вызовов, настроек и сохранённых данных сохраняется; преобразование вызовов или данных не требуется. Перед использованием двух новых методов перегенерируйте привязки и запеките скрипты. Ограничения разрешения, стандартные варианты и резервный список при недоступных сведениях определяет вызывающий проект.
- Пересоберите Engine и native-бинарники проекта вместе из-за дополнительных виртуальных методов `IAppWindow` и поставляйте соответствующие запечённые метаданные. Сетевая совместимость остаётся `0.0.69`; сетевые форматы, схемы ресурсов и сохранения не меняются. При переходе на `2026.1.24-dev` повторите конфигурацию native-метаданных версии и ревизии, перегенерируйте API-справочники, состояние переводов, сайт, поиск, маршруты и AI-доставку.

## 2026.1.23-dev - 2026-10-10

### Исправлено

- Пересозданы полные конфигурации MinimalMultiplayer, ContentShowcase и
  PackagingMatrix после замены серверных настроек сеток. Все три используют
  `Server.ProtoMapGridType = Dynamic` и `Server.MapInstanceGridType = Dynamic`,
  сохраняя прежний динамический режим по умолчанию. Существующие проверки
  актуальности и пакетов примеров контролируют эти сгенерированные входы. См.
  [generated content](../how-to/build/generated-content.md).

### Миграция

- Предыдущая версия — `2026.1.22-dev`, ревизия
  `bf673df1818c10aaf77c586077caf60cbd2e904f`. Дополнительная миграция проекта
  не требуется: обновлены конфигурации примеров Engine для настроек,
  введённых в указанной версии. При переходе с более старого Engine соблюдайте
  её заметки о миграции. Native-поведение, host/runtime ABI, сетевая совместимость,
  схемы ресурсов, форматы карт и сохранений, правила базы данных не меняются;
  преобразование данных не требуется.

## 2026.1.22-dev - 2026-10-10

### Добавлено

- Скрытые замеры `ServerMapGridMemoryDynamic` и `ServerMapGridMemoryChunked`
  для пустых/населённых карт, растущей истории записей полей, уничтожения
  и остановки. Сравнение новых процессов сообщает private bytes и проверяет
  одинаковые число сущностей и поведение полей без лимита памяти.
  См. [тестирование](../contributing/testing/).
- Скрытый benchmark `ServerMapGridOperationsCost` для настоящих серверных
  операций пути, достижимости, трассировки, чтения полей и изменения блокировок
  во всех девяти сочетаниях плотной, чанковой и хеш-сетки прототипа и экземпляра.
  Он проверяет одинаковые результаты и сообщает пять прогретых замеров стены
  и CPU без временных порогов. См. [тестирование](../contributing/testing/).
- Независимые строковые настройки сеток общих прототипов и экземпляров карт:
  `Server.ProtoMapGridType` и `Server.MapInstanceGridType` по умолчанию `Dynamic`
  и принимают только `Static`, `Chunked` или `Dynamic`. Неизвестное или пустое
  значение прерывает запуск сервера. Это три соседние реализации;
  сетка чанков не наследуется от статической. Сторона блока задаётся через
  `GameSettings::SERVER_MAP_CHUNK_SIDE` (16). См.
  [хранение серверных полей](../explanation/runtime/server.md#хранение-полей-серверных-карт).

### Исправлено

- Единый массив полей клиентской карты заменён плотными блоками 16x16 с
  прямой индексацией, создаваемыми при первой записи. Большая карта больше
  не требует одного непрерывного выделения для всех полей. Пустое чтение,
  прокрутка, пересечение координат resize Mapper и unload сохраняют поведение;
  буферы освещения остаются плотными. Добавлены проверки памяти настоящей
  большой карты, границ блоков и владения, а также скрытое сравнение стоимости
  нативного доступа к полям. См.
  [хранение полей клиента](../explanation/runtime/client.md#хранение-полей-клиентской-карты).
  Сторона блока задаётся параметром шаблона; `MapView` выбирает её через
  константу времени компиляции `GameSettings::CLIENT_MAP_CHUNK_SIDE` (16).

### Миграция

- Предыдущая версия — `2026.1.21-dev`, ревизия
  `cfa468f17bd5dff82cebc6f05b568620fc34163c`.
  `ChunkedTwoDimensionalGrid` — новый нативный тип хранения;
  `StaticTwoDimensionalGrid` и `DynamicTwoDimensionalGrid` сохраняют свои
  контракты. Закрытое поле `MapView::_hexField` использует новый тип. Native
  clients, embedded clients и Mapper на всех платформах/backend требуют
  пересборки всех потребителей заголовков `MapView`: меняется закрытая C++
  компоновка. Преобразование смысла координат,
  формата карт, сохранений или базы данных не требуется. Старые native objects
  нельзя смешивать с новыми заголовками.
- Соблюдайте [порядок generated content](../how-to/build/generated-content.md):
  configure/codegen, пересборка затронутых native applications и тестов,
  выпечка соответствующих metadata/resources, переупаковка пары host/runtime.
  Версия host/runtime ABI, схемы ресурсов, сетевая совместимость `0.0.69` и
  database `MigrationRule` не меняются. Замените опубликованные булевы настройки
  `ProtoMapStaticGrid` и `MapInstanceStaticGrid` соответствующими строками
  `ProtoMapGridType` и `MapInstanceGridType`. Для каждого слоя прежние флаги
  static/chunk переводятся в `Dynamic` при static=false, в `Static` при
  static=true и chunked=false, в `Chunked` при обоих true. Ранние незакоммиченные
  ключи `ProtoMapChunkedGrid`, `MapInstanceChunkedGrid`, `ProtoMapStaticGridChunked`
  и `MapInstanceStaticGridChunked` удалены; псевдонимов нет. Перегенерируйте
  bindings и выпеките соответствующие metadata. Нативные вызовы `StaticMap`
  теперь передают `(size, grid_type)`; конструктор `Map` больше не имеет
  `noexcept`, неверный выбор вызывает `SettingsException`.
  Откат использует целый предыдущий native package;
  восстановление базы не требуется.
- Выполните `ClientLargeMap*`, `TwoDimensionalGrid`, регрессии client-map/lifetime,
  `ServerMapGridSelectionPreservesFieldBehavior`, проверки неверного выбора
  и освобождения владельца при ошибке конструктора, а также server-map/lifetime,
  sprite/atlas/roof, сравните повторные запуски `ClientMapFieldAccessCost`
  и `ServerMapGridOperationsCost` и
  проверьте обычный отрисованный вход на карту в проекте. Заготовки памяти
  конструктора и стоимости доступа не доказывают отсутствие OOM в долгом
  32-битном сеансе, FPS всей игры или пропускную способность тиков сервера.
  После интеграции перегенерируйте snippets,
  состояние перевода, сайт/поиск/маршруты, оценку для ИИ и AI delivery.

## 2026.1.21-dev - 2026-10-10

### Исправлено

- Изменяемые списки и словари Managed-событий записываются через accessor коллекции вызывающей стороны после преобразования записей. Нативные прокси сохраняют адреса элементов контейнера после добавления и роста вектора, обновляют порядок словаря, соблюдают вставку повторного ключа и запрет записи в const-контейнер.
- Добавлена переиспользуемая native-проба boxed-событий коллекций из исходников Engine: GC, внешний script context, shutdown и тот же отрицательный контроль без обратной записи. Нужны заданная Managed unit-сборка GCC/Clang Ninja и подготовленный runtime хоста; квалификация других payload/toolchain остаётся отдельной.
- В синхронных контекстах документов базы данных AngelScript и Managed хранятся гарантированно ненулевые заимствования `ptr<const AnyData::Document>`. Чтение документов, проверки срока жизни callback и поведение миграций не изменились.
- При восстановлении сущностей и глобального состояния явно отброшен признак наличия изменений миграции документа. Оба вызова по-прежнему сохраняют выходной набор обновлений и пропускают исключения миграции; устранены два предупреждения Clang `nodiscard`.
- Применён штатный формат clang-format 20 к include backend AngelScript и Managed-привязкам миграций документов; CI форматирования больше не создаёт diff этих файлов.
- Проверен полный AI-контекст из 112 документов: версия 20 достигла 2 228 855 байт. Жёсткий лимит увеличен на 32 KiB до 2 260 992 байт; документы целиком, история миграций и действующая политика состава сохранены.

### Миграция

- Пересоберите нативные скриптовые backend и выполните выпечку затронутых ролей. Действующие обработчики событий с `ref List<T>` и `ref Dictionary<K, V>` теперь передают итоговые коллекции вызывающей стороне и следующим подписчикам; менять сигнатуры обработчиков и scalar ABI не требуется.
- Потребители AI delivery должны учитывать увеличение `full_context.max_bytes` в манифесте с 2 228 224 до 2 260 992 байт. Пересоздайте производные данные командой `python BuildTools/docs_prepare.py` до тестов исходников и актуальности, затем выполните полные проверки сайта и браузера. Превышение бюджета по-прежнему завершает проверку ошибкой, без обрезания пакета.
- Script/native API, runtime-конфигурация, сериализованные данные, сеть, ABI, схема ресурсов и сохранения не меняются. Пересоберите метаданные версии для этой ревизии; версии документационных зависимостей и маршруты публикации сохранены.

## 2026.1.20-dev - 2026-10-09

### Исправлено

- Проверка архитектурной схемы и снятие скриншотов ожидают загрузки ленивых изображений. Задержанный ответ SVG больше не даёт ложного отказа; отсутствующее изображение остаётся ошибкой в каждом профиле.
- В CI документации добавлена регрессия задержанного и отсутствующего изображения в настоящем браузере.

### Миграция

- Script/native API, конфигурация, сериализованные данные, сеть, ABI, схема ресурсов и сохранения не меняются. При обновлении пересоберите метаданные версии. Версии браузерных зависимостей и полный набор маршрутов/профилей сохранены.
- После штатной установки закреплённого Chromium запустите `npm --prefix BuildTools/docs-browser run test:diagram` и полный браузерный аудит. Перегенерируйте документацию, переводы, сайт/поиск/маршруты и AI delivery для новой версии.

## 2026.1.19-dev - 2026-10-09

### Исправлено

- Исправлена пунктуация комментариев документных миграций.

### Миграция

- Изменены только комментарии; API и сохранения не требуют конвертации. Пересоберите метаданные версии и перегенерируйте документацию.

## 2026.1.18-dev - 2026-10-09

### Добавлено

- Добавлен `MigrationRule Property <Owner> Remove <Old>` как постоянный запрет имени. Старое значение в документе/тексте пропускается; живое объявление под этим именем отклоняется, включая поля RefType.
- Добавлена поддержка документных Property/Proto Transform в AngelScript: `[[PropertyMigrator]]`/`[[ProtoMigrator]]`, типизированное значение `&inout`, `const DatabaseDocument&inout`, автоматическая проверка исходников/байткода и связывание, синхронная атомарная подготовка результатов. Квалифицированное имя функции — `Namespace::Function`; AngelScript-скрипты нужно перепечь для нового зарегистрированного типа и callbacks. Массивы/словари RefType освобождаются путями своих контейнеров.

- Добавлены атомарные обработчики Property Transform: native `PropertyMigratorCallback`, Managed C# `[PropertyMigrator]`, `PropertyMigrator<T>` и контекст исходного `DatabaseDocument`. Канонические поля подготавливаются до загрузки сущности.

- Добавлены документные обработчики `[ProtoMigrator]` для Proto Transform. Цепочки исходного документа разрешаются до поиска с обнаружением циклов и подготовкой `_Proto`; обычный lookup и bake применяют только Rename/Remove.

### Изменено

- Правила переименования свойств требуют явного действия `Rename` и существующего назначения. `Transform` проверяет существование Persistent-свойства; серверные пользовательские владельцы и их правила следуют фильтрации роли метаданных.

### Миграция

- Для удалённого свойства сохраняйте `///@ MigrationRule Property Owner Remove Old` без замены. Rename и Transform остаются формами из пяти частей; Property и Proto Remove имеют четыре. Повторное имя запрещено независимо от нового типа свойства.
- Замените каждую декларацию `///@ MigrationRule Property Owner Old New` на `///@ MigrationRule Property Owner Rename Old New` в native/скриптовых исходниках, генераторах, инструментах и фикстурах. Старые имена должны указывать на существующие текущие поля, включая вложенные RefType. Старая форма из четырёх частей отклоняется; Правила Proto также требуют явного действия: Rename Old New, Remove Old или Transform Old QualifiedType.Function. Прежняя замена __remove__ отклоняется; Enum, Entity, EntityHolder и Version сохраняют формы.
- Для переноса значений задайте `///@ MigrationRule Property Owner Transform Property QualifiedType.Function` и статическую синхронную функцию с `[PropertyMigrator]`, результатом `bool` и параметрами `ref T`, `DatabaseDocument`, где `T` точно соответствует managed-типу свойства. `false` оставляет исходное представление, `true` сериализует результат. Нельзя сохранять контекст, менять сущности, выдавать награды или определять тип ссылки по совпадению текста. Проект задаёт смысловые условия, политику коллизий, идемпотентность и фикстуры старых сохранений/перезапуска. Managed C# связывает функции автоматически; несвязанная функция отвергает перенос.
- Пересоберите native-бинарники и выполните bake метаданных и всех managed-ролей вместе. Правила Property и Proto Rename/Transform содержат пять частей, Remove у обоих видов — четыре; внешний заголовок метаданных не меняется. Ручной маркер совместимости повышен с 68 до 69: смешанные старые/новые бинарники и ресурсы не поддерживаются. Схема БД, типы хранимых полей, сообщения транспорта, состав платформенных пакетов и поведение прочих свойств не меняются; добавленный native callback API требует пересборки встраивающих бинарников.
- Загрузка БД переносит Game, Player, обычные и пользовательские сущности, включая пакетные пути. Исключение при подготовке оставляет документ и очередь записи нетронутыми; гарантия относится к одному документу, не ко всем документам мира. Сохраняйте правила на поддерживаемый горизонт сохранений и проверьте копию БД перед production. Перегенерируйте API/справочник, snippets, переводы, сайт/поиск и данные для ИИ.

## 2026.1.17-dev - 2026-10-09

### Исправлено

- Существующие деревья READY, скачанные кэши workspace, готовые входы prebuilt и свежие опубликованные managed runtime проверяются по непустым embedding-заголовкам, основным managed-сборкам и входным архивам линковки выбранной платформы. Неполные деревья восстанавливаются существующим путём кэша/повторной публикации вместо сообщения о готовности runtime без нужных линкеру файлов.

### Миграция

- Миграция скриптового/native API, ключей конфигурации, сериализованных данных, сети, ABI, схем ресурсов и сохранений не требуется: изменение проверяет входы подготовки сборки и сохраняет смысл комплектных runtime. При переходе на эту ревизию Engine повторите конфигурацию и сборку native-метаданных версии и ревизии.
- Для восстановления неполного дерева READY запустите обычный target `SetupManagedRuntime` (либо BuildTools `setup-mono <os> <arch> <config>`). Без workspace-кэша действующие маркеры исходников/объектов позволяют повторить публикацию без перекомпиляции Mono; настроенный кэш принимает комплектные записи и пересобирает неполные попадания. Комплектные деревья сохраняют прежний ключ кэша и имена маркеров.
- `FO_MANAGED_RUNTIME_PREBUILT` должен указывать на комплектное дерево выбранной платформы: заголовки managed backend, CoreLib и `System.Runtime.dll`, статические архивы платформы и JavaScript glue браузера, если он нужен. Замените неполный prebuilt комплектным опубликованным деревом платформы; неполный вход отклоняется до копирования и записи READY. После обновления руководства перегенерируйте локализацию, сайт/поиск/маршруты, оценку ИИ и данные для ИИ.

## 2026.1.16-dev - 2026-10-09

### Изменено

- Авторская конфигурация Jekyll перенесена в `Docs/Site/_config.yml`. Файлы зависимостей Ruby/домена и публичные корневые endpoint генерируются в игнорируемом `Workspace/Documentation/`; `docs_site_build.py` собирает и экспортирует сайт в `Workspace/DocumentationSite/`. Публичные URL сохраняются.

- Индексы доставки документации и каталоги проверок создаются при сборке, а не коммитятся: `docs-manifest.json`, оба endpoints `llms`, навигация, поиск и шесть generated-отчётов. Вход сопровождающего с checkout остаётся `AGENTS.md`; сайт сохраняет публичные URL для получения документации.
- Документационные outputs подготавливаются перед проверкой CI и рендерингом сайта. Проверенный Pages artifact публикуется только после прохождения проверок версии и документации при push в master.

### Исправлено

- Значения Engine по умолчанию применяются до загрузки обычной конфигурации приложения. Настройки, пропущенные в конфигурации проекта или пакета, получают defaults из `Settings.inc`; явные значения конфигурации, подконфигурации, локального кэша и командной строки сохраняют прежний приоритет, включая явно заданные нули.

### Миграция

- Замените прямые команды Jekyll на `python BuildTools/docs_site_build.py`; после подготовки установите зависимости через `bundle install --gemfile Workspace/Documentation/Gemfile`. `Gemfile`, `.ruby-version` и `CNAME` выводятся из исходного manifest и больше не хранятся в корне как версионируемые копии.

- Перед локальными проверками документации или Jekyll выполните `python BuildTools/docs_prepare.py`. Модели публичных контрактов, Markdown, правила, переводы и SVG/PNG остаются версионируемыми и обязаны проходить freshness checks. Игнорируемые результаты доставки не добавляются в индекс.
- Перед первым push в master с этой правкой выберите GitHub Actions источником сборки Pages; прежняя сборка из ветки не может создать игнорируемые файлы. Проверьте первый опубликованный артефакт и существующие публичные endpoints. Правка рабочего дерева не переключает удалённые настройки и не публикует сайт.
- Повторите конфигурацию и сборку затронутых нативных приложений, затем bake и проверку профилей запуска встраивающего проекта. Проверьте ранее пропущенные настройки: теперь они получают объявленные defaults вместо нулей от инициализации значением. Имена настроек и объявленные defaults не меняются, явные значения сохраняют смысл.
- Нативный и скриптовый API, сетевая совместимость `0.0.68`, ABI, схемы ресурсов и сохранённые данные не меняются. Преобразование исходников проекта или сохранённых данных не требуется.

## 2026.1.15-dev - 2026-10-09

### Изменено

- Маршруты и отчёт переводов объединены в `docs-manifest.json`. Навигация и данные для ИИ ссылаются на `VERSION`; сборка Jekyll читает его значение вместо хранения копий версии. Поиск исключает технические HTML-комментарии, а полный контекст для ИИ оставляет хэши документов в публичном индексе.

### Миграция

- Потребители документации должны заменить `Docs/generated/document-routes.json` на `docs-manifest.json#/routing`, а `Docs/generated/translation-status.json` — на `docs-manifest.json#/translation_status`. Это разделы JSON одного файла, а не пути файловой системы. Схема данных для ИИ — `3`, схема сайта — `4`; смысл полей отчётов и хэши проверки переводов сохраняются. Прежние отдельные отчёты удалены.
- Перегенерируйте локализацию, сайт/поиск/маршруты, оценку ИИ при необходимости, затем данные для ИИ. Шаблон Jekyll включает `VERSION` напрямую; сохраняйте `includes_dir: .` в `_config.yml` для локальной сборки и GitHub Pages. Публикуйте корневой `VERSION` побайтно. Миграция native/скриптового API, конфигурации, сериализованных данных, сети, ABI, схем ресурсов и сохранений не нужна.
- При переходе на эту ревизию Engine повторите конфигурацию и сборку native-метаданных версии и ревизии.

## 2026.1.14-dev - 2026-10-08

### Исправлено

- Восстановлен выбор моделей после отказа отправки или ожидания SDL_GPU readback. Неуспешный запрос сообщает об ошибке и не отдаёт неподтверждённые пиксели; альфа-маска модели освобождает неуспешный reader и повторяет чтение, сохраняя последнюю готовую маску.

### Миграция

- Миграция конфигурации, вызывающего кода, сериализуемых данных, сетевого или ресурсного формата не требуется. Для восстановления чтения нужно пересобрать клиент. Существующие пороги альфа-канала и результаты успешного чтения сохраняют свой смысл; сетевая совместимость, ABI, схемы ресурсов и сохранения не меняются. При переходе на текущую ревизию Engine повторите конфигурацию и сборку native-метаданных версии и ревизии, затем перегенерируйте состояние перевода, сайт, поиск, маршруты, оценку материалов для ИИ и AI delivery.

## 2026.1.13-dev - 2026-10-06

### Исправлено

- Руководство Managed C# и диагностика загрузки теперь различают промежуточные файлы компиляции и опубликованные ресурсы сборок. Baker, упаковщик и backend используют описанные здесь каталоги ролей со строчными именами.

### Миграция

- Преобразование вызовов проекта, конфигурации или данных не требуется: исправлена документация существующего расположения ресурсов. Опубликованные DLL остаются в `Assemblies/Assemblies-<target>/` (`server`, `client`, `mapper`); `Assemblies/<Target>Assemblies/` содержит промежуточные файлы MSBuild. Существующие пакеты сохраняют пригодность. Смысл API, настроек, сетевой совместимости `0.0.68`, ABI, схем ресурсов и сохранений не изменился. При переходе на `2026.1.13-dev` повторите конфигурацию и сборку native-метаданных версии и ревизии.
- После интеграции исправленного руководства и этой датированной записи перегенерируйте фрагменты документации, состояние перевода, сайт, поиск, маршруты, оценку материалов для ИИ и AI delivery.

## 2026.1.12-dev - 2026-10-06

### Исправлено

- Проверка сгенерированной конфигурации только из макросов теперь охватывает версию и ревизию Engine, добавленные контрактом версионирования. Фиксированные значения заготовки исключают зависимость теста от текущей рабочей копии.
- Существующие проверки codegen и аргументов по умолчанию выполняются в задаче CI `engine-update` с явной зависимостью от pytest.
- Объяснение отдельного кеша тестов сокращено по стандарту комментариев Engine; владение кешем и очистка не изменились.

### Миграция

- Преобразование вызовов проекта или данных не требуется. Имена, значения и порядок сгенерированных макросов сохранены; API, настройки, сетевая совместимость `0.0.68`, ABI, схемы ресурсов, сохранения и поведение пакетов не изменились. Повторите конфигурацию и сборку native-метаданных версии и ревизии для этого обновления Engine.
- Задача Ubuntu `engine-update` устанавливает `python3-pytest` и выполняет `python3 -m pytest -q BuildTools/tests/test_codegen_default_args.py` до проверки диапазона публикации. Локальным проверкам исходников требуется pytest; при runtime-изменениях проверки native и использующего движок проекта остаются обязательными. При интеграции этой ревизии перегенерируйте фрагменты документации, состояние перевода, сайт, поиск, маршруты и материалы для ИИ.

## 2026.1.11-dev - 2026-10-06

### Изменено

- Managed script projects, managed host и принадлежащие движку C#-инструменты компилируются с
  проверкой целочисленного переполнения. Runtime fragments и live patches используют тот же
  профиль. Переполнение арифметики и сужающих приведений теперь вызывает `OverflowException`;
  результаты, помещающиеся в диапазон, сохраняют смысл.
- `ucolor` упаковывает маскированные компоненты цвета беззнаковой арифметикой, сохраняя все
  прежние значения младших байтов при включённой проверке переполнения.

### Миграция

- Полное руководство по checked-арифметике и заметки о миграции помещаются в существующий
  проверенный лимит full-context 2,228,224 байта. Потребители AI delivery должны соблюдать объявленный
  `full_context.max_bytes`; включение целых документов и fail-closed validation остаются обязательны.
- Пересоберите managed baker, пересоздайте проекты host и Server/Client/Mapper, скомпилируйте
  каждую включённую managed-роль, запеките ресурсы и упакуйте новые assemblies. Скопированные
  проекты C#-инструментов собирайте с `CheckForOverflowUnderflow=true`; проекты движка уже
  задают его. Runtime fragments и patches, скомпилированные после обновления, получают checked
  автоматически.
- Проверьте намеренное целочисленное оборачивание и битовые приведения signed/unsigned.
  Найдите в C#-исходниках умножения хешей и приведения упакованных RGBA; используйте локальный
  `unchecked` только там, где оборачивание или усечение битов является контрактом алгоритма.
  Например, замените оборачивающее присваивание хеша `hash *= prime` на
  `hash = unchecked(hash * prime)`, а преобразование цвета вершины `(int)color.value` на
  `unchecked((int)color.value)`. Обычная игровая арифметика сохраняет checked.
- Проверьте `OverflowException` при переполнении сложения и сужающих приведений, оборачивание
  в явном `unchecked` и неизменность прежних корректных цветов/хешей. NaN/infinity floating point
  по-прежнему требуют явной проверки конечности; эта опция компилятора их не отвергает.
- Конвертация persisted properties, saves, prototypes, native ABI, wire protocol и resource schema
  не требуется. Ширина числового хранения и runtime compatibility markers этим обновлением не
  меняются. Поставляйте новые managed assemblies вместе с соответствующей native-сборкой;
  предыдущий пакет служит границей rollback. Старые API aliases и миграция данных не добавляются.

## 2026.1.10-dev - 2026-10-05

### Исправлено

- Неопубликованные исправления интеграции TLA перебазированы на опубликованный master `b1e3fa58021a171877177a19c3d26127abf486be`. Изменения прежних merge-коммитов сведены в один локальный шаг; сохранены опубликованные правила Git, версия и двуязычные записи изменений.
- Сохранены фактические имена запечённых изображений в нижнем регистре и регрессия композиции кадров, отдельные кеши тестовых процессов, условие 2D/AngelScript для теста и предусловие видимости наземных предметов. Тесты обновления клиента проверяют свободный локальный TCP-порт вместо предположения, что кандидат свободен.
- Согласованы руководства изображений, запекания и тестирования и производная документация. Полная доставка AI сохраняет проверенный предел 2228224 байта, необходимый для этих локальных пояснений.

### Миграция

- Повторно сконфигурируйте и соберите native-клиенты, серверы и метаданные версии/ревизии вместе. Rebase не вводит преобразований вызовов TLA, настроек, протокола, ABI, схем ресурсов или сохранений; совместимость остаётся `0.0.68`. Проверенный native-код не изменился. При обновлении с более раннего опубликованного движка выполните предыдущие миграции временных меток и движения по порядку.
- Потребители доставки должны учитывать увеличение `max_bytes` полного контекста с 2195456 до 2228224 байт относительно этой опубликованной базы. Сохраняются включение документов целиком и отказ при превышении бюджета. Тестовые процессы используют отдельные кеши; пользовательские настройки и история маппера остаются целыми.

## 2026.1.9-dev - 2026-10-05

### Исправлено

- Добавлена версия опубликованной правки правил Git (`8697fcd9d9`); согласованы проверки и руководство версионирования.

### Миграция

- Получите upstream; переносите rebase только незалитые коммиты, даже при наличии upstream. Разошедшиеся опубликованные истории объединяйте merge; сохраняйте опубликованные предки. Миграция исходников/данных не нужна: API, настройки, протокол `0.0.68`, ABI и ресурсы сохранены. Пересконфигурируйте/пересоберите метаданные версии.

## 2026.1.8-dev - 2026-10-05

### Исправлено

- Восстановлена обязательная запись версии и миграции после удаления значков README в `3904dc3e84`.

### Миграция

- Миграция исходников проекта и данных не требуется: входящее изменение затрагивает только документацию. Повторно сконфигурируйте и соберите метаданные `2026.1.8-dev`; API, настройки, протокол `0.0.68`, ABI и схемы ресурсов сохранены.

## 2026.1.7-dev - 2026-10-05

### Исправлено

- Оценка задержки отклоняет непредставимые временные метки отправителя до изменения выборки и ограничивает опоздание перед переводом миллисекунд в наносекунды.

### Миграция

- Пересоберите нативные клиенты и серверы. Допустимые метки и настройки сохраняют смысл; формат сообщений, совместимость `0.0.68`, ABI, ресурсы и сохранённые данные не меняются. Миграция вызовов или данных не требуется. Недопустимая метка вызывает `Sender timestamp is outside the native clock range`; проверьте оба предела знакового 64-битного числа и обычные выборки задержки.

## 2026.1.6-dev - 2026-10-05

### Исправлено

- Даты записи движения EN/RU исправлены на 2026-10-05 UTC.

### Миграция

- Пересоберите метаданные версии; для обновления с `2026.1.4-dev` выполните миграцию движения ниже. Выполнение и данные не меняются.

## 2026.1.5-dev - 2026-10-05

### Изменено

- Движение с удержанием направления трассирует и продлевает планы, меняет их при поворотах и может скользить вдоль препятствий. Пошаговые аренды ограничивают продолжение движения на сервере и у наблюдателей при задержке связи управляющего клиента.
- Общая синхронизация движения измеряет обычное время передачи, догоняет опоздавшие планы и присоединяет план на уже пройденном шаге. Это затрагивает и движение по клику; поиск пути к выбранной точке сохраняется. Наблюдатель может плавно догонять движение вместо немедленного скачка. См. [движение](../explanation/maps-and-movement.md) и [сетевую модель](../explanation/authority-and-networking/index.md).
- Регрессионный тест хеша сборки размещает настоящие CMake helpers рядом с временным проектом и поддерживает checkout и временный каталог Windows на разных дисках.

### Миграция

- Обновите сервер, управляющие клиенты и наблюдателей вместе. `SendCritterMoveLease` и `CritterMoveLease` расширяют сетевой протокол; маркер совместимости повышен с `0.0.66` до `0.0.68`. Повторно сконфигурируйте и соберите нативные приложения и библиотеки runtime, перепеките обе стороны из одной ревизии исходников. Не обходите проверку совместимости ради смешанных ревизий. Это изменение движения не переименовывает сохраняемые свойства/прототипы и не требует преобразования сохранений.
- Проверьте новые `Network.LinkDelayWindowMs`, `Network.LinkDelayRebaseMs`, `Network.MoveLateCatchUpMinMs`, `Network.MoveLateCatchUpMaxMs` и `Network.MovePlanJoinMaxSteps` во всех затронутых конфигурациях. Смысл прежних настроек сохранён. Ищите точные ключи в исходниках конфигурации; отсутствующий ключ получает документированное значение по умолчанию. Нулевой предел присоединения отключает его.
- Проверьте новые `Client.DirectMoveTraceSteps`, `Client.DirectMoveExtendAheadSteps`, `Client.DirectMoveLeaseSteps`, `Client.DirectMoveLeaseRenewSteps`, `Client.DirectMoveRetargetMinMs`, `Client.DirectMoveRetargetImmediateAngle` и `Client.DirectMoveSlide`. Пределы продления/возобновления должны быть меньше пределов трассы/аренды. Переписывать заданные точки движения и обычные вызовы движения по клику не требуется.
- Проверьте новые `Client.MoveCatchUpRate` и `Client.MoveCatchUpSmoothMaxMs` для воспроизведения движения наблюдателем. Перегенерируйте API скриптов и справочник настроек, скомпилируйте затронутые скрипты; все четырнадцать дополнений — настройки только для чтения, а не изменяемое состояние скриптов.
- Проверьте движение прямо с удержанием направления, повороты, остановку и края препятствий управляющим и наблюдающим клиентами, затем обычные цели по клику и прерывания. Повторите с задержкой, джиттером и зависанием передачи, проверяя истечение аренды и согласование поздних планов. Для диагностики доступна прежняя `Network.MoveSyncTrace`; вне диагностических запусков она должна быть выключена. Проверка поведения и проверка производительности имеют отдельные результаты.
- В копии тестового проекта хеша сборки размещайте три настоящих CMake helper-файла рядом с ним вместо относительного пути через границу дисков. Поведение маркеров в производственной сборке не меняется.
- Перегенерируйте конфигурации MinimalMultiplayer, ContentShowcase и PackagingMatrix их владельцами `generate_config.py`, чтобы включить четырнадцать настроек движения. Реестр нативных тестов включает `Test_LinkDelay.cpp`; проверки двуязычной документации и примеров теперь учитывают две страницы политики версий.
- Потребители поиска документации должны учитывать проверенный `max_bytes` манифеста для каждой локали, повышенный с 1 835 008 до 1 867 776 байт ради полного корпуса движения/настроек и миграции. Состав документов, правила токенов и отказ при превышении лимита сохранены; лимит полного контекста для ИИ не меняется.

## 2026.1.4-dev - 2026-10-04

### Исправлено

- Установка POSIX-обработчиков сбоев и повторное возбуждение сигнала с действием по умолчанию компилируются, когда операции над наборами сигналов в Darwin SDK заданы функциональными макросами. Пять вызовов сохраняют маски, флаги и значения сигналов; прежнее поведение функций в Linux сохранено.

### Миграция

- После обновления ревизии движка пересоберите затронутые нативные цели macOS. API проекта, настройки, сохранённые данные, ABI, протокол и формат ресурсов не меняются, поэтому миграция вызывающего кода и данных не требуется.

## 2026.1.3-dev - 2026-10-04

### Исправлено

- Тест документации конфигурации и инструментов учитывает все 194 обязательных актуальных перевода, включая страницы правил версий и истории изменений. Требования точного списка, отсутствия пропущенных переводов и полной локализации сохранены.
- Оба руководства по переводу документации показывают тот же актуальный список страниц, что и сгенерированная модель локализации.

### Миграция

- Миграция проекта и преобразование данных не требуются: изменяются только документация и ожидания её теста. API игры, настройки, сохранённые свойства, нативный ABI, совместимость сети и форматы ресурсов сохраняют действующие контракты.

## 2026.1.2-dev - 2026-10-04

### Исправлено

- Хранилище сохранённого нативного контекста трассировки стека в macOS теперь вмещает контекст libunwind из SDK. Выравнивание на шестнадцать байт сохранено; остальные поддерживаемые платформы сохраняют прежний размер хранилища.
- Форматирование нативных и управляемых исходников и поясняющие комментарии приведены к действующим проверкам стиля. Английское и русское руководства по отладке описывают границу платформенного контекста.
- Проверки полноты документации учитывают новые страницы правил версий и истории изменений и их нормативные примеры, сохраняя точный список документов и контроль полноты.

### Миграция

- API игры, настройки, сохранённые свойства, протокол, ABI и формат ресурсов не заменяются. Существующие допустимые входные данные и маркеры совместимости выполнения сохраняют смысл, поэтому миграция данных проекта не требуется.
- После обновления ревизии движка повторно сконфигурируйте и соберите нативные цели. Компиляция macOS должна использовать её SDK для проверки утверждения о размере сохранённого контекста; тесты Linux не подтверждают эту ветку macOS. Версия проекта и хеши сборок пакетов/обновления клиента остаются под управлением проекта.

## 2026.1.1-dev - 2026-10-04

### Добавлено

- CalVer движка из `VERSION` проверяется при конфигурации CMake, встраивается в `FO_ENGINE_VERSION` и выводится в логах запуска нативных приложений. `FO_ENGINE_REVISION` содержит SHA Engine и отметку `-dirty` при изменении отслеживаемых файлов отдельно от хеша сборки игрового проекта.
- Ссылка версии в документации открывает эту историю изменений на выбранном языке. Данные навигации и маршрутов, а также данные для ИИ получают версию движка из того же исходного файла.
- Двуязычные заметки и проверки выпуска задают владельца значимых для разработчиков изменений и обязательных инструкций миграции.

### Изменено

- Поддержка только актуального API Engine сохраняет первоначальный смысл существующих значений. Замены удаляют старый API и обеспечивают явные ошибки компиляции/перепекания/валидации и исчерпывающие двуязычные миграции; существующее преобразование сохранённых свойств через `MigrationRule` остаётся узким исключением.
- Каждый опубликованный шаг master увеличивает minor и фиксирует год/дату UTC; релизные линии сохраняют год/major/minor среза и увеличивают patch, используя `-rc` при стабилизации. Правки только документации, CI, тесты и зависимости тоже учитываются.

- Историческая заглушка `2022.1.0.wip` в `VERSION` заменена идентификатором разработки в формате CalVer. Существующие исторические аннотации API `Since` сохраняют прежние значения.

### Миграция

- Ограничение полного контекста увеличено с 2 162 688 до 2 195 456 байт, чтобы включить полные обязательные правила обновления/миграции. Потребители данных документации учитывают объявленный `full_context.max_bytes`, а не фиксированный прежний буфер; включение документов целиком и проверка превышения лимита сохранены.

- Прежняя черновая нотация `YYYY.M.PATCH` заменена. Используйте `YEAR.MAJOR.MINOR-dev` в master и `YEAR.MAJOR.MINOR.PATCH[-rc]` в `release/YEAR.MAJOR`; major — номер линии, месяц записан в дате заметки. Первое принятие политики задаёт `2026.1.1-dev`. Потребители прежнего синтаксиса версии должны принимать эти точные формы и отвергать прежние суффиксы/окончательные трёхпольные версии; общий парсер — `BuildTools/engine_version.py`. Перед обновлением выполните [полный список обновления](../how-to/release/versioning.md#каждое-обновление-master), последовательность среза релиза и запись миграции.

- Политика версий в манифесте документации теперь использует схему версии `3` и объявляет `engine: {scheme: calver, source: VERSION, master_format: YEAR.MAJOR.MINOR-dev, release_format: YEAR.MAJOR.MINOR.PATCH[-rc]}`. Собственные потребители, перегенерирующие эти артефакты, должны включить эту политику и предоставить файл `VERSION` движка. Обновляемая документация по-прежнему соответствует `master`.
- Повторно сконфигурируйте и соберите нативные бинарники, чтобы получить идентификаторы движка. Версия игры, хеши сборок пакетов и обновления клиента, хеш совместимости выполнения, версии ABI и схем ресурсов сохраняют свои контракты; это изменение не требует миграции данных или повышения версии схемы ресурсов.

## Предыдущая история

Поддерживаемый журнал начинается с подключения версии движка. Предыдущая работа доступна в [истории репозитория](https://github.com/cvet/fonline/commits/master/) и [реестре изменений контрактов конкретных ревизий](https://github.com/cvet/fonline/blob/master/Docs/contract-change-dispositions.json). Это свидетельства аудита, а не восстановленная последовательность опубликованных выпусков Engine.
