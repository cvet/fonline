---
layout: default
title: Формат моделей и 3D-композиция
document_id: model-format-guide
locale: ru
permalink: /Docs/ru/how-to/content/model-format.html
---
<!-- docs-translation: {"document_id":"model-format-guide","locale":"ru","source_path":"Docs/en/how-to/content/model-format.md","source_sha256":"0fb60c6bc1e1c88c641dfa61fbf3897a435a1b8f536e435bfddeb761b4dd8d44"} -->
# Формат моделей и 3D-композиция

FOnline использует описания моделей `.fo3d`, чтобы собрать на клиенте запечённые 3D-меши, преобразованные исходные анимации, выбираемую слоями экипировку, дочерние модели, частицы, переопределения материалов и объёмы отсечения.

Это руководство описывает авторинг и runtime-модель. Точный контракт текущей ревизии приведён в сгенерированных справочниках [токенов](../../reference/model-format/tokens.md), [ресурсов и лимитов](../../reference/model-format/assets.md), [правил валидации](../../reference/model-format/validation.md) и в [канонической JSON-модели](../../../generated/model-format.json).

## Область и авторитетные источники

Контрактом владеют:

- `Source/Tools/ModelMeshBaker.cpp` и `Source/Common/ModelMeshData.*` для импорта и проверки мешей `.fbx` / `.obj`, а также mesh-only payload `LFMODMSH`;
- `Source/Tools/ModelSourceLoader.*`, `Source/Tools/ModelAnimationConverter.*` и `Source/Common/ModelAnimationData.*` для извлечения исходного скелета и клипов, анализа совместимости, преобразования Ozz и нативного rig payload;
- `Source/Tools/ModelInfoBaker.cpp` для разбора `.fo3d`, раскрытия include, проверки зависимостей и исходников, сериализации model info, создания runtime rig и метаданных анимации;
- `Source/Client/ModelManager.*`, `ModelHierarchy.*`, `ModelInformation.*`, `ModelInstance.*` и `ModelAnimation.*` для строгой runtime-загрузки, общих неизменяемых данных, композиции и позы экземпляра, контроллеров анимации и рисования;
- `Source/Frontend/Rendering.h` и сгенерированный CMake-интерфейс проекта для compile-time лимитов моделей;
- тесты baker, mesh data, source loader, animation data/converter/runtime, совместимости скелета, Ozz и client engine как исполняемые примеры грамматики, форматов, преобразования, загрузки и ошибок.

Это переиспользуемая документация движка. Встраивающий проект владеет конкретными именами моделей, значениями слоёв, enum анимаций, художественными правилами, экипировкой, игровыми таймингами и сценами визуальной проверки.

Полная машинная модель генерируется из `BuildTools/ModelFormatInterface.json`. Генератор напрямую сравнивает документированный набор токенов с `ModelDescriptionParser::ParseToken`; расхождение парсера и документации останавливает проверку.

## Обзор конвейера

Конвейер моделей состоит из двух упорядоченных baker и общих модулей загрузки и преобразования:

1. `ModelMeshBaker` с порядком `4` импортирует `.fbx` и `.obj` и записывает версионированный mesh-only ресурс `LFMODMSH` по тому же пути и с тем же расширением. Клипы и изменяемая поза в этот payload не входят.
2. `ModelInfoBaker` с порядком `6` разбирает конкретные `.fo3d`, проверяет ссылки и свежесть исходников, загружает выбранные скелеты и клипы через `ModelSourceAssetCache`, преобразует канонический runtime rig и записывает `LFMODINF` с обязательным payload `LFOZZRIG` по пути `.fo3d`. Он также создаёт `ModelAnimationInfo.foinfo` для общих длительностей и границ.

Клиент не разбирает авторский текст, FBX или OBJ. `ModelManager` загружает общие иерархии мешей, `ModelInformation` строго читает неизменяемое описание и rig, а каждый `ModelInstance` владеет изменяемыми контроллерами, матрицами позы, дочерними объектами, частицами и render-композицией. Старые payload без заголовка и частичные fallback для rig отклоняются.

`ModelInstance::GetParent()` возвращает родителя или null; `GetRoot()` — корень или сам объект. Указатели невладеющие, с сохранением const.

Файлы с basename `TEMPLATE_` предназначены только для include. Они влияют на конкретные описания и timestamps запекания, но не создаются как самостоятельные `.fo3d`-ресурсы или секции `ModelAnimationInfo.foinfo`.

## Контракт исходного меша

### Поддерживаемые входы

Текущий `ModelMeshBaker` сканирует только:

- `.fbx` для скелетных и статических мешей, skinning, имён diffuse-текстур материалов, исходных скелетов и анимационных клипов;
- `.obj` для статических моделей, присоединяемых объектов и объёмов отсечения.

Устаревшие `.x` и `.3ds` не являются текущими входами. `ModelMeshBaker` не выберет файл с таким расширением.

### Поведение импорта

Mesh baker и source loader используют закреплённую версию `ufbx`, но имеют разных владельцев. Первый выдаёт иерархию, bind, vertices, indices, skin и materials; второй извлекает проверенные данные skeleton/TRS/clip для преобразования анимации. Встроенные файлы игнорируются, skinning вычисляется, веса очищаются, а отсутствующие normals обрабатываются детерминированно.

