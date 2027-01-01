// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptHost.h"

#if FO_NATIVE_SCRIPTING

#include "ClientDataValidation.h"
#include "Entity.h"
#include "EntityProtos.h"
#include "NativeScriptPropertyCodec.h"
#include "RemoteCall.h"
#include "ResourceDefaults.h"
#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

// Boundary values move into library storage right away, so their buffers grow to the value alone
static constexpr size_t VALUE_BUFFER_RESERVE {0};

// Handles at the C boundary are the addresses of engine objects this process handed to the library
static auto ToEntityHandle(FO_LTA_ACCEPTS_DESTROYED nptr<const Entity> entity) noexcept -> FONativeEntity;
static auto EncodeAdoptedEntities(const vector<ptr<const Entity>>& entities) -> vector<uint8_t>;
static auto FromEntityHandle(FONativeEntity handle) noexcept -> nptr<Entity>;
static auto FromRefObjectHandle(FONativeRefObject handle) noexcept -> nptr<void>;
static auto RequireEntity(FONativeEntity handle) -> ptr<Entity>;
static auto RequireLivingEntity(FONativeEntity handle) -> ptr<Entity>;
static auto ToBytes(FONativeBuffer buffer) -> const_span<uint8_t>;
static auto ToScriptFunc(FONativeScriptFunc func) -> ptr<const ScriptFuncDesc>;
static auto ToText(FONativeBuffer buffer) -> string_view;
static void CheckSink(const FONativeSink* sink);
static void WriteSink(FONativeSink* sink, const_span<uint8_t> bytes);
static auto ResolveHost(void* host) -> ptr<NativeScriptHost>;

template<typename Fn>
static auto GuardHostCall(void* host, const Fn& fn) noexcept -> int32_t;

