// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "DataSerialization.h"
#include "EngineBase.h"
#include "FileSystem.h"
#include "ImGuiStuff.h"
#include "MetadataRegistration.h"
#include "SpriteResource.h"

FO_BEGIN_NAMESPACE

auto Common_Game_DivRem(ptr<BaseEngine> engine, int32_t dividend, int32_t divisor, int32_t& remainder) -> int32_t;
auto Common_Game_RotateDirAngle(ptr<BaseEngine> engine, mdir dir, bool clockwise, int16_t step) -> mdir;

class FramePumpTestBackend final : public ScriptSystemBackend
{
public:
    explicit FramePumpTestBackend(function<void()> callback) :
        _callback {std::move(callback)}
    {
    }

    void Process() override { _callback(); }

private:
    function<void()> _callback;
};

class FramePumpTestEngine final : public BaseEngine
{
public:
    FramePumpTestEngine(ptr<GlobalSettings> settings, EngineSideKind side) :
        BaseEngine(settings, FileSystem {}, [this, side] {
            if (side == EngineSideKind::ServerSide) {
                RegisterServerStubMetadata(this, nullptr);
            }
            else if (side == EngineSideKind::ClientSide) {
                RegisterClientStubMetadata(this, nullptr);
            }
            else {
                RegisterMapperStubMetadata(this, nullptr);
            }
        })
    {
    }
};

TEST_CASE("EngineFramePumpsOnlyItsOwnScriptBackends")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();

    for (EngineSideKind side : {EngineSideKind::ServerSide, EngineSideKind::ClientSide, EngineSideKind::MapperSide}) {
        FramePumpTestEngine first {&settings, side};
        FramePumpTestEngine second {&settings, side};
        int32_t first_calls {0};
        int32_t second_calls {0};
        first.RegisterBackend(7, safe_alloc::make_unique<FramePumpTestBackend>([&] {
            first_calls++;
            CHECK(first.GetFrameTime() == first.GameTime.GetFrameTime());
        }));
        second.RegisterBackend(7, safe_alloc::make_unique<FramePumpTestBackend>([&] { second_calls++; }));

        first.FrameAdvance();
        CHECK(first_calls == 1);
        CHECK(second_calls == 0);
        second.FrameAdvance();
        CHECK(first_calls == 1);
        CHECK(second_calls == 1);

        first.ShutdownBackends();
        first.FrameAdvance();
        CHECK(first_calls == 1);
        second.FrameAdvance();
        CHECK(second_calls == 2);
    }
}

TEST_CASE("ScriptOverrunsAreBoundedAndEngineLocal")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FramePumpTestEngine first {&settings, EngineSideKind::ClientSide};
    FramePumpTestEngine second {&settings, EngineSideKind::ClientSide};
    first.RegisterScriptOverrun("Entry", timespan {std::chrono::milliseconds {120}}, timespan {std::chrono::milliseconds {5}});
    first.RegisterScriptOverrun("Entry", timespan {std::chrono::milliseconds {50}}, timespan {std::chrono::milliseconds {30}});
    CHECK(second.TakeScriptOverruns().empty());
    auto records {first.TakeScriptOverruns()};
    REQUIRE(records.size() == 1);
    CHECK(records[0].Entry == "Entry");
    CHECK(records[0].Count == 2);
    CHECK(records[0].MaxExecution == timespan {std::chrono::milliseconds {120}});
    CHECK(records[0].MaxLockWait == timespan {std::chrono::milliseconds {30}});
    CHECK(first.TakeScriptOverruns().empty());

    for (int32_t i {0}; i < 40; i++) {
        first.RegisterScriptOverrun(strex("Entry{}", i), timespan {std::chrono::milliseconds {i}}, {});
    }

    first.RegisterScriptOverrun("Entry0", timespan {std::chrono::milliseconds {200}}, {});
    records = first.TakeScriptOverruns();
    REQUIRE(records.size() == 32);
    CHECK(records[0].Count == 2);
    CHECK(records[0].MaxExecution == timespan {std::chrono::milliseconds {200}});
    CHECK(records.back().Entry == "Entry31");
    first.RegisterScriptOverrun("AfterDrain", {}, {});
    records = first.TakeScriptOverruns();
    REQUIRE(records.size() == 1);
    CHECK(records[0].Entry == "AfterDrain");
    CHECK(records[0].Count == 1);
}

