// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "Test_ServerNetworkHelpers.h"

FO_BEGIN_NAMESPACE

using namespace ServerNetworkTests;

namespace
{
    // The ways out of the yard, where the camp brings its people
    enum class CritterWay : uint8_t
    {
        IntoBarn, // Another map of the same location
        IntoTown, // Another stored location
        IntoTent, // A location without a record
        ToGlobalMap,
        ToPlayer, // Stays on its hex, but the camp brings it no more
        OutOfMemory,
    };

    constexpr array<CritterWay, 6> ALL_WAYS {CritterWay::IntoBarn, CritterWay::IntoTown, CritterWay::IntoTent, CritterWay::ToGlobalMap, CritterWay::ToPlayer, CritterWay::OutOfMemory};

    // What another node hears about a critter
    constexpr auto CONTENT {OwnershipResult::Rejected};
    constexpr auto OWNED {OwnershipResult::OtherNode};
    constexpr auto GONE {OwnershipResult::NotFound};
    constexpr auto FREE {OwnershipResult::Granted};
    using Answers = vector<OwnershipResult>;

    // The settler is persistent on his own account and has a coin, the native only while his location is
    struct CampWorld
    {
        ident_t CampId {};
        ident_t YardId {};
        ident_t BarnId {};
        ident_t SquareId {}; // The map of the town
        ident_t SettlerId {};
        ident_t CoinId {};
        ident_t NativeId {};
    };

    // Made by an ordinary run of the node, so its next one claims the locations only
    auto MakeCampWorld(TestNetwork& network, string_view name) -> CampWorld
    {
        CampWorld world {};
        auto engine {network.Start(name)};

        RunCovered(engine, [&]() {
            hstring critter_pid {engine->Hashes.to_hashed_string("UnitTestRat")};
            world.CampId = CreateStoredLocation(engine, 2);
            auto camp_maps {FindLocation(engine, world.CampId)->GetMaps()};
            world.YardId = camp_maps.front()->GetId();
            world.BarnId = camp_maps.back()->GetId();
            world.SquareId = FindLocation(engine, CreateStoredLocation(engine))->GetMaps().front()->GetId();

            auto settler {engine->CrMngr.CreateCritterOnMap(critter_pid, nullptr, camp_maps.front(), mpos {20, 21}, mdir {})};
            world.SettlerId = settler->GetId();
            world.CoinId = engine->CrMngr.AddItemToCritter(settler, engine->ItemMngr.CreateItem(engine->Hashes.to_hashed_string("TestItem"), nullptr), false)->GetId();
            engine->EntityMngr.MakePersistent(settler, true, true);
            world.NativeId = engine->CrMngr.CreateCritterOnMap(critter_pid, nullptr, camp_maps.front(), mpos {24, 21}, mdir {})->GetId();
        });

        CHECK(network.FindOwnershipFaults() == "");
        network.Stop(name);
        return world;
    }

    // Lives in the memory of one server. Returns its map
    auto PitchTent(ptr<ServerEngine> engine) -> ident_t
    {
        return RunLocked(engine, [&]() { return CreateTestLocation(engine)->GetMaps().front()->GetId(); });
    }

    void Leave(ptr<ServerEngine> engine, const CampWorld& world, ident_t tent_id, ident_t cr_id, CritterWay way)
    {
        switch (way) {
        case CritterWay::IntoBarn:
            SendCritter(engine, cr_id, world.BarnId);
            break;
        case CritterWay::IntoTown:
            SendCritter(engine, cr_id, world.SquareId);
            break;
        case CritterWay::IntoTent:
            SendCritter(engine, cr_id, tent_id);
            break;
        case CritterWay::ToGlobalMap:
            SendCritter(engine, cr_id, {});
            break;
        case CritterWay::ToPlayer:
            FindCritter(engine, cr_id)->MarkIsForPlayer();
            break;
        case CritterWay::OutOfMemory:
            engine->UnloadCritter(FindCritter(engine, cr_id));
            break;
        }
    }

    void ComeBack(ptr<ServerEngine> engine, const CampWorld& world, ident_t cr_id, CritterWay way)
    {
        switch (way) {
        case CritterWay::ToPlayer:
            FindCritter(engine, cr_id)->UnmarkIsForPlayer();
            break;
        case CritterWay::OutOfMemory:
            (void)engine->LoadCritter(cr_id, false, FindMap(engine, world.YardId));
            break;
        default:
            SendCritter(engine, cr_id, world.YardId);
            break;
        }
    }

    // Where the way ends, zero for the global map
    auto GetEndOfWay(const CampWorld& world, ident_t tent_id, CritterWay way) -> ident_t
    {
        switch (way) {
        case CritterWay::IntoBarn:
            return world.BarnId;
        case CritterWay::IntoTown:
            return world.SquareId;
        case CritterWay::IntoTent:
            return tent_id;
        case CritterWay::ToPlayer:
            return world.YardId;
        default:
            return {};
        }
    }

