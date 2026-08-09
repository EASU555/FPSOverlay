#include "GameSessionReportFeature.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <deque>
#include <dwmapi.h>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <mutex>
#include <numeric>
#include <shellapi.h>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <windowsx.h>

#include "imgui.h"
#include "SettingsUi.h"

namespace {

constexpr ULONGLONG kTargetStableMs = 2000;
constexpr ULONGLONG kLongUpdateGapMs = 10000;
constexpr ULONGLONG kSampleIntervalMs = 1000;
constexpr double kAutoOpenDurationSeconds = 30.0;
constexpr double kFpsStatisticsWarmupSeconds = 30.0;
constexpr double kMaximumCoveredSampleGapSeconds = 1.5;
constexpr float kMinimumReportFps = 5.0f;
constexpr float kMaximumReportFps = 1000.0f;
constexpr size_t kMaxSamples = 8u * 60u * 60u;
constexpr size_t kMaxHistoryEntries = 100;
constexpr size_t kMaxHistoryFilesInspected = 10000;
constexpr uintmax_t kMaxHistoryFileBytes = 16u * 1024u * 1024u;
constexpr size_t kMaxCsvLineBytes = 64u * 1024u;
constexpr size_t kFpsHistogramBins = 10001;
constexpr size_t kFrameTimeHistogramBins = 2001;
constexpr unsigned int kFpsStatisticsVersion = 2;

enum class MetricId {
    Fps,
    CpuUsage,
    CpuTemperature,
    CpuPower,
    GpuUsage,
    GpuTemperature,
    GpuPower,
    RamUsagePercent,
    RamUsedGb,
    VramUsagePercent,
    VramUsedGb,
    SystemPower,
    Count
};

struct MetricStatistics {
    double average = 0.0;
    double minimum = 0.0;
    double maximum = 0.0;
    size_t validSamples = 0;
};

struct HardwareInfo {
    std::string windowsVersion = "N/A";
    std::string cpuName = "N/A";
    std::string gpuName = "N/A";
    std::string displayMode = "N/A";
    double totalMemoryGb = 0.0;
};

enum class CsvSaveState {
    Disabled,
    Pending,
    Saved,
    Failed,
};

struct CsvSaveStatus {
    std::atomic<CsvSaveState> state{CsvSaveState::Disabled};
    mutable std::mutex mutex;
    std::filesystem::path path;
    std::string error;
};

struct CsvSaveSnapshot {
    CsvSaveState state = CsvSaveState::Disabled;
    std::filesystem::path path;
    std::string error;
};

struct SessionData {
    DWORD processId = 0;
    std::string processName;
    std::string gameName;
    SYSTEMTIME startLocal = {};
    SYSTEMTIME endLocal = {};
    ULONGLONG startTick = 0;
    ULONGLONG endTick = 0;
    ULONGLONG pausedMs = 0;
    ULONGLONG lastTargetTick = 0;
    SYSTEMTIME lastTargetLocal = {};
    ULONGLONG lastSampleTick = 0;
    ULONGLONG lastProcessCheckTick = 0;
    double durationSeconds = 0.0;
    double validSampleDurationSeconds = 0.0;
    HardwareInfo hardware;
    std::vector<GameSessionSample> samples;
    MetricStatistics statistics[static_cast<size_t>(MetricId::Count)] = {};
    double statisticSums[static_cast<size_t>(MetricId::Count)] = {};
    size_t totalSampleCount = 0;
    size_t retainedSampleStride = 1;
    unsigned int fpsStatisticsVersion = 0;
    size_t validPowerSampleCount = 0;
    bool statisticsAuthoritative = false;
    bool hasAnyValidSample = false;
    double firstValidSampleElapsed = 0.0;
    double lastValidSampleElapsed = 0.0;
    bool hasPreviousTimelineSample = false;
    bool previousTimelineSampleValid = false;
    bool previousTimelinePowerValid = false;
    double previousTimelineElapsed = 0.0;
    double powerCoveredDurationSeconds = 0.0;
    bool hasPreviousPowerSample = false;
    double previousPowerElapsed = 0.0;
    float previousPowerW = 0.0f;
    bool previousPowerEstimated = false;
    std::array<uint32_t, kFpsHistogramBins> fpsHistogramCounts = {};
    std::array<double, kFpsHistogramBins> fpsHistogramSums = {};
    std::array<unsigned long long, kFrameTimeHistogramBins>
        frameTimeHistogramCounts = {};
    std::array<double, kFrameTimeHistogramBins> frameTimeHistogramSumsMs = {};
    std::array<unsigned int, kFrameTimeHistogramBins> frameTimeSourceCounts = {};
    std::array<double, kFrameTimeHistogramBins> frameTimeSourceSumsMs = {};
    unsigned long long frameTimeSourceSequence = 0;
    unsigned long long frameTimeSourceSegment = 0;
    unsigned long long frameTimeSourceTotalSamples = 0;
    unsigned int frameTimeSource = 0;
    double frameTimeBinWidthMs = 0.0;
    double onePercentLowFps = 0.0;
    bool hasOnePercentLowFps = false;
    bool onePercentLowFromFrameTimes = false;
    bool onePercentLowFullSession = false;
    unsigned long long onePercentLowFrameSamples = 0;
    double energyWh = 0.0;
    bool energyIncludesEstimate = false;
    double powerCoveragePercent = 0.0;
    bool sampleLimitReached = false;
    std::filesystem::path csvPath;
    std::shared_ptr<CsvSaveStatus> csvSaveStatus =
        std::make_shared<CsvSaveStatus>();
};

struct CsvJob {
    std::shared_ptr<const SessionData> session;
};

struct HistoryEntry {
    std::filesystem::path path;
    std::filesystem::file_time_type modifiedTime = {};
    uintmax_t sizeBytes = 0;
    std::string gameName;
    std::string processName;
    std::string startTime;
    std::string duration;
    std::string averageFps;
};

struct WindowTitleSearch {
    DWORD processId = 0;
    std::wstring title;
};

CsvSaveSnapshot GetCsvSaveSnapshot(const SessionData& session)
{
    CsvSaveSnapshot snapshot;
    if (!session.csvSaveStatus)
        return snapshot;
    snapshot.state = session.csvSaveStatus->state.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(session.csvSaveStatus->mutex);
    snapshot.path = session.csvSaveStatus->path;
    snapshot.error = session.csvSaveStatus->error;
    return snapshot;
}

void SetCsvSaveStatus(const SessionData& session, CsvSaveState state,
                      const std::filesystem::path& path = {},
                      const std::string& error = {})
{
    if (!session.csvSaveStatus)
        return;
    {
        std::lock_guard<std::mutex> lock(session.csvSaveStatus->mutex);
        session.csvSaveStatus->path = path;
        session.csvSaveStatus->error = error;
    }
    session.csvSaveStatus->state.store(state, std::memory_order_release);
}

bool IsFinite(float value)
{
    return std::isfinite(static_cast<double>(value));
}

float ClampUsage(float value)
{
    return std::clamp(value, 0.0f, 100.0f);
}

bool ValidTemperature(float value)
{
    return IsFinite(value) && value >= 1.0f && value <= 150.0f;
}

bool ValidPower(float value)
{
    return IsFinite(value) && value > 0.0f;
}

bool ValidReportFps(double elapsedSeconds, float value)
{
    return elapsedSeconds >= kFpsStatisticsWarmupSeconds && IsFinite(value) &&
           value >= kMinimumReportFps && value <= kMaximumReportFps;
}

std::string WideToUtf8(const std::wstring& value)
{
    if (value.empty())
        return {};
    const int required = WideCharToMultiByte(CP_UTF8, 0, value.c_str(),
                                              static_cast<int>(value.size()),
                                              nullptr, 0, nullptr, nullptr);
    if (required <= 0)
        return {};
    std::string result(static_cast<size_t>(required), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(),
                        static_cast<int>(value.size()), result.data(), required,
                        nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& value)
{
    if (value.empty())
        return {};
    const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                             value.c_str(),
                                             static_cast<int>(value.size()),
                                             nullptr, 0);
    if (required <= 0)
        return {};
    std::wstring result(static_cast<size_t>(required), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(),
                        static_cast<int>(value.size()), result.data(), required);
    return result;
}

std::filesystem::path ExecutableDirectory()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
        return std::filesystem::current_path();
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path ReportDirectory()
{
    return ExecutableDirectory() / L"GameSessionReports";
}

std::string ReadRegistryString(HKEY root, const wchar_t* subKey,
                               const wchar_t* valueName)
{
    wchar_t buffer[512] = {};
    DWORD bytes = sizeof(buffer);
    const LONG result = RegGetValueW(root, subKey, valueName,
                                     RRF_RT_REG_SZ, nullptr, buffer, &bytes);
    if (result != ERROR_SUCCESS)
        return {};
    return WideToUtf8(buffer);
}

HardwareInfo QueryStaticHardwareInfo()
{
    HardwareInfo info;

    std::string productName = ReadRegistryString(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    const std::string displayVersion = ReadRegistryString(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion");
    const std::string build = ReadRegistryString(
        HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber");
    const long buildNumber = build.empty() ? 0 : std::strtol(build.c_str(), nullptr, 10);
    if (buildNumber >= 22000) {
        const size_t legacyName = productName.find("Windows 10");
        if (legacyName != std::string::npos)
            productName.replace(legacyName, strlen("Windows 10"), "Windows 11");
    }
    if (!productName.empty()) {
        info.windowsVersion = productName;
        if (!displayVersion.empty())
            info.windowsVersion += " " + displayVersion;
        if (!build.empty())
            info.windowsVersion += " (" + build + ")";
    }

    const std::string cpuName = ReadRegistryString(
        HKEY_LOCAL_MACHINE,
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
        L"ProcessorNameString");
    if (!cpuName.empty())
        info.cpuName = cpuName;

    DISPLAY_DEVICEW displayDevice = {};
    displayDevice.cb = sizeof(displayDevice);
    for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &displayDevice, 0); ++index) {
        const bool active = (displayDevice.StateFlags & DISPLAY_DEVICE_ACTIVE) != 0;
        const bool mirroring = (displayDevice.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) != 0;
        if (active && !mirroring && displayDevice.DeviceString[0] != L'\0') {
            info.gpuName = WideToUtf8(displayDevice.DeviceString);
            break;
        }
        displayDevice = {};
        displayDevice.cb = sizeof(displayDevice);
    }

    MEMORYSTATUSEX memory = {};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        info.totalMemoryGb = static_cast<double>(memory.ullTotalPhys) /
                             (1024.0 * 1024.0 * 1024.0);
    }

    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
        char display[96] = {};
        snprintf(display, sizeof(display), "%lu x %lu @ %lu Hz",
                 mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
        info.displayMode = display;
    }
    return info;
}

BOOL CALLBACK FindWindowTitleCallback(HWND hwnd, LPARAM parameter)
{
    auto* search = reinterpret_cast<WindowTitleSearch*>(parameter);
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    if (processId != search->processId || !IsWindowVisible(hwnd))
        return TRUE;

    wchar_t title[512] = {};
    if (GetWindowTextW(hwnd, title, static_cast<int>(std::size(title))) <= 0)
        return TRUE;
    search->title = title;
    return FALSE;
}

std::string FindWindowTitle(DWORD processId)
{
    WindowTitleSearch search;
    search.processId = processId;
    EnumWindows(FindWindowTitleCallback, reinterpret_cast<LPARAM>(&search));
    return WideToUtf8(search.title);
}

bool IsKnownSystemWindowTitle(const std::string& title)
{
    static constexpr std::array<const char*, 12> titles = {{
        "系统托盘溢出窗口。",
        "系统托盘溢出窗口",
        "System Tray Overflow Window.",
        "System Tray Overflow Window",
        "任务切换",
        "Task Switching",
        "开始",
        "Start",
        "搜索",
        "Search",
        "通知中心",
        "Notification Center",
    }};
    return std::any_of(titles.begin(), titles.end(),
                       [&title](const char* knownTitle) {
                           return title == knownTitle;
                       });
}

std::string NormalizeGameDisplayName(const std::string& title,
                                     const std::string& processName)
{
    if (!title.empty() && !IsKnownSystemWindowTitle(title))
        return title;
    return processName.empty() ? "unknown.exe" : processName;
}

std::string QueryProcessFilename(DWORD processId)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process)
        return {};
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    std::string result;
    if (QueryFullProcessImageNameW(process, 0, path.data(), &length)) {
        path.resize(length);
        result = WideToUtf8(std::filesystem::path(path).filename().wstring());
    }
    CloseHandle(process);
    return result;
}

bool ProcessDefinitelyExited(DWORD processId)
{
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, processId);
    if (!process)
        return GetLastError() == ERROR_INVALID_PARAMETER;
    const DWORD waitResult = WaitForSingleObject(process, 0);
    CloseHandle(process);
    return waitResult == WAIT_OBJECT_0;
}

SYSTEMTIME CurrentLocalTime()
{
    SYSTEMTIME time = {};
    GetLocalTime(&time);
    return time;
}

bool HasTimeValue(const SYSTEMTIME& time)
{
    return time.wYear != 0;
}

std::string FormatLocalTime(const SYSTEMTIME& time)
{
    if (!HasTimeValue(time))
        return "N/A";
    char buffer[64] = {};
    snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u",
             time.wYear, time.wMonth, time.wDay,
             time.wHour, time.wMinute, time.wSecond);
    return buffer;
}

std::string FormatDuration(double seconds)
{
    const unsigned long long total = static_cast<unsigned long long>((std::max)(0.0, seconds));
    const unsigned long long hours = total / 3600ULL;
    const unsigned long long minutes = (total % 3600ULL) / 60ULL;
    const unsigned long long remainingSeconds = total % 60ULL;
    char buffer[96] = {};
    if (hours > 0) {
        snprintf(buffer, sizeof(buffer), "%llu 小时 %llu 分钟 %llu 秒",
                 hours, minutes, remainingSeconds);
    } else if (minutes > 0) {
        snprintf(buffer, sizeof(buffer), "%llu 分钟 %llu 秒",
                 minutes, remainingSeconds);
    } else {
        snprintf(buffer, sizeof(buffer), "%llu 秒", remainingSeconds);
    }
    return buffer;
}

std::string FormatDurationShort(double seconds)
{
    const unsigned long long total = static_cast<unsigned long long>((std::max)(0.0, seconds));
    const unsigned long long hours = total / 3600ULL;
    const unsigned long long minutes = (total % 3600ULL) / 60ULL;
    const unsigned long long remainingSeconds = total % 60ULL;
    char buffer[48] = {};
    if (hours > 0)
        snprintf(buffer, sizeof(buffer), "%02llu:%02llu:%02llu", hours, minutes, remainingSeconds);
    else
        snprintf(buffer, sizeof(buffer), "%02llu:%02llu", minutes, remainingSeconds);
    return buffer;
}

double SessionElapsedSeconds(const SessionData& session, ULONGLONG tick)
{
    if (tick <= session.startTick)
        return 0.0;
    const ULONGLONG rawElapsed = tick - session.startTick;
    const ULONGLONG elapsed = rawElapsed > session.pausedMs
        ? rawElapsed - session.pausedMs : 0;
    return static_cast<double>(elapsed) / 1000.0;
}

std::pair<float, bool> MetricValue(const GameSessionSample& sample, MetricId metric)
{
    switch (metric) {
    case MetricId::Fps:                 return {sample.fps, sample.fpsValid};
    case MetricId::CpuUsage:            return {sample.cpuUsage, sample.cpuUsageValid};
    case MetricId::CpuTemperature:      return {sample.cpuTemperature, sample.cpuTemperatureValid};
    case MetricId::CpuPower:            return {sample.cpuPackagePower, sample.cpuPackagePowerValid};
    case MetricId::GpuUsage:            return {sample.gpuUsage, sample.gpuUsageValid};
    case MetricId::GpuTemperature:      return {sample.gpuTemperature, sample.gpuTemperatureValid};
    case MetricId::GpuPower:            return {sample.gpuPower, sample.gpuPowerValid};
    case MetricId::RamUsagePercent:     return {sample.ramUsagePercent, sample.ramUsagePercentValid};
    case MetricId::RamUsedGb:           return {sample.ramUsedGb, sample.ramUsedGbValid};
    case MetricId::VramUsagePercent:    return {sample.vramUsagePercent, sample.vramUsagePercentValid};
    case MetricId::VramUsedGb:          return {sample.vramUsedGb, sample.vramUsedGbValid};
    case MetricId::SystemPower:         return {sample.systemPower, sample.systemPowerValid};
    default:                            return {0.0f, false};
    }
}

MetricStatistics CalculateStatistics(const std::vector<GameSessionSample>& samples,
                                      MetricId metric)
{
    MetricStatistics result;
    double total = 0.0;
    for (const GameSessionSample& sample : samples) {
        const auto [value, valid] = MetricValue(sample, metric);
        if (!valid || !IsFinite(value))
            continue;
        if (result.validSamples == 0) {
            result.minimum = value;
            result.maximum = value;
        } else {
            result.minimum = (std::min)(result.minimum, static_cast<double>(value));
            result.maximum = (std::max)(result.maximum, static_cast<double>(value));
        }
        total += value;
        ++result.validSamples;
    }
    if (result.validSamples > 0)
        result.average = total / static_cast<double>(result.validSamples);
    return result;
}

