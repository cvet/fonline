// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Client-Agent.h"

#include "Application.h"
#include "Client.h"
#include "CritterHexView.h"
#include "DefaultSprites.h"
#include "ImageWriter.h"
#include "ItemHexView.h"
#include "MapView.h"
#include "ModelInstance.h"

#if FO_HAVE_AGENT_CLIENT

FO_BEGIN_NAMESPACE

// A capture travels inline as base64 inside one protocol line, which the host caps at a megabyte
static constexpr size_t AGENT_MAX_INLINE_CAPTURE_BYTES {600 * 1024};
static constexpr int32_t AGENT_DEFAULT_CAPTURE_SIDE {1024};
static constexpr size_t AGENT_MAX_INPUT_EVENTS {64};
static constexpr string_view AGENT_CAPTURE_SCHEMA {R"({"type":"object","properties":{"maxSide":{"type":"integer","minimum":0,"maximum":16384},"path":{"type":"string"}},"additionalProperties":false})"};
static constexpr string_view AGENT_WINDOW_SET_SCHEMA {R"({"type":"object","properties":{"width":{"type":"integer","minimum":1},"height":{"type":"integer","minimum":1},"x":{"type":"integer"},"y":{"type":"integer"},"fullscreen":{"type":"boolean"},"minimize":{"type":"boolean"}},"additionalProperties":false})"};
static constexpr string_view AGENT_INPUT_SCHEMA {R"({"type":"object","properties":{"events":{"type":"array","items":{"type":"object","properties":{"type":{"type":"string","enum":["mouseMove","mouseDown","mouseUp","click","wheel","keyDown","keyUp","key","text"]},"x":{"type":"integer"},"y":{"type":"integer"},"button":{"type":"string","enum":["left","right","middle"]},"delta":{"type":"integer"},"key":{"type":"string"},"text":{"type":"string"}},"required":["type"],"additionalProperties":false}}},"required":["events"],"additionalProperties":false})"};

struct ScenePlacement
{
    ident_t Id {};
    ident_t Master {};
    optional<uint8_t> Seat {};
    vector<size_t> Riders {};
    vector<uint8_t> Seats {};
    ClientEngine::SceneMountInfo Mount {};
};

static auto BuildClientStateJson(ptr<ClientEngine> client) -> string;
static auto BuildWindowJson(ptr<const IAppWindow> window) -> nlohmann::json;
static auto CaptureScreenJson(ptr<ClientEngine> client, const AgentCall& call, nptr<const RenderTexture> source) -> AgentToolResult;
static auto CreateScene(ptr<ClientEngine> client, const nlohmann::json& args, vector<AgentSceneMount>& mounts) -> refcount_ptr<MapView>;
static void AddSceneCritter(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& row, ScenePlacement& placement);
static void ApplyScenePose(ptr<ClientEngine> client, ptr<CritterHexView> cr, const nlohmann::json& row);
static void AddSceneItem(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& row);
static auto SceneHex(const nlohmann::json& point, msize size) -> mpos;
static auto SceneOffset(const nlohmann::json& offset) -> ipos16;
static auto SceneInteger(const nlohmann::json& value, int32_t minimum, int32_t maximum) -> int32_t;
static auto SetWindowJson(ptr<IAppWindow> window, const AgentCall& call) -> AgentToolResult;
static auto ParseInputEvents(ptr<ClientEngine> client, const AgentCall& call, vector<InputEvent>& events) -> string;
static auto IsSafeRelativePath(string_view path) -> bool;
static auto EncodeBase64(const_span<uint8_t> data) -> string;
static auto MakeFailure(string_view error) -> AgentToolResult;
static auto MakeSuccess(const nlohmann::json& result) -> AgentToolResult;

void ClientEngine::CreateAgentHost(string_view app_role, AgentScope build_scope_cap)
{
    FO_TRACE_ZONE(Engine);

    if (!Settings->Agent.Enabled) {
        return;
    }

    _agentRole = string {app_role};
    _agentHost = safe_alloc::make_unique<AgentHost>(build_scope_cap);

    // An embedded client shares the server process, so quitting belongs to the server host
    function<void()> quit {};

    if (Settings->Agent.EmbeddedIndex == 0) {
        quit = [] { GetApp()->RequestQuit(); };
    }

    RegisterAgentAppTools(*_agentHost, Settings, AgentScope::Control, std::move(quit));

    AgentToolDesc capture {};
    capture.Name = "frontend.capture";
    capture.Title = "Capture screen";
    capture.Description = "Last complete frame of the scene render target (the preview in viewers, without the ImGui panels) as PNG, averaged down to maxSide (default 1024, 0 keeps the full size); inline as base64, or written to path under Common.UserWritablePath";
    capture.Group = "frontend";
    capture.InputSchemaJson = AGENT_CAPTURE_SCHEMA;
    capture.Scope = AgentScope::Observe;
    capture.Execution = AgentExecution::MainLoop;
    capture.ReadOnly = true;
    _agentHost->RegisterTool(std::move(capture), [this](const AgentCall& call) -> optional<AgentToolResult> {
        if (!_agentCaptureSource) {
            return CaptureScreenJson(this, call, nullptr);
        }

        // Viewers draw their preview into their own target, which ImGui composes into the window
        auto source {_agentCaptureSource()};

        if (!source) {
            return MakeFailure("The viewer has not drawn a preview frame yet");
        }

        return CaptureScreenJson(this, call, source);
    });

    AgentToolDesc window {};
    window.Name = "frontend.window";
    window.Title = "Window state";
    window.Description = "Size, screen size, position, focus and fullscreen state of the application window";
    window.Group = "frontend";
    window.Scope = AgentScope::Observe;
    window.Execution = AgentExecution::MainLoop;
    window.ReadOnly = true;
    window.Idempotent = true;
    _agentHost->RegisterTool(std::move(window), [this](const AgentCall&) -> optional<AgentToolResult> { return MakeSuccess(BuildWindowJson(SprMngr.GetWindow())); });

    AgentToolDesc window_set {};
    window_set.Name = "frontend.window_set";
    window_set.Title = "Change window";
    window_set.Description = "Resizes (width and height together), moves, switches fullscreen or minimizes the application window and returns its new state";
    window_set.Group = "frontend";
    window_set.InputSchemaJson = AGENT_WINDOW_SET_SCHEMA;
    window_set.Scope = AgentScope::Control;
    window_set.Execution = AgentExecution::MainLoop;
    window_set.Idempotent = true;

    if (IsAgentScopeSubset(window_set.Scope, build_scope_cap)) {
        _agentHost->RegisterTool(std::move(window_set), [this](const AgentCall& call) -> optional<AgentToolResult> { return SetWindowJson(SprMngr.GetWindow(), call); });
    }
}

