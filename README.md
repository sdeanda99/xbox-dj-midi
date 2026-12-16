# xbox-dj-midi — Spatial Console v2

Xbox wireless DJ controller → MIDI bridge for [Mixxx 2.5](https://www.mixxx.org).

The controller talks to the PC through its `1a34:f517` USB dongle. This tool
reads the gamepad via SDL3 and translates it into a **5×9 spatial DJ console
grid**: a cursor-addressed layout of 45 controls (19 latched knobs + 26
momentary buttons) emitted as standard MIDI (Notes + Control Changes) on an
ALSA Sequencer port named **Xbox DJ MIDI**, which the Mixxx preset maps to
deck controls.

```
Xbox controller ──USB──> 1a34:f517 dongle ──> SDL3 gamepad
                                                  │  xbox-dj-midi --monitor
                                                  ▼
                                     ALSA seq port "Xbox DJ MIDI"
                                                  │
                                                  ▼
                                        Mixxx 2.5 (Xbox DJ MIDI preset)
```

## Quick start

```bash
# one-time system setup (installs Mixxx + udev rule; asks for sudo)
scripts/install-system.sh

# build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure   # optional sanity check

# install to user locations
mkdir -p ~/.local/bin ~/.config/xbox-dj-midi ~/.mixxx/controllers
cp build/xbox-dj-midi      ~/.local/bin/xbox-dj-midi
cp scripts/xbox-dj-start   ~/.local/bin/xbox-dj-start
cp config/config.json      ~/.config/xbox-dj-midi/config.json
cp mixxx/Xbox_DJ_MIDI.midi.xml mixxx/Xbox_DJ_MIDI.midi.js ~/.mixxx/controllers/

# run bridge + Mixxx together
xbox-dj-start
```

In Mixxx, **one time only**: *Preferences → Controllers →* select **Load
Mapping** → **Xbox DJ MIDI** → **then** check **Enabled**. Until the mapping is
loaded, checking Enabled does nothing.

## The 5×9 Spatial Console grid

The cursor starts on **Crossfader** (bottom center). Every cell is either a
**[KNOB]** (latched relative CC, 0..127) or a **[BTN]** (momentary NoteOn /
NoteOff). The layout is strictly mirror-symmetric: Deck 1 on the left, Deck 2
on the right, master/FX/library down the center column.

```
col 0        col 1        col 2         col 3        col 4
┌────────────┬────────────┬─────────────┬────────────┬────────────┐
│ Load D1  B │ Gain D1  K │ Main Gain K │ Gain D2  K │ Load D2  B │
│ Speed D1 K │ High EQ  K │ Head Gain K │ High EQ  K │ Speed D2 K │
│ Sync D1  B │ Mid EQ D1 K │ FX1 Mix  K │ Mid EQ D2 K │ Sync D2  B │
│ Hotcue 1 B │ Low EQ D1 K │ FX1 D1   B │ Low EQ D2 K │ Hotcue 1 B │
│ Hotcue 2 B │ Filter D1 K │ FX1 D2   B │ Filter D2 K │ Hotcue 2 B │
│ Hotcue 3 B │ Volume D1 K │ Lib Up   B │ Volume D2 K │ Hotcue 3 B │
│ Hotcue 4 B │ PFL D1    B │ Lib Down B │ PFL D2    B │ Hotcue 4 B │
│ Cue D1    B │ Loop4 D1  B │ Master Bal K │ Loop4 D2 B │ Cue D2    B │
│ Play D1   B │ Rate0 D1  B │ Crossfader K │ Rate0 D2 B │ Play D2   B │
└────────────┴────────────┴─────────────┴────────────┴────────────┘
   K = knob (Right Stick)     B = button (A)
```

MIDI channels: Deck 1 = ch 1 (notes 0x24–0x2F, CCs 0x01–0x05/0x07/0x0A),
Deck 2 = ch 2 (same numbers), Master/FX/Library = ch 3 (notes 0x2C–0x2D,
CCs 0x01–0x04/0x08).

### Ergonomics contract

| Input | Action |
|-------|--------|
| **B held + Left Stick** | Spatial navigation: move 1 cell immediately on fresh press or direction change, then continuously (260 ms initial delay, 130 ms repeat). Clamped at grid edges. |
| **Left Stick alone** | Nothing — navigation is gated by holding B. |
| **Right Stick** | Master knob turner for the focused [KNOB] only. Vertical knobs: stick **up = increase**. Horizontal knobs (Master Bal, Crossfader): stick **right = increase** (falls back to vertical inside the deadzone). Never moves the cursor. |
| **A** | Activate the focused [BTN]: NoteOn while held, NoteOff on release — even if the cursor moved mid-press, the NoteOff still targets the original cell. |
| **R3** (right stick click) | Reset the focused [KNOB] to its per-control default (64; Volume 100; FX1 Mix 0) and force-emit its CC. |
| **LB / RB** | Polar-opposite mirror jump, same row: LB sends col 4→0, 3→1, 2→1; RB sends col 0→4, 1→3, 2→3. E.g. **Play D2 + LB → Play D1**, **Filter D1 + RB → Filter D2**. |
| **LT / RT triggers** | Always-on dedicated crossfader (ch 3 CC 8), sharing the exact same latched state as grid cell Crossfader — usable from anywhere on the grid. |

Knob values **latch**: leaving a cell preserves its value, and analog CCs are
emitted only when the integer 0..127 changes.

## Tuning (`~/.config/xbox-dj-midi/config.json`)

```json
{
  "deadzone": 0.12,             // stick center gate (0..1)
  "curve": 1.6,                 // response exponent >1 = finer near center
  "relative_step": 0.025,       // fraction of full range per frame at full deflection
  "nav_threshold": 0.50,        // left-stick deflection needed to navigate (B held)
  "nav_initial_delay_ms": 260,  // pause before continuous nav stepping starts
  "nav_repeat_ms": 130          // nav step interval once repeating
}
```

Missing or malformed values fall back to the defaults above. Restart the bridge
after editing.

## Diagnostics

```bash
xbox-dj-midi --check-device   # one-shot report: gamepad, dongle, idle mode, ALSA ports
xbox-dj-midi --self-test      # deterministic end-to-end test: every rule + all 45 cells
xbox-dj-midi                  # live 2D grid dashboard (focus, gate badge, bars, last events)
xbox-dj-midi --verbose        # plain-text MIDI stream instead of the dashboard
```

**Dongle idle mode:** if `--check-device` reports `1a34:f517 'Receiver Update'`
with no gamepad, the receiver is stuck in update mode. Power-cycle it (unplug,
wait ~5 s, replug), or press the connect/pair button. The udev rule installed
by `install-system.sh` makes the device accessible without root.

## Files

| Path | Purpose |
|------|---------|
| `src/mapper.*` | Pure-C++ 5×9 grid → MIDI translation (unit-tested) |
| `src/midi_out.*` | ALSA Sequencer client/port "Xbox DJ MIDI" |
| `src/usb_probe.*` | Device/dongle diagnostics |
| `src/self_test.cpp` | 27-check spatial self-test on the real ALSA port |
| `src/main.cpp` | 2D grid dashboard, `--check-device`, `--verbose` |
| `mixxx/Xbox_DJ_MIDI.midi.xml` | Mixxx controller preset (45 bindings) |
| `mixxx/Xbox_DJ_MIDI.midi.js` | Mixxx controller script |
| `config/config.json` | Default tuning incl. nav timing |
| `scripts/xbox-dj-start` | Run bridge + Mixxx with clean shutdown |
| `scripts/install-system.sh` | One-time Mixxx + udev install (sudo) |
| `scripts/verify_e2e.py` | Full closed-loop verification (ctest + ALSA capture + mapping test) |