double CalculateOnePercentLow(const std::vector<GameSessionSample>& samples,
                              bool& valid)
{
    std::vector<float> values;
    values.reserve(samples.size());
    for (const GameSessionSample& sample : samples) {
        if (sample.fpsValid && IsFinite(sample.fps) && sample.fps > 0.0f)
            values.push_back(sample.fps);
    }
    if (values.empty()) {
        valid = false;
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const size_t lowCount = (std::max)(
        static_cast<size_t>(1),
        static_cast<size_t>(std::ceil(static_cast<double>(values.size()) * 0.01)));
    const double sum = std::accumulate(values.begin(), values.begin() + lowCount, 0.0);
    valid = true;
    return sum / static_cast<double>(lowCount);
}

void RecalculateFpsStatistics(SessionData& session)
{
    session.statistics[static_cast<size_t>(MetricId::Fps)] =
        CalculateStatistics(session.samples, MetricId::Fps);
    session.onePercentLowFps = CalculateOnePercentLow(
        session.samples, session.hasOnePercentLowFps);
    session.onePercentLowFromFrameTimes = false;
    session.onePercentLowFullSession = false;
    session.onePercentLowFrameSamples =
        session.statistics[static_cast<size_t>(MetricId::Fps)].validSamples;
}

bool SampleHasAnyValidValue(const GameSessionSample& sample)
{
    return sample.fpsValid || sample.cpuUsageValid || sample.cpuTemperatureValid ||
           sample.cpuPackagePowerValid || sample.gpuUsageValid ||
           sample.gpuTemperatureValid || sample.gpuPowerValid ||
           sample.ramUsagePercentValid || sample.ramUsedGbValid ||
           sample.vramUsagePercentValid || sample.vramUsedGbValid ||
           sample.systemPowerValid;
}

void MergeFrameTimeHistogram(SessionData& session,
                             const FeatureContext& context,
                             double elapsedSeconds)
{
    if (context.frameTimeHistogramSequence == 0 ||
        context.frameTimeHistogramSequence == session.frameTimeSourceSequence) {
        return;
    }

    session.frameTimeSourceSequence = context.frameTimeHistogramSequence;
    if (context.frameTimeHistogramProcessId != session.processId ||
        context.frameTimeHistogramCounts == nullptr ||
        context.frameTimeHistogramSumsMs == nullptr ||
        context.frameTimeHistogramBinCount != kFrameTimeHistogramBins ||
        !std::isfinite(context.frameTimeHistogramBinWidthMs) ||
        context.frameTimeHistogramBinWidthMs <= 0.0) {
        return;
    }

    bool resetBaseline =
        session.frameTimeSourceSegment == 0 ||
        session.frameTimeSourceSegment != context.frameTimeHistogramSegment ||
        session.frameTimeSource != context.frameTimeHistogramSource ||
        session.frameTimeSourceTotalSamples >
            context.frameTimeHistogramTotalSamples ||
        session.frameTimeBinWidthMs != context.frameTimeHistogramBinWidthMs;
    if (!resetBaseline) {
        for (size_t index = 0; index < kFrameTimeHistogramBins; ++index) {
            if (context.frameTimeHistogramCounts[index] <
                    session.frameTimeSourceCounts[index] ||
                context.frameTimeHistogramSumsMs[index] + 0.000001 <
                    session.frameTimeSourceSumsMs[index]) {
                resetBaseline = true;
                break;
            }
        }
    }

    if (!resetBaseline && elapsedSeconds > kFpsStatisticsWarmupSeconds) {
        for (size_t index = 0; index < kFrameTimeHistogramBins; ++index) {
            session.frameTimeHistogramCounts[index] +=
                static_cast<unsigned long long>(
                    context.frameTimeHistogramCounts[index] -
                    session.frameTimeSourceCounts[index]);
            session.frameTimeHistogramSumsMs[index] +=
                context.frameTimeHistogramSumsMs[index] -
                session.frameTimeSourceSumsMs[index];
        }
    }

    std::copy_n(context.frameTimeHistogramCounts,
                kFrameTimeHistogramBins,
                session.frameTimeSourceCounts.begin());
    std::copy_n(context.frameTimeHistogramSumsMs,
                kFrameTimeHistogramBins,
                session.frameTimeSourceSumsMs.begin());
    session.frameTimeSourceSegment = context.frameTimeHistogramSegment;
    session.frameTimeSourceTotalSamples = context.frameTimeHistogramTotalSamples;
    session.frameTimeSource = context.frameTimeHistogramSource;
    session.frameTimeBinWidthMs = context.frameTimeHistogramBinWidthMs;
}

bool CalculateFrameTimeOnePercentLow(SessionData& session)
{
    unsigned long long totalSamples = 0;
    for (const unsigned long long count : session.frameTimeHistogramCounts)
        totalSamples += count;
    if (totalSamples < 30)
        return false;

    unsigned long long remaining = (std::max)(
        1ULL, static_cast<unsigned long long>(
                  std::ceil(static_cast<double>(totalSamples) * 0.01)));
    const unsigned long long requested = remaining;
    double slowFrameTimeSumMs = 0.0;
    for (size_t reverse = kFrameTimeHistogramBins;
         reverse > 0 && remaining > 0; --reverse) {
        const size_t index = reverse - 1;
        const unsigned long long count = session.frameTimeHistogramCounts[index];
        if (count == 0)
            continue;
        const unsigned long long take = (std::min)(remaining, count);
        slowFrameTimeSumMs += session.frameTimeHistogramSumsMs[index] *
            static_cast<double>(take) / static_cast<double>(count);
        remaining -= take;
    }
    if (remaining != 0 || slowFrameTimeSumMs <= 0.0)
        return false;

    const double averageSlowFrameTimeMs =
        slowFrameTimeSumMs / static_cast<double>(requested);
    const double lowFps = 1000.0 / averageSlowFrameTimeMs;
    if (!std::isfinite(lowFps) || lowFps <= 0.0)
        return false;

    session.onePercentLowFps = lowFps;
    session.hasOnePercentLowFps = true;
    session.onePercentLowFromFrameTimes = true;
    session.onePercentLowFullSession = true;
    session.onePercentLowFrameSamples = totalSamples;
    return true;
}

void AccumulateLiveSample(SessionData& session,
                          const GameSessionSample& sample)
{
    ++session.totalSampleCount;
    for (size_t index = 0; index < static_cast<size_t>(MetricId::Count); ++index) {
        const auto [value, valid] = MetricValue(
            sample, static_cast<MetricId>(index));
        if (!valid || !IsFinite(value))
            continue;
        MetricStatistics& statistics = session.statistics[index];
        if (statistics.validSamples == 0) {
            statistics.minimum = value;
            statistics.maximum = value;
        } else {
            statistics.minimum = (std::min)(statistics.minimum, static_cast<double>(value));
            statistics.maximum = (std::max)(statistics.maximum, static_cast<double>(value));
        }
        session.statisticSums[index] += value;
        ++statistics.validSamples;
        statistics.average = session.statisticSums[index] /
            static_cast<double>(statistics.validSamples);
    }

    if (sample.fpsValid && IsFinite(sample.fps) && sample.fps > 0.0f) {
        const size_t bin = (std::min)(
            kFpsHistogramBins - 1,
            static_cast<size_t>(std::lround(sample.fps * 10.0f)));
        ++session.fpsHistogramCounts[bin];
        session.fpsHistogramSums[bin] += sample.fps;
    }

    const bool anyValid = SampleHasAnyValidValue(sample);
    if (session.hasPreviousTimelineSample) {
        const double elapsed = sample.elapsedSeconds -
                               session.previousTimelineElapsed;
        if (elapsed > 0.0) {
            const double covered = (std::min)(
                elapsed, kMaximumCoveredSampleGapSeconds);
            if (anyValid && session.previousTimelineSampleValid)
                session.validSampleDurationSeconds += covered;
            if (sample.systemPowerValid &&
                session.previousTimelinePowerValid) {
                session.powerCoveredDurationSeconds += covered;
            }
        }
    }
    session.hasPreviousTimelineSample = true;
    session.previousTimelineSampleValid = anyValid;
    session.previousTimelinePowerValid = sample.systemPowerValid;
    session.previousTimelineElapsed = sample.elapsedSeconds;

    if (anyValid) {
        if (!session.hasAnyValidSample) {
            session.hasAnyValidSample = true;
            session.firstValidSampleElapsed = sample.elapsedSeconds;
        }
        session.lastValidSampleElapsed = sample.elapsedSeconds;
    }

    if (!sample.systemPowerValid) {
        session.hasPreviousPowerSample = false;
        return;
    }
    ++session.validPowerSampleCount;
    session.energyIncludesEstimate =
        session.energyIncludesEstimate || sample.systemPowerEstimated;
    if (session.hasPreviousPowerSample) {
        const double elapsedSeconds =
            sample.elapsedSeconds - session.previousPowerElapsed;
        if (elapsedSeconds > 0.0 && elapsedSeconds <= 3.0) {
            session.energyWh +=
                (static_cast<double>(session.previousPowerW) + sample.systemPower) *
                0.5 * elapsedSeconds / 3600.0;
            session.energyIncludesEstimate = session.energyIncludesEstimate ||
                session.previousPowerEstimated;
        }
    }
    session.hasPreviousPowerSample = true;
    session.previousPowerElapsed = sample.elapsedSeconds;
    session.previousPowerW = sample.systemPower;
    session.previousPowerEstimated = sample.systemPowerEstimated;
}

void FinalizeLiveStatistics(SessionData& session)
{
    session.onePercentLowFps = 0.0;
    session.hasOnePercentLowFps = false;
    session.onePercentLowFromFrameTimes = false;
    session.onePercentLowFullSession = false;
    session.onePercentLowFrameSamples = 0;
    if (!CalculateFrameTimeOnePercentLow(session)) {
        size_t fpsSamples = 0;
        for (const uint32_t count : session.fpsHistogramCounts)
            fpsSamples += count;
        session.onePercentLowFrameSamples = fpsSamples;
        if (fpsSamples > 0) {
        size_t remaining = (std::max)(
            static_cast<size_t>(1),
            static_cast<size_t>(std::ceil(static_cast<double>(fpsSamples) * 0.01)));
        double sum = 0.0;
        const size_t requested = remaining;
        for (size_t index = 0; index < kFpsHistogramBins && remaining > 0; ++index) {
            const size_t count = session.fpsHistogramCounts[index];
            if (count == 0)
                continue;
            const size_t take = (std::min)(remaining, count);
            sum += session.fpsHistogramSums[index] *
                static_cast<double>(take) / static_cast<double>(count);
            remaining -= take;
        }
        session.onePercentLowFps = sum / static_cast<double>(requested);
        session.hasOnePercentLowFps = true;
        }
    }
    session.powerCoveragePercent = session.durationSeconds > 0.0
        ? std::clamp(session.powerCoveredDurationSeconds * 100.0 /
                         session.durationSeconds,
                     0.0, 100.0)
        : 0.0;
    session.statisticsAuthoritative = true;
}

void CalculateSessionStatistics(SessionData& session)
{
    session.energyWh = 0.0;
    session.energyIncludesEstimate = false;
    session.powerCoveragePercent = 0.0;
    session.validSampleDurationSeconds = 0.0;
    session.powerCoveredDurationSeconds = 0.0;
    session.onePercentLowFps = 0.0;
    session.hasOnePercentLowFps = false;
    session.onePercentLowFromFrameTimes = false;
    session.onePercentLowFullSession = false;
    session.onePercentLowFrameSamples = 0;
    for (size_t index = 0; index < static_cast<size_t>(MetricId::Count); ++index) {
        session.statistics[index] = CalculateStatistics(
            session.samples, static_cast<MetricId>(index));
    }
    RecalculateFpsStatistics(session);

    size_t validPowerSamples = 0;
    const GameSessionSample* previous = nullptr;
    for (const GameSessionSample& sample : session.samples) {
        if (sample.systemPowerValid) {
            ++validPowerSamples;
            session.energyIncludesEstimate =
                session.energyIncludesEstimate || sample.systemPowerEstimated;
        }
        if (previous) {
            const double elapsedSeconds =
                sample.elapsedSeconds - previous->elapsedSeconds;
            if (elapsedSeconds > 0.0) {
                const double covered = (std::min)(
                    elapsedSeconds, kMaximumCoveredSampleGapSeconds);
                if (SampleHasAnyValidValue(*previous) &&
                    SampleHasAnyValidValue(sample)) {
                    session.validSampleDurationSeconds += covered;
                }
                if (previous->systemPowerValid && sample.systemPowerValid) {
                    session.powerCoveredDurationSeconds += covered;
                    if (elapsedSeconds <= 3.0) {
                        session.energyWh +=
                            (static_cast<double>(previous->systemPower) +
                             sample.systemPower) *
                            0.5 * elapsedSeconds / 3600.0;
                        if (previous->systemPowerEstimated ||
                            sample.systemPowerEstimated) {
                            session.energyIncludesEstimate = true;
                        }
                    }
                }
            }
        }
        previous = &sample;
    }
    if (session.durationSeconds > 0.0) {
        session.powerCoveragePercent = std::clamp(
            session.powerCoveredDurationSeconds * 100.0 /
                session.durationSeconds,
            0.0, 100.0);
    }
    session.totalSampleCount = session.samples.size();
    session.validPowerSampleCount = validPowerSamples;
    session.statisticsAuthoritative = true;
}

#if defined(FPSOVERLAY_UI_QA)
bool RunStatisticsSelfTest()
{
    if (ValidReportFps(kFpsStatisticsWarmupSeconds - 0.001, 60.0f) ||
        !ValidReportFps(kFpsStatisticsWarmupSeconds, 60.0f) ||
        ValidReportFps(60.0, 2.2f) || ValidReportFps(60.0, 1598.4f) ||
        !ValidTemperature(101.0f)) {
        return false;
    }
    SessionData session;
    session.samples.reserve(200);
    for (int index = 1; index <= 200; ++index) {
        GameSessionSample sample;
        sample.elapsedSeconds = static_cast<double>(index);
        sample.fps = static_cast<float>(index);
        sample.fpsValid = true;
        if (index == 2 || index == 3) {
            sample.cpuTemperature = index == 2 ? 50.0f : 70.0f;
            sample.cpuTemperatureValid = true;
        }
        if (index <= 2) {
            sample.systemPower = index == 1 ? 100.0f : 200.0f;
            sample.systemPowerValid = true;
            sample.systemPowerEstimated = index == 2;
        }
        session.samples.push_back(sample);
    }
    CalculateSessionStatistics(session);
    SessionData liveSession;
    for (const GameSessionSample& sample : session.samples)
        AccumulateLiveSample(liveSession, sample);
    FinalizeLiveStatistics(liveSession);
    SessionData frameTimeSession;
    frameTimeSession.frameTimeHistogramCounts[40] = 990;
    frameTimeSession.frameTimeHistogramSumsMs[40] = 19800.0;
    frameTimeSession.frameTimeHistogramCounts[200] = 10;
    frameTimeSession.frameTimeHistogramSumsMs[200] = 1000.0;
    FinalizeLiveStatistics(frameTimeSession);

    const MetricStatistics& fps =
        session.statistics[static_cast<size_t>(MetricId::Fps)];
    const MetricStatistics& temperature =
        session.statistics[static_cast<size_t>(MetricId::CpuTemperature)];
    const double expectedEnergyWh = 150.0 / 3600.0;
    return fps.validSamples == 200 && std::fabs(fps.average - 100.5) < 0.0001 &&
           std::fabs(fps.minimum - 1.0) < 0.0001 &&
           std::fabs(fps.maximum - 200.0) < 0.0001 &&
           session.hasOnePercentLowFps &&
           std::fabs(session.onePercentLowFps - 1.5) < 0.0001 &&
           temperature.validSamples == 2 &&
           std::fabs(temperature.average - 60.0) < 0.0001 &&
           std::fabs(temperature.minimum - 50.0) < 0.0001 &&
           std::fabs(temperature.maximum - 70.0) < 0.0001 &&
           std::fabs(session.energyWh - expectedEnergyWh) < 0.000001 &&
           session.energyIncludesEstimate &&
           liveSession.totalSampleCount == session.samples.size() &&
           liveSession.statistics[static_cast<size_t>(MetricId::Fps)].validSamples ==
               fps.validSamples &&
           std::fabs(liveSession.statistics[static_cast<size_t>(MetricId::Fps)].average -
                     fps.average) < 0.0001 &&
           std::fabs(liveSession.energyWh - session.energyWh) < 0.000001 &&
           std::fabs(liveSession.onePercentLowFps - session.onePercentLowFps) < 0.0001 &&
           frameTimeSession.hasOnePercentLowFps &&
           frameTimeSession.onePercentLowFromFrameTimes &&
           frameTimeSession.onePercentLowFullSession &&
           frameTimeSession.onePercentLowFrameSamples == 1000 &&
           std::fabs(frameTimeSession.onePercentLowFps - 10.0) < 0.0001;
}
#endif

std::string CsvEscape(const std::string& value)
{
    if (value.find_first_of(",\"\r\n") == std::string::npos)
        return value;
    std::string escaped = "\"";
    for (const char character : value) {
        if (character == '\"')
            escaped += "\"\"";
        else
            escaped += character;
    }
    escaped += '\"';
    return escaped;
}

bool StartsWithSpreadsheetFormula(const std::string& value)
{
    if (value.empty())
        return false;
    const unsigned char first = static_cast<unsigned char>(value.front());
    return first == '=' || first == '+' || first == '-' || first == '@' ||
           first == '\t' || first == '\r';
}

std::string CsvExternalText(const std::string& value)
{
    return CsvEscape(StartsWithSpreadsheetFormula(value)
        ? std::string("'") + value : value);
}

std::string DecodeCsvExternalText(const std::string& value)
{
    if (value.size() >= 2 && value.front() == '\'' &&
        StartsWithSpreadsheetFormula(value.substr(1))) {
        return value.substr(1);
    }
    return value;
}

std::string NumberOrNa(bool valid, double value, int precision = 2)
{
    if (!valid || !std::isfinite(value))
        return "N/A";
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::fixed << std::setprecision(precision) << value;
    return output.str();
}

const char* MetricName(MetricId metric)
{
    switch (metric) {
    case MetricId::Fps:              return "FPS";
    case MetricId::CpuUsage:         return "CPU 占用 (%)";
    case MetricId::CpuTemperature:   return "CPU 温度 (°C)";
    case MetricId::CpuPower:         return "CPU 功耗 (W)";
    case MetricId::GpuUsage:         return "GPU 占用 (%)";
    case MetricId::GpuTemperature:   return "GPU 温度 (°C)";
    case MetricId::GpuPower:         return "GPU 功耗 (W)";
    case MetricId::RamUsagePercent:  return "内存占用 (%)";
    case MetricId::RamUsedGb:        return "内存已用 (GB)";
    case MetricId::VramUsagePercent: return "显存占用 (%)";
    case MetricId::VramUsedGb:       return "显存已用 (GB)";
    case MetricId::SystemPower:      return "整机功耗 (W)";
    default:                         return "N/A";
    }
}

bool MetricIdFromName(const std::string& name, MetricId& metric)
{
    for (size_t index = 0; index < static_cast<size_t>(MetricId::Count); ++index) {
        const MetricId candidate = static_cast<MetricId>(index);
        if (name == MetricName(candidate)) {
            metric = candidate;
            return true;
        }
    }
    return false;
}

std::string BuildCsv(const SessionData& session)
{
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << "游戏会话概要\r\n";
    output << "字段,值\r\n";
    output << "游戏名称," << CsvExternalText(session.gameName) << "\r\n";
    output << "游戏进程," << CsvExternalText(session.processName) << "\r\n";
    output << "游戏 PID," << session.processId << "\r\n";
    output << "开始时间," << CsvEscape(FormatLocalTime(session.startLocal)) << "\r\n";
    output << "结束时间," << CsvEscape(FormatLocalTime(session.endLocal)) << "\r\n";
    output << "游戏时长," << CsvEscape(FormatDuration(session.durationSeconds)) << "\r\n";
    output << "游戏时长(秒)," << std::fixed << std::setprecision(3)
           << session.durationSeconds << "\r\n";
    output << "有效采样时长(秒)," << std::fixed << std::setprecision(1)
           << session.validSampleDurationSeconds << "\r\n";
    output << "功耗数据覆盖率(%)," << std::fixed << std::setprecision(1)
           << session.powerCoveragePercent << "\r\n";
    output << "总采样次数," << session.totalSampleCount << "\r\n";
    output << "曲线保留步长," << session.retainedSampleStride << "\r\n";
    output << "FPS统计规则版本," << session.fpsStatisticsVersion << "\r\n";
    output << (session.energyIncludesEstimate ? "估算用电量(度)," : "实际用电量(度),")
           << std::fixed << std::setprecision(6) << session.energyWh / 1000.0 << "\r\n";
    output << "样本上限保护," << (session.sampleLimitReached ? "已触发" : "未触发") << "\r\n\r\n";

    output << "硬件信息\r\n";
    output << "项目,值\r\n";
    output << "Windows," << CsvExternalText(session.hardware.windowsVersion) << "\r\n";
    output << "CPU," << CsvExternalText(session.hardware.cpuName) << "\r\n";
    output << "GPU," << CsvExternalText(session.hardware.gpuName) << "\r\n";
    output << "总内存(GB)," << NumberOrNa(session.hardware.totalMemoryGb > 0.0,
                                            session.hardware.totalMemoryGb, 2) << "\r\n";
    output << "显示器," << CsvExternalText(session.hardware.displayMode) << "\r\n\r\n";

    output << "指标统计\r\n";
    output << "指标,平均值,最低值,最高值,有效样本数\r\n";
    for (size_t index = 0; index < static_cast<size_t>(MetricId::Count); ++index) {
        const MetricId metric = static_cast<MetricId>(index);
        const MetricStatistics& stats = session.statistics[index];
        const bool valid = stats.validSamples > 0;
        output << CsvEscape(MetricName(metric)) << ','
               << NumberOrNa(valid, stats.average) << ','
               << NumberOrNa(valid, stats.minimum) << ','
               << NumberOrNa(valid, stats.maximum) << ','
               << stats.validSamples << "\r\n";
    }
    output << "完整会话帧时间统计,"
           << (session.onePercentLowFullSession ? "1" : "0") << "\r\n";
    output << (session.onePercentLowFromFrameTimes
                   ? "FPS 1% Low（完整帧时间）," : "FPS 1% Low（逐秒样本）,")
           << NumberOrNa(session.hasOnePercentLowFps,
                         session.onePercentLowFps)
           << ",,," << session.onePercentLowFrameSamples << "\r\n\r\n";

    output << "逐秒样本\r\n";
    output << "经过时间(秒),FPS,CPU占用(%),CPU温度(°C),CPU功耗(W),"
              "GPU占用(%),GPU温度(°C),GPU功耗(W),内存占用(%),内存已用(GB),"
              "显存占用(%),显存已用(GB),整机功耗(W),整机功耗是否估算,功耗置信度(%)\r\n";
    for (const GameSessionSample& sample : session.samples) {
        output << std::fixed << std::setprecision(3) << sample.elapsedSeconds << ','
               << NumberOrNa(sample.fpsValid, sample.fps) << ','
               << NumberOrNa(sample.cpuUsageValid, sample.cpuUsage) << ','
               << NumberOrNa(sample.cpuTemperatureValid, sample.cpuTemperature) << ','
               << NumberOrNa(sample.cpuPackagePowerValid, sample.cpuPackagePower) << ','
               << NumberOrNa(sample.gpuUsageValid, sample.gpuUsage) << ','
               << NumberOrNa(sample.gpuTemperatureValid, sample.gpuTemperature) << ','
               << NumberOrNa(sample.gpuPowerValid, sample.gpuPower) << ','
               << NumberOrNa(sample.ramUsagePercentValid, sample.ramUsagePercent) << ','
               << NumberOrNa(sample.ramUsedGbValid, sample.ramUsedGb) << ','
               << NumberOrNa(sample.vramUsagePercentValid, sample.vramUsagePercent) << ','
               << NumberOrNa(sample.vramUsedGbValid, sample.vramUsedGb) << ','
               << NumberOrNa(sample.systemPowerValid, sample.systemPower) << ','
               << (sample.systemPowerValid ? (sample.systemPowerEstimated ? "1" : "0") : "N/A") << ','
               << (sample.systemPowerValid ? std::to_string(sample.powerConfidence) : "N/A")
               << "\r\n";
    }
    return output.str();
}

std::wstring SanitizeFilename(const std::string& processName)
{
    std::wstring value = Utf8ToWide(processName);
    if (value.empty())
        value = L"game";
    for (wchar_t& character : value) {
        if (character < 32 || wcschr(L"<>:\"/\\|?*", character))
            character = L'_';
    }
    while (!value.empty() && (value.back() == L'.' || value.back() == L' '))
        value.pop_back();
    if (value.empty())
        value = L"game";
    if (value.size() > 96)
        value.resize(96);
    return value;
}

std::filesystem::path BuildCsvPath(const SessionData& session)
{
    wchar_t timestamp[32] = {};
    swprintf_s(timestamp, L"%04u%02u%02u-%02u%02u%02u",
               session.startLocal.wYear, session.startLocal.wMonth,
               session.startLocal.wDay, session.startLocal.wHour,
               session.startLocal.wMinute, session.startLocal.wSecond);
    const std::filesystem::path basePath = ReportDirectory() /
        (std::wstring(timestamp) + L"_" + SanitizeFilename(session.processName) + L".csv");
    static std::mutex reservationMutex;
    static std::deque<std::pair<std::filesystem::path, ULONGLONG>> reservations;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(reservationMutex);
    while (!reservations.empty() && now - reservations.front().second > 60000)
        reservations.pop_front();

    const std::wstring stem = basePath.stem().wstring();
    for (unsigned int sequence = 1; sequence <= 9999; ++sequence) {
        const std::filesystem::path candidate = sequence == 1
            ? basePath
            : basePath.parent_path() /
                (stem + L"_" + std::to_wstring(sequence) + basePath.extension().wstring());
        const bool reserved = std::any_of(
            reservations.begin(), reservations.end(),
            [&candidate](const auto& entry) { return entry.first == candidate; });
        std::error_code fileError;
        if (!reserved && !std::filesystem::exists(candidate, fileError) && !fileError) {
            reservations.emplace_back(candidate, now);
            return candidate;
        }
    }
    const std::filesystem::path fallback = basePath.parent_path() /
        (stem + L"_" + std::to_wstring(GetTickCount64()) + basePath.extension().wstring());
    reservations.emplace_back(fallback, now);
    return fallback;
}

bool WriteCsvSafely(const SessionData& session, std::string& error)
{
    std::error_code fileError;
    std::filesystem::create_directories(session.csvPath.parent_path(), fileError);
    if (fileError) {
        error = "无法创建报告目录：" + fileError.message();
        return false;
    }

    std::filesystem::path temporary = session.csvPath;
    temporary += L".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) {
            error = "无法创建临时报告文件";
            return false;
        }
        static constexpr unsigned char bom[] = {0xEF, 0xBB, 0xBF};
        file.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        const std::string csv = BuildCsv(session);
        file.write(csv.data(), static_cast<std::streamsize>(csv.size()));
        file.flush();
        if (!file) {
            error = "写入报告文件失败";
            file.close();
            std::filesystem::remove(temporary, fileError);
            return false;
        }
    }

    if (!MoveFileExW(temporary.c_str(), session.csvPath.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD code = GetLastError();
        error = "提交报告文件失败，Windows 错误码 " + std::to_string(code);
        std::filesystem::remove(temporary, fileError);
        return false;
    }
    return true;
}

