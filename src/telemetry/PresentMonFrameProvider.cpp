#include "PresentMonFrameProvider.h"

#include <windows.h>
#include <bcrypt.h>
#include <evntrace.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <deque>
#include <fstream>
#include <mutex>
#include <new>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "../MonotonicClock.h"
#include "../Win32Support.h"

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "psapi.lib")

namespace fpsoverlay::telemetry {
namespace {

constexpr std::size_t kMaximumDiagnosticSamples = 8192;
constexpr std::size_t kMaximumSwapChains = 1024;
constexpr std::size_t kMaximumCsvLineBytes = 1024 * 1024;
constexpr std::size_t kMaximumConsoleDiagnosticBytes = 512;

std::string NormalizeConsoleDiagnostic(const std::string& line)
{
    std::string result;
    result.reserve((std::min)(line.size(), kMaximumConsoleDiagnosticBytes));
    for (const unsigned char ch : line) {
        if (ch == '\r' || ch == '\n' || ch == '\0')
            continue;
        if (ch < 0x20 || ch == 0x7f)
            continue;
        result.push_back(static_cast<char>(ch));
        if (result.size() == kMaximumConsoleDiagnosticBytes)
            break;
    }
    const auto first = result.find_first_not_of(" \t");
    if (first == std::string::npos)
        return {};
    const auto last = result.find_last_not_of(" \t");
    return result.substr(first, last - first + 1);
}

void AppendConsoleDiagnostic(std::string& aggregate, const std::string& line)
{
    const std::string normalized = NormalizeConsoleDiagnostic(line);
    if (normalized.empty() || aggregate.size() >= kMaximumConsoleDiagnosticBytes)
        return;
    if (!aggregate.empty())
        aggregate += " | ";
    const std::size_t remaining =
        kMaximumConsoleDiagnosticBytes - aggregate.size();
    aggregate.append(normalized, 0, remaining);
}

bool IsCsvHeaderLine(const std::string& rawLine)
{
    std::size_t offset = 0;
    if (rawLine.size() >= 3 &&
        static_cast<unsigned char>(rawLine[0]) == 0xEF &&
        static_cast<unsigned char>(rawLine[1]) == 0xBB &&
        static_cast<unsigned char>(rawLine[2]) == 0xBF) {
        offset = 3;
    }
    return rawLine.compare(offset, sizeof("Application,") - 1,
                           "Application,") == 0;
}

std::vector<std::string> SplitCsv(const std::string& line)
{
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (std::size_t index = 0; index < line.size(); ++index) {
        const char ch = line[index];
        if (ch == '"') {
            if (quoted && index + 1 < line.size() && line[index + 1] == '"') {
                field.push_back('"');
                ++index;
            } else {
                quoted = !quoted;
            }
        } else if (ch == ',' && !quoted) {
            fields.push_back(std::move(field));
            field.clear();
        } else if (ch != '\r') {
            field.push_back(ch);
        }
    }
    fields.push_back(std::move(field));
    return fields;
}

bool ParseUnsigned(const std::string& text, std::uint64_t& value) noexcept
{
    if (text.empty() || text == "NA")
        return false;
    int base = 10;
    const char* first = text.data();
    const char* last = first + text.size();
    if (text.size() > 2 && text[0] == '0' &&
        (text[1] == 'x' || text[1] == 'X')) {
        first += 2;
        base = 16;
    }
    const auto result = std::from_chars(first, last, value, base);
    return result.ec == std::errc{} && result.ptr == last;
}

bool ParseDouble(const std::string& text, double& value) noexcept
{
    if (text.empty() || text == "NA")
        return false;
    const char* first = text.data();
    const char* last = first + text.size();
    const auto result = std::from_chars(first, last, value);
    return result.ec == std::errc{} && result.ptr == last &&
           std::isfinite(value);
}

class PresentMonCsvParser {
public:
    bool Accept(const std::string& rawLine, FrameSample& sample,
                bool& producedSample, std::string& error)
    {
        producedSample = false;
        std::string line = rawLine;
        if (line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
            line.erase(0, 3);
        }
        if (line.empty())
            return true;

        const std::vector<std::string> fields = SplitCsv(line);
        if (fields.empty())
            return true;
        if (fields[0] == "Application") {
            columns_.clear();
            for (std::size_t index = 0; index < fields.size(); ++index)
                columns_.emplace(fields[index], index);
            if (!Has("ProcessID") || !Has("SwapChainAddress") ||
                (!Has("CPUStartQPCTime") && !Has("CPUStartQPCTimeInMs")) ||
                (!Has("FrameTime") && !Has("MsBetweenAppStart") &&
                 !Has("MsBetweenPresents"))) {
                error = "PresentMon CSV header is missing required frame columns";
                return false;
            }
            return true;
        }
        if (columns_.empty())
            return true;  // Console warnings may precede the CSV header.
        if (fields.size() == 1)
            return true;  // Ignore standalone console diagnostics on stderr.

        const auto field = [&](const char* name) -> const std::string* {
            const auto it = columns_.find(name);
            if (it == columns_.end() || it->second >= fields.size())
                return nullptr;
            return &fields[it->second];
        };

        std::uint64_t processId = 0;
        std::uint64_t swapChain = 0;
        double timestampMs = 0.0;
        const std::string* timestamp = field("CPUStartQPCTime");
        if (timestamp == nullptr)
            timestamp = field("CPUStartQPCTimeInMs");
        if (field("ProcessID") == nullptr ||
            !ParseUnsigned(*field("ProcessID"), processId) ||
            processId > UINT32_MAX || field("SwapChainAddress") == nullptr ||
            !ParseUnsigned(*field("SwapChainAddress"), swapChain) ||
            timestamp == nullptr || !ParseDouble(*timestamp, timestampMs) ||
            timestampMs < 0.0) {
            error = "invalid PresentMon identity or timestamp field";
            return false;
        }

        sample = {};
        sample.processId = static_cast<std::uint32_t>(processId);
        sample.swapChainId = swapChain;
        sample.monotonicTimestampNs = static_cast<std::uint64_t>(
            timestampMs * 1000000.0);
        sample.applicationSubmitted = true;
        sample.source = FrameSource::PresentMon;
        sample.quality = SampleQuality::Good;
        sample.outcome = FrameOutcome::Unknown;

        const std::string* frameTime = field("FrameTime");
        if (frameTime == nullptr)
            frameTime = field("MsBetweenAppStart");
        if (frameTime == nullptr)
            frameTime = field("MsBetweenPresents");
        const std::string* gpuBusy = field("GPUBusy");
        if (gpuBusy == nullptr)
            gpuBusy = field("MsGPUBusy");
        const std::string* gpuWait = field("GPUWait");
        if (gpuWait == nullptr)
            gpuWait = field("MsGPUWait");
        SetOptional(frameTime, sample.cpuFrameTimeMs);
        SetOptional(gpuBusy, sample.gpuBusyMs);
        SetOptional(gpuWait, sample.gpuWaitMs);
        SetOptional(field("DisplayedTime"), sample.displayedTimeMs);
        if (const std::string* mode = field("PresentMode"))
            sample.presentMode = ParsePresentMode(*mode);
        if (const std::string* frameType = field("FrameType")) {
            if (*frameType == "Repeated") {
                sample.applicationSubmitted = false;
                sample.outcome = FrameOutcome::Repeated;
            } else if (*frameType == "Intel XeSS-FG" ||
                       *frameType == "AMD AFMF") {
                sample.applicationSubmitted = false;
            }
        }
        if (const std::string* dropped = field("Dropped")) {
            if (*dropped == "1" || *dropped == "true" || *dropped == "True")
                sample.outcome = FrameOutcome::Dropped;
        }
        if (sample.outcome == FrameOutcome::Unknown &&
            sample.displayedTimeMs.available) {
            sample.outcome = FrameOutcome::Presented;
        } else if (sample.outcome == FrameOutcome::Unknown &&
                   sample.applicationSubmitted &&
                   !sample.displayedTimeMs.available) {
            sample.outcome = FrameOutcome::Dropped;
        }
        if (!sample.gpuBusyMs.available || !sample.displayedTimeMs.available ||
            sample.presentMode == PresentMode::Unknown) {
            sample.quality = SampleQuality::Partial;
        }
        producedSample = true;
        return true;
    }

private:
    bool Has(const char* name) const
    {
        return columns_.find(name) != columns_.end();
    }

