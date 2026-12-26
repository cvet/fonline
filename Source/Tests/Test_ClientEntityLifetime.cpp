// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Client.h"
#include "CritterView.h"
#include "ItemHexView.h"
#include "MapLoader.h"
#include "MapView.h"
#include "ModelInfoBaker.h"
#include "ModelMeshData.h"
#include "ModelSprites.h"
#include "NetBuffer.h"
#include "PlayerView.h"
#include "Server.h"
#include "Test_BakerHelpers.h"
#include "TextureAtlas.h"

FO_BEGIN_NAMESPACE

auto Client_Game_GetDistance(ptr<ClientEngine> client, ptr<ItemView> item1, ptr<ItemView> item2) -> int32_t;
auto Client_Game_GetDistance(ptr<ClientEngine> client, ptr<ItemView> item, mpos hex) -> int32_t;
auto Client_Game_GetDistance(ptr<ClientEngine> client, mpos hex, ptr<ItemView> item) -> int32_t;
auto Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<ItemView> item1, ptr<ItemView> item2, mpos& hex1, mpos& hex2) -> int32_t;
auto Client_Game_GetContactHexes(ptr<ClientEngine> client, ptr<ItemView> item, mpos hex, mpos& itemHex, mpos& outHex) -> int32_t;
auto Client_Game_GetContactHexes(ptr<ClientEngine> client, mpos hex, ptr<ItemView> item, mpos& outHex, mpos& itemHex) -> int32_t;
auto Client_Item_GetFootprintHexes(ptr<ItemView> self) -> vector<mpos>;
auto Client_Map_GetItemFootprintHexes(ptr<MapView> self, ptr<ProtoItem> proto, mpos hex, mdir dir) -> vector<mpos>;
auto Common_Game_GetProtoItem(ptr<BaseEngine> engine, hstring pid) -> ptr<ProtoItem>;
auto Common_Game_GetSpriteAngles(ptr<BaseEngine> engine, hstring picMap) -> vector<int16_t>;
auto Common_Game_ResolveSpriteAngle(ptr<BaseEngine> engine, hstring picMap, mdir dir) -> mdir;

// An exclusive equipped slot under the default slot settings; the engine names only the inventory and outside slots
static constexpr CritterItemSlot LIFETIME_MAIN_SLOT {static_cast<CritterItemSlot>(1)};

class LifetimeMaskReadEffect final : public RenderEffect
{
public:
    explicit LifetimeMaskReadEffect(ptr<RenderTargetManager> targets) :
        RenderEffect(EffectUsage::QuadSprite, "LifetimeQueued.fofx", [](string_view name) -> string { return name.ends_with("-info") ? "[EffectInfo]\nMainTex = 0\nIndoorMaskTex = 1\n" : "[Effect]\nPasses = 1\n"; }),
        Targets {targets}
    {
    }

    void DrawBuffer(ptr<RenderDrawBuffer> dbuf, size_t start_index, optional<size_t> indices_to_draw, nptr<const RenderTexture> custom_tex) override
    {
        ignore_unused(dbuf, start_index, indices_to_draw, custom_tex);
        REQUIRE(IndoorMaskTex);
        OwnersAtDraw = Targets->GetRenderTargetCount();
        Draws++;
    }

    size_t OwnersAtDraw {};
    size_t Draws {};

private:
    ptr<RenderTargetManager> Targets;
};

static auto MakeClientLifetimeSettings() -> GlobalSettings
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedClientSettings(settings);
    BakerTests::OverrideSetting(settings.Common.Packaged, false);
    BakerTests::OverrideSetting(settings.Baking.BakeOutput, string {});
    return settings;
}

static auto MakeClientLifetimeEngine(GlobalSettings& settings, vector<pair<string, vector<uint8_t>>> extra_resources = {}) -> refcount_ptr<ClientEngine>
{
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    auto source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientEntityLifetime")};
    source->AddFile("Metadata.fometa-client", metadata);
    source->AddFile("LifetimeSprite.png", BakerTests::MakeMinimalBakedSprite(2, 2));
    source->AddDefaultFont();

    for (string_view name : {"ImGui_Default", "2D_Default", "2D_NoDepth", "Primitive_Default", "Primitive_Light", "Primitive_Fog", "Flush_RenderTarget", "Flush_Primitive", "Flush_Map", "Flush_Light", "Flush_Fog", "3D_Skinned", "ModelShadow_Blur", "Particles_ColorMulAtlas", "Particles_ColorAddAtlas", "Particles_ColorSubAtlas", "Particles_DistortionAtlas", "Particles_DistortionAddAtlas"}) {
        source->AddFile(strex("Effects/{}.fofx", name).str(), "[Effect]\nPasses = 1\n");
        source->AddFile(strex("Effects/{}.fofx-1-info", name).str(), "[EffectInfo]\n");
    }

    for (string_view name : {"LifetimeMaskA", "LifetimeMaskB", "LifetimeMaskC"}) {
        source->AddFile(strex("Effects/{}.fofx", name).str(), "[Effect]\nPasses = 1\n");
        source->AddFile(strex("Effects/{}.fofx-1-info", name).str(), "[EffectInfo]\nMainTex = 0\nIndoorMaskTex = 1\n");
    }

#if FO_ANGELSCRIPT_SCRIPTING
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientEntityLifetimeCompiler")};
    compiler_source->AddFile("Metadata.fometa-client", metadata);
    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerClientEngine compiler {compiler_resources};
    source->AddFile("ClientEntityLifetime.fos-bin-client", BakerTests::CompileInlineScripts(&compiler, "ClientEntityLifetimeScripts", {{"Scripts/Lifetime.fos", "void LifetimeFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
    for (auto& [path, data] : extra_resources) {
        source->AddFile(path, std::move(data));
    }

    FileSystem resources {};
    resources.AddCustomSource(std::move(source));
    return safe_alloc::make_refcounted<ClientEngine>(&settings, std::move(resources), &GetApp()->MainWindow);
}

TEST_CASE("ClientRemoteCallFramingPreservesCompletedAndActiveMessages")
{
    auto settings {MakeClientLifetimeSettings()};
    ClientConnection connection {&settings, ClientConnection::ResourceMode::Platform};
    hash_storage hashes {};
    hstring call {hashes.to_hashed_string("FrameProbe")};
    auto out {connection.OutBuf};
    out->StartMsg(NetMessage::Ping);
    out->Write<uint32_t>(123);
    out->EndMsg();
    vector<uint8_t> completed {out->GetData().begin(), out->GetData().end()};

    CHECK_THROWS_AS(connection.QueueRemoteCall(call, nullptr, 1), VerificationException);
    CHECK_FALSE(out->IsMsgStarted());
    CHECK(std::ranges::equal(out->GetData(), completed));

    size_t oversized {numeric_cast<size_t>(std::numeric_limits<int32_t>::max()) + 1};
    CHECK_THROWS_AS(connection.QueueRemoteCall(call, nullptr, oversized), OverflowException);
    CHECK_FALSE(out->IsMsgStarted());
    CHECK(std::ranges::equal(out->GetData(), completed));

    out->StartMsg(NetMessage::Ping);
    vector<uint8_t> active {out->GetData().begin(), out->GetData().end()};
    CHECK_THROWS_AS(connection.QueueRemoteCall(call, nullptr, 0), VerificationException);
    CHECK(out->IsMsgStarted());
    CHECK(std::ranges::equal(out->GetData(), active));
    out->AbortMsg();

    array<uint8_t, 2> payload {17, 29};
    REQUIRE_NOTHROW(connection.QueueRemoteCall(call, payload.data(), payload.size()));
    CHECK_FALSE(out->IsMsgStarted());
    NetInBuffer input {16};
    input.AddData(out->GetData());
    REQUIRE(input.NeedProcess());
    CHECK(input.ReadMsg() == NetMessage::Ping);
    CHECK(input.Read<uint32_t>() == 123);
    REQUIRE(input.NeedProcess());
    CHECK(input.ReadMsg() == NetMessage::RemoteCall);
    CHECK(input.Read<hstring>(hashes) == call);
    CHECK(input.Read<int32_t>() == 2);
    CHECK(input.Read<uint8_t>() == payload[0]);
    CHECK(input.Read<uint8_t>() == payload[1]);
}

TEST_CASE("ClientRemoteCallsRequireConnectedSession")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    hstring call {client->Hashes.to_hashed_string("DisconnectedProbe")};

    CHECK_FALSE(client->IsConnected());
    CHECK_THROWS_AS(client->SendRemoteCall(call, client, {}, RemoteCallAudience::Owner), VerificationException);
    CHECK(client->GetConnection()->OutBuf->IsEmpty());
}

TEST_CASE("ClientBinaryCompatibilityPrecedesPlayerSession")
{
    bool compatible {GENERATE(true, false)};
    CAPTURE(compatible);
    static std::atomic_uint16_t next_port {28200};
    auto port {next_port.fetch_add(1)};
    GlobalSettings server_settings {false};
    server_settings.SetupDefaultSettings();
    server_settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedServerSettings(server_settings);
    BakerTests::OverrideSetting(server_settings.Network.ServerPort, port);
    auto client_settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(client_settings.Network.ServerPort, port);
    if (!compatible) {
        string different_version {server_settings.Network.CompatibilityVersion};
        REQUIRE(!different_version.empty());
        different_version.front() = different_version.front() == '0' ? '1' : '0';
        BakerTests::OverrideSetting(client_settings.Network.CompatibilityVersion, different_version);
    }

    auto server_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientCompatibilityServer")};
    server_source->AddFile("Metadata.fometa-server", BakerTests::MakeEmptyMetadataBlob());
#if FO_ANGELSCRIPT_SCRIPTING
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientCompatibilityCompiler")};
    compiler_source->AddFile("Metadata.fometa-server", BakerTests::MakeEmptyMetadataBlob());
    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerServerEngine compiler {compiler_resources};
    server_source->AddFile("ClientCompatibility.fos-bin-server", BakerTests::CompileInlineScripts(&compiler, "ClientCompatibilityScripts", {{"Scripts/Compatibility.fos", "void CompatibilityFixtureEntry() {}"}}, [](string_view message) { FAIL(message); }));
#endif
    FileSystem server_resources {};
    server_resources.AddCustomSource(std::move(server_source));
    auto server {safe_alloc::make_refcounted<ServerEngine>(&server_settings, std::move(server_resources))};
    auto client {MakeClientLifetimeEngine(client_settings)};
    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    for (int32_t i = 0; i < 3000 && !server->IsStarted() && !server->IsStartingError(); i++) {
        coarse_sleep(std::chrono::milliseconds {10});
    }
    REQUIRE(server->IsStarted());
    REQUIRE(client->GetMetadataVersion() == server->GetMetadataVersion());
    client->Connect();
    bool refused {false};
    for (int32_t i = 0; i < 2000 && !refused && !client->IsConnected(); i++) {
        try {
            client->MainLoop();
        }
        catch (const ResourcesOutdatedException&) {
            refused = true;
        }
        if (!refused && !client->IsConnected()) {
            coarse_sleep(std::chrono::milliseconds {2});
        }
    }
    CHECK(refused == !compatible);
    CHECK(client->IsConnected() == compatible);
    CHECK(static_cast<bool>(client->GetCurPlayer()) == compatible);
    client->Disconnect();

    if (compatible) {
        hstring call {client->Hashes.to_hashed_string("DisconnectedProbe")};
        CHECK_THROWS_AS(client->SendRemoteCall(call, client, {}, RemoteCallAudience::Owner), VerificationException);
        CHECK(client->GetConnection()->OutBuf->IsEmpty());

        client->Connect();

        for (int32_t i = 0; i < 2000 && !client->IsConnected(); i++) {
            client->MainLoop();

            if (!client->IsConnected()) {
                coarse_sleep(std::chrono::milliseconds {2});
            }
        }

        CHECK(client->IsConnected());
        REQUIRE(client->GetCurPlayer());

        // A script-requested disconnect keeps the session intact until the next teardown pass
        auto player {client->GetCurPlayer().hold_ref()};
        client->RequestDisconnect();
        CHECK(client->IsConnected());
        CHECK_FALSE(player->IsDestroying());

        client->MainLoop();
        CHECK_FALSE(client->IsConnected());
        CHECK(player->IsDestroyed());
        CHECK_FALSE(static_cast<bool>(client->GetCurPlayer()));

        // A connection requested in the same call as the disconnect survives the teardown
        client->Connect();

        for (int32_t i = 0; i < 2000 && !client->IsConnected(); i++) {
            client->MainLoop();

            if (!client->IsConnected()) {
                coarse_sleep(std::chrono::milliseconds {2});
            }
        }

        REQUIRE(client->IsConnected());
        REQUIRE(client->GetCurPlayer());
        player = client->GetCurPlayer().hold_ref();
        client->RequestDisconnect();
        client->Connect();

        for (int32_t i = 0; i < 2000 && (!client->IsConnected() || !player->IsDestroyed()); i++) {
            client->MainLoop();

            if (!client->IsConnected()) {
                coarse_sleep(std::chrono::milliseconds {2});
            }
        }

        CHECK(player->IsDestroyed());
        CHECK(client->IsConnected());
        client->Disconnect();
    }
}

#if FO_ENABLE_3D
static auto MakeScratchModelResources() -> vector<pair<string, vector<uint8_t>>>
{
    constexpr string_view model_path {"Models/ScratchLifetime.fo3d"};
    constexpr string_view mesh_path {"Models/ScratchLifetime.fbx"};
    ModelMeshData mesh {};
    mesh.RootBone = safe_alloc::make_unique<ModelMeshBoneData>();
    mesh.RootBone->Name = "Root";
    mesh.RootBone->TransformationMatrix = mat44 {1.0f};
    mesh.RootBone->GlobalTransformationMatrix = mat44 {1.0f};
    ModelMeshGeometryData geometry {};
    geometry.SkinBoneNames = {"Root"};
    geometry.SkinBoneOffsets = {mat44 {1.0f}};

    for (vec3 position : {vec3 {}, vec3 {1.0f, 0.0f, 0.0f}, vec3 {0.0f, 1.0f, 0.0f}}) {
        ModelMeshVertexData vertex {};
        vertex.Position = position;
        vertex.BlendWeights[0] = 1.0f;
        geometry.Vertices.emplace_back(vertex);
    }

    geometry.Indices = {0, 1, 2};
    mesh.RootBone->AttachedMesh = std::move(geometry);
    vector<uint8_t> mesh_blob {};
    data_writer writer {mesh_blob};
    WriteModelMeshData(writer, mesh, "ScratchLifetime");
    BakerTests::TestRig rig {};
    rig.AddSourceFile(model_path, "Model ScratchLifetime.fbx\n", 1);
    rig.AddSourceFile(mesh_path, "scratch mesh fixture", 1);
    rig.AddBakedFile(mesh_path, mesh_blob, 1);
    rig.AddBakedFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
    ModelInfoBaker baker {rig.MakeContext(), [](string_view path, const File& file) -> ModelSourceAsset {
                              ModelSourceAsset asset {};
                              asset.FileName = path;
                              asset.WriteTime = file.GetWriteTime();
                              asset.Skeleton.FileName = path;
                              asset.Skeleton.Joints.emplace_back(ModelSkeletonJoint {.Name = "Root", .Hierarchy = {"Root"}, .RestLocalTransform = mat44 {1.0f}});
                              return asset;
                          }};

    baker.BakeFiles(rig.GetAllSourceFiles(), "");
    REQUIRE(rig.Outputs.count(string {model_path}) == 1);
    vector<pair<string, vector<uint8_t>>> resources {};
    resources.emplace_back(string {mesh_path}, std::move(mesh_blob));

    for (auto& [path, data] : rig.Outputs) {
        resources.emplace_back(path, std::move(data));
    }

    return resources;
}

TEST_CASE("ModelSpriteScratchTargetsAreReleasedByCacheCleanup")
{
    constexpr string_view model_path {"Models/ScratchLifetime.fo3d"};
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.Render.ModelSpriteMaxTextureWidth, int32_t {4096});
    BakerTests::OverrideSetting(settings.Render.ModelSpriteMaxTextureHeight, int32_t {4096});
    auto client {MakeClientLifetimeEngine(settings, MakeScratchModelResources())};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto factory {client->ResMngr.GetSpriteFactory(typeid(ModelSpriteFactory)).dyn_cast<ModelSpriteFactory>()};
    REQUIRE(factory);
    auto sprite {factory->LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites).dyn_cast<ModelSprite>()};
    REQUIRE(sprite);
    size_t initial_targets {client->SprMngr.GetRtMngr().GetRenderTargetCount()};

    SECTION("Changing frame sizes does not retain every temporary target")
    {
        for (int32_t size {512}; size < 1152; size += 32) {
            sprite->SetSize({size, size});
            sprite->DrawToAtlas();
        }

        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() <= initial_targets + 12);
    }

    SECTION("Cache cleanup releases scratch targets while preserving a live sprite")
    {
        for (int32_t size {256}; size < 768; size += 32) {
            sprite->SetSize({size, size});
            sprite->DrawToAtlas();
        }

        client->ResMngr.CleanupSpriteCache();
        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() <= initial_targets + 1);
        CHECK_FALSE(client->EffectMngr.Effects.FlushRenderTarget->MainTex);
        REQUIRE(sprite->GetAtlas());
        sprite->SetSize({256, 256});
        REQUIRE_NOTHROW(sprite->DrawToAtlas());
        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetStack().empty());
    }

    SECTION("An oversized frame occupies the scratch cache alone")
    {
        // The headless application's default 2048 texture cap cannot admit a frame beyond this cache budget
        int32_t previous_max_width {AppRender::MAX_ATLAS_WIDTH};
        int32_t previous_max_height {AppRender::MAX_ATLAS_HEIGHT};
        auto restore_texture_caps {scope_exit([&]() noexcept {
            AppRender::MAX_ATLAS_WIDTH = previous_max_width;
            AppRender::MAX_ATLAS_HEIGHT = previous_max_height;
        })};

        AppRender::MAX_ATLAS_WIDTH = 4096;
        AppRender::MAX_ATLAS_HEIGHT = 4096;
        sprite->SetSize({512, 512});
        sprite->DrawToAtlas();
        auto large_sprite {factory->LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites).dyn_cast<ModelSprite>()};
        REQUIRE(large_sprite);
        large_sprite->SetSize({1536, 1536});
        large_sprite->DrawToAtlas();
        isize32 large_size {client->EffectMngr.Effects.FlushRenderTarget->MainTex->Size};
        CAPTURE(large_size.width, large_size.height);
        REQUIRE(numeric_cast<uint64_t>(large_size.width) * numeric_cast<uint64_t>(large_size.height) > 8 * 1024 * 1024);
        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() <= initial_targets + 2);
        REQUIRE_NOTHROW(sprite->DrawToAtlas());
        isize32 returned_size {client->EffectMngr.Effects.FlushRenderTarget->MainTex->Size};
        CAPTURE(returned_size.width, returned_size.height);
        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() <= initial_targets + 2);
    }

    SECTION("Recently used fitting sizes reuse their existing targets")
    {
        sprite->SetSize({512, 512});
        sprite->DrawToAtlas();
        nptr<const RenderTexture> first_texture {client->EffectMngr.Effects.FlushRenderTarget->MainTex};
        isize32 first_size {first_texture->Size};
        auto second_sprite {factory->LoadSprite(client->Hashes.to_hashed_string(model_path), AtlasType::MapSprites).dyn_cast<ModelSprite>()};
        REQUIRE(second_sprite);
        second_sprite->SetSize({768, 768});
        second_sprite->DrawToAtlas();
        size_t targets_after_two_sizes {client->SprMngr.GetRtMngr().GetRenderTargetCount()};
        // Redraw the settled frame; a new size request can require a different root-relative placement
        sprite->DrawToAtlas();
        isize32 returned_size {client->EffectMngr.Effects.FlushRenderTarget->MainTex->Size};
        CAPTURE(first_size.width, first_size.height, returned_size.width, returned_size.height);
        CHECK(client->EffectMngr.Effects.FlushRenderTarget->MainTex == first_texture);
        CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() == targets_after_two_sizes);
    }
}