void ClientEngine::RegisterClientAgentTools(bool with_input)
{
    FO_TRACE_ZONE(Engine);

    if (!_agentHost) {
        return;
    }

    AgentToolDesc state {};
    state.Name = "client.state";
    state.Title = "Client state";
    state.Description = "Connection, current map, chosen critter and screen of this client";
    state.Group = "client";
    state.Scope = AgentScope::Observe;
    state.Execution = AgentExecution::MainLoop;
    state.ReadOnly = true;
    state.Idempotent = true;
    _agentHost->RegisterTool(std::move(state), [this](const AgentCall&) -> optional<AgentToolResult> { return AgentToolResult {.Success = true, .ResultJson = BuildClientStateJson(this), .Error = {}}; });

    if (_agentRole == "Client" && Settings->Agent.EmbeddedIndex == 0 && Settings->ClientNetwork.RequireInterthreadTransport && IsAgentScopeSubset(AgentScope::Develop, _agentHost->GetBuildScopeCap())) {
        AgentToolDesc render {};
        render.Name = "client.render_scene";
        render.Title = "Render an offline scene";
        render.Description = "Render a detached snapshot of a baked map with a fixed camera and animation poses. Writes scene-<frame>.png in the client writable directory.";
        render.Group = "client";
        render.InputSchemaJson = R"({"type":"object","properties":{"frame":{"type":"integer","minimum":0},"scene":{"type":"object"}},"required":["frame","scene"],"additionalProperties":false})";
        render.Scope = AgentScope::Develop;
        render.Execution = AgentExecution::MainLoop;

        _agentHost->RegisterTool(std::move(render), [this](const AgentCall& call) -> optional<AgentToolResult> {
            if (_connectionRequest || _conn.IsConnected() || _conn.IsConnecting() || _curPlayer || _curMap || _curLocation || _departedMap) {
                return MakeFailure("Scene rendering requires a disconnected standalone client");
            }

            if (Settings->Render.NullRenderer) {
                return MakeFailure("The null renderer draws no frames to capture");
            }

            nlohmann::json args {};
            args = nlohmann::json::parse(call.ArgumentsJson);
            int32_t frame {SceneInteger(args.at("frame"), 0, 999999)};

            try {
                vector<AgentSceneMount> mounts {};
                auto scene {CreateScene(this, args.at("scene"), mounts)};
                auto release_scene {scope_exit([&]() noexcept { safe_call([&] { scene->DestroySelf(); }); })};

                // Draw and read back in the same main-loop call, before the next interface pass can replace the frame
                auto abort_on_fail {scope_fail([this]() noexcept {
                    SprMngr.AbortScene();
                    ReleaseAbandonedOffscreenSurfaces();
                })};

                EffectMngr.UpdateEffects(GameTime);
                SprMngr.BeginScene();
                CanDrawInScripts = true;
                auto restore_draw_scope {scope_exit([this]() noexcept { CanDrawInScripts = false; })};

                scene->DrawMap();
                ReleaseAbandonedOffscreenSurfaces();
                SprMngr.EndScene();
                abort_on_fail.release();

                int32_t sampled_mounts {VerifyAgentSceneMounts(scene, mounts)};
                isize32 size {};
                vector<ucolor> pixels {CaptureScreen(0, size)};
                string path {fs::make_writable_path(Settings->Common.UserWritablePath, strex("scene-{}.png", frame).str())};
                ImageWriter::WritePng(path, size, pixels);

                nlohmann::json result {{"frame", frame}, {"width", size.width}, {"height", size.height}, {"path", path}, {"sampledMounts", sampled_mounts}};

                for (const auto& row : args.at("scene").at("critters")) {
                    if (row.contains("moveDir")) {
                        result["sampledMoveDir"] = true;
                    }

                    if (row.contains("visualLayers") || row.contains("visualStyle")) {
                        result["sampledAppearance"] = true;
                    }
                }

                return MakeSuccess(result);
            }
            catch (const SceneAppearanceException& ex) {
                return MakeFailure(ex.what());
            }
        });
    }

    if (!with_input || !IsAgentScopeSubset(AgentScope::Control, _agentHost->GetBuildScopeCap())) {
        return;
    }

    // Events reach the client's own input processing directly, so they work in background and embedded windows alike
    AgentToolDesc input {};
    input.Name = "frontend.input";
    input.Title = "Input events";
    input.Description = "Feeds up to 64 mouse and keyboard events in order to the client's input processing: mouseMove, mouseDown, mouseUp, click (x, y, button), wheel (delta), keyDown, keyUp, key (KeyCode name) and text";
    input.Group = "frontend";
    input.InputSchemaJson = AGENT_INPUT_SCHEMA;
    input.Scope = AgentScope::Control;
    input.Execution = AgentExecution::MainLoop;

    _agentHost->RegisterTool(std::move(input), [this](const AgentCall& call) -> optional<AgentToolResult> {
        vector<InputEvent> events {};
        string error {ParseInputEvents(this, call, events)};

        if (!error.empty()) {
            return MakeFailure(error);
        }

        // A player selects an embedded client before using it; an unselected one drops its focus and held input every frame
        if (auto child_window {GetApp()->FindChildWindow(SprMngr.GetWindow())}) {
            GetApp()->SetActiveWindow(child_window);
        }

        for (const InputEvent& ev : events) {
            ProcessInputEvent(ev);
        }

        nlohmann::json result {};
        result["applied"] = events.size();
        result["mouse"] = {{"x", MousePos.x}, {"y", MousePos.y}};

        return MakeSuccess(result);
    });
}

