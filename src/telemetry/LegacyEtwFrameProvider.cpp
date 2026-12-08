#include "LegacyEtwFrameProvider.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <limits>
#include <mutex>
#include <new>
#include <utility>

#include "../MonotonicClock.h"

namespace fpsoverlay::telemetry {
namespace {

constexpr double kMaximumEtwWindowSeconds = 2.5;
constexpr std::size_t kMaximumDiagnosticSamples = 8192;

struct FrameTimeAccumulator {
    double lastTimestamp = 0.0;
    std::vector<std::uint32_t> counts;
    std::vector<double> sumsMs;
    std::uint64_t totalSamples = 0;

    FrameTimeAccumulator()
        : counts(kFrameTimeBinCount), sumsMs(kFrameTimeBinCount) {}

    void Reset() noexcept
    {
        lastTimestamp = 0.0;
        std::fill(counts.begin(), counts.end(), 0U);
        std::fill(sumsMs.begin(), sumsMs.end(), 0.0);
        totalSamples = 0;
    }

    void Record(double timestampSeconds) noexcept
    {
        if (lastTimestamp > 0.0) {
            const double elapsedMs =
                (timestampSeconds - lastTimestamp) * 1000.0;
            if (elapsedMs > 0.0 && elapsedMs <= 1000.0) {
                const std::size_t bin = (std::min)(
                    kFrameTimeBinCount - 1,
                    static_cast<std::size_t>(elapsedMs / kFrameTimeBinWidthMs));
                ++counts[bin];
                sumsMs[bin] += elapsedMs;
                ++totalSamples;
            }
        }
        lastTimestamp = timestampSeconds;
    }
};

float CalculateOnePercentLow(const FrameTimeAccumulator& accumulator) noexcept
{
    if (accumulator.totalSamples < 30)
        return 0.0f;

    std::uint64_t remaining = (std::max)(
        1ULL, static_cast<std::uint64_t>(
                  std::ceil(static_cast<double>(accumulator.totalSamples) * 0.01)));
    const std::uint64_t requested = remaining;
    double slowFrameTimeSumMs = 0.0;
    for (std::size_t reverse = kFrameTimeBinCount;
         reverse > 0 && remaining > 0; --reverse) {
        const std::size_t index = reverse - 1;
        const std::uint32_t count = accumulator.counts[index];
        if (count == 0)
            continue;
        const std::uint64_t take = (std::min)(
            remaining, static_cast<std::uint64_t>(count));
        slowFrameTimeSumMs += accumulator.sumsMs[index] *
            static_cast<double>(take) / static_cast<double>(count);
        remaining -= take;
    }
    const double averageSlowFrameTimeMs =
        slowFrameTimeSumMs / static_cast<double>(requested);
    const float lowFps = averageSlowFrameTimeMs > 0.0
        ? static_cast<float>(1000.0 / averageSlowFrameTimeMs) : 0.0f;
    return std::isfinite(lowFps) && lowFps > 0.0f ? lowFps : 0.0f;
}

}  // namespace

class LegacyEtwFrameProvider::Impl {
public:
    Impl()
    {
        auto snapshot = std::make_shared<FrameProviderSnapshot>();
        snapshot->status.source = FrameSource::LegacyEtw;
        snapshot->status.state = FrameProviderState::Stopped;
        published_.store(std::move(snapshot), std::memory_order_relaxed);
    }

    bool Start(const FrameTarget& target)
    {
        running_.store(true, std::memory_order_release);
        SetTarget(target);
        PublishSnapshot();
        return true;
    }

    void SetTarget(const FrameTarget& target)
    {
        const std::uint32_t previousProcessId =
            targetProcessId_.load(std::memory_order_acquire);
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = target;
        }
        targetProcessId_.store(target.processId, std::memory_order_release);
        if (previousProcessId == target.processId) {
            PublishSnapshot();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            diagnosticSamples_.clear();
            lastDiagnosticTimestampNs_ = 0;
        }
        lastSampleTick_.store(0, std::memory_order_release);
        sampleCount_.store(0, std::memory_order_relaxed);
        invalidSamples_.store(0, std::memory_order_relaxed);
        diagnosticQueueDrops_.store(0, std::memory_order_relaxed);
        estimatedCpuTimeNs_.store(0, std::memory_order_relaxed);
        Reset();
    }