    static void SetOptional(const std::string* text,
                            OptionalFrameMetric& metric) noexcept
    {
        double value = 0.0;
        if (text != nullptr && ParseDouble(*text, value) && value >= 0.0) {
            metric.value = value;
            metric.available = true;
        }
    }

    std::unordered_map<std::string, std::size_t> columns_;
};

std::string BytesToHex(const std::vector<unsigned char>& bytes)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    result.resize(bytes.size() * 2);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        result[index * 2] = digits[bytes[index] >> 4];
        result[index * 2 + 1] = digits[bytes[index] & 0x0F];
    }
    return result;
}

bool Sha256File(const std::filesystem::path& path, std::string& digest)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<unsigned char> object;
    std::vector<unsigned char> result;
    bool succeeded = false;

    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                    nullptr, 0) < 0) {
        return false;
    }
    DWORD objectLength = 0;
    DWORD hashLength = 0;
    DWORD returned = 0;
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&objectLength),
                          sizeof(objectLength), &returned, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                          reinterpret_cast<PUCHAR>(&hashLength),
                          sizeof(hashLength), &returned, 0) < 0 ||
        objectLength == 0 || hashLength == 0) {
        BCryptCloseAlgorithmProvider(algorithm, 0);
        return false;
    }
    object.resize(objectLength);
    result.resize(hashLength);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectLength,
                         nullptr, 0, 0) >= 0) {
        std::ifstream input(path, std::ios::binary);
        std::vector<unsigned char> buffer(64 * 1024);
        if (input) {
            succeeded = true;
            while (input) {
                input.read(reinterpret_cast<char*>(buffer.data()),
                           static_cast<std::streamsize>(buffer.size()));
                const std::streamsize count = input.gcount();
                if (count > 0 && BCryptHashData(
                        hash, buffer.data(), static_cast<ULONG>(count), 0) < 0) {
                    succeeded = false;
                    break;
                }
            }
            if (input.bad())
                succeeded = false;
        }
        if (succeeded && BCryptFinishHash(
                hash, result.data(), static_cast<ULONG>(result.size()), 0) >= 0) {
            digest = BytesToHex(result);
        } else {
            succeeded = false;
        }
    }
    if (hash != nullptr)
        BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return succeeded;
}

std::uint64_t FileTimeToUInt64(const FILETIME& value) noexcept
{
    ULARGE_INTEGER converted = {};
    converted.LowPart = value.dwLowDateTime;
    converted.HighPart = value.dwHighDateTime;
    return converted.QuadPart;
}

double CalculateOnePercentLow(const FrameTimeHistogram& histogram) noexcept
{
    if (histogram.totalSamples < 30 ||
        histogram.counts.size() != kFrameTimeBinCount ||
        histogram.sumsMs.size() != kFrameTimeBinCount) {
        return 0.0;
    }
    std::uint64_t remaining = (std::max)(
        1ULL, static_cast<std::uint64_t>(
                  std::ceil(static_cast<double>(histogram.totalSamples) * 0.01)));
    const std::uint64_t requested = remaining;
    double sumMs = 0.0;
    for (std::size_t reverse = histogram.counts.size();
         reverse > 0 && remaining > 0; --reverse) {
        const std::size_t index = reverse - 1;
        const std::uint32_t count = histogram.counts[index];
        if (count == 0)
            continue;
        const std::uint64_t take = (std::min)(
            remaining, static_cast<std::uint64_t>(count));
        sumMs += histogram.sumsMs[index] * static_cast<double>(take) /
                 static_cast<double>(count);
        remaining -= take;
    }
    const double average = sumMs / static_cast<double>(requested);
    return average > 0.0 ? 1000.0 / average : 0.0;
}

}  // namespace