    auto GetPlace(ptr<ServerEngine> engine, ident_t cr_id) -> ident_t
    {
        return RunCovered(engine, [&]() { return FindCritter(engine, cr_id)->GetMapId(); });
    }

    // Afterwards nobody in the camp has a claim of his own, whatever he has done before
    void ReloadCamp(ptr<ServerEngine> engine, const CampWorld& world)
    {
        UnloadLocation(engine, world.CampId);
        REQUIRE(WaitForRest(engine));
        REQUIRE(TryLoadLocation(engine, world.CampId) == OwnershipResult::Granted);
    }

    // Everything that a critter tells about its ways
    void CountWayEvents(ptr<ServerEngine> engine, std::atomic_int32_t& events)
    {
        auto count {[&events](FuncCallData&) {
            events++;
            return Entity::EventResult::ContinueChain;
        }};
        Subscribe(engine->OnMapCritterIn, count);
        Subscribe(engine->OnMapCritterOut, count);
        Subscribe(engine->OnOffMapCritterIn, count);
        Subscribe(engine->OnOffMapCritterOut, count);
        Subscribe(engine->OnCritterTransfer, count);
        Subscribe(engine->OnCritterUnload, count);
    }

    // Why nobody gets the claim of a critter
    enum class ClaimRefusal : uint8_t
    {
        OtherNode,
        BrokenRecord,
        LostRequest,
        LostAnswer,
        NoStorage,
    };

    void BeginRefusal(TestNetwork& network, string_view name, string_view other_name, ident_t cr_id, ClaimRefusal refusal)
    {
        auto lose_once {[&](DataBaseMemory::WriteFate fate) {
            network.SetWriteHook(name, [cr_id, fate, is_lost = safe_alloc::make_shared<std::atomic_bool>()](const_span<DataBaseWrite> writes) mutable {
                bool is_claim {std::ranges::any_of(writes, [cr_id](const DataBaseWrite& write) { return write.CollectionName.as_str() == PARTS_COLLECTION && write.RecordId == DataBaseKey {cr_id}; })};
                return is_claim && !is_lost->exchange(true) ? fate : DataBaseMemory::WriteFate::Apply;
            });
        }};

        switch (refusal) {
        case ClaimRefusal::OtherNode:
            network.PutRecord(PARTS_COLLECTION, cr_id, network.MakeClaim(other_name));
            break;
        case ClaimRefusal::BrokenRecord: {
            AnyData::Document doc {};
            doc.Assign("Node", int64_t {1});
            network.PutRecord(PARTS_COLLECTION, cr_id, doc);
            break;
        }
        case ClaimRefusal::LostRequest:
            lose_once(DataBaseMemory::WriteFate::Fail);
            break;
        case ClaimRefusal::LostAnswer:
            lose_once(DataBaseMemory::WriteFate::LoseAnswer);
            break;
        case ClaimRefusal::NoStorage:
            network.SetStorageAway(name, true);
            break;
        }
    }

