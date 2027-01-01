// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(EntitySyncException);
FO_DECLARE_EXCEPTION_EXT(EntityLockWaitAbortedException, EntitySyncException);
FO_DECLARE_EXCEPTION_EXT(EntitySyncRetriesExhaustedException, EntitySyncException);

class ServerEngine;
class ServerEntity;
class EntityManager;

auto NextSyncTicket() noexcept -> uint64_t;

// The read-path coverage check — reparenting is stricter and needs the entity's own lock. `diagnose` dumps the
// parent chain before the caller throws, which the non-throwing Game.IsEntityLocked probe turns off
auto IsEntityAccessValid(FO_LTA_ACCEPTS_DESTROYED nptr<const ServerEntity> entity, bool diagnose = true) noexcept -> bool;
// True when the owning engine runs its logic on a single worker, which is when the cover model is bypassed
auto IsSingleThreadedLogic(FO_LTA_ACCEPTS_DESTROYED nptr<const ServerEntity> entity) noexcept -> bool;

class EntityLock final
{
public:
    EntityLock();
    // The lock is a part of the entity, so a holder of the lock keeps the entity in memory
    explicit EntityLock(ptr<ServerEntity> owner);
    EntityLock(const EntityLock&) = delete;
    EntityLock(EntityLock&&) noexcept = delete;
    auto operator=(const EntityLock&) = delete;
    auto operator=(EntityLock&&) noexcept = delete;
    ~EntityLock();

    [[nodiscard]] auto IsLockedByCurrentThread() const noexcept -> bool;
    [[nodiscard]] auto IsHeldByCurrentThread() const noexcept -> bool; // A shared hold counts too
    [[nodiscard]] auto GetOwner() const noexcept -> nptr<ServerEntity>; // None for the lock of the engine
    [[nodiscard]] auto WaiterCount() const noexcept -> size_t;
    [[nodiscard]] bool IsEnsureOpCompatible(bool is_exclusive) const noexcept FO_TSA_REQUIRES(_mutex);

    auto GetExclusiveRecursionForCurrentThread() const noexcept -> int32_t;

    // Exclusive ("write") acquisition. One owner thread at a time; re-entrant on that thread via
    // `_recursionCount`. Blocks until no shared holders and no other exclusive owner remain
    void Acquire(uint64_t ticket);
    auto TryAcquire() -> bool;
    void Release() noexcept;

    // Used for Game-singleton property reads so concurrent readers do not serialize on the engine-global lock;
    // an exclusive owner subsumes it into its own recursion
    void AcquireShared(uint64_t ticket);
    void ReleaseShared() noexcept;

    // Bookkeeping, not access: nobody reads through the mark, it only tells an ancestor's exclusive Acquire that
    // a descendant is busy
    void RegisterDescendantHold(uint64_t ticket);
    auto TryRegisterDescendantHold() -> bool;
    void UnregisterDescendantHold() noexcept;

    auto GetDescendantHoldCountForCurrentThread() const noexcept -> int32_t;

    // Force-aborts the waiters parked at the time of the call; later acquisitions wait normally, so shutdown
    // can still take the lock after unwinding them
    void AbortPendingWaiters() noexcept;

    // Ensure is split into a read-only compatibility check and a no-throw commit so SyncContext can make a
    // multi-lock batch all-or-nothing; never hold the state mutex across a blocking operation
    void LockStateMutex() FO_TSA_ACQUIRE(_mutex);
    bool TryLockStateMutex() FO_TSA_TRY_ACQUIRE(true, _mutex);
    void UnlockStateMutex() noexcept FO_TSA_RELEASE(_mutex);
    void CommitEnsureOp(bool is_exclusive) noexcept FO_TSA_REQUIRES(_mutex);

private:
    // Shared and DescendantHold never coexist on one lock, because a Game singleton is in no entity's parent
    // chain, so their grant logic stays disjoint
    enum class WaitKind : uint8_t
    {
        Exclusive,
        Shared,
        DescendantHold,
    };

    struct WaitEntry
    {
        // Atomic because it carries the cross-thread hand-off; the CAS in Release / AbortPendingWaiters is what
        // disambiguates the abort-races-grant window
        static constexpr int32_t STATE_WAITING {0};
        static constexpr int32_t STATE_GRANTED {1};
        static constexpr int32_t STATE_ABORTED {2};

