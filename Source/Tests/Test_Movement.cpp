// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "Movement.h"

FO_BEGIN_NAMESPACE

namespace
{
    constexpr msize TEST_MAP_SIZE {40, 40};
    constexpr uint16_t TEST_SPEED {100};
    const vector<mdir> TEST_STEPS {hdir::NorthEast, hdir::NorthEast, hdir::East, hdir::East, hdir::SouthEast};
    const vector<uint16_t> TEST_CONTROL_STEPS {2, 4, 5};
    constexpr mpos TEST_START_HEX {20, 20};
    constexpr mpos TEST_UNKNOWN_HEX {0, 0};
    constexpr mpos TEST_FALLBACK_HEX {1, 1};
    constexpr int32_t TEST_HALF_HEX {GameSettings::MAP_HEX_WIDTH / 2};

    static auto MakeMovingContext() -> refcount_ptr<MovingContext>
    {
        return safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, TEST_STEPS, TEST_CONTROL_STEPS, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {});
    }

    static auto MakeTimePoint(int32_t milliseconds) -> nanotime
    {
        return nanotime {timespan {std::chrono::milliseconds {milliseconds}}};
    }

    // Walks everything the plan owes by the given time and returns how many steps of the path are behind then
    static auto WalkOwedSteps(ptr<MovingContext> moving, nanotime current_time, const vector<mpos>& path_hexes, size_t walked_steps) -> size_t
    {
        while (auto next_hex {moving->EnterNextHex(current_time)}) {
            walked_steps++;
            REQUIRE(walked_steps < path_hexes.size());
            REQUIRE(next_hex.value() == path_hexes[walked_steps]);
        }

        CHECK(moving->GetEnteredHex() == path_hexes[walked_steps]);
        return walked_steps;
    }

    static auto FindExpectedNearestHex(const vector<mpos>& path_hexes, mpos from_hex, mpos fallback_hex) -> mpos
    {
        mpos best_hex {fallback_hex};
        int32_t best_dist {GeometryHelper::GetDistance(from_hex, best_hex)};

        for (auto hex : path_hexes) {
            int32_t dist {GeometryHelper::GetDistance(from_hex, hex)};
            if (dist < best_dist) {
                best_dist = dist;
                best_hex = hex;
            }
        }

        return best_hex;
    }
}

