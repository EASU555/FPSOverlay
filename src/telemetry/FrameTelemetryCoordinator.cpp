#include "FrameTelemetryCoordinator.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <new>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "../MonotonicClock.h"

namespace fpsoverlay::telemetry {
namespace {

constexpr std::size_t kMaximumWriterQueueLines = 16384;
constexpr std::uint64_t kMaximumComparisonBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaximumComparisonDurationMs = 2ULL * 60ULL * 60ULL * 1000ULL;
constexpr std::uint64_t kPresentMonRetryMs = 10000;
constexpr std::uint64_t kPresentMonOfficialFreshnessMs = 2500;

bool PresentMonCollectorCanRemainRunning(FrameProviderState state) noexcept
{
    return state == FrameProviderState::Running ||
           state == FrameProviderState::Starting ||
           state == FrameProviderState::NoData;
}

std::string JsonEscape(const std::string& value)
{
    std::ostringstream output;
    for (const unsigned char ch : value) {
        switch (ch) {
        case '"': output << "\\\""; break;
        case '\\': output << "\\\\"; break;
        case '\b': output << "\\b"; break;
        case '\f': output << "\\f"; break;
        case '\n': output << "\\n"; break;
        case '\r': output << "\\r"; break;
        case '\t': output << "\\t"; break;
        default:
            if (ch < 0x20) {
                output << "\\u" << std::hex << std::setw(4)
                       << std::setfill('0') << static_cast<unsigned int>(ch)
                       << std::dec;
            } else {
                output << static_cast<char>(ch);
            }
            break;
        }
    }
    return output.str();
}

std::string SanitizeFileComponent(const std::string& value)
{
    std::string result = value.empty() ? "unknown" : value;
    constexpr char invalid[] = "<>:\"/\\|?*";
    for (char& ch : result) {
        if (static_cast<unsigned char>(ch) < 0x20 ||
            std::strchr(invalid, ch) != nullptr) {
            ch = '_';
        }
    }
    while (!result.empty() && (result.back() == ' ' || result.back() == '.'))
        result.pop_back();
    if (result.empty())
        result = "unknown";
    return result;
}

std::wstring Utf8ToWide(const std::string& value)
{
    if (value.empty())
        return L"unknown";
    const int length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0)
        return L"unknown";
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), result.data(), length) != length) {
        return L"unknown";
    }
    return result;
}

bool IsProcessAlive(std::uint32_t processId) noexcept
{
    if (processId == 0)
        return false;
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                 FALSE, processId);
    if (process == nullptr)
        return GetLastError() == ERROR_ACCESS_DENIED;
    const DWORD wait = WaitForSingleObject(process, 0);
    CloseHandle(process);
    return wait == WAIT_TIMEOUT;
}

std::string SerializeFrame(const FrameSample& sample);

struct ShadowWriterRecord {
    bool frameRecord = false;
    FrameSample frame;
    std::string line;
};

double MetricValueOrZero(const OptionalFrameMetric& metric) noexcept
{
    return metric.available ? metric.value : 0.0;
}

class ShadowComparisonWriter {
public:
    ~ShadowComparisonWriter()
    {
        Stop();
    }

    bool Start(const std::filesystem::path& directory,
               const FrameTarget& target, const std::string& applicationVersion)
    {
        Stop();
        SYSTEMTIME local = {};
        GetLocalTime(&local);
        wchar_t stamp[32] = {};
        swprintf_s(stamp, L"%04u%02u%02u-%02u%02u%02u",
                   local.wYear, local.wMonth, local.wDay,
                   local.wHour, local.wMinute, local.wSecond);
        const std::filesystem::path fileName =
            std::wstring(stamp) + L"_" +
            Utf8ToWide(SanitizeFileComponent(target.processName)) +
            L"_" + std::to_wstring(target.processId) + L".jsonl";
        {
            std::lock_guard<std::mutex> lock(mutex_);
            path_ = directory / fileName;
            target_ = target;
            applicationVersion_ = applicationVersion;
            stopRequested_ = false;
            accepting_ = true;
            detail_ = "starting";
            queue_.clear();
            startedAtTickMs_ = fpsoverlay::time::MonotonicNowMs();
        }
        bytesWritten_.store(0, std::memory_order_relaxed);
        queueDrops_.store(0, std::memory_order_relaxed);
        try {
            thread_ = std::thread([this]() { Worker(); });
        } catch (const std::system_error& error) {
            std::lock_guard<std::mutex> lock(mutex_);
            accepting_ = false;
            detail_ = std::string("writer thread failed: ") + error.what();
            return false;
        }
        return true;
    }

