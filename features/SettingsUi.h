#pragma once

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <string>

#include "imgui.h"
#include "SettingsExperience.h"

namespace SettingsUi {

inline ImVec4 Rgb(unsigned int hex, float alpha = 1.0f)
{
    return ImVec4(((hex >> 16) & 255) / 255.0f,
                  ((hex >> 8) & 255) / 255.0f, (hex & 255) / 255.0f, alpha);
}
inline ImVec4 Accent() { return Rgb(0x66B2FF); }
inline ImVec4 Action() { return Rgb(0x0066CC); }
inline ImVec4 Violet() { return Rgb(0xBF8CFF); }
inline ImVec4 Success() { return Rgb(0x55DA87); }
inline ImVec4 Warning() { return Rgb(0xFFCA58); }
inline ImVec4 Danger() { return Rgb(0xFF7069); }
inline ImVec4 TextColor() { return Rgb(0xF5F5F7); }
inline ImVec4 MutedColor() { return Rgb(0xB4B4BE); }
inline ImVec4 Surface0() { return Rgb(0x19191B); }
inline ImVec4 Surface1() { return Rgb(0x27272A); }
inline ImVec4 Surface2() { return Rgb(0x39393E); }
inline ImVec4 Hairline() { return Rgb(0x3A3A3F); }

inline ImVec4 FrameTone(double fps)
{
    return fps > 0.0 ? (fps >= 60.0 ? Success() :
        (fps >= 30.0 ? Warning() : Danger())) : MutedColor();
}

inline constexpr int DefaultOverlayScheme = 2;
inline constexpr int FirstSignatureOverlayScheme = 9;
inline constexpr int OverlaySchemeCount = 15;

inline int NormalizeOverlayScheme(int value)
{
    return value >= 0 && value < OverlaySchemeCount ? value : DefaultOverlayScheme;
}

inline const char* OverlaySchemeName(int scheme)
{
    switch (NormalizeOverlayScheme(scheme)) {
    case 0: return "清爽青蓝";
    case 1: return "低干扰白色";
    case 2: return "柔和分级";
    case 3: return "霓虹电竞";
    case 4: return "冰川极光";
    case 5: return "日落琥珀";
    case 6: return "赛博紫青";
    case 7: return "色弱友好";
    case 8: return "高对比竞赛";
    case 9: return "酸橙脉冲";
    case 10: return "樱桃汽水";
    case 11: return "电光钴蓝";
    case 12: return "复古终端";
    case 13: return "黑金仪表";
    default: return "紫晶薄荷";
    }
}

inline const char* OverlaySchemeDescription(int scheme)
{
    switch (NormalizeOverlayScheme(scheme)) {
    case 0: return "明亮青色为主，适合科技感桌面与浅色游戏画面。";
    case 1: return "以中性白为主，长时间使用干扰更低。";
    case 2: return "低饱和绿、黄、红分级，兼顾辨识与耐看。";
    case 3: return "高饱和霓虹色，暗色场景下醒目鲜明。";
    case 4: return "冰蓝与极光色调，清冷柔和但保留告警层级。";
    case 5: return "绿色到琥珀、红色的暖调过渡，观感自然。";
    case 6: return "青、紫、玫红的个性组合，层级依靠色相和亮度区分。";
    case 7: return "采用色弱友好色组，减少仅依赖红绿差异。";
    case 8: return "高亮绿、黄、红三级信号色，优先保证快速识读。";
    case 9: return "荧光酸橙 / 金黄预警 / 珊瑚红危险，功耗用紫、网络用冰青。";
    case 10: return "樱粉 / 奶油黄 / 朱红三级，搭配蓝色功耗与薄荷网络。";
    case 11: return "电光蓝 / 柠檬黄 / 珊瑚红三级，搭配青柠功耗与浅青网络。";
    case 12: return "磷光绿 / 琥珀 / 砖红三级，搭配鼠尾草功耗与灰蓝网络。";
    case 13: return "香槟金 / 铜橙 / 玫红三级，搭配冰蓝功耗与玉绿网络。";
    default: return "紫晶 / 明黄 / 绯红三级，搭配薄荷功耗与天蓝网络。";
    }
}

struct OverlayPalette {
    ImVec4 normal;
    ImVec4 warning;
    ImVec4 critical;
    ImVec4 power;
    ImVec4 network;
};

inline OverlayPalette OverlayColors(int scheme)
{
    switch (NormalizeOverlayScheme(scheme)) {
    case 0: // Cyan
        return {Rgb(0x4DDDF2), Rgb(0xFFB703), Rgb(0xEF476F),
                Rgb(0xFFCC70), Rgb(0x6CCBFF)};
    case 1: // Quiet white
        return {Rgb(0xE8EBEF), Rgb(0xEBCB80), Rgb(0xF27878),
                Rgb(0xD8DDE5), Rgb(0xA1CCEA)};
    case 2: // Soft tiers
        return {Rgb(0x77D9AE), Rgb(0xF4C66C), Rgb(0xF18B77),
                Rgb(0xE7C589), Rgb(0x85C9DD)};
    case 3: // Neon gaming
        return {Rgb(0x00F5D4), Rgb(0xFEE440), Rgb(0xFF3D71),
                Rgb(0xFFB000), Rgb(0x00D9FF)};
    case 4: // Glacier aurora
        return {Rgb(0x7DD3FC), Rgb(0xFDBA74), Rgb(0xFB7185),
                Rgb(0xFACC75), Rgb(0xA5B4FC)};
    case 5: // Sunset amber
        return {Rgb(0xA7E06D), Rgb(0xFFBC42), Rgb(0xFF5A5F),
                Rgb(0xFFD166), Rgb(0x5BC0EB)};
    case 6: // Cyber violet
        return {Rgb(0x22D3EE), Rgb(0xC084FC), Rgb(0xFF4D8D),
                Rgb(0xF0ABFC), Rgb(0x60A5FA)};
    case 7: // Color-vision friendly (Okabe-Ito inspired)
        return {Rgb(0x56B4E9), Rgb(0xE69F00), Rgb(0xCC79A7),
                Rgb(0xF0E442), Rgb(0x0072B2)};
    case 8: // High contrast signal
        return {Rgb(0x55E879), Rgb(0xFFD43B), Rgb(0xFF334F),
                Rgb(0xFFB000), Rgb(0x00BFFF)};
    case 9: // Acid lime
        return {Rgb(0xC3F73A), Rgb(0xFFD167), Rgb(0xFF607D),
                Rgb(0xDCA7FF), Rgb(0x54D7F5)};
    case 10: // Cherry soda
        return {Rgb(0xF7A1C4), Rgb(0xFFE08A), Rgb(0xFF624D),
                Rgb(0x9CBBFF), Rgb(0x68E6C5)};
    case 11: // Electric cobalt
        return {Rgb(0x7FAEFF), Rgb(0xFCE66E), Rgb(0xFF7A66),
                Rgb(0xBFFF8F), Rgb(0x82F2E1)};
    case 12: // Retro terminal
        return {Rgb(0x72F29B), Rgb(0xF8C56A), Rgb(0xFF736B),
                Rgb(0xC3DE91), Rgb(0x94CDE8)};
    case 13: // Black gold instruments
        return {Rgb(0xF1D59C), Rgb(0xFFA85C), Rgb(0xFF6B7F),
                Rgb(0xB7D8EF), Rgb(0xB2F5DE)};
    default: // Amethyst mint
        return {Rgb(0xC7ABFF), Rgb(0xFFE083), Rgb(0xFF738E),
                Rgb(0x82E5C7), Rgb(0x85D2FF)};
    }
}

// Display thresholds only; not hardware safety limits.
inline ImVec4 LoadTone(float value, float warning = 70.0f, float critical = 90.0f,
                       int scheme = DefaultOverlayScheme)
{
    if (!std::isfinite(value) || value < 0.0f || value > 100.0f)
        return MutedColor();
    const auto colors = OverlayColors(scheme);
    return value >= critical ? colors.critical : (value >= warning ? colors.warning : colors.normal);
}

inline ImVec4 TemperatureTone(float celsius, float warning, float critical,
                              int scheme = DefaultOverlayScheme)
{
    if (!std::isfinite(celsius) || celsius <= 0.0f || celsius > 150.0f)
        return MutedColor();
    const auto colors = OverlayColors(scheme);
    return celsius >= critical ? colors.critical : (celsius >= warning ? colors.warning : colors.normal);
}

inline void DrawOverlaySchemePreview(int scheme, float scale)
{
    const auto colors = OverlayColors(scheme);
    const struct {
        const char* label;
        const char* value;
        ImVec4 color;
    } parts[] = {
        {"FPS ", "144", colors.normal},
        {"CPU ", "42%", LoadTone(42.0f, 65.0f, 85.0f, scheme)},
        {"", "78°C", TemperatureTone(78.0f, 75.0f, 90.0f, scheme)},
        {"", "65W", colors.power},
        {"GPU ", "91%", LoadTone(91.0f, 65.0f, 85.0f, scheme)},
        {"", "86°C", TemperatureTone(86.0f, 70.0f, 85.0f, scheme)},
        {"", "140W", colors.power},
        {"显存 ", "68%", LoadTone(68.0f, 70.0f, 90.0f, scheme)},
        {"内存 ", "76%", LoadTone(76.0f, 70.0f, 90.0f, scheme)},
        {"下载 ", "8.4MB/s", colors.network},
        {"整机 ", "240W", colors.power}
    };
    const float width = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
    const float padding = 8.0f * scale;
    const float innerWidth = (std::max)(1.0f, width - 2.0f * padding);
    const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
    ImVec2 positions[IM_ARRAYSIZE(parts)];
    float labelWidths[IM_ARRAYSIZE(parts)];
    float x = 0.0f, y = 0.0f;
    for (int i = 0; i < IM_ARRAYSIZE(parts); ++i) {
        labelWidths[i] = ImGui::CalcTextSize(parts[i].label).x;
        const float partWidth = labelWidths[i] + ImGui::CalcTextSize(parts[i].value).x;
        if (x > 0.0f && x + partWidth > innerWidth) {
            x = 0.0f;
            y += rowHeight;
        }
        positions[i] = ImVec2(padding + x, padding + y);
        x += partWidth + 12.0f * scale;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, y + ImGui::GetTextLineHeight() + 2.0f * padding);
    ImGui::Dummy(size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 bottom(origin.x + size.x, origin.y + size.y);
    draw->AddRectFilled(origin, bottom, ImGui::ColorConvertFloat4ToU32(Rgb(0x141417)),
                        4.0f * scale);
    draw->AddRect(origin, bottom, ImGui::ColorConvertFloat4ToU32(Hairline()), 4.0f * scale);
    draw->PushClipRect(ImVec2(origin.x + padding, origin.y),
                       ImVec2(bottom.x - padding, bottom.y), true);
    for (int i = 0; i < IM_ARRAYSIZE(parts); ++i) {
        const ImVec2 pos(origin.x + positions[i].x, origin.y + positions[i].y);
        draw->AddText(pos, ImGui::ColorConvertFloat4ToU32(TextColor()), parts[i].label);
        draw->AddText(ImVec2(pos.x + labelWidths[i], pos.y),
                      ImGui::ColorConvertFloat4ToU32(parts[i].color), parts[i].value);
    }
    draw->PopClipRect();
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("配色示例，不是当前监测数据；浅色游戏背景下可提高背景不透明度。");
    }
}

inline void ApplyModernTheme(ImGuiStyle& style, float dpiScale = 1.0f)
{
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = 0.0f;
    style.ChildRounding = style.PopupRounding = 12.0f;
    style.FrameRounding = style.GrabRounding = 8.0f;
    style.TabRounding = 6.0f;
    style.WindowBorderSize = style.FrameBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.WindowPadding = ImVec2(20.0f, 16.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(8.0f, 8.0f);
    style.CellPadding = ImVec2(8.0f, 5.0f);
    style.ScrollbarSize = 9.0f;
    style.AntiAliasedLines = style.AntiAliasedFill = true;
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = TextColor();
    c[ImGuiCol_TextDisabled] = MutedColor();
    c[ImGuiCol_WindowBg] = Surface0();
    c[ImGuiCol_ChildBg] = Surface0();
    c[ImGuiCol_PopupBg] = Surface1();
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = Hairline();
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = Surface2();
    c[ImGuiCol_FrameBgHovered] = Rgb(0x48484F);
    c[ImGuiCol_FrameBgActive] = Rgb(0x314968);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = Accent();
    c[ImGuiCol_SliderGrabActive] = TextColor();
    c[ImGuiCol_Button] = Rgb(0x414146);
    c[ImGuiCol_ButtonHovered] = Rgb(0x515157);
    c[ImGuiCol_ButtonActive] = Rgb(0x343439);
    c[ImGuiCol_Header] = c[ImGuiCol_TabSelected] = Rgb(0x294868);
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = Rgb(0x365878);
    c[ImGuiCol_HeaderActive] = Action();
    c[ImGuiCol_Tab] = Surface1();
    c[ImGuiCol_TabSelectedOverline] = Accent();
    c[ImGuiCol_TitleBg] = Surface0();
    c[ImGuiCol_TitleBgActive] = Surface1();
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = Accent();
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = Rgb(0x636369);
    c[ImGuiCol_ScrollbarGrabHovered] = Rgb(0x898990);
    c[ImGuiCol_ScrollbarGrabActive] = MutedColor();
    c[ImGuiCol_TableHeaderBg] = Surface2();
    c[ImGuiCol_TableBorderStrong] = c[ImGuiCol_TableBorderLight] = Hairline();
    c[ImGuiCol_TableRowBg] = Rgb(0x27272A, 0.4f);
    c[ImGuiCol_TableRowBgAlt] = Rgb(0x39393E, 0.36f);
    c[ImGuiCol_TextSelectedBg] = Rgb(0x0A84FF, 0.4f);
    c[ImGuiCol_NavCursor] = Accent();
    c[ImGuiCol_PlotLines] = c[ImGuiCol_PlotHistogram] = Accent();
    c[ImGuiCol_PlotLinesHovered] = c[ImGuiCol_PlotHistogramHovered] = TextColor();
    style.ScaleAllSizes(dpiScale);
}

inline void PushTheme()
{
    ImGuiStyle theme;
    ApplyModernTheme(theme);
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        ImGui::PushStyleColor(i, theme.Colors[i]);
}

inline void PopTheme() { ImGui::PopStyleColor(ImGuiCol_COUNT); }

inline void HelpMarker(const char* text)
{
    ImGui::TextColored(MutedColor(), "[?]");
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort |
                              ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

inline bool BeginControlRow(const char* label, const char* help = nullptr,
                            bool* labelPressed = nullptr)
{
    ImGui::PushID(label);
    if (!ImGui::BeginTable("##property", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::PopID();
        return false;
    }
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch, 0.56f);
    ImGui::TableSetupColumn("##control", ImGuiTableColumnFlags_WidthStretch, 0.44f);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    const char* end = std::strstr(label, "##");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label, end);
    ImGui::PopTextWrapPos();
    if (labelPressed) {
        *labelPressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        if (ImGui::IsItemHovered())
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (help && help[0]) {
        if (ImGui::GetContentRegionAvail().x > ImGui::CalcTextSize(label, end).x + 36.0f)
            ImGui::SameLine();
        HelpMarker(help);
    }
    ImGui::TableNextColumn();
    ImGui::SetNextItemWidth(-1.0f);
    return true;
}

inline void HelpItem(const char* label, const char* text)
{
    ImGui::TextColored(MutedColor(), "%s", label);
    ImGui::SameLine();
    HelpMarker(text);
}

inline void EndControlRow() { ImGui::EndTable(); ImGui::PopID(); }

inline bool CheckboxRow(const char* label, bool* value, const char* help = nullptr)
{
    bool changed = false;
    bool labelPressed = false;
    if (BeginControlRow(label, help, &labelPressed)) {
        if (labelPressed) {
            *value = !*value;
            changed = true;
        }
        const float scale = ImGui::GetFontSize() / 17.0f;
        const float width = 38.0f * scale;
        const float height = 22.0f * scale;
        const float hitHeight = (std::max)(ImGui::GetFrameHeight(), 28.0f * scale);
        const float available = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, available - width));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##value", ImVec2(width, hitHeight), ImGuiButtonFlags_EnableNav)) {
            *value = !*value;
            changed = true;
        }
        const bool hovered = ImGui::IsItemHovered();
        if (hovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec4 track = *value ? (hovered ? Rgb(0x409CFF) : Rgb(0x0A84FF))
                                    : (hovered ? Rgb(0x797981) : Rgb(0x606068));
        const float r = height * 0.5f;
        const float y = pos.y + hitHeight * 0.5f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(ImVec2(pos.x, y - r), ImVec2(pos.x + width, y + r),
                            ImGui::GetColorU32(track), r);
        const float x = pos.x + (*value ? width - r : r);
        const float knob = r - (ImGui::IsItemActive() ? 3.0f : 2.0f) * scale;
        draw->AddCircleFilled(ImVec2(x, y + scale), knob, ImGui::GetColorU32(Rgb(0, 0.18f)));
        draw->AddCircleFilled(ImVec2(x, y), knob, ImGui::GetColorU32(Rgb(0xFFFFFF)));
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s", *value ? "已开启" : "已关闭");
        EndControlRow();
    }
    return changed;
}

inline bool SearchField(const char* id, const char* hint, char* text, size_t capacity,
                        bool* submitted = nullptr)
{
    ImGui::PushID(id);
    const float clearSize = ImGui::GetFrameHeight();
    const bool hasText = text[0] != '\0';
    ImGui::SetNextItemWidth(hasText
        ? (std::max)(1.0f, ImGui::GetContentRegionAvail().x - clearSize -
                           ImGui::GetStyle().ItemSpacing.x) : -1.0f);
    const bool entered = ImGui::InputTextWithHint("##search", hint, text, capacity,
        submitted ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_None);
    if (submitted)
        *submitted = entered && text[0] != '\0';
    bool changed = ImGui::IsItemEdited();
    if (hasText) {
        ImGui::SameLine();
        if (ImGui::Button("X##clear", ImVec2(clearSize, clearSize))) {
            text[0] = '\0';
            changed = true;
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("清除搜索");
    }
    ImGui::PopID();
    return changed;
}

inline void ElidedText(const char* text, const ImVec4& color = TextColor())
{
    const float available = (std::max)(0.0f, ImGui::GetContentRegionAvail().x);
    const bool clipped = ImGui::CalcTextSize(text).x > available;
    if (!clipped) {
        ImGui::TextColored(color, "%s", text);
        return;
    }
    // Only shorten on UTF-8 character boundaries; full text stays in the tooltip.
    size_t length = std::strlen(text);
    const float dotsWidth = ImGui::CalcTextSize("...").x;
    if (available < dotsWidth) {
        ImGui::Dummy(ImVec2(available, ImGui::GetTextLineHeight()));
        return;
    }
    while (length > 0 && ImGui::CalcTextSize(text, text + length).x + dotsWidth > available) {
        --length;
        while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80)
            --length;
    }
    const std::string shortened = std::string(text, length) + "...";
    ImGui::TextColored(color, "%s", shortened.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", text);
}

inline bool SliderIntRow(const char* title, const char* id, int* value,
                         int min, int max, const char* format = "%d",
                         ImGuiSliderFlags flags = ImGuiSliderFlags_None)
{
    bool changed = false;
    if (BeginControlRow(title)) {
        changed = ImGui::SliderInt(id, value, min, max, format, flags);
        EndControlRow();
    }
    return changed;
}

inline bool SliderFloatRow(const char* title, const char* id, float* value,
                           float min, float max, const char* format)
{
    bool changed = false;
    if (BeginControlRow(title)) {
        changed = ImGui::SliderFloat(id, value, min, max, format);
        EndControlRow();
    }
    return changed;
}

inline bool SegmentedBool(const char* label, bool* value,
                          const char* offText, const char* onText)
{
    bool changed = false;
    if (BeginControlRow(label)) {
        if (ImGui::BeginTable("##segments", 2, ImGuiTableFlags_SizingStretchSame)) {
            for (int i = 0; i < 2; ++i) {
                ImGui::TableNextColumn();
                const bool selected = *value == (i == 1);
                ImGui::PushStyleColor(ImGuiCol_Button, selected ? Action() : Surface2());
                ImGui::PushStyleColor(ImGuiCol_Text, selected ? TextColor() : MutedColor());
                if (ImGui::Button(i == 1 ? onText : offText, ImVec2(-1.0f, 0.0f))) {
                    const bool next = i == 1;
                    changed = *value != next;
                    *value = next;
                }
                ImGui::PopStyleColor(2);
            }
            ImGui::EndTable();
        }
        EndControlRow();
    }
    return changed;
}

inline bool OutlineButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f))
{
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    return pressed;
}