#endif

TEST_CASE("MapViewRenderTargetsAreReleasedOnDestroy")
{
    GlobalSettings settings {MakeClientLifetimeSettings()};
    bool direct_draw {false};
    bool disable_mask {false};

    SECTION("DefaultSettings")
    {
    }
    SECTION("DisabledIndoorMask")
    {
        disable_mask = true;
    }
    SECTION("DirectDraw")
    {
        direct_draw = true;
    }

    BakerTests::OverrideSetting(settings.View.MapDirectDraw, direct_draw);
    BakerTests::OverrideSetting(settings.View.DisableIndoorMask, disable_mask);
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoMap proto {client->Hashes.to_hashed_string("LifetimeMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {16, 16});
    auto& targets {client->SprMngr.GetRtMngr()};
    size_t baseline {targets.GetRenderTargetCount()};
    size_t map_targets {direct_draw ? 1u : (disable_mask ? 2u : 3u)};

    for (int32_t cycle {0}; cycle < 5; cycle++) {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
        CHECK(targets.GetRenderTargetCount() == baseline + map_targets);
        map->DestroySelf();
        CHECK(targets.GetRenderTargetCount() == baseline);
    }
}

TEST_CASE("MapViewDestroyClearsOnlyItsCachedIndoorMaskReferences")
{
    GlobalSettings settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoMap proto {client->Hashes.to_hashed_string("LifetimeMap"), client->GetPropertyRegistrar(MapView::ENTITY_TYPE_NAME)};
    proto.SetSize(msize {16, 16});
    auto sprite {client->ResMngr.LoadSprite("LifetimeSprite.png", AtlasType::IfaceSprites)};
    REQUIRE(sprite);
    auto& targets {client->SprMngr.GetRtMngr()};
    size_t baseline {targets.GetRenderTargetCount()};
    auto outer_target {targets.CreateRenderTarget(false, {320, 200}, false)};
    targets.PushRenderTarget(outer_target);
    auto outer_cleanup {scope_exit([&]() noexcept {
        safe_call([&] {
            targets.PopRenderTarget();
            targets.DeleteRenderTarget(outer_target);
        });
    })};

    auto mask_a {client->EffectMngr.LoadEffect(EffectUsage::QuadSprite, "Effects/LifetimeMaskA.fofx")};
    auto mask_b {client->EffectMngr.LoadEffect(EffectUsage::QuadSprite, "Effects/LifetimeMaskB.fofx")};
    auto mask_c {client->EffectMngr.LoadEffect(EffectUsage::QuadSprite, "Effects/LifetimeMaskC.fofx")};
    REQUIRE(mask_a);
    REQUIRE(mask_b);
    REQUIRE(mask_c);
    client->EffectMngr.Effects.FlushMap = mask_a;
    auto first {safe_alloc::make_refcounted<MapView>(client, ident_t {1001}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto first_cleanup {scope_exit([&]() noexcept {
        safe_call([&] {
            if (!first->IsDestroyed()) {
                first->DestroySelf();
            }
        });
    })};

    first->DrawMap();
    REQUIRE(mask_a->IndoorMaskTex);
    auto retiring_texture {mask_a->IndoorMaskTex};
    mask_b->IndoorMaskTex = mask_a->IndoorMaskTex;
    client->EffectMngr.Effects.FlushMap = mask_c;
    auto second {safe_alloc::make_refcounted<MapView>(client, ident_t {1002}, make_ptr(&proto), isize32 {320, 200}, nullptr)};
    auto second_cleanup {scope_exit([&]() noexcept {
        safe_call([&] {
            if (!second->IsDestroyed()) {
                second->DestroySelf();
            }
        });
    })};

    second->DrawMap();
    REQUIRE(mask_c->IndoorMaskTex);
    auto second_texture {mask_c->IndoorMaskTex};
    REQUIRE(second_texture != mask_a->IndoorMaskTex);
    LifetimeMaskReadEffect queued_effect {make_ptr(&targets)};
    queued_effect.IndoorMaskTex = retiring_texture;
    sprite->SetDrawEffect(make_nptr(&queued_effect));
    client->SprMngr.DrawSprite(sprite, {}, ucolor {255, 255, 255, 255});
    CHECK(queued_effect.Draws == 0);
    first->DestroySelf();
    CHECK(queued_effect.Draws == 1);
    CHECK(queued_effect.OwnersAtDraw == baseline + 7);
    client->SprMngr.Flush();
    sprite->SetDrawEffect(nullptr);
    queued_effect.IndoorMaskTex = nullptr;
    CHECK_FALSE(mask_a->IndoorMaskTex);
    CHECK_FALSE(mask_b->IndoorMaskTex);
    CHECK(mask_c->IndoorMaskTex == second_texture);
    CHECK(targets.GetRenderTargetCount() == baseline + 4);
    REQUIRE(targets.GetRenderTargetStack().size() == 1);
    CHECK(targets.GetCurrentRenderTarget() == nptr<RenderTarget> {outer_target});
    CHECK(client->SprMngr.GetRender().GetRenderTarget() == nptr<RenderTexture> {outer_target->GetTexture()});
    CHECK_NOTHROW(second->DrawMap());
    second->DestroySelf();
    CHECK_FALSE(mask_c->IndoorMaskTex);
    CHECK(targets.GetRenderTargetCount() == baseline + 1);
}

TEST_CASE("ClientEngineFinishesStartingUpOnceItRuns")
{
    // An engine is starting up from the moment it exists, so the client owes the finish; one that never
    // performed it reported every one-shot load of its own construction as a responsiveness failure
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    CHECK_FALSE(client->IsStartingUp());

    // There is no way back into the state, so a second finish is a start path running twice
    CHECK_THROWS_AS(client->FinishStartingUp(), VerificationException);
}

TEST_CASE("ClientEntityLookupRetainsUntilCallerFinishes")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto player {safe_alloc::make_refcounted<PlayerView>(client, ident_t {1001})};

    {
        auto retained {client->GetEntity(ident_t {1001})};
        REQUIRE(retained);
        REQUIRE(player->GetRefCount() == 2);

        std::thread release_thread {[owner = std::move(player)] { ignore_unused(owner); }};
        release_thread.join();

        CHECK(retained->GetId() == ident_t {1001});
        CHECK(retained->GetRefCount() == 1);
    }

    CHECK_FALSE(client->GetEntity(ident_t {1001}));
}

TEST_CASE("ClientCritterDestroyClearsAttachmentsBeforeDelayedFinalRelease")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("AttachedCritter"), client->GetPropertyRegistrar("Critter"))};
    auto passenger {safe_alloc::make_refcounted<CritterView>(client, ident_t {1003}, proto)};
    auto old_hull {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, proto)};
    passenger->SetIsAttached(true);
    passenger->SetAttachMaster(old_hull->GetId());
    old_hull->SetAttachedCritters({passenger->GetId()});
    REQUIRE(old_hull->HasAttachedCritters());

    old_hull->DestroySelf();
    CHECK(old_hull->IsDestroyed());
    CHECK_FALSE(old_hull->HasAttachedCritters());
    CHECK_FALSE(old_hull->IsAttachedCritter(passenger->GetId()));
    CHECK_FALSE(passenger->IsDestroyed());
    CHECK(client->GetEntity(passenger->GetId()) == passenger);

    auto new_hull {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, proto)};
    new_hull->SetAttachedCritters({passenger->GetId()});
    std::thread release_thread {[owner = std::move(old_hull)] { ignore_unused(owner); }};
    release_thread.join();
    CHECK(client->GetEntity(ident_t {1002}) == new_hull);
    CHECK(new_hull->IsAttachedCritter(passenger->GetId()));
    CHECK(passenger->GetAttachMaster() == new_hull->GetId());

    new_hull->DestroySelf();
    CHECK_FALSE(new_hull->HasAttachedCritters());
    passenger->DestroySelf();
}

