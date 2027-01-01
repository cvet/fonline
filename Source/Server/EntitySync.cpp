// FOnline Engine
// SPDX-License-Identifier: MIT

#include "EntitySync.h"

#include "Critter.h"
#include "Item.h"
#include "Location.h"
#include "Map.h"
#include "Server.h"
#include "ServerEntity.h"
#include "WorkerPool.h"

FO_BEGIN_NAMESPACE

// Gathered so the budgets can be reasoned about together. Every one bounds retries of non-blocking attempts;
// none bounds a parked wait, which is FIFO-fair and ends when the holder releases

// Sized far above realistic reparent churn, so exhausting it is a livelock tripwire rather than a normal
// give-up path
static constexpr int32_t MAX_SYNC_RETRIES {128};

// Sized so a briefly contended set is taken without ever parking; past it, contention is genuine and FIFO
// fairness matters more than latency
static constexpr int32_t NON_PARKING_SPIN_BUDGET {64};

// The first attempts only yield, since the contending operation usually finishes within a scheduler slice;
// later ones sleep with doubling so a longer window settles without busy-spin
static constexpr int32_t BACKOFF_YIELD_ONLY_ATTEMPTS {8};
static constexpr int32_t BACKOFF_MAX_SHIFT {6};

// From this length on a list finds its locks through an index
static constexpr size_t INDEXED_LOCK_LIST_SIZE {32};

static thread_local nptr<SyncContext> CurrentContext {};
static std::atomic<uint64_t> TicketCounter {};

EntityLock::EntityLock()
{
}

EntityLock::EntityLock(ptr<ServerEntity> owner) :
    _owner {owner}
{
}

EntityLock::~EntityLock()
{
}

void EntityLock::Acquire(uint64_t ticket)
{
    auto this_thread {std::this_thread::get_id()};

    if (_ownerThread.load(std::memory_order_acquire) == this_thread) {
        scoped_lock locker {_mutex};

        _recursionCount++;
        return;
    }

    unique_lock locker {_mutex};

    // A read->write upgrade would self-deadlock, because the exclusive grant waits for every shared holder to
    // drain, including this thread; asserted so a future caller is caught instead of hanging
    FO_VERIFY_AND_THROW(!_sharedHolders.contains(this_thread), "Entity lock cannot be upgraded from shared to exclusive by the same thread", std::hash<std::thread::id> {}(this_thread), _sharedHolders.size());

    // Granted only when nothing foreign holds the lock or its subtree; our own descendant-marks never block,
    // because escalating into a subtree we already hold is allowed
    if (_ownerThread.load(std::memory_order_relaxed) == std::thread::id {} && _sharedHolders.empty() && !HasForeignDescendantHolder(this_thread)) {
        _ownerThread.store(this_thread, std::memory_order_release);
        _recursionCount = 1;
        tsan_acquire(this);
        return;
    }

    // Sorted insertion by ticket. `list` keeps the node address stable across other
    // insert/erase operations so the in-progress `wait(0)` below points at the right atomic
    auto insert_pos {std::ranges::find_if(_waitQueue, [ticket](const auto& e) { return e.Ticket > ticket; })};
    auto entry_it {_waitQueue.emplace(insert_pos)};
    entry_it->Ticket = ticket;
    entry_it->Waiter = this_thread;
    entry_it->Kind = WaitKind::Exclusive;

    locker.unlock();

    int32_t state {WaitForGrant(entry_it)};

    if (state == WaitEntry::STATE_ABORTED) {
        throw EntityLockWaitAbortedException("EntityLock::Acquire aborted: shutdown in progress");
    }

    FO_STRONG_ASSERT(state == WaitEntry::STATE_GRANTED, "Exclusive entity lock waiter woke up in a non-granted state", ticket, state);
    auto owner_thread {_ownerThread.load(std::memory_order_acquire)};
    FO_STRONG_ASSERT(owner_thread == this_thread, "Exclusive entity lock was granted but the current thread was not recorded as owner", ticket, std::hash<std::thread::id> {}(owner_thread), std::hash<std::thread::id> {}(this_thread));
    tsan_acquire(this);
}

void EntityLock::AcquireShared(uint64_t ticket)
{
    auto this_thread {std::this_thread::get_id()};

    // An exclusive owner trivially has read access, so folding the request into its recursion is what lets
    // `Game.Lock()` read Game properties without self-deadlocking
    if (_ownerThread.load(std::memory_order_acquire) == this_thread) {
        scoped_lock locker {_mutex};

        _recursionCount++;
        return;
    }

    unique_lock locker {_mutex};

    // Already a shared holder on this thread: bump recursion (nested reads)
    if (auto it {_sharedHolders.find(this_thread)}; it != _sharedHolders.end()) {
        it->second++;
        return;
    }

    // Queued behind an already-waiting writer, or a steady stream of new readers would starve it; the batch is
    // released together once the writer finishes
    if (_ownerThread.load(std::memory_order_relaxed) == std::thread::id {} && !HasWaitingExclusive()) {
        _sharedHolders.emplace(this_thread, 1);
        tsan_acquire(this);
        return;
    }

    auto insert_pos {std::ranges::find_if(_waitQueue, [ticket](const auto& e) { return e.Ticket > ticket; })};
    auto entry_it {_waitQueue.emplace(insert_pos)};
    entry_it->Ticket = ticket;
    entry_it->Waiter = this_thread;
    entry_it->Kind = WaitKind::Shared;

    locker.unlock();

    int32_t state {WaitForGrant(entry_it)};

    if (state == WaitEntry::STATE_ABORTED) {
        throw EntityLockWaitAbortedException("EntityLock::AcquireShared aborted: shutdown in progress");
    }

    FO_VERIFY_AND_THROW(state == WaitEntry::STATE_GRANTED, "Shared entity lock waiter woke up in a non-granted state", ticket, state);
    // GrantWaiters recorded this thread in `_sharedHolders` before waking it
    tsan_acquire(this);
}

void EntityLock::AbortPendingWaiters() noexcept
{
    scoped_lock locker {_mutex};

    for (auto& entry : _waitQueue) {
        int32_t expected {WaitEntry::STATE_WAITING};

        if (entry.State.compare_exchange_strong(expected, WaitEntry::STATE_ABORTED, std::memory_order_acq_rel)) {
            entry.State.notify_one();
        }

        // Release won the race and already granted this waiter, so the grant stands: the holder releases as
        // usual and the next abort cascade catches any newer waiters
    }
}

void EntityLock::Release() noexcept
{
    FO_STRONG_ASSERT(_ownerThread.load(std::memory_order_relaxed) == std::this_thread::get_id(), "Entity lock release called from non-owner thread");

    scoped_lock locker {_mutex};

    _recursionCount--;

    if (_recursionCount > 0) {
        return;
    }

    tsan_release(this);
    _ownerThread.store(std::thread::id {}, std::memory_order_release);
    GrantWaiters();
}

void EntityLock::ReleaseShared() noexcept
{
    auto this_thread {std::this_thread::get_id()};

    // Shared acquired by the exclusive owner was folded into the exclusive recursion — unwind it
    // through the exclusive Release path (which also re-grants once recursion hits zero)
    if (_ownerThread.load(std::memory_order_acquire) == this_thread) {
        Release();
        return;
    }

    scoped_lock locker {_mutex};

    auto it {_sharedHolders.find(this_thread)};
    FO_STRONG_ASSERT(it != _sharedHolders.end(), "Shared entity lock release without holder entry", _sharedHolders.size());

    if (--it->second == 0) {
        tsan_release(this);
        _sharedHolders.erase(it);

        // A queued exclusive waiter can only proceed once the last reader has left
        if (_sharedHolders.empty()) {
            GrantWaiters();
        }
    }
}

