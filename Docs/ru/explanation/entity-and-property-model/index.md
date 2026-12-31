---
layout: default
title: Модель сущностей
locale: ru
document_id: entity-model
permalink: /Docs/ru/explanation/entity-and-property-model/
---
<!-- docs-translation: {"document_id":"entity-model","locale":"ru","source_path":"Docs/en/explanation/entity-and-property-model/index.md","source_sha256":"c872b1cacf61caa37e07abe1ee8a202b802af90ce55c2a825ac717eac5c6eecf"} -->
# Модель сущностей

Если вы выбираете между свойством, каталогом и отдельной сущностью, начните с [модели данных](choosing-a-representation.md). Выбрав сущность, определите для каждого свойства, [кто может читать и менять его](#runtime-свойств), [каким клиентам оно передаётся](../authority-and-networking/index.md#связь-с-состоянием-сущностей-и-свойств) и [что сохранится после перезапуска](../persistence/index.md#связь-с-состоянием-сущности).

При изменении движка проследите путь от метаданных через `Source/Common/EntityProperties.h` к `Properties`, обработчикам и сериализатору. [Гарантии при исключениях](../../contributing/coding-contracts/exception-safety.md) охватывают ошибки выделения памяти, уничтожение или перемещение сущностей в обработчиках жизненного цикла и проверки после изменения состояния.

## Модель владения

Движок владеет runtime-моделью сущностей и механикой метаданных и свойств. Встраиваемый игровой проект владеет конкретными файлами прототипов, идентификаторами контента, скриптами и игровыми правилами, которые используют эту механику.

Этот документ должен описывать только переиспользуемое поведение движка. Определения предметов, персонажей, карт и локаций конкретного проекта, а также заметки о балансе размещайте в документации встраиваемого проекта.

## Runtime-типы сущностей

`Source/Common/Entity.h` объявляет основную таксономию сущностей через аннотации `///@ ExportEntity`:

- `Game` - глобальная сущность состояния движка и игры.
- `Player` - контракт сущности и представления игрока.
- `Location` - сущность мировой локации с прототипами и временными событиями.
- `Map` - контракт сущности и представления карты с прототипами и временными событиями.
- `Critter` - сущность персонажа, NPC или тела игрока с прототипами и временными событиями.
- `Item` - контракт сущности и представления предмета с прототипами, статическими и абстрактными вариантами и временными событиями.

`EntityTypeDesc` хранит обнаруженные или сгенерированные метаданные каждого типа сущности:

- является ли тип экспортируемым или глобальным;
- поддерживает ли он прототипы, статические и абстрактные сущности либо holder entries;
- используемый типом `PropertyRegistrar`;
- экспортируемые методы и события;
- политику синхронизации и сохранения holder entry.

Поток генерации метаданных и регистрации описан в [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).

## Временное состояние переноса на сервере

Серверное readonly-свойство скриптов `Critter.MapTransfersLocked` вычисляется через
`Critter::IsMapTransfersLocked()` и не является хранимым, реплицируемым или сохраняемым свойством сущности.
Оно истинно, пока native-счётчик вложенных блокировок переноса ненулевой, в том числе после снятия
внутренней блокировки при ещё активном внешнем переносе. Чтение требует покрытия живого существа,
не изменяет счётчик и не приобретает покрытие.

Проверяйте текущее состояние под тем же покрытием непосредственно перед переносом.
После yield или освобождения покрытия наблюдение устаревает: заново проверяйте сущности и читайте свойство.
Getter не резервирует перенос и не заменяет native-защиту. Для отложенной операции освободите покрытие
перед ожиданием, чтобы внешний native-стек смог завершиться, затем заново проверьте всю операцию.

## Клиентские снимки прикреплений

Клиентские скрипты могут вызвать `Critter.GetAttachedCritterIds()` и скопировать ID из последнего полученного снимка прикреплений. ID остаётся в списке, когда его клиентская сущность существа не загружена, в том числе в представлении существа вне карты. Поэтому `Game.GetCritter(id)` может вернуть null для ID из снимка; `Game.GetCritters(...)` перечисляет загруженные представления и не заменяет этот список.

Возвращённый массив независим: его изменение не прикрепляет и не открепляет существ, а последующие обновления прикреплений не меняют ранее возвращённый массив. Пустой снимок возвращает пустой массив. API сохраняет полученный порядок и не выполняет поиск сущностей или дополнительный запрос серверу. Разделение прикреплённых существ на водителей, пассажиров и другие роли принадлежит встраивающему проекту.

Нативный владелец — `CritterView.GetAttachedCritters`; `Client_Critter_GetAttachedCritterIds` предоставляет копию его ID. `Player.Send_AddCritter` и `Player.Send_Attachments` передают существующий сетевой снимок. `ClientCritterAttachedIdsSnapshotIncludesUnloadedIdsAndSurvivesListChanges` проверяет незагруженные ID и независимость копий.

После восстановления прикреплений при переносе карты группа вне карты получает обновлённый снимок носителя. Доставка упорядочена с составом группы, идентичностью управляемого существа и поставленным в очередь контекстом карты соединения получателя. Клиент в bounded map view при возврате получает актуальную группу и снимки прикреплений, включая изменения за время просмотра. `CritterGlobalAttachmentSnapshotsReachOnlyTheirGroupOnce` проверяет настоящие пакеты, точные ID, отсоединение, границы группы, отсутствие дублей, просмотр/возврат, замену соединения и смену персонажа. См. [доставку прикреплений вне карты](../authority-and-networking/index.md#доставка-прикреплений-вне-карты).

## Базовый класс сущности

`Entity` - общий базовый класс всех runtime-сущностей и сущностей-прототипов. Он владеет:

- экземпляром `Properties`;
- необязательными списками callback событий;
- необязательными данными временных событий;
- необязательными holder entries внутренних сущностей;
- флагами состояний destroying и destroyed;
- intrusive-подобным подсчётом ссылок через `AddRef()` / `Release()`.

Важные средства доступа и пути изменения включают:

- идентичность и тип: `GetName()`, `GetId()`, `IsGlobal()`, `GetTypeName()`, `GetTypeNamePlural()`;
- доступ к свойствам: `GetProperties()`, `GetPropertiesForEdit()`, `GetValueAsInt()`, `GetValueAsAny()`, `SetValueAsInt()`, `SetValueAsAny()`;
- raw snapshots данных: `StoreData()`, `RestoreData()`, `SetValueFromData()` (безусловное применение полученного по сети значения);
- состояние жизненного цикла: `IsDestroying()`, `IsDestroyed()`, `MarkAsDestroying()`, `MarkAsDestroyed()`, а у серверных сущностей ещё `IsUnloading()` и `MarkAsUnloading()`;
- граф владения: `AddInnerEntity()`, `RemoveInnerEntity()`, `ClearInnerEntities()`;
- отправку событий: `SubscribeEvent()`, `UnsubscribeEvent()`, `FireEvent()`.

Не обходите `Properties` при изменении состояния сущности. Callback свойств, overlay-данные, флаги синхронизации и сохранения и видимые скриптам средства доступа зависят от того, что изменение проходит через слой свойств.

## Сгенерированные обёртки свойств

`FO_ENTITY_PROPERTY(type, Name)` разворачивается в небольшой типизированный интерфейс:

- `GetPropertyName()` возвращает зарегистрированный `Property*` по сгенерированному индексу регистрации;
- `GetName()` читает типизированное значение из `Properties`;
- `SetName()` записывает значение через `Properties::SetValue()`;
- `IsNonEmptyName()` проверяет наличие raw-данных свойства.

Эти generated accessors являются `noexcept`; внутренняя validation доступа служит fatal tripwire, а не recoverable synchronization boundary. Доступ к owning entity должен быть уже доказан до чтения или записи свойства. Если проверка сработала, исправляйте caller, пропустивший синхронизацию, а не ослабляйте accessor.

Доказательство доступа к одной сущности не доказывает автоматически доступ к другой сущности, возвращённой из неё. В частности, `ServerEntity::GetParent()` проверяет child, но возвращает parent, который намеренно может быть uncovered, а lock дочерней сущности не покрывает её ancestor. Такой handle можно вернуть, но перед чтением свойств parent его доступ нужно проверить.

Item ownership resolvers являются эталонным шаблоном: пути, продолжающие обход ownership, доказывают каждого critter/container parent перед чтением `GetMapId()`, `GetHex()` или `Ownership`; пути, которые лишь возвращают `Item.GetMap()`, не добавляют validation, отклоняющую обычные map-owned items. Срабатывание accessor tripwire означает, что caller не предоставил нужное доказательство.

`Source/Common/EntityProperties.h` определяет сгенерированные классы-обёртки свойств:

- `GameProperties`
- `PlayerProperties`
- `ItemProperties`
- `CritterProperties`
- `MapProperties`
- `LocationProperties`

Сам `EntityProperties` добавляет общие persistent-поля:

- `CustomHolderId`
- `CustomHolderEntry`
- `ExplicitlyPersistent`

Сгенерированные классы-обёртки являются тонким слоем над `Properties`; фактическое хранение, сведения о типах, флаги синхронизации и сохранения, callback и решения о сериализации принадлежат `Property`, `Properties` и `PropertyRegistrar`.

Серверные AngelScript getters свойств копируют raw-данные невиртуальных свойств через `Properties::CopyRawData()` перед преобразованием в скриптовые значения. У `Properties` нет собственной блокировки: все чтения и записи хранилища, включая массовое восстановление и заимствованные raw-data spans, упорядочивает cover сущности-владельца. Setter и post-setter callback выполняются под тем же cover.

Свойства движка (`CoreProperty`) принимают только post-setters: движок записывает их вместе с производным состоянием движка, поэтому `Property::AddSetter` их отклоняет, а любая скриптовая реакция видит зафиксированное состояние. Свойства, объявленные проектом, сохраняют преобразующие setters.

Синхронизируемое свойство должно быть `Mutable` или свойством движка. Свойство движка, синхронизируемое без `Mutable`, например `Map.RemovedStaticItemIds`, пишет только native-код движка: скрипты его читают, а синхронизация и сохранение следуют объявленным флагам. Свойство, изменяемое клиентом, должно быть `Mutable`.

Типизированное и скриптовое присваивание свойств отклоняет не конечные floating-point leaves до записи, в том числе значения внутри массивов, структур и ключей или значений словарей. Та же проверка повторяется после того, как setter callback изменили raw-данные, а сериализация документа и текста отклоняет не конечные значения, если доверенное бинарное восстановление или native-код передали повреждённый payload.

Числовые metadata `Min = value` и `Max = value` применяются при каждой записи.
Регистрация принимает signed integer и конечные decimal literals только в
границах scalar base type свойства, запрещает повторные bounds, enum, compound
records, dictionaries и инвертированный диапазон. Для plain numeric array одна
граница применяется к каждому элементу. Assignment, raw restore,
text/document load и payload после setter clamp-ятся до сравнения с сохранённым
значением. Поэтому запись, полностью поглощённая диапазоном, не вызывает setter
или post-setter notification об изменении. Проверка finite выполняется до clamp:
NaN и infinity являются ошибкой, а не значениями для замены endpoint-ом.

Хранилище raw-данных свойств имеет естественное выравнивание: storage blob и буферы `PropertyRawData` начинаются с максимального выравнивания, регистрация layout структуры проверяет выравнивание смещений полей, а overlay/POD offsets следуют выравниванию данных каждого свойства. Поэтому readers свойств используют обычные типизированные загрузки без обходов unaligned access и runtime-проверок выравнивания; нарушение контракта обнаруживают sanitizer-сборки. Равенство raw payload проверяется побайтно (`memory::compare`): общая длина payload не повышает требования к его выравниванию.

Повторная запись того же значения скриптом ничего не делает. `Properties::SetValue` выполняет validation/clamping, сравнивает сохранённые bytes и при равенстве возвращается до setters, post-setters, persistence и client sync. Все scripting backends и `SetAsInt`/`SetAsAny` идут этим путём; повторное присваивание не может вызвать callback или resend. `SetValueFromData` безусловно применяет полученное по сети значение. У virtual property нет сохранённого значения для сравнения. Native typed writes для string/`any_t` и vectors также не сравнивают равенство; raw payload сравнивается побайтно, а native floating-point typed write использует `is_float_equal`.

Post-setters выполняются от последней регистрации к первой.

`Properties::SetValueFromData` принимает флаг `report_callback_errors`. По умолчанию он `false`: исключение из setter-а или post-setter-а уходит вызывающему, а следующие callback-и не выполняются. С `true` об исключении сообщается, значение сохраняется, остальные callback-и выполняются. Клиент передаёт `true` для свойства, полученного от сервера: сообщение уже прочитано целиком, а значением владеет сервер. Поэтому сбойный обработчик скрипта теряет только собственную реакцию, а не соединение и не чужие обработчики. Данные, которые не подходят свойству, отклоняются исключением при любом значении флага, и клиент закрывает соединение.

Компоненты группируют поля с точкой в существующем владельце, включая Critter и Location. См. [компоненты свойств](../../how-to/content/prototype-format.md#компоненты-свойств): маркеры, Managed-проверка наличия, наследование и миграция сохраняемых имён.

## Runtime свойств

В проекте запишите `///@ Property <Entity> <Side> <Type> <Name>`, затем укажите нужные флаги. Например, [счётчик посещений](../../how-to/mechanics/persistent-state.md) объявлен как `///@ Property Critter Common int32 VisitCount Mutable Persistent OwnerSync`. Каждый параметр отвечает на свой вопрос.

| Вопрос | Объявление и результат |
| --- | --- |
| Где доступно свойство? | Выберите `Server`, `Client` или `Common`. Клиент может прочитать данные общего прототипа, даже если сервер никогда не отправляет обновления свойства. |
| Откуда берётся значение? | Константу можно задать в прототипе. `Mutable` допускает изменение во время работы. Начальное значение временного изменяемого поля в тексте прототипа задать нельзя. Значение `Virtual` вычисляется. Такое свойство не принимает флаги сохранения и синхронизации, даже `NoSync`. |
| Кто получает изменения? | Для хранимого свойства `Common` с флагом `Mutable` обязателен ровно один режим — `NoSync` (независимые значения), `OwnerSync` или `PublicSync`. У свойств одной стороны все три режима запрещены. |
| Может ли клиент передать своё значение серверу? | По умолчанию синхронизируемыми значениями распоряжается сервер. Для `ModifiableByClient` требуется синхронизация, для `ModifiableByAnyClient` — `PublicSync`. В обоих случаях нужен `Mutable`. Если действие требует затрат или проверки прав, используйте [запрос с проверкой на сервере](../../how-to/mechanics/validated-action.md). |
| Может ли сервер сохранить значение? | Добавьте `Persistent` хранимому свойству `Mutable` на стороне `Server` или `Common`. Сама сущность тоже должна быть сохраняемой. |
| Может ли ссылка отсутствовать? | `Nullable` применим к ссылкам на прототипы или записи FixedType. |
| Хранит ли значение имя скриптовой функции? | Добавьте `ScriptFuncType = callback(<результат>, <аргументы>)` свойству `hstring` на стороне `Server` или `Common`. Тогда сборка серверных ресурсов отклонит имя, если функции с такой сигнатурой нет. См. [Init scripts](../../how-to/content/prototype-format.md#init-scripts). |

Сочетания проверяют `Source/Tools/MetadataBaker.cpp` и `PropertyRegistrar::RegisterProperty` в `Source/Common/Properties.cpp`. Нативные методы `IsServerOnly()`, `IsSynced()` и `IsTemporary()` описывают результат. Не переносите `ServerOnly`, `Synced` или `Temporary` в объявления: неизвестный флаг останавливает запекание метаданных с указанием файла и строки объявления. Собственные значения `CoreProperty` движок может сохранять или синхронизировать без права записи из скриптов.

В `Source/Common/Properties.h` регистратор отвечает за метаданные и размещение данных одного типа сущности. Каждый объект `Property` описывает поле и его обработчики. У каждой сущности есть своё хранилище `Properties`, которое может наследовать значения прототипа. Буфер `PropertyRawData` передаёт значение при преобразованиях и вызовах обработчиков.

Для хранения и обработки изменений действуют дополнительные правила.

- `NoDataBase` исключает свойство `Persistent` из базы данных сервера, сохраняя возможность указать его в тексте и на карте. При `FO_PERSISTENT_CRITTER_POSITION=OFF` (по умолчанию `ON`) генератор применяет этот флаг к свойствам существа с меткой `CritterPosition` — `Hex`, `HexOffset`, `Elevation` и `Dir`.
- `NoPostSetter` запрещает post-set callback: `Property::AddPostSetter` бросает `Property does not accept post-setters`, поэтому скрипты любого backend не могут подписаться на такое свойство. Свои callback, например сохранение и синхронизацию, движок добавляет с аргументом `ignore_restriction`. Флаг стоит на списках ID, которые движок записывает посреди собственных изменений: `Location.MapIds`, `Map.CritterIds`, `Map.ItemIds`, `Map.RemovedStaticItemIds`, `Critter.ItemIds`, `Item.InnerItemIds` и список `<Entry>Ids` пользовательской записи держателя.
- `Min` и `Max` задают включительный clamp range числового scalar или plain numeric array.

### Переименованные и удалённые поля

Сервер обновляет ключи документа по отдельности. Если в документе базы данных есть и текущее имя свойства верхнего уровня, и прежнее, `MigrateDocument` и `LoadFromDocument` выбирают текущее. Два старых имени одного свойства при отсутствии текущего ключа вызывают ошибку. Два имени, указывающих на одно поле внутри `RefType`, тоже недопустимы.

В старых документах могут быть неизвестные ключи. Загрузчик пропускает их, в том числе удалённые поля во вложенных значениях `RefType` и массивах. Устаревший ключ верхнего уровня может остаться в базе. При следующей записи всего значения `RefType` удалённые поля исчезают. Для авторских текстовых данных правила строже. `ApplyFromText()` отклоняет неизвестные имена и повторные указания одного свойства после разрешения имён. Старое имя с явным правилом `Remove` пропускается. Храните явные [правила переименования и удаления](../../how-to/project/data-migrations.md) для переноса значений и запрета повторного использования имён.

## Базовые свойства и overlays

Сущность может читать исходное значение из прототипа и хранить только отличия в отдельном слое (overlay). Если два экземпляра одного типа ведут себя по-разному, проверьте прототип, затем собственные простые и сложные данные экземпляра и его переопределения. При сравнении `CompareData()` может пропускать временные поля.

`StoreData(with_protected)` готовит сетевой снимок. В обоих вариантах кеша есть значения `PublicSync`. Только защищённый вариант включает `OwnerSync`. Фильтр использует `IsSynced()`, поэтому свойства одной стороны, `NoSync` и несинхронизируемые константы в снимок не входят. Для предметов этот фильтр применяется ещё до настройки спрайта. Обе стороны должны получать общие структурные данные из согласованных прототипов. При восстановлении `RemoveSyncedOverlayEntries()` позволяет заменить синхронизируемые переопределения, сохранив независимые локальные значения. См. тесты `PropertiesOverlayFiltersAndCopies` и `PropertiesOverlayPreservesUnsyncedLocalOverridesOnRestore` в `Source/Tests/Test_Properties.cpp`.

Overlays, производные от прототипов, лениво создают плотный индекс свойств: небольшие overlays используют линейный поиск по отсортированным entries, а `_overlayEntryIndex` строится только после достижения порогового количества overlay entries. Это не позволяет обычному overlay с малым числом entries выделять индекс размером со все зарегистрированные свойства, но сохраняет плотный lookup для крупных overlays.

Смещения overlay data имеют естественное выравнивание. Каждое свойство при регистрации получает внутреннее выравнивание данных (`Property::GetDataAlignment()`): простые значения и POD arrays используют наибольшую степень двойки, на которую делится размер base type, с ограничением `MAX_SERIALIZED_ALIGNMENT`; string arrays выравниваются по своим u32 prefixes, ref-type payloads по `MAX_SERIALIZED_ALIGNMENT`, dicts по наиболее строгому выравниванию ключа, значения и prefix, а одиночные strings остаются byte-aligned. `AllocOverlayData` сначала выполняет best-fit поиск по освобождённым holes и alignment paddings между существующими entries и только при отсутствии подходящего hole расширяет выровненный хвост overlay. `_overlayGarbageSize` точно учитывает байты внутри используемого диапазона, не принадлежащие ни одному entry, благодаря чему allocator пропускает поиск, если ни один hole заведомо не подходит. Рост capacity повторно оценивается после repack, поскольку перемещение entries переменного размера может сдвинуть конечный выровненный хвост за первоначально выбранную границу capacity. Repack и rebuild-from-full раскладывают данные entries в стабильном порядке убывания выравнивания, минимизируя padding: простые entries располагаются подряд, а complex payloads переменного размера могут оставлять небольшие выровненные gaps, учтённые как garbage. Основной POD block registrator выровнен конструктивно: offsets кратны размеру base type, а section bases кратны 8, поэтому `GetRawData()` всегда возвращает данные, выровненные для внутреннего layout независимо от backing storage.

Внутренняя структура complex raw data свойств также выровнена. Контракт layout определён в `Properties.h` и использует `alignment_for_size()`: внутри blob каждый fixed-size item размещается с естественным выравниванием - u32 length/count prefixes по 4, POD keys/values/element runs по наибольшей степени двойки, на которую делится их размер, с ограничением `MAX_SERIALIZED_ALIGNMENT`, вложенные ref-type payloads по `MAX_SERIALIZED_ALIGNMENT`, payload полей ref-blob по собственному data alignment поля. Байты strings не выравниваются, padding bytes равны нулю, после последнего item padding отсутствует, поэтому dict parsers по-прежнему завершаются при точном исчерпании буфера. Все blob codecs повторяют одни и те же шаги `align_up`: `PropertiesSerializer` для values/text, AngelScript marshaling в `AngelScriptHelpers.cpp`, `DynamicRefTypeInstance` в `ScriptSystem.cpp`, codec string array в `Properties.h` и inbound validator в `ClientDataValidation.cpp`, который дополнительно отклоняет ненулевой padding в недоверенных клиентских payloads. Поскольку начало blob выровнено storage-слоем, а внутренние элементы следуют контракту, fixed-size items можно читать и записывать прямым типизированным доступом. Изменение этого layout нарушает совместимость клиента и сервера: обновите compatibility version marker в `Common.h` и повторно запеките ресурсы.

`MAX_SERIALIZED_ALIGNMENT`, определённый в `BasicCore.h` и сейчас равный 8, ограничивает весь контракт. Это единая compile-time константа, а не platform-dependent `alignof(std::max_align_t)`, равный 16 на x64 из-за `long double` и 8 на wasm, чтобы serialized byte layout был одинаков на всех targets независимо от platform `max_align_t` или стандартного выравнивания `new`. Контракт корректен, только пока каждый serialized scalar leaf помещается в `MAX_SERIALIZED_ALIGNMENT`: layout позднее читает fixed-size items прямым типизированным доступом (`reinterpret_as<T>()`), поэтому over-aligned leaf привёл бы к misaligned load, то есть UB, sanitizer trap или hard fault на targets со строгим выравниванием. Это закреплено на этапе компиляции: fundamental integer/float leaves проверяются в `BasicCore.h`, hash leaf hashed string в `Properties.h`, а каждый типизированный accessor свойства (`GetValue`/`GetValueFast`/`SetValue`) при инстанцировании статически проверяет `alignof(T) <= MAX_SERIALIZED_ALIGNMENT`. Добавление over-aligned типа (`SIMD`, `__int128`, `long double`, `alignas(16)`) в любой serialized path приводит к ошибке сборки, а не к незаметному недовыравниванию. Текущая type grammar не может выразить такой leaf: primitives имеют размер не более 8 байт, `hstring` сериализуется как 64-bit hash, а structs состоят из этих элементов, поэтому `alignof(struct)` не превышает 8.

`StoreData(with_protected)` включает только свойства, для которых объявленный режим синхронизации задаёт `IsSynced()`: Common, Mutable или объявленное движком (`CoreProperty`), и PublicSync либо OwnerSync. Сам по себе Common определяет доступность на обеих сторонах, а не передачу по сети. OwnerSync требует `with_protected`; NoSync, неизменяемые Common, Server-only и Client-only исключены. Публичный и владельческий снимки используют два независимых слота кеша. Начальный снимок предмета применяет тот же фильтр до создания спрайта; несинхронизируемая структура должна совпадать благодаря общему прототипу.

## Прототипы

`Source/Common/EntityProtos.h` определяет сущности-прототипы:

- `ProtoEntity` - базовая сущность с `GetProtoId()` и `CollectionName`.
- `EntityWithProto` - mix-in для runtime-сущностей, хранящих ссылку на `ProtoEntity`.
- `ProtoItem`, `ProtoCritter`, `ProtoMap`, `ProtoLocation` - типизированные сущности-прототипы со сгенерированными обёртками свойств.
- `ProtoCustomEntity` - путь custom prototype entity.

`Source/Common/ProtoManager.*` владеет lookup и загрузкой прототипов:

- `GetProtoItem()`, `GetProtoCritter()`, `GetProtoMap()`, `GetProtoLocation()`;
- общими `GetProtoEntity(type, pid)` и `GetProtoEntities(type)`;
- `AddProto()` для добавления созданных прототипов;
- `LoadFromResources()` для загрузки baked или resource-backed данных прототипов.

Загрузка прототипов граничит с запеканием ресурсов. Синтаксис авторинга, идентичность, наследование, применимость встроенных свойств, ссылки и миграции описаны в [Формате прототипов](../../how-to/content/prototype-format.md) и сгенерированном [каталоге свойств](../../reference/prototype-format/properties.md). Оркестрация baker описана в [Baking Pipeline](../content-pipeline/baking.md).

## Внутренние сущности и holders

Сущности могут хранить другие сущности в именованных entries. Метаданные holder находятся в `EntityTypeDesc::HolderEntryDesc`:

- `TargetType` - тип сущности, который может храниться в entry;
- `Sync` - `NoSync`, `OwnerSync` или `PublicSync`;
- `Persistent` - участвует ли членство в holder в persistence.

`Persistent`-записи сохраняют потомков постоянных держателей или Game; остальные записи временные. Проверяйте потомков и связи через unload/load. Потомки Critter восстанавливаются до `OnCritterPreLoad`; игровые callbacks восстанавливают или завершают состояние.

Общие persistent-поля `CustomHolderId` и `CustomHolderEntry` позволяют custom entities записывать отношения holder. Custom-типы регистрируют все три общих поля под теми же индексами, что и экспортируемые типы, поэтому `MakePersistent()` записывает явное постоянство custom entity так же, как у любой другой сущности. `EntityManagerApi` предоставляет hooks создания, lookup и уничтожения custom entity:

- `CreateCustomInnerEntity()`
- `CreateCustomEntity()`
- `GetCustomEntity()`
- `DestroyEntity()`

Custom entity публикуется в глобальном registry только после полного связывания с holder. Оба пути публикации - `EntityManager::CreateCustomInnerEntity()` и путь загрузки inner entity - устанавливают parent link, `EntityLock` ближайшего holder либо lock движка для engine-held entries, а также `CustomHolderEntry` / `CustomHolderId` до вызова `RegisterCustomEntity()`. Регистрация проверяет именно эту связь и требует, чтобы текущий поток удерживал holder lock. Регистрация до связывания сделала бы сущность глобально доступной, пока у неё ещё нет lock.

Holder lock предоставляет инициатор публикации. Runtime-вызов `CreateCustomInnerEntity()` выполняется под подготовленным cover вызывающей стороны; для engine-held entry это скриптовый `Game.Lock()`. World loader захватывает каждую новую location, map, critter и item перед спуском в их inner entities. Singleton движка - единственный holder, существующий до загрузки, поэтому `EntityManager::LoadEntities()` самостоятельно захватывает singleton lock движка на время прохода engine-held inner entities и освобождает его перед восстановлением locations.

При изменении holder behavior проверяйте server/client entity managers и persistence paths вместе с `Entity.*`.

## События и временные события

`FO_ENTITY_EVENT(Name, Args...)` создаёт member `EntityEventWrapper`. Callback событий упорядочены по priority и возвращают `Entity::EventResult`:

- `ContinueChain`
- `StopChain`

Цепочку решает только callback с явным результатом: он останавливает её, вернув `StopChain` или бросив исключение. Callback, подписанный без него, всегда возвращает `ContinueChain`; `StopChain` от него `Entity::FireEvent` сообщает как нарушение контракта. Нативный подписчик, который запрещает событие, задаёт `EventCallbackData::HasExplicitResult`.

`EntityEventWrapper::Fire()` по-разному формирует native call data для global и non-global entities: для non-global event сущность добавляется первым аргументом.

`Entity::TimeEventData` хранит запланированные script callback, fire time, repeat duration и script data. Сущности с поддержкой временных событий объявляются флагом метаданных `HasTimeEvents` в аннотациях `ExportEntity`.

`TimeEventManager::CancelAllForEntity()` очищает runtime-состояние временных событий сущности до уведомления внешнего dispatcher. Стандартное исключение из одного cancellation hook регистрируется отдельно и не мешает оставшимся cancellation notifications; сама операция имеет `noexcept`, поэтому teardown не может завершиться с частично отправленными уведомлениями.

`StartTimeEvent()` отклоняет и destroyed, и destroying entities, поэтому finish или cancellation callback не могут повторно запланировать работу после начала уничтожения сущности.

Внешний dispatcher может измерять запланированную задержку по часам, которые идут не так, как engine frame clock, например когда `Common.DebugFrameTimeCapMs` ограничивает время кадра при работе под debugger или без сети. `TimeEventManager::FireAndAdvance()` повторно сверяет сохранённый engine-clock `FireTime` перед вызовом script; при раннем пробуждении dispatcher получает оставшуюся задержку, а callback остаётся запланированным.

## Снятие явного запроса persistence у critter

`Critter.ReleaseExplicitPersistence(Map map)` снимает явный запрос persistence
у critter с учётом его фактической текущей карты. Caller заранее покрывает
critter, переданную карту и всех persistent children. Метод проверяет, что карта
является текущим parent, `MapId` совпадает и карта содержит именно этот critter.
Он не приобретает недостающее cover, не перемещает сущность и не использует
fallback на глобальную карту.

На persistent-карте метод очищает только `ExplicitlyPersistent` у critter.
Тело и инвентарь сохраняют существующие записи базы данных и идентичности;
самостоятельные explicit-запросы потомков не меняются. На временной карте снятие
запроса использует существующую рекурсивную демоцию. Потомок с собственным
explicit-запросом запрещает такую демоцию до любых изменений. Семантика других
holder и `MakePersistent` остаётся прежней.

Возвращаемый тип — `void`: обычный возврат означает, что запрос снят либо уже
отсутствовал. Повторный вызов проверяет тот же граф сущностей и больше ничего
не меняет. Отказ по предусловию при неверной карте, отсутствии карты, неполном
cover или независимо persistent-потомке сохраняет флаги, membership и записи
базы данных.
Проверка предусловий предшествует записи флага. Обычные setter и post-setter
callback свойства сохраняются. После этой границы метод повторно проверяет
lifetime, cover, точное membership карты и самостоятельный intent потомков
до демоции. Callback может уничтожить или переместить сущность; последующее
исключение сигнализирует, что снятие не завершилось штатно, и сохраняет
корректное состояние, созданное callback. Это существующая lifecycle-гарантия
`Basic`, а не rollback. Только отказ по предусловию гарантирует отсутствие
изменений. Принадлежность запроса проверяет caller: Engine не определяет,
какая игровая подсистема его приобрела.

`CritterExplicitPersistenceRelease` в `Source/Tests/Test_EntityLifecycle.cpp`
проверяет реальное присутствие записей в базе данных и условия отказа.
`CritterExplicitPersistenceReleaseSurvivesHolderRestart` использует файловый
JSON holder в двух экземплярах сервера и проверяет исходные ID тела и предмета.
Отдельный `UnloadCritter` — другая операция: critter с одной лишь унаследованной
persistence получает явный запрос до того, как покинет карту.

## Связи сериализации

Состояние сущности сериализуется через данные свойств, а не ручным копированием полей сущности:

- raw binary snapshots свойств: `Entity::StoreData()` / `RestoreData()` и `Properties::StoreData()` / `RestoreData()`;
- полные данные свойств: `Properties::StoreAllData()` / `RestoreAllData()`;
- преобразование текста и документов: `Properties::SaveToText()`, `ApplyFromText()` и `PropertiesSerializer.*`.

При преобразовании числовых значений свойств из текста или документа serializer отклоняет значения, которые не помещаются в целевой primitive width, вместо переполнения или создания infinity.

Binary restore paths (`RestoreData`, `RestoreAllData`) также проверяют snapshot по layout registrator до копирования. Индексы свойств за пределами таблицы registrator, слишком крупные blocks и POD sections `(start_pos, len)` за пределами буфера отклоняются исключением, а не записываются. Повреждённый или враждебный snapshot закрывается с ошибкой вместо переполнения storage свойств.

Persistence backends хранят records `AnyData::Document`. Подробности database commit и recovery приведены в [сохранении данных](../persistence/).

## Проверяемые тесты

К соответствующим тестам относятся:

- `Source/Tests/Test_EntityLifecycle.cpp`
- `Source/Tests/Test_AngelScriptEntityLifecycle.cpp`
- `Source/Tests/Test_EntityProtos.cpp`
- `Source/Tests/Test_LocationAndEntityMgmt.cpp`
- `Source/Tests/Test_AngelScriptEntityOps.cpp`
- тесты свойств и метаданных, например `Test_Properties.cpp` и `Test_EngineMetadata.cpp`, если они присутствуют в checkout.

## Маршрутизация изменений

- Базовая сущность, события, holders и хранение временных событий: `Source/Common/Entity.*`.
- Сгенерированные классы-обёртки свойств: `Source/Common/EntityProperties.*`.
- Классы сущностей-прототипов: `Source/Common/EntityProtos.*`.
- Lookup и загрузка прототипов: `Source/Common/ProtoManager.*`.
- Хранение и флаги свойств: `Source/Common/Properties.*`.
- Преобразование свойств в документ и текст: `Source/Common/PropertiesSerializer.*`.
- Сгенерированные метаданные и регистрация: [GeneratedApiAndMetadata.md](../../reference/metadata/index.md).
- Persistence: [сохранение данных](../persistence/).
- Сетевая репликация и command buffers: [сеть и авторитетность](../authority-and-networking/).

## Checklist проверки

1. Соберите минимальную цель, компилирующую сгенерированный код сущностей и свойств.
2. Запустите тесты жизненного цикла сущностей и прототипов, относящиеся к изменённому типу.
3. Запустите тесты свойств и метаданных при изменении флагов свойств, регистрации или сериализации.
4. Для синхронизируемого свойства проверьте пути репликации клиента и сервера и обновите [сеть и авторитетность](../authority-and-networking/), если поведение изменилось.
5. Для persistent-свойства проверьте database save/load paths и обновите [сохранение данных](../persistence/), если поведение изменилось.
6. Для видимого скриптам свойства или метода проверьте сгенерированный script API и при необходимости обновите [Nullability.md](../../../Nullability.md).

## Перенос значений и переопределения на карте

Перенос значений использует `MigrationRule Property <Owner> Transform <Property> <Function>` для существующего Persistent-свойства. `PropertiesSerializer::MigrateDocument` подготавливает отделённые значения с неизменным исходным контекстом документа БД до загрузки свойств сущности; изменённые поля ставятся в очередь БД после завершения всех функций. Переименование имени использует `Property <Owner> Rename <Old> <New>` с существующим назначением. При наличии обоих ключей выигрывает текущее имя. См. [контракт Managed C#](../../how-to/scripting/managed-csharp.md#миграция-свойств-документа). Для удалённого свойства задайте `///@ MigrationRule Property Critter Remove MyPropOld` без замены. Финализация метаданных и bake отклоняют свойство, всё ещё объявленное под этим именем у того же владельца, включая поля RefType. Загрузка документа и текста свойств пропускает его старое значение; исторический ключ верхнего уровня может оставаться в БД. Правило сохраняется как постоянный запрет имени. Property и Proto имеют общую грамматику действий: Rename/Transform содержат пять частей, Remove — четыре; лишний аргумент Remove отклоняется.

AngelScript связывает те же правила с `T&inout` и `const DatabaseDocument&inout`; см. [его контракт миграций](../../how-to/scripting/style-and-refactoring.md#миграции-документов).

У динамических предметов карты нельзя переопределять сохраняемую конфигурацию Common или Client без существующего канала синхронизации. Проверка авторинга сравнивает эффективные значения с прототипом, включая ноль, false, пустые значения и неизменяемые игровые свойства без `Persistent`. См. [переопределения карты](../../how-to/content/map-format.md#переопределения-свойств).

Изменение `NoBlock`, `ShootThru` и `LightThru` предмета пересчитывает весь зарегистрированный клиентский контур, включая нерисуемые mesh-клетки и развёрнутые прототипные линии.