TEST_CASE("MovingContext")
{
    SECTION("RetainsNanosecondsAfterLongElapsedTime")
    {
        auto moving {MakeMovingContext()};
        timespan elapsed {timespan {std::chrono::hours {24}} + timespan {1}};

        moving->UpdateCurrentTime(nanotime {elapsed});

        CHECK(moving->GetElapsedTime() == elapsed);
        CHECK(moving->GetRuntimeElapsedTime(nanotime {elapsed}) == elapsed);
        CHECK(moving->EvaluateProjectedHex(timespan {std::numeric_limits<int64_t>::max()}) == moving->GetEndHex());
    }

    SECTION("LongFrameDelayKeepsNextHexBoundary")
    {
        auto moving {MakeMovingContext()};
        mpos next_hex {moving->GetStartHex()};
        REQUIRE(GeometryHelper::MoveHexByDir(next_hex, moving->GetSteps().front(), moving->GetMapSize()));

        CHECK(moving->EnterNextHex(nanotime {timespan {std::chrono::hours {24 * 30}}}) == next_hex);
        CHECK(moving->EvaluateProgress().Hex == next_hex);
    }

    SECTION("SpeedScalingPreservesLargeIntegralDurations")
    {
        auto moving {MakeMovingContext()};
        timespan lease {std::numeric_limits<int64_t>::max() - 1};
        moving->SetLeaseTime(lease, nanotime {});
        moving->ChangeSpeed(TEST_SPEED, nanotime {});

        CHECK(moving->GetLeaseTime() == lease);

        moving->ChangeSpeed(TEST_SPEED * 2, nanotime {});

        CHECK(moving->GetLeaseTime() == timespan {4611686018427387903});
    }

    SECTION("SpeedScalingOverflowPreservesContext")
    {
        auto moving {MakeMovingContext()};
        timespan whole {moving->GetWholeTime()};
        timespan lease {std::numeric_limits<int64_t>::max()};
        moving->SetLeaseTime(lease, nanotime {});

        CHECK_THROWS(moving->ChangeSpeed(TEST_SPEED / 2, nanotime {}));
        CHECK(moving->GetSpeed() == TEST_SPEED);
        CHECK(moving->GetWholeTime() == whole);
        CHECK(moving->GetLeaseTime() == lease);
        CHECK(moving->GetElapsedTime() == timespan::zero);
    }

    SECTION("SubMillisecondLeaseSettlesOnlyWaitingTime")
    {
        auto moving {MakeMovingContext()};
        moving->SetLeaseTime(timespan {500}, nanotime {});
        moving->UpdateCurrentTime(nanotime {timespan {1000}});

        CHECK(moving->GetElapsedTime() == timespan {500});
        CHECK(moving->IsHeldByLease());

        moving->SetLeaseTime(timespan {1000}, nanotime {timespan {1000}});
        moving->UpdateCurrentTime(nanotime {timespan {1250}});

        CHECK(moving->GetElapsedTime() == timespan {750});
        CHECK_FALSE(moving->IsHeldByLease());

        moving->SetLeaseTime(timespan::zero, nanotime {timespan {1250}});
        moving->UpdateCurrentTime(nanotime {timespan {2000}});

        CHECK(moving->GetElapsedTime() == timespan {1500});
    }

    SECTION("EvaluateMetricsMatchesPathEndAndLengths")
    {
        auto moving {MakeMovingContext()};
        auto metrics {moving->EvaluateMetrics()};

        CHECK(metrics.EndHex == moving->GetEndHex());
        CHECK(metrics.WholeTime.to_ms<float64_t>() == moving->GetWholeTime().to_ms<float64_t>());
        CHECK(metrics.WholeDist == moving->GetWholeDist());
        CHECK(metrics.WholeTime.to_ms<float64_t>() > 0.0f);
        CHECK(metrics.WholeDist > 0.0f);
    }

    SECTION("UpdateCurrentTimeUsesRuntimeElapsedTime")
    {
        auto moving {MakeMovingContext()};

        moving->UpdateCurrentTime(MakeTimePoint(250));

        CHECK(moving->GetRuntimeElapsedTime(MakeTimePoint(250)).to_ms<float64_t>() == moving->GetElapsedTime().to_ms<float64_t>());
    }

    SECTION("EvaluateProjectedHexMatchesCurrentProgressForZeroLookAhead")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.75f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));

        CHECK(moving->EvaluateProjectedHex(timespan {std::chrono::duration<float64_t, std::milli> {0.0f}}) == moving->EvaluateProgress().Hex);
    }

    SECTION("EvaluateProjectedHexMatchesFutureProgressAcrossControlSegments")
    {
        auto moving {MakeMovingContext()};
        auto future_moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.2f)};
        float64_t look_ahead_ms {moving->GetWholeTime().to_ms<float64_t>() * 0.65f};
        int32_t future_time_ms {current_time_ms + iround<int32_t>(look_ahead_ms)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));
        future_moving->UpdateCurrentTime(MakeTimePoint(future_time_ms));

        CHECK(moving->EvaluateProjectedHex(timespan {std::chrono::duration<float64_t, std::milli> {look_ahead_ms}}) == future_moving->EvaluateProgress().Hex);
    }

    SECTION("EvaluateProgressOverloadsStayConsistentForCurrentHex")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.45f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));

        auto progress {moving->EvaluateProgress()};
        auto same_hex_progress {moving->EvaluateProgress(progress.Hex)};

        CHECK(same_hex_progress.Hex == progress.Hex);
        CHECK(same_hex_progress.HexOffset == progress.HexOffset);
        CHECK(same_hex_progress.Dir == progress.Dir);
        CHECK(same_hex_progress.Completed == progress.Completed);
    }

    SECTION("EvaluatePathHexesReturnsTailFromCurrentHex")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.45f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));

        auto progress {moving->EvaluateProgress()};
        auto path_hexes {moving->EvaluatePathHexes(progress.Hex)};

        REQUIRE(!path_hexes.empty());
        CHECK(path_hexes.front() == progress.Hex);
        CHECK(path_hexes.back() == moving->GetEndHex());
    }

    SECTION("EvaluateNearestPathHexMatchesPathTailSearch")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.45f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));

        auto progress {moving->EvaluateProgress()};
        auto path_hexes {moving->EvaluatePathHexes(progress.Hex)};
        mpos expected_hex {FindExpectedNearestHex(path_hexes, moving->GetEndHex(), TEST_FALLBACK_HEX)};

        CHECK(moving->EvaluateNearestPathHex(progress.Hex, moving->GetEndHex(), TEST_FALLBACK_HEX) == expected_hex);
    }

    SECTION("PathTailHelpersReturnFallbackForUnknownHex")
    {
        auto moving {MakeMovingContext()};

        CHECK(moving->EvaluatePathHexes(TEST_UNKNOWN_HEX).empty());
        CHECK(moving->EvaluateNearestPathHex(TEST_UNKNOWN_HEX, moving->GetEndHex(), TEST_FALLBACK_HEX) == TEST_FALLBACK_HEX);
    }

    SECTION("ChangeSpeedPreservesCurrentProgress")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.45f)};
        float64_t before_whole_time {moving->GetWholeTime().to_ms<float64_t>()};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));

        auto before_progress {moving->EvaluateProgress()};
        moving->ChangeSpeed(TEST_SPEED * 2, MakeTimePoint(current_time_ms));
        auto after_progress {moving->EvaluateProgress()};

        CHECK(moving->GetSpeed() == TEST_SPEED * 2);
        CHECK(moving->GetWholeTime().to_ms<float64_t>() < before_whole_time);
        CHECK(after_progress.Hex == before_progress.Hex);
        CHECK(after_progress.HexOffset == before_progress.HexOffset);
        CHECK(after_progress.Dir == before_progress.Dir);
    }

    // The job that walks a plan may run late: its clock is then several hexes ahead of the progress it has stored
    SECTION("SpeedChangeKeepsStepsStillOwed")
    {
        auto moving {MakeMovingContext()};
        vector<mpos> path_hexes {moving->EvaluatePathHexes(TEST_START_HEX)};
        nanotime change_time {MakeTimePoint(iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.75f))};
        float64_t left_before_ms {(moving->GetWholeTime() - moving->GetRuntimeElapsedTime(change_time)).to_ms<float64_t>()};

        moving->ChangeSpeed(TEST_SPEED * 2, change_time);

        float64_t left_after_ms {(moving->GetWholeTime() - moving->GetRuntimeElapsedTime(change_time)).to_ms<float64_t>()};
        CHECK(moving->EvaluateProgress().Hex == TEST_START_HEX);
        CHECK(std::abs(left_after_ms * 2.0 - left_before_ms) < 0.01);

        size_t walked_steps {WalkOwedSteps(moving, change_time, path_hexes, 0)};
        CHECK(walked_steps >= 3);
        CHECK(walked_steps < TEST_STEPS.size());
    }

    // A script may change the speed from the step it has just been told about
    SECTION("SpeedChangeOnEveryStepSkipsNoHex")
    {
        constexpr uint16_t speeds[] {137, 61, 233, 97, 400};
        vector<mdir> steps(12, mdir {hdir::West});
        auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, speeds[0], steps, vector<uint16_t> {12}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {})};
        vector<mpos> path_hexes {moving->EvaluatePathHexes(TEST_START_HEX)};
        size_t walked_steps {0};

        for (int32_t time_ms {0}; time_ms < 60000 && walked_steps < steps.size(); time_ms += 700) {
            nanotime current_time {MakeTimePoint(time_ms)};

            while (auto next_hex {moving->EnterNextHex(current_time)}) {
                walked_steps++;
                REQUIRE(walked_steps < path_hexes.size());
                REQUIRE(next_hex.value() == path_hexes[walked_steps]);
                moving->ChangeSpeed(speeds[walked_steps % std::size(speeds)], current_time);
            }
        }

        CHECK(walked_steps == steps.size());
    }

    // The way to where the player's plan starts may lead back over hexes the plan itself then crosses again
    SECTION("PathCrossingAHexTwiceIsWalkedInOrder")
    {
        vector<mdir> steps {hdir::West, hdir::West, hdir::East, hdir::East, hdir::East};
        auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, steps, vector<uint16_t> {2, 5}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {})};
        vector<mpos> path_hexes {TEST_START_HEX};

        for (mdir step : steps) {
            mpos hex {path_hexes.back()};
            REQUIRE(GeometryHelper::MoveHexByDir(hex, step, TEST_MAP_SIZE));
            path_hexes.emplace_back(hex);
        }

        REQUIRE(path_hexes[1] == path_hexes[3]);
        CHECK(WalkOwedSteps(moving, nanotime {moving->GetWholeTime()}, path_hexes, 0) == steps.size());
    }

    // Only the first leg sets off from the start offset, even if another one sets off from the same hex
    SECTION("PathPassingItsStartAgainIsDrawnWithoutAJump")
    {
        vector<mdir> steps {hdir::West, hdir::West, hdir::West, hdir::West, hdir::East, hdir::East, hdir::East, hdir::East, hdir::SouthEast, hdir::SouthEast, hdir::SouthEast};
        vector<uint16_t> control_steps {4, 8, 11};

        for (size_t legs : {size_t {2}, size_t {3}}) {
            CAPTURE(legs);
            vector<uint16_t> leg_ends(control_steps.begin(), control_steps.begin() + numeric_cast<ptrdiff_t>(legs));
            vector<mdir> leg_steps(steps.begin(), steps.begin() + leg_ends.back());
            auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, leg_steps, leg_ends, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {10, 6}, ipos16 {})};
            auto get_drawn_pos {[&moving](timespan time) {
                MovingProgress progress {moving->EvaluateProgressAt(time)};
                return GeometryHelper::GetHexPos(progress.Hex) + ipos32 {progress.HexOffset.x, progress.HexOffset.y};
            }};

            ipos32 last_pos {get_drawn_pos(timespan::zero)};
            CHECK(last_pos == GeometryHelper::GetHexPos(TEST_START_HEX) + ipos32 {10, 6});

            // The critter makes half a pixel in this time, and both ends of it are rounded
            for (timespan time {}; time < moving->GetWholeTime(); time += std::chrono::milliseconds {5}) {
                ipos32 pos {get_drawn_pos(time)};
                CAPTURE(time.milliseconds(), pos.x, pos.y, last_pos.x, last_pos.y);
                CHECK(std::abs(pos.x - last_pos.x) <= 2);
                CHECK(std::abs(pos.y - last_pos.y) <= 2);
                last_pos = pos;
            }

            CHECK(get_drawn_pos(moving->GetWholeTime()) == GeometryHelper::GetHexPos(moving->GetEndHex()));
        }
    }

    SECTION("SetBlockHexesStoresProvidedHexes")
    {
        auto moving {MakeMovingContext()};
        mpos pre_block_hex {21, 20};
        mpos block_hex {22, 20};

        moving->SetBlockHexes(pre_block_hex, block_hex);

        CHECK(moving->GetPreBlockHex() == pre_block_hex);
        CHECK(moving->GetBlockHex() == block_hex);
    }

    SECTION("CompleteSuccessMarksCompletedAndClampsElapsedTime")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.3f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));
        moving->Complete(MovingState::Success);

        CHECK(moving->IsCompleted());
        CHECK(moving->GetCompleteReason() == MovingState::Success);
        CHECK(moving->GetElapsedTime().to_ms<float64_t>() >= moving->GetWholeTime().to_ms<float64_t>());
    }

    SECTION("CompleteStoppedMarksCompletedWithoutReachingEnd")
    {
        auto moving {MakeMovingContext()};
        int32_t current_time_ms {iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>() * 0.3f)};

        moving->UpdateCurrentTime(MakeTimePoint(current_time_ms));
        float64_t elapsed_before_complete {moving->GetElapsedTime().to_ms<float64_t>()};
        moving->Complete(MovingState::Stopped);

        CHECK(moving->IsCompleted());
        CHECK(moving->GetCompleteReason() == MovingState::Stopped);
        CHECK(moving->GetElapsedTime().to_ms<float64_t>() == elapsed_before_complete);
    }

    SECTION("EnterNextHexGoesNoFurtherThanTheNextHex")
    {
        auto moving {MakeMovingContext()};
        mpos expected_next_hex {moving->GetStartHex()};
        REQUIRE(GeometryHelper::MoveHexByDir(expected_next_hex, moving->GetSteps().front(), moving->GetMapSize()));
        CHECK(moving->GetEnteredHex() == moving->GetStartHex());

        auto next_hex {moving->EnterNextHex(MakeTimePoint(iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>())))};

        CHECK(next_hex == expected_next_hex);
        CHECK(moving->GetEnteredHex() == expected_next_hex);
        CHECK(moving->EvaluateProgress().Hex == expected_next_hex);
        CHECK(moving->EvaluateProgress().Hex != moving->GetEndHex());
    }

    SECTION("EnterNextHexWaitsForTheStepToBeDue")
    {
        auto moving {MakeMovingContext()};
        nanotime early_time {MakeTimePoint(1)};

        CHECK_FALSE(moving->EnterNextHex(early_time).has_value());
        CHECK(moving->GetEnteredHex() == moving->GetStartHex());
        CHECK(moving->GetElapsedTime() == moving->GetRuntimeElapsedTime(early_time));
    }
}

