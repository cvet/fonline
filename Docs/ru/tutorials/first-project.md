---
layout: default
title: Первый headless-проект FOnline
locale: ru
document_id: legacy-tutorial-entry
permalink: /Docs/ru/tutorials/first-project.html
---
<!-- docs-translation: {"document_id":"legacy-tutorial-entry","locale":"ru","source_path":"Docs/en/tutorials/first-project.md","source_sha256":"c87186a1d24be0930340d9babb716bae28ac4017ec9f60276bf70e5c8e51d69b"} -->
# Первый headless-проект FOnline

Запустите обработчик AngelScript, который вызывает метод C++, выводит
результат и завершает работу сервера с базой данных в памяти. На этом шаге
не понадобятся другой игровой репозиторий, сетевой порт, клиент или карта.

## Предварительные требования

Используйте каталог [MinimalProject](../../../Examples/MinimalProject/README.ru.md)
из репозитория FOnline. Потребуются Git, CMake 3.22 или новее и Python 3
(для BuildTools движка используйте версию не ниже 3.12). Скрипт проверки
выбирает один из двух пресетов.

| Система | Компилятор и генератор | Пресет сборки |
|---|---|---|
| Windows x64 | Visual Studio с инструментами C++, MSVC 14.44 или новее | `windows-smoke` |
| Linux x64 | GCC 13 или новее, Ninja Multi-Config | `linux-smoke` |

Зависимости и команды проверки версий приведены в
[руководстве по настройке рабочего места](../how-to/project/workstation-setup.md).
Пример использует AngelScript и нативное расширение. Для них не требуются
.NET SDK и поддержка скриптов на Native C++.

## Запустите starter

Начните в **корне репозитория движка**. Проект подключает
`Engine/BuildTools/Init.cmake` относительно своего `CMakeLists.txt`.
Один раз создайте ссылку на корень репозитория. Пропустите эту команду,
если ссылка уже ведёт на нужную копию движка. Для отдельной копии примера
с инициализированным подмодулем `Engine/` выполните только последнюю команду
из корня проекта.

**Windows x64** (PowerShell)

```powershell
Set-Location Examples\MinimalProject
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
py -3 validate.py
```

**Linux x64**

```bash
cd Examples/MinimalProject
ln -s ../.. Engine
python3 validate.py
```

Если CMake сообщает `include could not find requested file: Engine/BuildTools/Init.cmake`,
а затем `Unknown CMake command "SetOption"`, сначала проверьте ссылку.
`validate.py` настраивает `Build/windows` или `Build/linux` и собирает
`RunStarterSmoke` в конфигурации Release. Цель зависит от `BakeResources` и
`FOSTART_ServerHeadless`. Ограничение в 60 секунд касается только работы сервера.

## Подтвердите успех

Проверьте вывод и убедитесь, что код выхода равен 0.

```text
starter_project=FOnline Starter
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
[starter-smoke] required lifecycle markers found
[starter-smoke] baked remote-call metadata verified
```

Первые четыре строки выводит сервер. Скрипт проверки требует значение 42
и оба маркера жизненного цикла. Затем он читает метаданные сервера и клиента
из `Build/<host>/Baking/Metadata` и сверяет объявления `StarterPing` и
`StarterNotice`. Для этой проверки не нужен клиент, и данные по сети
не передаются.

## Изучите проект целиком

Проследите путь значения 42 в примере.

1. [`CMakeLists.txt`](../../../Examples/MinimalProject/CMakeLists.txt)
   регистрирует `StarterServerExtension.cpp` для роли `SERVER`. Нативный
   исходник также проверяет, что при компиляции получил определение
   от `StarterProjectDependency`.
2. [`StarterServerExtension.cpp`](../../../Examples/MinimalProject/StarterServerExtension.cpp)
   помечает `Server_Game_NativeStarterValue` тегом `ExportMethod`. Генератор
   открывает этот метод серверному скрипту как `Game.NativeStarterValue()`.
   В том же файле отдельная функция `ServerInitHook` задаёт правило видимости.
3. [`FOnlineStarter.fomain`](../../../Examples/MinimalProject/FOnlineStarter.fomain)
   передаёт `Scripts` сборщикам метаданных и AngelScript. Подконфигурация
   `StarterSmoke` отключает сеть и задаёт `Starter.ExitAfterStart = True`.
   Локальная пара ключей канала создаётся в игнорируемом каталоге `Workspace/`
   примера.
4. [`Scripts/Starter.fos`](../../../Examples/MinimalProject/Scripts/Starter.fos)
   подписывается на `Game.OnStart` при инициализации модуля. Обработчик
   выводит результат нативного вызова и в режиме проверки вызывает
   `Game.RequestQuit(true)`.
5. [`run_starter_smoke.py`](../../../Examples/MinimalProject/run_starter_smoke.py)
   выбирает `StarterSmoke` и проверяет процесс и оба файла метаданных.

В этом примере отключён сборщик `Config` для дистрибутива, которому нужен
полный набор явно заданных настроек сервера и клиента. Каталог `CoreScripts`
целиком тоже не подключается. Некоторым клиентским модулям нужны перечисления,
настройки и сгенерированные символы интерфейса конкретного проекта.

## Измените скрипт и проверьте результат

В `Scripts/Starter.fos` измените только строку, которую возвращает
`GetProjectName()`. Повторите последнюю команду из корня примера. Найдите
новое имя в `starter_project=...` самостоятельно. Скрипт проверки эту строку
пропускает, поэтому по коду выхода нельзя судить о том, дошла ли правка
до сервера. По окончании верните прежнее имя.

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
  защищённого канала даже без сети. Запустите `validate.py` командой для своей ОС или соберите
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