// Fill under the original line segment, without smoothing away real spikes.
inline void AreaSegment(ImDrawList* draw, ImVec2 a, ImVec2 b, float bottom, ImVec4 color)
{
    color.w = 0.14f;
    const ImU32 tint = ImGui::ColorConvertFloat4ToU32(color);
    draw->AddQuadFilled(a, b, ImVec2(b.x, bottom), ImVec2(a.x, bottom), tint);
    color.w = 0.12f;
    draw->AddLine(a, b, ImGui::ColorConvertFloat4ToU32(color), 4.0f);
    color.w = 1.0f;
    draw->AddLine(a, b, ImGui::ColorConvertFloat4ToU32(color), 1.6f);
}

inline bool BeginCard(const char* id, const char* title, const char* subtitle = nullptr)
{
    const float scale = ImGui::GetFontSize() / 17.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale, 12.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Surface1());
    ImGui::PushStyleColor(ImGuiCol_Border, Hairline());
    const bool visible = ImGui::BeginChild(
        id, ImVec2(0.0f, 0.0f),
        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
            ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (visible) {
        ImGui::PushFont(nullptr, 19.0f * scale);
        ImGui::TextColored(TextColor(), "%s", title);
        ImGui::PopFont();
        if (subtitle && subtitle[0]) {
            if (ImGui::CalcTextSize(subtitle).x + ImGui::GetItemRectSize().x + 12.0f * scale <=
                ImGui::GetContentRegionAvail().x)
                ImGui::SameLine(0.0f, 12.0f * scale);
            ImGui::PushStyleColor(ImGuiCol_Text, MutedColor());
            ImGui::TextWrapped("%s", subtitle);
            ImGui::PopStyleColor();
        }
        ImGui::Separator();
    }
    return visible;
}

