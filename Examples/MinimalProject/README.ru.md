---
permalink: /Examples/MinimalProject/README.ru.html
locale: ru
document_id: minimal-project-readme
---
<!-- docs-translation: {"document_id":"minimal-project-readme","locale":"ru","source_path":"Examples/MinimalProject/README.md","source_sha256":"88e5a06515a412c8292bc84c08957b872e6f291fd9ac8ecef2e1a6d2ac416834"} -->
# Минимальный проект FOnline

Это принадлежащий движку исполняемый starter и opt-in проект проверки. Он
намеренно достаточно мал, чтобы описать его целиком:

- `CMakeLists.txt` компонует FOnline через публичные helper-команды стадий и
  направляет одну server-only dependency `INTERFACE` через текущий привязанный
  к ревизии integration list `FO_SERVER_LIBS`, и перед каждой сборкой ресурсов
  создаёт временный локальный ключ канала;
- `CMakePresets.json` предоставляет отдельные пресеты конфигурации и smoke-теста
  для Windows x64 и Linux GCC;
- `FOnlineStarter.fomain` объявляет один smoke sub-config, минимальные
  переиспользуемые пакеты ресурсов и настройки, нужные неупакованному серверу
  при старте с нуля (типы сеток карт и ключ канала);
- `Scripts/Starter.fos` подписывается на событие запуска сервера и объявляет по
  одному remote call в каждом направлении;
- `StarterServerExtension.cpp` демонстрирует серверный нативный экспорт в
  скрипты и необязательный hook движка;
- `run_starter_smoke.py` проверяет таймаут, нативные и скриптовые маркеры
  жизненного цикла и парные запечённые метаданные remote call;
- `validate.py` выбирает поддерживаемый пресет хоста и запускает полный маршрут
  конфигурации, сборки и smoke-теста;
- `Engine/` — подмодуль в checkout игрового проекта. При запуске на месте внутри
  репозитория движка это должна быть junction или symlink на корень репозитория;
  `.gitignore` примера её исключает.

В проекте нет карт, существ, предметов, диалогов, GUI, аутентификации или
продуктовой политики. Они принадлежат последующим руководствам и публичным
демонстрационным репозиториям.

## Автоматизированный smoke-тест

Из корня примера с инициализированным `Engine/` (внутри репозитория движка
сначала создайте ссылку: `New-Item -ItemType Junction -Path Engine -Target (Resolve-Path ..\..)`
в Windows или `ln -s ../.. Engine` в Linux):

```bash
cd Examples/MinimalProject
python validate.py
```

Локальный validator использует инициализированный `Engine/`, конфигурирует и
собирает headless server и baker, запекает ресурсы, а затем запускает
`RunStarterSmoke`. Текущий обязательный workflow Engine этот маршрут не запускает.

Для успеха журнал сервера должен дойти до каждого маркера, а процесс —
завершиться с нулевым кодом:

```text
starter_native_extension_value=42
starter_server_started
starter_smoke_passed
```

Нативный маркер доказывает, что исходник роли `SERVER` был скомпилирован в
`ServerLib`, его объявление `ExportMethod` попало в codegen, а запечённый
AngelScript вызвал сгенерированную привязку `Game.NativeStarterValue()` во
время выполнения. Та же единица трансляции требует
`FO_STARTER_PROJECT_DEPENDENCY=1`, поэтому компиляция также доказывает передачу
server target `INTERFACE` через `FO_SERVER_LIBS`. Определение `ServerInitHook`
подтверждает, что генерация кода находит необязательный hook движка и не
создаёт для него пустую заглушку; этот hook регистрирует правило видимости
существ. Самодостаточный runner отклоняет процесс, который работает
дольше 60 секунд, завершается без любого маркера или создаёт несовместимые
контракты `Metadata.fometa-server` и `Metadata.fometa-client`. Запечённые
результаты должны содержать `script.remote-call.server.StarterPing` и
`script.remote-call.client.StarterNotice`; это проверяет тот же формат
`MetadataBaker`, который потребляет более полный генератор каталога
`BuildTools/docs_metadata.py` на стороне движка, не создавая зависимости
отдельного примера от этого инструмента документации. Маршрут Windows x64 был
успешно выполнен 31 июля 2026 года. Эти standalone build routes являются
opt-in local evidence и не входят в текущий обязательный workflow Engine.

