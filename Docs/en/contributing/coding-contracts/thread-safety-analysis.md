---
layout: default
title: Thread Safety Analysis
locale: en
document_id: thread-safety-analysis
permalink: /Docs/en/contributing/coding-contracts/thread-safety-analysis.html
---

# Thread Safety Analysis

The engine annotates its conventional mutexes with [Clang Thread Safety Analysis](https://clang.llvm.org/docs/ThreadSafetyAnalysis.html)
(TSA) so that lock misuse — touching guarded state without the lock, forgetting a required capability, returning while
still holding a lock — is a **compile-time error** on every Clang toolchain. It is static, zero-cost, and complements
(does not replace) runtime checks and concurrency tests.

> TSA is a defense-in-depth layer for **conventional, lexically-scoped mutexes**. It deliberately does **not** model
> cooperative / dynamically-acquired lock schemes (see *Exemptions*).

> For exception-safety of lock acquisition — why an `EntityLock` post-grant invariant uses `FO_STRONG_ASSERT` (a
> waiter that woke non-aborted must be `GRANTED` and own the lock, or the process must stop) — see
> [ExceptionSafety.md](exception-safety.md).

## Toolchain & enforcement

- Enabled in `BuildTools/cmake/stages/Init.cmake` for every Clang compiler id (native `clang`, `clang-cl`, AppleClang,
  Emscripten, Android NDK) as part of the warnings of own targets, all of which are errors: `-Wthread-safety` with the
  `beta`, `reference-return` and, where the compiler knows it, `pointer` groups. The beta group checks the declared lock
  order, the other two reject guarded data that leaves its lock through a returned reference or a pointer argument.
  Clang 20 does not know the `pointer` group, so in CI the [`newest-clang` job](../testing/) checks it. MSVC
  and GCC do not implement TSA, so the analysis never runs there — the **Clang build is the authoritative gate**.
- `python BuildTools/native_safety_audit.py lock-annotations` closes the gap that the analysis leaves open: it says nothing
  about a mutex that no annotation mentions. The audit rejects such a mutex and every `std::` mutex or lock outside
  Essentials and the native script SDK ([native safety audits](../../how-to/project/native-safety-audits.md)).
- The `FO_TSA_*` macros expand to `__attribute__((...))` only under `__clang__`; on every other compiler they are no-ops,
  so annotated code builds unchanged on MSVC/GCC.
- Vendored targets do not receive these flags and vendored headers are system headers, so TSA only ever evaluates
  first-party engine + embedding-project code.

## Why the `fo::` mutex wrappers exist

The project links the platform STL (libc++ is disabled), and **neither MS STL nor libstdc++ annotates `std::mutex` /
`std::shared_mutex` as capabilities**. `FO_TSA_GUARDED_BY(std_mutex_member)` would therefore emit
`'guarded_by' attribute requires arguments whose type is annotated with 'capability'` and check nothing. So guarded
state must be protected with the engine's own annotated primitives (defined in `Source/Essentials/Threading.h`).
They are **drop-in replacements for the std analogues** — same names in snake_case, same method names — so a lock site
is a plain `std::` → `fo::` swap:

| Type | Wraps / mirrors | Use for |
|------|-----------------|---------|
| `fo::mutex` | `std::mutex` | exclusive-only state |
| `fo::shared_mutex` | `std::shared_mutex` | reader/writer state |
| `fo::recursive_mutex` | `std::recursive_mutex` | state whose locked code calls back into code that locks it again; prefer a plain mutex with `*Locked` helpers |
| `fo::atomic_mutex` | atomic-state park/wake | short critical sections reached from `noexcept` code, where an OS mutex acquisition failure would have no reporting path |
| `fo::scoped_lock<T>` | `std::scoped_lock` / `std::lock_guard` | exclusive RAII guard for any mutex above (CTAD: `scoped_lock lk {m}`) |
| `fo::shared_lock<T>` | `std::shared_lock` | shared (reader) RAII guard for `shared_mutex` |
| `fo::unique_lock<T>` | `std::unique_lock` | exclusive guard with manual `lock()`/`unlock()`, usable with `std::condition_variable_any` |

`std::scoped_lock` / `std::unique_lock` / `std::shared_lock` are opaque to the analyzer under the platform STL, so the
`fo::` guards must be used at lock sites for the analysis to track them. Engine code lives inside `FO_BEGIN_NAMESPACE`,
so the names are used unqualified (`mutex`, `scoped_lock`, …). Include `Threading.h` where you use them (it sits low in
the Essentials layer, before `HashedString`, so even low-layer headers can include it).

Condition variables use `std::condition_variable_any` (it accepts any lockable, including `fo::unique_lock`); pass the
guard directly to `wait(...)`:

```cpp
unique_lock lock {_dataLocker};
_workSignal.wait(lock, [this]() FO_TSA_REQUIRES(_dataLocker) { return _ready; });
```

## Annotating a mutex

1. Make the mutex a `mutex` / `shared_mutex`, declared **before** the fields it guards.
2. `FO_TSA_GUARDED_BY(_locker)` on every data member protected by it.
3. At lock sites (a plain `std::` → `fo::` swap): `std::scoped_lock`/`std::lock_guard` → `scoped_lock`;
   `std::shared_lock` → `shared_lock`; a plain exclusive `std::unique_lock` → `scoped_lock`; a `std::unique_lock` used
   with a condition variable or manual relock → `unique_lock` (and switch the cv to `std::condition_variable_any`).
   Declare guards with brace initialization uniformly: `scoped_lock lock {mutex};`, `shared_lock lock {mutex};`.
4. Private helpers that assume the lock is already held: `FO_TSA_REQUIRES(_locker)` (exclusive) or
   `FO_TSA_REQUIRES_SHARED(_locker)` (read) on the declaration.
5. Public methods that take the lock themselves: `FO_TSA_EXCLUDES(_locker)`, so a call made under the lock is an error
   and not a deadlock.
6. Two mutexes that nest: declare the order once, `FO_TSA_ACQUIRED_BEFORE(_innerLocker)` on the outer one. The analysis
   compares the order only between locks it sees in one function; the run-time check below covers the rest.
7. A mutex that guards no field, such as one that serializes a sequence of calls: name it with `FO_TSA_EXCLUDES` or
   `FO_TSA_REQUIRES` on the functions of the sequence.
8. Hand-rolled RAII guards: mark the class `FO_TSA_SCOPED_CAPABILITY`, the ctor `FO_TSA_ACQUIRE(mutex)`, the dtor
   `FO_TSA_RELEASE()`; a move ctor (if any) needs `FO_TSA_NO_ANALYSIS`.

> Attribute placement: never put an attribute between `()` and a trailing `-> type`. Use a leading return type on
> annotated methods (e.g. `bool try_lock() FO_TSA_TRY_ACQUIRE(true)`).
>
> `fo::thread` (the pool task handle, `threading::run_thread`'s return) also lives in `Threading.h` in the `fo`
> namespace.

## Lock order at run time

The static analysis cannot see an order that spans several functions or objects. In the `Debug*` and sanitizer
configurations, except `San_Thread`, every `fo::` mutex also remembers which locks were taken while it was held. The first
acquisition that closes a cycle, in any thread and at any time, stops the process with the stack of the opposite
acquisition, so a possible deadlock shows without the two threads ever meeting in it. The same check stops a thread that
locks a non-recursive mutex twice or unlocks one it does not hold.

`FO_LOCK_ORDER_CHECK` selects it; `lock_order_tracker` in `Threading.h` owns it and compiles to nothing elsewhere. The
trackers share one lock, which would order the threads for ThreadSanitizer and hide races from it; ThreadSanitizer reports
lock inversions itself. `try_lock` records nothing, because a failed attempt does not wait.

A report means that two code paths disagree. Pick one order, declare it with `FO_TSA_ACQUIRED_BEFORE`, and move the other
path's work out of the inner lock.

## Macro vocabulary

`FO_TSA_CAPABILITY(name)`, `FO_TSA_REENTRANT_CAPABILITY`, `FO_TSA_SCOPED_CAPABILITY`, `FO_TSA_GUARDED_BY(x)`, `FO_TSA_PT_GUARDED_BY(x)`,
`FO_TSA_ACQUIRED_BEFORE(...)`, `FO_TSA_ACQUIRED_AFTER(...)`, `FO_TSA_REQUIRES(...)`, `FO_TSA_REQUIRES_SHARED(...)`, `FO_TSA_ACQUIRE(...)`,
`FO_TSA_ACQUIRE_SHARED(...)`, `FO_TSA_RELEASE(...)`, `FO_TSA_RELEASE_SHARED(...)`, `FO_TSA_RELEASE_GENERIC(...)`,
`FO_TSA_TRY_ACQUIRE(...)`, `FO_TSA_TRY_ACQUIRE_SHARED(...)`, `FO_TSA_EXCLUDES(...)`, `FO_TSA_ASSERT_CAPABILITY(x)`,
`FO_TSA_ASSERT_SHARED_CAPABILITY(x)`, `FO_TSA_RETURN_CAPABILITY(x)`, `FO_TSA_NO_ANALYSIS`.

## Exemptions (what TSA does NOT cover)

- **`std::` mutexes in Essentials** — the base logger, the stack-trace resolver, the exception handler and the global-data
  registry sit below `Threading.h`, so they use the standard types without annotations. The audit accepts `std::` mutexes
  in the whole Essentials layer; `Logging.cpp` and `NetSockets.cpp` also use them.
- **Nested locking of one `fo::recursive_mutex` inside one function** — Clang 20 has no re-entrant capabilities and reports
  it as a double lock. Nesting across functions is not reported by any version.
- **Single-threaded init/teardown** that sweeps guarded state while re-entering the locking code (so it cannot hold the
  lock) — mark the function (and any inner lambda separately, as a lambda is its own analysis scope) `FO_TSA_NO_ANALYSIS`
  with a comment stating why it is single-threaded. Use sparingly; never to hide a real race.
- **Cooperative / dynamically-acquired lock schemes** whose held set is data-dependent and acquired non-lexically cannot
  be expressed; leave them unannotated (they reference no capability, so they need no escape hatch) and document the
  exemption in the owning subsystem doc.

Embedding projects document their own guarded-field inventory and project-specific exemptions in their threading docs;
this file owns only the reusable mechanism.