    void Stop() noexcept
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
            accepting_ = false;
        }
        condition_.notify_all();
        if (thread_.joinable())
            thread_.join();
    }

    void Enqueue(std::string line)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_)
            return;
        if (queue_.size() >= kMaximumWriterQueueLines) {
            queue_.pop_front();
            queueDrops_.fetch_add(1, std::memory_order_relaxed);
        }
        ShadowWriterRecord record;
        record.line = std::move(line);
        queue_.push_back(std::move(record));
        condition_.notify_one();
    }

    void EnqueueFrame(FrameSample sample)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!accepting_)
            return;
        if (queue_.size() >= kMaximumWriterQueueLines) {
            queue_.pop_front();
            queueDrops_.fetch_add(1, std::memory_order_relaxed);
        }
        ShadowWriterRecord record;
        record.frameRecord = true;
        record.frame = std::move(sample);
        queue_.push_back(std::move(record));
        condition_.notify_one();
    }

    [[nodiscard]] std::filesystem::path Path() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return path_;
    }

    [[nodiscard]] std::string Detail() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return detail_;
    }

    [[nodiscard]] std::uint64_t QueueDrops() const noexcept
    {
        return queueDrops_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t BytesWritten() const noexcept
    {
        return bytesWritten_.load(std::memory_order_relaxed);
    }

private:
    void Worker() noexcept
    {
        std::filesystem::path path;
        FrameTarget target;
        std::string version;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            path = path_;
            target = target_;
            version = applicationVersion_;
        }
        std::error_code directoryError;
        std::filesystem::create_directories(path.parent_path(), directoryError);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (directoryError || !output) {
            std::lock_guard<std::mutex> lock(mutex_);
            accepting_ = false;
            detail_ = "unable to create comparison file";
            return;
        }
        const unsigned char bom[] = {0xEF, 0xBB, 0xBF};
        output.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        std::ostringstream metadata;
        metadata << "{\"record_type\":\"metadata\",\"application_version\":\""
                 << JsonEscape(version)
                 << "\",\"legacy_algorithm\":\"" << kLegacyFrameAlgorithmVersion
                 << "\",\"shadow_algorithm\":\"" << kPresentMonFrameAlgorithmVersion
                 << "\",\"presentmon_version\":\"" << kPresentMonVersion
                 << "\",\"presentmon_commit\":\"" << kPresentMonCommit
                 << "\",\"reason\":\"session_start\""
                 << ",\"target_pid\":" << target.processId
                 << ",\"target_process\":\"" << JsonEscape(target.processName)
                 << "\"}\n";
        const std::string metadataLine = metadata.str();
        output.write(metadataLine.data(),
                     static_cast<std::streamsize>(metadataLine.size()));
        bytesWritten_.store(sizeof(bom) + metadataLine.size(),
                            std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            detail_ = "recording";
        }

        for (;;) {
            std::vector<ShadowWriterRecord> batch;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait_for(lock, std::chrono::milliseconds(250), [&]() {
                    return stopRequested_ || !accepting_ || queue_.size() >= 256;
                });
                const std::size_t count = (std::min)(queue_.size(),
                                                      static_cast<std::size_t>(512));
                batch.reserve(count);
                for (std::size_t index = 0; index < count; ++index) {
                    batch.push_back(std::move(queue_.front()));
                    queue_.pop_front();
                }
                if ((stopRequested_ || !accepting_) &&
                    batch.empty() && queue_.empty())
                    break;
            }
            for (ShadowWriterRecord& record : batch) {
                const std::string line = record.frameRecord
                    ? SerializeFrame(record.frame)
                    : std::move(record.line);
                const std::uint64_t projected =
                    bytesWritten_.load(std::memory_order_relaxed) + line.size() + 1;
                const std::uint64_t elapsed = fpsoverlay::time::ElapsedMs(
                    fpsoverlay::time::MonotonicNowMs(), startedAtTickMs_);
                if (projected > kMaximumComparisonBytes ||
                    elapsed > kMaximumComparisonDurationMs) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    accepting_ = false;
                    queue_.clear();
                    detail_ = projected > kMaximumComparisonBytes
                        ? "stopped at 64 MiB limit"
                        : "stopped at two-hour limit";
                    break;
                }
                output.write(line.data(), static_cast<std::streamsize>(line.size()));
                output.put('\n');
                if (!output) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    accepting_ = false;
                    queue_.clear();
                    detail_ = "comparison write failed";
                    break;
                }
                bytesWritten_.store(projected, std::memory_order_relaxed);
            }
            output.flush();
        }
        output.flush();
    }

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<ShadowWriterRecord> queue_;
    std::thread thread_;
    bool stopRequested_ = false;
    bool accepting_ = false;
    std::filesystem::path path_;
    FrameTarget target_;
    std::string applicationVersion_;
    std::string detail_ = "stopped";
    std::uint64_t startedAtTickMs_ = 0;
    std::atomic<std::uint64_t> queueDrops_{0};
    std::atomic<std::uint64_t> bytesWritten_{0};
};

std::string SerializeFrame(const FrameSample& sample)
{
    std::ostringstream output;
    output << std::fixed << std::setprecision(4)
           << "{\"record_type\":\"frame\",\"source\":\""
           << ToString(sample.source) << "\",\"timestamp_ns\":"
           << sample.monotonicTimestampNs << ",\"pid\":" << sample.processId
           << ",\"swap_chain\":" << sample.swapChainId
           << ",\"app_submitted\":"
           << (sample.applicationSubmitted ? "true" : "false")
           << ",\"outcome\":\"" << ToString(sample.outcome)
           << "\",\"quality\":\"" << ToString(sample.quality)
           << "\",\"present_mode\":\"" << ToString(sample.presentMode)
           << "\",\"cpu_frame_ms\":";
    if (sample.cpuFrameTimeMs.available)
        output << sample.cpuFrameTimeMs.value;
    else
        output << "null";
    output << ",\"gpu_busy_ms\":";
    if (sample.gpuBusyMs.available)
        output << sample.gpuBusyMs.value;
    else
        output << "null";
    output << ",\"gpu_wait_ms\":";
    if (sample.gpuWaitMs.available)
        output << sample.gpuWaitMs.value;
    else
        output << "null";
    output << ",\"displayed_time_ms\":";
    if (sample.displayedTimeMs.available)
        output << sample.displayedTimeMs.value;
    else
        output << "null";
    output << '}';
    return output.str();
}

std::string SerializeLifecycle(const char* reason,
                               std::uint32_t previousProcessId,
                               std::uint32_t nextProcessId)
{
    std::ostringstream output;
    output << "{\"record_type\":\"lifecycle\",\"timestamp_ms\":"
           << fpsoverlay::time::MonotonicNowMs()
           << ",\"reason\":\"" << JsonEscape(reason ? reason : "unknown")
           << "\",\"previous_pid\":" << previousProcessId
           << ",\"next_pid\":" << nextProcessId << '}';
    return output.str();
}

