// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "Properties.h"
#include "ScriptSystem.h"
#include "TextPack.h"
#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

///@ ExportEntity Game ServerEngine ClientEngine Global // Global singleton script receiver for the current server, client, or Mapper engine; it exposes engine services, events, and game properties rather than a persistent world object.
///@ ExportEntity Player Player PlayerView HasTimeEvents // Player account and connection-session entity, distinct from the Critter it may control; clients receive its replicated PlayerView.
///@ ExportEntity Location Location LocationView HasProtos HasTimeEvents // Prototype-backed world-location entity that owns instantiated maps on the server and is represented by LocationView on clients.
///@ ExportEntity Map Map MapView HasProtos HasTimeEvents // Prototype-backed instantiated map entity containing runtime critters and items; clients operate on its replicated MapView.
///@ ExportEntity Critter Critter CritterView HasProtos HasTimeEvents // Prototype-backed character entity used for player bodies and NPCs, with inventory, movement, and map or off-map group state.
///@ ExportEntity Item Item ItemView HasProtos HasStatics HasAbstract HasTimeEvents // Prototype-backed item entity that can belong to a map, critter inventory, container, or custom holder and also exposes static and abstract variants.

// The engine writes in the middle of its work, which a failed reaction to the value must not break off
#define FO_ENTITY_PROPERTY(prop_type, prop) \
    inline auto GetProperty##prop() const noexcept -> ptr<const Property> \
    { \
        return _propsRef->GetRegistrar()->GetPropertyByIndexUnsafe(prop##_RegIndex); \
    } \
    inline auto Get##prop() const noexcept \
    { \
        return _propsRef->GetValueFast<prop_type>(GetProperty##prop()); \
    } \
    inline void Set##prop(const prop_type& value) \
    { \
        WorldChangeBan change_ban {}; \
        _propsRef->SetValue(GetProperty##prop(), value, true); \
    } \
    inline bool IsNonEmpty##prop() const noexcept \
    { \
        return _propsRef->GetRawDataSize(GetProperty##prop()) != 0; \
    } \
    static const uint16_t prop##_RegIndex

#define FO_ENTITY_EVENT(event_name, ...) \
    EntityEventWrapper<fixed_string(#event_name) __VA_OPT__(, ) __VA_ARGS__> event_name \
    { \
        ptr<Entity> \
        { \
            this \
        } \
    }

class FO_LTA_ENTITY_STORAGE EntityProperties
{
public:
    explicit EntityProperties(Properties& props) noexcept :
        _propsRef {&props}
    {
    }
    EntityProperties(const EntityProperties&) = delete;
    EntityProperties(EntityProperties&&) noexcept = delete;
    auto operator=(const EntityProperties&) = delete;
    auto operator=(EntityProperties&&) noexcept = delete;

    // For a custom entity, stores the persistent identifier of its owning holder; zero when the holder has no persistent identifier
    ///@ ExportProperty Common Persistent
    FO_ENTITY_PROPERTY(ident_t, CustomHolderId);
    // For a custom entity, names the holder entry through which it is attached
    ///@ ExportProperty Common Persistent
    FO_ENTITY_PROPERTY(hstring, CustomHolderEntry);
    // Marks an entity as independently persistent rather than persistent only through containment by another entity
    ///@ ExportProperty Common Persistent
    FO_ENTITY_PROPERTY(bool, ExplicitlyPersistent);

protected:
    FO_LTA_ANY_THREAD ptr<Properties> _propsRef;
};

class TimeEventContext;
struct TimeEventExecution;

enum class EntityHolderEntrySync : uint8_t
{
    NoSync,
    OwnerSync,
    PublicSync,
};

struct EntityEventDesc
{
    string Name {};
    vector<ArgDesc> Args {};
    bool Exported {};
};

struct EntityTypeDesc
{
    struct HolderEntryDesc
    {
        hstring TargetType {};
        EntityHolderEntrySync Sync {};
        bool Persistent {};
    };

    bool Exported {};
    bool IsGlobal {};
    bool HasProtos {};
    bool HasStatics {};
    bool HasAbstract {};
    unique_ptr<PropertyRegistrar> PropRegistrar;
    unordered_map<hstring, HolderEntryDesc> HolderEntries {};
    vector<MethodDesc> Methods {};
    vector<EntityEventDesc> Events {};
};

class FO_LTA_ENTITY_STORAGE Entity
{
    friend class EntityEvent;

public:
    using InnerEntityMap = map<hstring, vector<refcount_ptr<Entity>>>;

    // Controls whether an entity event callback allows lower-priority callbacks to run
    ///@ ExportEnum
    enum class EventResult : int32_t
    {
        ContinueChain, // Continues dispatching callbacks with lower priority
        StopChain, // Stops the current event callback chain immediately
    };

    using EventCallback = copyable_function<EventResult(FuncCallData&)>;

    // Relative ordering assigned to callbacks subscribed to the same entity event
    ///@ ExportEnum
    enum class EventPriority : int32_t
    {
        Lowest = 0, // Runs after callbacks with higher numeric priority; only one callback may occupy the lowest band
        Low = 1000000, // Runs after normal-priority callbacks and before the lowest callback
        Normal = 2000000, // Default callback priority between the low and high bands
        High = 3000000, // Runs after the highest callback and before normal-priority callbacks
        Highest = 4000000, // Runs before callbacks with lower numeric priority; only one callback may occupy the highest band
    };

    struct EventCallbackData
    {
        EventCallback Callback {};
        uintptr_t SubscriptionPtr {};
        // Tokens are local to the issuing backend instance. Zero identifies engine observers
        uintptr_t SubscriptionOwner {};
        EventPriority Priority {EventPriority::Normal};
        bool HasExplicitResult {};
    };

    struct TimeEventData
    {
        using FuncType = variant<ScriptFunc<void>, ScriptFunc<void, any_t>, ScriptFunc<void, vector<any_t>>, // All possible variants for time events
            ScriptFunc<void, ptr<TimeEventContext>>, ScriptFunc<void, ptr<ScriptSelfEntity>>, ScriptFunc<void, ptr<ScriptSelfEntity>, any_t>, ScriptFunc<void, ptr<ScriptSelfEntity>, vector<any_t>>, ScriptFunc<void, ptr<ScriptSelfEntity>, ptr<TimeEventContext>>>;

        uint32_t Id {};
        FuncType Func {};
        ScriptFuncName FuncName {};
        nanotime FireTime {};
        timespan RepeatDuration {};
        vector<any_t> Data {};
        shared_ptr<TimeEventExecution> Execution {};
    };

    using TimeEventList = vector<shared_ptr<TimeEventData>>;

    Entity() = delete;
    Entity(const Entity&) = delete;
    Entity(Entity&&) noexcept = delete;
    auto operator=(const Entity&) = delete;
    auto operator=(Entity&&) noexcept = delete;

    [[nodiscard]] virtual auto GetName() const noexcept -> string_view = 0;
    [[nodiscard]] virtual auto GetId() const noexcept -> ident_t { return {}; }
    [[nodiscard]] virtual auto IsGlobal() const noexcept -> bool { return false; }
    [[nodiscard]] auto GetTypeName() const noexcept -> hstring { return _props.GetRegistrar()->GetTypeName(); }
    [[nodiscard]] auto GetTypeNamePlural() const noexcept -> hstring { return _props.GetRegistrar()->GetTypeNamePlural(); }
    [[nodiscard]] auto GetProperties() const noexcept -> ptr<const Properties> { return &_props; }
    [[nodiscard]] auto GetPropertiesForEdit() noexcept -> ptr<Properties> { return &_props; }
    [[nodiscard]] FO_LTA_TRUSTED(LifeGoesForward, "65da1d46") auto IsDestroying() const noexcept -> bool { return _lifecycleState.load(std::memory_order_acquire) != LifecycleState::Alive; }
    [[nodiscard]] FO_LTA_TRUSTED(LifeGoesForward, "69ba0007") auto IsDestroyed() const noexcept -> bool { return _lifecycleState.load(std::memory_order_acquire) == LifecycleState::Destroyed; }
    [[nodiscard]] auto GetValueAsInt(ptr<const Property> prop) const -> int32_t;
    [[nodiscard]] auto GetValueAsInt(int32_t prop_index) const -> int32_t;
    [[nodiscard]] auto GetValueAsAny(ptr<const Property> prop) const -> any_t;
    [[nodiscard]] auto GetValueAsAny(int32_t prop_index) const -> any_t;
    [[nodiscard]] auto HasInnerEntities() const noexcept -> bool { return _innerEntities && !_innerEntities->empty(); }
    [[nodiscard]] auto GetInnerEntitiesCount() const noexcept -> size_t;
    [[nodiscard]] auto GetInnerEntities() const noexcept -> nptr<const InnerEntityMap> { return _innerEntities ? make_nptr(&*_innerEntities) : nullptr; }
    [[nodiscard]] auto GetInnerEntities() noexcept -> nptr<InnerEntityMap> { return _innerEntities ? make_nptr(&*_innerEntities) : nullptr; }
    [[nodiscard]] auto GetInnerEntities(hstring entry) const noexcept -> nptr<const vector<refcount_ptr<Entity>>>;
    [[nodiscard]] auto GetInnerEntities(hstring entry) noexcept -> nptr<vector<refcount_ptr<Entity>>>;
    [[nodiscard]] auto HasEventCallbacks(string_view event_name) const noexcept -> bool;
    [[nodiscard]] auto GetEventSubscriptions(string_view event_name, uintptr_t subscription_owner) const -> small_vector<uintptr_t, 4>;
    [[nodiscard]] auto GetRefCount() const noexcept -> int32_t { return _refCounter.load(); }
#if FO_MANAGED_SCRIPTING
    [[nodiscard]] auto GetScriptRefCount() const noexcept -> int32_t { return _scriptRefCounter.load(std::memory_order_acquire); }
#endif

    auto StoreData(bool with_protected) const -> Properties::StoredData;
    void RestoreData(const vector<vector<uint8_t>>& props_data);
    FO_LTA_RUNS_SCRIPTS void SetValueFromData(ptr<const Property> prop, PropertyRawData& prop_data, bool report_callback_errors = false);
    FO_LTA_RUNS_SCRIPTS void SetValueAsInt(ptr<const Property> prop, int32_t value);
    FO_LTA_RUNS_SCRIPTS void SetValueAsInt(int32_t prop_index, int32_t value);
    FO_LTA_RUNS_SCRIPTS void SetValueAsAny(ptr<const Property> prop, const any_t& value);
    FO_LTA_RUNS_SCRIPTS void SetValueAsAny(int32_t prop_index, const any_t& value);
    void SubscribeEvent(string_view event_name, EventCallbackData&& callback);
    void UnsubscribeEvent(string_view event_name, uintptr_t subscription_ptr, uintptr_t subscription_owner = 0) noexcept;
    void UnsubscribeAllEvent(string_view event_name, optional<uintptr_t> subscription_owner = std::nullopt) noexcept;
    void UnsubscribeAllEvents() noexcept;
    FO_LTA_RUNS_SCRIPTS auto FireEvent(string_view event_name, FuncCallData& call) noexcept -> EventResult;
    FO_LTA_BEFORE_DESTRUCTION void AddInnerEntity(hstring entry, ptr<Entity> entity);
    void RemoveInnerEntity(hstring entry, ptr<Entity> entity);
    void ClearInnerEntities();

    void AddRef() const noexcept;
    auto TryAddRef() const noexcept -> bool;
    void Release() const noexcept;

#if FO_MANAGED_SCRIPTING
    // How many managed wrappers hold the entity; the managed backend keeps one native reference for all of them
    auto TryAddHeldScriptRef() const noexcept -> bool;
    auto TryReleaseSharedScriptRef() const noexcept -> bool;
    auto AddScriptRef() const noexcept -> bool;
    auto ReleaseScriptRef() const noexcept -> bool;
    auto TakeScriptRefs() const noexcept -> int32_t;
#endif

    virtual void ValidateAccess() const { }
    // Keeps the entity covered until the current lock scope ends, whichever holder a script moves it to
    virtual void RetainAccess() { }
    virtual void LockForPropertyAccess() { }
    virtual void UnlockForPropertyAccess() noexcept { }
    // FO_LTA_KEEP: A class that overrides only the exclusive pair stays locked for readers too
    virtual void LockForPropertyAccessShared() { LockForPropertyAccess(); }
    virtual void UnlockForPropertyAccessShared() noexcept { UnlockForPropertyAccess(); }

    void MarkAsDestroying() noexcept;
    void MarkAsDestroyed() noexcept;

protected:
    class EventCallbackList;

    Entity(ptr<const PropertyRegistrar> registrar, nptr<const Properties> init_props, nptr<const Properties> base_props) noexcept;
    virtual ~Entity();

    auto GetInitRef() noexcept -> ptr<Properties> { return &_props; }
    auto IsUnloading() const noexcept -> bool { return _lifecycleState.load(std::memory_order_acquire) == LifecycleState::Unloading; }
    void MarkAsUnloading() noexcept;
    // The time events of an entity are kept by the manager of its engine
    virtual void ReleaseTimeEvents() noexcept { }
    // Stops the process when somebody can still reach the ending entity through a holder, a held entity or a link
    virtual void VerifyDetached() const noexcept { }

protected:
    FO_LTA_RUNS_SCRIPTS virtual auto FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult;

private:
    // An entity only moves forward here and reports IsDestroying from the first step after Alive
    enum class LifecycleState : uint8_t
    {
        Alive,
        Unloading,
        Destroying,
        Destroyed,
    };

    class EventTable;

    // A list found once stays in place until the entity is gone
    auto FindEventCallbacks(string_view event_name) const noexcept -> nptr<EventCallbackList>;
    auto EnsureEventCallbacks(string_view event_name) -> ptr<EventCallbackList>;

    Properties _props;
    std::atomic<EventTable*> _eventTable {}; // Created by the first subscription
    FO_LTA_PROVIDES_COVER optional<InnerEntityMap> _innerEntities {};
    std::atomic<LifecycleState> _lifecycleState {};
    mutable std::atomic_int _refCounter {1};
#if FO_MANAGED_SCRIPTING
    mutable std::atomic_int _scriptRefCounter {};
#endif
};

class FO_LTA_ENTITY_STORAGE EntityEvent
{
public:
    EntityEvent() = delete;
    EntityEvent(const EntityEvent&) = delete;
    EntityEvent(EntityEvent&&) noexcept = delete;
    auto operator=(const EntityEvent&) = delete;
    auto operator=(EntityEvent&&) noexcept = delete;

    void Subscribe(Entity::EventCallbackData&& callback);
    void Unsubscribe(uintptr_t subscription_ptr) noexcept;
    void UnsubscribeAll() noexcept;

protected:
    EntityEvent(ptr<Entity> entity, string_view callback_name) noexcept;
    FO_LTA_RUNS_SCRIPTS auto FireEvent(FuncCallData& call) noexcept -> Entity::EventResult;
    auto CheckCallbacks() -> bool;

    FO_LTA_ANY_THREAD FO_LTA_PROVIDES_COVER ptr<Entity> _entity;
    const string_view _callbackName;
    std::atomic<Entity::EventCallbackList*> _callbacks {};
};

template<fixed_string Name, typename... Args>
class EntityEventWrapper final : public EntityEvent
{
public:
    explicit EntityEventWrapper(ptr<Entity> entity) noexcept :
        EntityEvent(entity, Name.c_str())
    {
    }
    EntityEventWrapper(const EntityEventWrapper&) = delete;
    EntityEventWrapper(EntityEventWrapper&&) noexcept = delete;
    auto operator=(const EntityEventWrapper&) = delete;
    auto operator=(EntityEventWrapper&&) noexcept = delete;

    FO_LTA_RUNS_SCRIPTS auto Fire(FO_LTA_ACCEPTS_DESTROYED Args... args) noexcept -> Entity::EventResult
    {
        // Many events fire every frame or tick with nobody subscribed, so only a fire that reaches callbacks opens the zone
        if (!CheckCallbacks()) {
            return Entity::EventResult::ContinueChain;
        }

        return FireSubscribed(std::forward<Args>(args)...);
    }

private:
    FO_LTA_RUNS_SCRIPTS auto FireSubscribed(FO_LTA_ACCEPTS_DESTROYED Args... args) noexcept -> Entity::EventResult
    {
        FO_TRACE_ZONE_NAMED(Script, Name.c_str());

        if (_entity->IsGlobal()) {
            [[maybe_unused]] array<NativeDataProvider::StorageEntryType, sizeof...(Args)> temp_storage {};
            [[maybe_unused]] size_t storage_index {0};
            array<ptr<void>, sizeof...(Args)> args_data {([&] { return NativeDataProvider::NormalizeArg(args, temp_storage[storage_index++]); }())...};

            auto accessor {make_ptr(&NativeDataProvider::NATIVE_DATA_ACCESSOR)};
            FuncCallData call {.Accessor = accessor};
            call.ArgsData = args_data;
            return FireEvent(call);
        }
        else {
            [[maybe_unused]] array<NativeDataProvider::StorageEntryType, sizeof...(Args) + 1> temp_storage {};
            [[maybe_unused]] size_t storage_index {0};
            nptr<Entity> first_arg {_entity};
            array<ptr<void>, sizeof...(Args) + 1> args_data {make_ptr(first_arg.get_pp()).void_cast(), ([&] { return NativeDataProvider::NormalizeArg(args, temp_storage[storage_index++]); }())...};

            auto accessor {make_ptr(&NativeDataProvider::NATIVE_DATA_ACCESSOR)};
            FuncCallData call {.Accessor = accessor};
            call.ArgsData = args_data;
            return FireEvent(call);
        }
    }
};

class EntityManagerApi
{
public:
    virtual auto CreateCustomInnerEntity(ptr<Entity> holder, hstring entry, hstring pid) -> nptr<Entity> = 0;
    virtual auto GetCustomEntity(hstring type_name, ident_t id) -> refcount_nptr<Entity> = 0;
    FO_LTA_RUNS_SCRIPTS virtual void DestroyEntity(ptr<Entity> entity) = 0;
    virtual ~EntityManagerApi() = default;
};

// Refuses an entity that this thread has not locked or that is destroyed; no entity at all is fine
FO_LTA_TRUSTED(AccessAndLifeAreChecked, "71446776") inline void ValidateEntityAccess(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity)
{
    if (entity) {
        // Missing cover comes first: under a held lock nobody else could have destroyed the entity
        entity->ValidateAccess();

        if (entity->IsDestroyed()) {
            throw ScriptException("Entity is already destroyed", entity->GetTypeName(), entity->GetId());
        }
    }
}

// A script language counts its references itself, so its backend hands each of them over together with the returned pointer
template<typename T>
[[nodiscard]] FO_LTA_TRUSTED(HandedReferencesComeBack, "5cbdc7e2") auto HandOverEntityRef(FO_LTA_ACCEPTS_DESTROYED refcount_ptr<T> entity) noexcept -> ptr<T>
{
    return entity.release_ownership();
}

template<typename T>
[[nodiscard]] FO_LTA_TRUSTED(HandedReferencesComeBack, "94cccd6c") auto HandOverEntityRef(FO_LTA_ACCEPTS_DESTROYED refcount_nptr<T> entity) noexcept -> nptr<T>
{
    return entity.release_ownership();
}

// The reference comes back once, when the language lets the entity go or passes it on
template<typename T>
[[nodiscard]] FO_LTA_TRUSTED(HandedReferencesComeBack, "eeddec6b") auto TakeOverEntityRef(FO_LTA_ACCEPTS_DESTROYED nptr<T> entity) noexcept -> refcount_nptr<T>
{
    return refcount_nptr<T>::from_adopted_ref(entity.get());
}

FO_END_NAMESPACE