TEST_CASE("ClientAuthoritativeInventorySlotMoveSwapsExclusivePeers")
{
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.Critter.CritterSlotMultiItem, vector<bool> {true, false, true});
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto critter_proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("SlotCritter"), client->GetPropertyRegistrar("Critter"))};
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("SlotItem"), client->GetPropertyRegistrar("Item"))};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, critter_proto)};
    auto first {critter->AddMapperInvItem(ident_t {1003}, item_proto, LIFETIME_MAIN_SLOT, nullptr)};
    auto second {critter->AddMapperInvItem(ident_t {1004}, item_proto, CritterItemSlot::Inventory, nullptr)};
    auto third {critter->AddMapperInvItem(ident_t {1005}, item_proto, CritterItemSlot::Inventory, nullptr)};
    auto cleanup {scope_exit([&critter]() noexcept { safe_call([&critter] { critter->DestroySelf(); }); })};

    critter->ApplyAuthoritativeItemSlotMove(second->GetId(), CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT);
    CHECK(first->GetCritterSlot() == CritterItemSlot::Inventory);
    CHECK(second->GetCritterSlot() == LIFETIME_MAIN_SLOT);
    CHECK(third->GetCritterSlot() == CritterItemSlot::Inventory);

    critter->ApplyAuthoritativeItemSlotMove(first->GetId(), CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT);
    CHECK(first->GetCritterSlot() == LIFETIME_MAIN_SLOT);
    CHECK(second->GetCritterSlot() == CritterItemSlot::Inventory);

    // The local predictor already made this swap before its authoritative echo
    first->SetCritterSlot(CritterItemSlot::Inventory);
    second->SetCritterSlot(LIFETIME_MAIN_SLOT);
    critter->ApplyAuthoritativeItemSlotMove(second->GetId(), CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT);
    CHECK(first->GetCritterSlot() == CritterItemSlot::Inventory);
    CHECK(second->GetCritterSlot() == LIFETIME_MAIN_SLOT);

    critter->ApplyAuthoritativeItemSlotMove(second->GetId(), LIFETIME_MAIN_SLOT, CritterItemSlot::Inventory);
    CHECK(first->GetCritterSlot() == CritterItemSlot::Inventory);
    CHECK(second->GetCritterSlot() == CritterItemSlot::Inventory);
    CHECK(third->GetCritterSlot() == CritterItemSlot::Inventory);

    // Authored multi-item equipment slots have the same peer-preservation rule
    auto multi_slot {static_cast<CritterItemSlot>(2)};
    first->SetCritterSlot(multi_slot);
    critter->ApplyAuthoritativeItemSlotMove(second->GetId(), CritterItemSlot::Inventory, multi_slot);
    CHECK(first->GetCritterSlot() == multi_slot);
    CHECK(second->GetCritterSlot() == multi_slot);

    critter->ApplyAuthoritativeItemSlotMove(ident_t {9999}, CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT);
    CHECK(first->GetCritterSlot() == multi_slot);
    CHECK(second->GetCritterSlot() == multi_slot);
}

TEST_CASE("ClientAuthoritativeInventorySlotMoveStopsAfterReentrantLocalDrop")
{
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.Critter.CritterSlotMultiItem, vector<bool> {true, false});
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto critter_proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("ReentrantSlotCritter"), client->GetPropertyRegistrar("Critter"))};
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("ReentrantSlotItem"), client->GetPropertyRegistrar("Item"))};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1101}, critter_proto)};
    auto callback_active {safe_alloc::make_shared<bool>(true)};
    auto cleanup {scope_exit([&critter, callback_active]() mutable noexcept {
        *callback_active = false;

        if (!critter->IsDestroyed()) {
            safe_call([&critter] { critter->DestroySelf(); });
        }
    })};
    auto displaced {critter->AddMapperInvItem(ident_t {1102}, item_proto, LIFETIME_MAIN_SLOT, nullptr)};
    auto moved {critter->AddMapperInvItem(ident_t {1103}, item_proto, CritterItemSlot::Inventory, nullptr).hold_ref()};
    auto peer {critter->AddMapperInvItem(ident_t {1104}, item_proto, LIFETIME_MAIN_SLOT, nullptr).hold_ref()};
    int32_t mutation {GENERATE(0, 1)};
    CAPTURE(mutation);
    int32_t callback_count {0};

    // A slot callback script can only drop an item locally, which detaches it and defers its destruction
    displaced->GetPropertyCritterSlot()->AddPostSetter([&, callback_active](nptr<Entity> entity, ptr<const Property>) {
        if (*callback_active && entity == displaced) {
            callback_count++;

            if (mutation == 0) {
                critter->DeleteInvItemDeferred(moved);
            }
            else {
                critter->DeleteInvItemDeferred(peer);
            }
        }
    });

    critter->ApplyAuthoritativeItemSlotMove(moved->GetId(), CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT);

    CHECK(callback_count == 1);
    CHECK(displaced->GetCritterSlot() == CritterItemSlot::Inventory);

    if (mutation == 1) {
        CHECK(moved->GetCritterSlot() == LIFETIME_MAIN_SLOT);
        CHECK_FALSE(peer->IsDestroyed());
        CHECK(peer->GetOwnership() == ItemOwnership::Nowhere);
        CHECK(peer->GetCritterSlot() == LIFETIME_MAIN_SLOT);
    }
    else {
        CHECK_FALSE(moved->IsDestroyed());
        CHECK(moved->GetOwnership() == ItemOwnership::Nowhere);
        CHECK(moved->GetCritterSlot() == CritterItemSlot::Inventory);
    }

    client->ProcessDeferredTeardown();

    CHECK((mutation == 1 ? peer : moved)->IsDestroyed());
}

TEST_CASE("ClientDeferredInventoryItemDeleteDetachesImmediatelyAndDestroysOnNextPass")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto critter_proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("DeferredDeleteCritter"), client->GetPropertyRegistrar("Critter"))};
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("DeferredDeleteItem"), client->GetPropertyRegistrar("Item"))};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1201}, critter_proto)};
    auto cleanup {scope_exit([&critter]() noexcept { safe_call([&critter] { critter->DestroySelf(); }); })};
    auto item {critter->AddMapperInvItem(ident_t {1202}, item_proto, LIFETIME_MAIN_SLOT, nullptr).hold_ref()};
    auto kept {critter->AddMapperInvItem(ident_t {1203}, item_proto, CritterItemSlot::Inventory, nullptr).hold_ref()};

    critter->DeleteInvItemDeferred(item);

    CHECK_FALSE(static_cast<bool>(critter->GetInvItem(item->GetId())));
    CHECK(critter->GetInvItems().size() == 1);
    CHECK(critter->GetInvItem(kept->GetId()) == kept);
    CHECK_FALSE(item->IsDestroying());
    CHECK_FALSE(item->IsDestroyed());
    CHECK(item->GetOwnership() == ItemOwnership::Nowhere);
    CHECK(item->GetCritterId() == ident_t {});
    CHECK(client->GetEntity(item->GetId()) == item);

    // Ordinary delayed callbacks do not carry teardown
    client->ProcessScheduledCallbacks();
    CHECK_FALSE(item->IsDestroyed());

    client->ProcessDeferredTeardown();

    CHECK(item->IsDestroyed());
    CHECK_FALSE(static_cast<bool>(client->GetEntity(ident_t {1202})));
    CHECK_FALSE(kept->IsDestroyed());
    CHECK(kept->GetOwnership() == ItemOwnership::CritterInventory);
}

TEST_CASE("ClientShutdownCompletesDeferredTeardown")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto critter_proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("ShutdownTeardownCritter"), client->GetPropertyRegistrar("Critter"))};
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("ShutdownTeardownItem"), client->GetPropertyRegistrar("Item"))};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1301}, critter_proto)};
    auto item {critter->AddMapperInvItem(ident_t {1302}, item_proto, CritterItemSlot::Inventory, nullptr).hold_ref()};

    critter->DeleteInvItemDeferred(item);
    critter->DestroySelf();
    CHECK_FALSE(item->IsDestroyed());

    client->Shutdown();

    CHECK(item->IsDestroyed());
}

TEST_CASE("ClientAuthoritativeInventorySlotMovePreservesCommittedPeerOnCallbackFailure")
{
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.Critter.CritterSlotMultiItem, vector<bool> {true, false});
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto critter_proto {safe_alloc::make_refcounted<ProtoCritter>(client->Hashes.to_hashed_string("FailingSlotCritter"), client->GetPropertyRegistrar("Critter"))};
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("FailingSlotItem"), client->GetPropertyRegistrar("Item"))};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {1201}, critter_proto)};
    auto displaced {critter->AddMapperInvItem(ident_t {1202}, item_proto, LIFETIME_MAIN_SLOT, nullptr)};
    auto moved {critter->AddMapperInvItem(ident_t {1203}, item_proto, CritterItemSlot::Inventory, nullptr)};
    auto callback_active {safe_alloc::make_shared<bool>(true)};
    auto cleanup {scope_exit([&critter, callback_active]() mutable noexcept {
        *callback_active = false;
        safe_call([&critter] { critter->DestroySelf(); });
    })};
    int32_t callback_count {0};
    displaced->GetPropertyCritterSlot()->AddPostSetter([&, callback_active](nptr<Entity> entity, ptr<const Property>) {
        if (*callback_active && entity == displaced) {
            callback_count++;
            throw ScriptException("Simulated slot callback failure");
        }
    });

    CHECK_THROWS_AS(critter->ApplyAuthoritativeItemSlotMove(moved->GetId(), CritterItemSlot::Inventory, LIFETIME_MAIN_SLOT), ScriptException);
    CHECK(callback_count == 1);
    CHECK_FALSE(critter->IsDestroyed());
    CHECK(critter->GetInvItem(displaced->GetId()) == displaced);
    CHECK(critter->GetInvItem(moved->GetId()) == moved);
    CHECK(displaced->GetCritterSlot() == CritterItemSlot::Inventory);
    CHECK(moved->GetCritterSlot() == CritterItemSlot::Inventory);
}

TEST_CASE("ClientEntityFinalReleasePreservesSuccessorRegistration")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto old_player {safe_alloc::make_refcounted<PlayerView>(client, ident_t {1001})};
    auto new_player {safe_alloc::make_refcounted<PlayerView>(client, ident_t {1001})};
    std::thread release_thread {[owner = std::move(old_player)] { ignore_unused(owner); }};
    release_thread.join();

    CHECK(client->GetEntity(ident_t {1001}) == new_player);
    new_player->DestroySelf();
    CHECK_FALSE(client->GetEntity(ident_t {1001}));
}