        uint64_t Ticket {};
        std::thread::id Waiter {};
        WaitKind Kind {WaitKind::Exclusive};
        std::atomic<int32_t> State {STATE_WAITING};
    };

    // A linear inline vector, not a hash map: holders per lock stay in the low single digits and an idle lock
    // must allocate nothing across millions of entities. Emplace assumes the key is absent
    class ThreadHoldCounts final
    {
    public:
        using value_type = pair<std::thread::id, int32_t>;
        using storage_type = small_vector<value_type, 2>;

        [[nodiscard]] auto find(std::thread::id id) noexcept { return std::ranges::find(_entries, id, &value_type::first); }
        [[nodiscard]] auto find(std::thread::id id) const noexcept { return std::ranges::find(_entries, id, &value_type::first); }
        [[nodiscard]] auto contains(std::thread::id id) const noexcept -> bool { return find(id) != _entries.end(); }
        [[nodiscard]] auto empty() const noexcept -> bool { return _entries.empty(); }
        [[nodiscard]] auto size() const noexcept -> size_t { return _entries.size(); }
        [[nodiscard]] auto begin() noexcept { return _entries.begin(); }
        [[nodiscard]] auto begin() const noexcept { return _entries.begin(); }
        [[nodiscard]] auto end() noexcept { return _entries.end(); }
        [[nodiscard]] auto end() const noexcept { return _entries.end(); }

        [[nodiscard]] auto operator[](std::thread::id id) -> int32_t&
        {
            if (auto it {find(id)}; it != _entries.end()) {
                return it->second;
            }

            return _entries.emplace_back(id, 0).second;
        }

        void emplace(std::thread::id id, int32_t count) { _entries.emplace_back(id, count); }
        void erase(storage_type::const_iterator it) { _entries.erase(it); }

    private:
        storage_type _entries {};
    };

    // Called without `_mutex`: parks on a queued entry until it is granted or aborted, then dequeues it and
    // returns the final state
    auto WaitForGrant(list<WaitEntry>::iterator entry_it) -> int32_t;
    // Called under `_mutex`. Consecutive shared waiters are granted together but the run stops at the first
    // exclusive one, so readers batch without starving writers
    void GrantWaiters() noexcept FO_TSA_REQUIRES(_mutex);

    // A foreign mark means another thread is working inside this subtree, so an exclusive Acquire must wait;
    // own marks never block. Caller holds `_mutex`
    bool HasForeignDescendantHolder(std::thread::id self) const noexcept FO_TSA_REQUIRES(_mutex);
    // True if an exclusive waiter is already parked ahead — a new Shared/DescendantHold request queues
    // behind it so a writer is not starved by a stream of readers/sibling marks. Caller holds `_mutex`
    bool HasWaitingExclusive() const noexcept FO_TSA_REQUIRES(_mutex);

    const nptr<ServerEntity> _owner {};
    mutable mutex _mutex {};
    std::atomic<std::thread::id> _ownerThread {};
    int32_t _recursionCount FO_TSA_GUARDED_BY(_mutex) {};
    ThreadHoldCounts _sharedHolders FO_TSA_GUARDED_BY(_mutex) {}; // Per-thread shared ("read") holders with their recursion counts
    // How many descendants of this entity each thread holds; a foreign entry blocks this lock's exclusive
    // Acquire while the owner's own entry does not
    ThreadHoldCounts _descendantHolders FO_TSA_GUARDED_BY(_mutex) {};
    list<WaitEntry> _waitQueue FO_TSA_GUARDED_BY(_mutex) {};
};

// The locks of one kind that a context takes together, each with the entity that keeps it in memory. A scan finds the few
// locks of a usual cover fastest, while the lock of the whole world is one long list and gets an index
class SyncLockList final
{
public:
    // Defined in the source file, because they need the entity class that this header hides
    SyncLockList();
    SyncLockList(const SyncLockList&) = delete;
    SyncLockList(SyncLockList&& other) noexcept;
    auto operator=(const SyncLockList&) = delete;
    auto operator=(SyncLockList&& other) noexcept -> SyncLockList&;
    ~SyncLockList();

