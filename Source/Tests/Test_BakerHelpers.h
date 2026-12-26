// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

#include "AngelScriptBaker.h"
#include "AngelScriptScripting.h"
#include "Baker.h"
#include "DataSerialization.h"
#include "DataSource.h"
#include "FileSystem.h"
#include "MetadataRegistration.h"
#include "ProtoTextBaker.h"
#include "ResourceDefaults.h"
#include "SecureChannel.h"
#include "Settings.h"
#include "SpriteGeometry.h"
#include "SpriteResource.h"

FO_BEGIN_NAMESPACE

namespace BakerTests
{
    // The TrueType fixture the tests ship in place of the engine default font `FontDefaults::Default`; defined with the
    // other font fixtures in Test_FontManager.cpp
    [[nodiscard]] auto MakeDefaultTestFont() -> vector<uint8_t>;

    template<typename T>
    inline auto FixedSettingForOverride(const T& setting) noexcept -> ptr<T>
    {
        return const_cast<T*>(&setting);
    }

    template<typename T, typename U>
    inline void OverrideSetting(T& setting, U&& value)
    {
        using setting_type = std::remove_cvref_t<T>;
        auto mutable_setting {FixedSettingForOverride(setting)};
        *mutable_setting = setting_type {std::forward<U>(value)};
    }

    // Every connection runs the secure channel, in-process ones included, so a test server and its clients share
    // this pair; the secret half protects nothing and must never be reused outside tests
    constexpr string_view TEST_CHANNEL_SECRET_KEY {"8b2f91afe7a12c2391799af9094131fa3874021ae219dca8425ae7fecdc806df"};
    constexpr string_view TEST_CHANNEL_PUBLIC_KEY {"cdd0e74747f2a569b9da28c9750b2d9ec6ffad05dc65329e434b702712a2d15f"};

    inline void ApplyTestChannelKeys(GlobalSettings& settings)
    {
        OverrideSetting(settings.ServerNetwork.ChannelSecretKey, string {TEST_CHANNEL_SECRET_KEY});
        OverrideSetting(settings.ClientNetwork.ChannelServerKeys, vector<string> {string {TEST_CHANNEL_PUBLIC_KEY}});
    }

    // For a ServerConnection a test builds by hand, outside ServerEngine::CreateNotLoggedInPlayer
    inline auto MakeTestChannelIdentity() -> SecureChannelIdentity
    {
        return SecureChannelIdentity {ParseSecureChannelKey(TEST_CHANNEL_SECRET_KEY, "Test")};
    }

    // Isolate persisted client/mapper settings and history from the embedding project's cache
    inline auto GetTestCacheDir() -> string
    {
        class TestCacheDir
        {
        public:
            TestCacheDir() :
                _path {fs::path_to_string(std::filesystem::temp_directory_path() / std::format("fo_unit_test_cache_{}", platform::get_current_process_id_str()))}
            {
            }
            TestCacheDir(const TestCacheDir&) = delete;
            TestCacheDir(TestCacheDir&&) noexcept = delete;
            auto operator=(const TestCacheDir&) = delete;
            auto operator=(TestCacheDir&&) noexcept = delete;
            ~TestCacheDir() { ignore_unused(fs::remove_dir_tree(_path)); }

            [[nodiscard]] auto GetPath() const noexcept -> const string& { return _path; }

        private:
            string _path;
        };

        static TestCacheDir dir {};
        return dir.GetPath();
    }

    inline void ApplySelfContainedClientSettings(GlobalSettings& settings)
    {
        ApplyTestChannelKeys(settings);
        OverrideSetting(settings.Baking.BakeOutput, string {});
        OverrideSetting(settings.Common.CachePath, GetTestCacheDir());
        OverrideSetting(settings.View.ScreenWidth, 320);
        OverrideSetting(settings.View.ScreenHeight, 200);
        OverrideSetting(settings.Audio.DisableAudio, true);
        OverrideSetting(settings.Render.NullRenderer, true);
        OverrideSetting(settings.Render.CritterStubSpriteName, string {});
        OverrideSetting(settings.Render.ItemStubSpriteName, string {});
    }

