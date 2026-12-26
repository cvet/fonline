// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "ClientDataValidation.h"
#include "NetSockets.h"
#include "OnDemandResources.h"
#include "ResourceDelivery.h"
#include "ResourcePack.h"
#include "ResourceReceiver.h"
#include "Test_BakerHelpers.h"
#include "Test_ClientServerIntegrationHelpers.h"

FO_BEGIN_NAMESPACE

// The server half of a package with content that clients do not install
struct PublishedResources
{
    string Root {};
    vector<uint64_t> Digests {};
    map<string, uint32_t> Numbers {}; // How a client and the server count them, by path
    map<string, vector<uint8_t>> Contents {};
};

enum class DeliveryTransport : uint8_t
{
    Interthread,
    Tcp,
    Udp,
};

// Keeps everything it is given, as the transport of a peer that has stopped reading
class StuckConnection final : public NetworkServerConnection
{
public:
    explicit StuckConnection(ptr<ServerNetworkSettings> settings) :
        NetworkServerConnection(settings)
    {
    }

private:
    void DispatchImpl() override { }
    void DisconnectImpl() override { }
};

// A road between a client and a server that takes time, has a width and a queue in front of it, and drops packets
struct SlowLinkTraits
{
    timespan Delay {}; // One way
    uint64_t BytesPerSecond {};
    uint64_t QueueSize {}; // Bytes that wait for the narrow place, what comes on top of them is lost
    uint32_t LossPerMille {};
};

class SlowUdpLink final
{
public:
    SlowUdpLink(uint16_t client_port, uint16_t server_port, SlowLinkTraits traits) :
        _serverPort {server_port},
        _traits {traits}
    {
        REQUIRE(net_sockets::startup());
        REQUIRE(_clientSide.bind("127.0.0.1", client_port));
        REQUIRE(_serverSide.bind("127.0.0.1", 0));
        _thread = run_thread("SlowUdpLink", [this] { Run(); });
    }
    SlowUdpLink(const SlowUdpLink&) = delete;
    SlowUdpLink(SlowUdpLink&&) noexcept = delete;
    auto operator=(const SlowUdpLink&) = delete;
    auto operator=(SlowUdpLink&&) noexcept = delete;
    ~SlowUdpLink()
    {
        _stop = true;
        _thread.join();
    }

    [[nodiscard]] auto GetLostPackets() const noexcept -> uint32_t { return _lostPackets; }

private:
    struct Packet
    {
        nanotime Arrival {};
        vector<uint8_t> Data {};
    };

    struct Direction
    {
        std::deque<Packet> Packets {};
        nanotime FreeAt {}; // When the narrow place has let through everything that waits for it
    };

    void Run()
    {
        while (!_stop) {
            string host {};
            uint16_t port {};

            while (Receive(_clientSide, host, port)) {
                _clientHost = host;
                _clientPort = port;
                Accept(_toServer);
            }

            while (Receive(_serverSide, host, port)) {
                Accept(_toClient);
            }

            Deliver(_toServer, _serverSide, "127.0.0.1", _serverPort);
            Deliver(_toClient, _clientSide, _clientHost, _clientPort);
            std::this_thread::sleep_for(std::chrono::milliseconds {1});
        }
    }

    auto Receive(udp_socket& socket, string& host, uint16_t& port) -> bool
    {
        if (!socket.can_read()) {
            return false;
        }

        _buffer.resize(MAX_DATAGRAM_SIZE);
        int32_t received {socket.receive_from(_buffer, host, port)};
        _buffer.resize(numeric_cast<size_t>(std::max(received, 0)));

        // A closed port on the other side is reported by the next receive on Windows
        return received > 0;
    }

    void Accept(Direction& direction)
    {
        nanotime now {nanotime::now()};
        nanotime start {std::max(now, direction.FreeAt)};
        uint64_t waiting_bytes {numeric_cast<uint64_t>((start - now).to_ms<int64_t>()) * _traits.BytesPerSecond / 1000};
        _random = _random * 1664525u + 1013904223u;

        if (waiting_bytes > _traits.QueueSize || (_random >> 16) % 1000 < _traits.LossPerMille) {
            _lostPackets++;
            return;
        }

        direction.FreeAt = start + std::chrono::microseconds {_buffer.size() * 1000000 / _traits.BytesPerSecond};
        direction.Packets.emplace_back(Packet {.Arrival = direction.FreeAt + _traits.Delay, .Data = _buffer});
    }

    static void Deliver(Direction& direction, udp_socket& socket, const string& host, uint16_t port)
    {
        while (!direction.Packets.empty() && direction.Packets.front().Arrival <= nanotime::now()) {
            (void)socket.send_to(host, port, direction.Packets.front().Data);
            direction.Packets.pop_front();
        }
    }

    static constexpr size_t MAX_DATAGRAM_SIZE {65536};

    uint16_t _serverPort {};
    SlowLinkTraits _traits {};
    udp_socket _clientSide {};
    udp_socket _serverSide {};
    string _clientHost {};
    uint16_t _clientPort {};
    vector<uint8_t> _buffer {};
    Direction _toServer {};
    Direction _toClient {};
    uint32_t _random {1};
    std::atomic<uint32_t> _lostPackets {};
    std::atomic_bool _stop {};
    thread _thread {};
};

class WaitRecorder final
{
public:
    WaitRecorder() :
        _state {safe_alloc::make_shared<State>()}
    {
    }

    [[nodiscard]] auto GetResults() -> vector<ResourceWaitResult>
    {
        scoped_lock locker {_state->Locker};

        return _state->Results;
    }

    [[nodiscard]] auto MakeCallback() -> ResourceDelivery::WaitCallback
    {
        return [state = _state](ResourceWaitResult result) mutable FO_DEFERRED {
            scoped_lock locker {state->Locker};

            state->Results.emplace_back(result);
        };
    }

private:
    struct State
    {
        mutex Locker {};
        vector<ResourceWaitResult> Results {};
    };

    shared_ptr<State> _state;
};

