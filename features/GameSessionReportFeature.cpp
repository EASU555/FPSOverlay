#include "GameSessionReportFeature.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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
    std::string requestedFrameProvider = "Legacy ETW（默认）";
    std::string frameProvider = "Legacy ETW";
    std::string frameAlgorithmVersion = "legacy-etw-v1-golden";
    std::string legacyFrameAlgorithmVersion = "legacy-etw-v1-golden";
    std::string presentMonFrameAlgorithmVersion = "presentmon-console-v1";
    std::string presentMonVersion = "N/A";
    std::string frameProviderDetail;
    size_t legacyFpsSampleCount = 0;
    size_t presentMonFpsSampleCount = 0;
    bool frameProviderFallbackOccurred = false;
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

const char* RequestedFrameProviderName(int mode) noexcept
{
    switch (mode) {
    case 1: return "PresentMon 实验模式";
    case 2: return "双源影子对照";
    default: return "Legacy ETW（默认）";
    }
}

struct CsvJob {
    std::shared_ptr<const SessionData> session;
    std::filesystem::path path;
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
    uint64_t startOrder = 0;
    double durationSeconds = 0.0;
    double averageFpsValue = 0.0;
    bool durationValid = false;
    bool fpsValid = false;
};

enum class HistorySortColumn { StartTime = 1, Duration = 2, Fps = 3 };
enum class HistoryView { Automatic, CurrentSession, File };
using HistoryEntries = std::vector<HistoryEntry>;

bool HistoryEntryLess(const HistoryEntry& left, const HistoryEntry& right,
                      HistorySortColumn column, bool descending)
{
    const auto compare = [descending](auto a, bool aValid, auto b, bool bValid) {
        if (aValid != bValid)
            return aValid ? -1 : 1; // Missing data stays last in either direction.
        if (!aValid || a == b)
            return 0;
        return (descending ? a > b : a < b) ? -1 : 1;
    };
    int order = 0;
    switch (column) {
    case HistorySortColumn::Duration:
        order = compare(left.durationSeconds, left.durationValid,
                        right.durationSeconds, right.durationValid);
        break;
    case HistorySortColumn::Fps:
        order = compare(left.averageFpsValue, left.fpsValid,
                        right.averageFpsValue, right.fpsValid);
        break;
    default:
        order = compare(left.startOrder, left.startOrder != 0,
                        right.startOrder, right.startOrder != 0);
        break;
    }
    if (order != 0)
        return order < 0;
    if (left.startOrder != right.startOrder)
        return left.startOrder > right.startOrder;
    return left.path.native() < right.path.native();
}

struct HistoryViewCache {
    std::shared_ptr<const HistoryEntries> source;
    std::string search;
    HistorySortColumn column = HistorySortColumn::StartTime;
    bool descending = true;
    std::vector<const HistoryEntry*> entries;

    bool Update(const std::shared_ptr<const HistoryEntries>& next,
                const char* query, HistorySortColumn sortColumn, bool sortDescending)
    {
        if (source == next && search == query && column == sortColumn &&
            descending == sortDescending)
            return false;
        source = next;
        search = query;
        column = sortColumn;
        descending = sortDescending;
        entries.clear();
        if (source) {
            entries.reserve(source->size());
            for (const HistoryEntry& entry : *source) {
                if (SettingsExperience::MatchesSearch(search,
                        {entry.gameName, entry.processName, entry.startTime}))
                    entries.push_back(&entry);
            }
        }
        std::sort(entries.begin(), entries.end(), [this](const auto* a, const auto* b) {
            return HistoryEntryLess(*a, *b, column, descending);
        });
        return true;
    }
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
    std::lock_guard<std::mutex> lock(session.csvSaveStatus->mutex);
    snapshot.state = session.csvSaveStatus->state.load(std::memory_order_acquire);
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
    std::lock_guard<std::mutex> lock(session.csvSaveStatus->mutex);
    session.csvSaveStatus->path = path;
    session.csvSaveStatus->error = error;
    session.csvSaveStatus->state.store(state, std::memory_order_release);
}

bool CanSaveCsvManually(const SessionData& session, CsvSaveState state)
{
    return !session.samples.empty() &&
           (state == CsvSaveState::Disabled || state == CsvSaveState::Failed);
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
    auto session = std::make_unique<SessionData>();
    session->samples.reserve(200);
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
        session->samples.push_back(sample);
    }
    CalculateSessionStatistics(*session);
    auto liveSession = std::make_unique<SessionData>();
    for (const GameSessionSample& sample : session->samples)
        AccumulateLiveSample(*liveSession, sample);
    FinalizeLiveStatistics(*liveSession);
    auto frameTimeSession = std::make_unique<SessionData>();
    frameTimeSession->frameTimeHistogramCounts[40] = 990;
    frameTimeSession->frameTimeHistogramSumsMs[40] = 19800.0;
    frameTimeSession->frameTimeHistogramCounts[200] = 10;
    frameTimeSession->frameTimeHistogramSumsMs[200] = 1000.0;
    FinalizeLiveStatistics(*frameTimeSession);

    auto mergedSession = std::make_unique<SessionData>();
    mergedSession->processId = 42;
    std::vector<unsigned int> sourceCounts(kFrameTimeHistogramBins, 0);
    std::vector<double> sourceSums(kFrameTimeHistogramBins, 0.0);
    FeatureContext histogramContext;
    histogramContext.frameTimeHistogramCounts = sourceCounts.data();
    histogramContext.frameTimeHistogramSumsMs = sourceSums.data();
    histogramContext.frameTimeHistogramBinCount = sourceCounts.size();
    histogramContext.frameTimeHistogramBinWidthMs = 0.5;
    histogramContext.frameTimeHistogramProcessId = mergedSession->processId;
    histogramContext.frameTimeHistogramSource = 1;
    histogramContext.frameTimeHistogramSegment = 1;
    histogramContext.frameTimeHistogramSequence = 1;
    histogramContext.frameTimeHistogramTotalSamples = 10;
    sourceCounts[40] = 10;
    sourceSums[40] = 200.0;
    MergeFrameTimeHistogram(*mergedSession, histogramContext, 31.0);
    sourceCounts[40] = 15;
    sourceSums[40] = 300.0;
    histogramContext.frameTimeHistogramSequence = 2;
    histogramContext.frameTimeHistogramTotalSamples = 15;
    MergeFrameTimeHistogram(*mergedSession, histogramContext, 32.0);
    const bool histogramMergePassed =
        mergedSession->frameTimeHistogramCounts[40] == 5 &&
        std::fabs(mergedSession->frameTimeHistogramSumsMs[40] - 100.0) <
            0.0001;

    const MetricStatistics& fps =
        session->statistics[static_cast<size_t>(MetricId::Fps)];
    const MetricStatistics& temperature =
        session->statistics[static_cast<size_t>(MetricId::CpuTemperature)];
    const double expectedEnergyWh = 150.0 / 3600.0;
    return fps.validSamples == 200 && std::fabs(fps.average - 100.5) < 0.0001 &&
           std::fabs(fps.minimum - 1.0) < 0.0001 &&
           std::fabs(fps.maximum - 200.0) < 0.0001 &&
           session->hasOnePercentLowFps &&
           std::fabs(session->onePercentLowFps - 1.5) < 0.0001 &&
           temperature.validSamples == 2 &&
           std::fabs(temperature.average - 60.0) < 0.0001 &&
           std::fabs(temperature.minimum - 50.0) < 0.0001 &&
           std::fabs(temperature.maximum - 70.0) < 0.0001 &&
           std::fabs(session->energyWh - expectedEnergyWh) < 0.000001 &&
           session->energyIncludesEstimate &&
           liveSession->totalSampleCount == session->samples.size() &&
           liveSession->statistics[static_cast<size_t>(MetricId::Fps)].validSamples ==
               fps.validSamples &&
           std::fabs(liveSession->statistics[static_cast<size_t>(MetricId::Fps)].average -
                      fps.average) < 0.0001 &&
           std::fabs(liveSession->energyWh - session->energyWh) < 0.000001 &&
           std::fabs(liveSession->onePercentLowFps - session->onePercentLowFps) < 0.0001 &&
           frameTimeSession->hasOnePercentLowFps &&
           frameTimeSession->onePercentLowFromFrameTimes &&
           frameTimeSession->onePercentLowFullSession &&
           frameTimeSession->onePercentLowFrameSamples == 1000 &&
           std::fabs(frameTimeSession->onePercentLowFps - 10.0) < 0.0001 &&
           histogramMergePassed;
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
    output << "请求帧数据源," << CsvExternalText(session.requestedFrameProvider)
           << "\r\n";
    output << "实际帧数据源," << CsvExternalText(session.frameProvider)
           << "\r\n";
    output << "帧算法版本," << CsvExternalText(session.frameAlgorithmVersion)
           << "\r\n";
    output << "PresentMon版本," << CsvExternalText(session.presentMonVersion)
           << "\r\n";
    output << "Legacy FPS样本数," << session.legacyFpsSampleCount << "\r\n";
    output << "PresentMon FPS样本数," << session.presentMonFpsSampleCount
           << "\r\n";
    output << "Provider自动回退,"
           << (session.frameProviderFallbackOccurred ? "是" : "否")
           << "\r\n";
    output << "Provider状态说明,"
           << CsvExternalText(session.frameProviderDetail.empty()
                                  ? "正常" : session.frameProviderDetail)
           << "\r\n";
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

