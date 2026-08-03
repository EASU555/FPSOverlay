#include "ResolutionScalingFeature.h"

#include <windows.h>
#include <dwmapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <exception>
#include <mutex>
#include <thread>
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

struct ResolutionSnapshot {
    DetectionState state = DetectionState::Waiting;
    DWORD targetPid = 0;
    bool scalerRunning = false;
    bool scalerActive = false;
    int sourceWidth = 0;
    int sourceHeight = 0;
    int outputWidth = 0;
    int outputHeight = 0;
    float scaleX = 0.0f;
    float scaleY = 0.0f;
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

std::vector<DWORD> FindLosslessScalingProcesses()
{
    std::vector<DWORD> processes;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return processes;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"LosslessScaling.exe") == 0)
                processes.push_back(entry.th32ProcessID);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return processes;
}

bool ContainsPid(const std::vector<DWORD>& pids, DWORD pid)
{
    return std::find(pids.begin(), pids.end(), pid) != pids.end();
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

ResolutionSnapshot DetectResolution(DWORD targetPid)
{
    ResolutionSnapshot result;
    result.targetPid = targetPid;

    const std::vector<DWORD> scalerPids = FindLosslessScalingProcesses();
    result.scalerRunning = !scalerPids.empty();

    HWND scalerWindow = nullptr;
    result.scalerActive = FindActiveScalerWindow(
        scalerPids, scalerWindow, result.outputWidth, result.outputHeight);

    if (!result.scalerRunning) {
        result.state = targetPid == 0
            ? DetectionState::Waiting : DetectionState::ScalerNotRunning;
        snprintf(result.status, sizeof(result.status), "%s",
                 targetPid == 0 ? "等待游戏与 Lossless Scaling" :
                                  "Lossless Scaling 未运行");
        return result;
    }

    if (!result.scalerActive) {
        result.state = DetectionState::ScalerReady;
        snprintf(result.status, sizeof(result.status), "%s",
                 targetPid == 0 ? "Lossless Scaling 已打开，等待游戏" :
                                  "Lossless Scaling 已打开，等待开始缩放");
        return result;
    }

    HWND sourceWindow = nullptr;
    if (targetPid == 0 || ContainsPid(scalerPids, targetPid) || !FindSourceWindow(
                              targetPid, sourceWindow,
                              result.sourceWidth, result.sourceHeight)) {
        result.state = DetectionState::ActiveSourceUnavailable;
        snprintf(result.status, sizeof(result.status), "%s",
                 ContainsPid(scalerPids, targetPid)
                     ? "检测到 Lossless Scaling 输出，等待真实游戏目标"
                     : "检测到 Lossless Scaling 输出，源游戏窗口不可用");
        return result;
    }

    result.scaleX = static_cast<float>(result.outputWidth) /
                    static_cast<float>(result.sourceWidth);
    result.scaleY = static_cast<float>(result.outputHeight) /
                    static_cast<float>(result.sourceHeight);
    result.state = DetectionState::Active;
    snprintf(result.status, sizeof(result.status), "Lossless Scaling 输出中");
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
        snprintf(output, capacity, "%s", "等待启动");
        break;
    case DetectionState::ScalerNotRunning:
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
    return CoversMonitor(fullscreen, monitor) &&
           CoversMonitor(nearFullscreen, monitor) &&
           !CoversMonitor(workArea, monitor);
}
#endif

} // namespace

class ResolutionScalingFeature::Impl {
public:
    ~Impl() { Stop(); }

    void Start(bool enabled)
    {
        enabled_.store(enabled, std::memory_order_relaxed);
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
                Publish(DetectResolution(targetPid_.load(std::memory_order_acquire)));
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

void ResolutionScalingFeature::Init()
{
#if defined(FPSOVERLAY_UI_QA)
    if (!RunResolutionDetectionSelfTest())
        std::terminate();
#endif
    impl_->Start(enabled_);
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
        ? ImVec4(.42f, .90f, .72f, 1.0f)
        : (snapshot.scalerRunning ? ImVec4(.48f, .78f, 1.0f, 1.0f)
                                  : ImVec4(.55f, .55f, .60f, 1.0f));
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
    if (ImGui::Checkbox("启用超分分辨率检测", &featureEnabled)) {
        setEnabled(featureEnabled);
        changed = true;
    }

    ImGui::BeginDisabled(!enabled_);
    changed |= ImGui::Checkbox("在 Overlay 显示分辨率对比", &showOverlay_);
    ImGui::EndDisabled();

    const ResolutionSnapshot& snapshot = impl_->CurrentSnapshot();
    SettingsUi::Status("检测状态", snapshot.status,
                       snapshot.state == DetectionState::Active);
    if (snapshot.sourceWidth > 0 && snapshot.sourceHeight > 0)
        SettingsUi::Muted("源游戏窗口：%d × %d（超分前窗口估算）",
                          snapshot.sourceWidth, snapshot.sourceHeight);
    else
        SettingsUi::Muted("源游戏窗口：N/A");
    if (snapshot.outputWidth > 0 && snapshot.outputHeight > 0)
        SettingsUi::Muted("超分输出：%d × %d",
                          snapshot.outputWidth, snapshot.outputHeight);
    else
        SettingsUi::Muted("超分输出：N/A");
    if (snapshot.scaleX > 0.0f && snapshot.scaleY > 0.0f)
        SettingsUi::Muted("横向倍率：%.2f×  纵向倍率：%.2f×",
                          snapshot.scaleX, snapshot.scaleY);

    SettingsUi::MutedWrapped(
        "检测方式：后台读取游戏窗口客户区与 Lossless Scaling 全屏输出显示器，"
        "每秒更新一次。软件仅打开但未开始缩放时会显示“等待启动”。");
    SettingsUi::MutedWrapped(
        "限制：这是无注入的窗口级估算，无法读取 Lossless Scaling 内部纹理，"
        "也无法准确读取游戏内部 DLSS、FSR、XeSS 的渲染分辨率。");
    return changed;
}

void ResolutionScalingFeature::Shutdown()
{
    impl_->Stop();
}