static constexpr ident_t TEST_PLAYER {101};
static constexpr string_view SMALL_PATH {"Art/Small.fofrm"};
static constexpr string_view SHARED_PATH {"Art/Shared.fofrm"};
static constexpr string_view LARGE_PATH {"Art/Large.fofrm"};
static constexpr string_view HUGE_PATH {"Art/Huge.fofrm"};
static constexpr string_view CRATE_PATH {"Art/Crate.png"};
static constexpr isize32 CRATE_SIZE {24, 16};

static auto MakeContent(size_t size, uint32_t seed) -> vector<uint8_t>
{
    vector<uint8_t> content {vector<uint8_t>(size)};
    uint32_t state {seed * 2654435761u + 1};

    for (uint8_t& value : content) {
        state = state * 1664525u + 1013904223u;
        value = static_cast<uint8_t>(state >> 24);
    }

    return content;
}

// "Town" names a small file that needs the shared one, "Road" the shared and the large one, "Desert" the huge one and
// "Depot" the only one that is a real picture. The map of the integration tests needs the shared file
static auto PublishResources(string_view name) -> PublishedResources
{
    PublishedResources published {};
    published.Root = TestClientServerIntegration::MakeTempClientUpdaterBakeDir(strex("delivery_{}", name).str());
    published.Contents.emplace(SMALL_PATH, MakeContent(1000, 1));
    published.Contents.emplace(SHARED_PATH, MakeContent(3000, 2));
    published.Contents.emplace(LARGE_PATH, MakeContent(150000, 3));
    published.Contents.emplace(HUGE_PATH, MakeContent(700000, 4));
    published.Contents.emplace(CRATE_PATH, BakerTests::MakeMinimalBakedSprite(numeric_cast<uint16_t>(CRATE_SIZE.width), numeric_cast<uint16_t>(CRATE_SIZE.height)));

    string client_dir {strex(published.Root).combine_path("Client").str()};
    string on_demand_dir {strex(published.Root).combine_path(ON_DEMAND_PACKS_SUBDIR).str()};
    REQUIRE(fs::create_directories(client_dir));
    REQUIRE(fs::create_directories(on_demand_dir));

    {
        ResourcePackWriter writer {strex(client_dir).combine_path("TestMetadata.fores").str()};
        writer.AddFile("Metadata.fometa-client", BakerTests::MakeMetadataBlob({}));
        writer.Finish();
    }

    OnDemandResourceIndex index {};
    map<string, uint32_t> positions {};

    {
        ResourcePackWriter writer {strex(on_demand_dir).combine_path("Art.fores").str()};

        for (const auto& [path, content] : published.Contents) {
            writer.AddFile(path, content);
            positions.emplace(path, numeric_cast<uint32_t>(index.Resources.size()));
            index.Resources.emplace_back(OnDemandResource {.Pack = "Art", .Path = path, .Size = numeric_cast<uint64_t>(content.size()), .ContentHash = HashResourceBytes(RESOURCE_PACK_HASH_SEED, content)});
        }

        writer.Finish();
    }

    index.Resources[positions.at(string {SMALL_PATH})].Dependencies = {positions.at(string {SHARED_PATH})};
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "Depot", .Resources = {positions.at(string {CRATE_PATH})}});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "Desert", .Resources = {positions.at(string {HUGE_PATH})}});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "Road", .Resources = {positions.at(string {LARGE_PATH}), positions.at(string {SHARED_PATH})}});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "Town", .Resources = {positions.at(string {SMALL_PATH})}});
    index.Owners.emplace_back(OnDemandResourceOwner {.Type = string {ON_DEMAND_MAP_OWNER}, .Id = "UnitTestSharedMap", .Resources = {positions.at(string {SHARED_PATH})}});

    published.Digests = MakeOnDemandResourceDigests(index);

    for (const OnDemandResource& resource : index.Resources) {
        uint64_t digest {MakeOnDemandResourceDigest(resource.Path, resource.Size, resource.ContentHash)};
        published.Numbers.emplace(resource.Path, numeric_cast<uint32_t>(std::distance(published.Digests.begin(), std::ranges::lower_bound(published.Digests, digest))));
    }

    vector<uint8_t> index_data {EncodeOnDemandResourceIndex(index)};
    REQUIRE(fs::write_file(strex(on_demand_dir).combine_path(ON_DEMAND_INDEX_FILE_NAME).str(), index_data));

    return published;
}

static auto GetOnDemandDir(const PublishedResources& published) -> string
{
    return strex(published.Root).combine_path(ON_DEMAND_PACKS_SUBDIR).str();
}

static auto MakeDeliverySettings() -> GlobalSettings
{
    GlobalSettings settings {GlobalSettings(false)};
    settings.SetupDefaultSettings();
    settings.ApplyAutoSettings({});
    BakerTests::ApplySelfContainedServerSettings(settings);
    return settings;
}

static auto MakeStuckConnection(GlobalSettings& settings) -> shared_ptr<ServerConnection>
{
    return safe_alloc::make_shared<ServerConnection>(&settings, safe_alloc::make_shared<StuckConnection>(&settings), BakerTests::MakeTestChannelIdentity());
}

static auto MakeBitmap(const PublishedResources& published, const vector<string_view>& held_paths) -> vector<uint8_t>
{
    vector<uint8_t> bitmap {vector<uint8_t>((published.Digests.size() + 7) / 8)};

    for (string_view path : held_paths) {
        uint32_t number {published.Numbers.at(string {path})};
        bitmap[number / 8] = static_cast<uint8_t>(bitmap[number / 8] | (1u << (number % 8)));
    }

    return bitmap;
}

template<typename Predicate>
static auto WaitUntil(Predicate&& predicate, std::chrono::milliseconds timeout = std::chrono::milliseconds {30000}) -> bool
{
    auto deadline {std::chrono::steady_clock::now() + timeout};

    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) {
            return true;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    return predicate();
}