class PresentMonFrameProvider::Impl {
public:
    Impl()
    {
        auto snapshot = std::make_shared<FrameProviderSnapshot>();
        snapshot->status.source = FrameSource::PresentMon;
        snapshot->status.state = FrameProviderState::Stopped;
        published_.store(std::move(snapshot), std::memory_order_relaxed);
        histogram_ = std::make_shared<FrameTimeHistogram>();
        histogram_->counts.resize(kFrameTimeBinCount);
        histogram_->sumsMs.resize(kFrameTimeBinCount);
    }

    ~Impl()
    {
        Stop();
    }

    void ConfigureExecutable(const std::filesystem::path& executablePath)
    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        executablePath_ = executablePath;
    }

    bool Start(const FrameTarget& target)
    {
        Stop();
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = target;
            detail_.clear();
        }
        targetProcessId_.store(target.processId, std::memory_order_release);
        state_.store(FrameProviderState::Starting, std::memory_order_release);
        PublishSnapshot();

        std::filesystem::path executable;
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            executable = executablePath_;
        }
        if (!VerifyExecutable(executable))
            return false;

        SECURITY_ATTRIBUTES pipeSecurity = {};
        pipeSecurity.nLength = sizeof(pipeSecurity);
        pipeSecurity.bInheritHandle = TRUE;
        HANDLE rawRead = nullptr;
        HANDLE rawWrite = nullptr;
        if (!CreatePipe(&rawRead, &rawWrite, &pipeSecurity, 64 * 1024)) {
            SetFailure(FrameProviderState::Error,
                       "CreatePipe failed: " + std::to_string(GetLastError()));
            return false;
        }
        fpsoverlay::win32::UniqueHandle readPipe(rawRead);
        fpsoverlay::win32::UniqueHandle writePipe(rawWrite);
        if (!SetHandleInformation(readPipe.get(), HANDLE_FLAG_INHERIT, 0)) {
            SetFailure(FrameProviderState::Error,
                       "SetHandleInformation failed: " +
                           std::to_string(GetLastError()));
            return false;
        }

        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeBytes);
        if (attributeBytes == 0) {
            SetFailure(FrameProviderState::Error,
                       "attribute list sizing failed: " +
                           std::to_string(GetLastError()));
            return false;
        }
        std::vector<unsigned char> attributeStorage(attributeBytes);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
            attributeStorage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0,
                                               &attributeBytes)) {
            SetFailure(FrameProviderState::Error,
                       "attribute list initialization failed: " +
                           std::to_string(GetLastError()));
            return false;
        }
        HANDLE inheritedHandle = writePipe.get();
        const bool attributeReady = UpdateProcThreadAttribute(
            attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            &inheritedHandle, sizeof(inheritedHandle), nullptr, nullptr) != FALSE;
        if (!attributeReady) {
            const DWORD error = GetLastError();
            DeleteProcThreadAttributeList(attributes);
            SetFailure(FrameProviderState::Error,
                       "handle-list attribute failed: " +
                           std::to_string(error));
            return false;
        }

        STARTUPINFOEXW startup = {};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = writePipe.get();
        startup.StartupInfo.hStdError = writePipe.get();
        startup.StartupInfo.hStdInput = nullptr;
        startup.lpAttributeList = attributes;

        const std::wstring sessionName =
            L"FPSOverlayPresentMon_" +
            std::to_wstring(GetCurrentProcessId());
        std::wstring command = L"\"" + executable.wstring() +
            L"\" --output_stdout --qpc_time_ms --v2_metrics"
            L" --no_track_gpu --no_track_input"
            L" --no_console_stats --stop_existing_session"
            L" --session_name " +
            sessionName;
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');
        PROCESS_INFORMATION processInfo = {};
        const BOOL created = CreateProcessW(
            executable.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, executable.parent_path().c_str(), &startup.StartupInfo,
            &processInfo);
        const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
        DeleteProcThreadAttributeList(attributes);
        if (!created) {
            SetFailure(FrameProviderState::Error,
                       "PresentMon CreateProcess failed: " +
                           std::to_string(createError));
            return false;
        }

        writePipe.reset();
        {
            std::lock_guard<std::mutex> lock(processMutex_);
            stdoutRead_ = std::move(readPipe);
            process_.reset(processInfo.hProcess);
            processThread_.reset(processInfo.hThread);
            sessionName_ = sessionName;
        }
        ResetAggregation(target.processId);
        stopRequested_.store(false, std::memory_order_release);
        state_.store(FrameProviderState::Running, std::memory_order_release);
        startAttemptTick_.store(fpsoverlay::time::MonotonicNowMs(),
                                std::memory_order_release);
        try {
            readerThread_ = std::thread([this]() { ReaderLoop(); });
        } catch (const std::system_error& error) {
            StopChildProcess();
            {
                std::lock_guard<std::mutex> lock(processMutex_);
                stdoutRead_.reset();
                processThread_.reset();
                process_.reset();
            }
            SetFailure(FrameProviderState::Error,
                       std::string("PresentMon reader thread failed: ") +
                           error.what());
            return false;
        }
        PublishSnapshot();
        return true;
    }

    void SetTarget(const FrameTarget& target)
    {
        const FrameTarget current = ReadTarget();
        if (current.processId == target.processId &&
            current.processName == target.processName) {
            return;
        }
        if (ChildProcessActive()) {
            RetargetActiveSession(target);
            return;
        }
        if (target.processId == 0) {
            Stop();
            return;
        }
        Start(target);
    }

    void Stop() noexcept
    {
        const std::uint64_t started = fpsoverlay::time::MonotonicNowMs();
        stopRequested_.store(true, std::memory_order_release);
        StopChildProcess();
        if (readerThread_.joinable())
            readerThread_.join();
        {
            std::lock_guard<std::mutex> lock(processMutex_);
            stdoutRead_.reset();
            processThread_.reset();
            process_.reset();
            sessionName_.clear();
        }
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            diagnosticSamples_.clear();
        }
        targetProcessId_.store(0, std::memory_order_release);
        state_.store(FrameProviderState::Stopped, std::memory_order_release);
        stopDurationMs_.store(
            fpsoverlay::time::ElapsedMs(fpsoverlay::time::MonotonicNowMs(),
                                        started),
            std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = {};
            if (detail_.empty())
                detail_ = "stopped";
        }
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

    std::shared_ptr<const FrameProviderSnapshot> ReadSnapshot() const noexcept
    {
        return published_.load(std::memory_order_acquire);
    }

    FrameProviderStatus ReadStatus() const
    {
        FrameProviderStatus status;
        status.source = FrameSource::PresentMon;
        status.target = ReadTarget();
        status.state = state_.load(std::memory_order_acquire);
        status.lastSampleTickMs = lastSampleTick_.load(std::memory_order_acquire);
        status.sampleAgeMs = status.lastSampleTickMs == 0
            ? 0
            : fpsoverlay::time::ElapsedMs(
                  fpsoverlay::time::MonotonicNowMs(), status.lastSampleTickMs);
        status.sampleCount = sampleCount_.load(std::memory_order_relaxed);
        status.samplesPerSecond =
            samplesPerSecond_.load(std::memory_order_relaxed);
        status.droppedFrames = droppedFrames_.load(std::memory_order_relaxed);
        status.repeatedFrames = repeatedFrames_.load(std::memory_order_relaxed);
        status.invalidSamples = invalidSamples_.load(std::memory_order_relaxed);
        status.diagnosticQueueDrops =
            diagnosticQueueDrops_.load(std::memory_order_relaxed);
        status.stopDurationMs = stopDurationMs_.load(std::memory_order_relaxed);
        status.estimatedCpuTimeNs = parserCpuTimeNs_.load(std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            status.diagnosticQueueLength = diagnosticSamples_.size();
        }
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            status.detail = detail_;
        }
        ReadChildResourceUsage(status.estimatedCpuTimeNs,
                               status.estimatedMemoryBytes);
        status.estimatedMemoryBytes +=
            static_cast<std::uint64_t>(status.diagnosticQueueLength *
                                       sizeof(FrameSample));
        if (status.state == FrameProviderState::Running &&
            (status.lastSampleTickMs == 0 || status.sampleAgeMs > 5000)) {
            status.state = FrameProviderState::NoData;
            status.detail = "PresentMon is running but has no recent frame data";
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

    void BeginReplayForSelfTest(const FrameTarget& target)
    {
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = target;
            detail_ = "offline replay";
        }
        targetProcessId_.store(target.processId, std::memory_order_release);
        state_.store(FrameProviderState::Running, std::memory_order_release);
        ResetAggregation(target.processId);
        PublishSnapshot();
    }

    void RetargetReplayForSelfTest(const FrameTarget& target)
    {
        RetargetActiveSession(target);
    }

    void ConsumeReplayForSelfTest(FrameSample sample)
    {
        ConsumeSample(std::move(sample));
    }