TEST_CASE("ClientMapUnloadReleasesRenderTargetsWithRetainedHandles")
{
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.View.MapDirectDraw, false);
    BakerTests::OverrideSetting(settings.View.DisableIndoorMask, false);
    BakerTests::OverrideSetting(settings.View.DisableLighting, false);
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("LifetimeMap"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {500, 500});
    auto& rt_mngr {client->SprMngr.GetRtMngr()};
    size_t initial_targets {rt_mngr.GetRenderTargetCount()};

    // Warm the committed pages the allocator keeps for reuse before measuring repeated unloads
    {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9000}, proto.as_ptr(), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept {
            safe_call([&map] {
                if (!map->IsDestroyed()) {
                    map->DestroySelf();
                }
            });
        })};

        CHECK(rt_mngr.GetRenderTargetCount() == initial_targets + 3);
        map->DestroySelf();
        CHECK(map->IsDestroyed());
        CHECK_FALSE(client->GetEntity(map->GetId()));
        CHECK(rt_mngr.GetRenderTargetCount() == initial_targets);
    }

    size_t initial_memory {memory::get_in_use_bytes()};
    vector<refcount_ptr<MapView>> retired_maps {};

    for (uint32_t cycle {0}; cycle < 12; cycle++) {
        auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001 + cycle}, proto.as_ptr(), isize32 {320, 200})};
        auto destroy_map {scope_exit([&map]() noexcept {
            safe_call([&map] {
                if (!map->IsDestroyed()) {
                    map->DestroySelf();
                }
            });
        })};

        CHECK(rt_mngr.GetRenderTargetCount() == initial_targets + 3);
        map->DestroySelf();
        CHECK(map->IsDestroyed());
        CHECK_FALSE(client->GetEntity(map->GetId()));
        CHECK(rt_mngr.GetRenderTargetCount() == initial_targets);
        retired_maps.emplace_back(map);
    }

    // Managed wrappers can retain every retired map; native storage must be released before their finalizers run
    if (initial_memory != 0) {
        size_t retained_memory {memory::get_in_use_bytes()};
        INFO("Retained map memory: " << retained_memory << "; initial: " << initial_memory);
        CHECK(retained_memory < initial_memory + 8 * 1024 * 1024);
    }
}

TEST_CASE("ClientLargeMapFieldsStayWithinMemoryBudget")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("LargeSparseMap"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {1200, 1200});
    proto->SetWorkHex(mpos {200, 200});

    size_t initial_memory {platform::get_process_private_memory_usage()};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    size_t map_memory {platform::get_process_private_memory_usage()};

    // Measure the real constructor, including view and light buffers, without optional allocator diagnostics
    if (initial_memory != 0 && map_memory != 0) {
        INFO("Large map private memory: " << map_memory << "; initial: " << initial_memory);
        CHECK(map_memory < initial_memory + 64 * 1024 * 1024);
    }

    map->SetScrollCheck(false);
    map->InstantScrollTo(mpos {300, 300});
    map->InstantScrollTo(mpos {200, 200});
    REQUIRE(map->GetField(mpos {200, 200}).IsView);
    ptr<const MapView::Field> first_field {&map->GetField(mpos {200, 200})};

    for (mpos center : {mpos {500, 500}, mpos {900, 900}, mpos {1100, 1100}, mpos {900, 1100}, mpos {1100, 900}, mpos {900, 700}}) {
        map->InstantScrollTo(center);
        CHECK(map->GetField(center).IsView);
        CHECK(&map->GetField(mpos {200, 200}) == first_field);
    }

    CHECK_FALSE(first_field->IsView);
    CHECK(map->GetField(mpos {1199, 1199}).Items.empty());
    CHECK_FALSE(map->GetField(mpos {1199, 1199}).MoveBlocked);

    map->EnableMapperMode();
    map->InstantScrollTo(mpos {200, 200});
    map->Resize(msize {600, 600});
    CHECK(map->GetField(mpos {200, 200}).IsView);
    map->Resize(msize {1200, 1200});
    CHECK_FALSE(map->GetField(mpos {1100, 1100}).IsView);
    CHECK(map->GetField(mpos {1100, 1100}).Items.empty());
    map->InstantScrollTo(mpos {1100, 1100});
    CHECK(map->GetField(mpos {1100, 1100}).IsView);
    map->DestroySelf();
    CHECK_FALSE(client->GetEntity(map->GetId()));
}

TEST_CASE("ClientLargeMapScrollBoundsStayWithinMemoryBudget")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("LargeScrollBoundedMap"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {1200, 1200});
    proto->SetWorkHex(mpos {301, 183});
    proto->SetScrollAxialArea(irect32 {-380, 230, 356, 243});

    size_t initial_memory {platform::get_process_private_memory_usage()};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    size_t map_memory {platform::get_process_private_memory_usage()};

    if (initial_memory == 0 || map_memory == 0) {
        SKIP("Process-private-memory measurement is unavailable on this platform");
    }

    // Scroll-block lines must not materialize the rest of a large, empty map
    INFO("Scroll-bounded map private memory: " << map_memory << "; initial: " << initial_memory);
    CHECK(map_memory < initial_memory + 64 * 1024 * 1024);
}

TEST_CASE("ClientMaximumSizeMapLoadsWithoutMapSizedWork")
{
    // A map at the configured maximum (up to a 128,000-cell continent with wide coordinates) must construct, scroll,
    // light and unload with storage and time that follow the touched area rather than the map size
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.View.DisableLighting, false);
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("MaximumSizeMap"), client->GetPropertyRegistrar("Map"))};
    mcoord_t side {numeric_cast<mcoord_t>(std::min<int32_t>(GameSettings::MAX_MAP_SIZE, 128000))};
    mcoord_t far_coord {numeric_cast<mcoord_t>(side - 200)};
    proto->SetSize(msize {side, side});
    proto->SetWorkHex(mpos {far_coord, far_coord});

    size_t initial_memory {platform::get_process_private_memory_usage()};
    nanotime start_time {nanotime::now()};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};
    map->SetScrollCheck(false);
    map->InstantScrollTo(mpos {200, 200});
    map->InstantScrollTo(mpos {far_coord, far_coord});
    auto elapsed {(nanotime::now() - start_time).to_ms<int64_t>()};
    size_t map_memory {platform::get_process_private_memory_usage()};

    INFO("Map side " << side << ", construction and two far scrolls took " << elapsed << " ms");
    CHECK(elapsed < 5000);
    CHECK(map->GetField(mpos {far_coord, far_coord}).IsView);
    CHECK_FALSE(map->GetField(mpos {200, 200}).IsView);
    CHECK(map->GetField(mpos {numeric_cast<mcoord_t>(side - 1), numeric_cast<mcoord_t>(side - 1)}).Items.empty());

    if (initial_memory != 0 && map_memory != 0) {
        INFO("Maximum-size map private memory: " << map_memory << "; initial: " << initial_memory);
        CHECK(map_memory < initial_memory + 64 * 1024 * 1024);
    }

    map->DestroySelf();
    CHECK_FALSE(client->GetEntity(map->GetId()));
}

TEST_CASE("ClientMapLoadsAndUnloadsStaticItemsOfOtherMaps")
{
    // Prototypes and the baked map come from a baker engine over the same empty metadata the client uses
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientContentProtos")};
    compiler_source->AddFile("Metadata.fometa-client", metadata);
    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerClientEngine proto_engine {compiler_resources};

    hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
    hstring map_type {proto_engine.Hashes.to_hashed_string("Map")};
    hstring blocker_pid {proto_engine.Hashes.to_hashed_string("ClientContentBlocker")};

    vector<pair<string, function<void(ProtoItem&)>>> item_protos;
    item_protos.emplace_back("ClientContentBlocker", [](ProtoItem& proto) {
        proto.SetStatic(true);
        proto.SetNoBlock(false);
    });
    vector<pair<string, function<void(ProtoMap&)>>> map_protos;
    map_protos.emplace_back("ClientContentMap", [](ProtoMap& proto) { proto.SetSize(msize {32, 32}); });

    auto item_registrar {proto_engine.GetPropertyRegistrar(item_type)};
    REQUIRE(static_cast<bool>(item_registrar));
    vector<uint8_t> content_map {};
    {
        data_writer writer {content_map};
        writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
        writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(numeric_cast<uint32_t>(blocker_pid.as_str().length()));
        writer.write_string_bytes(blocker_pid.as_str());
        writer.write<uint32_t>(uint32_t {2});

        for (auto&& [baked_id, hex] : {pair {int64_t {31}, mpos {2, 3}}, pair {int64_t {32}, mpos {20, 20}}}) {
            Properties props {item_registrar};
            props.SetValue<bool>(item_registrar->FindProperty("Static"), true);
            props.SetValue<ItemOwnership>(item_registrar->FindProperty("Ownership"), ItemOwnership::MapHex);
            props.SetValue<mpos>(item_registrar->FindProperty("Hex"), hex);
            vector<uint8_t> props_data {};
            set<hstring> str_hashes {};
            props.StoreAllData(props_data, str_hashes);
            writer.write<ident_t::underlying_type>(baked_id);
            writer.write<hstring::hash_t>(blocker_pid.as_hash());
            writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));
            writer.write_bytes({props_data.data(), props_data.size()});
        }
    }

    vector<pair<string, vector<uint8_t>>> extra {};
    extra.emplace_back("ClientContentItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, item_type, item_protos));
    extra.emplace_back("ClientContentMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(proto_engine, map_type, map_protos));
    extra.emplace_back("ClientContentMap.fomap-bin-client", std::move(content_map));

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("ClientContentHost"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {600, 600});
    proto->SetWorkHex(mpos {50, 50});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    // The same id offsets as on the server side, derived from the placement
    auto id_offset {[](mpos dest_hex) -> int64_t { return (int64_t {1} << 50) + int64_t {dest_hex.x} * 1000000 + int64_t {dest_hex.y} * 1000; }};

    hstring content_pid {client->Hashes.to_hashed_string("ClientContentMap")};
    mpos dest_hex {320, 256};
    ident_t blocker_id {ident_t {(int64_t {1} << 50) + 320256031}};
    ident_t far_id {ident_t {(int64_t {1} << 50) + 320256032}};

    vector<ident_t> ids {map->LoadRuntimeStaticItems(content_pid, dest_hex, id_offset(dest_hex))};
    REQUIRE(ids.size() == 2);
    REQUIRE(map->GetItem(blocker_id));
    CHECK(map->GetItem(blocker_id)->GetHex() == mpos {322, 259});
    CHECK(map->GetItem(far_id)->GetHex() == mpos {340, 276});
    CHECK(map->GetItem(blocker_id)->GetStatic());
    CHECK(map->IsRuntimeStaticItem(blocker_id));
    CHECK(map->GetField(mpos {322, 259}).MoveBlocked);
    CHECK_FALSE(map->GetField(mpos {2, 3}).MoveBlocked);

    // Ids must be nonzero and unused, and content must fit the map
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, dest_hex, id_offset(dest_hex)));
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {100, 100}, id_offset(dest_hex)));
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {100, 100}, -31));
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {100, 100}, std::numeric_limits<int64_t>::max()));
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {590, 590}, id_offset(mpos {590, 590})));
    CHECK_THROWS(map->LoadRuntimeStaticItems(client->Hashes.to_hashed_string("ClientMissingMap"), dest_hex, id_offset(dest_hex)));
    CHECK(map->GetItems().size() == 2);

    // Unloading releases the ids at once, but the views stay on the map until the next teardown pass
    auto blocker {map->GetItem(blocker_id).hold_ref()};
    map->UnloadRuntimeStaticItems(ids);
    CHECK_FALSE(map->IsRuntimeStaticItem(blocker_id));
    CHECK_THROWS(map->UnloadRuntimeStaticItems(ids));
    CHECK(map->GetItem(blocker_id) == blocker);
    CHECK_FALSE(blocker->IsDestroying());
    CHECK(map->GetField(mpos {322, 259}).MoveBlocked);
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, dest_hex, id_offset(dest_hex)));

    // The pass destroys the views and releases the empty field blocks they covered
    client->ProcessDeferredTeardown();
    CHECK(blocker->IsDestroyed());
    CHECK_FALSE(map->GetItem(blocker_id));
    CHECK_FALSE(map->GetField(mpos {322, 259}).MoveBlocked);
    CHECK(map->GetField(mpos {322, 259}).Items.empty());

    // Loading again gives the same ids
    CHECK(map->LoadRuntimeStaticItems(content_pid, dest_hex, id_offset(dest_hex)) == ids);
    CHECK(map->GetItem(blocker_id));

    // An area of the source map lands with its first hex at dest_hex and must lie inside the source map
    vector<ident_t> area_ids {map->LoadRuntimeStaticItems(content_pid, mpos {100, 100}, mpos {20, 20}, msize {12, 12}, id_offset(mpos {100, 100}))};
    REQUIRE(area_ids.size() == 1);
    REQUIRE(map->GetItem(area_ids.front()));
    CHECK(area_ids.front() == ident_t {(int64_t {1} << 50) + 100100032});
    CHECK(map->GetItem(area_ids.front())->GetHex() == mpos {100, 100});
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {200, 200}, mpos {20, 20}, msize {13, 1}, id_offset(mpos {200, 200})));
    CHECK_THROWS(map->LoadRuntimeStaticItems(content_pid, mpos {200, 200}, mpos {32, 0}, msize {1, 1}, id_offset(mpos {200, 200})));
    map->UnloadRuntimeStaticItems(area_ids);
    client->ProcessDeferredTeardown();
    CHECK_FALSE(map->GetItem(area_ids.front()));

    // A request whose map is destroyed before the pass leaves the views to the map teardown
    vector<ident_t> pending_ids {map->LoadRuntimeStaticItems(content_pid, mpos {100, 100}, mpos {20, 20}, msize {12, 12}, id_offset(mpos {100, 100}))};
    REQUIRE(pending_ids.size() == 1);
    auto pending {map->GetItem(pending_ids.front()).hold_ref()};
    map->UnloadRuntimeStaticItems(pending_ids);

    map->DestroySelf();
    CHECK(pending->IsDestroyed());
    client->ProcessDeferredTeardown();
}

