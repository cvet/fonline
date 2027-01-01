// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "ClientDataValidation.h"
#include "Test_ClientServerIntegrationHelpers.h"

FO_BEGIN_NAMESPACE

using namespace TestClientServerIntegration;

// Brisk enough to keep the walks short, while a usual frame still covers less than a hex
static constexpr uint16_t WALK_SPEED {600};
static constexpr string_view WALKER_CORRECTIONS[] {"pos_recv", "move_recv"};
// Leaves about forty hexes of open map to the west
static constexpr mpos WALKER_START_HEX {5, 35};
static constexpr mpos WATCHER_START_HEX {25, 35};
// A drawn place may differ from an even walk by the rounding of offsets, never by a hex
static constexpr float64_t DRAWN_JUMP_LIMIT {8.0};
// Another critter's corrected place slides in steps this far apart, which are longer than a short frame
static constexpr timespan SLIDE_STEP_INTERVAL {std::chrono::milliseconds {30}};
// Slow enough for a plan to outlast a stall of the link
static constexpr uint16_t STALLED_WALK_SPEED {200};
// Every side turns the critter along the last leg from where its own copy began it. A copy that makes up for a setback
// cuts the corner, by half the angle between two hex directions while the setback is no longer than the last leg
static constexpr float32_t FACING_LIMIT {45.0f};

// Where a critter stands for one of the sides
struct WalkerPlace
{
    mpos Hex {};
    ipos16 Offset {};
    mdir Dir {};
    uint16_t Speed {};
    bool Moving {};
};

// A critter's drawn place on one screen, followed from frame to frame
struct DrawnTrack
{
    optional<ipos32> LastPos {};
    nanotime LastChangeTime {};
    float64_t LargestJump {};
    optional<float64_t> FarthestWay {}; // Along the followed direction
    float64_t LargestSetback {};
};

static auto MakeWalkServerSettings(uint16_t port) -> GlobalSettings
{
    auto settings {MakeServerTestSettings(port)};
    BakerTests::OverrideSetting(settings.Server.SingleThreadedLogic, true);
    BakerTests::OverrideSetting(settings.Network.MoveSyncTrace, true);
    // A long frame on a busy machine must not slow the clock of one side against the others'
    BakerTests::OverrideSetting(settings.Timer.DeltaTimeCap, 0);
    return settings;
}

static auto MakeWalkClientSettings(uint16_t port, int32_t link_lag) -> GlobalSettings
{
    auto settings {MakeClientTestSettings(port)};
    BakerTests::OverrideSetting(settings.Network.MoveSyncTrace, true);
    BakerTests::OverrideSetting(settings.Network.ArtificalLags, link_lag);
    BakerTests::OverrideSetting(settings.Timer.DeltaTimeCap, 0);
    return settings;
}

static auto ShiftHex(mpos hex, hdir dir, size_t steps) -> mpos
{
    for (size_t i {0}; i < steps; i++) {
        REQUIRE(GeometryHelper::MoveHexByDir(hex, mdir {dir}, msize {50, 50}));
    }

    return hex;
}

static auto GetFacingDiff(const WalkerPlace& left, const WalkerPlace& right) -> float32_t
{
    return GeometryHelper::GetDirAngleDiff(numeric_cast<float32_t>(left.Dir.angle()), numeric_cast<float32_t>(right.Dir.angle()));
}

// The value of a numeric field of a trace line
static auto ReadTraceField(string_view line, string_view field) -> int64_t
{
    string key {strex(" {}=", field)};
    size_t begin {line.find(key)};
    INFO(line << " has no " << field);
    REQUIRE(begin != string_view::npos);
    begin += key.size();

    return strex(line.substr(begin, line.find(' ', begin) - begin)).to_int64();
}

// Collects the movement trace both sides write
class MovementTraceProbe final
{
public:
    MovementTraceProbe()
    {
        logging::set_callback("client-server-movement", [this](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
            if (message.find("MOVESYNC ") == string_view::npos) {
                return;
            }

            std::scoped_lock locker {_locker};
            // Every field ends with a space, the last one of a line included
            _lines.emplace_back(strex("{} ", strex(message).trim()));
        });
    }
    MovementTraceProbe(const MovementTraceProbe&) = delete;
    MovementTraceProbe(MovementTraceProbe&&) noexcept = delete;
    auto operator=(const MovementTraceProbe&) = delete;
    auto operator=(MovementTraceProbe&&) noexcept = delete;
    ~MovementTraceProbe() { logging::set_callback("client-server-movement", {}); }

    [[nodiscard]] auto Find(string_view event, string_view field) -> vector<string>
    {
        string event_part {strex(" ev={} ", event)};
        string field_part {strex(" {} ", field)};
        vector<string> result {};

        std::scoped_lock locker {_locker};

        for (const string& line : _lines) {
            if (line.find(event_part) != string::npos && line.find(field_part) != string::npos) {
                result.emplace_back(line);
            }
        }

        return result;
    }

    void Clear()
    {
        std::scoped_lock locker {_locker};
        _lines.clear();
    }

private:
    std::mutex _locker {};
    vector<string> _lines {};
};

// One player walks and another one watches. Every frame measures how far the walker is drawn from its last place on
// both screens, and the server side records every hex the walker enters
class MovementSession final
{
public:
    using ServerAction = function<void(ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter> watcher)>;

    explicit MovementSession(int32_t link_lag) :
        _linkLag {link_lag},
        _serverSettings {MakeWalkServerSettings(_port)},
        _walkerSettings {MakeWalkClientSettings(_port, link_lag)},
        _watcherSettings {MakeWalkClientSettings(_port, link_lag)},
        _server {MakeServerEngine(_serverSettings, [this](ServerHooks& hooks) { SetSightHooks(hooks); })},
        _walker {TestClientServerIntegration::MakeClientEngine(_walkerSettings)},
        _watcher {TestClientServerIntegration::MakeClientEngine(_watcherSettings)}
    {
    }
    MovementSession(const MovementSession&) = delete;
    MovementSession(MovementSession&&) noexcept = delete;
    auto operator=(const MovementSession&) = delete;
    auto operator=(MovementSession&&) noexcept = delete;
    ~MovementSession()
    {
        safe_call([&] { _watcher->Shutdown(); });
        safe_call([&] { _walker->Shutdown(); });

        safe_call([&] {
            if (_server->IsStarted()) {
                _server->Shutdown();
            }
        });
    }

    [[nodiscard]] auto GetTrace() noexcept -> MovementTraceProbe& { return _trace; }
    [[nodiscard]] auto GetWalkerHex() -> mpos { return GetDrawnPlace(_walker).Hex; }
    [[nodiscard]] auto GetWalkerPlace() -> WalkerPlace { return GetDrawnPlace(_walker); }
    [[nodiscard]] auto GetWatcherPlace() -> WalkerPlace { return GetDrawnPlace(_watcher); }
    [[nodiscard]] auto IsWatcherSeeing() -> bool { return !!FindMapCritter(_watcher, _walkerId); }
    [[nodiscard]] auto GetWalkerId() const noexcept -> ident_t { return _walkerId; }
    [[nodiscard]] auto GetWalkerClient() noexcept -> ptr<ClientEngine> { return _walker.as_ptr(); }
    [[nodiscard]] auto GetWatcherClient() noexcept -> ptr<ClientEngine> { return _watcher.as_ptr(); }

