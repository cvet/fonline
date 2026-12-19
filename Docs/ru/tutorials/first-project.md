---
layout: default
title: Первый headless-проект FOnline
locale: ru
document_id: legacy-tutorial-entry
permalink: /Docs/ru/tutorials/first-project.html
---
<!-- docs-translation: {"document_id":"legacy-tutorial-entry","locale":"ru","source_path":"Docs/en/tutorials/first-project.md","source_sha256":"1fc76dbbc58a38700220e288b526cca2ddcb44dd10488099d0bc59daf6fbed86"} -->
# Первый headless-проект FOnline

В этом руководстве запускается принадлежащий движку минимальный проект без
другого игрового репозитория. В результате FOnline сконфигурирует и соберёт
baker и headless-сервер, запечёт модуль AngelScript, запустит сервер с базой
данных в памяти, выполнит стартовый callback проекта и штатно завершит работу.

Это первая поддерживаемая контрольная точка, а не готовая к игре сборка. В
starter намеренно отсутствуют клиент, карта, существо, предмет, диалог и GUI.

## Предварительные требования

Используйте отдельный checkout FOnline с инициализированными подмодулями. Для
validation wrapper требуются:

- Git;
- Python 3;
- CMake 3.22 или новее;
- поддерживаемый на платформе инструментарий C++20;
- платформенные зависимости из [Рабочего процесса сборки](../how-to/build/).

Канонический scaffold находится в
[Examples/MinimalProject](../../../Examples/MinimalProject/README.ru.md). Не
используйте файлы внедряющей игры для прохождения этого руководства.

## Запустите starter

Пример рассчитан на игровой репозиторий, где Engine лежит в `Engine/` рядом с
`CMakeLists.txt`. При запуске на месте внутри репозитория движка этот путь должен
указывать обратно на корень репозитория. Создайте ссылку один раз, затем
запустите validator.

Windows x64, из корня репозитория движка:

```powershell
cd Examples\MinimalProject
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
python validate.py
```

Linux x64, из корня репозитория движка:

```bash
cd Examples/MinimalProject
ln -s ../.. Engine
python3 validate.py
```

Без ссылки конфигурация останавливается с сообщением `include could not find
requested file: Engine/BuildTools/Init.cmake`, за которым следует `Unknown CMake
command "SetOption"`. Validator выбирает пресет хоста, конфигурирует проект в
`Build/<host>/` и собирает `RunStarterSmoke`. Эта цель зависит от headless-сервера
и `BakeResources`, поэтому собирает сервер, запекает ресурсы и запускает
sub-config `StarterSmoke`. Таймаут smoke-runner равен 60 секундам.

## Подтвердите успех

Ближе к концу вывода сервер должен сообщить:

```text
starter_project=FOnline Starter
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
[starter-smoke] required lifecycle markers found
```

Команда должна завершиться с нулевым кодом. Нативное значение доказывает, что
серверный исходник C++ попал в `ServerLib`, codegen создал его скриптовую
привязку, а запечённый AngelScript её вызвал. Маркеры жизненного цикла
доказывают, что модуль подписался на `Game.OnStart` и выполнился после
инициализации сервера; недостаточно просто запустить и остановить нативный
процесс.

Сгенерированные файлы остаются в игнорируемом каталоге `Build/` примера:

- `Examples/MinimalProject/Build/windows/` — дерево сборки и результатов Windows;
- `Examples/MinimalProject/Build/linux/` — дерево сборки и результатов Linux.

## Изучите проект целиком

Starter достаточно мал, чтобы просмотреть его за один проход:

| Файл | Ответственность |
|---|---|
| `Examples/MinimalProject/CMakeLists.txt` | Компонует публичные стадии CMake FOnline и объявляет `RunStarterSmoke` и `ProvisionStarterChannelKey`. |
| `Examples/MinimalProject/FOnlineStarter.fomain` | Объявляет минимальные настройки среды выполнения, пакеты ресурсов и детерминированный smoke sub-config. |
| `Examples/MinimalProject/Scripts/Starter.fos` | Объявляет настройку проекта, подписывается на запуск сервера, выводит маркеры жизненного цикла и запрашивает успешное завершение smoke-теста. |
| `Examples/MinimalProject/StarterServerExtension.cpp` | Демонстрирует один серверный нативный экспорт в скрипты и один необязательный hook движка. |
| `Examples/MinimalProject/run_starter_smoke.py` | Проверяет таймаут, результат процесса, нативные и скриптовые маркеры жизненного цикла и запечённые метаданные remote call. |

Два ограничения заданы намеренно:

1. Пример не включает `Config` baker. Он предназначен для конфигурации
   распространяемой среды выполнения и требует явной инициализации каждой
   настройки движка.
2. Пример не импортирует все `CoreScripts` движка. Некоторые клиентские базовые
   модули требуют принадлежащих проекту enum, настроек и сгенерированных
   символов GUI. Добавляйте их только вместе с соответствующими контрактами
   проекта.

## Измените скрипт и проверьте результат

В `Examples/MinimalProject/Scripts/Starter.fos` измените строку, которую
возвращает `GetProjectName()`, не затрагивая обязательные smoke-маркеры. Ещё раз
выполните ту же команду проверки.

Новое значение должно появиться в строке `starter_project=...`, а после него —
оба обязательных маркера. Второй запуск доказывает, что изменённый исходник
AngelScript был скопирован и запечён заново, а не взят из устаревших данных
workspace.

## Устранение неполадок

- `ConfigBakerException: Main config baking error`: пакет ресурсов `Config`
  добавлен без полной конфигурации проекта. Уберите его на этой контрольной
  точке или инициализируйте полный контракт настроек до упаковки.
- `Nothing was built in the module`: после препроцессинга одна из генерируемых
  сторон среды выполнения стала пустой. Оставьте хотя бы одно корректное общее
  объявление или разделите модули проекта по поддерживаемым сторонам.
- Отсутствуют символы `WorldTime`, `GuiScreen` или `GuiScreens`: полный каталог
  `CoreScripts` импортирован без принадлежащих проекту метаданных или
  сгенерированных контрактов GUI.
- `[starter-smoke] server timed out`: изучите предшествующий вывод запуска.
  Вероятно, скриптовый callback не запросил завершение или инициализация
  заблокировалась до `Game.OnStart`.
- `[starter-smoke] missing Workspace/StarterChannel.key`: серверу нужен ключ
  защищённого канала даже без сети. Выполните `python validate.py` или соберите
  `RunStarterSmoke`, чтобы цель `ProvisionStarterChannelKey` создала временную
  пару.
- Нет маркеров жизненного цикла при нулевом коде завершения: считайте запуск
  неуспешным; `run_starter_smoke.py` отклоняет такой результат.

## Следующие шаги

Продолжите с [первого игрового клиента](first-client.md),
[первого изменения контента](first-content.md) и
[первого автоматизированного теста](first-test.md). Используйте
[Начало работы](getting-started.md) как общую карту документации,
[Встраивание FOnline в игровой проект](../how-to/build/embedding-project.md) перед
превращением scaffold в отдельный репозиторий и
[Конвейер запекания](../explanation/content-pipeline/baking.md) перед добавлением типов ресурсов.
