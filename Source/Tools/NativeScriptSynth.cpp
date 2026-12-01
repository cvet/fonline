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

// Code emitters for the native scripting surface (`NativeApi.<Target>.cppm`, `NativeApi_ContextRpcMethods.h`, `NativeBindings-<Target>.cpp`),
// run by `LF_NativeScriptSynth` at engine codegen time from `EngineMetadata` and a pre-scanned user-module list; links `CommonLib` only

#include "NativeScriptSynth.h"

#if FO_NATIVE_SCRIPTING

// The one heavyweight standard header the engine deliberately keeps out of BasicCore.h: only the module
// scanner below needs it, and pulling <regex> into every translation unit costs more than it saves
#include <regex>

FO_BEGIN_NAMESPACE

// `export module <Path.Components>;`
static const std::regex MODULE_NAME_REGEX {R"(\bexport\s+module\s+([A-Za-z_][\w.]*)\s*;)"};

// `import NativeApi.<Role>;` (optionally re-exported). User modules must import the API that matches
// their source folder and declared role
static const std::regex NATIVE_API_IMPORT_REGEX {R"(\b(?:export\s+)?import\s+NativeApi\.([A-Za-z_]\w*)\s*;)"};

// `export void <Name>(... ModuleInitContext ... &)` — tolerates `const &` / east-const / namespace
// qualification variants on the parameter
static const std::regex MODULE_INIT_REGEX {R"(\bexport\s+void\s+([A-Za-z_]\w*)\s*\([^)]*ModuleInitContext[^)]*&[^)]*\))"};

static auto StripComments(string_view src) -> string;
static auto DetectRoleFromModuleName(string_view module_name) -> string;

auto GetNativeScriptRoles() -> const vector<string>&
{
    static const vector<string> roles {"Common", "Server", "Client", "Mapper", "Baker"};
    return roles;
}

auto ScanNativeScriptModuleSource(string_view source, string_view source_path, string_view file_name, string_view expected_role) -> NativeScriptModuleScan
{
    FO_TRACE_ZONE(Script);

    const string clean = StripComments(source);
    string module_name;
    std::cmatch module_match;

    if (std::regex_search(clean.data(), clean.data() + clean.size(), module_match, MODULE_NAME_REGEX)) {
        module_name = string {module_match[1].first, module_match[1].second};
    }

    if (module_name.empty()) {
        throw NativeScriptSynthException("Native script module has no `export module ...;` declaration", source_path);
    }

    const string role = DetectRoleFromModuleName(module_name);

    if (role.empty()) {
        throw NativeScriptSynthException("Native script module name must match `NativeScripts.User.<Role>.<Name>`", source_path, module_name);
    }

    if (role != expected_role) {
        throw NativeScriptSynthException("Native script module role doesn't match its source folder", source_path, role, expected_role);
    }

    std::cmatch import_match;

    if (!std::regex_search(clean.data(), clean.data() + clean.size(), import_match, NATIVE_API_IMPORT_REGEX)) {
        throw NativeScriptSynthException("Native script module must import its role API", source_path, strex("NativeApi.{}", expected_role));
    }

    const string imported_role {import_match[1].first, import_match[1].second};

    if (imported_role != expected_role) {
        throw NativeScriptSynthException("Native script API import doesn't match its source folder", source_path, imported_role, expected_role);
    }

    NativeScriptModuleScan result;
    result.Module = module_name;
    const auto begin = std::cregex_iterator(clean.data(), clean.data() + clean.size(), MODULE_INIT_REGEX);
    const auto end = std::cregex_iterator();

    for (auto it = begin; it != end; ++it) {
        const auto& match = *it;
        string fn_name {match[1].first, match[1].second};
        result.Inits.push_back(NativeScriptModuleInit {module_name, std::move(fn_name), string {file_name}});
    }

    if (result.Inits.empty()) {
        throw NativeScriptSynthException("Native script module has no exported `void ...(const ModuleInitContext&)` initializer", source_path, module_name);
    }

    return result;
}

auto ScanNativeScriptModules(const std::filesystem::path& native_scripts_dir) -> unordered_map<string, vector<NativeScriptModuleInit>>
{
    FO_TRACE_ZONE(Script);

    unordered_map<string, vector<NativeScriptModuleInit>> result;

    for (const auto& role : GetNativeScriptRoles()) {
        result[role] = {};
    }

    if (native_scripts_dir.empty() || !std::filesystem::exists(native_scripts_dir)) {
        return result;
    }

    unordered_map<string, string> module_sources;
    unordered_map<string, string> init_sources;

    for (const auto& role : GetNativeScriptRoles()) {
        const auto role_dir = native_scripts_dir / std::filesystem::path {role.c_str()};

        if (!std::filesystem::exists(role_dir)) {
            continue;
        }

        for (const auto& entry : std::filesystem::recursive_directory_iterator(role_dir)) {
            if (!entry.is_regular_file()) {
                continue;
            }

            const auto ext = entry.path().extension();

            if (ext != ".cppm" && ext != ".ixx") {
                continue;
            }

            const string source_path {entry.path().string()};
            std::ifstream file {entry.path(), std::ios::binary};

            if (!file) {
                throw NativeScriptSynthException("Unable to read native script module", source_path);
            }

            const string source {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            const string file_name {entry.path().filename().string()};
            auto scan = ScanNativeScriptModuleSource(source, source_path, file_name, role);
            const auto [module_it, module_inserted] = module_sources.emplace(scan.Module, source_path);

            if (!module_inserted) {
                throw NativeScriptSynthException("Duplicate native script module name", scan.Module, module_it->second, source_path);
            }

            auto& bucket = result[role];

            for (auto& init : scan.Inits) {
                const auto [init_it, init_inserted] = init_sources.emplace(init.Function, source_path);

                if (!init_inserted) {
                    throw NativeScriptSynthException("Duplicate native script initializer name", init.Function, init_it->second, source_path);
                }

                bucket.push_back(std::move(init));
            }
        }
    }

    for (auto& [role, modules] : result) {
        ignore_unused(role);
        std::ranges::sort(modules, [](const NativeScriptModuleInit& lhs, const NativeScriptModuleInit& rhs) { return std::tie(lhs.Module, lhs.Function, lhs.SourceFileName) < std::tie(rhs.Module, rhs.Function, rhs.SourceFileName); });
    }

    return result;
}

// Strip C-style block + line comments so a commented-out `export module ...;` or module init signature
// does not pollute the scan
static auto StripComments(string_view src) -> string
{
    string out;
    out.reserve(src.size());
    bool in_line = false;
    bool in_block = false;

    for (size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];

        if (in_line) {
            if (c == '\n') {
                in_line = false;
                out.push_back(c);
            }

            continue;
        }

        if (in_block) {
            if (c == '*' && i + 1 < src.size() && src[i + 1] == '/') {
                in_block = false;
                ++i;
            }

            continue;
        }

        if (c == '/' && i + 1 < src.size()) {
            if (src[i + 1] == '/') {
                in_line = true;
                ++i;
                continue;
            }

            if (src[i + 1] == '*') {
                in_block = true;
                ++i;
                continue;
            }
        }

        out.push_back(c);
    }

    return out;
}

// `NativeScripts.User.<Role>.<Name>` → "<Role>" (empty when the module name doesn't fit the shape)
static auto DetectRoleFromModuleName(string_view module_name) -> string
{
    constexpr string_view PREFIX = "NativeScripts.User.";

    if (!module_name.starts_with(PREFIX)) {
        return "";
    }

    const string_view tail = module_name.substr(PREFIX.size());
    const size_t dot = tail.find('.');

    if (dot == string_view::npos) {
        return "";
    }

    const string_view role_part = tail.substr(0, dot);

    for (const auto& role : GetNativeScriptRoles()) {
        if (role_part == role) {
            return role;
        }
    }

    return "";
}

// Map a codegen meta type to the C++ type of the native wrapper surface; nullopt for unsupported types so callers skip the entry
// `as_engine_ptr` yields `fo::` pointers instead of `NativeScripts::` wrappers, `pass_in` yields the input forms `string_view`, `readonly_vector` and `readonly_map`
static auto MetaToCpp(const EngineMetadata& meta, string_view meta_type, string_view target, bool as_engine_ptr, bool pass_in) -> optional<string>;

