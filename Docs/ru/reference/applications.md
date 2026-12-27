---
layout: default
title: Приложения и точки входа
locale: ru
document_id: applications-entry-points
permalink: /Docs/ru/reference/applications.html
---
<!-- docs-translation: {"document_id":"applications-entry-points","locale":"ru","source_path":"Docs/en/reference/applications.md","source_sha256":"2a31a0ce70ec9766055dc5d9c5c3ffe35819e72e3d845862e85ba803d1e654c7"} -->
# Приложения и точки входа

Этот документ сопоставляет точки входа приложений в `Source/Applications/` и их wiring в BuildTools.

## Владение build target

Исходные файлы приложений принадлежат движку, но target names и включение часто зависят от проекта. `BuildTools/cmake/stages/Applications.cmake` создаёт targets из этих точек входа с помощью project variables, включая `FO_DEV_NAME`, platform options и feature toggles режимов client/server/library/headless.

Поэтому документ называет source entrypoints и роли, а не универсальные конечные target names.

## Проверенные пути исходного кода

- `Source/Applications/ASCompilerApp.cpp`
- `Source/Applications/AnimationViewerApp.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/BakerLib.cpp`
- `Source/Applications/ClientApp.cpp`
- `Source/Applications/ClientLib.cpp`
- `Source/Applications/FuzzingApp.cpp`
- `Source/Applications/GeometryViewerApp.cpp`
- `Source/Applications/MapperApp.cpp`
- `Source/Applications/ManagedScriptBakerApp.cpp`
- `Source/Applications/NativeScriptLinkedLibrary.cpp`
- `Source/Applications/ParticleViewerApp.cpp`
- `Source/Applications/ServerApp.cpp`
- `Source/Applications/ServerDaemonApp.cpp`
- `Source/Applications/ServerHeadlessApp.cpp`
- `Source/Applications/ServerServiceApp.cpp`
- `Source/Applications/TestingApp.cpp`
- `Source/Client/ClientMainLoop.cpp`
- `BuildTools/cmake/stages/Applications.cmake`
- `BuildTools/cmake/helpers/Build.cmake`

## Файлы точек входа

- `Source/Applications/ClientApp.cpp` - точка входа host исполняемого client.
- `Source/Applications/ClientLib.cpp` - точка входа client runtime library для workflow с разделением host/runtime. Кадр и очистка клиента у неё общие с `ClientApp.cpp`: они находятся в `Source/Client/ClientMainLoop.cpp`.
- `Source/Applications/ServerApp.cpp` - точка входа стандартного server application.
- `Source/Applications/ServerDaemonApp.cpp` - вариант server в стиле daemon.
- `Source/Applications/ServerHeadlessApp.cpp` - вариант headless server.
- `Source/Applications/ServerServiceApp.cpp` - вариант server в стиле service.
- `Source/Applications/MapperApp.cpp` - точка входа инструмента Mapper.
- `Source/Applications/AnimationViewerApp.cpp` - standalone host preview critter animation.
- `Source/Applications/ParticleViewerApp.cpp` - standalone host preview baked particles.
- `Source/Applications/GeometryViewerApp.cpp` - standalone host preview геометрии спрайтов.
- `Source/Applications/BakerApp.cpp` - точка входа baking build/resources.
- `Source/Applications/BakerLib.cpp` - точка входа baking library при композиции baking как library.
- `Source/Applications/ASCompilerApp.cpp` - точка входа AngelScript compiler.
- `Source/Applications/ManagedScriptBakerApp.cpp` - standalone entrypoint генерации Managed C# API и compilation, используемый `CompileManagedScripts`.
- `Source/Applications/TestingApp.cpp` - точка входа приложения test runner.
- `Source/Applications/FuzzingApp.cpp` - точка входа libFuzzer для парсеров внешних данных; см. [Тестирование](../contributing/testing/index.md).

`Source/Applications/NativeScriptLinkedLibrary.cpp` точкой входа не является. Его компилирует каждое приложение, и он возвращает библиотеку Native-скриптов, которую сборка прилинковала к этому исполняемому файлу; см. [Скрипты на Native C++](../how-to/scripting/native-cpp.md).