TEST_CASE("ScriptOverrunLogReportsFirstAndSummarisesRepeats")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FramePumpTestEngine engine {&settings, EngineSideKind::ClientSide};

    // A callback receives what every thread logs, with the time stamp of the file line, so the test keeps the
    // overrun reports of its own entry
    vector<string> lines {};
    string_view callback_key {"script-overrun-log-test"};
    logging::set_callback(callback_key, [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        if (message.find("Entry (") != string_view::npos) {
            lines.emplace_back(message);
        }
    });
    auto restore_logger {scope_exit([callback_key]() noexcept { logging::set_callback(callback_key, {}); })};
    auto is_line = [&lines](size_t index, string_view expected) {
        string_view text {lines[index]};

        return text.length() > expected.length() && text.back() == '\n' && text.substr(text.length() - expected.length() - 1, expected.length()) == expected;
    };

    timespan report_time {std::chrono::milliseconds {50}};
    timespan first_execution {std::chrono::milliseconds {120}};
    timespan first_lock_wait {std::chrono::milliseconds {5}};
    timespan worst_execution {std::chrono::milliseconds {200}};
    timespan worst_lock_wait {std::chrono::milliseconds {90}};
    timespan worst_total {std::chrono::milliseconds {280}};

    // Wall time alone must not trigger either threshold
    timespan below {std::chrono::milliseconds {40}};
    engine.ReportScriptOverrun("Entry", below, below, below + below, report_time);
    CHECK(engine.TakeScriptOverruns().empty());
    CHECK(lines.empty());

    // Only the first overrun of an entry is a line of its own, one per kind
    engine.ReportScriptOverrun("Entry", first_execution, first_lock_wait, first_execution + first_lock_wait, report_time);
    engine.ReportScriptOverrun("Entry", worst_execution, timespan {std::chrono::milliseconds {80}}, worst_total, report_time);
    engine.ReportScriptOverrun("Entry", timespan {std::chrono::milliseconds {10}}, worst_lock_wait, timespan {std::chrono::milliseconds {100}}, report_time);

    REQUIRE(lines.size() == 1);
    CHECK(is_line(0, strex(strex::safe_format, "Script execution overrun: Entry (execution: {}, lock wait: {}, total: {})", first_execution, first_lock_wait, first_execution + first_lock_wait).str()));

    // The buffer reported onwards still counts every overrun
    auto records {engine.TakeScriptOverruns()};
    REQUIRE(records.size() == 1);
    CHECK(records[0].Count == 3);

    engine.FlushScriptOverrunLog();

    REQUIRE(lines.size() == 2);
    CHECK(is_line(1, strex(strex::safe_format, "Script overrun repeats: Entry (repeats: {} in {} sec, execution overruns: {}, lock wait overruns: {}, execution: {}, lock wait: {}, total: {})", 2, 60, 1, 2, worst_execution, worst_lock_wait, worst_total).str()));

    // The window of an entry that keeps overrunning doubles, so its next summary waits two ticks
    timespan later_execution {std::chrono::milliseconds {60}};

    engine.ReportScriptOverrun("Entry", later_execution, {}, later_execution, report_time);
    engine.FlushScriptOverrunLog();
    CHECK(lines.size() == 2);

    engine.FlushScriptOverrunLog();
    REQUIRE(lines.size() == 3);
    CHECK(is_line(2, strex(strex::safe_format, "Script overrun repeats: Entry (repeats: {} in {} sec, execution overruns: {}, lock wait overruns: {}, execution: {}, lock wait: {}, total: {})", 1, 120, 1, 0, later_execution, timespan {}, later_execution).str()));

    // A window without repeats makes the next overrun of the entry a line of its own again
    engine.FlushScriptOverrunLog();
    CHECK(lines.size() == 3);

    engine.ReportScriptOverrun("Entry", later_execution, {}, later_execution, report_time);
    REQUIRE(lines.size() == 4);
    CHECK(is_line(3, strex(strex::safe_format, "Script execution overrun: Entry (execution: {}, lock wait: {}, total: {})", later_execution, timespan {}, later_execution).str()));
}

TEST_CASE("ScriptOverrunLogNamesCollectorPauses")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FramePumpTestEngine engine {&settings, EngineSideKind::ClientSide};
    vector<string> lines {};
    string_view callback_key {"script-overrun-gc-test"};
    logging::set_callback(callback_key, [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        if (message.find("PausedEntry (") != string_view::npos) {
            lines.emplace_back(message);
        }
    });
    auto restore_logger {scope_exit([callback_key]() noexcept { logging::set_callback(callback_key, {}); })};

    timespan report_time {std::chrono::milliseconds {50}};
    timespan execution {std::chrono::milliseconds {120}};
    timespan short_pause {std::chrono::milliseconds {30}};
    timespan long_pause {std::chrono::milliseconds {70}};

    engine.ReportScriptOverrun("PausedEntry", execution, {}, execution, report_time, short_pause);
    engine.ReportScriptOverrun("PausedEntry", execution, {}, execution, report_time, long_pause);
    engine.ReportScriptOverrun("PausedEntry", execution, {}, execution, report_time);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find(strex("total: {}, gc pause: {})", execution, short_pause).str()) != string::npos);

    // A summary keeps the longest pause of its window, and the next window starts without it
    engine.FlushScriptOverrunLog();
    REQUIRE(lines.size() == 2);
    CHECK(lines[1].find(strex("gc pause: {})", long_pause).str()) != string::npos);

    engine.ReportScriptOverrun("PausedEntry", execution, {}, execution, report_time);
    engine.FlushScriptOverrunLog();
    engine.FlushScriptOverrunLog();
    REQUIRE(lines.size() == 3);
    CHECK(lines[2].find("gc pause") == string::npos);

    // A pause can fall into the lock wait, whose line is then the only one of the entry
    engine.FlushScriptOverrunLog();
    engine.ReportScriptOverrun("PausedEntry", {}, execution, execution, report_time, short_pause);
    REQUIRE(lines.size() == 4);
    CHECK(lines[3].find("Script lock wait overrun") != string::npos);
    CHECK(lines[3].find(strex("total: {}, gc pause: {})", execution, short_pause).str()) != string::npos);
}