    // Embedded test scripts use mutable module-level globals as observation hooks, so their namespaces are listed
    // here; the gate-test namespace stays out so the gate still fires
    inline auto GetTestMutableGlobalsAllowedNamespaces() -> vector<string>
    {
        return {
            "ServerEngineTest",
            "CommonMethods",
            "EntityOps",
            "EntityLifecycle",
            "ServerItemsTest",
            "AdvOps",
            "ScriptMethodsTest",
            "MapOpsTest",
            "ScriptBuiltins",
            "LocEntity",
            "ClientEngineTest",
            "ClientServerIntegrationServer",
            "ClientServerIntegrationClient",
            "AttrTest",
            "Footsteps",
            "CritterState",
            "Deterioration",
            "RemoteCallTest",
            "ItemTriggerTest",
            "ItemStaticTest",
            "TestSettings",
            "TestMigration",
            "TestRefTypeProps",
            "TestRefTypeEntityProps",
            "TestNestedRefTypeProps",
            "TestLegacyRefType",
            "TestRefTypeFlags",
            "TestValueTypePropertyOwner",
            "AgentToolsTest",
            "AgentToolsClientTest",
        };
    }

    inline void ApplySelfContainedServerSettings(GlobalSettings& settings)
    {
        ApplyTestChannelKeys(settings);
        OverrideSetting(settings.Baking.BakeOutput, string {});
        OverrideSetting(settings.ServerNetwork.DisableNetworking, true);
        OverrideSetting(settings.DataBase.OpLogEnabled, false);
        OverrideSetting(settings.AngelScript.MutableGlobalsAllowedNamespaces, GetTestMutableGlobalsAllowedNamespaces());
    }

    template<typename T>
    inline auto FormatConfigBakerScalarValue(const T& value) -> string
    {
        return strex("{}", value);
    }

    template<typename T>
    inline auto FormatConfigBakerSettingValue(const vector<T>& value) -> string
    {
        string result {};

        for (T entry : value) {
            if (!result.empty()) {
                result += " ";
            }

            result += FormatConfigBakerScalarValue(entry);
        }

        return result;
    }

    template<typename T>
    inline auto FormatConfigBakerSettingValue(const T& value) -> string
    {
        return FormatConfigBakerScalarValue(value);
    }

    template<typename T>
    inline void AppendConfigBakerSetting(string& config, string_view name, const T& value)
    {
        config += strex("{} = {}\n", name, FormatConfigBakerSettingValue(value));
    }

    // Writes every declared setting, so a root config fixture carries the native reference values instead of
    // inheriting them from defaults
    inline auto MakeCompleteConfigBakerConfig() -> string
    {
        string config {};

#define SETTING(type, group, name, ...) AppendConfigBakerSetting(config, SettingNames::group##_##name, type {__VA_ARGS__})
#define SETTING_GROUP(group, ...)
#define SETTING_GROUP_END(group)
#include "Settings.inc"

        return config;
    }

    inline auto MakeScriptCompilerSettings() -> GlobalSettings
    {
        auto settings {GlobalSettings(false)};
        settings.SetupDefaultSettings();
        OverrideSetting(settings.AngelScript.MutableGlobalsAllowedNamespaces, GetTestMutableGlobalsAllowedNamespaces());
        return settings;
    }

    inline auto MakeNoopCallbackDesc(hstring name) -> ScriptFuncDesc
    {
        return ScriptFuncDesc {
            .Name = name,
            .Call = [](FuncCallData&) {},
            .AttributeChecker = [](string_view) { return false; },
        };
    }

    constexpr string_view TEST_METADATA_VERSION {"testdatalayout00"};

    // Writes the `Metadata.fometa-*` wire format, so a test can declare dynamic metadata without hand-packing
    // bytes
    inline auto MakeMetadataBlob(const vector<pair<string_view, vector<vector<string_view>>>>& sections, string_view metadata_version = TEST_METADATA_VERSION) -> vector<uint8_t>
    {
        // Registration reads the fixed header first, so a test blob has to carry one even when the test only
        // cares about the sections behind it
        vector<uint8_t> metadata {MakeMetadataHeader(metadata_version)};
        data_writer writer {metadata};

        writer.write<uint16_t>(numeric_cast<uint16_t>(sections.size()));

        for (const auto& [section_name, entries] : sections) {
            writer.write<uint16_t>(numeric_cast<uint16_t>(section_name.length()));
            writer.write_string_bytes(section_name);
            writer.write<uint32_t>(numeric_cast<uint32_t>(entries.size()));

            for (const auto& tokens : entries) {
                writer.write<uint32_t>(numeric_cast<uint32_t>(tokens.size()));

                for (string_view token : tokens) {
                    writer.write<uint16_t>(numeric_cast<uint16_t>(token.length()));
                    writer.write_string_bytes(token);
                }
            }
        }

        return metadata;
    }

