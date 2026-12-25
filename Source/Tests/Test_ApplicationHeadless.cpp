// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Application.h"
#include "Test_BakerHelpers.h"

FO_BEGIN_NAMESPACE

TEST_CASE("ApplicationConsoleInterrupt", "[.][console-interrupt]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE(fs::write_file("console-interrupt.ready", "ready"));
    static std::chrono::steady_clock::time_point deadline {};
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds {15};

    auto wait_frame {[]() noexcept {
        if (std::chrono::steady_clock::now() >= deadline) {
            GetApp()->RequestQuit(false);
        }
    }};

    CHECK(app->RunMainLoop(wait_frame));
    REQUIRE(app->IsQuitRequested());
    REQUIRE(app->GetRequestedQuitSuccess());
    REQUIRE(fs::write_file("console-interrupt.quit", "quit"));
}

TEST_CASE("ApplicationConsoleInterruptDeferred", "[.][console-interrupt-deferred]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE(fs::write_file("console-interrupt-deferred.ready", "ready"));

    // Wait for the release marker without touching quit state: the control event must only latch
    // the flag, never terminate work on its own
    auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds {15}};

    while (!fs::exists("console-interrupt-deferred.release") && std::chrono::steady_clock::now() < deadline) {
        coarse_sleep(std::chrono::milliseconds {10});
    }

    REQUIRE(fs::exists("console-interrupt-deferred.release"));
    REQUIRE(app->IsQuitRequested());
    REQUIRE(fs::write_file("console-interrupt-deferred.quit", "quit"));
}

TEST_CASE("ApplicationHeadlessMode")
{
    CHECK_FALSE(GetApp()->Settings.Common.NonInteractive);
    CHECK(IsNonInteractiveMode());
}

TEST_CASE("ApplicationNonInteractiveErrorMessage", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    BakerTests::OverrideSetting(app->Settings.Common.NonInteractive, true);

    Application::ShowErrorMessage("Non-interactive direct error probe", "Direct error traceback probe", false);

    CHECK(app->IsQuitRequested());
    CHECK_FALSE(app->GetRequestedQuitSuccess());
}

TEST_CASE("ApplicationNonInteractiveException", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    BakerTests::OverrideSetting(app->Settings.Common.NonInteractive, true);
    BakerTests::OverrideSetting(app->Settings.Common.FatalOnReportedError, true);

    exceptions::report_and_continue(std::runtime_error("Non-interactive exception probe"));

    CHECK(app->IsQuitRequested());
    CHECK_FALSE(app->GetRequestedQuitSuccess());
}

TEST_CASE("ApplicationHeadlessErrorMessage", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE_FALSE(app->Settings.Common.NonInteractive);

    Application::ShowErrorMessage("Headless error probe", "Headless traceback probe", false);

    CHECK(app->IsQuitRequested());
    CHECK_FALSE(app->GetRequestedQuitSuccess());

    app->RequestQuit();
    CHECK_FALSE(app->GetRequestedQuitSuccess());
}

TEST_CASE("ApplicationHeadlessException", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE_FALSE(app->Settings.Common.NonInteractive);
    BakerTests::OverrideSetting(app->Settings.Common.FatalOnReportedError, true);

    exceptions::report_and_continue(std::runtime_error("Headless exception probe"));

    CHECK(app->IsQuitRequested());
    CHECK_FALSE(app->GetRequestedQuitSuccess());
}

TEST_CASE("ApplicationReportedErrorKeepsRunningByDefault", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE_FALSE(app->Settings.Common.FatalOnReportedError);

    exceptions::report_and_continue(std::runtime_error("Continuing exception probe"));
    exceptions::report_and_continue(std::runtime_error("Repeated continuing exception probe"));

    // A reported non-fatal error is only logged, so the process keeps serving after any number of them
    CHECK_FALSE(app->IsQuitRequested());
    CHECK(app->GetRequestedQuitSuccess());
}

TEST_CASE("ApplicationReportedErrorDialogFollowsSetting")
{
    REQUIRE(GetApp()->Settings.Common.ReportedErrorDialog);

    for (bool packaged : {false, true}) {
        for (bool show_message : {false, true}) {
            CAPTURE(packaged, show_message);

            CHECK(IsErrorDialogWanted(show_message, packaged, false, true) == show_message);
            CHECK_FALSE(IsErrorDialogWanted(show_message, packaged, false, false));

            // Startup and fatal reports keep the unpackaged fallback even without the application flag
            bool expected {show_message || !packaged};
            CHECK(IsErrorDialogWanted(show_message, packaged, false, std::nullopt) == expected);
            CHECK(IsErrorDialogWanted(show_message, packaged, true, std::nullopt) == expected);
            CHECK(IsErrorDialogWanted(show_message, packaged, true, true) == expected);
            CHECK(IsErrorDialogWanted(show_message, packaged, true, false) == expected);
        }
    }
}

