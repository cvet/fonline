// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "CacheStorage.h"
#include "NetSockets.h"
#include "Test_ClientServerIntegrationHelpers.h"

FO_BEGIN_NAMESPACE

using namespace TestClientServerIntegration;

void Client_Game_SetUserConfig(ptr<ClientEngine> client, readonly_vector<string> keyValues);

TEST_CASE("ServerRejectsMalformedPreHandshakePayloadWithoutExceptionReport")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    RawChannelClient client {port};
    REQUIRE(WaitForServerConnectionCount(server, 1));

    auto malformed_handshake {NetOutBuffer(64)};
    malformed_handshake.StartMsg(NetMessage::Handshake);
    malformed_handshake.Write<uint32_t>(std::numeric_limits<uint32_t>::max());
    malformed_handshake.Write<uint16_t>(uint16_t {0});
    malformed_handshake.EndMsg();
    client.Send(malformed_handshake.GetData());

    REQUIRE(WaitForServerConnectionCount(server, 0));
    CHECK(client.IsDisconnected());
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("ServerRejectsHandshakeWithMalformedBinaryTarget")
{
    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    for (const string& binary_target : {string {"\xff\xfe"}, string {"Linux\0x64", 9}, string(ContentUpdateMaxBinaryTargetLength + 1, 'x')}) {
        RawChannelClient client {port};
        REQUIRE(WaitForServerConnectionCount(server, 1));

        NetOutBuffer handshake {256};
        handshake.StartMsg(NetMessage::Handshake);
        handshake.Write(server_settings.Network.CompatibilityVersion);
        handshake.Write(server->GetMetadataVersion());
        handshake.Write<uint32_t>(FO_UPDATER_VERSION);
        handshake.Write<string_view>(binary_target);
        handshake.EndMsg();
        client.Send(handshake.GetData());

        REQUIRE(WaitForServerConnectionCount(server, 0));
        CHECK(client.IsDisconnected());
        CHECK(CountServerMessages(client, NetMessage::InitData) == 0);
    }

    CHECK(exception_reports.load() == 0);
}

