// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "NativeScriptAbi.h"
#include "NativeScriptManifest.h"
#include "NativeScriptValues.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptHostException);

class Entity;

// Outcome of an event a library fires: whether a handler stopped the chain and the encoded mutable arguments
struct NativeScriptFiredEvent
{
    bool Stopped {};
    vector<uint8_t> MutableArgs {};
};

// Sink that stores a library-written result in `output`
auto MakeNativeScriptSink(vector<uint8_t>& output) noexcept -> FONativeSink;

// A library callback with the context the library handed over; destroying the record releases the context.
// The host state flag stops invocations once the host is gone, while engine-held copies may still exist
class NativeScriptCallback final
{
public:
    NativeScriptCallback(FONativeCallback func, nptr<void> context, FONativeContextRelease release, shared_ptr<std::atomic_bool> host_alive);
    NativeScriptCallback(const NativeScriptCallback&) = delete;
    NativeScriptCallback(NativeScriptCallback&&) noexcept = delete;
    auto operator=(const NativeScriptCallback&) = delete;
    auto operator=(NativeScriptCallback&&) noexcept = delete;
    ~NativeScriptCallback();

    // Throws with the library message when the callback reports a failure
    FO_LTA_RUNS_SCRIPTS auto Invoke(const_span<uint8_t> args) -> vector<uint8_t>;

private:
    FONativeCallback _func;
    nptr<void> _context;
    FONativeContextRelease _release;
    shared_ptr<std::atomic_bool> _hostAlive;
};

// A library hook of the engine catalog with the context the library handed over; destroying the record releases the
// context. While it runs, the hosts on this thread refuse every change and every method that is not read-only
class NativeScriptHook final
{
public:
    NativeScriptHook(int32_t hook_id, FONativeHookCallback func, nptr<void> context, FONativeContextRelease release, shared_ptr<std::atomic_bool> host_alive);
    NativeScriptHook(const NativeScriptHook&) = delete;
    NativeScriptHook(NativeScriptHook&&) noexcept = delete;
    auto operator=(const NativeScriptHook&) = delete;
    auto operator=(NativeScriptHook&&) noexcept = delete;
    ~NativeScriptHook();

    [[nodiscard]] auto GetId() const noexcept -> int32_t { return _hookId; }

    // Throws with the library message when the hook reports a failure
    FO_LTA_RUNS_SCRIPTS auto Invoke(const FONativeHookArgs& args) const -> int64_t;

private:
    int32_t _hookId;
    FONativeHookCallback _func;
    // Library state behind the callback, which the host passes through and never reads
    mutable nptr<void> _context;
    FONativeContextRelease _release;
    shared_ptr<std::atomic_bool> _hostAlive;
};

// Handle of an entity the engine lends to a library for one call
auto MakeNativeScriptEntityHandle(nptr<const Entity> entity) noexcept -> FONativeEntity;

// Engine side of the native script C boundary for one engine and library role. Operations throw; the C entry
// points of its function table translate a failure into FO_NATIVE_SCRIPT_ERROR and the per-thread last error
class NativeScriptHost final
{
public:
    NativeScriptHost(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, NativeScriptManifest manifest);
    NativeScriptHost(const NativeScriptHost&) = delete;
    NativeScriptHost(NativeScriptHost&&) noexcept = delete;
    auto operator=(const NativeScriptHost&) = delete;
    auto operator=(NativeScriptHost&&) noexcept = delete;
    ~NativeScriptHost();

    [[nodiscard]] auto GetApi() const noexcept -> ptr<const FONativeScriptHostApi> { return &_api; }
    [[nodiscard]] auto GetManifest() const noexcept -> const NativeScriptManifest& { return _manifest; }
    [[nodiscard]] auto GetMetadata() const noexcept -> ptr<EngineMetadata> { return _meta; }
    [[nodiscard]] auto GetScriptFuncs() const noexcept -> const NativeScriptFuncRegistry& { return _scriptFuncs; }
    // Indexed by FO_NATIVE_HOOK_*, empty where the library claimed no hook
    [[nodiscard]] auto GetHooks() const noexcept -> const vector<shared_ptr<NativeScriptHook>>& { return _hooks; }

