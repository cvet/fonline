// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "BasicCore.h"
#include "Containers.h"
#include "ExceptionHandling.h"
#include "MemorySystem.h"
#include "SmartPointers.h"

#include <future>

// FO_TSA_* maps to Clang capability attributes and is a no-op on other compilers.
// Use the annotated fo synchronization types because the platform STL types are not capabilities
#if defined(__clang__)
#define FO_TSA_ATTR(...) __attribute__((__VA_ARGS__))
#else
#define FO_TSA_ATTR(...)
#endif

#define FO_TSA_CAPABILITY(x) FO_TSA_ATTR(capability(x))
#define FO_TSA_SCOPED_CAPABILITY FO_TSA_ATTR(scoped_lockable)
#define FO_TSA_GUARDED_BY(x) FO_TSA_ATTR(guarded_by(x))
#define FO_TSA_PT_GUARDED_BY(x) FO_TSA_ATTR(pt_guarded_by(x))
#define FO_TSA_ACQUIRED_BEFORE(...) FO_TSA_ATTR(acquired_before(__VA_ARGS__))
#define FO_TSA_ACQUIRED_AFTER(...) FO_TSA_ATTR(acquired_after(__VA_ARGS__))
#define FO_TSA_REQUIRES(...) FO_TSA_ATTR(requires_capability(__VA_ARGS__))
#define FO_TSA_REQUIRES_SHARED(...) FO_TSA_ATTR(requires_shared_capability(__VA_ARGS__))
#define FO_TSA_ACQUIRE(...) FO_TSA_ATTR(acquire_capability(__VA_ARGS__))
#define FO_TSA_ACQUIRE_SHARED(...) FO_TSA_ATTR(acquire_shared_capability(__VA_ARGS__))
#define FO_TSA_RELEASE(...) FO_TSA_ATTR(release_capability(__VA_ARGS__))
#define FO_TSA_RELEASE_SHARED(...) FO_TSA_ATTR(release_shared_capability(__VA_ARGS__))
#define FO_TSA_RELEASE_GENERIC(...) FO_TSA_ATTR(release_generic_capability(__VA_ARGS__))
#define FO_TSA_TRY_ACQUIRE(...) FO_TSA_ATTR(try_acquire_capability(__VA_ARGS__))
#define FO_TSA_TRY_ACQUIRE_SHARED(...) FO_TSA_ATTR(try_acquire_shared_capability(__VA_ARGS__))
#define FO_TSA_EXCLUDES(...) FO_TSA_ATTR(locks_excluded(__VA_ARGS__))
#define FO_TSA_ASSERT_CAPABILITY(x) FO_TSA_ATTR(assert_capability(x))
#define FO_TSA_ASSERT_SHARED_CAPABILITY(x) FO_TSA_ATTR(assert_shared_capability(x))
#define FO_TSA_RETURN_CAPABILITY(x) FO_TSA_ATTR(lock_returned(x))
#define FO_TSA_NO_ANALYSIS FO_TSA_ATTR(no_thread_safety_analysis)

// Clang 20 does not know re-entrant capabilities: it sees an ordinary one and reports a nested lock inside one function
#if defined(__clang__)
#if __has_attribute(reentrant_capability)
#define FO_TSA_REENTRANT_CAPABILITY FO_TSA_ATTR(reentrant_capability)
#endif
#endif
#ifndef FO_TSA_REENTRANT_CAPABILITY
#define FO_TSA_REENTRANT_CAPABILITY
#endif

FO_BEGIN_NAMESPACE

// std-compatible primitives annotated for Clang Thread Safety Analysis; the platform STL types are not capabilities
// Method names mirror std, and fo::unique_lock works with condition_variable_any

