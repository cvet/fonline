---
layout: default
title: FOnline Engine
locale: ru
document_id: repository-home
permalink: /README.ru.html
---
<!-- docs-translation: {"document_id":"repository-home","locale":"ru","source_path":"README.md","source_sha256":"d43fddfed68a0cff4c21a98e22487b40a021167f845b1bb7c87ba17b6ea3d751"} -->
# FOnline Engine

[Правила версий движка](Docs/ru/how-to/release/versioning.md) · [История изменений](Docs/ru/reference/changelog.md)

**FOnline** — движок на C++20 для изометрических многопользовательских RPG,
распространяемый по лицензии MIT. Игра задаёт правила, скрипты, карты и графику.
Её проект CMake выбирает приложения из этого репозитория и собирает их под
именем игры. Так устроена, например, [Last Frontier](https://lastfrontier.ru/).

**Первый запуск** — [запустите учебный сервер](Docs/ru/tutorials/first-project.md)
из этой копии репозитория. Для работы с картой и клиентом откройте
[отдельный игровой пример](Docs/ru/tutorials/first-client.md).
[Документация](Docs/ru/index.md)

## Почему FOnline?

Сервер управляет общим миром. Подключённый клиент получает его представление,
а авторы карт редактируют исходные файлы в Mapper. Эти приложения используют
общие объявления прототипов и свойств. Проследите путь
[названия предмета](Docs/ru/tutorials/first-content.md) от исходного файла до клиента.

## Основные возможности

### Многопользовательское ядро

- [Сервер управляет состоянием мира](Docs/ru/explanation/authority-and-networking/), синхронизирует свойства и обменивается с клиентами удалёнными вызовами. Допустимость действия игрока проверяют скрипты игры.
- Доступны TCP, WebSocket, упорядоченная доставка по UDP и связь внутри процесса. [Хранить данные](Docs/ru/explanation/persistence/) можно в памяти, файлах JSON, SQLite и MongoDB.
- [Обновление клиента](Docs/ru/explanation/runtime/client-updater.md) в упакованной игре зависит от целевой платформы и состава пакета.

### Скрипты

[Выберите скриптовую подсистему](Docs/ru/explanation/scripting-runtime/choosing-a-backend.md)
для игровой логики. AngelScript, [Managed C#](Docs/ru/how-to/scripting/managed-csharp.md) и [нативные скриптовые модули C++](Docs/ru/how-to/scripting/native-cpp.md)
используют общие метаданные движка. У каждого варианта свои требования к сборке
и поставке. [Нативные расширения](Docs/ru/how-to/native-extensions.md) компилируются
в составе выбранных целей движка и могут открывать новые методы скриптам.

### Отрисовка и представление

В зависимости от платформы доступны OpenGL, Direct3D, Vulkan и SDL_GPU.
Клиент сочетает спрайты, анимированные модели, эффекты, текст, видео и звук.
Перед выбором платформы сверьтесь с [матрицей поддержки](Docs/ru/reference/platforms/support-matrix.md).
В CI на Windows x64 и Ubuntu x64 отдельно проверяется взаимодействие запущенных клиента и сервера.
Для мобильных платформ и Web проверяется сборка клиента. Отрисовку, звук и
установку проверьте на целевых устройствах. [Упаковщик](Docs/ru/how-to/release/packaging.md)
принимает названия macOS и iOS, но формирование пакетов для них не реализовано.

### Мир и карты

Для [шестиугольной и квадратной сеток](Docs/ru/explanation/maps-and-movement.md)
есть общие функции работы с расстоянием и направлением. Сервер ищет путь,
проверяет препятствия и определяет движение персонажа. Клиент отображает движение.

### Конвейер контента и инструменты

При [запекании](Docs/ru/explanation/content-pipeline/baking.md) из исходных файлов
получаются данные для каждого приложения. Редактируйте карты в [Mapper](Docs/ru/how-to/tools/mapper-interactive.md),
[автоматизируйте работу с картами](Docs/ru/how-to/tools/mapper.md), проверяйте анимацию и частицы в [просмотрщиках](Docs/ru/how-to/tools/animation-particle-viewers.md)
или изучите [галерею контента](Examples/ContentShowcase/README.ru.md).

### Инженерное качество

Для проверки поведения движка используйте [нативные тесты](Docs/ru/contributing/testing/index.md),
для запущенной игры — [игровые тесты](Docs/ru/how-to/testing/gameplay-and-integration.md),
для измерения времени — [профилирование](Docs/ru/how-to/quality/profiling.md).
Дополнительный [интерфейс агентов](Docs/ru/how-to/agent-protocol.md) позволяет
управлять работающим приложением в пределах заданных полномочий.

## Архитектура в одном взгляде

```text
Your game repository                      FOnline engine (this repo, embedded as Engine/)
────────────────────                      ────────────────────────────────────────────────
content: protos, maps,            ┌──►    Applications — client/server/tool entry points
dialogs, texts, GUI               │       Client & Server runtimes — views vs. authority
game scripts (AS, C#, C++) embeds │       Common model — entities, properties, protos,
.fomain configuration      ───────┤                      maps, networking, config
native extensions                 │       Frontend — windows, input, audio, renderers
CMake presets, CI,                │       Scripting — AngelScript, Managed C#, Native C++ + generated API
release policy                    └──►    Tools & BuildTools — bakers, mapper, viewers,
                                                     CMake stages, codegen, packaging
```

Игровой проект подключает движок как подмодуль `Engine/`, передаёт CMake
свою конфигурацию и получает цели сборки для выбранных приложений.
В [описании архитектуры](Docs/ru/explanation/architecture/) разобраны слои
движка, а в [руководстве по подключению](Docs/ru/how-to/build/embedding-project.md)
показано, как устроен репозиторий игры.

```text
GameProject/
├── Engine/                 # this repository as a git submodule
├── CMakeLists.txt          # project entry point that includes engine build logic
├── CMakePresets.json       # project presets and platform variants
├── GameName.fomain         # master project configuration
├── Scripts/                # game AngelScript, Managed C#, or Native C++ modules
├── SourceExt/              # optional project-native C++ extensions
├── Critters/ Items/ Maps/  # game content and prototypes
└── Dialogs/ Texts/         # dialogs and localization
```

## Начало работы

| Задача | С чего начать | Что проверить дальше |
|---|---|---|
| Создать игру | [Подготовьте рабочее место](Docs/ru/how-to/project/workstation-setup.md) и [запустите сервер](Docs/ru/tutorials/first-project.md) | [Создайте репозиторий](Docs/ru/how-to/project/create-repository.md) и закрепите ревизию Engine |
| Добавить механику | [Выберите представление данных](Docs/ru/explanation/entity-and-property-model/choosing-a-representation.md) и [разберите пример](Docs/ru/how-to/mechanics/index.md) | [Найдите методы для нужной роли](Docs/ru/reference/script-api/index.md) и [проверьте ошибку](Docs/ru/tutorials/first-test.md) |
| Создать контент | [Измените предмет](Docs/ru/tutorials/first-content.md) и [разместите его на карте](Docs/ru/how-to/content/map-format.md) | Проверьте [запечённые ресурсы](Docs/ru/explanation/content-pipeline/baking.md) и [пакет игры](Docs/ru/how-to/release/packaging.md) |
| Обновить игру | Изучите [порядок обновления](Docs/ru/how-to/migration/engine-upgrade.md) и [миграции данных](Docs/ru/how-to/project/data-migrations.md) | [Перегенерируйте файлы](Docs/ru/how-to/build/generated-content.md) и [проверьте игру](Docs/ru/how-to/project/project-tests.md) |
| Изменить движок | [Найдите реализацию](Docs/ru/contributing/source-tree/) и [проследите путь метаданных](Docs/ru/reference/metadata/index.md) | [Сравните контракты](Docs/ru/contributing/contract-change-management.md) и [обновите документацию](Docs/ru/contributing/documentation/) |

## Структура репозитория

- [`Source/`](Source/) содержит точки входа приложений, код клиента и сервера, общую модель данных, платформенный слой, отрисовку, скриптовые подсистемы, инструменты и тесты. Подробная карта есть в [дереве исходников](Docs/ru/contributing/source-tree/).
- [`BuildTools/`](BuildTools/) задаёт этапы CMake, генерирует код, готовит рабочую среду и пакеты для целевых платформ.
- [`Resources/`](Resources/) содержит ресурсы движка для сборки и запуска.
- [`ThirdParty/`](ThirdParty/) содержит SDL, AngelScript, Asio, ImGui, glslang, SPIRV-Cross, Tracy и другие [сторонние библиотеки](Docs/ru/contributing/third-party/).
- [`Docs/`](Docs/) содержит документацию движка.

## Документация

В [оглавлении](Docs/ru/index.md) собраны уроки, практические руководства,
описания архитектуры и справочники. Проверяйте [параметры CMake](Docs/ru/reference/cmake/index.md),
[аргументы BuildTools](Docs/ru/reference/buildtools/index.md) и
[публичные контракты](Docs/ru/reference/public-contract/index.md) для той ревизии,
которую собираете. Инструкции для работы с репозиторием приведены в [AGENTS.md](AGENTS.md).

## Проект и сообщество

- Сайт: <https://fonline.ru>
- GitHub: <https://github.com/cvet/fonline>
- Лицензия: [MIT](LICENSE)
