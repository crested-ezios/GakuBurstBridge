# GakuBurstBridge

[简体中文](README.md) | **English** | [日本語](README.ja.md)

[Installation & Uninstallation](docs/INSTALLATION.en.md) · [Troubleshooting](docs/TROUBLESHOOTING.en.md) · [Version & Compatibility](docs/COMPATIBILITY.en.md)

## Overview

GakuBurstBridge is an optional Windows x64 native physics companion library for [GakuMotion](https://github.com/crested-ezios/GakuMotion). It passes character body poses captured during motion playback into confirmed Unity Burst Swing animation streams so the official hair and skirt solvers consume the motion input.

By default, GakuMotion tries native physics first and falls back to built-in spring physics when this companion library is absent or not ready. Users can also select the built-in backend explicitly; Bridge is not required for standard motion, facial, or camera playback.

## Prerequisites and Layout

### Requirements
- [GakuLoader](https://github.com/crested-ezios/GakuLoader) plugin host installed (`version.dll` in the game root directory).
- [GakuMotion](https://github.com/crested-ezios/GakuMotion) motion playback plugin installed (`GakuLoader/plugins/GakuMotion.dll`).
- Matching version of `GakuBurstBridge.dll`.

### File Placement

Exit the game and place `GakuBurstBridge.dll` in the following directory:

```text
<Game Root>/
├── gakumas.exe
├── version.dll                              # GakuLoader core
└── GakuLoader/
    └── plugins/
        ├── GakuMotion.dll                   # Motion playback plugin
        ├── GakuMotion.VmdImporter.Native.dll # VMD importer
        └── GakuBurstBridge.dll              # On-demand physics companion library
```

## Usage and Hotkeys

After installation, enable it in-game as follows:

1. Launch the game and enter Idol Photography.
2. Press **Ctrl+M** to open the GakuMotion control panel.
3. Switch to the **Settings** tab and set **Physics backend** to **Native (default, experimental)**.

## Troubleshooting and FAQ

1. **Why doesn't Native physics take effect after selecting it in Settings?**:
   - Confirm that the matching DLL is placed at `GakuLoader/plugins/GakuBurstBridge.dll`.
   - Check `GakuLoader/Logs/gakuloader.log` and search for `BurstBridge` to inspect load and initialization status.
2. **Abnormal stretching or jitter in character hair or outfits**:
   - When motion displacement is very large or frame rate fluctuates sharply, the official physics solver may produce momentary jitter.
   - You can switch the secondary physics backend back to **Built-in** anytime in GakuMotion Settings.
3. **How to uninstall completely**:
   - Exit the game completely and remove `GakuLoader/plugins/GakuBurstBridge.dll`. When the native backend is unavailable, GakuMotion falls back to built-in physics; if physics was turned off, it stays off. Hot-unloading while running is not supported.
4. **More troubleshooting details**:
   - For detailed diagnostics and troubleshooting steps, see the [Troubleshooting Guide](docs/TROUBLESHOOTING.en.md).

## Building from Source

### Build Environment
- OS: Windows 10 / 11 64-bit
- Compiler: Visual Studio 2022 (or newer, with MSVC C++20 and Windows 10/11 SDK)
- Release source snapshots bundle the required MinHook source; if a development checkout uses submodules, initialize them per repository configuration and verify dependencies are complete.

### Build Commands
Run PowerShell in the `GakuBurstBridge` root directory:

```powershell
# Build Release (output: build/GakuBurstBridge.dll)
powershell -NoProfile -File build.ps1

# Build and run all 5 synthetic test suites (ABI, Core, Quartz, Sleeve, and Multi-Context)
$bridgeTestTemp = Join-Path (Get-Location) ('build/test-temp-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $bridgeTestTemp -Force | Out-Null
$env:TEMP = $bridgeTestTemp
$env:TMP = $bridgeTestTemp
powershell -NoProfile -File build.ps1 -RunTests
```

After building, manually copy `build/GakuBurstBridge.dll` into `<Game Root>/GakuLoader/plugins/`.

### Developer Documentation

> Parts of this repository's developer documentation, interface contracts, and version adaptation SOPs were authored by AI Coding Agents and do not imply item-by-item manual verification by the developer or independent reproducibility of every research step.
> These documents mainly preserve technical findings, maintenance procedures, and verification evidence from development. Because GakuBurstBridge involves low-level implementation details, ongoing maintenance is best performed alongside the source code, test logs, and AI Coding Agents.
> Codex and ChatGPT were primarily used during development to assist with analysis, implementation, and verification. Technical conclusions in the documentation may still contain inaccuracies or become outdated.

- [Documentation Index](docs/README.en.md)
- [C ABI v2/v3 Definition](include/GakuBurstBridge.h) and [Integration Contract](docs/INTEGRATION.md)
- [Client Update Maintenance SOP](docs/MAINTENANCE_SOP.md)
- [Developer Build & First Integration](docs/DEVELOPMENT.md)
- Source code is licensed under the [MIT License](LICENSE); third-party notices are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), and third-party dependency licenses/notices are covered there and in `deps/minhook/LICENSE.txt`.
