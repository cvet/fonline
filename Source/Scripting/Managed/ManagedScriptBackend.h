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
    [[nodiscard]] auto GetGlobalEntity() const noexcept -> nptr<Entity> { return _globalEntity; }
    [[nodiscard]] auto GetImages() const noexcept -> const vector<nptr<void>>& { return _images; }
    [[nodiscard]] auto GetAbi() const -> nptr<const ManagedAbiRuntimeState>;
    [[nodiscard]] auto GetAbi() -> nptr<ManagedAbiRuntimeState>;
    [[nodiscard]] auto GetCaches() const -> nptr<ManagedBackendCaches>;
    [[nodiscard]] auto GetSnapshotWorkCount() const -> uint64_t;

    void RegisterMetadata(ptr<EngineMetadata> meta);
    void LoadAssemblies(const FileSystem& resources, string_view assembly_cache_dir, string_view bake_output_dir = {}) FO_TSA_EXCLUDES(_runtimeInitLocker, _assemblyLoadLocker);
    ptr<void> LoadDynamicAssembly(ptr<void> image, nptr<void> symbols) FO_TSA_EXCLUDES(_assemblyLoadLocker);
    auto ReadClientScriptsImage() -> vector<uint8_t>;
    void BindRequiredStuff();
    void Process() override;
    void SignalContinuationsReady();
    auto RegisterCallCompletion(function<void(bool)>& completion) -> uint64_t;
    FO_LTA_RUNS_SCRIPTS void CompleteCall(uint64_t id, bool success);
    void AddManagedGlobalFunc(unique_ptr<ScriptFuncDesc> desc);
    void AdoptPersistentGcHandle(uint32_t gc_handle);
    void BuildAbiTables();
    void AddInnerEntityVisits(uint64_t count);
    void AcquireEntityReference(ptr<const Entity> entity) noexcept;
    void ReleaseEntityReference(ptr<const Entity> entity) noexcept;
    void StopEntityFinalizerReleases();

private:
    vector<nptr<void>> CreateLoadScope(const std::filesystem::path& host_assembly_path, const vector<std::filesystem::path>& assembly_paths, const vector<std::filesystem::path>& entry_assembly_paths) FO_TSA_EXCLUDES(_assemblyLoadLocker);
    void ReleaseLoadScope() noexcept;
    void InvokeInitializator(void* assembly, const char* method_name);
    void UnbindBackend();
    void EnableDeepEntityWrapperTracking();
    void BeginManagedTeardown();
    void ClearScriptStatics() noexcept;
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
    nptr<Entity> _globalEntity {};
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
    vector<unique_ptr<ScriptFuncDesc>> _globalFuncs {};
    vector<uint32_t> _persistentGcHandles {};
    uint32_t _loadScopeGcHandle {};
    unique_nptr<ManagedAbiRuntimeState> _abi {};
    unique_nptr<ManagedBackendCaches> _caches {};
};

FO_END_NAMESPACE

#endif
