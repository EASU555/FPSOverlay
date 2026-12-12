#include "FeatureRegistry.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "imgui.h"
#include "GameSessionReportFeature.h"
#include "LaptopPowerFeature.h"
#include "MonitoringAlertState.h"
#include "ResolutionScalingFeature.h"
#include "SettingsUi.h"

namespace {

class TemperatureAlertFeature final : public Feature {
public:
    const char* name() const override { return "温度警告"; }
    const char* configKey() const override { return "feature.temperature_alert"; }
    bool enabled() const override { return enabled_; }
    void setEnabled(bool value) override { enabled_ = value; }

    void SetThreshold(int value) { thresholdC_ = std::clamp(value, 50, 110); }
    int Threshold() const { return thresholdC_; }

    void DrawOverlay(const FeatureContext& context) override
    {
        if (!enabled_) return;
        const bool cpuHot = MonitoringAlerts::ValidTemperature(
            context.hasCpuTemp, context.hardwareSensorDataStale, context.cpuTempC) &&
            context.cpuTempC >= static_cast<float>(thresholdC_);
        const bool gpuHot = MonitoringAlerts::ValidTemperature(
            context.hasGpuTemp, context.hardwareSensorDataStale, context.gpuTempC) &&
            context.gpuTempC >= static_cast<float>(thresholdC_);
        if (!cpuHot && !gpuHot) return;

        ImGui::Spacing();
        ImGui::Separator();
        if (cpuHot)
            ImGui::TextColored(SettingsUi::Danger(), "CPU 温度警告 %.0f°C", context.cpuTempC);
        if (gpuHot)
            ImGui::TextColored(ImVec4(1.0f, 0.25f, 0.18f, 1.0f), "GPU 温度警告 %.0f°C", context.gpuTempC);
    }

    bool DrawSettings(FeatureContext&) override
    {
        bool changed = false;
        bool en = enabled_;
        if (SettingsUi::CheckboxRow("启用温度警告", &en)) {
            enabled_ = en;
            changed = true;
        }
        ImGui::BeginDisabled(!enabled_);
        changed |= SettingsUi::SliderIntRow("温度阈值", "温度阈值##temperature_alert", &thresholdC_, 50, 110, "%d°C");
        ImGui::EndDisabled();
        return changed;
    }

private:
    bool enabled_ = true;
    int thresholdC_ = 85;
};

class LowFpsAlertFeature final : public Feature {
public:
    const char* name() const override { return "低帧率提醒"; }
    const char* configKey() const override { return "feature.low_fps_alert"; }
    bool enabled() const override { return enabled_; }
    void setEnabled(bool value) override
    {
        if (enabled_ == value)
            return;
        enabled_ = value;
        state_.Reset();
    }

    void SetThreshold(int value)
    {
        const int normalized = std::clamp(value, 15, 240);
        if (normalized != threshold_) {
            threshold_ = normalized;
            state_.Reset();
        }
    }
    int Threshold() const { return threshold_; }
    void SetSeconds(float value)
    {
        const float normalized = MonitoringAlerts::NormalizeLowFpsSeconds(value);
        if (normalized != seconds_) {
            seconds_ = normalized;
            state_.Reset();
        }
    }
    float Seconds() const { return seconds_; }

    void Update(FeatureContext& context) override
    {
        if (!enabled_) {
            state_.Reset();
            return;
        }
        state_.Update(context.gameProcessId, context.isInGame, context.fps,
                      threshold_, seconds_, fpsoverlay::time::MonotonicNowMs());
    }

