[简体中文](INSTALLATION.md) | **English** | [日本語](INSTALLATION.ja.md)

# Installation, Updates, and Uninstallation

Bridge is only needed when using experimental native physics. By default, GakuMotion tries the native backend first and uses built-in spring physics when Bridge is absent or the native backend is not ready. Standard motion playback does not require this library, and prebuilt releases do not require Python or build tools.

## Getting Matching Components

First install GakuLoader and GakuMotion following the instructions for your GakuMotion release.

Use the paired components specified in the release notes, or build from source following the [Developer Guide](DEVELOPMENT.md). Successful compilation, identical filenames, or matching ABI v2 does not prove arbitrary DLLs are interchangeable; see [Compatibility Notes](COMPATIBILITY.en.md).

## Installation

1. Exit the game cleanly.
2. Place the matching `GakuBurstBridge.dll` into `<Game Root>/GakuLoader/plugins/`; create this directory if it does not exist.
3. Relaunch the game and select experimental native physics on GakuMotion's **Settings** tab.

```text
<Game Root>/
└─ GakuLoader/
   └─ plugins/
      ├─ GakuMotion.dll        Motion plugin
      └─ GakuBurstBridge.dll   Optional companion library
```

## Updating and Rollback

Exit the game cleanly, back up the existing DLL and its release notes, then replace it with the new paired DLL. To roll back, exit the game and restore your saved copy in the same way. If the release notes require a paired GakuMotion update, update both together.

## Uninstallation

Switch back to built-in physics or turn physics off in GakuMotion, exit the game cleanly, and remove `GakuLoader/plugins/GakuBurstBridge.dll`. After relaunching, GakuMotion falls back to built-in physics when the native backend is unavailable, or stays off if you turned physics off. You do not need to delete motions, music, library tracks, or GakuMotion configs, nor remove GakuLoader or other plugins.

Build and test scripts in this repository do not perform any of these install, replace, or uninstall steps.
