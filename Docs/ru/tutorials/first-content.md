---
layout: default
title: Первое изменение контента
locale: ru
document_id: first-content-tutorial
permalink: /Docs/ru/tutorials/first-content.html
---
<!-- docs-translation: {"document_id":"first-content-tutorial","locale":"ru","source_path":"Docs/en/tutorials/first-content.md","source_sha256":"c80273aa1ec65b1f6416c8ab4eaa8e5f6a8b04922603d7cc119a8f95c362f14d"} -->
# Первое изменение контента

Измените название предмета на двух языках, сохранив идентификатор и
серверный скрипт. Сначала пройдите урок [Первый игровой клиент](first-client.md)
и остановите оба запущенных вручную процесса. Все пути указаны относительно
корня проекта [Minimal Multiplayer](../../../Examples/MinimalMultiplayer/README.ru.md).

## Найдите исходники-владельцы

Проследите путь от названия на панели до исходного текста.

| Где искать | Что проверить |
|---|---|
| [`Scripts/Tutorial.fos`](../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos) | Сервер отправляет `SupplyPid` через `WorldReady`. Клиент вызывает `Game.GetText` с именем пакета `Items` и полученным идентификатором. |
| [`FOnlineMinimalMultiplayer.fomain`](../../../Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain) | В `Baking.ProtoTextPacks` задано соответствие `Item:Items`. Настройка `Baking.ClientTextCollections = Items` открывает коллекцию клиенту. Пакет `Texts` обрабатывает `Content` и `Maps` сборщиком `ProtoText`. |
| [`Content/StarterContent.fopro`](../../../Examples/MinimalMultiplayer/Content/StarterContent.fopro) | Оба названия заданы в прототипе `TutorialSupply`. Из этого же файла пакет `Protos` получает описание предмета. |

В [`Maps/TutorialMap.fomap`](../../../Examples/MinimalMultiplayer/Maps/TutorialMap.fomap)
заданы карта, её размер и рабочий гекс. `EnterWorld` и `RunContentTest`
сами создают по предмету в своих экземплярах карты. Если добавить предмет
ещё и в файл карты, количество изменится. Для переименования править карту
или конфигурацию не требуется.

## Переименуйте учебный предмет

Сохраните `$Name`. Замените два значения `$Text` в существующей секции
`TutorialSupply`. Вот как должна выглядеть секция после правки.

```ini
[ProtoItem]
$Name = TutorialSupply
$Text engl = "Emergency cache"
$Text russ = "Аварийный контейнер"
```

При `Baking.BakeLanguages = engl russ` основой нормализации служит английский.
Строки `engl` и `russ` — идентификаторы языков этого проекта.
В [`tutorial-smoke.json`](../../../Examples/MinimalMultiplayer/tutorial-smoke.json)
и [`package-smoke.json`](../../../Examples/MinimalMultiplayer/package-smoke.json)
замените обязательный клиентский маркер `tutorial_client_content=Signal cache`
на следующую строку.

```json
"tutorial_client_content=Emergency cache"
```

## Запеките и проверьте

В корне примера выполните `py -3 validate.py` в Windows или
`python3 validate.py` в Linux. Убедитесь, что код выхода равен 0.
Найдите эти сообщения в выводе процессов и итоговую строку проверки.

```text
[gameplay-test] scenario content-test: passed
tutorial_client_content=Emergency cache
tutorial_server_supply_collected=1
[gameplay-test] summary: suite=minimal-multiplayer-tutorial status=passed scenarios=2 passed=2 failed=0
```

`validate.py` выполняет сценарии из `tutorial-smoke.json`.
Для проверки готового пакета пройдите [проверку архивов](../../../Examples/MinimalMultiplayer/README.ru.md#проверьте-нативные-пакеты).
Она запускает второй набор сценариев на программах из пакетов.

Чтобы проверить русский текст, повторите [запуск клиента с окном](first-client.md#запуск-видимого-клиента)
и допишите `-Client.Language russ` **только к команде клиента**.
Проверьте строку `tutorial_client_content=Аварийный контейнер` и новое
название на панели. Английская подсказка о пробеле задана прямо в
скрипте и останется прежней. Разовый параметр запуска сохранит английский
язык для автоматических проверок.

## Безопасно добавляйте контент

1. Размещайте новые прототипы и карты в каталогах, которые входят в
   нужные пакеты ресурсов. При изменении отбора файлов исправьте
   `generate_config.py` и заново сгенерируйте конфигурацию.
2. Выберите стабильное `$Name`. Для смены сохраняемого идентификатора
   нужен [план миграции](../how-to/project/data-migrations.md).
3. Подготовьте текст на каждом языке и проверьте, нужна ли коллекция клиенту.
4. Определите, где создаётся каждый объект — в файле карты или в скрипте.
5. [Расширьте тест контента](first-test.md) и проверьте результат на клиенте.

Подробности читайте в разделах [Формат прототипов](../how-to/content/prototype-format.md),
[Формат карт](../how-to/content/map-format.md) и
[Текст и локализация](../how-to/content/text-and-localization.md).

## Восстановление после ошибок

- **Неизвестный прототип** — проверьте `Baking.ProtoFileExtensions`,
  входные каталоги и шаблоны отбора пакета `Protos`.
- **Прежнее название** — проверьте пакет `Texts` в
  `Build/<host>/Baking/Baking.report.json` и рабочий каталог клиента.
  Вносите правки в исходные файлы.
- **Тест контента прошёл, клиентский маркер не найден** — сравните язык,
  коллекцию, идентификатор прототипа и ожидаемый текст в сценарии.
  Серверный тест подсчитывает предметы без поиска их названий.

Продолжите с [первого автоматизированного теста](first-test.md).