TEST_CASE("ResourceDeliverySendsNothingBeforeTheClientTellsWhatItHolds")
{
    PublishedResources published {PublishResources("held")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    GlobalSettings settings {MakeDeliverySettings()};
    shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
    ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
    WaitRecorder recorder {};
    uint64_t fingerprint {MakeOnDemandResourcesFingerprint(published.Digests)};

    CHECK(delivery.GetDiagnostics().Resources == 5);
    CHECK_FALSE(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Town"}).has_value());
    // Most owners need nothing but the installation, and nobody has to report anything for those
    CHECK(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Installed"}) == optional<uint64_t> {0});

    delivery.Require(TEST_PLAYER, connection, "Map", {"Installed"}, recorder.MakeCallback());
    CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received});

    delivery.Require(TEST_PLAYER, connection, "Map", {"Town"}, recorder.MakeCallback());
    std::this_thread::sleep_for(std::chrono::milliseconds {50});
    CHECK(recorder.GetResults().size() == 1);
    CHECK(delivery.GetDiagnostics().SentBytes == 0);

    SECTION("WhatItLacksIsSentWithEverythingThatNeeds")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {}));
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        CHECK(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Town"}) >= optional<uint64_t> {4000});

        delivery.ProcessResourceState(TEST_PLAYER, connection, published.Numbers.at(string {SMALL_PATH}), OnDemandResourceState::Held);
        CHECK(recorder.GetResults().size() == 1);
        delivery.ProcessResourceState(TEST_PLAYER, connection, published.Numbers.at(string {SHARED_PATH}), OnDemandResourceState::Held);
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Received});
        CHECK(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Town"}) == optional<uint64_t> {0});
    }

    SECTION("WhatItHoldsIsNotSent")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SMALL_PATH, SHARED_PATH}));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Received});
        CHECK(delivery.GetDiagnostics().SentBytes == 0);
    }

    SECTION("AnotherBuildIsSentNothing")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint + 1, MakeBitmap(published, {}));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Failed});
        CHECK_NOTHROW(delivery.ProcessResourceState(TEST_PLAYER, connection, 0, OnDemandResourceState::Held));

        delivery.Require(TEST_PLAYER, connection, "Map", {"Road"}, recorder.MakeCallback());
        CHECK(recorder.GetResults().back() == ResourceWaitResult::Failed);
        CHECK(delivery.GetDiagnostics().SentBytes == 0);
    }

    SECTION("PlayerThatLeavesEndsItsWaits")
    {
        delivery.RemovePlayer(TEST_PLAYER);
        delivery.RemovePlayer(TEST_PLAYER);
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::PlayerLeft});
        CHECK(delivery.GetDiagnostics().Players == 0);
    }

    SECTION("PlayerThatReturnsKeepsItsWaits")
    {
        shared_ptr<ServerConnection> new_connection {MakeStuckConnection(settings)};
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {}));
        delivery.ProcessHeldResources(TEST_PLAYER, new_connection, fingerprint, MakeBitmap(published, {SMALL_PATH, SHARED_PATH}));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Received});
        CHECK_THROWS_AS(delivery.ProcessResourceState(TEST_PLAYER, connection, 0, OnDemandResourceState::Held), ClientDataValidationException);
    }

    SECTION("RefusedResourceIsNotSentForever")
    {
        uint32_t small_number {published.Numbers.at(string {SMALL_PATH})};
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SHARED_PATH}));

        for (uint64_t sent_times {1}; sent_times <= 3; sent_times++) {
            REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == sent_times; }));
            CHECK(recorder.GetResults().size() == 1);
            delivery.ProcessResourceState(TEST_PLAYER, connection, small_number, OnDemandResourceState::Unusable);
        }

        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Failed});
    }

    SECTION("WaitThatIsGivenUpIsNotSentToItsEnd")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SMALL_PATH, SHARED_PATH}));
        delivery.ProcessResourceState(TEST_PLAYER, connection, published.Numbers.at(string {SHARED_PATH}), OnDemandResourceState::Unusable);
        delivery.Require(TEST_PLAYER, connection, "Map", {"Road"}, recorder.MakeCallback());
        uint64_t confirmed_bytes {0};

        for (uint64_t sent_times {1}; sent_times <= 3; sent_times++) {
            REQUIRE(WaitUntil([&] {
                ResourceDelivery::Diagnostics diagnostics {delivery.GetDiagnostics()};

                if (diagnostics.SentResources == sent_times) {
                    return true;
                }

                // Portions of the large one go in between and fill the window until they are confirmed
                if (diagnostics.SentBytes != confirmed_bytes) {
                    confirmed_bytes = diagnostics.SentBytes;
                    delivery.ProcessBytesReceived(TEST_PLAYER, connection, confirmed_bytes);
                }

                return false;
            }));
            CHECK(delivery.GetDiagnostics().QueuedResources == 1);
            delivery.ProcessResourceState(TEST_PLAYER, connection, published.Numbers.at(string {SHARED_PATH}), OnDemandResourceState::Unusable);
        }

        CHECK(recorder.GetResults().back() == ResourceWaitResult::Failed);
        CHECK(delivery.GetDiagnostics().QueuedResources == 0);
    }

    SECTION("PlayerThatHasGoneWaitsForNothing")
    {
        delivery.RemovePlayer(TEST_PLAYER);
        connection->HardDisconnect(DisconnectReason::ClientClosed);
        delivery.Require(TEST_PLAYER, connection, "Map", {"Town"}, recorder.MakeCallback());
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().Players == 0; }));
        REQUIRE(WaitUntil([&] { return recorder.GetResults().size() == 3; }));
        CHECK(recorder.GetResults().back() == ResourceWaitResult::PlayerLeft);
    }

    SECTION("PlayerThatReturnsBeforeItsListKeepsItsWaits")
    {
        constexpr ident_t other_player {102};
        shared_ptr<ServerConnection> new_connection {MakeStuckConnection(settings)};
        shared_ptr<ServerConnection> other_connection {MakeStuckConnection(settings)};
        delivery.ReplaceConnection(TEST_PLAYER, new_connection);
        delivery.ReplaceConnection(other_player, other_connection);
        connection->HardDisconnect(DisconnectReason::ReplacedByReconnect);
        delivery.ShowPlace(other_player, other_connection, "Map", "Town");
        std::this_thread::sleep_for(std::chrono::milliseconds {50});
        CHECK(recorder.GetResults().size() == 1);
        CHECK(delivery.GetDiagnostics().Players == 2);
        delivery.ProcessHeldResources(TEST_PLAYER, new_connection, fingerprint, MakeBitmap(published, {SMALL_PATH, SHARED_PATH}));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received, ResourceWaitResult::Received});
    }

    SECTION("AwaitedResourceThatLeftTheMemoryIsSentAgain")
    {
        uint32_t small_number {published.Numbers.at(string {SMALL_PATH})};
        uint32_t shared_number {published.Numbers.at(string {SHARED_PATH})};
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SHARED_PATH}));
        delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Dropped);
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        delivery.ProcessResourceState(TEST_PLAYER, connection, small_number, OnDemandResourceState::Held);
        CHECK(recorder.GetResults().size() == 1);

        SECTION("WaitEndsWithEverythingInPlace")
        {
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Held);
            CHECK(recorder.GetResults().back() == ResourceWaitResult::Received);
        }

        SECTION("PlaceThatDoesNotFitIsNotSentForever")
        {
            delivery.ProcessResourceState(TEST_PLAYER, connection, small_number, OnDemandResourceState::Dropped);
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Held);
            CHECK(recorder.GetResults().size() == 1);
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Dropped);
            CHECK(recorder.GetResults().back() == ResourceWaitResult::Failed);
            CHECK(delivery.GetDiagnostics().Waits == 0);
        }

        CHECK(recorder.GetResults().size() == 2);
    }
}