void EntityLock::RegisterDescendantHold(uint64_t ticket)
{
    auto this_thread {std::this_thread::get_id()};

    unique_lock locker {_mutex};

    // A thread that already owns or marks this lock is inside the subtree, so no foreign exclusive owner can
    // exist and the count simply grows
    if (_ownerThread.load(std::memory_order_acquire) == this_thread || _descendantHolders.contains(this_thread)) {
        _descendantHolders[this_thread]++;
        return;
    }

    // Yields to a parked writer, or an endless stream of sibling marks would starve a map- or
    // location-exclusive operation; shared holders are compatible and in practice never coexist here
    if (_ownerThread.load(std::memory_order_relaxed) == std::thread::id {} && !HasWaitingExclusive()) {
        _descendantHolders.emplace(this_thread, 1);
        return;
    }

    auto insert_pos {std::ranges::find_if(_waitQueue, [ticket](const auto& e) { return e.Ticket > ticket; })};
    auto entry_it {_waitQueue.emplace(insert_pos)};
    entry_it->Ticket = ticket;
    entry_it->Waiter = this_thread;
    entry_it->Kind = WaitKind::DescendantHold;

    locker.unlock();

    int32_t state {WaitForGrant(entry_it)};

    if (state == WaitEntry::STATE_ABORTED) {
        throw EntityLockWaitAbortedException("EntityLock::RegisterDescendantHold aborted: shutdown in progress");
    }

    // GrantWaiters recorded this thread in `_descendantHolders` before waking it, so a grant needs nothing more here
    FO_VERIFY_AND_THROW(state == WaitEntry::STATE_GRANTED, "Descendant-hold waiter woke up in a non-granted state", ticket, state);
}

auto EntityLock::TryRegisterDescendantHold() -> bool
{
    auto this_thread {std::this_thread::get_id()};

    scoped_lock locker {_mutex};

    if (_ownerThread.load(std::memory_order_acquire) == this_thread || _descendantHolders.contains(this_thread)) {
        _descendantHolders[this_thread]++;
        return true;
    }

    if (_ownerThread.load(std::memory_order_relaxed) != std::thread::id {} || HasWaitingExclusive()) {
        return false;
    }

    _descendantHolders.emplace(this_thread, 1);
    return true;
}

void EntityLock::UnregisterDescendantHold() noexcept
{
    auto this_thread {std::this_thread::get_id()};

    scoped_lock locker {_mutex};

    auto it {_descendantHolders.find(this_thread)};
    FO_STRONG_ASSERT(it != _descendantHolders.end(), "Descendant-hold release without holder entry", _descendantHolders.size());

    if (--it->second == 0) {
        _descendantHolders.erase(it);

        // Dropping the last foreign mark may unblock a queued exclusive writer (GrantWaiters re-checks
        // both readers and remaining foreign marks, and no-ops while we still own the lock exclusively)
        GrantWaiters();
    }
}

auto EntityLock::GetDescendantHoldCountForCurrentThread() const noexcept -> int32_t
{
    scoped_lock locker {_mutex};

    auto it {_descendantHolders.find(std::this_thread::get_id())};
    return it != _descendantHolders.end() ? it->second : 0;
}

auto EntityLock::HasForeignDescendantHolder(std::thread::id self) const noexcept -> bool
{
    for (const auto& [tid, count] : _descendantHolders) {
        if (tid != self && count > 0) {
            return true;
        }
    }

    return false;
}

auto EntityLock::HasWaitingExclusive() const noexcept -> bool
{
    return std::ranges::any_of(_waitQueue, [](const WaitEntry& e) { return e.Kind == WaitKind::Exclusive && e.State.load(std::memory_order_acquire) == WaitEntry::STATE_WAITING; });
}

// The contended half of every acquisition: the uncontended grant stays unzoned because property access takes it on
// every read, while a wait here is a real block worth seeing in a capture
auto EntityLock::WaitForGrant(list<WaitEntry>::iterator entry_it) -> int32_t
{
    FO_TRACE_ZONE(Threading);

    // Looped because `atomic::wait` may return spuriously: the notification is best-effort and the standard
    // allows a wake before the value changes
    int32_t state {WaitEntry::STATE_WAITING};
    time_meter wait_time {};

    while (state == WaitEntry::STATE_WAITING) {
        entry_it->State.wait(WaitEntry::STATE_WAITING, std::memory_order_acquire);
        state = entry_it->State.load(std::memory_order_acquire);
    }

    timespan lock_wait_duration {wait_time.get_duration()};

    {
        scoped_lock locker {_mutex};

        _waitQueue.erase(entry_it);
    }

    if (state == WaitEntry::STATE_GRANTED) {
        SyncContext::RecordLockWait(lock_wait_duration);
    }

    return state;
}

void EntityLock::GrantWaiters() noexcept
{
    // Caller holds `_mutex`. Nothing can be granted while an exclusive owner still holds the lock
    if (_ownerThread.load(std::memory_order_relaxed) != std::thread::id {}) {
        return;
    }

    // FIFO by ticket, skipping entries already flipped to GRANTED or ABORTED, which linger until their waiter
    // wakes and erases them
    auto it {std::ranges::find_if(_waitQueue, [](const WaitEntry& e) { return e.State.load(std::memory_order_acquire) == WaitEntry::STATE_WAITING; })};

    if (it == _waitQueue.end()) {
        return;
    }

    if (it->Kind == WaitKind::Exclusive) {
        // Exclusive waiter: grant only once every reader AND every foreign descendant-mark has drained
        // (another thread working inside this entity's subtree must finish before we take the ancestor)
        if (!_sharedHolders.empty() || HasForeignDescendantHolder(it->Waiter)) {
            return;
        }

        int32_t expected {WaitEntry::STATE_WAITING};

        if (it->State.compare_exchange_strong(expected, WaitEntry::STATE_GRANTED, std::memory_order_acq_rel)) {
            _ownerThread.store(it->Waiter, std::memory_order_release);
            _recursionCount = 1;
            it->State.notify_one();
        }

        return;
    }

    // The run stops at the first exclusive waiter so writers are not starved, and each grant is recorded in
    // the holder map before waking, so a concurrent Acquire sees it as a live holder
    WaitKind kind {it->Kind};

    for (; it != _waitQueue.end(); ++it) {
        if (it->State.load(std::memory_order_acquire) != WaitEntry::STATE_WAITING) {
            continue;
        }
        if (it->Kind != kind) {
            break;
        }

        int32_t expected {WaitEntry::STATE_WAITING};

        if (it->State.compare_exchange_strong(expected, WaitEntry::STATE_GRANTED, std::memory_order_acq_rel)) {
            if (kind == WaitKind::Shared) {
                _sharedHolders.emplace(it->Waiter, 1);
            }
            else {
                _descendantHolders.emplace(it->Waiter, 1);
            }

            it->State.notify_one();
        }
    }
}