void NormalizeCsvLine(std::string& line)
{
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (line.size() >= 3 &&
        static_cast<unsigned char>(line[0]) == 0xEF &&
        static_cast<unsigned char>(line[1]) == 0xBB &&
        static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
    }
}

bool HistoryFileSizeAllowed(const std::filesystem::path& path,
                            uintmax_t* sizeOut,
                            std::string& error)
{
    std::error_code fileError;
    const uintmax_t size = std::filesystem::file_size(path, fileError);
    if (fileError) {
        error = "无法读取历史报告文件大小";
        return false;
    }
    if (size == 0 || size > kMaxHistoryFileBytes) {
        error = "历史报告文件为空或超过 16 MB 安全上限";
        return false;
    }
    if (sizeOut)
        *sizeOut = size;
    return true;
}

bool ReadBoundedCsvLine(std::ifstream& file, std::string& line,
                        std::string& error)
{
    line.clear();
    char character = 0;
    while (file.get(character)) {
        if (character == '\n')
            return true;
        if (line.size() >= kMaxCsvLineBytes) {
            error = "CSV 单行超过 64 KB 安全上限";
            return false;
        }
        line.push_back(character);
    }
    return !line.empty();
}

std::vector<std::string> ParseCsvRow(const std::string& line)
{
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (size_t index = 0; index < line.size(); ++index) {
        const char character = line[index];
        if (quoted) {
            if (character == '"') {
                if (index + 1 < line.size() && line[index + 1] == '"') {
                    field.push_back('"');
                    ++index;
                } else {
                    quoted = false;
                }
            } else {
                field.push_back(character);
            }
        } else if (character == '"') {
            quoted = true;
        } else if (character == ',') {
            fields.push_back(std::move(field));
            field.clear();
        } else {
            field.push_back(character);
        }
    }
    fields.push_back(std::move(field));
    return fields;
}

bool ParseNumber(const std::string& text, double& value)
{
    if (text.empty() || text == "N/A")
        return false;
    char* end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(parsed))
        return false;
    while (*end == ' ' || *end == '\t')
        ++end;
    if (*end != '\0')
        return false;
    value = parsed;
    return true;
}

bool ParseUnsignedNumber(const std::string& text, unsigned long& value)
{
    if (text.empty() || text == "N/A")
        return false;
    char* end = nullptr;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
    if (end == text.c_str())
        return false;
    while (*end == ' ' || *end == '\t')
        ++end;
    if (*end != '\0')
        return false;
    value = parsed;
    return true;
}

bool ParseLocalTimeText(const std::string& text, SYSTEMTIME& value)
{
    unsigned int year = 0;
    unsigned int month = 0;
    unsigned int day = 0;
    unsigned int hour = 0;
    unsigned int minute = 0;
    unsigned int second = 0;
    if (sscanf_s(text.c_str(), "%u-%u-%u %u:%u:%u",
                 &year, &month, &day, &hour, &minute, &second) != 6 ||
        year < 2000 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour > 23 || minute > 59 || second > 59) {
        return false;
    }
    value = {};
    value.wYear = static_cast<WORD>(year);
    value.wMonth = static_cast<WORD>(month);
    value.wDay = static_cast<WORD>(day);
    value.wHour = static_cast<WORD>(hour);
    value.wMinute = static_cast<WORD>(minute);
    value.wSecond = static_cast<WORD>(second);
    return true;
}

bool ReadHistoryEntry(const std::filesystem::path& path,
                      HistoryEntry& entry, std::string& error)
{
    if (!HistoryFileSizeAllowed(path, nullptr, error))
        return false;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "无法读取历史报告";
        return false;
    }

    entry.path = path;
    entry.gameName = WideToUtf8(path.stem().wstring());
    entry.processName = "N/A";
    entry.startTime = "N/A";
    entry.duration = "N/A";
    entry.averageFps = "N/A";
    bool inStatistics = false;
    std::string line;
    size_t inspectedLines = 0;
    while (inspectedLines++ < 96) {
        std::string lineError;
        if (!ReadBoundedCsvLine(file, line, lineError)) {
            if (!lineError.empty()) {
                error = lineError;
                return false;
            }
            break;
        }
        NormalizeCsvLine(line);
        if (line == "指标统计") {
            inStatistics = true;
            continue;
        }
        if (line == "逐秒样本")
            break;
        const std::vector<std::string> fields = ParseCsvRow(line);
        if (fields.size() < 2)
            continue;
        if (fields[0] == "游戏名称")
            entry.gameName = DecodeCsvExternalText(fields[1]);
        else if (fields[0] == "游戏进程")
            entry.processName = DecodeCsvExternalText(fields[1]);
        else if (fields[0] == "开始时间")
            entry.startTime = fields[1];
        else if (fields[0] == "游戏时长")
            entry.duration = fields[1];
        else if (inStatistics && fields[0] == "FPS")
            entry.averageFps = fields[1];
    }
    entry.gameName = NormalizeGameDisplayName(entry.gameName, entry.processName);
    return true;
}

std::vector<HistoryEntry> ScanHistoryEntries(std::string& error)
{
    struct Candidate {
        std::filesystem::path path;
        std::filesystem::file_time_type modifiedTime = {};
        uintmax_t sizeBytes = 0;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(kMaxHistoryEntries);
    std::error_code fileError;
    const std::filesystem::path directory = ReportDirectory();
    if (!std::filesystem::exists(directory, fileError))
        return {};
    if (fileError) {
        error = "无法访问历史报告目录：" + fileError.message();
        return {};
    }

    size_t inspectedFiles = 0;
    for (std::filesystem::directory_iterator iterator(directory, fileError), end;
         !fileError && iterator != end; iterator.increment(fileError)) {
        const std::filesystem::directory_entry& item = *iterator;
        std::error_code itemError;
        if (!item.is_regular_file(itemError) || itemError)
            continue;
        const std::wstring extension = item.path().extension().wstring();
        if (_wcsicmp(extension.c_str(), L".csv") != 0)
            continue;
        if (++inspectedFiles > kMaxHistoryFilesInspected) {
            error = "历史报告超过 10,000 份，只扫描了安全上限内的文件";
            break;
        }
        Candidate candidate;
        candidate.path = item.path();
        candidate.modifiedTime = item.last_write_time(itemError);
        if (itemError)
            candidate.modifiedTime = {};
        itemError.clear();
        candidate.sizeBytes = item.file_size(itemError);
        if (itemError || candidate.sizeBytes == 0 ||
            candidate.sizeBytes > kMaxHistoryFileBytes) {
            continue;
        }
        if (candidates.size() < kMaxHistoryEntries) {
            candidates.push_back(std::move(candidate));
        } else {
            auto oldest = std::min_element(
                candidates.begin(), candidates.end(),
                [](const Candidate& left, const Candidate& right) {
                    return left.modifiedTime < right.modifiedTime;
                });
            if (oldest != candidates.end() &&
                candidate.modifiedTime > oldest->modifiedTime) {
                *oldest = std::move(candidate);
            }
        }
    }
    if (fileError) {
        error = "扫描历史报告失败：" + fileError.message();
        return {};
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& left, const Candidate& right) {
                  return left.modifiedTime > right.modifiedTime;
              });
    std::vector<HistoryEntry> entries;
    entries.reserve(candidates.size());
    size_t invalidFiles = 0;
    for (const Candidate& candidate : candidates) {
        HistoryEntry entry;
        std::string entryError;
        if (!ReadHistoryEntry(candidate.path, entry, entryError)) {
            ++invalidFiles;
            continue;
        }
        entry.modifiedTime = candidate.modifiedTime;
        entry.sizeBytes = candidate.sizeBytes;
        entries.push_back(std::move(entry));
    }
    if (entries.empty() && invalidFiles > 0)
        error = "历史报告文件无法读取";
    return entries;
}

std::shared_ptr<SessionData> LoadSessionCsv(const std::filesystem::path& path,
                                            std::string& error)
{
    if (!HistoryFileSizeAllowed(path, nullptr, error))
        return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "无法打开所选历史报告";
        return {};
    }

    enum class Section { Summary, Hardware, Statistics, Samples };
    Section section = Section::Summary;
    auto session = std::make_shared<SessionData>();
    session->csvPath = path;
    SetCsvSaveStatus(*session, CsvSaveState::Saved, path);
    std::string line;
    size_t parsedStatisticsRows = 0;
    while (true) {
        std::string lineError;
        if (!ReadBoundedCsvLine(file, line, lineError)) {
            if (!lineError.empty()) {
                error = lineError;
                return {};
            }
            break;
        }
        NormalizeCsvLine(line);
        if (line == "硬件信息") {
            section = Section::Hardware;
            continue;
        }
        if (line == "指标统计") {
            section = Section::Statistics;
            continue;
        }
        if (line == "逐秒样本") {
            section = Section::Samples;
            continue;
        }

        const std::vector<std::string> fields = ParseCsvRow(line);
        if (fields.size() < 2)
            continue;
        if (section == Section::Summary) {
            if (fields[0] == "游戏名称")
                session->gameName = DecodeCsvExternalText(fields[1]);
            else if (fields[0] == "游戏进程")
                session->processName = DecodeCsvExternalText(fields[1]);
            else if (fields[0] == "游戏 PID") {
                unsigned long processId = 0;
                if (ParseUnsignedNumber(fields[1], processId))
                    session->processId = static_cast<DWORD>(processId);
            } else if (fields[0] == "开始时间") {
                ParseLocalTimeText(fields[1], session->startLocal);
            } else if (fields[0] == "结束时间") {
                ParseLocalTimeText(fields[1], session->endLocal);
            } else if (fields[0] == "游戏时长(秒)") {
                ParseNumber(fields[1], session->durationSeconds);
            } else if (fields[0] == "有效采样时长(秒)") {
                ParseNumber(fields[1], session->validSampleDurationSeconds);
            } else if (fields[0] == "功耗数据覆盖率(%)") {
                ParseNumber(fields[1], session->powerCoveragePercent);
            } else if (fields[0] == "总采样次数") {
                unsigned long count = 0;
                if (ParseUnsignedNumber(fields[1], count))
                    session->totalSampleCount = static_cast<size_t>(count);
            } else if (fields[0] == "曲线保留步长") {
                unsigned long stride = 0;
                if (ParseUnsignedNumber(fields[1], stride) && stride > 0)
                    session->retainedSampleStride = static_cast<size_t>(stride);
            } else if (fields[0] == "FPS统计规则版本") {
                unsigned long version = 0;
                if (ParseUnsignedNumber(fields[1], version))
                    session->fpsStatisticsVersion =
                        static_cast<unsigned int>(version);
            } else if (fields[0].find("用电量") != std::string::npos) {
                double energy = 0.0;
                if (ParseNumber(fields[1], energy))
                    session->energyWh = energy * 1000.0;
                session->energyIncludesEstimate =
                    fields[0].find("估算") != std::string::npos;
            } else if (fields[0] == "样本上限保护") {
                session->sampleLimitReached = fields[1] == "已触发";
            }
            continue;
        }
        if (section == Section::Hardware) {
            if (fields[0] == "Windows")
                session->hardware.windowsVersion = DecodeCsvExternalText(fields[1]);
            else if (fields[0] == "CPU")
                session->hardware.cpuName = DecodeCsvExternalText(fields[1]);
            else if (fields[0] == "GPU")
                session->hardware.gpuName = DecodeCsvExternalText(fields[1]);
            else if (fields[0] == "总内存(GB)") {
                double totalMemory = 0.0;
                if (ParseNumber(fields[1], totalMemory) && totalMemory > 0.0)
                    session->hardware.totalMemoryGb = totalMemory;
            } else if (fields[0] == "显示器") {
                session->hardware.displayMode = DecodeCsvExternalText(fields[1]);
            }
            continue;
        }
        if (section == Section::Statistics) {
            if (fields[0] == "完整会话帧时间统计") {
                session->onePercentLowFullSession = fields[1] == "1";
                continue;
            }
            if (fields[0].rfind("FPS 1% Low", 0) == 0) {
                session->hasOnePercentLowFps =
                    ParseNumber(fields[1], session->onePercentLowFps);
                session->onePercentLowFromFrameTimes =
                    fields[0].find("帧时间") != std::string::npos;
                double frameSamples = 0.0;
                if (fields.size() >= 5 && ParseNumber(fields[4], frameSamples) &&
                    frameSamples > 0.0) {
                    session->onePercentLowFrameSamples =
                        static_cast<unsigned long long>(frameSamples);
                }
                continue;
            }
            if (fields.size() >= 5) {
                MetricId metric = MetricId::Count;
                if (MetricIdFromName(fields[0], metric)) {
                    MetricStatistics statistics;
                    unsigned long validSamples = 0;
                    const bool averageValid = ParseNumber(fields[1], statistics.average);
                    const bool minimumValid = ParseNumber(fields[2], statistics.minimum);
                    const bool maximumValid = ParseNumber(fields[3], statistics.maximum);
                    const bool countValid = ParseUnsignedNumber(fields[4], validSamples);
                    if (averageValid && minimumValid && maximumValid && countValid) {
                        statistics.validSamples = static_cast<size_t>(validSamples);
                        session->statistics[static_cast<size_t>(metric)] = statistics;
                    }
                    ++parsedStatisticsRows;
                }
            }
            continue;
        }
        if (section != Section::Samples || fields[0] == "经过时间(秒)" ||
            fields.size() < 15 || session->samples.size() >= kMaxSamples) {
            continue;
        }

        double parsed = 0.0;
        if (!ParseNumber(fields[0], parsed) || parsed < 0.0)
            continue;
        GameSessionSample sample;
        sample.elapsedSeconds = parsed;
        auto readFloat = [&fields](size_t index, float& output) {
            double value = 0.0;
            if (index >= fields.size() || !ParseNumber(fields[index], value))
                return false;
            output = static_cast<float>(value);
            return IsFinite(output);
        };
        sample.fpsValid = readFloat(1, sample.fps) &&
                          ValidReportFps(sample.elapsedSeconds, sample.fps);
        sample.cpuUsageValid = readFloat(2, sample.cpuUsage) &&
                               sample.cpuUsage >= 0.0f && sample.cpuUsage <= 100.0f;
        sample.cpuTemperatureValid = readFloat(3, sample.cpuTemperature) &&
                                     ValidTemperature(sample.cpuTemperature);
        sample.cpuPackagePowerValid = readFloat(4, sample.cpuPackagePower) &&
                                      ValidPower(sample.cpuPackagePower);
        sample.gpuUsageValid = readFloat(5, sample.gpuUsage) &&
                               sample.gpuUsage >= 0.0f && sample.gpuUsage <= 100.0f;
        sample.gpuTemperatureValid = readFloat(6, sample.gpuTemperature) &&
                                     ValidTemperature(sample.gpuTemperature);
        sample.gpuPowerValid = readFloat(7, sample.gpuPower) &&
                               ValidPower(sample.gpuPower);
        sample.ramUsagePercentValid = readFloat(8, sample.ramUsagePercent) &&
                                      sample.ramUsagePercent >= 0.0f &&
                                      sample.ramUsagePercent <= 100.0f;
        sample.ramUsedGbValid = readFloat(9, sample.ramUsedGb) && sample.ramUsedGb >= 0.0f;
        sample.vramUsagePercentValid = readFloat(10, sample.vramUsagePercent) &&
                                       sample.vramUsagePercent >= 0.0f &&
                                       sample.vramUsagePercent <= 100.0f;
        sample.vramUsedGbValid = readFloat(11, sample.vramUsedGb) && sample.vramUsedGb >= 0.0f;
        sample.systemPowerValid = readFloat(12, sample.systemPower) &&
                                  ValidPower(sample.systemPower);
        sample.systemPowerEstimated = sample.systemPowerValid && fields[13] == "1";
        unsigned long confidence = 0;
        if (sample.systemPowerValid && ParseUnsignedNumber(fields[14], confidence))
            sample.powerConfidence = std::clamp(static_cast<int>(confidence), 0, 100);
        session->samples.push_back(sample);
    }

    if (session->samples.empty()) {
        error = "历史报告没有可用的逐秒样本";
        return {};
    }
    if (session->processName.empty())
        session->processName = WideToUtf8(path.stem().wstring());
    session->gameName = NormalizeGameDisplayName(session->gameName,
                                                 session->processName);
    if (session->durationSeconds <= 0.0)
        session->durationSeconds = session->samples.back().elapsedSeconds;
    if (session->totalSampleCount == 0)
        session->totalSampleCount = session->samples.size();
    if (parsedStatisticsRows >= static_cast<size_t>(MetricId::Count)) {
        session->statisticsAuthoritative = true;
        session->validPowerSampleCount =
            session->statistics[static_cast<size_t>(MetricId::SystemPower)].validSamples;
    } else {
        CalculateSessionStatistics(*session);
    }
    if (session->fpsStatisticsVersion >= kFpsStatisticsVersion &&
        session->statisticsAuthoritative) {
        return session;
    }

    const bool preserveFullFrameTimeLow =
        session->onePercentLowFullSession &&
        session->onePercentLowFromFrameTimes &&
        session->hasOnePercentLowFps &&
        std::isfinite(session->onePercentLowFps) &&
        session->onePercentLowFps > 0.0;
    const double fullFrameTimeLow = session->onePercentLowFps;
    const unsigned long long fullFrameTimeSamples =
        session->onePercentLowFrameSamples;
    // Older reports may contain startup Present bursts or a 1% Low snapshot
    // from only the last target segment. Rebuild FPS statistics from the full
    // filtered timeline unless the report explicitly marks a full-session
    // frame-time result.
    RecalculateFpsStatistics(*session);
    if (preserveFullFrameTimeLow) {
        session->onePercentLowFps = fullFrameTimeLow;
        session->hasOnePercentLowFps = true;
        session->onePercentLowFromFrameTimes = true;
        session->onePercentLowFullSession = true;
        session->onePercentLowFrameSamples = fullFrameTimeSamples;
    }
    return session;
}

const MetricStatistics& Stats(const SessionData& session, MetricId metric)
{
    return session.statistics[static_cast<size_t>(metric)];
}

std::string FormatMetricAverage(const MetricStatistics& stats,
                                const char* suffix, int precision = 1)
{
    if (stats.validSamples == 0)
        return "N/A";
    char buffer[64] = {};
    snprintf(buffer, sizeof(buffer), precision == 0 ? "%.0f%s" : "%.1f%s",
             stats.average, suffix);
    return buffer;
}

void DrawSummaryTile(const char* id, const char* label, const std::string& value,
                     const std::string& detail, const ImVec4& color,
                     const MetricStatistics& primaryStats, const char* suffix,
                     const MetricStatistics* secondaryStats = nullptr,
                     const char* secondaryLabel = nullptr,
                     const char* secondarySuffix = "")
{
    const float verticalPadding = 8.0f;
    const int textLines = detail.empty() ? 2 : 3;
    const float tileHeight = (std::max)(
        78.0f,
        verticalPadding * 2.0f +
            ImGui::GetTextLineHeight() * static_cast<float>(textLines) +
            ImGui::GetStyle().ItemSpacing.y * static_cast<float>(textLines - 1) + 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(11.0f, verticalPadding));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, SettingsUi::Surface2());
    ImGui::PushStyleColor(ImGuiCol_Border, SettingsUi::Hairline());
    ImGui::BeginChild(id, ImVec2(0.0f, tileHeight),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 tileStart = ImGui::GetWindowPos();
    const ImVec2 tileSize = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(
        tileStart, ImVec2(tileStart.x + 2.0f, tileStart.y + tileSize.y),
        ImGui::ColorConvertFloat4ToU32(color), 1.0f);
    ImGui::GetWindowDrawList()->AddRectFilled(
        tileStart, ImVec2(tileStart.x + 28.0f, tileStart.y + 2.0f),
        ImGui::ColorConvertFloat4ToU32(color), 1.0f);
    SettingsUi::Muted("%s", label);
    ImGui::TextColored(color, "%s", value.c_str());
    if (!detail.empty())
        SettingsUi::Muted("%s", detail.c_str());
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);

    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(label);
        if (primaryStats.validSamples > 0) {
            ImGui::Text("平均  %.1f%s", primaryStats.average, suffix);
            ImGui::Text("最低  %.1f%s", primaryStats.minimum, suffix);
            ImGui::Text("最高  %.1f%s", primaryStats.maximum, suffix);
            ImGui::Text("有效样本  %zu", primaryStats.validSamples);
        } else {
            ImGui::TextUnformatted("N/A");
        }
        if (secondaryStats && secondaryLabel) {
            ImGui::Separator();
            ImGui::TextUnformatted(secondaryLabel);
            if (secondaryStats->validSamples > 0) {
                ImGui::Text("平均  %.1f%s", secondaryStats->average, secondarySuffix);
                ImGui::Text("最低  %.1f%s", secondaryStats->minimum, secondarySuffix);
                ImGui::Text("最高  %.1f%s", secondaryStats->maximum, secondarySuffix);
                ImGui::Text("有效样本  %zu", secondaryStats->validSamples);
            } else {
                ImGui::TextUnformatted("N/A");
            }
        }
        ImGui::EndTooltip();
    }
}