    // Returns when the node has its storage again
    void EndRefusal(TestNetwork& network, string_view name, ident_t cr_id, ClaimRefusal refusal)
    {
        network.SetWriteHook(name, {});
        network.SetStorageAway(name, false);

        if (refusal == ClaimRefusal::OtherNode || refusal == ClaimRefusal::BrokenRecord) {
            network.EraseRecord(PARTS_COLLECTION, cr_id);
        }

        auto engine {network.GetEngine(name)};
        REQUIRE(WaitUntil([&engine]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
    }
}

// The other node asks for the critter before every change that a way makes, and it gets the critter at no moment. After the way
// the memory, the record, the lists and the claims tell the same. It makes no difference whether an earlier way has left a claim
TEST_CASE("CritterOnItsWayIsInOneNodeOnly")
{
    struct WayAnswers
    {
        CritterWay Way {};
        Answers Leaving {};
        Answers Returning {};
    };

    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    CampWorld world {MakeCampWorld(network, "Alpha")};
    auto engine {network.Start("Alpha")};
    auto other_engine {network.Start("Beta")};
    ident_t tent_id {PitchTent(engine)};

    auto follow {[&](ident_t cr_id, const function<void(ptr<ServerEngine>)>& step, const Answers& answers) {
        int32_t lost_moments {0};
        CHECK(AskForCritter(network, "Alpha", "Beta", cr_id, step, [&]() { lost_moments += network.IsCritterLost(cr_id) ? 1 : 0; }) == answers);
        CHECK(network.FindOwnershipFaults() == "");

        // Who has a record all the time is somewhere in the storage at every moment, so a crash loses nobody
        if (!vec_exists(answers, GONE)) {
            CHECK(lost_moments == 0);
        }
    }};

    vector<WayAnswers> settler_ways {
        {.Way = CritterWay::IntoBarn, .Leaving = {CONTENT, OWNED, CONTENT}, .Returning = {CONTENT, OWNED, CONTENT}},
        {.Way = CritterWay::IntoTown, .Leaving = {CONTENT, OWNED, CONTENT}, .Returning = {CONTENT, OWNED, CONTENT}},
        {.Way = CritterWay::IntoTent, .Leaving = {CONTENT, OWNED}, .Returning = {OWNED, CONTENT}},
        {.Way = CritterWay::ToGlobalMap, .Leaving = {CONTENT, OWNED}, .Returning = {OWNED, CONTENT}},
        {.Way = CritterWay::ToPlayer, .Leaving = {CONTENT, OWNED}, .Returning = {OWNED, CONTENT}},
    };

    for (bool has_claim : {false, true}) {
        for (const auto& way : settler_ways) {
            CAPTURE(has_claim, static_cast<int32_t>(way.Way));

            if (!has_claim) {
                ReloadCamp(engine, world);
            }

            CHECK(network.GetPartOwner(world.SettlerId) == (has_claim ? "Alpha" : ""));
            follow(world.SettlerId, [&](ptr<ServerEngine> alpha) { Leave(alpha, world, tent_id, world.SettlerId, way.Way); }, way.Leaving);
            CHECK(GetPlace(engine, world.SettlerId) == GetEndOfWay(world, tent_id, way.Way));
            CHECK(network.GetPartOwner(world.SettlerId) == "Alpha");
            follow(world.SettlerId, [&](ptr<ServerEngine> alpha) { ComeBack(alpha, world, world.SettlerId, way.Way); }, way.Returning);
            CHECK(GetPlace(engine, world.SettlerId) == world.YardId);
        }
    }

    // Who is persistent only because of his location has no record outside, and he can get one there. The tent makes its guests
    // persistent when it becomes a stored location, and it takes their records with its own
    auto leave {[&](CritterWay way) { return [&world, tent_id, way](ptr<ServerEngine> alpha) { Leave(alpha, world, tent_id, world.NativeId, way); }; }};
    auto come_back {[&](CritterWay way) { return [&world, way](ptr<ServerEngine> alpha) { ComeBack(alpha, world, world.NativeId, way); }; }};
    auto make_persistent {[&](ident_t cr_id) { return [cr_id](ptr<ServerEngine> alpha) { alpha->EntityMngr.MakePersistent(FindCritter(alpha, cr_id), true, true); }; }};
    auto store_tent {[&](bool is_stored) { return [tent_id, is_stored](ptr<ServerEngine> alpha) { alpha->EntityMngr.MakePersistent(FindMap(alpha, tent_id)->GetLocation().as_ptr(), is_stored, true); }; }};
    follow(world.NativeId, leave(CritterWay::IntoBarn), {CONTENT, GONE, CONTENT});
    follow(world.NativeId, come_back(CritterWay::IntoBarn), {CONTENT, GONE, CONTENT});
    follow(world.NativeId, leave(CritterWay::ToPlayer), {CONTENT, OWNED});
    follow(world.NativeId, come_back(CritterWay::ToPlayer), {OWNED, CONTENT});
    follow(world.NativeId, leave(CritterWay::ToGlobalMap), {CONTENT, GONE});
    follow(world.NativeId, make_persistent(world.NativeId), {GONE, OWNED});
    follow(world.NativeId, come_back(CritterWay::ToGlobalMap), {OWNED, CONTENT});
    follow(world.NativeId, [&](ptr<ServerEngine> alpha) { alpha->EntityMngr.ReleaseCritterExplicitPersistence(FindCritter(alpha, world.NativeId), FindMap(alpha, world.YardId)); }, {CONTENT});
    follow(world.NativeId, leave(CritterWay::IntoTent), {CONTENT, GONE});
    follow(world.NativeId, store_tent(true), {GONE, CONTENT});
    follow(world.NativeId, store_tent(false), {CONTENT, GONE});
    follow(world.NativeId, come_back(CritterWay::IntoTent), {GONE, CONTENT});

    follow(world.SettlerId, [&](ptr<ServerEngine> alpha) { SendCritter(alpha, world.SettlerId, tent_id); }, {CONTENT, OWNED});
    follow(world.SettlerId, store_tent(true), {OWNED, CONTENT});
    follow(world.SettlerId, store_tent(false), {CONTENT, GONE});
    follow(world.SettlerId, make_persistent(world.SettlerId), {GONE, OWNED});

    // The last way
    follow(world.SettlerId, [&](ptr<ServerEngine> alpha) { alpha->CrMngr.DestroyCritter(FindCritter(alpha, world.SettlerId)); }, {OWNED, GONE});
    follow(world.NativeId, [&](ptr<ServerEngine> alpha) { alpha->CrMngr.DestroyCritter(FindCritter(alpha, world.NativeId)); }, {CONTENT, GONE});
    CHECK(other_engine->EntityMngr.GetCrittersCount() == 0);

    network.Stop("Alpha");
    network.Stop("Beta");
    CHECK(network.IsNobodyLeft());
}

// A critter leaves the node alone, while its location stays. Nobody gets it before its last change is stored, and then the other
// node has it as it was, with everything in its hands
TEST_CASE("CritterMovesToTheOtherNodeOutOfItsLocation")
{
    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    BakerTests::OverrideSetting(network.GetSettings("Beta")->DataBase.CommitBatchSize, int32_t {1});
    CampWorld world {MakeCampWorld(network, "Alpha")};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};
    auto unload_with {[&](int32_t last_value) {
        return [&world, last_value](ptr<ServerEngine> engine) {
            auto settler {FindCritter(engine, world.SettlerId)};
            settler->SetScaleFactor(last_value);
            engine->UnloadCritter(settler);
        };
    }};

    CHECK(AskForCritter(network, "Alpha", "Beta", world.SettlerId, unload_with(11)) == Answers {CONTENT, OWNED, FREE});
    CHECK_FALSE(first->EntityMngr.GetCritter(world.SettlerId));
    CHECK(first->EntityMngr.GetCritter(world.NativeId));
    CHECK(GetScaleFactor(second, world.SettlerId) == 11);
    CHECK(second->EntityMngr.GetItem(world.CoinId));
    CHECK(GetPlace(second, world.SettlerId) == ident_t {});
    CHECK(network.FindOwnershipFaults() == "");

    CHECK(AskForCritter(network, "Beta", "Alpha", world.SettlerId, unload_with(12)) == Answers {OWNED, FREE});
    CHECK(GetScaleFactor(first, world.SettlerId) == 12);
    CHECK(first->EntityMngr.GetItem(world.CoinId));
    CHECK(network.FindOwnershipFaults() == "");
    RunCovered(first, [&]() { SendCritter(first, world.SettlerId, world.YardId); });
    CHECK(network.FindOwnershipFaults() == "");

    // Also when nobody has asked for it meanwhile it comes back, and to its hex in a build that stores positions
    mpos hex {RunCovered(first, [&]() { return FindCritter(first, world.SettlerId)->GetHex(); })};
    UnloadCritter(first, world.SettlerId);
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.SettlerId).empty());
    RunCovered(first, [&]() { ComeBack(first, world, world.SettlerId, CritterWay::OutOfMemory); });
    CHECK(GetPlace(first, world.SettlerId) == world.YardId);
    CHECK((FO_PERSISTENT_CRITTER_POSITION == 0 || RunCovered(first, [&]() { return FindCritter(first, world.SettlerId)->GetHex(); }) == hex));
    CHECK(network.FindOwnershipFaults() == "");

    // The next one gets him together with the camp again
    network.Stop("Alpha");
    CHECK(network.GetOwners().empty());
    CHECK(TryLoadCritter(second, world.SettlerId) == CONTENT);
    CHECK(TryLoadLocation(second, world.CampId) == OwnershipResult::Granted);
    CHECK(GetPlace(second, world.SettlerId) == world.YardId);
    CHECK(GetScaleFactor(second, world.SettlerId) == 12);
    CHECK(second->EntityMngr.GetItem(world.CoinId));
    CHECK(network.FindOwnershipFaults() == "");
}