// A walk to a place four hexes away and back along the same hexes: every one but the last is come by twice
TEST_CASE("MovingContextPlaceOnTheRoute")
{
    constexpr int32_t hex_ms {320};
    auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, vector<mdir> {hdir::East, hdir::East, hdir::East, hdir::East, hdir::West, hdir::West, hdir::West, hdir::West}, vector<uint16_t> {4, 8}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {})};
    REQUIRE(moving->GetWholeTime() == timespan {std::chrono::milliseconds {hex_ms * 8}});

    vector<mpos> path_hexes {moving->EvaluatePathHexes(TEST_START_HEX)};
    REQUIRE(path_hexes.size() == 9);
    REQUIRE(path_hexes[2] == path_hexes[6]);
    auto to_ms {[](timespan time) { return iround<int32_t>(time.to_ms<float64_t>()); }};

    SECTION("OfTwoPassesTheNearerInTimeIsMeant")
    {
        for (auto [asked_ms, place_ms] : {pair {500, hex_ms * 2}, pair {1200, hex_ms * 2}, pair {1300, hex_ms * 6}, pair {2300, hex_ms * 6}}) {
            CAPTURE(asked_ms);
            MovingNearestPlace place {moving->EvaluateNearestPlace(path_hexes[2], ipos16 {}, std::chrono::milliseconds {asked_ms})};
            CHECK(std::abs(to_ms(place.PlanTime) - place_ms) <= 1);
            CHECK(place.AwayTime == timespan::zero);
        }
    }

    SECTION("AHexIsLeftOrEnteredOverItsEdge")
    {
        // Still in the hex, a hex and a half past it, and on the way back just before it
        for (auto [asked_ms, place_ms, place_steps] : {tuple {700, 700, 2}, tuple {1100, hex_ms * 5 / 2, 2}, tuple {1500, hex_ms * 11 / 2, 6}}) {
            CAPTURE(asked_ms);
            auto place {moving->EvaluateNearestHexPlace(path_hexes[2], std::chrono::milliseconds {asked_ms})};
            REQUIRE(place.has_value());
            CHECK(std::abs(to_ms(place->PlanTime) - place_ms) <= 2);
            CHECK(place->AwayTime == timespan::zero);
            CHECK(place->WalkedSteps == numeric_cast<size_t>(place_steps));
            CHECK(std::abs(place->HexOffset.x) <= GameSettings::MAP_HEX_WIDTH / 2);
        }
    }

    SECTION("APlaceBesideTheRouteIsAsFarAsTheWayToIt")
    {
        mpos aside_hex {path_hexes[2]};
        REQUIRE(GeometryHelper::MoveHexByDir(aside_hex, hdir::SouthEast, TEST_MAP_SIZE));
        CHECK_FALSE(moving->EvaluateNearestHexPlace(aside_hex, std::chrono::milliseconds {500}).has_value());

        // A neighbour lies a hex away along its own direction, and half of that along the route
        MovingNearestPlace place {moving->EvaluateNearestPlace(aside_hex, ipos16 {}, std::chrono::milliseconds {500})};
        CHECK(place.AwayTime > timespan {std::chrono::milliseconds {hex_ms * 3 / 4}});
        CHECK(place.AwayTime < timespan {std::chrono::milliseconds {hex_ms}});
        CHECK(std::abs(std::abs(to_ms(place.PlanTime) - hex_ms * 2) - hex_ms / 2) <= 2);

        // The way into the hex is shorter than the way to its middle
        auto hex_place {moving->EvaluateHexPlaceBeside(aside_hex, std::chrono::milliseconds {500})};
        REQUIRE(hex_place.has_value());
        CHECK(std::abs(to_ms(hex_place->PlanTime) - to_ms(place.PlanTime)) <= hex_ms / 2);
        CHECK(hex_place->AwayTime > timespan::zero);
        CHECK(hex_place->AwayTime < place.AwayTime);
        CHECK(hex_place->WalkedSteps >= 1);
        CHECK(hex_place->WalkedSteps <= 3);
        CHECK(hex_place->HexOffset != ipos16 {});
        CHECK(hex_place->HexOffset == GeometryHelper::ClampHexOffset(aside_hex, ipos32(hex_place->HexOffset)));

        // A hex of the route itself lies on it, and one two hexes away is no neighbour
        CHECK_FALSE(moving->EvaluateHexPlaceBeside(path_hexes[2], std::chrono::milliseconds {500}).has_value());
        REQUIRE(GeometryHelper::MoveHexByDir(aside_hex, hdir::SouthEast, TEST_MAP_SIZE));
        CHECK_FALSE(moving->EvaluateHexPlaceBeside(aside_hex, std::chrono::milliseconds {500}).has_value());
    }

    // The line of a way between two directions cuts corners of hexes its steps pass by
    SECTION("AHexTheLineCutsLiesNoWayAside")
    {
        vector<mdir> steps {};

        for (size_t i {0}; i < 12; i++) {
            steps.emplace_back(i % 2 == 0 ? hdir::East : hdir::NorthEast);
        }

        auto slanting {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, steps, vector<uint16_t> {12}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {})};
        vector<mpos> way_hexes {slanting->EvaluatePathHexes(TEST_START_HEX)};
        size_t moments {0};

        for (timespan time {}; time < slanting->GetWholeTime(); time += std::chrono::milliseconds {1}) {
            MovingProgress progress {slanting->EvaluateProgressAt(time)};
            mpos drawn_hex {progress.Hex};
            ipos16 drawn_offset {progress.HexOffset};
            REQUIRE(GeometryHelper::NormalizeHexOffset(drawn_hex, drawn_offset, TEST_MAP_SIZE));

            if (std::ranges::find(way_hexes, drawn_hex) != way_hexes.end()) {
                continue;
            }

            // Asked about at the end of the way, the corner is still where the line has passed it. The edge of the hex is
            // told in whole pixels, and one of height is over two of width
            CAPTURE(time.milliseconds());
            CHECK_FALSE(slanting->EvaluateNearestHexPlace(drawn_hex, slanting->GetWholeTime()).has_value());
            auto place {slanting->EvaluateHexPlaceBeside(drawn_hex, slanting->GetWholeTime())};
            REQUIRE(place.has_value());
            CHECK(place->AwayTime <= timespan {std::chrono::milliseconds {hex_ms / 8}});
            CHECK(std::abs(to_ms(place->PlanTime) - to_ms(time)) <= hex_ms / 2);
            CHECK(std::max(place->WalkedSteps, progress.WalkedSteps) - std::min(place->WalkedSteps, progress.WalkedSteps) <= 1);
            moments++;
        }

        CHECK(moments > 0);
    }

    // The hexes of a way between two directions only round its line, so for moments the critter is drawn in the hex before
    // or after the one its steps have led it to
    SECTION("TheHexACritterIsDrawnInCountsAsReached")
    {
        vector<mdir> steps {hdir::East, hdir::East, hdir::NorthEast, hdir::East, hdir::East, hdir::NorthEast};
        auto slanting {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, steps, vector<uint16_t> {6}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {}, ipos16 {})};
        vector<mpos> way_hexes {slanting->EvaluatePathHexes(TEST_START_HEX)};
        size_t moments {0};

        for (timespan time {}; time < slanting->GetWholeTime(); time += std::chrono::milliseconds {1}) {
            MovingProgress progress {slanting->EvaluateProgressAt(time)};
            mpos drawn_hex {progress.Hex};
            ipos16 drawn_offset {progress.HexOffset};
            REQUIRE(GeometryHelper::NormalizeHexOffset(drawn_hex, drawn_offset, TEST_MAP_SIZE));

            if (drawn_hex == progress.Hex || std::ranges::find(way_hexes, drawn_hex) == way_hexes.end()) {
                continue;
            }

            auto place {slanting->EvaluateNearestHexPlace(drawn_hex, time)};
            CAPTURE(time.milliseconds());
            REQUIRE(place.has_value());
            CHECK(place->PlanTime == time);
            CHECK(place->HexOffset == drawn_offset);
            moments++;
        }

        CHECK(moments > 0);
    }

    // A step that ends where it has begun takes no time, but the way from there takes what the critter's speed says
    SECTION("TheWayAsideOfARouteWithoutLengthTakesItsTime")
    {
        ipos32 step {GeometryHelper::GetHexOffset(path_hexes[0], path_hexes[1])};
        ipos16 edge_offset {numeric_cast<int16_t>(step.x / 2), numeric_cast<int16_t>(step.y / 2)};
        auto standing {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, vector<mdir> {hdir::East}, vector<uint16_t> {1}, nanotime {}, timespan::zero, TEST_START_HEX, edge_offset, ipos16 {numeric_cast<int16_t>(-edge_offset.x), numeric_cast<int16_t>(-edge_offset.y)})};
        REQUIRE(standing->GetWholeTime() < timespan {std::chrono::milliseconds {1}});

        MovingNearestPlace place {standing->EvaluateNearestPlace(path_hexes[4], ipos16 {}, timespan::zero)};
        CHECK(std::abs(to_ms(place.AwayTime) - hex_ms * 7 / 2) <= 2);
    }

    // The way before a change of speed is retold in the time of the new one, so the clock no longer tells when it was made
    SECTION("AChangeOfSpeedEndsWhatTheClockTells")
    {
        moving->UpdateCurrentTime(MakeTimePoint(1000));
        CHECK(to_ms(moving->GetRecordedTime(MakeTimePoint(1000))) == 1000);

        moving->ChangeSpeed(TEST_SPEED / 2, MakeTimePoint(1000));
        CHECK(to_ms(moving->GetUnheldElapsedTime(MakeTimePoint(1200))) == 2200);
        CHECK(to_ms(moving->GetRecordedTime(MakeTimePoint(1200))) == 200);
        CHECK(to_ms(moving->GetRecordedTime(MakeTimePoint(1000))) == 0);
    }

    SECTION("WaitingAtTheLeaseIsTimeWithoutWay")
    {
        moving->SetLeaseTime(std::chrono::milliseconds {1000}, nanotime {});
        moving->UpdateCurrentTime(MakeTimePoint(3000));
        REQUIRE(moving->IsHeldByLease());

        CHECK(to_ms(moving->GetElapsedTime()) == 1000);
        CHECK(to_ms(moving->GetUnheldElapsedTime(MakeTimePoint(3000))) == 3000);
        CHECK(to_ms(moving->GetElapsedTimeBefore(MakeTimePoint(3000), std::chrono::milliseconds {500})) == 1000);
        CHECK(to_ms(moving->GetElapsedTimeBefore(MakeTimePoint(3000), std::chrono::milliseconds {2400})) == 600);
        CHECK(to_ms(moving->GetElapsedTimeBefore(MakeTimePoint(3000), std::chrono::milliseconds {5000})) == 0);
    }

    SECTION("StandingAtTheEndIsTimeWithoutWay")
    {
        moving->UpdateCurrentTime(MakeTimePoint(5000));
        moving->Complete(MovingState::Success);

        CHECK(to_ms(moving->GetElapsedTimeBefore(MakeTimePoint(5000), std::chrono::milliseconds {1000})) == hex_ms * 8);
        CHECK(to_ms(moving->GetElapsedTimeBefore(MakeTimePoint(5000), std::chrono::milliseconds {4000})) == 1000);
    }

    SECTION("ProgressPutElsewhereDoesNotMoveTheClock")
    {
        moving->UpdateCurrentTime(MakeTimePoint(1000));
        moving->SetElapsedTime(std::chrono::milliseconds {hex_ms});

        CHECK(moving->EvaluateProgress().Hex == path_hexes[1]);
        CHECK(to_ms(moving->GetRuntimeElapsedTime(MakeTimePoint(1000))) == 1000);
        CHECK(moving->EvaluateProgressAt(std::chrono::milliseconds {hex_ms * 3}).Hex == path_hexes[3]);
        CHECK(moving->EvaluateProgress().Hex == path_hexes[1]);
    }

    SECTION("TheSameWayTakesAnotherTimeAtAnotherSpeed")
    {
        CHECK(RescaleMovementTime(std::chrono::milliseconds {600}, 300, 150) == timespan {std::chrono::milliseconds {1200}});
        CHECK(RescaleMovementTime(std::chrono::milliseconds {600}, 150, 300) == timespan {std::chrono::milliseconds {300}});
        CHECK(RescaleMovementTime(timespan::zero, 150, 300) == timespan::zero);
    }
}

