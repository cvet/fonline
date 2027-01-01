// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "ManagedEntityReferences.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

struct ManagedAbiRuntimeState;
struct ManagedBackendCaches;

class ManagedScriptBackend final : public ScriptSystemBackend
{
public:
    ManagedScriptBackend();
    ~ManagedScriptBackend() override;

    [[nodiscard]] auto GetDomain() const -> void* { return _domain.get_no_const(); }
    [[nodiscard]] auto GetMetadata() const noexcept -> nptr<EngineMetadata> { return _meta; }
    [[nodiscard]] auto GetEngine() const noexcept -> nptr<BaseEngine> { return _engine; }
    [[nodiscard]] auto GetImages() const noexcept -> const vector<nptr<void>>& { return _images; }
    [[nodiscard]] auto GetAbi() const -> nptr<const ManagedAbiRuntimeState>;
    [[nodiscard]] auto GetAbi() -> nptr<ManagedAbiRuntimeState>;
    [[nodiscard]] auto GetCaches() const -> nptr<ManagedBackendCaches>;
    FO_LTA_RUNS_SCRIPTS [[nodiscard]] auto GetSnapshotWorkCount() const -> uint64_t;

    void RegisterMetadata(ptr<EngineMetadata> meta);
    FO_LTA_RUNS_SCRIPTS void LoadAssemblies(const FileSystem& resources, string_view assembly_cache_dir, string_view bake_output_dir = {}) FO_TSA_EXCLUDES(_runtimeInitLocker, _assemblyLoadLocker);
    ptr<void> LoadDynamicAssembly(ptr<void> image, nptr<void> symbols) FO_TSA_EXCLUDES(_assemblyLoadLocker);
    auto ReadClientScriptsImage() -> vector<uint8_t>;
    void BindRequiredStuff();
    void Process() override;
    void SignalContinuationsReady();
    auto RegisterCallCompletion(function<void(bool)>& completion) -> uint64_t;
    FO_LTA_RUNS_SCRIPTS void CompleteCall(uint64_t id, bool success);
    void AddManagedGlobalFunc(unique_ptr<const ScriptFuncDesc> desc);
    void AdoptPersistentGcHandle(uint32_t gc_handle);
    void BuildAbiTables();
    void AddInnerEntityVisits(uint64_t count);
    void AcquireEntityReference(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) noexcept;
    void ReleaseEntityReference(FO_LTA_ACCEPTS_DESTROYED ptr<const Entity> entity) noexcept;
    FO_LTA_RUNS_SCRIPTS void StopEntityFinalizerReleases();

private:
    FO_LTA_RUNS_SCRIPTS vector<nptr<void>> CreateLoadScope(const std::filesystem::path& host_assembly_path, const vector<std::filesystem::path>& assembly_paths, const vector<std::filesystem::path>& entry_assembly_paths) FO_TSA_EXCLUDES(_assemblyLoadLocker);
    void ReleaseLoadScope() noexcept;
    FO_LTA_RUNS_SCRIPTS void InvokeInitializator(void* assembly, const char* method_name);
    void UnbindBackend();
    FO_LTA_RUNS_SCRIPTS void EnableDeepEntityWrapperTracking();
    FO_LTA_RUNS_SCRIPTS void BeginManagedTeardown();
    FO_LTA_RUNS_SCRIPTS void ClearScriptStatics() noexcept;
    void FinalizeManagedObjects() noexcept;
    void DrainEntityReferences();

    // The root domain becomes visible before Mono finishes initializing its core classes. Serializes the
    // check-and-initialize sequence so another engine cannot attach to a partially initialized runtime
    static mutex _runtimeInitLocker;
    // Embedded Mono can overlap normal execution across load contexts, but concurrent context loading corrupts its
    // loader state. Serializes only assembly loading; managed engines still run in parallel
    static mutex _assemblyLoadLocker;

    nptr<EngineMetadata> _meta {};
    nptr<ScriptSystem> _scriptSys {};
    nptr<BaseEngine> _engine {};
    nptr<void> _domain {};
    nptr<void> _managedHostImage {};
    vector<nptr<void>> _images {};
    vector<nptr<void>> _continuationPumps {};
    vector<nptr<void>> _continuationShutdowns {};
    vector<nptr<void>> _snapshotWorkCounters {};
    vector<nptr<void>> _refTypePumps {};
    vector<nptr<void>> _refTypeShutdowns {};
    ManagedEntityReferences _entityRefs {};
    bool _entityFinalizerReleasesStopped {};
    std::atomic<bool> _continuationsReady {};
    mutex _callCompletionsLocker {};
    unordered_map<uint64_t, function<void(bool)>> _callCompletions FO_TSA_GUARDED_BY(_callCompletionsLocker) {};
    uint64_t _callCompletionCounter FO_TSA_GUARDED_BY(_callCompletionsLocker) {};
    vector<nptr<void>> _backendUnbinds {};
    vector<unique_ptr<const ScriptFuncDesc>> _globalFuncs {};
    // Scripts of any worker may bind a handler that lives as long as the backend
    mutex _persistentGcHandlesLocker {};
    vector<uint32_t> _persistentGcHandles FO_TSA_GUARDED_BY(_persistentGcHandlesLocker) {};
    uint32_t _loadScopeGcHandle {};
    unique_nptr<ManagedAbiRuntimeState> _abi {};
    unique_nptr<ManagedBackendCaches> _caches {};
};

FO_END_NAMESPACE

#endif