    inline auto MakeEmptyMetadataBlob() -> vector<uint8_t>
    {
        return MakeMetadataBlob({});
    }

    // A project convention the engine leaves to the rules: `Type Proto [Key2 [Key3]]` with a type of
    // Baking.ProtoTextPacks is an own text of that prototype
    inline void SetTypedProtoTextBinder(BakingContext& ctx)
    {
        map<string, string> type_text_packs {ProtoTextBaker::ParseTextPacks(ctx.GetSettings()->Baking.ProtoTextPacks)};

        ctx.GetTextRules().SetRawTextBinder([type_text_packs = std::move(type_text_packs)](const FotxtEntry& entry, const RawTextSource& source) {
            ignore_unused(source);

            if (!type_text_packs.contains(entry.Key1)) {
                return RawTextBinding {.Kind = RawTextKind::PackText};
            }

            return RawTextBinding {.Kind = RawTextKind::ProtoText, .ProtoType = entry.Key1, .ProtoName = entry.Key2, .Key2 = entry.Key3, .Key3 = entry.Key4};
        });
    }

    inline void CleanupMemoryDataSourceFileBuffer(ptr<const uint8_t> p) FO_DEFERRED
    {
        unique_arr_ptr<const uint8_t> owned_buf {p.get()};
        ignore_unused(owned_buf);
    }

    inline auto MakeMemoryDataSourceFileBufferHolder(unique_arr_ptr<uint8_t>&& buf) -> unique_del_ptr<const uint8_t>
    {
        auto released_buf {make_ptr<const uint8_t*>(buf.release())};
        return make_unique_del_ptr(released_buf, CleanupMemoryDataSourceFileBuffer);
    }