Требования к исходникам:

- faces должны быть заранее триангулированы;
- конкретная модель должна содержать хотя бы один drawable mesh;
- имена nodes становятся именами bones, а nodes с геометрией — именами drawable meshes;
- используйте один material на drawable node, если важно детерминированное владение текстурой;
- файловая текстура `DiffuseColor` первого material становится texture slot `0`;
- имена текстур сохраняются без исходной директории и затем разрешаются относительно запечённого меша;
- используется только первый skin deformer;
- число skin clusters должно помещаться в `FO_MODEL_MAX_BONES`;
- у вершины сохраняются только `FO_MODEL_BONES_PER_VERTEX` влияний, после чего веса нормализуются;
- меш без skin получает детерминированную привязку к одной кости;
- имена animation stacks являются clip names для `Anim`, но клипы загружаются из исходника и входят в rig model info, а не в `LFMODMSH`;
- прямые `.fbx`-attachments должны содержать только rest pose; если у присоединённого исходника есть клипы, используйте дочерний `.fo3d` с явными `Anim`;
- внешние animation sources должны содержать только hierarchy и animation. Drawable geometry запрещена, кроме точного файла с временным исключением `AllowAnimationGeometry`.

Source loader отклоняет не-конечные transforms, дубликаты clip names без учёта регистра, неверные durations и key times, превышение лимитов и глубины, а также некорректные отношения skeleton. Animation sources могут добавлять совместимые канонические joints без физического `ModelBone`; физические meshes и cuts остаются в базовой иерархии.

Текущие лимиты по умолчанию:

| Опция проекта | Runtime-константа | По умолчанию |
| --- | --- | ---: |
| `FO_MODEL_LAYERS_COUNT` | `MODEL_LAYERS_COUNT` | `30` |
| `FO_MODEL_MAX_TEXTURES` | `MODEL_MAX_TEXTURES` | `8` |
| `FO_MODEL_MAX_BONES` | `MODEL_MAX_BONES` | `54` |
| `FO_MODEL_BONES_PER_VERTEX` | `MODEL_BONES_PER_VERTEX` | `4` |

Это контракты бинарной формы и shader layout. При переопределении проект обязан использовать одинаковые значения в client binaries, запечённых моделях, `Critter.ModelLayers`, effects и packages.

## Лексический синтаксис

`.fo3d` представляет собой последовательность токенов, разделённых whitespace:

- `#` и `;` начинают комментарий;
- quoted strings и escape syntax отсутствуют;
- paths и names не могут содержать whitespace;
- в одной строке может быть несколько directives;
- directive забирает обязательные arguments, затем разбор продолжается со следующего token;
- неизвестный token или отсутствующий argument является ошибкой запекания;
- integer arguments принимают числа, явные booleans или enum names из metadata resolver;
- float arguments должны быть конечными числами.

Компактная запись допустима:

```text
Layer 1 Value 2 Attach Hat.fbx Link Head RotY 180 Texture 0 Hat.tga
```

Для сопровождения размещайте structural selectors (`Layer`, `Value`, `Root`, `Attach`) перед относящимися к ним modifiers.

## Минимальные описания

Минимальная статическая модель:

```text
Model Props/Crate.obj
```

Скелетная модель с анимациями и attachment, выбранным слоем:

```text
Model Characters/Human.fbx
RotationBone Spine

Anim CritterStateAnim.Unarmed CritterActionAnim.Idle ModelFile Idle
Anim CritterStateAnim.Unarmed CritterActionAnim.Walk ModelFile Walk

Layer 1
Value 1
Attach Items/Hat.fbx Link Head
```

Enum names зависят от metadata встраивающего проекта. Числа в тестах движка доказывают поведение parser, но не являются рекомендуемым словарём проекта.

## Include и шаблоны

`Include` разбирает другой файл inline:

```text
Include TEMPLATE_Humanoid.fo3d mesh Human.fbx scale 0.9
```

После path идут пары name/value. До tokenization каждое буквальное `%name%` в подключаемом тексте заменяется значением:

```text
# TEMPLATE_Humanoid.fo3d
Model %mesh%
Scale* %scale%
```

Правила include:

- path задаётся относительно файла, содержащего `Include`;
- пути `Model`, `Attach` и `CutVolume` в подключённом тексте задаются относительно include-файла;
- внешний файл `Anim` позднее разрешается относительно итогового конкретного `.fo3d`;
- include arguments занимают остаток строки, поэтому следующую directive на той же строке размещать нельзя;
- replacements являются простой заменой текста, а не token-aware операцией;
- включённый текст разделяет parser state с вызывающим файлом;
- рекурсивные include отклоняются;
- самый новый timestamp во всём include graph управляет incremental rebake.

Предпочитайте самодостаточные шаблоны, явно устанавливающие `Root`, `Layer`, `Value` и `Mesh`. Скрытая зависимость от состояния вызывающего файла затрудняет работу людей, ИИ и валидаторов.

## Состояние парсера

Parser отслеживает выбранные `Layer`, `Value`, текущий link для modifiers и текущий selector `Mesh` для `Texture` и `Effect`.

В начале файла текущим link является default root, поэтому top-level transforms и materials применяются к базовой модели даже без `Root`.

