# FPSOverlay 接续开发交接

更新时间：2026-08-09

## 当前交付状态

- 当前版本：`v1.10.64`
- 编译时间标识：`20260809-1642`
- 项目根目录：`C:\Users\ROG\Desktop\FPSOverlay_完整项目`
- 当前源码：`C:\Users\ROG\Desktop\FPSOverlay_完整项目\当前版本\源代码`
- 当前发布程序：`C:\Users\ROG\Desktop\FPSOverlay_完整项目\当前版本\发布程序`
- 当前源码包：`C:\Users\ROG\Desktop\FPSOverlay_完整项目\当前版本\源代码.zip`
- 旧版本归档：`C:\Users\ROG\Desktop\FPSOverlay_完整项目\旧版本归档`
- 当前发布文件：
  - `overlay.exe`
  - `overlay_v1.10.31_20260711-1355.exe`
  - `overlay_v1.10.32_20260712-1249.exe`
  - `overlay_v1.10.33_20260712-1347.exe`
  - `overlay_v1.10.34_20260712-1359.exe`
  - `overlay_v1.10.35_20260712-1828.exe`
  - `overlay_v1.10.36_20260714-2335.exe`
  - `overlay_v1.10.37_20260715-1911.exe`
  - `overlay_v1.10.38_20260716-1451.exe`
  - `overlay_v1.10.39_20260716-1651.exe`
  - `overlay_v1.10.40_20260716-1758.exe`
  - `overlay_v1.10.41_20260716-1829.exe`
  - `overlay_v1.10.42_20260716-1905.exe`
  - `overlay_v1.10.43_20260716-1926.exe`
  - `overlay_v1.10.44_20260716-1958.exe`
  - `overlay_v1.10.45_20260716-2035.exe`
  - `overlay_v1.10.46_20260716-2215.exe`
  - `overlay_v1.10.47_20260716-2325.exe`
  - `overlay_v1.10.48_20260717-1341.exe`
  - `overlay_v1.10.49_20260722-1857.exe`
  - `overlay_v1.10.50_20260801-1338.exe`
  - `overlay_v1.10.51_20260801-1625.exe`
  - `overlay_v1.10.52_20260801-1646.exe`
  - `overlay_v1.10.53_20260802-1952.exe`
  - `overlay_v1.10.54_20260802-2029.exe`
  - `overlay_v1.10.55_20260803-2222.exe`
  - `overlay_v1.10.56_20260803-2336.exe`
  - `overlay_v1.10.57_20260804-0025.exe`
  - `overlay_v1.10.58_20260804-1602.exe`
  - `overlay_v1.10.59_20260804-2028.exe`
  - `overlay_v1.10.60_20260807-1544.exe`
  - `overlay_v1.10.61_20260809-1414.exe`
  - `overlay_v1.10.62_20260809-1531.exe`
  - `overlay_v1.10.63_20260809-1603.exe`
  - `overlay_v1.10.64_20260809-1642.exe`
  - `FPSOverlay-v1.10.51-windows-x64.zip`
  - `FPSOverlay-v1.10.51-source.zip`
  - `FPSOverlay-v1.10.52-windows-x64.zip`
  - `FPSOverlay-v1.10.52-source.zip`
  - `FPSOverlay-v1.10.53-windows-x64.zip`
  - `FPSOverlay-v1.10.53-source.zip`
  - `FPSOverlay-v1.10.54-windows-x64.zip`
  - `FPSOverlay-v1.10.54-source.zip`
  - `FPSOverlay-v1.10.55-windows-x64.zip`
  - `FPSOverlay-v1.10.55-source.zip`
  - `FPSOverlay-v1.10.56-windows-x64.zip`
  - `FPSOverlay-v1.10.56-source.zip`
  - `FPSOverlay-v1.10.57-windows-x64.zip`
  - `FPSOverlay-v1.10.57-source.zip`
  - `FPSOverlay-v1.10.58-windows-x64.zip`
  - `FPSOverlay-v1.10.58-source.zip`
  - `FPSOverlay-v1.10.59-windows-x64.zip`
  - `FPSOverlay-v1.10.59-source.zip`
  - `FPSOverlay-v1.10.60-windows-x64.zip`
  - `FPSOverlay-v1.10.60-source.zip`
  - `FPSOverlay-v1.10.61-windows-x64.zip`
  - `FPSOverlay-v1.10.61-source.zip`
  - `FPSOverlay-v1.10.62-windows-x64.zip`
  - `FPSOverlay-v1.10.62-source.zip`
  - `FPSOverlay-v1.10.63-windows-x64.zip`
  - `FPSOverlay-v1.10.63-source.zip`
  - `FPSOverlay-v1.10.64-windows-x64.zip`
  - `FPSOverlay-v1.10.64-source.zip`
- 发布目录根部 `overlay.exe` 已同步为 `v1.10.64`。
- 最近归档：`旧版本归档\2026-08-09_1622_v1.10.63_独立设置窗口修复前`

## v1.10.64 设置中心与监测栏独立窗口修复

- 根因：v1.10.63 为获得原生标题栏和缩放能力，直接把全屏透明 Overlay 宿主 HWND 临时改成设置窗口；两种界面无法同时存在，因此打开设置中心必然替换监测栏。关闭设置后又只以 `ImGuiCond_Once` 恢复自定义坐标，宿主尺寸变化后可能停留在屏幕中间。
- 设置中心改为独立 `FPSOverlay.LiveSettingsWindow` HWND，并使用独立 D3D11 设备、交换链、渲染目标及 ImGui 上下文；原 Overlay HWND、交换链和绘制循环不再切换窗口外壳。
- 设置窗口保留 `WS_OVERLAPPEDWINDOW + WS_EX_APPWINDOW`、任务栏入口、原生标题栏、自由缩放、最小化、最大化、Snap Layout、Per-Monitor DPI 和窗口状态记忆。
- 设置打开期间，Overlay 继续保持 `WS_POPUP`、`TOPMOST`、分层透明、工具窗口、无激活和鼠标穿透属性；打开、最小化、最大化、关闭和再次打开设置均不改变 Overlay HWND 或宿主矩形。
- Overlay 坐标在非 Ctrl 拖动状态下每帧按保存值重新应用；保存的 `customY=0` 会可靠吸附到屏幕顶部，不再受设置窗口尺寸或状态影响。
- 设置中心不再覆盖用户手动隐藏状态和视频全屏自动隐藏状态；ETW、传感器、Feature 和游戏会话更新路径保持运行。
- QA 已验证双 HWND、`960×680` 自由缩放、最大化、设置最小化期间 Overlay 可见且位置不变、关闭重开、最大化状态恢复、Overlay `TOPMOST` 属性和退出码 0。
- v1.10.64 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；正式 Release 未由 Codex 启动。
- Release `FileVersion=1.10.64.0`，`ProductVersion=v1.10.64 (2026-08-09 16:42)`，SHA256：`35EB2F64EECF86B2ED068B71796CED8FC180ABE6B19CC7817AAC3B8D552AB61A`。
- 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序与绘制样式。

## v1.10.63 设置中心标准桌面窗口

- 根因：托盘打开的设置中心原本只是绘制在全屏透明 Overlay 宿主中的 ImGui 浮窗，因此没有独立任务栏入口、原生标题栏、最大化按钮或 Windows 贴靠行为，看起来和操作上都不像正常桌面程序窗口。
- 托盘设置现在在同一 HWND 上临时切换为 `WS_OVERLAPPEDWINDOW + WS_EX_APPWINDOW`，显示原生标题栏、任务栏入口、最小化、最大化、拖动缩放与 Snap Layout；监控主循环和 `MODE_OVERLAY` 保持运行，ETW、传感器及游戏会话不会因打开设置而重启。
- 关闭设置时保存普通窗口位置、尺寸和最大化状态，再恢复 `WS_POPUP`、置顶、分层透明、工具窗口、无激活和鼠标穿透属性；QA 已验证关闭后可再次打开，且最大化状态能够恢复。
- 初始配置窗口也改用标准可最大化窗口；设置窗口最小 `720×520`、默认 `1120×760` 逻辑像素，按显示器工作区和 Per-Monitor DPI 约束，避免窗口生成在屏幕外或高 DPI 下过大。
- 设置页底部新增固定响应式状态栏，显示运行状态、PID/FPS、传感器状态、版本和 DPI；窄窗口会隐藏次要详情。宽屏与窄屏 QA 截图均确认内容、侧栏和状态栏无重叠。
- 休眠恢复路径会识别设置中心是否仍打开并恢复对应的标准窗口外壳；设置最小化期间继续执行监控和 Feature 更新，只暂停无意义的渲染。
- v1.10.63 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。QA 已验证初始设置与托盘设置的缩放、最小化、最大化、关闭恢复、再次打开和高 DPI 响应式布局；正式 Release 未由 Codex 启动。
- Release SHA256：`BE427EC78F7CF03BCAE4F898A9D17E3A53616299B23EDA155334CBDEB4C2951C`。
- 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序与绘制样式。

