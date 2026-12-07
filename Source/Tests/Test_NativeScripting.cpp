// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_NATIVE_SCRIPTING

// The library side of the boundary compiles here as a plain header, the way a script library sees it
#include "NativeScriptSdk.h"

#include "catch_amalgamated.hpp"

#include "Test_BakerHelpers.h"

#include "Baker.h"
#include "NativeScriptBackend.h"
#include "NativeScriptBaker.h"
#include "NativeScriptManifest.h"

namespace NativeScriptingTests
{
    enum class SdkProbeKind : int16_t
    {
        Small = -2,
        Large = 700,
    };

    constexpr auto NativeTypeName(NativeApi::Detail::TypeTag<SdkProbeKind> /*tag*/) noexcept -> std::string_view
    {
        return "NativeTestKind";
    }
}

FO_BEGIN_NAMESPACE

namespace NativeScriptingTests
{
    using ::NativeScriptingTests::SdkProbeKind;

    // Server metadata of a project that declares an enum, a script setting, properties with a component and two remote calls
    // of its own; the property named Name meets NativeApi::Entity::GetName
    inline auto MakeMetadataResources() -> FileSystem
    {
        auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("NativeScriptingMetadata")};
        source->AddFile("Metadata.fometa-server",
            BakerTests::MakeMetadataBlob({
                {"Enum", {{"NativeTestKind", "int16", "Small", "-2", "Large", "700"}}},
                {"Setting", {{"NativeTest.Magic", "int32"}}},
                {"Property",
                    {
                        {"Critter", "Server", "int32", "NativeTestCounter", "Mutable"},
                        {"Critter", "Server", "string[]", "NativeTestLabels", "Mutable"},
                        {"Critter", "Server", "string", "Name", "Mutable"},
                        {"Critter", "Server", "bool", "NativeTestRole", "Component"},
                        {"Critter", "Server", "int32", "NativeTestRole.Level", "Mutable"},
                    }},
                {"RemoteCall", {{"NativeTestNotify", "Test", "Out", "int32", "", "target", "Limits", "0", "0"}, {"NativeTestReport", "Test", "In", "NativeTestKind", "", "caller", "Limits", "0", "0"}}},
            }));

