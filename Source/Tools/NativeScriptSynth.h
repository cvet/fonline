//      __________        ___               ______            _
//     / ____/ __ \____  / (_)___  ___     / ____/___  ____ _(_)___  ___
//    / /_  / / / / __ \/ / / __ \/ _ \   / __/ / __ \/ __ `/ / __ \/ _ `
//   / __/ / /_/ / / / / / / / / /  __/  / /___/ / / / /_/ / / / / /  __/
//  /_/    \____/_/ /_/_/_/_/ /_/\___/  /_____/_/ /_/\__, /_/_/ /_/\___/
//                                                  /____/
// FOnline Engine
// https://fonline.ru
// https://github.com/cvet/fonline
//
// MIT License
//
// Copyright (c) 2006 - 2026, Anton Tsvetinskiy aka cvet <cvet@tut.by>
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
//

#pragma once

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "EngineBase.h"

FO_BEGIN_NAMESPACE

FO_DECLARE_EXCEPTION(NativeScriptSynthException);

// Native scripting emitters, decoupled from `BakingContext` / `FileCollection` so `LF_NativeScriptSynth` can run at codegen time, before the NativeScripting libraries compile
// Pure reads: `EngineMetadata` plus a pre-scanned module list in, textual file bodies out for the caller to write to disk; codegen.py emits none of this surface

// Union declaration surface embedded into each `NativeApi.<Role>` named-module purview
[[nodiscard]] auto SynthesizeNativeApiSurface(const EngineMetadata& meta) -> string;

// Multi-bin variant: wrapper bodies (methods, properties, events) take their metadata from `target_meta_lookup(target_name)`, falling back to `meta` on nullptr;
// the non-wrapper sections (forward decls, value type and enum aliases, settings, fallback `Detail`) always come from `meta`, the union/server bin, so Server-only types stay out of Client wrappers
[[nodiscard]] auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup) -> string;

// Three-arg variant adding a per-(target, entity, member-name) allowlist: a method, event or property setter whose `is_member_visible` returns false gets neither decl nor body;
// the Common target derives it from an intersection of member names across sides so Server-only methods like `Game::GetStaticItem` stay out of its wrappers
[[nodiscard]] auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup, const function<bool(string_view target_name, string_view entity, string_view member)>& is_member_visible) -> string;

// Four-arg variant emitting the wrapper bodies of `only_target` only; each role library compiles with its own `NATIVE_SCRIPTS_TARGET_*` macro and would preprocess the others away,
// so leaving them out keeps a role's module interface to the size it actually uses. An empty `only_target` emits every target
[[nodiscard]] auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup, const function<bool(string_view target_name, string_view entity, string_view member)>& is_member_visible, string_view only_target) -> string;

// One init entry per `export void <Function>(const ModuleInitContext&)` the scanner found, paired with the module name of its `export module NativeScripts.User.<Role>.<Name>;`
// `SourceFileName` feeds the diagnostic comment in the emitted dispatcher and holds only the basename, so the output stays stable across build tree relocations
struct NativeScriptModuleInit
{
    string Module;
    string Function;
    string SourceFileName;
};

// Role folders a user module may live under, in dispatch order
[[nodiscard]] auto GetNativeScriptRoles() -> const vector<string>&;

// One scanned `.cppm` / `.ixx`: the module it declares plus every initializer it exports
struct NativeScriptModuleScan
{
    string Module;
    vector<NativeScriptModuleInit> Inits;
};

// Checks a user module's source against the authoring contract: `export module NativeScripts.User.<Role>.<Name>;` matching `expected_role`, `import NativeApi.<Role>;`, at least one exported init
// Comments are stripped, so commented-out declarations do not count; `source_path` names the file in diagnostics, `file_name` goes on each init entry; violations throw `NativeScriptSynthException`
[[nodiscard]] auto ScanNativeScriptModuleSource(string_view source, string_view source_path, string_view file_name, string_view expected_role) -> NativeScriptModuleScan;

// Walks `native_scripts_dir` recursively and returns the scanned init entries bucketed by role, sorted for deterministic dispatch order; duplicate module or
// initializer names throw. Every recognized role is a key, with an empty vector when unused, so the caller emits a dispatcher per role and `RegisterNativeScriptModules_<Role>` always resolves
[[nodiscard]] auto ScanNativeScriptModules(const std::filesystem::path& native_scripts_dir) -> unordered_map<string, vector<NativeScriptModuleInit>>;

// Synthesizes `NativeBindings-<Target>.cpp`, the per-role dispatcher that imports each user module and calls its init function; `target` is one of Common, Server, Client, Mapper, Baker
// An empty `modules` vector is legal and yields an empty body (`(void) ctx;`) so the `RegisterNativeScriptModules_<Target>` symbol still resolves at link time
[[nodiscard]] auto SynthesizeNativeBindings(string_view target, const vector<NativeScriptModuleInit>& modules) -> string;

// Synthesizes `NativeApi_ContextRpcMethods.h`: typed RemoteCall wrappers (`<Name>(caller, args...)` outbound, `Bind_<Name>(handler)` inbound) on `ModuleInitContext`
// for every RemoteCall tagged `SubsystemHint == "native"`
[[nodiscard]] auto SynthesizeNativeApiContextRpcMethods(const EngineMetadata& meta) -> string;

// Synthesizes `NativeApi.<Target>.cppm`, the complete per-target C++20 module interface unit (`target` is one of Common, Server, Client, Mapper, Baker)
// `native_api_surface` is the in-memory union surface produced by `SynthesizeNativeApiSurface`
[[nodiscard]] auto SynthesizeNativeApiModule(string_view target, const EngineMetadata& meta, string_view native_api_surface) -> string;

FO_END_NAMESPACE

#endif // FO_NATIVE_SCRIPTING
