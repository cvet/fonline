// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Entity.h"

FO_BEGIN_NAMESPACE

// The handlers of one event. No entity lock protects them, because scripts subscribe to the engine and leave uncovered
// entities at any time, so they have a lock of their own and a fire runs the handlers it found at its start
class Entity::EventCallbackList final
{
public:
    EventCallbackList() = default;
    EventCallbackList(const EventCallbackList&) = delete;
    EventCallbackList(EventCallbackList&&) noexcept = delete;
    auto operator=(const EventCallbackList&) = delete;
    auto operator=(EventCallbackList&&) noexcept = delete;
    ~EventCallbackList() = default;

    [[nodiscard]] auto IsEmpty() const noexcept -> bool { return _empty.load(std::memory_order_acquire); }
    [[nodiscard]] auto Capture() const noexcept -> shared_ptr<const vector<EventCallbackData>>;

    // Refuses a second handler in the highest and in the lowest band
    [[nodiscard]] auto TryAdd(EventCallbackData&& callback) -> bool;
    void Remove(uintptr_t subscription_ptr, uintptr_t subscription_owner) noexcept;
    void RemoveOwner(uintptr_t subscription_owner) noexcept;
    // Empties the list. What the handlers hold may subscribe again while it goes, so the caller lets go of them after its locks
    [[nodiscard]] auto Take() noexcept -> shared_ptr<const vector<EventCallbackData>>;

private:
    mutable atomic_mutex _locker {};
    shared_ptr<const vector<EventCallbackData>> _callbacks FO_TSA_GUARDED_BY(_locker) {};
    std::atomic_bool _empty {true};
};

class Entity::EventTable final
{
public:
    EventTable() = default;
    EventTable(const EventTable&) = delete;
    EventTable(EventTable&&) noexcept = delete;
    auto operator=(const EventTable&) = delete;
    auto operator=(EventTable&&) noexcept = delete;
    ~EventTable() = default;

    [[nodiscard]] auto Find(string_view event_name) noexcept -> nptr<EventCallbackList>;

    auto Ensure(string_view event_name) -> ptr<EventCallbackList>;
    void Clear() noexcept;

private:
    shared_mutex _locker {};
    map<string, EventCallbackList> _lists FO_TSA_GUARDED_BY(_locker) {};
};

auto Entity::EventCallbackList::Capture() const noexcept -> shared_ptr<const vector<EventCallbackData>>
{
    scoped_lock locker {_locker};

    return _callbacks;
}

auto Entity::EventCallbackList::TryAdd(EventCallbackData&& callback) -> bool
{
    // Handlers that nobody else keeps are released after the lock
    shared_ptr<const vector<EventCallbackData>> replaced {};
    scoped_lock locker {_locker};

    auto callbacks {_callbacks ? safe_alloc::make_shared<vector<EventCallbackData>>(*_callbacks) : safe_alloc::make_shared<vector<EventCallbackData>>()};

    if (callback.Priority >= EventPriority::Highest && std::ranges::any_of(*callbacks, [](const EventCallbackData& cb) { return cb.Priority >= EventPriority::Highest; })) {
        return false;
    }
    if (callback.Priority <= EventPriority::Lowest && std::ranges::any_of(*callbacks, [](const EventCallbackData& cb) { return cb.Priority <= EventPriority::Lowest; })) {
        return false;
    }

    callbacks->emplace_back(std::move(callback));

    // From highest to lowest
    std::ranges::stable_sort(*callbacks, [](const EventCallbackData& cb1, const EventCallbackData& cb2) { return cb1.Priority > cb2.Priority; });

    replaced = std::move(_callbacks);
    _callbacks = std::move(callbacks);
    _empty.store(false, std::memory_order_release);
    return true;
}

void Entity::EventCallbackList::Remove(uintptr_t subscription_ptr, uintptr_t subscription_owner) noexcept
{
    shared_ptr<const vector<EventCallbackData>> replaced {};
    scoped_lock locker {_locker};

    if (!_callbacks) {
        return;
    }

    auto callbacks {safe_alloc::make_shared<vector<EventCallbackData>>(*_callbacks)};
    auto it {std::ranges::find_if(*callbacks, [subscription_ptr, subscription_owner](const EventCallbackData& cb) { return cb.SubscriptionOwner == subscription_owner && cb.SubscriptionPtr == subscription_ptr; })};

    if (it == callbacks->end()) {
        return;
    }

    callbacks->erase(it);

    bool empty {callbacks->empty()};
    replaced = std::move(_callbacks);
    _callbacks = std::move(callbacks);
    _empty.store(empty, std::memory_order_release);
}

