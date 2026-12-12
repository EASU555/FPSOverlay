#include "HeadlessQa.h"

#include "MonotonicClock.h"
#include "Win32Support.h"
#include "../features/SettingsUi.h"
#include "../features/MonitoringAlertState.h"

#include <wbemidl.h>
#include <limits>

static bool RunMonitoringAlertSelfTests()
{
    using namespace MonitoringAlerts;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    if (!ValidTemperature(true, false, 101.0f) ||
        !ValidTemperature(true, false, 150.0f) ||
        ValidTemperature(false, false, 90.0f) ||
        ValidTemperature(true, true, 90.0f) ||
        ValidTemperature(true, false, 0.0f) ||
        ValidTemperature(true, false, 151.0f) ||
        ValidTemperature(true, false, nan) ||
        ValidTemperature(true, false, infinity) ||
        NormalizeLowFpsSeconds(nan) != 3.0f ||
        NormalizeLowFpsSeconds(infinity) != 3.0f ||
        NormalizeLowFpsSeconds(0.0f) != 1.0f ||
        NormalizeLowFpsSeconds(99.0f) != 15.0f)
        return false;

    LowFpsState state;
    const auto update = [&](DWORD pid, bool gaming, float fps, ULONGLONG now) {
        state.Update(pid, gaming, fps, 45, 3.0f, now);
    };
    update(101, true, 30.0f, 1000);
    update(101, true, 30.0f, 2000);
    update(101, true, 30.0f, 3000);
    if (state.Active() || state.DurationSeconds() != 2.0f)
        return false;
    update(101, true, 30.0f, 4000);
    if (!state.Active() || state.DurationSeconds() != 3.0f)
        return false;
    update(202, true, 30.0f, 4500);
    if (state.Active() || state.DurationSeconds() != 0.0f || state.ProcessId() != 202)
        return false;
    update(202, true, 30.0f, 5500);
    update(202, false, 30.0f, 6000);
    if (state.Active() || state.ProcessId() != 0 || state.DurationSeconds() != 0.0f)
        return false;
    for (float invalid : {nan, infinity, -1.0f, 0.0f}) {
        update(202, true, 30.0f, 7000);
        update(202, true, invalid, 7500);
        if (state.Active() || state.ProcessId() != 0 || state.DurationSeconds() != 0.0f)
            return false;
    }
    update(0, true, 30.0f, 8000);
    if (state.ProcessId() != 0)
        return false;
    update(202, true, 30.0f, 8000);
    update(202, true, 30.0f, 9000);
    update(202, true, 30.0f, 10000);
    update(202, true, 30.0f, 11001);
    if (state.Active() || state.DurationSeconds() != 0.0f)
        return false;
    update(202, true, 30.0f, 12001);
    update(202, true, 30.0f, 100);
    if (state.Active() || state.DurationSeconds() != 0.0f)
        return false;
    state.Reset();
    update(202, true, 60.0f, 0);
    update(202, true, 30.0f, 1000);
    if (state.DurationSeconds() != 0.0f)
        return false;
    update(202, true, 30.0f, 2000);
    update(202, true, 45.0f, 3000);
    if (state.Active() || state.DurationSeconds() != 0.0f)
        return false;
    state.Update(202, true, 30.0f, 45, nan, 3500);
    if (state.ProcessId() != 0)
        return false;
    state.Reset();
    const ULONGLONG longUptime = (1ULL << 32) + 100;
    for (ULONGLONG elapsed = 0; elapsed <= 3000; elapsed += 1000)
        update(202, true, 30.0f, longUptime + elapsed);
    return state.Active() && state.DurationSeconds() == 3.0f;
}

