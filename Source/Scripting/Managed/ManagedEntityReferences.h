// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "Entity.h"

FO_BEGIN_NAMESPACE

// Native references held by one backend's entity wrappers. An entity's own script count carries the hot path;
// a shard of the held set changes only when an entity gains its first or loses its last wrapper reference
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

    void Acquire(ptr<const Entity> entity) noexcept;
    void Release(ptr<const Entity> entity) noexcept;
    auto Drain() noexcept -> int64_t;

private:
    static constexpr size_t SHARD_BITS {6};
    static constexpr size_t SHARD_COUNT {size_t {1} << SHARD_BITS};

    struct Shard
    {
        mutable mutex Locker {};
        unordered_set<ptr<const Entity>> Entities FO_TSA_GUARDED_BY(Locker) {};
    };

    auto GetShard(ptr<const Entity> entity) noexcept -> Shard&;

    array<Shard, SHARD_COUNT> _shards {};
    std::atomic_bool _drained {};
};

FO_END_NAMESPACE

#endif