// Everybody who leaves his location with his record needs a claim of his own first. Without it the way throws, and nothing at all
// has happened, neither in the memory nor in the storage nor in the scripts. As soon as nothing is in the way he goes
TEST_CASE("CritterStaysWhereItIsWhenItsClaimIsRefused")
{
    auto refusal {GENERATE(ClaimRefusal::OtherNode, ClaimRefusal::BrokenRecord, ClaimRefusal::LostRequest, ClaimRefusal::LostAnswer, ClaimRefusal::NoStorage)};
    CAPTURE(static_cast<int32_t>(refusal));

    std::atomic_int32_t events {};
    TestNetwork network {};
    CampWorld world {MakeCampWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&events](ptr<ServerEngine> engine) { CountWayEvents(engine, events); });
    auto engine {network.Start("Alpha")};
    network.Start("Beta");
    ident_t tent_id {PitchTent(engine)};

    for (CritterWay way : ALL_WAYS) {
        for (ident_t cr_id : {world.SettlerId, world.NativeId}) {
            CAPTURE(static_cast<int32_t>(way), cr_id == world.SettlerId);
            auto leave {[&]() { RunCovered(engine, [&]() { Leave(engine, world, tent_id, cr_id, way); }); }};

            // The native leaves his record behind and needs nothing, except when he goes with it
            bool needs_claim {cr_id == world.SettlerId || way == CritterWay::ToPlayer || way == CritterWay::OutOfMemory};

            if (!needs_claim) {
                continue;
            }

            ReloadCamp(engine, world);
            map<ident_t, string> entities {DescribeEntities(engine)};
            map<string, string> records {network.GetWorldRecords()};
            BeginRefusal(network, "Alpha", "Beta", cr_id, refusal);
            events = 0;

            CHECK_THROWS_WITH(leave(), Catch::Matchers::ContainsSubstring("Critter can't leave its location, its claim is refused"));
            CHECK(events == 0);
            CHECK(DescribeEntities(engine) == entities);

            EndRefusal(network, "Alpha", cr_id, refusal);
            CHECK(network.GetWorldRecords() == records);
            CHECK(network.FindOwnershipFaults() == "");

            leave();
            CHECK(network.FindOwnershipFaults() == "");
            RunCovered(engine, [&]() { ComeBack(engine, world, cr_id, way); });

            // Unloading has made him persistent on his own account
            if (cr_id == world.NativeId && way == CritterWay::OutOfMemory) {
                RunCovered(engine, [&]() { engine->EntityMngr.ReleaseCritterExplicitPersistence(FindCritter(engine, cr_id), FindMap(engine, world.YardId)); });
            }

            CHECK(network.FindOwnershipFaults() == "");
        }
    }
}

