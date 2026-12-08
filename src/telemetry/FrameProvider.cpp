#include "FrameProvider.h"

#include <algorithm>
#include <atomic>
#include <cctype>

#include "../MonotonicClock.h"

namespace fpsoverlay::telemetry {
namespace {

std::string Normalize(const std::string& value)
{
    std::string normalized;
    normalized.reserve(value.size());
    for (const unsigned char ch : value) {
        if (std::isalnum(ch) != 0)
            normalized.push_back(static_cast<char>(std::tolower(ch)));
    }
    return normalized;
}

}  // namespace

const char* ToString(FrameSource value) noexcept
{
    switch (value) {
    case FrameSource::LegacyEtw: return "legacy_etw";
    case FrameSource::PresentMon: return "presentmon";
    case FrameSource::Fake: return "fake";
    default: return "unknown";
    }
}

const char* ToString(FrameDataSourceMode value) noexcept
{
    switch (value) {
    case FrameDataSourceMode::PresentMonExperimental:
        return "presentmon_experimental";
    case FrameDataSourceMode::ShadowComparison:
        return "shadow_comparison";
    default:
        return "legacy_etw";
    }
}

const char* ToString(SampleQuality value) noexcept
{
    switch (value) {
    case SampleQuality::Good: return "good";
    case SampleQuality::Partial: return "partial";
    case SampleQuality::DuplicateTimestamp: return "duplicate_timestamp";
    case SampleQuality::OutOfOrderTimestamp: return "out_of_order_timestamp";
    case SampleQuality::Invalid: return "invalid";
    default: return "unknown";
    }
}

const char* ToString(FrameOutcome value) noexcept
{
    switch (value) {
    case FrameOutcome::Presented: return "presented";
    case FrameOutcome::Dropped: return "dropped";
    case FrameOutcome::Repeated: return "repeated";
    default: return "unknown";
    }
}

const char* ToString(PresentMode value) noexcept
{
    switch (value) {
    case PresentMode::HardwareLegacyFlip: return "hardware_legacy_flip";
    case PresentMode::HardwareLegacyCopyToFrontBuffer:
        return "hardware_legacy_copy_to_front_buffer";
    case PresentMode::HardwareIndependentFlip: return "hardware_independent_flip";
    case PresentMode::HardwareComposedIndependentFlip:
        return "hardware_composed_independent_flip";
    case PresentMode::ComposedFlip: return "composed_flip";
    case PresentMode::ComposedCopyWithGpuGdi: return "composed_copy_gpu_gdi";
    case PresentMode::ComposedCopyWithCpuGdi: return "composed_copy_cpu_gdi";
    default: return "unknown";
    }
}

const char* ToString(FrameProviderState value) noexcept
{
    switch (value) {
    case FrameProviderState::Starting: return "starting";
    case FrameProviderState::Running: return "running";
    case FrameProviderState::NoData: return "no_data";
    case FrameProviderState::Degraded: return "degraded";
    case FrameProviderState::Error: return "error";
    case FrameProviderState::TargetExited: return "target_exited";
    default: return "stopped";
    }
}

PresentMode ParsePresentMode(const std::string& value) noexcept
{
    const std::string normalized = Normalize(value);
    if (normalized == "hardwarelegacyflip")
        return PresentMode::HardwareLegacyFlip;
    if (normalized == "hardwarelegacycopytofrontbuffer")
        return PresentMode::HardwareLegacyCopyToFrontBuffer;
    if (normalized == "hardwareindependentflip")
        return PresentMode::HardwareIndependentFlip;
    if (normalized == "hardwarecomposedindependentflip")
        return PresentMode::HardwareComposedIndependentFlip;
    if (normalized == "composedflip")
        return PresentMode::ComposedFlip;
    if (normalized == "composedcopywithgpugdi")
        return PresentMode::ComposedCopyWithGpuGdi;
    if (normalized == "composedcopywithcpugdi")
        return PresentMode::ComposedCopyWithCpuGdi;
    return PresentMode::Unknown;
}

FakeFrameProvider::FakeFrameProvider(FrameSource source) : source_(source)
{
    status_.source = source_;
    Publish();
}

bool FakeFrameProvider::Start(const FrameTarget& target)
{
    status_.target = target;
    status_.state = FrameProviderState::Running;
    status_.detail.clear();
    status_.lastSampleTickMs = 0;
    status_.sampleAgeMs = 0;
    applicationFps_ = {};
    displayedFps_ = {};
    onePercentLowFps_ = {};
    Publish();
    return true;
}

void FakeFrameProvider::SetTarget(const FrameTarget& target)
{
    status_.target = target;
    status_.lastSampleTickMs = 0;
    status_.sampleAgeMs = 0;
    samples_.clear();
    applicationFps_ = {};
    displayedFps_ = {};
    onePercentLowFps_ = {};
    Publish();
}

void FakeFrameProvider::Stop() noexcept
{
    status_.state = FrameProviderState::Stopped;
    status_.target = {};
    status_.lastSampleTickMs = 0;
    status_.sampleAgeMs = 0;
    samples_.clear();
    applicationFps_ = {};
    displayedFps_ = {};
    onePercentLowFps_ = {};
    Publish();
}

void FakeFrameProvider::SetDiagnosticCaptureEnabled(bool enabled) noexcept
{
    diagnosticCaptureEnabled_ = enabled;
    if (!enabled)
        samples_.clear();
    Publish();
}

std::shared_ptr<const FrameProviderSnapshot>
FakeFrameProvider::ReadSnapshot() const noexcept
{
    return published_.load(std::memory_order_acquire);
}

FrameProviderStatus FakeFrameProvider::ReadStatus() const
{
    FrameProviderStatus status = status_;
    if (status.lastSampleTickMs != 0) {
        status.sampleAgeMs = fpsoverlay::time::ElapsedMs(
            fpsoverlay::time::MonotonicNowMs(), status.lastSampleTickMs);
    }
    return status;
}

std::vector<FrameSample> FakeFrameProvider::DrainSamples(
    std::size_t maximumSamples)
{
    const std::size_t count = (std::min)(maximumSamples, samples_.size());
    std::vector<FrameSample> result(samples_.begin(), samples_.begin() + count);
    samples_.erase(samples_.begin(), samples_.begin() + count);
    status_.diagnosticQueueLength = samples_.size();
    Publish();
    return result;
}

void FakeFrameProvider::Push(const FrameSample& sample)
{
    ++status_.sampleCount;
    status_.lastSampleTickMs = fpsoverlay::time::MonotonicNowMs();
    if (sample.outcome == FrameOutcome::Dropped)
        ++status_.droppedFrames;
    if (sample.outcome == FrameOutcome::Repeated)
        ++status_.repeatedFrames;
    if (sample.quality == SampleQuality::Invalid)
        ++status_.invalidSamples;
    if (diagnosticCaptureEnabled_)
        samples_.push_back(sample);
    status_.diagnosticQueueLength = samples_.size();
    Publish();
}

void FakeFrameProvider::SetState(FrameProviderState state,
                                 const std::string& detail)
{
    status_.state = state;
    status_.detail = detail;
    Publish();
}

void FakeFrameProvider::SetFrameMetricsForTest(
    double applicationFps, double onePercentLowFps, double displayedFps)
{
    applicationFps_ = {applicationFps, applicationFps > 0.0};
    onePercentLowFps_ = {onePercentLowFps, onePercentLowFps > 0.0};
    displayedFps_ = {displayedFps, displayedFps > 0.0};
    status_.lastSampleTickMs = fpsoverlay::time::MonotonicNowMs();
    status_.sampleAgeMs = 0;
    Publish();
}

void FakeFrameProvider::Publish()
{
    auto snapshot = std::make_shared<FrameProviderSnapshot>();
    snapshot->status = status_;
    snapshot->applicationFps = applicationFps_;
    snapshot->displayedFps = displayedFps_;
    snapshot->onePercentLowFps = onePercentLowFps_;
    published_.store(std::shared_ptr<const FrameProviderSnapshot>(snapshot),
                     std::memory_order_release);
}

}  // namespace fpsoverlay::telemetry
