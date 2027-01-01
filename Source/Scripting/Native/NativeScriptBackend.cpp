// FOnline Engine
// SPDX-License-Identifier: MIT

#include "NativeScriptBackend.h"

#if FO_NATIVE_SCRIPTING

#include "WorldChangeBan.h"

FO_BEGIN_NAMESPACE

NativeScriptBackend::NativeScriptBackend(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, NativeScriptManifest manifest) :
    _host {safe_alloc::make_unique<NativeScriptHost>(meta, settings, std::move(manifest))}
{
}

NativeScriptBackend::~NativeScriptBackend()
{
    // Captured references go back to the host here; engine-held callback records outlive it and refuse to run
    if (_moduleInfo && _instance) {
        WorldChangeBan change_ban {};
        _moduleInfo->Shutdown(_instance.get());
    }
}

void NativeScriptBackend::Start(const FONativeScriptModuleInfo& module_info, string_view origin)
{
    FO_TRACE_ZONE(Script);

    FO_VERIFY_AND_THROW(!_moduleInfo, "Native script library is already started", _origin);

    // Another layout may not even have the version and role pointers at these offsets
    if (module_info.StructSize < sizeof(FONativeScriptModuleInfo)) {
        throw NativeScriptHostException("Native script library module info is too small", origin, module_info.StructSize, sizeof(FONativeScriptModuleInfo));
    }
    if (module_info.AbiVersion != FO_NATIVE_SCRIPT_ABI_VERSION) {
        throw NativeScriptHostException("Native script library uses another ABI version", origin, module_info.AbiVersion, FO_NATIVE_SCRIPT_ABI_VERSION);
    }

    const NativeScriptManifest& manifest {_host->GetManifest()};
    string_view compatibility_version {module_info.CompatibilityVersion != nullptr ? string_view {module_info.CompatibilityVersion} : string_view {}};
    string_view metadata_version {module_info.MetadataVersion != nullptr ? string_view {module_info.MetadataVersion} : string_view {}};
    string_view role {module_info.Role != nullptr ? string_view {module_info.Role} : string_view {}};

    if (compatibility_version != FO_COMPATIBILITY_VERSION) {
        throw NativeScriptHostException("Native script library is built for another engine compatibility version", origin, compatibility_version, FO_COMPATIBILITY_VERSION);
    }
    if (role != manifest.Role) {
        throw NativeScriptHostException("Native script library is built for another role", origin, role, manifest.Role);
    }
    if (module_info.ManifestHash != manifest.Hash) {
        throw NativeScriptHostException("Native script library is built from other metadata; rebake it, and rebuild an executable that links it", origin, module_info.ManifestHash, manifest.Hash);
    }
    if (metadata_version != manifest.MetadataVersion) {
        throw NativeScriptHostException("Native script library is built in another bake than its metadata; rebake it, and rebuild an executable that links it", origin, metadata_version, manifest.MetadataVersion);
    }

    FO_VERIFY_AND_THROW(module_info.Init != nullptr && module_info.Shutdown != nullptr, "Native script library has no init or shutdown entry", origin);

    _moduleInfo = &module_info;
    _origin = origin;

    vector<uint8_t> error {};
    FONativeSink error_sink {MakeNativeScriptSink(error)};

    void* instance {};
    _host->SetLibraryInitializing(true);
    int32_t status {module_info.Init(_host->GetApi().get(), &instance, &error_sink)};
    _host->SetLibraryInitializing(false);

    if (status != FO_NATIVE_SCRIPT_OK) {
        string message {error.begin(), error.end()};
        throw NativeScriptHostException("Native script library init failed", origin, message);
    }

    _instance = instance;
    _host->VerifyRemoteCallHandlers();

    logging::write("Native scripting: {} library started from {}", manifest.Role, origin);
}

FO_END_NAMESPACE

#endif