// Per-target engine class for an entity meta type: `Game` is the role's engine handle (`ServerEngine` / `ClientEngine` / `MapperEngine` / `BaseEngine`),
// other entities take the `ServerClassName` / `ClientClassName` recorded by `SetEntityClassNames` for the target
static auto EntityEngineClass(const EngineMetadata& meta, string_view entity, string_view target) -> string
{
    if (entity == "Game") {
        if (target == "Server") {
            return "FO_NAMESPACE_NAME::ServerEngine";
        }
        if (target == "Client") {
            return "FO_NAMESPACE_NAME::ClientEngine";
        }
        if (target == "Mapper") {
            return "FO_NAMESPACE_NAME::MapperEngine";
        }
        return "FO_NAMESPACE_NAME::BaseEngine";
    }
    const auto& type_desc = meta.GetEntityType(meta.Hashes.to_hashed_string(entity));
    if (target == "Server") {
        if (type_desc.ServerClassName.empty()) {
            return string("FO_NAMESPACE_NAME::") + string(entity);
        }
        return "FO_NAMESPACE_NAME::" + type_desc.ServerClassName;
    }
    if (target == "Client" || target == "Mapper") {
        if (type_desc.ClientClassName.empty()) {
            return string("FO_NAMESPACE_NAME::") + string(entity);
        }
        return "FO_NAMESPACE_NAME::" + type_desc.ClientClassName;
    }
    // Common (and the Baker shim): the specific class only when server and client agree on it, else `fo::Entity` —
    // neither `Server.h` nor `Client.h` is included for the Common target
    if (!type_desc.ServerClassName.empty() && type_desc.ServerClassName == type_desc.ClientClassName) {
        return "FO_NAMESPACE_NAME::" + type_desc.ServerClassName;
    }
    return "FO_NAMESPACE_NAME::Entity";
}

// Split a meta type into (base, is_ref). Trailing `.ref` segment
// flags a reference-passing slot
static auto StripRef(string_view meta_type) -> pair<string, bool>
{
    if (meta_type.ends_with(".ref")) {
        return {string(meta_type.substr(0, meta_type.size() - 4)), true};
    }
    return {string(meta_type), false};
}

// Split a string on a single-character delimiter, returning the parts
static auto SplitOn(string_view s, char delim) -> vector<string>
{
    vector<string> result;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == delim) {
            result.emplace_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    result.emplace_back(s.substr(start));
    return result;
}

// `NativeType` alias recorded for a meta value type (`ident` → `ident_t`), else the meta name; nullopt when the name isn't a value type
static auto ResolveValueTypeNative(const EngineMetadata& meta, string_view name) -> optional<string>
{
    const auto& layouts = meta.GetStructLayouts();
    const auto it = layouts.find(string(name));
    if (it == layouts.end()) {
        return std::nullopt;
    }
    return it->second.NativeType.empty() ? string(name) : it->second.NativeType;
}

static auto MetaToCpp(const EngineMetadata& meta, string_view meta_type, string_view target, bool as_engine_ptr, bool pass_in) -> optional<string>
{
    static const unordered_map<string_view, string_view> kSimpleTypeMap = {
        {"void", "void"},
        {"bool", "bool"},
        {"int8", "int8_t"},
        {"uint8", "uint8_t"},
        {"int16", "int16_t"},
        {"uint16", "uint16_t"},
        {"int32", "int32_t"},
        {"uint32", "uint32_t"},
        {"int64", "int64_t"},
        {"uint64", "uint64_t"},
        {"float32", "FO_NAMESPACE_NAME::float32_t"},
        {"float64", "FO_NAMESPACE_NAME::float64_t"},
        {"string", "FO_NAMESPACE_NAME::string"},
        {"hstring", "FO_NAMESPACE_NAME::hstring"},
        {"any", "FO_NAMESPACE_NAME::any_t"},
    };

    const auto [base, is_ref] = StripRef(meta_type);
    const auto parts = SplitOn(base, '.');
    const string& head = parts[0];

    // Engine convention: pass-in string / any becomes `string_view`.
    // Return types and ref parameters stay `string` / `any_t`
    if ((head == "string" || head == "any") && pass_in && !is_ref) {
        string result = "FO_NAMESPACE_NAME::string_view";
        if (is_ref) {
            result += "&";
        }
        return result;
    }

    string result;
    if (const auto it = kSimpleTypeMap.find(head); it != kSimpleTypeMap.end()) {
        result = string(it->second);
    }
    else if (meta.IsValidEntityType(head)) {
        if (as_engine_ptr) {
            result = EntityEngineClass(meta, head, target) + "*";
        }
        else {
            result = string("NativeScripts::") + head;
        }
    }
    else if (head == "Entity") {
        result = as_engine_ptr ? "FO_NAMESPACE_NAME::Entity*" : "NativeScripts::Entity";
    }
    else if (head == "SELF_ENTITY") {
        // Inside callback signatures `ScriptSelfEntity*` is the engine's base `Entity*` typedef;
        // callbacks marshal through the base pointer and user code downcasts in the lambda body
        result = "FO_NAMESPACE_NAME::Entity*";
    }
    else if (const auto vt = ResolveValueTypeNative(meta, head); vt.has_value()) {
        result = "FO_NAMESPACE_NAME::" + *vt;
    }
    else if (meta.IsEntityRelative(head) || (meta.GetRefTypes().contains(head) && !meta.GetRefTypes().at(head).Target.empty())) {
        // Heap-allocated engine objects accessed by pointer: engine ref types (`DialogPack`) and synthesized entity relatives (`ProtoCritter`)
        result = "FO_NAMESPACE_NAME::" + head + "*";
    }
    else if (head == "arr" && parts.size() >= 2) {
        // The inner type maps with as_engine_ptr=true so the instantiation matches what engine functions return (`vector<CritterView*>`)
        string inner_meta = parts[1];
        for (size_t i = 2; i < parts.size(); ++i) {
            inner_meta += "." + parts[i];
        }
        const auto inner = MetaToCpp(meta, inner_meta, target, true, false);
        if (!inner.has_value()) {
            return std::nullopt;
        }
        if (as_engine_ptr && pass_in && !is_ref) {
            result = "FO_NAMESPACE_NAME::readonly_vector<" + *inner + ">";
        }
        else {
            result = "FO_NAMESPACE_NAME::vector<" + *inner + ">";
        }
    }
    else if (head == "dict" && parts.size() >= 3) {
        const auto key = MetaToCpp(meta, parts[1], target, true, false);
        string value_meta = parts[2];
        for (size_t i = 3; i < parts.size(); ++i) {
            value_meta += "." + parts[i];
        }
        const auto value = MetaToCpp(meta, value_meta, target, true, false);
        if (!key.has_value() || !value.has_value()) {
            return std::nullopt;
        }
        if (as_engine_ptr && pass_in && !is_ref) {
            result = "FO_NAMESPACE_NAME::readonly_map<" + *key + ", " + *value + ">";
        }
        else {
            result = "FO_NAMESPACE_NAME::map<" + *key + ", " + *value + ">";
        }
    }
    else if (head == "callback" && parts.size() >= 2) {
        // callback.<Ret>|<Arg1>|<Arg2>|... — pipe-delimited inner
        string inner_raw = parts[1];
        for (size_t i = 2; i < parts.size(); ++i) {
            inner_raw += "." + parts[i];
        }
        const auto inner_parts = SplitOn(inner_raw, '|');
        vector<string> bridged;
        bridged.reserve(inner_parts.size());
        for (const auto& p : inner_parts) {
            if (p.empty()) {
                continue;
            }
            const auto mapped = MetaToCpp(meta, p, target, true, false);
            if (!mapped.has_value()) {
                return std::nullopt;
            }
            bridged.emplace_back(*mapped);
        }
        result = "FO_NAMESPACE_NAME::ScriptFunc<";
        for (size_t i = 0; i < bridged.size(); ++i) {
            if (i != 0) {
                result += ", ";
            }
            result += bridged[i];
        }
        result += ">";
    }
    else if (meta.GetAllEnums().contains(head) && meta.IsExportedEnum(head)) {
        // Engine-exported enums live in `fo::`; script-declared enums are bare names in user code and stay unmapped (nullopt)
        result = "FO_NAMESPACE_NAME::" + head;
    }
    else {
        return std::nullopt;
    }

    if (is_ref) {
        result += "&";
    }
    return result;
}