static auto HostGetLastError(void* host, FONativeSink* message) noexcept -> int32_t;
static void HostLog(void* host, FONativeBuffer message) noexcept;
static auto HostToHash(void* host, FONativeBuffer text) noexcept -> uint64_t;
static auto HostResolveHash(void* host, uint64_t hash, FONativeSink* text) noexcept -> int32_t;
static auto HostGetGlobalEntity(void* host, FONativeEntity* entity) noexcept -> int32_t;
static void HostAddEntityRef(void* host, FONativeEntity entity) noexcept;
static void HostReleaseEntityRef(void* host, FONativeEntity entity) noexcept;
static auto HostGetEntityInfo(void* host, FONativeEntity entity, FONativeEntityInfo* info) noexcept -> int32_t;
static auto HostGetEntityName(void* host, FONativeEntity entity, FONativeSink* name) noexcept -> int32_t;
static auto HostGetProto(void* host, int32_t entity_type_id, uint64_t proto_id, FONativeEntity* proto) noexcept -> int32_t;
static auto HostGetProtos(void* host, int32_t entity_type_id, FONativeSink* protos) noexcept -> int32_t;
static auto HostGetInnerEntities(void* host, FONativeEntity holder, int32_t holder_entry_id, FONativeSink* entities) noexcept -> int32_t;
static auto HostGetInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t id, FONativeEntity* entity) noexcept -> int32_t;
static auto HostCreateInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t proto_id, FONativeEntity* entity) noexcept -> int32_t;
static auto HostGetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeSink* result) noexcept -> int32_t;
static auto HostSetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeBuffer value) noexcept -> int32_t;
static auto HostGetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, void* data, uint64_t size) noexcept -> int32_t;
static auto HostSetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, const void* data, uint64_t size) noexcept -> int32_t;
static auto HostGetPlainProperties(void* host, FONativeEntity entity, const int32_t* property_ids, int32_t count, void* data, uint64_t size) noexcept -> int32_t;
static auto HostSetPropertyGetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;
static auto HostAddPropertySetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;
static auto HostAddPropertyPostSetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;
static auto HostCallMethod(void* host, int32_t method_id, FONativeEntity self, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t;
static void HostAddRefObjectRef(void* host, int32_t ref_type_id, FONativeRefObject object) noexcept;
static void HostReleaseRefObjectRef(void* host, int32_t ref_type_id, FONativeRefObject object) noexcept;
static auto HostCreateRefObject(void* host, int32_t ref_type_id, FONativeRefObject* object) noexcept -> int32_t;
static auto HostCallRefObjectMethod(void* host, int32_t method_id, FONativeRefObject self, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t;
static auto HostSubscribeEvent(void* host, FONativeEntity entity, int32_t event_id, int32_t priority, int32_t has_result, FONativeCallback callback, void* context, FONativeContextRelease release, uint64_t* subscription) noexcept -> int32_t;
static auto HostUnsubscribeEvent(void* host, FONativeEntity entity, int32_t event_id, uint64_t subscription) noexcept -> int32_t;
static auto HostFireEvent(void* host, FONativeEntity entity, int32_t event_id, FONativeBuffer args, int32_t* stopped, FONativeSink* mutable_args) noexcept -> int32_t;
static auto HostCreateScriptFunc(void* host, FONativeBuffer name, FONativeBuffer signature, int32_t register_globally, FONativeCallback callback, void* context, FONativeContextRelease release, FONativeScriptFunc* func) noexcept -> int32_t;
static auto HostFindScriptFunc(void* host, FONativeBuffer name, FONativeBuffer signature, FONativeScriptFunc* func) noexcept -> int32_t;
static auto HostCallScriptFunc(void* host, FONativeScriptFunc func, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t;
static void HostReleaseScriptFunc(void* host, FONativeScriptFunc func) noexcept;
static auto HostAddInitFunc(void* host, FONativeScriptFunc func, int32_t priority) noexcept -> int32_t;
static auto HostSendRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args, int32_t audience) noexcept -> int32_t;
static auto HostBindRemoteCall(void* host, int32_t remote_call_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;
static auto HostLoopbackRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args) noexcept -> int32_t;
static auto HostGetSetting(void* host, int32_t setting_id, FONativeSink* result) noexcept -> int32_t;
static auto HostSetHook(void* host, int32_t hook_id, FONativeHookCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;

// Arguments of the hook call running on this thread. It follows the call stack, not an engine: a hook and the host
// calls it makes run on one thread, and a hook may read entities of no other engine
static thread_local nptr<const FONativeHookArgs> CurrentHookArgs {};
static void VerifyNotInHook(string_view operation);

// Every library callback runs as a script entry: the server gives it a nested synchronization context, and the run
// is measured against Script.OverrunReportMs the way the other backends measure theirs
static void RunNativeScriptEntry(nptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, const function<void()>& body);
static void ReportNativeScriptOverrun(ptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, timespan total_duration, timespan lock_wait_duration);

// Property values travel in the encoding of NativeScriptPropertyCodec
static auto ReadPropertyRawData(ptr<Entity> entity, ptr<const Property> prop) -> PropertyRawData;
static void ReadPlainValue(ptr<Entity> entity, ptr<const Property> prop, span<uint8_t> data);
static auto MakePropertyCallbackArgs(nptr<const Entity> entity, const_span<uint8_t> value) -> vector<uint8_t>;
static auto EncodePropertyValue(ptr<const Property> prop, const_span<uint8_t> raw_data, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>;
static auto DecodePropertyValue(ptr<const Property> prop, const_span<uint8_t> value, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>;

// The remote wire carries a script RefType as its serialized raw data and the library as its fields, so a call with
// one is re-encoded on the way out and on the way in
static auto HasValueRefTypeArgs(const RemoteCallDesc& call) noexcept -> bool;
static auto HasDeclaredLimits(const RemoteCallDesc& call) noexcept -> bool;
static auto LibraryToRemoteArgs(const RemoteCallDesc& call, const_span<uint8_t> args, ptr<EngineMetadata> meta) -> vector<uint8_t>;
static auto RemoteToLibraryArgs(const RemoteCallDesc& call, const_span<uint8_t> data, ptr<EngineMetadata> meta) -> vector<uint8_t>;

auto MakeNativeScriptSink(vector<uint8_t>& output) noexcept -> FONativeSink
{
    FONativeSink sink {};
    sink.Context = &output;
    sink.Reserve = [](void* context, uint64_t size) noexcept -> uint8_t* {
        try {
            vector<uint8_t>* storage {static_cast<vector<uint8_t>*>(context)};
            storage->resize(numeric_cast<size_t>(size));
            return storage->data();
        }
        catch (const std::exception& ex) {
            // The library sees the missing storage and reports the failure through its own result
            exceptions::report_and_continue(ex);
            return nullptr;
        }
    };

    return sink;
}

NativeScriptCallback::NativeScriptCallback(FONativeCallback func, nptr<void> context, FONativeContextRelease release, shared_ptr<std::atomic_bool> host_alive) :
    _func {func},
    _context {context},
    _release {release},
    _hostAlive {std::move(host_alive)}
{
}

NativeScriptCallback::~NativeScriptCallback()
{
    if (_release != nullptr) {
        // The last owner may let go in the middle of a change of the world, where the library must not change it too
        WorldChangeBan change_ban {};
        _release(_context.get());
    }
}

auto NativeScriptCallback::Invoke(const_span<uint8_t> args) -> vector<uint8_t>
{
    if (!_hostAlive->load(std::memory_order_acquire)) {
        throw NativeScriptHostException("Native script callback invoked after its library shut down");
    }

    vector<uint8_t> result {};
    FONativeSink sink {MakeNativeScriptSink(result)};

    FONativeBuffer buffer {.Data = args.data(), .Size = numeric_cast<uint64_t>(args.size())};
    int32_t status {_func(_context.get(), buffer, &sink)};

    if (status != FO_NATIVE_SCRIPT_OK) {
        string message {result.begin(), result.end()};
        throw NativeScriptHostException("Native script callback failed", message);
    }

    return result;
}

NativeScriptHook::NativeScriptHook(int32_t hook_id, FONativeHookCallback func, nptr<void> context, FONativeContextRelease release, shared_ptr<std::atomic_bool> host_alive) :
    _hookId {hook_id},
    _func {func},
    _context {context},
    _release {release},
    _hostAlive {std::move(host_alive)}
{
}

NativeScriptHook::~NativeScriptHook()
{
    if (_release != nullptr) {
        // The last owner may let go in the middle of a change of the world, where the library must not change it too
        WorldChangeBan change_ban {};
        _release(_context.get());
    }
}

auto NativeScriptHook::Invoke(const FONativeHookArgs& args) const -> int64_t
{
    if (!_hostAlive->load(std::memory_order_acquire)) {
        throw NativeScriptHostException("Native script hook invoked after its library shut down", _hookId);
    }

    vector<uint8_t> error {};
    FONativeSink error_sink {MakeNativeScriptSink(error)};
    int64_t result {};

    nptr<const FONativeHookArgs> outer_args {CurrentHookArgs};
    CurrentHookArgs = &args;
    auto leave_hook {scope_exit([outer_args]() noexcept { CurrentHookArgs = outer_args; })};
    int32_t status {_func(_context.get(), &args, &result, &error_sink)};

    if (status != FO_NATIVE_SCRIPT_OK) {
        string message {error.begin(), error.end()};
        throw NativeScriptHostException("Native script hook failed", _hookId, message);
    }

    return result;
}

auto MakeNativeScriptEntityHandle(nptr<const Entity> entity) noexcept -> FONativeEntity
{
    return ToEntityHandle(entity);
}

NativeScriptHost::NativeScriptHost(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, NativeScriptManifest manifest) :
    _meta {meta},
    _engine {meta.dyn_cast<BaseEngine>()},
    _scriptSys {meta.dyn_cast<ScriptSystem>()},
    _settings {settings},
    _manifest {std::move(manifest)},
    _alive {safe_alloc::make_shared<std::atomic_bool>(true)}
{
    FO_TRACE_ZONE(Script);

    _api.StructSize = numeric_cast<uint32_t>(sizeof(FONativeScriptHostApi));
    _api.AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION;
    _api.Host = this;
    _api.GetLastError = &HostGetLastError;
    _api.Log = &HostLog;
    _api.ToHash = &HostToHash;
    _api.ResolveHash = &HostResolveHash;
    _api.GetGlobalEntity = &HostGetGlobalEntity;
    _api.AddEntityRef = &HostAddEntityRef;
    _api.ReleaseEntityRef = &HostReleaseEntityRef;
    _api.GetEntityInfo = &HostGetEntityInfo;
    _api.GetEntityName = &HostGetEntityName;
    _api.GetProto = &HostGetProto;
    _api.GetProtos = &HostGetProtos;
    _api.GetInnerEntities = &HostGetInnerEntities;
    _api.GetInnerEntity = &HostGetInnerEntity;
    _api.CreateInnerEntity = &HostCreateInnerEntity;
    _api.GetProperty = &HostGetProperty;
    _api.SetProperty = &HostSetProperty;
    _api.GetPlainProperty = &HostGetPlainProperty;
    _api.SetPlainProperty = &HostSetPlainProperty;
    _api.GetPlainProperties = &HostGetPlainProperties;
    _api.SetPropertyGetter = &HostSetPropertyGetter;
    _api.AddPropertySetter = &HostAddPropertySetter;
    _api.AddPropertyPostSetter = &HostAddPropertyPostSetter;
    _api.CallMethod = &HostCallMethod;
    _api.AddRefObjectRef = &HostAddRefObjectRef;
    _api.ReleaseRefObjectRef = &HostReleaseRefObjectRef;
    _api.CreateRefObject = &HostCreateRefObject;
    _api.CallRefObjectMethod = &HostCallRefObjectMethod;
    _api.SubscribeEvent = &HostSubscribeEvent;
    _api.UnsubscribeEvent = &HostUnsubscribeEvent;
    _api.FireEvent = &HostFireEvent;
    _api.CreateScriptFunc = &HostCreateScriptFunc;
    _api.FindScriptFunc = &HostFindScriptFunc;
    _api.CallScriptFunc = &HostCallScriptFunc;
    _api.ReleaseScriptFunc = &HostReleaseScriptFunc;
    _api.AddInitFunc = &HostAddInitFunc;
    _api.SendRemoteCall = &HostSendRemoteCall;
    _api.BindRemoteCall = &HostBindRemoteCall;
    _api.LoopbackRemoteCall = &HostLoopbackRemoteCall;
    _api.GetSetting = &HostGetSetting;
    _api.SetHook = &HostSetHook;

    _hooks.resize(numeric_cast<size_t>(FO_NATIVE_HOOK_COUNT));

    _plainReads.reserve(_manifest.Properties.size());

    for (const NativeScriptManifestProperty& entry : _manifest.Properties) {
        _plainReads.emplace_back(entry.PlainSize != 0 ? nptr<const Property> {entry.Prop} : nullptr, entry.PlainSize);
    }
}

NativeScriptHost::~NativeScriptHost()
{
    // Engine-held copies of library callbacks may outlive the host; they refuse to run from here on
    _alive->store(false, std::memory_order_release);
}

void NativeScriptHost::SetLastError(string message)
{
    scoped_lock locker {_lastErrorsLocker};

    _lastErrors[std::this_thread::get_id()] = std::move(message);
}

auto NativeScriptHost::TakeLastError() -> string
{
    scoped_lock locker {_lastErrorsLocker};

    auto it {_lastErrors.find(std::this_thread::get_id())};

    if (it == _lastErrors.end()) {
        return {};
    }

    string message {std::move(it->second)};
    _lastErrors.erase(it);
    return message;
}

void NativeScriptHost::Log(string_view message) const
{
    logging::write("{}", message);
}

auto NativeScriptHost::ToHash(string_view text) const -> uint64_t
{
    return _meta->Hashes.to_hashed_string(text).as_hash();
}

auto NativeScriptHost::ResolveHash(uint64_t hash) const -> string
{
    return ResolveNativeScriptHash(_meta->Hashes, hash);
}

auto NativeScriptHost::AcquireGlobalEntity() -> ptr<Entity>
{
    return HandOverEntityRef(GetEngine().hold_ref());
}

auto NativeScriptHost::GetEntityInfo(ptr<const Entity> entity) const -> FONativeEntityInfo
{
    FONativeEntityInfo info {};
    info.Id = std::bit_cast<uint64_t>(entity->GetId().underlying_value());
    info.TypeName = entity->GetTypeName().as_hash();
    info.IsDestroying = entity->IsDestroying() ? 1 : 0;
    info.IsDestroyed = entity->IsDestroyed() ? 1 : 0;

    if (nptr<const ProtoEntity> proto {entity.dyn_cast<const ProtoEntity>()}; proto) {
        info.ProtoId = proto->GetProtoId().as_hash();
    }
    else if (nptr<const EntityWithProto> with_proto {entity.dyn_cast<const EntityWithProto>()}; with_proto) {
        info.ProtoId = with_proto->GetProtoId().as_hash();
    }

    return info;
}

auto NativeScriptHost::GetEntityName(ptr<const Entity> entity) const -> string
{
    return string {entity->GetName()};
}

auto NativeScriptHost::GetProto(int32_t entity_type_id, uint64_t proto_id) const -> nptr<const Entity>
{
    const NativeScriptManifestEntity& entry {ResolveEntityType(entity_type_id)};

    // A name the engine never hashed belongs to no prototype either
    bool unknown {};
    hstring pid {_meta->Hashes.resolve_hash(proto_id, &unknown)};

    if (unknown || !pid) {
        return nullptr;
    }

    nptr<const ProtoEntity> proto {_meta->GetProtoEntity(entry.Desc->PropRegistrar->GetTypeName(), pid)};

    return HandOverEntityRef(proto.try_hold_ref());
}

auto NativeScriptHost::GetProtos(int32_t entity_type_id) const -> vector<uint8_t>
{
    const NativeScriptManifestEntity& entry {ResolveEntityType(entity_type_id)};
    const auto& protos {_meta->GetProtoEntities(entry.Desc->PropRegistrar->GetTypeName())};

    vector<pair<string_view, ptr<const Entity>>> sorted {};
    sorted.reserve(protos.size());

    for (const auto& [pid, proto] : protos) {
        sorted.emplace_back(pid.as_str(), proto.get());
    }

    std::ranges::sort(sorted, {}, [](const auto& item) { return item.first; });

    vector<ptr<const Entity>> entities {};
    entities.reserve(sorted.size());

    for (const auto& [pid, proto] : sorted) {
        entities.emplace_back(proto);
    }

    return EncodeAdoptedEntities(entities);
}

auto NativeScriptHost::GetInnerEntities(ptr<const Entity> holder, int32_t holder_entry_id) const -> vector<uint8_t>
{
    const NativeScriptManifestHolderEntry& entry {ResolveHolderEntry(holder, holder_entry_id)};
    holder->ValidateAccess();

    vector<ptr<const Entity>> entities {};

    if (auto inner {holder->GetInnerEntities(entry.Entry)}; inner) {
        entities.reserve(inner->size());

        for (const auto& entity : *inner) {
            FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Native script inner entity is destroyed", entry.Owner, entry.Name);
            entities.emplace_back(entity.get());
        }
    }

    return EncodeAdoptedEntities(entities);
}

auto NativeScriptHost::GetInnerEntity(ptr<const Entity> holder, int32_t holder_entry_id, uint64_t id) const -> nptr<Entity>
{
    const NativeScriptManifestHolderEntry& entry {ResolveHolderEntry(holder, holder_entry_id)};
    holder->ValidateAccess();

    ident_t entity_id {std::bit_cast<int64_t>(id)};

    if (auto inner {holder->GetInnerEntities(entry.Entry)}; inner) {
        for (const auto& entity : *inner) {
            if (entity->GetId() == entity_id) {
                FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Native script inner entity is destroyed", entry.Owner, entry.Name);
                return HandOverEntityRef(entity);
            }
        }
    }

    return nullptr;
}

auto NativeScriptHost::CreateInnerEntity(ptr<Entity> holder, int32_t holder_entry_id, uint64_t proto_id) -> ptr<Entity>
{
    VerifyNotInHook("CreateInnerEntity");

    const NativeScriptManifestHolderEntry& entry {ResolveHolderEntry(holder, holder_entry_id)};
    nptr<EntityManagerApi> entity_mngr {_meta.dyn_cast<EntityManagerApi>()};
    FO_VERIFY_AND_THROW(entity_mngr, "Native script inner entities are created only where an entity manager exists", entry.Owner, entry.Name);

    holder->ValidateAccess();

    hstring pid {proto_id != 0 ? _meta->Hashes.resolve_hash(proto_id) : hstring {}};
    nptr<Entity> entity {entity_mngr->CreateCustomInnerEntity(holder, entry.Entry, pid)};
    FO_VERIFY_AND_THROW(entity, "Native script inner entity creation failed", entry.Owner, entry.Name);

    return HandOverEntityRef(entity.as_ptr().hold_ref());
}

auto NativeScriptHost::GetProperty(ptr<Entity> entity, int32_t property_id) -> vector<uint8_t>
{
    const NativeScriptManifestProperty& entry {ResolveProperty(entity, property_id)};

    entity->LockForPropertyAccessShared();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    PropertyRawData raw_data {ReadPropertyRawData(entity, entry.Prop)};
    const_span<uint8_t> raw_bytes {raw_data.GetPtrAs<uint8_t>().get(), raw_data.GetSize()};
    return EncodePropertyValue(entry.Prop, raw_bytes, _meta->Hashes, *_meta);
}

void NativeScriptHost::SetProperty(ptr<Entity> entity, int32_t property_id, const_span<uint8_t> value)
{
    VerifyNotInHook("SetProperty");

    const NativeScriptManifestProperty& entry {ResolveProperty(entity, property_id)};
    FO_VERIFY_AND_THROW(entry.Writable, "Native script property is read-only", entry.Owner, entry.Name);

    // Conversion runs before the lock: setters may re-enter scripts and must see consistent state
    vector<uint8_t> raw_bytes {DecodePropertyValue(entry.Prop, value, _meta->Hashes, *_meta)};

    // A reaction may make the library give its last reference back, while the unlock still needs the entity
    auto entity_holder {entity.hold_ref()};
    ignore_unused(entity_holder);

    entity->LockForPropertyAccess();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    PropertyRawData prop_data {};
    prop_data.Set(raw_bytes.data(), raw_bytes.size());
    entity->GetPropertiesForEdit()->SetValue(entry.Prop, prop_data);
}

void NativeScriptHost::GetPlainProperty(ptr<Entity> entity, int32_t property_id, span<uint8_t> data)
{
    ptr<const Property> prop {ResolvePlainRead(entity, property_id)};
    FO_VERIFY_AND_THROW(data.size() == _plainReads[numeric_cast<size_t>(property_id)].second, "Native script plain property size mismatch", prop->GetName(), data.size());

    entity->LockForPropertyAccessShared();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    ReadPlainValue(entity, prop, data);
}

void NativeScriptHost::GetPlainProperties(ptr<Entity> entity, const_span<int32_t> property_ids, span<uint8_t> data)
{
    entity->LockForPropertyAccessShared();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    size_t offset {};

    for (int32_t property_id : property_ids) {
        ptr<const Property> prop {ResolvePlainRead(entity, property_id)};
        size_t size {_plainReads[numeric_cast<size_t>(property_id)].second};
        FO_VERIFY_AND_THROW(offset + size <= data.size(), "Native script plain properties size mismatch", prop->GetName(), data.size());

        ReadPlainValue(entity, prop, data.subspan(offset, size));
        offset += size;
    }

    FO_VERIFY_AND_THROW(offset == data.size(), "Native script plain properties size mismatch", data.size(), offset);
}

void NativeScriptHost::SetPlainProperty(ptr<Entity> entity, int32_t property_id, const_span<uint8_t> data)
{
    VerifyNotInHook("SetPlainProperty");

    const NativeScriptManifestProperty& entry {ResolvePlainProperty(entity, property_id, data.size())};
    FO_VERIFY_AND_THROW(entry.Writable, "Native script property is read-only", entry.Owner, entry.Name);

    VerifyNativeScriptPlainHashes(data, entry.Prop->GetBaseType(), _meta->Hashes);

    // A reaction may make the library give its last reference back, while the unlock still needs the entity
    auto entity_holder {entity.hold_ref()};
    ignore_unused(entity_holder);

    entity->LockForPropertyAccess();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    PropertyRawData prop_data {};
    prop_data.Set(data.data(), data.size());
    entity->GetPropertiesForEdit()->SetValue(entry.Prop, prop_data);
}

void NativeScriptHost::SetPropertyGetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback)
{
    const NativeScriptManifestProperty& entry {ResolveCallbackProperty(property_id)};
    ptr<const Property> prop {entry.Prop};
    FO_VERIFY_AND_THROW(prop->IsVirtual(), "Native script property getter requires a virtual property", entry.Owner, entry.Name);
    // A second getter would silently replace the engine or another backend one
    FO_VERIFY_AND_THROW(!*prop->GetGetter(), "Native script property already has a getter", entry.Owner, entry.Name);

    ptr<EngineMetadata> meta {_meta};
    nptr<BaseEngine> engine {_engine};

    prop->SetGetter([callback = std::move(callback), prop, meta, engine](nptr<Entity> entity, ptr<const Property>) mutable -> PropertyRawData {
        vector<uint8_t> args {MakePropertyCallbackArgs(entity, {})};
        vector<uint8_t> value {};
        RunNativeScriptEntry(engine, "property getter", prop->GetName(), [&] { value = callback->Invoke(args); });

        vector<uint8_t> raw_bytes {DecodePropertyValue(prop, value, meta->Hashes, *meta)};
        PropertyRawData prop_data {};
        prop_data.Set(raw_bytes.data(), raw_bytes.size());
        return prop_data;
    });
}

void NativeScriptHost::AddPropertySetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback)
{
    const NativeScriptManifestProperty& entry {ResolveCallbackProperty(property_id)};
    ptr<const Property> prop {entry.Prop};
    ptr<EngineMetadata> meta {_meta};
    nptr<BaseEngine> engine {_engine};

    prop->AddSetter([callback = std::move(callback), prop, meta, engine](nptr<Entity> entity, ptr<const Property>, PropertyRawData& prop_data) mutable {
        vector<uint8_t> value {EncodePropertyValue(prop, {prop_data.GetPtrAs<uint8_t>().get(), prop_data.GetSize()}, meta->Hashes, *meta)};
        vector<uint8_t> args {MakePropertyCallbackArgs(entity, value)};
        vector<uint8_t> result {};
        RunNativeScriptEntry(engine, "property setter", prop->GetName(), [&] { result = callback->Invoke(args); });

        vector<uint8_t> raw_bytes {DecodePropertyValue(prop, result, meta->Hashes, *meta)};
        prop_data.Set(raw_bytes.data(), raw_bytes.size());
    });
}

void NativeScriptHost::AddPropertyPostSetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback)
{
    const NativeScriptManifestProperty& entry {ResolveCallbackProperty(property_id)};
    ptr<const Property> prop {entry.Prop};
    nptr<BaseEngine> engine {_engine};

    prop->AddPostSetter([callback = std::move(callback), prop, engine](nptr<Entity> entity, ptr<const Property>) mutable {
        vector<uint8_t> args {MakePropertyCallbackArgs(entity, {})};
        RunNativeScriptEntry(engine, "property post-setter", prop->GetName(), [&] { (void)callback->Invoke(args); });
    });
}

FO_LTA_TRUSTED(ReceiverIsHeld, "3bdb1c41") auto NativeScriptHost::CallMethod(int32_t method_id, nptr<Entity> self, const_span<uint8_t> args) -> vector<uint8_t>
{
    const NativeScriptManifestMethod& entry {ResolveMethod(method_id)};
    FO_VERIFY_AND_THROW(!entry.OnRefType, "Native script method belongs to a RefType", entry.Owner, entry.Method->Name);
    FO_VERIFY_AND_THROW(self, "Native script method target is null", entry.Owner, entry.Method->Name);

    // A method of the engine takes the Game lock itself where it needs it
    if (!self->IsGlobal()) {
        self->ValidateAccess();
    }

    // The library may give its last reference back during the call, while the method still uses the entity
    auto self_holder {self.hold_ref()};
    ignore_unused(self_holder);

    nptr<Entity> self_slot {self};
    return InvokeMethod(entry, make_ptr(self_slot.get_pp()).void_cast(), args);
}

void NativeScriptHost::AddRefObjectRef(int32_t ref_type_id, ptr<void> object)
{
    CallNativeScriptRefObjectMethod(*ResolveRefType(ref_type_id).AddRef, object);
}

void NativeScriptHost::ReleaseRefObjectRef(int32_t ref_type_id, ptr<void> object)
{
    CallNativeScriptRefObjectMethod(*ResolveRefType(ref_type_id).Release, object);
}

auto NativeScriptHost::CreateRefObject(int32_t ref_type_id) -> ptr<void>
{
    VerifyNotInHook("CreateRefObject");

    const NativeScriptManifestRefType& entry {ResolveRefType(ref_type_id)};
    FO_VERIFY_AND_THROW(entry.Factory, "Native script RefType has no factory", entry.Name);
    FO_VERIFY_AND_THROW(entry.Factory->Call, "Native script RefType factory has no implementation", entry.Name);

    // The factory returns the object with its first reference
    nptr<void> object {};
    FuncCallData call {.Accessor = GetNativeScriptDataAccessor()};
    call.RetData = make_ptr(object.get_pp()).void_cast();
    entry.Factory->Call(call);

    FO_VERIFY_AND_THROW(object, "Native script RefType factory returned null", entry.Name);
    return object.as_ptr();
}

auto NativeScriptHost::CallRefObjectMethod(int32_t method_id, nptr<void> self, const_span<uint8_t> args) -> vector<uint8_t>
{
    const NativeScriptManifestMethod& entry {ResolveMethod(method_id)};
    FO_VERIFY_AND_THROW(entry.OnRefType, "Native script method belongs to an entity", entry.Owner, entry.Method->Name);
    FO_VERIFY_AND_THROW(self, "Native script method target is null", entry.Owner, entry.Method->Name);

    nptr<void> self_slot {self};
    return InvokeMethod(entry, make_ptr(self_slot.get_pp()).void_cast(), args);
}

auto NativeScriptHost::InvokeMethod(const NativeScriptManifestMethod& entry, ptr<void> self_slot, const_span<uint8_t> args) -> vector<uint8_t>
{
    const MethodDesc& method {*entry.Method};
    FO_VERIFY_AND_THROW(method.Call, "Native script method has no implementation", entry.Owner, method.Name);
    FO_VERIFY_AND_THROW(method.Args.size() + 1 <= MAX_CALL_ARGS, "Native script method has too many arguments", entry.Owner, method.Name);

    if (!method.ReadOnly) {
        VerifyNotInHook(method.Name);
    }

    NativeScriptValueStorage storage {_meta, &_scriptFuncs};
    data_reader reader {args};
    small_vector<ptr<void>, MAX_CALL_ARGS> args_data {};
    args_data.emplace_back(self_slot);

    for (const ArgDesc& arg : method.Args) {
        args_data.emplace_back(storage.Decode(reader, arg.Type));
    }

    reader.verify_end();

    FuncCallData call {.Accessor = GetNativeScriptDataAccessor()};
    call.ArgsData = const_span<ptr<void>> {args_data.data(), args_data.size()};

    if (IsTypeDefined(method.Ret)) {
        call.RetData = storage.MakeOutput(method.Ret);
    }

    method.Call(call);

    vector<uint8_t> result {};
    data_writer writer {result, VALUE_BUFFER_RESERVE};

    if (IsTypeDefined(method.Ret)) {
        // A PassOwnership export already hands over the reference the library adopts
        bool passes_reference {method.PassOwnership && method.Ret.Kind == ComplexTypeKind::Simple && (IsNativeScriptHandleType(method.Ret.BaseType) || method.Ret.BaseType.IsRefType)};
        EncodeNativeScriptValue(writer, call.RetData.as_ptr(), method.Ret, *call.Accessor, *_meta, !passes_reference);
    }

    for (size_t i {0}; i < method.Args.size(); i++) {
        if (method.Args[i].Type.IsMutable) {
            EncodeNativeScriptValue(writer, args_data[i + 1], method.Args[i].Type, *call.Accessor, *_meta, true);
        }
    }

    return result;
}

auto NativeScriptHost::SubscribeEvent(ptr<Entity> entity, int32_t event_id, int32_t priority, bool has_result, shared_ptr<NativeScriptCallback> callback) -> uint64_t
{
    VerifyNotInHook("SubscribeEvent");

    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    ptr<const EntityEventDesc> event {entry.Event};
    bool is_global {entry.IsGlobal};
    nptr<BaseEngine> engine {_engine};
    ptr<EngineMetadata> meta {_meta};
    uintptr_t subscription {AllocateEventSubscription()};

    Entity::EventCallbackData callback_data {};
    callback_data.SubscriptionPtr = subscription;
    callback_data.SubscriptionOwner = make_ptr(this).as_uintptr();
    callback_data.Priority = static_cast<Entity::EventPriority>(priority);
    callback_data.HasExplicitResult = has_result;
    callback_data.Callback = [callback = std::move(callback), event, is_global, has_result, engine, meta](FuncCallData& call) mutable -> Entity::EventResult {
        size_t first_arg {is_global ? size_t {0} : size_t {1}};
        FO_VERIFY_AND_THROW(call.ArgsData.size() == event->Args.size() + first_arg, "Native script event argument count mismatch", event->Name);

        vector<uint8_t> args {};
        data_writer writer {args, VALUE_BUFFER_RESERVE};

        if (!is_global) {
            nptr<Entity> owner {NativeDataProvider::ReadTypedHandleSlot<Entity>(call.ArgsData[0])};
            writer.write<uint64_t>(numeric_cast<uint64_t>(owner.as_uintptr()));
        }

        for (size_t i {0}; i < event->Args.size(); i++) {
            EncodeNativeScriptValue(writer, call.ArgsData[i + first_arg], event->Args[i].Type, *call.Accessor, *meta, false);
        }

        vector<uint8_t> result {};
        RunNativeScriptEntry(engine, "event", event->Name, [&] { result = callback->Invoke(args); });

        // The chain result comes first, then the mutable arguments go back into the variables of the firing code.
        // All of them are read and checked before the first one is written, so a malformed value changes none
        data_reader reader {result};
        bool stop_chain {has_result && reader.read<int32_t>() != 0};
        NativeScriptValueStorage storage {meta, nullptr};
        vector<pair<size_t, ptr<void>>> changed_args {};

        for (size_t i {0}; i < event->Args.size(); i++) {
            if (event->Args[i].Type.IsMutable) {
                changed_args.emplace_back(i, DecodeNativeScriptValueFor(reader, event->Args[i].Type, storage));
            }
        }

        reader.verify_end();

        for (const auto& [index, value] : changed_args) {
            AssignNativeScriptValue(event->Args[index].Type, value, call.ArgsData[index + first_arg], *call.Accessor);
        }

        return stop_chain ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
    };

    if (!entity->IsGlobal()) {
        // FO_LTA_KEEP: The handlers have a mutex of their own, but until the new one is there nobody may end the entity,
        // or it would stay on an ended one
        entity->ValidateAccess();
    }

    entity->SubscribeEvent(event->Name, std::move(callback_data));
    return numeric_cast<uint64_t>(subscription);
}

void NativeScriptHost::UnsubscribeEvent(ptr<Entity> entity, int32_t event_id, uint64_t subscription)
{
    VerifyNotInHook("UnsubscribeEvent");

    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    entity->UnsubscribeEvent(entry.Event->Name, numeric_cast<uintptr_t>(subscription), make_ptr(this).as_uintptr());
}

FO_LTA_TRUSTED(ReceiverIsHeld, "c47e3f4d") auto NativeScriptHost::FireEvent(ptr<Entity> entity, int32_t event_id, const_span<uint8_t> args) -> NativeScriptFiredEvent
{
    VerifyNotInHook("FireEvent");

    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    const EntityEventDesc& event {*entry.Event};
    FO_VERIFY_AND_THROW(!event.Exported, "Only the engine can fire an exported event", entry.Owner, event.Name);
    size_t first_arg {entry.IsGlobal ? size_t {0} : size_t {1}};
    FO_VERIFY_AND_THROW(event.Args.size() + first_arg <= MAX_CALL_ARGS, "Native script event has too many arguments", entry.Owner, event.Name);

    NativeScriptValueStorage storage {_meta, &_scriptFuncs};
    data_reader reader {args};
    nptr<Entity> owner_slot {entity};
    small_vector<ptr<void>, MAX_CALL_ARGS> args_data {};

    if (!entry.IsGlobal) {
        args_data.emplace_back(make_ptr(owner_slot.get_pp()).void_cast());
    }

    for (const ArgDesc& arg : event.Args) {
        args_data.emplace_back(storage.Decode(reader, arg.Type));
    }

    reader.verify_end();

    FuncCallData call {.Accessor = GetNativeScriptDataAccessor()};
    call.ArgsData = const_span<ptr<void>> {args_data.data(), args_data.size()};

    // Handlers of an entity rely on the lock of the caller, and those of the engine take what they need themselves
    if (!entity->IsGlobal()) {
        entity->ValidateAccess();
    }

    // A handler may make the library give its last reference back, while the other handlers still need the entity
    auto entity_holder {entity.hold_ref()};
    ignore_unused(entity_holder);

    NativeScriptFiredEvent fired {};
    fired.Stopped = entity->FireEvent(event.Name, call) == Entity::EventResult::StopChain;

    // Entities a handler left in a mutable argument carry references the library adopts, as results do
    data_writer writer {fired.MutableArgs, VALUE_BUFFER_RESERVE};

    for (size_t i {0}; i < event.Args.size(); i++) {
        if (event.Args[i].Type.IsMutable) {
            EncodeNativeScriptValue(writer, args_data[i + first_arg], event.Args[i].Type, *call.Accessor, *_meta, true);
        }
    }

    return fired;
}

auto NativeScriptHost::CreateScriptFunc(string_view name, string_view signature, bool register_globally, shared_ptr<NativeScriptCallback> callback) -> ptr<const ScriptFuncDesc>
{
    VerifyNotInHook("CreateScriptFunc");

    FO_VERIFY_AND_THROW(!name.empty(), "Native script function name is empty");

    ComplexTypeDesc callback_type {ResolveCallbackSignature(signature)};
    const vector<ComplexTypeDesc>& callback_args {*callback_type.CallbackArgs};
    nptr<ScriptSystem> script_sys {register_globally ? nptr<ScriptSystem> {GetScriptSystem()} : nptr<ScriptSystem> {}};

    // Every thread looks functions up without a lock once the modules are initialized
    if (script_sys && script_sys->IsGlobalVarsFrozen()) {
        throw NativeScriptHostException("Native script function is registered globally after the script modules initialized", name);
    }

    hstring func_name {_meta->Hashes.to_hashed_string(name)};
    ptr<EngineMetadata> meta {_meta};
    nptr<BaseEngine> engine {_engine};

    shared_ptr<ScriptFuncDesc> func {safe_alloc::make_shared<ScriptFuncDesc>()};
    func->Name = func_name;
    func->Ret = callback_args.front();

    for (size_t i {1}; i < callback_args.size(); i++) {
        func->Args.emplace_back(ArgDesc {.Name = strex("arg{}", i - 1).str(), .Type = callback_args[i]});
    }

    func->AttributeChecker = [](string_view attribute) -> bool {
        ignore_unused(attribute);
        return false;
    };

    // The descriptor owns its call, so the call refers back to it without a reference that would keep it alive
    ptr<const ScriptFuncDesc> func_desc {func.get()};
    func->Call = [callback = std::move(callback), func_desc, meta, engine](FuncCallData& call) mutable {
        FO_VERIFY_AND_THROW(call.ArgsData.size() == func_desc->Args.size(), "Native script function argument count mismatch", func_desc->Name);

        vector<uint8_t> args {};
        data_writer writer {args, VALUE_BUFFER_RESERVE};

        for (size_t i {0}; i < func_desc->Args.size(); i++) {
            EncodeNativeScriptValue(writer, call.ArgsData[i], func_desc->Args[i].Type, *call.Accessor, *meta, false);
        }

        vector<uint8_t> result {};
        RunNativeScriptEntry(engine, "function", func_desc->Name, [&] { result = callback->Invoke(args); });

        if (IsTypeDefined(func_desc->Ret)) {
            FO_VERIFY_AND_THROW(call.RetData, "Native script function result has no storage", func_desc->Name);

            data_reader reader {result};
            NativeScriptValueStorage storage {meta, nullptr};
            DecodeNativeScriptValueInto(reader, func_desc->Ret, call.RetData.as_ptr(), *call.Accessor, storage);
            reader.verify_end();
        }
    };

    ptr<const ScriptFuncDesc> desc {_scriptFuncs.Add(std::move(func))};

    if (script_sys) {
        _scriptFuncs.Pin(desc);
        script_sys->AddGlobalScriptFunc(desc);
    }

    return desc;
}

auto NativeScriptHost::FindScriptFunc(string_view name, string_view signature) -> nptr<const ScriptFuncDesc>
{
    ComplexTypeDesc callback_type {ResolveCallbackSignature(signature)};
    const vector<ComplexTypeDesc>& callback_args {*callback_type.CallbackArgs};
    span<const ComplexTypeDesc> args {callback_args.data() + 1, callback_args.size() - 1};
    hstring func_name {_meta->Hashes.to_hashed_string(name)};

    // The registry matches a function without a result only through the lookup that takes no result type
    if (!IsTypeDefined(callback_args.front())) {
        return GetScriptSystem()->FindFunc(func_name, args);
    }

    return GetScriptSystem()->FindFunc(func_name, args, callback_args.front());
}

auto NativeScriptHost::CallScriptFunc(ptr<const ScriptFuncDesc> func, const_span<uint8_t> args) -> vector<uint8_t>
{
    VerifyNotInHook("CallScriptFunc");

    FO_VERIFY_AND_THROW(func->Call, "Native script function has no implementation", func->Name);
    FO_VERIFY_AND_THROW(func->Args.size() <= MAX_CALL_ARGS, "Native script function has too many arguments", func->Name);

    NativeScriptValueStorage storage {_meta, &_scriptFuncs};
    data_reader reader {args};
    small_vector<ptr<void>, MAX_CALL_ARGS> args_data {};

    for (const ArgDesc& arg : func->Args) {
        args_data.emplace_back(storage.Decode(reader, arg.Type));
    }

    reader.verify_end();

    FuncCallData call {.Accessor = GetNativeScriptDataAccessor()};
    call.ArgsData = const_span<ptr<void>> {args_data.data(), args_data.size()};

    if (IsTypeDefined(func->Ret)) {
        call.RetData = storage.MakeOutput(func->Ret);
    }

    func->Call(call);

    vector<uint8_t> result {};

    if (IsTypeDefined(func->Ret)) {
        data_writer writer {result, VALUE_BUFFER_RESERVE};
        EncodeNativeScriptValue(writer, call.RetData.as_ptr(), func->Ret, *call.Accessor, *_meta, true);
    }

    return result;
}

void NativeScriptHost::ReleaseScriptFunc(ptr<const ScriptFuncDesc> func)
{
    _scriptFuncs.Release(func);
}

void NativeScriptHost::AddInitFunc(ptr<const ScriptFuncDesc> func, int32_t priority)
{
    if (!_libraryInitializing) {
        throw NativeScriptHostException("Native script init function is added after the library initialized", func->Name);
    }
    if (!func->Args.empty() || IsTypeDefined(func->Ret)) {
        throw NativeScriptHostException("Native script init function must take no arguments and return nothing", func->Name);
    }

    // The engine runs its initializers later, so it keeps a share of the function the library may release meanwhile
    GetScriptSystem()->AddInitFunc(ScriptFunc<void> {unique_del_nptr<const ScriptFuncDesc> {_scriptFuncs.Share(func)}}, priority);
}

void NativeScriptHost::SendRemoteCall(int32_t remote_call_id, nptr<Entity> caller, const_span<uint8_t> args, int32_t audience)
{
    VerifyNotInHook("SendRemoteCall");

    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, false)};
    FO_VERIFY_AND_THROW(caller, "Native script remote call has no caller", entry.Name);
    FO_VERIFY_AND_THROW(audience == FO_NATIVE_REMOTE_CALL_OWNER || audience == FO_NATIVE_REMOTE_CALL_OBSERVERS, "Native script remote call audience is unknown", entry.Name, audience);

    RemoteCallAudience engine_audience {audience == FO_NATIVE_REMOTE_CALL_OBSERVERS ? RemoteCallAudience::Observers : RemoteCallAudience::Owner};

    if (HasValueRefTypeArgs(*entry.Call)) {
        vector<uint8_t> data {LibraryToRemoteArgs(*entry.Call, args, _meta)};

        GetEngine()->SendRemoteCall(entry.Call->Name, caller.as_ptr(), data, engine_audience);
    }
    else {
        GetEngine()->SendRemoteCall(entry.Call->Name, caller.as_ptr(), args, engine_audience);
    }
}