void ClientEngine::StartAgentHost()
{
    FO_TRACE_ZONE(Engine);

    if (!_agentHost) {
        return;
    }

    _agentHost->Start(MakeAgentHostConfig(*Settings, _agentRole, Settings->Common.GameName));

    logging::write("Agent host of {} listens on {}:{}", _agentRole, Settings->Agent.Host, _agentHost->GetPort());
}

#if FO_HAVE_AGENT_VIEWERS
void ClientEngine::StartViewerAgentHost(const function<void(AgentHost&)>& register_tools, function<nptr<const RenderTexture>()> capture_source)
{
    FO_TRACE_ZONE(Engine);

    FO_VERIFY_AND_THROW(!_agentHost, "Agent host is already created");
    FO_VERIFY_AND_THROW(capture_source, "Viewer capture source is empty");

    _agentCaptureSource = std::move(capture_source);

    CreateAgentHost("Viewers", static_cast<AgentScope>(FO_AGENT_VIEWERS_SCOPES));

    if (!_agentHost) {
        return;
    }

    register_tools(*_agentHost);
    StartAgentHost();
    _agentHost->SetReady(true, "Viewer is running");
}
#endif

static auto BuildClientStateJson(ptr<ClientEngine> client) -> string
{
    isize32 screen_size {client->SprMngr.GetScreenSize()};

    nlohmann::json state {};
    state["connected"] = client->IsConnected();
    state["connecting"] = client->IsConnecting();
    state["fps"] = client->GameTime.GetFramesPerSecond();
    state["screen"] = {{"width", screen_size.width}, {"height", screen_size.height}};

    if (auto map {client->GetCurMap()}) {
        state["map"] = {{"id", map->GetId().underlying_value()}, {"proto", map->GetProtoId().as_str()}};
    }
    else {
        state["map"] = nullptr;
    }

    if (auto chosen {client->GetChosen()}) {
        nlohmann::json chosen_json {};
        chosen_json["id"] = chosen->GetId().underlying_value();
        chosen_json["name"] = chosen->GetName();

        if (auto hex_chosen {client->GetMapChosen()}) {
            mpos hex {hex_chosen->GetHex()};
            chosen_json["hex"] = {{"x", hex.x}, {"y", hex.y}};
        }

        state["chosen"] = std::move(chosen_json);
    }
    else {
        state["chosen"] = nullptr;
    }

    return string {state.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)};
}

static auto BuildWindowJson(ptr<const IAppWindow> window) -> nlohmann::json
{
    isize32 size {window->GetSize()};
    isize32 screen_size {window->GetScreenSize()};
    ipos32 position {window->GetPosition()};

    nlohmann::json result {};
    result["size"] = {{"width", size.width}, {"height", size.height}};
    result["screenSize"] = {{"width", screen_size.width}, {"height", screen_size.height}};
    result["position"] = {{"x", position.x}, {"y", position.y}};
    result["focused"] = window->IsFocused();
    result["fullscreen"] = window->IsFullscreen();
    result["virtual"] = window->IsVirtual();

    return result;
}

static auto CaptureScreenJson(ptr<ClientEngine> client, const AgentCall& call, nptr<const RenderTexture> source) -> AgentToolResult
{
    nlohmann::json args {};
    args = nlohmann::json::parse(call.ArgumentsJson.empty() ? string_view {"{}"} : string_view {call.ArgumentsJson});
    int32_t max_side {args.value("maxSide", AGENT_DEFAULT_CAPTURE_SIDE)};
    string path {args.value("path", string {})};

    if (!path.empty() && (!IsSafeRelativePath(path) || !string_view {strex(path).lower().str()}.ends_with(".png"))) {
        return MakeFailure("Capture path must be a relative .png path without parent references");
    }

    // The null renderer keeps blank targets, so a capture would pass a blank image off as a frame
    if (client->Settings->Render.NullRenderer) {
        return MakeFailure("The null renderer draws no frames to capture");
    }

    isize32 size {};
    vector<ucolor> pixels {source ? client->CaptureTexture(source.as_ptr(), max_side, size) : client->CaptureScreen(max_side, size)};

    nlohmann::json result {};
    result["width"] = size.width;
    result["height"] = size.height;

    if (!path.empty()) {
        string full_path {fs::make_writable_path(client->Settings->Common.UserWritablePath, strex(path).format_path())};
        string dir {strex(full_path).extract_dir().str()};

        if (!dir.empty() && !fs::create_directories(dir)) {
            return MakeFailure(strex("Can't create the capture directory {}", dir).str());
        }

        ImageWriter::WritePng(full_path, size, pixels);
        result["path"] = full_path;

        return MakeSuccess(result);
    }

    vector<uint8_t> png {ImageWriter::EncodeCompactPng(size, pixels)};

    if (png.size() > AGENT_MAX_INLINE_CAPTURE_BYTES) {
        return MakeFailure(strex("Capture of {}x{} is {} bytes, above the inline limit of {}; pass a smaller maxSide or a path", size.width, size.height, png.size(), AGENT_MAX_INLINE_CAPTURE_BYTES).str());
    }

    result["mimeType"] = "image/png";
    result["dataBase64"] = EncodeBase64(png);

    return MakeSuccess(result);
}