    [[nodiscard]] auto GetServerPlace() -> WalkerPlace
    {
        REQUIRE(_server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { _server->Unlock(); }); })};

        auto walker {_server->EntityMngr.GetCritter(_walkerId)};
        REQUIRE(walker);
        auto moving {walker->GetMoving()};
        return WalkerPlace {.Hex = walker->GetHex(), .Offset = walker->GetHexOffset(), .Dir = walker->GetDir(), .Speed = moving ? moving->GetSpeed() : uint16_t {}, .Moving = !!moving};
    }

    [[nodiscard]] auto GetServerSteps() -> vector<pair<mpos, mpos>>
    {
        std::scoped_lock locker {_serverLocker};
        return _serverSteps;
    }

    void Start()
    {
        string startup_error {TestClientServerIntegration::WaitForServerStart(_server)};
        INFO(startup_error);
        REQUIRE(startup_error.empty());

        SetSharedMapLoginHandler(_server);
        SetServerHandlers();

        REQUIRE(LogInSharedMapSession(_walker, _watcher, _server, 1));
        REQUIRE(LogInSharedMapSession(_watcher, _walker, _server, 2));
        _walkerId = _walker->GetChosen()->GetId();
        _watcherId = _watcher->GetChosen()->GetId();

        RunOnServer([](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter> watcher) {
            auto map {server->EntityMngr.GetMap(walker->GetMapId())};
            FO_VERIFY_AND_THROW(map, "The walker stands on no map");
            // Keeps the critters in sight of each other under a distance-based visibility hook
            walker->SetLookDistance(100);
            watcher->SetLookDistance(100);
            server->MapMngr.TransferToMap(watcher, map, WATCHER_START_HEX, mdir {}, std::nullopt);
            server->MapMngr.TransferToMap(walker, map, WALKER_START_HEX, mdir {}, std::nullopt);
        });

        REQUIRE(PumpUntil([this]() { return IsDrawnAt(_walker, WALKER_START_HEX) && IsDrawnAt(_watcher, WALKER_START_HEX); }));
        REQUIRE(WaitForRest());
        ResetMeasurements();
    }

    void Finish()
    {
        _walker->Disconnect();
        _watcher->Disconnect();
        REQUIRE(WaitForServerConnectionCount(_server, 0));
    }

    void Click(mpos hex, uint16_t speed = WALK_SPEED)
    {
        _heldDir.reset();
        _fastestSpeed = std::max(_fastestSpeed, speed);
        _walker->CritterMoveTo(GetWalkerView(), tuple {hex, ipos16 {}, 0}, speed);
    }

    // Held until the release or a click, ordered anew every frame like a pressed key
    void HoldDirection(mdir dir, uint16_t speed = WALK_SPEED)
    {
        _heldDir = dir;
        _heldSpeed = speed;
        _fastestSpeed = std::max(_fastestSpeed, speed);
    }

    void ReleaseDirection()
    {
        _heldDir.reset();
        _walker->CritterMoveTo(GetWalkerView(), mdir {}, 0);
    }

    // Puts the player's own copy of the critter to a place the server knows nothing of
    void DrawWalkerAt(mpos hex, ipos16 hex_offset)
    {
        auto view {GetWalkerView()};
        view->StopMoving();
        view->GetMap()->MoveCritter(view, hex, false);
        view->SetHexOffset(hex_offset);
    }

    // Ends the hold without an order to stop, so a way the game has ordered goes on
    void LetGoOfDirection()
    {
        _heldDir.reset();
        _walker->ReleaseDirectMove(GetWalkerView());
    }

    // From here on the walker's player moves this critter instead of its own, as the driver of a vehicle does
    void Drive(ident_t vehicle_id)
    {
        REQUIRE(PumpUntil([&]() { return FindMapCritter(_walker, vehicle_id) && FindMapCritter(_watcher, vehicle_id); }));
        REQUIRE(_server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { _server->Unlock(); }); })};
        _walkerId = vehicle_id;
    }

    // Nothing passes the walker's link either way until it is released, then everything held back arrives at once
    void StallWalkerLink() { _walker->GetConnection()->SetArtificalLag(60000, 0); }

    void ReleaseWalkerLink()
    {
        _walker->GetConnection()->SetArtificalLag(0, 0);
        PumpFrame();
        _walker->GetConnection()->SetArtificalLag(_linkLag, 0);
    }

    // The same for the watcher's link. No server action can be asked for meanwhile
    void StallWatcherLink() { _watcher->GetConnection()->SetArtificalLag(60000, 0); }

    void ReleaseWatcherLink()
    {
        _watcher->GetConnection()->SetArtificalLag(0, 0);
        PumpFrame();
        _watcher->GetConnection()->SetArtificalLag(_linkLag, 0);
    }

    // The game refuses the walker's next order to move
    void RefuseNextMove() { _refusedMoves.fetch_add(1); }
    // Whether a player who only looks at a map sees the critters there. A view already open asks when it is refreshed
    void ShowCrittersOnMapViews(bool shown) { _mapViewsShowCritters.store(shown); }
    // How far everybody sees critters and items. It counts from the next look on
    void LimitSight(int32_t range) { _sightRange.store(range); }

    // From here on every step back against the direction counts as a setback
    void FollowWay(hdir dir)
    {
        ipos32 way {GeometryHelper::GetHexPos(ShiftHex(WATCHER_START_HEX, dir, 10)) - GeometryHelper::GetHexPos(WATCHER_START_HEX)};
        float64_t length {std::hypot(numeric_cast<float64_t>(way.x), numeric_cast<float64_t>(way.y))};
        _followedWay = fpos<float64_t> {numeric_cast<float64_t>(way.x) / length, numeric_cast<float64_t>(way.y) / length};
        _walkerTrack = {};
        _watcherTrack = {};
    }

    // Runs on the server's only logic worker. The watcher asks for it, so the walker's link does not delay it
    void RunOnServer(ServerAction action)
    {
        {
            std::scoped_lock locker {_serverLocker};
            _serverAction = std::move(action);
        }

        int32_t expected_actions {_serverActionsDone.load() + 1};
        vector<uint8_t> payload {};
        data_writer writer {payload};
        writer.write<int32_t>(0);
        _watcher->SendRemoteCall(_watcher->Hashes.to_hashed_string("UnitTestWorldStep"), _watcher->GetCurPlayer(), payload, RemoteCallAudience::Owner);
        REQUIRE(PumpUntil([this, expected_actions]() { return _serverActionsDone.load() == expected_actions; }));
    }

    // Counted in the walker's game time too: a slow last frame would otherwise leave a part of the walk undone
    void PumpFor(timespan duration)
    {
        nanotime deadline {nanotime::now() + duration};
        nanotime frame_deadline {_walker->GameTime.GetFrameTime() + duration};

        while (nanotime::now() < deadline || _walker->GameTime.GetFrameTime() < frame_deadline) {
            PumpFrame();
        }
    }

    template<typename Predicate>
    auto PumpUntil(Predicate&& predicate) -> bool
    {
        nanotime deadline {nanotime::now() + std::chrono::seconds {20}};

        while (!predicate()) {
            if (nanotime::now() >= deadline) {
                return false;
            }

            PumpFrame();
        }

        return true;
    }

    // Waits until nobody moves and no message can still be on its way, then every side must show the same place
    void RequireSameRestingPlace()
    {
        RequireSameRestingPosition();

        WalkerPlace server_place {GetServerPlace()};
        CHECK(GetFacingDiff(GetDrawnPlace(_walker), server_place) < FACING_LIMIT);
        CHECK(GetFacingDiff(GetDrawnPlace(_watcher), server_place) < FACING_LIMIT);
    }

    // The same without the facing: on a way the game leads, the player's own client turns the critter and tells nobody
    void RequireSameRestingPosition()
    {
        REQUIRE(WaitForRest());

        WalkerPlace server_place {GetServerPlace()};
        WalkerPlace walker_place {GetDrawnPlace(_walker)};
        WalkerPlace watcher_place {GetDrawnPlace(_watcher)};
        CHECK(walker_place.Hex == server_place.Hex);
        CHECK(walker_place.Offset == server_place.Offset);
        CHECK(watcher_place.Hex == server_place.Hex);
        CHECK(watcher_place.Offset == server_place.Offset);
    }

    // The walk went the way the player ordered it: no side was thrown to another place
    void CheckUndisturbedWalk()
    {
        for (string_view correction : WALKER_CORRECTIONS) {
            vector<string> lines {_trace.Find(correction, "own=1")};
            INFO((lines.empty() ? string {} : lines.front()));
            CHECK(lines.empty());
        }

        CHECK(_walkerTrack.LargestJump < DRAWN_JUMP_LIMIT);
        CHECK(_watcherTrack.LargestJump < DRAWN_JUMP_LIMIT);
        CheckEveryHexIsEntered();
    }

    // No screen is behind the server, and the copy is not ahead of the player. A busy server itself may be behind both
    void CheckDrawnInStep(int32_t tolerance)
    {
        auto get_way {[](const WalkerPlace& place) { return GeometryHelper::GetDistance(WALKER_START_HEX, place.Hex); }};
        int32_t server_way {get_way(GetServerPlace())};
        PumpFrame();
        int32_t walker_way {get_way(GetDrawnPlace(_walker))};
        int32_t watcher_way {get_way(GetDrawnPlace(_watcher))};

        CHECK(walker_way >= server_way - tolerance);
        CHECK(watcher_way >= server_way - tolerance);
        CHECK(watcher_way <= walker_way + tolerance);
    }

    // The followed way was walked in one direction only, on both screens
    void CheckNoSetback()
    {
        REQUIRE(_followedWay.has_value());
        CHECK(_walkerTrack.LargestSetback < DRAWN_JUMP_LIMIT);
        CHECK(_watcherTrack.LargestSetback < DRAWN_JUMP_LIMIT);
    }

    // The server has led the critter from hex to hex, so nothing on its way was passed over
    void CheckEveryHexIsEntered()
    {
        int32_t longest_step {};

        for (const auto& [from_hex, to_hex] : GetServerSteps()) {
            longest_step = std::max(longest_step, GeometryHelper::GetDistance(from_hex, to_hex));
        }

        CHECK(longest_step == 1);
    }

    void ResetMeasurements()
    {
        _walkerTrack = {};
        _watcherTrack = {};
        _trace.Clear();

        std::scoped_lock locker {_serverLocker};
        _serverSteps.clear();
    }