std::string SerializeSummary(
    const FrameTarget& target, const FrameProviderSnapshot& legacy,
    const FrameProviderSnapshot& shadow, std::uint64_t snapshotPublishNs)
{
    const double legacyFps = MetricValueOrZero(legacy.applicationFps);
    const double shadowFps = MetricValueOrZero(shadow.applicationFps);
    const double absoluteDifference = std::abs(legacyFps - shadowFps);
    const double relativeDifference = legacyFps > 0.0
        ? absoluteDifference / legacyFps : 0.0;
    std::ostringstream output;
    output << std::fixed << std::setprecision(4)
           << "{\"record_type\":\"window\",\"timestamp_ms\":"
           << fpsoverlay::time::MonotonicNowMs()
           << ",\"target_pid\":" << target.processId
           << ",\"target_process\":\"" << JsonEscape(target.processName)
           << "\",\"legacy_state\":\"" << ToString(legacy.status.state)
           << "\",\"presentmon_state\":\"" << ToString(shadow.status.state)
           << "\",\"legacy_fps\":";
    if (legacy.applicationFps.available)
        output << legacy.applicationFps.value;
    else
        output << "null";
    output << ",\"presentmon_app_fps\":";
    if (shadow.applicationFps.available)
        output << shadow.applicationFps.value;
    else
        output << "null";
    output << ",\"presentmon_displayed_fps\":";
    if (shadow.displayedFps.available)
        output << shadow.displayedFps.value;
    else
        output << "null";
    output << ",\"legacy_one_percent_low\":";
    if (legacy.onePercentLowFps.available)
        output << legacy.onePercentLowFps.value;
    else
        output << "null";
    output << ",\"presentmon_one_percent_low\":";
    if (shadow.onePercentLowFps.available)
        output << shadow.onePercentLowFps.value;
    else
        output << "null";
    output << ",\"legacy_samples\":" << legacy.status.sampleCount
           << ",\"presentmon_samples\":" << shadow.status.sampleCount
           << ",\"legacy_samples_per_second\":"
           << legacy.status.samplesPerSecond
           << ",\"presentmon_samples_per_second\":"
           << shadow.status.samplesPerSecond
           << ",\"legacy_sample_age_ms\":" << legacy.status.sampleAgeMs
           << ",\"presentmon_sample_age_ms\":" << shadow.status.sampleAgeMs
           << ",\"legacy_frame_time_samples\":"
           << legacy.frameTimeSampleCount
           << ",\"presentmon_frame_time_samples\":"
           << shadow.frameTimeSampleCount
           << ",\"swap_chain_count\":" << shadow.swapChainCount
           << ",\"present_mode\":\"" << ToString(shadow.presentMode)
           << "\",\"dropped_frames\":" << shadow.status.droppedFrames
           << ",\"repeated_frames\":" << shadow.status.repeatedFrames
           << ",\"absolute_difference\":" << absoluteDifference
           << ",\"relative_difference\":" << relativeDifference
           << ",\"legacy_queue_length\":"
           << legacy.status.diagnosticQueueLength
           << ",\"presentmon_queue_length\":"
           << shadow.status.diagnosticQueueLength
           << ",\"legacy_queue_drops\":"
           << legacy.status.diagnosticQueueDrops
           << ",\"presentmon_queue_drops\":"
           << shadow.status.diagnosticQueueDrops
           << ",\"legacy_cpu_time_ns\":"
           << legacy.status.estimatedCpuTimeNs
           << ",\"presentmon_cpu_time_ns\":"
           << shadow.status.estimatedCpuTimeNs
           << ",\"legacy_memory_bytes\":"
           << legacy.status.estimatedMemoryBytes
           << ",\"presentmon_memory_bytes\":"
           << shadow.status.estimatedMemoryBytes
           << ",\"snapshot_publish_ns\":" << snapshotPublishNs
           << ",\"legacy_detail\":\"" << JsonEscape(legacy.status.detail)
           << "\",\"presentmon_detail\":\""
           << JsonEscape(shadow.status.detail)
           << "\",\"legacy_algorithm\":\"" << kLegacyFrameAlgorithmVersion
           << "\",\"shadow_algorithm\":\"" << kPresentMonFrameAlgorithmVersion
           << "\",\"presentmon_commit\":\"" << kPresentMonCommit << "\"}";
    return output.str();
}

std::shared_ptr<const FrameProviderSnapshot> SnapshotWithCurrentStatus(
    const std::shared_ptr<const FrameProviderSnapshot>& snapshot,
    const FrameProviderStatus& status)
{
    if (!snapshot)
        return nullptr;
    auto current = std::make_shared<FrameProviderSnapshot>(*snapshot);
    current->status = status;
    return std::shared_ptr<const FrameProviderSnapshot>(std::move(current));
}

}  // namespace