    void SetLastError(string message);
    auto TakeLastError() -> string;

    void Log(string_view message) const;
    auto ToHash(string_view text) const -> uint64_t;
    auto ResolveHash(uint64_t hash) const -> string;

    auto AcquireGlobalEntity() -> ptr<Entity>;
    auto GetEntityInfo(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) const -> FONativeEntityInfo;
    auto GetEntityName(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) const -> string;

    // Returned entities carry the reference the library adopts, encoded arrays one per entity
    auto GetProto(int32_t entity_type_id, uint64_t proto_id) const -> nptr<const Entity>;
    auto GetProtos(int32_t entity_type_id) const -> vector<uint8_t>;
    auto GetInnerEntities(ptr<const Entity> holder, int32_t holder_entry_id) const -> vector<uint8_t>;
    auto GetInnerEntity(ptr<const Entity> holder, int32_t holder_entry_id, uint64_t id) const -> nptr<Entity>;
    auto CreateInnerEntity(ptr<Entity> holder, int32_t holder_entry_id, uint64_t proto_id) -> ptr<Entity>;

    auto GetProperty(ptr<Entity> entity, int32_t property_id) -> vector<uint8_t>;
    FO_LTA_RUNS_SCRIPTS void SetProperty(ptr<Entity> entity, int32_t property_id, const_span<uint8_t> value);
    void GetPlainProperty(ptr<Entity> entity, int32_t property_id, span<uint8_t> data);
    void GetPlainProperties(ptr<Entity> entity, const_span<int32_t> property_ids, span<uint8_t> data);
    FO_LTA_RUNS_SCRIPTS void SetPlainProperty(ptr<Entity> entity, int32_t property_id, const_span<uint8_t> data);

    // The engine keeps property callbacks without synchronization, so they join only while the library initializes
    void SetPropertyGetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback);
    void AddPropertySetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback);
    void AddPropertyPostSetter(int32_t property_id, shared_ptr<NativeScriptCallback> callback);

    FO_LTA_RUNS_SCRIPTS auto CallMethod(int32_t method_id, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> self, const_span<uint8_t> args) -> vector<uint8_t>;

    // A created object carries the reference the library adopts, as encoded objects in results do
    FO_LTA_RUNS_SCRIPTS void AddRefObjectRef(int32_t ref_type_id, ptr<void> object);
    FO_LTA_RUNS_SCRIPTS void ReleaseRefObjectRef(int32_t ref_type_id, ptr<void> object);
    FO_LTA_RUNS_SCRIPTS auto CreateRefObject(int32_t ref_type_id) -> ptr<void>;
    FO_LTA_RUNS_SCRIPTS auto CallRefObjectMethod(int32_t method_id, nptr<void> self, const_span<uint8_t> args) -> vector<uint8_t>;

    auto SubscribeEvent(ptr<Entity> entity, int32_t event_id, int32_t priority, bool has_result, shared_ptr<NativeScriptCallback> callback) -> uint64_t;
    void UnsubscribeEvent(FO_LTA_ACCEPTS_DESTROYED ptr<Entity> entity, int32_t event_id, uint64_t subscription);
    FO_LTA_RUNS_SCRIPTS auto FireEvent(ptr<Entity> entity, int32_t event_id, const_span<uint8_t> args) -> NativeScriptFiredEvent;

    auto CreateScriptFunc(string_view name, string_view signature, bool register_globally, shared_ptr<NativeScriptCallback> callback) -> ptr<const ScriptFuncDesc>;
    auto FindScriptFunc(string_view name, string_view signature) -> nptr<const ScriptFuncDesc>;
    FO_LTA_RUNS_SCRIPTS auto CallScriptFunc(ptr<const ScriptFuncDesc> func, const_span<uint8_t> args) -> vector<uint8_t>;
    void ReleaseScriptFunc(ptr<const ScriptFuncDesc> func);

    // Module initializers join the engine ones only while the library initializes, before the engine runs them
    void SetLibraryInitializing(bool initializing) noexcept { _libraryInitializing = initializing; }
    void AddInitFunc(ptr<const ScriptFuncDesc> func, int32_t priority);

    void SendRemoteCall(int32_t remote_call_id, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> caller, const_span<uint8_t> args, int32_t audience);
    void BindRemoteCall(int32_t remote_call_id, shared_ptr<NativeScriptCallback> callback);
    FO_LTA_RUNS_SCRIPTS void LoopbackRemoteCall(int32_t remote_call_id, FO_LTA_ACCEPTS_DESTROYED nptr<Entity> caller, const_span<uint8_t> args);

    // A remote call a module declares takes its handler from the library; a peer sends the first call, so a call
    // left without one is refused once the library has initialized instead of failing on arrival
    void VerifyRemoteCallHandlers();

    auto GetSetting(int32_t setting_id) const -> string;

    // A library claims hooks of its role only while it initializes, each once; the engine installs them afterwards
    void SetHook(shared_ptr<NativeScriptHook> hook);

    FO_LTA_RUNS_SCRIPTS auto MakeCallback(FONativeCallback func, nptr<void> context, FONativeContextRelease release) const -> shared_ptr<NativeScriptCallback>;
    FO_LTA_RUNS_SCRIPTS auto MakeHook(int32_t hook_id, FONativeHookCallback func, nptr<void> context, FONativeContextRelease release) const -> shared_ptr<NativeScriptHook>;