private:
    void SetSightHooks(ServerHooks& hooks)
    {
        hooks.SetCritterVisibility("MovementSession", [this](ptr<const Map>, ptr<const Critter> observer, ptr<const Critter> target) { return IsInSight(observer, target->GetHex()) ? CritterVisibilityMode::Full : CritterVisibilityMode::None; });
        hooks.SetItemVisibility("MovementSession", [this](ptr<const Map>, ptr<const Critter> observer, ptr<const Item> item) { return IsInSight(observer, item->GetHex()); });
        hooks.SetViewMapCritterVisibility("MovementSession", [this](ptr<const Map>, nptr<const Entity>, mpos, ptr<const Critter>) { return _mapViewsShowCritters.load() ? CritterVisibilityMode::Full : CritterVisibilityMode::None; });
    }

    auto IsInSight(ptr<const Critter> observer, mpos hex) const -> bool { return GeometryHelper::GetDistance(observer->GetHex(), hex) <= _sightRange.load(); }

    auto GetWalkerView() -> ptr<CritterHexView>
    {
        auto view {FindMapCritter(_walker, _walkerId)};
        REQUIRE(view);
        return view.as_ptr();
    }

    auto GetDrawnPlace(ptr<ClientEngine> client) -> WalkerPlace
    {
        auto view {FindMapCritter(client, _walkerId)};
        REQUIRE(view);
        auto moving {view->GetMoving()};
        return WalkerPlace {.Hex = view->GetHex(), .Offset = view->GetHexOffset(), .Dir = view->GetDir(), .Speed = moving ? moving->GetSpeed() : uint16_t {}, .Moving = !!moving};
    }

    auto IsDrawnAt(ptr<ClientEngine> client, mpos hex) -> bool
    {
        auto view {FindMapCritter(client, _walkerId)};
        return view && view->GetHex() == hex;
    }

    auto WaitForRest() -> bool
    {
        // Longer than a message and its answer can spend on the link
        timespan quiet_time {std::chrono::milliseconds {_linkLag * 2 + 200}};
        nanotime rest_since {nanotime::now()};

        return PumpUntil([&]() {
            if (GetDrawnPlace(_walker).Moving || GetDrawnPlace(_watcher).Moving) {
                rest_since = nanotime::now();
                return false;
            }

            return nanotime::now() - rest_since >= quiet_time && !GetServerPlace().Moving;
        });
    }

    void PumpFrame()
    {
        // The walker has no view while its map is being changed
        if (_heldDir.has_value() && FindMapCritter(_walker, _walkerId)) {
            _walker->CritterMoveTo(GetWalkerView(), _heldDir.value(), _heldSpeed);
        }

        _walker->MainLoop();
        _watcher->MainLoop();

        // Another critter's late plan may be played faster until it catches up; the player's own walk never is
        FollowDrawnPlace(_walker, _walkerTrack, 1.0, timespan::zero);
        FollowDrawnPlace(_watcher, _watcherTrack, numeric_cast<float64_t>(_watcher->Settings->Client.MoveCatchUpRate), SLIDE_STEP_INTERVAL);

        std::this_thread::sleep_for(std::chrono::milliseconds {2});
    }

    void FollowDrawnPlace(ptr<ClientEngine> client, DrawnTrack& track, float64_t playback_rate, timespan slide_step)
    {
        auto view {FindMapCritter(client, _walkerId)};

        if (!view) {
            track.LastPos.reset();
            return;
        }

        ipos32 pos {GeometryHelper::GetHexPos(view->GetHex()) + view->GetSpriteOffset()};
        nanotime frame_time {client->GameTime.GetFrameTime()};

        if (track.LastPos.has_value()) {
            float64_t way {std::hypot(numeric_cast<float64_t>(pos.x - track.LastPos->x), numeric_cast<float64_t>(pos.y - track.LastPos->y))};
            // While the critter walks its place changes every frame, so the slide's step counts only for one that rests
            timespan drawn_time {std::max(client->GameTime.GetFrameDeltaTime(), std::min(frame_time - track.LastChangeTime, slide_step))};
            // A longer way round is walked in the time the plan was given
            float64_t reach {drawn_time.to_sec<float64_t>() * _fastestSpeed * playback_rate * 1.5};
            track.LargestJump = std::max(track.LargestJump, way - reach);
        }

        if (track.LastPos != pos) {
            track.LastChangeTime = frame_time;
        }

        if (_followedWay.has_value()) {
            float64_t way {numeric_cast<float64_t>(pos.x) * _followedWay->x + numeric_cast<float64_t>(pos.y) * _followedWay->y};
            track.FarthestWay = std::max(track.FarthestWay.value_or(way), way);
            track.LargestSetback = std::max(track.LargestSetback, track.FarthestWay.value() - way);
        }

        track.LastPos = pos;
    }

    void SetServerHandlers()
    {
        REQUIRE(_server->Lock(timespan {std::chrono::seconds {10}}));
        auto unlock {scope_exit([&]() noexcept { safe_call([&] { _server->Unlock(); }); })};

        _server->SetRemoteCallHandler(
            _server->Hashes.to_hashed_string("UnitTestWorldStep"),
            [this](hstring, nptr<Entity>, span<uint8_t>, shared_ptr<ScriptCallCompletion>) {
                ServerAction action {};

                {
                    std::scoped_lock locker {_serverLocker};
                    action = std::move(_serverAction);
                }

                auto walker {_server->EntityMngr.GetCritter(_walkerId)};
                auto watcher {_server->EntityMngr.GetCritter(_watcherId)};
                FO_VERIFY_AND_THROW(walker && watcher, "A server action requires both critters");
                action(_server, walker, watcher);
                _serverActionsDone.fetch_add(1);
            },
            BaseEngine::RemoteCallHandlerMode::OverrideFallback);

        Entity::EventCallbackData moved {};
        moved.Callback = [this](FuncCallData& call) {
            nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};
            auto cr {entity.dyn_cast<Critter>()};

            if (cr && cr->GetId() == _walkerId) {
                std::scoped_lock locker {_serverLocker};
                _serverSteps.emplace_back(*cast_from_void<mpos*>(call.ArgsData[1]), cr->GetHex());
            }

            return Entity::EventResult::ContinueChain;
        };
        moved.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
        _server->OnCritterMoved.Subscribe(std::move(moved));

        Entity::EventCallbackData policy {};
        policy.Callback = [this](FuncCallData& call) {
            nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[1])};
            auto cr {entity.dyn_cast<Critter>()};
            int32_t speed {*cast_from_void<int32_t*>(call.ArgsData[2])};

            if (cr && cr->GetId() == _walkerId && speed != 0 && _refusedMoves.load() != 0) {
                _refusedMoves.fetch_sub(1);
                return Entity::EventResult::StopChain;
            }

            return Entity::EventResult::ContinueChain;
        };
        policy.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
        _server->OnPlayerMoveCritter.Subscribe(std::move(policy));

        Entity::EventCallbackData authority {};
        authority.Callback = [this](FuncCallData& call) {
            nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[1])};
            auto cr {entity.dyn_cast<Critter>()};
            bool& allowed {*cast_from_void<bool*>(call.ArgsData[2])};
            allowed = allowed || (cr && cr->GetId() == _walkerId);

            return Entity::EventResult::ContinueChain;
        };
        authority.SubscriptionPtr = reinterpret_cast<uintptr_t>(this);
        _server->OnPlayerMovementAuthority.Subscribe(std::move(authority));
    }

    MovementTraceProbe _trace {};
    uint16_t _port {IntegrationTestPort.fetch_add(1)};
    int32_t _linkLag;
    GlobalSettings _serverSettings;
    GlobalSettings _walkerSettings;
    GlobalSettings _watcherSettings;
    std::atomic_bool _mapViewsShowCritters {true};
    std::atomic_int32_t _sightRange {std::numeric_limits<int32_t>::max()};
    refcount_ptr<ServerEngine> _server;
    refcount_ptr<ClientEngine> _walker;
    refcount_ptr<ClientEngine> _watcher;
    ident_t _walkerId {};
    ident_t _watcherId {};
    optional<mdir> _heldDir {};
    uint16_t _heldSpeed {};
    uint16_t _fastestSpeed {WALK_SPEED};
    optional<fpos<float64_t>> _followedWay {};
    DrawnTrack _walkerTrack {};
    DrawnTrack _watcherTrack {};
    std::atomic_int32_t _serverActionsDone {};
    std::atomic_int32_t _refusedMoves {};
    std::mutex _serverLocker {};
    ServerAction _serverAction {};
    vector<pair<mpos, mpos>> _serverSteps {};
};