    void DrawOverlay(const FeatureContext& context) override
    {
        if (!enabled_ || !state_.Active() || !context.isInGame ||
            context.gameProcessId != state_.ProcessId() ||
            !std::isfinite(context.fps) || context.fps <= 0.0f ||
            context.fps >= static_cast<float>(threshold_)) return;
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.15f, 1.0f),
                           "FPS 偏低 %.0f < %d，已持续 %.1fs",
                           context.fps, threshold_, state_.DurationSeconds());
    }

    bool DrawSettings(FeatureContext&) override
    {
        bool changed = false;
        bool en = enabled_;
        if (SettingsUi::CheckboxRow("启用低 FPS 提醒", &en)) {
            setEnabled(en);
            changed = true;
        }
        ImGui::BeginDisabled(!enabled_);
        int threshold = threshold_;
        if (SettingsUi::SliderIntRow("FPS 阈值", "FPS 阈值##low_fps", &threshold, 15, 240)) {
            SetThreshold(threshold);
            changed = true;
        }
        float seconds = seconds_;
        if (SettingsUi::SliderFloatRow("持续秒数", "持续秒数##low_fps", &seconds, 1.0f, 15.0f, "%.1fs")) {
            SetSeconds(seconds);
            changed = true;
        }
        ImGui::EndDisabled();
        return changed;
    }

private:
    bool enabled_ = true;
    int threshold_ = 45;
    float seconds_ = 3.0f;
    MonitoringAlerts::LowFpsState state_;
};

class GameAutoOverlayFeature final : public Feature {
public:
    const char* name() const override { return "游戏自动悬浮窗"; }
    const char* configKey() const override { return "feature.game_auto_overlay"; }
    bool enabled() const override { return enabled_; }
    void setEnabled(bool value) override
    {
        enabled_ = value;
        wasInGame_ = false;
        featureMadeOverlayVisible_ = false;
    }

    void Update(FeatureContext& context) override
    {
        if (!enabled_) {
            wasInGame_ = context.isInGame;
            return;
        }

        if (context.isInGame && !wasInGame_) {
            featureMadeOverlayVisible_ = !context.overlayVisible;
            if (featureMadeOverlayVisible_) {
                context.requestOverlayVisible = true;
                context.hasOverlayVisibilityRequest = true;
            }
        } else if (!context.isInGame && wasInGame_) {
            if (featureMadeOverlayVisible_ && context.overlayVisible) {
                context.requestOverlayVisible = false;
                context.hasOverlayVisibilityRequest = true;
            }
            featureMadeOverlayVisible_ = false;
        }
        wasInGame_ = context.isInGame;
    }

    bool DrawSettings(FeatureContext& context) override
    {
        bool changed = false;
        bool en = enabled_;
        if (SettingsUi::CheckboxRow("检测到游戏时自动显示覆盖层", &en)) {
            setEnabled(en);
            changed = true;
        }
        ImGui::TextColored(ImVec4(.55f, .55f, .60f, 1.0f), "当前状态：%s / %s",
                           context.isInGame ? "游戏中" : "未识别到游戏",
                           context.overlayVisible ? "覆盖层显示" : "覆盖层隐藏");
        return changed;
    }

private:
    bool enabled_ = false;
    bool wasInGame_ = false;
    bool featureMadeOverlayVisible_ = false;
};

TemperatureAlertFeature* AsTemperature(Feature* feature)
{
    return dynamic_cast<TemperatureAlertFeature*>(feature);
}

LowFpsAlertFeature* AsLowFps(Feature* feature)
{
    return dynamic_cast<LowFpsAlertFeature*>(feature);
}

LaptopPowerFeature* AsLaptopPower(Feature* feature)
{
    return dynamic_cast<LaptopPowerFeature*>(feature);
}

GameSessionReportFeature* AsGameSessionReport(Feature* feature)
{
    return dynamic_cast<GameSessionReportFeature*>(feature);
}

ResolutionScalingFeature* AsResolutionScaling(Feature* feature)
{
    return dynamic_cast<ResolutionScalingFeature*>(feature);
}

} // namespace

FeatureRegistry::FeatureRegistry()
{
    features_.push_back(std::make_unique<TemperatureAlertFeature>());
    features_.push_back(std::make_unique<LowFpsAlertFeature>());
    features_.push_back(std::make_unique<GameAutoOverlayFeature>());
    features_.push_back(std::make_unique<LaptopPowerFeature>());
    features_.push_back(std::make_unique<GameSessionReportFeature>());
    features_.push_back(std::make_unique<ResolutionScalingFeature>());
}

FeatureRegistry::~FeatureRegistry() = default;