void NativeScriptHost::BindRemoteCall(int32_t remote_call_id, shared_ptr<NativeScriptCallback> callback)
{
    VerifyNotInHook("BindRemoteCall");

    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, true)};

    // Every thread looks handlers up without a lock once the modules are initialized
    if (GetScriptSystem()->IsGlobalVarsFrozen()) {
        throw NativeScriptHostException("Native script remote call handler is bound after the script modules initialized", entry.Name);
    }

    ptr<BaseEngine> engine {GetEngine()};
    ptr<const RemoteCallDesc> call {entry.Call};
    ptr<EngineMetadata> meta {_meta};

    // The server checks every inbound payload against its limits before any handler runs. The library decodes the
    // payload itself, so on a client the host checks the calls that declare limits, as the other backends' decoders do
    bool check_limits {_manifest.Role == "Client" && HasDeclaredLimits(*call)};

    auto handler {[callback = std::move(callback), engine, call, meta, check_limits](hstring name, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion> completion) mutable {
        // The completion token keeps the detached call accounted until the handler returns
        ignore_unused(completion);

        // A handler fails on whatever payload a peer sends, so the engine policy reports it, as for the other backends
        try {
            if (check_limits) {
                ValidateInboundRemoteCallData(*call, data, *meta, *engine->Settings);
            }

            vector<uint8_t> args {};
            data_writer writer {args, sizeof(uint64_t) + data.size()};
            writer.write<uint64_t>(numeric_cast<uint64_t>(caller.as_uintptr()));

            if (HasValueRefTypeArgs(*call)) {
                writer.write_byte_vector(RemoteToLibraryArgs(*call, data, meta));
            }
            else {
                writer.write_bytes(data);
            }

            RunNativeScriptEntry(engine, "remote call", name, [&] { (void)callback->Invoke(args); });
        }
        catch (const std::exception& ex) {
            engine->ReportRemoteCallHandlerFault(name, caller, ex);
        }
    }};

    GetEngine()->SetRemoteCallHandler(entry.Call->Name, std::move(handler), BaseEngine::RemoteCallHandlerMode::OverrideFallback);
}