        FileSystem resources {};
        resources.AddCustomSource(std::move(source));
        return resources;
    }

    inline auto FindManifestProperty(const NativeScriptManifest& manifest, string_view owner, string_view name) -> nptr<const NativeScriptManifestProperty>
    {
        auto it {std::ranges::find_if(manifest.Properties, [&](const NativeScriptManifestProperty& prop) { return prop.Owner == owner && prop.Name == name; })};
        return it != manifest.Properties.end() ? nptr<const NativeScriptManifestProperty> {&*it} : nullptr;
    }

    // Library state of the in-process probe module, kept apart from the engine so the boundary is the only link
    struct SdkProbe
    {
        std::vector<std::string> Log {};
        bool ThrowOnInit {};
        bool ShutdownCalled {};
        bool StateReleased {};
    };

    inline auto GetSdkProbe() -> SdkProbe&
    {
        static SdkProbe probe {};
        return probe;
    }

    // Per-engine module state the probe keeps through the context; its release is what the test observes
    class SdkProbeState final
    {
    public:
        SdkProbeState() = default;
        SdkProbeState(const SdkProbeState&) = delete;
        SdkProbeState(SdkProbeState&&) noexcept = delete;
        auto operator=(const SdkProbeState&) = delete;
        auto operator=(SdkProbeState&&) noexcept = delete;
        ~SdkProbeState() { GetSdkProbe().StateReleased = true; }

        [[nodiscard]] auto GetRequests() const noexcept -> int32_t { return _requests; }

        void Request() noexcept { _requests++; }

    private:
        int32_t _requests {};
    };

    inline auto RunSdkProbe(NativeApi::Detail::ContextBase& context) -> void
    {
        SdkProbe& probe {GetSdkProbe()};

        if (probe.ThrowOnInit) {
            throw NativeApi::ScriptError("Probe init refused");
        }

        context.Log("Native script probe started");

        NativeApi::HString hashed {context.Hash("NativeProbe::Name")};
        probe.Log.emplace_back(context.ResolveHash(hashed));

        // Every collection kind and an enum travel through the engine and back into the library
        auto sum_func {context.MakeGlobalScriptFunc("NativeProbe::Sum", [](std::vector<int32_t> values, std::map<std::string, int32_t> extra, SdkProbeKind kind) -> int32_t {
            int32_t sum {static_cast<int32_t>(kind)};

            for (int32_t value : values) {
                sum += value;
            }
            for (const auto& entry : extra) {
                sum += entry.second;
            }

            return sum;
        })};

        auto found_func {context.FindScriptFunc<int32_t(std::vector<int32_t>, std::map<std::string, int32_t>, SdkProbeKind)>("NativeProbe::Sum")};
        int32_t sum {found_func({1, 2, 3}, {{"a", 10}, {"b", 20}}, SdkProbeKind::Large)};
        probe.Log.emplace_back(std::to_string(sum));
        probe.Log.emplace_back(std::to_string(sum_func({}, {}, SdkProbeKind::Small)));

        auto join_func {context.MakeScriptFunc("NativeProbe::Join", [](std::vector<std::string> parts, NativeApi::HString separator) -> std::string {
            std::string result {};

            for (const std::string& part : parts) {
                result += part;
                result += std::to_string(separator.GetHash() != 0 ? 1 : 0);
            }

            return result;
        })};

        probe.Log.emplace_back(join_func({"x", "y"}, hashed));

        // Hashed containers key a hashed string the way its equality compares it
        std::unordered_set<NativeApi::HString> keys {hashed, hashed, NativeApi::HString {}};
        probe.Log.emplace_back(std::to_string(keys.size()));

        // A failure inside a library callback reaches the caller as a script error with the library message
        auto failing_func {context.MakeScriptFunc("NativeProbe::Fail", [](int32_t value) -> int32_t {
            if (value > 0) {
                throw NativeApi::ScriptError(std::string("Probe callback refused ") + std::to_string(value));
            }

            return value;
        })};

        try {
            (void)failing_func(7);
            probe.Log.emplace_back("no error");
        }
        catch (const NativeApi::ScriptError& ex) {
            probe.Log.emplace_back(std::string("error: ") + ex.what());
        }

        // Every request of one engine reaches the same state object
        context.GetModuleState<SdkProbeState>().Request();
        context.GetModuleState<SdkProbeState>().Request();
        probe.Log.emplace_back(std::to_string(context.GetModuleState<SdkProbeState>().GetRequests()));
    }

    inline auto InitSdkProbe(const FONativeScriptHostApi* host, void** instance, FONativeSink* error) noexcept -> int32_t
    {
        return NativeApi::Detail::InitInstance<NativeApi::Detail::ContextBase>(host, instance, error, [](NativeApi::Detail::ContextBase& context) { RunSdkProbe(context); });
    }

    inline void ShutdownSdkProbe(void* instance) noexcept
    {
        GetSdkProbe().ShutdownCalled = true;
        NativeApi::Detail::ShutdownInstance(instance);
    }

    inline auto MakeProbeModuleInfo(const NativeScriptManifest& manifest) -> FONativeScriptModuleInfo
    {
        return FONativeScriptModuleInfo {
            .StructSize = numeric_cast<uint32_t>(sizeof(FONativeScriptModuleInfo)),
            .AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION,
            .CompatibilityVersion = FO_COMPATIBILITY_VERSION,
            .Role = manifest.Role.c_str(),
            .ManifestHash = manifest.Hash,
            .Init = &InitSdkProbe,
            .Shutdown = &ShutdownSdkProbe,
        };
    }
}