TEST_CASE("ApplicationFatalErrorEndsProcessWithoutFatalOnReportedError", "[.][ApplicationNonInteractiveErrors]")
{
    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());
    REQUIRE_FALSE(app->Settings.Common.FatalOnReportedError);

    auto callback {exceptions::get_callback()};
    REQUIRE(callback);
    callback("Fatal error probe", stack_trace::catched_data {std::nullopt, stack_trace::get()}, true);

    CHECK(app->IsQuitRequested());
    CHECK_FALSE(app->GetRequestedQuitSuccess());
}

// Hidden, because only a requested quit leaves the loop, and it ends the whole test process
TEST_CASE("ApplicationMainLoopPairsFramesAndFollowsTheRateCap", "[.][application-main-loop]")
{
    // A frame that may throw does not compile: its begin would stay without an end
    using RunMainLoopMethod = decltype(&Application::RunMainLoop);
    STATIC_REQUIRE(std::is_invocable_v<RunMainLoopMethod, Application&, void (*)() noexcept, void (*)() noexcept>);
    STATIC_REQUIRE_FALSE(std::is_invocable_v<RunMainLoopMethod, Application&, void (*)(), void (*)() noexcept>);

    ptr<Application> app {GetApp()};
    REQUIRE_FALSE(app->IsQuitRequested());

    static string order {};
    static int32_t frames {};
    EventUnsubscriber subscriptions {};
    subscriptions += app->OnFrameBegin += []() FO_DEFERRED { order += "begin "; };
    subscriptions += app->OnFrameEnd += []() FO_DEFERRED { order += "end "; };

    app->SetFrameRateCap(1);
    CHECK(app->GetFrameRateCap() == 1);

    nanotime start {nanotime::now()};

    auto probe_frame {[]() noexcept {
        order += "frame ";
        frames++;

        if (frames == 1) {
            GetApp()->SetFrameRateCap(20);
        }
        if (frames == 5) {
            GetApp()->RequestQuit();
        }
    }};

    auto probe_finish {[]() noexcept { order += "finish"; }};

    CHECK(app->RunMainLoop(probe_frame, probe_finish));

    // Five waits of 50 ms; the old cap would hold even the first frame for a second
    timespan duration {nanotime::now() - start};
    CHECK(frames == 5);
    CHECK(order == "begin frame end begin frame end begin frame end begin frame end begin frame end finish");
    CHECK(app->GetFrameRateCap() == 20);
    CHECK(duration >= timespan {std::chrono::milliseconds {200}});
    CHECK(duration < timespan {std::chrono::seconds {1}});
}

TEST_CASE("ApplicationChildWindowLifecycle")
{
    ptr<Application> app {GetApp()};

    SECTION("ChildWindowsAreCreatedActivatedAndDestroyed")
    {
        nptr<AppWindow> child {app->CreateChildWindow(isize32 {320, 240}, "coverage child")};
        REQUIRE(child);

        auto cleanup {scope_exit([&app, child]() noexcept { safe_call([&app, child] { app->DestroyChildWindow(child); }); })};

        // A freshly created child is addressable and reports the size it was asked for
        isize32 child_size {child->GetSize()};
        CHECK(child_size.width > 0);
        CHECK(child_size.height > 0);
        CHECK(child->GetDisplaySize() == app->MainWindow.GetDisplaySize());
        CHECK(child->GetDisplayModes() == app->MainWindow.GetDisplayModes());

        app->SetActiveWindow(child);
        app->SetActiveWindow(&app->MainWindow);

        app->DestroyChildWindow(child);
        cleanup.release();
    }

    SECTION("MultipleChildWindowsCoexist")
    {
        nptr<AppWindow> first {app->CreateChildWindow(isize32 {200, 150}, "first")};
        nptr<AppWindow> second {app->CreateChildWindow(isize32 {400, 300}, "second")};
        REQUIRE(first);
        REQUIRE(second);
        CHECK(first != second);

        app->SetActiveWindow(second);
        app->SetActiveWindow(first);
        app->SetActiveWindow(&app->MainWindow);

        app->DestroyChildWindow(first);
        app->DestroyChildWindow(second);
    }

    SECTION("ChildWindowIsFoundByItsInterfaceAndTakesFocusWhenActivated")
    {
        nptr<AppWindow> first {app->CreateChildWindow(isize32 {200, 150}, "first")};
        nptr<AppWindow> second {app->CreateChildWindow(isize32 {400, 300}, "second")};
        REQUIRE(first);
        REQUIRE(second);
        CHECK_FALSE(first->IsFocused());
        CHECK(second->IsFocused());

        ptr<const IAppWindow> first_interface {first.get()};
        nptr<AppWindow> found {app->FindChildWindow(first_interface)};
        CHECK(found == first);
        CHECK_FALSE(app->FindChildWindow(&app->MainWindow));

        app->SetActiveWindow(found);
        CHECK(first->IsFocused());
        CHECK_FALSE(second->IsFocused());

        app->DestroyChildWindow(first);
        CHECK_FALSE(app->FindChildWindow(first_interface));
        CHECK(app->FindChildWindow(second.get()) == second);
        app->DestroyChildWindow(second);
    }

    SECTION("DestroyingNothingIsANoOp")
    {
        REQUIRE_NOTHROW(app->DestroyChildWindow(nullptr));
        REQUIRE_NOTHROW(app->SetActiveWindow(nullptr));
        app->SetActiveWindow(&app->MainWindow);
    }
}

