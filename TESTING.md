# 测试记录

日期：2026-06-17

本轮目标：做一次本地自用收口，并新增 `LaptopPowerFeature` 笔记本总功耗检测功能。原则是小范围修改、保持可编译、不引入联网和强制驱动流程。

## 构建环境

- 项目目录：`work/fps-overlay-main`
- 使用工作区内置 MSVC：
  - `work/msvc/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe`
  - `work/msvc/Windows Kits/10/bin/10.0.26100.0/x64/rc.exe`
- 输出文件：`work/fps-overlay-main/build/overlay/overlay.exe`

## 已完成验证

### 1. 本地自用启动收口

改动：

- 默认关闭启动联网检查更新。
- 启动时不请求 GitHub。
- 不再请求原作者仓库。
- PawnIO 改为可选：没有 PawnIO 时程序仍然启动，相关传感器显示 `N/A`。
- 保留手动“安装 PawnIO”按钮，但不会启动时强制安装、强制退出或自动重启电脑。
- 修复 `g_Config.autoStart = true` 强制覆盖配置的问题，用户配置里的 `autoStart` 现在可以生效。
- 保留现有 `features/` 自用扩展框架，没有把示例功能塞回 `main.cpp`。

验证：

- Release 编译通过。

## v1.10.0 中文化与功耗扫描测试

中文界面检查：

- Laptop Power 功能名称和全部选项已改为简体中文。
- 采样间隔、平滑平均、悬浮窗模式等下拉项已汉化。
- Overlay 中电源、整机、输入、电池、已知组件、来源均为中文。
- 普通错误弹窗和诊断导出失败提示已汉化。
- 常用快捷键名称已汉化。
- 中文字体使用微软雅黑或黑体完整字形范围。

功耗传感器检查：

- 启动后扫描全部 LHWM `Power` 传感器。
- 本机当前扫描结果包含 CPU Package、CPU Platform、核显功耗和独显 Package 等组件传感器。
- 自动匹配不会把 CPU Platform 自动标记为整机总功耗。
- 候选项悬停时显示路径和实时瓦数。
- 重新扫描不会安装驱动、不会请求网络、不会强制 PawnIO。
- CPU + GPU 合计仍只显示为“已知组件”，不冒充整机功耗。

### 2. LaptopPowerFeature

新增：

- `features/LaptopPowerFeature.h`
- `features/LaptopPowerFeature.cpp`

改动：

- 扩展 `FeatureContext`，加入 AC、电池充电/放电、估算整机功耗、CPU Package Power、GPU Power 等字段。
- 注册到 `FeatureRegistry`，默认启用。
- 设置页可开启/关闭，可调整显示、采样间隔、平滑平均、阈值和显示模式。
- Overlay 支持 Mini / Normal / Full 三种显示。
- 读取失败时显示 `N/A`，不会崩溃。
- 大于 500W 或无效功率值会被过滤。

数据来源：

- Windows Battery API / DeviceIoControl：读取电池充电/放电功率。
- LibreHardwareMonitor：复用现有传感器，读取 CPU Package Power、GPU Power、AC Adapter、Battery、Total System 等可用功率项。
- ASUS / G-Helper / EC：本轮不新增强制专用驱动，只保留未来扩展位置。

验证：

- Release 编译通过。

## 手动测试清单

- 插电状态下显示输入功率或 `N/A`。
- 电池状态下显示放电功率或 `N/A`。
- 充电时显示电池充电功率或 `N/A`。
- 读不到总输入功率时程序不崩溃。
- CPU/GPU 功耗能显示时，Full 模式中标记为组件功耗，不冒充整机总功耗。
- Overlay Mini / Normal / Full 显示正常。
- 设置页开关生效。
- 采样间隔 1000ms / 2000ms / 5000ms 生效。
- 平滑平均 Off / 5 seconds / 10 seconds 生效。
- 没有 PawnIO 时程序仍可启动。
- 启动时不弹出 PawnIO 强制安装、强制重启或强制退出流程。
- 用户关闭 `autoStart` 后，下一次启动仍按配置进入设置窗口。

## 本轮编译结果

通过：

- `rc.exe` 资源编译通过。
- `cl.exe` C++ 编译与链接通过。

未完成：

- 未在真实游戏内做长时间运行测试。
- 未覆盖所有笔记本厂商的电池/适配器传感器命名。
- 风扇和 EC 专用传感器仍依赖现有读取能力，本轮没有新增强制驱动。

## 2026-06-18 LaptopPowerFeature 显示优化

已确认当前机器行为：

- 拔掉充电线后，Windows Battery API 可以读取 Battery Discharge Rate。
- 插电后，系统没有暴露可用的 AC Input Power 传感器。
- CPU 与 GPU 功耗只作为 `Known Components` 显示，不代替整机功耗。

本轮验证：

- 电池模式下，`System Estimate` 使用 Battery Discharge Rate。
- Mini 模式显示 `Power: xxW`；插电且 AC Input 不可用时显示 `Power: N/A`。
- Normal 模式显示 AC 状态、System、Battery 和 Known Components。
- Full 模式显示 AC Input、System Estimate、电池充放电、CPU、GPU、Known Components、Source 和 Failed Reason。
- 插电且 AC Input 不可用时显示 `AC input sensor not exposed`。
- 电池 API 返回 0W 且状态可读时，插电状态显示 `Battery: full / idle`。
- Debug 输出区分 Battery discharge available、AC input available 和 AC input failure reason。
- 电源模式切换时重置平滑平均，避免拔插电后沿用旧模式数值。
- Release 编译通过。

手动复测：

- 插电：确认 `AC Input: N/A`、`System Estimate: N/A` 和失败原因正常。
- 拔电：确认放电功率显示为 `-xxW`，System Estimate 与放电功率一致。
- CPU/GPU 有数据时：确认只显示为 `Known Components`。
- Mini / Normal / Full：确认布局和状态文字正常。

## 2026-06-18 Overlay 对齐修复

- Mini 模式的 Power 与 Known 改为同一行显示。
- Normal 模式的 AC、System、Battery、Known 改为统一间距的单行横向显示。
- 移除 Mini / Normal 模式前的额外分隔线和纵向间距，避免覆盖层向下遮挡画面。
- Full 模式继续保留详细多行布局。
- Release 编译通过。

## 2026-06-18 Game++ 原生状态栏接入

- 新增通用 `InlineOverlayMetric`，Feature 只提供指标数据，不自行决定 Game++ UI。
- `FeatureRegistry::GetInlineOverlayMetrics()` 汇总功能指标。
- Game++ 布局复用现有 `drawSeg()` 绘制 Laptop Power。
- 未修改原有 FPS、CPU、GPU、显存、内存指标的绘制顺序与逻辑。
- LaptopPowerFeature 的 `DrawOverlay()` 为空，不再创建或绘制独立多行区域。
- Mini 手动检查：只追加一个 `功耗` 或 `已知` 分段。
- Normal 手动检查：追加 `电源`、`系统`、`已知` 分段。
- Full 手动检查：追加 `电源`、`输入`、`系统`、`电池`、`已知`、`来源`分段。
- 插电且 AC Input 不可用时应显示 `电源 AC`、`系统 N/A`、`已知 xxW`。
- 电池放电率可用时应显示 `电源 电池`、`系统 xxW`，Full 模式显示 `电池 -xxW`。
- Release 编译通过。

## 2026-06-18 整机功耗独立显示开关

- “自用功能”→“笔记本功耗”新增“显示整机功耗”复选框。
- 默认开启，配置项为 `[Features] laptop_power.show_system_power=1`。
- 开启时 Overlay 显示“整机 xxW”或“整机 N/A”。
- 关闭时 Overlay 不再生成“整机”指标，因此不会出现“整机 N/A”。
- 关闭后自动整机功耗扫描和设置页调试信息仍然工作。
- 关闭后 CPU/GPU 功耗读取不受影响，“已知 xxW”仍可显示。
- 保存配置并重启后，开关状态保持不变。
- Release x64 资源编译、C++ 编译和链接通过。

## 2026-06-18 已知组件功耗独立显示开关

- “自用功能”→“笔记本功耗”新增“显示已知组件功耗”复选框。
- 默认开启，配置项为 `[Features] laptop_power.show_known_components_power=1`。
- 开启且 CPU/GPU 功耗可用时，Overlay 显示“已知 xxW”。
- 关闭时 Overlay 不再生成“已知”指标。
- 关闭后 CPU/GPU 功耗读取和设置页“已知组件功耗”调试信息保持工作。
- 关闭后自动整机功耗检测及“整机”指标不受影响。
- 保存配置并重启后，开关状态保持不变。
- Release x64 资源编译、C++ 编译和链接通过。

## 2026-06-18 整机功耗与实时输入回退

本机诊断：

- LibreHardwareMonitor 扫描到 7 个 `Power` 传感器。
- 扫描结果只有 CPU Package/Cores/Memory/Platform、核显和独显组件功耗。
- 没有 AC Input、Adapter、System、Board 或 EC Power，因此严格自动匹配必然显示 N/A。
- Windows `Power Meter` 已注册，但当前实时值为 0，不能作为有效来源。
- AIDA64 配置中存在 `PDCIN`、`PPWR1..4` 和 `PBATTCHR` 等功率项。

改动验证：

- 新增 AIDA64 官方共享内存 `AIDA64_SensorValues` 读取。
- 自动识别 `PDCIN` 和输入/适配器类功率标签。
- 自动识别 Total System、System、Platform、Board 和 EC Power。
- Overlay 新增“输入 xxW / N/A”，未改变现有横向分段绘制函数。
- 只有输入功耗时，整机使用输入减电池充电功率；没有充电功率时使用输入值。
- CPU+GPU 仍只显示为“已知”，不参与整机计算。
- 设置页新增“实时输入功耗：xxW / N/A”调试行。
- AIDA64 共享内存不存在时读取函数静默返回，LHM/ASUS/电池逻辑继续工作。
- Release x64 资源编译、C++ 编译和链接通过。

实机复测前置：

- 关闭并重新启动 AIDA64。
- 在“首选项 → 硬件监控 → 外部应用程序”确认“启用共享内存”已开启。
- 插电时确认设置页“实时输入功耗”和 Overlay“输入”出现有效瓦数。
- 电池充电时确认整机值小于输入值，差值接近电池充电功率。
# 最近验证项

- [ ] 未开启 AIDA64 共享内存时，FPSOverlay 不结束、不修改、不重启 AIDA64。
- [ ] 开启 AIDA64 共享内存并重启 AIDA64 后，FPSOverlay 可读取 `AIDA64_SensorValues` 中的功耗值。
- [ ] `laptop_power.allow_estimated_system_power=0` 且无真实整机来源时，悬浮窗显示“整机 N/A”。
- [ ] `laptop_power.allow_estimated_system_power=1` 时，可显示“整机 ≈xxW”，来源为“本机传感器融合估算”。
- [ ] “已知组件功耗”在估算开关关闭时仍正常显示。
- [ ] 游戏加加风格横向悬浮窗布局未改变。

## 传感器融合估算验证

- [ ] 无真实整机传感器且允许估算时，Overlay 显示 `整机 ≈xxW`。
- [ ] 设置页自动来源显示“本机传感器融合估算”。
- [ ] 设置页显示 CPU/平台、独显、风扇、SSD、网络、主板/屏幕和损耗的估算构成。
- [ ] 核显功耗不会与 CPU Package 重复相加。
- [ ] CPU Platform 只有在数值可合理覆盖 CPU Package 时才作为更宽功耗域使用。
- [ ] CPU/GPU 负载和风扇转速变化时，整机估算值会相应变化。
- [ ] 关闭估算开关后，无真实来源仍显示 `整机 N/A`。

### G815LR 专用模型验证

- [ ] 系统型号识别为 `G815LR`，自动来源显示“枪神9 Plus G815LR 专用融合模型”。
- [ ] 切换界面监控到 Intel 核显后，整机估算仍包含 RTX 5070 Ti 功耗。
- [ ] 调整 Windows 屏幕亮度后，设置页中的屏幕估算功耗随之变化。
- [ ] CPU Package、CPU Platform、CPU Memory和核显没有重复相加。
- [ ] RTX 5070 Ti、CPU和最终整机功耗没有人为上限截断。
- [ ] 模型结果可以超过 280W，并继续按实时分部件数据变化。
- [ ] 电池模式运行一段时间后，自校准修正量逐渐稳定。
- [ ] 设置页显示模型置信度和预计误差。

### 电池辅助供电监控

- [ ] “显示电池放电功耗”可独立控制悬浮窗指标。
- [ ] 纯电池供电时正常显示电池放电瓦数。
- [ ] 插电且增强模式从电池补电时，仍能显示实时放电瓦数。
- [ ] 插电放电时设置页显示“插电状态下电池辅助供电”。
- [ ] 没有放电数据时显示 N/A，不生成虚假瓦数。

## 性能与设置响应验证

- [ ] 右下角托盘图标选择“设置”后，设置面板在同一主循环迭代出现。
- [ ] 覆盖层隐藏时打开设置，不再额外等待固定 50ms。
- [ ] 日志中的 `Live settings first frame` 延迟稳定且明显降低。
- [ ] 设置面板打开期间可以立即点击、切换标签和修改选项。
- [ ] 普通显示状态 CPU 占用较旧版下降，拖动和设置操作仍保持流畅。
- [ ] 中文设置项没有缺字或方框。

## 显存与内存独立格式验证

- [ ] 只开启显存百分比时，仅显示 `显存 xx%`。
- [ ] 只开启显存已用/总量时，仅显示 `显存 x.x/xxG`。
- [ ] 只开启内存百分比时，仅显示 `内存 xx%`。
- [ ] 只开启内存已用/总量时，仅显示 `内存 x.x/xxG`。
- [ ] 同时开启两项时，两种数值同时显示。
- [ ] 四种布局中的开关行为一致。

## 2026-06-20 功耗模型诊断与修正

真实数据结论：

- 发布目录日志显示 LHWM 仅发现 7 个组件功耗传感器，没有 AC 输入或整机功耗传感器。
- Windows `Power Meter(Power Meter (0))\Power` 连续采样为 `0W`，不能作为真实整机来源。
- Windows `Energy Meter(RAPL_Package0_PKG)\Power` 实测约 `57.8W–62.5W`，属于 CPU Package/RAPL，不是整机功耗。
- 当前诊断文件确认可读取 CPU Package、CPU Memory、CPU Platform、Intel 核显和 RTX 5070 Ti Package Power。
- 当前运行时没有 AIDA64 进程，因此旧日志中没有 AIDA64 共享内存成功样本。

已修正：

- [x] 平滑值按模型采样周期更新，不再每帧覆盖 5 秒平滑窗口。
- [x] 校准样本按模型采样周期累计，不再每帧虚增样本数和置信度。
- [x] 插电辅助供电公式计入 `电池放电`，并扣除 `电池充电`。
- [x] 插电和电池模式使用独立校准状态。
- [x] 适配器/输入功率不再进入真实整机传感器候选。
- [x] 校准偏移没有固定功耗上限，最终整机估算仍可超过 280W。
- [x] AIDA64 来源可用/失效日志和周期模型快照已加入。
- [x] 诊断包已加入当前模型来源、置信度、预计误差和构成。
- [x] 游戏加加横向指标仍通过原 `drawSeg()` 绘制，布局代码未改。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。

