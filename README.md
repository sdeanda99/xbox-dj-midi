# xbox-dj-midi — Spatial Console v4.0

Xbox wireless DJ controller → MIDI bridge for [Mixxx 2.5](https://www.mixxx.org).
The controller talks to the PC through its `1a34:f517` USB dongle. This tool
reads the gamepad via SDL3 and translates it into an **85-node spatial graph
modeled on the Mixxx LateNight skin** (45-node 2-deck graph plus Decks 3 & 4 for
1P 4-Deck and 2P B2B modes): deck strips (Start/Rew plus hotcues 1–8), EQ
column, crossfader and master section, navigated with the Left Stick and turned
with the Right Stick.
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

## The spatial console (45 nodes)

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
Hc5..Hc8              |                        |                     Hc5..Hc8
Rate D1                 |________Crossfader________|
```

Full neighbor graph (`←↑↓→`, `—` = boundary; Up from Crossfader follows the
active deck):

| Node | Type | MIDI | ← | ↑ | ↓ | → |
|------|------|------|---|---|---|---|
| Cue D1 | BTN | ch1 n37 | — | — | Play D1 | Start/Rew D1 |
| Play D1 | BTN | ch1 n36 | — | Cue D1 | — | Hc5 D1 |
| Start/Rew D1 | BTN | ch1 n50 | Play D1 | Cue D1 | Play D1 | Hc1 D1 |
| Hc1 D1 | BTN | ch1 n39 | Start/Rew D1 | — | Hc5 D1 | Hc2 D1 |
| Hc2 D1 | BTN | ch1 n40 | Hc1 D1 | — | Hc6 D1 | Hc3 D1 |
| Hc3 D1 | BTN | ch1 n41 | Hc2 D1 | — | Hc7 D1 | Hc4 D1 |
| Hc4 D1 | BTN | ch1 n42 | Hc3 D1 | Sync D1 | Hc8 D1 | Rate D1 |
| Hc5 D1 | BTN | ch1 n57 | Play D1 | Hc1 D1 | — | Hc6 D1 |
| Hc6 D1 | BTN | ch1 n58 | Hc5 D1 | Hc2 D1 | — | Hc7 D1 |
| Hc7 D1 | BTN | ch1 n59 | Hc6 D1 | Hc3 D1 | — | Hc8 D1 |
| Hc8 D1 | BTN | ch1 n60 | Hc7 D1 | Hc4 D1 | — | Rate D1 |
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
| Play D2 | BTN | ch2 n36 | HeadMix | Cue D2 | — | Hc5 D2 |
| Start/Rew D2 | BTN | ch2 n50 | Play D2 | Cue D2 | Play D2 | Hc1 D2 |
| Hc1 D2 | BTN | ch2 n39 | Start/Rew D2 | — | Hc5 D2 | Hc2 D2 |
| Hc2 D2 | BTN | ch2 n40 | Hc1 D2 | — | Hc6 D2 | Hc3 D2 |
| Hc3 D2 | BTN | ch2 n41 | Hc2 D2 | — | Hc7 D2 | Hc4 D2 |
| Hc4 D2 | BTN | ch2 n42 | Hc3 D2 | Sync D2 | Hc8 D2 | Rate D2 |
| Hc5 D2 | BTN | ch2 n57 | Play D2 | Hc1 D2 | — | Hc6 D2 |
| Hc6 D2 | BTN | ch2 n58 | Hc5 D2 | Hc2 D2 | — | Hc7 D2 |
| Hc7 D2 | BTN | ch2 n59 | Hc6 D2 | Hc3 D2 | — | Hc8 D2 |
| Hc8 D2 | BTN | ch2 n60 | Hc7 D2 | Hc4 D2 | — | Rate D2 |
| Sync D2 | BTN | ch2 n38 | Hc4 D2 | — | Rate D2 | — |
| Rate D2 | KNOB | ch2 cc10 | Hc4 D2 | Sync D2 | Play D2 | — |

## Ergonomics

| Input | Action |
|-------|--------|
| **Left Stick** | Always-on spatial navigation: one step per fresh deflection / direction change, then continuous repeat (380 ms initial delay, 160 ms cadence) along exact graph edges; clamps at boundaries. Never turns knobs. |
| **Right Stick** | Master knob turner: turns only the focused KNOB (stick up = increase; horizontal knobs use right/left). Latched 0..127, emitted only on integer change; value persists when you leave the node. Never moves the cursor. Frozen while a bumper is held (that stick is the scratch wheel) and inside Library Mode. |
| **R3** (stick click) | Rising edge. On a focused KNOB, reset it to its default (64; Volume = 100) and force-emit its CC, including Gain when that node is focused. On a focused hotcue (Hc1–Hc8), clear it (notes 51–54 for Hc1–Hc4, notes 61–64 for Hc5–Hc8). Silent on other BTN nodes. A bumper hold consumes the click instead. |
| **A** | Activate / hold the focused BTN: NoteOn on press; the NoteOff always replays on the originally pressed channel even if you mirror-jump mid-press. While A is holding Cue (note 37), M2 or B pulses cue-play latch (note 55) instead of jumping to Play or toggling the beatloop. |
| **B** | Instant beatloop toggle on the active deck (running loop → reloop/exit). With Cue held, B is the cue-play latch (note 55) instead. In Library Mode, B steps back one level (Deck Pick → Tracks, Tracks → Sidebar, Sidebar → off) and a held B never starts a beatloop. |
| **Y** | Instant sync toggle on the active deck, and jumps the cursor to that deck's Sync node. |
| **X** | Tap (release): load-selected-track on the active deck. Hold: Left Stick up/down sizes the loop (double / halve, 380 ms initial, 160 ms repeat) — the cursor never moves while X is held, and no Load fires on release. **Hold X + B**: drop-cut play other deck (outgoing Vol → 0, incoming Vol → 100, Crossfader → 64, exit outgoing loop & stop, play incoming, focus incoming, note 66). **Hold X + A**: drop-cut HC1 + play other deck (same, jumping incoming HC1 first if set, note 67). **Hold X + Y** (v4.1/v4.3): solo clean-cut into the focused deck or focused hotcue (`HC1–HC8`) — cuts & stops playing other decks in scope via live Mixxx `CC 125` play-state feedback (or all other decks in scope when no playing mask is active: all 3 others in 1P 4-deck, paired deck in 1P 2-deck, same-side deck in 2P B2B; emits Vol → 0 + note 70 on each), centers Crossfader in 1P mode, always slams focused deck Vol → **127** (100% max fader), sends CC 12 (`0` = playhead, `1..8` = goto HC + play), and keeps the cursor on the focused node without triggering Load or Sync. **Hold X + M2** (v4.5): automated EQ blend / bass-swap drop into the focused deck or hotcue — targets only currently playing outgoing deck(s) via live Mixxx `CC 125` play-state feedback (falling back to `prev_deck_` or the paired deck so idle decks are never touched), outgoing deck(s) keep playing/looping (Vol untouched, no stop note 70) with **Hi=95 (75%), Mid=64 (50%, equalized/flat), Lo=0 (killed)**, Crossfader centers in 1P mode, incoming focused deck drops in with tucked highs, boosted mids, 75% lows, and neutral Filter (**Hi=44 (~35%), Mid=89 (70%), Lo=95 (75%), Filter=64**) and **Vol → 127**, emits CC 12 (`0` or `1..8`), keeps the cursor on the focused node, and suppresses Track Load on X release. |
| **LB / RB** | Pure tap (release, unused): polar-opposite mirror jump. LB sends Deck 2 → its Deck 1 twin (and master → Vol D1); RB sends Deck 1 → its Deck 2 twin (and master → Vol D2). In Library Mode a pure tap switches the active deck and the deck-picker target (LB = 1, RB = 2) without moving the cursor. |
| **LB or RB held** | Off-deck override. Exactly one bumper routes new button presses to that deck and does not move focus or the active deck: A = Cue (note 37), A+M2/B = cue-play (note 55), B = beatloop (note 46), Y = Sync (note 38, no jump), X = Load / loop size, M2 = Play (note 36), M1 = PFL (note 43), D-pad Up/Down/Back/Start = holdable hotcues 1–4 (notes 39–42). Spin either stick past radius 0.45 to scratch that deck (note 56, CC 11). Counter-clockwise is forward (CC 11 > 64); clockwise rewinds (CC 11 < 64). X hold takes priority and sizes the loop instead. Releasing the bumper ends the scratch and does not mirror. A pure tap (no button, no scratch) still mirror-jumps. |
| **LB + RB + Right Stick** | Rapid opposite-direction dual swap (default `12×` rate via `dual_swap_mult`, full `0..127` range, ~3–4 frames full sweep). Focused on **HiEq / MidEq / LoEq** (CC 2/3/4) swaps that EQ band on both paired decks across the full `0..127` range; focused on anything else (including Filter) falls back to **Volume** (CC 7). Dominant axis drives both sides in exact opposite directions (`+rightx` raises right deck / lowers left; stick up raises active deck / lowers other; stick down lowers active deck / raises other). Freezes Left Stick navigation and X-loop sizing, suppresses mirror jumps on release. Works in 1P (`D1↔D2`) and 2P (`P1: D3↔D1`, `P2: D2↔D4`). HUD lights both matching boxes with a gold `VOL SWAP` / `HI EQ SWAP` / `MID EQ SWAP` / `LO EQ SWAP` banner. |
| **LB + RB + Y** | Auto-Sync All Loaded Decks (v4.4): emits `ch 3 / 0x92 note 0x35` (`XboxDJ.autoSyncAll`), locking the first playing deck as `sync_leader` first (so its BPM never shifts) and then enabling `sync_enabled` on all loaded decks so queued tracks snap immediately to it. Keeps cursor focus unchanged, records `SYNC ALL`, does not repeat while `Y` stays held, suppresses mirror/deck-flip on bumper release, and is gated off in Library Mode. Works identically in 1P 2D, 1P 4D, and 2P B2B. |
| **LB + RB + R3** | Ultimate Active-Deck Reset: resets 5 knobs of the active deck (EQ Hi/Mid/Lo, Filter → 64, Volume → 100), force-emits those CCs, and pulses `syncOff` (note 65 / `0x41`) to turn Sync off without resetting Rate. Gain (CC 1) and Rate (CC 10) stay untouched and are not emitted. Suppresses both mirror jumps until the bumpers are released. This never enters scratch. |
| **LT / RT** | Always-on crossfader (ch3 cc8) from anywhere — shares the exact same latched state as the Crossfader node. Stays live in Library Mode. |
| **D-pad ↑ / ↓** | Library browse up / down (ch3 notes 44 / 45), including inside Sidebar and Tracks. In Deck Pick they toggle the target deck and do not scroll. Under a bumper hold they are hotcues 1 and 2 instead. |
| **D-pad ← / →** (M1 / M2) | Instant zone jump: Volume of the active deck / Play of the active deck. In Deck Pick, M1 selects Deck 1 and M2 selects Deck 2 instead of moving focus. M2 while Cue is held is the cue-play latch. |
| **L3** (stick click) | Rising edge: jump to Hotcue 1 of the active deck. During a bumper hold it only marks the bumper used, so the release does not mirror. |
| **Back** | Instant zone jump: Filter of the active deck. |
| **Start** | Opens the 3-stage library browser on the track list (ch3 note 48 focuses Mixxx tracks) and records LIBRARY D1 or D2. Focus stays put. Left stick uses the same 380/160 ms cadence. Tracks: up/down scrolls (notes 44/45), left opens the sidebar (note 49), right refocuses tracks (note 48). Sidebar: up/down scrolls, left collapses a folder (note 51), right expands it (note 52). A on the sidebar opens tracks (note 50). A on tracks opens the deck picker and does not load. In Deck Pick the stick, D-pad, LB/RB, and M1/M2 choose Deck 1 or 2 with no library MIDI; A loads that deck (note 44) and exits. B goes back one level (Deck Pick → Tracks note 48, Tracks → Sidebar note 49, Sidebar → off). Start exits from any stage. Right stick, X, Y, L3, and plain R3 stay gated. LT/RT stay live. |

## 1-Player 4-Deck Mode (v4.0)

In single-player mode, `xbox-dj-midi` expands from the 45-node 2-deck graph to
the full 85-node LateNight 4-deck layout (Decks 1–4; ch 1 = D1, ch 2 = D2,
ch 3 = Master/Library, ch 4 = D3, ch 5 = D4).

- **Auto-detect & CLI overrides**: By default, `xbox-dj-midi` polls
  `~/.mixxx/mixxx.cfg` `[Skin] show_4decks` every ~1 s (mtime-cached) and
  switches between 1P 2-Deck and 1P 4-Deck automatically. Use `--4deck` to force
  4-deck mode or `--2deck` to force 2-deck mode. Switching between 1P and 2P B2B
  preserves your 1P 4-deck preference.
- **Smart `LB` / `RB` switching**: A pure tap on **LB** jumps to the Left stack
  (or flips `D1↔D3` when already on it); **RB** jumps to the Right stack (or
  flips `D2↔D4`).
- **Mirror-symmetric Dual Volume / EQ swaps (all 6/6 pairs)**:
  - `LB + Right Stick` swaps the Left stack (`D3↔D1`).
  - `RB + Left Stick` swaps the Right stack (`D2↔D4`).
  - `LB + RB + Right Stick` performs the **Parallel Cross-Side Swap**: swaps the
    outer pair (`D3↔D4`) when focused on `D3` or `D4`, and the inner pair
    (`D1↔D2`) when focused on `D1` or `D2`.
  - `LB + RB + Left Stick` performs the **Diagonal Cross-Side Swap**: swaps
    `D3↔D2` (outer left ↔ inner right) when focused on `D3` or `D2`, and
    `D1↔D4` (inner left ↔ outer right) when focused on `D1` or `D4`. Left Stick
    navigation and X-loop sizing stay frozen while `LB + RB` are held, and you
    can switch seamlessly between `RStick` and `LStick` without releasing the
    bumpers.
  - Focused on Hi/Mid/Lo EQ swaps that EQ band; elsewhere swaps Volume. The
    HUD highlights both decks being swapped (showing `LStick` or `RStick`) and
    suppresses the single-bumper override banner while a dual swap is active.
- **Mirror-symmetric per-hand vinyl scratch**: In 1P 4-deck mode, each bumper
  scratches with its matching hand's stick while reserving the opposite stick
  for same-side dual swap:
  - Hold `LB + Left Stick` to scratch the Left deck (`D1` or `D3`).
  - Hold `RB + Right Stick` to scratch the Right deck (`D2` or `D4`).
- **4-Deck Library Picker & HUD**: Stage 3 of Library Mode displays a centered
  4-pill card (`DECK 3 | DECK 1 | DECK 2 | DECK 4`, Left Stick / LB / RB to pick,
  A to load, B to go back). Control highlights use distinct deck colors (D1
  cyan, D3 blue, D2 orange, D4 amber, Master purple) sourced from
  `~/.config/xbox-dj-midi/hud_layout_4deck.json`.

### v4.1 / v4.3 / v4.5 — Solo Clean-Cut (`Hold X + Y`) & EQ Blend / Bass-Swap Drop (`Hold X + M2`)

Hover onto any queued deck (or directly onto a specific hotcue `HC1–HC8`, e.g.
`D3_HC3`) and press **Hold X + Y** to cleanly cut and stop the playing other
deck(s) in this controller's domain via live Mixxx `ch 2 CC 125` (`0x7D`)
play-state bitmask feedback (falling back to all other decks in scope when no
other deck is reported playing: all 3 others in 1P 4-deck, the opposite deck in
1P 2-deck, or only your own side's other deck in 2P B2B) via `Vol → 0` + note 70
(`0x46`, exits active loops and stops playback), center the crossfader in 1P
mode, always slam the target deck's volume to **`127`** (100% max fader),
and launch via **CC 12 (`0x0C`, `XboxDJ.soloCutToHotcue`)** — `0` plays from
the current playhead, `1..8` jumps to that hotcue if enabled and plays. The
cursor stays put, and neither Track Load (`X` tap) nor Sync (`Y`) fires.

Press **Hold X + M2** (`dpad_right` / right back paddle) for an automated
**EQ Blend / Bass-Swap Drop** using the same `CC 12` hotcue launcher and live
play-state targeting: outgoing deck(s) are limited strictly to currently playing
deck(s) from Mixxx `CC 125` (falling back to `prev_deck_` — the last deck your
cursor moved from — or the paired deck so idle decks are never touched).
Outgoing deck(s) keep playing or looping (no stop note 70, outgoing Volume CC 7
untouched) while their EQ snaps to **Hi=`95` (75%), Mid=`64` (50%, equalized/flat),
Lo=`0` (complete bass kill)**. The crossfader centers in 1P mode (untouched in 2P),
and the incoming focused deck drops in with tucked highs, boosted mids, 75% lows,
and neutral Filter (**Hi=`44` (~35%), Mid=`89` (70%), Lo=`95` (75%), Filter=`64`**)
at max volume (**`Vol → 127`**). Cursor stays on the focused node (does not jump
to `PLAY`), and `X` release emits no Track Load.
Preset totals: **231 controls, 59 handlers** across all 4 decks.

### v4.4 — Auto-Sync All Loaded Decks (`LB + RB + Y`)

Hold both bumpers (`LB + RB`) outside Library Mode and press **`Y`** to emit
`ch 3 / 0x92 note 0x35` (`[Master]`, `XboxDJ.autoSyncAll`). Mixxx locks the
first playing deck as `sync_leader` first (enabling `sync_enabled` on playing
deck(s) before any queued decks so the playing track's BPM never shifts), then
enables `sync_enabled = 1` on all loaded decks (`track_loaded > 0`) so queued
tracks snap straight to the playing leader. Focus stays unchanged, `SYNC ALL`
is recorded, holding `Y` does not repeat, releasing the bumpers suppresses
mirror/deck-flip, and Library Mode gates the chord off. Works identically in
1P 2-Deck, 1P 4-Deck, and 2P B2B.

## NoteOff hotcue/cue fix

Cue and hotcues 1–8 are *holdable momentaries*. The preset binds **both**
NoteOn (`0x9n`) and NoteOff (`0x8n`) of notes 37 / 39–42 / 57–60 to the same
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
  45-node graph. Colors: cyan `#22d3ee` D1, orange `#fb923c` D2, purple
  `#a78bfa` master; green `#4ade80` while A/B/Y is held, red `#f87171` on
  hotcue clear, gold `#facc15` on deck reset (EQ, filter, volume, and sync
  of that deck light up; Gain & Rate stay dark).
- **Floating tag**: a compact dark translucent tag docks just above the
  highlight box with the live value — `VOL D1 79%` plus a mini level bar on
  knobs, `A: Press  R3: Clear` on hotcues, `A: Cue  |  Hold A + B/M2: Cue->Play`
  on Cue, `A: Press` on other buttons, and `X: Loop Size` while X is held.
- **Combo cheat sheet**: a two-line dark pill docks on the bottom edge of the
  Mixxx window (it hides with the HUD). Line 2 includes
  `Start: Lib (Stick + A Enter/Load + B Back)`. Set `XBOX_DJ_HUD_NO_CHEAT=1`
  to suppress it. The terminal dashboard prints the same four-line sheet.
- **Library browser**: Sidebar draws a purple border on the left library
  column, Tracks draws it on the track list, and Deck Pick keeps that tracks
  border and centers a glass card (`LOAD SELECTED SONG TO:`) with a glowing
  Deck 1 (cyan) or Deck 2 (orange) pill.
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
  `~/.config/xbox-dj-midi/hud_layout.json` maps the 45 control ids plus
  `D1_JOG` and `D2_JOG` (47 boxes) in logical px relative to the Mixxx window:
  `x = win_x + ax*max(win_w, 1280) + dx`,
  `y = win_y + dy + ay*(win_h - ref_h) + (hide_menubar ? 0 : menubar_dy)`
  with `ref_h` 846, `ay` 0.1533, and `menubar_dy` 21. `ax` is a window-width
  fraction, so one file tracks the Mixxx window as it changes size. The file
  is reloaded automatically on mtime change.

The bridge broadcasts a compact JSON snapshot over UDP to `127.0.0.1:45821`
whenever the focused node, knob value, crossfader, deck, or button state
changes (plus a ~1 Hz heartbeat and a 700 ms echo of high-level events such
as `RESET D1` / `CLR HC1`); the overlay listens non-blocking on the GLib
main loop. On X11 or headless the overlay simply stays dark — the terminal
dashboard (`--monitor`) remains available.

## MIDI layout (110 bindings, 52 handlers)

| Channel | Notes | CCs |
|---------|-------|-----|
| Deck 1 (ch 1, `0x90`/`0x80`/`0xB0`) | 36 play, 37 cue*, 38 sync, 39–42 hotcues 1–4*, 43 PFL, 44 load, 46 loop, 48 loop double, 49 loop halve, 50 start, 51–54 hotcue 1–4 clear, 55 cue-play, 56 scratch touch*, 57–60 hotcues 5–8*, 61–64 hotcue 5–8 clear, 65 sync off, 66 drop-cut play, 67 drop-cut HC1, 70 drop-cut stop out | 1 gain, 2 high, 3 mid, 4 low, 5 filter, 7 volume, 10 rate, 11 scratch, 12 solo clean-cut (`0`=playhead, `1..8`=HC1–8) |
| Deck 2 (ch 2, `0x91`/`0x81`/`0xB1`) | same as Deck 1 | same as Deck 1 |
| Master / Library (ch 3, `0x92`/`0xB2`) | 44 lib up, 45 lib down, 46 focus prev, 47 focus next, 48 focus tracks, 49 focus sidebar, 50 enter, 51 move left, 52 move right, 53 (`0x35`) autoSyncAll | 1 main gain, 2 head gain, 4 balance, 5 head mix, 8 crossfader |

\* dual-bound NoteOn + NoteOff (cue, hotcues 1–8, scratch touch). Hotcue clear
(51–54 and 61–64) and the cue-play latch (55) are NoteOn-only. Scratch CC 11
is centered at 64: above is forward, below is rewind.

## Configuration

`~/.config/xbox-dj-midi/config.json` (missing keys fall back to defaults):

```json
{
  "deadzone": 0.12,
  "curve": 1.6,
  "relative_step": 0.025,
  "dual_swap_mult": 12.0,
  "nav_threshold": 0.60,
  "nav_initial_delay_ms": 380,
  "nav_repeat_ms": 160
}
```

The HUD's 47 boxes live in `~/.config/xbox-dj-midi/hud_layout.json`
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
xbox-dj-midi --self-test      # 71-check synthetic run on the real ALSA port
xbox-dj-midi --monitor        # live console dashboard (auto 1P 2D/4D & 2P B2B; q / Ctrl-C to quit)
xbox-dj-midi --4deck          # force 1P 4-Deck mode (ignore mixxx.cfg show_4decks)
xbox-dj-midi --2deck          # force 1P 2-Deck mode (ignore mixxx.cfg show_4decks)
xbox-dj-midi --verbose        # plain-text MIDI stream instead of dashboard
```

If the controller is unreachable, `--check-device` detects the `1a34:f517`
dongle stuck in idle (receiver-update) mode and prints recovery steps
(power-cycle the dongle, re-pair, check `dmesg`, reload udev rules).

## Files

| Path | Purpose |
|------|---------|
| `src/mapper.*` | Pure-C++ 45-node graph → MIDI translation (unit-tested) |
| `src/midi_out.*` | ALSA Sequencer client/port "Xbox DJ MIDI" |
| `src/usb_probe.*` | Device/dongle diagnostics |
| `src/hud_tx.*` | Non-blocking UDP state broadcaster (127.0.0.1:45821) for the HUD |
| `src/hud_overlay.cpp` | Native Wayland always-on-top click-through HUD (`xbox-dj-hud`, GTK4 layer-shell) |
| `src/self_test.cpp` | 71-check spatial self-test on the real ALSA port |
| `src/main.cpp` | 2D console dashboard, `--check-device`, `--verbose` |
| `mixxx/Xbox_DJ_MIDI.midi.xml` | Mixxx controller preset (110 bindings) |
| `mixxx/Xbox_DJ_MIDI.midi.js` | Mixxx controller script |
| `config/config.json` | Default tuning incl. nav timing |
| `config/hud_layout.json` | 47 HUD boxes (45 controls + two jog rings) for `xbox-dj-hud` |
| `config/hud_layout_4deck.json` | 4-deck HUD boxes (Decks 1–4 + jog rings) for `xbox-dj-hud` |
| `scripts/xbox-dj-start` | Run bridge + HUD + Mixxx with clean shutdown |
| `scripts/install-system.sh` | One-time Mixxx + udev install (sudo) |
| `scripts/verify_e2e.py` | Full closed-loop verification (ctest + ALSA capture + mapping test) |
| `tests/test_mapper.cpp` | Mapper unit tests (graph walks, latches, mirrors, B/Y/X) |
| `tests/test_mixxx_mapping.mjs` | Closed-loop XML+JS validation vs captured events |