TEST_CASE("ResourceDeliveryRefusesNumbersNoHonestClientSends")
{
    PublishedResources published {PublishResources("forged")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    GlobalSettings settings {MakeDeliverySettings()};
    shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
    ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
    WaitRecorder recorder {};
    uint64_t fingerprint {MakeOnDemandResourcesFingerprint(published.Digests)};
    vector<uint8_t> bitmap {MakeBitmap(published, {})};

    CHECK_THROWS_AS(delivery.ProcessResourceState(TEST_PLAYER, connection, 0, OnDemandResourceState::Held), ClientDataValidationException);
    CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, 0), ClientDataValidationException);

    SECTION("ListOfAnotherLength")
    {
        delivery.Require(TEST_PLAYER, connection, "Map", {"Town"}, recorder.MakeCallback());
        bitmap.emplace_back(uint8_t {0});
        CHECK_THROWS_AS(delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap), ClientDataValidationException);

        // The list was not taken, so nothing is known of the resources yet and nobody has received them
        delivery.Require(TEST_PLAYER, connection, "Map", {"Road"}, recorder.MakeCallback());
        CHECK(recorder.GetResults().empty());
        CHECK_FALSE(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Town"}).has_value());
        CHECK(delivery.GetDiagnostics().Waits == 2);
    }

    SECTION("ViewerWithoutAnId")
    {
        CHECK_NOTHROW(delivery.ShowPlace(ident_t {}, connection, "Map", "Town"));
        CHECK_NOTHROW(delivery.ShowResource(ident_t {}, connection, SMALL_PATH));
        CHECK(delivery.GetDiagnostics().Players == 0);
    }

    SECTION("SecondList")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        CHECK_THROWS_AS(delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap), ClientDataValidationException);
    }

    SECTION("UnknownResource")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        CHECK_THROWS_AS(delivery.ProcessResourceState(TEST_PLAYER, connection, 5, OnDemandResourceState::Held), ClientDataValidationException);
    }

    SECTION("BytesThatWereNotSentOrAreTakenBack")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, 1), ClientDataValidationException);

        delivery.Require(TEST_PLAYER, connection, "Map", {"Town"}, recorder.MakeCallback());
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        uint64_t sent_bytes {delivery.GetDiagnostics().SentBytes};
        CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, 1), ClientDataValidationException);
        CHECK_NOTHROW(delivery.ProcessBytesReceived(TEST_PLAYER, connection, sent_bytes));
        CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, sent_bytes), ClientDataValidationException);
        CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, sent_bytes - 1), ClientDataValidationException);
        CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, sent_bytes + 1), ClientDataValidationException);
    }
}