private:
    bool ChildProcessActive() const noexcept
    {
        std::lock_guard<std::mutex> lock(processMutex_);
        return process_ &&
            WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT;
    }

    void RetargetActiveSession(const FrameTarget& target)
    {
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            target_ = target;
            detail_ = target.processId == 0
                ? "PresentMon capture active; waiting for game target"
                : "PresentMon target filter updated";
        }
        targetProcessId_.store(target.processId, std::memory_order_release);
        ResetAggregation(target.processId);
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            diagnosticSamples_.clear();
        }
        state_.store(FrameProviderState::Running, std::memory_order_release);
        PublishSnapshot();
    }

    bool VerifyExecutable(const std::filesystem::path& executable)
    {
        std::error_code error;
        if (executable.empty() || !std::filesystem::is_regular_file(executable, error)) {
            SetFailure(FrameProviderState::Degraded,
                       "official PresentMon executable is unavailable");
            return false;
        }
        std::string digest;
        if (!Sha256File(executable, digest) ||
            digest != kPresentMonExecutableSha256) {
            SetFailure(FrameProviderState::Error,
                       "PresentMon SHA-256 verification failed");
            return false;
        }
        return true;
    }

    void StopChildProcess() noexcept
    {
        std::lock_guard<std::mutex> lock(processMutex_);
        if (process_) {
            const DWORD wait = WaitForSingleObject(process_.get(), 100);
            if (wait == WAIT_TIMEOUT) {
                TerminateProcess(process_.get(), ERROR_CANCELLED);
                WaitForSingleObject(process_.get(), 2000);
            }
        }
        if (!sessionName_.empty()) {
            struct TraceProperties {
                EVENT_TRACE_PROPERTIES properties;
                wchar_t loggerName[128];
            } trace = {};
            trace.properties.Wnode.BufferSize =
                static_cast<ULONG>(sizeof(trace));
            trace.properties.LoggerNameOffset =
                static_cast<ULONG>(offsetof(TraceProperties, loggerName));
            ControlTraceW(0, sessionName_.c_str(), &trace.properties,
                          EVENT_TRACE_CONTROL_STOP);
        }
    }

    void ReaderLoop() noexcept
    {
        PresentMonCsvParser parser;
        bool csvHeaderSeen = false;
        std::string lastConsoleDiagnostic;
        std::string pending;
        pending.reserve(64 * 1024);
        std::vector<char> buffer(16 * 1024);
        while (!stopRequested_.load(std::memory_order_acquire)) {
            HANDLE readHandle = nullptr;
            {
                std::lock_guard<std::mutex> lock(processMutex_);
                readHandle = stdoutRead_.get();
            }
            if (readHandle == nullptr || readHandle == INVALID_HANDLE_VALUE)
                break;
            DWORD bytesRead = 0;
            if (!ReadFile(readHandle, buffer.data(),
                          static_cast<DWORD>(buffer.size()),
                          &bytesRead, nullptr) ||
                bytesRead == 0) {
                break;
            }
            pending.append(buffer.data(), buffer.data() + bytesRead);
            if (pending.size() > kMaximumCsvLineBytes) {
                SetFailure(FrameProviderState::Error,
                           "PresentMon emitted an oversized CSV line");
                return;
            }
            std::size_t newline = 0;
            while ((newline = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                if (!csvHeaderSeen) {
                    if (IsCsvHeaderLine(line)) {
                        csvHeaderSeen = true;
                    } else {
                        AppendConsoleDiagnostic(lastConsoleDiagnostic, line);
                    }
                } else {
                    const std::string diagnostic =
                        NormalizeConsoleDiagnostic(line);
                    if (diagnostic.rfind("error:", 0) == 0 ||
                        diagnostic.rfind("warning:", 0) == 0 ||
                        diagnostic.rfind("**", 0) == 0) {
                        AppendConsoleDiagnostic(lastConsoleDiagnostic, line);
                        continue;
                    }
                }
                const auto parseStart = std::chrono::steady_clock::now();
                FrameSample sample;
                bool produced = false;
                std::string error;
                const bool accepted = parser.Accept(line, sample, produced, error);
                parserCpuTimeNs_.fetch_add(
                    static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - parseStart).count()),
                    std::memory_order_relaxed);
                if (!accepted) {
                    invalidSamples_.fetch_add(1, std::memory_order_relaxed);
                    SetFailure(FrameProviderState::Degraded, error);
                    continue;
                }
                if (produced)
                    ConsumeSample(std::move(sample));
            }
        }

        if (!pending.empty()) {
            if (!IsCsvHeaderLine(pending))
                AppendConsoleDiagnostic(lastConsoleDiagnostic, pending);
        }

        if (!stopRequested_.load(std::memory_order_acquire)) {
            DWORD exitCode = STILL_ACTIVE;
            {
                std::lock_guard<std::mutex> lock(processMutex_);
                if (process_)
                    GetExitCodeProcess(process_.get(), &exitCode);
            }
            std::string detail = "PresentMon exited with code " +
                                 std::to_string(exitCode);
            if (!lastConsoleDiagnostic.empty())
                detail += ": " + lastConsoleDiagnostic;
            SetFailure(exitCode == ERROR_SUCCESS
                           ? FrameProviderState::TargetExited
                           : FrameProviderState::Error,
                       std::move(detail));
        }
    }

    void ConsumeSample(FrameSample sample)
    {
        if (sample.processId != targetProcessId_.load(std::memory_order_relaxed))
            return;
        const std::uint64_t now = fpsoverlay::time::MonotonicNowMs();
        lastSampleTick_.store(now, std::memory_order_release);
        const std::uint64_t previousSampleCount =
            sampleCount_.fetch_add(1, std::memory_order_relaxed);
        state_.store(FrameProviderState::Running, std::memory_order_release);
        if (previousSampleCount == 0) {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            detail_ = "PresentMon frame stream active";
        }

        {
            std::lock_guard<std::mutex> lock(aggregateMutex_);
            const auto previous = lastTimestampBySwapChain_.find(sample.swapChainId);
            if (previous != lastTimestampBySwapChain_.end()) {
                if (sample.monotonicTimestampNs == previous->second)
                    sample.quality = SampleQuality::DuplicateTimestamp;
                else if (sample.monotonicTimestampNs < previous->second)
                    sample.quality = SampleQuality::OutOfOrderTimestamp;
            }
            if (lastTimestampBySwapChain_.size() < kMaximumSwapChains ||
                previous != lastTimestampBySwapChain_.end()) {
                if (previous == lastTimestampBySwapChain_.end() ||
                    sample.monotonicTimestampNs > previous->second) {
                    lastTimestampBySwapChain_[sample.swapChainId] =
                        sample.monotonicTimestampNs;
                }
                swapChains_.insert(sample.swapChainId);
            } else {
                sample.quality = SampleQuality::Invalid;
            }
            if (sample.outcome == FrameOutcome::Dropped)
                droppedFrames_.fetch_add(1, std::memory_order_relaxed);
            if (sample.outcome == FrameOutcome::Repeated)
                repeatedFrames_.fetch_add(1, std::memory_order_relaxed);
            if (sample.quality == SampleQuality::Invalid ||
                sample.quality == SampleQuality::DuplicateTimestamp ||
                sample.quality == SampleQuality::OutOfOrderTimestamp) {
                invalidSamples_.fetch_add(1, std::memory_order_relaxed);
            }
            AddToAggregation(sample);
        }

        if (diagnosticCaptureEnabled_.load(std::memory_order_relaxed)) {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (diagnosticSamples_.size() >= kMaximumDiagnosticSamples) {
                diagnosticSamples_.pop_front();
                diagnosticQueueDrops_.fetch_add(1, std::memory_order_relaxed);
            }
            diagnosticSamples_.push_back(std::move(sample));
        }
    }

    void AddToAggregation(const FrameSample& sample)
    {
        if (windowStartNs_ == 0)
            windowStartNs_ = sample.monotonicTimestampNs;
        if (sample.quality != SampleQuality::DuplicateTimestamp &&
            sample.quality != SampleQuality::OutOfOrderTimestamp &&
            sample.quality != SampleQuality::Invalid) {
            if (sample.applicationSubmitted) {
                ++windowApplicationFrames_;
                if (sample.cpuFrameTimeMs.available &&
                    sample.cpuFrameTimeMs.value > 0.0 &&
                    sample.cpuFrameTimeMs.value <= 1000.0) {
                    windowApplicationFrameTimeMs_ +=
                        sample.cpuFrameTimeMs.value;
                    const std::size_t bin = (std::min)(
                        kFrameTimeBinCount - 1,
                        static_cast<std::size_t>(
                            sample.cpuFrameTimeMs.value / kFrameTimeBinWidthMs));
                    ++histogram_->counts[bin];
                    histogram_->sumsMs[bin] += sample.cpuFrameTimeMs.value;
                    ++histogram_->totalSamples;
                }
            }
            if (sample.displayedTimeMs.available &&
                sample.displayedTimeMs.value > 0.0) {
                ++windowDisplayedFrames_;
                windowDisplayedTimeMs_ += sample.displayedTimeMs.value;
            }
        }
        presentMode_ = sample.presentMode;

        if (sample.monotonicTimestampNs >= windowStartNs_ + 1000000000ULL) {
            const double elapsedSeconds = static_cast<double>(
                sample.monotonicTimestampNs - windowStartNs_) / 1000000000.0;
            applicationFps_ = windowApplicationFrames_ > 0 &&
                              windowApplicationFrameTimeMs_ > 0.0
                ? 1000.0 * static_cast<double>(windowApplicationFrames_) /
                      windowApplicationFrameTimeMs_
                : (elapsedSeconds > 0.0
                       ? static_cast<double>(windowApplicationFrames_) /
                             elapsedSeconds
                       : 0.0);
            samplesPerSecond_.store(applicationFps_, std::memory_order_relaxed);
            displayedFps_ = windowDisplayedFrames_ > 0 &&
                            windowDisplayedTimeMs_ > 0.0
                ? 1000.0 * static_cast<double>(windowDisplayedFrames_) /
                      windowDisplayedTimeMs_
                : 0.0;
            histogram_->processId = sample.processId;
            histogram_->segment = segment_;
            histogram_->sourceId = 4;
            onePercentLowFps_ = CalculateOnePercentLow(*histogram_);
            ++histogramSequence_;
            windowStartNs_ = sample.monotonicTimestampNs;
            windowApplicationFrames_ = 0;
            windowApplicationFrameTimeMs_ = 0.0;
            windowDisplayedFrames_ = 0;
            windowDisplayedTimeMs_ = 0.0;
            PublishSnapshotLocked();
        }
    }

    void ResetAggregation(std::uint32_t processId)
    {
        std::lock_guard<std::mutex> lock(aggregateMutex_);
        applicationFps_ = 0.0;
        displayedFps_ = 0.0;
        onePercentLowFps_ = 0.0;
        windowStartNs_ = 0;
        windowApplicationFrames_ = 0;
        windowApplicationFrameTimeMs_ = 0.0;
        windowDisplayedFrames_ = 0;
        windowDisplayedTimeMs_ = 0.0;
        presentMode_ = PresentMode::Unknown;
        swapChains_.clear();
        lastTimestampBySwapChain_.clear();
        histogram_ = std::make_shared<FrameTimeHistogram>();
        histogram_->processId = processId;
        histogram_->segment = ++segment_;
        histogram_->sourceId = 4;
        histogram_->counts.resize(kFrameTimeBinCount);
        histogram_->sumsMs.resize(kFrameTimeBinCount);
        ++histogramSequence_;
        sampleCount_.store(0, std::memory_order_relaxed);
        samplesPerSecond_.store(0.0, std::memory_order_relaxed);
        droppedFrames_.store(0, std::memory_order_relaxed);
        repeatedFrames_.store(0, std::memory_order_relaxed);
        invalidSamples_.store(0, std::memory_order_relaxed);
        lastSampleTick_.store(0, std::memory_order_release);
    }

    void PublishSnapshot()
    {
        std::lock_guard<std::mutex> lock(aggregateMutex_);
        PublishSnapshotLocked();
    }

    void PublishSnapshotLocked()
    {
        try {
            auto snapshot = std::make_shared<FrameProviderSnapshot>();
            snapshot->status = ReadStatus();
            snapshot->applicationFps = {
                applicationFps_, std::isfinite(applicationFps_) && applicationFps_ > 0.0};
            snapshot->displayedFps = {
                displayedFps_, std::isfinite(displayedFps_) && displayedFps_ > 0.0};
            snapshot->onePercentLowFps = {
                onePercentLowFps_,
                std::isfinite(onePercentLowFps_) && onePercentLowFps_ > 0.0 &&
                    histogram_->totalSamples >= 30};
            snapshot->frameTimeSampleCount = histogram_->totalSamples;
            snapshot->frameTimeStatsProcessId = histogram_->processId;
            snapshot->frameTimeHistogramSequence = histogramSequence_;
            snapshot->swapChainCount =
                static_cast<std::uint32_t>(swapChains_.size());
            snapshot->presentMode = presentMode_;
            snapshot->frameTimeHistogram =
                std::make_shared<const FrameTimeHistogram>(*histogram_);
            published_.store(
                std::shared_ptr<const FrameProviderSnapshot>(snapshot),
                std::memory_order_release);
        } catch (const std::bad_alloc&) {
            invalidSamples_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    FrameTarget ReadTarget() const
    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        return target_;
    }

    void SetFailure(FrameProviderState state, const std::string& detail)
    {
        state_.store(state, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            detail_ = detail;
        }
        PublishSnapshot();
    }

    void ReadChildResourceUsage(std::uint64_t& cpuTimeNs,
                                std::uint64_t& memoryBytes) const
    {
        std::lock_guard<std::mutex> lock(processMutex_);
        if (!process_)
            return;
        FILETIME creation = {};
        FILETIME exit = {};
        FILETIME kernel = {};
        FILETIME user = {};
        if (GetProcessTimes(process_.get(), &creation, &exit, &kernel, &user)) {
            cpuTimeNs += (FileTimeToUInt64(kernel) + FileTimeToUInt64(user)) * 100ULL;
        }
        PROCESS_MEMORY_COUNTERS counters = {};
        counters.cb = sizeof(counters);
        if (GetProcessMemoryInfo(process_.get(), &counters, sizeof(counters)))
            memoryBytes = counters.WorkingSetSize;
    }

    mutable std::mutex metadataMutex_;
    FrameTarget target_;
    std::filesystem::path executablePath_;
    std::string detail_;

    mutable std::mutex processMutex_;
    fpsoverlay::win32::UniqueHandle stdoutRead_;
    fpsoverlay::win32::UniqueHandle process_;
    fpsoverlay::win32::UniqueHandle processThread_;
    std::wstring sessionName_;
    std::thread readerThread_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> diagnosticCaptureEnabled_{false};
    std::atomic<std::uint32_t> targetProcessId_{0};
    std::atomic<FrameProviderState> state_{FrameProviderState::Stopped};
    std::atomic<std::uint64_t> startAttemptTick_{0};

    mutable std::mutex aggregateMutex_;
    double applicationFps_ = 0.0;
    double displayedFps_ = 0.0;
    double onePercentLowFps_ = 0.0;
    std::uint64_t windowStartNs_ = 0;
    std::uint64_t windowApplicationFrames_ = 0;
    double windowApplicationFrameTimeMs_ = 0.0;
    std::uint64_t windowDisplayedFrames_ = 0;
    double windowDisplayedTimeMs_ = 0.0;
    std::uint64_t segment_ = 0;
    std::uint64_t histogramSequence_ = 0;
    PresentMode presentMode_ = PresentMode::Unknown;
    std::unordered_set<std::uint64_t> swapChains_;
    std::unordered_map<std::uint64_t, std::uint64_t> lastTimestampBySwapChain_;
    std::shared_ptr<FrameTimeHistogram> histogram_;
    std::atomic<std::shared_ptr<const FrameProviderSnapshot>> published_;

    mutable std::mutex queueMutex_;
    std::deque<FrameSample> diagnosticSamples_;
    std::atomic<std::uint64_t> lastSampleTick_{0};
    std::atomic<std::uint64_t> sampleCount_{0};
    std::atomic<double> samplesPerSecond_{0.0};
    std::atomic<std::uint64_t> droppedFrames_{0};
    std::atomic<std::uint64_t> repeatedFrames_{0};
    std::atomic<std::uint64_t> invalidSamples_{0};
    std::atomic<std::uint64_t> diagnosticQueueDrops_{0};
    std::atomic<std::uint64_t> parserCpuTimeNs_{0};
    std::atomic<std::uint64_t> stopDurationMs_{0};
};

