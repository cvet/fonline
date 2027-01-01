// FOnline Engine
// SPDX-License-Identifier: MIT

#include "WorkerPool.h"

#include "WorkThread.h"

FO_BEGIN_NAMESPACE

WorkerPool::WorkerPool(string_view name, int32_t thread_count, ptr<const std::atomic<bool>> shutdown_flag, bool start_paused) :
    _name {name},
    _shutdownFlag {shutdown_flag},
    _paused {start_paused}
{
    FO_TRACE_ZONE(Threading);

    if (thread_count <= 0) {
        thread_count = std::max(1, numeric_cast<int32_t>(std::thread::hardware_concurrency()) - 1);
    }

    _workers.reserve(numeric_cast<size_t>(thread_count));

    try {
        for (int32_t i {0}; i < thread_count; i++) {
            _workers.emplace_back(run_thread(strex("{}-{}", _name, i), [this, i] { WorkerEntry(i); }));
        }
    }
    catch (...) {
        // Workers already started reference *this through their lambda, and an unwinding constructor never runs
        // ~WorkerPool, so they are stopped and joined here before the storage goes away
        Stop();
        throw;
    }
}

WorkerPool::~WorkerPool()
{
    Stop();
}

void WorkerPool::Stop() noexcept
{
    FO_TRACE_ZONE(Threading);

    {
        scoped_lock locker {_mutex};

        _finish = true;
    }

    _workSignal.notify_all();

    for (auto& worker : _workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void WorkerPool::Submit(Job job)
{
    Submit(timespan::zero, std::move(job));
}

void WorkerPool::Submit(timespan delay, Job job)
{
    {
        scoped_lock locker {_mutex};

        if (_finish) {
            throw EntitySyncException("Cannot submit job to a stopped WorkerPool");
        }

        nanotime scheduling_time {GetSchedulingTime()};
        nanotime fire_time {GetJobDeadline(std::move(scheduling_time), delay)};
        EnqueueJob({std::move(fire_time), ANONYMOUS_JOB, std::move(job)});
    }

    _workSignal.notify_one();
}

void WorkerPool::Submit(JobKey key, Job job)
{
    Submit(key, timespan::zero, std::move(job));
}

void WorkerPool::Submit(JobKey key, timespan delay, Job job, bool observed_movement)
{
    if (observed_movement && key.Type != WorkerJobType::CritterMovement) {
        throw EntitySyncException("Only critter movement jobs can be marked as observed");
    }

    if (key == ANONYMOUS_JOB) {
        Submit(delay, std::move(job));
        return;
    }

    bool needs_notify {false};

    {
        scoped_lock locker {_mutex};

        if (_finish) {
            throw EntitySyncException("Cannot submit job to a stopped WorkerPool");
        }

        if (_runningKeys.contains(key)) {
            nanotime scheduling_time {GetJobSchedulingTime(key)};
            nanotime fire_time {GetJobDeadline(std::move(scheduling_time), delay)};
            _pendingRerun[key] = ScheduledJob {std::move(fire_time), key, std::move(job), observed_movement, IsInputJob(key.Type)};
            _cancelOnFinish.erase(key);
        }
        else if (!_queuedKeys.contains(key)) {
            nanotime scheduling_time {GetJobSchedulingTime(key)};
            nanotime fire_time {GetJobDeadline(std::move(scheduling_time), delay)};
            EnqueueJob({std::move(fire_time), key, std::move(job), observed_movement, IsInputJob(key.Type)});
            _queuedKeys.insert(key);
            needs_notify = true;
        }
    }

    if (needs_notify) {
        _workSignal.notify_one();
    }
}

auto WorkerPool::Wake(JobKey key) -> bool
{
    if (key == ANONYMOUS_JOB) {
        return false;
    }

    bool wake_signal {false};
    bool result {false};

    {
        scoped_lock locker {_mutex};

        if (_queuedKeys.contains(key)) {
            // Pull the queued entry out, set its FireTime to now, and re-insert sorted so workers
            // that are wait_until-ing on the previous front fire time get woken to pick it up
            for (auto it {_jobs.begin()}; it != _jobs.end(); ++it) {
                if (it->Key == key) {
                    auto entry {std::move(*it)};

                    if (entry.Key == ANONYMOUS_JOB) {
                        _anonymousScheduledJobs--;
                    }

                    _jobs.erase(it);
                    entry.FireTime = GetJobSchedulingTime(entry.Key);
                    entry.HasInput = IsInputJob(entry.Key.Type);
                    EnqueueJob(std::move(entry));
                    break;
                }
            }

            wake_signal = true;
            result = true;
        }
        else if (_runningKeys.contains(key)) {
            // The body is in flight; arm a wake-on-finish so its self-reschedule (return value)
            // is overridden to fire immediately when the worker finalizes
            _wakeRequests.insert(key);
            result = true;
        }
    }

    if (wake_signal) {
        _workSignal.notify_all();
    }

    return result;
}

auto WorkerPool::Cancel(JobKey key) -> bool
{
    if (key == ANONYMOUS_JOB) {
        return false;
    }

    bool removed {false};
    bool wake {false};

    {
        scoped_lock locker {_mutex};

        if (_queuedKeys.erase(key) != 0) {
            for (auto it {_jobs.begin()}; it != _jobs.end(); ++it) {
                if (it->Key == key) {
                    if (it->Key == ANONYMOUS_JOB) {
                        _anonymousScheduledJobs--;
                    }

                    _jobs.erase(it);
                    break;
                }
            }

            removed = true;
            wake = true;
        }

        if (_pendingRerun.erase(key) != 0) {
            removed = true;
        }

        if (_runningKeys.contains(key)) {
            // Drop the in-flight run's self-reschedule when it finishes
            _cancelOnFinish.insert(key);
            removed = true;
        }

        // Cancel supersedes any pending wake
        _wakeRequests.erase(key);
    }

    if (wake) {
        _workSignal.notify_all();
    }

    return removed;
}

void WorkerPool::SetObservedMovement(JobKey key, bool observed_movement)
{
    if (key.Type != WorkerJobType::CritterMovement) {
        throw EntitySyncException("Only critter movement jobs can be marked as observed");
    }

    scoped_lock locker {_mutex};

    if (auto rerun {_pendingRerun.find(key)}; rerun != _pendingRerun.end()) {
        rerun->second.ObservedMovement = observed_movement;
    }
    else if (_runningKeys.contains(key)) {
        _observedOnFinish[key] = observed_movement;
    }
    else if (_queuedKeys.contains(key)) {
        for (ScheduledJob& entry : _jobs) {
            if (entry.Key == key) {
                entry.ObservedMovement = observed_movement;
                break;
            }
        }
    }
}

void WorkerPool::MarkInputLeft(JobKey key)
{
    if (!IsInputJob(key.Type)) {
        throw EntitySyncException("Only connection jobs can have input left");
    }

    scoped_lock locker {_mutex};

    if (_runningKeys.contains(key)) {
        _inputLeftOnFinish.insert(key);
    }
}

void WorkerPool::Clear()
{
    // What the jobs hold may reach the pool while it goes, so it goes after the lock
    vector<ScheduledJob> jobs {};
    unordered_map<JobKey, ScheduledJob> pending_rerun {};

    scoped_lock locker {_mutex};

    jobs.swap(_jobs);
    pending_rerun.swap(_pendingRerun);
    _anonymousScheduledJobs = 0;
    _queuedKeys.clear();
    _wakeRequests.clear();
    _observedOnFinish.clear();
    _inputLeftOnFinish.clear();

    // Any in-flight run should drop its self-reschedule. We can't know its key from here, so mark
    // every currently-running key
    for (const auto& key : _runningKeys) {
        _cancelOnFinish.insert(key);
    }
}

void WorkerPool::WaitIdle() const
{
    FO_TRACE_ZONE(Threading);

    unique_lock locker {_mutex};

    while (!IsBarrierIdle()) {
        _idleSignal.wait(locker);
    }
}

auto WorkerPool::WaitIdle(timespan timeout) const -> bool
{
    FO_TRACE_ZONE(Threading);

    unique_lock locker {_mutex};

    nanotime deadline {nanotime::now() + timeout};

    while (!IsBarrierIdle()) {
        if (_idleSignal.wait_until(locker, deadline.value()) == std::cv_status::timeout) {
            return IsBarrierIdle();
        }
    }

    return true;
}

void WorkerPool::Resume()
{
    {
        scoped_lock locker {_mutex};

        if (!_paused) {
            return;
        }

        FO_VERIFY_AND_THROW(!_schedulingTimeFrozen, "Cannot resume WorkerPool while scheduling time is frozen");

        _paused = false;
    }

    _workSignal.notify_all();
}

void WorkerPool::Pause()
{
    FO_TRACE_ZONE(Threading);

    unique_lock locker {_mutex};

    _paused = true;

    while (_activeWorkers != 0) {
        _idleSignal.wait(locker);
    }
}

void WorkerPool::FreezeSchedulingTime()
{
    scoped_lock locker {_mutex};

    FO_VERIFY_AND_THROW(_paused && _activeWorkers == 0, "WorkerPool scheduling time can only freeze at a drained pause boundary", _paused, _activeWorkers);
    FO_VERIFY_AND_THROW(!_schedulingTimeFrozen, "WorkerPool scheduling time is already frozen");

    _schedulingTimeFrozenAt = GetSchedulingTime();
    _schedulingTimeFrozen = true;
}

void WorkerPool::ResumeSchedulingTime()
{
    scoped_lock locker {_mutex};

    FO_VERIFY_AND_THROW(_paused && _activeWorkers == 0, "WorkerPool scheduling time can only resume at a drained pause boundary", _paused, _activeWorkers);
    FO_VERIFY_AND_THROW(_schedulingTimeFrozen, "WorkerPool scheduling time is not frozen");

    nanotime current_scheduling_time {nanotime::now() - _schedulingTimeOffset};
    _schedulingTimeOffset += current_scheduling_time - _schedulingTimeFrozenAt;
    _schedulingTimeFrozenAt = {};
    _schedulingTimeFrozen = false;
}

void WorkerPool::HoldJobTypes(const_span<WorkerJobType> types)
{
    FO_TRACE_ZONE(Threading);

    scoped_lock locker {_mutex};

    FO_VERIFY_AND_THROW(!_jobTypesHeld, "WorkerPool job types are already held");

    decltype(_heldJobTypes) held_types {};
    bool any {false};

    for (WorkerJobType type : types) {
        // Anonymous engine jobs carry the None type and must keep running: they are what keeps the
        // pool's own accounting and diagnostics alive while gameplay is held
        if (type == WorkerJobType::None) {
            continue;
        }

        size_t index {static_cast<size_t>(type)};
        FO_VERIFY_AND_THROW(index < held_types.size(), "Unknown worker job type", index);
        held_types[index] = true;
        any = true;
    }

    FO_VERIFY_AND_THROW(any, "WorkerPool job type hold requested without any holdable type");

    _heldJobTypes = held_types;
    _jobTypeHoldStartedAt = GetSchedulingTime();
    _jobTypesHeld = true;
    _workSignal.notify_all();
    _idleSignal.notify_all();
}

void WorkerPool::ReleaseHeldJobTypes()
{
    FO_TRACE_ZONE(Threading);

    scoped_lock locker {_mutex};

    FO_VERIFY_AND_THROW(_jobTypesHeld, "WorkerPool job types are not held");

    // Give every held job back the time it spent waiting, so a long hold does not turn into a burst
    // of overdue work the moment it ends
    timespan held_for {GetSchedulingTime() - _jobTypeHoldStartedAt};

    struct ResumedJob
    {
        size_t Index {};
        nanotime FireTime {};
    };

    // Sort local records first. Publication only moves jobs and swaps Engine-allocated storage;
    // original queue positions break equal-deadline ties
    static_assert(std::is_nothrow_move_constructible_v<ScheduledJob>);
    vector<ResumedJob> order {};
    order.reserve(_jobs.size());

    for (size_t i {0}; i < _jobs.size(); i++) {
        const auto& job {_jobs[i]};
        timespan delay {IsJobHeld(job.Key) ? held_for : timespan::zero};
        nanotime fire_time {GetJobDeadline(job.FireTime, std::move(delay))};
        order.push_back({i, std::move(fire_time)});
    }

    for (const auto& [key, job] : _pendingRerun) {
        if (IsJobHeld(key)) {
            (void)GetJobDeadline(job.FireTime, held_for);
        }
    }

    std::sort(order.begin(), order.end(), [](const ResumedJob& lhs, const ResumedJob& rhs) { return lhs.FireTime != rhs.FireTime ? lhs.FireTime < rhs.FireTime : lhs.Index < rhs.Index; });

    vector<ScheduledJob> jobs {};
    jobs.reserve(_jobs.size());

    for (const auto& entry : order) {
        auto job {std::move(_jobs[entry.Index])};
        job.FireTime = entry.FireTime;
        jobs.emplace_back(std::move(job));
    }

    _jobs.swap(jobs);

    for (auto& [key, job] : _pendingRerun) {
        if (IsJobHeld(key)) {
            job.FireTime += held_for;
        }
    }

    _heldJobTypes.fill(false);
    _jobTypesHeld = false;
    _jobTypeHoldStartedAt = {};

    _workSignal.notify_all();
}

auto WorkerPool::IsJobTypeHeld(WorkerJobType type) const -> bool
{
    scoped_lock locker {_mutex};

    size_t index {static_cast<size_t>(type)};

    return index < _heldJobTypes.size() && _heldJobTypes[index];
}

auto WorkerPool::GetPendingJobCount() const -> size_t
{
    scoped_lock locker {_mutex};

    return _jobs.size();
}

auto WorkerPool::GetDiagnostics() const -> Diagnostics
{
    scoped_lock locker {_mutex};

    nanotime now {GetSchedulingTime()};
    size_t held_jobs {0};
    size_t overdue_jobs {0};
    timespan longest_overdue {};

    for (const auto& job : _jobs) {
        if (IsJobHeld(job.Key)) {
            held_jobs++;
        }
        else if (job.FireTime < now) {
            overdue_jobs++;
            longest_overdue = std::max(longest_overdue, now - job.FireTime);
        }
    }

    return Diagnostics {
        .ThreadCount = numeric_cast<int32_t>(_workers.size()),
        .ScheduledJobs = _jobs.size(),
        .AnonymousScheduledJobs = _anonymousScheduledJobs,
        .QueuedKeys = _queuedKeys.size(),
        .RunningJobs = _runningKeys.size(),
        .PendingReruns = _pendingRerun.size(),
        .ActiveWorkers = _activeWorkers,
        .Paused = _paused,
        .SchedulingTimeFrozen = _schedulingTimeFrozen,
        .JobTypesHeld = _jobTypesHeld,
        .HeldJobs = held_jobs,
        .OverdueJobs = overdue_jobs,
        .LongestOverdue = longest_overdue,
        .CompletedJobs = _completedJobs,
    };
}

auto WorkerPool::IsKeyActive(JobKey key) const -> bool
{
    if (key == ANONYMOUS_JOB) {
        return false;
    }

    scoped_lock locker {_mutex};

    return _queuedKeys.contains(key) || _runningKeys.contains(key) || _pendingRerun.contains(key);
}

void WorkerPool::EnqueueJob(ScheduledJob entry) noexcept
{
    if (entry.Key == ANONYMOUS_JOB) {
        _anonymousScheduledJobs++;
    }

    if (_jobs.empty() || entry.FireTime >= _jobs.back().FireTime) {
        _jobs.emplace_back(std::move(entry));
        return;
    }

    for (auto it {_jobs.begin()}; it != _jobs.end(); ++it) {
        if (entry.FireTime < it->FireTime) {
            _jobs.emplace(it, std::move(entry));
            return;
        }
    }

    _jobs.emplace_back(std::move(entry));
}

auto WorkerPool::IsInputJob(WorkerJobType type) noexcept -> bool
{
    return type == WorkerJobType::Player || type == WorkerJobType::NotLoggedInPlayer;
}

auto WorkerPool::GetJobDeadline(nanotime now, timespan delay) -> nanotime
{
    int64_t value {now.nanoseconds()};
    int64_t offset {delay.nanoseconds()};

    if ((offset > 0 && value > std::numeric_limits<int64_t>::max() - offset) || (offset < 0 && value < std::numeric_limits<int64_t>::min() - offset)) {
        throw EntitySyncException("Worker job deadline is outside the clock range", now, delay);
    }

    return now + delay;
}

auto WorkerPool::IsAnyJobReadyNow() const noexcept -> bool
{
    size_t index {FindNextRunnableJob()};
    return index < _jobs.size() && _jobs[index].FireTime <= GetSchedulingTime();
}

auto WorkerPool::IsBarrierIdle() const noexcept -> bool
{
    return !IsAnyJobReadyNow() && _activeWorkers == 0 && _pendingRerun.empty();
}

auto WorkerPool::GetSchedulingTime() const noexcept -> nanotime
{
    return _schedulingTimeFrozen ? _schedulingTimeFrozenAt : nanotime::now() - _schedulingTimeOffset;
}

auto WorkerPool::IsJobHeld(JobKey key) const noexcept -> bool
{
    size_t index {static_cast<size_t>(key.Type)};
    return _jobTypesHeld && index < _heldJobTypes.size() && _heldJobTypes[index];
}

auto WorkerPool::FindNextRunnableJob() const noexcept -> size_t
{
    size_t index {0};

    while (index < _jobs.size() && IsJobHeld(_jobs[index].Key)) {
        index++;
    }

    return index;
}

auto WorkerPool::FindNextJobToRun(nanotime now) const noexcept -> size_t
{
    size_t oldest {FindNextRunnableJob()};

    if (_serveOldestNext) {
        return oldest;
    }

    size_t movement {_jobs.size()};

    for (size_t i {oldest}; i < _jobs.size() && _jobs[i].FireTime <= now; i++) {
        if (_jobs[i].HasInput && !IsJobHeld(_jobs[i].Key)) {
            return i;
        }

        if (movement == _jobs.size() && _jobs[i].ObservedMovement && !IsJobHeld(_jobs[i].Key)) {
            movement = i;
        }
    }

    return movement != _jobs.size() ? movement : oldest;
}

auto WorkerPool::GetJobSchedulingTime(JobKey key) const noexcept -> nanotime
{
    // A job submitted or rearmed during a hold starts its delay on the frozen type clock.
    // Release shifts every held deadline by the same amount, including pending reruns
    return IsJobHeld(key) ? _jobTypeHoldStartedAt : GetSchedulingTime();
}

void WorkerPool::WorkerEntry(int32_t worker_index) noexcept
{
    set_this_thread_name(strex("{}-{}", _name, worker_index));

    while (true) {
        ScheduledJob job {};
        bool got_job {false};

        {
            unique_lock locker {_mutex};

            while (!_finish) {
                if (_paused) {
                    _workSignal.wait(locker);
                    continue;
                }

                nanotime now {GetSchedulingTime()};
                size_t oldest_index {FindNextRunnableJob()};

                if (oldest_index == _jobs.size()) {
                    _workSignal.wait(locker);
                    continue;
                }

                nanotime front_fire {_jobs[oldest_index].FireTime};

                if (front_fire > now) {
                    // Wait until the earliest job becomes due, or until something nearer arrives
                    _workSignal.wait_for(locker, (front_fire - now).value());
                    continue;
                }

                size_t runnable_index {FindNextJobToRun(now)};
                _serveOldestNext = runnable_index != oldest_index;

                job = std::move(_jobs[runnable_index]);
                _jobs.erase(_jobs.begin() + numeric_cast<ptrdiff_t>(runnable_index));

                if (job.Key == ANONYMOUS_JOB) {
                    _anonymousScheduledJobs--;
                }

                if (job.Key != ANONYMOUS_JOB) {
                    _queuedKeys.erase(job.Key);
                    _runningKeys.insert(job.Key);
                }

                _activeWorkers++;
                got_job = true;
                break;
            }

            if (_finish && !got_job) {
                return;
            }
        }

        optional<timespan> next_delay {};
        bool job_executed {false};

        {
            ScopedSyncContext sync_ctx {};

            bool shutdown {_shutdownFlag->load(std::memory_order_acquire)};

            if (!shutdown) {
                job_executed = true;

                try {
                    next_delay = job.Body();
                }
                catch (const std::exception& ex) {
                    if (!_shutdownFlag->load(std::memory_order_acquire)) {
                        exceptions::report_and_continue(ex);

                        if (job.Key != ANONYMOUS_JOB) {
                            next_delay = FAILED_RUN_DELAY;
                        }
                    }
                }
                catch (...) {
                    FO_UNKNOWN_EXCEPTION();
                }
            }
        }

        bool need_wake {false};
        bool body_rescheduled {false};
        std::exception_ptr scheduling_error {};

        {
            scoped_lock locker {_mutex};

            if (job.Key != ANONYMOUS_JOB) {
                _runningKeys.erase(job.Key);

                bool cancelled {_cancelOnFinish.erase(job.Key) != 0};
                bool wake_requested {_wakeRequests.erase(job.Key) != 0};
                bool input_left {_inputLeftOnFinish.erase(job.Key) != 0};

                if (auto mark {_observedOnFinish.find(job.Key)}; mark != _observedOnFinish.end()) {
                    job.ObservedMovement = mark->second;
                    _observedOnFinish.erase(mark);
                }

                if (auto it {_pendingRerun.find(job.Key)}; it != _pendingRerun.end()) {
                    auto entry {std::move(it->second)};
                    _pendingRerun.erase(it);

                    if (wake_requested) {
                        entry.FireTime = GetJobSchedulingTime(entry.Key);
                    }

                    EnqueueJob(std::move(entry));
                    _queuedKeys.insert(job.Key);
                    need_wake = true;
                }
                else if (next_delay.has_value() && !cancelled) {
                    timespan reschedule_delay {wake_requested ? timespan::zero : next_delay.value()};
                    try {
                        nanotime scheduling_time {GetJobSchedulingTime(job.Key)};
                        nanotime fire_time {GetJobDeadline(std::move(scheduling_time), reschedule_delay)};
                        // An idle connection's own timer brings no input, so such a run takes its turn like any other work
                        bool has_input {(wake_requested || input_left) && IsInputJob(job.Key.Type)};
                        EnqueueJob({std::move(fire_time), job.Key, std::move(job.Body), job.ObservedMovement, has_input});
                        body_rescheduled = true;
                        _queuedKeys.insert(job.Key);
                        need_wake = true;
                    }
                    catch (const EntitySyncException&) {
                        scheduling_error = std::current_exception();
                    }
                }
            }
            else if (next_delay.has_value()) {
                try {
                    nanotime scheduling_time {GetSchedulingTime()};
                    nanotime fire_time {GetJobDeadline(std::move(scheduling_time), next_delay.value())};
                    EnqueueJob({std::move(fire_time), ANONYMOUS_JOB, std::move(job.Body)});
                    body_rescheduled = true;
                    need_wake = true;
                }
                catch (const EntitySyncException&) {
                    scheduling_error = std::current_exception();
                }
            }

            if (job_executed) {
                _completedJobs++;
            }

            if (!scheduling_error) {
                _activeWorkers--;
            }
        }

        // Report after releasing the scheduler mutex: the exception observer can submit service work
        if (scheduling_error && !_shutdownFlag->load(std::memory_order_acquire)) {
            ScopedSyncContext sync_ctx {};

            try {
                std::rethrow_exception(scheduling_error);
            }
            catch (const std::exception& ex) {
                exceptions::report_and_continue(ex);
            }
        }

        // A non-rescheduled body may own the last entity reference after its execution context closes.
        // Destroy the closure under an empty sync context so entity validation remains legal
        if (!body_rescheduled) {
            ScopedSyncContext sync_ctx {};

            job.Body = {};
        }

        if (scheduling_error) {
            scoped_lock locker {_mutex};
            _activeWorkers--;
        }

        if (need_wake) {
            _workSignal.notify_one();
        }

        _idleSignal.notify_all();
    }
}

FO_END_NAMESPACE