auto EntityLock::TryAcquire() -> bool
{
    auto this_thread {std::this_thread::get_id()};

    if (_ownerThread.load(std::memory_order_acquire) == this_thread) {
        scoped_lock locker {_mutex};

        _recursionCount++;
        return true;
    }

    unique_lock locker {_mutex};

    if (_ownerThread.load(std::memory_order_relaxed) != std::thread::id {} || !_sharedHolders.empty() || HasForeignDescendantHolder(this_thread)) {
        return false;
    }

    _ownerThread.store(this_thread, std::memory_order_release);
    _recursionCount = 1;
    tsan_acquire(this);
    return true;
}

void EntityLock::LockStateMutex()
{
    _mutex.lock();
}

bool EntityLock::TryLockStateMutex()
{
    return _mutex.try_lock();
}

void EntityLock::UnlockStateMutex() noexcept
{
    _mutex.unlock();
}

bool EntityLock::IsEnsureOpCompatible(bool is_exclusive) const noexcept
{
    auto this_thread {std::this_thread::get_id()};
    auto owner_thread {_ownerThread.load(std::memory_order_acquire)};

    if (is_exclusive) {
        return owner_thread == this_thread || (owner_thread == std::thread::id {} && _sharedHolders.empty() && !HasForeignDescendantHolder(this_thread));
    }

    return owner_thread == this_thread || _descendantHolders.contains(this_thread) || (owner_thread == std::thread::id {} && !HasWaitingExclusive());
}

void EntityLock::CommitEnsureOp(bool is_exclusive) noexcept
{
    auto this_thread {std::this_thread::get_id()};
    auto owner_thread {_ownerThread.load(std::memory_order_relaxed)};

    if (is_exclusive) {
        if (owner_thread == this_thread) {
            _recursionCount++;
        }
        else {
            _ownerThread.store(this_thread, std::memory_order_release);
            _recursionCount = 1;
            tsan_acquire(this);
        }
    }
    else if (owner_thread == this_thread || _descendantHolders.contains(this_thread)) {
        _descendantHolders[this_thread]++;
    }
    else {
        _descendantHolders.emplace(this_thread, 1);
    }
}

auto EntityLock::IsLockedByCurrentThread() const noexcept -> bool
{
    return _ownerThread.load(std::memory_order_acquire) == std::this_thread::get_id();
}

auto EntityLock::IsHeldByCurrentThread() const noexcept -> bool
{
    if (IsLockedByCurrentThread()) {
        return true;
    }

    scoped_lock locker {_mutex};

    return _sharedHolders.contains(std::this_thread::get_id());
}

auto EntityLock::GetOwner() const noexcept -> nptr<ServerEntity>
{
    return _owner.get_no_const();
}

auto EntityLock::WaiterCount() const noexcept -> size_t
{
    scoped_lock locker {_mutex};

    return _waitQueue.size();
}

auto EntityLock::GetExclusiveRecursionForCurrentThread() const noexcept -> int32_t
{
    if (_ownerThread.load(std::memory_order_acquire) != std::this_thread::get_id()) {
        return 0;
    }

    scoped_lock locker {_mutex};

    // Re-check under the lock: a concurrent Release on this thread cannot happen (we are the owner
    // and single-threaded for our own lock state), so the owner check + recursion read are stable
    return _ownerThread.load(std::memory_order_relaxed) == std::this_thread::get_id() ? _recursionCount : 0;
}

// Pure logging of the parent and widen chains with their lock states, so the violation the caller is about to
// throw is debuggable; the coverage decision was already made
static void LogUncoveredEntity(FO_LTA_ACCEPTS_DESTROYED nptr<const ServerEntity> entity) noexcept
{
    auto try_hold_entity {[](nptr<const ServerEntity> e) -> refcount_nptr<const ServerEntity> { return e.try_hold_ref(); }};

    auto lock_state {[](nptr<const EntityLock> lock) -> string_view {
        if (!lock) {
            return "none";
        }
        if (lock->IsLockedByCurrentThread()) {
            return "HELD-by-this-thread";
        }

        return "not-held";
    }};

    logging::write("SyncDiag access-without-sync: entity '{}' id={} destroyed={}", entity ? entity->GetName() : string_view {}, entity ? entity->GetId() : ident_t {}, entity && entity->IsDestroyed());

    for (auto walk {try_hold_entity(entity)}; walk; walk = walk->GetParentRaw()) {
        logging::write("SyncDiag   chain: '{}' id={} lock={}", walk->GetName(), walk->GetId(), lock_state(walk->GetEntityLock()));
    }

    auto widen {entity ? entity->GetSyncWidenEntity() : nullptr};

    for (auto walk {try_hold_entity(widen)}; walk; walk = walk->GetParentRaw()) {
        logging::write("SyncDiag   widen: '{}' id={} lock={}", walk->GetName(), walk->GetId(), lock_state(walk->GetEntityLock()));
    }

    // The offending call site. An uncovered access is always a bug to fix, and script-side catch
    // handlers otherwise swallow the exception before its stack is ever reported
    safe_call([] { logging::write("SyncDiag   stack:\n{}", stack_trace::format(stack_trace::get())); });
}

// Single-threaded logic runs every job on one worker, so no cover can ever be contended and the whole
// acquire/validate layer is bypassed — the mode is an engine setting, read through the entity at hand
auto IsSingleThreadedLogic(nptr<const ServerEntity> entity) noexcept -> bool
{
    return entity && entity->GetEngine()->Settings->Server.SingleThreadedLogic;
}

// One pass is authoritative because a reparent holds the entity's own lock, so a cover cannot flap mid-walk.
// A step passes on a held or lock-free ancestor of the entity's own chain or its widen-coupled one
auto IsEntityAccessValid(nptr<const ServerEntity> entity, bool diagnose) noexcept -> bool
{
    if (!entity) {
        return true;
    }

    if (IsSingleThreadedLogic(entity)) {
        return true;
    }

    auto current_ctx {SyncContext::GetCurrentOnThisThread()};
    FO_STRONG_ASSERT(current_ctx, "Entity access validation needs active sync context");
    ignore_unused(current_ctx);

    // The caller keeps the entity alive, so the answer most accesses get, its own lock, costs no reference counting.
    // Only its ancestors have to be pinned
    auto lock_covers {[](nptr<const EntityLock> lock) -> bool { return !lock || lock->IsLockedByCurrentThread(); }};

    if (lock_covers(entity->GetEntityLock())) {
        return true;
    }

    auto chain_covers {[&lock_covers](refcount_nptr<const ServerEntity> current) -> bool {
        for (; current; current = current->GetParentRaw()) {
            if (lock_covers(current->GetEntityLock())) {
                return true;
            }
        }

        return false;
    }};

    if (chain_covers(entity->GetParentRaw()) || chain_covers(entity->GetSyncWidenEntity())) {
        return true;
    }

    if (diagnose) {
        LogUncoveredEntity(entity);
    }

    return false;
}

SyncContext::SyncContext()
{
}

SyncContext::~SyncContext()
{
    // Holders must drain their locks with an explicit Release() before destruction, so a non-empty bucket here
    // is a buggy path; asserting beats throwing from a destructor, which would terminate anyway
    FO_STRONG_ASSERT(_cover.Locks.IsEmpty(), "SyncContext destroyed with held entity locks", _cover.Locks.GetCount());
    FO_STRONG_ASSERT(_cover.Marks.IsEmpty(), "SyncContext destroyed with held descendant-hold marks", _cover.Marks.GetCount());
    FO_STRONG_ASSERT(_singletonLocks.empty(), "SyncContext destroyed with held singleton locks", _singletonLocks.size());

    if (CurrentContext == this) {
        CurrentContext = _previousContext;
        _previousContext = nullptr;
    }
}