inline void EndCard()
{
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    ImGui::Spacing();
}

inline void Subsection(const char* title, const char* description = nullptr)
{
    ImGui::Spacing();
    const bool descriptionInline = description && description[0] &&
        ImGui::CalcTextSize(title).x + ImGui::CalcTextSize(description).x + 19.0f <=
            ImGui::GetContentRegionAvail().x;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(
        start, ImVec2(start.x + 2.0f, start.y + ImGui::GetTextLineHeight()),
        ImGui::ColorConvertFloat4ToU32(Accent()));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 9.0f);
    ImGui::TextColored(TextColor(), "%s", title);
    if (description && description[0]) {
        if (descriptionInline)
            ImGui::SameLine(0.0f, 10.0f);
        else
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 9.0f);
        ImGui::TextColored(MutedColor(), "%s", description);
    }
}

inline void Muted(const char* fmt, ...)
{
    char buffer[512] = {};
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    ImGui::TextColored(MutedColor(), "%s", buffer);
}

inline void MutedWrapped(const char* fmt, ...)
{
    char buffer[512] = {};
    va_list args;
    va_start(args, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    ImGui::PushStyleColor(ImGuiCol_Text, MutedColor());
    ImGui::TextWrapped("%s", buffer);
    ImGui::PopStyleColor();
}

inline void Status(const char* label, const char* value, bool good)
{
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(cursor.x + 4.0f, cursor.y + ImGui::GetTextLineHeight() * 0.5f),
        3.0f, ImGui::ColorConvertFloat4ToU32(good ? Success() : Warning()));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 12.0f);
    ImGui::TextColored(MutedColor(), "%s", label);
    ImGui::SameLine();
    ImGui::TextColored(good ? Success() : Warning(), "%s", value);
}