PresentMonFrameProvider::PresentMonFrameProvider()
    : impl_(std::make_unique<Impl>()) {}

PresentMonFrameProvider::~PresentMonFrameProvider() = default;

void PresentMonFrameProvider::ConfigureExecutable(
    const std::filesystem::path& executablePath)
{
    impl_->ConfigureExecutable(executablePath);
}

bool PresentMonFrameProvider::Start(const FrameTarget& target)
{
    return impl_->Start(target);
}

void PresentMonFrameProvider::SetTarget(const FrameTarget& target)
{
    impl_->SetTarget(target);
}

void PresentMonFrameProvider::Stop() noexcept
{
    impl_->Stop();
}

void PresentMonFrameProvider::SetDiagnosticCaptureEnabled(bool enabled) noexcept
{
    impl_->SetDiagnosticCaptureEnabled(enabled);
}

std::shared_ptr<const FrameProviderSnapshot>
PresentMonFrameProvider::ReadSnapshot() const noexcept
{
    return impl_->ReadSnapshot();
}

FrameProviderStatus PresentMonFrameProvider::ReadStatus() const
{
    return impl_->ReadStatus();
}

std::vector<FrameSample> PresentMonFrameProvider::DrainSamples(
    std::size_t maximumSamples)
{
    return impl_->DrainSamples(maximumSamples);
}

