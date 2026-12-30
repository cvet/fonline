---
layout: default
title: Инструменты сборки FOnline Engine
permalink: /BuildTools/README.ru.html
locale: ru
document_id: buildtools-readme
---
<!-- docs-translation: {"document_id":"buildtools-readme","locale":"ru","source_path":"BuildTools/README.md","source_sha256":"073fdcebc8c2d43896ddd1cefec09df6663129625df33610f6e34e5527c5a5d6"} -->
# Инструменты сборки FOnline Engine

## Скрипты сборки

Сборка обычно начинается во встраивающем проекте. Поддерживаемый рабочий
процесс описан в [Build Workflow](../Docs/ru/how-to/build/), а этот файл содержит
команды и входные переменные, относящиеся к BuildTools.

Точная поверхность команд основного `buildtools.py` генерируется из его
исполняемого parser. Используйте [справочник BuildTools CLI](../Docs/ru/reference/buildtools/index.md)
или [каноническую JSON-модель](../Docs/generated/cli.json), а не поддерживайте
отдельный список команд вручную.

`buildtools.py` требует Python 3.12 или новее (`MIN_PYTHON_VERSION`; он передаёт
`onexc=` в `shutil.rmtree`). Каждая команда, включая `host-check`, сначала
сравнивает запущенный интерпретатор с этим минимумом и останавливается с
`BuildTools requires Python 3.12 or newer, but <path> is Python <version>`;
интерпретатор Python 2 не может разобрать файл и останавливается с `SyntaxError`.
Обёртки выбирают интерпретатор, удовлетворяющий минимуму: скрипты `.sh`
подключают `find-python.sh`, который пробует `python3`, затем самый новый
`python3.N` из `PATH`, затем `python`; скрипты `.cmd` вызывают `find-python.cmd`,
а `prepare-win-workspace.ps1` проверяет так же, пробуя `py -3`, затем `python`.
Если ни один кандидат не подходит, обёртка завершается с
`Python 3.12 or newer not found`.

Скрипты-помощники движка имеют отдельную поверхность на основе manifest.
Используйте [справочник helper CLI](../Docs/ru/reference/helper-cli/index.md) или
[каноническую JSON-модель](../Docs/generated/helper-cli.json) для codegen,
компиляции Mono, покрытия, оркестрации gameplay-тестов, проверки импортов
Windows 7, Android-device, локального web-сервера и MSI-команд. Исполняемые
parser владеют синтаксисом; `HelperCliInterface.json` владеет назначением,
аудиторией, владельцем вызова и явной границей с основным CLI и packager.

`gameplay_test_runner.py` выполняет проверенные multi-process smoke manifest с
ожиданием готовности, обязательными/запрещёнными маркерами, единым deadline
сценария, очисткой и компактным JSON-отчётом. Его переиспользуемый тестовый
контракт и реальное доказательство headless server/client описаны в
[Gameplay- и integration-тестирование](../Docs/ru/how-to/testing/gameplay-and-integration.md).

`agent_client.py` является эталонным клиентом стандартной библиотеки для
экспериментального протокола агентов движка: он находит hosts по их endpoint
files и вызывает tools, операции, resources и события. Он читает токены из
переменной окружения, отклоняет удалённые endpoint без явного разрешения и
проверяется через [Agent Protocol](../Docs/ru/how-to/agent-protocol.md) и
запускаемый [образец протокола](../Examples/AgentSample/README.ru.md). Пакет
`agent_mcp` предоставляет agent hosts MCP-клиентам через stdio и запускает роли
приложения с включённым host; см. [MCP gateway агентов](../Docs/ru/how-to/project/agent-mcp.md).

Возможности деклараций пакетов и payload, реализованные в `package.py`,
моделируются в `PackageInterface.json`, проверяются по реализации и отображаются
в [справочнике package interface](../Docs/ru/reference/packages/index.md).
Конкретная матрица `DefinePackage(...)` встраивающего проекта остаётся
собственностью проекта.

Роли и hooks нативных расширений моделируются в
`NativeExtensionInterface.json`, проверяются по текущему поведению CMake/codegen
и отображаются в [справочнике нативных расширений](../Docs/ru/reference/native-extension/index.md).
Рекомендации по authoring и совместимости находятся в [Нативные расширения](../Docs/ru/how-to/native-extensions.md).

Грамматика прототипов и правила валидации версионируются в
`PrototypeFormatInterface.json`; `docs_prototype_format.py` проверяет живые
parser/baker anchors, выводит встроенный каталог metadata properties и строит
[справочник формата прототипов](../Docs/ru/reference/prototype-format/index.md).
Руководство по authoring и миграции находится в
[Формат прототипов](../Docs/ru/how-to/content/prototype-format.md).

Грамматика карт, владение размещением, нормализация Mapper и правила baking по
сторонам версионируются в `MapFormatInterface.json`; `docs_map_format.py`
проверяет живые loader/baker/mapper anchors, выводит встроенный каталог свойств
Map/Critter/Item и строит [справочник формата карт](../Docs/ru/reference/map-format/index.md).
Руководство по authoring находится в [Map Format](../Docs/ru/how-to/content/map-format.md).

Грамматика описания моделей, входные mesh, правила композиции и compile-time
лимиты версионируются в `ModelFormatInterface.json`; `docs_model_format.py`
сравнивает все допустимые написания с `ModelDescriptionParser::ParseToken` и
строит [справочник формата моделей](../Docs/ru/reference/model-format/index.md).
Руководство по authoring находится в [формате моделей](../Docs/ru/how-to/content/model-format.md).

Синтаксис text pack, нормализация языков, `$Text` прототипов, runtime lookup и
цветовые теги renderer версионируются в `TextFormatInterface.json`;
`docs_text_format.py` проверяет живые source anchors, выводит языки по умолчанию
и имена генерируемых пакетов прототипов и строит
[справочник текстового формата](../Docs/ru/reference/text-format/index.md).
Руководство по authoring находится в
[Текст и локализация](../Docs/ru/how-to/content/text-and-localization.md).

Секции эффектов, состояние pass/render, встроенные shader resources, backend
outputs, runtime caching и script control версионируются в
`EffectFormatInterface.json`; `docs_effect_format.py` проверяет живые
baker/renderer/runtime anchors, выводит compile-limit defaults и строит
[справочник формата эффектов](../Docs/ru/reference/effect-format/index.md).
Руководство по authoring находится в [Effect Format](../Docs/ru/how-to/content/effect-format.md).

Форматы исходных изображений, композиция FOFRM, legacy selectors имён файлов,
записи baked sprite, стандартные runtime factories, atlases, caches и
валидация версионируются в `ImageFormatInterface.json`; `docs_image_format.py`
проверяет живые baker/client/test anchors, выводит оба extension registry и
строит [справочник изображений](../Docs/ru/reference/image-format/index.md).
Руководство по authoring находится в
[Форматы изображений и спрайтов](../Docs/ru/how-to/content/image-format.md).

Particle XML, зарегистрированные объекты SPARK, `SparkQuadRenderer`, поведение
редактора, raw-copy delivery, runtime caches/render paths и интеграции
версионируются в `ParticleFormatInterface.json`; `docs_particle_format.py`
выводит живые registry, descriptors, покрытие редактора, extensions и settings
и строит [справочник particle format](../Docs/ru/reference/particle-format/index.md).
Руководство по authoring находится в
[Формат и исполнение частиц](../Docs/ru/how-to/content/particle-format.md).

Привязка TrueType-лиц, шрифт по умолчанию, цветные лица, конвертер bitmap-шрифтов,
layout текста, rendering flags, inline colors и валидация версионируются в
`FontFormatInterface.json`; `docs_font_format.py` проверяет binding, resource,
enum, atlas, cache, converter и shipped-face anchors и строит
[справочник формата шрифтов](../Docs/ru/reference/font-format/index.md).
Руководство по authoring находится в
[форматы шрифтов и компоновка текста](../Docs/ru/how-to/content/font-format.md).

