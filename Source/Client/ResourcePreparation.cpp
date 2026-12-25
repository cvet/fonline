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

#include "ResourcePreparation.h"

FO_BEGIN_NAMESPACE

// Direction and frame records decode to more bytes than they take in the file, so small sprites get this much on top
static constexpr size_t DECODED_METADATA_RESERVATION {64 * 1024};

ResourcePreparation::ResourcePreparation(ptr<WorkScheduler> scheduler) :
    ResourcePreparation(scheduler, Limits {}, ReadSpriteResource)
{
}

ResourcePreparation::ResourcePreparation(ptr<WorkScheduler> scheduler, Limits limits, Decoder decoder) :
    _scheduler {scheduler},
    _limits {limits},
    _decoder {safe_alloc::make_shared<Decoder>(std::move(decoder))}
{
    FO_VERIFY_AND_THROW(scheduler->IsParallel(), "Resource preparation requires existing workers");
    FO_VERIFY_AND_THROW(limits.Requests > 0 && limits.Requests <= WorkScheduler::MAX_BACKGROUND_TASKS, "Invalid resource preparation request limit", limits.Requests);
    FO_VERIFY_AND_THROW(*_decoder, "Resource preparation requires a CPU decoder");
    _jobs.reserve(limits.Requests);
}

ResourcePreparation::~ResourcePreparation()
{
    Shutdown();
}

void ResourcePreparation::ValidateOwner() const
{
    FO_VERIFY_AND_THROW(std::this_thread::get_id() == _ownerThread, "Resource preparation belongs to its constructing thread");
}

auto ResourcePreparation::GetDiagnostics() const -> Diagnostics
{
    ValidateOwner();
    return {_jobs.size(), _reservedBytes, _submitted, _consumed};
}

auto ResourcePreparation::FindRequest(const Key& key) const -> uint64_t
{
    ValidateOwner();

    for (const auto& job : _jobs) {
        const auto& identity = job->Identity;

        if (!job->Cancelled.load(std::memory_order_acquire) && identity.Path == key.Path && identity.Type == key.Type && identity.AtlasIntent == key.AtlasIntent && identity.Generation == key.Generation && identity.Epoch == key.Epoch) {
            return job->Ticket;
        }
    }

    return 0;
}

auto ResourcePreparation::Poll(uint64_t ticket) const -> Completion
{
    ValidateOwner();

    for (const auto& job : _jobs) {
        if (job->Ticket != ticket) {
            continue;
        }

        if (job->Cancelled.load(std::memory_order_acquire)) {
            return Completion::Cancelled;
        }

        if (!IsFinished(*job)) {
            return Completion::Pending;
        }

        if (_scheduler->PollBackground(job->Task).Exception) {
            return Completion::Failed;
        }

        return job->BudgetDeclined ? Completion::BudgetDeclined : Completion::Ready;
    }

    return Completion::Stale;
}