    template<typename ProtoType>
    inline auto MakeSingleProtoResourceBlob(EngineMetadata& meta, hstring type_name, string_view proto_name) -> vector<uint8_t>
    {
        vector<uint8_t> props_data {};
        set<hstring> str_hashes {};

        auto registrar {meta.GetPropertyRegistrar(type_name)};
        REQUIRE(static_cast<bool>(registrar));

        ProtoType proto {meta.Hashes.to_hashed_string(proto_name), registrar};
        proto.GetProperties()->StoreAllData(props_data, str_hashes);

        vector<uint8_t> protos_data {};
        data_writer writer {protos_data};

        writer.write<uint32_t>(uint32_t {0});
        ignore_unused(str_hashes);
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint16_t>(numeric_cast<uint16_t>(type_name.as_str().length()));
        writer.write_string_bytes(type_name.as_str());
        writer.write<uint16_t>(numeric_cast<uint16_t>(proto_name.length()));
        writer.write_string_bytes(proto_name);
        writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));

        if (!props_data.empty()) {
            writer.write_bytes({props_data.data(), props_data.size()});
        }

        return protos_data;
    }

    // Several protos of one type in a single pack, with a configure callback invoked before serialization so a
    // caller can vary each proto's defaults
    template<typename ProtoType>
    inline auto MakeMultiProtoResourceBlob(EngineMetadata& meta, hstring type_name, const vector<pair<string, function<void(ProtoType&)>>>& protos) -> vector<uint8_t>
    {
        vector<uint8_t> protos_data {};
        data_writer writer {protos_data};
        set<hstring> all_str_hashes {};

        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(numeric_cast<uint32_t>(protos.size()));
        writer.write<uint16_t>(numeric_cast<uint16_t>(type_name.as_str().length()));
        writer.write_string_bytes(type_name.as_str());

        for (const auto& [proto_name, configure] : protos) {
            ProtoType proto {meta.Hashes.to_hashed_string(proto_name), meta.GetPropertyRegistrar(type_name)};

            if (configure) {
                configure(proto);
            }

            vector<uint8_t> props_data {};
            set<hstring> str_hashes {};
            proto.GetProperties()->StoreAllData(props_data, str_hashes);
            all_str_hashes.insert(str_hashes.begin(), str_hashes.end());

            writer.write<uint16_t>(numeric_cast<uint16_t>(proto_name.length()));
            writer.write_string_bytes(proto_name);
            writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));
            writer.write_bytes(props_data);
        }

        // Hashed strings used by the property values lead the file so a reader can resolve them
        vector<uint8_t> blob {};
        data_writer blob_writer {blob};
        blob_writer.write<uint32_t>(numeric_cast<uint32_t>(all_str_hashes.size()));

        for (hstring str_hash : all_str_hashes) {
            blob_writer.write<uint32_t>(numeric_cast<uint32_t>(str_hash.as_str().length()));
            blob_writer.write_string_bytes(str_hash.as_str());
        }

        blob_writer.write_bytes(protos_data);

        return blob;
    }

    // A baked sprite with several frames in one direction. Some runtime paths cast the loaded sprite to
    // SpriteSheet, which a single-frame sprite never becomes, so they need this instead
    inline auto MakeMultiFrameBakedSprite(uint16_t frame_count, uint16_t width = 2, uint16_t height = 2, uint32_t ticks = 100, ipos16 frame_motion = {}) -> vector<uint8_t>
    {
        vector<uint8_t> sprite_data {};
        data_writer writer {sprite_data};

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
        writer.write<uint8_t>(uint8_t {1}); // Density
        writer.write<uint8_t>(uint8_t {1}); // Directions
        writer.write<uint16_t>(uint16_t {0}); // Effect path length
        writer.write<uint16_t>(frame_count);
        writer.write<uint32_t>(ticks);

        auto pixel_count {numeric_cast<size_t>(width) * height};

        for (uint16_t frame {0}; frame < frame_count; frame++) {
            uint32_t duration {numeric_cast<uint32_t>((numeric_cast<uint64_t>(frame) + 1) * ticks / frame_count - numeric_cast<uint64_t>(frame) * ticks / frame_count)};
            writer.write<uint32_t>(duration);
            writer.write<int32_t>(int32_t {0}); // Offset x
            writer.write<int32_t>(int32_t {0}); // Offset y
            writer.write<int16_t>(frame_motion.x);
            writer.write<int16_t>(frame_motion.y);
            writer.write<uint8_t>(uint8_t {0}); // Not a sprite reference
            writer.write<uint16_t>(width);
            writer.write<uint16_t>(height);

            for (size_t i {0}; i < pixel_count; i++) {
                writer.write<uint8_t>(uint8_t {255});
                writer.write<uint8_t>(uint8_t {255});
                writer.write<uint8_t>(uint8_t {255});
                writer.write<uint8_t>(uint8_t {255});
            }

            // The mesh descriptor belongs to the frame, so it is written per frame rather than once
            writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
        }

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        return sprite_data;
    }

    // A baked sprite with one single-frame direction per size; the first pixel of each direction carries its index
    inline auto MakeMultiDirectionBakedSprite(const vector<isize32>& direction_sizes) -> vector<uint8_t>
    {
        vector<uint8_t> sprite_data {};
        data_writer writer {sprite_data};

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
        writer.write<uint8_t>(uint8_t {1}); // Density
        writer.write<uint8_t>(numeric_cast<uint8_t>(direction_sizes.size()));
        writer.write<uint16_t>(uint16_t {0}); // Effect path length

        for (size_t direction {0}; direction < direction_sizes.size(); direction++) {
            isize32 size {direction_sizes[direction]};
            size_t pixel_count {numeric_cast<size_t>(size.width) * numeric_cast<size_t>(size.height)};

            writer.write<uint16_t>(uint16_t {1}); // Frames count
            writer.write<uint32_t>(uint32_t {100}); // Whole duration
            writer.write<uint32_t>(uint32_t {100}); // Frame duration
            writer.write<int32_t>(int32_t {0}); // Offset x
            writer.write<int32_t>(int32_t {0}); // Offset y
            writer.write<int16_t>(int16_t {0}); // Frame x
            writer.write<int16_t>(int16_t {0}); // Frame y
            writer.write<uint8_t>(uint8_t {0}); // Not a sprite reference
            writer.write<uint16_t>(numeric_cast<uint16_t>(size.width));
            writer.write<uint16_t>(numeric_cast<uint16_t>(size.height));

            for (size_t i {0}; i < pixel_count; i++) {
                writer.write<uint8_t>(numeric_cast<uint8_t>(direction)); // R
                writer.write<uint8_t>(uint8_t {255}); // G
                writer.write<uint8_t>(uint8_t {255}); // B
                writer.write<uint8_t>(uint8_t {255}); // A
            }

            writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
        }

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

        return sprite_data;
    }

    // A fully-opaque white image, so headless font and sprite binding succeed under NullRenderer without shipping
    // real baked art
    inline auto MakeMinimalBakedSprite(uint16_t width = 1, uint16_t height = 1, SpriteMeshKind mesh_kind = SpriteMeshKind::Quad, const SpriteMeshData& mesh = {}, string_view effect = {}) -> vector<uint8_t>
    {
        vector<uint8_t> sprite_data {};
        data_writer writer {sprite_data};

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
        writer.write<uint8_t>(uint8_t {1}); // Density
        writer.write<uint8_t>(uint8_t {1}); // Directions
        writer.write<uint16_t>(numeric_cast<uint16_t>(effect.size())); // Effect path length
        writer.write_string_bytes(effect);
        writer.write<uint16_t>(uint16_t {1}); // Frames count
        writer.write<uint32_t>(uint32_t {100}); // Whole duration
        writer.write<uint32_t>(uint32_t {100}); // Frame duration
        writer.write<int32_t>(int32_t {0}); // Offset x
        writer.write<int32_t>(int32_t {0}); // Offset y
        writer.write<int16_t>(int16_t {0}); // Frame x
        writer.write<int16_t>(int16_t {0}); // Frame y
        writer.write<uint8_t>(uint8_t {0}); // Not a sprite reference
        writer.write<uint16_t>(width);
        writer.write<uint16_t>(height);

        auto pixel_count {numeric_cast<size_t>(width) * height};

        for (size_t i {0}; i < pixel_count; i++) {
            writer.write<uint8_t>(uint8_t {255}); // R
            writer.write<uint8_t>(uint8_t {255}); // G
            writer.write<uint8_t>(uint8_t {255}); // B
            writer.write<uint8_t>(uint8_t {255}); // A
        }

        writer.write<uint8_t>(static_cast<uint8_t>(mesh_kind));

        if (mesh_kind == SpriteMeshKind::Mesh) {
            writer.write<uint16_t>(numeric_cast<uint16_t>(mesh.Vertices.size()));
            writer.write<uint32_t>(numeric_cast<uint32_t>(mesh.Indices.size()));
            writer.write<uint16_t>(numeric_cast<uint16_t>(mesh.SourceSize.width > 0 ? mesh.SourceSize.width : width));
            writer.write<uint16_t>(numeric_cast<uint16_t>(mesh.SourceSize.height > 0 ? mesh.SourceSize.height : height));
            writer.write<int32_t>(mesh.SourceOffset.x);
            writer.write<int32_t>(mesh.SourceOffset.y);

            for (ipos32 vertex : mesh.Vertices) {
                writer.write<uint16_t>(numeric_cast<uint16_t>(vertex.x));
                writer.write<uint16_t>(numeric_cast<uint16_t>(vertex.y));
            }
            for (uint16_t index : mesh.Indices) {
                writer.write<uint16_t>(index);
            }
        }

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

        return sprite_data;
    }

    inline constexpr string_view ANGLE_SPRITE_PATH {"gfx/bench.fofrm"};

    // A three-angle sprite and its geometry: angle 30 is 4x2, 90 is 6x3 and 150 is 8x4
    inline auto MakeAngleSpriteResources() -> vector<pair<string, vector<uint8_t>>>
    {
        SpriteGeometryFileEntry entry {};
        entry.SourcePath = string {ANGLE_SPRITE_PATH};
        entry.ResourcePath = string {ANGLE_SPRITE_PATH};
        entry.Geometry.Box = {64.0f, 28.0f, 20.0f};
        entry.Geometry.FootprintCoverage = 50;

        int16_t angles[] {30, 90, 150};
        ipos32 screen_shifts[] {{2, -1}, {5, 3}, {-4, 6}};

        for (size_t i {0}; i < 3; i++) {
            SpriteGeometryAngle angle {};
            angle.Angle = angles[i];
            angle.ScreenShift = screen_shifts[i];
            angle.StripHexes = {0};
            entry.Geometry.Angles.emplace_back(std::move(angle));
        }

        string geometry_text {SpriteGeometryHelper::WriteFile({entry})};

        vector<pair<string, vector<uint8_t>>> resources {};
        resources.emplace_back(string {ANGLE_SPRITE_PATH}, MakeMultiDirectionBakedSprite({isize32 {4, 2}, isize32 {6, 3}, isize32 {8, 4}}));
        resources.emplace_back(string {"SpriteGeometry/Test.foinfo"}, vector<uint8_t> {geometry_text.begin(), geometry_text.end()});
        resources.emplace_back(string {"gfx/plain.png"}, MakeMinimalBakedSprite(5, 3));

        return resources;
    }

    inline constexpr string_view STRIP_SPRITE_PATH {"gfx/strips.fofrm"};
    inline constexpr string_view WIDE_STRIP_SPRITE_PATH {"gfx/strips_wide.fofrm"};

    // Geometry of a bench that is width_in_hexes hex steps wide and one hex row deep, computed by the baker algorithm
    inline auto MakeStripSpriteGeometryEntry(string_view resource_path, float32_t width_in_hexes, const vector<int16_t>& angles) -> SpriteGeometryFileEntry
    {
        float32_t hex_width {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
        float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

        SpriteGeometryFileEntry entry {};
        entry.SourcePath = string {resource_path};
        entry.ResourcePath = string {resource_path};
        entry.Geometry.Box = {.Width = width_in_hexes * hex_width, .Depth = row_spacing, .Height = 20.0f};
        entry.Geometry.FootprintCoverage = 55;

        for (int16_t angle : angles) {
            entry.Geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(entry.Geometry.Box, angle, entry.Geometry.FootprintCoverage));
        }

        return entry;
    }

    // Six-direction sprites with strip geometry: a two-hex bench (angle 0 spans the origin and its east neighbour,
    // angle 60 the origin and its south-east neighbour) and a three-hex bench
    inline auto MakeStripSpriteResources() -> vector<pair<string, vector<uint8_t>>>
    {
        string geometry_text {SpriteGeometryHelper::WriteFile({MakeStripSpriteGeometryEntry(STRIP_SPRITE_PATH, 2.0f, {0, 60}), MakeStripSpriteGeometryEntry(WIDE_STRIP_SPRITE_PATH, 3.0f, {0})})};

        vector<pair<string, vector<uint8_t>>> resources {};
        resources.emplace_back(string {STRIP_SPRITE_PATH}, MakeMultiDirectionBakedSprite(vector<isize32>(6, isize32 {64, 32})));
        resources.emplace_back(string {WIDE_STRIP_SPRITE_PATH}, MakeMultiDirectionBakedSprite(vector<isize32>(6, isize32 {96, 32})));
        resources.emplace_back(string {"SpriteGeometry/Strips.foinfo"}, vector<uint8_t> {geometry_text.begin(), geometry_text.end()});

        return resources;
    }

    class MemoryDataSource final : public DataSource
    {
    public:
        explicit MemoryDataSource(string pack_name) :
            _packName {std::move(pack_name)}
        {
        }

        struct Entry
        {
            string Path {};
            vector<uint8_t> Data {};
            uint64_t WriteTime {};
        };

        [[nodiscard]] auto IsDiskDir() const -> bool override { return false; }
        [[nodiscard]] auto GetPackName() const -> string_view override { return _packName; }

        [[nodiscard]] auto IsFileExists(string_view path) const -> bool override { return _entries.contains(string(path)); }

        [[nodiscard]] auto GetFileInfo(string_view path, size_t& size, uint64_t& write_time) const -> bool override
        {
            auto it {_entries.find(string(path))};

            if (it == _entries.end()) {
                return false;
            }

            size = it->second.Data.size();
            write_time = it->second.WriteTime;
            return true;
        }

        [[nodiscard]] auto OpenFile(string_view path, size_t& size, uint64_t& write_time) const -> unique_del_nptr<const uint8_t> override
        {
            auto it {_entries.find(string(path))};

            if (it == _entries.end()) {
                size = 0;
                write_time = 0;
                return nullptr;
            }

            size = it->second.Data.size();
            write_time = it->second.WriteTime;

            auto buf {safe_alloc::make_unique_arr<uint8_t>(size)};

            if (size != 0u) {
                ptr<uint8_t> buf_ptr {buf.get()};
                memory::copy(buf_ptr, it->second.Data.data(), size);
            }

            return MakeMemoryDataSourceFileBufferHolder(std::move(buf));
        }

        [[nodiscard]] auto GetFileNames(string_view dir, bool recursive, string_view ext) const -> vector<string> override
        {
            vector<string> result {};

            for (const auto& [path, entry] : _entries) {
                ignore_unused(entry);

                if (!ext.empty() && strex(path).get_file_extension() != ext) {
                    continue;
                }

                if (!dir.empty()) {
                    string path_dir {strex(path).extract_dir().str()};

                    if (recursive) {
                        if (!path.starts_with(string(dir))) {
                            continue;
                        }
                    }
                    else if (path_dir != dir) {
                        continue;
                    }
                }

                result.emplace_back(path);
            }

            std::ranges::sort(result);
            return result;
        }

        void AddFile(string_view path, string_view content, uint64_t write_time = 1) { AddFile(path, vector<uint8_t> {content.begin(), content.end()}, write_time); }

        void AddFile(string_view path, vector<uint8_t> data, uint64_t write_time = 1) { _entries[string(path)] = Entry {.Path = string(path), .Data = std::move(data), .WriteTime = write_time}; }

        // A client and an updater bind the engine default font on startup, so a rig that builds either must carry it
        void AddDefaultFont() { AddFile(FontDefaults::Default, MakeDefaultTestFont()); }

    private:
        string _packName {};
        unordered_map<string, Entry> _entries {};
    };

    class MemoryFileSet final
    {
    public:
        explicit MemoryFileSet(string pack_name)
        {
            auto ds {safe_alloc::make_unique<MemoryDataSource>(std::move(pack_name))};
            _dataSource = ds.get();
            _fileSystem.AddCustomSource(std::move(ds));
        }

        [[nodiscard]] auto ReadFile(string_view path) const -> File { return _fileSystem.ReadFile(path); }

        [[nodiscard]] auto GetFileSystem() const -> const FileSystem& { return _fileSystem; }

        void AddTextFile(string_view path, string_view content, uint64_t write_time = 1) { _dataSource->AddFile(path, content, write_time); }

        void AddBinaryFile(string_view path, vector<uint8_t> content, uint64_t write_time = 1) { _dataSource->AddFile(path, std::move(content), write_time); }

    private:
        nptr<MemoryDataSource> _dataSource {};
        FileSystem _fileSystem {};
    };

    inline auto GetTestSettings() -> ptr<GlobalSettings>
    {
        // GlobalSettings holds member references back to *this (Common, Network, ...), so it can't
        // be safely moved out of a lambda. Construct in place and initialize once via call_once
        static GlobalSettings instance {true};
        static std::once_flag once {};
        std::call_once(once, [] { instance.SetupDefaultSettings(); });
        return &instance;
    }