后续实机复测：

- [ ] 开启 AIDA64 共享内存后，日志出现 `AIDA64 power shared memory active`。
- [ ] 关闭 AIDA64 后，日志出现来源失效记录，并平滑回退到融合模型。
- [ ] 插电且电池辅助放电时，整机估算接近 `DC 输入 + 电池放电 - 电池充电`。
- [ ] 5 秒平滑在持续负载突变时跨多个采样点收敛，不再在数帧内失效。
- [ ] 插电和电池各运行至少 1 分钟，确认两套校准样本与偏移分别稳定。
- [ ] 日志 `Power model snapshot` 的来源、置信度和预计误差与设置页一致。

## v1.10.1 版本标识验证

- [x] 程序内版本标识为 `v1.10.1 (2026-06-20 19:25)`。
- [x] Windows `FileVersion` 为 `1.10.1.0`。
- [x] Windows `ProductVersion` 为 `v1.10.1 (2026-06-20 19:25)`。
- [x] 应用清单版本同步为 `1.10.1.0`。
- [x] Release 发布目录同时提供 `overlay.exe` 和 `overlay_v1.10.1_20260620-1925.exe`。

## v1.10.2 设置界面分区验证

- [x] 实时设置代码划分为监控项目、外观布局、控制、硬件、提醒与功耗五个标签页。
- [x] FPS、CPU、GPU、内存/存储和网络选项分别放入独立卡片。
- [x] 功耗设置拆分为显示、估算与提醒、实时状态、传感器工具。
- [x] 设置主题使用 Push/Pop 限定作用域，不影响 Overlay 后续绘制。
- [x] 游戏加加 `drawSeg()`、指标顺序和横向布局代码未修改。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [ ] 手动打开五个标签页，确认不同 DPI 下无文字截断或控件重叠。
- [ ] 手动滚动功耗卡片，确认置信度、估算构成和传感器按钮完整可见。
- [ ] 游戏中打开设置并关闭，确认 Overlay 样式在设置前后保持一致。

## v1.10.2 版本标识验证

- [x] 程序内版本标识为 `v1.10.2 (2026-06-20 20:20)`。
- [x] Windows `FileVersion` 为 `1.10.2.0`。
- [x] Windows `ProductVersion` 为 `v1.10.2 (2026-06-20 20:20)`。
- [x] 应用清单版本同步为 `1.10.2.0`。

## v1.10.3 开机自启动验证

- [x] 新增 `[App] startWithWindows` 配置键，旧配置保持兼容。
- [x] 旧版 `AutoLaunchTaskPath` 可迁移为开关开启状态。
- [x] 新安装且没有旧任务路径时默认关闭，不再无条件创建计划任务。
- [x] 开启时创建当前用户登录触发器，并使用最高权限运行。
- [x] 计划任务允许电池供电启动，并设置为电池状态下继续运行。
- [x] 关闭时删除 `FPS Overlay` 计划任务并清空旧路径标记。
- [x] 标准设置页和完整启动设置页均提供同一个开关及实际状态。
- [x] 诊断包记录配置状态和计划任务实际状态。
- [ ] 手动关闭开关后，使用任务计划程序确认 `FPS Overlay` 任务已删除。
- [ ] 手动开启开关后，注销并重新登录，确认程序以管理员权限启动。
- [ ] 移动发布目录后启动一次，确认计划任务执行路径自动更新。

## v1.10.3 科技主题验证

- [x] 设置主题调整为深海军蓝、霓虹青和靛紫。
- [x] 卡片、标签、按钮、滑块、滚动条和表头使用统一色板。
- [x] 主题样式栈使用成对 Push/Pop，不泄漏到 Overlay 绘制。
- [x] 游戏加加 `drawSeg()`、指标顺序和横向布局代码未修改。
- [ ] 手动检查不同 DPI 下的标题光条、卡片边框和文字对比度。

## v1.10.3 版本标识验证

- [x] 程序内版本标识为 `v1.10.3 (2026-06-20 20:30)`。
- [x] Windows `FileVersion` 为 `1.10.3.0`。
- [x] Windows `ProductVersion` 为 `v1.10.3 (2026-06-20 20:30)`。
- [x] 应用清单版本同步为 `1.10.3.0`。

## v1.10.4 侧边栏与自由缩放验证

- [x] 启动设置页与实时设置共用六分区侧边栏和卡片内容。
- [x] 旧设置页中的 GPU 选择、CPU/GPU 频率来源、诊断包和 PawnIO 工具已保留。
- [x] 主窗口可调整为 `1200×800` 和 `930×660`，尺寸与请求一致。
- [x] 请求低于最小尺寸时稳定限制为 `720×520`。
- [x] 窄窗口自动缩小侧边栏，内容卡片切换为单列并保持纵向滚动。
- [x] 启动页 Overlay 状态显示为“尚未启动”，不再误报“正在显示”。
- [x] 启动 Overlay 按钮位于侧边栏顶部，在窗口缩放后仍可访问。
- [x] 界面验证构建跳过管理员硬件采集；正式 Release 保持完整传感器初始化。
- [x] 游戏加加 `drawSeg()`、横向指标顺序和功耗项接入未修改。

## v1.10.4 版本标识验证

- [x] 程序内版本标识为 `v1.10.4 (2026-06-20 21:09)`。
- [x] Windows `FileVersion` 为 `1.10.4.0`。
- [x] Windows `ProductVersion` 为 `v1.10.4 (2026-06-20 21:09)`。
- [x] 应用清单版本同步为 `1.10.4.0`。

## v1.10.5 科技风精修验证

- [x] 控制中心状态轨道完整显示 Overlay、传感器、整机功耗和当前布局。
- [x] 首页左右列独立堆叠，不再出现由表格行高引起的大块空白。
- [x] 六个侧边栏页面均可点击进入，标题编号和选中状态同步。
- [x] 监控项目、游戏内监控、控制与启动、硬件信息、提醒与功耗页面内容完整显示。
- [x] 游戏内监控页三个滑杆标签均位于控件上方，没有右侧截断。
- [x] 宽窗口 `1960×1330`、窄窗口 `1500×1050` 和最小窗口 `1260×910` 实机截图通过。
- [x] 最小窗口使用紧凑品牌区、短版本号和单行导航。
- [x] Tab 键可进入控件，当前焦点使用天蓝色边框显示。
- [x] 主题 Push/Pop 数量匹配，Release/QA 编译未出现样式栈断言。
- [x] QA 构建不会实际启动 Overlay；正式构建保留启动按钮原逻辑。
- [x] 游戏加加 `drawSeg()`、横向指标顺序和 Overlay 绘制样式未修改。

## v1.10.5 版本标识验证

- [x] 程序内版本标识为 `v1.10.5 (2026-06-21 12:32)`。
- [x] Windows `FileVersion` 为 `1.10.5.0`。
- [x] Windows `ProductVersion` 为 `v1.10.5 (2026-06-21 12:32)`。
- [x] 应用清单版本同步为 `1.10.5.0`。

## v1.10.6 托盘菜单失焦关闭验证

- [x] 托盘菜单调用 `TrackPopupMenu` 前显式执行 `SetForegroundWindow`。
- [x] 保留 `TPM_RETURNCMD | TPM_NONOTIFY` 命令返回模式和菜单关闭后的 `WM_NULL`。
- [x] 独立托盘线程、功耗子菜单、设置和退出命令逻辑未改。
- [ ] 实机右键打开托盘菜单后点击桌面空白处，确认菜单立即消失。
- [ ] 实机展开“功耗显示”子菜单后点击菜单外部，确认父子菜单均立即消失。

## v1.10.6 版本标识验证

- [x] 程序内版本标识为 `v1.10.6 (2026-06-21 13:04)`。
- [x] Windows `FileVersion` 为 `1.10.6.0`。
- [x] Windows `ProductVersion` 为 `v1.10.6 (2026-06-21 13:04)`。
- [x] 应用清单版本同步为 `1.10.6.0`。

## v1.10.7 仅桌面显示验证

- [x] 新增 `[Layout] desktopOnlyMode`，旧配置缺少该键时默认关闭。
- [x] 全屏检测忽略桌面、任务栏、隐藏窗口和最小化窗口。
- [x] 前台窗口覆盖其所在显示器时临时隐藏 Overlay，不修改用户手动显示状态。
- [x] 退出全屏后按原手动显示状态恢复。
- [x] 打开设置面板时不执行自动隐藏。
- [x] 检测周期为 200ms，隐藏状态下仍持续检测恢复条件。
- [x] 游戏加加 `drawSeg()`、横向指标顺序和渲染样式未修改。
- [ ] 实机开启开关后进入浏览器 F11 全屏，确认 Overlay 在约 200ms 内隐藏。
- [ ] 退出浏览器 F11 全屏，确认 Overlay 自动恢复。
- [ ] 进入无边框全屏游戏，确认 Overlay 自动隐藏。
- [ ] 手动隐藏 Overlay 后进入并退出全屏，确认 Overlay 不会自行显示。
- [ ] 多显示器环境下，在副屏全屏应用并切换前台窗口，确认按前台应用所在屏幕判断。

## v1.10.7 版本标识验证

- [x] 程序内版本标识为 `v1.10.7 (2026-06-22 17:41)`。
- [x] Windows `FileVersion` 为 `1.10.7.0`。
- [x] Windows `ProductVersion` 为 `v1.10.7 (2026-06-22 17:41)`。
- [x] 应用清单版本同步为 `1.10.7.0`。

## v1.10.8 最大化检测修正

- [x] 普通 Windows 最大化状态通过 `IsZoomed` 检测。
- [x] 覆盖显示器工作区 `rcWork` 的前台窗口会触发自动隐藏。
- [x] 覆盖完整显示器 `rcMonitor` 的全屏窗口仍会触发自动隐藏。
- [x] 桌面、任务栏、隐藏窗口和最小化窗口继续被排除。
- [ ] Edge 普通最大化后 Overlay 在约 200ms 内隐藏，恢复窗口后自动显示。
- [ ] 资源管理器普通最大化后行为与 Edge 一致。
- [ ] 浏览器 F11、视频全屏和无边框全屏游戏继续正常隐藏。

## v1.10.8 版本标识验证

- [x] 程序内版本标识为 `v1.10.8 (2026-06-22 17:49)`。
- [x] Windows `FileVersion` 为 `1.10.8.0`。
- [x] Windows `ProductVersion` 为 `v1.10.8 (2026-06-22 17:49)`。
- [x] 应用清单版本同步为 `1.10.8.0`。

## v1.10.10 桌面显示独立设置项验证

- [x] 侧边栏新增“桌面显示”独立页面，页面编号为 `04`。
- [x] “控制与启动”“硬件信息”“提醒与功耗”页面编号顺延为 `05`、`06`、`07`。
- [x] “仅桌面显示”开关从“控制与启动”页迁移到“桌面显示”页。
- [x] 配置仍使用 `[Layout] desktopOnlyMode`，旧配置状态保持兼容。
- [x] 页面显示未启用、桌面显示中、前台应用占满屏幕时临时隐藏三种状态。
- [x] 最大化、工作区覆盖、全屏检测及手动显示状态分离逻辑未修改。
- [x] 游戏加加 `drawSeg()`、横向指标顺序、功耗项接入和 Overlay 样式未修改。
- [ ] 实机打开“桌面显示”页，切换开关并重启，确认状态持久化。
- [ ] Edge 最大化和恢复后，确认 Overlay 继续按原逻辑隐藏与恢复。

## v1.10.10 版本标识验证

- [x] 程序内版本标识为 `v1.10.10 (2026-06-22 18:25)`。
- [x] Windows `FileVersion` 为 `1.10.10.0`。
- [x] Windows `ProductVersion` 为 `v1.10.10 (2026-06-22 18:25)`。
- [x] 应用清单版本同步为 `1.10.10.0`。

## v1.10.11 游戏优先显示修正

- [x] 前台 PID 更新移到自动隐藏之前，Overlay 隐藏后仍会持续识别前台程序。
- [x] ETW 帧数据在自动隐藏期间继续采集，确认游戏后可以自动恢复显示。
- [x] 游戏安装路径和 `-Win64-Shipping` / `-Win32-Shipping` 等特征可直接确认游戏。
- [x] 未知全屏程序先保持显示并等待渲染证据，不会在切入游戏时立即隐藏。
- [x] 浏览器、办公、聊天、游戏平台启动器和媒体程序使用明确的普通应用判定。
- [x] 前台进程持续产生有效帧 600ms 后确认为游戏，短暂桌面合成帧不会立即触发。
- [x] 前台目标清空时同步清空旧 FPS 和进程名，避免桌面显示上一程序的陈旧状态。
- [x] `FeatureContext::isInGame` 只使用确认后的前台游戏状态。
- [x] 桌面显示页可反馈识别中、游戏保持显示和普通应用临时隐藏状态。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] 游戏加加 `drawSeg()`、横向指标顺序、功耗项接入和 Overlay 样式未修改。
- [ ] 实机最大化 Edge，确认约 500ms 后 Overlay 临时隐藏。
- [ ] 实机进入无边框或独占全屏游戏，确认 Overlay 始终保持或在识别后恢复显示。
- [ ] 从普通应用全屏直接切换到游戏，确认无需手动操作即可恢复。
- [ ] 使用不在常见游戏平台目录中的独立游戏，确认实时帧证据可以正确识别。

## v1.10.11 版本标识验证

- [x] 程序内版本标识为 `v1.10.11 (2026-06-22 21:06)`。
- [x] Windows `FileVersion` 为 `1.10.11.0`。
- [x] Windows `ProductVersion` 为 `v1.10.11 (2026-06-22 21:06)`。
- [x] 应用清单版本同步为 `1.10.11.0`。

## v1.10.12 界面层级与托盘开关

- [x] 状态卡片高度由字体行高、上下内边距和行间距动态计算。
- [x] 高 DPI 下两行状态文字不再压住卡片底边或下一行卡片。
- [x] 打开 Overlay 设置中心时调用 `HWND_NOTOPMOST`，设置窗口使用普通层级。
- [x] 设置中心关闭时使用不抢焦点的 `HWND_TOPMOST` 恢复 Overlay 原行为。
- [x] 托盘菜单新增带勾选状态的“仅桌面显示”快捷项。
- [x] 托盘开关通过主窗口消息修改配置，避免托盘线程直接写配置。
- [x] 切换后立即保存 `[Layout] desktopOnlyMode`，设置页与托盘状态同步。
- [x] QA x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] 游戏加加绘制区及功能模块未修改。
- [ ] 实机在 125%、150%、175% 缩放下确认四个状态卡片无文字重叠。
- [ ] 打开设置中心后切换到其他应用，确认设置中心不会保持在最前面。
- [ ] 关闭设置中心后确认 Overlay 在游戏中恢复置顶。
- [ ] 托盘切换“仅桌面显示”后重新打开菜单，确认勾选状态和设置页一致。

## v1.10.12 版本标识验证

- [x] 程序内版本标识为 `v1.10.12 (2026-06-22 21:19)`。
- [x] Windows `FileVersion` 为 `1.10.12.0`。
- [x] Windows `ProductVersion` 为 `v1.10.12 (2026-06-22 21:19)`。
- [x] 应用清单版本同步为 `1.10.12.0`。