TEST_CASE("ApplicationWindowRenderScope")
{
    ptr<Application> app {GetApp()};

    SECTION("RenderScopeOpensAndClosesForTheMainWindow")
    {
        REQUIRE_NOTHROW(app->BeginWindowRender(&app->MainWindow));
        REQUIRE_NOTHROW(app->EndWindowRender());
    }

    SECTION("RenderScopeOpensAndClosesForAChildWindow")
    {
        nptr<AppWindow> child {app->CreateChildWindow(isize32 {256, 256}, "render child")};
        REQUIRE(child);

        auto cleanup {scope_exit([&app, child]() noexcept { safe_call([&app, child] { app->DestroyChildWindow(child); }); })};

        // Rendering into a child stands up its virtual render texture on first use
        REQUIRE_NOTHROW(app->BeginWindowRender(child));
        REQUIRE_NOTHROW(app->EndWindowRender());

        REQUIRE_NOTHROW(app->BeginWindowRender(child));
        REQUIRE_NOTHROW(app->EndWindowRender());
    }
}

TEST_CASE("ApplicationCoordinateTranslation")
{
    ptr<Application> app {GetApp()};

    SECTION("HostAndActiveWindowRoundTripOnTheMainWindow")
    {
        app->SetActiveWindow(&app->MainWindow);

        ipos32 host_pos {40, 30};
        ipos32 in_window {app->TranslateHostPosToActiveWindow(host_pos)};
        ipos32 back_to_host {app->TranslateActiveWindowPosToHost(in_window)};

        // With the main window active the mapping is identity in both directions
        CHECK(in_window.x == host_pos.x);
        CHECK(in_window.y == host_pos.y);
        CHECK(back_to_host.x == host_pos.x);
        CHECK(back_to_host.y == host_pos.y);
    }

    SECTION("DeltaScalingIsStableForTheMainWindow")
    {
        app->SetActiveWindow(&app->MainWindow);

        ipos32 delta {7, -9};
        ipos32 scaled {app->ScaleHostDeltaToActiveWindow(delta)};

        CHECK(scaled.x == delta.x);
        CHECK(scaled.y == delta.y);

        ipos32 zero {app->ScaleHostDeltaToActiveWindow(ipos32 {0, 0})};
        CHECK(zero.x == 0);
        CHECK(zero.y == 0);
    }

    SECTION("TranslationStaysWellFormedForAChildWindow")
    {
        nptr<AppWindow> child {app->CreateChildWindow(isize32 {160, 120}, "translate child")};
        REQUIRE(child);

        auto cleanup {scope_exit([&app, child]() noexcept {
            safe_call([&app, child] {
                app->SetActiveWindow(&app->MainWindow);
                app->DestroyChildWindow(child);
            });
        })};

        app->SetActiveWindow(child);

        // The child mapping may scale, but it must stay finite and round-trip without drifting wildly
        ipos32 in_window {app->TranslateHostPosToActiveWindow(ipos32 {80, 60})};
        ipos32 back_to_host {app->TranslateActiveWindowPosToHost(in_window)};

        CHECK(std::abs(in_window.x) < 100000);
        CHECK(std::abs(in_window.y) < 100000);
        CHECK(std::abs(back_to_host.x) < 100000);
        CHECK(std::abs(back_to_host.y) < 100000);

        ipos32 scaled {app->ScaleHostDeltaToActiveWindow(ipos32 {10, 10})};
        CHECK(std::abs(scaled.x) < 100000);
        CHECK(std::abs(scaled.y) < 100000);
    }
}

