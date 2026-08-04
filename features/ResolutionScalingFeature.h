#pragma once

#include <cstddef>
#include <memory>

#include "Feature.h"

class ResolutionScalingFeature final : public Feature {
public:
    ResolutionScalingFeature();
    ~ResolutionScalingFeature() override;

    const char* name() const override { return "超分分辨率检测"; }
    const char* configKey() const override { return "feature.resolution_scaling"; }

    bool enabled() const override { return enabled_; }
    void setEnabled(bool value) override;

    void SetShowOverlay(bool value) { showOverlay_ = value; }
    bool ShowOverlay() const { return showOverlay_; }
    void SetObsCaptureFallback(bool value);
    bool ObsCaptureFallback() const { return obsCaptureFallback_; }

    void Init() override;
    void Update(FeatureContext& context) override;
    void DrawOverlay(const FeatureContext& context) override;
    size_t GetInlineOverlayMetrics(const FeatureContext& context,
                                   InlineOverlayMetric* output,
                                   size_t capacity) const override;
    bool DrawSettings(FeatureContext& context) override;
    void Shutdown() override;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
    bool enabled_ = true;
    bool showOverlay_ = true;
    bool obsCaptureFallback_ = true;
};