TEST_CASE("NativeScriptManifest", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};

    SECTION("Equal metadata gives an equal manifest and every role its own hash")
    {
        NativeScriptManifest first {BuildNativeScriptManifest(engine, "Server")};
        NativeScriptManifest second {BuildNativeScriptManifest(engine, "Server")};
        NativeScriptManifest baker {BuildNativeScriptManifest(engine, "Baker")};

        CHECK(first.Hash == second.Hash);
        CHECK(first.Properties.size() == second.Properties.size());
        CHECK(first.Hash != baker.Hash);

        for (size_t i {0}; i < first.Properties.size(); i++) {
            CHECK(first.Properties[i].Id == numeric_cast<int32_t>(i));
        }
    }

    SECTION("Script declarations join the manifest")
    {
        NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};

        CHECK(std::ranges::find(manifest.Enums, "NativeTestKind") != manifest.Enums.end());
        CHECK(NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestCounter"));
        CHECK(NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestLabels"));

        // A component marker joins as a read-only flag, its members as ordinary properties
        nptr<const NativeScriptManifestProperty> component {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestRole")};
        REQUIRE(component);
        CHECK(component->IsComponent);
        CHECK_FALSE(component->Writable);

        nptr<const NativeScriptManifestProperty> component_member {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestRole.Level")};
        REQUIRE(component_member);
        CHECK_FALSE(component_member->IsComponent);
        CHECK(component_member->Writable);

        // Script and engine settings alike are configuration the library reads but never writes
        auto setting {std::ranges::find_if(manifest.Settings, [](const NativeScriptManifestSetting& entry) { return entry.Name == "NativeTest.Magic"; })};
        REQUIRE(setting != manifest.Settings.end());
        CHECK(setting->TypeName == "int32");

        auto engine_setting {std::ranges::find_if(manifest.Settings, [](const NativeScriptManifestSetting& entry) { return entry.Name == "Common.GameName"; })};
        CHECK(engine_setting != manifest.Settings.end());
    }

    SECTION("The baker role sees only enums and value types")
    {
        NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Baker")};

        CHECK(manifest.Entities.empty());
        CHECK(manifest.Properties.empty());
        CHECK(manifest.Methods.empty());
        CHECK(manifest.Settings.empty());
        CHECK(std::ranges::find(manifest.Enums, "NativeTestKind") != manifest.Enums.end());
    }
}

TEST_CASE("NativeScriptGenerator", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Server")};

    SECTION("The API module mirrors the metadata of its role")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        CHECK(api == GenerateNativeScriptApi(engine, manifest));
        CHECK(api.find("export module NativeApi;") != string::npos);
        CHECK(api.find("enum class NativeTestKind : int16_t") != string::npos);
        CHECK(api.find("class Critter : public Entity") != string::npos);
        CHECK(api.find("GetNativeTestCounter() const -> int32_t") != string::npos);
        CHECK(api.find("SetNativeTestLabels(const std::vector<std::string>& value) const") != string::npos);
        CHECK(api.find("Get_NativeTest_Magic() const -> int32_t") != string::npos);
        CHECK(api.find("Detail::GetSetting<int32_t>(_instance, ") != string::npos);
        CHECK(api.find("Set_NativeTest_Magic(") == string::npos);
        CHECK(api.find("Set_Common_GameName(") == string::npos);

        // Getters form the upper information block and alone carry the attribute; free functions go without it
        size_t critter_pos {api.find("class Critter : public Entity")};
        size_t last_getter {std::max(api.find("[[nodiscard]] auto GetNativeTestCounter() const", critter_pos), api.find("[[nodiscard]] auto GetNativeTestLabels() const", critter_pos))};
        size_t first_setter {std::min(api.find("void SetNativeTestCounter(", critter_pos), api.find("void SetNativeTestLabels(", critter_pos))};
        CHECK(last_getter != string::npos);
        CHECK(last_getter < first_setter);
        CHECK(api.find("[[nodiscard]] constexpr") == string::npos);

        // Declared argument names yield to the receiver parameter, and member signatures spell types qualified
        CHECK(api.find("void Send_NativeTestNotify(const Entity& target, const int32_t& target_) const;") != string::npos);
        CHECK(api.find("void Loopback_NativeTestReport(const Entity& caller, const NativeApi::NativeTestKind& caller_) const;") != string::npos);
        CHECK(api.find("class ModuleContext") != string::npos);
        CHECK(api.find(strex("ManifestHash {{0x{:016x}ULL}}", manifest.Hash).str()) != string::npos);
    }

    SECTION("Every manifest member gets a name in the API")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        // A component marker reads as Has<Component>(), its members carry the component name
        CHECK(api.find("[[nodiscard]] auto HasNativeTestRole() const -> bool;") != string::npos);
        CHECK(api.find("SetNativeTestRole(") == string::npos);
        CHECK(api.find("[[nodiscard]] auto GetNativeTestRole_Level() const -> int32_t;") != string::npos);
        CHECK(api.find("void SetNativeTestRole_Level(const int32_t& value) const;") != string::npos);

        // A property accessor yields its name to an Entity member or an engine method and takes the Property suffix
        CHECK(api.find("[[nodiscard]] auto GetNameProperty() const -> std::string;") != string::npos);
        CHECK(api.find("void SetName(const std::string& value) const;") != string::npos);
        CHECK(api.find("void SetDirProperty(const NativeApi::mdir& value) const;") != string::npos);
        CHECK(api.find("auto SetDir(") != string::npos);
        CHECK(api.find("is not generated") == string::npos);
    }

    SECTION("A member the API can't name fails the generation")
    {
        nptr<const NativeScriptManifestProperty> counter {NativeScriptingTests::FindManifestProperty(manifest, "Critter", "NativeTestCounter")};
        REQUIRE(counter);

        NativeScriptManifest broken {manifest};
        broken.Properties.emplace_back(*counter);
        CHECK_THROWS_AS(GenerateNativeScriptApi(engine, broken), NativeScriptBakerException);
    }

    SECTION("Engine value types keep their arithmetic")
    {
        string api {GenerateNativeScriptApi(engine, manifest)};

        CHECK(api.find("friend constexpr auto operator+(const ipos& left, const ipos& right) noexcept -> ipos { return ipos {static_cast<int32_t>(left.x + right.x), static_cast<int32_t>(left.y + right.y)}; }") != string::npos);
        CHECK(api.find("friend constexpr auto operator*=(fsize& left, float right) noexcept -> fsize& { return left = left * right; }") != string::npos);
        CHECK(api.find("friend constexpr auto operator-(const nanotime& left, const nanotime& right) noexcept -> timespan") != string::npos);
        CHECK(api.find("return synctime {((left.value * 1000000) + right.value) / 1000000}; }") != string::npos);
        CHECK(api.find("constexpr auto ToTimespan(const std::chrono::duration<Rep, Period>& duration) noexcept -> timespan") != string::npos);

        // The time points reference a complete timespan; map coordinates stay without arithmetic
        CHECK(api.find("struct timespan\n") < api.find("struct nanotime\n"));
        CHECK(api.find("struct timespan\n") < api.find("struct synctime\n"));
        CHECK(api.find("operator+(const mpos& left") == string::npos);
    }

    SECTION("The entry runs Common modules first and names its build")
    {
        vector<NativeScriptModuleSource> modules {
            {.Path = "NativeScripts/Common/Shared.cppm", .Dir = "Common", .ModuleName = "Shared", .InitName = "SharedInit"},
            {.Path = "NativeScripts/Server/Quests.cppm", .Dir = "Server", .ModuleName = "Game.Quests", .InitName = "QuestsInit"},
        };
        string entry {GenerateNativeScriptEntry(manifest, modules)};

        CHECK(entry.find("import Shared;\nimport Game.Quests;") != string::npos);
        CHECK(entry.find("SharedInit(context);\n        QuestsInit(context);") != string::npos);
        CHECK(entry.find(strex("\"{}\"", FO_COMPATIBILITY_VERSION).str()) != string::npos);
        CHECK(entry.find(strex("0x{:016x}ULL", manifest.Hash).str()) != string::npos);
        CHECK(entry.find("FONativeScriptGetModuleInfo_Server") != string::npos);

        map<string, vector<NativeScriptModuleSource>> role_modules {{"Server", modules}, {"Client", {modules.front()}}};
        string project {GenerateNativeScriptProject("NativeScripts", "C:/Sdk", role_modules)};

        CHECK(project.find("add_library(NativeScripts_Server ${FO_NATIVE_SCRIPT_LIBRARY_TYPE})") != string::npos);
        CHECK(project.find("add_library(NativeScripts_Client ${FO_NATIVE_SCRIPT_LIBRARY_TYPE})") != string::npos);
        CHECK(project.find("option(FO_NATIVE_SCRIPT_STATIC") != string::npos);
        CHECK(project.find("COMPILE_WARNING_AS_ERROR ON") != string::npos);
        CHECK(project.find("target_compile_options(NativeScripts_Server PRIVATE /utf-8 /W4)") != string::npos);
    }

    SECTION("Module names come from the module declaration")
    {
        CHECK(ParseNativeScriptModuleName("module;\n#include <vector>\nexport module Game.Quests;\nimport NativeApi;\n") == optional<string> {"Game.Quests"});
        CHECK(ParseNativeScriptModuleName("  export   module Single ;") == optional<string> {"Single"});
        CHECK_FALSE(ParseNativeScriptModuleName("module Implementation;").has_value());
        CHECK_FALSE(ParseNativeScriptModuleName("export module Bad-Name;").has_value());
    }
}

