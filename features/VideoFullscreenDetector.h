#pragma once

#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

// The UI submits only the current fullscreen candidate. COM and process
// enumeration stay on the worker. Results belong to one window generation.
class VideoFullscreenDetector final {
public:
    VideoFullscreenDetector() = default;
    ~VideoFullscreenDetector();
    VideoFullscreenDetector(const VideoFullscreenDetector&) = delete;
    VideoFullscreenDetector& operator=(const VideoFullscreenDetector&) = delete;

    void SetEnabled(bool enabled);
    static bool IsMediaApplication(const char* exeName);
    bool IsVideoFullscreen(HWND window, DWORD pid, const char* exeName, bool fullscreen);
    bool HasActivePlayback(DWORD pid) const;
    bool HasAudioSessionSnapshot() const;
    const char* Reason() const;
#if defined(FPSOVERLAY_UI_QA)
    static bool RunSelfTests();
#endif

private:
    void WorkerMain();
    mutable std::mutex mutex_;
    std::condition_variable wakeCv_;
    std::thread worker_;
    bool enabled_ = false;
    bool stopRequested_ = false;
    HWND window_ = nullptr;
    DWORD pid_ = 0;
    std::string exe_;
    std::string title_;
    ULONGLONG generation_ = 0;
    ULONGLONG sampleTick_ = 0;
    bool audioSnapshotValid_ = false;
    bool playing_ = false;
    const char* reason_ = "no fullscreen media window";
};