void FeatureRegistry::LoadSettings(const FeatureSettings& settings)
{
    for (auto& feature : features_) {
        if (std::strcmp(feature->configKey(), "feature.temperature_alert") == 0) {
            feature->setEnabled(settings.temperatureAlertEnabled);
            if (auto* f = AsTemperature(feature.get()))
                f->SetThreshold(settings.temperatureThresholdC);
        } else if (std::strcmp(feature->configKey(), "feature.low_fps_alert") == 0) {
            feature->setEnabled(settings.lowFpsAlertEnabled);
            if (auto* f = AsLowFps(feature.get())) {
                f->SetThreshold(settings.lowFpsThreshold);
                f->SetSeconds(settings.lowFpsSeconds);
            }
        } else if (std::strcmp(feature->configKey(), "feature.game_auto_overlay") == 0) {
            feature->setEnabled(settings.gameAutoOverlayEnabled);
        } else if (std::strcmp(feature->configKey(), "feature.game_session_report") == 0) {
            feature->setEnabled(settings.gameSessionReportEnabled);
            if (auto* f = AsGameSessionReport(feature.get())) {
                f->SetAutoOpen(settings.gameSessionReportAutoOpen);
                f->SetSaveCsv(settings.gameSessionReportSaveCsv);
            }
        } else if (std::strcmp(feature->configKey(), "feature.resolution_scaling") == 0) {
            feature->setEnabled(settings.resolutionScalingEnabled);
            if (auto* f = AsResolutionScaling(feature.get())) {
                f->SetShowOverlay(settings.resolutionScalingShowOverlay);
                f->SetObsCaptureFallback(settings.resolutionScalingObsCaptureFallback);
            }
        } else if (std::strcmp(feature->configKey(), "feature.laptop_power") == 0) {
            feature->setEnabled(settings.laptopPowerEnabled);
            if (auto* f = AsLaptopPower(feature.get()))
                f->LoadSettings(settings);
        }
    }
}

FeatureSettings FeatureRegistry::GetSettings() const
{
    FeatureSettings settings;
    for (const auto& feature : features_) {
        if (std::strcmp(feature->configKey(), "feature.temperature_alert") == 0) {
            settings.temperatureAlertEnabled = feature->enabled();
            if (auto* f = AsTemperature(feature.get()))
                settings.temperatureThresholdC = f->Threshold();
        } else if (std::strcmp(feature->configKey(), "feature.low_fps_alert") == 0) {
            settings.lowFpsAlertEnabled = feature->enabled();
            if (auto* f = AsLowFps(feature.get())) {
                settings.lowFpsThreshold = f->Threshold();
                settings.lowFpsSeconds = f->Seconds();
            }
        } else if (std::strcmp(feature->configKey(), "feature.game_auto_overlay") == 0) {
            settings.gameAutoOverlayEnabled = feature->enabled();
        } else if (std::strcmp(feature->configKey(), "feature.game_session_report") == 0) {
            settings.gameSessionReportEnabled = feature->enabled();
            if (auto* f = AsGameSessionReport(feature.get())) {
                settings.gameSessionReportAutoOpen = f->AutoOpen();
                settings.gameSessionReportSaveCsv = f->SaveCsv();
            }
        } else if (std::strcmp(feature->configKey(), "feature.resolution_scaling") == 0) {
            settings.resolutionScalingEnabled = feature->enabled();
            if (auto* f = AsResolutionScaling(feature.get())) {
                settings.resolutionScalingShowOverlay = f->ShowOverlay();
                settings.resolutionScalingObsCaptureFallback = f->ObsCaptureFallback();
            }
        } else if (std::strcmp(feature->configKey(), "feature.laptop_power") == 0) {
            settings.laptopPowerEnabled = feature->enabled();
            if (auto* f = AsLaptopPower(feature.get()))
                f->SaveSettings(settings);
        }
    }
    return settings;
}

void FeatureRegistry::Init()
{
    for (auto& feature : features_)
        feature->Init();
}

void FeatureRegistry::Update(FeatureContext& context)
{
    for (auto& feature : features_)
        feature->Update(context);
}