bool RunSettingsExperienceSelfTests()
{
    using namespace SettingsExperience;
    if (Pages.size() != 10 ||
        !PageMatches(SETTINGS_OVERLAY, "透明度") || !PageMatches(SETTINGS_OVERLAY, "gamepp 颜色") ||
        !PageMatches(SETTINGS_GAME, "排除") || PageMatches(SETTINGS_OVERLAY, "排除") ||
        !PageMatches(SETTINGS_DESKTOP, "游戏 自动显示") || !PageMatches(SETTINGS_ALERTS, "温度 FPS") ||
        !PageMatches(SETTINGS_CONTROL, "windows 自启") || !PageMatches(SETTINGS_HARDWARE, "presentmon") ||
        !PageMatches(SETTINGS_GAME_REPORT, "历史 CSV") || PageMatches(SETTINGS_GAME_REPORT, "不存在的选项") ||
        !PageMatches(SETTINGS_POWER, "功耗 CSV") || SearchSection(SETTINGS_POWER, "功耗 CSV") != 2 ||
        SearchSection(SETTINGS_GAME, "obs") != 1 || SearchSection(SETTINGS_POWER, "实时读数") != 1 ||
        SearchSection(SETTINGS_HARDWARE, "硬件 PresentMon") != 1 ||
        SearchSection(SETTINGS_HARDWARE, "PawnIO") != 2 ||
        PageMatches(Pages.size(), "") ||
        !MatchesSearch("  FPS\tGPU\r\n", {"CPU / GPU", "Average Fps"}) ||
        !MatchesSearch("三角洲 delta 2026-10", {"三角洲行动", "DeltaForce.exe", "2026-10-06"}) ||
        MatchesSearch("三角洲 2026-11", {"三角洲行动", "2026-10-06"}) ||
        !MatchesSearch(" \t\r\n", {}) || !MatchesSearch("", {"中文名称"}) ||
        Contains("cpu", "longer query") || !Contains("中文游戏名", "游戏") ||
        !Contains("HELldivers2.exe", "helLDIVERS") || Contains("CPU", "GPU"))
        return false;
    for (size_t page = 0; page < Pages.size(); ++page) {
        for (size_t i = 0; i < Pages[page].sections.size(); ++i) {
            auto title = Pages[page].sections[i].title;
            if (!title.empty() && (!PageMatches(page, title) ||
                SearchSection(page, title) != static_cast<int>(i)))
                return false;
        }
        if (!PageMatches(page, "") || !PageMatches(page, Pages[page].title))
            return false;
    }
    if (ConfigSaveState(false, false) != SaveState::Saved ||
        ConfigSaveState(true, false) != SaveState::Pending ||
        ConfigSaveState(true, true) != SaveState::Failed ||
        ConfigSaveState(false, true) != SaveState::Failed)
        return false;
    for (const float scale : {0.75f, 1.0f, 1.25f, 1.75f, 2.0f, 4.0f}) {
        for (const float fontHeight : {13.0f, 18.0f, 24.0f}) {
            const float frameHeight = (fontHeight + 10.0f) * scale;
            const float height = StatusBarHeight(frameHeight, scale);
            if (height < frameHeight + 10.0f * scale || height < 32.0f * scale)
                return false;
        }
    }
    return true;
}

