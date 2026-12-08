# FPSOverlay

Windows 游戏性能监控悬浮窗。它在游戏中显示 FPS、平均 FPS、帧时间、CPU/GPU 占用与温度、功耗、显存和系统内存等指标，并提供设置中心和托盘控制。

## 项目用途

- 以横向游戏监控条显示实时性能数据。
- 识别游戏进程，在“仅桌面显示”模式下避免普通应用的全屏或最大化状态被误判为游戏。
- 通过本地硬件传感器、NVIDIA 数据源和可选 AIDA64 共享内存读取指标。
- 提供功耗记录、低 FPS 提醒、网络速率、开机自启、显示布局与诊断信息等本地功能。

## 使用说明

请先阅读 [USAGE.md](USAGE.md)。该文档包含运行前提、启动步骤、游戏显示行为、设置入口和常见排查方法。

## 构建

这是 Windows 原生 C++ 项目，解决方案文件为 `FPSOverlay.sln`，项目文件为 `FPSOverlay.vcxproj`。请安装 Visual Studio 的 C++ 桌面开发组件；`build-msvc.bat` 和 `build-ui-qa.bat` 分别构建 Release 与 UI-QA。工具链会通过当前 x64 开发环境、`vswhere` 或标准 Visual Studio 安装目录探测；使用便携工具链时，将 `FPSOVERLAY_VCVARS` 设为其 x64 环境脚本路径。

构建 UI-QA 后可运行 `run-headless-qa.bat`；`build-analyze.bat` 用于执行项目自有代码的严格 MSVC 静态分析。第三方文件版本与哈希见 `THIRD_PARTY_DEPENDENCIES.md`。

纯界面检查使用 `build/qa/overlay_uiqa_v1.10.82.exe --ui-preview`，不启动硬件采集或写生产配置；历史报告测试夹具放在该 QA EXE 旁的 `GameSessionReports`，不要移动生产记录。统一主题入口为 `features/SettingsUi.h` 中的 `ApplyModernTheme`。监控数值配色可在「游戏内监控 → 显示效果 → 数值配色」选择十五套分层方案，其中六套为个性配色；横条预览使用示例数据，旧方案及已有选择不变。

「桌面显示 → BrimDeck 灵动岛」可打开随运行包附带的独立 BrimDeck 组件。它使用自己的配置、托盘和联网选项，退出 FPSOverlay 不会关闭它；其监控页可读取 FPSOverlay 的 FPS、温度与功耗。旧版 BrimDeck 如已运行，请先退出再打开随包版本。组件许可及构建方式见 `THIRD_PARTY_DEPENDENCIES.md`。

设置页可按名称或关键词搜索，页面各自保留滚动位置；底部反馈配置保存状态。游戏报告历史支持游戏名、进程名或日期筛选，点击整行查看；点击开始时间、时长或平均 FPS 表头可切换升降序，N/A 始终排在末尾。刷新保留当前报告，读取失败可重试，不会用另一场数据代替。这些交互只使用现有数据，不改变 Overlay 或统计口径。

报告关闭自动保存后，可在报告页或独立总结窗口手动保存本局 CSV；保存失败可重试，写入在后台完成，不会改变自动保存设置。尚未保存的报告仅存在内存中，退出前需完成补存。低 FPS 提醒现在为每个游戏单独连续计时，切换目标或修改阈值不会沿用旧计时，陈旧和无效温度不再触发警告。

功耗回放检查：`powershell -File tests/power-model-replay.ps1 -CsvPath <对比记录.csv>`。输出仅比较显示相对原始软件估算的响应差距，不代表外部电表准确度。功耗模型自动测试已经包含在 Headless QA 中。

帧遥测提供三种可选模式：`Legacy ETW`（默认）、`PresentMon 实验模式`和`双源影子对照`。PresentMon 仅在用户主动选择且采集状态健康、目标 PID 匹配、数据足够新鲜时成为正式 FPS 来源；启动失败、依赖哈希错误、无数据、超时、目标退出或数据失效时自动回退 Legacy ETW。影子模式始终使用 Legacy ETW 作为正式来源，只将双源差异写入有界的独立诊断目录。配置键为 `telemetry.frame_source_mode`，旧影子开关会自动迁移。架构和测试边界见 `docs/FRAME_TELEMETRY_ARCHITECTURE.md`。

## 说明

- 此仓库不包含 FPSOverlay 成品 EXE、PDB、日志或本机配置；`libs/presentmon` 中仅保留固定哈希的官方 PresentMon Console 依赖及许可证。
- 硬件数据会因显卡、驱动、传感器可用性和权限不同而变化；不可用的项目会显示为 N/A 或使用既有回退来源。
- 本项目不包含游戏注入、驱动或网络上传功能。
