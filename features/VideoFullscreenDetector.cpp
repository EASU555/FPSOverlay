#include "VideoFullscreenDetector.h"

#include <roapi.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>

#include <algorithm>
#include <chrono>
#include <string_view>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "windowsapp.lib")

namespace {
using namespace std::chrono_literals;
using namespace winrt::Windows::Media::Control;
using SessionManager = GlobalSystemMediaTransportControlsSessionManager;
using PlaybackStatus = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using PlaybackType = winrt::Windows::Media::MediaPlaybackType;

std::string LowerAscii(std::string value)
{
    for (char& c : value)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return value;
}

bool Includes(std::string_view text, std::string_view part)
{
    return !part.empty() && text.find(part) != std::string_view::npos;
}

struct MediaApp {
    const char* exe;
    const char* sessionId;
    bool browser = false;
};

constexpr MediaApp apps[] = {
    {"chrome.exe", "chrome", true}, {"msedge.exe", "msedge", true},
    {"firefox.exe", "firefox", true}, {"brave.exe", "brave", true},
    {"opera.exe", "opera", true}, {"vivaldi.exe", "vivaldi", true},
    {"browser.exe", "browser", true}, {"arc.exe", "arc.exe", true},
    {"vlc.exe", "vlc"}, {"mpv.exe", "mpv"}, {"mpvnet.exe", "mpv"},
    {"potplayermini64.exe", "potplayer"}, {"potplayermini.exe", "potplayer"},
    {"potplayer.exe", "potplayer"}, {"wmplayer.exe", "wmplayer"},
    {"mplayer.exe", "mplayer"}, {"kmplayer.exe", "kmplayer"},
    {"video.ui.exe", "zunevideo"}, {"microsoft.media.player.exe", "zunemusic"},
    {"mpc-hc64.exe", "mpc-hc"}, {"mpc-hc.exe", "mpc-hc"},
    {"mpc-be64.exe", "mpc-be"}, {"mpc-be.exe", "mpc-be"},
    {"iqiyiclient.exe", "iqiyi"}, {"qqlive.exe", "qqlive"},
    {"youkudesktop.exe", "youku"}, {"bili.exe", "bilibili"},
    {"bilibili.exe", "bilibili"}, {"哔哩哔哩.exe", "bilibili"}
};

const MediaApp* FindMediaApp(const std::string& exe)
{
    for (const auto& app : apps)
        if (exe == app.exe)
            return &app;
    return nullptr;
}

bool VideoTitle(std::string_view title)
{
    for (auto marker : {"youtube", "youtu.be", "bilibili", "netflix", "twitch",
                        "iqiyi", "youku", "vimeo", "disney+", "腾讯视频", "爱奇艺",
                        "优酷", "哔哩", "西瓜视频", "抖音", "虎牙直播", "斗鱼直播"})
        if (Includes(title, marker))
            return !Includes(title, "youtube music");
    return false;
}

enum class Signal { Unknown, Video, Paused, Other, Audio };
constexpr ULONGLONG staleMs = 1800;
struct PlaybackFilter {
    bool active = false;
    bool pending = false;
    ULONGLONG lastPlaying = 0;

