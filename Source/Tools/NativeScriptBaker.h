// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "Baker.h"
#include "NativeScriptManifest.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptBakerException);

// One user module of a role library, which exports `void <Stem>Init(NativeApi::ModuleContext&)`
struct NativeScriptModuleSource
{
    string Path {};
    string ModuleName {};
    string InitName {};
};

// Generated sources, byte-equal for equal metadata and modules; `role_modules` maps each role to its modules in
// module name order. The project in `project_dir` spells paths relative to `source_dir`, the root a moved build overrides
auto GenerateNativeScriptApi(const EngineMetadata& meta, const NativeScriptManifest& manifest) -> string;
auto GenerateNativeScriptEntry(const NativeScriptManifest& manifest, const vector<NativeScriptModuleSource>& modules) -> string;
auto GenerateNativeScriptProject(string_view pack_name, string_view project_dir, string_view source_dir, string_view sdk_dir, const map<string, vector<NativeScriptModuleSource>>& role_modules) -> string;

// Hex key of everything a role library is compiled from apart from the toolchain: the generated sources, the module
// texts by module name and the SDK texts by file name, so libraries with equal keys are interchangeable
auto MakeNativeScriptRoleInputs(string_view pack_name, string_view role, string_view api, string_view entry, const vector<pair<string, string>>& module_texts, const vector<pair<string, string>>& sdk_texts) -> string;

// Module name from the `export module <name>;` declaration of a module interface unit
auto ParseNativeScriptModuleName(string_view source) -> optional<string>;

// Roles whose library a module joins: those its initializer `<Stem>Init` is defined for under the role macros SERVER,
// CLIENT, MAPPER and BAKER. Code outside role conditions joins Server, Client and Mapper, while Baker takes only code
// under a condition naming BAKER
auto GetNativeScriptModuleRoles(string_view path, string_view source) -> vector<string>;

// Module text as the library of a role compiles it, without the lines that the role macros exclude for that role
auto GetNativeScriptModuleRoleText(string_view path, string_view source, string_view role) -> string;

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