void NativeScriptHost::VerifyRemoteCallHandlers()
{
    // Only a server and a client exchange remote calls
    if (_manifest.Role != "Server" && _manifest.Role != "Client") {
        return;
    }

    ptr<BaseEngine> engine {GetEngine()};

    for (const NativeScriptManifestRemoteCall& entry : _manifest.RemoteCalls) {
        if (entry.Inbound && ResourceExtensions::IsNativeScriptModule(entry.Call->SubsystemHint) && !engine->HasRemoteCallHandler(entry.Call->Name)) {
            throw NativeScriptHostException("Remote call declared in a native module has no handler in the library", entry.Name, entry.Call->SubsystemHint, _manifest.Role);
        }
    }
}

void NativeScriptHost::LoopbackRemoteCall(int32_t remote_call_id, nptr<Entity> caller, const_span<uint8_t> args)
{
    VerifyNotInHook("LoopbackRemoteCall");

    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, true)};

    // The handler may keep reading the payload, so it gets its own copy rather than the library buffer
    vector<uint8_t> data {HasValueRefTypeArgs(*entry.Call) ? LibraryToRemoteArgs(*entry.Call, args, _meta) : vector<uint8_t> {args.begin(), args.end()}};

    ValidateEntityAccess(caller);

    // The handler may make the library give its last reference back, while a report of its failure still names the caller
    auto caller_holder {caller.try_hold_ref()};
    ignore_unused(caller_holder);

    GetEngine()->HandleInboundRemoteCall(entry.Call->Name, caller, data);
}