TEST_CASE("ClientMapConstructionFailureReleasesRenderTargets")
{
    auto settings {MakeClientLifetimeSettings()};
    BakerTests::OverrideSetting(settings.View.MapDirectDraw, false);
    BakerTests::OverrideSetting(settings.View.DisableIndoorMask, false);
    BakerTests::OverrideSetting(settings.View.DisableLighting, false);
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("InvalidLifetimeMap"), client->GetPropertyRegistrar("Map"))};
    proto->SetSize(msize {0, 0});
    size_t initial_targets {client->SprMngr.GetRtMngr().GetRenderTargetCount()};

    CHECK_THROWS_AS(safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, proto.as_ptr(), isize32 {320, 200}), VerificationException);
    CHECK_FALSE(client->GetEntity(ident_t {9001}));
    CHECK(client->SprMngr.GetRtMngr().GetRenderTargetCount() == initial_targets);
}

TEST_CASE("ClientItemRefreshKeepsAnimationWhenNewSpriteSetupFails")
{
    int32_t scenario {GENERATE(0, 1, 2, 3, 4)};
    bool mapper_mode {scenario >= 3};
    int32_t stage {scenario == 3 ? 4 : scenario == 4 ? 1 : scenario + 1};
    CAPTURE(scenario, stage, mapper_mode);
    class FaultSprite final : public Sprite
    {
    public:
        FaultSprite(ptr<SpriteManager> manager, ptr<int32_t> fail) :
            Sprite(manager, {2, 2}, {}),
            Fail {fail}
        {
        }

        auto FillData(ptr<RenderDrawBuffer> dbuf, const frect32& pos, const tuple<ucolor, ucolor>& colors) const -> size_t override
        {
            ignore_unused(dbuf, pos, colors);
            return 0;
        }

        void SetPhase(float32_t phase) override
        {
            ignore_unused(phase);
            if (*Fail == 1) {
                throw InvalidCallException("Sprite phase setup failed");
            }
        }

        void SetDirection(mdir dir) override
        {
            ignore_unused(dir);
            if (*Fail == 2) {
                throw InvalidCallException("Sprite direction setup failed");
            }
        }

        void Play(hstring anim_name, bool looped, bool reversed) override
        {
            ignore_unused(anim_name, looped, reversed);
            if (*Fail == 3) {
                throw InvalidCallException("Sprite playback setup failed");
            }
        }

        void Stop() override
        {
            if (*Fail == 4) {
                throw InvalidCallException("Sprite stop setup failed");
            }
        }

        ptr<int32_t> Fail;
    };

    class FaultSpriteFactory final : public SpriteFactory
    {
    public:
        FaultSpriteFactory(ptr<SpriteManager> manager, ptr<int32_t> fail) :
            Manager {manager},
            Fail {fail}
        {
        }
        auto GetExtensions() const -> vector<string> override { return {"phasefault"}; }
        auto LoadSprite(hstring path, AtlasType atlas_type) -> shared_ptr<Sprite> override
        {
            ignore_unused(path, atlas_type);
            return safe_alloc::make_shared<FaultSprite>(Manager, Fail);
        }

        ptr<SpriteManager> Manager;
        ptr<int32_t> Fail;
    };

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    int32_t fail {};
    client->ResMngr.RegisterSpriteFactory(safe_alloc::make_unique<FaultSpriteFactory>(&client->SprMngr, &fail));
    auto map_proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("RefreshFailureMap"), client->GetPropertyRegistrar("Map").as_ptr())};
    map_proto->SetSize(msize {32, 32});
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("RefreshFailureItem"), client->GetPropertyRegistrar("Item").as_ptr())};
    item_proto->SetPicMap(client->Hashes.to_hashed_string("Test.phasefault"));
    auto map {safe_alloc::make_refcounted<MapView>(client.as_ptr(), ident_t {9001}, map_proto.as_ptr(), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};
    if (mapper_mode) {
        map->EnableMapperMode();
    }

    auto item {safe_alloc::make_refcounted<ItemHexView>(map.as_ptr(), ident_t {}, item_proto.as_ptr())};
    auto destroy_item {scope_exit([&item]() noexcept { safe_call([&item] { item->DestroySelf(); }); })};
    item->Init();
    item->PlayAnim({}, true, false);
    auto original_weak {item->GetAnim()->weak_from_this()};

    if (stage == 3) {
        fail = 3;
        CHECK_THROWS_AS(item->PlayAnim({}, true, false), InvalidCallException);
        auto retained {original_weak.lock()};
        REQUIRE(retained);
        CHECK(item->GetAnim() == retained.as_ptr());
        CHECK(item->GetSprite() == retained.as_nptr());

        fail = 0;
        CHECK_NOTHROW(item->PlayAnim({}, true, false));
    }

    fail = stage;
    CHECK_THROWS_AS(item->RefreshAnim(), InvalidCallException);
    auto original {original_weak.lock()};
    REQUIRE(original);
    auto original_view {original.as_ptr()};
    auto original_nullable {original.as_nptr()};
    CHECK(item->GetAnim() == original_view);
    CHECK(item->GetSprite() == original_nullable);

    fail = 0;
    CHECK_NOTHROW(item->RefreshAnim());
    CHECK(item->GetAnim() != original_view);
    CHECK(item->GetSprite() == nptr<const Sprite> {item->GetAnim()});
}

TEST_CASE("ClientMapUnloadDropsPendingItemOwners")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto map_proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("PendingLifetimeMap"), client->GetPropertyRegistrar("Map"))};
    map_proto->SetSize(msize {32, 32});
    auto item_proto {safe_alloc::make_refcounted<ProtoItem>(client->Hashes.to_hashed_string("PendingLifetimeItem"), client->GetPropertyRegistrar("Item"))};
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, map_proto.as_ptr(), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    auto item {safe_alloc::make_refcounted<ItemHexView>(map, ident_t {}, item_proto.as_ptr())};
    map->RefreshItem(item, true);
    REQUIRE(item->GetRefCount() == 2);
    item->DestroySelf();
    CHECK(item->GetRefCount() == 2);
    map->DestroySelf();
    CHECK(item->GetRefCount() == 1);
}

TEST_CASE("ExpiredOneImageAtlasReleasesRenderTarget")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto atlas_mngr {client->SprMngr.GetAtlasMngr()};
    auto& rt_mngr {client->SprMngr.GetRtMngr()};
    size_t initial_targets {rt_mngr.GetRenderTargetCount()};

    for (uint32_t cycle {0}; cycle < 12; cycle++) {
        auto [atlas, allocation, pos] {atlas_mngr->FindAtlasPlace(AtlasType::OneImage, isize32 {16, 16})};
        ignore_unused(atlas, pos);
        CHECK(rt_mngr.GetRenderTargetCount() == initial_targets + 1);
    }
}

TEST_CASE("AtlasCleanupReleasesOnlyEmptyPages")
{
    auto settings {MakeClientLifetimeSettings()};
    RenderTargetManager rt_mngr {GetApp()->MainWindow.GetRender(), [] { }};
    TextureAtlasManager atlas_mngr {&settings, &rt_mngr};
    size_t initial_targets {rt_mngr.GetRenderTargetCount()};
    auto [atlas1, allocation1, pos1] {atlas_mngr.FindAtlasPlace(AtlasType::MapSprites, isize32 {16, 16})};
    auto [atlas2, allocation2, pos2] {atlas_mngr.FindAtlasPlace(AtlasType::MapSprites, isize32 {16, 16})};
    ignore_unused(pos1, pos2);
    unique_del_nptr<TextureAtlasLayout::Allocation> owner1 {static_cast<unique_del_nptr<TextureAtlasLayout::Allocation>>(std::move(allocation1))};
    unique_del_nptr<TextureAtlasLayout::Allocation> owner2 {static_cast<unique_del_nptr<TextureAtlasLayout::Allocation>>(std::move(allocation2))};
    REQUIRE(atlas1 == atlas2);
    CHECK(rt_mngr.GetRenderTargetCount() == initial_targets + 1);

    owner1 = nullptr;
    atlas_mngr.CleanupAtlases();
    CHECK(rt_mngr.GetRenderTargetCount() == initial_targets + 1);
    CHECK_FALSE(atlas2->GetLayout()->IsEmpty());

    owner2 = nullptr;
    atlas_mngr.CleanupAtlases();
    CHECK(rt_mngr.GetRenderTargetCount() == initial_targets);
    atlas_mngr.CleanupAtlases();
    CHECK(rt_mngr.GetRenderTargetCount() == initial_targets);
}

// Hidden: compare actual client-field access; timings are evidence, not a flaky pass/fail threshold
TEST_CASE("ClientMapFieldAccessCost", "[.]")
{
    vector<mpos> positions {};

    for (int16_t y {160}; y < 224; y++) {
        for (int16_t x {256}; x < 352; x++) {
            positions.emplace_back(x, y);
        }
    }

    auto compare {[&positions](size_t populated_stride, bool scattered, bool writing) {
        if (scattered) {
            for (size_t index {0}; index < positions.size(); index++) {
                positions[index] = mpos {numeric_cast<int16_t>(index * 137 % 1200), numeric_cast<int16_t>(index * 71 % 1200)};
            }
        }

        auto measure {[&](auto& grid, string_view name) {
            if (populated_stride != 0) {
                for (size_t index {0}; index < positions.size(); index += populated_stride) {
                    grid.GetCellForWriting(positions[index])->MoveBlocked = true;
                }
            }

            array<double, 7> samples {};
            uint64_t checksum {0};

            for (double& sample : samples) {
                auto started {std::chrono::steady_clock::now()};

                for (size_t iteration {0}; iteration < 128; iteration++) {
                    for (mpos pos : positions) {
                        if (writing) {
                            ptr<MapView::Field> field {grid.GetCellForWriting(pos)};
                            field->IsView = !field->IsView;
                            checksum += field->IsView;
                        }
                        else {
                            checksum += grid.GetCellForReading(pos).MoveBlocked;
                        }
                    }
                }

                sample = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
            }

            std::sort(samples.begin(), samples.end());
            WARN(strex("field access {} stride={} scattered={} writing={} median={:.3f} ms checksum={}", name, populated_stride, scattered, writing, samples[3], checksum).str());
            return checksum;
        }};

        uint64_t dense_checksum {0};
        {
            StaticTwoDimensionalGrid<MapView::Field, mpos, msize> dense {{1200, 1200}};
            dense_checksum = measure(dense, "dense");
        }

        {
            ChunkedTwoDimensionalGrid<MapView::Field, mpos, msize, GameSettings::CLIENT_MAP_CHUNK_SIDE> chunked {{1200, 1200}};
            CHECK(measure(chunked, "chunked") == dense_checksum);
        }

        {
            DynamicTwoDimensionalGrid<MapView::Field, mpos, msize> dynamic {{1200, 1200}};
            CHECK(measure(dynamic, "hash") == dense_checksum);
        }
    }};

    compare(1, false, false);
    compare(8, false, false);
    compare(0, false, false);
    compare(1, false, true);
    compare(8, true, false);
}

TEST_CASE("ClientCritterFinalizationDropsAttachmentIds", "[client][entity][attachments]")
{
    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings)};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoCritter proto {client->Hashes.to_hashed_string("LifetimeCritter"), client->GetPropertyRegistrar(CritterView::ENTITY_TYPE_NAME)};
    refcount_nptr<CritterView> master {safe_alloc::make_refcounted<CritterView>(client, ident_t {1001}, &proto)};
    auto peer {safe_alloc::make_refcounted<CritterView>(client, ident_t {1002}, &proto)};
    master->SetAttachedCritters(vector<ident_t> {peer->GetId()});

    std::atomic<size_t> native_reports {};
    auto previous_exception_callback {exceptions::get_callback()};
    exceptions::set_callback([&native_reports, previous_exception_callback](string_view message, const stack_trace::catched_data& trace, bool fatal) {
        native_reports.fetch_add(1, std::memory_order_relaxed);

        if (previous_exception_callback) {
            previous_exception_callback(message, trace, fatal);
        }
    });

    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    master->DestroySelf();
    CHECK(master->IsDestroyed());
    CHECK_FALSE(master->HasAttachedCritters());
    CHECK_FALSE(peer->IsDestroyed());
    master.reset();
    CHECK(native_reports.load(std::memory_order_relaxed) == 0);
    peer->DestroySelf();
}