`FO_SERVER_LIBS` является текущим привязанным к ревизии integration state, а не
helper-командой, объявленной в `BuildTools/cmake/ProjectInterface.json`.
Проверяйте его заново при каждом изменении pin Engine.

## Настройки и локальный ключ канала

Неупакованный сервер стартует с нулевыми настройками: значения по умолчанию из
`Settings.inc` не применяются, поэтому `FOnlineStarter.fomain` задаёт всё, что
нужно запуску. У `Server.ProtoMapGridType` и `Server.MapInstanceGridType` нет
допустимого нулевого значения. `ServerNetwork.ChannelSecretKey` обязателен,
потому что каждое соединение, включая внутрипроцессные, работает через
защищённый канал, даже в подконфигурации `StarterSmoke` с
`ServerNetwork.DisableNetworking = True`.

Цель `ProvisionStarterChannelKey`, от которой зависит `BakeResources`,
выполняет `Engine/BuildTools/secure_channel_key.py ensure-pair` и хранит
временную пару `Workspace/StarterChannel.key` и `Workspace/StarterChannel.pub` в
игнорируемом каталоге `Workspace/`. Конфигурация читает секрет во время работы
через `$TARGET_FILE{Workspace/StarterChannel.key}`. Это локальная тестовая
идентичность, а не рабочий ключ. `run_starter_smoke.py` останавливается с
подсказкой, если ключа нет.

## Намеренные ограничения

Starter не включает `Config` baker, потому что распространяемая конфигурация
требует полного явного набора настроек. Он также не импортирует все
`CoreScripts` движка: клиентские базовые модули зависят от принадлежащих проекту
настроек, enum и сгенерированных символов GUI. Это интеграционные контракты для
последующих примеров, а не скрытые предварительные требования starter.

## Ручной checkout проекта

Чтобы использовать scaffold без validation wrapper движка, скопируйте этот
каталог в новый репозиторий и добавьте FOnline в `Engine/`. Выполните
конфигурацию из корня проекта с подходящими платформе и хосту инструментами,
соберите `BakeResources` и `FOSTART_ServerHeadless`, затем запустите
сгенерированный headless-сервер с аргументами:

```text
-ApplyConfig <project-root>/FOnlineStarter.fomain -ApplySubConfig StarterSmoke
```

Репозиторий движка содержит свои зависимости внутри и не имеет `.gitmodules`,
поэтому пустой вывод `git submodule status` внутри `Engine/` ожидаем.

После инициализации `Engine/` отдельный маршрут пресетов выглядит так:

```bash
# Debian/Ubuntu host prerequisites (first Linux run only)
Engine/BuildTools/prepare-workspace.sh linux-packages

# Cross-platform wrapper (Windows or Linux)
python validate.py

# Equivalent explicit commands
# Windows
cmake --preset windows
cmake --build --preset windows-smoke

# Linux
cmake --preset linux
cmake --build --preset linux-smoke
```

Workflows репозитория запускают ту же принадлежащую движку команду подготовки
Linux перед проверкой, поэтому набор системных пакетов соответствует
зафиксированной ревизии и не дублируется в YAML примера.

Пресет Windows намеренно оставляет выбор генератора CMake: CMake выбирает самую
новую установленную Visual Studio, тогда как фиксация `Visual Studio 17 2022`
отклонила бы совместимые более новые версии. Пресеты собирают только
headless-сервер и baker, необходимые для `RunStarterSmoke`; принадлежащие
проекту пресеты клиента, mapper, редактора, упаковки и развёртывания относятся
к последующим примерам. Не переименовывайте идентификаторы исходников и
конфигурации по одному. Изменяйте `FO_DEV_NAME`, `FO_NICE_NAME`, имя файла
`.fomain` и идентификаторы пакета или приложения вместе как одну операцию
начальной настройки проекта.

Проверенный первый урок —
[Первый headless-проект FOnline](../../Docs/ru/tutorials/first-project.md).