auto NativeScriptHost::GetSetting(int32_t setting_id) const -> string
{
    const NativeScriptManifestSetting& entry {ResolveSetting(setting_id)};
    FO_VERIFY_AND_THROW(_settings, "Native script settings are not available", entry.Name);

    return _settings->GetRuntimeSetting(entry.Name);
}

void NativeScriptHost::SetHook(shared_ptr<NativeScriptHook> hook)
{
    int32_t hook_id {hook->GetId()};
    const auto& catalog {GetNativeScriptHooks()};
    auto desc {std::ranges::find_if(catalog, [hook_id](const NativeScriptHookDesc& entry) { return entry.Id == hook_id; })};
    FO_VERIFY_AND_THROW(desc != catalog.end(), "Native script hook is not in the engine catalog", hook_id);
    FO_VERIFY_AND_THROW(_libraryInitializing, "Native script hooks are claimed only while the library initializes", desc->Name);
    FO_VERIFY_AND_THROW(desc->Role == _manifest.Role, "Native script hook belongs to another role", desc->Name, desc->Role, _manifest.Role);

    shared_ptr<NativeScriptHook>& slot {_hooks.at(numeric_cast<size_t>(hook_id))};
    FO_VERIFY_AND_THROW(!slot, "Native script hook is already claimed", desc->Name);

    slot = std::move(hook);
}

auto NativeScriptHost::MakeCallback(FONativeCallback func, nptr<void> context, FONativeContextRelease release) const -> shared_ptr<NativeScriptCallback>
{
    // The context belongs to the host from the call on, so even a rejected callback hands it back
    if (func == nullptr) {
        if (release != nullptr) {
            release(context.get());
        }

        throw NativeScriptHostException("Native script callback function is null");
    }

    return safe_alloc::make_shared<NativeScriptCallback>(func, context, release, _alive);
}

auto NativeScriptHost::MakeHook(int32_t hook_id, FONativeHookCallback func, nptr<void> context, FONativeContextRelease release) const -> shared_ptr<NativeScriptHook>
{
    // The context belongs to the host from the call on, so even a rejected hook hands it back
    if (func == nullptr) {
        if (release != nullptr) {
            release(context.get());
        }

        throw NativeScriptHostException("Native script hook function is null", hook_id);
    }

    return safe_alloc::make_shared<NativeScriptHook>(hook_id, func, context, release, _alive);
}

auto NativeScriptHost::GetEngine() -> ptr<BaseEngine>
{
    FO_VERIFY_AND_THROW(_engine, "Native script library has no engine instance", _manifest.Role);
    return _engine.as_ptr();
}

auto NativeScriptHost::GetScriptSystem() -> ptr<ScriptSystem>
{
    FO_VERIFY_AND_THROW(_scriptSys, "Native script library has no script system", _manifest.Role);
    return _scriptSys.as_ptr();
}

auto NativeScriptHost::ResolveEntityType(int32_t entity_type_id) const -> const NativeScriptManifestEntity&
{
    FO_VERIFY_AND_THROW(entity_type_id >= 0 && numeric_cast<size_t>(entity_type_id) < _manifest.Entities.size(), "Native script entity type id is out of range", entity_type_id);

    const NativeScriptManifestEntity& entry {_manifest.Entities[numeric_cast<size_t>(entity_type_id)]};
    FO_VERIFY_AND_THROW(entry.HasProtos, "Native script entity type has no prototypes", entry.Name);

    return entry;
}

auto NativeScriptHost::ResolveHolderEntry(ptr<const Entity> holder, int32_t holder_entry_id) const -> const NativeScriptManifestHolderEntry&
{
    FO_VERIFY_AND_THROW(holder_entry_id >= 0 && numeric_cast<size_t>(holder_entry_id) < _manifest.HolderEntries.size(), "Native script holder entry id is out of range", holder_entry_id);

    const NativeScriptManifestHolderEntry& entry {_manifest.HolderEntries[numeric_cast<size_t>(holder_entry_id)]};
    FO_VERIFY_AND_THROW(holder->GetTypeName().as_str() == entry.Owner, "Native script holder entry does not belong to the entity", entry.Owner, entry.Name, holder->GetTypeName());

    return entry;
}