inline bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f))
{
    ImGui::PushStyleColor(ImGuiCol_Button, Action());
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Rgb(0x0071E3));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Rgb(0x0054AA));
    ImGui::PushStyleColor(ImGuiCol_Text, Rgb(0xFFFFFF));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

inline void MetricTile(const char* id,
                       const char* label,
                       const char* value,
                       const char* detail,
                       const ImVec4& valueColor)
{
    const float lineHeight = ImGui::GetTextLineHeight();
    const float verticalPadding = (std::max)(8.0f, lineHeight * 0.34f);
    const float availableWidth = (std::max)(
        0.0f, ImGui::GetContentRegionAvail().x - 20.0f);
    const float combinedWidth = ImGui::CalcTextSize(value).x +
        ((detail && detail[0]) ? ImGui::CalcTextSize(detail).x + 8.0f : 0.0f);
    const bool detailOwnLine = detail && detail[0] && combinedWidth > availableWidth;
    const int textLines = detailOwnLine ? 3 : 2;
    const float tileHeight =
        (std::max)(64.0f,
                   verticalPadding * 2.0f +
                   lineHeight * static_cast<float>(textLines) +
                   ImGui::GetStyle().ItemSpacing.y * static_cast<float>(textLines - 1) + 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                        ImVec2(12.0f, verticalPadding));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, Surface2());
    ImGui::PushStyleColor(ImGuiCol_Border, Hairline());
    ImGui::BeginChild(id, ImVec2(0.0f, tileHeight),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 tileStart = ImGui::GetWindowPos();
    const ImVec2 tileSize = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(
        tileStart, ImVec2(tileStart.x + 2.0f, tileStart.y + tileSize.y),
        ImGui::ColorConvertFloat4ToU32(valueColor), 1.0f);
    ImGui::GetWindowDrawList()->AddRectFilled(
        tileStart, ImVec2(tileStart.x + 26.0f, tileStart.y + 2.0f),
        ImGui::ColorConvertFloat4ToU32(valueColor), 1.0f);
    Muted("%s", label);
    ImGui::TextColored(valueColor, "%s", value);
    if (detail && detail[0]) {
        if (!detailOwnLine)
            ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextColored(MutedColor(), "%s", detail);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

} // namespace SettingsUi
