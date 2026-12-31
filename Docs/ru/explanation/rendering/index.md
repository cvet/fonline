---
layout: default
title: Frontend и рендеринг
locale: ru
document_id: frontend-rendering
permalink: /Docs/ru/explanation/rendering/
---
<!-- docs-translation: {"document_id":"frontend-rendering","locale":"ru","source_path":"Docs/en/explanation/rendering/index.md","source_sha256":"b3f6b78b0a3920c81863483a8e67f7d4cf4a443969ac4147bbcdf333bc0b2d8f"} -->
# Frontend и рендеринг

## Отображение ограниченного обзора карты

Пакет `ViewMap` содержит центральный гекс и знаковый 32-битный радиус. Ноль сохраняет полный обзор; положительный радиус первоначально центрирует камеру на гексе, сохраняя область видимости вокруг него. Ручная и автоматическая прокрутка камеры остаются доступны и учитывают авторские скролл-границы, включая смену масштаба и размера экрана. Смена размера ограничивает текущую позицию камеры, а не возвращает её к центральному гексу. Перемещение камеры не переносит и не расширяет область видимости.

После спрайтов карты и события `Game.OnRenderMap_AfterSprites`, перед окончательным выводом карты, `MapView` рисует туман ограниченного обзора эффектом `Effects/Primitive_ViewAreaFog.fofx`. Эффект ядра плавно затемняет область перед включённой гексной границей и остаётся полностью непрозрачным снаружи при прямом и offscreen-выводе. Проект может переопределить тот же путь эффекта. Красный канал цвета вершины кодирует долю гексного радиуса (ноль в центре, единица на границе и снаружи); текстурные координаты — нормализованное положение в эллипсе; egg-координаты — абсолютные мировые пиксели для шума края, независимого от камеры. Любое переопределение обязано сохранять полную непрозрачность за гексной границей. Видимость динамических объектов отдельно обеспечивает сервер; статичные baked-ресурсы остаются в клиентском пакете. Запросы гекса и предмета под курсором исключают клетки за радиусом. Обычные API поиска предметов карты фильтруют по исходной клетке предмета; `GetVisibleItemOnHex` проверяет запрошенную занятую клетку и её фактическую видимую копию sprite. Ограничения распространяются и на статичные baked-предметы.

