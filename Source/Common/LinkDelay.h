// FOnline Engine
// SPDX-License-Identifier: MIT

#pragma once

#include "Common.h"

FO_BEGIN_NAMESPACE

// How much longer than a link usually takes a stamped message took; only differences between samples of one link are
// used, so the two ends need no shared clock
class LinkDelayEstimator final
{
public:
    LinkDelayEstimator(timespan window, timespan exceptional, timespan rebase) noexcept;

    [[nodiscard]] auto GetSampleCount() const noexcept -> size_t { return _usual.size() + _exceptionalRun.size(); }

    // How much longer than the median usual transit a message sent at sender_ms travelled, zero when no longer
    auto AddSample(int64_t sender_ms, nanotime receive_time) -> timespan;
    // A new connection is a new link: its transit is measured afresh
    void Reset() noexcept;

private:
    struct Sample
    {
        nanotime ReceivedAt {};
        int64_t OffsetMs {};
    };

    auto EvaluateUsualOffset() const -> int64_t;

    timespan _window {};
    timespan _exceptional {};
    timespan _rebase {};
    // A stall's burst stays out of what the link usually takes, or it would hide how late its own later messages were
    deque<Sample> _usual {};
    deque<Sample> _exceptionalRun {};
    optional<nanotime> _exceptionalSince {};
};

// The longest time nothing has come from a peer, as of late. Messages of an ordered link never overtake each other, so
// those that keep coming have not been held up, whatever the peer's own stamps say
class LinkSilenceTracker final
{
public:
    explicit LinkSilenceTracker(timespan window) noexcept;

    [[nodiscard]] auto GetLongestSilence() const noexcept -> timespan;

    // Every message counts, stamped or not
    void AddMessage(nanotime receive_time);
    // What a silence has held back is read in a few parts at most. Takes one of them for something the given time late,
    // false when no silence as long as that has any left
    auto TakeBurstPart(timespan late_time) noexcept -> bool;

private:
    struct Silence
    {
        nanotime EndedAt {};
        int64_t LengthMs {}; // Whole milliseconds keep the queue short however fast the messages come
        int32_t BurstPartsLeft {};
    };

    timespan _window {};
    optional<nanotime> _lastMessageAt {};
    deque<Silence> _silences {}; // The longest first, each of the others later and shorter than the one before it
};

// How far ahead a late movement plan is played: not at all below the lateness an ordinary jittery link produces, the
// lateness itself above it, never more than the upper bound
auto EvaluateLateCatchUp(timespan late_time, timespan min_time, timespan max_time) noexcept -> timespan;

FO_END_NAMESPACE
