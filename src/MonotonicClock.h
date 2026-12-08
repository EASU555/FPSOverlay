#pragma once

#include <windows.h>

#include <cstdint>

namespace fpsoverlay::time {

[[nodiscard]] inline ULONGLONG MonotonicNowMs() noexcept
{
    return GetTickCount64();
}

[[nodiscard]] constexpr ULONGLONG ElapsedMs(
    ULONGLONG now, ULONGLONG earlier) noexcept
{
    return now >= earlier ? now - earlier : 0;
}

// GetMessageTime exposes only the low 32 bits of the system tick count. Unsigned
// subtraction preserves the correct short queue delay across its 49-day wrap.
[[nodiscard]] constexpr DWORD MessageQueueDelayMs(
    ULONGLONG now, LONG messageTime) noexcept
{
    const auto currentLow = static_cast<std::uint32_t>(now);
    const auto postedLow = static_cast<std::uint32_t>(messageTime);
    return static_cast<DWORD>(currentLow - postedLow);
}

}  // namespace fpsoverlay::time
