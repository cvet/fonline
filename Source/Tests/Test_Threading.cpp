// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Threading.h"

FO_BEGIN_NAMESPACE

namespace
{
    // A preempted sample says nothing about the sleep mechanism, so the shortest of several attempts is asserted. A busy
    // machine gets more attempts, while a mechanism that rounds to the timer tick keeps missing the limit
    template<typename Func>
    auto BestElapsed(size_t attempts, std::chrono::nanoseconds limit, Func&& sleeper) -> std::chrono::nanoseconds
    {
        auto best {std::chrono::nanoseconds::max()};
        auto give_up {std::chrono::steady_clock::now() + std::chrono::seconds {10}};

        for (size_t i {0}; i < attempts || (best >= limit && std::chrono::steady_clock::now() < give_up); i++) {
            auto started {std::chrono::steady_clock::now()};
            sleeper();
            auto elapsed {std::chrono::steady_clock::now() - started};

            best = std::min(best, std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed));
        }

        return best;
    }
}

// A nested lock in a function of its own: Clang 20 reports one that it sees next to the outer lock
static void LockAgain(recursive_mutex& locker)
{
    scoped_lock lock {locker};
}

// Tells how many of its kind live, and stops to answer once it is gone
class SharedTarget final : public refcounted<SharedTarget>
{
public:
    explicit SharedTarget(std::atomic<int32_t>& alive) noexcept :
        _alive {&alive}
    {
        ++*_alive;
    }
    SharedTarget(const SharedTarget&) = delete;
    SharedTarget(SharedTarget&&) noexcept = delete;
    auto operator=(const SharedTarget&) -> SharedTarget& = delete;
    auto operator=(SharedTarget&&) noexcept -> SharedTarget& = delete;
    ~SharedTarget()
    {
        _sound.store(false);
        --*_alive;
    }

    [[nodiscard]] auto IsSound() const noexcept -> bool { return _sound.load(); }

private:
    ptr<std::atomic<int32_t>> _alive;
    std::atomic<bool> _sound {true};
};

// One counter behind each mutex type; the reader-writer pair also shows a write that a reader could see half done
struct ContendedState
{
    mutex PlainLocker {};
    int32_t PlainCount FO_TSA_GUARDED_BY(PlainLocker) {};
    recursive_mutex RecursiveLocker {};
    int32_t RecursiveCount FO_TSA_GUARDED_BY(RecursiveLocker) {};
    atomic_mutex AtomicLocker {};
    int32_t AtomicCount FO_TSA_GUARDED_BY(AtomicLocker) {};
    shared_mutex SharedLocker {};
    int32_t SharedCount FO_TSA_GUARDED_BY(SharedLocker) {};
    int32_t SharedMirror FO_TSA_GUARDED_BY(SharedLocker) {};
};

static void AdvanceContendedState(ContendedState& state)
{
    {
        scoped_lock lock {state.PlainLocker};
        state.PlainCount++;
    }
    {
        scoped_lock lock {state.RecursiveLocker};
        state.RecursiveCount++;
    }
    {
        scoped_lock lock {state.AtomicLocker};
        state.AtomicCount++;
    }
    {
        scoped_lock lock {state.SharedLocker};
        state.SharedCount++;
        state.SharedMirror++;
    }
}

static auto IsContendedStateWhole(ContendedState& state) -> bool
{
    shared_lock lock {state.SharedLocker};
    return state.SharedCount == state.SharedMirror;
}

static auto GetContendedCounts(ContendedState& state) -> array<int32_t, 4>
{
    scoped_lock plain_lock {state.PlainLocker};
    scoped_lock recursive_lock {state.RecursiveLocker};
    scoped_lock atomic_lock {state.AtomicLocker};
    scoped_lock shared_state_lock {state.SharedLocker};
    return {state.PlainCount, state.RecursiveCount, state.AtomicCount, state.SharedCount};
}

