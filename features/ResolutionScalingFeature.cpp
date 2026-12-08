#include "ResolutionScalingFeature.h"

#include <windows.h>
#include <dwmapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "imgui.h"
#include "SettingsUi.h"

namespace {

enum class DetectionState {
    Waiting,
    ScalerNotRunning,
    ScalerReady,
    Active,
    ActiveSourceUnavailable,
};

enum class SourceKind {
    None,
    GameWindow,
    ObsCaptureDevice,
};

struct ResolutionSnapshot {
    DetectionState state = DetectionState::Waiting;
    DWORD targetPid = 0;
    bool scalerRunning = false;
    bool scalerActive = false;
    bool obsRunning = false;
    SourceKind sourceKind = SourceKind::None;
    int sourceWidth = 0;
    int sourceHeight = 0;
    int outputWidth = 0;
    int outputHeight = 0;
    float scaleX = 0.0f;
    float scaleY = 0.0f;
    char sourceName[128] = {};
    char status[128] = "等待游戏目标";
};

bool IsWindowCloaked(HWND hwnd)
{
    DWORD cloaked = 0;
    return SUCCEEDED(DwmGetWindowAttribute(
               hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
           cloaked != 0;
}

bool GetClientSize(HWND hwnd, int& width, int& height)
{
    RECT client = {};
    if (!GetClientRect(hwnd, &client))
        return false;
    width = client.right - client.left;
    height = client.bottom - client.top;
    return width > 0 && height > 0;
}

struct SourceWindowSearch {
    DWORD pid = 0;
    HWND bestWindow = nullptr;
    long long bestArea = 0;
    int width = 0;
    int height = 0;
};

BOOL CALLBACK FindSourceWindowCallback(HWND hwnd, LPARAM parameter)
{
    auto* search = reinterpret_cast<SourceWindowSearch*>(parameter);
    if (!search || !IsWindowVisible(hwnd) || IsIconic(hwnd) || IsWindowCloaked(hwnd))
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid)
        return TRUE;

    const LONG_PTR exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0)
        return TRUE;

    int width = 0;
    int height = 0;
    if (!GetClientSize(hwnd, width, height) || width < 320 || height < 200)
        return TRUE;

    const long long area = static_cast<long long>(width) * height;
    if (area > search->bestArea) {
        search->bestArea = area;
        search->bestWindow = hwnd;
        search->width = width;
        search->height = height;
    }
    return TRUE;
}

bool FindSourceWindow(DWORD pid, HWND& hwnd, int& width, int& height)
{
    SourceWindowSearch search;
    search.pid = pid;
    EnumWindows(FindSourceWindowCallback, reinterpret_cast<LPARAM>(&search));
    if (!search.bestWindow)
        return false;
    hwnd = search.bestWindow;
    width = search.width;
    height = search.height;
    return true;
}

struct RelevantProcesses {
    std::vector<DWORD> scalerPids;
    bool obsRunning = false;
};

RelevantProcesses FindRelevantProcesses()
{
    RelevantProcesses result;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return result;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"LosslessScaling.exe") == 0)
                result.scalerPids.push_back(entry.th32ProcessID);
            else if (_wcsicmp(entry.szExeFile, L"obs64.exe") == 0 ||
                     _wcsicmp(entry.szExeFile, L"obs32.exe") == 0)
                result.obsRunning = true;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

bool ContainsPid(const std::vector<DWORD>& pids, DWORD pid)
{
    return std::find(pids.begin(), pids.end(), pid) != pids.end();
}

struct ObsCaptureResolution {
    int width = 0;
    int height = 0;
    std::string sourceName;
};

struct ObsSourceRecord {
    std::string name;
    int width = 0;
    int height = 0;
    unsigned long long sequence = 0;
    bool removed = false;
};

ObsSourceRecord& FindOrAddObsSource(std::vector<ObsSourceRecord>& sources,
                                    const std::string& name)
{
    for (ObsSourceRecord& source : sources) {
        if (source.name == name)
            return source;
    }
    sources.push_back(ObsSourceRecord{});
    sources.back().name = name;
    return sources.back();
}