TEST_CASE("ResourceDeliverySendsWhatPlayersSee")
{
    PublishedResources published {PublishResources("shown")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    GlobalSettings settings {MakeDeliverySettings()};
    shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
    ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
    uint64_t fingerprint {MakeOnDemandResourcesFingerprint(published.Digests)};
    vector<uint8_t> bitmap {MakeBitmap(published, {})};
    auto stays_at {[&](uint64_t sent_resources) {
        std::this_thread::sleep_for(std::chrono::milliseconds {50});
        return delivery.GetDiagnostics().SentResources == sent_resources;
    }};

    SECTION("PlaceIsSentWithoutARequest")
    {
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "Town");
        CHECK(stays_at(0));
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        CHECK(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        CHECK(delivery.GetDiagnostics().Waits == 0);
    }

    SECTION("ResourceComesWithEverythingItNeedsAndOnce")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        delivery.ShowResource(TEST_PLAYER, connection, SMALL_PATH);
        CHECK(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        delivery.ShowResource(TEST_PLAYER, connection, SMALL_PATH);
        delivery.ShowResource(TEST_PLAYER, connection, SHARED_PATH);
        CHECK(stays_at(2));
    }

    SECTION("InstalledResourceIsNotOfInterest")
    {
        delivery.ShowResource(TEST_PLAYER, connection, "Art/Installed.fofrm");
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "Installed");
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "");
        CHECK(delivery.GetDiagnostics().Players == 0);
    }

    SECTION("PlaceLeftBehindIsNotSentAnyMore")
    {
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "Desert");
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != 0; }));
        CHECK(delivery.GetDiagnostics().QueuedResources == 1);
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "");
        CHECK(delivery.GetDiagnostics().QueuedResources == 0);
    }

    SECTION("LaterPreloadReplacesTheEarlierOne")
    {
        delivery.Preload(TEST_PLAYER, connection, "Map", {"Installed"});
        CHECK(delivery.GetDiagnostics().Players == 0);
        delivery.Preload(TEST_PLAYER, connection, "Map", {"Desert"});
        CHECK(delivery.GetDiagnostics().QueuedResources == 1);
        delivery.Preload(TEST_PLAYER, connection, "Map", {"Installed"});
        CHECK(delivery.GetDiagnostics().QueuedResources == 0);
    }

    SECTION("WhatIsSeenGoesBeforeWhatMayBeSeen")
    {
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        delivery.Preload(TEST_PLAYER, connection, "Map", {"Desert"});
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != 0; }));
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "Town");
        delivery.ProcessBytesReceived(TEST_PLAYER, connection, delivery.GetDiagnostics().SentBytes);
        CHECK(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
        CHECK(delivery.GetMissingSize(TEST_PLAYER, connection, "Map", {"Desert"}) > optional<uint64_t> {600000});
    }

    SECTION("LostResourceIsSentAgainWhileItIsSeen")
    {
        uint32_t shared_number {published.Numbers.at(string {SHARED_PATH})};
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SHARED_PATH}));
        delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Unusable);
        CHECK(stays_at(0));
        delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Held);
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "UnitTestSharedMap");

        for (uint64_t sent_times {1}; sent_times <= 2; sent_times++) {
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Unusable);
            REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == sent_times; }));
        }

        delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Unusable);
        CHECK(stays_at(2));
    }

    SECTION("ResourceThatLeftTheMemoryIsSentWithItsNextUse")
    {
        uint32_t shared_number {published.Numbers.at(string {SHARED_PATH})};
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, MakeBitmap(published, {SHARED_PATH}));

        auto receive {[&](uint64_t sent_resources) {
            REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == sent_resources; }));
            delivery.ProcessBytesReceived(TEST_PLAYER, connection, delivery.GetDiagnostics().SentBytes);
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Held);
        }};

        // However often a small memory loses it, the resource is still good for the client
        for (uint64_t stay {1}; stay <= 3; stay++) {
            delivery.ShowPlace(TEST_PLAYER, connection, "Map", "UnitTestSharedMap");

            // The report may have been on its way when the place came in sight, but a second one means there is no room
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Dropped);
            receive(stay * 2 - 1);
            delivery.ProcessResourceState(TEST_PLAYER, connection, shared_number, OnDemandResourceState::Dropped);
            CHECK(stays_at(stay * 2 - 1));

            delivery.ShowPlace(TEST_PLAYER, connection, "Map", "UnitTestSharedMap");
            receive(stay * 2);
        }
    }

    SECTION("PlayerThatHasGoneIsForgotten")
    {
        connection->HardDisconnect(DisconnectReason::ClientClosed);
        delivery.ShowPlace(TEST_PLAYER, connection, "Map", "Town");
        CHECK(WaitUntil([&] { return delivery.GetDiagnostics().Players == 0; }));
    }
}

