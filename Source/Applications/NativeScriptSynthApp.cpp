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

// `LF_NativeScriptSynth` is the sole generator of the native scripting sources: `NativeApi_ContextRpcMethods.h`, `NativeApi.<Target>.cppm` and `NativeBindings-<Role>.cpp`
// The CMake `NativeApiGeneration` custom command (Codegen.cmake) runs it after `CodeGeneration`; it links `CommonLib` + `NativeScriptSynth`, not the NativeScripting libraries

#include "Common.h"

#if FO_NATIVE_SCRIPTING

#include "Application.h"
#include "EngineBase.h"
#include "MetadataRegistration.h"
#include "NativeScriptSynth.h"

#include <filesystem>

FO_USING_NAMESPACE();

// Binary mode keeps the line endings host-independent, like codegen.py's output and the `write_file` helpers of `ASCompilerApp` / `BakerApp`
static void WriteOutput(string_view output_dir, string_view file_name, string_view body)
{
    FO_TRACE_ZONE(Script);

    const string path = strex(output_dir).combine_path(file_name).str();
    const string dir = strex(path).extract_dir().str();

    if (!dir.empty()) {
        const bool dir_ok = fs::create_directories(dir);
        FO_VERIFY_AND_THROW(dir_ok, "Failed to create the native script synthesis output directory", dir);
    }

    std::ofstream file {std::filesystem::path {fs::make_path(path)}, std::ios::binary | std::ios::trunc};
    FO_VERIFY_AND_THROW(file, "Failed to open the native script synthesis output file", path);
    file.write(body.data(), static_cast<std::streamsize>(body.size()));
    FO_VERIFY_AND_THROW(file, "Failed to write the native script synthesis output file", path, body.size());

    logging::write("NativeScriptSynth: emitted {} ({} bytes)", file_name, body.size());
}

// Deriving from `EngineMetadata` lets the stub registrator, which runs inside the constructor, receive the partially-constructed instance; `BakerServerEngine` does the same
// Common and Baker targets share this Server bin, so the server stub registration carries the metadata union that Common-target user code addresses
class StandaloneServerMetadata final : public EngineMetadata
{
public:
    StandaloneServerMetadata() :
        EngineMetadata([this] { RegisterServerStubMetadata(this, nullptr); })
    {
    }
};

class StandaloneClientMetadata final : public EngineMetadata
{
public:
    StandaloneClientMetadata() :
        EngineMetadata([this] { RegisterClientStubMetadata(this, nullptr); })
    {
    }
};

class StandaloneMapperMetadata final : public EngineMetadata
{
public:
    StandaloneMapperMetadata() :
        EngineMetadata([this] { RegisterMapperStubMetadata(this, nullptr); })
    {
    }
};

static auto BuildMetadata(string_view target) -> unique_ptr<EngineMetadata>
{
    FO_TRACE_ZONE(Script);

    if (target == "Client") {
        return safe_alloc::make_unique<StandaloneClientMetadata>();
    }
    if (target == "Mapper") {
        return safe_alloc::make_unique<StandaloneMapperMetadata>();
    }
    return safe_alloc::make_unique<StandaloneServerMetadata>();
}