`Layer` или `Value` изменяет selector, очищает `Mesh` и переводит текущий link на dummy object. После выбора пары layer/value запишите `Root`, `Attach` или `AttachParticles` до transform, material, disable или cut. Modifiers при активном dummy link разбираются, но отбрасываются.

Directive для возврата `Layer` к начальному `-1` нет. Все default-root declarations должны идти до первого `Layer` либо в более раннем include.

`Root` также очищает `Mesh`. `Attach` и `AttachParticles` создают link и очищают `Mesh`. Размещайте `Mesh` после selector link, к которому он относится.

`Link` сохраняется только для не-default и не-dummy link. На default root он игнорируется. `Link` у layer `Root` сериализуется, но дочернего объекта для присоединения нет; не задавайте его.

## Слои и значения

`Layer` выбирает индекс фиксированного массива:

```text
0 <= layer < FO_MODEL_LAYERS_COUNT
```

`Value` выбирает точное целое, определённое проектом. Ноль означает inactive и не может создать layer entry `Root`, `Attach` или `AttachParticles`.

В runtime `ModelInstance::PlayAnim` копирует или повторно использует массив слоёв, применяет точные overrides `AnimLayerValue`, сбрасывает модель к default root, находит совпавшие пары `Layer`/`Value`, применяет root modifiers и materials, создаёт или сохраняет children и particles, удаляет больше не выбранные элементы и перестраивает combined meshes при изменении композиции.

Layer value — это состояние render-композиции, а не только косметические metadata. Оно может менять transforms, animation speed, geometry, materials, effects, cuts, child models, particles и batching. Семантика каждого layer/value принадлежит документации и тестам проекта.

## Модификаторы корня

Без выбранного layer `Root` выбирает default link базовой модели:

```text
Root
Scale 0.9
RotX 90
```

При выбранной ненулевой паре layer/value он создаёт условный root modifier:

```text
Layer 3
Value 2
Root
DisableMesh Torso
Texture 0 Armor.tga
```

Условные root links могут добавлять transforms и speed multipliers, переопределять textures/effects, отключать layers и meshes, добавлять cuts. Дочернюю модель они не создают.

## Присоединение моделей

`Attach` требует выбранного layer и ненулевого value:

```text
Layer 1
Value 4
Attach Weapons/Rifle.fo3d Link RightHand
```

Путь дочернего объекта задаётся относительно declaring file.

### Присоединение к одной кости

При `Link <bone>` весь child становится дочерним объектом одной проверенной кости:

```text
Attach Hat.fbx Link Head
```

Rotation, translation, scale, speed, materials, disables и cuts этого link применяются внутри child instance.

### Общий скелет

Без `Link` runtime сопоставляет одноимённые кости child и parent:

```text
Attach ArmorTorso.fbx
```

Используйте это только для одежды и частей тела, созданных под один skeleton. Если общих bones нет, runtime creation завершается ошибкой.

### Дочернее описание или прямой меш

Используйте `Attach child.fo3d`, когда child нужны собственные base mesh, layers/attachments, default material/effect policy, cuts, animations или rendering flags. Для простой запечённой иерархии достаточно прямого `.fbx` / `.obj`. Дочерний `.fo3d` запекается самостоятельно; parent проверяет существование descriptor и bone из `Link`.

У direct attachment нет description-level коррекции scale. Maximum-axis extent его static bounds должен оставаться в диапазоне `Baking.ModelAttachmentMinExtent` .. `Baking.ModelAttachmentMaxExtent`; иначе bake завершается ошибкой с измеренным extent и limit. Используйте child `.fo3d`, если composition требует явного scale. Mesh nodes с отрицательным transform determinant раньше отклоняет `ModelMeshBaker`: reset/freeze mirrored geometry к положительному transform до export, не рассчитывая на переворот normals и winding в baker-е.

## Посадка, IK и руление

Описание машины или верхового животного объявляет, где может сидеть живая модель другого криттера и какие конечности
седока она тянет; описание седока объявляет его конечности. Движок рисует обе модели в одном кадре атласа с одной
тенью, поэтому седок перекрывает и перекрывается попиксельно, а не сортируется отдельным спрайтом.

```text
# Vehicle
Seat Seat
SeatIk Seat HandL Grip_L
SeatIk Seat HandR Grip_R
SteerBone Steer Z 30

# Rider body
IkChain HandL L_UpperArm L_Forearm L_Hand
IkChain HandR R_UpperArm R_Forearm R_Hand
```

- `Seat <bone>` объявляет место. Корень модели седока ставится на кость места, поэтому кость несёт ту ориентацию
  корня, которую ждёт седок (исходник Z-up с корнем Y-up компенсирует этот поворот на кости места).
- `SeatIk <seat> <chain> <target>` тянет цепочку седока с этим именем к целевой кости после оценки позы седока.
  Начало конечной кости приходит в цель; плоскость сгиба и сторона локтя берутся из оценённой позы; недосягаемая
  цель вытягивает конечность в её сторону. Седок без такой цепочки сохраняет анимированную конечность.