    void Stop() noexcept
    {
        const std::uint64_t start = fpsoverlay::time::MonotonicNowMs();
        running_.store(false, std::memory_order_release);
        targetProcessId_.store(0, std::memory_order_release);
        applicationFps_.store(0.0f, std::memory_order_relaxed);
        applicationFpsTick_.store(0, std::memory_order_release);
        onePercentLow_.store(0.0f, std::memory_order_relaxed);
        frameTimeSamples_.store(0, std::memory_order_relaxed);
        frameTimeProcessId_.store(0, std::memory_order_release);
        resetGeneration_.fetch_add(1, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = {};
            detail_.clear();
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            diagnosticSamples_.clear();
        }
        stopDurationMs_.store(
            fpsoverlay::time::ElapsedMs(fpsoverlay::time::MonotonicNowMs(), start),
            std::memory_order_relaxed);
        PublishSnapshot();
    }

    void SetDiagnosticCaptureEnabled(bool enabled) noexcept
    {
        diagnosticCaptureEnabled_.store(enabled, std::memory_order_release);
        if (!enabled) {
            std::lock_guard<std::mutex> lock(queueMutex_);
            diagnosticSamples_.clear();
        }
    }

    void Reset() noexcept
    {
        applicationFps_.store(0.0f, std::memory_order_relaxed);
        applicationFpsTick_.store(0, std::memory_order_release);
        onePercentLow_.store(0.0f, std::memory_order_relaxed);
        frameTimeSamples_.store(0, std::memory_order_relaxed);
        frameTimeProcessId_.store(0, std::memory_order_release);
        resetGeneration_.fetch_add(1, std::memory_order_release);
        PublishSnapshot();
    }

