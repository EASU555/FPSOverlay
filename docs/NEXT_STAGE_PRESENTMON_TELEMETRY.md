# 下一阶段 B：PresentMon 可选正式数据源设计

第二阶段 A 已建立 `IFrameProvider`、不可变 `TelemetrySnapshot`、Legacy ETW 适配和 PresentMon 影子模式，实际结构见 `FRAME_TELEMETRY_ARCHITECTURE.md`。本文只描述对照验证完成后的下一步；当前仍不改变 ETW FPS、1% Low 或游戏报告统计口径。

## 目标与边界

- 在不影响现有 Overlay 的前提下完成真实游戏双采集验证，达标后才增加“正式数据源”显式选择。
- 保留 Legacy ETW 完整回退，不自动混合两源，也不把影子结果悄悄写入旧报告。
- 不在采样线程调用 ImGui，不在渲染线程查询 LHWM/WMI/PDH，也不改变权限、自启、计划任务或驱动策略。

## 已完成的 IFrameProvider

当前窄接口已由 `LegacyEtwFrameProvider`、`PresentMonFrameProvider` 和 QA `FakeFrameProvider` 实现，核心字段包括：

```cpp
PID / swap chain / monotonic timestamp / app submit / displayed-dropped-repeated
/ Present Mode / CPU frame time / GPU busy-wait / source / quality / freshness.
```

- Legacy 无法提供的字段保持 unavailable/unknown，没有伪造显示帧或 GPU 时间。
- Provider 不持有 UI 或游戏会话对象；正式源选择由协调器单独决定。

## 已完成的不可变 TelemetrySnapshot

当前主线程以 `shared_ptr<const TelemetrySnapshot>` 发布，FeatureContext 仍是短期兼容边界。阶段 B 继续迁移消费者，但必须小步执行：

- `sequence`、`publishedAtTickMs`、发布耗时和目标身份。
- 正式/影子帧快照，以及第一批 CPU/GPU、内存/显存和功耗兼容指标。
- 每项值带 `available`、`source`、`quality` 和 `sampledAtTickMs`；新鲜度由当前单调时间计算，缺失值不以 0 冒充有效值。
- 主 telemetry/render thread 构造快照，以 `shared_ptr<const TelemetrySnapshot>` 原子发布。
- Overlay 和 GameSessionReport 的帧统计已从 Snapshot 适配；其他硬件字段仍经旧 `FeatureContext` 兼容路径传递。

阶段 B 优先迁移 FPS 显示、会话报告帧统计和诊断页；硬件 Feature 迁移另行分批，不在切换 Provider 时同时重写。

## 必须先完成的双采集验证

1. **影子模式**：使用现有实验开关采集足够样本；现有 ETW 继续驱动 UI。
2. **同目标对齐**：两路都按 PID、单调时间和游戏目标分段，目标切换时同时清空比较窗口。
3. **比较指标**：每秒 FPS 偏差、帧事件缺失率、P50/P95 帧时间、1% Low、目标切换延迟、CPU 时间和内存增长。
4. **异常场景**：窗口/无边框全屏、切桌面、启动器覆盖、两个游戏切换、休眠唤醒、游戏崩溃和反作弊环境。
5. **通过门槛**：稳定区间 FPS 中位绝对误差不高于 1 FPS；目标 PID 一致率至少 99%；8 小时内存有界；休眠和退出无遗留会话。
6. **分阶段切换**：先允许设置页选择 Provider，再让 PresentMon 成为新安装默认；保留 ETW 回退至少一个正式版本。

影子诊断只保存必要数值和 PID，不保存窗口文本、账号或网络数据。比较日志要有大小上限和明确清理策略。

## 阶段 B 实施顺序

1. 用真实游戏对照报告验证正确性、资源开销、休眠和退出行为。
2. 增加 `legacy_etw / presentmon` 显式正式源选择，默认仍为 Legacy。
3. 让 FPS、1% Low 和会话报告在同一局中只绑定一个正式 Provider；切换仅在新会话开始时生效。
4. PresentMon 运行失败时记录原因并确定性回退 Legacy，禁止自动混合窗口。
5. 完成一版真实用户灰度后再讨论默认值；权限、服务和 IPC 仍是独立安全项目。
