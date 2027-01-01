#include "mapper.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
namespace xboxdj {
// ---------------------------------------------------------------------------
// Spatial Console v4.0: 85-node explicit neighbor graph (Mixxx LateNight
// layout, Decks 1–4). Fields: {id, deck, knob, channel, cc, note, def,
// horizontal, up, down, left, right, mirror, label}. kNodeNone = boundary.
// Indices 0..44 keep their exact 2-deck links for 1P 2D and 2P B2B compat.
// ---------------------------------------------------------------------------
const Node kNodes[kNodeCount] = {
// ---- DECK 1 ----
{D1_CUE,     1, false, 0, 0,  37, 0,   false, kNodeNone, D1_PLAY,   kNodeNone, D1_START,    D2_CUE,     "Cue D1"},
{D1_PLAY,    1, false, 0, 0,  36, 0,   false, D1_CUE,    kNodeNone, kNodeNone, D1_HC5,      D2_PLAY,    "Play D1"},
{D1_HC1,     1, false, 0, 0,  39, 0,   false, kNodeNone, D1_HC5,    D1_START,  D1_HC2,      D2_HC1,     "Hc1 D1"},
{D1_HC2,     1, false, 0, 0,  40, 0,   false, kNodeNone, D1_HC6,    D1_HC1,    D1_HC3,      D2_HC2,     "Hc2 D1"},
{D1_HC3,     1, false, 0, 0,  41, 0,   false, kNodeNone, D1_HC7,    D1_HC2,    D1_HC4,      D2_HC3,     "Hc3 D1"},
{D1_HC4,     1, false, 0, 0,  42, 0,   false, D1_SYNC,   D1_HC8,    D1_HC3,    D1_RATE,     D2_HC4,     "Hc4 D1"},
{D1_SYNC,    1, false, 0, 0,  38, 0,   false, kNodeNone, D1_RATE,   D1_HC4,    D1_EQ_HIGH,  D2_SYNC,    "Sync D1"},
{D1_RATE,    1, true,  0, 10,  0, 64,  false, D1_SYNC,   D1_PLAY,   D1_HC4,    D1_EQ_MID,   D2_RATE,    "Rate D1"},
{D1_EQ_HIGH, 1, true,  0, 2,   0, 64,  false, kNodeNone, D1_EQ_MID, D1_SYNC,   D1_GAIN,     D2_EQ_HIGH, "HiEq D1"},
{D1_EQ_MID,  1, true,  0, 3,   0, 64,  false, D1_EQ_HIGH,D1_EQ_LOW, D1_RATE,   D1_VOL,      D2_EQ_MID,  "MidEq D1"},
{D1_EQ_LOW,  1, true,  0, 4,   0, 64,  false, D1_EQ_MID, D1_FILTER, D1_RATE,   D1_VOL,      D2_EQ_LOW,  "LoEq D1"},
{D1_FILTER,  1, true,  0, 5,   0, 64,  false, D1_EQ_LOW, kNodeNone, D1_RATE,   CROSSFADER,  D2_FILTER,  "Filter D1"},
{D1_GAIN,    1, true,  0, 1,   0, 64,  false, kNodeNone, D1_VOL,    D1_EQ_HIGH,D1_PFL,      D2_GAIN,    "Gain D1"},
{D1_PFL,     1, false, 0, 0,  43, 0,   false, kNodeNone, D1_VOL,    D1_GAIN,   D2_PFL,      D2_PFL,     "Pfl D1"},
{D1_VOL,     1, true,  0, 7,   0, 100, false, D1_GAIN,   CROSSFADER,D1_EQ_LOW, D2_VOL,      D2_VOL,     "Vol D1"},
// ---- CROSSFADER (center) ----
{CROSSFADER, 0, true,  2, 8,   0, 64,  true,  kNodeNone, kNodeNone, D1_FILTER, D2_FILTER,   CROSSFADER, "Crossfader"},
// ---- DECK 2 strip + EQ ----
{D2_PFL,     2, false, 1, 0,  43, 0,   false, kNodeNone, D2_VOL,    D1_PFL,    D2_GAIN,     D1_PFL,     "Pfl D2"},
{D2_GAIN,    2, true,  1, 1,   0, 64,  false, kNodeNone, D2_VOL,    D2_PFL,    D2_EQ_HIGH,  D1_GAIN,    "Gain D2"},
{D2_VOL,     2, true,  1, 7,   0, 100, false, D2_GAIN,   CROSSFADER,D1_VOL,    D2_EQ_LOW,   D1_VOL,     "Vol D2"},
{D2_EQ_HIGH, 2, true,  1, 2,   0, 64,  false, kNodeNone, D2_EQ_MID, D2_GAIN,   MASTER_MAIN, D1_EQ_HIGH, "HiEq D2"},
{D2_EQ_MID,  2, true,  1, 3,   0, 64,  false, D2_EQ_HIGH,D2_EQ_LOW, D2_VOL,    MASTER_MAIN, D1_EQ_MID,  "MidEq D2"},
{D2_EQ_LOW,  2, true,  1, 4,   0, 64,  false, D2_EQ_MID, D2_FILTER, D2_VOL,    MASTER_HEAD, D1_EQ_LOW,  "LoEq D2"},
{D2_FILTER,  2, true,  1, 5,   0, 64,  false, D2_EQ_LOW, kNodeNone, CROSSFADER,MASTER_HEAD, D1_FILTER,  "Filter D2"},
// ---- MASTER ----
{MASTER_MAIN,0, true,  2, 1,   0, 64,  false, kNodeNone, MASTER_HEAD,D2_EQ_HIGH,MASTER_BAL, MASTER_MAIN,"Main"},
{MASTER_BAL, 0, true,  2, 4,   0, 64,  true,  kNodeNone, MASTER_HMIX,MASTER_MAIN,D2_CUE,    MASTER_BAL, "Balance"},
{MASTER_HEAD,0, true,  2, 2,   0, 64,  false, MASTER_MAIN,kNodeNone,D2_EQ_LOW, MASTER_HMIX, MASTER_HEAD,"Head"},
{MASTER_HMIX,0, true,  2, 5,   0, 64,  true,  MASTER_BAL,kNodeNone, MASTER_HEAD,D2_PLAY,    MASTER_HMIX,"HeadMix"},
// ---- DECK 2 buttons ----
{D2_CUE,     2, false, 1, 0,  37, 0,   false, kNodeNone, D2_PLAY,   MASTER_BAL,D2_START,    D1_CUE,     "Cue D2"},
{D2_PLAY,    2, false, 1, 0,  36, 0,   false, D2_CUE,    kNodeNone, MASTER_HMIX,D2_HC5,     D1_PLAY,    "Play D2"},
{D2_HC1,     2, false, 1, 0,  39, 0,   false, kNodeNone, D2_HC5,    D2_START,  D2_HC2,      D1_HC1,     "Hc1 D2"},
{D2_HC2,     2, false, 1, 0,  40, 0,   false, kNodeNone, D2_HC6,    D2_HC1,    D2_HC3,      D1_HC2,     "Hc2 D2"},
{D2_HC3,     2, false, 1, 0,  41, 0,   false, kNodeNone, D2_HC7,    D2_HC2,    D2_HC4,      D1_HC3,     "Hc3 D2"},
{D2_HC4,     2, false, 1, 0,  42, 0,   false, D2_SYNC,   D2_HC8,    D2_HC3,    D2_RATE,     D1_HC4,     "Hc4 D2"},
{D2_SYNC,    2, false, 1, 0,  38, 0,   false, kNodeNone, D2_RATE,   D2_HC4,    kNodeNone,   D1_SYNC,    "Sync D2"},
{D2_RATE,    2, true,  1, 10,  0, 64,  false, D2_SYNC,   D2_PLAY,   D2_HC4,    kNodeNone,   D1_RATE,    "Rate D2"},
// ---- START/REW transport nodes (v3.2) ----
{D1_START,   1, false, 0, 0,  50, 0,   false, D1_CUE,    D1_PLAY,   D1_PLAY,   D1_HC1,      D2_START,   "Start/Rew D1"},
{D2_START,   2, false, 1, 0,  50, 0,   false, D2_CUE,    D2_PLAY,   D2_PLAY,   D2_HC1,      D1_START,   "Start/Rew D2"},
// ---- Hotcues 5–8 (second row). Not contiguous with HC1–4 in the enum. ----
{D1_HC5,     1, false, 0, 0,  57, 0,   false, D1_HC1,    kNodeNone, D1_PLAY,   D1_HC6,      D2_HC5,     "Hc5 D1"},
{D1_HC6,     1, false, 0, 0,  58, 0,   false, D1_HC2,    kNodeNone, D1_HC5,    D1_HC7,      D2_HC6,     "Hc6 D1"},
{D1_HC7,     1, false, 0, 0,  59, 0,   false, D1_HC3,    kNodeNone, D1_HC6,    D1_HC8,      D2_HC7,     "Hc7 D1"},
{D1_HC8,     1, false, 0, 0,  60, 0,   false, D1_HC4,    kNodeNone, D1_HC7,    D1_RATE,     D2_HC8,     "Hc8 D1"},
{D2_HC5,     2, false, 1, 0,  57, 0,   false, D2_HC1,    kNodeNone, D2_PLAY,   D2_HC6,      D1_HC5,     "Hc5 D2"},
{D2_HC6,     2, false, 1, 0,  58, 0,   false, D2_HC2,    kNodeNone, D2_HC5,    D2_HC7,      D1_HC6,     "Hc6 D2"},
{D2_HC7,     2, false, 1, 0,  59, 0,   false, D2_HC3,    kNodeNone, D2_HC6,    D2_HC8,      D1_HC7,     "Hc7 D2"},
{D2_HC8,     2, false, 1, 0,  60, 0,   false, D2_HC4,    kNodeNone, D2_HC7,    D2_RATE,     D1_HC8,     "Hc8 D2"},
// ---- DECK 3 (indices 45..64, ch 3 — 1P 4-Deck mode) ----
{D3_START,   3, false, 3, 0,  50, 0,   false, D1_PLAY,   D3_PLAY,   D3_PLAY,   D3_HC1,      D4_START,   "Start/Rew D3"},
{D3_CUE,     3, false, 3, 0,  37, 0,   false, D1_PLAY,   D3_PLAY,   kNodeNone, D3_START,    D4_CUE,     "Cue D3"},
{D3_PLAY,    3, false, 3, 0,  36, 0,   false, D3_CUE,    kNodeNone, kNodeNone, D3_HC5,      D4_PLAY,    "Play D3"},
{D3_HC1,     3, false, 3, 0,  39, 0,   false, D1_HC5,    D3_HC5,    D3_START,  D3_HC2,      D4_HC1,     "Hc1 D3"},
{D3_HC2,     3, false, 3, 0,  40, 0,   false, D1_HC6,    D3_HC6,    D3_HC1,    D3_HC3,      D4_HC2,     "Hc2 D3"},
{D3_HC3,     3, false, 3, 0,  41, 0,   false, D1_HC7,    D3_HC7,    D3_HC2,    D3_HC4,      D4_HC3,     "Hc3 D3"},
{D3_HC4,     3, false, 3, 0,  42, 0,   false, D1_HC8,    D3_HC8,    D3_HC3,    D3_RATE,     D4_HC4,     "Hc4 D3"},
{D3_HC5,     3, false, 3, 0,  57, 0,   false, D3_HC1,    kNodeNone, D3_PLAY,   D3_HC6,      D4_HC5,     "Hc5 D3"},
{D3_HC6,     3, false, 3, 0,  58, 0,   false, D3_HC2,    kNodeNone, D3_HC5,    D3_HC7,      D4_HC6,     "Hc6 D3"},
{D3_HC7,     3, false, 3, 0,  59, 0,   false, D3_HC3,    kNodeNone, D3_HC6,    D3_HC8,      D4_HC7,     "Hc7 D3"},
{D3_HC8,     3, false, 3, 0,  60, 0,   false, D3_HC4,    kNodeNone, D3_HC7,    D3_RATE,     D4_HC8,     "Hc8 D3"},
{D3_SYNC,    3, false, 3, 0,  38, 0,   false, D1_RATE,   D3_RATE,   D3_HC4,    D3_FILTER,   D4_SYNC,    "Sync D3"},
{D3_RATE,    3, true,  3, 10,  0, 64,  false, D3_SYNC,   D3_PLAY,   D3_HC4,    D3_VOL,      D4_RATE,    "Rate D3"},
{D3_EQ_HIGH, 3, true,  3, 2,   0, 64,  false, D3_GAIN,   D3_EQ_MID, D1_SYNC,   D1_EQ_HIGH,  D4_EQ_HIGH, "HiEq D3"},
{D3_EQ_MID,  3, true,  3, 3,   0, 64,  false, D3_EQ_HIGH,D3_EQ_LOW, D1_RATE,   D1_EQ_MID,   D4_EQ_MID,  "MidEq D3"},
{D3_EQ_LOW,  3, true,  3, 4,   0, 64,  false, D3_EQ_MID, D3_FILTER, D3_SYNC,   D1_EQ_LOW,   D4_EQ_LOW,  "LoEq D3"},
{D3_FILTER,  3, true,  3, 5,   0, 64,  false, D3_EQ_LOW, D3_PFL,    D3_SYNC,   D1_FILTER,   D4_FILTER,  "Filter D3"},
{D3_GAIN,    3, true,  3, 1,   0, 64,  false, kNodeNone, D3_EQ_HIGH,D1_SYNC,   D1_GAIN,     D4_GAIN,    "Gain D3"},
{D3_PFL,     3, false, 3, 0,  43, 0,   false, D3_FILTER, D3_VOL,    D3_RATE,   D1_PFL,      D4_PFL,     "Pfl D3"},
{D3_VOL,     3, true,  3, 7,   0, 100, false, D3_PFL,    CROSSFADER,D3_RATE,   D1_VOL,      D4_VOL,     "Vol D3"},
// ---- DECK 4 (indices 65..84, ch 4 — 1P 4-Deck mode) ----
{D4_START,   4, false, 4, 0,  50, 0,   false, D2_PLAY,   D4_PLAY,   D4_PLAY,   D4_HC1,      D3_START,   "Start/Rew D4"},
{D4_CUE,     4, false, 4, 0,  37, 0,   false, D2_PLAY,   D4_PLAY,   MASTER_HMIX,D4_START,   D3_CUE,     "Cue D4"},
{D4_PLAY,    4, false, 4, 0,  36, 0,   false, D4_CUE,    kNodeNone, MASTER_HMIX,D4_HC5,     D3_PLAY,    "Play D4"},
{D4_HC1,     4, false, 4, 0,  39, 0,   false, D2_HC5,    D4_HC5,    D4_START,  D4_HC2,      D3_HC1,     "Hc1 D4"},
{D4_HC2,     4, false, 4, 0,  40, 0,   false, D2_HC6,    D4_HC6,    D4_HC1,    D4_HC3,      D3_HC2,     "Hc2 D4"},
{D4_HC3,     4, false, 4, 0,  41, 0,   false, D2_HC7,    D4_HC7,    D4_HC2,    D4_HC4,      D3_HC3,     "Hc3 D4"},
{D4_HC4,     4, false, 4, 0,  42, 0,   false, D2_HC8,    D4_HC8,    D4_HC3,    D4_RATE,     D3_HC4,     "Hc4 D4"},
{D4_HC5,     4, false, 4, 0,  57, 0,   false, D4_HC1,    kNodeNone, D4_PLAY,   D4_HC6,      D3_HC5,     "Hc5 D4"},
{D4_HC6,     4, false, 4, 0,  58, 0,   false, D4_HC2,    kNodeNone, D4_HC5,    D4_HC7,      D3_HC6,     "Hc6 D4"},
{D4_HC7,     4, false, 4, 0,  59, 0,   false, D4_HC3,    kNodeNone, D4_HC6,    D4_HC8,      D3_HC7,     "Hc7 D4"},
{D4_HC8,     4, false, 4, 0,  60, 0,   false, D4_HC4,    kNodeNone, D4_HC7,    D4_RATE,     D3_HC8,     "Hc8 D4"},
{D4_SYNC,    4, false, 4, 0,  38, 0,   false, D2_RATE,   D4_RATE,   D4_HC4,    kNodeNone,   D3_SYNC,    "Sync D4"},
{D4_RATE,    4, true,  4, 10,  0, 64,  false, D4_SYNC,   D4_PLAY,   D4_HC4,    kNodeNone,   D3_RATE,    "Rate D4"},
{D4_EQ_HIGH, 4, true,  4, 2,   0, 64,  false, D4_GAIN,   D4_EQ_MID, D2_EQ_HIGH,MASTER_MAIN, D3_EQ_HIGH, "HiEq D4"},
{D4_EQ_MID,  4, true,  4, 3,   0, 64,  false, D4_EQ_HIGH,D4_EQ_LOW, D2_EQ_MID, MASTER_MAIN, D3_EQ_MID,  "MidEq D4"},
{D4_EQ_LOW,  4, true,  4, 4,   0, 64,  false, D4_EQ_MID, D4_FILTER, D2_EQ_LOW, MASTER_HEAD, D3_EQ_LOW,  "LoEq D4"},
{D4_FILTER,  4, true,  4, 5,   0, 64,  false, D4_EQ_LOW, D4_PFL,    D2_FILTER, MASTER_HEAD, D3_FILTER,  "Filter D4"},
{D4_GAIN,    4, true,  4, 1,   0, 64,  false, kNodeNone, D4_EQ_HIGH,D2_GAIN,   MASTER_MAIN, D3_GAIN,    "Gain D4"},
{D4_PFL,     4, false, 4, 0,  43, 0,   false, D4_FILTER, D4_VOL,    D2_PFL,    MASTER_HEAD, D3_PFL,     "Pfl D4"},
{D4_VOL,     4, true,  4, 7,   0, 100, false, D4_PFL,    CROSSFADER,D2_VOL,    MASTER_HEAD, D3_VOL,     "Vol D4"},
};

// Exact enum-name string per node, for HUD telemetry ("id" field).
const char* node_id_str(NodeId n) {
static constexpr const char* kNames[kNodeCount] = {
"D1_CUE", "D1_PLAY", "D1_HC1", "D1_HC2", "D1_HC3", "D1_HC4", "D1_SYNC", "D1_RATE",
"D1_EQ_HIGH", "D1_EQ_MID", "D1_EQ_LOW", "D1_FILTER", "D1_GAIN", "D1_PFL", "D1_VOL",
"CROSSFADER",
"D2_PFL", "D2_GAIN", "D2_VOL", "D2_EQ_HIGH", "D2_EQ_MID", "D2_EQ_LOW", "D2_FILTER",
"MASTER_MAIN", "MASTER_BAL", "MASTER_HEAD", "MASTER_HMIX",
"D2_CUE", "D2_PLAY", "D2_HC1", "D2_HC2", "D2_HC3", "D2_HC4", "D2_SYNC", "D2_RATE",
"D1_START", "D2_START",
"D1_HC5", "D1_HC6", "D1_HC7", "D1_HC8",
"D2_HC5", "D2_HC6", "D2_HC7", "D2_HC8",
"D3_START", "D3_CUE", "D3_PLAY",
"D3_HC1", "D3_HC2", "D3_HC3", "D3_HC4", "D3_HC5", "D3_HC6", "D3_HC7", "D3_HC8",
"D3_SYNC", "D3_RATE",
"D3_EQ_HIGH", "D3_EQ_MID", "D3_EQ_LOW", "D3_FILTER", "D3_GAIN", "D3_PFL", "D3_VOL",
"D4_START", "D4_CUE", "D4_PLAY",
"D4_HC1", "D4_HC2", "D4_HC3", "D4_HC4", "D4_HC5", "D4_HC6", "D4_HC7", "D4_HC8",
"D4_SYNC", "D4_RATE",
"D4_EQ_HIGH", "D4_EQ_MID", "D4_EQ_LOW", "D4_FILTER", "D4_GAIN", "D4_PFL", "D4_VOL",
};
if (n < D1_CUE || n >= NODE_COUNT) return "";
return kNames[static_cast<int>(n)];
}

std::string MidiEvent::describe() const {
const char* tn = type == Type::NoteOn ? "NOTEON "
: type == Type::NoteOff ? "NOTEOFF"
: "CC ";
std::ostringstream os;
os << tn << " ch" << static_cast<int>(channel) << ' '
<< (type == Type::ControlChange ? "cc" : "note") << static_cast<int>(data1)
<< " val" << static_cast<int>(data2);
return os.str();
}

namespace {
// 20 per-deck control slots indexed by [deck - 1][slot] for O(1) twin mapping.
constexpr int kDeckSlotCount = 20;
constexpr int kSlotVol = 19;
constexpr NodeId kDeckNodes[4][kDeckSlotCount] = {
    {D1_START, D1_CUE, D1_PLAY, D1_HC1, D1_HC2, D1_HC3, D1_HC4, D1_HC5, D1_HC6, D1_HC7,
     D1_HC8, D1_SYNC, D1_RATE, D1_EQ_HIGH, D1_EQ_MID, D1_EQ_LOW, D1_FILTER, D1_GAIN, D1_PFL, D1_VOL},
    {D2_START, D2_CUE, D2_PLAY, D2_HC1, D2_HC2, D2_HC3, D2_HC4, D2_HC5, D2_HC6, D2_HC7,
     D2_HC8, D2_SYNC, D2_RATE, D2_EQ_HIGH, D2_EQ_MID, D2_EQ_LOW, D2_FILTER, D2_GAIN, D2_PFL, D2_VOL},
    {D3_START, D3_CUE, D3_PLAY, D3_HC1, D3_HC2, D3_HC3, D3_HC4, D3_HC5, D3_HC6, D3_HC7,
     D3_HC8, D3_SYNC, D3_RATE, D3_EQ_HIGH, D3_EQ_MID, D3_EQ_LOW, D3_FILTER, D3_GAIN, D3_PFL, D3_VOL},
    {D4_START, D4_CUE, D4_PLAY, D4_HC1, D4_HC2, D4_HC3, D4_HC4, D4_HC5, D4_HC6, D4_HC7,
     D4_HC8, D4_SYNC, D4_RATE, D4_EQ_HIGH, D4_EQ_MID, D4_EQ_LOW, D4_FILTER, D4_GAIN, D4_PFL, D4_VOL},
};

bool is_rate_node(NodeId id) {
    return id == D1_RATE || id == D2_RATE || id == D3_RATE || id == D4_RATE;
}

int deck_slot_of(NodeId cur) {
    const int d = kNodes[cur].deck;
    if (d < 1 || d > 4) return -1;
    for (int s = 0; s < kDeckSlotCount; ++s) {
        if (kDeckNodes[d - 1][s] == cur) return s;
    }
    return -1;
}

// 4-deck physical strip order: [ D3 | D1 | D2 | D4 ].
constexpr int kStripOrder[4] = {3, 1, 2, 4};
// Strip row slots top-to-bottom: GAIN, EQ_HIGH, EQ_MID, EQ_LOW, FILTER, PFL, VOL.
constexpr int kStripRows[7] = {17, 13, 14, 15, 16, 18, 19};

int strip_col_of(int deck) {
    for (int c = 0; c < 4; ++c) {
        if (kStripOrder[c] == deck) return c;
    }
    return -1;
}

int strip_row_of(int slot) {
    for (int r = 0; r < 7; ++r) {
        if (kStripRows[r] == slot) return r;
    }
    return -1;
}

int same_side_deck(int deck) {
    if (deck == 1) return 3;
    if (deck == 3) return 1;
    if (deck == 2) return 4;
    if (deck == 4) return 2;
    return deck;
}

NodeId neighbor_4deck(NodeId n, int axis, int sign, int active_deck) {
    const int d = kNodes[n].deck;
    // ---- CROSSFADER ----
    if (n == CROSSFADER) {
        if (axis == 2 && sign < 0) return kDeckNodes[std::clamp(active_deck, 1, 4) - 1][kSlotVol];
        if (axis == 2 && sign > 0) return kNodeNone;
        return sign < 0 ? D3_VOL : D4_VOL;
    }
    // ---- MASTER ----
    if (n == MASTER_MAIN && axis == 1 && sign < 0) return D4_EQ_HIGH;
    if (n == MASTER_HEAD && axis == 1 && sign < 0) return D4_PFL;
    if (n == MASTER_BAL && axis == 1 && sign > 0) return D2_CUE;
    if (n == MASTER_HMIX && axis == 1 && sign > 0) return D4_CUE;
    if (d == 0) {
        const Node& node = kNodes[n];
        return (axis == 1) ? (sign > 0 ? node.right : node.left)
                           : (sign > 0 ? node.down : node.up);
    }

    const int slot = deck_slot_of(n);
    // ---- 4-Deck Mixer Strip [ D3 | D1 | D2 | D4 ] ----
    const int col = strip_col_of(d);
    const int row = strip_row_of(slot);
    if (col >= 0 && row >= 0) {
        if (axis == 2) {
            if (sign < 0) return row == 0 ? kNodeNone : kDeckNodes[d - 1][kStripRows[row - 1]];
            return row == 6 ? CROSSFADER : kDeckNodes[d - 1][kStripRows[row + 1]];
        }
        if (sign < 0) {
            if (col > 0) return kDeckNodes[kStripOrder[col - 1] - 1][slot];
            // Left of D3 strip: top rows -> D1_SYNC/D1_RATE; lower rows -> D3_SYNC/D3_RATE.
            if (row == 0 || row == 1) return D1_SYNC;
            if (row == 2) return D1_RATE;
            if (row == 3 || row == 4) return D3_SYNC;
            return D3_RATE;
        }
        if (col < 3) return kDeckNodes[kStripOrder[col + 1] - 1][slot];
        // Right of D4 strip: top rows -> MASTER_MAIN; lower rows -> MASTER_HEAD.
        return row <= 2 ? MASTER_MAIN : MASTER_HEAD;
    }

    // ---- Deck <-> Mixer horizontal bridges ----
    if (axis == 1 && sign > 0) {
        if (n == D1_SYNC) return D3_GAIN;
        if (n == D1_RATE) return D3_EQ_MID;
        if (n == D3_SYNC) return D3_FILTER;
        if (n == D3_RATE) return D3_VOL;
    } else if (axis == 1 && sign < 0) {
        if (n == D2_CUE || n == D2_PLAY) return MASTER_BAL;
        if (n == D4_CUE || n == D4_PLAY) return MASTER_HMIX;
    }

    // ---- Vertical deck stacks: D1 above D3 (left), D2 above D4 (right) ----
    if (axis == 2) {
        if (sign > 0) {
            if (n == D1_PLAY) return D3_CUE;
            if (n == D1_HC5) return D3_HC1;
            if (n == D1_HC6) return D3_HC2;
            if (n == D1_HC7) return D3_HC3;
            if (n == D1_HC8) return D3_HC4;
            if (n == D1_RATE) return D3_SYNC;
            if (n == D2_PLAY) return D4_CUE;
            if (n == D2_HC5) return D4_HC1;
            if (n == D2_HC6) return D4_HC2;
            if (n == D2_HC7) return D4_HC3;
            if (n == D2_HC8) return D4_HC4;
            if (n == D2_RATE) return D4_SYNC;
        } else {
            if (n == D3_CUE || n == D3_START) return D1_PLAY;
            if (n == D3_HC1) return D1_HC5;
            if (n == D3_HC2) return D1_HC6;
            if (n == D3_HC3) return D1_HC7;
            if (n == D3_HC4) return D1_HC8;
            if (n == D3_SYNC) return D1_RATE;
            if (n == D4_CUE || n == D4_START) return D2_PLAY;
            if (n == D4_HC1) return D2_HC5;
            if (n == D4_HC2) return D2_HC6;
            if (n == D4_HC3) return D2_HC7;
            if (n == D4_HC4) return D2_HC8;
            if (n == D4_SYNC) return D2_RATE;
        }
    }

    const Node& node = kNodes[n];
    return (axis == 1) ? (sign > 0 ? node.right : node.left)
                       : (sign > 0 ? node.down : node.up);
}
} // namespace

Mapper::Mapper(MapperConfig cfg, PlayerSide side, bool four_deck)
    : cfg_(cfg), side_(side), four_deck_(four_deck) {
    reset();
}

int Mapper::lb_deck() const {
    if (side_ == PlayerSide::Left) return 3;  // outer-left
    if (side_ == PlayerSide::Right) return 2; // inner-right
    if (is_1p_4deck()) return left_deck_;     // 1P 4-Deck: 1 or 3
    return 1;                                 // Single 2D: Deck 1
}

int Mapper::rb_deck() const {
    if (side_ == PlayerSide::Left) return 1;  // inner-left
    if (side_ == PlayerSide::Right) return 4; // outer-right
    if (is_1p_4deck()) return right_deck_;    // 1P 4-Deck: 2 or 4
    return 2;                                 // Single 2D: Deck 2
}

int Mapper::other_deck(int deck) const {
    if (is_1p_4deck()) return (deck == 1 || deck == 3) ? right_deck_ : left_deck_;
    return deck == lb_deck() ? rb_deck() : lb_deck();
}

NodeId Mapper::same_control_on_deck(NodeId cur, int target_deck) const {
    if (target_deck < 1 || target_deck > 4) target_deck = 1;
    const int slot = deck_slot_of(cur);
    if (slot < 0) return kDeckNodes[target_deck - 1][kSlotVol];
    return kDeckNodes[target_deck - 1][slot];
}

int Mapper::focused_channel() const {
    const Node& n = kNodes[focused_];
    if (n.deck == 0) return n.channel;
    if (is_1p_4deck()) return n.channel;
    return deck_to_channel(active_deck_);
}

std::string Mapper::focused_id_str() const {
    std::string s = node_id_str(focused_);
    if (side_ == PlayerSide::Left && active_deck_ == 3 && s.rfind("D1_", 0) == 0) {
        s[1] = '3';
    } else if (side_ == PlayerSide::Right && active_deck_ == 4 && s.rfind("D2_", 0) == 0) {
        s[1] = '4';
    }
    return s;
}

std::string Mapper::focused_label() const {
    std::string s = kNodes[focused_].label;
    if (side_ == PlayerSide::Left && active_deck_ == 3 && s.size() >= 3 &&
        s.compare(s.size() - 3, 3, " D1") == 0) {
        s[s.size() - 1] = '3';
    } else if (side_ == PlayerSide::Right && active_deck_ == 4 && s.size() >= 3 &&
               s.compare(s.size() - 3, 3, " D2") == 0) {
        s[s.size() - 1] = '4';
    }
    return s;
}

NodeId Mapper::deck_node(NodeId d1_node, NodeId d2_node) const {
    if (side_ == PlayerSide::Left) return d1_node;
    if (side_ == PlayerSide::Right) return d2_node;
    if (is_1p_4deck()) return same_control_on_deck(d1_node, active_deck_);
    return active_deck_ == 2 ? d2_node : d1_node;
}

DualSwapTarget Mapper::resolve_dual_swap_target() const {
    switch (focused_) {
    case D1_EQ_HIGH:
    case D2_EQ_HIGH:
    case D3_EQ_HIGH:
    case D4_EQ_HIGH:
        return DualSwapTarget::EqHigh;
    case D1_EQ_MID:
    case D2_EQ_MID:
    case D3_EQ_MID:
    case D4_EQ_MID:
        return DualSwapTarget::EqMid;
    case D1_EQ_LOW:
    case D2_EQ_LOW:
    case D3_EQ_LOW:
    case D4_EQ_LOW:
        return DualSwapTarget::EqLow;
    default:
        return DualSwapTarget::Vol;
    }
}

void Mapper::set_side(PlayerSide side) {
    side_ = side;
    if (side_ == PlayerSide::Left) {
        if (active_deck_ != 1 && active_deck_ != 3) active_deck_ = 1;
        if (kNodes[focused_].deck == 3) focused_ = same_control_on_deck(focused_, 1);
        else if (kNodes[focused_].deck != 1) focused_ = D1_VOL;
        if (library_deck_ != 1 && library_deck_ != 3) library_deck_ = active_deck_;
        single_bumper_swap_side_ = 0;
    } else if (side_ == PlayerSide::Right) {
        if (active_deck_ != 2 && active_deck_ != 4) active_deck_ = 2;
        if (kNodes[focused_].deck == 4) focused_ = same_control_on_deck(focused_, 2);
        else if (kNodes[focused_].deck != 2) focused_ = D2_VOL;
        if (library_deck_ != 2 && library_deck_ != 4) library_deck_ = active_deck_;
        single_bumper_swap_side_ = 0;
    } else if (!four_deck_) {
        if (kNodes[focused_].deck == 3) focused_ = same_control_on_deck(focused_, 1);
        else if (kNodes[focused_].deck == 4) focused_ = same_control_on_deck(focused_, 2);
        if (active_deck_ == 3) active_deck_ = 1;
        else if (active_deck_ == 4) active_deck_ = 2;
        if (library_deck_ == 3) library_deck_ = 1;
        else if (library_deck_ == 4) library_deck_ = 2;
        left_deck_ = 1;
        right_deck_ = 2;
        single_bumper_swap_side_ = 0;
    } else {
        left_deck_ = (active_deck_ == 3) ? 3 : 1;
        right_deck_ = (active_deck_ == 4) ? 4 : 2;
    }
    reset_nav();
}

void Mapper::set_four_deck(bool enabled) {
    if (four_deck_ == enabled) return;
    four_deck_ = enabled;
    if (!enabled) {
        const int fd = kNodes[focused_].deck;
        if (fd == 3) focused_ = same_control_on_deck(focused_, 1);
        else if (fd == 4) focused_ = same_control_on_deck(focused_, 2);
        if (active_deck_ == 3) active_deck_ = 1;
        else if (active_deck_ == 4) active_deck_ = 2;
        if (library_deck_ == 3) library_deck_ = 1;
        else if (library_deck_ == 4) library_deck_ = 2;
        left_deck_ = 1;
        right_deck_ = 2;
        single_bumper_swap_side_ = 0;
        cross_diag_active_ = false;
        dual_swap_left_deck_ = 0;
        dual_swap_right_deck_ = 0;
        dual_swap_target_ = DualSwapTarget::None;
    } else if (side_ == PlayerSide::Single) {
        // Current focus (D1/D2/Master/Crossfader) is already a valid 4-deck node.
        left_deck_ = (active_deck_ == 3) ? 3 : 1;
        right_deck_ = (active_deck_ == 4) ? 4 : 2;
    }
    reset_nav();
}

std::vector<MidiEvent> Mapper::release_all_holds() {
    std::vector<MidiEvent> out;
    update_hold(hold_a_, false, 0, 0, out);
    update_hold(hold_b_, false, 0, 0, out);
    update_hold(hold_y_, false, 0, 0, out);
    update_hold(hold_hc_up_, false, 0, 0, out);
    update_hold(hold_hc_down_, false, 0, 0, out);
    update_hold(hold_hc_back_, false, 0, 0, out);
    update_hold(hold_hc_start_, false, 0, 0, out);
    end_scratch(out);
    x_held_ = false;
    x_used_for_loop_ = false;
    loop_sign_ = 0;
    loop_timer_ms_ = 0;
    lb_held_ = false;
    rb_held_ = false;
    bumper_chord_ = false;
    lb_used_ = false;
    rb_used_ = false;
    dual_swap_target_ = DualSwapTarget::None;
    dual_swap_left_deck_ = 0;
    dual_swap_right_deck_ = 0;
    cross_diag_active_ = false;
    single_bumper_swap_side_ = 0;
    library_stage_ = LibraryStage::Off;
    b_swallowed_ = false;
    y_swallowed_ = false;
    prev_a_ = prev_r3_ = prev_x_ = prev_y_ = false;
    prev_start_ = prev_back_ = prev_l3_ = false;
    prev_dpad_up_ = prev_dpad_down_ = prev_dpad_left_ = prev_dpad_right_ = false;
    reset_nav();
    return out;
}

void Mapper::reset() {
    if (side_ == PlayerSide::Left) {
        focused_ = D1_VOL;
        active_deck_ = 1;
        library_deck_ = 1;
    } else if (side_ == PlayerSide::Right) {
        focused_ = D2_VOL;
        active_deck_ = 2;
        library_deck_ = 2;
    } else {
        focused_ = CROSSFADER;
        active_deck_ = 1;
        library_deck_ = 1;
    }
    left_deck_ = 1;
    right_deck_ = 2;
    prev_deck_ = other_deck(active_deck_);
    playing_mask_ = 0;
    nav_active_ = false;
    nav_axis_ = 0;
    nav_sign_ = 0;
    nav_timer_ms_ = 0;
    hold_a_ = Hold{};
    hold_b_ = Hold{};
    hold_y_ = Hold{};
    hold_hc_up_ = Hold{};
    hold_hc_down_ = Hold{};
    hold_hc_back_ = Hold{};
    hold_hc_start_ = Hold{};
    x_held_ = false;
    x_deck_ = active_deck_;
    x_used_for_loop_ = false;
    loop_sign_ = 0;
    loop_timer_ms_ = 0;
    prev_dpad_up_ = false;
    prev_dpad_down_ = false;
    prev_dpad_left_ = false;
    prev_dpad_right_ = false;
    prev_a_ = false;
    prev_r3_ = false;
    prev_x_ = false;
    prev_y_ = false;
    prev_start_ = false;
    prev_back_ = false;
    prev_l3_ = false;
    lb_held_ = false;
    rb_held_ = false;
    bumper_chord_ = false;
    lb_used_ = false;
    rb_used_ = false;
    dual_swap_target_ = DualSwapTarget::None;
    dual_swap_left_deck_ = 0;
    dual_swap_right_deck_ = 0;
    cross_diag_active_ = false;
    single_bumper_swap_side_ = 0;
    library_stage_ = LibraryStage::Off;
    b_swallowed_ = false;
    y_swallowed_ = false;
    scratch_deck_ = 0;
    scratch_stick_ = 0;
    scratch_angle_valid_ = false;
    scratch_last_angle_ = 0.0;
    scratch_accum_ = 0.0;
    rate_accum_.fill(0.0);
    last_event_.clear();
    event_seq_ = 0;
    knobs_.fill(KnobState{});
    // Every knob node starts latched at its per-control default (no emission).
    for (int i = 0; i < kNodeCount; ++i) {
        const Node& n = kNodes[i];
        if (n.knob) {
            KnobState& k = knobs_[knob_idx(n.channel, n.cc)];
            k.value = n.def;
            k.sent = n.def;
            // Mirror Deck 1 defaults to Deck 3 (ch 3) and Deck 2 defaults to Deck 4 (ch 4).
            if (n.channel == 0) {
                KnobState& k3 = knobs_[knob_idx(3, n.cc)];
                k3.value = n.def;
                k3.sent = n.def;
            } else if (n.channel == 1) {
                KnobState& k4 = knobs_[knob_idx(4, n.cc)];
                k4.value = n.def;
                k4.sent = n.def;
            }
        }
    }
}

// Deadzone gate + exponential curve. Stick values keep their sign.
double Mapper::shape_stick(double v) const {
    const double a = std::fabs(v);
    if (a <= cfg_.deadzone) return 0.0;
    const double n = (a - cfg_.deadzone) / (1.0 - cfg_.deadzone);
    return std::copysign(std::pow(n, cfg_.curve), v);
}

// Trigger values are unipolar [0, 1].
double Mapper::shape_trigger(double t) const {
    if (t <= cfg_.deadzone) return 0.0;
    const double n = (t - cfg_.deadzone) / (1.0 - cfg_.deadzone);
    return std::pow(n, cfg_.curve);
}

void Mapper::emit_cc(std::vector<MidiEvent>& out, int channel, int cc, int value, int& sent) {
    value = std::clamp(value, 0, 127);
    if (value == sent) return; // emit ONLY when the integer 0..127 changes
    sent = value;
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(channel),
                             static_cast<std::uint8_t>(cc),
                             static_cast<std::uint8_t>(value)});
}