bool ParseResolutionValue(const std::string& line, int& width, int& height)
{
    const size_t marker = line.find("\tresolution:");
    if (marker == std::string::npos)
        return false;
    const char* cursor = line.c_str() + marker + std::strlen("\tresolution:");
    while (*cursor == ' ' || *cursor == '\t')
        ++cursor;
    char* end = nullptr;
    const long parsedWidth = std::strtol(cursor, &end, 10);
    if (!end || (*end != 'x' && *end != 'X'))
        return false;
    cursor = end + 1;
    const long parsedHeight = std::strtol(cursor, &end, 10);
    if (parsedWidth < 160 || parsedWidth > 16384 ||
        parsedHeight < 120 || parsedHeight > 16384) {
        return false;
    }
    width = static_cast<int>(parsedWidth);
    height = static_cast<int>(parsedHeight);
    return true;
}

bool ParseObsCaptureResolutionLog(const std::string& text,
                                  ObsCaptureResolution& output)
{
    constexpr const char* kDshowPrefix = "[DShow Device: '";
    constexpr const char* kDshowSuffix = "'] settings updated:";
    constexpr const char* kAddedPrefix = "User added source '";
    constexpr const char* kRemovedPrefix = "User Removed source '";
    constexpr const char* kSourceSuffix = "' (dshow_input)";

    std::vector<ObsSourceRecord> sources;
    std::string currentSource;
    unsigned long long sequence = 0;
    size_t lineStart = 0;
    while (lineStart <= text.size()) {
        const size_t lineEnd = text.find('\n', lineStart);
        const std::string line = text.substr(
            lineStart, lineEnd == std::string::npos
                           ? std::string::npos : lineEnd - lineStart);

        const size_t dshowStart = line.find(kDshowPrefix);
        if (dshowStart != std::string::npos) {
            const size_t nameStart = dshowStart + std::strlen(kDshowPrefix);
            const size_t nameEnd = line.find(kDshowSuffix, nameStart);
            currentSource = nameEnd == std::string::npos
                ? std::string{} : line.substr(nameStart, nameEnd - nameStart);
        }

        for (const auto& event : {
                 std::pair<const char*, bool>{kAddedPrefix, false},
                 std::pair<const char*, bool>{kRemovedPrefix, true}}) {
            const size_t eventStart = line.find(event.first);
            if (eventStart == std::string::npos)
                continue;
            const size_t nameStart = eventStart + std::strlen(event.first);
            const size_t nameEnd = line.find(kSourceSuffix, nameStart);
            if (nameEnd == std::string::npos)
                continue;
            const std::string name = line.substr(nameStart, nameEnd - nameStart);
            ObsSourceRecord& source = FindOrAddObsSource(sources, name);
            source.removed = event.second;
            if (event.second && currentSource == name)
                currentSource.clear();
        }

        int width = 0;
        int height = 0;
        if (!currentSource.empty() &&
            ParseResolutionValue(line, width, height)) {
            ObsSourceRecord& source = FindOrAddObsSource(sources, currentSource);
            source.width = width;
            source.height = height;
            source.sequence = ++sequence;
            source.removed = false;
            currentSource.clear();
        }

        if (lineEnd == std::string::npos)
            break;
        lineStart = lineEnd + 1;
    }

    const ObsSourceRecord* latest = nullptr;
    for (const ObsSourceRecord& source : sources) {
        if (!source.removed && source.width > 0 && source.height > 0 &&
            (!latest || source.sequence > latest->sequence)) {
            latest = &source;
        }
    }
    if (!latest)
        return false;
    output.width = latest->width;
    output.height = latest->height;
    output.sourceName = latest->name;
    return true;
}

bool FindLatestObsLog(std::wstring& path, FILETIME& writeTime,
                      unsigned long long& fileSize)
{
    const DWORD required = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (required <= 1)
        return false;
    std::wstring appData(required, L'\0');
    const DWORD copied = GetEnvironmentVariableW(
        L"APPDATA", appData.data(), static_cast<DWORD>(appData.size()));
    if (copied == 0 || copied >= appData.size())
        return false;
    appData.resize(copied);
    const std::wstring logDirectory = appData + L"\\obs-studio\\logs\\";

    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileW((logDirectory + L"*.txt").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE)
        return false;

    bool found = false;
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            continue;
        if (!found || CompareFileTime(&data.ftLastWriteTime, &writeTime) > 0) {
            path = logDirectory + data.cFileName;
            writeTime = data.ftLastWriteTime;
            fileSize = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) |
                       data.nFileSizeLow;
            found = true;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return found;
}