TEST_CASE("ClientItemPrototypeFootprintRecachesOnBlockingChange")
{
    BakerTests::TestRig rig {};
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server_engine {rig.BakedFiles};
    BakerClientEngine client_engine {rig.BakedFiles};

    auto server_registrar {server_engine.GetPropertyRegistrar(server_engine.Hashes.to_hashed_string("Item"))};
    REQUIRE(static_cast<bool>(server_registrar));
    ProtoItem server_proto {server_engine.Hashes.to_hashed_string("FootprintLifetimeItem"), server_registrar};
    server_proto.SetPicMap(server_engine.Hashes.to_hashed_string("LifetimeSprite.png"));
    server_proto.SetShootThru(true);
    server_proto.SetLightThru(true);
    server_proto.SetMultihexLines(vector<uint8_t> {5, 1});
    server_proto.SetDrawMultihexLines(false);

    // Instances inherit the prototype contour, so no local unsynced geometry overrides are authored
    Properties server_item {server_registrar, server_proto.GetProperties()};
    Properties server_control {server_registrar, server_proto.GetProperties()};

    auto send_snapshot {[](const Properties& source) {
        auto stored_data {source.StoreData(false)};

        NetOutBuffer out {8};
        out.WritePropsData(*stored_data.Data, *stored_data.Sizes);

        NetInBuffer in {8};
        in.AddData(out.GetData());

        vector<vector<uint8_t>> chunks {};
        in.ReadPropsData(chunks);
        return chunks;
    }};

    auto footprint_chunks {send_snapshot(server_item)};
    auto control_chunks {send_snapshot(server_control)};

    vector<pair<string, function<void(ProtoItem&)>>> client_protos {};
    client_protos.emplace_back(string {"FootprintLifetimeItem"}, [&client_engine](ProtoItem& proto) {
        proto.SetPicMap(client_engine.Hashes.to_hashed_string("LifetimeSprite.png"));
        proto.SetShootThru(true);
        proto.SetLightThru(true);
        proto.SetMultihexLines(vector<uint8_t> {5, 1});
        proto.SetDrawMultihexLines(false);
    });

    auto proto_blob {BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(client_engine, client_engine.Hashes.to_hashed_string("Item"), client_protos)};
    vector<pair<string, vector<uint8_t>>> extra_resources {};
    extra_resources.emplace_back("FootprintItems.fopro-bin-client", std::move(proto_blob));

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra_resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    ProtoMap map_proto {client->Hashes.to_hashed_string("FootprintLifetimeMap"), client->GetPropertyRegistrar("Map")};
    map_proto.SetSize(msize {32, 32});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, make_ptr(&map_proto), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    auto item_a {map->AddReceivedItem(ident_t {5001}, client->Hashes.to_hashed_string("FootprintLifetimeItem"), mpos {16, 16}, mdir {}, footprint_chunks, false)};
    auto item_b {map->AddReceivedItem(ident_t {5002}, client->Hashes.to_hashed_string("FootprintLifetimeItem"), mpos {24, 24}, mdir {}, control_chunks, false)};

    // Direction 5 traces one NorthWest step from each anchor: A {(16,16),(16,15)}, B {(24,24),(24,23)}
    array<mpos, 2> footprint_a {mpos {16, 16}, mpos {16, 15}};
    array<mpos, 2> footprint_b {mpos {24, 24}, mpos {24, 23}};
    vector<uint8_t> expected_lines {5, 1};

    CHECK(item_a->GetMultihexLines() == expected_lines);
    CHECK(item_b->GetMultihexLines() == expected_lines);
    CHECK(item_a->GetMultihexMesh().empty());
    CHECK(item_b->GetMultihexMesh().empty());

    // Closed: every contour cell blocks movement while shoot and light pass through the transparent item
    for (auto hex : footprint_a) {
        CHECK(map->GetField(hex).MoveBlocked);
        CHECK_FALSE(map->GetField(hex).ShootBlocked);
        CHECK_FALSE(map->GetField(hex).LightBlocked);
    }

    for (auto hex : footprint_b) {
        CHECK(map->GetField(hex).MoveBlocked);
        CHECK_FALSE(map->GetField(hex).ShootBlocked);
        CHECK_FALSE(map->GetField(hex).LightBlocked);
    }

    CHECK_FALSE(map->GetField(mpos {16, 17}).MoveBlocked);
    CHECK_FALSE(map->GetField(mpos {24, 25}).MoveBlocked);

    const auto& extra_entries_a {map->GetField(mpos {16, 15}).MultihexItems};
    REQUIRE(extra_entries_a.size() == 1);
    CHECK(extra_entries_a.front().first == item_a);
    CHECK_FALSE(extra_entries_a.front().second);

    const auto& extra_entries_b {map->GetField(mpos {24, 23}).MultihexItems};
    REQUIRE(extra_entries_b.size() == 1);
    CHECK(extra_entries_b.front().first == item_b);
    CHECK_FALSE(extra_entries_b.front().second);

    // Opening runs the real NoBlock post-setter, which must refresh the whole contour and not just the anchor
    item_a->SetNoBlock(true);

    for (auto hex : footprint_a) {
        CHECK_FALSE(map->GetField(hex).MoveBlocked);
        CHECK_FALSE(map->GetField(hex).ShootBlocked);
        CHECK_FALSE(map->GetField(hex).LightBlocked);
    }

    for (auto hex : footprint_b) {
        CHECK(map->GetField(hex).MoveBlocked);
    }

    // Closing restores both A cells while the independent B control stays blocked
    item_a->SetNoBlock(false);

    for (auto hex : footprint_a) {
        CHECK(map->GetField(hex).MoveBlocked);
        CHECK_FALSE(map->GetField(hex).ShootBlocked);
        CHECK_FALSE(map->GetField(hex).LightBlocked);
    }

    for (auto hex : footprint_b) {
        CHECK(map->GetField(hex).MoveBlocked);
    }

    map->DestroySelf();
    CHECK(map->IsDestroyed());
    CHECK_FALSE(client->GetEntity(map->GetId()));
}