Запекание WAV/Ogg, runtime decoding Vorbis, playback handles и spatial updates,
идентификация по точному пути, mixing и поведение silent/headless
версионируются в `AudioInterface.json`; `docs_audio.py` выводит живые baker, resource, decoder, frontend, setting и test evidence и строит
[справочник audio](../Docs/ru/reference/audio/index.md). Руководство по authoring
находится в [Audio Resources and Playback](../Docs/ru/how-to/content/audio.md).

Доставка Ogg/Theora, декодирование ресурса целиком, поведение fullscreen
queue/input/music, embedded playback, rendering и пробелы в проверках
версионируются в `VideoInterface.json`; `docs_video.py` выводит живые decoder,
client, script, rendering, raw-copy, dependency и test evidence и строит
[справочник video](../Docs/ru/reference/video/index.md). Руководство по интеграции
находится в [Video Resources and Playback](../Docs/ru/how-to/content/video.md).

Engine не владеет high-level GUI library и не генерирует справочник GUI
runtime. Маршрут владения и проверки описан в [границе интеграции GUI](../Docs/ru/how-to/runtime/gui.md);
high-level GUI libraries и declarative formats принадлежат подключающим проектам.

Владение публичными примерами, порядок, точные Engine pins, compatibility lanes,
governance files, исключения source staging и release gates версионируются в
`Examples/PublicRepositories.json`; `docs_examples.py` проверяет общий overlay,
материализует чистый review candidate только когда точный checkout Engine чист
и доступен удалённо, создаёт
[реестр публичных примеров](../Docs/ru/reference/public-examples/index.md) и
проверяет внешние candidate repositories перед публикацией.

Сценарии валидации можно запускать по одному или группой одной командой:

```bash
Engine/BuildTools/validate.sh unit-tests
Engine/BuildTools/validate.sh android-arm64-client linux-client linux-server
```

Обычная validation target `unit-tests` выбирает toolchain нативного host:
MSVC на Windows, Xcode на macOS и Clang на Linux. Sanitizer validators остаются
явно platform-specific.

Python regression tests BuildTools находятся в `Engine/BuildTools/tests/` и
могут запускаться напрямую:

```bash
pytest -q Engine/BuildTools/tests
```

Тесты, которые выполняют конфигурацию, сборку или скрипты CMake, используют общий таймаут подпроцесса `CMAKE_TIMEOUT_SECONDS` из `Engine/BuildTools/tests/_timeouts.py`: 600 секунд, если переменная окружения `FO_TEST_CMAKE_TIMEOUT` не задаёт другое положительное число секунд. На загруженном хосте увеличивайте его, а не правьте отдельные тесты.

## Структура CMake

Все внутренние CMake modules находятся в `Engine/BuildTools/cmake`.
Публичная точка входа `Init.cmake` сохранена в корне `Engine/BuildTools`;
поэтапная реализация CMake находится в `Engine/BuildTools/cmake/stages/`, а
helpers - в `Engine/BuildTools/cmake/helpers/`.
`cmake/ProjectInterface.json` является версионированной документационной моделью
project options, порядка stages, entrypoints, hooks и выбранной поверхности
helpers. Configure-time authority остаётся у `Init.cmake` и файлов стадий и
helper-команд; структурный тест отклоняет расхождения реализации с моделью.
Используйте сгенерированный
[справочник CMake project interface](../Docs/ru/reference/cmake/index.md) или его
[каноническую JSON-модель](../Docs/generated/cmake.json), а не копируйте
декларации из файлов реализации stages. Для принадлежащих проекту targets и
SDK используйте [Проектные зависимости](../Docs/ru/how-to/native-extensions/project-dependencies.md).
Текущая ревизия не имеет объявленной helper-команды project libraries и
использует привязанное к ревизии integration state `FO_*_LIBS`.
Исполняемый opt-in starter project находится в `Engine/Examples/MinimalProject`
и предоставляет свой локальный validator. Он не является target текущего
обязательного workflow Engine.

## Генераторы документации

