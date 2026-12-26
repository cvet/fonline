---
layout: default
title: Работа с генерируемым содержимым
locale: ru
document_id: generated-content-workflow
permalink: /Docs/ru/how-to/build/generated-content.html
---

# Работа с генерируемым содержимым
<!-- docs-translation: {"document_id":"generated-content-workflow","locale":"ru","source_path":"Docs/en/how-to/build/generated-content.md","source_sha256":"9d433fc9d631bfc5109fef6b5c6ef5b9c11262471fbd88d0bb0959688e9ce8e9"} -->
После изменений Engine/игры перегенерируйте результаты из авторитетных источников; проверяйте их без ручного редактирования.

## Проверенные исходные пути

- `BuildTools/Init.cmake`
- `BuildTools/cmake/ProjectInterface.json`
- `BuildTools/cmake/stages/Codegen.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/codegen.py`
- `BuildTools/docs_metadata.py`
- `BuildTools/docs_contract_diff.py`
- `BuildTools/docs_validate.py`
- `Source/Tools/MetadataBaker.cpp`
- `Examples/MinimalProject/CMakeLists.txt`
- `Examples/MinimalMultiplayer/CMakeLists.txt`
- `Source/Tools/NativeScriptBaker.cpp`

## Сначала классифицируйте результат

Определите, что вы изменили и какой инструмент читает эти данные.
Работайте из **корня игры** с настроенным каталогом сборки нужного пресета.
В командах ниже замените `<build-dir>` этим путём и выберите конфигурацию
своего проекта (в уроках используется Release).

| Изменение | Что проверить сначала | Дальнейшие действия |
|---|---|---|
| Параметр CMake, зарегистрированный исходник C++ или `ExportMethod` | Каталог `GeneratedSource/` в дереве сборки CMake, в том числе `EngineConfig.gen.h` и привязки для ролей | Пересоберите затронутые нативные цели и скрипты. [MinimalProject](../../tutorials/first-project.md) проверяет весь путь вызова серверного метода |
| Свойство или удалённый вызов в скрипте | Метаданные нужных ролей из `MetadataBaker` | Перекомпилируйте скрипты для включённых языков, соберите ресурсы обеих сторон вместе, проверьте необходимость миграции и запустите сценарий взаимодействия |
| Прототип, карта или локализованная строка | Результат нужного сборщика в `Baking.BakeOutput` | Проверьте использование в игре. [Смена названия](../../tutorials/first-content.md) меняет пакет текстов даже при неизменном идентификаторе предмета |
| Профиль упаковки или поставляемая среда выполнения | Выбранная конфигурация, пакеты ресурсов и двоичные файлы платформы в [дистрибутиве](../release/packaging.md) | Запустите клиент и сервер из пакета на целевой платформе |
| Документация движка | Модели и справочники по исходникам, затем навигация, поиск и файлы публикации | Запустите [проверки документации](../../contributing/documentation/) из **корня движка** |

Каталог сборки и каталог результатов могут различаться. Стандартные цели
компиляции скриптов и сборки ресурсов запускаются в `FO_OUTPUT_PATH`.
Относительный путь `Baking.BakeOutput` отсчитывается оттуда, а пути входных
файлов пакетов — от каталога их конфигурации. В `MinimalMultiplayer` задано
`FO_OUTPUT_PATH` равным каталогу сборки CMake. В Linux готовые ресурсы
находятся в `Build/linux/Baking`. Кэш запущенного приложения не заменяет
результаты сборки.

<figure class="docs-diagram">
<picture>
<source media="(max-width: 700px)" srcset="../../../assets/diagrams/generated-content-pipeline-mobile.svg">
<img src="../../../assets/diagrams/generated-content-pipeline.svg" alt="Диаграмма конвейера из четырех столбцов. Авторитетные входы движка и игры поступают в конфигурацию CMake и генерацию кода, затем в компиляцию native-кода и scripts вместе с resource baking, далее в runtime и contract validation и, наконец, в generated documentation, search, AI delivery и проверенный release diff." loading="lazy">
</picture>
<figcaption>Выполняйте регенерацию слева направо. Delivery artifacts используют модели и hashes предыдущих этапов, поэтому зеленый итоговый gate имеет смысл, только когда configure, compile, bake и focused validation уже успешно завершены.</figcaption>
</figure>

## Configure и генерация native-исходников

Полные конфигурации примеров в `Examples/MinimalMultiplayer`,
`Examples/MechanicsSandbox`, `Examples/ContentShowcase` и
`Examples/PackagingMatrix` создаются из
`Source/Common/Settings.inc`. После изменения настроек Engine выполните
`python generate_config.py` в каждом каталоге и включите полученные изменения
`.fomain`. Проверьте каждый результат через `python generate_config.py --check`
и запустите `python BuildTools/tests/test_docs_examples.py` из корня Engine
перед упаковкой или подготовкой этих примеров.

Embedding project вызывает staged BuildTools pipeline:

