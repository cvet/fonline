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

// The native reference is taken first, so a concurrent release of another wrapper never drops the entity under it
void ManagedEntityReferences::Acquire(ptr<const Entity> entity) noexcept
{
    entity->AddRef();

    if (entity->TryAddHeldScriptRef()) {
        return;
    }

    Shard& shard {GetShard(entity)};
    scoped_lock lock {shard.Locker};

    FO_STRONG_ASSERT(!IsDrained(), "Entity reference acquired after the backend returned its references", entity->GetName());

    if (entity->AddScriptRef()) {
        shard.Entities.emplace(entity);
    }
}

// The final native release can destroy the entity, so it runs after the set is updated and outside the lock
void ManagedEntityReferences::Release(ptr<const Entity> entity) noexcept
{
    if (!entity->TryReleaseSharedScriptRef()) {
        Shard& shard {GetShard(entity)};
        scoped_lock lock {shard.Locker};

        FO_STRONG_ASSERT(!IsDrained(), "Entity reference released after the backend returned its references", entity->GetName());

        if (entity->ReleaseScriptRef()) {
            shard.Entities.erase(entity);
        }
    }

    entity->Release();
}

// Requires that no wrapper acquires or releases any more; returns how many native references were given back
auto ManagedEntityReferences::Drain() noexcept -> int64_t
{
    _drained.store(true, std::memory_order_release);

    int64_t released {};

    for (auto& shard : _shards) {
        unordered_set<ptr<const Entity>> entities {};

        {
            scoped_lock lock {shard.Locker};

            entities.swap(shard.Entities);
        }

        for (auto entity : entities) {
            int32_t count {entity->TakeScriptRefs()};
            FO_STRONG_ASSERT(count > 0, "Held entity has no script references", entity->GetName());
            released += count;

            // The last release may destroy the entity, which is not touched afterwards
            for (int32_t i {0}; i < count; i++) {
                entity->Release();
            }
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