static auto CreateScene(ptr<ClientEngine> client, const nlohmann::json& args, vector<AgentSceneMount>& mounts) -> refcount_ptr<MapView>
{
    FO_TRACE_ZONE(Map);

    auto proto {client->GetProtoMap(client->Hashes.to_hashed_string(args.at("proto").get<string>()))};
    FO_VERIFY_AND_THROW(proto, "Unknown scene map prototype");
    FO_VERIFY_AND_THROW(args.at("removed").is_array() && args.at("items").is_array() && args.at("critters").is_array(), "Invalid scene collections");

    vector<ident_t> removed {};

    for (const auto& entry : args.at("removed")) {
        FO_VERIFY_AND_THROW(entry.is_number_unsigned(), "Invalid removed static id");
        removed.emplace_back(numeric_cast<ident_t::underlying_type>(entry.get<uint64_t>()));
    }

    auto scene {safe_alloc::make_refcounted<MapView>(client, ident_t {}, proto, client->SprMngr.GetScreenSize())};
    auto destroy_on_fail {scope_fail([&]() noexcept { safe_call([&] { scene->DestroySelf(); }); })};

    // Use local entity ids and creation methods. Never assign this view to the client's current map
    scene->EnableMapperMode();
    scene->SetShowMapperOverlay(false);
    scene->SetShowMapperHiddenSprites(false);
    scene->SetVisibleLayers(exclude_enum(MapLayers::All, MapLayers::Roof));
    scene->SetRemovedStaticItemIds(removed);
    scene->StartStaticDataLoading();
    bool loaded {scene->ContinueStaticDataLoading(std::nullopt)};
    FO_VERIFY_AND_THROW(loaded, "Incomplete static scene load");

    if (args.contains("lighting")) {
        const auto& lighting {args.at("lighting")};
        const auto& map_light {lighting.at("map")};
        const auto& global_light {lighting.at("global")};
        auto color {[](const nlohmann::json& values) -> ucolor {
            FO_VERIFY_AND_THROW(values.is_array() && values.size() == 4, "Invalid scene lighting");
            uint8_t red {numeric_cast<uint8_t>(SceneInteger(values.at(0), 0, 255))};
            uint8_t green {numeric_cast<uint8_t>(SceneInteger(values.at(1), 0, 255))};
            uint8_t blue {numeric_cast<uint8_t>(SceneInteger(values.at(2), 0, 255))};
            return ucolor {red, green, blue, 255};
        }};

        ucolor map_color {color(map_light)};
        ucolor global_color {color(global_light)};
        scene->SetDayColors(map_color, SceneInteger(map_light.at(3), 0, 100), global_color, SceneInteger(global_light.at(3), 0, 100));
    }

    for (const auto& row : args.at("items")) {
        AddSceneItem(client, scene, row);
    }

    auto placements {PopulateAgentSceneCritters(client, scene, args.at("critters"))};

    int32_t zoom {SceneInteger(args.at("zoom"), 600, 5000)};
    scene->InstantZoom(numeric_cast<float32_t>(zoom) / 1000.0f, {0.5f, 0.5f});
    scene->InstantScrollTo(SceneHex(args.at("center"), scene->GetSize()));
    scene->RebuildMap();

    mounts = std::move(placements);
    return scene;
}

