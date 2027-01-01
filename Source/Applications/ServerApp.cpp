// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Application.h"
#include "Client.h"
#include "ImGuiStuff.h"
#include "Server.h"
#include "Settings.h"

#if !FO_TESTING_APP
#include "SDL3/SDL_main.h"
#endif

FO_USING_NAMESPACE();

FO_BEGIN_NAMESPACE
void ClientStartupSettingsHook(GlobalSettings& settings, int32_t client_index, bool embedded);
FO_END_NAMESPACE

enum class WindowLayoutMode : uint8_t
{
    SingleTab, // only the active virtual window is shown; tabs switch which one
    Tile, // grid: server + 1 client side-by-side, or N clients only
    Cascade, // free-floating ImGui windows, user-positioned
};

constexpr int32_t TAB_BAR_HEIGHT_PX {32};

// Shared by the main thread and the log callback, which runs on any thread
struct ServerAppLogData
{
    mutex LogBufferLocker {};
    list<pair<vector<string>, stack_trace::catched_data>> LogBuffer FO_TSA_GUARDED_BY(LogBufferLocker) {};
    std::atomic_int32_t ExceptionCount {};
};
FO_GLOBAL_DATA(ServerAppLogData, LogData);

// Used by the main thread alone, in its frames through the pointer below. It is a local object of main, because Windows
// and macOS destroy a thread-local one at every exit, together with a server that still runs
struct ServerAppData
{
    isize32 ConfiguredClientSize {};
    refcount_nptr<ServerEngine> Server {};
    vector<unique_ptr<GlobalSettings>> ClientSettings {};
    vector<refcount_ptr<ClientEngine>> Clients {};
    vector<ptr<AppWindow>> ClientWindows {};
    bool AutoStartTriggered {};
    bool StartClientTriggered {};
    bool HideControls {};
    WindowLayoutMode LayoutMode {WindowLayoutMode::SingleTab};
    bool LayoutInitDirty {true};
    bool OsSizeSaved {};
    isize32 OsSizeBeforeFirstChild {};
};
static thread_local nptr<ServerAppData> Data {};

static void ServerEntry() noexcept;
static auto GetServer() -> ptr<ServerEngine>;
static void StartServer();
static void StopServer();
static void StartClient();

#if !FO_TESTING_APP
int main(int argc, char** argv) // Handled by SDL
#else
[[maybe_unused]] static auto ServerApp(CommandLineArgs args) -> int
#endif
{
#if !FO_TESTING_APP
    CommandLineArgs args {numeric_cast<int32_t>(argc), argv};
#endif

    ServerAppData data {};
    Data = &data;

    try {
        InitApp(args, AppInitFlags::PrebakeResources);

        GetApp()->MainWindow.SetTitle("Server");

        Data->ConfiguredClientSize = GetApp()->ScreenState.Size;
        GetApp()->MainWindow.SetSize({GetApp()->Settings.Server.ServerWidth, GetApp()->Settings.Server.ServerHeight});

        logging::set_callback("ServerApp", [](logging::type type, string_view str, nptr<const stack_trace::catched_data> st) FO_DEFERRED {
            scoped_lock locker {LogData->LogBufferLocker};

            auto lines {strex(str).split('\n')};
            LogData->LogBuffer.emplace_back(std::move(lines), st ? *st : stack_trace::catched_data {std::nullopt, stack_trace::get()});

            if (LogData->LogBuffer.size() > numeric_cast<size_t>(GetApp()->Settings.Server.MaxServerLogLines)) {
                LogData->LogBuffer.pop_front();
            }

            if (type == logging::type::error) {
                LogData->ExceptionCount++;
            }
        });

        if (!GetApp()->Settings.Server.NoStart) {
            logging::write("Auto start server");
        }

        bool loop_finished {GetApp()->RunMainLoop(ServerEntry)};
        FO_VERIFY_AND_THROW(loop_finished, "Server runs only where the application owns its main loop");

        for (auto& client : std::exchange(Data->Clients, {})) {
            client->Shutdown();
        }

        Data->ClientSettings.clear();

        for (ptr<AppWindow> window : std::exchange(Data->ClientWindows, {})) {
            GetApp()->DestroyChildWindow(window);
        }

        if (Data->Server) {
            StopServer();
        }

        FO_VERIFY_AND_THROW(!Data->Server, "Server is already set");
        FO_VERIFY_AND_THROW(Data->Clients.empty(), "Clients must be empty before this operation");
        FO_VERIFY_AND_THROW(Data->ClientSettings.empty(), "Client settings must be empty before this operation");
        exit_app(GetApp()->GetRequestedQuitSuccess());
    }
    catch (const std::exception& ex) {
        safe_call([] { logging::set_callback("", nullptr); });
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        safe_call([] { logging::set_callback("", nullptr); });
        FO_UNKNOWN_EXCEPTION();
    }
}