bool ReadFileRange(HANDLE file, unsigned long long offset, DWORD bytes,
                   std::string& output)
{
    LARGE_INTEGER position = {};
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, position, nullptr, FILE_BEGIN))
        return false;
    const size_t oldSize = output.size();
    output.resize(oldSize + bytes);
    DWORD read = 0;
    if (!ReadFile(file, output.data() + oldSize, bytes, &read, nullptr)) {
        output.resize(oldSize);
        return false;
    }
    output.resize(oldSize + read);
    return true;
}

bool ReadObsLog(const std::wstring& path, unsigned long long fileSize,
                std::string& output)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    constexpr unsigned long long kFullReadLimit = 4ull * 1024 * 1024;
    constexpr DWORD kHeadBytes = 512u * 1024;
    constexpr DWORD kTailBytes = 3u * 1024 * 1024;
    bool ok = false;
    if (fileSize <= kFullReadLimit) {
        ok = ReadFileRange(file, 0, static_cast<DWORD>(fileSize), output);
    } else {
        ok = ReadFileRange(file, 0, kHeadBytes, output);
        output.push_back('\n');
        ok = ReadFileRange(file, fileSize - kTailBytes, kTailBytes, output) && ok;
    }
    CloseHandle(file);
    return ok;
}

struct ObsCaptureCache {
    std::wstring path;
    FILETIME writeTime = {};
    unsigned long long fileSize = 0;
    bool initialized = false;
    bool valid = false;
    ObsCaptureResolution resolution;
};

bool GetObsCaptureResolution(ObsCaptureCache& cache,
                             ObsCaptureResolution& output)
{
    std::wstring path;
    FILETIME writeTime = {};
    unsigned long long fileSize = 0;
    if (!FindLatestObsLog(path, writeTime, fileSize)) {
        cache = ObsCaptureCache{};
        return false;
    }

    if (!cache.initialized || cache.path != path || cache.fileSize != fileSize ||
        CompareFileTime(&cache.writeTime, &writeTime) != 0) {
        cache.initialized = true;
        cache.path = path;
        cache.writeTime = writeTime;
        cache.fileSize = fileSize;
        cache.valid = false;
        cache.resolution = ObsCaptureResolution{};
        std::string text;
        if (ReadObsLog(path, fileSize, text))
            cache.valid = ParseObsCaptureResolutionLog(text, cache.resolution);
    }
    if (!cache.valid)
        return false;
    output = cache.resolution;
    return true;
}

bool CoversMonitor(const RECT& window, const RECT& monitor)
{
    const int monitorWidth = monitor.right - monitor.left;
    const int monitorHeight = monitor.bottom - monitor.top;
    if (monitorWidth <= 0 || monitorHeight <= 0)
        return false;
    const int tolerance = (std::max)(8, (std::min)(monitorWidth, monitorHeight) / 200);
    return window.left <= monitor.left + tolerance &&
           window.top <= monitor.top + tolerance &&
           window.right >= monitor.right - tolerance &&
           window.bottom >= monitor.bottom - tolerance;
}

struct ScalerWindowSearch {
    const std::vector<DWORD>* pids = nullptr;
    HWND bestWindow = nullptr;
    long long bestArea = 0;
    RECT monitorRect = {};
};

BOOL CALLBACK FindScalerWindowCallback(HWND hwnd, LPARAM parameter)
{
    auto* search = reinterpret_cast<ScalerWindowSearch*>(parameter);
    if (!search || !search->pids || !IsWindowVisible(hwnd) ||
        IsIconic(hwnd) || IsWindowCloaked(hwnd)) {
        return TRUE;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!ContainsPid(*search->pids, pid))
        return TRUE;

    RECT windowRect = {};
    if (!GetWindowRect(hwnd, &windowRect))
        return TRUE;
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info) ||
        !CoversMonitor(windowRect, info.rcMonitor)) {
        return TRUE;
    }

    const long long width = windowRect.right - windowRect.left;
    const long long height = windowRect.bottom - windowRect.top;
    const long long area = width * height;
    if (area > search->bestArea) {
        search->bestArea = area;
        search->bestWindow = hwnd;
        search->monitorRect = info.rcMonitor;
    }
    return TRUE;
}