// Map an engine-resolved `ComplexTypeDesc` (the form `MethodDesc::Args` / `MethodDesc::Ret` carry) to a C++ type string,
// chaining through `MetaToCpp` for the base/key types; nullopt on unsupported types so callers can skip the method
static auto ComplexTypeToCpp(const EngineMetadata& meta, const ComplexTypeDesc& type, string_view target, bool as_engine_ptr, bool pass_in) -> optional<string>
{
    if (type.Kind == ComplexTypeKind::None) {
        return string("void");
    }

    auto base_name = [](const BaseTypeDesc& bt) -> string { return bt.Name; };

    switch (type.Kind) {
    case ComplexTypeKind::Simple:
        return MetaToCpp(meta, base_name(type.BaseType), target, as_engine_ptr, pass_in);
    case ComplexTypeKind::Array: {
        const auto inner = MetaToCpp(meta, base_name(type.BaseType), target, true, false);
        if (!inner.has_value()) {
            return std::nullopt;
        }
        if (as_engine_ptr && pass_in) {
            return string("FO_NAMESPACE_NAME::readonly_vector<") + *inner + ">";
        }
        return string("FO_NAMESPACE_NAME::vector<") + *inner + ">";
    }
    case ComplexTypeKind::Dict: {
        if (!type.KeyType.has_value()) {
            return std::nullopt;
        }
        const auto key = MetaToCpp(meta, base_name(*type.KeyType), target, true, false);
        const auto value = MetaToCpp(meta, base_name(type.BaseType), target, true, false);
        if (!key.has_value() || !value.has_value()) {
            return std::nullopt;
        }
        if (as_engine_ptr && pass_in) {
            return string("FO_NAMESPACE_NAME::readonly_map<") + *key + ", " + *value + ">";
        }
        return string("FO_NAMESPACE_NAME::map<") + *key + ", " + *value + ">";
    }
    case ComplexTypeKind::DictOfArray: {
        if (!type.KeyType.has_value()) {
            return std::nullopt;
        }
        const auto key = MetaToCpp(meta, base_name(*type.KeyType), target, true, false);
        const auto value = MetaToCpp(meta, base_name(type.BaseType), target, true, false);
        if (!key.has_value() || !value.has_value()) {
            return std::nullopt;
        }
        const string inner_vec = string("FO_NAMESPACE_NAME::vector<") + *value + ">";
        if (as_engine_ptr && pass_in) {
            return string("FO_NAMESPACE_NAME::readonly_map<") + *key + ", " + inner_vec + ">";
        }
        return string("FO_NAMESPACE_NAME::map<") + *key + ", " + inner_vec + ">";
    }
    case ComplexTypeKind::Callback: {
        if (!type.CallbackArgs) {
            return std::nullopt;
        }
        string result = "FO_NAMESPACE_NAME::ScriptFunc<";
        bool first = true;
        for (const auto& arg : *type.CallbackArgs) {
            const auto mapped = ComplexTypeToCpp(meta, arg, target, true, false);
            if (!mapped.has_value()) {
                return std::nullopt;
            }
            if (!first) {
                result += ", ";
            }
            result += *mapped;
            first = false;
        }
        result += ">";
        return result;
    }
    case ComplexTypeKind::None:
        return string("void");
    }
    return std::nullopt;
}

// Synthesize `NativeApi_ContextRpcMethods.h`, which `NativeScriptCore.h` includes inside the `struct ModuleInitContext` body: every
// line is an inline member (`<Name>(caller, args...)` and `Bind_<Name>(handler)` per native `///@ RemoteCall`), no namespace wrapper, class qualifier or `static`
auto SynthesizeNativeApiContextRpcMethods(const EngineMetadata& meta) -> string
{
    string body;
    body.reserve(2048);

    body += "// Generated by codegen.py — do not edit.\n";
    body += "// This file is `#include`-d INSIDE the `struct ModuleInitContext` body\n";
    body += "// in `NativeScriptCore.h`. Each line is an inline member definition of\n";
    body += "// `ModuleInitContext` — no namespace wrapper, no class qualifier.\n";
    body += "//\n";
    body += "// Adds typed `<Name>(caller, args...)` outbound and `Bind_<Name>(handler)`\n";
    body += "// inbound wrappers for every native-declared `///@ RemoteCall` tag.\n";
    body += "// Both forward to the generic `SendRemoteCall<Args...>` / `BindRemoteCall<Args...>`\n";
    body += "// member templates declared earlier in the struct body — call sites become\n";
    body += "// `ctx.<Name>(caller, args...)` / `ctx.Bind_<Name>(handler)`.\n";
    body += "\n";

    // Native-origin RemoteCalls carry `SubsystemHint == "native"` (from `///@ RemoteCall` in `.cppm`); AS-baked `.fos` ones carry
    // the `.fos` hint and are skipped (AS binds them itself). Dedupe by name across the outbound and inbound maps for a symmetric emit
    struct RcEntry
    {
        string Name;
        vector<ArgDesc> Args;
    };
    unordered_map<string, RcEntry> by_name;
    auto collect = [&](const auto& map) {
        for (const auto& [_hname, desc] : *map) {
            if (desc.SubsystemHint != "native") {
                continue;
            }
            const string name {desc.Name.as_str()};
            if (by_name.contains(name)) {
                continue;
            }
            by_name.emplace(name, RcEntry {name, desc.Args});
        }
    };
    collect(meta.GetOutboundRemoteCalls());
    collect(meta.GetInboundRemoteCalls());

    // Sort by name: the runtime metadata map is unordered, so lexicographic order is the only deterministic one
    vector<string> names;
    names.reserve(by_name.size());
    for (const auto& [name, _] : by_name) {
        names.emplace_back(name);
    }
    std::ranges::sort(names);

    for (const auto& name : names) {
        const auto& rc = by_name.at(name);

        vector<string> cpp_types;
        vector<pair<string, string>> cpp_params; // (type, name)
        bool skip = false;
        for (const auto& arg : rc.Args) {
            const auto cpp = ComplexTypeToCpp(meta, arg.Type, "Common", false, false);
            if (!cpp.has_value()) {
                body += "// skipped remote call: " + name + " (unsupported arg " + arg.Name + ")\n";
                skip = true;
                break;
            }
            cpp_types.emplace_back(*cpp);
            cpp_params.emplace_back(*cpp, arg.Name);
        }
        if (skip) {
            continue;
        }

        string type_list;
        for (size_t i = 0; i < cpp_types.size(); ++i) {
            if (i != 0) {
                type_list += ", ";
            }
            type_list += cpp_types[i];
        }
        string params_suffix;
        for (const auto& [type, pname] : cpp_params) {
            params_suffix += ", " + type + " " + pname;
        }
        string args_forward;
        for (const auto& [_type, pname] : cpp_params) {
            args_forward += ", " + pname;
        }

        // Outbound member function — compile-time-checked args,
        // forwards to the generic SendRemoteCall on the same context
        body += "void " + name + "(::FO_NAMESPACE_NAME::ptr<::FO_NAMESPACE_NAME::Entity> caller" + params_suffix + ") const {\n";
        body += "    SendRemoteCall<" + type_list + ">(\"" + name + "\", caller" + args_forward + ");\n";
        body += "}\n";

        // Inbound binder template — handler signature enforced by
        // the generic BindRemoteCall<Args...> instantiation
        body += "template<typename Handler>\n";
        body += "void Bind_" + name + "(Handler handler) const {\n";
        body += "    BindRemoteCall<" + type_list + ">(\"" + name + "\", std::move(handler));\n";
        body += "}\n";
    }

    // The blank line after the header comment belongs to the emitted layout, not to the header text
    return body;
}

// Declarations owned by each NativeApi.<Role> module; the caller embeds this union surface in a named-module purview
// with one NATIVE_SCRIPTS_TARGET_<ROLE> selector active
auto SynthesizeNativeApiSurface(const EngineMetadata& meta) -> string
{
    // Single-bin call: `meta` serves every target's wrapper bodies; callers holding separate role bins must use the multi-bin
    // overload to avoid cross-target type leakage
    return SynthesizeNativeApiSurface(meta, [](string_view) -> const EngineMetadata* { return nullptr; });
}

auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup) -> string
{
    // Two-arg call — every member of the per-target metadata is visible (an allowlist that always returns true)
    return SynthesizeNativeApiSurface(meta, target_meta_lookup, [](string_view, string_view, string_view) { return true; });
}

auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup, const function<bool(string_view target_name, string_view entity, string_view member)>& is_member_visible) -> string
{
    // Three-arg call — every target's wrapper bodies in one surface
    return SynthesizeNativeApiSurface(meta, target_meta_lookup, is_member_visible, string_view {});
}