void Mapper::update_hold(Hold& h, bool pressed, int ch, int note,
                         std::vector<MidiEvent>& out) {
    if (pressed && !h.held) {
        h.held = true;
        h.ch = ch;
        h.note = note;
        out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                                 static_cast<std::uint8_t>(ch),
                                 static_cast<std::uint8_t>(note), 127});
    } else if (!pressed && h.held) {
        // Falling edge ALWAYS replays NoteOff for the remembered (ch, note).
        out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                                 static_cast<std::uint8_t>(h.ch),
                                 static_cast<std::uint8_t>(h.note), 0});
        h.held = false;
    }
}

// X hold + Left Stick Up/Down: loop double (48) / halve (49) pulses on the
// deck captured at the X press. Marks X as used so release skips Load.
void Mapper::emit_loop_size(std::vector<MidiEvent>& out, int sign) {
    const int note = sign < 0 ? 48 : 49;
    const int ch = deck_to_channel(x_deck_);
    out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                             static_cast<std::uint8_t>(ch),
                             static_cast<std::uint8_t>(note), 127});
    out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                             static_cast<std::uint8_t>(ch),
                             static_cast<std::uint8_t>(note), 0});
    x_used_for_loop_ = true;
}

void Mapper::set_active_deck(int d) {
    if (d != active_deck_ && d >= 1 && d <= 4) {
        prev_deck_ = active_deck_;
        active_deck_ = d;
    }
}