bool FindActiveScalerWindow(const std::vector<DWORD>& pids,
                            HWND& hwnd, int& width, int& height)
{
    if (pids.empty())
        return false;
    ScalerWindowSearch search;
    search.pids = &pids;
    EnumWindows(FindScalerWindowCallback, reinterpret_cast<LPARAM>(&search));
    if (!search.bestWindow)
        return false;
    hwnd = search.bestWindow;
    width = search.monitorRect.right - search.monitorRect.left;
    height = search.monitorRect.bottom - search.monitorRect.top;
    return width > 0 && height > 0;
}

ResolutionSnapshot DetectResolution(DWORD targetPid, bool obsCaptureFallback,
                                    ObsCaptureCache& obsCache)
{
    ResolutionSnapshot result;
    result.targetPid = targetPid;

    const RelevantProcesses processes = FindRelevantProcesses();
    result.scalerRunning = !processes.scalerPids.empty();
    result.obsRunning = processes.obsRunning;

    HWND sourceWindow = nullptr;
    if (targetPid != 0 && !ContainsPid(processes.scalerPids, targetPid) &&
        FindSourceWindow(targetPid, sourceWindow,
                         result.sourceWidth, result.sourceHeight)) {
        result.sourceKind = SourceKind::GameWindow;
        snprintf(result.sourceName, sizeof(result.sourceName), "%s", "真实游戏窗口");
    } else if (obsCaptureFallback && result.obsRunning) {
        ObsCaptureResolution obsResolution;
        if (GetObsCaptureResolution(obsCache, obsResolution)) {
            result.sourceKind = SourceKind::ObsCaptureDevice;
            result.sourceWidth = obsResolution.width;
            result.sourceHeight = obsResolution.height;
            snprintf(result.sourceName, sizeof(result.sourceName), "%s",
                     obsResolution.sourceName.c_str());
        }
    }

    HWND scalerWindow = nullptr;
    result.scalerActive = FindActiveScalerWindow(
        processes.scalerPids, scalerWindow,
        result.outputWidth, result.outputHeight);

    if (!result.scalerRunning) {
        result.state = result.sourceKind == SourceKind::None && targetPid == 0
            ? DetectionState::Waiting : DetectionState::ScalerNotRunning;
        snprintf(result.status, sizeof(result.status), "%s",
                 result.sourceKind == SourceKind::ObsCaptureDevice
                     ? "已检测 OBS 采集输入，Lossless Scaling 未运行"
                     : (targetPid == 0 ? "等待游戏、OBS 采集与 Lossless Scaling" :
                                         "Lossless Scaling 未运行"));
        return result;
    }

    if (!result.scalerActive) {
        result.state = DetectionState::ScalerReady;
        snprintf(result.status, sizeof(result.status), "%s",
                 result.sourceKind == SourceKind::ObsCaptureDevice
                     ? "已检测 OBS 采集输入，等待开始缩放"
                     : (targetPid == 0 ? "Lossless Scaling 已打开，等待游戏或 OBS 采集" :
                                         "Lossless Scaling 已打开，等待开始缩放"));
        return result;
    }

    if (result.sourceKind == SourceKind::None) {
        result.state = DetectionState::ActiveSourceUnavailable;
        snprintf(result.status, sizeof(result.status), "%s",
                 result.obsRunning && obsCaptureFallback
                     ? "检测到显示输出，OBS 采集输入暂不可用"
                     : "检测到显示输出，等待真实游戏或 OBS 采集输入");
        return result;
    }

    result.scaleX = static_cast<float>(result.outputWidth) /
                    static_cast<float>(result.sourceWidth);
    result.scaleY = static_cast<float>(result.outputHeight) /
                    static_cast<float>(result.sourceHeight);
    result.state = DetectionState::Active;
    snprintf(result.status, sizeof(result.status), "%s",
             result.sourceKind == SourceKind::ObsCaptureDevice
                 ? "Lossless Scaling 输出中（OBS 外部采集）"
                 : "Lossless Scaling 输出中（本机游戏）");
    return result;
}

