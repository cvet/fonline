// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptHost.h"

#if FO_NATIVE_SCRIPTING

#include "Entity.h"
#include "EntityProtos.h"
#include "PropertiesSerializer.h"
#include "ResourceDefaults.h"

FO_BEGIN_NAMESPACE

// Boundary values move into library storage right away, so their buffers grow to the value alone
static constexpr size_t VALUE_BUFFER_RESERVE {0};

// Handles at the C boundary are the addresses of engine objects this process handed to the library
static auto ToEntityHandle(nptr<const Entity> entity) noexcept -> FONativeEntity;
static auto EncodeAdoptedEntities(const vector<ptr<const Entity>>& entities) -> vector<uint8_t>;
static auto FromEntityHandle(FONativeEntity handle) noexcept -> nptr<Entity>;
static auto FromRefObjectHandle(FONativeRefObject handle) noexcept -> nptr<void>;
static auto RequireEntity(FONativeEntity handle) -> ptr<Entity>;
static auto ToBytes(FONativeBuffer buffer) -> const_span<uint8_t>;
static auto ToScriptFunc(FONativeScriptFunc func) -> ptr<ScriptFuncDesc>;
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
static auto HostSendRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args) noexcept -> int32_t;
static auto HostBindRemoteCall(void* host, int32_t remote_call_id, FONativeCallback callback, void* context, FONativeContextRelease release) noexcept -> int32_t;
static auto HostLoopbackRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args) noexcept -> int32_t;
static auto HostGetSetting(void* host, int32_t setting_id, FONativeSink* result) noexcept -> int32_t;

// Every library callback runs as a script entry: the server gives it a nested synchronization context, and the run
// is measured against NativeScript.OverrunReportTime the way the other backends measure theirs
static void RunNativeScriptEntry(nptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, const function<void()>& body);
static void ReportNativeScriptOverrun(ptr<BaseEngine> engine, string_view entry_kind, string_view entry_name, timespan total_duration, timespan lock_wait_duration);