void SyncContext::Activate() noexcept
{
    // Save the previous current so a nested context (e.g. one created for script execution)
    // can pop back cleanly. Outermost Activate sees the slot empty and saves nullptr
    _previousContext = CurrentContext;
    CurrentContext = this;
}

void SyncContext::Deactivate() noexcept
{
    if (CurrentContext == this) {
        CurrentContext = _previousContext;
        _previousContext = nullptr;
    }
}

void SyncContext::RecordLockWait(timespan duration) noexcept
{
    for (nptr<SyncContext> context {CurrentContext}; context; context = context->_previousContext) {
        context->_lockWaitDuration += duration;
    }
}

SyncLockList::SyncLockList() = default;

SyncLockList::SyncLockList(SyncLockList&& other) noexcept = default;

auto SyncLockList::operator=(SyncLockList&& other) noexcept -> SyncLockList& = default;

SyncLockList::~SyncLockList() = default;

auto SyncLockList::Contains(ptr<const EntityLock> lock) const noexcept -> bool
{
    if (_locks.size() < INDEXED_LOCK_LIST_SIZE) {
        return std::ranges::any_of(_locks, [lock](const ptr<EntityLock>& listed) noexcept { return listed == lock; });
    }

    return _index.contains(lock);
}

auto SyncLockList::Add(ptr<ServerEntity> entity) noexcept -> bool
{
    auto lock {entity->GetEntityLock()};

    if (!lock || Contains(lock)) {
        return false;
    }

    // An entity that shares the lock of another one keeps that one in memory. The engine outlives those who share its lock
    auto owner {lock->GetOwner()};
    _owners.emplace_back(owner ? owner.as_ptr().hold_ref() : entity.hold_ref());
    _locks.emplace_back(lock);

    if (_locks.size() == INDEXED_LOCK_LIST_SIZE) {
        for (auto listed : _locks) {
            _index.emplace(listed);
        }
    }
    else if (_locks.size() > INDEXED_LOCK_LIST_SIZE) {
        _index.emplace(lock);
    }

    return true;
}

auto SyncLockList::TakeLast() noexcept -> pair<ptr<EntityLock>, refcount_ptr<ServerEntity>>
{
    pair<ptr<EntityLock>, refcount_ptr<ServerEntity>> last {_locks.back(), std::move(_owners.back())};
    _locks.pop_back();
    _owners.pop_back();

    if (_locks.size() < INDEXED_LOCK_LIST_SIZE) {
        _index.clear();
    }
    else {
        _index.erase(last.first);
    }

    return last;
}

// The cover of the entities as their links are now: whoever holds nothing of it reads them unprotected, so it has to be
// checked once the locks are there
static auto MakeSyncCover(FO_LTA_ACCEPTS_DESTROYED const_span<refcount_ptr<ServerEntity>> entities) noexcept -> SyncCover
{
    SyncCover cover {};

    for (const auto& entity : entities) {
        cover.Locks.Add(entity.get_no_const());
    }

    // Critter and Player are linked outside SetParent, so no parent walk finds the other half. The list grows while it is
    // walked, which would follow a longer chain of partners too
    for (size_t i {0}; i < cover.Locks.GetCount(); i++) {
        if (auto partner {cover.Locks.GetOwners()[i]->GetSyncWidenEntity()}) {
            cover.Locks.Add(partner);
        }
    }

    // An exclusive hold already excludes everybody below it, so only the other ancestors need a mark
    for (auto& owner : cover.Locks.GetOwners()) {
        for (auto parent {owner->GetParentRaw()}; parent; parent = parent->GetParentRaw()) {
            if (auto lock {parent->GetEntityLock()}; lock && !cover.Locks.Contains(lock)) {
                cover.Marks.Add(parent);
            }
        }
    }

    return cover;
}

// Whether the held entities still have only the ancestors and partners that the cover names. This is what makes it
// impossible for two threads to cover one entity, each through another way
static auto IsSyncCoverClosed(const SyncCover& cover) noexcept -> bool
{
    for (const auto& owner : cover.Locks.GetOwners()) {
        if (auto partner {owner->GetSyncWidenEntity()}) {
            if (auto lock {partner->GetEntityLock()}; lock && !cover.Locks.Contains(lock)) {
                return false;
            }
        }

        for (auto parent {owner->GetParentRaw()}; parent; parent = parent->GetParentRaw()) {
            if (auto lock {parent->GetEntityLock()}; lock && !cover.Locks.Contains(lock) && !cover.Marks.Contains(lock)) {
                return false;
            }
        }
    }

    return true;
}

// An exclusive lock of this thread on the entity or above it keeps every other thread out of the entity, and so does one
// on its widen partner or above that, because no cover has one of the two without the other
static auto IsKeptFromOthers(ptr<const ServerEntity> entity) noexcept -> bool
{
    auto is_locked {[](nptr<const EntityLock> lock) noexcept -> bool { return lock && lock->IsLockedByCurrentThread(); }};

    auto chain_is_locked {[&is_locked](refcount_nptr<const ServerEntity> current) noexcept -> bool {
        for (; current; current = current->GetParentRaw()) {
            if (is_locked(current->GetEntityLock())) {
                return true;
            }
        }

        return false;
    }};

    return is_locked(entity->GetEntityLock()) || chain_is_locked(entity->GetParentRaw()) || chain_is_locked(entity->GetSyncWidenEntity());
}

// Recomputing immediately would re-race the same in-flight reparent, so the first attempts yield and later
// ones sleep briefly, letting the transfer settle
static void BackoffBeforeSyncRetry(int32_t attempt) noexcept
{
    FO_TRACE_ZONE(Threading);

    if (attempt < BACKOFF_YIELD_ONLY_ATTEMPTS) {
        std::this_thread::yield();
    }
    else {
        int32_t shift {std::min(attempt - BACKOFF_YIELD_ONLY_ATTEMPTS, BACKOFF_MAX_SHIFT)};
        precise_sleep(std::chrono::microseconds(int64_t {50} << shift));
    }
}

// One recursion unit of a lock; bool = is-exclusive, otherwise a descendant-mark
using SyncLockOp = pair<ptr<EntityLock>, bool>;

// Marks an op that the caller already holds from a kept park grant; this value means none
static constexpr size_t NO_SYNC_LOCK_OP {std::numeric_limits<size_t>::max()};

static void AddSyncCoverOps(SyncCover& cover, vector<SyncLockOp>& ops) noexcept
{
    for (auto lock : cover.Locks.GetLocks()) {
        ops.emplace_back(lock, true);
    }
    for (auto lock : cover.Marks.GetLocks()) {
        ops.emplace_back(lock, false);
    }
}

// One total order across both kinds, so that threads after the same locks meet at the first of them
static void SortSyncLockOps(vector<SyncLockOp>& ops) noexcept
{
    std::ranges::sort(ops, [](const SyncLockOp& a, const SyncLockOp& b) { return !(a.first == b.first) ? a.first < b.first : a.second && !b.second; });
}

