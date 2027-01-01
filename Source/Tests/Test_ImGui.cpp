// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ImGuiStuff.h"
#include "Settings.h"
#include "Test_ImGuiHarness.h"

TEST_CASE("PersistedImGuiLayoutIsDeferredWithoutContext", "[imgui][settings]")
{
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    CHECK_FALSE(ImGuiExt::LoadIniSettingsIfContext("[Window][Persisted]\nPos=0,0\nSize=1,1\n"));
}

TEST_CASE("ImGuiColorStyleIsChosenByName", "[imgui][settings]")
{
    using Catch::Matchers::ContainsSubstring;
    using Catch::Matchers::MessageMatches;

    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {FO_NAMESPACE scope_exit([]() noexcept {
        FO_NAMESPACE safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    auto has_colors_of {[](void (*fill_style)(ImGuiStyle*)) -> bool {
        ImGuiStyle expected {};
        fill_style(&expected);
        const ImGuiStyle& actual {ImGui::GetStyle()};

        return std::ranges::equal(actual.Colors, expected.Colors, [](const ImVec4& left, const ImVec4& right) { //
            return left.x == right.x && left.y == right.y && left.z == right.z && left.w == right.w;
        });
    }};

    ImGuiExt::ApplyColorStyle("Dark");
    CHECK(has_colors_of(&ImGui::StyleColorsDark));

    ImGuiExt::ApplyColorStyle("Classic");
    CHECK(has_colors_of(&ImGui::StyleColorsClassic));

    ImGuiExt::ApplyColorStyle("Light");
    CHECK(has_colors_of(&ImGui::StyleColorsLight));

    ImGuiExt::ApplyColorStyle("Dark");
    ImGuiExt::ApplyColorStyle("");
    CHECK(has_colors_of(&ImGui::StyleColorsLight));

    for (FO_NAMESPACE string_view word : {"Blue", "dark", "False"}) {
        CAPTURE(word);
        CHECK_THROWS_MATCHES(ImGuiExt::ApplyColorStyle(word), FO_NAMESPACE SettingsException, MessageMatches(ContainsSubstring("expected Light, Classic or Dark") && ContainsSubstring("Render.ImGuiColorStyle") && ContainsSubstring(std::string {word})));
        CHECK(has_colors_of(&ImGui::StyleColorsLight));
    }

    // The baker checks a configuration against this list, so the two may not disagree
    for (FO_NAMESPACE string_view word : FO_NAMESPACE GlobalSettings::GetSettingWords(FO_NAMESPACE SettingNames::Render_ImGuiColorStyle)) {
        CAPTURE(word);
        CHECK_NOTHROW(ImGuiExt::ApplyColorStyle(word));
    }
}

TEST_CASE("FreshProportionalStretchTableHasFiniteLayout", "[imgui][tables]")
{
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {FO_NAMESPACE scope_exit([]() noexcept {
        FO_NAMESPACE safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {800.0f, 600.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    ImGui::NewFrame();
    REQUIRE(ImGui::Begin("ProportionalTableWindow"));
    REQUIRE(ImGui::BeginTable("##FreshTable", 2, ImGuiTableFlags_SizingStretchProp));
    ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, 220.0f);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted("Key");
    ImGui::TableSetColumnIndex(1);
    ImGui::TextUnformatted("Value");
    ImGui::EndTable();
    ImGui::End();
    ImGui::Render();

    FO_NAMESPACE nptr<ImGuiWindow> window {FO_NAMESPACE ImGuiTestHarness::FindWindow("ProportionalTableWindow")};
    REQUIRE(window);
    CHECK(std::isfinite(window->DC.IdealMaxPos.x));
}

TEST_CASE("ImGuiTestHarnessPressesWidgetsByLabel", "[imgui][harness]")
{
    // The harness is what lets the panel tests take the branch behind a control, so it is pinned here
    // against a window this test owns instead of only through the panels that use it
    REQUIRE(ImGui::GetCurrentContext() == nullptr);
    ImGuiExt::Init();

    auto destroy_context {FO_NAMESPACE scope_exit([]() noexcept {
        FO_NAMESPACE safe_call([] {
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::DestroyContext();
            }
        });
    })};

    ImGuiIO& io {ImGui::GetIO()};
    io.DisplaySize = ImVec2 {800.0f, 600.0f};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    int32_t first_presses {0};
    int32_t second_presses {0};
    bool checked {false};
    bool section_body_drawn {false};

    auto draw_frame {[&] {
        ImGui::NewFrame();

        if (ImGui::Begin("HarnessWindow", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (ImGui::Button("First")) {
                first_presses++;
            }
            if (ImGui::Button("Second")) {
                second_presses++;
            }

            ImGui::Checkbox("Flag", &checked);

            if (ImGui::CollapsingHeader("Folded")) {
                section_body_drawn = true;
                ImGui::TextUnformatted("body");
            }
        }

        ImGui::End();
        ImGui::Render();
    }};

    draw_frame();
    CHECK(first_presses == 0);
    CHECK_FALSE(section_body_drawn);

    // Every press needs one frame to queue and one frame to meet the widget again
    REQUIRE(FO_NAMESPACE ImGuiTestHarness::ActivateItem("HarnessWindow", "First"));
    draw_frame();
    CHECK(first_presses == 1);

    // A second press must not be swallowed by the first one still owning the active id
    REQUIRE(FO_NAMESPACE ImGuiTestHarness::ActivateItem("HarnessWindow", "Second"));
    draw_frame();
    CHECK(second_presses == 1);

    REQUIRE(FO_NAMESPACE ImGuiTestHarness::ActivateItem("HarnessWindow", "Flag"));
    draw_frame();
    CHECK(checked);

    REQUIRE(FO_NAMESPACE ImGuiTestHarness::SetItemOpen("HarnessWindow", "Folded"));
    draw_frame();
    CHECK(section_body_drawn);

    CHECK_FALSE(FO_NAMESPACE ImGuiTestHarness::FindWindow("NoSuchWindow"));
    CHECK_FALSE(FO_NAMESPACE ImGuiTestHarness::ActivateItem("NoSuchWindow", "First"));
    CHECK_FALSE(FO_NAMESPACE ImGuiTestHarness::SetItemOpen("NoSuchWindow", "Folded"));
    CHECK(FO_NAMESPACE ImGuiTestHarness::SetWindowCollapsed("HarnessWindow", false));
}