// The game goes by the hexes of a plan while the critter is drawn on its line. A plan may begin and end anywhere in its
// hexes, and the two still have to keep together
TEST_CASE("MovingContextEntersHexesWhereTheCritterIsDrawn")
{
    constexpr int32_t pixel_ms {1000 / TEST_SPEED};

    size_t steps {numeric_cast<size_t>(GENERATE(1, 2, 20))};
    int32_t start_ahead {GENERATE(-TEST_HALF_HEX, -10, 0, 10, TEST_HALF_HEX)};
    int32_t end_ahead {GENERATE(-TEST_HALF_HEX, 0, TEST_HALF_HEX)};
    CAPTURE(steps, start_ahead, end_ahead);

    mpos next_hex {TEST_START_HEX};
    REQUIRE(GeometryHelper::MoveHexByDir(next_hex, mdir {hdir::East}, TEST_MAP_SIZE));
    int32_t way_sign {GeometryHelper::GetHexOffset(TEST_START_HEX, next_hex).x > 0 ? 1 : -1};
    auto to_offset {[way_sign](int32_t ahead) -> ipos16 { return {numeric_cast<int16_t>(way_sign * ahead), 0}; }};
    auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, vector<mdir>(steps, mdir {hdir::East}), vector<uint16_t> {numeric_cast<uint16_t>(steps)}, nanotime {}, timespan::zero, TEST_START_HEX, to_offset(start_ahead), to_offset(end_ahead))};
    timespan whole_time {moving->GetWholeTime()};

    // No step is made before the plan sets off, and none is left when it ends
    CHECK(moving->EvaluateProgressAt(timespan::zero).Hex == TEST_START_HEX);
    CHECK(moving->EvaluateProgressAt(whole_time).Hex == moving->GetEndHex());
    CHECK(moving->EvaluateProgressAt(whole_time).Completed);

    int32_t whole_way {iround<int32_t>(whole_time.to_ms<float64_t>()) / pixel_ms};
    int32_t way_to_edge {TEST_HALF_HEX - start_ahead};
    auto walk {[&moving](int32_t pixels) { return moving->EvaluateProgressAt(std::chrono::milliseconds {pixels * pixel_ms}); }};
    CHECK(walk(std::max(way_to_edge - 2, 0)).Hex == TEST_START_HEX);

    if (way_to_edge + 1 < whole_way) {
        CHECK(walk(way_to_edge + 1).Hex == next_hex);
    }

    for (int32_t pixels {0}; pixels <= whole_way; pixels++) {
        CAPTURE(pixels);
        CHECK(std::abs(walk(pixels).HexOffset.x) <= TEST_HALF_HEX + 1);
    }
}