void FormatCompactValue(const ResolutionSnapshot& snapshot,
                        char* output, size_t capacity)
{
    if (!output || capacity == 0)
        return;
    switch (snapshot.state) {
    case DetectionState::Active:
        snprintf(output, capacity, "%dx%d > %dx%d",
                 snapshot.sourceWidth, snapshot.sourceHeight,
                 snapshot.outputWidth, snapshot.outputHeight);
        break;
    case DetectionState::ActiveSourceUnavailable:
        if (snapshot.outputWidth > 0 && snapshot.outputHeight > 0)
            snprintf(output, capacity, "输出 %dx%d", snapshot.outputWidth,
                     snapshot.outputHeight);
        else
            snprintf(output, capacity, "%s", "源窗口 N/A");
        break;
    case DetectionState::ScalerReady:
        if (snapshot.sourceWidth > 0 && snapshot.sourceHeight > 0)
            snprintf(output, capacity, "%dx%d > 等待启动",
                     snapshot.sourceWidth, snapshot.sourceHeight);
        else
            snprintf(output, capacity, "%s", "等待启动");
        break;
    case DetectionState::ScalerNotRunning:
        if (snapshot.sourceWidth > 0 && snapshot.sourceHeight > 0)
            snprintf(output, capacity, "%dx%d > 未运行",
                     snapshot.sourceWidth, snapshot.sourceHeight);
        else
            snprintf(output, capacity, "%s", "未运行");
        break;
    case DetectionState::Waiting:
    default:
        snprintf(output, capacity, "%s", "等待游戏");
        break;
    }
}

#if defined(FPSOVERLAY_UI_QA)
bool RunResolutionDetectionSelfTest()
{
    const RECT monitor = {0, 0, 2560, 1600};
    const RECT fullscreen = {0, 0, 2560, 1600};
    const RECT nearFullscreen = {3, 2, 2558, 1599};
    const RECT workArea = {0, 0, 2560, 1516};
    const std::string obsLog =
        "10:00:00: [DShow Device: 'Old Capture'] settings updated:\n"
        "10:00:00: \tresolution: 1920x1080\n"
        "10:00:01: User Removed source 'Old Capture' (dshow_input) from scene 'Scene'\n"
        "10:00:02: [DShow Device: 'Switch Capture'] settings updated:\n"
        "10:00:02: \tresolution: 2560x1440\n";
    ObsCaptureResolution obsResolution;
    return CoversMonitor(fullscreen, monitor) &&
           CoversMonitor(nearFullscreen, monitor) &&
           !CoversMonitor(workArea, monitor) &&
           ParseObsCaptureResolutionLog(obsLog, obsResolution) &&
           obsResolution.width == 2560 && obsResolution.height == 1440 &&
           obsResolution.sourceName == "Switch Capture";
}
#endif

} // namespace

class ResolutionScalingFeature::Impl {
public:
    ~Impl() { Stop(); }

    void Start(bool enabled, bool obsCaptureFallback)
    {
        enabled_.store(enabled, std::memory_order_relaxed);
        obsCaptureFallback_.store(obsCaptureFallback, std::memory_order_relaxed);
        if (worker_.joinable())
            return;
        stop_.store(false, std::memory_order_relaxed);
        worker_ = std::thread([this]() { WorkerMain(); });
    }

    void Stop()
    {
        stop_.store(true, std::memory_order_release);
        requestGeneration_.fetch_add(1, std::memory_order_relaxed);
        workerCv_.notify_all();
        if (worker_.joinable())
            worker_.join();
    }

    void SetEnabled(bool value)
    {
        enabled_.store(value, std::memory_order_release);
        requestGeneration_.fetch_add(1, std::memory_order_relaxed);
        workerCv_.notify_all();
    }