auto SynthesizeNativeApiSurface(const EngineMetadata& meta, const function<const EngineMetadata*(string_view target_name)>& target_meta_lookup, const function<bool(string_view target_name, string_view entity, string_view member)>& is_member_visible, string_view only_target) -> string
{
    string body;
    body.reserve(8192);

    unordered_set<string> auto_property_enums;
    for (const auto& [type_name, _desc] : meta.GetEntityTypes()) {
        auto_property_enums.emplace(string {type_name.as_str()} + "Property");
    }

    // Open the NativeScripts namespace and emit the complete union surface
    body += "namespace NativeScripts {\n";
    body += "\n";

    // Forward-declare every wrapper class plus the generic `Entity` so bodies can refer to each other in any order regardless of
    // per-target gating; sorted lexicographically for a deterministic emission
    vector<string> wrapper_entity_names;
    for (const auto& [type_name, _type_desc] : meta.GetEntityTypes()) {
        wrapper_entity_names.emplace_back(type_name.as_str());
    }
    std::ranges::sort(wrapper_entity_names);
    body += "class Entity;\n";
    for (const auto& entity : wrapper_entity_names) {
        body += "class ";
        body += entity;
        body += ";\n";
    }
    body += "\n";
    body += "// Per-role public context. Engine startup and generated dispatchers pass\n";
    body += "// ModuleInitContextBase; this lightweight derived view adds the target-specific\n";
    body += "// Game wrapper without duplicating the shared context type across modules.\n";
    body += "struct ModuleInitContext : ModuleInitContextBase {\n";
    body += "    ModuleInitContext() noexcept = default;\n";
    body += "    ModuleInitContext(const ModuleInitContextBase& ctx) noexcept : ModuleInitContextBase {ctx} { }\n";
    body += "    [[nodiscard]] auto GetGame() const noexcept -> Game;\n";
    body += "};\n";
    body += "\n";

    // RefType aliases hide the pointer (`using DialogPack = fo::DialogPack*;`) so user code writes `DialogPack dp = ...`;
    // engine-exported only: user-origin `///@ RefType` tags have an empty `Target` and no `fo::<Name>` alias to chain through
    vector<string> ref_alias_names;
    for (const auto& [name, desc] : meta.GetRefTypes()) {
        if (desc.Target.empty()) {
            continue;
        }
        ref_alias_names.emplace_back(name);
    }
    std::ranges::sort(ref_alias_names);

    // An engine ref type declared in a role-only header resolves only in the targets whose module includes that header
    static const unordered_map<string_view, string_view> kRoleOnlyRefTypes {{"ServerImage", "NATIVE_SCRIPTS_TARGET_SERVER"}};
    for (const auto& name : ref_alias_names) {
        auto role_it = kRoleOnlyRefTypes.find(name);
        bool role_only {role_it != kRoleOnlyRefTypes.end()};

        if (role_only) {
            body += "#if defined(";
            body += role_it->second;
            body += ")\n";
        }

        body += "using ";
        body += name;
        body += " = FO_NAMESPACE_NAME::";
        body += name;
        body += "*;\n";

        if (role_only) {
            body += "#endif\n";
        }
    }
    if (!ref_alias_names.empty()) {
        body += "\n";
    }

    // Full `enum class Name : underlying { ... }` bodies for script-declared `///@ Enum` tags (exported enums live in engine headers);
    // auto-property enums (`<Entity>Property`) are `ScriptEnum_*` aliases owned by ScriptSystem.h and would conflict with a definition
    vector<string> user_enum_names;
    for (const auto& [enum_name, _entries] : meta.GetAllEnums()) {
        if (meta.IsExportedEnum(enum_name)) {
            continue;
        }
        if (auto_property_enums.contains(enum_name)) {
            continue;
        }
        user_enum_names.emplace_back(enum_name);
    }
    std::ranges::sort(user_enum_names);
    for (const auto& enum_name : user_enum_names) {
        nptr<const BaseTypeDesc> underlying = meta.GetEnumUnderlyingType(enum_name);
        if (!underlying) {
            continue;
        }
        string cpp_type;
        if (underlying->IsInt8) {
            cpp_type = "int8_t";
        }
        else if (underlying->IsUInt8) {
            cpp_type = "uint8_t";
        }
        else if (underlying->IsInt16) {
            cpp_type = "int16_t";
        }
        else if (underlying->IsUInt16) {
            cpp_type = "uint16_t";
        }
        else if (underlying->IsInt32) {
            cpp_type = "int32_t";
        }
        else if (underlying->IsUInt32) {
            cpp_type = "uint32_t";
        }
        else if (underlying->IsInt64) {
            cpp_type = "int64_t";
        }
        else if (underlying->IsUInt64) {
            cpp_type = "uint64_t";
        }
        else {
            cpp_type = "int32_t";
        }

        const auto& entries = meta.GetAllEnums().at(enum_name);
        // Entries come from an unordered_map: sort by value, then key, which matches `///@ Enum` source order for implicit numbering
        vector<pair<string, int32_t>> ordered_entries;
        ordered_entries.reserve(entries.size());
        for (const auto& [key, value] : entries) {
            ordered_entries.emplace_back(key, value);
        }
        std::ranges::sort(ordered_entries, [](const auto& lhs, const auto& rhs) { return lhs.second != rhs.second ? lhs.second < rhs.second : lhs.first < rhs.first; });

        body += "enum class ";
        body += enum_name;
        body += " : ";
        body += cpp_type;
        body += "\n{\n";
        for (const auto& [key, value] : ordered_entries) {
            body += "    ";
            body += key;
            body += " = ";
            body += strex("{}", value).str();
            body += ",\n";
        }
        body += "};\n";
        body += "\n";
    }

    // Settings accessors: exported settings (`///@ ExportSettings`) read a `GlobalSettings` field, user settings (`///@ Setting` in
    // `.cppm`) round-trip through `GetCustomSetting` / `SetCustomSetting`; engine typedefs are invisible in `NativeScripts::Settings`, hence the qualification
    auto base_type_to_cpp = [](const BaseTypeDesc& bt) -> string {
        if (bt.IsBool) {
            return "bool";
        }
        if (bt.IsInt8) {
            return "int8_t";
        }
        if (bt.IsUInt8) {
            return "uint8_t";
        }
        if (bt.IsInt16) {
            return "int16_t";
        }
        if (bt.IsUInt16) {
            return "uint16_t";
        }
        if (bt.IsInt32) {
            return "int32_t";
        }
        if (bt.IsUInt32) {
            return "uint32_t";
        }
        if (bt.IsInt64) {
            return "int64_t";
        }
        if (bt.IsUInt64) {
            return "uint64_t";
        }
        if (bt.IsSingleFloat) {
            return "FO_NAMESPACE_NAME::float32_t";
        }
        if (bt.IsDoubleFloat) {
            return "FO_NAMESPACE_NAME::float64_t";
        }
        if (bt.IsString) {
            return "FO_NAMESPACE_NAME::string";
        }
        if (bt.IsHashedString) {
            return "FO_NAMESPACE_NAME::hstring";
        }
        return "";
    };
    // `GetCustomSetting` parse expression for a user-origin setting's type; empty for unsupported types
    auto user_parse_expr = [](const BaseTypeDesc& bt, const string& setting_name, const string& cpp_type) -> string {
        const string getter = "engine->Settings->GetCustomSetting(\"" + setting_name + "\")";
        if (bt.IsBool) {
            return "FO_NAMESPACE_NAME::strvex(" + getter + ").to_bool()";
        }
        if (bt.IsString) {
            return getter;
        }
        if (bt.IsHashedString) {
            return ""; // hstring isn't a documented user setting path; skip
        }
        if (bt.IsSingleFloat) {
            return "FO_NAMESPACE_NAME::strvex(" + getter + ").to_float32()";
        }
        if (bt.IsDoubleFloat) {
            return "FO_NAMESPACE_NAME::strvex(" + getter + ").to_float64()";
        }
        if (bt.IsInt8 || bt.IsUInt8 || bt.IsInt16 || bt.IsUInt16 || bt.IsInt32 || bt.IsUInt32 || bt.IsInt64 || bt.IsUInt64) {
            return "FO_NAMESPACE_NAME::numeric_cast<" + cpp_type + ">(" + "FO_NAMESPACE_NAME::strvex(" + getter + ").to_int64())";
        }
        return "";
    };
    // `SetCustomSetting` expression: strings wrap directly, every other type round-trips through `strex("{}", value)`
    auto user_set_expr = [](const BaseTypeDesc& bt) -> string {
        if (bt.IsString) {
            return "FO_NAMESPACE_NAME::any_t(FO_NAMESPACE_NAME::string(value))";
        }
        // bool / numeric / float all round-trip through strex("{}", value).
        return "FO_NAMESPACE_NAME::any_t(FO_NAMESPACE_NAME::strex(\"{}\", value).str())";
    };

    vector<pair<string, string>> setting_emit; // (symbol, cpp_type)
    string settings_body;

    // Engine-exported settings (`///@ ExportSettings`) in lexicographic order
    vector<string> exported_setting_names;
    exported_setting_names.reserve(meta.GetExportedGameSettings().size());
    for (const auto& setting_name : meta.GetExportedGameSettings()) {
        exported_setting_names.emplace_back(setting_name);
    }
    std::ranges::sort(exported_setting_names);
    for (const auto& setting_name : exported_setting_names) {
        const auto dot = setting_name.find('.');
        if (dot == string::npos) {
            continue;
        }
        // Engine settings live in per-group structs on GlobalSettings, and the metadata name carries that
        // group: `Baking.BakeOutput` reads as `engine->Settings->Baking.BakeOutput`
        const string group_name = setting_name.substr(0, dot);
        const string field_name = setting_name.substr(dot + 1);
        string symbol = setting_name;
        std::ranges::replace(symbol, '.', '_');

        // Primitive fast path — `_exportedGameSettingsType`
        // populated for every primitive-typed exported setting
        string cpp_type;
        if (nptr<const BaseTypeDesc> prim = meta.FindExportedGameSettingType(setting_name); prim) {
            cpp_type = base_type_to_cpp(*prim);
        }
        // Fall through to `MetaToCpp` for what `base_type_to_cpp` doesn't know: complex types (`arr.string`, `dict.string.string`)
        // and value types (`ucolor`, `ipos32`), recorded as raw dot-syntax meta names
        if (cpp_type.empty()) {
            if (nptr<const string> type_name = meta.FindExportedGameSettingTypeName(setting_name); type_name) {
                if (const auto mapped = MetaToCpp(meta, *type_name, "Common", false, false); mapped.has_value()) {
                    cpp_type = *mapped;
                }
            }
        }
        if (cpp_type.empty()) {
            continue;
        }

        // Inline body: `engine->Settings-><Group>.<Field>`
        settings_body += "[[nodiscard]] inline auto ";
        settings_body += symbol;
        settings_body += "(::FO_NAMESPACE_NAME::ptr<::FO_NAMESPACE_NAME::BaseEngine> engine) noexcept -> ";
        settings_body += cpp_type;
        settings_body += " { return engine->Settings->";
        settings_body += group_name;
        settings_body += ".";
        settings_body += field_name;
        settings_body += "; }\n";
        setting_emit.emplace_back(std::move(symbol), cpp_type);
    }

    // User-origin settings (`///@ Setting` in user `.cppm`) emit a getter plus a `Set_<Symbol>` setter
    vector<string> user_setting_names;
    user_setting_names.reserve(meta.GetGameSettings().size());
    for (const auto& [name, _type_ptr] : meta.GetGameSettings()) {
        user_setting_names.emplace_back(name);
    }
    std::ranges::sort(user_setting_names);
    for (const auto& setting_name : user_setting_names) {
        const auto& gs_map = meta.GetGameSettings();
        const auto it = gs_map.find(setting_name);
        if (it == gs_map.end()) {
            continue;
        }
        const BaseTypeDesc& type = *it->second;
        const string cpp_type = base_type_to_cpp(type);
        if (cpp_type.empty()) {
            continue;
        }
        const string parse_expr = user_parse_expr(type, setting_name, cpp_type);
        if (parse_expr.empty()) {
            continue;
        }
        string symbol = setting_name;
        std::ranges::replace(symbol, '.', '_');
        // Getter — not `noexcept` (parsing can throw).
        settings_body += "[[nodiscard]] inline auto ";
        settings_body += symbol;
        settings_body += "(::FO_NAMESPACE_NAME::ptr<::FO_NAMESPACE_NAME::BaseEngine> engine) -> ";
        settings_body += cpp_type;
        settings_body += " { return ";
        settings_body += parse_expr;
        settings_body += "; }\n";
        // Setter — write through any_t-stringified value
        const string set_expr = user_set_expr(type);
        settings_body += "inline void Set_";
        settings_body += symbol;
        settings_body += "(::FO_NAMESPACE_NAME::ptr<::FO_NAMESPACE_NAME::BaseEngine> engine, ";
        settings_body += cpp_type;
        settings_body += " value) { engine->Settings->SetCustomSetting(\"";
        settings_body += setting_name;
        settings_body += "\", ";
        settings_body += set_expr;
        settings_body += "); }\n";
        setting_emit.emplace_back(symbol, cpp_type);
        setting_emit.emplace_back("Set_" + symbol, cpp_type);
    }

    if (!setting_emit.empty()) {
        // Accessors live at `NativeScripts::Settings::<Group_Field>`; the role cppm re-exports them by `using`
        body += "namespace Settings {\n";
        body += settings_body;
        body += "} // namespace Settings\n";
        body += "\n";
    }

    // Generic `Entity` wrapper over `fo::Entity`, the common base of every script-visible entity; available in every target
    body += "class Entity : public EntityWrapper<::FO_NAMESPACE_NAME::Entity> {\n";
    body += "public:\n";
    body += "    using EntityWrapper::EntityWrapper;\n";
    body += "};\n";
    body += "\n";

    // Per-target wrapper classes: each entity gets a body under `NATIVE_SCRIPTS_TARGET_<Target>` with the engine class from
    // `EntityEngineClass` as its `EntityWrapper` parameter; member declarations and definitions come from the role metadata below
    static const vector<pair<string_view, string_view>> kTargetGuards {
        {"Common", "NATIVE_SCRIPTS_TARGET_COMMON"},
        {"Server", "NATIVE_SCRIPTS_TARGET_SERVER"},
        {"Client", "NATIVE_SCRIPTS_TARGET_CLIENT"},
        {"Mapper", "NATIVE_SCRIPTS_TARGET_MAPPER"},
    };
    // Meta-type string of a `Property` in the codegen dot-shape (`arr.<inner>` / `dict.<key>.<inner>` / `dict.<key>.arr.<inner>`) for `MetaToCpp`
    auto property_meta_type = [](const FO_NAMESPACE Property& prop) -> string {
        const string& base_name = prop.GetBaseType().Name;
        if (prop.IsDictOfArray()) {
            return string {"dict."} + string {prop.GetDictKeyTypeName()} + ".arr." + base_name;
        }
        if (prop.IsDict()) {
            return string {"dict."} + string {prop.GetDictKeyTypeName()} + "." + base_name;
        }
        if (prop.IsArray()) {
            return "arr." + base_name;
        }
        return base_name;
    };

    // Get-accessor return type: scalar `string` / `any` properties return `string_view` (aliases the storage),
    // everything else takes the regular `MetaToCpp` type
    auto property_get_type = [&](const FO_NAMESPACE Property& prop, string_view target_name) -> optional<string> {
        if (!prop.IsArray() && !prop.IsDict() && !prop.IsDictOfArray()) {
            const string& base_name = prop.GetBaseType().Name;
            if (base_name == "string" || base_name == "any") {
                return string("FO_NAMESPACE_NAME::string_view");
            }
        }
        return MetaToCpp(meta, property_meta_type(prop), target_name, false, false);
    };

    // Helper: get the C++ Set-accessor param type for a Property
    auto property_set_type = [&](const FO_NAMESPACE Property& prop, string_view target_name) -> optional<string> { return MetaToCpp(meta, property_meta_type(prop), target_name, false, false); };

    // Proxy type for an event accessor: `EventProxy<flag, Args...>` for engine-exported events, `DynamicEventProxy<flag, Args...>` for user-origin ones
    auto build_event_proxy_type = [&](string_view target_name, bool is_global, bool exported, const vector<ArgDesc>& args) -> optional<string> {
        const string flag = is_global ? "true" : "false";
        string args_part = flag;
        for (const auto& a : args) {
            const auto mapped = ComplexTypeToCpp(meta, a.Type, target_name, false, true);
            if (!mapped.has_value()) {
                return std::nullopt;
            }
            args_part += ", " + *mapped;
        }
        if (exported) {
            return "::NativeScripts::EventProxy<" + args_part + ">";
        }
        return "::NativeScripts::DynamicEventProxy<" + args_part + ">";
    };

    // Out-of-class definition of one method; nullopt when an arg or return type has no `ComplexTypeToCpp` mapping,
    // in which case the caller emits a `// skipped` comment instead
    auto emit_method_definition = [&](string_view entity, string_view target_name, const MethodDesc& method) -> optional<string> {
        const auto ret_cpp = ComplexTypeToCpp(meta, method.Ret, target_name, false, false);
        if (!ret_cpp.has_value()) {
            return std::nullopt;
        }
        vector<pair<string, string>> arg_types;
        for (const auto& arg : method.Args) {
            const auto arg_cpp = ComplexTypeToCpp(meta, arg.Type, target_name, false, true);
            if (!arg_cpp.has_value()) {
                return std::nullopt;
            }
            arg_types.emplace_back(*arg_cpp, arg.Name);
        }

        // `_self` for `Game` is the engine handle itself; for other
        // entity wrappers the engine comes through `_self->GetEngine()`
        const string meta_expr = entity == "Game" ? "_self" : "_self.get_no_const()->GetEngine()";

        string params;
        for (size_t i = 0; i < arg_types.size(); ++i) {
            if (i != 0) {
                params += ", ";
            }
            params += arg_types[i].first;
            params += " ";
            params += arg_types[i].second;
        }
        string forward_args = "_self";
        for (const auto& [_t, name] : arg_types) {
            forward_args += ", ";
            forward_args += name;
        }
        const string lookup_line = "::FO_NAMESPACE_NAME::ptr<const ::FO_NAMESPACE_NAME::MethodDesc> m_ = "
                                   "::NativeScripts::Detail::LookupEntityMethod(" +
            meta_expr + ", \"" + string(entity) + "\", \"" + method.Name + "\");";

        string body_expr;
        if (*ret_cpp == "void") {
            body_expr = lookup_line + " ::NativeScripts::Detail::DispatchMethodVoid(m_, " + forward_args + ");";
        }
        else if (ret_cpp->starts_with("NativeScripts::")) {
            // Wrapper-typed return — dispatch yields the engine
            // pointer, which the wrapper braced-init wraps
            const auto engine_ret = ComplexTypeToCpp(meta, method.Ret, target_name, true, false);
            if (!engine_ret.has_value()) {
                return std::nullopt;
            }
            body_expr = lookup_line + " auto r_ = ::NativeScripts::Detail::DispatchMethod<" + *engine_ret + ">(m_, " + forward_args + "); return " + *ret_cpp + " { r_ };";
        }
        else {
            body_expr = lookup_line + " return ::NativeScripts::Detail::DispatchMethod<" + *ret_cpp + ">(m_, " + forward_args + ");";
        }

        return "inline auto " + string(entity) + "::" + method.Name + "(" + params + ") const -> " + *ret_cpp + " { " + body_expr + " }";
    };

    for (const auto& [target_name, guard] : kTargetGuards) {
        if (!only_target.empty() && target_name != only_target) {
            continue;
        }

        body += "#if defined(";
        body += guard;
        body += ")\n";

        // Phase 1: class declarations with inline method decls
        for (const auto& entity : wrapper_entity_names) {
            const string engine_class = EntityEngineClass(meta, entity, target_name);
            body += "// --- ";
            body += entity;
            body += " (";
            body += target_name;
            body += " target) ---\n";
            body += "class ";
            body += entity;
            body += " : public EntityWrapper<::";
            body += engine_class;
            body += "> {\n";
            body += "public:\n";
            body += "    using EntityWrapper::EntityWrapper;\n";
            if (entity == "Game" && target_name != "Common") {
                body += "    ";
                body += entity;
                body += "(::FO_NAMESPACE_NAME::ptr<::FO_NAMESPACE_NAME::BaseEngine> engine) noexcept :\n";
                body += "        EntityWrapper {static_cast<::";
                body += engine_class;
                body += "*>(engine.get_no_const())} {}\n";
            }
            // Per-target metadata bin, so the wrapper's members come from the matching role and Server-only types never leak into Client
            // Method names (and their `Set`-prefixed forms) shadow property accessors of the same name: the method wins, the property is skipped
            const EngineMetadata* per_target = target_meta_lookup(target_name);
            const EngineMetadata& body_meta = per_target != nullptr ? *per_target : meta;
            const auto& type_desc = body_meta.GetEntityType(body_meta.Hashes.to_hashed_string(entity));
            unordered_set<string> visible_method_names;
            for (const auto& method : type_desc.Methods) {
                visible_method_names.insert(method.Name);
                visible_method_names.insert("Set" + method.Name);
            }
            {
                const auto& prop_reg = type_desc.PropRegistrar;
                const size_t prop_count = prop_reg->GetPropertiesCount();
                for (size_t i = 0; i < prop_count; ++i) {
                    nptr<const Property> prop = prop_reg->GetPropertyByIndex(numeric_cast<int32_t>(i));
                    if (!prop) {
                        continue;
                    }
                    const string prop_name {prop->GetName()};
                    if (visible_method_names.contains("Get" + prop_name) || visible_method_names.contains("Set" + prop_name)) {
                        body += "    // skipped property (overshadowed by method): " + prop_name + "\n";
                        continue;
                    }
                    // Allowlist gate (intersection on the Common target); properties are queried under their setter name `Set<Name>`
                    if (!is_member_visible(target_name, entity, "Set" + prop_name)) {
                        continue;
                    }
                    const auto get_cpp = property_get_type(*prop, target_name);
                    const auto set_cpp = property_set_type(*prop, target_name);
                    if (!get_cpp.has_value() || !set_cpp.has_value()) {
                        body += "    // skipped property " + prop_name + "\n";
                        continue;
                    }
                    body += "    [[nodiscard]] auto Get";
                    body += prop_name;
                    body += "() const -> ";
                    body += *get_cpp;
                    body += ";\n";
                    body += "    auto Set";
                    body += prop_name;
                    body += "(";
                    body += *set_cpp;
                    body += " value) const -> void;\n";
                    body += "    [[nodiscard]] auto IsNonEmpty";
                    body += prop_name;
                    body += "() const noexcept -> bool;\n";
                }
            }
            // Event declarations: exported events get an `EventProxy` over the engine-side `EntityEventWrapper` member, user-origin
            // events a `DynamicEventProxy` that routes Subscribe/Fire through the runtime event system by name
            for (const auto& event_desc : type_desc.Events) {
                if (!is_member_visible(target_name, entity, event_desc.Name)) {
                    continue;
                }
                const auto proxy = build_event_proxy_type(target_name, type_desc.IsGlobal, event_desc.Exported, event_desc.Args);
                if (!proxy.has_value()) {
                    body += "    // skipped event " + event_desc.Name + "\n";
                    continue;
                }
                body += "    [[nodiscard]] auto ";
                body += event_desc.Name;
                body += "() const noexcept -> ";
                body += *proxy;
                body += ";\n";
            }
            // Method declarations; a method with an unmappable arg or return type is skipped with a `// skipped` comment. Definitions
            // come in phase 2, after every wrapper class is declared, so bodies may return or accept other wrappers by value
            for (const auto& method : type_desc.Methods) {
                // Target gate: `Common`-tagged methods show everywhere, side-tagged ones only on the matching target (Client also in Mapper)
                if (!method.Target.empty()) {
                    const bool ok = method.Target == "Common" || method.Target == target_name || (method.Target == "Client" && target_name == "Mapper");
                    if (!ok) {
                        continue;
                    }
                }
                if (!is_member_visible(target_name, entity, method.Name)) {
                    continue;
                }
                const auto ret_cpp = ComplexTypeToCpp(meta, method.Ret, target_name, false, false);
                if (!ret_cpp.has_value()) {
                    body += "    // skipped method " + method.Name + " (unsupported return type)\n";
                    continue;
                }
                vector<pair<string, string>> arg_types; // (cpp_type, name)
                bool ok = true;
                for (const auto& arg : method.Args) {
                    const auto arg_cpp = ComplexTypeToCpp(meta, arg.Type, target_name, false, true);
                    if (!arg_cpp.has_value()) {
                        ok = false;
                        break;
                    }
                    arg_types.emplace_back(*arg_cpp, arg.Name);
                }
                if (!ok) {
                    body += "    // skipped method " + method.Name + " (unsupported arg type)\n";
                    continue;
                }
                // `[[nodiscard]]` only on non-void returns
                if (*ret_cpp != "void") {
                    body += "    [[nodiscard]] auto ";
                }
                else {
                    body += "    auto ";
                }
                body += method.Name;
                body += "(";
                for (size_t i = 0; i < arg_types.size(); ++i) {
                    if (i != 0) {
                        body += ", ";
                    }
                    body += arg_types[i].first;
                    body += " ";
                    body += arg_types[i].second;
                }
                body += ") const -> ";
                body += *ret_cpp;
                body += ";\n";
            }
            body += "};\n";
        }

        // Phase 2: out-of-class definitions, once every wrapper class is complete. Same metadata bin as phase 1, otherwise a body
        // could land on a member the class never declared
        const EngineMetadata* body_per_target = target_meta_lookup(target_name);
        const EngineMetadata& phase2_meta = body_per_target != nullptr ? *body_per_target : meta;
        for (const auto& entity : wrapper_entity_names) {
            const auto& type_desc = phase2_meta.GetEntityType(phase2_meta.Hashes.to_hashed_string(entity));

            // Property bodies resolve `FindProperty(name)` per call: a process may host several engine instances with their own
            // registrars, so a cached pointer could belong to another instance. Dedup mirrors the decl phase: a shadowed property has no body
            unordered_set<string> body_visible_method_names;
            for (const auto& method : type_desc.Methods) {
                body_visible_method_names.insert(method.Name);
                body_visible_method_names.insert("Set" + method.Name);
            }
            {
                const auto& prop_reg = type_desc.PropRegistrar;
                const size_t prop_count = prop_reg->GetPropertiesCount();
                for (size_t i = 0; i < prop_count; ++i) {
                    nptr<const Property> prop = prop_reg->GetPropertyByIndex(numeric_cast<int32_t>(i));
                    if (!prop) {
                        continue;
                    }
                    const string prop_name {prop->GetName()};
                    if (body_visible_method_names.contains("Get" + prop_name) || body_visible_method_names.contains("Set" + prop_name)) {
                        continue;
                    }
                    if (!is_member_visible(target_name, entity, "Set" + prop_name)) {
                        continue;
                    }
                    const auto get_cpp = property_get_type(*prop, target_name);
                    const auto set_cpp = property_set_type(*prop, target_name);
                    if (!get_cpp.has_value() || !set_cpp.has_value()) {
                        body += "// skipped property body: " + entity + "::" + prop_name + "\n";
                        continue;
                    }
                    const string lookup_init = "::FO_NAMESPACE_NAME::nptr<const ::FO_NAMESPACE_NAME::Property> prop = _self->GetProperties()->GetRegistrar()->FindProperty(\"" + prop_name +
                        "\");\n"
                        "    FO_STRONG_ASSERT(prop, \"Native wrapper property is not registered\", \"" +
                        entity + "\", \"" + prop_name + "\")";
                    // Get
                    body += "inline auto " + entity + "::Get" + prop_name + "() const -> " + *get_cpp + " {\n";
                    body += "    " + lookup_init + ";\n";
                    body += "    return _self->GetProperties()->GetValueFast<" + *set_cpp + ">(prop);\n";
                    body += "}\n";
                    // Set
                    body += "inline auto " + entity + "::Set" + prop_name + "(" + *set_cpp + " value) const -> void {\n";
                    body += "    " + lookup_init + ";\n";
                    body += "    _self.get_no_const()->GetPropertiesForEdit()->SetValue(prop, value);\n";
                    body += "}\n";
                    // IsNonEmpty
                    body += "inline auto " + entity + "::IsNonEmpty" + prop_name + "() const noexcept -> bool {\n";
                    body += "    " + lookup_init + ";\n";
                    body += "    return _self->GetProperties()->GetRawDataSize(prop) != 0;\n";
                    body += "}\n";
                }
            }

            // Event bodies: `EventProxy {&_self->OnX}` for exported events, `DynamicEventProxy {_self, "OnX"}` for user-origin ones.
            // Exported events need the role's engine class header, so their bodies are skipped on the Common target
            for (const auto& event_desc : type_desc.Events) {
                if (!is_member_visible(target_name, entity, event_desc.Name)) {
                    continue;
                }
                if (event_desc.Exported && target_name == "Common") {
                    body += "// skipped engine event body on Common target: " + entity + "::" + event_desc.Name + "\n";
                    continue;
                }
                const auto proxy = build_event_proxy_type(target_name, type_desc.IsGlobal, event_desc.Exported, event_desc.Args);
                if (!proxy.has_value()) {
                    body += "// skipped event body: " + entity + "::" + event_desc.Name + "\n";
                    continue;
                }
                body += "inline auto " + entity + "::" + event_desc.Name + "() const noexcept -> " + *proxy + " { return " + *proxy + " {";
                if (event_desc.Exported) {
                    body += "&_self.get_no_const()->" + event_desc.Name;
                }
                else {
                    body += "static_cast<::FO_NAMESPACE_NAME::Entity*>(_self.get_no_const()), \"" + event_desc.Name + "\"";
                }
                body += "}; }\n";
            }

            for (const auto& method : type_desc.Methods) {
                if (!method.Target.empty()) {
                    const bool ok = method.Target == "Common" || method.Target == target_name || (method.Target == "Client" && target_name == "Mapper");
                    if (!ok) {
                        continue;
                    }
                }
                if (!is_member_visible(target_name, entity, method.Name)) {
                    continue;
                }
                const auto def = emit_method_definition(entity, target_name, method);
                if (!def.has_value()) {
                    body += "// skipped definition: " + entity + "::" + method.Name + "\n";
                    continue;
                }
                body += *def;
                body += "\n";
            }
        }

        // Per-target `ModuleInitContext::GetGame()` body; the `Game` wrapper's `ptr<BaseEngine>` ctor makes the braced-init valid
        // whatever the target's engine class
        body += "inline auto ModuleInitContext::GetGame() const noexcept -> Game { return Game {Engine}; }\n";

        body += "#endif // ";
        body += guard;
        body += "\n";
        body += "\n";
    }

    // Fallback wrappers for translation units that define no target macro (e.g. unit tests needing only the typenames):
    // bare `EntityWrapper` subclasses over the Common-target engine classes, no members of their own
    body += "#if !defined(NATIVE_SCRIPTS_TARGET_COMMON) && \\\n";
    body += "    !defined(NATIVE_SCRIPTS_TARGET_SERVER) && \\\n";
    body += "    !defined(NATIVE_SCRIPTS_TARGET_CLIENT) && \\\n";
    body += "    !defined(NATIVE_SCRIPTS_TARGET_MAPPER)\n";
    for (const auto& entity : wrapper_entity_names) {
        const string engine_class = EntityEngineClass(meta, entity, "Common");
        body += "// --- ";
        body += entity;
        body += " (fallback / no target) ---\n";
        body += "class ";
        body += entity;
        body += " : public EntityWrapper<::";
        body += engine_class;
        body += "> {\n";
        body += "public:\n";
        body += "    using EntityWrapper::EntityWrapper;\n";
        body += "};\n";
    }
    body += "inline auto ModuleInitContext::GetGame() const noexcept -> Game { return Game {Engine}; }\n";
    body += "#endif // fallback wrappers\n";
    body += "\n";

    body += "} // namespace NativeScripts\n";
    body += "\n";

    return body;
}