static auto TryAcquireOps(const_span<SyncLockOp> ops, size_t skip_index) noexcept -> size_t
{
    for (size_t i {0}; i < ops.size(); i++) {
        if (i == skip_index) {
            continue;
        }

        auto lock {ops[i].first};
        bool is_exclusive {ops[i].second};

        if (!(is_exclusive ? lock->TryAcquire() : lock->TryRegisterDescendantHold())) {
            return i;
        }
    }

    return ops.size();
}

static void ReleaseOp(const SyncLockOp& op) noexcept
{
    auto lock {op.first};

    if (op.second) {
        lock->Release();
    }
    else {
        lock->UnregisterDescendantHold();
    }
}

static void RollbackOps(const_span<SyncLockOp> ops, size_t count, size_t skip_index) noexcept
{
    for (size_t i {0}; i < count; i++) {
        if (i != skip_index && ops[i].second) {
            ReleaseOp(ops[i]);
        }
    }

    // Marks must outlive every exclusive descendant of the partial pass, or a single address-ordered release
    // could expose an ancestor while this thread still owns a descendant sorting after it
    for (size_t i {0}; i < count; i++) {
        if (i != skip_index && !ops[i].second) {
            ReleaseOp(ops[i]);
        }
    }
}

// The rest of stage 1 once the first attempt met contention: that attempt stays unzoned because every uncontended sync
// makes it, while this spin is a wait on other threads' locks and shows in a capture as one
static auto SpinForContendedOps(const_span<SyncLockOp> ops) noexcept -> bool
{
    FO_TRACE_ZONE(Threading);

    for (int32_t spins {1}; spins < NON_PARKING_SPIN_BUDGET; spins++) {
        std::this_thread::yield();

        size_t acquired {TryAcquireOps(ops, NO_SYNC_LOCK_OP)};

        if (acquired == ops.size()) {
            return true;
        }

        RollbackOps(ops, acquired, NO_SYNC_LOCK_OP);
    }

    std::this_thread::yield();
    return false;
}

// Stage 1: the whole set or nothing, without parking
static auto TryAcquireOpsWithoutParking(const_span<SyncLockOp> ops) noexcept -> bool
{
    size_t acquired {TryAcquireOps(ops, NO_SYNC_LOCK_OP)};

    if (acquired == ops.size()) {
        return true;
    }

    RollbackOps(ops, acquired, NO_SYNC_LOCK_OP);
    return SpinForContendedOps(ops);
}

// Stage 2: takes the whole set, parking on one lock at a time while holding nothing, so no wait-for cycle passes through
// a parked thread and nobody camps on a lock while waiting for another. An aborted park throws and leaves nothing held
static void AcquireOpsInTurn(const_span<SyncLockOp> ops)
{
    // One ticket for the whole acquire gives wound-wait seniority, which is this unbounded loop's progress
    // argument; the periodic diagnostic keeps a pathological spin from stalling silently
    uint64_t park_ticket {NextSyncTicket()};
    size_t parked_index {NO_SYNC_LOCK_OP}; // The op held over from the last park's grant

    for (int64_t round {1};; round++) {
        size_t acquired {TryAcquireOps(ops, parked_index)};

        if (acquired == ops.size()) {
            return;
        }

        // Rolled back to zero including the kept park grant, because the park below must hold nothing; exclusive
        // holds always go before any descendant mark
        if (parked_index != NO_SYNC_LOCK_OP && ops[parked_index].second) {
            ReleaseOp(ops[parked_index]);
        }

        RollbackOps(ops, acquired, parked_index);

        if (parked_index != NO_SYNC_LOCK_OP && !ops[parked_index].second) {
            ReleaseOp(ops[parked_index]);
        }

        if (round % 10000 == 0) {
            logging::write("Fair lock acquire is spinning: round {} over {} ops", round, ops.size());
        }

        // Park on the contended op alone (blocking, FIFO ticket), holding nothing
        auto contended_lock {ops[acquired].first};
        bool contended_exclusive {ops[acquired].second};

        if (contended_exclusive) {
            contended_lock->Acquire(park_ticket);
        }
        else {
            contended_lock->RegisterDescendantHold(park_ticket);
        }

        parked_index = acquired;
    }
}

static void ThrowSyncRetriesExhausted()
{
    throw EntitySyncRetriesExhaustedException("SyncEntities retry budget exhausted — entity reparenting or widen relinking raced lock acquisition repeatedly");
}

void SyncContext::SyncEntities(const_span<ptr<ServerEntity>> entities)
{
    FO_TRACE_ZONE(Threading);

    // Nothing is ever acquired in single-threaded logic, so there is no cover to replace and the cycle the
    // singleton guard below rejects needs a second thread to exist at all
    if (!entities.empty() && IsSingleThreadedLogic(entities.front())) {
        return;
    }

    // Holding the engine singleton and then syncing would close a {Engine,Entity} <-> {Entity,Engine} cycle
    // against another thread's per-property auto-lock, so scripts must Game.Unlock() first
    if (!_singletonLocks.empty()) {
        throw EntitySyncException("Cannot call Sync() while holding a singleton lock (e.g. Game.Lock()) — Unlock first to avoid the per-property auto-lock deadlock");
    }

    VerifyNoNestedContext();
    CurrentContext = this;

    // Callers hand over borrowed handles, and the retry path below drops the whole cover before recomputing it,
    // so every request is pinned once for the transition rather than trusting the caller across that window
    small_vector<refcount_ptr<ServerEntity>, 8> requested {};
    requested.reserve(entities.size());

    for (auto entity : entities) {
        requested.emplace_back(entity.hold_ref());
    }

    // Whoever waits gives the locks of the whole thread away, while the engine code above a ban relies on them, so
    // there only what this thread keeps from the others anyway can be locked
    bool must_not_wait {WorldChangeBan::IsActive()};

    if (must_not_wait) {
        for (const auto& entity : requested) {
            if (entity->GetEntityLock() && !IsKeptFromOthers(entity)) {
                throw WorldChangeBanException("Cannot wait for the lock of an entity while the engine writes a property or asks a predicate, do it from an event or a time event", entity->GetTypeName(), entity->GetId());
            }
        }
    }
    else if (!requested.empty()) {
        VerifyWaitAllowed(requested.front());
    }

    if (TryRetainCoveredRequest(entities)) {
        return;
    }

    // Below a ban the former cover stays until the new one is there, because it may be what keeps the others out
    if (!must_not_wait) {
        ReleaseLocks();
    }

    // Exactly the requested entities and their widen partners, with no escalation onto a shared parent:
    // that would leave a sibling merely covered rather than exclusively held, manufacturing contention
    for (int32_t attempt {0};; attempt++) {
        SyncCover cover {MakeSyncCover(requested)};
        vector<SyncLockOp> ops {};
        AddSyncCoverOps(cover, ops);
        SortSyncLockOps(ops);

        bool acquired {TryAcquireOpsWithoutParking(ops)};

        // Another thread has a part of a kept set only until its own attempt fails
        while (!acquired && must_not_wait) {
            acquired = TryAcquireOpsWithoutParking(ops);
        }

        if (!acquired) {
            SyncEntitiesInTurn(requested);
            return;
        }

        // The links were read without a lock, so a concurrent reparent or relink may have made the cover a wrong one
        if (IsSyncCoverClosed(cover)) {
            ReleaseLocks();
            _cover = std::move(cover);
            return;
        }

        RollbackOps(ops, ops.size(), NO_SYNC_LOCK_OP);

        if (attempt + 1 >= MAX_SYNC_RETRIES) {
            ThrowSyncRetriesExhausted();
        }

        BackoffBeforeSyncRetry(attempt);
    }
}

