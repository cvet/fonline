---
layout: default
title: Руководство по дереву исходного кода
locale: ru
document_id: source-tree
permalink: /Docs/ru/contributing/source-tree/
---
<!-- docs-translation: {"document_id":"source-tree","locale":"ru","source_path":"Docs/en/contributing/source-tree/index.md","source_sha256":"498b91d9561438c07dd8139962747169c46cff9ccb57d7aa70078645ed522e42"} -->
# Руководство по дереву исходного кода

Это руководство объясняет, откуда начинать навигацию по `Source/`. Оно дополняет краткий [Source README](../../../../Source/README.ru.md).

## Быстрая маршрутизация

- Изменение запуска executable или target entrypoints: `Source/Applications/` и [Applications](../../reference/applications.md).
- Изменение низкоуровневой platform/utilities: `Source/Essentials/`.
- Изменение общих entity/property/map/config/network primitives: `Source/Common/`.
- Изменение client-side runtime или views: `Source/Client/`.
- Изменение authoritative world/server behavior: `Source/Server/`.
- Изменение scripting integration или видимых скриптам native methods: `Source/Scripting/`.
- Изменение developer tools, baking, Mapper или viewers: `Source/Tools/`.
- Изменение абстракции application/window/rendering: `Source/Frontend/`.
- Поиск примеров поведения или regression coverage: `Source/Tests/`.

Сначала переходите в каталог-владелец. Перед указанием конкретного файла,
helper или target проверяйте его точное написание в текущем inventory исходного
кода: соседние имена backend и сгенерированные проектом executable нельзя
использовать как шаблоны.

Для developer tools различайте реализацию baker в `Source/Tools/` и управление
его сборкой. Восстановление отсутствующих сгенерированных файлов и зависимостей
codegen принадлежит `BuildTools/cmake/stages/Codegen.cmake` и
`BuildTools/cmake/helpers/EnsureCodegenOutputs.cmake.in`, а не runtime baker или
Mapper. Для этой границы используйте [BuildTools pipeline](../../reference/cmake-and-buildtools/pipeline.md);
при изменении поведения bake меняйте владельца самого native tool.

<a id="native-module-layout"></a>

## Оформление нативных модулей

Публичный native-модуль, чей заголовок используется другими единицами трансляции,
оформляется соседней парой `Name.h` + `Name.cpp`. Оба файла регистрируются у владельца
в [`EngineSources.cmake`](../../../../BuildTools/cmake/stages/EngineSources.cmake),
[`CoreLibs.cmake`](../../../../BuildTools/cmake/stages/CoreLibs.cmake) или у целевого
приложения в [`Applications.cmake`](../../../../BuildTools/cmake/stages/Applications.cmake).
Общие пассивные данные и константы сохраняют опорный `.cpp`, как в паре
`ResourceDefaults.h` + `ResourceDefaults.cpp`. Вспомогательные шаблонные, constexpr
и агрегирующие заголовки допускают рассмотренные header-only исключения.

Единицам реализации без внешнего интерфейса заголовок не нужен. Удаляйте заголовки,
подключаемые только собственным `.cpp`; не создавайте пустые файлы, обёртки над общим
заголовком или повторные объявления generated script API ради формальной пары.
Реализации рендереров, транспортов, script bindings и точек входа могут состоять
только из `.cpp`. Списки исходников внутри владеющей цели сохраняются безусловными,
а числовые feature guards размещаются внутри опциональных модулей.

После добавления или переноса модулей запускайте `python3 BuildTools/check_native_modules.py`.
Он проверяет регистр имён пар и регистрацию у владельцев списков исходников, включая
алиас каталога AngelScript и библиотечные цели приложений. `.cpp` без заголовка тоже
обязан быть зарегистрирован. Комментарии и диагностические строки не регистрируют
исходники. Рассмотренные header-only исключения и особые точки входа/шаблоны задаются
точными путями и непустыми причинами в
[`NativeModuleExceptions.json`](../../../../BuildTools/NativeModuleExceptions.json),
версия схемы `Version = 1`. Устаревшие записи, шаблоны путей, повторные ключи и
исключения для полных пар запрещены. Два `Source/Common/*.template.cpp` являются
входными шаблонами генерации, а не компилируемыми модулями. Эффективную конфигурацию
CMake проверяют сборки соответствующих платформ.