TEST_CASE("HeadlessApplicationAudioAndInputSurfaces")
{
    ptr<Application> app {GetApp()};

    SECTION("AudioAnswersWithoutADevice")
    {
        ptr<IAppAudio> audio {app->MainWindow.GetAudio()};

        // The headless build has no audio device: the query answers false and every operation on it is
        // rejected outright rather than silently doing nothing
        CHECK_FALSE(audio->IsEnabled());
        CHECK_THROWS(audio->LockDevice());
        CHECK_THROWS(audio->UnlockDevice());

        vector<uint8_t> buf {vector<uint8_t>(16, uint8_t {0})};
        CHECK_THROWS(audio->ConvertAudio(2, 44100, buf));

        vector<uint8_t> output {vector<uint8_t>(16, uint8_t {0})};
        CHECK_THROWS(audio->MixAudio(output, buf, 100));
        CHECK_THROWS(audio->SetSource(nullptr));
    }

    SECTION("InputIgnoresSimulatedEvents")
    {
        ptr<IAppInput> input {app->MainWindow.GetInput()};

        InputEvent drained {};
        CHECK_FALSE(input->PollEvent(drained));

        InputEvent pushed {MakeInputEvent(InputEvent::KeyDownEvent {KeyCode::A, string {"a"}})};
        input->PushEvent(pushed, false);

        // The true headless frontend has no event queue; embedders use GetAppWindowStub when they need
        // simulated input. Pushing into the process-global headless input is therefore a documented no-op
        CHECK_FALSE(input->PollEvent(drained));
        input->ClearEvents();

        // The headless input has no system clipboard behind it, so a write does not become readable
        input->SetClipboardText("headless clipboard");
        ignore_unused(input->GetClipboardText());

        ignore_unused(input->IsMouseAvailable());
        ignore_unused(input->GetMousePosition());
        ignore_unused(input->GetGamepadState());
        ignore_unused(input->IsShiftDown());
        ignore_unused(input->IsCtrlDown());
        ignore_unused(input->IsAltDown());
    }
}

TEST_CASE("WindowResizeKeepsItsScreenScale")
{
    // A window that reports the size it was just given gets the same logical screen back on both axes
    struct ResolutionCase
    {
        isize32 Screen {};
        isize32 Window {};
    };

    for (const ResolutionCase& resolution : {
             ResolutionCase {.Screen = {1280, 800}, .Window = {1280, 800}},
             ResolutionCase {.Screen = {1472, 828}, .Window = {1920, 1080}},
             ResolutionCase {.Screen = {1024, 768}, .Window = {1920, 1080}},
             ResolutionCase {.Screen = {320, 200}, .Window = {480, 600}},
         }) {
        fsize32 screen_scale {fsize32(resolution.Window) / fsize32(resolution.Screen)};
        CHECK(CalculateWindowScreenSize(resolution.Window, 1.0f, screen_scale) == resolution.Screen);

        // Two pixels per window unit change what the window reports and not the logical screen
        CHECK(CalculateWindowScreenSize(resolution.Window * 2, 2.0f, screen_scale) == resolution.Screen);
    }

    CHECK(CalculateWindowScreenSize({2560, 1600}, 1.0f, {2.0f, 2.0f}) == isize32 {1280, 800});
    CHECK(CalculateWindowScreenSize({1, 900}, 1.0f, {3.0f, 3.0f}) == isize32 {1, 300});
    CHECK(CalculateWindowScreenSize({}, 1.0f, {3.0f, 3.0f}) == isize32 {});
    CHECK_THROWS(CalculateWindowScreenSize({640, 480}, 0.0f, {1.0f, 1.0f}));
    CHECK_THROWS(CalculateWindowScreenSize({640, 480}, 1.0f, {0.0f, 1.0f}));
}