TEST_CASE("ServerRejectsNonHandshakeFirstMessageWithoutExceptionReport")
{
    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    RawChannelClient live_client {port};
    RawChannelClient faulty_client {port};
    REQUIRE(WaitForServerConnectionCount(server, 2));
    SendCompatibleHandshake(live_client, server);
    REQUIRE(WaitForServerMessageCount(live_client, NetMessage::InitData, 1));

    auto ping {NetOutBuffer(64)};
    ping.StartMsg(NetMessage::Ping);
    ping.Write(false);
    ping.Write(nanotime::now().milliseconds());
    ping.EndMsg();
    live_client.Send(ping.GetData());
    REQUIRE(WaitForServerMessageCount(live_client, NetMessage::TimeSync, 1));

    faulty_client.Send(ping.GetData());
    CHECK(WaitForServerConnectionCount(server, 1));
    CHECK(faulty_client.IsDisconnected());
    CHECK(exception_reports.load() == 0);
    CHECK_FALSE(live_client.IsDisconnected());
    live_client.Send(ping.GetData());
    CHECK(WaitForServerMessageCount(live_client, NetMessage::TimeSync, 2));
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("ServerRejectsMalformedPingAfterHandshakeWithoutExceptionReport")
{
    using namespace TestClientServerIntegration;

    // A ping body is the answer flag and the sender clock; the sizes cover a missing flag, a clock cut short (the
    // frame read in the field is the flag alone) and bytes left over after the clock
    size_t ping_body_size {GENERATE(size_t {0}, size_t {1}, size_t {5}, size_t {10})};
    CAPTURE(ping_body_size);

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    auto send_ping {[](RawChannelClient& client, optional<size_t> body_size) {
        NetOutBuffer ping {64};
        ping.StartMsg(NetMessage::Ping);

        if (body_size) {
            vector<uint8_t> body {vector<uint8_t>(*body_size)};
            ping.Push(body);
        }
        else {
            ping.Write(false);
            ping.Write(nanotime::now().milliseconds());
        }

        ping.EndMsg();
        client.Send(ping.GetData());
    }};

    RawChannelClient live_client {port};
    RawChannelClient faulty_client {port};
    REQUIRE(WaitForServerConnectionCount(server, 2));

    SendCompatibleHandshake(live_client, server);
    SendCompatibleHandshake(faulty_client, server);
    REQUIRE(WaitForServerMessageCount(live_client, NetMessage::InitData, 1));
    REQUIRE(WaitForServerMessageCount(faulty_client, NetMessage::InitData, 1));

    // Control: a valid ping on the same completed handshake is answered, so the fault below is the ping itself
    send_ping(live_client, {});
    send_ping(faulty_client, {});
    REQUIRE(WaitForServerMessageCount(live_client, NetMessage::TimeSync, 1));
    REQUIRE(WaitForServerMessageCount(faulty_client, NetMessage::TimeSync, 1));

    send_ping(faulty_client, ping_body_size);

    REQUIRE(WaitForServerConnectionCount(server, 1));
    CHECK(faulty_client.IsDisconnected());
    CHECK(exception_reports.load() == 0);

    // The independent connection keeps being served after the faulty one is gone
    CHECK_FALSE(live_client.IsDisconnected());
    send_ping(live_client, {});
    CHECK(WaitForServerMessageCount(live_client, NetMessage::TimeSync, 2));
    CHECK(GetServerConnectionCount(server) == 1);
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("ServerRejectsForgedRemoteCallWithoutExceptionReport")
{
    using namespace TestClientServerIntegration;

    // Forged calls the server refuses for that connection alone: an undeclared name, a bad size, a payload that
    // does not fit the declared arguments or leaves bytes over
    enum class Forgery
    {
        UnknownCall,
        NegativeSize,
        SizePastFrame,
        ShortPayload,
        TrailingBytes,
    };

    Forgery forgery {GENERATE(Forgery::UnknownCall, Forgery::NegativeSize, Forgery::SizePastFrame, Forgery::ShortPayload, Forgery::TrailingBytes)};
    CAPTURE(static_cast<int32_t>(forgery));

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    auto send_ping {[](RawChannelClient& client) {
        NetOutBuffer ping {64};
        ping.StartMsg(NetMessage::Ping);
        ping.Write(false);
        ping.Write(nanotime::now().milliseconds());
        ping.EndMsg();
        client.Send(ping.GetData());
    }};

    auto send_remote_call {[&](RawChannelClient& client, Forgery kind) {
        NetOutBuffer call {64};
        call.StartMsg(NetMessage::RemoteCall);

        switch (kind) {
        case Forgery::UnknownCall:
            call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestNoSuchRemoteCall"));
            call.Write<int32_t>(0);
            break;
        case Forgery::NegativeSize:
            call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestWorldStep"));
            call.Write<int32_t>(-1);
            break;
        case Forgery::SizePastFrame:
            call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestWorldStep"));
            call.Write<int32_t>(4096);
            call.Write<int32_t>(7);
            break;
        case Forgery::ShortPayload:
            call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestWorldStep"));
            call.Write<int32_t>(2);
            call.Write<int16_t>(7);
            break;
        case Forgery::TrailingBytes:
            call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestWorldStep"));
            call.Write<int32_t>(8);
            call.Write<int32_t>(7);
            call.Write<int32_t>(7);
            break;
        }

        call.EndMsg();
        client.Send(call.GetData());
    }};

    RawChannelClient live_client {port};
    RawChannelClient faulty_client {port};
    REQUIRE(WaitForServerConnectionCount(server, 2));

    SendCompatibleHandshake(live_client, server);
    SendCompatibleHandshake(faulty_client, server);
    REQUIRE(WaitForServerMessageCount(live_client, NetMessage::InitData, 1));
    REQUIRE(WaitForServerMessageCount(faulty_client, NetMessage::InitData, 1));

    send_remote_call(faulty_client, forgery);

    REQUIRE(WaitForServerConnectionCount(server, 1));
    CHECK(faulty_client.IsDisconnected());
    CHECK(exception_reports.load() == 0);

    // The independent connection keeps being served after the forged call is refused
    CHECK_FALSE(live_client.IsDisconnected());
    send_ping(live_client);
    CHECK(WaitForServerMessageCount(live_client, NetMessage::TimeSync, 1));
    CHECK(GetServerConnectionCount(server) == 1);
    CHECK(exception_reports.load() == 0);
}

TEST_CASE("ServerRejectsForgedGameplayMessagesWithoutExceptionReport")
{
    using namespace TestClientServerIntegration;

    // Well-framed messages a hostile client sends: out-of-contract values for each handler class, and messages the
    // session may not send at all. Each one is refused for that connection alone
    enum class Forgery
    {
        UnexpectedMessagePreLogin,
        UnexpectedMessage,
        PingStamp,
        DirAngle,
        StopMoveAngle,
        MoveFinishedAngle,
        MoveStamp,
        MoveLeaseNotFinite,
        MoveLeaseOutOfRange,
        MoveControlStepsBeyondPlan,
        MovePlanLeavesMap,
        MoveLeaseDistanceNotFinite,
        MoveLeaseDistanceZero,
        MoveLeaseStamp,
        PropertyUnknownIndex,
        PropertyUnknownType,
        PropertyNotSynced,
        PropertyPublicNotForAnyClient,
        PropertyTooLong,
    };

    struct LoginIds
    {
        ident_t MapId {};
        ident_t CritterId {};
    };

    mutex logins_locker {};
    vector<LoginIds> logins {};

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

        // The same login for every backend: a session with a controlled critter on its own map
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto logged {server->LoginPlayerToTempSession(player)};
                auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), true)};
                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                auto map {loc->GetMapByIndex(0)};
                server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
                server->SwitchPlayerCritter(logged, cr);

                scoped_lock locker {logins_locker};
                logins.emplace_back(LoginIds {.MapId = map->GetId(), .CritterId = cr->GetId()});
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    auto send_ping {[](RawChannelClient& client, int64_t stamp) {
        NetOutBuffer ping {64};
        ping.StartMsg(NetMessage::Ping);
        ping.Write(false);
        ping.Write(stamp);
        ping.EndMsg();
        client.Send(ping.GetData());
    }};

    auto register_session {[&](RawChannelClient& client, bool login) -> LoginIds {
        SendCompatibleHandshake(client, server);
        REQUIRE(WaitForServerMessageCount(client, NetMessage::InitData, 1));

        if (!login) {
            return {};
        }

        size_t known_logins {};

        {
            scoped_lock locker {logins_locker};
            known_logins = logins.size();
        }

        NetOutBuffer call {32};
        call.StartMsg(NetMessage::RemoteCall);
        call.Write<hstring>(server->Hashes.to_hashed_string("UnitTestLogin"));
        call.Write<int32_t>(0);
        call.EndMsg();
        client.Send(call.GetData());
        REQUIRE(WaitForServerMessageCount(client, NetMessage::LoginSuccess, 1));

        // The login message is sent before the handler has created the critter and the map, so the session is used
        // only after the handler has recorded them
        for (int32_t i {0}; i < 2000; i++) {
            {
                scoped_lock locker {logins_locker};

                if (logins.size() == known_logins + 1) {
                    return logins.back();
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        FAIL("The login handler did not finish");
        return {};
    }};

    auto find_property_index {[&](string_view type_name, string_view prop_name) -> uint16_t {
        auto registrar {server->GetPropertyRegistrar(type_name)};
        REQUIRE(registrar);
        auto prop {registrar->FindProperty(prop_name)};
        REQUIRE(prop);
        return prop->GetRegIndex();
    }};

    uint16_t critter_mark_index {find_property_index("Critter", "UnitTestClientMark")};
    uint16_t login_mark_index {find_property_index("Player", "UnitTestLoginMark")};

    auto send_property {[](RawChannelClient& client, uint32_t declared_size, NetProperty type, ident_t critter_id, uint16_t index, bool with_data) {
        NetOutBuffer prop {64};
        prop.StartMsg(NetMessage::SendProperty);
        prop.Write(declared_size);
        prop.Write(type);

        if (type == NetProperty::Critter) {
            prop.Write(critter_id);
        }

        prop.Write(index);

        if (with_data) {
            prop.Write<int32_t>(5);
        }

        prop.EndMsg();
        client.Send(prop.GetData());
    }};

    // The same message with every value inside its contract, or with the forged one, so that a control proves the
    // session is in the state the handler needs and the rejection is the forged value alone
    auto send_message = [&](RawChannelClient& client, Forgery kind, bool forged, const LoginIds& ids) {
        int64_t stamp {forged ? std::numeric_limits<int64_t>::max() : nanotime::now().milliseconds()};
        int64_t now_ms {nanotime::now().milliseconds()};
        mdir valid_dir {90};

        auto send_move {[&](mpos start_hex, const vector<hdir>& steps, const vector<uint16_t>& control_steps, float32_t lease_distance, int64_t move_stamp) {
            NetOutBuffer move {256};
            move.StartMsg(NetMessage::SendCritterMove);
            move.Write(ids.MapId);
            move.Write(ids.CritterId);
            move.Write<uint16_t>(100);
            move.Write(start_hex);
            move.Write(numeric_cast<uint16_t>(steps.size()));

            for (hdir step : steps) {
                move.Write(step);
            }

            move.Write(numeric_cast<uint16_t>(control_steps.size()));

            for (uint16_t control_step : control_steps) {
                move.Write(control_step);
            }

            move.Write(ipos16 {});
            move.Write<uint32_t>(1); // Order number
            move.Write<uint32_t>(0); // Known refusals
            move.Write(lease_distance);
            move.Write(move_stamp);
            move.EndMsg();
            client.Send(move.GetData());
        }};
        auto send_lease {[&](float32_t lease_distance, int64_t lease_stamp) {
            NetOutBuffer lease {64};
            lease.StartMsg(NetMessage::SendCritterMoveLease);
            lease.Write(ids.MapId);
            lease.Write(ids.CritterId);
            lease.Write<uint32_t>(1);
            lease.Write(lease_distance);
            lease.Write(lease_stamp);
            lease.EndMsg();
            client.Send(lease.GetData());
        }};
        auto send_dir_message {[&](NetMessage msg, optional<int16_t> raw_angle) {
            NetOutBuffer dir {64};
            dir.StartMsg(msg);
            dir.Write(ids.MapId);
            dir.Write(ids.CritterId);

            if (msg == NetMessage::SendStopCritterMove) {
                dir.Write(mpos {20, 20});
                dir.Write(ipos16 {});
            }
            else if (msg == NetMessage::SendCritterMoveFinished) {
                dir.Write(mpos {21, 20});
                dir.Write(mpos {20, 20});
                dir.Write(ipos16 {});
            }

            if (raw_angle) {
                dir.Write<int16_t>(raw_angle.value());
            }
            else {
                dir.Write(valid_dir);
            }

            if (msg == NetMessage::SendStopCritterMove) {
                dir.Write<uint32_t>(1); // Order number
                dir.Write<uint32_t>(0); // Known refusals
                dir.Write(now_ms);
            }

            dir.EndMsg();
            client.Send(dir.GetData());
        }};

        switch (kind) {
        case Forgery::UnexpectedMessagePreLogin:
            send_dir_message(NetMessage::SendCritterDir, {});
            break;
        case Forgery::UnexpectedMessage: {
            NetOutBuffer time_sync {64};
            time_sync.StartMsg(NetMessage::TimeSync);
            time_sync.Write<int64_t>(0);
            time_sync.EndMsg();
            client.Send(time_sync.GetData());
        } break;
        case Forgery::PingStamp:
            send_ping(client, stamp);
            break;
        case Forgery::DirAngle:
            send_dir_message(NetMessage::SendCritterDir, forged ? optional<int16_t> {1000} : optional<int16_t> {});
            break;
        case Forgery::StopMoveAngle:
            send_dir_message(NetMessage::SendStopCritterMove, forged ? optional<int16_t> {-5} : optional<int16_t> {});
            break;
        case Forgery::MoveFinishedAngle:
            send_dir_message(NetMessage::SendCritterMoveFinished, forged ? optional<int16_t> {360} : optional<int16_t> {});
            break;
        case Forgery::MoveStamp:
            send_move(mpos {20, 20}, {hdir {0}}, {1}, 0.0f, stamp);
            break;
        case Forgery::MoveLeaseNotFinite:
            send_move(mpos {20, 20}, {hdir {0}}, {1}, forged ? std::numeric_limits<float32_t>::quiet_NaN() : 0.0f, now_ms);
            break;
        case Forgery::MoveLeaseOutOfRange:
            send_move(mpos {20, 20}, {hdir {0}}, {1}, forged ? 1.0e30f : 0.0f, now_ms);
            break;
        case Forgery::MoveControlStepsBeyondPlan:
            send_move(mpos {20, 20}, {hdir {0}, hdir {0}}, forged ? vector<uint16_t> {7, 2} : vector<uint16_t> {2}, 0.0f, now_ms);
            break;
        case Forgery::MovePlanLeavesMap:
            send_move(forged ? mpos {0, 0} : mpos {20, 20}, vector<hdir>(8, hdir {0}), {8}, 5.0f, now_ms);
            break;
        case Forgery::MoveLeaseDistanceNotFinite:
            send_lease(forged ? std::numeric_limits<float32_t>::infinity() : 5.0f, now_ms);
            break;
        case Forgery::MoveLeaseDistanceZero:
            send_lease(forged ? 0.0f : 5.0f, now_ms);
            break;
        case Forgery::MoveLeaseStamp:
            send_lease(5.0f, stamp);
            break;
        case Forgery::PropertyUnknownIndex:
            send_property(client, sizeof(int32_t), NetProperty::Chosen, ids.CritterId, forged ? uint16_t {60000} : critter_mark_index, true);
            break;
        case Forgery::PropertyUnknownType:
            send_property(client, sizeof(int32_t), forged ? static_cast<NetProperty>(99) : NetProperty::Chosen, ids.CritterId, critter_mark_index, true);
            break;
        case Forgery::PropertyNotSynced:
            send_property(client, sizeof(int32_t), forged ? NetProperty::Player : NetProperty::Chosen, ids.CritterId, forged ? login_mark_index : critter_mark_index, true);
            break;
        case Forgery::PropertyPublicNotForAnyClient:
            send_property(client, sizeof(int32_t), forged ? NetProperty::Critter : NetProperty::Chosen, ids.CritterId, critter_mark_index, true);
            break;
        case Forgery::PropertyTooLong:
            send_property(client, forged ? numeric_cast<uint32_t>(server->Settings->ServerNetwork.MaxPropertyDataSize) + 1 : sizeof(int32_t), NetProperty::Chosen, ids.CritterId, critter_mark_index, !forged);
            break;
        }
    };

    RawChannelClient live_client {port};
    REQUIRE(WaitForServerConnectionCount(server, 1));
    register_session(live_client, true);
    size_t live_answers {0};

    for (Forgery kind : {Forgery::UnexpectedMessagePreLogin, Forgery::UnexpectedMessage, Forgery::PingStamp, Forgery::DirAngle, Forgery::StopMoveAngle, Forgery::MoveFinishedAngle, Forgery::MoveStamp, Forgery::MoveLeaseNotFinite, Forgery::MoveLeaseOutOfRange, Forgery::MoveControlStepsBeyondPlan, Forgery::MovePlanLeavesMap, Forgery::MoveLeaseDistanceNotFinite, Forgery::MoveLeaseDistanceZero, Forgery::MoveLeaseStamp, Forgery::PropertyUnknownIndex, Forgery::PropertyUnknownType, Forgery::PropertyNotSynced, Forgery::PropertyPublicNotForAnyClient, Forgery::PropertyTooLong}) {
        CAPTURE(static_cast<int32_t>(kind));

        bool pre_login {kind == Forgery::UnexpectedMessagePreLogin};
        bool has_control {kind != Forgery::UnexpectedMessagePreLogin && kind != Forgery::UnexpectedMessage};

        RawChannelClient faulty_client {port};
        REQUIRE(WaitForServerConnectionCount(server, 2));
        LoginIds ids {register_session(faulty_client, !pre_login)};

        if (has_control) {
            // The message with every value inside its contract keeps the session, so the rejection below is the value
            send_message(faulty_client, kind, false, ids);
            send_ping(faulty_client, nanotime::now().milliseconds());
            REQUIRE(WaitForServerMessageCount(faulty_client, NetMessage::TimeSync, 1));
            REQUIRE_FALSE(faulty_client.IsDisconnected());
        }

        send_message(faulty_client, kind, true, ids);

        REQUIRE(WaitForServerConnectionCount(server, 1));
        CHECK(faulty_client.IsDisconnected());
        CHECK(exception_reports.load() == 0);

        // The independent session keeps being served after the forged message is refused
        CHECK_FALSE(live_client.IsDisconnected());
        send_ping(live_client, nanotime::now().milliseconds());
        live_answers++;
        CHECK(WaitForServerMessageCount(live_client, NetMessage::TimeSync, live_answers));
        CHECK(GetServerConnectionCount(server) == 1);
        CHECK(exception_reports.load() == 0);
    }
}

TEST_CASE("ServerDisconnectsPreLoginConnectionAfterLoginTimeout")
{
    using namespace TestClientServerIntegration;

    bool simulation_paused {GENERATE(false, true)};
    bool inactivity_timeout {GENERATE(false, true)};
    CAPTURE(simulation_paused, inactivity_timeout);
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.ServerNetwork.InactivityTimeoutMs, inactivity_timeout ? 100 : 0);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.LoginTimeoutMs, inactivity_timeout ? 0 : 100);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    if (simulation_paused) {
        server->PauseSimulation();
    }
    synctime simulation_time {server->GameTime.GetSynchronizedTime()};
    RawChannelClient client {port};
    REQUIRE(WaitForServerConnectionCount(server, 1));

    for (int32_t i {0}; i < 2000 && !client.IsDisconnected(); i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    CHECK(client.IsDisconnected());
    CHECK(WaitForServerConnectionCount(server, 0));
    if (simulation_paused) {
        CHECK(server->GameTime.GetSynchronizedTime() == simulation_time);
    }
}

TEST_CASE("ServerReportsMetadataMismatchInHandshake")
{
    using namespace TestClientServerIntegration;

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    RawChannelClient client {port};
    REQUIRE(WaitForServerConnectionCount(server, 1));

    // A binary-compatible client whose resources come from another bake: the layout verdict is what keeps its
    // property payloads from reaching deserialization
    REQUIRE_FALSE(server->GetMetadataVersion().empty());
    auto handshake {NetOutBuffer(128)};
    handshake.StartMsg(NetMessage::Handshake);
    handshake.Write(server_settings.Network.CompatibilityVersion);
    handshake.Write<string_view>("0123456789abcdef");
    handshake.Write<uint32_t>(FO_UPDATER_VERSION);
    handshake.Write<string_view>("Linux-x64");
    handshake.EndMsg();
    client.Send(handshake.GetData());

    bool received_answer {false};

    for (int32_t i {0}; i < 2000 && !received_answer; i++) {
        vector<uint8_t> response_data {client.GetPlaintext()};

        if (!response_data.empty()) {
            NetInBuffer response {response_data.size()};
            response.AddData(response_data);

            if (response.NeedProcess()) {
                REQUIRE(response.ReadMsg() == NetMessage::HandshakeAnswer);
                CHECK_FALSE(response.Read<bool>());
                CHECK_FALSE(response.Read<bool>());
                CHECK(response.Read<bool>());
                CHECK(response.Read<string>() == server->GetMetadataVersion());
                received_answer = true;
            }
        }

        if (!received_answer) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    REQUIRE(received_answer);
    client.Close();
    CHECK(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ServerRejectsUnsafeUpdaterGenerationBeforeInitData")
{
    using namespace TestClientServerIntegration;

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.DisableZlibCompression, true);
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};

    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(HasInterthreadListener(port));

    RawChannelClient client {port};
    REQUIRE(WaitForServerConnectionCount(server, 1));

    static_assert(FO_UPDATER_VERSION > 1);
    auto handshake {NetOutBuffer(128)};
    handshake.StartMsg(NetMessage::Handshake);
    handshake.Write(server_settings.Network.CompatibilityVersion);
    handshake.Write(server->GetMetadataVersion());
    handshake.Write<uint32_t>(FO_UPDATER_VERSION - 1);
    handshake.Write<string_view>("Linux-x64");
    handshake.EndMsg();
    client.Send(handshake.GetData());

    bool received_rejection {false};

    for (int32_t i {0}; i < 2000 && !received_rejection; i++) {
        vector<uint8_t> response_data {client.GetPlaintext()};

        if (!response_data.empty()) {
            NetInBuffer response {response_data.size()};
            response.AddData(response_data);

            if (response.NeedProcess()) {
                REQUIRE(response.ReadMsg() == NetMessage::HandshakeAnswer);
                CHECK_FALSE(response.Read<bool>());
                CHECK(response.Read<bool>());
                CHECK_FALSE(response.Read<bool>());
                CHECK(response.Read<string>() == server->GetMetadataVersion());

                if (response.NeedProcess()) {
                    REQUIRE(response.ReadMsg() == NetMessage::Disconnect);
                    response.ShrinkReadBuf();
                    CHECK(response.GetDataSize() == 0);
                    received_rejection = true;
                }
            }
        }

        if (!received_rejection) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    REQUIRE(received_rejection);
    client.Close();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ClientShutdownDisconnectsActiveConnection")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};
    bool client_shutdown {false};
    int32_t shutdown_disconnected_calls {0};

    auto shutdown {scope_exit([&server, &client, &client_shutdown]() noexcept {
        safe_call([&client, &client_shutdown] {
            if (!client_shutdown) {
                client->Shutdown();
            }
        });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    Entity::EventCallbackData shutdown_disconnect_observer {};
    shutdown_disconnect_observer.Callback = [&shutdown_disconnected_calls](FuncCallData&) {
        shutdown_disconnected_calls++;
        return Entity::EventResult::ContinueChain;
    };

    shutdown_disconnect_observer.SubscriptionPtr = reinterpret_cast<uintptr_t>(&shutdown_disconnected_calls);
    client->OnDisconnected.Subscribe(std::move(shutdown_disconnect_observer));

    client->Shutdown();
    client_shutdown = true;

    CHECK_FALSE(client->IsConnecting());
    CHECK_FALSE(client->IsConnected());
    CHECK_FALSE(static_cast<bool>(client->GetCurPlayer()));
    CHECK(shutdown_disconnected_calls == 1);
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

// The players of these connections go after the listeners have stopped, and each still owns a socket of its listener
TEST_CASE("ServerShutdownDestroysPlayersThatStillOwnSocketsOfItsListeners")
{
    using namespace TestClientServerIntegration;

    REQUIRE(net_sockets::startup());

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("server-shutdown-reasons", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("server-shutdown-reasons", {}); })};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&server]() noexcept {
        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    array<tcp_socket, 3> clients {};

    for (tcp_socket& client : clients) {
        REQUIRE(client.connect("127.0.0.1", port));
    }

    REQUIRE(WaitForServerConnectionCount(server, clients.size()));

    server->Shutdown();

    for (tcp_socket& client : clients) {
        array<uint8_t, 1024> buf {};
        int32_t received {};

        do {
            REQUIRE(client.can_read(std::chrono::seconds {5}));
            received = client.receive(buf);
        } while (received > 0);

        CHECK(received == 0);
    }

    // The listeners close the connections, but not on behalf of the clients
    auto count_closed {[&log_lines](string_view reason) { return std::ranges::count_if(log_lines, [reason](const string& line) { return line.find("Closed connection from") != string::npos && line.find(reason) != string::npos; }); }};

    std::scoped_lock locker {log_locker};
    CHECK(count_closed("(server shutdown)") == 3);
    CHECK(count_closed("(client closed)") == 0);
}

TEST_CASE("ClientReconnectsAfterDisconnectWithAnUnfinishedFrame")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { client->Shutdown(); });
        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    REQUIRE(TestClientServerIntegration::WaitForServerStart(server).empty());
    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    auto out {client->GetConnection()->OutBuf};
    out->StartMsg(NetMessage::Ping);
    out->Write<uint32_t>(123);
    REQUIRE(out->IsMsgStarted());

    client->Disconnect();
    CHECK_FALSE(client->IsConnected());
    CHECK(out->IsEmpty());
    REQUIRE_FALSE(out->IsMsgStarted());
    REQUIRE(WaitForServerConnectionCount(server, 0));

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    CHECK(client->IsConnected());
}

TEST_CASE("ClientEndsAnEstablishedUdpSessionInsteadOfReconnectingOverTcp")
{
    using namespace TestClientServerIntegration;

    uint16_t port {IntegrationTestPort.fetch_add(1)};

    // The server listens on both transports, so a wrong fallback would find a TCP listener waiting
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, true);

    // The largest payload the packet header can carry does not fit one IP datagram together with that header: small messages
    // go through, and the first packet of a big one fails to send, which is how a UDP send error looks to the client
    auto client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, true);
    BakerTests::OverrideSetting(client_settings.Network.UdpPacketSize, 65535);

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("udp-session-end", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("udp-session-end", {}); })};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};
    int32_t connected_calls {0};
    int32_t disconnected_calls {0};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] { client->Shutdown(); });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    Entity::EventCallbackData connect_observer {};
    connect_observer.Callback = [&connected_calls](FuncCallData&) {
        connected_calls++;
        return Entity::EventResult::ContinueChain;
    };
    connect_observer.SubscriptionPtr = reinterpret_cast<uintptr_t>(&connected_calls);
    client->OnConnected.Subscribe(std::move(connect_observer));

    Entity::EventCallbackData disconnect_observer {};
    disconnect_observer.Callback = [&disconnected_calls](FuncCallData&) {
        disconnected_calls++;
        return Entity::EventResult::ContinueChain;
    };
    disconnect_observer.SubscriptionPtr = reinterpret_cast<uintptr_t>(&disconnected_calls);
    client->OnDisconnected.Subscribe(std::move(disconnect_observer));

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    CHECK(connected_calls == 1);

    {
        std::scoped_lock locker {log_locker};
        CHECK(std::ranges::count_if(log_lines, [](const string& line) { return line.find("Connected to server") != string::npos && line.find("over UDP") != string::npos; }) == 1);
    }

    // The message is never delivered: its first packet already fails to send
    client->GetConnection()->OutBuf->StartMsg(NetMessage::Ping);
    client->GetConnection()->OutBuf->Push(vector<uint8_t>(80000, uint8_t {0}));
    client->GetConnection()->OutBuf->EndMsg();

    // A session that the transport lost is over: the server would see a second one on a new connection, and
    // everything the client built from the first would then be stale
    for (int32_t i {0}; i < 2000 && disconnected_calls == 0; i++) {
        REQUIRE_NOTHROW(client->MainLoop());
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    CHECK(WaitForDisconnected(client, server));
    CHECK(connected_calls == 1);
    CHECK(disconnected_calls == 1);

    std::scoped_lock locker {log_locker};
    CHECK(std::ranges::count_if(log_lines, [](const string& line) { return line.find("fallback to TCP") != string::npos; }) == 0);
}