    bool Update(Signal signal, ULONGLONG now)
    {
        if (now < lastPlaying || now - lastPlaying > staleMs)
            *this = {};
        if (signal == Signal::Video || signal == Signal::Audio) {
            // Require two audio-only samples. A confirmed OS video needs just one.
            active = active || pending || signal == Signal::Video;
            pending = true;
            lastPlaying = now;
        } else {
            pending = false;
            // Bridge a single lost audio scan (seeking, buffering, device switch).
            // An explicit pause, app switch or fullscreen exit never uses this grace.
            if (signal != Signal::Unknown || now - lastPlaying >= 750)
                active = false;
        }
        return active;
    }
};

bool MatchesSource(const MediaApp& app, const std::string& source)
{
    return Includes(source, app.sessionId) ||
           (std::string_view(app.sessionId) == "bilibili" && Includes(source, "哔哩")) ||
           (std::string_view(app.exe) == "msedge.exe" && Includes(source, "microsoftedge"));
}

// Browser audio is shared by tabs. Match the foreground tab to the session
// when the browser publishes a title, never store titles in logs or on disk.
Signal ReadMediaState(SessionManager& manager, const MediaApp& app,
                      const std::string& title)
{
    try {
        if (!manager) {
            auto request = SessionManager::RequestAsync();
            if (request.wait_for(250ms) != winrt::Windows::Foundation::AsyncStatus::Completed)
                return Signal::Unknown;
            manager = request.GetResults();
        }
        if (!manager)
            return Signal::Unknown;
        Signal result = Signal::Unknown;
        for (auto const& session : manager.GetSessions()) {
            const auto source = LowerAscii(winrt::to_string(session.SourceAppUserModelId()));
            if (!MatchesSource(app, source))
                continue;
            const auto info = session.GetPlaybackInfo();
            if (!info)
                continue;
            const auto status = info.PlaybackStatus();
            if (status == PlaybackStatus::Paused || status == PlaybackStatus::Stopped) {
                result = Signal::Paused;
                continue;
            }
            if (status != PlaybackStatus::Playing)
                continue;
            const auto type = info.PlaybackType();
            const bool video = type && type.Value() == PlaybackType::Video;
            if (app.browser) {
                bool sameTitle = false;
                auto meta = session.TryGetMediaPropertiesAsync();
                if (meta.wait_for(125ms) == winrt::Windows::Foundation::AsyncStatus::Completed) {
                    auto properties = meta.GetResults();
                    if (properties) {
                        const auto media = LowerAscii(winrt::to_string(properties.Title()));
                        sameTitle = Includes(title, media);
                        if (!media.empty() && !title.empty() && !sameTitle) {
                            result = Signal::Other;
                            continue;
                        }
                    }
                }
                if (!VideoTitle(title) && !(video && sameTitle)) {
                    result = Signal::Other;
                    continue;
                }
            } else if (type && type.Value() == PlaybackType::Music) {
                result = Signal::Other;
                continue;
            }
            return Signal::Video;
        }
        return result;
    } catch (const winrt::hresult_error&) {
        manager = nullptr;
        return Signal::Unknown;
    }
}

using ParentMap = std::unordered_map<DWORD, DWORD>;

bool IsChildOrSelf(DWORD child, DWORD target, const ParentMap& parents)
{
    for (int depth = 0; depth < 32 && child && target; ++depth) {
        if (child == target)
            return true;
        auto it = parents.find(child);
        if (it == parents.end() || it->second == child)
            break;
        child = it->second;
    }
    return false;
}

ParentMap ReadParents()
{
    ParentMap parents;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            parents[entry.th32ProcessID] = entry.th32ParentProcessID;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return parents;
}

// Only called for an eligible fullscreen window without a usable media session.
// Apps may route audio to a headset independently of the default endpoint.
bool MatchingAudio(DWORD target, bool& valid, ParentMap& parents, ULONGLONG& lastScan)
{
    winrt::com_ptr<IMMDeviceEnumerator> devices;
    winrt::com_ptr<IMMDeviceCollection> outputs;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(devices.put()))) ||
        FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, outputs.put())))
        return false;
    UINT count = 0;
    if (FAILED(outputs->GetCount(&count)))
        return false;
    std::vector<DWORD> active;
    for (UINT n = 0; n < count; ++n) {
        winrt::com_ptr<IMMDevice> device;
        winrt::com_ptr<IAudioSessionManager2> manager;
        winrt::com_ptr<IAudioSessionEnumerator> sessions;
        int size = 0;
        if (FAILED(outputs->Item(n, device.put())) ||
            FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL,
                                    nullptr, manager.put_void())) ||
            FAILED(manager->GetSessionEnumerator(sessions.put())) ||
            FAILED(sessions->GetCount(&size)))
            continue;
        valid = true;
        for (int i = 0; i < size; ++i) {
            winrt::com_ptr<IAudioSessionControl> control;
            AudioSessionState state = AudioSessionStateInactive;
            if (FAILED(sessions->GetSession(i, control.put())) ||
                FAILED(control->GetState(&state)) || state != AudioSessionStateActive)
                continue;
            const auto details = control.try_as<IAudioSessionControl2>();
            DWORD pid = 0;
            if (!details || FAILED(details->GetProcessId(&pid)) || !pid)
                continue;
            if (pid == target)
                return true;
            active.push_back(pid);
        }
    }
    if (active.empty())
        return false;
    const auto now = GetTickCount64();
    if (!lastScan || now - lastScan >= 1500) {
        parents = ReadParents();
        lastScan = now;
    }
    // Never attribute an ancestor's unrelated audio to the foreground app.
    for (auto pid : active)
        if (IsChildOrSelf(pid, target, parents))
            return true;
    return false;
}
} // namespace

VideoFullscreenDetector::~VideoFullscreenDetector()
{
    SetEnabled(false);
}

bool VideoFullscreenDetector::IsMediaApplication(const char* exeName)
{
    return exeName && FindMediaApp(LowerAscii(exeName)) != nullptr;
}

void VideoFullscreenDetector::SetEnabled(bool enabled)
{
    std::unique_lock lock(mutex_);
    if (enabled_ == enabled)
        return;
    enabled_ = enabled;
    if (enabled) {
        stopRequested_ = false;
        try {
            worker_ = std::thread(&VideoFullscreenDetector::WorkerMain, this);
        } catch (...) {
            enabled_ = false;
        }
        return;
    }
    stopRequested_ = true;
    window_ = nullptr;
    pid_ = 0;
    title_.clear();
    exe_.clear();
    ++generation_;
    sampleTick_ = 0;
    playing_ = audioSnapshotValid_ = false;
    reason_ = "disabled";
    lock.unlock();
    wakeCv_.notify_one();
    if (worker_.joinable())
        worker_.join();
}

