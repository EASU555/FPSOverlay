#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "LegacyEtwFrameProvider.h"
#include "PresentMonFrameProvider.h"
#include "TelemetrySnapshot.h"

namespace fpsoverlay::telemetry {

struct CompatibilityTelemetryInput {
    double cpuUsagePercent = 0.0;
    bool hasCpuUsage = false;
    double cpuTemperatureC = 0.0;
    bool hasCpuTemperature = false;
    double cpuPackagePowerW = 0.0;
    bool hasCpuPackagePower = false;
    double gpuUsagePercent = 0.0;
    bool hasGpuUsage = false;
    double gpuTemperatureC = 0.0;
    bool hasGpuTemperature = false;
    double gpuPowerW = 0.0;
    bool hasGpuPower = false;
    double ramUsedGb = 0.0;
    double ramTotalGb = 0.0;
    double vramUsedGb = 0.0;
    double vramTotalGb = 0.0;
    double systemPowerW = 0.0;
    bool hasSystemPower = false;
    std::uint64_t sampledAtTickMs = 0;
    std::uint64_t hardwareSampledAtTickMs = 0;
    std::uint64_t powerSampledAtTickMs = 0;
    std::uint64_t staleAfterMs = 5000;
};

struct FrameTelemetryDiagnostics {
    FrameDataSourceMode requestedMode = FrameDataSourceMode::LegacyEtw;
    FrameSource activeSource = FrameSource::LegacyEtw;
    bool presentMonHealthy = false;
    bool fallbackActive = false;
    std::string fallbackReason;
    FrameProviderStatus legacy;
    FrameProviderStatus presentMon;
    std::filesystem::path comparisonPath;
    std::uint64_t comparisonQueueDrops = 0;
    std::uint64_t comparisonBytesWritten = 0;
    std::uint64_t lastSnapshotPublishNs = 0;
    std::string comparisonDetail;
};

struct FrameProviderSelection {
    std::shared_ptr<const FrameProviderSnapshot> official;
    FrameSource activeSource = FrameSource::LegacyEtw;
    bool presentMonHealthy = false;
    bool fallbackActive = false;
    std::string detail;
    const char* algorithmVersion = kLegacyFrameAlgorithmVersion;
};

class FrameTelemetryCoordinator {
public:
    FrameTelemetryCoordinator();
    ~FrameTelemetryCoordinator();

    FrameTelemetryCoordinator(const FrameTelemetryCoordinator&) = delete;
    FrameTelemetryCoordinator& operator=(const FrameTelemetryCoordinator&) = delete;

    void ConfigureMode(FrameDataSourceMode mode,
                       const std::filesystem::path& moduleDirectory,
                       const std::string& applicationVersion);
    bool StartLegacy();
    void StopLegacy() noexcept;
    void SetTarget(const FrameTarget& target);
    void ResetLegacyForCurrentTarget() noexcept;
    void OnLegacyPresent(std::uint32_t processId, LegacyPresentSource source,
                         double timestampSeconds) noexcept;
    [[nodiscard]] float ReadFreshLegacyFps(
        std::uint64_t maximumAgeMs = 2500) const noexcept;
    [[nodiscard]] float ReadFreshOfficialFps(
        std::uint64_t maximumAgeMs = 2500) const noexcept;

    void TickAndPublish(const CompatibilityTelemetryInput& input);
    [[nodiscard]] std::shared_ptr<const TelemetrySnapshot>
        ReadSnapshot() const noexcept;
    [[nodiscard]] FrameTelemetryDiagnostics ReadDiagnostics() const;
    void NotifyPowerResume() noexcept;
    void Shutdown() noexcept;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] FrameProviderSelection
SelectOfficialFrameSnapshot(
    FrameDataSourceMode mode, std::uint32_t targetProcessId,
    const std::shared_ptr<const FrameProviderSnapshot>& legacy,
    const std::shared_ptr<const FrameProviderSnapshot>& presentMon);
[[nodiscard]] bool RunFrameTelemetryCoordinatorSelfTests();

}  // namespace fpsoverlay::telemetry