TEST_CASE("ClientMapGeometryFootprint")
{
    float32_t hex_step {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    // Geometry only: the item authors no MultihexLines, so the footprint comes from the sprite angle
    SpriteGeometryFileEntry geometry_entry {};
    geometry_entry.SourcePath = "Test/Bench.fofrm";
    geometry_entry.ResourcePath = "Test/Bench.fofrm";
    geometry_entry.Geometry.Box = {2.0f * hex_step, row_spacing, 20.0f};
    geometry_entry.Geometry.FootprintCoverage = 55;

    for (int16_t angle : {int16_t {0}, int16_t {60}}) {
        geometry_entry.Geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(geometry_entry.Geometry.Box, angle, geometry_entry.Geometry.FootprintCoverage));
    }

    string geometry_text {SpriteGeometryHelper::WriteFile({geometry_entry})};

    BakerTests::TestRig rig {};
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server_engine {rig.BakedFiles};
    BakerClientEngine client_engine {rig.BakedFiles};

    auto server_registrar {server_engine.GetPropertyRegistrar(server_engine.Hashes.to_hashed_string("Item"))};
    REQUIRE(static_cast<bool>(server_registrar));
    ProtoItem server_proto {server_engine.Hashes.to_hashed_string("GeometryFootprintItem"), server_registrar};
    server_proto.SetPicMap(server_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
    server_proto.SetShootThru(true);
    server_proto.SetLightThru(true);

    Properties server_item {server_registrar, server_proto.GetProperties()};
    auto stored_data {server_item.StoreData(false)};
    NetOutBuffer out {8};
    out.WritePropsData(*stored_data.Data, *stored_data.Sizes);

    NetInBuffer in {8};
    in.AddData(out.GetData());

    vector<vector<uint8_t>> chunks {};
    in.ReadPropsData(chunks);

    vector<pair<string, function<void(ProtoItem&)>>> client_protos {};
    client_protos.emplace_back(string {"GeometryFootprintItem"}, [&client_engine](ProtoItem& proto) {
        proto.SetPicMap(client_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
        proto.SetShootThru(true);
        proto.SetLightThru(true);
    });

    vector<pair<string, vector<uint8_t>>> extra_resources {};
    extra_resources.emplace_back("GeometryFootprintItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(client_engine, client_engine.Hashes.to_hashed_string("Item"), client_protos));
    extra_resources.emplace_back("Test/Bench.fofrm", BakerTests::MakeMultiDirectionBakedSprite({isize32 {4, 2}, isize32 {6, 3}}));
    extra_resources.emplace_back(strex("{}/Footprint.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), vector<uint8_t> {geometry_text.begin(), geometry_text.end()});

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra_resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    msize map_size {32, 32};
    ProtoMap map_proto {client->Hashes.to_hashed_string("GeometryFootprintMap"), client->GetPropertyRegistrar("Map")};
    map_proto.SetSize(map_size);
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9002}, make_ptr(&map_proto), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    mpos origin {16, 16};
    mpos east {origin};
    mpos south_east {origin};
    REQUIRE(GeometryHelper::MoveHexByDir(east, mdir(hdir::East), map_size));
    REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map_size));

    auto item {map->AddReceivedItem(ident_t {5101}, client->Hashes.to_hashed_string("GeometryFootprintItem"), origin, mdir(60), chunks, false)};
    CHECK(item->GetMultihexLines().empty());

    // The prototype faces 0, so only the received placement direction selects the footprint and the sprite angle
    CHECK(client->GetProtoItem(client->Hashes.to_hashed_string("GeometryFootprintItem"))->GetDir() == mdir {});
    CHECK(item->GetDir() == mdir(60));
    REQUIRE(item->GetSprite());
    CHECK(item->GetSprite()->GetSize() == isize32 {6, 3});

    const auto& south_east_field {map->GetField(south_east)};
    CHECK(std::ranges::find(south_east_field.Items, item) != south_east_field.Items.end());
    CHECK(south_east_field.MoveBlocked);

    // The item does not draw repeated sprites on footprint hexes, but still tracks them
    REQUIRE(south_east_field.MultihexItems.size() == 1);
    CHECK(south_east_field.MultihexItems.front().first == item);
    CHECK_FALSE(south_east_field.MultihexItems.front().second);

    CHECK(map->GetField(origin).MoveBlocked);
    CHECK_FALSE(map->GetField(east).MoveBlocked);
    CHECK(item->HasMultihexEntries());

    // A footprint hex outside the map is skipped, not an error
    mpos edge {origin};
    bool found_edge {false};

    for (mpos candidate : {mpos {16, 31}, mpos {31, 16}, mpos {0, 16}, mpos {16, 0}}) {
        mpos probe {candidate};

        if (!found_edge && !GeometryHelper::MoveHexByDir(probe, mdir(hdir::SouthEast), map_size)) {
            edge = candidate;
            found_edge = true;
        }
    }

    REQUIRE(found_edge);
    auto edge_item {map->AddReceivedItem(ident_t {5102}, client->Hashes.to_hashed_string("GeometryFootprintItem"), edge, mdir(60), chunks, false)};
    CHECK(map->GetField(edge).MoveBlocked);
    CHECK(std::ranges::find(map->GetField(edge).Items, edge_item) != map->GetField(edge).Items.end());

    if (auto edge_entries {edge_item->GetMultihexEntries()}) {
        CHECK(std::ranges::all_of(*edge_entries, [map_size](mpos hex) { return map_size.is_valid_pos(hex); }));
    }

    map->DestroySelf();
    CHECK(map->IsDestroyed());
}

TEST_CASE("ClientGameDistanceToFootprint")
{
    float32_t hex_step {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    // Geometry only: the item authors no MultihexLines, so the footprint comes from the sprite angle
    SpriteGeometryFileEntry geometry_entry {};
    geometry_entry.SourcePath = "Test/Bench.fofrm";
    geometry_entry.ResourcePath = "Test/Bench.fofrm";
    geometry_entry.Geometry.Box = {2.0f * hex_step, row_spacing, 20.0f};
    geometry_entry.Geometry.FootprintCoverage = 55;

    for (int16_t angle : {int16_t {0}, int16_t {60}}) {
        geometry_entry.Geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(geometry_entry.Geometry.Box, angle, geometry_entry.Geometry.FootprintCoverage));
    }

    string geometry_text {SpriteGeometryHelper::WriteFile({geometry_entry})};

    BakerTests::TestRig rig {};
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server_engine {rig.BakedFiles};
    BakerClientEngine client_engine {rig.BakedFiles};

    auto server_registrar {server_engine.GetPropertyRegistrar(server_engine.Hashes.to_hashed_string("Item"))};
    REQUIRE(static_cast<bool>(server_registrar));
    ProtoItem server_proto {server_engine.Hashes.to_hashed_string("DistanceFootprintItem"), server_registrar};
    server_proto.SetPicMap(server_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
    server_proto.SetShootThru(true);
    server_proto.SetLightThru(true);

    Properties server_item {server_registrar, server_proto.GetProperties()};
    auto stored_data {server_item.StoreData(false)};
    NetOutBuffer out {8};
    out.WritePropsData(*stored_data.Data, *stored_data.Sizes);

    NetInBuffer in {8};
    in.AddData(out.GetData());

    vector<vector<uint8_t>> chunks {};
    in.ReadPropsData(chunks);

    vector<pair<string, function<void(ProtoItem&)>>> client_protos {};
    client_protos.emplace_back(string {"DistanceFootprintItem"}, [&client_engine](ProtoItem& proto) {
        proto.SetPicMap(client_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
        proto.SetShootThru(true);
        proto.SetLightThru(true);
    });

    vector<pair<string, vector<uint8_t>>> extra_resources {};
    extra_resources.emplace_back("DistanceFootprintItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(client_engine, client_engine.Hashes.to_hashed_string("Item"), client_protos));
    extra_resources.emplace_back("Test/Bench.fofrm", BakerTests::MakeMultiDirectionBakedSprite({isize32 {4, 2}, isize32 {6, 3}}));
    extra_resources.emplace_back(strex("{}/Footprint.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), vector<uint8_t> {geometry_text.begin(), geometry_text.end()});

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra_resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    msize map_size {32, 32};
    ProtoMap map_proto {client->Hashes.to_hashed_string("DistanceFootprintMap"), client->GetPropertyRegistrar("Map")};
    map_proto.SetSize(map_size);
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9003}, make_ptr(&map_proto), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    auto neighbor {[map_size](mpos hex, hdir dir) -> mpos {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir(dir), map_size));
        return hex;
    }};

    hstring item_pid {client->Hashes.to_hashed_string("DistanceFootprintItem")};
    mpos origin {10, 16};
    mpos east {neighbor(origin, hdir::East)};
    mpos south_east {neighbor(origin, hdir::SouthEast)};
    mpos beyond_east {neighbor(east, hdir::East)};
    mpos two_beyond_east {neighbor(beyond_east, hdir::East)};
    mpos far_origin {neighbor(beyond_east, hdir::East)};
    mpos far_east {neighbor(far_origin, hdir::East)};

    auto item1 {map->AddReceivedItem(ident_t {5201}, item_pid, origin, mdir(0), chunks, false)};
    auto item2 {map->AddReceivedItem(ident_t {5202}, item_pid, far_origin, mdir(0), chunks, false)};

    SECTION("FootprintFollowsTheDirection")
    {
        CHECK(Client_Item_GetFootprintHexes(item1) == vector<mpos> {origin, east});
        CHECK(Client_Item_GetFootprintHexes(item2) == vector<mpos> {far_origin, far_east});

        auto proto {Common_Game_GetProtoItem(client, item_pid)};
        CHECK(Client_Map_GetItemFootprintHexes(map, proto, origin, mdir(60)) == vector<mpos> {origin, south_east});
        CHECK(Client_Map_GetItemFootprintHexes(map, proto, origin, mdir(0)) == vector<mpos> {origin, east});
        CHECK_THROWS_AS(Client_Map_GetItemFootprintHexes(map, proto, mpos {numeric_cast<mcoord_t>(map_size.width), 0}, mdir(0)), ScriptException);
    }

    SECTION("ItemToHexMeasuresFromTheNearestFootprintHex")
    {
        CHECK(Client_Game_GetDistance(client, item1, east) == 0);
        CHECK(Client_Game_GetDistance(client, east, item1) == 0);
        CHECK(Client_Game_GetDistance(client, item1, origin) == 0);
        CHECK(Client_Game_GetDistance(client, item1, beyond_east) == 1);
        CHECK(Client_Game_GetDistance(client, beyond_east, item1) == 1);
        CHECK(Client_Game_GetDistance(client, item1, two_beyond_east) == 2);
    }

    SECTION("ItemPairTakesTheMinimumOverBothFootprints")
    {
        vector<mpos> hexes1 {origin, east};
        vector<mpos> hexes2 {far_origin, far_east};
        int32_t expected {GeometryHelper::GetDistance(origin, far_origin)};

        for (mpos hex1 : hexes1) {
            for (mpos hex2 : hexes2) {
                expected = std::min(expected, GeometryHelper::GetDistance(hex1, hex2));
            }
        }

        CHECK(expected == GeometryHelper::GetDistance(east, far_origin));
        CHECK(expected < GeometryHelper::GetDistance(origin, far_origin));
        CHECK(Client_Game_GetDistance(client, item1, item2) == expected);
        CHECK(Client_Game_GetDistance(client, item2, item1) == expected);
        CHECK(Client_Game_GetDistance(client, item1, item1) == 0);
    }

    SECTION("ContactHexesOfAnItemPair")
    {
        mpos hex1 {};
        mpos hex2 {};

        int32_t value {Client_Game_GetContactHexes(client, item1, item2, hex1, hex2)};
        CHECK(value == Client_Game_GetDistance(client, item1, item2));
        CHECK(value > 0);
        CHECK(hex1 == east);
        CHECK(hex2 == far_origin);
        CHECK(GeometryHelper::GetDistance(hex1, hex2) == value);

        value = Client_Game_GetContactHexes(client, item2, item1, hex2, hex1);
        CHECK(value == Client_Game_GetDistance(client, item2, item1));
        CHECK(hex1 == east);
        CHECK(hex2 == far_origin);
        CHECK(GeometryHelper::GetDistance(hex1, hex2) == value);

        // The same item overlaps itself on its first footprint hex
        value = Client_Game_GetContactHexes(client, item1, item1, hex1, hex2);
        CHECK(value == 0);
        CHECK(hex1 == origin);
        CHECK(hex2 == origin);
    }

    SECTION("ContactHexesOfAnItemAndAHex")
    {
        vector<mpos> footprint {origin, east};
        mpos item_hex {};
        mpos hex {};

        for (mpos target : {origin, east, beyond_east, two_beyond_east}) {
            int32_t value {Client_Game_GetContactHexes(client, item1, target, item_hex, hex)};
            CHECK(value == Client_Game_GetDistance(client, item1, target));
            CHECK(std::ranges::find(footprint, item_hex) != footprint.end());
            CHECK(hex == target);
            CHECK(GeometryHelper::GetDistance(item_hex, hex) == value);

            if (value == 0) {
                CHECK(item_hex == hex);
            }

            value = Client_Game_GetContactHexes(client, target, item1, hex, item_hex);
            CHECK(value == Client_Game_GetDistance(client, target, item1));
            CHECK(std::ranges::find(footprint, item_hex) != footprint.end());
            CHECK(hex == target);
            CHECK(GeometryHelper::GetDistance(item_hex, hex) == value);
        }

        Client_Game_GetContactHexes(client, item1, two_beyond_east, item_hex, hex);
        CHECK(item_hex == east);

        // The distance accepts a hex outside the map, only the contact query refuses it
        mpos outside {numeric_cast<mcoord_t>(map_size.width + 2), origin.y};

        CHECK(Client_Game_GetDistance(client, item1, outside) == GeometryHelper::GetDistanceToHexes(outside, footprint));
        CHECK(Client_Game_GetDistance(client, outside, item1) == Client_Game_GetDistance(client, item1, outside));
        CHECK_THROWS_AS(Client_Game_GetContactHexes(client, item1, outside, item_hex, hex), ScriptException);
        CHECK_THROWS_AS(Client_Game_GetContactHexes(client, outside, item1, hex, item_hex), ScriptException);
    }

    SECTION("SpriteAnglesAndResolution")
    {
        hstring bench {client->Hashes.to_hashed_string("Test/Bench.fofrm")};
        hstring no_geometry {client->Hashes.to_hashed_string("Test/NoGeometry.fofrm")};

        CHECK(Common_Game_GetSpriteAngles(client, bench) == vector<int16_t> {0, 60});
        CHECK(Common_Game_ResolveSpriteAngle(client, bench, mdir(50)) == mdir(60));
        CHECK(Common_Game_GetSpriteAngles(client, no_geometry).empty());
        CHECK(Common_Game_ResolveSpriteAngle(client, no_geometry, mdir(50)) == mdir(50));
    }

    map->DestroySelf();
    CHECK(map->IsDestroyed());
}

TEST_CASE("ClientRefreshesFootprintOnPicMap")
{
    float32_t hex_step {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    // Geometry only: the item authors no MultihexLines, so the footprint comes from the sprite angle
    SpriteGeometryFileEntry geometry_entry {};
    geometry_entry.SourcePath = "Test/Bench.fofrm";
    geometry_entry.ResourcePath = "Test/Bench.fofrm";
    geometry_entry.Geometry.Box = {2.0f * hex_step, row_spacing, 20.0f};
    geometry_entry.Geometry.FootprintCoverage = 55;

    for (int16_t angle : {int16_t {0}, int16_t {60}}) {
        geometry_entry.Geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(geometry_entry.Geometry.Box, angle, geometry_entry.Geometry.FootprintCoverage));
    }

    string geometry_text {SpriteGeometryHelper::WriteFile({geometry_entry})};

    BakerTests::TestRig rig {};
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    rig.AddBakedFile("Metadata.fometa-server", metadata);
    rig.AddBakedFile("Metadata.fometa-client", metadata);

    BakerServerEngine server_engine {rig.BakedFiles};
    BakerClientEngine client_engine {rig.BakedFiles};

    auto server_registrar {server_engine.GetPropertyRegistrar(server_engine.Hashes.to_hashed_string("Item"))};
    REQUIRE(static_cast<bool>(server_registrar));
    ProtoItem server_proto {server_engine.Hashes.to_hashed_string("PicMapFootprintItem"), server_registrar};
    server_proto.SetPicMap(server_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
    server_proto.SetShootThru(true);
    server_proto.SetLightThru(true);

    Properties server_item {server_registrar, server_proto.GetProperties()};
    auto stored_data {server_item.StoreData(false)};
    NetOutBuffer out {8};
    out.WritePropsData(*stored_data.Data, *stored_data.Sizes);

    NetInBuffer in {8};
    in.AddData(out.GetData());

    vector<vector<uint8_t>> chunks {};
    in.ReadPropsData(chunks);

    vector<pair<string, function<void(ProtoItem&)>>> client_protos {};
    client_protos.emplace_back(string {"PicMapFootprintItem"}, [&client_engine](ProtoItem& proto) {
        proto.SetPicMap(client_engine.Hashes.to_hashed_string("Test/Bench.fofrm"));
        proto.SetShootThru(true);
        proto.SetLightThru(true);
    });

    vector<pair<string, vector<uint8_t>>> extra_resources {};
    extra_resources.emplace_back("PicMapFootprintItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(client_engine, client_engine.Hashes.to_hashed_string("Item"), client_protos));
    extra_resources.emplace_back("Test/Bench.fofrm", BakerTests::MakeMultiDirectionBakedSprite({isize32 {4, 2}, isize32 {6, 3}}));
    extra_resources.emplace_back(strex("{}/Footprint.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), vector<uint8_t> {geometry_text.begin(), geometry_text.end()});

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra_resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    msize map_size {32, 32};
    ProtoMap map_proto {client->Hashes.to_hashed_string("PicMapFootprintMap"), client->GetPropertyRegistrar("Map")};
    map_proto.SetSize(map_size);
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9003}, make_ptr(&map_proto), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    mpos origin {16, 16};
    mpos south_east {origin};
    REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map_size));

    hstring bench_pic {client->Hashes.to_hashed_string("Test/Bench.fofrm")};
    hstring plain_pic {client->Hashes.to_hashed_string("LifetimeSprite.png")};
    auto item {map->AddReceivedItem(ident_t {5201}, client->Hashes.to_hashed_string("PicMapFootprintItem"), origin, mdir(60), chunks, false)};
    REQUIRE(item->GetPicMap() == bench_pic);
    CHECK(item->GetMultihexLines().empty());
    CHECK(item->GetDir() == mdir(60));

    // The geometry sprite at 60 degrees covers the south-east neighbour
    CHECK(map->GetField(south_east).MoveBlocked);
    CHECK(std::ranges::find(map->GetField(south_east).Items, item) != map->GetField(south_east).Items.end());
    CHECK(item->HasMultihexEntries());

    // A sprite without geometry leaves only the origin, with no stale entries on the old footprint hexes
    item->SetPicMap(plain_pic);
    CHECK(map->GetField(origin).MoveBlocked);
    CHECK_FALSE(map->GetField(south_east).MoveBlocked);
    CHECK(std::ranges::find(map->GetField(south_east).Items, item) == map->GetField(south_east).Items.end());
    CHECK(map->GetField(south_east).MultihexItems.empty());
    CHECK_FALSE(item->HasMultihexEntries());
    CHECK(std::ranges::count(map->GetField(origin).Items, item) == 1);

    // Swapping back restores the geometry footprint
    item->SetPicMap(bench_pic);
    CHECK(map->GetField(origin).MoveBlocked);
    CHECK(map->GetField(south_east).MoveBlocked);
    CHECK(std::ranges::find(map->GetField(south_east).Items, item) != map->GetField(south_east).Items.end());
    REQUIRE(map->GetField(south_east).MultihexItems.size() == 1);
    CHECK(map->GetField(south_east).MultihexItems.front().first == item);
    CHECK(item->HasMultihexEntries());
    CHECK(std::ranges::count(map->GetField(origin).Items, item) == 1);

    map->DestroySelf();
    CHECK(map->IsDestroyed());
}

TEST_CASE("MapViewReplacesStubsOnceThePictureArrives")
{
    BakerTests::TestRig rig {};
    rig.AddBakedFile("Metadata.fometa-client", BakerTests::MakeEmptyMetadataBlob());
    BakerClientEngine proto_engine {rig.BakedFiles};

    vector<pair<string, function<void(ProtoItem&)>>> item_protos {};
    item_protos.emplace_back("LateItem", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string("Late.png")); });
    item_protos.emplace_back("PlainItem", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string("LifetimeSprite.png")); });
    item_protos.emplace_back("BareItem", [](ProtoItem&) { });
    item_protos.emplace_back("DamagedItem", [&proto_engine](ProtoItem& proto) { proto.SetPicMap(proto_engine.Hashes.to_hashed_string("Damaged.png")); });

    vector<pair<string, vector<uint8_t>>> extra_resources {};
    extra_resources.emplace_back("LateItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, proto_engine.Hashes.to_hashed_string("Item"), item_protos));

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra_resources))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};

    ProtoMap map_proto {client->Hashes.to_hashed_string("LateMap"), client->GetPropertyRegistrar("Map")};
    map_proto.SetSize(msize {32, 32});
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9004}, make_ptr(&map_proto), isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept { safe_call([&map] { map->DestroySelf(); }); })};

    auto add_item {[&](int64_t id, string_view pid) { return map->AddReceivedItem(ident_t {id}, client->Hashes.to_hashed_string(pid), mpos {16, 16}, mdir {}, {}, false); }};
    auto damaged {add_item(5300, "DamagedItem")};
    auto late {add_item(5301, "LateItem")};
    auto stopped {add_item(5302, "LateItem")};
    auto plain {add_item(5303, "PlainItem")};
    auto bare {add_item(5304, "BareItem")};
    auto placed {add_item(5305, "LateItem")};
    stopped->StopAnim();
    placed->SetAnimPhase(0.5f);
    placed->SetAnimDir(mdir {});

    CHECK(late->IsPictureMissing());
    CHECK(stopped->IsPictureMissing());
    CHECK_FALSE(plain->IsPictureMissing());
    // An item without a picture waits for nothing
    CHECK_FALSE(bare->IsPictureMissing());

    hstring late_picture {client->Hashes.to_hashed_string("Late.png")};
    hstring other_picture {client->Hashes.to_hashed_string("Other.png")};
    hstring damaged_picture {client->Hashes.to_hashed_string("Damaged.png")};
    auto late_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("LateSprites")};
    late_source->AddFile("Late.png", BakerTests::MakeMultiFrameBakedSprite(3, 10, 6, 120));
    late_source->AddFile("Damaged.png", vector<uint8_t> {1, 2, 3});
    client->Resources.AddCustomSource(std::move(late_source));
    client->ResMngr.ForgetFailedSprite("Late.png");
    client->ResMngr.ForgetFailedSprite("Damaged.png");

    CHECK_FALSE(map->ReplaceItemStubs({other_picture}));
    CHECK(late->IsPictureMissing());

    // The picture that cannot be loaded is met first and stops none of the others
    auto plain_sprite {plain->GetSprite()};
    auto damaged_sprite {damaged->GetSprite()};
    REQUIRE(map->ReplaceItemStubs({damaged_picture, late_picture, other_picture}));
    CHECK(damaged->IsPictureMissing());
    CHECK(damaged->GetSprite() == damaged_sprite);
    CHECK_FALSE(late->IsPictureMissing());
    CHECK(late->GetSprite()->GetSize() == isize32 {10, 6});
    CHECK(plain->GetSprite() == plain_sprite);

    // It starts as if the picture had been there from the beginning, unless a script has decided otherwise
    CHECK(late->GetAnim()->IsPlaying());
    CHECK_FALSE(stopped->GetAnim()->IsPlaying());
    CHECK(placed->GetAnim()->IsPlaying());
    CHECK(is_float_equal(placed->GetAnim()->GetPhase(), 0.5f));
    CHECK_FALSE(map->ReplaceItemStubs({late_picture}));

    // A client that is sent sprites names each absent one once, however many times it is asked for
    client->ResMngr.ExpectLateSprites();
    CHECK_FALSE(client->ResMngr.LoadSprite("Absent.png", AtlasType::MapSprites));
    CHECK_FALSE(client->ResMngr.LoadSprite("Absent.png", AtlasType::MapSprites));
    CHECK(client->ResMngr.TakeLateSprites() == vector<hstring> {client->Hashes.to_hashed_string("Absent.png")});
    CHECK(client->ResMngr.TakeLateSprites().empty());
}