// Property values: plain data, strings and plain arrays map onto the wire directly, the rest through AnyData
static auto ReadPropertyRawData(ptr<Entity> entity, ptr<const Property> prop) -> PropertyRawData;
static auto MakePropertyCallbackArgs(nptr<const Entity> entity, const_span<uint8_t> value) -> vector<uint8_t>;
static auto EncodePropertyValue(ptr<const Property> prop, const_span<uint8_t> raw_data, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>;
static auto DecodePropertyValue(ptr<const Property> prop, const_span<uint8_t> value, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>;
static auto IsPlainWireArray(ptr<const Property> prop) noexcept -> bool;
static void VerifyPlainWireHashes(const_span<uint8_t> data, const BaseTypeDesc& type, const hash_resolver& hashes);
static void WriteAnyValue(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyValue(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value;
static void WriteAnyArray(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyArray(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Array;
static void WriteAnyKey(data_writer& writer, string_view key, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names);
static auto ReadAnyKey(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> string;
static void WriteWirePrimitive(data_writer& writer, const BaseTypeDesc& type, const AnyData::Value& value);
static auto ReadWirePrimitive(data_reader& reader, const BaseTypeDesc& type) -> AnyData::Value;
static void WriteWireInteger(data_writer& writer, size_t size, bool is_signed, int64_t value);
static auto ReadWireInteger(data_reader& reader, size_t size, bool is_signed) -> int64_t;
static auto ResolveHashName(const hash_resolver& hashes, hstring::hash_t hash) -> string;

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
}

NativeScriptHost::~NativeScriptHost()
{
    // Engine-held copies of library callbacks may outlive the host; they refuse to run from here on
    _alive->store(false, std::memory_order_release);
}

void NativeScriptHost::SetLastError(string message)
{
    std::scoped_lock locker {_lastErrorsLocker};

    _lastErrors[std::this_thread::get_id()] = std::move(message);
}

auto NativeScriptHost::TakeLastError() -> string
{
    std::scoped_lock locker {_lastErrorsLocker};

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
    return ResolveHashName(_meta->Hashes, hash);
}

auto NativeScriptHost::AcquireGlobalEntity() -> ptr<Entity>
{
    ptr<BaseEngine> engine {GetEngine()};
    engine->AddRef();
    return engine;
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

    if (proto) {
        proto->AddRef();
    }

    return proto;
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

auto NativeScriptHost::GetInnerEntities(ptr<Entity> holder, int32_t holder_entry_id) const -> vector<uint8_t>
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

auto NativeScriptHost::GetInnerEntity(ptr<Entity> holder, int32_t holder_entry_id, uint64_t id) const -> nptr<Entity>
{
    const NativeScriptManifestHolderEntry& entry {ResolveHolderEntry(holder, holder_entry_id)};
    holder->ValidateAccess();

    ident_t entity_id {std::bit_cast<int64_t>(id)};

    if (auto inner {holder->GetInnerEntities(entry.Entry)}; inner) {
        for (auto& entity : *inner) {
            if (entity->GetId() == entity_id) {
                FO_VERIFY_AND_THROW(!entity->IsDestroyed(), "Native script inner entity is destroyed", entry.Owner, entry.Name);
                entity->AddRef();
                return entity.get();
            }
        }
    }

    return nullptr;
}

auto NativeScriptHost::CreateInnerEntity(ptr<Entity> holder, int32_t holder_entry_id, uint64_t proto_id) -> ptr<Entity>
{
    const NativeScriptManifestHolderEntry& entry {ResolveHolderEntry(holder, holder_entry_id)};
    nptr<EntityManagerApi> entity_mngr {_meta.dyn_cast<EntityManagerApi>()};
    FO_VERIFY_AND_THROW(entity_mngr, "Native script inner entities are created only where an entity manager exists", entry.Owner, entry.Name);

    holder->ValidateAccess();

    hstring pid {proto_id != 0 ? _meta->Hashes.resolve_hash(proto_id) : hstring {}};
    nptr<Entity> entity {entity_mngr->CreateCustomInnerEntity(holder, entry.Entry, pid)};
    FO_VERIFY_AND_THROW(entity, "Native script inner entity creation failed", entry.Owner, entry.Name);

    entity->AddRef();
    return entity.as_ptr();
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
    const NativeScriptManifestProperty& entry {ResolveProperty(entity, property_id)};
    FO_VERIFY_AND_THROW(entry.Writable, "Native script property is read-only", entry.Owner, entry.Name);

    // Conversion runs before the lock: setters may re-enter scripts and must see consistent state
    vector<uint8_t> raw_bytes {DecodePropertyValue(entry.Prop, value, _meta->Hashes, *_meta)};

    entity->LockForPropertyAccess();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccess(); })};

    entity->ValidateAccess();
    PropertyRawData prop_data {};
    prop_data.Set(raw_bytes.data(), raw_bytes.size());
    entity->GetPropertiesForEdit()->SetValue(entry.Prop, prop_data);
}

void NativeScriptHost::GetPlainProperty(ptr<Entity> entity, int32_t property_id, span<uint8_t> data)
{
    const NativeScriptManifestProperty& entry {ResolvePlainProperty(entity, property_id, data.size())};

    entity->LockForPropertyAccessShared();
    auto unlock {scope_exit([entity]() mutable noexcept { entity->UnlockForPropertyAccessShared(); })};

    entity->ValidateAccess();
    PropertyRawData raw_data {ReadPropertyRawData(entity, entry.Prop)};

    if (raw_data.GetSize() == 0) {
        // An unset nullable reference reads as the zero hash
        FO_VERIFY_AND_THROW(entry.Prop->IsNullable(), "Native script plain property has no data", entry.Owner, entry.Name);
        memory::fill(make_ptr(data.data()), 0, data.size());
        return;
    }

    FO_VERIFY_AND_THROW(raw_data.GetSize() == data.size(), "Native script plain property size mismatch", entry.Owner, entry.Name, raw_data.GetSize());
    memory::copy(make_ptr(data.data()), raw_data.GetPtr(), data.size());
}

void NativeScriptHost::SetPlainProperty(ptr<Entity> entity, int32_t property_id, const_span<uint8_t> data)
{
    const NativeScriptManifestProperty& entry {ResolvePlainProperty(entity, property_id, data.size())};
    FO_VERIFY_AND_THROW(entry.Writable, "Native script property is read-only", entry.Owner, entry.Name);

    VerifyPlainWireHashes(data, entry.Prop->GetBaseType(), _meta->Hashes);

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

auto NativeScriptHost::CallMethod(int32_t method_id, nptr<Entity> self, const_span<uint8_t> args) -> vector<uint8_t>
{
    const NativeScriptManifestMethod& entry {ResolveMethod(method_id)};
    FO_VERIFY_AND_THROW(!entry.OnRefType, "Native script method belongs to a RefType", entry.Owner, entry.Method->Name);
    FO_VERIFY_AND_THROW(self, "Native script method target is null", entry.Owner, entry.Method->Name);

    self->ValidateAccess();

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

    NativeScriptValueStorage storage {&_meta->Hashes, &_scriptFuncs};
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
        EncodeNativeScriptValue(writer, call.RetData.as_ptr(), method.Ret, *call.Accessor, !passes_reference);
    }

    for (size_t i {0}; i < method.Args.size(); i++) {
        if (method.Args[i].Type.IsMutable) {
            EncodeNativeScriptValue(writer, args_data[i + 1], method.Args[i].Type, *call.Accessor, true);
        }
    }

    return result;
}

auto NativeScriptHost::SubscribeEvent(ptr<Entity> entity, int32_t event_id, int32_t priority, bool has_result, shared_ptr<NativeScriptCallback> callback) -> uint64_t
{
    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    ptr<const EntityEventDesc> event {entry.Event};
    bool is_global {entry.IsGlobal};
    nptr<BaseEngine> engine {_engine};
    ptr<hash_resolver> hashes {&_meta->Hashes};
    uintptr_t subscription {make_ptr(callback.get()).as_uintptr()};

    Entity::EventCallbackData callback_data {};
    callback_data.SubscriptionPtr = subscription;
    callback_data.SubscriptionOwner = make_ptr(this).as_uintptr();
    callback_data.Priority = static_cast<Entity::EventPriority>(priority);
    callback_data.HasExplicitResult = has_result;
    callback_data.Callback = [callback = std::move(callback), event, is_global, has_result, engine, hashes](FuncCallData& call) mutable -> Entity::EventResult {
        size_t first_arg {is_global ? size_t {0} : size_t {1}};
        FO_VERIFY_AND_THROW(call.ArgsData.size() == event->Args.size() + first_arg, "Native script event argument count mismatch", event->Name);

        vector<uint8_t> args {};
        data_writer writer {args, VALUE_BUFFER_RESERVE};

        if (!is_global) {
            nptr<Entity> owner {NativeDataProvider::ReadTypedHandleSlot<Entity>(call.ArgsData[0])};
            writer.write<uint64_t>(numeric_cast<uint64_t>(owner.as_uintptr()));
        }

        for (size_t i {0}; i < event->Args.size(); i++) {
            EncodeNativeScriptValue(writer, call.ArgsData[i + first_arg], event->Args[i].Type, *call.Accessor, false);
        }

        vector<uint8_t> result {};
        RunNativeScriptEntry(engine, "event", event->Name, [&] { result = callback->Invoke(args); });

        // The chain result comes first, then the mutable arguments go back into the variables of the firing code
        data_reader reader {result};
        bool stop_chain {has_result && reader.read<int32_t>() != 0};
        NativeScriptValueStorage storage {hashes, nullptr};

        for (size_t i {0}; i < event->Args.size(); i++) {
            if (event->Args[i].Type.IsMutable) {
                DecodeNativeScriptValueInto(reader, event->Args[i].Type, call.ArgsData[i + first_arg], *call.Accessor, storage);
            }
        }

        reader.verify_end();
        return stop_chain ? Entity::EventResult::StopChain : Entity::EventResult::ContinueChain;
    };

    entity->SubscribeEvent(event->Name, std::move(callback_data));
    return numeric_cast<uint64_t>(subscription);
}

void NativeScriptHost::UnsubscribeEvent(ptr<Entity> entity, int32_t event_id, uint64_t subscription)
{
    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    entity->UnsubscribeEvent(entry.Event->Name, numeric_cast<uintptr_t>(subscription));
}

auto NativeScriptHost::FireEvent(ptr<Entity> entity, int32_t event_id, const_span<uint8_t> args) -> NativeScriptFiredEvent
{
    const NativeScriptManifestEvent& entry {ResolveEvent(entity, event_id)};
    const EntityEventDesc& event {*entry.Event};
    FO_VERIFY_AND_THROW(event.Args.size() + 1 <= MAX_CALL_ARGS, "Native script event has too many arguments", entry.Owner, event.Name);

    entity->ValidateAccess();

    NativeScriptValueStorage storage {&_meta->Hashes, &_scriptFuncs};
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

    NativeScriptFiredEvent fired {};
    fired.Stopped = entity->FireEvent(event.Name, call) == Entity::EventResult::StopChain;

    // Entities a handler left in a mutable argument carry references the library adopts, as results do
    data_writer writer {fired.MutableArgs, VALUE_BUFFER_RESERVE};
    size_t first_arg {entry.IsGlobal ? size_t {0} : size_t {1}};

    for (size_t i {0}; i < event.Args.size(); i++) {
        if (event.Args[i].Type.IsMutable) {
            EncodeNativeScriptValue(writer, args_data[i + first_arg], event.Args[i].Type, *call.Accessor, true);
        }
    }

    return fired;
}

auto NativeScriptHost::CreateScriptFunc(string_view name, string_view signature, bool register_globally, shared_ptr<NativeScriptCallback> callback) -> ptr<ScriptFuncDesc>
{
    FO_VERIFY_AND_THROW(!name.empty(), "Native script function name is empty");

    ComplexTypeDesc callback_type {ResolveCallbackSignature(signature)};
    const vector<ComplexTypeDesc>& callback_args {*callback_type.CallbackArgs};
    nptr<ScriptSystem> script_sys {register_globally ? nptr<ScriptSystem> {GetScriptSystem()} : nptr<ScriptSystem> {}};
    hstring func_name {_meta->Hashes.to_hashed_string(name)};
    ptr<hash_resolver> hashes {&_meta->Hashes};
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
    func->Call = [callback = std::move(callback), func_desc, hashes, engine](FuncCallData& call) mutable {
        FO_VERIFY_AND_THROW(call.ArgsData.size() == func_desc->Args.size(), "Native script function argument count mismatch", func_desc->Name);

        vector<uint8_t> args {};
        data_writer writer {args, VALUE_BUFFER_RESERVE};

        for (size_t i {0}; i < func_desc->Args.size(); i++) {
            EncodeNativeScriptValue(writer, call.ArgsData[i], func_desc->Args[i].Type, *call.Accessor, false);
        }

        vector<uint8_t> result {};
        RunNativeScriptEntry(engine, "function", func_desc->Name, [&] { result = callback->Invoke(args); });

        if (IsTypeDefined(func_desc->Ret)) {
            FO_VERIFY_AND_THROW(call.RetData, "Native script function result has no storage", func_desc->Name);

            data_reader reader {result};
            NativeScriptValueStorage storage {hashes, nullptr};
            DecodeNativeScriptValueInto(reader, func_desc->Ret, call.RetData.as_ptr(), *call.Accessor, storage);
            reader.verify_end();
        }
    };

    ptr<ScriptFuncDesc> desc {_scriptFuncs.Add(std::move(func))};

    if (script_sys) {
        _scriptFuncs.Pin(desc);
        script_sys->AddGlobalScriptFunc(desc);
    }

    return desc;
}

auto NativeScriptHost::FindScriptFunc(string_view name, string_view signature) -> nptr<ScriptFuncDesc>
{
    ComplexTypeDesc callback_type {ResolveCallbackSignature(signature)};
    const vector<ComplexTypeDesc>& callback_args {*callback_type.CallbackArgs};
    span<const ComplexTypeDesc> args {callback_args.data() + 1, callback_args.size() - 1};
    hstring func_name {_meta->Hashes.to_hashed_string(name)};
    return GetScriptSystem()->FindFunc(func_name, args, callback_args.front());
}

auto NativeScriptHost::CallScriptFunc(ptr<ScriptFuncDesc> func, const_span<uint8_t> args) -> vector<uint8_t>
{
    FO_VERIFY_AND_THROW(func->Call, "Native script function has no implementation", func->Name);
    FO_VERIFY_AND_THROW(func->Args.size() <= MAX_CALL_ARGS, "Native script function has too many arguments", func->Name);

    NativeScriptValueStorage storage {&_meta->Hashes, &_scriptFuncs};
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
        EncodeNativeScriptValue(writer, call.RetData.as_ptr(), func->Ret, *call.Accessor, true);
    }

    return result;
}

void NativeScriptHost::ReleaseScriptFunc(ptr<const ScriptFuncDesc> func)
{
    _scriptFuncs.Release(func);
}

void NativeScriptHost::AddInitFunc(ptr<ScriptFuncDesc> func, int32_t priority)
{
    if (!_libraryInitializing) {
        throw NativeScriptHostException("Native script init function is added after the library initialized", func->Name);
    }
    if (!func->Args.empty() || IsTypeDefined(func->Ret)) {
        throw NativeScriptHostException("Native script init function must take no arguments and return nothing", func->Name);
    }

    // The engine runs its initializers later, so it keeps a share of the function the library may release meanwhile
    GetScriptSystem()->AddInitFunc(ScriptFunc<void> {unique_del_nptr<ScriptFuncDesc> {_scriptFuncs.Share(func)}}, priority);
}

void NativeScriptHost::SendRemoteCall(int32_t remote_call_id, nptr<Entity> caller, const_span<uint8_t> args)
{
    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, false)};
    FO_VERIFY_AND_THROW(caller, "Native script remote call has no caller", entry.Name);

    GetEngine()->SendRemoteCall(entry.Call->Name, caller.as_ptr(), args);
}

void NativeScriptHost::BindRemoteCall(int32_t remote_call_id, shared_ptr<NativeScriptCallback> callback)
{
    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, true)};
    ptr<BaseEngine> engine {GetEngine()};

    auto handler {[callback = std::move(callback), engine](hstring name, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion> completion) mutable {
        // The completion token keeps the detached call accounted until the handler returns
        ignore_unused(completion);

        vector<uint8_t> args {};
        data_writer writer {args, sizeof(uint64_t) + data.size()};
        writer.write<uint64_t>(numeric_cast<uint64_t>(caller.as_uintptr()));
        writer.write_bytes(data);

        // A handler fails on whatever payload a peer sends, so the engine policy reports it, as for the other backends
        try {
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
    const NativeScriptManifestRemoteCall& entry {ResolveRemoteCall(remote_call_id, true)};

    // The handler may keep reading the payload, so it gets its own copy rather than the library buffer
    vector<uint8_t> data {args.begin(), args.end()};
    GetEngine()->HandleInboundRemoteCall(entry.Call->Name, caller, data);
}

auto NativeScriptHost::GetSetting(int32_t setting_id) const -> string
{
    const NativeScriptManifestSetting& entry {ResolveSetting(setting_id)};
    FO_VERIFY_AND_THROW(_settings, "Native script settings are not available", entry.Name);

    return _settings->GetRuntimeSetting(entry.Name);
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

// Reserves the whole encoding first, so nothing throws once the references are added
static auto EncodeAdoptedEntities(const vector<ptr<const Entity>>& entities) -> vector<uint8_t>
{
    vector<uint8_t> result {};
    data_writer writer {result, sizeof(int32_t) + entities.size() * sizeof(uint64_t)};
    writer.write<int32_t>(numeric_cast<int32_t>(entities.size()));

    for (ptr<const Entity> entity : entities) {
        entity->AddRef();
        writer.write<uint64_t>(numeric_cast<uint64_t>(entity.as_uintptr()));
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

static auto ToBytes(FONativeBuffer buffer) -> const_span<uint8_t>
{
    FO_VERIFY_AND_THROW(buffer.Data != nullptr || buffer.Size == 0, "Native script buffer has no data");
    return {buffer.Data, numeric_cast<size_t>(buffer.Size)};
}

static auto ToScriptFunc(FONativeScriptFunc func) -> ptr<ScriptFuncDesc>
{
    nptr<ScriptFuncDesc> desc {reinterpret_cast<ScriptFuncDesc*>(func)};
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

    if (nptr<Entity> target {FromEntityHandle(entity)}; target) {
        target->AddRef();
    }
}

static void HostReleaseEntityRef(void* host, FONativeEntity entity) noexcept
{
    ignore_unused(host);

    if (nptr<Entity> target {FromEntityHandle(entity)}; target) {
        target->Release();
    }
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
        WriteSink(entities, self->GetInnerEntities(RequireEntity(holder), holder_entry_id));
    });
}

static auto HostGetInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t id, FONativeEntity* entity) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(entity != nullptr, "Native script inner entity output is null");
        *entity = ToEntityHandle(self->GetInnerEntity(RequireEntity(holder), holder_entry_id, id));
    });
}

