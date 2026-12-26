---
title: Сгенерированный справочник API
document_id: generated-api-index
locale: ru
generated: true
---

<!-- docs-translation: {"document_id":"generated-api-index","locale":"ru","source_path":"Docs/en/reference/script-api/index.md","source_sha256":"8baeddfd372cd967a9b8f711bf66e1969b78df757beac1c455825ec4982cd813"} -->

# Сгенерированный справочник API

> Сгенерированный справочник. Не редактируйте эти страницы вручную. Данные берутся из [`Docs/generated/api.json`](../../../generated/api.json). Эту модель создаёт анализатор метаданных, который использует генератор кода движка.

Справочник охватывает объявления из области `engine-native-codegen`. Для проектов на движке этот API имеет статус `experimental`. Его состав привязан к конкретной ревизии. Совместимость с другими ревизиями не гарантируется.

| Справочник | Символы | Покрытие |
| --- | --- | --- |
| [Нативные методы скриптов](methods.md) | 1111 | Нативные методы, экспортированные в скрипты. |
| [Свойства сущностей](properties.md) | 127 | Сгенерированные контракты свойств сущностей. |
| [События движка](events.md) | 113 | События сервера, клиента, общей стороны и Mapper. |
| [Типы скриптов](types.md) | 953 | Сущности, перечисления, типы значений, ссылочные типы, поля и методы. |
| [Настройки движка](settings.md) | 341 | Настройки движка только для чтения, сгруппированные по областям. |
| [Правила миграции](migrations.md) | 26 | Правила миграции из нативных метаданных. |

## Как найти объявление

Выберите получателя и группу объявлений. В столбце **Runtime** нужной строки указаны роли, которым доступно объявление. Прочерк означает, что отдельной группы для этого получателя нет. Проверьте также столбец **Применимо к** у общих методов и привязки, сгенерированные для вашего проекта.

В разделе [Скрипты](../../explanation/scripting-runtime/) разобран поиск сущности на клиенте и сервере, а в разделе [Метаданные](../metadata/) описаны входные данные генератора кода.

| Получатель | Методы | События | Свойства |
| --- | --- | --- | --- |
| <code>Critter</code> | [client](methods.md#group-method-client-critter-9909bc1fac) · [server](methods.md#group-method-server-critter-bb0aa8e914) | [server](events.md#group-event-server-critter-ec6a771c23) | [Critter](properties.md#group-property-critter-b4b3d8927a) |
| <code>Entity</code> | [client](methods.md#group-method-client-entity-8ff5c6e040) · [server](methods.md#group-method-server-entity-31b2cd940a) | – | – |
| <code>Game</code> | [client](methods.md#group-method-client-game-4ce7d2e258) · [common](methods.md#group-method-common-game-ab04446c71) · [mapper](methods.md#group-method-mapper-game-3b7ef1648e) · [server](methods.md#group-method-server-game-cf0e9b0f11) | [client](events.md#group-event-client-game-dc8d6b5523) · [mapper](events.md#group-event-mapper-game-930de6f34a) · [server](events.md#group-event-server-game-c7d83d636e) | [Game](properties.md#group-property-game-1adbaba355) |
| <code>ImGui</code> | [client](methods.md#group-method-client-imgui-2791b47759) · [common](methods.md#group-method-common-imgui-fead77be1b) | – | [ImGui](properties.md#group-property-imgui-a04bb70dd6) |
| <code>Item</code> | [client](methods.md#group-method-client-item-47850c7f4b) · [server](methods.md#group-method-server-item-8d32c45fb2) | [server](events.md#group-event-server-item-72a74c2903) | [Item](properties.md#group-property-item-6022c89015) |
| <code>Location</code> | [server](methods.md#group-method-server-location-cc988b677b) | [server](events.md#group-event-server-location-7a8778e0e8) | [Location](properties.md#group-property-location-aae3079cab) |
| <code>Map</code> | [client](methods.md#group-method-client-map-12e72877b6) · [server](methods.md#group-method-server-map-e29496482a) | [server](events.md#group-event-server-map-2873173f4b) | [Map](properties.md#group-property-map-7690b48d24) |
| <code>Player</code> | [server](methods.md#group-method-server-player-35356f2433) | [server](events.md#group-event-server-player-e1c621f0ad) | [Player](properties.md#group-property-player-b180ec4f7a) |

## Качество модели

| Сигнал | Количество |
| --- | --- |
| Адресуемые символы | 2671 |
| Символы с описаниями | 2671 |
| Символы без описаний | 0 |
| Символы без указания источника | 14 |
| Исходные файлы метаданных | 44 |
| Явные объявления контракта | 21 |
| Явно классифицированные символы | 2671 |
| Неклассифицированные символы по умолчанию | 0 |

## Метки стабильности

| Метка | Символы |
| --- | --- |
| <code>experimental</code> | 2670 |
| <code>internal</code> | 1 |

## Контракт области

Весь набор символов имеет статус <code>experimental</code> с версии <code>2022.1.0.wip</code>. Объявление закрепляет 2671 стабильных идентификаторов и хеш SHA-256 <code>72c26346fc4de90dc09b98df8501d664d2de2e82fedd478156d01d6d35aa3ba4</code>. Добавление или удаление символа либо изменение идентификатора останавливает генерацию, пока владелец не проверит и не обновит оба значения.

API из области native-codegen доступен только для оценки. До появления поддерживаемых веток выпусков он привязан к конкретной ревизии.<br>Благодаря проверкам SymbolCount и InventorySha256 владелец должен рассмотреть каждое добавление или удаление символа и каждое изменение стабильного идентификатора.

Исходник контракта: [Source/Common/Common.h:15](https://github.com/cvet/fonline/blob/master/Source/Common/Common.h#L15)

## Область

Включено:

- объявленные в нативном коде перечисления, типы значений, ссылочные типы, сущности, свойства, методы и события для скриптов
- настройки движка, разобранные из `ExportSettings`
- нативные правила миграции
- заданные в исходниках API-контракты, разобранные из `ApiContract`

Исключено из текущей модели:

- метаданные скриптов игры, включая удалённые вызовы
- параметры CMake и команды этапов сборки
- интерфейсы командной строки BuildTools
- схемы пакетов и детали ABI нативных расширений

Команды CMake для проектов на движке описаны в отдельном [справочнике интерфейса CMake](../cmake/index.md).

Параметры командной строки BuildTools вынесены в [справочник, построенный по коду разбора аргументов](../buildtools/index.md).

Как движок читает объявления и содержимое пакетов, описано в [справочнике интерфейса пакетов](../packages/index.md).

Ссылки на исходники ведут в ветку `master`. В JSON записаны путь и номер строки на момент генерации. Привязка ссылок к конкретной ревизии пока только планируется.