TEST_CASE("ScriptOverrunLogReusesQuietSlotsAndDrainsAtShutdown")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();

    vector<string> lines {};
    string_view callback_key {"script-overrun-drain-test"};
    logging::set_callback(callback_key, [&](logging::type, string_view message, nptr<const stack_trace::catched_data>) {
        if (message.find("DrainProbe (") != string_view::npos) {
            lines.emplace_back(message);
        }
    });
    auto restore_logger {scope_exit([callback_key]() noexcept { logging::set_callback(callback_key, {}); })};

    {
        FramePumpTestEngine engine {&settings, EngineSideKind::ServerSide};
        timespan threshold {std::chrono::milliseconds {50}};

        // Fill every slot with a one-off entry. A new entry must be compacted after the quiet tick
        for (int32_t i {0}; i < 256; i++) {
            engine.ReportScriptOverrun(strex("Quiet{}", i), threshold, {}, threshold, threshold);
        }

        engine.FlushScriptOverrunLog();
        engine.ReportScriptOverrun("DrainProbe", threshold, {}, threshold, threshold);
        engine.ReportScriptOverrun("DrainProbe", {}, threshold, threshold, threshold);
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find("Script execution overrun: DrainProbe") != string::npos);

        engine.FlushScriptOverrunLog();
        REQUIRE(lines.size() == 2);
        CHECK(lines[1].find("repeats: 1 in 60 sec, execution overruns: 0, lock wait overruns: 1") != string::npos);

        // A two-tick window is still pending when the engine stops
        engine.ReportScriptOverrun("DrainProbe", threshold, threshold, threshold + threshold, threshold);
        engine.FlushScriptOverrunLog();
        CHECK(lines.size() == 2);
    }

    REQUIRE(lines.size() == 3);
    CHECK(lines[2].find("Script overrun repeats: DrainProbe (repeats: 1 in ") != string::npos);
    CHECK(lines[2].find("sec, execution overruns: 1, lock wait overruns: 1") != string::npos);
}

TEST_CASE("CommonEvents")
{
    SECTION("DispatchAndManualUnsubscribe")
    {
        EventObserver<int32_t> observer {};
        EventDispatcher<int32_t> dispatch {&observer};
        EventUnsubscriber unsubscriber {};
        int32_t sum {0};

        unsubscriber += (observer += [&](int32_t value) { sum += value; });
        unsubscriber += (observer += [&](int32_t value) { sum += value * 10; });

        dispatch(2);
        CHECK(sum == 22);

        unsubscriber.Unsubscribe();
        dispatch(3);
        CHECK(sum == 22);

        unsubscriber.Unsubscribe();
        dispatch(4);
        CHECK(sum == 22);
    }

    SECTION("DestructorUnsubscribes")
    {
        EventObserver<int32_t> observer {};
        EventDispatcher<int32_t> dispatch {&observer};
        int32_t calls {0};

        {
            EventUnsubscriber unsubscriber {};
            unsubscriber += (observer += [&](int32_t value) { calls += value; });

            dispatch(5);
            CHECK(calls == 5);
        }

        dispatch(7);
        CHECK(calls == 5);
    }

    SECTION("MoveKeepsSubscriptionOwnership")
    {
        EventObserver<int32_t> observer {};
        EventDispatcher<int32_t> dispatch {&observer};
        int32_t calls {0};

        EventUnsubscriber original {};
        original += (observer += [&](int32_t value) { calls += value; });

        EventUnsubscriber moved {std::move(original)};

        dispatch(3);
        CHECK(calls == 3);

        moved.Unsubscribe();
        dispatch(8);
        CHECK(calls == 3);
    }

    SECTION("DispatchCopiesValueArgumentsForEverySubscriber")
    {
        EventObserver<string> observer {};
        EventDispatcher<string> dispatch {&observer};
        EventUnsubscriber unsubscriber {};
        vector<string> received {};

        unsubscriber += (observer += [&](string value) { received.emplace_back(std::move(value)); });
        unsubscriber += (observer += [&](string value) { received.emplace_back(std::move(value)); });

        dispatch(string {"payload"});

        REQUIRE(received.size() == 2);
        CHECK(received[0] == "payload");
        CHECK(received[1] == "payload");
    }
}

TEST_CASE("CommonUtilities")
{
    SECTION("PackagedBuildAccessorsAreConsistent")
    {
        GlobalSettings settings {false};
        settings.ApplyAutoSettings("SnapshotRuntime_Headless");
        CHECK(settings.Common.Packaged);
        CHECK(settings.GetPackagedRuntimeName() == "SnapshotRuntime_Headless");
        settings.ApplyAutoSettings({});
        CHECK_FALSE(settings.Common.Packaged);
        CHECK(settings.GetPackagedRuntimeName().empty());
    }
}