TEST_CASE("ClientFallsBackToTcpWhenTheServerDoesNotListenOnUdp")
{
    using namespace TestClientServerIntegration;

    uint16_t port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, false);

    auto client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, true);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UdpConnectTimeoutMs, 200);

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("udp-fallback", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("udp-fallback", {}); })};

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

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    std::scoped_lock locker {log_locker};
    CHECK(std::ranges::count_if(log_lines, [](const string& line) { return line.find("fallback to TCP") != string::npos; }) == 1);
    CHECK(std::ranges::count_if(log_lines, [](const string& line) { return line.find("Connected to server") != string::npos && line.find("over UDP") != string::npos; }) == 0);
}

TEST_CASE("ClientUpdaterKeepsConfirmedBytesWhenTheUdpServerDropsAndResumesOnTheNextRun")
{
    using namespace TestClientServerIntegration;

    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("published")};
    string published {strex(published_root).combine_path("Client").str()};
    auto cleanup_published_root {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published_root); })};
    string writable {MakeTempClientUpdaterBakeDir("writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published);
        (void)fs::remove_dir_tree(writable);
    })};
    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    // This transport fixture has no packaged config, so its metadata uses a custom pack
    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    // Incompressible and served in small portions, so the transfer is still running when the server goes away
    vector<uint8_t> payload {vector<uint8_t>(512 * 1024)};
    random_generator generator {7};

    for (uint8_t& value : payload) {
        value = numeric_cast<uint8_t>(generator.next_between(0, 255));
    }

    string published_pack {strex(published).combine_path("Art.fores").str()};

    {
        ResourcePackWriter writer {published_pack, {0, 100}};
        writer.AddFile("Payload.bin", payload);
        writer.Finish();
    }

    auto published_bytes {fs::read_file(published_pack)};
    REQUIRE(published_bytes);

    string writable_resources {strex(writable).combine_path("Resources").str()};
    string temp_pack {strex(writable_resources).combine_path("~Art.fores").str()};
    string final_pack {strex(writable_resources).combine_path("Art.fores").str()};

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("updater-resume", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("updater-resume", {}); })};

    auto count_log_lines {[&](string_view part) {
        std::scoped_lock locker {log_locker};
        return std::ranges::count_if(log_lines, [part](const string& line) { return line.find(part) != string::npos; });
    }};

    // Interrupt only after a prefix reaches disk, so slow UDP startup cannot turn a resume check into an empty download
    auto synchronize {[&](bool interrupt_transfer) -> UpdaterResult {
        uint16_t port {IntegrationTestPort.fetch_add(1)};
        GlobalSettings server_settings {MakeServerTestSettings(port)};
        BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
        auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
        server_settings.ApplyConfigFile(server_pack_config, "");
        BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
        BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
        BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
        BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, true);
        BakerTests::OverrideSetting(server_settings.Network.UpdateFileMaxPortionSize, 8192);
        auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
        auto shutdown {scope_exit([&]() noexcept {
            safe_call([&] {
                if (server->IsStarted()) {
                    server->Shutdown();
                }
            });
        })};
        string error {TestClientServerIntegration::WaitForServerStart(server)};
        INFO(error);
        REQUIRE(error.empty());

        GlobalSettings client_settings {MakeClientTestSettings(port)};
        BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
        BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
        BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, true);

        // A lost UDP disconnect packet must time out inside this fixture's processing window
        BakerTests::OverrideSetting(client_settings.ClientNetwork.PingTimeoutMs, 1000);
        // The client gives up only after its whole series of reconnects, and each one first waits for UDP
        BakerTests::OverrideSetting(client_settings.ClientNetwork.UdpConnectTimeoutMs, 1000);

        auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
        client_settings.ApplyConfigFile(client_pack_config, "");
        client_settings.ApplyWritableRoot(writable);
        FileSystem metadata_source {};
        AddClientPackSource(metadata_source, client_settings, METADATA_PACK_NAME, true);
        REQUIRE_FALSE(ReadResourceConfig(metadata_source, false));

        Updater updater {&client_settings, &GetApp()->MainWindow};
        bool server_stopped {false};
        bool finished {false};
        nanotime deadline {nanotime::now() + std::chrono::seconds {60}};

        while (!finished && nanotime::now() < deadline) {
            finished = updater.Process();

            if (!finished && interrupt_transfer && !server_stopped) {
                auto confirmed_size {fs::file_size(temp_pack)};

                if (confirmed_size && *confirmed_size > 0 && *confirmed_size < numeric_cast<uint64_t>(published_bytes->size())) {
                    server->Shutdown();
                    server_stopped = true;
                }
            }

            if (!finished) {
                std::this_thread::sleep_for(std::chrono::milliseconds {2});
            }
        }

        REQUIRE(finished);
        CHECK(server_stopped == interrupt_transfer);
        return updater.GetResult();
    }};

    // The server goes away in the middle of the pack: the player sees a lost connection, not a broken client
    CHECK(synchronize(true) == UpdaterResult::ConnectionFailed);
    CHECK(count_log_lines("connection lost, reconnecting") == 5);
    CHECK(count_log_lines("Update file list was already received") == 0);
    CHECK_FALSE(fs::exists(final_pack));

    // What the run confirmed stays on disk and is the true prefix of the published pack
    auto kept {fs::read_file(temp_pack)};
    REQUIRE(kept);
    REQUIRE_FALSE(kept->empty());
    REQUIRE(kept->size() < published_bytes->size());
    CHECK(published_bytes->starts_with(*kept));

    // An ordinary new run continues from those bytes instead of starting over
    CHECK(synchronize(false) == UpdaterResult::ResourcesReady);
    CHECK(count_log_lines("Client updater: resuming temp file") == 1);
    CHECK(fs::read_file(final_pack) == published_bytes);
    CHECK_FALSE(fs::exists(temp_pack));
}

TEST_CASE("ClientUpdaterSurvivesALostConnectionDuringAnOffConnectionTransfer")
{
    using namespace TestClientServerIntegration;

    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("published")};
    string published {strex(published_root).combine_path("Client").str()};
    auto cleanup_published_root {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published_root); })};
    string writable {MakeTempClientUpdaterBakeDir("writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published);
        (void)fs::remove_dir_tree(writable);
    })};
    REQUIRE(fs::create_directories(published));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    // This transport fixture has no packaged config, so its metadata uses a custom pack
    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    random_generator generator {11};

    for (string_view pack_name : {"Art.fores", "Extra.fores"}) {
        vector<uint8_t> payload {vector<uint8_t>(96 * 1024)};

        for (uint8_t& value : payload) {
            value = numeric_cast<uint8_t>(generator.next_between(0, 255));
        }

        ResourcePackWriter writer {strex(published).combine_path(pack_name).str(), {0, 100}};
        writer.AddFile("Payload.bin", payload);
        writer.Finish();
    }

    auto published_art {fs::read_file(strex(published).combine_path("Art.fores").str())};
    auto published_extra {fs::read_file(strex(published).combine_path("Extra.fores").str())};
    REQUIRE(published_art);
    REQUIRE(published_extra);

    string writable_resources {strex(writable).combine_path("Resources").str()};
    REQUIRE(fs::create_directories(writable_resources));
    string final_art {strex(writable_resources).combine_path("Art.fores").str()};
    string final_extra {strex(writable_resources).combine_path("Extra.fores").str()};
    string temp_extra {strex(writable_resources).combine_path("~Extra.fores").str()};
    bool stop_server {false};
    int32_t steps_before_drop {0};
    ptrdiff_t expected_losses_in_transfer {1};
    ptrdiff_t expected_reconnects {0};
    UpdaterResult expected_result {UpdaterResult::ResourcesReady};

    SECTION("EveryFileComesFromTheMirror")
    {
    }
    SECTION("ADirectFileReconnectsAndResumes")
    {
        // A kept prefix continues over the connection, so this file cannot use the mirror
        REQUIRE(fs::write_file(temp_extra, string_view(*published_extra).substr(0, 32 * 1024)));
        expected_reconnects = 1;
    }
    SECTION("ADropFoundAfterTheMirrorFinishedReconnects")
    {
        // The next file needs the connection in the same frame that completes the mirrored one, before the drop is seen
        REQUIRE(fs::write_file(temp_extra, string_view(*published_extra).substr(0, 32 * 1024)));
        steps_before_drop = 2;
        expected_losses_in_transfer = 0;
        expected_reconnects = 1;
    }
    SECTION("AStoppedServerIsAConnectionFailure")
    {
        // Every attempt in a row finds no server
        stop_server = true;
        expected_reconnects = 5;
        expected_result = UpdaterResult::ConnectionFailed;
    }
    SECTION("AnErrorAfterTheMirrorFinishedFailsTheUpdate")
    {
        // A folder in place of a stale patch cannot be removed, which comes out once the last mirrored file is installed
        string blocked_patch {strex(writable_resources).combine_path("TestMetadata.patch.fores").str()};
        REQUIRE(fs::create_directories(blocked_patch));
        REQUIRE(fs::write_file(strex(blocked_patch).combine_path("Keep.txt").str(), string_view {"Keep"}));
        expected_result = UpdaterResult::Failed;
    }

    std::mutex log_locker {};
    vector<string> log_lines {};
    logging::set_callback("updater-reconnect", [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        std::scoped_lock locker {log_locker};
        log_lines.emplace_back(message);
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("updater-reconnect", {}); })};

    auto count_log_lines {[&](string_view part) -> ptrdiff_t {
        std::scoped_lock locker {log_locker};
        return std::ranges::count_if(log_lines, [part](const string& line) { return line.find(part) != string::npos; });
    }};

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    uint16_t mirror_port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n[ResourcePack]\nName = Extra\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");
    BakerTests::OverrideSetting(server_settings.Network.FastUpdateEnabled, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.FastUpdateServerEnabled, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.FastUpdateBindHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(server_settings.ServerNetwork.FastUpdateBindPort, numeric_cast<int32_t>(mirror_port));
    BakerTests::OverrideSetting(server_settings.ServerNetwork.FastUpdateEndpoints, vector<string> {strex("127.0.0.1:{}", mirror_port).str()});
    BakerTests::OverrideSetting(server_settings.ServerNetwork.LoginTimeoutMs, steps_before_drop != 0 ? 3000 : 1000);

    if (steps_before_drop != 0) {
        // Two chunks for the whole pack: one frame asks for a cookie, the next one for the data, the third one has it all
        BakerTests::OverrideSetting(server_settings.Network.FastUpdateChunkSize, 60 * 1024);
    }

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

    GlobalSettings client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
    BakerTests::OverrideSetting(client_settings.Network.FastUpdateEnabled, true);
    BakerTests::OverrideSetting(client_settings.Network.FastUpdateRequestTimeoutMs, 200);
    BakerTests::OverrideSetting(client_settings.Network.FastUpdateMaxRetries, 5);
    auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n[ResourcePack]\nName = Extra\nClientOnly = True\n")};
    client_settings.ApplyConfigFile(client_pack_config, "");
    client_settings.ApplyWritableRoot(writable);

    Updater updater {&client_settings, &GetApp()->MainWindow};
    bool connection_dropped {false};
    bool finished {false};

    // The delays before the attempts add up to 15 seconds when the server never returns
    for (int32_t i {0}; i < 60000 && !finished; i++) {
        finished = updater.Process();

        // The client stands still in the middle of the mirror transfer until the server has given up on its connection
        if (!finished && steps_before_drop != 0 && count_log_lines("Fast updater started for 'Art.fores'") != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds {300});
            steps_before_drop--;
        }
        else if (!finished && !connection_dropped && count_log_lines("Fast updater started for 'Art.fores'") != 0) {
            if (stop_server) {
                server->Shutdown();
            }
            else {
                for (int32_t j {0}; j < 5000 && count_log_lines("Connection login timeout from host") == 0; j++) {
                    std::this_thread::sleep_for(std::chrono::milliseconds {2});
                }

                REQUIRE(count_log_lines("Connection login timeout from host") == 1);
            }

            connection_dropped = true;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds {1});
    }

    REQUIRE(finished);
    REQUIRE(connection_dropped);
    CHECK(updater.GetResult() == expected_result);
    CHECK(count_log_lines("connection was lost while 'Art.fores' is delivered without it") == expected_losses_in_transfer);
    CHECK(count_log_lines("Client updater: connection lost, reconnecting") == expected_reconnects);

    CHECK(updater.IsAborted() == (expected_result != UpdaterResult::ResourcesReady));

    if (expected_result != UpdaterResult::ConnectionFailed) {
        CHECK(fs::read_file(final_art) == published_art);
        CHECK(fs::read_file(final_extra) == published_extra);
        CHECK(count_log_lines("Fast updater completed for 'Art.fores'") == 1);
        CHECK(count_log_lines("Fast updater completed for 'Extra.fores'") == (expected_reconnects == 0 ? 1 : 0));
    }
    else {
        CHECK_FALSE(fs::exists(final_art));
        CHECK_FALSE(fs::exists(final_extra));
    }
}

TEST_CASE("ClientUpdaterKeepsASlowUdpDownloadAliveAcrossPingIntervals")
{
    using namespace TestClientServerIntegration;

    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("published")};
    string published {strex(published_root).combine_path("Client").str()};
    auto cleanup_published_root {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published_root); })};
    string writable {MakeTempClientUpdaterBakeDir("writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published);
        (void)fs::remove_dir_tree(writable);
    })};
    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    // Incompressible, so the link and not the compressor decides how long a response takes to arrive
    vector<uint8_t> payload {vector<uint8_t>(384 * 1024)};
    random_generator generator {11};

    for (uint8_t& value : payload) {
        value = numeric_cast<uint8_t>(generator.next_between(0, 255));
    }

    string published_pack {strex(published).combine_path("Art.fores").str()};

    {
        ResourcePackWriter writer {published_pack, {0, 100}};
        writer.AddFile("Payload.bin", payload);
        writer.Finish();
    }

    auto published_bytes {fs::read_file(published_pack)};
    REQUIRE(published_bytes);
    string final_pack {strex(writable).combine_path("Resources").combine_path("Art.fores").str()};

    UpdaterLogProbe log_probe {"updater-slow-link"};

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, true);

    // One response may carry the whole pack. A one-packet send window lets the client's pace set the link speed
    BakerTests::OverrideSetting(server_settings.Network.UpdateFileMaxPortionSize, numeric_cast<int32_t>(published_bytes->size()));
    BakerTests::OverrideSetting(server_settings.Network.UdpPacketSize, 1024);
    BakerTests::OverrideSetting(server_settings.Network.UdpWindowSize, 1024);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.PingPeriodMs, 500);

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

    GlobalSettings client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, true);
    auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
    client_settings.ApplyConfigFile(client_pack_config, "");
    client_settings.ApplyWritableRoot(writable);
    FileSystem metadata_source {};
    AddClientPackSource(metadata_source, client_settings, METADATA_PACK_NAME, true);
    REQUIRE_FALSE(ReadResourceConfig(metadata_source, false));

    Updater updater {&client_settings, &GetApp()->MainWindow};
    nanotime start_time {nanotime::now()};
    bool finished {false};

    // A client frame acknowledges at most a couple of packets, so the pack needs seconds: several ping intervals
    for (int32_t i {0}; i < 3000 && !finished; i++) {
        log_probe.MarkClientFrame();
        finished = updater.Process();

        if (!finished) {
            precise_sleep(std::chrono::milliseconds {8});
        }
    }

    timespan elapsed {nanotime::now() - start_time};
    INFO(strex("Download took {} ms", elapsed.to_ms<int64_t>()).str());
    REQUIRE(finished);

    // Each ping must pass between the responses instead of waiting behind the whole pack
    CHECK(updater.GetResult() == UpdaterResult::ResourcesReady);
    CHECK(log_probe.CountLinesDuringDownload("ping timeout") == 0);
    CHECK(fs::read_file(final_pack) == published_bytes);
}