TEST_CASE("ClickedWalkEndsWhereThePlayerClicked", "[network][movement]")
{
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);

    MovementSession session {link_lag};
    session.Start();

    mpos first_hex {ShiftHex(WALKER_START_HEX, hdir::West, 12)};
    session.Click(first_hex);
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == first_hex);

    // The second click turns a walk that is still under way
    mpos turn_target_hex {ShiftHex(first_hex, hdir::West, 14)};
    mpos last_hex {ShiftHex(first_hex, hdir::SouthWest, 9)};
    session.Click(turn_target_hex);
    session.PumpFor(std::chrono::milliseconds {300});
    session.Click(last_hex);
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == last_hex);

    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("HeldDirectionLeavesEveryoneWhereThePlayerReleasedIt", "[network][movement]")
{
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);

    MovementSession session {link_lag};
    session.Start();

    // Longer than one traced plan, so the hold is extended on the way
    session.HoldDirection(hdir::West);
    session.PumpFor(std::chrono::milliseconds {1500});
    session.ReleaseDirection();
    mpos released_hex {session.GetWalkerHex()};
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == released_hex);
    CHECK(GeometryHelper::GetDistance(WALKER_START_HEX, released_hex) > 24);

    for (hdir dir : {hdir::SouthEast, hdir::East, hdir::NorthEast, hdir::SouthEast}) {
        mpos turn_hex {session.GetWalkerHex()};
        session.HoldDirection(dir);
        session.PumpFor(std::chrono::milliseconds {250});

        // The turn is walked at once, by the shortest way to where the direction leads
        mpos reached_hex {session.GetWalkerHex()};
        CHECK(GeometryHelper::GetDistance(turn_hex, reached_hex) >= 3);
        CHECK(GeometryHelper::GetDirAngleDiff(GeometryHelper::GetDirAngle(turn_hex, reached_hex), numeric_cast<float32_t>(mdir {dir}.angle())) < 45.0f);
    }

    session.ReleaseDirection();
    released_hex = session.GetWalkerHex();
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == released_hex);

    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("PlayerSwitchesBetweenAClickAndAHeldDirection", "[network][movement]")
{
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);

    MovementSession session {link_lag};
    session.Start();

    session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 20));
    session.PumpFor(std::chrono::milliseconds {250});
    session.HoldDirection(hdir::SouthWest);
    session.PumpFor(std::chrono::milliseconds {250});

    mpos clicked_hex {ShiftHex(session.GetWalkerHex(), hdir::West, 10)};
    session.Click(clicked_hex);
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == clicked_hex);

    session.HoldDirection(hdir::East);
    session.PumpFor(std::chrono::milliseconds {300});
    session.ReleaseDirection();
    mpos released_hex {session.GetWalkerHex()};
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == released_hex);

    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("OrdersHeldBackByAStallArePlayedAsThePlayerGaveThem", "[network][movement]")
{
    MovementSession session {60};
    session.Start();

    SECTION("HeldDirection")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {300});
        session.StallWalkerLink();
        session.PumpFor(std::chrono::milliseconds {700});
        session.ReleaseWalkerLink();
        session.PumpFor(std::chrono::milliseconds {300});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
    }

    SECTION("ReleaseOfAHeldDirection")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {300});
        session.StallWalkerLink();
        session.PumpFor(std::chrono::milliseconds {200});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.PumpFor(std::chrono::milliseconds {500});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
    }

    SECTION("Click")
    {
        mpos clicked_hex {ShiftHex(WALKER_START_HEX, hdir::West, 18)};
        session.StallWalkerLink();
        session.Click(clicked_hex);
        session.PumpFor(std::chrono::milliseconds {500});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == clicked_hex);
    }

    SECTION("TwoClicks")
    {
        session.StallWalkerLink();
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 30));
        session.PumpFor(std::chrono::milliseconds {250});
        mpos turn_hex {session.GetWalkerHex()};
        session.Click(WALKER_START_HEX);
        session.PumpFor(std::chrono::milliseconds {600});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == WALKER_START_HEX);

        // The server follows the player to the turn and not past it, or the walker would touch what it never reached
        int32_t farthest_step {};

        for (const auto& [from_hex, to_hex] : session.GetServerSteps()) {
            farthest_step = std::max(farthest_step, GeometryHelper::GetDistance(WALKER_START_HEX, to_hex));
        }

        CHECK(farthest_step <= GeometryHelper::GetDistance(WALKER_START_HEX, turn_hex) + 1);
    }

    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("SpeedChangedByABusyServerKeepsTheWalkTogether", "[network][movement]")
{
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);
    bool held {GENERATE(false, true)};
    CAPTURE(held);

    MovementSession session {link_lag};
    session.Start();

    mpos clicked_hex {ShiftHex(WALKER_START_HEX, hdir::West, 25)};

    if (held) {
        session.HoldDirection(hdir::West);
    }
    else {
        session.Click(clicked_hex);
    }

    session.PumpFor(std::chrono::milliseconds {150});

    // The only worker is busy, so the walk has steps overdue at the moment its speed changes
    session.RunOnServer([](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
        std::this_thread::sleep_for(std::chrono::milliseconds {400});
        server->ChangeCritterMovingSpeed(walker, WALK_SPEED / 2);
    });

    if (!held) {
        // Every screen goes on at the server's pace
        REQUIRE(session.PumpUntil([&]() { return session.GetWalkerPlace().Speed == WALK_SPEED / 2 && session.GetWatcherPlace().Speed == WALK_SPEED / 2; }));
        WalkerPlace server_place {session.GetServerPlace()};
        CHECK(server_place.Speed == WALK_SPEED / 2);
        // The way the server owed then is not lost: only the link lies between it and the player
        CHECK(GeometryHelper::GetDistance(server_place.Hex, session.GetWalkerHex()) <= 6);
    }

    if (held) {
        session.PumpFor(std::chrono::milliseconds {500});
        session.ReleaseDirection();
        clicked_hex = session.GetWalkerHex();
    }

    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == clicked_hex);

    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("WalkStoppedByTheServerEndsInOnePlace", "[network][movement]")
{
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);
    bool held {GENERATE(false, true)};
    CAPTURE(held);

    MovementSession session {link_lag};
    session.Start();

    if (held) {
        session.HoldDirection(hdir::West);
    }
    else {
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 25));
    }

    session.PumpFor(std::chrono::milliseconds {300});
    session.RunOnServer([](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) { server->StopCritterMoving(walker); });

    if (held) {
        // The player still holds the direction, so the walk resumes from where the server left it
        REQUIRE(session.PumpUntil([&]() { return !session.GetTrace().Find("pos_recv", "own=1").empty(); }));
        mpos stopped_hex {session.GetWalkerHex()};
        session.PumpFor(std::chrono::milliseconds {400});
        CHECK(GeometryHelper::GetDistance(stopped_hex, session.GetWalkerHex()) >= 4);
        session.ReleaseDirection();
    }

    session.RequireSameRestingPlace();
    session.CheckEveryHexIsEntered();
    session.Finish();
}

// The player's client has heard neither of the stop nor of the refusal when the player gives the newer order
TEST_CASE("NewerOrderOutlivesWhatTheServerDidBeforeIt", "[network][movement]")
{
    MovementSession session {60};
    session.Start();

    SECTION("AStopByTheGame")
    {
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 30));
        session.PumpFor(std::chrono::milliseconds {300});
        session.StallWalkerLink();
        session.RunOnServer([](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) { server->StopCritterMoving(walker); });
        session.PumpFor(std::chrono::milliseconds {200});

        mpos newer_hex {ShiftHex(session.GetWalkerHex(), hdir::SouthWest, 8)};
        session.Click(newer_hex);
        session.PumpFor(std::chrono::milliseconds {50});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == newer_hex);
        CHECK(session.GetTrace().Find("outdated_recv", "kind=pos").size() == 1);
        // The way to the newer order's start was walked before the stop was known, so nobody is thrown back
        session.CheckUndisturbedWalk();
    }

    SECTION("ARefusalOfAnEarlierOrder")
    {
        session.StallWalkerLink();
        session.RefuseNextMove();
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 12));
        session.PumpFor(std::chrono::milliseconds {100});
        mpos newer_hex {ShiftHex(session.GetWalkerHex(), hdir::SouthWest, 8)};
        session.Click(newer_hex);
        session.PumpFor(std::chrono::milliseconds {50});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == newer_hex);
        CHECK(session.GetTrace().Find("pos_recv", "refusal=1").size() == 1);
        session.CheckEveryHexIsEntered();
    }

    SECTION("ARefusalOfATurnOfAHeldDirection")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {200});
        session.RefuseNextMove();
        session.HoldDirection(hdir::SouthWest);
        session.PumpFor(std::chrono::milliseconds {600});

        // The direction is still held, so the walk goes on from where the refusal has left it
        CHECK(session.GetTrace().Find("pos_recv", "own=1").size() == 1);
        CHECK(session.GetWalkerPlace().Moving);
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
        session.CheckEveryHexIsEntered();
    }

    session.Finish();
}

// The server knows of an obstacle the player's client does not, and cuts the direction the player holds short of it
TEST_CASE("DirectionCutShortByTheServerStaysThePlayers", "[network][movement]")
{
    constexpr size_t free_steps {9};
    mpos last_free_hex {ShiftHex(WALKER_START_HEX, hdir::West, free_steps)};
    mpos blocked_hex {ShiftHex(last_free_hex, hdir::West, 1)};

    MovementSession session {60};
    session.Start();
    auto& trace {session.GetTrace()};
    string any_order {strex("cr={}", session.GetWalkerId())};

    session.RunOnServer([blocked_hex](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) { server->EntityMngr.GetMap(walker->GetMapId())->SetHexManualBlock(blocked_hex, true, false); });
    session.HoldDirection(hdir::West);
    REQUIRE(session.PumpUntil([&]() { return !trace.Find("move_recv", "own=1").empty(); }));
    CHECK(session.GetWalkerPlace().Moving);
    CHECK(GeometryHelper::GetDistance(WALKER_START_HEX, session.GetWalkerHex()) < numeric_cast<int32_t>(free_steps));
    trace.Clear();

    SECTION("ATurnLeavesItAtOnce")
    {
        session.HoldDirection(hdir::SouthWest);
        session.PumpFor(std::chrono::milliseconds {5});
        CHECK(trace.Find("dir_plan", "reason=turn").size() == 1);
        mpos turn_hex {session.GetWalkerHex()};
        session.PumpFor(std::chrono::milliseconds {300});
        // A slow machine walks a shorter way in the same time
        REQUIRE(session.PumpUntil([&]() { return session.GetWalkerHex().y > turn_hex.y; }));
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
    }

    SECTION("AReleaseEndsItAtOnce")
    {
        session.ReleaseDirection();
        CHECK_FALSE(session.GetWalkerPlace().Moving);
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
        CHECK(released_hex != last_free_hex);
    }

    SECTION("HeldOnItIsWalkedToItsEnd")
    {
        // The way ends where the server has cut it, so there is nothing to renew, and the direction is tried anew there
        REQUIRE(session.PumpUntil([&]() { return !trace.Find("dir_plan", "reason=resume").empty(); }));
        CHECK_FALSE(trace.Find("dir_plan", strex("hex={},{}", last_free_hex.x, last_free_hex.y)).empty());
        CHECK(trace.Find("lease_send", any_order).empty());
        session.ReleaseDirection();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == last_free_hex);
    }

    session.CheckEveryHexIsEntered();
    session.Finish();
}