std::vector<int> Mapper::outgoing_decks_for_drop(int target_deck, bool single_fallback) const {
    std::vector<int> candidates;
    if (is_1p_4deck()) {
        for (int d = 1; d <= 4; ++d) {
            if (d != target_deck) candidates.push_back(d);
        }
    } else if (side_ == PlayerSide::Single) {
        for (int d = 1; d <= 2; ++d) {
            if (d != target_deck) candidates.push_back(d);
        }
    } else {
        if (lb_deck() != target_deck) candidates.push_back(lb_deck());
        if (rb_deck() != target_deck) candidates.push_back(rb_deck());
    }

    std::vector<int> playing;
    for (int d : candidates) {
        if (d >= 1 && d <= 4 && (playing_mask_ & (1u << (d - 1))) != 0) {
            playing.push_back(d);
        }
    }
    if (!playing.empty()) return playing;

    if (single_fallback) {
        if (std::find(candidates.begin(), candidates.end(), prev_deck_) != candidates.end()) {
            return {prev_deck_};
        }
        return {other_deck(target_deck)};
    }
    return candidates;
}

void Mapper::set_focused(NodeId n) {
    focused_ = n;
    if (side_ == PlayerSide::Single) {
        const Node& nn = kNodes[n];
        if (is_1p_4deck()) {
            if (nn.deck == 1 || nn.deck == 3) {
                set_active_deck(nn.deck);
                left_deck_ = nn.deck;
            } else if (nn.deck == 2 || nn.deck == 4) {
                set_active_deck(nn.deck);
                right_deck_ = nn.deck;
            }
            // deck == 0 (master / crossfader) keeps active_deck_, left_deck_, right_deck_.
        } else {
            if (nn.deck == 1) set_active_deck(1);
            else if (nn.deck == 2) set_active_deck(2);
            // deck == 0 (master / crossfader) keeps the active deck.
        }
    }
}

