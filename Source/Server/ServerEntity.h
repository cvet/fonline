// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Entity.h"
#include "EntityProtos.h"

FO_BEGIN_NAMESPACE

class EntityLock;
class ServerEngine;

class ServerEntity : public Entity
{
    friend class EntityManager;

public:
    ServerEntity() = delete;
    ServerEntity(const ServerEntity&) = delete;
    ServerEntity(ServerEntity&&) noexcept = delete;
    auto operator=(const ServerEntity&) = delete;
    auto operator=(ServerEntity&&) noexcept = delete;
    ~ServerEntity() override;

    [[nodiscard]] auto GetId() const noexcept -> ident_t override;
    [[nodiscard]] auto GetEngine() const noexcept -> ptr<const ServerEngine>;
    [[nodiscard]] auto GetEngine() noexcept -> ptr<ServerEngine>;
    [[nodiscard]] auto IsInitCalled() const noexcept -> bool;
    [[nodiscard]] FO_LTA_ACCEPTS_DESTROYED auto IsPersistent() const noexcept -> bool;
    [[nodiscard]] auto IsExplicitlyPersistent() const noexcept -> bool;
    [[nodiscard]] auto GetEntityLock() const noexcept -> nptr<EntityLock>;
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetParent() -> refcount_nptr<ServerEntity>;
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetParent() const -> refcount_nptr<const ServerEntity>;

    template<typename T>
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetParent() -> refcount_nptr<T>
    {
        return GetParentRaw().dyn_cast<T>();
    }

    template<typename T>
    [[nodiscard]] FO_LTA_HOLDER_COVER auto GetParent() const -> refcount_nptr<const T>
    {
        return GetParentRaw().dyn_cast<const T>();
    }

    // Unloading is the teardown step that keeps the database record: IsDestroying already holds, but property changes
    // are still saved until MarkAsDestroying
    using Entity::IsUnloading;
    using Entity::MarkAsUnloading;

    // Unchecked parent accessor — for the lock machinery only
    [[nodiscard]] FO_LTA_HOLDER_COVER refcount_nptr<ServerEntity> GetParentRaw() const noexcept FO_TSA_EXCLUDES(_parentLinkLocker);

    // Return an owning handle to the entity that should be auto-widened into the SyncContext alongside this
    // one, outside of the parent-chain. Owning, because the caller reads the link before covering its target
    [[nodiscard]] virtual auto GetSyncWidenEntity() noexcept -> refcount_nptr<ServerEntity>;
    [[nodiscard]] virtual auto GetSyncWidenEntity() const noexcept -> refcount_nptr<const ServerEntity>;

    void ValidateAccess() const override;
    void RetainAccess() override;

    void SetInitCalled() noexcept;
    // A shared lock is a part of another entity, which this one then keeps in memory
    void SetEntityLock(nptr<EntityLock> lock) noexcept;
    // A new holder is refused until the entity has left the old one, and for good when the entity holds it
    void SetParent(nptr<ServerEntity> parent) FO_TSA_EXCLUDES(_parentLinkLocker);

protected:
    ServerEntity(ptr<ServerEngine> engine, ident_t id, ptr<const PropertyRegistrar> registrar, nptr<const Properties> props, nptr<const Properties> base_props) noexcept;

    auto FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult override;
    void ReleaseTimeEvents() noexcept override;
    void VerifyDetached() const noexcept override;

    FO_LTA_ANY_THREAD ptr<ServerEngine> _engine;

private:
    void SetId(ident_t id) noexcept; // Invoked by EntityManager
    void SetPersistent(bool persistent) noexcept; // Invoked by EntityManager
    FO_LTA_BEFORE_DESTRUCTION void SetExplicitlyPersistent(bool explicitly_persistent); // Invoked by EntityManager

    std::atomic<ident_t> _id;
    bool _initCalled {};
    bool _isPersistent {};
    FO_LTA_ANY_THREAD mutable nptr<EntityLock> _entityLock {};
    FO_LTA_ANY_THREAD refcount_nptr<ServerEntity> _entityLockOwner {}; // The entity that a shared lock belongs to
    mutable atomic_mutex _parentLinkLocker {};
    FO_LTA_HOLDER_COVER std::atomic<ServerEntity*> _parent {};
    std::atomic_int32_t _heldEntities {}; // How many entities have this one as their parent
};

class CustomEntity : public ServerEntity, public EntityProperties
{
public:
    CustomEntity(ptr<ServerEngine> engine, ident_t id, ptr<const PropertyRegistrar> registrar, nptr<const Properties> props, nptr<const Properties> base_props = nullptr) noexcept :
        ServerEntity(engine, id, registrar, props, base_props),
        EntityProperties(*GetInitRef())
    {
    }

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
};

class CustomEntityWithProto : public CustomEntity, public EntityWithProto
{
public:
    CustomEntityWithProto(ptr<ServerEngine> engine, ident_t id, ptr<const PropertyRegistrar> registrar, ptr<const ProtoEntity> proto) noexcept :
        CustomEntity(engine, id, registrar, proto->GetProperties(), proto->GetProperties()),
        EntityWithProto(proto)
    {
    }

    [[nodiscard]] auto GetName() const noexcept -> string_view override;
};

FO_END_NAMESPACE