TEST_CASE("NativeScriptLibrary", "[native][scripting]")
{
    FileSystem resources {NativeScriptingTests::MakeMetadataResources()};
    BakerServerEngine engine {resources};
    engine.MapScriptTypes(&engine);

    NativeScriptManifest manifest {BuildNativeScriptManifest(engine, "Baker")};
    FONativeScriptModuleInfo module_info {NativeScriptingTests::MakeProbeModuleInfo(manifest)};
    NativeScriptingTests::SdkProbe& probe {NativeScriptingTests::GetSdkProbe()};
    probe = {};

    SECTION("A compatible library runs through the host and shuts down with its backend")
    {
        {
            NativeScriptBackend backend {&engine, nullptr, manifest};
            backend.Start(module_info, "probe");

            REQUIRE(probe.Log.size() == 7);
            CHECK(probe.Log[0] == "NativeProbe::Name");
            CHECK(probe.Log[1] == "736");
            CHECK(probe.Log[2] == "-2");
            CHECK(probe.Log[3] == "x1y1");
            CHECK(probe.Log[4] == "2");
            CHECK(probe.Log[5].find("Probe callback refused 7") != std::string::npos);
            CHECK(probe.Log[6] == "2");
            CHECK_FALSE(probe.ShutdownCalled);
            CHECK_FALSE(probe.StateReleased);
        }

        CHECK(probe.ShutdownCalled);
        CHECK(probe.StateReleased);
    }

    SECTION("A library from another build or metadata is refused before it runs")
    {
        FONativeScriptModuleInfo other_abi {module_info};
        other_abi.AbiVersion = FO_NATIVE_SCRIPT_ABI_VERSION + 1;
        FONativeScriptModuleInfo other_version {module_info};
        other_version.CompatibilityVersion = "0000000000000000";
        FONativeScriptModuleInfo other_role {module_info};
        other_role.Role = "Server";
        FONativeScriptModuleInfo other_manifest {module_info};
        other_manifest.ManifestHash = manifest.Hash + 1;

        for (const FONativeScriptModuleInfo& info : {other_abi, other_version, other_role, other_manifest}) {
            NativeScriptBackend backend {&engine, nullptr, manifest};
            CHECK_THROWS_AS(backend.Start(info, "probe"), NativeScriptHostException);
        }

        CHECK(probe.Log.empty());
    }

    SECTION("An init failure reports the library message")
    {
        probe.ThrowOnInit = true;

        NativeScriptBackend backend {&engine, nullptr, manifest};
        CHECK_THROWS_WITH(backend.Start(module_info, "probe"), Catch::Matchers::ContainsSubstring("Probe init refused"));
    }
}

FO_END_NAMESPACE

#endif