// CROSSFADER up is dynamic: it points at the volume knob of the active deck.
NodeId Mapper::up_of(NodeId n) const {
    if (is_1p_4deck()) return neighbor_4deck(n, 2, -1, active_deck_);
    if (n == CROSSFADER) return active_deck_ == 2 ? D2_VOL : D1_VOL;
    return kNodes[n].up;
}

NodeId Mapper::neighbor(NodeId n, int axis, int sign) const {
    if (is_1p_4deck()) return neighbor_4deck(n, axis, sign, active_deck_);
    const Node& node = kNodes[n];
    NodeId target = (axis == 1) ? (sign > 0 ? node.right : node.left)
                                : (sign > 0 ? node.down : up_of(n));
    if (side_ == PlayerSide::Single) return target;
    if (side_ == PlayerSide::Left) {
        if (target == kNodeNone || kNodes[target].deck != 1) return kNodeNone;
        return target;
    }
    // PlayerSide::Right: stay on deck 2 nodes, bridging cleanly over Master.
    if (axis == 1 && sign > 0) {
        if (n == D2_EQ_HIGH || n == D2_EQ_MID) return D2_CUE;
        if (n == D2_EQ_LOW || n == D2_FILTER) return D2_PLAY;
    } else if (axis == 1 && sign < 0) {
        if (n == D2_CUE) return D2_EQ_HIGH;
        if (n == D2_PLAY) return D2_EQ_LOW;
    }
    if (target == kNodeNone || kNodes[target].deck != 2) return kNodeNone;
    return target;
}