Для независимого holder на видимой bitmap-копии предмета используйте
`Item.GetSpriteMapAnchor` с гексом контакта. SpriteManager использует общий
фактический transform вращения/проекции для отрисовки и запроса; возвращённые
целочисленное смещение и поправка к глубине относятся к этой плоскости.
Direct scene sprite не имеет bitmap-плоскости для запроса.
См. [привязки частиц](../../how-to/content/particle-format.md#интеграция).

Экспериментальный декодер Ogg/Theora, показ видео через `RenderIface`,
загрузка текстур, поведение соотношения сторон и граница визуальной приёмки
описаны в разделе
[Видео](../../how-to/content/video.md). Эта страница отвечает за общую
инфраструктуру frontend и renderer, но не за проектную политику синематиков.

> Документация движка. Страница описывает переиспользуемые абстракции приложения, ввода, звука, окна и рендеринга из `Source/Frontend/`, а также клиентский мост render targets из `Source/Client/`.

## Статус контракта

Это основанное на исходном коде объяснение текущей архитектуры frontend и
рендеринга. Настройки проекта, сгенерированные script API, форматы ресурсов и
сериализованные metadata эффектов сохраняют уровни стабильности, заданные их
владеющими справочниками. Native-классы `Application`, `Renderer`, контексты
backend, распределители atlas и клиентские draw managers считаются деталями
реализации, если [индекс публичных контрактов](../../reference/public-contract/index.md) не говорит обратного.

Встраиваемый проект отвечает за выбранные backends, authored effects,
визуальный уровень качества, целевые разрешения, бюджеты производительности и
приёмку платформ. Движок отвечает за семантику выбора backend, контракты render
resources, соглашения о матрицах и depth и описанные здесь переиспользуемые
маршруты проверки.

## Назначение

Frontend-слой образует границу между платформой и runtime движка. Он владеет
окнами, границами кадров, очередями ввода, преобразованием touch/gamepad,
доступом к аудиоустройству, выбором renderer и низкоуровневыми объектами render
backend. Клиентский runtime использует этот слой через устойчивые интерфейсы и
не обращается напрямую к SDL, OpenGL, Direct3D или Web API.

Читайте эту страницу вместе со следующими документами:

- [Клиентский runtime](../runtime/client.md) описывает, как эти сервисы используют `ClientEngine`, `SpriteManager`, `MapView` и runtime managers.
- [Форматы изображений и спрайтов](../../how-to/content/image-format.md) описывают загрузку baked sprites, размещение в atlas, filter borders, hit masks и identity cache изображений.
- [Форматы шрифтов и layout текста](../../how-to/content/font-format.md) описывают привязку TrueType-лиц, шрифт по умолчанию, цветные лица, размещение листов glyphs в atlas, layout текста и rendering flags.
- [Build Workflow](../../how-to/build/) и [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md) описывают configure/build composition.
- [Сборка, упаковка и отладка в браузере](../../how-to/platforms/web-debugging.md) и [сборка, упаковка и отладка на Android](../../how-to/platforms/android-debugging.md) описывают package/debug flows платформ.
- [Нативная отладка и отладка AngelScript](../../troubleshooting/debugging.md) описывает native debugging и stack traces.

## Проверенные пути исходного кода

- `Source/Frontend/Application.h`
- `Source/Frontend/Application.cpp`
- `Source/Frontend/ApplicationInit.cpp`
- `Source/Frontend/ApplicationHeadless.cpp`
- `Source/Frontend/ApplicationStub.cpp`
- `Source/Frontend/Rendering.h`
- `Source/Frontend/Rendering.cpp`
- `Source/Frontend/Rendering-OpenGL.cpp`
- `Source/Frontend/Rendering-Direct3D.cpp`
- `Source/Frontend/Rendering-Vulkan.cpp`
- `Source/Frontend/Rendering-SDLGpu.cpp`
- `Source/Frontend/Rendering-Null.cpp`
- `Source/Common/Settings.inc`
- `Source/Client/RenderTarget.h`
- `Source/Client/RenderTarget.cpp`
- `Source/Client/ResourceManager.h`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/CritterFramesCache.h`
- `Source/Client/CritterFramesCache.cpp`
- `Source/Client/SpriteManager.h`
- `Source/Client/SpriteManager.cpp`
- `Source/Client/DefaultSprites.h`
- `Source/Client/DefaultSprites.cpp`
- `Source/Client/TextureAtlas.h`
- `Source/Client/TextureAtlas.cpp`
- `Source/Client/ModelSprites.h`
- `Source/Client/ModelSprites.cpp`
- `Source/Client/ModelSpriteLayout.h`
- `Source/Client/ModelSpriteLayout.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Common/ModelBounds.cpp`
- `Source/Common/Geometry.h`
- `Source/Common/Geometry.cpp`
- `Source/Client/EffectManager.h`
- `BuildTools/cmake/stages/Packages.cmake`
- `Source/Tests/Test_Rendering.cpp`
- `Source/Tests/Test_Geometry.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ImageBaker.cpp`
- `Source/Tests/Test_TextureAtlas.cpp`
- `Source/Tools/ImageBaker.cpp`
- `Source/Tools/SpriteMeshing.cpp`
- `Source/Tools/BakingReport.cpp`
- `BuildTools/cmake/stages/Init.cmake`

## Карта слоёв

Frontend/rendering разделён на три слоя:

1. **Application layer** (`Application`, `AppWindow`, `AppInput`, `AppAudio`, `AppRender`) владеет платформенными сервисами и границами кадров.
2. **Renderer layer** (`Renderer` и его backends) владеет GPU/null resources: текстурами, draw buffers, эффектами, матрицами, scissor state, presentation и обработкой resize.
3. **Client drawing layer** (`SpriteManager`, `RenderTargetManager`, `EffectManager`, `MapView`) строит операции движка и игры поверх renderer abstraction.

Благодаря этому основная часть клиентского кода не зависит от renderer. Клиент
запрашивает sprites, effects, draw buffers, render targets и input events, а
выбранный backend решает, как они реализуются.

Декодирование исходных изображений принадлежит baker, а не frontend. Во время
выполнения `DefaultSpriteFactory` превращает baked RGBA container в sprites в
atlas, `TextureAtlasManager` выделяет место по `AtlasType`, а renderer получает
только загрузки регионов текстуры и draw data. Полный путь описан в
[форматах изображений и спрайтов](../../how-to/content/image-format.md), а
движение отдельных кадров через offsets - в [Sprite Root Motion](../../how-to/content/sprite-root-motion.md).

TrueType-лица являются raw runtime resources. `FontManager` растеризует лица
через FreeType, загружает обычные и bordered листы glyphs (цветные лица сохраняют
собственные цвета glyphs) в font atlas и отправляет текст через `SpriteManager`.
Backend renderers не интерпретируют файлы шрифтов или wrapping flags. Этой границей и точным поведением измерения/отрисовки владеет
[справочник шрифтов](../../how-to/content/font-format.md).

## Соглашение о матрицах

В render math движка действует одно соглашение:

- `mat44` — тип матрицы GLM из `Source/Common/Common.h`.
- Хранение column-major. Прямой индекс имеет вид `matrix[column][row]`, translation находится в `matrix[3].xyz`, а `glm::value_ptr(matrix)` можно копировать в uniform buffers без transpose.
- Алгебра использует column vectors: `clip = Proj * View * Model * vec4(position, 1.0)`.
- Shader code следует тому же правилу через `ProjMatrix * vec4(...)`. Различия backend должны находиться в constructors матриц и shader cross-compilation, а не в случайных transpose на call sites.

Имена `RowMajor`/`ColumnMajor` допустимы только на явной границе преобразования
с внешним форматом. Внутренние renderer, model, particle и geometry paths
называют матрицы по роли: `ProjMatrix`, `ViewMatrix`, `ViewProjMatrix`,
`WorldMatrix`.

## Инициализация приложения

`InitApp()` и `LoadAppSettings()` в `Source/Frontend/ApplicationInit.cpp`
готовят global settings и application services до создания engine object
клиентом, сервером или инструментом.

Обработка Windows console Ctrl+C и Ctrl+Break устанавливается безусловно после
инициализации frontend. Handler только устанавливает флаг выхода; каждое
приложение выбирает безопасные точки выхода, обслуживая `IsQuitRequested()`.
Batch-инструменты и тесты, не наблюдающие выход, могут завершить текущую работу
(без гарантии немедленной отмены). Регистрация POSIX signals не меняется.
Собственные native-циклы, которым нужен кооперативный ранний выход, должны
опрашивать `IsQuitRequested()`. Граница shutdown описана в
[эксплуатации релиза](../../how-to/release/operations.md#остановите-безопасно).

Основные обязанности:

- разобрать command line и локальную конфигурацию;
- загрузить app settings из config/cache sources;
- один раз инициализировать frontend globals;
- при необходимости вызвать поддержку baking через `FO_BakeResources`;
- подготовить app-level services для клиентов, инструментов и headless/test modes.

Эта инициализация намеренно общая не только для графического клиента. Server,
Mapper, Editor, tests и package flows используют разные flags и window modes,
но там, где это применимо, проходят через общий frontend setup.

При `Common.NonInteractive = True` системные окна ошибок не ожидают ввода:
сообщение и стек записываются в лог, а созданное приложение получает
`RequestQuit(false)` — тот же запрос завершения с ошибкой, что кнопка `Exit`
настольного окна. До создания приложения процесс сразу завершается с ошибкой.
Правило охватывает прямые вызовы `ShowErrorMessage` и запуск под отладчиком;
игровые экраны GUI сохраняют обычное поведение. Для графического frontend настройка
по умолчанию равна `False`.

`Common.FatalOnReportedError` (по умолчанию `False`) определяет, что неинтерактивный
процесс делает с записанной ошибкой. `False` — значение для процесса, который обслуживает
игроков: сообщение и стек пишутся в лог, процесс продолжает работу, а нефатальный отчёт,
например исключение, которое `report_and_continue` записал из-за сбоя скриптового
обработчика, прерывает только вызвавшее его действие; фатальная ошибка (`report_and_exit`,
`FO_STRONG_ASSERT`, сбой запуска) по-прежнему запрашивает завершение с ошибкой. `True`
предназначена для автоматических тестов и запусков под управлением агентов: любой отчёт запрашивает
завершение с ошибкой, поэтому прогон не пройдёт мимо ошибки. Для процесса без
неинтерактивного режима настройка ничего не меняет, а до создания приложения любая ошибка
завершает процесс.

`Common.ReportedErrorDialog` по умолчанию равен `True`. После создания интерактивного приложения
нефатальная ошибка открывает системное окно, только если включены и эта настройка, и флаг
`AppInitFlags::ShowMessageOnException`. Поток, сообщивший об ошибке, ждёт ответа пользователя.
При `False` приложение по-прежнему пишет ошибку в журнал и передаёт её обработчику исключений,
не дожидаясь ввода.

При фатальной ошибке и до создания приложения настройка не действует. Окно открывается,
если включён флаг или приложение не упаковано. `Window.Hidden` сбрасывает флаг после
загрузки настроек. Неинтерактивные процессы никогда не показывают окно. Прямые вызовы
`Application::ShowErrorMessage` обходят настройку. См. `IsErrorDialogWanted()` в `ApplicationInit.cpp`.

`IsNonInteractiveMode()` — свободная функция, объявленная в `Application.h` и
доступная до и после создания приложения. Headless frontend всегда возвращает
`true` независимо от `Common.NonInteractive`; его реализация `ShowErrorMessage`
напрямую пишет лог и запрашивает завершение с ошибкой. Графическая реализация
содержит обработку автоматического завершения и системное окно. Обработка сообщений
находится в `Application.cpp` и `ApplicationHeadless.cpp`; `ApplicationInit.cpp`
отвечает за раннее определение режима и установку exception callback.
`Window.Hidden` скрывает графическое окно и не выбирает headless-реализацию frontend.
Скрытое окно никогда не получает фокус от системы, поэтому движок считает его активным:
клавиша, которую держит инструмент агента, остаётся нажатой, а указатель стоит там, куда
его поставил инструмент, а не там, где системный курсор.

Средствам автоматизированного запуска графических приложений следует явно передавать `--Common.NonInteractive True`.
Инициализация читает этот параметр до конфигурации, поэтому отсутствующий или
неверный config не блокирует запуск окном ошибки. Во время startup hook проекта
обработка ошибок читает живые настройки, поэтому включение режима защищает и
ошибки внутри hook. При любом выходе из hook инициализация сохраняет итоговый режим
и очищает временное заимствование настроек до их перемещения или разрушения.
Далее действует итоговая настройка. Фатальное исключение по-прежнему
завершает процесс с ошибкой; нефатальная ошибка запрашивает обычное завершение.

`AppInitFlags::StandaloneClient` обозначает приложение отдельного клиента игрока,
включая его runtime DLL. Клиенты внутри серверного окна этот флаг не устанавливают.
Он управляет правилами native-курсора, заставкой экрана, цветом очистки,
стартовым fullscreen и always-on-top отдельного окна. Ресурсный конфиг загружается
до создания frontend: серверный имеет приоритет, при его отсутствии читается
клиентский. Флаг описывает приложение, владеющее этими сервисами; клиентские движки
создаются позже, и само их наличие флаг не устанавливает.

После инициализации клиент однократно записывает в журнал версию ОС, число ядер CPU, объём памяти, видеодрайвер SDL, режим дисплея и параметры окна; браузерная сборка также записывает user agent. Каждый renderer называет выбранное устройство и драйвер, а ухудшение возможностей помечает предупреждением. Эти сведения описывают окружение, но не заменяют приёмку GPU или платформы для релиза.

## Сервисы приложения

Публичная frontend-поверхность определена в `Source/Frontend/Application.h`.

### `Application`

`Application` владеет frontend-состоянием уровня процесса:

- главным и дочерними окнами;
- выбором активного окна;
- главным циклом: `RunMainLoop()` вызывает функцию кадра между приватными `BeginFrame()` и `EndFrame()`;
- границами рендеринга окна `BeginWindowRender()` / `EndWindowRender()`;
- открытием ссылок и пользовательскими message/progress/choice dialogs;
- регистрацией callback главного цикла;
- запросом выхода и ожиданием завершения;
- распознаванием touch gestures и обновлением состояния gamepad.

Интерфейс SDL переводит длину вектора каждого стика из диапазона 20–100% в 0–1
с сохранением направления. У двух курков независимые пороги. При отключении
активного контроллера снимок на один кадр показывает отсутствие устройства
до подбора замены. В этот момент нужно снять удерживаемый ввод.

### `AppRender` / `IAppRender`

`AppRender` — принадлежащий приложению facade над выбранным `Renderer`.
Клиентский и инструментальный код использует его вместо downcast к конкретному
GPU backend. Контракт включает:

- создание ресурсов через `CreateTexture()`, `CreateDrawBuffer()` и `CreateEffect()`;
- доступ к projection через `CreateOrthoMatrix()` и `GetProjMatrix()`;
- выбор target/depth range через `SetRenderTarget()` и `SetOrthoDepthRange()`;
- очистку target через `ClearRenderTarget()`;
- clipping через `EnableScissor()` и `DisableScissor()`;
- ориентацию render target через `IsRenderTargetFlipped()`.

`AppWindow::GetRender()` возвращает facade, принадлежащий конкретному real или
virtual window. Операции должны оставаться внутри владеющего window/engine
instance: render resources и settings встроенного клиента не являются globals
хоста.

### `AppWindow` / `IAppWindow`

Обязанности окна:

- size, screen size, position, display rect, focus и fullscreen state;
- minimize, blink, always-on-top, title, input grabbing и destruction;
- различение реальных OS windows и **virtual windows** (`IsVirtual()`), которые multi-client host композитит сам и рендерит в собственном virtual size;
- получение native `WindowInternalHandle` для render backends;
- использование `HeadlessWindowStub` в headless/stub contexts.

### Сведения о дисплее для выбора разрешения

`IAppWindow::GetDisplaySize()` возвращает размеры режима рабочего стола дисплея,
содержащего центр нативного окна. `GetDisplayModes()` возвращает уникальные
положительные пары ширины и высоты из полноэкранных режимов SDL этого дисплея;
разные частоты обновления и форматы пикселей не создают повторов размеров.
Оба метода заново определяют дисплей окна при каждом вызове, поэтому список
можно обновить после переноса окна на другой монитор. Единицы размеров совпадают
с шириной и высотой режима SDL.

Клиентский API Managed предоставляет те же сведения через
`Game.GetDisplaySize()` и `Game.GetDisplayModes()`. Виртуальные окна запрашивают
дисплей главного окна хоста. Null-renderer, headless и stub возвращают пустой
размер или список; ошибка нативного запроса даёт тот же результат. Вызывающий
код отвечает за минимальные и максимальные границы, стандартный список при
отсутствии данных и сохранение текущего логического разрешения. Запросы следуют
потоковому контракту нативного оконного frontend и не меняют окно, логическое
разрешение, полноэкранное состояние или частоту обновления.

### `AppInput` / `IAppInput`

Обязанности ввода:

- polling очереди `InputEvent`, очистка и добавление events;
- управление положением mouse;
- включение screen keyboard;
- clipboard text;
- gamepad state;
- нормализация mouse, keyboard, wheel, touch tap/double-tap/scroll/zoom.

При преобразовании platform mouse button в script-facing `MouseButton`
сохраняется конкретный id (`Left`, `Right`, `Middle`, `Ext0`/`Ext1`, ...).
Неизвестные native buttons игнорируются и не превращаются в primary click.
Низкоуровневые события переводятся в script events в
`ClientEngine::ProcessInputEvent()`.

Главный источник `InputEvent::MouseMoveEvent` — SDL mouse-motion. На backends,
где SDL даёт global mouse coordinates (Windows, macOS, X11 и разрешённые OS/2
drivers), `Application::BeginFrame()` также опрашивает global state, пока
приложение в focus. Если SDL motion event в кадре не было, но global position
изменилась, frontend синтезирует mouse-move. Поэтому cursor и edge scroll не
замирают, когда OS pointer выходит за окно. Тот же перевод host-to-active-window
преобразует координаты embedded virtual clients через display rect и
aspect-fit mapping.

### `AppAudio` / `IAppAudio`

Обязанности audio:

- сообщать, включён ли звук;
- устанавливать audio stream callback;
- преобразовывать audio formats;
- смешивать audio;
- lock/unlock устройства вокруг critical sections.

Поддерживаемые WAV/Ogg authoring profiles, AudioBaker delivery, поиск effects/music,
playback handles/spatial updates, repeat, volume и audible validation описаны в
[Audio](../../how-to/content/audio.md) и сгенерированном
[audio reference](../../reference/audio/index.md). Здесь описана platform
abstraction, а не правила authoring звука конкретной игры.

## Headless и stub modes

Для tools, tests, CI и platform staging важны два неграфических режима:

- `Source/Frontend/ApplicationHeadless.cpp` поддерживает работу без видимого client window.
- `Source/Frontend/ApplicationStub.cpp` предоставляет stub implementations render/input/audio/window interfaces.

Stub layer не является полноценным renderer. Он позволяет tests и
non-graphical flows проверять engine logic без GPU/window/audio device. Тест,
которому нужен видимый рендеринг, должен заявлять это явно и не полагаться на
stub behavior.

### Ограничение частоты кадров

`Application::RunMainLoop(frame, finish)` ведёт цикл desktop-клиента, Mapper, viewers, окна сервера и headless-сервера со встроенными клиентами, пока не запрошен выход. Частоту задаёт `FrameBalancer` (`Source/Common/Common.h`), которым владеет приложение. На iOS и Web кадр вызывает платформа, поэтому тот же вызов сразу возвращает `false`, а приложение выходит из `main` без завершающей очистки. После запроса выхода `Application` на любой платформе останавливает цикл и один раз вызывает необязательную функцию `finish`. Клиент передаёт туда свою очистку, потому что на iOS и Web код после цикла её бы не выполнил. Функция кадра рисует между началом и концом кадра, которые `Application` выполняет сам, поэтому вызывающий код не может оставить кадр без пары. Обе функции `noexcept` по типу, потому что iOS и браузеру некуда передать исключение: свои ошибки они обрабатывают сами. Ошибка в начале или конце кадра попадает в отчёт и завершает процесс. Цикл вызывает кадр напрямую, без обёрток, поэтому стек вызовов каждого кадра остаётся коротким; сохраняйте это свойство. При `Render.VSync = True` собственное ожидание выключено: представление кадра уже ждёт дисплей. Иначе положительный `Render.FrameRateCap` ограничивает частоту через `precise_sleep`; превышенный бюджет компенсируется более короткими ожиданиями следующих кадров, с долгом не более секунды. При `Render.FrameRateCap = 0` предела нет: после каждого кадра цикл только уступает процессор другим потокам. Обе ветви проверены в `Source/Tests/Test_Common.cpp`.

`Render.FrameRateCap` — только стартовое значение предела. `Game.SetFrameRateCap(fps)` меняет его прямо в балансировщике через `Application::SetFrameRateCap`, и уже текущий кадр завершается с новым пределом; ноль снимает предел. При смене предела накопленный долг времени сбрасывается. В сборках Web, Android и iOS, а на остальных платформах при включённом `Render.VSync` частоту кадров задаёт дисплей. Балансировщик там выключен, `SetFrameRateCap` ничего не меняет, а `GetFrameRateCap` возвращает частоту обновления дисплея вместо заданного числа. Браузеры эту частоту не сообщают, поэтому в сборке Web результат — ноль. У приложения без окна дисплея нет, и оно всегда держит собственный предел.

## Абстракция рендеринга

`Source/Frontend/Rendering.h` определяет renderer-facing types:

- `RenderType` — семейство backend.
- `EffectUsage` — категория эффекта при load/compile.
- `RenderPrimitiveType` — topology draw buffer.
- `BlendFuncType` и `BlendEquationType` — blend state из effect config.
- `DepthVariantType` и `EFFECT_DEPTH_VARIANTS` — slot варианта depth state отдельного draw.
- `Vertex2D` и `Vertex3D` — layouts вершин sprite/model paths.
- `RenderTexture` — texture/render-target resource backend с блокирующим чтением и запросом области.
- `RenderTextureReadback` — ожидаемый CPU snapshot пикселей; `ImmediateTextureReadback` хранит уже доступные на CPU pixels.
- `RenderDrawBuffer` — vertex/index storage, загружаемый в backend.
- `RenderEffect` — shader/effect со standard uniform и script-value buffers.
- `Renderer` — интерфейс, реализованный конкретными backends.

Для primitive batches из `SpriteManager::DrawPoints` поля `PosX/PosY` —
локальные pixel coordinates относительно `draw_area` с вычтенным scroll,
а `TexU/TexV` содержат `PrimitivePoint::TexUV + draw_area.xy`. Для устойчивых
к миру fragment effects один и тот же constant `TexUV` задаётся всем вершинам
batch: это абсолютная, привязанная к map origin pixel position anchor-hex
`_screenRawHex`. Shader восстанавливает абсолютный world pixel как
`gl_FragCoord.xy + InTexCoord`. Константный varying не даёт barycentric rounding
двигать noise; пространственное изменение предоставляет `gl_FragCoord`. Схема
устойчива к camera scroll/zoom, deformation fan triangles и parity offset-row
hex grid. `MapView::LightFanToPrimitves` вычисляет значение через
`GeometryHelper::GetHexOffset(mpos(0, 0), _screenRawHex)`, а
`Primitive_Light.fofx` использует его для world-stable jitter края света.
Нормализованная radial distance хранится в `PrimitivePoint::PointPosZ` и через
`InPosition.z` позволяет `smoothstep` плавно поднять brightness от нуля на rim.

`Source/Frontend/Rendering.cpp` владеет backend-independent helpers, включая
проверки allocation draw buffers и parsing effect configuration. Он читает
sections `Effect`/`EffectInfo`, pass count, blend settings и script-visible
buffers до передачи shader files конкретному backend.

### Чтение текстуры на CPU

`RenderTexture::GetTextureRegion(pos, size)` — **блокирующее** чтение. Оно подходит для инициализации, screenshot/dump и других операций, которым pixels нужны немедленно, но не для повторного picking внутри frame path. Оба пути требуют положительного размера прямоугольника внутри границ текстуры.

`RequestTextureRegion(pos, size)` записывает copy в точке запроса, учитывая предшествующие ему draws и clears. `RenderTextureReadback::TakePixels()` проверяет готовность без ожидания: до завершения возвращает `std::nullopt`, затем отдаёт pixels ровно один раз. Повторное получение после успеха бросает исключение. Ошибка чтения также бросает исключение: перед повторной попыткой нужно освободить неуспешный запрос; неподтверждённые пиксели нельзя считать готовыми. Layout pixels и порядок строк совпадают с `GetTextureRegion`. Запрос и его backend resources должны оставаться внутри lifetime владеющего renderer/context.

Сам запрос не на всех платформах неблокирующий; следующие fallback-пути входят в текущий контракт:

| Backend | Запрос и завершение |
| --- | --- |
| Null | CPU copy в `ImmediateTextureReadback`; результат готов сразу. |
| Direct3D 11 | `CopySubresourceRegion` в собственную staging texture; `Map` с `D3D11_MAP_FLAG_DO_NOT_WAIT` проверяет завершение. |
| OpenGL | Pixel-pack buffer и `glFenceSync`; `glClientWaitSync` с нулевым timeout проверяет завершение. Нужны sync, pixel-buffer и map-range capabilities; на Web и без этих capabilities запрос выполняет блокирующее чтение сразу. |
| Vulkan | Host-visible copy в записываемом frame command buffer между render passes; completed-frame tracking либо frame fence подтверждает готовность без submit/wait в запросе. Вне записи frame запрос использует блокирующий fallback. |
| SDL_GPU | Download transfer buffer в текущем command buffer; общий `SDL_QueryGPUFence` отслеживает завершение. Submission fence получают только buffers с readbacks; до submission результат не готов. |

`ModelSprite::IsHitTest` читает готовую CPU `vector<bool>` альфа-маску и запрашивает обновление, если проверяемая точка находится внутри границ спрайта; он не запускает и не забирает GPU readback. Обновления спрайта подготавливают первую маску без запроса выбора. Последующие копии требуют и устаревшего изображения (`DrawToAtlas`), и запроса обновления; они запускаются не чаще раза в 100 мс для каждого спрайта. Поэтому проверки при наведении обновляют анимированный силуэт без копирования каждый кадр; одна анимация не запрашивает копии непрерывно. Render update каждый кадр опрашивает единственный незавершённый readback независимо от интервала, сохраняя последнюю готовую маску до получения новых пикселей. **До готовности первой маски hit testing возвращает false.** Силуэт может отставать от rendered pose на интервал обновления плюс задержку readback без гарантированного срока завершения. Встраивающая игра также должна ограничить срок кэша сущности под курсором, чтобы неподвижный указатель увидел новую маску. Это клиентское представление/picking, не server-authoritative проверка попадания или боя. Обычный `AtlasSprite` строит маску из source pixels при загрузке. `RenderTargetManager` больше не содержит last-pixel-pick cache и API его инвалидации.

`ModelSpriteHitMask` владеет незавершённым запросом, потребностью и сроком обновления и готовой альфа-маской. Если запрос или получение пикселей бросает исключение, он освобождает запрос, помечает маску устаревшей, восстанавливает потребность обновления и передаёт ошибку вызывающему коду; последующие render updates повторяют чтение с учётом интервала копирования. Перерисовка и запрос обновления во время незавершённого чтения сохраняются после его завершения. `ModelSpriteHitMaskRetriesFailedReadback` проверяет первую маску и обновление уже готовой; `ModelSpriteHitMaskKeepsRedrawsWhileReadbackIsPending` закрепляет порядок перерисовок. `ModelSpriteHitMaskThrottlesRequestedCopiesButPollsPendingPixels` с детерминированным временем проверяет границу 99/100 мс, немедленный опрос готовности и отсутствие повторных копий без запроса. `ModelSpritePreparesItsHitMaskDuringRenderUpdate` проверяет начальную подготовку и выбор без чтения GPU с Null renderer; отрисованный backend отдельно проверяется первыми кликами с предварительным наведением и без него.

Тесты readback и маски модели не зависят от scripting backend. `ModelSpriteHitTestReadsItsMaskFromTheAtlas` в `Source/Tests/Test_ClientEngine.cpp` требует `FO_ENABLE_3D`, а не `FO_ANGELSCRIPT_SCRIPTING`; отдельные клиентские тесты AngelScript находятся в `Source/Tests/Test_AngelScriptClientEngine.cpp`. Выбор scripting backend не должен убирать проверку нативного рендеринга.

### Геометрия atlas спрайтов и моделей

`EffectUsage::QuadSprite` — историческое имя effect slot, а не ограничение на
четыре вершины. Sprite draw buffer является indexed triangle list; исходный
`AtlasSprite` может отправлять baked silhouette vertices/indices вместо
неявного rectangle из 4 vertices/6 indices. Все backends потребляют один и тот
же buffer, отдельного backend-specific polygon path нет.

Local mesh coordinates отсчитываются от точного bounding box выбранной
геометрии. Baked frame хранит исходный logical bitmap size и origin crop внутри
него, а individual sprite offset сохраняет исходный logical root. Screen
position и atlas UV являются affine mappings одной cropped coordinate, поэтому
scale, rotation, map projection, depth standing sprite и egg flags продолжают
работать для каждой вершины без пустых texture rows/columns. Map lighting
сохраняет плоскость полного bitmap quad: `DrawSprites` передаёт left/right
colors, а mesh vertex получает
`lerp(left, right, clamp((localX + sourceOffsetX) / sourceWidth, 0, 1))`.
Это положение по горизонтали в исходном bitmap, а не в crop или opaque contour;
из-за RGBA8 округление промежуточных mesh colors допускает отличие не более
одной единицы channel.

Baked polygon mesh используется только обычной отрисовкой полного изображения.
У каждой allocation остаётся корректный rectangle `GetAtlasRect()`, который
может быть меньше исходного logical image и смещён внутри него. Region crops,
tiled patterns, padded custom effects/outlines и mapper previews проецируют
physical rectangle обратно в logical coordinates через `SourceOffset`.
Region UV нормализованы к исходному image; transparent cropped margins
вырезаются из destination. Поэтому polygon crop не сдвигает и не растягивает
GUI 9-slice, repeated pattern, preview или source-region composition. Эффект,
создающий pixels за пределами silhouette, обязан использовать padded/quad path.

Runtime model sprite тоже может использовать cropped quad, но его logical
layout вычисляется автоматически. `.fo3d` больше не принимает `DrawSize` и
`ViewSize`; default render settings также не задают fallback dimensions.
`ModelAnimationInfo.foinfo` bounds schema v2 содержит aggregate root-space model
AABB, отдельный view AABB и AABB каждой animation. В сборках
`FO_ENABLE_3D` общий loader `EngineMetadata` один раз разбирает и проверяет весь
companion; renderer получает immutable model records из registry вместо второго
client config parser/cache bounds.

Клиент проецирует enabled animation bounds через active base transform и
вычисляет extrema для любого continuous facing angle. Body и projected shadow
задают animation-wide `DrawRect` и dimensions active logical scratch frame.
View bound — это box [клипа покоя](../../how-to/content/model-animation.md#поза-покоя), первой
записи `Anim` модели с положительной длительностью, а у модели без клипов — box статичной
геометрии; проекция по всем направлениям даёт устойчивый
`ViewRect`. Logical frame — tight extent текущей animation, выровненный вверх к
sprite frame scale, но не к power of two. Ground root находится в точном
projected pixel `(-DrawRect.x, -DrawRect.y)`, доступном через
`ModelInstance::GetFramePivot()`, а не в фиксированной доле frame. Поэтому
low/center-origin creature не резервирует пустую высоту. `ViewRect` исключает
shadow и не зависит от меняющегося atlas crop, чтобы name, coarse picking,
transparent eggs и flying text не дёргались при turn/animation.

View rectangle начинается с baked bound клипа покоя. Live weighted pose не
участвует: накопление per-frame vertices растянуло бы name rectangle по всему
root motion clip. Selected child models учитываются через baked link envelopes.
`SelectModelViewBounds` заменяет view покоя полным текущим
animation-plus-link envelope только тогда, когда его projected top ниже, поэтому
prone/corpse configuration опускает name, а поднятое оружие не поднимает его.
`Critter.GetTopScreenPos` возвращает экранную позицию середины верхнего края
этого прямоугольника. Проект, который рисует там текст, прибавляет свои смещения сам.

`SelectModelViewBounds` позволяет view целиком следовать **вниз** за active
animation: если после тех же base transform/projection baked box clip имеет
более низкий top, берётся весь box clip. Сравнение выполняется в projected
space, что важно для imports с `RotX = +/-90`. Corpse/prone body иначе оставил бы
name на standing height; при этом более широкий lying pose требует полного box.
Повышенный weapon/overhead swing игнорируется, поэтому name не поднимается во
время удара. Оба input baked per clip, и результат не дрейфует внутри animation.

Автоматический логический кадр рисуется в переиспользуемый scratch render target
с масштабом 1x, 2x или 4x в зависимости от качества персонажа. На уровне 0 при 4x
арендуется ещё один target 2x для первого из двух уменьшений.
Фабрика спрайтов моделей хранит совпадающие размеры в LRU-кэше с мягким бюджетом
8 x 1024 x 1024 цветовых пикселей (32 MiB RGBA плюс память глубины конкретного backend).
Кадр, превышающий этот бюджет, занимает кэш один. Очистка sprite cache освобождает
все scratch targets и сбрасывает заимствованную текстуру blit effect до удаления
её владельца; atlas allocations живых спрайтов и общие материалы моделей остаются
валидными. Бюджет ограничивает удерживаемые промежуточные цветовые пиксели, а не
всю память рендерера и не фиксированное число targets.
Клиент объединяет baked active-animation bounds с per-animation AABB выбранных
direct non-particle child links, parent clips которых активны. Если matching
clip не активен либо link вложен под другой child rig, используется baked
aggregate link envelope. Затем восемь выбранных corners проецируются по facing
sweep. Это удерживает layer/equipment geometry в facing-independent fixed frame,
не резервируя полный all-animation travel rigid attachment и не выполняя
per-frame weighted-vertex walk. Envelope расширяют только emitting particle
systems; dormant effect ничего не резервирует и попадает в bounded expansion
pass, если начинает emission.

Dynamic draw envelope задаётся `ModelSpriteBounds::Rect`: baked geometry,
projected shadow, live particles и full frame, принудительно выбранный effect.
Это внутренний renderer contract, который определяет frame и atlas crop.

[Качество персонажей](../../how-to/content/model-format.md#качество-персонажей-на-карте)
задаёт масштаб растеризации независимо от логического кадра и области атласа.
На максимуме движок использует буфер 4×, если он помещается, и дважды
уменьшает изображение вдвое с билинейной фильтрацией. На высоком и среднем
уровнях используется 2×, на низком 1×. При `Model.Quality`, равном `Automatic`,
`Maximum` или `Balanced`, модели интерфейса получают максимальное качество. Для одиночного меша без разрезов, вложений
и особых эффектов можно повторно использовать последний буфер. После расчёта
позы должны совпасть время кадра, модель, текстуры, проекция, свет, параметры
тени, уровень детализации, опора и все мировые матрицы. События и маски
выбора остаются индивидуальными.

`Model.DisableShadows = True` отключает тени и поля кадра, которые для них
нужны. Средний и низкий уровни
сохраняют проекционную тень без размытия. На остальных уровнях
тень остаётся с жёстким краем, пока `Model.ShadowBlur` не задаёт
радиус размытия в логических пикселях спрайта; `0` сохраняет жёсткий край. Размытая
тень стоит одного дополнительного переключения target. Factory model sprite рисует
только shadow passes в mask target, взятый из intermediate cache, затем рисует mask в
scratch frame через engine-внутренний эффект `ModelShadow_Blur`, который размывает её
при наложении, и поверх результата рисуются body passes. Ядро наложения — фиксированная
separable гауссиана по текселям mask -4..4, читаемая 5x5 билинейными выборками, поэтому
её sigma не превышает двух текселей mask. Больший радиус вместо этого рисует более
грубую mask: до радиуса `4` mask имеет один тексель на логический пиксель, а дальше
целочисленное уменьшение `ceil(radius / 4)` удерживает sigma ядра в досягаемости, так что
любой радиус стоит тех же 25 выборок на пиксель frame. Mask занимает всю свою target, а
sampler с clamp повторяет её край. `RenderEffect::ShadowPassesOnly` оставляет в mask только
shadow passes, а `RenderEffect::DisableShadow` убирает их из frame. `DrawRect` и
`ModelSpriteBounds::Rect` резервируют вокруг projected shadow по `1.25` радиуса, чтобы fade
заканчивался внутри frame и atlas crop; `ViewRect` и lighting frame не сдвигаются.
Отрицательный или не конечный радиус означает жёсткий край, радиус ограничен значением
`16`. Frame target арендуется, пока mask ещё предстоит прочитать, поэтому эта аренда
никогда не вытесняет mask; пара может превысить бюджет cache для одного слишком большого
frame, как уже может один такой frame. Полутень — обычная альфа спрайта: picking
следует `Render.SpriteHitAlphaThreshold`.

`Game.GetDrawCritter3dBounds` предоставляет два стабильных layout rectangles.
`DrawRect` является conservative envelope baked active clip и selected links
вместе с projected shadow и предназначен для diagnostics renderer layout.
`ViewRect` является semantic interface bound: обычно он использует
envelope клипа покоя, а при необходимости выбирает полный более низкий
prone/active clip. GUI portraits и world overlays используют его вместо более
крупного draw envelope. Отдельный pose rectangle удалён, поскольку дублировал
тот же contract active model occupancy, что и `DrawRect`, без собственного
поведения.

Уже emitted world-space particles не масштабируются вместе с model. Fit по
внутреннему `Rect` создал бы feedback loop, уменьшающий model при неизменном
размере particles. Effects входят во frame, но не в interface fit.

Если exact envelope больше, frame расширяется и
перерисовывается. Последовательные frame placements объединяются как
root-relative intervals, поэтому соседние округлённые pivots или живая
world-space particle не заставляют стабильный frame бесконечно чередоваться.
Interval anchor знаковый: tight frame может целиком находиться по одну сторону
от model root, оставляя pivot за пределами frame; bounded retry loop всё равно
отклоняет действительно unbounded layout.

Layout helpers без live GPU используют
`AppRender::MIN_ATLAS_SIZE / FRAME_SCALE`
(`MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION`) как portable logical limit; atlas
limit bake host не является контрактом игрового устройства. Scratch texture
model sprite ограничивается по обеим сторонам `Model.MaxSpriteTextureSize` и
atlas текущей машины. Envelope сверх limit рисуется с crop, а bounded retry loop
по-прежнему отклоняет layout, который не сходится внутри limit.
`ModelInstance::SetupFrame` также отклоняет logical
`draw_size * FRAME_SCALE` выше `AppRender::MAX_ATLAS_WIDTH` /
`MAX_ATLAS_HEIGHT` текущей машины, называя model и оба размера до анонимного
device texture-allocation failure. Meshes, отключённые собственным default link
модели в `.fo3d`, не входят ни в drawn, ни в pose bounds; runtime учитывает
default `DisableMesh` так же, как layer/attachment, удерживая geometry внутри
baked layout budget.

В atlas
выделяется и копируется только selected region, а crop origin отражается в
sprite offset, сохраняя root, hit test и map position.

Active layer/child tree расширяет base view покоя и aggregate lighting
bounds. Animation switch может обновить `DrawRect`/scratch frame, но `ViewRect`
использует накопленный view envelope model+layers и не заменяется временно
меньшим view покоя root model. Left/right map-light colors выбираются в
root-relative crop endpoints configuration envelope, поэтому изменение scratch
size не меняет light mix, а wide gear не clamp-ится к base-model endpoints.

Внутри одного active animation/combined-mesh envelope следующие pose changes
только расширяют slot. Identity envelope меняется после стабилизации enabled
body/movement tracks, изменения generated mesh composition или shadow coverage;
это разрешает одно shrink к новому stable envelope вместо накопления всех
animation за lifetime. Direction в identity не входит. Новая allocation
резервируется и копируется до публикации frame/crop; неудача оставляет старую
allocation live и планирует retry.

Model-attached particles используют live bounds, которые сообщает их runtime, пока
есть живые частицы. Без живых частиц место не резервируется. При активных
particles выбирается весь current frame. При изменении scratch
frame уже emitted atlas-space particles rebased до rerender. Non-default model
effects отключают tight crop. Это не bound для shader displacement: эффект,
сдвигающий vertices за обычную geometry, требует отдельного conservative
контракта.

`Game.DumpAtlases()` и команда Mapper **Dump atlases** аннотируют read-back PNG,
не меняя runtime texture: magenta — triangle edges, cyan — mesh vertices,
yellow rectangle — implicit quad, red X — explicitly empty baked frame.
`AtlasSprite` владеет mesh metadata, а live allocation хранит nullable
non-owning observer и очищает его при release, поэтому reused slot не показывает
stale geometry.

`AtlasSprite` отдельно хранит authored logical size/offset и cropped allocation.
Mesh vertices размещаются через `SourceOffset` в logical canvas, UV локальны к
crop. Поэтому `GetSize()`, `GetOffset()`, scale и hit testing сохраняют исходный
контракт даже после удаления transparent borders: экономия texture memory не
видна GUI layout, anchors или input routing.

Runtime allocation остаётся per image, но `TextureAtlasLayout` использует
dynamic MaxRects вместо order-sensitive guillotine tree. Он хранит overlapping
maximal free rectangles, выбирает best short-side fit, затем long-side fit и
wasted area без rotation. Manager сравнивает fit во всех существующих atlases
данного type и только затем создаёт page; при equal score выбирается старый
atlas. Packed rectangle уже включает one-pixel texture border, поэтому padding,
sprite pixels и UV не меняются.

Каждый спрайт сохраняет эту one-pixel рамку: линейно фильтруемая выборка на краю
увеличенного спрайта читает её. Запечённые изображения загружают в рамку свои краевые
пиксели. Спрайты моделей и частиц сначала рисуются в scratch target, поэтому их
копирование в atlas — один batch из девяти quad, собранный `MakeAtlasPlaceCopies`:
спрайт, затем его краевые тексели, повторённые в рамку. Рамка, оставленная прежним
occupant этого места, на увеличенном спрайте видна как кайма или линия.

Текстуры моделей лежат на общих страницах `AtlasType::MeshTextures` размером
4096 × 4096, поэтому части одного персонажа и даже разные модели могут рисоваться
с одной страницы. Текстуры частиц, в том числе прикреплённых к модели, занимают
отдельные страницы `AtlasType::ParticleTextures` размером 1024 × 2048. Оба размера
ограничены пределом графического API. На устройстве с пределом 2048 текстуры моделей
расходятся по нескольким страницам: вызовов отрисовки становится больше, картинка
не меняется. В этих пределах страница создаётся крупнее, если изображение с рамкой
не помещается: текстуре частиц шириной 1024 пикселя с учётом рамки нужны 1026 пикселей.

`ModelSpriteFactory` загружает текстуру через `LoadSpriteAsQuad` вместе с первой
моделью, которая её использует, и хранит ссылку на спрайт, поэтому следующие модели
берут уже занятое место. Остальные условия объединения мешей описаны
в [руководстве по материалам моделей](../../how-to/content/model-format.md).

Font sheets, model material textures, particle maps и Spine attachment textures
— rectangular consumers: authored glyph/normalized UV адресуют весь source
bitmap, а consumer получает только atlas rect без `SourceOffset`. Они загружаются
через `ResourceManager::LoadSpriteAsQuad`, который использует baked mesh metadata
только для восстановления исходного logical canvas перед upload. Обычный
`AtlasSprite` раскрыл бы crop dimensions и сдвинул UV. Runtime-generated model и
particle sprites уже занимают rectangular allocations и восстановления не
требуют.

Каждый live sprite владеет engine `unique_del_*` handle на encapsulated,
stable-address `TextureAtlasLayout::Allocation`. Release очищает mesh observer
и за constant time возвращает rectangle прямо в free list. Список не coalesce-ится
сразу: после placement miss `DefragmentFreeRectangles` перестраивает точный
maximal set из live allocations до создания новой page. Prune содержащихся
rectangles запускается только после роста значительно выше результата прошлого
prune и индексирует keepers по coarse atlas cells, не выполняя full scan на hot
path. Surviving sprites, pixels и UV не двигаются; settings и serialization не
меняются.

`TextureAtlasManager::CleanupAtlases()` удаляет пустые pages вместе с принадлежащими manager render targets, включая `OneImage`. `ResourceManager` вызывает очистку после вытеснения sprite cache; она выполняется и перед созданием новой page. Page с любой live allocation сохраняется: pixels не перемещаются, UV не меняются. Границу проверяют `ExpiredOneImageAtlasReleasesRenderTarget` и `AtlasCleanupReleasesOnlyEmptyPages`.

`Render.DrawWireframe` включает backend-independent geometry overlay.
`SpriteManager` копирует реально отправленные triangle edges после position,
scale, rotation, map projection и standing depth, затем рисует opaque magenta
line list поверх normal pass. Видны и два triangles обычного quad, поэтому
toggle не зависит от `SpriteMesh.Enabled`. По умолчанию он выключен и не меняет
draw buffer, atlas или baked resource.

## Render backends

Компилируемый набор `RenderType` и способы выбора:

| `RenderType` | Выбор | Текущий контракт |
| --- | --- | --- |
| `Null` | `Render.NullRenderer` или headless/stub path | Реализованный CPU-only backend проверки без видимого GPU output. |
| `OpenGL` | `Render.Backend = OpenGL` или предпочитаемый backend, если в сборке нет ни Direct3D, ни Vulkan | Реализованный native OpenGL/OpenGL ES/WebGL; render targets перевёрнуты. |
| `Direct3D` | `Render.Backend = Direct3D` или предпочитаемый backend любой сборки Windows | Реализованный Direct3D 11; render targets не перевёрнуты. |
| `Vulkan` | `Render.Backend = Vulkan` или предпочитаемый backend, если он есть в сборке, а Direct3D нет | Реализованный dynamically loaded Vulkan; render targets не перевёрнуты. |
| `SDLGpu` | Только `Render.Backend = SDLGpu`, при необходимости с `Render.SDLGpuDriver` | Реализованный явный SDL_GPU поверх Vulkan/Metal; render targets не перевёрнуты. |

Backend называет `Render.Backend`. Пустое значение берёт первый из собранных в
порядке Direct3D, Vulkan, OpenGL; SDL_GPU работает, только если его назвать.
Слово не из этого списка и backend, которого нет в сборке, останавливают запуск
ошибкой `SettingsException` с именем настройки и значением; неизвестное слово ещё
раньше отвергает запекание. При `Render.NullRenderer = True` ничего не рисуется,
что бы ни стояло в `Render.Backend`. Это не health-probing fallback chain: после
создания backend ошибка init возвращается наружу, и другой backend не пробуется.
Прямого Metal backend нет; на поддерживаемых сборках Apple путь к Metal проходит
через SDL_GPU с `Render.Backend = SDLGpu` и `Render.SDLGpuDriver = metal`.

Vulkan и SDL_GPU включаются по умолчанию в non-headless/non-Web builds и
отключаются `FO_DISABLE_VULKAN` / `FO_DISABLE_SDL_GPU`. Сборка использует
vendored SDL headers/drivers, а не внешний Vulkan SDK. OpenGL, Direct3D и
platform flags задаёт platform branch в `BuildTools/cmake/stages/Init.cmake`.

### Null renderer

`Source/Frontend/Rendering-Null.cpp` реализует `Null_Renderer`, `Null_Texture`,
`Null_DrawBuffer` и `Null_Effect`. Backend нужен tests/headless flows без GPU,
но всё равно проверяет dimensions, buffer counts, render-target state и доступ
к texture regions, поэтому ловит многие нарушения API.

Очистка render target ничего не стоит, пока пиксели не нужны: texture запоминает
цвет очистки и заполняет память только перед частичным обновлением. Сторона
страницы атласа ограничена 4096 пикселями.

Начало scissor может иметь отрицательные координаты, а сама область — выходить
за пределы render target, как на GPU backend. Это поддерживает частично скрытые
за краем экрана панели GUI. Отрицательные ширина и высота остаются ошибкой;
области чтения и записи текстуры по-прежнему требуют координат внутри неё.
Оба условия покрыты секциями scissor в `NullRenderer`.

### OpenGL renderer

`Source/Frontend/Rendering-OpenGL.cpp` реализует OpenGL/WebGL path:

- создаёт SDL/OpenGL или WebGL context;
- загружает и проверяет GL entry points/extensions;
- ограничивает atlas через `AppRender::MAX_ATLAS_SIZE` и backend limits;
- создаёт textures, draw buffers и effects;
- загружает vertex/fragment shader через effect loader;
- сообщает `IsRenderTargetFlipped() == true`;
- укладывает требуемые shader uniform blocks в один bump-allocated UBO, zero-initializes отсутствующие blocks, делает один `glBufferSubData` и связывает ranges через `glBindBufferRange`;
- в Web даёт каждому draw собственный маленький uniform buffer из пула, который `Present()` начинает заново. Браузер может копировать uniform buffer целиком для каждого draw после его обновления (так делает Chrome на Windows), и с общим буфером в мегабайты частоту кадров ограничивает GPU process;
- в Web проверяет ошибки GL раз в 60 вызовов `Present()`, а с `Render.BackendDebug` — на каждом. `getError` останавливает страницу, пока браузер не выполнит кадр, а GL хранит ошибку до чтения, поэтому клиент по-прежнему останавливается на ней, самое большее на 60 кадров позже;
- пропускает redundant `SetRenderTarget` для уже применённого target; cache invalidates при resize/destruction, а texture creation восстанавливает текущий framebuffer.

OpenGL — основной путь WebAssembly/WebGL; изменения проверяются по
[сборкой, упаковкой и отладкой в браузере](../../how-to/platforms/web-debugging.md).

### Direct3D renderer

`Source/Frontend/Rendering-Direct3D.cpp` реализует Direct3D 11:

Renderer загружает запечённый `-dxbc` bytecode: runtime-компиляции HLSL и
зависимости от `d3dcompiler_47.dll` нет. Обычный минимум устройства — feature
level 10.0. Сборка без 3D может принять level 9.3, если эффекты запечены с
`Render.Direct3DLevel9`; сборка с 3D никогда не создаёт 9.3 device.
Для 9.3 размер atlas ограничен 4096 пикселями, point-list draws выполняются
без index buffer. Levels 9.1 и 9.2 не поддерживаются.

При создании устройства сначала запрашивается feature level 11.1. Если старый runtime Direct3D 11.0 отвергает весь список с `E_INVALIDARG` (в частности, Windows 7 без platform update), движок повторяет тот же запрос hardware или WARP без 11.1. Остальные ошибки остаются обычными ошибками создания устройства. Журнал содержит выбранный feature level и, если доступно, DXGI adapter, идентификаторы vendor/device, версию пользовательского драйвера и объём видеопамяти.

- создаёт D3D device, swap chain и render-target resources;
- не фиксирует refresh rate windowed swap chain, оставляя выбор desktop compositor;
- создаёт textures/staging textures, draw buffers, constant buffers и effects;
- загружает vertex/pixel shaders через effect loader;
- при resize пересоздаёт backbuffer/depth resources;
- сообщает `IsRenderTargetFlipped() == false`.

Изменения Direct3D проверяются в Windows build/debug flow встраиваемого проекта.

**Отсутствие GPU не заминается, а отвергается.** Когда аппаратного устройства нет, DXGI охотно
возвращает программный растеризатор WARP, который рисует каждый кадр на CPU: клиент после этого
запускается, работает и играть в него нельзя. Теперь такая подмена — явный выбор:
`Render.AllowSoftwareRenderer` (по умолчанию выключен) разрешает её для диагностики или машины без
дисплея, а лог называет устройство `Warp`, чтобы медленная сессия не оставалась загадкой. С
выключенной настройкой создание устройства падает громко, а не выдаёт клиент, который лишь выглядит
играбельным.

### Vulkan renderer

`Source/Frontend/Rendering-Vulkan.cpp` реализует Vulkan. Он включён по умолчанию
(кроме `FO_DISABLE_VULKAN`, headless-only и Web) и не требует внешнего Vulkan
SDK: headers приходят из vendored SDL3
(`ThirdParty/SDL/src/video/khronos`), loader разрешается динамически.
`Render.Backend = Vulkan` выбирает его явно; без этого он — предпочитаемый
backend сборки, в которой нет Direct3D.

`vulkan-1.lib` не линкуется. Файл компилируется с `VK_NO_PROTOTYPES`, а
`SDL_Vulkan_LoadLibrary` и `SDL_Vulkan_GetVkGetInstanceProcAddr` загружают
entry points через X-macro table. Поэтому binary не имеет load-time import
`vulkan-1.dll` и запускается без Vulkan runtime, пока backend не выбран; при
выборе отсутствие runtime даёт ошибку `SDL_Vulkan_LoadLibrary`.

Основные свойства:

- **Одна queue, два frames in flight.** `VULKAN_FRAMES_IN_FLIGHT = 2`; каждый slot содержит command buffer, fence, acquire semaphore, descriptor pool, mapped uniform bump buffer, staging ring и deferred-destroy queue. `BeginFrame()` ждёт fence своего slot, очищает deferred destroys, resets pools, acquires swapchain image, clears и начинает render pass. `EndFrame()` submits и presents. Render-complete semaphores принадлежат swapchain images, acquire semaphores — slots. Fence гарантирует завершение всех более ранних submissions этой queue.
- **Deferred destroy per slot.** `Destroy*Safe(...)` добавляют handles в current slot; queue очищается после ожидания его fence. Разные helper names нужны из-за integer handles на 32-bit. Всегда используется `VK_NULL_HANDLE`. Swapchain recreation делает `vkDeviceWaitIdle`, очищает все queues и перестраивает synchronization.
- **Effect pipelines используют deferred destroy.** `Vulkan_Effect::~Vulkan_Effect` добавляет свои pipelines, pipeline layout и shader modules в queue текущего slot: effect может выгружаться, пока in-flight frame ещё ссылается на его pipeline, и немедленное уничтожение нарушает `VUID-vkDestroyPipeline-pipeline-00765`. Teardown рендерера очищает оставшиеся записи на простаивающем device.
- **Uploads и requested readbacks записываются в frame command buffer; блокирующее чтение flush-ит его.** `UpdateTextureRegion` временно завершает render pass и пишет barrier/copy/barrier в frame buffer через staging ring, сохраняя порядок предшествующих clears/uploads. `RequestTextureRegion` также записывает copy между render passes без mid-frame submit/wait; `TakePixels` проверяет completed-frame index либо submission fence. `GetTextureRegion` по-прежнему вызывает `FlushFrameCommandBufferMidFrame()` (submit записанного prefix, wait idle, возобновление recording), затем immediate staging copy. Uploads и readback requests вне записи frame используют immediate path. Новые immediate-queue операции должны сохранять эти границы порядка и готовности.
- **Dynamic geometry использует per-draw-buffer/per-slot ring pools.** Каждый `DrawBuffer::Upload` берёт следующий persistently mapped HOST_VISIBLE buffer текущего slot. Ring resets при первом acquire нового frame после fence. Capacity grows только при необходимости; steady state — memcpy без create/allocate/free на каждый draw. Static buffers используют one-off staging в device-local memory.
- **Shaders baked с `highp`.** `mediump` превращается в SPIR-V `RelaxedPrecision`, который Vulkan drivers могут выполнить как FP16; большие time/world values переполняются и дают black output. Effect baker поэтому выдаёт `precision highp float`.
- **Backbuffer metrics обновляются при resize без обязательного `SetRenderTarget`.** `ApplySwapchainTargetMetrics()` вызывается при выборе backbuffer, `OnResizeWindow()` и deferred recreation. Это важно для host ImGui, который рисует прямо в swapchain.
- **Два fixed descriptor set layouts.** Set 0 — uniform buffers, set 1 — combined image samplers. На draw backend выделяет sets из per-frame pool и пишет uniforms в один host-visible bump buffer; binding берётся из reflected `EffectInfo`.
- **Контракт `.fofx`.** Uniform blocks объявляются как `layout(set = 0, binding = N, std140)`, samplers — `layout(set = 1, binding = N)`. Пропущенный `set` помещает всё в set 0, создаёт descriptor mismatch/never-updated validation errors и может привести к device loss. OpenGL/Direct3D имеют отдельные namespaces и такой дефект там не проявляют.
- **Полнота uniforms.** Descriptor set обязан записать каждый используемый block, поэтому required-but-unset standard buffers zero-initialized перед upload.
- **Surface format.** Swapchain использует `VK_FORMAT_B8G8R8A8_UNORM` / `SRGB_NONLINEAR`, проверенный через surface formats. Texture render targets используют тот же color format для совместимости render pass; CPU upload/readback меняет R/B.
- **Present mode следует `Render.VSync`.** VSync использует FIFO; при выключенном VSync предпочтительны IMMEDIATE, затем MAILBOX. Выбор логируется при creation/recreation.
- **Orientation.** `IsRenderTargetFlipped() == false`, ortho использует Y-up как другие backends; Vulkan Y-down компенсируется negative-height viewport Vulkan 1.1. Матрицы остаются одинаковыми, что важно для CPU-side model camera math и front-face winding.
- **Point primitives.** Из-за ограничений SPIRV-Cross `POINT_LIST` отображается в `TRIANGLE_LIST`; текущий content point rendering не использует.
- **Physical device.** Предпочитается discrete GPU с graphics+present queue family и swapchain extension.
- **Validation.** При `Render.BackendDebug` или debug build доступный `VK_LAYER_KHRONOS_validation` пишет сообщения `[VkLayer/...]` через `VK_EXT_debug_utils`.

Выделение изображения публикует выходные handles только после успешных creation,
memory allocation и binding. Отказ API не передаёт владение значениями его
outputs. Конструктор texture защищает
подтверждённые views, images и memory; при восстанавливаемом отказе после начала
recording сбрасывает staging command buffer вне состояния pending до
освобождения записанных в нём ресурсов. Успешное создание тоже сбрасывает этот
buffer перед публикацией sampling layout.

Синхронный staging helper используется конструктором texture, blocking readback,
immediate texture uploads и static-buffer copies. Submit host/device OOM остаётся
восстанавливаемым по гарантии Vulkan о неизменности объектов. Другие submit errors,
любой отказ wait после успешного submit и отказ recovery reset синхронно выводят
stage/result и вызывают native
[`exit_app_immediately`](../../reference/native/essentials.md). Раскрутка стека
с очисткой GPU-ресурсов или остановкой приложения не выполняется. Этот контракт
принадлежит синхронному helper; frame submission и deferred destruction имеют
отдельных владельцев.

Проверяйте Vulkan на машине с рабочим runtime и, для validation output, Khronos
validation layer. Запускайте visible client с
`Render.Backend=Vulkan Render.BackendDebug=True`; в log должно быть ноль
`[VkLayer/...]` errors. Vulkan SDK не является build prerequisite движка.

### SDL_GPU renderer

`Source/Frontend/Rendering-SDLGpu.cpp` реализует opt-in backend SDL3 `SDL_GPU`,
который достигает Vulkan и Metal через vendored drivers. Движок передаёт shaders
в форматах SPIR-V и MSL, поэтому D3D12 driver из SDL, которому нужен DXBC или
DXIL, недоступен. Backend включён по умолчанию (`FO_HAVE_SDL_GPU`), кроме
headless-only/Web и `FO_DISABLE_SDL_GPU`, но работает только с
`Render.Backend = SDLGpu` и никогда не бывает предпочитаемым.
`Render.SDLGpuDriver` может зафиксировать driver `vulkan` или `metal`; если на
машине его нет, запуск останавливается, а при пустом значении driver выбирает SDL.
`Render.BackendDebug` включает debug mode.

К Metal driver применяйте те же visible/shader/interaction/performance gates,
что и к Vulkan.

Основные свойства:

- **Immediate-mode поверх explicit passes.** `Context` держит не более одного open render/copy pass; passes открываются lazy, clear хранится до load-op, uploads идут через cycled transfer buffers. Блокирующее `GetTextureRegion` submits и ждёт fence. `RequestTextureRegion` материализует pending clears и записывает download в текущий command buffer без такого ожидания; `Present()` получает общий submission fence только для buffers с readbacks. `TakePixels()` проверяет fence, а блокирующий flush отмечает readbacks завершённого buffer готовыми.
- **Backbuffer proxy.** Рендеринг идёт в RGBA8 proxy, затем `Present()` blit-ит его в swapchain. Это сохраняет uniform color formats и безопасные mid-frame flushes.
- **Pipeline cache per effect.** Immutable pipelines keyed по pass, topology, наличию depth, `DisableBlending`, итоговому режиму отсечения граней и итоговому варианту depth.
- **Отдельные SDL shader flavors.** SDL_GPU требует per-stage descriptor sets (vertex sampler/UBO sets 0/1, fragment sets 2/3), поэтому baker выдаёт `-spv_sdl`, remapped `-msl_*` и `[EffectInfoSdl]`. Native Vulkan `-spv` не меняется.
- **Push uniforms.** `SDL_PushGPU{Vertex,Fragment}UniformData` отправляет до четырёх slots per stage на каждый draw; baker проверяет limit. Public optionals effect сохраняют persistent semantics других backends.
- **`ProjBuf`/`MainTexBuf` caller-owned при наличии.** Backend auto-fills их только при `_needX && !X.has_value()`, затем resets лишь эти два. Это критично для 3D: `ModelInstance` передаёт model projection; без проверки skinned mesh оказался бы вне atlas. Остальные externally fed buffers также не перезаписываются и сохраняются между draws.
- **Общие black-map fixes.** `highp` SPIR-V и wrapped shader time исключают FP16 overflow и `sin(large time)` NaN.
- **Topology/orientation/depth.** `POINT_LIST` становится `TRIANGLE_LIST`, `IsRenderTargetFlipped() == false`, ortho использует depth `[0,1]`, depth texture — `D24_UNORM` или `D32_FLOAT`. Max atlas size 4096 из-за отсутствия query в SDL_GPU.

Отказ отправки или ожидания помечает все чтения этого command buffer неуспешными.
Дальнейшие вызовы `TakePixels()` бросают исключение, вместо вечного ожидания или
получения неподтверждённых байтов transfer buffer. Только успешное ожидание делает
чтения блокирующего flush готовыми. Когда renderer возобновит работу, вызывающий
код может освободить неуспешные запросы и записать новые.

Запускайте client scene с `Render.Backend=SDLGpu Render.BackendDebug=True`,
проверяя видимые map и GUI без validation errors рядом с default backend. Для
driver-specific claim явно задавайте `Render.SDLGpuDriver`.

## Render targets и клиентский мост

`Source/Client/RenderTarget.h/.cpp` связывают high-level drawing code с backend
textures. `RenderTargetManager`:

- создаёт render targets с optional depth и linear filtering;
- выделяет `RenderTexture` через `IAppRender::CreateTexture()`;
- сохраняет и восстанавливает предыдущий backend target при allocation/clear;
- поддерживает stack `PushRenderTarget()` / `PopRenderTarget()`;
- очищает current target;
- изменяет размеры targets;
- удаляет targets, очищает stack и умеет dump textures для диагностики.

`MapView`, `SpriteManager`, `ModelSpriteFactory` и `ParticleSpriteFactory`
используют targets для map layers, light buffers, model/particle atlas render,
hit testing и offscreen composition.

Manager владеет каждым созданным target; `MapView` заимствует targets карты и освещения, а с первого flush effect, который читает indoor mask, — и target маски, и освобождает их все в `OnDestroySelf()`. Сначала queued sprite draws выполняются через flush, пока их текстуры живы. Перед удалением indoor mask и перед сменой её размера `EffectManager::ClearIndoorMaskTexture()` очищает только совпадающие borrows `IndoorMaskTex` во всех cached effects, включая эффекты, уже не выбранные для map flush. Mask другой живой карты и окружающий target stack остаются целыми. `GetRenderTargetCount()` считает targets во владении manager для lifecycle diagnostics, а не backend memory или driver residency.

`Source/Tests/Test_ClientEntityLifetime.cpp` закрепляет повторное освобождение при настройках по умолчанию, с flush effect, который читает indoor mask, и при direct draw (`MapViewRenderTargetsAreReleasedOnDestroy`), размер маски после смены размера экрана (`MapViewIndoorMaskFollowsTheScreenSize`), а также queued draws, cached effects, другую живую карту и outer target (`MapViewDestroyClearsOnlyItsCachedIndoorMaskReferences`). Hardware memory и видимая приёмка переходов между картами проверяются отдельно.

`MapView::DestroyRenderTargets()` используется и при выгрузке, и в construction-failure guard: удерживаемые скриптовые handles не задерживают удаление targets. Границы проверяют `ClientMapUnloadReleasesRenderTargetsWithRetainedHandles` и `ClientMapConstructionFailureReleasesRenderTargets`. Немедленное освобождение native buffers/pools описано в [жизненном цикле клиента](../runtime/client.md#выгрузка-карты-и-время-жизни-нативной-памяти).

Render targets карты и освещения получают логический размер экрана, умноженный на
`View.MapRenderTargetScale` (значение ниже `1` считается единицей), плюс запас в
ширину одного гекса и высоту двух рядов гексов. Сама смена размера экрана их не
меняет: проект вызывает `Map.SetScreenSize`, например из `Game.OnScreenSizeChanged`;
при `View.MapDirectDraw` это делает сам движок.
Движок ограничивает размер пределом текстуры renderer; вид, превышающий
получившийся target, разбивается на несколько chunks. Target indoor mask появляется
при первом выводе карты, эффект которого читает маску, и повторяет размер target
карты.

Light target накладывается только на нарисованную область текущего chunk, расширенную на padding render target и запас в одну восьмую chunk для тряски и refractive sampling. `MapView::GetMapCompositeRect` задаёт эту границу и для `FlushLight`, и для [слоёв проекта](#порядок-отрисовки-карты-и-слои-проекта) с собственным target. При приближении карты это избавляет от композиции всего увеличенного light target, сохраняя краевые pixels, которые могут читать эффекты.

Hit testing GUI не входит в Engine. Им и любым кешем его результатов владеет
GUI-библиотека проекта; см. [Граница интеграции GUI](../../how-to/runtime/gui.md).

Model-attached SPARK systems сохраняют уже spawned particles в simulation space,
пока emitter следует attachment point модели. Non-identity root transform
particle resource выбирает position+facing вместо полного bone matrix, чтобы
старые particles оставались world-stable, а новые появлялись в текущей точке.
Model movement offset вычитается в particle model space до camera
rotation/projection; setup-time positive и draw-time negative offsets
сокращаются для newly emitted particles.

### Порядок отрисовки карты и слои проекта

Когда рисовать карту, решает проект: обработчик `Game.OnRenderIface` вызывает
`Map.DrawMap()`, и `MapView::DrawMap` проходит этапы из таблицы. Каждое событие
передаёт карту и область отрисовки — прямоугольник в пикселях карты, который
покрывает проход. Вид, превышающий render target карты, рисуется по частям
(chunks), и каждая часть повторяет все этапы со своей областью отрисовки.

| Этап | Что рисуется | События |
| --- | --- | --- |
| Тайлы | Слои от `Tile` до `PreLight` в очищенный target карты: пол, статичные плоские предметы, сетка гексов | `OnRenderMap_BeforeTiles`, `OnRenderMap_AfterTiles` |
| Освещение | Примитивы света в light target, затем сам этот target поверх карты эффектом `FlushLight` | `OnRenderMap_BeforeLighting`, `OnRenderMap_AfterLighting` |
| Плоские спрайты | Слои от `AfterLight` до `FlatEnd` | `OnRenderMap_BeforeFlatSprites`, `OnRenderMap_AfterFlatSprites` |
| Стоящие спрайты и крыши | Слои от `NormalBegin` до `NormalEnd`, затем от `Roof` до `Last` | `OnRenderMap_BeforeSprites`, `OnRenderMap_AfterSprites` |
| Туман ограниченного обзора | Маска [ограниченного обзора](#отображение-ограниченного-обзора-карты), если он задан для карты | Нет |
| Вывод карты | Target карты на экран эффектом `FlushMap` | `OnRenderMap_BeforeFlushMap`, `OnRenderMap_AfterFlushMap` |

`View.DisableLighting` убирает этап освещения вместе с его событиями. При
`View.MapDirectDraw` карта рисуется сразу в target сцены, поэтому этапа вывода и
его событий нет. `OnRenderMap_Rebuild` — не этап: событие следует за перестройкой
видимых гексов, после которой скрипты заново добавляют на карту свои спрайты.

Обработчики одного события выполняются от высшего приоритета к низшему, поэтому
более поздний рисует поверх более раннего. До вывода карты позиция в текущем
target равна позиции из `Map.GetHexMapPos` минус начало области отрисовки.

Туман войны и другие слои на весь вид принадлежат проекту. Клиентское
[нативное расширение](../../how-to/native-extensions.md) собирает такой слой из
следующих частей:

- **Событие.** Слой, нарисованный в `Game.OnRenderMap_AfterFlatSprites`,
  закрывает освещённую землю и остаётся под стоящими спрайтами и
  [полосами земли](#полосы-земли-плоских-спрайтов). Слой, нарисованный в
  `Game.OnRenderMap_AfterSprites`, закрывает всю карту вместе с крышами и остаётся
  под туманом ограниченного обзора. С приоритетом `Low` он ложится и поверх того,
  что рисуют в этом событии обработчики с обычным приоритетом.
- **Render target.** Рисуйте форму в собственный target слоя: пересекающиеся
  примитивы сольются в нём, а эффект получит готовую форму.
  `SpriteManager::GetRtMngr()` предоставляет `CreateRenderTarget`,
  `PushRenderTarget`, `ClearCurrentRenderTarget` и `PopRenderTarget`. Размер
  target должен совпадать с размером того, который привязан в событии
  (`GetCurrentRenderTarget()`, `ResizeRenderTarget`), потому что при наложении для
  обоих берётся один прямоугольник. `SpriteManager::DrawPoints` принимает область
  отрисовки события и сам пересчитывает позиции карты.
- **Наложение.** `MapView::GetMapCompositeRect(draw_area, target_size)` возвращает
  ту часть target, которую может показать вывод текущей части вида, с запасом для
  тряски и преломления. Передайте её в `SpriteManager::DrawRenderTarget` и как
  источник, и как назначение, включив alpha blending. Наложение всего target
  закрашивает пиксели, которые никогда не попадут на экран.
- **Эффекты.** Файлы `.fofx` проект поставляет в собственном resource pack.
  Загрузите их через `EffectManager::LoadEffect`: `EffectUsage::Primitive` для
  формы и `EffectUsage::QuadSprite` для наложения. Эффект наложения можно взять и
  у скрипта, который зарегистрировал его под подтипом `EffectType.Offscreen`
  (`ClientEngine::GetOffscreenEffect`). Выбирает его
  `RenderTarget::SetCustomDrawEffect`. Одному пути соответствует один общий
  эффект, поэтому пишите script values слоя
  (`EffectManager::SetEffectScriptValues`) прямо перед его наложением.
- **Время жизни.** Удалите target (`DeleteRenderTarget`) не позже
  `Game.OnFinish`, пока жив `SpriteManager`; удаление в `Game.OnMapUnload`
  освобождает память между картами. [Покинутая карта](../runtime/client.md#покинутая-карта)
  при отрисовке вызывает те же события, и от текущей её отличает
  `MapView::IsDeparted()`.

Скрипты могут нарисовать такой слой и без расширения, пока область отрисовки
помещается в логический экран: `Game.ActivateOffscreenSurface` привязывает
поверхность размером с экран, а форма `Game.PresentOffscreenSurface` с
прямоугольником накладывает её offscreen-эффектом. При
`View.MapRenderTargetScale` больше `1` область отрисовки отдалённого вида больше
этой поверхности.

## Размер экрана, разрешение и letterboxing

Рендеринг использует два разных размера:

- **Logical screen size** — `SpriteManager::GetScreenSize()`; скрипты читают его как `Game.ScreenSize`. Главное окно хранит его в `Application::ScreenState`, а `Window.Width` и `Window.Height` задают только значение при запуске. В этой системе координат игра рисует `_rtMain`, projection и GUI/ImGui.
- **Backbuffer size** — реальный output surface: pixels OS window, monitor fullscreen или virtual render texture embedded client.

Игра всегда рисует `_rtMain` в logical size. Финальный blit при
`Renderer::SetRenderTarget(nullptr)` растягивает его в backbuffer **с сохранением
aspect ratio**, центрируя и добавляя bars только при разных aspect. При равных
размерах это 1:1. `_rtMain` изменяется по `GetScreenSize()` на
screen-size-changed event. Events семантически разделены:
`OnScreenSizeChanged` — logical size, `OnWindowSizeChanged` — physical/host size.

При запросе захвата мыши в главном окне SDL удерживает курсор в видимой области отрисовки в обоих режимах окна. Приложение выполняет запросы захвата сразу. Смена размера окна, логической области или масштаба дисплея и возврат фокуса планируют обновление при следующей обработке ввода. Обновление пересчитывает границы из пикселей буфера вывода в координаты окна SDL и сбрасывает прямоугольник, когда область отрисовки заполняет окно или захват снимается.

Script offscreen surfaces (`Game.ActivateOffscreenSurface` /
`Game.PresentOffscreenSurface`) также работают в logical coordinates, потому
что scripts рисуют их при active `_rtMain`. Pooled targets создаются по
`SpriteManager::GetScreenSize()` и resize-ятся до reuse; иначе GUI effects могут
обрезать content после увеличения resolution. Active scissor stack применяется
при flush и к offscreen surfaces, поэтому cropped GUI subtree сохраняет viewport
boundary внутри эффекта.

### Windowed

Window pixels и logical size поддерживаются равными. Событие
`SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` вне fullscreen записывает новый размер в
`ScreenState.Size`, вызывает `OnWindowSizeChanged`, а
`OnScreenSizeChanged` — только при реальном изменении logical size.
`Game.SetResolution(w, h)` сначала меняет logical size, затем OS window, если
клиент не fullscreen и не virtual; последующее OS event не вызывает повторный
GUI/map refresh того же logical resolution.

### Fullscreen (borderless desktop)

`SDL_SetWindowFullscreenMode(window, nullptr)` держит framebuffer равным monitor
size. Fullscreen resolution означает **logical render size**:
`Game.SetResolution` меняет logical size, а blit aspect-fits его в monitor.
Startup/toggle/pixel-size events fullscreen обновляют renderer/backbuffer, но не
перезаписывают `ScreenState.Size` и не вызывают
`OnScreenSizeChanged`, иначе выбранное logical resolution схлопнулось бы к
monitor size. `AppWindow::ToggleFullscreen()` помечает transition до SDL call,
потому что queued event может прийти при старых flags. Bars ожидаемы только при
разном aspect.

`SDL_SetWindowSize` не действует в fullscreen/maximized. Поэтому native client
сохраняет выбранный size как pending windowed size. При выходе из fullscreen
`SpriteManager::ToggleFullscreen()` применяет его и заново центрирует окно с
учётом accumulated resolution delta.

### Embedded clients в multi-client host (virtual windows)

`ServerApp` может размещать несколько embedded clients (`Single`/`Tile`/
`Cascade`, `Spawn Client`). Каждый имеет собственный engine instance,
`GlobalSettings` и virtual `AppWindow`:

- physical virtual size (`_virtualSize`, `GetSize()`) отделён от logical resolution (`_virtualScreenSize`, `GetScreenSize()`);
- game render идёт в `_rtMain` logical size, затем aspect-fit в `_virtualRenderTex` physical size;
- host aspect-fit/center-ит virtual texture в display rect и обратным тем же mapping переводит input, поэтому black bars не искажают local mouse coordinates.

Resolution change относится к окну **владеющего engine**, не к host. Virtual
`SetScreenSize`/`GetScreenSize` хранят logical size в `_virtualScreenSize` и
вызывают handlers смены размера экрана. `SetResolution` не вызывает
`SetWindowSize` для virtual window, а `SetScreenSize` не меняет `_virtualSize`;
host layout и render texture не resize-ятся. Пока host рисует встроенный клиент,
`Application::BeginWindowRender` держит в `ScreenState.Size` logical size его окна,
а `EndWindowRender` возвращает размер host, поэтому render code в обоих случаях
читает одно место.

После смены разрешения клиент вызывает `OnScreenSizeChanged`. GUI-библиотека
проекта обрабатывает это событие и заново раскладывает свои экраны по текущему
`Game.ScreenSize`. Во время работы клиента настройки не меняются: `Window.Width` и
`Window.Height` сохраняют заданный размер при запуске, поэтому раскладка не должна
их читать.

Local-map viewport при фактическом logical size change сразу recenter-ится на
chosen critter. `MapView` берёт logical client size, а не physical backbuffer;
fullscreen scaling остаётся финальному blit.

## Effects и shader data

Syntax `.fofx`, pass/render state, vertex inputs, resources, descriptors, baked
artifacts, cache identity, lifetime script values и authoring validation
принадлежат [Effect Format](../../how-to/content/effect-format.md) и
[сгенерированному reference](../../reference/effect-format/index.md). Эта
страница описывает участие effects в frontend/render pipeline.

`RenderEffect` владеет standard buffers:

- projection/main texture;
- transparent egg;
- sprite border;
- time/random/script values;
- camera/model/model-texture/model-animation.

`EffectManager` загружает minimal/default effects, выбирает script effects,
пишет script-value buffers и обновляет их per frame. Scripts задают один float
через `Game.SetEffectScriptValue(...)` или range через
`Game.SetEffectScriptValues(effectType, effectSubtype, valueStartIndex, values,
valuesOffset = 0, valuesCount = -1)`. Оба API проверяют effect, наличие
`ScriptValueBuf` и range `EFFECT_SCRIPT_VALUES`.

**Shader time session-relative и wrapped.** `TimeBuf` (`FrameTime.x` /
`GameTime.x`) rebased к первому rendered frame и wrapped по 8192 s в
`EffectManager::PerFrameEffectUpdate`. Это animation phase, не absolute clock.
Большой steady-clock/session time ухудшает fp32 `fract`/hash/`sin`, вызывает
stepping и затем теряет frame delta. Exact wrap сохраняет granularity менее 1 ms
для любой сессии ценой phase pop примерно раз в 2,3 часа; используйте его для
noise/ambient math. Hash lattice дополнительно wrap-ится локально; script-side
accumulators через `ScriptValueBuf` требуют того же подхода.

При изменении effect определите владельца:

- config parsing — `Rendering.cpp`;
- shader loading/draw — соответствующий OpenGL, Direct3D, Vulkan или SDL_GPU backend;
- selection/update — `EffectManager`;
- map/client sequencing — `MapView` или `SpriteManager`.

### Базовые эффекты minimal profile

Движок поставляет fixed base effects в `Resources/Core/Effects/` и bootstrap
effects в `Resources/Embedded/Effects/`. Header каждого `.fofx` фиксирует
назначение, slot и принцип работы.

Base shaders рассчитаны на опциональный Direct3D feature level 9.3: без
`gl_FragCoord`/position semantic, screen derivatives, texture-size queries и
dynamic array/vector indexing. Baker выдаёт HLSL SM4, GLSL 330, GLSL ES 300 и
Metal, затем компилирует HLSL в `-dxbc`; opt-in bake добавляет `Aon9` только
для non-model effects. Стандартный Direct3D path требует level 10.0 или выше.
Строка `Profile: minimal` в header фиксирует это ограничение.

Default mapping: `Font`/`Iface`/`Generic`/`Critter` → `2D_Default`;
`Roof`/`Tile`/`Flat` → `2D_NoDepth`; `Primitive` → `Primitive_Default`;
`Light` → `Primitive_Light`;
`FlushPrimitive`/`FlushMap`/`FlushLight`/`FlushRenderTarget` →
соответствующие `Flush_*`; `SkinnedModel` → `3D_Skinned`; `ImGui` → setting
`Render.ImGuiDefaultEffect`. Остальные `2D_WithoutEgg`, `3D_NormalMapping`,
`Flush_Map_BlackWhite`, `Font_Default`, `Interface_Default`, `MapSprite_Contour_2px`,
`Particles_*` выбираются per draw/mesh/particle system. `Primitive_ViewAreaFog`
`MapView` загружает сам для ограниченной области обзора. У `ModelShadow_Blur` нет script slot: его
рисует только factory model sprite для размытой тени модели.

`FlushMap` соединяет intermediate map target с готовым viewport layer. Его RGB
уже alpha-composited, поэтому `Flush_Map` и `Flush_Map_BlackWhite` пишут output
alpha `1.0`: нельзя снова умножать RGB на промежуточный alpha или переносить
coverage. Project override этого slot сохраняет правило. Generic
`FlushRenderTarget` сохраняет RGBA для model/particle/GUI/offscreen surfaces.

Render target, нарисованный обычным alpha blending, хранит в alpha не coverage, а
остаток смешивания: каждый полупрозрачный слой его снижает. Host сервера
показывает каждый кадр встроенного клиента как ImGui-картинку без смешивания
(`RenderEffect::DisableBlending`, тот же флаг, которым клиент выводит собственный
кадр), и окно показывает ту же картинку, что кадр клиента, а не затемнённую этим
остатком. Остальной вывод ImGui смешивается как обычно: там alpha — настоящая
прозрачность. Host обрамляет такие картинки `ImGuiExt::BeginOpaqueTextures` /
`EndOpaqueTextures`, а цикл отрисовки отключает смешивание для команд между маркерами.

Проект с richer hardware размещает собственные advanced-profile copies в pack,
baked после `Core`/`Embedded`, под тем же resource name. Проектная копия shadows
engine fallback и может использовать derivatives/per-fragment lighting, но
minimal base движка не меняется.

## Depth state эффекта и общий depth buffer карты

Каждый pass `.fofx` задаёт:

- `DepthWrite` (default `True`) → `_depthWrite[pass]`.
- `DepthFunc` (default `Always`) → `_depthFunc[pass]`: `Always`, `Never`, `Less`, `LessEqual`, `Equal`, `GreaterEqual`, `Greater`, `NotEqual`. Backends учитывают различие NDC-Z OpenGL `[-1,1]` и D3D/Vulkan/SDL_GPU `[0,1]`, поэтому depth effects проверяются на каждом заявленном backend.
- `DepthVariants` (default `False`) → `_depthVariants`. Один draw может установить `RenderEffect::DepthVariant`: `FromEffect`, `TestWrite`, `TestNoWrite`, `NoTestWrite`, `NoTestNoWrite`; `Test` использует effect `DepthFunc`, `NoTest` заменяет его на `Always`. Это позволяет particle node хранить test/write intent без отдельного effect file на каждую комбинацию.

Resolved state адресуется slot через `ResolveDepthVariantSlot` и
`EFFECT_DEPTH_VARIANTS = 4`. Direct3D заранее строит depth-stencil object per
slot, Vulkan — pipeline per `(pass, primitive, blend, slot)`, SDL_GPU включает
slot в cache key, OpenGL применяет state напрямую. Resolver отклоняет slot,
который не был built, чтобы backend не отключил depth молча и не переиспользовал
stale pipeline. Slot кодирует **resolved** state, поэтому эквивалентный requested
variant допустим даже для effect без alternatives. `RenderEffect::CanBatch`
сравнивает `DepthVariant`.

## Snapshot фона сцены

Refractive content не может читать target, в который пишет. Поэтому
`SpriteManager::AcquireSceneBackground()` копирует current target в отдельный
target-sized render target. Copy lazy и не чаще одного раза на direct-draw
replay: `DrawSprites` invalidates snapshot перед replay, а copy выполняется
только при запросе. Blit opaque — нужны colors позади, а не повторное blending.

Effect читает copy через `RenderEffect::BackgroundTex` рядом с `MainTex` и
`IndoorMaskTex`; shader объявляет `BackgroundTex`. Все четыре реализованных GPU
backends связывают его одинаково. Snapshot сохраняет orientation source target,
поэтому shader сам flip-ит screen lookup для flipped texture.

Particle runtime получает provider через
`ParticleRuntimeServices::SceneBackgroundProvider` непосредственно в draw.
`Unavailable` означает отсутствие scene (например atlas offscreen) и fail-close.

Model-attached runtime не получает provider. Модель и её частицы рисуются в кадр
атласа модели, за которым нет сцены, поэтому distortion attachment там
завершается, а не преломляет пустой target.

## Face culling отдельного draw

Вызывающий код задаёт `RenderEffect::CullMode` для каждого вызова отрисовки.
Тип `CullModeType` допускает `None` (по умолчанию), `Back` и `Front`.
`RenderEffect::CanBatch` сравнивает режимы и объединяет только вызовы с одинаковым
отсечением. При сборке модели целые меши (`Back`) и вскрытые разрезом (`None`)
тоже попадают в разные группы. Если система частиц хранит режим отсечения для
каждого узла эмиттера, при отрисовке узла применяется его режим.
Effekseer поддерживает `Front`, `Back` и `Double`.

Backends с baked rasterizer state создают варианты только при
`CullVariants = True`: Direct3D — rasterizer object per mode, Vulkan — pipeline
per `(pass, primitive, blend, depth slot, cull mode)`, SDL_GPU — cache key,
OpenGL — immediate `glCullFace`. `ResolveCullMode()` throws при unbuilt mode,
исключая silent drop/fallback. Front face везде counter-clockwise.

Оба пути рендеринга используют `MapSprite::GetMapRootProjection`, включая
`DepthOffset`; см. [интеграцию частиц](../../how-to/content/particle-format.md#интеграция).

`MapView::_rtMap` создаётся `with_depth`, поэтому world использует общий depth
buffer. `EffectUsage::QuadSprite` и `Model` участвуют в нём; на targets без
depth attachment (UI, light, final screen flush) state является no-op.

- **Depth сцены** отсчитывается от верхней строки пикселей карты в виде (`MapView::GetMapDepthOriginY()`): `GeometryHelper::GetHexMapDepth` даёт depth спрайта относительно этой строки, беря разность строк в целых числах, а direct-draw частицы привязываются к тому же относительному depth. `MapView::DrawMap` задаёт ortho depth range каждый кадр по высоте вида плюс строкам одной страницы атласа, `View.MapMaxElevation` и постоянному запасу, поэтому карта размером с континент сохраняет точность depth маленькой карты; абсолютные depth в миллионы округляли бы подъединичное смещение слоёв, и частицы вдали от начала карты мерцали бы на стенах.
- **Screen-space quads** (GUI, fonts, render-target blits, non-map effects) начинают с `Vertex2D::PosZ = 0`. Для map sprite `SpriteManager` перезаписывает Z перед flush в `_rtMap`.
- **Standing map sprites** (`Item`, `Critter`) пишут depth, но не test-ят его (`Always` + write в `2D_Default`/`2D_WithoutEgg`). Depth нужен direct particles; sprite-vs-sprite решает painter order. Их vertical planes имеют общий gradient `ProjectMapYToVerticalDepth` и не пересекаются, поэтому order по anchor depth точно совпадает с per-pixel `LessEqual`, не создавая z-fighting coincident rows.
- `MapSpriteList::MakeDrawOrderPos` сортирует standing sprites по `GeometryHelper::GetHexScreenRow(GetHexPos().y)`, то есть по классу одинаковой ground depth (`+2X/-1Y`), а не по raw hex row. Внутри строки ключ имеет порядок `[group 6][row 24][layer 4][sub-layer 8][hex X 22]`: персонаж рисуется перед любым стоящим предметом своей экранной строки, а среди предметов стены с низким sub-layer рисуются раньше. Ближние строки по-прежнему побеждают; при равном ключе действует порядок добавления. `Item.DrawOrderSubLayer` изменяем и публично синхронизируется: получив новое значение, клиент пересоздаёт спрайты предмета с новым ключом без перезагрузки карты. Контракт закреплён `Test_Geometry.cpp` и `Test_MapSprite.cpp`.
- У плоского спрайта нет ground depth, поэтому ниже `NormalBegin` ключ имеет вид `[group 6][sub-layer 8][gap 4][hex Y 24][hex X 22]`: sub-layer — слой рисования, который старше ряда; ряд и X упорядочивают только спрайты одного sub-layer. Метка карты, которая должна перекрывать прочие плоские декали (полоса выхода поверх сугробов), получает больший `Item.DrawOrderSubLayer` вместо расчёта на положение своего гекса. Закреплено Test_MapSprite.cpp.
- Depth/sort anchor — **logical root**, не bitmap bottom-center. Item proto `Offset` одновременно позиционирует visual bitmap и хранится как `_rootOffset`; depth proxy вычитает его в `GetMapRootOffset()` и `scene_pos_y`, чтобы tree anchors на trunk. Critter root offset равен нулю.

- Только standing `Item`/`Critter` работают с depth. Floor tiles, roofs и flat overlays painter-only/depth-inert. `MapSprite` учитывает `Elevation`; `HexOffset` и runtime/tweak offsets проецируются по ground plane и меняют screen/depth непрерывно. Viewport-only `field.Offset` в world depth не входит; intrinsic `Sprite::Offset` определяет logical ground root.
- Floor/flat layers сохраняют atlas XY/UV и используют no-depth effects. Tiles/roofs выбирают `Effects.Tile`/`Effects.Roof`, flat items — `Effects.Flat` по `GetDrawFlatten()`. Для script `MapSpriteHolder` default effect назначает `MapView` по draw-order segment: tile/pre-light, flat/after-light, roof или generic.
- Item draw order определяется `GetDrawFlatten()`, не `IsScenery`/`IsWall`: upright → `Item`, static flat → `FlatItemPreLight`, dynamic flat → `GroundItem`, который `MapView::DrawHexItem` рисует полосами земли. Старые Scenery/Item пары слоёв объединены; одинаковый hex tie-break-ится add order (`_globalPos`). Critters с заданным проектом `DrawFlatten` сохраняют `Effects.Critter` и depth write, но standing sprites их не test-ят, а каждая полоса трупа упорядочивается по draw order. Полоса земли (`GroundCritter`, `GroundItem`) сортируется в группе стоящих спрайтов по экранной строке, которую она покрывает: после всех спрайтов дальних строк и перед стоящими предметами и персонажами своей строки, а полоса `GroundItem` — после полосы `GroundCritter` той же строки, поэтому добыча лежит поверх трупа. Подробно — [полосы земли плоских спрайтов](#полосы-земли-плоских-спрайтов). Створка двери и рама в одном слое и ряду упорядочиваются сначала по sub-layer, затем по X; эти случаи закреплены в `Test_MapSprite.cpp` и всё ещё требуют визуальной проверки сцены.
- Flat/background layers рисуются до standing sprites с `DepthWrite=False`, `DepthFunc=Always`; им не нужны ground projection или layer bias. Standing sprites получают per-vertex `PosZ` из относительного depth опорной точки и смещения экранной строки, без draw-order bias.
- Единственный оставшийся layer-bias применяется direct-draw particles в конце sprite pass: малое смещение `MAP_LAYER_DEPTH_BIAS` относительно view-relative depth.
- `Core` и `Embedded` `2D_Default.fofx` обязаны проецировать `InPosition.xyz`; flatten Z уничтожит scene depth. `2D_Default` и `2D_WithoutEgg` discard final alpha `<= 1/255`, чтобы transparent texels не писали invisible depth.
- **Roofs** — floor tiles с positive `Elevation = Geometry.MapRoofElevation`; XY anchor задаёт `BaseTile.Offset`. `MapView::DrawSpriteLayers` сначала рисует `NormalBegin..NormalEnd` с эффектом `Generic`, а roof range `Roof..Last` — отдельным trailing pass с эффектом `Roof` после всех lower layers и их direct replay. `Effects.Roof` не test/write depth, поэтому крыша всегда рисуется сверху и не clips subsequent content.
- **Particles** используют `LessEqual`, обычно `DepthWrite=False`; color variants включают `DepthVariants`. Atlas variants discard alpha `<= 1/255`, принимают `ParticleSamplingBuf` для point sampling через texel-center snap и вручную clamp/repeat внутри atlas sub-rectangle. SPARK non-atlas variants передают готовые atlas coordinates и neutral sampling buffer.
- **Models** (`3D_*`) используют `LessEqual` + `DepthWrite=True` внутри scratch frame модели, где mesh перекрывает сам себя; на карте модель — atlas quad стоящего спрайта.
- `OnRenderMap_AfterSprites` вызывается после последнего прохода спрайтов, до тумана ограниченного обзора и flush map target; все этапы и их события перечислены в [порядке отрисовки](#порядок-отрисовки-карты-и-слои-проекта). Script debug markers вычисляют position из `Map.GetHexMapPos`, `entity.GetSpriteOffset`, `entity.Elevation` и draw-area origin, не обращаясь к transient sprite instances.
- **Contours принадлежат scripts проекта.** Native contour pass отсутствует. Engine поставляет эффект `MapSprite_Contour_2px.fofx`; свойство `Contour` и рисующий скрипт принадлежат проекту. Проект может cache-ить entities с ненулевым `Contour` и на `OnRenderMap_AfterSprites` вызывать `Map.DrawEntitySprite(entity, effectSubtype, colour, padding)`. Mapper selection использует тот же property-based путь.

Обычный проход карты пропускает спрайт с текущей alpha, равной нулю, но `Map.DrawEntitySprite` может нарисовать его с независимыми эффектом и цветом. Явно скрытые спрайты остаются скрытыми в обоих проходах. Изменение alpha не оставляет пересозданный спрайт навсегда скрытым.

## Спрайты direct-to-scene

`Sprite` может переопределить `IsDirectDraw()` и рисовать geometry прямо в
current scene target с общим depth вместо atlas quad batch. Чтобы не разрывать
batch вокруг каждого такого sprite, `SpriteManager::DrawSprites` собирает их и
после общего `Flush()` выполняет `Sprite::DrawInScene(scene_pos, depth, tint)`.
Opaque sprites пишут depth (`Always`, write), direct transparents test-ят его
(`LessEqual`, no write). Anchor использует projected
`hex + HexOffset + SpriteOffset/TweakOffset + Elevation`, исключает viewport
`field.Offset` и получает только один anchor-bias step.

`ParticleSprite` поддерживает два типа из `.spark` attribute `draw in scene`:

- **Atlas** (default false): `Update()` двигает simulation и по cadence обновляет offscreen atlas через `DrawParticleToAtlas`; sprite рисуется batched quad, `IsDirectDraw() == false`.
- **Scene** (true): `IsDirectDraw() == true`; simulation продолжается вне visibility, а `DrawInScene` без advancement обновляет transform и рисует прямо в `_rtMap` через map view-proj. Particles сохраняют lifetime offscreen и depth-sort against scene.

`ParticleSprite::Play()` respawn-ит backend-neutral `ParticleSystem` до start.
Facade делегирует через `ParticleRuntimeSystem`, поэтому renderer-facing code не
содержит SPARK/Effekseer branches. One-shot SPARK можно повторно запускать после
`Game.PlaySprite(...)` и cache reuse.

Первичная загрузка и переключение из атласа в сцену задают единичную World
до симуляции. `DrawInScene` позже передаёт проекцию карты, поэтому узлы,
сохраняющие положение рождения, не наследуют смещение атласного кадра.
Атласный режим сохраняет ортографический transform из `ComputeSpriteFrame`.

Live bounds и rebasing emitted particles также являются capabilities facade.
Оба backend исходят из baked extent: SPARK берёт его из `.spk` `bounds`, Effekseer —
из `.efk` trailer. Effekseer расширяет преобразованный baked extent измеренной
геометрией живых instances. Rebasing выпущенных частиц выполняют оба backend: SPARK
сдвигает сами частицы, а Effekseer переносит root эффекта на накопленное базовое
смещение.

Seeded respawn детерминирован per system instance. Effekseer передаёт seed
manager handle. Каждый `SparkParticleRuntimeBackend` владеет `SPKContext` с IO
registry, default zone и ambient generator; loaded graph связывается с context.
Каждая system хранит собственный generator state и временно bind-ит его при
clone/prewarm/update, поэтому interleaved effects и разные engine instances не
влияют на sequence.

`SparkExtension.h` раскрывает только facade, forward declarations и plain
renderer data helpers. SPARK headers, `SparkQuadRenderer` и adapter скрыты в
`.cpp`; Mapper/Baker читают properties через helpers.

`ParticleSystem::SetScale()` обновляет neutral setup, применяет zero-delta
transform refresh и заставляет atlas redraw без respawn/reset elapsed time.
Контракт одинаков для atlas/scene и обоих runtimes.

Core Effekseer runtime также проходит через эти sprite/direct-scene paths.
Effekseer renderer interfaces используются как callbacks evaluated data:
FOnline копирует значения, строит `RenderDrawBuffer`, выбирает `RenderEffect` и
отправляет через обычный renderer. Никакой stock Effekseer graphics backend не
нужен.

Callback collectors fail closed на malformed topology. Они проверяют hard limit
instances и exact count из `BeginRendering`/`BeginRenderingGroup`; strip требует
chain order. Ring packets копируют outer/center/inner shape/colors, воспроизводят
8-vertex/12-index segment topology, angular fades и Z-sort, разделяя geometry
при 64 000 vertices для 16-bit indices. Для Z-sort сортируется lightweight index
permutation, затем materialize snapshots: это сохраняет deterministic stable
order и избегает invalid `std::stable_sort` over-aligned SIMD elements.

**Distortion nodes** refract scene: RG channels texture задают displacement в
plane particle, alpha маскирует форму, background берётся из snapshot. Plane per
vertex передаётся через model vertex layout tangent/bitangent; intensity и
orientation background — в reserved `ParticleSamplingBuf`. Поддержана только
sprite family; остальные material families отклоняются при load.

**Model nodes** рисуют mesh per instance. `.efkmodel` сначала полностью
валидируется перед vendored parser: максимум 64 MiB, 4096 frames, 64000 vertices
и 21333 faces per frame, с проверкой indices/counts. Instance transform
применяется к vertices, сохраняя общий draw-buffer/atlas/batching path. Node
culling переходит в `CullMode`, animated mesh выбирает frame по instance time.

**Ribbon и Track** используют общий strip builder. Он превращает chain
cross-sections left/center/right в два quad strips с общей center line,
растягивает texture по chain, применяет colors/atlas flags и chunks по vertex
budget. Ribbon трансформирует authored edge offsets или ориентирует их вокруг
emitter up axis для viewpoint mode. Track строит width поперёк travel direction,
усредняет interior joints и интерполирует width/color head-tail-middle.
Неподдержанные spline smoothing, tiled UV, trail smoothing, view offset,
left-handed strips, non-default Track materials и Z-sort отклоняются до build.
`Positions[2]/[3]` ribbon не проверяются вне spline path, потому что приходят
uninitialized.

`Test_EffekseerParticleRuntime.cpp` содержит self-contained cooked fixtures
реального callback-to-FOnline path: legacy determinism/fixed-step/quad/UV;
project-authored 1.80.5 sprite Z-sort; modern SKFE/1810 Ring topology, radii,
UV, all Z-sort modes и 64k chunking. Strip fixtures компилируются в test, чтобы
получить одновременно несколько instances, и закрепляют topology, shared
center, continuity, UV, width и viewpoint orientation.

Adapter принимает Default material с одной color texture и distortion material.
Без color texture узел с Default material рисуется с renderer-owned white pixel. Поддержаны `Clamp` и `Repeat` внутри atlas rectangle; `Mirror` rejected.
`Nearest` на linearly filtered atlas реализован snap к texel center. Dormant
non-zero distortion intensity при disabled material игнорируется. Активный distortion material допустим только
на узлах Sprite в сборках с `FO_ENABLE_3D` и требует конечной intensity и
distortion texture. Остальные семейства узлов его отклоняют.

Effekseer sprites всегда scene type. Direct-scene prewarm ждёт первого
`DrawInScene`, чтобы получить current map transform. До него `Update()` не
advance-ит system; затем Effekseer проходит ровно одну секунду и reset-ит
wall-clock origin, не считая offscreen wait второй раз. `RefreshRenderTransform`
делает только zero-delta refresh, не forced first tick.

Flag проходит `SparkQuadRenderer::GetDrawInScene()` →
`ParticleSystem::GetDrawInScene()` → `ParticleSpriteFactory::LoadSprite`.
Model-bone particles (`ModelInstance::RunParticle`) идут другим путём и attribute
не учитывают.

Модели карты всегда идут cached atlas path: `ModelSprite::Update()` ставит позу
модели, обновляет её кадр атласа с частотой анимации, а sprite batch рисует кадр
как любой стоящий спрайт. Поэтому кадр режется на
[полосы тела](#полосы-многогексовых-существ) и
[полосы земли](#полосы-земли-плоских-спрайтов) так же, как bitmap. Частицы SPARK
и Effekseer на костях модели рисуются в тот же кадр с проекцией корневого кадра.

`ModelInstance::GetBonePos` возвращает смещение в логических пикселях относительно
начала спрайта модели в текущей атласной позе. `Critter.GetBonePos` добавляет
смещение спрайта существа через тот же нативный маршрут. Отсутствующая кость или
неконечные координаты кости не возвращают смещение.

`Critter.GetBonePosWithOffset(boneName, moveX, moveY, moveZ, boneOffset)`
проецирует точку в локальных координатах кости через полное текущее преобразование
кости перед тем же переводом в координаты спрайта. Смещение использует авторские
единицы и оси модели с преобразованиями её описания; это не пиксельное смещение
и не позиция карты. Метод подходит для жёсткого меша без отдельного узла привязки;
при наличии готового авторского узла используйте его. Отсутствующая кость,
неконечные входы и позиции вне представимого пиксельного диапазона возвращают
`false`, оставляя `boneOffset` равным смещению спрайта существа. Нулевое локальное
смещение совпадает с `GetBonePos`. Перед запросом нужна установленная поза модели.

Вложения Effekseer используют полную позу кости без повторного применения
прежнего look-direction hint. Кадр учитывает живые мировые шлейфы и прежние
масштабы частиц через CPU renderer probes; запрос границ не рисует GPU-пакеты
и не захватывает фон distortion. Перенос начала координат атласа сдвигает старые
частицы один раз и компенсирует корень эмиттера перед абсолютным setup и refresh
с нулевым временем. См. [контракт частиц](../../how-to/content/particle-format.md#runtime-контракт).

Cached model-sprite frames используют вычисленный logical limit: minimum из
`Model.MaxSpriteTextureSize` и
`AppRender::MAX_ATLAS_WIDTH` / `HEIGHT` текущей машины, делённый на
`FRAME_SCALE`, потому что обычная physical scratch texture имеет масштаб 2x.
Масштаб 4x получают только кадры, у которых каждая сторона не больше половины
этого предела. Dynamic model-bone particle bounds выше этого budget считаются
недоступными: существующий model frame остаётся валидным, а runaway outlying
geometry обрезается. Это не позволяет malformed или long-lived particle motion
запросить unbounded CPU/GPU allocation в headless и rendered paths.

**World scale.** `Geometry.WorldUnitPixels` задаёт screen pixels per 3D world unit
одновременно для models и in-scene particles. Значение по умолчанию — `32.0`;
проект задаёт одно значение для обеих систем. Authoring metric —
**1 world unit = 1 hex = 1 m**; на экране единица ровно равна ширине гекса, когда
настройка равна `Geometry.MapHexWidth`. Тогда radius N units занимает N hexes и
совпадает с масштабом 3D models. Полный neutral route описан в
[Particle Format](../../how-to/content/particle-format.md#runtime-контракт).

## Практики встраиваемого проекта

Текущие проекты показывают полезные способы composition, но конкретные
settings, effect names, scripts и acceptance evidence остаются project-owned:

1. Оставляйте `Render.Backend` пустым в обычном shipping profile. Для диагностики и cross-backend acceptance создавайте узкие sub-configs/launch recipes, каждый с одним названным backend.
2. Не копируйте render block старого проекта. Начинайте с settings для точно pinned Engine revision и отдельно проверяйте каждый override. Backend selectors и model/layout settings менялись; старый `.fomain` — migration evidence, не template.
3. Размещайте richer shaders проекта в resource pack после Engine `Core`/`Embedded`. Shadow того же name допустим только как осознанная замена minimal base effect с сохранением alpha/depth/descriptor/uniform contract. Это advanced-profile overrides, а не изменение fallback движка.
4. Считайте `Geometry.WorldUnitPixels` единым authoring decision models и in-scene particles. Его изменение — visible content-scale migration; вместе проверяйте creatures, attachments, effects, hit areas и map occlusion.
5. Logical resolution policy, options settings, project effect slots, offscreen composition, contours и визуальная/accessibility приёмка принадлежат проектным docs/tests. Движок даёт mechanics, но не сертифицирует UI/art direction игры.
6. Квалифицируйте каждый renderer/driver, заявленный release. Clean scene на default backend не доказывает Vulkan, SDL_GPU, WebGL или конкретный SDL driver. Фиксируйте selector, driver, platform, scene, logs и screenshot/interaction evidence.

## Platform packages и связь с BuildTools

`BuildTools/cmake/stages/Packages.cmake` участвует в generation package targets.
Package workflow решает, какие app/runtime artifacts поставлять; доступность
backend определяется configured source, compile definitions, third-party deps и
toolchains.

Сохраняйте границы:

- frontend source определяет возможности движка;
- CMake/BuildTools определяют built apps/backends/platform packages;
- project presets выбирают конфигурации;
- platform docs объясняют debug resulting package.

Generated target names одного проекта не являются универсальными Engine names.

## Тесты frontend/rendering

Минимальная engine-local проверка без GPU —
`Source/Tests/Test_Rendering.cpp`. `NullRenderer` проверяет texture
read/write/clear, upload draw buffer и effect draw, а также rejection unbuilt
depth variant. Atlas packing/dump geometry принадлежит
`Test_TextureAtlas.cpp`, matrix/depth projection — `Test_Geometry.cpp`, а
model/image/particle suites — соответствующим runtime paths.

Requested-region sections `NullRenderer` проверяют layout строк, snapshot в точке запроса, bounds и однократную передачу результата. В `Test_ClientEngine.cpp` есть `ModelSpriteHitTestReadsItsMaskFromTheAtlas` для повторного использования CPU-mask и её обновления после redraw. Fixture требует `FO_ENABLE_3D` и не зависит от скриптового бэкенда. Оба fixtures не доказывают fence timing и видимый picking на GPU backend.

Native tests доказывают backend-neutral invariants, но не реализацию GPU.
Добавляйте visible target-specific route для каждого затронутого backend:
Null/headless, OpenGL/WebGL, Direct3D, Vulkan, SDL_GPU.

## Владение ресурсами

`ResourceManager` владеет регистрацией фабрик, выбором по расширению, шаблонами
копируемых спрайтов, кешем неудачных путей, инвалидацией и повторными попытками.
`SpriteManager` владеет отрисовкой, атласами, батчами и обновлением живых спрайтов.
`FileSystem` владеет подключёнными источниками и чтением файлов. Фабрики удерживают текстуры моделей и частиц для заимствующих их renderer callbacks;
общего кеша текстур нет.

Порядок создания: `SpriteManager`, `ResourceManager`, затем `CritterFramesCache`
и `FontManager`; уничтожение идёт в обратном порядке. Фабрики получают оба manager.
ResourceManager подписывается на начало сцены, которое наступает перед обновлением живых
спрайтов, и на очистку при нехватке памяти. Обе подписки
снимаются перед уничтожением кешей и фабрик, а также явно в `ClientEngine::Shutdown`.

`CritterFramesCache` кеширует разрешённые проектом направленные sheet и теги
анимаций. Изменяемые модели превью принадлежат `MapperEngine`. Имена файлов,
идентификаторы анимаций и правила склейки остаются у проекта.

### Загрузка одного угла спрайта

Выпеченный спрайт с геометрией хранит одно направление на каждый авторский угол.
`ResourceManager` получает metadata движка при конструировании, а
`LoadSprite(path, atlas, dir)` ищет выпеченную
[геометрию спрайта](../content-pipeline/baking.md#индекс-геометрии-спрайтов)
пути, разрешает `dir` в угол (ближайший, при равенстве — меньший) и просит
`DefaultSpriteFactory::LoadSpriteDirection` загрузить только это направление.
Контейнер по-прежнему проверяется целиком, но пиксели остальных направлений не
копируются и не загружаются в атлас. Путь с геометрией должен обслуживаться
`DefaultSpriteFactory`, иначе `LoadSprite` бросает исключение. Путь без
геометрии — картинка предмета, собранного как прототип на каждую сторону, —
загружается одним целым спрайтом; это полноценный способ
([выбор способа построения предметов карты](../content-pipeline/choosing-item-presentation.md)).

Кэш копируемых спрайтов ключуется путём, типом атласа и индексом направления, где
`-1` означает целый спрайт, поэтому углы одного ресурса кэшируются и копируются
независимо, а инвалидация пути сбрасывает их все. Простая перегрузка без
направления грузит для `mdir {}`, то есть выбирает угол, ближайший к 0. Предметы
карты грузятся со своим `Dir` и перезагружаются при смене `PicMap`. У updater нет
metadata, и он всегда грузит целые спрайты.

ScreenShift угла сдвигает только отрисовываемый offset спрайта: `ItemHexView`
добавляет его к drawn offset, а корневой offset для сортировки по глубине остаётся
на логическом корне объекта. Анимация перемещения стартует без сдвига, а offset
обновляется по её окончании, так что предмет останавливается ровно там, где стоял бы
новый предмет на целевом гексе.

Скриптовое превью такой картинки грузится через `Game.LoadMapSprite(picMap, dir)`.
Метод грузит угол, обслуживающий `dir`, по тому же правилу разрешения, что и у
предмета, а `ClientEngine::AnimGetScreenShift` возвращает для дескриптора ScreenShift
этого угла. `Map.DrawMapSprite` добавляет его к offset создаваемого спрайта карты,
поэтому призрак, нарисованный на гексе с `Offset` предмета, совпадает с предметом,
который получает ту же сумму от `ItemHexView`. Сдвиг хранится рядом с дескриптором,
а не внутри спрайта: каждый дескриптор угла копирует один кешированный спрайт, а
drawn offset — это место, где его применяет предмет. Сдвиг применяет только
`Map.DrawMapSprite`: отрисовка в экранных координатах (`Game.DrawSprite`,
`DrawSpritePattern`, отрисовка изображений ImGui) рисует спрайт без сдвига. Загрузки
без направления и картинки без геометрии сдвига не несут. Освобождённые дескрипторы
переиспользуются по имени, атласу и индексу угла, поэтому дескриптор одного угла не
выдаётся за другой.

### Полосы предметов с геометрией спрайта

Стоящий предмет, у `PicMap` которого есть выпеченная
[геометрия спрайта](../content-pipeline/baking.md#индекс-геометрии-спрайтов),
рисуется вертикальными полосами одной картинки. Каждая полоса — отдельный map
sprite. Её гекс футпринта определяет сортировку и участие в transparent egg.
Так широкий предмет сохраняет правильный порядок отрисовки относительно
существ и стен у своего дальнего края.

Предмет без геометрии спрайта — один map sprite, который сортируется по экранной
строке единственного гекса (`MapSpriteList::MakeDrawOrderPos`). Способы смягчения
для большой картинки, включая `DrawFlatten` и копии, которые рисуют
`DrawMultihexLines` и `DrawMultihexMesh`, описаны в
[выборе способа построения предметов карты](../content-pipeline/choosing-item-presentation.md#сортировка-и-перекрытие).

`ItemHexView::GetStrips(hex)` — единственное правило, какие предметы режутся. Оно
ничего не возвращает для тайлов (пола и крыши) и предметов с `DrawFlatten`
(`ItemFootprint::IsCutIntoStrips`), а также для предмета, текущий спрайт которого
не является атласным спрайтом, допускающим рисование областями, так что полосами
рисуются только стоящие предметы с картинкой из атласа. В остальных случаях оно
передаёт вызов в `ItemFootprint::GetStrips`. Им пользуются
`MapView::DrawHexItem`, слой геометрии Mapper для размещённого предмета и вид
разнесённых полос, так что их решения не расходятся. У предпросмотра углов в
палитре спрайта нет, и он применяет `ItemFootprint::IsCutIntoStrips` к
прототипу. `ItemFootprint::GetAngleStrips` — то же правило полос для явно заданного угла,
например пересчитанного инструментом при примерке; `GetStrips` находит выпеченный угол и
передаёт вызов в него. `ItemFootprint::GetStrips` пуст без геометрии спрайта и для угла,
который обслуживает `Dir`, с единственной полосой. Иначе он возвращает по одному
`ItemStrip` на каждый выпеченный элемент `StripHexes`:

- `Hex` — гекс с этим индексом в обходе первого посещения линий угла от гекса
  предмета (`SpriteGeometryHelper::GetWalkOrder`, основной гекс первым) либо
  собственный гекс предмета, если обход выходит за карту;
- `Left` и `Right` — соседние `StripCuts` в пикселях карты от центра гекса
  предмета при масштабе 1; внешние стороны открыты (пределы `int32_t`).

Ручной футпринт `MultihexLines` предмета меняет только футпринт механики, но не
полосы: они всегда следуют геометрии бокса.

`DrawHexItem` создаёт полосы при основной отрисовке предмета: первую через
`AddSprite`, остальные через `AddExtraSprite`. Каждая полоса ставится на экранную
позицию собственного поля предмета (`Field::Offset` исходного гекса), поэтому
полосы складываются в целую картинку, но map-sprite hex полосы — это гекс полосы.
Он определяет всё, кроме позиции:

- ключ сортировки (`GetHexScreenRow` гекса полосы, затем его X);
- опорную глубину `GetHexMapDepth`;
- собственную пробу света полосы из `Field::Light`;
- допуск к transparent egg в `IsCutByTransparentEgg`.

На каждом стыке `GetLitSpriteColors` усредняет свет двух гексов, выбранных
для соседних полос в `ItemStrip::Hex`. Обе кромки используют одну и ту же пару
даже на поворотах контура и при смене обеих координат гекса. Для двух внешних
краёв соседний гекс определяет `Corner` предмета. Если сосед выходит за границу
карты, внешний край получает свет собственного гекса полосы.
`NoLightInfluence` по-прежнему отключает вершинное освещение. Для широких
декораций без геометрии спрайта доступно
[освещение вдоль строки](#свет-широких-декораций).

Все полосы следуют правилу скрытия основного спрайта, поэтому скрытый предмет
(`SetHideSprite`) не рисуется и не выбирается ни через одну полосу (`SetItemOwner`
вызывается с ложным `hit_test_when_hidden`). Полосы существуют, пока рисуется
исходный гекс, и создаются заново, когда он возвращается в вид. Копии
`DrawMultihexLines` и `DrawMultihexMesh` остаются целыми спрайтами без отсечения.

`MapSprite::SetClipX(left, right)` хранит диапазон `[left, right)` в пикселях
карты от центра гекса, чьё смещение поля использует спрайт; `GetClipX` возвращает
его, `ResetClipX` сбрасывает. Диапазон сбрасывается при повторной выдаче спрайта
из пула. `GetClipMapX` переводит его в координаты карты, а открытая сторона
остаётся открытой при любом положении. `SpriteManager::DrawSprites` рисует
отсечённый спрайт одним квадом региона текущего кадра (текущий спрайт
`SpriteSheet`, так что анимированная картинка держит все полосы в такт кадру)
через `AtlasSprite::FillRegionData`, который также принимает цвета левого и
правого краёв. Глубина, флаги egg, поворот и проекция работают по вершинам квада
как у целого спрайта, диапазон мимо спрайта ничего не рисует, а `GetDrawRect`
по-прежнему описывает целый спрайт. Границы полос вычисляются из одной координаты
карты, а край, которого не касается обрезка кадра, остаётся точным, поэтому
соседние полосы делят границу без зазора и нахлёста при любом масштабе.

Резать можно только кадр атласа. Подходят bitmap, текущий кадр `SpriteSheet` и
кадр 3D-модели (`ModelSprite`). Direct-draw спрайт (`AtlasSprite::IsRegionDrawable`
равен false, пока `IsDirectDraw` равен true, как у частиц в режиме сцены) и любой
другой спрайт, не являющийся пригодным для региона `AtlasSprite`
(`AtlasSprite::FindRegionDrawable`, который заглядывает через `SpriteSheet` в его
текущий кадр), не подходят: `ItemHexView::GetStrips` ничего для них не
возвращает, поэтому предмет — один целый спрайт на основном гексе, который
рисуется и выбирается один раз. Если спрайт уже разрезанной картинки больше
нельзя резать, картинка рисуется целиком один раз, в полосе с началом координат
(`MapSprite::IsClipXOrigin`). Явное рисование областей (`Game.DrawSpriteRegion`) —
отдельный путь и не затрагивается.

`MapView::GetItemAtScreen` отбрасывает пиксель вне отсечения полосы до проверки
прозрачности, которая считает пиксель от прямоугольника целого спрайта. Поэтому
щелчок в полосе возвращает предмет и спрайт этой полосы, а при перекрытии
побеждает спрайт, нарисованный последним. Допуск щелчка (`extra_range`)
расширяет только прямоугольник целого спрайта, но не отсечение.
`HexView::GetVisibleMapSpriteAtHex` и `IsMapSpriteVisibleAtHex` сравнивают
запрошенный гекс с гексом каждого спрайта, поэтому на гексе полосы возвращают
эту полосу, а на гексе футпринта, которого не использует ни одна полоса, ничего
не возвращают.

### Свет широких декораций

Картинка, освещённая одним гексом и его соседями, получает одну яркость на всю
ширину. У декорации из нескольких широких картинок рядом ночью видны вертикальные
границы. `MapView::SetupSpriteLightRow` даёт статичному стоящему предмету, который
не стена, не имеет спрайтовой геометрии и шире двух гексов, свет каждого гекса его
строки под картинкой (`MapSprite::GetLightRow`, столбец первого из них —
`GetLightRowFirst`). `SpriteManager::DrawSprites` режет такую картинку по центрам
гексов и равномерно меняет свет между ними. Поэтому у картинок одной строки на
общей границе одинаковый цвет. Сортировка, глубина, выбор указателем и transparent
egg по-прежнему берут гекс самого предмета. `SetLight` сбрасывает строку света.
Картинка без подходящего региона атласа сохраняет свет своего гекса.

### Полосы многогексовых существ

Стоящее существо с положительным радиусом `Multihex` занимает несколько гексов.
Если сортировать его картинку как один спрайт на основном гексе, она рисуется
поверх стоящих спрайтов у дальней стороны тела и под спрайтами строк, до которых
достают его передние гексы. Поэтому `MapView::DrawHexCritter` режет картинку
такого существа на вертикальные полосы тела, когда текущий спрайт — пригодный
для региона кадр атласа: bitmap, кадр `SpriteSheet` или кадр 3D-модели.

`MapView::AddBodyStrips` перечисляет гексы тела так же, как футпринт движения
(`GeometryHelper::MoveHexAroundAwayUnsafe` для индексов `HexesInRadius(Multihex)`,
основной гекс первым), и передаёт их в `SpriteGeometryHelper::ComputeStrips` —
то же правило столбцов, по которому запекаются полосы предметов: столбец `k`
занимает `[k * C, (k + 1) * C)` экранного X от основного гекса, где `C` — половина
ширины гекса, и принадлежит покрывающему гексу, ближайшему к камере. Тело
радиуса 1 получает четыре полосы: открытую западную, две полосы над передними
гексами, которые сходятся в центре гекса, и открытую восточную. Полоса, в которой
лежит корень спрайта, — сам спрайт существа; остальные — спрайты
`AddExtraSprite`, привязанные к цепочке поля существа.

`MapSprite::SetBodyStrip(left, right, sortHex)` задаёт диапазон столбцов и ключ
сортировки полосы. В отличие от полосы предмета:

- диапазон отсчитывается от корня спрайта, то есть от центра гекса плюс смещение
  спрайта, поэтому полосы движутся вместе с телом, идущим между гексами;
- гекс map-спрайта остаётся гексом существа, поэтому цвета света, опорная
  глубина, запросы гекса сущности и правило скрытия остаются такими же, как у
  целого тела; за столбцом следует только ключ сортировки (`GetHexScreenRow`
  гекса столбца, затем его X), а гекс столбца вне карты сортируется как гекс
  существа;
- `SpriteManager::DrawSprites` даёт полосе её долю света целой картинки через
  `AtlasSprite::GetSpanColors`, поэтому у тела поперёк границы света нет шва.

`SetClipX`, `ResetClipX` и пул спрайтов завершают полосу тела. Полосы создаются
заново каждый раз, когда существо рисуется заново, например после перехода на
другой гекс или смены `DrawFlatten`; плоское существо вместо этого режется на
[полосы земли](#полосы-земли-плоских-спрайтов). Модель рисует свой кадр атласа
один раз за обновление, и каждая полоса берёт этот кадр.
`MapView::GetCritterAtScreen` и `GetCrittersAtScreen` упорядочивают существ по
части, нарисованной под указателем, поэтому тело выбирается в порядке полосы,
нарисованной в этом месте.

### Полосы земли плоских спрайтов

Диапазон от `AfterLight` до `FlatEnd` рисуется один раз между
`BeforeFlatSprites` и `AfterFlatSprites`.
Полосы динамических предметов рисуются позже, на этапе обычных спрайтов.
Чтобы сохранить порядок перекрытия, эффект такого предмета должен
окрашивать сам спрайт.

Плоское существо (`DrawFlatten`, обычно труп) и плоский динамический предмет
(`DrawFlatten` без `Static`, например добыча на земле) лежат на земле. Если
рисовать такую картинку целиком под всеми стоящими спрайтами, тело перед стеной,
статуей или аркой пропадает под частями их картинок, которые нависают над
строками перед их гексом. Если рисовать её целиком в её строке, тело, упавшее от
камеры, закрывает существ, стоящих на покрытых им строках. Поэтому `MapView`
режет картинку на горизонтальные полосы, по одной на строку земли, и каждая
полоса сортируется вместе со стоящими спрайтами строки, которую покрывает.

`MapView::DrawHexCritter` добавляет спрайт плоского существа как
`DrawOrderType::GroundCritter`; `MapView::DrawHexItem` рисует динамический
плоский предмет, чей порядок уже называет `GetItemDrawOrder` как `GroundItem`,
включая его копии `DrawMultihexLines` и `DrawMultihexMesh`, полосами `GroundItem`.
Затем `MapView::AddGroundBands` спрашивает у исходного спрайта
`GetGroundBandShifts(mapSize)`: диапазон сдвигов строки от строки исходного
гекса, который покрывает текущий кадр, всегда включающий `0` и ограниченный
строками карты. Исходный спрайт становится полосой сдвига `0`, остальные сдвиги
получают полосы через `AddExtraSprite`; все они привязаны к цепочке исходного
поля и, как полосы предметов, следуют его скрытию, прозрачности и
инвалидации.

`MapSprite::SetGroundBand(rowShift, firstShift, lastShift, sortShift)` задаёт
вертикальное отсечение и ключ сортировки полосы. Полоса сдвига `k` покрывает строки карты
`[k * L + H / 2 - L, k * L + H / 2)` от центра гекса, где `L` —
`MAP_HEX_LINE_HEIGHT`, а `H` — `MAP_HEX_HEIGHT`: она заканчивается на нижнем
краю гексов своей строки, поэтому ноги стоящего спрайта внутри своего гекса
никогда не закрываются полосой следующей строки. Первая и последняя полосы
открыты, так что позднейший кадр анимации другого размера всё равно рисуется
целиком. Диапазон хранится относительно центра гекса, поднятого на высоту
спрайта; `GetClipY` возвращает его, а `GetClipMapY` переводит в координаты
карты. Ключ — стоящий ключ `MakeDrawOrderPos` со строкой исходного гекса плюс
`sortShift`. Он равен `k`, если полоса не поднята. Для других порядков рисования
и для строки выше карты ключ отклоняется.

Подножие большой стоящей картинки, например скалы, может опускаться на несколько
строк ниже гекса, по которому она сортируется, и на этих строках бывают свободные
гексы. Тело там лежит на подножии, но его полосы строк выше этого гекса ушли бы
под картинку и обрезали тело. `MapView::GetGroundBandFloor` ищет статичный стоящий
предмет, у картинки которого есть непрозрачные пиксели под серединой тела на две
или больше строк ближе строки самого предмета, но не ближе строки тела. Все полосы
дальше строки, следующей за этим предметом, сортируются по ней и рисуются поверх
него. Выше исходной строки полоса не поднимается. Подножие в одну строку не
считается, поэтому стена по-прежнему закрывает часть тела за собой. Предметы со
спрайтовой геометрией пропускаются: их полосы уже сортируются по гексам, на
которых стоят. Пропускаются и подвижные предметы, потому что при их перемещении
полосы не создаются заново. Существо рядом с предметом на строке дальше поднятой
рисуется под поднятыми полосами.

В отличие от вертикальных полос предметов, каждая полоса земли сохраняет
исходный гекс как гекс своего спрайта. Поэтому цвета света, опорная глубина,
запросы гекса сущности (`GetVisibleMapSpriteAtHex`) и правило скрытия остаются
такими же, как у целой картинки, и у тела поперёк границы света нет шва. У
полосы земли нет вертикального наклона глубины: `SpriteManager::DrawSprites`
пишет для неё постоянную опорную глубину, как для прежнего плоского слоя.

`DrawSprites` пересекает вертикальное отсечение с горизонтальным и рисует полосу
одним квадом региона текущего кадра. Плоская 3D-модель режется так же, и модель
рисуется в атлас только один раз за обновление кадра. Каждая полоса берёт на
своих краях цвета света целой картинки (`AtlasSprite::GetSpanColors`), поэтому
полосы тела смыкаются без шва света. `ModelSprite::GetSpanColors` охватывает
кадр освещения модели, а не обрезку её позы, поэтому свет столбца картинки
остаётся на месте, пока обрезка следует за позой.

При прямом выводе в сцену или без подходящего региона атласа картинка
рисуется один раз в полосе с центром гекса (`MapSprite::IsClipYOrigin`). Так
рисуются и частицы в режиме сцены: их кадр атласа не пригоден для регионов,
поэтому `DrawSprites` вызывает их `DrawInScene` один раз.
`MapView::GetItemAtScreen` отбрасывает пиксель вне вертикального отсечения так
же, как вне горизонтального, а `MapView::GetCritterAtScreen` сравнивает плоское
существо через полосу под указателем, поэтому труп выбирается в том порядке, в
каком нарисован. Спрайт без картинки на момент создания — одна полоса с обеими
открытыми сторонами.

Статичный плоский предмет остаётся целым в `FlatItemPreLight` под проходом
света, потому что его уже освещает цель рендера света. Скриптовые спрайты
`MapSpriteHolder` сохраняют запрошенный порядок и не режутся. Слой, нарисованный
в `OnRenderMap_AfterFlatSprites`, лежит под полосами земли, поэтому трупы и
добыча рисуются поверх него.

## Чек-лист проверки

При изменении frontend/rendering убедитесь, что:

- `Application` init работает для graphical, headless и test/tool flows;
- input changes сохраняют `InputEvent` invariants и mapping client script events;
- touch/gamepad changes platform-neutral либо явно guarded;
- изменение проверено на affected backend: Null/headless, OpenGL/WebGL, Direct3D, Vulkan или SDL_GPU;
- render-target stack push/pop и restoration previous target сохранены;
- orientation учитывает `IsRenderTargetFlipped()`: OpenGL flipped, Direct3D/Vulkan/SDL_GPU not flipped;
- effect changes описывают parsing config, shader files и script-value buffers; Vulkan resources соблюдают set-0-UBO/set-1-sampler;
- Web changes связаны со [сборкой, упаковкой и отладкой в браузере](../../how-to/platforms/web-debugging.md), Android — со [сборкой, упаковкой и отладкой на Android](../../how-to/platforms/android-debugging.md), native/script attach/debug — с [нативной, AngelScript и Managed отладкой](../../troubleshooting/debugging.md).

Группы крыши пересчитываются по признаку изменения покрытия, включая динамическое добавление, удаление и перемещение. Запросы и перестроение карты вызывают `EnsureRoofNums`; кадры без изменений не сканируют всю карту. Последний гекс `SetHiddenRoof` сохраняется и повторно разрешается после перенумерации, поэтому разрыв или объединение группы не скрывает постороннюю крышу. Решётка начинается от действительного якоря плитки, включая нечётные координаты.