// Base of the mutexes below. Debug and sanitizer builds remember in which order the threads nest their locks and stop on
// the first lock that closes a cycle, so a possible deadlock shows without the threads ever meeting in it
class lock_order_tracker
{
public:
#if FO_LOCK_ORDER_CHECK
    lock_order_tracker() = default;
    ~lock_order_tracker();
#else
    constexpr lock_order_tracker() = default;
    ~lock_order_tracker() = default;
#endif
    lock_order_tracker(const lock_order_tracker&) = delete;
    lock_order_tracker(lock_order_tracker&&) noexcept = delete;
    auto operator=(const lock_order_tracker&) -> lock_order_tracker& = delete;
    auto operator=(lock_order_tracker&&) noexcept -> lock_order_tracker& = delete;

#if FO_LOCK_ORDER_CHECK
    [[nodiscard]] auto is_held() const noexcept -> bool;

    // Records that this lock follows every lock the thread holds. Returns where the opposite order was first taken
    [[nodiscard]] auto record_order() noexcept -> optional<stack_trace::data>;

    void before_lock() noexcept;
    void after_lock() noexcept;
    void before_unlock() noexcept;

private:
    struct order_edge
    {
        ptr<lock_order_tracker> later;
        stack_trace::data origin;
    };

    [[nodiscard]] auto find_path_to(ptr<const lock_order_tracker> target) const -> nptr<const order_edge>;

    vector<order_edge> _later {};
    vector<ptr<lock_order_tracker>> _earlier {};
#else
    void before_lock() noexcept { }
    void after_lock() noexcept { }
    void before_unlock() noexcept { }
#endif
};

class FO_TSA_CAPABILITY("mutex") mutex : private lock_order_tracker
{
public:
    mutex() = default;
    mutex(const mutex&) = delete;
    mutex(mutex&&) noexcept = delete;
    auto operator=(const mutex&) -> mutex& = delete;
    auto operator=(mutex&&) noexcept -> mutex& = delete;
    ~mutex() = default;

    void lock() FO_TSA_ACQUIRE()
    {
        before_lock();
        _impl.lock();
        after_lock();
    }

    void unlock() FO_TSA_RELEASE()
    {
        before_unlock();
        _impl.unlock();
    }

    bool try_lock() FO_TSA_TRY_ACQUIRE(true)
    {
        if (!_impl.try_lock()) {
            return false;
        }

        after_lock();
        return true;
    }

private:
    std::mutex _impl {};
};

// For state whose locked code calls back into code that locks it again; prefer a plain mutex with *Locked helpers
class FO_TSA_CAPABILITY("recursive_mutex") FO_TSA_REENTRANT_CAPABILITY recursive_mutex : private lock_order_tracker
{
public:
    recursive_mutex() = default;
    recursive_mutex(const recursive_mutex&) = delete;
    recursive_mutex(recursive_mutex&&) noexcept = delete;
    auto operator=(const recursive_mutex&) -> recursive_mutex& = delete;
    auto operator=(recursive_mutex&&) noexcept -> recursive_mutex& = delete;
    ~recursive_mutex() = default;

    void lock() FO_TSA_ACQUIRE()
    {
#if FO_LOCK_ORDER_CHECK
        if (!is_held()) {
            before_lock();
        }
#endif

        _impl.lock();
        after_lock();
    }

    void unlock() FO_TSA_RELEASE()
    {
        before_unlock();
        _impl.unlock();
    }

private:
    std::recursive_mutex _impl {};
};

class FO_TSA_CAPABILITY("shared_mutex") shared_mutex : private lock_order_tracker
{
public:
    shared_mutex() = default;
    shared_mutex(const shared_mutex&) = delete;
    shared_mutex(shared_mutex&&) noexcept = delete;
    auto operator=(const shared_mutex&) -> shared_mutex& = delete;
    auto operator=(shared_mutex&&) noexcept -> shared_mutex& = delete;
    ~shared_mutex() = default;

    void lock() FO_TSA_ACQUIRE()
    {
        before_lock();
        _impl.lock();
        after_lock();
    }

    void unlock() FO_TSA_RELEASE()
    {
        before_unlock();
        _impl.unlock();
    }

    bool try_lock() FO_TSA_TRY_ACQUIRE(true)
    {
        if (!_impl.try_lock()) {
            return false;
        }

        after_lock();
        return true;
    }

