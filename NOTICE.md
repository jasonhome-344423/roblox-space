# Third-Party Notices / 第三方组件声明

本仓库中的自有代码遵循根目录 [LICENSE](LICENSE)（MIT）。随发布包分发的第三方运行库与组件**不在** MIT
覆盖范围内，各自遵循下列许可。The project's own source is MIT-licensed; bundled third-party runtimes are not.

Roblox Space 以**独立进程**方式启动未修改的官方 Moonlight 便携客户端，并在安装目录中随附 Qt 等运行库。
各组件保留原作者归属与许可；本文件是中英文摘要，**不代替**许可证原文。

完整的许可证原文、对应的第三方源码快照、原始下载地址与 SHA256，随每次发布以
[`Third-Party-Notices.zip`](https://github.com/jasonhome-344423/roblox-space/releases/latest/download/Third-Party-Notices.zip)
一同提供，解压后在 `licenses/` 与 `licenses/sources/` 下查看。运行时的 `NOTICE.txt` 位于
安装目录的 `runtime/Moonlight/NOTICE.txt`。

---

## Moonlight PC 6.2.0 — GPL-3.0

- 官方便携包：<https://github.com/moonlight-stream/moonlight-qt/releases/download/v6.2.0/MoonlightPortable-x64-6.2.0.zip>
- SHA256：`6f91d268b41ed5ca8066d9d7578dc403b8db190991ff48f00b1700465f8f7ebf`
- 对应源码：<https://github.com/moonlight-stream/moonlight-qt/releases/download/v6.2.0/MoonlightSrc-6.2.0.tar.gz>
- SHA256：`217afac54e4f8734f3d97b32cb8c8b46b677e87f25b77c945343dd06f359e189`
- 随包分发的 284 个官方文件已逐一核对，与上游原包一致。

## Qt 6.12.0 — 各模块 GPL / LGPL 选项不同

使用的模块：`qtbase`、`qtdeclarative`、`qtsvg`。内含第三方组件的许可与 `qt_attribution.json` 保留在 `licenses/Qt/`。

- <https://codeload.github.com/qt/qtbase/tar.gz/refs/tags/v6.12.0>
- <https://codeload.github.com/qt/qtdeclarative/tar.gz/refs/tags/v6.12.0>
- <https://codeload.github.com/qt/qtsvg/tar.gz/refs/tags/v6.12.0>

## 其他组件

| 组件 | 许可/说明位置 | 源码 |
| --- | --- | --- |
| FFmpeg | `licenses/FFmpeg/` | <https://github.com/FFmpeg/FFmpeg/tree/946fcce07b6dcd0331c8cc609192aeff5e1924f8> |
| SDL3 | `licenses/SDL3/` | <https://github.com/libsdl-org/SDL/tree/829a65d769d935c4852f8159e964312c0957260a> |
| SDL2-compat | `licenses/SDL2-compat/` | <https://github.com/libsdl-org/sdl2-compat/tree/e4df8a55f20da762290a78c2bbe8f8d89d01486a> |
| SDL2_ttf | `licenses/SDL2_ttf/` | <https://github.com/libsdl-org/SDL_ttf/tree/a883e490e30fb44a5336ea3dcb990c6982c5216f> |
| FreeType (SDL) | `licenses/FreeType-SDL/` | <https://github.com/libsdl-org/freetype/tree/535d2993d2cab67cc8b270132b1b1bcb62f269aa> |
| HarfBuzz (SDL) | `licenses/HarfBuzz-SDL/` | <https://github.com/libsdl-org/harfbuzz/tree/950d232cdcd29e2e83a2099307e5624a8f1aa937> |
| OpenSSL | `licenses/OpenSSL/` | <https://github.com/openssl/openssl/tree/c8bd5a57108599ac650bbae77fcabe3109dab2e8> |
| Opus | `licenses/Opus/` | <https://github.com/xiph/opus/tree/22244de5a79bd1d6d623c32e72bf1954b56235be> |
| Discord-RPC | `licenses/Discord-RPC/` | <https://github.com/cgutman/discord-rpc/tree/7bcf3b3fdd02d4d5072971ef1d5b4e6dd3a765dc> |
| Detours (AntiHooking) | `licenses/Detours/` | <https://github.com/microsoft/Detours/tree/9764cebcb1a75940e68fa83d6730ffaf0f669401> |
| libplacebo | `licenses/libplacebo/` | <https://code.videolan.org/videolan/libplacebo/-/tree/92b5ac6db79f4d680eb656692f7bf51e9606f42a> |
| dav1d | `licenses/dav1d/` | <https://code.videolan.org/videolan/dav1d/-/tree/54706fc6bc0cdecab7e9593974a4039cc038fca7> |
| Vulkan-Headers | `licenses/Vulkan-Headers/` | <https://github.com/KhronosGroup/Vulkan-Headers/tree/6802bb4733b63ed5efd3adb308a6c885ef180ea1> |
| Microsoft VC++ V14 运行库 | `licenses/Microsoft/` | 专有可再分发组件，非 GPL/LGPL 源码 |
| ModeSeven 字体 | `licenses/Moonlight/ModeSeven-font-NOTICE.txt` | 保留原始版权与分发声明 |

依赖构建方法、固定修订与补丁：<https://github.com/moonlight-stream/moonlight-qt-deps/tree/79621271459ebb945343f58d7acd6ad24d402c38>
（Vulkan SDK 1.4.363.0 输入、libplacebo 补丁等构建参数见 `licenses/sources/SOURCE-BUILD-NOTES.txt`）。

## Duo

Duo 需用户自行安装，本仓库与发布包均不分发其安装程序：
<https://github.com/DuoStream/Duo/releases/tag/v1.6.0>

---

## 关于替换第三方 DLL

运行库 DLL 以独立文件形式存在。在相关许可证允许的范围内，本项目不禁止替换或调试兼容的第三方组件。
安装时的文件校验用于核对完整性，不会在运行时锁定 DLL 阻止用户替换。

## English summary

Roblox Space launches the unmodified official Moonlight portable client as a separate process and
bundles Qt 6.12.0 and other runtime libraries. Copyright and licenses remain with their respective
owners. The complete license texts and corresponding third-party source archives are published with
every release as `Third-Party-Notices.zip`; the runtime copy lives at `runtime/Moonlight/NOTICE.txt`
inside the installation directory. This summary does not replace the original license texts.