#if FO_ANGELSCRIPT_SCRIPTING
    inline auto CompileInlineScripts(ptr<EngineMetadata> meta, const AngelScriptSettings& script_settings, string_view pack_name, const vector<pair<string, string>>& script_files, function<void(string_view)> message_callback) -> vector<uint8_t>
    {
        MemoryFileSet source_files {string(pack_name)};
        vector<File> files;
        files.reserve(script_files.size());

        for (const auto& [path, content] : script_files) {
            source_files.AddTextFile(path, content);
        }

        for (const auto& [path, content] : script_files) {
            ignore_unused(content);
            files.emplace_back(source_files.ReadFile(path));
        }

        return CompileAngelScript(meta, script_settings, files, std::move(message_callback));
    }

    inline auto CompileInlineScripts(ptr<EngineMetadata> meta, string_view pack_name, const vector<pair<string, string>>& script_files, function<void(string_view)> message_callback) -> vector<uint8_t>
    {
        auto script_settings {MakeScriptCompilerSettings()};
        return CompileInlineScripts(meta, script_settings, pack_name, script_files, std::move(message_callback));
    }
#endif

    class TestRig final
    {
    public:
        explicit TestRig(string_view config_name = {}, string_view config_dir = {}) :
            Settings(true)
        {
            if (!config_name.empty()) {
                Settings.SetupConfigAtPath(config_name, config_dir);
            }
            else {
                Settings.SetupDefaultSettings();

                // In-memory fixtures must not load assemblies or caches from the working directory
                OverrideSetting(Settings.Baking.BakeOutput, string {});
                OverrideSetting(Settings.Baking.ProtoFileExtensions, vector<string> {"fopro", "fomap"});
                // A collection outside this list is baked for the server alone; the fixtures read client packs
                OverrideSetting(Settings.Baking.ClientTextCollections, vector<string> {"Game", "Items", "Critters", "Maps", "Locations", "Protos", "Gear", "World", "Notes", "Lore"});
                // The gate fires again when the engine loads bytecode, so the runtime settings need the same allowlist
                // as the compile-time ones; the gate-test re-overrides this on its own rig
                OverrideSetting(Settings.AngelScript.MutableGlobalsAllowedNamespaces, GetTestMutableGlobalsAllowedNamespaces());
            }

            auto source_ds {safe_alloc::make_unique<MemoryDataSource>("Tests")};
            _sourceData = source_ds.get();
            SourceFiles.AddCustomSource(std::move(source_ds));

            auto baked_ds {safe_alloc::make_unique<MemoryDataSource>("Baked")};
            _bakedData = baked_ds.get();
            BakedFiles.AddCustomSource(std::move(baked_ds));
        }

        [[nodiscard]] auto GetAllSourceFiles() const -> FileCollection { return SourceFiles.GetAllFiles(); }

        [[nodiscard]] auto GetOutputText(string_view path) const -> string
        {
            auto it {Outputs.find(string(path))};
            FO_VERIFY_AND_THROW(it != Outputs.end(), "Lookup failed in outputs");
            return string {it->second.begin(), it->second.end()};
        }

        void AddSourceFile(string_view path, string_view content, uint64_t write_time = 1) { _sourceData->AddFile(path, content, write_time); }

        void AddSourceFile(string_view path, vector<uint8_t> content, uint64_t write_time = 1) { _sourceData->AddFile(path, std::move(content), write_time); }

        void AddBakedFile(string_view path, string_view content, uint64_t write_time = 1) { _bakedData->AddFile(path, content, write_time); }

        void AddBakedFile(string_view path, vector<uint8_t> content, uint64_t write_time = 1) { _bakedData->AddFile(path, std::move(content), write_time); }

        static auto MakeEmptyFiles() -> FileCollection { return FileCollection(vector<FileHeader> {}); }

        auto MakeContextOptions(string_view pack_name = "TestPack", BakeCheckerCallback bake_checker = BakeCheckerCallback {}) -> BakingContextOptions
        {
            Outputs.clear();

            if (!bake_checker) {
                bake_checker = [](string_view, uint64_t) { return true; };
            }

            auto settings_ptr {make_nptr(&Settings)};
            auto baked_files_ptr {make_nptr(&BakedFiles)};

            return BakingContextOptions {
                .Settings = settings_ptr,
                .PackName = string(pack_name),
                .BakeChecker = std::move(bake_checker),
                .WriteData =
                    [this](string_view path, const_span<uint8_t> data) {
                        Outputs[string(path)] = vector<uint8_t> {data.begin(), data.end()};
                        return BakingWriteResult::Changed;
                    },
                .BakedFiles = baked_files_ptr,
                .ForceSyncMode = true,
            };
        }

        auto MakeContext(string_view pack_name = "TestPack", BakeCheckerCallback bake_checker = BakeCheckerCallback {}) -> shared_ptr<BakingContext> { return safe_alloc::make_shared<BakingContext>(MakeContextOptions(pack_name, std::move(bake_checker))); }

        GlobalSettings Settings;
        FileSystem SourceFiles {};
        FileSystem BakedFiles {};
        unordered_map<string, vector<uint8_t>> Outputs {};

    private:
        nptr<MemoryDataSource> _sourceData {};
        nptr<MemoryDataSource> _bakedData {};
    };

    inline void AddTestBakedImage(TestRig& rig, string_view path, const vector<uint8_t>& data)
    {
        auto sprite {ReadSpriteResource(data)};
        FO_VERIFY_AND_THROW(sprite.Animation.Sprite, "Test image has no sprite metadata", path);
        SpriteInfoFileEntry entry {string {path}, string {path}, *sprite.Animation.Sprite};
        rig.AddBakedFile(path, data);
        rig.AddBakedFile(strex("SpriteInfo/TestImages/{}.foinfo", path), WriteSpriteInfoFile({entry}));
    }