// The game walks the critter while its player holds a direction
TEST_CASE("HeldDirectionMeetsAWayOrderedByTheGame", "[network][movement]")
{
    constexpr uint16_t game_steps {8};
    MovementSession session {60};
    session.Start();
    auto& trace {session.GetTrace()};
    string any_order {strex("cr={}", session.GetWalkerId())};

    session.HoldDirection(hdir::West);
    session.PumpFor(std::chrono::milliseconds {200});
    mpos game_end_hex {};
    session.RunOnServer([&game_end_hex](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
        server->StartCritterMoving(walker, WALK_SPEED, vector<mdir>(game_steps, mdir {hdir::SouthWest}), vector<uint16_t> {game_steps}, ipos16 {}, nullptr);
        game_end_hex = walker->GetMoving()->GetEndHex();
    });
    REQUIRE(session.PumpUntil([&]() { return !trace.Find("move_recv", "own=1").empty(); }));
    trace.Clear();
    session.PumpFor(std::chrono::milliseconds {150});
    CHECK(session.GetWalkerPlace().Moving);
    CHECK(trace.Find("dir_plan", any_order).empty());

    SECTION("AnUnchangedDirectionWaitsForItsEnd")
    {
        REQUIRE(session.PumpUntil([&]() { return !trace.Find("dir_plan", any_order).empty(); }));
        string resumed {trace.Find("dir_plan", any_order).front()};
        CHECK(resumed.find(" reason=resume ") != string::npos);
        CHECK(resumed.find(strex(" hex={},{} ", game_end_hex.x, game_end_hex.y)) != string::npos);
        session.PumpFor(std::chrono::milliseconds {200});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
    }

    SECTION("ATurnTakesOver")
    {
        session.HoldDirection(hdir::East);
        session.PumpFor(std::chrono::milliseconds {5});
        CHECK(trace.Find("dir_plan", "reason=turn").size() == 1);
        session.PumpFor(std::chrono::milliseconds {200});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
        CHECK(released_hex != game_end_hex);
    }

    SECTION("LettingGoLeavesItToItsEnd")
    {
        session.LetGoOfDirection();
        session.RequireSameRestingPosition();
        CHECK(session.GetWalkerHex() == game_end_hex);
        CHECK(trace.Find("stop_send", any_order).empty());
        CHECK(trace.Find("dir_plan", any_order).empty());
    }

    session.CheckEveryHexIsEntered();
    session.Finish();
}

// A vehicle is not its driver's chosen critter, yet the driver's client moves it by itself just the same
TEST_CASE("WayOfAVehicleIsCorrectedLikeItsDriversOwn", "[network][movement]")
{
    constexpr mpos vehicle_hex {6, 30};
    constexpr size_t free_steps {14};
    mpos last_free_hex {ShiftHex(vehicle_hex, hdir::West, free_steps)};
    mpos blocked_hex {ShiftHex(last_free_hex, hdir::West, 1)};

    MovementSession session {60};
    session.Start();
    auto& trace {session.GetTrace()};
    ident_t driver_id {session.GetWalkerId()};
    ident_t vehicle_id {};

    session.RunOnServer([&vehicle_id, blocked_hex, vehicle_hex](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
        auto map {server->EntityMngr.GetMap(walker->GetMapId())};
        auto vehicle {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
        server->MapMngr.TransferToMap(vehicle, map, vehicle_hex, mdir {}, std::nullopt);
        map->SetHexManualBlock(blocked_hex, true, false);
        vehicle_id = vehicle->GetId();
    });
    session.Drive(vehicle_id);
    session.ResetMeasurements();

    // Late enough for the server to begin the way where the vehicle is by then
    session.StallWalkerLink();
    session.Click(ShiftHex(vehicle_hex, hdir::West, 20));
    session.PumpFor(std::chrono::milliseconds {400});
    session.ReleaseWalkerLink();
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == last_free_hex);

    string driver_part {strex(" viewer={} ", driver_id)};
    size_t driver_plans {};

    for (const string& line : trace.Find("move_recv", strex("cr={}", vehicle_id))) {
        if (line.find(driver_part) != string::npos) {
            driver_plans++;
            // Placed where the server has it at once, not led there like the copy of a stranger
            CHECK(ReadTraceField(line, "offset_ms") > 0);
            CHECK(ReadTraceField(line, "ahead_ms") == 0);
            CHECK(ReadTraceField(line, "smooth_ms") == 0);
        }
    }

    CHECK(driver_plans == 1);

    // The driver's client has come to the end of its own way and says so
    vector<string> arrivals {trace.Find("finish_send", strex("cr={}", vehicle_id))};
    REQUIRE(arrivals.size() == 1);
    CHECK(arrivals.front().find(driver_part) != string::npos);
    session.CheckEveryHexIsEntered();
    session.Finish();
}

// The player gets behind the wheel with the key still held. The critter left on the way stops, and only the vehicle goes on
TEST_CASE("HeldDirectionLeavesTheCritterSteeredBefore", "[network][movement]")
{
    constexpr mpos vehicle_hex {6, 30};
    MovementSession session {60};
    session.Start();
    auto& trace {session.GetTrace()};
    ident_t driver_id {session.GetWalkerId()};
    string driver_order {strex("cr={}", driver_id)};
    ident_t vehicle_id {};

    session.RunOnServer([&vehicle_id, vehicle_hex](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
        auto vehicle {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
        server->MapMngr.TransferToMap(vehicle, server->EntityMngr.GetMap(walker->GetMapId()), vehicle_hex, mdir {}, std::nullopt);
        vehicle_id = vehicle->GetId();
    });
    session.HoldDirection(hdir::West);
    session.PumpFor(std::chrono::milliseconds {300});
    CHECK_FALSE(trace.Find("lease_send", driver_order).empty());

    session.Drive(vehicle_id);
    trace.Clear();
    session.PumpFor(std::chrono::milliseconds {400});
    CHECK(trace.Find("stop_send", driver_order).size() == 1);
    CHECK(trace.Find("lease_send", driver_order).empty());
    CHECK(trace.Find("move_send", driver_order).empty());
    CHECK(trace.Find("move_send", strex("cr={}", vehicle_id)).size() == 1);
    CHECK(session.GetWalkerPlace().Moving);
    session.ReleaseDirection();
    session.RequireSameRestingPlace();

    bool driver_moving {true};
    mpos driver_hex {};
    session.RunOnServer([&driver_moving, &driver_hex, driver_id](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter>) {
        auto driver {server->EntityMngr.GetCritter(driver_id)};
        driver_moving = driver->IsMoving();
        driver_hex = driver->GetHex();
    });
    CHECK_FALSE(driver_moving);
    auto driver_view {FindMapCritter(session.GetWalkerClient(), driver_id)};
    REQUIRE(driver_view);
    CHECK(driver_view->GetHex() == driver_hex);
    session.Finish();
}

TEST_CASE("SpeedChangeRescalesWhatACopyHasToMakeUp", "[network][movement]")
{
    MovementSession session {0};
    session.Start();
    session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 20));
    REQUIRE(session.PumpUntil([&]() { return session.GetWatcherPlace().Moving; }));

    auto copy {FindMapCritter(session.GetWatcherClient(), session.GetWalkerId())};
    REQUIRE(copy);
    copy->SetMovingCatchUp(std::chrono::milliseconds {300});
    copy->ChangeMovingSpeed(WALK_SPEED / 2);
    CHECK(copy->GetMovingCatchUpLeft() == timespan {std::chrono::milliseconds {600}});
    copy->ChangeMovingSpeed(WALK_SPEED);
    CHECK(copy->GetMovingCatchUpLeft() == timespan {std::chrono::milliseconds {300}});
    session.Finish();
}

