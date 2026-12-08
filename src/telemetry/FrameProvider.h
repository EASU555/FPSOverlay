#pragma once

#include <cstddef>
#include <cstdint>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace fpsoverlay::telemetry {

inline constexpr double kFrameTimeBinWidthMs = 0.5;
inline constexpr std::size_t kFrameTimeBinCount = 2001;

enum class FrameSource : std::uint8_t {
    Unknown,
    LegacyEtw,
    PresentMon,
    Fake,
};

enum class FrameDataSourceMode : std::uint8_t {
    LegacyEtw = 0,
    PresentMonExperimental = 1,
    ShadowComparison = 2,
};

inline constexpr char kLegacyFrameAlgorithmVersion[] =
    "legacy-etw-v1-golden";
inline constexpr char kPresentMonFrameAlgorithmVersion[] =
    "presentmon-console-v1";

enum class SampleQuality : std::uint8_t {
    Unknown,
    Good,
    Partial,
    DuplicateTimestamp,
    OutOfOrderTimestamp,
    Invalid,
};

enum class FrameOutcome : std::uint8_t {
    Unknown,
    Presented,
    Dropped,
    Repeated,
};

enum class PresentMode : std::uint8_t {
    Unknown,
    HardwareLegacyFlip,
    HardwareLegacyCopyToFrontBuffer,
    HardwareIndependentFlip,
    HardwareComposedIndependentFlip,
    ComposedFlip,
    ComposedCopyWithGpuGdi,
    ComposedCopyWithCpuGdi,
};

enum class FrameProviderState : std::uint8_t {
    Stopped,
    Starting,
    Running,
    NoData,
    Degraded,
    Error,
    TargetExited,
};

struct OptionalFrameMetric {
    double value = 0.0;
    bool available = false;
};

struct FrameTarget {
    std::uint32_t processId = 0;
    std::string processName;
};

struct FrameSample {
    std::uint32_t processId = 0;
    std::uint64_t swapChainId = 0;
    std::uint64_t monotonicTimestampNs = 0;
    bool applicationSubmitted = false;
    FrameOutcome outcome = FrameOutcome::Unknown;
    PresentMode presentMode = PresentMode::Unknown;
    OptionalFrameMetric cpuFrameTimeMs;
    OptionalFrameMetric gpuBusyMs;
    OptionalFrameMetric gpuWaitMs;
    OptionalFrameMetric displayedTimeMs;
    FrameSource source = FrameSource::Unknown;
    SampleQuality quality = SampleQuality::Unknown;
};

struct FrameTimeHistogram {
    std::uint32_t processId = 0;
    std::uint64_t segment = 0;
    std::uint64_t totalSamples = 0;
    std::uint32_t sourceId = 0;
    std::vector<std::uint32_t> counts;
    std::vector<double> sumsMs;
};

struct FrameProviderStatus {
    FrameSource source = FrameSource::Unknown;
    FrameProviderState state = FrameProviderState::Stopped;
    FrameTarget target;
    std::uint64_t lastSampleTickMs = 0;
    std::uint64_t sampleAgeMs = 0;
    std::uint64_t sampleCount = 0;
    double samplesPerSecond = 0.0;
    std::uint64_t droppedFrames = 0;
    std::uint64_t repeatedFrames = 0;
    std::uint64_t invalidSamples = 0;
    std::uint64_t diagnosticQueueDrops = 0;
    std::uint64_t estimatedCpuTimeNs = 0;
    std::uint64_t estimatedMemoryBytes = 0;
    std::uint64_t stopDurationMs = 0;
    std::size_t diagnosticQueueLength = 0;
    std::string detail;
};

struct FrameProviderSnapshot {
    FrameProviderStatus status;
    OptionalFrameMetric applicationFps;
    OptionalFrameMetric displayedFps;
    OptionalFrameMetric onePercentLowFps;
    std::uint64_t frameTimeSampleCount = 0;
    std::uint32_t frameTimeStatsProcessId = 0;
    std::uint64_t frameTimeHistogramSequence = 0;
    std::uint32_t swapChainCount = 0;
    PresentMode presentMode = PresentMode::Unknown;
    std::shared_ptr<const FrameTimeHistogram> frameTimeHistogram;
};

class IFrameProvider {
public:
    virtual ~IFrameProvider() = default;

    virtual bool Start(const FrameTarget& target) = 0;
    virtual void SetTarget(const FrameTarget& target) = 0;
    virtual void Stop() noexcept = 0;
    virtual void SetDiagnosticCaptureEnabled(bool enabled) noexcept = 0;
    [[nodiscard]] virtual std::shared_ptr<const FrameProviderSnapshot>
        ReadSnapshot() const noexcept = 0;
    [[nodiscard]] virtual FrameProviderStatus ReadStatus() const = 0;
    [[nodiscard]] virtual std::vector<FrameSample>
        DrainSamples(std::size_t maximumSamples) = 0;
};

[[nodiscard]] const char* ToString(FrameSource value) noexcept;
[[nodiscard]] const char* ToString(FrameDataSourceMode value) noexcept;
[[nodiscard]] const char* ToString(SampleQuality value) noexcept;
[[nodiscard]] const char* ToString(FrameOutcome value) noexcept;
[[nodiscard]] const char* ToString(PresentMode value) noexcept;
[[nodiscard]] const char* ToString(FrameProviderState value) noexcept;
[[nodiscard]] PresentMode ParsePresentMode(const std::string& value) noexcept;

class FakeFrameProvider final : public IFrameProvider {
public:
    explicit FakeFrameProvider(FrameSource source = FrameSource::Fake);

    bool Start(const FrameTarget& target) override;
    void SetTarget(const FrameTarget& target) override;
    void Stop() noexcept override;
    void SetDiagnosticCaptureEnabled(bool enabled) noexcept override;
    [[nodiscard]] std::shared_ptr<const FrameProviderSnapshot>
        ReadSnapshot() const noexcept override;
    [[nodiscard]] FrameProviderStatus ReadStatus() const override;
    [[nodiscard]] std::vector<FrameSample>
        DrainSamples(std::size_t maximumSamples) override;

    void Push(const FrameSample& sample);
    void SetState(FrameProviderState state, const std::string& detail = {});
    void SetFrameMetricsForTest(double applicationFps,
                                double onePercentLowFps = 0.0,
                                double displayedFps = 0.0);

private:
    void Publish();

    FrameSource source_ = FrameSource::Fake;
    FrameProviderStatus status_;
    bool diagnosticCaptureEnabled_ = false;
    std::vector<FrameSample> samples_;
    OptionalFrameMetric applicationFps_;
    OptionalFrameMetric displayedFps_;
    OptionalFrameMetric onePercentLowFps_;
    std::atomic<std::shared_ptr<const FrameProviderSnapshot>> published_;
};

}  // namespace fpsoverlay::telemetry
