// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "catch_amalgamated.hpp"

#include "ConfigFile.h"
#include "DiskFileSystem.h"
#include "ManagedScriptBaker.h"
#include "MetadataBaker.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

namespace ManagedScriptTests
{
    // The directory name is relative to the tests
    inline auto GetFixturesPath(string_view fixtures) -> std::filesystem::path
    {
        return std::filesystem::path {fs::make_path(__FILE__)}.parent_path() / fs::make_path(fixtures);
    }

    // The declarations in the scripts of a directory, baked as those of a project. The config gives a value to every setting
    inline auto BakeServerMetadata(string_view fixtures, string_view config_text) -> vector<uint8_t>
    {
        BakerTests::TestRig rig {};
        ConfigFile config {string(config_text)};
        rig.Settings.ApplyConfigFile(config, "");

        for (const auto& entry : std::filesystem::directory_iterator {GetFixturesPath(fixtures)}) {
            if (entry.path().extension() != ".cs") {
                continue;
            }

            string path {fs::path_to_string(entry.path())};
            optional<string> script {fs::read_file(path)};
            REQUIRE(script);
            rig.AddSourceFile(strex("Scripts/{}", strvex(path).extract_file_name()).str(), *script);
        }

        MetadataBaker baker {rig.MakeContext("Metadata")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");
        return rig.Outputs.at("Metadata.fometa-server");
    }

    // The core scripts and the scripts of one directory, compiled once by the real baker for any number of engines
    class TestAssemblies final
    {
    public:
        explicit TestAssemblies(vector<uint8_t> server_metadata, string_view fixtures = "Fixtures") :
            _root {std::filesystem::temp_directory_path() / fs::make_path(strex("FOnlineManagedRuntimeTest_{}_{}", platform::get_current_process_id_str(), nanotime::now().milliseconds()).str())},
            _serverMetadata {std::move(server_metadata)}
        {
            bool created {fs::create_directories(fs::path_to_string(_root))};
            REQUIRE(created);

            auto cleanup_failed_construction {scope_fail([this]() noexcept { (void)fs::remove_dir_tree(fs::path_to_string(_root)); })};

            std::filesystem::path config_path {_root / "Runtime.fomain"};
            bool config_written {fs::write_file(fs::path_to_string(config_path), BakerTests::MakeCompleteConfigBakerConfig())};
            REQUIRE(config_written);

            _rig.emplace("Runtime.fomain", fs::path_to_string(_root));
            BakerTests::OverrideSetting(_rig->Settings.Baking.BakeOutput, fs::path_to_string(_root / "Baking"));
            BakerTests::OverrideSetting(_rig->Settings.ManagedScript.GeneratedDir, fs::path_to_string(_root / "Generated"));
            BakerTests::OverrideSetting(_rig->Settings.ManagedScript.ProjectName, string {"RuntimeProbe"});
            BakerTests::OverrideSetting(_rig->Settings.ManagedScript.Dirs,
                vector<string> {
                    fs::path_to_string(GetFixturesPath("../Scripting/Managed/CoreScripts").lexically_normal()),
                    fs::path_to_string(GetFixturesPath(fixtures)),
                });

            _rig->AddBakedFile("Metadata.fometa-server", _serverMetadata);
            _rig->AddBakedFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
            _rig->AddBakedFile("Metadata.fometa-mapper", BakerTests::MakeEmptyMetadataBlob());

            ManagedScriptBaker baker {_rig->MakeContext("RuntimeProbe")};
            baker.BakeFiles(BakerTests::TestRig::MakeEmptyFiles(), "");
            REQUIRE(_rig->Outputs.contains("Assemblies/Assemblies-server/RuntimeProbe.Server.dll"));
            REQUIRE(_rig->Outputs.contains("Assemblies/Assemblies-client/RuntimeProbe.Client.dll"));
            REQUIRE(_rig->Outputs.contains("Assemblies/Assemblies-mapper/RuntimeProbe.Mapper.dll"));
        }
        TestAssemblies(const TestAssemblies&) = delete;
        TestAssemblies(TestAssemblies&&) noexcept = delete;
        auto operator=(const TestAssemblies&) = delete;
        auto operator=(TestAssemblies&&) noexcept = delete;
        ~TestAssemblies() { (void)fs::remove_dir_tree(fs::path_to_string(_root)); }

        [[nodiscard]] auto GetServerMetadata() const noexcept -> const vector<uint8_t>& { return _serverMetadata; }

        void AddTo(FileSystem& resources) const
        {
            auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ManagedRuntimeAssemblies")};

            source->AddFile("Metadata.fometa-server", _serverMetadata);

            for (const auto& [path, bytes] : _rig->Outputs) {
                source->AddFile(path, bytes);
            }

            resources.AddCustomSource(std::move(source));
        }

    private:
        std::filesystem::path _root;
        const vector<uint8_t> _serverMetadata;
        optional<BakerTests::TestRig> _rig {};
    };
}

FO_END_NAMESPACE

#endif