bool ParsePresentMonCsvReplay(const std::vector<std::string>& lines,
                              std::vector<FrameSample>& samples,
                              std::string& error)
{
    samples.clear();
    error.clear();
    PresentMonCsvParser parser;
    for (const std::string& line : lines) {
        FrameSample sample;
        bool produced = false;
        if (!parser.Accept(line, sample, produced, error))
            return false;
        if (produced)
            samples.push_back(std::move(sample));
    }
    return true;
}

bool RunPresentMonProviderSelfTests()
{
    const std::vector<std::string> replay = {
        "Application,ProcessID,SwapChainAddress,PresentRuntime,SyncInterval,PresentFlags,AllowsTearing,PresentMode,FrameType,CPUStartQPCTime,MsCPUBusy,MsCPUWait,MsGPUBusy,MsGPUWait,DisplayLatency,DisplayedTime,MsBetweenPresents,MsInPresentAPI,MsBetweenAppStart",
        "game.exe,42,0x1000,DXGI,0,0,1,Hardware: Independent Flip,Application,1000.0000,4.0,12.6667,6.0,2.0,20.0,16.6667,16.6667,0.2,16.6667",
        "game.exe,42,0x2000,DXGI,0,0,1,Composed: Flip,Repeated,1016.6667,5.0,11.6667,6.0,2.0,21.0,16.6667,16.6667,0.2,16.6667",
        "game.exe,42,0x1000,DXGI,0,0,1,Hardware: Independent Flip,Application,1016.6667,4.0,12.6667,6.0,2.0,20.0,NA,16.6667,0.2,16.6667",
        "game.exe,42,0x1000,DXGI,0,0,1,Hardware: Independent Flip,Application,1008.0000,4.0,4.0,6.0,2.0,20.0,8.0000,8.0000,0.2,8.0000",
        "game.exe,42,0x2000,DXGI,0,0,1,Hardware Composed: Independent Flip,Intel XeSS-FG,1033.3334,5.0,11.6667,6.0,2.0,21.0,8.3333,16.6667,0.2,16.6667",
        "game.exe,42,0x1000,DXGI,0,0,1,Hardware: Independent Flip,Application,1016.6667,4.0,12.6667,6.0,2.0,20.0,16.6667,16.6667,0.2,16.6667",
    };
    std::vector<FrameSample> samples;
    std::string error;
    if (!ParsePresentMonCsvReplay(replay, samples, error) || samples.size() != 6)
        return false;
    if (samples[0].processId != 42 || samples[0].swapChainId != 0x1000 ||
        samples[0].presentMode != PresentMode::HardwareIndependentFlip ||
        !samples[0].cpuFrameTimeMs.available ||
        !samples[0].gpuBusyMs.available || !samples[0].displayedTimeMs.available)
        return false;
    if (samples[1].swapChainId != 0x2000 ||
        samples[1].outcome != FrameOutcome::Repeated ||
        samples[1].presentMode != PresentMode::ComposedFlip ||
        samples[1].applicationSubmitted)
        return false;
    if (samples[2].displayedTimeMs.available ||
        samples[2].outcome != FrameOutcome::Dropped)
        return false;
    if (samples[4].applicationSubmitted ||
        samples[4].presentMode !=
            PresentMode::HardwareComposedIndependentFlip ||
        samples[4].outcome != FrameOutcome::Presented)
        return false;

    if (NormalizeConsoleDiagnostic("\r\n  error: access denied.\0") !=
            "error: access denied." ||
        !IsCsvHeaderLine(replay.front())) {
        return false;
    }
    std::string diagnostic;
    AppendConsoleDiagnostic(diagnostic,
                            "error: failed to start trace session: access denied.");
    AppendConsoleDiagnostic(diagnostic, "Performance Log Users required.");
    if (diagnostic !=
        "error: failed to start trace session: access denied. | "
        "Performance Log Users required.") {
        return false;
    }

    const std::vector<std::string> minimalReplay = {
        "warning: reduced provider set",
        "Application,ProcessID,SwapChainAddress,PresentMode,CPUStartQPCTime,MsBetweenPresents,DisplayedTime",
        "game.exe,42,0x3000,Hardware: Independent Flip,1050.0000,16.6667,16.6667",
    };
    std::vector<FrameSample> minimalSamples;
    if (!ParsePresentMonCsvReplay(minimalReplay, minimalSamples, error) ||
        minimalSamples.size() != 1 ||
        !minimalSamples.front().cpuFrameTimeMs.available ||
        minimalSamples.front().gpuBusyMs.available) {
        return false;
    }

    PresentMonFrameProvider orderingProvider;
    orderingProvider.impl_->BeginReplayForSelfTest({42, "game.exe"});
    for (FrameSample sample : samples)
        orderingProvider.impl_->ConsumeReplayForSelfTest(std::move(sample));
    if (orderingProvider.ReadStatus().invalidSamples < 2)
        return false;

    PresentMonFrameProvider retargetProvider;
    retargetProvider.impl_->BeginReplayForSelfTest({42, "launcher.exe"});
    retargetProvider.impl_->ConsumeReplayForSelfTest(samples.front());
    retargetProvider.impl_->RetargetReplayForSelfTest({43, "game.exe"});
    retargetProvider.impl_->ConsumeReplayForSelfTest(samples.front());
    FrameSample retargetedSample = samples.front();
    retargetedSample.processId = 43;
    retargetProvider.impl_->ConsumeReplayForSelfTest(
        std::move(retargetedSample));
    const FrameProviderStatus retargetStatus = retargetProvider.ReadStatus();
    if (retargetStatus.target.processId != 43 ||
        retargetStatus.target.processName != "game.exe" ||
        retargetStatus.sampleCount != 1 ||
        retargetStatus.detail != "PresentMon frame stream active") {
        return false;
    }

    PresentMonFrameProvider aggregateProvider;
    aggregateProvider.impl_->BeginReplayForSelfTest({42, "game.exe"});
    for (int index = 0; index <= 126; ++index) {
        FrameSample sample;
        sample.processId = 42;
        sample.swapChainId = (index % 2 == 0) ? 0x1000 : 0x2000;
        sample.monotonicTimestampNs =
            1000000000ULL + static_cast<std::uint64_t>(index) * 8000000ULL;
        sample.applicationSubmitted = index % 2 == 0;
        sample.outcome = index == 20
            ? FrameOutcome::Dropped
            : (sample.applicationSubmitted
                   ? FrameOutcome::Presented : FrameOutcome::Repeated);
        sample.presentMode = index % 2 == 0
            ? PresentMode::HardwareIndependentFlip
            : PresentMode::ComposedFlip;
        sample.cpuFrameTimeMs = {16.0, true};
        if (index != 20)
            sample.displayedTimeMs = {8.0, true};
        sample.source = FrameSource::PresentMon;
        sample.quality = SampleQuality::Good;
        aggregateProvider.impl_->ConsumeReplayForSelfTest(std::move(sample));
    }
    const auto aggregate = aggregateProvider.ReadSnapshot();
    if (!aggregate || !aggregate->applicationFps.available ||
        std::abs(aggregate->applicationFps.value - 62.5) > 0.001 ||
        !aggregate->displayedFps.available ||
        aggregate->displayedFps.value < 124.0 ||
        aggregate->displayedFps.value > 126.0 ||
        !aggregate->onePercentLowFps.available ||
        std::abs(aggregate->onePercentLowFps.value - 62.5) > 0.001 ||
        aggregate->swapChainCount != 2 ||
        aggregate->status.droppedFrames != 1 ||
        aggregate->status.repeatedFrames != 63) {
        return false;
    }

    std::vector<FrameSample> invalid;
    const std::vector<std::string> badReplay = {
        "Application,ProcessID,SwapChainAddress,FrameTime",
        "game.exe,42,0x1000,16.6",
    };
    if (ParsePresentMonCsvReplay(badReplay, invalid, error) || error.empty())
        return false;

    const std::vector<std::string> damagedReplay = {
        replay.front(),
        "game.exe,broken-pid,0x1000,DXGI,0,0,1,Composed: Flip,Application,"
        "1000.0,4.0,12.6,6.0,2.0,20.0,16.6,16.6,0.2,16.6",
    };
    invalid.clear();
    error.clear();
    return !ParsePresentMonCsvReplay(damagedReplay, invalid, error) &&
           !error.empty();
}

}  // namespace fpsoverlay::telemetry
