---
layout: default
title: Граница интеграции GUI
locale: ru
document_id: gui-runtime-guide
permalink: /Docs/ru/how-to/runtime/gui.html
---

# Граница интеграции GUI
<!-- docs-translation: {"document_id":"gui-runtime-guide","locale":"ru","source_path":"Docs/en/how-to/runtime/gui.md","source_sha256":"ffc6d8a1918250d9c1f8422c6f8f7e1c3ce192ac8ef406bc8b489136752b07d4"} -->
> Документация движка. Переиспользуемый Engine владеет примитивами rendering, input, window, resources и script exports. Высокоуровневая GUI object model, screen stack, layout library, generated screens и авторские GUI-форматы принадлежат подключающему проекту.

## Текущее состояние

В Engine нет GUI library ни для одного script backend и нет generated GUI reference. Эту library пишет подключающий проект, и он же ею владеет.

Эта страница показывает, кто чем владеет. GUI API она не определяет.

## Что предоставляет Engine

- application/window services и native input events;
- renderer, sprites, atlases, render targets, fonts, text, effects, video и drawing exports;
- независимые от backend metadata и generated script bindings нативных API;
- client lifecycle hooks, на которые может подписаться GUI проекта;
- backend AngelScript, Managed C# и необязательный Native C++, через которые проект реализует GUI library.

Нативный presentation contract описан во [Frontend и рендеринге](../../explanation/rendering/), backend-neutral bindings — в [Скриптовом runtime](../../explanation/scripting-runtime/), authoring/runtime C# — в [Скриптах Managed C#](../scripting/managed-csharp.md), а модули C++ — в [Нативных скриптах C++](../scripting/native-cpp.md).

## Что должен документировать проект

Подключающий проект владеет и документирует GUI types, регистрацию screens, правила stack/modal, layout и scaling, drawing order, mouse/keyboard/touch behavior, focus, drag/drop, item views, declarative formats или generators, localization behavior и screen-specific acceptance tests. Эти контракты могут различаться между проектами и языками скриптов.

## Граница проверки

Для изменения нативного render/input export Engine перегенерируйте script API и запустите узкие native tests. Затем скомпилируйте и запеките каждый затронутый scripting backend в представительном подключающем проекте и выполните видимые interaction checks на каждой заявленной платформе. Headless success не является visual acceptance.

Для изменения проектной GUI library храните source-derived reference, tests, generated screens и visual evidence в этом проекте. Engine-only validation не доказывает поведение проектных screens.

## Триггеры сопровождения

Обновляйте этот маршрут, когда Engine добавляет или удаляет нативные presentation/input primitives, меняет предоставляющие их scripting backends или вводит новый переиспользуемый Engine-owned GUI layer. Будущий GUI layer Engine требует реального source owner, tests, generated/reference contract при необходимости, документации EN/RU, evidence проектной интеграции и visual acceptance до заявления о реализации.

## Проверенные пути исходников

- `Source/Frontend/`
- `Source/Client/`
- `Source/Scripting/*ScriptMethods.cpp`
- `Source/Scripting/AngelScript/`
- `Source/Scripting/Managed/`
- `Source/Scripting/Native/`
- `Docs/en/explanation/rendering/`
- `Docs/en/explanation/scripting-runtime/index.md`