    [[nodiscard]] auto IsEmpty() const noexcept -> bool { return _locks.empty(); }
    [[nodiscard]] auto GetCount() const noexcept -> size_t { return _locks.size(); }
    [[nodiscard]] auto GetLocks() noexcept -> span<ptr<EntityLock>> { return _locks; }
    [[nodiscard]] auto GetOwners() noexcept -> span<refcount_ptr<ServerEntity>> { return _owners; }
    [[nodiscard]] auto GetOwners() const noexcept -> const_span<refcount_ptr<ServerEntity>> { return _owners; }
    [[nodiscard]] auto Contains(ptr<const EntityLock> lock) const noexcept -> bool;

    // Lists the lock of the entity; false when it has none or the lock is listed already
    auto Add(FO_LTA_ACCEPTS_DESTROYED ptr<ServerEntity> entity) noexcept -> bool;
    auto TakeLast() noexcept -> pair<ptr<EntityLock>, refcount_ptr<ServerEntity>>;

private:
    small_vector<ptr<EntityLock>, 4> _locks {};
    vector<refcount_ptr<ServerEntity>> _owners {};
    unordered_set<ptr<const EntityLock>> _index {};
};

// What a context takes for its entities: their own locks and those of their widen partners, and on every other lock above
// them a mark that keeps other threads from taking it exclusively
struct SyncCover
{
    SyncLockList Locks {};
    SyncLockList Marks {};
};

// The cover of a context is closed: with an entity it has the widen partner and every ancestor. That is why two threads
// never cover one entity in different ways, so whoever changes a holder or a link completes the covers of its thread
class FO_LTA_TRUSTED(LockIsExclusive, "dda075da") SyncContext final
{
public:
    SyncContext();
    SyncContext(const SyncContext&) = delete;
    SyncContext(SyncContext&&) noexcept = delete;
    auto operator=(const SyncContext&) = delete;
    auto operator=(SyncContext&&) noexcept = delete;
    ~SyncContext();

    [[nodiscard]] auto ValidateAccess(nptr<const ServerEntity> entity) const noexcept -> bool;
    [[nodiscard]] auto IsEmpty() const noexcept -> bool { return _cover.Locks.IsEmpty() && _singletonLocks.empty(); }
    [[nodiscard]] auto GetHeldEntities() -> vector<ptr<ServerEntity>>;
    [[nodiscard]] auto GetLockWaitDuration() const noexcept -> timespan { return _lockWaitDuration; }

    static auto GetCurrentOnThisThread() noexcept -> nptr<SyncContext>;
    static auto GetOutermostOnThisThread() noexcept -> nptr<SyncContext>;
    // Two covered entities are about to become widen partners: every context of this thread that holds one gets both
    static void RetainEntityPairInCurrentChain(ptr<ServerEntity> first, ptr<ServerEntity> second);
    // An entity has got a holder: every context of this thread that holds the entity or something in it marks the holder
    static void MarkNewAncestorsInCurrentChain(ptr<ServerEntity> entity) noexcept;
    // Refuses where no wait is possible, so what may have to wait halfway asks before it begins
    static void VerifyWaitAllowed(ptr<const ServerEntity> entity);

    void Activate() noexcept;
    void Deactivate() noexcept;
    void SyncEntities(const_span<ptr<ServerEntity>> entities);
    // Keeps the live held set and adds `extras`; held entries that are gone are dropped on the way
    void WidenEntities(const_span<ptr<ServerEntity>> extras);
    void SyncEntity(FO_LTA_ACCEPTS_DESTROYED nptr<ServerEntity> entity);
    // Covers the holder that scripts may have given to an entity of this thread, and ends when there is none. The callers have
    // begun a teardown, which nothing may stop halfway, so a wait that is aborted or finds another holder only starts over
    void SyncHolder(ptr<ServerEntity> entity);
    void EnsureEntitySynced(FO_LTA_ACCEPTS_DESTROYED nptr<ServerEntity> entity);
    // Hands every lock this thread holds, outer contexts included, to the threads queued on it and takes the cover of the
    // same entities back, so a retry waits for another thread's progress in place; state read before it may have changed
    void YieldLocks();
    void Release() noexcept;

    // Recorded in a separate bucket from the cover, which a later `Sync::Lock(...)` replaces wholesale and
    // would otherwise drop singletons under the caller's feet; job exit drains both
    void LockSingleton(ptr<EntityLock> lock);
    void UnlockSingleton(ptr<EntityLock> lock);

private:
    friend class EntityLock;
    friend class EntityManager;
    friend class ServerEngine;

