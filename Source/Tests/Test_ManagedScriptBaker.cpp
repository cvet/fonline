// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_MANAGED_SCRIPTING

#include "catch_amalgamated.hpp"

#include "Test_BakerHelpers.h"

#if FO_MANAGED_SCRIPTING
#include "Entity.h"
#include "ManagedAssemblyReferences.h"
#include "ManagedEntityReferences.h"
#include "ManagedInteropAbi.h"
#include "ManagedRuntime.h"
#include "ManagedScriptBackend.h"
#include "ManagedScriptBaker.h"
#include "ManagedScripting.h"

FO_DISABLE_WARNINGS_PUSH()
#include <mono/metadata/class.h>
#include <mono/metadata/object.h>
#include <mono/metadata/threads.h>
FO_DISABLE_WARNINGS_POP()
#endif

FO_BEGIN_NAMESPACE

#if FO_MANAGED_SCRIPTING

class ManagedBackendTestMetadata final : public EngineMetadata, public ScriptSystem
{
public:
    ManagedBackendTestMetadata() :
        EngineMetadata {[] { }}
    {
        RegisterSide(EngineSideKind::ServerSide);
    }
};

class ManagedLifetimeProbeEntity final : public Entity
{
public:
    explicit ManagedLifetimeProbeEntity(ptr<const PropertyRegistrar> registrar) noexcept :
        Entity(registrar, nullptr, nullptr)
    {
    }

    [[nodiscard]] auto GetName() const noexcept -> string_view override { return "ManagedLifetimeProbeEntity"; }
};

static void SetProcessEnv(string_view name, string_view value)
{
    string name_str {name};
    string value_str {value};

#if FO_WINDOWS
    (void)_putenv_s(name_str.c_str(), value_str.c_str());
#else
    (void)setenv(name_str.c_str(), value_str.c_str(), 1);
#endif
}

static void UnsetProcessEnv(string_view name)
{
    string name_str {name};

#if FO_WINDOWS
    (void)_putenv_s(name_str.c_str(), "");
#else
    (void)unsetenv(name_str.c_str());
#endif
}

class ScopedEnvVar final
{
public:
    ScopedEnvVar(string name, string_view value) :
        _name {std::move(name)}
    {
        if (const char* old_value {std::getenv(_name.c_str())}; old_value != nullptr) {
            _oldValue = old_value;
        }

        SetProcessEnv(_name, value);
    }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar(ScopedEnvVar&&) noexcept = delete;
    auto operator=(const ScopedEnvVar&) = delete;
    auto operator=(ScopedEnvVar&&) noexcept = delete;

    ~ScopedEnvVar()
    {
        if (_oldValue.has_value()) {
            SetProcessEnv(_name, *_oldValue);
        }
        else {
            UnsetProcessEnv(_name);
        }
    }

private:
    string _name {};
    optional<string> _oldValue {};
};

class ScopedTempDirectory final
{
public:
    ScopedTempDirectory()
    {
        std::filesystem::path base_dir {std::filesystem::temp_directory_path()};
        int64_t stamp {numeric_cast<int64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count())};

        for (uint32_t attempt {0}; attempt < 100; attempt++) {
            std::error_code ec {};
            std::filesystem::path candidate {base_dir / fs::make_path(strex("FOnlineManagedScriptBakerTest_{}_{}", stamp, attempt))};

            if (std::filesystem::create_directory(candidate, ec) && !ec) {
                _path = candidate;
                return;
            }
        }

        throw ManagedScriptBakerException("Can't create temporary ManagedScriptBaker test directory");
    }

    ScopedTempDirectory(const ScopedTempDirectory&) = delete;
    ScopedTempDirectory(ScopedTempDirectory&&) noexcept = delete;
    auto operator=(const ScopedTempDirectory&) = delete;
    auto operator=(ScopedTempDirectory&&) noexcept = delete;

    ~ScopedTempDirectory()
    {
        std::error_code ec {};
        (void)std::filesystem::remove_all(_path, ec);
    }

    [[nodiscard]] auto Path() const noexcept -> const std::filesystem::path& { return _path; }

private:
    std::filesystem::path _path {};
};

class ScopedCurrentPath final
{
public:
    explicit ScopedCurrentPath(const std::filesystem::path& path) :
        _oldPath {std::filesystem::current_path()}
    {
        std::filesystem::current_path(path);
    }

    ScopedCurrentPath(const ScopedCurrentPath&) = delete;
    ScopedCurrentPath(ScopedCurrentPath&&) noexcept = delete;
    auto operator=(const ScopedCurrentPath&) = delete;
    auto operator=(ScopedCurrentPath&&) noexcept = delete;

    ~ScopedCurrentPath() { std::filesystem::current_path(_oldPath); }

private:
    std::filesystem::path _oldPath {};
};

static void WriteTextFile(const std::filesystem::path& path, string_view text)
{
    std::filesystem::create_directories(path.parent_path());

    std::ofstream file {path, std::ios::binary | std::ios::trunc};
    REQUIRE(file.good());
    file.write(text.data(), numeric_cast<std::streamsize>(text.size()));
}

static auto ReadTextFile(const std::filesystem::path& path) -> string
{
    std::ifstream file {path, std::ios::binary};
    REQUIRE(file.good());

    stringstream str {};
    str << file.rdbuf();
    return string {str.view()};
}

static auto WriteFakeManagedMsBuildScript(const std::filesystem::path& dir) -> std::filesystem::path
{
#if FO_WINDOWS
    std::filesystem::path script_path {dir / "FakeManagedMsBuild.cmd"};
    WriteTextFile(script_path, R"(@echo off
if not defined FO_FAKE_MSBUILD_ROOT exit /b 1
echo %* | findstr /C:"-verbosity:quiet" >nul || exit /b 2
if defined FO_FAKE_MSBUILD_FAIL (
    echo error CS0000: fake compile failure
    exit /b 3
)
echo fake-msbuild-output
set "ROOT=%FO_FAKE_MSBUILD_ROOT%"
for %%T in (Server Client Mapper) do (
    mkdir "%ROOT%\%%TAssemblies" 2>nul
    copy /Y "%FO_FAKE_MSBUILD_FIXTURES%\%%TAssemblies\*.dll" "%ROOT%\%%TAssemblies\" >nul || exit /b 4
    > "%ROOT%\%%TAssemblies\TestPack.%%T.pdb" echo pdb-%%T
    > "%ROOT%\%%TAssemblies\TestPack.%%T.deps.json" echo deps-%%T
)
exit /b 0
)");
#else
    std::filesystem::path script_path {dir / "FakeManagedMsBuild.sh"};
    WriteTextFile(script_path, R"(#!/bin/sh
if [ -z "$FO_FAKE_MSBUILD_ROOT" ]; then
    exit 1
fi
case " $* " in
    *" -verbosity:quiet "*) ;;
    *) exit 2 ;;
esac
if [ -n "$FO_FAKE_MSBUILD_FAIL" ]; then
    echo "error CS0000: fake compile failure"
    exit 3
fi
echo fake-msbuild-output
for target in Server Client Mapper; do
    mkdir -p "$FO_FAKE_MSBUILD_ROOT/${target}Assemblies"
    cp "$FO_FAKE_MSBUILD_FIXTURES/${target}Assemblies/"*.dll "$FO_FAKE_MSBUILD_ROOT/${target}Assemblies/" || exit 4
    printf 'pdb-%s\n' "$target" > "$FO_FAKE_MSBUILD_ROOT/${target}Assemblies/TestPack.${target}.pdb"
    printf 'deps-%s\n' "$target" > "$FO_FAKE_MSBUILD_ROOT/${target}Assemblies/TestPack.${target}.deps.json"
done
)");
    std::filesystem::permissions(script_path, std::filesystem::perms::owner_exec, std::filesystem::perm_options::add);
#endif

    return script_path;
}

static auto MakeManagedGeneratedCs(string_view body) -> string
{
    return strex("// <auto-generated />\n"
                 "// This file is generated automatically by ManagedScriptBaker from the current engine metadata\n"
                 "// and scripting content.\n"
                 "// Do not edit it manually; change engine/script/content sources and rebake instead.\n"
                 "// clang-format off\n\n{}",
        body)
        .str();
}

// For tests of what the baker generates around the build: no compiler runs
static auto MakeDryRunContext(BakerTests::TestRig& rig, BakeCheckerCallback bake_checker = BakeCheckerCallback {}) -> shared_ptr<BakingContext>
{
    BakingContextOptions options {rig.MakeContextOptions("TestPack", std::move(bake_checker))};
    options.DryRun = true;

    return safe_alloc::make_shared<BakingContext>(std::move(options));
}

struct ManagedAssemblyImageShape
{
    bool Pe32Plus {};
    bool LargeHeaps {};
    uint32_t TypeRefRows {};
};

static void AppendU16(vector<uint8_t>& out, uint32_t value)
{
    out.emplace_back(numeric_cast<uint8_t>(value & 0xFF));
    out.emplace_back(numeric_cast<uint8_t>((value >> 8) & 0xFF));
}

static void AppendU32(vector<uint8_t>& out, uint32_t value)
{
    AppendU16(out, value & 0xFFFF);
    AppendU16(out, value >> 16);
}

static void AppendIndex(vector<uint8_t>& out, uint32_t value, bool wide)
{
    if (wide) {
        AppendU32(out, value);
    }
    else {
        AppendU16(out, value);
    }
}

static void PadToFour(vector<uint8_t>& out)
{
    while (out.size() % 4 != 0) {
        out.emplace_back(0);
    }
}

static void WriteU32At(vector<uint8_t>& out, size_t offset, uint32_t value)
{
    for (size_t i {0}; i < 4; i++) {
        out[offset + i] = numeric_cast<uint8_t>((value >> (i * 8)) & 0xFF);
    }
}

// Builds the smallest PE image the metadata reader accepts: one section holding the CLI header and a metadata
// root with the tables and strings streams, laid out per ECMA-335 independently of the reader's own code
static auto MakeManagedAssemblyImage(string_view name, const vector<string>& references, ManagedAssemblyImageShape shape = {}) -> vector<uint8_t>
{
    vector<uint8_t> strings {0};

    auto add_string {[&strings](string_view value) -> uint32_t {
        uint32_t offset {numeric_cast<uint32_t>(strings.size())};
        strings.insert(strings.end(), value.begin(), value.end());
        strings.emplace_back(0);
        return offset;
    }};

    uint32_t name_index {add_string(name)};
    vector<uint32_t> reference_indices {};

    for (const string& reference : references) {
        reference_indices.emplace_back(add_string(reference));
    }

    PadToFour(strings);

    uint32_t reference_rows {numeric_cast<uint32_t>(references.size())};
    bool wide_resolution_scope {std::max(reference_rows, shape.TypeRefRows) >= (uint32_t {1} << 14)};
    vector<uint8_t> tables {};
    AppendU32(tables, 0);
    tables.emplace_back(2);
    tables.emplace_back(0);
    tables.emplace_back(numeric_cast<uint8_t>(shape.LargeHeaps ? 0x07 : 0x00));
    tables.emplace_back(1);
    uint64_t valid {(uint64_t {1} << 0x00) | (uint64_t {1} << 0x20) | (uint64_t {1} << 0x23) | (shape.TypeRefRows != 0 ? uint64_t {1} << 0x01 : 0)};
    AppendU32(tables, numeric_cast<uint32_t>(valid & 0xFFFFFFFF));
    AppendU32(tables, numeric_cast<uint32_t>(valid >> 32));
    AppendU32(tables, 0);
    AppendU32(tables, 0);
    AppendU32(tables, 1);

    if (shape.TypeRefRows != 0) {
        AppendU32(tables, shape.TypeRefRows);
    }

    AppendU32(tables, 1);
    AppendU32(tables, reference_rows);

    // Module: Generation, Name, Mvid, EncId, EncBaseId
    AppendU16(tables, 0);
    AppendIndex(tables, name_index, shape.LargeHeaps);
    AppendIndex(tables, 0, shape.LargeHeaps);
    AppendIndex(tables, 0, shape.LargeHeaps);
    AppendIndex(tables, 0, shape.LargeHeaps);

    // TypeRef: ResolutionScope coded index, TypeName, TypeNamespace
    for (uint32_t row {0}; row < shape.TypeRefRows; row++) {
        AppendIndex(tables, 0, wide_resolution_scope);
        AppendIndex(tables, name_index, shape.LargeHeaps);
        AppendIndex(tables, 0, shape.LargeHeaps);
    }

    // Assembly: HashAlgId, four version parts, Flags, PublicKey, Name, Culture
    AppendU32(tables, 0x8004);

    for (int32_t part {0}; part < 4; part++) {
        AppendU16(tables, 1);
    }

    AppendU32(tables, 0);
    AppendIndex(tables, 0, shape.LargeHeaps);
    AppendIndex(tables, name_index, shape.LargeHeaps);
    AppendIndex(tables, 0, shape.LargeHeaps);

    // AssemblyRef: four version parts, Flags, PublicKeyOrToken, Name, Culture, HashValue
    for (uint32_t reference_index : reference_indices) {
        for (int32_t part {0}; part < 4; part++) {
            AppendU16(tables, 1);
        }

        AppendU32(tables, 0);
        AppendIndex(tables, 0, shape.LargeHeaps);
        AppendIndex(tables, reference_index, shape.LargeHeaps);
        AppendIndex(tables, 0, shape.LargeHeaps);
        AppendIndex(tables, 0, shape.LargeHeaps);
    }

    PadToFour(tables);

    constexpr uint32_t metadata_headers_size {64};
    vector<uint8_t> metadata {};
    AppendU32(metadata, 0x424A5342);
    AppendU16(metadata, 1);
    AppendU16(metadata, 1);
    AppendU32(metadata, 0);
    AppendU32(metadata, 12);
    string_view version {"v4.0.30319"};
    metadata.insert(metadata.end(), version.begin(), version.end());
    PadToFour(metadata);
    AppendU16(metadata, 0);
    AppendU16(metadata, 2);
    AppendU32(metadata, metadata_headers_size);
    AppendU32(metadata, numeric_cast<uint32_t>(tables.size()));
    metadata.insert(metadata.end(), {'#', '~', 0, 0});
    AppendU32(metadata, metadata_headers_size + numeric_cast<uint32_t>(tables.size()));
    AppendU32(metadata, numeric_cast<uint32_t>(strings.size()));
    metadata.insert(metadata.end(), {'#', 'S', 't', 'r', 'i', 'n', 'g', 's', 0, 0, 0, 0});
    REQUIRE(metadata.size() == metadata_headers_size);
    metadata.insert(metadata.end(), tables.begin(), tables.end());
    metadata.insert(metadata.end(), strings.begin(), strings.end());

    constexpr uint32_t section_rva {0x2000};
    constexpr uint32_t section_file_offset {0x200};
    constexpr uint32_t cli_header_size {72};
    vector<uint8_t> section {};
    AppendU32(section, cli_header_size);
    AppendU16(section, 2);
    AppendU16(section, 5);
    AppendU32(section, section_rva + cli_header_size);
    AppendU32(section, numeric_cast<uint32_t>(metadata.size()));
    section.resize(cli_header_size, 0);
    section.insert(section.end(), metadata.begin(), metadata.end());

    uint32_t optional_header_size {shape.Pe32Plus ? uint32_t {240} : uint32_t {224}};
    size_t optional_header_offset {0x80 + 24};
    vector<uint8_t> image {vector<uint8_t>(section_file_offset, 0)};
    image[0] = 'M';
    image[1] = 'Z';
    WriteU32At(image, 0x3C, 0x80);
    WriteU32At(image, 0x80, 0x00004550);
    image[0x84] = 0x4C;
    image[0x85] = 0x01;
    image[0x86] = 1;
    image[0x80 + 20] = numeric_cast<uint8_t>(optional_header_size & 0xFF);
    image[optional_header_offset] = 0x0B;
    image[optional_header_offset + 1] = numeric_cast<uint8_t>(shape.Pe32Plus ? 0x02 : 0x01);
    size_t directory_count_offset {optional_header_offset + (shape.Pe32Plus ? 108 : 92)};
    WriteU32At(image, directory_count_offset, 16);
    WriteU32At(image, directory_count_offset + 4 + 14 * 8, section_rva);
    WriteU32At(image, directory_count_offset + 8 + 14 * 8, cli_header_size);

    size_t section_header_offset {optional_header_offset + optional_header_size};
    image[section_header_offset] = '.';
    image[section_header_offset + 1] = 't';
    WriteU32At(image, section_header_offset + 8, numeric_cast<uint32_t>(section.size()));
    WriteU32At(image, section_header_offset + 12, section_rva);
    WriteU32At(image, section_header_offset + 16, numeric_cast<uint32_t>(section.size()));
    WriteU32At(image, section_header_offset + 20, section_file_offset);

    image.insert(image.end(), section.begin(), section.end());
    return image;
}

static void WriteBinaryFile(const std::filesystem::path& path, const vector<uint8_t>& data)
{
    std::filesystem::create_directories(path.parent_path());

    std::ofstream file {path, std::ios::binary | std::ios::trunc};
    REQUIRE(file.good());
    auto data_chars {make_ptr(data.data()).reinterpret_as<const char>()};
    file.write(data_chars.get(), numeric_cast<std::streamsize>(data.size()));
}