- `docs_api.py` запускает существующий metadata parser `codegen.py` в режиме только чтения, применяет source-owned классификации `///@ ApiContract` и записывает/проверяет `Docs/generated/api.json`.
- `docs_api_diff.py` предоставляет слой сравнения native symbols, включая overload families и source-owned stability.
- `docs_contract_diff.py` сравнивает модели native API, CMake, main CLI, package, helper CLI, native-extension, prototype-format, map-format, model-format, text-format, effect-format, image-format, particle-format, font-format, audio, video и Agent Protocol в одном отчёте по паре revisions и требует точных dispositions общего ledger для baseline-public или model-contract breaks.
- `docs_public_api.py` записывает/проверяет канонические EN/RU индексы контрактов и корневой legacy-маршрут `PUBLIC_API.md` из всех семнадцати машинных моделей и их сгенерированных human references; native inventory counts и default stability никогда не поддерживаются вручную.
- `docs_external_evidence.py` проверяет pinned Last Frontier/TLA discovery inventory, owner review policy, dispositions, priorities, Engine/planned targets и детерминированный внутренний отчёт. При наличии обоих точных checkout он также доказывает через `git cat-file`, что каждый записанный путь существует в pinned commit.
- `docs_cmake.py` проверяет `cmake/ProjectInterface.json` и записывает/проверяет `Docs/generated/cmake.json`, английский справочник Markdown в `Docs/en/reference/cmake/` и устойчивые указатели маршрутов в `Docs/generated/cmake/`.
- `docs_cli.py` загружает исполняемый parser `argparse` из `buildtools.py` и записывает/проверяет `Docs/generated/cli.json`, точный английский справочник Markdown на основе help в `Docs/en/reference/buildtools/` и устойчивые указатели маршрутов в `Docs/generated/cli/`.
- `docs_helper_cli.py` проверяет `HelperCliInterface.json`, доказывает полное покрытие inventory `create_parser()` и записывает/проверяет `Docs/generated/helper-cli.json`, точный английский справочник Markdown на основе help в `Docs/en/reference/helper-cli/` и устойчивые указатели маршрутов в `Docs/generated/helper-cli/`.
- `docs_native_extension.py` проверяет документационную модель native roles/hooks по текущим данным CMake/codegen и записывает/проверяет `Docs/generated/native-extension.json` вместе со страницами roles, hooks и bindings.
- `docs_prototype_format.py` проверяет `PrototypeFormatInterface.json` по живым parser/baker sources, выводит применимость встроенных entity/property из metadata и записывает/проверяет `Docs/generated/prototype-format.json` вместе со страницами syntax, property и validation.
- `docs_map_format.py` проверяет `MapFormatInterface.json` по живым loader/baker/mapper/runtime sources, выводит данные Map/Critter/Item property и ItemOwnership из metadata и записывает/проверяет `Docs/generated/map-format.json` вместе со страницами syntax, property, baking и validation.
- `docs_model_format.py` проверяет `ModelFormatInterface.json` по живому model parser, mesh baker, client runtime, limits и tests, затем записывает/проверяет `Docs/generated/model-format.json` вместе со страницами syntax, token, composition, asset, animation и validation.
- `docs_text_format.py` проверяет `TextFormatInterface.json` по text-pack, baker, runtime, script API, settings, renderer и test sources, затем записывает/проверяет `Docs/generated/text-format.json` вместе со страницами syntax, language, prototype-text, runtime и validation.
- `docs_effect_format.py` проверяет `EffectFormatInterface.json` по effect baker, render-effect/runtime/cache/script API, backend conventions, project limits и tests, затем записывает/проверяет `Docs/generated/effect-format.json` вместе со страницами syntax, render-state, resource, baking, runtime и validation.
- `docs_image_format.py` проверяет `ImageFormatInterface.json` по ImageBaker, FOFRM/import sources, стандартному client factory/sheet/atlas/cache behavior и tests, затем записывает/проверяет `Docs/generated/image-format.json`, канонические английские страницы в `Docs/en/reference/image-format/` и совместимые маршруты в `Docs/generated/image-format/`.
- `docs_particle_format.py` проверяет `ParticleFormatInterface.json` по raw-copy settings, SPARK XML/registry/descriptors, Engine renderer, ParticleEditor, client runtime, script/model integrations и tests, затем записывает/проверяет `Docs/generated/particle-format.json` вместе со страницами XML, object, renderer, tooling, runtime, integration и validation.
- `docs_audio.py` проверяет `AudioInterface.json` по conversion/passthrough `AudioBaker`, indexing и Vorbis decoding `AudioManager`, script playback handles/spatial updates, frontend conversion/mixing, headless behavior и native-test inventory, затем записывает/проверяет `Docs/generated/audio.json` вместе со страницами format, delivery, decoding, playback и validation.
- `docs_video.py` проверяет `VideoInterface.json` по raw-copy settings, декодированию Ogg/Theora, fullscreen queue/input/music/drawing, embedded script playback, renderer behavior, dependencies и native-test inventory, затем записывает/проверяет `Docs/generated/video.json` вместе со страницами format, delivery, decoding, fullscreen, embedded и validation.
- `docs_agent_protocol.py` проверяет `AgentProtocol.json` по reference client и константам нативного agent host, затем записывает/проверяет `Docs/generated/agent-protocol.json` вместе со страницами wire, method, scope/event, security и integration/validation.
- `docs_package.py` проверяет документационную модель package и исполняемый parser `package.py`, затем записывает/проверяет `Docs/generated/package.json` вместе со страницами package reference.
- `docs_examples.py` проверяет `Examples/PublicRepositories.json` и governance overlay, записывает/проверяет `Docs/generated/public-examples.json` и его registry page, материализует source-ready example в новом чистом candidate directory и проверяет metadata внешнего repository, точные gitlink pins, обязательные файлы и байты provenance file.
- `docs_reference.py` отображает каноническую модель API в совместимый с GitHub Pages Markdown в `Docs/en/reference/script-api/` и `Docs/ru/reference/script-api/`, а устойчивые указатели маршрутов - в `Docs/generated/api/`.
- `docs_metadata.py` строго декодирует project-baked `Metadata.fometa-server/client`, проверяет согласованность обеих сторон и записывает/проверяет принадлежащий проекту JSON/Markdown catalog remote calls.
- `docs_inventory.py` записывает/проверяет независимый inventory export methods, native tests и setting declarations.
- `docs_localization.py` обеспечивает полное двуязычное покрытие, проверяет glossary, стабильные locale targets, нормализованные English hashes, точные переведённые fences и language-preserving links, затем записывает/проверяет `docs-manifest.json#/translation_status`.
- `docs_description_translations.py` инвентаризирует обращённый к читателю текст в 19 генерируемых контрактных моделях, применяет проверенный русский overlay со стабильными ID, отклоняет повторяющиеся, неизвестные, устаревшие, меняющие тип или код записи и записывает/проверяет `Docs/generated/description-translation-status.json`. Закоммиченный каталог требует `complete`: у каждой инвентаризированной записи должен быть актуальный перевод, иначе проверка падает.
- `docs_ai_delivery.py` проецирует `Docs/documentation-manifest.json` и канонический Markdown в корневые `llms.txt`, ограниченный `llms-full.txt` и публичный `docs-manifest.json`; он нормализует content hashes и отклоняет stale, oversized или non-deterministic output.
- `docs_site.py` разрешает manifest-owned stable document IDs в проверенные localized Jekyll navigation data, ограниченные статические English/Russian search indexes и публичный version/locale/legacy-route catalog; он отклоняет неизвестные, дублированные или пропущенные top-level pages, route collisions, неоднозначные canonical targets, отсутствующие locale pairs, cross-locale search ownership и oversized или stale output.
- `docs_ai_eval.py` проверяет версионированный standalone task set в `Docs/ai-evaluation.json` по manifest и той же компактной search model, которую использует browser, затем записывает/проверяет `Docs/generated/ai-evaluation-report.json` с ranks, evidence checks, success rate и MRR.
- `docs_ai_model_eval.py` необязательно запускает изолированные задачи через локальную модель Ollama, сохраняя точные хеши inputs/prompts/model, потоковые raw attempts, наблюдения evidence и возобновляемое состояние задач в игнорируемом `Workspace/ai-evaluation/`. Он повторяет ограниченные дословные decision- и query-relevant-разделы найденных документов-кандидатов рядом с инструкцией ответа, сохраняя rubric ответа скрытым; это локальный инструмент проверяемых свидетельств, а не CI dependency.
- `docs_ai_model_review.py` создаёт, финализирует и проверяет компактные semantic reviews для raw-прогонов семейств моделей; `--require-run` дополнительно доказывает сохранённый raw SHA-256 и встроенные метаданные прогона.
- `docs_snippets.py` инвентаризует каждый fence в public/current/human documents, применяет language/harness contract из `SnippetPolicy.json`, записывает/проверяет `Docs/generated/snippets.json` и при необходимости требует реальные parser Bash и PowerShell без выполнения команд.
- `docs_diagrams.py` проверяет `DocumentationDiagrams.json`, alt/caption markup owning document, source provenance, canvas bounds, node overlap и local-only SVG safety; он записывает/проверяет desktop/mobile SVG variants для трёх teaching diagrams вместе с `Docs/generated/diagrams.json` с точными hashes.
- `docs_screenshots.py` проверяет `DocumentationScreenshots.json`, точные PNG bytes/dimensions, alt/caption markup owning document, capture environment, source provenance и recapture triggers; он записывает/проверяет `Docs/generated/screenshots.json` с точными image, manifest и source hashes.
- `docs_site_artifact.py` проверяет готовое дерево Jekyll `_site` по route catalog и source artifacts. Он отклоняет отсутствующие current/available-locale routes, изменённые или отсутствующие static endpoints, неверные canonical URL/languages, отсутствующие accessibility landmarks/names, duplicate IDs и сломанные ссылки на публикуемые локальные ресурсы; CI сохраняет его JSON report.
- `docs-browser/audit.mjs` локально обслуживает готовое дерево `_site` и применяет зафиксированный lock-файлом Playwright Chromium вместе с axe-core для проверки каждого route на desktop и mobile ширине. Он отклоняет нарушения WCAG 2.2 A/AA, runtime/resource errors, горизонтальную прокрутку уровня страницы, сломанный responsive layout и keyboard failures в skip navigation, search, theme, copy и mobile focus-trapped drawer; CI сохраняет JSON и screenshots.
- `docs_validate.py` проверяет documentation manifest, локальные links/anchors, source ownership, Pages contract и freshness каждого generated artifact.

Запускайте их сфокусированные тесты и проверки из корня движка. Публичные контрактные модели, их генерируемые Markdown-справочники, проверенные SVG/PNG-изображения и переводы остаются версионированными и меняются только через свои генераторы. `docs-manifest.json`, endpoints `llms`, индексы навигации и поиска и каталоги валидации — игнорируемые build outputs: их пересобирает `docs_prepare.py`, а публичные корневые endpoints лежат в `Workspace/Documentation/`, как описано в [документации](../Docs/ru/contributing/documentation/index.md). Generated output нельзя редактировать вручную.

Материализуйте review candidate только из чистого, удалённо доступного точного
Engine commit:

```bash
python BuildTools/docs_examples.py --stage-repository minimal-multiplayer --engine-revision "$(git rev-parse HEAD)" --output Workspace/fonline-minimal-multiplayer
```