void Entity::EventCallbackList::RemoveOwner(uintptr_t subscription_owner) noexcept
{
    shared_ptr<const vector<EventCallbackData>> replaced {};
    scoped_lock locker {_locker};

    if (!_callbacks) {
        return;
    }

    auto callbacks {safe_alloc::make_shared<vector<EventCallbackData>>(*_callbacks)};

    if (std::erase_if(*callbacks, [subscription_owner](const EventCallbackData& cb) { return cb.SubscriptionOwner == subscription_owner; }) == 0) {
        return;
    }

    bool empty {callbacks->empty()};
    replaced = std::move(_callbacks);
    _callbacks = std::move(callbacks);
    _empty.store(empty, std::memory_order_release);
}

auto Entity::EventCallbackList::Take() noexcept -> shared_ptr<const vector<EventCallbackData>>
{
    scoped_lock locker {_locker};

    auto callbacks {std::move(_callbacks)};
    _callbacks.reset();
    _empty.store(true, std::memory_order_release);

    return callbacks;
}

auto Entity::EventTable::Find(string_view event_name) noexcept -> nptr<EventCallbackList>
{
    shared_lock locker {_locker};

    auto it {_lists.find(event_name)};
    return it != _lists.end() ? nptr<EventCallbackList> {&it->second} : nullptr;
}

auto Entity::EventTable::Ensure(string_view event_name) -> ptr<EventCallbackList>
{
    scoped_lock locker {_locker};

    if (auto it {_lists.find(event_name)}; it != _lists.end()) {
        return &it->second;
    }

    return &_lists.try_emplace(string {event_name}).first->second;
}

void Entity::EventTable::Clear() noexcept
{
    // Goes after the lock, because a subscription to another event of this table takes it
    vector<shared_ptr<const vector<EventCallbackData>>> released {};
    shared_lock locker {_locker};

    for (auto& callbacks : _lists | std::views::values) {
        released.emplace_back(callbacks.Take());
    }
}

Entity::Entity(ptr<const PropertyRegistrar> registrar, nptr<const Properties> init_props, nptr<const Properties> base_props) noexcept :
    _props {registrar, base_props}
{
    _props.SetEntity(this);

    if (init_props) {
        _props.CopyFrom(*init_props);
    }
}

FO_LTA_TRUSTED(CountKeepsMemory, "cd9da309") void Entity::AddRef() const noexcept
{
    auto old {_refCounter.fetch_add(1, std::memory_order_relaxed)};
    FO_STRONG_ASSERT(old > 0, "AddRef called for expired entity", old);
}