#endif

TEST_CASE("Managed runtime resources are restored into a content-addressed cache")
{
#if FO_MANAGED_SCRIPTING
    ScopedTempDirectory temp_dir {};
    auto resource_root {temp_dir.Path() / "Resources"};
    auto cache_root {temp_dir.Path() / "Cache"};
    WriteTextFile(resource_root / "ManagedRuntime" / "lib" / "netcoreapp" / "System.Private.CoreLib.dll", "managed-corelib\n");
    WriteTextFile(resource_root / "ManagedRuntime" / "runtime.manifest", "manifest\n");

    FileSystem resources {};
    resources.AddDirSource(resource_root.string(), true);

    auto restored {RestoreManagedRuntimeResources(resources, cache_root.string())};
    REQUIRE(restored.has_value());
    CHECK(restored->parent_path() == cache_root / "ManagedRuntime");
    auto restored_corelib {*restored / "lib" / "netcoreapp" / "System.Private.CoreLib.dll"};
    CHECK(ReadTextFile(restored_corelib) == "managed-corelib\n");

    WriteTextFile(restored_corelib, "damaged\n");
    auto restored_again {RestoreManagedRuntimeResources(resources, cache_root.string())};
    REQUIRE(restored_again == restored);
    CHECK(ReadTextFile(restored_corelib) == "managed-corelib\n");
#endif
}

TEST_CASE("Managed runtime resources are restored under a non-ASCII cache directory")
{
#if FO_MANAGED_SCRIPTING
    // A writable root inside a Cyrillic profile or install folder: the cache path travels as UTF-8, which a narrow
    // Windows path conversion cannot carry
    ScopedTempDirectory temp_dir {};
    auto resource_root {temp_dir.Path() / "Resources"};
    auto cache_root {temp_dir.Path() / std::filesystem::path {std::u8string {u8"Кэш"}}};
    WriteTextFile(resource_root / "ManagedRuntime" / "lib" / "netcoreapp" / "System.Private.CoreLib.dll", "managed-corelib\n");
    WriteTextFile(resource_root / "ManagedRuntime" / "runtime.manifest", "manifest\n");

    FileSystem resources {};
    resources.AddDirSource(fs::path_to_string(resource_root), true);

    auto restored {RestoreManagedRuntimeResources(resources, fs::path_to_string(cache_root))};
    REQUIRE(restored.has_value());
    CHECK(ReadTextFile(*restored / "lib" / "netcoreapp" / "System.Private.CoreLib.dll") == "managed-corelib\n");
    CHECK(RestoreManagedRuntimeResources(resources, fs::path_to_string(cache_root)) == restored);
#endif
}

TEST_CASE("Managed assembly references are read from the metadata tables")
{
#if FO_MANAGED_SCRIPTING
    bool pe32_plus {GENERATE(false, true)};
    bool large_heaps {GENERATE(false, true)};
    // 0x4000 type references widen the ResolutionScope coded index, which shifts every table after TypeRef
    uint32_t type_ref_rows {GENERATE(uint32_t {0}, uint32_t {3}, uint32_t {0x4000})};
    vector<string> references {"System.Runtime", "System.Collections", "Unit.Helper"};
    vector<uint8_t> image {MakeManagedAssemblyImage("Unit.Scripts", references, ManagedAssemblyImageShape {.Pe32Plus = pe32_plus, .LargeHeaps = large_heaps, .TypeRefRows = type_ref_rows})};

    ManagedAssemblyIdentity identity {ReadManagedAssemblyIdentity(image)};

    CHECK(identity.Name == "Unit.Scripts");
    CHECK(identity.References == references);
    CHECK(ReadManagedAssemblyIdentity(MakeManagedAssemblyImage("Leaf", {})).References.empty());
#endif
}

TEST_CASE("Managed assembly reader rejects images that are not managed assemblies")
{
#if FO_MANAGED_SCRIPTING
    vector<uint8_t> image {MakeManagedAssemblyImage("Unit.Scripts", {"System.Runtime"})};

    SECTION("Truncated")
    {
        for (size_t length : {size_t {0}, size_t {0x40}, size_t {0x100}, size_t {0x248}, image.size() - 8}) {
            vector<uint8_t> truncated {image.begin(), image.begin() + numeric_cast<ptrdiff_t>(length)};
            CHECK_THROWS_AS(ReadManagedAssemblyIdentity(truncated), ManagedAssemblyReferencesException);
        }
    }

    SECTION("NativePe")
    {
        // A zero CLR runtime header directory is how a native DLL answers
        size_t directory_count_offset {0x80 + 24 + 92};
        std::fill_n(image.begin() + numeric_cast<ptrdiff_t>(directory_count_offset + 4 + 14 * 8), 8, uint8_t {0});
        CHECK_THROWS_WITH(ReadManagedAssemblyIdentity(image), Catch::Matchers::ContainsSubstring("native PE"));
    }

    SECTION("Text")
    {
        string_view text {"entry-Server\n"};
        CHECK_THROWS_AS(ReadManagedAssemblyIdentity(vector<uint8_t> {text.begin(), text.end()}), ManagedAssemblyReferencesException);
    }
#endif
}

TEST_CASE("Managed runtime selection follows assembly references")
{
#if FO_MANAGED_SCRIPTING
    map<string, ManagedAssemblyIdentity> runtime {
        {"System.Private.CoreLib", ManagedAssemblyIdentity {.Name = "System.Private.CoreLib", .References = {}}},
        {"System.Runtime", ManagedAssemblyIdentity {.Name = "System.Runtime", .References = {"System.Private.CoreLib", "System.Private.Uri"}}},
        {"System.Private.Uri", ManagedAssemblyIdentity {.Name = "System.Private.Uri", .References = {"System.Private.CoreLib"}}},
        {"System.Linq", ManagedAssemblyIdentity {.Name = "System.Linq", .References = {"System.Collections"}}},
        {"System.Collections", ManagedAssemblyIdentity {.Name = "System.Collections", .References = {"System.Linq"}}},
        {"System.Xml", ManagedAssemblyIdentity {.Name = "System.Xml", .References = {"System.Private.CoreLib"}}},
        {"Renamed.File", ManagedAssemblyIdentity {.Name = "Other.Assembly", .References = {}}},
        {"mscorlib", ManagedAssemblyIdentity {.Name = "mscorlib", .References = {"System.Runtime", "System.Security.Permissions"}}},
    };
    vector<string> lookups {};

    auto find_runtime_assembly {[&](string_view name) -> optional<ManagedAssemblyIdentity> {
        lookups.emplace_back(name);
        auto it {runtime.find(name)};
        return it != runtime.end() ? optional<ManagedAssemblyIdentity> {it->second} : std::nullopt;
    }};

    SECTION("ClosureOverPackAndRuntime")
    {
        vector<ManagedAssemblyIdentity> pack {
            ManagedAssemblyIdentity {.Name = "Scripts.Server", .References = {"System.Runtime", "Unit.Helper", "System.Linq"}},
            ManagedAssemblyIdentity {.Name = "Unit.Helper", .References = {"System.Runtime"}},
        };

        set<string> selected {CollectReferencedRuntimeAssemblies(pack, find_runtime_assembly)};

        // A pack assembly is never looked up in the runtime, a cycle ends, and an unreferenced library stays out
        CHECK(selected == set<string> {"System.Collections", "System.Linq", "System.Private.CoreLib", "System.Private.Uri", "System.Runtime"});
        CHECK(std::ranges::count(lookups, "Unit.Helper") == 0);
        CHECK(std::ranges::count(lookups, "System.Runtime") == 1);
    }

    SECTION("CoreLibWithoutReferences")
    {
        CHECK(CollectReferencedRuntimeAssemblies({}, find_runtime_assembly) == set<string> {"System.Private.CoreLib"});
    }

    SECTION("MissingCoreLib")
    {
        runtime.erase("System.Private.CoreLib");
        CHECK_THROWS_WITH(CollectReferencedRuntimeAssemblies({}, find_runtime_assembly), Catch::Matchers::ContainsSubstring("does not publish CoreLib"));
    }

    SECTION("UnresolvedReference")
    {
        vector<ManagedAssemblyIdentity> pack {ManagedAssemblyIdentity {.Name = "Scripts.Client", .References = {"System.Runtime", "Missing.Library"}}};
        CHECK_THROWS_WITH(CollectReferencedRuntimeAssemblies(pack, find_runtime_assembly), Catch::Matchers::ContainsSubstring("satisfied neither") && Catch::Matchers::ContainsSubstring("Missing.Library") && Catch::Matchers::ContainsSubstring("Scripts.Client"));
    }

    SECTION("FacadeForwardsOutsideTheRuntime")
    {
        vector<ManagedAssemblyIdentity> pack {ManagedAssemblyIdentity {.Name = "NetStandard.Helper", .References = {"mscorlib"}}};
        CHECK(CollectReferencedRuntimeAssemblies(pack, find_runtime_assembly) == set<string> {"System.Private.CoreLib", "System.Private.Uri", "System.Runtime", "mscorlib"});
    }

    SECTION("FileDefinesAnotherAssembly")
    {
        vector<ManagedAssemblyIdentity> pack {ManagedAssemblyIdentity {.Name = "Scripts.Client", .References = {"Renamed.File"}}};
        CHECK_THROWS_WITH(CollectReferencedRuntimeAssemblies(pack, find_runtime_assembly), Catch::Matchers::ContainsSubstring("another assembly"));
    }

    SECTION("CoreLibDefinesAnotherAssembly")
    {
        runtime.at("System.Private.CoreLib").Name = "Wrong.CoreLib";
        CHECK_THROWS_WITH(CollectReferencedRuntimeAssemblies({}, find_runtime_assembly), Catch::Matchers::ContainsSubstring("CoreLib file defines another assembly"));
    }
#endif
}

TEST_CASE("Managed assembly reader reads every published class library")
{
#if FO_MANAGED_SCRIPTING
    // The synthetic images share the reader's reading of ECMA-335, so the real runtime is the independent check
    optional<std::filesystem::path> runtime_dir {FindManagedRuntimeDirectory()};
    REQUIRE(runtime_dir.has_value());

    map<string, ManagedAssemblyIdentity> class_libraries {};

    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(*runtime_dir / "lib" / "netcoreapp")) {
        if (entry.path().extension() != ".dll") {
            continue;
        }

        INFO(entry.path().string());
        optional<string> image {fs::read_file(fs::path_to_string(entry.path()))};
        REQUIRE(image.has_value());
        ManagedAssemblyIdentity identity {ReadManagedAssemblyIdentity(vector<uint8_t>(image->begin(), image->end()))};
        CHECK(identity.Name == strex("{}", entry.path().stem().string()).str());
        class_libraries.emplace(identity.Name, std::move(identity));
    }

    REQUIRE(class_libraries.contains("System.Private.CoreLib"));
    CHECK(class_libraries.at("System.Private.CoreLib").References.empty());
    REQUIRE(class_libraries.contains("System.Runtime"));
    CHECK(std::ranges::count(class_libraries.at("System.Runtime").References, "System.Private.CoreLib") == 1);

    auto find_runtime_assembly {[&class_libraries](string_view name) -> optional<ManagedAssemblyIdentity> {
        auto it {class_libraries.find(name)};
        return it != class_libraries.end() ? optional<ManagedAssemblyIdentity> {it->second} : std::nullopt;
    }};

    // Every class library selected at once: the facades' references into unpublished packages must not fail it
    vector<ManagedAssemblyIdentity> everything {};

    for (const auto& [name, identity] : class_libraries) {
        everything.emplace_back(ManagedAssemblyIdentity {.Name = strex("Unit.Root.{}", name).str(), .References = {name}});
    }

    CHECK(CollectReferencedRuntimeAssemblies(everything, find_runtime_assembly).size() == class_libraries.size());
#endif
}

TEST_CASE("Managed scripting rejects metadata without a script system")
{
#if FO_MANAGED_SCRIPTING
    EngineMetadata metadata {[] { }};
    FileSystem resources {};
    CHECK_THROWS_WITH(InitManagedScripting(&metadata, &resources, "Cache"), Catch::Matchers::ContainsSubstring("Managed scripting requires a script system"));
#endif
}