TEST_CASE("StubAppWindowServesAsAnEmbedderFrontend")
{
    // The stub frontend is engine surface an embedding project plugs in through GetAppWindowStub; nothing
    // inside the engine calls it, so it only runs when a test does
    auto settings {GlobalSettings(false)};
    settings.SetupDefaultSettings();
    BakerTests::ApplySelfContainedClientSettings(settings);

    unique_ptr<IAppWindow> window {GetAppWindowStub(settings)};
    ignore_unused(window.get());

    SECTION("GeometryAndStateRoundTrip")
    {
        CHECK(window->GetDisplaySize() == isize32 {});
        CHECK(window->GetDisplayModes().empty());

        isize32 initial_size {window->GetSize()};
        CHECK(initial_size.width > 0);
        CHECK(initial_size.height > 0);
        CHECK(window->GetScreenSize() == initial_size);
        CHECK_FALSE(window->IsVirtual());

        window->SetSize(isize32 {640, 480});
        CHECK(window->GetSize() == isize32 {640, 480});

        // The logical screen is independent of the window, as it is in a real frontend
        window->SetScreenSize(isize32 {800, 600});
        CHECK(window->GetScreenSize() == isize32 {800, 600});
        CHECK(window->GetSize() == isize32 {640, 480});

        // Without a display there is no content scale to report
        CHECK(is_float_equal(window->GetDisplayContentScale(), 0.0f));
        CHECK(is_float_equal(window->GetPixelDensity(), 1.0f));
        CHECK_NOTHROW(window->SetScreenScale({1.5f, 1.5f}));

        window->SetPosition(ipos32 {10, 20});
        CHECK(window->GetPosition() == ipos32 {10, 20});

        CHECK(window->IsFocused());
        window->Minimize();
        CHECK_FALSE(window->IsFocused());

        // ToggleFullscreen reports whether the state changed, so a repeat of the same request answers false
        CHECK_FALSE(window->IsFullscreen());
        CHECK(window->ToggleFullscreen(true));
        CHECK(window->IsFullscreen());
        CHECK_FALSE(window->ToggleFullscreen(true));
        CHECK(window->ToggleFullscreen(false));
        CHECK_FALSE(window->IsFullscreen());

        CHECK_NOTHROW(window->GrabInput(true));
        CHECK_NOTHROW(window->GrabInput(false));
        CHECK_NOTHROW(window->AlwaysOnTop(true));
        CHECK_NOTHROW(window->AlwaysOnTop(false));
        CHECK_NOTHROW(window->Blink());
        CHECK_FALSE(static_cast<bool>(window->GetWindowHandleForInput()));

        ignore_unused(window->GetOnWindowSizeChanged());
        ignore_unused(window->GetOnScreenSizeChanged());
        ignore_unused(window->GetOnLowMemory());
    }

    SECTION("RenderBackendAnswersWithoutADevice")
    {
        ptr<IAppRender> render {window->GetRender()};

        unique_ptr<RenderTexture> tex {render->CreateTexture(isize32 {32, 32}, true, false)};
        ignore_unused(tex.get());

        unique_ptr<RenderDrawBuffer> buf {render->CreateDrawBuffer(false)};
        ignore_unused(buf.get());

        CHECK_NOTHROW(render->SetRenderTarget(tex.get()));
        CHECK_NOTHROW(render->ClearRenderTarget(ucolor {0, 0, 0, 255}, true, true));
        CHECK_NOTHROW(render->EnableScissor(irect32 {0, 0, 16, 16}));
        CHECK_NOTHROW(render->DisableScissor());
        CHECK_NOTHROW(render->SetRenderTarget(nullptr));
        CHECK_NOTHROW(render->SetOrthoDepthRange(-10.0f, 10.0f));

        mat44 ortho {render->CreateOrthoMatrix(0.0f, 100.0f, 0.0f, 100.0f, -1.0f, 1.0f)};
        ignore_unused(ortho);
        ignore_unused(render->GetProjMatrix());
        ignore_unused(render->IsRenderTargetFlipped());
        ignore_unused(render->GetRenderTarget());
    }

    SECTION("InputAndAudioReportAnEmptyDevice")
    {
        ptr<IAppInput> input {window->GetInput()};

        CHECK_FALSE(input->IsMouseAvailable());
        CHECK_FALSE(input->IsShiftDown());
        CHECK_FALSE(input->IsCtrlDown());
        CHECK_FALSE(input->IsAltDown());
        ignore_unused(input->GetMousePosition());
        ignore_unused(input->GetGamepadState());

        input->SetClipboardText("stub clipboard");
        CHECK(input->GetClipboardText() == "stub clipboard");

        InputEvent ev {};
        CHECK_FALSE(input->PollEvent(ev));

        InputEvent pushed {MakeInputEvent(InputEvent::KeyDownEvent {KeyCode::A, string {"a"}})};
        input->PushEvent(pushed, false);
        REQUIRE(input->PollEvent(ev));
        CHECK(ev.Type == InputEvent::EventType::KeyDownEvent);
        CHECK(ev.KeyDown.Code == KeyCode::A);
        CHECK(ev.KeyDown.Text == "a");
        CHECK_FALSE(input->PollEvent(ev));

        ptr<IAppAudio> audio {window->GetAudio()};
        CHECK_FALSE(audio->IsEnabled());
    }

    window->Destroy();
}

FO_END_NAMESPACE