TEST_CASE("ResourceDeliveryKeepsTheConnectionFree")
{
    PublishedResources published {PublishResources("flow")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    GlobalSettings settings {MakeDeliverySettings()};
    uint64_t fingerprint {MakeOnDemandResourcesFingerprint(published.Digests)};
    vector<uint8_t> bitmap {MakeBitmap(published, {})};
    WaitRecorder recorder {};

    // Claims that everything sent has arrived
    auto confirm_everything {[&](ResourceDelivery& delivery, const shared_ptr<ServerConnection>& connection, std::chrono::milliseconds duration) {
        auto deadline {std::chrono::steady_clock::now() + duration};
        uint64_t confirmed_bytes {0};

        while (std::chrono::steady_clock::now() < deadline) {
            if (uint64_t sent_bytes {delivery.GetDiagnostics().SentBytes}; sent_bytes != confirmed_bytes) {
                delivery.ProcessBytesReceived(TEST_PLAYER, connection, sent_bytes);
                confirmed_bytes = sent_bytes;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds {2});
        }
    }};

    SECTION("NoMoreIsOnTheWayThanTheWindowAllows")
    {
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != 0; }));
        std::this_thread::sleep_for(std::chrono::milliseconds {100});
        CHECK(delivery.GetDiagnostics().SentBytes <= ResourceDelivery::INITIAL_WINDOW_SIZE);
    }

    SECTION("ClaimsOfTheClientDoNotFillTheMemoryOfTheServer")
    {
        BakerTests::OverrideSetting(settings.ServerNetwork.ResourceDeliveryRate, 0);
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        confirm_everything(delivery, connection, std::chrono::milliseconds {1000});
        CHECK(delivery.GetDiagnostics().SentBytes > ResourceDelivery::MAX_UNSENT_OUTPUT_SIZE / 2);
        CHECK(delivery.GetDiagnostics().SentBytes <= ResourceDelivery::MAX_UNSENT_OUTPUT_SIZE);
        CHECK(connection->GetUnsentOutputSize() <= ResourceDelivery::MAX_UNSENT_OUTPUT_SIZE + 1024);
    }

    SECTION("AllPlayersTogetherKeepTheRate")
    {
        // At the lower one a portion takes more than a second to pay off
        int32_t rate {GENERATE(100000, 30000)};
        BakerTests::OverrideSetting(settings.ServerNetwork.ResourceDeliveryRate, rate);
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        auto start_time {std::chrono::steady_clock::now()};
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        confirm_everything(delivery, connection, std::chrono::milliseconds {1900});
        uint64_t sent_bytes {delivery.GetDiagnostics().SentBytes};
        auto passed_ms {std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time).count()};
        // One portion may be sent on credit
        CHECK(sent_bytes <= ResourceDelivery::MAX_PORTION_SIZE * 2 + numeric_cast<uint64_t>(passed_ms) * numeric_cast<uint64_t>(rate) / 1000);
        CHECK(sent_bytes >= ResourceDelivery::MAX_PORTION_SIZE);
    }

    SECTION("LargePortionSomebodyWaitsForGoesBeforeSmallOnes")
    {
        constexpr ident_t other_player {102};
        BakerTests::OverrideSetting(settings.ServerNetwork.ResourceDeliveryRate, 40000);
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        shared_ptr<ServerConnection> other_connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());
        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        uint64_t confirmed_bytes {0};

        // Until the common budget is spent and takes a while to gather again
        while (WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != confirmed_bytes; }, std::chrono::milliseconds {50})) {
            confirmed_bytes = delivery.GetDiagnostics().SentBytes;
            delivery.ProcessBytesReceived(TEST_PLAYER, connection, confirmed_bytes);
        }

        delivery.Preload(other_player, other_connection, "Map", {"Town"});
        delivery.ProcessHeldResources(other_player, other_connection, fingerprint, bitmap);
        REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != confirmed_bytes; }));
        CHECK(delivery.GetDiagnostics().SentBytes - confirmed_bytes >= ResourceDelivery::INITIAL_WINDOW_SIZE);
        CHECK(delivery.GetDiagnostics().SentResources == 0);
    }

    SECTION("ResourceThatCannotBeReadHoldsUpNothingElse")
    {
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        string pack_path {strex(GetOnDemandDir(published)).combine_path("Art.fores").str()};
        optional<string> pack {fs::read_file(pack_path)};
        REQUIRE(pack.has_value());

        // In place, since the delivery keeps the file open
        auto rewrite_pack {[&](string_view content) {
            fs::disk_write_file file {pack_path};
            return static_cast<bool>(file) && file.write({reinterpret_cast<const uint8_t*>(content.data()), content.size()});
        }};
        REQUIRE(rewrite_pack("gone"));

        delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());
        REQUIRE(WaitUntil([&] { return !recorder.GetResults().empty(); }));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Failed});
        CHECK(delivery.GetDiagnostics().SentBytes == 0);

        REQUIRE(rewrite_pack(*pack));
        delivery.Require(TEST_PLAYER, connection, "Map", {"Town"}, recorder.MakeCallback());
        CHECK(WaitUntil([&] { return delivery.GetDiagnostics().SentResources == 2; }));
    }

    SECTION("WaitWithoutProgressEndsAsStalled")
    {
        BakerTests::OverrideSetting(settings.ServerNetwork.ResourceDeliveryStallTime, 100);
        shared_ptr<ServerConnection> connection {MakeStuckConnection(settings)};
        ResourceDelivery delivery {&settings, GetOnDemandDir(published)};
        delivery.Require(TEST_PLAYER, connection, "Map", {"Desert"}, recorder.MakeCallback());

        SECTION("ClientThatReportsNothing") { }
        SECTION("ClientThatReceivesNothing") { delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap); }
        SECTION("ClientThatRepeatsItself")
        {
            delivery.ProcessHeldResources(TEST_PLAYER, connection, fingerprint, bitmap);
            REQUIRE(WaitUntil([&] { return delivery.GetDiagnostics().SentBytes != 0; }));

            for (int32_t i {0}; i < 20 && recorder.GetResults().empty(); i++) {
                CHECK_THROWS_AS(delivery.ProcessBytesReceived(TEST_PLAYER, connection, 0), ClientDataValidationException);
                std::this_thread::sleep_for(std::chrono::milliseconds {20});
            }
        }

        REQUIRE(WaitUntil([&] { return !recorder.GetResults().empty(); }));
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Stalled});
        CHECK(delivery.GetDiagnostics().Waits == 0);
    }
}