auto PopulateAgentSceneCritters(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& rows) -> vector<AgentSceneMount>
{
    FO_VERIFY_AND_THROW(rows.is_array(), "Invalid scene actors");

    bool has_mounts {};

    for (const auto& row : rows) {
        if (row.contains("mount")) {
            has_mounts = true;
            break;
        }
    }

    if (!has_mounts) {
        for (const auto& row : rows) {
            ScenePlacement placement {};
            AddSceneCritter(client, scene, row, placement);
        }

        return {};
    }

#if FO_ENABLE_3D
    FO_VERIFY_AND_THROW(client->ApplySceneMount, "Scene mounts are not configured");

    // Reserve all local identities before creating any equipment. A rider can precede its carrier
    vector<ScenePlacement> actors {};
    actors.resize(rows.size());

    for (auto& actor : actors) {
        actor.Id = scene->GenTempEntityId();
    }

    for (size_t i {}; i < rows.size(); i++) {
        const auto& row = rows.at(i);

        if (!row.contains("mount")) {
            continue;
        }

        const auto& mount = row.at("mount");
        FO_VERIFY_AND_THROW(mount.is_object() && mount.size() == 2 && mount.contains("row") && mount.contains("seat"), "Invalid scene mount");
        size_t master {numeric_cast<size_t>(SceneInteger(mount.at("row"), 0, numeric_cast<int32_t>(rows.size() - 1)))};
        uint8_t seat {numeric_cast<uint8_t>(SceneInteger(mount.at("seat"), 0, 255))};
        FO_VERIFY_AND_THROW(i != master && !rows.at(master).contains("mount"), "Nested scene mount");
        FO_VERIFY_AND_THROW(!row.contains("moveDir") && SceneInteger(row.at("speed"), -32767, 32767) == 0, "A mounted actor cannot walk");
        FO_VERIFY_AND_THROW(row.at("hex") == rows.at(master).at("hex") && row.at("offset") == rows.at(master).at("offset"), "A mounted actor must share its carrier's position");

        actors[i].Master = actors[master].Id;
        actors[i].Seat = seat;
        actors[master].Riders.emplace_back(i);
    }

    for (auto& actor : actors) {
        std::ranges::sort(actor.Riders, [&actors](size_t a, size_t b) { return actors[a].Seat < actors[b].Seat; });

        for (size_t rider : actor.Riders) {
            uint8_t seat {actors[rider].Seat.value()};
            FO_VERIFY_AND_THROW(actor.Seats.empty() || actor.Seats.back() != seat, "Repeated scene seat");
            actor.Seats.emplace_back(seat);
        }
    }

    for (size_t i {}; i < rows.size(); i++) {
        AddSceneCritter(client, scene, rows.at(i), actors[i]);
    }

    vector<AgentSceneMount> mounts {};

    for (const auto& actor : actors) {
        if (actor.Riders.empty()) {
            continue;
        }

        auto carrier {scene->GetCritter(actor.Id)};
        FO_VERIFY_AND_THROW(carrier && carrier->IsModel() && !carrier->IsMounted(), "Missing scene carrier model");

        auto master {carrier.hold_ref()};
        vector<ident_t> attached {};
        unordered_set<uint32_t> joints {};

        for (size_t i {}; i < actor.Riders.size(); i++) {
            hstring bone {actor.Mount.Bones[i]};
            auto seat {master->GetModel()->GetInformation()->FindSeat(bone)};
            FO_VERIFY_AND_THROW(bone && seat && master->GetModel()->FindBone(bone), "Missing scene seat bone");
            bool unique {joints.emplace(seat->SeatJoint).second};
            FO_VERIFY_AND_THROW(unique, "Scene seats share a bone");
            attached.emplace_back(actors[actor.Riders[i]].Id);
        }

        master->SetAttachedCritters(std::move(attached));

        for (size_t i {}; i < actor.Riders.size(); i++) {
            size_t index {actor.Riders[i]};
            auto passenger {scene->GetCritter(actors[index].Id)};
            FO_VERIFY_AND_THROW(passenger && passenger->IsModel() && !passenger->IsMounted(), "Missing scene rider model");
            FO_VERIFY_AND_THROW(scene->GetCritter(actor.Id) == carrier && master->IsModel(), "Missing scene carrier");

            auto rider {passenger.hold_ref()};
            hstring bone {actor.Mount.Bones[i]};
            auto seat {master->GetModel()->GetInformation()->FindSeat(bone)};
            FO_VERIFY_AND_THROW(seat, "Missing scene seat");

            AgentSceneMount mount {};
            mount.Master = actor.Id;
            mount.Rider = rider->GetId();
            mount.MasterModel = master->GetModelName();
            mount.RiderModel = rider->GetModelName();
            mount.Bone = bone;
            mount.Joint = seat->SeatJoint;

            master->MountCritter(rider, bone);
            FO_VERIFY_AND_THROW(scene->GetCritter(actor.Id) == carrier && scene->GetCritter(actors[index].Id) == passenger && rider->IsMounted() && rider->GetModel(), "Scene changed during mounting");

            // Mounting creates a new child model and resets its pose
            auto child {rider->GetModel()->shared_from_this()};
            const auto& row {rows.at(index)};
            ApplyScenePose(client, rider, row);

            auto track {child->GetFrozenBodyTrack()};
            FO_VERIFY_AND_THROW(track, "Missing sampled rider animation");

            mount.Child = child;
            mount.State = child->GetStateAnim();
            mount.Action = child->GetActionAnim();
            mount.Track = *track;

            const auto& idle {actors[index].Mount.IdlePose};

            if (idle && !row.contains("animation")) {
                FO_VERIFY_AND_THROW(mount.State == idle->first && mount.Action == idle->second && child->HasAnimation(mount.State, mount.Action), "Missing seated idle animation");
            }

            mounts.emplace_back(std::move(mount));
        }
    }

    (void)VerifyAgentSceneMounts(scene, mounts);
    return mounts;
#else
    throw SceneAppearanceException("Scene mounts require 3D models");
#endif
}

auto VerifyAgentSceneMounts(ptr<MapView> scene, const_span<AgentSceneMount> mounts) -> int32_t
{
#if FO_ENABLE_3D
    unordered_set<ident_t> riders {};
    size_t count {};

    for (const auto& cr : scene->GetCritters()) {
        if (cr->IsMounted()) {
            count++;
        }

        FO_VERIFY_AND_THROW(cr->IsMounted() == cr->GetIsAttached() && cr->GetMountMaster() == cr->GetAttachMaster(), "Unexpected detached scene rider");
        FO_VERIFY_AND_THROW(std::ranges::equal(cr->GetMountedCritters(), cr->GetAttachedCritters()), "Incomplete scene attachment");
    }

    FO_VERIFY_AND_THROW(count == mounts.size(), "Incomplete scene mount count");

    for (const auto& mount : mounts) {
        bool unique {riders.emplace(mount.Rider).second};
        auto master {scene->GetCritter(mount.Master)};
        auto rider {scene->GetCritter(mount.Rider)};
        FO_VERIFY_AND_THROW(unique && master && rider && master != rider, "Missing scene mount participant");
        FO_VERIFY_AND_THROW(master->GetMap() == scene && rider->GetMap() == scene, "Unexpected scene mount map");
        FO_VERIFY_AND_THROW(master->GetHex() == rider->GetHex() && master->GetHexOffset() == rider->GetHexOffset(), "Incorrect scene rider position");
        FO_VERIFY_AND_THROW(!master->GetHideSprite() && !master->IsMounted() && !master->GetIsAttached() && !master->GetAttachMaster() && master->GetModelName() == mount.MasterModel, "Invalid scene carrier");
        FO_VERIFY_AND_THROW(!master->IsMapSpriteValid() || master->IsMapSpriteVisible(), "Hidden scene carrier sprite");
        FO_VERIFY_AND_THROW(rider->GetHideSprite() && !rider->IsMapSpriteVisible() && rider->GetIsAttached() && rider->GetAttachMaster() == mount.Master && rider->GetModelName() == mount.RiderModel, "Invalid scene rider");
        FO_VERIFY_AND_THROW(rider->IsMounted() && rider->GetMountMaster() == mount.Master && rider->GetMountSeat() == mount.Bone && std::ranges::count(master->GetMountedCritters(), mount.Rider) == 1, "Missing scene rider attachment");

        auto carrier {master->GetModel()};
        auto child {rider->GetModel()};
        FO_VERIFY_AND_THROW(carrier && !carrier->IsMounted() && child && child->IsMounted() && child->GetParent() == carrier && child->GetMountSeat() == mount.Bone, "Incorrect scene model attachment");
        FO_VERIFY_AND_THROW(mount.Child.lock().get() == child.get() && child->GetStateAnim() == mount.State && child->GetActionAnim() == mount.Action && child->GetFrozenBodyTrack() == mount.Track, "Scene rider pose changed");

        auto seat {carrier->GetInformation()->FindSeat(mount.Bone)};
        FO_VERIFY_AND_THROW(seat && seat->SeatJoint == mount.Joint && carrier->FindBone(mount.Bone), "Invalid scene model seat");
    }

    return numeric_cast<int32_t>(count);
#else
    ignore_unused(scene);
    FO_VERIFY_AND_THROW(mounts.empty(), "Scene mounts require 3D models");
    return 0;
#endif
}