```bash
python -m unittest discover -s BuildTools/tests -p "test_docs*.py"
cmake -P BuildTools/tests/validate_project_interface.cmake
cmake -P BuildTools/tests/validate_native_extension_interface.cmake
cmake -P BuildTools/tests/validate_package_interface.cmake
python BuildTools/docs_cmake.py --check
python BuildTools/docs_cli.py --check
python BuildTools/docs_helper_cli.py --check
python BuildTools/docs_native_extension.py --check
python BuildTools/docs_prototype_format.py --check
python BuildTools/docs_map_format.py --check
python BuildTools/docs_model_format.py --check
python BuildTools/docs_text_format.py --check
python BuildTools/docs_effect_format.py --check
python BuildTools/docs_image_format.py --check
python BuildTools/docs_particle_format.py --check
python BuildTools/docs_font_format.py --check
python BuildTools/docs_audio.py --check
python BuildTools/docs_video.py --check
python BuildTools/docs_agent_protocol.py --check
python BuildTools/docs_package.py --check
python BuildTools/docs_examples.py --check
python BuildTools/docs_public_api.py --check
python BuildTools/docs_external_evidence.py --check
python BuildTools/docs_inventory.py --check
python BuildTools/docs_localization.py --check --enforce-complete
python BuildTools/docs_description_translations.py --check
python BuildTools/docs_diagrams.py --check
python BuildTools/docs_screenshots.py --check
python BuildTools/docs_snippets.py --check --external
python BuildTools/docs_site.py --check
python BuildTools/docs_ai_eval.py --check
python BuildTools/docs_site_artifact.py --site-dir _site
npm ci --prefix BuildTools/docs-browser
npx --prefix BuildTools/docs-browser playwright install chromium
npm --prefix BuildTools/docs-browser run audit
python BuildTools/docs_ai_delivery.py --check
python BuildTools/docs_validate.py
```

### Компилятор проектов Effekseer

`Source/Tools/EffekseerCompiler.h/.cpp` является нативным C++ module,
скомпилированным в `BakerLib`. Для каждого фиксированного Editor-1.80.5 /
project-version-3 `.efkproj` он проверяет XML profile и возвращает raw `SKFE`
bytes вместе со ссылочными textures, models, sounds и curves. `ParticleBaker`
вызывает module напрямую и проверяет каждый результат vendored Effekseer Core
перед публикацией.

`ParticleBaker` разрешает dependency paths внутри физического directory resource
source проекта и хранит snapshot path/size/write-time для каждого эффекта в
`<BakeOutput>/.baker-cache/Effekseer/`. Исходный проект и dependency snapshot
независимо инвалидируют производный `.efk`; после изменений кода compiler
используйте `ForceBakeResources`. Изменённый эффект перекомпилируется по
требованию без invalidation несвязанных эффектов во время focus-triggered
resource reindex Mapper.

Compiler не линкуется в runtime clients и не упаковывается с ними. Нативные
Baker и Mapper hosts используют его, когда derived resources устарели; Web
clients используют заранее подготовленные host `.efk` resources.

### Developer bundle Effekseer Editor

Зафиксированный upstream Effekseer Editor собирается как отдельный Windows
win64 developer tool. Он независим от `FO_EFFEKSEER_PARTICLES` и не представлен
как Engine CMake option, application target или универсальный target
`buildtools.py build`. Поэтому runtime builds никогда не получают toolchain
Editor или его Viewer/UI libraries.

Собирайте и размещайте его через общую точку входа auxiliary tools:

```powershell
$env:FO_OUTPUT = (Get-Location).Path
python Engine\BuildTools\buildtools.py build-auxiliary effekseer-editor Release
```

Скрипт собирает managed .NET 10 UI и нативные Viewer/material tools в
изолированных output directories, затем размещает self-contained payload.
Languages, fonts, icons, meshes, `LICENSE_TOOL`, material editor и Direct3D
11/OpenGL material compilers являются частью payload. Запись GIF отключена в
этой сборке FOnline, что исключает неиспользуемую зависимость libgd; обычное
редактирование и интерактивный preview Editor остаются доступными.

Адаптация FOnline ориентирована на исходники. **Save** и **Save As** в Editor
принимают только `.efkproj` и атомарно записывают нормализованный UTF-8 XML без
BOM. Stock preview Editor предназначен для authoring iteration; preview Mapper
встраивающего проекта остаётся финальным путём проверки через renderer FOnline
и capability gate.

Переиспользуемая package schema не имеет Effekseer-specific binary role.
Встраивающий проект доставляет отдельно размещённый tool через общую package
declaration `INCLUDE <source-path-glob> <target-path-in-pack>`. Source globs
задаются относительно `FO_OUTPUT_PATH`; packager заменяет принадлежащее ему
target tree и обновляет существующий `SingleZip` без duplicate или stale entries.

## Переменные окружения сборки

Build scripts (sh/cmd) можно вызывать из каталога `BuildTools` (например,
`./build.sh`) или из корня repository (например, `BuildTools/build.sh`).
Перед запуском build scripts можно задать следующие переменные окружения.

BuildTools использует только project-specific overrides с префиксом `FO_`.
Любой объявленный project-interface option можно переопределить одноимённой
переменной окружения; точный список и precedence находятся в
[сгенерированном справочнике options](../Docs/ru/reference/cmake/options.md).
Стандартные tool variables `ANDROID_HOME`, `ANDROID_SDK_ROOT` и
`ANDROID_NDK_ROOT` зарезервированы для запускаемых внешних инструментов и не
читаются как inputs BuildTools.

#### FO_ENGINE_ROOT

Путь к корневому каталогу repository FOnline.
Если не задан, используется каталог на один уровень выше запускаемого script
file (вне `BuildTools`, в корне repository).

*По умолчанию: `$(dirname ./script.sh)/../`*
*Пример: `export FO_ENGINE_ROOT=/mnt/d/fonline`*

#### FO_WORKSPACE

Путь к каталогу хранения всех промежуточных build files.
По умолчанию сборка выполняется в каталоге `Workspace` внутри текущего каталога.

*По умолчанию: `$PWD/Workspace`*
*Пример: `export FO_WORKSPACE=/mnt/d/fonline-workspace`*

#### FO_ANDROID_HOME / FO_ANDROID_SDK_ROOT / FO_ANDROID_NDK_ROOT

Необязательные явные overrides Android SDK и NDK для BuildTools. Если они не
заданы, BuildTools использует подготовленные workspace locations, а затем
системный fallback `/usr/lib/android-sdk` в Linux, когда он доступен.

#### FO_CLANG_FORMAT

Необязательный явный путь к binary `clang-format`, используемому
`buildtools.py format-source`. Binary всё равно должен проходить gate версии 20.
Если переменная не задана, BuildTools ищет в системном `PATH` сначала
`clang-format-20`, затем `clang-format`. Встраивающий проект может направить
formatter Engine на собственный pinned или bundled binary.

## Подготовка общего workspace

Общие части workspace подготавливаются через `buildtools.py` и оборачиваются
platform-specific scripts.

- Linux: `Engine/BuildTools/prepare-workspace.sh`
- macOS: `Engine/BuildTools/prepare-mac-workspace.sh`
- Windows: `Engine/BuildTools/prepare-win-workspace.ps1`

Общий flow охватывает:

- `toolset`
- `emscripten`
- `android-sdk`
- `android-ndk`
- `dotnet`
- `xwin`
- `wix`
- `msan-libcxx`

Установка системных пакетов Linux является явной и отделена от подготовки
workspace:

- `common-packages`
- `linux-packages`
- `web-packages`
- `android-packages`
- `windows-cross-packages`
- `msi-packages`
- `newest-clang-packages`
- `all-packages`

Workspace features `web`, `android-arm64` и `windows-cross` не
устанавливают apt packages. На чистом host сначала передайте соответствующий
feature `*-packages`. `all-packages` устанавливает все группы выше, включая
`php-cli` и `msi-packages` с toolset MSI installer `wixl`, кроме
`newest-clang-packages`: этот компилятор нужен только validator
`linux-newest-clang`. Поскольку apt
существует только на host-provisioning path, ни одна часть `prepare-workspace`
не устанавливает системные пакеты, а параллельные CI jobs не конкурируют за apt
lock.

Проверки host prerequisites также доступны через основной tool:

- `buildtools.py host-check linux`
- `buildtools.py host-check macos`
- `buildtools.py host-check windows`

Для сборок Apple нужен Xcode: `buildtools.py build mac client Release` собирает
macOS-клиент встраивающего проекта, а `buildtools.py build ios client Release`
выбирает iOS toolchain `SIMULATOR64`. Этот toolchain по умолчанию использует
`x86_64`; архитектура Mono `iossimulator` следует нормализованному процессору
нативной цели (`x64`) и не зависит от build host. Цель устройства `OS64`
использует `ios/arm64`. Сборки для симулятора не проверяют подпись и запуск на
устройстве.

