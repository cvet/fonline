---
layout: default
title: Документация движка FOnline
locale: ru
document_id: documentation-home
permalink: /Docs/ru/
---
<!-- docs-translation: {"document_id":"documentation-home","locale":"ru","source_path":"Docs/en/index.md","source_sha256":"04fa0ec94182d652a0bbb14a367c8c4516240dfc1563b039e796c514c95a80d3"} -->
# Документация движка FOnline

## С чего начать

В уроках используются два независимых игровых проекта из репозитория движка.
**Начинайте в каталоге, указанном в уроке.** У каждой игры свои
`CMakeLists.txt`, `.fomain` и каталог сборки.

1. [Подготовьте инструменты](how-to/project/workstation-setup.md) и
   [запустите сервер без графики](tutorials/first-project.md).
   [MinimalProject](../../Examples/MinimalProject/README.ru.md) вызывает нативное
   расширение из AngelScript и завершает работу. Проверка запускает только сервер.
2. Перейдите в [MinimalMultiplayer](../../Examples/MinimalMultiplayer/README.ru.md).
   В этом проекте [подключите клиента](tutorials/first-client.md),
   [переименуйте предмет](tutorials/first-content.md) и [воспроизведите и исправьте ошибку в тесте](tutorials/first-test.md).
3. [Создайте репозиторий игры](how-to/project/create-repository.md), когда будете
   готовы вести собственную конфигурацию и контент. В разделе [Начало работы](tutorials/getting-started.md)
   разобрано, что относится к игре и что остаётся в движке.

Если у вас уже есть проект, выберите задачу и пройдите по строке слева направо.

| Задача | Как это устроено | Что изменить | Как проверить |
|---|---|---|---|
| Добавить действие игрока | [Полномочия сервера](explanation/authority-and-networking/) | [Проверить условия действия](how-to/mechanics/validated-action.md) | [Протестировать обе роли](how-to/testing/gameplay-and-integration.md) |
| Разместить предмет | [Выбор представления](explanation/content-pipeline/choosing-item-presentation.md) | [Задать прототип](how-to/content/prototype-format.md) и [изменить карту](how-to/tools/mapper-interactive.md) | [Проверить запекание](explanation/content-pipeline/baking.md) и [пакет](how-to/release/packaging.md) |
| Обновить игру | [История миграций](reference/changelog.md) | [Сменить ревизию](how-to/migration/engine-upgrade.md) | [Загрузить старые сохранения](how-to/project/data-migrations.md) и [обновить клиент](explanation/runtime/client-updater.md) |
| Открыть метод скриптам | [Выбор места реализации](explanation/architecture/) | [Расширить игру](how-to/native-extensions.md) или [изменить метаданные движка](reference/metadata/index.md) | Для игры [проверить вызов](tutorials/first-project.md). Для движка [проверить API](reference/script-api/index.md) и [сравнить контракты](contributing/contract-change-management.md) |

При ошибке начните с [диагностики настройки](troubleshooting/setup.md),
[поиска журналов](reference/runtime/log-files.md) или [отладки](troubleshooting/debugging.md).

## Сборка и выпуск игры

- [Подключение Engine к проекту](how-to/build/embedding-project.md) определяет
  границу репозитория между игрой и закреплённой ревизией движка.
- [Конфигурация проекта](how-to/build/project-configuration.md) описывает
  `.fomain`, пакеты ресурсов, sub-config, переопределения и проверку.
- [Процесс сборки](how-to/build/index.md) описывает пресеты, зависимости, выбор
  цели и обычный цикл настройки и сборки.
- [Процесс генерации](how-to/build/generated-content.md) задаёт порядок codegen,
  скриптов, ресурсов, метаданных, документации и артефактов сайта.
- [Матрица поддержки](reference/platforms/support-matrix.md) разделяет
  проверки сборки, запуск процессов, возможности в исходниках и приёмку конкретной игры.
- [Упаковка и выпуск](how-to/release/packaging.md) определяет объявления пакетов,
  payload, происхождение, границы подписания, приёмку, публикацию и откат.
- [Безопасность и секреты](how-to/release/security-and-secrets.md),
  [релизные операции](how-to/release/operations.md) и
  [резервное копирование и восстановление](how-to/release/backup-and-recovery.md)
  описывают переиспользуемые эксплуатационные границы выпуска.
- [Обновление движка](how-to/migration/engine-upgrade.md) задаёт сверку полного
  диапазона ревизий, проверку совместимости, регенерацию и откат.

## Ведение игрового проекта

- [Жизненный цикл проекта](how-to/project/index.md) ведёт игровую команду от
  подготовки рабочей станции через создание репозитория, настройку редактора,
  проверки качества, непрерывную интеграцию, миграции данных, обновления движка
  и выпуски.
- [Подготовка рабочей станции](how-to/project/workstation-setup.md),
  [создание игрового репозитория](how-to/project/create-repository.md) и
  [устранение проблем настройки](troubleshooting/setup.md) охватывают первый день.