## Wiring CMake

`BuildTools/cmake/stages/Applications.cmake` является главным источником создания application targets. Он использует helpers `AddExecutableApplication` и `AddSharedApplication` для executable или shared-library outputs и назначения platform-specific properties.

Наблюдаемые patterns wiring:

- Client executable создаётся, когда включены client builds. Сборки для Windows, Linux и macOS также создают client runtime library, headless client и его runtime library. Сборка клиента как библиотеки (`FO_BUILD_LIBRARY`) вместо этого создаёт одну shared library из `ClientApp.cpp`.
- Headless variants используют headless frontend libraries, где это применимо.
- `FO_BUILD_SERVER` создаёт GUI server, headless server и один фоновый вариант: service в Windows или daemon на остальных платформах.
- Mapper, AnimationViewer, ParticleViewer и GeometryViewer создаются вместе при включённом `FO_BUILD_MAPPER`. Viewers переиспользуют client и baker services, но не запускают Mapper или networked client loop.
- Test applications помечаются как testing apps для отдельной обработки от product runtime apps.
- AngelScript compiler создаётся при `FO_BUILD_ASCOMPILER`. Managed script baker создаётся, когда включён `FO_MANAGED_SCRIPTING` и собирается библиотека baker. Запускающие их targets `CompileAngelScript` и `CompileManagedScripts` существуют только при включённом соответствующем backend.
- Для скриптов Native C++ отдельного приложения-компилятора нет. Их библиотеки собирает baker `NativeScript` внутри `BakerApp.cpp` и `BakerLib.cpp`.
- `FO_FUZZING` создаёт приложение для фаззинга и target `RunFuzzing`.

Перед объявлением target доступным прочитайте CMake stage. Доступность может зависеть от platform и project options.

## Hook настроек запуска клиента

Приложения, создающие `ClientEngine`, вызывают предоставленный проектом `ClientStartupSettingsHook(GlobalSettings&, int32_t clientIndex, bool embedded)` непосредственно перед созданием client:

- `ClientFrame()` из `Source/Client/ClientMainLoop.cpp` — общий кадр встроенного client runtime (`ClientApp.cpp`) и загружаемой библиотеки client runtime (`ClientLib.cpp`) — вызывает его для standalone client с `clientIndex = 1` и `embedded = false`.
- `ServerApp.cpp` вызывает его для каждого GUI embedded client после копирования app settings в принадлежащий client `GlobalSettings` и установки его `Agent.EmbeddedIndex`.
- `ServerHeadlessApp.cpp` вызывает его для каждого headless embedded client после копирования app settings в принадлежащий client `GlobalSettings` и установки его `Agent.EmbeddedIndex`.

Встроенные в server clients сохраняют отдельные settings objects на всё время жизни своего `ClientEngine`. Это позволяет встраивающему проекту менять per-client settings, включая auth identity, diagnostics или transport toggles, не изменяя server `App->Settings` или уже созданные clients. Hook предназначен только для startup-time configuration; после создания `ClientEngine` продолжают действовать обычные client/server authority и правила script-visible settings.

Standalone animation, particle и geometry viewers также создают `ClientEngine`, но намеренно используют application settings напрямую и не вызывают gameplay startup hook: у них нет account, network session или embedded client index.

## Agent host в каждом приложении

Приложения, собранные с их ролью в `FO_AGENT_INTERFACE_ROLES` и запущенные с `Agent.Enabled`, запускают [agent host](../how-to/project/agent-host.md):