void SyncContext::SyncEntitiesInTurn(const_span<refcount_ptr<ServerEntity>> requested)
{
    FO_TRACE_ZONE(Threading);

    // This context holds nothing here, so these are the covers of the outer ones
    GiveThreadCoverAway();

    try {
        for (int32_t attempt {0};; attempt++) {
            if (_previousContext) {
                _previousContext->RenewThreadCover();
            }

            _cover = MakeSyncCover(requested);

            if (TryTakeThreadCover()) {
                return;
            }
            if (attempt + 1 >= MAX_SYNC_RETRIES) {
                ThrowSyncRetriesExhausted();
            }

            BackoffBeforeSyncRetry(attempt);
        }
    }
    catch (...) {
        // A handler may catch this, and then the code that has called it goes on with its own entities. So the outer
        // contexts get their covers back before anybody learns of the failure
        _cover = {};
        TakeThreadCoverBack();
        throw;
    }
}

void SyncContext::WidenEntities(const_span<ptr<ServerEntity>> extras)
{
    vector<ptr<ServerEntity>> request {};
    request.reserve(_cover.Locks.GetCount() + extras.size());

    // A held owner being destroyed stays: only its destroyer's thread can hold it, and its handlers still work on it
    for (auto& owner : _cover.Locks.GetOwners()) {
        if (!owner->IsDestroyed()) {
            request.emplace_back(owner);
        }
    }

    for (auto extra : extras) {
        request.emplace_back(extra);
    }

    SyncEntities(request);
}

void SyncContext::YieldLocks()
{
    FO_TRACE_ZONE(Threading);

    // Same cycle SyncEntities refuses: the singleton bucket must not be traded against per-property auto-locks
    if (!_singletonLocks.empty()) {
        throw EntitySyncException("Cannot yield sync cover while holding a singleton lock (e.g. Game.Lock()) - Unlock first");
    }
    if (WorldChangeBan::IsActive()) {
        throw WorldChangeBanException("Cannot give locks away while the engine writes a property or asks a predicate, do it from an event or a time event");
    }

    VerifyNoNestedContext();

    bool holds_anything {false};

    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        holds_anything |= !context->IsEmpty();

        if (!context->_cover.Locks.IsEmpty()) {
            VerifyWaitAllowed(context->_cover.Locks.GetOwners().front());
        }
    }

    if (!holds_anything) {
        return;
    }

    // Each release hands a lock to its parked waiter, and the fresh ticket of the re-take queues behind it, so the waiter
    // finishes its work before this thread continues. The slice also lets a thread that has not parked yet take one
    GiveThreadCoverAway();
    std::this_thread::yield();

    if (!TakeThreadCoverBack()) {
        throw EntityLockWaitAbortedException("Yield of the sync cover aborted: shutdown in progress");
    }
}

void SyncContext::GiveThreadCoverAway() noexcept
{
    // Marks go last, because a mark must outlive the descendant it stands for
    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        for (auto lock : context->_cover.Locks.GetLocks()) {
            lock->Release();
        }
        for (auto lock : context->_singletonLocks) {
            lock->Release();
        }
    }
    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        for (auto lock : context->_cover.Marks.GetLocks()) {
            lock->UnregisterDescendantHold();
        }
    }
}

void SyncContext::RenewThreadCover() noexcept
{
    // Nothing of a former cover is dropped, because the code above holds it for a reason that is not known here
    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        context->_cover = MakeSyncCover(context->_cover.Locks.GetOwners());
    }
}

auto SyncContext::TryTakeThreadCover() -> bool
{
    vector<SyncLockOp> ops {};

    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        AddSyncCoverOps(context->_cover, ops);

        for (auto lock : context->_singletonLocks) {
            ops.emplace_back(lock, true);
        }
    }

    SortSyncLockOps(ops);
    AcquireOpsInTurn(ops);

    for (nptr<SyncContext> context {this}; context; context = context->_previousContext) {
        if (!IsSyncCoverClosed(context->_cover)) {
            RollbackOps(ops, ops.size(), NO_SYNC_LOCK_OP);
            return false;
        }
    }

    return true;
}

auto SyncContext::TakeThreadCoverBack() noexcept -> bool
{
    bool is_aborted {false};

    for (int32_t attempt {0};; attempt++) {
        RenewThreadCover();

        try {
            if (TryTakeThreadCover()) {
                return !is_aborted;
            }
        }
        catch (const EntityLockWaitAbortedException&) {
            // The code above relies on its locks whatever happens, so an aborted wait only starts over
            is_aborted = true;
        }

        BackoffBeforeSyncRetry(attempt);
    }
}

void SyncContext::VerifyNoNestedContext() const
{
    // A wait gives away the locks of this context and of the outer ones, so a nested one would keep its own
    if (CurrentContext && CurrentContext != this) {
        throw EntitySyncException("Cannot wait for entity locks in an outer sync context while a nested one is active");
    }
}

void SyncContext::VerifyWaitAllowed(ptr<const ServerEntity> entity)
{
    // Nothing ever waits there
    if (IsSingleThreadedLogic(entity)) {
        return;
    }

    auto engine_lock {entity->GetEngine()->GetEntityLock()};

    if (!engine_lock->IsLockedByCurrentThread()) {
        return;
    }

    // A handler of an engine property runs under a lock of the engine that no context lists, so no wait gives it away,
    // while the thread that this one waits for may need the engine next
    size_t listed {0};

    for (nptr<SyncContext> context {CurrentContext}; context; context = context->_previousContext) {
        listed += context->_cover.Locks.Contains(engine_lock) ? 1 : 0;
        listed += numeric_cast<size_t>(std::ranges::count(context->_singletonLocks, engine_lock));
    }

    if (numeric_cast<size_t>(engine_lock->GetExclusiveRecursionForCurrentThread()) > listed) {
        throw EntitySyncException("Cannot wait for entity locks while a property of the engine is written, do it from an event or a time event");
    }
}

auto SyncContext::TryRetainCoveredRequest(const_span<ptr<ServerEntity>> requested) -> bool
{
    if (_cover.Locks.IsEmpty()) {
        return false;
    }

    // A nested transfer leaves this context a mark on every former ancestor, and only a new cover drops those
    SyncLockList ancestors {};

    for (auto& owner : _cover.Locks.GetOwners()) {
        for (auto parent {owner->GetParentRaw()}; parent; parent = parent->GetParentRaw()) {
            ancestors.Add(parent);
        }
    }

    if (!std::ranges::all_of(_cover.Marks.GetLocks(), [&ancestors](const ptr<EntityLock>& mark) { return ancestors.Contains(mark); })) {
        return false;
    }

    SyncLockList requested_locks {};
    small_vector<ptr<ServerEntity>, 8> missing {};

    for (auto entity : requested) {
        auto lock {entity->GetEntityLock()};

        if (!lock) {
            continue;
        }

        requested_locks.Add(entity);

        // The partner comes with the entity, so a request for one of the two does not leave the other out
        if (auto partner {(lock->GetOwner() ? lock->GetOwner() : entity.as_nptr())->GetSyncWidenEntity()}) {
            requested_locks.Add(partner);
        }

        if (_cover.Locks.Contains(lock)) {
            continue;
        }
        if (!IsKeptFromOthers(entity)) {
            return false;
        }

        missing.emplace_back(entity);
    }

    // A held lock the request leaves out means the caller replaces the cover rather than widens it
    for (auto held_lock : _cover.Locks.GetLocks()) {
        if (!requested_locks.Contains(held_lock)) {
            return false;
        }
    }

    for (auto entity : missing) {
        EnsureEntitySyncedImpl(entity);
    }

    return true;
}