static auto HostCreateInnerEntity(void* host, FONativeEntity holder, int32_t holder_entry_id, uint64_t proto_id, FONativeEntity* entity) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(entity != nullptr, "Native script inner entity output is null");
        *entity = ToEntityHandle(self->CreateInnerEntity(RequireEntity(holder), holder_entry_id, proto_id));
    });
}

static auto HostGetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        CheckSink(result);

        vector<uint8_t> value {self->GetProperty(RequireEntity(entity), property_id)};
        WriteSink(result, value);
    });
}

static auto HostSetProperty(void* host, FONativeEntity entity, int32_t property_id, FONativeBuffer value) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->SetProperty(RequireEntity(entity), property_id, ToBytes(value)); });
}

static auto HostGetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, void* data, uint64_t size) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(data != nullptr, "Native script plain property output is null");
        self->GetPlainProperty(RequireEntity(entity), property_id, {static_cast<uint8_t*>(data), numeric_cast<size_t>(size)});
    });
}

static auto HostSetPlainProperty(void* host, FONativeEntity entity, int32_t property_id, const void* data, uint64_t size) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(data != nullptr, "Native script plain property value is null");
        self->SetPlainProperty(RequireEntity(entity), property_id, {static_cast<const uint8_t*>(data), numeric_cast<size_t>(size)});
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
        *subscription = self->SubscribeEvent(RequireEntity(entity), event_id, priority, has_result != 0, std::move(record));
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

        NativeScriptFiredEvent fired {self->FireEvent(RequireEntity(entity), event_id, ToBytes(args))};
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
        ptr<ScriptFuncDesc> desc {self->CreateScriptFunc(ToText(name), ToText(signature), register_globally != 0, std::move(record))};
        *func = reinterpret_cast<FONativeScriptFunc>(desc.as_uintptr());
    });
}

