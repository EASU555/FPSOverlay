#pragma once

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string_view>

namespace SettingsExperience {

constexpr unsigned char FoldAscii(unsigned char value)
{
    return value >= 'A' && value <= 'Z'
        ? static_cast<unsigned char>(value + ('a' - 'A')) : value;
}

inline bool Contains(std::string_view text, std::string_view query)
{
    if (query.size() > text.size())
        return false;
    for (size_t offset = 0; offset <= text.size() - query.size(); ++offset) {
        size_t matched = 0;
        while (matched < query.size() &&
               FoldAscii(static_cast<unsigned char>(text[offset + matched])) ==
                   FoldAscii(static_cast<unsigned char>(query[matched])))
            ++matched;
        if (matched == query.size())
            return true;
    }
    return false;
}

inline bool MatchesSearch(std::string_view query,
                          std::initializer_list<std::string_view> fields)
{
    while (!query.empty()) {
        const size_t start = query.find_first_not_of(" \t\r\n");
        if (start == std::string_view::npos)
            return true;
        query.remove_prefix(start);
        const size_t end = query.find_first_of(" \t\r\n");
        const std::string_view token = query.substr(0, end);
        bool found = false;
        for (const auto field : fields)
            found = found || Contains(field, token);
        if (!found)
            return false;
        if (end == std::string_view::npos)
            return true;
        query.remove_prefix(end);
    }
    return true;
}

struct PageEntry {
    const char* title;
    const char* hint;
    const char* keywords;
};

inline constexpr std::array<PageEntry, 8> Pages = {{
    {"控制中心", "状态与快捷操作", "首页 状态 硬件概览"},
    {"监控项目", "指标显示开关", "FPS 帧率 平均 CPU GPU 温度 功耗 显存 内存 频率 网络 下载 上传 指标"},
    {"游戏内监控", "布局与显示效果", "Overlay 悬浮窗 监控栏 游戏加加 GamePP Steam 布局 配色 颜色 字体 缩放 透明度 位置 吸附 刷新 单位 摄氏 华氏 游戏识别 排除 黑名单 应用"},
    {"桌面显示", "仅桌面显示监测", "桌面 全屏 视频 B站 播放 隐藏"},
    {"控制与启动", "快捷键和自启动", "快捷键 热键 启动 自启 开机 Windows 登录 F9"},
    {"硬件信息", "传感器与诊断", "硬件 GPU 显卡 传感器 扫描 重新扫描 诊断 频率 ETW PresentMon 数据源 FPS"},
    {"提醒与功耗", "告警和整机模型", "温度 提醒 告警 低帧率 FPS 功耗 功率 电池 估算 平滑 模型 记录 超分 分辨率"},
    {"游戏报告", "历史记录与性能曲线", "报告 历史 记录 CSV 游戏总结 耗电 用电量 曲线 平均 1% Low"},
}};

inline bool PageMatches(size_t page, std::string_view query)
{
    if (page >= Pages.size())
        return false;
    const auto& entry = Pages[page];
    return MatchesSearch(query, {entry.title, entry.hint, entry.keywords});
}

enum class SaveState { Saved, Pending, Failed };

constexpr SaveState ConfigSaveState(bool dirty, bool failed)
{
    return failed ? SaveState::Failed : (dirty ? SaveState::Pending : SaveState::Saved);
}

inline float StatusBarHeight(float frameHeight, float scale)
{
    return (std::max)(32.0f * scale, frameHeight + 10.0f * scale);
}

} // namespace SettingsExperience
