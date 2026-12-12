#pragma once

#include <cstddef>
#include <windows.h>

enum class FeatureFrameProviderSource : unsigned char {
    Unknown = 0,
    LegacyEtw = 1,
    PresentMon = 2,
};

struct FeatureContext {
    float fps = 0.0f;
    float frametimeMs = 0.0f;
    float frameTimeOnePercentLowFps = 0.0f;
    unsigned long long frameTimeSampleCount = 0;
    DWORD frameTimeStatsProcessId = 0;
    bool hasFrameTimeOnePercentLowFps = false;
    const unsigned int* frameTimeHistogramCounts = nullptr;
    const double* frameTimeHistogramSumsMs = nullptr;
    size_t frameTimeHistogramBinCount = 0;
    double frameTimeHistogramBinWidthMs = 0.0;
    unsigned long long frameTimeHistogramSequence = 0;
    unsigned long long frameTimeHistogramSegment = 0;
    unsigned long long frameTimeHistogramTotalSamples = 0;
    unsigned int frameTimeHistogramSource = 0;
    DWORD frameTimeHistogramProcessId = 0;
    int frameDataSourceMode = 0;
    FeatureFrameProviderSource frameProviderSource =
        FeatureFrameProviderSource::LegacyEtw;
    bool frameProviderFallbackActive = false;
    bool presentMonHealthy = false;
    char frameProviderName[64] = "Legacy ETW";
    char frameProviderDetail[192] = "";
    char frameAlgorithmVersion[64] = "legacy-etw-v1-golden";
    char presentMonVersion[32] = "";

    float cpuUsage = 0.0f;
    float cpuTempC = 0.0f;
    bool hasCpuTemp = false;

    float gpuUsage = 0.0f;
    bool hasGpuUsage = false;
    float gpuTempC = 0.0f;
    bool hasGpuTemp = false;
    float gpuPowerW = 0.0f;
    bool hasGpuPower = false;
    float discreteGpuPowerW = 0.0f;
    bool hasDiscreteGpuPower = false;
    float cpuPackagePowerW = 0.0f;
    bool hasCpuPackagePower = false;
    float cpuMemoryPowerW = 0.0f;
    bool hasCpuMemoryPower = false;
    float cpuPlatformPowerW = 0.0f;
    bool hasCpuPlatformPower = false;
    bool gpuPowerIsDiscrete = false;
    unsigned long long powerSensorSampleSequence = 0;
    unsigned long long powerSensorSampleAgeMs = 0;
    bool hasPowerSensorSample = false;
    bool powerSampleFromComparison = false;
    bool powerSampleInvalidated = false;
    unsigned long long hardwareSensorSampleAgeMs = 0;
    bool hasHardwareSensorSample = false;
    bool hardwareSensorDataStale = false;

    float vramUsedGb = 0.0f;
    float vramTotalGb = 0.0f;
    float ramUsedGb = 0.0f;
    float ramTotalGb = 0.0f;
    float cpuFanRpm = 0.0f;
    float gpuFanRpm = 0.0f;
    float systemFanRpm = 0.0f;
    float diskActivityPercent = 0.0f;
    int diskCount = 0;
    float networkUtilizationPercent = 0.0f;
    float displayBrightnessPercent = 50.0f;
    bool hasDisplayBrightness = false;
    bool isRogStrixG815LR = false;

    char foregroundWindowTitle[256] = "";
    char gameProcessName[768] = "";
    char cpuName[256] = "";
    char gpuName[256] = "";
    DWORD gameProcessId = 0;
    DWORD etwGameProcessId = 0;
    float etwGameFps = 0.0f;
    bool hasEtwGameFps = false;
    bool gameProcessExcludedFromSession = false;
    DWORD gameSessionProcessIdToDiscard = 0;
    bool isInGame = false;
    bool isOnAcPower = true;
    bool acOnline = true;
    int batteryPercent = 0;
    bool hasBatteryPercent = false;
    bool batteryCharging = false;
    unsigned long long powerResumeSequence = 0;
    unsigned long long lastSuspendDurationMs = 0;
    float acInputPowerW = 0.0f;
    bool hasAcInputPower = false;
    char acInputPowerSource[96] = "";
    float batteryChargePowerW = 0.0f;
    bool hasBatteryChargePower = false;
    float batteryDischargePowerW = 0.0f;
    bool hasBatteryDischargePower = false;
    float estimatedSystemPowerW = 0.0f;
    bool hasEstimatedSystemPower = false;
    bool systemPowerEstimated = false;
    char powerSource[96] = "";
    char automaticSystemPowerSource[128] = "";
    int systemPowerEstimateConfidence = 0;
    float systemPowerEstimateUncertaintyW = 0.0f;
    char systemPowerEstimateBreakdown[384] = "";
    char powerFailureReason[96] = "";
    void (*rescanPowerSensors)() = nullptr;
    SYSTEMTIME currentTime = {};

    bool overlayVisible = true;
    bool gameppLayout = false;
    bool requestOverlayVisible = false;
    bool hasOverlayVisibilityRequest = false;
};