void DrawDashedHorizontal(ImDrawList* drawList, float x1, float x2, float y,
                          ImU32 color, float dashLength = 6.0f,
                          float gapLength = 5.0f)
{
    for (float x = x1; x < x2; x += dashLength + gapLength)
        drawList->AddLine(ImVec2(x, y), ImVec2((std::min)(x + dashLength, x2), y), color, 1.0f);
}

void DrawSessionPlot(const SessionData& session, MetricId metric)
{
    const MetricStatistics& stats = Stats(session, metric);
    if (stats.validSamples == 0) {
        SettingsUi::MutedWrapped("本局没有可用的%s数据。传感器缺失时不会用 0 代替。",
                                 MetricName(metric));
        return;
    }

    const float height = 280.0f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size((std::max)(200.0f, ImGui::GetContentRegionAvail().x), height);
    ImGui::InvisibleButton("##game_session_plot", size);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 boundsMin = origin;
    const ImVec2 boundsMax(origin.x + size.x, origin.y + size.y);
    drawList->AddRectFilled(boundsMin, boundsMax, IM_COL32(16, 20, 27, 245), 6.0f);
    drawList->AddRect(boundsMin, boundsMax, IM_COL32(48, 58, 73, 230), 6.0f);

    constexpr float leftPadding = 48.0f;
    constexpr float rightPadding = 12.0f;
    constexpr float topPadding = 18.0f;
    constexpr float bottomPadding = 28.0f;
    const float plotLeft = boundsMin.x + leftPadding;
    const float plotRight = boundsMax.x - rightPadding;
    const float plotTop = boundsMin.y + topPadding;
    const float plotBottom = boundsMax.y - bottomPadding;
    const float plotWidth = (std::max)(1.0f, plotRight - plotLeft);
    const float plotHeight = (std::max)(1.0f, plotBottom - plotTop);

    double yMin = stats.minimum;
    double yMax = stats.maximum;
    const double padding = (std::max)(1.0, (yMax - yMin) * 0.10);
    yMin -= padding;
    yMax += padding;
    if (metric == MetricId::CpuUsage || metric == MetricId::GpuUsage ||
        metric == MetricId::RamUsagePercent || metric == MetricId::VramUsagePercent) {
        yMin = (std::max)(0.0, yMin);
        yMax = (std::min)(100.0, (std::max)(yMin + 1.0, yMax));
    }
    const double xMax = (std::max)(1.0, session.durationSeconds);

    const auto mapX = [&](double elapsed) {
        return plotLeft + static_cast<float>(std::clamp(elapsed / xMax, 0.0, 1.0)) * plotWidth;
    };
    const auto mapY = [&](double value) {
        const double normalized = std::clamp((value - yMin) / (yMax - yMin), 0.0, 1.0);
        return plotBottom - static_cast<float>(normalized) * plotHeight;
    };

    for (int line = 0; line <= 4; ++line) {
        const float fraction = static_cast<float>(line) / 4.0f;
        const float y = plotTop + fraction * plotHeight;
        drawList->AddLine(ImVec2(plotLeft, y), ImVec2(plotRight, y),
                          IM_COL32(63, 73, 88, 105), 1.0f);
        const double value = yMax - static_cast<double>(fraction) * (yMax - yMin);
        char label[32] = {};
        snprintf(label, sizeof(label), "%.0f", value);
        drawList->AddText(ImVec2(boundsMin.x + 7.0f, y - 7.0f),
                          IM_COL32(132, 146, 174, 220), label);
    }

    DrawDashedHorizontal(drawList, plotLeft, plotRight, mapY(stats.average),
                         IM_COL32(86, 184, 255, 230));
    DrawDashedHorizontal(drawList, plotLeft, plotRight, mapY(stats.minimum),
                         IM_COL32(255, 174, 79, 180), 3.0f, 6.0f);
    DrawDashedHorizontal(drawList, plotLeft, plotRight, mapY(stats.maximum),
                         IM_COL32(118, 225, 179, 180), 3.0f, 6.0f);

    const size_t maximumDirectPoints = static_cast<size_t>(
        (std::max)(200.0f, plotWidth * 2.0f));
    if (session.samples.size() <= maximumDirectPoints) {
        bool havePrevious = false;
        ImVec2 previousPoint;
        double previousElapsed = 0.0;
        for (const GameSessionSample& sample : session.samples) {
            const auto [value, valid] = MetricValue(sample, metric);
            if (!valid) {
                havePrevious = false;
                continue;
            }
            const ImVec2 point(mapX(sample.elapsedSeconds), mapY(value));
            if (havePrevious && sample.elapsedSeconds - previousElapsed <= 3.0)
                drawList->AddLine(previousPoint, point,
                                  IM_COL32(104, 155, 255, 245), 2.0f);
            previousPoint = point;
            previousElapsed = sample.elapsedSeconds;
            havePrevious = true;
        }
    } else {
        const size_t bucketCount = static_cast<size_t>(
            (std::max)(100.0f, plotWidth));
        const size_t bucketSize = (session.samples.size() + bucketCount - 1) /
                                  bucketCount;
        bool havePrevious = false;
        ImVec2 previousPoint;
        for (size_t begin = 0; begin < session.samples.size();
             begin += bucketSize) {
            const size_t end = (std::min)(session.samples.size(),
                                          begin + bucketSize);
            bool haveValue = false;
            bool haveInvalid = false;
            double minimum = 0.0;
            double maximum = 0.0;
            double elapsedSum = 0.0;
            size_t validCount = 0;
            for (size_t index = begin; index < end; ++index) {
                const auto [value, valid] = MetricValue(session.samples[index], metric);
                if (!valid) {
                    haveInvalid = true;
                    continue;
                }
                if (!haveValue) {
                    minimum = value;
                    maximum = value;
                    haveValue = true;
                } else {
                    minimum = (std::min)(minimum, static_cast<double>(value));
                    maximum = (std::max)(maximum, static_cast<double>(value));
                }
                elapsedSum += session.samples[index].elapsedSeconds;
                ++validCount;
            }
            if (!haveValue || validCount == 0) {
                havePrevious = false;
                continue;
            }

            const double elapsed = elapsedSum / static_cast<double>(validCount);
            const float x = mapX(elapsed);
            const float minimumY = mapY(minimum);
            const float maximumY = mapY(maximum);
            drawList->AddLine(ImVec2(x, minimumY), ImVec2(x, maximumY),
                              IM_COL32(104, 155, 255, 225), 1.5f);
            const ImVec2 midpoint(x, (minimumY + maximumY) * 0.5f);
            if (havePrevious && !haveInvalid)
                drawList->AddLine(previousPoint, midpoint,
                                  IM_COL32(104, 155, 255, 190), 1.0f);
            previousPoint = midpoint;
            havePrevious = !haveInvalid;
        }
    }

    drawList->AddText(ImVec2(plotLeft, plotBottom + 7.0f),
                      IM_COL32(132, 146, 174, 220), "00:00");
    const std::string endTime = FormatDurationShort(session.durationSeconds);
    const ImVec2 endSize = ImGui::CalcTextSize(endTime.c_str());
    drawList->AddText(ImVec2(plotRight - endSize.x, plotBottom + 7.0f),
                      IM_COL32(132, 146, 174, 220), endTime.c_str());

    if (ImGui::IsItemHovered()) {
        const float mouseX = std::clamp(ImGui::GetMousePos().x, plotLeft, plotRight);
        const double targetElapsed = (mouseX - plotLeft) / plotWidth * xMax;
        const auto lower = std::lower_bound(
            session.samples.begin(), session.samples.end(), targetElapsed,
            [](const GameSessionSample& sample, double elapsed) {
                return sample.elapsedSeconds < elapsed;
            });
        const GameSessionSample* nearest = nullptr;
        double nearestDistance = (std::numeric_limits<double>::max)();
        for (auto right = lower; right != session.samples.end(); ++right) {
            const auto [value, valid] = MetricValue(*right, metric);
            (void)value;
            if (valid) {
                nearest = &*right;
                nearestDistance = std::fabs(right->elapsedSeconds - targetElapsed);
                break;
            }
        }
        auto left = lower;
        while (left != session.samples.begin()) {
            --left;
            const auto [value, valid] = MetricValue(*left, metric);
            (void)value;
            if (!valid)
                continue;
            const double distance = std::fabs(left->elapsedSeconds - targetElapsed);
            if (distance < nearestDistance) {
                nearest = &*left;
                nearestDistance = distance;
            }
            break;
        }
        if (nearest) {
            const auto [value, valid] = MetricValue(*nearest, metric);
            if (valid) {
                const float x = mapX(nearest->elapsedSeconds);
                const float y = mapY(value);
                drawList->AddLine(ImVec2(x, plotTop), ImVec2(x, plotBottom),
                                  IM_COL32(170, 190, 224, 155), 1.0f);
                drawList->AddCircleFilled(ImVec2(x, y), 4.0f,
                                          IM_COL32(135, 102, 255, 255));
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(FormatDurationShort(nearest->elapsedSeconds).c_str());
                ImGui::Text("%s  %.2f", MetricName(metric), value);
                ImGui::EndTooltip();
            }
        }
    }

    SettingsUi::Muted("参考线：平均 %.1f · 最低 %.1f · 最高 %.1f · 有效样本 %zu",
                      stats.average, stats.minimum, stats.maximum, stats.validSamples);
}

class StandaloneReportWindow final {
public:
    ~StandaloneReportWindow()
    {
        Close();
    }

    void Show(const std::shared_ptr<const SessionData>& session)
    {
        if (!session || !EnsureWindow())
            return;

        session_ = session;
        const std::string title = session->gameName.empty()
            ? "FPSOverlay - 游戏结束性能报告"
            : "FPSOverlay - 游戏结束性能报告 - " + session->gameName;
        const std::wstring wideTitle = Utf8ToWide(title);
        SetWindowTextW(hwnd_, wideTitle.empty() ? L"FPSOverlay - 游戏报告" : wideTitle.c_str());

        const UINT dpi = WindowDpi(hwnd_);
        RECT work = {};
        HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO monitorInfo = {};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (monitor && GetMonitorInfoW(monitor, &monitorInfo))
            work = monitorInfo.rcWork;
        else {
            work.right = GetSystemMetrics(SM_CXSCREEN);
            work.bottom = GetSystemMetrics(SM_CYSCREEN);
        }
        const int workWidth = work.right - work.left;
        const int workHeight = work.bottom - work.top;
        const int width = (std::min)(Scale(1120, dpi), workWidth);
        const int height = (std::min)(Scale(800, dpi), workHeight);
        const int x = work.left + ((work.right - work.left - width) / 2);
        const int y = work.top + ((work.bottom - work.top - height) / 2);
        SetWindowPos(hwnd_, HWND_TOP, x, y, width, height,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
        const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session_);
        if (csv.state == CsvSaveState::Pending)
            SetTimer(hwnd_, 1, 250, nullptr);
        else
            KillTimer(hwnd_, 1);
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
    }

    void Hide()
    {
        if (hwnd_ && IsWindow(hwnd_))
            ShowWindow(hwnd_, SW_HIDE);
    }

    void Close()
    {
        if (hwnd_ && IsWindow(hwnd_))
            DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        session_.reset();
    }

private:
    static constexpr int kDefaultDpi = 96;

    static const wchar_t* ClassName()
    {
        return L"FPSOverlay.GameSessionReportWindow";
    }

    static int Scale(int value, UINT dpi)
    {
        return MulDiv(value, static_cast<int>(dpi), kDefaultDpi);
    }

    static UINT WindowDpi(HWND hwnd)
    {
        HDC dc = GetDC(hwnd);
        if (!dc)
            return kDefaultDpi;
        const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(hwnd, dc);
        return dpi > 0 ? static_cast<UINT>(dpi) : kDefaultDpi;
    }

    static ATOM EnsureClass()
    {
        static ATOM atom = 0;
        if (atom != 0)
            return atom;

        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        windowClass.hbrBackground = nullptr;
        windowClass.lpszClassName = ClassName();
        atom = RegisterClassExW(&windowClass);
        if (atom == 0 && GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
            atom = 1;
        return atom;
    }

    bool EnsureWindow()
    {
        if (hwnd_ && IsWindow(hwnd_))
            return true;
        if (EnsureClass() == 0)
            return false;

        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                             WS_MINIMIZEBOX | WS_THICKFRAME;
        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW, ClassName(), L"FPSOverlay - 游戏报告", style,
            CW_USEDEFAULT, CW_USEDEFAULT, Scale(1120, kDefaultDpi),
            Scale(800, kDefaultDpi), nullptr, nullptr,
            GetModuleHandleW(nullptr), this);
        if (!hwnd_)
            return false;

        const BOOL darkMode = TRUE;
        constexpr DWORD kImmersiveDarkModeAttribute = 20;
        DwmSetWindowAttribute(hwnd_, kImmersiveDarkModeAttribute,
                              &darkMode, sizeof(darkMode));
        const DWORD roundedCorner = 2;
        constexpr DWORD kCornerPreferenceAttribute = 33;
        DwmSetWindowAttribute(hwnd_, kCornerPreferenceAttribute,
                              &roundedCorner, sizeof(roundedCorner));
        return true;
    }

    static HFONT CreateTextFont(UINT dpi, int pointSize, bool bold)
    {
        const int height = -MulDiv(pointSize, static_cast<int>(dpi), 72);
        return CreateFontW(height, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                           FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           L"Microsoft YaHei UI");
    }

    static void DrawTextUtf8(HDC dc, const std::string& text, RECT rect,
                             UINT dpi, int pointSize, COLORREF color, bool bold,
                             UINT format)
    {
        HFONT font = CreateTextFont(dpi, pointSize, bold);
        if (!font)
            return;
        const HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        std::wstring wide = Utf8ToWide(text);
        if (wide.empty() && !text.empty())
            wide = L"N/A";
        DrawTextW(dc, wide.c_str(), static_cast<int>(wide.size()), &rect, format);
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }

    static void FillColor(HDC dc, const RECT& rect, COLORREF color)
    {
        HBRUSH brush = CreateSolidBrush(color);
        if (!brush)
            return;
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }

    static void DrawCard(HDC dc, const RECT& rect, COLORREF fill,
                         COLORREF border, UINT dpi, int radius = 8)
    {
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, Scale(1, dpi), border);
        if (!brush || !pen) {
            if (brush)
                DeleteObject(brush);
            if (pen)
                DeleteObject(pen);
            return;
        }
        const HGDIOBJ oldBrush = SelectObject(dc, brush);
        const HGDIOBJ oldPen = SelectObject(dc, pen);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom,
                  Scale(radius, dpi), Scale(radius, dpi));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);
    }

    static void DrawLine(HDC dc, int x1, int y1, int x2, int y2,
                         COLORREF color, UINT dpi, int width = 1)
    {
        HPEN pen = CreatePen(PS_SOLID, Scale(width, dpi), color);
        if (!pen)
            return;
        const HGDIOBJ oldPen = SelectObject(dc, pen);
        MoveToEx(dc, x1, y1, nullptr);
        LineTo(dc, x2, y2);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }

    static std::string WithUnit(const std::string& value, const char* unit)
    {
        return value == "N/A" ? value : value + unit;
    }

    static std::string StatText(const MetricStatistics& stats, bool maximum,
                                const char* unit, int precision = 1)
    {
        if (stats.validSamples == 0)
            return "N/A";
        const double value = maximum ? stats.maximum : stats.average;
        return WithUnit(NumberOrNa(true, value, precision), unit);
    }

    static std::string LowFpsText(const SessionData& session)
    {
        return session.hasOnePercentLowFps
            ? WithUnit(NumberOrNa(true, session.onePercentLowFps, 1), " FPS")
            : "N/A";
    }

    static COLORREF TemperatureAccent(const MetricStatistics& stats)
    {
        if (stats.validSamples == 0)
            return RGB(91, 108, 132);
        if (stats.maximum >= 95.0)
            return RGB(238, 104, 101);
        if (stats.maximum >= 85.0)
            return RGB(235, 165, 75);
        return RGB(68, 207, 159);
    }

    static std::string CpuTemperaturePeakDetail(const MetricStatistics& stats)
    {
        std::string detail = "最高 " + StatText(stats, true, " °C");
        if (stats.validSamples == 0)
            return detail;
        if (stats.maximum >= 100.0)
            return detail + " · 接近温限";
        if (stats.maximum >= 95.0)
            return detail + " · 高温";
        return detail;
    }

    static void DrawButton(HDC dc, const RECT& rect, const std::string& label,
                           UINT dpi, bool hovered, bool enabled, bool primary)
    {
        COLORREF fill = primary ? RGB(34, 137, 194) : RGB(31, 40, 55);
        COLORREF border = primary ? RGB(73, 190, 244) : RGB(63, 78, 101);
        if (!enabled) {
            fill = RGB(25, 31, 42);
            border = RGB(45, 54, 69);
        } else if (hovered) {
            fill = primary ? RGB(43, 155, 216) : RGB(40, 51, 69);
        }
        DrawCard(dc, rect, fill, border, dpi, 4);
        DrawTextUtf8(dc, label, rect, dpi, 10,
                      enabled ? RGB(235, 241, 252) : RGB(115, 124, 140),
                      true, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    static void DrawCompactStat(HDC dc, const RECT& rect, const std::string& label,
                                const std::string& value, const std::string& detail,
                                COLORREF accent, UINT dpi)
    {
        DrawCard(dc, rect, RGB(24, 32, 45), RGB(52, 67, 88), dpi, 6);
        RECT accentRect = {rect.left, rect.top, rect.left + Scale(3, dpi), rect.bottom};
        FillColor(dc, accentRect, accent);
        RECT labelRect = {rect.left + Scale(13, dpi), rect.top + Scale(12, dpi),
                          rect.right - Scale(9, dpi), rect.top + Scale(34, dpi)};
        DrawTextUtf8(dc, label, labelRect, dpi, 9, RGB(156, 172, 196), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT valueRect = {rect.left + Scale(13, dpi), rect.top + Scale(36, dpi),
                          rect.right - Scale(9, dpi), rect.top + Scale(76, dpi)};
        DrawTextUtf8(dc, value, valueRect, dpi, 17, RGB(238, 245, 255), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT detailRect = {rect.left + Scale(13, dpi), rect.bottom - Scale(28, dpi),
                           rect.right - Scale(9, dpi), rect.bottom - Scale(8, dpi)};
        DrawTextUtf8(dc, detail, detailRect, dpi, 8, RGB(126, 143, 168), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    static void DrawMetricRow(HDC dc, const RECT& rect, const std::string& label,
                              const std::string& value, COLORREF valueColor, UINT dpi)
    {
        RECT labelRect = {rect.left, rect.top, rect.left + (rect.right - rect.left) * 3 / 5,
                          rect.bottom};
        RECT valueRect = {labelRect.right, rect.top, rect.right, rect.bottom};
        DrawTextUtf8(dc, label, labelRect, dpi, 9, RGB(145, 160, 183), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        DrawTextUtf8(dc, value, valueRect, dpi, 9, valueColor, true,
                     DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    static void DrawInfoRow(HDC dc, const RECT& rect, const std::string& label,
                            const std::string& value, UINT dpi)
    {
        const int labelWidth = Scale(48, dpi);
        RECT labelRect = {rect.left, rect.top, rect.left + labelWidth, rect.bottom};
        RECT valueRect = {labelRect.right, rect.top, rect.right, rect.bottom};
        DrawTextUtf8(dc, label, labelRect, dpi, 8, RGB(126, 143, 168), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextUtf8(dc, value.empty() ? "N/A" : value, valueRect, dpi, 8,
                     RGB(188, 202, 222), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    static void DrawProgressBar(HDC dc, const RECT& rect, double percent,
                                COLORREF accent, UINT dpi)
    {
        DrawCard(dc, rect, RGB(34, 43, 57), RGB(34, 43, 57), dpi, 3);
        RECT fill = rect;
        fill.right = fill.left + static_cast<int>((fill.right - fill.left) *
            std::clamp(percent, 0.0, 100.0) / 100.0);
        if (fill.right > fill.left)
            DrawCard(dc, fill, accent, accent, dpi, 3);
    }

    void DrawFpsSummary(HDC dc, const RECT& rect, UINT dpi) const
    {
        if (!session_)
            return;
        const MetricStatistics& fps = Stats(*session_, MetricId::Fps);
        DrawCard(dc, rect, RGB(20, 31, 44), RGB(54, 83, 106), dpi, 7);
        RECT accent = {rect.left, rect.top, rect.left + Scale(4, dpi), rect.bottom};
        FillColor(dc, accent, RGB(61, 190, 238));

        RECT label = {rect.left + Scale(18, dpi), rect.top + Scale(12, dpi),
                      rect.right - Scale(16, dpi), rect.top + Scale(34, dpi)};
        DrawTextUtf8(dc, "本局平均帧率", label, dpi, 9, RGB(154, 175, 201), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const std::string average = fps.validSamples > 0
            ? NumberOrNa(true, fps.average, 1) : "N/A";
        RECT value = {rect.left + Scale(18, dpi), rect.top + Scale(31, dpi),
                      rect.right - Scale(76, dpi), rect.top + Scale(82, dpi)};
        DrawTextUtf8(dc, average, value, dpi, 31, RGB(241, 248, 255), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (fps.validSamples > 0) {
            RECT unit = {rect.right - Scale(78, dpi), rect.top + Scale(45, dpi),
                         rect.right - Scale(17, dpi), rect.top + Scale(76, dpi)};
            DrawTextUtf8(dc, "FPS", unit, dpi, 10, RGB(75, 199, 244), true,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        const int detailTop = rect.bottom - Scale(39, dpi);
        const int detailWidth = (rect.right - rect.left - Scale(36, dpi)) / 3;
        const std::array<std::pair<std::string, std::string>, 3> details = {{
            {"1% Low", LowFpsText(*session_)},
            {"最低", fps.validSamples > 0
                ? WithUnit(NumberOrNa(true, fps.minimum, 1), " FPS") : "N/A"},
            {"最高", StatText(fps, true, " FPS")},
        }};
        for (size_t index = 0; index < details.size(); ++index) {
            const int left = rect.left + Scale(18, dpi) + static_cast<int>(index) * detailWidth;
            RECT detailLabel = {left, detailTop, left + detailWidth, detailTop + Scale(15, dpi)};
            RECT detailValue = {left, detailTop + Scale(14, dpi), left + detailWidth,
                                rect.bottom - Scale(7, dpi)};
            DrawTextUtf8(dc, details[index].first, detailLabel, dpi, 7,
                         RGB(117, 138, 164), false,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            DrawTextUtf8(dc, details[index].second, detailValue, dpi, 8,
                         RGB(211, 224, 240), true,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }
    }

    static void DrawDashedLine(HDC dc, int left, int right, int y,
                               COLORREF color, UINT dpi)
    {
        const int dash = Scale(6, dpi);
        const int gap = Scale(5, dpi);
        for (int x = left; x < right; x += dash + gap)
            DrawLine(dc, x, y, (std::min)(x + dash, right), y, color, dpi, 1);
    }

    void DrawFpsChart(HDC dc, RECT rect, UINT dpi) const
    {
        if (!session_)
            return;
        DrawCard(dc, rect, RGB(20, 27, 39), RGB(52, 67, 88), dpi, 7);
        RECT title = {rect.left + Scale(16, dpi), rect.top + Scale(10, dpi),
                      rect.right - Scale(14, dpi), rect.top + Scale(34, dpi)};
        DrawTextUtf8(dc, "本局帧率趋势", title, dpi, 11, RGB(225, 234, 249), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const MetricStatistics& stats = Stats(*session_, MetricId::Fps);
        if (stats.validSamples == 0) {
            RECT empty = {rect.left + Scale(16, dpi), rect.top + Scale(50, dpi),
                          rect.right - Scale(16, dpi), rect.bottom - Scale(16, dpi)};
            DrawTextUtf8(dc, "没有有效 FPS 样本", empty, dpi, 11, RGB(140, 153, 177), false,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            return;
        }

        const int left = rect.left + Scale(48, dpi);
        const int right = rect.right - Scale(16, dpi);
        const int top = rect.top + Scale(52, dpi);
        const int bottom = rect.bottom - Scale(28, dpi);
        const int width = (std::max)(1, right - left);
        const int height = (std::max)(1, bottom - top);
        double yMin = stats.minimum;
        double yMax = stats.maximum;
        const double padding = (std::max)(1.0, (yMax - yMin) * 0.10);
        yMin = (std::max)(0.0, yMin - padding);
        yMax += padding;
        if (yMax <= yMin)
            yMax = yMin + 1.0;
        const double xMax = (std::max)(1.0, session_->durationSeconds);
        const auto mapX = [left, width, xMax](double elapsed) {
            return left + static_cast<int>(std::clamp(elapsed / xMax, 0.0, 1.0) * width);
        };
        const auto mapY = [bottom, height, yMin, yMax](double value) {
            return bottom - static_cast<int>(std::clamp((value - yMin) / (yMax - yMin),
                                                        0.0, 1.0) * height);
        };
        for (int line = 0; line <= 4; ++line) {
            const int y = top + (height * line / 4);
            DrawLine(dc, left, y, right, y, RGB(45, 57, 74), dpi, 1);
            const double value = yMax - (yMax - yMin) * line / 4.0;
            char label[32] = {};
            snprintf(label, sizeof(label), "%.0f", value);
            RECT labelRect = {rect.left + Scale(8, dpi), y - Scale(9, dpi),
                              left - Scale(6, dpi), y + Scale(9, dpi)};
            DrawTextUtf8(dc, label, labelRect, dpi, 8, RGB(132, 149, 178), false,
                         DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        DrawDashedLine(dc, left, right, mapY(stats.average), RGB(66, 183, 232), dpi);
        DrawDashedLine(dc, left, right, mapY(stats.minimum), RGB(231, 161, 75), dpi);
        DrawDashedLine(dc, left, right, mapY(stats.maximum), RGB(83, 203, 159), dpi);

        const size_t maxPoints = static_cast<size_t>((std::max)(120, width * 2));
        const size_t stride = (std::max)(static_cast<size_t>(1),
                                         (session_->samples.size() + maxPoints - 1) / maxPoints);
        bool havePrevious = false;
        int previousX = 0;
        int previousY = 0;
        double previousElapsed = 0.0;
        for (size_t index = 0; index < session_->samples.size(); index += stride) {
            const GameSessionSample& sample = session_->samples[index];
            if (!sample.fpsValid) {
                havePrevious = false;
                continue;
            }
            const int x = mapX(sample.elapsedSeconds);
            const int y = mapY(sample.fps);
            if (havePrevious && sample.elapsedSeconds - previousElapsed <= 3.0 * stride)
                DrawLine(dc, previousX, previousY, x, y, RGB(69, 187, 238), dpi, 2);
            previousX = x;
            previousY = y;
            previousElapsed = sample.elapsedSeconds;
            havePrevious = true;
        }
        RECT startRect = {left, bottom + Scale(5, dpi), left + Scale(70, dpi), bottom + Scale(22, dpi)};
        DrawTextUtf8(dc, "00:00", startRect, dpi, 8, RGB(132, 149, 178), false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const std::string endText = FormatDurationShort(session_->durationSeconds);
        RECT endRect = {right - Scale(80, dpi), bottom + Scale(5, dpi), right, bottom + Scale(22, dpi)};
        DrawTextUtf8(dc, endText, endRect, dpi, 8, RGB(132, 149, 178), false,
                     DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT legend = {rect.left + Scale(142, dpi), rect.top + Scale(10, dpi),
                       rect.right - Scale(16, dpi), rect.top + Scale(34, dpi)};
        char legendText[160] = {};
        snprintf(legendText, sizeof(legendText), "平均 %.1f  ·  最低 %.1f  ·  最高 %.1f",
                 stats.average, stats.minimum, stats.maximum);
        DrawTextUtf8(dc, legendText, legend, dpi, 8, RGB(132, 149, 178), false,
                     DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    void DrawReport(HDC dc, RECT client, UINT dpi)
    {
        constexpr COLORREF background = RGB(14, 19, 28);
        constexpr COLORREF panel = RGB(22, 30, 43);
        constexpr COLORREF border = RGB(52, 67, 88);
        constexpr COLORREF text = RGB(234, 241, 252);
        constexpr COLORREF muted = RGB(145, 162, 187);
        const int margin = Scale(24, dpi);
        const int gap = Scale(12, dpi);
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        FillColor(dc, client, background);
        closeButton_ = {};
        folderButton_ = {};
        fileButton_ = {};

        const int headerHeight = Scale(98, dpi);
        RECT header = {0, 0, width, headerHeight};
        FillColor(dc, header, RGB(18, 25, 36));
        RECT headerAccent = {0, header.bottom - Scale(2, dpi), width, header.bottom};
        FillColor(dc, headerAccent, RGB(39, 140, 184));
        RECT eyebrow = {margin, Scale(10, dpi), width - margin, Scale(28, dpi)};
        DrawTextUtf8(dc, "游戏会话性能报告", eyebrow, dpi, 8,
                     RGB(68, 190, 237), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        if (!session_)
            return;

        const int rightColumnWidth = Scale(350, dpi);
        const int leftHeaderRight = width - margin - rightColumnWidth - gap;
        RECT gameName = {margin, Scale(28, dpi), leftHeaderRight, Scale(61, dpi)};
        DrawTextUtf8(dc, session_->gameName.empty() ? session_->processName : session_->gameName,
                     gameName, dpi, 18, text, true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT process = {margin, Scale(63, dpi), leftHeaderRight, Scale(88, dpi)};
        DrawTextUtf8(dc, session_->processName + "  ·  PID " + std::to_string(session_->processId),
                     process, dpi, 9, muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        const int rightLeft = width - margin - rightColumnWidth;
        RECT statusDot = {rightLeft, Scale(15, dpi), rightLeft + Scale(8, dpi), Scale(23, dpi)};
        HBRUSH statusBrush = CreateSolidBrush(RGB(65, 210, 161));
        if (statusBrush) {
            const HGDIOBJ oldBrush = SelectObject(dc, statusBrush);
            const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
            Ellipse(dc, statusDot.left, statusDot.top, statusDot.right, statusDot.bottom);
            SelectObject(dc, oldPen);
            SelectObject(dc, oldBrush);
            DeleteObject(statusBrush);
        }
        RECT statusText = {statusDot.right + Scale(7, dpi), Scale(8, dpi),
                           width - margin, Scale(31, dpi)};
        DrawTextUtf8(dc, "报告已完成", statusText, dpi, 8, RGB(116, 221, 185), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT durationLabel = {rightLeft, Scale(29, dpi), rightLeft + Scale(70, dpi), Scale(55, dpi)};
        DrawTextUtf8(dc, "游玩时长", durationLabel, dpi, 8, muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT duration = {durationLabel.right, Scale(25, dpi), width - margin, Scale(59, dpi)};
        DrawTextUtf8(dc, FormatDuration(session_->durationSeconds), duration, dpi, 15,
                     RGB(75, 199, 244), true,
                     DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT times = {rightLeft, Scale(63, dpi), width - margin, Scale(88, dpi)};
        DrawTextUtf8(dc, FormatLocalTime(session_->startLocal) + "  →  " +
                         FormatLocalTime(session_->endLocal),
                     times, dpi, 9, muted, false,
                     DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        int y = header.bottom + Scale(16, dpi);
        const int summaryHeight = Scale(132, dpi);
        const int fpsWidth = Scale(302, dpi);
        RECT fpsSummary = {margin, y, margin + fpsWidth, y + summaryHeight};
        DrawFpsSummary(dc, fpsSummary, dpi);

        const MetricStatistics& fps = Stats(*session_, MetricId::Fps);
        const MetricStatistics& cpuTemp = Stats(*session_, MetricId::CpuTemperature);
        const MetricStatistics& gpuTemp = Stats(*session_, MetricId::GpuTemperature);
        const MetricStatistics& gpuPower = Stats(*session_, MetricId::GpuPower);
        const MetricStatistics& systemPower = Stats(*session_, MetricId::SystemPower);
        const std::array<std::tuple<std::string, std::string, std::string, COLORREF>, 4> cards = {{
            {"CPU 平均温度", StatText(cpuTemp, false, " °C"),
             CpuTemperaturePeakDetail(cpuTemp), TemperatureAccent(cpuTemp)},
            {"GPU 平均温度", StatText(gpuTemp, false, " °C"),
             "最高 " + StatText(gpuTemp, true, " °C"), TemperatureAccent(gpuTemp)},
            {"GPU 平均功耗", StatText(gpuPower, false, " W"),
             "最高 " + StatText(gpuPower, true, " W"), RGB(236, 169, 77)},
            {"最高整机功耗", StatText(systemPower, true, " W"),
             "覆盖率 " + WithUnit(NumberOrNa(session_->totalSampleCount > 0,
                                              session_->powerCoveragePercent, 1), "%"),
             RGB(236, 169, 77)},
        }};
        const int statLeft = fpsSummary.right + gap;
        const int statWidth = (width - margin - statLeft - gap * 3) / 4;
        for (size_t index = 0; index < cards.size(); ++index) {
            const int left = statLeft + static_cast<int>(index) * (statWidth + gap);
            RECT card = {left, y, left + statWidth, y + summaryHeight};
            DrawCompactStat(dc, card, std::get<0>(cards[index]), std::get<1>(cards[index]),
                            std::get<2>(cards[index]), std::get<3>(cards[index]), dpi);
        }
        y += summaryHeight + Scale(14, dpi);

        const int footerHeight = Scale(64, dpi);
        const int footerTop = height - footerHeight;
        const int bodyBottom = footerTop - Scale(14, dpi);
        const int asideWidth = Scale(304, dpi);
        RECT chart = {margin, y, width - margin - asideWidth - gap, bodyBottom};
        DrawFpsChart(dc, chart, dpi);

        RECT detail = {chart.right + gap, y, width - margin, bodyBottom};
        DrawCard(dc, detail, panel, border, dpi, 7);
        const int innerLeft = detail.left + Scale(16, dpi);
        const int innerRight = detail.right - Scale(16, dpi);
        RECT detailTitle = {innerLeft, detail.top + Scale(11, dpi), innerRight,
                            detail.top + Scale(32, dpi)};
        DrawTextUtf8(dc, "用电与数据质量", detailTitle, dpi, 10, text, true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const std::string energyLabel = session_->energyIncludesEstimate ? "估算用电量" : "实际用电量";
        const std::string energyValue = WithUnit(
            NumberOrNa(session_->validPowerSampleCount > 0, session_->energyWh / 1000.0, 4), " 度");
        RECT energyCaption = {innerLeft, detail.top + Scale(34, dpi), innerRight,
                              detail.top + Scale(52, dpi)};
        DrawTextUtf8(dc, energyLabel, energyCaption, dpi, 8, muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RECT energy = {innerLeft, detail.top + Scale(49, dpi), innerRight,
                       detail.top + Scale(82, dpi)};
        DrawTextUtf8(dc, energyValue, energy, dpi, 17,
                     session_->energyIncludesEstimate ? RGB(255, 191, 94) : RGB(103, 225, 181), true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT coverage = {innerLeft, detail.top + Scale(82, dpi), innerRight,
                         detail.top + Scale(102, dpi)};
        std::string coverageText = "功耗数据覆盖率 " +
            WithUnit(NumberOrNa(session_->totalSampleCount > 0, session_->powerCoveragePercent, 1), "%");
        if (session_->powerCoveragePercent < 80.0)
            coverageText += " · 偏低，仅供参考";
        DrawTextUtf8(dc, coverageText, coverage, dpi, 9,
                     session_->powerCoveragePercent < 80.0 ? RGB(255, 181, 93) : muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT coverageBar = {innerLeft, detail.top + Scale(105, dpi), innerRight,
                            detail.top + Scale(111, dpi)};
        DrawProgressBar(dc, coverageBar, session_->powerCoveragePercent,
                        session_->powerCoveragePercent < 80.0 ? RGB(228, 157, 69) : RGB(64, 194, 152), dpi);

        const int dividerOne = detail.top + Scale(126, dpi);
        DrawLine(dc, innerLeft, dividerOne, innerRight, dividerOne, RGB(48, 61, 80), dpi);
        RECT resourceTitle = {innerLeft, dividerOne + Scale(7, dpi), innerRight,
                              dividerOne + Scale(28, dpi)};
        DrawTextUtf8(dc, "资源概览", resourceTitle, dpi, 9, text, true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const MetricStatistics& cpuUsage = Stats(*session_, MetricId::CpuUsage);
        const MetricStatistics& gpuUsage = Stats(*session_, MetricId::GpuUsage);
        const MetricStatistics& ramUsage = Stats(*session_, MetricId::RamUsagePercent);
        const int rowTop = dividerOne + Scale(31, dpi);
        const int rowHeight = Scale(24, dpi);
        DrawMetricRow(dc, {innerLeft, rowTop, innerRight, rowTop + rowHeight},
                      "CPU 平均占用", StatText(cpuUsage, false, "%"), RGB(92, 214, 169), dpi);
        DrawMetricRow(dc, {innerLeft, rowTop + rowHeight, innerRight, rowTop + rowHeight * 2},
                      "GPU 平均占用", StatText(gpuUsage, false, "%"), RGB(92, 214, 169), dpi);
        DrawMetricRow(dc, {innerLeft, rowTop + rowHeight * 2, innerRight, rowTop + rowHeight * 3},
                      "内存平均占用", StatText(ramUsage, false, "%"), RGB(84, 188, 235), dpi);

        const int dividerTwo = rowTop + rowHeight * 3 + Scale(8, dpi);
        DrawLine(dc, innerLeft, dividerTwo, innerRight, dividerTwo, RGB(48, 61, 80), dpi);
        RECT fileTitle = {innerLeft, dividerTwo + Scale(7, dpi), innerRight,
                          dividerTwo + Scale(27, dpi)};
        DrawTextUtf8(dc, "记录文件", fileTitle, dpi, 9, text, true,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        const bool showHardware = detail.bottom - detail.top >= Scale(390, dpi);
        const int hardwareTop = detail.bottom - Scale(112, dpi);
        RECT path = {innerLeft, dividerTwo + Scale(27, dpi), innerRight,
                     showHardware ? hardwareTop - Scale(8, dpi) : detail.bottom - Scale(10, dpi)};
        const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session_);
        std::string csvText;
        switch (csv.state) {
        case CsvSaveState::Pending:
            csvText = "记录文件：正在后台保存...";
            break;
        case CsvSaveState::Saved:
            csvText = "保存路径：GameSessionReports\\" +
                WideToUtf8(csv.path.filename().wstring());
            break;
        case CsvSaveState::Failed:
            csvText = "记录文件：保存失败";
            if (!csv.error.empty())
                csvText += "（" + csv.error + "）";
            break;
        case CsvSaveState::Disabled:
        default:
            csvText = "记录文件：未保存（自动保存已关闭）";
            break;
        }
        DrawTextUtf8(dc, csvText,
                     path, dpi, 9, muted, false,
                     DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);

        if (showHardware) {
            DrawLine(dc, innerLeft, hardwareTop, innerRight, hardwareTop,
                     RGB(48, 61, 80), dpi);
            RECT hardwareTitle = {innerLeft, hardwareTop + Scale(7, dpi), innerRight,
                                  hardwareTop + Scale(27, dpi)};
            DrawTextUtf8(dc, "本局硬件", hardwareTitle, dpi, 9, text, true,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            const int hardwareRowTop = hardwareTop + Scale(30, dpi);
            const int hardwareRowHeight = Scale(23, dpi);
            DrawInfoRow(dc, {innerLeft, hardwareRowTop, innerRight,
                             hardwareRowTop + hardwareRowHeight},
                        "CPU", session_->hardware.cpuName, dpi);
            DrawInfoRow(dc, {innerLeft, hardwareRowTop + hardwareRowHeight, innerRight,
                             hardwareRowTop + hardwareRowHeight * 2},
                        "GPU", session_->hardware.gpuName, dpi);
            DrawInfoRow(dc, {innerLeft, hardwareRowTop + hardwareRowHeight * 2, innerRight,
                             hardwareRowTop + hardwareRowHeight * 3},
                        "显示器", session_->hardware.displayMode, dpi);
        }

        RECT footer = {0, footerTop, width, height};
        FillColor(dc, footer, RGB(18, 24, 34));
        DrawLine(dc, 0, footerTop, width, footerTop, RGB(45, 58, 76), dpi);
        std::string footerStatus;
        switch (csv.state) {
        case CsvSaveState::Pending:
            footerStatus = "正在后台保存 CSV";
            break;
        case CsvSaveState::Saved:
            footerStatus = "CSV 已保存";
            break;
        case CsvSaveState::Failed:
            footerStatus = "CSV 保存失败";
            break;
        case CsvSaveState::Disabled:
        default:
            footerStatus = "自动保存已关闭";
            break;
        }
        footerStatus += "  ·  " + std::to_string(fps.validSamples) + " 个有效 FPS 样本";
        RECT footerText = {margin, footer.top + Scale(10, dpi),
                           width - margin - Scale(430, dpi), footer.bottom - Scale(9, dpi)};
        DrawTextUtf8(dc, footerStatus, footerText, dpi, 9,
                     csv.state == CsvSaveState::Failed ? RGB(244, 149, 114) : muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        const int buttonTop = footer.top + Scale(10, dpi);
        const int buttonHeight = Scale(42, dpi);
        const int closeWidth = Scale(92, dpi);
        const int folderWidth = Scale(148, dpi);
        const int fileWidth = Scale(132, dpi);
        closeButton_ = {width - margin - closeWidth, buttonTop,
                        width - margin, buttonTop + buttonHeight};
        folderButton_ = {closeButton_.left - gap - folderWidth, buttonTop,
                         closeButton_.left - gap, buttonTop + buttonHeight};
        fileButton_ = {folderButton_.left - gap - fileWidth, buttonTop,
                       folderButton_.left - gap, buttonTop + buttonHeight};
        DrawButton(dc, fileButton_, "打开记录文件", dpi, hoverFile_,
                   csv.state == CsvSaveState::Saved, false);
        DrawButton(dc, folderButton_, "打开记录文件夹", dpi, hoverFolder_, true, false);
        DrawButton(dc, closeButton_, "关闭", dpi, hoverClose_, true, true);
    }

    void OnPaint()
    {
        PAINTSTRUCT paint = {};
        HDC dc = BeginPaint(hwnd_, &paint);
        if (dc) {
            RECT client = {};
            GetClientRect(hwnd_, &client);
            HDC memoryDc = CreateCompatibleDC(dc);
            HBITMAP bitmap = CreateCompatibleBitmap(dc, client.right - client.left,
                                                    client.bottom - client.top);
            if (memoryDc && bitmap) {
                const HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
                DrawReport(memoryDc, client, WindowDpi(hwnd_));
                BitBlt(dc, 0, 0, client.right - client.left, client.bottom - client.top,
                       memoryDc, 0, 0, SRCCOPY);
                SelectObject(memoryDc, oldBitmap);
            } else {
                DrawReport(dc, client, WindowDpi(hwnd_));
            }
            if (bitmap)
                DeleteObject(bitmap);
            if (memoryDc)
                DeleteDC(memoryDc);
            EndPaint(hwnd_, &paint);
        }
    }

    void OpenFolder() const
    {
        const std::filesystem::path folder = ReportDirectory();
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void OpenFile() const
    {
        if (!session_)
            return;
        const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session_);
        if (csv.state != CsvSaveState::Saved || csv.path.empty())
            return;
        std::error_code fileError;
        if (!std::filesystem::is_regular_file(csv.path, fileError) || fileError) {
            MessageBoxW(hwnd_, L"记录文件不存在或尚未写入完成。",
                        L"FPSOverlay", MB_OK | MB_ICONWARNING);
            return;
        }
        const HINSTANCE result = ShellExecuteW(
            hwnd_, L"open", csv.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) {
            MessageBoxW(hwnd_, L"无法打开记录文件。", L"FPSOverlay",
                        MB_OK | MB_ICONWARNING);
        }
    }

    void UpdateHover(POINT point)
    {
        const bool close = PtInRect(&closeButton_, point) != FALSE;
        const bool folder = PtInRect(&folderButton_, point) != FALSE;
        const bool file = session_ &&
                          GetCsvSaveSnapshot(*session_).state == CsvSaveState::Saved &&
                          PtInRect(&fileButton_, point) != FALSE;
        if (close == hoverClose_ && folder == hoverFolder_ && file == hoverFile_)
            return;
        hoverClose_ = close;
        hoverFolder_ = folder;
        hoverFile_ = file;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            const UINT dpi = WindowDpi(hwnd_);
            info->ptMinTrackSize.x = Scale(1000, dpi);
            info->ptMinTrackSize.y = Scale(700, dpi);
            return 0;
        }
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&track);
            UpdateHover({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
            const LPCWSTR cursorId = MAKEINTRESOURCEW(
                (hoverClose_ || hoverFolder_ || hoverFile_) ? 32649 : 32512);
            SetCursor(LoadCursorW(nullptr, cursorId));
            return 0;
        }
        case WM_MOUSELEAVE:
            hoverClose_ = false;
            hoverFolder_ = false;
            hoverFile_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONUP: {
            const POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (PtInRect(&closeButton_, point)) {
                Hide();
            } else if (PtInRect(&folderButton_, point)) {
                OpenFolder();
            } else if (session_ &&
                       GetCsvSaveSnapshot(*session_).state == CsvSaveState::Saved &&
                       PtInRect(&fileButton_, point)) {
                OpenFile();
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE) {
                Hide();
                return 0;
            }
            break;
        case WM_PAINT:
            OnPaint();
            return 0;
        case WM_TIMER:
            if (wParam == 1 && session_) {
                const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session_);
                if (csv.state != CsvSaveState::Pending)
                    KillTimer(hwnd, 1);
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            break;
        case WM_CLOSE:
            Hide();
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            return 0;
        case WM_NCDESTROY: {
            const LRESULT result = DefWindowProcW(hwnd, message, wParam, lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (hwnd_ == hwnd) {
                hwnd_ = nullptr;
                session_.reset();
            }
            return result;
        }
        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message,
                                       WPARAM wParam, LPARAM lParam)
    {
        auto* self = reinterpret_cast<StandaloneReportWindow*>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<StandaloneReportWindow*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->hwnd_ = hwnd;
        }
        if (self)
            return self->HandleMessage(hwnd, message, wParam, lParam);
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    HWND hwnd_ = nullptr;
    std::shared_ptr<const SessionData> session_;
    RECT closeButton_ = {};
    RECT folderButton_ = {};
    RECT fileButton_ = {};
    bool hoverClose_ = false;
    bool hoverFolder_ = false;
    bool hoverFile_ = false;
};

} // namespace

struct GameSessionReportFeature::Impl {
    bool enabled = true;
    bool autoOpen = true;
    bool saveCsv = true;
    bool initialized = false;
    bool shutdown = false;
    std::atomic<bool> openRequested{false};

    DWORD candidatePid = 0;
    ULONGLONG candidateSinceTick = 0;
    SYSTEMTIME candidateStartLocal = {};
    std::string candidateProcessName;
    ULONGLONG lastUpdateTick = 0;
    unsigned long long lastPowerResumeSequence = 0;

    std::unique_ptr<SessionData> activeSession;
    std::shared_ptr<const SessionData> lastCompletedSession;
    StandaloneReportWindow standaloneReportWindow;
    int selectedPlotMetric = 0;

    std::mutex hardwareMutex;
    HardwareInfo hardwareInfo;
    std::thread hardwareThread;
    bool hardwareStarted = false;

    std::mutex writerMutex;
    std::condition_variable writerCondition;
    std::deque<CsvJob> writerQueue;
    std::thread writerThread;
    bool writerStarted = false;
    bool stopWriter = false;
    std::mutex writerStatusMutex;
    std::string lastWriterError;
    std::filesystem::path lastWrittenPath;

    mutable std::mutex historyMutex;
    std::condition_variable historyCondition;
    std::vector<HistoryEntry> historyEntries;
    std::shared_ptr<const SessionData> selectedHistorySession;
    std::filesystem::path selectedHistoryPath;
    std::filesystem::path pendingHistoryLoad;
    std::thread historyThread;
    bool historyStarted = false;
    bool stopHistory = false;
    bool historyRefreshRequested = false;
    bool historyBusy = false;
    uint64_t historyGeneration = 0;
    std::string historyError;

    void StartHardwareQuery()
    {
        if (!initialized || hardwareStarted)
            return;
        hardwareStarted = true;
        try {
            hardwareThread = std::thread([this]() {
                try {
                    HardwareInfo queried = QueryStaticHardwareInfo();
                    std::lock_guard<std::mutex> lock(hardwareMutex);
                    hardwareInfo = std::move(queried);
                } catch (...) {
                    OutputDebugStringA("GameSessionReportFeature: hardware query failed.\n");
                }
            });
        } catch (...) {
            OutputDebugStringA("GameSessionReportFeature: hardware worker could not start.\n");
        }
    }

    HardwareInfo HardwareSnapshot()
    {
        std::lock_guard<std::mutex> lock(hardwareMutex);
        return hardwareInfo;
    }

    void HistoryWorkerLoop()
    {
        for (;;) {
            bool refresh = false;
            bool selectedLoaded = false;
            uint64_t requestGeneration = 0;
            std::filesystem::path requestedLoad;
            std::filesystem::path selectedPathSnapshot;
            {
                std::unique_lock<std::mutex> lock(historyMutex);
                historyCondition.wait(lock, [this]() {
                    return stopHistory || historyRefreshRequested ||
                           !pendingHistoryLoad.empty();
                });
                if (stopHistory)
                    break;
                refresh = historyRefreshRequested;
                historyRefreshRequested = false;
                requestedLoad = std::move(pendingHistoryLoad);
                pendingHistoryLoad.clear();
                selectedPathSnapshot = selectedHistoryPath;
                selectedLoaded = selectedHistorySession != nullptr;
                requestGeneration = historyGeneration;
                historyBusy = true;
            }

            std::vector<HistoryEntry> scannedEntries;
            std::string scanError;
            bool clearSelection = false;
            if (refresh) {
                scannedEntries = ScanHistoryEntries(scanError);
                const bool selectionStillExists =
                    !selectedPathSnapshot.empty() &&
                    std::any_of(scannedEntries.begin(), scannedEntries.end(),
                                [&selectedPathSnapshot](const HistoryEntry& entry) {
                                    return entry.path == selectedPathSnapshot;
                                });
                if (!selectionStillExists) {
                    clearSelection = true;
                    if (requestedLoad.empty() && !scannedEntries.empty())
                        requestedLoad = scannedEntries.front().path;
                } else if (!selectedLoaded && requestedLoad.empty()) {
                    requestedLoad = selectedPathSnapshot;
                }
            }

            std::shared_ptr<SessionData> loadedSession;
            std::string loadError;
            if (!requestedLoad.empty())
                loadedSession = LoadSessionCsv(requestedLoad, loadError);

            {
                std::lock_guard<std::mutex> lock(historyMutex);
                if (refresh)
                    historyEntries = std::move(scannedEntries);
                if (requestGeneration == historyGeneration) {
                    if (clearSelection && !loadedSession) {
                        selectedHistorySession.reset();
                        selectedHistoryPath.clear();
                    }
                    if (loadedSession) {
                        selectedHistorySession = std::move(loadedSession);
                        selectedHistoryPath = requestedLoad;
                    }
                    historyError = !loadError.empty() ? loadError : scanError;
                } else if (!scanError.empty()) {
                    historyError = scanError;
                }
                historyBusy = historyRefreshRequested || !pendingHistoryLoad.empty();
            }
        }
    }

    void StartHistoryWorker()
    {
        if (historyStarted)
            return;
        {
            std::lock_guard<std::mutex> lock(historyMutex);
            stopHistory = false;
            historyRefreshRequested = true;
            historyBusy = true;
            historyError.clear();
        }
        try {
            historyThread = std::thread([this]() {
                try {
                    HistoryWorkerLoop();
                } catch (const std::exception& exception) {
                    std::lock_guard<std::mutex> lock(historyMutex);
                    historyBusy = false;
                    historyError = std::string("历史记录线程异常停止：") + exception.what();
                } catch (...) {
                    std::lock_guard<std::mutex> lock(historyMutex);
                    historyBusy = false;
                    historyError = "历史记录线程异常停止";
                }
            });
            historyStarted = true;
        } catch (const std::exception& exception) {
            std::lock_guard<std::mutex> lock(historyMutex);
            historyBusy = false;
            historyError = std::string("无法启动历史记录线程：") + exception.what();
        } catch (...) {
            std::lock_guard<std::mutex> lock(historyMutex);
            historyBusy = false;
            historyError = "无法启动历史记录线程";
        }
    }

    void QueueHistoryRefresh()
    {
        std::lock_guard<std::mutex> lock(historyMutex);
        if (!historyStarted || stopHistory)
            return;
        historyRefreshRequested = true;
        historyBusy = true;
        historyError.clear();
        historyCondition.notify_one();
    }

    void QueueHistoryLoad(const std::filesystem::path& path)
    {
        if (path.empty())
            return;
        std::lock_guard<std::mutex> lock(historyMutex);
        if (!historyStarted || stopHistory)
            return;
        ++historyGeneration;
        pendingHistoryLoad = path;
        historyBusy = true;
        historyError.clear();
        historyCondition.notify_one();
    }

    void SelectCurrentSession()
    {
        std::lock_guard<std::mutex> lock(historyMutex);
        selectedHistorySession.reset();
        selectedHistoryPath.clear();
        pendingHistoryLoad.clear();
        ++historyGeneration;
        historyError.clear();
    }

    bool HasHistory() const
    {
        std::lock_guard<std::mutex> lock(historyMutex);
        return !historyEntries.empty() || selectedHistorySession != nullptr;
    }

    void ResetCandidate()
    {
        candidatePid = 0;
        candidateSinceTick = 0;
        candidateStartLocal = {};
        candidateProcessName.clear();
    }

    void StartCandidate(const FeatureContext& context, ULONGLONG now)
    {
        candidatePid = context.gameProcessId;
        candidateSinceTick = now;
        candidateStartLocal = HasTimeValue(context.currentTime)
            ? context.currentTime : CurrentLocalTime();
        candidateProcessName = context.gameProcessName;
    }

    void RefreshCandidateIdentity(const FeatureContext& context)
    {
        if (context.gameProcessName[0])
            candidateProcessName = context.gameProcessName;
    }

    void BeginSession(const FeatureContext& context, ULONGLONG now)
    {
        auto session = std::make_unique<SessionData>();
        session->fpsStatisticsVersion = kFpsStatisticsVersion;
        session->processId = candidatePid;
        session->processName = QueryProcessFilename(candidatePid);
        if (session->processName.empty())
            session->processName = candidateProcessName.empty() ? "unknown.exe" : candidateProcessName;
        session->gameName = NormalizeGameDisplayName(FindWindowTitle(candidatePid),
                                                     session->processName);
        session->startLocal = candidateStartLocal;
        session->startTick = candidateSinceTick;
        session->lastTargetTick = now;
        session->lastTargetLocal = HasTimeValue(context.currentTime)
            ? context.currentTime : CurrentLocalTime();
        session->hardware = HardwareSnapshot();
        if (context.cpuName[0])
            session->hardware.cpuName = context.cpuName;
        if (context.gpuName[0])
            session->hardware.gpuName = context.gpuName;
        if (context.ramTotalGb > 0.0f)
            session->hardware.totalMemoryGb = context.ramTotalGb;
        session->samples.reserve((std::min)(kMaxSamples, static_cast<size_t>(3600)));
        activeSession = std::move(session);
        ResetCandidate();
    }

    GameSessionSample MakeSample(const FeatureContext& context, ULONGLONG now) const
    {
        GameSessionSample sample;
        sample.elapsedSeconds = SessionElapsedSeconds(*activeSession, now);
        sample.fpsValid = context.gameProcessId == activeSession->processId &&
                          ValidReportFps(sample.elapsedSeconds, context.fps);
        if (sample.fpsValid)
            sample.fps = context.fps;

        sample.cpuUsageValid = IsFinite(context.cpuUsage);
        if (sample.cpuUsageValid)
            sample.cpuUsage = ClampUsage(context.cpuUsage);

        const bool hardwareFresh = !context.hardwareSensorDataStale;
        sample.cpuTemperatureValid = hardwareFresh && context.hasCpuTemp &&
                                     ValidTemperature(context.cpuTempC);
        if (sample.cpuTemperatureValid)
            sample.cpuTemperature = context.cpuTempC;
        sample.cpuPackagePowerValid = hardwareFresh && context.hasCpuPackagePower &&
                                      ValidPower(context.cpuPackagePowerW);
        if (sample.cpuPackagePowerValid)
            sample.cpuPackagePower = context.cpuPackagePowerW;

        sample.gpuUsageValid = hardwareFresh && context.hasGpuUsage &&
                               IsFinite(context.gpuUsage);
        if (sample.gpuUsageValid)
            sample.gpuUsage = ClampUsage(context.gpuUsage);
        sample.gpuTemperatureValid = hardwareFresh && context.hasGpuTemp &&
                                     ValidTemperature(context.gpuTempC);
        if (sample.gpuTemperatureValid)
            sample.gpuTemperature = context.gpuTempC;
        sample.gpuPowerValid = hardwareFresh && context.hasGpuPower &&
                               ValidPower(context.gpuPowerW);
        if (sample.gpuPowerValid)
            sample.gpuPower = context.gpuPowerW;

        sample.ramUsedGbValid = IsFinite(context.ramUsedGb) && context.ramUsedGb >= 0.0f &&
                                IsFinite(context.ramTotalGb) && context.ramTotalGb > 0.0f;
        if (sample.ramUsedGbValid) {
            sample.ramUsedGb = context.ramUsedGb;
            sample.ramUsagePercent = ClampUsage(context.ramUsedGb / context.ramTotalGb * 100.0f);
            sample.ramUsagePercentValid = true;
        }
        sample.vramUsedGbValid = hardwareFresh && IsFinite(context.vramUsedGb) &&
                                 context.vramUsedGb >= 0.0f &&
                                 IsFinite(context.vramTotalGb) && context.vramTotalGb > 0.0f;
        if (sample.vramUsedGbValid) {
            sample.vramUsedGb = context.vramUsedGb;
            sample.vramUsagePercent = ClampUsage(context.vramUsedGb / context.vramTotalGb * 100.0f);
            sample.vramUsagePercentValid = true;
        }

        const bool estimatedPowerInputsFresh =
            !context.systemPowerEstimated || hardwareFresh;
        sample.systemPowerValid = estimatedPowerInputsFresh &&
                                  context.hasEstimatedSystemPower &&
                                  ValidPower(context.estimatedSystemPowerW);
        if (sample.systemPowerValid) {
            sample.systemPower = context.estimatedSystemPowerW;
            sample.systemPowerEstimated = context.systemPowerEstimated;
            sample.powerConfidence = std::clamp(context.systemPowerEstimateConfidence, 0, 100);
        }
        return sample;
    }

    void Sample(const FeatureContext& context, ULONGLONG now)
    {
        if (!activeSession || now - activeSession->lastSampleTick < kSampleIntervalMs)
            return;
        activeSession->lastSampleTick = now;
        GameSessionSample sample = MakeSample(context, now);
        MergeFrameTimeHistogram(*activeSession, context, sample.elapsedSeconds);
        AccumulateLiveSample(*activeSession, sample);
        if (activeSession->samples.size() >= kMaxSamples) {
            activeSession->sampleLimitReached = true;
            size_t writeIndex = 0;
            for (size_t readIndex = 0;
                 readIndex < activeSession->samples.size(); readIndex += 2) {
                if (writeIndex != readIndex) {
                    activeSession->samples[writeIndex] =
                        std::move(activeSession->samples[readIndex]);
                }
                ++writeIndex;
            }
            activeSession->samples.resize(writeIndex);
            activeSession->retainedSampleStride = (std::min)(
                activeSession->retainedSampleStride * 2,
                static_cast<size_t>(1u << 20));
        }
        const size_t sampleOrdinal = activeSession->totalSampleCount - 1;
        if (sampleOrdinal % activeSession->retainedSampleStride == 0)
            activeSession->samples.push_back(std::move(sample));
    }

    void SampleActiveWhileTargetMissing(const FeatureContext& context,
                                        ULONGLONG now)
    {
        if (!activeSession)
            return;
        FeatureContext sampleContext = context;
        sampleContext.fps = 0.0f;
        sampleContext.frametimeMs = 0.0f;
        Sample(sampleContext, now);
    }

    bool EnsureWriterStartedLocked()
    {
        if (writerStarted)
            return true;
        try {
            writerThread = std::thread([this]() {
                for (;;) {
                    CsvJob job;
                    {
                        std::unique_lock<std::mutex> lock(writerMutex);
                        writerCondition.wait(lock, [this]() {
                            return stopWriter || !writerQueue.empty();
                        });
                        if (writerQueue.empty() && stopWriter)
                            break;
                        job = std::move(writerQueue.front());
                        writerQueue.pop_front();
                    }

                    std::string error;
                    bool success = false;
                    try {
                        success = job.session && WriteCsvSafely(*job.session, error);
                    } catch (const std::exception& exception) {
                        error = std::string("保存报告异常：") + exception.what();
                    } catch (...) {
                        error = "保存报告时发生未知异常";
                    }
                    {
                        std::lock_guard<std::mutex> statusLock(writerStatusMutex);
                        if (success) {
                            lastWrittenPath = job.session->csvPath;
                            lastWriterError.clear();
                        } else {
                            lastWriterError = error.empty() ? "保存报告失败" : error;
                        }
                    }
                    if (job.session) {
                        SetCsvSaveStatus(
                            *job.session,
                            success ? CsvSaveState::Saved : CsvSaveState::Failed,
                            success ? job.session->csvPath : std::filesystem::path{},
                            success ? std::string{} :
                                (error.empty() ? "保存报告失败" : error));
                    }
                    if (success)
                        QueueHistoryRefresh();
                }
            });
            writerStarted = true;
            return true;
        } catch (const std::exception& exception) {
            std::lock_guard<std::mutex> statusLock(writerStatusMutex);
            lastWriterError = std::string("无法启动报告写入线程：") + exception.what();
        } catch (...) {
            std::lock_guard<std::mutex> statusLock(writerStatusMutex);
            lastWriterError = "无法启动报告写入线程";
        }
        return false;
    }

    void QueueCsv(const std::shared_ptr<const SessionData>& session)
    {
        if (!session)
            return;
        std::lock_guard<std::mutex> lock(writerMutex);
        if (!EnsureWriterStartedLocked()) {
            SetCsvSaveStatus(*session, CsvSaveState::Failed, {},
                             "无法启动报告写入线程");
            return;
        }
        if (writerQueue.size() >= 4) {
            const std::string error = "报告写入队列已满，本局 CSV 未保存";
            SetCsvSaveStatus(*session, CsvSaveState::Failed, {}, error);
            std::lock_guard<std::mutex> statusLock(writerStatusMutex);
            lastWriterError = error;
            return;
        }
        writerQueue.push_back(CsvJob{session});
        writerCondition.notify_one();
    }

    void FinalizeActive(ULONGLONG endTick, const SYSTEMTIME& endLocal,
                        bool allowOpenRequest)
    {
        if (!activeSession)
            return;
        SessionData& session = *activeSession;
        session.endTick = (std::max)(endTick, session.startTick);
        session.endLocal = HasTimeValue(endLocal) ? endLocal : CurrentLocalTime();
        session.durationSeconds = SessionElapsedSeconds(session, session.endTick);

        const HardwareInfo latestHardware = HardwareSnapshot();
        if (session.hardware.windowsVersion == "N/A")
            session.hardware.windowsVersion = latestHardware.windowsVersion;
        if (session.hardware.cpuName == "N/A")
            session.hardware.cpuName = latestHardware.cpuName;
        if (session.hardware.gpuName == "N/A")
            session.hardware.gpuName = latestHardware.gpuName;
        if (session.hardware.displayMode == "N/A")
            session.hardware.displayMode = latestHardware.displayMode;
        if (session.hardware.totalMemoryGb <= 0.0)
            session.hardware.totalMemoryGb = latestHardware.totalMemoryGb;

        if (session.totalSampleCount > 0)
            FinalizeLiveStatistics(session);
        else
            CalculateSessionStatistics(session);
        if (saveCsv && !session.samples.empty()) {
            session.csvPath = BuildCsvPath(session);
            SetCsvSaveStatus(session, CsvSaveState::Pending, session.csvPath);
        } else {
            session.csvPath.clear();
            SetCsvSaveStatus(session, CsvSaveState::Disabled);
        }
        auto completed = std::shared_ptr<SessionData>(std::move(activeSession));
        lastCompletedSession = completed;
        SelectCurrentSession();
        if (saveCsv && !completed->samples.empty())
            QueueCsv(completed);
        if (allowOpenRequest && autoOpen &&
            completed->validSampleDurationSeconds >= kAutoOpenDurationSeconds) {
            openRequested.store(true, std::memory_order_release);
        }
    }

    void DiscardActive()
    {
        activeSession.reset();
        ResetCandidate();
        openRequested.store(false, std::memory_order_release);
        standaloneReportWindow.Hide();
    }

    void Update(FeatureContext& context)
    {
        const ULONGLONG now = GetTickCount64();
        const bool targetEligible = !context.gameProcessExcludedFromSession &&
                                    context.gameProcessId != 0 &&
                                    (context.isInGame ||
                                     (IsFinite(context.fps) && context.fps > 0.0f));
        const bool longGap = lastUpdateTick != 0 && now - lastUpdateTick > kLongUpdateGapMs;
        lastUpdateTick = now;

        if (context.powerResumeSequence != lastPowerResumeSequence) {
            lastPowerResumeSequence = context.powerResumeSequence;
            if (activeSession && context.lastSuspendDurationMs > 0) {
                activeSession->pausedMs += context.lastSuspendDurationMs;
                activeSession->lastSampleTick = now;
                activeSession->hasPreviousTimelineSample = false;
                activeSession->hasPreviousPowerSample = false;
            }
        }

        if (!enabled) {
            DiscardActive();
            return;
        }

        if (activeSession && context.gameSessionProcessIdToDiscard != 0 &&
            context.gameSessionProcessIdToDiscard == activeSession->processId) {
            DiscardActive();
            return;
        }

        if (longGap) {
            ResetCandidate();
        }

        if (activeSession) {
            if (targetEligible && context.gameProcessId == activeSession->processId) {
                ResetCandidate();
                activeSession->lastTargetTick = now;
                activeSession->lastTargetLocal = HasTimeValue(context.currentTime)
                    ? context.currentTime : CurrentLocalTime();
                Sample(context, now);
                return;
            }

            if (now - activeSession->lastProcessCheckTick >= 1000) {
                activeSession->lastProcessCheckTick = now;
                if (ProcessDefinitelyExited(activeSession->processId)) {
                    const bool switchingGames =
                        targetEligible &&
                        context.gameProcessId != activeSession->processId;
                    FinalizeActive(now,
                                   HasTimeValue(context.currentTime)
                                       ? context.currentTime : CurrentLocalTime(),
                                   !switchingGames);
                    if (switchingGames) {
                        if (candidatePid != context.gameProcessId)
                            StartCandidate(context, now);
                        else
                            RefreshCandidateIdentity(context);
                    }
                    return;
                }
            }

            if (targetEligible && context.gameProcessId != activeSession->processId) {
                if (candidatePid != context.gameProcessId)
                    StartCandidate(context, now);
                else
                    RefreshCandidateIdentity(context);
                SampleActiveWhileTargetMissing(context, now);
                if (now - candidateSinceTick >= kTargetStableMs) {
                    // A direct game-to-game switch must not replace the in-game
                    // overlay with the previous process report.
                    FinalizeActive(now,
                                   HasTimeValue(context.currentTime)
                                       ? context.currentTime : CurrentLocalTime(),
                                   false);
                    BeginSession(context, now);
                    Sample(context, now);
                }
                return;
            }

            ResetCandidate();
            SampleActiveWhileTargetMissing(context, now);
            return;
        }

        if (!targetEligible) {
            ResetCandidate();
            return;
        }
        if (candidatePid != context.gameProcessId) {
            StartCandidate(context, now);
            return;
        }
        RefreshCandidateIdentity(context);
        if (now - candidateSinceTick >= kTargetStableMs) {
            BeginSession(context, now);
            Sample(context, now);
        }
    }

    void StopThreads()
    {
        if (hardwareThread.joinable())
            hardwareThread.join();
        {
            std::lock_guard<std::mutex> lock(writerMutex);
            stopWriter = true;
            writerCondition.notify_all();
        }
        if (writerThread.joinable())
            writerThread.join();
        {
            std::lock_guard<std::mutex> lock(historyMutex);
            stopHistory = true;
            historyCondition.notify_all();
        }
        if (historyThread.joinable())
            historyThread.join();
        historyStarted = false;
    }

#if defined(FPSOVERLAY_UI_QA)
    bool RunLifecycleSelfTest()
    {
        if (NormalizeGameDisplayName("系统托盘溢出窗口。", "qa-game.exe") !=
                "qa-game.exe" ||
            NormalizeGameDisplayName("QA Game", "qa-game.exe") != "QA Game") {
            return false;
        }

        Impl test;
        test.saveCsv = false;
        test.autoOpen = false;
        FeatureContext context;
        context.gameProcessId = GetCurrentProcessId();
        context.isInGame = true;
        context.fps = 60.0f;
        context.cpuUsage = 25.0f;
        context.ramUsedGb = 8.0f;
        context.ramTotalGb = 32.0f;
        context.currentTime = CurrentLocalTime();
        snprintf(context.gameProcessName, sizeof(context.gameProcessName),
                 "%s", "qa-game.exe");
        snprintf(context.foregroundWindowTitle, sizeof(context.foregroundWindowTitle),
                 "%s", "QA Game");

        FeatureContext excludedContext = context;
        excludedContext.gameProcessExcludedFromSession = true;
        test.Update(excludedContext);
        if (test.candidatePid != 0 || test.activeSession)
            return false;

        test.Update(context);
        if (test.candidateSinceTick < kTargetStableMs)
            return false;
        test.candidateSinceTick -= kTargetStableMs;
        test.Update(context);
        if (!test.activeSession || test.activeSession->samples.empty())
            return false;
        excludedContext.gameSessionProcessIdToDiscard = context.gameProcessId;
        test.Update(excludedContext);
        if (test.activeSession || test.candidatePid != 0)
            return false;

        test.Update(context);
        test.candidateSinceTick -= kTargetStableMs;
        test.Update(context);
        if (!test.activeSession || test.activeSession->samples.empty())
            return false;

        FeatureContext stalePowerContext = context;
        stalePowerContext.hasEstimatedSystemPower = true;
        stalePowerContext.estimatedSystemPowerW = 100.0f;
        stalePowerContext.systemPowerEstimated = true;
        stalePowerContext.hardwareSensorDataStale = true;
        if (test.MakeSample(stalePowerContext, GetTickCount64()).systemPowerValid)
            return false;
        stalePowerContext.systemPowerEstimated = false;
        if (!test.MakeSample(stalePowerContext, GetTickCount64()).systemPowerValid)
            return false;

        FeatureContext missingContext = context;
        missingContext.gameProcessId = 0;
        missingContext.isInGame = false;
        missingContext.fps = 0.0f;
        missingContext.etwGameProcessId = GetCurrentProcessId();
        missingContext.etwGameFps = 55.0f;
        missingContext.hasEtwGameFps = true;
        test.activeSession->lastSampleTick = GetTickCount64() - kSampleIntervalMs;
        const size_t samplesBeforeBackground = test.activeSession->totalSampleCount;
        test.Update(missingContext);
        if (!test.activeSession ||
            test.activeSession->totalSampleCount <= samplesBeforeBackground ||
            test.activeSession->samples.empty() ||
            test.activeSession->samples.back().fpsValid) {
            return false;
        }
        missingContext.etwGameProcessId = GetCurrentProcessId() + 1;
        missingContext.etwGameFps = 144.0f;
        test.activeSession->lastSampleTick = GetTickCount64() - kSampleIntervalMs;
        test.Update(missingContext);
        if (!test.activeSession || test.activeSession->samples.empty() ||
            test.activeSession->samples.back().fpsValid) {
            return false;
        }
        test.Update(context);

        const ULONGLONG pausedBeforeResume = test.activeSession->pausedMs;
        FeatureContext resumedContext = context;
        resumedContext.powerResumeSequence = 1;
        resumedContext.lastSuspendDurationMs = 5000;
        test.Update(resumedContext);
        if (!test.activeSession ||
            test.activeSession->pausedMs != pausedBeforeResume + 5000) {
            return false;
        }
        test.Update(resumedContext);
        if (!test.activeSession ||
            test.activeSession->pausedMs != pausedBeforeResume + 5000) {
            return false;
        }
        test.lastUpdateTick = GetTickCount64() - kLongUpdateGapMs - 1;
        test.Update(resumedContext);
        if (!test.activeSession ||
            test.activeSession->pausedMs != pausedBeforeResume + 5000) {
            return false;
        }

        context.gameProcessId += 1;
        test.Update(context);
        if (!test.activeSession || test.lastCompletedSession ||
            test.candidatePid != context.gameProcessId ||
            test.openRequested.load(std::memory_order_acquire)) {
            return false;
        }
        test.candidateSinceTick -= kTargetStableMs;
        test.Update(context);
        if (!test.activeSession || !test.lastCompletedSession ||
            test.activeSession->processId != context.gameProcessId ||
            test.lastCompletedSession->samples.empty()) {
            return false;
        }
        const std::shared_ptr<const SessionData> previousReport = test.lastCompletedSession;
        test.enabled = false;
        test.Update(context);
        if (test.activeSession || test.lastCompletedSession != previousReport)
            return false;

        Impl autoOpenTest;
        autoOpenTest.saveCsv = false;
        autoOpenTest.activeSession = std::make_unique<SessionData>();
        autoOpenTest.activeSession->processId = GetCurrentProcessId();
        autoOpenTest.activeSession->processName = "qa-game.exe";
        autoOpenTest.activeSession->gameName = "QA Game";
        autoOpenTest.activeSession->startLocal = CurrentLocalTime();
        autoOpenTest.activeSession->startTick = GetTickCount64();
        GameSessionSample first;
        first.elapsedSeconds = 2.0;
        first.fps = 60.0f;
        first.fpsValid = true;
        GameSessionSample last = first;
        last.elapsedSeconds = 32.0;
        for (int second = 2; second <= 32; ++second) {
            GameSessionSample sample = first;
            sample.elapsedSeconds = static_cast<double>(second);
            AccumulateLiveSample(*autoOpenTest.activeSession, sample);
            autoOpenTest.activeSession->samples.push_back(sample);
        }
        autoOpenTest.FinalizeActive(autoOpenTest.activeSession->startTick + 32000,
                                    CurrentLocalTime(), true);
        if (!autoOpenTest.openRequested.load(std::memory_order_acquire) ||
            !autoOpenTest.lastCompletedSession ||
            GetCsvSaveSnapshot(*autoOpenTest.lastCompletedSession).state !=
                CsvSaveState::Disabled ||
            !autoOpenTest.lastCompletedSession->csvPath.empty()) {
            return false;
        }

        Impl gameSwitchTest;
        gameSwitchTest.saveCsv = false;
        gameSwitchTest.autoOpen = true;
        gameSwitchTest.activeSession = std::make_unique<SessionData>();
        const ULONGLONG switchNow = GetTickCount64();
        gameSwitchTest.activeSession->processId = GetCurrentProcessId();
        gameSwitchTest.activeSession->processName = "qa-old-game.exe";
        gameSwitchTest.activeSession->gameName = "QA Old Game";
        gameSwitchTest.activeSession->startLocal = CurrentLocalTime();
        gameSwitchTest.activeSession->startTick = switchNow - 32000;
        gameSwitchTest.activeSession->lastTargetTick = switchNow;
        gameSwitchTest.activeSession->lastTargetLocal = CurrentLocalTime();
        gameSwitchTest.activeSession->samples.push_back(first);
        gameSwitchTest.activeSession->samples.push_back(last);
        FeatureContext nextGame = context;
        nextGame.gameProcessId += 1;
        gameSwitchTest.Update(nextGame);
        if (!gameSwitchTest.activeSession || gameSwitchTest.lastCompletedSession ||
            gameSwitchTest.candidatePid != nextGame.gameProcessId ||
            gameSwitchTest.openRequested.load(std::memory_order_acquire)) {
            return false;
        }
        gameSwitchTest.candidateSinceTick -= kTargetStableMs;
        gameSwitchTest.Update(nextGame);
        return gameSwitchTest.activeSession &&
               gameSwitchTest.activeSession->processId == nextGame.gameProcessId &&
               gameSwitchTest.lastCompletedSession &&
               gameSwitchTest.candidatePid == 0 &&
               !gameSwitchTest.openRequested.load(std::memory_order_acquire);
    }

    bool RunPersistenceSelfTest()
    {
        Impl test;
        auto session = std::make_shared<SessionData>();
        session->processId = GetCurrentProcessId();
        session->processName = "@测试游戏.exe";
        session->gameName = "=1+1 中文路径 QA";
        session->startLocal = CurrentLocalTime();
        session->endLocal = session->startLocal;
        session->durationSeconds = 32.0;
        session->fpsStatisticsVersion = 0;
        GameSessionSample startupSample;
        startupSample.elapsedSeconds = 2.0;
        startupSample.fps = 1598.4f;
        startupSample.fpsValid = true;
        session->samples.push_back(startupSample);
        GameSessionSample gameplaySample;
        gameplaySample.elapsedSeconds = 31.0;
        gameplaySample.fps = 60.0f;
        gameplaySample.fpsValid = true;
        session->samples.push_back(gameplaySample);
        GameSessionSample invalidLowSample;
        invalidLowSample.elapsedSeconds = 32.0;
        invalidLowSample.fps = 2.2f;
        invalidLowSample.fpsValid = true;
        session->samples.push_back(invalidLowSample);
        CalculateSessionStatistics(*session);
        session->onePercentLowFps = 11.1;
        session->hasOnePercentLowFps = true;
        session->onePercentLowFromFrameTimes = true;
        session->onePercentLowFrameSamples = 3432;
        const std::string csvText = BuildCsv(*session);
        const bool energyUnitValid =
            csvText.find("实际用电量(度),") != std::string::npos &&
            csvText.find("用电量(kWh)") == std::string::npos;
        const bool formulaEscapingValid =
            csvText.find("游戏名称,'=1+1 中文路径 QA") != std::string::npos &&
            csvText.find("游戏进程,'@测试游戏.exe") != std::string::npos;
        const std::filesystem::path firstCollisionPath = BuildCsvPath(*session);
        const std::filesystem::path secondCollisionPath = BuildCsvPath(*session);
        const bool collisionProtectionValid =
            firstCollisionPath != secondCollisionPath;
        session->csvPath = ReportDirectory() /
            (L"QA_中文路径_" + std::to_wstring(GetCurrentProcessId()) + L".csv");
        SetCsvSaveStatus(*session, CsvSaveState::Pending, session->csvPath);
        test.QueueCsv(session);
        test.StopThreads();
        const CsvSaveSnapshot savedStatus = GetCsvSaveSnapshot(*session);

        unsigned char bom[3] = {};
        std::ifstream file(session->csvPath, std::ios::binary);
        file.read(reinterpret_cast<char*>(bom), sizeof(bom));
        const bool validBom = file.gcount() == static_cast<std::streamsize>(sizeof(bom)) &&
                              bom[0] == 0xEF && bom[1] == 0xBB && bom[2] == 0xBF;
        file.close();
        std::string loadError;
        const std::shared_ptr<SessionData> loaded =
            LoadSessionCsv(session->csvPath, loadError);
        const MetricStatistics* loadedFps = loaded
            ? &loaded->statistics[static_cast<size_t>(MetricId::Fps)] : nullptr;
        HistoryEntry historyEntry;
        std::string entryReadError;
        const bool historyEntryValid =
            ReadHistoryEntry(session->csvPath, historyEntry, entryReadError);
        std::error_code removeError;
        std::filesystem::remove(session->csvPath, removeError);
        return validBom && savedStatus.state == CsvSaveState::Saved &&
               savedStatus.path == session->csvPath &&
               energyUnitValid && formulaEscapingValid &&
               collisionProtectionValid && test.lastWriterError.empty() && loaded &&
               loaded->gameName == session->gameName &&
               loaded->processName == session->processName &&
               loaded->samples.size() == session->samples.size() &&
               loadedFps && loadedFps->validSamples == 1 &&
               std::fabs(loadedFps->average - 60.0) < 0.0001 &&
               loaded->hasOnePercentLowFps &&
               std::fabs(loaded->onePercentLowFps - 60.0) < 0.0001 &&
               !loaded->onePercentLowFromFrameTimes &&
               loaded->onePercentLowFrameSamples == 1 &&
               historyEntryValid && historyEntry.gameName == session->gameName &&
               historyEntry.processName == session->processName &&
               loadError.empty() && entryReadError.empty() && !removeError;
    }
#endif
};

GameSessionReportFeature::GameSessionReportFeature()
    : impl_(std::make_unique<Impl>())
{
}

GameSessionReportFeature::~GameSessionReportFeature()
{
    Shutdown();
}

const char* GameSessionReportFeature::name() const
{
    return "游戏会话报告";
}

const char* GameSessionReportFeature::configKey() const
{
    return "feature.game_session_report";
}

bool GameSessionReportFeature::enabled() const
{
    return impl_->enabled;
}

void GameSessionReportFeature::setEnabled(bool value)
{
    if (impl_->enabled == value)
        return;
    impl_->enabled = value;
    if (!value)
        impl_->DiscardActive();
    else
        impl_->StartHardwareQuery();
}

void GameSessionReportFeature::SetAutoOpen(bool value)
{
    impl_->autoOpen = value;
}

bool GameSessionReportFeature::AutoOpen() const
{
    return impl_->autoOpen;
}

void GameSessionReportFeature::SetSaveCsv(bool value)
{
    impl_->saveCsv = value;
}

bool GameSessionReportFeature::SaveCsv() const
{
    return impl_->saveCsv;
}

void GameSessionReportFeature::Init()
{
#if defined(FPSOVERLAY_UI_QA)
    if (!RunStatisticsSelfTest())
        ExitProcess(201);
    if (!impl_->RunLifecycleSelfTest())
        ExitProcess(202);
    if (!impl_->RunPersistenceSelfTest())
        ExitProcess(203);
#endif
    impl_->initialized = true;
    impl_->StartHistoryWorker();
    if (impl_->enabled)
        impl_->StartHardwareQuery();
}

void GameSessionReportFeature::Update(FeatureContext& context)
{
    impl_->Update(context);
}

bool GameSessionReportFeature::DrawSettings(FeatureContext&)
{
    bool changed = false;
    bool featureEnabled = impl_->enabled;
    if (ImGui::Checkbox("启用游戏性能报告", &featureEnabled)) {
        setEnabled(featureEnabled);
        changed = true;
    }
    ImGui::BeginDisabled(!impl_->enabled);
    if (ImGui::Checkbox("游戏结束后自动打开报告", &impl_->autoOpen))
        changed = true;
    if (ImGui::Checkbox("自动保存 CSV", &impl_->saveCsv))
        changed = true;
    ImGui::EndDisabled();

    if (impl_->activeSession) {
        SettingsUi::Status("当前状态：", "正在记录游戏会话", true);
        SettingsUi::Muted("目标：%s · 已采样 %zu 秒",
                          impl_->activeSession->processName.c_str(),
                          impl_->activeSession->samples.size());
    } else if (impl_->lastCompletedSession) {
        SettingsUi::Status("最近报告：",
                           impl_->lastCompletedSession->processName.c_str(), true);
    } else if (impl_->HasHistory()) {
        SettingsUi::Status("历史报告：", "已找到本地记录", true);
    } else {
        SettingsUi::Status("最近报告：", "暂无记录", false);
    }
    if (ImGui::Button("查看最近一次游戏报告", ImVec2(-1.0f, 0.0f)))
        impl_->openRequested.store(true, std::memory_order_release);
    SettingsUi::MutedWrapped("每秒从现有监控缓存采样一次；不会主动查询传感器，也不会改变 Overlay 布局。关闭功能会丢弃尚未结束的会话。");
    return changed;
}

bool GameSessionReportFeature::DrawReportPage(FeatureContext&)
{
    bool changed = false;
    if (SettingsUi::BeginCard("##game_report_options", "报告设置",
                               "本地记录策略")) {
        bool featureEnabled = impl_->enabled;
        const float optionTextWidth = (std::max)(
            ImGui::CalcTextSize("结束后自动打开").x,
            (std::max)(ImGui::CalcTextSize("启用会话报告").x,
                       ImGui::CalcTextSize("自动保存 CSV").x));
        const float optionMinimumWidth = optionTextWidth + ImGui::GetFrameHeight() +
                                         ImGui::GetStyle().CellPadding.x * 2.0f;
        const int optionColumns =
            ImGui::GetContentRegionAvail().x >= optionMinimumWidth * 3.0f ? 3 : 1;
        if (ImGui::BeginTable("##game_report_options_grid", optionColumns,
                              ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            if (ImGui::Checkbox("启用会话报告##report_page", &featureEnabled)) {
                setEnabled(featureEnabled);
                changed = true;
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!impl_->enabled);
            if (ImGui::Checkbox("结束后自动打开##report_page", &impl_->autoOpen))
                changed = true;
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!impl_->enabled);
            if (ImGui::Checkbox("自动保存 CSV##report_page", &impl_->saveCsv))
                changed = true;
            ImGui::EndDisabled();
            ImGui::EndTable();
        }
        if (impl_->activeSession)
            SettingsUi::Status("记录状态：", "游戏会话进行中", true);
        else
            SettingsUi::Status("记录状态：", "等待稳定游戏目标", false);
    }
    SettingsUi::EndCard();

    std::vector<HistoryEntry> historyEntries;
    std::shared_ptr<const SessionData> historyReport;
    std::filesystem::path selectedHistoryPath;
    std::string historyError;
    bool historyBusy = false;
    {
        std::lock_guard<std::mutex> lock(impl_->historyMutex);
        historyEntries = impl_->historyEntries;
        historyReport = impl_->selectedHistorySession;
        selectedHistoryPath = impl_->selectedHistoryPath;
        historyError = impl_->historyError;
        historyBusy = impl_->historyBusy;
    }

    char historySubtitle[64] = {};
    snprintf(historySubtitle, sizeof(historySubtitle), "最近 100 份本地 CSV · 已找到 %zu 份",
             historyEntries.size());
    if (SettingsUi::BeginCard("##game_report_history", "历史记录",
                               historySubtitle)) {
        const bool canSelectLatest =
            impl_->lastCompletedSession && !selectedHistoryPath.empty();
        const float toolbarWidth = ImGui::GetContentRegionAvail().x;
        const float toolbarSpacing = ImGui::GetStyle().ItemSpacing.x;
        const auto buttonWidth = [](const char* label) {
            return ImGui::CalcTextSize(label, nullptr, true).x +
                   ImGui::GetStyle().FramePadding.x * 2.0f;
        };
        const float refreshWidth = buttonWidth("刷新记录");
        const float folderWidth = buttonWidth("打开记录文件夹##history");
        const float latestWidth = buttonWidth("查看本次最近报告");
        const bool firstTwoFit =
            refreshWidth + toolbarSpacing + folderWidth <= toolbarWidth;
        const bool allActionsFit = canSelectLatest && firstTwoFit &&
            refreshWidth + folderWidth + latestWidth + toolbarSpacing * 2.0f <= toolbarWidth;
        ImGui::BeginDisabled(historyBusy);
        if (ImGui::Button("刷新记录"))
            impl_->QueueHistoryRefresh();
        ImGui::EndDisabled();
        if (firstTwoFit)
            ImGui::SameLine();
        if (ImGui::Button("打开记录文件夹##history")) {
            const std::filesystem::path folder = ReportDirectory();
            std::error_code directoryError;
            std::filesystem::create_directories(folder, directoryError);
            ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr,
                          SW_SHOWNORMAL);
        }
        if (canSelectLatest) {
            if (allActionsFit)
                ImGui::SameLine();
            if (ImGui::Button("查看本次最近报告"))
                impl_->SelectCurrentSession();
        }

        if (historyBusy)
            SettingsUi::Muted("正在读取历史记录…");
        if (!historyError.empty())
            ImGui::TextColored(SettingsUi::Warning(), "%s", historyError.c_str());

        const ImGuiStyle& historyStyle = ImGui::GetStyle();
        const float historyRowHeight =
            ImGui::GetTextLineHeightWithSpacing() * 2.0f +
            historyStyle.CellPadding.y * 2.0f;
        const float historyHeaderHeight =
            ImGui::GetTextLineHeightWithSpacing() + historyStyle.CellPadding.y * 2.0f;
        constexpr float visibleHistoryRows = 4.0f;
        const float historyTableHeight =
            historyHeaderHeight + historyRowHeight * visibleHistoryRows + 2.0f;
        const float actionColumnWidth =
            (std::max)(ImGui::CalcTextSize("操作").x,
                       ImGui::CalcTextSize("查看").x +
                           historyStyle.FramePadding.x * 2.0f) +
            historyStyle.CellPadding.x * 2.0f;
        const float fpsColumnWidth =
            (std::max)(ImGui::CalcTextSize("平均 FPS").x,
                       ImGui::CalcTextSize("9999.9").x) +
            historyStyle.CellPadding.x * 2.0f;
        const float durationColumnWidth =
            (std::max)(ImGui::CalcTextSize("时长").x,
                       ImGui::CalcTextSize("99 小时 59 分钟 59 秒").x) +
            historyStyle.CellPadding.x * 2.0f;
        const float startColumnWidth =
            ImGui::CalcTextSize("2026-07-16 17:28:15").x +
            historyStyle.CellPadding.x * 2.0f;
        if (historyEntries.empty()) {
            SettingsUi::MutedWrapped("暂无已保存的游戏报告。新会话结束并成功保存 CSV 后会自动出现在这里。");
        } else if (ImGui::BeginTable(
                       "##game_report_history_table", 5,
                       ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                           ImGuiTableFlags_SizingStretchProp |
                           ImGuiTableFlags_ScrollY,
                       ImVec2(0.0f, historyTableHeight))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("游戏", ImGuiTableColumnFlags_WidthStretch, 2.2f);
            ImGui::TableSetupColumn("开始时间", ImGuiTableColumnFlags_WidthFixed,
                                    startColumnWidth);
            ImGui::TableSetupColumn("时长", ImGuiTableColumnFlags_WidthFixed,
                                    durationColumnWidth);
            ImGui::TableSetupColumn("平均 FPS", ImGuiTableColumnFlags_WidthFixed,
                                    fpsColumnWidth);
            ImGui::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed,
                                    actionColumnWidth);
            ImGui::TableHeadersRow();
            for (const HistoryEntry& entry : historyEntries) {
                const std::string pathId = WideToUtf8(entry.path.wstring());
                const bool selected = entry.path == selectedHistoryPath &&
                                      historyReport != nullptr;
                ImGui::PushID(pathId.c_str());
                ImGui::TableNextRow(ImGuiTableRowFlags_None, historyRowHeight);
                if (selected) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                           IM_COL32(23, 30, 40, 245));
                }
                ImGui::TableNextColumn();
                if (selected) {
                    const ImVec2 marker = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddRectFilled(
                        ImVec2(marker.x - 8.0f, marker.y - 4.0f),
                        ImVec2(marker.x - 5.0f,
                               marker.y + ImGui::GetTextLineHeight() * 2.0f + 7.0f),
                        ImGui::ColorConvertFloat4ToU32(SettingsUi::Accent()), 1.0f);
                    ImGui::TextColored(SettingsUi::TextColor(), "%s", entry.gameName.c_str());
                } else {
                    ImGui::TextUnformatted(entry.gameName.c_str());
                }
                SettingsUi::Muted("%s", entry.processName.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.startTime.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.duration.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.averageFps.c_str());
                ImGui::TableNextColumn();
                if (selected) {
                    ImGui::TextColored(SettingsUi::Accent(), "当前");
                } else {
                    ImGui::BeginDisabled(historyBusy);
                    if (ImGui::Button("查看"))
                        impl_->QueueHistoryLoad(entry.path);
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    SettingsUi::EndCard();

    const std::shared_ptr<const SessionData> report =
        historyReport ? historyReport : impl_->lastCompletedSession;
    if (!report) {
        if (SettingsUi::BeginCard("##game_report_empty", "暂无游戏报告")) {
            SettingsUi::MutedWrapped(historyBusy
                ? "正在后台读取最新的历史报告。"
                : "识别到稳定游戏目标 2 秒后开始记录。游戏结束或目标连续丢失 5 秒后生成报告；不足 30 秒的会话不会自动弹出。");
        }
        SettingsUi::EndCard();
        return changed;
    }

    if (SettingsUi::BeginCard("##game_report_summary", report->gameName.c_str(),
                               report->processName.c_str())) {
        const char* powerSourceLabel = report->energyIncludesEstimate
            ? "软件融合估算" : "真实整机传感器";
        const std::string startText = FormatLocalTime(report->startLocal);
        const std::string endText = FormatLocalTime(report->endLocal);
        const std::string durationText = FormatDuration(report->durationSeconds);
        const float shortLabelWidth = ImGui::CalcTextSize("覆盖率").x + 8.0f;
        const float longLabelWidth = ImGui::CalcTextSize("数据来源").x + 8.0f;
        const float summaryValueWidth = (std::max)(
            ImGui::CalcTextSize(startText.c_str()).x,
            (std::max)(ImGui::CalcTextSize(endText.c_str()).x,
                       ImGui::CalcTextSize(powerSourceLabel).x));
        const float wideSummaryMinimum = shortLabelWidth + longLabelWidth +
            summaryValueWidth * 2.0f + ImGui::GetStyle().CellPadding.x * 8.0f + 24.0f;
        const bool wideSummary =
            ImGui::GetContentRegionAvail().x >= wideSummaryMinimum;
        const int summaryColumns = wideSummary ? 4 : 2;
        if (ImGui::BeginTable("##game_report_session_summary", summaryColumns,
                              ImGuiTableFlags_SizingStretchProp)) {
            if (wideSummary) {
                ImGui::TableSetupColumn("##summary_label_1", ImGuiTableColumnFlags_WidthFixed,
                                        shortLabelWidth);
                ImGui::TableSetupColumn("##summary_value_1", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("##summary_label_2", ImGuiTableColumnFlags_WidthFixed,
                                        longLabelWidth);
                ImGui::TableSetupColumn("##summary_value_2", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            } else {
                ImGui::TableSetupColumn("##summary_label", ImGuiTableColumnFlags_WidthFixed,
                                        longLabelWidth);
                ImGui::TableSetupColumn("##summary_value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            }
            const auto label = [](const char* text) {
                ImGui::TableNextColumn();
                SettingsUi::Muted("%s", text);
            };
            label("开始");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(startText.c_str());
            label("结束");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(endText.c_str());
            label("时长");
            ImGui::TableNextColumn();
            ImGui::TextColored(SettingsUi::Accent(), "%s", durationText.c_str());
            label("用电量");
            ImGui::TableNextColumn();
            if (Stats(*report, MetricId::SystemPower).validSamples > 0) {
                ImGui::TextColored(
                    report->energyIncludesEstimate ? SettingsUi::Warning() : SettingsUi::Success(),
                    "%.6f 度", report->energyWh / 1000.0);
            } else {
                ImGui::TextUnformatted("N/A");
            }
            label("覆盖率");
            ImGui::TableNextColumn();
            ImGui::TextColored(report->powerCoveragePercent >= 80.0
                                   ? SettingsUi::Success() : SettingsUi::Warning(),
                               "%.1f%%", report->powerCoveragePercent);
            label("数据来源");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                Stats(*report, MetricId::SystemPower).validSamples > 0
                    ? powerSourceLabel : "N/A");
            ImGui::EndTable();
        }
        if (report->powerCoveragePercent < 80.0) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(SettingsUi::Warning(),
                               "功耗数据覆盖率偏低，用电量只代表有有效功耗样本的时间段。");
            ImGui::PopTextWrapPos();
        }
        if (report->sampleLimitReached) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(SettingsUi::Warning(),
                               "长时会话曲线已自动降采样；统计、功耗覆盖率和耗电量仍基于完整逐秒样本。");
            ImGui::PopTextWrapPos();
        }
        const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*report);
        const std::string csvPath = WideToUtf8(csv.path.wstring());
        const std::string csvFileName = WideToUtf8(csv.path.filename().wstring());
        ImGui::Separator();
        const float openFolderWidth = ImGui::CalcTextSize("打开文件夹").x +
                                      ImGui::GetStyle().FramePadding.x * 2.0f + 4.0f;
        std::string displayedFileName;
        switch (csv.state) {
        case CsvSaveState::Pending:
            displayedFileName = "正在后台保存...";
            break;
        case CsvSaveState::Saved:
            displayedFileName = csvFileName.empty() ? "已保存" : csvFileName;
            break;
        case CsvSaveState::Failed:
            displayedFileName = "保存失败";
            break;
        case CsvSaveState::Disabled:
        default:
            displayedFileName = "未保存（自动保存已关闭）";
            break;
        }
        const float fileInlineMinimum = ImGui::CalcTextSize("记录文件").x +
            ImGui::CalcTextSize(displayedFileName.c_str()).x + openFolderWidth +
            ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().CellPadding.x * 4.0f;
        if (ImGui::GetContentRegionAvail().x >= fileInlineMinimum &&
            ImGui::BeginTable("##game_report_file_row", 2,
                              ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("##report_file", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("##report_file_action", ImGuiTableColumnFlags_WidthFixed,
                                    openFolderWidth);
            ImGui::TableNextColumn();
            SettingsUi::Muted("记录文件");
            ImGui::SameLine();
            ImGui::TextUnformatted(displayedFileName.c_str());
            if (!csvPath.empty() && ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::TextWrapped("%s", csvPath.c_str());
                ImGui::EndTooltip();
            }
            ImGui::TableNextColumn();
            if (ImGui::Button("打开文件夹")) {
                const std::filesystem::path folder = csv.path.empty()
                    ? ReportDirectory() : csv.path.parent_path();
                ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::EndTable();
        } else {
            SettingsUi::Muted("记录文件");
            ImGui::TextWrapped("%s", displayedFileName.c_str());
            if (!csvPath.empty() && ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::TextWrapped("%s", csvPath.c_str());
                ImGui::EndTooltip();
            }
            if (ImGui::Button("打开文件夹")) {
                const std::filesystem::path folder = csv.path.empty()
                    ? ReportDirectory() : csv.path.parent_path();
                ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr,
                              SW_SHOWNORMAL);
            }
        }
        if (csv.state == CsvSaveState::Failed && !csv.error.empty()) {
            ImGui::TextColored(SettingsUi::Warning(), "CSV 保存失败：%s",
                               csv.error.c_str());
        }
    }
    SettingsUi::EndCard();

    const MetricStatistics& fps = Stats(*report, MetricId::Fps);
    const MetricStatistics& cpuUsage = Stats(*report, MetricId::CpuUsage);
    const MetricStatistics& cpuTemperature = Stats(*report, MetricId::CpuTemperature);
    const MetricStatistics& gpuUsage = Stats(*report, MetricId::GpuUsage);
    const MetricStatistics& gpuTemperature = Stats(*report, MetricId::GpuTemperature);
    const MetricStatistics& ramUsage = Stats(*report, MetricId::RamUsagePercent);
    const MetricStatistics& systemPower = Stats(*report, MetricId::SystemPower);
    const std::string fpsValue = FormatMetricAverage(fps, "", 1);
    const std::string lowFpsSource = report->onePercentLowFromFrameTimes
        ? "完整帧时间 1% Low " : "逐秒 1% Low ";
    const std::string fpsDetail = report->hasOnePercentLowFps
        ? lowFpsSource + NumberOrNa(true, report->onePercentLowFps, 1)
        : lowFpsSource + "N/A";
    const std::string cpuValue = FormatMetricAverage(cpuUsage, "%", 1);
    const std::string cpuDetail =
        "平均温度 " + FormatMetricAverage(cpuTemperature, "°C", 1);
    const std::string gpuValue = FormatMetricAverage(gpuUsage, "%", 1);
    const std::string gpuDetail =
        "平均温度 " + FormatMetricAverage(gpuTemperature, "°C", 1);
    const std::string ramValue = FormatMetricAverage(ramUsage, "%", 1);
    const std::string powerValue = FormatMetricAverage(systemPower, " W", 1);
    const std::string powerDetail =
        report->energyIncludesEstimate ? "软件估算" : "真实传感器";
    const float tileAreaWidth = ImGui::GetContentRegionAvail().x;
    const auto tileTextWidth = [](const char* label, const std::string& value,
                                  const std::string& detail) {
        return (std::max)(ImGui::CalcTextSize(label).x,
                          (std::max)(ImGui::CalcTextSize(value.c_str()).x,
                                     ImGui::CalcTextSize(detail.c_str()).x));
    };
    float tileMinimumWidth = ImGui::GetFontSize() * 8.5f;
    tileMinimumWidth = (std::max)(tileMinimumWidth,
                                  tileTextWidth("平均 FPS", fpsValue, fpsDetail) + 24.0f);
    tileMinimumWidth = (std::max)(tileMinimumWidth,
                                  tileTextWidth("CPU 平均占用", cpuValue, cpuDetail) + 24.0f);
    tileMinimumWidth = (std::max)(tileMinimumWidth,
                                  tileTextWidth("GPU 平均占用", gpuValue, gpuDetail) + 24.0f);
    tileMinimumWidth = (std::max)(tileMinimumWidth,
                                  tileTextWidth("平均整机功耗", powerValue, powerDetail) + 24.0f);
    const float tileStride =
        tileMinimumWidth + ImGui::GetStyle().CellPadding.x * 2.0f;
    const int tileColumns = std::clamp(
        static_cast<int>((tileAreaWidth + ImGui::GetStyle().CellPadding.x * 2.0f) /
                         tileStride),
        1, 5);
    if (ImGui::BeginTable("##game_report_tiles", tileColumns,
                          ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        DrawSummaryTile("##report_fps", "平均 FPS",
                        fpsValue, fpsDetail,
                        SettingsUi::Accent(), fps, " FPS");
        ImGui::TableNextColumn();
        DrawSummaryTile("##report_cpu", "CPU 平均占用",
                        cpuValue, cpuDetail,
                        SettingsUi::Success(), cpuUsage, "%",
                        &cpuTemperature, "CPU 温度", "°C");
        ImGui::TableNextColumn();
        DrawSummaryTile("##report_gpu", "GPU 平均占用",
                        gpuValue, gpuDetail,
                        SettingsUi::Violet(), gpuUsage, "%",
                        &gpuTemperature, "GPU 温度", "°C");
        ImGui::TableNextColumn();
        DrawSummaryTile("##report_ram", "内存平均占用",
                        ramValue, "",
                        ImVec4(0.33f, 0.82f, 0.83f, 1.0f), ramUsage, "%");
        ImGui::TableNextColumn();
        DrawSummaryTile("##report_power", "平均整机功耗",
                        powerValue, powerDetail,
                        SettingsUi::Warning(), systemPower, " W");
        ImGui::EndTable();
    }

    if (SettingsUi::BeginCard("##game_report_curve", "完整会话曲线",
                               "平均 / 最低 / 最高参考线")) {
        static constexpr MetricId plotMetrics[] = {
            MetricId::Fps, MetricId::CpuUsage, MetricId::CpuTemperature,
            MetricId::CpuPower, MetricId::GpuUsage, MetricId::GpuTemperature,
            MetricId::GpuPower, MetricId::RamUsagePercent,
            MetricId::VramUsagePercent, MetricId::SystemPower
        };
        impl_->selectedPlotMetric = std::clamp(
            impl_->selectedPlotMetric, 0, static_cast<int>(std::size(plotMetrics)) - 1);
        if (ImGui::BeginCombo("曲线指标", MetricName(plotMetrics[impl_->selectedPlotMetric]))) {
            for (int index = 0; index < static_cast<int>(std::size(plotMetrics)); ++index) {
                const bool selected = index == impl_->selectedPlotMetric;
                if (ImGui::Selectable(MetricName(plotMetrics[index]), selected))
                    impl_->selectedPlotMetric = index;
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        DrawSessionPlot(*report, plotMetrics[impl_->selectedPlotMetric]);
    }
    SettingsUi::EndCard();

    if (SettingsUi::BeginCard("##game_report_hardware", "本局硬件环境",
                               "报告生成时的设备快照")) {
        if (ImGui::BeginTable("##game_report_hardware_table", 2,
                              ImGuiTableFlags_BordersInnerH |
                              ImGuiTableFlags_SizingStretchProp)) {
            auto row = [](const char* label, const std::string& value) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                SettingsUi::Muted("%s", label);
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", value.empty() ? "N/A" : value.c_str());
            };
            row("Windows", report->hardware.windowsVersion);
            row("CPU", report->hardware.cpuName);
            row("GPU", report->hardware.gpuName);
            row("总内存", NumberOrNa(report->hardware.totalMemoryGb > 0.0,
                                      report->hardware.totalMemoryGb, 2) + " GB");
            row("显示器", report->hardware.displayMode);
            ImGui::EndTable();
        }
    }
    SettingsUi::EndCard();
    return changed;
}

bool GameSessionReportFeature::ConsumeOpenRequest()
{
    const bool requested = impl_->openRequested.exchange(false, std::memory_order_acq_rel);
#if defined(FPSOVERLAY_UI_QA)
    static bool qaPreviewPending = [] {
        wchar_t enabled[4] = {};
        return GetEnvironmentVariableW(L"FPSOVERLAY_UI_QA_REPORT_PREVIEW",
                                       enabled, static_cast<DWORD>(std::size(enabled))) > 0;
    }();
    if (!requested && !qaPreviewPending)
        return false;
#else
    if (!requested)
        return false;
#endif

    std::shared_ptr<const SessionData> report = impl_->lastCompletedSession;
    if (!report) {
        std::lock_guard<std::mutex> lock(impl_->historyMutex);
        report = impl_->selectedHistorySession;
    }
    if (report) {
        impl_->standaloneReportWindow.Show(report);
#if defined(FPSOVERLAY_UI_QA)
        qaPreviewPending = false;
#endif
    }
    return true;
}

bool GameSessionReportFeature::HasCompletedSession() const
{
    return impl_->lastCompletedSession != nullptr || impl_->HasHistory();
}

bool GameSessionReportFeature::NeedsSensorPolling() const
{
    return impl_->enabled &&
           (impl_->candidatePid != 0 || impl_->activeSession != nullptr);
}

void GameSessionReportFeature::Shutdown()
{
    if (!impl_ || impl_->shutdown)
        return;
    impl_->shutdown = true;
    if (impl_->activeSession) {
        const ULONGLONG now = GetTickCount64();
        impl_->FinalizeActive(now, CurrentLocalTime(), false);
    }
    impl_->standaloneReportWindow.Close();
    impl_->StopThreads();
}