// Per entity, the Server∩Client intersection of member names (methods, events, `Set<Name>` setters) is the platform-safe surface Common-target user code may address in any engine binary
// `is_member_visible` gates the Common wrapper bodies on it; the other targets see the unfiltered per-bin metadata
static auto BuildCommonAllowlist(const EngineMetadata& server, const EngineMetadata& client) -> unordered_map<string, unordered_set<string>>
{
    FO_TRACE_ZONE(Script);

    unordered_map<string, unordered_set<string>> result;
    for (const auto& [srv_hname, srv_desc] : server.GetEntityTypes()) {
        const string entity_name {srv_hname.as_str()};
        const auto& cli_types = client.GetEntityTypes();
        const auto cli_it = cli_types.find(client.Hashes.to_hashed_string(entity_name));
        if (cli_it == cli_types.end()) {
            continue;
        }
        unordered_set<string> cli_names;
        for (const auto& m : cli_it->second.Methods) {
            cli_names.insert(m.Name);
        }
        for (const auto& e : cli_it->second.Events) {
            cli_names.insert(e.Name);
        }
        {
            const auto& prop_reg = cli_it->second.PropRegistrar;
            for (size_t i = 0; i < prop_reg->GetPropertiesCount(); ++i) {
                nptr<const Property> prop = prop_reg->GetPropertyByIndex(numeric_cast<int32_t>(i));
                if (!prop) {
                    continue;
                }
                cli_names.insert("Set" + string {prop->GetName()});
            }
        }
        auto& entity_allow = result[entity_name];
        for (const auto& m : srv_desc.Methods) {
            if (cli_names.contains(m.Name)) {
                entity_allow.insert(m.Name);
            }
        }
        for (const auto& e : srv_desc.Events) {
            if (cli_names.contains(e.Name)) {
                entity_allow.insert(e.Name);
            }
        }
        {
            const auto& prop_reg = srv_desc.PropRegistrar;
            for (size_t i = 0; i < prop_reg->GetPropertiesCount(); ++i) {
                nptr<const Property> prop = prop_reg->GetPropertyByIndex(numeric_cast<int32_t>(i));
                if (!prop) {
                    continue;
                }
                const string prop_name {prop->GetName()};
                if (cli_names.contains("Set" + prop_name)) {
                    entity_allow.insert("Set" + prop_name);
                }
            }
        }
    }
    return result;
}

// A bare `EngineMetadata` does not finalize itself: `FinalizeRegistration` is invoked by `BaseEngine`'s constructor, not by the stub registration, so settings can still be registered afterwards
// The union of all sides' settings lets every target's `.cppm` re-export the same flat `NativeScripts::Settings::*` surface
static void MergeSettings(EngineMetadata& recipient, const EngineMetadata& donor)
{
    FO_TRACE_ZONE(Script);

    const auto& donor_initial_values = donor.GetGameSettingsInitialValues();

    for (const auto& [name, type_ptr] : donor.GetGameSettings()) {
        if (recipient.GetGameSettings().contains(name)) {
            continue;
        }

        // Registration writes the type and the initial value together, so a setting without one means the
        // donor metadata is already inconsistent
        const auto initial_value_it = donor_initial_values.find(name);
        FO_STRONG_ASSERT(initial_value_it != donor_initial_values.end(), "Game setting has no recorded initial value", name);
        recipient.RegisterGameSetting(name, *type_ptr, initial_value_it->second);
    }

    for (const auto& name : donor.GetExportedGameSettings()) {
        if (recipient.IsExportedGameSetting(name)) {
            continue;
        }
        // Order matters: `SetExportedGameSettingType` / `SetExportedGameSettingTypeName` assert the setting is already in `_exportedGameSettings`
        recipient.MarkGameSettingAsExported(name);
        if (nptr<const BaseTypeDesc> type_desc = donor.FindExportedGameSettingType(name); type_desc) {
            recipient.SetExportedGameSettingType(name, *type_desc);
        }
        if (nptr<const string> type_name = donor.FindExportedGameSettingTypeName(name); type_name) {
            recipient.SetExportedGameSettingTypeName(name, *type_name);
        }
    }
}