auto ResourcePreparation::Request(Key key, FileHeader source, optional<int32_t> hit_threshold) -> RequestResult
{
    FO_TRACE_ZONE(Threading);

    ValidateOwner();
    FO_VERIFY_AND_THROW(source && source.GetDataSource()->CanReadConcurrently(), "Resource preparation needs a file that workers may open", key.Path);
    ReapCancelled();

    if (_stopped) {
        return {.Status = Admission::Stopped};
    }

    if (key.Generation <= _cancelledThroughGeneration) {
        return {.Status = Admission::Stale};
    }

    if (uint64_t ticket = FindRequest(key); ticket != 0) {
        return {Admission::Coalesced, ticket};
    }

    size_t encoded = source.GetSize();

    // The decoded bound is the one of EstimateSpriteResourceStorage for a file nobody has opened yet
    if (key.Path.size() > _limits.PathBytes || encoded > _limits.EncodedBytes || encoded > _limits.DecodedBytes / 2) {
        return {.Status = Admission::BudgetDeclined};
    }

    size_t decoded = encoded * 2 + std::min(DECODED_METADATA_RESERVATION, _limits.DecodedBytes - encoded * 2);

    // Shared scheduler/lane tables are charged in every slot, conservatively including the first admission
    size_t reservation = sizeof(shared_ptr_storage_block<Job>) + sizeof(shared_ptr_storage_block<Decoder>);
    reservation += sizeof(shared_ptr_storage_block<WorkScheduler::BackgroundTask>) + sizeof(shared_ptr_storage_block<WorkScheduler::BackgroundGroup>);
    reservation += WorkScheduler::EstimateBackgroundStorage() + _jobs.capacity() * sizeof(shared_ptr<Job>);
    reservation += (key.Path.capacity() + 1) * 2 + encoded + decoded;

    if (reservation > _limits.Bytes) {
        return {.Status = Admission::BudgetDeclined};
    }

    TrimFinished();

    if (_jobs.size() == _limits.Requests || reservation > _limits.Bytes - _reservedBytes) {
        return {.Status = Admission::Full};
    }

    FO_VERIFY_AND_THROW(_nextTicket != std::numeric_limits<uint64_t>::max(), "Resource preparation ticket sequence exhausted");
    auto job = safe_alloc::make_shared<Job>();
    job->Identity = std::move(key);
    job->Source = std::move(source);
    job->HitThreshold = hit_threshold;
    job->Ticket = ++_nextTicket;
    job->EncodedReservation = encoded;
    job->DecodedReservation = decoded;
    job->Reservation = reservation;

    for (auto& previous : _jobs) {
        if (!previous->Cancelled.load(std::memory_order_acquire) && previous->Identity.Generation == job->Identity.Generation && previous->Identity.Epoch == job->Identity.Epoch) {
            job->Group = previous->Group;
            break;
        }
    }

    if (!job->Group) {
        job->Group = _scheduler->CreateBackgroundGroup();
    }

    auto work = [job, decoder = _decoder]() mutable { RunJob(*job, *decoder); };
    static_assert(sizeof(work) <= FUNCTION_INLINE_TARGET_SIZE);
    static_assert(std::is_nothrow_move_constructible_v<decltype(work)>);
    job->Task = _scheduler->TrySubmitBackground(job->Group, std::move(work));

    if (!job->Task) {
        return {.Status = Admission::Full};
    }

    _jobs.emplace_back(job);
    _reservedBytes += job->Reservation;
    _submitted++;
    return {Admission::Accepted, job->Ticket};
}

void ResourcePreparation::RunJob(Job& job, const Decoder& decoder)
{
    FO_TRACE_ZONE(Threading);

    if (job.Cancelled.load(std::memory_order_acquire)) {
        return;
    }

    auto file = File::Load(job.Source);
    auto bytes = file.GetDataSpan();

    // A file that outgrew its header or decodes past the reservation is left to the owner's direct read
    if (bytes.size() > job.EncodedReservation || !EstimateSpriteResourceStorage(bytes, job.DecodedReservation)) {
        job.BudgetDeclined = true;
        return;
    }

    auto data = decoder(bytes);

    if (job.HitThreshold.has_value()) {
        BuildSpriteHitMasks(data, *job.HitThreshold);
    }

    if (auto decoded = MeasureSpriteResourceStorage(data, job.DecodedReservation)) {
        job.Data.emplace(std::move(data));
        job.DecodedBytes = *decoded;
    }
    else {
        job.BudgetDeclined = true;
    }
}

auto ResourcePreparation::Finish(uint64_t ticket, nanotime deadline) -> bool
{
    FO_TRACE_ZONE(Threading);

    ValidateOwner();
    auto it = std::find_if(_jobs.begin(), _jobs.end(), [ticket](const auto& job) { return job->Ticket == ticket; });

    if (it == _jobs.end() || (*it)->Cancelled.load(std::memory_order_acquire)) {
        return true;
    }

    return _scheduler->FinishBackground((*it)->Task, deadline);
}