void Mapper::move_nav(int axis, int sign) {
    const NodeId target = neighbor(focused_, axis, sign);
    if (target == kNodeNone) return; // boundary: clamp
    set_focused(target);
}

void Mapper::reset_nav() {
    nav_active_ = false;
    nav_axis_ = 0;
    nav_sign_ = 0;
    nav_timer_ms_ = 0;
}

void Mapper::pulse_note(std::vector<MidiEvent>& out, int ch, int note) {
    out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                             static_cast<std::uint8_t>(ch),
                             static_cast<std::uint8_t>(note), 127});
    out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                             static_cast<std::uint8_t>(ch),
                             static_cast<std::uint8_t>(note), 0});
}

void Mapper::mark_override_used(int ovr) {
    if (ovr == lb_deck()) lb_used_ = true;
    else if (ovr == rb_deck()) rb_used_ = true;
}

void Mapper::end_scratch(std::vector<MidiEvent>& out) {
    if (scratch_deck_ == 0) return;
    out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                             static_cast<std::uint8_t>(deck_to_channel(scratch_deck_)),
                             56, 0});
    scratch_deck_ = 0;
    scratch_stick_ = 0;
    scratch_angle_valid_ = false;
    scratch_accum_ = 0.0;
}

void Mapper::ultimate_reset(std::vector<MidiEvent>& out) {
    const int ch = deck_to_channel(active_deck_);
    // {cc, def}: EQ_HIGH, EQ_MID, EQ_LOW, FILTER, VOL. Gain (CC 1) & Rate (CC 10) stay.
    static constexpr int kDeckKnobs[5][2] = {
        {2, 64}, {3, 64}, {4, 64}, {5, 64}, {7, 100}};
    for (const auto& kd : kDeckKnobs) {
        KnobState& k = knobs_[knob_idx(ch, kd[0])];
        k.value = kd[1];
        k.sent = kd[1];
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                 static_cast<std::uint8_t>(ch),
                                 static_cast<std::uint8_t>(kd[0]),
                                 static_cast<std::uint8_t>(kd[1])});
    }
    // Turn off Sync (note 65 / 0x41) without resetting Rate/tempo.
    pulse_note(out, ch, 65);
    record_event("RESET D" + std::to_string(active_deck_));
}

void Mapper::drop_cut(std::vector<MidiEvent>& out, bool use_hotcue1) {
    const int from_deck = x_deck_;
    const int to_deck = other_deck(from_deck);
    const int from_ch = deck_to_channel(from_deck);
    const int to_ch = deck_to_channel(to_deck);
    x_used_for_loop_ = true; // prevent Track Load (note 44) on X release

    // Cut outgoing deck volume (CC 7 -> 0).
    KnobState& kf = knobs_[knob_idx(from_ch, 7)];
    kf.value = 0.0;
    kf.sent = 0;
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(from_ch), 7, 0});

    // Raise incoming deck volume (CC 7 -> 100).
    KnobState& kt = knobs_[knob_idx(to_ch, 7)];
    kt.value = 100.0;
    kt.sent = 100;
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(to_ch), 7, 100});

    if (side_ == PlayerSide::Single) {
        // Center Crossfader (ch 2, CC 8 -> 64) in 1P mode.
        KnobState& kx = knobs_[knob_idx(2, 8)];
        kx.value = 64.0;
        kx.sent = 64;
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange, 2, 8, 64});

        const bool is_d1_d2 = (from_deck == 1 && to_deck == 2) ||
                              (from_deck == 2 && to_deck == 1);
        if (is_1p_4deck() && !is_d1_d2) {
            // Arbitrary 4-deck pair: 0x46 (stop outgoing) then 0x47/0x48 (start incoming).
            pulse_note(out, from_ch, 70);
            pulse_note(out, to_ch, use_hotcue1 ? 72 : 71);
        } else {
            // Trigger incoming deck drop-cut action (0x42 play / 0x43 hotcue1 + play).
            pulse_note(out, to_ch, use_hotcue1 ? 67 : 66);
        }

        // Switch focus (and active_deck_) to the incoming deck.
        if (is_1p_4deck()) {
            set_focused(same_control_on_deck(focused_, to_deck));
        } else if (kNodes[focused_].deck == from_deck && kNodes[focused_].mirror != kNodeNone) {
            set_focused(kNodes[focused_].mirror);
        } else {
            set_focused(to_deck == 2 ? D2_VOL : D1_VOL);
        }
    } else {
        // 2P same-side drop-cut (0x44 play / 0x45 hotcue1 + play: D1<->D3 or D2<->D4).
        // Leaves shared crossfader untouched and preserves relative node focus.
        pulse_note(out, to_ch, use_hotcue1 ? 69 : 68);
        set_active_deck(to_deck);
    }

    record_event((use_hotcue1 ? "DROP HC1 D" : "DROP->D") + std::to_string(to_deck));
}

void Mapper::solo_cut_focused(std::vector<MidiEvent>& out) {
    // Hold X + Y: cut & stop playing other decks in this controller's domain
    // (or all other decks when playing_mask_ == 0 for offline compat),
    // keep cursor right on focused_, and launch the focused deck (or focused HC1..HC8).
    x_used_for_loop_ = true; // prevent Track Load (note 44) on X release

    int target_deck = active_deck_;
    if (kNodes[focused_].deck != 0) {
        target_deck = is_1p_4deck()
                          ? kNodes[focused_].deck
                          : (side_ == PlayerSide::Single ? kNodes[focused_].deck : active_deck_);
    }
    const int target_ch = deck_to_channel(target_deck);

    const int slot = deck_slot_of(focused_);
    const int hotcue = (slot >= 3 && slot <= 10) ? (slot - 2) : 0;

    auto cut_outgoing = [&](int out_d) {
        const int out_ch = deck_to_channel(out_d);
        KnobState& ko = knobs_[knob_idx(out_ch, 7)];
        ko.value = 0.0;
        ko.sent = 0;
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                 static_cast<std::uint8_t>(out_ch), 7, 0});
        pulse_note(out, out_ch, 70);
    };

    for (int d : outgoing_decks_for_drop(target_deck, /*single_fallback=*/false)) {
        cut_outgoing(d);
    }

    if (side_ == PlayerSide::Single) {
        // Center Crossfader (ch 2, CC 8 -> 64) in 1P mode.
        KnobState& kx = knobs_[knob_idx(2, 8)];
        kx.value = 64.0;
        kx.sent = 64;
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange, 2, 8, 64});
    }

    // Always raise target deck volume to max (127 = 100% fader).
    KnobState& kt = knobs_[knob_idx(target_ch, 7)];
    kt.value = 127.0;
    kt.sent = 127;
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(target_ch), 7, 127});

    // Start target deck at the exact focused hotcue (1..8) or current playhead (0).
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(target_ch), 12,
                             static_cast<std::uint8_t>(hotcue)});

    if (hotcue > 0) {
        record_event("SOLO->D" + std::to_string(target_deck) + " HC" + std::to_string(hotcue));
    } else {
        record_event("SOLO->D" + std::to_string(target_deck));
    }
}

void Mapper::eq_blend_drop_focused(std::vector<MidiEvent>& out) {
    // Hold X + M2 (D-pad Right): automated EQ blend / bass-swap drop (v4.5).
    // Outgoing deck(s) keep playing/looping (Vol untouched, no stop note 70)
    // with bass killed, Mid equalized/flat, and High bumped to 75%
    // (Hi=95, Mid=64, Lo=0); incoming focused deck drops in with tucked High
    // (35%), 70% Mid, 75% Low, and neutral Filter (Hi=44, Mid=89, Lo=95,
    // Filter=64) at max volume (Vol=127) via CC 12 = hotcue/0.
    x_used_for_loop_ = true; // prevent Track Load (note 44) on X release

    int target_deck = active_deck_;
    if (kNodes[focused_].deck != 0) {
        target_deck = is_1p_4deck()
                          ? kNodes[focused_].deck
                          : (side_ == PlayerSide::Single ? kNodes[focused_].deck : active_deck_);
    }
    const int target_ch = deck_to_channel(target_deck);

    const int slot = deck_slot_of(focused_);
    const int hotcue = (slot >= 3 && slot <= 10) ? (slot - 2) : 0;

    auto force_cc = [&](int ch, int cc, int val) {
        KnobState& k = knobs_[knob_idx(ch, cc)];
        k.value = static_cast<double>(val);
        k.sent = val;
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                 static_cast<std::uint8_t>(ch),
                                 static_cast<std::uint8_t>(cc),
                                 static_cast<std::uint8_t>(val)});
    };

    auto blend_outgoing = [&](int out_d) {
        const int out_ch = deck_to_channel(out_d);
        force_cc(out_ch, 2, 95); // High EQ: 75%
        force_cc(out_ch, 3, 64); // Mid EQ: 50% (equalized / flat)
        force_cc(out_ch, 4, 0);  // Low EQ: complete bass kill
    };

    for (int d : outgoing_decks_for_drop(target_deck, /*single_fallback=*/true)) {
        blend_outgoing(d);
    }

    if (side_ == PlayerSide::Single) {
        // Center Crossfader (ch 2, CC 8 -> 64) in 1P mode.
        force_cc(2, 8, 64);
    }

    // Incoming (focused) deck: 35% High, 70% Mid, 75% Low, neutral filter, max volume.
    force_cc(target_ch, 2, 44);  // High EQ: ~35%
    force_cc(target_ch, 3, 89);  // Mid EQ: 70%
    force_cc(target_ch, 4, 95);  // Low EQ: 75%
    force_cc(target_ch, 5, 64);  // Filter: neutral flat
    force_cc(target_ch, 7, 127); // Volume = 100% max fader

    // Start target deck at the exact focused hotcue (1..8) or current playhead (0).
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                             static_cast<std::uint8_t>(target_ch), 12,
                             static_cast<std::uint8_t>(hotcue)});

    if (hotcue > 0) {
        record_event("EQ DROP->D" + std::to_string(target_deck) + " HC" + std::to_string(hotcue));
    } else {
        record_event("EQ DROP->D" + std::to_string(target_deck));
    }
}

void Mapper::quick_r3(std::vector<MidiEvent>& out) {
    const Node& n = kNodes[focused_];
    const int ch = focused_channel();
    if (n.knob) {
        if (is_rate_node(n.id)) rate_accum_[ch] = 0.0;
        KnobState& k = knobs_[knob_idx(ch, n.cc)];
        k.value = n.def;
        k.sent = n.def;
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                 static_cast<std::uint8_t>(ch),
                                 static_cast<std::uint8_t>(n.cc),
                                 static_cast<std::uint8_t>(n.def)});
    } else {
        // HC1–4 use notes 51..54; HC5–8 use notes 61..64 across all 4 decks.
        int note = 0;
        int hc = 0;
        const int slot = deck_slot_of(n.id);
        if (slot >= 3 && slot <= 6) { // HC1..HC4
            hc = slot - 2;
            note = 50 + hc;
        } else if (slot >= 7 && slot <= 10) { // HC5..HC8
            hc = slot - 2;
            note = 56 + hc; // 61..64
        }
        if (note != 0) {
            pulse_note(out, ch, note);
            record_event("CLR HC" + std::to_string(hc));
        }
    }
}