    void lock_shared() FO_TSA_ACQUIRE_SHARED()
    {
        before_lock();
        _impl.lock_shared();
        after_lock();
    }

    void unlock_shared() FO_TSA_RELEASE_SHARED()
    {
        before_unlock();
        _impl.unlock_shared();
    }

    bool try_lock_shared() FO_TSA_TRY_ACQUIRE_SHARED(true)
    {
        if (!_impl.try_lock_shared()) {
            return false;
        }

        after_lock();
        return true;
    }

private:
    std::shared_mutex _impl {};
};

// Exclusive lock for the short critical sections that noexcept accessors run: it owns no OS resource, so unlike
// `mutex` it has no acquisition failure to report
class FO_TSA_CAPABILITY("atomic_mutex") atomic_mutex : private lock_order_tracker
{
public:
    atomic_mutex() = default;
    atomic_mutex(const atomic_mutex&) = delete;
    atomic_mutex(atomic_mutex&&) noexcept = delete;
    auto operator=(const atomic_mutex&) -> atomic_mutex& = delete;
    auto operator=(atomic_mutex&&) noexcept -> atomic_mutex& = delete;
    ~atomic_mutex() = default;

    void lock() noexcept FO_TSA_ACQUIRE()
    {
        before_lock();

        uint32_t free_state {STATE_FREE};

        if (!_state.compare_exchange_strong(free_state, STATE_HELD, std::memory_order_acquire, std::memory_order_relaxed)) {
            // Every sleeper publishes STATE_CONTENDED before parking, so an unlock reading it back knows a wake is owed
            while (_state.exchange(STATE_CONTENDED, std::memory_order_acquire) != STATE_FREE) {
                _state.wait(STATE_CONTENDED, std::memory_order_relaxed);
            }
        }

        after_lock();
    }

    void unlock() noexcept FO_TSA_RELEASE()
    {
        before_unlock();

        if (_state.exchange(STATE_FREE, std::memory_order_release) == STATE_CONTENDED) {
            _state.notify_one();
        }
    }

private:
    static constexpr uint32_t STATE_FREE {0};
    static constexpr uint32_t STATE_HELD {1};
    static constexpr uint32_t STATE_CONTENDED {2};

    std::atomic<uint32_t> _state {};
};

// Exclusive RAII guard for any of the mutexes above (drop-in for std::scoped_lock / std::lock_guard)
template<typename T>
class FO_TSA_SCOPED_CAPABILITY scoped_lock
{
public:
    explicit scoped_lock(T& mtx) FO_TSA_ACQUIRE(mtx) :
        _mutex {&mtx}
    {
        _mutex->lock();
    }
    scoped_lock(const scoped_lock&) = delete;
    scoped_lock(scoped_lock&&) noexcept = delete;
    auto operator=(const scoped_lock&) -> scoped_lock& = delete;
    auto operator=(scoped_lock&&) noexcept -> scoped_lock& = delete;
    ~scoped_lock() FO_TSA_RELEASE() { _mutex->unlock(); }

private:
    ptr<T> _mutex;
};

// Shared (reader) RAII guard for shared_mutex (drop-in for std::shared_lock)
template<typename T>
class FO_TSA_SCOPED_CAPABILITY shared_lock
{
public:
    explicit shared_lock(T& mtx) FO_TSA_ACQUIRE_SHARED(mtx) :
        _mutex {&mtx}
    {
        _mutex->lock_shared();
    }
    shared_lock(const shared_lock&) = delete;
    shared_lock(shared_lock&&) noexcept = delete;
    auto operator=(const shared_lock&) -> shared_lock& = delete;
    auto operator=(shared_lock&&) noexcept -> shared_lock& = delete;
    ~shared_lock() FO_TSA_RELEASE_GENERIC() { _mutex->unlock_shared(); }

private:
    ptr<T> _mutex;
};

