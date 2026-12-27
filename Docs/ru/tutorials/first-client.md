---
layout: default
title: Первый игровой клиент
locale: ru
document_id: first-client-tutorial
permalink: /Docs/ru/tutorials/first-client.html
---
<!-- docs-translation: {"document_id":"first-client-tutorial","locale":"ru","source_path":"Docs/en/tutorials/first-client.md","source_sha256":"3c83a8294ff1f0179924898331be3f4fd44b7107bdecaf0f8ac4ba3b8fe9065b"} -->
# Первый игровой клиент

Подключите настольный клиент к локальному серверу, войдите на карту и проследите
за обработкой одного нажатия клавиши в обоих процессах. После
[первого сервера](first-project.md) перейдите к
[Minimal Multiplayer](../../../Examples/MinimalMultiplayer/README.ru.md).
У этих двух проектов отдельные сборки и настройки.

## Предварительные требования

Используйте [те же инструменты](first-project.md#предварительные-требования).
Для запуска клиента с окном понадобится графическая среда. Начните в
**корне репозитория движка**. Примеру нужна собственная ссылка `Engine/`
рядом с `CMakeLists.txt`. Создайте её один раз. Если у вас уже есть отдельная
копия примера с файлом `Engine/BuildTools/Init.cmake`, выполните только
последнюю команду из корня этой копии.

**Windows x64** (PowerShell)

```powershell
Set-Location Examples\MinimalMultiplayer
New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)
py -3 validate.py
```

**Linux x64**

```bash
cd Examples/MinimalMultiplayer
ln -s ../.. Engine
python3 validate.py
```

Скрипт настраивает проект и собирает цель `RunTutorialChecks` в конфигурации
Release. Она собирает клиент с окном и без него, сервер без графического
интерфейса и сборщик ресурсов, принудительно пересобирает ресурсы, проверяет
метаданные и запускает два сценария. Ожидайте код выхода 0 и строку
`scenarios=2 passed=2 failed=0`. Подробнее о проверках читайте в разделе
[Первый автоматизированный тест](first-test.md). На этом шаге окно клиента
ещё не открывается.

## Запуск видимого клиента

Откройте **два терминала**, каждый в корне проекта Minimal Multiplayer.
В каждом выполните пару команд для своей системы. Обоим процессам нужен один
рабочий каталог, поскольку `Baking.BakeOutput = Baking` задаёт относительный
путь. После успешной сборки выше ключ `-Baking.PrebakeOnStartup False`
позволит обоим процессам использовать готовые ресурсы. Для ручной игры
с отрисовкой и вводом пропустите `-ApplySubConfig TutorialSmoke`.

**Терминал 1 • Сервер** (Windows x64)

```powershell
Set-Location Build\windows
.\Binaries\Server-Windows-win64\FOMM_ServerHeadless.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

**Терминал 1 • Сервер** (Linux x64)

```bash
cd Build/linux
./Binaries/Server-Linux-x64/FOMM_ServerHeadless -ApplyConfig ../../FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

Дождитесь `tutorial_server_started`, затем `Start server complete!`. Первую
строку пишет игра в `OnStart` до завершения начальной записи в базу. Оставьте
сервер работать. Если при ранней попытке сервер отклонил соединение, повторите
подключение после запуска.

**Терминал 2 • Клиент** (Windows x64)

```powershell
Set-Location Build\windows
.\Binaries\Client-Windows-win64\FOMM_Client.exe -ApplyConfig ..\..\FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

**Терминал 2 • Клиент** (Linux x64)

```bash
cd Build/linux
./Binaries/Client-Linux-x64/FOMM_Client -ApplyConfig ../../FOnlineMinimalMultiplayer.fomain -Baking.PrebakeOnStartup False
```

Клиент подключится к `127.0.0.1:4010`. Когда загрузится `TutorialMap`,
на верхней панели появится `Map loaded. Press Space to collect the signal cache.`
На карте нет рисунка местности, поэтому под панелью может быть чёрный фон.
Дождитесь названия предмета (`Signal cache` на английском,
`Сигнальный контейнер` на русском) и надписи `Count: 0`. Нажмите пробел один раз. Счётчик должен показать
`Count: 1`. Проверьте сообщения в обоих журналах.
Строки от разных процессов могут чередоваться.

```text
tutorial_client_connected
tutorial_server_world_ready
tutorial_client_map_loaded
tutorial_server_supply_collected=1
tutorial_client_supply_collected=1
```

Закройте клиент и остановите сервер сочетанием Ctrl+C перед изменением
исходников или повторным запуском `validate.py`. Подробнее о
[совместном использовании результатов сборки](../explanation/content-pipeline/baking.md).

## Граница между клиентом и сервером

В [`Scripts/Tutorial.fos`](../../../Examples/MinimalMultiplayer/Scripts/Tutorial.fos)
проследите путь от каждого события к его обработчику.

| Событие или вызов | Что делает пример |
|---|---|
| Клиент, `Game.OnStart` и `Game.OnConnected` | `Game.Connect()` открывает соединение. После подключения клиент запрашивает `EnterWorld()`. |
| Сервер, `EnterWorld` | Создаёт локацию и карту, размещает существо игрока, проводника и предмет, регистрирует игрока с новой записью, передаёт управление и отправляет `WorldReady(SupplyPid)`. |
| Клиент, `WorldReady` и `Game.OnMapLoaded` | Первый обработчик находит название предмета на клиенте. Второй разрешает нажатие пробела. Автоматика ждёт обоих. `OnRenderIface` рисует карту и панель. |
| Сервер, `CollectSupply` | Если у игрока есть управляемое существо, `chosen.AddItem(SupplyPid)` выдаёт новый предмет. Сервер увеличивает `SuppliesCollected` и отправляет `SupplyCollected(count)`. Если существа нет, возвращает `-1`. |
| Клиент, `SupplyCollected` | Копирует ответ в `CollectedCount` для панели. По показаниям счётчика нельзя судить о том, прочитал ли клиент синхронизированное свойство. |

Предмет на карте остаётся на месте. Каждый успешный запрос может выдать ещё
один предмет. Если один предмет можно подобрать лишь раз, игра должна
проверять на сервере цель, расстояние и доступность, затем переносить
существующий предмет. См. [проверку действий](../how-to/mechanics/validated-action.md)
и [перенос предметов](../how-to/mechanics/container-transfer.md).

## Контракт конфигурации

[`generate_config.py`](../../../Examples/MinimalMultiplayer/generate_config.py)
объединяет объявления настроек движка с `OVERRIDES` и `PROJECT_SECTIONS`.
Меняйте эти источники, запускайте `python3 generate_config.py` (в Windows
`py -3 generate_config.py`) и повторяйте проверку. Перед сборкой ресурсов
`CheckTutorialConfig` вызывает генератор с `--check`. Если исправить только
[сгенерированный файл](../../../Examples/MinimalMultiplayer/FOnlineMinimalMultiplayer.fomain),
проверка завершится ошибкой.

Пример задаёт полный профиль для сборщика `Config`, который готовит
дистрибутив. При обычном запуске начальные значения настроек нулевые.
[Порядок применения настроек](../how-to/build/project-configuration.md)
охватывает подконфигурации, локальные предпочтения, параметры командной
строки и профили пакетов.

`ProvisionTutorialChannelKey` готовит тестовую пару ключей в игнорируемом
каталоге `Workspace/` примера и сохраняет существующий секрет. Сервер
читает `$TARGET_FILE{Workspace/TutorialChannel.key}` при запуске. Клиент
получает закреплённый открытый ключ через `$FILE{Workspace/TutorialChannel.pub}`.
Никогда не распространяйте эту тестовую пару.

## Восстановление после ошибок

- **CMake не находит `Engine/BuildTools/Init.cmake`** — проверьте ссылку
  внутри `MinimalMultiplayer`. Ссылка в первом примере действует только там.
- **`Config not found` или отсутствуют готовые ресурсы** — запускайте оба
  процесса в `Build/windows` или `Build/linux`, как показано выше.
- **`Connection refused`** — перед повторным запуском проверьте журнал
  сервера на ошибки запуска и конфликты порта `4010`.
- **Нет библиотеки, файла ключа или видна старая карта** — остановите оба
  процесса и снова запустите проверку из корня примера. Она пересоберёт
  приложения и ресурсы.

Продолжите с [первого изменения контента](first-content.md).