Для backend Managed запускайте на Apple host `buildtools.py validate managed-mac-client`,
`managed-ios-simulator-client` или `managed-ios-device-client`. Эти явные
Release-сценарии включают скрипты Managed и отключают AngelScript в
принадлежащем Engine проверочном проекте. Сценарий устройства выбирает `OS64` и
отключает подпись кода; сценарий симулятора сохраняет `SIMULATOR64`/x64. Они
собирают закреплённый Mono runtime и линкуют нативный client, но не
устанавливают и не запускают приложение. Выбор `managed-apple` в запускаемом
вручную workflow `validate` охватывает macOS x64/arm64 и оба сценария iOS без
входов встраивающего проекта.

`tests/test_apple_managed_architecture.py` конфигурирует настоящую стадию Init с
включёнными скриптами Managed и проверяет идентификаторы runtime симулятора и
устройства без Apple SDK. Нативная линковка и исполнение Managed по-прежнему
требуют сборки на соответствующем Apple host и проверок runtime.

Для backend Native C++ запускайте на Linux host `buildtools.py validate native-scripting-server`
или `native-scripting-client`. Они компилируют server или client
принадлежащего Engine проверочного проекта с включённым `FO_NATIVE_SCRIPTING`.
Обе проверки запускает job `native-scripting` в workflow `validate`.

Host wrapper scripts делегируют unified-команде подготовки workspace:

- `buildtools.py prepare-host-workspace linux ...`
- `buildtools.py prepare-host-workspace windows ...`
- `buildtools.py prepare-host-workspace macos ...`

Каждый host принимает только features, которые на нём что-то подготавливают:
Linux принимает группы пакетов выше, а также `toolset`, `web`, `android-arm32`,
`android-arm64`, `android-x86`, `dotnet`, `windows-cross`, `msan-libcxx` и `all`;
Windows принимает `toolset`, `web`, `wix` и `all`; macOS не принимает ни одного,
поэтому `prepare-host-workspace macos` только выполняет проверку host. Любое
другое имя завершается с кодом 2 и сообщением со списком имён, которые принимает host. Обёртки
превращают слово `check` в `--check` и передают все остальные аргументы без
изменений, поэтому единственным владельцем этого словаря остаётся
`buildtools.py`, а feature с опечаткой приводит к ошибке, а не отбрасывается.

Версия Emscripten фиксируется `Engine/ThirdParty/emscripten` и устанавливается
в `Workspace/emsdk`. В Windows BuildTools запускает `emsdk.py` собственным
`sys.executable`: другой, устаревший `python`, стоящий раньше в `PATH`, не должен
влиять на подготовку закреплённого SDK.

Примеры:

```bash
python3 Engine/BuildTools/buildtools.py prepare-workspace toolset
python3 Engine/BuildTools/buildtools.py prepare-workspace emscripten
python3 Engine/BuildTools/buildtools.py prepare-workspace android-ndk dotnet
python3 Engine/BuildTools/buildtools.py prepare-workspace wix
python3 Engine/BuildTools/buildtools.py prepare-workspace msan-libcxx
python3 Engine/BuildTools/buildtools.py prepare-workspace toolset emscripten android-ndk dotnet --check
python3 Engine/BuildTools/buildtools.py prepare-host-workspace linux web-packages web dotnet
```

Workspace `toolset` всегда включает baker и отключает runtime-приложения и
тесты. `FO_BUILD_ASCOMPILER` он оставляет значению по умолчанию из
`SetOptionValues` встраивающего проекта, поэтому проекты с AngelScript могут
подготовить свой compiler, а проекты только с Managed не получают несовместимый
принудительный override.

`wix` доступен только в Windows и подготавливает portable release WiX v3,
закреплённый `Engine/ThirdParty/wix`, в `Workspace/wix3`. Downloads используют
`FO_DOWNLOAD_MIRROR`, как и другие workspace archives, и до распаковки проходят
проверку SHA-256. `package.py` находит этот directory относительно input output,
поэтому global install и постоянное изменение `PATH` не требуются. POSIX package
hosts продолжают использовать подготовленную команду `wixl`.

`msan-libcxx` доступен только в Linux и намеренно исключён из feature workspace
`all` по умолчанию, потому что загружает соответствующие исходники LLVM и
собирает `libc++`, `libc++abi` и `libunwind` с MemorySanitizer instrumentation.
Runtime build также передаёт `BuildTools/sanitizers/msan-runtime-ignorelist.txt`,
чтобы libunwind не выдавал self-report для ABI register snapshots во время
разворачивания C++ exception или sanitizer report. Validator
`unit-tests-san-memory` автоматически подготавливает его перед конфигурацией
`San_Memory`; используйте явную workspace-команду только для предварительного
прогрева CI host или отладки runtime build. Подготовка исходников Mono для Linux
также инициализирует каждый объект POSIX signal action и публикует его байты
через weak runtime hook MSan для ограниченной диагностики. Это не делает
неинструментированный runtime и сгенерированный JIT-код совместимыми с MSan,
поэтому сборки со скриптами Managed отклоняют `San_Memory*`. Они отклоняют и
`San_Thread`: протокол stop-the-world в Mono построен на сигналах и не создаёт
рёбер happens-before в TSan runtime процесса, поэтому корректная nursery
collection сообщает о ложных гонках даже при отключённом concurrent sweeper SGen.
Unit validators без Managed сохраняют блокирующее покрытие нативного кода MSan и
TSan. Маркер исходников Linux инвалидирует уже подготовленные runtimes при
изменении этого patch.

Linux hosts могут подготовить Windows cross-compilation SDK/CRT через ту же
обёртку:

```bash
bash Engine/BuildTools/prepare-workspace.sh windows-cross-packages windows-cross
bash Engine/BuildTools/prepare-workspace.sh windows-cross
python3 Engine/BuildTools/buildtools.py prepare-workspace xwin
python3 Engine/BuildTools/buildtools.py build win64 client Release
python3 Engine/BuildTools/buildtools.py build win32 client Release
```

Feature `windows-cross-packages` устанавливает/проверяет Linux prerequisites.
Wrapper feature `windows-cross` и прямая команда `prepare-workspace xwin`
работают только с workspace: они используют версию xwin, зафиксированную в
`Engine/ThirdParty/xwin`, подготавливают деревья SDK/CRT для `x86` и `x86_64` в
`Workspace/xwin` и намеренно пропускают установку системных пакетов для заранее
подготовленных CI hosts. `buildtools.py` сначала выполняет splat основной
архитектуры, затем объединяет library directories вторичной архитектуры из
изолированных splat, чтобы избежать shared-symlink race xwin при
одном multi-arch вызове. Каждый splat передаёт `--http-retry 5`, поэтому
временные ошибки чтения тела Microsoft CDN повторяются до отказа подготовки.

Для `win32` `buildtools.py` передаёт `CMAKE_SYSTEM_PROCESSOR=x86`; toolchain
сохраняет library paths `x86` из xwin и принудительно использует
`clang-cl --target=i686-pc-windows-msvc`, чтобы compiler probes CMake не
создавали x64 objects для x86 link.

## Исправление регистра путей checkout

```bash
python3 Engine/BuildTools/buildtools.py repair-checkout-case
python3 Engine/BuildTools/buildtools.py repair-checkout-case --check
```

Команда рекурсивно, включая submodules, переименовывает элементы рабочего
дерева, чей регистр на диске отличается от имени в git. Case-only rename
корректно записывается в index, но на файловой системе без учёта регистра git
переписывает только имена файлов: существующий каталог навсегда сохраняет старое
написание. Поэтому повторно используемый checkout продолжает отдавать устаревшее
имя, хотя поиск ресурсов и include остаётся регистрозависимым.

Симптом проявляется далеко от причины: присутствующий на диске файл считается
отсутствующим при baking. Обычно страдают долгоживущие checkout на собственных
Windows runners; свежий clone не воспроизводит проблему. Поэтому CI на таких
runners должен выполнять команду сразу после checkout.

