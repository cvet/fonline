---
layout: default
title: Анализ потокобезопасности
locale: ru
document_id: thread-safety-analysis
permalink: /Docs/ru/contributing/coding-contracts/thread-safety-analysis.html
---

# Анализ потокобезопасности
<!-- docs-translation: {"document_id":"thread-safety-analysis","locale":"ru","source_path":"Docs/en/contributing/coding-contracts/thread-safety-analysis.md","source_sha256":"084fab9888f4262bcfba7267d02b6f1fdabfaf7672fa044e6b93300536e0911f"} -->
Движок аннотирует обычные mutex с помощью
[Clang Thread Safety Analysis](https://clang.llvm.org/docs/ThreadSafetyAnalysis.html)
(TSA), чтобы неправильная работа с блокировками, например обращение к
защищённому состоянию без mutex, отсутствие требуемой capability или возврат с
удерживаемой блокировкой, становилась **ошибкой компиляции** на каждом toolchain
Clang. Анализ статический и не имеет runtime-стоимости; он дополняет, но не
заменяет runtime-проверки и тесты конкурентности.

> TSA является дополнительной защитой для **обычных mutex с лексической
> областью действия**. Он намеренно не моделирует кооперативные и динамически
> получаемые схемы блокировок; см. раздел «Исключения».

> Об exception safety при получении блокировки, в частности почему
> постусловие выданного `EntityLock` использует `FO_STRONG_ASSERT`, см.
> [Exception Safety](exception-safety.md).

## Toolchain и обязательность

- В `BuildTools/cmake/stages/Init.cmake` анализ включён для каждого compiler id
  Clang: native `clang`, `clang-cl`, AppleClang, Emscripten и Android NDK. Он
  входит в предупреждения собственных целей, каждое из которых является ошибкой:
  `-Wthread-safety` вместе с группами `beta`, `reference-return` и, если
  компилятор её знает, `pointer`. Группа beta проверяет объявленный порядок
  блокировок, две другие отвергают защищённые данные, которые покидают
  блокировку через возвращённую ссылку или аргумент-указатель. Clang 20 группу
  `pointer` не знает, в CI её проверяет [job `newest-clang`](../testing/). MSVC и GCC TSA не
  реализуют, поэтому авторитетным gate является **сборка Clang**.
- `python BuildTools/native_safety_audit.py lock-annotations` закрывает пробел
  самого анализа: он ничего не говорит о mutex, который не упомянут ни в одной
  аннотации. Аудит отвергает такой mutex, а также любой mutex или lock из `std::`
  за пределами Essentials и SDK нативных скриптов
  ([аудит безопасности нативного кода](../../how-to/project/native-safety-audits.md)).
- Макросы `FO_TSA_*` разворачиваются в `__attribute__((...))` только при
  `__clang__`; для остальных компиляторов это no-op, поэтому аннотированный код
  без изменений собирается MSVC/GCC.
- Сторонние цели не получают этих флагов, а сторонние заголовки подключены как
  системные, поэтому TSA анализирует только собственный код движка и
  подключающего проекта.

## Зачем нужны обёртки mutex из `fo::`

Проект использует платформенную STL, а libc++ отключена. Ни MS STL, ни
libstdc++ не аннотируют `std::mutex` / `std::shared_mutex` как capabilities.
Поэтому `FO_TSA_GUARDED_BY(std_mutex_member)` выдал бы сообщение о требуемой
capability и ничего не проверил. Защищённое состояние должно использовать
аннотированные примитивы движка из `Source/Essentials/Threading.h`.

Это **прямые замены std-аналогов** с теми же именами в snake_case и теми же
методами, поэтому в месте блокировки достаточно заменить `std::` на `fo::`:

| Тип | Оборачивает / повторяет | Назначение |
|------|-------------------------|------------|
| `fo::mutex` | `std::mutex` | состояние только с exclusive-доступом |
| `fo::shared_mutex` | `std::shared_mutex` | состояние с reader/writer-доступом |
| `fo::recursive_mutex` | `std::recursive_mutex` | состояние, под блокировкой которого код вызывает код, блокирующий его снова; предпочитайте обычный mutex с вспомогательными функциями `*Locked` |
| `fo::atomic_mutex` | park/wake поверх атомарного состояния | короткие critical sections из `noexcept` code, где ошибку получения OS mutex невозможно сообщить |
| `fo::scoped_lock<T>` | `std::scoped_lock` / `std::lock_guard` | exclusive RAII guard для любого mutex из строк выше; CTAD: `scoped_lock lk {m}` |
| `fo::shared_lock<T>` | `std::shared_lock` | shared reader guard для `shared_mutex` |
| `fo::unique_lock<T>` | `std::unique_lock` | exclusive guard с ручными `lock()`/`unlock()`, пригодный для `std::condition_variable_any` |

`std::scoped_lock`, `std::unique_lock` и `std::shared_lock` непрозрачны для
анализатора в платформенной STL, поэтому в проверяемых местах нужны guard из
`fo::`. Код движка находится внутри `FO_BEGIN_NAMESPACE`, где имена применяются
без квалификатора. Подключайте `Threading.h`; он расположен низко в Essentials,
до `HashedString`, и доступен даже низкоуровневым заголовкам.

Condition variables используют `std::condition_variable_any`, принимающий
любой Lockable, включая `fo::unique_lock`. Передавайте guard прямо в `wait`:

```cpp
unique_lock lock {_dataLocker};
_workSignal.wait(lock, [this]() FO_TSA_REQUIRES(_dataLocker) { return _ready; });
```

## Аннотирование mutex

1. Используйте `mutex` / `shared_mutex` и объявляйте его **до** защищаемых полей.
2. Добавьте `FO_TSA_GUARDED_BY(_locker)` ко всем защищённым полям данных.
3. В местах блокировки замените `std::scoped_lock`/`std::lock_guard` на
   `scoped_lock`, `std::shared_lock` на `shared_lock`, обычный exclusive
   `std::unique_lock` на `scoped_lock`, а `std::unique_lock` с condition variable
   или ручным relock на `unique_lock`; сам cv замените на
   `std::condition_variable_any`. Всегда используйте brace initialization:
   `scoped_lock lock {mutex};`, `shared_lock lock {mutex};`.
4. На private helper, предполагающий уже удерживаемую блокировку, ставьте
   `FO_TSA_REQUIRES(_locker)` для exclusive или
   `FO_TSA_REQUIRES_SHARED(_locker)` для read-доступа.
5. На public method, который сам берёт блокировку, ставьте
   `FO_TSA_EXCLUDES(_locker)`: тогда вызов под этой блокировкой становится
   ошибкой компиляции, а не deadlock.
6. Для двух вложенных mutex один раз объявите порядок:
   `FO_TSA_ACQUIRED_BEFORE(_innerLocker)` на внешнем. Анализ сравнивает порядок
   только тех блокировок, которые видит в одной функции; остальное покрывает
   описанная ниже проверка во время выполнения.
7. Mutex, который не защищает ни одного поля, например упорядочивает
   последовательность вызовов, назовите в `FO_TSA_EXCLUDES` или
   `FO_TSA_REQUIRES` на функциях этой последовательности.
8. У hand-written RAII guard пометьте класс `FO_TSA_SCOPED_CAPABILITY`,
   конструктор `FO_TSA_ACQUIRE(mutex)`, деструктор `FO_TSA_RELEASE()`; move
   constructor, если он есть, требует `FO_TSA_NO_ANALYSIS`.

> Не помещайте атрибут между `()` и trailing `-> type`. Для аннотированных
> методов используйте ведущий return type, например
> `bool try_lock() FO_TSA_TRY_ACQUIRE(true)`.
>
> `fo::thread`, то есть handle задачи пула и результат
> `threading::run_thread`, также объявлен в `Threading.h` в namespace `fo`.

## Порядок блокировок во время выполнения

Статический анализ не видит порядок, который складывается из нескольких функций
или объектов. В конфигурациях `Debug*` и в сборках с санитайзерами, кроме
`San_Thread`, каждый mutex из `fo::` дополнительно запоминает, какие блокировки
брались, пока он удерживался. Первое получение, которое замыкает цикл, в любом
потоке и в любой момент, останавливает процесс и выводит стек обратного получения,
поэтому возможный deadlock обнаруживается, даже если два потока ни разу в нём не
встретились. Та же проверка останавливает поток, который дважды блокирует
нерекурсивный mutex или освобождает mutex, которым не владеет.

Проверку выбирает `FO_LOCK_ORDER_CHECK`; ею владеет `lock_order_tracker` в
`Threading.h`, а в остальных конфигурациях он не порождает кода. Трекеры
используют одну общую блокировку: она упорядочила бы потоки для ThreadSanitizer и
скрыла от него гонки, а инверсии блокировок ThreadSanitizer находит сам.
`try_lock` ничего не записывает, потому что неудачная попытка не ждёт.

Сообщение означает, что два пути кода берут блокировки в разном порядке. Выберите
один порядок, объявите его через `FO_TSA_ACQUIRED_BEFORE` и вынесите работу
другого пути из-под внутренней блокировки.

## Словарь макросов

`FO_TSA_CAPABILITY(name)`, `FO_TSA_REENTRANT_CAPABILITY`,
`FO_TSA_SCOPED_CAPABILITY`, `FO_TSA_GUARDED_BY(x)`,
`FO_TSA_PT_GUARDED_BY(x)`, `FO_TSA_ACQUIRED_BEFORE(...)`,
`FO_TSA_ACQUIRED_AFTER(...)`, `FO_TSA_REQUIRES(...)`,
`FO_TSA_REQUIRES_SHARED(...)`, `FO_TSA_ACQUIRE(...)`,
`FO_TSA_ACQUIRE_SHARED(...)`, `FO_TSA_RELEASE(...)`,
`FO_TSA_RELEASE_SHARED(...)`, `FO_TSA_RELEASE_GENERIC(...)`,
`FO_TSA_TRY_ACQUIRE(...)`, `FO_TSA_TRY_ACQUIRE_SHARED(...)`,
`FO_TSA_EXCLUDES(...)`, `FO_TSA_ASSERT_CAPABILITY(x)`,
`FO_TSA_ASSERT_SHARED_CAPABILITY(x)`, `FO_TSA_RETURN_CAPABILITY(x)`,
`FO_TSA_NO_ANALYSIS`.

## Исключения: что TSA не покрывает

- **Mutex из `std::` в Essentials**: базовый журнал, разбор стека, обработчик исключений и
  реестр глобальных данных расположены ниже `Threading.h`, поэтому используют
  стандартные типы без аннотаций. Аудит допускает mutex из `std::` во всём слое
  Essentials; их используют также `Logging.cpp` и `NetSockets.cpp`.
- **Вложенная блокировка одного `fo::recursive_mutex` внутри одной функции**: в
  Clang 20 нет reentrant capabilities, и он сообщает о двойной блокировке. О
  вложенности между функциями не сообщает ни одна версия.
- **Однопоточные init/teardown-проходы**, которые обходят защищённое состояние,
  повторно входя в locking-код и поэтому не могут удерживать lock: помечайте
  функцию и каждую внутреннюю lambda отдельно как `FO_TSA_NO_ANALYSIS`, добавляя
  комментарий, почему выполнение однопоточное. Используйте редко и никогда для
  сокрытия настоящей гонки.
- **Кооперативные или динамически получаемые наборы блокировок**, где набор
  зависит от данных и получается нелексически, выразить нельзя. Не аннотируйте
  их и документируйте исключение в документе владеющей подсистемы.

Подключающие проекты описывают собственный перечень защищённых полей и
проектные исключения в своей документации по потокам. Эта страница определяет
только переиспользуемый механизм.
