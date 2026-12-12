#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fpsoverlay::power {

// G815LR AC only. Preserve the original idle / CPU calibration. The August
// meter trace over-read by 3.8 W on average at measured dGPU loads above
// 120 W. Taper the correction and bound extrapolation beyond the trace.
inline float OutletCorrection(float measuredDiscreteW) noexcept
{
    if (!std::isfinite(measuredDiscreteW))
        return 0.0f;
    return -3.0f * std::clamp((measuredDiscreteW - 80.0f) / 50.0f, 0.0f, 1.0f);
}

inline float OutletWatts(float internalW, float measuredDiscreteW) noexcept
{
    return 1.02255f * internalW + 24.38f + OutletCorrection(measuredDiscreteW);
}

inline float TimedAlpha(float reference, float seconds) noexcept
{
    if (!std::isfinite(seconds) || seconds <= 0.0f)
        return 0.0f;
    return -std::expm1(std::log1p(-reference) * seconds / 0.25f);
}

// A smooth gain curve avoids a sharp jump at the old 12 W / 22 W cutoffs.
// Rise quickly under load. A single low reading releases more slowly.
inline float OutletAlpha(float deltaW, float seconds, int smoothingSeconds) noexcept
{
    if (smoothingSeconds <= 0)
        return 1.0f;
    const float delta = std::fabs(deltaW);
    const float base = 0.25f / static_cast<float>(smoothingSeconds);
    const float mid = (std::max)(base, 0.15f);
    const float peak = deltaW > 0 ? (std::max)(mid, 0.50f) : mid;
    const float reference = delta < 15.0f
        ? std::lerp(base, mid, std::clamp((delta - 6.0f) / 9.0f, 0.0f, 1.0f))
        : std::lerp(mid, peak, std::clamp((delta - 15.0f) / 13.0f, 0.0f, 1.0f));
    return TimedAlpha(reference, seconds);
}

inline bool ConsumeSnapshot(std::uint64_t sequence, std::uint64_t previous,
                            bool intervalDue, bool outlet, float deltaW) noexcept
{
    if (sequence != 0 && sequence == previous)
        return false;
    return intervalDue || (outlet && sequence != 0 && std::fabs(deltaW) >= 12.0f);
}

inline constexpr std::uint64_t comparisonExpiryMs = 5000;

} // namespace fpsoverlay::power