```cmake
StartProjectGeneration()
RegisterProjectOptions()
AddThirdPartyLibraries()
RegisterEngineSources()
SetupCodeGeneration()
BuildCoreLibraries()
BuildApplications()
SetupScriptsAndBaking()
BuildPackages()
FinalizeProjectGeneration()
```

`SetupCodeGeneration()` регистрирует нативные исходники, шаблоны, настройки и входы генератора.
Нативные цели, компиляция скриптов и запекание ресурсов зависят от общей цели `CodeGeneration`.
Если входы актуальны, сборка проверяет наличие выходных файлов и пропускает генерацию C++ API.
`ForceBakeResources` принудительно запускает преобразование ресурсов. Чтобы заново
сгенерировать нативные файлы, перед сборкой потребителей выполните
`cmake --build <build-dir> --config RelWithDebInfo --target ForceCodeGeneration`.

Повторите configure после изменения CMake options, source registration, stage
hooks, generated templates или Engine pin. Соберите самый узкий target, который
компилирует затронутый generated source.

`VERSION` инвалидирует configure/codegen и задаёт CalVer `FO_ENGINE_VERSION` с точной `FO_ENGINE_REVISION` в `EngineConfig.gen.h` отдельно от хеша проекта. См. [правила версий](../release/versioning.md) и [историю изменений](../../reference/changelog.md).

Git HEAD/ref проекта отслеживаются независимо от Engine, включая packed refs и worktrees. Следующая сборка обновляет `FO_BUILD_HASH`; маркеры Baker используют эту скомпилированную identity, а не более поздний source hash. Для архивов исходников сохраняется случайный hash.

## Компиляция scripts

Для AngelScript-проектов:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target CompileAngelScript
```

До компиляции форматируйте authored scripts через wrapper из
[Стиль AngelScript и рефакторинг](../scripting/style-and-refactoring.md). Ошибка generated `.fos`
исправляется во владеющих metadata, generator или authored source с последующей
регенерацией; derived file не является целью ручного редактирования.

BuildTools вызывает generated ASCompiler с параметрами:

```text
-ApplyConfig <project .fomain> -ApplySubConfig NONE
```

Так проверяется master project contract, а не удобный development overlay.
Проект может добавлять focused script/test targets, но master compile route
должен оставаться зеленым.

Для проектов Managed C#:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target CompileManagedScripts
```

`ManagedScriptBaker` следует за `CodeGeneration`, генерирует target API/`.gen.csproj`/`.gen.sln` и компилирует assemblies без полного bake. Поставка всё равно требует `BakeResources`/`ForceBakeResources`: baker `Managed` упаковывает target assemblies и `ManagedRuntime/`. Исправляйте generated C# во владеющих native metadata, config, CoreScripts, analyzer или baker и повторяйте генерацию; см. [Managed C#](../scripting/managed-csharp.md).

Для проектов Native C++ отдельного target компиляции нет. Baker `NativeScript` выполняется во время `BakeResources`, записывает CMake-проект в `NativeScript.GeneratedDir` и собирает по одной библиотеке на роль. Executable, к которому такая библиотека прилинкована статически, нужно пересобрать после bake; см. [Скрипты на Native C++](../scripting/native-cpp.md).

## Baking ресурсов

Сначала выполните обычный incremental route:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target BakeResources
```

Используйте forced route, когда изменился input graph:

```bash
cmake --build <build-dir> --config RelWithDebInfo --target ForceBakeResources
```

Forced bake нужен после изменения:

- resource-pack directories, explicit files, include/exclude patterns,
  recipients или baker lists;
- baker behavior или baked binary schema;
- language set/order или text fallback policy;
- prototype/map migrations или identity rules;
- generated metadata tags, entity/property layouts, remotes, enums,
  fixed/value/ref types;
- output paths или platform binary composition;
- incremental-cache bug или пропущенной dependency.

Не удаляйте регулярно весь workspace. Сохраняйте logs и failed outputs
достаточно долго для диагностики ownership, затем удаляйте только
документированные disposable directories.

## Понимание metadata outputs

`MetadataBaker` разбирает project script tags и создает side-specific metadata,
например:

```text
Baking/Metadata/Metadata.fometa-server
Baking/Metadata/Metadata.fometa-client
Baking/Metadata/Metadata.fometa-mapper
```

После успешной сборки ресурсов [Minimal Multiplayer](../../tutorials/first-client.md)
в Linux выполните команду из корня примера. Она документирует парные вызовы.

```bash
python3 Engine/BuildTools/docs_metadata.py \
  --metadata Build/linux/Baking/Metadata/Metadata.fometa-server \
  --metadata Build/linux/Baking/Metadata/Metadata.fometa-client \
  --write
