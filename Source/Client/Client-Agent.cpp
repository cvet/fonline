// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Client.h"
#include "ImageWriter.h"

#if FO_HAVE_AGENT_CLIENT

FO_DISABLE_WARNINGS_PUSH()
#include <json.hpp>
FO_DISABLE_WARNINGS_POP()

FO_BEGIN_NAMESPACE

// A capture travels inline as base64 inside one protocol line, which the host caps at a megabyte
static constexpr size_t AGENT_MAX_INLINE_CAPTURE_BYTES {600 * 1024};
static constexpr int32_t AGENT_DEFAULT_CAPTURE_SIDE {1024};
static constexpr size_t AGENT_MAX_INPUT_EVENTS {64};
static constexpr string_view AGENT_CAPTURE_SCHEMA {R"({"type":"object","properties":{"maxSide":{"type":"integer","minimum":0,"maximum":16384},"path":{"type":"string"}},"additionalProperties":false})"};
static constexpr string_view AGENT_WINDOW_SET_SCHEMA {R"({"type":"object","properties":{"width":{"type":"integer","minimum":1},"height":{"type":"integer","minimum":1},"x":{"type":"integer"},"y":{"type":"integer"},"fullscreen":{"type":"boolean"},"minimize":{"type":"boolean"}},"additionalProperties":false})"};
static constexpr string_view AGENT_INPUT_SCHEMA {R"({"type":"object","properties":{"events":{"type":"array","items":{"type":"object","properties":{"type":{"type":"string","enum":["mouseMove","mouseDown","mouseUp","click","wheel","keyDown","keyUp","key","text"]},"x":{"type":"integer"},"y":{"type":"integer"},"button":{"type":"string","enum":["left","right","middle"]},"delta":{"type":"integer"},"key":{"type":"string"},"text":{"type":"string"}},"required":["type"],"additionalProperties":false}}},"required":["events"],"additionalProperties":false})"};

static auto BuildClientStateJson(ptr<ClientEngine> client) -> string;
static auto BuildWindowJson(ptr<const IAppWindow> window) -> nlohmann::json;
static auto CaptureScreenJson(ptr<ClientEngine> client, const AgentCall& call, nptr<const RenderTexture> source) -> AgentToolResult;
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