TEST_CASE("ServerKeepsAnUpdaterConnectionThatStillTakesASlowResponse")
{
    using namespace TestClientServerIntegration;

    UpdaterTransferFixture fixture {96 * 1024, 13};
    UpdaterLogProbe log_probe {"updater-late-response"};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {fixture.MakeServerSettings(port)};

    // One packet travels per client frame, so the client's pace is the link speed
    BakerTests::OverrideSetting(server_settings.Network.UdpPacketSize, 1024);
    BakerTests::OverrideSetting(server_settings.Network.UdpWindowSize, 1024);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.PingPeriodMs, 500);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.InactivityTimeoutMs, 1000);

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

    GlobalSettings client_settings {fixture.MakeClientSettings(port)};
    Updater updater {&client_settings, &GetApp()->MainWindow};
    bool finished {false};
    nanotime deadline {nanotime::now() + std::chrono::seconds {40}};

    // The link collapses in the middle of the pack: even the smallest response now outlasts both watchdogs
    while (!finished && nanotime::now() < deadline) {
        log_probe.MarkClientFrame();
        finished = updater.Process();

        if (!finished) {
            bool link_collapsed {fs::file_size(fixture.GetTempPackPath()).value_or(0) >= 48 * 1024};
            precise_sleep(std::chrono::milliseconds {link_collapsed ? 100 : 4});
        }
    }

    REQUIRE(finished);
    CHECK(updater.GetResult() == UpdaterResult::ResourcesReady);
    CHECK(log_probe.CountLinesDuringDownload("timeout from host") == 0);
    CHECK(log_probe.CountLinesDuringDownload("connection lost, reconnecting") == 0);
    CHECK(fs::read_file(fixture.GetFinalPackPath()) == fixture.GetPublishedBytes());
}

TEST_CASE("ClientUpdaterReconnectsAndResumesWhenTheServerComesBack")
{
    using namespace TestClientServerIntegration;

    UpdaterTransferFixture fixture {512 * 1024, 17};
    UpdaterLogProbe log_probe {"updater-reconnect"};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {fixture.MakeServerSettings(port)};
    BakerTests::OverrideSetting(server_settings.Network.UpdateFileMaxPortionSize, 8192);

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

    GlobalSettings client_settings {fixture.MakeClientSettings(port)};

    // A lost UDP disconnect packet must time out inside this fixture's processing window
    BakerTests::OverrideSetting(client_settings.ClientNetwork.PingTimeoutMs, 1000);

    Updater updater {&client_settings, &GetApp()->MainWindow};
    bool finished {false};
    bool server_restarted {false};
    nanotime deadline {nanotime::now() + std::chrono::seconds {40}};

    while (!finished && nanotime::now() < deadline) {
        finished = updater.Process();

        if (!finished && !server_restarted) {
            uint64_t confirmed_size {fs::file_size(fixture.GetTempPackPath()).value_or(0)};

            if (confirmed_size > 0 && confirmed_size < fixture.GetPublishedBytes().size()) {
                server->Shutdown();
                server = TestClientServerIntegration::MakeServerEngine(server_settings);
                error = TestClientServerIntegration::WaitForServerStart(server);
                INFO(error);
                REQUIRE(error.empty());
                server_restarted = true;
            }
        }

        if (!finished) {
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }

    // One launch finishes the download over two server sessions and keeps the bytes of the first
    REQUIRE(finished);
    CHECK(server_restarted);
    CHECK(updater.GetResult() == UpdaterResult::ResourcesReady);
    CHECK(log_probe.CountLines("connection lost, reconnecting") >= 1);
    CHECK(log_probe.CountLines("Client updater: resuming temp file") == 1);
    CHECK(fs::read_file(fixture.GetFinalPackPath()) == fixture.GetPublishedBytes());
    CHECK_FALSE(fs::exists(fixture.GetTempPackPath()));
}

TEST_CASE("ClientAnswersTcpPingsBehindDeferredMapMessages")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.PingPeriodMs, 500);

    auto client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, false);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.PingPeriodMs, 0);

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

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    // Hold a real handler behind the same deadline as a partially constructed map
    string name {"deferred_map_arrival_probe"};
    hstring probed {server->Hashes.to_hashed_string(name)};
    NetOutBuffer pending {64};
    pending.StartMsg(NetMessage::HashList);
    pending.Write<uint32_t>(1);
    pending.Write(name);
    pending.EndMsg();

    auto connection {client->GetConnection()};
    size_t sent {connection->GetBytesSend()};
    connection->SetInboundDeadline(nanotime::zero);
    connection->InBuf->AddData(pending.GetData());

    nanotime until {nanotime::now() + std::chrono::seconds {2}};
    while (nanotime::now() < until && client->IsConnected()) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    REQUIRE(client->IsConnected());
    CHECK(GetServerConnectionCount(server) == 1);
    CHECK(connection->GetBytesSend() > sent);
    bool failed {false};
    (void)client->Hashes.resolve_hash(probed.as_hash(), &failed);
    CHECK(failed);

    connection->SetInboundDeadline(std::nullopt);
    client->MainLoop();
    failed = false;
    (void)client->Hashes.resolve_hash(probed.as_hash(), &failed);
    CHECK_FALSE(failed);

    // The pings have shown the usual transit of the link. A message about something older says how old it is: the server
    // answers for its own stamps, so the whole time counts
    timespan late_time {connection->RegisterSenderTime((nanotime::now() - std::chrono::seconds {4}).milliseconds(), nanotime::now())};
    CHECK(late_time >= timespan {std::chrono::milliseconds {3500}});
    CHECK(late_time <= timespan {std::chrono::milliseconds {4500}});
}

TEST_CASE("ClientAndServerInterthreadConnectionKeepsProcessingAfterHandshake")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};

    auto shutdown {scope_exit([&server, &client]() noexcept {
        safe_call([&client] {
            client->Disconnect();
            client->Shutdown();
        });

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    size_t bytes_received_after_handshake {client->GetConnection()->GetBytesReceived()};

    bool received_post_handshake_packet {false};

    for (int32_t i {0}; i < 1000; i++) {
        client->MainLoop();

        if (client->GetConnection()->GetBytesReceived() > bytes_received_after_handshake) {
            received_post_handshake_packet = true;
            break;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    CHECK(received_post_handshake_packet);
}

TEST_CASE("ServerAnswersUnresolvedHashOnlyForHashesItSent")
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

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    // A string the server holds but never sent to this client: answering would let a peer probe server strings
    hstring probed {server->Hashes.to_hashed_string("integration_test_only_hash")};

    // Send the exact wire message ClientEngine emits when it hits an unresolved hash
    client->GetConnection()->OutBuf->StartMsg(NetMessage::UnresolvedHash);
    client->GetConnection()->OutBuf->Write<hstring::hash_t>(probed.as_hash());
    client->GetConnection()->OutBuf->EndMsg();

    for (int32_t i {0}; i < 500; i++) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    bool failed {false};
    (void)client->Hashes.resolve_hash(probed.as_hash(), &failed);
    CHECK(failed);
    CHECK(client->IsConnected());
    CHECK(GetServerConnectionCount(server) == 1);
}

TEST_CASE("ServerBoundsUnresolvableHashReportsPerConnection")
{
    using namespace TestClientServerIntegration;

    auto port {IntegrationTestPort.fetch_add(1)};

    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    std::atomic<int32_t> report_warnings {};
    logging::set_callback("unresolvable-hash-budget", [&report_warnings](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        if (message.find("that the server never sent to it") != string_view::npos) {
            report_warnings.fetch_add(1);
        }
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("unresolvable-hash-budget", {}); })};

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

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    constexpr int32_t UNRESOLVABLE_REPORT_COUNT {16};

    for (int32_t i {0}; i < UNRESOLVABLE_REPORT_COUNT; i++) {
        hstring::hash_t hash {std::numeric_limits<hstring::hash_t>::max() - numeric_cast<hstring::hash_t>(i)};
        bool failed {false};
        (void)server->Hashes.resolve_hash(hash, &failed);
        REQUIRE(failed);

        client->GetConnection()->OutBuf->StartMsg(NetMessage::UnresolvedHash);
        client->GetConnection()->OutBuf->Write(hash);
        client->GetConnection()->OutBuf->EndMsg();
    }

    for (int32_t i {0}; i < 500 && report_warnings.load() < UNRESOLVABLE_REPORT_COUNT; i++) {
        client->MainLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    // Distinct values past the budget would each have logged, so the count stays at the connection budget
    CHECK(report_warnings.load() == 4);
    CHECK(client->IsConnected());
    CHECK(GetServerConnectionCount(server) == 1);
}

TEST_CASE("ClientUpdaterResourcePatchLifecycle")
{
    using namespace TestClientServerIntegration;

    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("published")};
    string published {strex(published_root).combine_path("Client").str()};
    auto cleanup_published_root {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published_root); })};
    string writable {MakeTempClientUpdaterBakeDir("writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published);
        (void)fs::remove_dir_tree(writable);
    })};

    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    // This patch-only fixture has no packaged native bootstrap or resource configuration.
    // Keep its metadata in a custom pack; the reserved Metadata pack also owns the startup config
    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    auto write_art {[](string_view directory, const vector<pair<string, string>>& files) {
        ResourcePackWriter writer {strex(directory).combine_path("Art.fores").str(), {0, 100}};

        for (const auto& [name, content] : files) {
            writer.AddFile(name, {reinterpret_cast<const uint8_t*>(content.data()), content.size()});
        }

        writer.Finish();
    }};

    string unchanged {string(65536, 'b')};
    write_art(install, {{"Keep.bin", unchanged}, {"Change.txt", "old"}, {"Removed.txt", "removed"}});
    write_art(published, {{"Keep.bin", unchanged}, {"Change.txt", "first update"}});
    string installed_base {strex(install).combine_path("Art.fores").str()};
    auto original {fs::read_file(installed_base)};
    REQUIRE(original);
    string writable_resources {strex(writable).combine_path("Resources").str()};
    string patch {strex(writable_resources).combine_path("Art.patch.fores").str()};
    string replacement {strex(writable_resources).combine_path("Art.fores").str()};

    auto synchronize {[&](bool in_memory, bool replace_published = false) {
        uint16_t port {IntegrationTestPort.fetch_add(1)};
        GlobalSettings server_settings {MakeServerTestSettings(port)};
        BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
        auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
        server_settings.ApplyConfigFile(server_pack_config, "");
        BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
        BakerTests::OverrideSetting(server_settings.ServerNetwork.UpdateFilesInMemory, in_memory);
        auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
        auto shutdown {scope_exit([&]() noexcept { safe_call([&] { server->Shutdown(); }); })};
        string error {TestClientServerIntegration::WaitForServerStart(server)};
        INFO(error);
        REQUIRE(error.empty());

#if !FO_WINDOWS
        if (replace_published) {
            REQUIRE(fs::rename_durable(strex(published).combine_path("Art.fores").str(), strex(published).combine_path("Pinned.fores").str()));
            write_art(published, {{"Keep.bin", unchanged}, {"Change.txt", "replaced after server start"}});
        }
#else
        ignore_unused(replace_published);
#endif

        GlobalSettings client_settings {MakeClientTestSettings(port)};
        BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
        BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
        auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n[ResourcePack]\nName = Art\nClientOnly = True\n")};
        client_settings.ApplyConfigFile(client_pack_config, "");
        client_settings.ApplyWritableRoot(writable);
        FileSystem metadata_source {};
        AddClientPackSource(metadata_source, client_settings, METADATA_PACK_NAME, true);
        REQUIRE_FALSE(ReadResourceConfig(metadata_source, false));
        Updater updater {&client_settings, &GetApp()->MainWindow};
        REQUIRE(WaitForUpdaterResult(updater));
        REQUIRE(updater.GetResult() == UpdaterResult::ResourcesReady);
        REQUIRE_FALSE(updater.IsAborted());
        FileSystem resources {GetClientResources(client_settings)};
        CHECK(resources.ReadFileText("Keep.bin") == unchanged);
        CHECK_FALSE(resources.IsFileExists("Removed.txt"));
    }};

    synchronize(false);
    REQUIRE(fs::exists(patch));
    CHECK_FALSE(fs::exists(replacement));
    CHECK(fs::read_file(installed_base) == original);
    auto first {fs::read_file(patch)};
    REQUIRE(first);
    CHECK(first->size() < 1024);

    SECTION("SecondUpdateAppendsAndRetainsTheCommittedPrefix")
    {
        write_art(published, {{"Keep.bin", unchanged}, {"Renamed.txt", "first update"}, {"Added.txt", "second update"}});
        synchronize(true);
        auto second {fs::read_file(patch)};
        REQUIRE(second);
        CHECK(second->size() > first->size());
        CHECK(second->starts_with(*first));
        ResourcePackSource pair {installed_base, patch};
        CHECK(pair.IsFileExists("Renamed.txt"));
        CHECK_FALSE(pair.IsFileExists("Change.txt"));
        CHECK(pair.GetContentHash() == ResourcePackSource(strex(published).combine_path("Art.fores").str()).GetContentHash());
    }

    SECTION("DamagedBaseTheCatalogStillNamesIsDownloadedAgain")
    {
        // One flipped payload byte leaves the header and the catalog intact, so the pair still reports the advertised
        // content; only reading its bytes back tells the damage apart, and the whole pack is the repair
        string damaged {*original};
        damaged[RESOURCE_PACK_HEADER_SIZE] = static_cast<char>(damaged[RESOURCE_PACK_HEADER_SIZE] ^ 0x01);
        REQUIRE(fs::write_file(installed_base, damaged));

        synchronize(false);
        CHECK(fs::read_file(replacement) == fs::read_file(strex(published).combine_path("Art.fores").str()));
        CHECK_FALSE(fs::exists(patch));
        CHECK(fs::read_file(installed_base) == optional<string> {damaged});
    }

    SECTION("DamagedPatchPayloadIsFetchedAgain")
    {
        string damaged {*first};
        damaged[RESOURCE_PATCH_HEADER_SIZE] = static_cast<char>(damaged[RESOURCE_PATCH_HEADER_SIZE] ^ 0x01);
        REQUIRE(fs::write_file(patch, damaged));

        synchronize(false);
        CHECK_FALSE(fs::exists(replacement));
        auto repaired {fs::read_file(patch)};
        REQUIRE(repaired);
        CHECK(repaired->starts_with(damaged));
        ResourcePackSource pair {installed_base, patch};
        size_t size {0};
        uint64_t write_time {0};
        CHECK(static_cast<bool>(pair.OpenFile("Change.txt", size, write_time)));
        CHECK(size == string_view {"first update"}.size());
    }

    SECTION("PatchThatWouldOutgrowItsPackIsReplacedByThePack")
    {
        constexpr size_t large_size {65 * 1024 * 1024};

        {
            vector<uint8_t> content {vector<uint8_t>(large_size, 'n')};
            string intermediate {strex(writable).combine_path("Intermediate.fores").str()};

            {
                ResourcePackWriter writer {intermediate, {0, 100}};
                writer.AddFile("Keep.bin", {reinterpret_cast<const uint8_t*>(unchanged.data()), unchanged.size()});
                writer.AddFile("Change.txt", content);
                writer.Finish();
            }

            ResourcePackSource target {intermediate};
            ResourcePatchWriter writer {installed_base, patch, target.GetEntryRefs(), target.GetContentHash()};
            REQUIRE(writer.GetDownloads().size() == 1);
            REQUIRE(writer.GetDownloads().front().Path == "Change.txt");
            fs::disk_directory_lock patch_lock {strex(patch).extract_dir().str()};
            writer.Begin(patch_lock);
            writer.AddEncodedFile(content);
            writer.Finish();
        }

        // The published pack dropped the large payload again, so another append would leave a patch far larger than
        // the pack it patches: the pack replaces the pair instead
        REQUIRE(fs::file_size(patch).value() > large_size);
        synchronize(false);
        CHECK(fs::read_file(replacement) == fs::read_file(strex(published).combine_path("Art.fores").str()));
        CHECK_FALSE(fs::exists(patch));
        synchronize(true);
        CHECK_FALSE(fs::exists(patch));
        CHECK(fs::read_file(installed_base) == original);
    }