TEST_CASE("Threading")
{
    SECTION("PreciseSleepDoesNotRoundUpToTheTimerTick")
    {
        // std::this_thread::sleep_for turns any of these into a full tick, 15 ms on a default Windows setup
        for (std::chrono::microseconds requested : {std::chrono::microseconds {100}, std::chrono::microseconds {250}, std::chrono::microseconds {500}}) {
            CAPTURE(requested.count());

            constexpr std::chrono::milliseconds limit {5};
            auto best {BestElapsed(20, limit, [requested] { precise_sleep(requested); })};

            CHECK(best >= requested);
            CHECK(best < limit);
        }
    }

    SECTION("PreciseSleepReachesItsDeadlineForLongerWaits")
    {
        constexpr std::chrono::milliseconds limit {8};
        auto best {BestElapsed(5, limit, [] { precise_sleep(std::chrono::milliseconds {4}); })};

        CHECK(best >= std::chrono::milliseconds {4});
        CHECK(best < limit);
    }

    SECTION("CoarseSleepLandsWithinHalfAMillisecond")
    {
        constexpr std::chrono::milliseconds limit {6};
        auto best {BestElapsed(10, limit, [] { coarse_sleep(std::chrono::milliseconds {2}); })};

        CHECK(best >= std::chrono::microseconds {1500});
        CHECK(best < limit);
    }

    SECTION("NonPositiveDurationReturnsImmediately")
    {
        auto started {std::chrono::steady_clock::now()};

        precise_sleep(std::chrono::nanoseconds::zero());
        coarse_sleep(std::chrono::nanoseconds::zero());
        precise_sleep(std::chrono::milliseconds {-5});
        coarse_sleep(std::chrono::milliseconds {-5});

        CHECK(std::chrono::steady_clock::now() - started < std::chrono::milliseconds {5});
    }

    SECTION("RecursiveMutexExcludesOtherThreadsUntilTheLastUnlock")
    {
        recursive_mutex locker {};
        std::atomic<int32_t> stage {};
        int32_t observed_stage {};

        thread waiter {};

        {
            scoped_lock lock {locker};

            waiter = run_thread("Waiter", [&locker, &stage, &observed_stage] {
                scoped_lock waiter_lock {locker};
                observed_stage = stage;
            });

            LockAgain(locker);
            std::this_thread::sleep_for(std::chrono::milliseconds {5});
            stage = 1;
        }

        waiter.join();

        CHECK(observed_stage == 1);
    }

    SECTION("MutexesKeepGuardedStateConsistentUnderContention")
    {
        constexpr int32_t thread_count {8};
        constexpr int32_t iteration_count {2000};

        ContendedState state {};
        std::atomic<int32_t> torn_reads {};
        vector<thread> threads {};

        for (int32_t i {0}; i < thread_count; i++) {
            threads.emplace_back(run_thread(strex("Contender{}", i), [&state, &torn_reads, i] {
                for (int32_t step {0}; step < iteration_count; step++) {
                    AdvanceContendedState(state);

                    if ((step + i) % 4 == 0 && !IsContendedStateWhole(state)) {
                        torn_reads++;
                    }
                }
            }));
        }

        for (auto& contender : threads) {
            contender.join();
        }

        CHECK(torn_reads == 0);
        CHECK(GetContendedCounts(state) == array<int32_t, 4> {thread_count * iteration_count, thread_count * iteration_count, thread_count * iteration_count, thread_count * iteration_count});
    }

    SECTION("SharedPointerKeepsItsTargetUntilItLetsGo")
    {
        std::atomic<int32_t> alive {};

        {
            atomic_refcount_nptr<SharedTarget> link {};
            CHECK(link.load() == nullptr);
            CHECK_FALSE(link.try_hold_ref());

            auto first {safe_alloc::make_refcounted<SharedTarget>(alive)};
            auto second {safe_alloc::make_refcounted<SharedTarget>(alive)};
            nptr<SharedTarget> first_view {first};
            nptr<SharedTarget> second_view {second};
            link.store(std::move(first));
            CHECK(link.load() == first_view);
            CHECK(alive == 2);

            {
                auto old {link.exchange(std::move(second))};
                CHECK(old == first_view);
                CHECK(link.load() == second_view);
                CHECK(alive == 2);
            }

            CHECK(alive == 1);

            {
                auto held {link.try_hold_ref()};
                CHECK(held == second_view);

                link.store(nullptr);
                CHECK(link.load() == nullptr);
                CHECK(alive == 1);
                CHECK(held->IsSound());
            }

            CHECK(alive == 0);
            link.store(safe_alloc::make_refcounted<SharedTarget>(alive));
            CHECK(alive == 1);
        }

        CHECK(alive == 0);
    }

    SECTION("SharedPointerGivesReferencesWhileItChanges")
    {
        constexpr int32_t reader_count {6};
        constexpr int32_t change_count {20000};

        std::atomic<int32_t> alive {};
        std::atomic<int32_t> dead_reads {};
        std::atomic<bool> is_done {};
        atomic_refcount_nptr<SharedTarget> link {};
        vector<thread> readers {};

        for (int32_t i {0}; i < reader_count; i++) {
            readers.emplace_back(run_thread(strex("Reader{}", i), [&link, &dead_reads, &is_done] {
                while (!is_done) {
                    if (auto target {link.try_hold_ref()}; target && !target->IsSound()) {
                        dead_reads++;
                    }
                }
            }));
        }

        for (int32_t i {0}; i < change_count; i++) {
            if (i % 4 == 3) {
                link.store(nullptr);
            }
            else {
                link.store(safe_alloc::make_refcounted<SharedTarget>(alive));
            }
        }

        is_done = true;

        for (auto& reader : readers) {
            reader.join();
        }

        CHECK(dead_reads == 0);
        CHECK(alive == 0);
    }

    SECTION("PoolCompletesTasksSubmittedFromManyThreads")
    {
        constexpr int32_t producer_count {8};
        constexpr int32_t task_count {250};

        std::atomic<int32_t> executed {};
        std::atomic<int32_t> wrong_results {};
        std::atomic<int32_t> caught_exceptions {};
        vector<thread> producers {};

        for (int32_t i {0}; i < producer_count; i++) {
            producers.emplace_back(run_thread(strex("Producer{}", i), [&executed, &wrong_results, &caught_exceptions, i] {
                vector<std::future<int32_t>> results {};

                for (int32_t task {0}; task < task_count; task++) {
                    // Alternates between queueing and the inline fallback of a saturated pool
                    async_launch_mode mode {task % 2 == 0 ? launch_async_only : launch_async_and_deferred};

                    results.emplace_back(run_async(mode, "StressTask", [&executed, task, i]() -> int32_t {
                        executed++;

                        if (task % 50 == 49) {
                            throw GenericException("Stress task failure");
                        }

                        return i * task_count + task;
                    }));
                }

                for (int32_t task {0}; task < task_count; task++) {
                    try {
                        if (results[numeric_cast<size_t>(task)].get() != i * task_count + task) {
                            wrong_results++;
                        }
                    }
                    catch (const GenericException&) {
                        caught_exceptions++;
                    }
                }
            }));
        }

        for (auto& producer : producers) {
            producer.join();
        }

        CHECK(executed == producer_count * task_count);
        CHECK(wrong_results == 0);
        CHECK(caught_exceptions == producer_count * task_count / 50);
    }

#if FO_LOCK_ORDER_CHECK
    SECTION("LockOrderTrackerReportsTheOppositeOrder")
    {
        lock_order_tracker first {};
        lock_order_tracker second {};

        first.after_lock();
        CHECK(first.is_held());
        CHECK_FALSE(second.is_held());
        CHECK_FALSE(second.record_order().has_value());
        first.before_unlock();
        CHECK_FALSE(first.is_held());

        second.after_lock();
        CHECK(first.record_order().has_value());
        second.before_unlock();
    }

    SECTION("LockOrderTrackerFollowsChains")
    {
        lock_order_tracker first {};
        lock_order_tracker second {};
        lock_order_tracker third {};

        first.after_lock();
        CHECK_FALSE(second.record_order().has_value());
        first.before_unlock();

        second.after_lock();
        CHECK_FALSE(third.record_order().has_value());
        second.before_unlock();

        third.after_lock();
        CHECK(first.record_order().has_value());
        third.before_unlock();
    }

    SECTION("LockOrderTrackerSeparatesThreads")
    {
        lock_order_tracker first {};
        lock_order_tracker second {};
        bool held_in_other_thread {true};
        bool opposite_in_other_thread {true};

        first.after_lock();

        thread observer {run_thread("Observer", [&first, &second, &held_in_other_thread, &opposite_in_other_thread] {
            held_in_other_thread = first.is_held();
            second.after_lock();
            opposite_in_other_thread = first.record_order().has_value();
            second.before_unlock();
        })};
        observer.join();

        CHECK_FALSE(held_in_other_thread);
        CHECK_FALSE(opposite_in_other_thread);
        CHECK(second.record_order().has_value());
        first.before_unlock();
    }

    SECTION("LockOrderTrackerForgetsDestroyedLocks")
    {
        lock_order_tracker first {};
        lock_order_tracker last {};

        {
            lock_order_tracker middle {};

            first.after_lock();
            CHECK_FALSE(middle.record_order().has_value());
            first.before_unlock();

            middle.after_lock();
            CHECK_FALSE(last.record_order().has_value());
            middle.before_unlock();
        }

        last.after_lock();
        CHECK_FALSE(first.record_order().has_value());
        last.before_unlock();
    }
#endif
}

FO_END_NAMESPACE