// A plan takes its critter over where the one before has left it, which may be a few steps along the new way already. The
// drawn way is then short or even leads back, and still every hex is entered, in its order and once
TEST_CASE("MovingContextEntersEveryHexFromAPlaceFarAhead")
{
    size_t step_pairs {numeric_cast<size_t>(GENERATE(1, 2, 6))};
    int32_t start_ahead {GENERATE(0, 11, 13, 18, 19, 25, 30, 45)};
    int32_t end_back {GENERATE(0, 7)};
    timespan job_period {std::chrono::milliseconds {GENERATE(1, 5, 50)}};
    CAPTURE(step_pairs, start_ahead, end_back, job_period.milliseconds());

    vector<mdir> steps {};

    for (size_t i {0}; i < step_pairs; i++) {
        steps.emplace_back(hdir::NorthWest);
        steps.emplace_back(hdir::NorthEast);
    }

    auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, steps, vector<uint16_t> {numeric_cast<uint16_t>(steps.size())}, nanotime {}, timespan::zero, TEST_START_HEX, ipos16 {0, numeric_cast<int16_t>(-start_ahead)}, ipos16 {0, numeric_cast<int16_t>(end_back)})};
    vector<mpos> path_hexes {moving->EvaluatePathHexes(TEST_START_HEX)};
    REQUIRE(path_hexes.size() == steps.size() + 1);
    REQUIRE(GeometryHelper::GetHexOffset(path_hexes[0], path_hexes[2]) == ipos32 {0, -GameSettings::MAP_HEX_LINE_HEIGHT * 2});
    size_t counted_steps {0};

    for (timespan time {}; time <= moving->GetWholeTime(); time += std::chrono::milliseconds {1}) {
        size_t steps_by_then {moving->EvaluateProgressAt(time).WalkedSteps};
        CHECK(steps_by_then >= counted_steps);
        counted_steps = steps_by_then;
    }

    size_t walked_steps {0};

    for (timespan time {job_period}; time < moving->GetWholeTime() + job_period; time += job_period) {
        walked_steps = WalkOwedSteps(moving, nanotime {time}, path_hexes, walked_steps);
    }

    CHECK(walked_steps == steps.size());
    CHECK(moving->GetEnteredHex() == moving->GetEndHex());
}