#if !FO_TESTING_APP
int main(int argc, char** argv)
#else
[[maybe_unused]] static auto NativeScriptSynthApp(int argc, char** argv) -> int
#endif
{
    FO_TRACE_ZONE(Script);

    try {
        CommandLineArgs args {numeric_cast<int32_t>(argc), argv};
        InitApp(args, AppInitFlags::DisableLogTags);

        // argv: 1=output_dir, 2=native_scripts_dir (optional — empty when the project has no user native scripts)
        if (argc < 2) {
            logging::write("Usage: LF_NativeScriptSynth <output_dir> [<native_scripts_dir>]");
            exit_app(false);
        }

        const string output_dir = argv[1];
        const string native_scripts_dir = argc >= 3 ? string {argv[2]} : string {};
        logging::write("NativeScriptSynth: output dir = {}", output_dir);
        if (!native_scripts_dir.empty()) {
            logging::write("NativeScriptSynth: native scripts dir = {}", native_scripts_dir);
        }

        // One bin per side, registered by its matching stub; each bin initially carries only its own side's settings
        auto meta_server = BuildMetadata("Server");
        auto meta_client = BuildMetadata("Client");
        auto meta_mapper = BuildMetadata("Mapper");

        // Every target re-exports the union of all sides' settings: Common-target user code may read `Settings::Client_Foo` although `Client_Foo` is client-side
        // so the other sides' settings are merged into each bin before synthesis
        MergeSettings(*meta_server, *meta_client);
        MergeSettings(*meta_server, *meta_mapper);
        MergeSettings(*meta_client, *meta_server);
        MergeSettings(*meta_client, *meta_mapper);
        MergeSettings(*meta_mapper, *meta_server);
        MergeSettings(*meta_mapper, *meta_client);

        // Wrapper bodies take their members from the matching role's bin so Server-only types (e.g. `OnStaticItemWalk` referencing `fo::StaticItem*`) stay out of Client/Mapper
        // `nullptr` for Common makes the synth fall back to the passed `meta`, the server bin carrying the union that Common/Baker user code addresses
        const auto target_meta_lookup = [&](string_view target) -> const EngineMetadata* {
            if (target == "Server") {
                return meta_server.get();
            }
            if (target == "Client") {
                return meta_client.get();
            }
            if (target == "Mapper") {
                return meta_mapper.get();
            }
            // "Common" falls back to the passed `meta`, the union bin, as does any unknown target
            return nullptr;
        };
        // The Common wrapper may reference only the members present on both sides
        const auto common_allowlist = BuildCommonAllowlist(*meta_server, *meta_client);
        const auto is_member_visible = [&](string_view target, string_view entity, string_view member) -> bool {
            if (target != "Common") {
                return true;
            }
            const auto it = common_allowlist.find(string(entity));
            if (it == common_allowlist.end()) {
                return false;
            }
            return it->second.contains(string(member));
        };
        // The RPC methods header comes off the server bin, the metadata union
        WriteOutput(output_dir, "NativeApi_ContextRpcMethods.h", SynthesizeNativeApiContextRpcMethods(*meta_server));

        // Client/Mapper `.cppm` modules come off their own bin so `import NativeApi.Client;` resolves to `CritterView` rather than `Critter`;
        // Common, Server and Baker share the server bin, the server-side-flavored space their wrappers live in
        for (const auto& target : {"Common", "Server", "Client", "Mapper", "Baker"}) {
            ptr<EngineMetadata> target_meta = meta_server;
            if (string_view {target} == "Client") {
                target_meta = meta_client;
            }
            else if (string_view {target} == "Mapper") {
                target_meta = meta_mapper;
            }
            // The surface is synthesized per target rather than once and shared: the role library
            // compiles only its own target's bodies, and the rest would just be preprocessed away
            const string native_api_surface = SynthesizeNativeApiSurface(*meta_server, target_meta_lookup, is_member_visible, target);
            const string stub_name = strex("NativeApi.{}.cppm", target).str();
            WriteOutput(output_dir, stub_name, SynthesizeNativeApiModule(target, *target_meta, native_api_surface));
        }

        // `NativeBindings-<Role>.cpp` dispatchers come from the user `.cppm` tree bucketed by role; every role gets one, empty when it has no user modules,
        // so the `RegisterNativeScriptModules_<Role>` symbols resolve at engine link time
        const auto role_modules = ScanNativeScriptModules(std::filesystem::path {fs::make_path(native_scripts_dir)});

        for (const auto& role : GetNativeScriptRoles()) {
            const auto it = role_modules.find(role);
            const auto& modules = it != role_modules.end() ? it->second : vector<NativeScriptModuleInit> {};
            const string bindings_name = "NativeBindings-" + role + ".cpp";
            WriteOutput(output_dir, bindings_name, SynthesizeNativeBindings(role, modules));
        }

        logging::write("NativeScriptSynth: done");
        exit_app(true);
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

#endif // FO_NATIVE_SCRIPTING