// Who has lost his record outside of his location gets a new one only with a claim, because an old one may still be there. When
// it is refused, he stays without a record as he was, and so does everybody around him
TEST_CASE("CritterStaysTemporaryWhenItsClaimIsRefused")
{
    auto refusal {GENERATE(ClaimRefusal::OtherNode, ClaimRefusal::NoStorage)};
    int32_t step_number {GENERATE(0, 1, 2)};
    CAPTURE(static_cast<int32_t>(refusal), step_number);

    std::atomic_int32_t events {};
    TestNetwork network {};
    CampWorld world {MakeCampWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&events](ptr<ServerEngine> engine) { CountWayEvents(engine, events); });
    auto engine {network.Start("Alpha")};
    network.Start("Beta");
    ident_t tent_id {PitchTent(engine)};
    ident_t guest_id {};

    RunCovered(engine, [&]() {
        guest_id = engine->CrMngr.CreateCritterOnMap(engine->Hashes.to_hashed_string("UnitTestRat"), nullptr, FindMap(engine, tent_id), mpos {20, 21}, mdir {})->GetId();
        SendCritter(engine, world.NativeId, step_number == 2 ? tent_id : ident_t {});

        // The critter of a player is a part of its own on every map
        if (step_number != 0) {
            FindCritter(engine, world.NativeId)->MarkIsForPlayer();
        }
    });
    auto step {[&]() {
        RunCovered(engine, [&]() {
            switch (step_number) {
            case 0:
                engine->EntityMngr.MakePersistent(FindCritter(engine, world.NativeId), true, true);
                break;
            case 1:
                SendCritter(engine, world.NativeId, world.YardId);
                break;
            default:
                engine->EntityMngr.MakePersistent(FindMap(engine, tent_id)->GetLocation().as_ptr(), true, true);
                break;
            }
        });
    }};

    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetRecord("Critters", world.NativeId).Empty());
    map<ident_t, string> entities {DescribeEntities(engine)};
    map<string, string> records {network.GetWorldRecords()};
    BeginRefusal(network, "Alpha", "Beta", world.NativeId, refusal);
    events = 0;

    CHECK_THROWS_WITH(step(), Catch::Matchers::ContainsSubstring("its claim is refused"));
    CHECK(events == 0);
    CHECK(DescribeEntities(engine) == entities);

    EndRefusal(network, "Alpha", world.NativeId, refusal);
    CHECK(network.GetWorldRecords() == records);
    CHECK(network.FindOwnershipFaults() == "");

    step();
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(network.GetPartOwner(world.NativeId) == "Alpha");
    CHECK_FALSE(network.GetRecord("Critters", world.NativeId).Empty());
    CHECK(network.GetRecord("Critters", guest_id).Empty() == (step_number != 2));
}

// Only a stored location brings anybody back. A map with a record in a location without one does not, so whoever goes there needs
// a claim of his own like everybody else who leaves his location, also when he gets a new record there
TEST_CASE("StoredMapOfATemporaryLocationBringsNobody")
{
    std::atomic_int32_t events {};
    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    CampWorld world {MakeCampWorld(network, "Alpha")};
    network.SetPreparer("Alpha", [&events](ptr<ServerEngine> engine) { CountWayEvents(engine, events); });
    auto engine {network.Start("Alpha")};
    auto other_engine {network.Start("Beta")};
    ident_t tent_id {PitchTent(engine)};
    RunCovered(engine, [&]() {
        network.SetUnowned(FindMap(engine, tent_id)->GetLocation()->GetId());
        engine->EntityMngr.MakePersistent(FindMap(engine, tent_id), true, true);
    });
    CHECK(network.FindOwnershipFaults() == "");

    for (ident_t cr_id : {world.SettlerId, world.NativeId}) {
        CAPTURE(cr_id == world.SettlerId);
        auto leave {[&, cr_id](ptr<ServerEngine> alpha) { SendCritter(alpha, cr_id, tent_id); }};
        map<ident_t, string> entities {DescribeEntities(engine)};
        map<string, string> records {network.GetWorldRecords()};
        BeginRefusal(network, "Alpha", "Beta", cr_id, ClaimRefusal::OtherNode);
        events = 0;

        CHECK_THROWS_WITH(RunCovered(engine, [&]() { leave(engine); }), Catch::Matchers::ContainsSubstring("its claim is refused"));
        CHECK(events == 0);
        CHECK(DescribeEntities(engine) == entities);

        EndRefusal(network, "Alpha", cr_id, ClaimRefusal::OtherNode);
        CHECK(network.GetWorldRecords() == records);

        CHECK(AskForCritter(network, "Alpha", "Beta", cr_id, leave) == (cr_id == world.SettlerId ? Answers {CONTENT, OWNED} : Answers {CONTENT, GONE, OWNED}));
        CHECK(network.GetPartOwner(cr_id) == "Alpha");
        CHECK(network.FindOwnershipFaults() == "");
    }

    // The tent ends with the server, and its guests come alone
    network.Stop("Alpha");
    CHECK(network.GetOwners().empty());

    for (ident_t cr_id : {world.SettlerId, world.NativeId}) {
        CHECK(TryLoadCritter(other_engine, cr_id) == OwnershipResult::Granted);
        CHECK(GetPlace(other_engine, cr_id) == ident_t {});
    }

    CHECK(network.FindOwnershipFaults() == "");
}