static void AddSceneCritter(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& row, ScenePlacement& placement)
{
    auto proto {client->GetProtoCritter(client->Hashes.to_hashed_string(row.at("proto").get<string>()))};
    FO_VERIFY_AND_THROW(proto, "Unknown scene critter prototype");

    auto props {proto->GetProperties()->Copy()};
    CritterProperties actor {props};
    actor.SetHexOffset(SceneOffset(row.at("offset")));
    actor.SetScaleFactor(SceneInteger(row.at("scale"), 0, 10000));
    actor.SetElevation(numeric_cast<int16_t>(SceneInteger(row.at("elevation"), -32768, 32767)));
    actor.SetControlledByPlayer(row.at("player").get<bool>());

    string model {row.at("model").get<string>()};

    if (!model.empty() && actor.GetModelName().as_str() != model) {
        hstring name {client->Hashes.to_hashed_string(model)};
        bool known {std::ranges::any_of(client->GetProtoCritters() | std::views::values, [name](ptr<const ProtoCritter> entry) { return entry->GetModelName() == name; })};
        FO_VERIFY_AND_THROW(known, "Unknown scene critter model");
        actor.SetModelName(name);
    }

    FO_VERIFY_AND_THROW(actor.GetModelName(), "Missing scene critter model");
    FO_VERIFY_AND_THROW(row.at("traits").is_object() && row.at("equipment").is_array(), "Invalid scene critter details");

    // Apply public appearance enums and switches to detached properties, before any entity callbacks run
    for (const auto& [key, value] : row.at("traits").items()) {
        auto prop {props.GetRegistrar()->FindProperty(key)};
        FO_VERIFY_AND_THROW(prop && !prop->IsDisabled() && !prop->IsServerOnly() && !prop->IsClientOnly() && (prop->IsPublicSync() || !prop->IsMutable()) && !prop->IsVirtual() && prop->IsPlainData() && (prop->IsBaseTypeEnum() || prop->IsBaseTypeBool()), "Invalid public scene trait");

        int32_t number {SceneInteger(value, 0, prop->IsBaseTypeBool() ? 1 : 65535)};

        if (props.GetValueAsInt(prop->GetRegIndex()) != number) {
            // Authored poses may be immutable on live entities. Load only canonical enum names on this detached copy
            string_view text {prop->IsBaseTypeBool() ? (number != 0 ? "True" : "False") : client->ResolveEnumValueName(prop->GetBaseTypeName(), number)};
            props.ApplyPropertyFromText(prop, text);
        }
    }

    small_vector<ClientEngine::SceneEquipment, 4> equipment {};

    for (const auto& item : row.at("equipment")) {
        auto equipped {client->GetProtoItem(client->Hashes.to_hashed_string(item.at("proto").get<string>()))};
        FO_VERIFY_AND_THROW(equipped, "Unknown equipped item prototype");

        auto slot {static_cast<CritterItemSlot>(SceneInteger(item.at("slot"), 1, 255))};
        equipment.emplace_back(slot, equipped.as_ptr());
    }

    if (row.contains("visualLayers") || row.contains("visualStyle")) {
        if (!client->ApplySceneAppearance) {
            throw SceneAppearanceException("Scene appearance is not configured");
        }

        vector<int32_t> layers {};
        string style {};

        if (row.contains("visualLayers")) {
            const auto& values {row.at("visualLayers")};
            if (!values.is_array() || values.size() != MODEL_LAYERS_COUNT) {
                throw SceneAppearanceException("Invalid scene model layer count");
            }

            layers.reserve(values.size());

            for (const auto& value : values) {
                if (!value.is_number_integer() || value < 0 || value > 65535) {
                    throw SceneAppearanceException("Invalid scene model layer");
                }

                layers.emplace_back(value.get<int32_t>());
            }
        }

        if (row.contains("visualStyle")) {
            const auto& value {row.at("visualStyle")};
            if (!value.is_string()) {
                throw SceneAppearanceException("Expected a scene style name");
            }

            style = value.get<string>();

            if (style.empty() || style.size() > 128) {
                throw SceneAppearanceException("Invalid scene style name length");
            }
        }

        client->ApplySceneAppearance(client, props, equipment, layers, style);
    }

    if (placement.Master || !placement.Riders.empty()) {
        FO_VERIFY_AND_THROW(!actor.GetIsAttached() && !actor.GetAttachMaster() && !actor.GetHideSprite() && actor.GetControlledByPlayer() == row.at("player").get<bool>(), "Conflicting scene attachment traits");
        FO_VERIFY_AND_THROW(placement.Master || actor.GetModelName() == proto->GetModelName(), "Unexpected scene carrier model");

        placement.Mount = client->ApplySceneMount(proto, props, placement.Seat, placement.Seats);
        FO_VERIFY_AND_THROW(placement.Mount.Bones.size() == placement.Riders.size(), "Incomplete scene seat resolution");

        if (placement.Master) {
            actor.SetAttachMaster(placement.Master);
            actor.SetIsAttached(true);
            actor.SetHideSprite(true);
        }
    }

    mpos hex {SceneHex(row.at("hex"), scene->GetSize())};
    mdir dir {SceneInteger(row.at("dir"), 0, 359)};
    actor.SetDir(dir);
    auto cr {scene->AddMapperCritter(proto->GetProtoId(), hex, dir, make_nptr(&props), placement.Id)};

    for (const auto& [slot, equipped] : equipment) {
        cr->AddMapperInvItem(scene->GenTempEntityId(), equipped, slot, nullptr);
    }

    if (!placement.Master) {
        ApplyScenePose(client, cr, row);
    }
}

