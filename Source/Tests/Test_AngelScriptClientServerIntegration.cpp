// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#if FO_ANGELSCRIPT_SCRIPTING

#include "Test_ClientServerIntegrationHelpers.h"

FO_BEGIN_NAMESPACE

using namespace TestClientServerIntegration;

// Remote calls write the script globals on server workers, so a read from the test thread has to stop the server
static auto ReadServerValue(ptr<ServerEngine> server, string_view func_name, int32_t& value) -> bool
{
    if (!server->Lock(timespan {std::chrono::seconds {60}})) {
        return false;
    }

    auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

    return server->CallFunc(server->Hashes.to_hashed_string(func_name), value);
}

TEST_CASE("AngelScriptClientAndServerHandshakeOverInterthreadTransport")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    CHECK(GetServerConnectionCount(server) == 0);
    CHECK_FALSE(client->IsConnecting());
    CHECK_FALSE(client->IsConnected());
    CHECK_FALSE(static_cast<bool>(client->GetCurPlayer()));

    auto get_client_func_name {[&client](string_view name) { return client->Hashes.to_hashed_string(name); }};

    int connecting_calls {0};
    int connected_calls {0};
    int login_success_calls {0};
    int disconnected_calls {0};

    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetConnectingCalls"), connecting_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetConnectedCalls"), connected_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetLoginSuccessCalls"), login_success_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetDisconnectedCalls"), disconnected_calls));

    CHECK(connecting_calls == 0);
    CHECK(connected_calls == 0);
    CHECK(login_success_calls == 0);
    CHECK(disconnected_calls == 0);

    auto login_call {client->Hashes.to_hashed_string("UnitTestLogin")};
    CHECK_THROWS_AS(client->SendRemoteCall(login_call, client, {}, RemoteCallAudience::Owner), VerificationException);
    CHECK(client->GetConnection()->OutBuf->IsEmpty());

    client->Connect();

    REQUIRE(WaitForConnected(client, server));

    CHECK(client->IsConnected());
    CHECK_FALSE(client->IsConnecting());
    REQUIRE(static_cast<bool>(client->GetCurPlayer()));
    CHECK(client->GetConnection()->GetBytesSend() > 0);
    CHECK(client->GetConnection()->GetBytesReceived() > 0);
    CHECK(GetServerConnectionCount(server) == 1);

    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetConnectingCalls"), connecting_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetConnectedCalls"), connected_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetLoginSuccessCalls"), login_success_calls));
    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetDisconnectedCalls"), disconnected_calls));

    CHECK(connecting_calls >= 1);
    CHECK(connected_calls >= 1);
    CHECK(login_success_calls == 0);
    CHECK(disconnected_calls == 0);

    client->Disconnect();

    REQUIRE(WaitForDisconnected(client, server));

    CHECK_FALSE(client->IsConnecting());
    CHECK_FALSE(client->IsConnected());
    CHECK_FALSE(static_cast<bool>(client->GetCurPlayer()));
    CHECK(GetServerConnectionCount(server) == 0);

    REQUIRE(client->CallFunc(get_client_func_name("ClientServerIntegrationClient::UnitTestGetDisconnectedCalls"), disconnected_calls));
    CHECK(disconnected_calls >= 1);

    CHECK_THROWS_AS(client->SendRemoteCall(login_call, client, {}, RemoteCallAudience::Owner), VerificationException);
    CHECK(client->GetConnection()->OutBuf->IsEmpty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    CHECK(client->IsConnected());
    CHECK(GetServerConnectionCount(server) == 1);
}

