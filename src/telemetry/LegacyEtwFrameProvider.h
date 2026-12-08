#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "FrameProvider.h"

namespace fpsoverlay::telemetry {

enum class LegacyPresentSource : std::uint8_t {
    Dxgi,
    D3D9,
    DxgKrnl,
};

class LegacyEtwFrameProvider final : public IFrameProvider {
public:
    LegacyEtwFrameProvider();
    ~LegacyEtwFrameProvider() override;

    LegacyEtwFrameProvider(const LegacyEtwFrameProvider&) = delete;
    LegacyEtwFrameProvider& operator=(const LegacyEtwFrameProvider&) = delete;

    bool Start(const FrameTarget& target) override;
    void SetTarget(const FrameTarget& target) override;
    void Stop() noexcept override;
    void SetDiagnosticCaptureEnabled(bool enabled) noexcept override;
    [[nodiscard]] std::shared_ptr<const FrameProviderSnapshot>
        ReadSnapshot() const noexcept override;
    [[nodiscard]] FrameProviderStatus ReadStatus() const override;
    [[nodiscard]] std::vector<FrameSample>
        DrainSamples(std::size_t maximumSamples) override;

    void ResetForCurrentTarget() noexcept;
    void OnPresent(std::uint32_t processId, LegacyPresentSource source,
                   double timestampSeconds) noexcept;
    [[nodiscard]] float ReadFreshApplicationFps(
        std::uint64_t maximumAgeMs = 2500) const noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] bool RunLegacyEtwProviderSelfTests();

}  // namespace fpsoverlay::telemetry