`--check` только сообщает о расхождении и завершается с ненулевым кодом, не
изменяя рабочее дерево. Если index одновременно содержит один путь в двух
вариантах регистра, команда называет оба и отказывается что-либо исправлять:
это неоднозначный tracked collision, требующий решения владельца.

## Отладочный workflow Web в Windows

Локальный отладочный flow Web в Windows использует общие команды:

- `buildtools.py build web client RelWithDebInfo`
- `buildtools.py package-web-debug`

Для оптимизированной browser build используйте:

- `buildtools.py build web client Release`

Упакованная browser build создаётся в
`Workspace/web-debug/<ProjectDevName>-Client-<Config>-Web` и может обслуживаться
генерируемым helper `web-server.py`.

## Отладочный workflow Android

Локальный отладочный flow Android использует общие команды.

Поддерживаемые identifiers Android platform: `android-arm32`, `android-arm64`
и `android-x86`.

Развёртывание на device основано на ADB по Wi-Fi. На целевом device должна быть
включена wireless debugging, и при запросе Android он должен быть спарен с этим
host.

- `buildtools.py build android-arm64 client RelWithDebInfo`
- `buildtools.py package-android-debug <ProjectDevName> android-arm64 <Config>`
- `android_device.py --workspace-root Workspace connect`

Сначала необходимо подготовить части workspace Android SDK и NDK. Используйте
`android-packages` только на чистом Linux host, которому ещё нужны системные
пакеты:

- `bash Engine/BuildTools/prepare-workspace.sh android-arm64`
- `bash Engine/BuildTools/prepare-workspace.sh android-packages android-arm64`

Упакованная Android build создаётся в
`Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android` как готовый
к сборке Gradle project. Сборка и развёртывание:

```bash
python3 Engine/BuildTools/android_device.py --workspace-root Workspace connect
cd Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android
./gradlew assembleDebug
python3 Engine/BuildTools/android_device.py --workspace-root Workspace install --apk Workspace/android-debug/<ProjectDevName>-Client-<Config>-Android/app/build/outputs/apk/debug/app-debug.apk
python3 Engine/BuildTools/android_device.py --workspace-root Workspace launch --activity com.example.game/.FOnlineActivity

# Pass the host address for a project config that expects a remote server.
python3 Engine/BuildTools/android_device.py --workspace-root Workspace launch-game --activity com.example.game/.FOnlineActivity
```

`launch-game` автоматически определяет LAN IP host, который достигает
выбранного Wi-Fi Android device, и передаёт его как runtime override
`ClientNetwork.ServerHost`. Благодаря этому упакованный client
`RemoteSceneLaunch` подключается обратно к host server без редактирования baked
config files.

Android читает stored APK resource packs напрямую. Activity передаёт APK asset URI
через `Common.ResourcesPath`, а также `Common.UserWritablePath` и `Common.CachePath`.

Версия Android SDK command-line tools фиксируется
`Engine/ThirdParty/android-sdk` и устанавливается в `Workspace/android-sdk`.
BuildTools использует интерфейс `android sdk install` этого пакета с отключённой
метрикой; устаревший путь через `sdkmanager` не используется.

Версия Android NDK фиксируется `Engine/ThirdParty/android-ndk` и
устанавливается в `Workspace/android-ndk`.

Шаблон Gradle project находится в `Engine/BuildTools/android-project/`, фиксирует
Android Gradle Plugin 9.3.0 с Gradle 9.5.0, компилирует исходники Java на уровне
языка 17 и использует tokens `$PLACEHOLDER$`, которые `package.py` заменяет при
packaging.
Значения Android configuration поступают из baked effective config выбранного
`SubConfig`, поэтому overrides sub-config влияют на APK metadata. Bake разрешает
build-host directives `$ENV`/`$FILE`; `package.py` не разрешает
`$TARGET_ENV`/`$TARGET_FILE`. Android SDK, которым нужна application manifest metadata,
могут использовать settings
`Android.ManifestMetaData.<android:name> = <android:value>`; packager создаёт из
них entries `<meta-data>` внутри `<application>`. Gradle setup SDK может
использовать `Android.GradleMavenRepository.<name> = <url>` и
`Android.GradleDependency.<name> = <Gradle dependency statement>` для
добавления package-config-specific Maven repositories и entries
`dependencies { ... }`. Package-specific Java sources могут использовать
`Android.JavaSource.<name> = <path/to/File.java>`; packager копирует каждый
непустой source в namespace сгенерированного app package и заменяет
`$PACKAGE$` / `$CONFIG$`.

Packaging release APK для Android подписывает artifact. Настройте signing через
`Android.Keystore`, `Android.KeystorePassword`, `Android.KeyAlias` и
`Android.KeyPassword` в main config или sub-config проекта. `package.py` читает их
из baked config и не разрешает `$TARGET_ENV{...}` и `$TARGET_FILE{...}`, поэтому
настоящий пароль попал бы в baked config. Оставляйте эти settings пустыми и
подписывайте production APK в защищённой project-owned стадии. `package.py` передаёт
`Android.KeystorePassword` и `Android.KeyPassword` в Gradle через переменные
окружения `FO_ANDROID_RELEASE_STORE_PASSWORD` и
`FO_ANDROID_RELEASE_KEY_PASSWORD`, а не записывает их в сгенерированный Gradle
project. При ручной сборке сгенерированного Gradle project задайте эти
переменные перед `./gradlew assembleRelease`; если signing settings пусты,
packaging использует fallback на Gradle debug signing key, чтобы
сгенерированные package APK оставались устанавливаемыми на development devices.
Полная граница описана в [Security and Secrets](../Docs/ru/how-to/release/security-and-secrets.md).

При packaging APK Gradle использует `GRADLE_USER_HOME` внутри текущего workspace
output tree вместо общего `~/.gradle`, поэтому параллельные CI package jobs не
конкурируют за глобальные Gradle caches.

`android_device.py` сначала вызывает `adb mdns services`, показывает найденные
Android Wi-Fi endpoints как нумерованный список, кеширует выбранный endpoint в
`Workspace/android-debug/device-endpoint.txt` и предлагает ручной ввод
`IP[:port]`, если discovery ничего не вернул.

После сборки каждый клиентский и серверный пакет ресурсов открывается повторно:
как пакеты `.fores`, записанные на диск, так и ZIP-пакет в памяти, встраиваемый в
исполняемый файл. Packaging проверяет точный список записей и читает все данные.
У пакета `.fores` проверяются хеши заголовка, пакета, содержимого и файлов, у встроенного ZIP -
CRC каждой записи, поэтому повреждённый архив
ресурсов останавливает сборку пакета до того, как попадёт в загружаемый клиент
или в источник обновлений сервера.

При сбое MSI compiler/linker его native file, ICE или Windows Installer
diagnostic остаётся в build log до завершения packaging. На Windows `candle`
и `light` считают предупреждения ошибками. Генератор подавляет только ICE91:
все создаваемые MSI явно устанавливаются per-user в `LocalAppDataFolder`,
поэтому предупреждение о смешанной области установки к ним неприменимо.
Первый запуск `light` сохраняет ICE validation и буферизует вывод до его
классификации; успешный link или окончательный сбой затем публикует вывод.
Только точное сообщение о недоступности Windows Installer service выбирает
одну повторную попытку того же link с `-sval`. При её успехе устаревшие строки
`error` не выводятся, чтобы MSBuild не принял успешный custom target за сбой.
Любая ошибка authoring, linker или обычной ICE завершает процесс сразу;
ошибка повторной попытки также остаётся фатальной.

Embedding build может задать `FO_RESOURCE_ARCHIVE_CACHE_HELPER` как Python
helper с интерфейсом `restore|store|release --key <sha256> --archive <path>`.
До сжатия `package.py` хеширует стабильные имена и содержимое entries вместе с
compression level и минимальным выигрышем. Код 0 от `restore` предоставляет готовый archive, 2 означает
miss; после miss проверенный archive передаётся `store`, а прерванная запись
вызывает `release`. Код 3 сообщает о недоступности optional cache и отключает
следующие вызовы helper в этом package process. Обычные проверки entry list, хешей и
распакованных данных обязательны независимо от источника archive. Повторный идентичный archive
в одном процессе копируется из первого проверенного результата без нового
вызова helper.