## v1.10.13 G815LR 插座功耗校准

- [x] 录入 15 组软件估算与插座电力监测仪配对数据。
- [x] 原始估算对全部样本的平均绝对误差约为 `31.1W`。
- [x] `240W → 208W` 与相邻 `220W → 250W` 不满足同一单调稳态关系，按负载切换时间错位样本降权。
- [x] v1.10.13 使用其余 14 组数据拟合 `0.9277145 × 软件估算 + 43.236W`；该历史公式已由 v1.10.18 新实测公式替代。
- [x] 稳定样本校准后平均绝对误差约为 `3.0W`。
- [x] `78W` 校准为约 `115.6W`，覆盖低负载实测 `115–116W`。
- [x] `220W` 校准为约 `247.3W`，覆盖高负载实测 `247–250W`。
- [x] 校准仅作用于 G815LR 插电融合估算，不修改真实传感器、真实输入功率和电池放电来源。
- [x] 动态偏移校准改为以插座校准结果为基准学习残差。
- [x] 来源文字和估算构成显示“G815LR 插座实测校准”及公式。
- [x] 不增加固定功耗上限。
- [x] QA x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [ ] 使用电力监测仪复测 `80W`、`150W`、`220W` 三档稳定负载，各保持至少 30 秒并对齐时间。
- [ ] 游戏加载、场景切换和退出阶段分别记录软件值与电力表值，确认瞬时样本不会被当作稳态校准依据。

## v1.10.13 版本标识验证

- [x] 程序内版本标识为 `v1.10.13 (2026-06-23 14:08)`。
- [x] Windows `FileVersion` 为 `1.10.13.0`。
- [x] Windows `ProductVersion` 为 `v1.10.13 (2026-06-23 14:08)`。
- [x] 应用清单版本同步为 `1.10.13.0`。

## v1.10.14 实测对比记录器

- [x] “提醒与功耗”页新增开始、停止和打开目录操作。
- [x] 每次开始记录生成独立会话编号与 CSV 文件。
- [x] 记录目录位于运行程序旁的 `功耗实测对比记录`。
- [x] CSV 使用 UTF-8 BOM 并包含固定字段表头。
- [x] 采样周期为 250ms，约每秒四条样本。
- [x] 记录整机估算、来源、置信度、预计误差及 CPU/GPU/电池等对比字段。
- [x] 设置页显示记录时长、样本数、记录编号和当前整机估算值。
- [x] 每四个样本刷新一次文件，停止记录和程序退出时强制刷新关闭。
- [x] CSV 写入失败时自动停止，并在设置页显示错误。
- [x] QA x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] 实机记录超过 60 秒：`power_comparison_20260623-142811.csv` 共 511 条，持续 127.718 秒。
- [ ] 记录过程中结束程序，确认 CSV 尾部完整且可正常打开。
- [ ] 手机先同时拍摄记录编号与电力表，再拍电力表 30 秒，验证视频和 CSV 可对齐。

## v1.10.14 版本标识验证

- [x] 程序内版本标识为 `v1.10.14 (2026-06-23 14:13)`。
- [x] Windows `FileVersion` 为 `1.10.14.0`。
- [x] Windows `ProductVersion` 为 `v1.10.14 (2026-06-23 14:13)`。
- [x] 应用清单版本同步为 `1.10.14.0`。

## v1.10.15 CSV Unicode 路径修正

- [x] 确认 v1.10.14 在中文发布路径下创建了乱码目录。
- [x] 确认路径分隔符被编码破坏后，CSV 实际落在发布目录根部。
- [x] 程序路径改为 `GetModuleFileNameW` 获取。
- [x] 目录和文件拼接改为 `std::filesystem::path`。
- [x] 目录创建和检查使用 Unicode 路径及 `std::error_code`。
- [x] `std::ofstream` 直接使用 `std::filesystem::path` 打开 CSV。
- [x] “打开记录目录”改为 `ShellExecuteW`。
- [x] 记录目录固定为 `PowerComparisonRecords`。
- [x] 设置页路径通过 UTF-16 到 UTF-8 转换显示。
- [x] CSV 表头写入后立即检查文件流状态。
- [x] QA x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] 实机开始记录，确认 CSV 位于 `PowerComparisonRecords` 内。
- [x] 停止记录后确认 CSV 为完整 UTF-8 BOM 表格，可正常解析 511 条数据。

## v1.10.15 版本标识验证

- [x] 程序内版本标识为 `v1.10.15 (2026-06-23 14:22)`。
- [x] Windows `FileVersion` 为 `1.10.15.0`。
- [x] Windows `ProductVersion` 为 `v1.10.15 (2026-06-23 14:22)`。
- [x] 应用清单版本同步为 `1.10.15.0`。

## v1.10.16 实测记录刷新与可拟合字段

- [x] 核对 CSV 会话编号为 `20260623-142811`，开始时间为 `2026-06-23 14:28:11.580`。
- [x] CSV 持续 127.718 秒，视频持续 128.453 秒，时长差约 0.735 秒。
- [x] CSV 的 CPU Package 全程为 `60.139W`，独显全程为 `13.886W`，确认传感器缓存被冻结。
- [x] `system_power_w` 仅在 `130.693W–130.731W` 间变化，无法解释视频中的真实负载波动。
- [x] 视频每 4 秒抽样观察到电力表约在 `127.6W–160.3W` 间变化。
- [x] 未把该批时间未可靠配对的异常点加入校准拟合，原线性公式保持不变。
- [x] 设置中心打开且实测记录开启时，不再暂停 LHWM、外部功耗和 Windows 功耗计数器采集。
- [ ] 实机结果表明该实现仍被同步传感器调用阻塞，实际平均间隔约 2049ms；由 v1.10.17 继续修复。
- [x] 记录开始后的首轮强制刷新 CPU/GPU 采集时间点。
- [x] CSV 新增 `raw_system_power_w`、`fusion_internal_w`、`fusion_outlet_calibrated_w`。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [ ] Windows 界面自动检查组件缺少内部模块，待组件恢复后抓取 QA 窗口并复核七页布局。
- [ ] 使用 v1.10.16 再录制一组同时包含记录编号/开始画面与电力表的视频，确认 CPU/GPU 和三种功耗字段持续变化。

## v1.10.16 版本标识验证

- [x] 程序内版本标识为 `v1.10.16 (2026-06-23 14:35)`。
- [x] Windows `FileVersion` 为 `1.10.16.0`。
- [x] Windows `ProductVersion` 为 `v1.10.16 (2026-06-23 14:35)`。
- [x] 应用清单版本同步为 `1.10.16.0`。

## v1.10.17 250ms 非阻塞记录修复

- [x] 分析 `power_comparison_20260623-144638.csv`：90.125 秒共 44 条，平均间隔 2049.419ms。
- [x] 确认 CPU Package、独显、原始功耗和最终功耗均真实变化，数值冻结问题已经解决。
- [x] 确认 v1.10.16 的失败原因是主线程同步执行整套 LHWM/ASUS WMI 等耗时采集。
- [x] 记录期间不再在主线程调用整套 `PollLHWMStats`、外部功耗计数器和频率采集。
- [x] 核心功耗传感器改为后台快速采集，且同一时刻最多存在一个采集任务。
- [x] 后台结果以完整快照形式发布，主线程只应用已完成的快照。
- [x] CSV 新增 `sensor_sample_sequence` 和 `sensor_sample_age_ms`。
- [x] 停止记录后恢复原有完整传感器采集行为。
- [x] 程序退出时等待正在运行的后台采集任务结束。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [ ] 实机记录 60 秒，确认约生成 240 条样本，平均间隔接近 250ms。
- [ ] 检查 `sensor_sample_sequence` 和 `sensor_sample_age_ms`，确认慢传感器产生的重复快照可被识别。
- [ ] 配合电力表视频复测稳定负载与场景切换。

## v1.10.17 版本标识验证

- [x] 程序内版本标识为 `v1.10.17 (2026-06-23 15:56)`。
- [x] Windows `FileVersion` 为 `1.10.17.0`。
- [x] Windows `ProductVersion` 为 `v1.10.17 (2026-06-23 15:56)`。
- [x] 应用清单版本同步为 `1.10.17.0`。

## v1.10.18 视频对齐与新校准

- [x] CSV 会话编号为 `20260623-161055`，共 713 条，持续 178.25 秒。
- [x] CSV 间隔最小 250ms、最大 266ms，全部满足连续时间轴要求。
- [x] 视频持续 177.656 秒，与 CSV 总长度差约 0.59 秒。
- [x] 排除新会话开始前沿用的 5 条陈旧样本，不参与分析。
- [x] 通过负载爬升交叉对齐，最佳传感器补偿约为 1.5 秒。
- [x] 低负载稳态区间选取视频约 16–54 秒。
- [x] 高负载稳态区间选取视频约 76–168 秒。
- [x] 排除 56–74 秒加载爬升、场景切换和结束下降瞬态。
- [x] 旧公式低负载平均偏差约 `+10.5W`，高负载平均偏差约 `-1.4W`。
- [x] 新公式为 `1.0218875 × 原融合估算 + 25.8991W`。
- [x] 新公式低负载 MAE 约 `4.4W`，高负载 MAE 约 `5.2W`，总体约 `4.9W`。
- [x] 当前数据选择新直线，不增加缺乏证据的分段曲线。
- [x] 每次开始记录时重置后台传感器样本时间戳和序号。
- [x] 首个新传感器快照完成前，CSV 不写入陈旧估算及 CPU/GPU 数值。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [ ] 使用 v1.10.18 复测低、中、高三个稳定负载区间。

## v1.10.18 版本标识验证

- [x] 程序内版本标识为 `v1.10.18 (2026-06-23 16:26)`。
- [x] Windows `FileVersion` 为 `1.10.18.0`。
- [x] Windows `ProductVersion` 为 `v1.10.18 (2026-06-23 16:26)`。
- [x] 应用清单版本同步为 `1.10.18.0`。

## v1.10.25 窗口化全屏显示路径修复

- [x] 修改前归档 v1.10.24 到 `旧版本归档\2026-06-29_2351_v1.10.24_窗口化全屏显示修复前`。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] Windows `FileVersion` 为 `1.10.25.0`。
- [x] Windows `ProductVersion` 为 `v1.10.25 (2026-06-29 23:56)`。
- [x] 应用清单版本同步为 `1.10.25.0`。
- [x] 当前发布目录已同步 `overlay.exe` 和 `overlay_v1.10.25_20260629-2356.exe`。
- [x] 静态检查确认游戏显示状态下 Overlay 宿主窗口使用游戏显示器 `rcMonitor`，桌面状态回到工作区。
- [x] 静态检查确认已识别游戏目标会重申 `HWND_TOPMOST`，普通桌面应用全屏/最大化仍会清掉游戏显示状态。
- [ ] 用户实机验证三角洲行动窗口化全屏/无边框全屏是否显示 Overlay。
- [ ] 用户实机验证普通应用全屏/最大化仍不监测并隐藏。
- [ ] 若日志显示 `gameDisplay=1` 且 `Overlay host updated: gameMonitor=1`，但画面仍完全不可见，应按外部 Win32 Overlay 被游戏/ACE 层级压制处理，下一步评估 Xbox Game Bar Widget 等非注入显示通道。
<!-- 2026-06-28 v1.10.20 QA: Release and FPSOVERLAY_UI_QA builds passed. Verified release config points to NVIDIA selectedGpu=1 and gpuCoreFreqPath=/gpu-nvidia/0/clock/0. Formal release app was not launched. -->
<!-- 2026-06-28 v1.10.21 QA: Release build passed; FPSOVERLAY_UI_QA build passed. Verified current release contains overlay.exe and overlay_v1.10.21_20260628-1925.exe. Formal release app was not launched. -->
<!-- 2026-06-29 v1.10.22 QA: Release and FPSOVERLAY_UI_QA builds passed. Static log review showed prior windowed-fullscreen sessions flipping target PID to launcher/helper apps; new code excludes known desktop helpers from target selection and uses strong-game ETW fallback. Formal release app was not launched. -->
<!-- 2026-06-29 v1.10.23 QA: Release and FPSOVERLAY_UI_QA builds passed. Static log review confirmed DeltaForceClient-Win64-Shipping.exe was detected but v1.10.22 cleared the target after window-state jitter; v1.10.23 keeps strong ETW game target active. Formal release app was not launched by Codex; existing elevated overlay process prevented replacing overlay.exe until user exits it. -->
<!-- 2026-06-29 v1.10.24 QA: Release and FPSOVERLAY_UI_QA builds passed. Static log review of v1.10.23 showed target=46464 was retained at 23:34:32 but cleared at 23:34:39 after protected-process checks. v1.10.24 treats OpenProcess ERROR_ACCESS_DENIED as alive and falls back to Toolhelp snapshots for normal PID-exit detection. Published overlay.exe and overlay_v1.10.24_20260629-2339.exe were synchronized; formal release app was not launched by Codex. -->
<!-- 2026-06-29 v1.10.25 QA: Release and FPSOVERLAY_UI_QA builds passed. Static review verifies active strong game targets drive a game overlay display state, protected games can match by exe name without full path access, and visible game state updates the transparent host window to the game monitor rcMonitor with periodic HWND_TOPMOST reassertion. Published overlay.exe and overlay_v1.10.25_20260629-2356.exe were synchronized; formal release app was not launched by Codex. -->

## v1.10.26 游戏 Owned Popup 显示路径

- [x] 修改前归档 v1.10.25 到 `旧版本归档\2026-06-30_1305_v1.10.25_游戏OwnedPopup显示修复前`。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] Windows `FileVersion` 为 `1.10.26.0`。
- [x] Windows `ProductVersion` 为 `v1.10.26 (2026-06-30 13:07)`。
- [x] 应用清单版本同步为 `1.10.26.0`。
- [x] 当前发布目录已同步 `overlay.exe` 和 `overlay_v1.10.26_20260630-1307.exe`。
- [x] 静态检查确认游戏态会查找目标进程最大可见顶层窗口并设置为 Overlay popup owner。
- [x] 静态检查确认普通桌面应用全屏/最大化、离开游戏目标和打开实时设置时会解除 owner 绑定。
- [x] 静态检查确认游戏态 `HWND_TOPMOST` 重申频率提高到可见游戏帧级别，桌面态仍保持低频。
- [ ] 用户实机验证三角洲行动窗口化全屏/无边框全屏是否显示 Overlay。
- [ ] 用户实机验证普通应用全屏/最大化仍不监测并隐藏。
- [ ] 若日志出现 `Overlay owner updated: owner=... gameMonitor=1` 且 `Overlay host updated: gameMonitor=1 ... owner=...`，但画面仍完全不可见，应按游戏/ACE 压制外部透明 Win32 Overlay 处理，继续评估 Xbox Game Bar Widget 等非注入显示通道。
<!-- 2026-06-30 v1.10.26 QA: Release and FPSOVERLAY_UI_QA builds passed. Added owned-popup path for confirmed game targets, per-frame topmost reassertion in visible game state, and owner detach on desktop fullscreen hiding/settings. Published overlay.exe and overlay_v1.10.26_20260630-1307.exe were synchronized; formal release app was not launched by Codex. -->

## v1.10.28 休眠唤醒窗口恢复

