#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "FrameProvider.h"

namespace fpsoverlay::telemetry {

inline constexpr char kPresentMonVersion[] = "2.4.1";
inline constexpr char kPresentMonCommit[] =
    "43bd033364154bd5eade7c11f6b0364a12380deb";
inline constexpr char kPresentMonExecutableSha256[] =
    "D74183E7AE630F72CD3690BE0373ECBFDC6CBB86578148AAB8FA2A7166068F34";

class PresentMonFrameProvider final : public IFrameProvider {
public:
    PresentMonFrameProvider();
    ~PresentMonFrameProvider() override;

    PresentMonFrameProvider(const PresentMonFrameProvider&) = delete;
    PresentMonFrameProvider& operator=(const PresentMonFrameProvider&) = delete;

    void ConfigureExecutable(const std::filesystem::path& executablePath);

    bool Start(const FrameTarget& target) override;
    void SetTarget(const FrameTarget& target) override;
    void Stop() noexcept override;
    void SetDiagnosticCaptureEnabled(bool enabled) noexcept override;
    [[nodiscard]] std::shared_ptr<const FrameProviderSnapshot>
        ReadSnapshot() const noexcept override;
    [[nodiscard]] FrameProviderStatus ReadStatus() const override;
    [[nodiscard]] std::vector<FrameSample>
        DrainSamples(std::size_t maximumSamples) override;

private:
    friend bool RunPresentMonProviderSelfTests();
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// Pure parser entry point used by replay QA. It does not start PresentMon or
// touch ETW, services, drivers, the registry, or product configuration.
[[nodiscard]] bool ParsePresentMonCsvReplay(
    const std::vector<std::string>& lines, std::vector<FrameSample>& samples,
    std::string& error);
[[nodiscard]] bool RunPresentMonProviderSelfTests();

}  // namespace fpsoverlay::telemetry