static void ApplyScenePose(ptr<ClientEngine> client, ptr<CritterHexView> cr, const nlohmann::json& row)
{
    int32_t speed {SceneInteger(row.at("speed"), -32767, 32767)};
    int32_t phase {SceneInteger(row.at("phase"), 0, 999)};
    auto state {CritterStateAnim::None};
    auto action {CritterActionAnim::None};

    if (row.contains("animation")) {
        const auto& animation {row.at("animation")};
        int32_t state_id {SceneInteger(animation.at("state"), 0, 65535)};
        int32_t action_id {SceneInteger(animation.at("action"), 1, 65535)};
        (void)client->ResolveEnumValueName("CritterStateAnim", state_id);
        (void)client->ResolveEnumValueName("CritterActionAnim", action_id);

        state = static_cast<CritterStateAnim>(state_id);
        action = static_cast<CritterActionAnim>(action_id);
    }

    optional<mdir> move_dir {};

    if (row.contains("moveDir")) {
        FO_VERIFY_AND_THROW(cr->GetControlledByPlayer() && speed != 0 && action == CritterActionAnim::None, "Sampled direction requires a moving player");
        move_dir = mdir {SceneInteger(row.at("moveDir"), 0, 359)};
    }

    cr->RefreshView(true, numeric_cast<float32_t>(phase) / 1000.0f, speed, state, action);

#if FO_ENABLE_3D
    if (move_dir) {
        if (auto instance {cr->GetModel()}) {
            instance->SetSampledMoveDir(*move_dir, speed < 0);
        }
    }
#else
    ignore_unused(move_dir);
#endif
}

static void AddSceneItem(ptr<ClientEngine> client, ptr<MapView> scene, const nlohmann::json& row)
{
    auto proto {client->GetProtoItem(client->Hashes.to_hashed_string(row.at("proto").get<string>()))};
    FO_VERIFY_AND_THROW(proto, "Unknown scene item prototype");

    auto props {proto->GetProperties()->Copy()};
    ItemProperties item {props};
    item.SetOwnership(ItemOwnership::MapHex);
    item.SetStatic(row.at("static").get<bool>());
    item.SetOffset(SceneOffset(row.at("offset")));
    item.SetDir(mdir {SceneInteger(row.at("dir"), 0, 359)});

    string pic {row.at("pic").get<string>()};

    if (!pic.empty() && item.GetPicMap().as_str() != pic) {
        hstring name {client->Hashes.to_hashed_string(pic)};
        bool known {std::ranges::any_of(client->GetProtoItems() | std::views::values, [name](ptr<const ProtoItem> entry) { return entry->GetPicMap() == name; })};
        FO_VERIFY_AND_THROW(known, "Unknown scene item picture");
        item.SetPicMap(name);
    }

    mpos hex {SceneHex(row.at("hex"), scene->GetSize())};
    auto placed {scene->AddMapperItem(proto->GetProtoId(), hex, make_nptr(&props))};

    if (row.contains("phase")) {
        int32_t phase {SceneInteger(row.at("phase"), 0, 999)};
        FO_VERIFY_AND_THROW(placed->GetAnim().dyn_cast<const SpriteSheet>(), "Scene phases require a sprite sheet");
        placed->SetAnimDir(item.GetDir());
        placed->SetAnimPhase(numeric_cast<float32_t>(phase) / 1000.0f);
    }
}

static auto SceneHex(const nlohmann::json& point, msize size) -> mpos
{
    FO_VERIFY_AND_THROW(point.is_array() && point.size() == 2, "Invalid scene hex");
    return {numeric_cast<mcoord_t>(SceneInteger(point.at(0), 0, size.width - 1)), numeric_cast<mcoord_t>(SceneInteger(point.at(1), 0, size.height - 1))};
}

static auto SceneOffset(const nlohmann::json& offset) -> ipos16
{
    FO_VERIFY_AND_THROW(offset.is_array() && offset.size() == 2, "Invalid scene offset");
    return {numeric_cast<int16_t>(SceneInteger(offset.at(0), -32768, 32767)), numeric_cast<int16_t>(SceneInteger(offset.at(1), -32768, 32767))};
}

static auto SceneInteger(const nlohmann::json& value, int32_t minimum, int32_t maximum) -> int32_t
{
    FO_VERIFY_AND_THROW(value.is_number_integer() && value >= minimum && value <= maximum, "Scene integer out of range");
    return value.get<int32_t>();
}

static auto SetWindowJson(ptr<IAppWindow> window, const AgentCall& call) -> AgentToolResult
{
    nlohmann::json args {};
    args = nlohmann::json::parse(call.ArgumentsJson.empty() ? string_view {"{}"} : string_view {call.ArgumentsJson});
    bool has_width {args.contains("width")};
    bool has_height {args.contains("height")};
    bool has_x {args.contains("x")};
    bool has_y {args.contains("y")};

    if (has_width != has_height) {
        return MakeFailure("Window width and height go together");
    }

    if (has_x != has_y) {
        return MakeFailure("Window x and y go together");
    }

    if (args.contains("fullscreen")) {
        (void)window->ToggleFullscreen(args["fullscreen"].get<bool>());
    }

    if (has_width) {
        window->SetSize({args["width"].get<int32_t>(), args["height"].get<int32_t>()});
    }

    if (has_x) {
        window->SetPosition({args["x"].get<int32_t>(), args["y"].get<int32_t>()});
    }

    if (args.value("minimize", false)) {
        window->Minimize();
    }

    return MakeSuccess(BuildWindowJson(window));
}