- [x] 修改前归档 v1.10.26 到 `旧版本归档\2026-07-09_1954_v1.10.26_休眠唤醒窗口修复前`。
- [x] 完整遍历发布日志，确认旧版累计出现 `452747` 条 `Overlay owner update failed`。
- [x] 日志确认外部 owner 成功绑定后，owner 窗口消失会紧接着出现 `err=1400`，说明 Overlay 主窗口被连带销毁。
- [x] 停用跨进程 owner 绑定，保留游戏显示器 `rcMonitor` 和 `HWND_TOPMOST` 路径。
- [x] 增加 `WM_POWERBROADCAST` 休眠前清理及唤醒后窗口样式恢复。
- [x] 增加 Overlay 主窗口意外销毁后的 DirectX/ImGui 宿主重建。
- [x] 增加托盘图标在电源恢复和 `TaskbarCreated` 后重新发布。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] QA 合成发送休眠与自动唤醒消息后，Overlay 主窗口和托盘窗口均继续存活。
- [x] QA 唤醒后窗口样式确认：`ToolWindow=true`、`AppWindow=false`、`NoActivate=true`、`owner=null`。
- [x] QA 在手动隐藏 Overlay 后合成休眠/唤醒，唤醒后仍保持隐藏，没有覆盖用户显示/隐藏意图。
- [x] QA 通过托盘退出命令正常结束，无残留 QA 进程。
- [x] Windows `FileVersion` 为 `1.10.28.0`。
- [x] Windows `ProductVersion` 为 `v1.10.28 (2026-07-09 19:57)`。
- [x] 应用清单版本同步为 `1.10.28.0`。
- [ ] 用户实机执行一次睡眠或休眠后唤醒，确认任务栏不出现不可点击的 FPS Overlay 图标。
- [ ] 用户实机确认唤醒后托盘菜单、设置和 Overlay 显示均可正常使用。
- [ ] 用户实机复测三角洲行动窗口化全屏/无边框全屏显示。
- [ ] 用户实机复测普通应用全屏/最大化仍按“仅桌面显示”规则隐藏。

## v1.10.29 游戏目标与低 FPS 计时修复

- [x] 修改前归档 v1.10.28 到 `旧版本归档\2026-07-10_0916_v1.10.28_游戏识别与低帧提醒修复前`。
- [x] 发布程序 v1.10.28 实机日志确认 `wallpaper64.exe` 被选为 ETW 游戏目标，并将 Overlay 宿主切换到完整显示器。
- [x] 静态检查确认此前“最近游戏”刷新会在活动游戏位于后台时写入前台桌面进程 PID。
- [x] 静态检查确认旧低 FPS 提醒按游戏帧时间累加，但在 Overlay 刷新循环中执行，持续时间与真实秒数不一致。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过；输出文件名由 `src/version.h` 自动生成。
- [x] QA 实机 ETW 会话确认：Wallpaper Engine 和 ChatGPT/Codex 都未成为目标，`gameMonitor=0`、无 owner 更新失败。
- [x] 低 FPS 提醒改为 `GetTickCount64` 实际经过时间计时，并在超过一秒的暂停后重置。
- [x] Windows `FileVersion` 为 `1.10.29.0`。
- [x] Windows `ProductVersion` 为 `v1.10.29 (2026-07-10 09:22)`。
- [x] 应用清单版本同步为 `1.10.29.0`。
- [ ] 用户实机启动游戏后确认真实游戏仍能被识别并显示 FPS。
- [ ] 用户启用低 FPS 提醒后，以固定阈值验证提醒在设定秒数附近触发。

## v1.10.30 休眠唤醒 NVIDIA 传感器崩溃修复

- [x] 修改前归档 v1.10.29 到 `旧版本归档\2026-07-10_2039_v1.10.29_休眠唤醒NVML崩溃修复前`，保留正式程序、源码包、配置、日志和最新诊断。
- [x] Windows 事件查看器确认 v1.10.29 的 `overlay.exe` 在 `nvml.dll` 内以 `0xc0000005` 访问冲突退出；故障时间为 `2026-07-10 18:13:42`。
- [x] 静态检查确认旧代码允许后台 LHWM 快照线程与主线程时钟/设置读取并发调用 NVIDIA 传感器库，且休眠唤醒时没有传感器读取冷却期。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过，发布 `overlay.exe` 的 Windows `FileVersion` 为 `1.10.30.0`。
- [x] `FPSOVERLAY_UI_QA` x64 资源编译、C++ 编译、链接和 LTCG 通过；设置诊断进程成功启动并完成五秒 UI 冒烟检查。
- [x] 静态检查确认除串行入口外不存在直接 `LHWM::GetSensorValue` 调用；发布包包含 `v1.10.30` 文档、源代码和 LHWM 运行库。
- [ ] 用户实机让程序运行后执行一次睡眠或休眠，并在唤醒后至少等待 20 秒；确认进程仍存在、托盘可点击、设置可打开。
- [x] v1.10.30 实机日志依次出现 `LibreHardwareMonitor polling paused for power suspend`、`delayed 15000 ms after power resume` 和 `polling resumed after power recovery`。
- [x] v1.10.30 在 `2026-07-10 21:36` 休眠并于 `2026-07-11 13:03` 唤醒后继续刷新功耗与传感器数据，Windows 没有新增 v1.10.30 `overlay.exe` 崩溃事件。
- [ ] 用户实机确认 Overlay 的游戏加加横向布局、指标顺序和“仅桌面显示”行为未变化。
- [ ] 用户实机确认开启“随 Windows 登录自动启动”后，计划任务 `FPS Overlay` 的实际程序路径为当前发布目录 `overlay.exe`，而不是旧版本归档。

## v1.10.31 代码审查问题修复与自审

- [x] 修改前归档 v1.10.30 到 `旧版本归档\2026-07-11_1337_v1.10.30_代码审查问题修复前`，保留正式程序、源码包、配置、日志和诊断文件。
- [x] LHWM 初始化、普通快照和功耗对比线程均为可等待线程；退出流程在释放 WMI 前逐一 `join`，不存在传感器 `detach()` 生命周期遗漏。
- [x] 所有传感器线程在自身线程执行 `CoInitializeEx(COINIT_MULTITHREADED)` 并配对 `CoUninitialize`。
- [x] `GetSensorValue` 与传感器映射初始化增加窄范围原生异常边界；异常后设置 LHWM 隔离状态，不继续调用故障供应商库。
- [x] 休眠窗口消息不再阻塞等待 LHWM 互斥量；手动重扫由主循环排队，并遵守唤醒冷却和在途采样状态。
- [x] LHWM 路径、GPU 列表和频率选项的后台发布与 UI/诊断读取使用状态锁或原子发布顺序。
- [x] DX11 `Present`、`ResizeBuffers`、`GetBuffer` 和渲染目标创建均检查返回值；设备或宿主恢复失败进入重试，不再令主循环退出。
- [x] Windows 电池设备查询与功耗 CSV 刷新均从 Overlay 主线程移出，工作线程在 Feature 关闭时完整回收。
- [x] 游戏自动悬浮窗改为进入/离开游戏边沿触发，只恢复由该功能改变的显示状态。
- [x] 配置保存使用同目录临时文件和 `MOVEFILE_WRITE_THROUGH` 原子替换；日志达到 16 MiB 后保留 previous 文件。
- [x] 便携 Release/QA 构建启用 `/W4 /permissive- /Zi`，并生成私有 PDB；第三方缺失 PDB 警告被定向忽略。
- [x] 编译器和链接器 PDB 均定向到 `build` 子目录；源码根目录无 `vc140.pdb`，源码包与 v1.10.30 条目范围一致。
- [x] 最终 Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] 最终 `FPSOVERLAY_UI_QA` x64 编译无警告通过；按本次 QA 进程 PID 合成发送挂起与自动恢复消息，消息均返回，17 秒后进程存活且响应，并通过托盘退出命令正常结束。
- [x] QA 日志在恢复后先记录 15000ms 冷却，再记录 `polling resumed after power recovery`；本次运行没有 `Atomic config save failed`，最近一小时没有 Overlay 相关 WER/Application Error。
- [x] Windows `FileVersion` 为 `1.10.31.0`，`ProductVersion` 为 `v1.10.31 (2026-07-11 13:55)`，应用清单同步为 `1.10.31.0`。
- [x] 与 v1.10.30 归档源码逐行比较，游戏加加 `drawSeg` 及指标顺序所在绘制段 207 行完全一致；七页设置导航仍为 `01`–`07`。
- [ ] 用户实机复测一次休眠/唤醒、一次显卡驱动重置场景以及游戏加加横向布局。

## v1.10.32 平均 FPS、数据新鲜度与托盘重扫

- [x] 修改前归档 v1.10.31 到 `旧版本归档\2026-07-12_1245_v1.10.31_第一批实用功能前`。
- [x] 静态检查确认平均 FPS 最多每秒采样一次，只使用 60 个固定内存样本。
- [x] 静态检查确认目标 PID 变更或清空时平均 FPS 重置，低 FPS 提醒仍接收实时 FPS。
- [x] 静态检查确认 LHWM 快照成功后发布样本时间戳，超时阈值不低于 5 秒。
- [x] 静态检查确认托盘菜单包含“重新扫描传感器”，命令通过 `WM_APP_TRAY_COMMAND` 交给主线程。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译无警告通过；QA 进程启动 5 秒后存活且响应。
- [x] Windows `FileVersion` 为 `1.10.32.0`，`ProductVersion` 为 `v1.10.32 (2026-07-12 12:49)`，Release/QA manifest 均为 `1.10.32.0`。
- [x] 与 v1.10.31 归档比较游戏加加绘制块 236 行；仅 FPS 读取变为 `displayFps`，分段数量、指标顺序和绘制样式未变。
- [ ] 用户实机启动游戏，确认“使用最近 60 秒平均 FPS”开关开启后数值平滑变化。
- [ ] 用户实机切换游戏或退出游戏后重新进入，确认平均 FPS 不沿用上一个目标的数据。
- [ ] 休眠唤醒或暂停硬件采样超时后，确认设置状态轨显示“数据延迟”且不自动隐藏 Overlay 指标。
- [ ] 用户实机点击托盘“重新扫描传感器”，确认界面不卡顿、日志出现重扫请求和初始化结果。
- [ ] 用户实机确认游戏加加横向布局、指标顺序、分段样式和“仅桌面显示”行为未变。

## v1.10.33 游戏峰值、FPS 颜色阈值与电池状态

- [x] 修改前归档 v1.10.32 到 `旧版本归档\2026-07-12_1343_v1.10.32_第二批实用功能前`。
- [x] 静态检查确认游戏峰值只保留 CPU/GPU 占用、温度和功耗的最大值，没有文件 IO。
- [x] 静态检查确认目标 PID 变更、游戏结束或关闭功能会清零峰值。
- [x] 静态检查确认自定义 FPS 颜色默认关闭，阈值保持 `15 <= 红色上限 < 绿色起点 <= 240`。
- [x] 静态检查确认电池百分比来自 `GetSystemPowerStatus`，`255` 未知值和无电池状态不会当作有效电量。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译无警告通过；QA 进程启动 5 秒后存活且响应。
- [x] Windows `FileVersion` 为 `1.10.33.0`，`ProductVersion` 为 `v1.10.33 (2026-07-12 13:47)`，Release/QA manifest 均为 `1.10.33.0`。
- [x] 与 v1.10.32 归档比较游戏加加主绘制块；仅 FPS 颜色选择增加两行，原有指标顺序和 `drawSeg()` 样式未变。
- [ ] 用户实机进入游戏后确认 CPU/GPU 占用、温度和功耗峰值只增不减。
- [ ] 用户实机切换游戏或退出游戏，确认峰值清零。
- [ ] 开启自定义 FPS 颜色，分别使用低于、介于和高于阈值的 FPS 验证红/黄/绿颜色。
- [ ] 关闭自定义 FPS 颜色，确认各布局恢复 v1.10.32 的默认颜色规则。
- [ ] 在笔记本上开启“电池电量与供电状态”，确认插电、充电和电池供电文字正确。
- [ ] 关闭电池状态开关时，确认游戏加加分段数量、指标顺序和绘制样式与 v1.10.32 一致。

## v1.10.34 布局快捷键、诊断摘要与恢复通知

- [x] 修改前归档 v1.10.33 到 `旧版本归档\2026-07-12_1355_v1.10.33_第三批实用功能前`。
- [x] 静态检查确认布局快捷键只循环现有四种布局，不新增布局或改写指标顺序。
- [x] 静态检查确认诊断摘要只读取当前内存快照并写入 `CF_UNICODETEXT`，不包含文件 IO 或传感器调用。
- [x] 静态检查确认恢复状态不清除 `kLhwmResumeCooldownMs=15000`，只在新快照应用后标记恢复。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译无警告通过。
- [x] Windows `FileVersion` 为 `1.10.34.0`，`ProductVersion` 为 `v1.10.34 (2026-07-12 13:59)`，Release/QA manifest 均为 `1.10.34.0`。
- [x] QA 合成发送 `PBT_APMRESUMEAUTOMATIC` 成功，17 秒后进程存活且响应，日志保留 15000ms 冷却和恢复状态。
- [x] 与 v1.10.33 归档比较游戏加加主绘制块：均为 238 行，内容零差异。
- [ ] 用户实机按默认 `F9`，确认四种布局按顺序循环，且重启后保留最后的布局。
- [ ] 修改布局快捷键，确认 ESC 可取消录制且新快捷键生效。
- [ ] 在设置和托盘分别点击“复制诊断摘要”，确认剪贴板为简体中文且包含当前版本和目标状态。
- [ ] 实机休眠/唤醒后确认先出现“正在恢复监测”，并在新传感器快照后出现“监测已恢复”。
- [ ] 人为使传感器超过 45 秒无新快照，确认提示恢复超时且托盘重扫可重新进入恢复状态。
- [ ] 确认游戏加加布局、指标顺序、绘制样式和“仅桌面显示”行为与 v1.10.33 一致。

## v1.10.35 游戏目标、托盘恢复与诊断文本优化

- [x] 修改前归档 v1.10.34 到 `旧版本归档\2026-07-12_1823_v1.10.34_再次代码审查优化前`。
- [x] 静态检查确认未知前台进程不会直接写入 `g_targetPid`，目标只在最终稳定判定后统一发布。
- [x] 静态检查确认当前目标失去证据时最多保留 3 秒，新目标切换需要稳定 1.5 秒。
- [x] 静态检查确认普通应用全屏/最大化仍可立即阻止游戏目标兜底。
- [x] 静态检查确认托盘恢复先尝试修改，失败后按 1000/3000/8000ms 重试，并继续监听 `TaskbarCreated`。
- [x] 静态检查确认传感器诊断使用 Unicode 路径、UTF-8 BOM，并在写入前移除内嵌 NUL。
- [x] 静态检查确认 `WinHTTP`、旧上游仓库 URL 和启动更新检查代码已移除。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译无警告通过。
- [x] Windows 文件版本、产品版本和 Release/QA manifest 同步为 v1.10.35。
- [x] 与 v1.10.34 归档比较游戏加加主绘制块内容零差异，双方 SHA256 均为 `5BD6BB6A6901FEA9DB0AB16AA87DF6E18E012858F83765CA9907D94467DA8EC2`。
- [x] QA 合成休眠/唤醒后 4 个窗口保持存活和响应，托盘恢复成功日志仅 1 条，15 秒硬件冷却后恢复轮询。
- [ ] 用户实机验证《鸣潮》主进程不会再与 `KRSDKExternal.exe` / `KRWebView.exe` 反复抢目标。
- [ ] 用户实机休眠/唤醒后确认托盘图标存在且菜单可打开。
- [ ] 实机重扫传感器后确认新 `sensor-diagnostics.txt` 可作为普通 UTF-8 文本打开且不含 NUL。

