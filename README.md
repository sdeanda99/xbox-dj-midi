# xbox-dj-midi

Xbox wireless DJ controller → MIDI bridge for [Mixxx 2.5](https://www.mixxx.org).

The controller talks to the PC through its `1a34:f517` USB dongle. This tool
reads the gamepad via SDL3, translates every button/stick/trigger into standard
MIDI (Notes + Control Changes) on an ALSA Sequencer port named **Xbox DJ MIDI**,
and a Mixxx controller preset maps those messages to deck controls.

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

## Controls cheat sheet

Holding **LB (Left Bumper)** is the *shift* layer: face buttons and the Y-sticks
switch from Deck 1 (MIDI ch 1) to Deck 2 (MIDI ch 2).

### Face buttons (momentary)

| Button | No LB (Deck 1) | LB held (Deck 2) | MIDI |
|--------|----------------|------------------|------|
| A      | Play / Pause   | Play / Pause     | Note 36 |
| B      | Cue (hold)     | Cue (hold)       | Note 37 |
| X      | Sync           | Sync             | Note 38 |
| Y      | Hotcue 1       | Hotcue 1         | Note 39 |
| RB     | Beatloop 4     | Beatloop 4       | Note 40 |
| START  | PFL (preview)  | PFL (preview)    | Note 42 |
| BACK   | FX unit 1 toggle | FX unit 1 toggle | Note 43 |

### Fixed controls (not shifted)

| Input | Action | MIDI |
|-------|--------|------|
| L3 (left stick click)  | Reset Deck 1 filter + low EQ to center | Note 41 ch 1, CC 11/12 = 64 |
| R3 (right stick click) | Reset Deck 2 filter + low EQ to center | Note 41 ch 2, CC 11/12 = 64 |
| DPAD ↑ / ↓ | Library browse up / down | Notes 44 / 45 ch 1 |
| DPAD ← / → | Load track into Deck 1 / Deck 2 | Notes 46 / 47 ch 1 |

### Sticks & triggers

| Input | No LB | LB held | MIDI |
|-------|-------|---------|------|
| LT / RT | Crossfader (latched, center 64) | Deck 1 / Deck 2 volume (latched, init 100) | CC 8 ch 1 / CC 7 ch 1,2 |
| LEFTY / RIGHTY | Deck 1 / Deck 2 filter sweep (latched, center 64) | Deck 1 / Deck 2 low EQ (latched, center 64) | CC 11 / CC 12 ch 1,2 |
| LEFTX / RIGHTX | Deck 1 / Deck 2 pitch (spring-back to center) | — | CC 10 ch 1,2 |

All analog values are sent only when the integer 0..127 changes. Latched
controls hold their position when you release the stick/trigger; pitch snaps
back to center (64) when the stick is released.

## Tuning (`~/.config/xbox-dj-midi/config.json`)

```json
{
  "deadzone": 0.12,        // stick center gate (0..1); ignore smaller deflections
  "curve": 1.6,            // response exponent >1 = finer near center
  "relative_step": 0.025   // fraction of full range moved per poll frame at full deflection
}
```

Missing or malformed values fall back to the defaults above. Restart the bridge
after editing.

## Diagnostics

```bash
xbox-dj-midi --check-device   # one-shot report: gamepad, dongle, idle mode, ALSA ports
xbox-dj-midi --self-test      # deterministic end-to-end test through real ALSA
xbox-dj-midi                  # live dashboard (bars, shift layer, last 10 MIDI events)
xbox-dj-midi --verbose        # plain-text MIDI stream instead of the dashboard
```

**Dongle idle mode:** if `--check-device` reports `1a34:f517 'Receiver Update'`
with no gamepad, the receiver is stuck in update mode. Power-cycle it (unplug,
wait ~5 s, replug), or press the connect/pair button. The udev rule installed
by `install-system.sh` makes the device accessible without root.

## Files

| Path | Purpose |
|------|---------|
| `src/mapper.*` | Pure-C++ input → MIDI translation (unit-tested) |
| `src/midi_out.*` | ALSA Sequencer client/port "Xbox DJ MIDI" |
| `src/usb_probe.*` | Device/dongle diagnostics |
| `src/main.cpp` | Dashboard, `--check-device`, `--self-test`, `--verbose` |
| `mixxx/Xbox_DJ_MIDI.midi.xml` | Mixxx controller preset (29 bindings) |
| `mixxx/Xbox_DJ_MIDI.midi.js` | Mixxx controller script |
| `config/config.json` | Default tuning |
| `scripts/xbox-dj-start` | Run bridge + Mixxx with clean shutdown |
| `scripts/install-system.sh` | One-time Mixxx + udev install (sudo) |