```

В исходном примере ожидается шесть вызовов. Файлы
`Docs/generated/project-remote-calls.json` и `Docs/generated/project-remote-calls.md`
принадлежат проекту. Повторите команду с `--check` вместо `--write` для
проверки актуальности. В другом проекте подставьте реальные пути к
метаданным из одной сборки.

Для каждого [удалённого вызова](../../reference/scripting/remote-calls.md)
обе стороны должны согласовать и ограничения аргументов. В конце записи
аргумента указано число ограничений, затем по паре из селектора и значения
на каждое ограничение (например, `Item.MaxBytes 4096`). Значение может быть
литералом или именем настройки. Читайте готовые метаданные напрямую.
Отдельному анализатору `.fos` или `.cs` пришлось бы воспроизводить работу
препроцессора и правила отбора по ролям.

Проверьте [требования к миграциям](../migration/engine-upgrade.md) и
выполните затронутый игровой сценарий. По одной лишь компиляции нельзя
судить о загрузке сохранения или данных, полученных другой стороной.

## Регенерация контрактов документации

Каждый checked interface имеет собственный generator. Запустите затронутый
generator с `--write`, затем проверьте все outputs:

```bash
python BuildTools/docs_diagrams.py --write
python BuildTools/docs_reference.py --write
python BuildTools/docs_prepare.py --external
python BuildTools/docs_validate.py
```

Подготовка записывает публичные корневые endpoint и файлы зависимостей Ruby/домена в игнорируемый `Workspace/Documentation/`. Для сборки и экспорта endpoints в `Workspace/DocumentationSite/` используйте `python BuildTools/docs_site_build.py`; авторская конфигурация Jekyll — `Docs/Site/_config.yml`. Модели контрактов и проверенные изображения по-прежнему требуют своих генераторов.

Focused format/CLI/CMake generators перечислены в
[Generated API and Metadata](../../reference/metadata/index.md).
`docs_validate.py` проверяет byte-for-byte freshness, но не заменяет focused
semantic test.

Для source/API change сравните состояние с base revision:

```bash
python BuildTools/docs_contract_diff.py \
  --baseline-git-ref <base> \
  --current-dir Docs/generated \
  --dispositions Docs/contract-change-dispositions.json \
  --write \
  --enforce
```

Заполните обязательные owner, migration, release-note и compatibility
dispositions. Никогда не редактируйте generated JSON только ради подавления
comparator-а.

## Порядок зависимостей

Если изменение пересекает несколько layers, используйте этот порядок:

1. обновите source contracts, project configuration, authored content и tests;
2. повторите configure и регенерацию native sources;
3. скомпилируйте native targets и scripts;
4. выполните baking ресурсов и side-specific metadata;
5. запустите focused native/content/runtime tests;
6. регенерируйте canonical documentation models, source-owned diagrams,
   screenshot catalogs и Markdown projections;
7. регенерируйте example и snippet inventories, localization status, затем
   route, site, search, AI-evaluation и AI-delivery artifacts;
8. выполните aggregate documentation validation и contract diff;
9. проверьте итоговый diff на неожиданный generated churn.

Поздние шаги могут использовать hashes или inventories ранних. Генерация
site/AI до обновления canonical pages может дать внутренне согласованные, но
устаревшие delivery artifacts.

## Проверка generated changes

Проверяйте input и output вместе:

- generated symbols должны вести к source tag/template;
- generated settings/options должны вести к runtime-consumed interface;
- baked files должны вести ровно к одному resource pack и baker;
- side-specific metadata должны совпадать там, где contract paired;
- удаленные IDs требуют migration и compatibility review;
- посторонний массовый churn обычно означает проблему path, ordering,
  line ending, toolchain или non-determinism.

Generated artifacts должны быть детерминированы для одинаковых inputs. Перед
commit запустите generator дважды или используйте его `--check` mode.

## Восстановление

| Ошибка | Восстановление |
|---|---|
| Generated source не компилируется | Исправьте source tag/template или project registration, повторите configure и build |
| Script compiler и runtime расходятся | Убедитесь, что каждый включённый backend использует одинаковые config, Engine revision и свежие generated metadata; для Managed также проверьте target assembly и payload `ManagedRuntime/` |
| Formatter меняет `T?`, форму cast/template или named argument | Используйте Engine-aware wrapper из [Стиля AngelScript и рефакторинга](../scripting/style-and-refactoring.md), а не raw clang-format |
| Стороны metadata расходятся | Исправьте paired declarations и выполните baking обеих сторон |
| Incremental resources остаются устаревшими | Запустите `ForceBakeResources`; проверьте pack selection и baker dependency tracking |
| Documentation `--check` не проходит | Запустите названный generator с `--write`, затем выясните причину изменения source |
| Contract diff сообщает о break | Восстановите compatibility или добавьте точный reviewed disposition; не скрывайте model delta |
| Site/search/AI output неожиданно меняется | Сначала регенерируйте canonical pages, затем delivery artifacts по dependency order |

## Дисциплина обновлений

Каждое обновление Engine или embedding project является generation-bearing
change. Запишите старые и новые revisions, проверьте полный диапазон, определите
затронутые generated layers, выполните регенерацию в dependency order и
обновите владеющие docs/tests в том же изменении. Зеленая native build сама по
себе не доказывает актуальность scripts, resources, metadata, documentation или
compatibility outputs.