FO_LTA_TRUSTED(CountKeepsMemory, "1bf90163") void Entity::Release() const noexcept
{
    int32_t old {_refCounter.fetch_sub(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old > 0, "Release called for expired entity", old);

    if (old == 1) {
        delete this;
    }
}

FO_LTA_TRUSTED(CountKeepsMemory, "36236fa6") auto Entity::TryAddRef() const noexcept -> bool
{
    int32_t count {_refCounter.load(std::memory_order_relaxed)};

    while (count > 0) {
        if (_refCounter.compare_exchange_weak(count, count + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            return true;
        }
    }

    return false;
}

#if FO_MANAGED_SCRIPTING
// Increments only while another script reference keeps the count above zero, so no transition is crossed
FO_LTA_TRUSTED(ScriptHandlesKeepOne, "75d1f78a") auto Entity::TryAddHeldScriptRef() const noexcept -> bool
{
    int32_t count {_scriptRefCounter.load(std::memory_order_relaxed)};

    while (count > 0) {
        if (_scriptRefCounter.compare_exchange_weak(count, count + 1, std::memory_order_relaxed)) {
            return true;
        }
    }

    return false;
}

// Decrements only while it is not the last script reference, so no transition is crossed.
// The order is a release: whoever drops the last one frees the entity after everything that was done with it here
FO_LTA_TRUSTED(ScriptHandlesKeepOne, "bc5f7724") auto Entity::TryReleaseSharedScriptRef() const noexcept -> bool
{
    int32_t count {_scriptRefCounter.load(std::memory_order_relaxed)};

    while (count > 1) {
        if (_scriptRefCounter.compare_exchange_weak(count, count - 1, std::memory_order_release, std::memory_order_relaxed)) {
            return true;
        }
    }

    return false;
}

// Answers whether this was the first script reference
FO_LTA_TRUSTED(ScriptHandlesKeepOne, "b2211302") auto Entity::AddScriptRef() const noexcept -> bool
{
    int32_t old {_scriptRefCounter.fetch_add(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old >= 0, "Script reference count is negative", old);
    return old == 0;
}

// Answers whether this was the last script reference
FO_LTA_TRUSTED(ScriptHandlesKeepOne, "6282f847") auto Entity::ReleaseScriptRef() const noexcept -> bool
{
    int32_t old {_scriptRefCounter.fetch_sub(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old > 0, "Script reference released without being held", old);
    return old == 1;
}

FO_LTA_TRUSTED(ScriptHandlesKeepOne, "4cd4d674") auto Entity::TakeScriptRefs() const noexcept -> int32_t
{
    return _scriptRefCounter.exchange(0, std::memory_order_acq_rel);
}
#endif

auto Entity::HasEventCallbacks(string_view event_name) const noexcept -> bool
{
    auto callbacks {FindEventCallbacks(event_name)};
    return callbacks && !callbacks->IsEmpty();
}

auto Entity::GetEventSubscriptions(string_view event_name, uintptr_t subscription_owner) const -> small_vector<uintptr_t, 4>
{
    small_vector<uintptr_t, 4> subscriptions {};

    if (auto list {FindEventCallbacks(event_name)}) {
        if (auto callbacks {list->Capture()}) {
            for (const EventCallbackData& cb : *callbacks) {
                if (cb.SubscriptionOwner == subscription_owner) {
                    subscriptions.emplace_back(cb.SubscriptionPtr);
                }
            }
        }
    }

    return subscriptions;
}

auto Entity::FindEventCallbacks(string_view event_name) const noexcept -> nptr<EventCallbackList>
{
    nptr<EventTable> table {_eventTable.load(std::memory_order_acquire)};

    if (!table) {
        return nullptr;
    }

    return table->Find(event_name);
}

auto Entity::EnsureEventCallbacks(string_view event_name) -> ptr<EventCallbackList>
{
    if (nptr<EventTable> table {_eventTable.load(std::memory_order_acquire)}) {
        return table->Ensure(event_name);
    }

    auto created {safe_alloc::make_unique<EventTable>()};
    EventTable* stored {nullptr};

    // Threads that subscribe at once agree on the table of whichever comes first
    if (_eventTable.compare_exchange_strong(stored, created.get(), std::memory_order_acq_rel, std::memory_order_acquire)) {
        return created.release()->Ensure(event_name);
    }

    ptr<EventTable> table {stored};
    return table->Ensure(event_name);
}

void Entity::SubscribeEvent(string_view event_name, EventCallbackData&& callback)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    EventPriority priority {callback.Priority};

    if (!EnsureEventCallbacks(event_name)->TryAdd(std::move(callback))) {
        throw GenericException(priority >= EventPriority::Highest ? "Highest callback already added" : "Lowest callback already added", GetName(), event_name);
    }
}

void Entity::UnsubscribeEvent(string_view event_name, uintptr_t subscription_ptr, uintptr_t subscription_owner) noexcept
{
    if (auto callbacks {FindEventCallbacks(event_name)}) {
        callbacks->Remove(subscription_ptr, subscription_owner);
    }
}

void Entity::UnsubscribeAllEvent(string_view event_name, optional<uintptr_t> subscription_owner) noexcept
{
    if (auto callbacks {FindEventCallbacks(event_name)}) {
        if (subscription_owner.has_value()) {
            callbacks->RemoveOwner(subscription_owner.value());
        }
        else {
            auto released {callbacks->Take()};
            ignore_unused(released);
        }
    }
}

void Entity::UnsubscribeAllEvents() noexcept
{
    if (nptr<EventTable> table {_eventTable.load(std::memory_order_acquire)}) {
        table->Clear();
    }
}

auto Entity::FireEvent(string_view event_name, FuncCallData& call) noexcept -> EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!IsDestroyed(), EventResult::ContinueChain, "Destroyed entity tried to fire an event", GetName(), GetTypeName(), GetId(), event_name);

    if (auto list {FindEventCallbacks(event_name)}) {
        if (auto callbacks {list->Capture()}) {
            return FireEvent(*callbacks, call);
        }
    }

    return EventResult::ContinueChain;
}

auto Entity::FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!IsDestroyed(), EventResult::ContinueChain, "Destroyed entity tried to fire cached event callbacks", GetName(), GetTypeName(), GetId());

    if (callbacks.empty()) {
        return EventResult::ContinueChain;
    }

    bool had_exception {false};

    for (const auto& cb : callbacks) {
        EventResult result {EventResult::ContinueChain};

        try {
            result = cb.Callback(call);
        }
        catch (const std::exception& ex) {
            exceptions::report_and_continue(ex);
            had_exception = true;

            // If callback has explicit result, then exception means that it failed to process event, so we should stop chain
            if (cb.HasExplicitResult) {
                return EventResult::StopChain;
            }
        }

        if (result == EventResult::StopChain) {
            // Only a callback with an explicit result decides the chain; one without a result always continues it
            FO_VERIFY_AND_CONTINUE(cb.HasExplicitResult, "Event callback without an explicit result returned StopChain", GetName(), GetTypeName(), GetId());
            return EventResult::StopChain;
        }
    }

    return had_exception ? EventResult::StopChain : EventResult::ContinueChain;
}

