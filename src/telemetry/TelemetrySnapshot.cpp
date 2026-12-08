#include "TelemetrySnapshot.h"

#include <atomic>
#include <cmath>
#include <thread>

#include "../MonotonicClock.h"

namespace fpsoverlay::telemetry {

TelemetrySnapshotPublisher::TelemetrySnapshotPublisher()
{
    TelemetrySnapshot initial;
    initial.publishedAtTickMs = fpsoverlay::time::MonotonicNowMs();
    published_.store(
        std::make_shared<const TelemetrySnapshot>(std::move(initial)),
        std::memory_order_relaxed);
}

void TelemetrySnapshotPublisher::Publish(TelemetrySnapshot snapshot)
{
    snapshot.sequence = nextSequence_++;
    snapshot.publishedAtTickMs = fpsoverlay::time::MonotonicNowMs();
    auto immutable = std::make_shared<const TelemetrySnapshot>(std::move(snapshot));
    published_.store(std::move(immutable), std::memory_order_release);
}

std::shared_ptr<const TelemetrySnapshot>
TelemetrySnapshotPublisher::Read() const noexcept
{
    return published_.load(std::memory_order_acquire);
}

TelemetryMetric MakeTelemetryMetric(
    double value, bool available, TelemetryMetricSource source,
    SampleQuality quality, std::uint64_t sampledAtTickMs,
    std::uint64_t publishedAtTickMs, std::uint64_t staleAfterMs) noexcept
{
    TelemetryMetric metric;
    metric.value = value;
    metric.available = available && std::isfinite(value);
    metric.source = source;
    metric.quality = metric.available ? quality : SampleQuality::Invalid;
    metric.sampledAtTickMs = sampledAtTickMs;
    const std::uint64_t now = publishedAtTickMs != 0
        ? publishedAtTickMs : fpsoverlay::time::MonotonicNowMs();
    if (metric.available && sampledAtTickMs != 0) {
        metric.sampleAgeMs = fpsoverlay::time::ElapsedMs(now, sampledAtTickMs);
        metric.freshness = metric.sampleAgeMs <= staleAfterMs
            ? TelemetryFreshness::Fresh : TelemetryFreshness::Stale;
    }
    return metric;
}

bool RunTelemetrySnapshotConcurrencySelfTest()
{
    TelemetrySnapshotPublisher publisher;
    std::atomic<bool> start{false};
    std::atomic<bool> failed{false};

    std::thread reader([&]() {
        while (!start.load(std::memory_order_acquire))
            std::this_thread::yield();
        std::uint64_t lastSequence = 0;
        for (int index = 0; index < 20000; ++index) {
            const auto snapshot = publisher.Read();
            if (!snapshot || snapshot->sequence < lastSequence) {
                failed.store(true, std::memory_order_release);
                return;
            }
            lastSequence = snapshot->sequence;
        }
    });

    start.store(true, std::memory_order_release);
    for (int index = 0; index < 500; ++index) {
        TelemetrySnapshot snapshot;
        snapshot.target.processId = static_cast<std::uint32_t>(index + 1);
        snapshot.cpuUsagePercent = MakeTelemetryMetric(
            static_cast<double>(index), true,
            TelemetryMetricSource::CompatibilityCache, SampleQuality::Good,
            fpsoverlay::time::MonotonicNowMs());
        publisher.Publish(std::move(snapshot));
    }
    reader.join();

    const auto finalSnapshot = publisher.Read();
    return !failed.load(std::memory_order_acquire) && finalSnapshot &&
           finalSnapshot->sequence == 500 &&
           finalSnapshot->target.processId == 500;
}

}  // namespace fpsoverlay::telemetry