    void SetObsCaptureFallback(bool value)
    {
        obsCaptureFallback_.store(value, std::memory_order_release);
        requestGeneration_.fetch_add(1, std::memory_order_relaxed);
        workerCv_.notify_all();
    }

    void UpdateTarget(DWORD pid)
    {
        const DWORD requestedPid = enabled_.load(std::memory_order_acquire) ? pid : 0;
        if (targetPid_.exchange(requestedPid, std::memory_order_acq_rel) != requestedPid) {
            requestGeneration_.fetch_add(1, std::memory_order_relaxed);
            workerCv_.notify_all();
        }

        const unsigned long long generation =
            publishedGeneration_.load(std::memory_order_acquire);
        if (generation != appliedGeneration_) {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            currentSnapshot_ = pendingSnapshot_;
            appliedGeneration_ = generation;
        }
    }

    const ResolutionSnapshot& CurrentSnapshot() const { return currentSnapshot_; }

private:
    void Publish(const ResolutionSnapshot& snapshot)
    {
        {
            std::lock_guard<std::mutex> lock(snapshotMutex_);
            pendingSnapshot_ = snapshot;
        }
        publishedGeneration_.fetch_add(1, std::memory_order_release);
    }

    void WorkerMain()
    {
        unsigned long long observedRequest = requestGeneration_.load(std::memory_order_relaxed);
        while (!stop_.load(std::memory_order_acquire)) {
            if (enabled_.load(std::memory_order_acquire))
                Publish(DetectResolution(
                    targetPid_.load(std::memory_order_acquire),
                    obsCaptureFallback_.load(std::memory_order_acquire),
                    obsCache_));
            else
                Publish(ResolutionSnapshot{});

            std::unique_lock<std::mutex> lock(workerMutex_);
            workerCv_.wait_for(lock, std::chrono::milliseconds(1000), [&]() {
                return stop_.load(std::memory_order_acquire) ||
                       requestGeneration_.load(std::memory_order_relaxed) != observedRequest;
            });
            observedRequest = requestGeneration_.load(std::memory_order_relaxed);
        }
    }

    std::atomic<bool> enabled_{true};
    std::atomic<bool> obsCaptureFallback_{true};
    std::atomic<bool> stop_{false};
    std::atomic<DWORD> targetPid_{0};
    std::atomic<unsigned long long> requestGeneration_{0};
    std::thread worker_;
    std::mutex workerMutex_;
    std::condition_variable workerCv_;

    std::mutex snapshotMutex_;
    ResolutionSnapshot pendingSnapshot_;
    ResolutionSnapshot currentSnapshot_;
    std::atomic<unsigned long long> publishedGeneration_{0};
    unsigned long long appliedGeneration_ = 0;
    ObsCaptureCache obsCache_;
};

ResolutionScalingFeature::ResolutionScalingFeature()
    : impl_(std::make_unique<Impl>())
{
}

ResolutionScalingFeature::~ResolutionScalingFeature() = default;

void ResolutionScalingFeature::setEnabled(bool value)
{
    enabled_ = value;
    impl_->SetEnabled(value);
}

void ResolutionScalingFeature::SetObsCaptureFallback(bool value)
{
    obsCaptureFallback_ = value;
    impl_->SetObsCaptureFallback(value);
}

void ResolutionScalingFeature::Init()
{
#if defined(FPSOVERLAY_UI_QA)
    if (!RunResolutionDetectionSelfTest())
        std::terminate();
#endif
    impl_->Start(enabled_, obsCaptureFallback_);
}

void ResolutionScalingFeature::Update(FeatureContext& context)
{
    impl_->UpdateTarget(context.gameProcessId);
}

void ResolutionScalingFeature::DrawOverlay(const FeatureContext& context)
{
    if (!enabled_ || !showOverlay_ || context.gameppLayout)
        return;

    const ResolutionSnapshot& snapshot = impl_->CurrentSnapshot();
    char value[96] = {};
    FormatCompactValue(snapshot, value, sizeof(value));
    ImGui::Spacing();
    ImGui::Separator();
    const ImVec4 color = snapshot.state == DetectionState::Active
        ? SettingsUi::Success()
        : (snapshot.scalerRunning ? SettingsUi::Accent()
                                  : SettingsUi::MutedColor());
    ImGui::TextColored(color, "超分  %s", value);
}