static auto HostFindScriptFunc(void* host, FONativeBuffer name, FONativeBuffer signature, FONativeScriptFunc* func) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        FO_VERIFY_AND_THROW(func != nullptr, "Native script function output is null");
        nptr<ScriptFuncDesc> desc {self->FindScriptFunc(ToText(name), ToText(signature))};
        *func = reinterpret_cast<FONativeScriptFunc>(desc.as_uintptr());
    });
}

static auto HostCallScriptFunc(void* host, FONativeScriptFunc func, FONativeBuffer args, FONativeSink* result) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) {
        ptr<ScriptFuncDesc> desc {ToScriptFunc(func)};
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

static auto HostSendRemoteCall(void* host, int32_t remote_call_id, FONativeEntity caller, FONativeBuffer args) noexcept -> int32_t
{
    return GuardHostCall(host, [&](ptr<NativeScriptHost> self) { self->SendRemoteCall(remote_call_id, FromEntityHandle(caller), ToBytes(args)); });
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
    timespan overrun_time {std::chrono::milliseconds(engine->Settings->NativeScript.OverrunReportTime)};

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
        prop_data = (*getter)(entity, prop);
    }
    else {
        auto props {entity->GetProperties()};
        props->ValidateForRawData(prop);
        prop_data.Pass(props->GetRawData(prop));
    }

    return prop_data;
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
    vector<uint8_t> result {};
    data_writer writer {result, VALUE_BUFFER_RESERVE};

    if (prop->IsPlainData()) {
        if (raw_data.empty()) {
            // An unset nullable reference reads as the zero hash
            FO_VERIFY_AND_THROW(prop->IsNullable(), "Native script plain property has no data", prop->GetName());
            result.resize(prop->GetBaseSize());
            return result;
        }

        FO_VERIFY_AND_THROW(raw_data.size() == prop->GetBaseSize(), "Native script plain property size mismatch", prop->GetName(), raw_data.size());
        writer.write_bytes(raw_data);
        return result;
    }

    // A string and a plain array are a count before the stored bytes, so the buffer grows once
    if (prop->IsString()) {
        result.reserve(sizeof(int32_t) + raw_data.size());
        writer.write<int32_t>(numeric_cast<int32_t>(raw_data.size()));
        writer.write_bytes(raw_data);
        return result;
    }

    if (IsPlainWireArray(prop)) {
        FO_VERIFY_AND_THROW(raw_data.size() % prop->GetBaseSize() == 0, "Native script array property size mismatch", prop->GetName(), raw_data.size());
        result.reserve(sizeof(int32_t) + raw_data.size());
        writer.write<int32_t>(numeric_cast<int32_t>(raw_data.size() / prop->GetBaseSize()));
        writer.write_bytes(raw_data);
        return result;
    }

    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Native script virtual property type is not supported", prop->GetName());

    AnyData::Value value {PropertiesSerializer::SavePropertyToValue(prop, raw_data, hashes, names)};
    const BaseTypeDesc& base_type {prop->GetBaseType()};

    if (prop->IsArray()) {
        WriteAnyArray(writer, value, base_type, hashes, names);
    }
    else if (prop->IsDict()) {
        const AnyData::Dict& dict {value.AsDict()};
        writer.write<int32_t>(numeric_cast<int32_t>(dict.Size()));

        for (const auto& [key, entry] : dict) {
            WriteAnyKey(writer, key, prop->GetDictKeyType(), hashes, names);

            if (prop->IsDictOfArray()) {
                WriteAnyArray(writer, entry, base_type, hashes, names);
            }
            else {
                WriteAnyValue(writer, entry, base_type, hashes, names);
            }
        }
    }
    else {
        throw NativeScriptHostException("Native script property type is not supported", prop->GetName());
    }

    return result;
}

