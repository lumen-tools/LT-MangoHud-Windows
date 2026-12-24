# LT MangoHud Windows

A SteamOS-style performance overlay for Windows, built on [MangoHud-Windows](https://github.com/Leclowndu93150/MangoHud-Windows) by Leclowndu93150, the Windows port of [MangoHud](https://github.com/flightlessmango/MangoHud).
Pick a level from 1 to 4, the same levels as the Steam Deck's performance overlay, and the overlay appears on top of your games.

**It does not inject anything into games.** The overlay is a separate, transparent, click-through window. Frame rates come from Windows performance events (ETW), measured with [PresentMon](https://github.com/GameTechDev/PresentMon)'s library.

<p align="center">
  <img src="docs/images/settings.png" width="330" alt="LT MangoHud Windows settings window">
  <br>
  <sub>The settings window.</sub>
</p>

## Remaining battery time in the overlay: a rarity on Windows

**See how long your battery will last while you play, as real hours and minutes: `2:30`, not a decimal number such as `2.5 h`.**
SteamOS has this built in. On Windows there is hardly any known way to get it as an overlay in games, and it usually means setting up several programs by hand.
Here it works right after the installation, without any other program: choose level 2 or 4 and unplug the charger. The time is calculated as MangoHud does it on SteamOS, from the remaining capacity and the average power draw of the last 12.5 seconds, so it follows what the game really uses.

## Features

- **Levels 0–4**: Off, Frame rate, Horizontal bar, Extended, Detailed
- **Frame rate like on SteamOS**: counts the frames that reach the screen, as MangoHud does on SteamOS (there gamescope reports the frames it shows)
  - The frame rate and the 1% low come from the same frames, calculated as MangoHud does: frames divided by time, every 0.5 seconds
  - With Lossless Scaling: the frames of Lossless Scaling's window, generated frames included, as on SteamOS
  - Where Windows gives no display information for a game, the frames the game presents are counted instead
- **Show 1% low (levels 2–4)**: adds the 1% low frame rate to levels 2, 3 and 4, right after the frame rate, the same way the Decky plugin [MangoHud 1% Low](https://github.com/lumen-tools/MangoHud-1-Percent-Low) does on SteamOS. Useful for choosing a frame-rate limit: set it at or just below the 1% low. To make room for it, level 2 then leaves out the CPU and GPU power, and level 4 the debug frame-time graph and "Display Hz". The value covers the last 10,000 frames and starts over when you switch to another game.
- **Reset 1% low**: starts the 1% low over, with the shortcut **Ctrl+Alt+O** (O for overlay, works in games too), from the tray menu or with the **Reset** button in the settings window. The overlay then shows "Reset" in place of the value for 2 seconds. To change the shortcut, click the button next to "Reset 1% low:" in the settings window ("Press keys…") and press the new key or keys. Esc cancels, Backspace removes the shortcut. While it waits for the keys, the shortcut does not reset. On German keyboards AltGr counts as Ctrl+Alt, so AltGr+O also resets.
- **Show only in games** or **Show always**
- **Overlay size**: "Like Linux" (the default: always 24 px, like MangoHud on Linux and SteamOS) or "Same size on every screen" (24 px at 1080p, in proportion to the screen height)
- **Smooth with Lossless Scaling** (on by default, in the settings window and the tray menu): the overlay is drawn on the CPU instead of the GPU
  - What it does: the HUD is drawn by WARP, the software renderer built into Windows, and handed to Windows like the picture of an ordinary window. It never waits for the GPU
  - Why: while [Lossless Scaling](https://store.steampowered.com/app/993090/Lossless_Scaling/) scales a game, the GPUs are fully busy with the game, the scaling and Windows' compositor. An overlay drawn on a GPU has to wait for its turn, so it stuttered or froze for a moment. Drawn on the CPU, it runs smoothly at the full refresh rate
  - Works on every Windows 10/11 PC (desktop, laptop, handheld), as WARP is part of Windows. It costs a little CPU time, more with a larger overlay (higher level) and a higher refresh rate; on handhelds this can cost a little battery
  - Turned off, the overlay is drawn on the GPU that drives the screen, as in version 1.6.0: while Lossless Scaling scales, it then updates at 30 fps and is hidden from screen capture. If drawing on the CPU cannot be started, the overlay switches to the GPU by itself
- **Tray icon**: right-click for the menu, left-click for a small settings window
- **Start with Windows**, without a UAC prompt (scheduled task)
- **Bypass**: add any program (.exe) to a list, and the overlay is never shown for it, for the programs it starts (for example the emulators a launcher like RetroBat starts) or for programs in its folder. Open it with the "Bypass…" button in the settings window or in the tray menu; "Add…" picks an .exe, "Delete" removes the selected one
- FPS and frame-time graph
- GPU load, temperature, clocks, power and VRAM; CPU load, clock and power; RAM, battery and more
- Remaining battery time (levels 2 and 4, while on battery): the remaining capacity divided by the average of the last 25 readings of the power draw (12.5 seconds), as MangoHud calculates it on SteamOS and as in the [MangoHud RTSS Overlays](https://github.com/lumen-tools/MangoHud-RTSS-Overlays)
- Values your hardware does not report are hidden automatically
- Optional: CPU temperature via the signed [PawnIO](https://github.com/namazso/PawnIO) driver, which Setup offers only if your PC needs it
- Clean uninstall from Windows Settings, which removes everything, including PawnIO if Setup installed it

## Install

**Type:** Windows **installer**, for Windows 10 and 11 (64-bit). There is no portable version. On SteamOS the same overlay is built in.

1. Download `LT.MangoHud.Windows.Setup.exe` from [Releases](../../releases/latest).
2. Run it and follow the steps. Windows asks for administrator rights. If SmartScreen warns (the program is not commercially signed): *More info → Run anyway*.
3. Use the tray icon to choose a level.

The program runs as administrator, because Windows only gives frame-rate events to elevated programs.

**Why there is only an installer:** Windows lets an overlay show above fullscreen games and above Lossless Scaling's picture only if it is signed and installed in Program Files (UIAccess, see [Known limitations](#known-limitations)). A portable version could be covered there.

- **Advantages:** visible above most fullscreen games and above Lossless Scaling; starts with Windows without a UAC prompt; removed completely in Windows *Settings → Apps*.
- **Disadvantages:** needs administrator rights; adds the certificate of this build to Windows' trusted certificates (uninstalling removes it); cannot be run from a USB stick.
- **Exceptions:** some games still cover the overlay, e.g. Red Dead Redemption 2 in fullscreen or games in true exclusive fullscreen. For those, use the [MangoHud RTSS Overlays](https://github.com/lumen-tools/MangoHud-RTSS-Overlays), which RTSS draws inside the game.

**Update:** run the new setup, over the old version. Your settings are kept.

**Uninstall:** Windows *Settings → Apps → LT MangoHud Windows*. This removes everything, the settings and PawnIO (if Setup installed it) included.

## Tested hardware

> **Only tested with an NVIDIA GPU and an Intel CPU on a laptop.**
>
> There is no guarantee of how well it works with other components (AMD or Intel GPUs, AMD CPUs, desktop PCs). If something does not work or values are wrong, please [open an issue](../../issues) and it will be fixed.

When reporting a problem, please attach `%APPDATA%\MangoHud\app.log` and a screenshot.

## Known limitations

- **Fullscreen games**: the overlay uses Windows' **UIAccess** band (the layer of the on-screen keyboard), so it shows above fullscreen games, not only borderless ones. Windows grants this only to signed programs in Program Files started through the shell: every build signs the program with its own certificate (whose private key is deleted right after), and the setup adds that certificate to the trusted certificates (the uninstall removes it). The scheduled task starts `LTMangoHudStart.exe`, which starts `LTMangoHudWindows.exe` that way; if Windows refuses, it runs the overlay itself without UIAccess. `app.log` says which. It also stays above Lossless Scaling's picture while it scales a game. Games that present straight to the screen, past Windows' compositor (RDR2 in fullscreen, for example), and games in true exclusive fullscreen can still cover it: no window can show above them, only an overlay drawn into the game (as RTSS).
- Outside of games (with "Show always"), the FPS counter shows 0.
- **Lossless Scaling**: use the capture API **WGC**. The option **Smooth with Lossless Scaling** (on by default) fixes the stutters and short freezes of the overlay while Lossless Scaling scales: the overlay then runs smoothly. Only with the option turned off can the overlay stutter or freeze for a moment, because the GPUs are fully busy then. **DXGI** does not work properly with this overlay: it captures the whole screen and counts every time Windows redraws the screen as a new frame, so every overlay update counts as a game frame. Lossless Scaling then shows a wrong base frame rate and paces frames unevenly. Hiding the overlay from screen capture does not help, as Windows still redraws the screen for each overlay update.

## Build

Cross-compiled on Ubuntu 24.04 with MinGW-w64, Meson and NSIS:

```bash
./build.sh
```

The result is `installer/LT MangoHud Windows Setup.exe` (also built by GitHub Actions; a draft release: Actions → Build → Run workflow with `draft = v1.x.y`).

- `fork/` contains MangoHud-Windows with the changes for this program. The app itself is in `fork/src/app/`.
- `fork/src/app/presentmon/` contains PresentMon's PresentData library with small additions for MinGW-w64 (`mingw_compat.h`, `mingw_compat.cpp` and minimal stand-ins for PresentMon's logging and utility headers).
- `installer/` contains the NSIS script and installer files.
- The Intel Graphics Control Library header is downloaded during the build, because its license does not allow storing it here.

## Credits

- **[MangoHud-Windows](https://github.com/Leclowndu93150/MangoHud-Windows)** by Leclowndu93150. This project is built on its Windows port of MangoHud, which provides the Windows sensor code (CPU, RAM, GPU via NVML/ADL/DXGI) and the rendering. `fork/` is based on commit [`5259255`](https://github.com/Leclowndu93150/MangoHud-Windows/commit/52592550824ae11d5c68a6826f07db5f60220d23).
- **[MangoHud](https://github.com/flightlessmango/MangoHud)** by flightlessmango and contributors. It provides the original overlay, its layout and the performance levels.
- **[PresentMon](https://github.com/GameTechDev/PresentMon)** by Intel and contributors. Its PresentData library (version 2.6.1, MIT, in `fork/src/app/presentmon/`) measures when frames reach the screen.
- **[PawnIO](https://github.com/namazso/PawnIO)** by namazso, for the optional CPU temperature.

## License

MIT, see [LICENSE](LICENSE).
Third-party components and their licenses are listed in [installer/THIRD_PARTY_NOTICES.txt](installer/THIRD_PARTY_NOTICES.txt).

This project is not affiliated with MangoHud, Valve, NVIDIA, AMD or Intel.