Первый include заголовка — `#include "Common.h"`. `.cpp` начинает список include
с соседнего одноимённого заголовка с точным регистром, если тот существует, иначе
с `Common.h`. Этот include отделяется от следующего содержимого пустой строкой.
Если он единственный и стоит в конце файла, дополнительная пустая строка не нужна.
Лицензия и `#pragma once` могут предшествовать ему; условия препроцессора не меняют
лексический порядок include. Bootstrap-заголовки не могут подключать `Common.h`:
сам `Source/Common/Common.h`, заголовки непосредственно в `Source/Essentials/` и
`Source/Common/ImGuiExt/ImGuiConfig.h` сохраняют свой порядок зависимостей.
ImGui подключает конфигурацию через `IMGUI_USER_CONFIG`; отсутствие буквального
локального include не означает, что такой заголовок не используется.

Native-файл заканчивается ровно одним переводом строки: `text\n` или `text\r\n`.
Отсутствие EOL, пробелы в конце и дополнительные пустые строки EOF запрещены.
Formatter, layout-валидатор и обычная проверка Git whitespace следуют одной конвенции.

Вместе с проверкой модулей запускайте `python3 BuildTools/check_native_source_layout.py`.
Он рекурсивно проверяет собственные `.h/.cpp` в `Source/`, кроме двух шаблонов
генерации, и игнорирует ложные директивы в комментариях и строковых литералах.
Ошибочная или пустая область возвращает ненулевой код. Расширения проекта проверяются
с `--root <project> --source-dir SourceExt --shallow`, чтобы исключить вложенные
импортированные библиотеки. Generated build output и `ThirdParty/` не входят в
authored scope. Оба валидатора и их регрессии обязательны в CI. Также проверяются
`--source-dir Examples` и `--source-dir BuildTools/validation-project`.

`Examples/NativeExtensionSample/SourceExt/NativeExtensionCore.h` принадлежит
самостоятельной C++-библиотеке, собираемой без заголовков Engine: он сохраняет
стандартную библиотеку и не должен подключать `Common.h`. Её отдельный
`Tests/NativeExtensionCoreTest.cpp` начинается с `NativeExtensionCore.h`. Эти точные
границы проверяются явно из корня Engine и из корня собственного репозитория примера
(`--root Examples/NativeExtensionSample --source-dir SourceExt --shallow`); серверное
расширение следует обычным правилам cpp-only.

## Проверка нативных комментариев

`check_native_source_layout.py --comments` добавляет к проверке оформления правила
комментариев из [инструкций агентам движка](../../../../AGENTS.md). Без `--comments`
вывод и код возврата не меняются, поэтому существующие запуски продолжают работать.

| Правило | Что сообщает |
| --- | --- |
| `comment-length` | Комментарий длиннее двух строк прозы. Соседние комментарии `//` на отдельных строках образуют один комментарий; его завершают тег `///@`, код или пустая строка. Строки-разделители и метки `// field: ...`, совпадающие с layout следующего `///@ ExportValueType`, не считаются. |
| `comment-bookkeeping` | Идентификатор трекера (`#1234`, `issue 42`, `PROJ-1234`), дата, отметка версии или выпуска (`since v1.2`, `added in 2026.1.4`), строка автора, историческая заметка (`the old implementation`) или результат замера (`2x faster`, `benchmarked at 3 ms`). Стандартные имена вроде `UTF-8`, `SHA-256` и `ECMA-335` идентификаторами трекера не считаются. |
| `comment-period` | Завершающее предложение, которое оканчивается точкой, включая комментарии в конце строки кода. Предыдущие предложения сохраняют пунктуацию, а многоточие точкой не считается. |

Лицензионные заголовки, закомментированный код, директивы `clang-format`, `NOLINT`
и `ReSharper` и встроенные пометки `/*name*/` исключены. Объясняет ли комментарий
намерение, а не пересказывает код, по-прежнему решает ревью.

CI движка запускает правила с baseline, где оставшиеся находки в движке записаны
с причиной в каждой строке; счётчики могут только уменьшаться:

```bash
python3 BuildTools/check_native_source_layout.py --comments --comment-baseline BuildTools/audit_baselines/native_comments.tsv
```

Проект проверяет свои расширения со своим baseline, потому что пути в baseline
отсчитываются от проверяемого корня:

```bash
python3 Engine/BuildTools/check_native_source_layout.py --root . --source-dir SourceExt --shallow --comments --comment-baseline Tools/QualityBaselines/native_comments.tsv
```