// The other way round it is the same. A map that has lost its record goes with its stored location and brings nobody back, so
// whoever keeps a record there comes alone
TEST_CASE("TemporaryMapOfAStoredLocationBringsNobody")
{
    TestNetwork network {};
    BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
    CampWorld world {MakeCampWorld(network, "Alpha")};
    auto engine {network.Start("Alpha")};
    auto other_engine {network.Start("Beta")};

    auto follow {[&](ident_t cr_id, const function<void(ptr<ServerEngine>)>& step, const Answers& answers) {
        CHECK(AskForCritter(network, "Alpha", "Beta", cr_id, step) == answers);
        CHECK(network.FindOwnershipFaults() == "");
    }};
    auto send {[](ident_t cr_id, ident_t map_id) { return [cr_id, map_id](ptr<ServerEngine> alpha) { SendCritter(alpha, cr_id, map_id); }; }};
    auto store_barn {[&](bool is_stored) { return [&world, is_stored](ptr<ServerEngine> alpha) { alpha->EntityMngr.MakePersistent(FindMap(alpha, world.BarnId), is_stored, true); }; }};

    follow(world.SettlerId, store_barn(false), {CONTENT});
    follow(world.SettlerId, send(world.SettlerId, world.BarnId), {CONTENT, OWNED});
    follow(world.NativeId, send(world.NativeId, world.BarnId), {CONTENT, GONE});
    follow(world.NativeId, [&](ptr<ServerEngine> alpha) { alpha->EntityMngr.MakePersistent(FindCritter(alpha, world.NativeId), true, true); }, {GONE, OWNED});

    // With its record the barn brings both of them again
    follow(world.SettlerId, store_barn(true), {OWNED, CONTENT});
    CHECK(TryLoadCritter(other_engine, world.NativeId) == CONTENT);

    for (ident_t cr_id : {world.SettlerId, world.NativeId}) {
        follow(cr_id, send(cr_id, world.YardId), {CONTENT, OWNED, CONTENT});
    }

    follow(world.SettlerId, store_barn(false), {CONTENT});
    follow(world.SettlerId, send(world.SettlerId, world.BarnId), {CONTENT, OWNED});
    UnloadLocation(engine, world.CampId);
    CHECK(network.FindOwnershipFaults() == "");

    CHECK(TryLoadCritter(other_engine, world.SettlerId) == FREE);
    CHECK(TryLoadCritter(other_engine, world.NativeId) == CONTENT);
    CHECK(TryLoadLocation(other_engine, world.CampId) == FREE);
    CHECK(GetPlace(other_engine, world.NativeId) == world.YardId);
    CHECK_FALSE(other_engine->EntityMngr.GetMap(world.BarnId));
    CHECK(network.FindOwnershipFaults() == "");
}

namespace
{
    // What happens to one change of a way
    enum class WayTrouble : uint8_t
    {
        Death, // The process is gone before the change
        LostRequest, // The storage is away for a moment
        LostAnswer,
        NoStorage, // It is away until the process ends
        LostAnswerAndStorage,
    };

    constexpr array<WayTrouble, 5> ALL_TROUBLES {WayTrouble::Death, WayTrouble::LostRequest, WayTrouble::LostAnswer, WayTrouble::NoStorage, WayTrouble::LostAnswerAndStorage};