TEST_CASE("MovementLeaseDurationBoundary")
{
    CHECK(EvaluateMovementLeaseDuration(0.05, 100) == timespan {std::chrono::microseconds {500}});
    CHECK(EvaluateMovementLeaseDuration(0.0, 100) == timespan {std::chrono::microseconds {1}});
    CHECK(EvaluateMovementLeaseDuration(-1.0, 100) == timespan {std::chrono::microseconds {1}});
    CHECK_THROWS(EvaluateMovementLeaseDuration(1.0, 0));
    CHECK_THROWS(EvaluateMovementLeaseDuration(std::numeric_limits<float64_t>::infinity(), 100));
    CHECK_THROWS(EvaluateMovementLeaseDuration(std::numeric_limits<float64_t>::max(), 1));
}

TEST_CASE("MovingPathJoin")
{
    mpos second_hex {TEST_START_HEX};
    REQUIRE(GeometryHelper::MoveHexByDir(second_hex, TEST_STEPS[0], TEST_MAP_SIZE));
    REQUIRE(GeometryHelper::MoveHexByDir(second_hex, TEST_STEPS[1], TEST_MAP_SIZE));

    SECTION("FindsAHexAmongTheFirstSteps")
    {
        CHECK(FindPathPrefixSteps(TEST_START_HEX, TEST_STEPS, second_hex, TEST_MAP_SIZE, 3) == 2);
        CHECK(FindPathPrefixSteps(TEST_START_HEX, TEST_STEPS, second_hex, TEST_MAP_SIZE, 1) == 0);
        CHECK(FindPathPrefixSteps(TEST_START_HEX, TEST_STEPS, TEST_START_HEX, TEST_MAP_SIZE, 3) == 0);
        CHECK(FindPathPrefixSteps(TEST_START_HEX, TEST_STEPS, TEST_UNKNOWN_HEX, TEST_MAP_SIZE, 5) == 0);
    }

    SECTION("DroppedPrefixKeepsControlStepsOnTheirHexes")
    {
        vector<mdir> steps {TEST_STEPS};
        vector<uint16_t> control_steps {TEST_CONTROL_STEPS};
        DropPathPrefix(steps, control_steps, 3);

        CHECK(steps == vector<mdir> {TEST_STEPS[3], TEST_STEPS[4]});
        CHECK(control_steps == vector<uint16_t> {1, 2});

        vector<mdir> joined_steps {TEST_STEPS};
        vector<uint16_t> joined_control_steps {TEST_CONTROL_STEPS};
        DropPathPrefix(joined_steps, joined_control_steps, 2);

        CHECK(joined_control_steps == vector<uint16_t> {2, 3});

        auto moving {safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, joined_steps, joined_control_steps, nanotime {}, timespan::zero, second_hex, ipos16 {}, ipos16 {})};
        CHECK(moving->GetEndHex() == MakeMovingContext()->GetEndHex());
    }

    SECTION("DroppingEveryStepIsRejected")
    {
        vector<mdir> steps {TEST_STEPS};
        vector<uint16_t> control_steps {TEST_CONTROL_STEPS};
        CHECK_THROWS(DropPathPrefix(steps, control_steps, TEST_STEPS.size()));
        CHECK(steps == TEST_STEPS);
    }
}