TEST_CASE("ClientsReceiveResourcesTheyDidNotInstall", "[network][player]")
{
    using namespace TestClientServerIntegration;

#if FO_HAVE_ASIO
    DeliveryTransport transport {GENERATE(DeliveryTransport::Interthread, DeliveryTransport::Tcp, DeliveryTransport::Udp)};
#else
    DeliveryTransport transport {GENERATE(DeliveryTransport::Interthread, DeliveryTransport::Udp)};
#endif
    CAPTURE(static_cast<int32_t>(transport));

    PublishedResources published {PublishResources("session")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {MakeServerTestSettings(port)};
    GlobalSettings client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published.Root);
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published.Root).combine_path("NoBinaries").str());
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");

    if (transport != DeliveryTransport::Interthread) {
        BakerTests::OverrideSetting(server_settings.Network.DisableInterthreadCommunication, true);
        BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
        BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, transport == DeliveryTransport::Udp);
        BakerTests::OverrideSetting(server_settings.Network.WebSocketPort, 0);
        BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
        BakerTests::OverrideSetting(client_settings.ClientNetwork.ProxyType, 0);
        BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, transport == DeliveryTransport::Udp);
    }

    FileSystem client_resources {MakeClientTestResources()};
    {
        auto digests_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("DeliveryDigests")};
        digests_source->AddFile(ON_DEMAND_DIGESTS_FILE_NAME, EncodeOnDemandResourceDigests(published.Digests));
        client_resources.AddCustomSource(std::move(digests_source));
    }

    refcount_ptr<ServerEngine> server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    refcount_ptr<ClientEngine> client {safe_alloc::make_refcounted<ClientEngine>(&client_settings, std::move(client_resources), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { client->Shutdown(); });
        safe_call([&] { server->Shutdown(); });
    })};
    client->SetupResourceDelivery({});

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->GetResourceDelivery());

    WaitRecorder recorder {};
    string wanted_map {"Road"};
    string preloaded_map {};
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                ptr<Player> logged {server->LoginPlayerToTempSession(player)};
                auto delivery {server->GetResourceDelivery()};

                if (!preloaded_map.empty()) {
                    delivery->Preload(logged->GetId(), logged->HoldConnection(), ON_DEMAND_MAP_OWNER, {preloaded_map});
                }

                delivery->Require(logged->GetId(), logged->HoldConnection(), ON_DEMAND_MAP_OWNER, {wanted_map}, recorder.MakeCallback());
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    auto log_in {[&] {
        client->Connect();
        REQUIRE(WaitForConnected(client, server));
        client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);
    }};

    auto pump_until {[&](auto&& predicate) {
        return WaitUntil(
            [&] {
                client->MainLoop();
                return predicate();
            },
            std::chrono::milliseconds {20000});
    }};

    auto has_content {[&](string_view path) {
        File file {client->Resources.ReadFile(path)};

        if (!file) {
            return false;
        }

        const_span<uint8_t> data {file.GetDataSpan()};
        return vector<uint8_t> {data.begin(), data.end()} == published.Contents.at(string {path});
    }};

    CHECK_FALSE(client->Resources.IsFileExists(LARGE_PATH));

    log_in();
    REQUIRE(pump_until([&] { return !recorder.GetResults().empty(); }));
    CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received});
    CHECK(has_content(LARGE_PATH));
    CHECK(has_content(SHARED_PATH));
    CHECK_FALSE(client->Resources.IsFileExists(SMALL_PATH));
    CHECK_FALSE(client->Resources.IsFileExists(HUGE_PATH));

    uint64_t sent_bytes {server->GetResourceDelivery()->GetDiagnostics().SentBytes};
    CHECK(sent_bytes >= 153000);

    client->Disconnect();
    REQUIRE(WaitForDisconnected(client, server));
    CHECK(server->GetResourceDelivery()->GetDiagnostics().Players == 0);

    SECTION("ReceivedResourcesAreNotSentAgain")
    {
        log_in();
        REQUIRE(pump_until([&] { return recorder.GetResults().size() == 2; }));
        CHECK(recorder.GetResults().back() == ResourceWaitResult::Received);
        CHECK(server->GetResourceDelivery()->GetDiagnostics().SentBytes == sent_bytes);
    }

    SECTION("PreloadedResourcesFollowTheAwaitedOnes")
    {
        wanted_map = "Town";
        preloaded_map = "Desert";
        log_in();
        REQUIRE(pump_until([&] { return recorder.GetResults().size() == 2; }));
        CHECK(recorder.GetResults().back() == ResourceWaitResult::Received);
        CHECK(has_content(SMALL_PATH));
        REQUIRE(pump_until([&] { return client->Resources.IsFileExists(HUGE_PATH); }));
        CHECK(has_content(HUGE_PATH));
    }

    SECTION("DisconnectedPlayerEndsItsWait")
    {
        wanted_map = "Desert";
        log_in();
        REQUIRE(pump_until([&] { return server->GetResourceDelivery()->GetDiagnostics().Waits == 1; }));
        client->Disconnect();
        REQUIRE(WaitForDisconnected(client, server));
        REQUIRE(WaitUntil([&] { return recorder.GetResults().size() == 2; }));
        CHECK(recorder.GetResults().back() == ResourceWaitResult::PlayerLeft);
    }
}

TEST_CASE("ResourcesArriveOverASlowLinkThatLosesPackets", "[network][player]")
{
    using namespace TestClientServerIntegration;

    SlowLinkTraits traits {GENERATE( //
        SlowLinkTraits {.Delay = timespan {std::chrono::milliseconds {5}}, .BytesPerSecond = 10000000, .QueueSize = 262144, .LossPerMille = 0}, //
        SlowLinkTraits {.Delay = timespan {std::chrono::milliseconds {50}}, .BytesPerSecond = 2000000, .QueueSize = 131072, .LossPerMille = 10}, //
        SlowLinkTraits {.Delay = timespan {std::chrono::milliseconds {100}}, .BytesPerSecond = 500000, .QueueSize = 65536, .LossPerMille = 30})};
    bool awaited {GENERATE(true, false)};

    PublishedResources published {PublishResources("slow_link")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    uint16_t link_port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {MakeServerTestSettings(port)};
    GlobalSettings client_settings {MakeClientTestSettings(link_port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published.Root);
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published.Root).combine_path("NoBinaries").str());
    BakerTests::OverrideSetting(server_settings.Network.DisableInterthreadCommunication, true);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.DisableNetworking, false);
    BakerTests::OverrideSetting(server_settings.ServerNetwork.EnableUdp, true);
    BakerTests::OverrideSetting(server_settings.Network.WebSocketPort, 0);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ServerHost, string {"127.0.0.1"});
    BakerTests::OverrideSetting(client_settings.ClientNetwork.ProxyType, 0);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.UseUdp, true);
    BakerTests::OverrideSetting(client_settings.ClientNetwork.PingPeriod, 50);
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");

    FileSystem client_resources {MakeClientTestResources()};
    {
        auto digests_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("DeliveryDigests")};
        digests_source->AddFile(ON_DEMAND_DIGESTS_FILE_NAME, EncodeOnDemandResourceDigests(published.Digests));
        client_resources.AddCustomSource(std::move(digests_source));
    }

    SlowUdpLink link {link_port, port, traits};
    refcount_ptr<ServerEngine> server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    refcount_ptr<ClientEngine> client {safe_alloc::make_refcounted<ClientEngine>(&client_settings, std::move(client_resources), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { client->Shutdown(); });
        safe_call([&] { server->Shutdown(); });
    })};
    client->SetupResourceDelivery({});

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->GetResourceDelivery());

    WaitRecorder recorder {};
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                ptr<Player> logged {server->LoginPlayerToTempSession(player)};
                auto delivery {server->GetResourceDelivery()};

                if (awaited) {
                    delivery->Require(logged->GetId(), logged->HoldConnection(), ON_DEMAND_MAP_OWNER, {"Desert"}, recorder.MakeCallback());
                }
                else {
                    delivery->Preload(logged->GetId(), logged->HoldConnection(), ON_DEMAND_MAP_OWNER, {"Desert"});
                }
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    client->Connect();
    REQUIRE(WaitForConnected(client, server));

    // The link is measured before anything large goes over it
    int32_t idle_ping {};
    REQUIRE(WaitUntil(
        [&] {
            client->MainLoop();
            idle_ping = client->GetConnection()->GetPing();
            return idle_ping != 0;
        },
        std::chrono::milliseconds {20000}));

    client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);
    nanotime start {nanotime::now()};
    vector<int32_t> pings {};

    bool received {WaitUntil(
        [&] {
            client->MainLoop();
            int32_t ping {client->GetConnection()->GetPing()};

            if (pings.empty() || pings.back() != ping) {
                pings.emplace_back(ping);
            }

            return awaited ? !recorder.GetResults().empty() : client->Resources.IsFileExists(HUGE_PATH);
        },
        std::chrono::milliseconds {120000})};

    int32_t transfer_ms {(nanotime::now() - start).to_ms<int32_t>()};
    std::ranges::sort(pings);
    int32_t median_ping {pings[pings.size() / 2]};
    int32_t worst_ping {pings.back()};
    CAPTURE(awaited, traits.Delay.to_ms<int32_t>(), traits.BytesPerSecond, traits.LossPerMille, idle_ping, transfer_ms, median_ping, worst_ping, link.GetLostPackets());

    REQUIRE(received);

    if (awaited) {
        CHECK(recorder.GetResults() == vector<ResourceWaitResult> {ResourceWaitResult::Received});
    }

    File file {client->Resources.ReadFile(HUGE_PATH)};
    REQUIRE(file);
    const_span<uint8_t> data {file.GetDataSpan()};
    CHECK(vector<uint8_t> {data.begin(), data.end()} == published.Contents.at(string {HUGE_PATH}));

    // What a player waits for may slow the game down only as far as the connection stays safe, and what goes in the
    // background has to stay unnoticed by the movement
    int32_t allowed_lateness {awaited ? server_settings.ServerNetwork.ClientPingTime / 4 : server_settings.Network.MoveLateCatchUpMinMs};
    CHECK(median_ping <= idle_ping + allowed_lateness);
}