TEST_CASE("ClientStaticItemKeepsAuthoredDir")
{
    float32_t hex_step {numeric_cast<float32_t>(GameSettings::MAP_HEX_WIDTH)};
    float32_t row_spacing {numeric_cast<float32_t>(GameSettings::MAP_HEX_LINE_HEIGHT) / std::sin(GameSettings::MAP_CAMERA_ANGLE * DEG_TO_RAD_FLOAT)};

    SpriteGeometryFileEntry geometry_entry {};
    geometry_entry.SourcePath = "Test/Bench.fofrm";
    geometry_entry.ResourcePath = "Test/Bench.fofrm";
    geometry_entry.Geometry.Box = {2.0f * hex_step, row_spacing, 20.0f};
    geometry_entry.Geometry.FootprintCoverage = 55;

    for (int16_t angle : {int16_t {0}, int16_t {60}}) {
        geometry_entry.Geometry.Angles.emplace_back(SpriteGeometryHelper::ComputeAngle(geometry_entry.Geometry.Box, angle, geometry_entry.Geometry.FootprintCoverage));
    }

    string geometry_text {SpriteGeometryHelper::WriteFile({geometry_entry})};

    // The baked static record stores every property of the item, including the authored direction that differs from the prototype
    vector<uint8_t> metadata {BakerTests::MakeEmptyMetadataBlob()};
    auto compiler_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("ClientStaticDirProtos")};
    compiler_source->AddFile("Metadata.fometa-client", metadata);
    FileSystem compiler_resources {};
    compiler_resources.AddCustomSource(std::move(compiler_source));
    BakerClientEngine proto_engine {compiler_resources};

    hstring item_type {proto_engine.Hashes.to_hashed_string("Item")};
    hstring map_type {proto_engine.Hashes.to_hashed_string("Map")};
    hstring static_pid {proto_engine.Hashes.to_hashed_string("StaticDirItem")};
    hstring bench_pic {proto_engine.Hashes.to_hashed_string("Test/Bench.fofrm")};

    vector<pair<string, function<void(ProtoItem&)>>> item_protos {};
    item_protos.emplace_back("StaticDirItem", [bench_pic](ProtoItem& proto) {
        proto.SetPicMap(bench_pic);
        proto.SetStatic(true);
        proto.SetNoBlock(false);
        proto.SetShootThru(true);
        proto.SetLightThru(true);
    });
    vector<pair<string, function<void(ProtoMap&)>>> map_protos {};
    map_protos.emplace_back("StaticDirMap", [](ProtoMap& proto) { proto.SetSize(msize {32, 32}); });

    auto item_registrar {proto_engine.GetPropertyRegistrar(item_type)};
    REQUIRE(static_cast<bool>(item_registrar));
    vector<uint8_t> content_map {};
    {
        data_writer writer {content_map};
        writer.write<uint32_t>(BAKED_MAP_FILE_MAGIC);
        writer.write<uint32_t>(BAKED_MAP_FILE_VERSION);
        writer.write<uint32_t>(uint32_t {1});
        writer.write<uint32_t>(numeric_cast<uint32_t>(static_pid.as_str().length()));
        writer.write_string_bytes(static_pid.as_str());
        writer.write<uint32_t>(uint32_t {1});

        Properties props {item_registrar};
        props.SetValue<hstring>(item_registrar->FindProperty("PicMap"), bench_pic);
        props.SetValue<bool>(item_registrar->FindProperty("Static"), true);
        props.SetValue<bool>(item_registrar->FindProperty("NoBlock"), false);
        props.SetValue<bool>(item_registrar->FindProperty("ShootThru"), true);
        props.SetValue<bool>(item_registrar->FindProperty("LightThru"), true);
        props.SetValue<ItemOwnership>(item_registrar->FindProperty("Ownership"), ItemOwnership::MapHex);
        props.SetValue<mpos>(item_registrar->FindProperty("Hex"), mpos {16, 16});
        props.SetValue<mdir>(item_registrar->FindProperty("Dir"), mdir(60));
        vector<uint8_t> props_data {};
        set<hstring> str_hashes {};
        props.StoreAllData(props_data, str_hashes);
        writer.write<ident_t::underlying_type>(int64_t {61});
        writer.write<hstring::hash_t>(static_pid.as_hash());
        writer.write<uint32_t>(numeric_cast<uint32_t>(props_data.size()));
        writer.write_bytes({props_data.data(), props_data.size()});
    }

    vector<pair<string, vector<uint8_t>>> extra {};
    extra.emplace_back("StaticDirItems.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoItem>(proto_engine, item_type, item_protos));
    extra.emplace_back("StaticDirMap.fopro-bin-client", BakerTests::MakeMultiProtoResourceBlob<ProtoMap>(proto_engine, map_type, map_protos));
    extra.emplace_back("StaticDirMap.fomap-bin-client", std::move(content_map));
    extra.emplace_back("Test/Bench.fofrm", BakerTests::MakeMultiDirectionBakedSprite({isize32 {4, 2}, isize32 {6, 3}}));
    extra.emplace_back(strex("{}/Footprint.foinfo", SPRITE_GEOMETRY_DIRECTORY).str(), vector<uint8_t> {geometry_text.begin(), geometry_text.end()});

    auto settings {MakeClientLifetimeSettings()};
    auto client {MakeClientLifetimeEngine(settings, std::move(extra))};
    auto shutdown {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
    auto proto {safe_alloc::make_refcounted<ProtoMap>(client->Hashes.to_hashed_string("StaticDirHost"), client->GetPropertyRegistrar("Map"))};
    msize map_size {64, 64};
    proto->SetSize(map_size);
    auto map {safe_alloc::make_refcounted<MapView>(client, ident_t {9004}, proto, isize32 {320, 200})};
    auto destroy_map {scope_exit([&map]() noexcept {
        safe_call([&map] {
            if (!map->IsDestroyed()) {
                map->DestroySelf();
            }
        });
    })};

    // The content is placed with its first hex at the destination, so the item lands at 16 + 16 on both axes
    mpos dest_hex {16, 16};
    mpos origin {32, 32};
    mpos south_east {origin};
    REQUIRE(GeometryHelper::MoveHexByDir(south_east, mdir(hdir::SouthEast), map_size));

    int64_t id_offset {(int64_t {1} << 50) + int64_t {dest_hex.x} * 1000000 + int64_t {dest_hex.y} * 1000};
    vector<ident_t> ids {map->LoadRuntimeStaticItems(client->Hashes.to_hashed_string("StaticDirMap"), dest_hex, id_offset)};
    REQUIRE(ids.size() == 1);
    auto item {map->GetItem(ids.front())};
    REQUIRE(item);
    CHECK(item->GetHex() == origin);

    CHECK(client->GetProtoItem(static_pid)->GetDir() == mdir {});
    CHECK(item->GetDir() == mdir(60));
    REQUIRE(item->GetSprite());
    CHECK(item->GetSprite()->GetSize() == isize32 {6, 3});
    CHECK(map->GetField(origin).MoveBlocked);
    CHECK(map->GetField(south_east).MoveBlocked);
    CHECK(std::ranges::find(map->GetField(south_east).Items, item) != map->GetField(south_east).Items.end());

    map->DestroySelf();
    CHECK(map->IsDestroyed());
}

FO_END_NAMESPACE
