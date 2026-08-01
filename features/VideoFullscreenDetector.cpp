#include "VideoFullscreenDetector.h"

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <psapi.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <utility>

namespace {

template <typename T>
void ReleaseCom(T*& value)
{
    if (value) {
        value->Release();
        value = nullptr;
    }
}

std::string LowerAscii(const char* value)
{
    std::string result = value ? value : "";
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return result;
}

std::string BaseName(const std::string& path)
{
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool Contains(const std::string& value, const char* token)
{
    return token && value.find(token) != std::string::npos;
}

bool IsKnownBrowser(const std::string& exe)
{
    return exe == "chrome.exe" || exe == "msedge.exe" ||
           exe == "firefox.exe" || exe == "brave.exe" ||
           exe == "opera.exe" || exe == "vivaldi.exe";
}

bool IsKnownVideoPlayer(const std::string& exe)
{
    return exe == "vlc.exe" || exe == "mpv.exe" ||
           exe == "potplayer.exe" || exe == "wmplayer.exe" ||
           exe == "mplayer.exe" || exe == "kmplayer.exe" ||
           exe == "video.ui.exe";
}

bool IsMediaProcess(const std::string& exe)
{
    return IsKnownBrowser(exe) || IsKnownVideoPlayer(exe);
}

bool HasVideoMarker(const char* title, const char* className)
{
    const std::string titleText = LowerAscii(title);
    const std::string classText = LowerAscii(className);
    const std::string combined = titleText + " " + classText;
    static const char* const markers[] = {
        "youtube", "youtu.be", "bilibili", "netflix", "twitch",
        "iqiyi", "youku", "video", "movie", "vlc", "potplayer",
        "mpv", "wmplayer", "media player", "full screen"
    };
    for (const char* marker : markers) {
        if (Contains(combined, marker))
            return true;
    }
    return false;
}

bool GetProcessName(DWORD pid, std::string& output)
{
    output.clear();
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;

    char path[MAX_PATH * 4] = {};
    DWORD length = static_cast<DWORD>(sizeof(path));
    const BOOL ok = QueryFullProcessImageNameA(process, 0, path, &length);
    CloseHandle(process);
    if (!ok || length == 0)
        return false;

    const std::string processName = BaseName(std::string(path, length));
    output = LowerAscii(processName.c_str());
    return !output.empty();
}

} // namespace

VideoFullscreenDetector::~VideoFullscreenDetector()
{
    SetEnabled(false);
}

void VideoFullscreenDetector::SetEnabled(bool enabled)
{
    if (enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (enabled_)
            return;
        enabled_ = true;
        stopRequested_ = false;
        audioSnapshotValid_ = false;
        activeAudioProcessNames_.clear();
        try {
            worker_ = std::thread(&VideoFullscreenDetector::WorkerMain, this);
        } catch (...) {
            enabled_ = false;
        }
        return;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        enabled_ = false;
        stopRequested_ = true;
    }
    wakeCv_.notify_all();
    if (worker_.joinable())
        worker_.join();

    std::lock_guard<std::mutex> lock(mutex_);
    stopRequested_ = false;
    audioSnapshotValid_ = false;
    activeAudioProcessNames_.clear();
}

bool VideoFullscreenDetector::IsVideoFullscreen(
    HWND window, DWORD pid, const char* exeName, const char* title,
    const char* className, bool fullscreen) const
{
    if (!window || pid == 0 || !fullscreen)
        return false;

    const std::string exe = LowerAscii(BaseName(exeName ? exeName : "").c_str());
    if (!IsMediaProcess(exe))
        return false;

    const bool titleSuggestsVideo = HasVideoMarker(title, className);
    bool matchingAudio = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const std::string& activeExe : activeAudioProcessNames_) {
            if (activeExe == exe) {
                matchingAudio = true;
                break;
            }
        }
    }

    // A standalone player is a strong enough identity. Browsers require an
    // active matching audio session or a recognizable video page title so a
    // normal browser fullscreen remains visible whenever detection is unsure.
    if (IsKnownVideoPlayer(exe))
        return matchingAudio || titleSuggestsVideo;
    return titleSuggestsVideo && (matchingAudio || HasAudioSessionSnapshot());
}

bool VideoFullscreenDetector::HasAudioSessionSnapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return audioSnapshotValid_;
}

void VideoFullscreenDetector::WorkerMain()
{
    const HRESULT initResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comReady = SUCCEEDED(initResult);

    for (;;) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (wakeCv_.wait_for(lock, std::chrono::seconds(1), [this]() {
                    return stopRequested_;
                })) {
                break;
            }
        }

        std::vector<std::string> activeNames;
        const bool scanOk = comReady && CollectActiveAudioProcesses(activeNames);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopRequested_)
                break;
            activeAudioProcessNames_ = std::move(activeNames);
            audioSnapshotValid_ = scanOk;
        }
    }

    if (comReady)
        CoUninitialize();
}

bool VideoFullscreenDetector::CollectActiveAudioProcesses(
    std::vector<std::string>& output)
{
    output.clear();

    IMMDeviceEnumerator* deviceEnumerator = nullptr;
    IMMDevice* device = nullptr;
    IAudioSessionManager2* sessionManager = nullptr;
    IAudioSessionEnumerator* sessionEnumerator = nullptr;
    bool ok = false;

    do {
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            __uuidof(IMMDeviceEnumerator),
            reinterpret_cast<void**>(&deviceEnumerator));
        if (FAILED(hr))
            break;
        hr = deviceEnumerator->GetDefaultAudioEndpoint(
            eRender, eMultimedia, &device);
        if (FAILED(hr))
            break;
        hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
                              nullptr, reinterpret_cast<void**>(&sessionManager));
        if (FAILED(hr))
            break;
        hr = sessionManager->GetSessionEnumerator(&sessionEnumerator);
        if (FAILED(hr))
            break;

        int count = 0;
        if (FAILED(sessionEnumerator->GetCount(&count)))
            break;
        for (int i = 0; i < count; ++i) {
            IAudioSessionControl* control = nullptr;
            IAudioSessionControl2* control2 = nullptr;
            if (FAILED(sessionEnumerator->GetSession(i, &control)) || !control)
                continue;

            AudioSessionState state = AudioSessionStateInactive;
            DWORD pid = 0;
            if (SUCCEEDED(control->GetState(&state)) &&
                state == AudioSessionStateActive &&
                SUCCEEDED(control->QueryInterface(
                    __uuidof(IAudioSessionControl2),
                    reinterpret_cast<void**>(&control2))) &&
                SUCCEEDED(control2->GetProcessId(&pid)) && pid != 0) {
                std::string exe;
                if (GetProcessName(pid, exe) && IsMediaProcess(exe) &&
                    std::find(output.begin(), output.end(), exe) == output.end()) {
                    output.push_back(std::move(exe));
                }
            }
            ReleaseCom(control2);
            ReleaseCom(control);
        }
        ok = true;
    } while (false);

    ReleaseCom(sessionEnumerator);
    ReleaseCom(sessionManager);
    ReleaseCom(device);
    ReleaseCom(deviceEnumerator);
    return ok;
}