- [Выбор бэкенда скриптов](explanation/scripting-runtime/choosing-a-backend.md),
  [выбор представления игровых данных](explanation/entity-and-property-model/choosing-a-representation.md) и
  [выбор способа построения предметов карты](explanation/content-pipeline/choosing-item-presentation.md)
  помогают принять ранние проектные решения.
- [Рабочее пространство VS Code](how-to/project/vscode-workspace.md) описывает
  расширения FOnline Tools и отладчик AngelScript из Engine и граф задач, который
  они читают.
- [Проверки качества](how-to/project/quality-gates.md),
  [тесты проекта](how-to/project/project-tests.md) и
  [непрерывная интеграция](how-to/project/continuous-integration.md) поддерживают
  здоровье проекта; [миграции данных](how-to/project/data-migrations.md),
  [версии и выпуски](how-to/project/versioning-and-releases.md) и
  [файлы журналов среды выполнения и инструментов](reference/runtime/log-files.md)
  охватывают изменения и эксплуатацию.
- [Сопровождение с ИИ-агентами](how-to/project/ai-assisted-maintenance.md) —
  необязательный шаблон для команд, работающих с ИИ-агентами для разработки.

## Создание игровых механик

В разделе [Создание игровых механик](how-to/mechanics/index.md) разобраны хранение
состояния персонажа, проверка действий, таймеры, переживающие перезапуск, и передача
предмета с блокировкой обоих владельцев. `Examples/MechanicsSandbox` запускает
сценарии на AngelScript. Для примеров на Managed C# отдельно сверяются объявления.

## Создание контента

- [Формат прототипов](how-to/content/prototype-format.md)
- [Формат карт](how-to/content/map-format.md)
- [Формат моделей](how-to/content/model-format.md) и
  [анимация моделей](how-to/content/model-animation.md)
- [Форматы изображений и спрайтов](how-to/content/image-format.md) и
  [корневое движение спрайтов](how-to/content/sprite-root-motion.md)
- [Выбор способа построения предметов карты](explanation/content-pipeline/choosing-item-presentation.md)
  сравнивает предметы без геометрии спрайта и с ней
- [Текст и локализация](how-to/content/text-and-localization.md)
- [Формат эффектов](how-to/content/effect-format.md)
- [Формат и runtime частиц](how-to/content/particle-format.md)
- [Форматы шрифтов и компоновка текста](how-to/content/font-format.md)
- [Аудио](how-to/content/audio.md) и [видео](how-to/content/video.md)

Каждое руководство ссылается на сгенерированный справочник, если движок владеет
декларативной грамматикой или машиночитаемым контрактом. Игра владеет своими
каталогами, балансом, заданиями, диалогами, визуальной политикой и политикой
локализации.

## Устройство среды выполнения

- [Архитектура движка](explanation/architecture/index.md) и
  [дерево исходников](contributing/source-tree/index.md) объясняют, где должен
  находиться код конкретного поведения.
- [Модель сущностей и свойств](explanation/entity-and-property-model/index.md),
  [карты, движение и геометрия](explanation/maps-and-movement.md),
  [полномочия и сеть](explanation/authority-and-networking/index.md) и
  [хранение данных](explanation/persistence/index.md) — фасад базы, очередь
  commit, согласованные с backend снимки и журналы восстановления — описывают
  переиспользуемую модель мира.
- [Клиентская среда выполнения](explanation/runtime/client.md),
  [серверная среда выполнения](explanation/runtime/server.md),
  [frontend и рендеринг](explanation/rendering/index.md),
  [разделение клиента и обновление](explanation/runtime/client-updater.md) и
  [доставка ресурсов по требованию](explanation/runtime/resource-delivery.md)
  описывают процессы и слой представления.