`-resource-pack-jobs N` (или `FO_RESOURCE_PACK_JOBS`, по умолчанию 1) ограничивает
создание независимых архивов ресурсов `N` spawned processes. Каждый worker
выполняет полный writer, cache protocol и проверки целостности. Одинаковое имя
pack или физический путь назначения остаётся у одного worker, сохраняя порядок
и локальное переиспользование между server/client outputs. Parent принимает
идентичности проверенных архивов и ждёт workers до runtime-specific rewriting
ресурсов или cleanup после сбоя. Группы распределяются по объёму исходных bytes,
начиная с крупнейших. Каждый batch сохраняет состояние unavailable cache между
своими архивами, поэтому число неудачных optional-cache probes ограничено числом
workers для invocation.

## Нативные библиотеки скриптов других целей

Bake собирает нативные библиотеки скриптов только для цели своего хоста. Пакет,
который загружает их и на другой цели, например Linux-сервер из пакета,
запечённого на Windows, собирает эту цель из сгенерированного проекта того же
bake, потому что библиотека другого bake не совпадает с его метаданными:

```bash
# On the bake host: copy the generated sources, without the build tree in them
python Engine/BuildTools/buildtools.py native-scripts-export --output NativeScriptsProject
# On a host of the target, in a checkout of the same sources
python Engine/BuildTools/buildtools.py native-scripts-build linux --project NativeScriptsProject --output NativeScripts/Linux-x64
# Where the package is made, before MakePackage-<Name>
python Engine/BuildTools/buildtools.py native-scripts-install --libraries NativeScripts/Linux-x64 --baking Workspace/output/Baking
```

`native-scripts-export` читает проект, который пишет бейкер: `NativeScript.GeneratedDir` главного
конфига, а при пустом значении `GeneratedSource/NativeScripts` toolset-сборки, если `--project` не
указывает другой.
`native-scripts-build` принимает `linux`, `win64`, `win32`, `win64-win7` или `win32-win7`,
собирает библиотеки runtime-ролей, которые определяет проект, тулчейном этой
платформы (Ninja и Clang 20 на Linux, генератор Visual Studio с платформой и
тулсетом `build` на Windows), проверяет импорты библиотеки `-win7`, как у
клиента Windows 7, и раскладывает библиотеки и PDB клиентской библиотеки Windows
как `<Pack>/NativeScripts/` выпечки. `native-scripts-install` копирует их в выпечку и вносит в
`Resources.usage.json`, поэтому упаковка выбирает их как запечённые; файл вне
этой раскладки или из пака, которого bake не создавал, отвергается до первого
копирования. Клиенты Web, Android и iOS линкуют клиентскую библиотеку статически
и ни один из шагов им не нужен.

`--sanitizer address` или `--sanitizer undefined` инструментирует библиотеки для
сервера, собранного с этим санитайзером, в отдельном дереве сборки (Windows
принимает только `address`), так что прогон под санитайзером покрывает код
модулей, а не загружает неинструментированные библиотеки bake. Рядом с каждой
разложенной библиотекой лежит `<library>.inputs`, ключ входов её роли из
экспортированного проекта; `native-scripts-install` в выпечку его не переносит.
Бейкер, у которого `NativeScript.PrebuiltDir` указывает на такой каталог, берёт
библиотеку с ключом его собственных исходников вместо сборки, поэтому хост без
тулчейна C++ печёт с библиотеками, собранными в другом месте из тех же исходников.
`--baker` собирает для такого бейкера и библиотеку Baker; `native-scripts-install`
её не переносит, потому что её не несёт ни один пакет.

## Packaging: изменение binary после сборки

Полный workflow declaration, build/bake/package, platforms, signing,
provenance, acceptance и recovery приведён в
[Упаковка и выпуск](../Docs/ru/how-to/release/packaging.md). Эта секция описывает
детали реализации BuildTools.

`package.py` внедряет несколько значений в уже слинкованные binaries вместо
повторной компиляции для каждого package. Каждая цель является placeholder
фиксированной ёмкости, зарезервированным во время компиляции через
`FO_KEEP_DATA_SYMBOL`, чтобы linker сохранил array. Функция
`patch_data(file, marker, data, max_size)` изменяет его на месте: находит marker,
записывает `data` с padding `#` до `max_size` и проверяет, что размер файла не
изменился. Ничего не перемещается, не сжимается, не шифруется и не генерируется:
layout файла до и после одинаков, меняются только зарезервированные data bytes.
Изменяемые области содержат прозрачный **текст** identity/config, а не code:

- `PACKAGED_BUILD_NAME` - marker `###NotPackaged###`, array на 128 bytes. Строка identity package/build; каждый runtime variant изменяет собственную. ApplicationInit переносит её в snapshot settings, из которого runtime читает `Common.Packaged` и `GetPackagedRuntimeName()`.
- `INTERNAL_CONFIG` - markers `###InternalConfig###...` / `###InternalConfigEnd###`, фиксированная движком ёмкость 40000 bytes. Подключаемые проекты не могут менять размер baked bootstrap config blob.
- Embedded resources - ёмкость `FO_EMBEDDED_DATA_CAPACITY` (400000). Пакет Embedded несёт шрифт движка по умолчанию
  `Fonts/FOnline-Regular.ttf` (около 290 КБ в сжатом виде); проект, задающий собственную ёмкость, должен держать
  сжатый пакет в её пределах.

`package.py` также переписывает PE PDB path (`patch_pe_pdb_path`) и tokens
`$PLACEHOLDER$` Android Gradle.

> **Примечание для антивирусов:** большая placeholder region, изменяемая после
> сборки, внешне напоминает packer/dropper stub, но здесь это только прозрачный
> текст config/identity в зарезервированных data arrays: code не создаётся, не
> расшифровывается и не выполняется. Это документировано, чтобы release engineer
> или AV reviewer мог подтвердить безопасность. Не делайте ёмкости больше
> необходимого и добавляйте packaging step в allowlist. Любое product-specific
> antivirus exception фиксируйте в release-документации встраивающего проекта.

## Packaging: подпись кода Windows

Упакованные Windows binaries можно подписать во время release, чтобы повысить
доверие antivirus/SmartScreen к client. Self-update flow загружает и запускает
runtime DLL, поэтому неподписанный client является главным heuristic trigger.
Signing **выключен по умолчанию**, текущее поведение - unsigned, и не привязан к
конкретному tool:

- Задайте `Packaging.CodeSigningHook` в main config проекта как **исполняемый script** на packaging host.
- Во время `finalize_output`, до любого шага Zip/Tar/Wix/Raw, `package.py` вызывает `<hook> <absolute-pe-path>` один раз для **каждого `*.exe`/`*.dll`** в package tree: launcher executables, включая OpenGL variant, runtime DLL и client-runtime **update payloads**. Подпись после patch покрывает финальные bytes; охват всего дерева подписывает archives, MSI и updater payloads.
- Hook обязан завершаться с `0`; ненулевой код **останавливает package**, поэтому release, для которого запросили signing, не выйдет unsigned. Hook должен запускаться непосредственно на host: shebang и `chmod +x` в Linux либо `.cmd`/`.bat`/`.exe` в Windows.
- Hook владеет tool, certificate, timestamp URL и **secrets**. Храните passwords/tokens в environment variables, но не в repository или main config. Всегда используйте **timestamp** RFC-3161, чтобы signatures сохранялись после окончания cert.

Для публично доверенных signatures соблюдайте актуальные требования CA и
provider к хранению ключей; не предполагайте, что обычный `.pfx` на диске
допустим. Hook остаётся provider-neutral. Примеры форм интеграции:

```bash
# 1) Azure Trusted Signing on a Windows host through signtool and the provider dlib.
#    Azure credentials come from environment variables (AZURE_* / managed identity).
#    sign_windows.cmd  (args: %1 = file)
#    signtool sign /v /fd SHA256 /tr http://timestamp.acs.microsoft.com /td SHA256 ^
#      /dlib "%TRUSTED_SIGNING_DLIB%" /dmdf "%TRUSTED_SIGNING_METADATA_JSON%" "%~1"

# 2) SSL.com eSigner CodeSignTool on a Linux packaging host (Java). Credentials/TOTP come from env.
#    sign_windows.sh  (args: $1 = file)
#    CodeSignTool sign -username="$ESIGNER_USER" -password="$ESIGNER_PASS" \
#      -totp_secret="$ESIGNER_TOTP" -input_file_path="$1" -override

# 3) osslsigncode on Linux with a PKCS#11 cloud-HSM certificate or hardware token.
#    sign_windows.sh  (args: $1 = file)
#    tmp="$(mktemp)"; osslsigncode sign -pkcs11module "$PKCS11_MODULE" -key "$PKCS11_KEY_ID" \
#      -certs "$CERT_PEM" -h sha256 -n "Example Game" -i https://example.com \
#      -ts http://timestamp.digicert.com -in "$1" -out "$tmp" && mv -f "$tmp" "$1"
```

Для Android signing остаётся в Gradle, как описано в Android workflow выше;
этот hook предназначен только для Windows.

## Ключи защищённого канала

Статический ключ сервера для [сетевого канала](../Docs/ru/explanation/authority-and-networking/#защищённый-канал) создаётся на том хосте, который хранит секрет:

```bash
python3 BuildTools/secure_channel_key.py generate /path/to/channel.key
python3 BuildTools/secure_channel_key.py public /path/to/channel.key
```

`generate` записывает 64 шестнадцатеричных знака в новый файл, доступный только владельцу, не перезаписывает существующий файл и выводит публичный ключ для закрепления в клиентах. `public` повторно выводит публичную половину имеющегося секрета. Для работы нужен только стандартный Python.

Локальные и тестовые запуски, которым нужна стабильная одноразовая идентичность, используют `ensure-pair`:

```bash
python3 BuildTools/secure_channel_key.py ensure-pair Workspace/Channel.key Workspace/Channel.pub
```

Команда сохраняет существующий секрет или создаёт новый так же, как `generate`, затем записывает публичный ключ во второй файл и выводит его. Запускаемые примеры вызывают её перед каждым запеканием и хранят оба файла в игнорируемом `Workspace/`; такая пара никогда не является production-идентичностью.

## Форматирование исходного кода

`buildtools.py format-source` форматирует файлы `.cpp`, `.h` и `.cs` дерева
`Source/` Engine с помощью clang-format; файлов `.fos` в этом дереве нет. Проект
форматирует собственный AngelScript, вызывая импортируемую функцию
`format_files(clang_format, root, patterns)` с шаблоном `*.fos`; она применяет
исправление `fix_fos_nullable_suffix` к каждому форматируемому файлу `.fos`. `discover_clang_format()` разрешает binary в
таком порядке: override `FO_CLANG_FORMAT`, если задан, затем
`clang-format-20`/`clang-format` из `PATH`; разрешённый binary должен сообщать
major version 20. Затем BuildTools восстанавливает nullable и named-argument
forms AngelScript, которые clang-format разбирает как C++. Полный контракт и
граница встраивающего проекта описаны в
[руководстве по стилю AngelScript и рефакторингу](../Docs/ru/how-to/scripting/style-and-refactoring.md).
`buildtools.py format-content` форматирует принадлежащие движку форматы контента
проекта, его `.fomain` и файлы прототипов, а с `--fos <glob>` и его AngelScript
через тот же wrapper; см.
[Форматирование файлов игрового контента](../Docs/ru/how-to/project/format-content.md).

## Срок временной совместимости

Native/managed обработка старых сборок и временные отказы/исключения CMake используют общий датированный маркер; все три формы перечислены во [временной совместимости](../Docs/ru/reference/native/essentials.md#временная-совместимость). `temporary_compat.py` сообщает все места с данным идентификатором и падает после истечения срока:

```bash
python3 BuildTools/temporary_compat.py # engine Source and BuildTools/cmake, including inactive branches
python3 Engine/BuildTools/temporary_compat.py Engine/Source Engine/BuildTools/cmake CMakeLists.txt SourceExt Scripts
python3 BuildTools/temporary_compat.py --report # every marker and the days it has left
```

`--today YYYY-MM-DD` фиксирует дату для проверки. Сценарию достаточно стандартной библиотеки Python; его тесты находятся в `tests/test_temporary_compat.py`, а workflow `validate` запускает и тесты, и саму проверку.

## Тестовые шрифты

`generate_test_fonts.py` строит три TrueType-шрифта, которые растеризуют модульные тесты Engine (`Test_FontRasterizer`, `Test_FontManager`), и записывает их в `Source/Tests/Test_FontFixtures.h`. Глифы — прямоугольники, нарисованные скриптом, поэтому фикстура не содержит сторонних данных шрифтов, а каждая проверяемая тестом метрика следует из чисел скрипта. Один шрифт сдвигает глиф вверх на пиксель в родном байт-коде TrueType, чтобы доказать, что принудительный автохинтинг игнорирует родные инструкции. Результат побайтово одинаков между запусками. Нужен `fontTools`:

```bash
python3 BuildTools/generate_test_fonts.py
```

## Конвертер bitmap-шрифтов

Движок рисует текст только TrueType-лицами. `bitmap_font_to_ttf.py` преобразует созданный bitmap-шрифт (текстовый
дескриптор `.fofnt` с изображением или бинарный BMFont v3 `.fnt` с одной страницей) в лицо:

- один пиксель bitmap равен 100 единицам шрифта, а родной размер — шаг строки шрифта (`LineHeight + YAdvance`), поэтому
  лицо, привязанное в этом размере, воспроизводит компоновку bitmap; родной размер вне диапазона 1..255 отклоняется;
- одноцветный шрифт встраивает bitmap как 8-битный страйк `EBDT`/`EBLC` в родном размере, который FreeType рисует
  пиксель в пиксель, и несёт контуры, трассированные по покрытию глифов (potrace), для всех остальных размеров;
- `--strike SOURCE`, повторяемый, добавляет bitmap-шрифт, нарисованный для другого размера, ещё одним страйком; размер
  задаёт его шаг строки. Часть глифов основного источника в нём можно пропустить, а глиф, которого нет в основном
  источнике, повтор размера и многоцветный шрифт отклоняются;
- `--outlines FACE` берёт контуры из другого лица TrueType или OpenType, приведённые к единицам этого лица, и
  трассирует только глифы, которых в том лице нет;
- многоцветный шрифт становится слоями `COLR` v0 поверх палитры `CPAL`, по одному слою на каждый различный цвет пикселя;
- пустая программа `prep` не даёт FreeType автоматически хинтовать лицо, а результат побайтово одинаков между запусками.

```bash
python3 BuildTools/bitmap_font_to_ttf.py SOURCE.fofnt OUTPUT.ttf --family "Name" [--style Regular]
    [--strike OTHER_SIZE.fofnt ...] [--outlines FACE.ttf] [--check]
```

`--check` преобразует в памяти и завершается ошибкой, если `OUTPUT` отсутствует или отличается от свежего
преобразования. Исходные bitmap-источники лиц, которые поставляет Engine, не входят в Engine: они хранятся в репозитории
`fonline-historical-stuff`, папка `FontSources`. Конвертеру нужны `fontTools`, Pillow, `numpy` и `potracer`;
закоммиченные лица получены с fontTools 4.68.0, Pillow 12.3.0, numpy 2.5.1 и potracer 0.0.4 - версиями, которые
workflow `validate` ставит для `tests/test_bitmap_font_to_ttf.py`.

## Документация pipeline

Актуальное руководство по staged CMake pipeline находится в
[конвейер BuildTools](../Docs/ru/reference/cmake-and-buildtools/pipeline.md).

Packaged-профили полны относительно нуля: `ConfigBaker` опускает типизированные нули
и сохраняет все ненулевые объявленные значения. `Common.ResourcesPath` — единый каталог
ресурсов runtime. Клиентская раздача сервера находится в дочернем `Client`.
Native-роли и baked-ресурсы должны происходить из одной согласованной сборки и одного bake.
