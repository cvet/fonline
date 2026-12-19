// FOnline Engine
// SPDX-License-Identifier: MIT

#include "ImageImport.h"

#include "AnimationInfo.h"
#include "Settings.h"

FO_BEGIN_NAMESPACE

auto ImageImport::GetDirectionCount(const FrameCollection& collection) -> uint8_t
{
    FO_VERIFY_AND_THROW(!collection.Main.Frames.empty(), "Image collection requires a main sequence");
    FO_VERIFY_AND_THROW(collection.Dirs.size() <= size_t {254}, "Image collection exceeds the direction limit", collection.Dirs.size());

    uint8_t count {1};
    bool gap {false};

    for (const auto& sequence : collection.Dirs) {
        if (sequence.Frames.empty()) {
            gap = true;
        }
        else {
            FO_VERIFY_AND_THROW(!gap, "Image collection contains a direction gap");
            count++;
        }
    }

    FO_VERIFY_AND_THROW(collection.Angular || count == 1 || count == GameSettings::MAP_DIR_COUNT, "Image collection direction count is unsupported", count);

    return count;
}

auto ImageImport::GetDuration(const FrameSequence& sequence) -> timespan
{
    FO_VERIFY_AND_THROW(!sequence.Frames.empty() && sequence.Frames.size() <= 65535, "Image sequence requires 1..65535 frames", sequence.Frames.size());

    timespan duration {};
    timespan maximum {std::chrono::milliseconds {std::numeric_limits<uint32_t>::max()}};

    for (const auto& frame : sequence.Frames) {
        FO_VERIFY_AND_THROW(frame.Duration > timespan::zero, "Image frame duration must be positive");
        FO_VERIFY_AND_THROW(frame.Duration <= maximum - duration, "Image sequence duration exceeds uint32 milliseconds");
        duration += frame.Duration;
    }

    return duration;
}

void ImageImport::SetFrameSequenceDuration(FrameSequence& sequence, timespan duration)
{
    FO_VERIFY_AND_THROW(!sequence.Frames.empty() && sequence.Frames.size() <= 65535, "Image sequence requires 1..65535 frames", sequence.Frames.size());

    uint32_t duration_ms {GetSpriteDurationMilliseconds(duration)};

    FO_VERIFY_AND_THROW(duration_ms >= sequence.Frames.size(), "Image sequence duration must provide at least one millisecond per frame", duration_ms, sequence.Frames.size());

    uint64_t count {sequence.Frames.size()};

    for (size_t index {0}; index < sequence.Frames.size(); index++) {
        uint64_t begin {numeric_cast<uint64_t>(index) * duration_ms / count};
        uint64_t end {numeric_cast<uint64_t>(index + 1) * duration_ms / count};
        sequence.Frames[index].Duration = std::chrono::milliseconds {end - begin};
    }
}

FO_END_NAMESPACE
