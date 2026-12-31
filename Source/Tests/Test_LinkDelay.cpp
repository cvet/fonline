// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Common.h"

#include "catch_amalgamated.hpp"

#include "LinkDelay.h"

FO_BEGIN_NAMESPACE

namespace
{
    static auto At(int64_t milliseconds) -> nanotime
    {
        return nanotime {timespan {std::chrono::milliseconds {milliseconds}}};
    }
}

TEST_CASE("LinkDelayEstimator")
{
    LinkDelayEstimator estimator {std::chrono::milliseconds {30000}, std::chrono::milliseconds {150}, std::chrono::milliseconds {3000}};

    SECTION("FractionalRebaseTimeDoesNotBecomeImmediate")
    {
        LinkDelayEstimator fractional {std::chrono::seconds {30}, std::chrono::microseconds {500}, std::chrono::microseconds {500}};
        CHECK(fractional.AddSample(0, At(0)) == timespan::zero);
        CHECK(fractional.AddSample(0, At(1)) == timespan {std::chrono::milliseconds {1}});
        CHECK(fractional.AddSample(0, At(1) + timespan {499999}) == timespan {std::chrono::milliseconds {1}});
        CHECK(fractional.AddSample(0, At(1) + timespan {500000}) == timespan::zero);
    }

    SECTION("RejectsUnrepresentableSenderTimesBeforeChangingSamples")
    {
        CHECK_THROWS(estimator.AddSample(std::numeric_limits<int64_t>::min(), At(1000)));
        CHECK_THROWS(estimator.AddSample(std::numeric_limits<int64_t>::max(), At(1000)));
        CHECK(estimator.GetSampleCount() == 0);

        CHECK(estimator.AddSample(0, At(1000)) == timespan::zero);
        CHECK_THROWS(estimator.AddSample(std::numeric_limits<int64_t>::min(), At(1001)));
        CHECK_THROWS(estimator.AddSample(std::numeric_limits<int64_t>::max(), At(1001)));
        CHECK(estimator.GetSampleCount() == 1);
        CHECK(estimator.AddSample(1, At(1001)) == timespan::zero);
    }

    SECTION("ExtremeNativeClockOffsetsKeepLatenessRepresentable")
    {
        constexpr int64_t max_stamp_ms {std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds::max()).count()};
        constexpr int64_t min_stamp_ms {std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds::min()).count()};

        CHECK(estimator.AddSample(min_stamp_ms, At(min_stamp_ms)) == timespan::zero);
        CHECK(estimator.AddSample(min_stamp_ms, At(max_stamp_ms)) == timespan {std::chrono::milliseconds {max_stamp_ms}});
    }

    // While a map loads, pings pass the messages that wait for it, and say nothing of how long those have waited
    SECTION("AnOvertakenMessageIsMeasuredByItsOwnStamp")
    {
        (void)estimator.AddSample(0, At(5000));
        (void)estimator.AddSample(500, At(5500));
        (void)estimator.AddSample(1000, At(6000));

        CHECK(estimator.AddSample(3500, At(8500)) == timespan::zero);
        CHECK(estimator.AddSample(1100, At(8600)) == timespan {std::chrono::milliseconds {2500}});
        CHECK(estimator.AddSample(3600, At(8610)) == timespan {std::chrono::milliseconds {10}});
    }

    SECTION("LatenessIsMeasuredAgainstTheUsualTransitWhateverTheClockOffset")
    {
        // The sender's clock runs 5000 ms behind the receiver's; only the differences between samples matter
        CHECK(estimator.AddSample(1000, At(6040)) == timespan::zero);
        CHECK(estimator.AddSample(2000, At(7030)) == timespan::zero);
        CHECK(estimator.AddSample(3000, At(8055)) == timespan {std::chrono::milliseconds {15}});
        // Held by a stall: sent at 4000, delivered about three seconds later than the link usually takes
        CHECK(estimator.AddSample(4000, At(12030)) == timespan {std::chrono::milliseconds {2990}});
        CHECK(estimator.GetSampleCount() == 4);
    }

    SECTION("AStallBurstIsMeasuredAgainstTheLinkBeforeIt")
    {
        (void)estimator.AddSample(0, At(5000));
        (void)estimator.AddSample(500, At(5500));
        (void)estimator.AddSample(1000, At(6000));

        // Everything sent during the stall arrives at once; each message is as late as it was held
        CHECK(estimator.AddSample(4000, At(12000)) == timespan {std::chrono::milliseconds {3000}});
        CHECK(estimator.AddSample(4400, At(12000)) == timespan {std::chrono::milliseconds {2600}});
        CHECK(estimator.AddSample(4800, At(12000)) == timespan {std::chrono::milliseconds {2200}});
        CHECK(estimator.AddSample(12100, At(17100)) == timespan::zero);
    }

    SECTION("ARouteThatGotSlowerBecomesUsualAfterTheRebaseTime")
    {
        (void)estimator.AddSample(0, At(5000));
        (void)estimator.AddSample(500, At(5500));
        (void)estimator.AddSample(1000, At(6000));

        // Three hundred milliseconds slower from now on: late until the rebase time has passed, then usual
        CHECK(estimator.AddSample(10000, At(15300)) == timespan {std::chrono::milliseconds {300}});
        CHECK(estimator.AddSample(11500, At(16800)) == timespan {std::chrono::milliseconds {300}});
        CHECK(estimator.AddSample(13000, At(18300)) == timespan::zero);
        CHECK(estimator.AddSample(14000, At(19300)) == timespan::zero);
    }

    SECTION("SilenceDoesNotForgetTheTransit")
    {
        (void)estimator.AddSample(0, At(5000));
        (void)estimator.AddSample(500, At(5500));

        // A link quiet for longer than the window still takes what it took before
        CHECK(estimator.AddSample(60000, At(68000)) == timespan {std::chrono::milliseconds {3000}});
    }

    SECTION("BusySlowerLinkStillRebasesWithABoundedSampleQueue")
    {
        (void)estimator.AddSample(0, At(5000));

        for (int64_t sent {10000}; sent <= 15000; sent += 5) {
            timespan late {estimator.AddSample(sent, At(sent + 5300))};

            if (sent >= 13000) {
                CHECK(late == timespan::zero);
            }

            CHECK(estimator.GetSampleCount() <= 512);
        }
    }

    SECTION("FirstSampleOfALinkIsNeverLate")
    {
        CHECK(estimator.AddSample(123456, At(999)) == timespan::zero);
    }

    SECTION("ResetStartsTheLinkAfresh")
    {
        (void)estimator.AddSample(0, At(10));
        estimator.Reset();

        CHECK(estimator.GetSampleCount() == 0);
        CHECK(estimator.AddSample(0, At(900)) == timespan::zero);
    }
}