void SyncContext::SyncEntity(nptr<ServerEntity> entity)
{
    if (!entity) {
        return;
    }

    small_vector<ptr<ServerEntity>, 1> sync_entities {entity};
    SyncEntities(sync_entities);
}

void SyncContext::SyncHolder(ptr<ServerEntity> entity)
{
    auto entity_holder {entity.hold_ref()};
    ignore_unused(entity_holder);

    int32_t attempt {0};

    for (auto holder {entity->GetParent()}; holder && !IsEntityAccessValid(holder, false); holder = entity->GetParent()) {
        // A refusal is no failed wait: a new attempt would not cure it
        try {
            SyncEntity(holder);
        }
        catch (const EntityLockWaitAbortedException&) {
            BackoffBeforeSyncRetry(attempt++);
        }
        catch (const EntitySyncRetriesExhaustedException&) {
            BackoffBeforeSyncRetry(attempt++);
        }
    }
}

void SyncContext::EnsureEntitySynced(nptr<ServerEntity> entity)
{
    if (!entity) {
        return;
    }

    // Every thread reads the static content of maps, and no lock could keep them away from a change
    if (!entity->GetEntityLock()) {
        throw EntitySyncException("Entity without a lock is shared by all threads and cannot be changed", entity->GetName(), entity->GetId());
    }

    if (IsSingleThreadedLogic(entity)) {
        return;
    }

    if (!IsEntityAccessValid(entity, true)) {
        throw EntitySyncException("EnsureEntitySynced: entity is neither locked nor covered — its scope must be Sync'd in advance", entity->GetName(), entity->GetId());
    }

    EnsureEntitySyncedImpl(entity);
}

void SyncContext::EnsureFreshEntitySynced(nptr<ServerEntity> entity)
{
    FO_VERIFY_AND_THROW(entity, "Fresh entity capture requires a non-null entity");
    FO_VERIFY_AND_THROW(!entity->IsDestroying(), "Fresh entity capture cannot retain an entity that is being destroyed", entity->GetName(), entity->GetId());
    FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Fresh entity capture cannot retain a destroyed entity", entity->GetName(), entity->GetId());
    FO_VERIFY_AND_THROW(!entity->GetParentRaw(), "Fresh entity capture requires an unpublished parentless entity", entity->GetName(), entity->GetId());

    if (IsSingleThreadedLogic(entity)) {
        return;
    }

    EnsureEntitySyncedImpl(entity);
}

void FO_TSA_NO_ANALYSIS SyncContext::EnsureEntitySyncedImpl(ptr<ServerEntity> entity)
{
    // The trusted entry point may take an unpublished entity's lock under an empty context, while the ordinary
    // one first proves cover; both retain it here so publication cannot unprotect the native call
    auto lock {entity->GetEntityLock()};

    if (!lock) {
        return;
    }

    // Ownership by another active context is not enough, because this one must keep the lock alive when that
    // context releases; it also makes repeated retention idempotent
    if (_cover.Locks.Contains(lock) || std::ranges::find(_singletonLocks, lock) != _singletonLocks.end()) {
        return;
    }

    // Retention only, never a release-and-reacquire: what this context lacks of the cover is taken as one
    // ascending-address transaction. Nobody else can change the links of a covered entity, so one reading is enough
    refcount_ptr<ServerEntity> pinned_entity {entity.hold_ref()};
    SyncCover cover {MakeSyncCover(const_span<refcount_ptr<ServerEntity>> {&pinned_entity, 1})};
    SyncCover lacking {};

    for (auto& owner : cover.Locks.GetOwners()) {
        if (auto owner_lock {owner->GetEntityLock()}; owner_lock && !_cover.Locks.Contains(owner_lock)) {
            lacking.Locks.Add(owner);
        }
    }
    for (auto& owner : cover.Marks.GetOwners()) {
        if (auto owner_lock {owner->GetEntityLock()}; owner_lock && !_cover.Locks.Contains(owner_lock) && !_cover.Marks.Contains(owner_lock)) {
            lacking.Marks.Add(owner);
        }
    }

    vector<SyncLockOp> ops {};
    AddSyncCoverOps(lacking, ops);
    SortSyncLockOps(ops);

    // Only ever adds to the held set, and the exclusively held ancestor already excludes the whole subtree, so
    // the acquisition is mandatory and throws only on a broken cover contract, never on ordinary contention
    {
        for (size_t i {1}; i < ops.size(); i++) {
            FO_VERIFY_AND_THROW(ops[i - 1].first < ops[i].first, "Ensure acquisition operations must be sorted and unique", i);
        }

        vector<ptr<EntityLock>> state_locked {};
        state_locked.reserve(ops.size());

        auto unlock_state {scope_exit([&state_locked]() FO_TSA_NO_ANALYSIS noexcept {
            for (auto it {state_locked.rbegin()}; it != state_locked.rend(); ++it) {
                (*it)->UnlockStateMutex();
            }
        })};

        // Every miss under a covered entity is a foreign thread mid-flight through its own non-blocking pass,
        // which clears in microseconds; nothing is retained across the back-off, so retrying always progresses
        for (int32_t attempt {0};; attempt++) {
            bool acquired {true};

            for (const auto& [const_lock, is_exclusive] : ops) {
                ignore_unused(is_exclusive);
                auto op_lock {const_lock};

                if (!op_lock->TryLockStateMutex()) {
                    acquired = false;
                    break;
                }

                state_locked.emplace_back(op_lock);
            }

            // Preflight the complete batch before changing a recursion counter, owner, or descendant mark
            if (acquired) {
                for (const auto& [op_lock, is_exclusive] : ops) {
                    if (!op_lock->IsEnsureOpCompatible(is_exclusive)) {
                        acquired = false;
                        break;
                    }
                }
            }

            if (acquired) {
                break;
            }

            // Roll the partial batch back before backing off: parking on a prefix would block the very
            // foreign pass whose completion we are waiting for
            for (auto it {state_locked.rbegin()}; it != state_locked.rend(); ++it) {
                (*it)->UnlockStateMutex();
            }

            state_locked.clear();

            if (attempt + 1 >= MAX_SYNC_RETRIES) {
                throw EntitySyncRetriesExhaustedException("EnsureEntitySynced: covered entity lock is contended", entity->GetName(), entity->GetId());
            }

            BackoffBeforeSyncRetry(attempt);
        }

        // Every state mutex is still held and all operations are compatible, and terminate-on-OOM allocation
        // means nothing recoverable can split this commit
        for (const auto& [const_lock, is_exclusive] : ops) {
            auto op_lock {const_lock};
            op_lock->CommitEnsureOp(is_exclusive);
        }
    }

    for (auto& owner : lacking.Locks.GetOwners()) {
        _cover.Locks.Add(owner);
    }
    for (auto& owner : lacking.Marks.GetOwners()) {
        _cover.Marks.Add(owner);
    }
}