class FrameTelemetryCoordinator::Impl {
public:
    void ConfigureMode(FrameDataSourceMode mode,
                       const std::filesystem::path& moduleDirectory,
                       const std::string& applicationVersion)
    {
        const bool pathChanged = moduleDirectory_ != moduleDirectory;
        const bool modeChanged = mode_ != mode;
        const bool wasComparison = ComparisonEnabled();
        moduleDirectory_ = moduleDirectory;
        applicationVersion_ = applicationVersion;
        presentMon_.ConfigureExecutable(
            moduleDirectory_ / L"PresentMon-2.4.1-x64.exe");
        if (!modeChanged && !pathChanged)
            return;

        mode_ = mode;
        const bool comparisonEnabled = ComparisonEnabled();
        legacy_.SetDiagnosticCaptureEnabled(comparisonEnabled);
        presentMon_.SetDiagnosticCaptureEnabled(comparisonEnabled);
        if (wasComparison && !comparisonEnabled &&
            currentTarget_.processId != 0) {
            writer_.Enqueue(SerializeLifecycle(
                "shadow_disabled", currentTarget_.processId,
                currentTarget_.processId));
        }
        presentMon_.Stop();
        writer_.Stop();
        lastPresentMonAttemptTick_ = 0;
        lastSummaryTick_ = 0;
        forcePresentMonRestart_ = false;
        if (comparisonEnabled && currentTarget_.processId != 0) {
            writer_.Start(ComparisonDirectory(), currentTarget_,
                          applicationVersion_);
        }
        if (PresentMonEnabled()) {
            lastPresentMonAttemptTick_ =
                fpsoverlay::time::MonotonicNowMs();
            presentMon_.Start(currentTarget_);
        }
        PublishEmptyCompatibilitySnapshot();
    }

    bool StartLegacy()
    {
        return legacy_.Start(currentTarget_);
    }

    void StopLegacy() noexcept
    {
        legacy_.Stop();
    }

    void SetTarget(const FrameTarget& target)
    {
        if (target.processId == currentTarget_.processId) {
            if (!target.processName.empty()) {
                currentTarget_.processName = target.processName;
                legacy_.SetTarget(currentTarget_);
                if (PresentMonEnabled())
                    presentMon_.SetTarget(currentTarget_);
            }
            return;
        }
        if (ComparisonEnabled() && currentTarget_.processId != 0) {
            writer_.Enqueue(SerializeLifecycle(
                target.processId == 0 ? "target_exit" : "target_switch",
                currentTarget_.processId, target.processId));
        }
        currentTarget_ = target;
        legacy_.SetTarget(currentTarget_);
        if (PresentMonEnabled()) {
            presentMon_.SetTarget(currentTarget_);
            lastPresentMonAttemptTick_ =
                fpsoverlay::time::MonotonicNowMs();
        } else {
            presentMon_.Stop();
            lastPresentMonAttemptTick_ = 0;
        }
        writer_.Stop();
        lastSummaryTick_ = 0;
        lastSnapshotTick_ = 0;
        forcePresentMonRestart_ = false;
        if (ComparisonEnabled() && currentTarget_.processId != 0) {
            writer_.Start(ComparisonDirectory(), currentTarget_,
                          applicationVersion_);
        }
    }

    void ResetLegacyForCurrentTarget() noexcept
    {
        legacy_.ResetForCurrentTarget();
    }

    void TickAndPublish(const CompatibilityTelemetryInput& input)
    {
        const auto started = std::chrono::steady_clock::now();
        if (PresentMonEnabled()) {
            EnsurePresentMonRunning();
        }
        if (ComparisonEnabled() && currentTarget_.processId != 0) {
            DrainComparisonSamples();
        }

        const auto rawLegacySnapshot = legacy_.ReadSnapshot();
        const auto rawPresentMonSnapshot = PresentMonEnabled()
            ? presentMon_.ReadSnapshot() : nullptr;
        const std::uint64_t now = fpsoverlay::time::MonotonicNowMs();
        const bool providerChanged =
            rawLegacySnapshot != lastPublishedLegacySnapshot_ ||
            rawPresentMonSnapshot != lastPublishedPresentMonSnapshot_;
        const bool publishDue = lastSnapshotTick_ == 0 || providerChanged ||
            fpsoverlay::time::ElapsedMs(now, lastSnapshotTick_) >= 100;
        if (!publishDue) {
            PublishComparisonSummaryIfDue(now);
            return;
        }

        const auto legacySnapshot = SnapshotWithCurrentStatus(
            rawLegacySnapshot, legacy_.ReadStatus());
        const auto presentMonSnapshot = PresentMonEnabled()
            ? SnapshotWithCurrentStatus(rawPresentMonSnapshot,
                                        presentMon_.ReadStatus())
            : nullptr;

        TelemetrySnapshot snapshot;
        snapshot.target.processId = currentTarget_.processId;
        snapshot.target.processName = currentTarget_.processName;
        snapshot.target.sampledAtTickMs = input.sampledAtTickMs;
        snapshot.target.quality = currentTarget_.processId != 0
            ? SampleQuality::Good : SampleQuality::Unknown;
        const FrameProviderSelection selection = SelectOfficialFrameSnapshot(
            mode_, currentTarget_.processId, legacySnapshot,
            presentMonSnapshot);
        snapshot.requestedFrameMode = mode_;
        snapshot.activeFrameSource = selection.activeSource;
        snapshot.presentMonHealthy = selection.presentMonHealthy;
        snapshot.frameProviderFallbackActive = selection.fallbackActive;
        snapshot.frameProviderDetail = selection.detail;
        snapshot.frameAlgorithmVersion = selection.algorithmVersion;
        snapshot.presentMonVersion = kPresentMonVersion;
        snapshot.officialFrame = selection.official;
        snapshot.shadowFrame = ComparisonEnabled() ? presentMonSnapshot : nullptr;
        PopulateCompatibilityMetrics(snapshot, input);
        snapshot.publishDurationNs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - started).count());
        publisher_.Publish(std::move(snapshot));
        lastSnapshotPublishNs_ = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - started).count());
        lastSnapshotTick_ = now;
        lastPublishedLegacySnapshot_ = rawLegacySnapshot;
        lastPublishedPresentMonSnapshot_ = rawPresentMonSnapshot;
        PublishComparisonSummaryIfDue(now);
    }

    void PublishComparisonSummaryIfDue(std::uint64_t now)
    {
        if (ComparisonEnabled() && currentTarget_.processId != 0 &&
            (lastSummaryTick_ == 0 || now - lastSummaryTick_ >= 1000)) {
            lastSummaryTick_ = now;
            const auto official = legacy_.ReadSnapshot();
            const auto shadow = presentMon_.ReadSnapshot();
            if (official && shadow) {
                FrameProviderSnapshot officialView = *official;
                FrameProviderSnapshot shadowView = *shadow;
                officialView.status = legacy_.ReadStatus();
                shadowView.status = presentMon_.ReadStatus();
                writer_.Enqueue(SerializeSummary(
                    currentTarget_, officialView, shadowView,
                    lastSnapshotPublishNs_));
            }
        }
    }

    std::shared_ptr<const TelemetrySnapshot> ReadSnapshot() const noexcept
    {
        return publisher_.Read();
    }

    FrameTelemetryDiagnostics ReadDiagnostics() const
    {
        FrameTelemetryDiagnostics diagnostics;
        diagnostics.requestedMode = mode_;
        diagnostics.legacy = legacy_.ReadStatus();
        diagnostics.presentMon = presentMon_.ReadStatus();
        const auto selection = SelectOfficialFrameSnapshot(
            mode_, currentTarget_.processId,
            SnapshotWithCurrentStatus(legacy_.ReadSnapshot(),
                                      diagnostics.legacy),
            PresentMonEnabled()
                ? SnapshotWithCurrentStatus(presentMon_.ReadSnapshot(),
                                            diagnostics.presentMon)
                : nullptr);
        diagnostics.activeSource = selection.activeSource;
        diagnostics.presentMonHealthy = selection.presentMonHealthy;
        diagnostics.fallbackActive = selection.fallbackActive;
        diagnostics.fallbackReason = selection.detail;
        diagnostics.comparisonPath = writer_.Path();
        diagnostics.comparisonQueueDrops = writer_.QueueDrops();
        diagnostics.comparisonBytesWritten = writer_.BytesWritten();
        diagnostics.lastSnapshotPublishNs = lastSnapshotPublishNs_;
        diagnostics.comparisonDetail = writer_.Detail();
        return diagnostics;
    }

    void NotifyPowerResume() noexcept
    {
        if (PresentMonEnabled()) {
            forcePresentMonRestart_ = true;
            lastPresentMonAttemptTick_ = 0;
        }
    }

    void Shutdown() noexcept
    {
        if (ComparisonEnabled() && currentTarget_.processId != 0) {
            writer_.Enqueue(SerializeLifecycle(
                "application_shutdown", currentTarget_.processId, 0));
        }
        presentMon_.Stop();
        writer_.Stop();
        legacy_.SetDiagnosticCaptureEnabled(false);
        legacy_.Stop();
        mode_ = FrameDataSourceMode::LegacyEtw;
        forcePresentMonRestart_ = false;
    }

    LegacyEtwFrameProvider& Legacy() noexcept { return legacy_; }
    const LegacyEtwFrameProvider& Legacy() const noexcept { return legacy_; }
    std::uint32_t CurrentTargetProcessId() const noexcept
    {
        return currentTarget_.processId;
    }

