---
layout: default
title: Конфигурация игрового проекта
locale: ru
document_id: project-configuration
permalink: /Docs/ru/how-to/build/project-configuration.html
---

# Конфигурация игрового проекта
<!-- docs-translation: {"document_id":"project-configuration","locale":"ru","source_path":"Docs/en/how-to/build/project-configuration.md","source_sha256":"dbc8cd805a7f746e9e7aac884e31405441664ec8f19630eabca5407a09882f0e"} -->
Руководство показывает, как embedding project должен создавать `.fomain`,
resource packs и именованные sub-configs. Точная runtime model описана в
[Конфигурация и источники данных](../../reference/settings/configuration-and-data-sources.md), а
актуальные имена встроенных settings приведены в
[generated settings reference](../../reference/script-api/settings.md).

## Проверенные исходные пути

- `Source/Common/Settings.h`
- `Source/Common/Settings.cpp`
- `Source/Common/Settings.inc`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Tools/ConfigBaker.cpp`
- `Source/Client/Updater.cpp`
- `Source/Tests/Test_Settings.cpp`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `Examples/MinimalProject/CMakeLists.txt`
- `Examples/MinimalProject/FOnlineStarter.fomain`
- `Examples/MinimalMultiplayer/CMakeLists.txt`
- `Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain`

## Начните с исполняемого baseline

Для первого headless-запуска используйте структуру
[MinimalProject](../../../../Examples/MinimalProject/README.ru.md), для
client/server игры:
[MinimalMultiplayer](../../../../Examples/MinimalMultiplayer/README.ru.md).
Сохраняйте игровой репозиторий корнем CMake и явно задавайте master config:

```cmake
include(Engine/BuildTools/Init.cmake)

SetOption(FO_MAIN_CONFIG "MyGame.fomain")
SetOption(FO_DEV_NAME "MYGAME")
SetOption(FO_NICE_NAME "My Game")
```

`FO_MAIN_CONFIG` является configure-time project option. Содержимое `.fomain`
задает runtime и baking settings. Не переносите product values в defaults
движка только ради отказа от сопровождения project file.

`Common.ResourcesPath` задаёт каталог ресурсов во время работы программы.
В объявлении указано справочное значение `Resources`. Задайте его в проекте,
поскольку обычные приложения начинают работу с нулевыми значениями настроек.
Серверные пакеты раздают ресурсы клиентам из подкаталога `Client`.
Параметра CMake для этого пути нет.

## Порядок приоритетов

**Запуск без пакета.** Сначала читаются корневые настройки выбранного
`.fomain`. Дальнейший порядок зависит от команды запуска.

| Аргументы запуска | Выбор файла | Выбор подконфигурации |
|---|---|---|
| Оба параметра отсутствуют | Поиск `FO_MAIN_CONFIG` от рабочего каталога вверх | Применяется `Common.UnpackagedSubConfig`, если значение задано |
| Только `-ApplyConfig MyGame.fomain` | Указанный файл | Только корневые настройки, даже если задано `Common.UnpackagedSubConfig` |
| Один или несколько `-ApplySubConfig` | Явно заданный файл либо поиск вверх по каталогам | Подконфигурации применяются по порядку аргументов. Единственное значение `NONE` оставляет корневые настройки без изменений |

**Запуск из пакета.** Выберите профиль при упаковке.
При передаче `-ApplySubConfig` срабатывает `FO_VERIFY_AND_CONTINUE`,
профиль остаётся прежним. Приложение читает строку `Common.ResourcesPath`
из встроенной конфигурации, учитывает переопределение из командной строки
и ищет профиль в `Metadata`. Оно один раз инициализирует настройки из
одного источника.

| Источник | Когда используется | Настройки игры, доступные в `ApplicationInitHook` |
|---|---|---|
| Профиль из ресурсов | Доступен пригодный для запуска профиль | Объявленные значения для этой стороны |
| Встроенный профиль | Необязательная конфигурация ресурсов отсутствует или отдельный клиент пропускает несовместимый профиль до обновления | Вместе с нативными настройками доступны только игровые настройки из `Baking.BootstrapGameSettings` |

Если настройка игры нужна на раннем этапе без ресурсов, включите её в
`Baking.BootstrapGameSettings`. Сборщик проверит, что имя объявлено.
Ограничьте список необходимыми настройками. Во встроенной конфигурации
доступно 40000 байт. Явно указывайте и обязательные нулевые значения.
Сборщик проверяет полноту конфигурации до того, как исключает из профилей
типизированные нулевые значения. Загрузка метаданных не заполняет пропуски
значениями по умолчанию.

**В обоих режимах** затем применяются локальные предпочтения из выбранного
кэша, обычные параметры командной строки и вычисляемые автоматически
настройки. Используйте полные имена, например `DataBase.Storage`.
Если настройка меняется после обновления ресурсов, см. разделы
[Обновление клиента](../../explanation/runtime/client-updater.md)
и [Конфигурация и источники данных](../../reference/settings/configuration-and-data-sources.md).

## Корневые settings

Здесь показан фрагмент проекта на Managed C#. Перенесите нужные ключи в
рабочую конфигурацию, где уже заданы остальные настройки, ключи для сети
и пакеты ресурсов. Записывайте по одному значению в строке.

```ini
Common.GameName = My Game
Common.GameVersion = 0.1.0
Common.Languages = engl russ
Common.ResourcesPath = Resources
Common.CachePath = Cache
Common.PlatformBinariesPath = PlatformBinaries