#if !FO_WINDOWS
    SECTION("DiskBackendPinsTheAdvertisedArtifactAcrossReplacement")
    {
        write_art(published, {{"Keep.bin", unchanged}, {"Pinned.txt", "advertised before replacement"}});
        synchronize(false, true);
        ResourcePackSource pair {installed_base, patch};
        CHECK(pair.IsFileExists("Pinned.txt"));
        CHECK_FALSE(pair.IsFileExists("Change.txt"));
        CHECK(pair.GetContentHash() == ResourcePackSource(strex(published).combine_path("Pinned.fores").str()).GetContentHash());
        CHECK(pair.GetContentHash() != ResourcePackSource(strex(published).combine_path("Art.fores").str()).GetContentHash());
    }
#endif
}

TEST_CASE("ClientUpdaterRepairsAStalePartialNativeDownload")
{
    using namespace TestClientServerIntegration;

    if (!CanSelfUpdateNativeModules(GetCurrentUpdatePlatform())) {
        return;
    }

    bool in_memory {GENERATE(false, true)};
    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("native-published")};
    string published {strex(published_root).combine_path("Client").str()};
    auto cleanup_published_root {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published_root); })};
    string writable {MakeTempClientUpdaterBakeDir("native-writable")};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published);
        (void)fs::remove_dir_tree(writable);
    })};
    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));
    vector<uint8_t> metadata {BakerTests::MakeMetadataBlob({})};

    // The reserved Metadata pack also owns the startup configuration, which this fixture does not package
    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.Finish();
    }

    string binary_dir {strex(published).combine_path("Binaries").str()};
    string platform_dir {strex(binary_dir).combine_path(GetCurrentBinaryUpdateTargetName()).str()};
    REQUIRE(fs::create_directories(platform_dir));
    string runtime_file_name {strex("{}{}", GetCurrentClientRuntimeLibraryName(), GetClientRuntimeLibraryExtension()).str()};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings client_settings {MakeClientTestSettings(port)};
    string server_prefix {client_settings.GetPackagedRuntimeName()};

    if (server_prefix.empty()) {
        server_prefix = GetCurrentClientRuntimeLibraryName();
    }

    string source_path {strex(platform_dir).combine_path(strex("{}{}", server_prefix, GetClientRuntimeLibraryExtension())).str()};
    string live_path {strex(writable).combine_path(runtime_file_name).str()};
    string temp_path {strex(writable).combine_path(strex("~{}", runtime_file_name)).str()};
    string staged_path {strex("{}-staging", live_path).str()};
    string expected {string(8192, 'n')};
    string obsolete {string(8192, 'o')};
    REQUIRE(fs::write_file(source_path, expected));
    auto expected_hash {fs::hash_file(source_path)};
    REQUIRE(expected_hash);
    bool corrupt_delivery {false};
    bool hold_temp {false};

    SECTION("StalePartialPrefixIsRecoveredInTheSameLaunch")
    {
        REQUIRE(fs::write_file(temp_path, string_view(obsolete).substr(0, 2048)));
    }
    SECTION("ValidPartialPrefixStillResumes")
    {
        REQUIRE(fs::write_file(temp_path, string_view(expected).substr(0, 2048)));
    }
    SECTION("CompleteWrongTempIsDownloadedAgain")
    {
        REQUIRE(fs::write_file(temp_path, obsolete));
    }
    SECTION("OversizedTempIsRemovedBeforeOneFullTransfer")
    {
        REQUIRE(fs::write_file(temp_path, obsolete + obsolete));
    }
#if FO_WINDOWS
    SECTION("RefusedCleanupOfCompleteWrongTempFailsWithoutPromotion")
    {
        REQUIRE(fs::write_file(temp_path, obsolete));
        hold_temp = true;
    }
#else
    SECTION("AnotherInvalidFullPayloadFailsWithoutPromotion")
    {
        if (in_memory) {
            return;
        }

        REQUIRE(fs::write_file(temp_path, string_view(obsolete).substr(0, 2048)));
        corrupt_delivery = true;
    }
#endif

#if FO_WINDOWS
    int32_t exclusive_fd {-1};
    auto release_temp {scope_exit([&exclusive_fd]() noexcept {
        if (exclusive_fd >= 0) {
            winapi::close_exclusive_file(exclusive_fd);
        }
    })};

    if (hold_temp) {
        // An open exclusive handle makes the operating system refuse the updater's own cleanup
        exclusive_fd = winapi::open_exclusive_file(temp_path);
        REQUIRE(exclusive_fd >= 0);
        REQUIRE_FALSE(fs::remove_file(temp_path));
    }
#endif

    GlobalSettings server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, binary_dir);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.UpdateFilesInMemory, in_memory);
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept { safe_call([&] { server->Shutdown(); }); })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

#if !FO_WINDOWS
    if (corrupt_delivery) {
        // Overwrite the pinned file; atomic replacement would leave the backend reading the original bytes
        fs::disk_write_file corrupt_source {source_path};
        REQUIRE(static_cast<bool>(corrupt_source));
        REQUIRE(corrupt_source.write(make_const_span(obsolete.data(), obsolete.size())));
        REQUIRE(corrupt_source.flush());
    }
#endif

    // Native modules travel only to a client the server finds outdated
    string outdated_version {server_settings.Network.CompatibilityVersion};
    REQUIRE_FALSE(outdated_version.empty());
    outdated_version.front() = outdated_version.front() == '0' ? '1' : '0';

    BakerTests::OverrideSetting(client_settings.Network.CompatibilityVersion, outdated_version);
    BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
    auto client_pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = TestMetadata\nClientOnly = True\n")};
    client_settings.ApplyConfigFile(client_pack_config, "");
    client_settings.ApplyWritableRoot(writable);
    FileSystem metadata_source {};
    AddClientPackSource(metadata_source, client_settings, METADATA_PACK_NAME, true);
    REQUIRE_FALSE(ReadResourceConfig(metadata_source, false));
    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));

#if FO_WINDOWS
    // Release before reading the retained bytes or removing the directory, including on a failing assertion
    if (exclusive_fd >= 0) {
        winapi::close_exclusive_file(exclusive_fd);
        exclusive_fd = -1;
    }
#endif

    if (corrupt_delivery || hold_temp) {
        CHECK(updater.GetResult() == UpdaterResult::Failed);
        CHECK(updater.IsAborted());
        CHECK_FALSE(fs::exists(live_path));
        CHECK_FALSE(fs::exists(staged_path));
        REQUIRE(fs::exists(temp_path));
        CHECK(fs::hash_file(temp_path) != expected_hash);
    }
    else {
        CHECK(updater.GetResult() == UpdaterResult::BinariesStaged);
        CHECK_FALSE(updater.IsAborted());
        CHECK(fs::read_file(live_path) == optional<string> {expected});
        CHECK(fs::hash_file(live_path) == expected_hash);
        CHECK_FALSE(fs::exists(temp_path));
        CHECK_FALSE(fs::exists(staged_path));
    }
}

TEST_CASE("ClientUpdaterGameOnlyUpdatePreservesLocalConfigAfterRestart", "[client][updater][settings]")
{
    enum class LocalConfigCase
    {
        MissingDestination,
        ExistingDestination,
        EmptyDestination,
        UnreadableSource,
        EngineSettingsChange,
        AbsoluteSource,
    };

    auto config_case {GENERATE(LocalConfigCase::MissingDestination, LocalConfigCase::ExistingDestination, LocalConfigCase::EmptyDestination, LocalConfigCase::UnreadableSource, LocalConfigCase::EngineSettingsChange, LocalConfigCase::AbsoluteSource)};
    CAPTURE(config_case);
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    string install {PrepareClientUpdaterBakeOutput()};
    string published_root {MakeTempClientUpdaterBakeDir("settings-published")};
    string published {strex(published_root).combine_path("Client").str()};
    string writable {MakeTempClientUpdaterBakeDir("settings-writable")};
    string old_cache_path {config_case == LocalConfigCase::AbsoluteSource ? MakeTempClientUpdaterBakeDir("settings-external-source") : string {"CacheA"}};
    auto cleanup {scope_exit([&]() noexcept {
        (void)fs::remove_dir_tree(install);
        (void)fs::remove_dir_tree(published_root);
        (void)fs::remove_dir_tree(writable);

        if (config_case == LocalConfigCase::AbsoluteSource) {
            (void)fs::remove_dir_tree(old_cache_path);
        }
    })};
    REQUIRE(fs::create_directories(published));
    REQUIRE(fs::create_directories(writable));

    GlobalSettings client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(client_settings.Common.CachePath, old_cache_path);
    BakerTests::OverrideSetting(client_settings.Common.ResourcesPath, install);
    auto pack_config {ConfigFile("[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = Metadata\nClientOnly = True\n")};
    client_settings.ApplyConfigFile(pack_config, "");
    client_settings.ApplyWritableRoot(writable);
    CacheStorage old_cache {fs::make_writable_path(writable, old_cache_path)};
    CacheStorage new_cache {fs::make_writable_path(writable, "CacheB")};
    // What the client may not take, saved or given at its start, is skipped every time the settings are built, by the updater too
    string old_config {"Common.CachePath = CacheB\nClient.Language = ru18\nGame.Preference = kept\nGame.CliMode = local\nGeometry.MapHexWidth = 8\nView.MapMaxElevation = not-a-number\n"};
    old_cache.SetString(LOCAL_CONFIG_NAME, old_config);
    vector<string> profile_tokens {client_settings.Common.SecretSettingTokens};
    char program[] {"settings_test"};
    char cli_option[] {"--Game.CliMode"};
    char cli_value[] {"command"};
    char append_option[] {"--Common.SecretSettingTokens"};
    char append_value[] {"+cli-probe"};
    char refused_option[] {"--Geometry.MapHexWidth"};
    char refused_value[] {"8"};
    vector<CommandLineArg> args {program, cli_option, cli_value, append_option, append_value, refused_option, refused_value};
    ApplyAppSettingsOverrides(client_settings, CommandLineArgs {args}, nullptr, true);
    BakerTests::OverrideSetting(client_settings.Common.Packaged, true);
    REQUIRE(client_settings.GetCustomSetting("Game.Preference") == "kept");
    REQUIRE(client_settings.GetCustomSetting("Game.CliMode") == "command");
    REQUIRE(std::ranges::count(client_settings.Common.SecretSettingTokens, string {"cli-probe"}) == 1);
    REQUIRE(client_settings.Common.CachePath == "CacheB");
    GlobalSettings old_client_settings {false};
    old_client_settings.CopyFrom(client_settings);
    string preference {"kept"};

    if (config_case == LocalConfigCase::ExistingDestination) {
        new_cache.SetString(LOCAL_CONFIG_NAME, "Game.Preference = destination\n");
        preference = "destination";
    }
    else if (config_case == LocalConfigCase::EmptyDestination) {
        new_cache.SetString(LOCAL_CONFIG_NAME, "");
        preference = "";
    }

    string next_profile {};
#define SETTING_GROUP(group, ...)
#define SETTING_GROUP_END(group)
#define SETTING(type, group, name, ...) \
    if (SettingNames::group##_##name == SettingNames::Common_SecretSettingTokens) { \
        BakerTests::AppendConfigBakerSetting(next_profile, SettingNames::group##_##name, profile_tokens); \
    } \
    else if (config_case == LocalConfigCase::EngineSettingsChange && SettingNames::group##_##name == SettingNames::View_MapMaxElevation) { \
        next_profile += strex("View.MapMaxElevation = {}\n", client_settings.View.MapMaxElevation + 1).str(); \
    } \
    else if (SettingNames::group##_##name != SettingNames::Common_UserWritablePath) { \
        BakerTests::AppendConfigBakerSetting(next_profile, SettingNames::group##_##name, client_settings.group.name); \
    }
#include "Settings.inc"
    next_profile += "Game.Profile = updated\n[ResourcePack]\nName = Embedded\nClientOnly = True\n[ResourcePack]\nName = Metadata\nClientOnly = True\n";

    if (config_case == LocalConfigCase::UnreadableSource) {
        // A directory under the name of the file exists and cannot be read
        string old_config_path {strex(fs::make_writable_path(writable, old_cache_path)).combine_path(LOCAL_CONFIG_NAME).str()};
        REQUIRE(fs::remove_file(old_config_path));
        REQUIRE(fs::create_directories(old_config_path));
    }

    auto metadata {BakerTests::MakeMetadataBlob({})};

    for (const string& directory : {install, published}) {
        ResourcePackWriter writer {strex(directory).combine_path("Metadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", metadata);
        writer.AddFile("(Root).fomain-client", {reinterpret_cast<const uint8_t*>(next_profile.data()), next_profile.size()});
        writer.Finish();
    }

    GlobalSettings server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published_root);
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = Metadata\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published).combine_path("NoBinaries").str());
    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto shutdown {scope_exit([&]() noexcept { safe_call([&] { server->Shutdown(); }); })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());

    Updater updater {&client_settings, &GetApp()->MainWindow};
    REQUIRE(WaitForUpdaterResult(updater));
    REQUIRE(client_settings.GetLocalConfigCachePath().has_value());

    if (config_case == LocalConfigCase::UnreadableSource) {
        CHECK(updater.GetResult() == UpdaterResult::Failed);
        CHECK(client_settings.GetCustomSetting("Game.Preference") == "kept");
        CHECK(*client_settings.GetLocalConfigCachePath() == fs::make_writable_path(writable, old_cache_path));
        CHECK_FALSE(new_cache.HasEntry(LOCAL_CONFIG_NAME));
        return;
    }

    CHECK(old_cache.GetString(LOCAL_CONFIG_NAME) == old_config);

    if (config_case == LocalConfigCase::EngineSettingsChange) {
        CHECK(updater.GetResult() == UpdaterResult::SettingsRestartRequired);
        CHECK(client_settings.GetCustomSetting("Game.Preference") == "kept");
        CHECK(*client_settings.GetLocalConfigCachePath() == fs::make_writable_path(writable, old_cache_path));
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == old_config);
    }
    else {
        REQUIRE(updater.GetResult() == UpdaterResult::ResourcesReady);
        CHECK(client_settings.GetCustomSetting("Game.Profile") == "updated");
        CHECK(client_settings.GetCustomSetting("Game.Preference") == preference);
        CHECK(client_settings.GetCustomSetting("Game.CliMode") == "command");
        CHECK(std::ranges::count(client_settings.Common.SecretSettingTokens, string {"cli-probe"}) == 1);
        CHECK(*client_settings.GetLocalConfigCachePath() == fs::make_writable_path(writable, "CacheB"));
    }

    auto save_preference {[](GlobalSettings& settings, string_view value) {
        auto client {TestClientServerIntegration::MakeClientEngine(settings)};
        auto shutdown_client {scope_exit([&client]() noexcept { safe_call([&client] { client->Shutdown(); }); })};
        vector<string> options {"Game.Preference", string(value)};
        Client_Game_SetUserConfig(client, options);
    }};

    if (config_case == LocalConfigCase::MissingDestination) {
        save_preference(client_settings, "edited");
        CHECK(old_cache.GetString(LOCAL_CONFIG_NAME) == old_config);
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == "Game.Preference = edited\n");
        preference = "edited";
    }
    if (config_case == LocalConfigCase::MissingDestination || config_case == LocalConfigCase::AbsoluteSource) {
        string new_config {new_cache.GetString(LOCAL_CONFIG_NAME)};
        save_preference(old_client_settings, "late");
        CHECK(old_cache.GetString(LOCAL_CONFIG_NAME) == "Game.Preference = late\n");
        CHECK(new_cache.GetString(LOCAL_CONFIG_NAME) == new_config);
    }

    GlobalSettings restarted {false};
    restarted.SetupResourceConfig(next_profile);
    restarted.ApplyWritableRoot(writable);
    ApplyAppSettingsOverrides(restarted, CommandLineArgs {args}, nullptr, true);
    CHECK(restarted.GetCustomSetting("Game.Preference") == preference);
    CHECK(restarted.GetCustomSetting("Game.CliMode") == "command");
    CHECK(std::ranges::count(restarted.Common.SecretSettingTokens, string {"cli-probe"}) == 1);
    CHECK((restarted.View.MapMaxElevation == client_settings.View.MapMaxElevation) == (config_case != LocalConfigCase::EngineSettingsChange));
}