TEST_CASE("CommonScriptArithmetic")
{
    GlobalSettings settings {false};
    settings.SetupDefaultSettings();
    FramePumpTestEngine engine {&settings, EngineSideKind::ClientSide};

    SECTION("DivisionByZeroPreservesRemainder")
    {
        int32_t remainder {123};
        CHECK_THROWS_AS(Common_Game_DivRem(&engine, 7, 0, remainder), DivisionByZeroException);
        CHECK(remainder == 123);
    }

    SECTION("SignedDivisionOverflowPreservesRemainder")
    {
        int32_t remainder {123};
        CHECK_THROWS_AS(Common_Game_DivRem(&engine, std::numeric_limits<int32_t>::min(), -1, remainder), OverflowException);
        CHECK(remainder == 123);
    }

    SECTION("SignedDivisionRetainsTruncationAndRemainder")
    {
        int32_t remainder {0};
        CHECK(Common_Game_DivRem(&engine, -7, 3, remainder) == -2);
        CHECK(remainder == -1);
        CHECK(Common_Game_DivRem(&engine, 7, -3, remainder) == -2);
        CHECK(remainder == 1);
    }

    SECTION("RotationAcceptsEntireStepRange")
    {
        CHECK(Common_Game_RotateDirAngle(&engine, mdir {350}, true, std::numeric_limits<int16_t>::max()) == mdir {357});
        CHECK(Common_Game_RotateDirAngle(&engine, mdir {350}, false, std::numeric_limits<int16_t>::min()) == mdir {358});
        CHECK(Common_Game_RotateDirAngle(&engine, mdir {10}, true, -60) == mdir {310});
    }
}

TEST_CASE("CommonFrameBalancer")
{
    // One preempted loop on a loaded machine overruns any bound, while a balancer that really waits overruns every loop
    auto fastest_loop {[](FrameBalancer& balancer) {
        auto measure {[&balancer] {
            nanotime start {nanotime::now()};
            balancer.StartLoop();
            balancer.EndLoop();
            return nanotime::now() - start;
        }};

        timespan fastest {measure()};

        for (int32_t i {1}; i < 10; i++) {
            fastest = std::min(fastest, measure());
        }

        return fastest;
    }};

    SECTION("DisabledBalancerDoesNotWait")
    {
        FrameBalancer balancer {false, 100, 0};

        CHECK_FALSE(balancer.IsEnabled());
        CHECK(fastest_loop(balancer) < timespan {std::chrono::milliseconds {50}});
    }

    SECTION("ZeroSleepYieldsInsteadOfSleeping")
    {
        FrameBalancer balancer {true, 0, 0};

        CHECK(balancer.IsEnabled());
        CHECK(fastest_loop(balancer) < timespan {std::chrono::milliseconds {50}});
    }

    SECTION("PositiveSleepWaitsForTheRequestedTime")
    {
        FrameBalancer balancer {true, 5, 0};

        nanotime start {nanotime::now()};
        balancer.StartLoop();
        balancer.EndLoop();

        CHECK(nanotime::now() - start >= timespan {std::chrono::milliseconds {4}});
    }

    SECTION("FixedFpsBalancesTheIdleTime")
    {
        // The fixed-fps arm pads each loop up to the frame budget
        FrameBalancer balancer {true, -1, 200};

        nanotime start {nanotime::now()};

        for (int32_t i {0}; i < 3; i++) {
            balancer.StartLoop();
            balancer.EndLoop();
        }

        CHECK(nanotime::now() - start >= timespan {std::chrono::milliseconds {5}});
    }

    SECTION("FixedFpsCapsTheLoopWhenSleepYields")
    {
        // Sleep 0 is a plain uncapped default, and FixedFPS set beside it must still hold the loop to its budget
        FrameBalancer balancer {true, 0, 200};

        nanotime start {nanotime::now()};

        for (int32_t i {0}; i < 3; i++) {
            balancer.StartLoop();
            balancer.EndLoop();
        }

        CHECK(nanotime::now() - start >= timespan {std::chrono::milliseconds {10}});
    }

    SECTION("FixedFpsTakesPrecedenceOverPositiveSleep")
    {
        FrameBalancer balancer {true, 200, 1000};

        CHECK(fastest_loop(balancer) < timespan {std::chrono::milliseconds {100}});
    }

    SECTION("FixedFpsAppliesToTheNextLoop")
    {
        auto measure_loops {[](FrameBalancer& balancer) {
            nanotime start {nanotime::now()};

            for (int32_t i {0}; i < 3; i++) {
                balancer.StartLoop();
                balancer.EndLoop();
            }

            return nanotime::now() - start;
        }};

        // The loop starts unpaced, so the cap has to work even when nothing else enables the balancer
        FrameBalancer balancer {true, -1, 0};

        balancer.SetFixedFps(200);
        CHECK(measure_loops(balancer) >= timespan {std::chrono::milliseconds {10}});

        balancer.SetFixedFps(0);
        CHECK(fastest_loop(balancer) < timespan {std::chrono::milliseconds {5}});
    }

    SECTION("ChangedFixedFpsDropsTheTimeDebt")
    {
        FrameBalancer balancer {true, -1, 1000};

        balancer.StartLoop();
        std::this_thread::sleep_for(std::chrono::milliseconds {100});
        balancer.EndLoop();

        balancer.SetFixedFps(20);
        nanotime start {nanotime::now()};
        balancer.StartLoop();
        balancer.EndLoop();

        CHECK(nanotime::now() - start >= timespan {std::chrono::milliseconds {40}});
    }

    SECTION("DisabledBalancerIgnoresTheCap")
    {
        FrameBalancer balancer {false, -1, 0};

        balancer.SetFixedFps(10);

        CHECK(fastest_loop(balancer) < timespan {std::chrono::milliseconds {50}});
    }
}

