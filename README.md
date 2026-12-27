# Screen Dimmer for foobar2000

A small 64-bit foobar2000 component: while foobar2000 is open, your monitor never turns off — it only dims when idle, then comes back as soon as you move the mouse or press a key.

## What it does

- Keeps the display awake while foobar2000 is running (no monitor sleep / display power-off).
- After a set idle time, lowers screen brightness (default: 120 seconds, 30%).
- Restores the original brightness on any mouse/keyboard input.
- Skips dimming while a fullscreen app or video is in front.
- Works with external monitors (DDC/CI) and internal laptop panels (WMI).
- On/off and timing are set inside foobar2000: **Preferences → Tools → Screen Dimmer**.
- Turning it off, or closing foobar2000, restores brightness and the normal Windows display timeout.

## Install

1. Download `foo_screendimmer.dll` from the `dist/` folder of this repo (or from Releases).
2. Copy it into your foobar2000 user-components folder:
   - Standard install: `%APPDATA%\foobar2000-v2\user-components-x64\foo_screendimmer\`
   - Portable install: `<foobar2000 folder>\profile\user-components-x64\foo_screendimmer\`
3. Restart foobar2000.
4. Open **Preferences → Tools → Screen Dimmer**.

## Settings

| Setting | Default | Description |
|---|---|---|
| Enable Screen Dimmer | On | Master on/off switch |
| Dim after idle (seconds) | 120 | Idle time before dimming (5–7200) |
| Brightness when dimmed (%) | 30 | Screen brightness while dimmed (5–100) |

## Requirements

- foobar2000 v2.x, 64-bit
- Windows 10/11

## Build

Requirements: Visual Studio Build Tools (MSVC x64, C++20) and the [foobar2000 SDK](https://www.foobar2000.org/SDK) (2026-10-01 or newer).

1. Download and extract the SDK.
2. Run:

   ```bat
   build.bat <path-to-extracted-sdk> [platform-toolset]
   ```

   The SDK static libraries are built automatically if missing (pass your toolset name, e.g. `v143` for VS 2022 or `v145` for VS 2026, if the default does not match).
3. The DLL is written to `bin\foo_screendimmer.dll`.

## Notes

- This is an unsigned third-party component.
- Brightness control depends on the monitor supporting DDC/CI (external) or WMI brightness (internal laptop panels).
- Tested on Windows 11 with foobar2000 v2.26.2 (x64) and foobar2000 SDK 2026-10-01.

## License

MIT — see [LICENSE](LICENSE).