`--write-comment-baseline <file>` записывает текущие счётчики с пустыми причинами;
их нужно заполнить, прежде чем файл загрузится. `--comments-report-only` печатает
находки и завершается ошибкой только при нарушениях оформления. Формат baseline
общий со скриптовыми проверками и описан в руководстве
[Проверка скриптовых привязок и гигиены AngelScript](../../how-to/project/script-and-binding-checks.md#baseline-и-храповик).

## `Source/Applications/`

Содержит точки входа приложений и библиотек. Примеры включают client, варианты server, Mapper, animation/particle/geometry viewers, baker, AngelScript compiler, Managed script baker и обёртки testing app. `NativeScriptLinkedLibrary.cpp` — точка входа статически слинкованной библиотеки нативных скриптов. Wiring build targets находится в `BuildTools/cmake/stages/Applications.cmake`.

См. [Applications](../../reference/applications.md).

## `Source/Essentials/`

Низкоуровневые переиспользуемые primitives. Текущие файлы охватывают logging, core helpers, compression, containers, serialization, filesystem, exception handling, memory system, sockets, platform helpers, stack traces, string utilities, strong types, time helpers и worker threads.

Этот слой не должен получать game-specific rules. Он обязан оставаться пригодным для каждой runtime side.

## `Source/Common/`

Общий runtime code для client/server/tools/scripts. Основные области:

- База движка и общая настройка: `EngineBase.*`, `Common.*`.
- Entities/properties/prototypes: `Entity.*`, `EntityProperties.*`, `EntityProtos.*`, `Properties.*`, `ProtoManager.*`.
- Карты и движение: `MapLoader.*`, `Geometry.*`, `Movement.*`, `PathFinding.*`, `LineTracer.*`.
- Сетевые примитивы: `NetBuffer.*`, `NetworkUdp.*`, `RemoteCall.*` и общий для сервера/клиента разбор списка файлов updater в `UpdateDescriptor.*`.
- Защита канала: `SecureChannel.*` поверх `NoiseProtocol.*`; см. [авторитет и сеть](../../explanation/authority-and-networking/).
- Общий для приложений host агентского интерфейса: `AgentHost.*`; см. [Agent Protocol](../../how-to/agent-protocol.md).
- Конфигурация и данные: `ConfigFile.*`, `DataSource.*`, `ResourcePack.*`, `ResourceIndex.*`, `FileSystem.*`, `CacheStorage.*`.
- Общие presentation metadata и resources: `AnimationInfo.*`, `ModelBounds.*`, `ResourceDefaults.*`, `SpriteResource.*`.
- Script bridge: `ScriptSystem.*`.

Если изменение переиспользуемо и общее для client и server, оно, вероятно, начинается здесь.

## `Source/Client/`

Client-side runtime и presentation-facing state. Он включает client startup/composition, connection handling, resource management, views для critters/items/maps/locations/player state, sprite/model/effect/font managers, render targets и варианты network-client transport. Polygonal sprite submission принадлежит `DefaultSprites.*`; автоматическая проекция model frame/view изолирована в `ModelSpriteLayout.*`. Привязка TrueType-лиц, шрифт по умолчанию, glyph sheets, measurement, wrapping и glyph drawing проходят через `FontManager.*`, `FontRasterizer.*` и [Font Format](../../how-to/content/font-format.md).

Чистая математика накопления дельт, проекции цикла, переноса фазы, выбора кадра и визуальной компенсации находится в `AnimationMovement.*`; `CritterHexView.*` владеет выбранным листом, контекстом движения и жизненным циклом привязки.

Не помещайте authoritative решения game state в client без документированного server contract и validation.

## `Source/Server/`

Authoritative runtime. Он включает server startup/composition, players, critters, items, maps, locations, entity managers, data validation, database backends, варианты network-server transport, server connections, пул рабочих потоков (`WorkerPool.*`), блокировки сущностей (`EntitySync.*`), хуки видимости (`ServerHooks.*`) и поддержку updater backend.

Вопросы persistence, validation и authoritative entity lifecycle обычно начинаются с server behavior.

Тем, что держит узел [сети серверов](../../explanation/runtime/server-network.md), владеют три модуля. `NodeProtocol.*` решает, какой запрос к базе будет следующим и что значит ответ; ни база, ни потоки ему не нужны. `ServerNode.*` выполняет эти запросы, отвечает движку и отдаёт части мира и роли в фоне; на одиночном сервере запросов он не делает. `NodeDirectory.*` владеет файлом блокировки и файлом токенов в каталоге узла.

## `Source/Scripting/`

Script integration и регистрация видимых скриптам native methods. `AngelScript/`, `Managed/` и `Native/` содержат три backend. `Managed/` также владеет C# CoreScripts, analyzers, runtime hosting и backend tests. `Native/` владеет C-границей, SDK модулей, манифестом роли и хостом библиотек опционального backend на модулях C++20. Файлы регистрации methods сгруппированы по runtime side и entity type: common/client/server global methods и critter/item/map/player methods. Начинайте с [Scripting](../../explanation/scripting-runtime/) и переходите к [Скриптам Managed C#](../../how-to/scripting/managed-csharp.md), [Нативным скриптам C++](../../how-to/scripting/native-cpp.md) или [Стилю AngelScript и рефакторингу](../../how-to/scripting/style-and-refactoring.md) для выбранного backend.

При изменении nullable script/native signatures используйте [Nullability](../../../Nullability.md).

## `Source/Tools/`

Developer и build-time tools. Текущие tool files включают baker classes,
audio/config/effect/image/map/metadata/model/particle/proto/script/text bakers, Mapper, AnimationViewer,
ParticleViewer, GeometryViewer и размещённый в Mapper SPARK particle editor. В текущем дереве
нет generic Editor или реализации AssetExplorer.

Cross-baker reporting принадлежит `BakingReport.*`. Polygonal 2D geometry
изолирована в `SpriteMeshing.*`, а model animation bounds вычисляются
`ModelBoundsCalculator.*`; их container integration остаётся в соответствующих
image/model bakers.

Документация build/resource pipeline должна ссылаться на эти файлы и вызывающий их CMake stage, а не делать выводы из имён приложений.
Particle authoring имеет отдельный `ParticleBaker`: работу с `.spark`/`.spk`, `.efkproj`/`.efk`, backend options, SPARK registry/editor, Effekseer compilation, measured bounds, runtime framing и client integration направляйте в [Particle Format](../../how-to/content/particle-format.md).
Сфокусированная проверка critter animation и baked particles проходит через
[просмотр анимации и частиц](../../how-to/tools/animation-particle-viewers.md).
У TrueType-лиц также нет отдельного baker: raw-copy settings направляйте через `RawCopyBaker`, а привязку лиц и text layout через [Font Format](../../how-to/content/font-format.md). Bitmap fonts — авторские источники вне Engine и любого resource pack (оригиналы поставляемых лиц лежат в репозитории `fonline-historical-stuff`), которые `BuildTools/bitmap_font_to_ttf.py` преобразует в лица.

## `Source/Frontend/`

Абстракция application и rendering. Содержит варианты `Application*.cpp` и rendering backends Direct3D, OpenGL, Vulkan, SDL_GPU и null, а также общие rendering interfaces.

Этот слой относится к запуску native client, headless modes, testing, Web и Android platform notes.

## `Source/Tests/`

Тесты являются исполняемой базой знаний для многих подсистем движка. Имена файлов сгруппированы по подсистеме (`Test_Geometry.cpp`, `Test_NetBuffer.cpp`, `Test_DataBase.cpp`, `Test_AngelScript*.cpp`, `Test_ManagedScript*.cpp`, `Test_NativeScripting.cpp` и т. д.). При добавлении новых категорий расширяйте [Source/Tests README](../../../../Source/Tests/README.ru.md) и сверяйте [Testing](../../../Testing.md) с текущим runner и generated targets.

## Антипаттерны навигации

- Не выводите target names из одного встраивающего проекта и не документируйте их как универсальные имена движка.
- Не помещайте game-specific behavior в документацию движка, если оно явно не помечено как пример.
- Не описывайте generated output как hand-authored source.
- Не превращайте source-tree README в большие руководства; используйте тематические страницы `Docs/` и ссылки на них.

## Соседние опциональные модули

`Common/DataSource-*`, `Server/DataBase-*`, `Tools/ImageBaker-*` и `Tools/AudioBaker-*` — соседние `.h/.cpp` под внутренними числовыми guards, с безусловной регистрацией/includes. Координаторы сохраняют dispatch; `ImageImport` владеет frames/context, `DataBaseSerialization` — JSON/CBOR, Mongo — BSON. `Server/DataBase` владеет очередью записи и договором хранилища, `Server/DataBaseRecoveryLog` — файлами восстановления, `Server/IdSequence` — блоками номеров сущностей, взятыми из хранилища. [Выбор компонентов](../../how-to/build/project-configuration.md#optional-native-components) перечисляет модули, роли и зависимости.