TEST_CASE("TeleportOnTheWayPutsEveryoneInOnePlace", "[network][movement]")
{
    static constexpr mpos teleport_hex {30, 15};
    int32_t link_lag {GENERATE(0, 120)};
    CAPTURE(link_lag);

    MovementSession session {link_lag};
    session.Start();

    auto teleport {[](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) { server->MapMngr.TransferToMap(walker, server->EntityMngr.GetMap(walker->GetMapId()), teleport_hex, walker->GetDir(), std::nullopt); }};

    SECTION("AClickedRouteEndsThere")
    {
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 25));
        session.PumpFor(std::chrono::milliseconds {300});
        session.RunOnServer(teleport);
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == teleport_hex);
    }

    SECTION("AHeldDirectionGoesOnFromThere")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {300});
        session.RunOnServer(teleport);
        REQUIRE(session.PumpUntil([&]() { return GeometryHelper::GetDistance(teleport_hex, session.GetWalkerHex()) <= 1; }));
        session.PumpFor(std::chrono::milliseconds {400});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);

        int32_t walked_steps {GeometryHelper::GetDistance(teleport_hex, released_hex)};
        CHECK(walked_steps >= 4);
        CHECK(GeometryHelper::GetDistance(released_hex, ShiftHex(teleport_hex, hdir::West, numeric_cast<size_t>(walked_steps))) <= 1);
    }

    SECTION("AnOrderGivenBeforeItWasKnownIsVoid")
    {
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 25));
        session.PumpFor(std::chrono::milliseconds {300});
        session.StallWalkerLink();
        session.RunOnServer(teleport);
        session.Click(ShiftHex(session.GetWalkerHex(), hdir::SouthWest, 8));
        session.PumpFor(std::chrono::milliseconds {100});
        session.ReleaseWalkerLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == teleport_hex);
    }

    session.Finish();
}

// A copy a stall has left behind makes the way up while the walk goes on, not in one leap at its end
TEST_CASE("WatcherCatchesUpAfterAStall", "[network][movement]")
{
    bool walker_link {GENERATE(true, false)};
    CAPTURE(walker_link);

    MovementSession session {0};
    session.Start();

    // The first plan of a link counts as an usual one, however late it is, so each link carries one beforehand
    session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 2));
    session.RequireSameRestingPlace();
    session.ResetMeasurements();
    session.FollowWay(hdir::West);

    session.HoldDirection(hdir::West, STALLED_WALK_SPEED);
    session.PumpFor(std::chrono::milliseconds {200});
    walker_link ? session.StallWalkerLink() : session.StallWatcherLink();
    session.PumpFor(std::chrono::milliseconds {1400});
    CHECK(GeometryHelper::GetDistance(session.GetWalkerHex(), session.GetWatcherPlace().Hex) >= 4);
    walker_link ? session.ReleaseWalkerLink() : session.ReleaseWatcherLink();
    session.PumpFor(std::chrono::milliseconds {900});

    // The direction is still held, and no new plan has come to hide the lag
    CHECK(session.GetTrace().Find("move_send", "speed=200").size() == 1);
    session.CheckDrawnInStep(1);
    // A release that a slow frame sends late does lead the copy back, to the place the player has let go at
    session.CheckNoSetback();

    session.ReleaseDirection();
    mpos released_hex {session.GetWalkerHex()};
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerHex() == released_hex);
    session.CheckUndisturbedWalk();
    session.Finish();
}

TEST_CASE("WatcherSeesTheWalkInAnyOrderOfMessages", "[network][movement]")
{
    MovementSession session {0};
    session.Start();

    SECTION("OrdersThatArriveAtOnce")
    {
        session.StallWatcherLink();
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 20));
        session.PumpFor(std::chrono::milliseconds {200});
        session.Click(ShiftHex(session.GetWalkerHex(), hdir::SouthWest, 10));
        session.PumpFor(std::chrono::milliseconds {200});
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {300});
        session.ReleaseDirection();
        mpos released_hex {session.GetWalkerHex()};
        session.PumpFor(std::chrono::milliseconds {100});
        session.ReleaseWatcherLink();
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == released_hex);
    }

    SECTION("ComingIntoSightOnTheWay")
    {
        session.RunOnServer([](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter> watcher) {
            auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
            server->MapMngr.TransferToMap(watcher, loc->GetMapByIndex(0), WATCHER_START_HEX, mdir {}, std::nullopt);
        });
        REQUIRE(session.PumpUntil([&]() { return !session.IsWatcherSeeing(); }));

        mpos clicked_hex {ShiftHex(WALKER_START_HEX, hdir::West, 35)};
        session.Click(clicked_hex);
        session.PumpFor(std::chrono::milliseconds {500});
        session.RunOnServer([](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter> watcher) { server->MapMngr.TransferToMap(watcher, server->EntityMngr.GetMap(walker->GetMapId()), WATCHER_START_HEX, mdir {}, std::nullopt); });
        REQUIRE(session.PumpUntil([&]() { return session.IsWatcherSeeing(); }));

        // The walker is met where it is by now, not where its walk began
        CHECK(session.GetWatcherPlace().Moving);
        session.CheckDrawnInStep(2);
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == clicked_hex);
    }

    SECTION("MovedOutOfSightOnTheMap")
    {
        constexpr mpos far_hex {45, 35};
        constexpr mpos middle_hex {35, 35};
        constexpr int32_t sight_range {22};
        ident_t bystander_id {};
        ident_t item_by_walker_id {};
        ident_t item_in_middle_id {};
        session.LimitSight(sight_range);
        session.RunOnServer([&](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
            auto map {server->EntityMngr.GetMap(walker->GetMapId())};
            FO_VERIFY_AND_THROW(map, "The walker stands on no map");
            auto bystander {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
            server->MapMngr.TransferToMap(bystander, map, middle_hex, mdir {}, std::nullopt);
            bystander_id = bystander->GetId();
            hstring item_pid {server->Hashes.to_hashed_string("UnitTestSharedItem")};
            item_by_walker_id = server->ItemMngr.CreateItemOnHex(map, WALKER_START_HEX, mdir {}, item_pid, nullptr)->GetId();
            item_in_middle_id = server->ItemMngr.CreateItemOnHex(map, middle_hex, mdir {}, item_pid, nullptr)->GetId();
        });

        auto has_critter {[&](ident_t cr_id) -> bool { return !!FindMapCritter(session.GetWatcherClient(), cr_id); }};
        auto has_item {[&](ident_t item_id) -> bool {
            auto map {session.GetWatcherClient()->GetCurMap()};
            return map && map->GetItem(item_id);
        }};
        auto move_watcher {[&](mpos hex) { session.RunOnServer([hex](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter> watcher) { server->MapMngr.TransferToMap(watcher, server->EntityMngr.GetMap(watcher->GetMapId()), hex, mdir {}, std::nullopt); }); }};
        REQUIRE(session.PumpUntil([&]() { return session.IsWatcherSeeing() && has_critter(bystander_id) && has_item(item_by_walker_id) && has_item(item_in_middle_id); }));

        mpos clicked_hex {ShiftHex(WALKER_START_HEX, hdir::West, 12)};
        session.Click(clicked_hex);
        session.PumpFor(std::chrono::milliseconds {200});
        move_watcher(far_hex);

        // Only what the new place does not show is gone
        CHECK(session.PumpUntil([&]() { return !session.IsWatcherSeeing() && !has_item(item_by_walker_id); }));
        CHECK(has_critter(bystander_id));
        CHECK(has_item(item_in_middle_id));

        move_watcher(WATCHER_START_HEX);
        REQUIRE(session.PumpUntil([&]() { return session.IsWatcherSeeing() && has_item(item_by_walker_id); }));
        CHECK(has_critter(bystander_id));
        CHECK(has_item(item_in_middle_id));
        session.RequireSameRestingPlace();
        CHECK(session.GetWalkerHex() == clicked_hex);
    }

    SECTION("ARiderStaysOnTheWalker")
    {
        ident_t rider_id {};
        session.RunOnServer([&rider_id](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
            auto rider {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
            server->MapMngr.TransferToMap(rider, server->EntityMngr.GetMap(walker->GetMapId()), walker->GetHex(), mdir {}, std::nullopt);
            rider->AttachToCritter(walker);
            rider_id = rider->GetId();
        });

        auto is_rider_with_walker {[&](ptr<ClientEngine> client) -> bool {
            auto walker {FindMapCritter(client, session.GetWalkerId())};
            auto rider {FindMapCritter(client, rider_id)};
            return walker && rider && rider->GetHex() == walker->GetHex();
        }};
        auto count_strays {[&](timespan duration) -> int32_t {
            int32_t strays {};
            nanotime deadline {nanotime::now() + duration};

            while (nanotime::now() < deadline) {
                session.PumpFor(std::chrono::milliseconds {5});
                strays += is_rider_with_walker(session.GetWalkerClient()) && is_rider_with_walker(session.GetWatcherClient()) ? 0 : 1;
            }

            return strays;
        }};

        REQUIRE(session.PumpUntil([&]() { return is_rider_with_walker(session.GetWalkerClient()) && is_rider_with_walker(session.GetWatcherClient()); }));
        session.Click(ShiftHex(WALKER_START_HEX, hdir::West, 20));
        CHECK(count_strays(std::chrono::milliseconds {300}) == 0);
        session.HoldDirection(hdir::SouthWest);
        CHECK(count_strays(std::chrono::milliseconds {300}) == 0);
        session.ReleaseDirection();
        session.RequireSameRestingPlace();
        CHECK(is_rider_with_walker(session.GetWalkerClient()));
        CHECK(is_rider_with_walker(session.GetWatcherClient()));
    }

    session.CheckEveryHexIsEntered();
    session.Finish();
}

// Whatever a player does with the keys and the mouse and however uneven the link is, the player's own screen is right
TEST_CASE("HonestPlayerIsNeverCorrected", "[network][movement]")
{
    MovementSession session {120};
    session.Start();

    SECTION("ShortTaps")
    {
        for (int32_t tap {0}; tap < 30; tap++) {
            session.HoldDirection(tap % 2 == 0 ? hdir::West : hdir::East);
            session.PumpFor(std::chrono::milliseconds {90});
            session.ReleaseDirection();
            session.PumpFor(std::chrono::milliseconds {70});
        }
    }

    SECTION("QuickClicks")
    {
        for (int32_t click {0}; click < 12; click++) {
            session.Click(ShiftHex(WALKER_START_HEX, hdir::West, click % 2 == 0 ? 22 : 7));
            session.PumpFor(std::chrono::milliseconds {150});
        }
    }

    SECTION("TurnsDuringALongStall")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {200});
        session.StallWalkerLink();

        for (hdir dir : {hdir::West, hdir::East, hdir::SouthWest}) {
            session.HoldDirection(dir);
            session.PumpFor(std::chrono::milliseconds {900});
        }

        session.ReleaseDirection();
        session.ReleaseWalkerLink();
    }

    mpos last_hex {session.GetWalkerHex()};
    WalkerPlace last_place {session.GetWalkerPlace()};
    session.RequireSameRestingPlace();

    if (!last_place.Moving) {
        CHECK(session.GetWalkerHex() == last_hex);
    }

    session.CheckUndisturbedWalk();
    session.Finish();
}