- `IkChain <name> <start> <mid> <end>` называет конечность из двух костей; кости спускаются от start к mid и к end.
- `SteerBone <bone> <axis> <max-degrees>` поворачивает кость вокруг собственной оси на угол руления модели,
  ограниченный пределом кости. Угол руления следует за курсом, который модели ещё нужно довернуть до направления
  движения: растёт за несколько сотых секунды, пока поворот нарастает, и успокаивается примерно за треть секунды.
  Не больше шести костей руления на модель; кость руления не может быть `RotationBone`.

Клиентские скрипты сажают и снимают седоков вызовами `Critter.MountCritter(rider, seatBone)` и
`Critter.UnmountCritter(rider)`. Посадить можно только криттера, прикреплённого к этому криттеру; посадка снимается
сама, когда кончается прикрепление или любой из двух уходит с карты. Пока седок сидит, его собственный спрайт карты
скрыт, анимация, слои и колбэки анимации работают на посаженной модели, а `Critter.GetBonePos` у обоих криттеров
находит кости в кадре машины. `Critter.IsMounted()` и `Critter.GetSteerAngle()` показывают состояние. Посадка —
только представление: позиции, прикрепление и все правила сервера остаются за системой прикреплений.

## Присоединение частиц

`AttachParticles` выбирается слоем:

```text
Layer 8
Value 1
AttachParticles Particles/Jet.spk Link Backpack
MoveY 0.15
RotY 90
```

Particle path является глобальным путём запечённого ресурса, а не путём относительно `.fo3d`. Ссылайтесь на созданный `.spk` или `.efk`, а не на авторский `.spark` или `.efkproj`. Всегда задавайте корректную bone в `Link`: runtime-создание частиц требует её.

`MoveX/Y/Z` и `RotY` определяют placement частицы. Instance живёт, пока активна точная пара layer/value, и удаляется при изменении композиции. XML, SPARK objects, renderer fields, effects/textures, runtime cache и визуальная проверка принадлежат [формату частиц](particle-format.md). Частицы на bones используют прямой путь 3D-композиции, а не selector atlas/direct-scene у `ParticleSprite`.