TEST_CASE("AngelScriptClientLogsInThroughARemoteCall")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    // The connected-but-not-logged-in session only accepts a remote call, which is how a real client logs in
    REQUIRE(client->CallFunc<void>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendLogin")));

    int32_t login_success_calls {0};
    bool logged_in {false};

    for (int32_t i {0}; i < 2000 && !logged_in; i++) {
        client->MainLoop();

        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetLoginSuccessCalls"), login_success_calls));
        logged_in = login_success_calls >= 1;

        if (!logged_in) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(logged_in);
    CHECK(login_success_calls >= 1);

    int32_t server_login_calls {0};
    REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetLoginCalls", server_login_calls));
    CHECK(server_login_calls == 1);

    CHECK(client->IsConnected());
    REQUIRE(static_cast<bool>(client->GetCurPlayer()));

    // The login reply leaves the server before the remote call reaches SwitchCritter, so the client can see success first
    int32_t switched_critters {0};

    for (int32_t i {0}; i < 2000 && switched_critters == 0; i++) {
        REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetSwitchedCritters", switched_critters));

        if (switched_critters == 0) {
            client->MainLoop();
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(switched_critters == 1);

    // The controlled critter arrives over the wire, so the client ends up with a chosen critter of its own
    bool has_chosen {false};

    for (int32_t i {0}; i < 2000 && !has_chosen; i++) {
        client->MainLoop();
        has_chosen = static_cast<bool>(client->GetChosen());

        if (!has_chosen) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(has_chosen);

    // Player commands round-trip: the client sends move and direction, the server validates and applies them
    int32_t drive_result {-1};

    for (int32_t i {0}; i < 2000 && drive_result != 0; i++) {
        client->MainLoop();
        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestDriveChosen"), drive_result));

        if (drive_result != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(drive_result == 0);

    for (int32_t i {0}; i < 200; i++) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    int32_t npc_critters {0};
    REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetNpcCritters", npc_critters));
    CHECK(npc_critters == 1);

    int32_t write_result {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestWriteChosenProperty"), write_result));
    CHECK(write_result == 0);

    int32_t client_property_mismatch {-1};

    for (int32_t i {0}; i < 1000 && client_property_mismatch == -1; i++) {
        client->MainLoop();
        REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetClientPropertyMismatch", client_property_mismatch));
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    CHECK(client_property_mismatch == 0);

    // Drive the server-side world steps through the second remote call, so each one runs with proper cover
    for (int32_t step {0}; step < 6; step++) {
        REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), step));

        for (int32_t i {0}; i < 100; i++) {
            client->MainLoop();
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    int32_t client_pings {0};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetClientPings"), client_pings));
    CHECK(client_pings == 42);

    // The login handler pushes the controlled critter's inventory down as a separate item payload, and
    // those views must not present themselves as items lying on a map hex
    int32_t received_items {0};
    int32_t received_map_owned_items {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetReceivedItemCount"), received_items));
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetReceivedMapOwnedItemCount"), received_map_owned_items));
    CHECK(received_items > 0);
    CHECK(received_map_owned_items == 0);

    // The login moves an item of the watched NPC into its equipped slot, and the client finds that item in the
    // NPC's public inventory rather than presenting it as an item lying on a map hex
    int32_t observed_move_items {0};
    int32_t observed_move_map_owned_items {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetObservedMoveItemCount"), observed_move_items));
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetObservedMoveMapOwnedItemCount"), observed_move_map_owned_items));
    CHECK(observed_move_items > 0);
    CHECK(observed_move_map_owned_items == 0);

    // Movement and property writes from the client side enter the server through their own message
    // handlers, which nothing else in the suite reaches
    int32_t movement_result {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestDriveChosenMovement"), movement_result));
    CHECK(movement_result == 0);

    for (int32_t i {0}; i < 200; i++) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    // Every wire-representable argument shape, sent to the server and echoed back
    int32_t every_arg_result {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendEveryArg"), every_arg_result));
    CHECK(every_arg_result == 0);

    int32_t every_arg_echoes {0};

    for (int32_t i {0}; i < 500 && every_arg_echoes == 0; i++) {
        client->MainLoop();
        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetEveryArgEchoes"), every_arg_echoes));

        if (every_arg_echoes == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(every_arg_echoes == 1);

    int32_t every_arg_echo_mismatch {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetEveryArgEchoMismatch"), every_arg_echo_mismatch));
    CHECK(every_arg_echo_mismatch == 0);

    int32_t every_arg_calls {0};
    REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetEveryArgCalls", every_arg_calls));
    CHECK(every_arg_calls == 1);

    int32_t every_arg_mismatch {-1};
    REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetEveryArgMismatch", every_arg_mismatch));
    CHECK(every_arg_mismatch == 0);

    int32_t world_steps {0};
    REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetWorldSteps", world_steps));
    CHECK(world_steps == 6);

    // The world arrives asynchronously and the instrumented build is much slower, so the inspection polls
    // instead of asserting on the first attempt
    int32_t inspect_result {-1};

    for (int32_t i {0}; i < 1000 && inspect_result != 0; i++) {
        client->MainLoop();
        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestInspectChosenWorld"), inspect_result));

        if (inspect_result != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(inspect_result == 0);

    // Server-initiated swaps must update both inventory views. Predicted local
    // swaps already moved the peer, so the authoritative echo must be harmless
    auto chosen {client->GetChosen()};
    REQUIRE(chosen);
    auto item_mark {client->GetPropertyRegistrar(client->Hashes.to_hashed_string("Item"))->FindProperty("UnitTestItemMark")};
    REQUIRE(item_mark);

    for (int32_t step = 7; step <= 9; step++) {
        if (step == 9) {
            for (auto& item : chosen->GetInvItems()) {
                const auto mark {item->GetProperties()->GetValue<int32_t>(item_mark)};
                if (mark == 71 || mark == 72) {
                    item->SetCritterSlot(mark == 72 ? TEST_MAIN_SLOT : CritterItemSlot::Inventory);
                }
            }
        }

        REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), step));
        bool slots_match {false};

        for (int32_t tick = 0; tick < 1000 && !slots_match; tick++) {
            client->MainLoop();
            int32_t main_count {0};
            int32_t main_mark {0};
            int32_t inventory_peer_count {0};

            for (auto& item : chosen->GetInvItems()) {
                const auto mark {item->GetProperties()->GetValue<int32_t>(item_mark)};
                if (item->GetCritterSlot() == TEST_MAIN_SLOT) {
                    main_count++;
                    main_mark = mark;
                }
                if ((mark == 71 || mark == 72) && item->GetCritterSlot() == CritterItemSlot::Inventory) {
                    inventory_peer_count++;
                }
            }

            int32_t swap_pings {0};
            REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetClientPings"), swap_pings));
            slots_match = swap_pings == 42 + step - 6 && main_count == 1 && inventory_peer_count == 1 && main_mark == (step == 8 ? 71 : 72);
            if (!slots_match) {
                coarse_sleep(std::chrono::milliseconds {2});
            }
        }

        CHECK(slots_match);
    }

    // Fog of war is a client-only path: the mapper's map view returns from PrepareFogToDraw before it
    // starts, so the shapes and their draw slots are only reachable from a session map
    {
        auto session_map {client->GetCurMap()};
        REQUIRE(session_map);
        ptr<MapView> map_view {session_map};

        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        // A hex-anchored shape and one that follows the chosen critter are the two ways a fog layer is made
        REQUIRE_NOTHROW(ignore_unused(map_view->AddFog(mpos {8, 8}, DrawOrderType::Light, nullptr).get()));
        REQUIRE_NOTHROW(ignore_unused(map_view->AddFog(client->GetChosen(), DrawOrderType::Light, nullptr).get()));
        REQUIRE_NOTHROW(map_view->RebuildFog());

        for (int32_t frame {0}; frame < 4; frame++) {
            ImGui::NewFrame();
            REQUIRE_NOTHROW(map_view->Process());
            REQUIRE_NOTHROW(map_view->DrawMap());
            ImGui::Render();
        }

        // Scrolling walks hexes in and out of the view field, which is what runs the per-hex show/hide
        // bookkeeping over real content instead of an empty viewport
        for (const mpos& center : {mpos {4, 4}, mpos {12, 12}, mpos {8, 4}, mpos {10, 10}}) {
            REQUIRE_NOTHROW(map_view->InstantScrollTo(center));

            ImGui::NewFrame();
            REQUIRE_NOTHROW(map_view->Process());
            REQUIRE_NOTHROW(map_view->DrawMap());
            ImGui::Render();
        }

        // A smooth scroll advances over frames rather than snapping, and zoom rebuilds the view field
        REQUIRE_NOTHROW(map_view->ScrollToHex(mpos {6, 6}, ipos16 {0, 0}, 20, true));

        for (float32_t zoom : {1.5f, 0.75f, 1.0f}) {
            REQUIRE_NOTHROW(map_view->ChangeZoom(zoom, fpos32 {0.5f, 0.5f}));

            ImGui::NewFrame();
            REQUIRE_NOTHROW(map_view->Process());
            REQUIRE_NOTHROW(map_view->DrawMap());
            ImGui::Render();
        }

        // A sub-layer set on a server item reaches the client as its offset does, and a value that arrives after
        // the item is drawn moves its sprite: the item world step 0 drops beside the login's one comes out after it
        nptr<ItemHexView> login_item {};
        nptr<ItemHexView> dropped_item {};

        for (ptr<ItemHexView> hex_item : map_view->GetItemsOnHex(mpos {10, 10})) {
            if (hex_item->GetDrawOrderSubLayer() == 3) {
                login_item = hex_item;
            }
            else if (hex_item->GetDrawOrderSubLayer() == 5) {
                dropped_item = hex_item;
            }
        }

        REQUIRE(login_item);
        REQUIRE(dropped_item);
        REQUIRE_NOTHROW(map_view->InstantScrollTo(mpos {10, 10}));

        ImGui::NewFrame();
        REQUIRE_NOTHROW(map_view->Process());
        REQUIRE_NOTHROW(map_view->DrawMap());
        ImGui::Render();

        REQUIRE(login_item->IsMapSpriteVisible());
        REQUIRE(dropped_item->IsMapSpriteVisible());
        CHECK(dropped_item->GetMapSprite()->GetSortValue() > login_item->GetMapSprite()->GetSortValue());

        // A scroll rebuilds every sprite from current values, so the new value is also written where no rebuild
        // follows: the sprite has to move by itself
        dropped_item->SetDrawOrderSubLayer(1);

        ImGui::NewFrame();
        REQUIRE_NOTHROW(map_view->Process());
        REQUIRE_NOTHROW(map_view->DrawMap());
        ImGui::Render();

        REQUIRE(dropped_item->IsMapSpriteVisible());
        CHECK(dropped_item->GetMapSprite()->GetSortValue() < login_item->GetMapSprite()->GetSortValue());
    }

    // A static item the server drops from this map instance has to leave the client's map view without a reload
    {
        auto session_map {client->GetCurMap()};
        REQUIRE(session_map);
        ptr<MapView> map_view {session_map};

        REQUIRE(static_cast<bool>(map_view->GetItem(STATIC_ITEM_ID)));

        auto drive_world_step {[&client](int32_t step) {
            REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), step));

            for (int32_t i {0}; i < 200; i++) {
                client->MainLoop();
                std::this_thread::sleep_for(std::chrono::milliseconds {2});
            }
        }};

        drive_world_step(6);
        CHECK_FALSE(static_cast<bool>(map_view->GetItem(STATIC_ITEM_ID)));
        CHECK(map_view->GetItemsOnHex(STATIC_ITEM_HEX).empty());

        // Removal is one-way: nothing the server can say afterwards puts it back on this loaded map
        drive_world_step(6);
        CHECK_FALSE(static_cast<bool>(map_view->GetItem(STATIC_ITEM_ID)));
        CHECK(map_view->GetItemsOnHex(STATIC_ITEM_HEX).empty());
    }

    // The other half of the contract: a client that loads the map while the item is already removed must
    // never build it into the view, rather than building it and taking it out again
    {
        auto map_proto {client->GetProtoMap(client->Hashes.to_hashed_string("UnitTestSharedMap"))};
        REQUIRE(map_proto);

        isize32 screen_size {client->SprMngr.GetScreenSize()};

        auto load_view {[&](bool with_removal) {
            auto map_view {safe_alloc::make_refcounted<MapView>(client, ident_t {9001}, map_proto.as_ptr(), screen_size)};
            auto destroy_view {scope_exit([&map_view]() noexcept { safe_call([&map_view] { map_view->DestroySelf(); }); })};

            if (with_removal) {
                map_view->SetRemovedStaticItemIds(vector<ident_t> {STATIC_ITEM_ID});
            }

            REQUIRE_NOTHROW(map_view->StartStaticDataLoading());
            REQUIRE(map_view->ContinueStaticDataLoading(std::nullopt));
            return static_cast<bool>(map_view->GetItem(STATIC_ITEM_ID));
        }};

        // Without the removal the same load does produce the view, so the check above is not vacuous
        CHECK(load_view(false));
        CHECK_FALSE(load_view(true));
    }

    // The server diagnostic panels only have real rows to render once a world exists, which is exactly the
    // state this session leaves behind: a logged-in player, a location with a map, critters and items
    {
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        ImGuiExt::Init();

        auto destroy_context {scope_exit([]() noexcept {
            safe_call([] {
                if (ImGui::GetCurrentContext() != nullptr) {
                    ImGui::DestroyContext();
                }
            });
        })};

        ImGuiIO& io {ImGui::GetIO()};
        io.DisplaySize = ImVec2 {1280.0f, 720.0f};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

        // Collapsing headers opt out of the log auto-expansion, so the root panels are seeded open by hand;
        // otherwise the per-map, per-critter and per-item rows never render even with a populated world
        constexpr std::array ROOT_PANEL_IDS {"Info", "Performance details", "###Players", "###NotLoggedInPlayers", "###Locations", "Data base"};

        for (int32_t frame {0}; frame < 3; frame++) {
            ImGui::NewFrame();

            if (ImGui::Begin("ServerDiagnostics")) {
                ptr<ImGuiWindow> window {ImGui::GetCurrentWindow()};

                for (string_view panel_id : ROOT_PANEL_IDS) {
                    window->StateStorage.SetInt(ImGui::GetID(panel_id.data(), panel_id.data() + panel_id.size()), 1);
                }

                ImGui::LogToBuffer(12);
                REQUIRE_NOTHROW(server->DrawGui());
                ImGui::LogFinish();
            }

            ImGui::End();
            ImGui::Render();
        }
    }

    client->Disconnect();
    REQUIRE(WaitForDisconnected(client, server));
}

TEST_CASE("AngelScriptServerSurvivesRemoteCallHandlerFaultWithoutExceptionReport")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    REQUIRE(client->CallFunc<void>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendLogin")));

    auto pump {[&](int32_t iterations) {
        for (int32_t i {0}; i < iterations; i++) {
            client->MainLoop();
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }};

    auto read_world_steps {[&]() {
        int32_t world_steps {-1};
        REQUIRE(ReadServerValue(server, "ClientServerIntegrationServer::UnitTestGetWorldSteps", world_steps));
        return world_steps;
    }};

    bool has_chosen {false};

    for (int32_t i {0}; i < 2000 && !has_chosen; i++) {
        pump(1);
        has_chosen = static_cast<bool>(client->GetChosen());
    }

    REQUIRE(has_chosen);

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    // The step value the script divides by is the peer's own choice, so one payload makes the handler fault
    constexpr int32_t faulting_step {31337};
    REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), faulting_step));

    for (int32_t i {0}; i < 2000 && read_world_steps() < 1; i++) {
        pump(1);
    }

    CHECK(read_world_steps() == 1);
    CHECK(exception_reports.load() == 0);

    // The faulted call neither ends the connection nor stops the next call from being served
    REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), 1));

    for (int32_t i {0}; i < 2000 && read_world_steps() < 2; i++) {
        pump(1);
    }

    CHECK(read_world_steps() == 2);
    CHECK(client->IsConnected());
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("AngelScriptTwoClientsShareOneMapSession")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto first_settings {MakeClientTestSettings(port)};
    auto second_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto first {TestClientServerIntegration::MakeClientEngine(first_settings)};
    auto second {TestClientServerIntegration::MakeClientEngine(second_settings)};

    auto shutdown {scope_exit([&server, &first, &second]() noexcept {
        safe_call([&second] { second->Shutdown(); });
        safe_call([&first] { first->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    auto login {[&server](ptr<ClientEngine> client, size_t expected_connections) {
        client->Connect();
        REQUIRE(WaitForConnected(client, server, expected_connections));
        REQUIRE(client->CallFunc<void>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendLogin")));

        for (int32_t i {0}; i < 2000; i++) {
            client->MainLoop();

            if (client->GetChosen()) {
                return true;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return false;
    }};

    REQUIRE(login(first.as_ptr(), 1));
    REQUIRE(login(second.as_ptr(), 2));

    // Both sessions land on their own map instance, so each still sees exactly one player critter of its
    // own; what this drives is the server fanning world state out to two independent player views at once
    for (int32_t i {0}; i < 300; i++) {
        first->MainLoop();
        second->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    int32_t first_result {-1};
    int32_t second_result {-1};

    for (int32_t i {0}; i < 1000 && (first_result != 0 || second_result != 0); i++) {
        first->MainLoop();
        second->MainLoop();
        REQUIRE(first->CallFunc(first->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestInspectChosenWorld"), first_result));
        REQUIRE(second->CallFunc(second->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestInspectChosenWorld"), second_result));

        if (first_result != 0 || second_result != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    CHECK(first_result == 0);
    CHECK(second_result == 0);

    // Dropping one session must not disturb the other
    first->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 1));

    for (int32_t i {0}; i < 100; i++) {
        second->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    CHECK(second->IsConnected());
    CHECK(static_cast<bool>(second->GetChosen()));

    second->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("AngelScriptObserversClientCallReachesObserversInsteadOfTheOwnPlayer")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    // Both sessions share one map, which the login reaches only on the single logic worker
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto observed_settings {MakeClientTestSettings(port)};
    auto observer_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto observed {TestClientServerIntegration::MakeClientEngine(observed_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};

    auto shutdown {scope_exit([&server, &observed, &observer]() noexcept {
        safe_call([&observer] { observer->Shutdown(); });
        safe_call([&observed] { observed->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);
    REQUIRE(LogInSharedMapSession(observed, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, observed, server, 2));

    // Seeing the observed critter is what puts the observer's player among that critter's observers
    ident_t observed_id {observed->GetChosen()->GetId()};
    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return static_cast<bool>(FindMapCritter(observer, observed_id)); }));

    auto read_pings {[](ptr<ClientEngine> client) {
        int32_t pings {-1};
        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetClientPings"), pings));
        return pings;
    }};

    REQUIRE(observed->CallFunc<void, int32_t>(observed->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), 10));
    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return read_pings(observed) >= 1 && read_pings(observer) >= 100; }));

    // A misrouted observers copy would precede the owner's own call on its connection, so the count is final
    CHECK(read_pings(observed) == 1);
    CHECK(read_pings(observer) == 100);
}

// One client item-move notification, read while the moved item view is live
struct ClientServerItemMoveRecord
{
    ident_t CritterId {};
    ident_t ItemId {};
    int32_t ItemMark {};
    CritterItemSlot FromSlot {};
    CritterItemSlot ToSlot {};
    bool LocalCall {};
    bool ItemInToSlot {};
};

TEST_CASE("AngelScriptClientReportsServerAndLocalItemSlotMoves")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};
    vector<ClientServerItemMoveRecord> moves {};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    auto item_mark {client->GetPropertyRegistrar(client->Hashes.to_hashed_string("Item"))->FindProperty("UnitTestItemMark")};
    REQUIRE(item_mark);

    // Arguments are entity handles and plain values; the item view is inspected here, while it is still live
    Entity::EventCallbackData move_observer {};
    move_observer.Callback = [&moves, item_mark](FuncCallData& call) {
        nptr<Entity> cr_entity {*cast_from_void<Entity**>(call.ArgsData[0])};
        nptr<Entity> item_entity {*cast_from_void<Entity**>(call.ArgsData[1])};
        auto cr {cr_entity.dyn_cast<CritterView>()};
        auto item {item_entity.dyn_cast<ItemView>()};

        ClientServerItemMoveRecord move {};
        move.FromSlot = *cast_from_void<CritterItemSlot*>(call.ArgsData[2]);
        move.ToSlot = *cast_from_void<CritterItemSlot*>(call.ArgsData[3]);
        move.LocalCall = *cast_from_void<bool*>(call.ArgsData[4]);

        if (cr) {
            move.CritterId = cr->GetId();
        }

        if (cr && item) {
            move.ItemId = item->GetId();
            move.ItemMark = item->GetProperties()->GetValue<int32_t>(item_mark);
            move.ItemInToSlot = cr->GetInvItem(item->GetId()) == item && item->GetCritterSlot() == move.ToSlot;
        }

        moves.emplace_back(move);
        return Entity::EventResult::ContinueChain;
    };

    move_observer.SubscriptionPtr = reinterpret_cast<uintptr_t>(&moves);
    client->OnCritterItemMoved.Subscribe(std::move(move_observer));

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    REQUIRE(client->CallFunc<void>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendLogin")));

    bool has_chosen {false};

    for (int32_t i {0}; i < 2000 && !has_chosen; i++) {
        client->MainLoop();
        has_chosen = static_cast<bool>(client->GetChosen());

        if (!has_chosen) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    REQUIRE(has_chosen);

    // The login also moves an item of a watched NPC, which is not the chosen critter's notification
    ident_t chosen_id {client->GetChosen()->GetId()};

    auto read_chosen_moves {[&moves, chosen_id]() {
        vector<ClientServerItemMoveRecord> chosen_moves {};

        for (const ClientServerItemMoveRecord& move : moves) {
            if (move.CritterId == chosen_id) {
                chosen_moves.emplace_back(move);
            }
        }

        return chosen_moves;
    }};

    REQUIRE(client->CallFunc<void, int32_t>(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestSendWorldStep"), 11));
    int32_t client_pings {0};

    for (int32_t i {0}; i < 2000 && client_pings == 0; i++) {
        client->MainLoop();
        REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestGetClientPings"), client_pings));

        if (client_pings == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    REQUIRE(client_pings == 1);

    // Only the slot move notifies; the public-inventory refreshes behind it keep every slot
    vector<ClientServerItemMoveRecord> server_moves {read_chosen_moves()};
    REQUIRE(server_moves.size() == 1);
    CHECK_FALSE(server_moves[0].LocalCall);
    CHECK(server_moves[0].FromSlot == CritterItemSlot::Inventory);
    CHECK(server_moves[0].ToSlot == TEST_MAIN_SLOT);
    CHECK(server_moves[0].ItemMark == 111);
    CHECK(server_moves[0].ItemInToSlot);

    // A local prediction notifies at once and says so
    int32_t local_move_result {-1};
    REQUIRE(client->CallFunc(client->Hashes.to_hashed_string("ClientServerIntegrationClient::UnitTestMoveMarkedItemLocally"), local_move_result));
    REQUIRE(local_move_result == 0);

    vector<ClientServerItemMoveRecord> all_moves {read_chosen_moves()};
    REQUIRE(all_moves.size() == 2);
    CHECK(all_moves[1].LocalCall);
    CHECK(all_moves[1].FromSlot == TEST_MAIN_SLOT);
    CHECK(all_moves[1].ToSlot == CritterItemSlot::Inventory);
    CHECK(all_moves[1].ItemId == server_moves[0].ItemId);
    CHECK(all_moves[1].ItemInToSlot);
}

TEST_CASE("AngelScriptClientReportsLazyUnresolvedHashWithoutLearningUnsentStrings")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    // Linux debug stack traces for the expected script exception below can outlive the default ping window
    BakerTests::OverrideSetting(server_settings.ServerNetwork.ClientPingTime, 120000);
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    // A server-only runtime hstring that is not read through NetInBuffer, matching lazy property/script resolves
    hstring reported {server->Hashes.to_hashed_string("integration_test_lazy_hash")};

    auto critter_registrar {client->GetPropertyRegistrar(CritterView::ENTITY_TYPE_NAME)};
    REQUIRE(static_cast<bool>(critter_registrar));

    auto critter_props {Properties(critter_registrar)};
    auto model_name_prop {critter_registrar->GetPropertyByIndex(CritterView::ModelName_RegIndex)};
    REQUIRE(static_cast<bool>(model_name_prop));

    hstring::hash_t unresolved_hash {reported.as_hash()};
    critter_props.SetRawData(model_name_prop, {reinterpret_cast<const uint8_t*>(&unresolved_hash), sizeof(unresolved_hash)});

    auto proto {client->GetProtoCritter(client->Hashes.to_hashed_string("UnitTestSharedCritter"))};
    REQUIRE(static_cast<bool>(proto));

    auto critter_props_ptr {make_nptr(&critter_props)};
    auto critter {safe_alloc::make_refcounted<CritterView>(client, ident_t {}, proto, critter_props_ptr)};
    auto get_client_func_name {[&client](string_view name) { return client->Hashes.to_hashed_string(name); }};

    // Trigger the same client unresolved-hash reporter without forcing a slow script exception
    bool failed {false};
    hstring unresolved {client->Hashes.resolve_hash(reported.as_hash(), &failed)};
    CHECK(failed);
    CHECK_FALSE(static_cast<bool>(unresolved));

    // The server never sent this hash to the client, so the report is logged and left unanswered
    for (int32_t i {0}; i < 500; i++) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    bool still_failed {false};
    (void)client->Hashes.resolve_hash(reported.as_hash(), &still_failed);
    CHECK(still_failed);
    CHECK(client->IsConnected());
    CHECK(GetServerConnectionCount(server) == 1);
    ignore_unused(critter, get_client_func_name);
}

FO_END_NAMESPACE

#endif