## v1.10.36 运行稳定性与前台轮询优化

- [x] 修改前归档 v1.10.35 到 `旧版本归档\2026-07-14_2330_v1.10.35_代码优化前`。
- [x] 静态检查确认托盘恢复按 1000/3000/8000/15000/30000ms 退避，达到 30 秒后持续重试，不再进入永久耗尽状态。
- [x] 静态检查确认托盘窗口句柄通过原子变量跨线程发布，重新添加图标前构造完整 `NOTIFYICONDATAW`。
- [x] QA 同时启动两个实例：第二个实例在 5 秒内以代码 0 退出，第一个实例继续运行并通过现有退出命令干净结束。
- [x] 静态检查确认每轮前台识别只构造一个快照，游戏目标选择和桌面显示判定复用进程名、路径及全屏结果。
- [x] 静态检查确认诊断导出的显存路径与其他 LHWM 路径在同一锁内复制。
- [x] 静态检查确认配置保存不再占用 LHWM 状态锁，临时文件验证失败或原子替换失败时保留脏状态。
- [x] QA 正常退出后没有新增 `Atomic config save failed` 或 `Temporary config validation failed` 日志。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 无警告通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译无警告通过。
- [x] Windows `FileVersion` 为 `1.10.36.0`，`ProductVersion` 为 `v1.10.36 (2026-07-14 23:35)`，Release/QA manifest 均为 `1.10.36.0`。
- [x] 源码差异未触及游戏加加主绘制块、七个设置页面编号、指标顺序或绘制样式。
- [x] 2026-07-15 实机休眠唤醒后，自启动机制启动 v1.10.36，日志确认 LHWM 初始化成功。
- [x] 唤醒后进入《鸣潮》测试，日志确认游戏目标、Overlay 宿主和 FPS 数据恢复正常。
- [x] 已区分旧版本 v1.10.35 在 2026-07-14 23:02 的托盘重试耗尽记录，不将其计入 v1.10.36 结果。
- [ ] 用户实机休眠/唤醒后确认托盘最终恢复，日志不再出现 `Tray icon restore retries exhausted`。
- [ ] 在休眠前先运行同一份 v1.10.36 正式程序，再验证原进程是否保持存活以及托盘图标是否由持续重试恢复。
- [ ] 用户实机重启 Explorer 或等待 Shell 暂时无响应后，确认托盘可在后续退避周期自动恢复。
- [ ] 用户实机重复启动正式程序，确认只保留一个进程且已有实例打开设置。
- [ ] 用户实机测试游戏与普通最大化应用，确认 FPS 目标和“仅桌面显示”行为与 v1.10.35 一致。

## v1.10.37 WMI 与频率异步采集

- [x] 修改前归档 v1.10.36 到 `旧版本归档\2026-07-15_1906_v1.10.36_WMI与频率异步修复前`。
- [x] 静态检查确认主线程不再直接调用 `QueryCpuTemperature()`，WMI 工作线程在 WMI 释放前停止并等待退出。
- [x] WMI 枚举的 `Next` 等待上限为 500ms，返回无效值时不覆盖有效 LHWM CPU 温度。
- [x] 静态检查确认原 `PollClockSensors()` 主线程路径已移除，CPU/GPU LHWM 频率读取已并入异步硬件快照。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 通过。
- [x] `FPSOVERLAY_UI_QA` x64 编译通过，生成 `overlay_uiqa_v1.10.37.exe`。
- [x] Release/QA manifest 同步为 `1.10.37.0`，版本时间为 `v1.10.37 (2026-07-15 19:11)`。
- [x] 源码差异未触及游戏加加主绘制块、七个设置页面、指标顺序或绘制样式。
- [x] 本次未启动正式 `overlay.exe`。
- [ ] 用户实机验证 WMI 温度提供者迟缓或不可用时，Overlay 和设置窗口仍可响应。
- [ ] 用户实机确认 CPU/GPU 频率保持刷新，长时间游戏不出现因频率读取导致的周期性卡顿。
- [ ] 用户实机休眠/唤醒后确认 WMI 温度回退和 LHWM 频率快照能继续恢复。

## v1.10.38 游戏结束性能报告

- [x] 修改前归档 v1.10.37 到 `旧版本归档\2026-07-16_1439_v1.10.37_游戏性能报告前`，正式程序和源码包哈希与归档前一致。
- [x] QA 生命周期自检确认：目标稳定 2 秒后开始、短暂丢失不结束、PID 切换完成旧局并开始新候选、上一局报告在新局开始后仍保留。
- [x] QA 生命周期自检确认：关闭功能立即丢弃 `activeSession`，但不清空上一份已完成报告。
- [x] QA 阈值自检确认：短局不发出自动打开请求，有效样本时间跨度达到 30 秒时只发出一次可消费请求。
- [x] QA 数学自检使用 200 个 FPS 样本验证平均、最低、最高和最低 1% 平均值；1% Low 结果为 `1.5`，不是单个最低 FPS。
- [x] QA 数学自检确认无效温度样本不按 0 计入统计；两个有效温度 `50/70°C` 的平均、最低、最高和样本数分别为 `60/50/70/2`。
- [x] QA 数学自检确认整机功耗按梯形法积分，估算样本参与后报告标记为估算。
- [x] QA 后台持久化自检在中文路径写入 CSV，确认 UTF-8 BOM、安全临时文件提交和线程退出刷新后删除测试文件。
- [x] 静态检查确认报告 Feature 位于 `LaptopPowerFeature` 之后，且没有主动调用 LHWM、WMI、ETW 或 PDH。
- [x] 静态检查确认 28,800 样本上限、功耗覆盖率提示、N/A 空状态和退出保存路径均存在。
- [x] 关闭自动打开后，完成会话仍会转移到 `lastCompletedSession`，可从“游戏报告”页面查看。
- [x] 源码差异未触及游戏加加 `drawSeg()`、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [x] `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译通过，自检进程持续运行并响应后通过 UI 线程正常退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.38.0`，`ProductVersion` 为 `v1.10.38 (2026-07-16 14:51)`。
- [x] 本次未启动正式发布目录中的 `overlay.exe`。
- [ ] 用户实机启动游戏并运行超过 30 秒后退出，确认自动打开完整报告并生成 `GameSessionReports` CSV。
- [ ] 用户实机短暂切换桌面超过 1 秒但少于 5 秒，确认不会提前结束会话。
- [ ] 用户实机从一个游戏切换到另一个游戏，确认旧局完成后新局重新稳定 2 秒开始。
- [ ] 用户实机让温度或功耗传感器暂时失效，确认页面和 CSV 显示 N/A 而不是 0。
- [ ] 用户实机关闭自动打开，确认游戏结束后不弹窗但“游戏报告”页面仍保留最近一局。
- [ ] 用户实机确认真实整机传感器显示“实际用电量”，G815LR 融合模型显示“估算用电量”和覆盖率。
- [ ] 用户实机在游戏进行中退出 FPS Overlay，确认退出清理阶段保存当前会话且不遗留 `.tmp` 文件。
- [ ] 用户实机进行长时间游戏，对比启用/关闭报告功能的 Overlay FPS 和帧时间，确认每秒缓存采样无可感知影响。

## v1.10.39 游戏报告实机问题修复

- [x] 修改前归档 v1.10.38 到 `旧版本归档\2026-07-16_1648_v1.10.38_实机报告修复前`，归档包含三份用户实测 CSV。
- [x] 检查三份 CSV 均带 UTF-8 BOM，真实《鸣潮》会话共 4,293 条逐秒样本，CSV 写入和退出刷新正常。
- [x] 定位两份 `explorer.exe` 假会话；报告目标现在拒绝已知桌面进程、系统 Shell 和 FPSOverlay 自身。
- [x] 定位真实会话仅前 4 条 CPU 温度/功耗、GPU 占用/温度/功耗和显存有效：假报告自动打开设置中心后，旧逻辑暂停了异步硬件轮询。
- [x] 游戏报告处于候选或记录状态时保持原异步硬件轮询；没有在报告 Feature 内增加 LHWM、WMI、ETW 或 PDH 查询。
- [x] 估算整机功耗遇到过期硬件快照时按 N/A 处理，不计入梯形能耗积分或覆盖率。
- [x] 定位游戏内监控窗消失原因：假会话在真实游戏 PID 接管时自动打开报告，使同一窗口切换到设置中心。
- [x] PID 直接切换到另一游戏时不再自动打开旧报告，旧报告仍保留并按配置保存。
- [x] QA 自检覆盖：桌面目标排除、过期估算功耗排除、直接游戏切换不弹出旧报告。
- [x] `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译通过；运行 5 秒保持响应，自检通过并以代码 0 正常退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.39.0`，`ProductVersion` 为 `v1.10.39 (2026-07-16 16:51)`。
- [x] 源码差异未触及游戏加加 `drawSeg()`、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [x] 本次未启动 v1.10.39 正式发布程序。
- [ ] 用户复测桌面静置和打开 Steam，确认不再生成 `explorer.exe` 游戏报告。
- [ ] 用户保持设置中心打开后进入游戏，确认 Overlay 仍显示且 GPU/温度/功耗持续采样。
- [ ] 用户从一个游戏直接切换到另一个游戏，确认旧报告不会抢占新游戏 Overlay。
- [ ] 用户退出游戏且没有后续游戏目标，确认 5 秒后报告正常自动打开。

## v1.10.40 反作弊引导进程误识别修复

- [x] 修改前归档 v1.10.39 到 `旧版本归档\2026-07-16_1757_v1.10.39_GameGuard误识别修复前`，归档保留五份实测 CSV。
- [x] v1.10.39 实测没有新增 `explorer.exe` 报告，证明桌面进程排除生效。
- [x] 《绝地潜兵 2》报告包含 1,556 条样本；CPU/GPU/显存/整机功耗均有 1,555 条有效数据，仅一秒因缓存过期显示 N/A。
- [x] 功耗覆盖率为 99.9%，平均整机估算功耗 211.81W，25 分 59 秒估算用电量 0.091584kWh，积分数量级一致。
- [x] 游戏开始时没有旧报告自动打开记录；游戏目标清空后报告正常打开，未再次出现报告抢占新游戏 Overlay 的日志证据。
- [x] 定位 `GameGuard.des` 被误记为 6 秒、5 个有效样本的假会话。
- [x] GameGuard、GameMon、Easy Anti-Cheat、BattlEye 和受保护游戏引导程序已加入现有非游戏进程排除表。
- [x] QA 名称分类自检确认：带描述的 `GameGuard.des (...)` 和 EAC 被排除，`helldivers2.exe (...)` 保持可识别。
- [x] `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译通过；运行 5 秒保持响应，自检通过并以代码 0 正常退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.40.0`，`ProductVersion` 为 `v1.10.40 (2026-07-16 17:58)`。
- [x] 本次未启动 v1.10.40 正式程序；用户正常退出 v1.10.39 后，发布目录根部 `overlay.exe` 已替换并核对为 v1.10.40。
- [ ] 用户复测启动带 GameGuard/EAC/BattlEye 的游戏，确认只记录真实游戏进程。

## v1.10.41 游戏报告历史记录

- [x] 修改前已归档 v1.10.40 到 `旧版本归档\2026-07-16_1818_v1.10.40_历史记录功能前`，归档保留五份实测 CSV。
- [x] 历史索引最多保留最新 100 份 CSV，列表按修改时间降序展示游戏、进程、开始时间、时长和平均 FPS。
- [x] 静态检查确认目录扫描、CSV 摘要和完整会话解析只在后台线程执行；每帧页面只复制内存快照。
- [x] QA 持久化自检覆盖 UTF-8 BOM 写入、中文游戏/进程摘要读取、完整逐秒样本回读和线程退出刷新。
- [x] CSV 回读为每个指标独立恢复有效标记，N/A 不按 0 进入统计。
- [x] 新会话完成或用户切换选择时会递增加载序号，过期的历史加载结果不会覆盖当前报告。
- [x] `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译通过；运行 5 秒保持响应，自检通过并以代码 0 正常退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows 版本已升级为 `v1.10.41 (2026-07-16 18:29)`。
- [x] 本次未启动 v1.10.41 正式程序，未修改游戏加加、Steam、垂直或水平 Overlay 绘制逻辑。
- [ ] 用户在“游戏报告”页确认既有五份 CSV 按时间降序显示。
- [ ] 用户点击不同历史记录，确认摘要卡、硬件信息和十种曲线切换到对应会话。
- [ ] 用户完成新游戏会话后，确认本次报告优先显示，且新 CSV 自动加入历史列表。

## v1.10.42 设置中心与报告查看界面升级

- [x] 修改前已归档 v1.10.41 到 `旧版本归档\2026-07-16_1854_v1.10.41_整体界面升级前`。
- [x] 设置中心使用独立 Segoe UI Variable + 微软雅黑字体，默认 Overlay 字体保持原实现。
- [x] Windows 配置窗口深色标题栏、系统圆角、编号侧栏、页头、状态卡和通用功能卡均在 `FPSOVERLAY_UI_QA` 中实际渲染检查。
- [x] 使用五份真实历史 CSV 检查报告页：设置、历史选择、会话摘要和五项关键指标可同时进入首屏。
- [x] 历史选中行、记录总数、双栏会话/能耗摘要、紧凑覆盖率和文件路径悬停提示均正常显示。
- [x] 游戏报告空状态、后台读取状态和 N/A 逻辑未修改；没有新增每帧计算、传感器查询或文件 IO。
- [x] `SettingsUi` 样式颜色/变量及独立设置字体的 Push/Pop 栈保持配对。
- [x] 源码差异未触及游戏加加 `drawSeg()`、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [x] `FPSOVERLAY_UI_QA` v1.10.42 以 `/W4 /permissive- /Zi` 无警告编译通过，连续运行 5 秒保持响应并正常关闭。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.42.0`，`ProductVersion` 为 `v1.10.42 (2026-07-16 19:05)`。
- [x] 本次未启动 v1.10.42 正式发布程序。
- [ ] 用户在 100%、125% 和 150% Windows 缩放下检查八个设置页面，无文字裁切或控件重叠。
- [ ] 用户使用鼠标滚轮浏览长报告，确认曲线与硬件快照滚动顺畅。

## v1.10.43 游戏报告界面密度修正