// How a held direction turns the player's keys into orders, read from what the client sends
TEST_CASE("HeldDirectionIsOrderedSparingly", "[network][movement]")
{
    MovementSession session {0};
    session.Start();
    auto& trace {session.GetTrace()};
    string any_order {strex("cr={}", session.GetWalkerId())};

    SECTION("SmallTurnsWaitAndTheLastOneCounts")
    {
        session.HoldDirection(mdir {270});
        session.PumpFor(std::chrono::milliseconds {200});
        trace.Clear();

        // Many small turns, like those of a stick, within one interval of re-planning
        for (int32_t angle : {272, 275, 279, 284}) {
            session.HoldDirection(mdir {angle});
            session.PumpFor(std::chrono::milliseconds {5});
        }

        session.PumpFor(std::chrono::milliseconds {250});
        vector<string> turns {trace.Find("dir_plan", "reason=turn")};
        REQUIRE_FALSE(turns.empty());
        CHECK(turns.size() <= 3);
        CHECK(ReadTraceField(turns.back(), "dir") == 284);
    }

    SECTION("ALargeTurnAndANewPaceLandAtOnce")
    {
        session.HoldDirection(mdir {270});
        session.PumpFor(std::chrono::milliseconds {40});
        trace.Clear();
        session.HoldDirection(mdir {180});
        session.PumpFor(std::chrono::milliseconds {5});
        CHECK(trace.Find("dir_plan", "dir=180").size() == 1);
        session.HoldDirection(mdir {180}, WALK_SPEED / 2);
        session.PumpFor(std::chrono::milliseconds {5});
        CHECK(trace.Find("dir_plan", strex("speed={}", WALK_SPEED / 2)).size() == 1);
    }

    SECTION("AClickEndsTheRenewals")
    {
        session.HoldDirection(hdir::West);
        session.PumpFor(std::chrono::milliseconds {600});
        CHECK_FALSE(trace.Find("lease_send", any_order).empty());
        session.Click(ShiftHex(session.GetWalkerHex(), hdir::SouthWest, 10));
        trace.Clear();
        session.PumpFor(std::chrono::milliseconds {400});
        CHECK(trace.Find("lease_send", any_order).empty());
        CHECK(trace.Find("dir_plan", any_order).empty());
    }

    SECTION("AWallIsNotStormed")
    {
        // The walker slides along the edge of the map into its corner and can go no further
        session.HoldDirection(hdir::East);
        REQUIRE(session.PumpUntil([&]() { return session.GetWalkerHex() == mpos {0, 49} && !session.GetWalkerPlace().Moving; }));
        session.PumpFor(std::chrono::milliseconds {200});
        trace.Clear();
        session.PumpFor(std::chrono::milliseconds {900});
        CHECK(session.GetWalkerHex() == mpos {0, 49});

        // The server has come to the end of the way too instead of waiting for a renewal just before it
        WalkerPlace server_place {session.GetServerPlace()};
        CHECK(server_place.Hex == session.GetWalkerHex());
        CHECK_FALSE(server_place.Moving);

        // The key is still held, so the way is looked for now and then, and nothing is ordered until there is one
        CHECK(trace.Find("move_send", any_order).empty());
        size_t vain_plans {trace.Find("dir_plan", "steps=0").size()};
        CHECK(vain_plans >= 2);
        CHECK(vain_plans <= 10);

        session.ReleaseDirection();
    }

    session.ReleaseDirection();
    session.RequireSameRestingPlace();
    session.CheckUndisturbedWalk();
    session.Finish();
}

// A way the game leads may draw the critter over an obstacle hexes away from its own hex, here over the edge of the map. The
// direction pressed at that moment still makes a plan the server takes for a straight one
TEST_CASE("DirectionPressedFarFromTheCrittersHexIsAccepted", "[network][movement]")
{
    constexpr mpos edge_hex {0, 25};
    constexpr msize map_size {50, 50};
    int32_t hexes_beyond {GENERATE(2, 3)};
    CAPTURE(hexes_beyond);

    MovementSession session {0};
    session.Start();
    session.RunOnServer([edge_hex](ptr<ServerEngine> server, ptr<Critter> walker, ptr<Critter>) {
        auto map {server->EntityMngr.GetMap(walker->GetMapId())};
        FO_VERIFY_AND_THROW(map, "The walker stands on no map");
        server->MapMngr.TransferToMap(walker, map, edge_hex, mdir {}, std::nullopt);
    });
    REQUIRE(session.PumpUntil([&]() { return session.GetWalkerHex() == edge_hex; }));

    ipos32 way_inside {GeometryHelper::GetHexOffset(edge_hex, ShiftHex(edge_hex, hdir::West, numeric_cast<size_t>(hexes_beyond)))};
    ipos16 beyond_offset {numeric_cast<int16_t>(-way_inside.x), numeric_cast<int16_t>(-way_inside.y)};
    size_t plans {0};

    for (int32_t angle {0}; angle < 360; angle += 5) {
        session.DrawWalkerAt(edge_hex, beyond_offset);
        session.HoldDirection(mdir {angle});
        session.PumpFor(std::chrono::milliseconds {1});
        REQUIRE(session.GetWalkerClient()->IsConnected());
        auto moving {FindMapCritter(session.GetWalkerClient(), session.GetWalkerId())->GetMoving()};

        if (moving) {
            CAPTURE(angle);
            vector<mdir> steps(moving->GetSteps().begin(), moving->GetSteps().end());
            vector<uint16_t> control_steps(moving->GetControlSteps().begin(), moving->GetControlSteps().end());
            CHECK_NOTHROW(ValidateInboundMovePlan(map_size, moving->GetStartHex(), steps, control_steps, 500));
            plans++;
        }

        session.LetGoOfDirection();
    }

    CHECK(plans >= 30);
    session.ReleaseDirection();
    session.RequireSameRestingPosition();
    CHECK(session.GetWalkerClient()->IsConnected());
    session.Finish();
}

TEST_CASE("RunIntoAWallEndsOnTheServerToo", "[network][movement]")
{
    MovementSession session {0};
    session.Start();

    // Away from the middle of the hex the player's way to the wall is longer or shorter than the server's
    hdir tap_dir {GENERATE(hdir::West, hdir::East)};
    session.HoldDirection(tap_dir);
    REQUIRE(session.PumpUntil([&]() { return session.GetWalkerPlace().Offset.x != 0; }));
    session.ReleaseDirection();
    session.RequireSameRestingPlace();
    CHECK(session.GetWalkerPlace().Offset.x != 0);

    // The wall leads the walker into the corner of the map
    session.HoldDirection(hdir::East);
    REQUIRE(session.PumpUntil([&]() { return session.GetWalkerHex() == mpos {0, 49} && !session.GetWalkerPlace().Moving; }));
    session.PumpFor(std::chrono::milliseconds {300});
    WalkerPlace server_place {session.GetServerPlace()};
    CHECK(server_place.Hex == session.GetWalkerHex());
    CHECK_FALSE(server_place.Moving);

    session.ReleaseDirection();
    session.RequireSameRestingPlace();
    session.CheckUndisturbedWalk();
    session.Finish();
}