    void OnPresent(std::uint32_t processId, LegacyPresentSource source,
                   double timestampSeconds) noexcept
    {
        if (!running_.load(std::memory_order_relaxed) || processId == 0 ||
            processId != targetProcessId_.load(std::memory_order_relaxed)) {
            return;
        }
        if (!std::isfinite(timestampSeconds) || timestampSeconds <= 0.0) {
            invalidSamples_.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        const bool measure = diagnosticCaptureEnabled_.load(std::memory_order_relaxed);
        const auto processingStart = measure
            ? std::chrono::steady_clock::now()
            : std::chrono::steady_clock::time_point{};

        const std::uint64_t nowMs = fpsoverlay::time::MonotonicNowMs();
        lastSampleTick_.store(nowMs, std::memory_order_release);
        sampleCount_.fetch_add(1, std::memory_order_relaxed);
        CaptureDiagnosticSample(processId, source, timestampSeconds);

        const std::uint64_t resetGeneration =
            resetGeneration_.load(std::memory_order_acquire);
        if (resetGeneration != seenResetGeneration_) {
            seenResetGeneration_ = resetGeneration;
            ++frameTimeSegment_;
            lastProcessId_ = processId;
            dxgiCount_ = 0;
            d3d9Count_ = 0;
            dxgKrnlCount_ = 0;
            startTimestamp_ = timestampSeconds;
            dxgiFrameTimes_.Reset();
            d3d9FrameTimes_.Reset();
            dxgKrnlFrameTimes_.Reset();
            onePercentLow_.store(0.0f, std::memory_order_relaxed);
            frameTimeSamples_.store(0, std::memory_order_relaxed);
            frameTimeProcessId_.store(processId, std::memory_order_release);
            PublishSnapshot();
            FinishMeasurement(measure, processingStart);
            return;
        }

        if (processId != lastProcessId_) {
            lastProcessId_ = processId;
            ++frameTimeSegment_;
            dxgiCount_ = 0;
            d3d9Count_ = 0;
            dxgKrnlCount_ = 0;
            startTimestamp_ = timestampSeconds;
            dxgiFrameTimes_.Reset();
            d3d9FrameTimes_.Reset();
            dxgKrnlFrameTimes_.Reset();
            onePercentLow_.store(0.0f, std::memory_order_relaxed);
            frameTimeSamples_.store(0, std::memory_order_relaxed);
            frameTimeProcessId_.store(processId, std::memory_order_release);
            PublishSnapshot();
            FinishMeasurement(measure, processingStart);
            return;
        }

        switch (source) {
        case LegacyPresentSource::Dxgi:
            dxgiFrameTimes_.Record(timestampSeconds);
            ++dxgiCount_;
            break;
        case LegacyPresentSource::D3D9:
            d3d9FrameTimes_.Record(timestampSeconds);
            ++d3d9Count_;
            break;
        case LegacyPresentSource::DxgKrnl:
            dxgKrnlFrameTimes_.Record(timestampSeconds);
            ++dxgKrnlCount_;
            break;
        }

        const double elapsed = timestampSeconds - startTimestamp_;
        if (elapsed > kMaximumEtwWindowSeconds) {
            dxgiCount_ = 0;
            d3d9Count_ = 0;
            dxgKrnlCount_ = 0;
            startTimestamp_ = timestampSeconds;
            applicationFps_.store(0.0f, std::memory_order_relaxed);
            applicationFpsTick_.store(0, std::memory_order_release);
            PublishSnapshot();
            FinishMeasurement(measure, processingStart);
            return;
        }

        if (elapsed >= 1.0) {
            int frameCount = 0;
            const FrameTimeAccumulator* selectedFrameTimes = nullptr;
            std::uint32_t selectedSource = 0;
            if (d3d9Count_ > 0) {
                frameCount = d3d9Count_;
                selectedFrameTimes = &d3d9FrameTimes_;
                selectedSource = 1;
            } else if (dxgiCount_ > 0) {
                frameCount = dxgiCount_;
                selectedFrameTimes = &dxgiFrameTimes_;
                selectedSource = 2;
            } else if (dxgKrnlCount_ > 0) {
                const float potentialFps =
                    static_cast<float>(dxgKrnlCount_) / static_cast<float>(elapsed);
                if (potentialFps >= 20.0f) {
                    frameCount = dxgKrnlCount_;
                    selectedFrameTimes = &dxgKrnlFrameTimes_;
                    selectedSource = 3;
                }
            }

            if (frameCount >= 2 && selectedFrameTimes != nullptr) {
                applicationFps_.store(
                    static_cast<float>(frameCount) / static_cast<float>(elapsed),
                    std::memory_order_relaxed);
                applicationFpsTick_.store(nowMs, std::memory_order_release);
                PublishFrameTimeStats(processId, selectedSource,
                                      *selectedFrameTimes);
            } else {
                applicationFps_.store(0.0f, std::memory_order_relaxed);
                applicationFpsTick_.store(0, std::memory_order_release);
            }

            dxgiCount_ = 0;
            d3d9Count_ = 0;
            dxgKrnlCount_ = 0;
            startTimestamp_ = timestampSeconds;
            PublishSnapshot();
        }
        FinishMeasurement(measure, processingStart);
    }

    float ReadFreshApplicationFps(std::uint64_t maximumAgeMs) const noexcept
    {
        const std::uint64_t sampleTick =
            applicationFpsTick_.load(std::memory_order_acquire);
        const std::uint64_t now = fpsoverlay::time::MonotonicNowMs();
        if (sampleTick == 0 || now < sampleTick || now - sampleTick > maximumAgeMs)
            return 0.0f;
        const float fps = applicationFps_.load(std::memory_order_relaxed);
        return std::isfinite(fps) && fps > 0.0f ? fps : 0.0f;
    }

    std::shared_ptr<const FrameProviderSnapshot> ReadSnapshot() const noexcept
    {
        return published_.load(std::memory_order_acquire);
    }

    FrameProviderStatus ReadStatus() const
    {
        FrameProviderStatus status;
        status.source = FrameSource::LegacyEtw;
        status.target = ReadTarget();
        status.lastSampleTickMs = lastSampleTick_.load(std::memory_order_acquire);
        status.sampleAgeMs = status.lastSampleTickMs == 0
            ? 0
            : fpsoverlay::time::ElapsedMs(
                  fpsoverlay::time::MonotonicNowMs(), status.lastSampleTickMs);
        status.sampleCount = sampleCount_.load(std::memory_order_relaxed);
        status.samplesPerSecond =
            static_cast<double>(applicationFps_.load(std::memory_order_relaxed));
        status.invalidSamples = invalidSamples_.load(std::memory_order_relaxed);
        status.diagnosticQueueDrops =
            diagnosticQueueDrops_.load(std::memory_order_relaxed);
        status.estimatedCpuTimeNs =
            estimatedCpuTimeNs_.load(std::memory_order_relaxed);
        status.stopDurationMs = stopDurationMs_.load(std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            status.diagnosticQueueLength = diagnosticSamples_.size();
        }
        status.estimatedMemoryBytes = EstimateMemoryBytes(status.diagnosticQueueLength);
        if (!running_.load(std::memory_order_acquire)) {
            status.state = FrameProviderState::Stopped;
        } else if (status.target.processId == 0) {
            status.state = FrameProviderState::NoData;
            status.detail = "waiting for game target";
        } else if (status.lastSampleTickMs == 0 || status.sampleAgeMs > 5000) {
            status.state = FrameProviderState::NoData;
            status.detail = "no recent legacy ETW present event";
        } else {
            status.state = FrameProviderState::Running;
        }
        return status;
    }

    std::vector<FrameSample> DrainSamples(std::size_t maximumSamples)
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        const std::size_t count = (std::min)(maximumSamples, diagnosticSamples_.size());
        std::vector<FrameSample> result;
        result.reserve(count);
        for (std::size_t index = 0; index < count; ++index) {
            result.push_back(std::move(diagnosticSamples_.front()));
            diagnosticSamples_.pop_front();
        }
        return result;
    }

private:
    FrameTarget ReadTarget() const
    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        return target_;
    }

    void CaptureDiagnosticSample(std::uint32_t processId,
                                 LegacyPresentSource source,
                                 double timestampSeconds) noexcept
    {
        if (!diagnosticCaptureEnabled_.load(std::memory_order_relaxed))
            return;

        FrameSample sample;
        sample.processId = processId;
        sample.monotonicTimestampNs = static_cast<std::uint64_t>(
            timestampSeconds * 1000000000.0);
        sample.applicationSubmitted = true;
        sample.source = FrameSource::LegacyEtw;
        sample.quality = SampleQuality::Partial;
        sample.outcome = FrameOutcome::Unknown;
        if (source == LegacyPresentSource::DxgKrnl)
            sample.quality = SampleQuality::Partial;

        std::lock_guard<std::mutex> lock(queueMutex_);
        if (lastDiagnosticTimestampNs_ != 0) {
            if (sample.monotonicTimestampNs == lastDiagnosticTimestampNs_)
                sample.quality = SampleQuality::DuplicateTimestamp;
            else if (sample.monotonicTimestampNs < lastDiagnosticTimestampNs_)
                sample.quality = SampleQuality::OutOfOrderTimestamp;
        }
        lastDiagnosticTimestampNs_ = sample.monotonicTimestampNs;
        if (sample.quality == SampleQuality::DuplicateTimestamp ||
            sample.quality == SampleQuality::OutOfOrderTimestamp) {
            invalidSamples_.fetch_add(1, std::memory_order_relaxed);
        }
        if (diagnosticSamples_.size() >= kMaximumDiagnosticSamples) {
            diagnosticSamples_.pop_front();
            diagnosticQueueDrops_.fetch_add(1, std::memory_order_relaxed);
        }
        diagnosticSamples_.push_back(std::move(sample));
    }

    void PublishFrameTimeStats(std::uint32_t processId, std::uint32_t source,
                               const FrameTimeAccumulator& accumulator)
    {
        auto histogram = std::make_shared<FrameTimeHistogram>();
        histogram->processId = processId;
        histogram->segment = frameTimeSegment_;
        histogram->totalSamples = accumulator.totalSamples;
        histogram->sourceId = source;
        histogram->counts = accumulator.counts;
        histogram->sumsMs = accumulator.sumsMs;
        publishedHistogram_.store(
            std::shared_ptr<const FrameTimeHistogram>(std::move(histogram)),
            std::memory_order_release);
        histogramSequence_.fetch_add(1, std::memory_order_release);

        onePercentLow_.store(CalculateOnePercentLow(accumulator),
                             std::memory_order_relaxed);
        frameTimeSamples_.store(accumulator.totalSamples,
                                std::memory_order_relaxed);
        frameTimeProcessId_.store(processId, std::memory_order_release);
    }

    void PublishSnapshot() noexcept
    {
        try {
            auto snapshot = std::make_shared<FrameProviderSnapshot>();
            snapshot->status = ReadStatus();
            const float applicationFps =
                applicationFps_.load(std::memory_order_relaxed);
            const std::uint64_t applicationFpsTick =
                applicationFpsTick_.load(std::memory_order_acquire);
            snapshot->applicationFps.available =
                applicationFpsTick != 0 && std::isfinite(applicationFps) &&
                applicationFps > 0.0f;
            snapshot->applicationFps.value = applicationFps;
            const float low = onePercentLow_.load(std::memory_order_relaxed);
            snapshot->onePercentLowFps.available =
                frameTimeSamples_.load(std::memory_order_relaxed) >= 30 &&
                std::isfinite(low) && low > 0.0f;
            snapshot->onePercentLowFps.value = low;
            snapshot->frameTimeSampleCount =
                frameTimeSamples_.load(std::memory_order_relaxed);
            snapshot->frameTimeStatsProcessId =
                frameTimeProcessId_.load(std::memory_order_acquire);
            snapshot->frameTimeHistogramSequence =
                histogramSequence_.load(std::memory_order_acquire);
            snapshot->frameTimeHistogram =
                publishedHistogram_.load(std::memory_order_acquire);
            published_.store(
                std::shared_ptr<const FrameProviderSnapshot>(snapshot),
                std::memory_order_release);
        } catch (const std::bad_alloc&) {
            invalidSamples_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void FinishMeasurement(
        bool measured, std::chrono::steady_clock::time_point start) noexcept
    {
        if (!measured)
            return;
        const auto elapsed = std::chrono::steady_clock::now() - start;
        estimatedCpuTimeNs_.fetch_add(
            static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()),
            std::memory_order_relaxed);
    }

    std::uint64_t EstimateMemoryBytes(std::size_t queueLength) const noexcept
    {
        const std::uint64_t histogramBytes = static_cast<std::uint64_t>(
            3 * kFrameTimeBinCount *
            (sizeof(std::uint32_t) + sizeof(double)));
        return sizeof(*this) + histogramBytes +
               static_cast<std::uint64_t>(queueLength * sizeof(FrameSample));
    }

    std::atomic<bool> running_{false};
    std::atomic<bool> diagnosticCaptureEnabled_{false};
    std::atomic<std::uint32_t> targetProcessId_{0};
    mutable std::mutex metadataMutex_;
    FrameTarget target_;
    std::string detail_;

    std::atomic<float> applicationFps_{0.0f};
    std::atomic<std::uint64_t> applicationFpsTick_{0};
    std::atomic<float> onePercentLow_{0.0f};
    std::atomic<std::uint64_t> frameTimeSamples_{0};
    std::atomic<std::uint32_t> frameTimeProcessId_{0};
    std::atomic<std::uint64_t> resetGeneration_{0};
    std::atomic<std::uint64_t> histogramSequence_{0};
    std::atomic<std::shared_ptr<const FrameTimeHistogram>> publishedHistogram_;
    std::atomic<std::shared_ptr<const FrameProviderSnapshot>> published_;

    std::atomic<std::uint64_t> lastSampleTick_{0};
    std::atomic<std::uint64_t> sampleCount_{0};
    std::atomic<std::uint64_t> invalidSamples_{0};
    std::atomic<std::uint64_t> diagnosticQueueDrops_{0};
    std::atomic<std::uint64_t> estimatedCpuTimeNs_{0};
    std::atomic<std::uint64_t> stopDurationMs_{0};
    mutable std::mutex queueMutex_;
    std::deque<FrameSample> diagnosticSamples_;

    // ETW consumer thread-owned accumulator state.
    std::uint32_t lastProcessId_ = 0;
    double startTimestamp_ = 0.0;
    int dxgiCount_ = 0;
    int d3d9Count_ = 0;
    int dxgKrnlCount_ = 0;
    FrameTimeAccumulator dxgiFrameTimes_;
    FrameTimeAccumulator d3d9FrameTimes_;
    FrameTimeAccumulator dxgKrnlFrameTimes_;
    std::uint64_t seenResetGeneration_ = 0;
    std::uint64_t frameTimeSegment_ = 1;
    std::uint64_t lastDiagnosticTimestampNs_ = 0;
};