    // A parked wait belongs to every active script context in the synchronous call chain: the outer
    // context's wall time includes waits performed by a nested script callback too
    static void RecordLockWait(timespan duration) noexcept;

    // The trusted creation boundary, and the only path that may capture an unpublished parentless entity with
    // no caller cover, so its C++ surface stays restricted to the two audited owners
    void EnsureFreshEntitySynced(nptr<ServerEntity> entity);
    // One all-or-nothing state-mutex transaction, retried until it lands; TSA cannot follow the
    // try-lock/roll-back batch, hence FO_TSA_NO_ANALYSIS
    void FO_TSA_NO_ANALYSIS EnsureEntitySyncedImpl(FO_LTA_ACCEPTS_DESTROYED ptr<ServerEntity> entity);
    // Takes a request that only adds already covered entities to the held set in place, without the release that
    // would hand a contended ancestor to the next queued job; false leaves the context untouched
    auto TryRetainCoveredRequest(const_span<ptr<ServerEntity>> requested) -> bool;

    // The wait of SyncEntities: holds nothing meanwhile, the covers of the outer contexts included. Whether it gets the
    // request or fails, the outer contexts end up with theirs
    void SyncEntitiesInTurn(const_span<refcount_ptr<ServerEntity>> requested);
    // These work on this context and on the outer ones. The covers stay listed while the locks are given away
    void GiveThreadCoverAway() noexcept;
    void RenewThreadCover() noexcept;
    // False with nothing held when other threads have changed the links again; an aborted wait throws with nothing held
    auto TryTakeThreadCover() -> bool;
    // Ends only when the locks are back, and tells whether no wait was aborted on the way
    auto TakeThreadCoverBack() noexcept -> bool;

    void VerifyNoNestedContext() const;
    void MarkAncestors(ptr<ServerEntity> entity) noexcept;
    void ReleaseLocks() noexcept;
    void ReleaseSingletonLocks() noexcept;

    SyncCover _cover {};
    // Locks acquired via LockSingleton; they survive SyncEntities replacement. Each entry is one outstanding
    // LockSingleton call, so recursion tracking matches paired Unlock calls
    small_vector<ptr<EntityLock>, 2> _singletonLocks {};
    // Saved on Activate, restored on Deactivate. Lets contexts stack per-thread so that an
    // event-callback's nested context can pop back to the dispatcher's primary context cleanly
    nptr<SyncContext> _previousContext {};
    timespan _lockWaitDuration {};
};

class ScopedSyncContext final
{
public:
    ScopedSyncContext() noexcept { _ctx.Activate(); }
    ~ScopedSyncContext() noexcept
    {
        _ctx.Release();
        _ctx.Deactivate();
    }

    ScopedSyncContext(const ScopedSyncContext&) = delete;
    ScopedSyncContext(ScopedSyncContext&&) = delete;
    auto operator=(const ScopedSyncContext&) -> ScopedSyncContext& = delete;
    auto operator=(ScopedSyncContext&&) -> ScopedSyncContext& = delete;

    [[nodiscard]] auto GetContext() noexcept -> SyncContext& { return _ctx; }

    void Sync(nptr<ServerEntity> entity) { _ctx.SyncEntity(entity); }
    void SyncHolder(ptr<ServerEntity> entity) { _ctx.SyncHolder(entity); }

private:
    SyncContext _ctx {};
};

// The context of a thread that locks the engine from outside: one call opens it and another one closes it, so it is a local
// of neither. A thread has one such scope at most
class ThreadSyncScope final
{
public:
    ThreadSyncScope() = delete;

    static auto IsOpen() noexcept -> bool;
    static void Open() noexcept;
    static void Close() noexcept;

private:
    static thread_local optional<SyncContext> _ctx;
};

// Retains the own lock of an already-covered entity without ever releasing the caller's cover or parking on a
// lock; the bounded retry absorbs in-flight acquire/release windows. Static content has no lock, so it is refused
void EnsureEntitySynced(FO_LTA_ACCEPTS_DESTROYED nptr<ServerEntity> entity);

// The same for every entity of a list whose elements scripts may take apart, such as the riders of a critter
template<typename Entities>
void EnsureEntitiesSynced(Entities& entities)
{
    for (auto& entity : entities) {
        EnsureEntitySynced(entity);
    }
}

FO_END_NAMESPACE
