// FOnline Engine
// SPDX-License-Identifier: MIT

#include "Timer.h"

FO_BEGIN_NAMESPACE

static constexpr timespan FPS_MEASURE_INTERVAL {std::chrono::seconds {1}};

GameTimer::GameTimer(ptr<CommonSettings> settings) :
    _settings {settings}
{
    nanotime start_time {nanotime::now()};
    _frameTime.store(start_time, std::memory_order_relaxed);
    _fpsMeasureTime = start_time;
}

auto GameTimer::IsTimeSynchronized() const -> bool
{
    scoped_lock locker {_syncTimeLocker};

    return !!_syncTimeBase;
}

void GameTimer::SetSynchronizedTime(synctime time)
{
    scoped_lock locker {_syncTimeLocker};

    _syncTimeBase = time;
    _syncTimeFloor = time;
    _syncTimeSet = _frameTime.load(std::memory_order_relaxed);
}

void GameTimer::SetSynchronizedTimeMonotonic(synctime time)
{
    scoped_lock locker {_syncTimeLocker};

    auto frame_time {_frameTime.load(std::memory_order_relaxed)};

    if (!_syncTimeBase) {
        _syncTimeBase = time;
        _syncTimeFloor = time;
        _syncTimeSet = frame_time;
        return;
    }

    synctime projected_time {_syncTimeBase + (frame_time - _syncTimeSet)};
    synctime current_time {projected_time < _syncTimeFloor ? _syncTimeFloor : projected_time};
    bool is_frozen {current_time > projected_time};

    _syncTimeBase = is_frozen && time < projected_time ? projected_time : time;
    _syncTimeFloor = time > current_time ? time : current_time;
    _syncTimeSet = frame_time;
}

void GameTimer::Pause()
{
    scoped_lock locker {_pauseLocker};

    FO_VERIFY_AND_THROW(!_paused.load(std::memory_order_relaxed), "Game timer is already paused");

    _pauseStartedAt = nanotime::now();
    _paused.store(true, std::memory_order_release);
}

void GameTimer::Resume()
{
    scoped_lock locker {_pauseLocker};

    FO_VERIFY_AND_THROW(_paused.load(std::memory_order_relaxed), "Game timer is not paused");

    // The offset is published before the flag clears, so a frame that observes a running timer also
    // observes the offset that belongs to it
    _pauseOffset.store(_pauseOffset.load(std::memory_order_relaxed) + (nanotime::now() - _pauseStartedAt), std::memory_order_release);
    _pauseStartedAt = {};
    _paused.store(false, std::memory_order_release);
}

void GameTimer::FrameAdvance(bool clamp_to_cap)
{
    if (_paused.load(std::memory_order_acquire)) {
        _frameDeltaTime.store(timespan::zero, std::memory_order_relaxed);
        return;
    }

    timespan pause_offset {_pauseOffset.load(std::memory_order_acquire)};

    auto prev_frame_time {_frameTime.load(std::memory_order_relaxed)};
    nanotime now_time {nanotime::now() - pause_offset};
    nanotime new_frame_time {};

    if (clamp_to_cap && _settings->Common.DebugFrameTimeCapMs != 0) {
        int32_t dt {(now_time - prev_frame_time - _debuggingOffset).to_ms<int32_t>()};

        if (dt > _settings->Common.DebugFrameTimeCapMs) {
            _debuggingOffset += std::chrono::milliseconds(dt - _settings->Common.DebugFrameTimeCapMs);
        }

        new_frame_time = now_time - _debuggingOffset;
    }
    else {
        new_frame_time = now_time;
    }

    _frameTime.store(new_frame_time, std::memory_order_relaxed);
    _frameDeltaTime.store(new_frame_time - prev_frame_time, std::memory_order_relaxed);

    // FPS counter (main-worker-only state)
    _fpsMeasureCounter++;
    timespan elapsed {new_frame_time - _fpsMeasureTime};

    if (elapsed >= FPS_MEASURE_INTERVAL) {
        float64_t rate {numeric_cast<float64_t>(_fpsMeasureCounter) / elapsed.to_sec<float64_t>()};
        _fps.store(iround<int32_t>(rate), std::memory_order_relaxed);
        _fpsMeasureTime = new_frame_time;
        _fpsMeasureCounter = 0;
    }
}

auto GameTimer::GetSynchronizedTime() const -> synctime
{
    scoped_lock locker {_syncTimeLocker};

    if (!_syncTimeBase) {
        throw TimeNotSyncException("Time is not synchronized yet");
    }

    synctime projected_time {_syncTimeBase + (_frameTime.load(std::memory_order_relaxed) - _syncTimeSet)};
    return projected_time < _syncTimeFloor ? _syncTimeFloor : projected_time;
}

FO_END_NAMESPACE
