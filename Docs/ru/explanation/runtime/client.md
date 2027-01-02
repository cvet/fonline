---
layout: default
title: Клиентская среда выполнения
locale: ru
document_id: client-runtime
permalink: /Docs/ru/explanation/runtime/client.html
---
<!-- docs-translation: {"document_id":"client-runtime","locale":"ru","source_path":"Docs/en/explanation/runtime/client.md","source_sha256":"54aa9b1b6999b975a2ed3f505e877bc5140b85d137b49b7d276ef0a517dfd88c"} -->
# Клиентская среда выполнения

> Документация движка. Эта страница описывает переиспользуемое поведение клиентского runtime в `Source/Client/`; политика игрового интерфейса, игровые правила и конкретный контент принадлежат встраиваемому проекту.

## Назначение

Клиентский runtime превращает запечённые ресурсы, состояние сервера, локальный ввод и скрипты в вид игры для игрока. Он не владеет решениями игрового дизайна, а предоставляет переиспользуемые части движка, которыми игровой проект управляет через скрипты, конфигурацию, ресурсы и серверные сообщения.

Читайте эту страницу вместе со следующими документами:

- [Модель сущностей](../entity-and-property-model/) - модель сущностей, свойств и прототипов, которую оборачивают клиентские views.
- [Карты, движение и геометрия](../maps-and-movement.md) - позиции на карте, поиск пути, трассировка линий и контексты движения.
- [Форматы изображений и спрайтов](../../how-to/content/image-format.md) - импорт изображений, композиция FOFRM, загрузка запечённых sprites, atlases и cache behavior.
- [Форматы шрифтов и компоновка текста](../../how-to/content/font-format.md) - привязка TrueType-лиц, шрифт по умолчанию, цветные лица, конвертер bitmap-шрифтов, layout текста, rendering flags и inline colors.
- [Sprite Root Motion](../../how-to/content/sprite-root-motion.md) - 2D offsets отдельных кадров и согласование циклов ходьбы и бега с движением.
- [Video.md](../../how-to/content/video.md) - экспериментальные ресурсы Ogg/Theora, управляемое скриптом воспроизведение, память и визуальная проверка.
- [Сеть и авторитетность](../authority-and-networking/) - command buffers, transports и синхронизация свойств.
- [Встраивание agent host](../../how-to/project/agent-host.md) - необязательная точка доступа для разработки, которую может нести клиент (`ClientEngine::GetAgentHost()`).
- [Frontend и рендеринг](../rendering/) - platform windows, input, audio и renderer backends.
- [сборка, упаковка и отладка в браузере](../../how-to/platforms/web-debugging.md), [сборка, упаковка и отладка на Android](../../how-to/platforms/android-debugging.md) и [нативная отладка, AngelScript и Managed C#](../../troubleshooting/debugging.md) для platform-specific validation flows.

## Проверенные пути исходного кода

- `Source/Client/Client.h`
- `Source/Client/Client.cpp`
- `Source/Client/ClientMainLoop.cpp`
- `Source/Client/ClientConnection.h`
- `Source/Client/ClientConnection.cpp`
- `Source/Client/ResourceManager.h`
- `Source/Client/ResourceManager.cpp`
- `Source/Client/FontManager.h`
- `Source/Client/FontManager.cpp`
- `Source/Client/FontRasterizer.h`
- `Source/Client/FontRasterizer.cpp`
- `Source/Client/MapView.h`
- `Source/Client/MapView.cpp`
- `Source/Scripting/ClientMapScriptMethods.cpp`
- `Source/Scripting/ClientGlobalScriptMethods.cpp`
- `Source/Scripting/Managed/ManagedScriptBackend.cpp`
- `Source/Client/CritterView.h`
- `Source/Client/CritterHexView.h`
- `Source/Client/ItemView.h`
- `Source/Client/ItemHexView.h`
- `Source/Client/LocationView.h`
- `Source/Client/PlayerView.h`
- `Source/Client/DefaultSprites.h`
- `Source/Client/DefaultSprites.cpp`
- `Source/Client/SpriteManager.h`
- `Source/Client/SpriteManager.cpp`
- `Source/Client/TextureAtlas.h`
- `Source/Client/TextureAtlas.cpp`
- `Source/Client/ModelAnimation.h`
- `Source/Client/ModelAnimation.cpp`
- `Source/Client/ModelBakedData.h`
- `Source/Client/ModelBakedData.cpp`
- `Source/Client/ModelManager.h`
- `Source/Client/ModelManager.cpp`
- `Source/Client/ModelInstance.h`
- `Source/Client/ModelInstance.cpp`
- `Source/Client/ModelInformation.h`
- `Source/Client/ModelInformation.cpp`
- `Source/Client/ModelHierarchy.h`
- `Source/Client/ModelHierarchy.cpp`
- `Source/Client/ModelSprites.h`
- `Source/Client/ModelSprites.cpp`
- `Source/Client/ModelSpriteLayout.h`
- `Source/Client/ModelSpriteLayout.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Common/ModelBounds.cpp`
- `Source/Client/ParticleSprites.h`
- `Source/Client/ParticleSprites.cpp`
- `Source/Client/RenderTarget.h`
- `Source/Client/RenderTarget.cpp`
- `Source/Tests/Test_ClientEngine.cpp`
- `Source/Tests/Test_AngelScriptClientEngine.cpp`
- `Source/Tests/Test_ClientRuntimeApi.cpp`
- `Source/Tests/Test_ClientDataValidation.cpp`
- `Source/Tests/Test_ClientServerIntegration.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ModelAnimationRuntime.cpp`

## Владелец runtime: `ClientEngine`

`ClientEngine` из `Source/Client/Client.h` наследует `BaseEngine` и `AnimationResolver`.
В нём объединяются данные общего слоя (сущности, свойства, прототипы, сетевые буферы),
службы платформы и игровые скрипты. Он отвечает за следующие задачи.

- Инициализация клиента, покадровое выполнение `MainLoop()` и остановка.
- Обработка ввода и подключение к серверу через `ClientConnection`.
- Создание, регистрация, снятие с регистрации и поиск клиентских сущностей по ID.
- Обработка сообщений о персонажах, предметах, картах, пользовательских сущностях, синхронизации времени, движении, действиях и свойствах.
- Управление спрайтами, эффектами, шрифтами, [звуком](../../how-to/content/audio.md), [видео](../../how-to/content/video.md), ресурсами, кешем и поверхностями отрисовки.
- Вызов `OnStart`, `OnLoop`, `OnConnected`, `OnDisconnected` и событий отрисовки карты, ввода, появления и исчезновения сущностей, загрузки и выгрузки карт.

## Жизненный цикл клиента

В `Source/Client/ClientMainLoop.cpp` находится общий цикл исполняемого файла
и библиотеки клиента. Встроенный клиент, который тест создаёт напрямую,
может обойтись без загрузчика и проверки обновлений.

1. [Платформенный слой](../rendering/) инициализирует окно, отрисовку, ввод и звук. В режиме без графики у пользователя нет видимого окна.
2. При `Common.Packaged` со значением false функция `SyncClientResources()` пропускает проверку обновлений. В упакованной игре `ResourcesReady` разрешает создать клиент **в одном из следующих кадров**. `SettingsRestartRequired` запрашивает выход. При `BinariesStaged` дополнительно сохраняется путь к подготовленной библиотеке для загрузчика. Если экран входа не появился, начните с [обновления клиента](client-updater.md).
3. `GetClientResources` подключает [источники ресурсов](../../reference/settings/configuration-and-data-sources.md). В установленной игре доступный для записи слой имеет приоритет над базовыми файлами. Конструктор загружает метаданные и инициализирует выбранные скриптовые подсистемы. Сначала вызывается `ClientInitHook`, затем `InitModules()` и лишь потом `OnStart`.
4. В режиме без графики цикл автоматически вызывает `Connect()` после создания клиента. В игре с интерфейсом подключение может начаться в ответ на действие пользователя. `MainLoop()` обрабатывает ввод, сеть, скрипты и отображение. Один экземпляр клиента может отключаться и подключаться повторно.
5. При остановке `ClientEngine::Shutdown()` вызывает `Disconnect()`, затем `OnFinish`, завершает отложенное удаление и освобождает подписки и менеджеры. Исключение из-за устаревших ресурсов в главном цикле тоже может остановить экземпляр и вернуть приложение к синхронизации ресурсов. О любой другой ошибке, покинувшей главный цикл, приложение сообщает, и следующий кадр продолжает тот же клиент; при `Client.RecreateOnError = True` клиент вместо этого останавливается, а следующий кадр создаёт новый. Храните состояние сессии вне глобальных переменных процесса.

На обычном пути игрока выберите самое раннее событие, к которому уже доступны нужные данные.

| Событие | Что известно | Типичная ошибка |
|---|---|---|
| `OnConnected` | Рукопожатие завершилось, клиент создал `PlayerView` с пустым ID. | Открыть экран персонажа, считая вход успешным. |
| `OnLoginSuccess` | Сервер подтвердил вход. | Считать, что карта и управляемый персонаж уже доступны. |
| `OnMapLoad` | Подготовлен контекст локальной карты или группы вне карты. | Принять начальный список сущностей за полный. |
| `OnMapLoaded` | `Net_OnPlaceToGameComplete` установил `_mapLoaded`. | Полагаться на наличие локальной карты. Перед обращением к карте и управляемому персонажу проверьте, что они есть. |

В [примере первого клиента](../../tutorials/first-client.md) показан сигнал готовности,
который определяет сама игра. При разборе ошибок сверяйте [журналы](../../reference/runtime/log-files.md)
с текущим запуском. Строка об окончании загрузки предыдущей карты ничего не говорит
о готовности после перехода.

`ClientSessionMarker` — диагностический файл в writable root клиента, общий для host и runtime. Он хранит build/start time, идентификатор процесса (`Pid` и `ProcessStart`) и последнюю стадию shutdown: `MainLoopExited`, `ClientStopped`, `ApplicationReset`, `ShutdownHookDone`, `GlobalDataTeardown` (с именем текущего набора global data), `RuntimeReturned`, затем `ExitRequested`. Числовые значения стадий сохраняют исторический смысл, а не этот порядок. Host оставляет marker до завершения процесса: DLL detach и runtime callbacks ещё могут зависнуть. Следующий запуск молча удаляет marker на `ExitRequested` только если именно тот процесс уже завершился; иначе сообщает о всё ещё работающем предыдущем процессе либо некорректном завершении. Неизвестная/испорченная стадия и отсутствующий идентификатор процесса не доказывают чистый выход. Каждая запись проверяет identity, чтобы старый instance не завершил marker нового. Файл не является межпроцессным registry или lock. В Windows liveness определяется polling process handle, а не кодом выхода `259`.

## Подключение к серверу и отправка сообщений

`ClientConnection` (`Source/Client/ClientConnection.h`, `Source/Client/ClientConnection.cpp`) владеет состоянием клиентского transport и скрывает, используется ли interthread, TCP sockets или UDP-capable sockets.

`ClientNetwork.RequireInterthreadTransport = True` требует внутрипроцессный listener на `Network.ServerPort`. Без него `Connect()` немедленно завершается с `ConnectResult::Failed`, не пытаясь подключиться через TCP, UDP или WebSocket; доступный listener имеет приоритет и при `ClientNetwork.UseUdp = True`. Значение по умолчанию false сохраняет обычный выбор транспорта и fallback. Это клиентская opt-in настройка для embedded-клиентов; серверные допуск и аутентификация остаются независимыми.

Основные обязанности:

- `Connect()` выбирает connection mode из `ClientNetworkSettings` и создаёт `NetworkClientConnection`;
- `CreateNetworkConnection(bool use_udp)` выбирает socket или UDP socket transport;
- `Process()` продвигает connect, receive, dispatch и send;
- `Disconnect()` завершает активный transport и вызывает настроенный disconnect handler;
- `TryFallbackToTcp()` предоставляет fallback, пока соединение ещё устанавливается: от подключения по UDP до ответа сервера на рукопожатие. Сбой транспорта после этого ответа завершает сессию через обработчик отключения: соединение по TCP стало бы новой серверной сессией, и состояние, построенное на первой, на ней продолжиться не может;
- `Net_SendHandshake()`, `Net_OnHandshakeAnswer()` и `Net_OnPing()` обрабатывают protocol messages уровня соединения;
- `AddMessageHandler(NetMessage, MessageCallback)` связывает protocol messages с handlers `ClientEngine::Net_On...`.

Семантическими handlers владеет `ClientEngine`. Среди них `Net_OnInitData`, `Net_OnAddCritter`, `Net_OnRemoveCritter`, `Net_OnProperty`, `Net_OnLoadMap`, `Net_OnSomeItems`, `Net_OnRemoteCall`, `Net_OnAddCustomEntity` и `Net_OnRemoveCustomEntity`.

При обычной ошибке подключения `Net_OnConnect()` снимает ожидающий запрос до
вызова `OnConnectingFailed`. Главный цикл не повторяет попытку каждый кадр:
скрипт или действие пользователя должны снова явно вызвать `Game.Connect()`.

Формат протокола описан в [сети и авторитетности](../authority-and-networking/). Проверка client/server handshake находится в `Source/Tests/Test_AngelScriptClientServerIntegration.cpp`, прежде всего в `AngelScriptClientAndServerHandshakeOverInterthreadTransport`.

Клиентские script continuations, запланированные через `ScheduleDelayedCallback()`, обрабатываются один раз за проход main loop из snapshot callback, уже готовых в начале этого прохода. Callback, который планирует другой callback с нулевой задержкой, включая `Yield(0)`, продолжится на следующем проходе, а не re-enter немедленно. Это не позволяет script wait loops вытеснить следующий network/input tick.

## Модель сущностей и представлений

Клиентские игровые объекты не являются необработанными серверными сущностями. Это view entities, объединяющие данные сущностей Common-слоя с клиентским состоянием rendering, input и presentation.

Основные view types:

- `PlayerView` - клиентское представление текущей сущности игрока.
- `LocationView` - клиентская сущность локации.
- `MapView` - сущность карты вместе с map rendering, локальными spatial indexes, lighting, scrolling, zoom и hit testing.
- `CritterView` - сущность персонажа, видимая вне контекста текущей карты.
- `CritterHexView` - персонаж на гексе карты с поведением движения, направления и map rendering.
- `ItemView` - сущность предмета в инвентаре или общем клиентском контексте.
- `ItemHexView` - предмет на гексе карты с map flags, размещением sprite, blockers и влиянием на lighting.
- custom client entities - создаются `CreateCustomEntityView()` при получении синхронизируемого custom entity entry.

`ItemHexView::RefreshAnim()` подготавливает новый sprite до переключения владельца анимации и указателя отображения. При исключении настройки остаётся выбранной прежняя анимация; изменения, уже сделанные загрузчиком, общим sprite или property setter, не откатываются. `Test_ClientEntityLifetime.cpp` проверяет ошибки фазы, направления и запуска с последующим успешным обновлением.

`ClientEngine::RegisterEntity()` и `ClientEngine::UnregisterEntity()` поддерживают lookup id-to-entity для network handlers и скриптов. `Source/Tests/Test_ClientEngine.cpp` проверяет регистрацию клиентских сущностей и их удаление из lookup.

`Item.Ownership` не синхронизируется. Поэтому snapshots предметов, полученные
вне owned holder, проходят через `ClientEngine::ReceiveDetachedItem()`, который
восстанавливает данные и явно задаёт `ItemOwnership::Nowhere`. Так приходят
списки вещей. У отсоединённого снимка не должен оставаться нулевой элемент
перечисления (`MapHex`), иначе отображение и действия клиента примут предмет из
чужого инвентаря за объект на текущей карте. Обработчик списка также требует
ненулевой идентификатор сущности, поскольку вызывающий код хранит эти предметы
и обращается к ним.

`ClientEngine::Net_OnCritterInventory()` целиком заменяет видимый инвентарь другого персонажа на текущей карте или вне её, в том числе пустым набором. Новые представления вещей получают прототип, публичные свойства и видимые вложенные сущности. Затем клиент обновляет вид персонажа на гексе и его источник света. Замену для своего персонажа обработчик отклоняет: его вещи приходят через `Net_OnChosenAddItem()`, `Net_OnChosenRemoveItem()` и обновления свойств. Вещи неизвестного персонажа он считывает и отбрасывает.

`Net_OnProperty()` пропускает обновление вещи, которой у клиента нет. Сервер отправляет такое обновление, когда запись делает вещь видимой, а сама вещь приходит со следующей заменой. Действия, предсказание и уведомления определяет проект. См. [передачу инвентаря](../authority-and-networking/#маршрутизация-изменений).

## Архитектура runtime 3D-моделей

Клиентский 3D path использует пары модулей `Model*.h` / `Model*.cpp` с одной границей владения на модуль. Типы представления mesh принадлежат `ModelHierarchy`; renderer-independent операции pose и links входят в `ModelAnimation`.

| Модуль | Ответственность |
| --- | --- |
| `ModelManager` | Runtime entry point, caches описаний и hierarchies моделей, загрузка baked mesh и создание model instances. |
| `ModelHierarchy` | Общая загруженная topology `ModelBone`, mesh/bind data, model textures/effects и типы представления mesh для hierarchy и instances. Не владеет изменяемым результатом animation pose. |
| `ModelInformation` | Одно разрешённое baked-описание `.fo3d`: ссылка на hierarchy, canonical/runtime joint identities, animation lookup tables, cuts/links, draw metadata и один immutable `ModelAnimationRuntimeRig`. |
| `ModelInstance` | Всё изменяемое per-instance состояние: controller timelines, runtime pose, snapshots world matrices, mesh state и batching, cuts, attachments, particles, procedural transforms, projection и draw submission. |
| `ModelAnimation` | Timeline, transitions, callbacks, reverse/freeze/play-once и binding semantics animation controller движка вместе с engine-owned контрактом clip/rig/pose, sampling и blending на Ozz за PImpl, canonical-joint mapping, linked-pose resolution и проверенным построением rest-pose matrices для direct raw models. |
| `ModelBakedData` | Небольшие defensive reader helpers, общие для client model loaders, прежде всего preflight count-versus-unread-data до allocation. |
| `ModelCut` | Операции с геометрией разрезов: удаление содержимого объёма разреза и отделение части скина вместе с поддеревом костей. |
| `ModelSpriteLayout` | Расчёты для model sprites: уровень качества, бюджет обновлений, размер и размещение кадра, поля размытия тени. |
| `ModelSprites` | Адаптер `ModelManager` / `ModelInstance` к atlas-backed sprite rendering. |

Направление владения выбрано намеренно:

- `ModelManager` кеширует общие объекты `ModelHierarchy` и `ModelInformation`;
- каждый созданный `ModelInstance` ссылается на один `ModelInformation`, но владеет своими изменяемыми controllers, pose buffers, matrices, mesh overrides и children;
- общие nodes `ModelBone` хранят только topology, rest/bind и drawable data; результаты pose никогда не записываются обратно в общую hierarchy;
- canonical animation joints могут существовать без физического `ModelBone`, поэтому canonical indexing и cross-model pose links принадлежат `ModelAnimation`, а не `ModelHierarchy`.

Вызывающий код подключает только manager, information, hierarchy, instance, animation или baked-data contract, который он использует. Небольшие пассивные типы остаются со своим owning module, а не образуют пустые translation units.

`ModelAnimationRuntimeClip`, `ModelAnimationRuntimeRig` и `ModelAnimationRuntimePose` скрывают backend state за PImpl. Public header предоставляет только engine-owned runtime values и spans; Ozz headers, archive objects, sampling contexts и matrix buffers остаются в `ModelAnimation.cpp`. `ModelAnimationData` задаёт native versioned wire contract, общий с baker, а `ModelAnimationConverter` владеет offline conversion. Engine API не называет и не моделирует взаимозаменяемые animation backends: Ozz является implementation detail native model-animation runtime и baked format движка.

## Анимация модели персонажа

Полный контракт загрузки и композиции `.fo3d`, включая source meshes, layers, root modifiers, child models, particles, transforms, materials, cuts и rendering controls, описан в [формате моделей](../../how-to/content/model-format.md).

3D-модели персонажей используют отдельные controllers body/action и movement animations. `ModelInstance::PlayAnim()` применяет animation-specific speed (`AnimSpeed`) к controller тела и действия, а `RefreshMoveAnimation()` назначает gait и масштабирование movement speed track контроллера движения. Когда активны оба, movement controller продвигается только с base/link/global speed модели и не должен наследовать `AnimSpeed` текущего действия тела. Иначе быстрые действия вроде use/pick-up чрезмерно ускоряют цикл ног движущегося персонажа.

Выбор анимации движения удерживает текущий callback инициализации до его возвращения. Если callback заменяет или очищает себя либо вложенный выбор запускает новый запрос, результат прежнего выбора отбрасывается до применения.

Имя анимации с префиксом `~` проигрывает source clip в обратном направлении: playback time `t` выбирает clip в `duration - fmod(t, duration)`, поэтому точная граница loop начинает с конца clip. При отключённой интерполяции то же правило nearest key применяется к этому обратному source time.

Каждый baked `.fo3d` имеет обязательный versioned header `LFMODINF` schema 7 и обязательный payload `LFOZZRIG` schema 2, созданный для pinned `ozz-animation` 0.16.0. `ModelInformation` строго загружает и хранит один immutable `ModelAnimationRuntimeRig`. Его PImpl содержит canonical Ozz skeleton, unique clips, base/clip remaps, presence masks, nearest timelines и разрешённую таблицу state/action bindings. Loader отклоняет unversioned files и любой partial или inconsistent rig; после ошибки Ozz он не переходит к другому payload.

Ozz является production path animated pose. Controllers тела и движения продвигают только timeline/event state. Каждая зарегистрированная анимация хранит прямые Ozz clip index/duration/reverse metadata и immutable набор bound joints из presence mask clip. Joint привязывается только при совпадении canonical и точного runtime имени, поэтому resource-renamed root модели намеренно не попадает в source-root animation. Per-track masks allowed joints и transition suppression дополнительно фильтруют bindings до передачи track state в per-instance Ozz pose.

Ozz выполняет sampling clip, blending тела, замену movement-only joints, повороты костей `RotationBone` и `DrivenBone` и local-to-model evaluation. Каждый `ModelInstance` сохраняет snapshot полученных world matrices, а skin palettes, linked children, particles и bone queries читают snapshot owning instance. Attachments link-all переопределяют только совпавший joint после evaluation и намеренно не пересчитывают descendants, сохраняя установленный порядок attachments.

Canonical joint names, точные runtime lookup names и bindings name-to-index не зависят от физической hierarchy `ModelBone`. Base joints сохраняют read-only physical bone для meshes и cuts; joints из анимации не имеют `ModelBone` и никогда не материализуются в общей cached hierarchy. Base root намеренно хранит runtime alias resource path, а contributed joints используют canonical names, сохраняя точный legacy lookup и semantics подавления root animation. Runtime particles, attachment resolution, link-all matching и queries bone position работают с canonical indices; поэтому link-all может привязать contributed joints без physical bones. Authored one-bone link validation в текущей baking schema по-прежнему ограничена base hierarchy.

Static `.fo3d` instances вычисляют пустой набор Ozz tracks, поэтому canonical rest и повороты костей `RotationBone` и `DrivenBone` используют тот же runtime, что и animated instances. За пределами Ozz остаются только direct raw-model instances, строящие parent-ordered world matrices через validation helpers из `ModelAnimation`.

Для предпросмотра модели с седоком используйте `Game.DrawMountedCritter3d(...)`.
После обычных аргументов `Game.DrawCritter3d(...)` укажите имя места из описания основной модели,
модель седока, её состояние, действие и слои. Седок следует за костью места и его целями
обратной кинематики. У обеих моделей общие поворот, время, область отсечения и габариты.
В окне предпросмотра `viewRect` охватывает и ту часть фигуры седока, которая выступает
над силуэтом основной модели в покое. На карте `Critter.GetTopScreenPos` не учитывает седока.
Повторные вызовы используют прежнего седока до смены модели или места. Обычная отрисовка
того же экземпляра убирает седока. Пустое имя модели седока или отсутствие места вызывает ошибку.

Клиентская script pair `Game.DrawCritter3d(...)` и `Game.GetDrawCritter3dBounds(...)` поддерживает переиспользуемый GUI layout вокруг model sprite. После отрисовки instance запрос bounds возвращает два rectangles относительно draw anchor либо `false`, если instance ещё не создал valid model sprite. `drawRect` охватывает полный цикл выбранной animation и непрерывный диапазон facing вместе с projected shadow. `viewRect` - стабильный логический rectangle модели и layers для names, coarse picking и подобного presentation. Код GUI preview вписывает и центрирует view rectangle; world-space overlays используют stable view rectangle как logical anchor, не дублируя 3D projection rules и не завися от текущего atlas crop.

Baked model meshes начинаются обязательным header `LFMODMSH` schema 1 и содержат только recursive hierarchy/bind/drawable mesh payload, за которым при флаге `1` следуют потоки упрощённых индексов. Клиент потребляет его целиком и отклоняет данные без header, с несовпадающей schema, truncated или trailing data. Runtime identity clip, duration, joint presence и sampling поступают только из baked Ozz rig.

Вложенный hash LF archive обнаруживает случайное повреждение, но не обеспечивает authentication. Ozz deserialization считает baked resource pack доверенным; deployments, позволяющие атакующему изменять packs, должны аутентифицировать pack до запуска loader.

## Загрузка sprites и atlases

Стандартный клиент не декодирует исходные PNG/TGA или legacy image bytes. `ResourceManager` приводит расширение baked resource к нижнему регистру, выбирает зарегистрированный `SpriteFactory` и кеширует копируемые sprites по path и `AtlasType`. `DefaultSpriteFactory` читает private container `ImageBaker` и возвращает `AtlasSprite` для одного static frame либо `SpriteSheet` для animation/directions. Конкретные RGBA frames загружаются в требуемый atlas с дублированными one-pixel filter borders и hit mask из alpha. Неудачные пути и ошибки фабрик мемоизируются отдельно; обычная очистка сохраняет их, а ForgetFailedSprite или InvalidateSpriteResource явно разрешает повторную попытку.

Полный контракт source format, FOFRM, baked record, default extension, atlas и cache описан в [форматах изображений и спрайтов](../../how-to/content/image-format.md). Код проекта должен пропускать поддерживаемые sources через pinned baker, а не разбирать private baked stream.

Particle resources идут через отдельный backend-neutral factory path. `ParticleManager` выбирает включённый SPARK или Effekseer backend по baked extension `.spk` или `.efk` и создаёт независимое simulation state для каждого instance. SPARK backend кеширует parsed graphs по точному path; failed loads не кешируются. `ParticleSpriteFactory` получает framing sprite из обязательных baked bounds и выбирает atlas-backed либо direct map-scene rendering; attachments к model bone используют 3D composition path. Полный контракт authoring, baking, renderer, cache, tooling, script и validation описан в [формате и исполнении частиц](../../how-to/content/particle-format.md).

## Root motion 2D-sprite

Движущиеся 2D-персонажи сохраняют логический progress path/hex в `MovingContext`, а `CritterHexView` проецирует текущее integer-pixel displacement на накопленный цикл `Motion` выбранного walk/run sheet. Полученные frame и `_offsAnim` выравнивают визуальную походку без изменения authoritative movement. Смена direction-specific sheet сохраняет wrapped phase цикла; начало и остановка движения сбрасывают anchor. Полный контракт данных и математики описан в [Sprite Root Motion](../../how-to/content/sprite-root-motion.md).

## `MapView`: представление карты и локальное пространственное состояние

`MapView` - крупнейший client view class, поскольку связывает несколько подсистем:

- загрузку map file/static data через `LoadFromFile()`, `StartStaticDataLoading()` и `ContinueStaticDataLoading()`;
- удаление статических предметов конкретного экземпляра карты: `ContinueStaticDataLoading()` их пропускает, а на живой карте применяет `ApplyStaticItemRemovals()` по свойству `RemovedStaticItemIds`; удаление одностороннее и на загруженной карте не отменяется — см. [Карты, движение и геометрия](../maps-and-movement.md#удаление-статических-предметов);
- обработку карты через `Process()`;
- map rendering через `DrawMap()` и staged render events в `ClientEngine`, перечисленные в [порядке отрисовки карты](../rendering/#порядок-отрисовки-карты-и-слои-проекта);
- field indexes предметов и персонажей;
- item hit testing по active map и indoor-mask sprites: drawable хранит owner
  `ItemHexView`, hidden primary sprite пропускается, а разрешённый
  extra/multihex sprite остаётся selectable. Перемещение или уничтожение item
  сразу меняет active-sprite set, поэтому stale padded viewport cell не может
  победить. Предмет, который уже ушёл с карты, рисуется до конца затухания, но
  hit test его пропускает, и `map.GetItemsOnHex(hex)` его больше не возвращает;
- преобразование координат, zoom, scrolling, screen-to-map и map-to-screen;
- helpers поиска и обрезки пути поверх `PathFinding::FindPath()`;
- line tracing для bullets и light fans. `MapView::ApplyLightFan` трассирует каждый light source на полный `Distance` в гексах, не менее 1, и передаёт per-light falloff metadata primitive shaders через `PrimitivePoint::EggData` в vertex attribute slot 3 (`InTexEggCoord`). `LightFanToPrimitves` записывает traced radius в гексах и normalized center alpha, чтобы shader мог восстановить hex-distance-from-edge fragment и затухание на фиксированной полосе гексов независимо от общей длины света. Light fan персонажа следует sprite offset персонажа (`HexView::GetSpriteOffsetPtr()`), поэтому свет всегда остаётся под sprite и эти значения не должны расходиться. Offset ограничен в источнике: `current_hex` из `MovingContext::EvaluateRawProgress` может отставать от smooth lerp, а client prediction reconciliation в `ReceiveCritterMoving` может включить inter-hex delta в offset при быстрых нажатиях шага, но `CritterHexView::StopMoving` переносит накопленный offset обратно в hex, привязываясь к фактически достигнутому sprite гексу и сохраняя только sub-hex remainder с инвариантом `hex + offset`, чтобы sprite не прыгал. Нормализация отказывается выбирать другой target hex, если это поле movement-blocked, и сохраняет исходный offset, не позволяя client reconciliation сообщить hex, к которому сервер не может найти путь. Offset не может неограниченно расти и утащить fan от персонажа. Items используют тот же `GetSpriteOffsetPtr()`;
- локальные lighting sources и render targets;
- helpers mapper mode для tools движка.

`MapView` остаётся клиентским view общей модели карты. Переиспользуемые правила координат и поиска пути принадлежат [картам, движению и геометрии](../maps-and-movement.md); presentation details render targets, light textures, transparent eggs, map scrolling и hit testing принадлежат этой странице и [Frontend и рендеринг](../rendering/).

Интенсивность map light source задаётся percentage magnitude (`0..100`; отрицательные значения сохраняют magnitude, но включают constant/personal capacity semantics). `MapView` ограничивает текущий animated percentage, преобразует его во внутреннюю raw falloff scale (`0..10000`), а затем масштабирует RGB light map к диапазону света движка (`0..200`) и primitive alpha к `0..255` через percentage day-light capacity source. `SetDayColors()` инвалидирует применённые light fans при изменении цвета карты или percentage light capacity. Capacity входит в cached per-hex lighting, а цвет тонирует sprites во время отрисовки.

`GetHexOffset(from, to)` равен `GetHexPos(to) - GetHexPos(from)`, поэтому при прокрутке view origin `RebuildMapOffset()` перемещает каждую light vertex на одинаковую pixel delta. `MapView` сдвигает cached `_lightPoints` на эту delta вместо перестроения каждого fan. Скрытие последнего видимого hex источника света по-прежнему заставляет перестроить primitives, чтобы убрать оставшиеся triangles, а вошедшие в view источники заново применяют fans и выполняют обычное перестроение. `Test_Geometry.cpp` закрепляет инвариант uniform translation.

Переиспользуемый API представления карты включает `SetExtraScrollOffset()` для transient camera offsets, которыми владеют скрипты. Движок применяет offset к map view, но game-specific screen effects вроде quake/shake timing и fade overlays принадлежат скриптам встраиваемого проекта.

`map.GetEntityAtScreenPos(pos, ignoreTransparentEgg = false)` возвращает выбранную
сущность или null в пустой точке. По умолчанию непрорезанные предметы имеют
приоритет над спрайтами внутри «яйца». Значение `true` снимает этот приоритет,
сохраняя alpha checks спрайта и обычный выбор сущностей по порядку отрисовки:
инструмент может выбрать саму полупрозрачную конструкцию. Меняется picking policy,
не render masks. Native `MapView::GetItemAtScreen` и `GetEntityAtScreen` имеют ту
же опцию с default false. Скриптовый default одинаков для всех скриптовых
бэкендов; режимы ввода, включающие опцию, принадлежат встраивающему проекту.

`map.GetVisibleItemOnHex(itemId, hex)` возвращает предмет с точным ID, только
если в запрошенной занятой клетке есть его действительный нескрытый sprite.
Учитываются нарисованные копии multihex, исходный sprite которых скрыт или
находится за экраном. Запрошенный гекс должен входить в ограниченную область
обзора; исходная клетка предмета может быть снаружи. Нулевой ID и неверный гекс
вызывают исключение; неизвестный ID, скрытая или недействительная копия,
физическая клетка без изображения и удалённый предмет дают null. Предмет,
нарисованный [полосами](../rendering/index.md#полосы-предметов-с-геометрией-спрайта),
считается имеющим видимый sprite на каждом гексе своих полос, где этим sprite
служит полоса, поэтому запрос и `item.GetSpriteMapAnchor` принимают и эти гексы.
При ручном футпринте `MultihexLines` у предмета с геометрией полосы по-прежнему следуют линиям бокса, а
футпринт поля следует ручному футпринту, поэтому запрос возвращает null на гексе
полосы вне него, где `item.GetSpriteMapAnchor` его всё же
принимает.
`item.GetSpriteMapAnchor(hex, localOffset, mapOffset, depthOffset)` использует
карту владельца предмета и то же правило видимости точной копии. Результат —
смещение в логических пикселях и поправка к глубине для независимого holder
на этой bitmap-плоскости; см. [привязки частиц](../../how-to/content/particle-format.md#интеграция).

Проверяется запись отрисовки, а не alpha отдельных пикселей или верхний
предмет в экранной точке.

Существующие `GetItem`, `GetItemOnHex`, `GetItems` и `GetItemsOnHex` сохраняют
фильтрацию области обзора по исходной клетке. `Item.IsVisible()` по-прежнему
проверяет основной sprite, а не видимость каждой дополнительной копии.

Прозрачные «яйца» скрывают экранные заслоняющие спрайты. `MapView::SetTransparentEgg` настраивает слот; перегрузка для существа берёт размер его спрайта. Скриптовая перегрузка с явным прямоугольником принимает `TransparentEggTarget` после `eggSize`. `TransparentEggTarget::AnyOccluder` затрагивает все подходящие спрайты; `Structure` — только стены и крыши, сохраняя предметы обстановки. `MapSprite::SetEggStructure` хранит классификацию; скриптовые спрайты наследуют флаги прототипа, крыши используют `EggAppearenceType::Always`. `CheckEggAppearence` включает спрайты на линии эллипса и скрывает весь участок стены без прежней поправки чётности гекса. Общее правило — `IsCutByTransparentEgg` (`Test_TransparentEgg.cpp`).

## Ресурсы, sprites, effects и render targets

### Хранение полей клиентской карты

`MapView` хранит поля в `ChunkedTwoDimensionalGrid`: двухуровневой таблице с
прямой индексацией nullable-владельцев плотных блоков. Параметр шаблона
`ChunkSide` должен быть ненулевой степенью двойки. `MapView` передаёт
`GameSettings::CLIENT_MAP_CHUNK_SIDE`, сейчас 16, поэтому его блоки имеют размер
16x16. Изменение этой константы времени компиляции требует пересборки нативных
потребителей; ключа runtime-конфигурации для неё нет. Верхний уровень хранит
по одному владельцу на 32x32 слота блоков; таблица слотов выделяется при первой
записи внутри неё. Первая запись в блок создаёт `ChunkSide * ChunkSide` полей
со значениями по умолчанию. Чтение отсутствующего блока возвращает общее пустое
поле без выделения памяти. Доступ использует деление координат и остаток от
деления на константные стороны и два обращения к массивам; хеширования
координат и отдельных узлов для каждого поля нет. Адрес существующего поля
сохраняется при создании других блоков. `ClearArea(origin, size)` сбрасывает все
поля обрезанного прямоугольника, освобождает полностью покрытые блоки и таблицу
слотов, когда из неё уходит последний блок; представления, которыми владеют эти
поля, вызывающий код удаляет заранее. Resize Mapper сохраняет пересечение
координат, удаляет вышедшие за границы поля и может менять их адреса. Unload
освобождает таблицы и все блоки.

`MapView::GetShootBlockRevision()` меняется каждый раз, когда меняется
`ShootBlocked` любого поля. Нативный код, который выводит что-то из этих флагов,
например преграды вокруг гекса, сравнивает это число с уже использованным и
обходит поля заново, только если они различаются.

Каждое поле хранит собственный `Light` — самый сильный цвет применённых к нему
источников света. Спрайт карты хранит указатели на свет своего гекса и двух
соседних, поэтому сразу получает изменения света. Обычно `MapView::SetupSpriteLight()`
выбирает соседей по типу угла. На стыке двух
[полос предмета](../rendering/index.md#полосы-предметов-с-геометрией-спрайта)
каждая полоса использует гекс другой полосы как соседний. Объём памяти для света
зависит от числа затронутых полей.

Этот свет гекса получают только спрайты, рисуемые после прохода света. Спрайты
ниже `DrawOrderType::PreLight` (тайлы и плоские статичные предметы)
накладываются под текстуру света и освещаются только ею, поэтому
`ItemHexView::SetupSprite()` не даёт им вершинного света.

На создании, прокрутке и освещении не остаётся ни выделений размером с карту,
ни проходов по всей карте. Группы крыш нумеруются по отслеживаемому множеству
полей с крышами по порядку: сначала x, затем y. Карта без осевой области прокрутки очищает только поля, которые
блокировала раньше; карта с такой областью по-прежнему обходит все ячейки, чтобы
отметить её линии. Resize Mapper удаляет представления за пределами нового
размера по спискам представлений. Созданный блок занимает всю свою ёмкость,
поэтому запись в каждый блок карты может приблизить расход памяти к плотному
хранению.

`ClientLargeMapFieldsStayWithinMemoryBudget` и
`ClientLargeMapScrollBoundsStayWithinMemoryBudget` измеряют реальный конструктор
пустой карты 1200x1200 с буферами видимой области и границами прокрутки.
`ClientMaximumSizeMapLoadsWithoutMapSizedWork` создаёт карту настроенного
размера `FO_MAP_MAX_SIZE` (до 128 000 ячеек по стороне), прокручивает её и
проверяет время и приватную память. Скрытый `ClientMapFieldAccessCost` сравнивает чтение/запись настоящих
полей с плотным и хешированным хранением. Его время относится только к этим
нагрузкам, а не к FPS всей игры или долгому 32-битному сеансу с фрагментацией;
см. [тестирование](../../contributing/testing/).

### Выгрузка карты и время жизни нативной памяти

`ClientEngine::UnloadMap()` уничтожает предыдущий `MapView` до создания следующей карты, если смена карты не сохраняет его как покинутую карту (см. ниже). Скриптовый handle может удерживать оболочку уничтоженной сущности: Managed wrappers освобождают нативную ссылку при финализации, а явный handle может сохраняться в обоих backends. Поэтому cell grid, view/light buffers, коллекции сущностей, отложенные владельцы предметов и ёмкость scratch buffers освобождаются при выгрузке, а не при окончательном удалении объекта. `MapSpriteList::InvalidateAll()` сохраняет pool для перестройки камеры; окончательная очистка использует `Clear()`, отсоединяет sprite holders и освобождает pool.

Поиск пути спрашивает gag callback о предметах из снимка клетки и пропускает предмет, который предыдущий callback уничтожил или переместил из неё. После последнего callback решает текущее состояние клетки: новое сплошное препятствие её блокирует, а gag-предмет, о котором callback не спрашивали, приводит к ошибке. Ошибкой завершается и поиск, во время которого callback выгрузил карту. Сразу уничтожить предмет или выгрузить карту может только callback в Mapper; на клиенте удаления, запрошенные скриптом, ждут конца скриптового вызова. Побочные эффекты callback не откатываются.

При выгрузке удаляются все render targets карты, которыми владеет manager; ошибка конструктора также освобождает уже созданные targets. Очередь рисования сбрасывается до очистки, а совпадающие заимствования indoor mask в cached effects очищаются до удаления текстуры; см. [владение render targets](../rendering/#render-targets-и-клиентский-мост). После вытеснения sprite cache удаляются пустые atlas pages и их targets, но live allocations сохраняются. Model mesh/animation definitions остаются отдельным кэшем по resource identity, а не владельцами старых карт.

`CritterView::OnDestroySelf()` очищает attachment IDs и инвентарь этой копии, не уничтожая пассажиров и преемника с тем же ID. Этот путь используется при удалении с карты и вне карты; `ClientCritterDestroyClearsAttachmentsBeforeDelayedFinalRelease` проверяет отложенное освобождение и регистрацию преемника.

`Test_ClientEntityLifetime.cpp` проверяет удерживаемые handles, отложенных владельцев предметов, ошибку конструктора и пустые/занятые atlas pages. Предел удерживаемой памяти проверяется только при доступных debug/profiling allocator statistics. Private bytes и working set процесса включают также allocator, managed runtime и renderer/driver caches: оставшийся high-water mark сам по себе не доказывает, что карта загружена; headless target counts не являются приёмкой памяти на физическом GPU.

#### Покинутая карта

При положительном `View.DepartedMapRetainMs` смена карты (`Net_OnLoadMap`) не уничтожает покидаемую карту, а сохраняет её как покинутую, чтобы скриптовый переход мог показать её живой. Сначала срабатывает `OnMapUnload`, и для него эта карта ещё текущая. Затем `ClientEngine::DepartMap()` замораживает её камеру: автоматическая и ручная прокрутка останавливаются, целью масштаба становится текущий масштаб, а `MapView::MarkDeparted()` подавляет для неё `OnScreenScroll`. Выбранный персонаж на этой карте начинает обычное затухание `HexView::Finish()`, а `_chosen` сбрасывается, поэтому `AddCritter` следующей карты регистрирует преемника с тем же ID сущности. Покинутая карта сохраняет свои сущности: они продолжают двигаться по полученным путям и проигрывать анимации. Новых сетевых обновлений карта не получает и сама их не отправляет: ход, завершившийся на ней, в том числе ход покинутой копии выбранного персонажа, серверу не сообщается, потому что сервер уже увёл это существо.

`MainLoop()` обрабатывает покинутую карту после текущей. Когда покинутая карта заканчивается, решает движок, а не скрипт. Она заканчивается, когда после `PlaceToGameComplete` истекает `View.DepartedMapRetainMs`, при следующей смене карты, при отключении и при завершении работы. Скрипты читают её через `Game.HasDepartedMap` и `Game.DepartedMap`, отличают её и её существ от текущих через `Map.IsDeparted()` и `Critter.IsOnDepartedMap()` и могут завершить раньше через `Game.ReleaseDepartedMap()`. Освобождение лишь переносит срок на текущий кадр. Само уничтожение происходит в начале следующей обработки покинутой карты, вне скриптового вызова, поэтому обработчик, вызванный сущностями этой карты, никогда не увидит её уничтоженной. Представления существ на карте заимствуют кадры из `CritterFramesCache`, поэтому `CleanupSpriteCache()` чистит этот кэш, только когда нет ни текущей, ни покинутой карты. При значении по умолчанию `0` смена карты, как и прежде, сразу уничтожает карту. `ClientKeepsTheDepartedMapLivingUntilItsRetainTimeEnds` проверяет сохранение карты, затухание выбранного персонажа, освобождение по таймеру и из скрипта, замену следующим уходом, отключение и выключенную настройку; `ClientDoesNotReportAWalkEndingOnTheDepartedMap` проверяет ход, завершившийся на ней после перехода на глобальную или другую карту.

#### Бюджет прибытия на карту

Смена карты создаёт новый `MapView` внутри `Net_OnLoadMap`, но `MapView::StartStaticDataLoading()` там лишь читает запечённый файл карты. Затем `ClientEngine::ContinueMapArrival()` создаёт статические предметы через `MapView::ContinueStaticDataLoading()`: он останавливается по сроку, создав хотя бы один предмет, и завершается нумерацией крыш и `RebuildMapNow()`. Игровые сообщения после смены карты ждут во входном буфере соединения, пока карта не получит все статические предметы. Только после этого следуют `OnMapLoad` и запись журнала `Start load map`. До `PlaceToGameComplete` остальные сообщения прибытия разбираются с тем же сроком на кадр, заданным через `ClientConnection::SetInboundDeadline()`, а следующие кадры продолжают прибытие перед `ClientConnection::Process()`. Приём и отправка продолжаются. После рукопожатия пинги и ответы на них проходят перед отложенными сообщениями даже по истечении бюджета кадра. Клиент проверяет только полные сообщения и сохраняет порядок остальных. Если главный цикл остановился и не обслуживает соединение, тайм-аут по-прежнему возможен. Пользовательские сущности локации и карты читаются вместе с сообщением о смене карты, до её статических предметов.

`View.MapArrivalFrameBudgetMs` задаёт наименьший срок в миллисекундах на кадр. Если кадр медленнее, прибытие получает столько, сколько занял остаток предыдущего кадра, поэтому при низкой частоте кадров прибытие занимает не больше примерно половины каждого кадра и не растягивается. При положительном значении прибытие, которое длится дольше кадра, распределяется на несколько кадров, поэтому покинутая карта, интерфейс и скриптовые переходы продолжают анимироваться, а не замирают на всю загрузку. Скрипты видят `Game.CurMap` как прибывающую карту начиная с `OnPreLoadMap`, без выбранного персонажа и лишь с частью статических предметов до `OnMapLoad`. При значении по умолчанию `0` всё прибытие, как и прежде, происходит в кадре, получившем его. Вариант `ClientKeepsTheDepartedMapLivingUntilItsRetainTimeEnds` с удержанием переходит на карту с положительным бюджетом и проверяет, что прибывшая карта содержит свой статический предмет.

Клиентский resource path начинается с `FileSystem` из `GetClientResources()` и организован runtime managers:

- `ResourceManager` владеет фабриками спрайтов, выбором по расширению, кешами шаблонов/ошибок, инвалидацией и default sprites. `CritterFramesCache` кеширует разрешённые проектом направленные последовательности; изменяемыми моделями превью владеет Mapper. Пути аудиоресурсов обрабатывает `AudioManager`, игровые имена звуков — скрипты проекта.
- `SpriteManager` владеет атласами, обновлением живых спрайтов, примитивами, порядком отрисовки, scissor stack, размерами окна/экрана и отрисовкой render target.
- `DefaultSpriteFactory` загружает atlas sprites и sprite sheets из стандартных image/animation resources, включая optional per-frame silhouette mesh от `ImageBaker`. Resource decoder также заполняет payload `Sprite` общей записи `AnimationInfo`: frame count, duration, directions и разрешённые per-frame bounds. Этот payload доступен и в сборках без 3D. При startup `EngineMetadata` читает соответствующие компактные indexes version 1 `SpriteInfo/<PackName>.foinfo`, поэтому общие queries sprite metadata не декодируют pixel payloads. Source-backed sprite использует свой mesh для обычной full-image draw; явный empty mesh пропускает draw, а missing/quad mesh сохраняет four-vertex path runtime-generated atlas sprites.
- При `FO_ENABLE_3D` `ModelSpriteFactory` превращает model resources в atlas-backed sprites. Он получает из `EngineMetadata` уже разобранные aggregate version 2, view и per-animation bounds из `ModelAnimationInfo.foinfo`; client model layer не открывает и не разбирает companion повторно, authored `.fo3d` `DrawSize` и `ViewSize` отсутствуют. Envelopes включённых body/movement animations проецируются через активный model transform для каждого facing direction, чтобы получить grid-aligned logical scratch frame, достаточный для тела и projected shadow. Отдельный view envelope — box [клипа покоя](../../how-to/content/model-animation.md#поза-покоя) — задаёт начальный body `ViewRect`, а aggregate `ModelBounds` задаёт horizontal-lighting frame. Layout math без live GPU использует `AppRender::MIN_ATLAS_SIZE / FRAME_SCALE` как portable logical limit (`MODEL_SPRITE_MAX_LOGICAL_FRAME_DIMENSION`), а не принимает atlas limit bake host за возможности игрового устройства. В runtime scratch texture ограничивается по обеим сторонам `Model.MaxSpriteTextureSize` и atlas текущей машины; logical frame равен этому texture size, делённому на `FRAME_SCALE`. Pose или lighting envelope сверх limit рисуется с crop, в том числе когда authored scale и GUI preview `SetScale` вместе увеличивают допустимую модель. Invalid или non-finite bounds по-прежнему вызывают assert с шестью координатами и именем файла модели. Bounds runtime layers и child models расширяют и rectangle view/name, и aggregate horizontal-lighting frame; envelope сбрасывается при изменении mesh composition, а в остальных случаях только растёт. Names, coarse picking, transparent eggs, flying text и attachments остаются в автоматически выведенных bounds без authored sizes. Смена body/movement animation может обновить scratch frame, но обязана сохранить накопленный configuration view envelope, а не вернуться к view покоя root model; иначе turn animation временно сдвинет name и anchor flying text у экипированного персонажа.

  Модель рендерится в переиспользуемый scratch target для automatic frame с масштабом 1x, 2x или 4x в зависимости от качества персонажа. Per-animation prediction объединяется с baked AABB выбранных geometry links; для sizing runtime проецирует corners envelopes вместо skinning combined-mesh vertices. Если live particle bounds требуют больший scratch frame, factory перед expansion/rerender объединяет current и required placements как знаковые root-relative intervals. Это поглощает чередование соседних округлённых pivots и допускает tight frame, целиком лежащий по одну сторону от model root; bounded retry loop всё равно завершается ошибкой, а не принимает действительно unbounded или clipped frame. Offset cropped sprite сохраняет фиксированный model root, hit-test coordinates и стабильный horizontal lighting gradient. Настройка scratch frame не резервирует atlas space: allocation выполняется только после определения final crop. Изменённое placement готовится локально, рендерится и публикуется только после успешного atlas copy; failure запрашивает немедленный redraw и сохраняет прежнюю allocation. Atlas slot только расширяется, пока identity active animation/mesh/shadow envelope неизменна, а затем может однократно уменьшиться после завершения transition или изменения mesh composition. Emitting particle на model attachment добавляет обязательные bake-time bounds, преобразованные через текущий attachment, без per-frame live-AABB walk. При изменении frame уже emitted atlas-space particles rebased, поэтому expansion их не сдвигает; particles принудительно включают full-frame crop. Full-frame cropping не замораживает pivot: expansion по-прежнему выводит позицию model origin из полного geometry/particle envelope, а изменение только pivot запускает ещё одну sizing pose, чтобы дополнительное пространство появилось со стороны эффекта, а не накапливалось справа и снизу. Non-default model effect также отключает tight crop; effects, смещающие vertices за обычную skinned geometry, требуют отдельного conservative rendering contract, потому что bounds schema version 2 не кодирует shader displacement.
- `ParticleSpriteFactory` выполняет аналогичную работу для particle resources.
- `EffectManager` загружает default/minimal effects, разрешает выбранные скриптом effects и обновляет per-frame effect buffers.
- `FontManager` загружает fonts и форматирует или рисует текст, включая inline color tags.
- `RenderTargetManager` создаёт, изменяет размер, pushes, pops, читает, очищает, сохраняет и удаляет offscreen render targets.

Для 3D views персонажа idle refresh проигрывает идентификаторы, начальную позицию и флаги, выбранные `OnCritterAnimationPlaybackInit`. Выбор с `CritterAnimationFlags::Freeze` удерживает позу в точке `normalizedPosition` вместо проигрывания, поэтому встраиваемый проект выражает позы покоя собственных состояний существа, например последний кадр анимации смерти, через этот выбор.

Эти managers работают с renderer, но не зависят от его реализации. Они обращаются через abstractions `IAppRender` / `Renderer`, поэтому одна клиентская логика работает с OpenGL, Direct3D, Vulkan, SDL GPU или null renderer в зависимости от platform/build configuration.

`ParticleManager` и `ParticleSystem` - backend-neutral dispatch facades для sprites и model attachments. `ParticleRuntime.cpp` служит composition point: создаёт включённые реализации `ParticleRuntimeBackend`, а manager выбирает одну по extension ресурса. Каждая живая particle владеет ровно одним `ParticleRuntimeSystem`; общие timing, scale и render scheduling остаются в `ParticleSystem`, а simulation и backend-specific rendering являются virtual runtime operations.

Model attachments не владеют `ParticleSprite`, поэтому их simulation явно продвигается `ModelInstance::ProcessAnimation` после вычисления pose полной parent/child hierarchy. Этот порядок обязателен для effects на child joints: предыдущая pose child заставляет automatic frame sizing следовать за stale effect box и не сходиться. Particle получает logical frame delta модели; sizing с нулевой delta обновляет placement без второго продвижения emission. Prewarming откладывает reset model clock до следующего реального advance animation, не позволяя времени ожидания вне экрана превратиться в одно большое первое update, разрушающее распределение warmed particle age.

Resource invalidation следует той же neutral boundary: `ResourceManager -> ParticleSpriteFactory -> ParticleManager` уведомляет каждый backend через `ParticleRuntimeBackend::InvalidateResource()`, поскольку изменённый файл может быть dependency, а не root asset backend. SPARK удаляет matching parsed graph для изменённого `.spk` и очищает graph cache при изменении texture или render-effect dependency, поэтому следующая particle creation повторно загружает graph и dependency. Failed loads не кешируются. Backends без parsed-asset cache реализуют invalidation как no-op.

`VisualParticles.h` / `.cpp` не содержат names particle backends и feature guards. Concrete types и capabilities находятся в extension files. SPARK editor выполняет checked typed access только после перехода neutral boundary `GetRuntimeSystem()`, поэтому новый runtime не добавляет branch, enum value или vendor type в common facade.

Particle backends являются независимыми build features: `FO_SPARK_PARTICLES` и `FO_EFFEKSEER_PARTICLES` по умолчанию `OFF`. Встраиваемый проект может включить один или оба; particle sprite factory объявляет только extensions включённых backends, а отключённый backend не компилирует и не линкует upstream runtime.

Sources SPARK `.spark` запекаются в binaries `.spk`. `SparkParticleRuntimeBackend` принимает только `.spk` и загружает его через binary path `loadFromBuffer` SPARK; XML не попадает в runtime. Binary path должен быть behaviorally equivalent stream loader: truncated или oversized payloads, неизвестные object types, несовпадающие descriptor signatures, нулевые или out-of-range object references и ссылки на несовместимый object class инвалидируют graph. Регистрация custom FOnline SPARK objects общая для baker, editor и client через thread-safe path `EnsureSparkParticleObjectsRegistered()`. `SparkQuadRenderer::Setup()` разрешает effect и texture до возврата particle; missing render dependencies дают обычную load failure вместо позднего исключения при первой draw. Новый renderer в SPARK editor привязывается к owning runtime до инициализации preview graph; пока effect или texture не назначены, он ничего не рисует, позволяя завершить настройку без dereference incomplete backend state.

Baked raw `.efk` resources выбирают `EffekseerParticleRuntimeBackend` за тем же facade. Клиент никогда не загружает XML `.efkproj` и не запускает build-time compiler, включая Web: host pipeline обязан запечь `.efk` до packaging. Каждый `ClientEngine` или Mapper владеет Effekseer core manager; каждый `Create` разбирает новый effect, а общий particle sprite factory отдельно кеширует успешно загруженные atlas textures. Effekseer продвигает hierarchy, emission и lifetime state; custom renderer callbacks копируют evaluated render snapshot в FOnline-owned packets. Effekseer graphics backend не участвует. Начальный capability gate поддерживает только CPU Sprite/Ring и отклоняет unsupported renderer или material families до возврата particle system. Dynamic callback checks fail closed при non-finite evaluated data, invalid UV ranges или несовпадении atlas filter и удаляют уже созданный handle. Simulation update отделён от draw, поэтому lifetime effect не останавливается, когда direct-scene sprite вне rendered viewport; stopped handles продвигаются через deferred removal queues Effekseer до освобождения wrapper.

Исключение - явный direct-scene prewarm request: он остаётся pending до первого `DrawInScene`, предоставляющего текущий transform, а scheduled updates в это время приостановлены. Effekseer prewarm продвигает ровно одну секунду, затем синхронизирует update clock до возобновления обычной simulation, чтобы offscreen wait не учитывался дважды.

Sprite mesh geometry не зависит от pixel-exact hit mask. `FillAtlas` по-прежнему выводит hit testing напрямую из source alpha и `Render.SpriteHitAlphaThreshold`; contour simplification или dilation меняют только triangles, отправляемые на draw. Cropped regions, repeated patterns, fonts, render-target blits и padded custom-effect/contour draws намеренно создают quads, потому что их sampling rectangle не является silhouette исходного sprite.

### Шрифты и inline color tags

Полный authoring и runtime contract принадлежит [форматам шрифтов и компоновке текста](../../how-to/content/font-format.md); точные fields, enum values, limits и validation records приведены в [сгенерированном справочнике](../../reference/font-format/index.md). Здесь `FontManager` только помещён в общий жизненный цикл клиента.

`FontManager::FormatText()` удаляет tags `@color:0xBBGGRR@` / `@color:0xAABBGGRR@` и при draw formatting записывает разобранный `ucolor` в per-glyph color buffer formatted text. Reset tag `@color@` восстанавливает предыдущий inline color либо base draw color, если inline color не активен. `FontFlag::NoColorize` также удаляет tags, но продолжает рисовать caller-provided base color.

Client и Mapper привязывают шрифт движка по умолчанию `Fonts/FOnline-Regular.ttf` (размер 10 пикселей, пакет Embedded) к `FontType::Default` в своих конструкторах, а updater привязывает его тоже, поэтому голый исполняемый файл рисует текст до запуска любого скрипта; скрипт, привязывающий слот, заменяет его. Все metrics, включая advances, offsets, line height и space width, округляются до integers привязанного размера в пикселях. Runtime text pipeline (`Game.GetTextInfo(...)`, `Game.GetTextLines(...)`, `Game.DrawText(...)`) всегда работает в обычных integer pixel coordinates: font ведёт себя одинаково при любом размере в пикселях, без fractional glyph positions. Привязывайте слот в размере, который нужен тексту; масштаба при bind нет.

`Game.BindFont(font, faces, pixelSize, options, preloadRanges)` привязывает слот к TrueType-лицам, которые `FontRasterizer` (FreeType) растеризует при первом использовании в один лист глифов на font; повторная привязка пересобирает font и освобождает старый лист, а кэшированный текст вызывающий перекомпоновывает сам. Контракт fallback, метрик и пределов принадлежит [руководству по шрифтам](../../how-to/content/font-format.md#truetype-шрифты).

## Ввод и hooks для скриптов

`ClientEngine::ProcessInputEvent()` принимает frontend values `InputEvent` и поднимает высокоуровневые script events:

- `OnMouseDown`, `OnMouseUp`, `OnMouseMove`;
- `OnTouchDown`, `OnTouchMove`, `OnTouchUp` для raw per-finger touch streams и `OnTouchTap`, `OnTouchDoubleTap`, `OnTouchScroll`, `OnTouchZoom` для aggregated gestures;
- `OnKeyDown`, `OnKeyUp`, `OnInputLost`;
- `OnScreenScroll` и `OnScreenSizeChanged`;
- события стадий map render `OnRenderMap_BeforeTiles`, `OnRenderMap_AfterSprites`, `OnRenderMap_AfterFlushMap`.

Input semantics задаются в `Source/Frontend/Application.h`; game-specific UI behavior должно оставаться в скриптах и GUI resources встраиваемого проекта.

**Typed text фильтруется здесь, а не во frontend-слое.** `ProcessInputEvent()` удаляет C0 control characters и `DEL` из `KeyDown.Text` до `OnKeyDown` и отбрасывает event `KeyCode::Text`, payload которого состоял только из control characters. Windows передаёт Alt+numpad как обычное OS text-input event, поэтому codes ниже `0x20` приходят как bare control characters, которые иначе появились бы в chat или text fields мусорными glyphs. Фильтрация по character, а не modifier Alt, сохраняет AltGr, обычный ввод и printable Alt codes (`Alt+0169`). Byte-wise filtering безопасен для UTF-8, поскольку каждый byte multibyte sequence не меньше `0x80`.

`ProcessInputEvent()` является правильным местом, поскольку через него проходят все input sources: SDL events из `ProcessInputEvents()`, scripted calls `Game.Simulate*` и automation bridge встраиваемого проекта. Filter во frontend/SDL-слое покрыл бы только OS path и был бы невидим simulated-input tests.

Клиентские скрипты могут синтезировать локальный ввод через тот же runtime path для automation и embedded-client probes. `Game.SimulateMouseMove(pos)`, `Game.SimulateMouseDown(pos, button)` и `Game.SimulateMouseUp(pos, button)` сохраняют held-button state на протяжении raw mouse gesture, включая позиции вне render window; `Game.SimulateMouseClick(pos, button)` отправляет полный mouse click или wheel event. `Game.SimulateTouchDown(fingerId, pos)`, `Game.SimulateTouchMove(fingerId, pos, offsetPos)` и `Game.SimulateTouchUp(fingerId, pos)` отправляют raw touch streams, `Game.SimulateTouchTap(pos)` - completed tap event, `Game.SimulateTouchScroll(pos, offsetPos)` - агрегированный жест прокрутки со знаковым смещением в пикселях, `Game.SimulateKeyPress(key, text)` - одну pair key down/up, а `Game.SimulateKeyboardPress(key1, key2, key1Text, key2Text)` остаётся доступным для two-key sequences. Тем же путём синтезируются два сетевых уведомления: `Game.SimulateDisconnect()` доставляет уведомление `OnDisconnected`, которым заканчивается настоящий разрыв связи, а `Game.SimulateInfoMessage(infoMessage, extraText)` доставляет `OnInfoMessage`. Само соединение оба оставляют нетронутым — проба, проверяющая реакцию на потерянную сессию, не должна обрывать сессию, через которую об этом сообщает. `Game.SimulateLinkDelay(delayMs, jitterMs)` действует на само соединение: до следующего вызова сообщения обоих направлений приходят медленнее. См. [эмуляцию сетевой задержки](../../troubleshooting/debugging.md#эмуляция-сетевой-задержки).

Для локального prediction движения персонажа `ClientEngine::CritterMoveTo()` синхронизирует активный `MovingContext` с текущим client frame до начала нового движения или отправки stop request. Затем он нормализует локальную pair hex/offset до следующего request, поэтому быстрый start/stop input не сообщает серверу stale на один frame или чрезмерный offset.

### Движение при удержании направления

`Critter.MoveToDir(dir, speed)` удерживает направление до `StopMove()`, `MoveToHex()` или выгрузки карты. Намерением владеет клиент; `PathFinding::TraceDirection()` строит планы с блокировкой карты и размером тела существа.

Пока клиент ждёт решения сервера, вызывайте `Critter.HoldDirectMove()` до обработки карты в каждом кадре, в котором нужно придержать локальное движение по направлению. План сохраняется, команда остановки не отправляется. Повторный вызов в том же кадре ничего не меняет. Когда вызовы прекращаются, тот же план наверстывает пропущенное время с коэффициентом `ClientMovement.CatchUpRate`. Остановка или замена плана сбрасывает накопленное время. Метод не влияет на движение к указанной точке и на движение, которое назначила сама игра. Путь, на который сервер исправил направление, придерживается так же, как собственный план направления.

`Critter.ReleaseDirectMove()` отпускает удерживаемое направление. Движение, начатое ради него, заканчивается сразу, и сервер об этом узнаёт. Приказ идти к точке и движение, которое с тех пор назначил сервер, продолжаются. Метод нужен там, где скрипт забирает клавиши у игрока: `StopMove()` оборвал бы и движение, не связанное с направлением игрока. Если игрок начинает вести другое существо, прежнее отпускается само.

Остановка отправляет `SendStopCritterMove` и после завершения локального проигрывания, если намерение прямого управления ещё активно: сервер всё ещё может удерживать lease.

- **Длинный план с lease.** `PathFinding::TraceDirection()` строит `ClientMovement.DirectMoveTraceSteps` шагов вдоль луча ввода; `ClientMovement.DirectMoveSlide` разрешает скольжение вдоль препятствий, см. [трассировку направления](../maps-and-movement.md#трассировка-направления). Собственное существо проходит весь план. Сервер и наблюдатели получают номер плана и подтверждённую границу в проецируемом расстоянии пути: `ClientMovement.DirectMoveLeaseSteps` шагов впереди подтверждённого удержания. Когда впереди остаётся не больше `ClientMovement.DirectMoveLeaseRenewSteps`, `ProcessDirectMove()` продлевает lease через `SendCritterMoveLease`. При остановке входящего потока сервер и наблюдатели останавливаются на этой границе. Расстояние границы не меняется при коррекции скорости; обычная задержка линии оставляет сервер позади игрока на время одного прохода uplink. Два плана одного приказа начинаются в разных местах первого гекса, поэтому lease до самого конца плана отправляется на гекс дальше него.
- **Продолжение до конца плана.** При остатке не больше `ClientMovement.DirectMoveExtendAheadSteps` полностью протрассированный план продлевается из текущего положения с проекцией на исходную линию и текущей скоростью, включая серверную коррекцию.
- **Ограничение частоты поворотов.** Поворот от `ClientMovement.DirectMoveRetargetImmediateAngle`, изменение скорости, начало и остановка применяются сразу. Меньший поворот, включая клавиатурные 45° при стандартном пороге 60°, применяется не чаще `ClientMovement.DirectMoveRetargetMinMs`; побеждает последнее направление.
- **Исправленный сервером путь становится планом направления.** Он проигрывается до конца без продлений, поворот или отпускание сразу его сменяет, а после него удержание возобновляется. Движение, которое назначила сама игра, проигрывается до конца, пока направление не меняется. Поворот или смена темпа сразу его сменяет. Заблокированное направление повторяется с интервалом перепланирования, без проверки на каждом кадре.

Наблюдатели сопоставляют `CritterMoveLease` с серверной ревизией движения и сдвигают границу на пропущенное при присоединении расстояние с учётом текущей скорости. Продление называет и прогресс существа, поэтому копия, ждавшая у прежней границы, навёрстывает своё отставание, на каком бы из двух каналов продление ни задержалось. `MovingContext::SetLeaseTime` приостанавливает часы на границе; продление возобновляет их оттуда. `CritterHexView` показывает ожидание стоя. См. [трассы направления](../maps-and-movement.md#трассировка-направления) и [трассировку движения](../authority-and-networking/index.md#трассировка-синхронизации-движения).

### Догоняющее воспроизведение запоздавших планов

`SendCritterMove`, `SendStopCritterMove`, `SendCritterMoveLease`, `CritterMove`, `CritterMoveLease` и `Ping` несут метку часов отправителя. `LinkDelayEstimator` каждого соединения измеряет превышение медианного смещения «получено минус отправлено» за `Network.LinkDelayWindowMs`; общие часы не нужны. Несколько обычных выборок переживают паузу. Клиент может записать любую метку, поэтому сервер засчитывает не больше опоздания, чем объясняет недавняя тишина соединения. Выборки с опозданием от `Network.LinkDelayLateMs` исключаются из обычных, поэтому пачка задержанных сообщений не скрывает себя. Непрерывное опоздание в течение `Network.LinkDelayRebaseMs` меняет обычное время доставки независимо от ограниченной очереди выборок. Медиана вместо минимального времени не позволяет обычному jitter увести сервер вперёд и за запоздавшую остановку.

Планы догоняются от этого минимума до `Movement.LateCatchUpMaxMs`, а продлению сервер засчитывает всё время, которое план прождал на границе, даже самое короткое. Сервер ставит это время на часы плана и проходит недостающие шаги; наблюдатели проигрывают до `ClientMovement.CatchUpSmoothMaxMs` со скоростью `ClientMovement.CatchUpRate`, пропуская избыток. Серверное опережение наблюдатель проигрывает оттуда, где копия нарисована, за вычетом шагов, которые присоединённая копия уже прошла; вновь видимая копия ставится на текущий прогресс, если не стоит в начале плана.

Копия проходит свой путь за серверное время, где бы в первом гексе она ни стояла. Собственное время получает только копия, присоединившаяся дальше по пути или ещё сильно отстающая: её путь заметно короче или длиннее. Если новый план приходит, пока копия догоняет, оставшееся отставание прибавляется к новому.

Собственный ввод выбранного существа не догоняется. Когда сервер возвращает или исправляет приказ самого игрока, существо сразу ставится на прогресс плана.

### Присоединение к уже начатому плану

`FindPathPrefixSteps` / `DropPathPrefix` присоединяют полученный план у текущего гекса копии в пределах `Movement.PlanJoinMaxSteps`, избегая движения назад. Сервер сначала доводит предыдущий план до момента, когда был отдан приказ, и присоединяет только там, где существо к этому моменту уже было. Ноль отключает присоединение.

## Тесты клиентской проверки

При изменении client runtime используйте минимальный подходящий scope тестов:

- `Source/Tests/Test_ClientEngine.cpp` - native-построение клиента, регистрация сущностей и ресурсы rendering с обоими скриптовыми бэкендами.
- `Source/Tests/Test_AngelScriptClientEngine.cpp` - инициализация AngelScript, loop callbacks и клиентские привязки.
- `Source/Tests/Test_ManagedScriptRuntime.cpp` - загрузка настоящей managed-сборки клиента и инициализация модуля.
- `Source/Tests/Test_NativeScripting.cpp` - загрузка нативной скриптовой библиотеки и её вызовы в сборках с `FO_NATIVE_SCRIPTING`.
- `Source/Tests/Test_ClientServerIntegration.cpp` - native-проверки транспорта, повреждённых пакетов и соединений.
- `Source/Tests/Test_AngelScriptClientServerIntegration.cpp` - рукопожатие, вход, совместные карты и события соединения через AngelScript.
- `Source/Tests/Test_ClientDataValidation.cpp` - проверка inbound remote-call payload для UTF-8, enums, floats, hashed strings, bools, truncation и ref-type payloads.
- `Source/Tests/Test_ClientRuntimeApi.cpp` - проверка ABI, exports и results client runtime для host/runtime split из [Client Updater](client-updater.md).

Точные имена test targets генерируются CMake/BuildTools-конфигурацией встраиваемого проекта; не фиксируйте имена targets одного проекта в документации движка.

## Checklist изменений

При изменении client runtime code проверьте:

- startup/shutdown `ClientEngine` не оставляет stale registered entities или render targets.
- Новые network messages описаны в [сети и авторитетности](../authority-and-networking/) и привязаны через `ClientConnection::AddMessageHandler()`.
- Новое synced state имеет ясную границу владения между Common entities/properties и client-only view state.
- Изменения map presentation не дублируют правила координат и поиска пути из [карт, движения и геометрии](../maps-and-movement.md).
- Изменения ресурсов указывают, какой owner затронут: `ResourceManager`, `SpriteManager`, конкретный sprite factory, `EffectManager` или `RenderTargetManager`.
- Platform-specific последствия rendering/input отражены в [Frontend и рендеринг](../rendering/), [сборке, упаковке и отладке в браузере](../../how-to/platforms/web-debugging.md) или [сборке, упаковке и отладке на Android](../../how-to/platforms/android-debugging.md).