LegacyEtwFrameProvider::LegacyEtwFrameProvider()
    : impl_(std::make_unique<Impl>()) {}

LegacyEtwFrameProvider::~LegacyEtwFrameProvider() = default;

bool LegacyEtwFrameProvider::Start(const FrameTarget& target)
{
    return impl_->Start(target);
}

void LegacyEtwFrameProvider::SetTarget(const FrameTarget& target)
{
    impl_->SetTarget(target);
}

void LegacyEtwFrameProvider::Stop() noexcept
{
    impl_->Stop();
}

void LegacyEtwFrameProvider::SetDiagnosticCaptureEnabled(bool enabled) noexcept
{
    impl_->SetDiagnosticCaptureEnabled(enabled);
}

std::shared_ptr<const FrameProviderSnapshot>
LegacyEtwFrameProvider::ReadSnapshot() const noexcept
{
    return impl_->ReadSnapshot();
}

FrameProviderStatus LegacyEtwFrameProvider::ReadStatus() const
{
    return impl_->ReadStatus();
}

std::vector<FrameSample> LegacyEtwFrameProvider::DrainSamples(
    std::size_t maximumSamples)
{
    return impl_->DrainSamples(maximumSamples);
}

void LegacyEtwFrameProvider::ResetForCurrentTarget() noexcept
{
    impl_->Reset();
}

