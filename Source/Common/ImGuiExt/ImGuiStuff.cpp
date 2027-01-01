// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ImGuiStuff.h"

#include "EngineBase.h"

FO_USING_NAMESPACE();

ScriptImGui::ScriptImGui(ptr<BaseEngine> engine) :
    Entity(engine->GetPropertyRegistrarForEdit("ImGui"), nullptr, nullptr),
    _engine {engine}
{
}

static auto ImGuiAlloc(size_t sz, void* user_data) -> void*
{
    ignore_unused(user_data);

    constexpr safe_allocator<uint8_t> allocator {};
    ptr<uint8_t> bytes {allocator.allocate(sz)};
    return bytes.get();
}

static void ImGuiFree(void* raw_mem, void* user_data)
{
    ignore_unused(user_data);

    auto bytes {cast_from_void<uint8_t*>(raw_mem)};

    if (!bytes) {
        return;
    }

    constexpr safe_allocator<uint8_t> allocator {};
    allocator.deallocate(bytes.get(), 0);
}

static void ImGuiLogError(ImGuiContext* ctx, void* user_data, const char* msg) noexcept
{
    ignore_unused(user_data);

    const ImGuiWindow* window {ctx != nullptr ? ctx->CurrentWindow : nullptr};
    logging::write(logging::type::error, "ImGui error in window '{}': {}", window != nullptr ? window->Name : "(none)", msg != nullptr ? msg : "(no message)");
}

void ImGuiExt::Init()
{
    FO_TRACE_ZONE(Gui);

    IMGUI_CHECKVERSION();
    ImGui::SetAllocatorFunctions(&ImGuiAlloc, &ImGuiFree, nullptr);
    ImGui::CreateContext();
    ImGui::GetCurrentContext()->ErrorCallback = &ImGuiLogError;
}

void ImGuiExt::ApplyColorStyle(std::string_view color_style)
{
    FO_TRACE_ZONE(Gui);

    if (color_style.empty() || color_style == "Light") {
        ImGui::StyleColorsLight();
    }
    else if (color_style == "Classic") {
        ImGui::StyleColorsClassic();
    }
    else if (color_style == "Dark") {
        ImGui::StyleColorsDark();
    }
    else {
        throw SettingsException("Unknown ImGui color style; expected Light, Classic or Dark", SettingNames::Render_ImGuiColorStyle, color_style);
    }
}

static void ImGuiOpaqueTexturesBeginMarker(const ImDrawList* draw_list, const ImDrawCmd* cmd)
{
    ignore_unused(draw_list);
    ignore_unused(cmd);
}

static void ImGuiOpaqueTexturesEndMarker(const ImDrawList* draw_list, const ImDrawCmd* cmd)
{
    ignore_unused(draw_list);
    ignore_unused(cmd);
}

void ImGuiExt::BeginOpaqueTextures(ImDrawList* draw_list)
{
    draw_list->AddCallback(ImGuiOpaqueTexturesBeginMarker, nullptr);
}

void ImGuiExt::EndOpaqueTextures(ImDrawList* draw_list)
{
    draw_list->AddCallback(ImGuiOpaqueTexturesEndMarker, nullptr);
}

auto ImGuiExt::ClassifyDrawCallback(ImDrawCallback callback) -> DrawCallbackKind
{
    if (callback == ImGuiOpaqueTexturesBeginMarker) {
        return DrawCallbackKind::OpaqueTexturesBegin;
    }
    if (callback == ImGuiOpaqueTexturesEndMarker) {
        return DrawCallbackKind::OpaqueTexturesEnd;
    }

    return DrawCallbackKind::Unknown;
}

auto ImGuiExt::LoadIniSettingsIfContext(std::string_view ini_data) -> bool
{
    FO_TRACE_ZONE(Gui);

    if (ini_data.empty() || ImGui::GetCurrentContext() == nullptr) {
        return false;
    }

    ImGui::LoadIniSettingsFromMemory(ini_data.data(), ini_data.size());
    ImGui::GetIO().WantSaveIniSettings = false;
    return true;
}