- [x] 修改前已归档 v1.10.42 到 `旧版本归档\2026-07-16_1922_v1.10.42_报告界面密度修复前`。
- [x] 使用用户提供的 150% 高 DPI 实机照片定位历史选中态、摘要留白、覆盖率长条和指标卡裁切问题。
- [x] 使用相同五份真实历史 CSV 在 `FPSOVERLAY_UI_QA` 中复现并复查报告页。
- [x] 历史当前行已改为低饱和背景、左侧标记和“当前”文字，操作列不再显示被挤压的禁用按钮。
- [x] 会话摘要改为响应式键值表，功耗覆盖率长条已移除，记录文件与操作保持同一行。
- [x] 摘要标签与“打开文件夹”操作列按当前字体计算宽度，高 DPI 下不再依赖固定像素宽度。
- [x] FPS、CPU、GPU、内存和整机功耗卡片均在两行内显示；CPU/GPU 温度、1% Low 和功耗来源无裁切。
- [x] 源码差异仅位于游戏报告绘制和版本/文档，未修改游戏加加、Steam、垂直或水平 Overlay 绘制逻辑。
- [x] `FPSOVERLAY_UI_QA` v1.10.43 以 `/W4 /permissive- /Zi` 无警告编译通过，并完成真实 CSV 页面截图检查。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.43.0`，`ProductVersion` 为 `v1.10.43 (2026-07-16 19:26)`。
- [x] 本次未启动 v1.10.43 正式发布程序。
- [ ] 用户在正式 v1.10.43 中再次打开同一报告，确认实际屏幕观感与 QA 截图一致。

## v1.10.44 游戏报告高 DPI 遮挡修正

- [x] 修改前已归档 v1.10.43 到 `旧版本归档\2026-07-16_1950_v1.10.43_报告遮挡修复前`。
- [x] 确认历史表旧高度固定为 `174px`，在 150% 高 DPI 下只能完整显示约 2 条双行记录。
- [x] 历史表改为字体高度驱动，`FPSOVERLAY_UI_QA` 使用 5 份真实 CSV 确认首屏完整显示 4 条记录。
- [x] 开始时间、时长、平均 FPS 和操作列在高 DPI 下完整显示，无列文字重叠或按钮裁切。
- [x] 滚动到报告下半部确认：文件名与打开按钮无遮挡，五张指标卡按 4+1 排列且文字完整，曲线与硬件卡无覆盖。
- [x] 窄宽度逻辑使用实际文本宽度决定摘要列数、文件行布局、指标卡列数及卡片高度。
- [x] `FPSOVERLAY_UI_QA` v1.10.44 以 `/W4 /permissive- /Zi` 无警告编译通过，并完成真实 CSV 视觉检查。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.44.0`，`ProductVersion` 为 `v1.10.44 (2026-07-16 19:58)`。
- [x] 本次未启动 v1.10.44 正式发布程序。
- [x] 用户退出旧版管理员进程后，发布目录根部 `overlay.exe` 已同步并核对为 v1.10.44。

## v1.10.45 游戏加加风格设置中心升级

- [x] 修改前已归档 v1.10.44 到 `旧版本归档\2026-07-16_2019_v1.10.44_GamePP界面升级前`。
- [x] 参考游戏加加官网、官方硬件监控教程、官方性能报告页面、官方公开视频目录和公开程序截图，提炼窄侧栏、石墨底色、扁平分组、青色交互、琥珀关键数值和高信息密度规则。
- [x] `FPSOVERLAY_UI_QA` 逐页检查控制中心、监控项目、游戏内监控、桌面显示、控制与启动、硬件信息、提醒与功耗和游戏报告。
- [x] 使用发布目录中的 5 份真实 CSV 检查报告首屏、历史表、会话摘要、五项指标卡、完整曲线和硬件快照。
- [x] 历史表完整显示表头加 4 条双行记录；`1 小时 11 分钟 34 秒` 与平均 FPS 列之间无重叠。
- [x] FPS 阈值和电池辅助供电滑块改为上方标签，满宽控件右侧不再绘制被裁切的外部标签。
- [x] 报告五张指标卡在当前 QA 宽窗口中同排显示，1% Low、CPU/GPU 平均温度和功耗来源均在独立行完整显示。
- [x] 源码差异未触及 `drawSeg()`、Steam、垂直或水平 Overlay 绘制路径。
- [x] `FPSOVERLAY_UI_QA` v1.10.45 以 `/W4 /permissive- /Zi` 无警告编译通过，并完成多页面与滚动区视觉复核。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.45.0`，`ProductVersion` 为 `v1.10.45 (2026-07-16 20:35)`。
- [x] 本次只运行 `FPSOVERLAY_UI_QA`；Codex 未启动 v1.10.45 正式发布程序。

## v1.10.46 耗电量单位改为度

- [x] 修改前已归档 v1.10.45 到 `旧版本归档\2026-07-16_2215_v1.10.45_耗电量单位修改前`。
- [x] 复核最新实测 `20260716-214425_CrimsonDesert.exe.csv`：会话 28 分 40 秒，功耗覆盖率 99.7%，估算耗电量 0.103370 kWh，改单位后应为 0.103370 度。
- [x] QA 持久化自检确认新 CSV 包含“实际用电量(度)”，且不再写入“用电量(kWh)”。
- [x] `FPSOVERLAY_UI_QA` v1.10.46 以 `/W4 /permissive- /Zi` 无警告编译通过，使用最新实测报告确认页面显示 `0.103370 度`。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.46.0`，`ProductVersion` 为 `v1.10.46 (2026-07-16 22:15)`。
- [x] 旧 `(kWh)` CSV 仍可由逐秒功耗样本重算耗电量，历史查看不需要迁移。
- [x] 本次未修改能耗积分、会话采样、统计或 Overlay 绘制逻辑。
- [x] Codex 未启动 v1.10.46 正式发布程序。

## v1.10.47 对抗性审查修复

- [x] 修改前已归档 v1.10.46 到 `旧版本归档\2026-07-16_2255_v1.10.46_对抗性修复前`。
- [x] PawnIO 安装包使用随机受限目录、`CREATE_NEW`、写入刷盘和运行期句柄保持，旧的可预测 `%TEMP%` 写入实现已删除。
- [x] 静态检查确认未知 ETW 进程需要前台游戏窗口、无边框整屏和持续呈现才能入选，普通最大化应用不会走该兜底。
- [x] 历史报告读取设置 16 MiB 文件、64 KiB 行和 10,000 文件扫描上限，后台异常有顶层捕获。
- [x] QA 统计自检同时比较批量重算与全量在线累积的平均 FPS、1% Low 和梯形功耗积分。
- [x] QA 持久化自检覆盖 CSV 公式转义、中文回读、UTF-8 BOM 和同秒文件名冲突编号。
- [x] 电池 IOCTL 超时可取消，功耗 CSV 队列上限为 4096 行，所有新增后台线程创建点均捕获失败。
- [x] 配置临时文件在原子替换前检查写入结果、schema 和关键键；中文项目路径下使用 Unicode 文件 API。
- [x] `FPSOVERLAY_UI_QA` v1.10.47 以 `/W4 /permissive- /Zi` 无警告编译通过；最终构建运行 4 秒保持响应，内置自检通过并经 `WM_CLOSE` 以代码 0 正常退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion`、`ProductVersion` 和 Release/QA manifest 同步为 v1.10.47；Release 为 `requireAdministrator`，QA 为 `asInvoker`。
- [x] Windows ZIP 只包含 `overlay.exe`、`lhwm-wrapper.dll` 和 `LibreHardwareMonitorLib.dll`；源码 ZIP 包含 124 个 Git 跟踪文件，不包含构建产物、日志、配置和历史报告。
- [x] 与修改前归档比较，游戏加加主绘制块、指标顺序和绘制样式无修改。
- [x] 用户完成真实游戏与休眠唤醒复测：同一 v1.10.47 进程跨越约 12 小时 49 分钟休眠后继续写日志，托盘恢复、LHWM 延迟恢复和新鲜硬件快照均成功。
- [x] Codex 未启动 v1.10.47 正式发布程序。

## v1.10.48 ACE 辅助进程误记录修复

- [x] 修改前已归档 v1.10.47 到 `旧版本归档\2026-07-17_1340_v1.10.47_ACE辅助进程误记录修复前`。
- [x] 复核实测 `20260717-131210_ACE-Helper.exe.csv`：会话仅 5.219 秒、4 个样本、有效 FPS 样本为 0，确认属于反作弊辅助进程误记录。
- [x] 复核正式游戏 `20260717-131222_SilverStarGameWeGame.exe.csv`：20 分 57 秒、1254 个逐秒样本、功耗覆盖率 100.0%、估算耗电量 0.068968 度。
- [x] `ACE-Helper.exe` 已进入 `IsKnownDesktopProcess()` 排除表，FeatureContext 会将其标记为不允许启动游戏会话。
- [x] QA 启动断言覆盖 `ACE-Helper.exe`、GameGuard、EasyAntiCheat 和真实游戏名称的正反分类。
- [x] `FPSOVERLAY_UI_QA` v1.10.48 以 `/W4 /permissive- /Zi` 无警告编译通过；运行 4 秒保持响应，内置自检通过并以代码 0 退出。
- [x] Release x64 资源编译、C++ 编译、链接和 LTCG 以 `/W4 /permissive- /Zi` 无警告通过。
- [x] Windows `FileVersion` 为 `1.10.48.0`，`ProductVersion` 为 `v1.10.48 (2026-07-17 13:41)`。
- [x] 发布目录根部 `overlay.exe`、版本化 EXE 和 Windows ZIP 已同步；Codex 未启动正式发布程序。
- [x] 源码差异未触及会话统计、功耗积分、历史解析或任何 Overlay 绘制路径。

## v1.10.49 shadPS4 无边框全屏显示修复

- [x] 修改前已归档 v1.10.48 到 `旧版本归档\2026-07-22_1856_v1.10.48_shadPS4无边框Overlay修复前`。
- [x] 复核 2026-07-22 18:43、18:46 实测日志：`shadPS4.exe` 启动后先进入“no foreground game rendering detected”，后续 ETW 达到约 120 FPS 才锁定目标。
- [x] 复核报告 `20260722-184342_shadPS4.exe.csv` 和 `20260722-184649_shadPS4.exe.csv`，确认 FPS 采样与会话结束正常，故障不在 ETW 或报告 Feature。
- [x] 复核本机 shadPS4 配置为 `Fullscreen (Borderless)`、2560×1600 和 Vulkan `Immediate`，排除误用独占全屏配置。
- [x] QA 启动断言确认 `shadPS4.exe` 属于强游戏身份，GameGuard、ACE Helper 和 EasyAntiCheat 仍保持排除。
- [x] 静态检查确认 Overlay 宿主变化现包含 PID/HWND，新 Vulkan 窗口会执行一次 `HWND_NOTOPMOST` 到 `HWND_TOPMOST` 的不激活切换。
- [x] `SetWindowPos` 两个失败路径都记录目标 PID、HWND 和 `GetLastError()`，失败不导致程序崩溃。
- [x] Release x64 和 `FPSOVERLAY_UI_QA` v1.10.49 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 实际运行 4 秒保持响应，内置分类断言通过，并通过托盘退出命令以代码 0 结束。
- [ ] 用户使用 v1.10.49 重测 shadPS4 启动、Vulkan 无边框全屏和退出，确认 Overlay 从游戏启动阶段就保持在最上层。
- [ ] 用户同时复测普通游戏、普通应用最大化和休眠唤醒，确认无回归。
- [x] 本次没有启动 v1.10.49 正式 Release，没有修改任何 Overlay 指标顺序或绘制样式。

## v1.10.50 视频全屏与普通全屏区分

- [x] 修改前已归档 v1.10.49 到 旧版本归档\2026-08-01_视频全屏区分功能修复前_v1.10.49。
- [x] 配置默认关闭时保持 v1.10.49 的普通全屏隐藏行为。
- [ ] 开启“仅桌面显示”和“视频全屏时隐藏监测”，浏览器播放 YouTube、哔哩哔哩或其他视频并进入全屏，确认 Overlay 临时隐藏。
- [ ] 在同样设置下让普通应用进入全屏或最大化，确认 Overlay 保持显示。
- [ ] 游戏进入全屏时确认游戏识别优先，Overlay 不被视频判断隐藏。
- [ ] 关闭视频区分开关后重新测试，确认恢复原来的普通全屏隐藏规则。
- [ ] 测试静音视频、暂停视频和未提供音频会话的播放器；识别不确定时应保持显示，并可在诊断摘要看到音频会话快照状态。
- [x] VideoFullscreenDetector 仅在两个相关开关同时开启时启动；后台音频会话线程可被唤醒并在程序退出时加入结束。
- [x] Release x64 与 FPSOVERLAY_UI_QA v1.10.50 均以 /W4 /permissive- /Zi 无警告编译通过。
- [x] QA 启动断言通过；当前 QA 配置未自动启动 Overlay，进程由测试脚本超时结束，未启动正式 Release。

## v1.10.52 游戏结束独立报告窗口

- [x] 修改前已归档 v1.10.51 到 旧版本归档\2026-08-01_游戏报告独立窗口修复前_v1.10.51。
- [x] 结束会话的自动打开请求不再设置主设置页，也不再调用 QueueShowSettings()。
- [x] 独立窗口使用独立 Win32 HWND；关闭、打开文件和打开文件夹操作只作用于报告窗口。
- [x] 报告窗口包含游戏/PID/时长、六项核心指标、FPS 趋势、实际/估算用电量、功耗覆盖率和 CSV 路径。
- [x] 无功耗样本时显示 N/A；覆盖率低于 80% 时显示提示；估算用电量保留“估算”标识。
- [x] v1.10.52 Release 以 /W4 /permissive- /Zi 编译通过，未输出编译警告；产物版本为 1.10.52.0。
- [x] v1.10.52 FPSOVERLAY_UI_QA 以 /W4 /permissive- /Zi 编译通过，启动后保持响应 5 秒；内置自检通过，测试脚本随后停止 QA 进程。
- [x] 发布目录已同步 overlay.exe、版本化 EXE、两个运行库 DLL、Windows ZIP 和源码 ZIP；overlay.exe 与版本化 EXE SHA256 为 5466BD9A28AFA474C3196FFCDA0CDE36F585A422946876A716173023074CF14E。
- [x] Windows ZIP SHA256 为 0C2503558F61A023067788C3738B71F0DC6C8EA800821B88D40F6150B25F7D59；源码 ZIP 与当前版本源代码.zip 已重新生成并在交付时核对。
- [x] 正式 Release 未启动；仅运行 FPSOVERLAY_UI_QA。
- [ ] 使用 FPSOVERLAY_UI_QA 触发一份不少于 30 秒的模拟/实测会话，确认报告窗口出现时主 Overlay 和主设置窗口不被切换或关闭。
- [ ] 在独立窗口中点击关闭、打开记录文件夹和打开记录文件，确认主程序仍保持运行。
- [ ] 检查窗口缩放、最大化和高 DPI，确认会话信息、指标卡、FPS 趋势、详情和按钮没有遮挡。
- [ ] 确认游戏加加、Steam、垂直和水平 Overlay 的指标顺序与绘制样式无变化。
- [ ] 确认程序退出时独立窗口关闭，不残留孤立窗口或线程。

## v1.10.51 B 站视频全屏三态识别修复

- [ ] 开启“仅桌面显示”和“视频全屏时隐藏监测”，只打开 B 站客户端，确认 Overlay 保持显示。
- [ ] B 站播放窗口视频但不进入全屏，确认 Overlay 保持显示。
- [ ] B 站播放视频并进入全屏，确认 Overlay 隐藏，日志显示 `videoMode=1 videoPlaying=1 videoFullscreen=1`。
- [ ] 暂停视频或退出全屏，确认 Overlay 恢复显示。
- [ ] 测试 B 站静音视频；若没有活动音频会话，应保持显示并在日志中显示 `videoPlaying=0`。
- [ ] 测试浏览器视频、普通应用全屏和游戏全屏，确认原有行为不回归。
- [x] 音频会话改为保存活动 PID，并支持前台进程与音频子进程的进程树匹配。
- [x] 运行时记录视频检测开关变化，便于确认设置页修改是否实际生效。
- [x] Release x64 与 `FPSOVERLAY_UI_QA` v1.10.51 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 构建启动后保持响应 4 秒并正常结束；未启动正式 Release。

## v1.10.54 游戏结束独立总结窗口美化

- [x] 使用真实 `20260802-190606_Client-Win64-Shipping.exe.csv` 自动打开 QA 独立报告，平均 FPS、1% Low、温度、功耗、用电量、资源占用和硬件信息均有明确层级。
- [x] 175% Windows 缩放下检查默认 `1120×800` 逻辑尺寸，五项摘要、完整 FPS 曲线、右侧数据质量区和底部三个按钮均完整显示。
- [x] 175% Windows 缩放下将报告缩至最小 `1000×700` 逻辑尺寸，非关键硬件区自动省略，核心信息、记录路径和按钮无遮挡。
- [x] CPU 峰值 99°C 显示高温警示色，GPU 峰值 82.3°C 保持正常色，估算功耗使用琥珀色。
- [x] 历史 CSV 中 `估算用电量(度),0.027291` 正确显示为 `估算用电量 0.0273 度`，不再因有效功耗样本数未恢复而显示 `N/A`。
- [x] CSV 保存状态仍支持等待、成功、失败和关闭四态；只有成功保存后“打开记录文件”按钮可用。
- [x] QA 环境变量 `FPSOVERLAY_UI_QA_REPORT_PREVIEW=1` 可等待历史 CSV 后台加载完成并自动打开独立窗口；未定义时不自动打开。
- [x] 检查源码差异未修改 `drawSeg()` 和游戏加加、Steam、垂直、水平 Overlay 的指标顺序或样式。
- [x] v1.10.54 `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译；运行 5 秒保持响应，内置自检和独立报告预览通过，并由主窗口 `WM_CLOSE` 以代码 0 退出。
- [x] v1.10.54 Release 以 `/W4 /permissive- /Zi` 无警告编译；`FileVersion=1.10.54.0`，`ProductVersion=v1.10.54 (2026-08-02 20:29)`。
- [x] 发布目录根部 `overlay.exe`、版本化 EXE、Windows ZIP、源码 ZIP 和当前版本 `源代码.zip` 已同步。
- [x] GitHub `main` 与 v1.10.54 Release 已同步，Windows/源码 ZIP 作为 Release 资产发布。
- [x] 正式 Release 未启动；视觉检查仅运行 `FPSOVERLAY_UI_QA`。

