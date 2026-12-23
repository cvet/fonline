//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ `
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <aka.cvet@gmail.com>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(WorkSchedulerException);

// Optional CPU parallelism, switched on at startup by Client.Multithreading and never by a build option: one binary
// runs both modes, and zero workers starts no thread and builds no queue at all

// Schedules bounded CPU batches and owned background resource work. The application thread owns entities,
// scripts, input, GPU work and resource publication
class WorkScheduler final
{
public:
    // A worker count past this is a construction mistake rather than a machine worth saturating, and no cap the
    // rule is tuned with may exceed it
    static constexpr int32_t MAX_WORKER_THREADS = 64;

    // What the worker-count choice reads about the machine, kept apart so the rule is testable on any host
    struct WorkerCountInputs
    {
        int32_t LogicalCores {};
        bool ThreadsSupported {};
        bool MobileCpu {};
    };

    // The tunable half of the rule, supplied by the owner from its settings; the mobile cap applies on top of the
    // general one, and a cap of zero keeps that class of machine serial
    struct WorkerCountLimits
    {
        int32_t MaxWorkers {};
        int32_t MaxMobileWorkers {};
        int32_t HeadroomMinCores {};
    };

    struct WorkerCountChoice
    {
        int32_t WorkerCount {};
        string_view Reason {};
    };

    struct Diagnostics
    {
        int32_t WorkerCount {};
        uint64_t ParallelBatches {};
        uint64_t ParallelItems {};
        uint64_t ParallelChunks {};
    };

    enum class BackgroundStatus : uint8_t
    {
        Queued,
        Running,
        Completed,
        Cancelled,
    };

    struct BackgroundResult
    {
        BackgroundStatus Status {};
        std::exception_ptr Exception {};
    };

    class BackgroundGroup final
    {
        friend class WorkScheduler;

    private:
        uint64_t _id {};
        shared_ptr<uint8_t> _identity {};
        std::atomic<bool> _cancelled {};
        std::atomic<size_t> _pending {};
    };

    class BackgroundTask final
    {
        friend class WorkScheduler;

    private:
        uint64_t _id {};
        shared_ptr<BackgroundGroup> _group {};
        std::atomic<BackgroundStatus> _status {BackgroundStatus::Queued};
        std::exception_ptr _exception {};
    };

    static constexpr size_t MAX_BACKGROUND_TASKS = 32;

    // How many workers a client with multithreading on starts: every spare core, less the headroom, within a cap.
    // Zero is a legitimate answer, and the reason names the limiting factor so the startup log can say it
    static auto ReadWorkerCountInputs() -> WorkerCountInputs;
    static auto ChooseWorkerCount(const WorkerCountInputs& inputs, const WorkerCountLimits& limits) -> WorkerCountChoice;

    explicit WorkScheduler(string_view name, int32_t worker_count);
    WorkScheduler(const WorkScheduler&) = delete;
    WorkScheduler(WorkScheduler&&) noexcept = delete;
    auto operator=(const WorkScheduler&) -> WorkScheduler& = delete;
    auto operator=(WorkScheduler&&) noexcept -> WorkScheduler& = delete;
    ~WorkScheduler();

    [[nodiscard]] auto IsParallel() const noexcept -> bool { return _workerCount > 0; }
    [[nodiscard]] auto GetWorkerCount() const noexcept -> int32_t { return _workerCount; }
    [[nodiscard]] auto GetDiagnostics() const noexcept -> Diagnostics;

    // The branch an eligible stage takes: false means call the kernel directly, in the caller own loop, without
    // building a batch at all. Below the threshold a batch costs more than the work it spreads
    auto ShouldRunParallel(size_t item_count, size_t min_parallel_items) const noexcept -> bool;

    // Runs item_work over 0..item_count-1 across the workers and the calling thread, and returns only once every
    // item has completed. The first exception an item throws is rethrown here, on the owner, after the batch drained
    void RunBatch(string_view batch_name, size_t item_count, size_t min_items_per_chunk, const function<void(size_t)>& item_work);

    static auto EstimateBackgroundStorage() -> size_t;

    // Only the constructing thread manages groups; work owns its captures and runs only on existing workers
    auto CreateBackgroundGroup() -> shared_ptr<BackgroundGroup>;
    auto TrySubmitBackground(shared_ptr<BackgroundGroup> group, function<void()> work) -> shared_ptr<BackgroundTask>;
    auto PollBackground(const shared_ptr<BackgroundTask>& task) const -> BackgroundResult;
    // Returns once the task is terminal: one that no worker has taken yet runs right here instead of being waited for.
    // A deadline bounds only the wait for a worker, and false means that the worker is still running the task
    auto FinishBackground(shared_ptr<BackgroundTask> task, optional<nanotime> deadline = std::nullopt) -> bool;
    void CancelBackground(shared_ptr<BackgroundGroup> group);
    void DrainBackground(const shared_ptr<BackgroundGroup>& group);

private:
    struct BackgroundWork
    {
        shared_ptr<BackgroundTask> Task {};
        function<void()> Work {};
    };

    struct BackgroundState
    {
        shared_ptr<uint8_t> Identity {};
        vector<BackgroundWork> Queued {};
        vector<shared_ptr<BackgroundTask>> Active {};
    };

    struct Batch
    {
        nptr<const function<void(size_t)>> ItemWork {};
        size_t ItemCount {};
        size_t ChunkCount {};
        size_t ItemsPerChunk {};
#if FO_TRACE_CATEGORY_ENABLED(Threading)
        string_view Name {};
#endif
    };

    void RunClaimedChunks(const Batch& batch) noexcept;
    void SpinWhileParticipantsRun() const noexcept;
    void WorkerEntry(int32_t worker_index) noexcept;
    void RunBackgroundWork(BackgroundWork work) noexcept;
    static void RetireCancelledWork(vector<BackgroundWork> work) noexcept;
    void StopWorkers() noexcept;

    string _name;
    int32_t _workerCount {};
    vector<thread> _workers {};
    std::thread::id _ownerThread {std::this_thread::get_id()};
    bool _ownerInBatch {};
    uint64_t _nextBackgroundGroupId {};
    uint64_t _nextBackgroundTaskId {};

    // The batch is published under the mutex and copied by every worker that joins it; it is closed once every
    // participant left, so a late worker cannot claim into the batch after it
    mutable mutex _mutex {};
    std::condition_variable_any _workSignal {};
    mutable std::condition_variable_any _doneSignal {};
    Batch _batch FO_TSA_GUARDED_BY(_mutex) {};
    uint64_t _batchGeneration FO_TSA_GUARDED_BY(_mutex) {};
    // Changes only under the mutex; the owner also reads it without the lock while it spins at the end of a batch
    std::atomic<int32_t> _activeParticipants {};
    bool _batchActive FO_TSA_GUARDED_BY(_mutex) {};
    bool _finish FO_TSA_GUARDED_BY(_mutex) {};
    unique_nptr<BackgroundState> _background FO_TSA_GUARDED_BY(_mutex) {};
    std::atomic<size_t> _nextChunk {};
    std::atomic<bool> _batchFailed {};
    mutex _failureLocker {};
    std::exception_ptr _batchException FO_TSA_GUARDED_BY(_failureLocker) {};
    std::atomic<uint64_t> _parallelBatches {};
    std::atomic<uint64_t> _parallelItems {};
    std::atomic<uint64_t> _parallelChunks {};
};

FO_END_NAMESPACE