FO_LTA_TRUSTED(LifeGoesForward, "745adfdb") void Entity::MarkAsUnloading() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroying(), "Entity is already marked as destroying before MarkAsUnloading", GetName(), GetTypeName(), GetId());
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsUnloading", GetName(), GetTypeName(), GetId());

    _lifecycleState.store(LifecycleState::Unloading, std::memory_order_release);
}

FO_LTA_TRUSTED(LifeGoesForward, "43313bc7") void Entity::MarkAsDestroying() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroying() || IsUnloading(), "Entity is already marked as destroying", GetName(), GetTypeName(), GetId());
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsDestroying", GetName(), GetTypeName(), GetId());

    _lifecycleState.store(LifecycleState::Destroying, std::memory_order_release);
}

FO_LTA_TRUSTED(EndedIsDetached, "3871501c") void Entity::MarkAsDestroyed() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsDestroyed", GetName(), GetTypeName(), GetId());

    VerifyDetached();

    // A destroyed entity refuses new handlers, so what goes with the present ones leaves none behind
    _lifecycleState.store(LifecycleState::Destroyed, std::memory_order_release);

    UnsubscribeAllEvents();
    ReleaseTimeEvents();
}

auto Entity::StoreData(bool with_protected) const -> Properties::StoredData
{
    return _props.StoreData(with_protected);
}

void Entity::RestoreData(const vector<vector<uint8_t>>& props_data)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.RestoreData(props_data);
}

void Entity::SetValueFromData(ptr<const Property> prop, PropertyRawData& prop_data, bool report_callback_errors)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.SetValueFromData(prop, prop_data, report_callback_errors);
}

auto Entity::GetValueAsInt(ptr<const Property> prop) const -> int32_t
{
    return _props.GetPlainDataValueAsInt(prop);
}

auto Entity::GetValueAsInt(int32_t prop_index) const -> int32_t
{
    return _props.GetValueAsInt(prop_index);
}

auto Entity::GetValueAsAny(ptr<const Property> prop) const -> any_t
{
    return _props.GetPlainDataValueAsAny(prop);
}

auto Entity::GetValueAsAny(int32_t prop_index) const -> any_t
{
    return _props.GetValueAsAny(prop_index);
}

void Entity::SetValueAsInt(ptr<const Property> prop, int32_t value)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.SetPlainDataValueAsInt(prop, value);
}

void Entity::SetValueAsInt(int32_t prop_index, int32_t value)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.SetValueAsInt(prop_index, value);
}

void Entity::SetValueAsAny(ptr<const Property> prop, const any_t& value)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.SetPlainDataValueAsAny(prop, value);
}

void Entity::SetValueAsAny(int32_t prop_index, const any_t& value)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _props.SetValueAsAny(prop_index, value);
}

auto Entity::GetInnerEntities(hstring entry) const noexcept -> nptr<const vector<refcount_ptr<Entity>>>
{
    if (!_innerEntities) {
        return nullptr;
    }

    auto it_entry {_innerEntities->find(entry)};

    if (it_entry == _innerEntities->end()) {
        return nullptr;
    }

    return &it_entry->second;
}

auto Entity::GetInnerEntities(hstring entry) noexcept -> nptr<vector<refcount_ptr<Entity>>>
{
    if (!_innerEntities) {
        return nullptr;
    }

    auto it_entry {_innerEntities->find(entry)};

    if (it_entry == _innerEntities->end()) {
        return nullptr;
    }

    return &it_entry->second;
}

