#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include "imgui.h"

// DWM supplies the backdrop. No desktop capture or per-frame texture copies.
// Only the UI thread touches these windows and the cached composition policy.
namespace GlassBackdrop {

inline bool dirty = true;
inline bool allowed = false;
inline bool settingsActive = false;
inline HWND settingsWindow = nullptr;
inline HWND panel = nullptr;
inline bool panelFailed = false;
inline int appliedBlur = -1;
inline RECT lastRect{};
constexpr int cornerRadius = 8;

inline bool SystemAllowsBlur()
{
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    BOOL composition = FALSE;
    DWORD transparency = 1;
    DWORD bytes = sizeof(transparency);
    RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &transparency, &bytes);
    return transparency && !GetSystemMetrics(SM_REMOTESESSION) &&
           SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) &&
           !(hc.dwFlags & HCF_HIGHCONTRASTON) &&
           SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition;
}

inline bool ApplyBlur(HWND window, bool enable)
{
    // Optional Win32 accent policy. Keep the private ABI local and fall back
    // to opaque settings / the configured overlay if it is unavailable.
    struct Accent { int state; int flags; DWORD color; int animation; };
    struct Attribute { int id; void* data; SIZE_T size; };
    using SetAttribute = BOOL (WINAPI*)(HWND, Attribute*);
    static const auto user = GetModuleHandleW(L"user32.dll");
    static const auto set = user ? reinterpret_cast<SetAttribute>(
        GetProcAddress(user, "SetWindowCompositionAttribute")) : nullptr;
    if (!set || !window)
        return false;
    constexpr int blurBehind = 3, accentPolicy = 19;
    Accent accent{enable ? blurBehind : 0, 0, 0, 0};
    Attribute attribute{accentPolicy, &accent, sizeof(accent)};
    return set(window, &attribute) != FALSE;
}

inline void HidePanel()
{
    if (panel && IsWindowVisible(panel))
        ShowWindow(panel, SW_HIDE);
}

inline void DestroyPanel()
{
    if (panel)
        DestroyWindow(panel);
    panel = nullptr;
    lastRect = {};
    panelFailed = false;
    appliedBlur = -1;
}

inline void Refresh()
{
    if (!dirty)
        return;
    dirty = false;
    allowed = SystemAllowsBlur();
    DestroyPanel();
    if (settingsActive && IsWindow(settingsWindow))
        ApplyBlur(settingsWindow, false);
    settingsWindow = nullptr;
    settingsActive = false;
}

inline bool Settings(HWND window, bool requested)
{
    Refresh();
    const bool want = requested && allowed;
    if (settingsWindow != window || settingsActive != want) {
        settingsWindow = window;
        settingsActive = want && ApplyBlur(window, true);
        if (!want)
            ApplyBlur(window, false);
        else if (!settingsActive)
            allowed = false;
    }
    return settingsActive;
}

inline LRESULT CALLBACK PanelProc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: return 0;
    default: return DefWindowProcW(window, message, wp, lp);
    }
}

// Blend the separate DWM blur surface with the unfiltered scene. This is
// independent of the ImGui tint and never changes the alpha of the glyphs.
constexpr BYTE BlurWeight(int strength)
{
    return static_cast<BYTE>((std::clamp(strength, 0, 100) * 255 + 50) / 100);
}

inline bool PreparePanel(bool requested, int strength)
{
    Refresh();
    const BYTE weight = BlurWeight(strength);
    if (!requested || !allowed || panelFailed || !weight) {
        HidePanel();
        return false;
    }
    if (panel) {
        if (appliedBlur == weight)
            return true;
        if (!SetLayeredWindowAttributes(panel, 0, weight, LWA_ALPHA)) {
            DestroyPanel();
            panelFailed = true;
            return false;
        }
        appliedBlur = weight;
        return true;
    }

    // The rendering host covers an entire monitor. Never enable blur on it.
    // An independent click-through surface is clipped to the metrics alone.
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = PanelProc;
    wc.lpszClassName = L"FPSOverlay.GlassPanel";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        panelFailed = true;
        return false;
    }
    panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                                WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                            wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                            nullptr, nullptr, instance, nullptr);
    if (!panel || !SetLayeredWindowAttributes(panel, 0, weight, LWA_ALPHA) ||
        !ApplyBlur(panel, true)) {
        DestroyPanel();
        panelFailed = true;
        return false;
    }
    appliedBlur = weight;
    return true;
}

inline void PlacePanel(HWND host, const RECT& bounds)
{
    RECT client{}, rect{};
    POINT origin{};
    if (!panel || !IsWindowVisible(host) || IsIconic(host) ||
        !GetClientRect(host, &client) || !IntersectRect(&rect, &bounds, &client) ||
        EqualRect(&rect, &client) || !ClientToScreen(host, &origin)) {
        HidePanel();
        return;
    }
    OffsetRect(&rect, origin.x, origin.y);
    if (IsWindowVisible(panel) && EqualRect(&rect, &lastRect) &&
        GetWindow(host, GW_HWNDNEXT) == panel)
        return;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width != lastRect.right - lastRect.left || height != lastRect.bottom - lastRect.top) {
        const int diameter = (std::min)(2 * cornerRadius, height);
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, diameter, diameter);
        if (region && !SetWindowRgn(panel, region, FALSE))
            DeleteObject(region);
    }
    if (SetWindowPos(panel, host, rect.left, rect.top, width, height,
                     SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOOWNERZORDER))
        lastRect = rect;
    else
        HidePanel();
}