TEST_CASE("LinkSilenceTracker")
{
    LinkSilenceTracker tracker {std::chrono::milliseconds {3000}};
    auto silent_for {[&tracker] { return tracker.GetLongestSilence().milliseconds(); }};

    CHECK(silent_for() == 0);
    tracker.AddMessage(At(1000));
    CHECK(silent_for() == 0);

    SECTION("MessagesThatKeepComingLeaveOnlyTheGapsBetweenThem")
    {
        for (int64_t received {1100}; received <= 9000; received += 100) {
            tracker.AddMessage(At(received));
            CHECK(silent_for() == 100);
        }
    }

    SECTION("ASilenceCountsForTheWindowAfterIt")
    {
        tracker.AddMessage(At(3000));

        // What it held back comes all at once
        tracker.AddMessage(At(3000));
        tracker.AddMessage(At(3010));
        CHECK(silent_for() == 2000);

        for (int64_t received {3200}; received <= 6000; received += 200) {
            tracker.AddMessage(At(received));
            CHECK(silent_for() == 2000);
        }

        tracker.AddMessage(At(6200));
        CHECK(silent_for() == 200);
    }

    SECTION("ShorterSilencesStayBehindALongerOne")
    {
        tracker.AddMessage(At(3000));
        tracker.AddMessage(At(4000));
        tracker.AddMessage(At(4500));
        CHECK(silent_for() == 2000);
        tracker.AddMessage(At(6100));
        CHECK(silent_for() == 1600);
        tracker.AddMessage(At(7500));
        tracker.AddMessage(At(9200));
        CHECK(silent_for() == 1700);
    }

    SECTION("TheNextLongestCountsOnceTheLongestIsForgotten")
    {
        tracker.AddMessage(At(3000));
        tracker.AddMessage(At(4000));
        tracker.AddMessage(At(4500));
        tracker.AddMessage(At(4900));

        for (auto [received, longest] : {pair {5300, 2000}, pair {5700, 2000}, pair {6050, 1000}, pair {6450, 1000}, pair {6850, 1000}, pair {7050, 500}, pair {7450, 500}, pair {7600, 400}}) {
            CAPTURE(received);
            tracker.AddMessage(At(received));
            CHECK(silent_for() == longest);
        }
    }

    // A stalled link delivers what it held back in a few portions, so no silence accounts for more late messages than that
    SECTION("ASilenceAccountsForAFewPartsOfItsBurst")
    {
        auto count_parts {[&tracker](int64_t late_ms) {
            int32_t parts {};

            while (parts < 100 && tracker.TakeBurstPart(std::chrono::milliseconds {late_ms})) {
                parts++;
            }

            return parts;
        }};

        CHECK(count_parts(1) == 0);
        tracker.AddMessage(At(3000));
        CHECK(count_parts(2001) == 0);
        CHECK(count_parts(2000) == 4);

        // Messages without a break between them give nothing back, and the next silence accounts for its own length only
        tracker.AddMessage(At(3000));
        CHECK(count_parts(1) == 0);
        tracker.AddMessage(At(3400));
        CHECK(count_parts(401) == 0);
        CHECK(silent_for() == 2000);
        CHECK(count_parts(400) == 4);
        CHECK(count_parts(1) == 0);

        // The longer silence is asked first, and what it has left serves a shorter time as well
        tracker.AddMessage(At(6400));
        CHECK(silent_for() == 3000);
        CHECK(tracker.TakeBurstPart(std::chrono::milliseconds {3000}));
        tracker.AddMessage(At(6900));
        CHECK(count_parts(500) == 7);
    }
}

TEST_CASE("LateCatchUp")
{
    timespan min_time {std::chrono::milliseconds {150}};
    timespan max_time {std::chrono::milliseconds {10000}};

    CHECK(EvaluateLateCatchUp(std::chrono::milliseconds {149}, min_time, max_time) == timespan::zero);
    CHECK(EvaluateLateCatchUp(std::chrono::milliseconds {150}, min_time, max_time) == timespan {std::chrono::milliseconds {150}});
    CHECK(EvaluateLateCatchUp(std::chrono::milliseconds {3000}, min_time, max_time) == timespan {std::chrono::milliseconds {3000}});
    CHECK(EvaluateLateCatchUp(std::chrono::milliseconds {60000}, min_time, max_time) == max_time);
}

FO_END_NAMESPACE