size_t ResolutionScalingFeature::GetInlineOverlayMetrics(
    const FeatureContext&, InlineOverlayMetric* output, size_t capacity) const
{
    if (!enabled_ || !showOverlay_ || !output || capacity == 0)
        return 0;

    const ResolutionSnapshot& snapshot = impl_->CurrentSnapshot();
    snprintf(output[0].label, sizeof(output[0].label), "%s", "超分");
    FormatCompactValue(snapshot, output[0].value, sizeof(output[0].value));
    if (snapshot.state == DetectionState::Active)
        output[0].tone = InlineMetricTone::Good;
    else if (snapshot.scalerRunning)
        output[0].tone = InlineMetricTone::Info;
    else
        output[0].tone = InlineMetricTone::Neutral;
    return 1;
}

bool ResolutionScalingFeature::DrawSettings(FeatureContext&)
{
    bool changed = false;
    bool featureEnabled = enabled_;
    if (SettingsUi::CheckboxRow("启用超分分辨率检测", &featureEnabled)) {
        setEnabled(featureEnabled);
        changed = true;
    }

    ImGui::BeginDisabled(!enabled_);
    changed |= SettingsUi::CheckboxRow("在 Overlay 显示分辨率对比", &showOverlay_);
    bool obsCaptureFallback = obsCaptureFallback_;
    if (SettingsUi::CheckboxRow("无游戏目标时读取 OBS 视频采集输入",
                        &obsCaptureFallback)) {
        SetObsCaptureFallback(obsCaptureFallback);
        changed = true;
    }
    ImGui::EndDisabled();

    const ResolutionSnapshot& snapshot = impl_->CurrentSnapshot();
    SettingsUi::Subsection("分辨率对比");
    SettingsUi::Status("检测状态", snapshot.status,
                       snapshot.state == DetectionState::Active);
    if (snapshot.sourceWidth > 0 && snapshot.sourceHeight > 0) {
        if (snapshot.sourceKind == SourceKind::ObsCaptureDevice)
            SettingsUi::Muted("超分输入：%d × %d（OBS 视频采集：%s）",
                              snapshot.sourceWidth, snapshot.sourceHeight,
                              snapshot.sourceName[0] ? snapshot.sourceName : "未命名设备");
        else
            SettingsUi::Muted("超分输入：%d × %d（真实游戏窗口估算）",
                              snapshot.sourceWidth, snapshot.sourceHeight);
    } else {
        SettingsUi::Muted("超分输入：N/A");
    }
    if (snapshot.outputWidth > 0 && snapshot.outputHeight > 0)
        SettingsUi::Muted("显示输出：%d × %d（显示器表面）",
                          snapshot.outputWidth, snapshot.outputHeight);
    else
        SettingsUi::Muted("显示输出：N/A");
    if (snapshot.scaleX > 0.0f && snapshot.scaleY > 0.0f)
        SettingsUi::Muted("横向倍率：%.2f×  纵向倍率：%.2f×",
                          snapshot.scaleX, snapshot.scaleY);

    SettingsUi::HelpItem("检测来源",
        "检测方式：优先读取真实游戏窗口；没有游戏目标且 OBS 正在运行时，"
        "读取 OBS 日志中最近仍存在的 DirectShow 视频采集设备分辨率。"
        "Lossless Scaling 只负责超分输出，不会被当作输入应用。");
    SettingsUi::HelpItem("输出分辨率说明",
        "显示输出是 Lossless Scaling 全屏窗口所在显示器的表面分辨率，"
        "因此在同一显示器上保持不变是正常现象。OBS 画布和推流输出分辨率不会被当作采集输入。");
    SettingsUi::HelpItem("精度限制",
        "限制：这是无注入的窗口级估算，无法读取 Lossless Scaling 内部纹理，"
        "也无法准确读取游戏内部 DLSS、FSR、XeSS 的渲染分辨率。"
        "OBS 同时存在多个视频采集设备时使用最近更新且未移除的一项。");
    return changed;
}

void ResolutionScalingFeature::Shutdown()
{
    impl_->Stop();
}