static auto DecodePropertyValue(ptr<const Property> prop, const_span<uint8_t> value, hash_resolver& hashes, NameResolver& names) -> vector<uint8_t>
{
    data_reader reader {value};
    vector<uint8_t> raw_data {};

    if (prop->IsPlainData()) {
        const_span<uint8_t> bytes {reader.read_bytes(prop->GetBaseSize())};
        reader.verify_end();
        VerifyPlainWireHashes(bytes, prop->GetBaseType(), hashes);
        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    if (prop->IsString()) {
        int32_t length {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(length >= 0, "Native script string length is negative", prop->GetName(), length);
        const_span<uint8_t> bytes {reader.read_bytes(numeric_cast<size_t>(length))};
        reader.verify_end();
        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    if (IsPlainWireArray(prop)) {
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script array length is negative", prop->GetName(), count);
        reader.verify_payload_count(numeric_cast<size_t>(count), prop->GetBaseSize());
        const_span<uint8_t> bytes {reader.read_bytes(checked_mul(numeric_cast<size_t>(count), prop->GetBaseSize()))};
        reader.verify_end();

        for (size_t offset {0}; offset < bytes.size(); offset += prop->GetBaseSize()) {
            VerifyPlainWireHashes(bytes.subspan(offset, prop->GetBaseSize()), prop->GetBaseType(), hashes);
        }

        raw_data.assign(bytes.begin(), bytes.end());
        return raw_data;
    }

    FO_VERIFY_AND_THROW(!prop->IsVirtual(), "Native script virtual property type is not supported", prop->GetName());

    const BaseTypeDesc& base_type {prop->GetBaseType()};
    optional<AnyData::Value> any_value {};

    if (prop->IsArray()) {
        any_value.emplace(ReadAnyArray(reader, base_type, hashes, names));
    }
    else if (prop->IsDict()) {
        int32_t count {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(count >= 0, "Native script dictionary length is negative", prop->GetName(), count);
        reader.verify_payload_count(numeric_cast<size_t>(count), 2);

        AnyData::Dict dict {};

        for (int32_t i {0}; i < count; i++) {
            string key {ReadAnyKey(reader, prop->GetDictKeyType(), hashes, names)};

            if (prop->IsDictOfArray()) {
                dict.Assign(key, ReadAnyArray(reader, base_type, hashes, names));
            }
            else {
                dict.Assign(key, ReadAnyValue(reader, base_type, hashes, names));
            }
        }

        any_value.emplace(std::move(dict));
    }
    else {
        throw NativeScriptHostException("Native script property type is not supported", prop->GetName());
    }

    reader.verify_end();
    PropertiesSerializer::LoadPropertyFromValue(prop, *any_value, [&raw_data](const_span<uint8_t> data) { raw_data.assign(data.begin(), data.end()); }, hashes, names);
    return raw_data;
}

static auto IsPlainWireArray(ptr<const Property> prop) noexcept -> bool
{
    const BaseTypeDesc& base_type {prop->GetBaseType()};
    return prop->IsArray() && !prop->IsArrayOfString() && !base_type.IsRefType && !base_type.IsString && base_type.Size != 0;
}

static void VerifyPlainWireHashes(const_span<uint8_t> data, const BaseTypeDesc& type, const hash_resolver& hashes)
{
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        data_reader reader {data};
        (void)ResolveHashName(hashes, reader.read<hstring::hash_t>());
    }
    else if (type.IsStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);

        for (const FieldDesc& field : type.StructLayout->Fields) {
            FO_VERIFY_AND_THROW(field.Offset + field.Type.Size <= data.size(), "Native script value type field exceeds its data", type.Name, field.Name);
            VerifyPlainWireHashes(data.subspan(field.Offset, field.Type.Size), field.Type, hashes);
        }
    }
}

static void WriteAnyValue(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    if (type.IsString) {
        string_view text {value.AsString()};
        writer.write<int32_t>(numeric_cast<int32_t>(text.size()));
        writer.write_string_bytes(text);
    }
    else if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        writer.write<hstring::hash_t>(hashes.to_hashed_string(value.AsString()).as_hash());
    }
    else if (type.IsEnum) {
        bool failed {false};
        int32_t enum_value {names.ResolveEnumValue(type.Name, value.AsString(), &failed)};
        FO_VERIFY_AND_THROW(!failed, "Native script enum value is unknown", type.Name, value.AsString());
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Native script enum has no underlying type", type.Name);
        WriteWireInteger(writer, type.Size, type.EnumUnderlyingType->IsSignedInt, enum_value);
    }
    else if (type.IsPrimitive) {
        WriteWirePrimitive(writer, type, value);
    }
    else if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        WriteAnyValue(writer, value, type.StructLayout->Fields.front().Type, hashes, names);
    }
    else if (type.IsComplexStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);
        const AnyData::Array& fields {value.AsArray()};
        FO_VERIFY_AND_THROW(fields.Size() == type.StructLayout->Fields.size(), "Native script value type field count mismatch", type.Name);

        for (size_t i {0}; i < fields.Size(); i++) {
            WriteAnyValue(writer, fields[i], type.StructLayout->Fields[i].Type, hashes, names);
        }
    }
    else {
        throw NativeScriptHostException("Native script property value type is not supported", type.Name);
    }
}