std::filesystem::path BuildCsvPath(
    const SessionData& session,
    const std::filesystem::path& directory = ReportDirectory())
{
    wchar_t timestamp[32] = {};
    swprintf_s(timestamp, L"%04u%02u%02u-%02u%02u%02u",
               session.startLocal.wYear, session.startLocal.wMonth,
               session.startLocal.wDay, session.startLocal.wHour,
               session.startLocal.wMinute, session.startLocal.wSecond);
    const std::filesystem::path basePath = directory /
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

bool WriteCsvSafely(const SessionData& session, const std::filesystem::path& path,
                    std::string& error)
{
    std::error_code fileError;
    std::filesystem::create_directories(path.parent_path(), fileError);
    if (fileError) {
        error = "无法创建报告目录：" + fileError.message();
        return false;
    }

    std::filesystem::path temporary = path;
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

    if (!MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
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

    entry = {};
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
        else if (fields[0] == "开始时间") {
            entry.startTime = fields[1];
            SYSTEMTIME local = {};
            FILETIME order = {};
            if (ParseLocalTimeText(fields[1], local) &&
                SystemTimeToFileTime(&local, &order)) {
                entry.startOrder = (static_cast<uint64_t>(order.dwHighDateTime) << 32) |
                                   order.dwLowDateTime;
            }
        } else if (fields[0] == "游戏时长")
            entry.duration = fields[1];
        else if (fields[0] == "游戏时长(秒)") {
            entry.durationValid = ParseNumber(fields[1], entry.durationSeconds) &&
                                  entry.durationSeconds >= 0.0;
        } else if (inStatistics && fields[0] == "FPS") {
            unsigned long count = 0;
            entry.fpsValid = fields.size() >= 5 &&
                ParseUnsignedNumber(fields[4], count) && count > 0 &&
                ParseNumber(fields[1], entry.averageFpsValue) && entry.averageFpsValue > 0.0;
            entry.averageFps = entry.fpsValid ? fields[1] : "N/A";
        }
    }
    entry.gameName = NormalizeGameDisplayName(entry.gameName, entry.processName);
    return true;
}

std::vector<HistoryEntry> ScanHistoryEntries(
    std::string& error, const std::filesystem::path& directory = ReportDirectory())
{
    struct Candidate {
        std::filesystem::path path;
        std::filesystem::file_time_type modifiedTime = {};
        uintmax_t sizeBytes = 0;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(kMaxHistoryEntries);
    std::error_code fileError;
    const bool exists = std::filesystem::exists(directory, fileError);
    if (fileError) {
        error = "无法访问历史报告目录：" + fileError.message();
        return {};
    }
    if (!exists)
        return {};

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
    if (invalidFiles > 0) {
        if (!error.empty())
            error += "；";
        error += "已跳过 " + std::to_string(invalidFiles) + " 份无法读取的报告";
    }
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return HistoryEntryLess(a, b, HistorySortColumn::StartTime, true);
    });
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
            } else if (fields[0] == "请求帧数据源") {
                session->requestedFrameProvider =
                    DecodeCsvExternalText(fields[1]);
            } else if (fields[0] == "实际帧数据源") {
                session->frameProvider = DecodeCsvExternalText(fields[1]);
            } else if (fields[0] == "帧算法版本") {
                session->frameAlgorithmVersion =
                    DecodeCsvExternalText(fields[1]);
            } else if (fields[0] == "PresentMon版本") {
                session->presentMonVersion = DecodeCsvExternalText(fields[1]);
            } else if (fields[0] == "Legacy FPS样本数") {
                unsigned long count = 0;
                if (ParseUnsignedNumber(fields[1], count))
                    session->legacyFpsSampleCount = static_cast<size_t>(count);
            } else if (fields[0] == "PresentMon FPS样本数") {
                unsigned long count = 0;
                if (ParseUnsignedNumber(fields[1], count))
                    session->presentMonFpsSampleCount = static_cast<size_t>(count);
            } else if (fields[0] == "Provider自动回退") {
                session->frameProviderFallbackOccurred = fields[1] == "是";
            } else if (fields[0] == "Provider状态说明") {
                session->frameProviderDetail =
                    DecodeCsvExternalText(fields[1]);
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
    drawList->AddRectFilled(boundsMin, boundsMax, ImGui::GetColorU32(SettingsUi::Surface0()), 6.0f);
    drawList->AddRect(boundsMin, boundsMax, ImGui::GetColorU32(SettingsUi::Hairline()), 6.0f);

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
                SettingsUi::AreaSegment(drawList, previousPoint, point,
                                        plotBottom, SettingsUi::Accent());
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
                SettingsUi::AreaSegment(drawList, previousPoint, midpoint,
                                        plotBottom, SettingsUi::Accent());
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
        saveRequestedSession_.reset();
    }

    std::shared_ptr<const SessionData> ConsumeSaveRequest()
    {
        return std::exchange(saveRequestedSession_, {});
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
        if (!hwnd_) {
            wchar_t diagnostic[128] = {};
            swprintf_s(diagnostic, L"Game session report window creation failed: err=%lu\n",
                       static_cast<unsigned long>(GetLastError()));
            OutputDebugStringW(diagnostic);
            return false;
        }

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
        DrawCard(dc, rect, RGB(24, 32, 45), RGB(46, 46, 54), dpi, 6);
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
        DrawCard(dc, rect, RGB(20, 27, 39), RGB(46, 46, 54), dpi, 7);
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
        constexpr COLORREF background = RGB(8, 8, 8);
        constexpr COLORREF panel = RGB(20, 20, 22);
        constexpr COLORREF border = RGB(52, 52, 56);
        constexpr COLORREF text = RGB(238, 240, 245);
        constexpr COLORREF muted = RGB(155, 157, 170);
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
        FillColor(dc, header, RGB(15, 15, 17));
        RECT headerAccent = {0, header.bottom - Scale(2, dpi), width, header.bottom};
        FillColor(dc, headerAccent, RGB(0, 173, 181));
        RECT eyebrow = {margin, Scale(10, dpi), width - margin, Scale(28, dpi)};
        DrawTextUtf8(dc, "游戏会话性能报告", eyebrow, dpi, 8,
                     RGB(0, 210, 252), true,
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
        DrawTextUtf8(dc, session_->processName + "  ·  PID " +
                     std::to_string(session_->processId) + "  ·  " +
                     session_->frameProvider,
                     process, dpi, 9, muted, false,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        const int rightLeft = width - margin - rightColumnWidth;
        RECT statusDot = {rightLeft, Scale(15, dpi), rightLeft + Scale(8, dpi), Scale(23, dpi)};
        HBRUSH statusBrush = CreateSolidBrush(
            session_->frameProviderFallbackOccurred
                ? RGB(244, 180, 92) : RGB(65, 210, 161));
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
        DrawTextUtf8(dc,
                     session_->frameProviderFallbackOccurred
                         ? "报告已完成 · 数据源已回退"
                         : "报告已完成 · 数据源正常",
                     statusText, dpi, 8,
                     session_->frameProviderFallbackOccurred
                         ? RGB(244, 180, 92) : RGB(116, 221, 185), true,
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
        CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session_);
        if (saveRequestedSession_ == session_)
            csv.state = CsvSaveState::Pending;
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
        FillColor(dc, footer, RGB(12, 12, 14));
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
        const char* fileAction = csv.state == CsvSaveState::Saved
            ? "打开记录文件" : csv.state == CsvSaveState::Failed
                ? "重试保存 CSV" : csv.state == CsvSaveState::Pending
                    ? "正在保存..." : "保存本局 CSV";
        DrawButton(dc, fileButton_, fileAction, dpi, hoverFile_,
                   csv.state == CsvSaveState::Saved ||
                       CanSaveCsvManually(*session_, csv.state), false);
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
        const CsvSaveState state = session_
            ? GetCsvSaveSnapshot(*session_).state : CsvSaveState::Disabled;
        const bool file = session_ && saveRequestedSession_ != session_ &&
                          (state == CsvSaveState::Saved ||
                           CanSaveCsvManually(*session_, state)) &&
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
            } else if (session_ && PtInRect(&fileButton_, point)) {
                const CsvSaveState state = GetCsvSaveSnapshot(*session_).state;
                if (state == CsvSaveState::Saved) {
                    OpenFile();
                } else if (saveRequestedSession_ != session_ &&
                           CanSaveCsvManually(*session_, state)) {
                    saveRequestedSession_ = session_;
                    hoverFile_ = false;
                    SetTimer(hwnd, 1, 250, nullptr);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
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
                if (csv.state != CsvSaveState::Pending && saveRequestedSession_ != session_)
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
    std::shared_ptr<const SessionData> saveRequestedSession_;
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
    char historySearch[128] = {};
    HistoryViewCache historyViewCache;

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
    std::shared_ptr<const HistoryEntries> historyEntries =
        std::make_shared<const HistoryEntries>();
    std::shared_ptr<const SessionData> selectedHistorySession;
    std::filesystem::path selectedHistoryPath;
    std::filesystem::path pendingHistoryLoad;
    HistoryView historyView = HistoryView::Automatic;
    std::thread historyThread;
    bool historyStarted = false;
    bool stopHistory = false;
    bool historyRefreshRequested = false;
    bool historyBusy = false;
    uint64_t historyGeneration = 0;
    std::string historyError;
    std::string historyLoadError;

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

    // Caller holds historyMutex. A late load cannot replace a newer user choice.
    bool ApplyHistoryLoadLocked(uint64_t generation, const std::filesystem::path& path,
                                std::shared_ptr<const SessionData> report,
                                const std::string& error)
    {
        if (generation != historyGeneration || stopHistory || path.empty())
            return false;
        historyView = HistoryView::File;
        selectedHistoryPath = path;
        selectedHistorySession = std::move(report);
        historyLoadError = error;
        return true;
    }

    void HistoryWorkerLoop(const std::filesystem::path& directory)
    {
        for (;;) {
            bool refresh = false;
            bool automaticSelection = false;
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
                automaticSelection = historyView == HistoryView::Automatic;
                requestGeneration = historyGeneration;
                historyBusy = true;
            }

            std::vector<HistoryEntry> scannedEntries;
            std::string scanError;
            if (refresh) {
                scannedEntries = ScanHistoryEntries(scanError, directory);
                if (automaticSelection && selectedPathSnapshot.empty() &&
                    requestedLoad.empty() && !scannedEntries.empty())
                    requestedLoad = scannedEntries.front().path;
            }

            std::shared_ptr<SessionData> loadedSession;
            std::string loadError;
            if (!requestedLoad.empty())
                loadedSession = LoadSessionCsv(requestedLoad, loadError);

            const auto refreshedEntries = refresh
                ? std::make_shared<const HistoryEntries>(std::move(scannedEntries)) : nullptr;
            {
                std::lock_guard<std::mutex> lock(historyMutex);
                if (refresh) {
                    historyEntries = refreshedEntries;
                    historyError = scanError;
                }
                ApplyHistoryLoadLocked(requestGeneration, requestedLoad,
                                       std::move(loadedSession), loadError);
                historyBusy = historyRefreshRequested || !pendingHistoryLoad.empty();
            }
        }
    }

    void StartHistoryWorker(const std::filesystem::path& directory = ReportDirectory())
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
            historyThread = std::thread([this, directory]() {
                try {
                    HistoryWorkerLoop(directory);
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
            std::lock_guard<std::mutex> lock(historyMutex);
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
        if (historyView == HistoryView::File && selectedHistoryPath == path &&
            historyBusy && !selectedHistorySession && historyLoadError.empty())
            return;
        ++historyGeneration;
        historyView = HistoryView::File;
        selectedHistoryPath = path;
        selectedHistorySession.reset();
        pendingHistoryLoad = path;
        historyBusy = true;
        historyLoadError.clear();
        historyCondition.notify_one();
    }

    void SelectCurrentSession()
    {
        std::lock_guard<std::mutex> lock(historyMutex);
        historyView = HistoryView::CurrentSession;
        selectedHistorySession.reset();
        selectedHistoryPath.clear();
        pendingHistoryLoad.clear();
        ++historyGeneration;
        historyLoadError.clear();
    }

    bool HasHistory() const
    {
        std::lock_guard<std::mutex> lock(historyMutex);
        return !historyEntries->empty() || selectedHistorySession != nullptr;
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
        session->requestedFrameProvider =
            RequestedFrameProviderName(context.frameDataSourceMode);
        session->frameProvider = context.frameProviderName[0]
            ? context.frameProviderName : "Legacy ETW";
        session->frameAlgorithmVersion = context.frameAlgorithmVersion[0]
            ? context.frameAlgorithmVersion : "legacy-etw-v1-golden";
        session->presentMonVersion = context.presentMonVersion[0]
            ? context.presentMonVersion : "N/A";
        session->frameProviderFallbackOccurred =
            context.frameProviderFallbackActive;
        session->frameProviderDetail = "正常";
        if (context.frameProviderFallbackActive &&
            context.frameProviderDetail[0])
            session->frameProviderDetail = context.frameProviderDetail;
        session->samples.reserve((std::min)(kMaxSamples, static_cast<size_t>(3600)));
        activeSession = std::move(session);
        ResetCandidate();
    }

    void CaptureFrameProviderMetadata(const FeatureContext& context,
                                      const GameSessionSample& sample)
    {
        if (!activeSession)
            return;
        SessionData& session = *activeSession;
        const std::string currentRequested =
            RequestedFrameProviderName(context.frameDataSourceMode);
        if (session.requestedFrameProvider != currentRequested) {
            session.frameProviderDetail =
                "会话中帧数据源设置发生变化；" + currentRequested;
        } else if (context.frameProviderDetail[0] &&
                   (context.frameProviderFallbackActive ||
                    session.frameProviderDetail.empty())) {
            session.frameProviderDetail = context.frameProviderDetail;
        }
        session.frameProviderFallbackOccurred =
            session.frameProviderFallbackOccurred ||
            context.frameProviderFallbackActive;
        if (context.presentMonVersion[0])
            session.presentMonVersion = context.presentMonVersion;
        if (!sample.fpsValid)
            return;
        if (context.frameProviderSource ==
            FeatureFrameProviderSource::PresentMon) {
            ++session.presentMonFpsSampleCount;
            if (context.frameAlgorithmVersion[0]) {
                session.presentMonFrameAlgorithmVersion =
                    context.frameAlgorithmVersion;
            }
        } else {
            ++session.legacyFpsSampleCount;
            if (context.frameAlgorithmVersion[0]) {
                session.legacyFrameAlgorithmVersion =
                    context.frameAlgorithmVersion;
            }
        }
    }

    void FinalizeFrameProviderMetadata(SessionData& session)
    {
        if (session.presentMonFpsSampleCount > 0 &&
            session.legacyFpsSampleCount > 0) {
            session.frameProvider = session.frameProviderFallbackOccurred
                ? "PresentMon 实验 + Legacy ETW 自动回退"
                : "PresentMon 实验 + Legacy ETW";
            session.frameAlgorithmVersion =
                session.presentMonFrameAlgorithmVersion + " + " +
                session.legacyFrameAlgorithmVersion;
        } else if (session.presentMonFpsSampleCount > 0) {
            session.frameProvider = "PresentMon 实验";
            session.frameAlgorithmVersion =
                session.presentMonFrameAlgorithmVersion;
        } else if (session.legacyFpsSampleCount > 0) {
            session.frameProvider = session.frameProviderFallbackOccurred
                ? "Legacy ETW（PresentMon 自动回退）" : "Legacy ETW";
            session.frameAlgorithmVersion =
                session.legacyFrameAlgorithmVersion;
        }
        if (session.frameProviderDetail.empty())
            session.frameProviderDetail = "正常";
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
        CaptureFrameProviderMetadata(context, sample);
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
                    std::filesystem::path writtenPath;
                    try {
                        if (job.session) {
                            writtenPath = job.path;
                            if (writtenPath.empty()) {
                                const std::filesystem::path directory =
                                    job.session->csvPath.empty() ? ReportDirectory()
                                        : job.session->csvPath.parent_path();
                                writtenPath = BuildCsvPath(*job.session, directory);
                            }
                            SetCsvSaveStatus(*job.session, CsvSaveState::Pending, writtenPath);
                            success = WriteCsvSafely(*job.session, writtenPath, error);
                        }
                    } catch (const std::exception& exception) {
                        error = std::string("保存报告异常：") + exception.what();
                    } catch (...) {
                        error = "保存报告时发生未知异常";
                    }
                    {
                        std::lock_guard<std::mutex> statusLock(writerStatusMutex);
                        if (success) {
                            lastWrittenPath = writtenPath;
                            lastWriterError.clear();
                        } else {
                            lastWriterError = error.empty() ? "保存报告失败" : error;
                        }
                    }
                    if (job.session) {
                        SetCsvSaveStatus(
                            *job.session,
                            success ? CsvSaveState::Saved : CsvSaveState::Failed,
                            success ? writtenPath : std::filesystem::path{},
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

    bool QueueCsv(const std::shared_ptr<const SessionData>& session)
    {
        if (!session || session->samples.empty())
            return false;
        std::lock_guard<std::mutex> lock(writerMutex);
        const CsvSaveSnapshot csv = GetCsvSaveSnapshot(*session);
        if (!CanSaveCsvManually(*session, csv.state))
            return false;
        if (stopWriter || writerQueue.size() >= 4) {
            const std::string error = stopWriter ? "报告写入器已关闭" :
                "报告写入队列已满，请稍后重试";
            SetCsvSaveStatus(*session, CsvSaveState::Failed, {}, error);
            std::lock_guard<std::mutex> statusLock(writerStatusMutex);
            lastWriterError = error;
            return false;
        }
        if (!EnsureWriterStartedLocked()) {
            SetCsvSaveStatus(*session, CsvSaveState::Failed, {},
                             "无法启动报告写入线程");
            return false;
        }
        // Manual saves allocate a collision-safe filename on the writer thread;
        // failed saves choose a fresh path rather than overwriting an existing CSV.
        const std::filesystem::path path = csv.state == CsvSaveState::Disabled
            ? session->csvPath : std::filesystem::path{};
        writerQueue.push_back(CsvJob{session, path});
        SetCsvSaveStatus(*session, CsvSaveState::Pending, path);
        writerCondition.notify_one();
        return true;
    }

    void ProcessSaveRequest()
    {
        if (auto session = standaloneReportWindow.ConsumeSaveRequest())
            QueueCsv(session);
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
        FinalizeFrameProviderMetadata(session);
        if (saveCsv && !session.samples.empty()) {
            session.csvPath = BuildCsvPath(session);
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
        ProcessSaveRequest();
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
    bool RunHistorySelfTest()
    {
        std::error_code fileError;
        const auto temporaryRoot = std::filesystem::temp_directory_path(fileError);
        if (fileError)
            return false;
        const auto directory = temporaryRoot /
            (L"FPSOverlay_历史_QA_" + std::to_wstring(GetCurrentProcessId()) +
             L"_" + std::to_wstring(GetTickCount64()));
        if (!std::filesystem::create_directory(directory, fileError) || fileError)
            return false;

        Impl test;
        const auto waitIdle = [](Impl& value) {
            const ULONGLONG start = GetTickCount64();
            while (GetTickCount64() - start < 5000) {
                {
                    std::lock_guard<std::mutex> lock(value.historyMutex);
                    if (!value.historyBusy)
                        return true;
                }
                Sleep(5);
            }
            return false;
        };
        const bool passed = [&]() {
            auto report = std::make_shared<SessionData>();
            report->gameName = "中文历史 QA";
            report->processName = "测试游戏.exe";
            report->startLocal.wYear = 2026;
            report->startLocal.wMonth = 1;
            report->startLocal.wDay = 1;
            report->durationSeconds = 9.0;
            GameSessionSample sample;
            sample.elapsedSeconds = 31.0;
            sample.fps = 100.0f;
            sample.fpsValid = true;
            report->samples.push_back(sample);
            CalculateSessionStatistics(*report);
            std::string error;
            const auto firstPath = directory / L"甲.csv";
            if (!WriteCsvSafely(*report, firstPath, error))
                return false;
            report->startLocal.wDay = 2;
            report->durationSeconds = 100.0;
            report->samples[0].fps = 9.0f;
            CalculateSessionStatistics(*report);
            const auto secondPath = directory / L"乙.csv";
            if (!WriteCsvSafely(*report, secondPath, error))
                return false;
            report->startLocal.wDay = 3;
            report->durationSeconds = 32.0;
            report->samples[0].fpsValid = false;
            CalculateSessionStatistics(*report);
            const auto thirdPath = directory / L"丙.csv";
            if (!WriteCsvSafely(*report, thirdPath, error))
                return false;
            // File modification order must not replace the session's start time.
            std::filesystem::last_write_time(firstPath,
                std::filesystem::file_time_type::clock::now() + std::chrono::hours(1),
                fileError);
            if (fileError)
                return false;
            const auto entries = std::make_shared<const HistoryEntries>(
                ScanHistoryEntries(error, directory));
            if (!error.empty() || entries->size() != 3 ||
                entries->front().path != thirdPath || entries->front().fpsValid ||
                entries->front().averageFps != "N/A")
                return false;

            HistoryViewCache view;
            if (!view.Update(entries, "", HistorySortColumn::StartTime, true) ||
                view.entries.front()->path != thirdPath ||
                view.Update(entries, "", HistorySortColumn::StartTime, true))
                return false;
            view.Update(entries, "", HistorySortColumn::StartTime, false);
            if (view.entries.front()->path != firstPath)
                return false;
            view.Update(entries, "", HistorySortColumn::Duration, false);
            if (view.entries.front()->path != firstPath ||
                view.entries.back()->path != secondPath)
                return false;
            view.Update(entries, "", HistorySortColumn::Duration, true);
            if (view.entries.front()->path != secondPath)
                return false;
            view.Update(entries, "", HistorySortColumn::Fps, false);
            if (view.entries.front()->path != secondPath ||
                view.entries.back()->path != thirdPath)
                return false;
            view.Update(entries, "", HistorySortColumn::Fps, true);
            if (view.entries.front()->path != firstPath ||
                view.entries.back()->path != thirdPath)
                return false;
            view.Update(entries, "测试游戏 2026-01-02", HistorySortColumn::Fps, true);
            if (view.entries.size() != 1 || view.entries.front()->path != secondPath)
                return false;
            view.Update(entries, "不存在", HistorySortColumn::StartTime, true);
            if (!view.entries.empty())
                return false;
            HistoryEntry missing = entries->front();
            missing.durationValid = false;
            missing.startOrder = 0;
            for (bool descending : {false, true}) {
                if (!HistoryEntryLess(entries->front(), missing,
                                      HistorySortColumn::Duration, descending) ||
                    !HistoryEntryLess(entries->front(), missing,
                                      HistorySortColumn::StartTime, descending) ||
                    HistoryEntryLess(missing, missing, HistorySortColumn::Fps, descending))
                    return false;
            }

            test.StartHistoryWorker(directory);
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.selectedHistoryPath != thirdPath || !test.selectedHistorySession)
                    return false;
            }
            test.lastCompletedSession = report;
            test.SelectCurrentSession();
            test.QueueHistoryRefresh();
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.historyView != HistoryView::CurrentSession ||
                    test.selectedHistorySession || !test.selectedHistoryPath.empty() ||
                    test.lastCompletedSession != report)
                    return false;
            }
            test.QueueHistoryLoad(firstPath);
            if (!waitIdle(test))
                return false;
            std::shared_ptr<const SessionData> retained;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                retained = test.selectedHistorySession;
                if (!retained || test.selectedHistoryPath != firstPath)
                    return false;
            }
            if (!std::filesystem::remove(firstPath, fileError) || fileError)
                return false;
            test.QueueHistoryRefresh();
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.selectedHistorySession != retained ||
                    test.selectedHistoryPath != firstPath)
                    return false;
            }
            test.QueueHistoryLoad(firstPath);
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.selectedHistorySession || test.selectedHistoryPath != firstPath ||
                    test.historyLoadError.empty() || test.historyView != HistoryView::File)
                    return false;
            }
            {
                std::ofstream damaged(firstPath, std::ios::binary);
                damaged << "broken CSV,without samples\n";
                if (!damaged)
                    return false;
            }
            test.QueueHistoryLoad(firstPath);
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.selectedHistorySession || test.historyLoadError.empty())
                    return false;
            }
            if (!std::filesystem::remove(firstPath, fileError) || fileError)
                return false;
            // Retry succeeds after restoring the damaged file; no UI or production IO.
            if (!WriteCsvSafely(*report, firstPath, error))
                return false;
            test.QueueHistoryLoad(firstPath);
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (!test.selectedHistorySession || !test.historyLoadError.empty())
                    return false;
            }
            test.QueueHistoryLoad(secondPath);
            test.QueueHistoryLoad(thirdPath);
            if (!waitIdle(test))
                return false;
            {
                std::lock_guard<std::mutex> lock(test.historyMutex);
                if (test.selectedHistoryPath != thirdPath || !test.selectedHistorySession)
                    return false;
            }

            // Deterministically replay late results in the opposite completion order.
            Impl ordering;
            ordering.historyStarted = true;
            ordering.QueueHistoryLoad(firstPath);
            const uint64_t older = ordering.historyGeneration;
            ordering.QueueHistoryLoad(secondPath);
            const uint64_t current = ordering.historyGeneration;
            if (ordering.ApplyHistoryLoadLocked(older, firstPath, report, "stale") ||
                !ordering.ApplyHistoryLoadLocked(current, secondPath, report, "") ||
                ordering.selectedHistoryPath != secondPath)
                return false;
            ordering.SelectCurrentSession();
            if (ordering.ApplyHistoryLoadLocked(current, secondPath, report, "stale") ||
                ordering.historyView != HistoryView::CurrentSession ||
                ordering.selectedHistorySession || !ordering.historyLoadError.empty())
                return false;
            ordering.stopHistory = true;
            if (ordering.ApplyHistoryLoadLocked(ordering.historyGeneration,
                                                firstPath, report, ""))
                return false;
            test.QueueHistoryRefresh();
            test.QueueHistoryLoad(secondPath);
            test.StopThreads();
            return !test.historyThread.joinable();
        }();
        test.StopThreads();
        // Only this test's newly-created directory is removed.
        std::filesystem::remove_all(directory, fileError);
        return passed && !fileError;
    }

    bool RunSaveRecoverySelfTest()
    {
        std::error_code fileError;
        const std::filesystem::path temporaryRoot =
            std::filesystem::temp_directory_path(fileError);
        if (fileError)
            return false;
        const std::filesystem::path testDirectory = temporaryRoot /
            (L"FPSOverlay_报告保存_QA_" + std::to_wstring(GetCurrentProcessId()) +
             L"_" + std::to_wstring(GetTickCount64()));
        // Cleanup below owns only this newly-created, isolated test directory.
        if (!std::filesystem::create_directory(testDirectory, fileError) || fileError)
            return false;

        Impl test;
        test.enabled = false;
        auto session = std::make_shared<SessionData>();
        session->gameName = "中文补存 QA";
        session->processName = "测试游戏.exe";
        session->startLocal = CurrentLocalTime();
        session->endLocal = session->startLocal;
        session->durationSeconds = 32.0;
        session->csvPath = testDirectory / L"首次保存.csv";
        GameSessionSample sample;
        sample.elapsedSeconds = 31.0;
        sample.fps = 60.0f;
        sample.fpsValid = true;
        session->samples.push_back(sample);
        CalculateSessionStatistics(*session);
        const std::string originalCsv = BuildCsv(*session);

        const auto waitForState = [](const SessionData& report, CsvSaveState wanted) {
            const ULONGLONG start = GetTickCount64();
            while (GetTickCount64() - start < 5000) {
                if (GetCsvSaveSnapshot(report).state == wanted)
                    return true;
                Sleep(10);
            }
            return false;
        };
        const bool passed = [&]() {
            auto empty = std::make_shared<SessionData>();
            if (test.QueueCsv(empty) ||
                CanSaveCsvManually(*session, CsvSaveState::Pending) ||
                CanSaveCsvManually(*session, CsvSaveState::Saved) ||
                CanSaveCsvManually(*empty, CsvSaveState::Disabled))
                return false;

            // An existing .tmp directory forces an actual file-open failure.
            std::filesystem::path blocker = session->csvPath;
            blocker += L".tmp";
            if (!std::filesystem::create_directory(blocker, fileError) || fileError ||
                !test.QueueCsv(session) || !waitForState(*session, CsvSaveState::Failed))
                return false;
            const CsvSaveSnapshot failed = GetCsvSaveSnapshot(*session);
            if (failed.error.empty() || !failed.path.empty() ||
                !CanSaveCsvManually(*session, failed.state))
                return false;
            if (!test.QueueCsv(session) || test.QueueCsv(session) ||
                !waitForState(*session, CsvSaveState::Saved))
                return false;
            const CsvSaveSnapshot saved = GetCsvSaveSnapshot(*session);
            if (saved.path.empty() || saved.path.parent_path() != testDirectory ||
                saved.path == session->csvPath || !saved.error.empty() ||
                !std::filesystem::is_regular_file(saved.path, fileError) || fileError ||
                test.QueueCsv(session) || BuildCsv(*session) != originalCsv)
                return false;
            std::string loadError;
            const auto loaded = LoadSessionCsv(saved.path, loadError);
            if (!loaded || !loadError.empty() || loaded->gameName != session->gameName ||
                loaded->processName != session->processName)
                return false;

            // A Disabled report may be saved even while session recording is off.
            auto manual = std::make_shared<SessionData>();
            manual->gameName = session->gameName;
            manual->processName = session->processName;
            manual->startLocal = session->startLocal;
            manual->endLocal = session->endLocal;
            manual->samples.push_back(sample);
            manual->csvPath = testDirectory / L"手动补存.csv";
            if (!test.QueueCsv(manual) || test.QueueCsv(manual))
                return false;
            test.StopThreads();
            const CsvSaveSnapshot flushed = GetCsvSaveSnapshot(*manual);
            if (flushed.state != CsvSaveState::Saved || flushed.path != manual->csvPath ||
                !std::filesystem::is_regular_file(flushed.path, fileError) || fileError)
                return false;
            auto afterStop = std::make_shared<SessionData>();
            afterStop->samples.push_back(sample);
            if (test.QueueCsv(afterStop) || test.writerThread.joinable() ||
                GetCsvSaveSnapshot(*afterStop).state != CsvSaveState::Failed)
                return false;

            Impl fullQueue;
            for (size_t index = 0; index < 4; ++index)
                fullQueue.writerQueue.push_back(CsvJob{session, {}});
            auto rejected = std::make_shared<SessionData>();
            rejected->samples.push_back(sample);
            const bool bounded = !fullQueue.QueueCsv(rejected) &&
                !fullQueue.writerStarted && fullQueue.writerQueue.size() == 4 &&
                GetCsvSaveSnapshot(*rejected).state == CsvSaveState::Failed;
            fullQueue.writerQueue.clear();
            if (!bounded)
                return false;

            auto concurrent = std::make_shared<SessionData>();
            std::atomic<bool> done{false};
            std::atomic<bool> coherent{true};
            std::thread reader([&]() {
                do {
                    const CsvSaveSnapshot snapshot = GetCsvSaveSnapshot(*concurrent);
                    if ((snapshot.state == CsvSaveState::Saved &&
                         (snapshot.path != saved.path || !snapshot.error.empty())) ||
                        (snapshot.state == CsvSaveState::Failed &&
                         (!snapshot.path.empty() || snapshot.error != "QA error")))
                        coherent.store(false, std::memory_order_relaxed);
                } while (!done.load(std::memory_order_acquire));
            });
            for (size_t index = 0; index < 1000; ++index) {
                SetCsvSaveStatus(*concurrent, CsvSaveState::Saved, saved.path);
                SetCsvSaveStatus(*concurrent, CsvSaveState::Failed, {}, "QA error");
            }
            done.store(true, std::memory_order_release);
            reader.join();
            return coherent.load(std::memory_order_relaxed);
        }();
        test.StopThreads();
        std::filesystem::remove_all(testDirectory, fileError);
        return passed && !fileError;
    }

    bool RunLifecycleSelfTest()
    {
        if (NormalizeGameDisplayName("系统托盘溢出窗口。", "qa-game.exe") !=
                "qa-game.exe" ||
            NormalizeGameDisplayName("QA Game", "qa-game.exe") != "QA Game") {
            return false;
        }

        Impl providerTest;
        providerTest.activeSession = std::make_unique<SessionData>();
        FeatureContext providerContext;
        providerContext.frameDataSourceMode = 1;
        providerContext.frameProviderSource =
            FeatureFrameProviderSource::PresentMon;
        snprintf(providerContext.frameProviderName,
                 sizeof(providerContext.frameProviderName), "%s",
                 "PresentMon 实验");
        snprintf(providerContext.frameAlgorithmVersion,
                 sizeof(providerContext.frameAlgorithmVersion), "%s",
                 "presentmon-console-v1");
        snprintf(providerContext.presentMonVersion,
                 sizeof(providerContext.presentMonVersion), "%s", "2.4.1");
        GameSessionSample providerSample;
        providerSample.fps = 120.0f;
        providerSample.fpsValid = true;
        providerTest.CaptureFrameProviderMetadata(providerContext,
                                                  providerSample);
        providerContext.frameProviderSource =
            FeatureFrameProviderSource::LegacyEtw;
        providerContext.frameProviderFallbackActive = true;
        snprintf(providerContext.frameAlgorithmVersion,
                 sizeof(providerContext.frameAlgorithmVersion), "%s",
                 "legacy-etw-v1-golden");
        snprintf(providerContext.frameProviderDetail,
                 sizeof(providerContext.frameProviderDetail), "%s",
                 "simulated PresentMon timeout");
        providerTest.CaptureFrameProviderMetadata(providerContext,
                                                  providerSample);
        providerTest.FinalizeFrameProviderMetadata(
            *providerTest.activeSession);
        if (providerTest.activeSession->presentMonFpsSampleCount != 1 ||
            providerTest.activeSession->legacyFpsSampleCount != 1 ||
            !providerTest.activeSession->frameProviderFallbackOccurred ||
            providerTest.activeSession->frameProvider.find("自动回退") ==
                std::string::npos ||
            providerTest.activeSession->frameAlgorithmVersion.find(
                "presentmon-console-v1") == std::string::npos ||
            providerTest.activeSession->frameAlgorithmVersion.find(
                "legacy-etw-v1-golden") == std::string::npos) {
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
        session->requestedFrameProvider = "PresentMon 实验模式";
        session->frameProvider = "PresentMon 实验 + Legacy ETW 自动回退";
        session->frameAlgorithmVersion =
            "presentmon-console-v1 + legacy-etw-v1-golden";
        session->presentMonVersion = "2.4.1";
        session->legacyFpsSampleCount = 1;
        session->presentMonFpsSampleCount = 1;
        session->frameProviderFallbackOccurred = true;
        session->frameProviderDetail = "QA 自动回退";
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
        const bool providerMetadataValid =
            csvText.find("实际帧数据源,PresentMon 实验 + Legacy ETW 自动回退") !=
                std::string::npos &&
            csvText.find("PresentMon版本,2.4.1") != std::string::npos &&
            csvText.find("Provider自动回退,是") != std::string::npos;
        const std::filesystem::path firstCollisionPath = BuildCsvPath(*session);
        const std::filesystem::path secondCollisionPath = BuildCsvPath(*session);
        const bool collisionProtectionValid =
            firstCollisionPath != secondCollisionPath;
        session->csvPath = ReportDirectory() /
            (L"QA_中文路径_" + std::to_wstring(GetCurrentProcessId()) + L".csv");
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
               providerMetadataValid &&
               collisionProtectionValid && test.lastWriterError.empty() && loaded &&
               loaded->gameName == session->gameName &&
               loaded->processName == session->processName &&
               loaded->frameProvider == session->frameProvider &&
               loaded->frameAlgorithmVersion == session->frameAlgorithmVersion &&
               loaded->presentMonVersion == session->presentMonVersion &&
               loaded->frameProviderFallbackOccurred &&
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

#if defined(FPSOVERLAY_UI_QA)
bool GameSessionReportFeature::RunHeadlessSelfTests()
{
    if (!RunStatisticsSelfTest())
        return false;
    Impl test;
    return test.RunLifecycleSelfTest() && test.RunSaveRecoverySelfTest() &&
           test.RunHistorySelfTest();
}
#endif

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

#if defined(FPSOVERLAY_UI_QA)
void GameSessionReportFeature::PrepareUiPreview()
{
    // Only read report fixtures next to the QA executable; no hardware query.
    impl_->StartHistoryWorker();
    wchar_t saveState[16] = {};
    if (GetEnvironmentVariableW(L"FPSOVERLAY_UI_QA_REPORT_SAVE_STATE", saveState,
                               static_cast<DWORD>(std::size(saveState))) > 0 &&
        (wcscmp(saveState, L"disabled") == 0 || wcscmp(saveState, L"failed") == 0)) {
        std::string error;
        auto report = LoadSessionCsv(ExecutableDirectory() / L"uiqa-save-fixture.csv", error);
        if (report) {
            report->csvPath.clear();
            SetCsvSaveStatus(*report, wcscmp(saveState, L"failed") == 0
                ? CsvSaveState::Failed : CsvSaveState::Disabled, {},
                wcscmp(saveState, L"failed") == 0 ? "QA 模拟写入失败" : "");
            impl_->lastCompletedSession = std::move(report);
            impl_->saveCsv = false;
            impl_->SelectCurrentSession();
        }
    }
}
#endif

void GameSessionReportFeature::Update(FeatureContext& context)
{
    impl_->Update(context);
}

bool GameSessionReportFeature::DrawSettings(FeatureContext&)
{
    bool changed = false;
    bool featureEnabled = impl_->enabled;
    if (SettingsUi::CheckboxRow("启用游戏性能报告", &featureEnabled)) {
        setEnabled(featureEnabled);
        changed = true;
    }
    ImGui::BeginDisabled(!impl_->enabled);
    if (SettingsUi::CheckboxRow("游戏结束后自动打开报告", &impl_->autoOpen))
        changed = true;
    if (SettingsUi::CheckboxRow("自动保存 CSV", &impl_->saveCsv))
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
    if (SettingsUi::PrimaryButton("查看最近一次游戏报告", ImVec2(-1.0f, 0.0f)))
        impl_->openRequested.store(true, std::memory_order_release);
    SettingsUi::HelpItem("会话记录说明", "每秒从现有监控缓存采样一次；不会主动查询传感器，也不会改变 Overlay 布局。关闭功能会丢弃尚未结束的会话。");
    return changed;
}

bool GameSessionReportFeature::DrawReportPage(FeatureContext&)
{
    bool changed = false;
    if (SettingsUi::BeginCard("##game_report_options", "报告设置",
                               "本地记录策略")) {
        bool featureEnabled = impl_->enabled;
        if (SettingsUi::CheckboxRow("启用会话报告##report_page", &featureEnabled)) {
            setEnabled(featureEnabled);
            changed = true;
        }
        ImGui::BeginDisabled(!impl_->enabled);
        if (SettingsUi::CheckboxRow("结束后自动打开##report_page", &impl_->autoOpen))
            changed = true;
        if (SettingsUi::CheckboxRow("自动保存 CSV##report_page", &impl_->saveCsv))
            changed = true;
        ImGui::EndDisabled();
        if (!impl_->enabled)
            SettingsUi::Status("记录状态：", "记录已关闭", false);
        else if (impl_->activeSession)
            SettingsUi::Status("记录状态：", "游戏会话进行中", true);
        else if (impl_->candidatePid != 0)
            SettingsUi::Status("记录状态：", "正在确认游戏目标", false);
        else
            SettingsUi::Status("记录状态：", "等待稳定游戏目标", false);
    }
    SettingsUi::EndCard();

    std::shared_ptr<const HistoryEntries> historyEntries;
    std::shared_ptr<const SessionData> historyReport;
    std::filesystem::path selectedHistoryPath;
    std::string historyError;
    std::string historyLoadError;
    HistoryView historyView = HistoryView::Automatic;
    bool historyBusy = false;
    {
        std::lock_guard<std::mutex> lock(impl_->historyMutex);
        historyEntries = impl_->historyEntries;
        historyReport = impl_->selectedHistorySession;
        selectedHistoryPath = impl_->selectedHistoryPath;
        historyError = impl_->historyError;
        historyLoadError = impl_->historyLoadError;
        historyView = impl_->historyView;
        historyBusy = impl_->historyBusy;
    }

    char historySubtitle[64] = {};
    snprintf(historySubtitle, sizeof(historySubtitle), "最近 100 份本地 CSV · 已找到 %zu 份",
             historyEntries->size());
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
        if (SettingsUi::OutlineButton("刷新记录"))
            impl_->QueueHistoryRefresh();
        ImGui::EndDisabled();
        if (firstTwoFit)
            ImGui::SameLine();
        if (SettingsUi::OutlineButton("打开记录文件夹##history")) {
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

        SettingsUi::SearchField("##history_search", "搜索游戏、进程或日期...",
                                impl_->historySearch, sizeof(impl_->historySearch));
        HistoryViewCache& view = impl_->historyViewCache;
        view.Update(historyEntries, impl_->historySearch, view.column, view.descending);
        const auto& visibleEntries = view.entries;
        if (impl_->historySearch[0])
            SettingsUi::Muted("匹配 %zu / %zu 份记录", visibleEntries.size(), historyEntries->size());

        if (historyBusy)
            SettingsUi::Muted("正在读取历史记录…");
        if (!historyError.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, SettingsUi::Warning());
            ImGui::TextWrapped("%s", historyError.c_str());
            ImGui::PopStyleColor();
        }
        if (!historyLoadError.empty()) {
            const std::string filename = WideToUtf8(selectedHistoryPath.filename().wstring());
            ImGui::PushStyleColor(ImGuiCol_Text, SettingsUi::Warning());
            ImGui::TextWrapped("%s：%s", filename.c_str(), historyLoadError.c_str());
            ImGui::PopStyleColor();
            ImGui::BeginDisabled(historyBusy);
            if (SettingsUi::OutlineButton("重试读取"))
                impl_->QueueHistoryLoad(selectedHistoryPath);
            ImGui::EndDisabled();
        }

        const ImGuiStyle& historyStyle = ImGui::GetStyle();
        const float historyRowHeight =
            ImGui::GetTextLineHeightWithSpacing() * 2.0f +
            historyStyle.CellPadding.y * 2.0f;
        const float historyHeaderHeight =
            ImGui::GetTextLineHeightWithSpacing() + historyStyle.CellPadding.y * 2.0f;
        constexpr float visibleHistoryRows = 4.0f;
        const float historyTableHeight =
            historyHeaderHeight + historyRowHeight * visibleHistoryRows +
            historyStyle.ScrollbarSize + 2.0f;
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
            ImGui::CalcTextSize("2026-07-16 17:28:15").x + ImGui::GetFontSize() +
            historyStyle.CellPadding.x * 2.0f;
        if (historyEntries->empty()) {
            SettingsUi::MutedWrapped("暂无已保存的游戏报告。新会话结束并成功保存 CSV 后会自动出现在这里。");
        } else if (visibleEntries.empty()) {
            SettingsUi::MutedWrapped("没有匹配的游戏记录");
        } else if (ImGui::BeginTable(
                       "##game_report_history_table", 5,
                       ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                           ImGuiTableFlags_SizingStretchProp |
                           ImGuiTableFlags_ScrollY | ImGuiTableFlags_ScrollX |
                           ImGuiTableFlags_Sortable,
                       ImVec2(0.0f, historyTableHeight),
                       (std::max)(ImGui::GetContentRegionAvail().x,
                           startColumnWidth + durationColumnWidth + fpsColumnWidth +
                           actionColumnWidth + ImGui::GetFontSize() * 14.0f))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("游戏", ImGuiTableColumnFlags_WidthStretch |
                                    ImGuiTableColumnFlags_NoSort, 2.2f);
            ImGui::TableSetupColumn("开始时间", ImGuiTableColumnFlags_WidthFixed |
                                    ImGuiTableColumnFlags_DefaultSort |
                                    ImGuiTableColumnFlags_PreferSortDescending,
                                    startColumnWidth,
                                    static_cast<ImGuiID>(HistorySortColumn::StartTime));
            ImGui::TableSetupColumn("时长", ImGuiTableColumnFlags_WidthFixed,
                                    durationColumnWidth,
                                    static_cast<ImGuiID>(HistorySortColumn::Duration));
            ImGui::TableSetupColumn("平均 FPS", ImGuiTableColumnFlags_WidthFixed,
                                    fpsColumnWidth + ImGui::GetFontSize(),
                                    static_cast<ImGuiID>(HistorySortColumn::Fps));
            ImGui::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed |
                                    ImGuiTableColumnFlags_NoSort,
                                    actionColumnWidth);
            ImGui::TableHeadersRow();
            if (ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs();
                sort && sort->SpecsCount > 0) {
                view.Update(historyEntries, impl_->historySearch,
                    static_cast<HistorySortColumn>(sort->Specs[0].ColumnUserID),
                    sort->Specs[0].SortDirection == ImGuiSortDirection_Descending);
                sort->SpecsDirty = false;
            }
            for (const HistoryEntry* visible : visibleEntries) {
                const HistoryEntry& entry = *visible;
                const std::string pathId = WideToUtf8(entry.path.wstring());
                const bool selected = entry.path == selectedHistoryPath;
                ImGui::PushID(pathId.c_str());
                ImGui::TableNextRow(ImGuiTableRowFlags_None, historyRowHeight);
                if (selected) {
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0,
                                           IM_COL32(23, 30, 40, 245));
                }
                ImGui::TableNextColumn();
                const ImVec2 titlePosition = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##history_row", selected,
                        ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                        ImVec2(0.0f, historyRowHeight - historyStyle.CellPadding.y * 2.0f)) &&
                    !selected)
                    impl_->QueueHistoryLoad(entry.path);
                ImGui::SetCursorScreenPos(titlePosition);
                if (selected) {
                    const ImVec2 marker = ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddRectFilled(
                        ImVec2(marker.x - 8.0f, marker.y - 4.0f),
                        ImVec2(marker.x - 5.0f,
                               marker.y + ImGui::GetTextLineHeight() * 2.0f + 7.0f),
                        ImGui::ColorConvertFloat4ToU32(SettingsUi::Accent()), 1.0f);
                }
                SettingsUi::ElidedText(entry.gameName.c_str());
                SettingsUi::ElidedText(entry.processName.c_str(), SettingsUi::MutedColor());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.startTime.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.duration.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.averageFps.c_str());
                ImGui::TableNextColumn();
                if (selected) {
                    ImGui::TextColored(historyLoadError.empty() ? SettingsUi::Accent()
                                                               : SettingsUi::Warning(),
                        "%s", historyReport ? "已选" :
                            (!historyLoadError.empty() ? "失败" : "读取中"));
                } else {
                    if (SettingsUi::PrimaryButton("查看"))
                        impl_->QueueHistoryLoad(entry.path);
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    SettingsUi::EndCard();

    const std::shared_ptr<const SessionData> report = historyView == HistoryView::File
        ? historyReport : impl_->lastCompletedSession;
    if (!report) {
        if (SettingsUi::BeginCard("##game_report_empty",
                                  historyView == HistoryView::File
                                      ? "所选游戏报告" : "暂无游戏报告")) {
            if (historyView == HistoryView::File) {
                SettingsUi::MutedWrapped("%s",
                    WideToUtf8(selectedHistoryPath.filename().wstring()).c_str());
                SettingsUi::MutedWrapped(!historyLoadError.empty()
                    ? "记录读取失败，未显示其他场次的数据。"
                    : "正在后台读取所选报告。");
            } else {
                SettingsUi::MutedWrapped(historyBusy
                    ? "正在后台读取最新的历史报告。"
                    : (impl_->activeSession ? "本局游戏正在记录，尚未生成报告。"
                                            : "暂无已完成的游戏性能记录。"));
            }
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
        const float shortLabelWidth = ImGui::CalcTextSize("PresentMon 版本").x + 8.0f;
        const float longLabelWidth = ImGui::CalcTextSize("PresentMon 版本").x + 8.0f;
        const float summaryValueWidth = (std::max)(
            ImGui::CalcTextSize(startText.c_str()).x,
            (std::max)(ImGui::CalcTextSize(endText.c_str()).x,
                       (std::max)(ImGui::CalcTextSize(powerSourceLabel).x,
                                  ImGui::CalcTextSize(
                                      report->frameProvider.c_str()).x)));
        const float wideSummaryMinimum = shortLabelWidth + longLabelWidth +
            summaryValueWidth * 2.0f + ImGui::GetStyle().CellPadding.x * 8.0f + 24.0f;
        const bool wideSummary =
            ImGui::GetContentRegionAvail().x >= wideSummaryMinimum;
        const int summaryColumns = wideSummary ? 4 : 2;
        if (ImGui::BeginTable("##game_report_session_summary", summaryColumns,
                              ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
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
                SettingsUi::MutedWrapped("%s", text);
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
            label("功耗来源");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(
                Stats(*report, MetricId::SystemPower).validSamples > 0
                    ? powerSourceLabel : "N/A");
            label("帧数据源");
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", report->frameProvider.c_str());
            label("降级状态");
            ImGui::TableNextColumn();
            ImGui::TextColored(
                report->frameProviderFallbackOccurred
                    ? SettingsUi::Warning() : SettingsUi::Success(),
                "%s", report->frameProviderFallbackOccurred
                    ? "本局发生自动回退" : "未发生回退");
            label("PresentMon 版本");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(report->presentMonVersion.c_str());
            label("算法版本");
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", report->frameAlgorithmVersion.c_str());
            ImGui::EndTable();
        }
        if (!report->frameProviderDetail.empty() &&
            report->frameProviderDetail != "正常") {
            SettingsUi::MutedWrapped("Provider 状态：%s",
                                     report->frameProviderDetail.c_str());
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
            if (SettingsUi::OutlineButton("打开文件夹")) {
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
            if (SettingsUi::OutlineButton("打开文件夹")) {
                const std::filesystem::path folder = csv.path.empty()
                    ? ReportDirectory() : csv.path.parent_path();
                ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr,
                              SW_SHOWNORMAL);
            }
        }
        if (csv.state == CsvSaveState::Failed && !csv.error.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(SettingsUi::Warning(), "CSV 保存失败：%s", csv.error.c_str());
            ImGui::PopTextWrapPos();
        }
        if (csv.state == CsvSaveState::Disabled || csv.state == CsvSaveState::Failed) {
            ImGui::BeginDisabled(report->samples.empty());
            if (SettingsUi::OutlineButton(csv.state == CsvSaveState::Failed
                    ? "重试保存 CSV##report" : "保存本局 CSV##report"))
                impl_->QueueCsv(report);
            ImGui::EndDisabled();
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
    SettingsUi::Subsection("性能汇总");
    if (ImGui::BeginTable("##game_report_tiles", 5,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
                          ImGuiTableFlags_ScrollX,
                          ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 12.0f +
                              ImGui::GetStyle().CellPadding.y * 16.0f +
                              ImGui::GetStyle().ScrollbarSize),
                          (std::max)(ImGui::GetContentRegionAvail().x,
                              ImGui::GetFontSize() * 44.0f))) {
        ImGui::TableSetupColumn("指标", ImGuiTableColumnFlags_WidthStretch, 2.1f);
        ImGui::TableSetupColumn("平均", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("最低", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("最高", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("有效样本", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        const auto metricRow = [](const char* label, const MetricStatistics& stats,
                                  const std::string& value, const std::string& detail,
                                  const char* suffix, const ImVec4& color,
                                  const ImVec4& detailColor = SettingsUi::MutedColor()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(label);
            if (!detail.empty())
                ImGui::TextColored(detailColor, "%s", detail.c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored(color, "%s", value.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", NumberOrNa(stats.validSamples > 0, stats.minimum, 1).c_str(), stats.validSamples ? suffix : "");
            ImGui::TableNextColumn();
            ImGui::Text("%s%s", NumberOrNa(stats.validSamples > 0, stats.maximum, 1).c_str(), stats.validSamples ? suffix : "");
            ImGui::TableNextColumn();
            ImGui::Text("%zu", stats.validSamples);
        };
        metricRow("FPS", fps, fpsValue, fpsDetail, "", SettingsUi::FrameTone(fps.average),
                  SettingsUi::FrameTone(report->hasOnePercentLowFps ? report->onePercentLowFps : 0.0));
        metricRow("CPU", cpuUsage, cpuValue, cpuDetail, "%", SettingsUi::Success());
        metricRow("CPU 温度", cpuTemperature, FormatMetricAverage(cpuTemperature, "°C", 1),
                  "", "°C", SettingsUi::Success());
        metricRow("GPU", gpuUsage, gpuValue, gpuDetail, "%", SettingsUi::Violet());
        metricRow("GPU 温度", gpuTemperature, FormatMetricAverage(gpuTemperature, "°C", 1),
                  "", "°C", SettingsUi::Violet());
        metricRow("内存占用", ramUsage, ramValue, "", "%", SettingsUi::Accent());
        metricRow("整机功耗", systemPower, powerValue, powerDetail, " W", SettingsUi::Warning());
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
                              ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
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
    impl_->ProcessSaveRequest();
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
    impl_->ProcessSaveRequest();
    if (impl_->activeSession) {
        const ULONGLONG now = GetTickCount64();
        impl_->FinalizeActive(now, CurrentLocalTime(), false);
    }
    impl_->standaloneReportWindow.Close();
    impl_->StopThreads();
}
