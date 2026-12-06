// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "Baker.h"
#include "NativeScriptManifest.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptBakerException);

// One user module of a role library: `Dir` is the source folder (Common or a role) and the module exports
// `void <Stem>Init(NativeApi::ModuleContext&)`
struct NativeScriptModuleSource
{
    string Path {};
    string Dir {};
    string ModuleName {};
    string InitName {};
};

// Generated sources of the native script libraries. Every function is deterministic for its inputs, so equal
// metadata and modules yield byte-equal sources. `role_modules` maps each built role to its modules, Common first
auto GenerateNativeScriptApi(const EngineMetadata& meta, const NativeScriptManifest& manifest) -> string;
auto GenerateNativeScriptEntry(const NativeScriptManifest& manifest, const vector<NativeScriptModuleSource>& modules) -> string;
auto GenerateNativeScriptProject(string_view pack_name, string_view sdk_dir, const map<string, vector<NativeScriptModuleSource>>& role_modules) -> string;

// Module name from the `export module <name>;` declaration of a module interface unit
auto ParseNativeScriptModuleName(string_view source) -> optional<string>;

// Generates the native API of every role from the baked metadata and builds the role libraries of this platform
class NativeScriptBaker final : public BaseBaker
{
public:
    static constexpr string_view NAME {"NativeScript"};
    static constexpr int32_t ORDER {3};

    explicit NativeScriptBaker(shared_ptr<BakingContext> ctx);
    NativeScriptBaker(const NativeScriptBaker&) = delete;
    NativeScriptBaker(NativeScriptBaker&&) noexcept = delete;
    auto operator=(const NativeScriptBaker&) = delete;
    auto operator=(NativeScriptBaker&&) noexcept = delete;
    ~NativeScriptBaker() override;

    [[nodiscard]] auto GetName() const -> string_view override { return NAME; }
    // Order 3: after Metadata (1), whose output the generated API reflects
    [[nodiscard]] auto GetOrder() const -> int32_t override { return ORDER; }

    void BakeFiles(const FileCollection& files, string_view target_path) const override;
};

FO_END_NAMESPACE

#endif