    // Every way of the settler meets every trouble at every change that it makes, and then the node starts again. Only one of
    // `step` cases is tried
    void CheckTroublesOfTheWays(int32_t step)
    {
        TestNetwork network {};
        BakerTests::OverrideSetting(network.GetSettings("Alpha")->DataBase.CommitBatchSize, int32_t {1});
        CampWorld world {MakeCampWorld(network, "Alpha")};
        auto engine {network.Start("Alpha")};
        auto other_engine {network.Start("Beta")};
        int32_t case_number {};
        int32_t last_value {};

        // Numbers the changes of the world from here on. A reconnection and the values of the server itself have no number
        auto count_changes {[&network](copyable_function<DataBaseMemory::WriteFate(int32_t)> decide) {
            network.SetWriteHook("Alpha", [number = safe_alloc::make_shared<std::atomic_int32_t>(), decide = std::move(decide)](const_span<DataBaseWrite> writes) mutable {
                bool is_counted {std::ranges::any_of(writes, [](const DataBaseWrite& write) { return write.CollectionName.as_str() != "NetworkNodeValues" && write.CollectionName.as_str() != "NetworkCounters"; })};
                return decide(is_counted ? ++*number : 0);
            });
        }};
        auto bring_home {[&]() {
            if (GetPlace(engine, world.SettlerId) != world.YardId) {
                RunCovered(engine, [&]() { SendCritter(engine, world.SettlerId, world.YardId); });
            }

            ReloadCamp(engine, world);
            CHECK(network.FindOwnershipFaults() == "");
        }};

        for (CritterWay way : ALL_WAYS) {
            std::atomic_int32_t changes {};
            count_changes([&changes](int32_t number) {
                changes = std::max(changes.load(), number);
                return DataBaseMemory::WriteFate::Apply;
            });
            ident_t first_tent_id {PitchTent(engine)};
            RunCovered(engine, [&]() { Leave(engine, world, first_tent_id, world.SettlerId, way); });
            REQUIRE(WaitForRest(engine));
            network.SetWriteHook("Alpha", {});

            // The claim, the placement and the list of the yard
            CHECK(changes >= 3);

            if (way == CritterWay::OutOfMemory) {
                REQUIRE(TryLoadCritter(engine, world.SettlerId) == OwnershipResult::Granted);
            }
            else if (way == CritterWay::ToPlayer) {
                RunCovered(engine, [&]() { ComeBack(engine, world, world.SettlerId, way); });
            }

            bring_home();

            for (WayTrouble trouble : ALL_TROUBLES) {
                for (int32_t number {1}; number <= changes; number++) {
                    if (case_number++ % step != 0) {
                        continue;
                    }

                    CAPTURE(static_cast<int32_t>(way), static_cast<int32_t>(trouble), number);
                    ident_t tent_id {PitchTent(engine)};
                    SetScaleFactor(engine, world.SettlerId, ++last_value);
                    REQUIRE(WaitForRest(engine));

                    count_changes([&network, trouble, number](int32_t current_number) {
                        bool is_met {current_number == number};
                        bool is_after {current_number > number || current_number == 0};

                        switch (trouble) {
                        case WayTrouble::Death:
                            if (is_met) {
                                network.MarkDead("Alpha");
                            }

                            return is_met ? DataBaseMemory::WriteFate::Vanish : DataBaseMemory::WriteFate::Apply;
                        case WayTrouble::LostRequest:
                            return is_met ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply;
                        case WayTrouble::LostAnswer:
                            return is_met ? DataBaseMemory::WriteFate::LoseAnswer : DataBaseMemory::WriteFate::Apply;
                        case WayTrouble::NoStorage:
                            return is_met || is_after ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply;
                        case WayTrouble::LostAnswerAndStorage:
                            return is_met ? DataBaseMemory::WriteFate::LoseAnswer : is_after ? DataBaseMemory::WriteFate::Fail : DataBaseMemory::WriteFate::Apply;
                        }

                        FO_UNREACHABLE_PLACE();
                    });

                    bool is_gone {true};

                    try {
                        RunCovered(engine, [&]() { Leave(engine, world, tent_id, world.SettlerId, way); });
                    }
                    catch (const EntityManagerException& ex) {
                        CHECK(ex.message() == "Critter can't leave its location, its claim is refused");
                        is_gone = false;
                    }

                    // The claim is the first change, and nothing but its trouble keeps the settler at home
                    CHECK(is_gone == (number != 1 || trouble == WayTrouble::Death));

                    if (trouble == WayTrouble::Death) {
                        REQUIRE(engine->DbStorage.WaitCommitChanges());
                        auto answer {TryLoadCritter(other_engine, world.SettlerId)};
                        CHECK((answer == CONTENT || answer == OWNED));
                        network.Kill("Alpha");
                    }
                    else {
                        if (trouble == WayTrouble::LostRequest || trouble == WayTrouble::LostAnswer) {
                            REQUIRE(WaitUntil([&engine]() { return engine->DbStorage.InValidState() && WaitForRest(engine); }));
                            CHECK(network.FindOwnershipFaults() == "");
                        }

                        network.Stop("Alpha");
                    }

                    network.SetWriteHook("Alpha", {});
                    engine = network.Start("Alpha");
                    CHECK(network.FindOwnershipFaults() == "");

                    // He is there once: a stored location has brought him, or he comes alone
                    bool is_brought {!!engine->EntityMngr.GetCritter(world.SettlerId)};
                    CHECK(TryLoadCritter(engine, world.SettlerId) == (is_brought ? OwnershipResult::AlreadyLoaded : OwnershipResult::Granted));
                    ident_t place {is_brought ? GetPlace(engine, world.SettlerId) : ident_t {}};
                    ident_t end_place {way == CritterWay::IntoBarn || way == CritterWay::IntoTown ? GetEndOfWay(world, tent_id, way) : ident_t {}};

                    if (trouble == WayTrouble::Death) {
                        CHECK((place == world.YardId || place == end_place || !place));
                    }
                    else {
                        CHECK(place == (is_gone ? end_place : world.YardId));
                    }

                    CHECK(GetScaleFactor(engine, world.SettlerId) == last_value);
                    CHECK(engine->EntityMngr.GetItem(world.CoinId));
                    CHECK(engine->EntityMngr.GetCritter(world.NativeId));
                    CHECK(network.FindOwnershipFaults() == "");
                    bring_home();
                }
            }
        }
    }
}