void SyncContext::Release() noexcept
{
    // Both buckets are drained so the destructor's empty-bucket contract holds even when a job leaked a
    // singleton lock; the releases are noexcept and no-op on empty buckets
    ReleaseLocks();
    ReleaseSingletonLocks();
}

auto SyncContext::GetHeldEntities() -> vector<ptr<ServerEntity>>
{
    vector<ptr<ServerEntity>> entities {};
    entities.reserve(_cover.Locks.GetCount());

    for (auto& owner : _cover.Locks.GetOwners()) {
        entities.emplace_back(owner);
    }

    return entities;
}

void SyncContext::LockSingleton(ptr<EntityLock> lock)
{
    FO_TRACE_ZONE(Threading);

    // A fresh ticket keeps this call in the same FIFO fairness as a normal Sync acquisition; recursion on the
    // same thread is handled inside EntityLock without re-queuing
    uint64_t ticket {NextSyncTicket()};
    lock->Acquire(ticket);

    // Separate from the cover, which `SyncEntities` replaces wholesale, because a `Game.Lock()` singleton
    // must survive every later `Sync::Lock(...)` in the same job
    _singletonLocks.emplace_back(lock);
}

void SyncContext::UnlockSingleton(ptr<EntityLock> lock)
{
    FO_VERIFY_AND_THROW(lock->IsLockedByCurrentThread(), "Entity lock is not held by current thread");

    // Pop the most recent matching entry — paired LIFO with LockSingleton. If the script side
    // mismatches Lock/Unlock counts the leftover entries get drained at job exit
    auto rit {std::ranges::find(std::ranges::reverse_view(_singletonLocks), lock)};
    FO_VERIFY_AND_THROW(rit != _singletonLocks.rend(), "Singleton entity lock release does not match any lock held by this sync context", lock.void_cast(), _singletonLocks.size());
    _singletonLocks.erase(std::next(rit).base());

    lock->Release();
}

void SyncContext::ReleaseSingletonLocks() noexcept
{
    // Drain in reverse so recursion counts unwind in LIFO order (matches Acquire/Release pairing)
    for (auto it {_singletonLocks.rbegin()}; it != _singletonLocks.rend(); ++it) {
        (*it)->Release();
    }

    _singletonLocks.clear();
}

auto SyncContext::ValidateAccess(nptr<const ServerEntity> entity) const noexcept -> bool
{
    if (!entity) {
        return false;
    }

    if (IsSingleThreadedLogic(entity)) {
        return true;
    }

    auto lock {entity->GetEntityLock()};

    if (!lock) {
        return true;
    }

    return lock->IsLockedByCurrentThread();
}

void SyncContext::ReleaseLocks() noexcept
{
    SyncCover cover {std::exchange(_cover, SyncCover {})};

    // While we hold an entity's own lock its refcount is stable, so a sole remaining pin proves it unreachable. Such an
    // entity dies at the end of the iteration together with its lock, which must not be released afterwards
    while (!cover.Locks.IsEmpty()) {
        auto [lock, owner] {cover.Locks.TakeLast()};
        bool dies_with_its_lock {lock->GetOwner() == owner && owner->GetRefCount() == 1};

        if (!dies_with_its_lock) {
            lock->Release();
        }
    }

    // A mark must outlive the descendant it stands for
    while (!cover.Marks.IsEmpty()) {
        auto [lock, owner] {cover.Marks.TakeLast()};
        lock->UnregisterDescendantHold();
    }
}

auto SyncContext::GetCurrentOnThisThread() noexcept -> nptr<SyncContext>
{
    return CurrentContext;
}

auto SyncContext::GetOutermostOnThisThread() noexcept -> nptr<SyncContext>
{
    auto ctx {CurrentContext};

    if (!ctx) {
        return nullptr;
    }

    while (ctx->_previousContext) {
        ctx = ctx->_previousContext;
    }

    return ctx;
}

void SyncContext::RetainEntityPairInCurrentChain(ptr<ServerEntity> first, ptr<ServerEntity> second)
{
    auto first_lock {first->GetEntityLock()};
    auto second_lock {second->GetEntityLock()};
    FO_VERIFY_AND_THROW(first_lock && second_lock, "Missing lock in sync pair");

    // Whoever holds one half of the new link has to hold the other one too, and the outer contexts still hold theirs when
    // this one is gone
    for (auto ctx {CurrentContext}; ctx; ctx = ctx->_previousContext) {
        if (ctx->_cover.Locks.Contains(first_lock) || ctx->_cover.Locks.Contains(second_lock)) {
            ctx->EnsureEntitySynced(first);
            ctx->EnsureEntitySynced(second);
        }
    }
}

void SyncContext::MarkNewAncestorsInCurrentChain(ptr<ServerEntity> entity) noexcept
{
    auto lock {entity->GetEntityLock()};

    if (!lock) {
        return;
    }

    // A context that holds the entity or something in it has marks on the former ancestors only
    for (auto ctx {CurrentContext}; ctx; ctx = ctx->_previousContext) {
        if (ctx->_cover.Locks.Contains(lock) || ctx->_cover.Marks.Contains(lock)) {
            ctx->MarkAncestors(entity);
        }
    }
}

void SyncContext::MarkAncestors(ptr<ServerEntity> entity) noexcept
{
    for (auto parent {entity->GetParentRaw()}; parent; parent = parent->GetParentRaw()) {
        auto lock {parent->GetEntityLock()};

        if (!lock || _cover.Locks.Contains(lock) || _cover.Marks.Contains(lock)) {
            continue;
        }

        // This thread covers the new holder, so another one has the lock only until its own attempt fails
        for (int32_t attempt {0}; !lock->TryRegisterDescendantHold(); attempt++) {
            if (!IsKeptFromOthers(parent)) {
                FO_VERIFY_AND_CONTINUE(false, "Entity got a holder that this thread does not cover", entity->GetName(), entity->GetId(), parent->GetName(), parent->GetId());
                return;
            }

            BackoffBeforeSyncRetry(attempt);
        }

        _cover.Marks.Add(parent);
    }
}

thread_local optional<SyncContext> ThreadSyncScope::_ctx {};

auto ThreadSyncScope::IsOpen() noexcept -> bool
{
    return _ctx.has_value();
}

void ThreadSyncScope::Open() noexcept
{
    FO_STRONG_ASSERT(!IsOpen(), "Sync scope of this thread is already open");

    _ctx.emplace();
    _ctx->Activate();
}

void ThreadSyncScope::Close() noexcept
{
    FO_STRONG_ASSERT(IsOpen(), "Sync scope of this thread is not open");

    _ctx->Release();
    _ctx->Deactivate();
    _ctx.reset();
}

auto NextSyncTicket() noexcept -> uint64_t
{
    return TicketCounter.fetch_add(1, std::memory_order_relaxed);
}

void EnsureEntitySynced(nptr<ServerEntity> entity)
{
    auto ctx {SyncContext::GetCurrentOnThisThread()};
    FO_VERIFY_AND_THROW(ctx, "Missing script execution context");
    ctx->EnsureEntitySynced(entity);
}

FO_END_NAMESPACE