TEST_CASE("MovingContextLease")
{
    auto moving {MakeMovingContext()};
    moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {100.0f}}, MakeTimePoint(0));

    SECTION("PlanWaitsAtTheLeaseWithItsClockStopped")
    {
        moving->UpdateCurrentTime(MakeTimePoint(500));
        CHECK(moving->GetElapsedTime().to_ms<float64_t>() == 100.0f);
        CHECK(moving->IsHeldByLease());
        CHECK(moving->GetRuntimeElapsedTime(MakeTimePoint(900)).to_ms<float64_t>() == 100.0f);

        // A longer lease resumes the plan from where it waited, not from where its clock would be
        moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {400.0f}}, MakeTimePoint(1000));
        moving->UpdateCurrentTime(MakeTimePoint(1050));
        CHECK(std::abs(moving->GetElapsedTime().to_ms<float64_t>() - 150.0f) < 0.5f);
        CHECK_FALSE(moving->IsHeldByLease());
    }

    SECTION("LeaseBeyondTheEndDoesNotHold")
    {
        moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {moving->GetWholeTime().to_ms<float64_t>() * 2.0f}}, MakeTimePoint(0));
        moving->UpdateCurrentTime(MakeTimePoint(iround<int32_t>(moving->GetWholeTime().to_ms<float64_t>()) + 10));
        CHECK_FALSE(moving->IsHeldByLease());
        CHECK(moving->EvaluateProgress().Completed);
    }

    SECTION("ZeroLiftsTheLease")
    {
        moving->UpdateCurrentTime(MakeTimePoint(500));
        moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {0.0f}}, MakeTimePoint(500));
        moving->UpdateCurrentTime(MakeTimePoint(600));
        CHECK(std::abs(moving->GetElapsedTime().to_ms<float64_t>() - 200.0f) < 0.5f);
    }

    // The plan has waited at its lease for a while before anyone looked, and the wait is not way walked
    SECTION("SpeedChangeKeepsThePlanAtItsLease")
    {
        moving->ChangeSpeed(TEST_SPEED * 2, MakeTimePoint(500));
        CHECK(moving->GetLeaseTime() == timespan {std::chrono::milliseconds {50}});

        moving->UpdateCurrentTime(MakeTimePoint(600));
        CHECK(moving->GetElapsedTime() == timespan {std::chrono::milliseconds {50}});
        CHECK(moving->IsHeldByLease());
    }

    SECTION("FastForwardStopsAtTheLease")
    {
        moving->FastForward(std::chrono::milliseconds {5000});
        moving->UpdateCurrentTime(MakeTimePoint(10));
        CHECK(moving->GetElapsedTime().to_ms<float64_t>() == 100.0f);
    }

    CHECK_THROWS(moving->SetLeaseTime(timespan {std::chrono::duration<float64_t, std::milli> {-1.0f}}, MakeTimePoint(0)));
}

