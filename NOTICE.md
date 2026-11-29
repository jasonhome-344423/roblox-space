# Third-Party Notices

The project's own source in this repository is licensed under the [MIT License](LICENSE).
The third-party runtimes and components distributed with the release bundles are **not** covered by the
MIT license; each follows the license listed below.

Roblox Space launches the **unmodified** official Moonlight portable client as a separate process and
bundles Qt and other runtime libraries inside the installation directory. Copyright and licenses remain
with their respective owners. This file is a summary and does not replace the original license texts.

The complete license texts, the corresponding third-party source snapshots, original download URLs and
SHA256 hashes are published with every release as
[`Third-Party-Notices.zip`](https://github.com/jasonhome-344423/roblox-space/releases/latest/download/Third-Party-Notices.zip);
after extracting, look under `licenses/` and `licenses/sources/`. The runtime copy of this notice lives at
`runtime/Moonlight/NOTICE.txt` inside the installation directory.

---

## Moonlight PC 6.2.0 — GPL-3.0

- Official portable archive: <https://github.com/moonlight-stream/moonlight-qt/releases/download/v6.2.0/MoonlightPortable-x64-6.2.0.zip>
- SHA256: `6f91d268b41ed5ca8066d9d7578dc403b8db190991ff48f00b1700465f8f7ebf`
- Corresponding source: <https://github.com/moonlight-stream/moonlight-qt/releases/download/v6.2.0/MoonlightSrc-6.2.0.tar.gz>
- SHA256: `217afac54e4f8734f3d97b32cb8c8b46b677e87f25b77c945343dd06f359e189`
- All 284 official files distributed with the bundle were compared one by one against the upstream archive and match.

## Qt 6.12.0 — GPL / LGPL options vary by module

Modules used: `qtbase`, `qtdeclarative`, `qtsvg`. The original license families, the licenses of bundled
third-party components and the `qt_attribution.json` files are preserved under `licenses/Qt/`.

- <https://codeload.github.com/qt/qtbase/tar.gz/refs/tags/v6.12.0>
- <https://codeload.github.com/qt/qtdeclarative/tar.gz/refs/tags/v6.12.0>
- <https://codeload.github.com/qt/qtsvg/tar.gz/refs/tags/v6.12.0>

## Other components

| Component | Notice location | Source |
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
| Microsoft VC++ V14 runtime | `licenses/Microsoft/` | Proprietary redistributable, not GPL/LGPL source |
| ModeSeven font | `licenses/Moonlight/ModeSeven-font-NOTICE.txt` | Original copyright and distribution statement preserved |

Dependency build recipes, pinned revisions and patches:
<https://github.com/moonlight-stream/moonlight-qt-deps/tree/79621271459ebb945343f58d7acd6ad24d402c38>
(the Vulkan SDK 1.4.363.0 inputs, the libplacebo patch and the Windows build flags are documented in
`licenses/sources/SOURCE-BUILD-NOTES.txt`).

## Duo

Duo must be installed separately; neither this repository nor the release bundles distribute its installer:
<https://github.com/DuoStream/Duo/releases/tag/v1.6.0>

## Replacing third-party DLLs

The runtime DLLs are shipped as separate files. Where the applicable licenses allow it, this project does
not prevent replacing or debugging compatible modified third-party components. The file checks performed
by the installer verify installation integrity; they do not lock the runtime DLLs against user replacement.