void LegacyEtwFrameProvider::OnPresent(std::uint32_t processId,
                                       LegacyPresentSource source,
                                       double timestampSeconds) noexcept
{
    impl_->OnPresent(processId, source, timestampSeconds);
}

float LegacyEtwFrameProvider::ReadFreshApplicationFps(
    std::uint64_t maximumAgeMs) const noexcept
{
    return impl_->ReadFreshApplicationFps(maximumAgeMs);
}

bool RunLegacyEtwProviderSelfTests()
{
    LegacyEtwFrameProvider provider;
    constexpr std::uint32_t firstProcessId = 7001;
    constexpr std::uint32_t secondProcessId = 7002;
    if (!provider.Start({firstProcessId, "golden.exe"}))
        return false;
    provider.SetDiagnosticCaptureEnabled(true);

    double timestamp = 1.0;
    for (int index = 0; index < 140; ++index) {
        provider.OnPresent(firstProcessId, LegacyPresentSource::Dxgi, timestamp);
        timestamp += 0.016;
    }

    const auto golden = provider.ReadSnapshot();
    if (!golden || !golden->applicationFps.available ||
        std::abs(golden->applicationFps.value - 62.5) > 0.001 ||
        !golden->onePercentLowFps.available ||
        std::abs(golden->onePercentLowFps.value - 62.5) > 0.001 ||
        golden->frameTimeSampleCount != 125 ||
        !golden->frameTimeHistogram ||
        golden->frameTimeHistogram->sourceId != 2) {
        return false;
    }

    provider.OnPresent(firstProcessId, LegacyPresentSource::Dxgi,
                       timestamp + 30.0);
    if (provider.ReadFreshApplicationFps() != 0.0f)
        return false;

    provider.SetTarget({secondProcessId, "second.exe"});
    const auto switched = provider.ReadSnapshot();
    if (!switched || switched->applicationFps.available ||
        switched->frameTimeStatsProcessId != 0 ||
        provider.ReadStatus().target.processId != secondProcessId) {
        return false;
    }

    provider.OnPresent(secondProcessId, LegacyPresentSource::Dxgi, 100.0);
    provider.OnPresent(secondProcessId, LegacyPresentSource::Dxgi, 100.0);
    provider.OnPresent(secondProcessId, LegacyPresentSource::Dxgi, 99.0);
    const auto diagnostic = provider.DrainSamples(8);
    if (diagnostic.size() < 3 ||
        diagnostic[diagnostic.size() - 2].quality !=
            SampleQuality::DuplicateTimestamp ||
        diagnostic.back().quality != SampleQuality::OutOfOrderTimestamp) {
        return false;
    }

    provider.Stop();
    return provider.ReadStatus().state == FrameProviderState::Stopped;
}

}  // namespace fpsoverlay::telemetry