TEST_CASE("MovingContextFastForward")
{
    auto moving {MakeMovingContext()};
    moving->FastForward(std::chrono::milliseconds {250});
    moving->UpdateCurrentTime(MakeTimePoint(100));

    CHECK(moving->GetElapsedTime().to_ms<float64_t>() == moving->GetRuntimeElapsedTime(MakeTimePoint(100)).to_ms<float64_t>());
    CHECK(std::abs(moving->GetElapsedTime().to_ms<float64_t>() - 350.0f) < 0.5f);
    CHECK_THROWS(moving->FastForward(std::chrono::milliseconds {-1}));
}

TEST_CASE("MovingContextSnapshotIsIndependent")
{
    auto moving {MakeMovingContext()};
    moving->SetBlockHexes(mpos {21, 20}, mpos {22, 20});
    moving->SetLeaseTime(std::chrono::milliseconds {400}, MakeTimePoint(0));
    moving->UpdateCurrentTime(MakeTimePoint(100));

    auto snapshot {moving->MakeSnapshot()};
    ptr<const MovingContext> read_only_snapshot {snapshot};

    CHECK(snapshot != moving);
    CHECK(read_only_snapshot->GetMapSize() == moving->GetMapSize());
    CHECK(read_only_snapshot->GetSpeed() == moving->GetSpeed());
    CHECK(std::ranges::equal(read_only_snapshot->GetSteps(), moving->GetSteps()));
    CHECK(std::ranges::equal(read_only_snapshot->GetControlSteps(), moving->GetControlSteps()));
    CHECK(read_only_snapshot->GetStartHex() == moving->GetStartHex());
    CHECK(read_only_snapshot->GetEndHex() == moving->GetEndHex());
    CHECK(read_only_snapshot->GetStartHexOffset() == moving->GetStartHexOffset());
    CHECK(read_only_snapshot->GetEndHexOffset() == moving->GetEndHexOffset());
    CHECK(read_only_snapshot->GetPreBlockHex() == mpos {21, 20});
    CHECK(read_only_snapshot->GetBlockHex() == mpos {22, 20});
    CHECK(read_only_snapshot->GetWholeTime() == moving->GetWholeTime());
    CHECK(read_only_snapshot->GetWholeDist() == moving->GetWholeDist());
    CHECK(read_only_snapshot->GetElapsedTime() == moving->GetElapsedTime());
    CHECK(read_only_snapshot->GetLeaseTime() == moving->GetLeaseTime());
    CHECK(read_only_snapshot->GetRuntimeElapsedTime(MakeTimePoint(200)) == moving->GetRuntimeElapsedTime(MakeTimePoint(200)));

    timespan elapsed_before {moving->GetElapsedTime()};
    moving->UpdateCurrentTime(MakeTimePoint(300));
    moving->ChangeSpeed(TEST_SPEED * 2, MakeTimePoint(300));
    moving->Complete(MovingState::Stopped);

    CHECK(read_only_snapshot->GetElapsedTime() == elapsed_before);
    CHECK(read_only_snapshot->GetSpeed() == TEST_SPEED);
    CHECK_FALSE(read_only_snapshot->IsCompleted());
    CHECK(read_only_snapshot->GetCompleteReason() == MovingState::InProgress);
}

TEST_CASE("MovingContextGoesOnFromTheHexOfARebuiltPlan")
{
    // The route leads out and back, so it visits its hexes twice
    vector<mdir> steps {hdir::East, hdir::East, hdir::East, hdir::West, hdir::West, hdir::West};
    vector<uint16_t> control_steps {3, 6};
    auto make_plan {[&](timespan offset_time) { return safe_alloc::make_refcounted<MovingContext>(TEST_MAP_SIZE, TEST_SPEED, steps, control_steps, MakeTimePoint(0), offset_time, TEST_START_HEX, ipos16 {}, ipos16 {}); }};
    timespan whole_time {make_plan(timespan::zero)->GetWholeTime()};
    mpos first_hex {TEST_START_HEX};
    REQUIRE(GeometryHelper::MoveHexByDir(first_hex, steps.front(), TEST_MAP_SIZE));

    auto count_steps {[](ptr<MovingContext> plan) {
        size_t count {0};

        while (plan->EnterNextHex(MakeTimePoint(1000000)).has_value()) {
            count++;
        }

        return count;
    }};

    SECTION("OnTheWayOut")
    {
        auto moving {make_plan(timespan {whole_time.value() / 6})};
        CHECK(moving->SetEnteredHex(first_hex));
        CHECK(moving->GetEnteredHex() == first_hex);
        CHECK(count_steps(moving) == 5);
        CHECK(moving->GetEnteredHex() == moving->GetEndHex());
    }

    SECTION("OnTheWayBack")
    {
        auto moving {make_plan(timespan {whole_time.value() / 6 * 5})};
        CHECK(moving->SetEnteredHex(first_hex));
        CHECK(count_steps(moving) == 1);
        CHECK(moving->GetEnteredHex() == moving->GetEndHex());
    }

    SECTION("OffTheRoute")
    {
        auto moving {make_plan(timespan {whole_time.value() / 6})};
        CHECK_FALSE(moving->SetEnteredHex(mpos {0, 0}));
        CHECK(moving->GetEnteredHex() == TEST_START_HEX);
        CHECK(count_steps(moving) == 6);
    }
}

FO_END_NAMESPACE
