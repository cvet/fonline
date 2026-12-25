---
layout: default
title: Встраивание FOnline в игровой проект
locale: ru
document_id: embedding-project
permalink: /Docs/ru/how-to/build/embedding-project.html
---

# Встраивание FOnline в игровой проект
<!-- docs-translation: {"document_id":"embedding-project","locale":"ru","source_path":"Docs/en/how-to/build/embedding-project.md","source_sha256":"be7092445de0e85bc42b0dfdca2b624fd4fdfb9161c986da7d1f49d1dc2dd21a"} -->
FOnline рассчитан на подключение как source submodule. Репозиторий движка
поставляет переиспользуемую технологию, а репозиторий игры создает конкретный
продукт. Раздел [Жизненный цикл проекта](../project/index.md) шаг за шагом
описывает создание и сопровождение такого репозитория.

## Проверенные исходные пути

- `BuildTools/Init.cmake`
- `BuildTools/cmake/ProjectInterface.json`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/tests/test_cmake_baker_runtime_copy.py`
- `Examples/MinimalProject/CMakeLists.txt`
- `Examples/MinimalProject/FOnlineStarter.fomain`
- `Examples/MinimalProject/README.md`
- `Examples/MinimalMultiplayer/CMakeLists.txt`
- `Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain`
- `Examples/PublicRepositories.json`
- `Source/Applications`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Tools`

Принадлежащий движку
[минимальный проект](../../../../Examples/MinimalProject/README.ru.md) является
каноническим исполняемым примером этой границы. Он также служит источником для
[руководства по первому headless-проекту](../../tutorials/first-project.md) и
планируемого `fonline-project-template`. Ownership, exact-revision rules, CI
lanes и publication gates этого и последующих репозиториев определены в
[публичных репозиториях с примерами](public-example-repositories.md).

## Ожидаемая структура репозитория

Типичный игровой репозиторий выглядит так:

```text
GameProject/
├── Engine/                 # git submodule pointing to this repository
├── CMakeLists.txt          # project entry point that includes engine build logic
├── CMakePresets.json       # project presets and platform variants
├── GameName.fomain         # master project configuration
├── Scripts/                # game AngelScript (.fos), Managed C# (.cs) or Native C++ (.cppm) modules
├── SourceExt/              # optional project-native C++ extensions
├── Critters/ Items/ Maps/  # game content and prototypes
├── ProjectDialogs/ Texts/  # optional project-defined dialogs and localization
└── Docs/                   # game-specific documentation
```

Имена каталогов могут различаться, но ownership rule должен оставаться
стабильным: переиспользуемая механика движка находится в `Engine/`, а контент
игры и проектная политика принадлежат родительскому репозиторию.

Приведенное имя каталога намеренно обобщено. Сейчас FOnline не поставляет
встроенную dialog-tree schema, `.fodlg` parser, dialog baker, runtime или visual
editor. Игра может реализовать dialogs в scripts, через project-native
extensions и bakers либо через отдельно версионируемый companion. Документируйте
выбранный format и validation в игровом репозитории и не предполагайте, что
другой проект использует те же dialog API или layout файлов.

## Что принадлежит движку

В репозитории движка должны находиться:

- runtime systems, общие для нескольких игр;
- BuildTools и CMake stages для композиции проектов;
- генерация platform packages/workspaces;
- ресурсы движка и reusable tools;
- определения public/native API и механика generated scripting API;
- документация о поведении движка, platform mechanics и reusable contracts.

## Что принадлежит игровому проекту

В игровом проекте должны находиться:

- правила игры, content, maps, prototypes, dialogs, localization и GUI definitions;
- game-specific modules AngelScript, Managed C# или [Native C++](../scripting/native-cpp.md) с ровно теми baker/runtime backend, которые проект включает и упаковывает;
- project-level native extension implementations и dependencies;
  [Native Extensions](../../../NativeExtensions.md) определяет composition, hooks
  и bindings, а [Project Dependencies](../../../ProjectDependencies.md) владеет
  выбором library/SDK, role-scoped linking, package delivery и updates;
- tools агентов проекта, документы resources, условия готовности, модули
  gateway и выбор ролей, в которые компилируется agent host;
  [Agent Protocol](../agent-protocol.md) владеет только reusable host,
  wire-протоколом, operation lifecycle, границей безопасности, reference client,
  gateway и protocol evidence;
- project presets, product identifiers, package names, signing/deployment
  choices и CI policy;
- game design и content workflow documentation.

## Проектные форматы игровых систем

Проект может определять authored formats для игровых систем, не входящих в
контракт движка. Типичный пример: dialog trees. Система остается project-owned,
пока ее reusable implementation, tests, fixtures, compatibility policy и
документация не перенесены в Engine или versioned companion.

Полный project-owned format должен определять:

1. parser и authoritative grammar;
2. baker или другие generated outputs;
3. runtime consumers и authority boundaries;
4. editor/formatter behavior и round-trip expectations;
5. source-level, compiled и runtime validation;
6. compatibility и migration policy между Engine pins;
7. точную ownership label в документации проекта.