private:
    auto GetEngine() -> ptr<BaseEngine>;
    auto GetScriptSystem() -> ptr<ScriptSystem>;
    auto ResolveEntityType(int32_t entity_type_id) const -> const NativeScriptManifestEntity&;
    auto ResolveHolderEntry(ptr<const Entity> holder, int32_t holder_entry_id) const -> const NativeScriptManifestHolderEntry&;
    auto ResolveProperty(ptr<const Entity> entity, int32_t property_id) const -> const NativeScriptManifestProperty&;
    auto ResolvePlainProperty(ptr<const Entity> entity, int32_t property_id, size_t size) const -> const NativeScriptManifestProperty&;
    auto ResolvePlainRead(ptr<const Entity> entity, int32_t property_id) const -> ptr<const Property>;
    auto ResolveCallbackProperty(int32_t property_id) const -> const NativeScriptManifestProperty&;
    auto ResolveMethod(int32_t method_id) const -> const NativeScriptManifestMethod&;
    auto ResolveRefType(int32_t ref_type_id) const -> const NativeScriptManifestRefType&;
    FO_LTA_RUNS_SCRIPTS auto InvokeMethod(const NativeScriptManifestMethod& entry, ptr<void> self_slot, const_span<uint8_t> args) -> vector<uint8_t>;
    auto ResolveEvent(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity, int32_t event_id) const -> const NativeScriptManifestEvent&;
    auto AllocateEventSubscription() -> uintptr_t;
    auto ResolveSetting(int32_t setting_id) const -> const NativeScriptManifestSetting&;
    auto ResolveRemoteCall(int32_t remote_call_id, bool inbound) const -> const NativeScriptManifestRemoteCall&;
    auto ResolveCallbackSignature(string_view signature) const -> ComplexTypeDesc;

    ptr<EngineMetadata> _meta;
    nptr<BaseEngine> _engine;
    nptr<ScriptSystem> _scriptSys;
    nptr<GlobalSettings> _settings;
    NativeScriptManifest _manifest;
    // What a plain read checks and copies, by property identifier; reads run on hot paths, so they take this compact
    // table instead of the manifest entries with their names
    vector<pair<nptr<const Property>, size_t>> _plainReads {};
    FONativeScriptHostApi _api {};
    shared_ptr<std::atomic_bool> _alive;
    NativeScriptFuncRegistry _scriptFuncs {};
    std::atomic<uintptr_t> _lastEventSubscription {};
    vector<shared_ptr<NativeScriptHook>> _hooks {};
    bool _libraryInitializing {};
    mutex _lastErrorsLocker {};
    unordered_map<std::thread::id, string> _lastErrors FO_TSA_GUARDED_BY(_lastErrorsLocker) {};
};

FO_END_NAMESPACE

#endif
