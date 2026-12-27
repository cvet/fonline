// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Entity.h"

FO_BEGIN_NAMESPACE

Entity::Entity(ptr<const PropertyRegistrar> registrar, nptr<const Properties> init_props, nptr<const Properties> base_props) noexcept :
    _props {registrar, base_props}
{
    _props.SetEntity(this);

    if (init_props) {
        _props.CopyFrom(*init_props);
    }
}

void Entity::AddRef() const noexcept
{
    auto old {_refCounter.fetch_add(1, std::memory_order_relaxed)};
    FO_STRONG_ASSERT(old > 0, "AddRef called for expired entity", old);
}

void Entity::Release() const noexcept
{
    int32_t old {_refCounter.fetch_sub(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old > 0, "Release called for expired entity", old);

    if (old == 1) {
        delete this;
    }
}

auto Entity::TryAddRef() const noexcept -> bool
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
auto Entity::TryAddHeldScriptRef() const noexcept -> bool
{
    int32_t count {_scriptRefCounter.load(std::memory_order_relaxed)};

    while (count > 0) {
        if (_scriptRefCounter.compare_exchange_weak(count, count + 1, std::memory_order_relaxed)) {
            return true;
        }
    }

    return false;
}

// Decrements only while it is not the last script reference, so no transition is crossed
auto Entity::TryReleaseSharedScriptRef() const noexcept -> bool
{
    int32_t count {_scriptRefCounter.load(std::memory_order_relaxed)};

    while (count > 1) {
        if (_scriptRefCounter.compare_exchange_weak(count, count - 1, std::memory_order_relaxed)) {
            return true;
        }
    }

    return false;
}

// Answers whether this was the first script reference
auto Entity::AddScriptRef() const noexcept -> bool
{
    int32_t old {_scriptRefCounter.fetch_add(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old >= 0, "Script reference count is negative", old);
    return old == 0;
}

// Answers whether this was the last script reference
auto Entity::ReleaseScriptRef() const noexcept -> bool
{
    int32_t old {_scriptRefCounter.fetch_sub(1, std::memory_order_acq_rel)};
    FO_STRONG_ASSERT(old > 0, "Script reference released without being held", old);
    return old == 1;
}

auto Entity::TakeScriptRefs() const noexcept -> int32_t
{
    return _scriptRefCounter.exchange(0, std::memory_order_acq_rel);
}
#endif

auto Entity::HasEventCallbacks(string_view event_name) const noexcept -> bool
{
    if (_events) {
        if (auto it {_events->find(event_name)}; it != _events->end() && !it->second.empty()) {
            return true;
        }
    }

    return false;
}

auto Entity::GetEventSubscriptions(string_view event_name, uintptr_t subscription_owner) const -> small_vector<uintptr_t, 4>
{
    small_vector<uintptr_t, 4> subscriptions {};

    if (_events) {
        if (auto it {_events->find(event_name)}; it != _events->end()) {
            for (const EventCallbackData& cb : it->second) {
                if (cb.SubscriptionOwner == subscription_owner) {
                    subscriptions.emplace_back(cb.SubscriptionPtr);
                }
            }
        }
    }

    return subscriptions;
}

auto Entity::FindEventCallbacks(string_view event_name) noexcept -> nptr<vector<EventCallbackData>>
{
    if (_events) {
        if (auto it {_events->find(event_name)}; it != _events->end()) {
            return &it->second;
        }
    }

    return nullptr;
}

auto Entity::EnsureEventCallbacks(string_view event_name) -> ptr<vector<EventCallbackData>>
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    if (!_events) {
        _events.emplace();
    }

    if (auto it {_events->find(event_name)}; it != _events->end()) {
        return &it->second;
    }

    return &_events->emplace(event_name, vector<EventCallbackData>()).first->second;
}

void Entity::SubscribeEvent(string_view event_name, EventCallbackData&& callback)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    auto callbacks {EnsureEventCallbacks(event_name)};
    SubscribeEvent(callbacks, std::move(callback), event_name);
}

void Entity::UnsubscribeEvent(string_view event_name, uintptr_t subscription_ptr, uintptr_t subscription_owner) noexcept
{
    if (auto callbacks {FindEventCallbacks(event_name)}) {
        auto it {std::ranges::find_if(*callbacks, [subscription_ptr, subscription_owner](const EventCallbackData& cb) { return cb.SubscriptionOwner == subscription_owner && cb.SubscriptionPtr == subscription_ptr; })};

        if (it != callbacks->end()) {
            callbacks->erase(it);
        }
    }
}

void Entity::UnsubscribeAllEvent(string_view event_name, optional<uintptr_t> subscription_owner) noexcept
{
    if (auto callbacks {FindEventCallbacks(event_name)}) {
        if (subscription_owner.has_value()) {
            std::erase_if(*callbacks, [owner = subscription_owner.value()](const EventCallbackData& cb) { return cb.SubscriptionOwner == owner; });
        }
        else {
            callbacks->clear();
        }
    }
}

void Entity::UnsubscribeAllEvents() noexcept
{
    _events.reset();
}