## v1.10.55 报告温度说明与汉化修复

- [x] 修改前完整归档 v1.10.54 到 `旧版本归档\2026-08-03_2222_v1.10.54_报告温度说明与汉化修复前`。
- [x] 复核 `20260803-215713_Client-Win64-Shipping.exe.csv`：CPU 温度 822 个有效样本，平均 `86.84°C`、最高 `101.00°C`，两个相邻报告样本为 `101°C` 且同期 CPU 封装功耗为 `88.47W`。
- [x] 复核 `sensor-diagnostics.txt`：当前 `/intelcpu/0/temperature/26` 对应 `CPU Package`，没有把其他温度或功耗值误作 CPU 温度。
- [x] QA 自检覆盖“系统托盘溢出窗口。”回退为进程名及正常游戏标题保持不变。
- [x] 用真实错误标题历史 CSV 自动打开 QA 独立报告，页眉显示 `Client-Win64-Shipping.exe`，不再显示系统托盘标题。
- [x] 检查独立报告页眉、曲线标题和温度卡片均为简体中文；CPU/GPU 主数值显示平均温度，最高温度在下方说明，`101.0°C` 保留原值并显示“接近温限”。
- [x] 175% DPI、`1120×800` 逻辑尺寸下五张摘要卡、趋势图、右侧详情和底部按钮完整显示，无重叠或截断。
- [x] v1.10.55 `FPSOVERLAY_UI_QA` 与 Release 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 保持响应并由主窗口 `WM_CLOSE` 以代码 0 正常退出；正式 Release 未启动。
- [x] 源码差异未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [ ] 用户使用 v1.10.55 完成一次真实游戏会话，确认新报告标题来自游戏窗口或进程名，并观察 CPU 高温是否持续出现。

## v1.10.56 游戏识别排除应用

- [x] 修改前完整归档 v1.10.55 到 `旧版本归档\2026-08-03_2336_v1.10.55_游戏识别排除列表前`。
- [x] 检查最近五份本地游戏报告，均确认误识别应用为 `LosslessScaling.exe` / `Lossless Scaling`。
- [x] 检查日志，确认误识别由 Steam 游戏目录强身份规则与持续 ETW Present 共同触发。
- [x] QA 自检验证排除匹配不区分大小写、可识别带描述的进程名，并且不会误排 `helldivers2.exe`。
- [x] QA 自检验证粘贴完整路径可正确归一化为 `LosslessScaling.exe`。
- [x] 旧配置没有排除标记时默认包含 `LosslessScaling.exe`；配置标记存在时允许保存空列表。
- [x] 代码检查确认排除项会阻止强游戏、持续 ETW 前台兜底、最近游戏保留及 FeatureContext 游戏会话。
- [x] 排除当前目标后会清除目标 PID、最近目标证据和游戏 Overlay 显示状态。
- [x] v1.10.56 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 启动 5 秒后进程仍响应，内置排除列表与 ETW 自检均通过；正式 Release 未启动。
- [x] 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [ ] 用户打开“游戏内监控 > 游戏识别排除应用”，确认默认显示 `LosslessScaling.exe`，添加和移除按钮可正常使用。
- [ ] 用户再次运行 Lossless Scaling，确认它不再成为 FPS 目标且不再生成新的游戏报告。
- [ ] 用户运行真实游戏，确认真实游戏识别、Overlay FPS 和游戏结束报告仍正常。

## v1.10.57 超分分辨率检测

- [x] 修改前完整归档 v1.10.56 到 `旧版本归档\2026-08-04_0017_v1.10.56_超分分辨率检测前`。
- [x] QA 自检验证真正全屏和 8 像素内边缘误差可识别，任务栏工作区大小的普通窗口不会误判成 Lossless Scaling 全屏输出。
- [x] 代码检查确认 `LosslessScaling.exe` 仅用于定位超分输出窗口；源分辨率来自当前真实游戏 PID 的最大可见窗口客户区。
- [x] 代码检查确认即使 Lossless Scaling 意外成为当前目标 PID，也只显示等待真实游戏目标，不会拿它自己作为超分前来源。
- [x] Lossless Scaling 未运行、只打开未缩放、正在缩放但源窗口不可用及完整对比均有独立状态，缺失值不显示为 0×0。
- [x] 配置读写覆盖 `feature.resolution_scaling` 和 `feature.resolution_scaling.show_overlay`，默认均为开启。
- [x] 进程与窗口扫描位于后台工作线程且间隔 1000ms；Overlay 和设置绘制只读取已发布快照。
- [x] 关闭功能后后台线程不调用进程/窗口检测；退出时通知并等待线程结束。
- [x] 游戏加加布局通过 Feature 扩展指标槽追加状态，未修改 `drawSeg()` 与既有指标顺序和样式。
- [x] v1.10.57 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 启动时通过超分输出全屏边界自检，运行 5 秒保持响应并通过主窗口正常退出，退出码为 0；正式 Release 未由 Codex 启动。
- [ ] 用户运行真实游戏并启动 Lossless Scaling，确认显示“游戏源窗口分辨率 → 输出显示器分辨率”及横纵倍数。
- [ ] 用户仅打开 Lossless Scaling 主界面但不开始缩放，确认显示“等待启动”，不误报输出分辨率。
- [ ] 用户使用 DLSS、FSR 或 XeSS 时确认界面仍明确说明这是窗口级估算，不将其称为游戏内部渲染分辨率。

## v1.10.58 OBS 外部采集超分输入

- [x] 修改前完整归档 v1.10.57 到 `旧版本归档\2026-08-04_1557_v1.10.57_OBS外部采集分辨率修复前`。
- [x] 检查用户本次实测环境：OBS 进程运行、真实游戏目标为 0，因此 v1.10.57 只能显示 Lossless Scaling 的显示器输出，输入为 N/A。
- [x] 检查最新 OBS 日志：画布 `2560×1600`、推流输出 `1724×1080`、当前 DirectShow 视频采集设备 `2560×1440`。
- [x] 解析器只接受 `[DShow Device]` 设置块中的 `resolution`，不会接受 OBS 的 base resolution 或 output resolution。
- [x] QA 合成日志验证已删除的旧采集设备不会被选中，最终选择仍存在的 `Switch Capture 2560×1440`。
- [x] OBS 未运行或最新日志不可读时返回 N/A，不使用过期日志冒充当前输入。
- [x] 本机游戏窗口优先于 OBS 回退；Lossless Scaling PID 仍不会被当作输入来源。
- [x] 日志扫描和读取只在现有超分后台线程执行，渲染线程不做文件 IO；无变化时复用缓存。
- [x] 新配置 `feature.resolution_scaling.obs_capture_fallback` 默认开启，可在“提醒与功耗”页关闭。
- [x] v1.10.58 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] OBS 与 Lossless Scaling 均运行的本机环境下，QA 运行 6 秒保持响应并通过主窗口以代码 0 正常退出；正式 Release 未由 Codex 启动。
- [ ] 用户重新打开 OBS 的 Switch 采集画面并启动 Lossless Scaling，确认显示 `2560×1440 > 2560×1600` 或与实际显示器相符的输出。
- [ ] 若 OBS 同时启用多个视频采集设备，确认界面显示的是最近更新且未移除的目标设备名称。

## v1.10.61 全面性能与报告准确性优化

- [x] 修改前完整归档 v1.10.60 到 `旧版本归档\2026-08-09_1304_v1.10.60_全面优化前`。
- [x] 静态检查确认 Overlay 隐藏分支位于指标和 Feature 更新之后；隐藏只跳过窗口放置与绘制。
- [x] QA 生命周期自检确认只有电源恢复序号会增加暂停时长，普通超过 10 秒的更新空档不再扣减会话时长。
- [x] 统计自检确认有效采样和功耗覆盖率按相邻有效时间段累计，无效功耗会切断用电积分。
- [x] ETW 自检确认约 62.5 FPS 的 Present 可生成稳定 FPS 与帧时间直方图，长空档后数据立即失效。
- [x] 1% Low 自检使用 990 个 20ms 帧和 10 个 100ms 帧，按最慢 1% 帧平均帧时间得到 `10.0 FPS`，不是取单个最低逐秒 FPS。
- [x] CSV 增加 FPS 统计规则版本和“完整会话帧时间统计”标记；旧局部分段帧时间结果加载时仍按逐秒样本重算，新报告可保留完整样本集统计。
- [x] 静态检查确认 ETW 自动候选超过 2.5 秒即失效，诊断、目标选择、Overlay FPS 和 FeatureContext 均使用同一新鲜度接口。
- [x] 静态检查确认游戏窗口枚举最多每 500ms 复核一次，置顶刷新仍保持原频率；进程身份一次查询同时生成 EXE 与完整路径。
- [x] LHWM 完整采样、功耗对比采样及电池查询均改为常驻后台工作线程，并在程序退出时通知、等待和回收。
- [x] 视频全屏后台检测改为音频会话每 1000ms、进程树每 2000ms，主线程仍只读缓存。
- [x] 长报告曲线绘制数量受像素桶限制，悬停点使用 `lower_bound` 定位；空状态和 N/A 逻辑保持不变。
- [x] `build-msvc.bat` 与 `build-ui-qa.bat` 已通过 `vswhere`/原有回退路径实测编译；GitHub Windows 新版 MSBuild 的 Release/UI QA 双构建通过，VCXProj 不再重复嵌入 manifest。
- [x] v1.10.61 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] Release `FileVersion=1.10.61.0`，`ProductVersion=v1.10.61 (2026-08-09 14:14)`，SHA256 为 `36F3EFEEB41A5C5F2ADFD67DD92CF90C2100E5E9ABF6E1E76275F2C7317E4996`。
- [x] QA 运行后通过全部启动自检；合成隐藏、休眠、自动唤醒和恢复检查后保持响应，并由应用退出命令以代码 0 正常结束。
- [x] `src/main.cpp` 静态差异不包含 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 绘制函数。
- [ ] 用户实机长时间游戏后核对 1% Low 来源显示“完整帧时间”，并与 PresentMon/游戏工具同场结果对照。
- [ ] 用户实机在游戏中切到桌面超过 30 秒再返回，确认报告不提前弹出、同一会话继续且功耗覆盖率合理。
- [ ] 用户实机休眠/唤醒后继续游戏，确认程序、托盘、Overlay 和会话时长均正常。

## v1.10.60 游戏报告异常 FPS 修复

- [x] 检查最新实测报告 `20260807-143729_DeltaForceClient-Win64-Shipping.exe.csv`：确认启动阶段连续出现 `766.37 / 1559.10 / 1598.43 FPS`，旧实现会无条件计入统计。
- [x] 确认旧 1% Low 仅有 3432 个帧时间样本，无法代表 42 分钟完整会话；报告不再使用会被目标 PID 重置的局部帧时间结果。
- [x] 报告 FPS 仅在目标 PID 与会话 PID 一致、经过 30 秒预热且数值处于 `5~1000 FPS` 时有效。
- [x] 切到桌面或其他应用时继续活动会话和硬件缓存采样，但 FPS 为 `N/A`，不会把后台限帧或缓存 ETW 值计入性能统计。
- [x] 历史 CSV 只重算 FPS 平均、最低、最高和 1% Low，其他历史统计及原 CSV 文件保持不变。
- [x] 最新实测报告按新规则复算为 2332 个有效 FPS 样本：平均 `190.94`、最低 `7.65`、最高 `347.77`、1% Low `45.68 FPS`。
- [x] 最新 `sensor-diagnostics.txt` 确认 CPU 温度路径为 `/intelcpu/0/temperature/26`，名称为 `CPU Package Temperature`；`101°C` 继续作为接近温限的有效峰值，不按异常 0 值或错误单位处理。
- [x] `wallpaperui.exe` 已加入内置桌面应用排除列表，并由 QA 启动自检覆盖。
- [x] QA 持久化自检写入模拟旧报告，验证 `1598.4 FPS` 启动值、`2.2 FPS` 无效低值和局部帧时间 `11.1 FPS` 均不会进入加载后的统计，只保留合法 `60 FPS` 样本。
- [x] v1.10.60 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] Release `FileVersion=1.10.60.0`，`ProductVersion=v1.10.60 (2026-08-07 15:44)`；Release SHA256 为 `B08264FE89E56F72544EDF06C9F52ABE12449A12236669DB976C3CCA932237C0`。
- [x] QA 使用 `--diagnose-settings` 运行 5 秒保持响应，全部内置自检通过并以代码 0 正常退出；正式 Release 未启动。
- [ ] 下一次真实游戏测试确认：正常游戏阶段的最高/最低 FPS 合理，切到桌面再返回不会污染统计，CPU 最高温度与硬件工具同期读数接近。

