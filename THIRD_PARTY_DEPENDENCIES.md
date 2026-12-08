# 第三方依赖锁定清单

## BrimDeck 组件（v1.10.79）

- 来源：`https://github.com/MoFeng2223/BrimDeck`，固定提交 `01e8bb7077245cc933b032c635409b283597faf2`，源码位于 `third_party/BrimDeck`。
- 许可证：Apache-2.0，组件内保留 `LICENSE` 和 `ThirdPartyNotices.txt`；系统监控页来自 ftop，MIT 许可。组件和 .NET 运行时的其他依赖许可见其第三方声明和发布文件。
- 本地唯一源码改动：`App.xaml.cs` 在带 `--fpsoverlay-companion` 时不自动迁移已有 BrimDeck 自启动注册路径。原有音乐、AI、监控和配置模块未改。
- 构建：官方 .NET 10 SDK 10.0.403，`dotnet publish src/BrimDeck/BrimDeck.csproj -c Release -r win-x64 --self-contained true -p:PublishReadyToRun=false -p:SourceRevisionId=01e8bb7077245cc933b032c635409b283597faf2`。SDK 使用微软发行元数据的 SHA-512 验证。其 NuGet 依赖及运行时仍依赖包源和 SDK 解析，未建立完整锁文件。
- 本次组件 `BrimDeck.exe` SHA-256：`97831D41D39755FCF05FA4414CDA86E6B26EC6489CD951D1E75DBAFF43C90AD4`；`BrimDeck.dll` SHA-256：`E8B35D26C67CC0FB3A3FB5FDACDF3F7F0C09112A5D58A7D07DA303573319011D`。运行依赖不止这个 EXE，必须保留整个 `BrimDeck` 目录。版本信息中的提交号代表上游基线，本地修改另见上文。

本清单记录 v1.10.64 源码基线中实际随仓库保存或参与链接的第三方文件。本轮只建立基线，不升级依赖。CI 使用 `tools/verify-dependencies.ps1` 校验下列文件的 SHA-256。

## Dear ImGui

- 本地版本：`1.92.6 WIP`，`IMGUI_VERSION_NUM=19259`。
- 官方来源：https://github.com/ocornut/imgui
- 上游定位：本地 `imgui.h` 与提交 `d12b1a938e27b4b71f4d7ae0995f6681ae47b7a9` 完全一致；原始 FPSOverlay 仓库在提交 `8e6d0698f6068ddde8fccd65b28b77efe8bcc46d` 引入这组文件。
- 许可证：MIT，仓库内副本为 `libs/imgui/LICENSE.txt`。
- 来源限制：当前 vendored 目录中的全部 `.cpp` 并非都能对应到同一个已确认的 ImGui 上游提交，因此下面的文件哈希是本项目的权威构建锁。升级前必须先跑 Headless QA 和 UI-QA 基线。

| 构建文件 | SHA-256 |
| --- | --- |
| `imconfig.h` | `0B880A6CA2FC2B5FD3487ADB5F92AED8B147BDCC052FB926589EF45392963EED` |
| `imgui.h` | `3AFE47233372B7D6E02633CF6A42506BFA6C7FC9E2DB054577A669B62AF072E1` |
| `imgui_internal.h` | `A91E4A1F2489E8A14160A61665994D78F908A12A44EA980CEB0BD2B2DD1C953C` |
| `imgui.cpp` | `7D77F88CE384BA05134ACE6CE024AAE9598B3BB547F3D134A019BAB1098788A1` |
| `imgui_draw.cpp` | `187263391C9C7FF4EDE7C906A4D2C15F330692298DBD699ED6880BCD545CC93C` |
| `imgui_tables.cpp` | `502F9BEB872A39EE5C14AEB84F5E9998C19F3F067BD160D53B6E4A33581BBCFC` |
| `imgui_widgets.cpp` | `1B95214F2171AEEE621528B01A6EF358C1975B1CC991083560AD13F95540EDE0` |
| `imgui_impl_dx11.cpp` | `BB38A89C20DE197DFA8A892C7FC00C2B9AAB24B8FD438CBA2B557F49EA5FF509` |
| `imgui_impl_dx11.h` | `663B3A6A6C6CBA415819DD615048F51B03591F9EF4C472E28E3C7FD7F7610F0C` |
| `imgui_impl_win32.cpp` | `F81C667180B06516DA8060ED7A7CC63D632DFD5A8C0120D8337C606C7C13EC7B` |
| `imgui_impl_win32.h` | `2736595B8DE1E56871661D5D9B96DEEC567D35521746FBE2ADE8F0543ACDFD2B` |
| `LICENSE.txt` | `173506A2D6F7FB67990D257FB2507F188690ECA39060C39469AE7BEF43AAE2A3` |

`imstb_rectpack.h`、`imstb_textedit.h` 和 `imstb_truetype.h` 也由校验脚本锁定。

## LibreHardwareMonitor

