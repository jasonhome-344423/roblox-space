# Roblox Space

**把 Roblox 放进一个独立的 Windows 桌面里运行，再把画面串流回主桌面。**
Windows 11 x64 · 版本 1.0.3 · C17 / Win32

Roblox Space 是一个 Windows 桌面程序。它通过 [Duo](https://github.com/DuoStream/Duo) 建立一个独立的 Windows 桌面会话，在其中运行 Roblox Player，再用内嵌的便携版 [Moonlight](https://github.com/moonlight-stream/moonlight-qt) 把该桌面串流到主窗口。主窗口负责画面、操作与通知，独立桌面中的工作进程负责读取游戏日志、自动重连、截图选点和定时点击。

> 本项目与 Roblox Corporation 无任何关联。Roblox 是 Roblox Corporation 的商标。

---

## 功能

| 功能 | 说明 |
| --- | --- |
| 隔离桌面 | 在 Duo 建立的专用 Windows 桌面中运行游戏，主桌面不受影响 |
| 内嵌串流 | 自带便携 Moonlight，无需另装 Moonlight；支持鼠标、键盘直接操作 |
| 定点点击 | 截图选点后按 `F6` 开始/停止，每秒点击一次；分辨率变化后需重新选点 |
| 键盘输入 | 停止点击后可切换到键盘输入模式 |
| 掉线重连 | 确认游戏掉线后等待网络恢复并持续重连，退避上限 3 分钟 |
| 手机提醒 | 通过你自己的 Telegram 机器人推送状态 |
| 断网报警 | 每约 20 秒向 Healthchecks.io 发送心跳；整机断网时由云端判定并通知手机 |
| 安全退出 | `X` 关闭游戏、监测器、串流与 Duo；切到电池时全部退出 |
| 凭据保护 | Telegram Token / API Key 由 Windows DPAPI 加密保存在本机 |

## 系统要求

- Windows 11 x64（24H2 或更高，Duo 1.6.0 的要求）
- [Duo 1.6.0](https://github.com/DuoStream/Duo/releases/tag/v1.6.0)（需自行安装，本仓库不分发）
- Roblox Player（在隔离桌面内按官网流程安装）
- 运行期间保持接通电源

## 安装

普通安装只需要安装包，不需要开发工具：

1. 打开 [Releases](https://github.com/jasonhome-344423/roblox-space/releases/latest)，下载 `RobloxSpace-Setup.exe`；
2. 用同一次发布中的 `SHA256SUMS.txt` 核对文件哈希；
3. 双击安装，按向导完成；默认目录为 `%LOCALAPPDATA%\Programs\RobloxSpace`；
4. 打开桌面上的 **Roblox Space**，按 [安装说明](Installation-Guide.html) 完成首次配置。

> ⚠️ **安装包没有 Authenticode 数字签名**，Windows SmartScreen 可能提示「Windows 已保护你的电脑」。请先确认来源并核对 SHA256，再决定是否继续。哈希只能验证文件完整性，不能替代发布者签名。

完整的双语安装说明见 [`Installation-Guide.html`](Installation-Guide.html)（页面顶部可切换华语 / English）。

## 从源码构建

需要 Visual Studio Build Tools 2026（「使用 C++ 的桌面开发」）、Windows SDK 与 CMake 3.25+：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake -D BUILD_DIR=build -D OUTPUT_DIR=dist -D CONFIG=Release -P packaging/PackRelease.cmake
```

产物在 `dist/`：`RobloxSpace-Setup.exe`、源码备份 ZIP 与校验表。每次打包请使用新的输出目录。

**关于 Moonlight 运行时**：打包脚本会把 `runtime/Moonlight`（或 `app/runtime/Moonlight`）整体装入安装目录。本仓库只包含自有 C 源码，不包含这 100+ MB 的第三方运行时二进制；需要完整重打包时，请从 [Releases](https://github.com/jasonhome-344423/roblox-space/releases/latest) 下载 `RobloxSpace-Source.zip` 解压，或在 `app/runtime/Moonlight` 放入官方 Moonlight 6.2.0 便携包。

## 仓库结构

```
native/       C17 源码：主窗口、工作进程、重连、通知、安装器
tests/        单元测试与 fuzz 程序（CTest）
packaging/    打包脚本（CMake 打包 + 发布 ZIP 生成）
docs/         双语说明的可编辑源模板
CMakeLists.txt
Installation-Guide.html
```

| 静态库 | 职责 |
| --- | --- |
| `space_base` | Windows 基础工具、JSON、日志、重连状态机 |
| `space_workspace` | Duo 生命周期、Moonlight 画面、进程通信、游戏日志、输入 |
| `space_notifications` | Telegram 投递、Healthchecks 心跳、DPAPI 凭据存储 |
| `space_installation` | 安装包校验、部署与 Windows 注册 |

## 第三方组件与许可

本项目以独立进程方式启动**未修改的**官方 Moonlight 便携客户端，并随包分发 Qt 6.12.0 等运行库。所有组件的版权与许可归各自所有者；许可证原文与对应源码随 [Third-Party-Notices.zip](https://github.com/jasonhome-344423/roblox-space/releases/latest/download/Third-Party-Notices.zip) 一起发布。

主要组件：Moonlight PC 6.2.0（GPL-3.0）、Qt 6.12.0（qtbase / qtdeclarative / qtsvg）、FFmpeg、libplacebo、SDL3、OpenSSL、Opus、Detours、dav1d、Vulkan-Headers、Microsoft VC++ 运行库（专有可再分发组件）。

完整清单、原始下载地址与 SHA256 见发布包内的 `runtime/Moonlight/NOTICE.txt` 与 `licenses/materials.json`。摘要见 [NOTICE.md](NOTICE.md)。

## 重要提示与免责声明

- **自动化风险**：本程序提供定时点击与掉线自动重连。Roblox 服务条款禁止自动化/机器人操作，使用本程序可能导致账号被限制或封禁，风险由使用者自行承担。
- **无担保**：本软件按「现状」提供，不附带任何明示或默示担保，包括适销性与特定用途适用性。作者不对数据丢失、账号处罚、硬件或系统问题承担责任。
- **非官方**：本项目与 Roblox Corporation、Duo、Moonlight 项目均无隶属或背书关系。
- **仅限自有设备**：请在你自己拥有或获授权的设备上使用。

## 许可

本仓库自有代码以 [MIT License](LICENSE) 发布；第三方组件遵循其各自许可，见 [NOTICE.md](NOTICE.md)。