static auto ParseInputEvents(ptr<ClientEngine> client, const AgentCall& call, vector<InputEvent>& events) -> string
{
    nlohmann::json args {};
    args = nlohmann::json::parse(call.ArgumentsJson);
    const nlohmann::json& items {args["events"]};

    if (items.size() > AGENT_MAX_INPUT_EVENTS) {
        return strex("At most {} input events go in one call", AGENT_MAX_INPUT_EVENTS).str();
    }

    // Mouse moves report their delta from the previous event of the same call, as the platform layer does
    ipos32 mouse_pos {client->MousePos};

    for (size_t i {0}; i < items.size(); i++) {
        const nlohmann::json& item {items[i]};
        string type {item["type"].get<string>()};
        bool has_pos {item.contains("x") && item.contains("y")};

        auto add_move {[&] {
            ipos32 pos {item["x"].get<int32_t>(), item["y"].get<int32_t>()};
            events.emplace_back(MakeInputEvent(InputEvent::MouseMoveEvent {.MouseX = pos.x, .MouseY = pos.y, .DeltaX = pos.x - mouse_pos.x, .DeltaY = pos.y - mouse_pos.y}));
            mouse_pos = pos;
        }};

        MouseButton button {MouseButton::Left};

        if (string button_name {item.value("button", string {"left"})}; button_name == "right") {
            button = MouseButton::Right;
        }
        else if (button_name == "middle") {
            button = MouseButton::Middle;
        }

        KeyCode key {KeyCode::None};

        if (type == "keyDown" || type == "keyUp" || type == "key") {
            if (!item.contains("key")) {
                return strex("Input event {} of type {} needs a key", i, type).str();
            }

            bool failed {};
            int32_t key_value {client->ResolveEnumValue("KeyCode", item["key"].get<string>(), &failed)};

            if (failed || key_value == 0) {
                return strex("Input event {} names an unknown KeyCode {}", i, item["key"].get<string>()).str();
            }

            key = static_cast<KeyCode>(key_value);
        }

        if (type == "mouseMove") {
            if (!has_pos) {
                return strex("Input event {} of type mouseMove needs x and y", i).str();
            }

            add_move();
        }
        else if (type == "mouseDown" || type == "mouseUp" || type == "click") {
            if (has_pos) {
                add_move();
            }

            if (type != "mouseUp") {
                events.emplace_back(MakeInputEvent(InputEvent::MouseDownEvent {.Button = button}));
            }

            if (type != "mouseDown") {
                events.emplace_back(MakeInputEvent(InputEvent::MouseUpEvent {.Button = button}));
            }
        }
        else if (type == "wheel") {
            int32_t delta {item.value("delta", 0)};

            if (delta == 0) {
                return strex("Input event {} of type wheel needs a nonzero delta", i).str();
            }

            if (has_pos) {
                add_move();
            }

            events.emplace_back(MakeInputEvent(InputEvent::MouseWheelEvent {.Delta = delta}));
        }
        else if (type == "keyDown" || type == "key") {
            events.emplace_back(MakeInputEvent(InputEvent::KeyDownEvent {.Code = key, .Text = {}}));

            if (type == "key") {
                events.emplace_back(MakeInputEvent(InputEvent::KeyUpEvent {.Code = key}));
            }
        }
        else if (type == "keyUp") {
            events.emplace_back(MakeInputEvent(InputEvent::KeyUpEvent {.Code = key}));
        }
        else {
            string text {item.value("text", string {})};

            if (text.empty()) {
                return strex("Input event {} of type text needs text", i).str();
            }

            events.emplace_back(MakeInputEvent(InputEvent::KeyDownEvent {.Code = KeyCode::Text, .Text = std::move(text)}));
            events.emplace_back(MakeInputEvent(InputEvent::KeyUpEvent {.Code = KeyCode::Text}));
        }
    }

    return {};
}

static auto IsSafeRelativePath(string_view path) -> bool
{
    if (path.empty() || path.front() == '/' || path.front() == '\\' || path.find(':') != string_view::npos) {
        return false;
    }

    for (string_view rest {path}; !rest.empty();) {
        size_t separator {rest.find_first_of("/\\")};
        string_view part {rest.substr(0, separator)};

        if (part == "..") {
            return false;
        }

        rest = separator == string_view::npos ? string_view {} : rest.substr(separator + 1);
    }

    return true;
}

static auto EncodeBase64(const_span<uint8_t> data) -> string
{
    static constexpr string_view ALPHABET {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};

    string result {};
    result.reserve((data.size() + 2) / 3 * 4);

    for (size_t i {0}; i < data.size(); i += 3) {
        size_t rest {std::min(data.size() - i, size_t {3})};
        uint32_t chunk {uint32_t {data[i]} << 16};

        if (rest > 1) {
            chunk |= uint32_t {data[i + 1]} << 8;
        }

        if (rest > 2) {
            chunk |= uint32_t {data[i + 2]};
        }

        result += ALPHABET[(chunk >> 18) & 0x3F];
        result += ALPHABET[(chunk >> 12) & 0x3F];
        result += rest > 1 ? ALPHABET[(chunk >> 6) & 0x3F] : '=';
        result += rest > 2 ? ALPHABET[chunk & 0x3F] : '=';
    }

    return result;
}

static auto MakeFailure(string_view error) -> AgentToolResult
{
    return AgentToolResult {.Success = false, .ResultJson = {}, .Error = string {error}};
}

static auto MakeSuccess(const nlohmann::json& result) -> AgentToolResult
{
    return AgentToolResult {.Success = true, .ResultJson = string {result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)}, .Error = {}};
}

FO_END_NAMESPACE

#endif