- 本地版本：`0.9.6.0`，产品版本 `0.9.6+3d331e3370efb858411f19511373eff65a218701`。
- 官方发行版：`v0.9.6`，提交 `3d331e3370efb858411f19511373eff65a218701`。
- 官方来源：https://github.com/LibreHardwareMonitor/LibreHardwareMonitor
- 许可证：MPL-2.0；上游另有 `THIRD-PARTY-LICENSES`，发行审查时必须一并核对。
- `LibreHardwareMonitorLib.dll` SHA-256：`6EBC194316536BA61AF5BE24508AD9FCBB2ECC685E716C12E787C79530F66BF0`。

## lhwm-wrapper / lhwm-cpp-wrapper

- 本地托管 DLL 版本：`1.0.7`，产品版本 `1.0.7+c70b735c6cec123ee8a046ac4a0bc6c606f52cf0`。
- 上游来源：https://gitlab.com/OpenRGBDevelopers/lhwm-wrapper
- 原始 FPSOverlay 引入提交：`64dce03800f1a4990b0e07328bcb74558065d6ef`。
- 许可证状态：未确认。上游当前 `LICENSE` 和 `NOTICE.txt` 均为空文件，不能自行推断许可证；公开再分发前需由维护者确认授权。

| 文件 | SHA-256 |
| --- | --- |
| `lhwm-wrapper.dll` | `B54C24AFF0188B774ACF41C82312A6749557836B10D99F9A4FB4CD9B332516CC` |
| `lhwm-cpp-wrapper.h` | `B07C56D8B1091744CE499C5A4A01F2B9D59108B7659C512DCC118BD1D2ABB3BC` |
| `lhwm-cpp-wrapper.lib` | `D1F8F93883084D58010D38BB282AC3627474233567F86756E705350FCECE3230` |
| `mscoree.lib` | `F129F3A2357551025FCEFB3A8B5705B529B01B09A7C290A5C6316B553A053CE1` |

## PawnIO

- 内置安装器版本：`2.2.0.0`。
- 官方发行版：PawnIO.Setup `2.2.0`，提交 `c14a8567b881a92e54d26fe00d78491f67928a58`。
- 官方来源：https://github.com/namazso/PawnIO.Setup 和 https://github.com/namazso/PawnIO
- 许可证：PawnIO 驱动源码为 GPL-2.0 并带上游说明的 Pawn 模块例外；PawnIO.Setup 仓库未声明可识别的 SPDX 许可证，发行前仍需单独核对安装器授权。
- 安装器签名：`namazso.eu`，本地 Authenticode 校验为有效。
- `PawnIO_setup.exe` SHA-256：`1F519A22E47187F70A1379A48CA604981C4FCF694F4E65B734AAA74A9FBA3032`，与官方 2.2.0 Release asset digest 一致。

## PresentMon（实验性帧数据源与影子采集）

- 官方仓库：https://github.com/GameTechDev/PresentMon
- 固定发行版：`v2.4.1`，标签提交 `43bd033364154bd5eade7c11f6b0364a12380deb`。
- 许可证：MIT；本地副本为 `libs/presentmon/LICENSE.txt`。
- 集成方式：官方独立 Console x64 Release，通过目标 PID、唯一 ETW session 和 stdout v2 CSV 运行；未采用需要安装 PresentMon Service 的 API2/SDK 路径。
- 构建方式：上游 Console 可按官方 `BUILDING.md` 使用 Visual Studio 构建；本项目固定并随本地构建复制官方签名 Release 资产，启动前再次校验 SHA-256。
- `PresentMon-2.4.1-x64.exe` SHA-256：`D74183E7AE630F72CD3690BE0373ECBFDC6CBB86578148AAB8FA2A7166068F34`，与 GitHub 官方 Release API 的资产 digest 一致。
- Authenticode：本机校验为有效，签名者 `Intel Corporation`，证书指纹 `4B923D748E9EBE27252FDBA244342C1888A2D23E`。
- `LICENSE.txt` SHA-256：`4C949341B1893C8C6AD82F7FB4EEDF622CD1FD9C22A9AF8F19B2DAC19D1947B6`。
- 默认仍使用 Legacy ETW。用户选择 `telemetry.frame_source_mode=1` 后，PresentMon 仅在状态健康时参与正式 FPS、1% Low 和游戏报告，异常时自动回退 Legacy；模式 `2` 只进行双源影子对照，旧 `telemetry.presentmon_shadow_enabled` 仅用于配置迁移兼容。

## 更新流程

1. 先在独立分支更新一个依赖，不混合业务改动。
2. 更新版本、来源、许可证和每个锁定文件的 SHA-256。
3. 运行 `tools/verify-dependencies.ps1`、Release、UI-QA、Headless QA 和 `/analyze`。
4. 对 ImGui 更新补做设置中心与 Overlay 截图检查；对 LHWM/PawnIO 更新补做休眠唤醒和传感器失效测试。