static auto ReadAnyValue(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Value
{
    if (type.IsString) {
        int32_t length {reader.read<int32_t>()};
        FO_VERIFY_AND_THROW(length >= 0, "Native script string length is negative", length);
        return string {reader.read_string_view(numeric_cast<size_t>(length))};
    }
    if (type.IsHashedString || type.IsFixedType || type.IsEntityProto) {
        return ResolveHashName(hashes, reader.read<hstring::hash_t>());
    }
    if (type.IsEnum) {
        FO_VERIFY_AND_THROW(type.EnumUnderlyingType, "Native script enum has no underlying type", type.Name);
        int32_t enum_value {numeric_cast<int32_t>(ReadWireInteger(reader, type.Size, type.EnumUnderlyingType->IsSignedInt))};
        bool failed {false};
        string_view value_name {names.ResolveEnumValueName(type.Name, enum_value, &failed)};
        FO_VERIFY_AND_THROW(!failed, "Native script enum value is unknown", type.Name, enum_value);
        return string {value_name};
    }
    if (type.IsPrimitive) {
        return ReadWirePrimitive(reader, type);
    }
    if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        return ReadAnyValue(reader, type.StructLayout->Fields.front().Type, hashes, names);
    }
    if (type.IsComplexStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout, "Native script value type has no layout", type.Name);
        AnyData::Array fields {};
        fields.Reserve(type.StructLayout->Fields.size());

        for (const FieldDesc& field : type.StructLayout->Fields) {
            fields.EmplaceBack(ReadAnyValue(reader, field.Type, hashes, names));
        }

        return fields;
    }

    throw NativeScriptHostException("Native script property value type is not supported", type.Name);
}