auto ResourcePreparation::Consume(uint64_t ticket, const function<void(SpriteResourceData&&)>& publish) -> bool
{
    FO_TRACE_ZONE(Threading);

    ValidateOwner();
    auto it = std::find_if(_jobs.begin(), _jobs.end(), [ticket](const auto& job) { return job->Ticket == ticket; });

    if (it == _jobs.end() || (*it)->Publishing) {
        return false;
    }

    auto job = *it;

    if (!job->Cancelled.load(std::memory_order_acquire)) {
        (void)_scheduler->FinishBackground(job->Task); // a wait without a deadline always ends with a terminal task
    }

    Completion completion = Poll(ticket);

    if (completion == Completion::Cancelled || completion == Completion::BudgetDeclined) {
        Release(ticket);
        return false;
    }

    job->Publishing = true;
    auto release = scope_exit([&]() noexcept {
        job->Publishing = false;
        Release(ticket);
    });

    if (completion == Completion::Failed) {
        std::rethrow_exception(_scheduler->PollBackground(job->Task).Exception);
    }

    FO_STRONG_ASSERT(completion == Completion::Ready && job->Data.has_value(), "Prepared resource has no decoded data");
    publish(std::move(*job->Data));
    _consumed++;
    return true;
}

void ResourcePreparation::Drain()
{
    FO_TRACE_ZONE(Threading);

    ValidateOwner();

    for (auto& job : _jobs) {
        _scheduler->DrainBackground(job->Group);
    }

    ReapCancelled();
}

void ResourcePreparation::Release(uint64_t ticket)
{
    ValidateOwner();

    for (auto& job : _jobs) {
        if (job->Ticket == ticket) {
            job->Cancelled.store(true, std::memory_order_release);
            break;
        }
    }

    ReapCancelled();
}

void ResourcePreparation::CancelGeneration(uint64_t generation)
{
    ValidateOwner();
    _cancelledThroughGeneration = std::max(_cancelledThroughGeneration, generation);

    for (auto& job : _jobs) {
        if (job->Identity.Generation <= generation) {
            job->Cancelled.store(true, std::memory_order_release);
            _scheduler->CancelBackground(job->Group);
        }
    }

    ReapCancelled();
}

void ResourcePreparation::CancelAll()
{
    ValidateOwner();

    for (auto& job : _jobs) {
        job->Cancelled.store(true, std::memory_order_release);
        _scheduler->CancelBackground(job->Group);
    }

    ReapCancelled();
}

void ResourcePreparation::Shutdown()
{
    FO_TRACE_ZONE(Threading);

    ValidateOwner();
    FO_VERIFY_AND_THROW(std::none_of(_jobs.begin(), _jobs.end(), [](const auto& job) { return job->Publishing; }), "Resource preparation shutdown cannot nest inside publication");
    _stopped = true;
    CancelAll();
    Drain();
    FO_STRONG_ASSERT(_jobs.empty() && _reservedBytes == 0, "Resource preparation shutdown did not drain storage");
}

auto ResourcePreparation::IsFinished(const Job& job) const -> bool
{
    if (job.Publishing) {
        return false;
    }

    auto status = _scheduler->PollBackground(job.Task).Status;
    return status == WorkScheduler::BackgroundStatus::Completed || status == WorkScheduler::BackgroundStatus::Cancelled;
}

// A finished job has closed its file and knows the real size of its data, so the rest of its charge goes to new requests
void ResourcePreparation::TrimFinished()
{
    for (auto& job : _jobs) {
        size_t excess = job->EncodedReservation + job->DecodedReservation;

        if (excess == 0 || !IsFinished(*job)) {
            continue;
        }

        FO_STRONG_ASSERT(job->DecodedBytes <= excess && job->Reservation >= excess && _reservedBytes >= excess, "Resource preparation trim exceeds its charge");
        excess -= job->DecodedBytes;
        job->Reservation -= excess;
        _reservedBytes -= excess;
        job->EncodedReservation = 0;
        job->DecodedReservation = 0;
    }
}

void ResourcePreparation::ReapCancelled()
{
    for (auto it = _jobs.begin(); it != _jobs.end();) {
        if ((*it)->Cancelled.load(std::memory_order_acquire) && IsFinished(**it)) {
            FO_STRONG_ASSERT(_reservedBytes >= (*it)->Reservation, "Resource preparation reservation underflow");
            _reservedBytes -= (*it)->Reservation;
            it = _jobs.erase(it);
        }
        else {
            ++it;
        }
    }
}

FO_END_NAMESPACE
