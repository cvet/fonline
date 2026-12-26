// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"
#include "NativeScriptAbi.h"
#include "NativeScriptHost.h"
#include "ScriptSystem.h"

FO_BEGIN_NAMESPACE

// Native script library of one engine: the host table the library calls through and the library instance serving
// this engine. Destruction shuts the instance down while the host still accepts its calls; the library stays loaded
class NativeScriptBackend final : public ScriptSystemBackend
{
public:
    NativeScriptBackend(ptr<EngineMetadata> meta, nptr<GlobalSettings> settings, NativeScriptManifest manifest);
    NativeScriptBackend(const NativeScriptBackend&) = delete;
    NativeScriptBackend(NativeScriptBackend&&) noexcept = delete;
    auto operator=(const NativeScriptBackend&) -> NativeScriptBackend& = delete;
    auto operator=(NativeScriptBackend&&) noexcept -> NativeScriptBackend& = delete;
    FO_LTA_RUNS_SCRIPTS ~NativeScriptBackend() override;

    [[nodiscard]] auto GetHost() noexcept -> ptr<NativeScriptHost> { return _host.as_ptr(); }
    [[nodiscard]] auto GetOrigin() const noexcept -> const string& { return _origin; }

    // Accepts the library only for this engine's ABI, compatibility version, role and manifest, then runs its module
    // initializers; `origin` names the library in diagnostics
    FO_LTA_RUNS_SCRIPTS void Start(const FONativeScriptModuleInfo& module_info, string_view origin);

private:
    unique_ptr<NativeScriptHost> _host;
    nptr<const FONativeScriptModuleInfo> _moduleInfo {};
    nptr<void> _instance {};
    string _origin {};
};

FO_END_NAMESPACE

#endif