// Movable-semantics exclusive lock with manual lock/unlock (drop-in for std::unique_lock). Works with
// std::condition_variable_any, whose wait() drives lock()/unlock() on the held lock
template<typename T>
class FO_TSA_SCOPED_CAPABILITY unique_lock
{
public:
    explicit unique_lock(T& mtx) FO_TSA_ACQUIRE(mtx) :
        _mutex {&mtx}
    {
        _mutex->lock();
    }
    unique_lock(const unique_lock&) = delete;
    unique_lock(unique_lock&&) noexcept = delete;
    auto operator=(const unique_lock&) -> unique_lock& = delete;
    auto operator=(unique_lock&&) noexcept -> unique_lock& = delete;
    ~unique_lock() FO_TSA_RELEASE()
    {
        if (_owns) {
            _mutex->unlock();
        }
    }

    void lock() FO_TSA_ACQUIRE()
    {
        _mutex->lock();
        _owns = true;
    }
    void unlock() FO_TSA_RELEASE()
    {
        _mutex->unlock();
        _owns = false;
    }

private:
    ptr<T> _mutex;
    bool _owns {true};
};

// Counted pointer that threads share: its owner replaces it, and any thread may hold what it names. `load` only looks, so
// whoever goes on with its result keeps the pointer from being replaced meanwhile
template<typename T>
class atomic_refcount_nptr final
{
public:
    using element_type = T;

    atomic_refcount_nptr() noexcept = default;
    atomic_refcount_nptr(const atomic_refcount_nptr&) = delete;
    atomic_refcount_nptr(atomic_refcount_nptr&&) noexcept = delete;
    auto operator=(const atomic_refcount_nptr&) -> atomic_refcount_nptr& = delete;
    auto operator=(atomic_refcount_nptr&&) noexcept -> atomic_refcount_nptr& = delete;
    ~atomic_refcount_nptr() { store(nullptr); }

    [[nodiscard]] auto load() const noexcept -> T* { return _value.load(std::memory_order_acquire); }

    // The own reference goes only after an exchange under the same lock, so the object is still in memory here
    [[nodiscard]] refcount_nptr<T> try_hold_ref() const noexcept FO_TSA_EXCLUDES(_locker)
    {
        scoped_lock locker {_locker};

        return refcount_nptr<T>::from_addref(_value.load(std::memory_order_relaxed));
    }

    void store(refcount_nptr<T> value) noexcept FO_TSA_EXCLUDES(_locker) { (void)exchange(std::move(value)); }

    // The old reference leaves with the result, so nothing is destroyed under the lock
    [[nodiscard]] refcount_nptr<T> exchange(refcount_nptr<T> value) noexcept FO_TSA_EXCLUDES(_locker)
    {
        scoped_lock locker {_locker};

        return refcount_nptr<T>::from_adopted_ref(_value.exchange(value.release_ownership(), std::memory_order_acq_rel));
    }

private:
    mutable atomic_mutex _locker {};
    std::atomic<T*> _value {};
};

// run_thread uses an unbounded pool for long-lived jobs; run_async caps short jobs at hardware concurrency.
// Pool workers live until process teardown so rpmalloc thread heaps remain adoptable

// Set or query the calling thread's Tracy, OS, and log name
void set_this_thread_name(const string& name) noexcept;
[[nodiscard]] auto get_this_thread_name() noexcept -> string_view;

// Sleep without std::this_thread::sleep_for, which rounds up to the OS timer tick and parks a sub-millisecond wait
// for a full one. coarse_sleep parks and spends no CPU; precise_sleep hits the deadline by spinning the tail out
void coarse_sleep(std::chrono::nanoseconds duration) noexcept;
void precise_sleep(std::chrono::nanoseconds duration) noexcept;

// Move-only run_thread completion handle exposing join, detach, and get_id without the future type.
// Destruction detaches rather than terminating; call join when completion is required
class thread
{
public:
    thread() noexcept = default;
    thread(thread&&) noexcept = default;
    thread(const thread&) = delete;
    auto operator=(thread&&) noexcept -> thread& = default;
    auto operator=(const thread&) -> thread& = delete;
    ~thread() noexcept = default;