// Per-role dispatcher importing each user `.cppm` module and calling its `void <Init>(const ModuleInitContext&)` entry point.
// `RegisterNativeScriptModules_<Target>` is emitted even with no modules: startup glue calls it unconditionally
auto SynthesizeNativeBindings(string_view target, const vector<NativeScriptModuleInit>& modules) -> string
{
    string body;
    body.reserve(512 + modules.size() * 128);
    body += "// Generated by LF_NativeScriptSynth — do not edit.\n";
    body += "// Per-role dispatcher for the Native scripting ";
    body += target;
    body += " user library.\n";
    body += "// Calls each module init function — every user `.cppm` declares an exported\n";
    body += "// `void <Name>(const ModuleInitContext&)` that LF_NativeScriptSynth pattern-matched\n";
    body += "// while scanning the user source tree.\n";
    body += "#include \"NativeScriptCore.h\"\n";
    body += "\n";
    body += "#if FO_NATIVE_SCRIPTING\n";
    body += "\n";

    // One `import` per module: several init functions may live in the same `.cppm`
    unordered_set<string> imported_modules;
    for (const auto& entry : modules) {
        if (imported_modules.insert(entry.Module).second) {
            body += "import ";
            body += entry.Module;
            body += ";\n";
        }
    }
    if (!imported_modules.empty()) {
        body += "\n";
    }

    body += "// Linked into the matching engine library; invoked by ";
    body += target;
    body += " startup\n";
    body += "// glue via the dispatcher pointer passed to InitNativeScripting().\n";
    body += "extern \"C++\" void RegisterNativeScriptModules_";
    body += target;
    body += "(const ::NativeScripts::ModuleInitContextBase& ctx);\n";
    body += "void RegisterNativeScriptModules_";
    body += target;
    body += "(const ::NativeScripts::ModuleInitContextBase& ctx)\n";
    body += "{\n";
    if (modules.empty()) {
        body += "    (void) ctx; // no user modules under FO_NATIVE_SCRIPTS_DIR/";
        body += target;
        body += "/\n";
    }
    else {
        for (const auto& entry : modules) {
            body += "    ::";
            body += entry.Function;
            body += "(ctx); // (";
            body += entry.SourceFileName;
            body += ", module ";
            body += entry.Module;
            body += ")\n";
        }
    }
    body += "}\n";
    body += "\n";
    body += "#endif\n";
    return body;
}