TEST_CASE("ClientUpdaterDoesNotSurfaceOutdatedMetadataLayoutBeforeRepair")
{
    using namespace TestClientServerIntegration;

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings client_settings {MakeClientTestSettings(port)};
    string updater_bake_output {PrepareClientUpdaterBakeOutput()};
    auto cleanup_updater_bake_output {scope_exit([&updater_bake_output]() noexcept { (void)fs::remove_dir_tree(updater_bake_output); })};
    string pack_name {"OutdatedClientPack"};
    string metadata_path {strex(updater_bake_output).combine_path(pack_name).combine_path("Metadata.fometa-client").str()};

    STATIC_REQUIRE(METADATA_FILE_VERSION > 1);
    constexpr uint16_t outdated_file_version {METADATA_FILE_VERSION - 1};
    vector<uint8_t> outdated_metadata {};
    data_writer outdated_writer {outdated_metadata};
    outdated_writer.write<uint32_t>(METADATA_FILE_MAGIC);
    outdated_writer.write<uint16_t>(outdated_file_version);
    outdated_writer.write<uint16_t>(numeric_cast<uint16_t>(BakerTests::TEST_METADATA_VERSION.length()));
    outdated_writer.write_string_bytes(BakerTests::TEST_METADATA_VERSION);
    outdated_writer.write<uint16_t>(uint16_t {0});

    REQUIRE(fs::write_file(metadata_path, outdated_metadata));
    BakerTests::OverrideSetting(client_settings.Baking.BakeOutput, updater_bake_output);
    auto client_pack_config {ConfigFile(strex("[ResourcePack]\nName = {}\nClientOnly = True\n", pack_name).str())};
    client_settings.ApplyConfigFile(client_pack_config, "");

    CHECK_NOTHROW([&client_settings] {
        Updater updater {&client_settings, &GetApp()->MainWindow};
        ignore_unused(updater);
    }());
}