// v1.10.90 stored a depth slider, not the resulting translucency.
// Convert once on load when the independent transparency key is absent.
constexpr int LegacyTransparency(int opacity)
{
    const float t = (std::clamp(opacity, 30, 100) - 30) / 70.f;
    const float alpha = 0.62f + 0.38f * t * (0.25f + 0.75f * t);
    return static_cast<int>((1.f - alpha) * 100.f + .5f);
}

constexpr float TintAlpha(int transparency)
{
    return (100 - std::clamp(transparency, 0, 100)) / 100.f;
}

inline float Luminance(ImU32 rgb)
{
    static const auto linear = [] {
        std::array<float, 256> values{};
        for (size_t i = 0; i < values.size(); ++i) {
            const float s = static_cast<float>(i) / 255.f;
            values[i] = s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return .2126f * linear[(rgb >> IM_COL32_R_SHIFT) & 255] +
           .7152f * linear[(rgb >> IM_COL32_G_SHIFT) & 255] +
           .0722f * linear[(rgb >> IM_COL32_B_SHIFT) & 255];
}

inline ImVec4 Tint() { return ImVec4(.025f, .034f, .055f, 1.f); }

inline void DrawRim(ImDrawList& list, ImVec2 pos, ImVec2 size)
{
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    list.AddRect(pos, end, IM_COL32(218, 233, 255, 52), float(cornerRadius));
    if (size.x <= 2 * cornerRadius || size.y < 12.f)
        return;
    // The highlight and shadow stay on the outer edge, clear of the numbers.
    const float left = pos.x + cornerRadius, right = end.x - cornerRadius;
    const ImU32 gleam = IM_COL32(235, 248, 255, 66);
    list.AddLine({left, pos.y}, {right, pos.y}, gleam);
    list.AddLine({left, end.y - 1.f}, {right, end.y - 1.f}, IM_COL32(5, 10, 22, 88));
}

inline float MinimumTextLuminance(float alpha)
{
    // Evaluate against white behind the glass, without sampling the screen.
    const ImVec4 tint = Tint();
    // Round down to the 8-bit opacity that may actually reach the compositor.
    alpha = std::floor(alpha * 255.f) / 255.f;
    const auto channel = [alpha](float value) {
        return static_cast<int>(std::ceil(255.f * (1.f - alpha + value * alpha)));
    };
    const auto background = IM_COL32(channel(tint.x), channel(tint.y), channel(tint.z), 255);
    return 4.5f * (Luminance(background) + 0.05f) - 0.05f;
}

inline ImU32 ReadableColor(ImU32 color, float minimum)
{
    if (Luminance(color) >= minimum)
        return color;
    // Mix just enough white into dim labels / warning colors, keeping their hue.
    for (int step = 1; step < 16; ++step) {
        const auto lift = [color, step](int shift) {
            const int c = (color >> shift) & 255;
            return c + (255 - c) * step / 16;
        };
        const ImU32 candidate = IM_COL32(lift(IM_COL32_R_SHIFT), lift(IM_COL32_G_SHIFT),
                                         lift(IM_COL32_B_SHIFT), 255);
        if (Luminance(candidate) >= minimum)
            return candidate;
    }
    return IM_COL32_WHITE;
}

// Above the old 38% limit a white scene can overwhelm even white text.
// Draw a thin dark keyline behind glyphs only, leaving the glass untouched.
inline void OutlineGlyphs(const ImDrawList& list, float alpha)
{
    const int opacity = static_cast<int>(220.f * (std::min)(1.f, (.62f - alpha) * 6.f));
    if (opacity <= 0)
        return;
    ImDrawList* underlay = ImGui::GetBackgroundDrawList();
    const ImU32 ink = IM_COL32(3, 6, 12, opacity);
    const auto& vertices = list.VtxBuffer;
    const ImVec2 offsets[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
    // ImFont emits an axis-aligned atlas quad per glyph. Skip solid shapes,
    // antialiased lines and other geometry in the same window draw list.
    for (int i = 0; i + 3 < vertices.Size; ++i) {
        const auto* v = &vertices[i];
        if (v[0].uv.x >= v[2].uv.x || v[0].uv.y >= v[2].uv.y ||
            v[0].uv.y != v[1].uv.y || v[1].uv.x != v[2].uv.x ||
            v[2].uv.y != v[3].uv.y || v[3].uv.x != v[0].uv.x ||
            v[0].pos.y != v[1].pos.y || v[1].pos.x != v[2].pos.x ||
            v[2].pos.y != v[3].pos.y || v[3].pos.x != v[0].pos.x ||
            (v[0].col & IM_COL32_A_MASK) != IM_COL32_A_MASK)
            continue;
        underlay->PrimReserve(24, 16);
        for (auto d : offsets) {
            underlay->PrimRectUV({v[0].pos.x + d.x, v[0].pos.y + d.y},
                                  {v[2].pos.x + d.x, v[2].pos.y + d.y},
                                  v[0].uv, v[2].uv, ink);
        }
        i += 3;
    }
}

inline void ProtectText(ImDrawList& list, float alpha)
{
    // Four layouts, including directly drawn GamePP labels, share this pass.
    // No glyph coordinates or texture samples are modified.
    if (alpha < .62f)
        OutlineGlyphs(list, alpha);
    const float minimum = MinimumTextLuminance((std::max)(.62f, alpha));
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    ImU32 previous = 0, adjusted = 0;
    for (auto& v : list.VtxBuffer) {
        if ((v.col & IM_COL32_A_MASK) != IM_COL32_A_MASK ||
            (v.uv.x == white.x && v.uv.y == white.y))
            continue;
        if (v.col != previous) {
            previous = v.col;
            adjusted = ReadableColor(previous, minimum);
        }
        v.col = adjusted;
    }
}

} // namespace GlassBackdrop