TEST_CASE("SpriteDurationsRequireExactSerializedMilliseconds")
{
    CHECK(GetSpriteDurationMilliseconds(std::chrono::milliseconds {1}) == 1);
    CHECK(GetSpriteDurationMilliseconds(std::chrono::milliseconds {std::numeric_limits<uint32_t>::max()}) == std::numeric_limits<uint32_t>::max());
    CHECK_THROWS(GetSpriteDurationMilliseconds(timespan::zero));
    CHECK_THROWS(GetSpriteDurationMilliseconds(std::chrono::milliseconds {-1}));
    CHECK_THROWS(GetSpriteDurationMilliseconds(std::chrono::microseconds {1500}));
    CHECK_THROWS(GetSpriteDurationMilliseconds(std::chrono::nanoseconds {1}));
    CHECK_THROWS(GetSpriteDurationMilliseconds(std::chrono::milliseconds {uint64_t {1} + std::numeric_limits<uint32_t>::max()}));

    SpriteDirInfo direction {.Frames = {SpriteFrameInfo {.Duration = std::chrono::nanoseconds {1}}}};
    CHECK(GetSpriteDirDuration(direction) == timespan {1});

    direction.Frames[0].Duration = std::chrono::milliseconds {std::numeric_limits<uint32_t>::max()};
    direction.Frames.emplace_back(SpriteFrameInfo {.Duration = timespan {1}});
    CHECK_THROWS(GetSpriteDirDuration(direction));
}

