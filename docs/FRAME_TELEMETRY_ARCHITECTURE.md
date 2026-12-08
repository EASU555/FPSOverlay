# 第二阶段 A：帧遥测架构与 PresentMon 影子模式

## 数据流

```text
Legacy ETW session/thread
  -> LegacyEtwFrameProvider
  -> immutable FrameProviderSnapshot (official)
                                      \
main telemetry/render thread ----------> immutable TelemetrySnapshot
                                      /       -> FeatureContext compatibility adapter
PresentMon console/reader thread       /        -> Overlay and game report (official only)
  -> PresentMonFrameProvider (shadow)

Legacy + PresentMon bounded frame queues
  -> main-thread batching
  -> bounded background JSONL writer
  -> TelemetryDiagnostics/PresentMonShadow
```

## 线程与所有权

- 旧 ETW consumer thread 是 `LegacyEtwFrameProvider` 累加器的唯一写线程；目标切换通过原子 generation 通知，不从 UI 线程修改累加器容器。
- PresentMon stdout reader thread 解析 v2 CSV、更新其独立统计和有界帧队列。它不调用 LHWM、WMI、PDH、ImGui 或 Feature。
- 主 telemetry/render thread 最多每 100ms 发布一个 `shared_ptr<const TelemetrySnapshot>`。帧直方图通过不可变共享所有权传递，不复制到每帧热路径。
- Overlay 与 Feature 仅消费不可变 Snapshot。现有 `FeatureContext` 暂时作为兼容适配层，未新增字段；游戏报告仍只接收 official Legacy 数据。
- 对照日志线程批量写 JSONL；队列最多 16384 行，单文件最多 64 MiB、最长两小时。渲染线程不执行文件写入。

## 接口

- `IFrameProvider`：统一 `Start`、`SetTarget`、`Stop`、状态读取、不可变快照读取和有界诊断样本提取。
- `FrameSample`：PID、交换链、单调时间、应用提交、显示/丢弃/重复状态、Present Mode、CPU Frame Time、GPU Busy/Wait、来源和质量。数据源不支持的字段保持 unavailable/unknown。
- `FrameProviderStatus`：运行/无数据/降级/错误/目标退出、样本与队列计数、CPU 时间、内存和停止耗时。
- `TelemetrySnapshot`：正式与影子帧快照、目标身份和第一批 CPU/GPU/内存/显存/功耗兼容指标；每项带来源、采样时间、有效性和质量。

## Legacy 兼容保证

- 原一秒窗口、`D3D9 > DXGI > DxgKrnl` 来源优先级、DxgKrnl 20 FPS 门槛、2.5 秒断档、0.5ms/2001 桶直方图和最慢 1% 平均帧时间算法均原样保留。
- Headless golden 固定 16ms DXGI 输入结果：FPS `62.5`、1% Low `62.5`、第二个完整窗口累计帧时间样本 `125`；长断档后正式 FPS 必须清零。
- `SelectOfficialFrameSnapshot()` 无条件返回 Legacy Snapshot。即使 PresentMon 正常或失败，也不会改变 Overlay、1% Low 和游戏会话报告。

## PresentMon 固定与隔离

- 来源：`GameTechDev/PresentMon` 官方 `v2.4.1`，commit `43bd033364154bd5eade7c11f6b0364a12380deb`，MIT。
- 使用官方 standalone Console；API2 需要 PresentMon Service，因此本阶段不采用。
- 启动前校验官方 x64 资产 SHA-256；哈希不符或文件缺失时进入 degraded/error，不启动进程。
- 启动参数固定目标 PID、stdout、QPC 毫秒、v2 metrics、帧类型、唯一 session name 和目标退出终止。未请求提权、未安装服务或驱动。
- 默认配置 `telemetry.presentmon_shadow_enabled=0`。关闭时不启动 PresentMon、不创建对照目录、不维护逐帧诊断队列。

## 对照输出

JSONL 包含 metadata、frame 和 window 三类记录：

- metadata：应用版本、Legacy/Shadow 算法版本、PresentMon 版本与 commit、目标 PID/进程。
- frame：脱敏单调时间、PID、交换链、来源、结果、质量、Present Mode、CPU/GPU/显示时长。
- window：两源状态、Legacy FPS、PresentMon App/Displayed FPS、两路 1% Low、样本数、交换链、丢弃/重复、绝对/相对差、队列、CPU/内存、快照发布时间与降级原因。

该目录与 `GameSessionReports` 完全分离，不进入正式游戏报告。

## 第二阶段 B 前置门槛

进入可选正式数据源前仍需真实游戏验证：DX9/11/12、Vulkan/OpenGL、多交换链、窗口/无边框/独占、切桌面、游戏崩溃、休眠恢复和反作弊环境。建议至少完成多场 30 分钟和一场 8 小时对照，并满足稳定区间 FPS 中位绝对误差不高于 1 FPS、PID 一致率至少 99%、无未回收进程/session、内存保持有界。未达到门槛前不得将 PresentMon 写入正式会话统计或设为默认源。