bool RunHeadlessQaCoreSelfTests()
{
    if (!RunMonitoringAlertSelfTests())
        return false;
    ImGuiStyle theme;
    const auto sameColor = [](ImVec4 a, ImVec4 b) {
        return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
    };
    if (SettingsUi::NormalizeOverlayScheme(-1) != SettingsUi::DefaultOverlayScheme ||
        SettingsUi::NormalizeOverlayScheme(SettingsUi::OverlaySchemeCount) != SettingsUi::DefaultOverlayScheme ||
        SettingsUi::NormalizeOverlayScheme(999) != 2 ||
        sameColor(SettingsUi::OverlayColors(0).normal, SettingsUi::OverlayColors(1).normal) ||
        sameColor(SettingsUi::OverlayColors(1).normal, SettingsUi::OverlayColors(2).normal))
        return false;
    const unsigned int classicColors[][5] = {
        {0x4DDDF2, 0xFFB703, 0xEF476F, 0xFFCC70, 0x6CCBFF},
        {0xE8EBEF, 0xEBCB80, 0xF27878, 0xD8DDE5, 0xA1CCEA},
        {0x77D9AE, 0xF4C66C, 0xF18B77, 0xE7C589, 0x85C9DD},
        {0x00F5D4, 0xFEE440, 0xFF3D71, 0xFFB000, 0x00D9FF},
        {0x7DD3FC, 0xFDBA74, 0xFB7185, 0xFACC75, 0xA5B4FC},
        {0xA7E06D, 0xFFBC42, 0xFF5A5F, 0xFFD166, 0x5BC0EB},
        {0x22D3EE, 0xC084FC, 0xFF4D8D, 0xF0ABFC, 0x60A5FA},
        {0x56B4E9, 0xE69F00, 0xCC79A7, 0xF0E442, 0x0072B2},
        {0x55E879, 0xFFD43B, 0xFF334F, 0xFFB000, 0x00BFFF}
    };
    static_assert(IM_ARRAYSIZE(classicColors) == SettingsUi::FirstSignatureOverlayScheme);
    const auto luminance = [](ImVec4 color) {
        const auto linear = [](double channel) {
            return channel <= 0.04045 ? channel / 12.92 :
                   std::pow((channel + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(color.x) + 0.7152 * linear(color.y) +
               0.0722 * linear(color.z);
    };
    for (int scheme = 0; scheme < SettingsUi::OverlaySchemeCount; ++scheme) {
        if (SettingsUi::NormalizeOverlayScheme(scheme) != scheme)
            return false;
        const auto colors = SettingsUi::OverlayColors(scheme);
        if (sameColor(colors.normal, colors.warning) ||
            sameColor(colors.warning, colors.critical) ||
            sameColor(colors.normal, colors.critical) ||
            SettingsUi::OverlaySchemeDescription(scheme)[0] == '\0' ||
            SettingsUi::OverlaySchemeName(scheme)[0] == '\0')
            return false;
        const ImVec4 roles[] = {
            colors.normal, colors.warning, colors.critical, colors.power, colors.network
        };
        for (int role = 0; role < IM_ARRAYSIZE(roles); ++role) {
            if (roles[role].w != 1.0f)
                return false;
            if (scheme < SettingsUi::FirstSignatureOverlayScheme &&
                !sameColor(roles[role], SettingsUi::Rgb(classicColors[scheme][role])))
                return false;
            if (scheme >= SettingsUi::FirstSignatureOverlayScheme) {
                if ((luminance(roles[role]) + 0.05) /
                    (luminance(SettingsUi::Rgb(0x222228)) + 0.05) < 4.5)
                    return false;
                for (int other = role + 1; other < IM_ARRAYSIZE(roles); ++other) {
                    if (sameColor(roles[role], roles[other]))
                        return false;
                    if (role < 3 && other < 3) {
                        const double r = roles[role].x - roles[other].x;
                        const double g = roles[role].y - roles[other].y;
                        const double b = roles[role].z - roles[other].z;
                        if (std::sqrt(r * r + g * g + b * b) < 0.25)
                            return false;
                    }
                }
            }
        }
        for (int other = scheme + 1; other < SettingsUi::OverlaySchemeCount; ++other) {
            if (std::strcmp(SettingsUi::OverlaySchemeName(scheme),
                            SettingsUi::OverlaySchemeName(other)) == 0 ||
                sameColor(colors.normal, SettingsUi::OverlayColors(other).normal))
                return false;
        }
        for (const float warning : {65.0f, 70.0f}) {
            const float critical = warning + 20.0f;
            if (!sameColor(SettingsUi::LoadTone(0, warning, critical, scheme), colors.normal) ||
                !sameColor(SettingsUi::LoadTone(warning - 0.01f, warning, critical, scheme), colors.normal) ||
                !sameColor(SettingsUi::LoadTone(warning, warning, critical, scheme), colors.warning) ||
                !sameColor(SettingsUi::LoadTone(critical - 0.01f, warning, critical, scheme), colors.warning) ||
                !sameColor(SettingsUi::LoadTone(critical, warning, critical, scheme), colors.critical) ||
                !sameColor(SettingsUi::LoadTone(100, warning, critical, scheme), colors.critical))
                return false;
        }
        for (const float invalid : {-1.0f, 101.0f, std::numeric_limits<float>::infinity(),
                                    std::numeric_limits<float>::quiet_NaN()}) {
            if (!sameColor(SettingsUi::LoadTone(invalid, 70, 90, scheme), SettingsUi::MutedColor()))
                return false;
        }
        for (const float warning : {60.0f, 65.0f, 70.0f, 75.0f, 80.0f}) {
            const float critical = warning + 15.0f;
            if (!sameColor(SettingsUi::TemperatureTone(warning - 0.01f, warning, critical, scheme), colors.normal) ||
                !sameColor(SettingsUi::TemperatureTone(warning, warning, critical, scheme), colors.warning) ||
                !sameColor(SettingsUi::TemperatureTone(critical - 0.01f, warning, critical, scheme), colors.warning) ||
                !sameColor(SettingsUi::TemperatureTone(critical, warning, critical, scheme), colors.critical))
                return false;
        }
        for (const float invalid : {-1.0f, 0.0f, 151.0f, std::numeric_limits<float>::infinity(),
                                    std::numeric_limits<float>::quiet_NaN()}) {
            if (!sameColor(SettingsUi::TemperatureTone(invalid, 75, 90, scheme), SettingsUi::MutedColor()))
                return false;
        }
    }
    SettingsUi::ApplyModernTheme(theme);
    if (theme.WindowRounding != 0.0f || theme.ChildRounding != 12.0f ||
        theme.FrameRounding != 8.0f || theme.PopupRounding != 12.0f || theme.GrabRounding != 8.0f ||
        theme.FramePadding.x != 10.0f || theme.FramePadding.y != 6.0f ||
        theme.ItemSpacing.x != 8.0f || theme.ItemSpacing.y != 8.0f ||
        !sameColor(theme.Colors[ImGuiCol_WindowBg], SettingsUi::Rgb(0x19191B)) ||
        !sameColor(theme.Colors[ImGuiCol_ChildBg], SettingsUi::Rgb(0x19191B)) ||
        !sameColor(theme.Colors[ImGuiCol_Border], SettingsUi::Rgb(0x3A3A3F)) ||
        (luminance(SettingsUi::MutedColor()) + 0.05) / (luminance(SettingsUi::Surface1()) + 0.05) < 4.5 ||
        1.05 / (luminance(SettingsUi::Action()) + 0.05) < 4.5 ||
        !theme.AntiAliasedLines || !theme.AntiAliasedFill) {
        return false;
    }
    SettingsUi::ApplyModernTheme(theme, 2.0f);
    SettingsUi::ApplyModernTheme(theme, 2.0f);
    if (theme.WindowRounding != 0.0f || theme.FramePadding.x != 20.0f ||
        theme.FrameRounding != 16.0f || theme.ChildRounding != 24.0f ||
        theme.ItemSpacing.y != 16.0f ||
        SettingsUi::FrameTone(60).x != SettingsUi::Success().x ||
        SettingsUi::FrameTone(30).x != SettingsUi::Warning().x ||
        SettingsUi::FrameTone(20).x != SettingsUi::Danger().x ||
        SettingsUi::FrameTone(0).x != SettingsUi::MutedColor().x) {
        return false;
    }
    using fpsoverlay::win32::ClassifyWmiObjectResult;
    using fpsoverlay::win32::IsAcceptedComSecurityResult;
    using fpsoverlay::win32::ValidateRegistryStringA;
    using fpsoverlay::win32::WmiObjectResult;

    const char validString[] = "CPU";
    const char unterminated[] = {'C', 'P', 'U'};
    if (!ValidateRegistryStringA(
            REG_SZ, validString, sizeof(validString), sizeof(validString)) ||
        !ValidateRegistryStringA(
            REG_EXPAND_SZ, validString, sizeof(validString), sizeof(validString)) ||
        ValidateRegistryStringA(
            REG_BINARY, validString, sizeof(validString), sizeof(validString)) ||
        ValidateRegistryStringA(
            REG_SZ, nullptr, sizeof(validString), sizeof(validString)) ||
        ValidateRegistryStringA(REG_SZ, validString, 0, sizeof(validString)) ||
        ValidateRegistryStringA(
            REG_SZ, validString, sizeof(validString) + 1, sizeof(validString)) ||
        ValidateRegistryStringA(
            REG_SZ, unterminated, sizeof(unterminated), sizeof(unterminated))) {
        return false;
    }

    if (ClassifyWmiObjectResult(S_OK, true) != WmiObjectResult::Ready ||
        ClassifyWmiObjectResult(S_OK, false) != WmiObjectResult::Failed ||
        ClassifyWmiObjectResult(E_FAIL, true) != WmiObjectResult::Failed ||
        ClassifyWmiObjectResult(
            static_cast<HRESULT>(WBEM_S_TIMEDOUT), false) !=
                WmiObjectResult::TimedOut ||
        !IsAcceptedComSecurityResult(S_OK) ||
        !IsAcceptedComSecurityResult(RPC_E_TOO_LATE) ||
        IsAcceptedComSecurityResult(E_ACCESSDENIED)) {
        return false;
    }

    constexpr ULONGLONG currentAfterWrap = 0x100000010ULL;
    constexpr LONG postedBeforeWrap = static_cast<LONG>(0xfffffff0UL);
    if (fpsoverlay::time::MessageQueueDelayMs(
            currentAfterWrap, postedBeforeWrap) != 32 ||
        fpsoverlay::time::ElapsedMs(200, 125) != 75 ||
        fpsoverlay::time::ElapsedMs(125, 200) != 0) {
        return false;
    }

    return true;
}
