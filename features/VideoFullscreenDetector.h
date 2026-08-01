#pragma once

#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Background-only media hint used by the desktop visibility policy. It never
// queries hardware and the render loop only consumes the last completed scan.
class VideoFullscreenDetector final {
public:
    VideoFullscreenDetector() = default;
    ~VideoFullscreenDetector();

    VideoFullscreenDetector(const VideoFullscreenDetector&) = delete;
    VideoFullscreenDetector& operator=(const VideoFullscreenDetector&) = delete;

    void SetEnabled(bool enabled);

    bool IsVideoFullscreen(HWND window, DWORD pid, const char* exeName,
                           const char* title, const char* className,
                           bool fullscreen) const;
    bool HasAudioSessionSnapshot() const;

private:
    void WorkerMain();
    static bool CollectActiveAudioProcesses(std::vector<std::string>& output);

    mutable std::mutex mutex_;
    std::condition_variable wakeCv_;
    std::thread worker_;
    bool enabled_ = false;
    bool stopRequested_ = false;
    bool audioSnapshotValid_ = false;
    std::vector<std::string> activeAudioProcessNames_;
};