- [Среда выполнения скриптов](explanation/scripting-runtime/index.md),
  [скрипты Managed C#](how-to/scripting/managed-csharp.md),
  [нативные скрипты C++](how-to/scripting/native-cpp.md),
  [жизненный цикл и конкурентность скриптов](how-to/scripting/lifecycle-and-concurrency.md),
  [стиль и рефакторинг AngelScript](how-to/scripting/style-and-refactoring.md) и
  [удалённые вызовы](reference/scripting/remote-calls.md) задают переиспользуемый
  скриптовый контракт.
- [Frontend и рендеринг](explanation/rendering/index.md) описывает нативные
  примитивы рендеринга и ввода Engine; высокоуровневые GUI-библиотеки принадлежат проекту.

## Инструменты и проверка изменений

- [Интерактивное руководство Mapper](how-to/tools/mapper-interactive.md) описывает
  повседневное редактирование карт, историю, безопасное сохранение и визуальную
  проверку.
- [Инструменты Mapper](how-to/tools/mapper.md) описывают жизненный цикл Mapper,
  автоматизацию скриптами, детерминированные снимки и headless-интеграцию.
- [Инструменты создания частиц](how-to/tools/particle-authoring.md) и
  [просмотрщики анимации и частиц](how-to/tools/animation-particle-viewers.md)
  описывают сфокусированную визуальную проверку.
- [Игровое и интеграционное тестирование](how-to/testing/gameplay-and-integration.md),
  [тестирование](contributing/testing/index.md),
  [отладка](troubleshooting/debugging.md) и
  [профилирование](how-to/quality/profiling.md) помогают выбрать достаточные
  доказательства для изменения.
- [Agent Protocol](how-to/agent-protocol.md),
  [исполняемый пример протокола](../../Examples/AgentSample/README.ru.md) и
  [MCP gateway](how-to/project/agent-mcp.md) определяют интерфейс агентов
  движка для автоматизации и ИИ-клиентов и его границу безопасности.

## Справочники

- [Приложения](reference/applications.md) перечисляют точки входа исполняемых
  файлов и библиотек.
- [Интерфейс проекта CMake](reference/cmake/index.md) содержит точные параметры,
  стадии, hooks и доступные проекту helper-функции.
- [CLI BuildTools](reference/buildtools/index.md) и
  [CLI вспомогательных инструментов](reference/helper-cli/index.md) содержат
  полученные из парсеров команды, аргументы, значения по умолчанию, варианты и
  точный вывод справки.
- [Сгенерированные API и метаданные](reference/metadata/index.md) описывают
  поток аннотаций исходного кода, codegen, сгенерированных моделей и публикации.
- [Essentials](reference/native/essentials.md) задаёт нативный фундамент,
  строгий порядок include, словарь выделения памяти и карту подсистем.
- [Индекс публичных контрактов](reference/public-contract/index.md) связывает все домены
  сгенерированных контрактов и их метки стабильности.
- [Владение методами Script API](reference/script-api/method-ownership.md)
  группирует нативные экспорты скриптов по стороне выполнения и типу получателя.
- [Справочник нативных расширений](reference/native-extension/index.md) описывает
  роли, hooks, fallback и сгенерированные привязки.
- [Матрица поддержки платформ](reference/platforms/support-matrix.md) фиксирует
  доказательства для заявлений о поддержке.

Канонические машиночитаемые модели находятся в
[`Docs/generated/`](../generated/). ИИ-клиентам, читающим сайт, следует начинать с
[`llms.txt`](https://fonline.ru/llms.txt), использовать
[`docs-manifest.json`](https://fonline.ru/docs-manifest.json) для стабильных метаданных
документов и загружать [`llms-full.txt`](https://fonline.ru/llms-full.txt), только когда
нужен ограниченный самостоятельный корпус.

## Сопровождение движка и документации

- [Сопровождение документации](contributing/documentation/index.md) задаёт
  владение источниками, сверку ревизий, порядок регенерации и доказательства для
  рецензирования.
- [Процесс перевода](contributing/documentation/translation.md) задаёт английский
  источник, русское зеркало, глоссарий, хеши актуальности и паритет кода.
- [Публикация сайта](contributing/documentation/site-publication.md) определяет
  маршрут GitHub Pages/Jekyll, локальный просмотр, собранный артефакт и
  production-проверки `fonline.ru`.
- [Управление изменениями контрактов](contributing/contract-change-management.md)
  классифицирует изменения сгенерированных моделей и решения по ломающим
  изменениям.
- [Проверка примеров документации](contributing/documentation/snippets.md) и
  [оценка документации для ИИ](contributing/documentation/ai-evaluation.md)
  задают проверки исполняемых примеров, поиска и доказательств.
- [Структура нативных классов](contributing/coding-contracts/class-layout.md) и
  [сопровождение сторонних библиотек](contributing/third-party/) определяют
  низкоуровневые правила для разработчиков движка.

Активный production-план и история проверок остаются в
[`Docs/ProductionDocumentationPlan.md`](https://github.com/cvet/fonline/blob/master/Docs/ProductionDocumentationPlan.md),
[`Docs/_meta/DocumentationBacklog.md`](https://github.com/cvet/fonline/blob/master/Docs/_meta/DocumentationBacklog.md) и
[`Docs/_meta/DocumentationVerificationReport.md`](https://github.com/cvet/fonline/blob/master/Docs/_meta/DocumentationVerificationReport.md)
до запланированного переноса в `_meta/` с долговечными редиректами.

## Граница ответственности

Документация движка владеет переиспользуемым поведением среды выполнения,
инструментами, сборочными и платформенными контрактами, форматами,
сгенерированными API и соглашениями нативного и скриптового кода. Подключающий
проект владеет конкретным игровым контентом, правилами продукта, политикой
развёртывания, учётными данными сервисов и проектными командами.

Нормативные процедуры Engine должны выполняться из отдельной копии движка и не
должны зависеть от файлов Last Frontier, TLA или другого проекта. Внешние
проекты могут давать привязанные к ревизии доказательства, но переиспользуемые
helpers и регрессионные тесты, на которых основана гарантия Engine, должны
находиться в этом репозитории.

Агенты с checkout начинают с [AGENTS.md](../../AGENTS.md) и исходных руководств; сборники для читателей сайта — необязательные результаты сборки.