TEST_CASE("ClientsDrawStubsUntilPicturesArrive", "[network][player]")
{
    using namespace TestClientServerIntegration;

    PublishedResources published {PublishResources("stubs")};
    auto cleanup {scope_exit([&]() noexcept { (void)fs::remove_dir_tree(published.Root); })};
    uint16_t port {IntegrationTestPort.fetch_add(1)};
    GlobalSettings server_settings {MakeServerTestSettings(port)};
    GlobalSettings client_settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(server_settings.Common.Packaged, true);
    BakerTests::OverrideSetting(server_settings.Common.ResourcesPath, published.Root);
    BakerTests::OverrideSetting(server_settings.Common.PlatformBinariesPath, strex(published.Root).combine_path("NoBinaries").str());
    auto server_pack_config {ConfigFile("[ResourcePack]\nName = TestMetadata\nClientOnly = True\n")};
    server_settings.ApplyConfigFile(server_pack_config, "");

    FileSystem client_resources {MakeClientTestResources()};
    {
        auto digests_source {safe_alloc::make_unique<BakerTests::MemoryDataSource>("DeliveryDigests")};
        digests_source->AddFile(ON_DEMAND_DIGESTS_FILE_NAME, EncodeOnDemandResourceDigests(published.Digests));
        client_resources.AddCustomSource(std::move(digests_source));
    }

    refcount_ptr<ServerEngine> server {TestClientServerIntegration::MakeServerEngine(server_settings)};
    refcount_ptr<ClientEngine> client {safe_alloc::make_refcounted<ClientEngine>(&client_settings, std::move(client_resources), &GetApp()->MainWindow)};
    auto shutdown {scope_exit([&]() noexcept {
        safe_call([&] { client->Shutdown(); });
        safe_call([&] { server->Shutdown(); });
    })};
    client->SetupResourceDelivery({});

    string startup_error {TestClientServerIntegration::WaitForServerStart(server)};
    INFO(startup_error);
    REQUIRE(startup_error.empty());
    REQUIRE(server->GetResourceDelivery());

    std::atomic<ident_t> item_id {};
    REQUIRE(server->Lock(timespan {std::chrono::seconds {10}}));
    {
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { server->Unlock(); }); })};

        server->SetRemoteCallHandler(
            server->Hashes.to_hashed_string("UnitTestLogin"),
            [&](hstring, nptr<Entity> caller, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ptr<Player> player {caller.dyn_cast<Player>()};
                ptr<Player> logged {server->LoginPlayerToTempSession(player)};
                auto cr {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), true)};
                cr->SetLookDistance(20);
                auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
                auto map {loc->GetMapByIndex(0)};
                auto item {server->ItemMngr.CreateItem(server->Hashes.to_hashed_string("UnitTestSharedItem"), nullptr)};
                item->SetPicMap(server->Hashes.to_hashed_string(CRATE_PATH));
                map->AddItem(item, mpos {21, 21}, mdir {}, nullptr);
                item_id = item->GetId();
                server->MapMngr.TransferToMap(cr, map, mpos {20, 20}, mdir {}, std::nullopt);
                server->SwitchPlayerCritter(logged, cr);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);
    }

    client->Connect();
    REQUIRE(WaitForConnected(client, server));
    client->SendRemoteCall(client->Hashes.to_hashed_string("UnitTestLogin"), client->GetCurPlayer(), {}, RemoteCallAudience::Owner);

    auto find_item {[&]() -> nptr<ItemHexView> {
        auto map {client->GetCurMap()};
        return map ? map->GetItem(item_id.load()) : nullptr;
    }};

    // No script asks for anything: the server sends what belongs to the map and what the item shows
    REQUIRE(WaitUntil(
        [&] {
            client->MainLoop();
            auto item {find_item()};
            return item && !item->IsPictureMissing() && client->Resources.IsFileExists(SHARED_PATH);
        },
        std::chrono::milliseconds {20000}));

    CHECK(find_item()->GetSprite()->GetSize() == CRATE_SIZE);
    CHECK_FALSE(client->Resources.IsFileExists(HUGE_PATH));
}

FO_END_NAMESPACE
