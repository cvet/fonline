// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ServerEntity.h"

#include "Server.h"

FO_BEGIN_NAMESPACE

ServerEntity::ServerEntity(ptr<ServerEngine> engine, ident_t id, ptr<const PropertyRegistrar> registrar, nptr<const Properties> props, nptr<const Properties> base_props) noexcept :
    Entity(registrar, props, engine->Settings->Server.ServerPropertiesPackData ? base_props : nullptr),
    _engine {engine},
    _id {id}
{
    // The engine is borrowed, not owned: it owns the property registrars, protos, hashes and managers this
    // entity reads, so no entity may outlive it. This count is what proves that in ~ServerEngine
    _engine->_liveEntityCount.fetch_add(1, std::memory_order_relaxed);
}

ServerEntity::~ServerEntity()
{
    // An entity leaves its holder before it is marked as destroyed, and that breaks the cycle of references;
    // a link that is still here is released all the same
    nptr<ServerEntity> parent {};

    {
        scoped_lock locker {_parentLinkLocker};

        parent = nptr<ServerEntity> {_parent.exchange(nullptr, std::memory_order_acq_rel)};
    }

    if (parent) {
        parent->_heldEntities.fetch_sub(1, std::memory_order_acq_rel);
        parent->Release();
    }

    _engine->_liveEntityCount.fetch_sub(1, std::memory_order_acq_rel);
}

void ServerEntity::SetInitCalled() noexcept
{
    _initCalled = true;
}

void ServerEntity::SetEntityLock(nptr<EntityLock> lock) noexcept
{
    nptr<ServerEntity> owner {lock ? lock->GetOwner() : nullptr};

    _entityLock = lock;
    _entityLockOwner = owner != this ? owner.try_hold_ref() : nullptr;
}

auto ServerEntity::GetId() const noexcept -> ident_t
{
    return _id.load(std::memory_order_relaxed);
}

auto ServerEntity::GetEngine() const noexcept -> ptr<const ServerEngine>
{
    return _engine;
}

auto ServerEntity::GetEngine() noexcept -> ptr<ServerEngine>
{
    return _engine;
}

auto ServerEntity::IsInitCalled() const noexcept -> bool
{
    return _initCalled;
}

auto ServerEntity::IsPersistent() const noexcept -> bool
{
    return _isPersistent;
}

auto ServerEntity::GetEntityLock() const noexcept -> nptr<EntityLock>
{
    return _entityLock;
}

auto ServerEntity::GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity>
{
    return nullptr;
}

auto ServerEntity::GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity>
{
    return nullptr;
}

void ServerEntity::SetId(ident_t id) noexcept
{
    // A login gives a listed player its id while other threads may read the old one
    _id.store(id, std::memory_order_relaxed);
}

void ServerEntity::SetPersistent(bool persistent) noexcept
{
    _isPersistent = persistent;
}

auto ServerEntity::IsExplicitlyPersistent() const noexcept -> bool
{
    auto& props {const_cast<Properties&>(*GetProperties())};
    return EntityProperties(props).GetExplicitlyPersistent();
}

void ServerEntity::SetExplicitlyPersistent(bool explicitly_persistent)
{
    EntityProperties(*GetPropertiesForEdit()).SetExplicitlyPersistent(explicitly_persistent);
}

void ServerEntity::ReleaseTimeEvents() noexcept
{
    _engine->TimeEventMngr.CancelAllForEntity(this);
}

// Whoever gets an entity from its holder, from what it holds or from its widen partner takes it for a living one
void ServerEntity::VerifyDetached() const noexcept
{
    FO_STRONG_ASSERT(!_parent.load(std::memory_order_acquire), "Destroyed entity still has a holder", GetName(), GetId());
    FO_STRONG_ASSERT(_heldEntities.load(std::memory_order_acquire) == 0, "Destroyed entity still holds others", GetName(), GetId(), _heldEntities.load(std::memory_order_acquire));
    FO_STRONG_ASSERT(!GetSyncWidenEntity(), "Destroyed entity is still linked to its widen partner", GetName(), GetId());
}

void ServerEntity::ValidateAccess() const
{
    if (!IsEntityAccessValid(this)) {
        throw ScriptException("Entity access without sync", GetName());
    }
}

void ServerEntity::RetainAccess()
{
    // Before registration there is no lock, and only the creating thread knows the entity
    if (_entityLock) {
        EnsureEntitySynced(this);
    }
}

auto ServerEntity::GetParent() -> refcount_nptr<ServerEntity>
{
    return GetParentRaw();
}

auto ServerEntity::GetParent() const -> refcount_nptr<const ServerEntity>
{
    return GetParentRaw();
}

auto ServerEntity::GetParentRaw() const noexcept -> refcount_nptr<ServerEntity>
{
    // Load and pin under one hold: SetParent replaces the pointer under the same lock and only then drops the
    // link's ref, so a parent reachable here still carries that ref and TryAddRef cannot resurrect a dead object
    scoped_lock locker {_parentLinkLocker};

    return nptr<ServerEntity>(_parent.load(std::memory_order_acquire)).try_hold_ref();
}

void ServerEntity::SetParent(nptr<ServerEntity> parent)
{
    if (_parent.load(std::memory_order_relaxed) != nullptr) {
        // The lists of the old holder still name an entity that nobody has taken out of them
        FO_VERIFY_AND_THROW(!parent, "Entity gets a new holder before it has left the old one", GetName(), GetId());

        auto ctx {SyncContext::GetCurrentOnThisThread()};
        auto lock {GetEntityLock()};
        // Reparenting needs the entity's own lock directly, because ancestor coverage is a read-path right only;
        // the exemptions are single-threaded logic, which takes no locks at all, and a thread with no sync context
        FO_VERIFY_AND_CONTINUE(IsSingleThreadedLogic(this) || !ctx || (lock && lock->IsLockedByCurrentThread()), "Reparent of a live entity without holding its own lock", GetName(), GetId());
    }

    if (parent) {
        // Every walk over the holders ends only because nobody gets into a chain that leads back to it
        for (auto holder {parent.try_hold_ref()}; holder; holder = holder->GetParentRaw()) {
            FO_VERIFY_AND_THROW(holder != this, "Entity gets a holder that it holds itself", GetName(), GetId(), parent->GetId());
        }

        parent->AddRef();
        parent->_heldEntities.fetch_add(1, std::memory_order_relaxed);
    }

    // The replacement is published under the link lock and the old ref dropped after it, so no reader can be
    // holding the old pointer without having already pinned it
    nptr<ServerEntity> old {};

    {
        scoped_lock locker {_parentLinkLocker};

        old = nptr<ServerEntity> {_parent.exchange(parent.get(), std::memory_order_acq_rel)};
    }

    if (old) {
        old->_heldEntities.fetch_sub(1, std::memory_order_acq_rel);
        old->Release();
    }

    if (parent) {
        SyncContext::MarkNewAncestorsInCurrentChain(this);
    }
}

auto ServerEntity::FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult
{
    if (callbacks.empty()) {
        return EventResult::ContinueChain;
    }

    // Engine-wide invariant: a primary SyncContext is always active when an event fires
    FO_STRONG_ASSERT(SyncContext::GetCurrentOnThisThread(), "Server entity event fired without active sync context");

    return Entity::FireEvent(callbacks, call);
}

auto CustomEntity::GetName() const noexcept -> string_view
{
    return _propsRef->GetRegistrar()->GetTypeName();
}

auto CustomEntityWithProto::GetName() const noexcept -> string_view
{
    return _proto->GetName();
}

FO_END_NAMESPACE