#if FO_ANGELSCRIPT_SCRIPTING
    // A server proto bake loads real script bytecode, so in-memory resource fixtures compile their own role outputs
    // before the next MakeContext resets Outputs
    inline void AddBakedScriptBytecode(TestRig& rig)
    {
        rig.AddSourceFile("Scripts/Fixture.fos", "namespace SharedDiagnostics { int Value() { return 42; } }\n");

        AngelScriptBaker baker {rig.MakeContext("Scripts")};
        baker.BakeFiles(rig.GetAllSourceFiles(), "");

        REQUIRE(rig.Outputs.size() == 3);

        for (const auto& [path, bytes] : rig.Outputs) {
            REQUIRE(strex(path).get_file_extension().starts_with("fos-bin-"));
            REQUIRE(!bytes.empty());
            rig.AddBakedFile(path, bytes);
        }
    }
#endif

    inline auto MakeRequestedBakers(const vector<string>& request_bakers, TestRig& rig, string_view pack_name = "TestPack") -> vector<unique_ptr<BaseBaker>>
    {
        return BaseBaker::SetupBakers(request_bakers, string(pack_name), rig.Settings, [](string_view, uint64_t) { return true; }, [](string_view, const_span<uint8_t>) { return BakingWriteResult::Changed; }, &rig.BakedFiles);
    }
}

FO_END_NAMESPACE