Документация движка может описывать native-extension и baking primitives,
использованные для реализации format. Она не должна представлять проектный
format как стандартную возможность FOnline.

## Композиция сборки

Сборкой должен управлять игровой репозиторий. На практике:

1. Выполняйте configure из корня игрового репозитория, а не из `Engine/`, если
   конкретный engine-only workflow не требует иного.
2. Используйте `CMakePresets.json` и tasks игрового проекта, чтобы generated
   paths, target names и package metadata соответствовали продукту.
3. Используйте engine `BuildTools` как поставщика reusable stages и helpers.
4. Не включайте generated files в hand-authored docs, если generation process
   не является предметом страницы.

Используйте `Examples/MinimalProject/CMakeLists.txt` как минимальный актуальный
пример композиции. Он также доказывает server-only `INTERFACE` dependency через
привязанный к ревизии список `FO_SERVER_LIBS`; расширяйте его project-owned modules и targets, не
копируя постороннее wiring из большой игры.

### Добавление проектной цели запекания

Стандартный конвейер создаёт `BakeResources` и `ForceBakeResources` с subconfig
`NONE`. Если игра определяет отдельный срез конфигурации для публичного,
тестового или релизного набора ресурсов, создайте его цель сразу после стадии
scripts-and-baking:

```cmake
SetupScriptsAndBaking()

AddBakingTarget(Game_PublicResources
    SUB_CONFIG PublicGame
    COMMENT "Bake public resources")

BuildPackages()
```

Добавляйте `FORCE`, только если эта цель всегда должна запрашивать полное
запекание. Helper сохраняет стандартные зависимость от `ForceCodeGeneration`,
рабочий каталог `FO_OUTPUT_PATH`, аргумент главной конфигурации и обновление
resource build hash. Имя цели, содержимое subconfig и последующая политика
CI/пакетов должны оставаться в репозитории игры.

### Библиотека сборщика ресурсов рядом с приложениями, выполняющими предварительную сборку

Непакетированный клиент или сервер перед запуском заново собирает изменённые
исходники. `Source/Frontend/ApplicationInit.cpp` ищет `FO_BakeResources` в
работающем процессе, а если не находит, загружает `<FO_DEV_NAME>_BakerLib` из
каталога исполняемого файла. Если библиотеки нет, приложение показывает
`Warning! <FO_DEV_NAME>_BakerLib not found. Resources may be out of date` и
запускается на уже собранных ресурсах, а если собранных ресурсов нет,
останавливается с сообщением `Baker not found. Unable to bake resources`.
`Baking.PrebakeOnStartup = False` намеренно пропускает этот шаг.

Копированием владеет `BuildApplications()`. Если цель библиотеки сборщика
ресурсов существует (`FO_BUILD_BAKER` включён и платформа не Web), стадия
Applications делает каждый из этих исполняемых файлов зависимым от неё и
копирует её рядом с исполняемым файлом после каждой его сборки:

| Исполняемый файл | Когда собирается |
|---|---|
| `<FO_DEV_NAME>_Client` | `FO_BUILD_CLIENT`, кроме библиотечных сборок клиента, например Android |
| `<FO_DEV_NAME>_ClientHeadless` | `FO_BUILD_CLIENT` в Windows, Linux и macOS |
| `<FO_DEV_NAME>_Server`, `<FO_DEV_NAME>_ServerHeadless` | `FO_BUILD_SERVER` |
| `<FO_DEV_NAME>_ServerService` | `FO_BUILD_SERVER` в Windows |
| `<FO_DEV_NAME>_ServerDaemon` | `FO_BUILD_SERVER` на остальных платформах |

Это исполняемые файлы, точка входа которых передаёт
`AppInitFlags::PrebakeResources` в `InitApp`. Модуль среды выполнения клиента
`<FO_DEV_NAME>_ClientLib` выполняет предварительную сборку внутри своего
исполняемого файла-хоста и находит библиотеку рядом с этим хостом. Mapper,
просмотрщики, ASCompiler, Baker и ManagedScriptBaker линкуют код сборщика
ресурсов статически и никогда не загружают библиотеку, поэтому копию не
получают. Библиотечная сборка клиента тоже её не получает: её код работает
внутри процесса-хоста, который проект не собирает.
`BuildTools/tests/test_cmake_baker_runtime_copy.py` выводит этот набор из точек
входа и падает, если стадия от них расходится.

Не копируйте библиотеку сборщика ресурсов из проекта.
`CopyTargetRuntimeToTarget` запоминает каждую пару потребителя и поставщика, и
повторный запрос пары прерывает configure. Для библиотеки сборщика ресурсов
сообщение называет стадию:

```text
CMake Error at Engine/BuildTools/cmake/helpers/Build.cmake:<line> (_message):
  CopyTargetRuntimeToTarget: the Applications stage already copies
  MYGAME_BakerLib next to MYGAME_Server; remove the project-side copy
Call Stack (most recent call first):
  Engine/BuildTools/cmake/helpers/Build.cmake:<line> (AbortMessage)
  CMakeLists.txt:<line> (CopyTargetRuntimeToTarget)
```

Это поведение намеренное. Вторая идентичная копия собралась бы корректно, но
оставила бы в проекте второй список приложений, который расходится со списком
Engine при каждом новом приложении. Стек вызовов указывает строку проекта,
которую нужно удалить.

### Перенос проекта, который сам копирует сборщик ресурсов

Проекты, написанные для ревизии Engine без этого шага стадии, обычно содержат
hook `Finalize Pre` со строками
`CopyTargetRuntimeToTarget(<app> ${FO_DEV_NAME}_BakerLib)`. Найдите их из корня
репозитория игры; команда одинакова в PowerShell и bash:

```bash
git grep -n -E 'CopyTargetRuntimeToTarget\([^)]*_BakerLib' -- '*CMakeLists.txt' '*.cmake'
```

`git grep` не ищет в submodule Engine, поэтому собственный вызов стадии в
вывод не попадает.

1. Удалите каждый найденный вызов, включая вызовы для Mapper, ASCompiler и
   других инструментов. Эти приложения никогда не загружают библиотеку, поэтому
   их копия лишь клала рядом неиспользуемый файл.
2. Если функция hook стала пустой, удалите её и строку
   `AddStageHook(Finalize Pre <macro-name>)`. Оставьте hook, если он выполняет
   другую работу, например копирует сторонние файлы среды выполнения или задаёт
   параметры линковки.
3. Заново выполните configure и пересоберите цели клиента и сервера. Configure
   должен завершиться без ошибки `already copies`, а каталог каждого
   исполняемого файла из таблицы выше должен содержать `<FO_DEV_NAME>_BakerLib`
   с суффиксом разделяемой библиотеки платформы, например `.dll` в Windows и
   `.so` в Linux.

### Копирование файлов среды выполнения проекта рядом с приложениями

Файлы среды выполнения, которыми владеет проект, например библиотека SDK
поставщика или цель плагина проекта, копируются из hook `Finalize Pre`. К этому
моменту существуют все цели приложений. Используйте документированные
helper-команды из [справочника проектных helper-команд CMake](../../reference/cmake/helpers.md):
`CopyRuntimeToTarget` для файла и `CopyTargetRuntimeToTarget` для цели CMake. В
этом примере `MYGAME_VENDOR_RUNTIME` содержит абсолютный путь к файлу среды
выполнения поставщика для настроенной платформы, а `MyGamePlugin` -- цель
разделяемой библиотеки, которую определяет проект:

```cmake
function(_mygame_copy_runtimes)
    CopyRuntimeToTarget(${FO_DEV_NAME}_Client "${MYGAME_VENDOR_RUNTIME}")
    CopyTargetRuntimeToTarget(${FO_DEV_NAME}_Server MyGamePlugin)
endfunction()

AddStageHook(Finalize Pre _mygame_copy_runtimes)
```

- Регистрируйте hook до `FinalizeProjectGeneration()`; `AddStageHook`
  прерывает configure для стадии, которая уже выполнилась.
- Обе helper-команды молча пропускают отсутствующую цель, поэтому один hook
  подходит для presets с разными ролями приложений.
- `CopyRuntimeToTarget` также пропускает пустой путь и файл, которого нет на
  момент configure. Если копии нет, сначала проверьте путь в окружении
  configure.
- `CopyTargetRuntimeToTarget` собирает поставщика до потребителя, а повторная
  пара прерывает configure, как описано выше.

`BuildTools/tests/test_cmake_baker_runtime_copy.py` конфигурирует этот hook во
временном проекте и проверяет обе копии.

## Композиция документации

Используйте следующую маршрутизацию:

- из game docs ссылайтесь на `Engine/Docs/...` для reusable mechanics, например
  Web/Android debugging, nullability, updater protocol, mapper automation и
  native debugging;
- локальные ссылки в engine docs должны оставаться внутри репозитория движка;
  cross-project examples используют стабильные HTTPS links на tagged public
  revisions;
- используйте только примеры, generated registry status которых равен
  `published`; планируемое имя репозитория не является публичным source link;
- не дублируйте длинные объяснения движка в game docs: оставьте короткую
  project-specific note и ссылку на владеющий engine document.

## Принцип проверки

По возможности проверяйте изменения движка через реальный embedding project.
Минимальный проект движка дает baseline-маршрут
`Examples/MinimalProject/validate.py`, выбирающий preset по host; этот example
validator необязателен и не входит в обязательный workflow Engine. Для client,
content, packaging и gameplay contracts все еще нужны более крупные проекты.
Reusable engine change может компилироваться
изолированно, но ломать generated API, project packaging, scripts или content
baking. Выбирайте самый узкий project target, который использует измененный
слой.