static void WriteAnyArray(data_writer& writer, const AnyData::Value& value, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    const AnyData::Array& array {value.AsArray()};
    writer.write<int32_t>(numeric_cast<int32_t>(array.Size()));

    for (const AnyData::Value& element : array) {
        WriteAnyValue(writer, element, type, hashes, names);
    }
}

static auto ReadAnyArray(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> AnyData::Array
{
    int32_t count {reader.read<int32_t>()};
    FO_VERIFY_AND_THROW(count >= 0, "Native script array length is negative", type.Name, count);
    reader.verify_payload_count(numeric_cast<size_t>(count), 1);

    AnyData::Array array {};
    array.Reserve(numeric_cast<size_t>(count));

    for (int32_t i {0}; i < count; i++) {
        array.EmplaceBack(ReadAnyValue(reader, type, hashes, names));
    }

    return array;
}

static void WriteAnyKey(data_writer& writer, string_view key, const BaseTypeDesc& type, hash_resolver& hashes, const NameResolver& names)
{
    if (type.IsString || type.IsHashedString || type.IsEnum) {
        WriteAnyValue(writer, string {key}, type, hashes, names);
    }
    else if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        WriteAnyKey(writer, key, type.StructLayout->Fields.front().Type, hashes, names);
    }
    else if (type.IsBool) {
        WriteWirePrimitive(writer, type, key == "True");
    }
    else if (type.IsFloat) {
        WriteWirePrimitive(writer, type, strvex(key).to_float64());
    }
    else if (type.IsInt) {
        WriteWirePrimitive(writer, type, strvex(key).to_int64());
    }
    else {
        throw NativeScriptHostException("Native script dictionary key type is not supported", type.Name);
    }
}