TEST_CASE("SpriteResourceDecoderReadsCompleteResource")
{
    vector<uint8_t> data {};
    data_writer writer {data};
    vector<ucolor> pixels {ucolor {1, 2, 3, 4}, ucolor {5, 6, 7, 8}};

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length
    writer.write<uint16_t>(uint16_t {2});
    writer.write<uint32_t>(uint32_t {75});
    writer.write<uint32_t>(uint32_t {37});
    writer.write<int32_t>(int32_t {-3});
    writer.write<int32_t>(int32_t {4});
    writer.write<int16_t>(int16_t {5});
    writer.write<int16_t>(int16_t {-6});
    writer.write<uint8_t>(uint8_t {0});
    writer.write<uint16_t>(uint16_t {2});
    writer.write<uint16_t>(uint16_t {1});
    writer.write_object_vector(pixels);
    writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Mesh));
    writer.write<uint16_t>(uint16_t {3});
    writer.write<uint32_t>(uint32_t {3});
    writer.write<uint16_t>(uint16_t {2});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<int32_t>(int32_t {0});
    writer.write<int32_t>(int32_t {0});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {2});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint16_t>(uint16_t {2});

    writer.write<uint32_t>(uint32_t {38});
    writer.write<int32_t>(int32_t {17});
    writer.write<int32_t>(int32_t {-12});
    writer.write<int16_t>(int16_t {2});
    writer.write<int16_t>(int16_t {-3});
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

    vector<uint8_t> containing_data {0xAA, 0xBB, 0xCC};
    containing_data.insert(containing_data.end(), data.begin(), data.end());
    containing_data.insert(containing_data.end(), {0xDD, 0xEE});
    const_span<uint8_t> resource_data {const_span<uint8_t> {containing_data}.subspan(3, data.size())};
    vector<uint8_t> original_containing_data {containing_data};
    SpriteResourceData resource {ReadSpriteResource(resource_data)};
    CHECK(containing_data == original_containing_data);

    vector<uint8_t> invalid_data {data};
    invalid_data[5] = 0;
    invalid_data[6] = 0;
    CHECK_THROWS_AS(ReadSpriteResource(invalid_data), VerificationException);

    vector<uint8_t> invalid_direction_data {data};
    invalid_direction_data[2] = 0;
    CHECK_THROWS_AS(ReadSpriteResource(invalid_direction_data), VerificationException);

    vector<uint8_t> invalid_forward_reference {data};
    invalid_forward_reference[data.size() - 3] = 1;
    invalid_forward_reference[data.size() - 2] = 0;
    CHECK_THROWS_AS(ReadSpriteResource(invalid_forward_reference), VerificationException);

    vector<uint8_t> truncated_pixel_payload {vector<uint8_t>(data.begin(), data.begin() + 33)};
    CHECK_THROWS_AS(ReadSpriteResource(truncated_pixel_payload), VerificationException);

    REQUIRE(data[40] == static_cast<uint8_t>(SpriteMeshKind::Mesh));
    vector<uint8_t> truncated_mesh_payload {vector<uint8_t>(data.begin(), data.begin() + 47)};
    CHECK_THROWS_AS(ReadSpriteResource(truncated_mesh_payload), VerificationException);

    REQUIRE(resource.Animation.Sprite.has_value());
    const SpriteInfo& sprite_info {*resource.Animation.Sprite};
    CHECK(sprite_info.Directions[0].Frames.size() == 2);
    CHECK(GetSpriteDirDuration(sprite_info.Directions[0]) == std::chrono::milliseconds {75});
    REQUIRE(sprite_info.Directions.size() == 1);
    REQUIRE(sprite_info.Directions.front().Frames.size() == 2);
    CHECK(sprite_info.Directions.front().Frames[0].Offset == ipos32 {-3, 4});
    CHECK(sprite_info.Directions.front().Frames[0].Size == isize32 {2, 1});
    CHECK(sprite_info.Directions.front().Frames[0].NextOffset == ipos32 {5, -6});
    REQUIRE(sprite_info.Directions.front().Frames[1].SharedFrameIndex.has_value());
    CHECK(*sprite_info.Directions.front().Frames[1].SharedFrameIndex == 0);
    CHECK(sprite_info.Directions.front().Frames[1].Offset == ipos32 {17, -12});
    CHECK(sprite_info.Directions.front().Frames[1].Size == isize32 {2, 1});
    CHECK(sprite_info.Directions.front().Frames[1].NextOffset == ipos32 {2, -3});
    REQUIRE(resource.Directions.size() == 1);

    const SpriteResourceDirectionData& direction {resource.Directions.front()};
    REQUIRE(direction.Frames.size() == 2);

    const SpriteResourceFrameData& frame {direction.Frames[0]};
    CHECK_FALSE(frame.SharedFrameIndex.has_value());
    CHECK(frame.Offset == ipos32 {-3, 4});
    CHECK(frame.Size == isize32 {2, 1});
    CHECK(frame.NextOffset == ipos32 {5, -6});
    CHECK(frame.Pixels == pixels);
    REQUIRE(frame.Mesh.has_value());
    CHECK(frame.Mesh->SourceSize == isize32 {2, 1});
    CHECK(frame.Mesh->SourceOffset == ipos32 {});
    CHECK(frame.Mesh->Vertices == vector<ipos32> {{0, 0}, {2, 0}, {0, 1}});
    CHECK(frame.Mesh->Indices == vector<uint16_t> {0, 1, 2});

    const SpriteResourceFrameData& shared_frame {direction.Frames[1]};
    REQUIRE(shared_frame.SharedFrameIndex.has_value());
    CHECK(*shared_frame.SharedFrameIndex == 0);
    CHECK(shared_frame.Duration == std::chrono::milliseconds {38});
    CHECK(shared_frame.Offset == ipos32 {17, -12});
    CHECK(shared_frame.NextOffset == ipos32 {2, -3});
    CHECK(shared_frame.Pixels.empty());
    CHECK_FALSE(shared_frame.Mesh.has_value());

    SpriteResourceFrameData cropped_frame {};
    cropped_frame.Size = {3, 3};
    cropped_frame.Pixels = {
        ucolor {1, 0, 0},
        ucolor {2, 0, 0},
        ucolor {3, 0, 0},
        ucolor {4, 0, 0},
        ucolor {5, 0, 0},
        ucolor {6, 0, 0},
        ucolor {7, 0, 0},
        ucolor {8, 0, 0},
        ucolor {9, 0, 0},
    };
    cropped_frame.Mesh = SpriteMeshData {
        .SourceSize = {4, 3},
        .SourceOffset = {1, -1},
        .Indices = {0, 1, 2},
    };

    SpriteResourceImageData restored_image {ExtractSpriteResourceFrameImage(std::move(cropped_frame))};
    CHECK(restored_image.Size == isize32 {4, 3});
    CHECK(restored_image.Pixels ==
        vector<ucolor> {
            ucolor {},
            ucolor {4, 0, 0},
            ucolor {5, 0, 0},
            ucolor {6, 0, 0},
            ucolor {},
            ucolor {7, 0, 0},
            ucolor {8, 0, 0},
            ucolor {9, 0, 0},
            ucolor {},
            ucolor {},
            ucolor {},
            ucolor {},
        });
}

TEST_CASE("SpriteResourceDecoderReadsEffectPath")
{
    auto make_resource {[](string_view effect, uint16_t declared_length) {
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
        writer.write<uint8_t>(uint8_t {1});
        writer.write<uint16_t>(declared_length);
        writer.write_string_bytes(effect);
        writer.write<uint16_t>(uint16_t {1});
        writer.write<uint32_t>(uint32_t {100});
        writer.write<uint32_t>(uint32_t {100});
        writer.write<int32_t>(int32_t {0});
        writer.write<int32_t>(int32_t {0});
        writer.write<int16_t>(int16_t {0});
        writer.write<int16_t>(int16_t {0});
        writer.write<uint8_t>(uint8_t {0});
        writer.write<uint16_t>(uint16_t {1});
        writer.write<uint16_t>(uint16_t {1});
        writer.write<uint32_t>(uint32_t {0x04030201});
        writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

        return data;
    }};

    string_view effect {"Effects/Tile_Water.fofx"};
    vector<uint8_t> with_effect {make_resource(effect, numeric_cast<uint16_t>(effect.size()))};
    CHECK(ReadSpriteResource(with_effect).Effect == effect);

    vector<uint8_t> without_effect {make_resource({}, uint16_t {0})};
    CHECK(ReadSpriteResource(without_effect).Effect.empty());

    vector<uint8_t> truncated_effect {vector<uint8_t>(with_effect.begin(), with_effect.begin() + 10)};
    CHECK_THROWS_AS(ReadSpriteResource(truncated_effect), VerificationException);
}