// A critter walks while the server is behind with older work
TEST_CASE("RouteAPlayerSeesGoesAheadOfOlderWork", "[network][movement]")
{
    enum class Watching : uint8_t
    {
        FromTheStart,
        FromOnTheWay,
        BySwitchOnTheWay, // The player takes over a critter that stands in sight already
        ByMapViewOnTheWay,
        ByAreaViewOnTheWay,
        ByRefreshOnTheWay, // A map view already open starts to show the critter
        AfterAnEndedRoute, // The job of a route out of sight that a transfer has ended is still queued
        UntilOnTheWay,
        Never,
    };

    constexpr int32_t work_count {40};
    constexpr int32_t counted_step {5};
    Watching watching {GENERATE(Watching::FromTheStart, Watching::FromOnTheWay, Watching::BySwitchOnTheWay, Watching::ByMapViewOnTheWay, Watching::ByAreaViewOnTheWay, Watching::ByRefreshOnTheWay, Watching::AfterAnEndedRoute, Watching::UntilOnTheWay, Watching::Never)};
    CAPTURE(watching);
    bool seen_from_start {watching == Watching::FromTheStart || watching == Watching::AfterAnEndedRoute || watching == Watching::UntilOnTheWay};
    bool seen_at_last {watching != Watching::UntilOnTheWay && watching != Watching::Never};

    // Written by the server's worker, so they outlive the session
    std::atomic_int32_t finished_work {0};
    std::atomic_int32_t route_steps {0};
    std::atomic_int32_t work_before_step {0};

    MovementSession session {0};
    session.Start();

    session.RunOnServer([&](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter> watcher) {
        auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
        auto map {loc->GetMapByIndex(0)};
        auto home_map {server->EntityMngr.GetMap(watcher->GetMapId())};
        auto npc {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
        server->MapMngr.TransferToMap(npc, map, WALKER_START_HEX, mdir {}, std::nullopt);

        auto start_route {[&] { server->StartCritterMoving(npc, WALK_SPEED, vector<mdir>(20, mdir {hdir::West}), vector<uint16_t> {20}, ipos16 {}, nullptr); }};
        auto queue_work {[&] {
            for (int32_t i {0}; i < work_count; i++) {
                server->ScheduleDelayedCallback(timespan::zero, [&finished_work]() {
                    std::this_thread::sleep_for(std::chrono::milliseconds {20});
                    finished_work.fetch_add(1);
                });
            }
        }};

        nptr<Critter> seer {};

        if (watching == Watching::BySwitchOnTheWay) {
            seer = server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), true);
            seer->SetLookDistance(100);
            server->MapMngr.TransferToMap(seer, map, WATCHER_START_HEX, mdir {}, std::nullopt);
        }
        if (watching == Watching::AfterAnEndedRoute) {
            queue_work();
            start_route();
            server->MapMngr.TransferToMap(npc, map, WALKER_START_HEX, mdir {}, std::nullopt);
        }
        if (seen_from_start) {
            server->MapMngr.TransferToMap(watcher, map, WATCHER_START_HEX, mdir {}, std::nullopt);
        }

        Entity::EventCallbackData moved {};
        moved.Callback = [&finished_work, &route_steps, &work_before_step, npc_id = npc->GetId()](FuncCallData& call) {
            nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};

            if (entity.dyn_cast<Critter>()->GetId() == npc_id && route_steps.fetch_add(1) + 1 == counted_step) {
                work_before_step.store(finished_work.load());
            }

            return Entity::EventResult::ContinueChain;
        };
        moved.SubscriptionPtr = reinterpret_cast<uintptr_t>(&route_steps);
        server->OnCritterMoved.Subscribe(std::move(moved));

        start_route();
        FO_VERIFY_AND_THROW(npc->HasMovementObservers() == seen_from_start, "The route begins with the wrong watchers");

        if (watching != Watching::AfterAnEndedRoute) {
            queue_work();
        }

        ptr<Player> player {watcher->GetPlayer()};

        if (watching == Watching::FromOnTheWay) {
            server->MapMngr.TransferToMap(watcher, map, WATCHER_START_HEX, mdir {}, std::nullopt);
        }
        else if (watching == Watching::BySwitchOnTheWay) {
            server->SwitchPlayerCritter(player, seer);
        }
        else if (watching == Watching::ByMapViewOnTheWay || watching == Watching::ByAreaViewOnTheWay || watching == Watching::ByRefreshOnTheWay) {
            session.ShowCrittersOnMapViews(watching != Watching::ByRefreshOnTheWay);
            server->SwitchPlayerCritter(player, nullptr);
            player->SetViewMap(map, WALKER_START_HEX, watching == Watching::ByAreaViewOnTheWay ? 40 : 0);
            player->Send_LoadMap(map);
            server->MapMngr.ViewMap(player, map);
            player->Send_ViewMap();
            player->Send_PlaceToGameComplete();

            if (watching == Watching::ByRefreshOnTheWay) {
                FO_VERIFY_AND_THROW(!npc->HasMovementObservers(), "The view shows the critter too early");
                session.ShowCrittersOnMapViews(true);
                player->RefreshViewMapVisibility(map);
            }
        }
        else if (watching == Watching::UntilOnTheWay) {
            server->MapMngr.TransferToMap(watcher, home_map, WATCHER_START_HEX, mdir {}, std::nullopt);
        }

        FO_VERIFY_AND_THROW(npc->HasMovementObservers() == seen_at_last, "The route goes on with the wrong watchers");
    });

    REQUIRE(session.PumpUntil([&]() { return finished_work.load() == work_count && route_steps.load() >= counted_step; }));

    if (seen_at_last) {
        // Five steps take about a third of the time the older work does
        CHECK(work_before_step.load() < work_count * 3 / 4);
    }
    else {
        // What nobody sees leaves the older work its turn
        CHECK(work_before_step.load() >= work_count - 1);
    }

    session.Finish();
}

// A critter behind its plan by the whole way makes it up while other work waits for its turn
TEST_CASE("OverdueRouteNobodySeesTakesTurnsWithOtherWork", "[network][movement]")
{
    constexpr int32_t way_steps {20};
    bool seen {GENERATE(false, true)};
    CAPTURE(seen);

    // Written by the server's worker, so they outlive the session
    std::atomic_int32_t route_steps {0};
    std::atomic_int32_t finished_work {0};
    vector<int32_t> steps_before_work(numeric_cast<size_t>(way_steps));
    function<void()> work {};
    ident_t npc_id {};

    MovementSession session {0};
    session.Start();

    session.RunOnServer([&](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter> watcher) {
        auto loc {server->MapMngr.CreateLocation(server->Hashes.to_hashed_string("UnitTestSharedLocation"), vector<hstring> {server->Hashes.to_hashed_string("UnitTestSharedMap")})};
        auto map {loc->GetMapByIndex(0)};
        auto npc {server->CreateCritter(server->Hashes.to_hashed_string("UnitTestSharedCritter"), false)};
        npc_id = npc->GetId();
        server->MapMngr.TransferToMap(npc, map, WALKER_START_HEX, mdir {}, std::nullopt);

        if (seen) {
            server->MapMngr.TransferToMap(watcher, map, WATCHER_START_HEX, mdir {}, std::nullopt);
        }

        Entity::EventCallbackData moved {};
        moved.Callback = [&route_steps, npc_id](FuncCallData& call) {
            nptr<Entity> entity {*cast_from_void<Entity**>(call.ArgsData[0])};

            if (entity.dyn_cast<Critter>()->GetId() == npc_id) {
                route_steps.fetch_add(1);
            }

            return Entity::EventResult::ContinueChain;
        };
        moved.SubscriptionPtr = reinterpret_cast<uintptr_t>(&route_steps);
        server->OnCritterMoved.Subscribe(std::move(moved));

        // Every piece of work calls for the next one, which takes its place behind the route then
        work = [&, server]() mutable {
            int32_t work_index {finished_work.load()};
            steps_before_work[numeric_cast<size_t>(work_index)] = route_steps.load();

            if (work_index + 1 < way_steps) {
                server->ScheduleDelayedCallback(timespan::zero, [&work] { work(); });
            }

            finished_work.store(work_index + 1);
        };

        server->StartCritterMoving(npc, WALK_SPEED, vector<mdir>(numeric_cast<size_t>(way_steps), mdir {hdir::West}), vector<uint16_t> {numeric_cast<uint16_t>(way_steps)}, ipos16 {}, nullptr, std::chrono::minutes {1});
        FO_VERIFY_AND_THROW(npc->HasMovementObservers() == seen, "The route begins with the wrong watchers");
        server->ScheduleDelayedCallback(timespan::zero, [&work] { work(); });
    });

    REQUIRE(session.PumpUntil([&]() { return finished_work.load() == way_steps && route_steps.load() == way_steps; }));

    vector<int32_t> expected_steps(numeric_cast<size_t>(way_steps), way_steps);

    if (!seen) {
        std::iota(expected_steps.begin(), expected_steps.end(), 1);
    }

    CHECK(steps_before_work == expected_steps);

    mpos last_hex {};
    bool still_moving {};
    session.RunOnServer([&](ptr<ServerEngine> server, ptr<Critter>, ptr<Critter>) {
        auto npc {server->EntityMngr.GetCritter(npc_id)};
        FO_VERIFY_AND_THROW(npc, "The critter of the route is gone");
        last_hex = npc->GetHex();
        still_moving = npc->IsMoving();
    });
    CHECK(last_hex == ShiftHex(WALKER_START_HEX, hdir::West, numeric_cast<size_t>(way_steps)));
    CHECK_FALSE(still_moving);

    session.Finish();
}

FO_END_NAMESPACE