bool VideoFullscreenDetector::IsVideoFullscreen(
    HWND window, DWORD pid, const char* exeName, bool fullscreen)
{
    std::string exe = window && pid && fullscreen && exeName ? LowerAscii(exeName) : "";
    const auto* app = FindMediaApp(exe);
    std::string title;
    if (!window || !pid || !fullscreen || !app) {
        window = nullptr;
        pid = 0;
        exe.clear();
    } else if (app->browser) {
        wchar_t text[768]{};
        GetWindowTextW(window, text, ARRAYSIZE(text));
        char utf8[3 * ARRAYSIZE(text)]{};
        if (WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, ARRAYSIZE(utf8), nullptr, nullptr))
            title = LowerAscii(utf8);
    }

    std::lock_guard lock(mutex_);
    if (!enabled_)
        return false;
    if (window_ != window || pid_ != pid || exe_ != exe || title_ != title) {
        window_ = window;
        pid_ = pid;
        exe_ = std::move(exe);
        title_ = std::move(title);
        ++generation_;
        playing_ = audioSnapshotValid_ = false;
        sampleTick_ = 0;
        reason_ = window ? "checking playback" : "no fullscreen media window";
        wakeCv_.notify_one();
    }
    return window && playing_ && GetTickCount64() - sampleTick_ < staleMs;
}

bool VideoFullscreenDetector::HasActivePlayback(DWORD pid) const
{
    std::lock_guard lock(mutex_);
    return pid && pid_ == pid && playing_ && GetTickCount64() - sampleTick_ < staleMs;
}

bool VideoFullscreenDetector::HasAudioSessionSnapshot() const
{
    std::lock_guard lock(mutex_);
    return audioSnapshotValid_ && GetTickCount64() - sampleTick_ < staleMs;
}

const char* VideoFullscreenDetector::Reason() const
{
    std::lock_guard lock(mutex_);
    return sampleTick_ && GetTickCount64() - sampleTick_ >= staleMs ? "stale playback" : reason_;
}

void VideoFullscreenDetector::WorkerMain()
{
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)))
        return;
    {
        SessionManager manager{nullptr};
        PlaybackFilter filter;
        ParentMap parents;
        ULONGLONG lastScan = 0;
        ULONGLONG observed = 0;
        std::unique_lock lock(mutex_);
        while (!stopRequested_) {
            wakeCv_.wait(lock, [this] { return stopRequested_ || window_; });
            if (stopRequested_)
                break;
            if (observed != generation_) {
                observed = generation_;
                filter = {};
                lastScan = 0;
            }
            const auto* app = FindMediaApp(exe_);
            const auto title = title_;
            const DWORD pid = pid_;
            lock.unlock();
            bool audioValid = false;
            Signal signal = app ? ReadMediaState(manager, *app, title) : Signal::Unknown;
            if (signal == Signal::Unknown && app && (!app->browser || VideoTitle(title)) &&
                MatchingAudio(pid, audioValid, parents, lastScan))
                signal = Signal::Audio;

            lock.lock();
            if (generation_ != observed)
                continue;
            sampleTick_ = GetTickCount64();
            audioSnapshotValid_ = audioValid;
            playing_ = filter.Update(signal, sampleTick_);
            reason_ = signal == Signal::Paused ? "media paused" :
                      signal == Signal::Other ? "other media or tab" :
                      signal == Signal::Video ? "system media playback" :
                      signal == Signal::Audio ? (playing_ ? "confirmed player audio" : "checking audio") :
                      playing_ ? "brief playback gap" : "no confirmed video";
            wakeCv_.wait_for(lock, 350ms, [this, observed] {
                return stopRequested_ || generation_ != observed;
            });
        }
    }
    RoUninitialize();
}

#if defined(FPSOVERLAY_UI_QA)
bool VideoFullscreenDetector::RunSelfTests()
{
    const ParentMap parents{{500, 400}, {400, 300}, {300, 200}, {601, 602}, {602, 601}};
    if (!IsChildOrSelf(500, 300, parents) || IsChildOrSelf(300, 500, parents) ||
        IsChildOrSelf(601, 300, parents) || !IsMediaApplication("哔哩哔哩.exe") ||
        !IsMediaApplication("PotPlayerMini64.exe") || IsMediaApplication("game.exe") ||
        !VideoTitle("哔哩哔哩 - 视频") || VideoTitle("youtube music") ||
        VideoTitle("video editor") || !MatchesSource(*FindMediaApp("msedge.exe"), "microsoftedge"))
        return false;
    PlaybackFilter f;
    return !f.Update(Signal::Audio, 2000) && f.Update(Signal::Audio, 2350) &&
           f.Update(Signal::Unknown, 2700) && f.Update(Signal::Audio, 3050) &&
           !f.Update(Signal::Paused, 3400) && f.Update(Signal::Video, 3750) &&
           !f.Update(Signal::Other, 4100) && f.Update(Signal::Video, 4450) &&
           !f.Update(Signal::Unknown, 5250) && !f.Update(Signal::Audio, 5600) &&
           !f.Update(Signal::Audio, 9000);
}
#endif