static auto ReadAnyKey(data_reader& reader, const BaseTypeDesc& type, const hash_resolver& hashes, const NameResolver& names) -> string
{
    if (type.IsString || type.IsHashedString || type.IsEnum) {
        AnyData::Value value {ReadAnyValue(reader, type, hashes, names)};
        return string {value.AsString()};
    }
    if (type.IsSimpleStruct) {
        FO_VERIFY_AND_THROW(type.StructLayout && type.StructLayout->Fields.size() == 1, "Native script simple value type has no single field", type.Name);
        return ReadAnyKey(reader, type.StructLayout->Fields.front().Type, hashes, names);
    }
    if (type.IsPrimitive) {
        AnyData::Value value {ReadWirePrimitive(reader, type)};
        return AnyData::ValueToString(value);
    }

    throw NativeScriptHostException("Native script dictionary key type is not supported", type.Name);
}

static void WriteWirePrimitive(data_writer& writer, const BaseTypeDesc& type, const AnyData::Value& value)
{
    if (type.IsBool) {
        writer.write<bool>(value.AsBool());
    }
    else if (type.IsSingleFloat) {
        writer.write<float32_t>(numeric_cast<float32_t>(value.AsDouble()));
    }
    else if (type.IsDoubleFloat) {
        writer.write<float64_t>(value.AsDouble());
    }
    else if (type.IsInt) {
        WriteWireInteger(writer, type.Size, type.IsSignedInt, value.AsInt64());
    }
    else {
        throw NativeScriptHostException("Native script primitive type is not supported", type.Name);
    }
}

static auto ReadWirePrimitive(data_reader& reader, const BaseTypeDesc& type) -> AnyData::Value
{
    if (type.IsBool) {
        return reader.read<bool>();
    }
    if (type.IsSingleFloat) {
        return numeric_cast<float64_t>(reader.read<float32_t>());
    }
    if (type.IsDoubleFloat) {
        return reader.read<float64_t>();
    }
    if (type.IsInt) {
        return ReadWireInteger(reader, type.Size, type.IsSignedInt);
    }

    throw NativeScriptHostException("Native script primitive type is not supported", type.Name);
}

static void WriteWireInteger(data_writer& writer, size_t size, bool is_signed, int64_t value)
{
    switch (size) {
    case 1:
        is_signed ? writer.write<int8_t>(numeric_cast<int8_t>(value)) : writer.write<uint8_t>(numeric_cast<uint8_t>(value));
        return;
    case 2:
        is_signed ? writer.write<int16_t>(numeric_cast<int16_t>(value)) : writer.write<uint16_t>(numeric_cast<uint16_t>(value));
        return;
    case 4:
        is_signed ? writer.write<int32_t>(numeric_cast<int32_t>(value)) : writer.write<uint32_t>(numeric_cast<uint32_t>(value));
        return;
    case 8:
        writer.write<int64_t>(value);
        return;
    default:
        break;
    }

    throw NativeScriptHostException("Native script integer size is not supported", size);
}

static auto ReadWireInteger(data_reader& reader, size_t size, bool is_signed) -> int64_t
{
    switch (size) {
    case 1:
        return is_signed ? numeric_cast<int64_t>(reader.read<int8_t>()) : numeric_cast<int64_t>(reader.read<uint8_t>());
    case 2:
        return is_signed ? numeric_cast<int64_t>(reader.read<int16_t>()) : numeric_cast<int64_t>(reader.read<uint16_t>());
    case 4:
        return is_signed ? numeric_cast<int64_t>(reader.read<int32_t>()) : numeric_cast<int64_t>(reader.read<uint32_t>());
    case 8:
        return reader.read<int64_t>();
    default:
        break;
    }

    throw NativeScriptHostException("Native script integer size is not supported", size);
}

static auto ResolveHashName(const hash_resolver& hashes, hstring::hash_t hash) -> string
{
    if (hash == 0) {
        return {};
    }

    bool failed {false};
    hstring value {hashes.resolve_hash(hash, &failed)};
    FO_VERIFY_AND_THROW(!failed, "Native script hash is not registered", hash);
    return string {value.as_str()};
}

FO_END_NAMESPACE

#endif