    [[nodiscard]] auto joinable() const noexcept -> bool { return _future.valid(); }
    [[nodiscard]] auto get_id() const noexcept -> std::thread::id { return _running_thread_id ? _running_thread_id->load(std::memory_order_acquire) : std::thread::id {}; }

    void join();
    void detach() noexcept;

private:
    friend auto run_thread(string_view, function<void()>) -> thread;

    thread(std::future<void> fut, shared_ptr<std::atomic<std::thread::id>> running_thread_id) noexcept :
        _future {std::move(fut)},
        _running_thread_id {std::move(running_thread_id)}
    {
    }

    std::future<void> _future {};
    shared_ptr<std::atomic<std::thread::id>> _running_thread_id {};
};

// Submit to the unbounded run-thread pool and return a joinable or discardable handle.
// Workers persist for process lifetime so rpmalloc thread heaps remain adoptable
[[nodiscard]] auto run_thread(string_view task_name, function<void()> task) -> thread;

// Launch mode for `run_async`. There are three meaningful modes, exposed as the named constants below — pass one of
// them to `run_async(mode, ...)`
struct async_launch_mode
{
    bool use_async {}; // submit to the bounded async pool
    bool use_deferred {}; // allow synchronous execution (lazy-deferred, or inline fallback when the pool is saturated)
};

// Submit to the async pool; the caller never runs the task inline (it waits in the FIFO queue if the pool is at cap)
inline constexpr async_launch_mode launch_async_only {.use_async = true, .use_deferred = false};
// Run synchronously on the calling thread when the future is queried — like std::async(std::launch::deferred, ...)
inline constexpr async_launch_mode launch_deferred_only {.use_async = false, .use_deferred = true};
// Try the pool first; if every worker is busy and the pool is at cap, run the task synchronously inline right now
inline constexpr async_launch_mode launch_async_and_deferred {.use_async = true, .use_deferred = true};

// submit_async always queues; try_submit_async returns false at a fully busy cap for inline fallback
void submit_async(string_view task_name, function<void()> task);
[[nodiscard]] auto try_submit_async(string_view task_name, function<void()> task) -> bool;

// Run under the selected launch mode and propagate task exceptions through future.get().
// The bounded pool is for short jobs; use run_thread for long-lived loops
template<typename Func>
[[nodiscard]] auto run_async(async_launch_mode mode, string_view task_name, Func&& task) -> std::future<std::invoke_result_t<std::decay_t<Func>>>
{
    using result_type = std::invoke_result_t<std::decay_t<Func>>;

    // Pure deferred: skip the pool entirely. std::async(std::launch::deferred, ...) returns a future whose .get()
    // invokes the task on the calling thread — lazy synchronous, exactly what launch_deferred_only specifies
    if (!mode.use_async) {
        return std::async(std::launch::deferred, std::forward<Func>(task));
    }

    auto packaged {safe_alloc::make_shared<std::packaged_task<result_type()>>(std::forward<Func>(task))};
    auto future {packaged->get_future()};

    if (mode.use_deferred) {
        // Mixed launch mode falls back inline when the pool is saturated, avoiding an unbounded queue
        // packaged_task preserves exceptions for future.get()
        if (try_submit_async(task_name, [packaged]() mutable { (*packaged)(); })) {
            return future;
        }

        (*packaged)();
        return future;
    }

    // launch_async_only — must run on a pool worker. If every worker is busy and the cap is reached, submit_async
    // queues the task; a worker picks it up when it frees. The caller's thread returns immediately with the future
    submit_async(task_name, [packaged]() mutable { (*packaged)(); });
    return future;
}

// Convenience overload for callers that always want async execution with no deferred fallback
template<typename Func>
[[nodiscard]] auto run_async(string_view task_name, Func&& task) -> std::future<std::invoke_result_t<std::decay_t<Func>>>
{
    return run_async(launch_async_only, task_name, std::forward<Func>(task));
}

FO_END_NAMESPACE
