---
layout: default
title: Конвейер запекания ресурсов
document_id: baking-pipeline
locale: ru
permalink: /Docs/ru/explanation/content-pipeline/baking.html
---
<!-- docs-translation: {"document_id":"baking-pipeline","locale":"ru","source_path":"Docs/en/explanation/content-pipeline/baking.md","source_sha256":"9975cd48b2e23c0f4f37e0077e2037c45a12ce067a410665e53a90054af6e00e"} -->
# Конвейер запекания ресурсов

Начните с каталога `BakeOutput` того профиля, который вы собрали. Файл может быть доступен при разработке и отсутствовать в установленной игре. Проследите путь одного ресурса от исходника до приложения.

| Симптом | Что проверить |
| --- | --- |
| Файла нет в каталоге запечённых ресурсов | Проверьте входные каталоги пакета, `Bakers`, расширения и `Baking.ExcludeContent`. Ищите имя после преобразования. Для [карты](../../how-to/content/map-format.md) проверьте имя прототипа и размещённые объекты. |
| Файл есть на диске, но отсутствует в `Resources.usage.json` | Ищите в `Packs` точный путь относительно пакета. Если включён [отбор](#отбор-используемых-ресурсов), изучите `Reasons` у отобранного ресурса и проверьте наличие типизированной ссылки или зависимости. Для пути, собранного в скрипте, нужна явная ссылка. |
| Файл указан в манифесте, но отсутствует в установленной игре | Проверьте роль пакета и суффикс файла для приложения, которое [упаковываете](../../how-to/release/packaging.md). Испытайте установленную сборку без подключения ресурсов из рабочего каталога. |
| В журнале есть `Baking complete!`, но команда завершилась ошибкой | Эта строка появляется до записи манифеста, маркеров и [отчётов](#отчёт-полного-прохода). Прочитайте оставшиеся сообщения и проверьте код возврата, прежде чем использовать результат. |

См. также [инструменты движка](../../../Tools.md).

При упаковке из `Resources.usage.json` выбираются файлы каждого пакета с учётом целевого приложения. Результат — детерминированная база `.fores`. Пакет `Embedded` внутри исполняемого файла остаётся в формате ZIP. Клиентское обновление может соединить базу с одним дозаписываемым файлом `.patch.fores`, а восстанавливаемый индекс `Resources.foindex` ускоряет общий поиск. Бинарный формат, хеши, проверки и восстановление описаны в [формате пакетов ресурсов](../../../ResourcePackFormat.md), синхронизация клиента — в [разделе об обновлении клиента](../runtime/client-updater.md). `BuildTools/measure_resource_packs.py` сравнивает форматы запечённых ресурсов с необязательным контрольным чтением. `analyze_resource_corpus.py` оценивает распределение исходников и стоимость индекса без записи пакетов.

## Состояние контракта

Конвейер запекания является привязанным к ревизии контрактом со статусом `experimental`. Engine владеет схемой resource pack, именами и порядком встроенных baker-ов, правилами incremental/full rebuild, приватными runtime payload, схемой отчёта и extension hook. Встраивающий проект владеет именами пакетов, раскладкой входных данных, дополнительными baker-ами, распределением по runtime-сторонам, политикой контента, генерируемыми исходниками проекта и приёмкой релиза.

Нормативными являются текущие исходники Engine и его сгенерированные модели контрактов. Конфигурация проекта показывает один из способов собрать конвейер, но не переопределяет переиспользуемый контракт baker-ов.

## Проверенные исходники

- `BuildTools/cmake/stages/ScriptsAndBaking.cmake`
- `BuildTools/cmake/helpers/Build.cmake`
- `BuildTools/cmake/helpers/WriteBuildHash.cmake`
- `Source/Common/Settings.h`
- `Source/Common/Settings.cpp`
- `Source/Applications/BakerApp.cpp`
- `Source/Applications/BakerLib.cpp`
- `Source/Tools/Baker.h`
- `Source/Tools/Baker.cpp`
- `Source/Tools/BakingContext.h`
- `Source/Tools/BakingContext.cpp`
- `Source/Tools/BakingReport.h`
- `Source/Tools/BakingReport.cpp`
- `Source/Tools/ResourceUsage.h`
- `Source/Tools/ResourceUsage.cpp`
- `BuildTools/resource_usage.py`
- `Source/Tools/MetadataBaker.h`
- `Source/Tools/MetadataBaker.cpp`
- `Source/Tools/ConfigBaker.h`
- `Source/Tools/ConfigBaker.cpp`
- `Source/Tools/RawCopyBaker.h`
- `Source/Tools/RawCopyBaker.cpp`
- `Source/Tools/AudioBaker.h`
- `Source/Tools/AudioBaker.cpp`
- `Source/Tools/ImageBaker.h`
- `Source/Tools/ImageBaker.cpp`
- `Source/Tools/SpriteGeometryBaker.h`
- `Source/Tools/SpriteGeometryBaker.cpp`
- `Source/Common/SpriteGeometry.h`
- `Source/Common/SpriteGeometry.cpp`
- `Source/Tools/SpriteMeshing.h`
- `Source/Tools/SpriteMeshing.cpp`
- `Source/Common/SpriteResource.h`
- `Source/Common/SpriteResource.cpp`
- `Source/Tools/EffectBaker.h`
- `Source/Tools/EffectBaker.cpp`
- `Source/Tools/ProtoBaker.h`
- `Source/Tools/ProtoBaker.cpp`
- `Source/Tools/MapBaker.h`
- `Source/Tools/MapBaker.cpp`
- `Source/Tools/TextBaker.h`
- `Source/Tools/TextBaker.cpp`
- `Source/Tools/ProtoTextBaker.h`
- `Source/Tools/ProtoTextBaker.cpp`
- `Source/Tools/ModelMeshBaker.h`
- `Source/Tools/ModelMeshBaker.cpp`
- `Source/Common/ModelMeshData.h`
- `Source/Common/ModelMeshData.cpp`
- `Source/Tools/ModelInfoBaker.h`
- `Source/Tools/ModelInfoBaker.cpp`
- `Source/Tools/ParticleBaker.h`
- `Source/Tools/ParticleBaker.cpp`
- `Source/Common/AnimationInfo.h`
- `Source/Common/AnimationInfo.cpp`
- `Source/Common/ModelBounds.cpp`
- `Source/Common/ModelBounds.h`
- `Source/Tools/ModelBoundsCalculator.h`
- `Source/Tools/ModelBoundsCalculator.cpp`
- `Source/Tools/ModelSourceLoader.h`
- `Source/Tools/ModelSourceLoader.cpp`
- `Source/Tools/ModelAnimationConverter.h`
- `Source/Tools/ModelAnimationConverter.cpp`
- `Source/Common/ModelAnimationData.h`
- `Source/Common/ModelAnimationData.cpp`
- `Source/Tools/AngelScriptBaker.h`
- `Source/Tools/AngelScriptBaker.cpp`
- `Source/Tools/ManagedScriptBaker.h`
- `Source/Tools/ManagedScriptBaker.cpp`
- `Source/Tools/NativeScriptBaker.h`
- `Source/Tools/NativeScriptBaker.cpp`
- `Source/Tests/Test_BakerSetup.cpp`
- `Source/Tests/Test_MetadataBaker.cpp`
- `Source/Tests/Test_ConfigBaker.cpp`
- `Source/Tests/Test_RawCopyBaker.cpp`
- `Source/Tests/Test_AudioBaker.cpp`
- `Source/Tests/Test_ImageBaker.cpp`
- `Source/Tests/Test_EffectBaker.cpp`
- `Source/Tests/Test_ProtoBaker.cpp`
- `Source/Tests/Test_ProtoTextBaker.cpp`
- `Source/Tests/Test_MapBaker.cpp`
- `Source/Tests/Test_TextBaker.cpp`
- `Source/Tests/Test_ModelBaker.cpp`
- `Source/Tests/Test_ParticleBaker.cpp`
- `Source/Tests/Test_ModelMeshData.cpp`
- `Source/Tests/Test_ModelAnimationData.cpp`
- `Source/Tests/Test_ModelAnimationConverter.cpp`
- `Source/Tests/Test_ModelSkeletonCompatibility.cpp`
- `Source/Tests/Test_ModelSourceLoader.cpp`
- `Source/Tests/Test_OzzAnimation.cpp`
- `Source/Tests/Test_AngelScriptBaker.cpp`
- `Source/Tests/Test_ManagedScriptBaker.cpp`
- `Source/Tests/Test_NativeScripting.cpp`

## Что делает запекание

Запекание преобразует ресурсы и конфигурацию проекта в данные, готовые для runtime. Этап `ScriptsAndBaking.cmake` создаёт командные targets `BakeResources` и `ForceBakeResources`; они запускают baker-приложение проекта с его главным конфигурационным файлом.

На уровне приложений и исходников владельцы разделены так:

- `BakerApp.cpp` является оболочкой executable: создаёт `MasterBaker` и вызывает `BakeAll()`;
- `BakerLib.cpp` экспортирует `FO_BakeResources()` для library-based сценариев. Непакетированное приложение обычно запекает ресурсы при запуске. `Baking.PrebakeOnStartup = False` пропускает этот проход, если launcher уже запёк выходные файлы для нескольких процессов. В Linux export map оставляет единственным публичным символом именно этот вход, а post-build проверка закрепляет ABI. Символы allocator-а и реализации Engine связываются локально, поэтому release baker, загруженный sanitizer-host-ом, не перехватывает allocation или глобальное runtime-состояние host-а;
- `Baker.h/.cpp` владеют общим контекстом, созданием baker-ов, data source, записью результатов и `MasterBaker`;
- `BakingReport.h/.cpp` владеют DTO отчёта, потокобезопасной агрегацией, JSON-сериализацией и построением пути отчёта.

### Имена output согласуются с именами, к которым обращались baker-ы

`MasterBaker::BakeAllInternal()` согласует дерево output с фактическими именами, которые адресовали baker-ы, двумя шагами вокруг sweep устаревших файлов:

1. `ReconcileStaleCasedOutputDirs()` обходит ожидаемые каталоги от мелких к глубоким и переименовывает различающиеся только регистром, записывая `Rename stale-cased dir <from> to <to>`. Каталоги идут первыми, чтобы последующие переименования файлов уже попадали в родителя с правильным именем.
2. После sweep та же проверка применяется к файлам с сообщением `Rename stale-cased file <from> to <to>`.

Это необходимо на файловых системах без учёта регистра: запись файла или создание каталога повторно использует старую directory entry, outdated sweep сравнивает пути без учёта регистра, а incremental bake может пропустить якобы актуальный artifact. Runtime lookup остаётся точным, поэтому старое написание превращается в неразрешимый ресурс.

Ожидаемые имена поступают из `BakeChecker`, поэтому baker с отличающимся от исходника выходным именем регистрирует путь результата. `ImageBaker` регистрирует Fallout-кадры существ `.frm` в нижнем регистре, а набор направлений `.fr0`..`.fr5` — как один `.fofrm` для существ или `.frm` в остальных каталогах. Так согласование не заменяет имя, ожидаемое runtime lookup, написанием исходника. `ScanModeRegistersTheResourceEachSourceBakesTo` сравнивает зарегистрированные имена с записанными ресурсами.

Согласование выполняется один раз за bake по уже созданным output, не добавляет работу к каждой записи, не удаляет и не пересоздаёт содержимое и исправляет даже пропущенные как up-to-date artifacts. На case-sensitive файловой системе старое имя удаляет обычный sweep. Контракт закреплён тестами `BakerMasterRenamesStaleCasedOutputAfterCaseOnlyInputRename`, `BakerMasterRenamesStaleCasedOutputDirAfterCaseOnlyInputDirRename` и `DiskFileSystemNameCase`.

## Владение выходным каталогом и конкурирующие процессы

`MasterBaker::BakeAll` захватывает исключительную блокировку
`<output-directory>.lock` до создания отчёта и удаления прежнего отчёта,
маркера успеха или ресурсов. Существующие компоненты пути канонизируются:
относительные пути, конечный разделитель и псевдонимы каталогов используют
один lock. Выходной каталог должен находиться ниже корня файловой системы.
Владелец удерживает lock при обработке ошибок и записи обоих отчётов; RAII
освобождает его при возврате, включая неудачное запекание.

Соседний файл переживает принудительную пересборку выходного каталога.
Оставляйте его на месте: наличие файла не означает, что bake запущен. Удаление
удерживаемого lock-файла POSIX позволяет другому процессу заблокировать новый
inode по тому же имени. Занятая или недоступная блокировка сразу завершает
запуск с `Resource baking output lock is unavailable`, сохраняя прежние
отчёты, hash и ресурсы, в том числе при повторном вызове использованного
`MasterBaker`. Проверьте процесс-владелец и права каталога, затем повторите
запуск после его завершения. Родительские каталоги и пустой соседний lock-файл
могут создаваться и при отказе захвата.

Отдельный компилятор скриптов Managed использует ту же блокировку. При наличии пакета с обработчиком Metadata или Managed он удаляет `Resources.build-hash` и `Resources.usage.json` до начала обработки. После успешной или прерванной компиляции перед упаковкой нужна новая выпечка. Прежний отчёт описывает последний проход всего конвейера.

Только native baker записывает `Resources.build-hash` со своим скомпилированным
`FO_BUILD_HASH` до освобождения блокировки. У `AddBakingTarget` нет записи
resource marker после завершения процесса: такая незаблокированная запись
CMake могла бы объявить успешной незавершённую пересборку другого процесса.
Маркеры native binaries по-прежнему используют helper настроенного hash.
При смене revision повторите конфигурацию и сборку.

В сборках с `AS_DEBUG` пакет AngelScript также требует `AS_DEBUG.lock` в
рабочем каталоге до изменения outputs. Baker-процессы с общим рабочим
каталогом не допускают одновременную debug-компиляцию даже для разных
выходных каталогов. Компиляторы ролей AngelScript и пакеты на порядке
запекания скриптов выполняются последовательно: имена файлов диагностики
байткода общие. Другие порядки пакетов сохраняют заданный режим. Release
сохраняет обычный параллелизм пакетов и ролей и не захватывает diagnostic
lock. Для независимых debug-bake используйте разные рабочие каталоги; эта
блокировка не управляет произвольными внешними компиляторами AngelScript.
Оба lock-файла принадлежат открытым дескрипторам процесса; ОС освобождает их
при завершении процесса. Это не PID-маркеры.

Границы покрывают тесты lock/move/Unicode `DiskFileSystem`,
`BakerMasterRawCopy`, случаи отказа и принудительной пересборки,
`BakerMasterAngelScriptMultiplePacks`. Процессная проверка дополнительно
подтверждает отказ второго владельца, побайтовую сохранность защищённых
outputs и успешное повторное использование после обычного или аварийного
завершения владельца. Lock защищает сотрудничающие baker-процессы, но не
создаёт транзакцию над всем набором ресурсов.

## Отбор используемых ресурсов

`Baking.FilterResources` по умолчанию равен `False`: в поставку входят все
доступные выходы, зарегистрированные текущими baker-ами. Сохраняются ограничения
сторон пакетов и суффиксов для целевого приложения. Сбор корней и обход зависимостей
выключены; каталоги принудительных включений не нужны. Посторонние и устаревшие файлы
не включаются только потому, что лежат на диске. Обязательные выходы проверяются
в обоих режимах. После изменения настройки пересоберите и перепеките ресурсы.

Полный bake сохраняет свободные файлы для разработки и инструментов. В обоих
режимах `MasterBaker` публикует `Resources.usage.json` после всех baker-ов.
При `Baking.FilterResources = True` он пересоздаёт отбор по текущим запечённым
метаданным, прототипам (включая FixedType-таблицы) и свойствам сущностей на картах.
Размещённые critter-ы учитываются на сервере, items — на обеих сторонах.
Корнями также служат `Render.ImGuiDefaultEffect`, `Render.CritterStubSpriteName`
и `Render.ItemStubSpriteName` из текущих настроек и запечённых клиентских конфигов.
Каждое непустое свойство `hstring` или `hstring[]` с флагом `Resource` задаёт корень.
Каждый проход пропускает поля, выключенные для его стороны. Поле `Resource`,
доступное только серверу или клиенту, учитывается активной стороной в общем отборе.
При cache hit отбор пересчитывается: удаление последней ссылки убирает экспорт,
а для добавления ссылки не требуется редактировать сам asset.

Манифест версии 2 содержит `BuildHash`, `BakingConfigHash`, `Packs` (точные
отсортированные пути выходов относительно каждого настроенного пакета, включая
пустые пакеты), `OnDemand` (та часть этих путей, без которой устанавливается клиент;
см. [ресурсы по требованию](#ресурсы-по-требованию)) и диагностические `Reasons`. Идентичность пакета сохраняется;
все физические поставщики логического пути остаются доступны прежним правилам
монтирования и сторон. При включённой фильтрации отсутствующая ссылка прерывает bake с указанием свойства,
владельца или причины зависимости.

Встроенные asset-baker-ы помечают изображения, звук, эффекты, частицы, модели и
raw-copy выходы как ресурсы. Служебные выходы обязательны: embedded-данные,
SpriteInfo, ModelAnimationInfo и стандартные эффекты движка. У пользовательского
`BaseBaker` по умолчанию `BakingOutputKind::Required`; для необязательных assets
выбирают `Resource`, обязательные companion-файлы отмечают через
`BakingContext::KeepOutput`, а внешние runtime-зависимости объявляют через
`CollectResourceDependencies`. `CheckOutput` регистрирует и cache hit,
`WriteData` — записанные выходы.

При включённой фильтрации отбор обходит runtime-зависимости: текущие проходы и стадии
эффектов, эффект рисования, названный в FOFRM, меши, attachments, текстуры и эффекты моделей,
текстуры, эффекты и внешние файлы частиц.
Входы FOFRM нужны при bake; сплющенному спрайту исходные изображения при загрузке
не нужны. Полный локальный кеш изображений также допускает самостоятельный выход
поглощённого входа; в список поставки его добавит только отдельная ресурсная ссылка
или runtime-зависимость. Это отбор поставки, без обещания уменьшить обработку исходников.

Описания моделей и частиц читаются из собственного физического пакета.
`ResourceProviderCallback` предоставляет всех текущих доступных поставщиков пути;
сборщик объединяет варианты мешей и дочерних описаний, включая относительные замены
текстур. Общий список является консервативным объединением. Устаревшие файлы, не
объявленные текущими baker-ами, кандидатами не становятся. Причины включения на карте
имеют вид `Map <запечённая карта> <тип сущности> <прототип> property <свойство>`: они
группируются по исходной карте, типу сущности, прототипу и свойству, без повтора каждого
ID, поэтому инструмент может вывести замыкание каждой карты и понять, какой размещённый
прототип выбрал выход.

При включённой фильтрации встраивающий проект задаёт принудительные включения обычными метаданными и строками FixedType:

```text
///@ FixedType Common ResourceSet
///@ Property ResourceSet Common hstring[] Files Resource
```

```ini
[ResourceSet]
$Name = Startup
Files = "Interface/Example With Space.png" \
 "Music/Example.ogg"
```

`ResourceSet` — пример проектного типа, а не специальный механизм Engine. Указывают
точные запечённые имена; маски и каталоги не поддерживаются. Проект сопровождает
прямые пути скриптов, GUI и настроек, вычисляемые семейства и внешние ссылки внутри
непрозрачных JSON/INI/Spine-данных. Конструкторы скриптов для сбора регистра не выполняются.

Такие строки являются обычными секциями прототипов. Baker `Proto` читает их только
в pack, у которого `Bakers` содержит `Proto`, и только из файлов с расширением из
`Baking.ProtoFileExtensions` (по умолчанию `fopro`). Поэтому для строк в файле
`.foinfo` добавьте `foinfo` в этот список, например
`Baking.ProtoFileExtensions = fopro foinfo` в
`BuildTools/tests/check_resource_usage_pipeline.py` (сохраните расширения, которые
проект уже перечисляет, например `fomap`); иначе разместите их в файле `.fopro`.
Файлы `.foinfo`, которые пишут сами baker-ы Engine, `SpriteInfo/<PackName>.foinfo`
и `ModelAnimationInfo.foinfo`, являются запечёнными индексами спрайтов и анимаций
моделей, а не авторскими каталогами.

Движок получает исключительную блокировку до удаления старого манифеста. При отказе прежние файлы сохраняются. После согласования выходных файлов движок переименовывает `Resources.usage.json.tmp` в `Resources.usage.json`, затем по порядку пишет `Resources.baking-config-hash`, `Resources.content-selection` и `Resources.build-hash`. При выборе режима пересборки учитывается состав контента. Упаковщик проверяет хеши конфигурации и сборки. Полноту объявлений всех путей, вычисляемых игрой, проверяет сам проект.

### Ресурсы по требованию

Проект может не включать часть отобранных ресурсов в установку клиента, чтобы сервер
выдавал их, пока игрок перемещается по миру. Какие ресурсы подходят, решает bake;
разделяет их упаковка. По умолчанию в установку входит всё. Как ресурсы попадают к
работающему клиенту и какими из них он умеет пользоваться до их прихода, описывает
[Доставка ресурсов по требованию](../runtime/resource-delivery.md).

Выбор задают три настройки, им нужен `Baking.FilterResources = True`:

- `Baking.OnDemandPacks` перечисляет пакеты, ресурсы которых можно не устанавливать.
  Пакет, который клиенты не устанавливают, — ошибка.
- `Baking.OnDemandReferences` перечисляет ссылки, которые не требуют установки. Любая
  другая ссылка оставляет ресурс в установке.
- `Baking.OnDemandOwners` перечисляет типы владельцев, для которых проект будет
  запрашивать контент; по умолчанию это `Map`.

| Правило для ссылки | Смысл |
| --- | --- |
| `Item.PicMap` | Свойство любого прототипа `Item` и любого `Item`, размещённого на карте. |
| `Item:Barrel.PicMap` | То же свойство одного прототипа и его размещений. |
| `Map` | Запечённые клиентские данные всех карт. |
| `Map:Harbor` | Запечённые клиентские данные одной карты. |
| `!Item:Barrel.PicMap` | Исключение: эта ссылка требует установки, что бы ни говорили остальные правила. |
| `!Map:Harbor` | Исключение: данные карты, всё, что называет её прототип, и всё, что на ней размещено, остаются в установке. |

Ресурс не попадает в установку, только если верно всё сразу:

- его пакет перечислен, и другой пакет не даёт тот же путь;
- разрешены все ссылки на него, и от него не зависит ничего установленного;
- это клиентский контент, а не путь одной стороны, например `-server`;
- он нужен владельцу перечисленного типа, прямо или через зависимость.

Из-за последнего условия в установке остаётся то, что называет только прототип: такой
ресурс никто бы не запросил. Предмет, который карта размещает не на виду, с `Hidden`
или внутри контейнера, тоже не делает карту владельцем: по списку карты нельзя узнать
о нём. Правило, под которое ничего не подошло, прерывает bake,
как и неверно записанное.

Имя, составленное в скрипте, bake не видит. Если один ресурс используют и скрипт,
и карта, объявите его в таблице принудительных включений (она описана выше): тогда он
останется в установке.

Перед публикацией манифеста `MasterBaker` пишет рядом с пакетами два файла, а в начале
bake удаляет оба (`Source/Common/OnDemandResources.h`):

- `Resources.ondemand` описывает каждый невключённый ресурс: пакет, путь, размер, хеш
  содержимого, зависимости и владельцев, которым он нужен. В нём есть имена всех таких
  ресурсов и карт, поэтому его получает только сервер.
- `Resources.ondemand-digests` — отсортированный список отпечатков по 8 байт. Каждый
  вычислен по пути, размеру и содержимому одного ресурса. По нему клиент узнаёт,
  относится ли уже имеющийся ресурс к этой сборке. Имён в нём нет.

Куда попадают эти файлы и сами ресурсы, описывает
[руководство по упаковке](../../how-to/release/packaging.md#отбор-ресурсов).

## Точки входа CMake

`BuildTools/cmake/stages/ScriptsAndBaking.cmake` определяет `AddBakingTarget` как проверяемый helper project interface и использует его для создания стандартных команд запекания после появления application targets.

- `BakeResources` создаётся вызовом `AddBakingTarget(BakeResources)` и запускает baker с `-Baking.ForceBaking False`.
- `ForceBakeResources` создаётся вызовом `AddBakingTarget(ForceBakeResources FORCE)` и запускает его с `-Baking.ForceBaking True`.
- Обе стандартные цели передают главный конфигурационный файл проекта через `-ApplyConfig <FO_MAIN_CONFIG>` и используют subconfig `NONE` по умолчанию.
- Каждая цель, созданная через `AddBakingTarget`, работает из `FO_OUTPUT_PATH`, зависит от `CodeGeneration` и поручает native baker записать `Baking/Resources.build-hash` под блокировкой выходного каталога. Маркер использует тот же настроенный `FO_BUILD_HASH`, что и native baker и приложения; последующая смена Git HEAD не может переименовать идентичность завершённого bake. При смене revision исходников нужно повторить конфигурацию, сборку и baking.
- `CompileAngelScript` и `CompileManagedScripts` зависят от `CodeGeneration`, поэтому metadata и generated code не могут отстать от этих целей или запуска baker-а. У native C++ backend отдельной цели компиляции нет: его библиотеки собирает сам bake.

После выполнения `SetupScriptsAndBaking()` встраивающий проект может добавить цель для собственного subconfig, не копируя команду запуска baker-а:

```cmake
AddBakingTarget(Game_PublicResources
    SUB_CONFIG PublicGame
    COMMENT "Bake public resources")
```

Полная сигнатура: `AddBakingTarget(<target> [SUB_CONFIG <name>] [FORCE] [COMMENT <text>])`. По умолчанию `SUB_CONFIG` равен `NONE`, `COMMENT` равен `Bake resources`, а `FORCE` переключает `-Baking.ForceBaking` с `False` на `True`. Неизвестные аргументы и ключи без значений останавливают конфигурацию. Имя дополнительной цели и соответствующий subconfig принадлежат встраивающему проекту.

Финальные имена application targets и их зависимости задаются проектом и preset-ом. Не следует выдавать имена одного проекта за универсальный интерфейс Engine.

## Runtime-классы

### `BakingContext`

Класс в `Source/Tools/BakingContext.h/.cpp` инкапсулирует состояние, заданное
пассивным `BakingContextOptions`. Settings/files заимствуются, report и const-граф
сохраняют общих владельцев. Для чтения служат `Get*` и `GetAsyncMode()`;
режимы и граф задаются до запуска задач.

`CheckOutput()` один раз вызывает checker при наличии, применяет `required`
(включая `false`) и один раз учитывает итог в отчёте. `HasBakeChecker()` определяет
его отсутствие. `WriteData()` возвращает результат writer и учитывает только
успешные submissions.

`IsImageOutputOwned(path)` распознаёт consumed sources и image roots текущего
pack; без графа возвращает `false`. Методы отчёта являются no-op без collector-а.

Изменённые результаты записываются через `fs::write_file`: временный файл
рядом с назначением создаётся эксклюзивно, записывается, сбрасывается и закрывается,
после чего `fs::replace_file` публикует его. Открытые читатели сохраняют прежние
байты; новые открытия получают полную замену. Ошибка записи или публикации
сохраняет назначение и удаляет временный файл. Сравнение и обновление timestamp
неизменённых результатов сохраняют прежний смысл.

Этот путь публикации используют и outputs `MasterBaker`, и `BakerDataSource::WriteData`. Отчёты запекания, маркер успешного завершения `Resources.build-hash` и снимки dependency cache Effekseer также публикуются целиком атомарно. Их содержимое, порядок подтверждения успешного запекания и правила timestamp для неизменённых ресурсов сохраняются.

Windows пытается применить OS/filesystem-specific POSIX rename при отказе обычной замены. Это не гарантирует замену любого загруженного образа или CRT-held файла: открытый потребитель может отклонить публикацию, и Baker обязан сообщить об отказе, сохранив прежний результат. Engine disk readers разрешают delete sharing и сохраняют прежние байты после успешной замены. Публикацию managed assemblies проверяйте настоящим backend/bake-маршрутом; один shared-reader тест не доказывает все режимы mapping. Helper сбрасывает стадию без directory synchronization и обещаний сохранности rename при отключении питания.

`Source/Tests/Test_DiskFileSystem.cpp` проверяет замену при открытом читателе,
эксклюзивное создание без обрезания, сохранность назначения и удаление временного
файла после ошибки публикации. Низкоуровневым контрактом владеет
[Essentials](../../reference/native/essentials.md#файловая-система-сжатие-сокеты-и-рабочие-потоки).

### `BaseBaker`

Каждая реализация baker-а предоставляет `GetName()` со стабильным именем конфигурации, `GetOrder()` с ключом детерминированного порядка и `BakeFiles()` с преобразованием файлов.

Жёсткие cross-pack зависимости разведены по стадиям: `ParticleBaker` выполняется перед `ModelInfoBaker`, затем идут `ProtoBaker` и `MapBaker`. Описание модели может ссылаться на запечённую частицу, прототип — на модель, карта — на прототип. Эти проверки не должны гоняться с публикацией собственных зависимостей во время чистого или принудительного rebuild.

`BaseBaker::SetupBakers()` создаёт запрошенные встроенные baker-ы и затем вызывает `SetupBakersHook()`, позволяя внешнему коду добавить проектные реализации. Каждый бейкер получает собственную именованную копию `BakingContext`, сохраняя общих владельцев collector-а и read-only графа. Методы контекста учитывают выходы с именем этого бейкера, в том числе из асинхронных задач, без повторного оборачивания callbacks. Защищённые helpers `BaseBaker` делегируют этим методам и сохраняют интерфейс подклассов.

### `MasterBaker`

`MasterBaker::BakeAll()` координирует настроенный проход и используется `BakerApp.cpp` и `BakerLib.cpp`. Один экземпляр владеет одним collector-ом отчёта и завершает его как при успехе, так и при исключении.

До параллельной подготовки packs метод `MountSharedInputDirs()` один раз монтирует каждый уникальный настроенный путь `InputDirs`. Каждый pack context заимствует полученный read-only source через `DataSourceRef`, а владеющий registry существует ровно один проход `BakeAllInternal()`. Packs по-прежнему применяют собственные include/exclude filters и сохраняют настроенную семантику output, но несколько packs с большим общим authored tree больше не обходят и не кэшируют этот каталог независимо. Фильтрация имён внутри source сохраняет порядок первого появления, используя set уже добавленных имён, поэтому подавление duplicates выполняется линейно вместо повторного сканирования накопленного результата.

До подготовки packs master сравнивает `Resources.baking-config-hash` с `FO_BAKING_CONFIG_HASH`. Отсутствие/изменение опций, влияющих на бейкинг, очищает выходное дерево и требует полного rebuild; прежние опции допускают incremental reuse. [Отпечаток конфигурации](../../how-to/build/project-configuration.md#baking-configuration-fingerprint) определяет регистрацию опций и границы проверки.

### `BakingReport`

`BakingReport.h` задаёт общие DTO и контракт результата записи. Реализация в `.cpp` отвечает за агрегацию, анализ sprite mesh, создание JSON и пути результатов. `Baker.cpp` управляет только lifecycle и пересылает события.

### `BakerDataSource`

`BakerDataSource` адаптирует входы и выходы к интерфейсу `DataSource`, хранит resource packs, output resources, cache checks и построение output paths. `Reindex()` пересоздаёт mounts, baker-ы, collections и output index и сообщает, изменились ли пути или source write times. Это позволяет долгоживущим tools обнаруживать и лениво запекать новые или изменённые ресурсы без постоянного полного сканирования диска. Dry-run обнаружения output и последующее per-file запекание не подключают collector `MasterBaker` и поэтому намеренно отсутствуют в его отчёте.

У output, для которого baker вместо времени записи источника сообщает `ALWAYS_STALE_INPUT_WRITE_TIME` (например, конфиг `ConfigBaker`), сравнивать нечего. Первое ленивое обращение после индексации запекает его заново и запоминает время записи свежего output, поэтому последующие обращения до следующего `Reindex()` используют этот output без повторного запекания.

## Отчёт полного прохода

Получив необходимые блокировки, `MasterBaker::BakeAll()` начинает собирать отчёт текущего прохода. При отказе в блокировке прежние отчёты сохраняются. Успешная полная пересборка записывает вторую копию для анализа всего набора ресурсов.

```text
BakeOutput = Baking
runtime resource directory = Baking/
report = Baking/Baking.report.json
last complete-corpus report = Baking/Baking.full.report.json
```

Перед запеканием движок удаляет предыдущий обычный отчёт. После завершения `MasterBaker` ставит `success` или `failed` и записывает накопленные данные даже при ошибке подготовки или преобразования ресурсов. В `failureMessage` попадает текст исключения, у зарегистрированных обработчиков, до которых очередь не дошла, остаётся статус `not_run`. Ошибка записи отчёта означает неудачу `BakeAll()`.

При инкрементальном проходе `Baking.full.report.json` сохраняется. Принудительная пересборка с очисткой выходного каталога удаляет прежний снимок, даже если позже запекание завершится ошибкой. Для сравнения сохраните копию в другом каталоге. При сбое записи полного отчёта в обычном уже может стоять `success`, хотя команда завершилась ошибкой.

Cleanup устаревших runtime resources пропускает любой `*.report.json` непосредственно в корне `BakeOutput` (`REPORT_FILE_SUFFIX` в `Baker.h`). Суффикс охватывает два стандартных отчёта и проектные диагностические artifacts рядом с ними. Runtime resources всегда лежат ниже каталога pack, поэтому root-only правило не может сохранить действительно устаревший запечённый ресурс. Отчёт записывается прямо в корень `BakeOutput` после cleanup, не монтируется в baked `FileSystem`, не регистрируется как output и не доставляется runtime.

Поля верхнего уровня:

- `schemaVersion`, сейчас `1`;
- `status` и `failureMessage`;
- `buildHash`, `bakingConfigHash`, `bakeOutput`, `durationMs`;
- `mode.forceRequested`, `mode.fullRebuild`, `mode.rebuildReason`, `mode.singleThread`;
- возможные значения причины пересборки — `incremental`, `requested`, `build_hash_changed`, `baking_config_changed`, `content_selection_changed`, `missing_build_hash`. Без хеша сборки движок перепроверяет все результаты, даже если остальные маркеры позволяют сохранить кеш.

`Resources.content-selection` — служебная запись с версией. Если она отсутствует или изменились определения пакетов, стороны, обработчики, входные каталоги и архивы, фильтры или параметры преобразования, нужна полная пересборка. Учитываются порядок языков и их наследование, привязка текстов и правила наследования прототипов, клиентские коллекции, качество звука, уровень шейдеров и границы моделей. Смена профиля может изменить их даже при одинаковом содержимом всех запечённых конфигураций. Изменение только сжатия архивов или расписания задач не требует повторного преобразования.

Для скриптов, метаданных, прототипов, карт и текстов запись также учитывает отсортированные имена исходников и их поставщиков в каждом пакете. При изменении состава движок перепроверяет пакет, даже если максимальное время записи осталось прежним. Фильтры текстов зависят и от исключённых имён во всех пакетах. Изменение результата или удаление последнего сборного файла метаданных или прототипов требует перепроверки последующих этапов. При очистке учитываются коллекции текстов и языки. Устаревшие выходы удаляются до поиска ссылок из карт и прототипов для поставки. Если изменить файл с сохранением времени записи, может потребоваться принудительная выпечка.

`measurementScope` не позволяет принять incremental-выборку за статистику всего corpus. Input counts описывают полный настроенный набор, тогда как output activity и baker details относятся к текущему проходу. В частности, `Image.details.spriteMesh` измеряет только перестроенные кадры. `completeCorpusDetails` истинен лишь при `mode.fullRebuild`; для распределений по всей графике нужен force bake.

`totals` суммирует packs, типы baker-ов, invocations, входные файлы/байты, output checks, scheduled/up-to-date artifacts, submitted/changed/unchanged files и удалённые устаревшие output. Те же данные представлены в `bakers`, агрегированном по имени, и `packs`, где статистика и nested baker entries разделены по resource pack.

Каждый baker entry содержит order, состояние `success`/`failed`/`not_run`, invocation count, elapsed time, failure messages и полный доступный `availableInputFiles`/`availableInputBytes`. Output-поля различают:

- `checked` — уникальные artifact paths, переданные incremental checker;
- `scheduled` — пути, выбранные для rebuild;
- `upToDate` — пути, удовлетворённые текущим output;
- `cacheHitPercent` — доля up-to-date check calls;
- `submitted` — уникальные пути, созданные baker-ом;
- `changed` — записанный изменившийся контент;
- `unchanged` — byte-identical результат с обновлённым timestamp.

Raw-поля `checkCalls`, `scheduledCheckCalls`, `upToDateCheckCalls`, `submitCalls`, `submittedBytesAcrossCalls` сохраняются, потому что один путь может проверяться или подаваться несколько раз. Группы files/bytes включают распределение по extensions и 25 крупнейших путей. `details.counters` и `details.histograms` хранят domain-specific измерения, не меняя общей схемы.

### Статистика Image и sprite mesh

`ImageBaker` добавляет counters collections, directions, frame slots, unique frames, shared references и histogram форматов. Геометрия находится в `details.spriteMesh` как в агрегированном `Image`, так и в per-pack entry.

`settings` фиксирует effective `Enabled`, `AlphaThreshold`, `MaxTriangles`, `AreaSavingsWeight`, внутренние base dilation и maximum padding. Per-frame diagnostics отдельно хранят фактические dilation и simplification tolerance выбранного candidate.

`frames` разделяет уникальные сериализованные кадры и shared animation references. Проценты `mesh`, `quad`, `empty` используют только unique non-shared frames. Histogram triangles сообщает доли относительно meshes и unique frames, vertex histogram — относительно mesh frames. Отдельно считаются source-alpha и dilated connected components, selection tolerance и actual dilation.

`selectionOrigins` различает `greedy_whole`, `greedy_components`, `clustered_components`, `enclosing_triangle`, `enclosing_quad`, `detailed_constrained`, `detailed_simplified`, `detailed_expanded`. `quadReasons` различает `disabled`, `zero_dimensions`, `dilation_fills_frame`, `contour_extraction_failed`, `no_valid_candidate`, `score_preferred_quad`.

Для `score_preferred_quad` объект `bestRejectedCandidates` описывает лучший валидный candidate, проигравший quad: origin, triangles, score, tolerance и dilation; связанные vertices/area остаются в top-list row. `geometry` и `area` показывают цену дополнительных triangles и экономию прозрачных pixels, включая `breakEvenAreaSavingsWeight`.

`geometry` сравнивает фактические vertices/triangles с all-quad baseline, считая empty как нулевую геометрию. `area` хранит точные doubled areas, pixel/percentage views, original quad area, submitted geometry и visible pixels. `cropping` считает уменьшенный canvas и сэкономленные RGBA bytes, `padding` — расширение, added pixels/bytes, maximum и histogram. Эти величины накапливаются раздельно.

Отчёт содержит score ranges, fixed quad score, классификацию ресурса (`mesh_only`, `quad_only`, `empty_only`, `mixed`) и пять детерминированных top-25 списков:

- `largestMissedSavings` для retained quads с наибольшей невидимой частью исходного frame;
- `largestRejectedCandidateSavings` для проигравших candidates;
- `mostComplexMeshes` по triangles и vertices;
- `largestCroppingSavings` по удалённым serialized pixels;
- `largestPaddingOverhead` по добавленному canvas.

Строки списков содержат source/output path, direction, frame index, form, origin/reason, geometry, components, padding, tolerance/dilation, source/baked/visible areas, transparent potential, overhead, savings и score. Tie-breaking включает оба пути, direction и frame index, поэтому отчёт детерминирован при параллельном bake.

Во время output discovery resource packs обходятся в порядке конфигурации. Более поздний baker может читать объявленные output предыдущей зависимости. При совпадении logical output path поздняя регистрация заменяет раннюю; lookup также идёт от последнего pack к первому, реализуя overlay rule.

Discovery model-info регистрирует пути выходов без проверки содержимого кеша:
связанные описания того же baker-а могут ещё отсутствовать в индексе. Обычная
инкрементальная и отложенная выпечка сохраняет проверку зависимостей текстур
и отклоняет отсутствующие связанные описания и анимированные текстуры моделей.

## Проектирование resource pack в игре

`Settings.h/.cpp` определяют состояние `[ResourcePack]`: авторские `Name`, `InputDirs`, `InputFiles`, `IncludePatterns`, `ExcludePatterns`, `ServerOnly`, `ClientOnly`, `MapperOnly`, `Bakers` и вычисляемый `ConfigDir` объявившего файла. Имя обязательно; одновременно может быть истинным не более одного side-only флага; относительные inputs разрешаются от `ConfigDir`; порядок секций сохраняется.

Зрелые проекты и независимый TLA сходятся на следующих практиках. Это рекомендации, а не дополнительный синтаксис Engine:

- один pack имеет одну ясную ответственность и стабильное имя: metadata, scripts, texts, prototypes, maps, visual resources или sounds;
- `Bakers` содержит только преобразования, способные обработать этот pack;
- producer packs идут раньше consumers, а жёсткие зависимости получают разные orders; baker-ы одного order могут выполняться параллельно;
- `IncludePatterns`/`ExcludePatterns` отделяют templates, editor-only и private sources от runtime output;
- side-only флаг применяется лишь к действительно server/client/mapper ресурсу; pack без него доставляется server и client;
- обычный authored source задаётся через `InputDirs`, archives/data packs — через `InputFiles`; baked output не редактируется как исходник;
- после смены ревизии Engine, контракта baker-а, глобальных metadata или dependency graph выполняется force bake, если timestamp-инкрементальность не может доказать эквивалентность.

`Baking.IgnoreInputDirs` (`string[]`, по умолчанию пуст) исключает входные каталоги
из bake. `Settings.inc` описывает её как «Каталоги входов ресурсных пакетов,
исключаемые из всех пакетов относительно конфигурации, объявившей пакет; каждый
должен быть входом какого-либо пакета». Каждая запись разрешается от `ConfigDir` каждого pack и удаляет
совпадающую запись `InputDirs`; подкаталог другого перечисленного входа она не
отфильтровывает, поскольку входные каталоги монтируются рекурсивно. Задайте её в
поставочной sub-config, чтобы отдельный каталог, например тестовые скрипты, не
попал в поставляемые packs. Запись, не являющаяся входом ни одного pack, приводит
к сбою применения настроек с `SettingsException`, поэтому опечатка не отправит
каталог в поставку незаметно. Оба поведения закреплены в
`Source/Tests/Test_Settings.cpp`; настройка показана в
[Project Tests](../../how-to/project/project-tests.md#исключение-тестовых-исходников-из-поставляемых-пакетов).

`Baking.ExcludeContent` (`string[]`, по умолчанию пуст) выбирает контент профиля с точностью до файла. Каждая запись — resource glob (`*`, `**`, `?`), который сопоставляется с путём входного файла относительно `ConfigDir` объявившего pack, например `Maps/Dev/**` или `Quests/Test_*.foinfo`. Совпавший файл исключается из всех packs и всех сторон до запуска bakers, поэтому ни сервер, ни клиент не получают его outputs, а `Baking.FilterResources` отбрасывает ресурсы, на которые ссылался только он. Запись, не совпавшая ни с одним входным файлом, проваливает bake с `Excluded content pattern matches no resource pack input file`. После bakers `MasterBaker` проверяет, что оставшийся контент не зависит от исключённого: он называет каждый исключённый файл по stem, а каждую proto-секцию исключённого proto-файла — по `$Name`, разбивает каждую строку запечённых server proto и map packs по символам, кроме букв, цифр, `_`, `.`, `-` и `/`, и при совпадении токена с таким именем падает с `Included content references content the profile excludes`, записывая в лог ссылающийся pack и исключённый источник. Server packs несут каждую авторскую строку bake, включая server-only значения, поэтому видны и типизированные ссылки, и составные id. Строки, которые собирают скрипты, не видны и остаются заботой gameplay-тестов профиля. `BakerMasterExcludedContent` в `Source/Tests/Test_BakerSetup.cpp` закрепляет исключение, сбой несовпавшего шаблона и сбой замыкания. Бейкеры текстов читают то же исключённое содержимое: исходная запись, которую правила текстов проекта привязывают к исключённому прототипу, не попадает ни в один текстовый пакет без ошибки запекания, а фильтры текстов проекта получают исключённое содержимое с каждым записываемым пакетом; см. [Текст и локализация](../../how-to/content/text-and-localization.md#исключённое-содержимое-и-фильтры-текстов).

Точный синтаксис и precedence описаны в [Configure a Game Project](../../how-to/build/project-configuration.md), а порядок generated sources и восстановление — в [Generated Content Workflow](../../how-to/build/generated-content.md).

## Встроенные baker-ы

`BaseBaker::SetupBakers()` регистрирует следующие реализации:

| Имя в конфигурации | Класс | Порядок | Доступность |
| --- | --- | ---: | --- |
| `Metadata` | `MetadataBaker` | 1 | всегда |
| `Config` | `ConfigBaker` | 2 | всегда |
| `ClientConfig` | `ClientConfigBaker` | 2 | полные клиентские конфигурационные выходы |
| `RawCopy` | `RawCopyBaker` | 4 | всегда |
| `Audio` | `AudioBaker` | 4 | всегда |
| `Image` | `ImageBaker` | 4 | всегда |
| `SpriteGeometry` | `SpriteGeometryBaker` | 4 | всегда |
| `Effect` | `EffectBaker` | 4 | всегда |
| `Text` | `TextBaker` | 4 | всегда |
| `ModelMesh` | `ModelMeshBaker` | 4 | `FO_ENABLE_3D` |
| `Managed` | `ManagedScriptBaker` | 3 | `FO_MANAGED_SCRIPTING` |
| `NativeScript` | `NativeScriptBaker` | 3 | `FO_NATIVE_SCRIPTING` |
| `AngelScript` | `AngelScriptBaker` | 4 | `FO_ANGELSCRIPT_SCRIPTING` |
| `Particle` | `ParticleBaker` | 5 | всегда; backend зависит от build options |
| `ProtoText` | `ProtoTextBaker` | 6 | всегда |
| `ModelInfo` | `ModelInfoBaker` | 6 | `FO_ENABLE_3D` |
| `Proto` | `ProtoBaker` | 7 | всегда |
| `Map` | `MapBaker` | 8 | всегда |

Цепочка particle/model/prototype/map намеренно использует orders `5`, `6`, `7`, `8`. Baker-ы одного order могут идти параллельно и не должны читать output друг друга. Поведение конкретного asset type выводится из класса baker-а и его тестов, а не из одного расширения файла.

`ClientConfigBaker` наследует алгоритм и порядок выпечки у `ConfigBaker`;
оба класса находятся в модуле `ConfigBaker.h/.cpp`.
Он владеет именем `ClientConfig` и пишет полные клиентские конфиги.
Когда оба пекаря объявлены в одном пакете, `ConfigBaker` оставляет клиентские файлы
для `ClientConfigBaker`: прежние имена выходов сохраняются без дублирующих компактных
профилей. Обычный `Bakers=Config` сохраняет серверные и клиентские выходы.
Упаковка единожды выбирает существующий субконфиг для native-встраивания и ресурсов.
Архив общего пакета `Metadata` (`Bakers=Metadata Config ClientConfig`) сохраняет
все обычные metadata/sidecar-файлы пакета и только выбранный `.fomain-client` или
`.fomain-server`; все субконфиги сохраняются в выходах выпечки. Серверная поставка
содержит отдельные серверный и клиентский пакеты для запуска и раздачи.

### Ошибки преобразования изображений

При ошибке image conversion диагностика указывает путь исходного ресурса вместе
с причиной. Baker по-прежнему дожидается всех запланированных conversions;
любая ошибка завершает pack с отказом, а не разрешает неполный output.

### Индекс геометрии спрайтов

`SpriteGeometryBaker` (имя в конфигурации `SpriteGeometry`, порядок 4)
превращает боксы объектов из дескрипторов `.fofrm` в данные размещения, чтобы
сервер, клиент и Mapper выводили один и тот же футпринт карты без декодирования
пикселей. Его может выбрать любой пак; поведение не ветвится по `PackName`.
Baker разбирает каждый `.fofrm` своего пака и пропускает дескрипторы без `GeometryBox`; yaw
бокса, если он задан, прибавляется к углу каждой секции.
Для каждой секции `[DirAngle N]` он ищет сдвиги основания бокса внутри исходной
клетки относительно главного гекса: центр клетки, её вершины, середины рёбер,
общих с соседом, и сетку с шагом в одну восьмую `GameSettings::MAP_HEX_WIDTH`.
Для одного сдвига он измеряет долю каждой ближней клетки, покрытую основанием.
Исходный гекс занимается всегда, каково бы ни было покрытие; любая другая клетка
занимается, когда покрыто не менее `Baking.FootprintCoverage` процентов (по
умолчанию `50`, допустимо `1..100`, иное значение завершает бейк ошибкой). Сдвиг
подходит, только когда занятые клетки связны. Среди подходящих сдвигов побеждает
тот, у которого наибольшее пересечение к объединению основания и занятых клеток,
затем наибольший запас от порога покрытия у самой спорной задетой основанием
клетки, затем кратчайший сдвиг и, наконец, более ранний кандидат. Каждый
критерий оставляет все сдвиги в пределах своего допуска от лучшего значения,
`0.0001` для двух отношений и `0.001` наземной единицы для длины сдвига, поэтому
почти равные сдвиги переходят к следующему критерию, а выбор не зависит от
порядка сравнения. Дескриптор без подходящего сдвига завершает бейк ошибкой.

Результат — один индекс `SpriteGeometry/<PackName>.foinfo` на пак, по секции на
дескриптор с боксом; секция названа путём ресурса, секции отсортированы по этому
пути. Секция хранит `SourcePath`, `GeometryVersion` (сейчас `1`),
`FootprintCoverage`, `GeometryBox` и параллельные массивы по углам в порядке возрастания.
`GeometryBox` — это `Width Depth Height`, за которыми идёт нормализованный `Yaw`, только когда
он не равен `0`; поэтому индекс боксов без yaw совпадает с записанным до появления
yaw, а читатель принимает обе формы. Основание каждого угла повёрнуто на угол плюс
yaw бокса. `DirAngles`, `GroundShifts` и `ScreenShifts` задают каждый угол и сдвиг бокса
относительно главного гекса в наземных единицах и в пикселях спрайта.
`LineCounts` и `Lines` несут `MultihexLines` угла — футпринт относительно главного
гекса. `StripCounts`, `StripCuts` и `StripHexes` описывают вертикальные экранные
полосы и гекс футпринта каждой полосы. `StripCuts` — возрастающие экранные
смещения по X от центра главного гекса, а `StripHexes` индексируют обход первого
посещения `Lines` от главного гекса, чей индекс равен `0`. Клиент читает их через
`ItemFootprint::GetStrips`, чтобы рисовать стоящий предмет отсечёнными полосами, как
описывает [руководство по рендерингу](../rendering/index.md#полосы-предметов-с-геометрией-спрайта).
Пак без дескрипторов с боксом публикует пустой индекс. Запись и чтение отклоняют
направление в `Lines`, не меньшее `GameSettings::MAP_DIR_COUNT`, и значение
`StripHexes`, не меньшее длины этого обхода: числа различных гексов, которые
проходят линии, считая главный гекс и гексы, оставленные размещением за краем
карты.

Инкрементальное правило перезаписывает индекс, когда любой `.fofrm` пака новее его.
Оно также перезаписывает индекс, когда прежний записан для другой `GeometryVersion`
или другого `Baking.FootprintCoverage`, либо когда набор дескрипторов с боксом
изменился, поэтому смена настройки или удалённый `GeometryBox` не оставляют устаревшую
геометрию рядом со спрайтом. Отчёт бейка считает `spriteGeometries` и
`spriteGeometryAngles`.

`EngineMetadata` при старте читает все смонтированные `SpriteGeometry/*.foinfo`
и индексирует записи по имени ресурса, как индексы анимации. Если один ресурс
есть в нескольких паках, побеждает последний смонтированный (с наивысшим
приоритетом) пак, как для `SpriteInfo`. Геометрия лишь описывает спрайт, поэтому
ставьте пак с этим baker на каждую runtime-сторону, которой она нужна: сервер
для футпринтов, блокировки и дистанций, клиент для выбора угла и того же
футпринта и Mapper. Индекс может прийти из отдельного пака над теми же входами,
как `ModelInfo`, но он должен быть на каждой стороне, загружающей `.fofrm` с
боксом: без индекса загрузчик читает спрайт целиком, поэтому число углов, не
равное `1` или `GameSettings::MAP_DIR_COUNT`, падает при загрузке с
`Sprite file direction count is unsupported`, а ровно
`GameSettings::MAP_DIR_COUNT` углов молча загружается как hex-направления. Все
стороны должны загружать индексы одного бейка: футпринт, посчитанный по разным
данным, рассинхронизирует блокировку сервера и клиента. Загрузка отклоняет
индекс с неподдерживаемой `GeometryVersion`, поэтому смена layout требует
совпадающих бинарников и полного перебейка. Как разрешается футпринт, см. в
[картах и движении](../../explanation/maps-and-movement.md#направление-и-футпринт-предмета),
клиентскую сторону — в
[руководстве по рендерингу](../rendering/index.md#загрузка-одного-угла-спрайта).

### Общие metadata анимации

`AnimationInfo` объединяет `SpriteInfo` для 2D frame count/duration/directions/bounds и, при `FO_ENABLE_3D`, `ModelAnimationInfo` для model/animation AABB и typed durations. `ReadSpriteResource` заполняет sprite payload из baked header/table. Для запросов без загрузки pixels `ImageBaker` пишет компактный index версии 2 `SpriteInfo/<PackName>.foinfo` для каждого pack.

Index объединяет опубликованные корни: у направлений отдельные counts, у кадров durations. Пак без корней публикует пустой index до запуска зависимых bakers. Удаление последнего корня не оставляет устаревшие метаданные текстур доступными до финальной очистки выходов. Пустой index регистрируется со временем записи `NO_SOURCES_INPUT_WRITE_TIME`, наименьшим допустимым, потому что `BakerDataSource` отвергает `0` как недоступное время записи. Успешные dependency snapshots сохраняют полные entries; full/lazy baking восстанавливает отсутствующий index без декодирования неизменённых pixels. Поглощённые входы и промежуточные FOFRM исключены. Pack-local outputs отделены от cross-pack winners. Смена sprite schema требует согласованных бинарников и полной выпечки. `ReadAnimationInfo` загружает 2D indexes во всех builds, добавляет `ModelAnimationInfo.foinfo` в 3D и объединяет их по resource name в `EngineMetadata`.

`ModelInfoBaker` пишет model descriptions и companion `ModelAnimationInfo.foinfo` версии 2. Контракт включает:

- aggregate `ModelBoundsMin*`/`ModelBoundsMax*` по всем animation envelopes либо static geometry при отсутствии mappings;
- deterministic `ViewBoundsMin*`/`ViewBoundsMax*`: сначала пара `Animation.PreviewStateAnim` / `Animation.PreviewActionAnim`, затем первая валидная animation или static fallback;
- `BoundsStateAnimations`/`BoundsActionAnimations` и parallel min/max arrays для отдельных animation AABB.

Bounds строятся по каждому animation key, midpoint между соседними keys и сетке
60 Hz. Общий timeline не пропускает экстремум быстрой дуги и остаётся
детерминированным независимо от camera, projection factor, model-sprite
resolution и renderer backend.

`Baking.PreciseModelBounds` выбирает измерение geometry в каждом sample:

- `true` использует `ModelBoundsMeasurement::PerVertex` и преобразует каждую
  skinned vertex. `PublicGame` включает этот exact mode для shipped resources;
- `false` (default) использует `PerBoneEnvelope` и преобразует один заранее
  подготовленный envelope box на bone slot. Blended vertices являются convex
  combinations transformed bone positions, поэтому union может только
  увеличить envelope, но не обрезать exact geometry. Это conservative fast path
  для локальных рабочих bakes.

`ModelBoundsSampler` один раз подготавливает model hierarchy, mesh selection и
per-bone envelopes, после чего обрабатывает все clips из этого immutable plan.
Bounds attachments переиспользуют один sampled bone track на clip и bone вместо
повторного обхода parent hierarchy для каждого attachment. Sections model
descriptions строятся независимо и объединяются в sorted source order.

Каждый binary description link также содержит явный geometry discriminator:
non-particle child links несут обязательный aggregate root-space AABB и затем
`(state, action, AABB)` bounds каждого mapped parent clip; default link и
particle links не имеют geometry payload. Несколько state/action pairs,
использующих один sampled clip, ссылаются на его общий box. Invalid flags,
missing child bounds, неизвестные animation pairs и degenerate AABB отклоняются.
Missing/invalid aggregate или animation bounds являются bake error. Loader
строго проверяет version, required bounds и parallel arrays. Duration и bounds groups независимы: aliases могут
создать duration-only keys, а raw `.fo3d` — bounds-only keys. Static section
может не иметь обеих групп, но companion без model sections malformed.

Runtime объединяет active-animation bounds с bounds выбранных links. Для direct
child клиент выбирает link boxes, соответствующие active clips parent rig, и
использует aggregate envelope, когда matching clip не активен. Nested links
сохраняют собственный aggregate envelope, поскольку их clip indexes принадлежат
другому rig. Клиент проецирует только эти corners вместо обхода и skinning
combined-mesh vertices. Live particle bounds всё ещё могут расширить scratch
frame и вызвать rerender.

`ModelBounds` владеет finite/ordered AABB, point/bounds accumulation, transformed eight corners и guard `max(0.01, maxAbs * 0.001)`. `ModelBoundsCalculator` только читает baked data и sampling geometry. При отключении всех base meshes baker повторяет расчёт на unfiltered model; реально пустая/invalid geometry остаётся ошибкой.

`DrawSize` и `ViewSize` больше не входят в `.fo3d`; `ModelInfoBaker` отклоняет их. Incremental timestamp companion охватывает все inputs pack, включая animation FBX. Отчёт фиксирует model sections, bounds, durations, selected idle/fallback, cache/calculator counts и histogram maximum-axis extent. Individual descriptions проверяются до aggregate companion.

Companion хранит effective `(state, action)` durations после `AnimSpeed` и one-step aliases. Любой pack может выбрать `ModelInfo`; ветвления по `PackName` нет. `EngineMetadata` регистрирует records и hashes при startup. Скрипт `Game.GetModelAnimDuration` возвращает `timespan` либо zero при отсутствии resource/model/tuple. Внутренний config format не должен разбираться кодом проекта.

Direct3D использует запечённый `-dxbc`, полученный из HLSL SPIRV-Cross через
vendored vkd3d-shader, а не компилирует HLSL в runtime. Опциональный
`Baking.Direct3DLevel9Shaders` вызывает `Direct3DLevel9.cpp` и добавляет chunk
`Aon9` уровня 9.3 только к non-model effects. Неподдерживаемые конструкции
прерывают запекание. Renderer с 3D не использует устройство 9.3; уровни 9.1/9.2
не поддерживаются. См. [формат эффектов](../../how-to/content/effect-format.md#выходы-запекания).

## Архитектура запекания 3D-моделей

Model pipeline разделён на извлечение source, compatibility analysis, conversion, native wire contracts и два финальных baker-а:

| Модуль | Слой | Ответственность |
| --- | --- | --- |
| `ModelSourceLoader` | Tools | Backend-neutral skeleton/clip/TRS, import через `ufbx`, полная validation и per-bake single-flight `ModelSourceAssetCache`. |
| `ModelAnimationConverter` | Tools | Детерминированная canonical hierarchy, compatibility diagnostics, contributed joints/root aliases/parents и conversion через pinned Ozz offline. |
| `ModelAnimationData` | Common | Versioned little-endian LF envelopes и rig manifest: identity/signatures, skeleton, remaps, clips, presence/nearest data и state/action bindings. |
| `ModelMeshData` | Common | Passive mesh DTO, versioned `LFMODMSH` codec и structural validation без runtime animation. |
| `ModelMeshBaker` | Tools | Проверка и запись mesh-only hierarchy, bind, vertices, indices, influences и drawables. |
| `ModelInfoBaker` | Tools | Разрешение `.fo3d`, dependencies, source/compatibility/conversion и запись `LFMODINF`, обязательного rig payload и `ModelAnimationInfo.foinfo`. |

Основной поток: `FBX/.obj + .fo3d` -> `ModelSourceLoader` -> `ModelAnimationConverter` -> `ModelAnimationData` -> `ModelInfoBaker` -> `ModelInformation` / `ModelAnimation`. Mesh-поток идёт как `FBX/.obj` -> `ModelMeshBaker` -> `ModelMeshData` -> `ModelManager` / `ModelHierarchy`. Они встречаются в `ModelInformation`; clips и mutable poses не сериализуются в shared mesh hierarchy.

Форматы отдельных областей вынесены в самостоятельные владельцы:

- [Prototype Format](../../how-to/content/prototype-format.md) и его [reference](../../reference/prototype-format/index.md) — sections, identity, inheritance, properties, references, migrations;
- [Map Format](../../how-to/content/map-format.md) и его [reference](../../reference/map-format/index.md) — `.fomap`, placement ownership и coupled server/client blobs;
- [Model Format](../../how-to/content/model-format.md) — `.fo3d`, includes, layers, attachments, materials, cuts и composition;
- [Model Animation](../../how-to/content/model-animation.md) — tuples, `AnimSpeed`, aliases, durations и runtime lookup;
- [Text and Localization](../../how-to/content/text-and-localization.md) и [text reference](../../reference/text-format/index.md) — `.fotxt`, normalization, `$Text`, `Baking.ProtoTextPacks`, правила запекания текстов `TextBakingRules` и исходные записи, которые привязчик проекта привязывает к прототипам, а `ProtoTextBaker` объединяет с `$Text`;
- [Image and Sprite Formats](../../how-to/content/image-format.md) и [image reference](../../reference/image-format/index.md) — import, FOFRM, baked sprites, atlases и caches;
- [Sprite Root Motion](../../how-to/content/sprite-root-motion.md) - `Motion` и movement phase;
- [Particle Format](../../how-to/content/particle-format.md) и [particle reference](../../reference/particle-format/index.md) — SPARK/Effekseer;
- [Font Formats](../../how-to/content/font-format.md) и [font reference](../../reference/font-format/index.md) — TrueType-лица и layout;
- [Audio](../../how-to/content/audio.md), [audio reference](../../reference/audio/index.md), [Video](../../how-to/content/video.md), [video reference](../../reference/video/index.md) — audio baking и video raw-copy/runtime decoding;
- [Effect Format](../../how-to/content/effect-format.md) и [effect reference](../../reference/effect-format/index.md) — `.fofx`, SPIR-V и backend resources.

Audio имеет отдельный `AudioBaker`: PCM/IEEE-float `.wav` нормализуется в signed 16-bit PCM и кодируется в Vorbis, а `.ogg` проверяется и проходит без смены logical path. Runtime использует единый Vorbis decoder и не принимает legacy ACM. Video `.ogv` и TrueType-лица (`.ttf`) остаются raw-copy ресурсами; bitmap fonts преобразует в лица `BuildTools/bitmap_font_to_ttf.py` вне запекания. `EffectBaker` компилирует pass через glslang в native `-spv`, cross-compiled forms и opt-in SDL_GPU `-spv_sdl`/MSL. `[EffectInfo]` обслуживает GL/D3D/Vulkan, `[EffectInfoSdl]` хранит per-stage slots/counts; превышение 4 UBO или 16 samplers на stage, storage resources, duplicate/missing bindings и unused declarations являются hard errors.

`SpriteMesh.*` управляет polygonal sprite generation: `Enabled`, `AlphaThreshold`, `MaxTriangles`, `AreaSavingsWeight`. Все четыре значения объявляются проектом даже при disabled; threshold находится в `0..254`, triangle budget положителен, weight finite и non-negative. `SpriteMeshing` владеет mask/contours/candidates/triangulation/validation/scoring, а `ImageBaker` — decode, animation/shared frames, padding/cropping, serialization и report.

Внутренняя геометрическая политика использует one-pixel guard и до 20 pixels temporary padding. После выбора vertices определяют минимальный cropped canvas, offsets корректируются, а `AtlasSprite` восстанавливает logical size/anchor и UV. Quad/empty не crop/pad. Profitability всегда считается относительно original unpadded frame; один maximal-canvas search не может искусственно создать экономию.

Enclosing candidates строятся для каждого reachable triangle count до `MaxTriangles`: greedy reduction, bounded deterministic beam, exhaustive minimum-area triangle/parallelogram. Для нескольких contours рассматриваются individual и clustered partitions с bounded dynamic program. Candidate обязан покрывать весь hull/mask и не пересекать соседний local primitive. Score равен `savedFrameAreaRatio * AreaSavingsWeight - triangleCount`, quad score равен `-2`; при равенстве выигрывает меньшая area.

Detailed path трассирует pixel-cell boundaries, сохраняет islands/holes и перебирает deterministic simplification tolerances. Clipper2 нормализует/offset-ит paths, union с exact source запрещает потерю visible pixels, intersection с raster-dilated region ограничивает bridges. Supporting lines и constrained cleanup не режут stair-step corners; Earcut только triangulates outer rings/holes. Constrained, simplified и expanded families конкурируют независимо и проходят весь bounded ladder.

Coverage проверяется по полной unit-square area каждого visible pixel, а не несколькими samples. Constrained overdraw ограничен guard, cleanup и integer rounding; expanded/enclosing candidates оплачивают actual area через score. Failure reasons разделяют contour, offset, vertex limit, triangulation, area, coverage и tolerance. Empty mask даёт empty geometry, unsafe/unprofitable/oversized — quad. Delaunay refinement не применяется из-за отсутствия выгоды по count/area и bit-identical гарантии.

Baked sprite records хранят count/total по направлениям, duration, int32 placement и int16 движение по логическим кадрам. Shared объединяет только pixels/geometry; concrete хранит RGBA и mesh kind. `SpriteResource` является единственным строгим codec для client, particle editor и server-side image loader. Decoder проверяет exact slice consumption, footer, counts, indices, bounds и shared references. Mesh хранит fixed-width coordinates/indices, original logical size и cropped origin, который может быть negative. Runtime legacy fallback отсутствует. Plain rectangular consumers восстанавливают original canvas; font sheets загружаются через `ResourceManager::LoadSpriteAsQuad`. Изменение схемы требует полного согласованного rebake.

`MapBaker` пишет отдельные server/client blobs. Client blob содержит видимые static items, а его hash dictionary — лишь строки их client properties. Скрытые static items, существа, dynamic items и `Server` values остаются в server blob вместе со строками; значение, пришедшее клиенту в синхронизируемых данных, приносит свою строку с собой ([доставка хешированных строк](../authority-and-networking/index.md#доставка-хешированных-строк)).

`ProtoBaker` запекает каждую сторону по её собственным metadata: `fopro-bin-client` содержит строки только значений свойств клиентской стороны, а устаревший client pack пересобирается без разбора server side. Native-секция `ClientPackLeavesOutStringsOfServerOnlyProperties` и проверки `BakesCrittersAndStaticItems` у `MapBaker` закрепляют эти границы на настоящих output tables. После обновления baker пересоздайте затронутые prototype/map outputs: неизменные source timestamps не доказывают, что старый output уже не содержит серверных строк.

Оба blob начинаются с `BAKED_MAP_FILE_MAGIC` и
`BAKED_MAP_FILE_VERSION` из `Source/Common/MapLoader.h`.
`MapLoader::ReadBakedFileHeader` проверяет header до чтения payload в
`MapManager::LoadStaticMaps` или `MapView::StartStaticDataLoading`. Hash table использует
парный контракт `data_writer::write_string` / `data_reader::read_string`, а каждый
последующий count или byte size проверяется через
`data_reader::verify_payload_count` до allocation или loop. Поэтому отсутствующие,
устаревшие, обрезанные или повреждённые данные вызывают
`DataReadingException`, а не интерпретируются как counts элементов. При
изменении layout увеличьте `BAKED_MAP_FILE_VERSION` и в том же изменении
запустите `ForceBakeResources`: timestamps исходников не доказывают, что
существующий output использует текущий layout.

`ParticleBaker` обрабатывает `.spark` -> `.spk` при `FO_SPARK_PARTICLES` и `.efkproj` -> `.efk` при `FO_EFFEKSEER_PARTICLES`; обе options по умолчанию `OFF`. SPARK XML загружается с `SparkQuadRenderer`, texture paths разрешаются относительно source и не могут выходить из него. Unknown types, malformed XML, authored `.spk` и binary-save failure являются hard errors. Client и baker используют один `SparkExtension.cpp` через `ClientLib`; binary loader ограничивает payload, object/attribute counts, reads, signatures и typed references.

Effekseer source должен быть on-disk XML проекта Editor 1.80.5, version 3. Native `EffekseerCompiler` выдаёт `SKFE` bytes и dependencies, которые проверяются pinned C++ Core. Compiler входит в `BakerLib`, но не в production client; Mapper использует тот же on-demand path, Web получает заранее baked `.efk`.

Dependency snapshot хранится в `<BakeOutput>/.baker-cache/Effekseer/<pack>/<output>.deps` и включает path/size/write time проекта и каждого dependency. Он привязан к выбранному physical source, корректно работает с overlays и dirties только ссылающиеся effects. Missing/stale snapshot повторно анализирует project; stale physical output удаляется только для соответствующего effect. `.efkmodel` является runtime dependency и доставляется обычным raw-copy policy. Authored `.efk` запрещён, изменение compiler требует force bake.

`LFMODMSH` schema `1` с flags `0` или `1` содержит mesh-only hierarchy/bind/drawables, но не clips/TRS. При флаге `1` после корневой кости для каждого drawable в прямом порядке обхода записаны два массива упрощённых индексов, каждый со своей длиной. Пустой массив означает переход к следующему более подробному уровню. Один codec используется baker/client, legacy headerless files, unknown schema/flags, truncation и trailing data отклоняются. Counts preflight-ятся до allocation; indices, palettes, weights, hierarchy depth (1024 joints total, 128 parent chain) и finite values строго проверяются.

`ModelMeshBaker` отклоняет mesh node с отрицательным determinant `geometry_to_world`. Такой node экспортирован с отрицательным scale: отражение меняет ориентацию поверхности, поэтому normals и winding треугольников расходятся с lighting и back-face culling. Baker не скрывает дефект source переворотом normals/winding; mirrored object нужно заморозить обратно к положительному scale в authoring tool.

`ModelInfoBaker` также проверяет масштаб модели по диапазону
`Baking.ModelAttachmentMinExtent` .. `Baking.ModelAttachmentMaxExtent`. Для
прямой ссылки `Attach` на bare `.fbx` проверяется maximum-axis extent статических
bounds. Для каждой секции `.fo3d` проверяется aggregate `ModelBounds`: union
animation envelopes либо static geometry, если mappings отсутствуют. Full bake
проверяет envelope при записи `ModelAnimationInfo.foinfo`, а targeted `.fo3d`
bake выполняет ту же проверку перед записью description. Token `.fo3d` `Scale`
не меняет baked envelope, поэтому root model в сантиметрах не освобождается от
проверки. Ошибка называет файл, измеренный extent и limit.

Baker не использует `AppRender::MAX_ATLAS_WIDTH` / `HEIGHT` build host как
контракт устройства. Portable layout math использует
`AppRender::MIN_ATLAS_SIZE / FRAME_SCALE`. Runtime preview zoom всё ещё может
увеличить допустимый envelope сверх `Render.ModelSpriteMaxTextureWidth` /
`Height`; `RefreshFrameLayout` ограничивает scratch texture и рисует с crop
вместо завершения процесса.

Schema 1 остаётся native-endian для little-endian targets; big-endian потребует новой схемы.

Перед записью `ModelMeshBaker` проверяет matrices, attributes, colors, weights/offsets и limits; top-four positive influences нормализуются и повторно проверяются. Ошибка всегда называет source/node/field/element/component, invalid values не clamp-ятся. После `ufbx_generate_indices` pinned meshoptimizer v1.3 (`9e1f07b159d3cb777f1c67ed31fc11fd117986f4`) выполняет vertex-cache и vertex-fetch reorder во временных buffers. Input/output ranges проверяются до commit; allocator использует `SafeAllocator`. Эти два прохода переставляют базовый поток без потерь. Затем для drawable хотя бы из 64 треугольников baker упрощает те же индексы в два дополнительных потока с целевыми долями 55% и 25% и пределами ошибки `0.015` и `0.035`. Открытые границы закреплены, вершины общие с базовым потоком. Поток, который не стал короче предыдущего, остаётся пустым. Потоки хранятся в schema `1` под флагом `1`, а их выбор описан в разделе о [качестве персонажей на карте](../../how-to/content/model-format.md#качество-персонажей-на-карте). Клиенту meshoptimizer для чтения не нужен. Overdraw, quantization, codecs, meshlets и packed layout требуют отдельной измеренной schema 2.

Animation extraction принадлежит `ModelSourceLoader`. Он извлекает skeleton/clips через `ufbx`, требует case-insensitive unique clip names, positive finite duration, valid hierarchy/output pairing, finite strictly ordered S/R/T keys, limits и normalized quaternions. `ModelSourceAssetCache` single-flight разделяет один parse или одно exception между parallel descriptions без удержания mutex во время FBX parsing.

`ModelAnimationConverter` создаёт deterministic parent-first canonical joints. Animation-only joints допустимы; duplicate names/hierarchies и incompatible parents — bake errors. Technical scene root может иметь пустое имя, остальные joints — нет. Разные root names нормализуются к base root. Rest-pose divergence является report-only: canonical rest берётся из base, animation-only rest identity, clip rest не заменяет fallback.

Key times могут лежать вне `[0,duration]`. Converter вычисляет endpoints `0`/`duration`, сохраняет interior keys и original duration, не растягивает и не clamp-ит take. Smooth quaternions subdivide-ятся с budget `0.05` degree для runtime parity `0.1`. Disabled interpolation требует shared cropped timeline и exact endpoint keys. Smooth track с первым key внутри `(0,duration]` отклоняется, если discontinuity нельзя выразить continuous interpolation.

Direct FBX attachment обязан быть rest-only; наличие clips требует `Attach ...fo3d`. External animation FBX обычно не содержит drawable geometry. Точное временное исключение `AllowAnimationGeometry <file>` допускается только для реально выбранного source с geometry; duplicates, stale/non-selected exceptions запрещены. Инвентарь ремонта конкретных assets принадлежит проекту.

Incremental invalidation `.fo3d` учитывает write time description/include graph и всех resolved `Model`, external `Anim`, `Attach` и `CutVolume`. Отсутствие файла `Model`, external `Anim` или напрямую присоединённого меша — hard error уже на этом этапе; дочерний `.fo3d` и файл cut volume проверяются при запекании описания. Animation-only FBX обязан rebuild-ить rig и `ModelAnimationInfo`, даже если mesh-only `LFMODMSH` не меняется.

Native animation использует `ozz-animation` 0.16.0, commit `6cbdc790123aa4731d82e255df187b3a8a808256`. LF envelope хранит little-endian magic/schema/kind/flags, rig/source/cache signatures, pinned revision, UTF-8 identity, length и FNV-1a hash. Flags schema 1 равны zero. Signatures являются deterministic invalidation inputs, не security identity. Перед codec создаётся private Ozz allocator поверх `SafeAllocator`; public API не раскрывает Ozz allocator.

Reader получает expected identity и до Ozz codec отклоняет mismatch, unknown kind, flags, truncation, trailing bytes и hash mismatch. FNV-1a обнаруживает accidental corruption, но не аутентифицирует pack. Attacker-writable packs должны проверяться вне model loader.

`ModelInfoBaker` строит canonical runtime skeleton, unique animations, remaps, presence masks и nearest timelines. Payload проходит write/read-back validation. Signed TRS допускает mirror через X scale и требует `T*R*S` round-trip с relative tolerance `1e-4`; shear, zero scale, invalid quaternion/ranges/durations/timepoints, более 1024 joints или 65535 timepoints и animated aliased roots запрещены. Missing base tracks заполняются canonical rest, animation-only — identity, presence byte остаётся zero.

Каждый `.fo3d` output начинается с `LFMODINF`, schema `6`, flags `0`, затем positional description и обязательный length-prefixed `LFOZZRIG` schema 2. Каждый geometry link несёт union AABB и счётный набор per-animation боксов с ключом `(StateAnim, ActionAnim)`, поэтому client берёт envelope активного клипа, а не union для любой позы. Описание также хранит IK-цепочки, сиденья и их IK-цели, рулевые кости, примитивы разрезов и кости отсечения. Любое изменение layout `LFMODINF` несовместимо: оно поднимает `MODEL_DESCRIPTION_SCHEMA_VERSION` тем же изменением, а новый runtime и полный rebake ресурсов поставляются вместе. Rig содержит signatures, skeleton, base remap, unique animation/remap pairs с авторскими событиями клипов и sorted `(StateAnim, ActionAnim) -> (clip index, reversed)`. Manifest повторяет source identity/signature и сверяет их с nested `LFOZZARC`. Counts/order/duplicates/bindings/remaps/consumption/tags/topology/rest/tracks/durations проверяются до публикации immutable `ModelInformation`. Unversioned descriptions не поддерживаются.

Generated Ozz rig является единственным production clip/pose payload. `ModelAnimationController` хранит LF timeline/events и Ozz clip metadata; sampling, blending, movement replacement, procedural rotations и local-to-model выполняются per-instance. Cross-model sharing или persisted cache требуют отдельного измеренного обоснования.

## Связь с компиляцией скриптов

Тот же `ScriptsAndBaking.cmake` создаёт соседние команды:

- `CompileAngelScript` запускает AS compiler проекта при `FO_ANGELSCRIPT_SCRIPTING`;
- `CompileManagedScripts` запускает standalone `ManagedScriptBaker` проекта после `CodeGeneration` при включённом `FO_MANAGED_SCRIPTING`. Он компилирует настроенные `.cs` inputs в assemblies resource-pack/target и генерирует поверхность `.gen.cs` (включая target manifest привязки `*Abi.gen.cs`), `.gen.csproj`, `.gen.sln`. Generated API files входят в freshness stamp assembly после генерации, поэтому generator-only change не может оставить ранее собранный DLL актуальным; подготовка runtime payload остаётся отдельной стадией packaging.

Каждая packed managed assembly, включая скопированные DLL package/project references, объявляется bake output. Актуальный target повторно заявляет assemblies, которые прежде поставил из pack output; временный каталог MSBuild output внутри pack может быть удалён outdated sweep и не является источником freshness. Dependency closure читает assembly identity и references через `Source/Scripting/Managed/ManagedAssemblyReferences.*`.

Это отдельные targets от resource baking, но они находятся в одном preparation stage, потому что generated/baked runtime inputs образуют общий build workflow.

У native C++ скриптов такой цели нет. При включённом `FO_NATIVE_SCRIPTING` их собирает `NativeScriptBaker` внутри bake:

1. Он собирает модули `.cppm` и `.ixx` своего pack и распределяет их по ролям. Pack без модулей ничего не пишет.
2. Он генерирует для каждой роли модуль `NativeApi`, входной файл и ключ входных данных, а также общий проект CMake в `NativeScript.GeneratedDir`.
3. Он собирает библиотеки только устаревших ролей. Роль берёт библиотеку из `NativeScript.PrebuiltDir`, если у той совпадает ключ входных данных.
4. Он записывает каждую библиотеку в `NativeScripts/` выходного каталога bake.

Библиотеки собираются только на хостах Windows, Linux и macOS. Модули, настройки, toolchain и упаковка описаны в разделе [Нативные скрипты C++](../../how-to/scripting/native-cpp.md).

## Какие тесты проверять

Focused coverage находится в `Source/Tests/`:

- `Test_BakerSetup.cpp`
- `Test_ConfigBaker.cpp`
- `Test_MetadataBaker.cpp`
- `Test_RawCopyBaker.cpp`
- `Test_AudioBaker.cpp`
- `Test_ImageBaker.cpp`
- `Test_EffectBaker.cpp`
- `Test_ProtoBaker.cpp`
- `Test_ProtoTextBaker.cpp`
- `Test_MapBaker.cpp`
- `Test_TextBaker.cpp`
- `Test_ModelBaker.cpp`
- `Test_ParticleBaker.cpp`
- `Test_ModelMeshData.cpp`
- `Test_ModelAnimationData.cpp`
- `Test_ModelAnimationConverter.cpp`
- `Test_ModelSkeletonCompatibility.cpp`
- `Test_ModelSourceLoader.cpp`
- `Test_OzzAnimation.cpp`
- `Test_AngelScriptBaker.cpp`
- `Test_ManagedScriptBaker.cpp`
- `Test_NativeScripting.cpp`

Выбирайте самый узкий тест, покрывающий изменённый baker. Сгенерированные проектом имена CMake targets следует узнавать из preset/build files проекта, а не фиксировать в Engine doc.

## Маршрутизация изменений

- Новый baker: изменить `Source/Tools/*Baker.*`, зарегистрировать в `BaseBaker::SetupBakers()` или `SetupBakersHook()`, добавить focused tests.
- Аргументы команд: обновить `ScriptsAndBaking.cmake`.
- Resource build hash: обновить `MasterBaker::BakeAllInternal` в `Source/Tools/Baker.cpp` и build tests; запись marker должна оставаться внутри output lock.
- Metadata: обновить `MetadataBaker.*` и [Generated API and Metadata](../../reference/metadata/index.md).
- Prototype: обновить `PrototypeFormatInterface.json`, [Prototype Format](../../how-to/content/prototype-format.md), model/reference, focused test и aggregate contract diff.
- Map: обновить `MapFormatInterface.json`, [Map Format](../../how-to/content/map-format.md), reference, focused/native tests и project rebake.
- Image/sprite: обновить `ImageFormatInterface.json`, [Image and Sprite Formats](../../how-to/content/image-format.md), tests, rebake и visible inspection.
- Fonts: обновить `FontFormatInterface.json`, [Font Formats](../../how-to/content/font-format.md), tests, rebake и typography inspection.
- Audio: обновить `AudioInterface.json`, [Audio](../../how-to/content/audio.md), tests, rebake и audible inspection на заявленных платформах.
- Video: обновить `VideoInterface.json`, [Video](../../how-to/content/video.md), tests, rebake и visible inspection.
- Effects: обновить `EffectFormatInterface.json`, [Effect Format](../../how-to/content/effect-format.md), tests, contract diff и visible backend scene.
- Для AngelScript bake обновить `AngelScriptBaker.*`, тесты AngelScript и [Scripting](../scripting-runtime/).
- Для Managed C# bake, generated project, assemblies или runtime payload обновить `ManagedScriptBaker.*`, [Скрипты Managed C#](../../how-to/scripting/managed-csharp.md), native/Python managed tests и затронутый package/platform route.
- Для сбора модулей native C++, генерируемых API и проекта, сборки библиотек или их ресурсов обновить `NativeScriptBaker.*`, [Нативные скрипты C++](../../how-to/scripting/native-cpp.md), `Test_NativeScripting.cpp` и затронутый package/platform route.

## Контрольный список проверки

1. Выполнить configure из корня встраивающего проекта.
2. Собрать baker application/library, если изменён соответствующий код.
3. Запустить focused native tests изменённого baker-а.
4. Выполнить `BakeResources`, когда важны incremental/cache/build-hash semantics.
5. После model source или Ozz conversion выполнить `ForceBakeResources`: это positive integration gate на реальных FBX проекта, а не только synthetic fixtures.
6. Рассматривать generated output только как результат, не как authored source.
7. При изменении responsibilities обновить этот документ и [BuildTools Pipeline](../../reference/cmake-and-buildtools/pipeline.md).

## Профили конфигурации

`Common.ResourcesPath` задаёт каталог приложения (default `Resources`). Server
package отделяет собственные паки в корне от клиентской раздачи в `Client`.
Config bakers опускают типизированные нули после проверки полноты авторского конфига.
Metadata Setting содержит только имя/тип. Перед раздачей профилей пересоберите
native-роли и выполните один согласованный rebake.

Config baker пишет два профиля для каждой роли и sub-config: `.fomain-server/client` содержит полную конфигурацию ресурсов; `.fomain-embedded-server/client` — только настройки движка и явно перечисленные `Baking.BootstrapGameSettings`. Оба содержат объявления resource packs и пропускают типизированные нули. Упаковщик встраивает меньший профиль в executable и runtime libraries, а полный выбранный профиль оставляет в Metadata. Настройки самой упаковки разрешаются из полного профиля. Отсутствие embedded-профиля прерывает упаковку; игровые значения вместо него не встраиваются. Startup по-прежнему применяет ровно один выбранный основной профиль.
