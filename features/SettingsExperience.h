#pragma once

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string_view>

enum SettingsPageId {
    SETTINGS_HOME,
    SETTINGS_MONITOR,
    SETTINGS_OVERLAY,
    SETTINGS_DESKTOP,
    SETTINGS_GAME,
    SETTINGS_ALERTS,
    SETTINGS_POWER,
    SETTINGS_GAME_REPORT,
    SETTINGS_CONTROL,
    SETTINGS_HARDWARE,
    SETTINGS_PAGE_COUNT
};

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

struct Section {
    std::string_view title;
    std::string_view keywords;
};

struct PageEntry {
    std::string_view group;
    const char* title;
    const char* hint;
    const char* keywords;
    std::array<Section, 3> sections{};
};

inline constexpr std::array<PageEntry, SETTINGS_PAGE_COUNT> Pages = {{
    {"", "控制中心", "实时状态、常用开关和硬件概览", "首页 快捷控制 恢复覆盖层"},
    {"覆盖层", "监控指标", "选择覆盖层上要显示的帧率、硬件和网络数据",
     "监控项目 FPS 平均 颜色 阈值 时间 时钟 进程名称 CPU GPU 使用率 温度 功耗 显存 内存 硬盘 存储 频率 风扇 下载 上传 网速"},
    {"覆盖层", "外观与布局", "调整监控条的样式、位置、颜色、大小和刷新间隔",
     "毛玻璃 背景模糊 模糊强度 模糊程度 背景透明度 设置窗口 监控条 底色深度 不透明度 透明效果 游戏内监控 Overlay 悬浮窗 游戏加加 GamePP Steam 配色 字体 缩放 透明度 吸附 单位 摄氏 华氏"},
    {"覆盖层", "显示规则", "设置进入游戏、切换到桌面或全屏播放视频时的显示行为",
     "桌面显示 仅桌面显示 视频全屏 仅全屏视频 B站 暂停 最大化 自动显示 自动隐藏 游戏自动悬浮窗"},
    {"游戏与性能", "游戏检测", "排除误识别的应用，检查游戏或采集设备的输入分辨率",
     "游戏识别 游戏内监控 游戏识别排除应用", {{{"排除应用", "排除名单 黑名单 进程 exe 添加 移除"},
                              {"超分检测", "分辨率 对比 OBS 视频采集 输入 输出 超分分辨率检测"}}}},
    {"游戏与性能", "性能提醒", "设置 CPU、GPU 温度上限和低帧率持续时间",
     "高温 过热 警告 告警 报警 阈值 FPS 掉帧"},
    {"游戏与性能", "功耗与电池", "管理整机功耗估算、电池提醒和实测对比记录",
     "提醒与功耗 笔记本 功率", {{{"显示与估算", "仅实测 允许估算 模型 阈值 电池偷电 辅助供电 电量 提醒 平滑"},
                              {"实时读数", "来源 质量 充电 放电 组件 传感器 重新扫描 AIDA64 采样"},
                              {"对比记录", "录制 实测对比 CSV 记录目录 电力表 时间轴"}}}},
    {"游戏与性能", "游戏报告", "设置自动保存，查看历史战局、性能曲线和用电量",
     "历史记录 CSV 游戏总结 耗电 平均 1% Low 会话 自动打开 最近报告"},
    {"系统", "启动与快捷键", "配置 Windows 登录自启、启动行为和全局热键",
     "控制与启动 自动启动 开机自启 开机启动 F9 切换布局 退出 隐藏"},
    {"系统", "硬件与诊断", "选择硬件传感器和帧率数据源，排查采集问题",
     "硬件信息", {{{"硬件传感器", "GPU 显卡 CPU 频率 核心"},
                   {"帧率来源", "FPS ETW Legacy PresentMon 双源 影子 帧遥测 数据源"},
                   {"诊断工具", "重新扫描 重新扫描传感器 复制诊断摘要 导出 诊断包 PawnIO 安装"}}}},
}};

inline bool PageMatches(size_t page, std::string_view query)
{
    if (page >= Pages.size())
        return false;
    const auto& entry = Pages[page];
    const auto& tabs = entry.sections;
    if (page == SETTINGS_ALERTS && query == "提醒与功耗")
        return true;
    return MatchesSearch(query, {entry.title, entry.hint, entry.keywords, entry.group,
        tabs[0].title, tabs[0].keywords, tabs[1].title, tabs[1].keywords,
        tabs[2].title, tabs[2].keywords});
}

// Prefer the most specific matching tab, even for a query like "功耗 CSV".
inline int SearchSection(size_t page, std::string_view query)
{
    if (page >= Pages.size())
        return 0;
    const auto& tabs = Pages[page].sections;
    int best = 0;
    size_t score = 0;
    for (int i = 0; i < static_cast<int>(tabs.size()) && !tabs[i].title.empty(); ++i) {
        size_t matches = 0;
        for (size_t pos = 0; (pos = query.find_first_not_of(" \t\r\n", pos)) != query.npos;) {
            const size_t end = query.find_first_of(" \t\r\n", pos);
            auto token = query.substr(pos, end - pos);
            if (!Contains(Pages[page].title, token) &&
                (Contains(tabs[i].title, token) || Contains(tabs[i].keywords, token)))
                ++matches;
            if (end == query.npos)
                break;
            pos = end;
        }
        if (matches > score) {
            best = i;
            score = matches;
        }
    }
    return best;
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