void Mapper::enter_library(std::vector<MidiEvent>& out) {
    if (hold_y_.held) update_hold(hold_y_, false, 0, 0, out);
    end_scratch(out);
    // Enter on the track list and point Mixxx [Library].focused_widget at it.
    library_stage_ = LibraryStage::Tracks;
    library_deck_ = active_deck_;
    reset_nav();
    pulse_note(out, 2, 48); // libraryFocusTracks
    record_event("LIBRARY D" + std::to_string(active_deck_));
}

void Mapper::emit_library_step(std::vector<MidiEvent>& out, int axis, int sign) {
    if (library_stage_ == LibraryStage::Sidebar) {
        if (axis == 1) pulse_note(out, 2, sign < 0 ? 51 : 52); // collapse / expand
        else pulse_note(out, 2, sign < 0 ? 44 : 45);
        return;
    }
    if (library_stage_ == LibraryStage::Tracks) {
        if (axis == 1) {
            if (sign < 0) {
                library_stage_ = LibraryStage::Sidebar;
                pulse_note(out, 2, 49); // libraryFocusSidebar
                record_event("LIBRARY SIDEBAR");
            } else {
                pulse_note(out, 2, 48); // keep the track list focused
            }
        } else {
            pulse_note(out, 2, sign < 0 ? 44 : 45);
        }
        return;
    }
    if (library_stage_ == LibraryStage::DeckPick) {
        // Pick the destination deck without moving the library selection.
        if (is_1p_4deck()) {
            if (axis == 1) {
                int idx = strip_col_of(library_deck_);
                if (idx < 0) idx = 1;
                idx = (idx + (sign < 0 ? 3 : 1)) % 4;
                library_deck_ = kStripOrder[idx];
            } else {
                library_deck_ = same_side_deck(library_deck_);
            }
        } else {
            if (axis == 1) library_deck_ = sign < 0 ? lb_deck() : rb_deck();
            else library_deck_ = other_deck(library_deck_);
        }
    }
}

void Mapper::emit_cue_play(std::vector<MidiEvent>& out) {
    pulse_note(out, hold_a_.ch, 55);
    record_event("CUE->PLAY D" + std::to_string(channel_to_deck(hold_a_.ch)));
}

int Mapper::knob_value(int ch, int cc) const {
    return knobs_[knob_idx(ch, cc)].sent;
}

namespace {
// Vinyl scratch: engage outside 0.45, keep tracking down to 0.35, then
// drop the angle so a return to the rim does not spring backwards.
// 128 ticks per revolution. SDL +y is down, so CCW decreases atan2.
constexpr double kScratchEngageRadius = 0.45;
constexpr double kScratchReleaseRadius = 0.35;
constexpr double kPi = 3.14159265358979323846;
constexpr double kScratchTicksPerRad = 128.0 / (2.0 * kPi);
} // namespace

void Mapper::apply_circular_scratch(const GamepadInput& in, int ovr,
                                    std::vector<MidiEvent>& out) {
    const double raw_rL = std::hypot(static_cast<double>(in.leftx), static_cast<double>(in.lefty));
    const double raw_rR = std::hypot(static_cast<double>(in.rightx), static_cast<double>(in.righty));
    // In 1P 4-Deck mode, single-bumper controls are mirror-symmetric per hand:
    //   LB (left hand):  Left Stick scratches, Right Stick swaps D3<->D1.
    //   RB (right hand): Right Stick scratches, Left Stick swaps D2<->D4.
    // In 2-deck and 2P modes, either stick can scratch.
    const double rL = (is_1p_4deck() && in.rb && !in.lb) ? 0.0 : raw_rL;
    const double rR = (is_1p_4deck() && in.lb && !in.rb) ? 0.0 : raw_rR;
    if (scratch_deck_ != 0 && scratch_deck_ != ovr) end_scratch(out);

    auto stick_xy = [&](int stick, double& sx, double& sy) {
        if (stick == 1) {
            sx = in.leftx;
            sy = in.lefty;
        } else {
            sx = in.rightx;
            sy = in.righty;
        }
    };

    if (scratch_deck_ == 0) {
        if (rL >= kScratchEngageRadius || rR >= kScratchEngageRadius) {
            scratch_stick_ = (rR > rL) ? 2 : 1;
            scratch_deck_ = ovr;
            mark_override_used(ovr);
            double sx = 0.0, sy = 0.0;
            stick_xy(scratch_stick_, sx, sy);
            scratch_last_angle_ = std::atan2(sy, sx);
            scratch_angle_valid_ = true;
            scratch_accum_ = 0.0;
            out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                                     static_cast<std::uint8_t>(deck_to_channel(ovr)), 56, 127});
            record_event("SCRATCH D" + std::to_string(ovr));
        }
        return;
    }

    const double sr = scratch_stick_ == 1 ? rL : rR;
    if (sr < kScratchReleaseRadius) {
        scratch_angle_valid_ = false;
        scratch_accum_ = 0.0;
        const int other = scratch_stick_ == 1 ? 2 : 1;
        const double other_r = other == 1 ? rL : rR;
        if (other_r >= kScratchEngageRadius) {
            scratch_stick_ = other;
            double sx = 0.0, sy = 0.0;
            stick_xy(scratch_stick_, sx, sy);
            scratch_last_angle_ = std::atan2(sy, sx);
            scratch_angle_valid_ = true;
        }
        return;
    }

    double sx = 0.0, sy = 0.0;
    stick_xy(scratch_stick_, sx, sy);
    const double theta = std::atan2(sy, sx);
    if (!scratch_angle_valid_) {
        scratch_last_angle_ = theta;
        scratch_angle_valid_ = true;
        scratch_accum_ = 0.0;
        return;
    }
    // (-pi, pi]. CCW (dtheta < 0) is forward; CW is rewind.
    const double dtheta = std::remainder(theta - scratch_last_angle_, 2.0 * kPi);
    scratch_accum_ += (-dtheta) * kScratchTicksPerRad;
    int delta = static_cast<int>(std::trunc(scratch_accum_));
    if (delta != 0) {
        scratch_accum_ -= static_cast<double>(delta);
        delta = std::clamp(delta, -63, 63);
        // Every non-zero frame emits, including a repeat of the same value.
        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                 static_cast<std::uint8_t>(deck_to_channel(ovr)),
                                 11,
                                 static_cast<std::uint8_t>(64 + delta)});
    }
    scratch_last_angle_ = theta;
}

namespace {
// Left-stick dominant axis. sign -1 = up/left, +1 = down/right. 0 = centered.
void stick_axis(double x, double y, double threshold, int& axis, int& sign) {
    const double ax = std::fabs(x);
    const double ay = std::fabs(y);
    axis = 0;
    sign = 0;
    if (ax < threshold && ay < threshold) return;
    if (ax >= ay) {
        axis = 1;
        sign = x > 0 ? 1 : -1;
    } else {
        axis = 2;
        sign = y > 0 ? 1 : -1;
    }
}
} // namespace