TEST_CASE("Managed scripting releases adopted persistent GC handles during backend shutdown")
{
#if FO_MANAGED_SCRIPTING
    ManagedBackendTestMetadata metadata {};
    FileSystem resources {};
    InitManagedScripting(&metadata, &resources, "Cache");

    nptr<ManagedScriptBackend> backend {metadata.GetBackend<ManagedScriptBackend>(ScriptSystemBackend::MANAGED_BACKEND_INDEX)};
    REQUIRE(backend);

    MonoDomain* domain {static_cast<MonoDomain*>(backend->GetDomain())};
    REQUIRE(domain != nullptr);
    MonoString* value {mono_string_new(domain, "persistent-handle-lifecycle")};
    REQUIRE(value != nullptr);

    // Handlers are bound by scripts of several workers at once, and none of their handles may be lost
    static constexpr size_t THREAD_COUNT {4};
    static constexpr size_t HANDLES_PER_THREAD {2000};
    vector<uint32_t> gc_handles {};

    for (size_t i {0}; i != THREAD_COUNT * HANDLES_PER_THREAD; ++i) {
        gc_handles.emplace_back(mono_gchandle_new(reinterpret_cast<MonoObject*>(value), false));
        REQUIRE(gc_handles.back() != 0);
    }

    REQUIRE(mono_gchandle_get_target(gc_handles.front()) == reinterpret_cast<MonoObject*>(value));

    bool handles_adopted {false};
    bool backend_shutdown {false};
    auto cleanup {scope_exit([&]() noexcept {
        if (!handles_adopted) {
            for (uint32_t gc_handle : gc_handles) {
                mono_gchandle_free(gc_handle);
            }
        }
        if (!backend_shutdown) {
            metadata.ShutdownBackends();
        }
    })};

    vector<std::thread> threads {};

    for (size_t thread_index {0}; thread_index != THREAD_COUNT; ++thread_index) {
        threads.emplace_back([&backend, &gc_handles, thread_index] {
            for (size_t i {0}; i != HANDLES_PER_THREAD; ++i) {
                backend->AdoptPersistentGcHandle(gc_handles[thread_index * HANDLES_PER_THREAD + i]);
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    handles_adopted = true;
    metadata.ShutdownBackends();
    backend_shutdown = true;

    CHECK(std::ranges::all_of(gc_handles, [](uint32_t gc_handle) { return mono_gchandle_get_target(gc_handle) == nullptr; }));
#endif
}

TEST_CASE("Managed backend begins teardown in every entry assembly", "[.managed-multi-entry]")
{
#if FO_MANAGED_SCRIPTING
    const char* fixture_root {std::getenv("FO_TEST_MANAGED_MULTI_ENTRY_ROOT")};
    const char* fixture_marker {std::getenv("FO_TEST_MANAGED_MULTI_ENTRY_MARKER")};

    if (fixture_root == nullptr || fixture_marker == nullptr) {
        SKIP("Set the managed multi-entry fixture paths");
    }

    ManagedBackendTestMetadata metadata {};
    FileSystem resources {};
    bool fail_startup {std::getenv("FO_TEST_MANAGED_MULTI_ENTRY_FAIL_STARTUP") != nullptr};

    {
        ManagedScriptBackend backend {};
        backend.RegisterMetadata(&metadata);

        if (fail_startup) {
            CHECK_THROWS(backend.LoadAssemblies(resources, "Cache", fixture_root));
        }
        else {
            REQUIRE_NOTHROW(backend.LoadAssemblies(resources, "Cache", fixture_root));
        }

        CHECK(backend.GetImages().size() == 2);
    }

    optional<string> marker {fs::read_file(fixture_marker)};
    REQUIRE(marker.has_value());
    CHECK(marker->find("FixtureA.Server") != string::npos);
    CHECK(marker->find("FixtureB.Server") != string::npos);
    CHECK(std::ranges::count(*marker, '\n') == 2);
#endif
}

TEST_CASE("Managed backend returns every entry assembly entity reference", "[.managed-multi-entry]")
{
#if FO_MANAGED_SCRIPTING
    const char* fixture_root {std::getenv("FO_TEST_MANAGED_MULTI_ENTRY_ROOT")};

    if (fixture_root == nullptr) {
        SKIP("Set the managed multi-entry fixture paths");
    }

    ManagedBackendTestMetadata metadata {};
    metadata.RegisterEntityType("ManagedLifetimeProbe", true, false, true, false, false);
    auto registrar {metadata.GetPropertyRegistrar("ManagedLifetimeProbe")};
    REQUIRE(registrar);
    auto entity {safe_alloc::make_refcounted<ManagedLifetimeProbeEntity>(registrar)};
    bool inject_untracked {std::getenv("FO_TEST_MANAGED_MULTI_ENTRY_UNTRACKED") != nullptr};

    if (inject_untracked) {
        entity->AddRef();
    }

    FileSystem resources {};
    MonoThread* attached_thread {nullptr};
    auto detach_thread {scope_exit([&attached_thread]() noexcept {
        if (attached_thread != nullptr) {
            mono_thread_detach(attached_thread);
        }
    })};

    {
        ManagedScriptBackend backend {};
        backend.RegisterMetadata(&metadata);
        REQUIRE_NOTHROW(backend.LoadAssemblies(resources, "Cache", fixture_root));
        REQUIRE(backend.GetImages().size() == 2);
        attached_thread = mono_thread_attach(static_cast<MonoDomain*>(backend.GetDomain()));
        REQUIRE(attached_thread != nullptr);

        for (nptr<void> image_ptr : backend.GetImages()) {
            MonoClass* fixture_class {mono_class_from_name(image_ptr.reinterpret_as<MonoImage>().get(), "FOnline", "FixtureOwnership")};
            REQUIRE(fixture_class != nullptr);
            MonoMethod* acquire {mono_class_get_method_from_name(fixture_class, "Acquire", 1)};
            REQUIRE(acquire != nullptr);
            void* native_entity {entity.as_ptr().void_cast()};
            void* args[] {&native_entity};
            MonoObject* exception {nullptr};
            (void)mono_runtime_invoke(acquire, nullptr, args, &exception);
            REQUIRE(exception == nullptr);
        }

        // Both wrappers share the backend's one native reference
        CHECK(entity->GetRefCount() == (inject_untracked ? 3 : 2));
        CHECK(entity->GetScriptRefCount() == 2);
    }

    CHECK(entity->GetScriptRefCount() == 0);

    int32_t outstanding {entity->GetRefCount() - 1};
    CHECK(outstanding == (inject_untracked ? 1 : 0));

    // A failing negative control still returns its intentionally retained native references
    for (int32_t i {0}; i < outstanding; i++) {
        entity->Release();
    }
#endif
}

TEST_CASE("Managed entity references count wrappers per entity and return the rest when drained")
{
#if FO_MANAGED_SCRIPTING
    ManagedBackendTestMetadata metadata {};
    metadata.RegisterEntityType("ManagedLifetimeProbe", true, false, true, false, false);
    auto registrar {metadata.GetPropertyRegistrar("ManagedLifetimeProbe")};
    REQUIRE(registrar);
    auto first {safe_alloc::make_refcounted<ManagedLifetimeProbeEntity>(registrar)};
    auto second {safe_alloc::make_refcounted<ManagedLifetimeProbeEntity>(registrar)};

    ManagedEntityReferences references {};

    SECTION("Only the first and last wrapper of an entity touch its native references and the held set")
    {
        references.Acquire(first);
        CHECK(first->GetRefCount() == 2);

        references.Acquire(first);
        references.Acquire(second);
        CHECK(first->GetScriptRefCount() == 2);
        CHECK(first->GetRefCount() == 2);
        CHECK(references.GetHeldEntitiesCount() == 2);

        references.Release(first);
        CHECK(first->GetScriptRefCount() == 1);
        CHECK(first->GetRefCount() == 2);
        CHECK(references.GetHeldEntitiesCount() == 2);

        references.Release(first);
        references.Release(second);
        CHECK(first->GetScriptRefCount() == 0);
        CHECK(first->GetRefCount() == 1);
        CHECK(second->GetRefCount() == 1);
        CHECK(references.GetHeldEntitiesCount() == 0);
        CHECK(references.Drain() == 0);
    }

    SECTION("Drain returns the reference of every entity still held and closes the set")
    {
        references.Acquire(first);
        references.Acquire(first);
        references.Acquire(second);
        references.Release(second);
        references.Acquire(second);

        CHECK(references.Drain() == 3);
        CHECK(references.IsDrained());
        CHECK(references.GetHeldEntitiesCount() == 0);
        CHECK(first->GetScriptRefCount() == 0);
        CHECK(first->GetRefCount() == 1);
        CHECK(second->GetRefCount() == 1);
        CHECK(references.Drain() == 0);
    }

    SECTION("Concurrent wrappers of shared entities keep both counts balanced")
    {
        constexpr int32_t thread_count {8};
        constexpr int32_t iterations {20000};
        vector<std::thread> threads {};

        // The second entity keeps one reference throughout, so its count also exercises the lock-free path
        references.Acquire(second);

        for (int32_t t {0}; t < thread_count; t++) {
            threads.emplace_back([&references, &first, &second, t] {
                for (int32_t i {0}; i < iterations; i++) {
                    ptr<const Entity> entity {(i + t) % 2 == 0 ? first.as_ptr() : second.as_ptr()};
                    references.Acquire(entity);
                    references.Release(entity);
                }
            });
        }

        for (auto& thread : threads) {
            thread.join();
        }

        CHECK(first->GetScriptRefCount() == 0);
        CHECK(first->GetRefCount() == 1);
        CHECK(second->GetScriptRefCount() == 1);
        CHECK(second->GetRefCount() == 2);
        CHECK(references.GetHeldEntitiesCount() == 1);
        CHECK(references.Drain() == 1);
        CHECK(second->GetRefCount() == 1);
    }
#endif
}

TEST_CASE("Managed ABI native frames align packed slots and copy back only outputs")
{
#if FO_MANAGED_SCRIPTING
    alignas(std::max_align_t) array<uint8_t, 40> bytes {};
    span<uint8_t> packed {bytes.data() + 1, 32};
    array<ManagedAbiSlot, 3> args {{
        {.Kind = ManagedAbiValueKind::UInt8, .Size = 1, .Offset = 0},
        {.Kind = ManagedAbiValueKind::Float64, .Mutable = true, .Size = 8, .Offset = 1},
        {.Kind = ManagedAbiValueKind::Handle, .Size = MANAGED_ABI_HANDLE_SLOT_SIZE, .Offset = 9},
    }};
    ManagedAbiSlot ret {.Kind = ManagedAbiValueKind::Int64, .Size = 8, .Offset = 17};
    float64_t input {12.5};
    uint64_t handle {0x12345678};
    packed[0] = 7;
    memory::copy(packed.data() + 1, &input, sizeof(input));
    memory::copy(packed.data() + 9, &handle, sizeof(handle));

    ManagedAbiNativeFrame frame {BuildManagedAbiNativeFrame(packed, args, ret)};

    for (size_t i {0}; i < args.size(); i++) {
        REQUIRE(reinterpret_cast<uintptr_t>(GetManagedAbiNativeFrameArg(frame, i).get()) % alignof(std::max_align_t) == 0);
    }

    REQUIRE(reinterpret_cast<uintptr_t>(GetManagedAbiNativeFrameResult(frame).get()) % alignof(std::max_align_t) == 0);
    CHECK(*GetManagedAbiNativeFrameArg(frame, 0).reinterpret_as<uint8_t>() == 7);
    CHECK(*GetManagedAbiNativeFrameArg(frame, 1).reinterpret_as<float64_t>() == input);
    CHECK(*GetManagedAbiNativeFrameArg(frame, 2).reinterpret_as<uint64_t>() == handle);
    *GetManagedAbiNativeFrameArg(frame, 0).reinterpret_as<uint8_t>() = 99;
    *GetManagedAbiNativeFrameArg(frame, 1).reinterpret_as<float64_t>() = -25.0;
    *GetManagedAbiNativeFrameResult(frame).reinterpret_as<int64_t>() = -123456789;
    CopyBackManagedAbiNativeFrame(frame);

    float64_t rewritten {0};
    int64_t result {0};
    memory::copy(&rewritten, packed.data() + 1, sizeof(rewritten));
    memory::copy(&result, packed.data() + 17, sizeof(result));
    CHECK(packed[0] == 7);
    CHECK(rewritten == -25.0);
    CHECK(result == -123456789);
    CHECK(bytes.front() == 0);
    CHECK(bytes.back() == 0);

    ManagedAbiNativeFrame event_frame {BuildManagedAbiNativeFrame(packed, args)};
    CHECK_FALSE(GetManagedAbiNativeFrameResult(event_frame));
    CHECK_THROWS(GetManagedAbiNativeFrameArg(frame, args.size()));
    CHECK_THROWS(BuildManagedAbiNativeFrame(packed.first(2), args));
#endif
}

TEST_CASE("ManagedScriptBaker")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path managed_reference {managed_source_dir / "References" / "ManagedDependency.dll"};
    std::filesystem::path managed_analyzer {managed_source_dir / "Analyzers" / "ManagedAnalyzer.csproj"};
    std::filesystem::path banned_symbols {managed_source_dir / "Analyzers" / "BannedSymbols.txt"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Attributes.cs", "namespace FOnline { public sealed class ModuleInitAttribute : System.Attribute { public ModuleInitAttribute(int priority = 0) {} } }\n");
    WriteTextFile(core_scripts_dir / "CoreTagged.cs", "namespace FOnline {\n    ///@ Enum CoreMirrorTag A\n    public static class CoreTagged {}\n}\n");
    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(managed_reference, "managed-reference\n");
    WriteTextFile(managed_analyzer, "<Project />\n");
    WriteTextFile(managed_source_dir / "Compiler" / "UnitCompiler.csproj", "<Project />\n");
    WriteTextFile(banned_symbols, "M:System.Environment.Exit(System.Int32);Process lifetime is not the script layer's decision.\n");

    std::filesystem::path server_source {script_dir / "ServerOnly.cs"};
    std::filesystem::path client_source {script_dir / "ClientOnly.cs"};
    std::filesystem::path mapper_source {script_dir / "MapperOnly.cs"};
    std::filesystem::path shared_source {script_dir / "Shared.cs"};
    std::filesystem::path tilde_source {script_dir / "Tilde~1.cs"};

    WriteTextFile(server_source,
        "#if SERVER\n"
        "namespace Demo { public static class ServerOnly {\n"
        "[ItemInit]\n"
        "public static void InitDoor(Item item, bool firstTime) {}\n"
        "[CritterInit]\n"
        "public static void InitCritter(Critter cr, bool firstTime) {}\n"
        "[MapInit]\n"
        "public static void InitMap(Map map, bool firstTime) {}\n"
        "[LocationInit]\n"
        "public static void InitLocation(Location loc, bool firstTime) {}\n"
        "} }\n"
        "#endif\n");
    WriteTextFile(client_source, "#if CLIENT\nnamespace Demo { public static class ClientOnly {} }\n#endif\n");
    WriteTextFile(mapper_source, "#if MAPPER\nnamespace Demo { public static class MapperOnly {} }\n#endif\n");
    WriteTextFile(shared_source, "namespace Demo { public static class Shared {} }\n");
    WriteTextFile(tilde_source, "namespace Demo { public static class TildePath {} }\n");
    WriteTextFile(script_dir / "Obsolete.gen.cs", "namespace Demo { public static class ObsoleteGeneratedCode {} }\n");
    WriteTextFile(script_dir / "ObsoleteOwned.gen.cs", MakeManagedGeneratedCs("namespace Demo { public static class ObsoleteOwnedGeneratedCode {} }\n"));
    WriteTextFile(script_dir / "Obsolete.gen.csproj", "<Project />\n");
    WriteTextFile(script_dir / "Obsolete.gen.sln", "Microsoft Visual Studio Solution File, Format Version 12.00\n");
    WriteTextFile(script_dir / "Obsolete.gen.txt", "stale generated sidecar\n");
    WriteTextFile(script_dir / "UnitManaged.Server.gen.csproj", "<Project />\n");

    std::filesystem::path work_dir {temp_dir.Path() / "Work"};
    std::filesystem::create_directories(work_dir);
    WriteTextFile(temp_dir.Path() / "ManagedRoot.fomain", MakeCompleteConfigBakerConfig());
    ScopedCurrentPath current_path {work_dir};

    TestRig rig {"ManagedRoot.fomain", temp_dir.Path().string()};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {"ManagedSupport/CoreScripts", "Scripts/Managed"});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, "Scripts/Managed");
    OverrideSetting(rig.Settings.ManagedScript.ExtraSources,
        vector<string> {
            "Server,Scripts/Managed/ServerOnly.cs",
            "Client,Scripts/Managed/ClientOnly.cs",
            "Mapper,Scripts/Managed/MapperOnly.cs",
            "*,Scripts/Managed/Shared.cs",
            "*,Scripts/Managed/Tilde~1.cs",
        });
    OverrideSetting(rig.Settings.ManagedScript.ExtraReferences, vector<string> {"Server,System.Xml", "Server,ManagedSupport/References/ManagedDependency.dll", "*,System.Core", "Server,ManagedSupport/Compiler/UnitCompiler.csproj"});
    OverrideSetting(rig.Settings.ManagedScript.Analyzers, vector<string> {"ManagedSupport/Analyzers/ManagedAnalyzer.csproj"});
    OverrideSetting(rig.Settings.ManagedScript.AnalyzerPackages, vector<string> {"Unit.Analyzer,1.2.3", "Unit.Banned.Analyzer,4.5.6"});
    OverrideSetting(rig.Settings.ManagedScript.AdditionalFiles, vector<string> {"ManagedSupport/Analyzers/BannedSymbols.txt"});
    OverrideSetting(rig.Settings.ManagedScript.AnalysisLevel, "10.0");
    OverrideSetting(rig.Settings.ManagedScript.AnalysisMode, "All");
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitProject");
    rig.AddBakedFile("Metadata.fometa-server",
        MakeMetadataBlob({
            {"Entity", {{"ManagedInner", "HasProtos"}, {"ManagedGlobal"}}},
            {"EntityHolder", {{"Server", "Critter", "ManagedInner", "ManagedEntry"}, {"Server", "Game", "ManagedGlobal", "ManagedGlobal"}}},
            {"Event", {{"Game", "OnManagedTest", "int32", "", "value"}, {"Critter", "OnManagedTouched", "Critter", "", "other", "int32", "", "power"}, {"Game", "OnManagedArray", "int32 []", "", "values"}, {"Game", "OnManagedDict", "string = > string", "", "values"}, {"Game", "OnManagedMutablePosition", "int32", "", "first", "int32", "", "second", "int32 &", "", "third"}}},
            {"Property",
                {{"Game", "Server", "string", "ManagedTitle", "Mutable"}, {"Game", "Server", "ManagedRoute", "ManagedRouteValue", "Mutable"}, {"Game", "Server", "int32 []", "ManagedSteps", "Mutable"}, {"Game", "Server", "uint16", "ManagedNarrowLimit", "Mutable"}, {"Critter", "Server", "int16", "ManagedSkill", "Mutable"}, {"Critter", "Server", "int8", "ManagedInt8", "Mutable"}, {"Critter", "Server", "uint8", "ManagedUInt8", "Mutable"}, {"Critter", "Server", "int32", "ManagedInt32", "Mutable"}, {"Critter", "Server", "uint32", "ManagedUInt32", "Mutable"}, {"Critter", "Server", "int64", "ManagedInt64", "Mutable"}, {"Critter", "Server", "uint64", "ManagedUInt64", "Mutable"}, {"Critter", "Server", "float32", "ManagedFloat32", "Mutable"}, {"Critter", "Server", "float64", "ManagedFloat64", "Mutable"}, {"Critter", "Server", "bool", "ManagedBool", "Mutable"}, {"Critter", "Server", "CritterVisibilityMode", "ManagedEnum", "Mutable"}, {"Critter", "Server", "bool", "ManagedProbe", "Component"},
                    {"Critter", "Server", "int32", "ManagedProbe.Value"}, {"Critter", "Server", "int32", "Managed_Underscore", "Mutable"}, {"Critter", "Server", "mpos", "ManagedHex", "Mutable"}, {"Critter", "Server", "ucolor", "ManagedTint", "Mutable"}, {"Critter", "Server", "hstring=>hstring[]", "ManagedCheckpointEntries", "Mutable"}, {"Critter", "Server", "int32=>string[]", "ManagedTextGroups", "Mutable"}, {"Critter", "Server", "any", "ManagedAnyValue", "Mutable"}, {"Critter", "Server", "any[]", "ManagedAnyList", "Mutable"}}},
            {"RefType", {{"ManagedRoute", "Step", "int32", "0", "Note", "string", "0", "Values", "int32[]", "0", "Checkpoint", "bool", "1", "Component", "Checkpoint.Index", "int32", "0", "Checkpoint.Label", "string", "0"}}},
            {"RemoteCall", {{"ManagedMoveProbe", "UnitManaged.cs", "In", "int32", "", "step", "0", "mpos", "", "hex", "0"}, {"ManagedMoveProbeTwin", "UnitManaged.cs", "In", "int32", "", "step", "0", "mpos", "", "hex", "0"}, {"ManagedTextProbe", "UnitManaged.cs", "In", "string", "", "text", "0"}}},
        }));
    rig.AddBakedFile("Metadata.fometa-client", MakeMetadataBlob({{"Setting", {{"Android.GradleDependency.Sample", "string"}, {"Android.ManifestMetaData.class", "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    // The batch application shows these steps as its progress
    vector<string> steps {};
    BakingContextOptions context_options {rig.MakeContextOptions()};
    context_options.Step = [&steps](string_view step) { steps.emplace_back(step); };
    context_options.DryRun = true;

    ManagedScriptBaker baker {safe_alloc::make_shared<BakingContext>(std::move(context_options))};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    CHECK(rig.Outputs.empty());
    CHECK(steps.empty());

    int32_t blocked_output_path {GENERATE(0, 1, 2)};
    CAPTURE(blocked_output_path);

    if (blocked_output_path) {
        auto blocked_output {script_dir / (blocked_output_path == 1 ? "ServerEnums.gen.cs" : "ServerEnums.gen.cs.tmp")};
        REQUIRE(std::filesystem::create_directory(blocked_output));
        CHECK_THROWS(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(std::filesystem::is_directory(blocked_output));

        if (blocked_output_path == 1) {
            CHECK_FALSE(std::filesystem::exists(script_dir / "ServerEnums.gen.cs.tmp"));
        }

        return;
    }

    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    CHECK(rig.Outputs.contains("Assemblies/Assemblies-server/TestPack.Server.dll"));
    CHECK(rig.Outputs.contains("Assemblies/Assemblies-client/TestPack.Client.dll"));
    CHECK(rig.Outputs.contains("Assemblies/Assemblies-mapper/TestPack.Mapper.dll"));
    CHECK(steps == vector<string> {"compile Server", "compile Client", "compile Mapper"});

    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitManaged.csproj"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitManaged.Server.gen.csproj"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitProject.csproj"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitProject.gen.csproj"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitProject.sln"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "UnitProject.gen.sln"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "ServerEnums.cs"));
    CHECK_FALSE(std::filesystem::exists(temp_dir.Path() / "ServerEnums.gen.cs"));

    CHECK_FALSE(std::filesystem::exists(script_dir / "UnitManaged.Server.csproj"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "UnitManaged.Server.gen.csproj"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "UnitProject.csproj"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "UnitProject.sln"));
    CHECK(std::filesystem::exists(script_dir / "UnitProject.gen.csproj"));
    CHECK(std::filesystem::exists(script_dir / "FOnline.ManagedHost.gen.csproj"));
    CHECK(std::filesystem::exists(script_dir / "UnitProject.gen.sln"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ServerEnums.cs"));
    CHECK(std::filesystem::exists(script_dir / "ServerEnums.gen.cs"));
    CHECK(std::filesystem::exists(script_dir / "ServerAbi.gen.cs"));
    CHECK(std::filesystem::exists(script_dir / "ClientEnums.gen.cs"));
    CHECK(std::filesystem::exists(script_dir / "MapperEnums.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(work_dir / "Scripts"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "Attributes.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "CoreTagged.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "Initializator.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "Native.gen.cs"));
    CHECK(std::filesystem::exists(script_dir / "Obsolete.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ObsoleteOwned.gen.cs"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "Obsolete.gen.csproj"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "Obsolete.gen.sln"));
    CHECK(std::filesystem::exists(script_dir / "Obsolete.gen.txt"));

    string solution {ReadTextFile(script_dir / "UnitProject.gen.sln")};
    CHECK(solution.find("Microsoft Visual Studio Solution File, Format Version 12.00") != string::npos);
    CHECK(solution.find("# <auto-generated />") != string::npos);
    CHECK(solution.find("Do not edit it manually") != string::npos);
    CHECK(solution.find("Project(\"{FAE04EC0-301F-11D3-BF4B-00C04F79EFBC}\") = \"UnitProject\", \"UnitProject.gen.csproj\"") != string::npos);
    CHECK(solution.find("Project(\"{FAE04EC0-301F-11D3-BF4B-00C04F79EFBC}\") = \"FOnline.ManagedHost\", \"FOnline.ManagedHost.gen.csproj\"") != string::npos);
    CHECK(solution.find("Server|AnyCPU = Server|AnyCPU") != string::npos);
    CHECK(solution.find("Client|AnyCPU = Client|AnyCPU") != string::npos);
    CHECK(solution.find("Mapper|AnyCPU = Mapper|AnyCPU") != string::npos);

    string unified_project {ReadTextFile(script_dir / "UnitProject.gen.csproj")};
    CHECK(unified_project.find("<auto-generated />") != string::npos);
    CHECK(unified_project.find("Do not edit it manually") != string::npos);
    CHECK(unified_project.find("<Configurations>Server;Client;Mapper</Configurations>") != string::npos);
    CHECK(unified_project.find("<AssemblyName>TestPack.Server</AssemblyName>") != string::npos);
    CHECK(unified_project.find("<AssemblyName>TestPack.Client</AssemblyName>") != string::npos);
    CHECK(unified_project.find("<AssemblyName>TestPack.Mapper</AssemblyName>") != string::npos);
    CHECK(unified_project.find("<TargetFramework>net10.0</TargetFramework>") != string::npos);
    CHECK(unified_project.find("TRACE;SERVER") != string::npos);
    CHECK(unified_project.find("<OutputPath>$(FOnlineBakeRoot)/") != string::npos);
    CHECK(unified_project.find("/TestPack/Assemblies/ServerAssemblies/</OutputPath>") != string::npos);
    CHECK(unified_project.find("ServerEnums.gen.cs") != string::npos);
    CHECK(unified_project.find("ServerAbi.gen.cs") != string::npos);
    CHECK(unified_project.find("ClientEnums.gen.cs") != string::npos);
    CHECK(unified_project.find("MapperEnums.gen.cs") != string::npos);
    CHECK(unified_project.find("CoreScripts/Attributes.cs") != string::npos);
    CHECK(unified_project.find("CoreScripts/Initializator.cs") != string::npos);
    CHECK(unified_project.find("CoreScripts/Native.cs") != string::npos);
    CHECK(unified_project.find("Native.gen.cs") == string::npos);
    CHECK(unified_project.find("ServerOnly.cs") != string::npos);
    CHECK(unified_project.find("ClientOnly.cs") != string::npos);
    CHECK(unified_project.find("MapperOnly.cs") != string::npos);
    CHECK(unified_project.find("Shared.cs") != string::npos);
    CHECK(unified_project.find("Tilde~1.cs") != string::npos);
    CHECK(unified_project.find("System.Core") != string::npos);
    CHECK(unified_project.find("../../ManagedSupport/References/ManagedDependency.dll") != string::npos);
    CHECK(unified_project.find("../../ManagedSupport/Analyzers/ManagedAnalyzer.csproj") != string::npos);
    CHECK(unified_project.find("System.Xml") != string::npos);
    CHECK(unified_project.find("Obsolete.gen.cs") != string::npos);
    CHECK(unified_project.find("<ProjectReference Include=\"FOnline.ManagedHost.gen.csproj\" />") != string::npos);

    // A project among the extra references builds as itself, and only the target naming it copies its package assemblies
    CHECK(unified_project.find("<ProjectReference Include=\"../../ManagedSupport/Compiler/UnitCompiler.csproj\" GlobalPropertiesToRemove=\"OutputPath;Configuration;Platform\" />") != string::npos);
    CHECK(unified_project.find("<Reference Include=\"UnitCompiler\">") == string::npos);
    string_view native_define = FO_NATIVE_SCRIPTING ? ";NATIVE_SCRIPTING" : "";
    CHECK(unified_project.find(strex("<DefineConstants>TRACE;SERVER{}</DefineConstants>\n    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>\n    <SatelliteResourceLanguages>en</SatelliteResourceLanguages>", native_define).str()) != string::npos);
    CHECK(unified_project.find(strex("<DefineConstants>TRACE;CLIENT{}</DefineConstants>\n  </PropertyGroup>", native_define).str()) != string::npos);
    CHECK(unified_project.find(strex("<DefineConstants>TRACE;MAPPER{}</DefineConstants>\n  </PropertyGroup>", native_define).str()) != string::npos);

    // Every target keeps its portable PDB inside the assembly, so script frames carry file and line wherever it runs
    for (string_view target : {"Server", "Client", "Mapper"}) {
        CHECK(unified_project.find(strex("== '{}|AnyCPU' \">\n    <DebugType>embedded</DebugType>", target).str()) != string::npos);
    }

    // The analysis profile: level and mode as properties, analyzer packages as private package references,
    // and the analyzer configuration file as an AdditionalFiles item beside them
    CHECK(unified_project.find("<EnableNETAnalyzers>true</EnableNETAnalyzers>") != string::npos);
    CHECK(unified_project.find("<AnalysisLevel>10.0</AnalysisLevel>") != string::npos);
    CHECK(unified_project.find("<CheckForOverflowUnderflow>true</CheckForOverflowUnderflow>") != string::npos);
    CHECK(unified_project.find("<AnalysisMode>All</AnalysisMode>") != string::npos);
    CHECK(unified_project.find("<PackageReference Include=\"Unit.Analyzer\" Version=\"1.2.3\" PrivateAssets=\"all\" />") != string::npos);
    CHECK(unified_project.find("<PackageReference Include=\"Unit.Banned.Analyzer\" Version=\"4.5.6\" PrivateAssets=\"all\" />") != string::npos);
    CHECK(unified_project.find("<AdditionalFiles Include=\"../../ManagedSupport/Analyzers/BannedSymbols.txt\" />") != string::npos);

    string managed_host_project {ReadTextFile(script_dir / "FOnline.ManagedHost.gen.csproj")};
    CHECK(managed_host_project.find("<AssemblyName>FOnline.ManagedHost</AssemblyName>") != string::npos);
    CHECK(managed_host_project.find("<TargetFramework>net10.0</TargetFramework>") != string::npos);
    // Restore writes project.assets.json per intermediate directory, and the script project shares this directory, so
    // the host restores into its own one, named before the SDK props read it
    size_t host_intermediate_pos {managed_host_project.find("<BaseIntermediateOutputPath>obj/FOnline.ManagedHost/</BaseIntermediateOutputPath>")};
    size_t host_sdk_props_pos {managed_host_project.find("<Import Project=\"Sdk.props\" Sdk=\"Microsoft.NET.Sdk\" />")};
    CHECK(host_intermediate_pos != string::npos);
    CHECK(host_sdk_props_pos != string::npos);
    CHECK(host_intermediate_pos < host_sdk_props_pos);
    CHECK(managed_host_project.find("<Import Project=\"Sdk.targets\" Sdk=\"Microsoft.NET.Sdk\" />") != string::npos);
    CHECK(managed_host_project.find("<Project Sdk=") == string::npos);
    CHECK(managed_host_project.find("ManagedHost/ManagedLoadContextHost.cs") != string::npos);
    CHECK(managed_host_project.find("<DebugType>embedded</DebugType>") != string::npos);
    // The profile covers the script project only; the host compiles engine-owned source
    CHECK(managed_host_project.find("<AnalysisMode>") == string::npos);
    CHECK(managed_host_project.find("<CheckForOverflowUnderflow>true</CheckForOverflowUnderflow>") != string::npos);
    CHECK(managed_host_project.find("<PackageReference") == string::npos);

    string server_enums {ReadTextFile(script_dir / "ServerEnums.gen.cs")};
    CHECK(server_enums.find("// <auto-generated />") == 0);
    CHECK(server_enums.find("Do not edit it manually") != string::npos);
    CHECK(server_enums.find("namespace FOnline;\n\nusing System;") != string::npos);
    CHECK(server_enums.find("namespace FOnline\n{") == string::npos);

    string server_entities {ReadTextFile(script_dir / "ServerEntities.gen.cs")};
    CHECK(server_entities.find("NotImplementedException") == string::npos);
    CHECK(server_entities.find("NotSupportedException") == string::npos);
    CHECK(server_entities.find("public static string ManagedTitle") != string::npos);
    // A value no fixed layout carries stays boxed, but travels by registrar index: no owner or property name crosses
    CHECK(server_entities.find("public static string ManagedTitle\n    {\n        get\n        {\n            return (string)global::FOnline.Native.GetProperty(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetProperty(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("\"ManagedTitle\",") == string::npos);
    CHECK(server_entities.find("public static ManagedRoute ManagedRouteValue") != string::npos);
    CHECK(server_entities.find("public static ManagedRoute ManagedRouteValue\n    {\n        get\n        {\n            return (ManagedRoute)global::FOnline.Native.GetProperty(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("public static List<int> ManagedSteps") != string::npos);
    // An array of fixed-size values crosses as raw bytes into the list's own storage
    CHECK(server_entities.find("public static List<int> ManagedSteps\n    {\n        get\n        {\n            return global::FOnline.Native.GetPropertyList<int>(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetPropertyList<int>(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("public static ushort ManagedNarrowLimit") != string::npos);
    CHECK(server_entities.find("return global::FOnline.Native.GetPropertyValue<ushort>(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetPropertyValue<ushort>(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find("public short ManagedSkill") != string::npos);
    CHECK(server_entities.find("short result = (short)global::FOnline.Native.GetEntityValueAsInt(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetEntityValueAsInt(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.GetPropertyValue<bool>(_entityPtr, ") != string::npos);

    for (string_view scalar_type : {"sbyte", "byte", "short"}) {
        CHECK(server_entities.find(strex("{} result = ({})global::FOnline.Native.GetEntityValueAsInt(_entityPtr, ", scalar_type, scalar_type).str()) != string::npos);
    }

    for (string_view scalar_type : {"int", "uint", "long", "ulong", "float", "double", "bool", "CritterVisibilityMode"}) {
        CHECK(server_entities.find(strex("global::FOnline.Native.GetPropertyValue<{}>(_entityPtr, ", scalar_type).str()) != string::npos);
    }

    CHECK(server_entities.find("bool HasManagedProbe\n    {\n        get\n        {\n            bool result = global::FOnline.Native.GetPropertyValue<bool>(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.GetPropertyValue<CritterVisibilityMode>(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.GetPropertyValue<mpos>(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetPropertyValue<mpos>(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.GetPropertyValue<ucolor>(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("public Dictionary<hstring, List<hstring>> ManagedCheckpointEntries") != string::npos);
    CHECK(server_entities.find("public Dictionary<hstring, List<hstring>> ManagedCheckpointEntries\n    {\n        get\n        {\n            Dictionary<hstring, List<hstring>> result = (Dictionary<hstring, List<hstring>>?)global::FOnline.Native.GetPropertyCollection(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SetProperty(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("public Dictionary<int, List<string>> ManagedTextGroups") != string::npos);
    CHECK(server_entities.find("public Dictionary<int, List<string>> ManagedTextGroups\n    {\n        get\n        {\n            Dictionary<int, List<string>> result = (Dictionary<int, List<string>>?)global::FOnline.Native.GetPropertyCollection(_entityPtr, ") != string::npos);
    // An empty collection comes back as null and is created by the accessor
    CHECK(server_entities.find(") ?? new Dictionary<int, List<string>>();") != string::npos);
    CHECK(server_entities.find(") ?? new List<any>();") != string::npos);
    // `any` is a type of its own on the script surface, not the string the engine stores it as
    CHECK(server_entities.find("public any ManagedAnyValue\n    {\n        get\n        {\n            any result = (any)global::FOnline.Native.GetProperty(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("public List<any> ManagedAnyList\n    {\n        get\n        {\n            List<any> result = (List<any>?)global::FOnline.Native.GetPropertyCollection(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("public any GetAsAny<TProp>(TProp prop) where TProp : unmanaged, System.Enum") != string::npos);
    CHECK(server_entities.find("public void SetAsAny<TProp>(TProp prop, any value) where TProp : unmanaged, System.Enum") != string::npos);
    CHECK(server_entities.find("public string ManagedAnyValue") == string::npos);
    CHECK(server_entities.find("public static List<mpos> TraceHexLine") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.CallMethodBoxed(") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.CallMethodIndexed(") != string::npos);
    CHECK(server_entities.find("Native.CallMethod(\n") == string::npos);
    CHECK(server_entities.find("\"TraceHexLine\"") == string::npos);
    CHECK(server_entities.find("return (List<mpos>)__result;") != string::npos);
    CHECK(server_entities.find("public static void DestroyEntities([RequiresCover] List<Entity> entities)") != string::npos);
    CHECK(server_entities.find("public static void DestroyEntities(List<ident> ids)") == string::npos);
    CHECK(server_entities.find("\"DestroyEntities\"") == string::npos);
    CHECK(server_entities.find("Convert.ToInt32") == string::npos);
    CHECK(server_entities.find("global::FOnline.Native.EnumToInt32(prop)") != string::npos);
    CHECK(server_entities.find("internal static class PropertyCallbackAdapters") != string::npos);
    CHECK(server_entities.find("public static int DivRem(") != string::npos);
    CHECK(server_entities.find("ReadUnaligned<int>(") != string::npos);
    CHECK(server_entities.find("public static void Destroy<T>(T? entity) where T : Entity") != string::npos);
    CHECK(server_entities.find("public static void Destroy<T>(System.Collections.Generic.List<T>? entities) where T : Entity") != string::npos);
    CHECK(server_entities.find("DestroyEntity(entities[__i]);") != string::npos);
    CHECK(server_entities.find("public static ManagedGlobal AddManagedGlobal()") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.CreateInnerEntity(IntPtr.Zero, ") != string::npos);
    CHECK(server_entities.find(", IntPtr.Zero);") != string::npos);
    CHECK(server_entities.find("CreateInnerEntity(IntPtr.Zero, \"ManagedGlobal\"") == string::npos);
    CHECK(server_entities.find("public static bool HasManagedGlobals()") != string::npos);
    CHECK(server_entities.find("public static System.Collections.Generic.List<ManagedGlobal> GetManagedGlobals()") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.FillInnerEntities(") != string::npos);
    CHECK(server_entities.find("GetInnerEntityAt") == string::npos);
    CHECK(server_entities.find("GetInnerEntityCount") == string::npos);
    CHECK(server_entities.find("public ManagedInner AddManagedEntry(hstring pid)") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.CreateInnerEntity(_entityPtr, ") != string::npos);
    CHECK(server_entities.find("CreateInnerEntity(_entityPtr, \"ManagedEntry\"") == string::npos);
    CHECK(server_entities.find("public bool HasManagedEntrys()") != string::npos);
    CHECK(server_entities.find("public System.Collections.Generic.List<ManagedInner> GetManagedEntrys()") != string::npos);
    CHECK(server_entities.find("public ManagedInner? GetManagedEntry(ident id)") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.GetInnerEntity(_entityPtr, ") != string::npos);
    // The holder's cover reaches the records it owns, so the cover analyzer accepts them as covered
    CHECK(server_entities.find("    [return: ProvidesCover]\n    public static ManagedGlobal AddManagedGlobal()") != string::npos);
    CHECK(server_entities.find("    [return: ProvidesCover]\n    public static System.Collections.Generic.List<ManagedGlobal> GetManagedGlobals()") != string::npos);
    CHECK(server_entities.find("    [return: ProvidesCover]\n    public ManagedInner AddManagedEntry(hstring pid)") != string::npos);
    CHECK(server_entities.find("    [return: ProvidesCover]\n    public System.Collections.Generic.List<ManagedInner> GetManagedEntrys()") != string::npos);
    CHECK(server_entities.find("    [return: ProvidesCover]\n    public ManagedInner? GetManagedEntry(ident id)") != string::npos);
    CHECK(server_entities.find("public int GetManagedEntrys([ProvidesCover] ManagedInner[] buffer)") != string::npos);
    CHECK(server_entities.find("GetInnerEntity(_entityPtr, \"ManagedEntry\"") == string::npos);
    CHECK(server_entities.find("public static void AddPropertySetter(CritterProperty property, global::System.Func<Critter, global::System.Threading.Tasks.Task> setter)") != string::npos);
    CHECK(server_entities.find("public static void AddPropertyDeferredSetter(CritterProperty property, global::System.Func<Critter, global::System.Threading.Tasks.Task> setter)") != string::npos);
    CHECK(server_entities.find("public static void AddPropertySetter(CritterProperty property, global::FOnline.PropertySetter<Critter, short> setter)") != string::npos);
    CHECK(server_entities.find("public static void AddPropertySetter(CritterProperty property, global::FOnline.PropertySetterWithProperty<Critter, CritterProperty, short> setter)") != string::npos);
    CHECK(server_entities.find("CritterProperty.ManagedProbe_Value => \"ManagedProbe.Value\",") != string::npos);
    CHECK(server_entities.find("public int Managed_Underscore") != string::npos);
    CHECK(server_entities.find("CritterProperty.Managed_Underscore =>") == string::npos);
    CHECK(server_entities.find("_ => property.ToString(),") != string::npos);

    for (string_view callback : {"SetPropertyGetter", "AddPropertyDeferredSetter", "AddPropertySetter", "AddPropertySetterWithProperty"}) {
        string_view argument {callback == "SetPropertyGetter" ? "getter" : "setter"};
        CHECK(server_entities.find(strex("global::FOnline.Native.{}(\"Critter\", GetPropertyCallbackName(property), {});", callback, argument).str()) != string::npos);
        CHECK(server_entities.find(strex("global::FOnline.Native.{}(\"Critter\", property.ToString(), {});", callback, argument).str()) == string::npos);
    }

    CHECK(server_entities.find("public static Dictionary<string, string> ReadConfigSection(\n        string resourcePath,\n        string sectionName\n    )") != string::npos);
    CHECK(server_entities.find("object __result = global::FOnline.Native.CallMethodBoxed(") != string::npos);
    CHECK(server_entities.find("return (Dictionary<string, string>)__result;") != string::npos);
    CHECK(server_entities.find("public static Dictionary<string, string> DbGetRecord(hstring collectionName, string id)") != string::npos);
    CHECK(server_entities.find("\"ReadConfigSection\"") == string::npos);
    CHECK(server_entities.find("\"DbGetRecord\"") == string::npos);
    CHECK(server_entities.find("public static void DbInsertRecord(\n        hstring collectionName,\n        string id,\n        Dictionary<string, string> keyValues\n    )") != string::npos);
    CHECK(server_entities.find("\"DbInsertRecord\"") == string::npos);
    CHECK(server_entities.find("public static uint StartTimeEvent(timespan delay, Callback_void? func)") != string::npos);
    CHECK(server_entities.find("public static uint StartTimeEvent(timespan delay, Callback_voidAsync? func)") != string::npos);
    CHECK(server_entities.find("public static int CountTimeEvent(Callback_voidAsync? func, bool excludeExecuting = false)") != string::npos);
    CHECK(server_entities.find("public static int CountTimeEvent(Callback_void? func, bool excludeExecuting = false)") != string::npos);
    CHECK(server_entities.find("public static int CountTimeEvent(uint id, bool excludeExecuting = false)") != string::npos);
    CHECK(server_entities.find("public static void StopTimeEvent(Callback_voidAsync? func)") != string::npos);
    CHECK(server_entities.find("public static void RepeatTimeEvent(Callback_voidAsync? func, timespan repeat)") != string::npos);
    CHECK(server_entities.find("Callback_void_CritterAsync? func") != string::npos);

    CHECK(server_entities.find("return (uint)__result;") != string::npos);
    CHECK(server_entities.find("public static uint DecodeUtf8(string text, ref int length)") != string::npos);
    // A string travels beside the frame, so a call with one boxes nothing
    CHECK(server_entities.find("object?[] __args = new object?[]\n        {\n            text,\n            length,\n        };") == string::npos);
    CHECK(server_entities.find("__texts.Arg0 = text;\n") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.CallMethodTexts(") != string::npos);
    CHECK(server_entities.find("return __texts.Result;\n") != string::npos);
    CHECK(server_entities.find("\"DecodeUtf8\"") == string::npos);
    CHECK(server_entities.find("length = global::System.Runtime.CompilerServices.Unsafe.ReadUnaligned<int>(ref __frame[") != string::npos);
    CHECK(server_entities.find("public static void GetHexInterval(mpos fromHex, mpos toHex, ref ipos hexOffset)") != string::npos);
    CHECK(server_entities.find("Unsafe.WriteUnaligned(ref __frame[") != string::npos);
    CHECK(server_entities.find("object?[] __args = new object?[]\n        {\n            fromHex,\n            toHex,\n            hexOffset,\n        };") == string::npos);
    CHECK(server_entities.find("\"GetHexInterval\"") == string::npos);
    CHECK(server_entities.find("hexOffset = global::System.Runtime.CompilerServices.Unsafe.ReadUnaligned<ipos>(ref __frame[") != string::npos);
    CHECK(server_entities.find("public static GameOnManagedTestEvent OnManagedTest") != string::npos);
    CHECK(server_entities.find("__event_OnManagedTest") == string::npos);
    CHECK(server_entities.find("return new GameOnManagedTestEvent(IntPtr.Zero);") != string::npos);
    CHECK(server_entities.find("public static List<Critter> GetCritters(CritterFindType findType)") != string::npos);
    CHECK(server_entities.find("public void RefreshVisibility()") != string::npos);

    string client_entities {ReadTextFile(script_dir / "ClientEntities.gen.cs")};
    CHECK(client_entities.find("public void RefreshView()") != string::npos);
    CHECK(client_entities.find("public void SetDayColors(ucolor mapDayColor, int mapLightCapacity, int globalLightCapacity)") != string::npos);
    CHECK(client_entities.find("public static VideoPlayback CreateVideoPlayback(string videoName, bool looped)") != string::npos);
    CHECK(client_entities.find("public static void DrawVideoPlayback(VideoPlayback? video, ipos pos, isize size)") != string::npos);

    string server_abi {ReadTextFile(script_dir / "ServerAbi.gen.cs")};
    CHECK(server_abi.find("global::FOnline.Native.RegisterWrapperFactory<Critter>(static nativePtr => new Critter(nativePtr));") != string::npos);
    CHECK(server_abi.find("global::FOnline.Native.RegisterWrapperFactory<Game>") == string::npos);
    CHECK(server_abi.find("global::FOnline.Native.RegisterWrapperFactory<CritterManagedProbeComponent>(static nativePtr => new CritterManagedProbeComponent(nativePtr));") != string::npos);
    CHECK(server_abi.find("static partial void BindGeneratedAbi()") != string::npos);
    CHECK(server_abi.find("global::FOnline.Native.BindAbi(") != string::npos);
    CHECK(server_abi.find("internal const int GeneratorIdentity = ") != string::npos);
    CHECK(server_abi.find("internal static class ManagedAbi") != string::npos);

    string server_events {ReadTextFile(script_dir / "ServerEvents.gen.cs")};
    CHECK(server_events.find("NotImplementedException") == string::npos);
    CHECK(server_events.find("private readonly IntPtr _entityPtr;") != string::npos);
    CHECK(server_events.find("private GameOnManagedTestEventHandler? _handlers;") == string::npos);
    // Subscriptions live on the entity: the accessor is a stateless struct, so every wrapper reaches the same ones
    CHECK(server_events.find("public readonly struct GameOnManagedTestEvent\n") != string::npos);
    CHECK(server_events.find("_nativeSubscriptions") == string::npos);
    CHECK(server_events.find("public delegate global::System.Threading.Tasks.Task GameOnManagedTestEventHandlerAsync") != string::npos);
    CHECK(server_events.find("public delegate global::System.Threading.Tasks.Task<EventResult> GameOnManagedTestEventHandlerAsyncResult") != string::npos);
    CHECK(server_events.find("public void Subscribe(\n        GameOnManagedTestEventHandlerAsync handler") != string::npos);
    CHECK(server_events.find("public void Subscribe(\n        GameOnManagedTestEventHandlerAsyncResult handler") != string::npos);
    CHECK(server_events.find("public void Unsubscribe(GameOnManagedTestEventHandlerAsyncResult handler)") != string::npos);
    CHECK(server_events.find("{ if (handler == null)") == string::npos);
    CHECK(server_events.find("global::FOnline.Native.RequireEventAttribute(handler);\n        global::FOnline.Native.SubscribeEvent(\n") != string::npos);
    CHECK(server_events.find("\"OnManagedTest\"") == string::npos);
    CHECK(server_events.find("false,\n            (int)priority);") != string::npos);
    CHECK(server_events.find("global::FOnline.Native.UnsubscribeEvent(\n") != string::npos);
    CHECK(server_events.find("_entityPtr,\n            handler);") != string::npos);
    CHECK(server_events.find("global::FOnline.Native.UnsubscribeAllEvents(") != string::npos);
    CHECK(server_events.find("FireEventIndexed(") != string::npos);
    CHECK(server_events.find("FireEventBoxed(") != string::npos);
    CHECK(server_events.find("internal static void AdaptInvoke(global::System.Delegate handler, bool hasExplicitResult, global::System.IntPtr entityPtr, ref byte frame, int frameSize, ref int result)") != string::npos);
    CHECK(server_events.find("return (int)EventResult") == string::npos);
    // A faulting handler without an explicit result must not stop the chain
    CHECK(server_events.find("result = (int)(hasExplicitResult ? EventResult.StopChain : EventResult.ContinueChain);") != string::npos);
    CHECK(server_events.find("result = (int)EventResult.StopChain;") == string::npos);
    // The frame takes back what a handler wrote only when the handler did not fail
    CHECK(server_events.find("InvokeEvent(handler, hasExplicitResult, __args, ref __faulted);\n            if (!__faulted) {\n") != string::npos);
    CHECK(server_events.find("InvokeEvent(handler, hasExplicitResult, __args);\n") != string::npos);

    // An entity argument rides the event frame as a pointer slot: the adapter wraps it, Fire writes the wrapper's pointer
    CHECK(server_events.find("Critter __a0 = global::FOnline.Native.WrapEntityNotNull<Critter>(global::FOnline.Native.ReadHandleSlot(ref global::System.Runtime.CompilerServices.Unsafe.Add(ref frame, 0)));") != string::npos);
    CHECK(server_events.find("int __a1 = global::System.Runtime.CompilerServices.Unsafe.ReadUnaligned<int>(ref global::System.Runtime.CompilerServices.Unsafe.Add(ref frame, 8));") != string::npos);
    CHECK(server_events.find("global::System.Runtime.CompilerServices.Unsafe.WriteUnaligned(ref __frame[0], global::FOnline.Native.MakeHandleSlot(other.EntityPtr));") != string::npos);
    CHECK(server_events.find("return EventResult.StopChain;") != string::npos);
    CHECK(server_events.find("public delegate void GameOnManagedArrayEventHandler(List<int> values)") != string::npos);
    CHECK(server_events.find("object?[] __args = new object?[]\n            {\n                values,\n            };") != string::npos);
    CHECK(server_events.find("public delegate void GameOnManagedDictEventHandler(Dictionary<string, string> values)") != string::npos);
    CHECK(server_events.find("public delegate void GameOnManagedMutablePositionEventHandler(") != string::npos);
    CHECK(server_events.find("ref int third") != string::npos);
    CHECK(server_events.find("ReadUnaligned<int>(ref __frame[") != string::npos);
    CHECK(server_events.find("third = global::FOnline.Native.UnboxArg<int>(__args[2]);") == string::npos);
    CHECK(server_events.find("third = (int)__args[0];") == string::npos);

    string client_settings {ReadTextFile(script_dir / "ClientSettings.gen.cs")};
    CHECK(client_settings.find("    public static class View\n    {\n") != string::npos);
    CHECK(client_settings.find("public static List<string> SecretSettingTokens") != string::npos);
    CHECK(client_settings.find("global::FOnline.Native.GetSettingStringList(") != string::npos);
    CHECK(client_settings.find("\"Common.SecretSettingTokens\"") != string::npos);
    CHECK(client_settings.find("GlobalDayColorTime") == string::npos);
    CHECK(client_settings.find("GlobalDayColor") == string::npos);
    CHECK(client_settings.find("global::FOnline.Native.GetSettingValue<") != string::npos);
    CHECK(client_settings.find("global::FOnline.Native.SetSettingValue<") == string::npos);
    CHECK(client_settings.find("    public static class Android\n    {\n        public static class GradleDependency\n") != string::npos);
    CHECK(client_settings.find("public static string Sample\n") != string::npos);
    CHECK(client_settings.find("\"Android.GradleDependency.Sample\"") != string::npos);
    CHECK(client_settings.find("public static string @class\n") != string::npos);

    string client_types {ReadTextFile(script_dir / "ClientTypes.gen.cs")};
    CHECK(client_types.find("private static MapSpriteHolder __Factory()") != string::npos);
    CHECK(client_types.find("public static MapSpriteHolder __Factory()") == string::npos);
    CHECK(client_types.find("void __AddRef()") == string::npos);
    CHECK(client_types.find("void __Release()") == string::npos);
    CHECK(client_types.find("public MapSpriteHolder()\n    {\n        var __created = __Factory();\n        _refPtr = __created.RefPtr;\n        _refLifetime = __created._refLifetime;\n    }") != string::npos);
    CHECK(client_types.find("internal MapSpriteHolder(IntPtr refPtr)") != string::npos);
    CHECK(client_types.find("private void __AdoptNativeReference()") != string::npos);
    CHECK(client_types.find("private void __AcquireNativeReference()") != string::npos);
    CHECK(client_types.find("_refLifetime.AdoptReference();") != string::npos);
    CHECK(client_types.find("_refLifetime.AddReference();") != string::npos);
    CHECK(client_types.find("_refLifetime.ReleaseReference();") == string::npos);
    CHECK(client_types.find("_refLifetime.VerifyAlive();") != string::npos);
    CHECK(client_types.find("global::System.GC.KeepAlive(this);") != string::npos);
    CHECK(client_types.find("public partial class MapSpriteHolder : global::System.IDisposable\n") != string::npos);
    CHECK(client_types.find("public void Dispose()\n    {\n        _refLifetime.Dispose();\n    }") != string::npos);
    CHECK(client_types.find("void global::System.IDisposable.Dispose()\n") == string::npos);

    for (string_view native_type : {"VideoPlayback", "TimeEventContext", "MovingContext"}) {
        INFO(native_type);
        CHECK(client_types.find(strex("public {}()", native_type)) == string::npos);
        CHECK(client_types.find(strex("internal {}(IntPtr refPtr)", native_type)) != string::npos);

        size_t type_begin {client_types.find(strex("public partial class {} : global::System.IDisposable\n", native_type))};
        REQUIRE(type_begin != string::npos);
        string type_text {client_types.substr(type_begin, client_types.find("public partial class ", type_begin + 1) - type_begin)};
        CHECK(type_text.find("public void Dispose()\n") != string::npos);
        CHECK(type_text.find("public void Dispose()\n") == type_text.rfind("public void Dispose()\n"));
    }

    CHECK(client_types.find("global::FOnline.Native.CallMethodBoxed(") != string::npos);
    CHECK(client_types.find("\"__Factory\"") == string::npos);

    string server_types {ReadTextFile(script_dir / "ServerTypes.gen.cs")};
    CHECK(server_types.find("public delegate global::System.Threading.Tasks.Task Callback_voidAsync();") != string::npos);
    CHECK(server_types.find("internal static class CallbackAdapters") != string::npos);
    CHECK(server_types.find("internal static void Adapt_Callback_void(global::System.Delegate handler, ref byte frame, int frameSize)") != string::npos);
    CHECK(server_types.find("internal static void Adapt_Callback_void_Critter(global::System.Delegate handler, ref byte frame, int frameSize)") != string::npos);
    CHECK(server_types.find("if (handler is Callback_void_Critter typed) {") != string::npos);
    CHECK(server_types.find("if (handler is Callback_void_CritterAsync typedAsync) {") != string::npos);
    CHECK(server_types.find("if (handler is global::System.Action<Critter> action) {") != string::npos);
    CHECK(server_types.find("if (handler is global::System.Func<Critter, global::System.Threading.Tasks.Task> asyncFunc) {") != string::npos);
    CHECK(server_types.find("global::FOnline.Native.WrapEntityNotNull<Critter>(global::FOnline.Native.ReadHandleSlot(ref global::System.Runtime.CompilerServices.Unsafe.Add(ref frame, 0)))") != string::npos);
    CHECK(server_types.find("global::FOnline.Native.InvokeCallback(handler, __args);") != string::npos);

    // An inbound remote call gets an adapter over the calling Player plus its wire arguments, once per signature and
    // without the delegate-type branches it has no type for; a string argument keeps the call on the boxed path
    string_view rpc_adapter {"internal static void Adapt_Callback_void_Player_int32_mpos(global::System.Delegate handler, ref byte frame, int frameSize)"};
    size_t rpc_adapter_pos {server_types.find(rpc_adapter)};
    CHECK(rpc_adapter_pos != string::npos);
    CHECK(server_types.find(rpc_adapter, rpc_adapter_pos + 1) == string::npos);
    CHECK(server_types.find("if (handler is global::System.Action<Player, int, mpos> action) {") != string::npos);
    CHECK(server_types.find("if (handler is Callback_void_Player_int32_mpos typed) {") == string::npos);
    CHECK(server_types.find("Adapt_Callback_void_Player_string") == string::npos);
    CHECK(server_types.find("public delegate global::System.Threading.Tasks.Task Callback_bool") == string::npos);
    CHECK(server_types.find("public partial struct hstring") != string::npos);
    CHECK(server_types.find("public System.IntPtr Value;") != string::npos);
    CHECK(server_types.find("LayoutKind.Sequential, Size = 8") != string::npos);
    CHECK(server_types.find("public static hstring FromString(string value)") != string::npos);
    CHECK(server_types.find("public ulong Value;") == string::npos);
    CHECK(server_types.find("[global::System.Runtime.InteropServices.StructLayout(global::System.Runtime.InteropServices.LayoutKind.Sequential)]\npublic partial struct mpos") != string::npos);
    CHECK(server_types.find("[global::System.Runtime.InteropServices.StructLayout(global::System.Runtime.InteropServices.LayoutKind.Sequential)]\npublic partial struct ucolor") != string::npos);
    CHECK(server_types.find("[global::System.Runtime.InteropServices.StructLayout(global::System.Runtime.InteropServices.LayoutKind.Sequential)]\npublic partial struct ipos") != string::npos);

    // A value type converts to and from `any` field by field, nested value types flattened, as GenericType_AnyConv does
    CHECK(server_types.find("public static implicit operator global::FOnline.any(mpos value)\n    {\n        return global::FOnline.any.FromFields(new string[]\n        {\n            global::FOnline.any.FieldText(value.x),\n            global::FOnline.any.FieldText(value.y),\n        });\n    }") != string::npos);
    string_view coord_field_reader {sizeof(mcoord_t) == sizeof(int32_t) ? "FieldInt32" : "FieldInt16"};
    CHECK(server_types.find(strex("public static explicit operator mpos(global::FOnline.any value)\n    {{\n        string[] fields = value.SplitFields(2, \"mpos\");\n        mpos result = default;\n        result.x = global::FOnline.any.{}(fields[0]);\n        result.y = global::FOnline.any.{}(fields[1]);\n        return result;\n    }}", coord_field_reader, coord_field_reader).str()) != string::npos);
    CHECK(server_types.find("global::FOnline.any.FieldText(value.Collection.Name),") != string::npos);
    CHECK(server_types.find("result.Collection.Name = global::FOnline.any.FieldHash(fields[0]);") != string::npos);

    // Map coordinate constructors take int at either coordinate width and narrow 16-bit fields under checked arithmetic
    if constexpr (sizeof(mcoord_t) == sizeof(int32_t)) {
        CHECK(server_types.find("public mpos(int x, int y)\n    {\n        this.x = x;\n        this.y = y;\n    }") != string::npos);
    }
    else {
        CHECK(server_types.find("public mpos(int x, int y)\n    {\n        this.x = (short)x;\n        this.y = (short)y;\n    }") != string::npos);
    }

    CHECK(server_types.find("public msize(int width, int height)") != string::npos);

    for (string_view target : {"Server", "Client", "Mapper"}) {
        string types {ReadTextFile(script_dir / fs::make_path(strex("{}Types.gen.cs", target).str()))};
        CHECK(types.find("public partial struct hdir") != string::npos);
        CHECK(types.find("public sbyte value;") != string::npos);
        CHECK(types.find("public hdir(") == string::npos);
        CHECK(types.find("public partial struct mdir") != string::npos);
        CHECK(types.find("public short angle;") != string::npos);
        CHECK(types.find("public mdir(") == string::npos);
    }

    CHECK(server_types.find("public partial class ManagedRoute") != string::npos);
    CHECK(server_types.find("public ManagedRoute()\n    {\n    }") != string::npos);
    CHECK(server_types.find("public int Step") != string::npos);
    CHECK(server_types.find("set;") != string::npos);
    CHECK(server_types.find("public List<int> Values") != string::npos);
    CHECK(server_types.find("public bool Checkpoint") != string::npos);
    CHECK(server_types.find("public int CheckpointIndex") != string::npos);
    CHECK(server_types.find("public string CheckpointLabel") != string::npos);
    CHECK(server_types.find("private IntPtr _refPtr;") != string::npos);
    CHECK(server_types.find("public ushort GetSpeed()") != string::npos);
    CHECK(server_types.find("global::FOnline.Native.CallMethodIndexed(") != string::npos);
    CHECK(server_types.find("ReadUnaligned<ushort>(") != string::npos);
    CHECK(server_types.find("\"GetSpeed\"") == string::npos);
    CHECK(server_types.find("Native.CallMethod(\n") == string::npos);
    CHECK(server_entities.find("public partial class Entity : System.IEquatable<Entity>") != string::npos);
    CHECK(server_entities.find("private readonly bool[]? _backendAlive;") == string::npos);
    CHECK(server_entities.find("private readonly IntPtr _backend;") == string::npos);
    CHECK(server_entities.find("Entity wrapper belongs to a different managed backend") == string::npos);
    CHECK(server_entities.find("        _trackerId = global::FOnline.EntityWrapperTracker.Register(this, entityPtr);\n") != string::npos);
    CHECK(server_entities.find("        global::FOnline.EntityWrapperTracker.Unregister(_entityPtrValue, _trackerId);\n") != string::npos);
    CHECK(server_entities.find("return !object.ReferenceEquals(other, null) && _entityPtrValue == other._entityPtrValue;") != string::npos);
    CHECK(server_entities.find("public static bool operator ==(Entity? left, Entity? right)") != string::npos);
    CHECK(server_entities.find("return _entityPtrValue.GetHashCode();") != string::npos);
    CHECK(server_entities.find("ident result = new ident(global::FOnline.Native.GetEntityId(_boundEntityPtr));\n            global::System.GC.KeepAlive(this);\n            return result;") != string::npos);

    std::error_code ec {};
    (void)std::filesystem::remove(script_dir / "UnitProject.gen.csproj", ec);
    ec.clear();
    (void)std::filesystem::remove(script_dir / "ServerEnums.gen.cs", ec);
    ec.clear();
    (void)std::filesystem::remove(script_dir / "UnitProject.gen.sln", ec);
    WriteTextFile(script_dir / "NoWorkObsolete.gen.cs", MakeManagedGeneratedCs("namespace Demo { public static class NoWorkObsoleteGeneratedCode {} }\n"));

    unordered_set<string> checked_output_paths {};
    ManagedScriptBaker no_work_baker {MakeDryRunContext(rig, [&](string_view path, uint64_t) {
        checked_output_paths.emplace(path);
        return false;
    })};
    REQUIRE_NOTHROW(no_work_baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    CHECK(rig.Outputs.empty());
    CHECK(checked_output_paths.contains("Assemblies/Assemblies-server/FOnline.ManagedHost.dll"));
    CHECK(checked_output_paths.contains("Assemblies/Assemblies-client/FOnline.ManagedHost.dll"));
    CHECK(checked_output_paths.contains("Assemblies/Assemblies-mapper/FOnline.ManagedHost.dll"));
    CHECK(std::filesystem::exists(script_dir / "UnitProject.gen.csproj"));
    CHECK(std::filesystem::exists(script_dir / "ServerEnums.gen.cs"));
    CHECK(std::filesystem::exists(script_dir / "UnitProject.gen.sln"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "NoWorkObsolete.gen.cs"));
#endif
}

TEST_CASE("ManagedScriptBaker project output preserves absolute and relocatable bake roots")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    bool absolute_output {GENERATE(false, true)};
    CAPTURE(absolute_output);

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    std::filesystem::path bake_output {absolute_output ? temp_dir.Path() / fs::make_path("External Bake & Данные") : std::filesystem::path {fs::make_path("Relocated Bake & Данные")}};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {fs::path_to_string(core_scripts_dir), fs::path_to_string(script_dir)});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, fs::path_to_string(script_dir));
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitProject");
    OverrideSetting(rig.Settings.Baking.BakeOutput, fs::path_to_string(bake_output));
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    string project {ReadTextFile(script_dir / "UnitProject.gen.csproj")};
    string expected_root {absolute_output ? strex("{}/External Bake &amp; Данные", fs::path_to_string(temp_dir.Path())).str() : "$(FOnlineBakeRoot)/Relocated Bake &amp; Данные"};

    for (string_view target : array<string_view, 3> {"Server", "Client", "Mapper"}) {
        string expected_output {strex("<OutputPath>{}/TestPack/Assemblies/{}Assemblies/</OutputPath>", expected_root, target).str()};
        CHECK(project.find(expected_output) != string::npos);
    }

    CHECK(project.find("<FOnlineBakeRoot Condition=\" '$(FOnlineBakeRoot)' == '' \">$(MSBuildThisFileDirectory)..</FOnlineBakeRoot>") != string::npos);
    CHECK((project.find("<OutputPath>$(FOnlineBakeRoot)/") == string::npos) == absolute_output);
#endif
}

TEST_CASE("ManagedScriptBaker gives an extra input to the targets its entry names")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    WriteTextFile(temp_dir.Path() / "Extra" / "ServerExtra.cs", "namespace Demo { public static class ServerExtra {} }\n");
    WriteTextFile(temp_dir.Path() / "Extra" / "EveryExtra.cs", "namespace Demo { public static class EveryExtra {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitExtraInputs");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    SECTION("OneTargetOrEveryTarget")
    {
        OverrideSetting(rig.Settings.ManagedScript.ExtraSources, vector<string> {"Server,Extra/ServerExtra.cs", " * , Extra/EveryExtra.cs "});
        OverrideSetting(rig.Settings.ManagedScript.ExtraReferences, vector<string> {"Client,System.Xml", "*,System.Core"});
        ManagedScriptBaker baker {MakeDryRunContext(rig)};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        string project {ReadTextFile(script_dir / "UnitExtraInputs.gen.csproj")};

        for (string_view target : {"Server", "Client", "Mapper"}) {
            CAPTURE(target);
            string group_start {strex("<ItemGroup Condition=\" &apos;$(Configuration)&apos; == &apos;{}&apos; \">", target).str()};
            string items {};

            for (size_t pos {project.find(group_start)}; pos != string::npos; pos = project.find(group_start, pos + 1)) {
                items += project.substr(pos, project.find("</ItemGroup>", pos) - pos);
            }

            CHECK((items.find("Extra/ServerExtra.cs") != string::npos) == (target == "Server"));
            CHECK((items.find("\"System.Xml\"") != string::npos) == (target == "Client"));
            CHECK(items.find("Extra/EveryExtra.cs") != string::npos);
            CHECK(items.find("\"System.Core\"") != string::npos);
        }
    }

    // An entry the baker does not understand would otherwise leave its input out of the assembly without a message
    SECTION("MalformedEntryStopsTheBake")
    {
        string_view entry {GENERATE("Extra/ServerExtra.cs", "FOnline,Server,Extra/ServerExtra.cs", "server,Extra/ServerExtra.cs", "All,Extra/ServerExtra.cs", ",Extra/ServerExtra.cs", "Server,", "Server,Extra/ServerExtra.cs,")};
        bool as_reference {GENERATE(false, true)};
        CAPTURE(entry, as_reference);

        if (as_reference) {
            OverrideSetting(rig.Settings.ManagedScript.ExtraReferences, vector<string> {string(entry)});
        }
        else {
            OverrideSetting(rig.Settings.ManagedScript.ExtraSources, vector<string> {string(entry)});
        }

        ManagedScriptBaker baker {MakeDryRunContext(rig)};
        string_view expected_form {as_reference ? "ManagedScript.ExtraReferences entry must be 'target,reference' with the target Server, Client, Mapper or *" : "ManagedScript.ExtraSources entry must be 'target,path' with the target Server, Client, Mapper or *"};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring(std::string {expected_form}) && Catch::Matchers::ContainsSubstring(std::string {entry}));
        CHECK_FALSE(std::filesystem::exists(script_dir / "UnitExtraInputs.gen.csproj"));
    }
}

TEST_CASE("ManagedScriptBaker rejects flattened dynamic RefType property collisions")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitCollision");
    rig.AddBakedFile("Metadata.fometa-server",
        MakeMetadataBlob({
            {"RefType", {{"CollisionRoute", "Checkpoint", "bool", "1", "Component", "Checkpoint.Index", "int32", "0", "CheckpointIndex", "string", "0"}}},
        }));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed dynamic RefType property name collision"));
#endif
}

TEST_CASE("ManagedScriptBaker rejects invalid nested setting names")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    string setting_name {GENERATE(string {}, string {"Ungrouped"}, string {"Android..Name"}, string {".Android.Name"}, string {"Android.Name."}, string {"Android.Group"}, string {"Game.Game.Value"}, string {"Android.Android"}, string {"Settings.Name"}, string {"Example._1.1.Flag"})};
    CAPTURE(setting_name);
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{setting_name, "string"}, {"Android.Group.Name", "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed setting"));
}

TEST_CASE("ManagedScriptBaker rejects escaped nested namespace collisions")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    string second_setting {GENERATE(string {"Example._1.Other"})};
    CAPTURE(second_setting);
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Example.1.Flag", "string"}, {second_setting, "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed setting"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ServerSettings.gen.cs"));
}

TEST_CASE("ManagedScriptBaker rejects escaped nested namespace and property collisions")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    string second_setting {GENERATE(string {"Example._1"})};
    CAPTURE(second_setting);
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Example.1.Flag", "string"}, {second_setting, "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed setting"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ServerSettings.gen.cs"));
}

TEST_CASE("ManagedScriptBaker rejects escaped root namespace collisions")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    string second_setting {GENERATE(string {"_1.Group.Other"})};
    CAPTURE(second_setting);
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"1.Group.Flag", "string"}, {second_setting, "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed setting"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ServerSettings.gen.cs"));
}

TEST_CASE("ManagedScriptBaker rejects escaped setting property collisions")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    string second_setting {GENERATE(string {"Example._1"})};
    CAPTURE(second_setting);
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Example.1", "string"}, {second_setting, "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed setting"));
    CHECK_FALSE(std::filesystem::exists(script_dir / "ServerSettings.gen.cs"));
}

TEST_CASE("ManagedScriptBaker preserves duplicate canonical settings from metadata and exports")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitSettings");
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"Setting", {{"Common.GameName", "string"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string settings {ReadTextFile(script_dir / "ServerSettings.gen.cs")};
    size_t property {settings.find("public static string GameName\n")};
    REQUIRE(property != string::npos);
    CHECK(settings.find("public static string GameName\n", property + 1) == string::npos);
    CHECK(settings.find("\"Common.GameName\"") != string::npos);
}

TEST_CASE("ManagedScriptBaker emits the remote caller surface with the server critter observer audience")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitRemoteCalls");
    rig.AddBakedFile("Metadata.fometa-server", MakeMetadataBlob({{"RemoteCall", {{"ManagedObserverProbe", "UnitManaged.cs", "Out", "int32", "", "power", "0"}}}}));
    rig.AddBakedFile("Metadata.fometa-client", MakeMetadataBlob({{"RemoteCall", {{"ManagedServerProbe", "UnitManaged.cs", "Out", "int32", "", "step", "0"}}}}));
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    // Every generated call forwards the caller's audience, so one struct serves the own player and the observers
    string server_entities {ReadTextFile(script_dir / "ServerEntities.gen.cs")};
    CHECK(server_entities.find("public readonly struct RemoteCaller\n") != string::npos);
    CHECK(server_entities.find("private readonly bool _toObservers;") != string::npos);
    CHECK(server_entities.find("public RemoteCaller(Entity caller, bool toObservers = false)") != string::npos);
    CHECK(server_entities.find("public void ManagedObserverProbe(int power)") != string::npos);
    CHECK(server_entities.find("global::FOnline.Native.SendRemoteCall(_caller, \"ManagedObserverProbe\", new object?[] { power }, _toObservers);") != string::npos);
    CHECK(server_entities.find("public RemoteCaller ClientCall => new RemoteCaller(this);") != string::npos);
    CHECK(server_entities.find("public RemoteCaller PlayerClientCall => new RemoteCaller(this);") != string::npos);
    CHECK(server_entities.find("public RemoteCaller ObserversClientCall => new RemoteCaller(this, true);") != string::npos);

    // A client caller only reaches its server peer, so the observer audience is server-only
    string client_entities {ReadTextFile(script_dir / "ClientEntities.gen.cs")};
    CHECK(client_entities.find("global::FOnline.Native.SendRemoteCall(_caller, \"ManagedServerProbe\", new object?[] { step }, _toObservers);") != string::npos);
    CHECK(client_entities.find("public RemoteCaller ServerCall => new RemoteCaller(this);") != string::npos);
    CHECK(client_entities.find("ObserversClientCall") == string::npos);
    CHECK(client_entities.find("PlayerClientCall") == string::npos);
}

TEST_CASE("ManagedScriptBaker calls the getter of a virtual property directly outside the server")
{
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path core_dir {temp_dir.Path() / "CoreScripts"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts"};
    WriteTextFile(core_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(temp_dir.Path() / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitDirectGetters");
    vector<uint8_t> properties {MakeMetadataBlob({{"Property",
        {
            {"Critter", "Common", "int32", "ProbeScore", "Virtual"},
            {"Critter", "Common", "int32", "ProbeStored", "Mutable", "NoSync"},
            {"Critter", "Common", "int32[]", "ProbeSteps", "Virtual", "Mutable"},
            {"Critter", "Common", "bool", "ProbeGroup", "Component"},
            {"Critter", "Common", "bool", "ProbeGroup.Ready", "Virtual"},
        }}})};
    rig.AddBakedFile("Metadata.fometa-server", properties);
    rig.AddBakedFile("Metadata.fometa-client", properties);
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());
    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), "Metadata.fometa-server"));
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    string client_entities {ReadTextFile(script_dir / "ClientEntities.gen.cs")};
    CHECK(client_entities.find("internal static global::System.Func<Critter, int>? DirectGetter_ProbeScore;") != string::npos);
    CHECK(client_entities.find("return Critter.DirectGetter_ProbeScore(this);") != string::npos);
    CHECK(client_entities.find("return Critter.DirectGetter_ProbeGroup_Ready(global::FOnline.Native.WrapEntityNotNull<Critter>(_entityPtr));") != string::npos);
    CHECK(client_entities.find("case CritterProperty.ProbeGroup_Ready:\n            Critter.DirectGetter_ProbeGroup_Ready = getter as global::System.Func<Critter, bool>;") != string::npos);
    CHECK(client_entities.find("DirectGetter_ProbeStored") == string::npos);

    // The native read of a server property takes its lock and checks the cover, so nothing may go around it
    string server_entities {ReadTextFile(script_dir / "ServerEntities.gen.cs")};
    CHECK(server_entities.find("public int ProbeScore") != string::npos);
    CHECK(server_entities.find("DirectGetter_") == string::npos);

    // Both roles need a single snapshot, even for arrays that outgrow the raw reader's buffer
    for (string_view entities : {string_view {server_entities}, string_view {client_entities}}) {
        CHECK(entities.find("public List<int> ProbeSteps\n    {\n        get\n        {\n            List<int> result = (List<int>?)global::FOnline.Native.GetPropertyCollection(_entityPtr, ") != string_view::npos);
        CHECK(entities.find("DirectGetter_ProbeSteps") == string_view::npos);
        CHECK(entities.find("global::FOnline.Native.SetPropertyList<int>(_entityPtr, ") != string_view::npos);
    }
}

TEST_CASE("ManagedScriptBaker rebakes when an editorconfig above the sources changes")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};
    std::filesystem::path editor_config {temp_dir.Path() / ".editorconfig"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");
    WriteTextFile(editor_config, "root = true\n");

    // An .editorconfig above the sources must move the bake stamp. Its write time is set rather than
    // rewritten, because two writes can land inside one filesystem timestamp tick
    auto future_time {std::filesystem::last_write_time(editor_config) + std::chrono::hours(24)};
    std::filesystem::last_write_time(editor_config, future_time);

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitEditorConfig");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    vector<uint64_t> stamps {};
    ManagedScriptBaker baker {MakeDryRunContext(rig, [&stamps](string_view path, uint64_t write_time) {
        ignore_unused(path);
        stamps.emplace_back(write_time);
        return false;
    })};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    REQUIRE(!stamps.empty());
    CHECK(std::ranges::max(stamps) == fs::last_write_time(strex("{}", editor_config.string()).str()));
#endif
}

TEST_CASE("ManagedScriptBaker tracks analyzer and helper inputs for the roles that build them")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    ScopedCurrentPath current_path {temp_dir.Path()};
    auto support {temp_dir.Path() / "ManagedSupport"};
    auto analyzer {support / "Analyzers"};
    auto compiler {support / "Compiler"};
    auto weaver {support / "Weaver"};

    WriteTextFile(support / "CoreScripts" / "Initializator.cs", "namespace FOnline { public static class Initializator {} }\n");
    WriteTextFile(support / "CoreScripts" / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(support / "ManagedHost" / "ManagedLoadContextHost.cs", "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(analyzer / "Rules.csproj", "<Project />\n");
    WriteTextFile(analyzer / "Rule.cs", "class Rule {}\n");
    WriteTextFile(analyzer / "AnalyzerReleases.Shipped.md", "Shipped\n");
    WriteTextFile(analyzer / "AnalyzerReleases.Unshipped.md", "Unshipped\n");
    WriteTextFile(compiler / "Compiler.csproj", "<Project />\n");
    WriteTextFile(compiler / "Compiler.cs", "class Compiler {}\n");
    WriteTextFile(weaver / "Weaver.csproj", "<Project />\n");
    WriteTextFile(weaver / "Weave.cs", "class Weave {}\n");

    auto input_time {std::filesystem::last_write_time(analyzer / "Rule.cs")};

    for (const auto& subdir : {"obj", "bin", "Tests"}) {
        auto ignored {analyzer / subdir / "Generated.cs"};
        WriteTextFile(ignored, "class Generated {}\n");
        std::filesystem::last_write_time(ignored, input_time + std::chrono::hours(240));
    }

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {"ManagedSupport/CoreScripts"});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, "Generated");
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitProjectInputs");
    OverrideSetting(rig.Settings.ManagedScript.Analyzers, vector<string> {"ManagedSupport/Analyzers/Rules.csproj"});
    OverrideSetting(rig.Settings.ManagedScript.DisableAnalyzers, GENERATE(false, true));
    OverrideSetting(rig.Settings.ManagedScript.ExtraReferences, vector<string> {"Server,ManagedSupport/Compiler/Compiler.csproj"});
    OverrideSetting(rig.Settings.ManagedScript.PatchPointWeaver, "ManagedSupport/Weaver/Weaver.csproj");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    map<string, uint64_t> stamps {};
    ManagedScriptBaker baker {MakeDryRunContext(rig, [&stamps](string_view path, uint64_t write_time) {
        stamps.emplace(string {path}, write_time);
        return false;
    })};

    auto advance_input {[&](const std::filesystem::path& path) {
        input_time += std::chrono::hours(24);
        std::filesystem::last_write_time(path, input_time);
        stamps.clear();
        baker.BakeFiles(rig.GetAllSourceFiles(), "");
        return fs::last_write_time(fs::path_to_string(path));
    }};

    for (const auto& name : {"Rule.cs", "AnalyzerReleases.Shipped.md", "AnalyzerReleases.Unshipped.md"}) {
        uint64_t analyzer_time {advance_input(analyzer / name)};
        REQUIRE(stamps.size() == 6);

        for (const auto& [path, stamp] : stamps) {
            CAPTURE(name, path);
            CHECK(stamp == analyzer_time);
        }
    }

    uint64_t compiler_time {advance_input(compiler / "Compiler.cs")};
    CHECK(stamps.at("Assemblies/Assemblies-server/TestPack.Server.dll") == compiler_time);
    CHECK(stamps.at("Assemblies/Assemblies-client/TestPack.Client.dll") < compiler_time);
    CHECK(stamps.at("Assemblies/Assemblies-mapper/TestPack.Mapper.dll") < compiler_time);

    uint64_t weaver_time {advance_input(weaver / "Weave.cs")};
    CHECK(stamps.at("Assemblies/Assemblies-server/TestPack.Server.dll") == weaver_time);
    CHECK(stamps.at("Assemblies/Assemblies-client/TestPack.Client.dll") == weaver_time);
    CHECK(stamps.at("Assemblies/Assemblies-mapper/TestPack.Mapper.dll") < weaver_time);
#endif
}

TEST_CASE("ManagedScriptBaker stamp includes generated API files so a generator-only change rebakes")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static partial class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitAbiStamp");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    vector<pair<string, uint64_t>> first_checks {};
    ManagedScriptBaker baker {MakeDryRunContext(rig, [&first_checks](string_view path, uint64_t write_time) {
        first_checks.emplace_back(string {path}, write_time);
        return false;
    })};
    REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

    auto abi_path {script_dir / "ServerAbi.gen.cs"};
    REQUIRE(std::filesystem::exists(abi_path));
    REQUIRE(!first_checks.empty());

    uint64_t first_stamp {0};

    for (const auto& [path, write_time] : first_checks) {
        first_stamp = std::max(first_stamp, write_time);
    }

    CHECK(first_stamp >= fs::last_write_time(strex("{}", abi_path.string()).str()));

    auto future_time {std::filesystem::last_write_time(abi_path) + std::chrono::hours(24)};
    std::filesystem::last_write_time(abi_path, future_time);
    uint64_t generated_stamp {fs::last_write_time(strex("{}", abi_path.string()).str())};

    vector<pair<string, uint64_t>> second_checks {};
    ManagedScriptBaker rebaker {MakeDryRunContext(rig, [&second_checks](string_view path, uint64_t write_time) {
        second_checks.emplace_back(string {path}, write_time);
        return false;
    })};
    REQUIRE_NOTHROW(rebaker.BakeFiles(rig.GetAllSourceFiles(), ""));
    REQUIRE(!second_checks.empty());

    uint64_t second_stamp {0};
    bool saw_entry_assembly {false};

    for (const auto& [path, write_time] : second_checks) {
        second_stamp = std::max(second_stamp, write_time);

        if (path.find("TestPack.Server.dll") != string::npos) {
            saw_entry_assembly = true;
            CHECK(write_time >= generated_stamp);
        }
    }

    CHECK(saw_entry_assembly);
    CHECK(second_stamp >= generated_stamp);
    CHECK(second_stamp > first_stamp);
#endif
}

TEST_CASE("ManagedScriptBaker rejects an analyzer package without an exact version")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitPackages");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    // A wildcard version, a range and a missing one each make the reported rule set depend on the day the
    // build ran, so the baker refuses them instead of emitting a project whose analysis silently drifts
    string_view rejected_entry {GENERATE("Unit.Analyzer,1.2.*", "Unit.Analyzer,[1.2.3,2.0.0)", "Unit.Analyzer,", "Unit.Analyzer", ",1.2.3")};
    OverrideSetting(rig.Settings.ManagedScript.AnalyzerPackages, vector<string> {string(rejected_entry)});

    ManagedScriptBaker baker {MakeDryRunContext(rig)};
    REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Analyzer package"));
#endif
}

TEST_CASE("ManagedScriptBaker switches script analysis off only on request")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitDisableAnalyzers");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    // The default leaves the SDK behavior alone: the project states nothing about analyzers being skipped
    ManagedScriptBaker analyzed_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(analyzed_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string analyzed_project {ReadTextFile(script_dir / "UnitDisableAnalyzers.gen.csproj")};
    CHECK(analyzed_project.find("<RunAnalyzers>") == string::npos);

    // The switch lands in the script project, so a flip in either direction regenerates it and recompiles the scripts
    OverrideSetting(rig.Settings.ManagedScript.DisableAnalyzers, true);
    ManagedScriptBaker skipping_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(skipping_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string skipping_project {ReadTextFile(script_dir / "UnitDisableAnalyzers.gen.csproj")};
    CHECK(skipping_project.find("<RunAnalyzers>false</RunAnalyzers>") != string::npos);

    // The host compiles engine-owned source and is never analyzed, so it carries no such property either way
    string managed_host_project {ReadTextFile(script_dir / "FOnline.ManagedHost.gen.csproj")};
    CHECK(managed_host_project.find("<RunAnalyzers>") == string::npos);
#endif
}

TEST_CASE("ManagedScriptBaker moves long string literals to the data section only on request")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitStringLength");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    ManagedScriptBaker default_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(default_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string default_project {ReadTextFile(script_dir / "UnitStringLength.gen.csproj")};
    CHECK(default_project.find("<Features>") == string::npos);

    OverrideSetting(rig.Settings.ManagedScript.DataSectionStringLength, 100);
    ManagedScriptBaker moving_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(moving_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string moving_project {ReadTextFile(script_dir / "UnitStringLength.gen.csproj")};
    CHECK(moving_project.find("<Features>$(Features);experimental-data-section-string-literals=100</Features>") != string::npos);

    string managed_host_project {ReadTextFile(script_dir / "FOnline.ManagedHost.gen.csproj")};
    CHECK(managed_host_project.find("<Features>") == string::npos);

    // A negative length has no meaning, and the compiler would silently ignore the feature
    OverrideSetting(rig.Settings.ManagedScript.DataSectionStringLength, -1);
    ManagedScriptBaker invalid_baker {MakeDryRunContext(rig)};
    CHECK_THROWS_AS(invalid_baker.BakeFiles(rig.GetAllSourceFiles(), ""), ManagedScriptBakerException);
#endif
}

TEST_CASE("ManagedScriptBaker strips debug symbols from the client assembly only on request")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitClientSymbols");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    // Whatever the symbols choice, the client carries no repository links, embedded sources or source revision
    auto check_client_provenance {[](const string& project) {
        size_t client_group_pos {project.find("== 'Client|AnyCPU' \">")};
        size_t mapper_group_pos {project.find("== 'Mapper|AnyCPU' \">")};
        REQUIRE(client_group_pos != string::npos);
        REQUIRE(mapper_group_pos != string::npos);
        string client_group {project.substr(client_group_pos, mapper_group_pos - client_group_pos)};
        CHECK(client_group.find("<EnableSourceLink>false</EnableSourceLink>") != string::npos);
        CHECK(client_group.find("<EmbedUntrackedSources>false</EmbedUntrackedSources>") != string::npos);
        CHECK(client_group.find("<IncludeSourceRevisionInInformationalVersion>false</IncludeSourceRevisionInInformationalVersion>") != string::npos);
        CHECK(project.find("<EnableSourceLink>") == client_group_pos + client_group.find("<EnableSourceLink>"));
    }};

    ManagedScriptBaker default_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(default_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string default_project {ReadTextFile(script_dir / "UnitClientSymbols.gen.csproj")};
    CHECK(default_project.find("== 'Client|AnyCPU' \">\n    <DebugType>embedded</DebugType>") != string::npos);
    check_client_provenance(default_project);

    OverrideSetting(rig.Settings.ManagedScript.ClientDebugSymbols, false);
    ManagedScriptBaker stripping_baker {MakeDryRunContext(rig)};
    REQUIRE_NOTHROW(stripping_baker.BakeFiles(rig.GetAllSourceFiles(), ""));
    string stripping_project {ReadTextFile(script_dir / "UnitClientSymbols.gen.csproj")};
    CHECK(stripping_project.find("== 'Client|AnyCPU' \">\n    <DebugType>portable</DebugType>") != string::npos);
    CHECK(stripping_project.find("== 'Server|AnyCPU' \">\n    <DebugType>embedded</DebugType>") != string::npos);
    CHECK(stripping_project.find("== 'Mapper|AnyCPU' \">\n    <DebugType>embedded</DebugType>") != string::npos);
    check_client_provenance(stripping_project);
#endif
}

TEST_CASE("ManagedScriptBaker defines the configured symbols in every script target")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};

    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(script_dir / "Shared.cs", "namespace Demo { public static class Shared {} }\n");

    ScopedCurrentPath current_path {temp_dir.Path()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitDefines");
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    SECTION("SymbolsFollowTheRoleSymbolOfEachTarget")
    {
        OverrideSetting(rig.Settings.ManagedScript.DefineConstants, vector<string> {" DEVTOOLS ", "", "Extra_2", "DEVTOOLS"});
        ManagedScriptBaker baker {MakeDryRunContext(rig)};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        string project {ReadTextFile(script_dir / "UnitDefines.gen.csproj")};
        string_view native_define {FO_NATIVE_SCRIPTING ? ";NATIVE_SCRIPTING" : ""};

        for (string_view role : {"SERVER", "CLIENT", "MAPPER"}) {
            CHECK(project.find(strex("<DefineConstants>TRACE;{}{};DEVTOOLS;Extra_2</DefineConstants>", role, native_define).str()) != string::npos);
        }

        // The host compiles engine-owned source, which no project symbol may change
        string managed_host_project {ReadTextFile(script_dir / "FOnline.ManagedHost.gen.csproj")};
        CHECK(managed_host_project.find("DEVTOOLS") == string::npos);
    }

    // A role symbol defined for every target would compile server code into the client and the other way round
    SECTION("RejectsRoleSymbolsAndNonIdentifiers")
    {
        string_view rejected_symbol {GENERATE("CLIENT", "SERVER", "MAPPER", "TRACE", "DEV;TOOLS", "1DEV", "DEV-TOOLS")};
        OverrideSetting(rig.Settings.ManagedScript.DefineConstants, vector<string> {string(rejected_symbol)});
        ManagedScriptBaker baker {MakeDryRunContext(rig)};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Managed define constant"));
    }
#endif
}

TEST_CASE("ManagedScriptBaker packs helper assemblies")
{
#if FO_MANAGED_SCRIPTING
    using namespace BakerTests;

    ScopedTempDirectory temp_dir {};
    std::filesystem::path managed_source_dir {temp_dir.Path() / "ManagedSupport"};
    std::filesystem::path core_scripts_dir {managed_source_dir / "CoreScripts"};
    std::filesystem::path managed_host_source {managed_source_dir / "ManagedHost" / "ManagedLoadContextHost.cs"};
    std::filesystem::path script_dir {temp_dir.Path() / "Scripts" / "Managed"};
    std::filesystem::path shared_source {script_dir / "Shared.cs"};
    std::filesystem::path fake_msbuild_root {temp_dir.Path() / "Baking" / "TestPack" / "Assemblies"};
    std::filesystem::path fake_msbuild {WriteFakeManagedMsBuildScript(temp_dir.Path())};
    std::filesystem::path managed_runtime_dir {temp_dir.Path() / "ManagedRuntime"};

    WriteTextFile(core_scripts_dir / "Attributes.cs", "namespace FOnline { public sealed class ModuleInitAttribute : System.Attribute { public ModuleInitAttribute(int priority = 0) {} } }\n");
    WriteTextFile(core_scripts_dir / "Initializator.cs", "namespace FOnline { public static class Initializator { static void Initialize() {} } }\n");
    WriteTextFile(core_scripts_dir / "Native.cs", "namespace FOnline { internal static class Native {} }\n");
    WriteTextFile(managed_host_source, "namespace FOnline.ManagedHost { public static class ManagedLoadContextHost {} }\n");
    WriteTextFile(shared_source, "namespace Demo { public static class Shared {} }\n");

    // Each target reaches System.Runtime, only the client reaches System.Linq, and nothing reaches System.Xml
    std::filesystem::path fixtures_dir {temp_dir.Path() / "MsBuildFixtures"};
    map<string, vector<uint8_t>> fixture_images {
        {"ServerAssemblies/TestPack.Server.dll", MakeManagedAssemblyImage("TestPack.Server", {"System.Runtime", "SharedDependency"})},
        {"ClientAssemblies/TestPack.Client.dll", MakeManagedAssemblyImage("TestPack.Client", {"System.Runtime", "System.Linq", "SharedDependency"})},
        {"MapperAssemblies/TestPack.Mapper.dll", MakeManagedAssemblyImage("TestPack.Mapper", {"System.Runtime"})},
    };

    for (string_view target : {"Server", "Client", "Mapper"}) {
        fixture_images.emplace(strex("{}Assemblies/SharedDependency.dll", target).str(), MakeManagedAssemblyImage("SharedDependency", {"System.Private.CoreLib"}));
        fixture_images.emplace(strex("{}Assemblies/FOnline.ManagedHost.dll", target).str(), MakeManagedAssemblyImage("FOnline.ManagedHost", {"System.Runtime"}));
    }

    for (const auto& [fixture_path, fixture_image] : fixture_images) {
        WriteBinaryFile(fixtures_dir / fs::make_path(fixture_path), fixture_image);
    }

    std::filesystem::path class_library_dir {managed_runtime_dir / "lib" / "netcoreapp"};
    map<string, string> manifest_lines {};

    for (string_view assembly_name : {"System.Linq", "System.Private.CoreLib", "System.Runtime", "System.Xml"}) {
        vector<string> references {assembly_name == "System.Private.CoreLib" ? vector<string> {} : vector<string> {"System.Private.CoreLib"}};

        if (assembly_name == "System.Linq") {
            references.emplace_back("System.Runtime");
        }

        WriteBinaryFile(class_library_dir / fs::make_path(strex("{}.dll", assembly_name)), MakeManagedAssemblyImage(assembly_name, references));
        manifest_lines.emplace(assembly_name, strex("{}  lib/netcoreapp/{}.dll\n", string(64, numeric_cast<char>('a' + manifest_lines.size())), assembly_name).str());
    }

    string runtime_manifest {};

    for (const string& manifest_line : manifest_lines | std::views::values) {
        runtime_manifest += manifest_line;
    }

    WriteTextFile(class_library_dir / "coreclr.dll", "native-coreclr\n");
    WriteTextFile(managed_runtime_dir / "runtime.manifest", runtime_manifest);

    ScopedCurrentPath current_path {temp_dir.Path()};
    // The fake msbuild helper is a spawned child process; env is the legitimate channel to parameterize it
    ScopedEnvVar msbuild_root {"FO_FAKE_MSBUILD_ROOT", fake_msbuild_root.string()};
    ScopedEnvVar msbuild_fixtures {"FO_FAKE_MSBUILD_FIXTURES", fixtures_dir.string()};
    ScopedEnvVar managed_runtime {"FO_MANAGED_RUNTIME", managed_runtime_dir.string()};

    TestRig rig {};
    OverrideSetting(rig.Settings.Baking.BakeOutput, string {"Baking"});
    OverrideSetting(rig.Settings.ManagedScript.Dirs, vector<string> {string(core_scripts_dir.string()), string(script_dir.string())});
    OverrideSetting(rig.Settings.ManagedScript.GeneratedDir, script_dir.string());
    OverrideSetting(rig.Settings.ManagedScript.ExtraSources, vector<string> {strex("*,{}", shared_source.string()).str()});
    OverrideSetting(rig.Settings.ManagedScript.ProjectName, "UnitProject");
    OverrideSetting(rig.Settings.ManagedScript.MsBuild, fake_msbuild.string());
    rig.AddBakedFile("Metadata.fometa-server", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-client", MakeEmptyMetadataBlob());
    rig.AddBakedFile("Metadata.fometa-mapper", MakeEmptyMetadataBlob());

    vector<string> log_messages {};
    logging::set_callback("managed-script-baker-compiler-output-test", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) { log_messages.emplace_back(message); });
    auto remove_log_callback {scope_exit([]() noexcept { logging::set_callback("managed-script-baker-compiler-output-test", {}); })};

    auto logged {[&log_messages](string_view text) { return std::ranges::any_of(log_messages, [text](const string& message) { return message.find(text) != string::npos; }); }};

    // The compiler runs without a console of its own, so its output must reach the log or a failed bake explains nothing
    SECTION("CompilerFailureReachesTheLog")
    {
        ScopedEnvVar fail_compile {"FO_FAKE_MSBUILD_FAIL", "1"};
        ManagedScriptBaker failing_baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(failing_baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("compilation failed"));
        CHECK(logged("error CS0000: fake compile failure"));
    }

    SECTION("AssemblyDirectoryIsOneSpelling")
    {
        // One spelling for both readers: a bake-output fallback that matches nothing leaves every annotated
        // script function unverified whenever an incremental bake skips the up-to-date script pack
        for (string_view target : {"Server", "Client", "Mapper"}) {
            INFO(target);
            CHECK(MakeManagedAssemblyResourceDir(target) == strex("Assemblies/Assemblies-{}", strex(target).lower()).str());
        }

        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        for (string_view target : {"Server", "Client", "Mapper"}) {
            INFO(target);
            CHECK(rig.Outputs.contains(strex("{}/{}.dll", MakeManagedAssemblyResourceDir(target), strex("TestPack.{}", target)).str()));
        }
    }

    SECTION("CompiledAssembliesArePacked")
    {
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(logged("fake-msbuild-output"));

        for (string_view target : {"Server", "Client", "Mapper"}) {
            string target_lower {strex(target).lower().str()};

            for (string_view assembly_name : {strex("TestPack.{}", target).str(), string {"SharedDependency"}, string {"FOnline.ManagedHost"}}) {
                INFO(target << " " << assembly_name);
                CHECK(rig.Outputs.at(strex("Assemblies/Assemblies-{}/{}.dll", target_lower, assembly_name).str()) == fixture_images.at(strex("{}Assemblies/{}.dll", target, assembly_name).str()));
            }

            CHECK_FALSE(rig.Outputs.contains(strex("Assemblies/Assemblies-{}/TestPack.{}.pdb", target_lower, target).str()));
            CHECK_FALSE(rig.Outputs.contains(strex("Assemblies/Assemblies-{}/TestPack.{}.deps.json", target_lower, target).str()));
        }

        // The payload is the union of every target's closure, and the manifest lists exactly what shipped
        for (string_view assembly_name : {"System.Linq", "System.Private.CoreLib", "System.Runtime"}) {
            CHECK(rig.GetOutputText(strex("ManagedRuntime/lib/netcoreapp/{}.dll", assembly_name).str()) == ReadTextFile(class_library_dir / fs::make_path(strex("{}.dll", assembly_name).str())));
        }

        CHECK_FALSE(rig.Outputs.contains("ManagedRuntime/lib/netcoreapp/System.Xml.dll"));
        CHECK_FALSE(rig.Outputs.contains("ManagedRuntime/lib/netcoreapp/coreclr.dll"));
        CHECK(rig.GetOutputText("ManagedRuntime/runtime.manifest") == manifest_lines.at("System.Linq") + manifest_lines.at("System.Private.CoreLib") + manifest_lines.at("System.Runtime"));
    }

    // The symbols of a client built without them stay with the server: a directory no client package carries
    SECTION("ClientSymbolsStayOnTheServerSide")
    {
        OverrideSetting(rig.Settings.ManagedScript.ClientDebugSymbols, false);
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        CHECK(strex(rig.GetOutputText("Assemblies/ClientSymbols-server/TestPack.Client.pdb")).trim().str() == "pdb-Client");
        CHECK(rig.Outputs.at("Assemblies/ClientSymbols-server/TestPack.Client.dll") == fixture_images.at("ClientAssemblies/TestPack.Client.dll"));
        CHECK(rig.Outputs.at("Assemblies/ClientSymbols-server/SharedDependency.dll") == fixture_images.at("ClientAssemblies/SharedDependency.dll"));
        CHECK(rig.Outputs.at("Assemblies/Assemblies-client/TestPack.Client.dll") == fixture_images.at("ClientAssemblies/TestPack.Client.dll"));
        CHECK_FALSE(rig.Outputs.contains("Assemblies/ClientSymbols-server/TestPack.Server.pdb"));
        CHECK_FALSE(rig.Outputs.contains("Assemblies/ClientSymbols-server/TestPack.Server.dll"));
        CHECK_FALSE(rig.Outputs.contains("Assemblies/Assemblies-client/TestPack.Client.pdb"));
    }

    SECTION("UpToDateTargetShipsItsBakedAssemblies")
    {
        // The mapper is not rebuilt, so its selection has to come from the assembly its earlier bake left in the pack
        WriteBinaryFile(fake_msbuild_root / "Assemblies-mapper" / "TestPack.Mapper.dll", MakeManagedAssemblyImage("TestPack.Mapper", {"System.Xml"}));
        ManagedScriptBaker baker {rig.MakeContext("TestPack", [](string_view path, uint64_t) { return !path.starts_with("Assemblies/Assemblies-mapper/"); })};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        CHECK_FALSE(rig.Outputs.contains("Assemblies/Assemblies-mapper/TestPack.Mapper.dll"));
        CHECK(rig.Outputs.contains("ManagedRuntime/lib/netcoreapp/System.Xml.dll"));
        CHECK(rig.Outputs.contains("ManagedRuntime/lib/netcoreapp/System.Linq.dll"));
        CHECK(rig.GetOutputText("ManagedRuntime/runtime.manifest").find("System.Xml.dll") != string::npos);
    }

    // The bake deletes every output no baker claimed, so an assembly the build copies beside the entry assembly (a
    // package or project reference) must be claimed as well, both when it is built and when its target is up to date
    SECTION("EveryPackedAssemblyIsClaimed")
    {
        set<string> claimed_paths {};
        ManagedScriptBaker baker {rig.MakeContext("TestPack", [&claimed_paths](string_view path, uint64_t) {
            claimed_paths.emplace(path);
            return true;
        })};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));
        CHECK(rig.Outputs.contains("Assemblies/Assemblies-server/SharedDependency.dll"));

        for (const string& output_path : rig.Outputs | std::views::keys) {
            INFO(output_path);
            CHECK(claimed_paths.contains(output_path));
        }
    }

    SECTION("UpToDateTargetClaimsItsBakedAssemblies")
    {
        WriteBinaryFile(fake_msbuild_root / "Assemblies-mapper" / "TestPack.Mapper.dll", MakeManagedAssemblyImage("TestPack.Mapper", {"System.Runtime", "SharedDependency"}));
        WriteBinaryFile(fake_msbuild_root / "Assemblies-mapper" / "SharedDependency.dll", MakeManagedAssemblyImage("SharedDependency", {"System.Private.CoreLib"}));

        set<string> claimed_paths {};
        ManagedScriptBaker baker {rig.MakeContext("TestPack", [&claimed_paths](string_view path, uint64_t) {
            claimed_paths.emplace(path);
            return !path.starts_with("Assemblies/Assemblies-mapper/");
        })};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        CHECK_FALSE(rig.Outputs.contains("Assemblies/Assemblies-mapper/SharedDependency.dll"));
        CHECK(claimed_paths.contains("Assemblies/Assemblies-mapper/SharedDependency.dll"));
    }

    SECTION("DiscoveryDeclaresOnlyTheSelectedPayload")
    {
        // The on-demand data source learns the pack's files from this pass, so it must name what a bake would ship
        for (const auto& [fixture_path, fixture_image] : fixture_images) {
            constexpr string_view build_dir_suffix {"Assemblies/"};
            size_t separator {fixture_path.find(build_dir_suffix)};
            string baked_dir {strex("Assemblies-{}", strex(fixture_path.substr(0, separator)).lower()).str()};
            WriteBinaryFile(fake_msbuild_root / fs::make_path(baked_dir) / fs::make_path(fixture_path.substr(separator + build_dir_suffix.size())), fixture_image);
        }

        set<string> declared_paths {};
        shared_ptr<BakingContext> context {rig.MakeContext("TestPack", [&declared_paths](string_view path, uint64_t) {
            declared_paths.emplace(path);
            return false;
        })};
        context->SetOutputDiscovery(true);
        ManagedScriptBaker baker {std::move(context)};
        REQUIRE_NOTHROW(baker.BakeFiles(rig.GetAllSourceFiles(), ""));

        CHECK_FALSE(logged("fake-msbuild-output"));
        CHECK(rig.Outputs.empty());
        CHECK(declared_paths.contains("ManagedRuntime/runtime.manifest"));
        CHECK(declared_paths.contains("ManagedRuntime/lib/netcoreapp/System.Linq.dll"));
        CHECK(declared_paths.contains("ManagedRuntime/lib/netcoreapp/System.Runtime.dll"));
        CHECK_FALSE(declared_paths.contains("ManagedRuntime/lib/netcoreapp/System.Xml.dll"));
    }

    SECTION("UnresolvedPackReferenceFailsTheBake")
    {
        WriteBinaryFile(fixtures_dir / "ServerAssemblies" / "TestPack.Server.dll", MakeManagedAssemblyImage("TestPack.Server", {"System.Runtime", "Missing.Library"}));
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Missing.Library") && Catch::Matchers::ContainsSubstring("TestPack.Server"));
    }

    SECTION("AssemblyFileNameMustMatchItsIdentity")
    {
        WriteBinaryFile(fixtures_dir / "ServerAssemblies" / "Alias.dll", MakeManagedAssemblyImage("Real.Name", {}));
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Alias.dll") && Catch::Matchers::ContainsSubstring("Real.Name"));
    }

    SECTION("DuplicateRuntimeManifestAssemblyFailsTheBake")
    {
        WriteTextFile(managed_runtime_dir / "runtime.manifest", runtime_manifest + manifest_lines.at("System.Runtime"));
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Duplicate Managed runtime payload assembly") && Catch::Matchers::ContainsSubstring("System.Runtime"));
    }

    SECTION("InvalidRuntimeManifestDigestFailsTheBake")
    {
        string invalid_manifest {runtime_manifest};
        invalid_manifest.front() = 'g';
        WriteTextFile(managed_runtime_dir / "runtime.manifest", invalid_manifest);
        ManagedScriptBaker baker {rig.MakeContext()};
        REQUIRE_THROWS_WITH(baker.BakeFiles(rig.GetAllSourceFiles(), ""), Catch::Matchers::ContainsSubstring("Invalid Managed runtime payload digest"));
    }
#endif
}

FO_END_NAMESPACE

#endif