ManagedScript.ProjectName = MyGame
ManagedScript.MsBuild = dotnet msbuild
ManagedScript.Dirs = Engine/Source/Scripting/Managed/CoreScripts Scripts
ManagedScript.Analyzers = Engine/Source/Scripting/Managed/Analyzers/FOnline.Analyzers.csproj

Network.ServerPort = 4000
Network.WebSocketPort = 4001
ServerNetwork.DisableNetworking = False

Baking.BakeOutput = Baking

DataBase.Storage = Memory
```

Группа настройки определяет, в какие профили она попадает. В клиентском профиле
есть только то, что читает клиент; см.
[Получатели группы](../../reference/settings/configuration-and-data-sources.md#получатели-группы).

Неизвестные имена становятся project custom settings, доступными через
`GetCustomSetting` / `FindCustomSetting`; config baker отмечает каждое как
`Unknown setting <name>`, не прерывая bake, и записывает его только в полный
серверный профиль. Неизвестное имя `Packaging.*` или `Android.*` не попадает ни
в один профиль. Это намеренное поведение для
game-owned configuration, но опечатка в имени built-in setting поэтому может
выглядеть допустимой. Добавляйте focused project test для каждого content ID,
port/profile, prototype name, path или custom setting, влияющего на startup или
gameplay.

Значение настройки Engine с начальным `+` накапливается вместо замены. Strings
добавляются через пробел, vectors получают новые elements, числовые значения
складываются, а booleans используют logical OR. Используйте это осознанно
и проверяйте итоговое значение, не предполагая list-only behavior. У project
custom setting нет типа: `+` отбрасывается, и значение заменяет прежнее.
`Name += value` соединяется только с более ранней строкой той же секции, поэтому
sub-config дополняет значение основной секции записью `Name = +value`. Упаковщик
значений не складывает: настройка, которую он читает, должна содержать значение
целиком, а запись с начальным `+` останавливает упаковку.

`$ENV{NAME}` и `$FILE{path}` разрешаются при чтении authored config, в том числе
во время baking, поэтому конкретные значения могут попасть в generated internal
configs. `$TARGET_ENV{NAME}` и `$TARGET_FILE{path}` остаются directives во время
baking и разрешаются только тогда, когда их читает target application. Для
настроек упаковщика это сам упаковщик: он раскрывает все четыре формы на машине,
где собирается пакет. Не храните credentials в tracked config, используйте target forms для runtime secrets и
следуйте [Security and Secrets](../release/security-and-secrets.md) для command-line,
logging, signing, CI, rotation и artifact boundaries.

## Определение resource packs

Resource pack выбирает inputs, bakers и runtime recipients:

```ini
[ResourcePack]
Name = Protos
InputDirs = Content Maps
IncludePatterns = **
ExcludePatterns = **/Draft/**
Bakers = Proto

[ResourcePack]
Name = Maps
InputDirs = Maps
IncludePatterns = **/*.fomap
Bakers = Map

