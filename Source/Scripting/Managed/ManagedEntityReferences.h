// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "Entity.h"

FO_BEGIN_NAMESPACE

// Entities held by one backend's wrappers. An entity's script count tallies its wrappers and carries the hot path;
// the backend holds one native reference per such entity, taken with its first wrapper and returned with its last
class ManagedEntityReferences final
{
public:
    ManagedEntityReferences() = default;
    ManagedEntityReferences(const ManagedEntityReferences&) = delete;
    ManagedEntityReferences(ManagedEntityReferences&&) noexcept = delete;
    auto operator=(const ManagedEntityReferences&) = delete;
    auto operator=(ManagedEntityReferences&&) noexcept = delete;
    ~ManagedEntityReferences() = default;

    [[nodiscard]] auto GetHeldEntitiesCount() const -> int32_t;
    [[nodiscard]] auto IsDrained() const noexcept -> bool { return _drained.load(std::memory_order_acquire); }

    // A script may keep the wrapper of an entity longer than the entity lives
    void Acquire(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) noexcept;
    void Release(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) noexcept;
    auto Drain() noexcept -> int64_t;

private:
    static constexpr size_t SHARD_BITS {6};
    static constexpr size_t SHARD_COUNT {size_t {1} << SHARD_BITS};

    struct Shard
    {
        mutable mutex Locker {};
        unordered_set<refcount_ptr<const Entity>> Entities FO_TSA_GUARDED_BY(Locker) {};
    };

    auto GetShard(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) noexcept -> Shard&;

    array<Shard, SHARD_COUNT> _shards {};
    std::atomic_bool _drained {};
};

FO_END_NAMESPACE

#endif
