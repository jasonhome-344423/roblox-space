# Roblox Space

**Run Roblox inside an isolated Windows desktop and stream it back to your main one.**
Windows 11 x64 · version 1.0.3 · C17 / Win32

Roblox Space is a Windows desktop application. It uses [Duo](https://github.com/DuoStream/Duo) to create
a separate Windows desktop session, runs the Roblox Player inside it, and streams that desktop into the
main window through an embedded portable [Moonlight](https://github.com/moonlight-stream/moonlight-qt)
client. The main window handles video, input and notifications; the worker inside the isolated desktop
tails the game log, reconnects, captures click points and performs scheduled clicks.

> This project is not affiliated with Roblox Corporation. Roblox is a trademark of Roblox Corporation.

---

## Features

| Feature | Description |
| --- | --- |
| Isolated desktop | The game runs in a dedicated Windows desktop created by Duo; your main desktop stays clean |
| Embedded streaming | Ships its own portable Moonlight — no separate install; mouse and keyboard pass through |
| Point-and-click | Capture a screenshot, pick a point, press `F6` to start or stop clicking once per second; re-pick after a resolution change |
| Keyboard input | Switch to keyboard input after clicking is stopped |
| Reconnect | After a confirmed disconnect it waits for the network and keeps reconnecting with a capped backoff (3 minutes) |
| Phone alerts | Status messages through your own Telegram bot |
| Network watchdog | A heartbeat to Healthchecks.io every ~20 seconds; when the whole machine goes offline, the cloud side detects it and notifies your phone |
| Clean exit | `X` closes the game, the monitor, the stream and Duo; unplugging the charger exits everything |
| Credential protection | The Telegram token and API keys are stored locally, encrypted with Windows DPAPI |

## Requirements

- Windows 11 x64 (24H2 or newer — required by Duo 1.6.0)
- [Duo 1.6.0](https://github.com/DuoStream/Duo/releases/tag/v1.6.0) — installed separately; not distributed here
- Roblox Player, installed inside the isolated desktop from the official site
- Keep the machine on AC power while running

## Install

Installing the released build needs no developer tools:

1. Open [Releases](https://github.com/jasonhome-344423/roblox-space/releases/latest) and download `RobloxSpace-Setup.exe`.
2. Verify its hash against `SHA256SUMS.txt` from the same release.
3. Run the installer and follow the wizard; the default directory is `%LOCALAPPDATA%\Programs\RobloxSpace`.
4. Launch **Roblox Space** from the desktop and follow the [installation guide](Installation-Guide.html) for the first-time setup.

> ⚠️ **The installer has no Authenticode signature**, so Windows SmartScreen may warn that it protected
> your PC. Confirm where the file came from and check the SHA256 before continuing. A hash proves file
> integrity only; it is not a substitute for a publisher signature.

## Build from source

You need Visual Studio Build Tools 2026 with the "Desktop development with C++" workload, the Windows SDK
and CMake 3.25 or newer:

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake -D BUILD_DIR=build -D OUTPUT_DIR=dist -D CONFIG=Release -P packaging/PackRelease.cmake
```

The output lands in `dist/`: the installer, a source backup ZIP and a checksum file. Use a new output
directory for each packaging run.

**About the Moonlight runtime.** The packaging script installs the whole of `runtime/Moonlight` (or
`app/runtime/Moonlight` when the former is absent) into the installation directory. This repository
contains only the project's own C sources, not that 100+ MB third-party runtime. To reproduce a full
package, either extract `RobloxSpace-Source.zip` from a [release](https://github.com/jasonhome-344423/roblox-space/releases/latest)
or place the official Moonlight 6.2.0 portable build at `app/runtime/Moonlight`.

## Repository layout

```
native/       C17 sources: main window, worker, reconnect, notifications, installer
tests/        Unit tests and fuzz harnesses (CTest)
packaging/    Packaging scripts (CMake packaging + release ZIP generation)
docs/         Editable sources of the bilingual guide
CMakeLists.txt
Installation-Guide.html
```

| Static library | Responsibility |
| --- | --- |
| `space_base` | Windows utilities, JSON, logging, reconnect state machine |
| `space_workspace` | Duo lifecycle, Moonlight view, inter-process messages, game log tailing, input |
| `space_notifications` | Telegram delivery, Healthchecks heartbeat, DPAPI credential storage |
| `space_installation` | Installer payload verification, deployment, Windows registration |

## Third-party components

The application starts the **unmodified** official Moonlight portable client as a separate process and
bundles Qt 6.12.0 and other runtime libraries. Copyright and licenses stay with their respective owners;
license texts and corresponding sources are published with every release as
[Third-Party-Notices.zip](https://github.com/jasonhome-344423/roblox-space/releases/latest/download/Third-Party-Notices.zip).

Main components: Moonlight PC 6.2.0 (GPL-3.0), Qt 6.12.0 (qtbase / qtdeclarative / qtsvg), FFmpeg,
libplacebo, SDL3, OpenSSL, Opus, Detours, dav1d, Vulkan-Headers and the Microsoft VC++ runtime (a
proprietary redistributable).

The full inventory, original download URLs and SHA256 hashes are in `runtime/Moonlight/NOTICE.txt` and
`licenses/materials.json` inside the release bundle. See [NOTICE.md](NOTICE.md) for a summary.

## Important notes and disclaimer

- **Automation risk.** The program performs scheduled clicking and automatic reconnection. The Roblox
  Terms of Service prohibit automated or bot operation; using this program can put your account at risk
  of restriction or a ban. You accept that risk.
- **No warranty.** The software is provided "as is", without warranty of any kind, express or implied,
  including merchantability or fitness for a particular purpose. The author is not liable for data loss,
  account penalties, or hardware and system problems.
- **Unofficial.** This project has no affiliation with or endorsement from Roblox Corporation, Duo, or
  the Moonlight project.
- **Own devices only.** Use it on hardware you own or are authorized to use.

## License

The project's own code is released under the [MIT License](LICENSE). Third-party components follow their
own licenses; see [NOTICE.md](NOTICE.md).
