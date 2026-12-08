#pragma once

#include <cstdint>
#include <atomic>
#include <memory>
#include <string>

#include "FrameProvider.h"

namespace fpsoverlay::telemetry {

enum class TelemetryMetricSource : std::uint8_t {
    Unknown,
    LegacyEtw,
    PresentMon,
    LibreHardwareMonitor,
    Wmi,
    WindowsApi,
    CompatibilityCache,
};

enum class TelemetryFreshness : std::uint8_t {
    Unknown,
    Fresh,
    Stale,
};

struct TelemetryMetric {
    double value = 0.0;
    bool available = false;
    TelemetryMetricSource source = TelemetryMetricSource::Unknown;
    SampleQuality quality = SampleQuality::Unknown;
    std::uint64_t sampledAtTickMs = 0;
    std::uint64_t sampleAgeMs = 0;
    TelemetryFreshness freshness = TelemetryFreshness::Unknown;
};

struct TelemetryTargetIdentity {
    std::uint32_t processId = 0;
    std::string processName;
    std::uint64_t sampledAtTickMs = 0;
    SampleQuality quality = SampleQuality::Unknown;
};

// Instances are published as shared_ptr<const TelemetrySnapshot>. The main
// telemetry thread is the sole publisher; rendering and Feature adapters only
// retain immutable shared ownership.
struct TelemetrySnapshot {
    std::uint64_t sequence = 0;
    std::uint64_t publishedAtTickMs = 0;
    std::uint64_t publishDurationNs = 0;
    TelemetryTargetIdentity target;

    FrameDataSourceMode requestedFrameMode = FrameDataSourceMode::LegacyEtw;
    FrameSource activeFrameSource = FrameSource::LegacyEtw;
    bool presentMonHealthy = false;
    bool frameProviderFallbackActive = false;
    std::string frameProviderDetail;
    std::string frameAlgorithmVersion = kLegacyFrameAlgorithmVersion;
    std::string presentMonVersion;

    std::shared_ptr<const FrameProviderSnapshot> officialFrame;
    std::shared_ptr<const FrameProviderSnapshot> shadowFrame;

    TelemetryMetric cpuUsagePercent;
    TelemetryMetric cpuTemperatureC;
    TelemetryMetric cpuPackagePowerW;
    TelemetryMetric gpuUsagePercent;
    TelemetryMetric gpuTemperatureC;
    TelemetryMetric gpuPowerW;
    TelemetryMetric ramUsedGb;
    TelemetryMetric ramTotalGb;
    TelemetryMetric vramUsedGb;
    TelemetryMetric vramTotalGb;
    TelemetryMetric systemPowerW;
};

class TelemetrySnapshotPublisher {
public:
    TelemetrySnapshotPublisher();

    void Publish(TelemetrySnapshot snapshot);
    [[nodiscard]] std::shared_ptr<const TelemetrySnapshot> Read() const noexcept;

private:
    std::uint64_t nextSequence_ = 1;
    std::atomic<std::shared_ptr<const TelemetrySnapshot>> published_;
};

[[nodiscard]] TelemetryMetric MakeTelemetryMetric(
    double value, bool available, TelemetryMetricSource source,
    SampleQuality quality, std::uint64_t sampledAtTickMs,
    std::uint64_t publishedAtTickMs = 0,
    std::uint64_t staleAfterMs = 5000) noexcept;

[[nodiscard]] bool RunTelemetrySnapshotConcurrencySelfTest();

}  // namespace fpsoverlay::telemetry
