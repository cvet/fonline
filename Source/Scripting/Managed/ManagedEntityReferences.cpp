// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ManagedEntityReferences.h"

#if FO_MANAGED_SCRIPTING

FO_BEGIN_NAMESPACE

auto ManagedEntityReferences::GetHeldEntitiesCount() const -> int32_t
{
    size_t count {};

    for (const auto& shard : _shards) {
        scoped_lock lock {shard.Locker};

        count += shard.Entities.size();
    }

    return numeric_cast<int32_t>(count);
}

// A wrapper of an entity that already has wrappers only counts itself; the backend's native reference is already held
void ManagedEntityReferences::Acquire(ptr<const Entity> entity) noexcept
{
    if (entity->TryAddHeldScriptRef()) {
        return;
    }

    // Taken before the lock, so the entity stays alive whichever wrapper ends up recording it
    refcount_ptr<const Entity> reference {entity.hold_ref()};
    Shard& shard {GetShard(entity)};
    scoped_lock lock {shard.Locker};

    FO_STRONG_ASSERT(!IsDrained(), "Entity wrapper acquired after the backend returned its references", entity->GetName());

    // Another first wrapper may have recorded the entity meanwhile, and its reference is then the one the backend keeps
    if (entity->AddScriptRef()) {
        shard.Entities.emplace(std::move(reference));
    }
}

// The last wrapper returns the backend's reference
void ManagedEntityReferences::Release(ptr<const Entity> entity) noexcept
{
    if (entity->TryReleaseSharedScriptRef()) {
        return;
    }

    // Declared before the lock and so dropped after it, because the last reference destroys the entity
    refcount_ptr<const Entity> reference {entity.hold_ref()};
    Shard& shard {GetShard(entity)};
    scoped_lock lock {shard.Locker};

    FO_STRONG_ASSERT(!IsDrained(), "Entity wrapper released after the backend returned its references", entity->GetName());

    if (entity->ReleaseScriptRef()) {
        shard.Entities.erase(reference);
    }
}

// Requires that no wrapper acquires or releases any more; returns how many wrappers were still counted
auto ManagedEntityReferences::Drain() noexcept -> int64_t
{
    _drained.store(true, std::memory_order_release);

    int64_t released {};

    for (auto& shard : _shards) {
        // The backend's one reference per entity goes with this set, outside the lock
        unordered_set<refcount_ptr<const Entity>> entities {};

        {
            scoped_lock lock {shard.Locker};

            entities.swap(shard.Entities);
        }

        for (const auto& entity : entities) {
            int32_t count {entity->TakeScriptRefs()};
            FO_STRONG_ASSERT(count > 0, "Held entity has no script references", entity->GetName());
            released += count;
        }
    }

    return released;
}

// The top hash bits pick the shard, so the bucket bits each shard's set uses stay spread
auto ManagedEntityReferences::GetShard(ptr<const Entity> entity) noexcept -> Shard&
{
    size_t hash {hashing::hash<ptr<const Entity>> {}(entity)};
    size_t index {hash >> (sizeof(size_t) * 8 - SHARD_BITS)};

    return _shards[index];
}

FO_END_NAMESPACE

#endif