// The settler is somewhere at every moment, in one place, with everything he has. So neither a crash nor a storage that is away
// at any change of his way loses him or makes two of him
TEST_CASE("SettlerSurvivesEveryTroubleOnHisWays")
{
    CheckTroublesOfTheWays(11);
}

TEST_CASE("SettlerSurvivesEveryTroubleOnHisWaysAtEveryChange", "[.]")
{
    CheckTroublesOfTheWays(1);
}

// A job has read that the settler is free, but until its claim is made he comes back into the camp by way of the other node. The
// claim is the job's own and goes back when it has read him again, so he can neither leave with it nor give it back
TEST_CASE("CritterNeverLeavesWithTheClaimOfAnotherJob")
{
    enum class Moment : uint8_t
    {
        BeforeTheSecondLook,
        AfterTheSecondLook,
        OnTheOtherNode, // Before the second look the camp goes to the other node once more
    };

    auto moment {GENERATE(Moment::BeforeTheSecondLook, Moment::AfterTheSecondLook, Moment::OnTheOtherNode)};
    CAPTURE(moment);

    TestNetwork network {};
    CampWorld world {MakeCampWorld(network, "Alpha")};
    auto first {network.Start("Alpha")};
    auto second {network.Start("Beta")};

    // Returns false when it is refused
    auto leave {[&world](ptr<ServerEngine> engine) -> bool {
        try {
            RunCovered(engine, [&]() { SendCritter(engine, world.SettlerId, {}); });
            return true;
        }
        catch (const EntityManagerException&) {
            return false;
        }
    }};

    // He is free, and the camp is on the second node
    UnloadCritter(first, world.SettlerId);
    UnloadLocation(first, world.CampId);
    REQUIRE(WaitForRest(first));
    REQUIRE(TryLoadLocation(second, world.CampId) == OwnershipResult::Granted);

    StorageGate claim_gate {};
    claim_gate.HoldWrite(network, "Alpha", [settler_id = world.SettlerId](const DataBaseWrite& write) { return write.CollectionName.as_str() == PARTS_COLLECTION && write.RecordId == DataBaseKey {settler_id} && write.Type == DataBaseChangeType::Insert; });
    auto late_job {std::async(std::launch::async, [&]() { return TryLoadCritter(first, world.SettlerId); })};
    auto let_job_go {scope_exit([&claim_gate]() noexcept { claim_gate.Open(); })};
    REQUIRE(claim_gate.WaitForArrival());

    // He goes home, and the camp comes back with him
    REQUIRE(TryLoadCritter(second, world.SettlerId) == OwnershipResult::Granted);
    RunCovered(second, [&]() { SendCritter(second, world.SettlerId, world.YardId); });
    UnloadLocation(second, world.CampId);
    REQUIRE(WaitForRest(second));
    REQUIRE(TryLoadLocation(first, world.CampId) == OwnershipResult::Granted);

    if (moment == Moment::AfterTheSecondLook) {
        LogGate gate {"comes back with its location only"};
        claim_gate.Open();
        REQUIRE(gate.WaitForMessage());
        CHECK_FALSE(leave(first));
    }
    else {
        StorageGate look_gate {};
        look_gate.HoldRead(network, "Alpha", "Critters", world.SettlerId);
        claim_gate.Open();
        REQUIRE(look_gate.WaitForArrival());

        if (moment == Moment::OnTheOtherNode) {
            UnloadLocation(first, world.CampId);
            REQUIRE(WaitForRest(first));
            REQUIRE(TryLoadLocation(second, world.CampId) == OwnershipResult::Granted);
            CHECK_FALSE(leave(second));
        }
        else {
            bool has_left {leave(first)};
            CHECK_FALSE(has_left);

            // Out of the memory at once, so the job would find him free again
            if (has_left) {
                UnloadCritter(first, world.SettlerId);
            }
        }
    }

    // He is here already, or comes with his location only
    auto late_answer {late_job.get()};
    CHECK((late_answer == OwnershipResult::AlreadyLoaded || late_answer == CONTENT));
    REQUIRE(network.FindOwnershipFaults() == "");

    // Now nobody is in his way
    auto home {moment == Moment::OnTheOtherNode ? second : first};
    REQUIRE(leave(home));
    CHECK(network.FindOwnershipFaults() == "");
    CHECK(TryLoadCritter(moment == Moment::OnTheOtherNode ? first : second, world.SettlerId) == OWNED);
}

FO_END_NAMESPACE