std::vector<MidiEvent> Mapper::update(const GamepadInput& in, int dt_ms,
                                      bool library_blocked) {
    std::vector<MidiEvent> out;
    if (dt_ms < 1) dt_ms = 1;
    const double rate = static_cast<double>(dt_ms) / 20.0; // normalize to 20 ms frames
    const double step = cfg_.relative_step * 127.0 * rate;

    // ---- LB / RB release: mirror (1P 2D), side/stack switch (1P 4D), 2P switch, or library ----
    // A pure tap (!used && !chord) keeps the polar-opposite mirror jump in 1P 2D,
    // flips stacked decks / jumps across sides in 1P 4D, or switches active_deck_
    // to lb_deck()/rb_deck() (preserving relative focus) in 2P.
    // In Library Mode that same tap selects/switches library_deck_.
    // Any new button that rose while the bumper was already held sets *_used_,
    // so the release does neither. The LB+RB chord latches bumper_chord_.
    if (in.lb && in.rb) bumper_chord_ = true;
    if (!in.lb && lb_held_) {
        if (single_bumper_swap_side_ == 1) single_bumper_swap_side_ = 0;
        if (!lb_used_ && !bumper_chord_) {
            if (library_mode()) {
                if (is_1p_4deck()) {
                    const int target = (library_deck_ == 2 || library_deck_ == 4)
                                           ? left_deck_
                                           : (library_deck_ == 1 ? 3 : 1);
                    library_deck_ = target;
                    set_active_deck(target);
                    left_deck_ = target;
                } else {
                    set_active_deck(lb_deck());
                    library_deck_ = lb_deck();
                }
            } else if (!in.rb) {
                if (is_1p_4deck()) {
                    const int cur_d = kNodes[focused_].deck;
                    const int target = (cur_d == 1 || cur_d == 3)
                                           ? (active_deck_ == 1 ? 3 : 1)
                                           : left_deck_;
                    set_focused(same_control_on_deck(focused_, target));
                    record_event("DECK D" + std::to_string(target));
                } else if (side_ == PlayerSide::Single) {
                    const Node& n = kNodes[focused_];
                    if (n.deck == 2) {
                        if (n.mirror != kNodeNone) set_focused(n.mirror);
                    } else if (n.deck == 0) {
                        set_focused(D1_VOL);
                    }
                } else if (active_deck_ != lb_deck()) {
                    set_active_deck(lb_deck());
                    record_event("DECK D" + std::to_string(active_deck_));
                }
            }
        }
        lb_used_ = false;
    }
    lb_held_ = in.lb;
    if (!in.rb && rb_held_) {
        if (single_bumper_swap_side_ == 2) single_bumper_swap_side_ = 0;
        if (!rb_used_ && !bumper_chord_) {
            if (library_mode()) {
                if (is_1p_4deck()) {
                    const int target = (library_deck_ == 1 || library_deck_ == 3)
                                           ? right_deck_
                                           : (library_deck_ == 2 ? 4 : 2);
                    library_deck_ = target;
                    set_active_deck(target);
                    right_deck_ = target;
                } else {
                    set_active_deck(rb_deck());
                    library_deck_ = rb_deck();
                }
            } else if (!in.lb) {
                if (is_1p_4deck()) {
                    const int cur_d = kNodes[focused_].deck;
                    const int target = (cur_d == 2 || cur_d == 4)
                                           ? (active_deck_ == 2 ? 4 : 2)
                                           : right_deck_;
                    set_focused(same_control_on_deck(focused_, target));
                    record_event("DECK D" + std::to_string(target));
                } else if (side_ == PlayerSide::Single) {
                    const Node& n = kNodes[focused_];
                    if (n.deck == 1) {
                        if (n.mirror != kNodeNone) set_focused(n.mirror);
                    } else if (n.deck == 0) {
                        set_focused(D2_VOL);
                    }
                } else if (active_deck_ != rb_deck()) {
                    set_active_deck(rb_deck());
                    record_event("DECK D" + std::to_string(active_deck_));
                }
            }
        }
        rb_used_ = false;
    }
    rb_held_ = in.rb;
    if (!in.lb && !in.rb) bumper_chord_ = false;

    const int ovr = (in.lb && !in.rb) ? lb_deck() : (in.rb && !in.lb) ? rb_deck() : 0;

    // ---- X: tap = Load on release; hold = loop-size mode (Left Stick only) ----
    // Processed BEFORE the left-stick / swap blocks so the press frame already gates them.
    // Library Mode gates X off unless a bumper override is active (override wins).
    if (in.x && !prev_x_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            x_held_ = true;
            x_used_for_loop_ = false;
            x_deck_ = ovr;
        } else if (!library_mode()) {
            x_held_ = true;
            x_used_for_loop_ = false;
            x_deck_ = active_deck_;
        }
    } else if (!in.x && x_held_) {
        x_held_ = false;
        if (!x_used_for_loop_ && !(library_mode() && ovr == 0)) {
            pulse_note(out, deck_to_channel(x_deck_), 44);
        }
        loop_sign_ = 0;
        loop_timer_ms_ = 0;
        reset_nav();
    }
    prev_x_ = in.x;

    // ---- Dual-swap gating (cross-side LB+RB, or 1P 4-Deck single-bumper opposite stick) ----
    const bool cross_swap_gate = in.lb && in.rb && !library_mode();
    if (cross_swap_gate && is_1p_4deck()) {
        const double r_mag = std::max(std::fabs(static_cast<double>(in.rightx)),
                                      std::fabs(static_cast<double>(in.righty)));
        const double l_mag = std::max(std::fabs(static_cast<double>(in.leftx)),
                                      std::fabs(static_cast<double>(in.lefty)));
        if (l_mag >= cfg_.deadzone && l_mag > r_mag) {
            cross_diag_active_ = true;
        } else if (r_mag >= cfg_.deadzone) {
            cross_diag_active_ = false;
        }
    } else {
        cross_diag_active_ = false;
    }
    bool single_swap_gate = false;
    if (is_1p_4deck() && !cross_swap_gate && !library_mode() && !x_held_ && ovr != 0) {
        const int cur_side = (in.lb && !in.rb) ? 1 : 2;
        if (single_bumper_swap_side_ != 0 && single_bumper_swap_side_ != cur_side) {
            single_bumper_swap_side_ = 0;
        }
        const double sx = (cur_side == 1) ? static_cast<double>(in.rightx)
                                          : static_cast<double>(in.leftx);
        const double sy = (cur_side == 1) ? static_cast<double>(in.righty)
                                          : static_cast<double>(in.lefty);
        const bool swap_stick_active =
            std::fabs(sx) >= cfg_.deadzone || std::fabs(sy) >= cfg_.deadzone;
        if (single_bumper_swap_side_ == 0 && swap_stick_active) {
            single_bumper_swap_side_ = cur_side;
            if (cur_side == 1) lb_used_ = true;
            else rb_used_ = true;
        }
        single_swap_gate = (single_bumper_swap_side_ != 0);
    } else {
        single_bumper_swap_side_ = 0;
    }

    const bool vol_swap_gate = cross_swap_gate || single_swap_gate;
    if (cross_swap_gate) {
        if (is_1p_4deck()) {
            const int focus_d = kNodes[focused_].deck != 0 ? kNodes[focused_].deck : active_deck_;
            if (cross_diag_active_) {
                if (focus_d == 3 || focus_d == 2) {
                    dual_swap_left_deck_ = 3;
                    dual_swap_right_deck_ = 2;
                } else {
                    dual_swap_left_deck_ = 1;
                    dual_swap_right_deck_ = 4;
                }
            } else {
                if (focus_d == 3 || focus_d == 4) {
                    dual_swap_left_deck_ = 3;
                    dual_swap_right_deck_ = 4;
                } else {
                    dual_swap_left_deck_ = 1;
                    dual_swap_right_deck_ = 2;
                }
            }
        } else {
            dual_swap_left_deck_ = lb_deck();
            dual_swap_right_deck_ = rb_deck();
        }
        dual_swap_target_ = resolve_dual_swap_target();
    } else if (single_swap_gate) {
        if (single_bumper_swap_side_ == 1) {
            dual_swap_left_deck_ = 3;
            dual_swap_right_deck_ = 1;
        } else {
            dual_swap_left_deck_ = 2;
            dual_swap_right_deck_ = 4;
        }
        dual_swap_target_ = resolve_dual_swap_target();
    } else {
        dual_swap_left_deck_ = 0;
        dual_swap_right_deck_ = 0;
        dual_swap_target_ = DualSwapTarget::None;
    }

    // ---- Left stick + vinyl scratch ----
    // Exactly one bumper, outside Library Mode, not holding X, and not in a
    // single-bumper same-side swap, freezes navigation and knob turns so a
    // stick can scratch that deck. X loop sizing takes priority (and ends
    // scratch). Library Mode browses. Otherwise always-on navigator.
    const bool scratch_gate = ovr != 0 && !library_mode() && !x_held_ && !single_swap_gate;
    if (scratch_gate) {
        reset_nav();
        loop_sign_ = 0;
        loop_timer_ms_ = 0;
        apply_circular_scratch(in, ovr, out);
    } else {
        end_scratch(out);
    }
    if (scratch_gate) {
        // Both sticks belong to the scratch gate. Navigation stays frozen.
    } else if (vol_swap_gate) {
        // Dual Vol/EQ swap freezes Left Stick navigation and X-loop sizing.
        reset_nav();
        loop_sign_ = 0;
        loop_timer_ms_ = 0;
    } else if (x_held_ && !(library_mode() && ovr == 0)) {
        const int sign = in.lefty < -cfg_.nav_threshold ? -1
                         : in.lefty > cfg_.nav_threshold ? +1
                                                          : 0;
        if (sign == 0) {
            loop_sign_ = 0;
            loop_timer_ms_ = 0;
        } else if (sign != loop_sign_) {
            emit_loop_size(out, sign);
            loop_sign_ = sign;
            loop_timer_ms_ = cfg_.nav_initial_delay_ms;
        } else {
            loop_timer_ms_ -= dt_ms;
            while (loop_timer_ms_ <= 0) {
                emit_loop_size(out, loop_sign_);
                loop_timer_ms_ += cfg_.nav_repeat_ms;
            }
        }
    } else if (library_mode()) {
        int axis = 0, sign = 0;
        stick_axis(in.leftx, in.lefty, cfg_.nav_threshold, axis, sign);
        if (axis == 0) {
            reset_nav();
        } else if (!nav_active_ || axis != nav_axis_ || sign != nav_sign_) {
            emit_library_step(out, axis, sign);
            nav_active_ = true;
            nav_axis_ = axis;
            nav_sign_ = sign;
            nav_timer_ms_ = cfg_.nav_initial_delay_ms;
        } else {
            nav_timer_ms_ -= dt_ms;
            while (nav_timer_ms_ <= 0) {
                emit_library_step(out, axis, sign);
                nav_timer_ms_ += cfg_.nav_repeat_ms;
            }
        }
    } else {
        int axis = 0, sign = 0;
        stick_axis(in.leftx, in.lefty, cfg_.nav_threshold, axis, sign);
        if (axis == 0) {
            reset_nav();
        } else if (!nav_active_ || axis != nav_axis_ || sign != nav_sign_) {
            move_nav(axis, sign);
            nav_active_ = true;
            nav_axis_ = axis;
            nav_sign_ = sign;
            nav_timer_ms_ = cfg_.nav_initial_delay_ms;
        } else {
            nav_timer_ms_ -= dt_ms;
            while (nav_timer_ms_ <= 0) {
                move_nav(axis, sign);
                nav_timer_ms_ += cfg_.nav_repeat_ms;
            }
        }
    }

    // ---- Right stick: dual-deck Vol/EQ swap (LB+RB or 1P4D opposite stick), or focused knob. ----
    // Frozen by the scratch gate and Library.
    if (vol_swap_gate) {
        const int cc = dual_swap_cc();
        const int left_d = dual_swap_left_deck_;
        const int right_d = dual_swap_right_deck_;
        const int left_ch = deck_to_channel(left_d);
        const int right_ch = deck_to_channel(right_d);
        const double swap_mult = cfg_.dual_swap_mult;
        const bool use_left_stick =
            (single_swap_gate && single_bumper_swap_side_ == 2) ||
            (cross_swap_gate && is_1p_4deck() && cross_diag_active_);
        const double swap_x = static_cast<double>(use_left_stick ? in.leftx : in.rightx);
        const double swap_y = static_cast<double>(use_left_stick ? in.lefty : in.righty);
        double delta_left = 0.0;
        double delta_right = 0.0;
        if (std::fabs(swap_x) >= std::fabs(swap_y)) {
            const double d = shape_stick(swap_x);
            delta_right = d * step * swap_mult;
            delta_left = -delta_right;
        } else {
            const double d = shape_stick(-swap_y);
            delta_left = (active_deck_ == right_d ? -d : d) * step * swap_mult;
            delta_right = -delta_left;
        }
        if (delta_left != 0.0 || delta_right != 0.0) {
            KnobState& kl = knobs_[knob_idx(left_ch, cc)];
            KnobState& kr = knobs_[knob_idx(right_ch, cc)];
            kl.value = std::clamp(kl.value + delta_left, 0.0, 127.0);
            kr.value = std::clamp(kr.value + delta_right, 0.0, 127.0);
            emit_cc(out, left_ch, cc, static_cast<int>(std::lround(kl.value)), kl.sent);
            emit_cc(out, right_ch, cc, static_cast<int>(std::lround(kr.value)), kr.sent);
        }
    } else if (!scratch_gate && !library_mode()) {
        const Node& n = kNodes[focused_];
        const int ch = focused_channel();
        if (n.knob) {
            if (is_rate_node(n.id)) {
                const double shaped = shape_stick(-static_cast<double>(in.righty));
                if (shaped == 0.0) {
                    rate_accum_[ch] = 0.0;
                } else {
                    rate_accum_[ch] += shaped * step;
                    int delta = static_cast<int>(std::trunc(rate_accum_[ch]));
                    if (delta != 0) {
                        rate_accum_[ch] -= static_cast<double>(delta);
                        delta = std::clamp(delta, -63, 63);
                        // Relative tempo/rate encoder: unconditionally emit every non-zero tick.
                        out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                                 static_cast<std::uint8_t>(ch), 10,
                                                 static_cast<std::uint8_t>(64 + delta)});
                        // Track cumulative drift so reset-preservation checks still see motion.
                        KnobState& k = knobs_[knob_idx(ch, 10)];
                        k.value = std::clamp(k.value + static_cast<double>(delta), 0.0, 127.0);
                        k.sent = static_cast<int>(std::lround(k.value));
                    }
                }
            } else {
                double d;
                if (n.horizontal) {
                    d = std::fabs(in.rightx) >= cfg_.deadzone ? static_cast<double>(in.rightx)
                                                                : -static_cast<double>(in.righty);
                } else {
                    d = -static_cast<double>(in.righty); // stick up = increase
                }
                const double shaped = shape_stick(d);
                if (shaped != 0.0) {
                    KnobState& k = knobs_[knob_idx(ch, n.cc)];
                    k.value = std::clamp(k.value + shaped * step, 0.0, 127.0);
                    emit_cc(out, ch, n.cc,
                            static_cast<int>(std::lround(k.value)), k.sent);
                }
            }
        }
    }

    // ---- A: focused button, override Cue, or Library load-and-exit ----
    // Runs before B / M2 so a same-frame A+B or A+M2 sees the cue hold.
    if (in.a && !prev_a_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_a_, true, deck_to_channel(ovr), 37, out);
        } else if (library_mode()) {
            if (library_stage_ == LibraryStage::Sidebar) {
                pulse_note(out, 2, 50); // libraryEnter: open the highlighted folder
                library_stage_ = LibraryStage::Tracks;
                reset_nav();
                record_event("LIBRARY TRACKS");
            } else if (library_stage_ == LibraryStage::Tracks) {
                library_stage_ = LibraryStage::DeckPick;
                library_deck_ = active_deck_;
                reset_nav();
                record_event("PICK DECK");
            } else if (library_stage_ == LibraryStage::DeckPick) {
                set_active_deck(library_deck_);
                if (is_1p_4deck()) {
                    if (library_deck_ == 1 || library_deck_ == 3) left_deck_ = library_deck_;
                    else if (library_deck_ == 2 || library_deck_ == 4) right_deck_ = library_deck_;
                }
                pulse_note(out, deck_to_channel(library_deck_), 44);
                record_event("LOAD D" + std::to_string(library_deck_));
                library_stage_ = LibraryStage::Off;
                reset_nav();
            }
        } else if (x_held_) {
            drop_cut(out, true);
        } else {
            const Node& n = kNodes[focused_];
            if (n.knob) hold_a_ = Hold{};
            else update_hold(hold_a_, true, focused_channel(), n.note, out);
        }
    } else if (!in.a && prev_a_) {
        update_hold(hold_a_, false, 0, 0, out);
    }
    prev_a_ = in.a;

    const bool cue_latch = hold_a_.held && hold_a_.note == 37;

    // ---- B: beatloop, cue-play latch, or Library exit ----
    // A swallowed press must stay swallowed for the whole hold, or the next
    // frame would start a beatloop (pressed && !held).
    if (!in.b) {
        if (hold_b_.held) update_hold(hold_b_, false, 0, 0, out);
        b_swallowed_ = false;
    } else if (!b_swallowed_ && !hold_b_.held) {
        if (cue_latch) {
            if (ovr != 0) mark_override_used(ovr);
            emit_cue_play(out);
            b_swallowed_ = true;
        } else if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_b_, true, deck_to_channel(ovr), 46, out);
        } else if (library_mode()) {
            if (library_stage_ == LibraryStage::DeckPick) {
                library_stage_ = LibraryStage::Tracks;
                pulse_note(out, 2, 48);
                reset_nav();
                record_event("LIBRARY TRACKS");
            } else if (library_stage_ == LibraryStage::Tracks) {
                library_stage_ = LibraryStage::Sidebar;
                pulse_note(out, 2, 49);
                reset_nav();
                record_event("LIBRARY SIDEBAR");
            } else {
                library_stage_ = LibraryStage::Off;
                reset_nav();
            }
            b_swallowed_ = true;
        } else if (x_held_) {
            drop_cut(out, false);
            b_swallowed_ = true;
        } else {
            update_hold(hold_b_, true, deck_to_channel(active_deck_), 46, out);
        }
    }

    // ---- Y: auto-sync all (LB+RB+Y), sync (+ cursor jump), override sync (no jump), or gated ----
    if (!in.y) {
        if (hold_y_.held) update_hold(hold_y_, false, 0, 0, out);
        y_swallowed_ = false;
    } else if (!y_swallowed_ && !hold_y_.held) {
        if (in.lb && in.rb && !library_mode()) {
            bumper_chord_ = true;
            end_scratch(out);
            pulse_note(out, 2, 53); // ch 2 note 53 (0x35): autoSyncAll
            record_event("SYNC ALL");
            y_swallowed_ = true;
        } else if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_y_, true, deck_to_channel(ovr), 38, out);
        } else if (library_mode()) {
            y_swallowed_ = true;
        } else if (x_held_) {
            solo_cut_focused(out);
            y_swallowed_ = true;
        } else {
            update_hold(hold_y_, true, deck_to_channel(active_deck_), 38, out);
            set_focused(deck_node(D1_SYNC, D2_SYNC));
        }
    }
    prev_y_ = in.y;

    // ---- M1 (D-pad Left): Volume jump, or PFL on the override deck ----
    if (in.dpad_left && !prev_dpad_left_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            pulse_note(out, deck_to_channel(ovr), 43);
        } else if (library_stage_ == LibraryStage::DeckPick) {
            if (is_1p_4deck()) {
                library_deck_ = (library_deck_ == 2 || library_deck_ == 4)
                                    ? left_deck_
                                    : (library_deck_ == 1 ? 3 : 1);
            } else {
                library_deck_ = lb_deck();
            }
        } else {
            set_focused(deck_node(D1_VOL, D2_VOL));
        }
    }
    prev_dpad_left_ = in.dpad_left;

    // ---- M2 (D-pad Right): Play jump, cue-play latch, or Play/Pause ----
    if (in.dpad_right && !prev_dpad_right_) {
        if (cue_latch) {
            if (ovr != 0) mark_override_used(ovr);
            emit_cue_play(out);
        } else if (ovr != 0) {
            mark_override_used(ovr);
            pulse_note(out, deck_to_channel(ovr), 36);
        } else if (library_stage_ == LibraryStage::DeckPick) {
            if (is_1p_4deck()) {
                library_deck_ = (library_deck_ == 1 || library_deck_ == 3)
                                    ? right_deck_
                                    : (library_deck_ == 2 ? 4 : 2);
            } else {
                library_deck_ = rb_deck();
            }
        } else if (!library_mode() && x_held_) {
            eq_blend_drop_focused(out);
        } else {
            set_focused(deck_node(D1_PLAY, D2_PLAY));
        }
    }
    prev_dpad_right_ = in.dpad_right;

    // ---- D-pad Up / Down: library browse, or holdable hotcues under override ----
    if (hold_hc_up_.held) {
        if (!in.dpad_up) update_hold(hold_hc_up_, false, 0, 0, out);
    } else if (in.dpad_up && !prev_dpad_up_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_hc_up_, true, deck_to_channel(ovr), 39, out);
        } else if (library_stage_ == LibraryStage::DeckPick) {
            library_deck_ = is_1p_4deck() ? same_side_deck(library_deck_)
                                          : other_deck(library_deck_);
        } else if (!library_blocked) {
            pulse_note(out, 2, 44);
        } else {
            record_event("LIB BUSY");
        }
    }
    prev_dpad_up_ = in.dpad_up;

    if (hold_hc_down_.held) {
        if (!in.dpad_down) update_hold(hold_hc_down_, false, 0, 0, out);
    } else if (in.dpad_down && !prev_dpad_down_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_hc_down_, true, deck_to_channel(ovr), 40, out);
        } else if (library_stage_ == LibraryStage::DeckPick) {
            library_deck_ = is_1p_4deck() ? same_side_deck(library_deck_)
                                          : other_deck(library_deck_);
        } else if (!library_blocked) {
            pulse_note(out, 2, 45);
        } else {
            record_event("LIB BUSY");
        }
    }
    prev_dpad_down_ = in.dpad_down;

    // ---- Back: Filter jump (also in Library Mode), or hotcue 3 under override ----
    if (hold_hc_back_.held) {
        if (!in.back) update_hold(hold_hc_back_, false, 0, 0, out);
    } else if (in.back && !prev_back_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_hc_back_, true, deck_to_channel(ovr), 41, out);
        } else {
            set_focused(deck_node(D1_FILTER, D2_FILTER));
        }
    }
    prev_back_ = in.back;

    // ---- Start: Library Mode toggle, or hotcue 4 under override ----
    if (hold_hc_start_.held) {
        if (!in.start) update_hold(hold_hc_start_, false, 0, 0, out);
    } else if (in.start && !prev_start_) {
        if (ovr != 0) {
            mark_override_used(ovr);
            update_hold(hold_hc_start_, true, deck_to_channel(ovr), 42, out);
        } else if (library_mode()) {
            library_stage_ = LibraryStage::Off;
            reset_nav();
            record_event("LIBRARY D" + std::to_string(active_deck_));
        } else if (library_blocked) {
            record_event("LIB BUSY");
        } else {
            enter_library(out);
        }
    }
    prev_start_ = in.start;

    // ---- L3: rising edge jumps to Hotcue 1 (no scratch) ----
    // Library Mode gates the jump. A rising edge during override consumes
    // the bumper so release does not mirror.
    if (in.l3 && !prev_l3_) {
        if (ovr != 0) mark_override_used(ovr);
        else if (!library_mode()) set_focused(deck_node(D1_HC1, D2_HC1));
    }
    prev_l3_ = in.l3;

    // ---- R3: rising edge. LB+RB+R3 resets (never scratches). ----
    // Otherwise a single bumper consumes the click, and a plain press resets
    // the focused knob or clears the focused hotcue. Library Mode gates that.
    if (in.r3 && !prev_r3_) {
        if (in.lb && in.rb) {
            bumper_chord_ = true;
            end_scratch(out);
            ultimate_reset(out);
        } else if (ovr != 0) {
            mark_override_used(ovr);
        } else if (!library_mode()) {
            quick_r3(out);
        }
    }
    prev_r3_ = in.r3;

    // ---- LT / RT: always-on crossfader (ch 2 CC 8), including Library Mode ----
    {
        KnobState& k = knobs_[knob_idx(2, 8)];
        const double lt = shape_trigger(in.lt);
        const double rt = shape_trigger(in.rt);
        if (lt != 0.0 || rt != 0.0) {
            k.value = std::clamp(k.value + (rt - lt) * step, 0.0, 127.0);
            emit_cc(out, 2, 8, static_cast<int>(std::lround(k.value)), k.sent);
        }
    }

    return out;
}