TEST_CASE("SingleGameplayWorkerProcessesRequestsFromTwoClientsWithoutLostUpdates", "[network][player]")
{
    bool dedicated_remote_only {GENERATE(false, true)};
    bool simulation_paused {GENERATE(false, true)};
    CAPTURE(dedicated_remote_only, simulation_paused);

    int32_t login_calls {0};
    int32_t world_steps {0};
    int32_t world_sum {0};
    map<ident_t, int32_t> steps_by_player {};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    auto first_settings {MakeClientTestSettings(port)};
    auto second_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableInterthreadTransport, dedicated_remote_only);
    BakerTests::OverrideSetting(server_settings.Network.WebSocketPort, 0);
    BakerTests::OverrideSetting(first_settings.ClientNetwork.RequireInterthreadTransport, !dedicated_remote_only);
    BakerTests::OverrideSetting(second_settings.ClientNetwork.RequireInterthreadTransport, !dedicated_remote_only);

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto first {TestClientServerIntegration::MakeClientEngine(first_settings)};
    auto second {TestClientServerIntegration::MakeClientEngine(second_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { second->Shutdown(); });
        safe_call([&] { first->Shutdown(); });
        safe_call([&] { server->Shutdown(); });
    })};

    REQUIRE(TestClientServerIntegration::WaitForServerStart(server).empty());
    REQUIRE(server->GetWorkerThreadCount() == 1);
    CHECK(HasInterthreadListener(port) == !dedicated_remote_only);
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        // Both scripting backends enter the same validated remote-call boundary. Native handlers keep this
        // worker/transport regression independent of the backend's fixture compiler and call syntax
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                login_calls++;
                auto logged {server->LoginPlayerToTempSession(player)};
                auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), true)};
                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                auto map {loc->GetMapByIndex(0)};
                server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
                server->SwitchPlayerCritter(logged, cr);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&](hstring, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                data_reader reader {data};
                int32_t step {reader.read<int32_t>()};
                world_steps++;
                world_sum += step;
                steps_by_player[player->GetId()]++;
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    auto login {[&](ptr<ClientEngine> client, size_t expected_connections) {
        client->Connect();
        REQUIRE(WaitForConnected(client, server, expected_connections));
        client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);
        nanotime deadline {nanotime::now() + std::chrono::seconds {10}};

        while (nanotime::now() < deadline) {
            first->MainLoop();
            second->MainLoop();

            if (client->GetChosen()) {
                return true;
            }

            coarse_sleep(std::chrono::milliseconds {2});
        }

        return false;
    }};

    REQUIRE(login(first, 1));
    REQUIRE(login(second, 2));
    CHECK(first->GetChosen()->GetId() != second->GetChosen()->GetId());
    if (simulation_paused) {
        server->PauseSimulation();
    }
    synctime simulation_time {server->GameTime.GetSynchronizedTime()};
    vector<uint8_t> payload {};
    data_writer writer {payload};
    writer.write<int32_t>(7);

    for (int32_t i {0}; i < 32; i++) {
        first->SendRemoteCall(first->Hashes.to_hashed_string("UnitTestWorldStep"), first->GetCurPlayer(), payload, RemoteCallAudience::Owner);
        second->SendRemoteCall(second->Hashes.to_hashed_string("UnitTestWorldStep"), second->GetCurPlayer(), payload, RemoteCallAudience::Owner);
        first->MainLoop();
        second->MainLoop();
    }

    bool complete {false};
    nanotime deadline {nanotime::now() + std::chrono::seconds {10}};

    while (nanotime::now() < deadline) {
        first->MainLoop();
        second->MainLoop();
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        {
            auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};
            complete = world_steps >= 64;

            if (complete) {
                CHECK(login_calls == 2);
                CHECK(world_steps == 64);
                CHECK(world_sum == 448);
                REQUIRE(steps_by_player.size() == 2);

                for (const auto& [id, steps] : steps_by_player) {
                    CAPTURE(id);
                    CHECK(steps == 32);
                }
            }
        }

        if (complete) {
            break;
        }

        coarse_sleep(std::chrono::milliseconds {2});
    }

    REQUIRE(complete);
    CHECK(GetServerConnectionCount(server) == 2);
    if (simulation_paused) {
        CHECK(server->IsSimulationPaused());
        CHECK(server->GameTime.GetSynchronizedTime() == simulation_time);
        server->ResumeSimulation();
    }
    first->Disconnect();
    second->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ObserverSeesPlayerCritterGoOfflineAndComeBack", "[network][player]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};

    // Both sessions share one map, which the login reaches only on the single logic worker
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto observed_settings {MakeClientTestSettings(port)};
    auto observer_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto observed {TestClientServerIntegration::MakeClientEngine(observed_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { observed->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);
    REQUIRE(LogInSharedMapSession(observed, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, observed, server, 2));

    ident_t observed_id {observed->GetChosen()->GetId()};

    auto observer_sees_offline {[&](bool offline) {
        auto view {FindMapCritter(observer, observed_id)};
        return view && view->GetControlledByPlayer() && view->GetIsPlayerOffline() == offline;
    }};

    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return observer_sees_offline(false); }));

    // Only the observers learn of the departure: the leaving player is already unlinked from its critter
    observed->Disconnect();
    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return !observed->IsConnected() && !observed->GetChosen() && observer_sees_offline(true); }));
    REQUIRE(WaitForServerConnectionCount(server, 1));

    // A new session takes the same critter back, and the observers see its player online again
    REQUIRE(LogInSharedMapSession(observed, observer, server, 2));
    REQUIRE(observed->GetChosen()->GetId() == observed_id);
    CHECK_FALSE(observed->GetChosen()->GetIsPlayerOffline());
    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return observer_sees_offline(false); }));

    observed->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ClientStaysConnectedWhenACallbackOfAReceivedPropertyFails", "[network][property]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};

    // Both sessions share one map, which the login reaches only on the single logic worker
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto writer_settings {MakeClientTestSettings(port)};
    auto reader_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto writer {TestClientServerIntegration::MakeClientEngine(writer_settings)};
    auto reader {TestClientServerIntegration::MakeClientEngine(reader_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { reader->Shutdown(); });
        safe_call([&] { writer->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);
    REQUIRE(LogInSharedMapSession(writer, reader, server, 1));
    REQUIRE(LogInSharedMapSession(reader, writer, server, 2));

    ident_t writer_id {writer->GetChosen()->GetId()};
    auto find_mark {[](ptr<ClientEngine> client) { return client->GetPropertyRegistrar(CritterProperties::ENTITY_TYPE_NAME)->FindProperty("UnitTestClientMark"); }};
    auto writer_mark {find_mark(writer)};
    auto reader_mark {find_mark(reader)};
    REQUIRE(writer_mark);
    REQUIRE(reader_mark);
    REQUIRE(PumpClientsUntil(writer, reader, [&]() { return static_cast<bool>(FindMapCritter(reader, writer_id)); }));

    int32_t failed_callbacks {};
    int32_t next_callbacks {};
    reader_mark->AddPostSetter([&next_callbacks](nptr<Entity>, ptr<const Property>) { next_callbacks++; });
    reader_mark->AddPostSetter([&failed_callbacks](nptr<Entity>, ptr<const Property>) {
        failed_callbacks++;
        throw GenericException("Property callback failed");
    });

    auto previous_exception_callback {exceptions::get_callback()};
    std::atomic_int exception_reports {};
    exceptions::set_callback([&exception_reports](string_view, const stack_trace::catched_data&, bool) { exception_reports.fetch_add(1); });
    auto restore_exception_callback {scope_exit([previous = std::move(previous_exception_callback)]() mutable noexcept { exceptions::set_callback(std::move(previous)); })};

    // The second value proves that the connection still carries messages after the first failure
    for (int32_t value : {7, 8}) {
        writer->GetChosen()->SetValueAsInt(writer_mark, value);

        REQUIRE(PumpClientsUntil(writer, reader, [&]() {
            auto view {FindMapCritter(reader, writer_id)};
            return view && view->GetValueAsInt(reader_mark) == value;
        }));
    }

    CHECK(failed_callbacks == 2);
    CHECK(next_callbacks == 2);
    CHECK(exception_reports.load() == 2);
    CHECK(reader->IsConnected());
    CHECK(reader->GetChosen());

    writer->Disconnect();
    reader->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("InventoryVisibilityChangesReachObserversWithTheNextRefresh", "[network][property]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};

    // Both sessions share one map, which the login reaches only on the single logic worker
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto owner_settings {MakeClientTestSettings(port)};
    auto observer_settings {MakeClientTestSettings(port)};

    // Only a negative mark hides an item, so a new one with its zero mark is public at once
    auto server {safe_alloc::make_refcounted<ServerEngine>(&server_settings, TestClientServerIntegration::MakeServerTestResources(), std::nullopt, [](ServerHooks& hooks) {
        hooks.SetInventoryItemVisibility("Test", [](ptr<const Item> item) {
            auto mark {item->GetProperties()->GetRegistrar()->FindProperty("InventoryMark")};
            FO_VERIFY_AND_THROW(mark, "Inventory mark is missing");
            return item->GetProperties()->GetValue<int32_t>(mark) >= 0;
        });
    })};
    auto owner {TestClientServerIntegration::MakeClientEngine(owner_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { owner->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server, unannounced_id = ident_t {}, announced_id = ident_t {}](hstring, nptr<Entity> caller, span<uint8_t> data, shared_ptr<ScriptCallCompletion>) mutable {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto cr {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(cr, "Inventory steps require a controlled critter");
                data_reader reader {data};
                int32_t step {reader.read<int32_t>()};
                hstring item_pid {server->Hashes.to_hashed_string("UnitTestSharedItem")};
                auto mark {server->GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME)->FindProperty("InventoryMark")};
                FO_VERIFY_AND_THROW(mark, "Inventory mark is missing");

                auto write_mark {[&](ident_t item_id, int32_t value) {
                    auto item {cr->GetInvItem(item_id)};
                    FO_VERIFY_AND_THROW(item, "Inventory item is missing", item_id);
                    item->GetPropertiesForEdit()->SetValue<int32_t>(mark, value);
                }};

                if (step == 0) {
                    // Map generation adds items this way: the owner is not told, the observers of the critter are
                    unannounced_id = server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), false)->GetId();
                }
                else if (step == 1) {
                    announced_id = server->CrMngr.AddItemToCritter(cr, server->ItemMngr.CreateItem(item_pid, nullptr), true)->GetId();
                    write_mark(announced_id, 513);

                    // The client of the owner has never seen this critter
                    auto stranger {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
                    auto stranger_item {server->CrMngr.AddItemToCritter(stranger, server->ItemMngr.CreateItem(item_pid, nullptr), true)};
                    player->Send_Inventory(stranger, vector<ptr<const Item>> {stranger_item});
                    server->CrMngr.DestroyCritter(stranger);
                }
                else if (step == 2 || step == 4) {
                    // The second write is visible to the observer, so its arrival shows what became of the first one
                    write_mark(announced_id, step == 2 ? -5 : 1027);
                    write_mark(unannounced_id, step);
                }
                else if (step == 3 || step == 5) {
                    cr->Broadcast_Inventory();
                }
                else {
                    auto announced {cr->GetInvItem(announced_id)};
                    FO_VERIFY_AND_THROW(announced, "Announced item is missing");
                    server->ItemMngr.DestroyItem(announced);
                }
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    REQUIRE(LogInSharedMapSession(owner, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, owner, server, 2));

    ident_t owner_id {owner->GetChosen()->GetId()};
    auto find_mark {[](ptr<ClientEngine> client) { return client->GetPropertyRegistrar(ItemProperties::ENTITY_TYPE_NAME)->FindProperty("InventoryMark"); }};
    auto owner_mark {find_mark(owner)};
    auto observer_mark {find_mark(observer)};
    REQUIRE(owner_mark);
    REQUIRE(observer_mark);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return static_cast<bool>(FindMapCritter(observer, owner_id)); }));

    auto read_marks {[](nptr<CritterView> cr, ptr<const Property> mark) {
        vector<int32_t> marks {};

        if (cr) {
            for (const auto& item : cr->GetInvItems()) {
                marks.emplace_back(item->GetProperties()->GetValue<int32_t>(mark));
            }
        }

        return marks;
    }};
    auto owner_marks {[&]() { return read_marks(owner->GetChosen(), owner_mark); }};
    auto observer_marks {[&]() { return read_marks(FindMapCritter(observer, owner_id), observer_mark); }};

    auto run_step {[&](int32_t step) {
        vector<uint8_t> payload {};
        data_writer writer {payload};
        writer.write<int32_t>(step);
        owner->SendRemoteCall(owner->Hashes.to_hashed_string("UnitTestWorldStep"), owner->GetCurPlayer(), payload, RemoteCallAudience::Owner);
    }};

    run_step(0);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return observer_marks() == vector<int32_t> {0}; }));
    CHECK(owner_marks().empty());

    // A write that keeps the item visible reaches both sides without a refresh
    run_step(1);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return owner_marks() == vector<int32_t> {513} && observer_marks() == vector<int32_t> {0, 513}; }));

    // The observer never learns the value that hides the item, and the item leaves with the refresh
    run_step(2);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return owner_marks() == vector<int32_t> {-5} && observer_marks() == vector<int32_t> {2, 513}; }));
    run_step(3);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return observer_marks() == vector<int32_t> {2}; }));

    // The observer skips a value of an item that it does not have yet, and the refresh brings the item
    run_step(4);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return owner_marks() == vector<int32_t> {1027} && observer_marks() == vector<int32_t> {4}; }));
    run_step(5);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return observer_marks() == vector<int32_t> {4, 1027}; }));

    run_step(6);
    REQUIRE(PumpClientsUntil(owner, observer, [&]() { return owner_marks().empty() && observer_marks() == vector<int32_t> {4}; }));
    CHECK(owner->IsConnected());
    CHECK(observer->IsConnected());

    owner->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ServerReportsPlayerInputWaitingForALock", "[network][server][locks]")
{
    struct Probe
    {
        std::atomic_int Reports {};
        std::atomic_bool LoggedIn {};
    };

    auto probe {safe_alloc::make_shared<Probe>()};
    logging::set_callback("player-lock-wait", [probe](logging::type, string_view message, nptr<const stack_trace::catched_data>) mutable {
        if (message.find("Player job lock wait:") != string_view::npos) {
            probe->Reports.fetch_add(1);
        }
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("player-lock-wait", {}); })};

    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    auto client_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto client {TestClientServerIntegration::MakeClientEngine(client_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { client->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&server, probe](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) mutable {
                ptr<Player> player {caller.dyn_cast<Player>()};
                server->LoginPlayerToTempSession(player);
                probe->LoggedIn.store(true);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    client->Connect();
    REQUIRE(WaitForConnected(client, server, 1));
    client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);

    auto pump_until {[&client](auto&& condition) {
        for (int32_t i {0}; i < 2000 && !condition(); i++) {
            client->MainLoop();
            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }

        return condition();
    }};

    REQUIRE(pump_until([&]() { return probe->LoggedIn.load(); }));
    auto players {server->EntityMngr.GetPlayers()};
    REQUIRE(players.size() == 1);

    // A short hold is ordinary contention and stays out of the log
    for (int32_t hold_ms : {50, 500}) {
        CHECK(probe->Reports.load() == 0);

        ScopedSyncContext holder {};
        holder.Sync(players.front());

        auto player_lock {players.front()->GetEntityLock()};
        REQUIRE(player_lock);
        REQUIRE(pump_until([&]() { return player_lock->WaiterCount() != 0; }));

        std::this_thread::sleep_for(std::chrono::milliseconds {hold_ms});
    }

    REQUIRE(pump_until([&]() { return probe->Reports.load() != 0; }));
    CHECK(probe->Reports.load() == 1);
    CHECK(client->IsConnected());

    client->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ClientReceivesAttachmentMasterOnFirstSightAndAfterSameMapTransfer", "[network][map][attachments]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto first_settings {MakeClientTestSettings(port)};
    auto second_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto first {TestClientServerIntegration::MakeClientEngine(first_settings)};
    auto second {TestClientServerIntegration::MakeClientEngine(second_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { second->Shutdown(); });
        safe_call([&] { first->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        // The first player creates the master. The second player enters its hex, rebuilding local visibility
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server, master_id = ident_t {}](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) mutable {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto rider {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(rider, "Attachment requires a controlled critter");

                if (rider->GetIsAttached()) {
                    rider->DetachFromCritter();
                    return;
                }

                auto map {server->EntityMngr.GetMap(rider->GetMapId())};
                FO_VERIFY_AND_THROW(map, "Attachment requires a local map");

                if (!master_id) {
                    auto master {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
                    master_id = master->GetId();
                    server->MapMngr.TransferToMap(master, map, rider->GetHex(), mdir {}, std::nullopt);
                    rider->AttachToCritter(master);
                    return;
                }

                auto master {server->EntityMngr.GetCritter(master_id)};
                FO_VERIFY_AND_THROW(master, "Attachment master is missing");
                server->MapMngr.TransferToMap(rider, map, master->GetHex(), mdir {}, std::nullopt);
                rider->AttachToCritter(master);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    auto toggle_attachment {[](ptr<ClientEngine> client) {
        vector<uint8_t> payload {};
        data_writer writer {payload};
        writer.write<int32_t>(0);
        client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestWorldStep"), client->GetCurPlayer(), payload, RemoteCallAudience::Owner);
    }};

    REQUIRE(LogInSharedMapSession(first, second, server, 1));
    ident_t first_id {first->GetChosen()->GetId()};
    toggle_attachment(first);
    REQUIRE(PumpClientsUntil(first, second, [&]() {
        auto rider {first->GetChosen()};
        return rider && rider->GetIsAttached() && rider->GetAttachMaster();
    }));

    ident_t master_id {first->GetChosen()->GetAttachMaster()};
    REQUIRE(master_id != first_id);

    // Check exactly what a script sees on entry, before a later attachment update could repair an incomplete snapshot
    vector<ident_t> masters_on_entry {};
    Entity::EventCallbackData entry {};
    entry.Callback = [&masters_on_entry, first_id](FuncCallData& call) {
        nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};
        auto rider {entity.dyn_cast<CritterView>()};

        if (rider && rider->GetId() == first_id && rider->GetIsAttached()) {
            masters_on_entry.emplace_back(rider->GetAttachMaster());
        }

        return Entity::EventResult::ContinueChain;
    };
    entry.SubscriptionPtr = reinterpret_cast<uintptr_t>(&masters_on_entry);
    second->OnCritterIn.Subscribe(std::move(entry));
    auto unsubscribe {scope_exit([&]() noexcept { second->OnCritterIn.Unsubscribe(reinterpret_cast<uintptr_t>(&masters_on_entry)); })};

    REQUIRE(LogInSharedMapSession(second, first, server, 2));
    ident_t second_id {second->GetChosen()->GetId()};
    REQUIRE(PumpClientsUntil(first, second, [&]() {
        auto master {FindMapCritter(second, master_id)};
        return master && master->IsAttachedCritter(first_id) && FindMapCritter(second, first_id);
    }));
    REQUIRE(masters_on_entry.size() == 1);
    CHECK(masters_on_entry.front() == master_id);
    CHECK_FALSE(second->GetChosen()->GetIsAttached());
    CHECK_FALSE(second->GetChosen()->GetAttachMaster());

    toggle_attachment(second);
    REQUIRE(PumpClientsUntil(first, second, [&]() {
        auto master {FindMapCritter(second, master_id)};
        auto other_master {FindMapCritter(first, master_id)};
        return master && other_master && master->IsAttachedCritter(second_id) && other_master->IsAttachedCritter(second_id);
    }));
    REQUIRE(masters_on_entry.size() == 2);
    CHECK(masters_on_entry.back() == master_id);

    for (ptr<ClientEngine> client : {first.as_ptr(), second.as_ptr()}) {
        auto master {FindMapCritter(client, master_id)};
        REQUIRE(master);
        CHECK_FALSE(master->GetIsAttached());
        CHECK_FALSE(master->GetAttachMaster());
        CHECK(master->GetAttachedCritters().size() == 2);

        for (ident_t id : {first_id, second_id}) {
            auto rider {FindMapCritter(client, id)};
            REQUIRE(rider);
            CHECK(rider->GetIsAttached());
            CHECK(rider->GetAttachMaster() == master_id);
            CHECK(master->IsAttachedCritter(id));
        }
    }

    toggle_attachment(second);
    toggle_attachment(first);
    REQUIRE(PumpClientsUntil(first, second, [&]() {
        auto master {FindMapCritter(second, master_id)};
        auto rider {FindMapCritter(second, first_id)};
        return master && !master->HasAttachedCritters() && rider && !rider->GetIsAttached() && !rider->GetAttachMaster();
    }));

    first->Disconnect();
    second->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ObserverKeepsTheDrawnPlaceWhenAPlanStartedAheadArrives", "[network][movement]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    constexpr uint16_t move_speed {60};
    constexpr size_t steps_count {8};
    // A frame tick between the start and the sending is enough to put the plan a millisecond ahead
    int32_t ahead_ms {GENERATE(1, 300)};
    // Where the observer's copy stands when the plan arrives: behind its start, on its way, or aside
    hdir copy_dir {GENERATE(hdir::West, hdir::East, hdir::SouthEast)};

    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto observed_settings {MakeClientTestSettings(port)};
    auto observer_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto observed {TestClientServerIntegration::MakeClientEngine(observed_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { observed->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server, ahead_ms](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto cr {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(cr, "Movement requires a controlled critter");
                vector<mdir> steps(steps_count, mdir {hdir::East});
                server->StartCritterMoving(cr, move_speed, steps, vector<uint16_t> {numeric_cast<uint16_t>(steps_count)}, ipos16 {}, nullptr, std::chrono::milliseconds {ahead_ms});
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    REQUIRE(LogInSharedMapSession(observed, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, observed, server, 2));
    ident_t mover_id {observed->GetChosen()->GetId()};
    REQUIRE(PumpClientsUntil(observed, observer, [&]() { return static_cast<bool>(FindMapCritter(observer, mover_id)); }));

    auto copy {FindMapCritter(observer, mover_id)};
    auto map {observer->GetCurMap()};
    REQUIRE(map);
    mpos end_hex {copy->GetHex()};
    mpos copy_hex {copy->GetHex()};

    for (size_t i {0}; i < steps_count; i++) {
        REQUIRE(GeometryHelper::MoveHexByDir(end_hex, mdir {hdir::East}, map->GetSize()));
    }
    for (size_t i {0}; i < 2; i++) {
        REQUIRE(GeometryHelper::MoveHexByDir(copy_hex, mdir {copy_dir}, map->GetSize()));
    }

    map->MoveCritter(copy, copy_hex, false);

    auto drawn_pos {[&]() {
        auto view {FindMapCritter(observer, mover_id)};
        FO_VERIFY_AND_THROW(view, "The observed critter left sight");
        ipos32 pos {GeometryHelper::GetHexPos(view->GetHex())};
        return ipos32 {pos.x + view->GetHexOffset().x, pos.y + view->GetHexOffset().y};
    }};

    vector<uint8_t> payload {};
    data_writer writer {payload};
    writer.write<int32_t>(0);
    observed->SendRemoteCall(observed->Hashes.to_hashed_string("UnitTestWorldStep"), observed->GetCurPlayer(), payload, RemoteCallAudience::Owner);

    ipos32 last_pos {drawn_pos()};
    float64_t largest_excess {0.0};
    bool started {false};

    REQUIRE(PumpClientsUntil(observed, observer, [&]() {
        ipos32 pos {drawn_pos()};
        float64_t way {std::hypot(numeric_cast<float64_t>(pos.x - last_pos.x), numeric_cast<float64_t>(pos.y - last_pos.y))};
        // The copy may run at the catch-up rate, and a longer way round is walked in the time the server gave the plan
        float64_t reach {observer->GameTime.GetFrameDeltaTime().to_sec<float64_t>() * move_speed * observer->Settings->ClientMovement.CatchUpRate * 1.5};
        largest_excess = std::max(largest_excess, way - reach);
        last_pos = pos;

        auto view {FindMapCritter(observer, mover_id)};
        started = started || view->IsMoving();
        return started && !view->IsMoving();
    }));

    INFO("ahead_ms " << ahead_ms << ", copy direction " << mdir {copy_dir}.angle());
    CHECK(largest_excess < 8.0);
    CHECK(FindMapCritter(observer, mover_id)->GetHex() == end_hex);

    observed->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("RidersLeaveWithTheirMasterBeforeTheyAreAnnouncedDetached", "[network][map]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto rider_settings {MakeClientTestSettings(port)};
    auto observer_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(rider_settings.View.FadingDurationMs, 1000);
    BakerTests::OverrideSetting(observer_settings.View.FadingDurationMs, 1000);

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto rider_client {TestClientServerIntegration::MakeClientEngine(rider_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { rider_client->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        // The first call seats the rider, the second one carries its master to another map
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto rider {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(rider, "Travel requires a controlled critter");

                if (!rider->GetIsAttached()) {
                    auto map {server->EntityMngr.GetMap(rider->GetMapId())};
                    FO_VERIFY_AND_THROW(map, "Attachment requires a local map");
                    auto master {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
                    server->MapMngr.TransferToMap(master, map, rider->GetHex(), mdir {}, std::nullopt);
                    rider->AttachToCritter(master);
                    return;
                }

                auto master {server->EntityMngr.GetCritter(rider->GetAttachMaster())};
                FO_VERIFY_AND_THROW(master, "Attachment master is missing");
                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                server->MapMngr.TransferToMap(master, loc->GetMapByIndex(0), mpos {20, 20}, mdir {}, std::nullopt);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    auto world_step {[&]() {
        vector<uint8_t> payload {};
        data_writer writer {payload};
        writer.write<int32_t>(0);
        rider_client->SendRemoteCall(rider_client->Hashes.to_hashed_string("UnitTestWorldStep"), rider_client->GetCurPlayer(), payload, RemoteCallAudience::Owner);
    }};

    REQUIRE(LogInSharedMapSession(rider_client, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, rider_client, server, 2));
    ident_t rider_id {rider_client->GetChosen()->GetId()};
    ident_t left_map_id {rider_client->GetCurMap()->GetId()};

    world_step();
    REQUIRE(PumpClientsUntil(rider_client, observer, [&]() {
        auto rider {FindMapCritter(observer, rider_id)};
        return rider && rider->GetIsAttached() && rider_client->GetChosen() && rider_client->GetChosen()->GetIsAttached();
    }));

    ident_t master_id {rider_client->GetChosen()->GetAttachMaster()};
    REQUIRE(master_id);

    // Both clients must already see the master leaving at the moment the rider stops being attached to it
    vector<bool> master_was_leaving {};

    for (ptr<ClientEngine> client : {rider_client.as_ptr(), observer.as_ptr()}) {
        auto rider {FindMapCritter(client, rider_id)};
        REQUIRE(rider);

        rider->GetPropertyIsAttached()->AddPostSetter([&master_was_leaving, client, rider_id, master_id, left_map_id](nptr<Entity> entity, ptr<const Property>) FO_DEFERRED {
            auto changed {entity.dyn_cast<CritterView>()};
            auto map {client->GetCurMap()};

            if (changed && changed->GetId() == rider_id && !changed->GetIsAttached() && map && map->GetId() == left_map_id) {
                auto master {FindMapCritter(client, master_id)};
                master_was_leaving.emplace_back(!master || master->IsFinishing());
            }
        });
    }

    world_step();
    REQUIRE(PumpClientsUntil(rider_client, observer, [&]() {
        auto map {rider_client->GetCurMap()};
        auto rider {rider_client->GetMapChosen()};
        auto left_rider {FindMapCritter(observer, rider_id)};
        return map && map->GetId() != left_map_id && rider && rider->GetIsAttached() && rider->GetAttachMaster() == master_id && (!left_rider || left_rider->IsFinishing());
    }));

    REQUIRE(master_was_leaving.size() == 2);
    CHECK(master_was_leaving[0]);
    CHECK(master_was_leaving[1]);

    rider_client->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ClientKeepsTheDepartedMapLivingUntilItsRetainTimeEnds", "[network][map]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    constexpr int32_t retain_time {1500};
    bool retain {GENERATE(true, false)};

    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto traveller_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(traveller_settings.View.DepartedMapRetainMs, retain ? retain_time : 0);
    BakerTests::OverrideSetting(traveller_settings.View.FadingDurationMs, 200);
    // The retaining traveller also takes its arrival in budgeted steps, the other one in a single frame
    BakerTests::OverrideSetting(traveller_settings.View.MapArrivalFrameBudgetMs, retain ? 1 : 0);
    auto observer_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto traveller {TestClientServerIntegration::MakeClientEngine(traveller_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { traveller->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        // The world-step call already declared in the test metadata carries the traveller to a map of its own
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto cr {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(cr, "Travel requires a controlled critter");
                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                server->MapMngr.TransferToMap(cr, loc->GetMapByIndex(0), mpos {20, 20}, mdir {}, std::nullopt);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    REQUIRE(LogInSharedMapSession(traveller, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, traveller, server, 2));

    ident_t traveller_id {traveller->GetChosen()->GetId()};
    ident_t observer_id {observer->GetChosen()->GetId()};
    ident_t shared_map_id {traveller->GetCurMap()->GetId()};

    REQUIRE(PumpClientsUntil(traveller, observer, [&]() { return !!FindMapCritter(traveller, observer_id); }));

    auto travel {[&]() {
        ident_t left_map_id {traveller->GetCurMap()->GetId()};
        vector<uint8_t> payload {};
        data_writer writer {payload};
        writer.write<int32_t>(0);
        traveller->SendRemoteCall(traveller->Hashes.to_hashed_string("UnitTestWorldStep"), traveller->GetCurPlayer(), payload, RemoteCallAudience::Owner);

        return PumpClientsUntil(traveller, observer, [&]() {
            auto map {traveller->GetCurMap()};
            auto chosen {traveller->GetMapChosen()};
            return map && map->GetId() != left_map_id && chosen && chosen->GetMap() == map;
        });
    }};

    REQUIRE(travel());
    nanotime placed_time {nanotime::now()};

    auto arrived {traveller->GetCurMap()};
    REQUIRE(arrived);
    CHECK_FALSE(arrived->IsStaticDataLoading());
    CHECK(arrived->GetItem(STATIC_ITEM_ID));

    if (!retain) {
        CHECK_FALSE(traveller->GetDepartedMap());
        return;
    }

    // The map left behind keeps the observer in place while the traveller's own critter fades out of it
    auto departed {traveller->GetDepartedMap()};
    REQUIRE(departed);
    CHECK(departed->GetId() == shared_map_id);
    CHECK(departed->IsDeparted());
    CHECK_FALSE(traveller->GetCurMap()->IsDeparted());
    CHECK(departed != traveller->GetCurMap());

    auto departed_self {departed->GetCritter(traveller_id)};
    REQUIRE(departed_self);
    CHECK(departed_self->IsFinishing());
    CHECK(departed_self != traveller->GetMapChosen());
    REQUIRE(departed->GetCritter(observer_id));
    CHECK_FALSE(departed->GetCritter(observer_id)->IsFinishing());

    REQUIRE(PumpClientsUntil(traveller, observer, [&]() { return traveller->GetDepartedMap() && !traveller->GetDepartedMap()->GetCritter(traveller_id); }));
    CHECK(traveller->GetMapChosen());

    SECTION("RetainTimeEnds")
    {
        REQUIRE(PumpClientsUntil(traveller, observer, [&]() { return !traveller->GetDepartedMap(); }));
        CHECK(nanotime::now() - placed_time >= std::chrono::milliseconds {retain_time / 2});
        CHECK(traveller->GetMapChosen());
    }

    SECTION("ReleaseEndsTheRetentionAtTheNextFrame")
    {
        traveller->ReleaseDepartedMap();
        CHECK(traveller->GetDepartedMap());
        traveller->MainLoop();
        CHECK_FALSE(traveller->GetDepartedMap());
    }

    SECTION("NextDepartureTakesThePlaceOfTheEarlierOne")
    {
        ident_t second_map_id {traveller->GetCurMap()->GetId()};
        REQUIRE(travel());
        auto second_departed {traveller->GetDepartedMap()};
        REQUIRE(second_departed);
        CHECK(second_departed->GetId() == second_map_id);
    }

    SECTION("DisconnectDropsTheDepartedMap")
    {
        traveller->Disconnect();
        REQUIRE(PumpClientsUntil(traveller, observer, [&]() { return !traveller->IsConnected(); }));
        CHECK_FALSE(traveller->GetDepartedMap());
    }

    traveller->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ClientDoesNotReportAWalkEndingOnTheDepartedMap", "[network][map]")
{
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    bool off_map {GENERATE(true, false)};

    auto server_settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Server.SingleThreadedLogic, true);
    auto traveller_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(traveller_settings.View.DepartedMapRetainMs, 3000);
    // The departed copy of the traveller fades out slowly enough to finish its walk first
    BakerTests::OverrideSetting(traveller_settings.View.FadingDurationMs, 2000);
    auto observer_settings {MakeClientTestSettings(port)};

    auto server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    auto traveller {TestClientServerIntegration::MakeClientEngine(traveller_settings)};
    auto observer {TestClientServerIntegration::MakeClientEngine(observer_settings)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { observer->Shutdown(); });
        safe_call([&] { traveller->Shutdown(); });

        safe_call([&] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());

    SetSharedMapLoginHandler(server);

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        // The traveller leaves either for the global map, where the client has no current map, or for another map
        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [&server, off_map](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                auto cr {player->GetControlledCritter()};
                FO_VERIFY_AND_THROW(cr, "Travel requires a controlled critter");

                if (off_map) {
                    server->MapMngr.TransferOffMap(cr, {});
                    return;
                }

                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                server->MapMngr.TransferToMap(cr, loc->GetMapByIndex(0), mpos {20, 20}, mdir {}, std::nullopt);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    REQUIRE(LogInSharedMapSession(traveller, observer, server, 1));
    REQUIRE(LogInSharedMapSession(observer, traveller, server, 2));

    ident_t traveller_id {traveller->GetChosen()->GetId()};
    ident_t left_map_id {traveller->GetCurMap()->GetId()};

    vector<uint8_t> payload {};
    data_writer writer {payload};
    writer.write<int32_t>(0);
    traveller->SendRemoteCall(traveller->Hashes.to_hashed_string("UnitTestWorldStep"), traveller->GetCurPlayer(), payload, RemoteCallAudience::Owner);

    REQUIRE(PumpClientsUntil(traveller, observer, [&]() {
        auto map {traveller->GetCurMap()};
        auto departed {traveller->GetDepartedMap()};
        bool arrived {off_map ? !map && traveller->GetChosen() : map && map->GetId() != left_map_id && traveller->GetMapChosen()};
        return arrived && departed && departed->GetCritter(traveller_id);
    }));

    // A walk of the departed copy reports its arrival like a local prediction would, unless the engine holds it back
    auto departed {traveller->GetDepartedMap()};
    REQUIRE(departed);
    auto walker {departed->GetCritter(traveller_id)};
    REQUIRE(walker);
    walker->SetMoving(safe_alloc::make_refcounted<MovingContext>(departed->GetSize(), uint16_t {137}, vector<mdir> {mdir {0}}, vector<uint16_t> {1}, traveller->GameTime.GetFrameTime(), timespan {}, walker->GetHex(), ipos16 {}, ipos16 {}));
    REQUIRE(walker->IsMoving());

    bool walk_ended {};
    REQUIRE_NOTHROW(walk_ended = PumpClientsUntil(traveller, observer, [&]() {
        auto departed_now {traveller->GetDepartedMap()};
        auto walker_now {departed_now ? departed_now->GetCritter(traveller_id) : nullptr};
        return !walker_now || !walker_now->IsMoving();
    }));
    REQUIRE(walk_ended);

    auto departed_after {traveller->GetDepartedMap()};
    REQUIRE(departed_after);
    auto walker_after {departed_after->GetCritter(traveller_id)};
    REQUIRE(walker_after);
    CHECK_FALSE(walker_after->IsMoving());
    CHECK(traveller->IsConnected());

    traveller->Disconnect();
    observer->Disconnect();
    REQUIRE(WaitForServerConnectionCount(server, 0));
}

struct RpcTransportProbe
{
    mutex Locker {};
    shared_ptr<ScriptCallCompletion> Retained {};
    shared_ptr<ServerConnection::RuntimeState> Runtime {};
    std::atomic<bool> Entered {};
    std::atomic<bool> Finished {};
    std::atomic<bool> Release {};
    std::atomic<bool> HasCompletion {};
    std::atomic<uint32_t> Warnings {};
};

template<typename Predicate>
static auto WaitForRpcTransportProbe(Predicate&& predicate) -> bool
{
    nanotime deadline {nanotime::now() + std::chrono::seconds {15}};

    while (!predicate()) {
        if (nanotime::now() >= deadline) {
            return false;
        }

        coarse_sleep(std::chrono::milliseconds {1});
    }

    return true;
}

static void CheckRpcRuntimeTransport(bool disconnect, bool deferred, bool disabled)
{
    auto probe {safe_alloc::make_shared<RpcTransportProbe>()};
    logging::set_callback("rpc-runtime-transport", [probe](logging::type, string_view message, nptr<const stack_trace::catched_data>) mutable {
        if (message.find("RPC runtime warning:") != string_view::npos && message.find("cause=pending-call") != string_view::npos) {
            probe->Warnings.fetch_add(1);
        }
    });
    auto restore_logger {scope_exit([]() noexcept { logging::set_callback("rpc-runtime-transport", {}); })};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    auto settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(settings.Server.SingleThreadedLogic, true);
    BakerTests::OverrideSetting(settings.Network.DisableZlibCompression, true);
    BakerTests::OverrideSetting(settings.ServerNetwork.RemoteCallWarningTimeMs, !disconnect && !disabled ? 1000 : 0);
    BakerTests::OverrideSetting(settings.ServerNetwork.RemoteCallTimeoutMs, disconnect ? 1000 : 0);
    BakerTests::OverrideSetting(settings.ServerNetwork.MaxPendingRemoteCalls, disabled ? 0 : 8);
    auto server {TestClientServerIntegration::MakeServerEngine(settings)};
    auto shutdown {scope_exit([probe, &server]() mutable noexcept {
        probe->Release.store(true);

        {
            scoped_lock locker {probe->Locker};
            probe->Retained.reset();
        }

        safe_call([&server] {
            if (server->IsStarted()) {
                server->Shutdown();
            }
        });
    })};
    string error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(error);
    REQUIRE(error.empty());
    hstring call_name {};

    {
        REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&server]() noexcept { safe_call([&server] { server->Unlock(); }); })};
        call_name = server->Hashes.to_hashed_string("UnitTestLogin");
        server->SetRemoteCallHandler(
            call_name,
            [probe, deferred](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion> completion) mutable {
                auto player {caller.dyn_cast<Player>()};
                FO_VERIFY_AND_THROW(player, "RPC transport probe requires a player");

                {
                    scoped_lock locker {probe->Locker};
                    probe->Runtime = player->GetConnection()->GetRuntimeState();

                    if (deferred) {
                        probe->Retained = completion;
                    }
                }

                probe->HasCompletion.store(!!completion);
                probe->Entered.store(true);

                if (!deferred) {
                    while (!probe->Release.load()) {
                        coarse_sleep(std::chrono::milliseconds {1});
                    }
                }

                probe->Finished.store(true);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    RawChannelClient client {port};
    NetOutBuffer handshake {128};
    handshake.StartMsg(NetMessage::Handshake);
    handshake.Write(settings.Network.CompatibilityVersion);
    handshake.Write<string_view>(server->GetMetadataVersion());
    handshake.Write<uint32_t>(FO_UPDATER_VERSION);
    handshake.Write<string_view>("Windows-win64");
    handshake.EndMsg();
    client.Send(handshake.GetData());
    REQUIRE(WaitForRpcTransportProbe([&] {
        auto data {client.GetPlaintext()};
        NetInBuffer response {data.size()};
        response.AddData(data);

        if (!response.NeedProcess()) {
            return false;
        }

        REQUIRE(response.ReadMsg() == NetMessage::HandshakeAnswer);
        CHECK_FALSE(response.Read<bool>());
        CHECK_FALSE(response.Read<bool>());
        CHECK_FALSE(response.Read<bool>());
        return true;
    }));
    NetOutBuffer request {32};
    request.StartMsg(NetMessage::RemoteCall);
    request.Write<hstring::hash_t>(call_name.as_hash());
    request.Write<int32_t>(0);
    request.EndMsg();
    client.Send(request.GetData());
    REQUIRE(WaitForRpcTransportProbe([&] { return probe->Entered.load(); }));
    shared_ptr<ServerConnection::RuntimeState> runtime {};

    {
        scoped_lock locker {probe->Locker};
        runtime = probe->Runtime;
    }

    REQUIRE(runtime);

    if (disabled) {
        CHECK_FALSE(probe->HasCompletion.load());
        CHECK_FALSE(ServerConnection::IsRuntimeStateActive(runtime));
        CHECK_FALSE(client.IsDisconnected());
    }
    else if (disconnect) {
        REQUIRE(WaitForRpcTransportProbe([&] { return client.IsDisconnected(); }));
        CHECK(ServerConnection::GetRuntimeDisconnectReason(runtime) == DisconnectReason::RpcRuntimeLimit);
        CHECK(probe->Finished.load() == deferred);
        REQUIRE(WaitForRpcTransportProbe([&] { return !ServerConnection::IsRuntimeStateActive(runtime); }));
        auto diagnostics {ServerConnection::GetRuntimeDiagnostics(runtime)};
        CHECK(diagnostics.PendingRemoteCalls == 0);
        CHECK(diagnostics.AbandonedRemoteCalls == 1);
        CHECK(diagnostics.RuntimeDisconnects == 1);
    }
    else {
        REQUIRE(WaitForRpcTransportProbe([&] { return probe->Warnings.load() != 0; }));
        CHECK_FALSE(client.IsDisconnected());
        CHECK(ServerConnection::GetRuntimeDiagnostics(runtime).PendingRemoteCalls == 1);
        CHECK(ServerConnection::GetRuntimeDisconnectReason(runtime) == DisconnectReason::None);
    }

    probe->Release.store(true);

    {
        scoped_lock locker {probe->Locker};
        probe->Retained.reset();
    }

    REQUIRE(WaitForRpcTransportProbe([&] { return probe->Finished.load(); }));
    REQUIRE(WaitForRpcTransportProbe([&] { return ServerConnection::GetRuntimeDiagnostics(runtime).PendingRemoteCalls == 0; }));
    client.Close();
    CHECK(WaitForServerConnectionCount(server, 0));
}

TEST_CASE("ServerRpcRuntimeWatchdogTransport", "[rpc-runtime-transport]")
{
    SECTION("A warning leaves the client connected")
    {
        CheckRpcRuntimeTransport(false, false, false);
    }

    SECTION("An independent watchdog disconnects while the only script worker is blocked")
    {
        CheckRpcRuntimeTransport(true, false, false);
    }

    SECTION("A deferred completion retains its deadline after the handler returns")
    {
        CheckRpcRuntimeTransport(true, true, false);
    }

    SECTION("Disabled limits do not create completion owners or disconnect a client")
    {
        CheckRpcRuntimeTransport(false, true, true);
    }
}

FO_END_NAMESPACE