auto NativeScriptHost::ResolveProperty(ptr<const Entity> entity, int32_t property_id) const -> const NativeScriptManifestProperty&
{
    FO_VERIFY_AND_THROW(property_id >= 0 && numeric_cast<size_t>(property_id) < _manifest.Properties.size(), "Native script property id is out of range", property_id);

    const NativeScriptManifestProperty& entry {_manifest.Properties[numeric_cast<size_t>(property_id)]};
    FO_VERIFY_AND_THROW(entity->GetProperties()->GetRegistrar() == entry.Prop->GetRegistrar(), "Native script property does not belong to the entity", entry.Owner, entry.Name, entity->GetTypeName());

    return entry;
}

auto NativeScriptHost::ResolvePlainProperty(ptr<const Entity> entity, int32_t property_id, size_t size) const -> const NativeScriptManifestProperty&
{
    const NativeScriptManifestProperty& entry {ResolveProperty(entity, property_id)};
    FO_VERIFY_AND_THROW(entry.PlainSize != 0, "Native script property is not plain data", entry.Owner, entry.Name);
    FO_VERIFY_AND_THROW(size == entry.PlainSize, "Native script plain property size mismatch", entry.Owner, entry.Name, size, entry.PlainSize);

    return entry;
}

auto NativeScriptHost::ResolvePlainRead(ptr<const Entity> entity, int32_t property_id) const -> ptr<const Property>
{
    FO_VERIFY_AND_THROW(property_id >= 0 && numeric_cast<size_t>(property_id) < _plainReads.size(), "Native script property id is out of range", property_id);

    const auto& [prop, size] {_plainReads[numeric_cast<size_t>(property_id)]};

    if (!prop || prop->GetRegistrar() != entity->GetProperties()->GetRegistrar()) {
        // The manifest entry names the refused property
        const NativeScriptManifestProperty& entry {ResolveProperty(entity, property_id)};
        throw NativeScriptHostException("Native script property is not plain data", entry.Owner, entry.Name);
    }

    return prop.as_ptr();
}

auto NativeScriptHost::ResolveCallbackProperty(int32_t property_id) const -> const NativeScriptManifestProperty&
{
    FO_VERIFY_AND_THROW(property_id >= 0 && numeric_cast<size_t>(property_id) < _manifest.Properties.size(), "Native script property id is out of range", property_id);

    const NativeScriptManifestProperty& entry {_manifest.Properties[numeric_cast<size_t>(property_id)]};
    FO_VERIFY_AND_THROW(_libraryInitializing, "Native script property callbacks join only while the library initializes", entry.Owner, entry.Name);

    return entry;
}

auto NativeScriptHost::ResolveMethod(int32_t method_id) const -> const NativeScriptManifestMethod&
{
    FO_VERIFY_AND_THROW(method_id >= 0 && numeric_cast<size_t>(method_id) < _manifest.Methods.size(), "Native script method id is out of range", method_id);

    return _manifest.Methods[numeric_cast<size_t>(method_id)];
}

auto NativeScriptHost::ResolveRefType(int32_t ref_type_id) const -> const NativeScriptManifestRefType&
{
    FO_VERIFY_AND_THROW(ref_type_id >= 0 && numeric_cast<size_t>(ref_type_id) < _manifest.RefTypes.size(), "Native script RefType id is out of range", ref_type_id);

    return _manifest.RefTypes[numeric_cast<size_t>(ref_type_id)];
}

auto NativeScriptHost::ResolveEvent(ptr<const Entity> entity, int32_t event_id) const -> const NativeScriptManifestEvent&
{
    FO_VERIFY_AND_THROW(event_id >= 0 && numeric_cast<size_t>(event_id) < _manifest.Events.size(), "Native script event id is out of range", event_id);

    const NativeScriptManifestEvent& entry {_manifest.Events[numeric_cast<size_t>(event_id)]};
    FO_VERIFY_AND_THROW(entity->GetTypeName().as_str() == entry.Owner, "Native script event does not belong to the entity", entry.Owner, entry.Event->Name, entity->GetTypeName());

    return entry;
}

// A retired token must stay inert even when the allocator reuses the callback's address
auto NativeScriptHost::AllocateEventSubscription() -> uintptr_t
{
    uintptr_t previous {_lastEventSubscription.load(std::memory_order_relaxed)};

    for (;;) {
        uintptr_t next {checked_add(previous, uintptr_t {1})};

        if (_lastEventSubscription.compare_exchange_weak(previous, next, std::memory_order_relaxed)) {
            return next;
        }
    }
}

auto NativeScriptHost::ResolveSetting(int32_t setting_id) const -> const NativeScriptManifestSetting&
{
    FO_VERIFY_AND_THROW(setting_id >= 0 && numeric_cast<size_t>(setting_id) < _manifest.Settings.size(), "Native script setting id is out of range", setting_id);

    return _manifest.Settings[numeric_cast<size_t>(setting_id)];
}

auto NativeScriptHost::ResolveRemoteCall(int32_t remote_call_id, bool inbound) const -> const NativeScriptManifestRemoteCall&
{
    FO_VERIFY_AND_THROW(remote_call_id >= 0 && numeric_cast<size_t>(remote_call_id) < _manifest.RemoteCalls.size(), "Native script remote call id is out of range", remote_call_id);

    const NativeScriptManifestRemoteCall& entry {_manifest.RemoteCalls[numeric_cast<size_t>(remote_call_id)]};
    FO_VERIFY_AND_THROW(entry.Inbound == inbound, "Native script remote call goes the other way for this role", entry.Name, inbound ? "inbound" : "outbound");

    return entry;
}

auto NativeScriptHost::ResolveCallbackSignature(string_view signature) const -> ComplexTypeDesc
{
    ComplexTypeDesc type {_meta->ResolveComplexType(signature)};
    FO_VERIFY_AND_THROW(type.Kind == ComplexTypeKind::Callback && type.CallbackArgs && !type.CallbackArgs->empty(), "Native script function signature is not a callback type", signature);
    FO_VERIFY_AND_THROW(IsNativeScriptAbiType(type, true), "Native script function signature does not cross the library boundary", signature);

    return type;
}

static auto ToEntityHandle(nptr<const Entity> entity) noexcept -> FONativeEntity
{
    return reinterpret_cast<FONativeEntity>(entity.as_uintptr());
}

// Reserves the whole encoding first, so nothing throws once the references are handed over
static auto EncodeAdoptedEntities(const vector<ptr<const Entity>>& entities) -> vector<uint8_t>
{
    vector<uint8_t> result {};
    data_writer writer {result, sizeof(int32_t) + entities.size() * sizeof(uint64_t)};
    writer.write<int32_t>(numeric_cast<int32_t>(entities.size()));

    for (ptr<const Entity> entity : entities) {
        writer.write<uint64_t>(numeric_cast<uint64_t>(HandOverEntityRef(entity.hold_ref()).as_uintptr()));
    }

    return result;
}

static auto FromEntityHandle(FONativeEntity handle) noexcept -> nptr<Entity>
{
    return reinterpret_cast<Entity*>(handle);
}

static auto FromRefObjectHandle(FONativeRefObject handle) noexcept -> nptr<void>
{
    return static_cast<void*>(handle);
}

static auto RequireEntity(FONativeEntity handle) -> ptr<Entity>
{
    nptr<Entity> entity {FromEntityHandle(handle)};
    FO_VERIFY_AND_THROW(entity, "Native script entity handle is null");
    return entity.as_ptr();
}

// A library may keep a handle for as long as it wants, also when the game has destroyed the entity
static auto RequireLivingEntity(FONativeEntity handle) -> ptr<Entity>
{
    ptr<Entity> entity {RequireEntity(handle)};
    FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Native script entity is destroyed", entity->GetTypeName(), entity->GetId());
    return entity;
}

static auto ToBytes(FONativeBuffer buffer) -> const_span<uint8_t>
{
    FO_VERIFY_AND_THROW(buffer.Data != nullptr || buffer.Size == 0, "Native script buffer has no data");
    return {buffer.Data, numeric_cast<size_t>(buffer.Size)};
}

static auto ToScriptFunc(FONativeScriptFunc func) -> ptr<const ScriptFuncDesc>
{
    nptr<const ScriptFuncDesc> desc {reinterpret_cast<const ScriptFuncDesc*>(func)};
    FO_VERIFY_AND_THROW(desc, "Native script function handle is null");
    return desc.as_ptr();
}

static auto ToText(FONativeBuffer buffer) -> string_view
{
    const_span<uint8_t> bytes {ToBytes(buffer)};

    if (bytes.empty()) {
        return {};
    }

    return {make_ptr(bytes.data()).reinterpret_as<const char>().get(), bytes.size()};
}

static void CheckSink(const FONativeSink* sink)
{
    FO_VERIFY_AND_THROW(sink != nullptr && sink->Reserve != nullptr, "Native script result sink is missing");
}

// A library reserves no storage only when out of memory, for which the engine builds no rollback
static void WriteSink(FONativeSink* sink, const_span<uint8_t> bytes)
{
    CheckSink(sink);

    uint8_t* destination {sink->Reserve(sink->Context, numeric_cast<uint64_t>(bytes.size()))};

    if (!bytes.empty()) {
        FO_VERIFY_AND_THROW(destination != nullptr, "Native script result sink returned no storage", bytes.size());
        memory::copy(destination, bytes.data(), bytes.size());
    }
}

static auto ResolveHost(void* host) -> ptr<NativeScriptHost>
{
    FO_STRONG_ASSERT(host != nullptr, "Native script host pointer is null");
    return static_cast<NativeScriptHost*>(host);
}

template<typename Fn>
static auto GuardHostCall(void* host, const Fn& fn) noexcept -> int32_t
{
    ptr<NativeScriptHost> host_ptr {ResolveHost(host)};

    try {
        fn(host_ptr);
        return FO_NATIVE_SCRIPT_OK;
    }
    catch (const std::exception& ex) {
        safe_call([&] { host_ptr->SetLastError(ex.what()); });
        return FO_NATIVE_SCRIPT_ERROR;
    }
}

static auto HostGetLastError(void* host, FONativeSink* message) noexcept -> int32_t
{
    ptr<NativeScriptHost> host_ptr {ResolveHost(host)};

    try {
        string text {host_ptr->TakeLastError()};
        WriteSink(message, {make_ptr(text.data()).reinterpret_as<const uint8_t>().get(), text.size()});
        return FO_NATIVE_SCRIPT_OK;
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
        return FO_NATIVE_SCRIPT_ERROR;
    }
}

static void HostLog(void* host, FONativeBuffer message) noexcept
{
    (void)GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->Log(ToText(message)); });
}

