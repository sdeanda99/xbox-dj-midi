# xbox-dj-midi — Spatial Console v3.4

Xbox wireless DJ controller → MIDI bridge for [Mixxx 2.5](https://www.mixxx.org).
The controller talks to the PC through its `1a34:f517` USB dongle. This tool
reads the gamepad via SDL3 and translates it into a **37-node spatial graph
modeled on the Mixxx LateNight skin**: deck strips (now with Start/Rew
transport nodes), EQ column, crossfader and master section, navigated with
the Left Stick and turned with the Right Stick.
Every control is emitted as standard MIDI (Notes + Control Changes) on an ALSA
Sequencer port named **Xbox DJ MIDI**, which the Mixxx preset maps to deck
controls.

```
Xbox controller --USB--> 1a34:f517 dongle --> SDL3 gamepad
                        |
                        ▼
                xbox-dj-midi --monitor
                        |
                        ▼
              ALSA seq port "Xbox DJ MIDI"
                        |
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
ctest --test-dir build --output-on-failure
# run bridge + HUD overlay + Mixxx together (foreground dashboard, clean Ctrl-C shutdown)
xbox-dj-start
```

`xbox-dj-start` also launches **xbox-dj-hud** (Wayland only) — a fullscreen
click-through overlay that draws a glowing border box around the focused
control directly on the Mixxx window; see *HUD overlay* below.

## The spatial console (37 nodes)

The cursor starts on the **Crossfader** with Deck 1 active. The Left Stick
moves it along the exact neighbor edges below — always on, no modifier keys.
Landing on a Deck 1 / Deck 2 node makes that deck the *active deck* (target of
B / Y / X); master nodes keep the current deck.

```
DECK 1                D1 STRIPS              MASTER         D2 STRIPS               DECK 2
──────────            ─────────              ──────         ────────                ─────────
Cue D1    Play D1     HiEq D1   MidEq D1     Main           Gain D2   HiEq D2      Cue D2    Play D2
          Start/Rew   LoEq D1   Filter D1    Balance        LoEq D2   MidEq D2               Start/Rew
Hc1..Hc4  Sync D1   | Vol D1  Pfl D1 | Head  HeadMix        Filter D2 Vol D2  Pfl D2  Rate D2
Rate D1                 |________Crossfader________|
```

Full neighbor graph (`←↑↓→`, `—` = boundary; Up from Crossfader follows the
active deck):

| Node | Type | MIDI | ← | ↑ | ↓ | → |
|------|------|------|---|---|---|---|
| Cue D1 | BTN | ch1 n37 | — | — | Play D1 | Start/Rew D1 |
| Play D1 | BTN | ch1 n36 | — | Cue D1 | — | Start/Rew D1 |
| Start/Rew D1 | BTN | ch1 n50 | Play D1 | Cue D1 | Play D1 | Hc1 D1 |
| Hc1 D1 | BTN | ch1 n39 | Start/Rew D1 | — | Play D1 | Hc2 D1 |
| Hc2 D1 | BTN | ch1 n40 | Hc1 D1 | — | Play D1 | Hc3 D1 |
| Hc3 D1 | BTN | ch1 n41 | Hc2 D1 | — | Play D1 | Hc4 D1 |
| Hc4 D1 | BTN | ch1 n42 | Hc3 D1 | Sync D1 | Play D1 | Rate D1 |
| Sync D1 | BTN | ch1 n38 | Hc4 D1 | — | Rate D1 | HiEq D1 |
| Rate D1 | KNOB | ch1 cc10 | Hc4 D1 | Sync D1 | Play D1 | MidEq D1 |
| HiEq D1 | KNOB | ch1 cc2 | Sync D1 | — | MidEq D1 | Gain D1 |
| MidEq D1 | KNOB | ch1 cc3 | Rate D1 | HiEq D1 | LoEq D1 | Vol D1 |
| LoEq D1 | KNOB | ch1 cc4 | Rate D1 | MidEq D1 | Filter D1 | Vol D1 |
| Filter D1 | KNOB | ch1 cc5 | Rate D1 | LoEq D1 | — | Crossfader |
| Gain D1 | KNOB | ch1 cc1 | HiEq D1 | — | Vol D1 | Pfl D1 |
| Pfl D1 | BTN | ch1 n43 | Gain D1 | — | Vol D1 | Pfl D2 |
| Vol D1 | KNOB | ch1 cc7 | LoEq D1 | Gain D1 | Crossfader | Vol D2 |
| **Crossfader** | KNOB | ch3 cc8 ⇄ | Filter D1 | Vol D1 / Vol D2 (active deck) | — | Filter D2 |
| Pfl D2 | BTN | ch2 n43 | Pfl D1 | — | Vol D2 | Gain D2 |
| Gain D2 | KNOB | ch2 cc1 | Pfl D2 | — | Vol D2 | HiEq D2 |
| Vol D2 | KNOB | ch2 cc7 | Vol D1 | Gain D2 | Crossfader | LoEq D2 |
| HiEq D2 | KNOB | ch2 cc2 | Gain D2 | — | MidEq D2 | Main |
| MidEq D2 | KNOB | ch2 cc3 | Vol D2 | HiEq D2 | LoEq D2 | Main |
| LoEq D2 | KNOB | ch2 cc4 | Vol D2 | MidEq D2 | Filter D2 | Head |
| Filter D2 | KNOB | ch2 cc5 | Crossfader | LoEq D2 | — | Head |
| Main | KNOB | ch3 cc1 | HiEq D2 | — | Head | Balance |
| Balance | KNOB ⇄ | ch3 cc4 | Main | — | HeadMix | Cue D2 |
| Head | KNOB | ch3 cc2 | LoEq D2 | Main | — | HeadMix |
| HeadMix | KNOB ⇄ | ch3 cc5 | Head | Balance | — | Play D2 |
| Cue D2 | BTN | ch2 n37 | Balance | — | Play D2 | Start/Rew D2 |
| Play D2 | BTN | ch2 n36 | HeadMix | Cue D2 | — | Start/Rew D2 |
| Start/Rew D2 | BTN | ch2 n50 | Play D2 | Cue D2 | Play D2 | Hc1 D2 |
| Hc1 D2 | BTN | ch2 n39 | Start/Rew D2 | — | Play D2 | Hc2 D2 |
| Hc2 D2 | BTN | ch2 n40 | Hc1 D2 | — | Play D2 | Hc3 D2 |
| Hc3 D2 | BTN | ch2 n41 | Hc2 D2 | — | Play D2 | Hc4 D2 |
| Hc4 D2 | BTN | ch2 n42 | Hc3 D2 | Sync D2 | Play D2 | Rate D2 |
| Sync D2 | BTN | ch2 n38 | Hc4 D2 | — | Rate D2 | — |
| Rate D2 | KNOB | ch2 cc10 | Hc4 D2 | Sync D2 | Play D2 | — |

## Ergonomics

| Input | Action |
|-------|--------|
| **Left Stick** | Always-on spatial navigation: one step per fresh deflection / direction change, then continuous repeat (380 ms initial delay, 160 ms cadence) along exact graph edges; clamps at boundaries. Never turns knobs. |
| **Right Stick** | Master knob turner: turns only the focused KNOB (stick up = increase; horizontal knobs use right/left). Latched 0..127, emitted only on integer change; value persists when you leave the node. Never moves the cursor. |
| **R3** (stick click) | Quick centered tap (release, under 180 ms): on a focused KNOB, reset it to its default (64; Volume = 100) and force-emit its CC; on a focused hotcue (Hc1–Hc4), clear that hotcue (notes 51–54). Silent on other BTN nodes. Hold ≥180 ms or deflect the right stick: scratch Deck 2 (note 56 ch2 + CC 11) and freeze knob turns until release. |
| **A** | Activate / hold the focused BTN: NoteOn on press; the NoteOff always replays on the originally pressed channel even if you mirror-jump mid-press. While A is holding Cue (note 37), M2 or B pulses cue-play latch (note 55) instead of jumping to Play or toggling the beatloop. |
| **B** | Instant beatloop toggle on the active deck (running loop → reloop/exit). With Cue held, B is the cue-play latch (note 55) instead. In Library Mode, B exits the browser. |
| **Y** | Instant sync toggle on the active deck, and jumps the cursor to that deck's Sync node. |
| **X** | Tap (release): load-selected-track on the active deck. Hold: Left Stick up/down sizes the loop (double / halve, 380 ms initial, 160 ms repeat) — the cursor never moves while X is held, and no Load fires on release. |
| **LB / RB** | Pure tap (release, unused): polar-opposite mirror jump. LB sends Deck 2 → its Deck 1 twin (and master → Vol D1); RB sends Deck 1 → its Deck 2 twin (and master → Vol D2). In Library Mode a pure tap switches the active deck (LB = 1, RB = 2) without moving the cursor. |
| **LB or RB held** | Off-deck override. Exactly one bumper routes new button presses to that deck and does not move focus or the active deck: A = Cue (note 37), A+M2/B = cue-play (note 55), B = beatloop (note 46), Y = Sync (note 38, no jump), X = Load / loop size, M2 = Play (note 36), M1 = PFL (note 43), D-pad Up/Down/Back/Start = holdable hotcues 1–4 (notes 39–42). The right stick still turns the focused knob. Releasing the bumper does not mirror. |
| **LB + RB + R3** | Ultimate Active-Deck Reset: resets all 7 knobs of the active deck (EQ/filter/gain/rate → 64, Volume → 100), force-emits every CC, and suppresses both mirror jumps until the bumpers are released. This never enters scratch. |
| **LT / RT** | Always-on crossfader (ch3 cc8) from anywhere — shares the exact same latched state as the Crossfader node. Stays live in Library Mode. |
| **D-pad ↑ / ↓** | Library browse up / down (ch3 notes 44 / 45), including inside Library Mode. Under a bumper hold they are hotcues 1 and 2 instead. |
| **D-pad ← / →** (M1 / M2) | Instant zone jump: Volume of the active deck / Play of the active deck. M2 while Cue is held is the cue-play latch. |
| **L3** (stick click) | Quick centered tap (release, under 180 ms): jump to Hotcue 1 of the active deck. Hold ≥180 ms or deflect the left stick: scratch Deck 1 (note 56 ch1 + CC 11). The cursor stays frozen while L3 is held. |
| **Back** | Instant zone jump: Filter of the active deck. |
| **Start** | Toggle Library Mode (focus stays put). Left stick up/down/left/right browses the library (ch3 notes 44/45/46/47, same 380/160 ms cadence). D-pad up/down still steps the list. A loads onto the active deck and exits. B or Start exits. LB/RB taps switch the active deck. Right stick, X, Y, L3, and plain R3 are gated off. |

## NoteOff hotcue/cue fix

Cue and hotcues 1–4 are *holdable momentaries*. The preset binds **both**
NoteOn (`0x9n`) and NoteOff (`0x8n`) of notes 37 / 39–42 to the same
`XboxDJ.cue` / `XboxDJ.hotcueN` key; the script's `isPress()` turns a press
into `1` and the release into `0`, so a hotcue or cue can never stick on.
Play / Sync / PFL / Load / Loop / Start are press-only toggles and bind
NoteOn alone.

## HUD overlay (xbox-dj-hud) — Turn B: glowing border box on the GUI

On Wayland (Hyprland), `xbox-dj-start` also launches **xbox-dj-hud**: a
fullscreen, transparent, click-through GTK4 layer-shell overlay that draws
the focused control's highlight **directly on the Mixxx LateNight window** —
every mouse click still falls through to the deck underneath.

- **Glowing border box**: a soft outer glow (three fading strokes) plus a
  crisp 2.75 px rounded-rect border around the focused control of the
  37-node graph. Colors: cyan `#22d3ee` D1, orange `#fb923c` D2, purple
  `#a78bfa` master; green `#4ade80` while A/B/Y is held, red `#f87171` on
  hotcue clear, gold `#facc15` on deck reset (all seven knobs of that deck
  light up simultaneously).
- **Floating tag**: a compact dark translucent tag docks just above the
  highlight box with the live value — `VOL D1 79%` plus a mini level bar on
  knobs, `A: Press  R3: Clear` on hotcues, `A: Press` on other buttons, and
  `X: Loop Size` while X is held.
- **Window tracking**: the Mixxx window rect is polled every ~120 ms from
  the Hyprland IPC socket (`j/activeworkspace` + `j/clients` +
  `j/monitors`), so the highlight follows Mixxx across monitors and
  workspaces.
- **Strict 2 s auto-hide**: the overlay draws completely transparent
  whenever ANY of these holds — (a) no mapped `org.mixxx.Mixxx` client
  exists (Mixxx not running), (b) Mixxx is on another workspace, (c) no UDP
  state packet from xbox-dj-midi arrived in the last **2000 ms**. No stuck
  overlays.
- **Layout config — multi-size responsive calibration**:
  `~/.config/xbox-dj-midi/hud_layout.json` maps all 37 control ids to boxes
  in logical px relative to the Mixxx window:
  `x = win_x + ax*win_w + dx`, `y = win_y + dy + floating_dy`. `ax` is a
  window-width fraction (`0` left, `0.5` center, `1` right; other values are
  the two-width fit), so **one file calibrates both** the tiled 2126x846 and
  the floating 1280x850 Mixxx window (verified pixel-perfect on both).
  `_window.floating_dy` (21 px Qt menu-bar inset) is added to `y` only while
  `j/clients` reports the Mixxx client floating. The file is reloaded
  automatically on mtime change, so the layout can be calibrated without
  restarting the overlay.

The bridge broadcasts a compact JSON snapshot over UDP to `127.0.0.1:45821`
whenever the focused node, knob value, crossfader, deck, or button state
changes (plus a ~1 Hz heartbeat and a 700 ms echo of high-level events such
as `RESET D1` / `CLR HC1`); the overlay listens non-blocking on the GLib
main loop. On X11 or headless the overlay simply stays dark — the terminal
dashboard (`--monitor`) remains available.

## MIDI layout (65 bindings)

| Channel | Notes | CCs |
|---------|-------|-----|
| Deck 1 (ch 1, `0x90`/`0x80`/`0xB0`) | 36 play, 37 cue*, 38 sync, 39–42 hotcues*, 43 PFL, 44 load, 46 loop, 48 loop double, 49 loop halve, 50 start, 51–54 hotcue clear | 1 gain, 2 high, 3 mid, 4 low, 5 filter, 7 volume, 10 rate |
| Deck 2 (ch 2, `0x91`/`0x81`/`0xB1`) | same as Deck 1 | same as Deck 1 |
| Master / Library (ch 3, `0x92`/`0xB2`) | 44 lib up, 45 lib down | 1 main gain, 2 head gain, 4 balance, 5 head mix, 8 crossfader |

\* dual-bound NoteOn + NoteOff. Hotcue clear (51–54, `0x33`–`0x36`) is NoteOn-only:
R3 on a focused hotcue emits a one-shot clear pulse.

## Configuration

`~/.config/xbox-dj-midi/config.json` (missing keys fall back to defaults):

```json
{
  "deadzone": 0.12,
  "curve": 1.6,
  "relative_step": 0.025,
  "nav_threshold": 0.60,
  "nav_initial_delay_ms": 380,
  "nav_repeat_ms": 160
}
```

The HUD's 37 control boxes live in `~/.config/xbox-dj-midi/hud_layout.json`
(reloaded automatically on mtime change) — see *HUD overlay*.

## Mixxx 2.5 setup

1. Start Mixxx → *Preferences → Controllers*.
2. **Load Mapping → Xbox DJ MIDI** (the preset installs to
   `~/.mixxx/controllers/Xbox_DJ_MIDI.midi.xml`).
3. Only then check **Enabled** for *Xbox DJ MIDI*.
4. MIDI input device: *Xbox DJ MIDI* (ALSA Sequencer port).

## Diagnostics

```bash
xbox-dj-midi --check-device   # gamepad / dongle / ALSA port report, exits 0
xbox-dj-midi --sim-udp        # drive live from easysmx-x15-sim UDP telemetry
                              # (default 127.0.0.1:45822, or HOST:PORT / PORT;
                              # no uinput root access needed)
xbox-dj-midi --self-test      # 50-check synthetic run on the real ALSA port
xbox-dj-midi --monitor        # live 2D console dashboard (q / Ctrl-C to quit)
xbox-dj-midi --verbose        # plain-text MIDI stream instead of dashboard
```

If the controller is unreachable, `--check-device` detects the `1a34:f517`
dongle stuck in idle (receiver-update) mode and prints recovery steps
(power-cycle the dongle, re-pair, check `dmesg`, reload udev rules).

## Files

| Path | Purpose |
|------|---------|
| `src/mapper.*` | Pure-C++ 37-node graph → MIDI translation (unit-tested) |
| `src/midi_out.*` | ALSA Sequencer client/port "Xbox DJ MIDI" |
| `src/usb_probe.*` | Device/dongle diagnostics |
| `src/hud_tx.*` | Non-blocking UDP state broadcaster (127.0.0.1:45821) for the HUD |
| `src/hud_overlay.cpp` | Native Wayland always-on-top click-through HUD (`xbox-dj-hud`, GTK4 layer-shell) |
| `src/self_test.cpp` | 50-check spatial self-test on the real ALSA port |
| `src/main.cpp` | 2D console dashboard, `--check-device`, `--verbose` |
| `mixxx/Xbox_DJ_MIDI.midi.xml` | Mixxx controller preset (65 bindings) |
| `mixxx/Xbox_DJ_MIDI.midi.js` | Mixxx controller script |
| `config/config.json` | Default tuning incl. nav timing |
| `config/hud_layout.json` | 37 HUD control boxes (logical px vs. Mixxx window) for `xbox-dj-hud` |
| `scripts/xbox-dj-start` | Run bridge + HUD + Mixxx with clean shutdown |
| `scripts/install-system.sh` | One-time Mixxx + udev install (sudo) |
| `scripts/verify_e2e.py` | Full closed-loop verification (ctest + ALSA capture + mapping test) |
| `tests/test_mapper.cpp` | Mapper unit tests (graph walks, latches, mirrors, B/Y/X) |
| `tests/test_mixxx_mapping.mjs` | Closed-loop XML+JS validation vs captured events |