auto Entity::GetInnerEntitiesCount() const noexcept -> size_t
{
    size_t count {0};

    if (_innerEntities) {
        for (const auto& entities : *_innerEntities | std::views::values) {
            count += entities.size();
        }
    }

    return count;
}

void Entity::AddInnerEntity(hstring entry, ptr<Entity> entity)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Cannot add an inner entity to an already destroyed object");
    FO_VERIFY_AND_THROW(!IsDestroying(), "Cannot add an inner entity to an object that is being destroyed");
    FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Entity is already destroyed");

    if (!_innerEntities) {
        _innerEntities.emplace();
    }

    auto entity_ref_holder {entity.hold_ref()};

    if (auto it {_innerEntities->find(entry)}; it == _innerEntities->end()) {
        _innerEntities->emplace(entry, vector<refcount_ptr<Entity>> {entity_ref_holder});
    }
    else {
        vec_add_unique_value(it->second, entity_ref_holder);
    }
}

void Entity::RemoveInnerEntity(hstring entry, ptr<Entity> entity)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");
    FO_VERIFY_AND_THROW(_innerEntities, "Missing required inner entities");
    FO_VERIFY_AND_THROW(entry, "Missing required entry");
    FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Entity is already destroyed");
    FO_VERIFY_AND_THROW(_innerEntities->count(entry), "Inner entity entry is not registered in holder index");

    auto& entities {_innerEntities->at(entry)};

    auto entity_ref_holder {entity.hold_ref()};
    vec_remove_unique_value(entities, entity_ref_holder);

    if (entities.empty()) {
        _innerEntities->erase(entry);

        if (_innerEntities->empty()) {
            _innerEntities.reset();
        }
    }
}

void Entity::ClearInnerEntities()
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    _innerEntities.reset();
}

EntityEvent::EntityEvent(ptr<Entity> entity, string_view callback_name) noexcept :
    _entity {entity},
    _callbackName {callback_name}
{
}

auto EntityEvent::FireEvent(FuncCallData& call) noexcept -> Entity::EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!_entity->IsDestroyed(), Entity::EventResult::ContinueChain, "Destroyed entity tried to fire an entity event", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName);

    nptr<Entity::EventCallbackList> list {_callbacks.load(std::memory_order_acquire)};
    FO_STRONG_ASSERT(list, "Entity event fired without cached callbacks", _callbackName);

    auto callbacks {list->Capture()};
    return callbacks ? _entity->FireEvent(*callbacks, call) : Entity::EventResult::ContinueChain;
}

auto EntityEvent::CheckCallbacks() -> bool
{
    FO_VERIFY_AND_RETURN_VALUE(!_entity->IsDestroyed(), false, "Destroyed entity tried to check callbacks for an event", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName);

    if (nptr<Entity::EventCallbackList> known {_callbacks.load(std::memory_order_acquire)}) {
        return !known->IsEmpty();
    }

    // The engine fires even the events nobody listens to all the time, so each of them finds its list only once
    nptr<Entity::EventCallbackList> callbacks {_entity->IsGlobal() ? nptr<Entity::EventCallbackList> {_entity->EnsureEventCallbacks(_callbackName)} : _entity->FindEventCallbacks(_callbackName)};

    if (!callbacks) {
        return false;
    }

    _callbacks.store(callbacks.get(), std::memory_order_release);
    return !callbacks->IsEmpty();
}

void EntityEvent::Subscribe(Entity::EventCallbackData&& callback)
{
    FO_VERIFY_AND_THROW(!_entity->IsDestroyed(), "Entity event wrapper target is already destroyed");

    _entity->SubscribeEvent(_callbackName, std::move(callback));
}

void EntityEvent::Unsubscribe(uintptr_t subscription_ptr) noexcept
{
    FO_VERIFY_AND_RETURN(!_entity->IsDestroyed(), "Destroyed entity tried to unsubscribe an event callback", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName, subscription_ptr);

    _entity->UnsubscribeEvent(_callbackName, subscription_ptr);
}

void EntityEvent::UnsubscribeAll() noexcept
{
    FO_VERIFY_AND_RETURN(!_entity->IsDestroyed(), "Destroyed entity tried to unsubscribe all callbacks for an event", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName);

    _entity->UnsubscribeAllEvent(_callbackName);
}

Entity::~Entity()
{
    unique_nptr<EventTable> table {_eventTable.load(std::memory_order_relaxed)};
    ignore_unused(table);
}

FO_END_NAMESPACE
