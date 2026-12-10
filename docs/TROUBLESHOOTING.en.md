[简体中文](TROUBLESHOOTING.md) | **English** | [日本語](TROUBLESHOOTING.ja.md)

# Troubleshooting

| Symptom | Check First |
| --- | --- |
| F1 Manager or GakuMotion page does not appear | Check your GakuLoader / GakuMotion installation first; Bridge does not provide a standalone window. |
| Companion DLL not found | Path must be `GakuLoader/plugins/GakuBurstBridge.dll` using the matching Windows x64 build. |
| Stuck on `pending`, then falls back | Check `detail`; there may be no active supported entrypoint or the client changed. Keep built-in physics enabled and report your versions and status via Issues. |
| Rejected due to ABI/version/size or metadata/profile | Verify component pairing and supported scope. |
| `faulted` after switching scenes or characters | Stop motion and save state, then reload the scene following GakuMotion's normal flow; record reproducible steps. |
| Replaced the DLL, but behavior looks like the old version | Exit the game cleanly and relaunch; the library cannot hot-unload within the same process. |
| Need to restore motion playback | Switch back to built-in physics; for full removal, see [Uninstallation](INSTALLATION.en.md#uninstallation). |

Bridge status and minimal initialization logs are forwarded to the host via GakuMotion. When using GakuLoader, collect `<Game Root>/GakuLoader/Logs/gakuloader.log` and the `state` / `result` / `detail` values shown on the GakuMotion page.

When reporting an issue, include the game client version, GakuMotion/Loader/Bridge versions or source commits, Windows version, active physics backend, whether it persists after restart, scene/character/outfit, reproduction steps, and short relevant log excerpts. Only provide read-only diagnostic reports if requested by maintainers—do not directly upload game DLLs or large recordings.

For developer ABI/profile, timing-window, and CPU troubleshooting, see the [Maintenance SOP](MAINTENANCE_SOP.md).