private:
    bool PresentMonEnabled() const noexcept
    {
        return mode_ != FrameDataSourceMode::LegacyEtw;
    }

    bool ComparisonEnabled() const noexcept
    {
        return mode_ == FrameDataSourceMode::ShadowComparison;
    }

    void EnsurePresentMonRunning()
    {
        const FrameProviderStatus status = presentMon_.ReadStatus();
        const std::uint64_t now = fpsoverlay::time::MonotonicNowMs();
        if (forcePresentMonRestart_) {
            forcePresentMonRestart_ = false;
            if (currentTarget_.processId == 0 ||
                IsProcessAlive(currentTarget_.processId)) {
                lastPresentMonAttemptTick_ = now;
                presentMon_.Start(currentTarget_);
            }
            return;
        }
        // A targetless collector legitimately has no matching samples while a
        // launcher is active. Restarting it here can be denied after an
        // anti-cheat has started, so only retry an exited/error collector.
        if (PresentMonCollectorCanRemainRunning(status.state))
            return;
        if (lastPresentMonAttemptTick_ != 0 &&
            now - lastPresentMonAttemptTick_ < kPresentMonRetryMs) {
            return;
        }
        lastPresentMonAttemptTick_ = now;
        if (IsProcessAlive(currentTarget_.processId))
            presentMon_.Start(currentTarget_);
    }

    void DrainComparisonSamples()
    {
        for (FrameSample& sample : legacy_.DrainSamples(2048))
            writer_.EnqueueFrame(std::move(sample));
        for (FrameSample& sample : presentMon_.DrainSamples(2048))
            writer_.EnqueueFrame(std::move(sample));
    }

    std::filesystem::path ComparisonDirectory() const
    {
        return moduleDirectory_ / L"TelemetryDiagnostics" /
               L"PresentMonShadow";
    }

    void PopulateCompatibilityMetrics(
        TelemetrySnapshot& snapshot,
        const CompatibilityTelemetryInput& input) const noexcept
    {
        const auto metric = [&](double value, bool available,
                                TelemetryMetricSource source,
                                std::uint64_t sampledAtTickMs) {
            return MakeTelemetryMetric(
                value, available, source,
                available ? SampleQuality::Good : SampleQuality::Invalid,
                sampledAtTickMs, input.sampledAtTickMs,
                input.staleAfterMs);
        };
        snapshot.cpuUsagePercent = metric(
            input.cpuUsagePercent, input.hasCpuUsage,
            TelemetryMetricSource::WindowsApi, input.sampledAtTickMs);
        snapshot.cpuTemperatureC = metric(
            input.cpuTemperatureC, input.hasCpuTemperature,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.cpuPackagePowerW = metric(
            input.cpuPackagePowerW, input.hasCpuPackagePower,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.gpuUsagePercent = metric(
            input.gpuUsagePercent, input.hasGpuUsage,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.gpuTemperatureC = metric(
            input.gpuTemperatureC, input.hasGpuTemperature,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.gpuPowerW = metric(
            input.gpuPowerW, input.hasGpuPower,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.ramUsedGb = metric(
            input.ramUsedGb, input.ramUsedGb >= 0.0,
            TelemetryMetricSource::WindowsApi, input.sampledAtTickMs);
        snapshot.ramTotalGb = metric(
            input.ramTotalGb, input.ramTotalGb > 0.0,
            TelemetryMetricSource::WindowsApi, input.sampledAtTickMs);
        snapshot.vramUsedGb = metric(
            input.vramUsedGb, input.vramUsedGb >= 0.0,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.vramTotalGb = metric(
            input.vramTotalGb, input.vramTotalGb > 0.0,
            TelemetryMetricSource::LibreHardwareMonitor,
            input.hardwareSampledAtTickMs);
        snapshot.systemPowerW = metric(
            input.systemPowerW, input.hasSystemPower,
            TelemetryMetricSource::CompatibilityCache,
            input.powerSampledAtTickMs != 0
                ? input.powerSampledAtTickMs
                : input.hardwareSampledAtTickMs);
    }

    void PublishEmptyCompatibilitySnapshot()
    {
        CompatibilityTelemetryInput input;
        input.sampledAtTickMs = fpsoverlay::time::MonotonicNowMs();
        TickAndPublish(input);
    }

    LegacyEtwFrameProvider legacy_;
    PresentMonFrameProvider presentMon_;
    TelemetrySnapshotPublisher publisher_;
    ShadowComparisonWriter writer_;
    FrameTarget currentTarget_;
    FrameDataSourceMode mode_ = FrameDataSourceMode::LegacyEtw;
    std::filesystem::path moduleDirectory_;
    std::string applicationVersion_;
    std::uint64_t lastPresentMonAttemptTick_ = 0;
    std::uint64_t lastSummaryTick_ = 0;
    std::uint64_t lastSnapshotTick_ = 0;
    std::uint64_t lastSnapshotPublishNs_ = 0;
    std::shared_ptr<const FrameProviderSnapshot> lastPublishedLegacySnapshot_;
    std::shared_ptr<const FrameProviderSnapshot> lastPublishedPresentMonSnapshot_;
    bool forcePresentMonRestart_ = false;
};

FrameTelemetryCoordinator::FrameTelemetryCoordinator()
    : impl_(std::make_unique<Impl>()) {}

FrameTelemetryCoordinator::~FrameTelemetryCoordinator() = default;

void FrameTelemetryCoordinator::ConfigureMode(
    FrameDataSourceMode mode, const std::filesystem::path& moduleDirectory,
    const std::string& applicationVersion)
{
    impl_->ConfigureMode(mode, moduleDirectory, applicationVersion);
}

bool FrameTelemetryCoordinator::StartLegacy()
{
    return impl_->StartLegacy();
}

void FrameTelemetryCoordinator::StopLegacy() noexcept
{
    impl_->StopLegacy();
}

void FrameTelemetryCoordinator::SetTarget(const FrameTarget& target)
{
    impl_->SetTarget(target);
}

void FrameTelemetryCoordinator::ResetLegacyForCurrentTarget() noexcept
{
    impl_->ResetLegacyForCurrentTarget();
}

void FrameTelemetryCoordinator::OnLegacyPresent(
    std::uint32_t processId, LegacyPresentSource source,
    double timestampSeconds) noexcept
{
    impl_->Legacy().OnPresent(processId, source, timestampSeconds);
}

float FrameTelemetryCoordinator::ReadFreshLegacyFps(
    std::uint64_t maximumAgeMs) const noexcept
{
    return impl_->Legacy().ReadFreshApplicationFps(maximumAgeMs);
}

float FrameTelemetryCoordinator::ReadFreshOfficialFps(
    std::uint64_t maximumAgeMs) const noexcept
{
    const auto telemetry = impl_->ReadSnapshot();
    const auto frame = telemetry ? telemetry->officialFrame : nullptr;
    if (!telemetry ||
        telemetry->target.processId != impl_->CurrentTargetProcessId() ||
        !frame ||
        !frame->applicationFps.available ||
        !std::isfinite(frame->applicationFps.value) ||
        frame->applicationFps.value <= 0.0) {
        return 0.0f;
    }
    const std::uint64_t sampledAt = frame->status.lastSampleTickMs;
    const std::uint64_t now = fpsoverlay::time::MonotonicNowMs();
    if (sampledAt == 0 || now < sampledAt || now - sampledAt > maximumAgeMs)
        return 0.0f;
    return static_cast<float>(frame->applicationFps.value);
}

void FrameTelemetryCoordinator::TickAndPublish(
    const CompatibilityTelemetryInput& input)
{
    impl_->TickAndPublish(input);
}

std::shared_ptr<const TelemetrySnapshot>
FrameTelemetryCoordinator::ReadSnapshot() const noexcept
{
    return impl_->ReadSnapshot();
}

FrameTelemetryDiagnostics FrameTelemetryCoordinator::ReadDiagnostics() const
{
    return impl_->ReadDiagnostics();
}

void FrameTelemetryCoordinator::NotifyPowerResume() noexcept
{
    impl_->NotifyPowerResume();
}

void FrameTelemetryCoordinator::Shutdown() noexcept
{
    impl_->Shutdown();
}

FrameProviderSelection SelectOfficialFrameSnapshot(
    FrameDataSourceMode mode, std::uint32_t targetProcessId,
    const std::shared_ptr<const FrameProviderSnapshot>& legacy,
    const std::shared_ptr<const FrameProviderSnapshot>& presentMon)
{
    FrameProviderSelection selection;
    selection.official = legacy;
    if (mode == FrameDataSourceMode::LegacyEtw) {
        selection.detail = "Legacy ETW selected";
        return selection;
    }

    const FrameProviderStatus* status = presentMon ? &presentMon->status : nullptr;
    const bool matchingTarget = status != nullptr && targetProcessId != 0 &&
        status->target.processId == targetProcessId;
    const bool stateHealthy = status != nullptr &&
        status->state == FrameProviderState::Running;
    const bool fresh = status != nullptr && status->lastSampleTickMs != 0 &&
        status->sampleAgeMs <= kPresentMonOfficialFreshnessMs;
    const bool fpsHealthy = presentMon && presentMon->applicationFps.available &&
        std::isfinite(presentMon->applicationFps.value) &&
        presentMon->applicationFps.value > 0.0;
    selection.presentMonHealthy =
        matchingTarget && stateHealthy && fresh && fpsHealthy;

    if (mode == FrameDataSourceMode::ShadowComparison) {
        if (selection.presentMonHealthy) {
            selection.detail = "PresentMon shadow source healthy";
        } else if (targetProcessId != 0) {
            selection.detail = status && !status->detail.empty()
                ? status->detail : "PresentMon shadow source unavailable";
        } else {
            selection.detail = "Waiting for game target";
        }
        return selection;
    }

    if (selection.presentMonHealthy) {
        selection.official = presentMon;
        selection.activeSource = FrameSource::PresentMon;
        selection.algorithmVersion = kPresentMonFrameAlgorithmVersion;
        selection.detail = "PresentMon experimental source healthy";
        return selection;
    }

    if (targetProcessId == 0) {
        selection.detail = "Waiting for game target";
        return selection;
    }

    selection.fallbackActive = true;
    if (!presentMon) {
        selection.detail = "PresentMon snapshot unavailable";
    } else if (!matchingTarget) {
        selection.detail = "PresentMon target PID does not match";
    } else if (!stateHealthy) {
        selection.detail = !status->detail.empty()
            ? status->detail
            : std::string("PresentMon state: ") + ToString(status->state);
    } else if (!fresh) {
        selection.detail = "PresentMon frame data timed out";
    } else {
        selection.detail = "PresentMon FPS data is invalid";
    }
    return selection;
}

bool RunFrameTelemetryCoordinatorSelfTests()
{
    if (!PresentMonCollectorCanRemainRunning(FrameProviderState::Running) ||
        !PresentMonCollectorCanRemainRunning(FrameProviderState::Starting) ||
        !PresentMonCollectorCanRemainRunning(FrameProviderState::NoData) ||
        PresentMonCollectorCanRemainRunning(FrameProviderState::Error) ||
        PresentMonCollectorCanRemainRunning(FrameProviderState::TargetExited)) {
        return false;
    }

    if (!RunLegacyEtwProviderSelfTests() ||
        !RunPresentMonProviderSelfTests() ||
        !RunTelemetrySnapshotConcurrencySelfTest()) {
        return false;
    }

    PresentMonFrameProvider unavailablePresentMon;
    unavailablePresentMon.ConfigureExecutable(
        std::filesystem::path(L"__fps_overlay_missing_presentmon__.exe"));
    if (unavailablePresentMon.Start({GetCurrentProcessId(), "qa.exe"}) ||
        (unavailablePresentMon.ReadStatus().state !=
             FrameProviderState::Degraded &&
         unavailablePresentMon.ReadStatus().state !=
             FrameProviderState::Error)) {
        return false;
    }
    unavailablePresentMon.Stop();

    std::error_code badHashError;
    const std::filesystem::path badHashPath =
        std::filesystem::temp_directory_path(badHashError) /
        (L"fps-overlay-presentmon-bad-hash-" +
         std::to_wstring(GetCurrentProcessId()) + L".exe");
    if (badHashError)
        return false;
    {
        std::ofstream badHashFile(badHashPath,
                                  std::ios::binary | std::ios::trunc);
        badHashFile << "not an official PresentMon executable";
        if (!badHashFile)
            return false;
    }
    PresentMonFrameProvider badHashPresentMon;
    badHashPresentMon.ConfigureExecutable(badHashPath);
    const bool badHashStarted = badHashPresentMon.Start(
        {GetCurrentProcessId(), "qa.exe"});
    const FrameProviderStatus badHashStatus = badHashPresentMon.ReadStatus();
    badHashPresentMon.Stop();
    std::filesystem::remove(badHashPath, badHashError);
    if (badHashStarted || badHashStatus.state != FrameProviderState::Error ||
        badHashStatus.detail.find("SHA-256") == std::string::npos ||
        badHashError) {
        return false;
    }

    FrameTelemetryCoordinator fallbackCoordinator;
    const std::filesystem::path missingModuleDirectory =
        badHashPath.parent_path() / L"fps-overlay-presentmon-missing";
    fallbackCoordinator.ConfigureMode(
        FrameDataSourceMode::PresentMonExperimental,
        missingModuleDirectory, "qa");
    fallbackCoordinator.ConfigureMode(
        FrameDataSourceMode::PresentMonExperimental,
        missingModuleDirectory, "qa");
    fallbackCoordinator.SetTarget({GetCurrentProcessId(), "qa.exe"});
    if (!fallbackCoordinator.StartLegacy())
        return false;
    CompatibilityTelemetryInput fallbackInput;
    fallbackInput.sampledAtTickMs = fpsoverlay::time::MonotonicNowMs();
    fallbackCoordinator.TickAndPublish(fallbackInput);
    const auto fallbackSnapshot = fallbackCoordinator.ReadSnapshot();
    const auto fallbackDiagnostics = fallbackCoordinator.ReadDiagnostics();
    fallbackCoordinator.Shutdown();
    if (!fallbackSnapshot ||
        fallbackSnapshot->requestedFrameMode !=
            FrameDataSourceMode::PresentMonExperimental ||
        fallbackSnapshot->activeFrameSource != FrameSource::LegacyEtw ||
        !fallbackSnapshot->frameProviderFallbackActive ||
        !fallbackDiagnostics.fallbackActive ||
        fallbackDiagnostics.activeSource != FrameSource::LegacyEtw) {
        return false;
    }

    FrameTelemetryCoordinator compatibilityCoordinator;
    compatibilityCoordinator.SetTarget({9100, "compatibility.exe"});
    if (!compatibilityCoordinator.StartLegacy())
        return false;
    double compatibilityTimestamp = 10.0;
    for (int index = 0; index < 140; ++index) {
        compatibilityCoordinator.OnLegacyPresent(
            9100, LegacyPresentSource::Dxgi, compatibilityTimestamp);
        compatibilityTimestamp += 0.016;
    }
    CompatibilityTelemetryInput compatibilityInput;
    compatibilityInput.sampledAtTickMs = fpsoverlay::time::MonotonicNowMs();
    compatibilityCoordinator.TickAndPublish(compatibilityInput);
    const auto compatibilitySnapshot = compatibilityCoordinator.ReadSnapshot();
    if (!compatibilitySnapshot || !compatibilitySnapshot->officialFrame ||
        compatibilitySnapshot->shadowFrame ||
        !compatibilitySnapshot->officialFrame->applicationFps.available ||
        std::abs(compatibilitySnapshot->officialFrame->applicationFps.value -
                 62.5) > 0.001) {
        return false;
    }
    compatibilityCoordinator.Shutdown();

    FakeFrameProvider legacy(FrameSource::LegacyEtw);
    FakeFrameProvider presentMon(FrameSource::PresentMon);
    legacy.Start({9001, "game.exe"});
    presentMon.Start({9001, "game.exe"});
    legacy.SetFrameMetricsForTest(60.0, 50.0);
    presentMon.SetFrameMetricsForTest(61.0, 51.0, 61.0);

    const auto legacySelection = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::LegacyEtw, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    const auto presentMonSelection = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::PresentMonExperimental, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    const auto shadowSelection = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::ShadowComparison, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    if (!legacySelection.official ||
        legacySelection.activeSource != FrameSource::LegacyEtw ||
        !presentMonSelection.official ||
        presentMonSelection.activeSource != FrameSource::PresentMon ||
        presentMonSelection.fallbackActive ||
        !presentMonSelection.presentMonHealthy ||
        !shadowSelection.official ||
        shadowSelection.activeSource != FrameSource::LegacyEtw ||
        !shadowSelection.presentMonHealthy) {
        return false;
    }

    presentMon.SetState(FrameProviderState::NoData, "simulated timeout");
    const auto timeoutFallback = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::PresentMonExperimental, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    presentMon.SetState(FrameProviderState::Error, "simulated failure");
    const auto errorFallback = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::PresentMonExperimental, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    presentMon.SetState(FrameProviderState::TargetExited, "process exited");
    const auto exitFallback = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::PresentMonExperimental, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    presentMon.SetTarget({9002, "other.exe"});
    presentMon.SetState(FrameProviderState::Running, "recovered on other PID");
    presentMon.SetFrameMetricsForTest(61.0, 51.0, 61.0);
    const auto targetFallback = SelectOfficialFrameSnapshot(
        FrameDataSourceMode::PresentMonExperimental, 9001,
        legacy.ReadSnapshot(), presentMon.ReadSnapshot());
    if (!timeoutFallback.fallbackActive ||
        !errorFallback.fallbackActive || !exitFallback.fallbackActive ||
        !targetFallback.fallbackActive ||
        timeoutFallback.activeSource != FrameSource::LegacyEtw ||
        errorFallback.activeSource != FrameSource::LegacyEtw ||
        exitFallback.activeSource != FrameSource::LegacyEtw ||
        targetFallback.activeSource != FrameSource::LegacyEtw) {
        return false;
    }

    legacy.SetDiagnosticCaptureEnabled(true);
    FrameSample first;
    first.processId = 9001;
    first.swapChainId = 0x10;
    first.monotonicTimestampNs = 100;
    first.applicationSubmitted = true;
    first.outcome = FrameOutcome::Presented;
    first.presentMode = PresentMode::HardwareIndependentFlip;
    first.source = FrameSource::LegacyEtw;
    first.quality = SampleQuality::Good;
    legacy.Push(first);
    FrameSample second = first;
    second.swapChainId = 0x20;
    second.outcome = FrameOutcome::Dropped;
    second.presentMode = PresentMode::ComposedFlip;
    legacy.Push(second);
    const auto drained = legacy.DrainSamples(8);
    if (drained.size() != 2 || drained[1].swapChainId != 0x20 ||
        legacy.ReadStatus().droppedFrames != 1)
        return false;

    legacy.SetTarget({9002, "next.exe"});
    if (legacy.ReadStatus().target.processId != 9002)
        return false;
    legacy.SetState(FrameProviderState::NoData, "timeout");
    legacy.SetState(FrameProviderState::Running, "recovered");
    legacy.SetState(FrameProviderState::TargetExited, "process exited");
    legacy.Stop();
    return legacy.ReadStatus().state == FrameProviderState::Stopped;
}

}  // namespace fpsoverlay::telemetry