static auto HostToHash(void* host, FONativeBuffer text) noexcept -> uint64_t
{
    uint64_t hash {0};
    (void)GuardHostCall(host, [&](ptr<NativeScriptHost> self) { hash = self->ToHash(ToText(text)); });
    return hash;
}

static auto HostResolveHash(void* host, uint64_t hash, FONativeSink* text) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        string name {self->ResolveHash(hash)};
        WriteSink(text, {make_ptr(name.data()).reinterpret_as<const uint8_t>().get(), name.size()});
    });
}

static auto HostGetGlobalEntity(void* host, FONativeEntity* entity) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(entity != nullptr, "Native script global entity output is null");
        *entity = ToEntityHandle(self->AcquireGlobalEntity());
    });
}

static void HostAddEntityRef(void* host, FONativeEntity entity) noexcept
{
    ignore_unused(host);

    (void)HandOverEntityRef(FromEntityHandle(entity).try_hold_ref());
}

static void HostReleaseEntityRef(void* host, FONativeEntity entity) noexcept
{
    ignore_unused(host);

    (void)TakeOverEntityRef(FromEntityHandle(entity));
}

static auto HostGetEntityInfo(void* host, FONativeEntity entity, FONativeEntityInfo* info) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(info != nullptr, "Native script entity info output is null");
        *info = self->GetEntityInfo(RequireEntity(entity));
    });
}

static auto HostGetEntityName(void* host, FONativeEntity entity, FONativeSink* name) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        string text {self->GetEntityName(RequireEntity(entity))};
        WriteSink(name, {make_ptr(text.data()).reinterpret_as<const uint8_t>().get(), text.size()});
    });
}

static auto HostGetProto(void* host, int32_t entity_type_id, uint64_t proto_id, FONativeEntity* proto) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(proto != nullptr, "Native script prototype output is null");
        *proto = ToEntityHandle(self->GetProto(entity_type_id, proto_id));
    });
}

static auto HostGetProtos(void* host, int32_t entity_type_id, FONativeSink* protos) noexcept -> int32_t
{
    // The sink is checked before the references are handed out, as for a method result
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(protos);
        WriteSink(protos, self->GetProtos(entity_type_id));
    });
}

static auto HostGetInnerEntities(void* host, FONativeEntity holder, int32_t holder_entry_id, FONativeSink* entities) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(entities);
        WriteSink(entities, self->GetInnerEntities(RequireLivingEntity(holder), holder_entry_id));
    });
}

static auto HostGetInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t id, FONativeEntity* entity) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(entity != nullptr, "Native script inner entity output is null");
        *entity = ToEntityHandle(self->GetInnerEntity(RequireLivingEntity(holder), holder_entry_id, id));
    });
}

static auto HostCreateInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t proto_id, FONativeEntity* entity) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(entity != nullptr, "Native script inner entity output is null");
        *entity = ToEntityHandle(self->CreateInnerEntity(RequireLivingEntity(holder), holder_entry_id, proto_id));
    });
}

static auto HostGetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(result);

        vector<uint8_t> value {self->GetProperty(RequireLivingEntity(entity), property_id)};
        WriteSink(result, value);
    });
}

static auto HostSetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeBuffer value) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->SetProperty(RequireLivingEntity(entity), property_id, ToBytes(value)); });
}

static auto HostGetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, void* data, uint64_t size) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(data != nullptr, "Native script plain property output is null");
        self->GetPlainProperty(RequireLivingEntity(entity), property_id, {static_cast<uint8_t*>(data), numeric_cast<size_t>(size)});
    });
}

static auto HostGetPlainProperties(void* host, FONativeEntity entity, const int32_t* property_ids, int32_t count, void* data, uint64_t size) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(property_ids != nullptr && count > 0, "Native script plain properties list is empty");
        FO_VERIFY_AND_THROW(data != nullptr, "Native script plain properties output is null");
        self->GetPlainProperties(RequireLivingEntity(entity), {property_ids, numeric_cast<size_t>(count)}, {static_cast<uint8_t*>(data), numeric_cast<size_t>(size)});
    });
}

static auto HostSetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, const void* data, uint64_t size) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(data != nullptr, "Native script plain property value is null");
        self->SetPlainProperty(RequireLivingEntity(entity), property_id, {static_cast<const uint8_t*>(data), numeric_cast<size_t>(size)});
    });
}

static auto HostSetPropertyGetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        self->SetPropertyGetter(property_id, std::move(record));
    });
}

static auto HostAddPropertySetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        self->AddPropertySetter(property_id, std::move(record));
    });
}

static auto HostAddPropertyPostSetter(void* host, int32_t property_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        self->AddPropertyPostSetter(property_id, std::move(record));
    });
}

static auto HostCallMethod(void* host, int32_t method_id, FONativeEntity self_entity, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t
{
    // The sink is checked first: a call writes its results and hands out entity references before they reach it
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(result);

        vector<uint8_t> output {self->CallMethod(method_id, FromEntityHandle(self_entity), ToBytes(args))};
        WriteSink(result, output);
    });
}

// Reference counting has no error channel, so a failure, such as a foreign type id, goes to the exception report
static void HostAddRefObjectRef(void* host, int32_t ref_type_id, FONativeRefObject object) noexcept
{
    if (nptr<void> target {FromRefObjectHandle(object)}; target) {
        safe_call([&] { ResolveHost(host)->AddRefObjectRef(ref_type_id, target.as_ptr()); });
    }
}

static void HostReleaseRefObjectRef(void* host, int32_t ref_type_id, FONativeRefObject object) noexcept
{
    if (nptr<void> target {FromRefObjectHandle(object)}; target) {
        safe_call([&] { ResolveHost(host)->ReleaseRefObjectRef(ref_type_id, target.as_ptr()); });
    }
}

static auto HostCreateRefObject(void* host, int32_t ref_type_id, FONativeRefObject* object) noexcept -> int32_t
{
    // The output is checked first, so a created object always reaches the library
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(object != nullptr, "Native script object output is null");
        *object = reinterpret_cast<FONativeRefObject>(self->CreateRefObject(ref_type_id).as_uintptr());
    });
}

static auto HostCallRefObjectMethod(void* host, int32_t method_id, FONativeRefObject self_object, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(result);

        vector<uint8_t> output {self->CallRefObjectMethod(method_id, FromRefObjectHandle(self_object), ToBytes(args))};
        WriteSink(result, output);
    });
}

static auto HostSubscribeEvent(void* host, FONativeEntity entity, int32_t event_id, int32_t priority, int32_t has_result, FONativeCallback callback, void* context, FONativeContextRelease release, uint64_t* subscription) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        FO_VERIFY_AND_THROW(subscription != nullptr, "Native script subscription output is null");
        *subscription = self->SubscribeEvent(RequireLivingEntity(entity), event_id, priority, has_result != 0, std::move(record));
    });
}

static auto HostUnsubscribeEvent(void* host, FONativeEntity entity, int32_t event_id, uint64_t subscription) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->UnsubscribeEvent(RequireEntity(entity), event_id, subscription); });
}

static auto HostFireEvent(void* host, FONativeEntity entity, int32_t event_id, FONativeBuffer args, int32_t* stopped, FONativeSink* mutable_args) noexcept -> int32_t
{
    // The sink is checked first: handlers run and hand out entity references before the arguments reach it
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(mutable_args);

        NativeScriptFiredEvent fired {self->FireEvent(RequireLivingEntity(entity), event_id, ToBytes(args))};
        WriteSink(mutable_args, fired.MutableArgs);

        if (stopped != nullptr) {
            *stopped = fired.Stopped ? 1 : 0;
        }
    });
}

static auto HostCreateScriptFunc(void* host, FONativeBuffer name, FONativeBuffer signature, int32_t register_globally, FONativeCallback callback, void* context, FONativeContextRelease release, FONativeScriptFunc* func) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        FO_VERIFY_AND_THROW(func != nullptr, "Native script function output is null");
        ptr<const ScriptFuncDesc> desc {self->CreateScriptFunc(ToText(name), ToText(signature), register_globally != 0, std::move(record))};
        *func = reinterpret_cast<FONativeScriptFunc>(desc.as_uintptr());
    });
}

static auto HostFindScriptFunc(void* host, FONativeBuffer name, FONativeBuffer signature, FONativeScriptFunc* func) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(func != nullptr, "Native script function output is null");
        nptr<const ScriptFuncDesc> desc {self->FindScriptFunc(ToText(name), ToText(signature))};
        *func = reinterpret_cast<FONativeScriptFunc>(desc.as_uintptr());
    });
}

static auto HostCallScriptFunc(void* host, FONativeScriptFunc func, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        ptr<const ScriptFuncDesc> desc {ToScriptFunc(func)};
        CheckSink(result);

        vector<uint8_t> output {self->CallScriptFunc(desc, ToBytes(args))};
        WriteSink(result, output);
    });
}

// A release runs from library destructors, which take no failure back, so a wrong handle is reported here
static void HostReleaseScriptFunc(void* host, FONativeScriptFunc func) noexcept
{
    ptr<NativeScriptHost> host_ptr {ResolveHost(host)};

    try {
        host_ptr->ReleaseScriptFunc(ToScriptFunc(func));
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
}

static auto HostAddInitFunc(void* host, FONativeScriptFunc func, int32_t priority) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->AddInitFunc(ToScriptFunc(func), priority); });
}

static auto HostSendRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args, int32_t audience) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->SendRemoteCall(remote_call_id, FromEntityHandle(caller), ToBytes(args), audience); });
}

static auto HostBindRemoteCall(void* host, int32_t remote_call_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeCallback(callback, context, release)};
        self->BindRemoteCall(remote_call_id, std::move(record));
    });
}

static auto HostLoopbackRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->LoopbackRemoteCall(remote_call_id, FromEntityHandle(caller), ToBytes(args)); });
}

static auto HostGetSetting(void* host, int32_t setting_id, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        string value {self->GetSetting(setting_id)};
        WriteSink(result, {make_ptr(value.data()).reinterpret_as<const uint8_t>().get(), value.size()});
    });
}

static auto HostSetHook(void* host, int32_t hook_id, FONativeHookCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        auto record {self->MakeHook(hook_id, callback, context, release)};
        self->SetHook(std::move(record));
    });
}

static void VerifyNotInHook(string_view operation)
{
    if (CurrentHookArgs) {
        throw NativeScriptHostException("Native script hook may only read engine state", operation);
    }
}