## v1.10.62 G815LR 功耗估算二次实测迭代

- 分析输入为 `power_comparison_20260809-145551.csv` 与 496.533 秒插座表视频；CSV 共 1989 行、持续 497.563 秒，视频人工读取 50 个 10 秒间隔实测点。
- 最佳负载变化对齐补偿约为 `+3.75 秒`。旧平滑前输出 MAE 约 `10.32W`，旧最终显示值 MAE 约 `15.12W`，确认 5 秒平滑的负载切换滞后是本轮首要误差来源。
- 固定插座校准由 `1.0218875 × + 25.8991W` 保守调整为 `1.02255 × + 24.38W`；18 个稳定点 MAE 由约 `5.62W` 降至 `5.07W`，平均高估由约 `3.52W` 降至 `2.11W`。
- G815LR 交流融合估算新增自适应瞬态跟随：差值达到 `12W` 使用至少 `0.10` 的平滑系数，达到 `22W` 使用至少 `0.70`；小变化继续使用用户配置的 5/10 秒平滑。
- 本次完整时间轴离线回放的新最终显示 MAE 约为 `10.09W`，相对旧显示降低约 `33%`。切换瞬间受插座表、硬件传感器和后台快照延迟差异影响，仍不能视为真实同步测量。
- 快速跟随只应用于 G815LR 插电融合来源；真实整机、AC 输入、电池放电、其他机型及现有动态残差校准均未改变，也未增加同步传感器查询。
- UI QA 新增功耗模型启动自检；Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。QA 保持响应并通过应用退出命令以代码 0 正常结束；正式 Release 未由 Codex 启动。
- Release SHA256：`7851DA344923333FA17C74943E69B9925D00D7253F6D5B12FEF0658BF17B87F4`。
- 未修改 `src/main.cpp`、`drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序与绘制样式。

## v1.10.61 全面性能与报告准确性优化

- Overlay 因“仅桌面显示”、视频全屏或手动隐藏而不可见时，主循环仍持续更新缓存传感器和 Feature；只跳过窗口放置与绘制，活动游戏报告不再出现隐藏期间的采样空洞。
- 会话暂停时长只接受 `WM_POWERBROADCAST` 的真实休眠/唤醒事件；普通卡顿、窗口隐藏或长帧不再被误当作休眠从游玩时长中扣除。
- 有效采样与功耗覆盖率改为按相邻有效样本的实际时间段累计；无效功耗会切断梯形积分，避免跨越数据空洞继续计算用电量。
- ETW 发布带 PID、来源和分段号的累计帧时间直方图；报告跨目标重置和窗口切换合并整场有效增量，使用最慢 1% 帧的平均帧时间计算真正的完整会话 1% Low。新 CSV 保存 FPS 统计规则版本，旧 CSV 或帧时间不足时仍明确回退到逐秒样本算法。
- 自动 ETW 游戏候选增加 2.5 秒新鲜度，过期 PID/FPS 不再参与游戏识别、Overlay FPS 或会话上下文。
- 游戏顶层窗口 `EnumWindows` 从约 16ms 一次改为缓存并每 500ms 复核；前台进程身份合并为一次 `OpenProcess`，强游戏身份和 LHWM 慢状态均增加短期缓存。
- LHWM 完整采样、功耗对比采样和 Windows 电池查询改用常驻后台工作线程；视频音频会话改为每秒扫描、进程树每 2 秒刷新，均不增加同步传感器查询。
- 长会话 ImGui 曲线按可见像素桶保留最小/最大包络，悬停查找改为二分定位，避免 8 小时报告每帧提交数万条线段。
- 构建脚本优先通过 `vswhere` 定位 MSVC，并增加 GitHub Windows Release/QA 构建工作流；VCXProj 只使用 `resource.rc` 内嵌的应用 manifest，禁用 MSBuild 重复生成的 manifest/UAC 片段。
- Release SHA256：`36F3EFEEB41A5C5F2ADFD67DD92CF90C2100E5E9ABF6E1E76275F2C7317E4996`。
- v1.10.61 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；GitHub Windows 新版 MSBuild 的 Release/QA 双构建通过。QA 启动自检、隐藏、合成休眠/唤醒、恢复响应和优雅退出均通过，退出码为 0。正式 Release 未由 Codex 启动。
- 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序与绘制样式。

## v1.10.60 游戏报告异常 FPS 修复

- 根因一：ETW Present 在游戏启动和多交换链切换阶段会短时发布异常高值，且 2.5 秒 FPS 缓存可能让同一个突发值被连续两个逐秒样本记录；旧报告只检查 `FPS > 0`，因此 `1598.43 FPS` 被计入最高值。
- 根因二：v1.10.59 为防止切桌面误结束会话，目标丢失期间继续写入同 PID 的 ETW 后台 FPS；后台限帧、加载或窗口切换产生的 `2.16 FPS` 等值因此污染最低值和平均值。
- 根因三：主程序在游戏目标清空或重选时会重置帧时间直方图，报告却把最近一段的 1% Low 当作整场结果。本次实测 42 分钟报告只带 3432 个帧时间样本，远少于整场应有数量。
- 报告 FPS 现在必须同时满足：当前目标 PID 等于活动会话 PID、会话已过 30 秒预热、数值在 `5~1000 FPS`。切到桌面时会话和硬件采样继续，但该段 FPS 写为 `N/A`。
- 1% Low 改为由整场有效逐秒 FPS 样本计算，并与平均、最低、最高使用完全相同的数据集；不再使用可能被目标切换重置的局部帧时间结果。
- 历史 CSV 加载时只在内存中重算 FPS 四项，不改写原文件，不改变 CPU/GPU、功耗和用电量。实测 `20260807-143729_DeltaForceClient-Win64-Shipping.exe.csv` 重算后为平均 `190.94`、最低 `7.65`、最高 `347.77`、1% Low `45.68 FPS`。
- `101°C` 来自诊断确认的 `CPU Package Temperature`，同一真实传感器快照因硬件轮询周期被两个逐秒样本复用；它是接近温限的有效峰值，报告继续保留并显示温限提示。
- 将实测误识别的 `wallpaperui.exe` 加入内置桌面应用排除列表，避免清空用户排除配置后再次生成壁纸程序假报告。
- Release SHA256：`B08264FE89E56F72544EDF06C9F52ABE12449A12236669DB976C3CCA932237C0`。
- v1.10.60 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 内置统计、生命周期、历史 CSV 重算和默认排除自检通过，运行 5 秒保持响应并以代码 0 正常退出。正式 Release 未由 Codex 启动。

## v1.10.59 游戏切到后台误结束会话修复

- 根因是报告模块把前台游戏目标与游戏进程生命周期混为一谈：前台切到 `explorer.exe` 或其他应用后，目标识别可以按现有显示规则清空，但旧代码在目标连续丢失 5 秒后直接结束会话并发出报告打开请求，即使原游戏进程仍在运行。
- 实测记录 `20260804-194130_Client-Win64-Shipping.exe.csv` 与 `20260804-195030_Client-Win64-Shipping.exe.csv` 属于同一游戏被桌面切换分割；日志同时显示目标清空时原 PID 仍持续产生约 60 FPS 的 ETW Present。
- 删除“目标丢失 5 秒即结束”的条件。活动会话现在只在原游戏进程确实退出，或另一个合格游戏 PID 稳定至少 2 秒后结束。
- 切到桌面、启动器、浏览器或游戏识别排除应用时保留活动会话，并继续从现有 FeatureContext 硬件缓存每秒采样；后台 FPS 只接受 PID 与活动会话一致的现有 ETW 缓存。
- 用户主动把当前误识别目标加入排除列表时仍可通过独立的一次性标记丢弃该错误会话；普通前台排除状态不会误删后台真实游戏会话。
- 没有修改“仅桌面显示”的显示判定：切到桌面时 Overlay 是否隐藏仍按原设置执行，但记录继续；没有修改 `drawSeg()`、Steam、垂直或水平布局。
- v1.10.59 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 生命周期、持久化和统计自检通过，窗口保持响应并以代码 0 正常退出，正式 Release 未由 Codex 启动。

## v1.10.58 OBS 外部采集超分输入

- 修复使用 OBS 采集 Switch 等外部主机时超分输入显示 `N/A`：没有真实游戏 PID 且 OBS 正在运行时，`ResolutionScalingFeature` 会回退读取 OBS 最新日志中的 DirectShow 视频采集设备分辨率。
- 本机实测日志确认 OBS 画布为 `2560×1600`、推流输出为 `1724×1080`，当前 Switch 采集设备为 `2560×1440`；新实现只选择采集设备的 `2560×1440`，不会把画布或推流尺寸误作输入。
- 输入优先级为真实游戏窗口、OBS 视频采集设备；`LosslessScaling.exe` 仍然只作为输出工具，不会成为输入目标。
- 设置页新增“无游戏目标时读取 OBS 视频采集输入”，默认开启；配置项为 `feature.resolution_scaling.obs_capture_fallback`。
- 设置页将“超分输出”改为“显示输出（显示器表面）”，明确同一显示器上的输出分辨率固定不变是正常现象。
- OBS 日志只由后台线程检查，按文件时间和大小缓存；日志没有变化时不重复读取。单次读取最多 4 MiB，超大日志只读头尾片段。
- QA 自检覆盖旧采集设备删除后选择新采集设备，并保留原有全屏边界检测；未修改游戏识别、`drawSeg()` 或现有指标顺序和样式。
- v1.10.58 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 保持响应并以代码 0 正常退出，正式 Release 未由 Codex 启动。

## v1.10.57 超分分辨率检测

- 新增 `ResolutionScalingFeature`，每秒在后台读取真实游戏窗口客户区与 Lossless Scaling 全屏输出所在显示器，形成“超分前窗口估算 → 输出分辨率”对比。
- `LosslessScaling.exe` 明确只作为实现超分的工具；即使用户将它移出游戏识别排除列表，也不会被本功能当作源游戏。
- Lossless Scaling 只打开但未开始缩放时显示“等待启动”，未运行、等待游戏、输出已激活但源游戏不可用均有独立状态，不伪造全零数据。
- “提醒与功耗”页提供总开关和 Overlay 显示开关；默认开启。配置项为 `feature.resolution_scaling` 与 `feature.resolution_scaling.show_overlay`。
- 游戏加加布局通过既有 Feature 扩展指标槽追加“超分”状态；没有修改 `drawSeg()`、既有指标顺序或绘制样式。其他布局沿用现有 Feature 分隔线和文字样式。
- 检测不注入游戏，不读取 Lossless Scaling 内部纹理，也不能精确读取游戏内部 DLSS、FSR、XeSS 渲染分辨率；显示值明确标记为窗口级估算。
- 进程与窗口扫描只在 Feature 后台线程中每秒执行一次，主线程只复制已完成快照；关闭功能后不进行扫描。
- v1.10.57 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 内置全屏边界自检通过、保持响应并以代码 0 正常退出，正式 Release 未由 Codex 启动。

## v1.10.56 游戏识别排除应用

- 最新五份误识别历史均来自 Lossless Scaling：进程为 `LosslessScaling.exe`，游戏名为 `Lossless Scaling`。日志确认它位于 Steam 游戏目录并持续提交画面，因此被原强游戏路径规则锁定。
- “游戏内监控”页新增“游戏识别排除应用”，支持输入 EXE 文件名或完整路径、添加当前/最近识别目标以及逐项移除；最多保存 32 项。
- 旧配置首次升级时默认排除 `LosslessScaling.exe`；用户主动清空列表后保持为空，不会被下次启动重新添加。
- 排除项同时阻止前台强游戏识别、ETW 兜底目标、最近游戏目标保留和游戏报告会话；正在被误识别的目标会在下一次识别轮询中清除。
- 配置写入 `[Recognition] excludedApps`，只按不区分大小写的 EXE 文件名匹配，不扫描程序目录，不增加硬件查询或渲染路径开销。
- v1.10.56 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 启动自检通过并保持响应，正式 Release 未由 Codex 启动。
- 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。

## v1.10.55 报告温度说明与汉化修复

- 核对实测 `20260803-215713_Client-Win64-Shipping.exe.csv`：CPU 温度共 822 个有效样本，平均 `86.84°C`、最高 `101.00°C`；峰值时 CPU 封装功耗为 `88.47W`，不是单位换算或报告小数点错误。
- 传感器诊断确认本机 CPU 温度路径为 `/intelcpu/0/temperature/26`，对应 LibreHardwareMonitor 的 `CPU Package`。
- 会话名称不再直接采用任意前台窗口标题，而是在会话稳定后只读取游戏 PID 自己的可见顶层窗口；系统托盘、开始菜单、搜索和通知中心不会污染游戏名称。
- 已保存 CSV 若包含“系统托盘溢出窗口”等已知 Shell 标题，历史列表和独立报告加载时自动回退为游戏进程名，不改写用户原始记录。
- 独立报告顶部改为“游戏会话性能报告”，曲线标题改为“本局帧率趋势”；CPU/GPU 温度卡片以平均温度作为主数值，最高温度移到下方说明。CPU 峰值达到 `95°C` 显示“高温”，达到 `100°C` 显示“接近温限”。
- QA 使用真实 `101°C` 历史报告完成 175% DPI 视觉回归，五张摘要卡、完整曲线、右侧信息和底部按钮均无遮挡；QA 通过主窗口 `WM_CLOSE` 正常退出。
- v1.10.55 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；正式 Release 未由 Codex 启动。
- 未修改 `drawSeg()`、游戏加加、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
## v1.10.54 游戏结束独立总结窗口美化

- 独立报告窗口改为固定页头、FPS 主摘要、四项关键指标带、FPS 趋势主图和右侧数据质量栏，信息层级更接近专业游戏性能报告。
- 右侧集中显示用电量、功耗覆盖率、CPU/GPU/内存平均占用、CSV 相对保存路径和本局 CPU/GPU/显示器信息；最小窗口高度下会自动省略硬件区，核心数据和按钮不遮挡。
- CPU/GPU 温度按峰值使用正常、注意和高温警示色；估算用电量保持琥珀色并继续明确标注“估算”。
- 独立窗口应用系统深色标题栏、圆角偏好、GDI 双缓冲与 DPI 变化重排；默认 `1120×800`，最小 `1000×700`。
- 修复历史 CSV 权威统计加载后未恢复有效功耗样本数的问题，已有 CSV 的实际/估算用电量不再错误显示 `N/A`。
- QA 构建支持环境变量 `FPSOVERLAY_UI_QA_REPORT_PREVIEW=1` 从本地真实 CSV 自动打开独立报告；正式 Release 无此测试入口。
- 已用 `20260802-190606_Client-Win64-Shipping.exe.csv` 在 175% 缩放下检查默认和最小尺寸，标题、摘要、趋势、侧栏和底部按钮均无遮挡。
- v1.10.54 Release 与 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；两者 `FileVersion` 均为 `1.10.54.0`，`ProductVersion` 均为 `v1.10.54 (2026-08-02 20:29)`。
- QA 连续运行 5 秒保持响应，通过内置自检和独立报告预览，并由主窗口 `WM_CLOSE` 以代码 0 退出。
- 未修改主设置中心、会话采样、游戏识别、CSV 写入线程及四种 Overlay 绘制逻辑；正式 Release 未由 Codex 启动。

## v1.10.53 对抗性审查稳定性修复

- 保留审查中的 P0 开机任务方案不变；其余问题已在当前源码修复。
- ETW FPS 使用 2.5 秒新鲜度窗口，长时间没有 Present 后重置而不发布伪低值；1% Low 优先基于 ETW 帧时间有界直方图。
- OBS 进程进入非游戏排除；视频全屏进程快照移入后台缓存，主循环不再执行 Toolhelp 全进程枚举。
- ASUS ATKACPI 使用异步 IOCTL、取消和隔离，ASUS WMI DSTS 使用 750ms 半异步等待及 30 秒冷却。
- 游戏报告 CSV 使用四态保存模型，成功提交前不可打开，队列满会将当前会话标为失败而不是静默丢弃旧任务。
- 独立报告窗口、托盘命令目标和单实例验证已修复窗口销毁、旧 HWND 投递及互斥量抢占问题。
- Windows 11 名称按 build number 规范化；manifest 与 `src/version.h` 同步，构建脚本增加一致性检查。
- QA 合成 ETW 长空档、报告持久化、OBS 分类均通过内置断言；双实例和恶意预占 QA 互斥量测试通过。
- v1.10.53 Release 与 FPSOVERLAY_UI_QA 均以 `/W4 /permissive- /Zi` 无警告编译通过；Release `FileVersion` 为 `1.10.53.0`，`ProductVersion` 为 `v1.10.53 (2026-08-02 19:52)`。
- 发布 `overlay.exe` 与版本化 EXE 的 SHA256 均为 `7DF8E98688E8205D121E7F9073AAE74A02424E10CFCDA11C77C4DFB811D6BED2`；Windows ZIP SHA256 为 `AF97AD2DDAAB9C1365925737EEB58BB50AE9A488EA278EB3F2413C76C953E15C`。
- 未修改 `drawSeg()` 和四种 Overlay 布局的指标顺序或绘制样式；正式 Release 未由 Codex 启动。

## v1.10.52 游戏结束独立报告窗口

- 游戏结束后的自动报告不再通过 g_settingsPage = SETTINGS_GAME_REPORT 和 QueueShowSettings() 打开主设置中心。
- GameSessionReportFeature 消费打开请求后创建独立的 WS_EX_APPWINDOW Win32 窗口，主程序继续保持 Overlay 模式，报告窗口关闭不会结束主程序。
- 独立窗口使用报告快照绘制会话信息、六项核心指标、FPS 趋势、用电量、功耗覆盖率和 CSV 操作按钮；设置页的历史表与完整曲线仍然保留。
- 窗口仅使用现有 SessionData，不主动查询硬件；CSV 继续沿用后台写入线程。关闭功能会丢弃未完成会话并隐藏报告窗口。
- v1.10.52 Release 与 FPSOVERLAY_UI_QA 已以 /W4 /permissive- /Zi 编译通过；Release 产物 SHA256 为 8C183D0A94708AA141B0629E38212FD7238C3721A74DD9A88481E772A6D3C311，Windows ZIP 为 9794125D782A5712D6E6BE98A4397EA4F0F68C88D26A191341D79772B431E36B，源码 ZIP 为 A7A35695DA6EA7F9ADE0CFBEC0AEE2B606C1EB6B1BF807CE1657191A474C454C。
- QA 启动后保持响应 5 秒并通过内置自检；正式 Release 未启动。独立报告窗口仍需用户在真实游戏结束后确认视觉和按钮行为。

## v1.10.50 视频全屏与普通全屏区分

- 新增 features/VideoFullscreenDetector.h 和 features/VideoFullscreenDetector.cpp，使用 Windows 自带音频会话后台快照，不新增第三方依赖。
- 新增 Layout/videoFullscreenDetection 配置项，默认关闭；开启后仅浏览器或播放器视频全屏隐藏，普通应用全屏保持显示。
- 设置页“桌面显示”卡片新增开关和详细说明；游戏身份判定优先，媒体状态不确定时保持显示。
- 检测线程只在“仅桌面显示”和新开关同时开启时运行，每秒更新一次快照，程序退出时唤醒并等待线程结束。
- 未改变游戏加加、Steam、垂直和水平 Overlay 的指标顺序、drawSeg() 或绘制样式。
- Release 与 FPSOVERLAY_UI_QA 已完成 v1.10.50 编译；正式 Release 未启动。

## v1.10.51 B 站视频全屏三态识别修复

- B 站客户端进程名加入媒体身份识别，但进程存在本身不会触发隐藏。
- 视频播放必须同时有前台进程或其子进程的活动音频会话；客户端打开、窗口播放和暂停状态保持 Overlay 显示。
- 全屏隐藏仍必须额外满足窗口覆盖显示器的条件，保持“打开客户端、播放视频、全屏播放”三种状态分离。
- 音频会话改为保存活动会话 PID，并按进程树匹配 B 站渲染/音频子进程，避免只比较主进程名称造成漏检。
- 音频快照更新间隔缩短为 500ms；不增加渲染循环硬件传感器查询。
- 新增运行时配置日志和 `videoPlaying` 诊断字段，用于区分开关关闭、未播放和全屏判断失败。

## 新会话开始前必须检查

按顺序阅读并核对：

1. `.codexignore`
2. `HANDOFF.md`
3. `FEATURES.md`
4. `TESTING.md`
5. `src\`
6. `features\`
7. `FPSOverlay.vcxproj`
8. 发布目录中的最新日志和传感器诊断数据

不要从头重做。先确认当前实现、日志和真实传感器数据，再决定修改内容。

## 必须保留的现有能力

- AIDA64 共享内存功耗读取。
- 传感器融合整机功耗估算。
- 电池充放电及插电偷电监控。
- 电池辅助供电提醒。
- 整机、已知组件、电池放电独立显示开关。
- “仅游戏中显示功耗项”及非游戏状态显示选择。
- 托盘“功耗显示”快捷子菜单。
- 网络下载、上传速度独立开关。
- 显存与内存独立显示。
- 独立托盘线程、快速打开菜单、设置窗口居中。
- Windows 开机自启动开关，使用任务计划程序实现。
- 设置窗口自由缩放和当前年轻科技风分区界面。

## 当前界面状态

`v1.10.50` 继承现有 UI 与显示逻辑，并保留 v1.10.18 的 G815LR 插座校准：

- 中性石墨灰底色，青蓝、绿色和琥珀色作为交互、正常与注意状态强调色。
- 窄单行编号侧边导航、FPSOverlay 自有品牌文字和一体化首页状态栏。
- 首页各列独立紧凑排列，已消除大块无效空白。
- 卡片层级、细边框和页面编号统一。
- 小窗口下保留紧凑品牌与导航。
- 滑块标签移至滑块上方，避免裁切。
- 已启用并验证键盘 Tab 焦点导航。
- 托盘菜单弹出前显式激活独立托盘 owner 窗口，点击菜单外部且不选择命令时可由 Windows 正常关闭。
- 侧边栏新增编号 `08` 的“游戏报告”页面，显示最近一次游戏性能记录、统计卡片、硬件环境和完整会话曲线。
- “游戏报告”页展示最新 100 份本地 CSV 历史摘要，可切换查看任一场的完整统计和曲线。
- 设置中心使用独立 Segoe UI Variable + 微软雅黑字体、系统深色标题栏和 4～8px 克制圆角；游戏内 Overlay 字体与绘制保持原样。
- 八个页面统一中性石墨表面、页签式页头、扁平分组和紧凑控件，青色用于主操作，绿/橙用于正常与注意状态。
- 游戏报告首屏采用横向设置、紧凑历史表、双栏会话/能耗摘要与五项关键指标，完整曲线位于硬件快照之前。
- v1.10.43 将报告摘要收敛为响应式键值表，历史当前行使用低饱和标记，指标卡补充数据保持完整可见。
- 历史目录扫描与 CSV 解析使用独立后台线程，每帧绘制只读内存快照；新报告保存成功后自动刷新。
- 游戏报告每秒读取现有缓存，不主动查询硬件；CSV 由后台线程保存到 `GameSessionReports`。
- 侧边栏新增“桌面显示”独立页面，集中提供“仅桌面显示监测”开关、当前状态和行为说明。
- 明确的普通应用最大化、铺满工作区或全屏时临时隐藏 Overlay。
- “桌面显示”页面新增“视频全屏时隐藏监测”开关和详细说明；开启后普通应用全屏保持显示，媒体状态不确定时保持显示。
- 视频全屏检测使用独立后台音频会话快照，不增加渲染循环硬件查询；关闭开关时不启动检测线程。
- 游戏路径、可执行文件特征或前台持续帧渲染确认游戏后，Overlay 优先保持显示。
- 未知全屏程序先保持显示并等待识别，避免游戏启动和加载阶段被立即误隐藏。
- 自动隐藏期间前台 PID 与 ETW 帧检测继续运行，切换到游戏后可以自行恢复。
- 自动隐藏不修改用户手动显示/隐藏意图；设置面板打开时保持可见。
- 窗口化全屏 / 无边框全屏识别到游戏目标后，外部透明 Win32 Overlay 会切到游戏所在显示器的完整 `rcMonitor`，并周期性重申 `HWND_TOPMOST`。
- 受保护游戏即使只能读取 exe 名、读不到完整路径，也可继续走强游戏身份识别；ETW 强游戏目标会刷新游戏显示保持状态。
- Overlay 不再设置跨进程 owner，避免游戏退出、锁屏或休眠时由 Windows 连带销毁；游戏态仍使用完整显示器区域并提高置顶重申频率。
- 休眠前清理遗留 owner，唤醒后恢复工具窗口、穿透、不可激活和置顶样式，并重新发布托盘图标。
- Overlay 主窗口意外失效时会重建透明宿主窗口和 DirectX/ImGui 后端，不再保留无响应的后台进程。
- 普通浏览器、聊天、启动器、编辑器等明确桌面应用全屏或最大化时仍会清掉游戏显示保持状态并临时隐藏。
- Wallpaper Engine 和 ChatGPT/Codex 等桌面图形程序即使持续呈现或位于游戏库目录，也不会作为 ETW 游戏目标。
- 已确认游戏短暂后台运行时，仅刷新该游戏的保持时间，绝不把前台资源管理器、启动器或聊天程序写成“最近游戏”。
- 低 FPS 提醒使用真实经过时间累计；睡眠、唤醒或长时间界面暂停不会提前触发提醒。
- 诊断摘要新增 `Game overlay display`、目标 PID、显示原因、Overlay host rect 和 owner 句柄，用于区分目标识别失败与窗口层级压制。
- 控制中心状态卡片使用动态高度，高 DPI 下不再出现文字和边框重叠。
- 设置中心打开时使用普通窗口层级，不再始终覆盖其他应用；关闭后恢复 Overlay 置顶。
- 托盘图标菜单新增“仅桌面显示”勾选开关，并立即保存配置。
- G815LR 插电融合估算使用 `1.0218875 × 原估算 + 25.8991W` 转换为插座端功耗。
- 新曲线来自 250ms 连续记录与电力表视频，按传感器样本年龄补偿约 1.5 秒后，对低负载和高负载稳态簇共同拟合。
- 游戏加载、场景切换、退出以及明显时间错位样本不加入校准拟合。
- 真实输入、真实整机传感器和电池放电来源不使用插座校准。
- “提醒与功耗”页面可启动 250ms 周期的 CSV 功耗记录。
- CSV 保存整机估算、时间戳、来源、置信度、CPU/GPU、充放电、FPS 和游戏状态。
- 开始实测记录后，即使设置中心保持打开，CPU/GPU 等重传感器也会继续刷新，不再把开始记录前的缓存值重复写满 CSV。
- 功耗拟合所需的 CPU/GPU 功耗与 LHWM 风扇值改为后台快速采集，不再由主界面线程同步读取整套传感器。
- CSV 主时间轴保持每 250ms 写入，不会再被耗时约 2 秒的 LHWM/ASUS WMI 查询阻塞。
- CSV 新增 `raw_system_power_w`、`fusion_internal_w` 和 `fusion_outlet_calibrated_w`，用于分离模型原始误差、插座校准误差和平滑延迟。
- CSV 新增 `sensor_sample_sequence` 和 `sensor_sample_age_ms`；同一传感器样本被连续写入时可被明确识别，不会误当成多次新测量。
- 每次开始新记录都会清空上一会话的传感器时间戳；首个新快照完成前，估算与 CPU/GPU 字段留空。
- 记录文件位于发布程序旁的 `PowerComparisonRecords` 文件夹，便于与电力表视频一起交付分析。
- 路径创建、CSV 打开和目录打开均使用 Unicode 接口，中文项目路径不会再产生乱码。
- v1.10.14 已产生的乱码文件保留，不自动删除。

不要改变 Overlay 本体的既有视觉风格，尤其不得破坏“游戏加加”横向布局。此次设置界面美化没有修改 Overlay 配色和核心渲染布局。

## 下一阶段核心目标

1. 继续优化整机功耗估算模型，提高不同负载、插电和电池状态下的准确性。
2. 分析真实整机功耗、AIDA64 共享内存、Windows Battery、CPU/GPU 功耗及传感器融合之间的误差。
3. 优化模型校准、平滑、置信度和来源选择，避免跳变及错误估算。
4. 不设置人为功耗上限，保留无限制整机功耗模型。
5. 优化性能、稳定性、资源占用和交互延迟时，必须先诊断再修改。

建议先根据同一时间轴对齐以下数据：

- AIDA64 整机或相关功耗字段。
- Windows 电池充放电功率和交流电状态。
- CPU Package、GPU Board/Chip 功耗。
- 已知组件功耗和融合模型输出。
- 数据来源状态、采样间隔、置信度和来源切换事件。

重点检查来源切换时的突变、插电状态下电池辅助供电、低负载基线漂移、传感器失效回退和不同采样周期造成的相位误差。

## 修改和交付规则

- 遵守 `.codexignore`。
- 配置 key 尽量保持向后兼容。
- 不删除旧版本；交付前将上一版放入“旧版本归档”。
- 每次程序修改后执行 Release build。
- 未明确要求时不要运行或发布正式程序。
- 编译完成后把新版 `overlay.exe` 同步到“当前版本\发布程序”。
- 正式交付时更新“当前版本\源代码.zip”。
- 每次交付递增版本号，并在文件名中附带日期和时间。
- UI 自动检查使用 `FPSOVERLAY_UI_QA` 测试构建，避免初始化硬件监控和触发提权；正式 Release 不定义该宏。

## 最近验证结果

- `v1.10.49` 根据 2026-07-22 多次 shadPS4 实测日志修复游戏内不显示 Overlay：ETW/FPS/报告正常，故障是 shadPS4 强游戏身份缺失与 Vulkan 无边框顶层 HWND 切换没有触发宿主重置。
- `shadPS4.exe` 已纳入强游戏识别；Overlay 宿主现在比较显示器矩形、目标 PID 和 HWND，新游戏窗口会执行一次不抢焦点的置顶切换。
- v1.10.49 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 运行 4 秒保持响应并以代码 0 退出。
- v1.10.49 Windows `FileVersion` 为 `1.10.49.0`，`ProductVersion` 为 `v1.10.49 (2026-07-22 18:57)`；正式 Release 未启动。
- `v1.10.48` 根据真实日志修复 `ACE-Helper.exe` 被最近目标保持误认并生成 5 秒无 FPS 报告的问题；已生成的历史 CSV 保留不删。
- 用户实测 v1.10.47 从 2026-07-17 00:15 休眠至 13:04 后仍由同一进程继续运行；托盘在 Shell 返回错误 1008 后自动重试恢复，LHWM 15 秒延迟恢复并应用新鲜硬件快照。
- 最新真实游戏报告 `SilverStarGameWeGame.exe` 时长 20 分 57 秒，共 1254 个逐秒样本，功耗覆盖率 100.0%，估算耗电量 0.068968 度。
- v1.10.48 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 运行 4 秒保持响应并以代码 0 退出。
- v1.10.48 Windows `FileVersion` 为 `1.10.48.0`，`ProductVersion` 为 `v1.10.48 (2026-07-17 13:41)`；Release 输出为 `overlay_v1.10.48_20260717-1341.exe`。
- `v1.10.47` 完成对抗性审查修复：PawnIO 提权临时文件、未知高 FPS 假游戏、恶意/过大历史 CSV、超长会话统计、电池 IOCTL 退出延迟、CSV 公式注入、配置完整性、报告覆盖和 Unicode 路径均已加固。
- v1.10.47 长会话曲线使用有界降采样，但统计、功耗覆盖率和用电量基于全量逐秒样本；“1% Low”明确标注为逐秒样本口径。
- v1.10.47 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；最终 QA 运行 4 秒保持响应，内置自检通过并以代码 0 退出。
- v1.10.47 Windows `FileVersion` 为 `1.10.47.0`，`ProductVersion` 为 `v1.10.47 (2026-07-16 23:25)`，Release/QA manifest 同步为 `1.10.47.0`。
- v1.10.47 Release 输出为 `overlay_v1.10.47_20260716-2325.exe`，发布目录根部 `overlay.exe` 与版本化 EXE 均已同步。
- `v1.10.46` 将游戏报告页和新 CSV 的耗电量单位由 `kWh` 改为“度”，内部 Wh 梯形积分与数值保持不变。
- 最新实测 CrimsonDesert 报告在 QA 页面显示 `0.103370 度`；旧 `(kWh)` CSV 无需迁移即可继续查看。
- v1.10.46 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过，Release SHA256 为 `F7A6AC2AD9659E313C7CBDE888F1EE1A4E8D06C905FD13832CF9C04D1EB3F1B3`。
- 发布目录已生成 v1.10.46 版本化 EXE 和 Windows ZIP；根部 `overlay.exe` 因用户正在运行 v1.10.44 而保持旧版，未强制结束进程。
- `v1.10.45` 参考游戏加加公开界面，将设置中心升级为窄侧栏、高密度石墨监控控制台；没有复制品牌素材或修改 Overlay。
- v1.10.45 使用 5 份真实 CSV 复核八个页面、历史 4 行、长时长列、五项摘要卡、曲线和硬件快照，未发现文字或控件遮挡。
- v1.10.45 修正 FPS 阈值、监控 GPU 和电池辅助供电满宽控件的标签裁切；报告长会话时长不再侵入平均 FPS 列。
- v1.10.45 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过，Release SHA256 为 `5EDD32B88CD1F92092884D41010441D4EE8A4293FE38DD375A061E8B56340BF9`。
- v1.10.44 已归档到 `旧版本归档\2026-07-16_2019_v1.10.44_GamePP界面升级前`。
- `v1.10.44` 将历史表高度改为字体驱动，在 150% 高 DPI 下完整显示 4 条双行历史记录。
- v1.10.44 的历史列宽、摘要布局、文件行、指标卡列数和卡片高度均按实际字体尺寸计算。
- `v1.10.44` 使用 5 份真实 CSV 完成 QA 首屏与下半部滚动检查，文字、按钮、指标卡、曲线和硬件信息无遮挡。
- v1.10.44 Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过，Release SHA256 为 `B776094B335C04A7F7522CD7B08F2A88064275943E6F684325714687FEDFBF76`。
- 用户退出旧版管理员进程后，发布目录根部 `overlay.exe` 已同步并核对为 v1.10.44。
- v1.10.43 已归档到 `旧版本归档\2026-07-16_1950_v1.10.43_报告遮挡修复前`。
- `v1.10.43` 根据用户 150% 高 DPI 实机照片修复报告页过度拉伸、整行亮蓝选中、覆盖率长条和指标说明裁切。
- v1.10.43 使用同一组五份真实历史 CSV 完成 QA 复查；摘要、当前行、文件操作和五张指标卡均完整显示。
- `v1.10.43` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过。
- v1.10.43 Release 输出为 `overlay_v1.10.43_20260716-1926.exe`，SHA256 为 `A0A875B952EC36DA677FD6967C8D69FEBD11FAF15381C7EC1DD74D3AAA414CBD`。
- v1.10.42 已归档到 `旧版本归档\2026-07-16_1922_v1.10.42_报告界面密度修复前`。
- `v1.10.42` 完成设置中心和游戏报告查看界面升级；正式逻辑、会话采样、CSV 和 Overlay 绘制未修改。
- v1.10.42 使用五份真实历史 CSV 完成 QA 视觉检查；深色标题栏、八页导航、历史选中态、报告摘要与指标卡均正常显示。
- `v1.10.42` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 连续运行 5 秒保持响应。
- v1.10.42 Release 输出为 `overlay_v1.10.42_20260716-1905.exe`，SHA256 为 `90E5C868A9C2B5CD640DC5524BD2A04258A88879893929EF436F5EBE1638636C`。
- v1.10.41 已归档到 `旧版本归档\2026-07-16_1854_v1.10.41_整体界面升级前`，归档包含当时的源码、发布目录和源码包。
- `v1.10.41` 在现有“游戏报告”页新增最新 100 份 CSV 历史列表，支持后台读取并复用现有统计卡和十种曲线。
- v1.10.41 目录扫描、摘要读取和完整 CSV 解析均位于可停止后台线程；加载序号防止过期结果覆盖新会话。
- `v1.10.41` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 运行 5 秒保持响应，自检通过并以代码 0 正常退出。
- v1.10.41 Release 输出为 `overlay_v1.10.41_20260716-1829.exe`，SHA256 为 `0C4A5D76AAE481C429526C9E53160A9922CE07E2D3DC552EBA99472918B2553D`。
- v1.10.40 已归档到 `旧版本归档\2026-07-16_1818_v1.10.40_历史记录功能前`，其中保留五份用户实测 CSV。
- `v1.10.40` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；QA 名称分类及既有报告自检运行通过并以代码 0 正常退出。
- v1.10.40 Release 输出为 `overlay_v1.10.40_20260716-1758.exe`；用户正常退出 v1.10.39 后，发布目录根部 `overlay.exe` 已同步并核对为 v1.10.40。
- v1.10.39 第二轮实测确认：没有新增 `explorer.exe` 会话；《绝地潜兵 2》1,556 条样本中硬件与功耗有 1,555 条有效，功耗覆盖率 99.9%，报告自动打开时机正常。
- 第二轮实测发现 `GameGuard.des` 被误记为 6 秒会话；v1.10.40 将 GameGuard、GameMon、Easy Anti-Cheat、BattlEye 和常见受保护游戏引导程序加入现有非游戏排除表。
- v1.10.39 已归档到 `旧版本归档\2026-07-16_1757_v1.10.39_GameGuard误识别修复前`，归档保留五份用户实测 CSV。
- `v1.10.39` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Release 输出为 `overlay_v1.10.39_20260716-1651.exe`。
- v1.10.38 实测生成两份 `explorer.exe` 假会话；v1.10.39 通过 `FeatureContext` 的非游戏目标标记阻止已知桌面进程、系统 Shell 和程序自身启动报告会话。
- v1.10.38 实测真实《鸣潮》报告有 4,293 条样本，但硬件指标仅前 4 条有效；根因是报告自动打开后设置中心暂停了异步硬件轮询。v1.10.39 在报告候选/记录期间继续原有异步轮询，并拒绝将过期融合功耗计入覆盖率和能耗。
- 游戏 PID 直接切换时不再自动打开旧报告，避免同一 Overlay 窗口切到设置中心导致新游戏内监控消失；旧报告仍会完成和保存。
- QA 实际运行 5 秒保持响应，桌面目标排除、过期估算功耗和游戏切换不弹窗自检通过，并通过程序退出命令以代码 0 结束；v1.10.39 正式程序未启动。
- 修改前版本已归档到 `旧版本归档\2026-07-16_1648_v1.10.38_实机报告修复前`，其中保留三份用户实测 CSV。
- `v1.10.38` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Release 输出为 `overlay_v1.10.38_20260716-1451.exe`。
- 新增 `GameSessionReportFeature` 并替换旧游戏峰值 Feature；会话稳定 2 秒开始、PID 切换/进程退出/目标丢失 5 秒结束，更新顺序位于 `LaptopPowerFeature` 之后。
- QA 自动验证统计、N/A 排除、1% Low、梯形能耗、短局/30 秒自动打开阈值、PID 切换、上一局保留、关闭清 activeSession 和中文路径异步 CSV。
- 当前自动 QA 未启动正式发布程序；真游戏退出、休眠中退出和实际/估算功耗来源显示仍需用户按 `TESTING.md` 实机确认。
- 源码差异未触及游戏加加 `drawSeg()`、Steam、垂直或水平 Overlay 的指标顺序和绘制样式。
- `v1.10.37` Release 和 `FPSOVERLAY_UI_QA` 均编译通过；Release 输出为 `overlay_v1.10.37_20260715-1911.exe`。
- CPU 温度 WMI 查询改为后台工作线程，主线程只发出合并请求并应用结果；WMI 枚举单次等待上限为 500ms。
- CPU/GPU LHWM 频率读取已并入现有后台硬件快照，主线程不再直接进入 LHWM 读频调用；LHWM 不可用时仅保留快速的 Windows CPU 频率回退。
- 源码差异未触及游戏加加主绘制块、七个设置页面、指标顺序或绘制样式；正式 Release 未在交付过程中启动。
- `v1.10.36` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Windows `FileVersion` 为 `1.10.36.0`，`ProductVersion` 为 `v1.10.36 (2026-07-14 23:35)`。
- v1.10.36 托盘恢复改为持续退避重试，每次重新添加重建通知区数据，并以原子窗口句柄消除主线程/托盘线程的数据竞争。
- v1.10.36 增加单实例互斥；QA 双启动确认第二个实例以代码 0 退出，第一个实例保持运行并可干净退出。
- v1.10.36 前台识别每 250ms 只构造一次进程快照，游戏目标与桌面显示判定复用 PID、exe、路径和全屏结果。
- v1.10.36 配置保存与 LHWM 状态锁分离，临时文件先验证再替换，失败保留脏状态继续重试；诊断导出显存路径的数据竞争已修复。
- v1.10.36 未修改 Overlay 指标、七个设置页面、游戏加加绘制块、指标顺序和绘制样式；正式 Release 未在交付过程中启动。
- 2026-07-15 实机休眠唤醒同步：唤醒后由自启动机制启动 `v1.10.36`，日志记录 `App start`、LHWM 初始化成功，随后《鸣潮》游戏目标、Overlay 宿主和 FPS 数据均恢复正常。
- 本次实机结果证明“唤醒后自动启动并恢复监测”可用；由于休眠前没有运行同一份 `v1.10.36` 正式进程，尚不能证明“原进程存活并仅恢复托盘图标”。
- 休眠前日志中 v1.10.35 的 `Tray icon restore retries exhausted` 属于旧版本历史记录，不作为 v1.10.36 的验证结果。
- `v1.10.35` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Windows `FileVersion` 为 `1.10.35.0`，`ProductVersion` 为 `v1.10.35 (2026-07-12 18:28)`。
- v1.10.35 游戏目标改为最终稳定后统一发布：未知前台程序不能直接抢占，已确认目标失证据保留 3 秒，不同目标需稳定 1.5 秒再切换；`KRSDKExternal`、崩溃报告器和常见 CEF 子进程已排除。
- v1.10.35 托盘恢复优先修改现有图标，重新添加失败时按 1/3/8 秒重试；500ms 内重复的主窗口/托盘恢复消息会合并。
- v1.10.35 传感器诊断改为 Unicode 路径和 UTF-8 BOM，写入前清除 LHWM 字符串中的内嵌 NUL；未启用的旧上游 WinHTTP 更新检查代码已删除。
- v1.10.35 QA 合成休眠/唤醒后 4 个窗口全部响应，托盘只记录一次成功恢复，15000ms 冷却及随后恢复轮询均已确认。
- 与 v1.10.34 归档逐字符比较，游戏加加主绘制块均为 12827 字符，SHA256 均为 `5BD6BB6A6901FEA9DB0AB16AA87DF6E18E012858F83765CA9907D94467DA8EC2`。
- `v1.10.29` Release 和 `FPSOVERLAY_UI_QA` 均已成功编译。
- `v1.10.30` Release 和 `FPSOVERLAY_UI_QA` 均已成功编译；QA 设置界面进程启动五秒后正常关闭，正式发布程序未在交付过程中启动。
- `v1.10.31` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过，并生成私有 PDB。
- `v1.10.32` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Windows 文件版本、产品版本和两个 manifest 均已同步。
- `v1.10.33` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Windows `FileVersion` 为 `1.10.33.0`，`ProductVersion` 为 `v1.10.33 (2026-07-12 13:47)`。
- `v1.10.34` Release 和 `FPSOVERLAY_UI_QA` 均以 `/W4 /permissive- /Zi` 无警告编译通过；Windows `FileVersion` 为 `1.10.34.0`，`ProductVersion` 为 `v1.10.34 (2026-07-12 13:59)`。
- v1.10.34 新增默认 `F9` 布局循环快捷键，复用现有热键录制与原子保存。
- v1.10.34 设置和托盘新增“复制诊断摘要”，只将当前内存状态写入 Unicode 剪贴板，不扫描硬件也不写文件。
- v1.10.34 休眠唤醒恢复状态为正在恢复/已恢复/45 秒超时，通过托盘通知与设置状态轨显示；原 15 秒 LHWM/NVML 冷却保持不变。
- v1.10.34 QA 合成恢复消息正常返回，17 秒后进程仍存活且响应；日志依次记录恢复状态、15000ms 冷却和 `polling resumed after power recovery`。
- 与 v1.10.33 归档比较，游戏加加主绘制块均为 238 行且零差异；七个设置页、指标顺序和绘制样式未变。
- v1.10.33 新增内存中游戏峰值 Feature，只记录 CPU/GPU 最高占用、温度和功耗；目标切换、退出游戏或关闭功能时清零。
- v1.10.33 FPS 颜色阈值可选自定义，默认关闭；关闭时完全沿用 v1.10.32 的颜色逻辑。
- v1.10.33 电池百分比和充电/插电/电池供电状态来自 `GetSystemPowerStatus`；Overlay 开关默认关闭，开启后作为功耗扩展末尾项。
- 与 v1.10.32 归档对比，游戏加加主绘制块仅增加 FPS 颜色选择的两行；原有 235 行、指标顺序和 `drawSeg()` 样式不变。
- v1.10.33 QA 启动 5 秒后进程存活且响应；正式 Release 未在交付过程中启动。
- v1.10.32 平均 FPS 使用 60 个固定内存样本，每秒最多取一次；目标 PID 变更或清空时重置，低 FPS 提醒仍使用实时值。
- v1.10.32 LHWM 快照新增样本年龄，超过 `max(5000ms, 3×refreshMs)` 时设置状态轨显示“数据延迟”；不自动隐藏 Overlay 指标。
- v1.10.32 托盘新增“重新扫描传感器”，通过主线程排队现有 LHWM 后台初始化，并允许手动恢复已隔离的传感器会话。
- v1.10.32 QA 启动 5 秒后进程存活且响应；普通关闭请求按托盘常驻逻辑隐藏，本次随后仅强制结束 QA 测试进程，正式程序未启动。
- 与 v1.10.31 归档对比，游戏加加绘制块仍为 236 行，仅 FPS 数值来源从 `gameFps` 替换为 `displayFps`，分段、顺序和绘制样式未变。
- 便携脚本和 MSBuild 项目均显式把编译器 PDB 定向到 `build` 子目录；源码根目录不会再残留 `vc140.pdb`，源码包不包含 PDB 或其他构建目录产物。
- v1.10.31 QA 按本次进程 PID 合成发送挂起与自动恢复消息：窗口消息均正常返回，17 秒后进程仍存活且响应，15 秒冷却结束后日志出现 `polling resumed after power recovery`，并可通过托盘退出命令正常结束。
- v1.10.31 QA 配置退出保存没有再出现 `Atomic config save failed`；启动日志和 Windows 文件属性均为 `v1.10.31 (2026-07-11 13:55)` / `1.10.31.0`。
- 自审逐行比较 v1.10.30 与 v1.10.31 的游戏加加绘制段共 207 行，内容完全一致；七个设置页面编号仍为 `01`–`07`。
- 实机 v1.10.28 日志确认 Wallpaper Engine 因 Steam 库路径被误认为强游戏；v1.10.29 已在强游戏与 ETW 自动候选两层排除明确桌面程序。
- QA 实机 ETW 会话确认 Wallpaper Engine 和 ChatGPT/Codex 都不会成为 FPS 目标，且没有 owner 更新失败。
- 完整发布日志确认 v1.10.26 的跨进程 owner 会在 owner 窗口销毁后造成 Overlay HWND 失效，随后累计产生 `452747` 条 owner 更新失败。
- QA 合成休眠/唤醒验证后主窗口和托盘窗口均存活；主窗口保持 `ToolWindow`、无 `AppWindow`、无 owner，手动隐藏状态不会被唤醒覆盖，并可通过托盘命令正常退出。
- `power_comparison_20260623-161055.csv` 共 713 条、178.25 秒，所有间隔为 250–266ms，视频长度为 177.656 秒。
- 对齐后的最佳传感器时间补偿约 1.5 秒；稳态区间为视频约 16–54 秒和 76–168 秒。
- 旧公式低负载平均高估约 10.5W，高负载平均低估约 1.4W，总体稳态 MAE 约 6.8W。
- 新公式低负载 MAE 约 4.4W，高负载 MAE 约 5.2W，总体稳态 MAE 约 4.9W。
- v1.10.16 实机记录 `power_comparison_20260623-144638.csv` 的功耗数值已真实变化，但 90.125 秒仅写入 44 条，平均间隔 2049ms，证明同步传感器读取阻塞了 250ms 时间轴。
- v1.10.17 已将记录所需的核心功耗采集移到后台；即使后台样本尚未更新，CSV 仍按 250ms 写入，并通过样本序号和年龄标记数据新鲜度。
- `power_comparison_20260623-142811.csv` 共 511 条、127.718 秒；对应视频为 128.453 秒。
- 该 CSV 的 CPU Package 全程为 `60.139W`、独显全程为 `13.886W`，确认 v1.10.15 在设置中心记录时冻结了传感器输入。
- 视频中的电力表约在 `127.6W–160.3W` 波动，因此本轮没有把失真的时间配对点加入线性拟合，原 G815LR 校准公式保持不变。
- 七个设置页面、常用窗口尺寸和键盘焦点已完成代码与构建检查。
- Windows 界面自动检查组件缺少内部模块，本轮未能抓取 QA 窗口截图；未改用正式程序代替。
- 正式发布程序没有在交付过程中启动。
- `FEATURES.md` 和 `TESTING.md` 已更新到 `v1.10.36`。

`README.md` 在 `.codexignore` 中，因此本轮没有改写；以 `HANDOFF.md`、`FEATURES.md`、`TESTING.md` 和实际源码为准。
<!-- 2026-06-28 v1.10.20: Fixed multi-GPU sensor binding. Stale Intel gpuCoreFreqPath can no longer force the overlay to monitor an iGPU when a discrete GPU has richer temperature/VRAM/power telemetry. Current release config is set to selectedGpu=1 and gpuCoreFreqPath=/gpu-nvidia/0/clock/0. -->
<!-- 2026-06-28 v1.10.21: Fixed game stutter after monitoring starts by moving normal LHWM/NVIDIA sensor polling off the render/UI thread. Main loop now schedules async hardware polling and applies completed snapshots, preventing periodic one-second sensor-query stalls. v1.10.20 archived before the change. -->
<!-- 2026-06-29 v1.10.22: Fixed borderless/windowed-fullscreen game monitoring. Target PID selection no longer switches to known desktop/launcher helper processes such as Steam WebHelper, WeGame browser, Codex, or Clash; confirmed strong-game processes can be recovered from ETW auto target and kept briefly during foreground-window jitter. Ordinary fullscreen desktop apps still use desktop-only hiding. -->
<!-- 2026-06-29 v1.10.23: PresentMon-style target selection pass for Delta Force / borderless fullscreen. Strong game identity now explicitly includes DeltaForce executables and path markers. ETW auto target with strong game identity can override foreground helper windows unless the foreground is a known desktop app in fullscreen/maximized state. Recent confirmed game target is kept with rolling refresh to avoid borderless fullscreen foreground jitter clearing FPS. -->
<!-- 2026-06-29 v1.10.24: Protected-game target retention fix. Recent-game and target-alive checks no longer treat ERROR_ACCESS_DENIED from OpenProcess as process exit, preventing ACE/protected Delta Force processes from clearing the FPS target while ETW evidence is still active. Release and FPSOVERLAY_UI_QA builds passed; formal release app was not launched by Codex. -->
<!-- 2026-06-29 v1.10.25: Borderless/windowed-fullscreen display path fix. Confirmed game targets now drive a separate game-overlay display state, protected-game identity can match on exe name even when full paths are unavailable, and the transparent Win32 overlay switches from work-area coverage to the game monitor rcMonitor with periodic HWND_TOPMOST reassertion. Ordinary known desktop fullscreen/maximized apps still clear the game display state and hide in desktop-only mode. Release and FPSOVERLAY_UI_QA builds passed; formal release app was not launched by Codex. -->
<!-- 2026-06-30 v1.10.26: Added a non-injection owned-popup display path for borderless/windowed-fullscreen games. When a confirmed game target has a visible top-level window, the transparent overlay temporarily sets that game window as its popup owner, uses the game monitor rcMonitor, and reasserts HWND_TOPMOST every visible game frame. Owner is detached when leaving game state, when ordinary fullscreen apps hide monitoring, or when live settings open. Release and FPSOVERLAY_UI_QA builds passed; formal release app was not launched by Codex. -->
<!-- 2026-07-09 v1.10.28: Fixed the unresponsive taskbar icon after sleep/wake. Cross-process owner assignment was removed because Windows destroys owned windows with their external owner. Power-resume style/tray restoration and overlay-host recovery were added. Release and FPSOVERLAY_UI_QA builds passed; synthetic QA suspend/resume preserved both windows and the formal release app was not launched by Codex. -->
<!-- 2026-07-10 v1.10.29: Fixed false game targets from Wallpaper Engine and ChatGPT/Codex, preserved the actual game PID while desktop helpers take foreground, and changed low-FPS alert duration to real elapsed time. Release and FPSOVERLAY_UI_QA builds passed; formal release app was not launched by Codex. -->
<!-- 2026-07-10 v1.10.30: Fixed post-sleep overlay crashes recorded in NVIDIA nvml.dll. LibreHardwareMonitor/NVML calls are now serialized, suspended before sleep, and delayed for 15 seconds after resume so the GPU driver can recover. Auto-start reconciliation now verifies the task's real executable path instead of trusting only config.ini. -->
<!-- 2026-07-11 v1.10.31: Code-review hardening. LHWM workers are joinable and COM-initialized, native vendor faults are quarantined, resume rescans honor cooldown, DX11 device loss is detected and retried, battery and CSV I/O moved off the render thread, config saves are atomic, logs rotate at 16 MiB, and Release/QA retain private PDBs with warning level 4. Final Release/QA builds passed without warnings. PID-scoped synthetic suspend/resume QA remained responsive through the full 15-second sensor cooldown and exited cleanly; the formal release app was not launched by Codex. -->
<!-- 2026-07-12 v1.10.32: Added an optional rolling 60-second average FPS display in the existing FPS slot, LHWM sample-age tracking with a delayed-data status, and a tray command for background sensor rescanning. Game++ segment order/style remains unchanged. Release and UI-QA builds passed without warnings; the formal release app was not launched by Codex. -->
<!-- 2026-07-12 v1.10.33: Added in-memory per-game CPU/GPU peaks, optional configurable FPS color thresholds, and optional Windows battery percentage/power-state display. Game++ keeps its existing segment order and drawing style; defaults preserve the v1.10.32 appearance. Release and UI-QA builds passed without warnings; the formal release app was not launched by Codex. -->
<!-- 2026-07-12 v1.10.34: Added a configurable layout-cycle hotkey, in-memory diagnostic-summary clipboard copy from settings/tray, and sleep-resume recovery notifications driven by fresh LHWM snapshots with a 45-second timeout. The 15-second NVML cooldown and Game++ drawing block remain unchanged. Release and UI-QA builds passed; synthetic resume QA stayed responsive. -->