- `ClientApp.cpp` и `ClientLib.cpp`: host клиента, создаётся до инициализации клиентских модулей и запускается после неё; вызовы main loop выполняются раз в кадр перед `OnLoop`.
- `ServerApp.cpp`, `ServerHeadlessApp.cpp`, `ServerDaemonApp.cpp` и `ServerServiceApp.cpp`: host сервера, создаётся `ServerEngine` и запускается в его последней задаче запуска; вызовы main loop выполняются в задаче пула воркеров, которая продолжает работать, пока симуляция на паузе.
- Встроенные клиенты `ServerApp.cpp` и `ServerHeadlessApp.cpp`: по host на клиента. Сервер задаёт `Agent.EmbeddedIndex`, начиная с единицы, до `ClientStartupSettingsHook`, а фиксированный `Agent.Port` смещается на `Agent.EmbeddedIndex * Agent.PortStride`.
- `MapperApp.cpp`: host с ролью `Mapper`; вызовы main loop выполняются раз в кадр перед `OnLoop`.
- `AnimationViewerApp.cpp`, `ParticleViewerApp.cpp` и `GeometryViewerApp.cpp`: host с ролью `Viewers`, запускаемый через `ClientEngine::StartViewerAgentHost` после того, как viewer зарегистрировал `viewer.state` и `viewer.select`; вызовы main loop выполняются раз в кадр до отрисовки. Без этой роли они выбрасывают `AgentInterfaceException` (`Agent.Enabled is set, but this build does not compile the agent interface into the viewers role`) до создания своего `ClientEngine`, если установлен `Agent.Enabled`.
- `BakerApp.cpp`: host с ролью `Baker` при установленном `Agent.Enabled`, с `baker.status`, `baker.cancel` и событиями `baker.progress`; он и компиляторы скриптов `ASCompilerApp.cpp` и `ManagedScriptBakerApp.cpp` пишут отчёт о запуске в `Agent.ReportFile`. См. [пакетные приложения](../how-to/project/agent-host.md#пакетные-приложения).

## Какую точку входа проверять?

- Client startup или host/runtime behavior: `ClientApp.cpp`, `ClientLib.cpp`, `ClientMainLoop.cpp`, [Client Updater](../explanation/runtime/client-updater.md).
- Жизненный цикл сервера: `ServerApp.cpp` и серверные варианты, [Серверная среда выполнения](../explanation/runtime/server.md).
- Resource generation: `BakerApp.cpp`, `BakerLib.cpp`, [Baking Pipeline](../explanation/content-pipeline/baking.md).
- Script compilation: `ASCompilerApp.cpp` для AngelScript, `ManagedScriptBakerApp.cpp` для Managed C# и `Source/Tools/NativeScriptBaker.cpp` для Native C++; см. [Scripting](../explanation/scripting-runtime/), [Managed C# scripting](../how-to/scripting/managed-csharp.md), [скрипты на Native C++](../how-to/scripting/native-cpp.md) и [Generated API and Metadata](metadata/index.md).
- Автоматизация Mapper: `MapperApp.cpp`, [инструменты Mapper](../how-to/tools/mapper.md).
- Animation inspection: `AnimationViewerApp.cpp`, `Source/Tools/AnimationViewer.*`, [просмотр анимации и частиц](../how-to/tools/animation-particle-viewers.md).
- Particle inspection: `ParticleViewerApp.cpp`, `Source/Tools/ParticleViewer.*`, [просмотр анимации и частиц](../how-to/tools/animation-particle-viewers.md) и [Particle Format](../how-to/content/particle-format.md).
- Sprite-geometry inspection: `GeometryViewerApp.cpp`, `Source/Tools/GeometryViewer.*`, [процесс проверки геометрии](../how-to/tools/animation-particle-viewers.md#процесс-проверки-геометрии) и [формат изображений](../how-to/content/image-format.md#геометрия-объекта-и-углы).
- Tests: `TestingApp.cpp`, `FuzzingApp.cpp`, [Source/Tests README](../../../Source/Tests/README.ru.md) и [Testing](../../Testing.md).

## Правило документации

При добавлении или изменении application entrypoint:

1. Обновите `BuildTools/cmake/stages/Applications.cmake` или его helpers, если меняется создание target.
2. Обновите этот файл ролью entrypoint.
3. Обновите тематический subsystem doc, если меняется runtime behavior.
4. Обновите `BuildTools/PackageInterface.json`, если меняются package roles или compatibility.
5. Проверяйте через соответствующий preset/target встраивающего проекта, а не предполагаемый универсальный target name.
