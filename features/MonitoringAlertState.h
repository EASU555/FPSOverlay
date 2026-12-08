#pragma once

#include "../src/MonotonicClock.h"

#include <algorithm>
#include <cmath>

namespace MonitoringAlerts {

inline bool ValidTemperature(bool available, bool stale, float celsius) noexcept
{
    return available && !stale && std::isfinite(celsius) &&
           celsius >= 1.0f && celsius <= 150.0f;
}

inline float NormalizeLowFpsSeconds(float value) noexcept
{
    return std::isfinite(value) ? std::clamp(value, 1.0f, 15.0f) : 3.0f;
}

class LowFpsState final {
public:
    void Reset() noexcept
    {
        processId_ = 0;
        lastTick_ = 0;
        durationMs_ = 0;
        hasPrevious_ = false;
        previousWasLow_ = false;
        active_ = false;
    }

    void Update(DWORD processId, bool gaming, float fps, int threshold,
                float seconds, ULONGLONG now) noexcept
    {
        if (!gaming || processId == 0 || !std::isfinite(fps) || fps <= 0.0f ||
            threshold <= 0 || !std::isfinite(seconds) || seconds <= 0.0f) {
            Reset();
            return;
        }

        const bool low = fps < static_cast<float>(threshold);
        const ULONGLONG elapsed = fpsoverlay::time::ElapsedMs(now, lastTick_);
        if (!hasPrevious_ || processId != processId_ || now < lastTick_ || elapsed > 1000) {
            Reset();
            processId_ = processId;
            lastTick_ = now;
            hasPrevious_ = true;
            previousWasLow_ = low;
            return;
        }

        lastTick_ = now;
        // Count an interval only when both endpoints belong to the same low-FPS run.
        durationMs_ = low && previousWasLow_ ? durationMs_ + elapsed : 0;
        previousWasLow_ = low;
        active_ = low && static_cast<double>(durationMs_) >=
                         static_cast<double>(seconds) * 1000.0;
    }

    bool Active() const noexcept { return active_; }
    DWORD ProcessId() const noexcept { return processId_; }
    float DurationSeconds() const noexcept
    {
        return static_cast<float>(durationMs_) / 1000.0f;
    }

private:
    DWORD processId_ = 0;
    ULONGLONG lastTick_ = 0;
    ULONGLONG durationMs_ = 0;
    bool hasPrevious_ = false;
    bool previousWasLow_ = false;
    bool active_ = false;
};

} // namespace MonitoringAlerts
