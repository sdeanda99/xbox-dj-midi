# Developing xbox-dj-midi

Directions for people and coding agents working on Linux, macOS or Windows.

## Status

| System | State |
| --- | --- |
| Linux (Arch / Omarchy, Hyprland) | Supported. The original platform. |
| macOS (Apple silicon) | Supported. The overlay boxes are not yet calibrated for the 4-deck skin. |
| Windows | Not ported. It will not build yet. |

## Linux

```bash
sudo pacman -S --needed base-devel cmake pkgconf sdl3 alsa-lib gtk4 gtk4-layer-shell json-glib cairo pango
./scripts/install-system.sh
cmake -S . -B build && cmake --build build -j && ctest --test-dir build --output-on-failure
./scripts/xbox-dj-start
```

The overlay needs Hyprland. `scripts/verify_e2e.py` needs `alsa-utils`, Node and the bridge at `~/.local/bin/xbox-dj-midi`.

## macOS

```bash
./scripts/install-macos.sh
./scripts/xbox-dj-start-macos
```

Run Mixxx once before installing. A pad in Nintendo Switch mode works; its triggers are digital there, so XInput mode is better for the crossfader.
When the mapping in `mixxx/` changes, run the install script again and restart Mixxx. It does not replace your files in `~/.config/xbox-dj-midi/`; copy new settings over yourself.

## Testing without a controller

[easysmx-x15-sim](https://github.com/sdeanda99/easysmx-x15-sim) feeds the bridge over UDP with `xbox-dj-midi --sim-udp`. If a real pad is connected it wins, so unplug it or set `SDL_GAMECONTROLLER_IGNORE_DEVICES=0xVID/0xPID`.
The simulator skips the SDL button-reading step, so button layout changes need a real pad.

## Where platform code lives

| Part | Shared | Linux | macOS |
| --- | --- | --- | --- |
| Mapping logic | `src/mapper.*` | | |
| MIDI output | `src/midi_out.hpp` | `midi_out.cpp` (ALSA) | `midi_out_coremidi.cpp` |
| Overlay | `src/hud_core.hpp` | `hud_overlay.cpp` (GTK layer shell) | `hud_macos.mm` (Cocoa) |
| Overlay box positions | | `config/hud_layout.json`, `hud_layout_4deck.json` | `config/hud_layout.macos.json` (2-deck only) |
| Device probe | | `usb_probe.cpp` | `usb_probe.cpp` (IOKit) |

## Porting to Windows

1. MIDI: add `midi_out_winmm.cpp`. Windows has no built-in way for an app to create a virtual MIDI port the way ALSA and CoreMIDI do, so start with a loopback driver such as loopMIDI and open its port.
2. Sockets: `main.cpp` and `hud_tx.cpp` use POSIX sockets and headers; they need Winsock.
3. Paths: `main.cpp` reads `$HOME`; fall back to `%USERPROFILE%`.
4. CMake: the non-Apple branch assumes ALSA. Add a `WIN32` branch.
5. Overlay: add `hud_win32.cpp`, a layered click-through window that calls the painting in `hud_core.hpp`, plus its own box layout file.
6. Add `windows-latest` to the CI matrix once it builds.

Steps 1 to 4 give a working controller. The overlay can follow.

## Rules for every change

- Keep Linux, macOS and Windows in mind. Put platform code in its own file or behind a platform guard; keep shared logic free of it.
- A change is done when the CI checks pass. Say which systems you actually ran it on.
- Commit and push finished work, so the other machines can pull it. Pull before you start.
- When you add a dependency or a platform file, update this guide and the workflow in `.github/workflows/`.