void FeatureRegistry::DrawOverlay(const FeatureContext& context)
{
    for (auto& feature : features_)
        feature->DrawOverlay(context);
}

size_t FeatureRegistry::GetInlineOverlayMetrics(const FeatureContext& context,
                                                InlineOverlayMetric* output,
                                                size_t capacity) const
{
    if (!output || capacity == 0)
        return 0;

    size_t count = 0;
    for (const auto& feature : features_) {
        if (count >= capacity)
            break;
        count += feature->GetInlineOverlayMetrics(context, output + count, capacity - count);
    }
    return count;
}

bool FeatureRegistry::DrawSettings(FeatureContext& context, SettingsPageId page, int section)
{
    bool changed = false;
    for (auto& feature : features_) {
        const char* title = feature->name();
        switch (page) {
        case SETTINGS_DESKTOP:
            if (!dynamic_cast<GameAutoOverlayFeature*>(feature.get())) continue;
            title = "进入游戏";
            break;
        case SETTINGS_GAME:
            if (!AsResolutionScaling(feature.get())) continue;
            break;
        case SETTINGS_ALERTS:
            if (!AsTemperature(feature.get()) && !AsLowFps(feature.get())) continue;
            break;
        case SETTINGS_POWER:
            if (!AsLaptopPower(feature.get())) continue;
            title = section == 2 ? "实测对比记录" : section == 1 ? "供电与功耗读数" : "功耗设置";
            break;
        default:
            continue;
        }
        ImGui::PushID(feature->configKey());
        if (SettingsUi::BeginCard(feature->configKey(), title)) {
            if (page == SETTINGS_POWER && section == 1)
                AsLaptopPower(feature.get())->DrawLiveReadings(context);
            else if (page == SETTINGS_POWER && section == 2)
                AsLaptopPower(feature.get())->DrawComparison(context);
            else
                changed |= feature->DrawSettings(context);
        }
        SettingsUi::EndCard();
        ImGui::PopID();
    }
    return changed;
}

bool FeatureRegistry::DrawGameSessionReportPage(FeatureContext& context)
{
    for (auto& feature : features_) {
        if (auto* report = AsGameSessionReport(feature.get()))
            return report->DrawReportPage(context);
    }
    return false;
}

#if defined(FPSOVERLAY_UI_QA)
void FeatureRegistry::PrepareUiPreview()
{
    for (auto& feature : features_) {
        if (auto* report = AsGameSessionReport(feature.get()))
            report->PrepareUiPreview();
    }
}
#endif

bool FeatureRegistry::ConsumeGameSessionReportOpenRequest()
{
    for (auto& feature : features_) {
        if (auto* report = AsGameSessionReport(feature.get()))
            return report->ConsumeOpenRequest();
    }
    return false;
}

bool FeatureRegistry::HasCompletedGameSession() const
{
    for (const auto& feature : features_) {
        if (auto* report = AsGameSessionReport(feature.get()))
            return report->HasCompletedSession();
    }
    return false;
}

bool FeatureRegistry::GameSessionReportNeedsSensorPolling() const
{
    for (const auto& feature : features_) {
        if (auto* report = AsGameSessionReport(feature.get()))
            return report->NeedsSensorPolling();
    }
    return false;
}

bool FeatureRegistry::ToggleLaptopPowerQuickOption(LaptopPowerQuickOption option)
{
    for (auto& feature : features_) {
        if (std::strcmp(feature->configKey(), "feature.laptop_power") == 0) {
            if (auto* laptopPower = AsLaptopPower(feature.get()))
                return laptopPower->ToggleQuickOption(option);
        }
    }
    return false;
}

bool FeatureRegistry::IsPowerComparisonRecording() const
{
    for (const auto& feature : features_) {
        if (std::strcmp(feature->configKey(), "feature.laptop_power") == 0) {
            if (auto* laptopPower = AsLaptopPower(feature.get()))
                return laptopPower->IsComparisonRecording();
        }
    }
    return false;
}

void FeatureRegistry::Shutdown()
{
    for (auto& feature : features_)
        feature->Shutdown();
}