## v1.10.59 游戏切到后台误结束会话修复

- [x] 修改前完整归档 v1.10.58 到 `旧版本归档\2026-08-04_2021_v1.10.58_后台切换误结束会话修复前`。
- [x] 检查实测 `20260804-194130_Client-Win64-Shipping.exe.csv` 与 `20260804-195030_Client-Win64-Shipping.exe.csv`，确认同一游戏会话被桌面切换错误分割。
- [x] 检查 `fps-overlay.log`，确认前台切到 `explorer.exe` 并清空目标时，原游戏 PID 仍持续产生约 60 FPS 的 ETW Present，游戏进程并未退出。
- [x] 删除连续 5 秒没有前台游戏目标就结束会话的逻辑；无目标时每秒检查原 PID，只有进程确实退出才结束并允许自动弹出报告。
- [x] QA 生命周期自检确认目标清空后活动会话保留，并能从同一 PID 的现有 ETW 缓存记录 55 FPS 后台样本。
- [x] QA 生命周期自检确认后台采样不会使用其他 PID 的 FPS；CPU/GPU/内存/显存/功耗仍只读取 FeatureContext 已有缓存。
- [x] QA 生命周期自检确认新游戏 PID 第一次出现不会切断旧会话，稳定满 2 秒后才完成旧会话并开始新会话，且不会弹出旧游戏报告遮挡新游戏。
- [x] 区分“当前目标不允许启动会话”和“用户主动排除当前活动会话”；桌面或普通排除应用不会清空后台游戏记录。
- [x] v1.10.59 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 运行 7 秒保持响应，统计、生命周期和 UTF-8 CSV 持久化内置自检通过，并通过主窗口正常退出，退出码为 0。
- [x] 静态差异确认未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- [ ] 用户实机进入游戏至少 30 秒，切到桌面或其他应用停留超过 10 秒，确认期间不弹出报告；切回游戏后同一会话继续记录。
- [ ] 用户关闭游戏，确认只在游戏进程实际退出后弹出一次报告，CSV 时长包含后台停留时间且没有被分割成两份。
- [ ] 用户从一个游戏直接切换到另一个游戏，确认新游戏稳定约 2 秒后完成旧会话并开始新会话。

## v1.10.53 对抗性审查稳定性修复

- [x] 修改前完整归档 v1.10.52 到 `旧版本归档\2026-08-02_1936_v1.10.52_对抗性审查修复前`。
- [x] 复核最新实测 `20260802-190606_Client-Win64-Shipping.exe.csv`，确认旧实现把首次恢复呈现计算成 `0.05 FPS`，并污染最低 FPS 和逐秒 1% Low。
- [x] QA 合成约 62.5 FPS 的 DXGI Present，再插入 30 秒事件空档；稳定 FPS 和帧时间 1% Low 均在合理范围，空档后 FPS 立即失效为 0。
- [x] FeatureContext 只接收 ETW 已缓存的帧时间 1% Low、样本数和 PID；游戏报告 Feature 未增加 ETW、LHWM、WMI 或其他同步查询。
- [x] `obs.exe`、`obs64.exe` 和 `obs-browser-page.exe` 已加入非游戏排除；QA 分类断言通过。
- [x] ASUS ATKACPI 使用 `FILE_FLAG_OVERLAPPED`、750ms 等待、`CancelIoEx` 和故障隔离；ASUS WMI DSTS 使用有限等待和冷却。
- [x] VideoFullscreenDetector 的 Toolhelp 进程快照只在 500ms 后台工作线程执行，主循环只读取活动音频 PID 与进程树缓存。
- [x] QA 持久化自检验证自动保存关闭时路径为空且状态为未保存，异步写入完成后状态变为成功、路径可用且 UTF-8 BOM/中文回读正常。
- [x] CSV 队列达到上限时不再弹出旧任务，而是将当前会话标记为失败并保留错误原因。
- [x] 独立报告窗口在 `WM_NCDESTROY` 使用真实 HWND 并清除用户数据；等待保存时定时刷新，成功前禁用打开文件。
- [x] 托盘线程不再读取主线程普通全局 HWND；命令目标通过原子发布，并验证窗口属于当前进程和 `FPSOverlay` 类。
- [x] 双 QA 实例测试：第一实例保持运行，第二实例验证路径和权限后以代码 0 退出。
- [x] 预先抢占 `Local\FPSOverlay.UiQa.Singleton` 后启动 QA：程序等待验证后仍正常创建窗口、保持响应并正常退出。
- [x] Windows 11 名称按 build `>= 22000` 修正；Release/QA manifest 为 `1.10.53.0`，构建脚本增加 `version.h` 一致性检查。
- [x] `FPSOVERLAY_UI_QA` v1.10.53 以 `/W4 /permissive- /Zi` 无警告编译通过；运行 5 秒保持响应，全部内置自检通过并通过 `WM_CLOSE` 以代码 0 退出。
- [x] Release v1.10.53 以 `/W4 /permissive- /Zi` 无警告编译通过；`FileVersion=1.10.53.0`，`ProductVersion=v1.10.53 (2026-08-02 19:52)`。
- [x] 发布目录根部 `overlay.exe` 与 `overlay_v1.10.53_20260802-1952.exe` SHA256 一致：`7DF8E98688E8205D121E7F9073AAE74A02424E10CFCDA11C77C4DFB811D6BED2`。
- [x] Windows ZIP SHA256 为 `AF97AD2DDAAB9C1365925737EEB58BB50AE9A488EA278EB3F2413C76C953E15C`。
- [x] 当前版本与发布目录的源码 ZIP 已同步，包含 126 个 Git 跟踪文件，不包含 build、日志、配置、游戏报告或功耗记录。
- [x] 与 v1.10.52 归档逐字符比较，游戏加加 `drawSeg()` 及同段指标调用内容完全一致。
- [ ] 用户实机休眠/唤醒后等待至少 30 秒，确认 ASUS 风扇数据可恢复或显示 N/A，程序、托盘和退出操作不再卡死。
- [ ] 用户实机运行游戏后核对帧时间 1% Low，确认不再出现首次采样 `0.05 FPS` 一类伪低值。
- [ ] 关闭自动保存 CSV 后结束游戏，确认独立报告显示“未保存”，打开记录文件保持禁用。
- [ ] 开启自动保存后结束游戏，确认窗口先显示“正在后台保存”，成功后按钮自动可用。
- [ ] 运行 OBS 和真实游戏，确认 OBS 不生成游戏报告且真实游戏仍被正确锁定。
- [ ] 开启视频全屏识别复测 B 站客户端三态，确认后台进程树缓存没有改变原识别结果。
- [ ] 确认游戏加加、Steam、垂直和水平 Overlay 的指标顺序与绘制样式无变化。
- [x] Codex 未启动 v1.10.53 正式 Release；只运行 `FPSOVERLAY_UI_QA`。

## v1.10.62 G815LR 功耗估算二次实测迭代

- [x] 修改前完整归档 v1.10.61 到 `旧版本归档\2026-08-09_1528_v1.10.61_功耗估算迭代前`，归档包含源码、发布目录和 `源代码.zip`。
- [x] 检查 `power_comparison_20260809-145551.csv`：共 1989 行、持续 497.563 秒、250ms 记录周期；视频为 544×960、30 FPS、持续 496.533 秒。
- [x] 从视频按 10 秒间隔读取 50 个插座功率值，并按负载升降关系搜索时间偏移；最佳对齐补偿约为 `+3.75 秒`。
- [x] 基线复算：旧平滑前输出 MAE `10.32W`、RMSE `16.38W`；旧最终显示 MAE `15.12W`、RMSE `20.96W`，确认显示平滑滞后为主要可修正误差。
- [x] 稳态复算：18 个稳定点的旧公式 MAE `5.62W`、平均偏差 `+3.52W`；保守新公式 `1.02255 × + 24.38W` 的 MAE `5.07W`、平均偏差 `+2.11W`。
- [x] 使用与 C++ 实现一致的 12W/0.10、22W/0.70 自适应平滑离线回放；50 点最终显示 MAE `10.09W`、RMSE `17.25W`，相对旧显示 MAE 降低约 `33%`。
- [x] QA 模型自检验证 100W 内部估算校准为约 `126.635W`，并验证小变化保持原平滑、中变化进入 0.10、大变化进入 0.70。
- [x] 静态检查确认快速跟随仅用于 G815LR、交流供电、融合估算来源；真实整机、AC 输入、电池放电和其他机型仍走原分支。
- [x] 静态检查确认没有增加 LHWM、WMI、ETW、PDH 或其他传感器调用，没有修改 `src/main.cpp` 和任何 Overlay 布局绘制函数。
- [x] v1.10.62 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] QA 启动 5 秒后保持响应，全部启动自检通过，并由应用退出命令以代码 0 正常结束。
- [x] Release `FileVersion=1.10.62.0`，`ProductVersion=v1.10.62 (2026-08-09 15:31)`，SHA256 为 `7851DA344923333FA17C74943E69B9925D00D7253F6D5B12FEF0658BF17B87F4`。
- [x] Codex 未启动 v1.10.62 正式 Release；只运行 `FPSOVERLAY_UI_QA`。
- [ ] 用户实机复测低、中、高三档稳定负载各至少 30 秒，核对软件值与插座表平均误差。
- [ ] 用户实机复测游戏加载、场景切换和退出，确认功耗显示比 v1.10.61 更快跟随且没有明显来回跳动。
- [ ] 再采集一场独立游戏记录作为纯验证集；未验证前不继续用单场数据增加分段模型或更多参数。

## v1.10.63 设置中心标准桌面窗口

- [x] 修改前完整归档 v1.10.62 到 `旧版本归档\2026-08-09_1550_v1.10.62_设置窗口桌面化前`，归档包含源码、发布目录和 `源代码.zip`。
- [x] 初始配置窗口使用 `WS_OVERLAPPEDWINDOW`；QA 验证原生标题栏、拖动缩放、最小化和最大化均可用。
- [x] 托盘设置打开后使用标准窗口样式并具有 `WS_EX_APPWINDOW`；QA 验证 Overlay 的 `WS_EX_LAYERED`、`WS_EX_TRANSPARENT`、`WS_EX_NOACTIVATE` 和 `WS_EX_TOOLWINDOW` 已在设置期间移除。
- [x] 关闭托盘设置后恢复 `WS_POPUP`、置顶、分层透明、工具窗口、无激活和鼠标穿透属性；再次打开设置仍正常。
- [x] QA 验证设置窗口最大化后关闭，再次打开仍记忆最大化状态；普通窗口位置和尺寸通过 `WINDOWPLACEMENT` 保存并限制在当前显示器工作区。
- [x] `WM_GETMINMAXINFO` 同时覆盖初始配置和托盘设置窗口，最小尺寸为 `720×520` 逻辑像素；默认 `1120×760` 会按高 DPI 工作区缩小到最多 90%。
- [x] 宽屏与窄屏 QA 截图确认底部状态栏固定显示，版本/DPI 始终可见；窄窗口隐藏 PID/FPS 或传感器详情后没有文字遮挡、侧栏溢出或内容覆盖。
- [x] 静态检查确认托盘设置保持 `MODE_OVERLAY`，打开或最小化设置期间仍先执行游戏识别、传感器缓存和 Feature 更新，再跳过最小化窗口渲染。
- [x] 休眠恢复分支在设置打开时重新应用标准桌面窗口外壳，设置关闭时继续使用原 Overlay 恢复路径。
- [x] v1.10.63 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] Release `FileVersion=1.10.63.0`，`ProductVersion=v1.10.63 (2026-08-09 16:03)`，SHA256 为 `BE427EC78F7CF03BCAE4F898A9D17E3A53616299B23EDA155334CBDEB4C2951C`。
- [x] QA 通过应用消息正常退出且退出码为 0；Codex 未启动 v1.10.63 正式 Release。
- [x] 静态差异确认未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 绘制函数。
- [ ] 用户实机游戏中从托盘打开设置，分别缩放、最小化、最大化和关闭，确认游戏会话不中断且 Overlay 正常恢复。
- [ ] 用户实机在设置窗口打开时休眠/唤醒，确认任务栏入口和窗口状态保留；关闭设置后 Overlay 仍可正常显示。

## v1.10.64 设置中心与监测栏独立窗口修复

- [x] 修改前完整归档 v1.10.63 到 `旧版本归档\2026-08-09_1622_v1.10.63_独立设置窗口修复前`，归档包含源码、发布目录和 `源代码.zip`。
- [x] 日志与窗口状态确认根因：v1.10.63 打开设置时把同一 Overlay HWND 从全屏透明宿主改成标准设置窗口，监测栏因此无法同时显示。
- [x] 设置中心改为独立 HWND、D3D11 交换链、渲染目标和 ImGui 上下文；Overlay 保持原 HWND 和独立渲染路径。
- [x] QA 验证设置窗口为独立 `FPSOverlay.LiveSettingsWindow`，Overlay HWND 在打开设置前后完全相同。
- [x] QA 验证设置窗口可缩放到 `960×680`，可最大化、最小化、关闭并再次打开，最大化状态能够恢复。
- [x] QA 验证设置窗口最小化期间 Overlay 仍可见，宿主矩形不变；关闭并再次打开设置后宿主矩形仍不变。
- [x] QA 验证设置期间 Overlay 继续带有 `WS_EX_TOPMOST`，并保留分层透明、无激活、工具窗口和鼠标穿透样式。
- [x] 非 Ctrl 拖动状态改为始终应用保存坐标；`customY=0` 不再因为设置窗口改变宿主尺寸而失效。
- [x] 打开设置不再强制覆盖用户手动隐藏或视频全屏自动隐藏状态；监控、ETW、传感器和 Feature 更新保持运行。
- [x] 静态差异确认未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 绘制函数。
- [x] v1.10.64 Release 与 `FPSOVERLAY_UI_QA` 以 `/W4 /permissive- /Zi` 无警告编译通过。
- [x] Release `FileVersion=1.10.64.0`，`ProductVersion=v1.10.64 (2026-08-09 16:42)`，SHA256 为 `35EB2F64EECF86B2ED068B71796CED8FC180ABE6B19CC7817AAC3B8D552AB61A`。
- [x] 最终 QA 通过应用消息正常退出且退出码为 0；Codex 未启动 v1.10.64 正式 Release。
- [x] 发布目录根部 `overlay.exe`、版本化 EXE、Windows ZIP、发布目录源码 ZIP 与当前版本 `源代码.zip` 完成同步核对；旧日志、旧乱码 CSV 和目录未删除。
- [ ] GitHub `main`、Windows Actions 与 v1.10.64 Release 完成同步核对。
- [ ] 用户实机在游戏中打开设置中心，确认监测栏仍显示且处于游戏画面最上层。
- [ ] 用户实机拖动监测栏后吸附到屏幕顶部，打开并关闭设置中心，确认顶部位置保持不变。
- [ ] 用户实机在设置中心打开时休眠/唤醒，确认设置与监测栏仍各自正常恢复。