Для независимых [эффектов карты](particle-format.md#интеграция) на отображаемой модели
используйте `Critter.GetBoneSpriteMapAnchor`. `Critter.GetBoneMapAnchor` сохраняет
физическую глубину кости, отличную от нарисованной плоскости кэшированной atlas-модели.

## Преобразования и скорость

Поля link: `RotX/Y/Z` в градусах, `MoveX/Y/Z` в координатах модели, `ScaleX/Y/Z` и playback multiplier `Speed`. `Scale` задаёт все три оси.

У каждого поля есть assignment, additive и multiplicative формы:

```text
Scale 0.9
Scale+ 0.1
Scale* 1.5

RotY 90
RotY+ 15
RotY* 0.5
```

Для форм `+` и `*` действует особая инициализация: если поле равно нулю, operand становится его значением; иначе выполняется обычное сложение или умножение. Поэтому template может использовать `Scale* 0.9` или `Speed* 1.2` без предшествующего assignment, а порядок declarations наблюдаем.

В runtime ноль означает identity/no contribution. Ненулевые transforms перемножаются с текущим model transform. Отрицательный итоговый `Speed` запрещён при запекании; ноль означает отсутствие вклада в скорость.

## Меши, текстуры и эффекты

`Mesh` выбирает drawable node:

```text
Mesh Torso
Texture 0 Armor.tga
Effect Effects/Armor.fofx
```

`Mesh All` очищает selector, и следующие material directives применяются ко всем drawable meshes текущей модели link. `Subset` устарел: parser забирает argument и пишет warning, но ничего не выбирает.

### Текстуры

```text
Texture 0 Diffuse.fofrm
```

Слоты находятся в `[0, FO_MODEL_MAX_TEXTURES)`. `Mesh` выбирает отрисовываемые меши,
пути разрешаются относительно файла меша. Безусловный `Texture` слота 0 заменяет
импортированную diffuse-текстуру, чей исходник может быть поглощён рецептом.
Baker проверяет действующие умолчания; runtime загружает их для включённых мешей
после переопределений и привязки вложенных моделей.

Текстура требует опубликованный выход SpriteInfo с одним направлением и одним
кадром. FOFRM `Size` позволяет запечь уменьшенный вариант большого источника,
поставляя только корневой выход. Направление выбирается явно через FOFRM `InputDir`.
Обрезанный sprite mesh восстанавливает полный логический холст до загрузки,
сохраняя UV изображения. `TextureAnimation` не поддерживается и вызывает ошибку
неизвестной директивы; многокадровые ресурсы текстур отвергаются при выпечке и в runtime.

Во вложенной модели `Parent` или `Parent_<mesh>` наследует текущую статическую
текстуру родителя в том же слоте. При нескольких мешах родителя задавайте суффикс
имени меша. В корне `Parent` запрещён.

Пересоберите согласованные бинарники и принудительно перепеките описания моделей
и метаданные для LFMODINF schema 5/runtime 0.0.76: переопределения больше не хранят
флаг анимации. Прежние описания отвергаются; остальные схемы моделей и изображений прежние.

### Качество персонажей на карте

В основном профиле задайте `Render.ModelQuality` и `Render.ModelDisableShadows`. В обычных профилях оставьте второй параметр равным `False`. Для отладки и замеров производительности задайте `True`: проекционные тени в спрайтах атласа не рисуются и не занимают место в кадре. Прямая отрисовка сцены не меняется.

| ModelQuality | Спрайты на карте |
| --- | --- |
| 0 | Штатный интервал анимации, исходная модель, растеризация 2× |
| 1 | Автоматический выбор по числу видимых существ, времени кадра, масштабу и действиям |
| 2 | Максимальная детализация всех видимых персонажей |
| 3 | Выбор по числу существ с ограничением фоновых моделей стандартным качеством |
| 4 | Минимальная детализация фона, стандартная детализация игрока и персонажей под курсором |

В автоматическом режиме при числе существ до 8, 25, 60 и свыше 60 начальная частота составляет соответственно 60, 30, 20 и 12 обновлений в секунду. Обновления идут по кругу внутри группы с переносом дробного остатка. Под нагрузкой число фоновых обновлений за кадр ограничено, поэтому частоты ориентировочные. Единственный медленный кадр не переключает геометрию. У игрока и персонажей под курсором отдельный бюджет. Движение и разовые действия получают как минимум среднее качество. Принудительная перерисовка проходит вне очереди. Время анимации вычисляется по фактическому интервалу между позами.

Частоту ездового животного или машины задаёт самый требовательный из тех, кто
на них едет. Пока на борту игрок, действует его бюджет, а пока седок выполняет
разовое действие, модель стоит в очереди действий.

Персонажи за пределами экрана не входят в число видимых. Игрок и там получает
60 обновлений в секунду. Остальные попадают в отдельные очереди: 24 обновления
в секунду во время разового действия, потому что скрипты ждут его событий
и окончания, 12 на ходу и 4 в покое. События анимации, например шаги,
срабатывают вместе с позой, которая до них дошла, поэтому за экраном они могут
опоздать не больше чем на один такой интервал. В режимах 1–4 это расписание заменяет для
персонажей на карте `Render.Animation3dFPS`. Этот параметр по-прежнему задаёт темп
в режиме 0 и для моделей вне расписания карты, например в интерфейсе.

Детализация снижается, если нагрузка держится 0,3 секунды, и повышается через
0,9 секунды. Те же задержки действуют в режиме 3. В режиме 1 при масштабе 1,75
и крупнее, если видимых персонажей не больше 25, она на одну ступень выше.
В этом же режиме нагрузкой считается и время кадра, которое держится выше
порогов, рассчитанных на 60 FPS. Если `Render.FixedFPS` ниже, а `Render.VSync`
выключен, пороги пропорционально растут. Этот предел соблюдает только клиент
для настольных систем, поэтому в вебе, на iOS и Android пороги не меняются.
Любое другое ограничение, будь то вертикальная синхронизация, настройка драйвера
или режим экономии заряда, не отличить от медленного компьютера. Когда видно
от 2 до 25 персонажей, а пороги не увеличены, режим 1 снижает детализацию при
частоте ниже примерно 42 FPS. С двух самых низких ступеней, чем бы ни было
вызвано снижение, она поднимется до двух верхних только выше примерно 53 FPS.

При наибольшей нагрузке в автоматическом режиме обычное движение получает
отдельную очередь. До 32 идущих персонажей могут обновиться за один кадр.
Для групп побольше предел равен 32 или половине группы с округлением вверх,
смотря что больше. Если все позы пора обновить, при неизменном составе на
это хватит двух кадров. Для движения за пределами экрана действует такой же
предел в отдельной очереди. Разовое действие даже на ходу остаётся в очереди
действий. На неё, игрока, персонажей под курсором и режимы с заданным
качеством этот предел не распространяется. Он касается только отрисовки
позы. Позиция на карте по-прежнему меняется на каждом такте.
В режимах 1–4 само смещение спрайта не требует немедленного обновления атласа.
В режиме 0 новая поза рисуется на каждом шаге движения. Если на модели или одной
из её деталей есть система частиц, движок в любом режиме сразу перерисовывает
спрайт, чтобы учесть перемещение источника частиц в мировых координатах.

На высшем уровне файл `Name_Lod0.fbx` рядом с `Name.fbx` может заменить его геометрию. Режимы 1–3 загружают его автоматически, режимы 0 и 4 его не читают. Включите оба файла в клиентский пакет. Должны совпадать имена и порядок узлов, палитра костей, обратные матрицы привязки и имена диффузных текстур. Сохраните систему координат привязки и габариты исходной анимации. Два упрощённых уровня используют исходные вершины. Разрезы, которые меняют топологию, сохраняют собственную геометрию.

Если инструменту удаётся упростить меш хотя бы из 64 треугольников, он выставляет флаг 1 в схеме 1 LFMODMSH. После обычной иерархии для каждого отрисовываемого узла в прямом порядке обхода дерева записываются два массива индексов штатной разрядности. Каждому предшествует длина в uint32. Целевые доли треугольников составляют 55% и 25%. Сохранение границ и лимиты ошибки важнее этих ориентиров. Пустой массив оставляет следующий более подробный уровень. Флаг 0 сохраняет исходную раскладку байтов. Для совместимости 0.0.101 пересоберите инструменты и клиент и повторите запекание.

### Эффекты

```text
Effect Effects/SkinnedArmor.fofx
```

Пути эффектов глобальны в запечённых ресурсах. `Parent` и `Parent_<mesh>` копируют текущий эффект родителя по тем же правилам, что и текстуры.

Текстуры моделей загружаются по мере надобности на общие страницы атласа размером
4096 × 4096. Каждая занимает свой размер и рамку в один пиксель с каждой стороны.
Размеры страниц и порядок размещения описаны в разделе
об [устройстве атласа](../../explanation/rendering/index.md).

Для объединения мешей в один вызов отрисовки должны совпадать эффект, режим
отсечения граней и набор занятых текстурных слотов. В каждом занятом слоте
текстуры обоих мешей должны находиться на одной странице атласа. Координаты
основной текстуры хранятся для каждой вершины, поэтому разные изображения
на этой странице могут попасть в один вызов. У вспомогательных текстур
должны совпадать и прямоугольники в атласе.
После изменения материалов проверяйте типичные сочетания частей модели.

## Отключение слоёв и мешей

`DisableLayer` принимает layer indices через дефис:

```text
DisableLayer 5-6-7
```

При активном link эти slots пропускаются внутри model instance.

`DisableMesh` принимает drawable node names через дефис, а `DisableMesh All` сохраняет wildcard и отключает все meshes:

```text
DisableMesh Hair-HelmetBase
```

Используйте отключения для взаимоисключающей композиции, но явно документируйте project ownership слоёв. Циклическая и зависящая от порядка политика плохо тестируется.

## Объёмы отсечения и отделение частей

Отсечение открывает mesh так, что одно описание модели даёт одинаковую рану или отделение части для любого тела и
любого набора экипировки на его скелете. Для этого на текущем link есть две директивы:

```text
CutVolume CutVolumes/Helmet.obj All HeadVolume
Sever Spine_1 All
```

`CutVolume` принимает путь `.fbx` / `.obj` объёма относительно объявляющего файла, целевые layers через дефис либо
`All` и имена drawable shapes этого файла через дефис либо `All`. Baker определяет тип каждой выбранной shape по её
геометрии и записывает в запечённое описание примитив, а не файл:

- box, если каждая вершина лежит в углу локальных bounds формы;
- ellipsoid, если вершины ложатся на осевой эллипсоид вокруг центра bounds (sphere с любой тесселяцией);
- всё остальное, skinned shape или shape, плоская по какой-либо оси, останавливает запекание.

Поворот и масштаб примитива задавайте transform его узла. Каждый mesh выбранного layer теряет часть внутри примитивов.
Треугольник, который примитив пересекает, не накрывая ни одной его вершины, делится по рёбрам пополам до шести раз,
пока вершина не окажется внутри, поэтому крупная сетка тоже режется; из-за предела у края примитива остаются лишь
узкие обрезки.

`Sever` принимает кость модели объявляющего описания и целевые layers. Вершина принадлежит поддереву кости, если ему
принадлежит не меньше половины её skin weight. Треугольники на этой границе разрезаются по ней на совпадающие вершины
обеих сторон, и каждая вершина сохраняет влияния только своей стороны. Если анимация уводит поддерево от остального
скелета, части расходятся без растяжения при любых attachments на общем скелете. Культи и внутренние части добавляйте
авторскими attachments (`Attach` на том же layer value).

`All` для layers раскрывается во все compile-time layers, кроме текущего выбранного, поэтому cut никогда не вскрывает
attachments своего layer value. В default-root scope включаются все layers. Префикс `~` убирает layer из списка, где бы он
ни стоял (`All-~Layers::Backpack`), поэтому жёсткий аксессуар, например рюкзак или труба печки, остаётся целым. Cut, объявленный в любом месте дерева
модели, действует на все meshes своих layers; layer mesh у attachment — это layer корневого link, который его добавил.
Attachments, привязанные к кости, режутся в своём положении привязки на этой кости.

Клиент разрезает каждый меш один раз для данной композиции и использует результат для всех её экземпляров.
Разрезанное ребро получает одну интерполированную вершину, общую для обоих соседних треугольников,
поэтому меш остаётся индексированным. Меши, которые вскрыли `CutVolume` или `Sever`, попадают в отдельные
группы отрисовки. Только вскрытые меши рисуются с обеих сторон. Стандартные эффекты моделей закрашивают
их обратные грани как внутреннюю поверхность. У целой детали обратные грани по-прежнему отсекаются,
даже если деталь использует ту же страницу атласа и позу, что и разрезанное тело. Каждый эффект
разрезанного меша должен объявлять `CullVariants = True`.

Модель с активным cut или sever также обрезается под плоскостью земли: части разрезанного тела, которые анимация
уводит под землю (летящие куски, оторванные половины), не рисуются, с допуском `0.04` единицы модели под плоскостью.
Рендерер передаёт допуск в `GroundPosition.w`, а проходы тела и тени стандартных effects моделей отбрасывают фрагменты под
плоскостью, поэтому такая часть не оставляет и тени, а проверять высоту анимации не нужно. Проектный effect, который их заменяет, должен делать то же.

## Управление рендерингом

### Автоматический layout model sprite

`DrawSize` и `ViewSize` удалены. `ModelInfoBaker` пишет aggregate bounds, project-selected preview view/name bounds и per-animation bounds в `ModelAnimationInfo.foinfo` версии 2. Клиент проецирует их для каждого направления, расширяет с учётом children и layers и вычисляет offscreen frame, visual anchor, lighting envelope и interaction/view rectangle.

Каждый non-particle child link сериализует проверенный root-space AABB; default
link и particle links не содержат geometry payload. При расчёте envelope baker
учитывает disabled meshes, nested descriptions, link transforms и sampled
animations родителя. Runtime framing объединяет bounds активных animations с
envelopes выбранных links и проецирует только их corners без per-frame
weighted-vertex sweep. Live particles всё ещё могут вызвать ограниченный
expansion/rerender при выходе за baked geometry envelope. Авторы настраивают
source transforms, animation reach, attachments и `Render.ModelProjFactor`, а
не фиксированные пиксельные прямоугольники в `.fo3d`.

Проверяйте все направления и типичные animations в видимом клиенте. Для диагностики clipping, пустого пространства, polygon edges и crop placement используйте `Game.DumpAtlases()` или **Dump atlases** в Mapper. Бинарный и runtime-контракты описаны в [Baking Pipeline](../../explanation/content-pipeline/baking.md#общие-metadata-анимации) и [Frontend и рендеринг](../../explanation/rendering/#геометрия-atlas-спрайтов-и-моделей).

### Прочие флаги

- `DisableShadow` отключает тень модели. Насколько далеко растворяется край нарисованной тени,
  задаёт настройка `Render.ModelShadowBlur`; см. [Frontend и рендеринг](../../explanation/rendering/#геометрия-atlas-спрайтов-и-моделей).
- `DisableAnimationInterpolation` выбирает nearest-key sampling.
- `DisableBackwardAnim` выбирает forward walk/run вместо `WalkBack` / `RunBack` и совмещает look direction с движением.
- `RotationBone <bone>` включает movement overlay controller и directional rotation torso/head.
- `FastTransitionBone <bone>` сбрасывает transition state нового child на указанной link bone.

## Граница анимации

Экземпляр модели сопоставляет рабочие имена суставов с дорожкой тела или движения, когда она
впервые влияет на позу. При изменении времени и веса смешивания маска используется повторно.
Назначение клипа, даже того же самого, сбрасывает маску дорожки. При быстром переходе сбрасывается
и маска предыдущей дорожки, так как отдельные суставы могут исключаться из смешивания.

Animation directives `.fo3d`:

```text
Anim <state> <action> <ModelFile|animation-source> <clip|~clip|Base>
AnimSpeed <state> <action> <positive-factor>
AllowAnimationGeometry <external-animation-file>
AnimLayerValue <state> <action> <layer> <value>
StateAnimEqual <from> <to>
ActionAnimEqual <from> <to>
FastTransitionBone <bone>
RotationBone <bone>
DisableAnimationInterpolation
DisableBackwardAnim
```

[Model Animation](model-animation.md) описывает first-entry-wins tuples, `ModelFile`/`Base`/`~clip`, совместимость skeleton и rig conversion, one-step aliases, effective duration, common и loaded-client lookup, substitutions и validation.

`AnimLayerValue` применяется к точной запрошенной паре до model composition. Alias resolution относится к animation lookup; не считайте, что alias также переписывает key для layer override.

`AllowAnimationGeometry` — узкий migration aid. Он называет один точный внешний файл из `Anim`, разрешается от конечного `.fo3d`, используется только baker validation и не сериализуется. Duplicate paths/targets, невыбранные файлы и оставшиеся после удаления geometry исключения являются ошибками. Исправьте export, сохранив необходимую helper/bone hierarchy, и удалите исключение в той же миграции.

3D skeletal animation отделена от 2D-контракта `Motion` в [Sprite Root Motion](sprite-root-motion.md).

## Runtime-загрузка и кеширование

`ModelManager::CreateModel(name)` принимает запечённый `.fo3d` с полной composition semantics либо baked mesh path с простой rest-pose model без declarations и animation controller.

Descriptions и meshes кешируются по имени. Clips, remaps, bindings и skeletons принадлежат `ModelInformation`; poses, matrices и children — `ModelInstance`. Несвязанные joints следуют за родителями. При смене слоёв связи повторно используются по baked id, а несовпавшие children и particles удаляются.

Разрезы применяются к каждому видимому мешу до объединения. Если после разреза
не осталось треугольников, меш пропускается. При добавлении меша все итоговые
индексы вершин должны помещаться в диапазон `vindex_t`. Если совместимой группы
для меша нет, создаётся новая. Если даже в пустую группу меш не помещается,
рендерер сообщает об ошибке.
Это правило действует и для персонажей в транспорте вместе с их снаряжением.

Палитра каждой группы вмещает до `FO_MODEL_MAX_BONES` привязок костей, по
умолчанию 54. Со стандартным эффектом модели меш может занять уже используемое
место в палитре, когда у обеих привязок совпадают владелец позы и сустав, а
обратные матрицы привязки побайтно равны. Дочерний сустав считается родительским
только при прямом копировании мировой матрицы родителя. Совпадения имён костей
недостаточно. Меняются только индексы палитры, веса вершин сохраняются.
Пользовательские эффекты сохраняют исходный порядок привязок.

Не изменяйте и не разбирайте binary payload запечённых `.fo3d`, `.fbx` или `.obj` из project scripts. Их layout является приватным контрактом baker/runtime.

## Поведение при ошибках

`ModelInfoBaker` отклоняет или сообщает: отсутствующий `Model`; недоступные, устаревшие или malformed baked meshes и sources; primary mesh без drawable geometry; отсутствующие textures/effects/particles/children/cuts; неверные layer/texture indices; нулевые layer values для `Root`/`Attach`; отсутствующие bones или meshes; malformed includes; invalid/non-finite numbers; отрицательный `Speed`; неположительный `AnimSpeed`; неизвестные enums, clips или несовместимые skeleton; attached FBX с clips; внешнюю animation geometry без точного временного исключения; mirrored mesh nodes; direct FBX/OBJ attachments вне настроенного диапазона Engine world units; неверные layers у cut, отсутствующие или неклассифицируемые cut shapes и отсутствующие кости sever; неизвестные tokens.

Runtime повторяет критические binary и range checks. Runtime exception означает повреждённые или устаревшие baked data либо пробел в validation; не ловите её для тихой подстановки несвязанной модели.

## Предупреждение об устаревшем контенте

Не выводите текущую поддержку из старых FOnline-проектов:

- `.x` и `.3ds` не выбираются текущим mesh baker;
- `AnimEqual` заменён на `StateAnimEqual` и `ActionAnimEqual`;
- `CalculateTangentSpace`, `RenderFrame` и `RenderFrames` не являются текущими tokens;
- `Subset` оставлен только как warning path и ничего не выбирает.

Сначала переведите legacy assets на текущие source formats и grammar, затем проверяйте против текущей ревизии Engine. Старый проектный контент — свидетельство исторического использования, а не нормативная спецификация.

## Практики авторинга

1. Размещайте default-root declarations до первого `Layer`.
2. Оставляйте у concrete description ровно один намеренный итоговый `Model`.
3. Начинайте include-only files с `TEMPLATE_`.
4. Пусть template явно задаёт selector context.
5. Используйте enum names и project layer constants из metadata.
6. Документируйте каждый layer index, allowed value, owner и конфликтующий layer.
7. Делайте отдельный drawable node для независимо заменяемого material/effect.
8. Используйте direct mesh для простого prop, а child `.fo3d` для переиспользуемой композиции.
9. Всегда задавайте `Link` у particle attachment.
10. Соблюдайте регистр paths, bones, meshes, animation stacks и effects.
11. Делайте cut volumes простыми и специализированными.
12. Проверяйте матрицу сочетаний layers, а не только каждый attachment отдельно.
13. Экспортируйте external animations без drawable geometry, сохраняя нужную hierarchy.
14. Считайте каждый `AllowAnimationGeometry` временным долгом с владельцем ремонта.
15. После изменений loader, converter, mesh wire или animation sources выполняйте force bake и затем incremental bake.

Для ИИ-авторинга фиксируйте parser state перед каждым modifier:

```text
current layer = 3
current value = 2
current link = Attach Armor.fo3d
current mesh = Torso
next directive = Texture 0 Parent_Torso
```

Если состояние нельзя назвать однозначно, разбейте компактную строку и явно задайте selectors.

## Процесс проверки

1. Перегенерируйте и проверьте справочник:

   ```powershell
   python BuildTools\docs_model_format.py --write
   python BuildTools\docs_model_format.py --check
   python -m unittest BuildTools.tests.test_docs_model_format
   ```

2. Запустите focused Engine tests:

   ```powershell
   .\Binaries\Tests-Windows-win64\LF_UnitTests.exe "ModelBaker*"
   ```

3. Перезапеките встраивающий проект:

   ```powershell
   cmake --build Build\Auto --config RelWithDebInfo --target BakeResources
   ```

4. В видимом клиенте проверьте framing/anchors/crop bounds, все layer/value, оба вида attachment, particles, inheritance textures/effects, disables, cuts, idle/movement/turn/backward/action animations, shadows и interpolation.
5. Зафиксируйте project-specific layer semantics, ожидаемые screenshots и regression routes в документации проекта.

Чистый bake доказывает grammar, asset closure, enums/ranges и serialization. Он не доказывает качество позы, scale, clipping, материалы, blending, cut geometry, interaction bounds или performance.

## Маршрутизация изменений

- При изменении `.fo3d` tokens, parser state, include, path rules или validation обновите руководство, `BuildTools/ModelFormatInterface.json`, generated outputs и focused tests.
- При изменении импорта `.fbx` / `.obj`, skinning, materials, animation conversion или model limits обновите asset/limit contract и native mesh-baker tests.
- При изменении layers, attachments, particles, transforms, materials, cuts, batching или flags обновите composition/runtime sections и проверьте видимый client scene.
- Animation tuples, aliases, speed, duration и script lookup принадлежат также [Model Animation](model-animation.md).
- 2D frame offsets и sprite phase принадлежат [Sprite Root Motion](sprite-root-motion.md).
- Каталоги моделей и семантика слоёв принадлежат только документации встраивающего проекта, которая ссылается на этот контракт.