TEST_CASE("SpriteResourceDecoderKeepsWideFrameCountsPositive")
{
    constexpr int32_t frame_count {65535};

    vector<uint8_t> data {};
    data_writer writer {data};
    vector<ucolor> pixels {ucolor {1, 2, 3, 4}};

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length
    writer.write<uint16_t>(numeric_cast<uint16_t>(frame_count));
    writer.write<uint32_t>(uint32_t {65535});

    writer.write<uint32_t>(uint32_t {1});
    writer.write<int32_t>(numeric_cast<int32_t>(std::numeric_limits<int16_t>::min()));
    writer.write<int32_t>(numeric_cast<int32_t>(std::numeric_limits<int16_t>::max()));
    writer.write<int16_t>(int16_t {-1});
    writer.write<int16_t>(int16_t {-1});
    writer.write<uint8_t>(uint8_t {0});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint16_t>(uint16_t {1});
    writer.write_object_vector(pixels);
    writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));

    for (int32_t frame_index {1}; frame_index < frame_count; frame_index++) {
        writer.write<uint32_t>(uint32_t {1});
        writer.write<int32_t>(numeric_cast<int32_t>(std::numeric_limits<int16_t>::min()));
        writer.write<int32_t>(numeric_cast<int32_t>(std::numeric_limits<int16_t>::max()));
        writer.write<int16_t>(int16_t {-1});
        writer.write<int16_t>(int16_t {-1});
        writer.write<uint8_t>(uint8_t {1});
        writer.write<uint16_t>(numeric_cast<uint16_t>(frame_index - 1));
    }

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

    vector<uint8_t> original_data {data};
    SpriteResourceData resource {ReadSpriteResource(data)};
    CHECK(data == original_data);

    REQUIRE(resource.Animation.Sprite.has_value());
    const SpriteInfo& sprite_info {*resource.Animation.Sprite};
    CHECK(sprite_info.Directions.front().Frames.size() == numeric_cast<size_t>(frame_count));
    CHECK(GetSpriteDirDuration(sprite_info.Directions.front()) == std::chrono::milliseconds {65535});
    REQUIRE(sprite_info.Directions.size() == 1);
    REQUIRE(sprite_info.Directions.front().Frames.size() == numeric_cast<size_t>(frame_count));
    CHECK(sprite_info.Directions.front().Frames.front().Offset == ipos32 {std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max()});
    CHECK(sprite_info.Directions.front().Frames.front().NextOffset == ipos32 {-1, -1});

    REQUIRE(sprite_info.Directions.front().Frames[40000].SharedFrameIndex.has_value());
    CHECK(*sprite_info.Directions.front().Frames[40000].SharedFrameIndex == 39999);
    REQUIRE(sprite_info.Directions.front().Frames.back().SharedFrameIndex.has_value());
    CHECK(*sprite_info.Directions.front().Frames.back().SharedFrameIndex == 65533);
    CHECK(sprite_info.Directions.front().Frames.back().Offset == ipos32 {std::numeric_limits<int16_t>::min(), std::numeric_limits<int16_t>::max()});

    REQUIRE(resource.Directions.size() == 1);
    REQUIRE(resource.Directions.front().Frames.size() == numeric_cast<size_t>(frame_count));
    REQUIRE(resource.Directions.front().Frames.back().SharedFrameIndex.has_value());
    CHECK(*resource.Directions.front().Frames.back().SharedFrameIndex == 65533);
}

TEST_CASE("SpriteResourceDecoderKeepsWideFrameDimensionsPositive")
{
    constexpr int32_t frame_width {65535};

    vector<uint8_t> data {};
    data_writer writer {data};
    vector<ucolor> pixels {vector<ucolor>(numeric_cast<size_t>(frame_width), ucolor {9, 8, 7, 6})};

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint32_t>(uint32_t {100});

    writer.write<uint32_t>(uint32_t {100});
    writer.write<int32_t>(int32_t {0});
    writer.write<int32_t>(int32_t {0});
    writer.write<int16_t>(int16_t {0});
    writer.write<int16_t>(int16_t {0});
    writer.write<uint8_t>(uint8_t {0});
    writer.write<uint16_t>(numeric_cast<uint16_t>(frame_width));
    writer.write<uint16_t>(uint16_t {1});
    writer.write_object_vector(pixels);
    writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Quad));
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

    vector<uint8_t> original_data {data};
    SpriteResourceData resource {ReadSpriteResource(data)};
    CHECK(data == original_data);

    REQUIRE(resource.Animation.Sprite.has_value());
    const SpriteInfo& sprite_info {*resource.Animation.Sprite};
    REQUIRE(sprite_info.Directions.size() == 1);
    REQUIRE(sprite_info.Directions.front().Frames.size() == 1);
    CHECK(sprite_info.Directions.front().Frames.front().Size == isize32 {frame_width, 1});

    REQUIRE(resource.Directions.size() == 1);
    REQUIRE(resource.Directions.front().Frames.size() == 1);
    const SpriteResourceFrameData& frame {resource.Directions.front().Frames.front()};
    CHECK(frame.Size == isize32 {frame_width, 1});
    CHECK(frame.Pixels.size() == numeric_cast<size_t>(frame_width));
    CHECK(frame.Pixels.front() == ucolor {9, 8, 7, 6});
    CHECK(frame.Pixels.back() == ucolor {9, 8, 7, 6});
}