static void ServerEntry() noexcept
{
    FO_TRACE_ZONE(App);

    try {
        // Autostart
        if (!GetApp()->Settings.Server.NoStart && !Data->Server && !Data->AutoStartTriggered) {
            Data->AutoStartTriggered = true;
            StartServer();
        }

        if (Data->Server && GetServer()->IsStarted() && GetApp()->Settings.Server.AutoStartClientOnServer > 0 && !Data->StartClientTriggered) {
            Data->StartClientTriggered = true;
            logging::write("Auto start embedded client(s): {}", GetApp()->Settings.Server.AutoStartClientOnServer);

            for (int32_t i {0}; i < GetApp()->Settings.Server.AutoStartClientOnServer; i++) {
                StartClient();
            }
        }

        size_t child_count {GetApp()->GetChildWindowsCount()};
        bool has_virtual_windows {(child_count > 0)};
        auto main_window {make_ptr(&GetApp()->MainWindow)};
        bool main_active {(GetApp()->GetActiveWindow() == main_window)};
        bool show_server {[&] {
            if (Data->LayoutMode == WindowLayoutMode::SingleTab) {
                return main_active;
            }
            if (Data->LayoutMode == WindowLayoutMode::Tile) {
                return child_count < 2 || main_active;
            }
            return true; // Cascade
        }()};

        // Compute layout rects for this frame
        const auto& io {ImGui::GetIO()};
        float32_t host_w {io.DisplaySize.x};
        float32_t host_h {io.DisplaySize.y};
        float32_t tab_h {numeric_cast<float32_t>(TAB_BAR_HEIGHT_PX)};
        float32_t content_top {has_virtual_windows ? tab_h : 0.0f};
        float32_t content_h {std::max(0.0f, host_h - content_top)};

        irect32 main_rect {};

        if (!has_virtual_windows) {
            main_rect = {0, 0, iround<int32_t>(host_w), iround<int32_t>(host_h)};
        }
        else if (Data->LayoutMode == WindowLayoutMode::Tile && child_count == 1) {
            int32_t half_w {iround<int32_t>(host_w * 0.5f)};
            main_rect = {0, iround<int32_t>(content_top), half_w, iround<int32_t>(content_h)};

            if (auto child {GetApp()->GetChildWindow(0)}) {
                child->SetDisplayRect({half_w, iround<int32_t>(content_top), iround<int32_t>(host_w) - half_w, iround<int32_t>(content_h)});
            }
        }
        else if (Data->LayoutMode == WindowLayoutMode::Tile) {
            int32_t cols {1};

            while (cols * cols < numeric_cast<int32_t>(child_count)) {
                cols++;
            }

            int32_t rows {(numeric_cast<int32_t>(child_count) + cols - 1) / cols};
            float32_t cell_w {host_w / numeric_cast<float32_t>(cols)};
            float32_t cell_h {content_h / numeric_cast<float32_t>(rows)};

            for (size_t i {0}; i < child_count; i++) {
                int32_t idx {numeric_cast<int32_t>(i)};
                int32_t row {idx / cols};
                int32_t col {idx % cols};

                if (auto child {GetApp()->GetChildWindow(i)}) {
                    child->SetDisplayRect({
                        iround<int32_t>(numeric_cast<float32_t>(col) * cell_w),
                        iround<int32_t>(content_top + numeric_cast<float32_t>(row) * cell_h),
                        std::max(1, iround<int32_t>(cell_w)),
                        std::max(1, iround<int32_t>(cell_h)),
                    });
                }
            }

            main_rect = {0, iround<int32_t>(content_top), iround<int32_t>(host_w), iround<int32_t>(content_h)};
        }
        else if (Data->LayoutMode == WindowLayoutMode::SingleTab) {
            irect32 area {0, iround<int32_t>(content_top), iround<int32_t>(host_w), iround<int32_t>(content_h)};
            main_rect = area;

            auto shown {GetApp()->GetActiveWindow()};

            for (size_t i {0}; i < child_count; i++) {
                if (auto child {GetApp()->GetChildWindow(i)}) {
                    child->SetDisplayRect(child == shown ? area : irect32 {});
                }
            }
        }
        else { // Cascade
            main_rect = {0, iround<int32_t>(content_top), iround<int32_t>(host_w), iround<int32_t>(content_h)};
        }

        GetApp()->MainWindow.SetDisplayRect(main_rect);

        auto rect_pos {ImVec2(numeric_cast<float32_t>(main_rect.x), numeric_cast<float32_t>(main_rect.y))};
        auto rect_size {ImVec2(numeric_cast<float32_t>(main_rect.width), numeric_cast<float32_t>(main_rect.height))};

        if (has_virtual_windows) {
            constexpr ImGuiWindowFlags HOST_FIXED_FLAGS {//
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | //
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | //
                ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus | //
                ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground};

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

            auto pop_styles {scope_exit([]() noexcept { safe_call([] { ImGui::PopStyleVar(2); }); })};

            auto draw_texture {[](ptr<AppWindow> window, ImVec2 region) {
                auto tex {window->GetRenderTexture()};

                if (!tex || region.x <= 0.0f || region.y <= 0.0f) {
                    return;
                }

                if (tex->Size.width <= 0 || tex->Size.height <= 0) {
                    return;
                }

                float32_t tex_w {numeric_cast<float32_t>(tex->Size.width)};
                float32_t tex_h {numeric_cast<float32_t>(tex->Size.height)};
                float32_t scale {std::min(region.x / tex_w, region.y / tex_h)};
                auto img_size {ImVec2(tex_w * scale, tex_h * scale)};
                auto cursor {ImGui::GetCursorScreenPos()};
                ImGui::GetWindowDrawList()->AddRectFilled(cursor, ImVec2(cursor.x + region.x, cursor.y + region.y), IM_COL32(0, 0, 0, 255));

                auto img_origin {ImVec2(cursor.x + (region.x - img_size.x) * 0.5f, cursor.y + (region.y - img_size.y) * 0.5f)};
                ImGui::SetCursorScreenPos(img_origin);

                ImVec2 uv0 {tex->FlippedHeight ? ImVec2(0.0f, 1.0f) : ImVec2(0.0f, 0.0f)};
                ImVec2 uv1 {tex->FlippedHeight ? ImVec2(1.0f, 0.0f) : ImVec2(1.0f, 1.0f)};
                auto draw_list {ImGui::GetWindowDrawList()};
                ImGuiExt::BeginOpaqueTextures(draw_list);
                ImGui::Image(tex.get(), img_size, uv0, uv1);
                ImGuiExt::EndOpaqueTextures(draw_list);

                window->SetDisplayRect({
                    iround<int32_t>(img_origin.x),
                    iround<int32_t>(img_origin.y),
                    std::max(1, iround<int32_t>(img_size.x)),
                    std::max(1, iround<int32_t>(img_size.y)),
                });
            }};

            if (Data->LayoutMode == WindowLayoutMode::SingleTab) {
                auto shown {GetApp()->GetActiveWindow()};

                if (shown && shown != &GetApp()->MainWindow) {
                    irect32 r {shown->GetDisplayRect()};
                    ImGui::SetNextWindowPos(ImVec2(numeric_cast<float32_t>(r.x), numeric_cast<float32_t>(r.y)), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(numeric_cast<float32_t>(r.width), numeric_cast<float32_t>(r.height)), ImGuiCond_Always);

                    if (ImGui::Begin("##ImageHostSingle", nullptr, HOST_FIXED_FLAGS)) {
                        draw_texture(shown, ImGui::GetContentRegionAvail());
                    }

                    ImGui::End();
                }
            }
            else if (Data->LayoutMode == WindowLayoutMode::Tile) {
                for (size_t i {0}; i < child_count; i++) {
                    auto child {GetApp()->GetChildWindow(i)};

                    if (!child) {
                        continue;
                    }

                    irect32 r {child->GetDisplayRect()};
                    ImGui::SetNextWindowPos(ImVec2(numeric_cast<float32_t>(r.x), numeric_cast<float32_t>(r.y)), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(numeric_cast<float32_t>(r.width), numeric_cast<float32_t>(r.height)), ImGuiCond_Always);

                    string label {strex("##ImageHostTile_{}", i).str()};

                    if (ImGui::Begin(label.c_str(), nullptr, HOST_FIXED_FLAGS)) {
                        draw_texture(child, ImGui::GetContentRegionAvail());
                    }

                    ImGui::End();
                }
            }
            else { // Cascade
                constexpr ImGuiWindowFlags CASCADE_FLAGS {//
                    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar};

                for (size_t i {0}; i < child_count; i++) {
                    auto child {GetApp()->GetChildWindow(i)};

                    if (!child) {
                        continue;
                    }

                    string title {child->GetTitle()};

                    if (title.empty()) {
                        title = strex("Window {}", i + 1).str();
                    }

                    string label {strex("{}###ImageHostCascade_{}", title, i).str()};

                    auto cond {Data->LayoutInitDirty ? ImGuiCond_Always : ImGuiCond_FirstUseEver};
                    float32_t default_w {std::min(640.0f, host_w * 0.6f)};
                    float32_t default_h {std::min(480.0f, content_h * 0.6f)};
                    float32_t default_x {40.0f + numeric_cast<float32_t>(i) * 30.0f};
                    float32_t default_y {content_top + 40.0f + numeric_cast<float32_t>(i) * 30.0f};

                    ImGui::SetNextWindowPos(ImVec2(default_x, default_y), cond);
                    ImGui::SetNextWindowSize(ImVec2(default_w, default_h), cond);

                    if (ImGui::Begin(label.c_str(), nullptr, CASCADE_FLAGS)) {
                        draw_texture(child, ImGui::GetContentRegionAvail());
                    }

                    ImGui::End();
                }
            }
        }

        if (show_server) {
            ImGuiWindowFlags server_flags {ImGuiWindowFlags_NoCollapse};
            bool cascade_mode {(Data->LayoutMode == WindowLayoutMode::Cascade)};

            if (!has_virtual_windows) {
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize, ImGuiCond_Always);
                server_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus;
            }
            else if (cascade_mode) {
                ImGui::SetNextWindowPos(rect_pos, ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowSize(rect_size, ImGuiCond_FirstUseEver);
            }
            else {
                ImGui::SetNextWindowPos(rect_pos, ImGuiCond_Always);
                ImGui::SetNextWindowSize(rect_size, ImGuiCond_Always);
                server_flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize;
            }

            if (ImGui::Begin("Server", nullptr, server_flags)) {
                if (has_virtual_windows && ImGui::IsWindowHovered()) {
                    GetApp()->SetActiveWindow(&GetApp()->MainWindow);
                }

                if (Data->HideControls) {
                    if (LogData->ExceptionCount != 0) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.2f, 0.2f, 1.0f));
                        ImGui::TextUnformatted(strex("Exceptions caught: {} (see log)", LogData->ExceptionCount).c_str());
                        ImGui::PopStyleColor();
                    }
                    if (ImGui::Button("Restore controls")) {
                        Data->HideControls = false;
                    }
                }
                else {
                    ImGui::SetNextItemOpen(true, ImGuiCond_FirstUseEver);

                    if (ImGui::CollapsingHeader("Controls")) {
                        // Buttons sit on a single horizontal row; each takes an equal share of the available width
                        constexpr int32_t CONTROL_BTN_COUNT {4};
                        float32_t total_w {ImGui::GetContentRegionAvail().x};
                        float32_t spacing_x {ImGui::GetStyle().ItemSpacing.x};
                        float32_t btn_w {std::max(40.0f, (total_w - spacing_x * numeric_cast<float32_t>(CONTROL_BTN_COUNT - 1)) / numeric_cast<float32_t>(CONTROL_BTN_COUNT))};
                        auto btn_size {ImVec2(btn_w, 30.0f)};

                        auto imgui_progress_btn {[&btn_size](string_view title) {
                            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 1.0f, 0.0f, 1.0f));
                            ImGui::Button(title.data(), btn_size);
                            ImGui::PopStyleColor();
                        }};

                        if (!Data->Server) {
                            if (ImGui::Button("Start server", btn_size)) {
                                StartServer();
                            }
                        }
                        else {
                            if (ImGui::Button("Stop server", btn_size)) {
                                StopServer();
                            }
                        }

                        ImGui::SameLine();

                        if (ImGui::Button("Spawn client", btn_size)) {
                            StartClient();
                        }

                        ImGui::SameLine();

                        if (ImGui::Button("Save log", btn_size)) {
                            string log_lines {};

                            {
                                scoped_lock locker {LogData->LogBufferLocker};

                                for (const auto& lines : LogData->LogBuffer | std::views::keys) {
                                    for (const auto& line : lines) {
                                        log_lines += line + '\n';
                                    }
                                }
                            }

                            time_desc_t time {nanotime::now().desc(true)};
                            string log_name {strex("{}_Log_{:04}.{:02}.{:02}_{:02}-{:02}-{:02}.log", FO_DEV_NAME, time.year, time.month, time.day, time.hour, time.minute, time.second).str()};
                            string log_path {fs::make_writable_path(GetApp()->Settings.Common.UserWritablePath, log_name)};
                            std::ofstream log_file {std::filesystem::path {fs::make_path(log_path)}, std::ios::binary | std::ios::trunc};

                            if (log_file && !log_lines.empty()) {
                                log_file.write(log_lines.data(), static_cast<std::streamsize>(log_lines.size()));
                            }
                        }

                        ImGui::SameLine();

                        if (!GetApp()->IsQuitRequested()) {
                            if (ImGui::Button("Quit", btn_size)) {
                                GetApp()->RequestQuit();
                            }
                        }
                        else {
                            imgui_progress_btn("Quitting...");
                        }

                        if (LogData->ExceptionCount != 0) {
                            ImGui::Separator();
                            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.2f, 0.2f, 1.0f));
                            ImGui::TextUnformatted(strex("Exceptions caught: {} (see log)", LogData->ExceptionCount).c_str());
                            ImGui::PopStyleColor();
                        }
                    }

                    if (Data->Server) {
                        try {
                            auto running_server {GetServer()};
                            running_server->DrawGui();
                        }
                        catch (const std::exception& ex) {
                            exceptions::report_and_continue(ex);
                        }
                        catch (...) {
                            FO_UNKNOWN_EXCEPTION();
                        }
                    }

                    ImGui::SetNextItemOpen(!GetApp()->Settings.Server.CollapseLogOnStart, ImGuiCond_FirstUseEver);

                    if (ImGui::CollapsingHeader("Log")) {
                        float32_t log_height {std::max(150.0f, ImGui::GetContentRegionAvail().y)};

                        if (ImGui::BeginChild("##LogChild", ImVec2(0.0f, log_height), ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_AlwaysHorizontalScrollbar)) {
                            scoped_lock locker {LogData->LogBufferLocker};

                            for (const auto& [lines, st] : LogData->LogBuffer) {
                                if (ImGui::TreeNodeEx(lines.front().c_str(), ImGuiTreeNodeFlags_SpanAvailWidth)) {
                                    for (size_t i {1}; i < lines.size(); i++) {
                                        ImGuiTextUnformatted(lines[i]);
                                    }

                                    auto formatted {st.origin.has_value() ? stack_trace::format(st) : stack_trace::format(st.catched)};

                                    for (const auto& st_line : strex(formatted).split('\n')) {
                                        ImGuiTextUnformatted(st_line);
                                    }

                                    ImGui::TreePop();
                                }
                            }

                            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
                                ImGui::SetScrollHereY(1.0f);
                            }
                        }

                        ImGui::EndChild();
                    }
                }
            }

            ImGui::End();
        }

        if (has_virtual_windows) {
            constexpr ImGuiWindowFlags TAB_BAR_FLAGS {//
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | //
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | //
                ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus};

            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(host_w, tab_h), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.85f);

            if (ImGui::Begin("##WindowTabs", nullptr, TAB_BAR_FLAGS)) {
                auto draw_tab {[&](ptr<AppWindow> window, const string& label) {
                    bool is_active {(GetApp()->GetActiveWindow() == window)};

                    if (is_active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    }

                    if (ImGui::Button(label.c_str())) {
                        GetApp()->SetActiveWindow(window);
                    }

                    if (is_active) {
                        ImGui::PopStyleColor();
                    }

                    ImGui::SameLine();
                }};

                draw_tab(&GetApp()->MainWindow, string {"Server"});

                for (size_t i {0}; i < child_count; i++) {
                    if (auto child {GetApp()->GetChildWindow(i)}) {
                        string label {child->GetTitle().empty() ? strex("Client {}", i + 1).str() : string {child->GetTitle()}};
                        draw_tab(child, label);
                    }
                }

                ImGui::Dummy(ImVec2(16.0f, 0.0f));
                ImGui::SameLine();

                auto layout_button {[&](const string& label, WindowLayoutMode mode) {
                    bool is_active {(Data->LayoutMode == mode)};

                    if (is_active) {
                        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                    }

                    if (ImGui::Button(label.c_str())) {
                        if (Data->LayoutMode != mode) {
                            Data->LayoutMode = mode;
                            Data->LayoutInitDirty = true;
                        }
                    }

                    if (is_active) {
                        ImGui::PopStyleColor();
                    }

                    ImGui::SameLine();
                }};

                layout_button("Single", WindowLayoutMode::SingleTab);
                layout_button("Tile", WindowLayoutMode::Tile);
                layout_button("Cascade", WindowLayoutMode::Cascade);

                ImGui::Dummy(ImVec2(16.0f, 0.0f));
                ImGui::SameLine();

                if (ImGui::Button("Spawn Client")) {
                    StartClient();
                }

                ImGui::SameLine();

                if (LogData->ExceptionCount != 0) {
                    ImGui::Dummy(ImVec2(16.0f, 0.0f));
                    ImGui::SameLine();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.1f, 0.1f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.85f, 0.15f, 0.15f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 0.2f, 0.2f, 1.0f));

                    if (ImGui::Button(strex("Exceptions: {}", LogData->ExceptionCount).c_str())) {
                        GetApp()->SetActiveWindow(&GetApp()->MainWindow);
                    }

                    ImGui::PopStyleColor(4);
                }
            }

            ImGui::End();
        }

        // Mode-switch button is the only path that flips this; clear once consumed
        if (Data->LayoutInitDirty) {
            Data->LayoutInitDirty = false;
        }

        // Clients loop
        vector<InputEvent> events {};

        {
            InputEvent ev {};

            while (GetApp()->Input.PollEvent(ev)) {
                events.emplace_back(ev);
            }
        }

        FO_VERIFY_AND_THROW(Data->Clients.size() == Data->ClientWindows.size(), "Embedded client list and window list are out of sync", Data->Clients.size(), Data->ClientWindows.size());

        auto active_window {GetApp()->GetActiveWindow()};

        for (size_t i {0}; i < Data->Clients.size(); i++) {
            auto& client {Data->Clients[i]};
            auto window {Data->ClientWindows[i]};

            try {
                GetApp()->BeginWindowRender(window);
                auto end_window_render {scope_exit([&]() noexcept { safe_call([] { GetApp()->EndWindowRender(); }); })};

                GetApp()->Input.ClearEvents();

                if (active_window == window) {
                    for (const auto& ev : events) {
                        GetApp()->Input.PushEvent(ev, true);
                    }
                }

                client->MainLoop();
            }
            catch (const std::exception& ex) {
                LogData->ExceptionCount++;
                exceptions::report_and_continue(ex);
            }
            catch (...) {
                FO_UNKNOWN_EXCEPTION();
            }
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_exit(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}

static auto GetServer() -> ptr<ServerEngine>
{
    FO_VERIFY_AND_THROW(Data->Server, "Server engine is not created");
    return Data->Server;
}

static void StartServer()
{
    auto settings {make_ptr(&GetApp()->Settings)};
    Data->Server = safe_alloc::make_refcounted<ServerEngine>(settings, GetServerResources(*settings));
}

static void StopServer()
{
    auto running_server {GetServer()};
    running_server->Shutdown();
    Data->Server.reset();
}

static void StartClient()
{
    try {
        string title {strex("Client {}", Data->Clients.size() + 1).str()};
        isize32 client_size {Data->ConfiguredClientSize};

        if (!Data->OsSizeSaved) {
            Data->OsSizeBeforeFirstChild = GetApp()->MainWindow.GetSize();
            Data->OsSizeSaved = true;

            auto target {isize32 {
                std::max(Data->OsSizeBeforeFirstChild.width, client_size.width),
                std::max(Data->OsSizeBeforeFirstChild.height, client_size.height + TAB_BAR_HEIGHT_PX),
            }};

            if (target.width != Data->OsSizeBeforeFirstChild.width || target.height != Data->OsSizeBeforeFirstChild.height) {
                GetApp()->MainWindow.SetSize(target);
            }
        }

        auto window {GetApp()->CreateChildWindow(client_size, title)};

        int32_t client_index {numeric_cast<int32_t>(Data->Clients.size()) + 1};
        auto settings {safe_alloc::make_unique<GlobalSettings>(false)};
        settings->CopyFrom(GetApp()->Settings);

        if (settings->Common.Packaged) {
            settings->SetSettingValue(SettingNames::Common_ResourcesPath, strex(settings->Common.ResourcesPath).combine_path(CLIENT_RESOURCE_PACKS_SUBDIR).str());
        }

        // The agent host of an embedded client reports its index and offsets a fixed port by it
        settings->SetSettingValue(SettingNames::Agent_EmbeddedIndex, strex("{}", client_index).str());
        ClientStartupSettingsHook(*settings, client_index, true);

        auto client {safe_alloc::make_refcounted<ClientEngine>(settings, GetClientResources(*settings), window)};
        Data->ClientSettings.emplace_back(std::move(settings));
        Data->Clients.emplace_back(std::move(client));
        Data->ClientWindows.emplace_back(window);
        GetApp()->SetActiveWindow(window);

        // Two or more clients -> switch to Tile so the user can see them all at once
        if (Data->Clients.size() >= 2 && Data->LayoutMode != WindowLayoutMode::Tile) {
            Data->LayoutMode = WindowLayoutMode::Tile;
            Data->LayoutInitDirty = true;
        }
    }
    catch (const std::exception& ex) {
        exceptions::report_and_continue(ex);
    }
    catch (...) {
        FO_UNKNOWN_EXCEPTION();
    }
}