[ResourcePack]
Name = ServerScripts
InputDirs = Scripts
IncludePatterns = **/*.fos
Bakers = AngelScript
ServerOnly = True

[ResourcePack]
Name = ManagedScripts
InputDirs = Engine/Source/Scripting/Managed/CoreScripts Scripts
IncludePatterns = *
Bakers = Managed
```

Выбирайте backend явно. Pack AngelScript запекает модули `.fos` через `AngelScriptBaker`; pack Managed компилирует настроенные top-level исходники `.cs` и generated API в target-specific assemblies. Managed pack должен включать Engine CoreScripts и проектные исходники из `ManagedScript.Dirs`; согласуйте с той же сборкой настройки analyzers, extra sources/references и generated directory. Полный контракт backend описан в [Скриптах Managed C#](../scripting/managed-csharp.md). Pack с baker `NativeScript` собирает модули `.cppm` и `.ixx` из своих входных каталогов в одну библиотеку на роль; ему нужен `FO_NATIVE_SCRIPTING`, а конфигурация показана в [руководстве по скриптам на Native C++](../scripting/native-cpp.md). В одной сборке можно включить несколько backends.

Допустимые fields:

| Field | Значение |
|---|---|
| `Name` | Обязательная identity pack и generated resource entry |
| `ConfigDir` | Вычисляемый каталог владеющего config для разрешения относительных inputs; в секции не задаётся |
| `InputDirs` | Разделенные пробелами каталоги относительно owning config |
| `InputFiles` | Разделенные пробелами explicit files, также относительно config |
| `IncludePatterns` | Необязательный input glob allowlist |
| `ExcludePatterns` | Необязательный input glob denylist |
| `Bakers` | Разделенные пробелами имена bakers |
| `ServerOnly` | Создать только server resource entry |
| `ClientOnly` | Создать только client resource entry |
| `MapperOnly` | Создать только mapper resource entry |

Не более одного side-only flag может быть true. Без flags pack поставляется
server и client. Mapper-only packs отделены. `RecursiveInput` встречается в
старых project files, но не является текущим field `ResourcePackInfo` и
игнорируется: каждый input directory монтируется рекурсивно, а пустой
`IncludePatterns` выбирает все files, поэтому удалите этот key.

Разделяйте packs, если различаются ownership, release cadence, side visibility
или update policy. Не используйте pack order как скрытую систему gameplay
overrides: duplicate resource identities требуют явной project policy и test.

## Добавление именованных sub-configs

Sub-configs являются reviewed overlays для launch mode:

```ini
[SubConfig]
Name = LocalDev
DataBase.Storage = Memory
ServerNetwork.DisableNetworking = False
Render.BackendDebug = True

[SubConfig]
Name = TutorialSmoke
Parent = LocalDev
Tutorial.Automation = True
Window.Hidden = True
Render.NullRenderer = True
Audio.DisableAudio = True
```

Имена `Parent` должны ссылаться на более ранние sub-config sections. Несколько
parents применяются слева направо: поздние parents переопределяют ранние по key,
затем побеждает дочерняя section. Launch может передать несколько
`-ApplySubConfig`, они применяются в command-line order.

Используйте `-ApplySubConfig NONE` для generation/baking commands, которые
должны читать только master config. BuildTools делает это для
`CompileAngelScript`, `CompileManagedScripts`, `BakeResources` и `ForceBakeResources`.

Держите sub-configs узкими:

- environment modes выбирают infrastructure и diagnostics;
- tests выбирают deterministic fixtures и headless behavior;
- scenes выбирают startup content;
- release modes выбирают product-safe settings;
- secrets не находятся в sub-configs.

## Проверка изменения конфигурации

1. Повторите configure embedding project, если изменились CMake options или
   main config path.
2. Выполните `CompileAngelScript` и/или `CompileManagedScripts` для каждого включённого backend, чьи script inputs, generated API, analyzers или metadata изменились.
3. Выполните `BakeResources`; используйте `ForceBakeResources` после изменения
   pack membership, baker selection, include/exclude patterns, language sets или
   migration rules.
4. Запустите самый узкий sub-config, использующий измененный setting.
5. Проверьте startup logs на `Apply config`, `Apply sub config`, unknown/missing
   files, skipped languages, missing bakers и side resource entries.
6. Выполните project test, разрешающий custom settings и content-backed references.
7. Один раз выполните build/package, если изменилась internal config или
   composition runtime resource entries.

Два примера показывают разные способы работы с настройками. Один раз
выполните инструкции по созданию ссылки `Engine/` в каждом нужном примере.
После правок запускайте проверку из корня соответствующего примера.

- [MinimalProject](../../tutorials/first-project.md) использует небольшой
  написанный вручную файл для запуска сервера без пакета.
- [MinimalMultiplayer](../../tutorials/first-client.md) создаёт полный профиль
  из `generate_config.py` и объявлений движка. Перед проверкой упакованного
  профиля проверьте результат запуска генератора с `--check`.

## Частые ошибки

| Симптом | Причина | Восстановление |
|---|---|---|
| `Config file not found` | Поиск вверх по каталогам не нашёл `FO_MAIN_CONFIG` | Запустите процесс из дерева проекта или укажите `-ApplyConfig` |
| `Config not found` | Ошибка в явном пути к файлу | Проверьте путь относительно рабочего каталога процесса |
| `Sub config not found` | Опечатка в имени или section не загружена | Проверьте порядок/имя section и примененный master config |
| `Parent sub config not found` | Parent расположен позже или отсутствует | Переместите parent перед child или исправьте имя |
| `Resource pack name not specified` | Отсутствует `Name` | Добавьте уникальное pack name |
| `Setting is refused` | Имя [упразднено или принадлежит настройке только для чтения](../../reference/settings/configuration-and-data-sources.md#настройки-только-для-чтения-и-упразднённые-имена) | Сделайте то, что говорит сообщение |
| `Setting does not accept this word` | Значения нет в [списке настройки](../../reference/settings/configuration-and-data-sources.md#значения-из-списка) | Напишите одно из допустимых слов |
| Сторона получает неожиданный pack | Side-only flag отсутствует или неверен | Разделите packs и проверьте generated resource entries |
| Incremental bake сохраняет старый output | Изменился pack membership или baker | Выполните `ForceBakeResources` и удаляйте только документированные disposable outputs |
| Built-in setting выглядит проигнорированным | Победил более поздний sub-config/local config/CLI/auto layer | Проверьте полную precedence chain |
| Опечатка стала custom setting | Unknown names намеренно принадлежат проекту; bake только пишет в журнал `Unknown setting` | Добавьте settings/content validation test |

## Дисциплина обновлений

При обновлении Engine или embedding project проверяйте изменения
`Settings.inc`, `Settings.cpp`, `ApplicationInit.cpp`, BuildTools project
options, baking stages и диапазона project `.fomain`. В том же change обновляйте
руководство, project config, tests и generated references, если изменились
precedence, fields, defaults, pack routing или launch profiles.

<a id="optional-native-components"></a>
## Опциональные native-компоненты

Перечислите используемые компоненты через `SetOptionValues` до `StartProjectGeneration`. Каждая опция — BOOL, по умолчанию OFF, с числовым дефайном 0/1. Общего списка выбора нет. Исходники и Engine-заголовки регистрируются и подключаются всегда; опциональное содержимое закрыто guards внутри файлов.

```cmake
SetOptionValues(
    FO_DATABASE_SQLITE ON
    FO_DATA_SOURCE_DAT ON
    FO_IMAGE_FRM ON)
```

| Опция | Роль и зависимость |
| --- | --- |
| `FO_DATA_SOURCE_DAT` | Common; DAT 2.0/2.1 и zlib |
| `FO_DATA_SOURCE_ZIP` | Common; внешние ZIP/BOS и bundled minizip |
| `FO_DATABASE_JSON` | Server; обычный JSON, существующая JSON-зависимость |
| `FO_DATABASE_SQLITE` | Server; SQLite и CBOR, без BSON |
| `FO_DATABASE_MONGO` | Server; mongoc и libbson |
| `FO_IMAGE_FRM` | Baker; FRM и FRx, Fallout-палитра под guard |
| `FO_IMAGE_RIX`, `FO_IMAGE_ART`, `FO_IMAGE_SPR` | Baker; отдельные legacy importers |
| `FO_IMAGE_ZAR`, `FO_IMAGE_TIL` | Baker; независимые importers и общий decoder под guard |
| `FO_IMAGE_MOS`, `FO_IMAGE_BAM` | Baker; отдельные legacy importers |
| `FO_AUDIO_ACM` | Baker; декодер Interplay ACM, встроенный кодировщик Ogg Vorbis |

Memory обязательна в Server; для Baker обязательны PNG/TGA/FOFRM и libpng, а для аудио — WAV/Ogg и Vorbis/Ogg. Embedded/APK сохраняют minizip при внешнем ZIP OFF. Stock client читает baked sprites и Vorbis-аудио без импортёров исходников и драйверов БД.

Старые `FO_DISABLE_MONGO`/`FO_DISABLE_SQLITE` завершаются ошибкой; удалите их из кеша/окружения и выберите положительные опции.

`SetOptionValues` и `SetOption` отвергают имя `FO_`, которое не является объявленной опцией, поэтому опечатка в имени компонента останавливает configure на стадии Init, а не оставляет компонент выключенным:

```text
SetOptionValues: FO_DATABASE_SQLLITE is not a declared option. Check the name against the CMake option reference; project variables need a prefix other than FO_
```

Снятые имена отвергаются прямо в вызове с указанием замены; их перечисляет раздел [Устранение неполадок настройки проекта](../../troubleshooting/setup.md#опечатка-или-снятая-опция-останавливает-configure).

<a id="baking-configuration-fingerprint"></a>
## Отпечаток конфигурации бейкинга

Объявление опции регистрирует её тип и влияние на бейкинг. `BAKING` в `DeclareBoolOption`/`DeclareValueOption` или в начале группы `Declare*Options` включает опции в `FO_BAKING_CONFIG_HASH`. Опции без отметки исключаются; [справочник опций](../../reference/cmake/options.md) показывает каждое решение.

Хеш учитывает идентичность проекта и выбор конфига, геометрию, лимиты моделей/эффектов, 3D, частицы, scripting backend и импортеры архивов/изображений/аудио. Провайдеры БД, диагностика, allocator, пути вывода и выбор native-целей не инвалидируют ресурсы.

CMake считает SHA-256 непосредственно перед генерацией кода, после предыдущих стадий и Codegen Pre hook. Имена сортируются, BOOL нормализуются в 0/1, границы строк сохраняются. Новые отмеченные проектные опции включаются автоматически; завершите их настройку до потребления значений в `SetupCodeGeneration`.

Baker пишет `Resources.baking-config-hash` и поле отчёта `bakingConfigHash`. Отсутствие/изменение отпечатка очищает устаревшие outputs и требует full bake независимо от `FO_BUILD_HASH`; прежние значения допускают incremental bake. Оба маркера удаляются до работы и записываются лишь после успешного запекания ресурсов. До упаковки повторите configure/build/bake.