// ---------------------------------------------------------------------------
// Lightweight JSON config loader (subset: deadzone, curve, relative_step,
// nav_threshold, nav_initial_delay_ms, nav_repeat_ms).
// ---------------------------------------------------------------------------
MapperConfig load_config(const std::string& path) {
MapperConfig cfg;
std::ifstream f(path);
if (!f) return cfg;
const std::string content{(std::istreambuf_iterator<char>(f)),
std::istreambuf_iterator<char>()};
f.close();

auto find_number = [&](const char* key) -> std::optional<double> {
const std::string pat = std::string("\"") + key + "\"";
std::size_t p = content.find(pat);
if (p == std::string::npos) return std::nullopt;
p = content.find(':', p + pat.size());
if (p == std::string::npos) return std::nullopt;
try {
return std::stod(content.substr(p + 1));
} catch (...) {
return std::nullopt;
}
};

if (auto v = find_number("deadzone"); v && *v >= 0.0 && *v < 0.9) cfg.deadzone = *v;
if (auto v = find_number("curve"); v && *v > 0.0 && *v <= 10.0) cfg.curve = *v;
if (auto v = find_number("relative_step"); v && *v > 0.0 && *v <= 1.0) cfg.relative_step = *v;
if (auto v = find_number("dual_swap_mult"); v && *v > 0.0 && *v <= 100.0)
    cfg.dual_swap_mult = *v;
if (auto v = find_number("nav_threshold"); v && *v > 0.0 && *v <= 1.0) cfg.nav_threshold = *v;
if (auto v = find_number("nav_initial_delay_ms"); v && *v >= 0 && *v <= 5000)
cfg.nav_initial_delay_ms = static_cast<int>(*v);
if (auto v = find_number("nav_repeat_ms"); v && *v > 0 && *v <= 2000)
cfg.nav_repeat_ms = static_cast<int>(*v);
return cfg;
}
} // namespace xboxdj
