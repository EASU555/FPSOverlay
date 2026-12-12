// FPS Overlay — Lightweight DirectX 11 + ImGui performance monitor
//
// Features:
//   - Real game FPS via ETW (Event Tracing for Windows)
//     Supports: DirectX 9/10/11/12, Vulkan, OpenGL via DXGI + DxgKrnl providers
//   - GPU usage & temperature via LibreHardwareMonitor (supports NVIDIA, AMD, Intel)
//   - CPU / RAM monitoring
//   - Hardware names (CPU model, GPU model)
//   - Custom hotkey binding
//   - System tray integration
//
// Requires: run as Administrator for game FPS capture (ETW needs it)

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dwmapi.h>
#include "GlassBackdrop.h"
#include <d3d11.h>
#include <dxgi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <sddl.h>
#include <evntrace.h>
#include <evntcons.h>
#include <psapi.h>
#include <wbemidl.h>
#include <comdef.h>
#include <wincodec.h>
#include <tlhelp32.h>
#include <pdh.h>
#include <powrprof.h>
#include <iphlpapi.h>
#include <taskschd.h>
#include <chrono>
#include <cstdio>
#include <share.h>
#include <cstdarg>
#include <cctype>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <ctime>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#include <array>
#include <map>
#include <memory>
#include <new>
#include <algorithm>
#include <utility>
#include <fstream>
#include <filesystem>
#include <functional>
#include <string>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "PowrProf.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "shell32.lib")

// Note: Link with -lwbemuuid -lole32 -loleaut32 for WMI support
// Note: Link with lhwm-cpp-wrapper.lib and mscoree.lib for LibreHardwareMonitor support

#include "imgui.h"
#include "imgui_internal.h"
#include "lhwm-cpp-wrapper.h"
#include <tuple>
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "../features/FeatureRegistry.h"
#include "../features/GameSessionReportFeature.h"
#include "../features/LaptopPowerFeature.h"
#include "../features/SettingsUi.h"
#include "../features/VideoFullscreenDetector.h"
#include "HeadlessQa.h"
#include "MonotonicClock.h"
#include "telemetry/FrameTelemetryCoordinator.h"
#include "Win32Support.h"

// ═══════════════════════════════════════════════════════════════════════════
// Constants & safety defines
// ═══════════════════════════════════════════════════════════════════════════
#define WM_TRAYICON   (WM_USER + 1)
#define WM_APP_TRAY_COMMAND (WM_APP + 10)
#define WM_APP_TRAY_TOOLTIP (WM_APP + 11)
#define WM_APP_TRAY_RESTORE (WM_APP + 12)
#define WM_APP_TRAY_RECOVERY_STATUS (WM_APP + 13)
#define IDM_SETTINGS  1001
#define IDM_EXIT      1002
#define IDM_SHOW      1003
#define IDM_HIDE      1004
#define IDM_RESET_POS 1006
#define IDM_DESKTOP_ONLY 1007
#define IDM_POWER_SHOW_SYSTEM 1010
#define IDM_POWER_SHOW_KNOWN 1011
#define IDM_POWER_SHOW_BATTERY 1012
#define IDM_POWER_ALLOW_ESTIMATE 1013
#define IDM_RESCAN_SENSORS 1014
#define IDM_COPY_DIAGNOSTIC_SUMMARY 1015
#define IDM_RESTORE_OVERLAY 1016

#include "version.h"

// Current delivered build identifier. Kept as APP_VERSION so existing config,
// diagnostics and UI call sites remain backward-compatible.
#define APP_VERSION VER_DISPLAY_STRING

// Settings window defaults. Width and height are both freely resizable.
static const int kConfigDlgOuterW = 1120;
static const int kConfigDlgOuterH = 760;
static const int kConfigDlgMinOuterW = 720;
static const int kConfigDlgMinOuterH = 520;

// PawnIO installer resource ID (embedded executable)
#define IDR_PAWNIO_SETUP 101
#define IDR_GITHUB_ICON  102
#define IDR_KOFI_ICON    103

#ifndef PROCESS_TRACE_MODE_EVENT_RECORD
#define PROCESS_TRACE_MODE_EVENT_RECORD 0x10000000
#endif
#ifndef PROCESS_TRACE_MODE_REAL_TIME
#define PROCESS_TRACE_MODE_REAL_TIME    0x00000100
#endif
#ifndef EVENT_CONTROL_CODE_ENABLE_PROVIDER
#define EVENT_CONTROL_CODE_ENABLE_PROVIDER 1
#endif
#ifndef TRACE_LEVEL_INFORMATION
#define TRACE_LEVEL_INFORMATION 4
#endif

// Microsoft-Windows-DXGI provider  {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9}
static const GUID DXGI_PROVIDER =
    { 0xCA11C036, 0x0102, 0x4A2D, { 0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9 } };

// Microsoft-Windows-D3D9 provider  {783ACA0A-790E-4D7F-8451-AA850511C6B9}
static const GUID D3D9_PROVIDER =
    { 0x783ACA0A, 0x790E, 0x4D7F, { 0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9 } };

// Microsoft-Windows-DxgKrnl provider  {802EC45A-1E99-4B83-9920-87C98277BA9D}
// This captures presents at the kernel level for ALL graphics APIs: DX9/10/11/12, Vulkan, OpenGL
static const GUID DXGKRNL_PROVIDER =
    { 0x802EC45A, 0x1E99, 0x4B83, { 0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D } };

// DxgKrnl keywords for Present tracking
static const ULONGLONG DXGKRNL_KEYWORD_PRESENT = 0x8000000;  // Present keyword
static const ULONGLONG DXGKRNL_KEYWORD_BASE    = 0x1;        // Base keyword

// DxgKrnl event IDs for present tracking
static const USHORT DXGKRNL_EVENT_PRESENT_INFO = 0x00B8;  // Present::Info (184)
static const USHORT DXGKRNL_EVENT_FLIP_INFO    = 0x00A8;  // Flip::Info (168)
static const USHORT DXGKRNL_EVENT_BLIT_INFO    = 0x00A6;  // Blit::Info (166)

#if defined(FPSOVERLAY_UI_QA)
static const char* ETW_SESSION_NAME = "FPSOverlay_UiQa_ETW";
#else
static const char* ETW_SESSION_NAME = "FPSOverlay_ETW";
#endif

// ═══════════════════════════════════════════════════════════════════════════
// Configuration
// ═══════════════════════════════════════════════════════════════════════════
// Layout: 0 = vertical stack, 1 = horizontal compact, 2 = Steam-style performance bar, 3 = Game++-style segmented bar
#define LAYOUT_VERTICAL   0
#define LAYOUT_HORIZONTAL 1
#define LAYOUT_STEAM      2
#define LAYOUT_GAMEPP     3

// Overlay corner / edge (work-area relative). Legacy INI 0..3 remapped on load via positionVer.
#define POS_TOP_LEFT       0
#define POS_TOP_CENTER     1
#define POS_TOP_RIGHT      2
#define POS_BOTTOM_LEFT    3
#define POS_BOTTOM_CENTER  4
#define POS_BOTTOM_RIGHT   5

#define TIME_FORMAT_24H    0
#define TIME_FORMAT_12H    1

#define FREQ_PATH_MAX   260
#define FREQ_SPARK_LEN  48
#define POWER_PATH_MAX  512
#define GAME_EXCLUSION_LIST_MAX 2048
#define GAME_EXCLUSION_ITEM_MAX 260
#define GAME_EXCLUSION_MAX_ITEMS 32

struct OverlayConfig {
    bool showFPS  = true;
    bool useAverageFPS = true; // show the rolling 60-second average in the FPS slot
    bool customFpsColors = false;
    int  fpsWarningThreshold = 30;
    int  fpsGoodThreshold = 60;
    bool showCpuUsage = true;
    bool showCpuTemp = true;
    bool showGpuUsage = true;
    bool showGpuTemp = true;
    bool showVRAMPercent = true;
    bool showVRAMUsage = true; // used / total
    bool showRAMPercent = true;
    bool showRAMUsage = true;  // used / total
    bool showNetworkDownload = false;
    bool showNetworkUpload = false;
    bool showProcessName = true; // tracked game / process label (all layouts)
    bool showTime = false;
    int  timeFormat = TIME_FORMAT_24H; // TIME_FORMAT_24H or TIME_FORMAT_12H
    bool timeShowSeconds = true;
    int  layoutStyle = LAYOUT_VERTICAL;
    bool useFahrenheit = false; // false = Celsius, true = Fahrenheit
    bool autoStart = true;    // skip config window and start overlay immediately
    bool startWithWindows = false; // launch elevated through Task Scheduler at logon
    int  position = POS_TOP_LEFT; // POS_* constants
    int  opacity  = 85;       // 30..100 % overlay background (all layouts)
    bool overlayGlass = true;
    int overlayBlurStrength = 100;
    int overlayTransparency = GlassBackdrop::LegacyTransparency(85);
    bool settingsGlass = true;
    int  overlayColorScheme = SettingsUi::DefaultOverlayScheme;
    int  toggleKey = VK_INSERT;
    int  exitKey   = VK_END;
    int  layoutSwitchKey = VK_F9;
    float customX = -1.0f;    // custom position (-1 = use corner preset)
    float customY = -1.0f;
    int  selectedGpu = 0;     // selected GPU index (0 = first GPU)
    int  overlayScale = 100;  // 50..200 % UI scale for all layouts
    bool showCpuPower = false;
    bool showGpuPower = false;
    bool showCpuFan = true;
    bool showGpuFan = true;
    bool showSystemFan = true;
    bool showCpuFreq = true;
    bool showGpuCoreFreq = true;
    bool showGpuMemTemp = true;
    bool showDiskTemp = false;
    bool showMemoryTemp = false;
    char cpuFreqPath[FREQ_PATH_MAX] = "";
    char gpuCoreFreqPath[FREQ_PATH_MAX] = "";
    char acInputPowerPath[POWER_PATH_MAX] = "";
    char totalSystemPowerPath[POWER_PATH_MAX] = "";
    int  gameppFontPreset = 2;     // 0=480, 1=720, 2=1080, 3=2K, 4=4K
    int  refreshMs = 1000;         // Metrics refresh interval
    bool monitorSnap = true;       // Snap dragged overlay near work-area edges
    bool desktopOnlyMode = false;  // Hide temporarily while a foreground app fills its monitor
    bool videoFullscreenDetectionEnabled = false; // Hide video fullscreen, keep ordinary fullscreen visible
    int frameDataSourceMode = 0; // 0=Legacy ETW, 1=PresentMon experimental, 2=shadow comparison
    char gameRecognitionExcludedApps[GAME_EXCLUSION_LIST_MAX] = "LosslessScaling.exe";
};

// ═══════════════════════════════════════════════════════════════════════════
// GPU list (for multi-GPU support via LHWM)
// ═══════════════════════════════════════════════════════════════════════════
#define MAX_GPUS 8

struct GpuInfo {
    char name[256];
    std::string tempPath;      // LHWM sensor path for temperature
    std::string loadPath;      // LHWM sensor path for GPU load
    int         loadPathPri  = -1; // higher = better match: 2=exact "GPU Core", 1=contains "GPU Core", 0=fallback
    std::string vramUsedPath;  // LHWM sensor path for VRAM used
    std::string vramTotalPath; // LHWM sensor path for VRAM total
    int         vramTotalPri = -1; // higher = better match (see VramTotalSensorPriority)
    std::string powerPath;         // LHWM sensor path for GPU power (Watts)
    std::string fanPath;           // LHWM sensor path for GPU fan speed (RPM)
    int         fanPathPri   = -1; // higher = better match (see GpuFanSensorPriority)
    bool        fanIsPercent = false; // true when path is a Control (%) sensor
    std::string memTempPath;       // GPU memory junction temperature
    std::vector<std::pair<std::string, std::string>> coreClockOpts; // display name, path
};
static GpuInfo g_gpuList[MAX_GPUS];
static int g_gpuCount = 0;

// Helper to convert Celsius to Fahrenheit
inline float ToDisplayTemp(float celsius, bool useFahrenheit) {
    return useFahrenheit ? (celsius * 9.0f / 5.0f + 32.0f) : celsius;
}

// Temperature thresholds (in Celsius) - adjust for F display comparison
inline float GetHighTempThreshold(bool useFahrenheit) { return useFahrenheit ? 185.0f : 85.0f; }
inline float GetMedTempThreshold(bool useFahrenheit) { return useFahrenheit ? 158.0f : 70.0f; }

static void FormatOverlayTime(const OverlayConfig& cfg, char* out, size_t outLen)
{
    if (!out || outLen == 0) return;
    out[0] = '\0';

    SYSTEMTIME st;
    GetLocalTime(&st);

    if (cfg.timeFormat == TIME_FORMAT_12H) {
        int h = (int)st.wHour % 12;
        if (h == 0) h = 12;
        const char* ampm = (st.wHour < 12) ? "AM" : "PM";
        if (cfg.timeShowSeconds)
            snprintf(out, outLen, "%d:%02u:%02u %s", h, st.wMinute, st.wSecond, ampm);
        else
            snprintf(out, outLen, "%d:%02u %s", h, st.wMinute, ampm);
    } else {
        if (cfg.timeShowSeconds)
            snprintf(out, outLen, "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
        else
            snprintf(out, outLen, "%02u:%02u", st.wHour, st.wMinute);
    }
}

static double g_networkDownloadBps = 0.0;
static double g_networkUploadBps = 0.0;

static bool QueryNetworkByteTotals(ULONGLONG& received, ULONGLONG& sent)
{
    received = 0;
    sent = 0;
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table)
        return false;

    bool found = false;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2& row = table->Table[i];
        if (row.OperStatus != IfOperStatusUp ||
            row.MediaConnectState != MediaConnectStateConnected ||
            row.Type == IF_TYPE_SOFTWARE_LOOPBACK ||
            row.Type == IF_TYPE_TUNNEL) {
            continue;
        }

        const bool usable =
            row.InterfaceAndOperStatusFlags.HardwareInterface ||
            row.Type == IF_TYPE_PPP ||
            row.Type == IF_TYPE_WWANPP ||
            row.Type == IF_TYPE_WWANPP2;
        if (!usable)
            continue;

        received += row.InOctets;
        sent += row.OutOctets;
        found = true;
    }
    FreeMibTable(table);
    return found;
}

static void UpdateNetworkRates()
{
    static bool initialized = false;
    static ULONGLONG previousReceived = 0;
    static ULONGLONG previousSent = 0;
    static auto previousTime = std::chrono::steady_clock::now();

    ULONGLONG received = 0;
    ULONGLONG sent = 0;
    const auto now = std::chrono::steady_clock::now();
    if (!QueryNetworkByteTotals(received, sent)) {
        g_networkDownloadBps = 0.0;
        g_networkUploadBps = 0.0;
        initialized = false;
        return;
    }

    if (initialized) {
        const double seconds =
            std::chrono::duration<double>(now - previousTime).count();
        if (seconds > 0.05) {
            g_networkDownloadBps = received >= previousReceived
                ? (double)(received - previousReceived) / seconds : 0.0;
            g_networkUploadBps = sent >= previousSent
                ? (double)(sent - previousSent) / seconds : 0.0;
        }
    } else {
        g_networkDownloadBps = 0.0;
        g_networkUploadBps = 0.0;
        initialized = true;
    }

    previousReceived = received;
    previousSent = sent;
    previousTime = now;
}

static void FormatNetworkRate(char* out, size_t outLen, double bytesPerSecond)
{
    if (!out || outLen == 0) return;
    bytesPerSecond = (std::max)(0.0, bytesPerSecond);
    constexpr double kKiB = 1024.0;
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;
    if (bytesPerSecond >= kGiB)
        snprintf(out, outLen, "%.2f GB/s", bytesPerSecond / kGiB);
    else if (bytesPerSecond >= kMiB)
        snprintf(out, outLen, "%.2f MB/s", bytesPerSecond / kMiB);
    else if (bytesPerSecond >= kKiB)
        snprintf(out, outLen, "%.1f KB/s", bytesPerSecond / kKiB);
    else
        snprintf(out, outLen, "%.0f B/s", bytesPerSecond);
}

// ═══════════════════════════════════════════════════════════════════════════
// Configuration file (INI) - saved next to overlay.exe
// ═══════════════════════════════════════════════════════════════════════════
static constexpr size_t kExtendedPathCapacity = 32768;
static char g_configPath[kExtendedPathCapacity] = "";
static std::wstring g_executablePathWide;
static std::wstring g_configPathWide;
static const int CONFIG_SCHEMA_VERSION = 1;
static char g_lastConfigBackupPath[kExtendedPathCapacity] = "";
static char g_lastConfigRecoveryReason[128] = "";
static char g_logPath[kExtendedPathCapacity] = "";
static std::wstring g_logPathWide;
static std::mutex g_logMutex;
static std::mutex g_lhwmStateMutex;
static std::mutex g_configIoMutex;
static thread_local const wchar_t* g_iniWritePath = nullptr;
static thread_local bool g_iniWriteSucceeded = true;
static bool g_ConfigDirty = false;
static bool g_ConfigSaveFailed = false;
static ULONGLONG g_ConfigDirtyTick = 0;
static FeatureRegistry g_FeatureRegistry;
static FeatureContext  g_FeatureContext;
static VideoFullscreenDetector g_videoFullscreenDetector;
static fpsoverlay::telemetry::FrameTelemetryCoordinator g_frameTelemetry;
static std::shared_ptr<const fpsoverlay::telemetry::TelemetrySnapshot>
    g_currentTelemetrySnapshot;
static std::atomic<bool> g_trayShowSystemPower{true};
static std::atomic<bool> g_trayShowKnownPower{true};
static std::atomic<bool> g_trayShowBatteryPower{true};
static std::atomic<bool> g_trayAllowEstimatedPower{true};
static std::atomic<bool> g_trayDesktopOnlyMode{false};
// Written when PawnIO_setup succeeds; survives config.ini being rewritten or stripped.
static char g_pawnioRebootStatePath[kExtendedPathCapacity] = "";
static std::wstring g_pawnioRebootStatePathWide;

static std::string WideToUtf8PathText(const std::wstring& value)
{
    if (value.empty())
        return {};
    const int length = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, value.c_str(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0)
        return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(),
                        static_cast<int>(value.size()), result.data(), length,
                        nullptr, nullptr);
    return result;
}

static std::wstring Utf8ToWidePathText(const char* value)
{
    if (!value || !value[0])
        return {};
    int length = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value, -1, nullptr, 0);
    if (length <= 0)
        length = MultiByteToWideChar(CP_ACP, 0, value, -1, nullptr, 0);
    if (length <= 0)
        return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, -1,
                             result.data(), length)) {
        MultiByteToWideChar(CP_ACP, 0, value, -1, result.data(), length);
    }
    result.resize(wcslen(result.c_str()));
    return result;
}

static void CopyWidePathAsUtf8(
    const std::wstring& path, char* destination, size_t capacity)
{
    if (!destination || capacity == 0)
        return;
    const std::string utf8 = WideToUtf8PathText(path);
    snprintf(destination, capacity, "%s", utf8.c_str());
}

static void InitConfigPath()
{
    static std::once_flag initializeOnce;
    std::call_once(initializeOnce, []() {
        std::vector<wchar_t> modulePath(kExtendedPathCapacity, L'\0');
        DWORD length = GetModuleFileNameW(
            nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        std::filesystem::path executableDirectory;
        if (length > 0 && static_cast<size_t>(length) < modulePath.size()) {
            g_executablePathWide = modulePath.data();
            executableDirectory =
                std::filesystem::path(g_executablePathWide).parent_path();
        } else {
            std::error_code currentDirectoryError;
            executableDirectory =
                std::filesystem::current_path(currentDirectoryError);
        }
        g_configPathWide = (executableDirectory / L"config.ini").wstring();
        g_pawnioRebootStatePathWide =
            (executableDirectory / L"fpsoverlay-pawnio-reboot.state").wstring();
        g_logPathWide = (executableDirectory / L"fps-overlay.log").wstring();
        CopyWidePathAsUtf8(
            g_configPathWide, g_configPath, sizeof(g_configPath));
        CopyWidePathAsUtf8(g_pawnioRebootStatePathWide,
                           g_pawnioRebootStatePath,
                           sizeof(g_pawnioRebootStatePath));
        CopyWidePathAsUtf8(g_logPathWide, g_logPath, sizeof(g_logPath));
    });
}

static void LogLine(const char* fmt, ...)
{
    InitConfigPath();
    std::lock_guard<std::mutex> lock(g_logMutex);

    static unsigned int sizeCheckCounter = 0;
    if ((sizeCheckCounter++ & 0xffu) == 0) {
        WIN32_FILE_ATTRIBUTE_DATA data = {};
        if (GetFileAttributesExW(
                g_logPathWide.c_str(), GetFileExInfoStandard, &data)) {
            ULARGE_INTEGER size = {};
            size.HighPart = data.nFileSizeHigh;
            size.LowPart = data.nFileSizeLow;
            constexpr ULONGLONG kMaxLogBytes = 16ull * 1024ull * 1024ull;
            if (size.QuadPart >= kMaxLogBytes) {
                const std::wstring rotatedPath = g_logPathWide + L".previous.log";
                MoveFileExW(g_logPathWide.c_str(), rotatedPath.c_str(),
                            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
        }
    }

    // Readers may be following the log while a recovery snapshot is written.
    FILE* f = _wfsopen(g_logPathWide.c_str(), L"ab", _SH_DENYWR);
    if (!f)
        return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] ",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);

    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);

    fputc('\n', f);
    fclose(f);
}

static void BuildTimestampSuffix(char* out, size_t cap)
{
    if (!out || cap == 0) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, cap, "%04u%02u%02u-%02u%02u%02u",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

static bool ConfigFileLooksUsable(
    const wchar_t* path, char* reason, size_t reasonCap)
{
    if (reason && reasonCap) reason[0] = '\0';

    std::ifstream in(
        std::filesystem::path(path), std::ios::binary | std::ios::ate);
    if (!in) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "open_failed");
        return false;
    }

    const std::streamoff size = in.tellg();
    if (size <= 0) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "empty_file");
        return false;
    }
    if (size > 1024 * 1024) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "too_large");
        return false;
    }

    std::string data;
    data.resize((size_t)size);
    in.seekg(0, std::ios::beg);
    if (!in.read(data.data(), size)) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "read_failed");
        return false;
    }

    if (data.find('\0') != std::string::npos) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "binary_data");
        return false;
    }
    if (data.find('[') == std::string::npos || data.find('=') == std::string::npos) {
        if (reason && reasonCap) snprintf(reason, reasonCap, "not_ini");
        return false;
    }

    return true;
}

static bool ConfigFileHasRequiredSettings(
    const wchar_t* path, char* reason, size_t reasonCap)
{
    struct RequiredSetting {
        const wchar_t* section;
        const wchar_t* key;
        const char* diagnosticName;
    };
    static constexpr RequiredSetting requiredSettings[] = {
        {L"App", L"schema_version", "App.schema_version"},
        {L"App", L"app_version", "App.app_version"},
        {L"Display", L"showFPS", "Display.showFPS"},
        {L"Layout", L"layoutStyle", "Layout.layoutStyle"},
        {L"Hotkeys", L"toggleKey", "Hotkeys.toggleKey"},
        {L"Features", L"feature.game_session_report",
         "Features.feature.game_session_report"},
    };
    if (reason && reasonCap)
        reason[0] = '\0';
    for (const RequiredSetting& setting : requiredSettings) {
        wchar_t value[128] = {};
        static constexpr wchar_t missingValue[] = L"__FPSOVERLAY_MISSING__";
        GetPrivateProfileStringW(setting.section, setting.key, missingValue,
                                 value, ARRAYSIZE(value), path);
        if (wcscmp(value, missingValue) == 0 || value[0] == L'\0') {
            if (reason && reasonCap) {
                snprintf(reason, reasonCap, "missing_%s",
                         setting.diagnosticName);
            }
            return false;
        }
    }
    if (GetPrivateProfileIntW(L"App", L"schema_version", -1, path) !=
        CONFIG_SCHEMA_VERSION) {
        if (reason && reasonCap)
            snprintf(reason, reasonCap, "%s", "schema_mismatch");
        return false;
    }
    return true;
}

static bool BackupAndResetConfig(const char* reason)
{
    InitConfigPath();
    g_lastConfigBackupPath[0] = '\0';
    snprintf(g_lastConfigRecoveryReason, sizeof(g_lastConfigRecoveryReason),
             "%s", reason ? reason : "unknown");

    char stamp[32] = {};
    BuildTimestampSuffix(stamp, sizeof(stamp));

    const std::wstring reasonWide = Utf8ToWidePathText(
        reason && reason[0] ? reason : "recovered");
    const std::wstring stampWide = Utf8ToWidePathText(stamp);
    const std::wstring backupPath = g_configPathWide + L"." + reasonWide +
                                    L"." + stampWide + L".bak";

    if (!CopyFileW(g_configPathWide.c_str(), backupPath.c_str(), FALSE)) {
        if (!MoveFileExW(g_configPathWide.c_str(), backupPath.c_str(),
                         MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING))
            return false;
    } else {
        DeleteFileW(g_configPathWide.c_str());
    }

    CopyWidePathAsUtf8(backupPath, g_lastConfigBackupPath,
                       sizeof(g_lastConfigBackupPath));
    return true;
}

static bool RecoverConfigIfNeeded()
{
    InitConfigPath();
    g_lastConfigBackupPath[0] = '\0';
    g_lastConfigRecoveryReason[0] = '\0';

    const DWORD attrib = GetFileAttributesW(g_configPathWide.c_str());
    if (attrib == INVALID_FILE_ATTRIBUTES)
        return false;

    char reason[128] = {};
    if (!ConfigFileLooksUsable(
            g_configPathWide.c_str(), reason, sizeof(reason)))
        return BackupAndResetConfig(reason);

    const int schema = GetPrivateProfileIntW(
        L"App", L"schema_version", 0, g_configPathWide.c_str());
    if (schema > CONFIG_SCHEMA_VERSION)
        return BackupAndResetConfig("future_schema");

    return false;
}

static int ReadIniInt(const char* section, const char* key, int defaultVal)
{
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    return GetPrivateProfileIntW(sectionWide.c_str(), keyWide.c_str(),
                                 defaultVal, g_configPathWide.c_str());
}

static float ReadIniFloat(const char* section, const char* key, float defaultVal)
{
    wchar_t buffer[32] = {};
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    GetPrivateProfileStringW(sectionWide.c_str(), keyWide.c_str(), L"",
                             buffer, ARRAYSIZE(buffer),
                             g_configPathWide.c_str());
    if (buffer[0] == L'\0')
        return defaultVal;
    return static_cast<float>(_wtof(buffer));
}

static void WriteIniInt(const char* section, const char* key, int value)
{
    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"%d", value);
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    if (!WritePrivateProfileStringW(
            sectionWide.c_str(), keyWide.c_str(), buffer,
            g_iniWritePath ? g_iniWritePath : g_configPathWide.c_str())) {
        g_iniWriteSucceeded = false;
    }
}

static void WriteIniFloat(const char* section, const char* key, float value)
{
    wchar_t buffer[32] = {};
    swprintf_s(buffer, L"%.2f", value);
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    if (!WritePrivateProfileStringW(
            sectionWide.c_str(), keyWide.c_str(), buffer,
            g_iniWritePath ? g_iniWritePath : g_configPathWide.c_str())) {
        g_iniWriteSucceeded = false;
    }
}

static void ReadIniStr(const char* section, const char* key, char* out, size_t cap)
{
    if (!cap) return;
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    std::vector<wchar_t> wideValue((std::max)(cap, static_cast<size_t>(2)), L'\0');
    GetPrivateProfileStringW(
        sectionWide.c_str(), keyWide.c_str(), L"", wideValue.data(),
        static_cast<DWORD>((std::min)(wideValue.size(),
                                     static_cast<size_t>(MAXDWORD))),
        g_configPathWide.c_str());
    const std::string utf8 = WideToUtf8PathText(wideValue.data());
    snprintf(out, cap, "%s", utf8.c_str());
}

static void WriteIniStr(const char* section, const char* key, const char* value)
{
    const std::wstring sectionWide = Utf8ToWidePathText(section);
    const std::wstring keyWide = Utf8ToWidePathText(key);
    const std::wstring valueWide = Utf8ToWidePathText(value ? value : "");
    if (!WritePrivateProfileStringW(
            sectionWide.c_str(), keyWide.c_str(), valueWide.c_str(),
            g_iniWritePath ? g_iniWritePath : g_configPathWide.c_str())) {
        g_iniWriteSucceeded = false;
    }
}

// PawnIO reboot gate — sidecar state (see CommitPawnIORebootPending / CheckPawnIORebootGateOrExit).
static bool WritePawnIORebootPendingStateFile(const char* hex16)
{
    if (!hex16 || strlen(hex16) != 16) return false;
    InitConfigPath();
    char line[96];
    snprintf(line, sizeof(line), "FPSOVERLAY_PAWNIO_REBOOT 1 %s\n", hex16);
    const DWORD flags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH;
    HANDLE h = CreateFileW(g_pawnioRebootStatePathWide.c_str(), GENERIC_WRITE,
                           0, nullptr, CREATE_ALWAYS,
                           flags, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const size_t n = strlen(line);
    const BOOL ok = WriteFile(h, line, (DWORD)n, &written, nullptr) && written == (DWORD)n;
    FlushFileBuffers(h);
    CloseHandle(h);
    return ok != FALSE;
}

static bool ReadPawnIORebootPendingStateFile(char* hexOut, size_t cap)
{
    if (!hexOut || cap < 17) return false;
    hexOut[0] = '\0';
    InitConfigPath();
    HANDLE h = CreateFileW(g_pawnioRebootStatePathWide.c_str(), GENERIC_READ,
                           FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    char buf[256] = {};
    DWORD rd = 0;
    const BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &rd, nullptr);
    CloseHandle(h);
    if (!ok || rd == 0) return false;
    buf[rd] = '\0';
    int ver = 0;
    char hexBuf[24] = {};
    if (sscanf_s(buf, "FPSOVERLAY_PAWNIO_REBOOT %d %23s", &ver, hexBuf, (unsigned)sizeof(hexBuf)) < 2 || ver != 1)
        return false;
    if (strlen(hexBuf) != 16) return false;
    unsigned long long v = 0;
    if (sscanf_s(hexBuf, "%llx", &v) != 1) return false;
    (void)v;
    snprintf(hexOut, cap, "%s", hexBuf);
    return true;
}

static void DeletePawnIORebootPendingStateFile()
{
    InitConfigPath();
    DeleteFileW(g_pawnioRebootStatePathWide.c_str());
}

static void LoadConfig(OverlayConfig& cfg)
{
    InitConfigPath();
    RecoverConfigIfNeeded();
    if (g_lastConfigBackupPath[0] != '\0') {
        LogLine("Config recovered: reason=%s backup=%s",
                g_lastConfigRecoveryReason, g_lastConfigBackupPath);
    }
    
    // Check if config file exists
    DWORD attrib = GetFileAttributesW(g_configPathWide.c_str());
    if (attrib == INVALID_FILE_ATTRIBUTES) {
        // No config file, use defaults
        return;
    }
    
    // Display settings
    cfg.showFPS       = ReadIniInt("Display", "showFPS", 1) != 0;
    cfg.useAverageFPS = ReadIniInt("Display", "useAverageFPS", 1) != 0;
    cfg.customFpsColors = ReadIniInt("Display", "customFpsColors", 0) != 0;
    cfg.fpsWarningThreshold = ReadIniInt("Display", "fpsWarningThreshold", 30);
    cfg.fpsGoodThreshold = ReadIniInt("Display", "fpsGoodThreshold", 60);
    {
        const int legacyCpu = ReadIniInt("Display", "showCPU", 1);
        int cu = ReadIniInt("Display", "showCpuUsage", -1);
        if (cu < 0) cu = legacyCpu;
        cfg.showCpuUsage = cu != 0;
        int ct = ReadIniInt("Display", "showCpuTemp", -1);
        if (ct < 0) ct = legacyCpu;
        cfg.showCpuTemp = ct != 0;
        const int legacyGpu = ReadIniInt("Display", "showGPU", 1);
        int gu = ReadIniInt("Display", "showGpuUsage", -1);
        if (gu < 0) gu = legacyGpu;
        cfg.showGpuUsage = gu != 0;
        int gt = ReadIniInt("Display", "showGpuTemp", -1);
        if (gt < 0) gt = legacyGpu;
        cfg.showGpuTemp = gt != 0;
    }
    {
        const int legacyVram = ReadIniInt("Display", "showVRAM", 1);
        const int legacyRam = ReadIniInt("Display", "showRAM", 1);
        int vramPercent = ReadIniInt("Display", "showVRAMPercent", -1);
        int vramUsage = ReadIniInt("Display", "showVRAMUsage", -1);
        int ramPercent = ReadIniInt("Display", "showRAMPercent", -1);
        int ramUsage = ReadIniInt("Display", "showRAMUsage", -1);
        cfg.showVRAMPercent = (vramPercent < 0 ? legacyVram : vramPercent) != 0;
        cfg.showVRAMUsage = (vramUsage < 0 ? legacyVram : vramUsage) != 0;
        cfg.showRAMPercent = (ramPercent < 0 ? legacyRam : ramPercent) != 0;
        cfg.showRAMUsage = (ramUsage < 0 ? legacyRam : ramUsage) != 0;
    }
    cfg.showNetworkDownload = ReadIniInt("Display", "showNetworkDownload", 0) != 0;
    cfg.showNetworkUpload = ReadIniInt("Display", "showNetworkUpload", 0) != 0;
    cfg.showProcessName = ReadIniInt("Display", "showProcessName", 1) != 0;
    cfg.showTime        = ReadIniInt("Display", "showTime", 0) != 0;
    cfg.timeFormat      = ReadIniInt("Display", "timeFormat", TIME_FORMAT_24H);
    cfg.timeShowSeconds = ReadIniInt("Display", "timeShowSeconds", 1) != 0;

    cfg.showCpuPower    = ReadIniInt("Display", "showCpuPower", 0) != 0;
    cfg.showGpuPower    = ReadIniInt("Display", "showGpuPower", 0) != 0;
    cfg.showCpuFan      = ReadIniInt("Display", "showCpuFan", cfg.showCpuFan ? 1 : 0) != 0;
    cfg.showGpuFan      = ReadIniInt("Display", "showGpuFan", cfg.showGpuFan ? 1 : 0) != 0;
    cfg.showSystemFan   = ReadIniInt("Display", "showSystemFan", cfg.showSystemFan ? 1 : 0) != 0;
    cfg.showGpuMemTemp  = ReadIniInt("Display", "showGpuMemTemp", cfg.showGpuMemTemp ? 1 : 0) != 0;
    cfg.showDiskTemp    = ReadIniInt("Display", "showDiskTemp", cfg.showDiskTemp ? 1 : 0) != 0;
    cfg.showMemoryTemp  = ReadIniInt("Display", "showMemoryTemp", cfg.showMemoryTemp ? 1 : 0) != 0;
    cfg.showCpuFreq     = ReadIniInt("Frequency", "showCpuFreq", cfg.showCpuFreq ? 1 : 0) != 0;
    cfg.showGpuCoreFreq = ReadIniInt("Frequency", "showGpuCoreFreq", cfg.showGpuCoreFreq ? 1 : 0) != 0;
    ReadIniStr("Frequency", "cpuFreqPath", cfg.cpuFreqPath, sizeof(cfg.cpuFreqPath));
    ReadIniStr("Frequency", "gpuCoreFreqPath", cfg.gpuCoreFreqPath, sizeof(cfg.gpuCoreFreqPath));
    ReadIniStr("PowerSensors", "acInputPath", cfg.acInputPowerPath, sizeof(cfg.acInputPowerPath));
    ReadIniStr("PowerSensors", "totalSystemPath", cfg.totalSystemPowerPath, sizeof(cfg.totalSystemPowerPath));
    
    // Layout settings (migrate old horizontal=1 -> layoutStyle=1)
    {
        int ls = ReadIniInt("Layout", "layoutStyle", -1);
        if (ls < 0)
            ls = ReadIniInt("Layout", "horizontal", 0) ? LAYOUT_HORIZONTAL : LAYOUT_VERTICAL;
        if (ls < LAYOUT_VERTICAL || ls > LAYOUT_GAMEPP)
            ls = LAYOUT_VERTICAL;
        cfg.layoutStyle = ls;
    }
    cfg.useFahrenheit = ReadIniInt("Layout", "useFahrenheit", 0) != 0;
    cfg.autoStart     = ReadIniInt("Layout", "autoStart", 1) != 0;
    {
        const int configured = ReadIniInt("App", "startWithWindows", -1);
        if (configured >= 0) {
            cfg.startWithWindows = configured != 0;
        } else {
            // Previous versions created the task without a visible switch.
            // Preserve that state during migration when the old path marker exists.
            std::vector<char> legacyTaskPath(kExtendedPathCapacity, '\0');
            ReadIniStr("App", "AutoLaunchTaskPath", legacyTaskPath.data(),
                       legacyTaskPath.size());
            cfg.startWithWindows = legacyTaskPath[0] != '\0';
        }
    }
    {
        const int posVer = ReadIniInt("Layout", "positionVer", 0);
        int pos = ReadIniInt("Layout", "position", 0);
        if (posVer < 2) {
            // Legacy: TL=0, TR=1, BL=2, BR=3  ->  new POS_* grid
            static const int kLegacyToPos[] = { POS_TOP_LEFT, POS_TOP_RIGHT, POS_BOTTOM_LEFT, POS_BOTTOM_RIGHT };
            if (pos >= 0 && pos <= 3)
                pos = kLegacyToPos[pos];
            WriteIniInt("Layout", "positionVer", 2);
            WriteIniInt("Layout", "position", pos);
        }
        cfg.position = pos;
    }
    cfg.opacity       = ReadIniInt("Layout", "opacity", 85);
    cfg.overlayGlass = ReadIniInt("Layout", "overlayGlass", 1) != 0;
    cfg.overlayBlurStrength = std::clamp(ReadIniInt("Layout", "overlayBlurStrength", 100), 0, 100);
    cfg.overlayTransparency = std::clamp(ReadIniInt("Layout", "overlayTransparency",
        GlassBackdrop::LegacyTransparency(cfg.opacity)), 0, 100);
    cfg.settingsGlass = ReadIniInt("Layout", "settingsGlass", 1) != 0;
    cfg.overlayColorScheme = SettingsUi::NormalizeOverlayScheme(
        ReadIniInt("Layout", "overlayColorScheme", SettingsUi::DefaultOverlayScheme));
    cfg.customX       = ReadIniFloat("Layout", "customX", -1.0f);
    cfg.customY       = ReadIniFloat("Layout", "customY", -1.0f);
    {
        int sc = ReadIniInt("Layout", "overlayScale", -1);
        if (sc < 0)
            sc = ReadIniInt("Layout", "steamBarScale", 100);
        cfg.overlayScale = sc;
    }
    cfg.gameppFontPreset = ReadIniInt("Layout", "gameppFontPreset", 2);
    cfg.refreshMs        = ReadIniInt("Layout", "refreshMs", 1000);
    cfg.monitorSnap      = ReadIniInt("Layout", "monitorSnap", 1) != 0;
    cfg.desktopOnlyMode  = ReadIniInt("Layout", "desktopOnlyMode", 0) != 0;
    cfg.videoFullscreenDetectionEnabled =
        ReadIniInt("Layout", "videoFullscreenDetection", 0) != 0;
    int frameSourceMode =
        ReadIniInt("Telemetry", "telemetry.frame_source_mode", -1);
    if (frameSourceMode < 0) {
        frameSourceMode =
            ReadIniInt("Telemetry", "telemetry.presentmon_shadow_enabled", 0) != 0
                ? 2 : 0;
    }
    cfg.frameDataSourceMode = std::clamp(frameSourceMode, 0, 2);
    if (ReadIniInt("Recognition", "excludedAppsConfigured", 0) != 0) {
        ReadIniStr("Recognition", "excludedApps",
                   cfg.gameRecognitionExcludedApps,
                   sizeof(cfg.gameRecognitionExcludedApps));
    }
    
    // Hotkeys
    cfg.toggleKey     = ReadIniInt("Hotkeys", "toggleKey", VK_INSERT);
    cfg.exitKey       = ReadIniInt("Hotkeys", "exitKey", VK_END);
    cfg.layoutSwitchKey = ReadIniInt("Hotkeys", "layoutSwitchKey", VK_F9);
    
    // GPU selection
    cfg.selectedGpu   = ReadIniInt("GPU", "selectedGpu", 0);
    
    // Clamp values to valid ranges
    if (cfg.position < POS_TOP_LEFT || cfg.position > POS_BOTTOM_RIGHT) cfg.position = POS_TOP_LEFT;
    if (cfg.opacity < 30) cfg.opacity = 30;
    if (cfg.opacity > 100) cfg.opacity = 100;
    if (cfg.selectedGpu < 0) cfg.selectedGpu = 0;
    if (cfg.layoutStyle < LAYOUT_VERTICAL || cfg.layoutStyle > LAYOUT_GAMEPP)
        cfg.layoutStyle = LAYOUT_VERTICAL;
    if (cfg.overlayScale < 50) cfg.overlayScale = 50;
    if (cfg.overlayScale > 200) cfg.overlayScale = 200;
    if (cfg.gameppFontPreset < 0) cfg.gameppFontPreset = 0;
    if (cfg.gameppFontPreset > 4) cfg.gameppFontPreset = 4;
    if (cfg.refreshMs < 250) cfg.refreshMs = 250;
    if (cfg.refreshMs > 5000) cfg.refreshMs = 5000;
    if (cfg.timeFormat != TIME_FORMAT_24H && cfg.timeFormat != TIME_FORMAT_12H)
        cfg.timeFormat = TIME_FORMAT_24H;
    cfg.fpsWarningThreshold = std::clamp(cfg.fpsWarningThreshold, 15, 239);
    cfg.fpsGoodThreshold = std::clamp(cfg.fpsGoodThreshold,
                                      cfg.fpsWarningThreshold + 1, 240);

    FeatureSettings featureSettings;
    featureSettings.temperatureAlertEnabled = ReadIniInt("Features", "feature.temperature_alert", 1) != 0;
    featureSettings.lowFpsAlertEnabled = ReadIniInt("Features", "feature.low_fps_alert", 1) != 0;
    featureSettings.gameAutoOverlayEnabled = ReadIniInt("Features", "feature.game_auto_overlay", 0) != 0;
    const int legacyGamePeakEnabled = ReadIniInt("Features", "feature.game_peak_stats", 1);
    featureSettings.gameSessionReportEnabled =
        ReadIniInt("Features", "feature.game_session_report", legacyGamePeakEnabled) != 0;
    featureSettings.gameSessionReportAutoOpen =
        ReadIniInt("Features", "feature.game_session_report.auto_open", 1) != 0;
    featureSettings.gameSessionReportSaveCsv =
        ReadIniInt("Features", "feature.game_session_report.save_csv", 1) != 0;
    featureSettings.resolutionScalingEnabled =
        ReadIniInt("Features", "feature.resolution_scaling", 1) != 0;
    featureSettings.resolutionScalingShowOverlay =
        ReadIniInt("Features", "feature.resolution_scaling.show_overlay", 1) != 0;
    featureSettings.resolutionScalingObsCaptureFallback =
        ReadIniInt("Features", "feature.resolution_scaling.obs_capture_fallback", 1) != 0;
    featureSettings.laptopPowerEnabled = ReadIniInt("Features", "feature.laptop_power", 1) != 0;
    featureSettings.temperatureThresholdC = ReadIniInt("Features", "feature.temperature_alert.threshold_c", 85);
    featureSettings.lowFpsThreshold = ReadIniInt("Features", "feature.low_fps_alert.threshold", 45);
    featureSettings.lowFpsSeconds = ReadIniFloat("Features", "feature.low_fps_alert.seconds", 3.0f);
    featureSettings.laptopPowerShowOverlay = ReadIniInt("Features", "feature.laptop_power.show_overlay", 1) != 0;
    featureSettings.laptopPowerShowDcInputPower = ReadIniInt("Features", "laptop_power.show_dc_input_power", 1) != 0;
    featureSettings.laptopPowerShowSystemPower = ReadIniInt("Features", "laptop_power.show_system_power", 1) != 0;
    featureSettings.laptopPowerShowKnownComponentsPower = ReadIniInt("Features", "laptop_power.show_known_components_power", 1) != 0;
    featureSettings.laptopPowerShowBatteryDischargePower = ReadIniInt("Features", "laptop_power.show_battery_discharge_power", 1) != 0;
    featureSettings.laptopPowerShowBatteryStatus = ReadIniInt("Features", "laptop_power.show_battery_status", 0) != 0;
    featureSettings.laptopPowerOnlyShowPowerItemsInGame =
        ReadIniInt("Features", "laptop_power.only_show_power_items_in_game", 0) != 0;
    featureSettings.laptopPowerNonGameShowSystemPower =
        ReadIniInt("Features", "laptop_power.non_game_show_system_power", 0) != 0;
    featureSettings.laptopPowerNonGameShowKnownComponentsPower =
        ReadIniInt("Features", "laptop_power.non_game_show_known_components_power", 0) != 0;
    featureSettings.laptopPowerNonGameShowBatteryDischargePower =
        ReadIniInt("Features", "laptop_power.non_game_show_battery_discharge_power", 0) != 0;
    featureSettings.laptopPowerAllowEstimatedSystemPower = ReadIniInt("Features", "laptop_power.allow_estimated_system_power", 1) != 0;
    featureSettings.laptopPowerShowEstimated = ReadIniInt("Features", "feature.laptop_power.show_estimated", 1) != 0;
    featureSettings.laptopPowerShowSource = ReadIniInt("Features", "feature.laptop_power.show_source", 1) != 0;
    featureSettings.laptopPowerSamplingMs = ReadIniInt("Features", "feature.laptop_power.sampling_ms", 2000);
    featureSettings.laptopPowerSmoothSeconds = ReadIniInt("Features", "feature.laptop_power.smooth_seconds", 5);
    featureSettings.laptopPowerWarningThresholdW = ReadIniInt("Features", "feature.laptop_power.warning_threshold_w", 100);
    featureSettings.laptopPowerAdapterWarningW = ReadIniInt("Features", "feature.laptop_power.adapter_warning_w", 65);
    featureSettings.laptopPowerDisplayMode = ReadIniInt("Features", "feature.laptop_power.display_mode", 1);
    featureSettings.laptopPowerBatteryAssistAlertEnabled =
        ReadIniInt("Features", "feature.laptop_power.battery_assist_alert", 1) != 0;
    featureSettings.laptopPowerBatteryAssistThresholdW =
        ReadIniInt("Features", "feature.laptop_power.battery_assist_threshold_w", 3);
    featureSettings.laptopPowerBatteryAssistSeconds =
        ReadIniInt("Features", "feature.laptop_power.battery_assist_seconds", 10);
    g_FeatureRegistry.LoadSettings(featureSettings);
    g_trayShowSystemPower.store(featureSettings.laptopPowerShowSystemPower, std::memory_order_relaxed);
    g_trayShowKnownPower.store(featureSettings.laptopPowerShowKnownComponentsPower, std::memory_order_relaxed);
    g_trayShowBatteryPower.store(featureSettings.laptopPowerShowBatteryDischargePower, std::memory_order_relaxed);
    g_trayAllowEstimatedPower.store(featureSettings.laptopPowerAllowEstimatedSystemPower, std::memory_order_relaxed);
}

// Check if welcome message has been shown (separate from config)
static bool HasWelcomeBeenShown()
{
    InitConfigPath();
    return ReadIniInt("App", "welcomeShown", 0) != 0;
}

static void MarkWelcomeShown()
{
    InitConfigPath();
    WriteIniInt("App", "welcomeShown", 1);
}

// Show welcome message on first run
[[maybe_unused]] static void ShowWelcomeMessage()
{
    MarkWelcomeShown();
    return;

    if (HasWelcomeBeenShown()) {
        return;  // Already shown before
    }
    
    MessageBoxW(
        nullptr,
        L"欢迎使用 FPS Overlay！\n\n"
        L"为了获得更稳定的体验，建议先关闭其他 FPS 覆盖层：\n\n"
        L"  - Steam 覆盖层（Steam > 设置 > 游戏中）\n"
        L"  - Xbox Game Bar（Windows 设置 > 游戏）\n"
        L"  - NVIDIA GeForce Experience / ShadowPlay / NVIDIA App 覆盖层\n"
        L"  - AMD Radeon Software 覆盖层\n"
        L"  - Discord 覆盖层\n\n"
        L"这样可以减少冲突，并让 FPS 读数更准确。\n\n"
        L"祝你游戏愉快！",
        L"FPS Overlay",
        MB_OK | MB_ICONINFORMATION | MB_TOPMOST
    );
    
    MarkWelcomeShown();
}

static bool SaveConfig(const OverlayConfig& cfg)
{
    std::lock_guard<std::mutex> configLock(g_configIoMutex);
    InitConfigPath();

    int pawnioRb = ReadIniInt("App", "PawnIORequiresReboot", 0);
    char pawnioHex[48] = {};
    ReadIniStr("App", "PawnIOInstallUtcHex", pawnioHex, sizeof(pawnioHex));
    char sidecarHex[48] = {};
    if (ReadPawnIORebootPendingStateFile(sidecarHex, sizeof(sidecarHex))) {
        pawnioRb = 1;
        snprintf(pawnioHex, sizeof(pawnioHex), "%s", sidecarHex);
    }

    const std::wstring finalConfigPath = g_configPathWide;
    const std::wstring tempConfigPath = finalConfigPath + L".tmp";
    DeleteFileW(tempConfigPath.c_str());
    CopyFileW(finalConfigPath.c_str(), tempConfigPath.c_str(), FALSE);
    g_iniWritePath = tempConfigPath.c_str();
    g_iniWriteSucceeded = true;

    WriteIniInt("App", "schema_version", CONFIG_SCHEMA_VERSION);
    WriteIniStr("App", "app_version", APP_VERSION);
    WriteIniInt("App", "startWithWindows", cfg.startWithWindows ? 1 : 0);

    // Display settings
    WriteIniInt("Display", "showFPS", cfg.showFPS ? 1 : 0);
    WriteIniInt("Display", "useAverageFPS", cfg.useAverageFPS ? 1 : 0);
    WriteIniInt("Display", "customFpsColors", cfg.customFpsColors ? 1 : 0);
    WriteIniInt("Display", "fpsWarningThreshold", cfg.fpsWarningThreshold);
    WriteIniInt("Display", "fpsGoodThreshold", cfg.fpsGoodThreshold);
    WriteIniInt("Display", "showCpuUsage", cfg.showCpuUsage ? 1 : 0);
    WriteIniInt("Display", "showCpuTemp", cfg.showCpuTemp ? 1 : 0);
    WriteIniInt("Display", "showGpuUsage", cfg.showGpuUsage ? 1 : 0);
    WriteIniInt("Display", "showGpuTemp", cfg.showGpuTemp ? 1 : 0);
    // Legacy combined flags (older builds / hand-edited inis)
    WriteIniInt("Display", "showCPU", (cfg.showCpuUsage || cfg.showCpuTemp) ? 1 : 0);
    WriteIniInt("Display", "showGPU", (cfg.showGpuUsage || cfg.showGpuTemp) ? 1 : 0);
    WriteIniInt("Display", "showVRAMPercent", cfg.showVRAMPercent ? 1 : 0);
    WriteIniInt("Display", "showVRAMUsage", cfg.showVRAMUsage ? 1 : 0);
    WriteIniInt("Display", "showRAMPercent", cfg.showRAMPercent ? 1 : 0);
    WriteIniInt("Display", "showRAMUsage", cfg.showRAMUsage ? 1 : 0);
    WriteIniInt("Display", "showNetworkDownload", cfg.showNetworkDownload ? 1 : 0);
    WriteIniInt("Display", "showNetworkUpload", cfg.showNetworkUpload ? 1 : 0);
    WriteIniInt("Display", "showVRAM", (cfg.showVRAMPercent || cfg.showVRAMUsage) ? 1 : 0);
    WriteIniInt("Display", "showRAM", (cfg.showRAMPercent || cfg.showRAMUsage) ? 1 : 0);
    WriteIniInt("Display", "showProcessName", cfg.showProcessName ? 1 : 0);
    WriteIniInt("Display", "showTime", cfg.showTime ? 1 : 0);
    WriteIniInt("Display", "timeFormat", cfg.timeFormat);
    WriteIniInt("Display", "timeShowSeconds", cfg.timeShowSeconds ? 1 : 0);
    WriteIniInt("Display", "showCpuPower", cfg.showCpuPower ? 1 : 0);
    WriteIniInt("Display", "showGpuPower", cfg.showGpuPower ? 1 : 0);
    WriteIniInt("Display", "showCpuFan", cfg.showCpuFan ? 1 : 0);
    WriteIniInt("Display", "showGpuFan", cfg.showGpuFan ? 1 : 0);
    WriteIniInt("Display", "showSystemFan", cfg.showSystemFan ? 1 : 0);
    WriteIniInt("Display", "showGpuMemTemp", cfg.showGpuMemTemp ? 1 : 0);
    WriteIniInt("Display", "showDiskTemp", cfg.showDiskTemp ? 1 : 0);
    WriteIniInt("Display", "showMemoryTemp", cfg.showMemoryTemp ? 1 : 0);

    WriteIniInt("Frequency", "showCpuFreq", cfg.showCpuFreq ? 1 : 0);
    WriteIniInt("Frequency", "showGpuCoreFreq", cfg.showGpuCoreFreq ? 1 : 0);
    WriteIniStr("Frequency", "cpuFreqPath", cfg.cpuFreqPath);
    WriteIniStr("Frequency", "gpuCoreFreqPath", cfg.gpuCoreFreqPath);
    WriteIniStr("PowerSensors", "acInputPath", cfg.acInputPowerPath);
    WriteIniStr("PowerSensors", "totalSystemPath", cfg.totalSystemPowerPath);
    
    // Layout settings
    WriteIniInt("Layout", "layoutStyle", cfg.layoutStyle);
    WriteIniInt("Layout", "horizontal", cfg.layoutStyle == LAYOUT_HORIZONTAL ? 1 : 0);
    WriteIniInt("Layout", "useFahrenheit", cfg.useFahrenheit ? 1 : 0);
    WriteIniInt("Layout", "autoStart", cfg.autoStart ? 1 : 0);
    WriteIniInt("Layout", "position", cfg.position);
    WriteIniInt("Layout", "positionVer", 2);
    WriteIniInt("Layout", "opacity", cfg.opacity);
    WriteIniInt("Layout", "overlayGlass", cfg.overlayGlass ? 1 : 0);
    WriteIniInt("Layout", "overlayBlurStrength", cfg.overlayBlurStrength);
    WriteIniInt("Layout", "overlayTransparency", cfg.overlayTransparency);
    WriteIniInt("Layout", "settingsGlass", cfg.settingsGlass ? 1 : 0);
    WriteIniInt("Layout", "overlayColorScheme",
                SettingsUi::NormalizeOverlayScheme(cfg.overlayColorScheme));
    WriteIniFloat("Layout", "customX", cfg.customX);
    WriteIniFloat("Layout", "customY", cfg.customY);
    WriteIniInt("Layout", "overlayScale", cfg.overlayScale);
    WriteIniInt("Layout", "gameppFontPreset", cfg.gameppFontPreset);
    WriteIniInt("Layout", "refreshMs", cfg.refreshMs);
    WriteIniInt("Layout", "monitorSnap", cfg.monitorSnap ? 1 : 0);
    WriteIniInt("Layout", "desktopOnlyMode", cfg.desktopOnlyMode ? 1 : 0);
    WriteIniInt("Layout", "videoFullscreenDetection",
                cfg.videoFullscreenDetectionEnabled ? 1 : 0);

    WriteIniInt("Telemetry", "telemetry.frame_source_mode",
                std::clamp(cfg.frameDataSourceMode, 0, 2));
    WriteIniInt("Telemetry", "telemetry.presentmon_shadow_enabled",
                cfg.frameDataSourceMode == 2 ? 1 : 0);

    WriteIniInt("Recognition", "excludedAppsConfigured", 1);
    WriteIniStr("Recognition", "excludedApps", cfg.gameRecognitionExcludedApps);
    
    // Hotkeys
    WriteIniInt("Hotkeys", "toggleKey", cfg.toggleKey);
    WriteIniInt("Hotkeys", "exitKey", cfg.exitKey);
    WriteIniInt("Hotkeys", "layoutSwitchKey", cfg.layoutSwitchKey);
    
    // GPU selection
    WriteIniInt("GPU", "selectedGpu", cfg.selectedGpu);

    FeatureSettings featureSettings = g_FeatureRegistry.GetSettings();
    g_trayShowSystemPower.store(featureSettings.laptopPowerShowSystemPower, std::memory_order_relaxed);
    g_trayShowKnownPower.store(featureSettings.laptopPowerShowKnownComponentsPower, std::memory_order_relaxed);
    g_trayShowBatteryPower.store(featureSettings.laptopPowerShowBatteryDischargePower, std::memory_order_relaxed);
    g_trayAllowEstimatedPower.store(featureSettings.laptopPowerAllowEstimatedSystemPower, std::memory_order_relaxed);
    WriteIniInt("Features", "feature.temperature_alert", featureSettings.temperatureAlertEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.low_fps_alert", featureSettings.lowFpsAlertEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.game_auto_overlay", featureSettings.gameAutoOverlayEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.game_session_report", featureSettings.gameSessionReportEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.game_session_report.auto_open", featureSettings.gameSessionReportAutoOpen ? 1 : 0);
    WriteIniInt("Features", "feature.game_session_report.save_csv", featureSettings.gameSessionReportSaveCsv ? 1 : 0);
    WriteIniInt("Features", "feature.resolution_scaling", featureSettings.resolutionScalingEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.resolution_scaling.show_overlay", featureSettings.resolutionScalingShowOverlay ? 1 : 0);
    WriteIniInt("Features", "feature.resolution_scaling.obs_capture_fallback", featureSettings.resolutionScalingObsCaptureFallback ? 1 : 0);
    WriteIniInt("Features", "feature.game_peak_stats", featureSettings.gameSessionReportEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.laptop_power", featureSettings.laptopPowerEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.temperature_alert.threshold_c", featureSettings.temperatureThresholdC);
    WriteIniInt("Features", "feature.low_fps_alert.threshold", featureSettings.lowFpsThreshold);
    WriteIniFloat("Features", "feature.low_fps_alert.seconds", featureSettings.lowFpsSeconds);
    WriteIniInt("Features", "feature.laptop_power.show_overlay", featureSettings.laptopPowerShowOverlay ? 1 : 0);
    WriteIniInt("Features", "laptop_power.show_dc_input_power", featureSettings.laptopPowerShowDcInputPower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.show_system_power", featureSettings.laptopPowerShowSystemPower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.show_known_components_power", featureSettings.laptopPowerShowKnownComponentsPower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.show_battery_discharge_power", featureSettings.laptopPowerShowBatteryDischargePower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.show_battery_status", featureSettings.laptopPowerShowBatteryStatus ? 1 : 0);
    WriteIniInt("Features", "laptop_power.only_show_power_items_in_game",
                featureSettings.laptopPowerOnlyShowPowerItemsInGame ? 1 : 0);
    WriteIniInt("Features", "laptop_power.non_game_show_system_power",
                featureSettings.laptopPowerNonGameShowSystemPower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.non_game_show_known_components_power",
                featureSettings.laptopPowerNonGameShowKnownComponentsPower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.non_game_show_battery_discharge_power",
                featureSettings.laptopPowerNonGameShowBatteryDischargePower ? 1 : 0);
    WriteIniInt("Features", "laptop_power.allow_estimated_system_power", featureSettings.laptopPowerAllowEstimatedSystemPower ? 1 : 0);
    WriteIniInt("Features", "feature.laptop_power.show_estimated", featureSettings.laptopPowerShowEstimated ? 1 : 0);
    WriteIniInt("Features", "feature.laptop_power.show_source", featureSettings.laptopPowerShowSource ? 1 : 0);
    WriteIniInt("Features", "feature.laptop_power.sampling_ms", featureSettings.laptopPowerSamplingMs);
    WriteIniInt("Features", "feature.laptop_power.smooth_seconds", featureSettings.laptopPowerSmoothSeconds);
    WriteIniInt("Features", "feature.laptop_power.warning_threshold_w", featureSettings.laptopPowerWarningThresholdW);
    WriteIniInt("Features", "feature.laptop_power.adapter_warning_w", featureSettings.laptopPowerAdapterWarningW);
    WriteIniInt("Features", "feature.laptop_power.display_mode", featureSettings.laptopPowerDisplayMode);
    WriteIniInt("Features", "feature.laptop_power.battery_assist_alert",
                featureSettings.laptopPowerBatteryAssistAlertEnabled ? 1 : 0);
    WriteIniInt("Features", "feature.laptop_power.battery_assist_threshold_w",
                featureSettings.laptopPowerBatteryAssistThresholdW);
    WriteIniInt("Features", "feature.laptop_power.battery_assist_seconds",
                featureSettings.laptopPowerBatteryAssistSeconds);

    if (pawnioRb != 0) {
        WriteIniInt("App", "PawnIORequiresReboot", 1);
        if (pawnioHex[0] != '\0')
            WriteIniStr("App", "PawnIOInstallUtcHex", pawnioHex);
    }

    // Flush the profile cache before replacing the live file. Some Windows
    // versions return FALSE here even though the temporary file was written,
    // so the replace operation is the authoritative success check.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, tempConfigPath.c_str());
    const bool writesSucceeded = g_iniWriteSucceeded;
    g_iniWritePath = nullptr;
    char validationReason[128] = {};
    if (!writesSucceeded ||
        !ConfigFileLooksUsable(tempConfigPath.c_str(), validationReason,
                               sizeof(validationReason)) ||
        !ConfigFileHasRequiredSettings(tempConfigPath.c_str(), validationReason,
                                       sizeof(validationReason))) {
        DeleteFileW(tempConfigPath.c_str());
        LogLine("Temporary config validation failed: reason=%s",
                writesSucceeded
                    ? (validationReason[0] ? validationReason : "unknown")
                    : "profile_write_failed");
        g_ConfigDirty = true;
        g_ConfigDirtyTick = GetTickCount64();
        g_ConfigSaveFailed = true;
        return false;
    }
    if (!MoveFileExW(tempConfigPath.c_str(), finalConfigPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD error = GetLastError();
        DeleteFileW(tempConfigPath.c_str());
        LogLine("Atomic config save failed: err=%lu", (unsigned long)error);
        g_ConfigDirty = true;
        g_ConfigDirtyTick = GetTickCount64();
        g_ConfigSaveFailed = true;
        return false;
    }
    g_ConfigSaveFailed = false;
    return true;
}

// ═══════════════════════════════════════════════════════════════════════════
// App state
// ═══════════════════════════════════════════════════════════════════════════
enum AppMode    { MODE_CONFIG, MODE_OVERLAY };
enum PendingCmd { CMD_NONE, CMD_START_OVERLAY, CMD_SHOW_SETTINGS, CMD_EXIT };

static OverlayConfig g_Config;
static AppMode       g_Mode       = MODE_CONFIG;
static PendingCmd    g_Pending    = CMD_NONE;
static bool          g_Running    = true;
static bool          g_OvlVisible = true;
static bool          g_FullscreenAutoHidden = false;
enum DesktopVisibilityState {
    DESKTOP_VISIBILITY_DISABLED,
    DESKTOP_VISIBILITY_DESKTOP,
    DESKTOP_VISIBILITY_EVALUATING,
    DESKTOP_VISIBILITY_GAME,
    DESKTOP_VISIBILITY_APP_HIDDEN,
    DESKTOP_VISIBILITY_VIDEO_HIDDEN
};
static DesktopVisibilityState g_DesktopVisibilityState = DESKTOP_VISIBILITY_DISABLED;
static bool          g_ForegroundGameConfirmed = false;
static DWORD         g_RecentGamePid = 0;
static ULONGLONG     g_RecentGameSeenTick = 0;
static char          g_RecentGameExe[320] = "";
static bool          g_DiscardExcludedGameSession = false;
static DWORD         g_DiscardExcludedGameSessionPid = 0;
static bool          g_GameOverlayDisplayActive = false;
static DWORD         g_GameOverlayDisplayPid = 0;
static char          g_GameOverlayDisplayReason[96] = "";
static RECT          g_OverlayHostRect = {};
static bool          g_OverlayUsingGameMonitor = false;
static HWND          g_OverlayOwnerWindow = nullptr;
static bool          g_OverlayHostRecoveryPending = false;
static ULONGLONG     g_OverlayHostRecoveryRetryTick = 0;
static bool          g_PowerResumePending = false;
static std::atomic<ULONGLONG> g_PowerSuspendTick{0};
static std::atomic<ULONGLONG> g_LastSuspendDurationMs{0};
static std::atomic<unsigned long long> g_PowerResumeSequence{0};
enum class PowerRecoveryStatus : int {
    Idle,
    Recovering,
    Recovered,
    Failed,
};
static std::atomic<PowerRecoveryStatus> g_PowerRecoveryStatus{PowerRecoveryStatus::Idle};
static ULONGLONG     g_PowerRecoveryStartedTick = 0;
static ULONGLONG     g_PowerRecoveryStatusTick = 0;
static bool          g_D3DRecoveryPending = false;
static ULONGLONG     g_D3DRecoveryRetryTick = 0;
static HRESULT       g_LastD3DError = S_OK;
static HRESULT       g_LastOverlayPresentResult = S_OK;
static ULONGLONG     g_LastOverlaySuccessfulPresentTick = 0;
static DWORD         g_mainThreadId = 0;
static ULONGLONG     g_OverlayOccludedSince = 0;
static bool          g_OverlayOcclusionRecoveryAttempted = false;
static ULONGLONG     g_OverlayDisplayRefreshTick = 0;
static ULONGLONG     g_LastOverlayDisplayRefreshTick = 0;
static const char*   g_OverlayDisplayRefreshReason = nullptr;
static bool          g_OverlayRestoreRequested = false;
static bool          g_ImGuiWin32Initialized = false;
static bool          g_ImGuiDx11Initialized = false;
static UINT          g_TaskbarCreatedMessage = 0;
static DWORD         g_DesktopForegroundPid = 0;
static char          g_DesktopForegroundExe[320] = "";
static char          g_DesktopVisibilityReason[160] = "disabled";
static float         g_dpiScale   = 1.0f;
static bool          g_ShowLiveSettings = false;
static bool          g_LiveSettingsRestorePending = false;
static bool          g_LiveSettingsPlacementValid = false;
static bool          g_LiveSettingsWasMaximized = false;
static RECT          g_LiveSettingsNormalRect = {};
static ULONGLONG     g_SettingsRequestTick = 0;
static bool          g_SettingsFirstFramePending = false;

struct SettingsOpenTrace {
    bool active = false;
    const char* source = "unknown";
    LONGLONG startUs = 0;
    LONGLONG foregroundMenuStartUs = 0;
    LONGLONG foregroundMenuEndUs = 0;
    LONGLONG popupStartUs = 0;
    LONGLONG popupEndUs = 0;
    LONGLONG queuedUs = 0;
    LONGLONG commandStartUs = 0;
    LONGLONG clickThroughStartUs = 0;
    LONGLONG clickThroughEndUs = 0;
    LONGLONG foregroundSettingsStartUs = 0;
    LONGLONG foregroundSettingsEndUs = 0;
    LONGLONG commandEndUs = 0;
    LONGLONG newFrameStartUs = 0;
    LONGLONG newFrameEndUs = 0;
    LONGLONG settingsBeginStartUs = 0;
    LONGLONG settingsBeginEndUs = 0;
    LONGLONG imguiRenderStartUs = 0;
    LONGLONG imguiRenderEndUs = 0;
    LONGLONG drawSubmitEndUs = 0;
    LONGLONG presentStartUs = 0;
    LONGLONG presentEndUs = 0;
};
static SettingsOpenTrace g_SettingsTrace;

static LONGLONG PerfNowUs()
{
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    // Convert whole seconds first so long uptimes cannot overflow the product.
    return (now.QuadPart / freq.QuadPart) * 1000000LL +
           (now.QuadPart % freq.QuadPart) * 1000000LL / freq.QuadPart;
}

static double TraceMs(LONGLONG fromUs, LONGLONG toUs)
{
    if (fromUs == 0 || toUs == 0 || toUs < fromUs) return -1.0;
    return (double)(toUs - fromUs) / 1000.0;
}

static void StartSettingsTrace(const char* source)
{
    g_SettingsTrace = {};
    g_SettingsTrace.active = true;
    g_SettingsTrace.source = source;
    g_SettingsTrace.startUs = PerfNowUs();
}

static HINSTANCE      g_hInstance = nullptr;
static HWND           g_hwnd     = nullptr;
static std::atomic<HWND> g_commandTargetHwnd{nullptr};
static std::atomic<HWND> g_trayHwnd{nullptr};
static NOTIFYICONDATAW g_nid     = {};
static std::thread     g_trayThread;
static HANDLE          g_trayReadyEvent = nullptr;
static bool            g_trayIconPublished = false;
static unsigned int    g_trayRestoreRetryIndex = 0;
static ULONGLONG       g_trayLastRestoreTick = 0;
static constexpr UINT_PTR kTrayRestoreTimerId = 0x4650;
static std::atomic<bool> g_trayOverlayVisible{true};
static RECT           g_overlayBounds = {0, 0, 0, 0};  // ImGui overlay bounds for hit-testing
static bool           g_isDragging = false;            // True when user is dragging the overlay
static bool           g_overlayForceCornerSnap = false; // one shot: snap to corner preset (after Reset Position)

static void PublishCommandTargetWindow(HWND hwnd)
{
    g_commandTargetHwnd.store(hwnd, std::memory_order_release);
}

static bool IsCurrentProcessCommandWindow(HWND hwnd)
{
    if (!hwnd || !IsWindow(hwnd))
        return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(hwnd, &processId);
    if (processId != GetCurrentProcessId())
        return false;
    char className[64] = {};
    return GetClassNameA(hwnd, className, static_cast<int>(sizeof(className))) > 0 &&
           strcmp(className, "FPSOverlay") == 0;
}

// ── Hardware info ──
static char g_cpuName[256] = "Unknown";
static char g_gpuName[256] = "Unknown";

// ── GPU stats (from LHWM) ──
static float g_gpuUsage = 0.0f;
static float g_gpuTemp  = 0.0f;
static float g_vramUsed  = 0.0f;  // in GB
static float g_vramTotal = 0.0f;  // in GB

// ── ETW state ──
static TRACEHANDLE      g_etwSession = 0;
static TRACEHANDLE      g_etwTrace   = 0;
static std::thread      g_etwThread;
static std::atomic<bool>  g_etwRunning{false};
static std::atomic<bool>  g_etwStopRequested{false};
static std::atomic<bool>  g_etwConsumerExited{false};
static std::atomic<ULONG> g_etwConsumerExitCode{ERROR_SUCCESS};
static std::atomic<ULONGLONG> g_etwLastEventTick{0};
static std::atomic<float> g_autoGameFps{0.0f};
static std::atomic<ULONGLONG> g_autoGameFpsSampleTick{0};
static std::atomic<DWORD> g_targetPid{0};
static std::atomic<DWORD> g_autoTargetPid{0};
static DWORD              g_lastTargetPid = 0;    // to detect PID change
static bool               g_etwAvailable = false;
static bool               g_isAdmin = false;      // running as administrator?
static double              g_qpcFreq     = 1.0;
static char               g_targetProcessName[768] = "";  // UTF-8: tracked process (exe + description)
static bool               g_etwRecoveryPending = false;
static ULONGLONG          g_etwRecoveryReadyTick = 0;
static ULONGLONG          g_etwLastRecoveryTick = 0;
static ULONGLONG          g_etwLastHealthCheckTick = 0;
static char               g_etwRecoveryReason[160] = "";

static constexpr ULONGLONG kEtwHealthCheckIntervalMs = 5000;
static constexpr ULONGLONG kEtwResumeRecoveryDelayMs = 3000;
static constexpr ULONGLONG kEtwRecoveryCooldownMs = 10000;
static constexpr ULONGLONG kEtwFailedStartRetryMs = 15000;

static bool StartEtwSession();
static void StopEtwSession();

static float GetFreshGameFps(ULONGLONG maxAgeMs = 2500)
{
    return g_frameTelemetry.ReadFreshOfficialFps(maxAgeMs);
}

static const char* FrameSourceDisplayName(
    fpsoverlay::telemetry::FrameSource source) noexcept
{
    return source == fpsoverlay::telemetry::FrameSource::PresentMon
        ? "PresentMon 实验" : "Legacy ETW";
}

static bool GetFreshAutoGameCandidate(DWORD* processId, float* fps,
                                      ULONGLONG maxAgeMs = 2500)
{
    if (processId)
        *processId = 0;
    if (fps)
        *fps = 0.0f;

    const ULONGLONG sampleTick =
        g_autoGameFpsSampleTick.load(std::memory_order_acquire);
    const ULONGLONG now = GetTickCount64();
    if (sampleTick == 0 || now < sampleTick || now - sampleTick > maxAgeMs)
        return false;

    const DWORD candidatePid = g_autoTargetPid.load(std::memory_order_relaxed);
    const float candidateFps = g_autoGameFps.load(std::memory_order_relaxed);
    if (candidatePid == 0 || !std::isfinite(candidateFps) || candidateFps <= 0.0f)
        return false;

    if (processId)
        *processId = candidatePid;
    if (fps)
        *fps = candidateFps;
    return true;
}

static void ResetGameFpsForTargetChange()
{
    fpsoverlay::telemetry::FrameTarget target;
    target.processId = g_targetPid.load(std::memory_order_relaxed);
    target.processName = g_targetProcessName;
    g_frameTelemetry.SetTarget(target);
    g_frameTelemetry.ResetLegacyForCurrentTarget();
}

// ── CPU temperature (WMI) ──
static float g_cpuTemp = 0.0f;
static bool  g_cpuTempAvailable = false;

// ── LibreHardwareMonitor (LHWM) state ──
static std::atomic<bool> g_lhwmAvailable{false};
static std::atomic<bool> g_lhwmEverInitializedSuccessfully{false};
static std::string g_lhwmCpuTempPath;      // e.g., "/amdcpu/0/temperature/3"
static std::string g_lhwmGpuTempPath;      // e.g., "/gpu-nvidia/0/temperature/0"
static std::string g_lhwmGpuLoadPath;      // e.g., "/gpu-nvidia/0/load/0"
static std::string g_lhwmGpuVramUsedPath;  // VRAM used
static std::string g_lhwmGpuVramTotalPath; // VRAM total
static std::string g_lhwmCpuPowerPath;     // CPU package power sensor
static std::string g_lhwmCpuMemoryPowerPath;
static std::string g_lhwmCpuPlatformPowerPath;
static std::string g_lhwmGpuPowerPath;     // Active GPU power sensor
static std::string g_lhwmDiscreteGpuPowerPath;
static std::string g_lhwmAcInputPowerPath; // AC adapter/input power
static std::string g_lhwmAutoAcInputPowerPath;
static std::string g_lhwmBatteryChargePowerPath;
static std::string g_lhwmBatteryDischargePowerPath;
static std::string g_lhwmTotalSystemPowerPath;
static std::string g_lhwmAutoTotalSystemPowerPath;
static std::string g_lhwmCpuFanPath;       // CPU fan sensor (from any hardware node)
static std::string g_lhwmGpuFanPath;       // Active GPU fan sensor
static std::string g_lhwmGpuMemTempPath;   // GPU memory junction temperature
static std::vector<std::string> g_lhwmDiskTempPaths;
static std::vector<std::string> g_lhwmMemoryTempPaths;
static std::vector<std::string> g_lhwmDiskActivityPaths;
static std::vector<std::string> g_lhwmNetworkLoadPaths;
static std::atomic<bool> g_lhwmCpuFanIsPercent{false};
static std::atomic<bool> g_lhwmGpuFanIsPercent{false};
static float g_lhwmCpuTemp = 0.0f;         // CPU temp from LHWM (used directly)
static std::atomic<bool> g_comparisonPowerPollInFlight{false};
static std::atomic<float> g_comparisonCpuPower{0.0f};
static std::atomic<float> g_comparisonCpuMemoryPower{0.0f};
static std::atomic<float> g_comparisonCpuPlatformPower{0.0f};
static std::atomic<float> g_comparisonGpuPower{0.0f};
static std::atomic<float> g_comparisonDiscreteGpuPower{0.0f};
static std::atomic<float> g_comparisonCpuFanRpm{0.0f};
static std::atomic<float> g_comparisonGpuFanRpm{0.0f};
static std::atomic<unsigned long long> g_comparisonPowerSampleTick{0};
static std::atomic<unsigned long long> g_comparisonPowerSampleSequence{0};
static unsigned long long g_comparisonPowerSampleGeneration = 0; // g_lhwmCallMutex
static std::atomic<ULONGLONG> g_comparisonPowerPollStartTick{0};
static float g_cpuPower = 0.0f;            // CPU power draw in Watts
static float g_cpuMemoryPower = 0.0f;
static float g_cpuPlatformPower = 0.0f;
static float g_gpuPower = 0.0f;            // GPU power draw in Watts
static float g_discreteGpuPower = 0.0f;
static float g_acInputPower = 0.0f;         // AC adapter/input power in Watts
static float g_batteryChargePower = 0.0f;   // Battery charge rate in Watts
static float g_batteryDischargePower = 0.0f;// Battery discharge rate in Watts
static float g_totalSystemPower = 0.0f;     // Total/platform power in Watts
static std::string g_totalSystemPowerSourceName;
static std::string g_acInputPowerSourceName;
static bool g_aidaPowerActive = false;
static float g_windowsRaplPackagePower = 0.0f;
static ULONGLONG g_raplTick = 0;
static bool g_cpuUsesRapl = false;
// Main-thread metadata must describe the snapshot actually applied, never one
// waiting in the worker mailbox. The sequence spans rescans and recording runs.
static ULONGLONG g_appliedPowerSequence = 0;
static ULONGLONG g_appliedPowerTick = 0;
static ULONGLONG g_appliedPowerGeneration = 0;
static ULONGLONG g_appliedFullTick = 0;
static ULONGLONG g_appliedFullGeneration = 0;
static bool g_appliedComparison = false;
static ULONGLONG g_externalPowerPollTick = 0;
static PDH_HQUERY g_powerCounterQuery = nullptr;
static PDH_HCOUNTER g_windowsSystemPowerCounter = nullptr;
static PDH_HCOUNTER g_windowsRaplPackageCounter = nullptr;
static bool g_powerCountersReady = false;
static bool g_raplBaselineReady = false;
static bool g_loggedWindowsSystemPower = false;
static bool g_loggedWindowsRaplPower = false;
static float g_cpuFanRpm = 0.0f;           // CPU fan speed in RPM
static float g_gpuFanRpm = 0.0f;           // GPU fan speed in RPM
static float g_systemFanRpm = 0.0f;        // ASUS middle/system fan speed in RPM
static float g_gpuMemTemp = 0.0f;          // GPU memory temperature in Celsius
static float g_diskTemp = 0.0f;            // Max SSD/NVMe temperature in Celsius
static float g_memoryTemp = 0.0f;          // Max DIMM temperature in Celsius
static float g_diskActivityPercent = 0.0f;
static float g_networkUtilizationPercent = 0.0f;

struct PowerSensorCandidate {
    std::string hardwareName;
    std::string sensorName;
    std::string path;
};
static std::vector<PowerSensorCandidate> g_powerSensorCandidates;

struct LhwmStatsSnapshot {
    bool valid = false;
    unsigned long long generation = 0;
    bool cpuTemperatureExpected = false;
    bool gpuTemperatureExpected = false;
    float lhwmCpuTemp = 0.0f;
    float gpuTemp = 0.0f;
    float gpuUsage = 0.0f;
    float vramUsed = 0.0f;
    float vramTotal = 0.0f;
    float cpuPower = 0.0f;
    float cpuMemoryPower = 0.0f;
    float cpuPlatformPower = 0.0f;
    float gpuPower = 0.0f;
    float discreteGpuPower = 0.0f;
    float acInputPower = 0.0f;
    float batteryChargePower = 0.0f;
    float batteryDischargePower = 0.0f;
    float totalSystemPower = 0.0f;
    float cpuFanRpm = 0.0f;
    float gpuFanRpm = 0.0f;
    float systemFanRpm = 0.0f;
    float gpuMemTemp = 0.0f;
    float diskTemp = 0.0f;
    float memoryTemp = 0.0f;
    float diskActivityPercent = 0.0f;
    float networkUtilizationPercent = 0.0f;
    float cpuClockMHz = 0.0f;
    float gpuCoreClockMHz = 0.0f;
    std::string acInputPowerSourceName;
    std::string totalSystemPowerSourceName;
};
static std::mutex g_asyncLhwmStatsMutex;
static LhwmStatsSnapshot g_asyncLhwmStatsSnapshot;
static std::atomic<bool> g_asyncLhwmPollInFlight{false};
static std::atomic<unsigned long long> g_asyncLhwmStatsSequence{0};
static std::atomic<unsigned long long> g_asyncLhwmStatsSampleTick{0};
static std::atomic<ULONGLONG> g_asyncLhwmPollStartTick{0};

// LibreHardwareMonitor ultimately calls vendor libraries such as NVIDIA NVML.
// They must not be entered concurrently, or while a GPU is transitioning through
// sleep/resume.  The worker polls remain asynchronous to the render loop, but all
// vendor calls are serialized here.
static std::mutex g_lhwmCallMutex;
static std::atomic<bool> g_lhwmReadsPaused{false};
static std::atomic<ULONGLONG> g_lhwmResumeReadyTick{0};
static std::atomic<bool> g_lhwmNativeFaulted{false};
static std::atomic<DWORD> g_lhwmNativeFaultCode{0};
static std::atomic<bool> g_lhwmRescanRequested{false};
static std::atomic<bool> g_lhwmDeviceRecoveryPending{false};
static std::atomic<ULONGLONG> g_lhwmInvalidCoreSensorsSinceTick{0};
static std::atomic<ULONGLONG> g_lhwmLastAutomaticRescanTick{0};
static std::atomic<bool> g_lhwmProcessRestartRequested{false};
static std::atomic<unsigned long long> g_lhwmGeneration{1};
static bool g_lhwmHasHealthySnapshot = false; // main thread
static bool g_lhwmRecoveryRestartAttempted = false; // inherited by replacement
static bool g_lhwmFaultHandled = false; // main thread
static std::thread g_lhwmInitThread;
static std::thread g_asyncLhwmPollThread;
static std::thread g_comparisonPowerPollThread;
static std::mutex g_asyncLhwmWorkerMutex;
static std::condition_variable g_asyncLhwmWorkerCv;
static std::function<void()> g_asyncLhwmWorkerJob;
static bool g_asyncLhwmWorkerJobPending = false;
static bool g_asyncLhwmWorkerStop = false;
static std::mutex g_comparisonPowerWorkerMutex;
static std::condition_variable g_comparisonPowerWorkerCv;
static std::function<void()> g_comparisonPowerWorkerJob;
static bool g_comparisonPowerWorkerJobPending = false;
static bool g_comparisonPowerWorkerStop = false;
static constexpr ULONGLONG kLhwmResumeCooldownMs = 15000;
static constexpr ULONGLONG kLhwmDeviceRecoveryDelayMs = 10000;
static constexpr ULONGLONG kLhwmInvalidSensorRescanMs = 15000;
static constexpr ULONGLONG kLhwmAutomaticRescanCooldownMs = 60000;
static constexpr ULONGLONG kLhwmPollHangTimeoutMs = 30000;

enum class LhwmRecoveryAction {
    None,
    Rescan,
    RestartProcess,
};

static LhwmRecoveryAction DecideLhwmRecoveryAction(
    ULONGLONG now,
    bool pollInFlight,
    ULONGLONG pollStartTick,
    bool deviceRecoveryPending,
    ULONGLONG deviceRecoveryReadyTick,
    ULONGLONG invalidCoreSensorsSinceTick,
    ULONGLONG lastAutomaticRescanTick)
{
    if (pollInFlight && pollStartTick != 0 && now >= pollStartTick &&
        now - pollStartTick >= kLhwmPollHangTimeoutMs) {
        return LhwmRecoveryAction::RestartProcess;
    }
    if (pollInFlight)
        return LhwmRecoveryAction::None;

    if (deviceRecoveryPending && deviceRecoveryReadyTick != 0 &&
        now >= deviceRecoveryReadyTick) {
        return LhwmRecoveryAction::Rescan;
    }

    const bool rescanCooldownElapsed =
        lastAutomaticRescanTick == 0 || now < lastAutomaticRescanTick ||
        now - lastAutomaticRescanTick >= kLhwmAutomaticRescanCooldownMs;
    if (invalidCoreSensorsSinceTick != 0 &&
        now >= invalidCoreSensorsSinceTick &&
        now - invalidCoreSensorsSinceTick >= kLhwmInvalidSensorRescanMs &&
        rescanCooldownElapsed) {
        return LhwmRecoveryAction::Rescan;
    }
    return LhwmRecoveryAction::None;
}

// CPU / GPU core clock options and live values (MHz) + sparkline history
static std::vector<std::pair<std::string, std::string>> g_cpuClockOpts;
static float g_cpuClockMHz = 0.f;
static float g_gpuCoreClockMHz = 0.f;
static float g_cpuSpark[FREQ_SPARK_LEN];
static int   g_cpuSparkN = 0;
static float g_gpuSpark[FREQ_SPARK_LEN];
static int   g_gpuSparkN = 0;

static float QueryCpuClockMHzFallback();
static bool ValidLaptopPowerValue(float value);

static void InitWindowsPowerCounters()
{
    if (g_powerCountersReady)
        return;
    g_powerCountersReady = true;

    if (PdhOpenQueryW(nullptr, 0, &g_powerCounterQuery) != ERROR_SUCCESS)
        return;

    if (PdhAddEnglishCounterW(g_powerCounterQuery,
                              L"\\Power Meter(Power Meter (0))\\Power",
                              0, &g_windowsSystemPowerCounter) != ERROR_SUCCESS) {
        g_windowsSystemPowerCounter = nullptr;
    }
    if (PdhAddEnglishCounterW(g_powerCounterQuery,
                              L"\\Energy Meter(RAPL_Package0_PKG)\\Power",
                              0, &g_windowsRaplPackageCounter) != ERROR_SUCCESS) {
        g_windowsRaplPackageCounter = nullptr;
    }

    if (!g_windowsSystemPowerCounter && !g_windowsRaplPackageCounter) {
        PdhCloseQuery(g_powerCounterQuery);
        g_powerCounterQuery = nullptr;
        return;
    }

    // The first scheduled poll establishes the baseline for the RAPL rate.
}

static bool ReadPdhPowerCounter(PDH_HCOUNTER counter, float divisor, float* wattsOut)
{
    if (!counter || !wattsOut)
        return false;
    PDH_FMT_COUNTERVALUE value = {};
    DWORD type = 0;
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE, &type, &value) != ERROR_SUCCESS ||
        value.CStatus != ERROR_SUCCESS || !std::isfinite(value.doubleValue)) {
        return false;
    }
    const float watts = static_cast<float>(value.doubleValue / divisor);
    if (!ValidLaptopPowerValue(watts))
        return false;
    *wattsOut = watts;
    return true;
}

static void PollWindowsPowerCounters()
{
    InitWindowsPowerCounters();
    // A disappearing PDH meter must not hold priority indefinitely.
    if (g_totalSystemPowerSourceName == "Windows Power Meter") {
        g_totalSystemPower = 0.0f;
        g_totalSystemPowerSourceName.clear();
    }
    if (g_cpuUsesRapl)
        g_cpuPower = 0.0f;
    g_windowsRaplPackagePower = 0.0f;
    g_raplTick = 0;
    if (!g_powerCounterQuery || PdhCollectQueryData(g_powerCounterQuery) != ERROR_SUCCESS) {
        g_raplBaselineReady = false;
        return;
    }

    float watts = 0.0f;
    // Windows Power Meter reports watts. On this G815LR the counter is
    // registered but currently returns zero; keep the path active for BIOS or
    // driver revisions that expose the actual platform meter.
    if (ReadPdhPowerCounter(g_windowsSystemPowerCounter, 1.0f, &watts)) {
        g_totalSystemPower = watts;
        g_totalSystemPowerSourceName = "Windows Power Meter";
        if (!g_loggedWindowsSystemPower) {
            LogLine("Windows Power Meter active: %.1f W", watts);
            g_loggedWindowsSystemPower = true;
        }
    }

    // Back-to-back baseline and rate reads can yield spurious startup spikes.
    // Wait a full polling interval without delaying the direct system meter.
    if (!g_raplBaselineReady) {
        g_raplBaselineReady = true;
        return;
    }
    // Energy Meter's RAPL Power counter is exposed in milliwatts.
    if (ReadPdhPowerCounter(g_windowsRaplPackageCounter, 1000.0f, &watts)) {
        g_windowsRaplPackagePower = watts;
        g_raplTick = GetTickCount64();
        if (!ValidLaptopPowerValue(g_cpuPower)) {
            g_cpuPower = watts;
            g_cpuUsesRapl = true;
            if (!g_appliedPowerTick) {
                ++g_appliedPowerSequence;
            }
        }
        if (!g_loggedWindowsRaplPower) {
            LogLine("Windows Energy Meter RAPL active: %.1f W", watts);
            g_loggedWindowsRaplPower = true;
        }
    }
}

static void ShutdownWindowsPowerCounters()
{
    g_raplBaselineReady = false;
    if (g_powerCounterQuery)
        PdhCloseQuery(g_powerCounterQuery);
    g_powerCounterQuery = nullptr;
    g_windowsSystemPowerCounter = nullptr;
    g_windowsRaplPackageCounter = nullptr;
}

static bool FreqPathValid(const char* p, const std::vector<std::pair<std::string, std::string>>& opts)
{
    if (!p || !p[0]) return false;
    for (const auto& e : opts)
        if (e.second == p) return true;
    return false;
}

static void ValidateFrequencyPaths()
{
    if (!FreqPathValid(g_Config.cpuFreqPath, g_cpuClockOpts))
        g_Config.cpuFreqPath[0] = '\0';
    if (!g_Config.cpuFreqPath[0] && !g_cpuClockOpts.empty())
        snprintf(g_Config.cpuFreqPath, sizeof(g_Config.cpuFreqPath), "%s", g_cpuClockOpts[0].second.c_str());
    if (g_gpuCount > 0 && g_Config.selectedGpu >= 0 && g_Config.selectedGpu < g_gpuCount) {
        GpuInfo& g = g_gpuList[g_Config.selectedGpu];
        if (!FreqPathValid(g_Config.gpuCoreFreqPath, g.coreClockOpts))
            g_Config.gpuCoreFreqPath[0] = '\0';
        if (!g_Config.gpuCoreFreqPath[0] && !g.coreClockOpts.empty())
            snprintf(g_Config.gpuCoreFreqPath, sizeof(g_Config.gpuCoreFreqPath), "%s", g.coreClockOpts[0].second.c_str());
    } else {
        g_Config.gpuCoreFreqPath[0] = '\0';
    }
}

static void SparkPush(float* buf, int& n, int cap, float v)
{
    if (cap <= 0) return;
    if (n < cap)
        buf[n++] = v;
    else {
        memmove(buf, buf + 1, (size_t)(cap - 1) * sizeof(float));
        buf[cap - 1] = v;
    }
}

using LhwmSensorMap = decltype(LHWM::GetHardwareSensorMap());

static float CallLhwmSensorValueCpp(const char* path, bool* cppException)
{
    if (cppException) *cppException = false;
    try {
        return LHWM::GetSensorValue(std::string(path ? path : ""));
    } catch (...) {
        if (cppException) *cppException = true;
        return 0.0f;
    }
}

static float CallLhwmSensorValueGuarded(const char* path,
                                        bool* cppException,
                                        DWORD* exceptionCode)
{
    if (exceptionCode) *exceptionCode = 0;
#if defined(_MSC_VER)
    __try {
        return CallLhwmSensorValueCpp(path, cppException);
    } __except((exceptionCode ? *exceptionCode = GetExceptionCode() : 0,
                EXCEPTION_EXECUTE_HANDLER)) {
        return 0.0f;
    }
#else
    return CallLhwmSensorValueCpp(path, cppException);
#endif
}

static bool FillLhwmSensorMapCpp(void* output)
{
    try {
        *static_cast<LhwmSensorMap*>(output) = LHWM::GetHardwareSensorMap();
        return true;
    } catch (...) {
        return false;
    }
}

static bool FillLhwmSensorMapGuarded(void* output, DWORD* exceptionCode)
{
    if (exceptionCode) *exceptionCode = 0;
#if defined(_MSC_VER)
    __try {
        return FillLhwmSensorMapCpp(output);
    } __except((exceptionCode ? *exceptionCode = GetExceptionCode() : 0,
                EXCEPTION_EXECUTE_HANDLER)) {
        return false;
    }
#else
    return FillLhwmSensorMapCpp(output);
#endif
}

static void QuarantineLhwmAfterNativeFault(DWORD code, const char* operation)
{
    g_lhwmNativeFaultCode.store(code, std::memory_order_release);
    const bool firstFault = !g_lhwmNativeFaulted.exchange(true, std::memory_order_acq_rel);
    g_lhwmAvailable.store(false, std::memory_order_release);
    g_lhwmReadsPaused.store(true, std::memory_order_release);
    if (firstFault) {
        g_lhwmGeneration.fetch_add(1, std::memory_order_acq_rel);
        LogLine("LibreHardwareMonitor native fault quarantined: operation=%s code=0x%08lX",
                operation ? operation : "unknown", (unsigned long)code);
    }
}

static bool LhwmReadsAllowed()
{
    if (g_lhwmNativeFaulted.load(std::memory_order_acquire) ||
        g_lhwmReadsPaused.load(std::memory_order_acquire))
        return false;
    const ULONGLONG readyTick = g_lhwmResumeReadyTick.load(std::memory_order_acquire);
    return readyTick == 0 || GetTickCount64() >= readyTick;
}

static bool IsCurrentLhwmSample(unsigned long long generation)
{
    return generation == g_lhwmGeneration.load(std::memory_order_acquire) &&
        g_lhwmAvailable.load(std::memory_order_acquire) && LhwmReadsAllowed();
}

static bool ShouldRestartFaultedLhwm(bool previouslyHealthy, bool attempted)
{
    return previouslyHealthy && !attempted;
}

static float ReadLhwmSensorValue(const std::string& path)
{
    if (path.empty() || !g_lhwmAvailable.load(std::memory_order_acquire) ||
        !LhwmReadsAllowed())
        return 0.0f;

    std::lock_guard<std::mutex> lock(g_lhwmCallMutex);
    if (!g_lhwmAvailable.load(std::memory_order_acquire) || !LhwmReadsAllowed())
        return 0.0f;

    try {
        bool cppException = false;
        DWORD nativeException = 0;
        const float value = CallLhwmSensorValueGuarded(
            path.c_str(), &cppException, &nativeException);
        if (nativeException != 0) {
            QuarantineLhwmAfterNativeFault(nativeException, "GetSensorValue");
            return 0.0f;
        }
        if (cppException)
            return 0.0f;
        return std::isfinite(value) ? value : 0.0f;
    } catch (...) {
        return 0.0f;
    }
}

static void PauseLhwmReadsForSuspend()
{
    g_lhwmReadsPaused.store(true, std::memory_order_release);
    g_lhwmGeneration.fetch_add(1, std::memory_order_acq_rel);
    const bool idle = g_lhwmCallMutex.try_lock();
    if (idle)
        g_lhwmCallMutex.unlock();
    LogLine("LibreHardwareMonitor polling paused for power suspend: activeCall=%d",
            idle ? 0 : 1);
}

static void SetPowerRecoveryStatus(PowerRecoveryStatus status, const char* reason)
{
    const PowerRecoveryStatus previous =
        g_PowerRecoveryStatus.exchange(status, std::memory_order_acq_rel);
    g_PowerRecoveryStatusTick = GetTickCount64();
    if (status == PowerRecoveryStatus::Recovering)
        g_PowerRecoveryStartedTick = g_PowerRecoveryStatusTick;
    if (previous != status) {
        LogLine("Power recovery status: state=%d reason=%s",
                static_cast<int>(status), reason ? reason : "N/A");
        if (HWND tray = g_trayHwnd.load(std::memory_order_acquire))
            PostMessageW(tray, WM_APP_TRAY_RECOVERY_STATUS,
                         static_cast<WPARAM>(status), 0);
    }
}

static void UpdatePowerRecoveryStatus()
{
    const PowerRecoveryStatus status =
        g_PowerRecoveryStatus.load(std::memory_order_acquire);
    const ULONGLONG now = GetTickCount64();
    if (status == PowerRecoveryStatus::Recovering &&
        g_PowerRecoveryStartedTick != 0 &&
        now - g_PowerRecoveryStartedTick >= 45000) {
        SetPowerRecoveryStatus(PowerRecoveryStatus::Failed,
                               "no fresh hardware snapshot within 45 seconds");
    } else if (status == PowerRecoveryStatus::Recovered &&
               g_PowerRecoveryStatusTick != 0 &&
               now - g_PowerRecoveryStatusTick >= 8000) {
        g_PowerRecoveryStatus.store(PowerRecoveryStatus::Idle,
                                    std::memory_order_release);
    }
}

static void DelayLhwmReadsAfterResume()
{
    g_lhwmGeneration.fetch_add(1, std::memory_order_acq_rel);
    SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                           "Windows power resume");
    if (g_lhwmNativeFaulted.load(std::memory_order_acquire)) {
        SetPowerRecoveryStatus(PowerRecoveryStatus::Failed,
                               "hardware provider remains quarantined");
        return;
    }
    g_lhwmReadsPaused.store(false, std::memory_order_release);
    g_lhwmResumeReadyTick.store(GetTickCount64() + kLhwmResumeCooldownMs,
                                std::memory_order_release);
    LogLine("LibreHardwareMonitor polling delayed %llu ms after power resume",
            kLhwmResumeCooldownMs);
}

static void ScheduleLhwmRecoveryAfterDisplayChange()
{
    const ULONGLONG now = GetTickCount64();
    const bool firstRequest =
        !g_lhwmDeviceRecoveryPending.exchange(true, std::memory_order_acq_rel);
    g_lhwmReadsPaused.store(true, std::memory_order_release);
    g_lhwmGeneration.fetch_add(1, std::memory_order_acq_rel);
    g_lhwmResumeReadyTick.store(now + kLhwmDeviceRecoveryDelayMs,
                                std::memory_order_release);
    SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                           "graphics driver/display topology changed");
    if (firstRequest) {
        LogLine("LibreHardwareMonitor recovery scheduled after display change: delay=%llu ms",
                kLhwmDeviceRecoveryDelayMs);
    }
}

static void ResumeLhwmReadsWhenReady()
{
    const ULONGLONG readyTick = g_lhwmResumeReadyTick.load(std::memory_order_acquire);
    if (readyTick != 0 && GetTickCount64() >= readyTick) {
        g_lhwmResumeReadyTick.store(0, std::memory_order_release);
        const bool deviceRecovery =
            g_lhwmDeviceRecoveryPending.exchange(false, std::memory_order_acq_rel);
        if (g_lhwmNativeFaulted.load(std::memory_order_acquire))
            return; // A rescan cannot repair a faulted vendor library instance.
        if (deviceRecovery) {
            g_lhwmRescanRequested.store(true, std::memory_order_release);
            g_lhwmLastAutomaticRescanTick.store(GetTickCount64(),
                                                std::memory_order_release);
        }
        g_lhwmReadsPaused.store(false, std::memory_order_release);
        LogLine("LibreHardwareMonitor polling resumed after power recovery");
    }
}

static void DrawMiniSpark(const char* id, const float* hist, int n, float mhz, ImVec2 sz)
{
    if (n >= 2) {
        ImGui::PushStyleColor(ImGuiCol_PlotLines, ImVec4(0.33f, 0.82f, 0.52f, 1.f));
        ImGui::PlotLines(id, hist, n, 0, nullptr, FLT_MAX, FLT_MAX, sz);
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (mhz > 0.f)
        ImGui::TextColored(ImVec4(.72f, .72f, .76f, 1), "%.0f MHz", mhz);
    else
        ImGui::TextColored(ImVec4(.45f, .45f, .50f, 1), "--- MHz");
}

// Inline spark + MHz for horizontal / Steam rows: ImGui SameLine top-aligns widgets, so we
// vertically center the framed PlotLines and the Text block against each other.
static void InlineFreqSparkMHz(const char* plotId, const float* hist, int n, float mhz,
                               ImVec2 plotInnerPx, float gapAfterPlot, const ImVec4& txtCol)
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.f, 2.f));
    const ImGuiStyle& st = ImGui::GetStyle();
    const float plotFrameH = plotInnerPx.y + st.FramePadding.y * 2.f;
    const float textH = ImGui::GetTextLineHeight();
    const float rowH = plotFrameH > textH ? plotFrameH : textH;
    const float rowTop = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(rowTop + (rowH - plotFrameH) * 0.5f);
    ImGui::PushStyleColor(ImGuiCol_PlotLines, ImVec4(0.33f, 0.82f, 0.52f, 1.f));
    ImGui::PlotLines(plotId, hist, n, 0, nullptr, FLT_MAX, FLT_MAX, plotInnerPx);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImGui::SameLine(0, gapAfterPlot);
    ImGui::SetCursorPosY(rowTop + (rowH - textH) * 0.5f);
    ImGui::TextColored(txtCol, "%.0f MHz", mhz);
}

static float GameppPresetScale(int preset)
{
    static const float kScales[] = { 0.76f, 0.88f, 1.00f, 1.16f, 1.34f };
    if (preset < 0) preset = 0;
    if (preset > 4) preset = 4;
    return kScales[preset];
}

// ── DX11 ──
static ID3D11Device*           g_pd3dDevice        = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext  = nullptr;
static IDXGISwapChain*         g_pSwapChain        = nullptr;
static ID3D11RenderTargetView* g_pRenderTargetView = nullptr;
static ImGuiContext*           g_MainImGuiContext  = nullptr;

struct LiveSettingsRenderState {
    HWND hwnd = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* deviceContext = nullptr;
    IDXGISwapChain* swapChain = nullptr;
    ID3D11RenderTargetView* renderTarget = nullptr;
    ImGuiContext* imguiContext = nullptr;
    ImFont* font = nullptr;
    float dpiScale = 1.0f;
    UINT pendingWidth = 0;
    UINT pendingHeight = 0;
    bool resizePending = false;
    bool dpiRebuildPending = false;
    bool win32BackendInitialized = false;
    bool dx11BackendInitialized = false;
};

static LiveSettingsRenderState g_LiveSettingsWindow;

static ID3D11ShaderResourceView* g_texGitHub = nullptr;
static ID3D11ShaderResourceView* g_texKofi   = nullptr;

static bool LoadTextureFromMemory(const unsigned char* data, size_t dataSize,
                                  ID3D11ShaderResourceView** outSrv)
{
    if (!data || dataSize == 0 || !g_pd3dDevice || !outSrv) return false;

    IWICImagingFactory* factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return false;

    IWICStream* stream = nullptr;
    hr = factory->CreateStream(&stream);
    if (FAILED(hr)) { factory->Release(); return false; }

    hr = stream->InitializeFromMemory(const_cast<BYTE*>(data), (DWORD)dataSize);
    if (FAILED(hr)) { stream->Release(); factory->Release(); return false; }

    IWICBitmapDecoder* decoder = nullptr;
    hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
    stream->Release();
    if (FAILED(hr)) { factory->Release(); return false; }

    IWICBitmapFrameDecode* frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    decoder->Release();
    if (FAILED(hr)) { factory->Release(); return false; }

    IWICFormatConverter* converter = nullptr;
    hr = factory->CreateFormatConverter(&converter);
    if (FAILED(hr)) { frame->Release(); factory->Release(); return false; }

    hr = converter->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                               nullptr, 0.f, WICBitmapPaletteTypeCustom);
    frame->Release();
    if (FAILED(hr)) { converter->Release(); factory->Release(); return false; }

    UINT w = 0, h = 0;
    converter->GetSize(&w, &h);
    if (w == 0 || h == 0) {
        converter->Release();
        factory->Release();
        return false;
    }

    std::vector<BYTE> pixels((size_t)w * (size_t)h * 4);
    hr = converter->CopyPixels(nullptr, w * 4, (UINT)pixels.size(), pixels.data());
    converter->Release();
    factory->Release();
    if (FAILED(hr)) return false;

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub = {};
    sub.pSysMem = pixels.data();
    sub.SysMemPitch = w * 4;

    ID3D11Texture2D* tex = nullptr;
    hr = g_pd3dDevice->CreateTexture2D(&desc, &sub, &tex);
    if (FAILED(hr)) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;

    hr = g_pd3dDevice->CreateShaderResourceView(tex, &srvDesc, outSrv);
    tex->Release();
    return SUCCEEDED(hr);
}

static bool LoadTextureFromResource(int resId, ID3D11ShaderResourceView** outSrv)
{
    if (!g_hInstance || !outSrv) return false;
    HRSRC res = FindResource(g_hInstance, MAKEINTRESOURCE(resId), RT_RCDATA);
    if (!res) return false;
    HGLOBAL mem = LoadResource(g_hInstance, res);
    if (!mem) return false;
    DWORD size = SizeofResource(g_hInstance, res);
    const void* data = LockResource(mem);
    if (!data || size == 0) return false;
    return LoadTextureFromMemory(static_cast<const unsigned char*>(data), size, outSrv);
}

[[maybe_unused]] static void InitHeaderIconTextures()
{
    if (!g_texGitHub)
        LoadTextureFromResource(IDR_GITHUB_ICON, &g_texGitHub);
    if (!g_texKofi)
        LoadTextureFromResource(IDR_KOFI_ICON, &g_texKofi);
}

static void ReleaseHeaderIconTextures()
{
    if (g_texGitHub) { g_texGitHub->Release(); g_texGitHub = nullptr; }
    if (g_texKofi)   { g_texKofi->Release();   g_texKofi   = nullptr; }
}

// ── Hotkey listener state ──
static int  g_listeningFor = 0;   // 0=none, 1=toggle, 2=exit, 3=layout switch

// ═══════════════════════════════════════════════════════════════════════════
// Forward declarations
// ═══════════════════════════════════════════════════════════════════════════
bool    CreateDeviceD3D(HWND);
void    CleanupDeviceD3D();
bool    CreateRenderTarget();
void    CleanupRenderTarget();
void    AddTrayIcon();
void    RemoveTrayIcon();
void    UpdateTrayTooltip();
void    SwitchToOverlay();
void    SwitchToConfig();
void    ShutdownBackends();
bool    InitBackends();
void    ApplyStyle();
static bool ShowLiveSettingsWindow();
static void RenderLiveSettingsWindow();
static void DestroyLiveSettingsWindow();
static float GetCpuUsage();

LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK LiveSettingsWndProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK TrayWndProc(HWND, UINT, WPARAM, LPARAM);
static void TrayThreadMain();
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
    HWND, UINT, WPARAM, LPARAM);

// ═══════════════════════════════════════════════════════════════════════════
// Utility: key name from VK code
// ═══════════════════════════════════════════════════════════════════════════
static const char* GetKeyName(int vk)
{
    static char buf[64];
    switch (vk) {
        case VK_INSERT: return "插入键";
        case VK_DELETE: return "删除键";
        case VK_HOME: return "主页键";
        case VK_END: return "结束键";
        case VK_PRIOR: return "向上翻页";
        case VK_NEXT: return "向下翻页";
        case VK_ESCAPE: return "退出键";
        case VK_SPACE: return "空格键";
        case VK_RETURN: return "回车键";
        case VK_TAB: return "制表键";
        case VK_BACK: return "退格键";
        case VK_LEFT: return "左方向键";
        case VK_RIGHT: return "右方向键";
        case VK_UP: return "上方向键";
        case VK_DOWN: return "下方向键";
    }
    UINT sc = MapVirtualKey(vk, MAPVK_VK_TO_VSC);
    LONG lp = sc << 16;

    // Extended-key flag for nav keys
    switch (vk) {
        case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
        case VK_PRIOR:  case VK_NEXT:
        case VK_LEFT:   case VK_RIGHT:  case VK_UP:   case VK_DOWN:
        case VK_NUMLOCK: case VK_SNAPSHOT: case VK_CANCEL:
            lp |= (1 << 24);
            break;
    }

    if (GetKeyNameTextA(lp, buf, sizeof(buf)) > 0)
        return buf;
    snprintf(buf, sizeof(buf), "0x%02X", vk);
    return buf;
}

// ═══════════════════════════════════════════════════════════════════════════
// Admin check
// ═══════════════════════════════════════════════════════════════════════════
static bool IsRunningAsAdmin()
{
    BOOL isAdmin = FALSE;
    PSID adminGroup = nullptr;
    SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
    
    if (AllocateAndInitializeSid(&ntAuth, 2,
            SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
            0, 0, 0, 0, 0, 0, &adminGroup))
    {
        CheckTokenMembership(nullptr, adminGroup, &isAdmin);
        FreeSid(adminGroup);
    }
    return isAdmin != FALSE;
}

static bool QueryProcessElevation(HANDLE process, bool* elevatedOut)
{
    if (!process || !elevatedOut)
        return false;
    *elevatedOut = false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION elevation = {};
    DWORD returned = 0;
    const bool success = GetTokenInformation(
        token, TokenElevation, &elevation, sizeof(elevation), &returned) != FALSE;
    CloseHandle(token);
    if (success)
        *elevatedOut = elevation.TokenIsElevated != FALSE;
    return success;
}

static bool IsVerifiedExistingInstanceWindow(HWND window)
{
    if (!window || !IsWindow(window))
        return false;
    char className[64] = {};
    if (GetClassNameA(window, className, static_cast<int>(sizeof(className))) <= 0 ||
        strcmp(className, "FPSOverlay") != 0) {
        return false;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId == 0 || processId == GetCurrentProcessId())
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process)
        return false;

    std::vector<wchar_t> existingPath(32768, L'\0');
    DWORD existingLength = static_cast<DWORD>(existingPath.size());
    const bool haveExistingPath = QueryFullProcessImageNameW(
        process, 0, existingPath.data(), &existingLength) != FALSE;
    bool existingElevated = false;
    const bool haveElevation = QueryProcessElevation(process, &existingElevated);
    CloseHandle(process);
    bool currentElevated = false;
    if (!haveExistingPath || !haveElevation ||
        !QueryProcessElevation(GetCurrentProcess(), &currentElevated) ||
        existingElevated != currentElevated) {
        return false;
    }

    std::vector<wchar_t> currentPath(32768, L'\0');
    const DWORD currentLength = GetModuleFileNameW(
        nullptr, currentPath.data(), static_cast<DWORD>(currentPath.size()));
    if (currentLength == 0 || currentLength >= currentPath.size())
        return false;
    return _wcsicmp(existingPath.data(), currentPath.data()) == 0;
}

static HWND FindVerifiedExistingInstanceWindow()
{
    HWND after = nullptr;
    while ((after = FindWindowExA(nullptr, after, "FPSOverlay", nullptr)) != nullptr) {
        if (IsVerifiedExistingInstanceWindow(after))
            return after;
    }
    return nullptr;
}

static PSECURITY_DESCRIPTOR BuildSingletonSecurityDescriptor()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return nullptr;
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    std::vector<BYTE> tokenUser(bytes);
    if (bytes == 0 || !GetTokenInformation(
            token, TokenUser, tokenUser.data(), bytes, &bytes)) {
        CloseHandle(token);
        return nullptr;
    }
    CloseHandle(token);

    LPWSTR sidText = nullptr;
    const auto* user = reinterpret_cast<const TOKEN_USER*>(tokenUser.data());
    if (!ConvertSidToStringSidW(user->User.Sid, &sidText))
        return nullptr;
    const wchar_t* integrity = IsRunningAsAdmin() ? L"HI" : L"ME";
    const std::wstring sddl =
        std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;") + sidText +
        L")S:(ML;;NW;;;" + integrity + L")";
    LocalFree(sidText);

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        return nullptr;
    }
    return descriptor;
}

// ═══════════════════════════════════════════════════════════════════════════
// Windows logon auto-start task
// ═══════════════════════════════════════════════════════════════════════════
static constexpr wchar_t kAutoLaunchTaskName[] = L"FPS Overlay";
static bool g_autoLaunchTaskReady = false;
static char g_autoLaunchStatus[160] = "尚未检查";

template <typename T>
static void ReleaseCom(T*& value)
{
    if (value) {
        value->Release();
        value = nullptr;
    }
}

static bool OpenTaskScheduler(ITaskService** serviceOut,
                              ITaskFolder** rootOut,
                              bool* uninitComOut)
{
    if (!serviceOut || !rootOut || !uninitComOut)
        return false;
    *serviceOut = nullptr;
    *rootOut = nullptr;
    *uninitComOut = false;

    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(init)) {
        *uninitComOut = true;
    } else if (init != RPC_E_CHANGED_MODE) {
        return false;
    }

    ITaskService* service = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITaskService, reinterpret_cast<void**>(&service));
    if (FAILED(hr) || !service) {
        if (*uninitComOut) CoUninitialize();
        *uninitComOut = false;
        return false;
    }

    hr = service->Connect(_variant_t(), _variant_t(), _variant_t(), _variant_t());
    if (FAILED(hr)) {
        ReleaseCom(service);
        if (*uninitComOut) CoUninitialize();
        *uninitComOut = false;
        return false;
    }

    ITaskFolder* root = nullptr;
    hr = service->GetFolder(_bstr_t(L"\\"), &root);
    if (FAILED(hr) || !root) {
        ReleaseCom(service);
        if (*uninitComOut) CoUninitialize();
        *uninitComOut = false;
        return false;
    }

    *serviceOut = service;
    *rootOut = root;
    return true;
}

static bool QueryAutoLaunchTask(bool* enabledOut)
{
    if (enabledOut)
        *enabledOut = false;
    ITaskService* service = nullptr;
    ITaskFolder* root = nullptr;
    bool uninitCom = false;
    if (!OpenTaskScheduler(&service, &root, &uninitCom))
        return false;

    IRegisteredTask* task = nullptr;
    const HRESULT hr = root->GetTask(_bstr_t(kAutoLaunchTaskName), &task);
    VARIANT_BOOL enabled = VARIANT_FALSE;
    const bool exists = SUCCEEDED(hr) && task;
    if (exists && enabledOut && SUCCEEDED(task->get_Enabled(&enabled)))
        *enabledOut = enabled == VARIANT_TRUE;

    ReleaseCom(task);
    ReleaseCom(root);
    ReleaseCom(service);
    if (uninitCom) CoUninitialize();
    return exists;
}

static bool IsAutoLaunchTaskEnabled()
{
    bool enabled = false;
    return QueryAutoLaunchTask(&enabled) && enabled;
}

static bool IsAutoLaunchTaskCurrentExecutable()
{
    InitConfigPath();
    if (g_executablePathWide.empty())
        return false;

    ITaskService* service = nullptr;
    ITaskFolder* root = nullptr;
    bool uninitCom = false;
    if (!OpenTaskScheduler(&service, &root, &uninitCom))
        return false;

    IRegisteredTask* task = nullptr;
    const HRESULT hr = root->GetTask(_bstr_t(kAutoLaunchTaskName), &task);
    BSTR xml = nullptr;
    const bool current = SUCCEEDED(hr) && task &&
        SUCCEEDED(task->get_Xml(&xml)) && xml &&
        wcsstr(xml, g_executablePathWide.c_str()) != nullptr;

    if (xml) SysFreeString(xml);
    ReleaseCom(task);
    ReleaseCom(root);
    ReleaseCom(service);
    if (uninitCom) CoUninitialize();
    return current;
}

static bool SetAutoLaunchTaskEnabled(bool enabled)
{
    if (!IsRunningAsAdmin())
        return false;

    ITaskService* service = nullptr;
    ITaskFolder* root = nullptr;
    bool uninitCom = false;
    if (!OpenTaskScheduler(&service, &root, &uninitCom))
        return false;

    bool success = false;
    if (!enabled) {
        if (!QueryAutoLaunchTask(nullptr)) {
            success = true;
        } else {
            success = SUCCEEDED(root->DeleteTask(_bstr_t(kAutoLaunchTaskName), 0));
        }
        if (success) {
            WriteIniStr("App", "AutoLaunchTaskPath", "");
            LogLine("Windows auto-start disabled");
        }
        ReleaseCom(root);
        ReleaseCom(service);
        if (uninitCom) CoUninitialize();
        return success;
    }

    InitConfigPath();
    const std::wstring& exePath = g_executablePathWide;
    const std::string exePathUtf8 = WideToUtf8PathText(exePath);
    wchar_t userName[256] = {};
    DWORD userNameChars = ARRAYSIZE(userName);
    if (exePath.empty() || exePathUtf8.empty() ||
        !GetUserNameW(userName, &userNameChars)) {
        ReleaseCom(root);
        ReleaseCom(service);
        if (uninitCom) CoUninitialize();
        return false;
    }

    const std::wstring workingDirectory =
        std::filesystem::path(exePath).parent_path().wstring();

    ITaskDefinition* definition = nullptr;
    IRegistrationInfo* registration = nullptr;
    IPrincipal* principal = nullptr;
    ITaskSettings* settings = nullptr;
    ITriggerCollection* triggers = nullptr;
    ITrigger* trigger = nullptr;
    ILogonTrigger* logonTrigger = nullptr;
    IActionCollection* actions = nullptr;
    IAction* action = nullptr;
    IExecAction* execAction = nullptr;
    IRegisteredTask* registered = nullptr;

    HRESULT hr = service->NewTask(0, &definition);
    if (SUCCEEDED(hr))
        hr = definition->get_RegistrationInfo(&registration);
    if (SUCCEEDED(hr))
        hr = registration->put_Author(_bstr_t(L"FPS Overlay"));

    if (SUCCEEDED(hr))
        hr = definition->get_Principal(&principal);
    if (SUCCEEDED(hr))
        hr = principal->put_UserId(_bstr_t(userName));
    if (SUCCEEDED(hr))
        hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
    if (SUCCEEDED(hr))
        hr = principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);

    if (SUCCEEDED(hr))
        hr = definition->get_Settings(&settings);
    if (SUCCEEDED(hr))
        hr = settings->put_StartWhenAvailable(VARIANT_TRUE);
    if (SUCCEEDED(hr))
        hr = settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
    if (SUCCEEDED(hr))
        hr = settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
    if (SUCCEEDED(hr))
        hr = settings->put_ExecutionTimeLimit(_bstr_t(L"PT0S"));
    if (SUCCEEDED(hr))
        hr = settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);

    if (SUCCEEDED(hr))
        hr = definition->get_Triggers(&triggers);
    if (SUCCEEDED(hr))
        hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger);
    if (SUCCEEDED(hr))
        hr = trigger->QueryInterface(IID_ILogonTrigger,
                                     reinterpret_cast<void**>(&logonTrigger));
    if (SUCCEEDED(hr))
        hr = logonTrigger->put_Id(_bstr_t(L"UserLogon"));
    if (SUCCEEDED(hr))
        hr = logonTrigger->put_UserId(_bstr_t(userName));

    if (SUCCEEDED(hr))
        hr = definition->get_Actions(&actions);
    if (SUCCEEDED(hr))
        hr = actions->Create(TASK_ACTION_EXEC, &action);
    if (SUCCEEDED(hr))
        hr = action->QueryInterface(IID_IExecAction,
                                    reinterpret_cast<void**>(&execAction));
    if (SUCCEEDED(hr))
        hr = execAction->put_Path(_bstr_t(exePath.c_str()));
    if (SUCCEEDED(hr))
        hr = execAction->put_WorkingDirectory(_bstr_t(workingDirectory.c_str()));

    if (SUCCEEDED(hr)) {
        hr = root->RegisterTaskDefinition(
            _bstr_t(kAutoLaunchTaskName),
            definition,
            TASK_CREATE_OR_UPDATE,
            _variant_t(userName),
            _variant_t(),
            TASK_LOGON_INTERACTIVE_TOKEN,
            _variant_t(L""),
            &registered);
    }
    success = SUCCEEDED(hr) && registered != nullptr;
    if (success) {
        WriteIniStr("App", "AutoLaunchTaskPath", exePathUtf8.c_str());
        LogLine("Windows auto-start enabled: %s", exePathUtf8.c_str());
    }

    ReleaseCom(registered);
    ReleaseCom(execAction);
    ReleaseCom(action);
    ReleaseCom(actions);
    ReleaseCom(logonTrigger);
    ReleaseCom(trigger);
    ReleaseCom(triggers);
    ReleaseCom(settings);
    ReleaseCom(principal);
    ReleaseCom(registration);
    ReleaseCom(definition);
    ReleaseCom(root);
    ReleaseCom(service);
    if (uninitCom) CoUninitialize();
    return success;
}

[[maybe_unused]] static void ReconcileAutoLaunchTask()
{
    bool success = true;
    if (g_Config.startWithWindows) {
        std::vector<char> previous(kExtendedPathCapacity, '\0');
        InitConfigPath();
        const std::string current = WideToUtf8PathText(g_executablePathWide);
        ReadIniStr("App", "AutoLaunchTaskPath", previous.data(), previous.size());
        if (!IsAutoLaunchTaskEnabled() || !IsAutoLaunchTaskCurrentExecutable() ||
            strcmp(previous.data(), current.c_str()) != 0)
            success = SetAutoLaunchTaskEnabled(true);
    } else if (QueryAutoLaunchTask(nullptr)) {
        success = SetAutoLaunchTaskEnabled(false);
    }

    g_autoLaunchTaskReady = IsAutoLaunchTaskEnabled();
    if (g_Config.startWithWindows != g_autoLaunchTaskReady)
        g_Config.startWithWindows = g_autoLaunchTaskReady;
    snprintf(g_autoLaunchStatus, sizeof(g_autoLaunchStatus), "%s",
             success
                 ? (g_autoLaunchTaskReady ? "已启用，用户登录后以最高权限启动"
                                          : "已关闭")
                 : "计划任务更新失败，请确认管理员权限");
    WriteIniInt("App", "startWithWindows", g_Config.startWithWindows ? 1 : 0);
}

// ═══════════════════════════════════════════════════════════════════════════
// Hardware detection
// ═══════════════════════════════════════════════════════════════════════════
static void QueryCpuName()
{
    HKEY rawKey = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
            "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
            0, KEY_READ, &rawKey) != ERROR_SUCCESS) {
        return;
    }
    fpsoverlay::win32::UniqueHKey key(rawKey);

    char queriedName[sizeof(g_cpuName)] = {};
    if (!fpsoverlay::win32::QueryRegistryStringA(
            key.get(), "ProcessorNameString", queriedName,
            static_cast<DWORD>(sizeof(queriedName)))) {
        return;
    }

    const char* first = queriedName;
    while (*first == ' ')
        ++first;
    snprintf(g_cpuName, sizeof(g_cpuName), "%s", first);
}

static float QueryCpuClockMHzFallback()
{
    HKEY rawKey = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
            "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
            0, KEY_READ, &rawKey) != ERROR_SUCCESS)
        return 0.0f;
    fpsoverlay::win32::UniqueHKey key(rawKey);

    DWORD mhz = 0;
    DWORD sz = sizeof(mhz);
    DWORD type = 0;
    const bool ok = (RegQueryValueExA(key.get(), "~MHz", nullptr, &type,
                         reinterpret_cast<LPBYTE>(&mhz), &sz) == ERROR_SUCCESS &&
                     type == REG_DWORD && sz == sizeof(mhz));
    return ok && mhz > 0 ? (float)mhz : 0.0f;
}

static void FormatFanValue(char* out, size_t outLen, float value, bool percent)
{
    if (!out || outLen == 0) return;
    if (value > 0.0f)
        snprintf(out, outLen, percent ? "%.0f%%" : "%.0frpm", value);
    else
        snprintf(out, outLen, "N/A");
}

static void FormatTempCompact(char* out, size_t outLen, float celsius, bool useFahrenheit)
{
    if (!out || outLen == 0) return;
    if (celsius > 0.0f) {
        const float dispTemp = ToDisplayTemp(celsius, useFahrenheit);
        snprintf(out, outLen, "%.0f\xC2\xB0%s", dispTemp, useFahrenheit ? "F" : "C");
    } else {
        snprintf(out, outLen, "N/A");
    }
}

static void QueryGpuName()
{
    if (!g_pd3dDevice) return;

    IDXGIDevice* dxgiDev = nullptr;
    g_pd3dDevice->QueryInterface(__uuidof(IDXGIDevice),
                                 reinterpret_cast<void**>(&dxgiDev));
    if (!dxgiDev) return;

    IDXGIAdapter* adapter = nullptr;
    dxgiDev->GetAdapter(&adapter);
    if (adapter) {
        DXGI_ADAPTER_DESC desc;
        adapter->GetDesc(&desc);
        WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1,
                            g_gpuName, sizeof(g_gpuName), nullptr, nullptr);
        adapter->Release();
    }
    dxgiDev->Release();
}

// ═══════════════════════════════════════════════════════════════════════════
// Process name and description from PID (UTF-8 for ImGui / Unicode paths)
// ═══════════════════════════════════════════════════════════════════════════
static void WideToUtf8(const wchar_t* w, char* out, size_t outBytes)
{
    if (!out || outBytes == 0) return;
    out[0] = '\0';
    if (!w || !w[0]) return;
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w, -1, out, (int)outBytes, nullptr, nullptr);
    if (n <= 0)
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)outBytes, nullptr, nullptr);
}

static void GetFileDescriptionUtf8FromPathW(const wchar_t* filePathW, char* outDesc, size_t maxLen)
{
    outDesc[0] = '\0';
    if (!filePathW || !filePathW[0]) return;

    DWORD dummy = 0;
    DWORD size = GetFileVersionInfoSizeW(filePathW, &dummy);
    if (size == 0) return;

    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(filePathW, 0, size, data.data())) return;

    struct LANGANDCODEPAGE {
        WORD wLanguage;
        WORD wCodePage;
    } *lpTranslate = nullptr;
    UINT cbTranslate = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                         reinterpret_cast<LPVOID*>(&lpTranslate), &cbTranslate) ||
        !lpTranslate || cbTranslate < sizeof(LANGANDCODEPAGE))
        return;

    wchar_t subBlock[72];
    _snwprintf_s(subBlock, _TRUNCATE, L"\\StringFileInfo\\%04x%04x\\FileDescription",
                 lpTranslate[0].wLanguage, lpTranslate[0].wCodePage);

    wchar_t* description = nullptr;
    UINT descLen = 0;
    if (!VerQueryValueW(data.data(), subBlock, reinterpret_cast<LPVOID*>(&description), &descLen) ||
        !description || !description[0])
        return;

    WideToUtf8(description, outDesc, maxLen);
}

static void GetProcessName(DWORD pid, char* outName, size_t maxLen)
{
    outName[0] = '\0';
    if (pid == 0 || maxLen == 0) return;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProc)
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return;

    std::vector<wchar_t> fullPathW(kExtendedPathCapacity, L'\0');
    DWORD pathCharacters = static_cast<DWORD>(fullPathW.size());
    if (QueryFullProcessImageNameW(
            hProc, 0, fullPathW.data(), &pathCharacters)) {
        const wchar_t* slash = wcsrchr(fullPathW.data(), L'\\');
        const wchar_t* exeW = slash ? (slash + 1) : fullPathW.data();

        char exeUtf8[320] = {};
        char descUtf8[512] = {};
        WideToUtf8(exeW, exeUtf8, sizeof(exeUtf8));
        GetFileDescriptionUtf8FromPathW(
            fullPathW.data(), descUtf8, sizeof(descUtf8));

        if (descUtf8[0])
            snprintf(outName, maxLen, "%s (%s)", exeUtf8, descUtf8);
        else
            snprintf(outName, maxLen, "%s", exeUtf8);
    }
    CloseHandle(hProc);
}

// ═══════════════════════════════════════════════════════════════════════════
// CPU Temperature via WMI (works on some systems)
// ═══════════════════════════════════════════════════════════════════════════
static bool GetProcessExeName(DWORD pid, char* outName, size_t maxLen)
{
    if (!outName || maxLen == 0) return false;
    outName[0] = '\0';
    if (pid == 0) return false;

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;

    std::vector<wchar_t> fullPathW(kExtendedPathCapacity, L'\0');
    DWORD pathCharacters = static_cast<DWORD>(fullPathW.size());
    bool ok = false;
    if (QueryFullProcessImageNameW(
            hProc, 0, fullPathW.data(), &pathCharacters)) {
        const wchar_t* slash = wcsrchr(fullPathW.data(), L'\\');
        const wchar_t* exeW = slash ? (slash + 1) : fullPathW.data();
        WideToUtf8(exeW, outName, maxLen);
        ok = outName[0] != '\0';
    }
    CloseHandle(hProc);
    return ok;
}

static std::string LowerAscii(const char* value)
{
    std::string result = value ? value : "";
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(tolower(c)); });
    return result;
}

static bool ExecutableNameEquals(const char* value, const char* expected)
{
    if (!value || !expected)
        return false;
    const size_t expectedLength = strlen(expected);
    return _strnicmp(value, expected, expectedLength) == 0 &&
           (value[expectedLength] == '\0' ||
            (value[expectedLength] == ' ' && value[expectedLength + 1] == '('));
}

static std::string TrimAsciiCopy(std::string value)
{
    const auto isSpace = [](unsigned char c) { return std::isspace(c) != 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(),
                                            [&](char c) { return !isSpace(static_cast<unsigned char>(c)); }));
    value.erase(std::find_if(value.rbegin(), value.rend(),
                             [&](char c) { return !isSpace(static_cast<unsigned char>(c)); }).base(),
                value.end());
    return value;
}

static std::vector<std::string> GetUserExcludedGameApps()
{
    std::vector<std::string> apps;
    const char* cursor = g_Config.gameRecognitionExcludedApps;
    while (*cursor && apps.size() < GAME_EXCLUSION_MAX_ITEMS) {
        const char* separator = strchr(cursor, ';');
        const size_t length = separator ? static_cast<size_t>(separator - cursor) : strlen(cursor);
        std::string app = TrimAsciiCopy(std::string(cursor, length));
        if (!app.empty())
            apps.push_back(std::move(app));
        if (!separator)
            break;
        cursor = separator + 1;
    }
    return apps;
}

static bool IsUserExcludedGameProcess(const char* exeName)
{
    if (!exeName || !exeName[0])
        return false;

    const char* cursor = g_Config.gameRecognitionExcludedApps;
    while (*cursor) {
        while (*cursor == ';' || std::isspace(static_cast<unsigned char>(*cursor)))
            ++cursor;
        if (!*cursor)
            break;

        char item[GAME_EXCLUSION_ITEM_MAX] = {};
        size_t length = 0;
        while (*cursor && *cursor != ';') {
            if (length + 1 < sizeof(item))
                item[length++] = *cursor;
            ++cursor;
        }
        while (length > 0 && std::isspace(static_cast<unsigned char>(item[length - 1])))
            item[--length] = '\0';
        if (item[0] && ExecutableNameEquals(exeName, item))
            return true;
    }
    return false;
}

static std::string NormalizeExcludedGameAppName(const char* rawValue)
{
    std::string value = TrimAsciiCopy(rawValue ? rawValue : "");
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        value = TrimAsciiCopy(value.substr(1, value.size() - 2));

    const size_t slash = value.find_last_of("\\/");
    if (slash != std::string::npos)
        value = value.substr(slash + 1);

    const size_t description = value.find(" (");
    if (description != std::string::npos && value.back() == ')')
        value.resize(description);
    value = TrimAsciiCopy(value);

    if (value.empty() || value.size() >= GAME_EXCLUSION_ITEM_MAX)
        return {};
    for (unsigned char c : value) {
        if (c < 32 || c == ';')
            return {};
    }
    if (value.find('.') == std::string::npos)
        value += ".exe";
    if (value.size() >= GAME_EXCLUSION_ITEM_MAX)
        return {};
    return value;
}

static bool StoreUserExcludedGameApps(const std::vector<std::string>& apps)
{
    std::string joined;
    for (const std::string& app : apps) {
        if (!joined.empty())
            joined.push_back(';');
        joined += app;
    }
    if (joined.size() >= sizeof(g_Config.gameRecognitionExcludedApps))
        return false;
    snprintf(g_Config.gameRecognitionExcludedApps,
             sizeof(g_Config.gameRecognitionExcludedApps), "%s", joined.c_str());
    return true;
}

static bool AddUserExcludedGameApp(const char* rawValue, char* message, size_t messageLength)
{
    const std::string normalized = NormalizeExcludedGameAppName(rawValue);
    if (normalized.empty()) {
        snprintf(message, messageLength, "请输入有效的 EXE 文件名或完整路径");
        return false;
    }
    if (IsUserExcludedGameProcess(normalized.c_str())) {
        snprintf(message, messageLength, "%s 已在排除列表中", normalized.c_str());
        return false;
    }

    std::vector<std::string> apps = GetUserExcludedGameApps();
    if (apps.size() >= GAME_EXCLUSION_MAX_ITEMS) {
        snprintf(message, messageLength, "排除列表最多支持 %d 项", GAME_EXCLUSION_MAX_ITEMS);
        return false;
    }
    apps.push_back(normalized);
    if (!StoreUserExcludedGameApps(apps)) {
        snprintf(message, messageLength, "排除列表内容过长，未保存");
        return false;
    }
    snprintf(message, messageLength, "已排除 %s", normalized.c_str());
    LogLine("Game recognition exclusion added: %s", normalized.c_str());
    return true;
}

static bool RemoveUserExcludedGameApp(size_t index, char* message, size_t messageLength)
{
    std::vector<std::string> apps = GetUserExcludedGameApps();
    if (index >= apps.size())
        return false;
    const std::string removed = apps[index];
    apps.erase(apps.begin() + static_cast<std::ptrdiff_t>(index));
    if (!StoreUserExcludedGameApps(apps))
        return false;
    snprintf(message, messageLength, "已移除 %s", removed.c_str());
    LogLine("Game recognition exclusion removed: %s", removed.c_str());
    return true;
}

#if defined(FPSOVERLAY_UI_QA)
static bool RunGameRecognitionExclusionSelfTest()
{
    char saved[GAME_EXCLUSION_LIST_MAX] = {};
    snprintf(saved, sizeof(saved), "%s", g_Config.gameRecognitionExcludedApps);
    snprintf(g_Config.gameRecognitionExcludedApps,
             sizeof(g_Config.gameRecognitionExcludedApps),
             "LosslessScaling.exe;QaDesktopHelper.exe");
    const bool passed =
        IsUserExcludedGameProcess("LosslessScaling.exe (Lossless Scaling)") &&
        IsUserExcludedGameProcess("qadesktophelper.exe") &&
        !IsUserExcludedGameProcess("helldivers2.exe") &&
        NormalizeExcludedGameAppName(
            "C:\\Program Files\\Lossless Scaling\\LosslessScaling.exe") ==
            "LosslessScaling.exe";
    snprintf(g_Config.gameRecognitionExcludedApps,
             sizeof(g_Config.gameRecognitionExcludedApps), "%s", saved);
    return passed;
}
#endif

static bool IsIgnoredForegroundProcess(const char* exeName)
{
    if (!exeName || !exeName[0]) return true;
    static const char* ignored[] = {
        "explorer.exe", "dwm.exe", "taskmgr.exe", "systemsettings.exe",
        "applicationframehost.exe", "shellexperiencehost.exe",
        "startmenuexperiencehost.exe", "searchhost.exe", "textinputhost.exe",
        "lockapp.exe", "winlogon.exe", "csrss.exe", "fontdrvhost.exe"
    };
    for (const char* name : ignored) {
        if (ExecutableNameEquals(exeName, name))
            return true;
    }
    return false;
}

static bool IsKnownDesktopProcess(const char* exeName)
{
    if (!exeName || !exeName[0]) return false;
    if (IsUserExcludedGameProcess(exeName) ||
        VideoFullscreenDetector::IsMediaApplication(exeName))
        return true;
    const std::string loweredExe = LowerAscii(exeName);
    if (loweredExe.rfind("overlay_uiqa_v", 0) == 0 ||
        loweredExe.rfind("overlay_v", 0) == 0 ||
        ExecutableNameEquals(exeName, "overlay.exe")) {
        return true;
    }
    static const char* desktopApps[] = {
        "msedge.exe", "chrome.exe", "firefox.exe", "brave.exe",
        "opera.exe", "vivaldi.exe", "iexplore.exe",
        "codex.exe", "chatgpt.exe", "code.exe", "devenv.exe", "notepad.exe",
        "notepad++.exe", "wordpad.exe", "winword.exe", "excel.exe",
        "powerpnt.exe", "outlook.exe", "acrord32.exe", "acrobat.exe",
        "discord.exe", "telegram.exe", "qq.exe", "wechat.exe", "weixin.exe",
        "steam.exe", "steamwebhelper.exe", "epicgameslauncher.exe",
        "battle.net.exe", "riotclientservices.exe", "ubisoftconnect.exe",
        "eadesktop.exe", "wegame.exe", "browser.exe", "krwebview.exe",
        "krsdkexternal.exe", "crashreportclient.exe",
        "unrealcefsubprocess.exe", "cefsharp.browsersubprocess.exe",
        "clash-verge.exe", "clash-verge-service.exe", "baidunetdisk.exe",
        "leigod.exe", "ace-tray.exe", "ace-service.exe", "ace-helper.exe",
        "gameguard.des", "gameguard.exe", "gamemon.des", "gamemon64.des",
        "easyanticheat.exe", "easyanticheat_eos.exe",
        "beservice.exe", "beservice_x64.exe", "start_protected_game.exe",
        "obs.exe", "obs64.exe", "obs-browser-page.exe",
        "bilibili.exe", "potplayermini64.exe", "potplayermini.exe", "vlc.exe",
        "snippingtool.exe", "pickerhost.exe", "screenclippinghost.exe",
        "wallpaper64.exe", "wallpaper32.exe", "wallpaperservice32.exe",
        "wallpaperui.exe"
    };
    for (const char* name : desktopApps) {
        if (ExecutableNameEquals(exeName, name))
            return true;
    }
    return false;
}

static bool HasStrongGameIdentity(const char* exeName, const char* imagePath)
{
    // Wallpaper Engine and launchers may live below a game-library directory
    // and present continuously, but must never become a game target.
    if (IsKnownDesktopProcess(exeName) || IsIgnoredForegroundProcess(exeName))
        return false;

    const std::string exe = LowerAscii(exeName);
    const std::string path = LowerAscii(imagePath);

    if (exe.find("-win64-shipping.exe") != std::string::npos ||
        exe.find("-win32-shipping.exe") != std::string::npos ||
        exe.find("deltaforceclient") != std::string::npos ||
        exe.find("deltaforce") != std::string::npos ||
        ExecutableNameEquals(exeName, "shadPS4.exe") ||
        exe.find("3dmark") != std::string::npos) {
        return true;
    }

    static const char* gamePathMarkers[] = {
        "\\steamapps\\common\\",
        "\\xboxgames\\",
        "\\epic games\\",
        "\\riot games\\",
        "\\wegameapps\\",
        "\\deltaforce\\",
        "\\gog galaxy\\games\\",
        "\\ea games\\",
        "\\ubisoft game launcher\\games\\"
    };
    for (const char* marker : gamePathMarkers) {
        if (path.find(marker) != std::string::npos)
            return true;
    }
    return false;
}

static bool IsProcessAlive(DWORD pid)
{
    if (pid == 0)
        return false;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc) {
        DWORD exitCode = 0;
        const bool alive = GetExitCodeProcess(hProc, &exitCode) && exitCode == STILL_ACTIVE;
        CloseHandle(hProc);
        return alive;
    }

    const DWORD openError = GetLastError();
    if (openError == ERROR_ACCESS_DENIED)
        return true;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == pid) {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

static bool GetProcessIdentity(DWORD pid, char* exeName, size_t exeLen,
                               char* imagePath, size_t pathLen)
{
    const bool wantExeName = exeName && exeLen > 0;
    const bool wantImagePath = imagePath && pathLen > 0;
    if (wantExeName)
        exeName[0] = '\0';
    if (wantImagePath)
        imagePath[0] = '\0';
    if ((!wantExeName && !wantImagePath) || pid == 0)
        return false;

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;

    std::vector<wchar_t> fullPath(kExtendedPathCapacity, L'\0');
    DWORD pathCharacters = static_cast<DWORD>(fullPath.size());
    const bool queried = QueryFullProcessImageNameW(
        process, 0, fullPath.data(), &pathCharacters) != FALSE;
    CloseHandle(process);
    if (!queried)
        return false;

    if (wantImagePath)
        WideToUtf8(fullPath.data(), imagePath, pathLen);
    if (wantExeName) {
        const wchar_t* slash = wcsrchr(fullPath.data(), L'\\');
        WideToUtf8(slash ? slash + 1 : fullPath.data(), exeName, exeLen);
    }
    return (!wantExeName || exeName[0] != '\0') &&
           (!wantImagePath || imagePath[0] != '\0');
}

static bool IsStrongGameProcess(DWORD pid, char* exeOut = nullptr, size_t exeOutLen = 0)
{
    static DWORD s_cachedPid = 0;
    static ULONGLONG s_cachedTick = 0;
    static bool s_cachedResult = false;
    static char s_cachedExeName[320] = {};
    const ULONGLONG now = GetTickCount64();
    if (pid != 0 && pid == s_cachedPid && s_cachedTick != 0 &&
        now >= s_cachedTick && now - s_cachedTick < 2000ULL) {
        if (exeOut && exeOutLen > 0)
            snprintf(exeOut, exeOutLen, "%s", s_cachedExeName);
        return s_cachedResult;
    }

    char exeName[320] = {};
    char imagePath[1024] = {};
    if (!GetProcessIdentity(pid, exeName, sizeof(exeName), imagePath, sizeof(imagePath))) {
        s_cachedPid = pid;
        s_cachedTick = now;
        s_cachedResult = false;
        s_cachedExeName[0] = '\0';
        return false;
    }
    if (exeOut && exeOutLen > 0)
        snprintf(exeOut, exeOutLen, "%s", exeName);
    s_cachedPid = pid;
    s_cachedTick = now;
    snprintf(s_cachedExeName, sizeof(s_cachedExeName), "%s", exeName);
    s_cachedResult =
        !IsKnownDesktopProcess(exeName) &&
        !IsIgnoredForegroundProcess(exeName) &&
        HasStrongGameIdentity(exeName, imagePath);
    return s_cachedResult;
}

static void RememberRecentGame(DWORD pid, const char* exeName)
{
    if (pid == 0 || IsUserExcludedGameProcess(exeName))
        return;
    g_RecentGamePid = pid;
    g_RecentGameSeenTick = GetTickCount64();
    if (exeName && exeName[0])
        snprintf(g_RecentGameExe, sizeof(g_RecentGameExe), "%s", exeName);
    else
        GetProcessExeName(pid, g_RecentGameExe, sizeof(g_RecentGameExe));
}

static void RefreshRecentGame(DWORD pid)
{
    if (pid != 0 && pid == g_RecentGamePid)
        g_RecentGameSeenTick = GetTickCount64();
}

static void RememberGameOverlayDisplay(DWORD pid, const char* reason)
{
    if (pid == 0)
        return;
    g_GameOverlayDisplayActive = true;
    g_GameOverlayDisplayPid = pid;
    snprintf(g_GameOverlayDisplayReason, sizeof(g_GameOverlayDisplayReason),
             "%s", reason && reason[0] ? reason : "game target");
}

static void ClearGameOverlayDisplay()
{
    g_GameOverlayDisplayActive = false;
    g_GameOverlayDisplayPid = 0;
    g_GameOverlayDisplayReason[0] = '\0';
    if (g_hwnd && IsWindow(g_hwnd) &&
        (g_OverlayOwnerWindow || GetWindow(g_hwnd, GW_OWNER))) {
        SetWindowLongPtr(g_hwnd, GWLP_HWNDPARENT, 0);
        g_OverlayOwnerWindow = nullptr;
    }
}

static bool RecentGameStillUsable(ULONGLONG now, ULONGLONG keepMs)
{
    if (g_RecentGamePid == 0 || g_RecentGameSeenTick == 0)
        return false;
    if (now - g_RecentGameSeenTick > keepMs)
        return false;
    if (IsUserExcludedGameProcess(g_RecentGameExe) ||
        !IsProcessAlive(g_RecentGamePid)) {
        g_RecentGamePid = 0;
        g_RecentGameSeenTick = 0;
        g_RecentGameExe[0] = '\0';
        return false;
    }
    return true;
}

static bool IsIgnoredForegroundClass(const char* className)
{
    if (!className || !className[0]) return true;
    static const char* ignored[] = {
        "Shell_TrayWnd", "Shell_SecondaryTrayWnd", "Progman", "WorkerW",
        "DV2ControlHost", "Windows.UI.Core.CoreWindow"
    };
    for (const char* name : ignored) {
        if (_stricmp(className, name) == 0)
            return true;
    }
    return false;
}

// Rewritten from the foreground-window filtering idea in G-Helper
// app/Overlay/HardwareOverlay.cs at commit d7eb9cbfc2a38d43239dece00e3f5b9a165235c6.
// This project keeps only read-only process recognition; no ASUS control logic is imported.
static bool IsLikelyGameForegroundWindow(HWND hwnd, DWORD pid,
                                         const char* exeName)
{
    if (!hwnd || pid == 0 || pid == GetCurrentProcessId())
        return false;
    if (!IsWindowVisible(hwnd))
        return false;

    LONG_PTR exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) || (exStyle & WS_EX_NOACTIVATE))
        return false;

    char className[128] = {};
    GetClassNameA(hwnd, className, sizeof(className));
    if (IsIgnoredForegroundClass(className))
        return false;

    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc))
        return false;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w < 320 || h < 200)
        return false;

    if (!exeName || !exeName[0])
        return false;
    if (IsIgnoredForegroundProcess(exeName))
        return false;

    return true;
}

static bool IsWindowMaximizedOrFullscreen(HWND foreground)
{
    if (!foreground || foreground == g_hwnd ||
        !IsWindowVisible(foreground) || IsIconic(foreground)) {
        return false;
    }

    char className[128] = {};
    GetClassNameA(foreground, className, ARRAYSIZE(className));
    if (_stricmp(className, "Progman") == 0 ||
        _stricmp(className, "WorkerW") == 0 ||
        _stricmp(className, "Shell_TrayWnd") == 0 ||
        _stricmp(className, "Shell_SecondaryTrayWnd") == 0) {
        return false;
    }

    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(
            foreground, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked) {
        return false;
    }

    RECT windowRect = {};
    if (FAILED(DwmGetWindowAttribute(
            foreground, DWMWA_EXTENDED_FRAME_BOUNDS,
            &windowRect, sizeof(windowRect))) &&
        !GetWindowRect(foreground, &windowRect)) {
        return false;
    }

    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL);
    if (!monitor)
        return false;
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfo(monitor, &info))
        return false;

    constexpr int tolerancePx = 4;
    const auto coversRect = [&](const RECT& target) {
        return windowRect.left <= target.left + tolerancePx &&
               windowRect.top <= target.top + tolerancePx &&
               windowRect.right >= target.right - tolerancePx &&
               windowRect.bottom >= target.bottom - tolerancePx;
    };

    // IsZoomed covers normal Windows maximization (for example Edge with the
    // taskbar still visible). Rectangle checks cover snapped/custom windows
    // that fill the work area and borderless/exclusive full-screen apps.
    return IsZoomed(foreground) ||
           coversRect(info.rcWork) ||
           coversRect(info.rcMonitor);
}

static bool IsBorderlessFullscreenWindow(HWND foreground)
{
    if (!foreground || !IsWindowVisible(foreground) || IsIconic(foreground) ||
        IsZoomed(foreground)) {
        return false;
    }

    RECT windowRect = {};
    if (FAILED(DwmGetWindowAttribute(
            foreground, DWMWA_EXTENDED_FRAME_BOUNDS,
            &windowRect, sizeof(windowRect))) &&
        !GetWindowRect(foreground, &windowRect)) {
        return false;
    }

    HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONULL);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfo(monitor, &info))
        return false;

    constexpr int tolerancePx = 4;
    return windowRect.left <= info.rcMonitor.left + tolerancePx &&
           windowRect.top <= info.rcMonitor.top + tolerancePx &&
           windowRect.right >= info.rcMonitor.right - tolerancePx &&
           windowRect.bottom >= info.rcMonitor.bottom - tolerancePx;
}

// A maximized frame may cover the work area, but video must occupy the
// actual monitor, without a caption or taskbar-sized gap.
static bool ClientCoversMonitor(const RECT& client, const RECT& screen)
{
    constexpr int tolerance = 4;
    return std::abs(client.left - screen.left) <= tolerance &&
           std::abs(client.top - screen.top) <= tolerance &&
           std::abs(client.right - screen.right) <= tolerance &&
           std::abs(client.bottom - screen.bottom) <= tolerance;
}

static bool IsFullscreenMediaWindow(HWND window)
{
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    RECT client{};
    POINT origin{};
    if (!GetMonitorInfo(MonitorFromWindow(window, MONITOR_DEFAULTTONULL), &monitor) ||
        !GetClientRect(window, &client) || !ClientToScreen(window, &origin))
        return false;
    OffsetRect(&client, origin.x, origin.y);
    if (!ClientCoversMonitor(client, monitor.rcMonitor))
        return false;
    // Auto-hidden taskbars can make a normal maximized browser look fullscreen.
    const LONG_PTR style = GetWindowLongPtr(window, GWL_STYLE);
    return !IsZoomed(window) || (style & WS_CAPTION) != WS_CAPTION;
}

struct ForegroundSnapshot {
    HWND window = nullptr;
    DWORD pid = 0;
    char exeName[320] = {};
    char imagePath[1024] = {};
    bool fullscreenClient = false;
    bool hasIdentity = false;
    bool likelyGameWindow = false;
    bool knownDesktop = false;
    bool strongGame = false;
    bool fullscreen = false;
    bool borderlessFullscreen = false;
    bool videoFullscreen = false;
};

static ForegroundSnapshot CaptureForegroundSnapshot()
{
    ForegroundSnapshot snapshot;
    snapshot.window = GetForegroundWindow();
    if (!snapshot.window || snapshot.window == g_hwnd)
        return snapshot;

    GetWindowThreadProcessId(snapshot.window, &snapshot.pid);
    if (snapshot.pid == 0)
        return snapshot;

    static DWORD s_cachedPid = 0;
    static ULONGLONG s_cachedTick = 0;
    static bool s_cachedIdentityValid = false;
    static char s_cachedExeName[320] = {};
    static char s_cachedImagePath[1024] = {};
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG cacheLifetimeMs = s_cachedIdentityValid ? 5000ULL : 1000ULL;
    if (snapshot.pid != s_cachedPid || s_cachedTick == 0 ||
        now < s_cachedTick || now - s_cachedTick >= cacheLifetimeMs) {
        s_cachedPid = snapshot.pid;
        s_cachedTick = now;
        s_cachedIdentityValid = GetProcessIdentity(
            snapshot.pid,
            s_cachedExeName, sizeof(s_cachedExeName),
            s_cachedImagePath, sizeof(s_cachedImagePath));
    }
    snapshot.hasIdentity = s_cachedIdentityValid;
    if (snapshot.hasIdentity) {
        snprintf(snapshot.exeName, sizeof(snapshot.exeName), "%s", s_cachedExeName);
        snprintf(snapshot.imagePath, sizeof(snapshot.imagePath), "%s",
                 s_cachedImagePath);
    }
    snapshot.likelyGameWindow = snapshot.hasIdentity &&
        IsLikelyGameForegroundWindow(snapshot.window, snapshot.pid,
                                     snapshot.exeName);
    snapshot.knownDesktop = snapshot.hasIdentity &&
        IsKnownDesktopProcess(snapshot.exeName);
    snapshot.strongGame = snapshot.hasIdentity &&
        HasStrongGameIdentity(snapshot.exeName, snapshot.imagePath);
    snapshot.fullscreen = IsWindowMaximizedOrFullscreen(snapshot.window);
    snapshot.borderlessFullscreen = IsBorderlessFullscreenWindow(snapshot.window);
    snapshot.fullscreenClient = snapshot.fullscreen &&
        g_Config.desktopOnlyMode && g_Config.videoFullscreenDetectionEnabled &&
        VideoFullscreenDetector::IsMediaApplication(snapshot.exeName) &&
        IsFullscreenMediaWindow(snapshot.window);
    return snapshot;
}

static void UpdateDesktopVisibilityDecision(
    const ForegroundSnapshot& foreground)
{
    static DWORD s_previousPid = 0;
    static ULONGLONG s_foregroundSince = 0;
    static ULONGLONG s_renderEvidenceSince = 0;

    g_videoFullscreenDetector.SetEnabled(
        g_Config.desktopOnlyMode &&
        g_Config.videoFullscreenDetectionEnabled);

    static bool s_videoModeLogged = false;
    static bool s_lastAutoHide = false;
    static bool s_lastVideoMode = false;
    if (!s_videoModeLogged || s_lastAutoHide != g_Config.desktopOnlyMode ||
        s_lastVideoMode != g_Config.videoFullscreenDetectionEnabled) {
        s_lastAutoHide = g_Config.desktopOnlyMode;
        s_videoModeLogged = true;
        s_lastVideoMode = g_Config.videoFullscreenDetectionEnabled;
        LogLine("Video fullscreen detector config: enabled=%d desktopOnly=%d",
                g_Config.videoFullscreenDetectionEnabled ? 1 : 0,
                g_Config.desktopOnlyMode ? 1 : 0);
    }

    const ULONGLONG now = GetTickCount64();
    if (foreground.pid != s_previousPid) {
        s_previousPid = foreground.pid;
        s_foregroundSince = now;
        s_renderEvidenceSince = 0;
    }

    g_DesktopForegroundPid = foreground.pid;
    snprintf(g_DesktopForegroundExe, sizeof(g_DesktopForegroundExe), "%s",
             foreground.exeName);

    const bool knownDesktop = foreground.knownDesktop;
    const bool strongGame = foreground.strongGame;
    const bool activeGameTarget =
        g_GameOverlayDisplayActive && g_GameOverlayDisplayPid != 0;
    const float directFps =
        foreground.pid != 0 &&
        foreground.pid == g_targetPid.load(std::memory_order_relaxed)
            ? GetFreshGameFps()
            : 0.0f;
    DWORD automaticPid = 0;
    float automaticCandidateFps = 0.0f;
    GetFreshAutoGameCandidate(&automaticPid, &automaticCandidateFps);
    const float automaticFps =
        foreground.pid != 0 && foreground.pid == automaticPid
            ? automaticCandidateFps : 0.0f;
    const bool hasRenderEvidence =
        !knownDesktop && foreground.likelyGameWindow &&
        (strongGame || foreground.borderlessFullscreen) &&
        (directFps >= 12.0f || automaticFps >= 12.0f);
    if (hasRenderEvidence) {
        if (s_renderEvidenceSince == 0)
            s_renderEvidenceSince = now;
    } else {
        s_renderEvidenceSince = 0;
    }
    const bool sustainedRender =
        s_renderEvidenceSince != 0 && now - s_renderEvidenceSince >= 2000;
    g_ForegroundGameConfirmed = strongGame || sustainedRender || activeGameTarget;
    if (strongGame || sustainedRender) {
        RememberRecentGame(foreground.pid, g_DesktopForegroundExe);
    } else if (activeGameTarget) {
        // The foreground window can briefly be Explorer, Steam, or another
        // desktop helper while the actual game keeps rendering in the background.
        // Refresh the confirmed game instead of overwriting it with that helper.
        RefreshRecentGame(g_GameOverlayDisplayPid);
    }

    const bool fullscreen = foreground.fullscreen;
    if (!g_Config.desktopOnlyMode) {
        g_FullscreenAutoHidden = false;
        g_DesktopVisibilityState = DESKTOP_VISIBILITY_DISABLED;
        snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                 "%s", "desktop-only mode disabled");
        return;
    }
    if (!fullscreen) {
        g_FullscreenAutoHidden = false;
        g_DesktopVisibilityState = DESKTOP_VISIBILITY_DESKTOP;
        snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                 "%s", "desktop or windowed foreground");
        return;
    }
    // A game left rendering behind a foreground player must not override
    // that player's visibility policy. Keep game reporting independent.
    if (g_ForegroundGameConfirmed &&
        (!g_Config.videoFullscreenDetectionEnabled || !foreground.fullscreenClient)) {
        g_FullscreenAutoHidden = false;
        g_DesktopVisibilityState = DESKTOP_VISIBILITY_GAME;
        snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                 "%s", strongGame ? "strong game identity"
                     : (activeGameTarget ? g_GameOverlayDisplayReason
                                         : "sustained foreground rendering"));
        return;
    }

    if (g_Config.videoFullscreenDetectionEnabled) {
        if (foreground.videoFullscreen) {
            g_FullscreenAutoHidden = true;
            g_DesktopVisibilityState = DESKTOP_VISIBILITY_VIDEO_HIDDEN;
            snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                     "%s", g_videoFullscreenDetector.Reason());
        } else {
            // In distinction mode, an ordinary application filling the monitor
            // is deliberately kept visible. Unknown media states fail open.
            g_FullscreenAutoHidden = false;
            g_DesktopVisibilityState = DESKTOP_VISIBILITY_DESKTOP;
            snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                     "%s", foreground.fullscreenClient
                         ? g_videoFullscreenDetector.Reason() : "not a fullscreen player");
        }
        return;
    }

    const ULONGLONG foregroundAge =
        s_foregroundSince == 0 ? 0 : now - s_foregroundSince;
    const ULONGLONG graceMs = knownDesktop ? 500 : 8000;
    if (foregroundAge < graceMs) {
        g_FullscreenAutoHidden = false;
        g_DesktopVisibilityState = DESKTOP_VISIBILITY_EVALUATING;
        snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
                 "%s", knownDesktop ? "desktop app debounce"
                                    : "unknown app game-detection grace period");
        return;
    }

    g_FullscreenAutoHidden = true;
    g_DesktopVisibilityState = DESKTOP_VISIBILITY_APP_HIDDEN;
    snprintf(g_DesktopVisibilityReason, sizeof(g_DesktopVisibilityReason),
             "%s", knownDesktop ? "confirmed desktop application"
                                : "no foreground game rendering detected");
}

static IWbemLocator*   g_pWbemLocator  = nullptr;
static IWbemServices*  g_pWbemServices = nullptr;
static bool            g_wmiInitialized = false;
static fpsoverlay::win32::ScopedComApartment g_wmiComApartment;
static std::thread     g_wmiCpuWorkerThread;
static std::mutex      g_wmiCpuWorkerMutex;
static std::condition_variable g_wmiCpuWorkerCv;
static bool            g_wmiCpuWorkerStop = false;
static bool            g_wmiCpuPollRequested = false;
static bool            g_wmiCpuResultReady = false;
static bool            g_wmiCpuResultAvailable = false;
static float           g_wmiCpuResultC = 0.0f;
static IWbemLocator*   g_pAsusWmiLocator  = nullptr;
static IWbemServices*  g_pAsusWmiServices = nullptr;
static bool            g_asusWmiInitialized = false;
static HANDLE          g_hAsusAtkAcpi = INVALID_HANDLE_VALUE;
static ULONGLONG       g_lastAsusAtkOpenAttemptMs = 0;
static std::mutex      g_asusAtkIoMutex;
static std::atomic<bool> g_asusAtkIoQuarantined{false};
static std::atomic<ULONGLONG> g_asusWmiCooldownUntil{0};

static const DWORD ASUS_WMI_DEVID_CPU_FAN_CTRL = 0x00110013;
static const DWORD ASUS_WMI_DEVID_GPU_FAN_CTRL = 0x00110014;
static const DWORD ASUS_WMI_DEVID_MID_FAN_CTRL = 0x00110031;
static const DWORD ASUS_WMI_DEVID_LEGACY_FAN_CTRL = 0x00110012;
static const DWORD ASUS_WMI_DSTS_PRESENCE_BIT  = 0x00010000;
static const DWORD ASUS_ATKACPI_IOCTL = 0x0022240C;
static const DWORD ASUS_ATKACPI_METHOD_DSTS = 0x53545344; // "DSTS"

static void WriteLe32(BYTE* dst, DWORD value)
{
    dst[0] = static_cast<BYTE>(value & 0xff);
    dst[1] = static_cast<BYTE>((value >> 8) & 0xff);
    dst[2] = static_cast<BYTE>((value >> 16) & 0xff);
    dst[3] = static_cast<BYTE>((value >> 24) & 0xff);
}

static DWORD ReadLe32(const BYTE* src)
{
    return static_cast<DWORD>(src[0]) |
           (static_cast<DWORD>(src[1]) << 8) |
           (static_cast<DWORD>(src[2]) << 16) |
           (static_cast<DWORD>(src[3]) << 24);
}

static bool InitAsusAtkAcpi()
{
    if (g_asusAtkIoQuarantined.load(std::memory_order_acquire))
        return false;
    if (g_hAsusAtkAcpi != INVALID_HANDLE_VALUE)
        return true;

    const ULONGLONG now = GetTickCount64();
    if (g_lastAsusAtkOpenAttemptMs != 0 && now - g_lastAsusAtkOpenAttemptMs < 30000)
        return false;
    g_lastAsusAtkOpenAttemptMs = now;

    g_hAsusAtkAcpi = CreateFileW(L"\\\\.\\ATKACPI",
                                 GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr,
                                 OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED,
                                 nullptr);
    if (g_hAsusAtkAcpi == INVALID_HANDLE_VALUE)
        return false;
    return true;
}

static bool QueryAsusAtkAcpiDeviceStatus(DWORD deviceId, DWORD* firstDwordOut, DWORD* adjustedStatusOut)
{
    if (!firstDwordOut || !adjustedStatusOut)
        return false;

    std::lock_guard<std::mutex> ioLock(g_asusAtkIoMutex);
    if (!InitAsusAtkAcpi())
        return false;

    struct AsyncIo {
        OVERLAPPED overlapped = {};
        BYTE inBuf[16] = {};
        BYTE outBuf[16] = {};
    };
    auto* operation = new (std::nothrow) AsyncIo();
    if (!operation)
        return false;
    operation->overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!operation->overlapped.hEvent) {
        delete operation;
        return false;
    }

    DWORD returned = 0;

    WriteLe32(operation->inBuf + 0, ASUS_ATKACPI_METHOD_DSTS);
    WriteLe32(operation->inBuf + 4, 8);
    WriteLe32(operation->inBuf + 8, deviceId);
    WriteLe32(operation->inBuf + 12, 0);

    const BOOL started = DeviceIoControl(
        g_hAsusAtkAcpi, ASUS_ATKACPI_IOCTL,
        operation->inBuf, sizeof(operation->inBuf),
        operation->outBuf, sizeof(operation->outBuf),
        &returned, &operation->overlapped);
    bool completed = started != FALSE;
    if (!completed && GetLastError() == ERROR_IO_PENDING) {
        const DWORD waitResult = WaitForSingleObject(operation->overlapped.hEvent, 750);
        if (waitResult == WAIT_OBJECT_0) {
            completed = GetOverlappedResult(
                g_hAsusAtkAcpi, &operation->overlapped, &returned, FALSE) != FALSE;
        } else {
            const HANDLE stalledHandle = g_hAsusAtkAcpi;
            CancelIoEx(stalledHandle, &operation->overlapped);
            const DWORD cancelWait = WaitForSingleObject(
                operation->overlapped.hEvent, 250);
            g_hAsusAtkAcpi = INVALID_HANDLE_VALUE;
            g_asusAtkIoQuarantined.store(true, std::memory_order_release);
            LogLine("ASUS ATKACPI timed out and was quarantined: device=0x%08lX wait=%lu",
                    (unsigned long)deviceId, (unsigned long)waitResult);
            if (cancelWait == WAIT_OBJECT_0) {
                CloseHandle(operation->overlapped.hEvent);
                delete operation;
                CloseHandle(stalledHandle);
            }
            // If the driver ignores cancellation, retain the operation buffers
            // until process exit so the kernel never references freed memory.
            return false;
        }
    }

    if (!completed || returned < 4) {
        CloseHandle(operation->overlapped.hEvent);
        delete operation;
        CloseHandle(g_hAsusAtkAcpi);
        g_hAsusAtkAcpi = INVALID_HANDLE_VALUE;
        return false;
    }

    const DWORD first = ReadLe32(operation->outBuf);
    CloseHandle(operation->overlapped.hEvent);
    delete operation;
    *firstDwordOut = first;
    *adjustedStatusOut = static_cast<DWORD>(static_cast<int>(first) - static_cast<int>(ASUS_WMI_DSTS_PRESENCE_BIT));
    return true;
}

static bool DecodeAsusFanRpm(DWORD rawStatus, float* rpmOut)
{
    if (!rpmOut)
        return false;

    const DWORD rpmDiv100 = rawStatus & 0xffff;
    if (rpmDiv100 > 0 && rpmDiv100 <= 200) {
        *rpmOut = static_cast<float>(rpmDiv100 * 100);
        return true;
    }

    if (rawStatus >= 300 && rawStatus <= 20000) {
        *rpmOut = static_cast<float>(rawStatus);
        return true;
    }

    return false;
}

static bool InitWMI()
{
    if (g_wmiInitialized && g_pWbemServices)
        return true;

    const fpsoverlay::win32::HResultStatus apartment =
        g_wmiComApartment.initialize(COINIT_MULTITHREADED);
    if (!g_wmiComApartment.usable()) {
        LogLine("WMI COM initialization failed: hr=0x%08lX",
                static_cast<unsigned long>(apartment.value));
        return false;
    }

    const fpsoverlay::win32::HResultStatus security =
        fpsoverlay::win32::InitializeComSecurityForWmi();
    if (!fpsoverlay::win32::IsAcceptedComSecurityResult(security.value)) {
        LogLine("WMI COM security initialization failed: hr=0x%08lX",
                static_cast<unsigned long>(security.value));
        return false;
    }

    fpsoverlay::win32::ComPtr<IWbemLocator> locator;
    HRESULT hr = CoCreateInstance(
        CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWbemLocator, reinterpret_cast<void**>(locator.put()));
    if (FAILED(hr) || !locator) {
        LogLine("WMI locator creation failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }

    fpsoverlay::win32::ComPtr<IWbemServices> services;
    
    // Try OpenHardwareMonitor WMI namespace first (most reliable)
    hr = locator->ConnectServer(
        _bstr_t(L"ROOT\\OpenHardwareMonitor"), nullptr, nullptr, nullptr,
        0, nullptr, nullptr, services.put());
    
    if (FAILED(hr)) {
        // Try standard WMI namespace (works on some systems)
        hr = locator->ConnectServer(
            _bstr_t(L"ROOT\\WMI"), nullptr, nullptr, nullptr,
            0, nullptr, nullptr, services.put());
    }
    
    if (FAILED(hr) || !services) {
        LogLine("WMI namespace connection failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }
    
    hr = CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                           nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                           nullptr, EOAC_NONE);
    if (FAILED(hr)) {
        LogLine("WMI proxy security failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }
    
    g_pWbemLocator = locator.release();
    g_pWbemServices = services.release();
    g_wmiInitialized = true;
    return true;
}

static bool InitAsusWMI()
{
    if (g_asusWmiInitialized && g_pAsusWmiServices)
        return true;

    const fpsoverlay::win32::HResultStatus security =
        fpsoverlay::win32::InitializeComSecurityForWmi();
    if (!fpsoverlay::win32::IsAcceptedComSecurityResult(security.value)) {
        LogLine("ASUS WMI COM security initialization failed: hr=0x%08lX",
                static_cast<unsigned long>(security.value));
        return false;
    }

    fpsoverlay::win32::ComPtr<IWbemLocator> locator;
    HRESULT hr = CoCreateInstance(
        CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWbemLocator, reinterpret_cast<void**>(locator.put()));
    if (FAILED(hr) || !locator) {
        LogLine("ASUS WMI locator creation failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }

    fpsoverlay::win32::ComPtr<IWbemServices> services;
    hr = locator->ConnectServer(
        _bstr_t(L"ROOT\\WMI"), nullptr, nullptr, nullptr,
        WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, services.put());
    if (FAILED(hr) || !services) {
        LogLine("ASUS WMI namespace connection failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }

    hr = CoSetProxyBlanket(services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                           nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE,
                           nullptr, EOAC_NONE);
    if (FAILED(hr)) {
        LogLine("ASUS WMI proxy security failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }

    g_pAsusWmiLocator = locator.release();
    g_pAsusWmiServices = services.release();
    g_asusWmiInitialized = true;
    return true;
}

static bool QueryAsusWmiDeviceStatus(DWORD deviceId, DWORD* statusOut)
{
    if (fpsoverlay::time::MonotonicNowMs() <
        g_asusWmiCooldownUntil.load(std::memory_order_acquire)) {
        return false;
    }
    if (!statusOut)
        return false;
    *statusOut = 0;

    fpsoverlay::win32::ScopedComApartment queryApartment;
    const fpsoverlay::win32::HResultStatus apartment =
        queryApartment.initialize(COINIT_MULTITHREADED);
    if (!queryApartment.usable()) {
        LogLine("ASUS WMI query COM initialization failed: hr=0x%08lX",
                static_cast<unsigned long>(apartment.value));
        return false;
    }
    if (!InitAsusWMI())
        return false;

    IEnumWbemClassObject* pEnum = nullptr;
    HRESULT hr = g_pAsusWmiServices->ExecQuery(
        _bstr_t(L"WQL"),
        _bstr_t(L"SELECT * FROM AsusAtkWmi_WMNB"),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr, &pEnum);
    if (FAILED(hr) || !pEnum)
        return false;

    IWbemClassObject* pObj = nullptr;
    ULONG returned = 0;
    hr = pEnum->Next(250, 1, &pObj, &returned);
    pEnum->Release();
    if (FAILED(hr) || returned == 0 || !pObj)
        return false;

    VARIANT vtPath;
    VariantInit(&vtPath);
    hr = pObj->Get(L"__PATH", 0, &vtPath, nullptr, nullptr);
    pObj->Release();
    if (FAILED(hr) || vtPath.vt != VT_BSTR || !vtPath.bstrVal) {
        VariantClear(&vtPath);
        return false;
    }

    IWbemClassObject* pClass = nullptr;
    IWbemClassObject* pInDef = nullptr;
    IWbemClassObject* pInInst = nullptr;
    IWbemClassObject* pOut = nullptr;
    IWbemCallResult* callResult = nullptr;

    hr = g_pAsusWmiServices->GetObject(_bstr_t(L"AsusAtkWmi_WMNB"), 0, nullptr, &pClass, nullptr);
    if (SUCCEEDED(hr) && pClass)
        hr = pClass->GetMethod(L"DSTS", 0, &pInDef, nullptr);
    if (SUCCEEDED(hr) && pInDef)
        hr = pInDef->SpawnInstance(0, &pInInst);
    if (SUCCEEDED(hr) && pInInst) {
        VARIANT vtDev;
        VariantInit(&vtDev);
        vtDev.vt = VT_UI4;
        vtDev.ulVal = deviceId;
        hr = pInInst->Put(L"Device_ID", 0, &vtDev, 0);
        VariantClear(&vtDev);
    }
    if (SUCCEEDED(hr) && pInInst) {
        hr = g_pAsusWmiServices->ExecMethod(
            vtPath.bstrVal, _bstr_t(L"DSTS"),
            WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, pInInst,
            nullptr, &callResult);
    }
    fpsoverlay::win32::WmiObjectResult objectResult =
        fpsoverlay::win32::WmiObjectResult::Failed;
    if (SUCCEEDED(hr) && callResult) {
        hr = callResult->GetResultObject(750, &pOut);
        objectResult = fpsoverlay::win32::ClassifyWmiObjectResult(
            hr, pOut != nullptr);
        if (objectResult == fpsoverlay::win32::WmiObjectResult::TimedOut) {
            g_asusWmiCooldownUntil.store(
                fpsoverlay::time::MonotonicNowMs() + 30000,
                std::memory_order_release);
            LogLine("ASUS WMI DSTS timed out and entered cooldown: device=0x%08lX",
                    (unsigned long)deviceId);
        }
    }

    bool ok = false;
    if (objectResult == fpsoverlay::win32::WmiObjectResult::Ready) {
        VARIANT vtStatus;
        VariantInit(&vtStatus);
        hr = pOut->Get(L"device_status", 0, &vtStatus, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            if (vtStatus.vt == VT_UI4) {
                *statusOut = vtStatus.ulVal;
                ok = true;
            } else if (vtStatus.vt == VT_I4 || vtStatus.vt == VT_INT) {
                *statusOut = static_cast<DWORD>(vtStatus.lVal);
                ok = true;
            }
        }
        VariantClear(&vtStatus);
    }

    if (pOut) pOut->Release();
    if (callResult) callResult->Release();
    if (pInInst) pInInst->Release();
    if (pInDef) pInDef->Release();
    if (pClass) pClass->Release();
    VariantClear(&vtPath);
    return ok;
}

static bool QueryAsusFanRpmFromDevices(const DWORD* ids, int idCount, float* rpmOut)
{
    if (!rpmOut)
        return false;
    *rpmOut = 0.0f;

    for (int i = 0; i < idCount; ++i) {
        DWORD devid = ids[i];
        DWORD atkFirst = 0;
        DWORD atkStatus = 0;
        if (QueryAsusAtkAcpiDeviceStatus(devid, &atkFirst, &atkStatus) &&
            (DecodeAsusFanRpm(atkStatus, rpmOut) || DecodeAsusFanRpm(atkFirst, rpmOut))) {
            return true;
        }

        DWORD status = 0;
        if (!QueryAsusWmiDeviceStatus(devid, &status))
            continue;

        // ASUS fan reads return RPM/100 in the low 16 bits on most BIOSes.
        // Some BIOSes do not set the generic presence bit for this read path.
        if (DecodeAsusFanRpm(status, rpmOut))
            return true;
    }
    return false;
}

static bool QueryAsusWmiFanRpm(bool gpuFan, float* rpmOut)
{
    if (gpuFan) {
        const DWORD gpuIds[] = { ASUS_WMI_DEVID_GPU_FAN_CTRL };
        return QueryAsusFanRpmFromDevices(gpuIds, static_cast<int>(sizeof(gpuIds) / sizeof(gpuIds[0])), rpmOut);
    }

    const DWORD cpuIds[] = { ASUS_WMI_DEVID_CPU_FAN_CTRL, ASUS_WMI_DEVID_LEGACY_FAN_CTRL };
    return QueryAsusFanRpmFromDevices(cpuIds, static_cast<int>(sizeof(cpuIds) / sizeof(cpuIds[0])), rpmOut);
}

static bool QueryAsusSystemFanRpm(float* rpmOut)
{
    const DWORD systemIds[] = { ASUS_WMI_DEVID_MID_FAN_CTRL };
    return QueryAsusFanRpmFromDevices(systemIds, static_cast<int>(sizeof(systemIds) / sizeof(systemIds[0])), rpmOut);
}

static void WriteAsusWmiDiagnostics()
{
    InitConfigPath();
    const std::filesystem::path diagnosticPath =
        std::filesystem::path(g_configPathWide).parent_path() /
        L"asus-wmi-diagnostics.txt";
    std::ofstream out(diagnosticPath, std::ios::out | std::ios::trunc);
    if (!out.is_open())
        return;

    struct Probe { const char* name; DWORD devid; };
    const Probe probes[] = {
        {"CPU fan", ASUS_WMI_DEVID_CPU_FAN_CTRL},
        {"GPU fan", ASUS_WMI_DEVID_GPU_FAN_CTRL},
        {"Middle fan", ASUS_WMI_DEVID_MID_FAN_CTRL},
        {"Legacy fan", ASUS_WMI_DEVID_LEGACY_FAN_CTRL},
    };

    out << "Name\tDeviceId\tATKOk\tATKFirstHex\tATKAdjustedHex\tATKLow16\tATKRPM\tWmiOk\tWmiRawHex\tWmiLow16\tWmiRPM\n";
    for (const Probe& p : probes) {
        DWORD atkFirst = 0;
        DWORD atkStatus = 0;
        bool atkOk = QueryAsusAtkAcpiDeviceStatus(p.devid, &atkFirst, &atkStatus);
        float atkRpmFloat = 0.0f;
        bool atkRpmOk = atkOk && (DecodeAsusFanRpm(atkStatus, &atkRpmFloat) || DecodeAsusFanRpm(atkFirst, &atkRpmFloat));

        DWORD status = 0;
        bool ok = QueryAsusWmiDeviceStatus(p.devid, &status);
        float rpmFloat = 0.0f;
        bool rpmOk = ok && DecodeAsusFanRpm(status, &rpmFloat);

        char atkFirstHex[32];
        char atkAdjustedHex[32];
        char wmiHex[32];
        snprintf(atkFirstHex, sizeof(atkFirstHex), "0x%08X", atkFirst);
        snprintf(atkAdjustedHex, sizeof(atkAdjustedHex), "0x%08X", atkStatus);
        snprintf(wmiHex, sizeof(wmiHex), "0x%08X", status);
        out << p.name << '\t' << "0x" << std::hex << p.devid << std::dec << '\t'
            << (atkOk ? "1" : "0") << '\t' << atkFirstHex << '\t' << atkAdjustedHex << '\t'
            << (atkStatus & 0xffff) << '\t' << (atkRpmOk ? static_cast<DWORD>(atkRpmFloat) : 0) << '\t'
            << (ok ? "1" : "0") << '\t' << wmiHex << '\t'
            << (status & 0xffff) << '\t' << (rpmOk ? static_cast<DWORD>(rpmFloat) : 0) << '\n';
    }
}

static void ShutdownWMI()
{
    if (g_hAsusAtkAcpi != INVALID_HANDLE_VALUE) {
        CloseHandle(g_hAsusAtkAcpi);
        g_hAsusAtkAcpi = INVALID_HANDLE_VALUE;
    }
    if (g_pWbemServices) { g_pWbemServices->Release(); g_pWbemServices = nullptr; }
    if (g_pWbemLocator)  { g_pWbemLocator->Release();  g_pWbemLocator  = nullptr; }
    if (g_pAsusWmiServices) { g_pAsusWmiServices->Release(); g_pAsusWmiServices = nullptr; }
    if (g_pAsusWmiLocator)  { g_pAsusWmiLocator->Release();  g_pAsusWmiLocator  = nullptr; }
    g_wmiInitialized = false;
    g_asusWmiInitialized = false;
    g_wmiComApartment.reset();
}

static float QueryCpuTemperature()
{
    if (!g_wmiInitialized || !g_pWbemServices) return 0.0f;
    
    IEnumWbemClassObject* pEnumerator = nullptr;
    HRESULT hr;
    
    // Try OpenHardwareMonitor sensor query
    hr = g_pWbemServices->ExecQuery(
        _bstr_t(L"WQL"),
        _bstr_t(L"SELECT Value FROM Sensor WHERE SensorType='Temperature' AND Name LIKE '%CPU%'"),
        WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
        nullptr, &pEnumerator);
    
    if (FAILED(hr)) {
        // Try MSAcpi_ThermalZoneTemperature (built-in, but less reliable)
        hr = g_pWbemServices->ExecQuery(
            _bstr_t(L"WQL"),
            _bstr_t(L"SELECT CurrentTemperature FROM MSAcpi_ThermalZoneTemperature"),
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
            nullptr, &pEnumerator);
    }
    
    if (FAILED(hr) || !pEnumerator) return 0.0f;
    
    float temp = 0.0f;
    IWbemClassObject* pObj = nullptr;
    ULONG returned = 0;
    
    if (pEnumerator->Next(500, 1, &pObj, &returned) == S_OK && returned > 0) {
        VARIANT vtProp;
        VariantInit(&vtProp);
        
        // Try "Value" first (OpenHardwareMonitor)
        hr = pObj->Get(L"Value", 0, &vtProp, nullptr, nullptr);
        if (SUCCEEDED(hr) && vtProp.vt == VT_R4) {
            temp = vtProp.fltVal;
        } else {
            // Try "CurrentTemperature" (MSAcpi - returns in tenths of Kelvin)
            VariantClear(&vtProp);
            hr = pObj->Get(L"CurrentTemperature", 0, &vtProp, nullptr, nullptr);
            if (SUCCEEDED(hr) && (vtProp.vt == VT_I4 || vtProp.vt == VT_UI4)) {
                // Convert from tenths of Kelvin to Celsius
                temp = (vtProp.lVal / 10.0f) - 273.15f;
            }
        }
        VariantClear(&vtProp);
        pObj->Release();
    }
    
    pEnumerator->Release();
    return temp;
}

static void WmiCpuWorkerMain()
{
    fpsoverlay::win32::ScopedComApartment apartment;
    apartment.initialize(COINIT_MULTITHREADED);
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(g_wmiCpuWorkerMutex);
            g_wmiCpuWorkerCv.wait(lock, []() {
                return g_wmiCpuWorkerStop || g_wmiCpuPollRequested;
            });
            if (g_wmiCpuWorkerStop)
                break;
            g_wmiCpuPollRequested = false;
        }

        const float temperatureC = apartment.usable()
            ? QueryCpuTemperature() : 0.0f;
        const bool available =
            std::isfinite(temperatureC) && temperatureC > 0.0f && temperatureC < 150.0f;
        {
            std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
            g_wmiCpuResultC = available ? temperatureC : 0.0f;
            g_wmiCpuResultAvailable = available;
            g_wmiCpuResultReady = true;
        }
    }
}

static void StartWmiCpuWorker()
{
    if (!g_wmiInitialized || g_wmiCpuWorkerThread.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
        g_wmiCpuWorkerStop = false;
        g_wmiCpuPollRequested = true;
        g_wmiCpuResultReady = false;
    }
    try {
        g_wmiCpuWorkerThread = std::thread(WmiCpuWorkerMain);
    } catch (...) {
        std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
        g_wmiCpuWorkerStop = true;
        g_wmiCpuPollRequested = false;
        LogLine("WMI CPU worker thread creation failed");
        return;
    }
    g_wmiCpuWorkerCv.notify_one();
}

static void RequestWmiCpuPoll()
{
    if (!g_wmiCpuWorkerThread.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
        if (g_wmiCpuWorkerStop)
            return;
        g_wmiCpuPollRequested = true;
    }
    g_wmiCpuWorkerCv.notify_one();
}

static void ApplyWmiCpuSnapshot()
{
    float temperatureC = 0.0f;
    bool available = false;
    {
        std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
        if (!g_wmiCpuResultReady)
            return;
        temperatureC = g_wmiCpuResultC;
        available = g_wmiCpuResultAvailable;
        g_wmiCpuResultReady = false;
    }

    bool hasLhwmCpuTemperature = false;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        hasLhwmCpuTemperature =
            g_lhwmAvailable.load(std::memory_order_acquire) &&
            !g_lhwmCpuTempPath.empty() && g_lhwmCpuTemp > 0.0f;
    }
    if (hasLhwmCpuTemperature)
        return;
    g_cpuTemp = available ? temperatureC : 0.0f;
    g_cpuTempAvailable = available;
}

static void StopWmiCpuWorker()
{
    {
        std::lock_guard<std::mutex> lock(g_wmiCpuWorkerMutex);
        g_wmiCpuWorkerStop = true;
    }
    g_wmiCpuWorkerCv.notify_one();
    if (g_wmiCpuWorkerThread.joinable())
        g_wmiCpuWorkerThread.join();
}

// ═══════════════════════════════════════════════════════════════════════════
// PawnIO Driver Installation — required for LibreHardwareMonitor
// ═══════════════════════════════════════════════════════════════════════════

static HKEY OpenPawnIOUninstallKeyRead()
{
    HKEY hKey = nullptr;
    if (RegOpenKeyExA(
            HKEY_LOCAL_MACHINE,
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO",
            0, KEY_READ, &hKey) == ERROR_SUCCESS)
        return hKey;
    if (RegOpenKeyExA(
            HKEY_LOCAL_MACHINE,
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\PawnIO",
            0, KEY_READ | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS)
        return hKey;
    return nullptr;
}

static bool RegQuerySzA(HKEY hKey, const char* valueName, char* buf, DWORD cap)
{
    return fpsoverlay::win32::QueryRegistryStringA(
        hKey, valueName, buf, cap);
}

// Check if PawnIO driver is installed via registry
// LibreHardwareMonitor checks: SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\PawnIO
static bool IsPawnIOInstalled()
{
    fpsoverlay::win32::UniqueHKey key(OpenPawnIOUninstallKeyRead());
    if (!key)
        return false;
    char versionStr[64] = {0};
    return RegQuerySzA(
        key.get(), "DisplayVersion", versionStr,
        static_cast<DWORD>(sizeof(versionStr)));
}

static bool GetFileVersionQuad(const char* path, DWORD* verMS, DWORD* verLS)
{
    if (!path || !path[0] || !verMS || !verLS)
        return false;
    DWORD dummy = 0;
    DWORD verSize = GetFileVersionInfoSizeA(path, &dummy);
    if (!verSize)
        return false;
    std::vector<BYTE> data(verSize);
    if (!GetFileVersionInfoA(path, 0, verSize, data.data()))
        return false;
    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT ffiLen = 0;
    if (!VerQueryValueA(data.data(), "\\", reinterpret_cast<void**>(&ffi), &ffiLen) || !ffi ||
        ffiLen < sizeof(VS_FIXEDFILEINFO))
        return false;
    *verMS = ffi->dwFileVersionMS;
    *verLS = ffi->dwFileVersionLS;
    return (*verMS | *verLS) != 0;
}

static bool GetFileVersionQuadW(
    const wchar_t* path, DWORD* verMS, DWORD* verLS)
{
    if (!path || !path[0] || !verMS || !verLS)
        return false;
    DWORD dummy = 0;
    const DWORD versionSize = GetFileVersionInfoSizeW(path, &dummy);
    if (!versionSize)
        return false;
    std::vector<BYTE> data(versionSize);
    if (!GetFileVersionInfoW(path, 0, versionSize, data.data()))
        return false;
    VS_FIXEDFILEINFO* fileInfo = nullptr;
    UINT fileInfoLength = 0;
    if (!VerQueryValueW(data.data(), L"\\",
                        reinterpret_cast<void**>(&fileInfo),
                        &fileInfoLength) ||
        !fileInfo || fileInfoLength < sizeof(VS_FIXEDFILEINFO)) {
        return false;
    }
    *verMS = fileInfo->dwFileVersionMS;
    *verLS = fileInfo->dwFileVersionLS;
    return (*verMS | *verLS) != 0;
}

static bool WriteEmbeddedPawnIOSetupToPathW(const wchar_t* destPath)
{
    if (!destPath || !destPath[0])
        return false;
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(
        module, MAKEINTRESOURCEW(IDR_PAWNIO_SETUP), MAKEINTRESOURCEW(10));
    if (!resource)
        return false;
    HGLOBAL loaded = LoadResource(module, resource);
    const void* data = loaded ? LockResource(loaded) : nullptr;
    const DWORD size = SizeofResource(module, resource);
    if (!data || size == 0)
        return false;

    HANDLE file = CreateFileW(
        destPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const BOOL writeOk = WriteFile(file, data, size, &written, nullptr);
    const BOOL flushOk = writeOk ? FlushFileBuffers(file) : FALSE;
    CloseHandle(file);
    if (!writeOk || !flushOk || written != size) {
        DeleteFileW(destPath);
        return false;
    }
    return true;
}

static bool CreateSecurePawnIoInstallerDirectory(
    std::filesystem::path& directory)
{
    wchar_t programData[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(
            nullptr, CSIDL_COMMON_APPDATA, nullptr,
            SHGFP_TYPE_CURRENT, programData))) {
        return false;
    }

    GUID guid = {};
    wchar_t guidText[64] = {};
    if (FAILED(CoCreateGuid(&guid)) ||
        StringFromGUID2(guid, guidText, ARRAYSIZE(guidText)) <= 0) {
        return false;
    }
    for (wchar_t* character = guidText; *character; ++character) {
        if (*character == L'{' || *character == L'}')
            *character = L'_';
    }
    directory = std::filesystem::path(programData) /
        (std::wstring(L"FPSOverlay-Installer-") + guidText);

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    constexpr const wchar_t* kInstallerDirectorySddl =
        L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            kInstallerDirectorySddl, SDDL_REVISION_1,
            &descriptor, nullptr)) {
        return false;
    }
    SECURITY_ATTRIBUTES attributes = {};
    attributes.nLength = sizeof(attributes);
    attributes.lpSecurityDescriptor = descriptor;
    const BOOL created = CreateDirectoryW(directory.c_str(), &attributes);
    LocalFree(descriptor);
    return created != FALSE;
}

static bool GetBundledPawnIOSetupVersion(DWORD* verMS, DWORD* verLS)
{
    std::filesystem::path installerDirectory;
    if (!CreateSecurePawnIoInstallerDirectory(installerDirectory))
        return false;
    const std::filesystem::path installerPath =
        installerDirectory / L"PawnIO_setup.exe";
    if (!WriteEmbeddedPawnIOSetupToPathW(installerPath.c_str())) {
        RemoveDirectoryW(installerDirectory.c_str());
        return false;
    }
    const bool ok = GetFileVersionQuadW(installerPath.c_str(), verMS, verLS);
    DeleteFileW(installerPath.c_str());
    RemoveDirectoryW(installerDirectory.c_str());
    return ok;
}

static void StripPathFromDisplayIcon(const char* raw, char* out, size_t cap)
{
    if (!cap) return;
    out[0] = '\0';
    if (!raw || !raw[0]) return;
    const char* p = raw;
    if (*p == '"') {
        ++p;
        const char* q = strchr(p, '"');
        if (q) {
            size_t n = (size_t)(q - p);
            if (n >= cap) n = cap - 1;
            memcpy(out, p, n);
            out[n] = '\0';
        }
        return;
    }
    const char* comma = strchr(p, ',');
    size_t n = comma ? (size_t)(comma - p) : strlen(p);
    while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void ExtractFirstQuotedPath(const char* raw, char* out, size_t cap)
{
    if (!cap) return;
    out[0] = '\0';
    if (!raw || !raw[0]) return;
    while (*raw == ' ' || *raw == '\t') ++raw;
    if (*raw == '"') {
        StripPathFromDisplayIcon(raw, out, cap);
        return;
    }
    const char* sp = raw;
    const char* end = raw;
    while (*end && *end != ' ' && *end != '\t') ++end;
    size_t n = (size_t)(end - sp);
    if (n >= cap) n = cap - 1;
    memcpy(out, sp, n);
    out[n] = '\0';
}

static bool PathFileExistsA_(const char* p)
{
    return p && p[0] && GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static bool TryJoinExe(char* out, size_t cap, const char* dir, const char* exeName)
{
    if (!dir || !dir[0]) return false;
    size_t len = strlen(dir);
    while (len > 0 && (dir[len - 1] == '\\' || dir[len - 1] == '/')) len--;
    int n = snprintf(out, cap, "%.*s\\%s", (int)len, dir, exeName);
    return n > 0 && (size_t)n < cap && PathFileExistsA_(out);
}

static bool ParseDisplayVersionToQuad(const char* s, DWORD* verMS, DWORD* verLS)
{
    if (!s || !verMS || !verLS) return false;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s == 'v' || *s == 'V') ++s;
    int v[4] = {0, 0, 0, 0};
    int n = 0;
    const char* p = s;
    while (n < 4 && *p) {
        char* end = nullptr;
        long x = strtol(p, &end, 10);
        if (end == p) break;
        v[n++] = (int)x;
        p = end;
        if (*p == '.' || *p == ',') ++p;
        else if (*p == '-' || *p == '+') break;
        else if (*p && (*p < '0' || *p > '9')) break;
    }
    if (n == 0) return false;
    WORD maj = (WORD)(n >= 1 ? v[0] : 0);
    WORD minr = (WORD)(n >= 2 ? v[1] : 0);
    WORD pat = (WORD)(n >= 3 ? v[2] : 0);
    WORD bld = (WORD)(n >= 4 ? v[3] : 0);
    *verMS = ((DWORD)maj << 16) | (DWORD)minr;
    *verLS = ((DWORD)pat << 16) | (DWORD)bld;
    return true;
}

// Installed version: prefer file version from uninstall-related paths, else DisplayVersion string.
static bool GetInstalledPawnIOVersionQuad(DWORD* verMS, DWORD* verLS)
{
    if (!verMS || !verLS) return false;
    *verMS = *verLS = 0;
    HKEY hKey = OpenPawnIOUninstallKeyRead();
    if (!hKey)
        return false;

    char buf512[512];
    char path[MAX_PATH];

    auto tryPath = [&](const char* candidate) -> bool {
        if (!candidate || !candidate[0]) return false;
        if (!PathFileExistsA_(candidate)) return false;
        return GetFileVersionQuad(candidate, verMS, verLS);
    };

    bool got = false;
    if (RegQuerySzA(hKey, "DisplayIcon", buf512, sizeof(buf512))) {
        StripPathFromDisplayIcon(buf512, path, sizeof(path));
        got = tryPath(path);
    }
    if (!got) {
        DWORD typ = 0;
        DWORD sz = sizeof(buf512);
        if (RegQueryValueExA(hKey, "InstallLocation", nullptr, &typ,
                             reinterpret_cast<LPBYTE>(buf512), &sz) == ERROR_SUCCESS &&
            (typ == REG_SZ || typ == REG_EXPAND_SZ) && buf512[0]) {
            buf512[sizeof(buf512) - 1] = '\0';
            if (typ == REG_EXPAND_SZ) {
                char expanded[512];
                if (ExpandEnvironmentStringsA(buf512, expanded, sizeof(expanded)) > 1)
                    snprintf(buf512, sizeof(buf512), "%s", expanded);
            }
            if (TryJoinExe(path, sizeof(path), buf512, "PawnIO.exe") && tryPath(path)) got = true;
            if (!got && TryJoinExe(path, sizeof(path), buf512, "PawnIO_setup.exe") && tryPath(path)) got = true;
        }
    }
    if (!got && RegQuerySzA(hKey, "UninstallString", buf512, sizeof(buf512))) {
        ExtractFirstQuotedPath(buf512, path, sizeof(path));
        if (!got && tryPath(path)) got = true;
    }
    if (!got)
        got = tryPath("C:\\Windows\\System32\\drivers\\PawnIO.sys");

    char disp[64] = {0};
    if (!got && RegQuerySzA(hKey, "DisplayVersion", disp, sizeof(disp)))
        got = ParseDisplayVersionToQuad(disp, verMS, verLS);

    RegCloseKey(hKey);
    return got && (*verMS != 0 || *verLS != 0);
}

static int CompareFileVersionQuad(DWORD aMS, DWORD aLS, DWORD bMS, DWORD bLS)
{
    if (aMS != bMS) return (aMS > bMS) ? 1 : -1;
    if (aLS != bLS) return (aLS > bLS) ? 1 : -1;
    return 0;
}

// Win32_OperatingSystem.LastBootUpTime as CIM datetime -> FILETIME (UTC).
// The trailing +/-minutes is the WMI UTC offset; ignoring it made last boot look "newer" than the
// install marker and cleared PawnIORequiresReboot incorrectly on some locales.
static bool CimDateTimeStringToFileTimeUtc(const wchar_t* wsz, FILETIME* pft)
{
    if (!wsz || !pft) return false;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (swscanf_s(wsz, L"%4d%2d%2d%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6)
        return false;

    int biasMin = 0;
    const wchar_t* dot = wcschr(wsz, L'.');
    if (dot) {
        const wchar_t* p = dot + 1;
        while (*p && iswdigit(*p)) ++p;
        if (*p == L'+' || *p == L'-')
            biasMin = _wtoi(p);
    } else {
        const wchar_t* q = wsz + 14;
        while (*q && *q != L'+' && *q != L'-') ++q;
        if (*q == L'+' || *q == L'-')
            biasMin = _wtoi(q);
    }

    struct tm t = {};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    time_t tt = _mkgmtime(&t);
    if (tt == (time_t)-1) return false;
    tt -= (time_t)biasMin * 60;

    ULARGE_INTEGER u;
    u.QuadPart = (unsigned long long)(tt + 11644473600LL) * 10000000ULL;
    pft->dwLowDateTime = u.LowPart;
    pft->dwHighDateTime = u.HighPart;
    return true;
}

static bool WmiQueryLastBootUtcFileTime(FILETIME* pft)
{
    if (!pft) return false;
    pft->dwLowDateTime = pft->dwHighDateTime = 0;
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comNeedsUninit = SUCCEEDED(hrInit);
    if (FAILED(hrInit) && hrInit != RPC_E_CHANGED_MODE)
        return false;

    IWbemLocator* pLoc = nullptr;
    IWbemServices* pSvc = nullptr;
    IEnumWbemClassObject* pEnum = nullptr;
    IWbemClassObject* pObj = nullptr;
    VARIANT vt;
    VariantInit(&vt);
    ULONG ret = 0;
    bool ok = false;

    HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator,
                                  reinterpret_cast<void**>(&pLoc));
    if (FAILED(hr) || !pLoc) goto wmi_cleanup;

    hr = pLoc->ConnectServer(_bstr_t(L"ROOT\\CIMV2"), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &pSvc);
    if (FAILED(hr) || !pSvc) goto wmi_cleanup;

    hr = CoSetProxyBlanket(pSvc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL,
                           RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    if (FAILED(hr)) goto wmi_cleanup;

    hr = pSvc->ExecQuery(_bstr_t(L"WQL"), _bstr_t(L"SELECT LastBootUpTime FROM Win32_OperatingSystem"),
                         WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &pEnum);
    if (FAILED(hr) || !pEnum) goto wmi_cleanup;

    if (pEnum->Next(WBEM_INFINITE, 1, &pObj, &ret) != S_OK || !pObj) goto wmi_cleanup;

    hr = pObj->Get(L"LastBootUpTime", 0, &vt, nullptr, nullptr);
    if (FAILED(hr)) goto wmi_cleanup;
    if (vt.vt == VT_BSTR && vt.bstrVal)
        ok = CimDateTimeStringToFileTimeUtc(vt.bstrVal, pft);

wmi_cleanup:
    VariantClear(&vt);
    if (pObj) pObj->Release();
    if (pEnum) pEnum->Release();
    if (pSvc) pSvc->Release();
    if (pLoc) pLoc->Release();
    if (comNeedsUninit) CoUninitialize();
    return ok;
}

static bool CommitPawnIORebootPendingToIni()
{
    InitConfigPath();
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    char hex[20];
    snprintf(hex, sizeof(hex), "%016llX", (unsigned long long)u.QuadPart);

    for (int attempt = 0; attempt < 12; attempt++) {
        if (!WritePawnIORebootPendingStateFile(hex)) {
            Sleep(30);
            continue;
        }
        WriteIniStr("App", "PawnIOInstallUtcHex", hex);
        WriteIniInt("App", "PawnIORequiresReboot", 1);

        char verifyFile[48] = {};
        const bool fileOk =
            ReadPawnIORebootPendingStateFile(verifyFile, sizeof(verifyFile)) && (_stricmp(verifyFile, hex) == 0);
        if (!fileOk) {
            Sleep(30);
            continue;
        }

        if (ReadIniInt("App", "PawnIORequiresReboot", 0) == 0) {
            WriteIniStr("App", "PawnIOInstallUtcHex", hex);
            WriteIniInt("App", "PawnIORequiresReboot", 1);
        }
        char verify[40] = {};
        ReadIniStr("App", "PawnIOInstallUtcHex", verify, sizeof(verify));
        if (_stricmp(verify, hex) != 0) {
            WriteIniStr("App", "PawnIOInstallUtcHex", hex);
            WriteIniInt("App", "PawnIORequiresReboot", 1);
            ReadIniStr("App", "PawnIOInstallUtcHex", verify, sizeof(verify));
        }
        if (ReadIniInt("App", "PawnIORequiresReboot", 0) != 0 && _stricmp(verify, hex) == 0)
            return true;

        // Sidecar is authoritative; INI can be flaky with some tools.
        if (fileOk)
            return true;

        Sleep(30);
    }
    return false;
}

static void ClearPawnIORebootPendingAll()
{
    InitConfigPath();
    WriteIniInt("App", "PawnIORequiresReboot", 0);
    WriteIniStr("App", "PawnIOInstallUtcHex", "");
    DeletePawnIORebootPendingStateFile();
}

// Approximate last boot in the same UTC FILETIME domain as GetSystemTimeAsFileTime (install marker).
// Avoids WMI/CIM timezone mismatches that kept the reboot gate latched after a real restart.
static bool ApproxLastBootFromUptimeFileTime(FILETIME* pft)
{
    if (!pft) return false;
    FILETIME nowFt = {};
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER now;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    const ULONGLONG uptime100ns = GetTickCount64() * 10000ULL;
    if (uptime100ns == 0 || now.QuadPart <= uptime100ns)
        return false;
    ULARGE_INTEGER boot;
    boot.QuadPart = now.QuadPart - uptime100ns;
    pft->dwLowDateTime = boot.LowPart;
    pft->dwHighDateTime = boot.HighPart;
    return true;
}

// bootFt and markerFt must be comparable (same epoch). minSlack100ns avoids borderline ties.
static bool LastBootUtcPlausiblyAfterPawnIOInstall(const FILETIME* bootFt, const FILETIME* markerFt,
                                                   ULONGLONG minSlack100ns)
{
    ULARGE_INTEGER b, m;
    b.LowPart = bootFt->dwLowDateTime;
    b.HighPart = bootFt->dwHighDateTime;
    m.LowPart = markerFt->dwLowDateTime;
    m.HighPart = markerFt->dwHighDateTime;
    if (b.QuadPart <= m.QuadPart)
        return false;
    return (b.QuadPart - m.QuadPart) >= minSlack100ns;
}

static bool ReadPawnIOInstallMarkerFileTime(FILETIME* pft)
{
    if (!pft) return false;
    char hex[32] = {};
    ReadIniStr("App", "PawnIOInstallUtcHex", hex, sizeof(hex));
    if (strlen(hex) != 16) return false;
    unsigned long long v = 0;
    if (sscanf_s(hex, "%llx", &v) != 1) return false;
    ULARGE_INTEGER u;
    u.QuadPart = v;
    pft->dwLowDateTime = u.LowPart;
    pft->dwHighDateTime = u.HighPart;
    return true;
}

static bool AcquireShutdownPrivilege()
{
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return false;
    TOKEN_PRIVILEGES tkp = {};
    tkp.PrivilegeCount = 1;
    tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueA(nullptr, "SeShutdownPrivilege", &tkp.Privileges[0].Luid)) {
        CloseHandle(hToken);
        return false;
    }
    BOOL ok = AdjustTokenPrivileges(hToken, FALSE, &tkp, 0, nullptr, nullptr);
    CloseHandle(hToken);
    return ok != FALSE;
}

// Same restart choice whenever a reboot is required (post-install / gate / WMI / bad marker).
// MB_SYSTEMMODAL + topmost + foreground so it is not lost behind other windows.
static void ForceShowPawnIORestartRequiredDialogThenExit(const wchar_t* situationLead)
{
    const UINT kMb =
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_TOPMOST | MB_SETFOREGROUND | MB_SYSTEMMODAL;

    wchar_t body[2048];
    _snwprintf_s(body, _TRUNCATE,
                 L"%s\n\n"
                 L"重要提示：重启前请先保存其他应用中的工作，未保存的数据可能会丢失。\n\n"
                 L"FPS Overlay 需要完整重启系统后才能运行。\n\n"
                 L"选择“是”：现在重启此电脑（FPS Overlay 会先关闭）\n"
                 L"选择“否”：稍后重启（FPS Overlay 会关闭；准备好后请使用“开始”>“电源”>“重启”）\n\n",
                 situationLead ? situationLead : L"");

    const int r = MessageBoxW(nullptr, body, L"FPS Overlay - 需要重启", kMb);

    if (r == IDYES) {
        if (AcquireShutdownPrivilege()) {
            ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG,
                          SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_INSTALLATION |
                              SHTDN_REASON_FLAG_PLANNED);
        }
        MessageBoxW(nullptr,
                      L"无法自动重启。请手动重启电脑（开始 > 电源 > 重启），然后再次启动 FPS Overlay。",
                      L"FPS Overlay",
                      MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND | MB_SYSTEMMODAL);
    }
    ExitProcess(0);
}

// Block startup until Windows has rebooted since the last PawnIO install/update (config.ini [App] + sidecar state).
static void CheckPawnIORebootGateOrExit()
{
    InitConfigPath();

    char hex[48] = {};
    ReadIniStr("App", "PawnIOInstallUtcHex", hex, sizeof(hex));
    char fileHex[48] = {};
    const bool fileOk = ReadPawnIORebootPendingStateFile(fileHex, sizeof(fileHex));
    int rb = ReadIniInt("App", "PawnIORequiresReboot", 0);

    if (fileOk) {
        if (rb == 0 || _stricmp(hex, fileHex) != 0 || strlen(hex) != 16) {
            WriteIniStr("App", "PawnIOInstallUtcHex", fileHex);
            WriteIniInt("App", "PawnIORequiresReboot", 1);
        }
        snprintf(hex, sizeof(hex), "%s", fileHex);
        rb = 1;
    }

    if (rb == 0)
        return;

    FILETIME marker = {};
    if (!ReadPawnIOInstallMarkerFileTime(&marker)) {
        ForceShowPawnIORestartRequiredDialogThenExit(
            L"PawnIO 安装或更新后，FPS Overlay 正在等待系统重启，"
            L"但 config.ini 中的重启标记缺失或无效。\n\n"
            L"如果重启 Windows 后仍然出现此提示，请删除 config.ini 中 [App] 下的 PawnIORequiresReboot 和 "
            L"PawnIOInstallUtcHex，并删除 overlay.exe 旁边的 fpsoverlay-pawnio-reboot.state。");
        return;
    }

    FILETIME bootApprox = {};
    const bool haveBootApprox = ApproxLastBootFromUptimeFileTime(&bootApprox);
    if (haveBootApprox && LastBootUtcPlausiblyAfterPawnIOInstall(&bootApprox, &marker, 3ULL * 10000000ULL)) {
        ClearPawnIORebootPendingAll();
        return;
    }

    FILETIME bootWmi = {};
    const bool haveBootWmi = WmiQueryLastBootUtcFileTime(&bootWmi);
    if (haveBootWmi && LastBootUtcPlausiblyAfterPawnIOInstall(&bootWmi, &marker, 45ULL * 10000000ULL)) {
        ClearPawnIORebootPendingAll();
        return;
    }

    if (!haveBootApprox && !haveBootWmi) {
        ForceShowPawnIORestartRequiredDialogThenExit(
            L"FPS Overlay 无法确认此电脑是否已在 PawnIO 安装或更新后重启"
            L"（Windows 未能报告上次启动时间）。仍然需要完整重启一次。");
        return;
    }

    ForceShowPawnIORestartRequiredDialogThenExit(
        L"使用 FPS Overlay 前必须先重启 Windows。\n\n"
        L"PawnIO 之前已经安装或更新，但当前系统会话还没有完成完整重启。");
}

// Called after PawnIO_setup exits 0 and reboot pending is already committed to config.ini.
static void RequireSystemRestartAfterPawnIOSetup()
{
    ForceShowPawnIORestartRequiredDialogThenExit(L"PawnIO 已成功安装或更新。");
}

// Extract embedded PawnIO_setup.exe and run it (-install). Success only if the process exits with code 0.
static bool ExtractAndRunPawnIOSetup()
{
    std::filesystem::path installerDirectory;
    if (!CreateSecurePawnIoInstallerDirectory(installerDirectory))
        return false;
    const std::filesystem::path installerPath =
        installerDirectory / L"PawnIO_setup.exe";
    if (!WriteEmbeddedPawnIOSetupToPathW(installerPath.c_str())) {
        RemoveDirectoryW(installerDirectory.c_str());
        return false;

    }

    // Keep a read handle without write/delete sharing until the child exits.
    // This prevents replacing the validated embedded installer between write
    // completion and process creation.
    HANDLE installerGuard = CreateFileW(
        installerPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (installerGuard == INVALID_HANDLE_VALUE) {
        DeleteFileW(installerPath.c_str());
        RemoveDirectoryW(installerDirectory.c_str());
        return false;
    }

    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.lpVerb = L"runas";
    sei.lpFile = installerPath.c_str();
    sei.lpParameters = L"-install";
    sei.nShow = SW_HIDE;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;

    if (!ShellExecuteExW(&sei)) {
        CloseHandle(installerGuard);
        DeleteFileW(installerPath.c_str());
        RemoveDirectoryW(installerDirectory.c_str());
        return false;
    }

    if (!sei.hProcess) {
        CloseHandle(installerGuard);
        DeleteFileW(installerPath.c_str());
        RemoveDirectoryW(installerDirectory.c_str());
        return false;
    }

    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD exitCode = (DWORD)-1;
    if (!GetExitCodeProcess(sei.hProcess, &exitCode)) {
        CloseHandle(sei.hProcess);
        CloseHandle(installerGuard);
        DeleteFileW(installerPath.c_str());
        RemoveDirectoryW(installerDirectory.c_str());
        return false;
    }
    CloseHandle(sei.hProcess);
    CloseHandle(installerGuard);
    DeleteFileW(installerPath.c_str());
    RemoveDirectoryW(installerDirectory.c_str());

    if (exitCode == STILL_ACTIVE)
        return false;
    return exitCode == 0;
}

// True if bundled PawnIO_setup.exe is newer than the installed build (skip if we cannot read bundled version).
static bool IsPawnIOOutdatedVsBundled()
{
    DWORD bundledMS = 0, bundledLS = 0;
    if (!GetBundledPawnIOSetupVersion(&bundledMS, &bundledLS))
        return false;
    DWORD installedMS = 0, installedLS = 0;
    if (!GetInstalledPawnIOVersionQuad(&installedMS, &installedLS))
        return false;
    return CompareFileVersionQuad(installedMS, installedLS, bundledMS, bundledLS) < 0;
}

// Block until PawnIO is present and at least as new as the bundled installer, or exit the app.
[[maybe_unused]] static void EnforcePawnIOOrExit()
{
    CheckPawnIORebootGateOrExit();

    for (;;) {
        if (!IsPawnIOInstalled()) {
            int r = MessageBoxW(
                nullptr,
                L"FPS Overlay 需要 PawnIO 驱动。\n\n"
                L"LibreHardwareMonitor 会通过它读取 CPU 和 GPU 温度。"
                L"缺少该驱动时，应用无法继续运行。\n\n"
                L"点击“确定”安装 PawnIO。\n"
                L"点击“取消”退出。",
                L"FPS Overlay - 需要 PawnIO",
                MB_OKCANCEL | MB_ICONWARNING | MB_TOPMOST);
            if (r != IDOK)
                ExitProcess(1);
            if (!ExtractAndRunPawnIOSetup()) {
                MessageBoxW(nullptr,
                              L"PawnIO 安装没有成功完成。安装程序返回了错误"
                              L"（例如，需要先移除现有 PawnIO 版本）。\n\n"
                              L"请在 Windows 设置 > 应用 > 已安装的应用中卸载 PawnIO，然后回到这里再次点击“确定”。",
                              L"FPS Overlay", MB_OK | MB_ICONERROR | MB_TOPMOST);
                continue;
            }
            if (!CommitPawnIORebootPendingToIni()) {
                MessageBoxW(nullptr,
                              L"FPS Overlay 无法保存重启要求（overlay.exe 旁边的 config.ini 或 "
                              L"fpsoverlay-pawnio-reboot.state）。请确认此文件夹可写，然后再次尝试安装 PawnIO。",
                              L"FPS Overlay",
                              MB_OK | MB_ICONERROR | MB_TOPMOST);
                ExitProcess(1);
            }
            RequireSystemRestartAfterPawnIOSetup();
        }

        if (IsPawnIOOutdatedVsBundled()) {
            int r = MessageBoxW(
                nullptr,
                L"你的 PawnIO 驱动版本低于 FPS Overlay 随附版本。\n\n"
                L"过旧的 PawnIO 可能导致 LibreHardwareMonitor 无法正常工作（温度缺失或错误）。"
                L"必须更新后才能继续。\n\n"
                L"点击“确定”立即更新（会替换现有安装）。\n"
                L"点击“取消”退出。",
                L"FPS Overlay - 需要更新 PawnIO",
                MB_OKCANCEL | MB_ICONWARNING | MB_TOPMOST);
            if (r != IDOK)
                ExitProcess(1);
            if (!ExtractAndRunPawnIOSetup()) {
                MessageBoxW(nullptr,
                              L"PawnIO 更新没有成功完成。安装程序返回了错误"
                              L"（例如，需要先移除旧版本再重新安装）。\n\n"
                              L"请在 Windows 设置 > 应用 > 已安装的应用中卸载 PawnIO，然后回到这里再次点击“确定”。",
                              L"FPS Overlay", MB_OK | MB_ICONERROR | MB_TOPMOST);
                continue;
            }
            if (!CommitPawnIORebootPendingToIni()) {
                MessageBoxW(nullptr,
                              L"FPS Overlay 无法保存重启要求（overlay.exe 旁边的 config.ini 或 "
                              L"fpsoverlay-pawnio-reboot.state）。请确认此文件夹可写，然后再次尝试更新 PawnIO。",
                              L"FPS Overlay",
                              MB_OK | MB_ICONERROR | MB_TOPMOST);
                ExitProcess(1);
            }
            RequireSystemRestartAfterPawnIOSetup();
        }
        break;
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// LibreHardwareMonitor (LHWM) — cross-vendor hardware monitoring
// ═══════════════════════════════════════════════════════════════════════════
// True for LHWM "GPU" hardware nodes we should bind sensors to (discrete + integrated).
// Names like "AMD Radeon(TM) Graphics" (ROG Ally / APUs) never matched only "Radeon RX" / GeForce,
// so g_gpuCount stayed 0 and GPU stats were N/A.
static std::string LowerCopy(const std::string& s);

static bool IsLhwmGpuHardwareNode(const std::string& name)
{
    if (name.find("GeForce") != std::string::npos) return true;
    if (name.find("RTX") != std::string::npos) return true;
    if (name.find("GTX") != std::string::npos) return true;
    if (name.find("Radeon RX") != std::string::npos) return true;
    if (name.find("Radeon Pro") != std::string::npos) return true;
    if (name.find("NVIDIA") != std::string::npos) return true;
    if (name.find("Intel") != std::string::npos && name.find("Arc") != std::string::npos) return true;

    // AMD integrated: "Radeon" present but not discrete RX / Pro product lines
    if (name.find("Radeon") != std::string::npos &&
        name.find("Radeon RX") == std::string::npos && name.find("Radeon Pro") == std::string::npos) {
        if (name.find("Graphics") != std::string::npos) return true;
        if (name.find("780M") != std::string::npos || name.find("760M") != std::string::npos ||
            name.find("740M") != std::string::npos ||
            name.find("680M") != std::string::npos || name.find("660M") != std::string::npos)
            return true;
    }

    if (name.find("Intel") != std::string::npos && name.find("Graphics") != std::string::npos) {
        if (name.find("Intel(R) Graphics") != std::string::npos) return true;
        if (name.find("UHD") != std::string::npos || name.find("HD Graphics") != std::string::npos ||
            name.find("Iris") != std::string::npos)
            return true;
    }

    return false;
}

// Find an existing GPU in the list by name, or return -1
static int FindGpuByName(const char* name) {
    for (int i = 0; i < g_gpuCount; i++) {
        if (strcmp(g_gpuList[i].name, name) == 0) return i;
    }
    return -1;
}

static bool PathContainsFragment(const std::string& path, const char* fragment)
{
    return fragment && fragment[0] && path.find(fragment) != std::string::npos;
}

static bool GpuInfoHasPathFragment(const GpuInfo& g, const char* fragment)
{
    if (PathContainsFragment(g.tempPath, fragment) || PathContainsFragment(g.loadPath, fragment) ||
        PathContainsFragment(g.vramUsedPath, fragment) || PathContainsFragment(g.vramTotalPath, fragment) ||
        PathContainsFragment(g.powerPath, fragment) || PathContainsFragment(g.fanPath, fragment))
        return true;
    for (const auto& e : g.coreClockOpts)
        if (PathContainsFragment(e.second, fragment))
            return true;
    return false;
}

static bool GpuInfoHasExactPath(const GpuInfo& g, const char* path)
{
    if (!path || !path[0])
        return false;
    if (g.tempPath == path || g.loadPath == path || g.vramUsedPath == path || g.vramTotalPath == path ||
        g.powerPath == path || g.fanPath == path)
        return true;
    for (const auto& e : g.coreClockOpts)
        if (e.second == path)
            return true;
    return false;
}

static bool GpuLooksDiscrete(const GpuInfo& g)
{
    std::string n = LowerCopy(g.name);
    return n.find("nvidia") != std::string::npos || n.find("geforce") != std::string::npos ||
           n.find("rtx") != std::string::npos || n.find("gtx") != std::string::npos ||
           n.find("radeon rx") != std::string::npos || n.find("radeon pro") != std::string::npos;
}

static int GpuTelemetryScore(const GpuInfo& g)
{
    int score = 0;
    if (GpuLooksDiscrete(g)) score += 30;
    if (!g.tempPath.empty()) score += 40;
    if (!g.loadPath.empty()) score += 10;
    if (!g.vramUsedPath.empty() && !g.vramTotalPath.empty()) score += 25;
    if (!g.powerPath.empty()) score += 20;
    if (!g.coreClockOpts.empty()) score += 5;
    if (!g.memTempPath.empty()) score += 5;
    if (!g.fanPath.empty()) score += 2;
    return score;
}

static int ChooseBestTelemetryGpuIndex()
{
    int best = -1;
    int bestScore = -1;
    for (int i = 0; i < g_gpuCount; ++i) {
        const int score = GpuTelemetryScore(g_gpuList[i]);
        if (score > bestScore) {
            best = i;
            bestScore = score;
        }
    }
    return best;
}

static bool ShouldPreferTelemetryGpu(int configuredIndex, int bestIndex)
{
    if (configuredIndex < 0 || configuredIndex >= g_gpuCount ||
        bestIndex < 0 || bestIndex >= g_gpuCount ||
        configuredIndex == bestIndex)
        return false;

    const GpuInfo& configured = g_gpuList[configuredIndex];
    const GpuInfo& best = g_gpuList[bestIndex];

    const bool configuredMissingCore =
        configured.tempPath.empty() ||
        configured.vramUsedPath.empty() ||
        configured.vramTotalPath.empty() ||
        configured.powerPath.empty();

    const bool bestHasCore =
        !best.tempPath.empty() &&
        !best.vramUsedPath.empty() &&
        !best.vramTotalPath.empty();

    if (!configuredMissingCore || !bestHasCore)
        return false;

    return GpuTelemetryScore(best) >= GpuTelemetryScore(configured) + 35;
}

static int ChooseBestGpuIndex()
{
    if (g_gpuCount <= 0)
        return 0;

    const int telemetryBest = ChooseBestTelemetryGpuIndex();

    if (g_Config.gpuCoreFreqPath[0]) {
        for (int i = 0; i < g_gpuCount; ++i) {
            if (GpuInfoHasExactPath(g_gpuList[i], g_Config.gpuCoreFreqPath)) {
                if (ShouldPreferTelemetryGpu(i, telemetryBest))
                    return telemetryBest;
                return i;
            }
        }
        if (strstr(g_Config.gpuCoreFreqPath, "/gpu-nvidia/")) {
            for (int i = 0; i < g_gpuCount; ++i)
                if (GpuInfoHasPathFragment(g_gpuList[i], "/gpu-nvidia/"))
                    return i;
        }
        if (strstr(g_Config.gpuCoreFreqPath, "/gpu-amd/")) {
            for (int i = 0; i < g_gpuCount; ++i)
                if (GpuInfoHasPathFragment(g_gpuList[i], "/gpu-amd/"))
                    return i;
        }
    }

    if (g_Config.selectedGpu >= 0 && g_Config.selectedGpu < g_gpuCount) {
        if (ShouldPreferTelemetryGpu(g_Config.selectedGpu, telemetryBest))
            return telemetryBest;
        if (GpuLooksDiscrete(g_gpuList[g_Config.selectedGpu]))
            return g_Config.selectedGpu;
    }

    if (telemetryBest >= 0 && GpuLooksDiscrete(g_gpuList[telemetryBest]))
        return telemetryBest;

    for (int i = 0; i < g_gpuCount; ++i)
        if (GpuLooksDiscrete(g_gpuList[i]))
            return i;

    if (telemetryBest >= 0)
        return telemetryBest;

    if (g_Config.selectedGpu >= 0 && g_Config.selectedGpu < g_gpuCount)
        return g_Config.selectedGpu;
    return 0;
}

static bool IsGpuMemoryClockSensor(const std::string& name)
{
    std::string n;
    n.reserve(name.size());
    for (char c : name)
        n += (char)tolower((unsigned char)c);
    if (n.find("memory") != std::string::npos && n.find("clock") != std::string::npos)
        return true;
    if (n.find("hbm") != std::string::npos)
        return true;
    if (n.find("vram") != std::string::npos && n.find("clock") != std::string::npos)
        return true;
    return false;
}

// LHWM exposes several "*Memory Total*" sensors on APUs (e.g. ROG Ally). "Shared Memory Total"
// contains the substring "Memory Total" and can overwrite "GPU Memory Total" (last match wins).
// Prefer the same row users see in LHM: GPU Memory Total, then dedicated/D3D, not shared pool.
static int VramTotalSensorPriority(const std::string& sensorName)
{
    std::string n;
    n.reserve(sensorName.size());
    for (char c : sensorName)
        n += (char)tolower((unsigned char)c);
    if (n.find("shared") != std::string::npos)
        return -1;
    if (n.find("gpu memory total") != std::string::npos)
        return 100;
    if (n.find("dedicated memory total") != std::string::npos || n.find("d3d dedicated") != std::string::npos)
        return 80;
    if (n.find("memory total") != std::string::npos)
        return 50;
    return -1;
}

// LHM AMD "Soc" (SoC) — must not match "Socket" (substring "Soc" inside "Socket").
static std::string LowerCopy(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s)
        out += (char)tolower((unsigned char)c);
    return out;
}

static bool IsRogStrixG815LR()
{
    static int cached = -1;
    if (cached >= 0)
        return cached != 0;
    char model[256] = {};
    DWORD size = sizeof(model);
    const LSTATUS status = RegGetValueA(
        HKEY_LOCAL_MACHINE,
        "HARDWARE\\DESCRIPTION\\System\\BIOS",
        "SystemProductName",
        RRF_RT_REG_SZ,
        nullptr,
        model,
        &size);
    const std::string lower = status == ERROR_SUCCESS ? LowerCopy(model) : std::string();
    cached = lower.find("g815lr") != std::string::npos ? 1 : 0;
    return cached != 0;
}

static bool QueryDisplayBrightnessPercent(bool acOnline, float* percentOut)
{
    if (!percentOut)
        return false;
    static ULONGLONG lastQueryTick = 0;
    static bool cachedAvailable = false;
    static float cachedPercent = 50.0f;
    static bool cachedAcOnline = true;
    const ULONGLONG now = GetTickCount64();
    if (lastQueryTick != 0 && now - lastQueryTick < 1000 && cachedAcOnline == acOnline) {
        if (cachedAvailable)
            *percentOut = cachedPercent;
        return cachedAvailable;
    }
    lastQueryTick = now;
    cachedAcOnline = acOnline;
    GUID* activeScheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &activeScheme) != ERROR_SUCCESS || !activeScheme) {
        cachedAvailable = false;
        return false;
    }
    DWORD value = 0;
    const DWORD status = acOnline
        ? PowerReadACValueIndex(nullptr, activeScheme, &GUID_VIDEO_SUBGROUP,
                                &GUID_VIDEO_CURRENT_MONITOR_BRIGHTNESS, &value)
        : PowerReadDCValueIndex(nullptr, activeScheme, &GUID_VIDEO_SUBGROUP,
                                &GUID_VIDEO_CURRENT_MONITOR_BRIGHTNESS, &value);
    LocalFree(activeScheme);
    if (status != ERROR_SUCCESS || value > 100) {
        cachedAvailable = false;
        return false;
    }
    cachedPercent = static_cast<float>(value);
    cachedAvailable = true;
    *percentOut = cachedPercent;
    return true;
}

static bool ContainsAnyLower(const std::string& haystack, const char* const* needles, int count)
{
    for (int i = 0; i < count; i++) {
        if (haystack.find(needles[i]) != std::string::npos)
            return true;
    }
    return false;
}

static bool IsFanLikeSensorName(const std::string& sensorName)
{
    std::string n = LowerCopy(sensorName);
    return n.find("fan") != std::string::npos ||
           n.find("pump") != std::string::npos ||
           n.find("aio") != std::string::npos ||
           n.find("cooler") != std::string::npos;
}

static int CpuClockSensorPriority(const std::string& sensorName)
{
    std::string n = LowerCopy(sensorName);
    if (n.find("bus") != std::string::npos || n.find("memory") != std::string::npos ||
        n.find("fabric") != std::string::npos || n.find("ref") != std::string::npos ||
        n.find("bclk") != std::string::npos)
        return -1;

    int pri = 10;
    if (n.find("effective") != std::string::npos) pri = (std::max)(pri, 110);
    if (n.find("core max") != std::string::npos) pri = (std::max)(pri, 100);
    if (n.find("core #1") != std::string::npos || n.find("core 1") != std::string::npos) pri = (std::max)(pri, 95);
    if (n.find("cpu core") != std::string::npos) pri = (std::max)(pri, 90);
    if (n.find("package") != std::string::npos || n.find("processor") != std::string::npos) pri = (std::max)(pri, 70);
    return pri;
}

static int GpuCoreClockSensorPriority(const std::string& sensorName)
{
    std::string n = LowerCopy(sensorName);
    if (n.find("memory") != std::string::npos || n.find("vram") != std::string::npos ||
        n.find("hbm") != std::string::npos || n.find("video") != std::string::npos)
        return -1;

    int pri = 10;
    if (n == "gpu core") pri = 120;
    else if (n.find("gpu core") != std::string::npos) pri = 110;
    else if (n.find("graphics") != std::string::npos) pri = 80;
    else if (n.find("core") != std::string::npos) pri = 70;
    return pri;
}

static void SortClockOptions()
{
    std::stable_sort(g_cpuClockOpts.begin(), g_cpuClockOpts.end(),
        [](const auto& a, const auto& b) {
            return CpuClockSensorPriority(a.first) > CpuClockSensorPriority(b.first);
        });

    for (int i = 0; i < g_gpuCount; ++i) {
        std::stable_sort(g_gpuList[i].coreClockOpts.begin(), g_gpuList[i].coreClockOpts.end(),
            [](const auto& a, const auto& b) {
                return GpuCoreClockSensorPriority(a.first) > GpuCoreClockSensorPriority(b.first);
            });
    }
}

static void WriteSensorDiagnostics(
    const std::map<std::string, std::vector<std::tuple<std::string, std::string, std::string>>>& sensors)
{
    const std::wstring exePath = fpsoverlay::win32::GetModuleFilePath();
    if (exePath.empty())
        return;
    const std::filesystem::path outputPath =
        std::filesystem::path(exePath).parent_path() / L"sensor-diagnostics.txt";
    if (outputPath.empty())
        return;

    std::ofstream out(outputPath,
                      std::ios::out | std::ios::trunc | std::ios::binary);
    if (!out.is_open())
        return;

    auto cleanField = [](const std::string& value) {
        std::string clean(value.c_str());
        std::replace(clean.begin(), clean.end(), '\t', ' ');
        std::replace(clean.begin(), clean.end(), '\r', ' ');
        std::replace(clean.begin(), clean.end(), '\n', ' ');
        return clean;
    };

    out.write("\xEF\xBB\xBF", 3);
    out << "Hardware\tSensor\tType\tPath\n";
    for (const auto& [hardwareName, sensorList] : sensors) {
        for (const auto& sensorInfo : sensorList) {
            const auto& [sensorName, sensorType, sensorPath] = sensorInfo;
            out << cleanField(hardwareName) << '\t'
                << cleanField(sensorName) << '\t'
                << cleanField(sensorType) << '\t'
                << cleanField(sensorPath) << '\n';
        }
    }
}

static int CpuPowerSensorPriority(const std::string& sensorName, const std::string& hardwareName, bool knownCpuNode)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    if (n.find("dram") != std::string::npos || n.find("gpu") != std::string::npos)
        return -1;

    const char* cpuTerms[] = { "cpu", "processor", "package", "core", "ppt", "tdp", "soc", "apu" };
    int pri = knownCpuNode ? 10 : 0;
    if (ContainsAnyLower(n, cpuTerms, ARRAYSIZE(cpuTerms)) || ContainsAnyLower(h, cpuTerms, ARRAYSIZE(cpuTerms)))
        pri = (std::max)(pri, 40);
    if (n.find("package") != std::string::npos || n.find("cpu total") != std::string::npos)
        pri = (std::max)(pri, 100);
    if (n.find("ppt") != std::string::npos || n.find("apu") != std::string::npos || n.find("soc") != std::string::npos)
        pri = (std::max)(pri, 80);
    return pri > 0 ? pri : -1;
}

static bool ValidLaptopPowerValue(float value)
{
    return std::isfinite(value) && value > 1.0f;
}

struct Aida64PowerValues {
    float inputW = 0.0f;
    float systemW = 0.0f;
    float batteryChargeW = 0.0f;
    float batteryDischargeW = 0.0f;
    std::string inputLabel;
    std::string systemLabel;
};

static std::string AidaXmlField(const std::string& block, const char* field)
{
    const std::string open = std::string("<") + field + ">";
    const std::string close = std::string("</") + field + ">";
    const size_t begin = block.find(open);
    if (begin == std::string::npos)
        return {};
    const size_t valueBegin = begin + open.size();
    const size_t end = block.find(close, valueBegin);
    if (end == std::string::npos)
        return {};
    return block.substr(valueBegin, end - valueBegin);
}

static bool ReadAida64PowerValues(Aida64PowerValues* out)
{
    if (!out)
        return false;
    *out = {};

    HANDLE mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, "AIDA64_SensorValues");
    if (!mapping)
        return false;

    const char* mapped = static_cast<const char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
    if (!mapped) {
        CloseHandle(mapping);
        return false;
    }

    MEMORY_BASIC_INFORMATION memoryInfo = {};
    const size_t mappedSize = VirtualQuery(mapped, &memoryInfo, sizeof(memoryInfo))
        ? memoryInfo.RegionSize
        : 10 * 1024;
    const size_t maxLength = (std::min)(mappedSize, static_cast<size_t>(256 * 1024));
    size_t length = 0;
    while (length < maxLength && mapped[length] != '\0')
        ++length;
    std::string xml(mapped, length);
    UnmapViewOfFile(mapped);
    CloseHandle(mapping);
    if (xml.empty())
        return false;

    int inputPriority = -1;
    int systemPriority = -1;
    size_t pos = 0;
    while ((pos = xml.find("<pwr>", pos)) != std::string::npos) {
        const size_t end = xml.find("</pwr>", pos);
        if (end == std::string::npos)
            break;
        const std::string block = xml.substr(pos, end + 6 - pos);
        pos = end + 6;

        const std::string id = AidaXmlField(block, "id");
        const std::string label = AidaXmlField(block, "label");
        const std::string valueText = AidaXmlField(block, "value");
        const float value = valueText.empty() ? 0.0f : static_cast<float>(strtod(valueText.c_str(), nullptr));
        if (!ValidLaptopPowerValue(std::fabs(value)))
            continue;

        const std::string idLower = LowerCopy(id);
        const std::string labelLower = LowerCopy(label);
        int inputPri = -1;
        if (idLower == "pdcin")
            inputPri = 1000;
        else if (labelLower.find("dc input") != std::string::npos ||
                 labelLower.find("ac input") != std::string::npos)
            inputPri = 900;
        else if (labelLower.find("adapter") != std::string::npos ||
                 labelLower.find("charger") != std::string::npos ||
                 labelLower.find("power supply") != std::string::npos)
            inputPri = 800;
        if (inputPri > inputPriority) {
            inputPriority = inputPri;
            out->inputW = std::fabs(value);
            out->inputLabel = label.empty() ? id : label;
        }

        const bool component =
            labelLower.find("cpu") != std::string::npos ||
            labelLower.find("gpu") != std::string::npos ||
            labelLower.find("battery") != std::string::npos;
        int systemPri = -1;
        if (!component && labelLower.find("total system") != std::string::npos)
            systemPri = 1000;
        else if (!component && labelLower.find("system power") != std::string::npos)
            systemPri = 900;
        else if (!component && labelLower.find("platform power") != std::string::npos)
            systemPri = 800;
        else if (!component && labelLower.find("board power") != std::string::npos)
            systemPri = 700;
        else if (!component && labelLower.find("ec power") != std::string::npos)
            systemPri = 600;
        if (systemPri > systemPriority) {
            systemPriority = systemPri;
            out->systemW = std::fabs(value);
            out->systemLabel = label.empty() ? id : label;
        }

        if (idLower == "pbattchr" || labelLower.find("battery charge") != std::string::npos)
            out->batteryChargeW = std::fabs(value);
        if (idLower == "pbattoutp" || labelLower.find("battery discharge") != std::string::npos)
            out->batteryDischargeW = std::fabs(value);
    }

    return ValidLaptopPowerValue(out->inputW) ||
           ValidLaptopPowerValue(out->systemW) ||
           ValidLaptopPowerValue(out->batteryChargeW) ||
           ValidLaptopPowerValue(out->batteryDischargeW);
}

static void PollExternalPowerStats()
{
    bool hasLhwmBatteryChargePath = false;
    bool hasLhwmBatteryDischargePath = false;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        hasLhwmBatteryChargePath = !g_lhwmBatteryChargePowerPath.empty();
        hasLhwmBatteryDischargePath = !g_lhwmBatteryDischargePowerPath.empty();
    }
    Aida64PowerValues aida;
    if (!ReadAida64PowerValues(&aida)) {
        if (g_aidaPowerActive) {
            if (g_acInputPowerSourceName.rfind("AIDA64", 0) == 0) {
                g_acInputPower = 0.0f;
                g_acInputPowerSourceName.clear();
            }
            if (g_totalSystemPowerSourceName.rfind("AIDA64", 0) == 0) {
                g_totalSystemPower = 0.0f;
                g_totalSystemPowerSourceName.clear();
            }
            if (!hasLhwmBatteryChargePath)
                g_batteryChargePower = 0.0f;
            if (!hasLhwmBatteryDischargePath)
                g_batteryDischargePower = 0.0f;
            g_aidaPowerActive = false;
            LogLine("AIDA64 power shared memory unavailable; using fallback sources");
        }
        return;
    }

    if (g_acInputPowerSourceName.rfind("AIDA64", 0) == 0) {
        g_acInputPower = 0.0f;
        g_acInputPowerSourceName.clear();
    }
    if (g_totalSystemPowerSourceName.rfind("AIDA64", 0) == 0) {
        g_totalSystemPower = 0.0f;
        g_totalSystemPowerSourceName.clear();
    }
    if (g_aidaPowerActive && !hasLhwmBatteryChargePath)
        g_batteryChargePower = 0.0f;
    if (g_aidaPowerActive && !hasLhwmBatteryDischargePath)
        g_batteryDischargePower = 0.0f;

    if (ValidLaptopPowerValue(aida.inputW)) {
        g_acInputPower = aida.inputW;
        g_acInputPowerSourceName =
            aida.inputLabel.empty() ? "AIDA64 / DC Input" : "AIDA64 / " + aida.inputLabel;
    }
    if (ValidLaptopPowerValue(aida.systemW)) {
        g_totalSystemPower = aida.systemW;
        g_totalSystemPowerSourceName =
            aida.systemLabel.empty() ? "AIDA64 / System Power" : "AIDA64 / " + aida.systemLabel;
    }
    if (ValidLaptopPowerValue(aida.batteryChargeW))
        g_batteryChargePower = aida.batteryChargeW;
    if (ValidLaptopPowerValue(aida.batteryDischargeW))
        g_batteryDischargePower = aida.batteryDischargeW;

    if (!g_aidaPowerActive) {
        LogLine("AIDA64 power shared memory active: input=%.1fW system=%.1fW charge=%.1fW discharge=%.1fW",
                aida.inputW, aida.systemW, aida.batteryChargeW, aida.batteryDischargeW);
    }
    g_aidaPowerActive = true;
}

static bool PowerCandidatePathValid(const char* path)
{
    if (!path || !path[0])
        return false;
    for (const auto& candidate : g_powerSensorCandidates)
        if (candidate.path == path)
            return true;
    return false;
}

[[maybe_unused]] static void ApplyManualPowerSensorBindings()
{
    if (PowerCandidatePathValid(g_Config.acInputPowerPath))
        g_lhwmAcInputPowerPath = g_Config.acInputPowerPath;
    else if (g_Config.acInputPowerPath[0])
        g_Config.acInputPowerPath[0] = '\0';

    if (PowerCandidatePathValid(g_Config.totalSystemPowerPath))
        g_lhwmTotalSystemPowerPath = g_Config.totalSystemPowerPath;
    else if (g_Config.totalSystemPowerPath[0])
        g_Config.totalSystemPowerPath[0] = '\0';
}

static int LhwmAcInputPowerPriority(const std::string& sensorName, const std::string& hardwareName)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    int pri = -1;
    if (n.find("ac adapter") != std::string::npos || h.find("ac adapter") != std::string::npos)
        pri = 100;
    if (n.find("adapter") != std::string::npos || h.find("adapter") != std::string::npos)
        pri = (std::max)(pri, 80);
    if ((n.find("input") != std::string::npos || h.find("input") != std::string::npos) &&
        n.find("power") != std::string::npos)
        pri = (std::max)(pri, 70);
    return pri;
}

static int LhwmBatteryPowerPriority(const std::string& sensorName, const std::string& hardwareName, bool charge)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    if (n.find("battery") == std::string::npos && h.find("battery") == std::string::npos)
        return -1;
    if (charge) {
        if (n.find("discharge") != std::string::npos)
            return -1;
        if (n.find("charge rate") != std::string::npos)
            return 100;
        if (n.find("charge") != std::string::npos)
            return 80;
    } else {
        if (n.find("discharge rate") != std::string::npos)
            return 100;
        if (n.find("discharge") != std::string::npos)
            return 80;
    }
    return -1;
}

static int LhwmTotalSystemPowerPriority(const std::string& sensorName, const std::string& hardwareName)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    const std::string combined = h + " " + n + " " + n + " " + h;
    const bool componentNode =
        n.find("cpu") != std::string::npos || n.find("gpu") != std::string::npos ||
        h.find("cpu") != std::string::npos || h.find("gpu") != std::string::npos ||
        h.find("processor") != std::string::npos || h.find("graphics") != std::string::npos ||
        h.find("geforce") != std::string::npos || h.find("radeon") != std::string::npos;
    if (componentNode)
        return -1;
    if (combined.find("total system power") != std::string::npos)
        return 1000;
    if (combined.find("system power") != std::string::npos)
        return 900;
    if (combined.find("platform power") != std::string::npos)
        return 800;
    if (combined.find("board power") != std::string::npos)
        return 700;
    if (combined.find("asus ec power") != std::string::npos)
        return 650;
    if (combined.find("ec power") != std::string::npos)
        return 600;
    // Adapter/input sensors are not direct system meters. They must stay in
    // the AC-input path so LaptopPowerFeature can add battery assistance and
    // subtract battery charging before presenting system power.
    return -1;
}

static void SelectBestLiveSystemPowerSensor()
{
    int bestPriority = -1;
    float bestValue = 0.0f;
    const PowerSensorCandidate* best = nullptr;

    for (const auto& candidate : g_powerSensorCandidates) {
        const int priority = LhwmTotalSystemPowerPriority(candidate.sensorName, candidate.hardwareName);
        if (priority < 0 || priority <= bestPriority)
            continue;
        const float value = ReadLhwmSensorValue(candidate.path);
        if (!ValidLaptopPowerValue(value))
            continue;
        bestPriority = priority;
        bestValue = value;
        best = &candidate;
    }

    if (!best) {
        g_lhwmTotalSystemPowerPath.clear();
        g_totalSystemPower = 0.0f;
        g_totalSystemPowerSourceName.clear();
        return;
    }

    g_lhwmTotalSystemPowerPath = best->path;
    g_totalSystemPower = bestValue;
    std::string hardware = best->hardwareName;
    const size_t marker = hardware.find(" : /");
    if (marker != std::string::npos)
        hardware.resize(marker);
    g_totalSystemPowerSourceName =
        hardware.empty() ? best->sensorName : hardware + " / " + best->sensorName;
}

static int CpuFanSensorPriority(const std::string& sensorName, const std::string& hardwareName)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    if (n.find("gpu") != std::string::npos || h.find("gpu") != std::string::npos)
        return -1;

    int pri = 10;
    if (n.find("cpu") != std::string::npos || h.find("cpu") != std::string::npos)
        pri = 100;
    if (n.find("pump") != std::string::npos || n.find("aio") != std::string::npos)
        pri = (std::max)(pri, 85);
    if (n.find("processor") != std::string::npos)
        pri = (std::max)(pri, 80);
    if (n.find("system") != std::string::npos || n.find("chassis") != std::string::npos ||
        n.find("case") != std::string::npos || n.find("fan #") != std::string::npos)
        pri = (std::max)(pri, 35);
    return pri;
}

static int GpuFanSensorPriority(const std::string& sensorName)
{
    std::string n = LowerCopy(sensorName);
    if (n.find("gpu fan") != std::string::npos)
        return 100;
    if (n.find("gpu") != std::string::npos && n.find("fan") != std::string::npos)
        return 85;
    if (n.find("fan") != std::string::npos)
        return 50;
    return 10;
}

static bool IsAmdSocCpuTempSensorName(const std::string& sensorName)
{
    std::string n;
    n.reserve(sensorName.size());
    for (char c : sensorName)
        n += (char)tolower((unsigned char)c);
    if (n.find("socket") != std::string::npos)
        return false;
    if (n == "soc")
        return true;
    if (n.find("soc") != std::string::npos)
        return true;
    return false;
}

// When SoC / Package is absent, prefer the same die reading users watch in LHM (Core Tctl/Tdie).
static int CpuTempFallbackPriority(const std::string& sensorName)
{
    std::string n;
    n.reserve(sensorName.size());
    for (char c : sensorName)
        n += (char)tolower((unsigned char)c);
    const bool hasCore = (n.find("core") != std::string::npos);
    const bool hasTctl = (n.find("tctl") != std::string::npos);
    const bool hasTdie = (n.find("tdie") != std::string::npos);
    const bool hasCcd  = (n.find("ccd") != std::string::npos);
    if (hasCore && (hasTctl || hasTdie))
        return 100;
    if (hasCcd)
        return 60;
    if (hasTctl || hasTdie)
        return 80;
    return 10;
}

static int CpuTempCandidatePriority(const std::string& sensorName, const std::string& hardwareName, bool knownCpuNode)
{
    std::string n = LowerCopy(sensorName);
    std::string h = LowerCopy(hardwareName);
    const char* rejectTerms[] = { "gpu", "vram", "ssd", "hdd", "drive", "disk", "nvme", "memory", "ambient" };
    if (ContainsAnyLower(n, rejectTerms, ARRAYSIZE(rejectTerms)) || ContainsAnyLower(h, rejectTerms, ARRAYSIZE(rejectTerms)))
        return -1;

    int pri = knownCpuNode ? CpuTempFallbackPriority(sensorName) : 0;
    if (n.find("package") != std::string::npos)
        pri = (std::max)(pri, 120);
    if (IsAmdSocCpuTempSensorName(sensorName))
        pri = (std::max)(pri, 110);

    const char* cpuTerms[] = { "cpu", "processor", "core", "tctl", "tdie", "ccd", "apu", "soc" };
    if (ContainsAnyLower(n, cpuTerms, ARRAYSIZE(cpuTerms)) || ContainsAnyLower(h, cpuTerms, ARRAYSIZE(cpuTerms)))
        pri = (std::max)(pri, 50);
    return pri > 0 ? pri : -1;
}

static bool InitLHWM()
{
    try {
        LhwmSensorMap sensors;
        DWORD nativeException = 0;
        bool mapLoaded = false;
        {
            std::lock_guard<std::mutex> lock(g_lhwmCallMutex);
            if (!LhwmReadsAllowed())
                return false;
            mapLoaded = FillLhwmSensorMapGuarded(&sensors, &nativeException);
            if (nativeException != 0)
                QuarantineLhwmAfterNativeFault(nativeException, "GetHardwareSensorMap");
        }
        if (nativeException != 0) {
            return false;
        }
        if (!mapLoaded)
            return false;
        if (sensors.empty()) return false;
        WriteSensorDiagnostics(sensors);

        std::lock_guard<std::mutex> stateLock(g_lhwmStateMutex);

        g_lhwmCpuTempPath.clear();
        g_lhwmGpuTempPath.clear();
        g_lhwmGpuLoadPath.clear();
        g_lhwmGpuVramUsedPath.clear();
        g_lhwmGpuVramTotalPath.clear();
        g_lhwmCpuPowerPath.clear();
        g_lhwmCpuMemoryPowerPath.clear();
        g_lhwmCpuPlatformPowerPath.clear();
        g_lhwmGpuPowerPath.clear();
        g_lhwmDiscreteGpuPowerPath.clear();
        g_lhwmAcInputPowerPath.clear();
        g_lhwmAutoAcInputPowerPath.clear();
        g_lhwmBatteryChargePowerPath.clear();
        g_lhwmBatteryDischargePowerPath.clear();
        g_lhwmTotalSystemPowerPath.clear();
        g_lhwmAutoTotalSystemPowerPath.clear();
        g_totalSystemPowerSourceName.clear();
        g_lhwmCpuFanPath.clear();
        g_lhwmGpuFanPath.clear();
        g_lhwmGpuMemTempPath.clear();
        g_lhwmDiskTempPaths.clear();
        g_lhwmMemoryTempPaths.clear();
        g_lhwmDiskActivityPaths.clear();
        g_lhwmNetworkLoadPaths.clear();
        g_powerSensorCandidates.clear();
        g_discreteGpuPower = 0.0f;
        g_lhwmCpuFanIsPercent = false;
        g_lhwmGpuFanIsPercent = false;
        g_cpuClockOpts.clear();
        for (int gi = 0; gi < MAX_GPUS; gi++) {
            g_gpuList[gi].fanIsPercent = false;
            g_gpuList[gi].coreClockOpts.clear();
        }
        
        // The map structure from lhwm-cpp-wrapper is:
        // Key (map key) = Hardware name (e.g., "AMD Ryzen 9 5900HS...")
        // Value = vector<tuple<sensorName, sensorType, sensorPath>>
        //   tuple[0] = Sensor name (e.g., "CPU Core #1", "GPU Core")
        //   tuple[1] = Sensor type (e.g., "Temperature", "Load")
        //   tuple[2] = Sensor path (e.g., "/amdcpu/0/temperature/0")
        
        std::string cpuTempFallbackPath;
        int         cpuTempFallbackPri = -1;
        std::string cpuPowerFallbackPath;
        int         cpuPowerFallbackPri = -1;
        int         acInputPowerPri = -1;
        int         batteryChargePowerPri = -1;
        int         batteryDischargePowerPri = -1;
        int         totalSystemPowerPri = -1;
        std::string cpuFanFallbackPath;
        int         cpuFanFallbackPri = -1;
        bool        cpuFanFallbackIsPercent = false;
        g_gpuCount = 0;  // Reset GPU count
        
        for (const auto& [hardwareName, sensorList] : sensors) {
            // Check if this is CPU or GPU hardware by hardware name
            std::string hardwareLower = LowerCopy(hardwareName);
            bool isCpuHardware = (hardwareLower.find("ryzen") != std::string::npos ||
                                  hardwareLower.find("intel") != std::string::npos ||
                                  hardwareLower.find("amd") != std::string::npos ||
                                  hardwareLower.find("cpu") != std::string::npos ||
                                  hardwareLower.find("processor") != std::string::npos ||
                                  hardwareLower.find("core") != std::string::npos);
            
            bool isGpuHardware = IsLhwmGpuHardwareNode(hardwareName);
            
            // If this is a GPU hardware node (discrete or integrated), find or create list entry
            int gpuIndex = -1;
            if (isGpuHardware && g_gpuCount < MAX_GPUS) {
                // Clean the hardware name - LHWM may return "Name : /path", we only want the name
                std::string cleanName = hardwareName;
                size_t colonPos = cleanName.find(" : ");
                if (colonPos != std::string::npos) {
                    cleanName = cleanName.substr(0, colonPos);
                }
                
                gpuIndex = FindGpuByName(cleanName.c_str());
                if (gpuIndex < 0) {
                    // New GPU - add to list
                    gpuIndex = g_gpuCount;
                    snprintf(g_gpuList[gpuIndex].name, sizeof(g_gpuList[gpuIndex].name), "%s", cleanName.c_str());
                    g_gpuList[gpuIndex].tempPath.clear();
                    g_gpuList[gpuIndex].loadPath.clear();
                    g_gpuList[gpuIndex].loadPathPri = -1;
                    g_gpuList[gpuIndex].vramUsedPath.clear();
                    g_gpuList[gpuIndex].vramTotalPath.clear();
                    g_gpuList[gpuIndex].vramTotalPri = -1;
                    g_gpuList[gpuIndex].powerPath.clear();
                    g_gpuList[gpuIndex].fanPath.clear();
                    g_gpuList[gpuIndex].fanPathPri = -1;
                    g_gpuList[gpuIndex].fanIsPercent = false;
                    g_gpuList[gpuIndex].memTempPath.clear();
                    g_gpuList[gpuIndex].coreClockOpts.clear();
                    g_gpuCount++;
                }
            }
            
            // Iterate through all sensors for this hardware
            for (const auto& sensorInfo : sensorList) {
                const auto& [sensorName, sensorType, sensorPath] = sensorInfo;
                
                // Also detect by path pattern
                bool isCpuPath = (sensorPath.find("/amdcpu/") != std::string::npos ||
                                  sensorPath.find("/intelcpu/") != std::string::npos);
                bool isGpuPath = (sensorPath.find("/gpu-nvidia/") != std::string::npos ||
                                  sensorPath.find("/gpu-amd/") != std::string::npos ||
                                  sensorPath.find("/gpu-intel/") != std::string::npos ||
                                  sensorPath.find("/gpu-intel-integrated/") != std::string::npos);
                if (sensorType == "Power") {
                    bool duplicate = false;
                    for (const auto& candidate : g_powerSensorCandidates) {
                        if (candidate.path == sensorPath) {
                            duplicate = true;
                            break;
                        }
                    }
                    if (!duplicate)
                        g_powerSensorCandidates.push_back({ hardwareName, sensorName, sensorPath });

                    if (isCpuPath && sensorName == "CPU Memory")
                        g_lhwmCpuMemoryPowerPath = sensorPath;
                    if (isCpuPath && sensorName == "CPU Platform")
                        g_lhwmCpuPlatformPowerPath = sensorPath;

                    int acPri = LhwmAcInputPowerPriority(sensorName, hardwareName);
                    if (acPri > acInputPowerPri) {
                        g_lhwmAcInputPowerPath = sensorPath;
                        acInputPowerPri = acPri;
                    }
                    int chPri = LhwmBatteryPowerPriority(sensorName, hardwareName, true);
                    if (chPri > batteryChargePowerPri) {
                        g_lhwmBatteryChargePowerPath = sensorPath;
                        batteryChargePowerPri = chPri;
                    }
                    int disPri = LhwmBatteryPowerPriority(sensorName, hardwareName, false);
                    if (disPri > batteryDischargePowerPri) {
                        g_lhwmBatteryDischargePowerPath = sensorPath;
                        batteryDischargePowerPri = disPri;
                    }
                    int totalPri = LhwmTotalSystemPowerPriority(sensorName, hardwareName);
                    if (totalPri > totalSystemPowerPri) {
                        g_lhwmTotalSystemPowerPath = sensorPath;
                        totalSystemPowerPri = totalPri;
                    }
                }
                if (sensorType == "Temperature") {
                    if (sensorPath.find("/nvme/") != std::string::npos && sensorName == "Temperature") {
                        if (std::find(g_lhwmDiskTempPaths.begin(), g_lhwmDiskTempPaths.end(), sensorPath) == g_lhwmDiskTempPaths.end())
                            g_lhwmDiskTempPaths.push_back(sensorPath);
                    }
                    if (sensorPath.find("/memory/dimm/") != std::string::npos &&
                        sensorName.find("DIMM") != std::string::npos) {
                        if (std::find(g_lhwmMemoryTempPaths.begin(), g_lhwmMemoryTempPaths.end(), sensorPath) == g_lhwmMemoryTempPaths.end())
                            g_lhwmMemoryTempPaths.push_back(sensorPath);
                    }
                }
                if (sensorType == "Load" &&
                    sensorPath.find("/nvme/") != std::string::npos &&
                    sensorName == "Total Activity") {
                    if (std::find(g_lhwmDiskActivityPaths.begin(), g_lhwmDiskActivityPaths.end(), sensorPath) ==
                        g_lhwmDiskActivityPaths.end())
                        g_lhwmDiskActivityPaths.push_back(sensorPath);
                }
                if (sensorType == "Load" &&
                    sensorPath.find("/nic/") != std::string::npos &&
                    sensorName == "Network Utilization") {
                    const bool virtualAdapter =
                        hardwareLower.find("tunnel") != std::string::npos ||
                        hardwareLower.find("virtual") != std::string::npos ||
                        hardwareLower.find("vpn") != std::string::npos ||
                        hardwareLower.find("wintun") != std::string::npos ||
                        hardwareLower.find("meta") != std::string::npos;
                    if (!virtualAdapter &&
                        std::find(g_lhwmNetworkLoadPaths.begin(), g_lhwmNetworkLoadPaths.end(), sensorPath) ==
                            g_lhwmNetworkLoadPaths.end())
                        g_lhwmNetworkLoadPaths.push_back(sensorPath);
                }
                if (gpuIndex < 0 && isGpuPath && g_gpuCount < MAX_GPUS) {
                    std::string cleanName = hardwareName;
                    size_t colonPos = cleanName.find(" : ");
                    if (colonPos != std::string::npos)
                        cleanName = cleanName.substr(0, colonPos);
                    if (cleanName.empty()) {
                        if (sensorPath.find("/gpu-nvidia/") != std::string::npos)
                            cleanName = "NVIDIA GPU";
                        else if (sensorPath.find("/gpu-amd/") != std::string::npos)
                            cleanName = "AMD GPU";
                        else
                            cleanName = "Intel GPU";
                    }

                    gpuIndex = FindGpuByName(cleanName.c_str());
                    if (gpuIndex < 0) {
                        gpuIndex = g_gpuCount;
                        snprintf(g_gpuList[gpuIndex].name, sizeof(g_gpuList[gpuIndex].name), "%s", cleanName.c_str());
                        g_gpuList[gpuIndex].tempPath.clear();
                        g_gpuList[gpuIndex].loadPath.clear();
                        g_gpuList[gpuIndex].loadPathPri = -1;
                        g_gpuList[gpuIndex].vramUsedPath.clear();
                        g_gpuList[gpuIndex].vramTotalPath.clear();
                        g_gpuList[gpuIndex].vramTotalPri = -1;
                        g_gpuList[gpuIndex].powerPath.clear();
                        g_gpuList[gpuIndex].fanPath.clear();
                        g_gpuList[gpuIndex].fanPathPri = -1;
                        g_gpuList[gpuIndex].fanIsPercent = false;
                        g_gpuList[gpuIndex].memTempPath.clear();
                        g_gpuList[gpuIndex].coreClockOpts.clear();
                        g_gpuCount++;
                    }
                }
                
                // CPU fan — search all non-GPU hardware for a fan sensor named "CPU"
                const bool isFanSensor = (sensorType == "Fan");
                const bool isFanControl = (sensorType == "Control" && IsFanLikeSensorName(sensorName));
                if ((isFanSensor || isFanControl) && !isGpuPath) {
                    int p = CpuFanSensorPriority(sensorName, hardwareName);
                    if (isFanControl)
                        p -= 5;
                    if (p > cpuFanFallbackPri) {
                        cpuFanFallbackPath = sensorPath;
                        cpuFanFallbackPri = p;
                        cpuFanFallbackIsPercent = isFanControl;
                    }
                }

                // CPU power sensors
                if (sensorType == "Power" && !isGpuPath) {
                    int p = CpuPowerSensorPriority(sensorName, hardwareName, isCpuHardware || isCpuPath);
                    if (p > cpuPowerFallbackPri) {
                        cpuPowerFallbackPath = sensorPath;
                        cpuPowerFallbackPri = p;
                    }

                }

                // CPU temperature sensors
                if (sensorType == "Temperature" && !isGpuPath) {
                    // Priority order for CPU temp (matching Task Manager):
                    // 1. AMD SoC ("Soc") — not "Socket" (false positive on substring "Soc")
                    // 2. "Package" - Intel package temp
                    // 3. Fallback: prefer Core (Tctl/Tdie), then other Tdie/Tctl, then CCD, else any
                    int p = CpuTempCandidatePriority(sensorName, hardwareName, isCpuHardware || isCpuPath);
                    if (p > cpuTempFallbackPri) {
                        cpuTempFallbackPath = sensorPath;
                        cpuTempFallbackPri = p;
                    }
                }
                
                // GPU sensors - store in the GPU's entry
                if (gpuIndex >= 0) {
                    if (sensorType == "Temperature") {
                        if (sensorName.find("Memory Junction") != std::string::npos ||
                            sensorName.find("Hot Spot") != std::string::npos ||
                            sensorName.find("Hotspot") != std::string::npos) {
                            if (g_gpuList[gpuIndex].memTempPath.empty() ||
                                sensorName.find("Memory Junction") != std::string::npos)
                                g_gpuList[gpuIndex].memTempPath = sensorPath;
                        }
                        // Prefer "GPU Core" exactly, avoid "Hot Spot" (matches Task Manager)
                        bool isHotSpot = (sensorName.find("Hot Spot") != std::string::npos ||
                                          sensorName.find("Hotspot") != std::string::npos);
                        bool isGpuCore = (sensorName == "GPU Core" || 
                                          sensorName.find("GPU Core") != std::string::npos);
                        
                        if (isGpuCore && !isHotSpot) {
                            g_gpuList[gpuIndex].tempPath = sensorPath;  // Best choice
                        } else if (g_gpuList[gpuIndex].tempPath.empty() && !isHotSpot) {
                            g_gpuList[gpuIndex].tempPath = sensorPath;  // Fallback (not hotspot)
                        }
                    }
                    else if (sensorType == "Load") {
                        // Priority: 2=exact "GPU Core", 1=contains "GPU Core", 0=any other (first fallback)
                        // This prevents "GPU Memory Controller", "GPU Bus", "GPU Video Engine", etc.
                        // from overwriting the correct 3D-engine load sensor.
                        int pri = (sensorName == "GPU Core") ? 2
                                : (sensorName.find("GPU Core") != std::string::npos) ? 1
                                : 0;
                        if (pri > g_gpuList[gpuIndex].loadPathPri) {
                            g_gpuList[gpuIndex].loadPath    = sensorPath;
                            g_gpuList[gpuIndex].loadPathPri = pri;
                        }
                    }
                    else if (sensorType == "SmallData" || sensorType == "Data") {
                        if (sensorName.find("Memory Used") != std::string::npos ||
                            sensorName.find("GPU Memory Used") != std::string::npos) {
                            g_gpuList[gpuIndex].vramUsedPath = sensorPath;
                        }
                        else {
                            int totPri = VramTotalSensorPriority(sensorName);
                            if (totPri >= 0 && totPri > g_gpuList[gpuIndex].vramTotalPri) {
                                g_gpuList[gpuIndex].vramTotalPath = sensorPath;
                                g_gpuList[gpuIndex].vramTotalPri = totPri;
                            }
                        }
                    }
                    else if (sensorType == "Clock") {
                        // VRAM/memory clocks are inconsistent in LHWM; only list GPU core clocks.
                        if (IsGpuMemoryClockSensor(sensorName) || GpuCoreClockSensorPriority(sensorName) < 0)
                            continue;
                        bool dup = false;
                        for (const auto& e : g_gpuList[gpuIndex].coreClockOpts)
                            if (e.second == sensorPath) { dup = true; break; }
                        if (!dup)
                            g_gpuList[gpuIndex].coreClockOpts.push_back({ sensorName, sensorPath });
                    }
                    else if (sensorType == "Power") {
                        // Prefer Package power; fall back to first available power sensor
                        if (sensorName.find("Package") != std::string::npos ||
                            g_gpuList[gpuIndex].powerPath.empty()) {
                            g_gpuList[gpuIndex].powerPath = sensorPath;
                        }
                    }
                    else if (sensorType == "Fan" || (sensorType == "Control" && IsFanLikeSensorName(sensorName))) {
                        int pri = GpuFanSensorPriority(sensorName);
                        const bool fanIsPercent = (sensorType == "Control");
                        if (fanIsPercent)
                            pri -= 5;
                        if (pri > g_gpuList[gpuIndex].fanPathPri) {
                            g_gpuList[gpuIndex].fanPath = sensorPath;
                            g_gpuList[gpuIndex].fanPathPri = pri;
                            g_gpuList[gpuIndex].fanIsPercent = fanIsPercent;
                        }
                    }
                }

                if (sensorType == "Clock") {
                    if ((isCpuHardware || isCpuPath) && !isGpuPath) {
                        if (CpuClockSensorPriority(sensorName) < 0)
                            continue;
                        bool dup = false;
                        for (const auto& e : g_cpuClockOpts)
                            if (e.second == sensorPath) { dup = true; break; }
                        if (!dup)
                            g_cpuClockOpts.push_back({ sensorName, sensorPath });
                    }
                }
            }
        }
        
        // Use fallback CPU temp if needed
        if (g_lhwmCpuTempPath.empty() && !cpuTempFallbackPath.empty()) {
            g_lhwmCpuTempPath = cpuTempFallbackPath;
        }
        if (g_lhwmCpuPowerPath.empty() && !cpuPowerFallbackPath.empty()) {
            g_lhwmCpuPowerPath = cpuPowerFallbackPath;
        }
        if (g_lhwmCpuFanPath.empty() && !cpuFanFallbackPath.empty()) {
            g_lhwmCpuFanPath = cpuFanFallbackPath;
            g_lhwmCpuFanIsPercent = cpuFanFallbackIsPercent;
        }
        
        // Clamp selected GPU to valid range
        if (g_Config.selectedGpu < 0 || g_Config.selectedGpu >= g_gpuCount)
            g_Config.selectedGpu = 0;
        if (g_gpuCount > 0) {
            const int previousGpu = g_Config.selectedGpu;
            g_Config.selectedGpu = ChooseBestGpuIndex();
            if (previousGpu != g_Config.selectedGpu) {
                LogLine("GPU auto-select: %d (%s) -> %d (%s)",
                        previousGpu,
                        (previousGpu >= 0 && previousGpu < g_gpuCount) ? g_gpuList[previousGpu].name : "N/A",
                        g_Config.selectedGpu,
                        (g_Config.selectedGpu >= 0 && g_Config.selectedGpu < g_gpuCount) ? g_gpuList[g_Config.selectedGpu].name : "N/A");
            }
        }
        
        // Set active GPU paths and name
        if (g_gpuCount > 0) {
            int idx = g_Config.selectedGpu;
            g_lhwmGpuTempPath = g_gpuList[idx].tempPath;
            g_lhwmGpuLoadPath = g_gpuList[idx].loadPath;
            g_lhwmGpuVramUsedPath = g_gpuList[idx].vramUsedPath;
            g_lhwmGpuVramTotalPath = g_gpuList[idx].vramTotalPath;
            g_lhwmGpuPowerPath = g_gpuList[idx].powerPath;
            g_lhwmGpuFanPath   = g_gpuList[idx].fanPath;
            g_lhwmGpuMemTempPath = g_gpuList[idx].memTempPath;
            g_lhwmGpuFanIsPercent = g_gpuList[idx].fanIsPercent;
            snprintf(g_gpuName, sizeof(g_gpuName), "%s", g_gpuList[idx].name);
        }
        for (int i = 0; i < g_gpuCount; ++i) {
            const std::string nameLower = LowerCopy(g_gpuList[i].name);
            if (!g_gpuList[i].powerPath.empty() &&
                (nameLower.find("nvidia") != std::string::npos ||
                 nameLower.find("geforce") != std::string::npos ||
                 nameLower.find("radeon") != std::string::npos)) {
                g_lhwmDiscreteGpuPowerPath = g_gpuList[i].powerPath;
                break;
            }
        }

        SortClockOptions();
        ValidateFrequencyPaths();
        g_lhwmAutoAcInputPowerPath = g_lhwmAcInputPowerPath;
        g_lhwmAutoTotalSystemPowerPath = g_lhwmTotalSystemPowerPath;
        LogLine("Power sensor scan: candidates=%zu ac=%s total=%s",
                g_powerSensorCandidates.size(),
                g_lhwmAcInputPowerPath.empty() ? "N/A" : g_lhwmAcInputPowerPath.c_str(),
                g_lhwmTotalSystemPowerPath.empty() ? "N/A" : g_lhwmTotalSystemPowerPath.c_str());
        
        return !g_lhwmCpuTempPath.empty() || !g_lhwmCpuPowerPath.empty() ||
               !g_lhwmCpuFanPath.empty() || g_gpuCount > 0;
    }
    catch (...) {
        return false;
    }
}

static std::atomic<bool> g_lhwmInitFinished{false};

static void LhwmBackgroundInitThread()
{
    bool ok = false;
    try {
        ok = InitLHWM();
    } catch (...) {
        ok = false;
    }
    ok = ok && !g_lhwmNativeFaulted.load(std::memory_order_acquire);
    g_lhwmAvailable.store(ok, std::memory_order_release);
    if (ok)
        g_lhwmEverInitializedSuccessfully.store(true, std::memory_order_release);
    g_lhwmInitFinished.store(true, std::memory_order_release);
    std::string cpuTempPath;
    std::string cpuFanPath;
    int gpuCount = 0;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        cpuTempPath = g_lhwmCpuTempPath;
        cpuFanPath = g_lhwmCpuFanPath;
        gpuCount = g_gpuCount;
    }
    LogLine("LibreHardwareMonitor init: %s cpuTemp=%s cpuFan=%s gpuCount=%d nativeFault=0x%08lX",
            ok ? "ok" : "failed",
            cpuTempPath.empty() ? "N/A" : cpuTempPath.c_str(),
            cpuFanPath.empty() ? "N/A" : cpuFanPath.c_str(),
            gpuCount,
            (unsigned long)g_lhwmNativeFaultCode.load(std::memory_order_acquire));
}

static void StartLhwmInitializationThread()
{
    if (g_lhwmInitThread.joinable())
        g_lhwmInitThread.join();
    g_lhwmAvailable.store(false, std::memory_order_release);
    g_lhwmGeneration.fetch_add(1, std::memory_order_acq_rel);
    g_lhwmInitFinished.store(false, std::memory_order_release);
    try {
        g_lhwmInitThread = std::thread([]() {
            const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            LhwmBackgroundInitThread();
            if (SUCCEEDED(comResult))
                CoUninitialize();
        });
    } catch (...) {
        g_lhwmInitFinished.store(true, std::memory_order_release);
        LogLine("LibreHardwareMonitor init thread creation failed");
    }
}

[[maybe_unused]] static void PollLHWMStats()
{
    try {
        if (g_lhwmAvailable) {
            // CPU temperature (stored in g_lhwmCpuTemp, used directly elsewhere)
            if (!g_lhwmCpuTempPath.empty()) {
                g_lhwmCpuTemp = ReadLhwmSensorValue(g_lhwmCpuTempPath);
            }
            
            // GPU stats - write directly to unified variables
            if (!g_lhwmGpuTempPath.empty()) {
                g_gpuTemp = ReadLhwmSensorValue(g_lhwmGpuTempPath);
            }
            if (!g_lhwmGpuLoadPath.empty()) {
                g_gpuUsage = ReadLhwmSensorValue(g_lhwmGpuLoadPath);
            }
            if (!g_lhwmGpuVramUsedPath.empty()) {
                // Value is in MB, convert to GB
                g_vramUsed = ReadLhwmSensorValue(g_lhwmGpuVramUsedPath) / 1024.0f;
            }
            if (!g_lhwmGpuVramTotalPath.empty()) {
                g_vramTotal = ReadLhwmSensorValue(g_lhwmGpuVramTotalPath) / 1024.0f;
            }
            if (!g_lhwmCpuPowerPath.empty()) {
                g_cpuPower = ReadLhwmSensorValue(g_lhwmCpuPowerPath);
            }
            g_cpuMemoryPower = 0.0f;
            if (!g_lhwmCpuMemoryPowerPath.empty()) {
                const float value = ReadLhwmSensorValue(g_lhwmCpuMemoryPowerPath);
                if (ValidLaptopPowerValue(value))
                    g_cpuMemoryPower = value;
            }
            g_cpuPlatformPower = 0.0f;
            if (!g_lhwmCpuPlatformPowerPath.empty()) {
                const float value = ReadLhwmSensorValue(g_lhwmCpuPlatformPowerPath);
                if (ValidLaptopPowerValue(value))
                    g_cpuPlatformPower = value;
            }
            if (!g_lhwmGpuPowerPath.empty()) {
                g_gpuPower = ReadLhwmSensorValue(g_lhwmGpuPowerPath);
            }
            g_discreteGpuPower = 0.0f;
            if (!g_lhwmDiscreteGpuPowerPath.empty()) {
                const float value = ReadLhwmSensorValue(g_lhwmDiscreteGpuPowerPath);
                if (ValidLaptopPowerValue(value))
                    g_discreteGpuPower = value;
            }
            g_acInputPower = 0.0f;
            g_acInputPowerSourceName.clear();
            if (!g_lhwmAcInputPowerPath.empty()) {
                float v = ReadLhwmSensorValue(g_lhwmAcInputPowerPath);
                if (ValidLaptopPowerValue(v)) {
                    g_acInputPower = v;
                    g_acInputPowerSourceName = "LibreHardwareMonitor";
                }
            }
            g_batteryChargePower = 0.0f;
            if (!g_lhwmBatteryChargePowerPath.empty()) {
                float v = ReadLhwmSensorValue(g_lhwmBatteryChargePowerPath);
                g_batteryChargePower = ValidLaptopPowerValue(fabsf(v)) ? fabsf(v) : 0.0f;
            }
            g_batteryDischargePower = 0.0f;
            if (!g_lhwmBatteryDischargePowerPath.empty()) {
                float v = ReadLhwmSensorValue(g_lhwmBatteryDischargePowerPath);
                g_batteryDischargePower = ValidLaptopPowerValue(fabsf(v)) ? fabsf(v) : 0.0f;
            }
            SelectBestLiveSystemPowerSensor();
            if (!g_lhwmCpuFanPath.empty()) {
                g_cpuFanRpm = ReadLhwmSensorValue(g_lhwmCpuFanPath);
            }
            if (!g_lhwmGpuFanPath.empty()) {
                g_gpuFanRpm = ReadLhwmSensorValue(g_lhwmGpuFanPath);
            }
            if (!g_lhwmGpuMemTempPath.empty()) {
                g_gpuMemTemp = ReadLhwmSensorValue(g_lhwmGpuMemTempPath);
            }
            if (!g_lhwmDiskTempPaths.empty()) {
                float maxTemp = 0.0f;
                for (const auto& p : g_lhwmDiskTempPaths)
                    maxTemp = (std::max)(maxTemp, ReadLhwmSensorValue(p));
                g_diskTemp = maxTemp;
            }
            if (!g_lhwmMemoryTempPaths.empty()) {
                float maxTemp = 0.0f;
                for (const auto& p : g_lhwmMemoryTempPaths)
                    maxTemp = (std::max)(maxTemp, ReadLhwmSensorValue(p));
                g_memoryTemp = maxTemp;
            }
            g_diskActivityPercent = 0.0f;
            for (const auto& p : g_lhwmDiskActivityPaths) {
                const float value = ReadLhwmSensorValue(p);
                if (std::isfinite(value) && value > 0.0f)
                    g_diskActivityPercent += (std::min)(100.0f, value);
            }
            g_networkUtilizationPercent = 0.0f;
            for (const auto& p : g_lhwmNetworkLoadPaths) {
                const float value = ReadLhwmSensorValue(p);
                if (std::isfinite(value))
                    g_networkUtilizationPercent = (std::max)(
                        g_networkUtilizationPercent, (std::clamp)(value, 0.0f, 100.0f));
            }
        }

        float asusFan = 0.0f;
        if ((g_lhwmCpuFanPath.empty() || g_cpuFanRpm <= 0.0f) &&
            QueryAsusWmiFanRpm(false, &asusFan)) {
            g_cpuFanRpm = asusFan;
            g_lhwmCpuFanIsPercent = false;
        }
        if ((g_lhwmGpuFanPath.empty() || g_gpuFanRpm <= 0.0f) &&
            QueryAsusWmiFanRpm(true, &asusFan)) {
            g_gpuFanRpm = asusFan;
            g_lhwmGpuFanIsPercent = false;
        }
        if (QueryAsusSystemFanRpm(&asusFan)) {
            g_systemFanRpm = asusFan;
        }
    }
    catch (...) {
        // Silently ignore polling errors
    }
}

static void AsyncLhwmWorkerMain()
{
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(g_asyncLhwmWorkerMutex);
            g_asyncLhwmWorkerCv.wait(lock, []() {
                return g_asyncLhwmWorkerStop || g_asyncLhwmWorkerJobPending;
            });
            if (g_asyncLhwmWorkerStop)
                break;
            job = std::move(g_asyncLhwmWorkerJob);
            g_asyncLhwmWorkerJobPending = false;
        }
        try {
            if (job)
                job();
        } catch (...) {
        }
        g_asyncLhwmPollStartTick.store(0, std::memory_order_release);
        g_asyncLhwmPollInFlight.store(false, std::memory_order_release);
    }
    g_asyncLhwmPollStartTick.store(0, std::memory_order_release);
    g_asyncLhwmPollInFlight.store(false, std::memory_order_release);
}

static void ComparisonPowerWorkerMain()
{
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(g_comparisonPowerWorkerMutex);
            g_comparisonPowerWorkerCv.wait(lock, []() {
                return g_comparisonPowerWorkerStop ||
                       g_comparisonPowerWorkerJobPending;
            });
            if (g_comparisonPowerWorkerStop)
                break;
            job = std::move(g_comparisonPowerWorkerJob);
            g_comparisonPowerWorkerJobPending = false;
        }
        try {
            if (job)
                job();
        } catch (...) {
        }
        g_comparisonPowerPollStartTick.store(0, std::memory_order_release);
        g_comparisonPowerPollInFlight.store(false, std::memory_order_release);
    }
    g_comparisonPowerPollStartTick.store(0, std::memory_order_release);
    g_comparisonPowerPollInFlight.store(false, std::memory_order_release);
}

static bool QueueAsyncLhwmWorkerJob(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(g_asyncLhwmWorkerMutex);
    if (g_asyncLhwmWorkerStop)
        return false;
    if (!g_asyncLhwmPollThread.joinable()) {
        try {
            g_asyncLhwmPollThread = std::thread(AsyncLhwmWorkerMain);
        } catch (...) {
            return false;
        }
    }
    g_asyncLhwmWorkerJob = std::move(job);
    g_asyncLhwmWorkerJobPending = true;
    g_asyncLhwmWorkerCv.notify_one();
    return true;
}

static bool QueueComparisonPowerWorkerJob(std::function<void()> job)
{
    std::lock_guard<std::mutex> lock(g_comparisonPowerWorkerMutex);
    if (g_comparisonPowerWorkerStop)
        return false;
    if (!g_comparisonPowerPollThread.joinable()) {
        try {
            g_comparisonPowerPollThread = std::thread(ComparisonPowerWorkerMain);
        } catch (...) {
            return false;
        }
    }
    g_comparisonPowerWorkerJob = std::move(job);
    g_comparisonPowerWorkerJobPending = true;
    g_comparisonPowerWorkerCv.notify_one();
    return true;
}

static void StopLhwmPollWorkers()
{
    {
        std::lock_guard<std::mutex> lock(g_asyncLhwmWorkerMutex);
        g_asyncLhwmWorkerStop = true;
        g_asyncLhwmWorkerJobPending = false;
        g_asyncLhwmWorkerJob = {};
    }
    g_asyncLhwmWorkerCv.notify_all();
    {
        std::lock_guard<std::mutex> lock(g_comparisonPowerWorkerMutex);
        g_comparisonPowerWorkerStop = true;
        g_comparisonPowerWorkerJobPending = false;
        g_comparisonPowerWorkerJob = {};
    }
    g_comparisonPowerWorkerCv.notify_all();
    if (g_asyncLhwmPollThread.joinable())
        g_asyncLhwmPollThread.join();
    if (g_comparisonPowerPollThread.joinable())
        g_comparisonPowerPollThread.join();
}

static void ScheduleAsyncLHWMStatsPoll()
{
    if (!g_lhwmAvailable || !LhwmReadsAllowed() ||
        g_comparisonPowerPollInFlight.load(std::memory_order_acquire) ||
        g_asyncLhwmPollInFlight.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    g_asyncLhwmPollStartTick.store(GetTickCount64(), std::memory_order_release);
    const auto generation = g_lhwmGeneration.load(std::memory_order_acquire);

    std::string cpuTempPath;
    std::string gpuTempPath;
    std::string gpuLoadPath;
    std::string gpuVramUsedPath;
    std::string gpuVramTotalPath;
    std::string cpuPowerPath;
    std::string cpuMemoryPowerPath;
    std::string cpuPlatformPowerPath;
    std::string gpuPowerPath;
    std::string discreteGpuPowerPath;
    std::string acInputPowerPath;
    std::string batteryChargePowerPath;
    std::string batteryDischargePowerPath;
    std::string totalSystemPowerPath;
    std::string totalSystemPowerSourceName;
    std::string cpuFanPath;
    std::string gpuFanPath;
    std::string gpuMemTempPath;
    std::vector<std::string> diskTempPaths;
    std::vector<std::string> memoryTempPaths;
    std::vector<std::string> diskActivityPaths;
    std::vector<std::string> networkLoadPaths;
    const bool showCpuClock = g_Config.showCpuFreq;
    const bool showGpuClock = g_Config.showGpuCoreFreq;
    const std::string cpuClockPath = showCpuClock ? g_Config.cpuFreqPath : "";
    const std::string gpuClockPath = showGpuClock ? g_Config.gpuCoreFreqPath : "";
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        cpuTempPath = g_lhwmCpuTempPath;
        gpuTempPath = g_lhwmGpuTempPath;
        gpuLoadPath = g_lhwmGpuLoadPath;
        gpuVramUsedPath = g_lhwmGpuVramUsedPath;
        gpuVramTotalPath = g_lhwmGpuVramTotalPath;
        cpuPowerPath = g_lhwmCpuPowerPath;
        cpuMemoryPowerPath = g_lhwmCpuMemoryPowerPath;
        cpuPlatformPowerPath = g_lhwmCpuPlatformPowerPath;
        gpuPowerPath = g_lhwmGpuPowerPath;
        discreteGpuPowerPath = g_lhwmDiscreteGpuPowerPath;
        acInputPowerPath = g_lhwmAcInputPowerPath;
        batteryChargePowerPath = g_lhwmBatteryChargePowerPath;
        batteryDischargePowerPath = g_lhwmBatteryDischargePowerPath;
        totalSystemPowerPath = g_lhwmTotalSystemPowerPath;
        totalSystemPowerSourceName = g_totalSystemPowerSourceName;
        cpuFanPath = g_lhwmCpuFanPath;
        gpuFanPath = g_lhwmGpuFanPath;
        gpuMemTempPath = g_lhwmGpuMemTempPath;
        diskTempPaths = g_lhwmDiskTempPaths;
        memoryTempPaths = g_lhwmMemoryTempPaths;
        diskActivityPaths = g_lhwmDiskActivityPaths;
        networkLoadPaths = g_lhwmNetworkLoadPaths;
    }

    const bool queued = QueueAsyncLhwmWorkerJob([
        generation,
        cpuTempPath,
        gpuTempPath,
        gpuLoadPath,
        gpuVramUsedPath,
        gpuVramTotalPath,
        cpuPowerPath,
        cpuMemoryPowerPath,
        cpuPlatformPowerPath,
        gpuPowerPath,
        discreteGpuPowerPath,
        acInputPowerPath,
        batteryChargePowerPath,
        batteryDischargePowerPath,
        totalSystemPowerPath,
        totalSystemPowerSourceName,
        cpuFanPath,
        gpuFanPath,
        gpuMemTempPath,
        diskTempPaths,
        memoryTempPaths,
        diskActivityPaths,
        networkLoadPaths,
        showCpuClock,
        showGpuClock,
        cpuClockPath,
        gpuClockPath
    ]() {
        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LhwmStatsSnapshot snap;
        snap.generation = generation;
        snap.cpuTemperatureExpected = !cpuTempPath.empty();
        snap.gpuTemperatureExpected = !gpuTempPath.empty();
        auto readSensor = [](const std::string& path) {
            if (path.empty())
                return 0.0f;
            const float value = ReadLhwmSensorValue(path);
            return std::isfinite(value) ? value : 0.0f;
        };
        auto readPower = [](const std::string& path) {
            if (path.empty())
                return 0.0f;
            const float value = ReadLhwmSensorValue(path);
            return ValidLaptopPowerValue(value) ? value : 0.0f;
        };
        auto readPositive = [&readSensor](const std::string& path) {
            const float value = readSensor(path);
            return value > 0.0f ? value : 0.0f;
        };

        try {
            snap.lhwmCpuTemp = readPositive(cpuTempPath);
            snap.gpuTemp = readPositive(gpuTempPath);
            snap.gpuUsage = readSensor(gpuLoadPath);
            snap.vramUsed = readPositive(gpuVramUsedPath) / 1024.0f;
            snap.vramTotal = readPositive(gpuVramTotalPath) / 1024.0f;
            snap.cpuPower = readPower(cpuPowerPath);
            snap.cpuMemoryPower = readPower(cpuMemoryPowerPath);
            snap.cpuPlatformPower = readPower(cpuPlatformPowerPath);
            snap.gpuPower = readPower(gpuPowerPath);
            snap.discreteGpuPower =
                discreteGpuPowerPath == gpuPowerPath
                    ? snap.gpuPower
                    : readPower(discreteGpuPowerPath);
            snap.acInputPower = readPower(acInputPowerPath);
            if (snap.acInputPower > 0.0f)
                snap.acInputPowerSourceName = "LibreHardwareMonitor";
            snap.batteryChargePower = fabsf(readSensor(batteryChargePowerPath));
            if (!ValidLaptopPowerValue(snap.batteryChargePower))
                snap.batteryChargePower = 0.0f;
            snap.batteryDischargePower = fabsf(readSensor(batteryDischargePowerPath));
            if (!ValidLaptopPowerValue(snap.batteryDischargePower))
                snap.batteryDischargePower = 0.0f;
            snap.totalSystemPower = readPower(totalSystemPowerPath);
            if (snap.totalSystemPower > 0.0f) {
                snap.totalSystemPowerSourceName =
                    totalSystemPowerSourceName.empty()
                        ? "LibreHardwareMonitor"
                        : totalSystemPowerSourceName;
            }
            snap.cpuFanRpm = readPositive(cpuFanPath);
            snap.gpuFanRpm = readPositive(gpuFanPath);
            snap.gpuMemTemp = readPositive(gpuMemTempPath);

            for (const auto& p : diskTempPaths)
                snap.diskTemp = (std::max)(snap.diskTemp, readPositive(p));
            for (const auto& p : memoryTempPaths)
                snap.memoryTemp = (std::max)(snap.memoryTemp, readPositive(p));
            for (const auto& p : diskActivityPaths) {
                const float value = readSensor(p);
                if (value > 0.0f)
                    snap.diskActivityPercent += (std::min)(100.0f, value);
            }
            for (const auto& p : networkLoadPaths) {
                const float value = readSensor(p);
                snap.networkUtilizationPercent =
                    (std::max)(snap.networkUtilizationPercent,
                               (std::clamp)(value, 0.0f, 100.0f));
            }
            if (showCpuClock) {
                snap.cpuClockMHz = cpuClockPath.empty()
                    ? QueryCpuClockMHzFallback()
                    : readPositive(cpuClockPath);
            }
            if (showGpuClock)
                snap.gpuCoreClockMHz = readPositive(gpuClockPath);

            float asusFan = 0.0f;
            if ((cpuFanPath.empty() || snap.cpuFanRpm <= 0.0f) &&
                QueryAsusWmiFanRpm(false, &asusFan)) {
                snap.cpuFanRpm = asusFan;
            }
            if ((gpuFanPath.empty() || snap.gpuFanRpm <= 0.0f) &&
                QueryAsusWmiFanRpm(true, &asusFan)) {
                snap.gpuFanRpm = asusFan;
            }
            if (QueryAsusSystemFanRpm(&asusFan)) {
                snap.systemFanRpm = asusFan;
            }

            {
                std::lock_guard<std::mutex> callLock(g_lhwmCallMutex);
                if (IsCurrentLhwmSample(generation)) {
                    snap.valid = true;
                    std::lock_guard<std::mutex> lock(g_asyncLhwmStatsMutex);
                    g_asyncLhwmStatsSnapshot = std::move(snap);
                    g_asyncLhwmStatsSampleTick.store(GetTickCount64(), std::memory_order_release);
                    g_asyncLhwmStatsSequence.fetch_add(1, std::memory_order_release);
                }
            }
        } catch (...) {
            // Keep the previous complete snapshot if the async poll fails.
        }

        if (SUCCEEDED(comResult))
            CoUninitialize();
    });
    if (!queued) {
        g_asyncLhwmPollStartTick.store(0, std::memory_order_release);
        g_asyncLhwmPollInFlight.store(false, std::memory_order_release);
        LogLine("LibreHardwareMonitor poll worker unavailable");
    }
}

static void ApplyAsyncLHWMStatsSnapshot()
{
    static unsigned long long appliedSequence = 0;
    const unsigned long long sequence =
        g_asyncLhwmStatsSequence.load(std::memory_order_acquire);
    if (sequence == 0 || sequence == appliedSequence)
        return;

    // Never wait for a vendor call on the render thread. This also serializes
    // applying/acknowledging a snapshot against quarantine and publication.
    std::unique_lock<std::mutex> callLock(g_lhwmCallMutex, std::try_to_lock);
    if (!callLock.owns_lock())
        return;

    LhwmStatsSnapshot snap;
    {
        std::lock_guard<std::mutex> lock(g_asyncLhwmStatsMutex);
        snap = g_asyncLhwmStatsSnapshot;
    }
    appliedSequence = g_asyncLhwmStatsSequence.load(std::memory_order_acquire);
    if (!snap.valid || !IsCurrentLhwmSample(snap.generation))
        return;

    const bool cpuTemperatureExpected = snap.cpuTemperatureExpected;
    const bool gpuTemperatureExpected = snap.gpuTemperatureExpected;
    const bool cpuTemperatureInvalid =
        cpuTemperatureExpected && snap.lhwmCpuTemp <= 0.0f;
    const bool gpuAppearsActive =
        snap.gpuUsage >= 1.0f || snap.gpuPower >= 2.0f ||
        snap.gpuCoreClockMHz >= 100.0f;
    const bool gpuTemperatureInvalid =
        gpuTemperatureExpected && gpuAppearsActive && snap.gpuTemp <= 0.0f;
    const bool coreSensorsInvalid =
        cpuTemperatureInvalid || gpuTemperatureInvalid;
    const bool hasCoreReading = snap.lhwmCpuTemp > 0.0f || snap.gpuTemp > 0.0f;
    if (!coreSensorsInvalid && hasCoreReading)
        g_lhwmHasHealthySnapshot = true;
    if (coreSensorsInvalid) {
        ULONGLONG expected = 0;
        g_lhwmInvalidCoreSensorsSinceTick.compare_exchange_strong(
            expected, GetTickCount64(), std::memory_order_acq_rel);
    } else {
        g_lhwmInvalidCoreSensorsSinceTick.store(0, std::memory_order_release);
    }

    g_lhwmCpuTemp = snap.lhwmCpuTemp;
    if (snap.lhwmCpuTemp > 0.0f) {
        g_cpuTemp = snap.lhwmCpuTemp;
        g_cpuTempAvailable = true;
    } else if (cpuTemperatureExpected) {
        g_cpuTemp = 0.0f;
        g_cpuTempAvailable = false;
    }
    g_gpuTemp = snap.gpuTemp;
    g_gpuUsage = snap.gpuUsage;
    g_vramUsed = snap.vramUsed;
    g_vramTotal = snap.vramTotal;
    g_appliedFullTick = g_asyncLhwmStatsSampleTick.load(std::memory_order_acquire);
    g_appliedFullGeneration = snap.generation;
    g_appliedPowerTick = g_appliedFullTick;
    g_appliedPowerGeneration = snap.generation;
    g_appliedComparison = false;
    ++g_appliedPowerSequence;
    g_cpuUsesRapl = !ValidLaptopPowerValue(snap.cpuPower) && g_raplTick != 0 &&
        GetTickCount64() - g_raplTick <= 5000 && ValidLaptopPowerValue(g_windowsRaplPackagePower);
    g_cpuPower = g_cpuUsesRapl ? g_windowsRaplPackagePower : snap.cpuPower;
    g_cpuMemoryPower = snap.cpuMemoryPower;
    g_cpuPlatformPower = snap.cpuPlatformPower;
    g_gpuPower = snap.gpuPower;
    g_discreteGpuPower = snap.discreteGpuPower;
    if (g_acInputPowerSourceName.empty() ||
        g_acInputPowerSourceName == "LibreHardwareMonitor") {
        g_acInputPower = snap.acInputPower;
        g_acInputPowerSourceName = snap.acInputPowerSourceName;
    }
    g_batteryChargePower = snap.batteryChargePower;
    g_batteryDischargePower = snap.batteryDischargePower;
    const bool externalSystemPower =
        g_totalSystemPowerSourceName.rfind("AIDA64", 0) == 0 ||
        g_totalSystemPowerSourceName == "Windows Power Meter";
    if (!externalSystemPower) {
        g_totalSystemPower = snap.totalSystemPower;
        g_totalSystemPowerSourceName = snap.totalSystemPowerSourceName;
    }
    if (snap.cpuFanRpm > 0.0f)
        g_cpuFanRpm = snap.cpuFanRpm;
    if (snap.gpuFanRpm > 0.0f)
        g_gpuFanRpm = snap.gpuFanRpm;
    if (snap.systemFanRpm > 0.0f)
        g_systemFanRpm = snap.systemFanRpm;
    g_gpuMemTemp = snap.gpuMemTemp;
    g_diskTemp = snap.diskTemp;
    g_memoryTemp = snap.memoryTemp;
    g_diskActivityPercent = snap.diskActivityPercent;
    g_networkUtilizationPercent = snap.networkUtilizationPercent;
    g_cpuClockMHz = snap.cpuClockMHz;
    g_gpuCoreClockMHz = snap.gpuCoreClockMHz;
    SparkPush(g_cpuSpark, g_cpuSparkN, FREQ_SPARK_LEN,
              g_cpuClockMHz > 0.0f ? g_cpuClockMHz : 0.0f);
    SparkPush(g_gpuSpark, g_gpuSparkN, FREQ_SPARK_LEN,
              g_gpuCoreClockMHz > 0.0f ? g_gpuCoreClockMHz : 0.0f);
    if (!coreSensorsInvalid && hasCoreReading &&
        g_PowerRecoveryStatus.load(std::memory_order_acquire) ==
            PowerRecoveryStatus::Recovering &&
        g_lhwmResumeReadyTick.load(std::memory_order_acquire) == 0) {
        SetPowerRecoveryStatus(PowerRecoveryStatus::Recovered,
                               "fresh hardware snapshot applied");
    }
}

static void ScheduleComparisonPowerPoll()
{
    if (!g_lhwmAvailable || !LhwmReadsAllowed() ||
        g_asyncLhwmPollInFlight.load(std::memory_order_acquire) ||
        g_comparisonPowerPollInFlight.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    g_comparisonPowerPollStartTick.store(GetTickCount64(),
                                         std::memory_order_release);
    const auto generation = g_lhwmGeneration.load(std::memory_order_acquire);

    std::string cpuPowerPath;
    std::string cpuMemoryPowerPath;
    std::string cpuPlatformPowerPath;
    std::string gpuPowerPath;
    std::string discreteGpuPowerPath;
    std::string cpuFanPath;
    std::string gpuFanPath;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        cpuPowerPath = g_lhwmCpuPowerPath;
        cpuMemoryPowerPath = g_lhwmCpuMemoryPowerPath;
        cpuPlatformPowerPath = g_lhwmCpuPlatformPowerPath;
        gpuPowerPath = g_lhwmGpuPowerPath;
        discreteGpuPowerPath = g_lhwmDiscreteGpuPowerPath;
        cpuFanPath = g_lhwmCpuFanPath;
        gpuFanPath = g_lhwmGpuFanPath;
    }

    const bool queued = QueueComparisonPowerWorkerJob([
        generation,
        cpuPowerPath,
        cpuMemoryPowerPath,
        cpuPlatformPowerPath,
        gpuPowerPath,
        discreteGpuPowerPath,
        cpuFanPath,
        gpuFanPath
    ]() {
        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto readPower = [](const std::string& path) {
            if (path.empty())
                return 0.0f;
            const float value = ReadLhwmSensorValue(path);
            return ValidLaptopPowerValue(value) ? value : 0.0f;
        };
        auto readPositive = [](const std::string& path) {
            if (path.empty())
                return 0.0f;
            const float value = ReadLhwmSensorValue(path);
            return std::isfinite(value) && value > 0.0f ? value : 0.0f;
        };

        try {
            const float cpuPower = readPower(cpuPowerPath);
            const float cpuMemoryPower = readPower(cpuMemoryPowerPath);
            const float cpuPlatformPower = readPower(cpuPlatformPowerPath);
            const float gpuPower = readPower(gpuPowerPath);
            const float discretePower = discreteGpuPowerPath == gpuPowerPath
                ? gpuPower : readPower(discreteGpuPowerPath);
            const float cpuFan = readPositive(cpuFanPath);
            const float gpuFan = readPositive(gpuFanPath);
            std::lock_guard<std::mutex> callLock(g_lhwmCallMutex);
            if (IsCurrentLhwmSample(generation)) {
                g_comparisonCpuPower.store(
                    cpuPower, std::memory_order_relaxed);
                g_comparisonCpuMemoryPower.store(
                    cpuMemoryPower, std::memory_order_relaxed);
                g_comparisonCpuPlatformPower.store(
                    cpuPlatformPower, std::memory_order_relaxed);
                g_comparisonGpuPower.store(
                    gpuPower, std::memory_order_relaxed);
                g_comparisonDiscreteGpuPower.store(
                    discretePower, std::memory_order_relaxed);
                g_comparisonCpuFanRpm.store(
                    cpuFan, std::memory_order_relaxed);
                g_comparisonGpuFanRpm.store(
                    gpuFan, std::memory_order_relaxed);
                g_comparisonPowerSampleGeneration = generation;
                g_comparisonPowerSampleTick.store(
                    GetTickCount64(), std::memory_order_release);
                g_comparisonPowerSampleSequence.fetch_add(
                    1, std::memory_order_release);
            }
        } catch (...) {
            // Keep the previous complete snapshot if the fast poll fails.
        }
        if (SUCCEEDED(comResult))
            CoUninitialize();
    });
    if (!queued) {
        g_comparisonPowerPollStartTick.store(0, std::memory_order_release);
        g_comparisonPowerPollInFlight.store(false, std::memory_order_release);
        LogLine("Comparison power poll worker unavailable");
    }
}

static void ApplyComparisonPowerPollSnapshot()
{
    static unsigned long long appliedSequence = 0;
    const unsigned long long sequence =
        g_comparisonPowerSampleSequence.load(std::memory_order_acquire);
    if (sequence == 0 || sequence == appliedSequence)
        return;

    std::unique_lock<std::mutex> callLock(g_lhwmCallMutex, std::try_to_lock);
    if (!callLock.owns_lock())
        return;
    appliedSequence = g_comparisonPowerSampleSequence.load(std::memory_order_acquire);
    if (!IsCurrentLhwmSample(g_comparisonPowerSampleGeneration))
        return;
    const ULONGLONG tick = g_comparisonPowerSampleTick.load(std::memory_order_acquire);
    if (tick && tick < g_appliedFullTick)
        return;
    g_appliedPowerTick = tick;
    g_appliedPowerGeneration = g_comparisonPowerSampleGeneration;
    g_appliedComparison = true;
    ++g_appliedPowerSequence;
    g_cpuUsesRapl = false;
    g_cpuPower = g_comparisonCpuPower.load(std::memory_order_relaxed);
    g_cpuMemoryPower =
        g_comparisonCpuMemoryPower.load(std::memory_order_relaxed);
    g_cpuPlatformPower =
        g_comparisonCpuPlatformPower.load(std::memory_order_relaxed);
    g_gpuPower = g_comparisonGpuPower.load(std::memory_order_relaxed);
    g_discreteGpuPower =
        g_comparisonDiscreteGpuPower.load(std::memory_order_relaxed);
    const float cpuFan =
        g_comparisonCpuFanRpm.load(std::memory_order_relaxed);
    const float gpuFan =
        g_comparisonGpuFanRpm.load(std::memory_order_relaxed);
    if (cpuFan > 0.0f)
        g_cpuFanRpm = cpuFan;
    if (gpuFan > 0.0f)
        g_gpuFanRpm = gpuFan;
}

// Switch to a different GPU by index
static void SelectGpu(int index)
{
    std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
    if (index < 0 || index >= g_gpuCount) return;
    
    g_Config.selectedGpu = index;
    
    // Update active sensor paths
    g_lhwmGpuTempPath = g_gpuList[index].tempPath;
    g_lhwmGpuLoadPath = g_gpuList[index].loadPath;
    g_lhwmGpuVramUsedPath = g_gpuList[index].vramUsedPath;
    g_lhwmGpuVramTotalPath = g_gpuList[index].vramTotalPath;
    g_lhwmGpuPowerPath = g_gpuList[index].powerPath;
    g_lhwmGpuFanPath   = g_gpuList[index].fanPath;
    g_lhwmGpuMemTempPath = g_gpuList[index].memTempPath;
    g_lhwmGpuFanIsPercent = g_gpuList[index].fanIsPercent;

    snprintf(g_gpuName, sizeof(g_gpuName), "%s", g_gpuList[index].name);

    ValidateFrequencyPaths();
}

static std::string GetGpuNameSnapshot()
{
    std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
    return g_gpuName;
}

// ═══════════════════════════════════════════════════════════════════════════
// ETW — game FPS capture (hooks DXGI Present events system-wide)
// ═══════════════════════════════════════════════════════════════════════════
static std::string PowerCandidateDisplayName(const PowerSensorCandidate& candidate)
{
    std::string hardware = candidate.hardwareName;
    const size_t marker = hardware.find(" : /");
    if (marker != std::string::npos)
        hardware.resize(marker);
    std::string sensor = candidate.sensorName;
    const std::string lower = LowerCopy(sensor);
    if (lower == "cpu package") sensor = "CPU 封装功耗";
    else if (lower == "cpu cores") sensor = "CPU 核心功耗";
    else if (lower == "cpu memory") sensor = "CPU 内存控制器功耗";
    else if (lower == "cpu platform") sensor = "CPU 平台功耗";
    else if (lower == "gpu power") sensor = "GPU 功耗";
    else if (lower == "gpu package") sensor = "GPU 封装功耗";
    else if (lower.find("total system") != std::string::npos) sensor = "整机总功耗";
    else if (lower.find("ac adapter") != std::string::npos) sensor = "适配器输入功率";
    return hardware + " / " + sensor;
}

[[maybe_unused]] static bool DrawPowerSensorBindingCombo(const char* label,
                                        const char* id,
                                        char* configuredPath,
                                        size_t configuredPathCap,
                                        std::string& activePath,
                                        const std::string& automaticPath)
{
    bool changed = false;
    const char* preview = "自动匹配";
    std::string previewStorage;
    if (configuredPath && configuredPath[0]) {
        for (const auto& candidate : g_powerSensorCandidates) {
            if (candidate.path == configuredPath) {
                previewStorage = PowerCandidateDisplayName(candidate);
                preview = previewStorage.c_str();
                break;
            }
        }
    }

    ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo(id, preview)) {
        const bool automatic = !configuredPath || configuredPath[0] == '\0';
        if (ImGui::Selectable("自动匹配", automatic)) {
            if (configuredPath)
                configuredPath[0] = '\0';
            activePath = automaticPath;
            changed = true;
        }
        if (automatic)
            ImGui::SetItemDefaultFocus();

        for (const auto& candidate : g_powerSensorCandidates) {
            const bool selected = configuredPath && strcmp(configuredPath, candidate.path.c_str()) == 0;
            const std::string display = PowerCandidateDisplayName(candidate);
            if (ImGui::Selectable(display.c_str(), selected)) {
                snprintf(configuredPath, configuredPathCap, "%s", candidate.path.c_str());
                activePath = candidate.path;
                changed = true;
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
            if (ImGui::IsItemHovered()) {
                const float value = ReadLhwmSensorValue(candidate.path);
                ImGui::SetTooltip("路径：%s\n当前值：%.2f W", candidate.path.c_str(), value);
            }
        }
        ImGui::EndCombo();
    }

    const float currentValue = activePath.empty() ? 0.0f : ReadLhwmSensorValue(activePath);
    ImGui::TextColored(ImVec4(.52f, .58f, .66f, 1.0f), "当前路径：%s",
                       activePath.empty() ? "未找到" : activePath.c_str());
    ImGui::SameLine();
    if (ValidLaptopPowerValue(currentValue))
        ImGui::TextColored(ImVec4(.95f, .76f, .36f, 1.0f), "%.2f W", currentValue);
    else
        ImGui::TextColored(ImVec4(.55f, .55f, .60f, 1.0f), "N/A");
    return changed;
}

[[maybe_unused]] static bool DrawPowerSensorBindingSettings()
{
    return false;
}

static void RescanPowerSensors()
{
    if (!g_lhwmInitFinished.load(std::memory_order_acquire))
        return;
    if (g_lhwmNativeFaulted.load(std::memory_order_acquire)) {
        if (!g_lhwmRecoveryRestartAttempted) {
            g_lhwmProcessRestartRequested.store(true, std::memory_order_release);
            SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                                   "manual recovery of quarantined hardware provider");
        } else {
            SetPowerRecoveryStatus(PowerRecoveryStatus::Failed,
                                   "hardware recovery restart already attempted; provider stays quarantined");
        }
        return;
    }
    g_lhwmReadsPaused.store(false, std::memory_order_release);
    g_Config.acInputPowerPath[0] = '\0';
    g_Config.totalSystemPowerPath[0] = '\0';
    g_lhwmRescanRequested.store(true, std::memory_order_release);
    if (g_PowerRecoveryStatus.load(std::memory_order_acquire) ==
        PowerRecoveryStatus::Failed) {
        SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                               "manual sensor rescan");
    }
    LogLine("Hardware sensor rescan requested: recoveringFault=0");
}

static void ProcessLhwmRescanRequest()
{
    if (!g_lhwmRescanRequested.load(std::memory_order_acquire) ||
        !LhwmReadsAllowed() ||
        !g_lhwmInitFinished.load(std::memory_order_acquire) ||
        g_asyncLhwmPollInFlight.load(std::memory_order_acquire) ||
        g_comparisonPowerPollInFlight.load(std::memory_order_acquire)) {
        return;
    }

    if (!g_lhwmRescanRequested.exchange(false, std::memory_order_acq_rel))
        return;
    LogLine("LibreHardwareMonitor rescan started");
    StartLhwmInitializationThread();
}

static void MonitorLhwmHealth()
{
    if (g_lhwmNativeFaulted.load(std::memory_order_acquire)) {
        if (!g_lhwmFaultHandled) {
            g_lhwmFaultHandled = true;
            // Do not let the last pre-fault reading survive as live telemetry.
            g_lhwmCpuTemp = 0.0f;
            g_cpuTemp = 0.0f;
            g_cpuTempAvailable = false;
            g_gpuTemp = 0.0f;
            g_gpuMemTemp = 0.0f;
            g_gpuUsage = 0.0f;
            g_cpuPower = g_cpuMemoryPower = g_cpuPlatformPower = 0.0f;
            g_gpuPower = g_discreteGpuPower = 0.0f;
            g_gpuCoreClockMHz = 0.0f;
            g_gpuFanRpm = 0.0f;
            if (ShouldRestartFaultedLhwm(g_lhwmHasHealthySnapshot,
                                       g_lhwmRecoveryRestartAttempted)) {
                g_lhwmProcessRestartRequested.store(true, std::memory_order_release);
                SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                                       "native hardware fault requires a fresh process");
                LogLine("LibreHardwareMonitor native fault after healthy sampling; one recovery restart requested");
            } else {
                SetPowerRecoveryStatus(PowerRecoveryStatus::Failed,
                                       "native hardware fault; automatic restart suppressed");
                LogLine("LibreHardwareMonitor remains quarantined: healthyBefore=%d restartAttempted=%d",
                        g_lhwmHasHealthySnapshot ? 1 : 0,
                        g_lhwmRecoveryRestartAttempted ? 1 : 0);
            }
        }
        return;
    }
    if (!g_lhwmInitFinished.load(std::memory_order_acquire))
        return;

    const ULONGLONG now = GetTickCount64();
    const bool asyncInFlight =
        g_asyncLhwmPollInFlight.load(std::memory_order_acquire);
    const bool comparisonInFlight =
        g_comparisonPowerPollInFlight.load(std::memory_order_acquire);
    const ULONGLONG lastAutomaticRescanTick =
        g_lhwmLastAutomaticRescanTick.load(std::memory_order_acquire);
    const bool retryCooldownElapsed =
        lastAutomaticRescanTick == 0 || now < lastAutomaticRescanTick ||
        now - lastAutomaticRescanTick >= kLhwmAutomaticRescanCooldownMs;
    if (!asyncInFlight && !comparisonInFlight &&
        !g_lhwmAvailable.load(std::memory_order_acquire) &&
        g_lhwmEverInitializedSuccessfully.load(std::memory_order_acquire) &&
        !g_lhwmNativeFaulted.load(std::memory_order_acquire) &&
        g_lhwmResumeReadyTick.load(std::memory_order_acquire) == 0 &&
        retryCooldownElapsed) {
        g_lhwmLastAutomaticRescanTick.store(now, std::memory_order_release);
        g_lhwmRescanRequested.store(true, std::memory_order_release);
        SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                               "hardware provider reinitialization retry");
        LogLine("LibreHardwareMonitor automatic retry requested after failed reinitialization");
        return;
    }
    const ULONGLONG pollStartTick = asyncInFlight
        ? g_asyncLhwmPollStartTick.load(std::memory_order_acquire)
        : (comparisonInFlight
            ? g_comparisonPowerPollStartTick.load(std::memory_order_acquire)
            : 0);
    const LhwmRecoveryAction action = DecideLhwmRecoveryAction(
        now,
        asyncInFlight || comparisonInFlight,
        pollStartTick,
        g_lhwmDeviceRecoveryPending.load(std::memory_order_acquire),
        g_lhwmResumeReadyTick.load(std::memory_order_acquire),
        g_lhwmInvalidCoreSensorsSinceTick.load(std::memory_order_acquire),
        lastAutomaticRescanTick);

    if (action == LhwmRecoveryAction::RestartProcess) {
        if (!g_lhwmRecoveryRestartAttempted &&
            !g_lhwmProcessRestartRequested.exchange(
                true, std::memory_order_acq_rel)) {
            g_lhwmAvailable.store(false, std::memory_order_release);
            g_lhwmReadsPaused.store(true, std::memory_order_release);
            SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                                   "hardware polling call stalled");
            LogLine("LibreHardwareMonitor poll stalled for at least %llu ms; process restart requested",
                    kLhwmPollHangTimeoutMs);
        }
        return;
    }

    if (action == LhwmRecoveryAction::Rescan && LhwmReadsAllowed()) {
        g_lhwmInvalidCoreSensorsSinceTick.store(0, std::memory_order_release);
        g_lhwmLastAutomaticRescanTick.store(now, std::memory_order_release);
        g_lhwmRescanRequested.store(true, std::memory_order_release);
        SetPowerRecoveryStatus(PowerRecoveryStatus::Recovering,
                               "temperature sensors became invalid");
        LogLine("LibreHardwareMonitor automatic rescan requested: invalid core temperature sensors");
    }
}

static void CopyFileIfExists(
    const std::filesystem::path& source,
    const std::filesystem::path& destination)
{
    std::error_code fileError;
    if (std::filesystem::is_regular_file(source, fileError) && !fileError) {
        fileError.clear();
        std::filesystem::copy_file(
            source, destination,
            std::filesystem::copy_options::overwrite_existing, fileError);
    }
}

static std::string DescribeOverlayDisplay()
{
    RECT client{};
    const bool host = g_Mode == MODE_OVERLAY && g_hwnd && IsWindow(g_hwnd);
    const bool measured = host && GetClientRect(g_hwnd, &client) &&
        !IsRectEmpty(&client) && !IsRectEmpty(&g_overlayBounds);
    const bool outside = measured && (g_overlayBounds.left < client.left ||
        g_overlayBounds.top < client.top || g_overlayBounds.right > client.right ||
        g_overlayBounds.bottom > client.bottom);
    std::ostringstream out;
    out << "显示开关=" << (g_OvlVisible ? "开" : "关")
        << " 策略隐藏=" << (g_FullscreenAutoHidden ? "是" : "否")
        << " 原因=" << g_DesktopVisibilityReason
        << " 窗口=" << (!host ? "不存在" : IsIconic(g_hwnd) ? "最小化" :
                         IsWindowVisible(g_hwnd) ? "可见" : "隐藏")
        << " 面板(客户区)=" << g_overlayBounds.left << "," << g_overlayBounds.top
        << "," << g_overlayBounds.right << "," << g_overlayBounds.bottom
        << " 客户区尺寸=" << client.right << "x" << client.bottom
        << " 越界=" << (!measured ? "未知" : outside ? "是" : "否")
        << " 渲染恢复=" << (g_D3DRecoveryPending ? "是" : "否")
        << " 窗口恢复=" << (g_OverlayHostRecoveryPending ? "是" : "否")
        << " Present=";
    if (g_LastOverlaySuccessfulPresentTick || g_LastOverlayPresentResult != S_OK)
        out << "0x" << std::hex << static_cast<unsigned long>(g_LastOverlayPresentResult) << std::dec;
    else
        out << "尚无结果";
    out << " 距上次成功提交=";
    if (g_LastOverlaySuccessfulPresentTick)
        out << GetTickCount64() - g_LastOverlaySuccessfulPresentTick << " ms";
    else
        out << "尚无成功提交";
    return out.str();
}

static void QueueOverlayRestore()
{
    LogLine("Overlay before tray restore: %s", DescribeOverlayDisplay().c_str());
    g_OverlayRestoreRequested = true;
}

static bool ExportDiagnosticsPackage(std::wstring& outDirectory)
{
    InitConfigPath();
    outDirectory.clear();
    const std::filesystem::path executableDirectory =
        std::filesystem::path(g_configPathWide).parent_path();

    char stamp[32] = {};
    BuildTimestampSuffix(stamp, sizeof(stamp));
    const std::filesystem::path diagnosticDirectory =
        executableDirectory /
        Utf8ToWidePathText((std::string("FPSOverlay_Diagnostics_") + stamp).c_str());
    std::error_code directoryError;
    std::filesystem::create_directories(diagnosticDirectory, directoryError);
    if (directoryError)
        return false;

    const std::filesystem::path summaryPath =
        diagnosticDirectory / L"summary.txt";
    std::ofstream out(summaryPath, std::ios::out | std::ios::trunc);
    if (!out)
        return false;

    out << "FPS Overlay diagnostics\n";
    out << "Generated: " << stamp << "\n";
    out << "App version: " << APP_VERSION << "\n";
    out << "Config schema_version: " << CONFIG_SCHEMA_VERSION << "\n";
    out << "Config path: " << g_configPath << "\n";
    out << "Log path: " << g_logPath << "\n";
    if (g_lastConfigBackupPath[0] != '\0')
        out << "Last config recovery: " << g_lastConfigRecoveryReason << " -> " << g_lastConfigBackupPath << "\n";
    out << "\nRuntime\n";
    out << "Admin: " << (g_isAdmin ? "yes" : "no") << "\n";
    out << DescribeOverlayDisplay() << "\n";
    out << "Desktop-only mode: " << (g_Config.desktopOnlyMode ? "yes" : "no") << "\n";
    out << "Video fullscreen distinction: "
        << (g_Config.videoFullscreenDetectionEnabled ? "yes" : "no") << "\n";
    out << "Video fullscreen active: "
        << (g_DesktopVisibilityState == DESKTOP_VISIBILITY_VIDEO_HIDDEN ? "yes" : "no")
        << "\n";
    out << "Video playback signal: " << g_videoFullscreenDetector.Reason() << "\n";
    out << "Audio session snapshot: "
        << (g_videoFullscreenDetector.HasAudioSessionSnapshot() ? "yes" : "no")
        << "\n";
    out << "Fullscreen auto-hidden: " << (g_FullscreenAutoHidden ? "yes" : "no") << "\n";
    out << "Foreground game confirmed: " << (g_ForegroundGameConfirmed ? "yes" : "no") << "\n";
    out << "Game overlay display: "
        << (g_GameOverlayDisplayActive ? "yes" : "no")
        << " pid=" << g_GameOverlayDisplayPid
        << " reason="
        << (g_GameOverlayDisplayReason[0] ? g_GameOverlayDisplayReason : "N/A")
        << "\n";
    out << "Overlay host rect: "
        << g_OverlayHostRect.left << "," << g_OverlayHostRect.top << ","
        << g_OverlayHostRect.right << "," << g_OverlayHostRect.bottom
        << " gameMonitor=" << (g_OverlayUsingGameMonitor ? "yes" : "no")
        << " owner=" << g_OverlayOwnerWindow
        << "\n";
    out << "Desktop visibility reason: " << g_DesktopVisibilityReason << "\n";
    out << "Desktop foreground PID: " << g_DesktopForegroundPid << "\n";
    out << "Desktop foreground exe: "
        << (g_DesktopForegroundExe[0] ? g_DesktopForegroundExe : "N/A") << "\n";
    out << "Live settings: " << (g_ShowLiveSettings ? "yes" : "no") << "\n";
    out << "Start with Windows: " << (g_Config.startWithWindows ? "yes" : "no") << "\n";
    out << "Auto-start task active: " << (g_autoLaunchTaskReady ? "yes" : "no") << "\n";
    out << "ETW available: " << (g_etwAvailable ? "yes" : "no") << "\n";
    out << "ETW running: " << (g_etwRunning.load(std::memory_order_relaxed) ? "yes" : "no") << "\n";
    out << "Target PID: " << g_targetPid.load(std::memory_order_relaxed) << "\n";
    out << "Target process: " << (g_targetProcessName[0] ? g_targetProcessName : "N/A") << "\n";
    std::string gpuNameForDiagnostics;
    std::string cpuTempPathForDiagnostics;
    std::string cpuPowerPathForDiagnostics;
    std::string cpuFanPathForDiagnostics;
    std::string gpuTempPathForDiagnostics;
    std::string gpuLoadPathForDiagnostics;
    std::string gpuPowerPathForDiagnostics;
    std::string gpuFanPathForDiagnostics;
    std::string gpuVramUsedPathForDiagnostics;
    std::string gpuVramTotalPathForDiagnostics;
    std::string acInputPathForDiagnostics;
    std::string totalSystemPathForDiagnostics;
    std::vector<PowerSensorCandidate> powerCandidatesForDiagnostics;
    int gpuCountForDiagnostics = 0;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        gpuNameForDiagnostics = g_gpuName;
        cpuTempPathForDiagnostics = g_lhwmCpuTempPath;
        cpuPowerPathForDiagnostics = g_lhwmCpuPowerPath;
        cpuFanPathForDiagnostics = g_lhwmCpuFanPath;
        gpuTempPathForDiagnostics = g_lhwmGpuTempPath;
        gpuLoadPathForDiagnostics = g_lhwmGpuLoadPath;
        gpuPowerPathForDiagnostics = g_lhwmGpuPowerPath;
        gpuFanPathForDiagnostics = g_lhwmGpuFanPath;
        gpuVramUsedPathForDiagnostics = g_lhwmGpuVramUsedPath;
        gpuVramTotalPathForDiagnostics = g_lhwmGpuVramTotalPath;
        acInputPathForDiagnostics = g_lhwmAcInputPowerPath;
        totalSystemPathForDiagnostics = g_lhwmTotalSystemPowerPath;
        powerCandidatesForDiagnostics = g_powerSensorCandidates;
        gpuCountForDiagnostics = g_gpuCount;
    }

    out << "\nHardware\n";
    out << "CPU: " << g_cpuName << "\n";
    out << "GPU: " << gpuNameForDiagnostics << "\n";
    out << "LHWM init finished: " << (g_lhwmInitFinished.load(std::memory_order_acquire) ? "yes" : "no") << "\n";
    out << "LHWM available: " << (g_lhwmAvailable ? "yes" : "no") << "\n";
    const unsigned long long hardwareSampleTick =
        g_asyncLhwmStatsSampleTick.load(std::memory_order_acquire);
    out << "Hardware sensor sample age: "
        << (hardwareSampleTick > 0
                ? std::to_string(GetTickCount64() - hardwareSampleTick) + " ms"
                : "N/A")
        << "\n";
    out << "GPU count: " << gpuCountForDiagnostics << "\n";
    out << "CPU temp path: " << (cpuTempPathForDiagnostics.empty() ? "N/A" : cpuTempPathForDiagnostics) << "\n";
    out << "CPU power path: " << (cpuPowerPathForDiagnostics.empty() ? "N/A" : cpuPowerPathForDiagnostics) << "\n";
    out << "CPU fan path: " << (cpuFanPathForDiagnostics.empty() ? "N/A" : cpuFanPathForDiagnostics) << "\n";
    out << "GPU temp path: " << (gpuTempPathForDiagnostics.empty() ? "N/A" : gpuTempPathForDiagnostics) << "\n";
    out << "GPU load path: " << (gpuLoadPathForDiagnostics.empty() ? "N/A" : gpuLoadPathForDiagnostics) << "\n";
    out << "GPU power path: " << (gpuPowerPathForDiagnostics.empty() ? "N/A" : gpuPowerPathForDiagnostics) << "\n";
    out << "GPU fan path: " << (gpuFanPathForDiagnostics.empty() ? "N/A" : gpuFanPathForDiagnostics) << "\n";
    out << "AC input power path: " << (acInputPathForDiagnostics.empty() ? "N/A" : acInputPathForDiagnostics) << "\n";
    out << "Total system power path: " << (totalSystemPathForDiagnostics.empty() ? "N/A" : totalSystemPathForDiagnostics) << "\n";
    out << "Manual AC input path: " << (g_Config.acInputPowerPath[0] ? g_Config.acInputPowerPath : "automatic") << "\n";
    out << "Manual total system path: " << (g_Config.totalSystemPowerPath[0] ? g_Config.totalSystemPowerPath : "automatic") << "\n";
    out << "Power sensor candidates: " << powerCandidatesForDiagnostics.size() << "\n";
    for (const auto& candidate : powerCandidatesForDiagnostics) {
        const float value = ReadLhwmSensorValue(candidate.path);
        out << "  [" << candidate.hardwareName << "] " << candidate.sensorName
            << " = " << value << " W | " << candidate.path << "\n";
    }
    out << "Current AC state: " << (g_FeatureContext.acOnline ? "AC" : "battery") << "\n";
    out << "Current AC input: "
        << (g_FeatureContext.hasAcInputPower ? std::to_string(g_FeatureContext.acInputPowerW) : "N/A")
        << " W\n";
    out << "Current battery charge: "
        << (g_FeatureContext.hasBatteryChargePower ? std::to_string(g_FeatureContext.batteryChargePowerW) : "N/A")
        << " W\n";
    out << "Current battery discharge: "
        << (g_FeatureContext.hasBatteryDischargePower ? std::to_string(g_FeatureContext.batteryDischargePowerW) : "N/A")
        << " W\n";
    out << "Current system power: "
        << (g_FeatureContext.hasEstimatedSystemPower ? std::to_string(g_FeatureContext.estimatedSystemPowerW) : "N/A")
        << " W\n";
    out << "Current system source: "
        << (g_FeatureContext.automaticSystemPowerSource[0]
                ? g_FeatureContext.automaticSystemPowerSource
                : "N/A")
        << "\n";
    out << "Current model confidence: " << g_FeatureContext.systemPowerEstimateConfidence
        << "% uncertainty=" << g_FeatureContext.systemPowerEstimateUncertaintyW << " W\n";
    if (g_FeatureContext.systemPowerEstimateBreakdown[0])
        out << "Current model breakdown: " << g_FeatureContext.systemPowerEstimateBreakdown << "\n";
    out << "VRAM used path: " << (gpuVramUsedPathForDiagnostics.empty() ? "N/A" : gpuVramUsedPathForDiagnostics) << "\n";
    out << "VRAM total path: " << (gpuVramTotalPathForDiagnostics.empty() ? "N/A" : gpuVramTotalPathForDiagnostics) << "\n";
    out << "\nG-Helper reference\n";
    out << "Repository: https://github.com/seerge/g-helper\n";
    out << "Commit: d7eb9cbfc2a38d43239dece00e3f5b9a165235c6\n";
    out << "Referenced files: app/HardwareControl.cs, app/Overlay/HardwareOverlay.cs\n";
    out << "Rewrite note: diagnostics follow the lightweight snapshot idea; no ASUS control logic was imported.\n";
    out.close();

    CopyFileIfExists(g_configPathWide, diagnosticDirectory / L"config.ini");
    CopyFileIfExists(g_logPathWide, diagnosticDirectory / L"fps-overlay.log");
    CopyFileIfExists(executableDirectory / L"asus-wmi-diagnostics.txt",
                     diagnosticDirectory / L"asus-wmi-diagnostics.txt");

    outDirectory = diagnosticDirectory.wstring();
    LogLine("Diagnostics exported: %s",
            WideToUtf8PathText(outDirectory).c_str());
    return true;
}

static bool SetClipboardTextUtf8(const char* text)
{
    if (!text || !text[0])
        return false;
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                     text, -1, nullptr, 0);
    if (length <= 0)
        length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (length <= 0)
        return false;

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE,
                                 static_cast<SIZE_T>(length) * sizeof(wchar_t));
    if (!memory)
        return false;
    wchar_t* destination = static_cast<wchar_t*>(GlobalLock(memory));
    if (!destination) {
        GlobalFree(memory);
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, text, -1, destination, length);
    GlobalUnlock(memory);

    const HWND owner = IsWindow(g_hwnd) ? g_hwnd : g_trayHwnd.load(std::memory_order_acquire);
    if (!owner || !OpenClipboard(owner)) {
        GlobalFree(memory);
        return false;
    }
    EmptyClipboard();
    const bool success = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    CloseClipboard();
    if (!success)
        GlobalFree(memory);
    return success;
}

static bool CopyDiagnosticSummaryToClipboard()
{
    const std::string gpuName = GetGpuNameSnapshot();
    const unsigned long long sampleTick =
        g_asyncLhwmStatsSampleTick.load(std::memory_order_acquire);
    const unsigned long long sampleAge = sampleTick > 0
        ? GetTickCount64() - sampleTick : 0;
    const float fps = GetFreshGameFps();
    float autoFps = 0.0f;
    GetFreshAutoGameCandidate(nullptr, &autoFps);
    const DWORD targetPid = g_targetPid.load(std::memory_order_relaxed);

    char summary[4096] = {};
    snprintf(
        summary, sizeof(summary),
        "FPS Overlay 诊断摘要\r\n"
        "版本：%s\r\n"
        "Overlay：%s，布局=%d，仅桌面=%s\r\n"
        "目标：PID %lu，%s\r\n"
        "FPS：实时 %.1f，自动 %.1f，ETW=%s\r\n"
        "帧数据源：%s，模式=%d，回退=%s，算法=%s\r\n"
        "GPU：#%d %s\r\n"
        "LHWM：%s，样本年龄=%s%llu ms，隔离=%s\r\n"
        "CPU：%.0f%% %.0f°C %.1fW\r\n"
        "GPU：%.0f%% %.0f°C %.1fW\r\n"
        "整机功耗：%s%.1fW，来源=%s\r\n"
        "恢复状态：%d\r\n",
        APP_VERSION,
        g_OvlVisible ? "显示" : "隐藏",
        g_Config.layoutStyle,
        g_Config.desktopOnlyMode ? "是" : "否",
        static_cast<unsigned long>(targetPid),
        g_targetProcessName[0] ? g_targetProcessName : "N/A",
        fps, autoFps, g_etwAvailable ? "可用" : "不可用",
        g_FeatureContext.frameProviderName,
        g_FeatureContext.frameDataSourceMode,
        g_FeatureContext.frameProviderFallbackActive ? "是" : "否",
        g_FeatureContext.frameAlgorithmVersion,
        g_Config.selectedGpu, gpuName.empty() ? "N/A" : gpuName.c_str(),
        g_lhwmAvailable.load(std::memory_order_acquire) ? "可用" : "不可用",
        sampleTick > 0 ? "" : "N/A ", sampleAge,
        g_lhwmNativeFaulted.load(std::memory_order_acquire) ? "是" : "否",
        g_FeatureContext.cpuUsage, g_FeatureContext.cpuTempC,
        g_FeatureContext.cpuPackagePowerW,
        g_FeatureContext.gpuUsage, g_FeatureContext.gpuTempC,
        g_FeatureContext.gpuPowerW,
        g_FeatureContext.systemPowerEstimated ? "≈" : "",
        g_FeatureContext.estimatedSystemPowerW,
        g_FeatureContext.automaticSystemPowerSource[0]
            ? g_FeatureContext.automaticSystemPowerSource : "N/A",
        static_cast<int>(g_PowerRecoveryStatus.load(std::memory_order_acquire)));

    const std::string text = std::string(summary) + DescribeOverlayDisplay() + "\r\n";
    const bool copied = SetClipboardTextUtf8(text.c_str());
    LogLine("Diagnostic summary copy: %s", copied ? "ok" : "failed");
    return copied;
}

static void UpdateFeatureContext(float fps, float cpuUsage, float ramUsed, float ramTotal)
{
    const auto frameSnapshotUsedForFps = g_currentTelemetrySnapshot;
    const ULONGLONG telemetryTick = fpsoverlay::time::MonotonicNowMs();
    fpsoverlay::telemetry::CompatibilityTelemetryInput telemetryInput;
    telemetryInput.cpuUsagePercent = cpuUsage;
    telemetryInput.hasCpuUsage = std::isfinite(cpuUsage) && cpuUsage >= 0.0f;
    telemetryInput.cpuTemperatureC = g_cpuTemp;
    telemetryInput.hasCpuTemperature = g_cpuTempAvailable && g_cpuTemp > 0.0f;
    telemetryInput.cpuPackagePowerW = g_cpuPower;
    telemetryInput.hasCpuPackagePower = ValidLaptopPowerValue(g_cpuPower);
    telemetryInput.gpuUsagePercent = g_gpuUsage;
    telemetryInput.hasGpuUsage = std::isfinite(g_gpuUsage) && g_gpuUsage >= 0.0f;
    telemetryInput.gpuTemperatureC = g_gpuTemp;
    telemetryInput.hasGpuTemperature =
        g_lhwmAvailable.load(std::memory_order_acquire) && g_gpuTemp > 0.0f;
    telemetryInput.gpuPowerW = g_gpuPower;
    telemetryInput.hasGpuPower = ValidLaptopPowerValue(g_gpuPower);
    telemetryInput.ramUsedGb = ramUsed;
    telemetryInput.ramTotalGb = ramTotal;
    telemetryInput.vramUsedGb = g_vramUsed;
    telemetryInput.vramTotalGb = g_vramTotal;
    telemetryInput.systemPowerW = g_totalSystemPower;
    telemetryInput.hasSystemPower = ValidLaptopPowerValue(g_totalSystemPower);
    telemetryInput.sampledAtTickMs = telemetryTick;
    telemetryInput.hardwareSampledAtTickMs =
        g_asyncLhwmStatsSampleTick.load(std::memory_order_acquire);
    telemetryInput.powerSampledAtTickMs =
        g_comparisonPowerSampleTick.load(std::memory_order_acquire);
    telemetryInput.staleAfterMs = (std::max)(
        5000ULL, static_cast<ULONGLONG>(g_Config.refreshMs) * 3ULL);
    g_frameTelemetry.TickAndPublish(telemetryInput);
    g_currentTelemetrySnapshot = g_frameTelemetry.ReadSnapshot();

    FeatureContext ctx;
    ctx.fps = fps;
    ctx.frametimeMs = fps > 0.0f ? 1000.0f / fps : 0.0f;
    const DWORD currentTargetPid =
        g_targetPid.load(std::memory_order_relaxed);
    const auto frameTelemetrySnapshot =
        frameSnapshotUsedForFps &&
        frameSnapshotUsedForFps->target.processId == currentTargetPid
            ? frameSnapshotUsedForFps : g_currentTelemetrySnapshot;
    const auto officialFrame = frameTelemetrySnapshot
        ? frameTelemetrySnapshot->officialFrame : nullptr;
    if (frameTelemetrySnapshot) {
        ctx.frameDataSourceMode = static_cast<int>(
            frameTelemetrySnapshot->requestedFrameMode);
        ctx.frameProviderFallbackActive =
            frameTelemetrySnapshot->frameProviderFallbackActive;
        ctx.presentMonHealthy = frameTelemetrySnapshot->presentMonHealthy;
        ctx.frameProviderSource =
            frameTelemetrySnapshot->activeFrameSource ==
                    fpsoverlay::telemetry::FrameSource::PresentMon
                ? FeatureFrameProviderSource::PresentMon
                : FeatureFrameProviderSource::LegacyEtw;
        snprintf(ctx.frameProviderName, sizeof(ctx.frameProviderName), "%s",
                 FrameSourceDisplayName(
                     frameTelemetrySnapshot->activeFrameSource));
        snprintf(ctx.frameProviderDetail, sizeof(ctx.frameProviderDetail), "%s",
                 frameTelemetrySnapshot->frameProviderDetail.c_str());
        snprintf(ctx.frameAlgorithmVersion,
                 sizeof(ctx.frameAlgorithmVersion), "%s",
                 frameTelemetrySnapshot->frameAlgorithmVersion.c_str());
        snprintf(ctx.presentMonVersion, sizeof(ctx.presentMonVersion), "%s",
                 frameTelemetrySnapshot->presentMonVersion.c_str());
        static int s_lastLoggedFrameMode = -1;
        static fpsoverlay::telemetry::FrameSource s_lastLoggedFrameSource =
            fpsoverlay::telemetry::FrameSource::Unknown;
        static bool s_lastLoggedFrameFallback = false;
        static bool s_lastLoggedPresentMonHealthy = false;
        static std::string s_lastLoggedFrameDetail;
        if (s_lastLoggedFrameMode != ctx.frameDataSourceMode ||
            s_lastLoggedFrameSource !=
                frameTelemetrySnapshot->activeFrameSource ||
            s_lastLoggedFrameFallback != ctx.frameProviderFallbackActive ||
            s_lastLoggedPresentMonHealthy != ctx.presentMonHealthy ||
            s_lastLoggedFrameDetail != ctx.frameProviderDetail) {
            const auto diagnostics = g_frameTelemetry.ReadDiagnostics();
            LogLine("Frame source: mode=%s active=%s fallback=%d pmHealthy=%d "
                    "pmState=%s pmSamples=%llu detail=%s",
                    fpsoverlay::telemetry::ToString(
                        frameTelemetrySnapshot->requestedFrameMode),
                    fpsoverlay::telemetry::ToString(
                        frameTelemetrySnapshot->activeFrameSource),
                    ctx.frameProviderFallbackActive ? 1 : 0,
                    ctx.presentMonHealthy ? 1 : 0,
                    fpsoverlay::telemetry::ToString(
                        diagnostics.presentMon.state),
                    static_cast<unsigned long long>(
                        diagnostics.presentMon.sampleCount),
                    ctx.frameProviderDetail[0]
                        ? ctx.frameProviderDetail : "N/A");
            s_lastLoggedFrameMode = ctx.frameDataSourceMode;
            s_lastLoggedFrameSource =
                frameTelemetrySnapshot->activeFrameSource;
            s_lastLoggedFrameFallback = ctx.frameProviderFallbackActive;
            s_lastLoggedPresentMonHealthy = ctx.presentMonHealthy;
            s_lastLoggedFrameDetail = ctx.frameProviderDetail;
        }
    }
    if (officialFrame) {
        ctx.frameTimeStatsProcessId = officialFrame->frameTimeStatsProcessId;
        ctx.frameTimeSampleCount = officialFrame->frameTimeSampleCount;
        ctx.frameTimeOnePercentLowFps = static_cast<float>(
            officialFrame->onePercentLowFps.value);
    }
    ctx.hasFrameTimeOnePercentLowFps =
        ctx.frameTimeStatsProcessId != 0 &&
        ctx.frameTimeStatsProcessId == currentTargetPid &&
        ctx.frameTimeSampleCount >= 30 &&
        officialFrame && officialFrame->onePercentLowFps.available &&
        std::isfinite(ctx.frameTimeOnePercentLowFps) &&
        ctx.frameTimeOnePercentLowFps > 0.0f;
    if (officialFrame && officialFrame->frameTimeHistogram) {
        const auto& histogram = *officialFrame->frameTimeHistogram;
        ctx.frameTimeHistogramCounts = histogram.counts.data();
        ctx.frameTimeHistogramSumsMs = histogram.sumsMs.data();
        ctx.frameTimeHistogramBinCount = histogram.counts.size();
        ctx.frameTimeHistogramBinWidthMs =
            fpsoverlay::telemetry::kFrameTimeBinWidthMs;
        ctx.frameTimeHistogramSequence =
            officialFrame->frameTimeHistogramSequence;
        ctx.frameTimeHistogramSegment = histogram.segment;
        ctx.frameTimeHistogramTotalSamples = histogram.totalSamples;
        ctx.frameTimeHistogramSource = histogram.sourceId;
        ctx.frameTimeHistogramProcessId = histogram.processId;
    }

    ctx.cpuUsage = cpuUsage;
    ctx.cpuTempC = g_cpuTemp;
    ctx.hasCpuTemp = g_cpuTempAvailable && g_cpuTemp > 0.0f;

    ctx.gpuUsage = g_gpuUsage;
    ctx.gpuTempC = g_gpuTemp;
    ctx.hasGpuTemp = g_lhwmAvailable.load(std::memory_order_acquire) && g_gpuTemp > 0.0f;
    ctx.gpuPowerW = g_gpuPower;
    ctx.hasGpuPower = ValidLaptopPowerValue(g_gpuPower);
    ctx.discreteGpuPowerW = g_discreteGpuPower;
    ctx.hasDiscreteGpuPower = ValidLaptopPowerValue(g_discreteGpuPower);
    ctx.cpuPackagePowerW = g_cpuPower;
    ctx.hasCpuPackagePower = ValidLaptopPowerValue(g_cpuPower);
    ctx.cpuMemoryPowerW = g_cpuMemoryPower;
    ctx.hasCpuMemoryPower = ValidLaptopPowerValue(g_cpuMemoryPower);
    ctx.cpuPlatformPowerW = g_cpuPlatformPower;
    ctx.hasCpuPlatformPower = ValidLaptopPowerValue(g_cpuPlatformPower);
    static ULONGLONG s_lastLhwmContextStateTick = 0;
    static bool s_cachedHasGpuUsage = false;
    static bool s_cachedGpuPowerIsDiscrete = false;
    static int s_cachedDiskCount = 0;
    static char s_cachedGpuName[256] = {};
    const ULONGLONG contextNow = GetTickCount64();
    if (s_lastLhwmContextStateTick == 0 ||
        contextNow < s_lastLhwmContextStateTick ||
        contextNow - s_lastLhwmContextStateTick >= 1000ULL) {
        s_lastLhwmContextStateTick = contextNow;
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        s_cachedHasGpuUsage = !g_lhwmGpuLoadPath.empty();
        s_cachedGpuPowerIsDiscrete =
            g_lhwmGpuPowerPath.find("/gpu-nvidia/") != std::string::npos ||
            g_lhwmGpuPowerPath.find("/gpu-amd/") != std::string::npos;
        s_cachedDiskCount = static_cast<int>(g_lhwmDiskActivityPaths.size());
        snprintf(s_cachedGpuName, sizeof(s_cachedGpuName), "%s", g_gpuName);
    }
    ctx.hasGpuUsage = s_cachedHasGpuUsage;
    ctx.gpuPowerIsDiscrete = s_cachedGpuPowerIsDiscrete;
    ctx.diskCount = s_cachedDiskCount;
    snprintf(ctx.gpuName, sizeof(ctx.gpuName), "%s", s_cachedGpuName);
    const ULONGLONG staleAfterMs = (std::max)(5000ULL, static_cast<ULONGLONG>(g_Config.refreshMs) * 3ULL);
    const auto ageMs = [contextNow](ULONGLONG tick) {
        return tick && contextNow >= tick ? contextNow - tick : 0ULL;
    };
    ctx.powerSensorSampleSequence = g_appliedPowerSequence;
    ctx.hasPowerSensorSample = g_appliedPowerTick != 0 || (g_cpuUsesRapl && g_raplTick != 0);
    ctx.powerSensorSampleAgeMs = ageMs(g_appliedPowerTick ? g_appliedPowerTick : g_raplTick);
    ctx.powerSampleFromComparison = g_appliedComparison;
    ctx.hasHardwareSensorSample = g_appliedFullTick != 0;
    ctx.hardwareSensorSampleAgeMs = ageMs(g_appliedFullTick);
    ctx.hardwareSensorDataStale = ctx.hasHardwareSensorSample &&
        (ctx.hardwareSensorSampleAgeMs > staleAfterMs || !IsCurrentLhwmSample(g_appliedFullGeneration));
    ctx.powerSampleInvalidated = g_appliedPowerTick && !IsCurrentLhwmSample(g_appliedPowerGeneration);
    if (!g_appliedPowerTick && ctx.powerSensorSampleAgeMs > staleAfterMs)
        ctx.powerSampleInvalidated = true;
    const bool externalFresh = g_externalPowerPollTick && ageMs(g_externalPowerPollTick) <= staleAfterMs;
    const bool fullFresh = ctx.hasHardwareSensorSample && !ctx.hardwareSensorDataStale;

    ctx.vramUsedGb = g_vramUsed;
    ctx.vramTotalGb = g_vramTotal;
    ctx.ramUsedGb = ramUsed;
    ctx.ramTotalGb = ramTotal;
    ctx.cpuFanRpm = g_cpuFanRpm;
    ctx.gpuFanRpm = g_gpuFanRpm;
    ctx.systemFanRpm = g_systemFanRpm;
    ctx.diskActivityPercent = g_diskActivityPercent;
    ctx.networkUtilizationPercent = g_networkUtilizationPercent;

    static ULONGLONG s_lastForegroundTitlePoll = 0;
    static char s_cachedForegroundTitle[256] = "";
    const ULONGLONG titleNow = GetTickCount64();
    if (s_lastForegroundTitlePoll == 0 || titleNow - s_lastForegroundTitlePoll >= 250) {
        s_lastForegroundTitlePoll = titleNow;
        HWND fg = GetForegroundWindow();
        s_cachedForegroundTitle[0] = '\0';
        if (fg) {
            wchar_t titleW[256] = {};
            if (GetWindowTextW(fg, titleW, 256) > 0)
                WideToUtf8(titleW, s_cachedForegroundTitle, sizeof(s_cachedForegroundTitle));
        }
    }
    snprintf(ctx.foregroundWindowTitle, sizeof(ctx.foregroundWindowTitle), "%s",
             s_cachedForegroundTitle);
    snprintf(ctx.gameProcessName, sizeof(ctx.gameProcessName), "%s", g_targetProcessName);
    snprintf(ctx.cpuName, sizeof(ctx.cpuName), "%s", g_cpuName);
    ctx.gameProcessId = g_targetPid.load(std::memory_order_relaxed);
    ctx.hasEtwGameFps = GetFreshAutoGameCandidate(
        &ctx.etwGameProcessId, &ctx.etwGameFps);
    ctx.gameSessionProcessIdToDiscard = g_DiscardExcludedGameSessionPid;
    ctx.gameProcessExcludedFromSession =
        g_DiscardExcludedGameSession ||
        ctx.gameProcessId == GetCurrentProcessId() ||
        (g_targetProcessName[0] &&
         (IsIgnoredForegroundProcess(g_targetProcessName) ||
          IsKnownDesktopProcess(g_targetProcessName)));
    g_DiscardExcludedGameSession = false;
    g_DiscardExcludedGameSessionPid = 0;
    ctx.isInGame = g_ForegroundGameConfirmed;

    static SYSTEM_POWER_STATUS s_cachedPowerStatus = {};
    static ULONGLONG s_lastPowerStatusTick = 0;
    static bool s_cachedPowerStatusValid = false;
    if (s_lastPowerStatusTick == 0 || contextNow < s_lastPowerStatusTick ||
        contextNow - s_lastPowerStatusTick >= 500ULL) {
        s_lastPowerStatusTick = contextNow;
        SYSTEM_POWER_STATUS refreshedPowerStatus = {};
        if (GetSystemPowerStatus(&refreshedPowerStatus)) {
            s_cachedPowerStatus = refreshedPowerStatus;
            s_cachedPowerStatusValid = true;
        }
    }
    if (s_cachedPowerStatusValid) {
        const SYSTEM_POWER_STATUS& power = s_cachedPowerStatus;
        ctx.isOnAcPower = power.ACLineStatus == 1 || power.ACLineStatus == 255;
        ctx.acOnline = ctx.isOnAcPower;
        ctx.hasBatteryPercent =
            (power.BatteryFlag & 128) == 0 && power.BatteryLifePercent != 255;
        if (ctx.hasBatteryPercent)
            ctx.batteryPercent = std::clamp((int)power.BatteryLifePercent, 0, 100);
        ctx.batteryCharging = (power.BatteryFlag & 8) != 0;
    }
    ctx.powerResumeSequence =
        g_PowerResumeSequence.load(std::memory_order_acquire);
    ctx.lastSuspendDurationMs =
        g_LastSuspendDurationMs.load(std::memory_order_relaxed);
    ctx.isRogStrixG815LR = IsRogStrixG815LR();
    ctx.hasDisplayBrightness =
        QueryDisplayBrightnessPercent(ctx.acOnline, &ctx.displayBrightnessPercent);

    if (ValidLaptopPowerValue(g_acInputPower) &&
        (g_acInputPowerSourceName.rfind("AIDA64", 0) == 0 ? externalFresh : fullFresh)) {
        ctx.acInputPowerW = g_acInputPower;
        ctx.hasAcInputPower = true;
        snprintf(ctx.acInputPowerSource, sizeof(ctx.acInputPowerSource), "%s",
                 g_acInputPowerSourceName.empty()
                     ? "输入功耗"
                     : g_acInputPowerSourceName.c_str());
        snprintf(ctx.powerSource, sizeof(ctx.powerSource), "%s",
                 g_acInputPowerSourceName.empty() ? "输入功耗" : g_acInputPowerSourceName.c_str());
    }
    if ((fullFresh || (externalFresh && g_aidaPowerActive)) && ValidLaptopPowerValue(g_batteryChargePower)) {
        ctx.batteryChargePowerW = g_batteryChargePower;
        ctx.hasBatteryChargePower = true;
        if (ctx.powerSource[0] == '\0') snprintf(ctx.powerSource, sizeof(ctx.powerSource), "%s", "LHM");
    }
    if ((fullFresh || (externalFresh && g_aidaPowerActive)) && ValidLaptopPowerValue(g_batteryDischargePower)) {
        ctx.batteryDischargePowerW = g_batteryDischargePower;
        ctx.hasBatteryDischargePower = true;
        if (ctx.powerSource[0] == '\0') snprintf(ctx.powerSource, sizeof(ctx.powerSource), "%s", "LHM");
    }
    const bool externalMeter = g_totalSystemPowerSourceName.rfind("AIDA64", 0) == 0 ||
        g_totalSystemPowerSourceName == "Windows Power Meter";
    if (ValidLaptopPowerValue(g_totalSystemPower) && (externalMeter ? externalFresh : fullFresh)) {
        ctx.estimatedSystemPowerW = g_totalSystemPower;
        ctx.hasEstimatedSystemPower = true;
        snprintf(ctx.powerSource, sizeof(ctx.powerSource), "%s",
                 g_totalSystemPowerSourceName.rfind("AIDA64", 0) == 0
                     ? "AIDA64" : (externalMeter ? "Windows Power Meter" : "LibreHardwareMonitor"));
        snprintf(ctx.automaticSystemPowerSource, sizeof(ctx.automaticSystemPowerSource),
                 "%s", g_totalSystemPowerSourceName.c_str());
    }
    ctx.rescanPowerSensors = RescanPowerSensors;
    GetLocalTime(&ctx.currentTime);

    ctx.overlayVisible = g_OvlVisible;
    ctx.gameppLayout = g_Config.layoutStyle == LAYOUT_GAMEPP;
    g_FeatureContext = ctx;
}

static void LogPowerModelSnapshot(const FeatureContext& context)
{
    static ULONGLONG s_lastLogTick = 0;
    static bool s_hasLastState = false;
    static bool s_lastAcOnline = true;
    static std::string s_lastSource;

    const ULONGLONG now = GetTickCount64();
    const std::string source = context.automaticSystemPowerSource[0]
        ? context.automaticSystemPowerSource
        : (context.powerFailureReason[0] ? context.powerFailureReason : "N/A");
    const bool stateChanged =
        !s_hasLastState ||
        s_lastAcOnline != context.acOnline ||
        s_lastSource != source;
    if (!stateChanged && s_lastLogTick != 0 && now - s_lastLogTick < 60000)
        return;

    s_hasLastState = true;
    s_lastAcOnline = context.acOnline;
    s_lastSource = source;
    s_lastLogTick = now;

    LogLine("Power model snapshot: ac=%d source=%s system=%s%.1fW input=%s%.1fW "
            "charge=%s%.1fW discharge=%s%.1fW cpu=%s%.1fW dgpu=%s%.1fW "
            "estimated=%d confidence=%d uncertainty=%.1fW",
            context.acOnline ? 1 : 0,
            source.c_str(),
            context.hasEstimatedSystemPower ? "" : "N/A/",
            context.estimatedSystemPowerW,
            context.hasAcInputPower ? "" : "N/A/",
            context.acInputPowerW,
            context.hasBatteryChargePower ? "" : "N/A/",
            context.batteryChargePowerW,
            context.hasBatteryDischargePower ? "" : "N/A/",
            context.batteryDischargePowerW,
            context.hasCpuPackagePower ? "" : "N/A/",
            context.cpuPackagePowerW,
            context.hasDiscreteGpuPower ? "" : "N/A/",
            context.discreteGpuPowerW,
            context.systemPowerEstimated ? 1 : 0,
            context.systemPowerEstimateConfidence,
            context.systemPowerEstimateUncertaintyW);
}

static void UpdateAutoFpsCandidate(DWORD pid, bool isDxgiEvent, bool isD3D9Event,
                                   bool isDxgKrnlOnlyEvent, double ts)
{
    if (pid == 0 || pid == GetCurrentProcessId())
        return;

    struct Candidate {
        DWORD pid = 0;
        int dxgi = 0;
        int d3d9 = 0;
        int dxgk = 0;
    };
    static Candidate s_candidates[96];
    static double s_startTs = 0.0;

    if (s_startTs <= 0.0)
        s_startTs = ts;

    Candidate* slot = nullptr;
    Candidate* empty = nullptr;
    for (auto& c : s_candidates) {
        if (c.pid == pid) {
            slot = &c;
            break;
        }
        if (c.pid == 0 && !empty)
            empty = &c;
    }
    if (!slot) {
        slot = empty ? empty : &s_candidates[0];
        *slot = {};
        slot->pid = pid;
    }

    if (isDxgiEvent) slot->dxgi++;
    if (isD3D9Event) slot->d3d9++;
    if (isDxgKrnlOnlyEvent) slot->dxgk++;

    const double elapsed = ts - s_startTs;
    if (elapsed < 1.0)
        return;

    DWORD bestPid = 0;
    int bestFrames = 0;
    for (const auto& c : s_candidates) {
        if (c.pid == 0)
            continue;

        int frames = 0;
        if (c.d3d9 > 0)
            frames = c.d3d9;
        else if (c.dxgi > 0)
            frames = c.dxgi;
        else if (c.dxgk > 0)
            frames = c.dxgk;

        if (frames > bestFrames) {
            bestFrames = frames;
            bestPid = c.pid;
        }
    }

    const float fps = elapsed > 0.0 ? (float)bestFrames / (float)elapsed : 0.0f;
    if (bestPid != 0 && fps >= 20.0f) {
        g_autoTargetPid.store(bestPid, std::memory_order_relaxed);
        g_autoGameFps.store(fps, std::memory_order_relaxed);
        g_autoGameFpsSampleTick.store(GetTickCount64(), std::memory_order_release);
    } else {
        g_autoTargetPid.store(0, std::memory_order_relaxed);
        g_autoGameFps.store(0.0f, std::memory_order_relaxed);
        g_autoGameFpsSampleTick.store(0, std::memory_order_release);
    }

    for (auto& c : s_candidates)
        c = {};
    s_startTs = ts;
}

static void WINAPI EtwCallback(PEVENT_RECORD pEvent)
{
    if (!g_etwRunning.load(std::memory_order_relaxed)) return;

    DWORD pid = pEvent->EventHeader.ProcessId;
    bool isValidPresentEvent = false;
    bool isDxgiEvent = false;
    bool isD3D9Event = false;
    bool isDxgKrnlOnlyEvent = false;
    
    // Check for DXGI Present::Start (Event ID 42) - DirectX 10/11/12
    if (memcmp(&pEvent->EventHeader.ProviderId, &DXGI_PROVIDER, sizeof(GUID)) == 0) {
        if (pEvent->EventHeader.EventDescriptor.Id == 42) {
            isValidPresentEvent = true;
            isDxgiEvent = true;
        }
    }
    // Check for D3D9 Present events (Event ID 1 = Present::Start)
    else if (memcmp(&pEvent->EventHeader.ProviderId, &D3D9_PROVIDER, sizeof(GUID)) == 0) {
        if (pEvent->EventHeader.EventDescriptor.Id == 1) {
            isValidPresentEvent = true;
            isD3D9Event = true;
        }
    }
    // Check for DxgKrnl events - captures Vulkan, OpenGL, and all other graphics APIs at kernel level
    else if (memcmp(&pEvent->EventHeader.ProviderId, &DXGKRNL_PROVIDER, sizeof(GUID)) == 0) {
        USHORT eventId = pEvent->EventHeader.EventDescriptor.Id;
        // Present::Info, Flip::Info, or Blit::Info events indicate a frame present
        if (eventId == DXGKRNL_EVENT_PRESENT_INFO ||
            eventId == DXGKRNL_EVENT_FLIP_INFO ||
            eventId == DXGKRNL_EVENT_BLIT_INFO) {
            isValidPresentEvent = true;
            isDxgKrnlOnlyEvent = true;
        }
    }

    if (!isValidPresentEvent) return;
    g_etwLastEventTick.store(GetTickCount64(), std::memory_order_release);

    double ts = (double)pEvent->EventHeader.TimeStamp.QuadPart / g_qpcFreq;
    UpdateAutoFpsCandidate(pid, isDxgiEvent, isD3D9Event, isDxgKrnlOnlyEvent, ts);

    DWORD target = g_targetPid.load(std::memory_order_relaxed);
    if (target == 0 || pid != target) return;
    const auto source = isD3D9Event
        ? fpsoverlay::telemetry::LegacyPresentSource::D3D9
        : (isDxgiEvent
               ? fpsoverlay::telemetry::LegacyPresentSource::Dxgi
               : fpsoverlay::telemetry::LegacyPresentSource::DxgKrnl);
    g_frameTelemetry.OnLegacyPresent(pid, source, ts);
}

#if defined(FPSOVERLAY_UI_QA)
static bool RunEtwAccumulatorSelfTest()
{
    const double previousFrequency = g_qpcFreq;
    const DWORD processId = GetCurrentProcessId();
    g_qpcFreq = 1000.0;
    g_targetPid.store(processId, std::memory_order_relaxed);
    snprintf(g_targetProcessName, sizeof(g_targetProcessName), "%s",
             "headless-etw-adapter.exe");
    g_etwRunning.store(true, std::memory_order_relaxed);
    ResetGameFpsForTargetChange();
    g_frameTelemetry.StartLegacy();

    EVENT_RECORD event = {};
    event.EventHeader.ProviderId = DXGI_PROVIDER;
    event.EventHeader.EventDescriptor.Id = 42;
    event.EventHeader.ProcessId = processId;
    LONGLONG timestamp = 1000;
    for (int index = 0; index < 140; ++index) {
        event.EventHeader.TimeStamp.QuadPart = timestamp;
        EtwCallback(&event);
        timestamp += 16;
    }
    fpsoverlay::telemetry::CompatibilityTelemetryInput selfTestInput;
    selfTestInput.sampledAtTickMs = fpsoverlay::time::MonotonicNowMs();
    g_frameTelemetry.TickAndPublish(selfTestInput);
    const float steadyFps = GetFreshGameFps();
    const auto telemetry = g_frameTelemetry.ReadSnapshot();
    const auto legacy = telemetry ? telemetry->officialFrame : nullptr;
    const float onePercentLow = legacy
        ? static_cast<float>(legacy->onePercentLowFps.value) : 0.0f;
    const unsigned long long frameSamples = legacy
        ? legacy->frameTimeSampleCount : 0;

    timestamp += 30000;
    event.EventHeader.TimeStamp.QuadPart = timestamp;
    EtwCallback(&event);
    selfTestInput.sampledAtTickMs = fpsoverlay::time::MonotonicNowMs();
    g_frameTelemetry.TickAndPublish(selfTestInput);
    const bool staleGapRejected = GetFreshGameFps() == 0.0f;
    const bool passed = steadyFps >= 55.0f && steadyFps <= 70.0f &&
                        onePercentLow >= 55.0f && onePercentLow <= 70.0f &&
                        frameSamples >= 100 && staleGapRejected;

    g_etwRunning.store(false, std::memory_order_relaxed);
    g_targetPid.store(0, std::memory_order_relaxed);
    g_targetProcessName[0] = '\0';
    ResetGameFpsForTargetChange();
    g_frameTelemetry.StopLegacy();
    g_qpcFreq = previousFrequency;
    return passed;
}
#endif

static bool StartEtwSession()
{
    if (g_etwSession != 0 ||
        (g_etwTrace != 0 && g_etwTrace != (TRACEHANDLE)INVALID_HANDLE_VALUE) ||
        g_etwThread.joinable()) {
        StopEtwSession();
    }

    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    g_qpcFreq = (double)freq.QuadPart;

    // Buffer for properties + session name
    struct { EVENT_TRACE_PROPERTIES p; char name[256]; } buf;

    // Stop any leftover session from a previous crash
    ZeroMemory(&buf, sizeof(buf));
    buf.p.Wnode.BufferSize   = sizeof(buf);
    buf.p.LoggerNameOffset   = offsetof(decltype(buf), name);
    ControlTraceA(0, ETW_SESSION_NAME, &buf.p, EVENT_TRACE_CONTROL_STOP);

    // Prepare fresh properties
    ZeroMemory(&buf, sizeof(buf));
    buf.p.Wnode.BufferSize    = sizeof(buf);
    buf.p.Wnode.Flags         = WNODE_FLAG_TRACED_GUID;
    buf.p.Wnode.ClientContext = 1;                        // QPC timestamps
    buf.p.LogFileMode         = EVENT_TRACE_REAL_TIME_MODE;
    buf.p.LoggerNameOffset    = offsetof(decltype(buf), name);

    ULONG rc = StartTraceA(&g_etwSession, ETW_SESSION_NAME, &buf.p);
    if (rc != ERROR_SUCCESS) {
        LogLine("Legacy ETW session start failed: err=%lu",
                static_cast<unsigned long>(rc));
        g_etwSession = 0;
        return false;
    }

    // Enable DXGI provider for DirectX 10/11/12 Present events
    rc = EnableTraceEx2(g_etwSession, &DXGI_PROVIDER,
                        EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                        TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    if (rc != ERROR_SUCCESS) {
        LogLine("Legacy ETW DXGI provider enable failed: err=%lu",
                static_cast<unsigned long>(rc));
        ZeroMemory(&buf, sizeof(buf));
        buf.p.Wnode.BufferSize = sizeof(buf);
        buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
        ControlTraceA(g_etwSession, nullptr, &buf.p, EVENT_TRACE_CONTROL_STOP);
        g_etwSession = 0;
        return false;
    }

    // Enable D3D9 provider for DirectX 9 games
    rc = EnableTraceEx2(g_etwSession, &D3D9_PROVIDER,
                        EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                        TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    // D3D9 provider is optional - continue if it fails

    // PresentMon may need exclusive access to the privileged DxgKrnl event set.
    // Experimental modes keep DXGI/D3D9 Legacy fallback but reserve DxgKrnl.
    const bool enableLegacyDxgKrnl =
        g_Config.frameDataSourceMode ==
        static_cast<int>(
            fpsoverlay::telemetry::FrameDataSourceMode::LegacyEtw);
    if (enableLegacyDxgKrnl) {
        rc = EnableTraceEx2(g_etwSession, &DXGKRNL_PROVIDER,
                            EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                            TRACE_LEVEL_INFORMATION,
                            DXGKRNL_KEYWORD_PRESENT | DXGKRNL_KEYWORD_BASE,
                            0, 0, nullptr);
        if (rc != ERROR_SUCCESS) {
            LogLine("Legacy ETW DxgKrnl provider unavailable: err=%lu",
                    static_cast<unsigned long>(rc));
        }
    } else {
        LogLine("Legacy ETW DxgKrnl provider reserved for PresentMon mode=%d",
                g_Config.frameDataSourceMode);
    }

    EVENT_TRACE_LOGFILEA logFile = {};
    logFile.LoggerName          = const_cast<LPSTR>(ETW_SESSION_NAME);
    logFile.ProcessTraceMode    = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logFile.EventRecordCallback = EtwCallback;

    g_etwTrace = OpenTraceA(&logFile);
    if (g_etwTrace == (TRACEHANDLE)INVALID_HANDLE_VALUE) {
        const DWORD openError = GetLastError();
        ZeroMemory(&buf, sizeof(buf));
        buf.p.Wnode.BufferSize = sizeof(buf);
        buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
        ControlTraceA(g_etwSession, nullptr, &buf.p, EVENT_TRACE_CONTROL_STOP);
        g_etwSession = 0;
        g_etwTrace = 0;
        LogLine("Legacy ETW consumer open failed: err=%lu",
                static_cast<unsigned long>(openError));
        return false;
    }

    g_etwStopRequested.store(false, std::memory_order_release);
    g_etwConsumerExited.store(false, std::memory_order_release);
    g_etwConsumerExitCode.store(ERROR_SUCCESS, std::memory_order_relaxed);
    g_etwLastEventTick.store(0, std::memory_order_release);
    g_etwRunning.store(true);
    if (!g_frameTelemetry.StartLegacy()) {
        g_etwRunning.store(false);
        CloseTrace(g_etwTrace);
        g_etwTrace = 0;
        ZeroMemory(&buf, sizeof(buf));
        buf.p.Wnode.BufferSize = sizeof(buf);
        buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
        ControlTraceA(g_etwSession, ETW_SESSION_NAME, &buf.p,
                      EVENT_TRACE_CONTROL_STOP);
        g_etwSession = 0;
        LogLine("Legacy ETW frame provider failed to start");
        return false;
    }
    try {
        g_etwThread = std::thread([]() {
            TRACEHANDLE h = g_etwTrace;
            const ULONG processResult = ProcessTrace(&h, 1, nullptr, nullptr);
            g_etwConsumerExitCode.store(processResult,
                                        std::memory_order_relaxed);
            if (!g_etwStopRequested.load(std::memory_order_acquire)) {
                g_etwConsumerExited.store(true, std::memory_order_release);
                g_etwRunning.store(false, std::memory_order_release);
            }
        });
    } catch (...) {
        g_etwRunning.store(false);
        g_frameTelemetry.StopLegacy();
        CloseTrace(g_etwTrace);
        g_etwTrace = 0;
        ZeroMemory(&buf, sizeof(buf));
        buf.p.Wnode.BufferSize = sizeof(buf);
        buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
        ControlTraceA(g_etwSession, ETW_SESSION_NAME, &buf.p,
                      EVENT_TRACE_CONTROL_STOP);
        g_etwSession = 0;
        LogLine("ETW consumer thread creation failed");
        return false;
    }

    g_etwLastHealthCheckTick = GetTickCount64();
    LogLine("Legacy ETW session started: session=%llu dxgkrnl=%d",
            static_cast<unsigned long long>(g_etwSession),
            enableLegacyDxgKrnl ? 1 : 0);
    return true;
}

static void StopEtwSession()
{
    const bool hadSession = g_etwSession != 0;
    const bool hadTrace = g_etwTrace != 0 &&
                          g_etwTrace != (TRACEHANDLE)INVALID_HANDLE_VALUE;
    const bool hadThread = g_etwThread.joinable();
    g_etwStopRequested.store(true, std::memory_order_release);
    g_etwRunning.store(false, std::memory_order_release);

    if (hadTrace) {
        CloseTrace(g_etwTrace);
        g_etwTrace = 0;
    }

    if (hadSession) {
        struct { EVENT_TRACE_PROPERTIES p; char name[256]; } buf;
        ZeroMemory(&buf, sizeof(buf));
        buf.p.Wnode.BufferSize = sizeof(buf);
        buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
        ControlTraceA(g_etwSession, ETW_SESSION_NAME, &buf.p,
                      EVENT_TRACE_CONTROL_STOP);
    }
    g_etwSession = 0;
    if (g_etwThread.joinable())
        g_etwThread.join();

    g_frameTelemetry.StopLegacy();
    g_autoGameFps.store(0.0f);
    g_autoTargetPid.store(0);
    g_autoGameFpsSampleTick.store(0, std::memory_order_release);
    g_etwLastEventTick.store(0, std::memory_order_release);
    g_etwConsumerExited.store(false, std::memory_order_release);
    g_etwConsumerExitCode.store(ERROR_SUCCESS, std::memory_order_relaxed);
    g_etwStopRequested.store(false, std::memory_order_release);
    g_etwRecoveryPending = false;
    g_etwRecoveryReadyTick = 0;
    g_etwRecoveryReason[0] = '\0';
    if (hadSession || hadTrace || hadThread)
        LogLine("Legacy ETW session stopped");
}

static bool IsEtwSessionUnhealthy(bool running, bool consumerExited,
                                  bool hasSession,
                                  ULONG sessionQueryResult) noexcept
{
    return consumerExited || !running || !hasSession ||
           sessionQueryResult != ERROR_SUCCESS;
}

static bool IsEtwRecoveryReady(ULONGLONG now, bool pending,
                               ULONGLONG readyTick,
                               ULONGLONG lastRecoveryTick) noexcept
{
    if (!pending || (readyTick != 0 && now < readyTick))
        return false;
    return lastRecoveryTick == 0 || now < lastRecoveryTick ||
           now - lastRecoveryTick >= kEtwRecoveryCooldownMs;
}

static ULONG QueryEtwSessionStatus()
{
    if (g_etwSession == 0)
        return ERROR_INVALID_HANDLE;

    struct { EVENT_TRACE_PROPERTIES p; char name[256]; } buf;
    ZeroMemory(&buf, sizeof(buf));
    buf.p.Wnode.BufferSize = sizeof(buf);
    buf.p.LoggerNameOffset = offsetof(decltype(buf), name);
    return ControlTraceA(g_etwSession, ETW_SESSION_NAME, &buf.p,
                         EVENT_TRACE_CONTROL_QUERY);
}

static void ScheduleEtwSessionRecovery(const char* reason,
                                       ULONGLONG delayMs)
{
    const ULONGLONG now = GetTickCount64();
    const bool wasPending = g_etwRecoveryPending;
    g_etwRecoveryPending = true;
    g_etwRecoveryReadyTick = now + delayMs;
    snprintf(g_etwRecoveryReason, sizeof(g_etwRecoveryReason), "%s",
             reason && reason[0] ? reason : "unknown ETW failure");
    if (!wasPending) {
        LogLine("Legacy ETW recovery scheduled: delay=%llu ms reason=%s",
                static_cast<unsigned long long>(delayMs),
                g_etwRecoveryReason);
    }
}

static void MonitorAndRecoverEtwSession()
{
    if (g_Mode != MODE_OVERLAY)
        return;

    const ULONGLONG now = GetTickCount64();
    if (g_etwConsumerExited.exchange(false, std::memory_order_acq_rel)) {
        const ULONG exitCode =
            g_etwConsumerExitCode.load(std::memory_order_relaxed);
        char reason[160] = {};
        snprintf(reason, sizeof(reason),
                 "consumer exited unexpectedly (err=%lu)",
                 static_cast<unsigned long>(exitCode));
        ScheduleEtwSessionRecovery(reason, 0);
    }

    if (!g_etwRecoveryPending &&
        (g_etwLastHealthCheckTick == 0 || now < g_etwLastHealthCheckTick ||
         now - g_etwLastHealthCheckTick >= kEtwHealthCheckIntervalMs)) {
        g_etwLastHealthCheckTick = now;
        const ULONG queryResult = QueryEtwSessionStatus();
        if (IsEtwSessionUnhealthy(
                g_etwRunning.load(std::memory_order_acquire),
                false, g_etwSession != 0, queryResult)) {
            char reason[160] = {};
            const ULONGLONG lastEventTick =
                g_etwLastEventTick.load(std::memory_order_acquire);
            const ULONGLONG lastEventAge = lastEventTick != 0 && now >= lastEventTick
                ? now - lastEventTick : 0;
            snprintf(reason, sizeof(reason),
                     "session health check failed (err=%lu lastEventAge=%llu ms)",
                     static_cast<unsigned long>(queryResult),
                     static_cast<unsigned long long>(lastEventAge));
            ScheduleEtwSessionRecovery(reason, 0);
        }
    }

    if (!IsEtwRecoveryReady(now, g_etwRecoveryPending,
                            g_etwRecoveryReadyTick,
                            g_etwLastRecoveryTick)) {
        if (g_etwRecoveryPending && g_etwLastRecoveryTick != 0 &&
            now >= g_etwRecoveryReadyTick && now >= g_etwLastRecoveryTick &&
            now - g_etwLastRecoveryTick < kEtwRecoveryCooldownMs) {
            g_etwRecoveryReadyTick =
                g_etwLastRecoveryTick + kEtwRecoveryCooldownMs;
        }
        return;
    }

    char reason[sizeof(g_etwRecoveryReason)] = {};
    snprintf(reason, sizeof(reason), "%s",
             g_etwRecoveryReason[0] ? g_etwRecoveryReason : "health recovery");
    g_etwRecoveryPending = false;
    g_etwRecoveryReadyTick = 0;
    g_etwRecoveryReason[0] = '\0';
    LogLine("Legacy ETW recovery started: reason=%s", reason);
    StopEtwSession();
    g_etwAvailable = StartEtwSession();
    g_etwLastRecoveryTick = GetTickCount64();
    g_etwLastHealthCheckTick = g_etwLastRecoveryTick;
    if (g_etwAvailable) {
        LogLine("Legacy ETW recovery completed");
    } else {
        ScheduleEtwSessionRecovery("restart failed; retrying",
                                   kEtwFailedStartRetryMs);
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// CPU usage
// ═══════════════════════════════════════════════════════════════════════════
static float GetCpuUsage()
{
    static ULARGE_INTEGER sI = {}, sK = {}, sU = {};
    FILETIME fi, fk, fu;
    if (!GetSystemTimes(&fi, &fk, &fu)) return 0;

    ULARGE_INTEGER i,k,u;
    i.LowPart = fi.dwLowDateTime; i.HighPart = fi.dwHighDateTime;
    k.LowPart = fk.dwLowDateTime; k.HighPart = fk.dwHighDateTime;
    u.LowPart = fu.dwLowDateTime; u.HighPart = fu.dwHighDateTime;

    ULONGLONG di = i.QuadPart - sI.QuadPart;
    ULONGLONG dk = k.QuadPart - sK.QuadPart;
    ULONGLONG du = u.QuadPart - sU.QuadPart;
    sI = i; sK = k; sU = u;

    ULONGLONG total = dk + du;
    return total ? (1.0f - (float)di / (float)total) * 100.0f : 0.0f;
}

static float UpdateRollingAverageFps(float fps, DWORD targetPid,
                                     int frameSourceKey)
{
    static constexpr size_t kSampleCount = 60;
    static float samples[kSampleCount] = {};
    static size_t count = 0;
    static size_t next = 0;
    static float sum = 0.0f;
    static DWORD trackedPid = 0;
    static int trackedFrameSourceKey = -1;
    static ULONGLONG lastSampleTick = 0;

    if (targetPid == 0 || targetPid != trackedPid ||
        frameSourceKey != trackedFrameSourceKey) {
        count = 0;
        next = 0;
        sum = 0.0f;
        trackedPid = targetPid;
        trackedFrameSourceKey = frameSourceKey;
        lastSampleTick = 0;
    }
    if (targetPid == 0)
        return 0.0f;

    const ULONGLONG now = GetTickCount64();
    if (fps > 0.0f && std::isfinite(fps) &&
        (lastSampleTick == 0 || now - lastSampleTick >= 1000)) {
        if (count == kSampleCount) {
            sum -= samples[next];
        } else {
            ++count;
        }
        samples[next] = fps;
        sum += fps;
        next = (next + 1) % kSampleCount;
        lastSampleTick = now;
    }
    return count > 0 ? sum / static_cast<float>(count) : 0.0f;
}

static ImVec4 FpsTierColor(float fps)
{
    if (!std::isfinite(fps) || fps <= 0.0f)
        return SettingsUi::MutedColor();
    const float good = g_Config.customFpsColors
        ? static_cast<float>(g_Config.fpsGoodThreshold) : 60.0f;
    const float warning = g_Config.customFpsColors
        ? static_cast<float>(g_Config.fpsWarningThreshold) : 30.0f;
    const auto colors = SettingsUi::OverlayColors(g_Config.overlayColorScheme);
    if (fps >= good)
        return colors.normal;
    if (fps >= warning)
        return colors.warning;
    return colors.critical;
}

// ═══════════════════════════════════════════════════════════════════════════
// Tray icon
// ═══════════════════════════════════════════════════════════════════════════
void AddTrayIcon()
{
    if (g_trayThread.joinable()) {
        if (g_trayHwnd.load(std::memory_order_acquire))
            return;
        g_trayThread.join();
    }
    if (g_trayReadyEvent) {
        CloseHandle(g_trayReadyEvent);
        g_trayReadyEvent = nullptr;
    }
    g_trayReadyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_trayOverlayVisible.store(g_OvlVisible, std::memory_order_relaxed);
    try {
        g_trayThread = std::thread(TrayThreadMain);
    } catch (...) {
        LogLine("Tray thread creation failed");
        if (g_trayReadyEvent) {
            CloseHandle(g_trayReadyEvent);
            g_trayReadyEvent = nullptr;
        }
        return;
    }
    if (g_trayReadyEvent)
        WaitForSingleObject(g_trayReadyEvent, 2000);
}

void RemoveTrayIcon()
{
    HWND tray = g_trayHwnd.load(std::memory_order_acquire);
    if (tray)
        PostMessageW(tray, WM_CLOSE, 0, 0);
    if (g_trayThread.joinable())
        g_trayThread.join();
    if (g_trayReadyEvent) {
        CloseHandle(g_trayReadyEvent);
        g_trayReadyEvent = nullptr;
    }
}

void UpdateTrayTooltip()
{
    if (HWND tray = g_trayHwnd.load(std::memory_order_acquire))
        PostMessageW(tray, WM_APP_TRAY_TOOLTIP, 0, 0);
}

static int ScalePx(int px)
{
    return (int)lroundf((float)px * g_dpiScale);
}

static UINT QueryDpiForWindowOrSystem(HWND hwnd)
{
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32 && hwnd) {
        typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
        auto getDpiForWindow = (GetDpiForWindowFn)GetProcAddress(user32, "GetDpiForWindow");
        if (getDpiForWindow) {
            UINT dpi = getDpiForWindow(hwnd);
            if (dpi > 0) return dpi;
        }
    }
    if (user32) {
        typedef UINT (WINAPI *GetDpiForSystemFn)(void);
        auto getDpiForSystem = (GetDpiForSystemFn)GetProcAddress(user32, "GetDpiForSystem");
        if (getDpiForSystem) {
            UINT dpi = getDpiForSystem();
            if (dpi > 0) return dpi;
        }
    }
    HDC dc = GetDC(nullptr);
    UINT dpi = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi > 0 ? dpi : 96;
}

static void RefreshDpiScale(HWND hwnd)
{
    g_dpiScale = (float)QueryDpiForWindowOrSystem(hwnd) / 96.0f;
    if (g_dpiScale < 0.75f) g_dpiScale = 0.75f;
    if (g_dpiScale > 4.0f) g_dpiScale = 4.0f;
}

static void ApplyConfigWindowChrome(HWND hwnd)
{
    if (!hwnd)
        return;

    // Numeric attributes keep this compatible with older Windows SDK headers.
    const BOOL darkMode = TRUE;
    constexpr DWORD kImmersiveDarkModeAttribute = 20;
    DwmSetWindowAttribute(hwnd, kImmersiveDarkModeAttribute,
                          &darkMode, sizeof(darkMode));

    const COLORREF caption = RGB(35, 35, 38);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    const DWORD roundedCorner = 2; // DWMWCP_ROUND
    constexpr DWORD kCornerPreferenceAttribute = 33;
    DwmSetWindowAttribute(hwnd, kCornerPreferenceAttribute,
                          &roundedCorner, sizeof(roundedCorner));
}

static void EnableProcessDpiAwareness()
{
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(DPI_AWARENESS_CONTEXT);
        auto setCtx = (SetProcessDpiAwarenessContextFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (setCtx && setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
            return;

        typedef BOOL (WINAPI *SetProcessDPIAwareFn)(void);
        auto setAware = (SetProcessDPIAwareFn)GetProcAddress(user32, "SetProcessDPIAware");
        if (setAware) setAware();
    }
}

static ImFont* g_SettingsFont = nullptr;

static ImFont* BuildUiFontAtlas(ImGuiIO& io)
{
    io.Fonts->Clear();
    ImFont* settingsFont = nullptr;

    ImFontGlyphRangesBuilder glyphBuilder;
    glyphBuilder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    // The full CJK set creates a very large atlas and texture. The Simplified
    // Chinese common set covers this UI while substantially reducing startup
    // memory, font upload time and DPI-rebuild stalls.
    glyphBuilder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    glyphBuilder.AddChar((ImWchar)0x5C4F); // 屏
    glyphBuilder.AddChar((ImWchar)0x5E27); // 帧
    glyphBuilder.AddChar((ImWchar)0x9608); // 阈
    glyphBuilder.AddChar((ImWchar)0x9891); // 频
    glyphBuilder.AddChar((ImWchar)0x2122); // TRADE MARK SIGN
    glyphBuilder.AddChar((ImWchar)0x00A9); // COPYRIGHT SIGN
    glyphBuilder.AddChar((ImWchar)0x00AE); // REGISTERED SIGN
    static ImVector<ImWchar> s_imguiGlyphRanges;
    s_imguiGlyphRanges.clear();
    glyphBuilder.BuildRanges(&s_imguiGlyphRanges);

    const float fontSize = 17.0f * g_dpiScale;
    ImFont* font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", fontSize, nullptr,
                                                s_imguiGlyphRanges.Data);
    if (!font)
        font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\simhei.ttf", fontSize, nullptr,
                                            s_imguiGlyphRanges.Data);
    if (!font)
        font = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", fontSize, nullptr,
                                            s_imguiGlyphRanges.Data);
    if (!font) {
        ImFontConfig fc;
        fc.SizePixels = 16.0f * g_dpiScale;
        font = io.Fonts->AddFontDefault(&fc);
    }
    io.FontDefault = font;

    // Keep the Overlay font unchanged. Settings use Segoe UI Variable for
    // clearer numbers/Latin labels, then merge Microsoft YaHei for Chinese.
    ImFontGlyphRangesBuilder settingsLatinBuilder;
    settingsLatinBuilder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    settingsLatinBuilder.AddChar((ImWchar)0x2122);
    static ImVector<ImWchar> s_settingsLatinRanges;
    s_settingsLatinRanges.clear();
    settingsLatinBuilder.BuildRanges(&s_settingsLatinRanges);

    settingsFont = io.Fonts->AddFontFromFileTTF(
        "C:\\Windows\\Fonts\\SegUIVar.ttf", fontSize, nullptr,
        s_settingsLatinRanges.Data);
    if (!settingsFont) {
        settingsFont = io.Fonts->AddFontFromFileTTF(
            "C:\\Windows\\Fonts\\segoeui.ttf", fontSize, nullptr,
            s_settingsLatinRanges.Data);
    }
    if (settingsFont) {
        ImFontConfig mergeConfig;
        mergeConfig.MergeMode = true;
        mergeConfig.PixelSnapH = false;
        io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", fontSize,
                                     &mergeConfig, s_imguiGlyphRanges.Data);
    }
    return settingsFont;
}

void ApplyStyle();

static void RebuildUiForDpi(HWND hwnd)
{
    RefreshDpiScale(hwnd);
    ApplyStyle();

    if (ImGui::GetCurrentContext() && g_pd3dDevice) {
        ImGuiIO& io = ImGui::GetIO();
        ImGui_ImplDX11_InvalidateDeviceObjects();
        g_SettingsFont = BuildUiFontAtlas(io);
        ImGui_ImplDX11_CreateDeviceObjects();
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// ImGui style
// ═══════════════════════════════════════════════════════════════════════════
void ApplyStyle()
{
    SettingsUi::ApplyModernTheme(ImGui::GetStyle(), g_dpiScale);
}

// ═══════════════════════════════════════════════════════════════════════════
// DX11
// ═══════════════════════════════════════════════════════════════════════════
bool CreateDeviceD3D(HWND hWnd)
{
    if (!hWnd || !IsWindow(hWnd))
        return false;
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = 0;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_10_0;
    auto createDevice = [&](D3D_DRIVER_TYPE driverType) {
        return D3D11CreateDeviceAndSwapChain(
            nullptr, driverType, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &sd,
            &g_pSwapChain, &g_pd3dDevice, &got, &g_pd3dDeviceContext);
    };

    HRESULT hr = createDevice(D3D_DRIVER_TYPE_HARDWARE);
    if (FAILED(hr)) {
        CleanupDeviceD3D();
        hr = createDevice(D3D_DRIVER_TYPE_WARP);
        if (SUCCEEDED(hr))
            LogLine("DirectX hardware device unavailable; using WARP fallback");
    }
    g_LastD3DError = hr;
    if (FAILED(hr)) {
        CleanupDeviceD3D();
        return false;
    }
    if (!CreateRenderTarget()) {
        CleanupDeviceD3D();
        return false;
    }
    return true;
}

void CleanupDeviceD3D()
{
    CleanupRenderTarget();
    if (g_pSwapChain)        { g_pSwapChain->Release();        g_pSwapChain        = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice)        { g_pd3dDevice->Release();        g_pd3dDevice        = nullptr; }
}

bool CreateRenderTarget()
{
    if (!g_pSwapChain || !g_pd3dDevice)
        return false;
    ID3D11Texture2D* buf = nullptr;
    HRESULT hr = g_pSwapChain->GetBuffer(
        0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buf));
    if (FAILED(hr) || !buf) {
        g_LastD3DError = hr;
        return false;
    }
    hr = g_pd3dDevice->CreateRenderTargetView(buf, nullptr, &g_pRenderTargetView);
    buf->Release();
    g_LastD3DError = hr;
    return SUCCEEDED(hr) && g_pRenderTargetView != nullptr;
}

void CleanupRenderTarget()
{
    if (g_pRenderTargetView) { g_pRenderTargetView->Release(); g_pRenderTargetView = nullptr; }
}

// ═══════════════════════════════════════════════════════════════════════════
// Backend / mode helpers
// ═══════════════════════════════════════════════════════════════════════════
void ShutdownBackends()
{
    if (g_ImGuiDx11Initialized) {
        ImGui_ImplDX11_Shutdown();
        g_ImGuiDx11Initialized = false;
    }
    if (g_ImGuiWin32Initialized) {
        ImGui_ImplWin32_Shutdown();
        g_ImGuiWin32Initialized = false;
    }
    CleanupDeviceD3D();
}

bool InitBackends()
{
    if (!CreateDeviceD3D(g_hwnd))
        return false;
    if (!ImGui_ImplWin32_Init(g_hwnd)) {
        CleanupDeviceD3D();
        return false;
    }
    g_ImGuiWin32Initialized = true;
    if (!ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext)) {
        ImGui_ImplWin32_Shutdown();
        g_ImGuiWin32Initialized = false;
        CleanupDeviceD3D();
        return false;
    }
    g_ImGuiDx11Initialized = true;
    return true;
}

static bool IsD3DDeviceLoss(HRESULT hr)
{
    return hr == DXGI_ERROR_DEVICE_REMOVED ||
           hr == DXGI_ERROR_DEVICE_RESET ||
           hr == DXGI_ERROR_DEVICE_HUNG ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

static void RequestD3DRecovery(HRESULT hr, const char* reason)
{
    GlassBackdrop::HidePanel();
    g_LastD3DError = hr;
    if (!g_D3DRecoveryPending) {
        LogLine("DirectX recovery requested: hr=0x%08lX reason=%s",
                (unsigned long)hr, reason ? reason : "unknown");
    }
    g_D3DRecoveryPending = true;
    g_D3DRecoveryRetryTick = 0;
}

static bool RecoverD3DDevice()
{
    if (!g_D3DRecoveryPending)
        return true;
    if (!g_hwnd || !IsWindow(g_hwnd))
        return false;

    const ULONGLONG now = GetTickCount64();
    if (g_D3DRecoveryRetryTick != 0 && now < g_D3DRecoveryRetryTick)
        return false;

    ReleaseHeaderIconTextures();
    if (g_ImGuiDx11Initialized) {
        ImGui_ImplDX11_Shutdown();
        g_ImGuiDx11Initialized = false;
    }
    CleanupDeviceD3D();

    if (!CreateDeviceD3D(g_hwnd) ||
        !ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext)) {
        CleanupDeviceD3D();
        g_D3DRecoveryRetryTick = now + 1000;
        LogLine("DirectX recovery retry scheduled: hr=0x%08lX",
                (unsigned long)g_LastD3DError);
        return false;
    }

    g_ImGuiDx11Initialized = true;
    g_D3DRecoveryPending = false;
    g_D3DRecoveryRetryTick = 0;
    LogLine("DirectX recovery completed");
    return true;
}

static void SetOverlayVisibility(bool visible, const char* source)
{
    if (g_OvlVisible != visible) {
        g_OvlVisible = visible;
        LogLine("Overlay visibility changed: enabled=%d source=%s",
                visible ? 1 : 0, source);
    }
}

static void ScheduleOverlayDisplayRefresh(ULONGLONG delayMs, const char* reason)
{
    g_OverlayDisplayRefreshTick = GetTickCount64() + delayMs;
    g_OverlayDisplayRefreshReason = reason;
}

static void ApplyOverlayDisplayRefresh(HWND window)
{
    const BOOL layered = SetLayeredWindowAttributes(window, RGB(0, 0, 0), 255, LWA_ALPHA);
    const MARGINS margins = { -1 };
    const HRESULT composition = DwmExtendFrameIntoClientArea(window, &margins);
    LogLine("Overlay composition refreshed: layered=%d dwm=0x%08lX",
            layered != FALSE, static_cast<unsigned long>(composition));
}

static bool RefreshOverlayRenderingIfDue()
{
    const ULONGLONG now = GetTickCount64();
    if (!g_OverlayDisplayRefreshReason || now < g_OverlayDisplayRefreshTick)
        return false;

    ApplyOverlayDisplayRefresh(g_hwnd);
    RequestD3DRecovery(S_OK, g_OverlayDisplayRefreshReason);
    g_OverlayDisplayRefreshReason = nullptr;
    g_LastOverlayDisplayRefreshTick = now;
    return true;
}

static ImVec2 FitOverlayPanel(ImVec2 pos, ImVec2 size, const RECT& work)
{
    if (IsRectEmpty(&work))
        return pos;
    const float left = static_cast<float>(work.left);
    const float top = static_cast<float>(work.top);
    pos.x = std::clamp(pos.x, left, std::max<float>(left, static_cast<float>(work.right) - size.x));
    pos.y = std::clamp(pos.y, top, std::max<float>(top, static_cast<float>(work.bottom) - size.y));
    return pos;
}

static bool OverlayContainsScreenPoint(HWND window, POINT screenPoint)
{
    return ScreenToClient(window, &screenPoint) && PtInRect(&g_overlayBounds, screenPoint);
}

struct OverlayDrag {
    bool active = false;
    bool moved = false;
    POINT cursorOrigin{};
    ImVec2 panelOrigin{};
};

// Keep the grab point fixed even when the live metrics change the panel width.
static bool UpdateOverlayDrag(OverlayDrag& drag, POINT cursor, ImVec2& panel,
                              bool pressedOnPanel, bool down, float threshold)
{
    if (pressedOnPanel && down)
        drag = {true, false, cursor, panel};
    if (!drag.active)
        return false;
    const float dx = static_cast<float>(cursor.x - drag.cursorOrigin.x);
    const float dy = static_cast<float>(cursor.y - drag.cursorOrigin.y);
    drag.moved |= dx * dx + dy * dy >= threshold * threshold;
    if (drag.moved)
        panel = ImVec2(drag.panelOrigin.x + dx, drag.panelOrigin.y + dy);
    if (down)
        return false;
    const bool commit = drag.moved && (dx != 0.f || dy != 0.f);
    drag = {};
    return commit;
}

static OverlayDrag g_overlayDrag;

static bool SyncOverlayWindowVisibility(HWND window, bool shouldShow)
{
    const bool visible = IsWindowVisible(window) != FALSE;
    if (!shouldShow) {
        GlassBackdrop::HidePanel();
        if (visible)
            ShowWindow(window, SW_HIDE);
        return false;
    }
    if (visible && !IsIconic(window))
        return false;

    // SW_SHOWNA leaves a minimized window minimized. Restore without taking focus.
    ShowWindow(window, SW_SHOWNOACTIVATE);
    return IsWindowVisible(window) && !IsIconic(window);
}

// Toggle click-through mode on the overlay window
static void SetClickThrough(bool enable)
{
    LONG_PTR oldStyle = GetWindowLongPtr(g_hwnd, GWL_EXSTYLE);
    LONG_PTR style = oldStyle;
    if (enable) {
        style |= WS_EX_TRANSPARENT;
        style |= WS_EX_NOACTIVATE;
    } else {
        style &= ~WS_EX_TRANSPARENT;
        style &= ~WS_EX_NOACTIVATE;
    }
    if (style != oldStyle) {
        SetWindowLongPtr(g_hwnd, GWL_EXSTYLE, style);
        SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOOWNERZORDER | SWP_NOACTIVATE);
    }
}

static bool RectHasPositiveArea(const RECT& rect)
{
    return rect.right > rect.left && rect.bottom > rect.top;
}

static bool GetPrimaryMonitorRect(RECT* outRect);

static RECT ClampSettingsRectToWorkArea(RECT rect, const RECT& workArea)
{
    const int workLeft = static_cast<int>(workArea.left);
    const int workTop = static_cast<int>(workArea.top);
    const int workRight = static_cast<int>(workArea.right);
    const int workBottom = static_cast<int>(workArea.bottom);
    const int workWidth = (std::max)(1, workRight - workLeft);
    const int workHeight = (std::max)(1, workBottom - workTop);
    const int minWidth = (std::min)(ScalePx(kConfigDlgMinOuterW), workWidth);
    const int minHeight = (std::min)(ScalePx(kConfigDlgMinOuterH), workHeight);
    const bool hasPlacement = RectHasPositiveArea(rect);
    const int defaultMaxWidth =
        (std::max)(minWidth, static_cast<int>(workWidth * 0.90f));
    const int defaultMaxHeight =
        (std::max)(minHeight, static_cast<int>(workHeight * 0.90f));
    int width = hasPlacement
        ? rect.right - rect.left
        : (std::min)(ScalePx(kConfigDlgOuterW), defaultMaxWidth);
    int height = hasPlacement
        ? rect.bottom - rect.top
        : (std::min)(ScalePx(kConfigDlgOuterH), defaultMaxHeight);
    width = std::clamp(width, minWidth, workWidth);
    height = std::clamp(height, minHeight, workHeight);

    int left = RectHasPositiveArea(rect)
        ? static_cast<int>(rect.left)
        : workLeft + (workWidth - width) / 2;
    int top = RectHasPositiveArea(rect)
        ? static_cast<int>(rect.top)
        : workTop + (workHeight - height) / 2;
    left = std::clamp(left, workLeft, workRight - width);
    top = std::clamp(top, workTop, workBottom - height);
    return {left, top, left + width, top + height};
}

static RECT ResolveLiveSettingsWindowRect(HWND hwnd)
{
    RECT desired = g_LiveSettingsPlacementValid
        ? g_LiveSettingsNormalRect
        : RECT{};
    HMONITOR monitor = g_LiveSettingsPlacementValid
        ? MonitorFromRect(&desired, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfo(monitor, &info)) {
        if (!SystemParametersInfo(SPI_GETWORKAREA, 0, &info.rcWork, 0)) {
            info.rcWork = {0, 0,
                           GetSystemMetrics(SM_CXSCREEN),
                           GetSystemMetrics(SM_CYSCREEN)};
        }
    }
    return ClampSettingsRectToWorkArea(desired, info.rcWork);
}

static void CaptureLiveSettingsWindowPlacement(HWND hwnd)
{
    WINDOWPLACEMENT placement = {};
    placement.length = sizeof(placement);
    if (!hwnd || !GetWindowPlacement(hwnd, &placement))
        return;

    if (placement.showCmd != SW_SHOWMINIMIZED &&
        placement.showCmd != SW_MINIMIZE &&
        placement.showCmd != SW_SHOWMINNOACTIVE) {
        g_LiveSettingsWasMaximized = placement.showCmd == SW_SHOWMAXIMIZED;
    }
    if (RectHasPositiveArea(placement.rcNormalPosition)) {
        g_LiveSettingsNormalRect = placement.rcNormalPosition;
        g_LiveSettingsPlacementValid = true;
    }
}

static bool RectEquals(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top &&
           a.right == b.right && a.bottom == b.bottom;
}

static bool GetMonitorRectForWindow(HWND hwnd, RECT* outRect)
{
    if (!hwnd || !outRect)
        return false;
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
    if (!monitor)
        return false;
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfo(monitor, &info))
        return false;
    *outRect = info.rcMonitor;
    return true;
}

static bool GetPrimaryMonitorRect(RECT* outRect)
{
    if (!outRect)
        return false;
    POINT pt = { 0, 0 };
    HMONITOR monitor = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfo(monitor, &info))
        return false;
    *outRect = info.rcMonitor;
    return true;
}

struct PidWindowSearch {
    DWORD pid = 0;
    HWND hwnd = nullptr;
    LONG bestArea = 0;
};

static BOOL CALLBACK EnumPidWindowsProc(HWND hwnd, LPARAM param)
{
    auto* search = reinterpret_cast<PidWindowSearch*>(param);
    if (!search || !hwnd || !IsWindowVisible(hwnd) || IsIconic(hwnd))
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid)
        return TRUE;

    LONG_PTR exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) || (exStyle & WS_EX_NOACTIVATE))
        return TRUE;

    RECT rc = {};
    if (!GetWindowRect(hwnd, &rc))
        return TRUE;
    const LONG w = rc.right - rc.left;
    const LONG h = rc.bottom - rc.top;
    if (w < 320 || h < 200)
        return TRUE;

    const LONG area = w * h;
    if (area > search->bestArea) {
        search->bestArea = area;
        search->hwnd = hwnd;
    }
    return TRUE;
}

static bool FindLargestVisibleWindowForPid(DWORD pid, HWND* outHwnd)
{
    if (outHwnd)
        *outHwnd = nullptr;
    if (pid == 0)
        return false;
    PidWindowSearch search = {};
    search.pid = pid;
    EnumWindows(EnumPidWindowsProc, reinterpret_cast<LPARAM>(&search));
    if (!search.hwnd)
        return false;
    if (outHwnd)
        *outHwnd = search.hwnd;
    return true;
}

static bool ResolveOverlayHostRect(bool gameMonitor, HWND foreground,
                                   HWND gameWindow, RECT* outRect)
{
    if (!outRect)
        return false;

    if (gameMonitor) {
        if (gameWindow && GetMonitorRectForWindow(gameWindow, outRect)) {
            return true;
        }
        if (foreground && foreground != g_hwnd &&
            GetMonitorRectForWindow(foreground, outRect)) {
            return true;
        }
        return GetPrimaryMonitorRect(outRect);
    }

    return SystemParametersInfo(SPI_GETWORKAREA, 0, outRect, 0) == TRUE;
}

static void DetachOverlayOwnerWindow(const char* reason)
{
    if (!g_hwnd || !IsWindow(g_hwnd))
        return;

    const HWND actualOwner = GetWindow(g_hwnd, GW_OWNER);
    if (!actualOwner && !g_OverlayOwnerWindow)
        return;

    SetLastError(ERROR_SUCCESS);
    SetWindowLongPtr(g_hwnd, GWLP_HWNDPARENT, 0);
    const DWORD err = GetLastError();
    if (err == ERROR_SUCCESS) {
        LogLine("Overlay owner detached: previous=%p reason=%s",
                actualOwner ? actualOwner : g_OverlayOwnerWindow,
                reason && reason[0] ? reason : "stability");
        g_OverlayOwnerWindow = nullptr;
    } else {
        LogLine("Overlay owner detach failed: owner=%p err=%lu reason=%s",
                actualOwner ? actualOwner : g_OverlayOwnerWindow,
                (unsigned long)err,
                reason && reason[0] ? reason : "stability");
    }
}

static void UpdateOverlayHostWindow(bool gameMonitor, HWND foreground,
                                    DWORD targetPid, bool force)
{
    if (!g_hwnd || g_Mode != MODE_OVERLAY)
        return;

    static ULONGLONG s_lastPlacementTick = 0;
    static RECT s_lastAppliedRect = {};
    static bool s_lastGameMonitor = false;
    static DWORD s_lastTargetPid = 0;
    static HWND s_lastGameWindow = nullptr;
    static ULONGLONG s_lastGameWindowSearchTick = 0;

    const ULONGLONG now = GetTickCount64();
    if (!force && gameMonitor == s_lastGameMonitor &&
        (!gameMonitor || targetPid == s_lastTargetPid) &&
        now - s_lastPlacementTick < (gameMonitor ? 16ULL : 1500ULL))
        return;
    s_lastPlacementTick = now;

    HWND gameWindow = nullptr;
    if (gameMonitor) {
        DWORD cachedWindowPid = 0;
        const bool cachedWindowValid =
            s_lastGameWindow && IsWindow(s_lastGameWindow) &&
            IsWindowVisible(s_lastGameWindow) &&
            GetWindowThreadProcessId(s_lastGameWindow, &cachedWindowPid) != 0 &&
            cachedWindowPid == targetPid;
        const bool cachedWindowBecameInvalid =
            s_lastGameWindow != nullptr && !cachedWindowValid;
        const bool targetChanged = targetPid != s_lastTargetPid;
        const bool rescanWindow =
            force || targetChanged || cachedWindowBecameInvalid ||
            s_lastGameWindowSearchTick == 0 ||
            now < s_lastGameWindowSearchTick ||
            now - s_lastGameWindowSearchTick >= 500ULL;
        if (rescanWindow) {
            FindLargestVisibleWindowForPid(targetPid, &gameWindow);
            s_lastGameWindowSearchTick = now;
        } else {
            gameWindow = s_lastGameWindow;
        }
    }

    RECT host = {};
    if (gameWindow && gameMonitor) {
        if (!GetMonitorRectForWindow(gameWindow, &host))
            gameWindow = nullptr;
    }
    if (!gameWindow &&
        !ResolveOverlayHostRect(gameMonitor, foreground, gameWindow, &host))
        return;

    const bool targetWindowChanged =
        gameMonitor &&
        (targetPid != s_lastTargetPid || gameWindow != s_lastGameWindow);
    const bool changed =
        force || gameMonitor != s_lastGameMonitor ||
        !RectEquals(host, s_lastAppliedRect) || targetWindowChanged;
    const int width = host.right - host.left;
    const int height = host.bottom - host.top;
    if (width <= 0 || height <= 0)
        return;

    // A borderless Vulkan host can replace its top-level HWND without moving to
    // another monitor. Pulse the topmost state once for the new HWND so DWM
    // recomposes the external overlay above the replacement presentation window.
    if (targetWindowChanged || force) {
        if (!SetWindowPos(g_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                          SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                              SWP_NOOWNERZORDER)) {
            LogLine("Overlay host topmost reset failed: target=%lu targetWindow=%p err=%lu",
                    (unsigned long)targetPid, gameWindow,
                    (unsigned long)GetLastError());
        }
    }

    const UINT placementFlags =
        SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER |
        (changed ? SWP_FRAMECHANGED : 0);
    if (!SetWindowPos(g_hwnd, HWND_TOPMOST, host.left, host.top, width, height,
                      placementFlags)) {
        LogLine("Overlay host placement failed: target=%lu targetWindow=%p err=%lu",
                (unsigned long)targetPid, gameWindow,
                (unsigned long)GetLastError());
        return;
    }

    if (changed) {
        LogLine("Overlay host updated: gameMonitor=%d rect=%ld,%ld,%ld,%ld target=%lu targetWindow=%p owner=%p reason=%s",
                gameMonitor ? 1 : 0,
                host.left, host.top, host.right, host.bottom,
                (unsigned long)targetPid,
                gameWindow,
                GetWindow(g_hwnd, GW_OWNER),
                g_GameOverlayDisplayReason[0] ? g_GameOverlayDisplayReason : "N/A");
    }

    s_lastAppliedRect = host;
    s_lastGameMonitor = gameMonitor;
    s_lastTargetPid = gameMonitor ? targetPid : 0;
    s_lastGameWindow = gameMonitor ? gameWindow : nullptr;
    g_OverlayHostRect = host;
    g_OverlayUsingGameMonitor = gameMonitor;
}

static void RestoreOverlayWindowAfterPowerResume()
{
    if (!g_hwnd || !IsWindow(g_hwnd) || g_Mode != MODE_OVERLAY)
        return;

    DetachOverlayOwnerWindow("power resume");

    LONG_PTR style = GetWindowLongPtr(g_hwnd, GWL_EXSTYLE);
    LONG_PTR restored = (style | WS_EX_LAYERED | WS_EX_TOOLWINDOW) &
                        ~static_cast<LONG_PTR>(WS_EX_APPWINDOW);
    restored |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
    if (restored != style)
        SetWindowLongPtr(g_hwnd, GWL_EXSTYLE, restored);

    SetWindowPos(g_hwnd, HWND_TOPMOST,
                 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER |
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);

    const bool shouldShowOverlay =
        g_OvlVisible && !g_FullscreenAutoHidden;
    if (shouldShowOverlay) {
        const bool gameMonitor =
            g_GameOverlayDisplayActive ||
            g_DesktopVisibilityState == DESKTOP_VISIBILITY_GAME;
        UpdateOverlayHostWindow(
            gameMonitor, GetForegroundWindow(),
            g_targetPid.load(std::memory_order_relaxed), true);
    } else if (!shouldShowOverlay) {
        ShowWindow(g_hwnd, SW_HIDE);
    }
    LogLine("Power resume recovery: hwnd=%p toolWindow=1 owner=%p settingsHwnd=%p",
            g_hwnd, GetWindow(g_hwnd, GW_OWNER), g_LiveSettingsWindow.hwnd);
}

static bool RecoverOverlayHostWindow()
{
    if (g_Mode != MODE_OVERLAY)
        return true;
    if (g_hwnd && IsWindow(g_hwnd)) {
        g_OverlayHostRecoveryPending = false;
        g_OverlayHostRecoveryRetryTick = 0;
        return true;
    }

    const ULONGLONG now = GetTickCount64();
    if (g_OverlayHostRecoveryRetryTick != 0 &&
        now < g_OverlayHostRecoveryRetryTick) {
        return false;
    }

    LogLine("Overlay host recovery started: staleHwnd=%p", g_hwnd);
    ShutdownBackends();
    PublishCommandTargetWindow(nullptr);
    g_hwnd = nullptr;
    g_OverlayOwnerWindow = nullptr;

    RECT wa = {};
    if (!SystemParametersInfo(SPI_GETWORKAREA, 0, &wa, 0))
        GetPrimaryMonitorRect(&wa);
    const int width = wa.right - wa.left;
    const int height = wa.bottom - wa.top;
    const DWORD exStyle =
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT |
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    g_hwnd = CreateWindowEx(
        exStyle, "FPSOverlay", "FPS Overlay", WS_POPUP,
        wa.left, wa.top, width, height,
        nullptr, nullptr, g_hInstance, nullptr);
    if (!g_hwnd) {
        LogLine("Overlay host recovery failed: CreateWindowEx err=%lu",
                (unsigned long)GetLastError());
        g_OverlayHostRecoveryRetryTick = now + 1000;
        return false;
    }
    PublishCommandTargetWindow(g_hwnd);

    SetLayeredWindowAttributes(g_hwnd, RGB(0, 0, 0), 255, LWA_ALPHA);
    MARGINS margins = { -1 };
    DwmExtendFrameIntoClientArea(g_hwnd, &margins);
    if (!InitBackends()) {
        LogLine("Overlay host recovery failed: DirectX initialization");
        PublishCommandTargetWindow(nullptr);
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        g_OverlayHostRecoveryRetryTick = now + 1000;
        return false;
    }

    g_OverlayHostRecoveryPending = false;
    g_OverlayHostRecoveryRetryTick = 0;
    g_D3DRecoveryPending = false;
    if (!g_etwRunning.load(std::memory_order_acquire))
        g_etwAvailable = StartEtwSession();
    const bool shouldShowOverlay =
        g_OvlVisible && !g_FullscreenAutoHidden;
    ShowWindow(g_hwnd,
               shouldShowOverlay ? SW_SHOWNOACTIVATE : SW_HIDE);
    RestoreOverlayWindowAfterPowerResume();
    LogLine("Overlay host recovery completed: hwnd=%p", g_hwnd);
    return true;
}

void SwitchToOverlay()
{
    ReleaseHeaderIconTextures();
    ShutdownBackends();
    PublishCommandTargetWindow(nullptr);
    DestroyWindow(g_hwnd);

    RECT wa = {};
    if (!SystemParametersInfo(SPI_GETWORKAREA, 0, &wa, 0))
        GetPrimaryMonitorRect(&wa);
    const int w = wa.right - wa.left;
    const int h = wa.bottom - wa.top;
    
#if defined(FPSOVERLAY_UI_QA)
    // Exercise the real host-creation failure and retry paths until the tray exits.
    if (strstr(GetCommandLineA(), "--qa-host-retry") != nullptr)
        UnregisterClassA("FPSOverlay", g_hInstance);
#endif
    // Always start click-through - we toggle it when CTRL is held
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT |
                    WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    
    g_hwnd = CreateWindowEx(
        exStyle,
        "FPSOverlay", "FPS Overlay", WS_POPUP,
        wa.left, wa.top, w, h, nullptr, nullptr, g_hInstance, nullptr);

    g_Mode = MODE_OVERLAY;
    g_LiveSettingsRestorePending = false;
    g_OvlVisible = true;
    if (!g_hwnd) {
        LogLine("SwitchToOverlay failed: CreateWindowEx err=%lu",
                (unsigned long)GetLastError());
        g_OverlayHostRecoveryPending = true;
        g_OverlayHostRecoveryRetryTick = 0;
        AddTrayIcon();
        return;
    }
    PublishCommandTargetWindow(g_hwnd);

    SetLayeredWindowAttributes(g_hwnd, RGB(0,0,0), 255, LWA_ALPHA);
    MARGINS m = { -1 }; DwmExtendFrameIntoClientArea(g_hwnd, &m);

    if (!InitBackends()) {
        LogLine("SwitchToOverlay failed: backend initialization");
        PublishCommandTargetWindow(nullptr);
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        g_OverlayHostRecoveryPending = true;
        g_OverlayHostRecoveryRetryTick = 0;
        AddTrayIcon();
        return;
    }
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    AddTrayIcon();

    // Start ETW for real game FPS
    g_etwAvailable = StartEtwSession();

    g_OverlayHostRecoveryPending = false;
}

void SwitchToConfig()
{
    StopEtwSession();
    RemoveTrayIcon();
    ShutdownBackends();
    PublishCommandTargetWindow(nullptr);
    DestroyWindow(g_hwnd);

    const RECT configRect = ResolveLiveSettingsWindowRect(nullptr);
    const int cfgW = configRect.right - configRect.left;
    const int ch = configRect.bottom - configRect.top;
    g_hwnd = CreateWindowEx(0, "FPSOverlay", "FPS Overlay",
        WS_OVERLAPPEDWINDOW,
        configRect.left, configRect.top, cfgW, ch,
        nullptr, nullptr, g_hInstance, nullptr);
    if (!g_hwnd) {
        const DWORD createError = GetLastError();
        LogLine("SwitchToConfig failed: CreateWindowEx err=%lu",
                static_cast<unsigned long>(createError));
        g_Mode = MODE_OVERLAY;
        g_OverlayHostRecoveryPending = true;
        g_OverlayHostRecoveryRetryTick = 0;
        AddTrayIcon();
        return;
    }
    PublishCommandTargetWindow(g_hwnd);
    ApplyConfigWindowChrome(g_hwnd);
    SetWindowTextW(g_hwnd, L"FPSOverlay 设置中心");

    if (!InitBackends()) {
        LogLine("SwitchToConfig failed: backend initialization");
        PublishCommandTargetWindow(nullptr);
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
        g_Mode = MODE_OVERLAY;
        g_OverlayHostRecoveryPending = true;
        g_OverlayHostRecoveryRetryTick = 0;
        AddTrayIcon();
        return;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    g_Mode = MODE_CONFIG;
    g_OverlayHostRecoveryPending = false;
}

// ═══════════════════════════════════════════════════════════════════════════
// Rendering helpers
// ═══════════════════════════════════════════════════════════════════════════
// Only pace drawing. Input, recovery, sensor sampling and reporting run independently.
struct OverlayDrawSchedule {
    LONGLONG nextUs = 0;
    LONGLONG intervalUs = 0;

    static constexpr LONGLONG desktopUs = 100000;
    static constexpr LONGLONG gameUs = 33333;
    static constexpr LONGLONG occludedUs = 200000;
    static constexpr LONGLONG interactiveUs = 0;

    void Reset() { nextUs = intervalUs = 0; }

    bool Due(LONGLONG nowUs, LONGLONG period, bool force = false)
    {
        if (force || period != intervalUs)
            nextUs = nowUs;
        intervalUs = period;
        if (nowUs < nextUs)
            return false;
        // Preserve cadence across small scheduling delays, discard missed frames after stalls.
        nextUs = nowUs - nextUs >= period ? nowUs + period : nextUs + period;
        return true;
    }
};

static void Present(float r, float g, float b, float a)
{
    if (g_D3DRecoveryPending || !g_pd3dDeviceContext ||
        !g_pRenderTargetView || !g_pSwapChain) {
        return;
    }
    ImGui::Render();
    const float c[4] = { r, g, b, a };
    g_pd3dDeviceContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
    g_pd3dDeviceContext->ClearRenderTargetView(g_pRenderTargetView, c);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    // Disable VSync while dragging for instant response (reduces ~16ms latency per frame)
    const HRESULT presentResult = g_pSwapChain->Present(g_isDragging ? 0 : 1, 0);
    if (g_Mode == MODE_OVERLAY) {
        g_LastOverlayPresentResult = presentResult;
        if (presentResult == DXGI_STATUS_OCCLUDED) {
            const ULONGLONG now = GetTickCount64();
            if (g_OverlayOccludedSince == 0) {
                g_OverlayOccludedSince = now;
                LogLine("Overlay presentation occluded: hwnd=%p iconic=%d visible=%d",
                        g_hwnd, IsIconic(g_hwnd), IsWindowVisible(g_hwnd));
            }
            if (!g_OverlayOcclusionRecoveryAttempted &&
                now - g_OverlayOccludedSince >= 2000) {
                g_OverlayOcclusionRecoveryAttempted = true;
                ScheduleOverlayDisplayRefresh(0, "overlay presentation stayed occluded");
            }
        } else if (presentResult == S_OK) {
            g_LastOverlaySuccessfulPresentTick = GetTickCount64();
            if (g_OverlayOccludedSince != 0)
                LogLine("Overlay presentation resumed");
            g_OverlayOccludedSince = 0;
            g_OverlayOcclusionRecoveryAttempted = false;
        } else if (presentResult == DXGI_STATUS_MODE_CHANGED) {
            const ULONGLONG now = GetTickCount64();
            if (!g_OverlayDisplayRefreshReason &&
                (g_LastOverlayDisplayRefreshTick == 0 ||
                 now - g_LastOverlayDisplayRefreshTick >= 5000)) {
                ScheduleOverlayDisplayRefresh(500, "DXGI display mode change");
            }
        }
    }
    if (FAILED(presentResult)) {
        RequestD3DRecovery(
            presentResult,
            IsD3DDeviceLoss(presentResult) ? "device lost during Present" : "Present failed");
    }
}

static void CompleteSettingsOpenTrace()
{
    if (!g_SettingsFirstFramePending || !g_SettingsTrace.active ||
        g_SettingsTrace.presentEndUs == 0) {
        return;
    }

    RECT bounds = {};
    GetWindowRect(g_LiveSettingsWindow.hwnd, &bounds);
    LogLine(
        "Settings open trace: source=%s total=%.3fms menuForeground=%.3fms "
        "popup=%.3fms popupReturnToQueue=%.3fms queueToCommand=%.3fms "
        "windowCreate=%.3fms settingsForeground=%.3fms command=%.3fms "
        "commandToNewFrame=%.3fms NewFrame=%.3fms newFrameToBegin=%.3fms "
        "Begin=%.3fms BeginToRender=%.3fms ImGuiRender=%.3fms "
        "drawSubmit=%.3fms Present=%.3fms",
        g_SettingsTrace.source,
        TraceMs(g_SettingsTrace.startUs, g_SettingsTrace.presentEndUs),
        TraceMs(g_SettingsTrace.foregroundMenuStartUs, g_SettingsTrace.foregroundMenuEndUs),
        TraceMs(g_SettingsTrace.popupStartUs, g_SettingsTrace.popupEndUs),
        TraceMs(g_SettingsTrace.popupEndUs, g_SettingsTrace.queuedUs),
        TraceMs(g_SettingsTrace.queuedUs, g_SettingsTrace.commandStartUs),
        TraceMs(g_SettingsTrace.clickThroughStartUs, g_SettingsTrace.clickThroughEndUs),
        TraceMs(g_SettingsTrace.foregroundSettingsStartUs, g_SettingsTrace.foregroundSettingsEndUs),
        TraceMs(g_SettingsTrace.commandStartUs, g_SettingsTrace.commandEndUs),
        TraceMs(g_SettingsTrace.commandEndUs, g_SettingsTrace.newFrameStartUs),
        TraceMs(g_SettingsTrace.newFrameStartUs, g_SettingsTrace.newFrameEndUs),
        TraceMs(g_SettingsTrace.newFrameEndUs, g_SettingsTrace.settingsBeginStartUs),
        TraceMs(g_SettingsTrace.settingsBeginStartUs, g_SettingsTrace.settingsBeginEndUs),
        TraceMs(g_SettingsTrace.settingsBeginEndUs, g_SettingsTrace.imguiRenderStartUs),
        TraceMs(g_SettingsTrace.imguiRenderStartUs, g_SettingsTrace.imguiRenderEndUs),
        TraceMs(g_SettingsTrace.imguiRenderEndUs, g_SettingsTrace.drawSubmitEndUs),
        TraceMs(g_SettingsTrace.presentStartUs, g_SettingsTrace.presentEndUs));
    LogLine("Live settings first frame: %llu ms",
            GetTickCount64() - g_SettingsRequestTick);
    LogLine("Live settings window: hwnd=%p rect=%ld,%ld,%ld,%ld display=%dx%d overlayHwnd=%p",
            g_LiveSettingsWindow.hwnd,
            bounds.left, bounds.top, bounds.right, bounds.bottom,
            (int)ImGui::GetIO().DisplaySize.x,
            (int)ImGui::GetIO().DisplaySize.y,
            g_hwnd);
    g_SettingsFirstFramePending = false;
    g_SettingsTrace.active = false;
}

static ImVec4 ColorByLoad(float v, float warn = 70, float crit = 90)
{
    return SettingsUi::LoadTone(v, warn, crit, g_Config.overlayColorScheme);
}

// Word-wrap tooltip text so it fits narrow settings windows
static void TooltipWrapped(const char* text)
{
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + 260.f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

[[maybe_unused]] static void TooltipWrappedFmt(const char* fmt, ...)
{
    char buf[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    TooltipWrapped(buf);
}

static constexpr float kHdrBtnIconSz     = 11.f;
static constexpr float kHdrBtnPadX       = 6.f;
static constexpr float kHdrBtnPadY       = 2.f;
static constexpr float kHdrBtnGapIcon    = 4.f;
static constexpr float kHdrBtnStackGap   = 3.f;
static constexpr float kHdrBtnFontScale  = 0.78f;

static float CalcHeaderLinkButtonWidth(const char* label, float iconSz, float padX, float gapAfterIcon)
{
    ImGui::SetWindowFontScale(kHdrBtnFontScale);
    const float w = padX * 2.f + iconSz + gapAfterIcon + ImGui::CalcTextSize(label).x;
    ImGui::SetWindowFontScale(1.0f);
    return w;
}

static float CalcHeaderLinkButtonHeight(float iconSz)
{
    ImGui::SetWindowFontScale(kHdrBtnFontScale);
    const float textH = ImGui::CalcTextSize("Buy me a coffee").y;
    ImGui::SetWindowFontScale(1.0f);
    return (iconSz > textH ? iconSz : textH) + kHdrBtnPadY * 2.f;
}

static bool DrawHeaderLinkButton(const char* id, ImTextureID iconTex, float iconSz,
                                 const char* label, const char* url, float forcedW = 0.f)
{
    const float padX = kHdrBtnPadX;
    const float padY = kHdrBtnPadY;
    const float gapAfterIcon = kHdrBtnGapIcon;

    ImGui::SetWindowFontScale(kHdrBtnFontScale);
    const ImVec2 textSz = ImGui::CalcTextSize(label);
    ImGui::SetWindowFontScale(1.0f);

    const float btnW = forcedW > 0.f
        ? forcedW
        : (padX * 2.f + iconSz + gapAfterIcon + textSz.x);
    const ImVec2 btnSz(btnW,
                       (iconSz > textSz.y ? iconSz : textSz.y) + padY * 2.f);

    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(0.13f, 0.14f, 0.17f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.17f, 0.18f, 0.22f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,  ImVec4(0.11f, 0.12f, 0.15f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border,        ImVec4(0.22f, 0.24f, 0.28f, 0.35f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);

    const bool pressed = ImGui::Button("##btn", btnSz);
    const ImRect bb(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float midY = (bb.Min.y + bb.Max.y) * 0.5f;

    if (iconTex) {
        const ImVec2 iconMin(bb.Min.x + padX, midY - iconSz * 0.5f);
        const ImVec2 iconMax(iconMin.x + iconSz, midY + iconSz * 0.5f);
        dl->AddImage(iconTex, iconMin, iconMax, ImVec2(0, 0), ImVec2(1, 1),
                     IM_COL32(170, 175, 185, 255));
    }

    ImFont* font = ImGui::GetFont();
    const float scaledSize = ImGui::GetFontSize() * kHdrBtnFontScale;
    dl->AddText(font, scaledSize,
                ImVec2(bb.Min.x + padX + iconSz + gapAfterIcon, midY - textSz.y * 0.5f),
                IM_COL32(165, 170, 180, 255), label);

    if (pressed)
        ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
    ImGui::PopID();
    return pressed;
}

static float CalcHeaderLinkButtonsWidth()
{
    return 0.f;
    const float githubW = CalcHeaderLinkButtonWidth("View on GitHub", kHdrBtnIconSz, kHdrBtnPadX, kHdrBtnGapIcon);
    const float kofiW   = CalcHeaderLinkButtonWidth("Buy me a coffee", kHdrBtnIconSz, kHdrBtnPadX, kHdrBtnGapIcon);
    return githubW > kofiW ? githubW : kofiW;
}

[[maybe_unused]] static float CalcHeaderLinkButtonsHeight()
{
    return 0.f;
    return CalcHeaderLinkButtonHeight(kHdrBtnIconSz) * 2.f + kHdrBtnStackGap;
}

[[maybe_unused]] static void DrawHeaderExternalLinkButtonsAt(float x, float y)
{
    (void)x; (void)y;
    return;
    const float btnW = CalcHeaderLinkButtonsWidth();
    const float btnH = CalcHeaderLinkButtonHeight(kHdrBtnIconSz);

    ImGui::SetCursorPos(ImVec2(x, y));
    DrawHeaderLinkButton("github", (ImTextureID)g_texGitHub, kHdrBtnIconSz,
                         "View on GitHub", "https://github.com/aneeskhan47/fps-overlay", btnW);
    ImGui::SetCursorPos(ImVec2(x, y + btnH + kHdrBtnStackGap));
    DrawHeaderLinkButton("kofi", (ImTextureID)g_texKofi, kHdrBtnIconSz,
                         "Buy me a coffee", "https://ko-fi.com/aneeskhan47", btnW);
}

[[maybe_unused]] static void DrawDeveloperAttributionLine()
{
    ImGui::TextColored(ImVec4(.45f,.45f,.5f,1), "开发者：aneeskhan47 与");
    ImGui::SameLine(0, 0);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.55f,.75f,1.f,1));
    ImGui::Text("贡献者");
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            ShellExecuteA(nullptr, "open",
                "https://github.com/aneeskhan47/fps-overlay/graphs/contributors?all=1",
                nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::PopStyleColor();
}

static void MarkConfigDirty()
{
    g_ConfigDirty = true;
    g_ConfigDirtyTick = GetTickCount64();
}

static bool DrawWindowsStartupToggle()
{
    bool changed = false;
    bool requested = g_Config.startWithWindows;
    ImGui::BeginDisabled(!g_isAdmin);
    if (SettingsUi::CheckboxRow("登录 Windows 后启动", &requested)) {
        const bool applied = SetAutoLaunchTaskEnabled(requested);
        const bool actual = IsAutoLaunchTaskEnabled();
        if (applied && actual == requested) {
            g_Config.startWithWindows = requested;
            g_autoLaunchTaskReady = actual;
            snprintf(g_autoLaunchStatus, sizeof(g_autoLaunchStatus), "%s",
                     actual ? "已启用，用户登录后以最高权限启动" : "已关闭");
            MarkConfigDirty();
            changed = true;
        } else {
            g_Config.startWithWindows = actual;
            g_autoLaunchTaskReady = actual;
            snprintf(g_autoLaunchStatus, sizeof(g_autoLaunchStatus), "%s",
                     "更新失败，请确认计划任务服务和管理员权限");
            MessageBoxW(g_hwnd,
                        L"无法更新开机自启动计划任务。\n请确认 Windows 任务计划程序服务正在运行。",
                        L"FPS Overlay", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        }
    }
    ImGui::EndDisabled();

    SettingsUi::MutedWrapped("%s", g_isAdmin ? g_autoLaunchStatus : "需要管理员权限才能修改");
    return changed;
}

static bool IsTrayActivation(LPARAM event)
{
    const UINT code = LOWORD(event);
    return code == WM_LBUTTONUP || code == NIN_SELECT || code == NIN_KEYSELECT;
}

static void QueueShowSettings()
{
    if (g_Pending == CMD_EXIT || g_Pending == CMD_SHOW_SETTINGS)
        return;
    if (g_Mode == MODE_CONFIG) {
        ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(g_hwnd);
        g_SettingsTrace.active = false;
        return;
    }
    g_SettingsRequestTick = GetTickCount64();
    if (!g_SettingsTrace.active)
        StartSettingsTrace("command");
    g_SettingsTrace.queuedUs = PerfNowUs();
    g_Pending = CMD_SHOW_SETTINGS;
}

static void RequestCloseLiveSettings()
{
    if (!g_ShowLiveSettings)
        return;
    g_ShowLiveSettings = false;
    g_LiveSettingsRestorePending = true;
    g_listeningFor = 0;
}

static void FlushConfigIfDirty(bool force = false)
{
    if (!g_ConfigDirty) return;
    const ULONGLONG now = GetTickCount64();
    if (!force && g_ShowLiveSettings)
        return;
    if (!force && now - g_ConfigDirtyTick < 750)
        return;
    if (SaveConfig(g_Config))
        g_ConfigDirty = false;
}

static void FinishClosingLiveSettings()
{
    if (!g_LiveSettingsRestorePending)
        return;
    g_LiveSettingsRestorePending = false;
    FlushConfigIfDirty(true);
    DestroyLiveSettingsWindow();
}

static void UpdateHotkeyCapture()
{
    if (g_listeningFor == 0) return;
    if (GetAsyncKeyState(VK_ESCAPE) & 1) {
        g_listeningFor = 0;
        return;
    }
    for (int vk = 1; vk < 256; vk++) {
        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON) continue;
        if (vk == VK_ESCAPE) continue;
        if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) continue;
        if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) continue;
        if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) continue;

        if (GetAsyncKeyState(vk) & 1) {
            if (g_listeningFor == 1) g_Config.toggleKey = vk;
            if (g_listeningFor == 2) g_Config.exitKey   = vk;
            if (g_listeningFor == 3) g_Config.layoutSwitchKey = vk;
            g_listeningFor = 0;
            MarkConfigDirty();
            break;
        }
    }
}

static void CycleOverlayLayout()
{
    const int previous = g_Config.layoutStyle;
    g_Config.layoutStyle = (g_Config.layoutStyle + 1) % (LAYOUT_GAMEPP + 1);
    MarkConfigDirty();
    LogLine("Layout hotkey: previous=%d current=%d key=%d",
            previous, g_Config.layoutStyle, g_Config.layoutSwitchKey);
}

static SettingsPageId g_settingsPage = SETTINGS_HOME;
static int g_settingsSection = 0;
static char g_settingsSearch[128] = {};

static void OpenSettingsPage(SettingsPageId page, int section = 0)
{
    g_listeningFor = 0;
    g_settingsPage = page;
    g_settingsSection = section;
    g_settingsSearch[0] = '\0';
}

// Original vector glyphs on a 24-unit grid, shared across DPI levels.
static void DrawSettingsIcon(ImDrawList* dl, ImVec2 pos, float size, int page, bool brand = false)
{
    const float u = size / 24.0f;
    const auto pt = [&](float x, float y) { return ImVec2(pos.x + x*u, pos.y + y*u); };
    constexpr ImU32 white = IM_COL32_WHITE;
    const auto line = [&](float x, float y, float a, float b) {
        dl->AddLine(pt(x,y), pt(a,b), white, 1.65f*u);
    };
    const auto box = [&](float x, float y, float a, float b) {
        dl->AddRect(pt(x,y), pt(a,b), white, 1.4f*u, 0, 1.45f*u);
    };
    constexpr ImU32 fills[] = {
        IM_COL32(12,129,244,255), IM_COL32(39,167,110,255),
        IM_COL32(128,92,218,255), IM_COL32(25,148,202,255),
        IM_COL32(44,139,219,255), IM_COL32(232,72,89,255),
        IM_COL32(21,157,133,255), IM_COL32(88,98,219,255),
        IM_COL32(113,120,136,255), IM_COL32(224,123,33,255)
    };
    static_assert(ARRAYSIZE(fills) == SettingsExperience::Pages.size());
    dl->AddRectFilled(pos, pt(24,24), brand ? IM_COL32(10,132,255,255) : fills[page], 6*u);
    switch (page) {
    case SETTINGS_HOME:
        for (int i = 0; i < 4; ++i) {
            const float x = (i % 2 != 0) ? 13.0f : 5.0f, y = i < 2 ? 5.0f : 13.0f;
            dl->AddRectFilled(pt(x,y), pt(x+6,y+6), white, 1.6f*u);
        }
        break;
    case SETTINGS_MONITOR:
        {
            const ImVec2 pulse[] = {pt(4,13), pt(8,13), pt(11,6), pt(14,18), pt(16,11), pt(20,11)};
            dl->AddPolyline(pulse, ARRAYSIZE(pulse), white, 0, 1.6f*u);
        }
        break;
    case SETTINGS_OVERLAY:
        box(4,5,20,19); line(4,10,20,10); line(10,10,10,19);
        break;
    case SETTINGS_GAME:
        box(4,6,20,18); line(7,12,11,12); line(9,10,9,14);
        dl->AddCircleFilled(pt(15,13), u, white);
        dl->AddCircleFilled(pt(17,10.5f), u, white);
        break;
    case SETTINGS_DESKTOP:
        box(4,5,20,16); line(12,16,12,19); line(8,19,16,19);
        break;
    case SETTINGS_CONTROL:
        line(5,8,19,8); line(5,16,19,16);
        dl->AddCircleFilled(pt(9,8), 2.6f*u, white);
        dl->AddCircleFilled(pt(15,16), 2.6f*u, white);
        break;
    case SETTINGS_HARDWARE:
        box(6,6,18,18); box(10,10,14,14);
        for (float i : {8.0f,12.0f,16.0f}) {
            line(i,4,i,6); line(i,18,i,20); line(4,i,6,i); line(18,i,20,i);
        }
        break;
    case SETTINGS_ALERTS:
        dl->AddCircleFilled(pt(12,10), 5.3f*u, white);
        dl->AddQuadFilled(pt(6.7f,10),pt(17.3f,10),pt(19,16),pt(5,16),white);
        line(5,16,19,16); line(11,19,13,19);
        break;
    case SETTINGS_POWER:
        dl->AddQuadFilled(pt(13,3), pt(5,14), pt(12,14), pt(14,3), white);
        dl->AddTriangleFilled(pt(12,10), pt(19,10), pt(10,21), white);
        break;
    case SETTINGS_GAME_REPORT:
        for (float x : {5.0f,10.5f,16.0f})
            dl->AddRectFilled(pt(x, x < 10 ? 13.0f : (x < 15 ? 5.0f : 9.0f)),
                              pt(x+3.5f,19), white, u);
        break;
    }
}

static bool DrawSettingsNavItem(const char* label, const char* hint, int page, float height)
{
    ImGui::PushID(page);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const bool pressed = ImGui::InvisibleButton("##nav", ImVec2(width, height),
                                                ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();
    const bool selected = g_settingsPage == page;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float d = g_dpiScale;
    const ImVec2 end(pos.x + width, pos.y + height);
    if (selected || hovered)
        dl->AddRectFilled(pos, end, ImGui::GetColorU32(ImGui::IsItemActive()
            ? SettingsUi::Rgb(0x0054AA) : selected ? SettingsUi::Action() : SettingsUi::Surface2()), 9*d);
    if (focused)
        dl->AddRect(pos, end, ImGui::GetColorU32(SettingsUi::Accent()), 9*d);
    DrawSettingsIcon(dl, ImVec2(pos.x + 8*d, pos.y + height/2 - 11*d), 22*d, page);
    dl->AddText(ImVec2(pos.x + 40*d, pos.y + (height - ImGui::GetFontSize()) * 0.5f),
                selected ? IM_COL32_WHITE : ImGui::GetColorU32(SettingsUi::TextColor()), label);
    if (hovered)
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal) && hint && hint[0]) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(label);
        SettingsUi::Muted("%s", hint);
        ImGui::EndTooltip();
    }

    ImGui::PopID();
    return pressed;
}

static const char* CurrentLayoutName()
{
    switch (g_Config.layoutStyle) {
    case LAYOUT_HORIZONTAL: return "水平紧凑";
    case LAYOUT_STEAM:      return "Steam 风格栏";
    case LAYOUT_GAMEPP:     return "游戏加加风格";
    default:                return "垂直排列";
    }
}

static void DrawSettingsStatusRail()
{
    const bool overlayActive = g_Mode == MODE_OVERLAY && g_OvlVisible;
    const bool sensorsInitialized = g_lhwmInitFinished.load(std::memory_order_acquire);
    const bool sensorsReady = sensorsInitialized && g_lhwmAvailable;
    const bool sensorsStale = g_FeatureContext.hardwareSensorDataStale;
    const bool powerReady = g_FeatureContext.hasEstimatedSystemPower;
    const PowerRecoveryStatus recoveryStatus =
        g_PowerRecoveryStatus.load(std::memory_order_acquire);
    const char* sensorState = sensorsReady ? "在线" : (sensorsInitialized ? "不可用" : "初始化");
    const char* sensorHint = sensorsReady ? "数据可用" :
        (sensorsInitialized ? "可重新扫描传感器" : "等待硬件层");
    if (recoveryStatus == PowerRecoveryStatus::Recovering) {
        sensorState = "正在恢复";
        sensorHint = "等待新传感器快照";
    } else if (recoveryStatus == PowerRecoveryStatus::Recovered) {
        sensorState = "监测已恢复";
        sensorHint = "硬件数据已刷新";
    } else if (recoveryStatus == PowerRecoveryStatus::Failed) {
        sensorState = "恢复超时";
        sensorHint = "请在托盘重新扫描";
    } else if (sensorsStale) {
        sensorState = "数据延迟";
        sensorHint = "可在托盘重新扫描";
    }

    char powerValue[32] = "N/A";
    if (powerReady) {
        snprintf(powerValue, sizeof(powerValue), "%s%.0f W",
                 g_FeatureContext.systemPowerEstimated ? "≈" : "",
                 g_FeatureContext.estimatedSystemPowerW);
    }

    const float available = ImGui::GetContentRegionAvail().x;
    const int columns = available > 640.0f * g_dpiScale ? 4 :
                        (available > 320.0f * g_dpiScale ? 2 : 1);
    const float d = g_dpiScale;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12*d, 8*d));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(14*d, 5*d));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, SettingsUi::Surface1());
    ImGui::PushStyleColor(ImGuiCol_Border, SettingsUi::Hairline());
    ImGui::BeginChild("##status_strip", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding |
                          ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const auto drawCell = [d](const char* label, const char* value,
                              const char* detail, const ImVec4& color) {
        ImGui::PushFont(nullptr, 16*d);
        SettingsUi::Muted("%s", label);
        ImGui::PopFont();
        ImGui::PushFont(nullptr, 21*d);
        ImGui::TextColored(color, "%s", value);
        ImGui::PopFont();
        if (detail && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", detail);
    };

    if (ImGui::BeginTable("##status_rail", columns,
                          ImGuiTableFlags_SizingStretchSame |
                              ImGuiTableFlags_BordersInnerV |
                              (columns < 4 ? ImGuiTableFlags_BordersInnerH : 0))) {
        ImGui::TableNextColumn();
        drawCell("覆盖层",
                 overlayActive ? "运行中" :
                     (g_Mode == MODE_CONFIG ? "待启动" : "已隐藏"),
                 nullptr,
                 overlayActive ? SettingsUi::Success() : SettingsUi::Warning());

        ImGui::TableNextColumn();
        drawCell("传感器", sensorState, sensorHint,
                 sensorsReady && !sensorsStale &&
                         (recoveryStatus == PowerRecoveryStatus::Idle ||
                          recoveryStatus == PowerRecoveryStatus::Recovered)
                     ? SettingsUi::Success()
                     : SettingsUi::Warning());

        ImGui::TableNextColumn();
        drawCell("整机功耗", powerValue,
                 powerReady ? "自动融合" : "暂无来源",
                 powerReady ? SettingsUi::TextColor() : SettingsUi::MutedColor());

        ImGui::TableNextColumn();
        drawCell("当前布局", CurrentLayoutName(), nullptr, SettingsUi::TextColor());
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    ImGui::Spacing();
}

static void DrawSettingsMeter(const char* title, const char* detail, float percent,
                              bool available, ImVec4 tint)
{
    const float d = g_dpiScale;
    const bool valid = available && std::isfinite(percent) && percent >= 0.0f && percent <= 100.0f;
    char value[24] = "N/A";
    if (valid)
        snprintf(value, sizeof(value), "%.0f%%", percent);
    const float right = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(value).x;
    ImGui::TextUnformatted(title);
    if (right > ImGui::GetItemRectSize().x + 8*d)
        ImGui::SameLine(ImGui::GetCursorStartPos().x + right);
    ImGui::TextColored(valid ? SettingsUi::TextColor() : SettingsUi::MutedColor(), "%s", value);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, h = 6*d;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x+w, pos.y+h), ImGui::GetColorU32(SettingsUi::Rgb(0x46464C)), h/2);
    if (valid && percent > 0.0f)
        dl->AddRectFilled(pos, ImVec2(pos.x + w*percent/100.0f, pos.y+h), ImGui::GetColorU32(tint), h/2);
    ImGui::Dummy(ImVec2(w, h));
    if (detail && detail[0]) {
        ImGui::PushFont(nullptr, 16*d);
        SettingsUi::ElidedText(detail, SettingsUi::MutedColor());
        ImGui::PopFont();
    }
}

static void DrawSettingsHome(bool& changed)
{
    DrawSettingsStatusRail();
    const std::string gpuNameSnapshot = GetGpuNameSnapshot();
    const float d = g_dpiScale;
    const bool wide = ImGui::GetContentRegionAvail().x > 700.0f*d;
    if (!ImGui::BeginTable("##home_grid", wide ? 2 : 1, ImGuiTableFlags_SizingStretchSame))
        return;
    ImGui::TableNextColumn();
    if (SettingsUi::BeginCard("##home_hardware", "硬件负载")) {
        DrawSettingsMeter("CPU 使用率", g_cpuName, g_FeatureContext.cpuUsage,
                          g_Mode == MODE_OVERLAY, SettingsUi::Accent());
        ImGui::Spacing();
        DrawSettingsMeter("GPU 使用率", gpuNameSnapshot.c_str(), g_FeatureContext.gpuUsage,
                          g_FeatureContext.hasGpuUsage, SettingsUi::Violet());
        ImGui::Spacing();
        if (ImGui::Button("查看硬件与诊断", ImVec2(-1, 32*d)))
            OpenSettingsPage(SETTINGS_HARDWARE);
    }
    SettingsUi::EndCard();
    if (SettingsUi::BeginCard("##home_power", "整机功耗")) {
        if (g_FeatureContext.hasEstimatedSystemPower) {
            const char* source = g_FeatureContext.automaticSystemPowerSource;
            DrawSettingsMeter("数据质量", source[0] ? source : "自动来源",
                              static_cast<float>(g_FeatureContext.systemPowerEstimateConfidence),
                              true, SettingsUi::Success());
        } else {
            SettingsUi::MutedWrapped("暂无整机功耗数据，请检查功耗来源和传感器状态。");
        }
        ImGui::Spacing();
        if (ImGui::Button("查看实时功耗", ImVec2(-1, 32*d)))
            OpenSettingsPage(SETTINGS_POWER, 1);
    }
    SettingsUi::EndCard();

    ImGui::TableNextColumn();
    if (SettingsUi::BeginCard("##home_quick", "常用开关")) {
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 4*d));
        changed |= SettingsUi::CheckboxRow("显示 FPS", &g_Config.showFPS);
        changed |= SettingsUi::CheckboxRow("显示本地时间", &g_Config.showTime);
        changed |= SettingsUi::CheckboxRow("显示下载速度", &g_Config.showNetworkDownload);
        changed |= SettingsUi::CheckboxRow("显示上传速度", &g_Config.showNetworkUpload);
        ImGui::PopStyleVar();
        ImGui::Spacing();
        if (ImGui::Button("选择监控指标", ImVec2(-1, 32*d)))
            OpenSettingsPage(SETTINGS_MONITOR);
    }
    SettingsUi::EndCard();
    if (SettingsUi::BeginCard("##home_profile", "显示设置")) {
        if (ImGui::BeginTable("##display_summary", 3, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn();
            SettingsUi::Muted("缩放");
            ImGui::Text("%d%%", g_Config.overlayScale);
            ImGui::TableNextColumn();
            SettingsUi::Muted("刷新间隔");
            ImGui::Text("%d ms", g_Config.refreshMs);
            ImGui::TableNextColumn();
            SettingsUi::Muted("温度单位");
            ImGui::TextUnformatted(g_Config.useFahrenheit ? "华氏度" : "摄氏度");
            ImGui::EndTable();
        }
        ImGui::Spacing();
        if (ImGui::Button("调整外观与布局", ImVec2(-1, 32*d)))
            OpenSettingsPage(SETTINGS_OVERLAY);
    }
    SettingsUi::EndCard();
    ImGui::EndTable();
}

static void DrawSettingsMonitor(bool& changed)
{
    const bool wide = ImGui::GetContentRegionAvail().x > 720.0f * g_dpiScale;
    if (ImGui::BeginTable("##monitor_grid", wide ? 2 : 1,
                          ImGuiTableFlags_SizingStretchSame)) {
        const auto frameRate = [&] {
            if (SettingsUi::BeginCard("##basic_metrics", "帧率", "FPS 与颜色阈值")) {
                changed |= SettingsUi::CheckboxRow("FPS 计数器", &g_Config.showFPS);
                if (g_Config.showFPS) {
                    changed |= SettingsUi::CheckboxRow("使用最近 60 秒平均 FPS", &g_Config.useAverageFPS);
                    changed |= SettingsUi::CheckboxRow("自定义 FPS 颜色阈值", &g_Config.customFpsColors);
                    ImGui::BeginDisabled(!g_Config.customFpsColors);
                    changed |= SettingsUi::SliderIntRow("红色上限", "##fps_warning_threshold",
                                                &g_Config.fpsWarningThreshold,
                                                15, g_Config.fpsGoodThreshold - 1, "%d FPS");
                    changed |= SettingsUi::SliderIntRow("绿色起点", "##fps_good_threshold",
                                                &g_Config.fpsGoodThreshold,
                                                g_Config.fpsWarningThreshold + 1, 240, "%d FPS");
                    ImGui::EndDisabled();
                }
            }
            SettingsUi::EndCard();
        };
        const auto clock = [&] {
            if (SettingsUi::BeginCard("##clock_metrics", "进程与时间")) {
                changed |= SettingsUi::CheckboxRow("进程名称", &g_Config.showProcessName);
                changed |= SettingsUi::CheckboxRow("本地时间", &g_Config.showTime);
                if (g_Config.showTime) {
                    changed |= SettingsUi::CheckboxRow("显示秒数", &g_Config.timeShowSeconds);
                    const char* timeFormats[] = { "24 小时制", "12 小时制" };
                    SettingsUi::Muted("时间格式");
                    ImGui::SetNextItemWidth(-1.0f);
                    changed |= ImGui::Combo("##time_format", &g_Config.timeFormat, timeFormats, 2);
                }
            }
            SettingsUi::EndCard();
        };
        const auto cpu = [&] {
            if (SettingsUi::BeginCard("##cpu_metrics", "处理器", "CPU")) {
                changed |= SettingsUi::CheckboxRow("使用率##cpu", &g_Config.showCpuUsage);
                changed |= SettingsUi::CheckboxRow("温度##cpu", &g_Config.showCpuTemp);
                changed |= SettingsUi::CheckboxRow("功耗##cpu", &g_Config.showCpuPower);
                changed |= SettingsUi::CheckboxRow("CPU 风扇", &g_Config.showCpuFan);
                changed |= SettingsUi::CheckboxRow("系统风扇", &g_Config.showSystemFan);
                changed |= SettingsUi::CheckboxRow("核心频率##cpu", &g_Config.showCpuFreq);
            }
            SettingsUi::EndCard();
        };
        const auto gpu = [&] {
            if (SettingsUi::BeginCard("##gpu_metrics", "显卡", "GPU 与显存")) {
                changed |= SettingsUi::CheckboxRow("使用率##gpu", &g_Config.showGpuUsage);
                changed |= SettingsUi::CheckboxRow("温度##gpu", &g_Config.showGpuTemp);
                changed |= SettingsUi::CheckboxRow("功耗##gpu", &g_Config.showGpuPower);
                changed |= SettingsUi::CheckboxRow("GPU 风扇", &g_Config.showGpuFan);
                changed |= SettingsUi::CheckboxRow("核心频率##gpu", &g_Config.showGpuCoreFreq);
                changed |= SettingsUi::CheckboxRow("显存百分比", &g_Config.showVRAMPercent);
                changed |= SettingsUi::CheckboxRow("显存已用 / 总量", &g_Config.showVRAMUsage);
                changed |= SettingsUi::CheckboxRow("显存温度", &g_Config.showGpuMemTemp);
            }
            SettingsUi::EndCard();
        };
        const auto memory = [&] {
            if (SettingsUi::BeginCard("##memory_metrics", "内存与存储", "容量、占用和温度")) {
                changed |= SettingsUi::CheckboxRow("内存百分比", &g_Config.showRAMPercent);
                changed |= SettingsUi::CheckboxRow("内存已用 / 总量", &g_Config.showRAMUsage);
                changed |= SettingsUi::CheckboxRow("硬盘温度", &g_Config.showDiskTemp);
                changed |= SettingsUi::CheckboxRow("内存条温度", &g_Config.showMemoryTemp);
            }
            SettingsUi::EndCard();
        };
        const auto network = [&] {
            if (SettingsUi::BeginCard("##network_metrics", "网络", "下载与上传独立控制")) {
                changed |= SettingsUi::CheckboxRow("下载速度", &g_Config.showNetworkDownload);
                changed |= SettingsUi::CheckboxRow("上传速度", &g_Config.showNetworkUpload);
            }
            SettingsUi::EndCard();
        };
        ImGui::TableNextColumn();
        frameRate();
        if (wide) {
            cpu();
            network();
            ImGui::TableNextColumn();
            clock();
            gpu();
            memory();
        } else {
            clock();
            cpu();
            gpu();
            memory();
            network();
        }
        ImGui::EndTable();
    }
}

static bool SettingsChoice(const char* label, int* value, int option)
{
    const bool selected = *value == option;
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, SettingsUi::Action());
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SettingsUi::Rgb(0x0071E3));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SettingsUi::Rgb(0x0054AA));
    }
    const bool pressed = ImGui::Button(label, ImVec2(-1, 32*g_dpiScale));
    if (selected) {
        ImGui::PopStyleColor(3);
        const ImVec2 p = ImGui::GetItemRectMin(), size = ImGui::GetItemRectSize();
        const float d = g_dpiScale;
        if (size.x > ImGui::CalcTextSize(label).x + 54*d) {
            const float x = p.x + size.x - 15*d, y = p.y + size.y/2;
            const ImVec2 tick[] = {{x-5*d,y}, {x-2*d,y+3*d}, {x+5*d,y-4*d}};
            ImGui::GetWindowDrawList()->AddPolyline(tick, 3, IM_COL32_WHITE, 0, 1.6f*d);
        }
    }
    if (pressed)
        *value = option;
    return pressed && !selected;
}

static void DrawSettingsOverlay(bool& changed)
{
    const bool wide = ImGui::GetContentRegionAvail().x > 720.0f * g_dpiScale;
    if (ImGui::BeginTable("##overlay_grid", wide ? 2 : 1,
                          ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        if (SettingsUi::BeginCard("##layout_style", "监控样式")) {
            const int columns = ImGui::GetContentRegionAvail().x > 292*g_dpiScale ? 2 : 1;
            if (ImGui::BeginTable("##layouts", columns, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();
                changed |= SettingsChoice("垂直排列", &g_Config.layoutStyle, LAYOUT_VERTICAL);
                ImGui::TableNextColumn();
                changed |= SettingsChoice("水平紧凑", &g_Config.layoutStyle, LAYOUT_HORIZONTAL);
                ImGui::TableNextColumn();
                changed |= SettingsChoice("Steam 风格栏", &g_Config.layoutStyle, LAYOUT_STEAM);
                ImGui::TableNextColumn();
                changed |= SettingsChoice("游戏加加风格", &g_Config.layoutStyle, LAYOUT_GAMEPP);
                ImGui::EndTable();
            }
        }
        SettingsUi::EndCard();

        if (SettingsUi::BeginCard("##position", "位置与单位")) {
            int prevPos = g_Config.position;
            if (ImGui::BeginTable("##position_grid", 3, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn(); changed |= SettingsChoice("左上", &g_Config.position, POS_TOP_LEFT);
                ImGui::TableNextColumn(); changed |= SettingsChoice("上中", &g_Config.position, POS_TOP_CENTER);
                ImGui::TableNextColumn(); changed |= SettingsChoice("右上", &g_Config.position, POS_TOP_RIGHT);
                ImGui::TableNextColumn(); changed |= SettingsChoice("左下", &g_Config.position, POS_BOTTOM_LEFT);
                ImGui::TableNextColumn(); changed |= SettingsChoice("下中", &g_Config.position, POS_BOTTOM_CENTER);
                ImGui::TableNextColumn(); changed |= SettingsChoice("右下", &g_Config.position, POS_BOTTOM_RIGHT);
                ImGui::EndTable();
            }
            if (g_Config.position != prevPos) {
                g_Config.customX = -1.0f;
                g_Config.customY = -1.0f;
                g_overlayForceCornerSnap = true;
            }
            if (ImGui::Button("重置拖动位置", ImVec2(-1.0f, 0.0f))) {
                g_Config.customX = -1.0f;
                g_Config.customY = -1.0f;
                g_overlayForceCornerSnap = true;
                changed = true;
            }
            int tempUnit = g_Config.useFahrenheit ? 1 : 0;
            if (ImGui::BeginTable("##temperature_units", 2, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();
                changed |= SettingsChoice("摄氏度", &tempUnit, 0);
                ImGui::TableNextColumn();
                changed |= SettingsChoice("华氏度", &tempUnit, 1);
                ImGui::EndTable();
                g_Config.useFahrenheit = tempUnit == 1;
            }
        }
        SettingsUi::EndCard();

        if (g_Config.layoutStyle == LAYOUT_GAMEPP) {
            if (SettingsUi::BeginCard("##gamepp_options", "游戏加加布局",
                                      "保留原横向分段与指标顺序")) {
                const char* presets[] = { "480", "720", "1080", "2K", "4K" };
                SettingsUi::Muted("字体预设");
                ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(3*g_dpiScale, 4*g_dpiScale));
                if (ImGui::BeginTable("##presets", 5, ImGuiTableFlags_SizingStretchSame)) {
                    for (int i = 0; i < 5; ++i) {
                        ImGui::TableNextColumn();
                        changed |= SettingsChoice(presets[i], &g_Config.gameppFontPreset, i);
                    }
                    ImGui::EndTable();
                }
                ImGui::PopStyleVar();
            }
            SettingsUi::EndCard();
        }
        ImGui::TableNextColumn();
        if (SettingsUi::BeginCard("##appearance", "显示效果")) {
            if (SettingsUi::BeginControlRow("数值配色")) {
                if (ImGui::BeginCombo("##overlay_color_scheme",
                                     SettingsUi::OverlaySchemeName(g_Config.overlayColorScheme),
                                     ImGuiComboFlags_HeightLarge)) {
                    for (int group = 0; group < 2; ++group) {
                        ImGui::TextDisabled("%s", group == 0 ? "个性配色" : "经典配色");
                        const int begin = group == 0 ? SettingsUi::FirstSignatureOverlayScheme : 0;
                        const int end = group == 0 ? SettingsUi::OverlaySchemeCount :
                                                    SettingsUi::FirstSignatureOverlayScheme;
                        for (int scheme = begin; scheme < end; ++scheme) {
                            const bool selected = g_Config.overlayColorScheme == scheme;
                            if (ImGui::Selectable(SettingsUi::OverlaySchemeName(scheme), selected)) {
                                g_Config.overlayColorScheme = scheme;
                                changed = true;
                            }
                            if (selected && scheme >= SettingsUi::FirstSignatureOverlayScheme)
                                ImGui::SetItemDefaultFocus();
                        }
                        if (group == 0) ImGui::Separator();
                    }
                    ImGui::EndCombo();
                }
                SettingsUi::EndControlRow();
            }
            const auto palette = SettingsUi::OverlayColors(g_Config.overlayColorScheme);
            SettingsUi::MutedWrapped(SettingsUi::OverlaySchemeDescription(g_Config.overlayColorScheme));
            ImGui::TextUnformatted("配色预览（示例）");
            SettingsUi::DrawOverlaySchemePreview(g_Config.overlayColorScheme, g_dpiScale);
            const float legendWidth = 17.0f * g_dpiScale + ImGui::CalcTextSize("危险").x +
                                      2.0f * ImGui::GetStyle().CellPadding.x;
            const int legendColumns = std::clamp(
                static_cast<int>(ImGui::GetContentRegionAvail().x / legendWidth), 1, 5);
            if (ImGui::BeginTable("##overlay_color_preview", legendColumns,
                                  ImGuiTableFlags_SizingStretchSame)) {
                const ImVec4 colors[] = {
                    palette.normal, palette.warning, palette.critical, palette.power, palette.network
                };
                const char* labels[] = {"正常", "升高", "危险", "功耗", "网络"};
                for (int i = 0; i < 5; ++i) {
                    ImGui::TableNextColumn();
                    ImGui::ColorButton(labels[i], colors[i],
                                       ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                                       ImVec2(12.0f * g_dpiScale, 12.0f * g_dpiScale));
                    ImGui::SameLine(0.0f, 5.0f * g_dpiScale);
                    ImGui::TextColored(colors[i], "%s", labels[i]);
                }
                ImGui::EndTable();
            }
            changed |= SettingsUi::SliderIntRow("覆盖层缩放", "##overlay_scale", &g_Config.overlayScale,
                                        50, 200, "%d%%");
            ImGui::Separator();
            changed |= SettingsUi::CheckboxRow("监控条毛玻璃", &g_Config.overlayGlass);
            if (g_Config.overlayGlass) {
                ImGui::BeginDisabled(!GlassBackdrop::allowed || GlassBackdrop::panelFailed);
                changed |= SettingsUi::SliderIntRow("模糊强度", "##overlay_blur_strength",
                                                    &g_Config.overlayBlurStrength, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndDisabled();
                changed |= SettingsUi::SliderIntRow("背景透明度", "##overlay_transparency",
                                                    &g_Config.overlayTransparency, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
                if (!GlassBackdrop::allowed || GlassBackdrop::panelFailed)
                    SettingsUi::MutedWrapped("系统模糊不可用，仍可调节背景透明度。");
                else if (g_Config.overlayTransparency == 0)
                    SettingsUi::MutedWrapped("背景已完全不透明。提高透明度即可看到模糊效果。");
                else
                    SettingsUi::MutedWrapped("强度越高，背景越模糊。透明度越高，底色越淡。文字保持清晰。");
            } else {
                changed |= SettingsUi::SliderIntRow("背景不透明度", "##overlay_opacity",
                                                    &g_Config.opacity, 30, 100, "%d%%");
            }
            ImGui::Separator();
            changed |= SettingsUi::CheckboxRow("设置窗口毛玻璃", &g_Config.settingsGlass);
            if (g_Config.settingsGlass && !GlassBackdrop::allowed)
                SettingsUi::MutedWrapped("系统透明效果不可用，设置窗口已保留原背景。");
            changed |= SettingsUi::SliderIntRow("刷新时间", "##overlay_refresh", &g_Config.refreshMs,
                                        250, 5000, "%d ms");
            changed |= SettingsUi::CheckboxRow("拖动时吸附屏幕边缘", &g_Config.monitorSnap);
        }
        SettingsUi::EndCard();

        ImGui::EndTable();
    }
}

static void DrawGameExclusions(bool& changed)
{
    if (SettingsUi::BeginCard(
            "##game_recognition_exclusions", "排除应用",
            "按 EXE 文件名匹配，可随时添加或移除")) {
        SettingsUi::MutedWrapped(
            "列表中的应用不会被当作游戏，也不会成为 FPS 目标或生成游戏报告。"
            "适合排除补帧工具、桌面渲染工具和被误识别的普通应用。");

        static char appInput[GAME_EXCLUSION_ITEM_MAX] = {};
        static char actionMessage[320] = {};
        const float addWidth = ImGui::CalcTextSize("添加").x +
                               ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::SetNextItemWidth((std::max)(
            160.0f * g_dpiScale,
            ImGui::GetContentRegionAvail().x - addWidth -
                ImGui::GetStyle().ItemSpacing.x));
        const bool submit = ImGui::InputTextWithHint(
            "##excluded_app_input", "例如：LosslessScaling.exe 或完整路径",
            appInput, sizeof(appInput), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("添加") || submit) {
            if (AddUserExcludedGameApp(appInput, actionMessage,
                                       sizeof(actionMessage))) {
                appInput[0] = '\0';
                changed = true;
            }
        }

        const char* detectedTarget = g_targetProcessName[0]
            ? g_targetProcessName
            : (g_RecentGameExe[0] ? g_RecentGameExe : nullptr);
        if (detectedTarget)
            SettingsUi::MutedWrapped("当前 / 最近识别目标：%s", detectedTarget);
        ImGui::BeginDisabled(detectedTarget == nullptr);
        if (ImGui::Button("添加当前 / 最近识别目标", ImVec2(-1.0f, 0.0f))) {
            if (AddUserExcludedGameApp(detectedTarget, actionMessage,
                                       sizeof(actionMessage))) {
                changed = true;
            }
        }
        ImGui::EndDisabled();

        const std::vector<std::string> apps = GetUserExcludedGameApps();
        ImGui::Separator();
        if (apps.empty()) {
            SettingsUi::Muted("当前没有排除应用");
        } else if (ImGui::BeginTable(
                       "##game_exclusion_list", 2,
                       ImGuiTableFlags_SizingStretchProp |
                           ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("应用", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("操作", ImGuiTableColumnFlags_WidthFixed,
                                    72.0f * g_dpiScale);
            for (size_t i = 0; i < apps.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(apps[i].c_str());
                ImGui::TableSetColumnIndex(1);
                if (ImGui::SmallButton("移除")) {
                    if (RemoveUserExcludedGameApp(i, actionMessage,
                                                  sizeof(actionMessage))) {
                        changed = true;
                    }
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (actionMessage[0])
            SettingsUi::MutedWrapped("%s", actionMessage);
    }
    SettingsUi::EndCard();
}

static void DrawSettingsControl(bool& changed)
{
    if (SettingsUi::BeginCard("##startup", "启动行为")) {
        changed |= DrawWindowsStartupToggle();
        changed |= SettingsUi::CheckboxRow("启动时显示覆盖层", &g_Config.autoStart);
        SettingsUi::Muted("系统自启动与程序启动后的显示模式相互独立。");
    }
    SettingsUi::EndCard();

    if (SettingsUi::BeginCard("##hotkeys", "快捷键", "按 ESC 可取消录制")) {
        const auto keyRow = [](const char* label, int key, int id) {
            const bool recording = g_listeningFor == id;
            const float d = g_dpiScale;
            ImGui::PushID(id);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::SameLine(ImGui::GetCursorStartPos().x + w - 200*d);
            ImGui::TextColored(recording ? SettingsUi::Warning() : SettingsUi::TextColor(),
                               "%s", recording ? "请按任意键" : GetKeyName(key));
            ImGui::SameLine(ImGui::GetCursorStartPos().x + w - 76*d);
            if (ImGui::Button(recording ? "取消" : "更改", ImVec2(76*d, 0)))
                g_listeningFor = recording ? 0 : id;
            ImGui::PopID();
        };
        keyRow("显示或隐藏覆盖层", g_Config.toggleKey, 1);
        keyRow("切换布局", g_Config.layoutSwitchKey, 3);
        keyRow("退出程序", g_Config.exitKey, 2);
    }
    SettingsUi::EndCard();
}

static void DrawSettingsDesktop(bool& changed)
{
    if (SettingsUi::BeginCard("##desktop_only", "自动隐藏", "选择一种规则")) {
        int mode = !g_Config.desktopOnlyMode ? 0 :
            (g_Config.videoFullscreenDetectionEnabled ? 1 : 2);
        const int previous = mode;
        if (ImGui::BeginTable("##visibility_modes", 3, ImGuiTableFlags_SizingStretchSame)) {
            ImGui::TableNextColumn(); SettingsChoice("不自动隐藏", &mode, 0);
            ImGui::TableNextColumn(); SettingsChoice("仅全屏视频", &mode, 1);
            ImGui::TableNextColumn(); SettingsChoice("最大化或全屏", &mode, 2);
            ImGui::EndTable();
        }
        if (mode != previous) {
            g_Config.desktopOnlyMode = mode != 0;
            if (mode != 0)
                g_Config.videoFullscreenDetectionEnabled = mode == 1;
            changed = true;
        }
        if (mode == 1) {
            SettingsUi::MutedWrapped("仅在前台全屏播放视频时隐藏。退出全屏、切换应用或检测到暂停后恢复显示。");
            SettingsUi::MutedWrapped("普通最大化、窗口播放和游戏保持显示。无法确认播放状态时保持显示。");
        } else if (mode == 2) {
            SettingsUi::MutedWrapped("普通应用最大化或全屏时隐藏，返回桌面或进入游戏后恢复显示。");
        } else {
            SettingsUi::MutedWrapped("切换应用、播放视频或进入全屏时，监控条保持当前显示状态。");
        }
        ImGui::Separator();
        ImGui::Spacing();
        if (!g_OvlVisible) {
            SettingsUi::Status("当前状态：", "已手动隐藏", false);
        } else if (!g_Config.desktopOnlyMode) {
            SettingsUi::Status("当前状态：", "自动隐藏已关闭", true);
        } else if (g_DesktopVisibilityState == DESKTOP_VISIBILITY_GAME) {
            SettingsUi::Status("当前状态：", "已识别游戏，监测保持显示", true);
        } else if (g_DesktopVisibilityState == DESKTOP_VISIBILITY_EVALUATING) {
            SettingsUi::Status("当前状态：", "正在识别前台程序，监测暂时保持显示", true);
        } else if (g_DesktopVisibilityState == DESKTOP_VISIBILITY_APP_HIDDEN) {
            SettingsUi::Status("当前状态：", "普通应用占满屏幕，监测已临时隐藏", false);
        } else if (g_DesktopVisibilityState == DESKTOP_VISIBILITY_VIDEO_HIDDEN) {
            SettingsUi::Status("当前状态：", "视频全屏播放，监测已临时隐藏", false);
        } else {
            SettingsUi::Status("当前状态：", "监控条显示中", true);
        }
        if (g_DesktopForegroundExe[0])
            ImGui::TextWrapped("前台程序：%s", g_DesktopForegroundExe);
    }
    SettingsUi::EndCard();

    SettingsUi::MutedWrapped("自动隐藏保留你的手动显隐选择。托盘菜单可快速开关当前规则。");
}

static void DrawSettingsHardware(bool& changed)
{
    const bool sensorsReady =
        g_lhwmInitFinished.load(std::memory_order_acquire) &&
        g_lhwmAvailable.load(std::memory_order_acquire);
    std::string gpuNameSnapshot;
    std::vector<GpuInfo> gpuSnapshot;
    std::vector<std::pair<std::string, std::string>> cpuClockOptionsSnapshot;
    int selectedGpuSnapshot = -1;
    {
        std::lock_guard<std::mutex> lock(g_lhwmStateMutex);
        gpuNameSnapshot = g_gpuName;
        selectedGpuSnapshot = g_Config.selectedGpu;
        if (sensorsReady) {
            gpuSnapshot.assign(g_gpuList, g_gpuList + g_gpuCount);
            cpuClockOptionsSnapshot = g_cpuClockOpts;
        }
    }

    if (SettingsUi::BeginCard("##hardware_summary", "硬件信息")) {
        SettingsUi::Status("传感器服务：",
                           sensorsReady ? "正常" : "初始化中或不可用",
                           sensorsReady);
        ImGui::TextWrapped("CPU  %s", g_cpuName);
        ImGui::TextWrapped("GPU  %s", gpuNameSnapshot.c_str());
        if (!gpuSnapshot.empty()) {
            const char* preview =
                (selectedGpuSnapshot >= 0 &&
                 selectedGpuSnapshot < static_cast<int>(gpuSnapshot.size()))
                    ? gpuSnapshot[selectedGpuSnapshot].name : "选择 GPU...";
            SettingsUi::Muted("监控 GPU");
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##monitor_gpu", preview)) {
                for (int i = 0; i < static_cast<int>(gpuSnapshot.size()); ++i) {
                    const bool selected = selectedGpuSnapshot == i;
                    if (ImGui::Selectable(gpuSnapshot[i].name, selected)) {
                        SelectGpu(i);
                        changed = true;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
        }
    }
    SettingsUi::EndCard();

    if (SettingsUi::BeginCard("##frequency_sources", "频率传感器",
                              "选择 CPU 与 GPU 核心时钟数据来源")) {
        if (!g_lhwmInitFinished.load(std::memory_order_acquire)) {
            SettingsUi::Muted("正在初始化 LibreHardwareMonitor...");
        } else if (!g_lhwmAvailable.load(std::memory_order_acquire)) {
            SettingsUi::Status("频率传感器：", "不可用", false);
        } else {
            changed |= SettingsUi::CheckboxRow("显示 CPU 频率", &g_Config.showCpuFreq);
            const char* cpuPreview = "选择 CPU 频率传感器";
            for (const auto& option : cpuClockOptionsSnapshot) {
                if (strcmp(g_Config.cpuFreqPath, option.second.c_str()) == 0) {
                    cpuPreview = option.first.c_str();
                    break;
                }
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##cpu_frequency_source", cpuPreview)) {
                for (const auto& option : cpuClockOptionsSnapshot) {
                    const bool selected =
                        strcmp(g_Config.cpuFreqPath, option.second.c_str()) == 0;
                    if (ImGui::Selectable(option.first.c_str(), selected)) {
                        snprintf(g_Config.cpuFreqPath, sizeof(g_Config.cpuFreqPath),
                                 "%s", option.second.c_str());
                        changed = true;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            changed |= SettingsUi::CheckboxRow("显示 GPU 核心频率", &g_Config.showGpuCoreFreq);
            if (!gpuSnapshot.empty() && selectedGpuSnapshot >= 0 &&
                selectedGpuSnapshot < static_cast<int>(gpuSnapshot.size())) {
                GpuInfo& gpu = gpuSnapshot[selectedGpuSnapshot];
                const char* gpuPreview = "选择 GPU 核心频率传感器";
                for (const auto& option : gpu.coreClockOpts) {
                    if (strcmp(g_Config.gpuCoreFreqPath, option.second.c_str()) == 0) {
                        gpuPreview = option.first.c_str();
                        break;
                    }
                }
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##gpu_frequency_source", gpuPreview)) {
                    for (const auto& option : gpu.coreClockOpts) {
                        const bool selected =
                            strcmp(g_Config.gpuCoreFreqPath, option.second.c_str()) == 0;
                        if (ImGui::Selectable(option.first.c_str(), selected)) {
                            snprintf(g_Config.gpuCoreFreqPath,
                                     sizeof(g_Config.gpuCoreFreqPath),
                                     "%s", option.second.c_str());
                            changed = true;
                        }
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
            } else {
                SettingsUi::Muted("未检测到可选择的 GPU。");
            }
        }
    }
    SettingsUi::EndCard();
}

static void DrawFrameSources(bool& changed)
{
    if (SettingsUi::BeginCard(
            "##frame_telemetry", "实验性帧遥测",
            "选择正式 FPS 来源或运行双源对照")) {
        auto diagnostics = g_frameTelemetry.ReadDiagnostics();
        int selectedMode = std::clamp(g_Config.frameDataSourceMode, 0, 2);
        bool modeChanged = false;
        modeChanged |= ImGui::RadioButton(
            "Legacy ETW（默认）", &selectedMode, 0);
        modeChanged |= ImGui::RadioButton(
            "PresentMon 实验模式", &selectedMode, 1);
        modeChanged |= ImGui::RadioButton(
            "双源影子对照（显示仍用 Legacy）", &selectedMode, 2);
        if (modeChanged) {
            g_Config.frameDataSourceMode = selectedMode;
            const std::filesystem::path moduleDirectory =
                g_executablePathWide.empty()
                    ? std::filesystem::current_path()
                    : std::filesystem::path(g_executablePathWide).parent_path();
            StopEtwSession();
            g_frameTelemetry.ConfigureMode(
                static_cast<fpsoverlay::telemetry::FrameDataSourceMode>(
                    selectedMode),
                moduleDirectory, APP_VERSION);
            g_etwAvailable = StartEtwSession();
            diagnostics = g_frameTelemetry.ReadDiagnostics();
            changed = true;
        }
        const bool legacyHealthy =
            diagnostics.legacy.state ==
                fpsoverlay::telemetry::FrameProviderState::Running ||
            diagnostics.legacy.state ==
                fpsoverlay::telemetry::FrameProviderState::NoData;
        ImGui::TextWrapped(
            "Legacy ETW 保持默认。PresentMon 实验模式只在目标 PID 匹配、"
            "进程运行且帧数据持续健康时驱动 FPS 和报告；哈希错误、启动失败、"
            "超时、异常退出或数据失效会立即回退 Legacy。双源影子对照始终由 "
            "Legacy 驱动显示，并在后台生成有大小上限的诊断记录。"
        );
        const bool activePresentMon =
            diagnostics.activeSource ==
                fpsoverlay::telemetry::FrameSource::PresentMon;
        SettingsUi::Status(
            "当前正式源：",
            activePresentMon ? "PresentMon 实验" : "Legacy ETW",
            !diagnostics.fallbackActive &&
                (activePresentMon ? diagnostics.presentMonHealthy
                                  : legacyHealthy));
        if (diagnostics.fallbackActive) {
            ImGui::TextColored(SettingsUi::Warning(),
                               "已自动回退 Legacy：%s",
                               diagnostics.fallbackReason.c_str());
        } else if (!diagnostics.fallbackReason.empty()) {
            SettingsUi::MutedWrapped("状态：%s",
                                     diagnostics.fallbackReason.c_str());
        }
        if (selectedMode != 0) {
            SettingsUi::Status(
                selectedMode == 2 ? "影子数据源：" : "PresentMon 状态：",
                fpsoverlay::telemetry::ToString(
                    diagnostics.presentMon.state),
                diagnostics.presentMonHealthy);
            if (!diagnostics.presentMon.detail.empty())
                ImGui::TextWrapped("状态说明：%s",
                                   diagnostics.presentMon.detail.c_str());
            ImGui::Text("快照发布：%.3f ms",
                        static_cast<double>(diagnostics.lastSnapshotPublishNs) /
                            1000000.0);
            if (selectedMode == 2) {
                ImGui::Text("对照写入：%.2f MiB，队列丢弃：%llu",
                            static_cast<double>(
                                diagnostics.comparisonBytesWritten) /
                                (1024.0 * 1024.0),
                            static_cast<unsigned long long>(
                                diagnostics.comparisonQueueDrops));
            }
            if (selectedMode == 2 && !diagnostics.comparisonPath.empty() &&
                ImGui::Button("打开帧遥测诊断目录", ImVec2(-1.0f, 0.0f))) {
                const std::filesystem::path directory =
                    diagnostics.comparisonPath.parent_path();
                ShellExecuteW(nullptr, L"open", directory.c_str(),
                              nullptr, nullptr, SW_SHOWNORMAL);
            }
        }
    }
    SettingsUi::EndCard();
}

static void DrawDiagnosticTools()
{
    if (SettingsUi::BeginCard("##hardware_tools", "诊断工具")) {
        if (ImGui::Button("重新扫描传感器", ImVec2(-1.0f, 0.0f)))
            RescanPowerSensors();
        if (ImGui::Button("复制诊断摘要", ImVec2(-1.0f, 0.0f)) &&
            !CopyDiagnosticSummaryToClipboard()) {
            MessageBoxA(g_hwnd, "复制诊断摘要失败。", "FPS Overlay",
                        MB_OK | MB_ICONERROR | MB_TOPMOST);
        }
        if (ImGui::Button("导出诊断包", ImVec2(-1.0f, 0.0f))) {
            std::wstring diagnosticDirectory;
            if (ExportDiagnosticsPackage(diagnosticDirectory))
                ShellExecuteW(nullptr, L"open", diagnosticDirectory.c_str(),
                              nullptr, nullptr, SW_SHOWNORMAL);
            else
                MessageBoxA(g_hwnd, "导出诊断包失败。", "FPS Overlay",
                            MB_OK | MB_ICONERROR | MB_TOPMOST);
        }
        if (ImGui::Button("手动安装 PawnIO", ImVec2(-1.0f, 0.0f))) {
            const bool ok = ExtractAndRunPawnIOSetup();
            MessageBoxW(g_hwnd,
                ok ? L"PawnIO 安装程序已运行完成。若硬件数据仍不可用，请手动重启电脑后再试。"
                   : L"PawnIO 安装程序运行失败。程序仍会继续运行，读不到的数据会显示 N/A。",
                L"FPS Overlay", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING) | MB_TOPMOST);
        }
    }
    SettingsUi::EndCard();
}

static void DrawSettingsPageContent(bool& changed)
{
    const auto& sections = SettingsExperience::Pages[g_settingsPage].sections;
    if (!sections[0].title.empty()) {
        const int count = sections[2].title.empty() ? 2 : 3;
        if (ImGui::BeginTable("##sections", count, ImGuiTableFlags_SizingStretchSame)) {
            for (int i = 0; i < count; ++i) {
                ImGui::TableNextColumn();
                SettingsChoice(sections[i].title.data(), &g_settingsSection, i);
            }
            ImGui::EndTable();
        }
        ImGui::Spacing();
    }
    switch (g_settingsPage) {
    case SETTINGS_MONITOR: DrawSettingsMonitor(changed); break;
    case SETTINGS_OVERLAY: DrawSettingsOverlay(changed); break;
    case SETTINGS_DESKTOP:
        changed |= g_FeatureRegistry.DrawSettings(g_FeatureContext, g_settingsPage, 0);
        DrawSettingsDesktop(changed);
        break;
    case SETTINGS_GAME:
        if (g_settingsSection == 0) {
            DrawGameExclusions(changed);
            break;
        }
        [[fallthrough]];
    case SETTINGS_ALERTS:
    case SETTINGS_POWER:
        changed |= g_FeatureRegistry.DrawSettings(g_FeatureContext, g_settingsPage, g_settingsSection);
        break;
    case SETTINGS_GAME_REPORT:
        changed |= g_FeatureRegistry.DrawGameSessionReportPage(g_FeatureContext);
        break;
    case SETTINGS_CONTROL: DrawSettingsControl(changed); break;
    case SETTINGS_HARDWARE:
        if (g_settingsSection == 2) DrawDiagnosticTools();
        else if (g_settingsSection == 1) DrawFrameSources(changed);
        else DrawSettingsHardware(changed);
        break;
    default: DrawSettingsHome(changed); break;
    }
}

static void DrawSettingsSidebar(bool liveSettings)
{
    const float d = g_dpiScale;
    const bool compact = ImGui::GetIO().DisplaySize.x < 820.0f * d;
    const float sidebarWidth = (compact ? 168.0f : 204.0f) * d;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, GlassBackdrop::settingsActive
        ? ImVec4(0.16f, 0.17f, 0.20f, 0.55f) : SettingsUi::Rgb(0x232326));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12*d, 16*d));
    ImGui::BeginChild("##settings_sidebar", ImVec2(sidebarWidth, 0.0f),
                      ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(2);

    const ImVec2 brand = ImGui::GetCursorScreenPos();
    DrawSettingsIcon(ImGui::GetWindowDrawList(), brand, 36*d, SETTINGS_MONITOR, true);
    ImGui::Dummy(ImVec2(36*d, 36*d));
    ImGui::SameLine(0, 10*d);
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, (compact ? 16.0f : 19.0f)*d);
    ImGui::TextUnformatted("FPS Overlay");
    ImGui::PopFont();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 6*d);
    ImGui::PushFont(nullptr, 14*d);
    SettingsUi::Muted("%s", VER_SHORT_STRING);
    ImGui::PopFont();
    ImGui::EndGroup();
    const bool shortWindow = ImGui::GetIO().DisplaySize.y < 560*d;
    if (!shortWindow)
        ImGui::Spacing();

    if (!liveSettings) {
        const bool sensorsBusy =
            !g_lhwmInitFinished.load(std::memory_order_acquire);
        ImGui::BeginDisabled(sensorsBusy);
        if (SettingsUi::PrimaryButton(
                sensorsBusy ? "传感器初始化中" : "启动 Overlay",
                ImVec2(-1.0f, 36.0f * g_dpiScale))) {
#if !defined(FPSOVERLAY_UI_QA)
            g_Pending = CMD_START_OVERLAY;
#endif
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
    }

    bool submit = false;
    SettingsUi::SearchField("##settings_search", "搜索设置",
                            g_settingsSearch, sizeof(g_settingsSearch), &submit);
    if (!shortWindow)
        ImGui::Spacing();
    const float available = ImGui::GetContentRegionAvail().y - (liveSettings ? 40*d : 0);
    const bool compactRows = available < 380*d;
    const float gap = (compactRows ? 1.0f : 3.0f)*d;
    const float groupHeight = (compactRows ? 5.0f : 21.0f)*d;
    constexpr float pageCount = static_cast<float>(SETTINGS_PAGE_COUNT);
    const float rowHeight = std::clamp(
        (available - 3 * (groupHeight + gap)) / pageCount - gap - 0.6f*d,
        24.0f*d, 40.0f*d);
    const float listHeight = (std::min)(available, pageCount * (rowHeight + gap + 0.6f*d)
                                                  + 3 * (groupHeight + gap));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8*d, gap));
    ImGui::BeginChild("##page_list", ImVec2(0, (std::max)(26*d, listHeight)),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    std::string_view group;
    int chosen = -1;
    int firstMatch = -1;
    for (int page = 0; page < SETTINGS_PAGE_COUNT; ++page) {
        if (!SettingsExperience::PageMatches(page, g_settingsSearch))
            continue;
        const auto& entry = SettingsExperience::Pages[page];
        if (firstMatch < 0 || (submit && SettingsExperience::Contains(entry.title, g_settingsSearch) &&
            !SettingsExperience::Contains(SettingsExperience::Pages[firstMatch].title, g_settingsSearch)))
            firstMatch = page;
        if (entry.group != group) {
            group = entry.group;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            if (compactRows) {
                ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, pos.y+2*d),
                    ImVec2(pos.x+ImGui::GetContentRegionAvail().x, pos.y+2*d),
                    ImGui::GetColorU32(SettingsUi::Hairline()));
            } else {
                ImGui::PushFont(nullptr, 13*d);
                ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x+8*d, pos.y+5*d),
                    ImGui::GetColorU32(SettingsUi::MutedColor()), group.data());
                ImGui::PopFont();
            }
            ImGui::Dummy(ImVec2(1, groupHeight));
        }
        if (DrawSettingsNavItem(entry.title, entry.hint, page, rowHeight))
            chosen = page;
    }
    if (firstMatch < 0)
        SettingsUi::MutedWrapped("未找到设置，试试“温度”或“电池”。");
    else if (submit)
        chosen = firstMatch;
    ImGui::EndChild();
    ImGui::PopStyleVar();
    if (chosen >= 0)
        OpenSettingsPage(static_cast<SettingsPageId>(chosen),
                         SettingsExperience::SearchSection(chosen, g_settingsSearch));

    const bool showState = ImGui::GetContentRegionAvail().y > 72*d;
    const float footerHeight = (liveSettings ? (showState ? 72.0f : 34.0f) : 32.0f) * d;
    if (ImGui::GetContentRegionAvail().y > footerHeight)
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() +
                             ImGui::GetContentRegionAvail().y - footerHeight);
    if (showState) {
        const bool active = g_Mode == MODE_OVERLAY && g_OvlVisible;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(pos.x + 10*d, pos.y + 9*d), 4*d,
            ImGui::GetColorU32(active ? SettingsUi::Success() : SettingsUi::MutedColor()));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 22*d);
        SettingsUi::Muted("%s", active ? "覆盖层已开启" :
            (g_Mode == MODE_CONFIG ? "覆盖层待启动" : "覆盖层已隐藏"));
        ImGui::Spacing();
    }
    if (liveSettings) {
        if (SettingsUi::PrimaryButton("完成", ImVec2(-1.0f, 32*d)))
            RequestCloseLiveSettings();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

static void DrawSettingsStatusBar(bool liveSettings)
{
    const bool sensorsInitialized =
        g_lhwmInitFinished.load(std::memory_order_acquire);
    const bool sensorsAvailable =
        g_lhwmAvailable.load(std::memory_order_relaxed);
    const DWORD targetPid = g_targetPid.load(std::memory_order_relaxed);
    const bool gameActive =
        liveSettings && g_FeatureContext.isInGame && targetPid != 0;

    const char* primary = gameActive
        ? "游戏监测中"
        : (liveSettings ? "等待游戏目标" :
           (sensorsInitialized ? "设置中心" : "传感器初始化中"));
    const ImVec4 primaryColor = gameActive
        ? SettingsUi::Success()
        : (sensorsInitialized ? SettingsUi::Accent() : SettingsUi::Warning());

    char detail[128] = {};
    if (gameActive) {
        if (g_FeatureContext.fps > 0.0f) {
            snprintf(detail, sizeof(detail), "PID %lu  |  %.0f FPS",
                     static_cast<unsigned long>(targetPid),
                     g_FeatureContext.fps);
        } else {
            snprintf(detail, sizeof(detail), "PID %lu  |  FPS 等待采样",
                     static_cast<unsigned long>(targetPid));
        }
    } else if (!sensorsInitialized) {
        snprintf(detail, sizeof(detail), "%s", "正在后台加载硬件传感器");
    } else {
        snprintf(detail, sizeof(detail), "%s",
                 sensorsAvailable ? "硬件传感器已就绪" : "部分硬件指标显示 N/A");
    }

    char build[64] = {};
    snprintf(build, sizeof(build), "%s  |  %d%%",
             VER_SHORT_STRING,
             static_cast<int>(std::lround(g_dpiScale * 100.0f)));

    const auto saveState = SettingsExperience::ConfigSaveState(g_ConfigDirty, g_ConfigSaveFailed);
    const bool canSave = saveState != SettingsExperience::SaveState::Saved;
    const char* saveText = saveState == SettingsExperience::SaveState::Failed
        ? "保存失败" : (canSave ? "待保存" : "已保存");
    const ImVec4 saveColor = saveState == SettingsExperience::SaveState::Failed
        ? SettingsUi::Danger() : (canSave ? SettingsUi::Warning() : SettingsUi::MutedColor());
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float buttonWidth = ImGui::CalcTextSize("立即保存").x +
                              ImGui::GetStyle().FramePadding.x * 2.0f;
    float rightWidth = ImGui::CalcTextSize(saveText).x +
                       ImGui::GetStyle().CellPadding.x * 2.0f;
    if (canSave)
        rightWidth += buttonWidth + gap;
    const float primaryWidth = ImGui::CalcTextSize(primary).x + 20.0f * g_dpiScale;
    const bool showBuild = ImGui::GetContentRegionAvail().x >
        rightWidth + ImGui::CalcTextSize(build).x + primaryWidth + 180.0f * g_dpiScale;
    if (showBuild)
        rightWidth += ImGui::CalcTextSize(build).x + gap;

    ImGui::PushStyleColor(ImGuiCol_ChildBg,
                          SettingsUi::Rgb(0x232326));
    ImGui::PushStyleColor(ImGuiCol_Border,
                          SettingsUi::Hairline());
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(10.0f * g_dpiScale, 4.0f * g_dpiScale));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f * g_dpiScale, 0.0f));
    ImGui::BeginChild("##settings_status_bar",
                      ImVec2(0.0f, SettingsExperience::StatusBarHeight(ImGui::GetFrameHeight(), g_dpiScale)),
                      ImGuiChildFlags_Borders |
                          ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (ImGui::BeginTable("##status_layout", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##status", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##save", ImGuiTableColumnFlags_WidthFixed, rightWidth);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(primaryColor, "%s", primary);
        if (ImGui::GetContentRegionAvail().x > primaryWidth + 110.0f * g_dpiScale) {
            ImGui::SameLine(0.0f, gap);
            SettingsUi::ElidedText(detail, SettingsUi::MutedColor());
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", detail);
        }
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(saveColor, "%s", saveText);
        if (canSave && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
            ImGui::SetTooltip("%s", saveState == SettingsExperience::SaveState::Failed
                ? "配置写入失败，当前修改仍保留。请检查程序目录是否可写后重试。"
                : "修改已应用；关闭设置时会保存，也可立即保存。");
        }
        if (canSave) {
            ImGui::SameLine(0.0f, gap);
#if defined(FPSOVERLAY_UI_QA)
            ImGui::BeginDisabled();
            ImGui::Button("立即保存");
            ImGui::EndDisabled();
#else
            if (ImGui::Button("立即保存"))
                FlushConfigIfDirty(true);
#endif
        }
        if (showBuild) {
            ImGui::SameLine(0.0f, gap);
            ImGui::TextColored(SettingsUi::MutedColor(), "%s", build);
        }
        ImGui::EndTable();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
}

static void DrawSettingsDashboard(bool liveSettings, bool& changed)
{
    if (g_SettingsFont)
        ImGui::PushFont(g_SettingsFont);

    const float statusHeight = SettingsExperience::StatusBarHeight(ImGui::GetFrameHeight(), g_dpiScale);
    ImGui::BeginChild("##settings_workspace",
                      ImVec2(0.0f, -statusHeight),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    DrawSettingsSidebar(liveSettings);
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::PushID(g_settingsPage * 3 + g_settingsSection);
    ImGui::BeginChild("##settings_content", ImVec2(0.0f, 0.0f),
                      ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    ImGui::PushFont(nullptr, 25.0f * g_dpiScale);
    ImGui::TextUnformatted(SettingsExperience::Pages[g_settingsPage].title);
    ImGui::PopFont();
    if (g_settingsPage != SETTINGS_HOME) {
        SettingsUi::MutedWrapped("%s", SettingsExperience::Pages[g_settingsPage].hint);
    } else if (liveSettings) {
        const float buttonWidth = 118.0f * g_dpiScale;
        const float w = ImGui::GetContentRegionAvail().x;
        if (w > buttonWidth + ImGui::GetItemRectSize().x + 12.0f * g_dpiScale)
            ImGui::SameLine(ImGui::GetCursorStartPos().x + w - buttonWidth);
        if (ImGui::Button(g_OvlVisible ? "恢复覆盖层" : "显示覆盖层", ImVec2(buttonWidth, 0))) {
            if (g_OvlVisible)
                QueueOverlayRestore();
            else
                SetOverlayVisibility(true, "settings show");
        }
        if (g_OvlVisible && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("监控条意外消失时，重新初始化显示。");
    }
    ImGui::Spacing();
    DrawSettingsPageContent(changed);
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::EndChild();

    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
    DrawSettingsStatusBar(liveSettings);
    if (g_SettingsFont)
        ImGui::PopFont();
}

static void DrawLiveSettingsPanel()
{
    if (!g_ShowLiveSettings) return;

    bool changed = false;
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(display);

    SettingsUi::PushTheme();
    if (g_SettingsFirstFramePending)
        g_SettingsTrace.settingsBeginStartUs = PerfNowUs();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (GlassBackdrop::Settings(g_LiveSettingsWindow.hwnd, g_Config.settingsGlass))
        ImGui::SetNextWindowBgAlpha(0.81f);
    const bool expanded = ImGui::Begin(
        "##live_settings_dashboard", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (g_SettingsFirstFramePending)
        g_SettingsTrace.settingsBeginEndUs = PerfNowUs();
    if (!expanded) {
        ImGui::End();
        SettingsUi::PopTheme();
        return;
    }

    DrawSettingsDashboard(true, changed);

    if (changed) MarkConfigDirty();
    ImGui::End();
    SettingsUi::PopTheme();
}

class ScopedLiveSettingsContext {
public:
    ScopedLiveSettingsContext()
        : previousContext_(ImGui::GetCurrentContext()),
          previousDpiScale_(g_dpiScale),
          previousSettingsFont_(g_SettingsFont)
    {
        ImGui::SetCurrentContext(g_LiveSettingsWindow.imguiContext);
        g_dpiScale = g_LiveSettingsWindow.dpiScale;
        g_SettingsFont = g_LiveSettingsWindow.font;
    }

    ~ScopedLiveSettingsContext()
    {
        g_SettingsFont = previousSettingsFont_;
        g_dpiScale = previousDpiScale_;
        ImGui::SetCurrentContext(previousContext_);
    }

private:
    ImGuiContext* previousContext_ = nullptr;
    float previousDpiScale_ = 1.0f;
    ImFont* previousSettingsFont_ = nullptr;
};

static float DpiScaleForWindow(HWND hwnd)
{
    return std::clamp(
        static_cast<float>(QueryDpiForWindowOrSystem(hwnd)) / 96.0f,
        0.75f, 4.0f);
}

static void CleanupLiveSettingsRenderTarget()
{
    if (g_LiveSettingsWindow.renderTarget) {
        g_LiveSettingsWindow.renderTarget->Release();
        g_LiveSettingsWindow.renderTarget = nullptr;
    }
}

static void CleanupLiveSettingsDevice()
{
    CleanupLiveSettingsRenderTarget();
    if (g_LiveSettingsWindow.swapChain) {
        g_LiveSettingsWindow.swapChain->Release();
        g_LiveSettingsWindow.swapChain = nullptr;
    }
    if (g_LiveSettingsWindow.deviceContext) {
        g_LiveSettingsWindow.deviceContext->Release();
        g_LiveSettingsWindow.deviceContext = nullptr;
    }
    if (g_LiveSettingsWindow.device) {
        g_LiveSettingsWindow.device->Release();
        g_LiveSettingsWindow.device = nullptr;
    }
}

static bool CreateLiveSettingsRenderTarget()
{
    if (!g_LiveSettingsWindow.swapChain || !g_LiveSettingsWindow.device)
        return false;

    ID3D11Texture2D* buffer = nullptr;
    HRESULT hr = g_LiveSettingsWindow.swapChain->GetBuffer(
        0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer));
    if (FAILED(hr) || !buffer)
        return false;
    hr = g_LiveSettingsWindow.device->CreateRenderTargetView(
        buffer, nullptr, &g_LiveSettingsWindow.renderTarget);
    buffer->Release();
    return SUCCEEDED(hr) && g_LiveSettingsWindow.renderTarget;
}

static bool CreateLiveSettingsDevice(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC description = {};
    description.BufferCount = 2;
    description.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.OutputWindow = hwnd;
    description.SampleDesc.Count = 1;
    description.Windowed = TRUE;
    description.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL selectedLevel = D3D_FEATURE_LEVEL_10_0;
    auto create = [&](D3D_DRIVER_TYPE driverType) {
        return D3D11CreateDeviceAndSwapChain(
            nullptr, driverType, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &description,
            &g_LiveSettingsWindow.swapChain,
            &g_LiveSettingsWindow.device,
            &selectedLevel,
            &g_LiveSettingsWindow.deviceContext);
    };

    HRESULT hr = create(D3D_DRIVER_TYPE_HARDWARE);
    if (FAILED(hr)) {
        CleanupLiveSettingsDevice();
        hr = create(D3D_DRIVER_TYPE_WARP);
        if (SUCCEEDED(hr))
            LogLine("Live settings DirectX hardware unavailable; using WARP");
    }
    if (FAILED(hr)) {
        CleanupLiveSettingsDevice();
        LogLine("Live settings DirectX initialization failed: hr=0x%08lX",
                static_cast<unsigned long>(hr));
        return false;
    }
    if (!CreateLiveSettingsRenderTarget()) {
        CleanupLiveSettingsDevice();
        LogLine("Live settings render target creation failed");
        return false;
    }
    return true;
}

static constexpr wchar_t kLiveSettingsWindowClass[] =
    L"FPSOverlay.LiveSettingsWindow";

static bool EnsureLiveSettingsWindowClass()
{
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = LiveSettingsWndProc;
    windowClass.hInstance = g_hInstance;
    windowClass.hIcon = LoadIconW(g_hInstance, MAKEINTRESOURCEW(1));
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    windowClass.lpszClassName = kLiveSettingsWindowClass;
    if (RegisterClassExW(&windowClass) != 0)
        return true;
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static bool InitializeLiveSettingsImGui()
{
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    const float previousDpiScale = g_dpiScale;
    ImFont* previousSettingsFont = g_SettingsFont;

    g_LiveSettingsWindow.imguiContext = ImGui::CreateContext();
    if (!g_LiveSettingsWindow.imguiContext)
        return false;

    ImGui::SetCurrentContext(g_LiveSettingsWindow.imguiContext);
    g_LiveSettingsWindow.dpiScale = DpiScaleForWindow(g_LiveSettingsWindow.hwnd);
    g_dpiScale = g_LiveSettingsWindow.dpiScale;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    g_LiveSettingsWindow.font = BuildUiFontAtlas(io);
    g_SettingsFont = g_LiveSettingsWindow.font;
    ApplyStyle();

    bool initialized = ImGui_ImplWin32_Init(g_LiveSettingsWindow.hwnd);
    g_LiveSettingsWindow.win32BackendInitialized = initialized;
    if (initialized) {
        initialized = ImGui_ImplDX11_Init(
            g_LiveSettingsWindow.device,
            g_LiveSettingsWindow.deviceContext);
        g_LiveSettingsWindow.dx11BackendInitialized = initialized;
    }

    g_SettingsFont = previousSettingsFont;
    g_dpiScale = previousDpiScale;
    ImGui::SetCurrentContext(previousContext);
    return initialized;
}

static void RebuildLiveSettingsUiForDpi()
{
    if (!g_LiveSettingsWindow.imguiContext ||
        !g_LiveSettingsWindow.dx11BackendInitialized) {
        return;
    }

    ScopedLiveSettingsContext context;
    ImGui_ImplDX11_InvalidateDeviceObjects();
    g_LiveSettingsWindow.dpiScale =
        DpiScaleForWindow(g_LiveSettingsWindow.hwnd);
    g_dpiScale = g_LiveSettingsWindow.dpiScale;
    ApplyStyle();
    g_LiveSettingsWindow.font = BuildUiFontAtlas(ImGui::GetIO());
    g_SettingsFont = g_LiveSettingsWindow.font;
    ImGui_ImplDX11_CreateDeviceObjects();
    g_LiveSettingsWindow.dpiRebuildPending = false;
}

static bool ShowLiveSettingsWindow()
{
    if (g_LiveSettingsWindow.hwnd &&
        IsWindow(g_LiveSettingsWindow.hwnd)) {
        g_LiveSettingsRestorePending = false;
        g_ShowLiveSettings = true;
        ShowWindow(g_LiveSettingsWindow.hwnd,
                   IsIconic(g_LiveSettingsWindow.hwnd) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(g_LiveSettingsWindow.hwnd);
        return true;
    }

    if (!EnsureLiveSettingsWindowClass()) {
        LogLine("Live settings class registration failed: err=%lu",
                static_cast<unsigned long>(GetLastError()));
        return false;
    }

    const RECT target = ResolveLiveSettingsWindowRect(g_hwnd);
    g_LiveSettingsWindow.hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        kLiveSettingsWindowClass,
        L"FPSOverlay 设置中心",
        WS_OVERLAPPEDWINDOW,
        target.left,
        target.top,
        target.right - target.left,
        target.bottom - target.top,
        nullptr,
        nullptr,
        g_hInstance,
        nullptr);
    if (!g_LiveSettingsWindow.hwnd) {
        LogLine("Live settings window creation failed: err=%lu",
                static_cast<unsigned long>(GetLastError()));
        return false;
    }

    ApplyConfigWindowChrome(g_LiveSettingsWindow.hwnd);
    if (!CreateLiveSettingsDevice(g_LiveSettingsWindow.hwnd) ||
        !InitializeLiveSettingsImGui()) {
        DestroyLiveSettingsWindow();
        return false;
    }

    g_ShowLiveSettings = true;
    ShowWindow(g_LiveSettingsWindow.hwnd,
               g_LiveSettingsWasMaximized ? SW_MAXIMIZE : SW_SHOWNORMAL);
    UpdateWindow(g_LiveSettingsWindow.hwnd);
    SetForegroundWindow(g_LiveSettingsWindow.hwnd);

    RECT overlayRect = {};
    GetWindowRect(g_hwnd, &overlayRect);
    LogLine(
        "Live settings separate window opened: settings=%p rect=%ld,%ld,%ld,%ld "
        "overlay=%p overlayRect=%ld,%ld,%ld,%ld maximized=%d",
        g_LiveSettingsWindow.hwnd,
        target.left, target.top, target.right, target.bottom,
        g_hwnd,
        overlayRect.left, overlayRect.top,
        overlayRect.right, overlayRect.bottom,
        g_LiveSettingsWasMaximized ? 1 : 0);
    return true;
}

static void DestroyLiveSettingsWindow()
{
    HWND settingsHwnd = g_LiveSettingsWindow.hwnd;
    const bool hadResources = settingsHwnd != nullptr ||
        g_LiveSettingsWindow.imguiContext != nullptr ||
        g_LiveSettingsWindow.device != nullptr ||
        g_LiveSettingsWindow.swapChain != nullptr;
    if (settingsHwnd && IsWindow(settingsHwnd))
        CaptureLiveSettingsWindowPlacement(settingsHwnd);

    ImGuiContext* settingsContext = g_LiveSettingsWindow.imguiContext;
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    ImGuiContext* restoreContext =
        previousContext == settingsContext ? g_MainImGuiContext : previousContext;
    if (settingsContext) {
        ImGui::SetCurrentContext(settingsContext);
        if (g_LiveSettingsWindow.dx11BackendInitialized) {
            ImGui_ImplDX11_Shutdown();
            g_LiveSettingsWindow.dx11BackendInitialized = false;
        }
        if (g_LiveSettingsWindow.win32BackendInitialized) {
            ImGui_ImplWin32_Shutdown();
            g_LiveSettingsWindow.win32BackendInitialized = false;
        }
        ImGui::SetCurrentContext(restoreContext);
    }

    if (settingsHwnd && IsWindow(settingsHwnd))
        DestroyWindow(settingsHwnd);
    g_LiveSettingsWindow.hwnd = nullptr;
    CleanupLiveSettingsDevice();
    if (settingsContext)
        ImGui::DestroyContext(settingsContext);
    g_LiveSettingsWindow = {};
    g_ShowLiveSettings = false;
    if (hadResources)
        LogLine("Live settings separate window closed: overlay=%p", g_hwnd);
}

static bool ApplyLiveSettingsPendingResize()
{
    if (!g_LiveSettingsWindow.resizePending)
        return true;
    const UINT width = g_LiveSettingsWindow.pendingWidth;
    const UINT height = g_LiveSettingsWindow.pendingHeight;
    g_LiveSettingsWindow.resizePending = false;
    if (width == 0 || height == 0 || !g_LiveSettingsWindow.swapChain)
        return true;

    CleanupLiveSettingsRenderTarget();
    const HRESULT hr = g_LiveSettingsWindow.swapChain->ResizeBuffers(
        0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr) || !CreateLiveSettingsRenderTarget()) {
        LogLine("Live settings resize failed: %ux%u hr=0x%08lX",
                width, height, static_cast<unsigned long>(hr));
        return false;
    }
    return true;
}

static void RenderLiveSettingsWindow()
{
    if (!g_ShowLiveSettings)
        return;
    if (!g_LiveSettingsWindow.hwnd ||
        !IsWindow(g_LiveSettingsWindow.hwnd) ||
        !g_LiveSettingsWindow.imguiContext) {
        RequestCloseLiveSettings();
        return;
    }
    if (IsIconic(g_LiveSettingsWindow.hwnd))
        return;
    if (!ApplyLiveSettingsPendingResize()) {
        RequestCloseLiveSettings();
        return;
    }
    if (g_LiveSettingsWindow.dpiRebuildPending)
        RebuildLiveSettingsUiForDpi();

    ScopedLiveSettingsContext context;
    if (g_SettingsFirstFramePending)
        g_SettingsTrace.newFrameStartUs = PerfNowUs();
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g_SettingsFirstFramePending)
        g_SettingsTrace.newFrameEndUs = PerfNowUs();

    DrawLiveSettingsPanel();

    const bool traceSettingsFrame =
        g_SettingsFirstFramePending && g_SettingsTrace.active &&
        g_SettingsTrace.settingsBeginEndUs != 0;
    if (traceSettingsFrame)
        g_SettingsTrace.imguiRenderStartUs = PerfNowUs();
    ImGui::Render();
    if (traceSettingsFrame)
        g_SettingsTrace.imguiRenderEndUs = PerfNowUs();

    const float clearColor[4] = {};
    g_LiveSettingsWindow.deviceContext->OMSetRenderTargets(
        1, &g_LiveSettingsWindow.renderTarget, nullptr);
    g_LiveSettingsWindow.deviceContext->ClearRenderTargetView(
        g_LiveSettingsWindow.renderTarget, clearColor);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (traceSettingsFrame) {
        g_SettingsTrace.drawSubmitEndUs = PerfNowUs();
        g_SettingsTrace.presentStartUs = g_SettingsTrace.drawSubmitEndUs;
    }
    const HRESULT presentResult = g_LiveSettingsWindow.swapChain->Present(0, 0);
    if (traceSettingsFrame) {
        g_SettingsTrace.presentEndUs = PerfNowUs();
        CompleteSettingsOpenTrace();
    }
    if (FAILED(presentResult)) {
        LogLine("Live settings Present failed: hr=0x%08lX",
                static_cast<unsigned long>(presentResult));
        RequestCloseLiveSettings();
    }
}

// ═══════════════════════════════════════════════════════════════════════════
// WinMain
// ═══════════════════════════════════════════════════════════════════════════
#if defined(FPSOVERLAY_UI_QA)
static bool RunFullscreenVisibilitySelfTests()
{
    const RECT panel = {-2560, 0, 0, 1600};
    if (!ClientCoversMonitor(panel, panel) ||
        !ClientCoversMonitor({-2558, 2, -2, 1598}, panel) ||
        ClientCoversMonitor({-2560, 0, 0, 1516}, panel) ||
        ClientCoversMonitor({-2560, 60, 0, 1600}, panel))
        return false;
    // Called only in the isolated --headless-qa process, before any collectors.
    g_Config.desktopOnlyMode = true;
    g_Config.videoFullscreenDetectionEnabled = true;
    ForegroundSnapshot fg{};
    fg.pid = 55;
    fg.knownDesktop = true;
    fg.fullscreen = true;
    UpdateDesktopVisibilityDecision(fg);
    bool ok = !g_FullscreenAutoHidden;
    fg.fullscreenClient = fg.videoFullscreen = true;
    g_GameOverlayDisplayActive = true;
    g_GameOverlayDisplayPid = 44;
    UpdateDesktopVisibilityDecision(fg);
    ok = ok && g_FullscreenAutoHidden && g_DesktopVisibilityState == DESKTOP_VISIBILITY_VIDEO_HIDDEN;
    fg.videoFullscreen = false;
    UpdateDesktopVisibilityDecision(fg);
    ok = ok && !g_FullscreenAutoHidden;
    g_GameOverlayDisplayActive = false;
    g_GameOverlayDisplayPid = 0;
    fg.fullscreenClient = false;
    fg.knownDesktop = false;
    fg.strongGame = true;
    UpdateDesktopVisibilityDecision(fg);
    ok = ok && !g_FullscreenAutoHidden && g_DesktopVisibilityState == DESKTOP_VISIBILITY_GAME;
    g_Config.desktopOnlyMode = false;
    g_Config.videoFullscreenDetectionEnabled = false;
    UpdateDesktopVisibilityDecision({});
    return ok && !g_FullscreenAutoHidden;
}

static bool RunDesktopIdentitySelfTest()
{
    return IsKnownDesktopProcess("GameGuard.des (nProtect GameGuard Launcher)") &&
           IsKnownDesktopProcess("ACE-Helper.exe") &&
           IsKnownDesktopProcess("EasyAntiCheat_EOS.exe") &&
           IsKnownDesktopProcess("obs64.exe") &&
           IsKnownDesktopProcess("wallpaperui.exe") &&
           !IsKnownDesktopProcess("helldivers2.exe (HELLDIVERS 2)") &&
           HasStrongGameIdentity("shadPS4.exe", "C:\\Emulators\\shadPS4.exe");
}

static bool RunLhwmRecoveryPolicySelfTest()
{
    constexpr ULONGLONG now = 120000;
    const bool healthyPoll = DecideLhwmRecoveryAction(
        now, true, now - 1000, false, 0, 0, 0) ==
        LhwmRecoveryAction::None;
    const bool stalledPoll = DecideLhwmRecoveryAction(
        now, true, now - kLhwmPollHangTimeoutMs, false, 0, 0, 0) ==
        LhwmRecoveryAction::RestartProcess;
    const bool invalidSensors = DecideLhwmRecoveryAction(
        now, false, 0, false, 0,
        now - kLhwmInvalidSensorRescanMs, 0) ==
        LhwmRecoveryAction::Rescan;
    const bool rescanCooldown = DecideLhwmRecoveryAction(
        now, false, 0, false, 0,
        now - kLhwmInvalidSensorRescanMs,
        now - kLhwmAutomaticRescanCooldownMs + 1) ==
        LhwmRecoveryAction::None;
    const bool displayDelay = DecideLhwmRecoveryAction(
        now, false, 0, true, now + 1, 0, 0) ==
        LhwmRecoveryAction::None;
    const bool displayReady = DecideLhwmRecoveryAction(
        now, false, 0, true, now, 0, 0) ==
        LhwmRecoveryAction::Rescan;
    return healthyPoll && stalledPoll && invalidSensors && rescanCooldown &&
           displayDelay && displayReady;
}

static bool RunEtwRecoveryPolicySelfTest()
{
    constexpr ULONGLONG now = 120000;
    const bool healthy = !IsEtwSessionUnhealthy(
        true, false, true, ERROR_SUCCESS);
    const bool missingSession = IsEtwSessionUnhealthy(
        true, false, false, ERROR_INVALID_HANDLE);
    const bool consumerExited = IsEtwSessionUnhealthy(
        false, true, true, ERROR_SUCCESS);
    const bool queryFailed = IsEtwSessionUnhealthy(
        true, false, true, ERROR_FILE_NOT_FOUND);
    const bool delayHonored = !IsEtwRecoveryReady(
        now, true, now + 1, 0);
    const bool readyAfterDelay = IsEtwRecoveryReady(
        now, true, now, 0);
    const bool cooldownHonored = !IsEtwRecoveryReady(
        now, true, now, now - kEtwRecoveryCooldownMs + 1);
    const bool readyAfterCooldown = IsEtwRecoveryReady(
        now, true, now, now - kEtwRecoveryCooldownMs);
    return healthy && missingSession && consumerExited && queryFailed &&
           delayHonored && readyAfterDelay && cooldownHonored &&
           readyAfterCooldown;
}

static bool RunLhwmSnapshotRecoverySelfTest()
{
    // Exercise the production apply paths without entering any sensor or
    // restart API. Headless QA exits before normal application initialization.
    bool ok = ShouldRestartFaultedLhwm(true, false) &&
        !ShouldRestartFaultedLhwm(false, false) &&
        !ShouldRestartFaultedLhwm(true, true) &&
        !ShouldRestartFaultedLhwm(false, true);
    g_lhwmGeneration.store(100);
    g_lhwmAvailable.store(true);
    g_lhwmReadsPaused.store(false);
    g_lhwmNativeFaulted.store(false);
    g_lhwmResumeReadyTick.store(0);
    g_PowerRecoveryStatus.store(PowerRecoveryStatus::Idle);
    auto publish = [](unsigned long long generation, float temperature) {
        LhwmStatsSnapshot snap;
        snap.valid = true;
        snap.generation = generation;
        snap.cpuTemperatureExpected = true;
        snap.gpuTemperatureExpected = true;
        snap.lhwmCpuTemp = temperature;
        snap.gpuTemp = 55.0f;
        snap.gpuUsage = 70.0f;
        snap.gpuPower = 100.0f;
        g_asyncLhwmStatsSnapshot = std::move(snap);
        g_asyncLhwmStatsSequence.fetch_add(1);
        ApplyAsyncLHWMStatsSnapshot();
    };
    publish(100, 62.0f);
    ok = ok && g_cpuTemp == 62.0f && g_gpuPower == 100.0f &&
        g_lhwmHasHealthySnapshot;

    // A fault may occur after CPU/GPU temperatures were read successfully.
    g_PowerRecoveryStatus.store(PowerRecoveryStatus::Recovering);
    g_lhwmNativeFaulted.store(true);
    g_lhwmAvailable.store(false);
    publish(100, 99.0f);
    ok = ok && !IsCurrentLhwmSample(100) && g_cpuTemp == 62.0f &&
        g_PowerRecoveryStatus.load() == PowerRecoveryStatus::Recovering;

    g_lhwmNativeFaulted.store(false);
    g_lhwmAvailable.store(true);
    g_lhwmGeneration.store(101);
    publish(100, 99.0f); // Late pre-rescan snapshot after provider recovery.
    ok = ok && !IsCurrentLhwmSample(100) && g_cpuTemp == 62.0f;
    g_lhwmReadsPaused.store(true);
    publish(101, 99.0f);
    ok = ok && !IsCurrentLhwmSample(101) && g_cpuTemp == 62.0f;
    g_lhwmReadsPaused.store(false);
    g_lhwmHasHealthySnapshot = false;
    g_asyncLhwmStatsSnapshot = {};
    g_asyncLhwmStatsSnapshot.valid = true;
    g_asyncLhwmStatsSnapshot.generation = 101;
    g_asyncLhwmStatsSequence.fetch_add(1);
    ApplyAsyncLHWMStatsSnapshot();
    ok = ok && !g_lhwmHasHealthySnapshot &&
        g_PowerRecoveryStatus.load() == PowerRecoveryStatus::Recovering;

    g_comparisonPowerSampleGeneration = 101;
    g_comparisonGpuPower.store(80.0f);
    g_comparisonPowerSampleSequence.fetch_add(1);
    ApplyComparisonPowerPollSnapshot();
    ok = ok && g_gpuPower == 80.0f;
    g_lhwmNativeFaulted.store(true);
    g_comparisonGpuPower.store(999.0f);
    g_comparisonPowerSampleSequence.fetch_add(1);
    ApplyComparisonPowerPollSnapshot();
    ok = ok && g_gpuPower == 80.0f;
    g_lhwmNativeFaulted.store(false);
    g_lhwmGeneration.store(102);
    g_comparisonPowerSampleSequence.fetch_add(1);
    ApplyComparisonPowerPollSnapshot();
    ok = ok && g_gpuPower == 80.0f;
    g_lhwmAvailable.store(false);
    g_PowerRecoveryStatus.store(PowerRecoveryStatus::Idle);
    return ok;
}

static bool IsHeadlessQaRequested()
{
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments == nullptr)
        return false;

    bool requested = false;
    for (int index = 1; index < argumentCount; ++index) {
        if (_wcsicmp(arguments[index], L"--headless-qa") == 0 ||
            _wcsicmp(arguments[index], L"--self-test") == 0) {
            requested = true;
            break;
        }
    }
    LocalFree(arguments);
    return requested;
}

static int RunHeadlessQa()
{
    if (!IsTrayActivation(MAKELPARAM(WM_LBUTTONUP, 1)) ||
        !IsTrayActivation(MAKELPARAM(NIN_SELECT, 1)) ||
        !IsTrayActivation(NIN_KEYSELECT) || IsTrayActivation(WM_RBUTTONUP) ||
        IsTrayActivation(WM_CONTEXTMENU) || IsTrayActivation(WM_LBUTTONDOWN))
        return 224;
    OverlayDrawSchedule draw;
    if (!draw.Due(0, draw.desktopUs) || draw.Due(99999, draw.desktopUs) ||
        !draw.Due(100000, draw.desktopUs) || !draw.Due(105000, draw.gameUs) ||
        draw.Due(120000, draw.gameUs) || !draw.Due(121000, draw.interactiveUs) ||
        !draw.Due(121001, draw.interactiveUs) || !draw.Due(130000, draw.occludedUs) ||
        draw.Due(300000, draw.occludedUs) || !draw.Due(310000, draw.occludedUs, true) ||
        !draw.Due(9000000, draw.occludedUs) || draw.Due(9000001, draw.occludedUs))
        return 222;
    draw.Reset();
    if (!draw.Due(9000002, draw.desktopUs))
        return 223;
    if (!RunHeadlessQaCoreSelfTests())
        return 211;
    if (!RunGameRecognitionExclusionSelfTest())
        return 212;
    if (!RunDesktopIdentitySelfTest() || !VideoFullscreenDetector::RunSelfTests() ||
        !RunFullscreenVisibilitySelfTests())
        return 213;
    if (!RunEtwAccumulatorSelfTest())
        return 214;
    if (!GameSessionReportFeature::RunHeadlessSelfTests())
        return 215;
    if (!fpsoverlay::telemetry::RunFrameTelemetryCoordinatorSelfTests())
        return 216;
    if (!RunLhwmRecoveryPolicySelfTest())
        return 217;
    if (!RunEtwRecoveryPolicySelfTest())
        return 218;
    if (!RunLhwmSnapshotRecoverySelfTest())
        return 219;
    if (!LaptopPowerFeature::RunHeadlessSelfTests())
        return 220;
    if (!RunSettingsExperienceSelfTests())
        return 221;
    return 0;
}
#endif

#if defined(FPSOVERLAY_UI_QA)
#include "UiPreviewQa.h"

static int RunOverlayRecoveryQa(HINSTANCE instance)
{
    const char* className = "FPSOverlay.RecoveryQa";
    WNDCLASSA wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = className;
    if (!RegisterClassA(&wc))
        return 230;

    g_Mode = MODE_OVERLAY;
    g_hwnd = CreateWindowExA(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT |
                               WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            className, "FPSOverlay recovery QA", WS_POPUP,
                            100, 100, 320, 160, nullptr, nullptr, instance, nullptr);
    if (!g_hwnd)
        return 231;

    IMGUI_CHECKVERSION();
    ImGuiContext* context = ImGui::CreateContext();
    const int result = [&]() {
        OverlayDrag drag{};
        ImVec2 panel{10, 20};
        const POINT start{-800, 40}, end{-780, 60};
        if (UpdateOverlayDrag(drag, start, panel, false, false, 6) ||
            UpdateOverlayDrag(drag, start, panel, true, true, 6) ||
            UpdateOverlayDrag(drag, start, panel, false, false, 6) ||
            UpdateOverlayDrag(drag, start, panel, true, true, 6) ||
            UpdateOverlayDrag(drag, end, panel, false, true, 6) ||
            !UpdateOverlayDrag(drag, end, panel, false, false, 6) ||
            panel.x != 30 || panel.y != 40 ||
            UpdateOverlayDrag(drag, end, panel, false, false, 6))
            return 243;
        const RECT area{0, 0, 800, 600};
        const ImVec2 size{120.f, 48.f};
        const ImVec2 fit = FitOverlayPanel(ImVec2(1860.f, 1010.f), size, area);
        const ImVec2 inside = FitOverlayPanel(ImVec2(125.f, 150.f), size, area);
        const ImVec2 oversized = FitOverlayPanel(ImVec2(20.f, 20.f), ImVec2(900.f, 620.f), area);
        if (fit.x != 680.f || fit.y != 552.f || inside.x != 125.f || inside.y != 150.f ||
            oversized.x != 0.f || oversized.y != 0.f)
            return 241;
        g_overlayBounds = {10, 10, 55, 28};
        POINT hit{15, 15}, miss{5, 5};
        if (!ClientToScreen(g_hwnd, &hit) || !ClientToScreen(g_hwnd, &miss) ||
            !OverlayContainsScreenPoint(g_hwnd, hit) || OverlayContainsScreenPoint(g_hwnd, miss))
            return 242;
        const HWND previousForeground = GetForegroundWindow();
        if (!SyncOverlayWindowVisibility(g_hwnd, true))
            return 232;
        ShowWindow(g_hwnd, SW_MINIMIZE);
        const HWND foregroundBeforeRestore = GetForegroundWindow();
        if (!IsIconic(g_hwnd) || !SyncOverlayWindowVisibility(g_hwnd, true) ||
            IsIconic(g_hwnd) || GetForegroundWindow() != foregroundBeforeRestore)
            return 233;
        ShowWindow(g_hwnd, SW_HIDE);
        if (!SyncOverlayWindowVisibility(g_hwnd, true) ||
            !IsWindowVisible(g_hwnd) || GetForegroundWindow() != foregroundBeforeRestore)
            return 234;
        if (GlassBackdrop::LegacyTransparency(30) != 38 ||
            GlassBackdrop::LegacyTransparency(49) != 33 ||
            GlassBackdrop::LegacyTransparency(100) != 0 ||
            GlassBackdrop::TintAlpha(0) != 1.f || GlassBackdrop::TintAlpha(100) != 0.f ||
            GlassBackdrop::BlurWeight(0) != 0 || GlassBackdrop::BlurWeight(100) != 255)
            return 244;
        for (int value = 0; value <= 100; ++value) {
            if (value > 0 && (GlassBackdrop::TintAlpha(value) >= GlassBackdrop::TintAlpha(value - 1) ||
                              GlassBackdrop::BlurWeight(value) <= GlassBackdrop::BlurWeight(value - 1)))
                return 248;
            const float minimum = GlassBackdrop::MinimumTextLuminance(
                (std::max)(.62f, GlassBackdrop::TintAlpha(value)));
            for (int i = 0; i < SettingsUi::OverlaySchemeCount; ++i) {
                const auto palette = SettingsUi::OverlayColors(i);
                for (const auto& tone : {palette.normal, palette.warning, palette.critical,
                                         palette.power, palette.network, SettingsUi::MutedColor()}) {
                    const auto original = ImGui::ColorConvertFloat4ToU32(tone);
                    const auto adjusted = GlassBackdrop::ReadableColor(original, minimum);
                    if (GlassBackdrop::Luminance(adjusted) < minimum ||
                        (GlassBackdrop::Luminance(original) >= minimum && adjusted != original))
                        return 247;
                }
            }
        }
        if (GlassBackdrop::PreparePanel(true, 100)) {
            GlassBackdrop::PlacePanel(g_hwnd, g_overlayBounds);
            const HWND blur = GlassBackdrop::panel;
            RECT region{};
            const LONG_PTR passthrough = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
            if (!IsWindowVisible(blur) || !GetWindowRect(blur, &region) ||
                region.right - region.left != 45 || region.bottom - region.top != 18 ||
                (GetWindowLongPtr(blur, GWL_EXSTYLE) & passthrough) != passthrough ||
                !PtInRect(&region, hit) || GetForegroundWindow() == blur)
                return 245;
            for (int strength : {25, 50, 75, 100}) {
                BYTE weight = 0;
                if (!GlassBackdrop::PreparePanel(true, strength) ||
                    GlassBackdrop::panel != blur ||
                    !GetLayeredWindowAttributes(blur, nullptr, &weight, nullptr) ||
                    weight != GlassBackdrop::BlurWeight(strength))
                    return 249;
            }
            if (GlassBackdrop::PreparePanel(true, 0) || IsWindowVisible(blur))
                return 250;
            if (!GlassBackdrop::PreparePanel(true, 100))
                return 251;
            GlassBackdrop::PlacePanel(g_hwnd, g_overlayBounds);
        }
        SyncOverlayWindowVisibility(g_hwnd, false);
        if (GlassBackdrop::panel && IsWindowVisible(GlassBackdrop::panel))
            return 246;
        if (IsWindowVisible(g_hwnd) || SyncOverlayWindowVisibility(g_hwnd, false))
            return 235;
        SyncOverlayWindowVisibility(g_hwnd, true);
        if (!InitBackends())
            return 236;

        // Bind the old buffer just as Present does, then resize the actual HWND.
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_pRenderTargetView, nullptr);
        if (!SetWindowPos(g_hwnd, nullptr, 0, 0, 400, 190,
                          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) ||
            !g_pRenderTargetView || g_D3DRecoveryPending)
            return 237;
        SendMessageW(g_hwnd, WM_APP_TRAY_COMMAND, IDM_RESTORE_OVERLAY, 0);
        if (!g_OverlayRestoreRequested)
            return 238;
        ScheduleOverlayDisplayRefresh(0, "QA display refresh");
        if (!RefreshOverlayRenderingIfDue() || !g_D3DRecoveryPending ||
            !RecoverD3DDevice() || !g_pRenderTargetView ||
            FAILED(g_pSwapChain->Present(0, DXGI_PRESENT_TEST)))
            return 239;
        if (previousForeground == g_hwnd)
            return 240;
        return 0;
    }();
    g_Running = false;
    ShutdownBackends();
    ImGui::DestroyContext(context);
    DestroyWindow(g_hwnd);
    UnregisterClassA(className, instance);
    return result;
}
#endif

static DWORD ParseSensorRecoveryParentPid(const char* commandLine)
{
    if (!commandLine)
        return 0;
    constexpr char prefix[] = "--sensor-recovery-parent=";
    const char* value = strstr(commandLine, prefix);
    if (!value)
        return 0;
    value += sizeof(prefix) - 1;
    char* end = nullptr;
    const unsigned long parsed = strtoul(value, &end, 10);
    return end != value && parsed != 0 ? static_cast<DWORD>(parsed) : 0;
}

static void WaitForSensorRecoveryParent(const char* commandLine)
{
    const DWORD parentPid = ParseSensorRecoveryParentPid(commandLine);
    if (parentPid == 0 || parentPid == GetCurrentProcessId())
        return;

    fpsoverlay::win32::UniqueHandle parent(OpenProcess(
        SYNCHRONIZE | PROCESS_TERMINATE, FALSE, parentPid));
    if (!parent) {
        Sleep(750);
        return;
    }
    const DWORD waitResult = WaitForSingleObject(parent.get(), 20000);
    if (waitResult == WAIT_TIMEOUT) {
        TerminateProcess(parent.get(), 0);
        WaitForSingleObject(parent.get(), 5000);
    }
    Sleep(500);
}

static bool LaunchSensorRecoveryReplacement()
{
    std::wstring executable = g_executablePathWide;
    if (executable.empty()) {
        std::vector<wchar_t> modulePath(kExtendedPathCapacity, L'\0');
        const DWORD length = GetModuleFileNameW(
            nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        if (length == 0 || length >= modulePath.size())
            return false;
        executable.assign(modulePath.data(), length);
    }

    std::wstring commandLine = L"\"" + executable +
        L"\" --sensor-recovery-parent=" +
        std::to_wstring(GetCurrentProcessId());
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    const std::filesystem::path executablePath(executable);
    const std::wstring workingDirectory = executablePath.parent_path().wstring();
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    const BOOL created = CreateProcessW(
        executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
        CREATE_UNICODE_ENVIRONMENT, nullptr,
        workingDirectory.empty() ? nullptr : workingDirectory.c_str(),
        &startup, &process);
    if (!created)
        return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

static void PerformSensorRecoveryRestart()
{
    if (!g_lhwmProcessRestartRequested.load(std::memory_order_acquire))
        return;
    g_lhwmProcessRestartRequested.store(false, std::memory_order_release);
    if (g_lhwmRecoveryRestartAttempted)
        return;
    g_lhwmRecoveryRestartAttempted = true;
    if (!LaunchSensorRecoveryReplacement()) {
        const DWORD error = GetLastError();
        g_lhwmProcessRestartRequested.store(false, std::memory_order_release);
        SetPowerRecoveryStatus(PowerRecoveryStatus::Failed,
                               "automatic application restart failed");
        LogLine("LibreHardwareMonitor recovery restart launch failed: err=%lu",
                static_cast<unsigned long>(error));
        return;
    }

    SaveConfig(g_Config);
    LogLine("Restarting FPSOverlay to rebuild faulted/stalled hardware provider (one attempt)");
    g_FeatureRegistry.Shutdown();
    ExitProcess(0);
}

int WINAPI WinMain(_In_ HINSTANCE hInst, _In_opt_ HINSTANCE,
                   _In_ LPSTR commandLine, _In_ int)
{
#if defined(FPSOVERLAY_UI_QA)
    if (IsHeadlessQaRequested())
        return RunHeadlessQa();
    if (commandLine && strstr(commandLine, "--overlay-recovery-qa") != nullptr)
        return RunOverlayRecoveryQa(hInst);
    if (commandLine && strstr(commandLine, "--ui-preview") != nullptr)
        return RunUiPreviewQa(hInst);
#endif
    g_mainThreadId = GetCurrentThreadId();
    g_lhwmRecoveryRestartAttempted = ParseSensorRecoveryParentPid(commandLine) != 0;
    WaitForSensorRecoveryParent(commandLine);

    fpsoverlay::win32::UniqueHandle instanceMutex;

    g_hInstance = hInst;
#if defined(FPSOVERLAY_UI_QA)
    constexpr wchar_t kInstanceMutexName[] = L"Local\\FPSOverlay.UiQa.Singleton";
#else
    constexpr wchar_t kInstanceMutexName[] = L"Local\\FPSOverlay.Singleton";
#endif
    PSECURITY_DESCRIPTOR mutexDescriptor = BuildSingletonSecurityDescriptor();
    SECURITY_ATTRIBUTES mutexAttributes = {};
    mutexAttributes.nLength = sizeof(mutexAttributes);
    mutexAttributes.lpSecurityDescriptor = mutexDescriptor;
    SetLastError(ERROR_SUCCESS);
    instanceMutex.reset(CreateMutexW(
        mutexDescriptor ? &mutexAttributes : nullptr, TRUE,
        kInstanceMutexName));
    const DWORD instanceMutexError = GetLastError();
    if (mutexDescriptor)
        LocalFree(mutexDescriptor);
    if (instanceMutex && instanceMutexError == ERROR_ALREADY_EXISTS) {
        HWND existing = nullptr;
        for (int retry = 0; retry < 40 && !existing; ++retry) {
            existing = FindVerifiedExistingInstanceWindow();
            if (!existing)
                Sleep(50);
        }
        if (existing) {
            PostMessageW(existing, WM_APP_TRAY_COMMAND, IDM_SETTINGS, 0);
            return 0;
        }
        instanceMutex.reset();
        LogLine("Ignored unverified single-instance object");
    }
    if (!instanceMutex)
        LogLine("Single-instance mutex unavailable: err=%lu",
                (unsigned long)instanceMutexError);

    g_TaskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");
    const bool autoSettingsTrace =
        commandLine && strstr(commandLine, "--diagnose-settings") != nullptr;
    const bool autoTrayTrace =
        commandLine && strstr(commandLine, "--diagnose-tray") != nullptr;
    EnableProcessDpiAwareness();
    RefreshDpiScale(nullptr);

    // ── Load saved configuration ──
    LoadConfig(g_Config);
    const std::filesystem::path telemetryModuleDirectory =
        g_executablePathWide.empty()
            ? std::filesystem::current_path()
            : std::filesystem::path(g_executablePathWide).parent_path();
    g_frameTelemetry.ConfigureMode(
        static_cast<fpsoverlay::telemetry::FrameDataSourceMode>(
            std::clamp(g_Config.frameDataSourceMode, 0, 2)),
        telemetryModuleDirectory, APP_VERSION);
    g_videoFullscreenDetector.SetEnabled(
        g_Config.desktopOnlyMode &&
        g_Config.videoFullscreenDetectionEnabled);
    g_trayDesktopOnlyMode.store(g_Config.desktopOnlyMode,
                                std::memory_order_relaxed);
    LogLine("App start: version=%s schema=%d autoStart=%d startWithWindows=%d layout=%d scale=%d",
            APP_VERSION, CONFIG_SCHEMA_VERSION,
            g_Config.autoStart ? 1 : 0,
            g_Config.startWithWindows ? 1 : 0,
            g_Config.layoutStyle, g_Config.overlayScale);
#if defined(FPSOVERLAY_UI_QA)
    const bool recognitionSelfTest = RunGameRecognitionExclusionSelfTest();
    const bool desktopIdentitySelfTest = RunDesktopIdentitySelfTest();
    const bool etwAccumulatorSelfTest = RunEtwAccumulatorSelfTest();
    const bool frameTelemetrySelfTest =
        fpsoverlay::telemetry::RunFrameTelemetryCoordinatorSelfTests();
    LogLine("QA startup self-tests: recognition=%d identity=%d etw=%d telemetry=%d",
             recognitionSelfTest ? 1 : 0,
             desktopIdentitySelfTest ? 1 : 0,
             etwAccumulatorSelfTest ? 1 : 0,
             frameTelemetrySelfTest ? 1 : 0);
    if (!recognitionSelfTest || !desktopIdentitySelfTest ||
        !etwAccumulatorSelfTest || !frameTelemetrySelfTest) {
        std::terminate();
    }
#endif
    g_FeatureRegistry.Init();

    // ── Show welcome message on first run ──
    MarkWelcomeShown();

    // ── Query hardware ──
    QueryCpuName();

    // ── Register window class with icon ──
    HICON hIcon = LoadIcon(hInst, MAKEINTRESOURCE(1));
    if (!hIcon) hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    
    WNDCLASSEX wc = {};
    wc.cbSize = sizeof(wc); wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc; wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = hIcon;
    wc.hIconSm = hIcon;
    wc.lpszClassName = "FPSOverlay";
    RegisterClassEx(&wc);

    WNDCLASSEXA trayClass = {};
    trayClass.cbSize = sizeof(trayClass);
    trayClass.lpfnWndProc = TrayWndProc;
    trayClass.hInstance = hInst;
    trayClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
    trayClass.lpszClassName = "FPSOverlayTray";
    RegisterClassExA(&trayClass);

    // ── Config window (freely resizable in both dimensions) ──
    const RECT configRect = ResolveLiveSettingsWindowRect(nullptr);
    const int cfgW = configRect.right - configRect.left;
    const int ch = configRect.bottom - configRect.top;
    g_hwnd = CreateWindowEx(0, wc.lpszClassName, "FPS Overlay",
        WS_OVERLAPPEDWINDOW,
        configRect.left, configRect.top, cfgW, ch,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) {
        LogLine("Initial settings window creation failed: err=%lu",
                static_cast<unsigned long>(GetLastError()));
        return 1;
    }
    PublishCommandTargetWindow(g_hwnd);
    ApplyConfigWindowChrome(g_hwnd);
    SetWindowTextW(g_hwnd, L"FPSOverlay 设置中心");
    RefreshDpiScale(g_hwnd);

    // ── Check admin privileges (app should always run as admin via manifest) ──
    g_isAdmin = IsRunningAsAdmin();
#if !defined(FPSOVERLAY_UI_QA)
    ReconcileAutoLaunchTask();
#endif

    if (!CreateDeviceD3D(g_hwnd)) {
        MessageBoxW(g_hwnd, L"DirectX 11 初始化失败。", L"FPS Overlay", MB_OK | MB_ICONERROR);
        CleanupDeviceD3D(); return 1;
    }

    // Get GPU name from DXGI adapter (fallback if LHWM doesn't provide it)
    QueryGpuName();

    // Local-only build: PawnIO is optional. Missing driver means some sensors show N/A.
    LogLine("PawnIO optional: installed=%d outdated=%d",
            IsPawnIOInstalled() ? 1 : 0,
            IsPawnIOInstalled() && IsPawnIOOutdatedVsBundled() ? 1 : 0);
    
    // LibreHardwareMonitor init can take several seconds. It runs on a joinable
    // worker so the UI stays responsive and shutdown can wait for it safely.
    g_lhwmAvailable.store(false, std::memory_order_relaxed);
    g_lhwmInitFinished.store(false, std::memory_order_relaxed);
#if defined(FPSOVERLAY_UI_QA)
    // UI-only verification builds run without elevation and must not enter the
    // managed hardware-monitor runtime. Production builds never define this.
    g_lhwmInitFinished.store(true, std::memory_order_relaxed);
#endif
    
    // Try WMI for CPU temperature as fallback (LHWM may enable CPU temp when init completes)
    g_cpuTempAvailable = false;
    if (InitWMI())
        StartWmiCpuWorker();
    WriteAsusWmiDiagnostics();

    // Show config window (unless auto-start is enabled)
    if (!g_Config.autoStart) {
        ShowWindow(g_hwnd, SW_SHOW);
        UpdateWindow(g_hwnd);
    }

    // ── ImGui context (lives for the whole app) ──
    IMGUI_CHECKVERSION();
    g_MainImGuiContext = ImGui::CreateContext();
    if (!g_MainImGuiContext) {
        CleanupDeviceD3D();
        return 1;
    }
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    g_SettingsFont = BuildUiFontAtlas(io);

    ApplyStyle();
    if (!ImGui_ImplWin32_Init(g_hwnd)) {
        ImGui::DestroyContext(g_MainImGuiContext);
        g_MainImGuiContext = nullptr;
        CleanupDeviceD3D();
        return 1;
    }
    g_ImGuiWin32Initialized = true;
    if (!ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext)) {
        ImGui_ImplWin32_Shutdown();
        g_ImGuiWin32Initialized = false;
        ImGui::DestroyContext(g_MainImGuiContext);
        g_MainImGuiContext = nullptr;
        CleanupDeviceD3D();
        return 1;
    }
    g_ImGuiDx11Initialized = true;
#if !defined(FPSOVERLAY_UI_QA)
    StartLhwmInitializationThread();
#endif
    // Header link buttons are disabled in this build, so avoid decoding and
    // uploading their hidden textures.

    // ── Timing ──
    using Clock = std::chrono::high_resolution_clock;
    auto lastCpuTime = Clock::now();
    auto lastGpuTime = lastCpuTime;
    float cpuUsage = 0;
    GetCpuUsage(); // seed

    // ── Auto-start overlay if enabled ──
    if (g_Config.autoStart) {
        g_Pending = CMD_START_OVERLAY;
    }

    // ── Main loop ──
    MSG msg = {};
    OverlayDrawSchedule overlayDraw;
#if defined(FPSOVERLAY_UI_QA)
    const bool continuousDrawQa = commandLine && strstr(commandLine, "--qa-continuous-draw");
    unsigned long long qaDrawCount = 0;
#endif
    ULONGLONG autoSettingsTraceReadyTick = 0;
    bool autoSettingsTraceDone = false;
    ULONGLONG autoTrayTraceReadyTick = 0;
    bool autoTrayTraceDone = false;
    while (g_Running && g_Pending != CMD_EXIT)
    {
        while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                g_Running = false;
                break;
            }
            if (!msg.hwnd && msg.message == WM_APP_TRAY_COMMAND) {
                if (msg.wParam == IDM_SETTINGS)
                    QueueShowSettings();
                else if (msg.wParam == IDM_RESTORE_OVERLAY)
                    QueueOverlayRestore();
                else if (msg.wParam == IDM_COPY_DIAGNOSTIC_SUMMARY)
                    CopyDiagnosticSummaryToClipboard();
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
            if (g_Pending == CMD_EXIT) {
                g_Running = false;
                break;
            }
        }
        if (!g_Running || g_Pending == CMD_EXIT) break;
        // Session reports are rendered by their own native window. Keep the
        // current overlay/settings window untouched when a game ends.
        (void)g_FeatureRegistry.ConsumeGameSessionReportOpenRequest();
        if (g_PowerResumePending) {
            g_PowerResumePending = false;
            RestoreOverlayWindowAfterPowerResume();
            if (g_Mode == MODE_OVERLAY)
                ScheduleOverlayDisplayRefresh(750, "Windows power resume");
            if (HWND tray = g_trayHwnd.load(std::memory_order_acquire))
                PostMessageW(tray, WM_APP_TRAY_RESTORE, 0, 0);
            DelayLhwmReadsAfterResume();
        }
        MonitorAndRecoverEtwSession();
        ResumeLhwmReadsWhenReady();
        UpdatePowerRecoveryStatus();
        MonitorLhwmHealth();
        ProcessLhwmRescanRequest();
        PerformSensorRecoveryRestart();
        ApplyWmiCpuSnapshot();
        if (g_Mode != MODE_OVERLAY && g_D3DRecoveryPending && !RecoverD3DDevice()) {
            MsgWaitForMultipleObjectsEx(
                0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            continue;
        }
        g_trayOverlayVisible.store(g_OvlVisible, std::memory_order_relaxed);
        g_trayDesktopOnlyMode.store(g_Config.desktopOnlyMode,
                                    std::memory_order_relaxed);

        // Process commands after the message pump so tray/menu actions take effect
        // in this same iteration instead of waiting behind another VSync frame.
        if (g_Pending == CMD_START_OVERLAY) {
            g_Pending = CMD_NONE;
            SwitchToOverlay();
            continue;
        }
        if (autoSettingsTrace && g_Mode == MODE_OVERLAY && !autoSettingsTraceDone) {
            if (autoSettingsTraceReadyTick == 0)
                autoSettingsTraceReadyTick = GetTickCount64();
            if (GetTickCount64() - autoSettingsTraceReadyTick >= 2000) {
                autoSettingsTraceDone = true;
                StartSettingsTrace("diagnostic");
                g_SettingsTrace.foregroundMenuStartUs = PerfNowUs();
                g_SettingsTrace.foregroundMenuEndUs = PerfNowUs();
                QueueShowSettings();
            }
        }
        if (autoTrayTrace && g_Mode == MODE_OVERLAY && !autoTrayTraceDone &&
            g_trayHwnd.load(std::memory_order_acquire)) {
            if (autoTrayTraceReadyTick == 0)
                autoTrayTraceReadyTick = GetTickCount64();
            if (GetTickCount64() - autoTrayTraceReadyTick >= 2000) {
                autoTrayTraceDone = true;
                HWND tray = g_trayHwnd.load(std::memory_order_acquire);
                PostMessageW(tray, WM_TRAYICON, 1, MAKELPARAM(WM_RBUTTONUP, 1));
                try {
                    std::thread([tray]() {
                        Sleep(300);
                        PostMessageW(tray, WM_CANCELMODE, 0, 0);
                    }).detach();
                } catch (...) {
                    PostMessageW(tray, WM_CANCELMODE, 0, 0);
                }
            }
        }
        if (g_Pending == CMD_SHOW_SETTINGS) {
            g_SettingsTrace.commandStartUs = PerfNowUs();
            g_Pending = CMD_NONE;
            if (g_Mode == MODE_OVERLAY) {
                g_SettingsTrace.clickThroughStartUs = PerfNowUs();
                const bool settingsShown = ShowLiveSettingsWindow();
                g_SettingsTrace.clickThroughEndUs = PerfNowUs();
                g_SettingsTrace.foregroundSettingsStartUs = PerfNowUs();
                if (settingsShown)
                    SetForegroundWindow(g_LiveSettingsWindow.hwnd);
                g_SettingsTrace.foregroundSettingsEndUs = PerfNowUs();
                g_SettingsFirstFramePending = settingsShown;
                if (!settingsShown)
                    g_SettingsTrace.active = false;
            } else {
                SwitchToConfig();
            }
            g_SettingsTrace.commandEndUs = PerfNowUs();
        }

        FlushConfigIfDirty(false);

        static bool s_appliedLhwmCpuTempLift = false;
        if (g_lhwmInitFinished.load(std::memory_order_acquire) && !s_appliedLhwmCpuTempLift) {
            s_appliedLhwmCpuTempLift = true;
            if (g_lhwmAvailable && !g_lhwmCpuTempPath.empty())
                g_cpuTempAvailable = true;
        }

        // ══════════════════════════════════════════════════════════════
        // CONFIG MODE
        // ══════════════════════════════════════════════════════════════
        if (g_Mode == MODE_CONFIG)
        {
            if (IsIconic(g_hwnd)) {
                MsgWaitForMultipleObjectsEx(
                    0, nullptr, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }

            // ── Hotkey listener (runs even during config rendering) ──
            if (g_listeningFor != 0) {
                // Check if ESC was pressed to cancel
                if (GetAsyncKeyState(VK_ESCAPE) & 1) {
                    g_listeningFor = 0;
                } else {
                    for (int vk = 1; vk < 256; vk++) {
                        // Skip mouse buttons and modifier-only keys we don't want
                        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON) continue;
                        if (vk == VK_ESCAPE) continue;  // handled above
                        if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL) continue;
                        if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT) continue;
                        if (vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU) continue;  // Alt keys
                        
                        if (GetAsyncKeyState(vk) & 1) {
                            if (g_listeningFor == 1) g_Config.toggleKey = vk;
                            if (g_listeningFor == 2) g_Config.exitKey   = vk;
                            if (g_listeningFor == 3) g_Config.layoutSwitchKey = vk;
                            g_listeningFor = 0;
                            break;
                        }
                    }
                }
            }

            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();

            bool dashboardChanged = false;
            SettingsUi::PushTheme();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            if (GlassBackdrop::Settings(g_hwnd, g_Config.settingsGlass))
                ImGui::SetNextWindowBgAlpha(0.81f);
            ImGui::Begin("##cfg_dashboard", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();
            DrawSettingsDashboard(false, dashboardChanged);
            if (dashboardChanged)
                MarkConfigDirty();
            ImGui::End();
            SettingsUi::PopTheme();
            Present(0, 0, 0, 0);

#if 0
            SettingsUi::PushTheme();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(io.DisplaySize);
            ImGui::Begin("##cfg", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings);

            // ── Title ──
            const float headerY = ImGui::GetCursorPosY();
            ImGui::SetWindowFontScale(1.4f);
            ImGui::TextColored(ImVec4(.18f,.92f,1,1), "FPS Overlay");
            ImGui::SetWindowFontScale(1.0f);
            ImGui::SameLine(); ImGui::TextColored(ImVec4(.45f,.45f,.5f,1), " %s", APP_VERSION);

            const float titleRowBottom = ImGui::GetCursorPosY();
            const float headerButtonsW = CalcHeaderLinkButtonsWidth();
            const float headerButtonsH = CalcHeaderLinkButtonsHeight();
            const float headerButtonsX = ImGui::GetWindowContentRegionMax().x - headerButtonsW;
            DrawHeaderExternalLinkButtonsAt(headerButtonsX, headerY);

            const float headerButtonsBottom = headerY + headerButtonsH;
            float headerNextY = (titleRowBottom > headerButtonsBottom ? titleRowBottom : headerButtonsBottom) + 4.f;

            ImGui::SetCursorPosY(headerNextY);
            DrawDeveloperAttributionLine();
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetStyle().ItemSpacing.y);

            ImGui::Separator();

            // ── DISPLAY ──
            SettingsUi::BeginCard("##cfg_display", "显示项目", "选择覆盖层需要呈现的实时指标");
            ImGui::Checkbox("  FPS 计数器（游戏）", &g_Config.showFPS);
            if (!g_isAdmin) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(.9f,.4f,.2f,1), "（需要管理员权限）");
            }
            ImGui::Checkbox("  CPU 使用率", &g_Config.showCpuUsage);
            ImGui::Checkbox("  CPU 温度", &g_Config.showCpuTemp);
            ImGui::Checkbox("  CPU 功耗 (W)", &g_Config.showCpuPower);
            {
                const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
                const bool lhwmBad = !g_lhwmAvailable || g_lhwmCpuPowerPath.empty();
                if (lhwmBusy || lhwmBad) {
                    ImGui::SameLine();
                    ImGui::TextColored(lhwmBusy ? ImVec4(.55f,.55f,.58f,1) : ImVec4(.9f,.4f,.2f,1),
                                       lhwmBusy ? "（加载中...）" : "（不可用）");
                }
            }
            ImGui::Checkbox("  CPU 风扇转速 (RPM)", &g_Config.showCpuFan);
            {
                const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
                const bool lhwmBad = !g_lhwmAvailable || g_lhwmCpuFanPath.empty();
                if (lhwmBusy || lhwmBad) {
                    ImGui::SameLine();
                    ImGui::TextColored(lhwmBusy ? ImVec4(.55f,.55f,.58f,1) : ImVec4(.9f,.4f,.2f,1),
                                       lhwmBusy ? "（加载中...）" : "（不可用）");
                }
            }
            ImGui::Checkbox("  GPU 使用率", &g_Config.showGpuUsage);
            ImGui::Checkbox("  GPU 温度", &g_Config.showGpuTemp);
            {
                const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
                const bool lhwmBad = !g_lhwmAvailable || g_gpuCount == 0;
                if (lhwmBusy || lhwmBad) {
                    ImGui::SameLine();
                    ImGui::TextColored(lhwmBusy ? ImVec4(.55f,.55f,.58f,1) : ImVec4(.9f,.4f,.2f,1),
                                       lhwmBusy ? "（加载中...）" : "（不可用）");
                }
            }
            ImGui::Checkbox("  GPU 功耗 (W)", &g_Config.showGpuPower);
            {
                const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
                const bool lhwmBad = !g_lhwmAvailable || g_gpuCount == 0 || g_lhwmGpuPowerPath.empty();
                if (lhwmBusy || lhwmBad) {
                    ImGui::SameLine();
                    ImGui::TextColored(lhwmBusy ? ImVec4(.55f,.55f,.58f,1) : ImVec4(.9f,.4f,.2f,1),
                                       lhwmBusy ? "（加载中...）" : "（不可用）");
                }
            }
            ImGui::Checkbox("  GPU 风扇转速 (RPM)", &g_Config.showGpuFan);
            {
                const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
                const bool lhwmBad = !g_lhwmAvailable || g_gpuCount == 0 || g_lhwmGpuFanPath.empty();
                if (lhwmBusy || lhwmBad) {
                    ImGui::SameLine();
                    ImGui::TextColored(lhwmBusy ? ImVec4(.55f,.55f,.58f,1) : ImVec4(.9f,.4f,.2f,1),
                                       lhwmBusy ? "（加载中...）" : "（不可用）");
                }
            }
            ImGui::Checkbox("  系统风扇 / 第三风扇 (RPM)", &g_Config.showSystemFan);
            ImGui::Checkbox("  GPU 显存温度", &g_Config.showGpuMemTemp);
            ImGui::Checkbox("  硬盘温度", &g_Config.showDiskTemp);
            ImGui::Checkbox("  内存条温度", &g_Config.showMemoryTemp);
            ImGui::Checkbox("  显存百分比", &g_Config.showVRAMPercent);
            ImGui::Checkbox("  显存已用 / 总量", &g_Config.showVRAMUsage);
            if (!g_lhwmInitFinished.load(std::memory_order_acquire)) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(.55f,.55f,.58f,1), "（加载中...）");
            } else if (!g_lhwmAvailable || g_gpuCount == 0) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(.9f,.4f,.2f,1), "（不可用）");
            }
            ImGui::Checkbox("  内存百分比", &g_Config.showRAMPercent);
            ImGui::Checkbox("  内存已用 / 总量", &g_Config.showRAMUsage);
            ImGui::Checkbox("  网络下载速度", &g_Config.showNetworkDownload);
            ImGui::Checkbox("  网络上传速度", &g_Config.showNetworkUpload);
            ImGui::Checkbox("  显示进程名称", &g_Config.showProcessName);
            if (ImGui::IsItemHovered())
                TooltipWrapped("在覆盖层中显示当前追踪的游戏/进程名称（适用于所有布局）。");
            ImGui::Checkbox("  显示时间", &g_Config.showTime);
            if (ImGui::IsItemHovered())
                TooltipWrapped("在覆盖层中显示当前本地时间（适用于所有布局）。");
            if (g_Config.showTime) {
                ImGui::Indent(16.f);
                const char* timeFormats[] = { "24 小时制", "12 小时制 (AM/PM)" };
                ImGui::SetNextItemWidth(-1);
                ImGui::Combo("  时间格式", &g_Config.timeFormat, timeFormats, 2);
                ImGui::Checkbox("  显示秒数", &g_Config.timeShowSeconds);
                ImGui::Unindent(16.f);
            }
            SettingsUi::EndCard();

            // ── GPU SELECTION ──
            if (g_gpuCount > 0) {
                SettingsUi::BeginCard("##cfg_gpu_select", "GPU 选择", "选择界面主监控设备");
                
                // Build combo preview string
                const char* previewName = (g_Config.selectedGpu >= 0 && g_Config.selectedGpu < g_gpuCount) 
                    ? g_gpuList[g_Config.selectedGpu].name 
                    : "选择 GPU...";
                
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##gpuselect", previewName)) {
                    for (int i = 0; i < g_gpuCount; i++) {
                        bool isSelected = (g_Config.selectedGpu == i);
                        if (ImGui::Selectable(g_gpuList[i].name, isSelected)) {
                            SelectGpu(i);
                        }
                        if (isSelected) {
                            ImGui::SetItemDefaultFocus();
                        }
                    }
                    ImGui::EndCombo();
                }
                
                if (g_gpuCount > 1) {
                    SettingsUi::Muted("检测到多个 GPU，请选择要监控的设备");
                }
                SettingsUi::EndCard();
            }

            // ── FREQUENCY (sparklines; LHWM clock sensors) ──
            SettingsUi::BeginCard("##cfg_frequency", "频率传感器", "CPU 与 GPU 核心时钟来源");
            if (!g_lhwmInitFinished.load(std::memory_order_acquire)) {
                ImGui::TextColored(ImVec4(.55f,.55f,.58f,1), "正在初始化 LibreHardwareMonitor...");
            } else if (!g_lhwmAvailable) {
                ImGui::TextColored(ImVec4(.55f,.55f,.58f,1), "需要 LibreHardwareMonitor。");
            } else {
                ImGui::Checkbox("  显示 CPU 频率", &g_Config.showCpuFreq);
                if (g_Config.showCpuFreq) {
                    ImGui::Indent();
                    const char* cpuPrev = "（选择传感器）";
                    for (const auto& o : g_cpuClockOpts) {
                        if (strcmp(g_Config.cpuFreqPath, o.second.c_str()) == 0) {
                            cpuPrev = o.first.c_str();
                            break;
                        }
                    }
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##cpuclkcombo", cpuPrev)) {
                        for (const auto& o : g_cpuClockOpts) {
                            bool isSel = (strcmp(g_Config.cpuFreqPath, o.second.c_str()) == 0);
                            if (ImGui::Selectable(o.first.c_str(), isSel))
                                snprintf(g_Config.cpuFreqPath, sizeof(g_Config.cpuFreqPath), "%s", o.second.c_str());
                            if (isSel) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    if (g_cpuClockOpts.empty())
                        ImGui::TextColored(ImVec4(.85f,.45f,.35f,1), "  未找到 CPU 频率传感器。");
                    ImGui::Unindent();
                }

                ImGui::Checkbox("  显示 GPU 核心频率", &g_Config.showGpuCoreFreq);
                if (g_Config.showGpuCoreFreq && g_gpuCount > 0) {
                    ImGui::Indent();
                    GpuInfo& gg = g_gpuList[g_Config.selectedGpu];
                    const char* gpPrev = "（选择传感器）";
                    for (const auto& o : gg.coreClockOpts) {
                        if (strcmp(g_Config.gpuCoreFreqPath, o.second.c_str()) == 0) {
                            gpPrev = o.first.c_str();
                            break;
                        }
                    }
                    ImGui::SetNextItemWidth(-1);
                    if (ImGui::BeginCombo("##gpclkcombo", gpPrev)) {
                        for (const auto& o : gg.coreClockOpts) {
                            bool isSel = (strcmp(g_Config.gpuCoreFreqPath, o.second.c_str()) == 0);
                            if (ImGui::Selectable(o.first.c_str(), isSel))
                                snprintf(g_Config.gpuCoreFreqPath, sizeof(g_Config.gpuCoreFreqPath), "%s", o.second.c_str());
                            if (isSel) ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }
                    if (gg.coreClockOpts.empty())
                        ImGui::TextColored(ImVec4(.85f,.45f,.35f,1), "  此 GPU 未找到核心频率传感器。");
                    ImGui::Unindent();
                }
            }
            SettingsUi::EndCard();

            // ── POSITION ──
            SettingsUi::BeginCard("##cfg_position", "覆盖层位置");
            int prevPos = g_Config.position;
            ImGui::RadioButton("左上", &g_Config.position, POS_TOP_LEFT);
            ImGui::SameLine(0, 16);
            ImGui::RadioButton("上方居中", &g_Config.position, POS_TOP_CENTER);
            ImGui::SameLine(0, 16);
            ImGui::RadioButton("右上", &g_Config.position, POS_TOP_RIGHT);
            ImGui::RadioButton("左下", &g_Config.position, POS_BOTTOM_LEFT);
            ImGui::SameLine(0, 16);
            ImGui::RadioButton("下方居中", &g_Config.position, POS_BOTTOM_CENTER);
            ImGui::SameLine(0, 16);
            ImGui::RadioButton("右下", &g_Config.position, POS_BOTTOM_RIGHT);
            // Reset custom position when corner preset is changed
            if (g_Config.position != prevPos) {
                g_Config.customX = -1.0f;
                g_Config.customY = -1.0f;
            }
            ImGui::Spacing();
            SettingsUi::Muted("按住 CTRL 可拖动覆盖层或右键打开菜单");
            SettingsUi::EndCard();

            // ── LAYOUT ──
            SettingsUi::BeginCard("##cfg_layout", "布局与外观", "游戏加加横向布局内部结构保持不变");
            ImGui::RadioButton("  垂直排列（默认）", &g_Config.layoutStyle, LAYOUT_VERTICAL);
            ImGui::RadioButton("  水平紧凑", &g_Config.layoutStyle, LAYOUT_HORIZONTAL);
            ImGui::RadioButton("  Steam 风格栏", &g_Config.layoutStyle, LAYOUT_STEAM);
            ImGui::RadioButton("  游戏加加风格", &g_Config.layoutStyle, LAYOUT_GAMEPP);
            if (ImGui::IsItemHovered())
                TooltipWrapped(
                    "黑色栏位，带 Steam 风格的 FPS / CPU / GPU 标签。\n"
                    "显示内容与水平紧凑布局一致（温度、显存/内存详情、进程名）。\n"
                    "100% 大小时文字比例与垂直/水平布局一致。");
            if (g_Config.layoutStyle == LAYOUT_GAMEPP) {
                ImGui::Indent(16.f);
                const char* presets[] = { "480", "720", "1080", "2K", "4K" };
                ImGui::TextColored(ImVec4(.55f,.70f,.95f,1), "字体大小");
                for (int i = 0; i < 5; ++i) {
                    if (i > 0) ImGui::SameLine(0, 14.f);
                    ImGui::RadioButton(presets[i], &g_Config.gameppFontPreset, i);
                }
                ImGui::SliderInt("刷新时间 (ms)", &g_Config.refreshMs, 250, 5000, "%d");
                int snap = g_Config.monitorSnap ? 1 : 0;
                if (ImGui::RadioButton("吸附开启", &snap, 1)) g_Config.monitorSnap = true;
                ImGui::SameLine(0, 18.f);
                if (ImGui::RadioButton("吸附关闭", &snap, 0)) g_Config.monitorSnap = false;
                ImGui::Unindent(16.f);
            }
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(.55f,.70f,.95f,1), "覆盖层大小");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##ovscale", &g_Config.overlayScale, 50, 200, "%d%%");
            if (ImGui::IsItemHovered())
                TooltipWrapped(
                    "调整垂直、水平和 Steam 风格布局的文字与间距。\n"
                    "在覆盖层上按住 CTRL 并拖动即可移动。");
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(.55f,.70f,.95f,1), "覆盖层不透明度");
            ImGui::Spacing();
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##opac", &g_Config.opacity, 30, 100, "%d%%");
            if (ImGui::IsItemHovered())
                TooltipWrapped("所有布局的背景透明度（默认 85%）。");
            SettingsUi::EndCard();
             
            // ── TEMPERATURE UNIT ──
            SettingsUi::BeginCard("##cfg_temperature", "温度单位");
            int tempUnit = g_Config.useFahrenheit ? 1 : 0;
            if (ImGui::RadioButton("摄氏度", &tempUnit, 0)) g_Config.useFahrenheit = false;
            ImGui::SameLine(0,24);
            if (ImGui::RadioButton("华氏度", &tempUnit, 1)) g_Config.useFahrenheit = true;
            SettingsUi::EndCard();

            // ── HOTKEYS ──
            SettingsUi::BeginCard("##cfg_hotkeys", "快捷键", "按 ESC 可取消录制");

            // Toggle key
            ImGui::Text("显示/隐藏：");
            ImGui::SameLine(120);
            if (g_listeningFor == 1) {
                ImGui::TextColored(ImVec4(1,.8f,.2f,1), "请按任意键...  ");
                ImGui::SameLine();
                if (ImGui::SmallButton("取消##1")) g_listeningFor = 0;
            } else {
                ImGui::Text("%-12s", GetKeyName(g_Config.toggleKey));
                ImGui::SameLine();
                if (ImGui::SmallButton("更改##1")) g_listeningFor = 1;
            }

            // Exit key
            ImGui::Text("退出：");
            ImGui::SameLine(120);
            if (g_listeningFor == 2) {
                ImGui::TextColored(ImVec4(1,.8f,.2f,1), "请按任意键...  ");
                ImGui::SameLine();
                if (ImGui::SmallButton("取消##2")) g_listeningFor = 0;
            } else {
                ImGui::Text("%-12s", GetKeyName(g_Config.exitKey));
                ImGui::SameLine();
                if (ImGui::SmallButton("更改##2")) g_listeningFor = 2;
            }

            ImGui::Text("切换布局：");
            ImGui::SameLine(120);
            if (g_listeningFor == 3) {
                ImGui::TextColored(ImVec4(1,.8f,.2f,1), "请按任意键...  ");
                ImGui::SameLine();
                if (ImGui::SmallButton("取消##3")) g_listeningFor = 0;
            } else {
                ImGui::Text("%-12s", GetKeyName(g_Config.layoutSwitchKey));
                ImGui::SameLine();
                if (ImGui::SmallButton("更改##3")) g_listeningFor = 3;
            }
            SettingsUi::EndCard();

            // ── STARTUP ──
            SettingsUi::BeginCard("##cfg_startup", "启动行为");
            DrawWindowsStartupToggle();
            ImGui::Checkbox("  启动时直接显示覆盖层", &g_Config.autoStart);
            if (ImGui::IsItemHovered())
                TooltipWrapped("下次跳过此设置窗口，直接启动覆盖层。");
            ImGui::Checkbox("  仅桌面显示", &g_Config.desktopOnlyMode);
            if (ImGui::IsItemHovered())
                TooltipWrapped("前台应用铺满屏幕时自动隐藏监测，退出全屏后自动恢复。");
            ImGui::Checkbox("  视频全屏时隐藏监测",
                            &g_Config.videoFullscreenDetectionEnabled);
            if (ImGui::IsItemHovered())
                TooltipWrapped(
                    "仅桌面显示开启时生效：必须同时识别到媒体进程正在播放和全屏"
                    "窗口，才会隐藏；只打开 B 站客户端、窗口播放或暂停不会隐藏。");
            SettingsUi::Muted("开机自启动使用用户登录计划任务，并以最高权限运行。");
            SettingsUi::EndCard();

            // ── HARDWARE ──
            SettingsUi::BeginCard("##cfg_hardware", "硬件与诊断");
            ImGui::TextColored(ImVec4(.50f,.50f,.55f,1), "CPU:  %s", g_cpuName);
            ImGui::TextColored(ImVec4(.50f,.50f,.55f,1), "GPU:  %s", g_gpuName);
            if (ImGui::Button("复制诊断摘要##cfg_copy_diag")) {
                if (!CopyDiagnosticSummaryToClipboard())
                    MessageBoxA(g_hwnd, "复制诊断摘要失败。", "FPS Overlay",
                                MB_OK | MB_ICONERROR | MB_TOPMOST);
            }
            ImGui::SameLine();
            if (ImGui::Button("导出诊断包##cfg_diag")) {
                std::wstring diagnosticDirectory;
                if (ExportDiagnosticsPackage(diagnosticDirectory)) {
                    ShellExecuteW(nullptr, L"open", diagnosticDirectory.c_str(),
                                  nullptr, nullptr, SW_SHOWNORMAL);
                } else {
                    MessageBoxA(g_hwnd, "导出诊断包失败。", "FPS Overlay",
                                MB_OK | MB_ICONERROR | MB_TOPMOST);
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("手动安装 PawnIO##cfg_pawnio")) {
                bool ok = ExtractAndRunPawnIOSetup();
                MessageBoxW(g_hwnd,
                    ok ? L"PawnIO 安装程序已运行完成。若硬件数据仍不可用，请手动重启电脑后再试。"
                       : L"PawnIO 安装程序运行失败。程序仍会继续运行，读不到的数据会显示 N/A。",
                    L"FPS Overlay", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING) | MB_TOPMOST);
            }
            SettingsUi::EndCard();

            SettingsUi::Subsection("提醒与功耗", "温度、低帧率、自动显示和笔记本功耗功能");
            g_FeatureRegistry.DrawSettings(g_FeatureContext);

            // ── START BUTTON ──
            ImGui::Spacing(); ImGui::Spacing(); ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Button,        ImVec4(.04f,.42f,.62f,1));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,  ImVec4(.08f,.63f,.82f,1));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,   ImVec4(.34f,.18f,.68f,1));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8);
            const bool lhwmBusy = !g_lhwmInitFinished.load(std::memory_order_acquire);
            const char* startBtnLabel = lhwmBusy ? "正在初始化 LibreHardwareMonitor..." : "启动覆盖层";
            ImGui::BeginDisabled(lhwmBusy);
            if (ImGui::Button(startBtnLabel, ImVec2(ImGui::GetContentRegionAvail().x, 42)))
                g_Pending = CMD_START_OVERLAY;
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);

            ImGui::End();
            SettingsUi::PopTheme();
            Present(0.08f, 0.08f, 0.10f, 1);
#endif
        }

        // ══════════════════════════════════════════════════════════════
        // OVERLAY MODE
        // ══════════════════════════════════════════════════════════════
        else
        {
            if (g_LiveSettingsRestorePending) {
                FinishClosingLiveSettings();
                continue;
            }

            // Track the current key state ourselves. The Win32 "recently pressed"
            // bit is shared and may be consumed by the foreground application.
            static int s_visibilityHotkey = 0;
            static bool s_visibilityKeyDown = false;
            const int visibilityHotkey = g_Config.toggleKey;
            const bool visibilityKeyDown =
                (GetAsyncKeyState(visibilityHotkey) & 0x8000) != 0;
            const bool visibilityKeyPressed =
                visibilityHotkey == s_visibilityHotkey &&
                visibilityKeyDown && !s_visibilityKeyDown;
            s_visibilityHotkey = visibilityHotkey;
            s_visibilityKeyDown = visibilityKeyDown;
            if (g_ShowLiveSettings || g_listeningFor != 0) {
                UpdateHotkeyCapture();
            } else {
                if (visibilityKeyPressed)
                    SetOverlayVisibility(!g_OvlVisible, "visibility hotkey");
                if (GetAsyncKeyState(g_Config.layoutSwitchKey) & 1)
                    CycleOverlayLayout();
                if (GetAsyncKeyState(g_Config.exitKey) & 1)
                    { g_Running = false; break; }
            }

            // ── Update target PID (foreground window's process) ──
            DWORD currentPid = g_targetPid.load(std::memory_order_relaxed);
            static ULONGLONG s_lastForegroundPoll = 0;
            static DWORD s_pendingTargetPid = 0;
            static ULONGLONG s_pendingTargetSince = 0;
            static ULONGLONG s_lastTargetEvidenceTick = 0;
            const ULONGLONG foregroundNow = GetTickCount64();
            if (foregroundNow - s_lastForegroundPoll >= 250) {
                s_lastForegroundPoll = foregroundNow;
                const DWORD previousTargetPid = currentPid;
                ForegroundSnapshot foreground = CaptureForegroundSnapshot();
                // Even a null/shell foreground must invalidate any previous result.
                foreground.videoFullscreen = g_videoFullscreenDetector.IsVideoFullscreen(
                    foreground.window, foreground.pid, foreground.exeName, foreground.fullscreenClient);
                const DWORD fgPid = foreground.pid;
                bool foregroundBlocksGameTarget = false;
                const bool foregroundStrongGame =
                    foreground.likelyGameWindow && foreground.strongGame;
                const bool foregroundKnownDesktop = foreground.knownDesktop;
                bool gameDisplayActive = false;
                DWORD proposedPid = 0;
                bool proposedImmediate = false;
                const char* proposedReason = nullptr;
                char proposedExe[320] = {};
                if (foreground.likelyGameWindow) {
                    foregroundBlocksGameTarget =
                        foregroundKnownDesktop && !foregroundStrongGame &&
                        foreground.fullscreen;
                    if (foregroundStrongGame) {
                        proposedPid = fgPid;
                        proposedImmediate = true;
                        proposedReason = "foreground strong game";
                        snprintf(proposedExe, sizeof(proposedExe), "%s",
                                 foreground.exeName);
                    }
                }

                DWORD autoPid = 0;
                float autoFps = 0.0f;
                GetFreshAutoGameCandidate(&autoPid, &autoFps);
                char autoExe[320] = {};
                bool autoStrongGame = false;
                if (!foregroundBlocksGameTarget && autoPid != 0 && autoFps >= 12.0f) {
                    if (autoPid == foreground.pid && foreground.likelyGameWindow) {
                        autoStrongGame = foregroundStrongGame;
                        if (autoStrongGame)
                            snprintf(autoExe, sizeof(autoExe), "%s", foreground.exeName);
                    } else {
                        autoStrongGame = IsStrongGameProcess(
                            autoPid, autoExe, sizeof(autoExe));
                    }
                }
                const bool sustainedUnknownForeground =
                    !foregroundBlocksGameTarget && !foregroundKnownDesktop &&
                    foreground.likelyGameWindow &&
                    foreground.borderlessFullscreen &&
                    fgPid != 0 && autoPid == fgPid && autoFps >= 20.0f;
                if (proposedPid == 0 && (autoStrongGame || sustainedUnknownForeground)) {
                    proposedPid = autoPid;
                    proposedImmediate = autoStrongGame;
                    proposedReason = autoStrongGame
                        ? "active ETW game target"
                        : "sustained foreground ETW target";
                    if (autoExe[0])
                        snprintf(proposedExe, sizeof(proposedExe), "%s", autoExe);
                }

                if (proposedPid == 0 && !foregroundBlocksGameTarget &&
                    RecentGameStillUsable(foregroundNow, 120000)) {
                    const float directFps = GetFreshGameFps();
                    if (autoPid == g_RecentGamePid || autoFps >= 12.0f || directFps >= 1.0f) {
                        proposedPid = g_RecentGamePid;
                        proposedReason = "recent game target hold";
                    }
                }

                const float directFps = GetFreshGameFps();
                if (previousTargetPid != 0 && directFps >= 1.0f)
                    s_lastTargetEvidenceTick = foregroundNow;

                const bool previousTargetExcluded =
                    previousTargetPid != 0 &&
                    IsUserExcludedGameProcess(g_targetProcessName);
                if (previousTargetExcluded) {
                    currentPid = 0;
                    proposedPid = 0;
                    g_DiscardExcludedGameSession = true;
                    g_DiscardExcludedGameSessionPid = previousTargetPid;
                    s_pendingTargetPid = 0;
                    s_pendingTargetSince = 0;
                    s_lastTargetEvidenceTick = 0;
                    if (g_RecentGamePid == previousTargetPid) {
                        g_RecentGamePid = 0;
                        g_RecentGameSeenTick = 0;
                        g_RecentGameExe[0] = '\0';
                    }
                } else if (foregroundBlocksGameTarget) {
                    currentPid = 0;
                    s_pendingTargetPid = 0;
                    s_pendingTargetSince = 0;
                } else if (proposedPid == previousTargetPid && proposedPid != 0) {
                    currentPid = proposedPid;
                    s_lastTargetEvidenceTick = foregroundNow;
                    s_pendingTargetPid = 0;
                    s_pendingTargetSince = 0;
                } else if (previousTargetPid == 0 && proposedPid != 0 && proposedImmediate) {
                    currentPid = proposedPid;
                    s_lastTargetEvidenceTick = foregroundNow;
                    s_pendingTargetPid = 0;
                    s_pendingTargetSince = 0;
                } else if (proposedPid != 0 && proposedPid != previousTargetPid) {
                    if (s_pendingTargetPid != proposedPid) {
                        s_pendingTargetPid = proposedPid;
                        s_pendingTargetSince = foregroundNow;
                    }
                    const ULONGLONG requiredStableMs = previousTargetPid == 0 ? 1000 : 1500;
                    if (foregroundNow - s_pendingTargetSince >= requiredStableMs) {
                        currentPid = proposedPid;
                        s_lastTargetEvidenceTick = foregroundNow;
                        s_pendingTargetPid = 0;
                        s_pendingTargetSince = 0;
                    } else {
                        currentPid = previousTargetPid;
                    }
                } else if (previousTargetPid != 0 &&
                           IsProcessAlive(previousTargetPid) &&
                           s_lastTargetEvidenceTick != 0 &&
                           foregroundNow - s_lastTargetEvidenceTick < 3000) {
                    currentPid = previousTargetPid;
                } else {
                    currentPid = 0;
                    s_pendingTargetPid = 0;
                    s_pendingTargetSince = 0;
                }

                g_targetPid.store(currentPid, std::memory_order_relaxed);
                if (currentPid != 0 && currentPid == proposedPid) {
                    if (proposedExe[0])
                        RememberRecentGame(currentPid, proposedExe);
                    else
                        RefreshRecentGame(currentPid);
                    RememberGameOverlayDisplay(
                        currentPid, proposedReason ? proposedReason : "stable game target");
                    gameDisplayActive = true;
                } else if (currentPid != 0 &&
                           g_GameOverlayDisplayActive &&
                           g_GameOverlayDisplayPid == currentPid) {
                    gameDisplayActive = true;
                }
                if (foregroundBlocksGameTarget || !gameDisplayActive)
                    ClearGameOverlayDisplay();

                const bool wasAutoHidden = g_FullscreenAutoHidden;
                const DesktopVisibilityState previousState = g_DesktopVisibilityState;
                UpdateDesktopVisibilityDecision(foreground);
                if (wasAutoHidden != g_FullscreenAutoHidden ||
                    previousState != g_DesktopVisibilityState) {
                    const bool foregroundVideoPlaying =
                        g_Config.videoFullscreenDetectionEnabled &&
                        g_videoFullscreenDetector.HasActivePlayback(foreground.pid);
                    LogLine("Desktop-only decision: pid=%lu exe=%s state=%d hidden=%s videoMode=%d videoPlaying=%d videoFullscreen=%d reason=%s fps=%.1f autoPid=%lu autoFps=%.1f recentGame=%lu target=%lu gameDisplay=%d",
                            (unsigned long)g_DesktopForegroundPid,
                            g_DesktopForegroundExe[0] ? g_DesktopForegroundExe : "N/A",
                            (int)g_DesktopVisibilityState,
                            g_FullscreenAutoHidden ? "yes" : "no",
                            g_Config.videoFullscreenDetectionEnabled ? 1 : 0,
                            foregroundVideoPlaying ? 1 : 0,
                            foreground.videoFullscreen ? 1 : 0,
                            g_DesktopVisibilityReason,
                            GetFreshGameFps(),
                            (unsigned long)autoPid,
                            autoFps,
                            (unsigned long)g_RecentGamePid,
                            (unsigned long)currentPid,
                            g_GameOverlayDisplayActive ? 1 : 0);
                }
            }
            
            // ── Reset FPS when target app changes or closes ──
            if (currentPid != 0 && currentPid != g_lastTargetPid) {
                // Update process name
                GetProcessName(currentPid, g_targetProcessName, sizeof(g_targetProcessName));
                ResetGameFpsForTargetChange();
                g_lastTargetPid = currentPid;
                LogLine("Target process changed: pid=%lu name=%s",
                        (unsigned long)currentPid,
                        g_targetProcessName[0] ? g_targetProcessName : "N/A");
            }
            if (currentPid == 0 && g_lastTargetPid != 0) {
                LogLine("Target process cleared: previous pid=%lu",
                        (unsigned long)g_lastTargetPid);
                g_targetProcessName[0] = '\0';
                ResetGameFpsForTargetChange();
                g_lastTargetPid = 0;
            }
            // Also check if the process is still alive. Do not do this every frame:
            // OpenProcess can become expensive while the live settings panel is active.
            static ULONGLONG s_lastTargetAliveCheck = 0;
            const ULONGLONG aliveNow = GetTickCount64();
            if (g_lastTargetPid != 0 && aliveNow - s_lastTargetAliveCheck >= 1000) {
                s_lastTargetAliveCheck = aliveNow;
                if (!IsProcessAlive(g_lastTargetPid)) {
                    g_targetPid.store(0, std::memory_order_relaxed);
                    g_targetProcessName[0] = '\0';
                    ResetGameFpsForTargetChange();
                    g_lastTargetPid = 0;
                    ClearGameOverlayDisplay();
                }
            }

            // ── Periodic metrics (once/sec) ──
            // Skip ALL stats reading while dragging for maximum smoothness
            static float cachedRamUsed = 0, cachedRamTotal = 1;
            auto now = Clock::now();

            if (g_isDragging &&
                (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
                g_isDragging = false;
            }

            if (!g_isDragging) {
                const bool powerComparisonRecording =
                    g_FeatureRegistry.IsPowerComparisonRecording();
                const bool gameReportNeedsSensorPolling =
                    g_FeatureRegistry.GameSessionReportNeedsSensorPolling();
                static bool wasPowerComparisonRecording = false;
                if (powerComparisonRecording && !wasPowerComparisonRecording) {
                    lastCpuTime = now - std::chrono::seconds(10);
                    lastGpuTime = now - std::chrono::seconds(10);
                    // Preserve the mailbox tick/sequence pair across recordings.
                }
                wasPowerComparisonRecording = powerComparisonRecording;
                const float refreshSec = powerComparisonRecording
                    ? 0.25f
                    : (float)g_Config.refreshMs / 1000.0f;
                const bool pauseHeavySensors =
                    g_listeningFor != 0 &&
                    !powerComparisonRecording && !gameReportNeedsSensorPolling;
                float cpuElapsed = std::chrono::duration<float>(now - lastCpuTime).count();
                if (cpuElapsed >= refreshSec) {
                    cpuUsage = GetCpuUsage();
                    // Poll CPU temp - prefer LHWM over WMI
                    if (!pauseHeavySensors) {
                        if (g_lhwmAvailable && !g_lhwmCpuTempPath.empty() &&
                            g_lhwmCpuTemp > 0.0f) {
                            g_cpuTemp = g_lhwmCpuTemp;
                            g_cpuTempAvailable = true;
                        } else {
                            RequestWmiCpuPoll();
                        }
                    }
                    lastCpuTime = now;
                }

                float gpuElapsed = std::chrono::duration<float>(now - lastGpuTime).count();
                if (gpuElapsed >= refreshSec) {
                    if (powerComparisonRecording) {
                        ScheduleComparisonPowerPoll();
                    } else {
                        // Poll LHWM first (covers AMD, Intel, NVIDIA)
                        if (!pauseHeavySensors && g_lhwmAvailable &&
                            !g_comparisonPowerPollInFlight.load(std::memory_order_acquire)) {
                            ScheduleAsyncLHWMStatsPoll();
                        }
                        if (!pauseHeavySensors) {
                            PollExternalPowerStats();
                            PollWindowsPowerCounters();
                            g_externalPowerPollTick = GetTickCount64();
                        }
                    }
                    lastGpuTime = now;
                    
                }

                // ── RAM ──
                static ULONGLONG s_lastRamPoll = 0;
                const ULONGLONG ramNow = GetTickCount64();
                const int ramRefreshMs =
                    powerComparisonRecording ? 250 : (std::max)(250, g_Config.refreshMs);
                if (s_lastRamPoll == 0 || ramNow - s_lastRamPoll >=
                    (ULONGLONG)ramRefreshMs) {
                    s_lastRamPoll = ramNow;
                    MEMORYSTATUSEX mem = {}; mem.dwLength = sizeof(mem);
                    if (GlobalMemoryStatusEx(&mem)) {
                        cachedRamUsed  = (float)(mem.ullTotalPhys - mem.ullAvailPhys) / (1024.f*1024.f*1024.f);
                        cachedRamTotal = (float)(mem.ullTotalPhys)                    / (1024.f*1024.f*1024.f);
                    }
                }

                static ULONGLONG s_lastNetworkPoll = 0;
                const ULONGLONG networkNow = GetTickCount64();
                if ((g_Config.showNetworkDownload || g_Config.showNetworkUpload) &&
                    (s_lastNetworkPoll == 0 || networkNow - s_lastNetworkPoll >= 500)) {
                    s_lastNetworkPoll = networkNow;
                    UpdateNetworkRates();
                }

                static auto lastClockFallbackPoll = Clock::now();
                const float clockFallbackElapsed =
                    std::chrono::duration<float>(now - lastClockFallbackPoll).count();
                const float clockFallbackRefreshSec =
                    (std::max)(0.5f, (float)g_Config.refreshMs / 1000.0f);
                if (!powerComparisonRecording && !pauseHeavySensors &&
                    !g_lhwmAvailable.load(std::memory_order_acquire) &&
                    clockFallbackElapsed >= clockFallbackRefreshSec) {
                    lastClockFallbackPoll = now;
                    g_cpuClockMHz = g_Config.showCpuFreq
                        ? QueryCpuClockMHzFallback() : 0.0f;
                    g_gpuCoreClockMHz = 0.0f;
                    SparkPush(g_cpuSpark, g_cpuSparkN, FREQ_SPARK_LEN,
                              g_cpuClockMHz > 0.0f ? g_cpuClockMHz : 0.0f);
                    SparkPush(g_gpuSpark, g_gpuSparkN, FREQ_SPARK_LEN, 0.0f);
                }
            }
            ApplyAsyncLHWMStatsSnapshot();
            ApplyComparisonPowerPollSnapshot();
            
            // Use cached values (updated when not dragging)
            float ramUsed = cachedRamUsed;
            float ramTotal = cachedRamTotal;

            // ── Game FPS (selected provider with Legacy fallback) ──
            float gameFps = GetFreshGameFps();
            if (gameFps <= 0.0f) {
                DWORD autoPid = 0;
                float autoFps = 0.0f;
                GetFreshAutoGameCandidate(&autoPid, &autoFps);
                const DWORD selectedPid =
                    g_targetPid.load(std::memory_order_relaxed);
                if (autoFps > 0.0f && autoPid != 0 && autoPid == selectedPid) {
                    gameFps = autoFps;
                    static DWORD s_lastAutoNamePid = 0;
                    if (autoPid != s_lastAutoNamePid && g_targetProcessName[0] == '\0') {
                        GetProcessName(autoPid, g_targetProcessName, sizeof(g_targetProcessName));
                        s_lastAutoNamePid = autoPid;
                    }
                }
            }
            const auto fpsSnapshot = g_currentTelemetrySnapshot;
            const int frameSourceKey = fpsSnapshot
                ? static_cast<int>(fpsSnapshot->requestedFrameMode) * 10 +
                    static_cast<int>(fpsSnapshot->activeFrameSource) * 2 +
                    (fpsSnapshot->frameProviderFallbackActive ? 1 : 0)
                : 0;
            const float averageFps = UpdateRollingAverageFps(
                gameFps, g_targetPid.load(std::memory_order_relaxed),
                frameSourceKey);
            const float displayFps =
                g_Config.useAverageFPS && averageFps > 0.0f ? averageFps : gameFps;

            // ── Handle CTRL key for dragging / right-click menu ──
            // Only respond to CTRL when cursor is hovering over the overlay
            UpdateFeatureContext(gameFps, cpuUsage, ramUsed, ramTotal);
            g_FeatureRegistry.Update(g_FeatureContext);
            LogPowerModelSnapshot(g_FeatureContext);
            if (g_FeatureContext.hasOverlayVisibilityRequest) {
                SetOverlayVisibility(g_FeatureContext.requestOverlayVisible, "game auto-overlay");
            }

            if ((g_OverlayHostRecoveryPending || !g_hwnd || !IsWindow(g_hwnd)) &&
                !RecoverOverlayHostWindow()) {
                g_isDragging = false;
                g_overlayDrag = {};
                MsgWaitForMultipleObjectsEx(0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }
            RenderLiveSettingsWindow();
            if (g_LiveSettingsRestorePending) {
                FinishClosingLiveSettings();
                continue;
            }

            // Monitoring and Feature updates above must continue while the
            // transparent window is hidden. Only skip window placement and
            // rendering so active game reports retain a complete timeline.
            if (g_OverlayRestoreRequested) {
                g_OverlayRestoreRequested = false;
                SetOverlayVisibility(true, "tray restore");
                ScheduleOverlayDisplayRefresh(0, "tray restore");
                LogLine("Overlay restore requested from tray: autoHidden=%d reason=%s",
                        g_FullscreenAutoHidden ? 1 : 0, g_DesktopVisibilityReason);
            }
            const bool effectiveOverlayVisible =
                g_OvlVisible && !g_FullscreenAutoHidden;
            const bool windowRestored =
                SyncOverlayWindowVisibility(g_hwnd, effectiveOverlayVisible);
            if (!effectiveOverlayVisible) {
                overlayDraw.Reset();
                g_overlayDrag = {};
                g_isDragging = false;
                g_OverlayOccludedSince = 0;
                g_OverlayOcclusionRecoveryAttempted = false;
                MsgWaitForMultipleObjectsEx(
                    0, nullptr, g_ShowLiveSettings ? 16 : 50,
                    QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }

            HWND placementFg = GetForegroundWindow();
            const DWORD placementTargetPid =
                g_targetPid.load(std::memory_order_relaxed);
            const bool gameMonitor =
                g_GameOverlayDisplayActive ||
                g_DesktopVisibilityState == DESKTOP_VISIBILITY_GAME;
            const bool refreshDisplay = RefreshOverlayRenderingIfDue();
            if (windowRestored)
                LogLine("Overlay window restored without activation: hwnd=%p", g_hwnd);
            const bool recoveringDevice = g_D3DRecoveryPending;
            if (recoveringDevice && !RecoverD3DDevice()) {
                MsgWaitForMultipleObjectsEx(
                    0, nullptr, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }
            UpdateOverlayHostWindow(gameMonitor, placementFg,
                                    placementTargetPid, windowRestored || refreshDisplay);
            if (g_D3DRecoveryPending)
                continue;

            POINT cursorPt; GetCursorPos(&cursorPt);
            bool cursorOverOverlay = OverlayContainsScreenPoint(g_hwnd, cursorPt);
            bool ctrlKeyDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool leftMouseDown = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            
            // Track interaction and drag state separately
            // - interactionActive: controls click-through and window flags
            // - g_isDragging: controls VSync after the pointer crosses the drag threshold
            static bool interactionActive = false;
            
            // Reset drag state when mouse released
            if (!leftMouseDown) {
                g_isDragging = false;
            }
            
            // Enter interaction mode: Ctrl held AND cursor over overlay
            if (ctrlKeyDown && cursorOverOverlay) {
                interactionActive = true;
            }
            // Exit interaction mode: Ctrl released, OR (cursor left overlay AND not actively interacting)
            else if (!ctrlKeyDown) {
                interactionActive = false;
                g_isDragging = false;
            }
            else if (!cursorOverOverlay && !leftMouseDown) {
                // Only exit if cursor left AND not holding mouse button
                interactionActive = false;
            }
            // While mouse is held, stay in interaction mode regardless of cursor position
            
            bool ctrlHeld = interactionActive || g_overlayDrag.active;
            const bool wantsOverlayInput = ctrlHeld;
            
            // Manage click-through state
            // IMPORTANT: Don't re-enable click-through while mouse button is held
            // (this would interrupt an ongoing drag operation)
            static bool wasCtrlHeld = false;
            if (wantsOverlayInput && !wasCtrlHeld) {
                // Entering interaction mode - disable click-through
                SetClickThrough(false);
                wasCtrlHeld = true;
            } else if (!wantsOverlayInput && wasCtrlHeld && !leftMouseDown) {
                // Exiting interaction mode - re-enable click-through only if mouse is released
                SetClickThrough(true);
                wasCtrlHeld = false;
            }
            
            // Right-click context menu (when CTRL is held AND right-click happens IN interaction mode)
            // Track right mouse button state to detect fresh clicks (not clicks from elsewhere)
            static bool rightMouseWasDown = false;
            bool rightMouseDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            bool rightMouseJustPressed = rightMouseDown && !rightMouseWasDown;
            rightMouseWasDown = rightMouseDown;
            
            // Only show menu if right-click happened while already in interaction mode
            if (ctrlHeld && rightMouseJustPressed) {
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_SETTINGS, L"打开设置中心");
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_HIDE, L"隐藏覆盖层");
                AppendMenuW(m, MF_STRING, IDM_RESET_POS, L"重置位置");
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");
                SetForegroundWindow(g_hwnd);
                int cmd = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                         cursorPt.x, cursorPt.y, 0, g_hwnd, nullptr);
                DestroyMenu(m);
                switch (cmd) {
                    case IDM_HIDE:       SetOverlayVisibility(false, "overlay menu"); break;
                    case IDM_RESET_POS:
                        g_Config.customX = -1.f;
                        g_Config.customY = -1.f;
                        g_overlayForceCornerSnap = true;
                        MarkConfigDirty();
                        break;
                    case IDM_SETTINGS: QueueShowSettings();           break;
                    case IDM_EXIT:     g_Pending = CMD_EXIT;           break;
                }
            }

            const bool urgentDraw = windowRestored || refreshDisplay || recoveringDevice ||
                g_overlayForceCornerSnap || g_Pending != CMD_NONE;
            const bool interactive = ctrlHeld || g_listeningFor != 0 ||
                (g_ShowLiveSettings && !IsIconic(g_LiveSettingsWindow.hwnd));
            const bool gameActive = gameMonitor || placementTargetPid != 0;
            static bool previousLeftDown = false;
            const bool pressedOnPanel = ctrlKeyDown && cursorOverOverlay && leftMouseDown && !previousLeftDown;
            previousLeftDown = leftMouseDown;
            LONGLONG interval = gameActive ? overlayDraw.gameUs : overlayDraw.desktopUs;
            if (g_OverlayOccludedSince != 0)
                interval = overlayDraw.occludedUs;
            else if (interactive)
                interval = overlayDraw.interactiveUs;
            const LONGLONG drawNow = PerfNowUs();
            bool drawDue = overlayDraw.Due(drawNow, interval, urgentDraw || pressedOnPanel);
#if defined(FPSOVERLAY_UI_QA)
            drawDue = drawDue || continuousDrawQa;
#endif
            if (!drawDue) {
                const LONGLONG remainingMs = (overlayDraw.nextUs - drawNow + 999) / 1000;
                const DWORD waitMs = static_cast<DWORD>((std::min)(remainingMs, 16LL));
                MsgWaitForMultipleObjectsEx(0, nullptr, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }

            // ── ImGui frame ──
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            ImGui::NewFrame();

            // Position: use custom if set, otherwise use corner preset
            float margin = (g_Config.layoutStyle == LAYOUT_STEAM || g_Config.layoutStyle == LAYOUT_GAMEPP) ? 0.f : 16.f;
            RECT work{};
            GetClientRect(g_hwnd, &work);
            const float wx = (float)work.left;
            const float wy = (float)work.top;
            const float sw = (float)(work.right - work.left);
            const float sh = (float)(work.bottom - work.top);
            ImVec2 pos, pivot = {0, 0};
            bool hasCustomPos = (g_Config.customX >= 0 && g_Config.customY >= 0);
            
            if (hasCustomPos) {
                // User has dragged the overlay - use their position
                const ImVec2 lastSize(
                    static_cast<float>(std::max<LONG>(1, g_overlayBounds.right - g_overlayBounds.left)),
                    static_cast<float>(std::max<LONG>(1, g_overlayBounds.bottom - g_overlayBounds.top)));
                pos = FitOverlayPanel(ImVec2(g_Config.customX, g_Config.customY), lastSize, work);
            } else {
                // Use corner preset (coordinates within primary monitor work area)
                switch (g_Config.position) {
                    default:
                    case POS_TOP_LEFT:
                        pos = ImVec2(wx + margin, wy + margin);
                        pivot = {0, 0};
                        break;
                    case POS_TOP_CENTER:
                        pos = ImVec2(wx + sw * 0.5f, wy + margin);
                        pivot = {0.5f, 0};
                        break;
                    case POS_TOP_RIGHT:
                        pos = ImVec2(wx + sw - margin, wy + margin);
                        pivot = {1, 0};
                        break;
                    case POS_BOTTOM_LEFT:
                        pos = ImVec2(wx + margin, wy + sh - margin);
                        pivot = {0, 1};
                        break;
                    case POS_BOTTOM_CENTER:
                        pos = ImVec2(wx + sw * 0.5f, wy + sh - margin);
                        pivot = {0.5f, 1};
                        break;
                    case POS_BOTTOM_RIGHT:
                        pos = ImVec2(wx + sw - margin, wy + sh - margin);
                        pivot = {1, 1};
                        break;
                }
            }
            
            ImVec2 dragPos(static_cast<float>(g_overlayBounds.left), static_cast<float>(g_overlayBounds.top));
            if (g_overlayForceCornerSnap)
                g_overlayDrag = {};
            const bool commitDrag = UpdateOverlayDrag(g_overlayDrag, cursorPt, dragPos, pressedOnPanel,
                leftMouseDown, ImGui::GetIO().MouseDragThreshold);
            g_isDragging = g_overlayDrag.moved;
            if (g_isDragging || commitDrag) {
                pos = dragPos;
                pivot = ImVec2(0.f, 0.f);
            }
            ImGui::SetNextWindowPos(pos, ImGuiCond_Always, pivot);
            g_overlayForceCornerSnap = false;

            const bool glass = g_Config.overlayGlass && !ctrlHeld;
            const bool showBlur = GlassBackdrop::PreparePanel(
                glass && g_Config.overlayTransparency > 0, g_Config.overlayBlurStrength);
            const auto overlayPalette = SettingsUi::OverlayColors(g_Config.overlayColorScheme);
            const float overlayBgAlpha = ctrlHeld ? 1.0f : glass
                ? GlassBackdrop::TintAlpha(g_Config.overlayTransparency)
                : g_Config.opacity / 100.f;
            ImGui::SetNextWindowBgAlpha(overlayBgAlpha);

            const float ovSc = g_Config.overlayScale / 100.f;

            // Window flags - allow dragging when CTRL is held
            ImGuiWindowFlags wf =
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
            
            wf |= ImGuiWindowFlags_NoMove;
            if (!ctrlHeld)
                wf |= ImGuiWindowFlags_NoInputs;

            if (g_Config.layoutStyle == LAYOUT_STEAM || g_Config.layoutStyle == LAYOUT_GAMEPP) {
                const bool gamepp = g_Config.layoutStyle == LAYOUT_GAMEPP;
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, gamepp ? ImVec2(0.f, 0.f) : ImVec2(10.f * ovSc, 6.f * ovSc));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, gamepp ? ImVec2(0.f, 0.f) : ImVec2(4.f * ovSc, 2.f * ovSc));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
                ImGui::PushStyleColor(ImGuiCol_WindowBg, gamepp ? ImVec4(0.f, 0.f, 0.f, 0.f) : SettingsUi::Surface0());
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.22f, 0.22f, 0.24f, 0.f));
            }

            if (glass) {
                ImGui::PushStyleColor(ImGuiCol_WindowBg, GlassBackdrop::Tint());
                ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, float(GlassBackdrop::cornerRadius));
                ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
            }
            ImGui::Begin("##ovl", nullptr, wf);
            if (glass) {
                const ImVec2 p = ImGui::GetWindowPos();
                const ImVec2 size = ImGui::GetWindowSize();
                GlassBackdrop::DrawRim(*ImGui::GetWindowDrawList(), p, size);
                ImGui::PopStyleVar(2);
                ImGui::PopStyleColor();
            }
            
            // Update overlay bounds for hit-testing (used for context menu check)
            {
                ImVec2 wPos = ImGui::GetWindowPos();
                ImVec2 wSize = ImGui::GetWindowSize();
                g_overlayBounds.left   = (LONG)wPos.x;
                g_overlayBounds.top    = (LONG)wPos.y;
                g_overlayBounds.right  = (LONG)(wPos.x + wSize.x);
                g_overlayBounds.bottom = (LONG)(wPos.y + wSize.y);
            }
            
            if (commitDrag) {
                ImVec2 finalPos = dragPos;
                const ImVec2 size = ImGui::GetWindowSize();
                if (g_Config.monitorSnap) {
                    const float snap = 32.f * g_dpiScale;
                    if (fabsf(finalPos.x - wx) <= snap) finalPos.x = wx;
                    if (fabsf(finalPos.x + size.x - wx - sw) <= snap) finalPos.x = wx + sw - size.x;
                    if (fabsf(finalPos.y - wy) <= snap) finalPos.y = wy;
                    if (fabsf(finalPos.y + size.y - wy - sh) <= snap) finalPos.y = wy + sh - size.y;
                }
                finalPos = FitOverlayPanel(finalPos, size, work);
                g_Config.customX = finalPos.x;
                g_Config.customY = finalPos.y;
                MarkConfigDirty();
            }

            // ── Draw glowing border when CTRL is held ──
            if (ctrlHeld) {
                ImDrawList* dl = ImGui::GetWindowDrawList();
                ImVec2 wMin = ImGui::GetWindowPos();
                ImVec2 wMax = ImVec2(wMin.x + ImGui::GetWindowSize().x, wMin.y + ImGui::GetWindowSize().y);
                
                // Animated glow effect (pulsing)
                float t = (float)fmod(ImGui::GetTime() * 2.0, 3.14159 * 2.0);
                float glow = 0.6f + 0.4f * sinf(t);
                
                // Draw multiple borders for glow effect (outer to inner)
                ImU32 glowColor1 = IM_COL32(80, 180, 255, (int)(40 * glow));
                ImU32 glowColor2 = IM_COL32(80, 180, 255, (int)(80 * glow));
                ImU32 glowColor3 = IM_COL32(100, 200, 255, (int)(160 * glow));
                ImU32 coreColor  = IM_COL32(120, 220, 255, (int)(255 * glow));
                
                dl->AddRect(ImVec2(wMin.x - 4, wMin.y - 4), ImVec2(wMax.x + 4, wMax.y + 4), glowColor1, 8.0f, 0, 3.0f);
                dl->AddRect(ImVec2(wMin.x - 2, wMin.y - 2), ImVec2(wMax.x + 2, wMax.y + 2), glowColor2, 6.0f, 0, 2.0f);
                dl->AddRect(ImVec2(wMin.x - 1, wMin.y - 1), ImVec2(wMax.x + 1, wMax.y + 1), glowColor3, 4.0f, 0, 1.5f);
                dl->AddRect(wMin, wMax, coreColor, 4.0f, 0, 1.0f);
            }

            // ═══════════════════════════════════════════════════════════
            // STEAM-LIKE BAR (same stats as horizontal: FPS, CPU+temp, GPU+temp, VRAM/RAM, process line)
            // ═══════════════════════════════════════════════════════════
            if (g_Config.layoutStyle == LAYOUT_GAMEPP) {
                const float gpSc = GameppPresetScale(g_Config.gameppFontPreset) * ovSc;
                ImGui::SetWindowFontScale(gpSc);
                const float rowH = 36.f * gpSc;
                const float gap = 2.f * gpSc;
                const float padX = 12.f * gpSc;
                const ImVec4 labelC = SettingsUi::TextColor();
                const auto palette = SettingsUi::OverlayColors(g_Config.overlayColorScheme);
                const ImVec4 greenC = palette.normal;
                const ImVec4 redC = palette.critical;
                const ImVec4 yellowC = palette.warning;
                const ImVec4 blueC = palette.network;
                const ImU32 bgA = IM_COL32(18, 18, 20, (int)(245 * overlayBgAlpha));
                bool firstSegment = true;
                ImDrawList* dl = ImGui::GetWindowDrawList();

                struct GameppVal {
                    const char* text;
                    ImVec4 col;
                };
                auto calcSegWidth = [&](const char* label, const GameppVal* vals, int count) {
                    float w = padX * 2.f + ImGui::CalcTextSize(label).x + 9.f * gpSc;
                    for (int i = 0; i < count; ++i)
                        w += ImGui::CalcTextSize(vals[i].text).x + 10.f * gpSc;
                    return w + 2.f * gpSc;
                };

                auto drawSeg = [&](const char* id, const char* label, const GameppVal* vals, int count) {
                    if (count <= 0) return;
                    ImVec2 p = ImGui::GetCursorScreenPos();
                    float width = calcSegWidth(label, vals, count);
                    ImGui::PushID(id);
                    ImGui::Dummy(ImVec2(width, rowH));
                    ImGui::PopID();
                    ImVec2 q(p.x + width, p.y + rowH);
                    if (!glass) {
                        dl->AddRectFilled(p, q, bgA, 3.f * gpSc);
                        dl->AddRect(p, q, IM_COL32(230, 244, 255, 28), 3.f * gpSc);
                    } else if (!firstSegment) {
                        // One continuous sheet of glass, without a second fill per metric.
                        const float divider = p.x - gap * .5f;
                        const float inset = rowH * .23f;
                        dl->AddLine({divider, p.y + inset}, {divider, q.y - inset},
                                    IM_COL32(229, 240, 255, 68));
                    }
                    firstSegment = false;
                    float x = p.x + padX;
                    const float y = p.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                    ImFont* font = ImGui::GetFont();
                    const float fs = ImGui::GetFontSize();
                    dl->AddText(font, fs, ImVec2(x, y), ImColor(labelC), label);
                    x += ImGui::CalcTextSize(label).x + 9.f * gpSc;
                    for (int i = 0; i < count; ++i) {
                        dl->AddText(font, fs, ImVec2(x, y), ImColor(vals[i].col), vals[i].text);
                        x += ImGui::CalcTextSize(vals[i].text).x + 10.f * gpSc;
                    }
                    ImGui::SameLine(0, gap);
                };

                char fpsBuf[32] = "---";
                if (displayFps > 0)
                    snprintf(fpsBuf, sizeof(fpsBuf), "%.0f", displayFps);
                if (g_Config.showFPS) {
                    const ImVec4 fpsColor = FpsTierColor(displayFps);
                    GameppVal vals[] = {{fpsBuf, fpsColor}};
                    drawSeg("##gamepp_fps", "FPS", vals, 1);
                }

                char cpuUsageBuf[32] = "";
                char cpuTempBuf[32] = "";
                char cpuFreqBuf[32] = "";
                char cpuPowerBuf[32] = "";
                char cpuFanBuf[32] = "";
                GameppVal cpuVals[5];
                int cpuN = 0;
                if (g_Config.showCpuUsage) {
                    snprintf(cpuUsageBuf, sizeof(cpuUsageBuf), "%.0f%%", cpuUsage);
                    cpuVals[cpuN++] = {cpuUsageBuf, ColorByLoad(cpuUsage, 65.f, 85.f)};
                }
                if (g_Config.showCpuTemp) {
                    if (g_cpuTempAvailable && g_cpuTemp > 0) {
                        float dispTemp = ToDisplayTemp(g_cpuTemp, g_Config.useFahrenheit);
                        snprintf(cpuTempBuf, sizeof(cpuTempBuf), "%.0f°%s", dispTemp, g_Config.useFahrenheit ? "F" : "C");
                    } else {
                        snprintf(cpuTempBuf, sizeof(cpuTempBuf), "---");
                    }
                    cpuVals[cpuN++] = {cpuTempBuf, g_cpuTempAvailable
                        ? SettingsUi::TemperatureTone(g_cpuTemp, 75.f, 90.f, g_Config.overlayColorScheme)
                        : SettingsUi::MutedColor()};
                }
                if (g_Config.showCpuFreq) {
                    if (g_cpuClockMHz > 0)
                        snprintf(cpuFreqBuf, sizeof(cpuFreqBuf), "%.0fMHz", g_cpuClockMHz);
                    else
                        snprintf(cpuFreqBuf, sizeof(cpuFreqBuf), "---MHz");
                    cpuVals[cpuN++] = {cpuFreqBuf, blueC};
                }
                if (g_Config.showCpuPower) {
                    if (g_cpuPower > 0.f) snprintf(cpuPowerBuf, sizeof(cpuPowerBuf), "%.0fW", g_cpuPower);
                    else snprintf(cpuPowerBuf, sizeof(cpuPowerBuf), "---W");
                    cpuVals[cpuN++] = {cpuPowerBuf, palette.power};
                }
                if (g_Config.showCpuFan) {
                    FormatFanValue(cpuFanBuf, sizeof(cpuFanBuf), g_cpuFanRpm, g_lhwmCpuFanIsPercent);
                    cpuVals[cpuN++] = {cpuFanBuf, ImVec4(.48f, .82f, .95f, 1.f)};
                }
                drawSeg("##gamepp_cpu", "CPU", cpuVals, cpuN);

                char gpuUsageBuf[32] = "";
                char gpuTempBuf[32] = "";
                char gpuMemTempBuf[32] = "";
                char gpuFreqBuf[32] = "";
                char gpuPowerBuf[32] = "";
                char gpuFanBuf[32] = "";
                GameppVal gpuVals[6];
                int gpuN = 0;
                if (g_lhwmAvailable && g_gpuCount > 0) {
                    if (g_Config.showGpuUsage) {
                        snprintf(gpuUsageBuf, sizeof(gpuUsageBuf), "%.0f%%", g_gpuUsage);
                        gpuVals[gpuN++] = {gpuUsageBuf, ColorByLoad(g_gpuUsage, 65.f, 85.f)};
                    }
                    if (g_Config.showGpuTemp) {
                        if (g_gpuTemp > 0) {
                            float dispTemp = ToDisplayTemp(g_gpuTemp, g_Config.useFahrenheit);
                            snprintf(gpuTempBuf, sizeof(gpuTempBuf), "%.0f°%s", dispTemp, g_Config.useFahrenheit ? "F" : "C");
                        } else {
                            snprintf(gpuTempBuf, sizeof(gpuTempBuf), "---");
                        }
                        gpuVals[gpuN++] = {gpuTempBuf,
                            SettingsUi::TemperatureTone(g_gpuTemp, 70.f, 85.f, g_Config.overlayColorScheme)};
                    }
                    if (g_Config.showGpuMemTemp) {
                        FormatTempCompact(gpuMemTempBuf, sizeof(gpuMemTempBuf), g_gpuMemTemp, g_Config.useFahrenheit);
                        gpuVals[gpuN++] = {gpuMemTempBuf,
                            SettingsUi::TemperatureTone(g_gpuMemTemp, 80.f, 95.f, g_Config.overlayColorScheme)};
                    }
                    if (g_Config.showGpuCoreFreq) {
                        if (g_gpuCoreClockMHz > 0)
                            snprintf(gpuFreqBuf, sizeof(gpuFreqBuf), "%.0fMHz", g_gpuCoreClockMHz);
                        else
                            snprintf(gpuFreqBuf, sizeof(gpuFreqBuf), "---MHz");
                        gpuVals[gpuN++] = {gpuFreqBuf, blueC};
                    }
                    if (g_Config.showGpuPower) {
                        if (g_gpuPower > 0.f) snprintf(gpuPowerBuf, sizeof(gpuPowerBuf), "%.0fW", g_gpuPower);
                        else snprintf(gpuPowerBuf, sizeof(gpuPowerBuf), "---W");
                        gpuVals[gpuN++] = {gpuPowerBuf, palette.power};
                    }
                    if (g_Config.showGpuFan) {
                        FormatFanValue(gpuFanBuf, sizeof(gpuFanBuf), g_gpuFanRpm, g_lhwmGpuFanIsPercent);
                        gpuVals[gpuN++] = {gpuFanBuf, ImVec4(.48f, .82f, .95f, 1.f)};
                    }
                } else if (g_Config.showGpuUsage || g_Config.showGpuTemp) {
                    gpuVals[gpuN++] = {"N/A", labelC};
                }
                drawSeg("##gamepp_gpu", "GPU", gpuVals, gpuN);

                char systemFanBuf[32] = "";
                if (g_Config.showSystemFan) {
                    FormatFanValue(systemFanBuf, sizeof(systemFanBuf), g_systemFanRpm, false);
                    GameppVal vals[] = {{systemFanBuf, ImVec4(.48f, .82f, .95f, 1.f)}};
                    drawSeg("##gamepp_sysfan", "系统风扇", vals, 1);
                }

                char vramPctBuf[32] = "";
                char vramUsedBuf[48] = "";
                if (g_Config.showVRAMPercent || g_Config.showVRAMUsage) {
                    GameppVal vals[2];
                    int n = 0;
                    if (g_vramTotal > 0.f) {
                        float vramPct = (g_vramUsed / g_vramTotal) * 100.0f;
                        snprintf(vramPctBuf, sizeof(vramPctBuf), "%.0f%%", vramPct);
                        snprintf(vramUsedBuf, sizeof(vramUsedBuf), "%.1f/%.0fG", g_vramUsed, g_vramTotal);
                        if (g_Config.showVRAMPercent)
                            vals[n++] = {vramPctBuf, ColorByLoad(vramPct)};
                        if (g_Config.showVRAMUsage)
                            vals[n++] = {vramUsedBuf, ColorByLoad(vramPct)};
                    } else {
                        vals[n++] = {"---", labelC};
                    }
                    drawSeg("##gamepp_vram", "显存", vals, n);
                }

                char ramPctBuf[32] = "";
                char ramUsedBuf[48] = "";
                char memTempBuf[32] = "";
                if (g_Config.showRAMPercent || g_Config.showRAMUsage) {
                    float pct = ramTotal > 0.f ? (ramUsed / ramTotal) * 100.0f : 0.f;
                    snprintf(ramPctBuf, sizeof(ramPctBuf), "%.0f%%", pct);
                    snprintf(ramUsedBuf, sizeof(ramUsedBuf), "%.1f/%.0fG", ramUsed, ramTotal);
                    GameppVal vals[3];
                    int n = 0;
                    if (g_Config.showRAMPercent)
                        vals[n++] = {ramPctBuf, ramTotal > 0.f
                            ? ColorByLoad(pct) : SettingsUi::MutedColor()};
                    if (g_Config.showRAMUsage)
                        vals[n++] = {ramUsedBuf, ramTotal > 0.f
                            ? ColorByLoad(pct) : SettingsUi::MutedColor()};
                    if (g_Config.showMemoryTemp) {
                        FormatTempCompact(memTempBuf, sizeof(memTempBuf), g_memoryTemp, g_Config.useFahrenheit);
                        vals[n++] = {memTempBuf,
                            SettingsUi::TemperatureTone(g_memoryTemp, 65.f, 80.f, g_Config.overlayColorScheme)};
                    }
                    drawSeg("##gamepp_ram", "内存", vals, n);
                }

                char networkRateBuf[48] = "";
                if (g_Config.showNetworkDownload) {
                    FormatNetworkRate(networkRateBuf, sizeof(networkRateBuf), g_networkDownloadBps);
                    GameppVal vals[] = {{networkRateBuf, blueC}};
                    drawSeg("##gamepp_net_down", "下载", vals, 1);
                }
                if (g_Config.showNetworkUpload) {
                    FormatNetworkRate(networkRateBuf, sizeof(networkRateBuf), g_networkUploadBps);
                    GameppVal vals[] = {{networkRateBuf, blueC}};
                    drawSeg("##gamepp_net_up", "上传", vals, 1);
                }

                char diskTempBuf[32] = "";
                if (g_Config.showDiskTemp) {
                    FormatTempCompact(diskTempBuf, sizeof(diskTempBuf), g_diskTemp, g_Config.useFahrenheit);
                    GameppVal vals[] = {{diskTempBuf,
                        SettingsUi::TemperatureTone(g_diskTemp, 60.f, 75.f, g_Config.overlayColorScheme)}};
                    drawSeg("##gamepp_disk", "SSD", vals, 1);
                }

                InlineOverlayMetric featureMetrics[8] = {};
                const size_t featureMetricCount =
                    g_FeatureRegistry.GetInlineOverlayMetrics(
                        g_FeatureContext, featureMetrics, IM_ARRAYSIZE(featureMetrics));
                for (size_t i = 0; i < featureMetricCount; ++i) {
                    ImVec4 valueColor = labelC;
                    switch (featureMetrics[i].tone) {
                    case InlineMetricTone::Good:    valueColor = greenC; break;
                    case InlineMetricTone::Warning: valueColor = yellowC; break;
                    case InlineMetricTone::Info:    valueColor = blueC; break;
                    case InlineMetricTone::Neutral: valueColor = labelC; break;
                    }
                    char metricId[48] = {};
                    snprintf(metricId, sizeof(metricId), "##gamepp_feature_%zu", i);
                    GameppVal vals[] = {{featureMetrics[i].value, valueColor}};
                    drawSeg(metricId, featureMetrics[i].label, vals, 1);
                }

                char timeBuf[32] = "";
                if (g_Config.showTime) {
                    FormatOverlayTime(g_Config, timeBuf, sizeof(timeBuf));
                    GameppVal vals[] = {{timeBuf, ImVec4(.55f, .78f, 1.f, 1.f)}};
                    drawSeg("##gamepp_time", "时间", vals, 1);
                }
                if (g_Config.showFPS && g_Config.showProcessName && g_targetProcessName[0]) {
                    GameppVal vals[] = {{g_targetProcessName, ImVec4(.55f, .78f, .55f, 1.f)}};
                    drawSeg("##gamepp_proc", "程序", vals, 1);
                }

                ImGui::SetWindowFontScale(1.0f);
            }
            else if (g_Config.layoutStyle == LAYOUT_STEAM) {
                const float ss = ovSc;
                const float hs = 4.f * ss;
                const float hsTight = 3.f * ss;

                const ImVec4 labFps(0.92f, 0.52f, 0.58f, 1.f);  // muted pink-red (Steam-style label)
                const ImVec4 labCpu(0.94f, 0.88f, 0.58f, 1.f);  // pale yellow
                const ImVec4 labGpu(0.52f, 0.90f, 0.70f, 1.f);  // mint green
                const ImVec4 sepC(0.55f, 0.55f, 0.58f, 1.f);

                const bool showProcLine = g_Config.showFPS && g_Config.showProcessName && g_targetProcessName[0];
                const bool showTimeLine = g_Config.showTime;
                const bool showMetaLine = showProcLine || showTimeLine;

                ImGui::SetWindowFontScale(1.0f * ss);

                bool needSep = false;

                if (g_Config.showFPS) {
                    ImGui::TextColored(labFps, "FPS");
                    ImGui::SameLine(0, hsTight);
                    if (displayFps > 0)
                        ImGui::TextColored(FpsTierColor(displayFps), "%.0f",
                                           displayFps);
                    else
                        ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1.f),
                                           "---");
                    needSep = true;
                }

                const bool wantCpuHzSt  = g_Config.showCpuFreq;
                const bool wantCpuPwrSt = g_Config.showCpuPower && g_lhwmAvailable && !g_lhwmCpuPowerPath.empty();
                const bool wantCpuFanSt = g_Config.showCpuFan;
                if (g_Config.showCpuUsage || g_Config.showCpuTemp || wantCpuHzSt || wantCpuPwrSt || wantCpuFanSt) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    ImGui::TextColored(labCpu, "CPU");
                    ImGui::SameLine(0, hsTight);
                    bool anyCpuSteam = false;
                    if (g_Config.showCpuUsage) {
                        ImGui::TextColored(ColorByLoad(cpuUsage), "%.0f%%", cpuUsage);
                        anyCpuSteam = true;
                    }
                    if (g_Config.showCpuTemp) {
                        if (g_cpuTempAvailable && g_cpuTemp > 0) {
                            if (anyCpuSteam) ImGui::SameLine(0, 2.f * ss);
                            float dispTemp = ToDisplayTemp(g_cpuTemp, g_Config.useFahrenheit);
                            ImVec4 tc = g_cpuTemp > 85 ? overlayPalette.critical
                                : g_cpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                            ImGui::TextColored(tc, "%s%.0f\xC2\xB0%s", anyCpuSteam ? " " : "", dispTemp,
                                               g_Config.useFahrenheit ? "F" : "C");
                            anyCpuSteam = true;
                        } else if (!g_Config.showCpuUsage) {
                            ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1.f), "---");
                            anyCpuSteam = true;
                        }
                    }
                    if (wantCpuHzSt) {
                        if (anyCpuSteam) {
                            ImGui::SameLine(0, hsTight);
                            ImGui::TextColored(sepC, "|");
                            ImGui::SameLine(0, hsTight);
                        }
                        InlineFreqSparkMHz("##st_cpu", g_cpuSpark, g_cpuSparkN, g_cpuClockMHz,
                                           ImVec2(38.f * ss, 11.f * ss), 5.f * ss, ImVec4(.75f, .75f, .78f, 1.f));
                    }
                    if (wantCpuPwrSt && g_cpuPower > 0.f) {
                        if (anyCpuSteam) {
                            ImGui::SameLine(0, hsTight);
                            ImGui::TextColored(sepC, "|");
                            ImGui::SameLine(0, hsTight);
                        }
                        ImGui::TextColored(overlayPalette.power, "%.0fW", g_cpuPower);
                    }
                    if (wantCpuFanSt) {
                        if (anyCpuSteam) {
                            ImGui::SameLine(0, hsTight);
                            ImGui::TextColored(sepC, "|");
                            ImGui::SameLine(0, hsTight);
                        }
                        char fanBuf[32];
                        FormatFanValue(fanBuf, sizeof(fanBuf), g_cpuFanRpm, g_lhwmCpuFanIsPercent);
                        ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "%s", fanBuf);
                    }
                    needSep = true;
                }

                const bool wantGpuHzSt  = g_Config.showGpuCoreFreq;
                const bool wantGpuPwrSt = g_Config.showGpuPower && g_lhwmAvailable && !g_lhwmGpuPowerPath.empty();
                const bool wantGpuFanSt = g_Config.showGpuFan;
                if (g_Config.showGpuUsage || g_Config.showGpuTemp || g_Config.showGpuMemTemp || wantGpuHzSt || wantGpuPwrSt || wantGpuFanSt) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    float dispGpuLoad = g_gpuUsage;
                    float dispGpuTemp = g_gpuTemp;
                    bool hasGpuData = (g_lhwmAvailable && g_gpuCount > 0) || g_gpuCoreClockMHz > 0.f || g_gpuFanRpm > 0.f || g_gpuMemTemp > 0.f;
                    ImGui::TextColored(labGpu, "GPU");
                    ImGui::SameLine(0, hsTight);
                    if (hasGpuData) {
                        bool anyGpuSteam = false;
                        if (g_Config.showGpuUsage) {
                            ImGui::TextColored(ColorByLoad(dispGpuLoad), "%.0f%%", dispGpuLoad);
                            anyGpuSteam = true;
                        }
                        if (g_Config.showGpuTemp) {
                            if (dispGpuTemp > 0) {
                                if (anyGpuSteam) ImGui::SameLine(0, 2.f * ss);
                                float dispTemp = ToDisplayTemp(dispGpuTemp, g_Config.useFahrenheit);
                                ImVec4 tc = dispGpuTemp > 85 ? overlayPalette.critical
                                : dispGpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                                ImGui::TextColored(tc, "%s%.0f\xC2\xB0%s", anyGpuSteam ? " " : "", dispTemp,
                                                   g_Config.useFahrenheit ? "F" : "C");
                                anyGpuSteam = true;
                            } else if (!g_Config.showGpuUsage) {
                                ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1.f), "---");
                                anyGpuSteam = true;
                            }
                        }
                        if (wantGpuHzSt) {
                            if (anyGpuSteam) {
                                ImGui::SameLine(0, hsTight);
                                ImGui::TextColored(sepC, "|");
                                ImGui::SameLine(0, hsTight);
                            }
                            InlineFreqSparkMHz("##st_gpu", g_gpuSpark, g_gpuSparkN, g_gpuCoreClockMHz,
                                               ImVec2(38.f * ss, 11.f * ss), 5.f * ss, ImVec4(.75f, .75f, .78f, 1.f));
                        }
                        if (wantGpuPwrSt && g_gpuPower > 0.f) {
                            if (anyGpuSteam) {
                                ImGui::SameLine(0, hsTight);
                                ImGui::TextColored(sepC, "|");
                                ImGui::SameLine(0, hsTight);
                            }
                            ImGui::TextColored(overlayPalette.power, "%.0fW", g_gpuPower);
                        }
                        if (g_Config.showGpuMemTemp) {
                            if (anyGpuSteam) {
                                ImGui::SameLine(0, hsTight);
                                ImGui::TextColored(sepC, "|");
                                ImGui::SameLine(0, hsTight);
                            }
                            char tempBuf[32];
                            FormatTempCompact(tempBuf, sizeof(tempBuf), g_gpuMemTemp, g_Config.useFahrenheit);
                            ImGui::TextColored(ImVec4(1.00f, .62f, .35f, 1), "显存温度 %s", tempBuf);
                            anyGpuSteam = true;
                        }
                        if (wantGpuFanSt) {
                            if (anyGpuSteam) {
                                ImGui::SameLine(0, hsTight);
                                ImGui::TextColored(sepC, "|");
                                ImGui::SameLine(0, hsTight);
                            }
                            char fanBuf[32];
                            FormatFanValue(fanBuf, sizeof(fanBuf), g_gpuFanRpm, g_lhwmGpuFanIsPercent);
                            ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "%s", fanBuf);
                        }
                    } else {
                        ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1.f), "N/A");
                    }
                    needSep = true;
                }

                if (g_Config.showSystemFan) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    char fanBuf[32];
                    FormatFanValue(fanBuf, sizeof(fanBuf), g_systemFanRpm, false);
                    ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "系统风扇 %s", fanBuf);
                    needSep = true;
                }

                if (g_Config.showVRAMPercent || g_Config.showVRAMUsage) {
                    float dispVramUsed = g_vramUsed;
                    float dispVramTotal = g_vramTotal;
                    if (dispVramTotal > 0.f) {
                        if (needSep) {
                            ImGui::SameLine(0, hs);
                            ImGui::TextColored(sepC, "|");
                            ImGui::SameLine(0, hs);
                        }
                        float vramPct = (dispVramUsed / dispVramTotal) * 100.0f;
                        if (g_Config.showVRAMPercent && g_Config.showVRAMUsage)
                            ImGui::TextColored(ColorByLoad(vramPct), "显存 %.0f%% %.1f/%.0fG", vramPct, dispVramUsed, dispVramTotal);
                        else if (g_Config.showVRAMPercent)
                            ImGui::TextColored(ColorByLoad(vramPct), "显存 %.0f%%", vramPct);
                        else
                            ImGui::TextColored(ImVec4(.70f, .70f, .75f, 1), "显存 %.1f/%.0fG", dispVramUsed, dispVramTotal);
                        needSep = true;
                    }
                }

                if (g_Config.showRAMPercent || g_Config.showRAMUsage) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    float pct = (ramUsed / ramTotal) * 100;
                    if (g_Config.showRAMPercent && g_Config.showRAMUsage)
                        ImGui::TextColored(ColorByLoad(pct), "内存 %.0f%% %.1f/%.0fG", pct, ramUsed, ramTotal);
                    else if (g_Config.showRAMPercent)
                        ImGui::TextColored(ColorByLoad(pct), "内存 %.0f%%", pct);
                    else
                        ImGui::TextColored(ImVec4(.70f, .70f, .75f, 1), "内存 %.1f/%.0fG", ramUsed, ramTotal);
                    if (g_Config.showMemoryTemp) {
                        char tempBuf[32];
                        FormatTempCompact(tempBuf, sizeof(tempBuf), g_memoryTemp, g_Config.useFahrenheit);
                        ImGui::SameLine(0, hsTight);
                        ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), "%s", tempBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showNetworkDownload || g_Config.showNetworkUpload) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    char rateBuf[48];
                    bool wroteNetwork = false;
                    if (g_Config.showNetworkDownload) {
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkDownloadBps);
                        ImGui::TextColored(overlayPalette.network, "下载 %s", rateBuf);
                        wroteNetwork = true;
                    }
                    if (g_Config.showNetworkUpload) {
                        if (wroteNetwork) ImGui::SameLine(0, hsTight);
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkUploadBps);
                        ImGui::TextColored(overlayPalette.network, "上传 %s", rateBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showDiskTemp) {
                    if (needSep) {
                        ImGui::SameLine(0, hs);
                        ImGui::TextColored(sepC, "|");
                        ImGui::SameLine(0, hs);
                    }
                    char tempBuf[32];
                    FormatTempCompact(tempBuf, sizeof(tempBuf), g_diskTemp, g_Config.useFahrenheit);
                    ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), "SSD %s", tempBuf);
                    needSep = true;
                }

                if (showMetaLine) {
                    char timeBuf[32] = {};
                    if (showTimeLine)
                        FormatOverlayTime(g_Config, timeBuf, sizeof(timeBuf));
                    ImGui::SetWindowFontScale(0.78f * ss);
                    if (showProcLine)
                        ImGui::TextColored(ImVec4(.42f, .52f, .42f, 1.f), "%s", g_targetProcessName);
                    if (showTimeLine) {
                        if (showProcLine) ImGui::SameLine(0, 10.f * ss);
                        ImGui::TextColored(ImVec4(.55f, .65f, .78f, 1.f), "%s", timeBuf);
                    }
                }

                ImGui::SetWindowFontScale(1.0f);
            }
            // ═══════════════════════════════════════════════════════════
            // HORIZONTAL COMPACT VIEW
            // ═══════════════════════════════════════════════════════════
            else if (g_Config.layoutStyle == LAYOUT_HORIZONTAL) {
                ImGui::SetWindowFontScale(ovSc);
                bool needSep = false;
                
                // FPS
                if (g_Config.showFPS) {
                    if (displayFps > 0) {
                        ImGui::TextColored(FpsTierColor(displayFps),
                                           "FPS %.0f", displayFps);
                    } else {
                        ImGui::TextColored(ImVec4(.50f,.50f,.55f,1),
                                           "FPS ---");
                    }
                    needSep = true;
                }

                // CPU
                {
                    const bool wantCpuHzHz =
                        g_Config.showCpuFreq;
                    const bool wantCpuPwrHz =
                        g_Config.showCpuPower && g_lhwmAvailable && !g_lhwmCpuPowerPath.empty();
                    const bool wantCpuFanHz =
                        g_Config.showCpuFan;
                    if (g_Config.showCpuUsage || g_Config.showCpuTemp || wantCpuHzHz || wantCpuPwrHz || wantCpuFanHz) {
                        if (needSep) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(.35f, .35f, .40f, 1), " | ");
                            ImGui::SameLine();
                        }
                        const bool hasCpuTempVal = g_cpuTempAvailable && g_cpuTemp > 0;
                        if (g_Config.showCpuUsage)
                            ImGui::TextColored(ColorByLoad(cpuUsage), "CPU %.0f%%", cpuUsage);
                        else if (g_Config.showCpuTemp || wantCpuHzHz || wantCpuPwrHz || wantCpuFanHz)
                            ImGui::TextColored(ImVec4(.78f, .78f, .82f, 1), "CPU");

                        if (g_Config.showCpuTemp && hasCpuTempVal) {
                            float dispTemp = ToDisplayTemp(g_cpuTemp, g_Config.useFahrenheit);
                            ImVec4 tc = g_cpuTemp > 85 ? overlayPalette.critical
                                : g_cpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                            if (g_Config.showCpuUsage) ImGui::SameLine(0, 2);
                            else ImGui::SameLine(0, 4);
                            ImGui::TextColored(tc, "%.0f\xC2\xB0%s", dispTemp,
                                               g_Config.useFahrenheit ? "F" : "C");
                        } else if (g_Config.showCpuTemp && !g_Config.showCpuUsage) {
                            ImGui::SameLine(0, 2);
                            ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "---");
                        }

                        if (wantCpuHzHz) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(.35f, .35f, .40f, 1), " | ");
                            ImGui::SameLine();
                            InlineFreqSparkMHz("##hz_cpu", g_cpuSpark, g_cpuSparkN, g_cpuClockMHz,
                                               ImVec2(52.f * ovSc, 12.f * ovSc), 6.f * ovSc,
                                               ImVec4(.62f, .62f, .68f, 1.f));
                        }
                        if (wantCpuPwrHz && g_cpuPower > 0.f) {
                            ImGui::SameLine(0, 2);
                            ImGui::TextColored(overlayPalette.power, " %.0fW", g_cpuPower);
                        }
                        if (wantCpuFanHz) {
                            ImGui::SameLine(0, 2);
                            char fanBuf[32];
                            FormatFanValue(fanBuf, sizeof(fanBuf), g_cpuFanRpm, g_lhwmCpuFanIsPercent);
                            ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), " %s", fanBuf);
                        }
                        needSep = true;
                    }
                }

                // GPU stats via LHWM
                {
                    const bool wantGpuHzHz =
                        g_Config.showGpuCoreFreq;
                    const bool wantGpuPwrHz =
                        g_Config.showGpuPower && g_lhwmAvailable && !g_lhwmGpuPowerPath.empty();
                    const bool wantGpuFanHz =
                        g_Config.showGpuFan;
                    if (g_Config.showGpuUsage || g_Config.showGpuTemp || g_Config.showGpuMemTemp || wantGpuHzHz || wantGpuPwrHz || wantGpuFanHz) {
                        if (needSep) {
                            ImGui::SameLine();
                            ImGui::TextColored(ImVec4(.35f, .35f, .40f, 1), " | ");
                            ImGui::SameLine();
                        }

                        float dispGpuLoad = g_gpuUsage;
                        float dispGpuTemp = g_gpuTemp;
                        bool hasGpuData = (g_lhwmAvailable && g_gpuCount > 0) || g_gpuCoreClockMHz > 0.f || g_gpuFanRpm > 0.f || g_gpuMemTemp > 0.f;

                        if (hasGpuData) {
                            if (g_Config.showGpuUsage)
                                ImGui::TextColored(ColorByLoad(dispGpuLoad), "GPU %.0f%%", dispGpuLoad);
                            else if (g_Config.showGpuTemp || wantGpuHzHz || wantGpuPwrHz || wantGpuFanHz)
                                ImGui::TextColored(ImVec4(.78f, .78f, .82f, 1), "GPU");

                            if (g_Config.showGpuTemp && dispGpuTemp > 0) {
                                float dispTemp = ToDisplayTemp(dispGpuTemp, g_Config.useFahrenheit);
                                ImVec4 tc = dispGpuTemp > 85 ? overlayPalette.critical
                                : dispGpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                                if (g_Config.showGpuUsage) ImGui::SameLine(0, 2);
                                else ImGui::SameLine(0, 4);
                                ImGui::TextColored(tc, "%.0f\xC2\xB0%s", dispTemp,
                                                   g_Config.useFahrenheit ? "F" : "C");
                            } else if (g_Config.showGpuTemp && !g_Config.showGpuUsage) {
                                ImGui::SameLine(0, 2);
                                ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "---");
                            }

                            if (wantGpuHzHz) {
                                ImGui::SameLine();
                                ImGui::TextColored(ImVec4(.35f, .35f, .40f, 1), " | ");
                                ImGui::SameLine();
                                InlineFreqSparkMHz("##hz_gpu", g_gpuSpark, g_gpuSparkN, g_gpuCoreClockMHz,
                                                   ImVec2(52.f * ovSc, 12.f * ovSc), 6.f * ovSc,
                                                   ImVec4(.62f, .62f, .68f, 1.f));
                            }
                            if (wantGpuPwrHz && g_gpuPower > 0.f) {
                                ImGui::SameLine(0, 2);
                                ImGui::TextColored(overlayPalette.power, " %.0fW", g_gpuPower);
                            }
                            if (g_Config.showGpuMemTemp) {
                                char tempBuf[32];
                                FormatTempCompact(tempBuf, sizeof(tempBuf), g_gpuMemTemp, g_Config.useFahrenheit);
                                ImGui::SameLine(0, 2);
                                ImGui::TextColored(ImVec4(1.00f, .62f, .35f, 1), " 显存温度 %s", tempBuf);
                            }
                            if (wantGpuFanHz) {
                                ImGui::SameLine(0, 2);
                                char fanBuf[32];
                                FormatFanValue(fanBuf, sizeof(fanBuf), g_gpuFanRpm, g_lhwmGpuFanIsPercent);
                                ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), " %s", fanBuf);
                            }
                        } else {
                            ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "GPU N/A");
                        }
                        needSep = true;
                    }
                }

                // VRAM
                if (g_Config.showSystemFan) {
                    if (needSep) { ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.35f,.40f,1), " | "); ImGui::SameLine(); }
                    char fanBuf[32];
                    FormatFanValue(fanBuf, sizeof(fanBuf), g_systemFanRpm, false);
                    ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "系统风扇 %s", fanBuf);
                    needSep = true;
                }

                // VRAM
                if (g_Config.showVRAMPercent || g_Config.showVRAMUsage) {
                    float dispVramUsed = g_vramUsed;
                    float dispVramTotal = g_vramTotal;
                    if (dispVramTotal > 0) {
                        if (needSep) { ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.35f,.40f,1), " | "); ImGui::SameLine(); }
                        float vramPct = (dispVramUsed / dispVramTotal) * 100.0f;
                        if (g_Config.showVRAMPercent && g_Config.showVRAMUsage)
                            ImGui::TextColored(ColorByLoad(vramPct), "显存 %.0f%% %.1f/%.0fG", vramPct, dispVramUsed, dispVramTotal);
                        else if (g_Config.showVRAMPercent)
                            ImGui::TextColored(ColorByLoad(vramPct), "显存 %.0f%%", vramPct);
                        else
                            ImGui::TextColored(ImVec4(.70f, .70f, .75f, 1), "显存 %.1f/%.0fG", dispVramUsed, dispVramTotal);
                        needSep = true;
                    }
                }
                
                // RAM
                if (g_Config.showRAMPercent || g_Config.showRAMUsage) {
                    if (needSep) { ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.35f,.40f,1), " | "); ImGui::SameLine(); }
                    float pct = (ramUsed / ramTotal) * 100;
                    if (g_Config.showRAMPercent && g_Config.showRAMUsage)
                        ImGui::TextColored(ColorByLoad(pct), "内存 %.0f%% %.1f/%.0fG", pct, ramUsed, ramTotal);
                    else if (g_Config.showRAMPercent)
                        ImGui::TextColored(ColorByLoad(pct), "内存 %.0f%%", pct);
                    else
                        ImGui::TextColored(ImVec4(.70f, .70f, .75f, 1), "内存 %.1f/%.0fG", ramUsed, ramTotal);
                    if (g_Config.showMemoryTemp) {
                        char tempBuf[32];
                        FormatTempCompact(tempBuf, sizeof(tempBuf), g_memoryTemp, g_Config.useFahrenheit);
                        ImGui::SameLine(0, 2);
                        ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), " %s", tempBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showNetworkDownload || g_Config.showNetworkUpload) {
                    if (needSep) { ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.35f,.40f,1), " | "); ImGui::SameLine(); }
                    char rateBuf[48];
                    if (g_Config.showNetworkDownload) {
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkDownloadBps);
                        ImGui::TextColored(overlayPalette.network, "下载 %s", rateBuf);
                    }
                    if (g_Config.showNetworkUpload) {
                        if (g_Config.showNetworkDownload) ImGui::SameLine(0, 6.f * ovSc);
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkUploadBps);
                        ImGui::TextColored(overlayPalette.network, "上传 %s", rateBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showDiskTemp) {
                    if (needSep) { ImGui::SameLine(); ImGui::TextColored(ImVec4(.35f,.35f,.40f,1), " | "); ImGui::SameLine(); }
                    char tempBuf[32];
                    FormatTempCompact(tempBuf, sizeof(tempBuf), g_diskTemp, g_Config.useFahrenheit);
                    ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), "SSD %s", tempBuf);
                    needSep = true;
                }
                
                // Process name / time on second line (compact)
                if ((g_Config.showFPS && g_Config.showProcessName && g_targetProcessName[0]) || g_Config.showTime) {
                    char timeBuf[32] = {};
                    if (g_Config.showTime)
                        FormatOverlayTime(g_Config, timeBuf, sizeof(timeBuf));
                    ImGui::SetWindowFontScale(0.78f * ovSc);
                    if (g_Config.showFPS && g_Config.showProcessName && g_targetProcessName[0])
                        ImGui::TextColored(ImVec4(.42f,.52f,.42f,1), "%s", g_targetProcessName);
                    if (g_Config.showTime) {
                        if (g_Config.showFPS && g_Config.showProcessName && g_targetProcessName[0])
                            ImGui::SameLine(0, 10.f * ovSc);
                        ImGui::TextColored(ImVec4(.55f,.65f,.78f,1), "%s", timeBuf);
                    }
                    ImGui::SetWindowFontScale(ovSc);
                }
                ImGui::SetWindowFontScale(1.0f);
            }
            // ═══════════════════════════════════════════════════════════
            // VERTICAL VIEW (default)
            // ═══════════════════════════════════════════════════════════
            else {
                ImGui::SetWindowFontScale(ovSc);
                bool needSep = false;

                // FPS
                if (g_Config.showFPS) {
                    if (displayFps > 0) {
                        ImGui::TextColored(FpsTierColor(displayFps),
                                           "FPS  %.0f", displayFps);
                    } else {
                        ImGui::TextColored(ImVec4(.50f,.50f,.55f,1),
                                           "FPS  ---");
                    }
                    // Show tracked process name
                    if (g_Config.showProcessName) {
                        if (g_targetProcessName[0]) {
                            ImGui::SetWindowFontScale(0.82f * ovSc);
                            ImGui::TextColored(ImVec4(.42f,.55f,.42f,1), "  %s", g_targetProcessName);
                            ImGui::SetWindowFontScale(ovSc);
                        } else {
                            ImGui::SetWindowFontScale(0.82f * ovSc);
                            ImGui::TextColored(ImVec4(.50f,.50f,.55f,1), "  （未检测到进程）");
                            ImGui::SetWindowFontScale(ovSc);
                        }
                    }
                    if (g_Config.showTime) {
                        char timeBuf[32];
                        FormatOverlayTime(g_Config, timeBuf, sizeof(timeBuf));
                        ImGui::SetWindowFontScale(0.82f * ovSc);
                        ImGui::TextColored(ImVec4(.55f,.65f,.78f,1), "  %s", timeBuf);
                        ImGui::SetWindowFontScale(ovSc);
                    }
                    needSep = true;
                } else if (g_Config.showTime) {
                    char timeBuf[32];
                    FormatOverlayTime(g_Config, timeBuf, sizeof(timeBuf));
                    ImGui::TextColored(ImVec4(.55f,.65f,.78f,1), "时间  %s", timeBuf);
                    needSep = true;
                }

                // CPU
                {
                    const bool wantCpuHzV =
                        g_Config.showCpuFreq;
                    const bool wantCpuPwrV =
                        g_Config.showCpuPower && g_lhwmAvailable && !g_lhwmCpuPowerPath.empty();
                    const bool wantCpuFanV =
                        g_Config.showCpuFan;
                    if (g_Config.showCpuUsage || g_Config.showCpuTemp || wantCpuHzV || wantCpuPwrV || wantCpuFanV) {
                        if (needSep) {
                            ImGui::Spacing();
                            ImGui::Separator();
                            ImGui::Spacing();
                        }
                        const bool hasCpuTempVal = g_cpuTempAvailable && g_cpuTemp > 0;
                        if (g_Config.showCpuUsage)
                            ImGui::TextColored(ColorByLoad(cpuUsage), "CPU  %.0f%%", cpuUsage);
                        if (g_Config.showCpuTemp && hasCpuTempVal) {
                            float dispTemp = ToDisplayTemp(g_cpuTemp, g_Config.useFahrenheit);
                            ImVec4 tc = g_cpuTemp > 85 ? overlayPalette.critical
                                : g_cpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                            if (g_Config.showCpuUsage) ImGui::SameLine();
                            else ImGui::TextColored(ImVec4(.82f, .82f, .88f, 1), "CPU  ");
                            if (!g_Config.showCpuUsage) ImGui::SameLine(0, 0);
                            ImGui::TextColored(tc, "%.0f\xC2\xB0%s", dispTemp,
                                               g_Config.useFahrenheit ? "F" : "C");
                        } else if (g_Config.showCpuTemp && !g_Config.showCpuUsage) {
                            ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "CPU  ---");
                        }

                        if (wantCpuPwrV && g_cpuPower > 0.f)
                            ImGui::TextColored(overlayPalette.power, "功耗  %.0f W", g_cpuPower);
                        if (wantCpuFanV) {
                            char fanBuf[32];
                            FormatFanValue(fanBuf, sizeof(fanBuf), g_cpuFanRpm, g_lhwmCpuFanIsPercent);
                            ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "风扇  %s", fanBuf);
                        }
                        ImGui::SetWindowFontScale(0.82f * ovSc);
                        ImGui::TextColored(ImVec4(.42f, .42f, .48f, 1), "  %s", g_cpuName);
                        ImGui::SetWindowFontScale(ovSc);
                        if (wantCpuHzV) {
                            ImGui::Dummy(ImVec2(0, 3.f * ovSc));
                            ImGui::TextColored(ImVec4(.48f, .58f, .65f, 1), "CPU MHz");
                            ImGui::SameLine();
                            DrawMiniSpark("##vsp_cpu", g_cpuSpark, g_cpuSparkN, g_cpuClockMHz,
                                          ImVec2(130.f * ovSc, 24.f * ovSc));
                        }
                        needSep = true;
                    }
                }

                // GPU stats via LHWM
                {
                    const bool wantGpuHzV =
                        g_Config.showGpuCoreFreq;
                    const bool wantGpuPwrV =
                        g_Config.showGpuPower && g_lhwmAvailable && !g_lhwmGpuPowerPath.empty();
                    const bool wantGpuFanV =
                        g_Config.showGpuFan;
                    const bool gpuVertBlock = g_Config.showGpuUsage || g_Config.showGpuTemp || g_Config.showGpuMemTemp || wantGpuHzV ||
                                              ((g_Config.showVRAMPercent || g_Config.showVRAMUsage) && g_lhwmAvailable && g_gpuCount > 0) ||
                                              wantGpuPwrV || wantGpuFanV;
                    if (gpuVertBlock) {
                        if (needSep) {
                            ImGui::Spacing();
                            ImGui::Separator();
                            ImGui::Spacing();
                        }

                        float dispGpuLoad = g_gpuUsage;
                        float dispGpuTemp = g_gpuTemp;
                        float dispVramUsed = g_vramUsed;
                        float dispVramTotal = g_vramTotal;
                        bool hasGpuData = (g_lhwmAvailable && g_gpuCount > 0) || g_gpuCoreClockMHz > 0.f || g_gpuFanRpm > 0.f || g_gpuMemTemp > 0.f;

                        if (hasGpuData) {
                            if (g_Config.showGpuUsage)
                                ImGui::TextColored(ColorByLoad(dispGpuLoad), "GPU  %.0f%%", dispGpuLoad);
                            if (g_Config.showGpuTemp && dispGpuTemp > 0) {
                                float dispTemp = ToDisplayTemp(dispGpuTemp, g_Config.useFahrenheit);
                                ImVec4 tc = dispGpuTemp > 85 ? overlayPalette.critical
                                : dispGpuTemp > 70 ? overlayPalette.warning : overlayPalette.normal;
                                if (g_Config.showGpuUsage) ImGui::SameLine();
                                else ImGui::TextColored(ImVec4(.82f, .82f, .88f, 1), "GPU  ");
                                if (!g_Config.showGpuUsage) ImGui::SameLine(0, 0);
                                ImGui::TextColored(tc, "%.0f\xC2\xB0%s", dispTemp,
                                                   g_Config.useFahrenheit ? "F" : "C");
                            } else if (g_Config.showGpuTemp && !g_Config.showGpuUsage) {
                                ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "GPU  ---");
                            }
                            // VRAM usage
                            if ((g_Config.showVRAMPercent || g_Config.showVRAMUsage) && dispVramTotal > 0) {
                                float vramPct = (dispVramUsed / dispVramTotal) * 100.0f;
                                if (g_Config.showVRAMPercent)
                                    ImGui::TextColored(ColorByLoad(vramPct), "显存 %.0f%%", vramPct);
                                if (g_Config.showVRAMUsage) {
                                    if (g_Config.showVRAMPercent)
                                        ImGui::SameLine();
                                    ImGui::TextColored(ImVec4(.70f, .70f, .75f, 1),
                                                       "%s%.1f / %.0f GB",
                                                       g_Config.showVRAMPercent ? " " : "显存 ",
                                                       dispVramUsed, dispVramTotal);
                                }
                            }
                            if (wantGpuPwrV && g_gpuPower > 0.f)
                                ImGui::TextColored(overlayPalette.power, "功耗  %.0f W", g_gpuPower);
                            if (g_Config.showGpuMemTemp) {
                                char tempBuf[32];
                                FormatTempCompact(tempBuf, sizeof(tempBuf), g_gpuMemTemp, g_Config.useFahrenheit);
                                ImGui::TextColored(ImVec4(1.00f, .62f, .35f, 1), "显存温度  %s", tempBuf);
                            }
                            if (wantGpuFanV) {
                                char fanBuf[32];
                                FormatFanValue(fanBuf, sizeof(fanBuf), g_gpuFanRpm, g_lhwmGpuFanIsPercent);
                                ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "风扇  %s", fanBuf);
                            }
                        } else {
                            ImGui::TextColored(ImVec4(.50f, .50f, .55f, 1), "GPU  N/A");
                        }
                        ImGui::SetWindowFontScale(0.82f * ovSc);
                        const std::string gpuNameSnapshot = GetGpuNameSnapshot();
                        ImGui::TextColored(ImVec4(.42f, .42f, .48f, 1),
                                           "  %s", gpuNameSnapshot.c_str());
                        ImGui::SetWindowFontScale(ovSc);
                        if (wantGpuHzV && hasGpuData) {
                            ImGui::Dummy(ImVec2(0, 3.f * ovSc));
                            ImGui::TextColored(ImVec4(.48f, .58f, .65f, 1), "GPU MHz");
                            ImGui::SameLine();
                            DrawMiniSpark("##vsp_gpu", g_gpuSpark, g_gpuSparkN, g_gpuCoreClockMHz,
                                          ImVec2(130.f * ovSc, 24.f * ovSc));
                        }
                        needSep = true;
                    }
                }

                if (g_Config.showSystemFan) {
                    if (needSep) { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }
                    char fanBuf[32];
                    FormatFanValue(fanBuf, sizeof(fanBuf), g_systemFanRpm, false);
                    ImGui::TextColored(ImVec4(.60f, .80f, .90f, 1), "系统风扇  %s", fanBuf);
                    needSep = true;
                }

                // RAM
                if (g_Config.showRAMPercent || g_Config.showRAMUsage) {
                    if (needSep) { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }
                    float pct = (ramUsed / ramTotal) * 100;
                    if (g_Config.showRAMPercent)
                        ImGui::TextColored(ColorByLoad(pct), "内存  %.0f%%", pct);
                    if (g_Config.showRAMUsage) {
                        if (g_Config.showRAMPercent)
                            ImGui::SameLine();
                        ImGui::TextColored(ImVec4(.70f,.70f,.75f,1),
                                           "%s%.1f / %.1f GB",
                                           g_Config.showRAMPercent ? " " : "内存  ",
                                           ramUsed, ramTotal);
                    }
                    if (g_Config.showMemoryTemp) {
                        char tempBuf[32];
                        FormatTempCompact(tempBuf, sizeof(tempBuf), g_memoryTemp, g_Config.useFahrenheit);
                        ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), "温度 %s", tempBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showNetworkDownload || g_Config.showNetworkUpload) {
                    if (needSep) { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }
                    char rateBuf[48];
                    if (g_Config.showNetworkDownload) {
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkDownloadBps);
                        ImGui::TextColored(overlayPalette.network, "下载  %s", rateBuf);
                    }
                    if (g_Config.showNetworkUpload) {
                        FormatNetworkRate(rateBuf, sizeof(rateBuf), g_networkUploadBps);
                        ImGui::TextColored(overlayPalette.network, "上传  %s", rateBuf);
                    }
                    needSep = true;
                }

                if (g_Config.showDiskTemp) {
                    if (needSep) { ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing(); }
                    char tempBuf[32];
                    FormatTempCompact(tempBuf, sizeof(tempBuf), g_diskTemp, g_Config.useFahrenheit);
                    ImGui::TextColored(ImVec4(.85f, .78f, .55f, 1), "SSD  %s", tempBuf);
                    needSep = true;
                }
                ImGui::SetWindowFontScale(1.0f);
            }
            
            g_FeatureRegistry.DrawOverlay(g_FeatureContext);

            // ── Show helper text when CTRL is held ──
            if (ctrlHeld) {
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                float helpSc = 0.85f * ovSc;
                ImGui::SetWindowFontScale(helpSc);
                ImGui::TextColored(ImVec4(0.5f, 0.75f, 1.0f, 1.0f), "拖动可移动 | 右键打开菜单");
                ImGui::SetWindowFontScale(1.0f);
            }

            if (glass)
                GlassBackdrop::ProtectText(*ImGui::GetWindowDrawList(), overlayBgAlpha);
            ImGui::End();

            if (g_Config.layoutStyle == LAYOUT_STEAM || g_Config.layoutStyle == LAYOUT_GAMEPP) {
                ImGui::PopStyleColor(2);
                ImGui::PopStyleVar(4);
            }

            Present(0, 0, 0, 0);
            if (showBlur && !g_D3DRecoveryPending && g_LastOverlayPresentResult == S_OK)
                GlassBackdrop::PlacePanel(g_hwnd, g_overlayBounds);
            else
                GlassBackdrop::HidePanel();
#if defined(FPSOVERLAY_UI_QA)
            ++qaDrawCount;
#endif
            if (!g_isDragging && g_listeningFor == 0)
                MsgWaitForMultipleObjectsEx(0, nullptr, g_ShowLiveSettings ? 4 : 12,
                                            QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }

    // ═══ Cleanup ═══
#if defined(FPSOVERLAY_UI_QA)
    LogLine("QA overlay frames submitted: %llu", qaDrawCount);
#endif
    g_Running = false;
    if (!SaveConfig(g_Config)) {
        Sleep(100);
        SaveConfig(g_Config);
    }
    GlassBackdrop::DestroyPanel();
    DestroyLiveSettingsWindow();
    g_videoFullscreenDetector.SetEnabled(false);
    g_FeatureRegistry.Shutdown();
    g_lhwmReadsPaused.store(true, std::memory_order_release);
    if (g_lhwmInitThread.joinable())
        g_lhwmInitThread.join();
    StopLhwmPollWorkers();
    StopWmiCpuWorker();
    ShutdownWindowsPowerCounters();
    StopEtwSession();
    g_frameTelemetry.Shutdown();
    if (g_Mode == MODE_OVERLAY) RemoveTrayIcon();
    ReleaseHeaderIconTextures();
    ShutdownBackends();
    ImGui::DestroyContext(g_MainImGuiContext);
    g_MainImGuiContext = nullptr;
    PublishCommandTargetWindow(nullptr);
    DestroyWindow(g_hwnd);
    UnregisterClass("FPSOverlay", g_hInstance);
    UnregisterClassW(kLiveSettingsWindowClass, g_hInstance);
    UnregisterClass("FPSOverlayTray", g_hInstance);
    ShutdownWMI();

    return 0;
}

// ═══════════════════════════════════════════════════════════════════════════
// Window procedure
// ═══════════════════════════════════════════════════════════════════════════
LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg)
    {
    case WM_CLOSE:
        if (g_Mode == MODE_CONFIG) {
            g_Running = false;
        }
        return 0;
    case WM_SETTINGCHANGE:
    case WM_DWMCOMPOSITIONCHANGED:
    case WM_THEMECHANGED:
        GlassBackdrop::dirty = true;
        break;
    case WM_SHOWWINDOW:
        if (!wParam && hWnd == g_hwnd)
            GlassBackdrop::HidePanel();
        break;
    case WM_DESTROY:
        if (hWnd == g_hwnd) {
            GlassBackdrop::DestroyPanel();
            if (hWnd == GlassBackdrop::settingsWindow)
                GlassBackdrop::settingsWindow = nullptr;
        }
        if (g_commandTargetHwnd.load(std::memory_order_acquire) == hWnd)
            PublishCommandTargetWindow(nullptr);
        if (hWnd == g_hwnd && g_Mode == MODE_OVERLAY && g_Running) {
            g_overlayBounds = {};
            g_overlayDrag = {};
            g_isDragging = false;
            g_OverlayHostRecoveryPending = true;
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMSUSPEND) {
            g_PowerSuspendTick.store(GetTickCount64(), std::memory_order_release);
            GlassBackdrop::HidePanel();
            PauseLhwmReadsForSuspend();
            DetachOverlayOwnerWindow("power suspend");
        } else if (wParam == PBT_APMRESUMEAUTOMATIC ||
                   wParam == PBT_APMRESUMECRITICAL ||
                   wParam == PBT_APMRESUMESUSPEND) {
            const ULONGLONG suspendTick =
                g_PowerSuspendTick.exchange(0, std::memory_order_acq_rel);
            if (suspendTick != 0) {
                const ULONGLONG now = GetTickCount64();
                g_LastSuspendDurationMs.store(
                    now >= suspendTick ? now - suspendTick : 0,
                    std::memory_order_relaxed);
                g_PowerResumeSequence.fetch_add(1, std::memory_order_release);
            }
            g_frameTelemetry.NotifyPowerResume();
            if (g_Mode == MODE_OVERLAY) {
                ScheduleEtwSessionRecovery("Windows power resume",
                                           kEtwResumeRecoveryDelayMs);
            }
            g_PowerResumePending = true;
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (g_lhwmInitFinished.load(std::memory_order_acquire))
            ScheduleLhwmRecoveryAfterDisplayChange();
        if (g_Mode == MODE_OVERLAY) {
            ScheduleEtwSessionRecovery("display or graphics driver change",
                                       kEtwResumeRecoveryDelayMs);
            ScheduleOverlayDisplayRefresh(750, "Windows display change");
        }
        return 0;
    case WM_GETMINMAXINFO:
        if (g_Mode == MODE_CONFIG && lParam) {
            MINMAXINFO* mmi = (MINMAXINFO*)lParam;
            mmi->ptMinTrackSize.x = ScalePx(kConfigDlgMinOuterW);
            mmi->ptMinTrackSize.y = ScalePx(kConfigDlgMinOuterH);
        }
        return 0;
    case WM_DPICHANGED:
        if (lParam) {
            RECT* suggested = (RECT*)lParam;
            SetWindowPos(hWnd, nullptr,
                         suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        RebuildUiForDpi(hWnd);
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            GlassBackdrop::HidePanel();
        if (g_pd3dDevice && g_pSwapChain && !g_D3DRecoveryPending &&
            wParam != SIZE_MINIMIZED && LOWORD(lParam) != 0 && HIWORD(lParam) != 0) {
            g_pd3dDeviceContext->OMSetRenderTargets(0, nullptr, nullptr);
            CleanupRenderTarget();
            const HRESULT resizeResult = g_pSwapChain->ResizeBuffers(
                0, (UINT)LOWORD(lParam), (UINT)HIWORD(lParam),
                DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(resizeResult)) {
                RequestD3DRecovery(resizeResult, "ResizeBuffers failed");
            } else if (!CreateRenderTarget()) {
                RequestD3DRecovery(g_LastD3DError, "render target recreation failed");
            }
        }
        return 0;
    case WM_TRAYICON:
        if (IsTrayActivation(lParam)) {
            QueueShowSettings();
            return 0;
        }
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            StartSettingsTrace("tray");
            POINT pt; GetCursorPos(&pt);
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING, IDM_SETTINGS, L"打开设置中心");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            // Show/Hide toggle based on current visibility
            if (g_OvlVisible)
                AppendMenuW(m, MF_STRING, IDM_HIDE, L"隐藏覆盖层");
            else
                AppendMenuW(m, MF_STRING, IDM_SHOW, L"显示覆盖层");
            AppendMenuW(m,
                        MF_STRING | (g_Config.desktopOnlyMode ? MF_CHECKED
                                                             : MF_UNCHECKED),
                        IDM_DESKTOP_ONLY, L"启用自动隐藏");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, IDM_RESCAN_SENSORS, L"重新扫描传感器");
            AppendMenuW(m, MF_STRING, IDM_COPY_DIAGNOSTIC_SUMMARY, L"复制诊断摘要");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");
            g_SettingsTrace.foregroundMenuStartUs = PerfNowUs();
            g_SettingsTrace.foregroundMenuEndUs = PerfNowUs();
            g_SettingsTrace.popupStartUs = PerfNowUs();
            int cmd = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                     pt.x, pt.y, 0, hWnd, nullptr);
            g_SettingsTrace.popupEndUs = PerfNowUs();
            DestroyMenu(m);
            PostMessageW(hWnd, WM_NULL, 0, 0);
            // Handle the command directly
            switch (cmd) {
                case IDM_SHOW:     SetOverlayVisibility(true, "tray show"); break;
                case IDM_HIDE:     SetOverlayVisibility(false, "tray hide"); break;
                case IDM_DESKTOP_ONLY:
                    g_Config.desktopOnlyMode = !g_Config.desktopOnlyMode;
                    g_trayDesktopOnlyMode.store(g_Config.desktopOnlyMode,
                                                std::memory_order_relaxed);
                    SaveConfig(g_Config);
                    break;
                case IDM_RESCAN_SENSORS: RescanPowerSensors();       break;
                case IDM_COPY_DIAGNOSTIC_SUMMARY:
                    CopyDiagnosticSummaryToClipboard();
                    break;
                case IDM_SETTINGS: QueueShowSettings();           break;
                case IDM_EXIT:     g_Pending = CMD_EXIT;           break;
            }
        }
        return 0;
    case WM_CONTEXTMENU:
        // Right-click on overlay window itself - only show if Ctrl is held AND cursor is over overlay
        // This prevents showing our menu when user right-clicked elsewhere
        if (g_Mode == MODE_OVERLAY) {
            bool ctrlHeld = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            POINT pt; GetCursorPos(&pt);
            // Only show menu if Ctrl is held AND cursor is over the overlay
            if (ctrlHeld && OverlayContainsScreenPoint(hWnd, pt)) {
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, IDM_SETTINGS, L"打开设置中心");
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_HIDE, L"隐藏覆盖层");
                AppendMenuW(m, MF_STRING, IDM_RESET_POS, L"重置位置");
                AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(m, MF_STRING, IDM_EXIT, L"退出");
                SetForegroundWindow(hWnd);
                int cmd = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                         pt.x, pt.y, 0, hWnd, nullptr);
                DestroyMenu(m);
                switch (cmd) {
                    case IDM_HIDE:       SetOverlayVisibility(false, "overlay menu"); break;
                    case IDM_RESET_POS:
                        g_Config.customX = -1.f;
                        g_Config.customY = -1.f;
                        g_overlayForceCornerSnap = true;
                        MarkConfigDirty();
                        break;
                    case IDM_SETTINGS: QueueShowSettings();           break;
                    case IDM_EXIT:     g_Pending = CMD_EXIT;           break;
                }
            }
        }
        return 0;
    case WM_APP_TRAY_COMMAND:
        if ((UINT)wParam == IDM_SETTINGS)
            StartSettingsTrace("tray-command");
        switch ((UINT)wParam) {
            case IDM_SHOW:     SetOverlayVisibility(true, "tray show"); break;
            case IDM_HIDE:     SetOverlayVisibility(false, "tray hide"); break;
            case IDM_RESTORE_OVERLAY: QueueOverlayRestore(); break;
            case IDM_DESKTOP_ONLY:
                g_Config.desktopOnlyMode = !g_Config.desktopOnlyMode;
                g_trayDesktopOnlyMode.store(g_Config.desktopOnlyMode,
                                            std::memory_order_relaxed);
                SaveConfig(g_Config);
                LogLine("Tray quick option: auto-hide %s",
                        g_Config.desktopOnlyMode ? "enabled" : "disabled");
                break;
            case IDM_RESCAN_SENSORS: RescanPowerSensors();         break;
            case IDM_COPY_DIAGNOSTIC_SUMMARY:
                CopyDiagnosticSummaryToClipboard();
                break;
            case IDM_SETTINGS: QueueShowSettings();            break;
            case IDM_EXIT:     g_Pending = CMD_EXIT;           break;
            case IDM_POWER_SHOW_SYSTEM:
                g_FeatureRegistry.ToggleLaptopPowerQuickOption(
                    LaptopPowerQuickOption::ShowSystemPower);
                SaveConfig(g_Config);
                break;
            case IDM_POWER_SHOW_KNOWN:
                g_FeatureRegistry.ToggleLaptopPowerQuickOption(
                    LaptopPowerQuickOption::ShowKnownComponentsPower);
                SaveConfig(g_Config);
                break;
            case IDM_POWER_SHOW_BATTERY:
                g_FeatureRegistry.ToggleLaptopPowerQuickOption(
                    LaptopPowerQuickOption::ShowBatteryDischargePower);
                SaveConfig(g_Config);
                break;
            case IDM_POWER_ALLOW_ESTIMATE:
                g_FeatureRegistry.ToggleLaptopPowerQuickOption(
                    LaptopPowerQuickOption::AllowEstimatedSystemPower);
                SaveConfig(g_Config);
                break;
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
            case IDM_SHOW:     SetOverlayVisibility(true, "menu show"); break;
            case IDM_HIDE:     SetOverlayVisibility(false, "menu hide"); break;
            case IDM_DESKTOP_ONLY:
                g_Config.desktopOnlyMode = !g_Config.desktopOnlyMode;
                g_trayDesktopOnlyMode.store(g_Config.desktopOnlyMode,
                                            std::memory_order_relaxed);
                SaveConfig(g_Config);
                break;
            case IDM_RESCAN_SENSORS: RescanPowerSensors();         break;
            case IDM_COPY_DIAGNOSTIC_SUMMARY:
                CopyDiagnosticSummaryToClipboard();
                break;
            case IDM_SETTINGS: QueueShowSettings();           break;
            case IDM_EXIT:     g_Pending = CMD_EXIT;           break;
        }
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

LRESULT CALLBACK LiveSettingsWndProc(HWND hWnd, UINT msg,
                                     WPARAM wParam, LPARAM lParam)
{
    if (g_LiveSettingsWindow.imguiContext &&
        g_LiveSettingsWindow.win32BackendInitialized) {
        ImGuiContext* previousContext = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(g_LiveSettingsWindow.imguiContext);
        const LRESULT handled =
            ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
        ImGui::SetCurrentContext(previousContext);
        if (handled)
            return handled;
    }

    switch (msg) {
    case WM_CLOSE:
        RequestCloseLiveSettings();
        return 0;
    case WM_GETMINMAXINFO:
        if (lParam) {
            MINMAXINFO* minMax = reinterpret_cast<MINMAXINFO*>(lParam);
            const UINT dpi = QueryDpiForWindowOrSystem(hWnd);
            minMax->ptMinTrackSize.x = MulDiv(kConfigDlgMinOuterW, dpi, 96);
            minMax->ptMinTrackSize.y = MulDiv(kConfigDlgMinOuterH, dpi, 96);
        }
        return 0;
    case WM_DPICHANGED:
        if (lParam) {
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hWnd, nullptr,
                         suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        g_LiveSettingsWindow.dpiRebuildPending = true;
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            g_LiveSettingsWindow.pendingWidth = LOWORD(lParam);
            g_LiveSettingsWindow.pendingHeight = HIWORD(lParam);
            g_LiveSettingsWindow.resizePending =
                g_LiveSettingsWindow.pendingWidth != 0 &&
                g_LiveSettingsWindow.pendingHeight != 0;
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0U) == SC_KEYMENU)
            return 0;
        break;
    case WM_NCDESTROY:
        if (GlassBackdrop::settingsWindow == hWnd)
            GlassBackdrop::settingsWindow = nullptr;
        if (g_LiveSettingsWindow.hwnd == hWnd)
            g_LiveSettingsWindow.hwnd = nullptr;
        break;
    default:
        break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static void InitializeTrayIconData(HWND owner)
{
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = owner;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIcon(g_hInstance, MAKEINTRESOURCE(1));
    if (!g_nid.hIcon)
        g_nid.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    lstrcpyW(g_nid.szTip, L"FPS Overlay  ·  单击打开设置，右键显示菜单");
}

static bool PublishTrayIcon(bool replaceExisting)
{
    const HWND owner = g_nid.hWnd;
    if (!owner)
        return false;

    if (replaceExisting && g_trayIconPublished &&
        Shell_NotifyIconW(NIM_MODIFY, &g_nid)) {
        return true;
    }

    InitializeTrayIconData(owner);
    SetLastError(ERROR_SUCCESS);
    if (Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        g_trayIconPublished = true;
        g_nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
        return true;
    }
    const DWORD addErrorHint = GetLastError();

    // A timed-out NIM_ADD can still reach Explorer. A modify probe avoids
    // deleting an icon that the shell accepted after the caller timed out.
    if (Shell_NotifyIconW(NIM_MODIFY, &g_nid)) {
        g_trayIconPublished = true;
        return true;
    }

    g_trayIconPublished = false;
    LogLine("Tray icon publish failed: replace=%d addErrorHint=%lu shell=%p",
            replaceExisting ? 1 : 0,
            (unsigned long)addErrorHint,
            FindWindowW(L"Shell_TrayWnd", nullptr));
    return false;
}

static void ScheduleTrayRestoreRetry(HWND hWnd)
{
    static constexpr UINT retryDelaysMs[] = {1000, 3000, 8000, 15000, 30000};
    if (!hWnd)
        return;
    const size_t delayIndex = (std::min)(
        static_cast<size_t>(g_trayRestoreRetryIndex),
        ARRAYSIZE(retryDelaysMs) - 1);
    const UINT delay = retryDelaysMs[delayIndex];
    if (g_trayRestoreRetryIndex != UINT_MAX)
        ++g_trayRestoreRetryIndex;
    SetTimer(hWnd, kTrayRestoreTimerId, delay, nullptr);
    LogLine("Tray icon restore retry scheduled: attempt=%u delay=%u ms",
            g_trayRestoreRetryIndex, delay);
}

static void RestoreTrayIcon(HWND hWnd, bool explorerRestarted)
{
    const ULONGLONG now = GetTickCount64();
    if (!explorerRestarted && g_trayIconPublished &&
        g_trayRestoreRetryIndex == 0 && g_trayLastRestoreTick != 0 &&
        now - g_trayLastRestoreTick < 500) {
        return;
    }
    KillTimer(hWnd, kTrayRestoreTimerId);
    if (explorerRestarted)
        g_trayIconPublished = false;
    if (PublishTrayIcon(!explorerRestarted)) {
        g_trayRestoreRetryIndex = 0;
        g_trayLastRestoreTick = now;
        LogLine("Tray icon restored: explorerRestarted=%d",
                explorerRestarted ? 1 : 0);
    } else {
        ScheduleTrayRestoreRetry(hWnd);
    }
}

LRESULT CALLBACK TrayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    static LONGLONG menuCallbackUs = 0;
    static LONGLONG menuVisibleUs = 0;
    static DWORD menuQueueDelayMs = 0;

    if (g_TaskbarCreatedMessage != 0 &&
        msg == g_TaskbarCreatedMessage) {
        g_trayRestoreRetryIndex = 0;
        RestoreTrayIcon(hWnd, true);
        return 0;
    }

    switch (msg) {
    case WM_TRAYICON:
        if (IsTrayActivation(lParam)) {
            // Shell v4 can deliver both a button release and NIN_SELECT.
            // Keep window creation on the main thread even during host recovery.
            static ULONGLONG lastActivation = 0;
            const ULONGLONG now = GetTickCount64();
            if ((!lastActivation || now - lastActivation >= 120) &&
                PostThreadMessageW(g_mainThreadId, WM_APP_TRAY_COMMAND, IDM_SETTINGS, 0))
                lastActivation = now;
            return 0;
        }
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
            menuQueueDelayMs = fpsoverlay::time::MessageQueueDelayMs(
                fpsoverlay::time::MonotonicNowMs(), GetMessageTime());
            menuCallbackUs = PerfNowUs();
            menuVisibleUs = 0;

            POINT pt{};
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"打开设置中心");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            if (g_trayOverlayVisible.load(std::memory_order_relaxed))
                AppendMenuW(menu, MF_STRING, IDM_HIDE, L"隐藏覆盖层");
            else
                AppendMenuW(menu, MF_STRING, IDM_SHOW, L"显示覆盖层");
            AppendMenuW(menu, MF_STRING, IDM_RESTORE_OVERLAY, L"恢复覆盖层显示");
            AppendMenuW(
                menu,
                MF_STRING |
                    (g_trayDesktopOnlyMode.load(std::memory_order_relaxed)
                         ? MF_CHECKED : MF_UNCHECKED),
                IDM_DESKTOP_ONLY, L"启用自动隐藏");
            HMENU powerMenu = CreatePopupMenu();
            AppendMenuW(powerMenu,
                        MF_STRING | (g_trayShowSystemPower.load(std::memory_order_relaxed) ? MF_CHECKED : MF_UNCHECKED),
                        IDM_POWER_SHOW_SYSTEM, L"显示整机功耗");
            AppendMenuW(powerMenu,
                        MF_STRING | (g_trayShowKnownPower.load(std::memory_order_relaxed) ? MF_CHECKED : MF_UNCHECKED),
                        IDM_POWER_SHOW_KNOWN, L"显示已知组件功耗");
            AppendMenuW(powerMenu,
                        MF_STRING | (g_trayShowBatteryPower.load(std::memory_order_relaxed) ? MF_CHECKED : MF_UNCHECKED),
                        IDM_POWER_SHOW_BATTERY, L"显示电池放电功耗");
            AppendMenuW(powerMenu,
                        MF_STRING | (g_trayAllowEstimatedPower.load(std::memory_order_relaxed) ? MF_CHECKED : MF_UNCHECKED),
                        IDM_POWER_ALLOW_ESTIMATE, L"允许估算整机功耗");
            AppendMenuW(menu, MF_POPUP, (UINT_PTR)powerMenu, L"功耗显示");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, IDM_RESCAN_SENSORS, L"重新扫描传感器");
            AppendMenuW(menu, MF_STRING, IDM_COPY_DIAGNOSTIC_SUMMARY, L"复制诊断摘要");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");

            // A tray popup must have a foreground owner so Windows can dismiss
            // it when the user clicks elsewhere without choosing a command.
            SetForegroundWindow(hWnd);
            const LONGLONG trackCallUs = PerfNowUs();
            const int cmd = TrackPopupMenu(
                menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                pt.x, pt.y, 0, hWnd, nullptr);
            const LONGLONG menuReturnUs = PerfNowUs();
            DestroyMenu(menu);
            PostMessageW(hWnd, WM_NULL, 0, 0);

            LogLine(
                "Tray menu trace: queue=%lu ms prepare=%.3f ms callbackToVisible=%.3f ms "
                "visibleToSelection=%.3f ms command=%d",
                (unsigned long)menuQueueDelayMs,
                TraceMs(menuCallbackUs, trackCallUs),
                TraceMs(menuCallbackUs, menuVisibleUs),
                TraceMs(menuVisibleUs, menuReturnUs),
                cmd);
            const HWND target =
                g_commandTargetHwnd.load(std::memory_order_acquire);
            if (cmd == IDM_EXIT)
                PostThreadMessageW(g_mainThreadId, WM_QUIT, 0, 0);
            else if (cmd == IDM_SETTINGS || cmd == IDM_RESTORE_OVERLAY || cmd == IDM_COPY_DIAGNOSTIC_SUMMARY)
                PostThreadMessageW(g_mainThreadId, WM_APP_TRAY_COMMAND, (WPARAM)cmd, 0);
            else if (cmd != 0 && IsCurrentProcessCommandWindow(target))
                PostMessageW(target, WM_APP_TRAY_COMMAND, (WPARAM)cmd, 0);
        }
        return 0;
    case WM_INITMENUPOPUP:
        if (menuCallbackUs != 0 && menuVisibleUs == 0)
            menuVisibleUs = PerfNowUs();
        return 0;
    case WM_APP_TRAY_TOOLTIP:
        if (!fpsoverlay::win32::CopyWideString(
                g_nid.szTip, ARRAYSIZE(g_nid.szTip), L"FPS Overlay  ·  单击打开设置，右键显示菜单")) {
            LogLine("Tray tooltip copy failed");
        }
        if (!g_trayIconPublished || !Shell_NotifyIconW(NIM_MODIFY, &g_nid))
            RestoreTrayIcon(hWnd, false);
        return 0;
    case WM_APP_TRAY_RECOVERY_STATUS:
        {
            const PowerRecoveryStatus status =
                static_cast<PowerRecoveryStatus>(wParam);
            if (status == PowerRecoveryStatus::Idle)
                return 0;
            const UINT originalFlags = g_nid.uFlags;
            g_nid.uFlags = NIF_INFO;
            const wchar_t* recoveryMessage = nullptr;
            if (status == PowerRecoveryStatus::Recovering) {
                recoveryMessage = L"正在恢复监测，等待显卡和传感器稳定。";
                g_nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
            } else if (status == PowerRecoveryStatus::Recovered) {
                recoveryMessage = L"监测已恢复，硬件数据已重新刷新。";
                g_nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
            } else {
                recoveryMessage =
                    L"监测恢复超时，请在托盘选择“重新扫描传感器”。";
                g_nid.dwInfoFlags = NIIF_WARNING | NIIF_NOSOUND;
            }
            const bool titleCopied = fpsoverlay::win32::CopyWideString(
                g_nid.szInfoTitle, ARRAYSIZE(g_nid.szInfoTitle),
                L"FPS Overlay");
            const bool messageCopied = fpsoverlay::win32::CopyWideString(
                g_nid.szInfo, ARRAYSIZE(g_nid.szInfo), recoveryMessage);
            if (!titleCopied || !messageCopied)
                LogLine("Tray recovery notification text was truncated");
            Shell_NotifyIconW(NIM_MODIFY, &g_nid);
            g_nid.uFlags = originalFlags;
        }
        return 0;
    case WM_APP_TRAY_RESTORE:
        g_trayRestoreRetryIndex = 0;
        RestoreTrayIcon(hWnd, false);
        return 0;
    case WM_TIMER:
        if (wParam == kTrayRestoreTimerId) {
            KillTimer(hWnd, kTrayRestoreTimerId);
            if (PublishTrayIcon(false)) {
                g_trayRestoreRetryIndex = 0;
                g_trayLastRestoreTick = GetTickCount64();
                LogLine("Tray icon restored by retry");
            } else {
                ScheduleTrayRestoreRetry(hWnd);
            }
            return 0;
        }
        break;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC ||
            wParam == PBT_APMRESUMECRITICAL ||
            wParam == PBT_APMRESUMESUSPEND) {
            PostMessageW(hWnd, WM_APP_TRAY_RESTORE, 0, 0);
        }
        return TRUE;
    case WM_CLOSE:
        DestroyWindow(hWnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, kTrayRestoreTimerId);
        g_trayIconPublished = false;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

static void TrayThreadMain()
{
    HWND tray = CreateWindowExA(
        WS_EX_TOOLWINDOW,
        "FPSOverlayTray", "FPS Overlay Tray Owner", WS_POPUP,
        -32000, -32000, 1, 1,
        nullptr, nullptr, g_hInstance, nullptr);
    g_trayHwnd.store(tray, std::memory_order_release);

    if (tray) {
        if (g_TaskbarCreatedMessage != 0) {
            ChangeWindowMessageFilterEx(
                tray, g_TaskbarCreatedMessage, MSGFLT_ALLOW, nullptr);
        }
        InitializeTrayIconData(tray);
        if (!PublishTrayIcon(false))
            ScheduleTrayRestoreRetry(tray);
    } else {
        LogLine("Tray owner window creation failed: err=%lu",
                static_cast<unsigned long>(GetLastError()));
    }

    if (g_trayReadyEvent)
        SetEvent(g_trayReadyEvent);

    if (tray) {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayIconPublished = false;
    }
    g_trayHwnd.store(nullptr, std::memory_order_release);
}