static void RunNativeScriptEntry(nptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, const function<void()>& body)
{
    FO_TRACE_ZONE(Script);

    // The baker library runs without an engine, so its callbacks have no context to enter
    if (!engine) {
        body();
        return;
    }

    time_meter run_time {};
    timespan lock_wait_duration {engine->RunScriptContext(body)};
    ReportNativeScriptOverrun(engine.as_ptr(), entry_kind, entry_name, run_time.get_duration(), lock_wait_duration);
}

// The same two measurements the other backends report, so a log reads alike for every backend; a run that throws is
// reported by its exception instead
static void ReportNativeScriptOverrun(ptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, timespan total_duration, timespan lock_wait_duration)
{
    timespan overrun_time {std::chrono::milliseconds(engine->Settings->Script.OverrunReportMs)};

    if (!overrun_time || is_run_in_debugger() || engine->IsStartingUp()) {
        return;
    }

    timespan execution_duration {total_duration >= lock_wait_duration ? total_duration - lock_wait_duration : timespan::zero};
    bool execution_overrun {execution_duration >= overrun_time};
    bool lock_wait_overrun {lock_wait_duration >= overrun_time};

    if (!execution_overrun && !lock_wait_overrun) {
        return;
    }

    if constexpr (!FO_DEBUG) {
        string entry {strex("native {} {}", entry_kind, entry_name).str()};
        engine->RegisterScriptOverrun(entry, execution_duration, lock_wait_duration);

        if (execution_overrun) {
            logging::write("Script execution overrun: {} (execution: {}, lock wait: {}, total: {})", entry, execution_duration, lock_wait_duration, total_duration);
        }
        if (lock_wait_overrun) {
            logging::write("Script lock wait overrun: {} (lock wait: {}, execution: {}, total: {})", entry, lock_wait_duration, execution_duration, total_duration);
        }
    }
}

static auto ReadPropertyRawData(ptr<Entity> entity, ptr<const Property> prop) -> PropertyRawData
{
    PropertyRawData prop_data {};

    if (prop->IsVirtual()) {
        auto getter {prop->GetGetter()};
        FO_VERIFY_AND_THROW(*getter, "Native script property getter is not set", prop->GetName());
        prop_data = prop->CallGetter(entity);
    }
    else {
        auto props {entity->GetProperties()};
        props->ValidateForRawData(prop);
        prop_data.Pass(props->GetRawData(prop));
    }

    return prop_data;
}

// The raw bytes of a plain value of the entity, which is locked and validated and owns the property. A stored value
// is read in place, because hooks read several plain properties of every map item on each step
static void ReadPlainValue(ptr<Entity> entity, ptr<const Property> prop, span<uint8_t> data)
{
    auto copy_value {[prop, data](const_span<uint8_t> raw_bytes) {
        if (raw_bytes.empty()) {
            // An unset nullable reference reads as the zero hash
            FO_VERIFY_AND_THROW(prop->IsNullable(), "Native script plain property has no data", prop->GetName());
            memory::fill(make_ptr(data.data()), 0, data.size());
            return;
        }

        FO_VERIFY_AND_THROW(raw_bytes.size() == data.size(), "Native script plain property size mismatch", prop->GetName(), raw_bytes.size());
        memory::copy(make_ptr(data.data()), make_ptr(raw_bytes.data()), data.size());
    }};

    if (prop->IsVirtual()) {
        PropertyRawData raw_data {ReadPropertyRawData(entity, prop)};
        copy_value({raw_data.GetPtrAs<uint8_t>().get(), raw_data.GetSize()});
        return;
    }

    copy_value(entity->GetProperties()->GetRawData(prop));
}

// The entity of a callback is borrowed for the call; a setter also passes the incoming value
static auto MakePropertyCallbackArgs(nptr<const Entity> entity, const_span<uint8_t> value) -> vector<uint8_t>
{
    vector<uint8_t> args {};
    data_writer writer {args, sizeof(uint64_t) + value.size()};
    writer.write<uint64_t>(numeric_cast<uint64_t>(entity.as_uintptr()));
    writer.write_bytes(value);
    return args;
}

static auto EncodePropertyValue(ptr<const Property> prop, const_span<uint8_t> raw_data, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>
{
    // A string and a plain array are a count before the stored bytes, so the buffer grows once
    vector<uint8_t> result {};
    data_writer writer {result, sizeof(int32_t) + raw_data.size()};
    WriteNativeScriptPropertyValue(writer, prop, raw_data, hashes, names);
    return result;
}

static auto DecodePropertyValue(ptr<const Property> prop, const_span<uint8_t> value, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>
{
    data_reader reader {value};
    vector<uint8_t> raw_data {ReadNativeScriptPropertyValue(reader, prop, hashes, names)};
    reader.verify_end();
    return raw_data;
}

static auto HasValueRefTypeArgs(const RemoteCallDesc& call) noexcept -> bool
{
    return std::ranges::any_of(call.Args, [](const ArgDesc& arg) { return arg.Type.BaseType.IsRefType; });
}

static auto HasDeclaredLimits(const RemoteCallDesc& call) noexcept -> bool
{
    auto is_set {[](const RemoteCallLimit& limit) noexcept { return limit.Value != 0 || !limit.SettingName.empty(); }};
    auto node_is_set {[&](const RemoteCallNodeLimits& node) noexcept { return is_set(node.MaxBytes) || is_set(node.MaxCount); }};

    return std::ranges::any_of(call.ArgLimits, [&](const RemoteCallArgLimits& limits) { return node_is_set(limits.Arg) || node_is_set(limits.Key) || node_is_set(limits.Value) || node_is_set(limits.Item); });
}

static auto LibraryToRemoteArgs(const RemoteCallDesc& call, const_span<uint8_t> args, ptr<EngineMetadata> meta) -> vector<uint8_t>
{
    NativeScriptValueStorage storage {meta, nullptr};
    data_reader reader {args};
    vector<uint8_t> data {};
    data_writer writer {data, args.size()};

    RemoteCallWireHooks hooks {
        .RefTypeToRaw = [](const BaseTypeDesc& type, ptr<void> value) -> vector<uint8_t> {
            nptr<DynamicRefTypeInstance> instance {NativeDataProvider::ReadTypedHandleSlot<DynamicRefTypeInstance>(value)};
            FO_VERIFY_AND_THROW(instance, "Native script remote call value is null", type.Name);
            const_span<uint8_t> raw_data {instance->GetSerializedRawData(type)};
            return vector<uint8_t> {raw_data.begin(), raw_data.end()};
        },
    };

    for (const ArgDesc& arg : call.Args) {
        ptr<void> value {storage.Decode(reader, arg.Type)};

        if (arg.Type.Kind == ComplexTypeKind::Simple) {
            RemoteCall::WriteSimple(writer, value, arg.Type.BaseType, hooks);
        }
        else if (arg.Type.Kind == ComplexTypeKind::Array) {
            auto array {value.reinterpret_as<NativeScriptArrayData>()};
            writer.write<int32_t>(numeric_cast<int32_t>(array->Elements.size()));

            for (ptr<void> element : array->Elements) {
                RemoteCall::WriteSimple(writer, element, arg.Type.BaseType, hooks);
            }
        }
        else if (arg.Type.Kind == ComplexTypeKind::Dict && arg.Type.KeyType.has_value()) {
            auto dict {value.reinterpret_as<NativeScriptDictData>()};
            writer.write<int32_t>(numeric_cast<int32_t>(dict->Entries.size()));

            for (const auto& [key, entry] : dict->Entries) {
                RemoteCall::WriteSimple(writer, key, *arg.Type.KeyType, hooks);
                RemoteCall::WriteSimple(writer, entry, arg.Type.BaseType, hooks);
            }
        }
        else {
            throw NativeScriptHostException("Native script remote call argument kind is not supported", call.Name, arg.Name);
        }
    }

    reader.verify_end();
    return data;
}

static auto RemoteToLibraryArgs(const RemoteCallDesc& call, const_span<uint8_t> data, ptr<EngineMetadata> meta) -> vector<uint8_t>
{
    RemoteCallReadStorage storage {};
    list<refcount_ptr<DynamicRefTypeInstance>> instances {};
    data_reader reader {data};
    vector<uint8_t> args {};
    data_writer writer {args, data.size()};

    RemoteCallWireHooks hooks {
        .RawToRefType = [&instances](const BaseTypeDesc& type, span<const uint8_t> raw_data) -> ptr<void> {
            FO_VERIFY_AND_THROW(type.RefType && type.RefType->FieldsRegistrar, "Native script remote call RefType has no fields", type.Name);
            auto& instance {instances.emplace_back(safe_alloc::make_refcounted<DynamicRefTypeInstance>(type.RefType->FieldsRegistrar))};
            instance->LoadFromRawData(type, raw_data);
            return make_ptr(instance.get_pp()).void_cast();
        },
    };

    for (const ArgDesc& arg : call.Args) {
        const BaseTypeDesc& type {arg.Type.BaseType};

        if (arg.Type.Kind == ComplexTypeKind::Simple) {
            EncodeNativeScriptSimpleValue(writer, RemoteCall::ReadSimple(reader, type, meta->Hashes, storage, hooks), type, *meta, false);
        }
        else if (arg.Type.Kind == ComplexTypeKind::Array) {
            int32_t count {reader.read<int32_t>()};
            FO_VERIFY_AND_THROW(count >= 0, "Native script remote call array length is negative", call.Name, arg.Name, count);
            reader.verify_payload_count(numeric_cast<size_t>(count), 1);
            writer.write<int32_t>(count);

            for (int32_t i {0}; i < count; i++) {
                EncodeNativeScriptSimpleValue(writer, RemoteCall::ReadSimple(reader, type, meta->Hashes, storage, hooks), type, *meta, false);
            }
        }
        else if (arg.Type.Kind == ComplexTypeKind::Dict && arg.Type.KeyType.has_value()) {
            int32_t count {reader.read<int32_t>()};
            FO_VERIFY_AND_THROW(count >= 0, "Native script remote call dictionary length is negative", call.Name, arg.Name, count);
            reader.verify_payload_count(numeric_cast<size_t>(count), 2);
            writer.write<int32_t>(count);

            for (int32_t i {0}; i < count; i++) {
                EncodeNativeScriptSimpleValue(writer, RemoteCall::ReadSimple(reader, *arg.Type.KeyType, meta->Hashes, storage, hooks), *arg.Type.KeyType, *meta, false);
                EncodeNativeScriptSimpleValue(writer, RemoteCall::ReadSimple(reader, type, meta->Hashes, storage, hooks), type, *meta, false);
            }
        }
        else {
            throw NativeScriptHostException("Native script remote call argument kind is not supported", call.Name, arg.Name);
        }
    }

    reader.verify_end();
    return args;
}

FO_END_NAMESPACE

#endif
