---
permalink: /Examples/MinimalProject/README.ru.html
locale: ru
document_id: minimal-project-readme
---
<!-- docs-translation: {"document_id":"minimal-project-readme","locale":"ru","source_path":"Examples/MinimalProject/README.md","source_sha256":"3a9dac35d4d37d9e905403cb942d1e137fc5e96c666a5a06841e5f6fbb5839cd"} -->
# Минимальный проект FOnline

Пример запускает сервер, вызывает нативный метод из AngelScript и завершает
работу. Здесь нет клиентского сеанса, карты и игрока. Проследите путь вызова
по файлам проекта, чтобы понять, на каком этапе искать ошибку.

| Файл | Что проверить |
|---|---|
| `CMakeLists.txt` | Включает AngelScript, добавляет серверное расширение и передаёт определение препроцессора через зависимость `INTERFACE`. |
| `CMakePresets.json` | Задаёт компилятор и каталог сборки для каждой системы. |
| `FOnlineStarter.fomain` | Перечисляет пакеты ресурсов и переопределяет настройки сервера для `StarterSmoke`. |
| `StarterServerExtension.cpp` | Экспортирует `Game.NativeStarterValue()` и устанавливает правило видимости в `ServerInitHook`. |
| `Scripts/Starter.fos` | При запуске вызывает метод, пишет результат в журнал и запрашивает выход. Также объявляет по одному удалённому вызову в каждом направлении. |
| `validate.py` | Настраивает проект и собирает цель проверки для текущей системы. |
| `run_starter_smoke.py` | Запускает сервер и проверяет его журнал и оба набора метаданных после сборки ресурсов. |

## Автоматизированный smoke-тест

Начните в **корне примера** рядом с `CMakeLists.txt`. В репозитории движка
сначала [создайте ссылку](../../Docs/ru/tutorials/first-project.md#запустите-starter).
В отдельном игровом проекте нужен инициализированный подмодуль `Engine/`.

**Windows x64**

```powershell
py -3 validate.py
```

**Linux x64**

```bash
python3 validate.py
```

Скрипт собирает сервер без графического интерфейса и сборщик ресурсов, готовит
ресурсы и запускает `RunStarterSmoke`. Запускайте эту проверку локально. Общая проверка движка её пропускает.
Нужны код выхода 0, успешная проверка метаданных и все три серверных маркера.

```text
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
```

При ошибке последовательно проверьте три этапа.

1. **Компиляция.** Для файла с ролью `SERVER` требуется `FO_STARTER_PROJECT_DEPENDENCY=1`.
   Если определение не дошло до компилятора, проверьте зависимость `INTERFACE`
   в `FO_SERVER_LIBS`. Список зависит от ревизии движка. При обновлении
   проверьте его заново, поскольку `BuildTools/cmake/ProjectInterface.json`
   его не гарантирует.
2. **Привязка и вызов.** Число `42` попадает в журнал, когда AngelScript
   вызывает сгенерированную привязку к методу C++ с меткой `ExportMethod`.
   Успешная сборка сама по себе не подтверждает результат вызова.
   Скрипт проверки даёт серверу 60 секунд на завершение, проверяет код
   выхода и наличие всех трёх маркеров.
3. **Удалённые вызовы.** Скрипт сравнивает `Metadata.fometa-server`
   и `Metadata.fometa-client`. В обоих файлах должны совпадать описания
   `script.remote-call.server.StarterPing` и `script.remote-call.client.StarterNotice`.
   Так проверяются сигнатуры после сборки ресурсов. Для проверки соединения
   перейдите к [MinimalMultiplayer](../MinimalMultiplayer/README.ru.md).

## Настройки и локальный ключ канала

У неупакованного сервера начальные значения настроек нулевые. Значения из
`Settings.inc` автоматически не применяются. Поэтому `FOnlineStarter.fomain`
явно задаёт `Server.FrameTimePeriodUs` и `ServerNetwork.PingPeriodMs`,
для которых ноль недопустим. Для защищённого канала, в том числе внутри процесса,
серверу нужен `ServerNetwork.ChannelSecretKey`. Это требование действует
и в `StarterSmoke` при `ServerNetwork.DisableNetworking = True`.

Цель `BakeResources` зависит от `ProvisionStarterChannelKey`. Она вызывает
`Engine/BuildTools/secure_channel_key.py ensure-pair` и хранит временную
пару `Workspace/StarterChannel.key` и `Workspace/StarterChannel.pub` вне Git.
При запуске сервер читает секрет через `$TARGET_FILE{Workspace/StarterChannel.key}`.
Эти ключи предназначены только для локального теста. Если ключа нет,
`run_starter_smoke.py` остановится с подсказкой.

## Намеренные ограничения

Пример не включает сборщик `Config`, поскольку для поставки конфигурации
нужен полный явный набор настроек. В пакет скриптов входят только файлы игры из `Scripts/`.
Клиентские модули зависят от настроек игры, перечислений и сгенерированных
символов интерфейса. Для первого запуска сервера они не нужны.

## Ручной checkout проекта

Чтобы создать отдельный проект, скопируйте исходники примера и поместите
выбранную ревизию FOnline в `Engine/`. Не копируйте локальную ссылку, результаты
сборки и `Workspace/`. При добавлении подмодуля Git учтите правило `/Engine/`
в `.gitignore` примера. Зависимости самого движка уже входят в его репозиторий.

Запустите `validate.py`, как показано выше, или выполните из корня проекта
пару команд для своей системы. В Windows версию Visual Studio выбирает CMake.

```powershell
cmake --preset windows
cmake --build --preset windows-smoke
```

```bash
cmake --preset linux
cmake --build --preset linux-smoke
```

Пресет сборки запускает `RunStarterSmoke` в конфигурации Release.
Чтобы после успешной сборки отладить только сервер, задайте рабочим каталогом
`Build/windows` или `Build/linux`. Передайте `FOSTART_ServerHeadless`
следующие аргументы, заменив `<project-root>` абсолютным путём к примеру.

```text
-ApplyConfig <project-root>/FOnlineStarter.fomain -ApplySubConfig StarterSmoke
```

При переименовании проекта меняйте вместе `FO_DEV_NAME`, `FO_NICE_NAME`,
`FO_MAIN_CONFIG`, имя файла `.fomain` и идентификаторы приложения или пакета.
Начать с небольшой правки поможет [первый урок](../../Docs/ru/tutorials/first-project.md).