void Entity::ClearAllTimeEvents() noexcept
{
    _timeEvents.reset();
}

auto Entity::FireEvent(string_view event_name, FuncCallData& call) noexcept -> EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!IsDestroyed(), EventResult::ContinueChain, "Destroyed entity tried to fire an event", GetName(), GetTypeName(), GetId(), event_name);

    if (_events) {
        if (auto it {_events->find(event_name)}; it != _events->end()) {
            return FireEvent(it->second, call);
        }
    }

    return EventResult::ContinueChain;
}

void Entity::SubscribeEvent(ptr<vector<EventCallbackData>> callbacks, EventCallbackData&& callback, string_view event_name)
{
    FO_VERIFY_AND_THROW(!IsDestroyed(), "Object is already destroyed");

    if (callback.Priority >= EventPriority::Highest && std::ranges::find_if(*callbacks, [](const EventCallbackData& cb) { return cb.Priority >= EventPriority::Highest; }) != callbacks->end()) {
        throw GenericException("Highest callback already added", GetName(), event_name);
    }

    if (callback.Priority <= EventPriority::Lowest && std::ranges::find_if(*callbacks, [](const EventCallbackData& cb) { return cb.Priority <= EventPriority::Lowest; }) != callbacks->end()) {
        throw GenericException("Lowest callback already added", GetName(), event_name);
    }

    callbacks->emplace_back(std::move(callback));

    std::ranges::stable_sort(*callbacks, [](const EventCallbackData& cb1, const EventCallbackData& cb2) {
        // From highest to lowest
        return cb1.Priority > cb2.Priority;
    });
}

auto Entity::FireEvent(const vector<EventCallbackData>& callbacks, FuncCallData& call) noexcept -> EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!IsDestroyed(), EventResult::ContinueChain, "Destroyed entity tried to fire cached event callbacks", GetName(), GetTypeName(), GetId());

    if (callbacks.empty()) {
        return EventResult::ContinueChain;
    }

    bool had_exception {false};

    small_vector<EventCallbackData, 4> callbacks_snapshot {small_vector<EventCallbackData, 4>(callbacks.begin(), callbacks.end())};

    for (const auto& cb : callbacks_snapshot) {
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

void Entity::MarkAsUnloading() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroying(), "Entity is already marked as destroying before MarkAsUnloading", GetName(), GetTypeName(), GetId());
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsUnloading", GetName(), GetTypeName(), GetId());

    _lifecycleState.store(LifecycleState::Unloading, std::memory_order_release);
}

void Entity::MarkAsDestroying() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroying() || IsUnloading(), "Entity is already marked as destroying", GetName(), GetTypeName(), GetId());
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsDestroying", GetName(), GetTypeName(), GetId());

    _lifecycleState.store(LifecycleState::Destroying, std::memory_order_release);
}

void Entity::MarkAsDestroyed() noexcept
{
    FO_VERIFY_AND_CONTINUE(!IsDestroyed(), "Entity is already destroyed before MarkAsDestroyed", GetName(), GetTypeName(), GetId());

    UnsubscribeAllEvents();
    ClearAllTimeEvents();

    _lifecycleState.store(LifecycleState::Destroyed, std::memory_order_release);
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

auto Entity::HasTimeEvents() const noexcept -> bool
{
    return _timeEvents && !_timeEvents->empty();
}

auto Entity::EnsureTimeEvents() -> ptr<TimeEventList>
{
    if (!_timeEvents) {
        _timeEvents.emplace();
    }

    return make_ptr(&*_timeEvents);
}

EntityEvent::EntityEvent(ptr<Entity> entity, string_view callback_name) noexcept :
    _entity {entity},
    _callbackName {callback_name}
{
}

auto EntityEvent::FireEvent(FuncCallData& call) noexcept -> Entity::EventResult
{
    FO_VERIFY_AND_RETURN_VALUE(!_entity->IsDestroyed(), Entity::EventResult::ContinueChain, "Destroyed entity tried to fire an entity event", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName);

    nptr<vector<Entity::EventCallbackData>> callbacks {_callbacks.load(std::memory_order_acquire)};
    FO_STRONG_ASSERT(callbacks, "Entity event fired without cached callbacks", _callbackName);
    return _entity->FireEvent(*callbacks, call);
}

auto EntityEvent::CheckCallbacks() -> bool
{
    FO_VERIFY_AND_RETURN_VALUE(!_entity->IsDestroyed(), false, "Destroyed entity tried to check callbacks for an event", _entity->GetName(), _entity->GetTypeName(), _entity->GetId(), _callbackName);

    if (auto callbacks {_callbacks.load(std::memory_order_acquire)}; callbacks) {
        return !callbacks->empty();
    }

    if (auto callbacks {_entity->FindEventCallbacks(_callbackName)}) {
        _callbacks.store(callbacks.get(), std::memory_order_release);
        return !callbacks->empty();
    }

    return false;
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
    _callbacks.store(nullptr, std::memory_order_release);
}

Entity::~Entity() = default;

FO_END_NAMESPACE