// Complete per-role module from the union surface: the shared core stays in the global module,
// wrappers, settings and user enums attach to the named module
auto SynthesizeNativeApiModule(string_view target, const EngineMetadata& meta, string_view native_api_surface) -> string
{
    const string target_upper = strex(target).upper().str();
    string body;
    body.reserve(native_api_surface.size() + 2048);

    body += "// Generated by LF_NativeScriptSynth — do not edit.\n";
    body += "// Complete per-target C++20 module interface for native scripting.\n";
    body += "// Owns the role-specific wrappers, settings and user enums; user .cppm files only need\n";
    body += "// `import NativeApi.";
    body += target;
    body += ";` to get everything.\n";
    body += "\n";
    body += "module;\n";
    body += "\n";
    body += "// Select the matching wrapper block while synthesised declarations are\n";
    body += "// compiled in this module interface unit.\n";
    body += "#ifndef NATIVE_SCRIPTS_TARGET_";
    body += target_upper;
    body += "\n";
    body += "#  define NATIVE_SCRIPTS_TARGET_";
    body += target_upper;
    body += " 1\n";
    body += "#endif\n";
    body += "\n";
    body += "#include \"NativeScriptCore.h\"\n";
    body += "#if __has_include(\"ImGuiStuff.h\")\n";
    body += "#  include \"ImGuiStuff.h\"\n";
    body += "#endif\n";
    body += "#if __has_include(\"EntityProperties.h\")\n";
    body += "#  include \"EntityProperties.h\"\n";
    body += "#endif\n";
    body += "#if defined(NATIVE_SCRIPTS_TARGET_SERVER) && __has_include(\"Server.h\")\n";
    body += "#  include \"Server.h\"\n";
    body += "#endif\n";
    body += "#if defined(NATIVE_SCRIPTS_TARGET_CLIENT) && __has_include(\"Client.h\")\n";
    body += "#  include \"Client.h\"\n";
    body += "#endif\n";
    body += "#if defined(NATIVE_SCRIPTS_TARGET_MAPPER) && __has_include(\"Mapper.h\")\n";
    body += "#  include \"Mapper.h\"\n";
    body += "#endif\n";
    body += "\n";
    body += "export module NativeApi.";
    body += target;
    body += ";\n";
    body += "\n";
    body += "// Role-owned wrapper surface. Keeping these declarations in the named-module\n";
    body += "// purview gives Common/Server/Client/Mapper distinct, isolated wrapper types.\n";
    body += "export {\n";
    body += native_api_surface;
    body += "}\n";
    body += "\n";
    body += "// Re-export target-neutral bridge primitives declared by NativeScriptCore.h\n";
    body += "// in the global module fragment.\n";
    body += "export namespace NativeScripts\n";
    body += "{\n";
    body += "    using ::NativeScripts::ModuleInitContextBase;\n";
    body += "    using ::NativeScripts::ModuleInitFn;\n";
    body += "\n";
    body += "    using ::NativeScripts::EntityWrapper;\n";
    body += "    using ::NativeScripts::EventProxy;\n";
    body += "    using ::NativeScripts::DynamicEventProxy;\n";
    body += "    using ::NativeScripts::MakeScriptFunc;\n";
    body += "    using ::NativeScripts::MakeGlobalScriptFunc;\n";
    body += "    using ::NativeScripts::SendRemoteCall;\n";
    body += "    using ::NativeScripts::BindRemoteCall;\n";
    body += "}\n";
    body += "\n";

    body += "// `NativeScripts::Detail` low-level RemoteCall codec templates.\n";
    body += "export namespace NativeScripts::Detail\n";
    body += "{\n";
    body += "    using ::NativeScripts::Detail::WriteRemoteCallArg;\n";
    body += "    using ::NativeScripts::Detail::ReadRemoteCallArg;\n";
    body += "}\n";
    body += "\n";

    // `fo::` re-export: C++20 modules don't carry `using namespace` across `import`, so every name user code reaches needs an `export using`.
    // The base set and the engine handles are hardcoded; value, ref and entity class names come from `EngineMetadata`
    vector<string> fo_re_exports;
    unordered_set<string> fo_seen;
    auto add_fo = [&](string_view name) {
        if (!name.empty() && fo_seen.insert(string(name)).second) {
            fo_re_exports.emplace_back(name);
        }
    };

    // Universal base set: names from Common.h and its direct dependencies, which every role compiles
    const array<string_view, 19> common_re_exports {"vector", "map", "unordered_map", "set", "unordered_set", "string", "string_view", "hstring", "strex", "strvex", "any_t", "timespan", "data_reader", "data_writer", "BaseEngine", "Entity", "GlobalSettings", "EngineMetadata", "numeric_cast"};
    for (const string_view name : common_re_exports) {
        add_fo(name);
    }
    // Per-role engine handle: the full definition sits under the role's own include, so re-export only the one the target has
    if (target == "Server") {
        add_fo("ServerEngine");
    }
    if (target == "Client" || target == "Mapper") {
        add_fo("ClientEngine");
    }
    if (target == "Mapper") {
        add_fo("MapperEngine");
    }

    // Per-target game entity classes: Server takes `ServerClassName`, Client and Mapper take `ClientClassName`; Common and Baker have
    // none. An empty class name means the entity has no wrapper for the role and is not re-exported
    if (target == "Server") {
        for (const auto& [_type_name, type_desc] : meta.GetEntityTypes()) {
            if (!type_desc.ServerClassName.empty()) {
                add_fo(type_desc.ServerClassName);
            }
        }
    }
    else if (target == "Client" || target == "Mapper") {
        for (const auto& [_type_name, type_desc] : meta.GetEntityTypes()) {
            if (!type_desc.ClientClassName.empty()) {
                add_fo(type_desc.ClientClassName);
            }
        }
    }

    // Value types (`///@ ExportValueType`): the `NativeType` alias when recorded (`ident` → `ident_t`), else the meta name.
    // `kClientOnlyValueTypes` live in Client/FontManager.h and Frontend/Application.h, so targets without those includes skip them
    static const unordered_set<string> kClientOnlyValueTypes {"TextFormat", "GamepadState", "FontOptions"};
    vector<string> vt_names;
    for (const auto& [meta_name, layout] : meta.GetStructLayouts()) {
        if (kClientOnlyValueTypes.contains(meta_name) && target != "Client" && target != "Mapper") {
            continue;
        }
        vt_names.emplace_back(layout.NativeType.empty() ? meta_name : layout.NativeType);
    }
    std::ranges::sort(vt_names);
    for (const auto& name : vt_names) {
        add_fo(name);
    }

    // Ref types (`///@ ExportRefType <Target> <Name>`): an empty `Target` marks a user-origin `.fos` type with no `fo::` alias — skip it,
    // re-exporting would not compile. `Common` types go everywhere, role-specific ones only to the matching cppm
    vector<string> rt_names;
    for (const auto& [name, desc] : meta.GetRefTypes()) {
        if (desc.Target.empty()) {
            continue;
        }
        if (desc.Target != "Common" && desc.Target != target) {
            continue;
        }
        rt_names.emplace_back(name);
    }
    std::ranges::sort(rt_names);
    for (const auto& name : rt_names) {
        add_fo(name);
    }
    body += "// Engine `fo::` namespace re-export — names user code reaches into directly.\n";
    body += "// `using namespace` directives don't cross module boundaries, so we re-export\n";
    body += "// each name through `export using` here. User .cppm files can then do\n";
    body += "// `using namespace fo;` after `import NativeApi.<Role>;` to get the same\n";
    body += "// unqualified ergonomics of the former generated header.\n";
    body += "export namespace fo\n";
    body += "{\n";
    for (const auto& name : fo_re_exports) {
        body += "    using ::FO_NAMESPACE_NAME::";
        body += name;
        body += ";\n";
    }
    body += "\n";
    body += "    // Comparison operators for engine types are free function templates declared in the\n";
    body += "    // global module fragment, so an importer cannot reach them through ADL alone. Without\n";
    body += "    // these, even a map lookup keyed by an engine string fails to compile in a user module.\n";
    body += "    using ::FO_NAMESPACE_NAME::operator==;\n";
    body += "    using ::FO_NAMESPACE_NAME::operator<=>;\n";
    body += "\n";
    body += "    // Logging is the one free-function surface a user module reaches for directly: a\n";
    body += "    // Baker-role module has no Game wrapper to log through, because the bake session has\n";
    body += "    // no runtime engine behind it.\n";
    body += "    namespace logging\n";
    body += "    {\n";
    body += "        using ::FO_NAMESPACE_NAME::logging::write;\n";
    body += "    }\n";
    body += "}\n";
    body += "\n";
    body += "// Sentinel constants for compile-time validation in importer TUs.\n";
    body += "export namespace NativeApi::";
    body += target;
    body += "\n";
    body += "{\n";
    body += "    // Identifier visible at compile time to importers — a `static_assert`\n";
    body += "    // against `kTargetName` catches mismatched import (e.g. a Common-target\n";
    body += "    // user TU accidentally importing `NativeApi.Server`).\n";
    body += "    inline constexpr const char* kTargetName = \"";
    body += target;
    body += "\";\n";
    body += "\n";
    body += "    // Bump on pipeline-shape changes that importers should detect.\n";
    body += "    inline constexpr int32_t kPipelineVersion = 2;\n";
    body += "}\n";
    return body;
}

FO_END_NAMESPACE

#endif // FO_NATIVE_SCRIPTING