TEST_CASE("SpriteResourceDecoderKeepsWideMeshCountsAndCoordinatesPositive")
{
    constexpr int32_t frame_width {65535};
    constexpr int32_t vertex_count {65535};

    vector<uint8_t> data {};
    data_writer writer {data};
    vector<ucolor> pixels {vector<ucolor>(numeric_cast<size_t>(frame_width), ucolor {1, 1, 1, 1})};

    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
    writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
    writer.write<uint8_t>(uint8_t {1});
    writer.write<uint16_t>(uint16_t {0}); // Effect path length
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint32_t>(uint32_t {100});

    writer.write<uint32_t>(uint32_t {100});
    writer.write<int32_t>(int32_t {0});
    writer.write<int32_t>(int32_t {0});
    writer.write<int16_t>(int16_t {0});
    writer.write<int16_t>(int16_t {0});
    writer.write<uint8_t>(uint8_t {0});
    writer.write<uint16_t>(numeric_cast<uint16_t>(frame_width));
    writer.write<uint16_t>(uint16_t {1});
    writer.write_object_vector(pixels);
    writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Mesh));
    writer.write<uint16_t>(numeric_cast<uint16_t>(vertex_count));
    writer.write<uint32_t>(uint32_t {3});
    writer.write<uint16_t>(uint16_t {65535});
    writer.write<uint16_t>(uint16_t {65535});
    writer.write<int32_t>(int32_t {0});
    writer.write<int32_t>(int32_t {0});

    for (int32_t vertex {0}; vertex < vertex_count; vertex++) {
        writer.write<uint16_t>(vertex == 1 ? uint16_t {65535} : uint16_t {0});
        writer.write<uint16_t>(vertex == vertex_count - 1 ? uint16_t {1} : uint16_t {0});
    }

    writer.write<uint16_t>(uint16_t {0});
    writer.write<uint16_t>(uint16_t {1});
    writer.write<uint16_t>(uint16_t {65534});
    writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

    vector<uint8_t> original_data {data};
    SpriteResourceData resource {ReadSpriteResource(data)};
    CHECK(data == original_data);

    REQUIRE(resource.Directions.size() == 1);
    REQUIRE(resource.Directions.front().Frames.size() == 1);
    const SpriteResourceFrameData& frame {resource.Directions.front().Frames.front()};
    CHECK(frame.Size == isize32 {frame_width, 1});
    REQUIRE(frame.Mesh.has_value());
    CHECK(frame.Mesh->SourceSize == isize32 {65535, 65535});
    CHECK(frame.Mesh->SourceOffset == ipos32 {});
    REQUIRE(frame.Mesh->Vertices.size() == vertex_count);
    CHECK(frame.Mesh->Vertices.front() == ipos32 {0, 0});
    CHECK(frame.Mesh->Vertices[1] == ipos32 {frame_width, 0});
    CHECK(frame.Mesh->Vertices.back() == ipos32 {0, 1});
    CHECK(frame.Mesh->Indices == vector<uint16_t> {0, 1, 65534});
}

TEST_CASE("SpriteResourceDecoderRejectsMalformedMeshCounts")
{
    auto make_mesh_resource {[](uint16_t vertex_count, uint32_t index_count) {
        vector<uint8_t> data {};
        data_writer writer {data};

        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);
        writer.write<uint8_t>(SPRITE_RESOURCE_VERSION);
        writer.write<uint8_t>(uint8_t {1});
        writer.write<uint16_t>(uint16_t {0}); // Effect path length
        writer.write<uint16_t>(uint16_t {1});
        writer.write<uint32_t>(uint32_t {100});

        writer.write<uint32_t>(uint32_t {100});
        writer.write<int32_t>(int32_t {0});
        writer.write<int32_t>(int32_t {0});
        writer.write<int16_t>(int16_t {0});
        writer.write<int16_t>(int16_t {0});
        writer.write<uint8_t>(uint8_t {0});
        writer.write<uint16_t>(uint16_t {1});
        writer.write<uint16_t>(uint16_t {1});
        writer.write_object_vector(vector<ucolor> {ucolor {1, 2, 3, 4}});
        writer.write<uint8_t>(static_cast<uint8_t>(SpriteMeshKind::Mesh));
        writer.write<uint16_t>(vertex_count);
        writer.write<uint32_t>(index_count);
        writer.write<uint8_t>(SPRITE_RESOURCE_MAGIC);

        return data;
    }};

    SECTION("UnboundedIndexCount")
    {
        CHECK_THROWS_AS(ReadSpriteResource(make_mesh_resource(3, std::numeric_limits<uint32_t>::max())), VerificationException);
    }

    SECTION("ZeroMeshCounts")
    {
        CHECK_THROWS_AS(ReadSpriteResource(make_mesh_resource(0, 0)), VerificationException);
    }

    SECTION("IncompleteTriangleIndexCount")
    {
        CHECK_THROWS_AS(ReadSpriteResource(make_mesh_resource(3, 4)), VerificationException);
    }
}

FO_END_NAMESPACE
