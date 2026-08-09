#include "VideoFullscreenDetector.h"

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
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

bool IsBilibiliProcess(const std::string& exe)
{
    return exe == "bilibili.exe" || exe == "bili.exe" ||
           Contains(exe, "bilibili") || Contains(exe, "哔哩");
}

bool IsMediaProcess(const std::string& exe)
{
    return IsKnownBrowser(exe) || IsKnownVideoPlayer(exe) ||
           IsBilibiliProcess(exe);
}

bool HasVideoMarker(const char* title, const char* className)
{
    const std::string titleText = LowerAscii(title);
    const std::string classText = LowerAscii(className);
    const std::string combined = titleText + " " + classText;
    static const char* const markers[] = {
        "youtube", "youtu.be", "bilibili", "netflix", "twitch",
        "iqiyi", "youku", "video", "movie", "vlc", "potplayer",
        "mpv", "wmplayer", "media player", "full screen", "哔哩"
    };
    for (const char* marker : markers) {
        if (Contains(combined, marker))
            return true;
    }
    return false;
}

using ProcessParentMap = std::unordered_map<DWORD, DWORD>;

bool BuildProcessParentMap(ProcessParentMap& parents)
{
    parents.clear();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    bool ok = Process32FirstW(snapshot, &entry) != FALSE;
    while (ok) {
        parents[entry.th32ProcessID] = entry.th32ParentProcessID;
        ok = Process32NextW(snapshot, &entry) != FALSE;
    }
    CloseHandle(snapshot);
    return true;
}

bool IsAncestorOrSelf(DWORD child, DWORD ancestor,
                      const ProcessParentMap& parents)
{
    if (child == 0 || ancestor == 0)
        return false;
    std::unordered_set<DWORD> visited;
    DWORD current = child;
    for (size_t depth = 0; depth < 64 && current != 0; ++depth) {
        if (current == ancestor)
            return true;
        if (!visited.insert(current).second)
            break;
        const auto it = parents.find(current);
        if (it == parents.end() || it->second == current)
            break;
        current = it->second;
    }
    return false;
}

bool IsProcessTreeRelated(DWORD first, DWORD second,
                          const ProcessParentMap& parents)
{
    return first == second ||
           IsAncestorOrSelf(first, second, parents) ||
           IsAncestorOrSelf(second, first, parents);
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
        activeAudioProcessIds_.clear();
        processParents_.clear();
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
    activeAudioProcessIds_.clear();
    processParents_.clear();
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
    const bool matchingAudio = HasMatchingAudioSession(pid);

    // Process identity alone means only that the client is open. Require an
    // active audio session from the foreground process or one of its children
    // before considering a fullscreen window to be video playback.
    if (!matchingAudio)
        return false;

    // Bilibili's client may use a localized executable name and a child
    // renderer for audio. Its identity plus active playback is sufficient;
    // the fullscreen argument still keeps ordinary windowed playback visible.
    if (IsBilibiliProcess(exe))
        return true;

    // Standalone players are similarly identified by their process, while
    // browsers additionally require a video-like title to avoid hiding a
    // fullscreen browser playing only music or showing a normal page.
    if (IsKnownVideoPlayer(exe))
        return true;
    return titleSuggestsVideo;
}

bool VideoFullscreenDetector::HasActivePlayback(DWORD pid) const
{
    return pid != 0 && HasMatchingAudioSession(pid);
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
    ProcessParentMap cachedProcessParents;
    ULONGLONG lastProcessScanTick = 0;

    for (;;) {
        std::vector<DWORD> activePids;
        const bool scanOk = comReady && CollectActiveAudioProcesses(activePids);
        const ULONGLONG now = GetTickCount64();
        bool processParentsUpdated = false;
        if (lastProcessScanTick == 0 || now < lastProcessScanTick ||
            now - lastProcessScanTick >= 2000ULL) {
            ProcessParentMap refreshedParents;
            if (BuildProcessParentMap(refreshedParents)) {
                cachedProcessParents = std::move(refreshedParents);
                processParentsUpdated = true;
            }
            lastProcessScanTick = now;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopRequested_)
                break;
            activeAudioProcessIds_ = std::move(activePids);
            if (processParentsUpdated)
                processParents_ = cachedProcessParents;
            audioSnapshotValid_ = scanOk;
        }

        std::unique_lock<std::mutex> lock(mutex_);
        if (wakeCv_.wait_for(lock, std::chrono::milliseconds(1000), [this]() {
                return stopRequested_;
            })) {
            break;
        }
    }

    if (comReady)
        CoUninitialize();
}

bool VideoFullscreenDetector::CollectActiveAudioProcesses(
    std::vector<DWORD>& output)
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
                if (std::find(output.begin(), output.end(), pid) == output.end())
                    output.push_back(pid);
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

bool VideoFullscreenDetector::HasMatchingAudioSession(DWORD pid) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (activeAudioProcessIds_.empty())
        return false;

    const bool haveParents = !processParents_.empty();
    for (DWORD activePid : activeAudioProcessIds_) {
        if (activePid == pid)
            return true;
        if (haveParents && IsProcessTreeRelated(pid, activePid, processParents_))
            return true;
    }
    return false;
}
