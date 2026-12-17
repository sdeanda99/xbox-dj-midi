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
// Spatial Console v3.3: 37-node explicit neighbor graph (Mixxx LateNight
// layout). Fields: {id, deck, knob, channel, cc, note, def, horizontal,
// up, down, left, right, mirror, label}. kNodeNone = boundary.
// ---------------------------------------------------------------------------
const Node kNodes[kNodeCount] = {
// ---- DECK 1 ----
{D1_CUE,     1, false, 0, 0,  37, 0,   false, kNodeNone, D1_PLAY,   kNodeNone, D1_START,    D2_CUE,     "Cue D1"},
{D1_PLAY,    1, false, 0, 0,  36, 0,   false, D1_CUE,    kNodeNone, kNodeNone, D1_START,    D2_PLAY,    "Play D1"},
{D1_HC1,     1, false, 0, 0,  39, 0,   false, kNodeNone, D1_PLAY,   D1_START,  D1_HC2,      D2_HC1,     "Hc1 D1"},
{D1_HC2,     1, false, 0, 0,  40, 0,   false, kNodeNone, D1_PLAY,   D1_HC1,    D1_HC3,      D2_HC2,     "Hc2 D1"},
{D1_HC3,     1, false, 0, 0,  41, 0,   false, kNodeNone, D1_PLAY,   D1_HC2,    D1_HC4,      D2_HC3,     "Hc3 D1"},
{D1_HC4,     1, false, 0, 0,  42, 0,   false, D1_SYNC,   D1_PLAY,   D1_HC3,    D1_RATE,     D2_HC4,     "Hc4 D1"},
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
{D2_PLAY,    2, false, 1, 0,  36, 0,   false, D2_CUE,    kNodeNone, MASTER_HMIX,D2_START,   D1_PLAY,    "Play D2"},
{D2_HC1,     2, false, 1, 0,  39, 0,   false, kNodeNone, D2_PLAY,   D2_START,  D2_HC2,      D1_HC1,     "Hc1 D2"},
{D2_HC2,     2, false, 1, 0,  40, 0,   false, kNodeNone, D2_PLAY,   D2_HC1,    D2_HC3,      D1_HC2,     "Hc2 D2"},
{D2_HC3,     2, false, 1, 0,  41, 0,   false, kNodeNone, D2_PLAY,   D2_HC2,    D2_HC4,      D1_HC3,     "Hc3 D2"},
{D2_HC4,     2, false, 1, 0,  42, 0,   false, D2_SYNC,   D2_PLAY,   D2_HC3,    D2_RATE,     D1_HC4,     "Hc4 D2"},
{D2_SYNC,    2, false, 1, 0,  38, 0,   false, kNodeNone, D2_RATE,   D2_HC4,    kNodeNone,   D1_SYNC,    "Sync D2"},
{D2_RATE,    2, true,  1, 10,  0, 64,  false, D2_SYNC,   D2_PLAY,   D2_HC4,    kNodeNone,   D1_RATE,    "Rate D2"},
// ---- START/REW transport nodes (v3.2) ----
{D1_START,   1, false, 0, 0,  50, 0,   false, D1_CUE,    D1_PLAY,   D1_PLAY,   D1_HC1,      D2_START,   "Start/Rew D1"},
{D2_START,   2, false, 1, 0,  50, 0,   false, D2_CUE,    D2_PLAY,   D2_PLAY,   D2_HC1,      D1_START,   "Start/Rew D2"},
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

Mapper::Mapper(MapperConfig cfg) : cfg_(cfg) {
reset();
}

void Mapper::reset() {
focused_ = CROSSFADER;
active_deck_ = 1;
nav_active_ = false;
nav_axis_ = 0;
nav_sign_ = 0;
nav_timer_ms_ = 0;
hold_a_ = Hold{};
hold_b_ = Hold{};
hold_y_ = Hold{};
x_held_ = false;
x_deck_ = 1;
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
const int ch = x_deck_ - 1;
out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
static_cast<std::uint8_t>(ch),
static_cast<std::uint8_t>(note), 127});
out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
static_cast<std::uint8_t>(ch),
static_cast<std::uint8_t>(note), 0});
x_used_for_loop_ = true;
}

void Mapper::set_focused(NodeId n) {
focused_ = n;
const Node& nn = kNodes[n];
if (nn.deck == 1) active_deck_ = 1;
else if (nn.deck == 2) active_deck_ = 2;
// deck == 0 (master / crossfader) keeps the active deck.
}

// CROSSFADER up is dynamic: it points at the volume knob of the active deck.
NodeId Mapper::up_of(NodeId n) const {
if (n == CROSSFADER) return active_deck_ == 2 ? D2_VOL : D1_VOL;
return kNodes[n].up;
}

NodeId Mapper::neighbor(NodeId n, int axis, int sign) const {
const Node& node = kNodes[n];
if (axis == 1) return sign > 0 ? node.right : node.left;
return sign > 0 ? node.down : up_of(n);
}

void Mapper::move_nav(int axis, int sign) {
const NodeId target = neighbor(focused_, axis, sign);
if (target == kNodeNone) return; // boundary: clamp
set_focused(target);
}

int Mapper::knob_value(int ch, int cc) const {
return knobs_[knob_idx(ch, cc)].sent;
}

std::vector<MidiEvent> Mapper::update(const GamepadInput& in, int dt_ms) {
std::vector<MidiEvent> out;
if (dt_ms < 1) dt_ms = 1;
const double rate = static_cast<double>(dt_ms) / 20.0; // normalize to 20 ms frames
const double step = cfg_.relative_step * 127.0 * rate;

// ---- LB / RB: polar-opposite mirror jump on TAP (release), not press ----
// The LB+RB chord latches bumper_chord_: once both bumpers are held, neither
// release mirror-jumps (the chord is reserved for the Ultimate Reset below).
// bumper_chord_ clears again when both bumpers are released.
if (in.lb && in.rb) bumper_chord_ = true;
if (!in.lb && lb_held_) {
if (!in.rb && !bumper_chord_) {
const Node& n = kNodes[focused_];
if (n.deck == 2) {
if (n.mirror != kNodeNone) set_focused(n.mirror);
} else if (n.deck == 0) {
set_focused(D1_VOL);
}
// deck == 1 stays.
}
}
lb_held_ = in.lb;
if (!in.rb && rb_held_) {
if (!in.lb && !bumper_chord_) {
const Node& n = kNodes[focused_];
if (n.deck == 1) {
if (n.mirror != kNodeNone) set_focused(n.mirror);
} else if (n.deck == 0) {
set_focused(D2_VOL);
}
// deck == 2 stays.
}
}
rb_held_ = in.rb;
if (!in.lb && !in.rb) bumper_chord_ = false;

// ---- X: tap = Load on release; hold = loop-size mode (Left Stick only) ----
// Processed BEFORE the left-stick block so the press frame already gates it.
if (in.x && !prev_x_) {
x_held_ = true;
x_used_for_loop_ = false;
x_deck_ = active_deck_;
// No MIDI on press: Load fires on release only when unused for loops.
} else if (!in.x && x_held_) {
x_held_ = false;
if (!x_used_for_loop_) {
out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
static_cast<std::uint8_t>(x_deck_ - 1), 44, 127});
out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
static_cast<std::uint8_t>(x_deck_ - 1), 44, 0});
}
// Reset loop-size repeat state; nav restarts fresh on the next deflection.
loop_sign_ = 0;
loop_timer_ms_ = 0;
nav_active_ = false;
nav_axis_ = 0;
nav_sign_ = 0;
nav_timer_ms_ = 0;
}
prev_x_ = in.x;

// ---- Left stick: ALWAYS-ON spatial navigator, or loop sizing under X ----
if (x_held_) {
// X held: the left stick NEVER moves the cursor. Up = loop double,
// Down = loop halve, same edge + 380/160 ms cadence as navigation.
const int sign = in.lefty < -cfg_.nav_threshold ? -1 // up = double
: in.lefty > cfg_.nav_threshold ? +1   // down = halve
: 0;
if (sign == 0) {
loop_sign_ = 0; // centered: reset the repeat state
loop_timer_ms_ = 0;
} else if (sign != loop_sign_) {
emit_loop_size(out, sign); // fresh flick: one immediate step
loop_sign_ = sign;
loop_timer_ms_ = cfg_.nav_initial_delay_ms;
} else {
loop_timer_ms_ -= dt_ms;
while (loop_timer_ms_ <= 0) {
emit_loop_size(out, loop_sign_);
loop_timer_ms_ += cfg_.nav_repeat_ms;
}
}
} else {
const double ax = std::fabs(in.leftx);
const double ay = std::fabs(in.lefty);
int axis = 0, sign = 0;
if (ax >= cfg_.nav_threshold || ay >= cfg_.nav_threshold) {
if (ax >= ay) { axis = 1; sign = in.leftx > 0 ? 1 : -1; } // left/right
else          { axis = 2; sign = in.lefty > 0 ? 1 : -1; } // SDL y+ = down
}
if (axis == 0) {
// Centered: stop navigating, reset repeat state.
nav_active_ = false;
nav_axis_ = 0;
nav_sign_ = 0;
nav_timer_ms_ = 0;
} else if (!nav_active_ || axis != nav_axis_ || sign != nav_sign_) {
// Fresh press or direction change: move one edge immediately.
move_nav(axis, sign);
nav_active_ = true;
nav_axis_ = axis;
nav_sign_ = sign;
nav_timer_ms_ = cfg_.nav_initial_delay_ms;
} else {
// Continuous stepping: wait initial delay, then every repeat_ms.
nav_timer_ms_ -= dt_ms;
while (nav_timer_ms_ <= 0) {
move_nav(axis, sign);
nav_timer_ms_ += cfg_.nav_repeat_ms;
}
}
}

// ---- Right stick: master knob turner (focused [KNOB] node only) ----
{
const Node& n = kNodes[focused_];
if (n.knob) {
double d;
if (n.horizontal) {
// +rightx drives horizontal knobs; fall back to -righty when
// |rightx| is inside the deadzone.
d = std::fabs(in.rightx) >= cfg_.deadzone ? static_cast<double>(in.rightx)
: -static_cast<double>(in.righty);
} else {
d = -static_cast<double>(in.righty); // stick up = increase
}
const double shaped = shape_stick(d);
if (shaped != 0.0) {
KnobState& k = knobs_[knob_idx(n.channel, n.cc)];
k.value = std::clamp(k.value + shaped * step, 0.0, 127.0);
emit_cc(out, n.channel, n.cc,
static_cast<int>(std::lround(k.value)), k.sent);
}
}
}
// Right stick NEVER moves the cursor.

// ---- A: activate / hold the focused [BTN] ----
if (in.a && !prev_a_) {
const Node& n = kNodes[focused_];
if (n.knob) {
hold_a_ = Hold{}; // A on a knob does nothing
} else {
update_hold(hold_a_, true, n.channel, n.note, out);
}
} else if (!in.a && prev_a_) {
update_hold(hold_a_, false, 0, 0, out);
}
prev_a_ = in.a;

// ---- B / Y: instant Loop / Sync on the active deck ----
update_hold(hold_b_, in.b, active_deck_ - 1, 46, out); // beatloop 4
update_hold(hold_y_, in.y, active_deck_ - 1, 38, out); // sync
if (in.y && !prev_y_) {
// Y also jumps the cursor to the active deck's Sync node.
set_focused(active_deck_ == 2 ? D2_SYNC : D1_SYNC);
}
prev_y_ = in.y;

// ---- Instant zone jumps (rising edges, active deck preserved) ----
if (in.dpad_left && !prev_dpad_left_) // M1 paddle -> Volume
set_focused(active_deck_ == 2 ? D2_VOL : D1_VOL);
if (in.dpad_right && !prev_dpad_right_) // M2 paddle -> Play
set_focused(active_deck_ == 2 ? D2_PLAY : D1_PLAY);
if (in.l3 && !prev_l3_) // L3 stick click -> Hotcue 1
set_focused(active_deck_ == 2 ? D2_HC1 : D1_HC1);
if (in.back && !prev_back_) // Back / View -> Filter
set_focused(active_deck_ == 2 ? D2_FILTER : D1_FILTER);
if (in.start && !prev_start_) // Start / Menu -> Crossfader (deck 0: deck kept)
set_focused(CROSSFADER);
prev_dpad_left_ = in.dpad_left;
prev_dpad_right_ = in.dpad_right;
prev_l3_ = in.l3;
prev_back_ = in.back;
prev_start_ = in.start;

// ---- D-Pad Up/Down: library browse (ch 2 notes 44 / 45, tap) ----
if (in.dpad_up && !prev_dpad_up_) {
out.push_back(MidiEvent{MidiEvent::Type::NoteOn, 2, 44, 127});
out.push_back(MidiEvent{MidiEvent::Type::NoteOff, 2, 44, 0});
}
if (in.dpad_down && !prev_dpad_down_) {
out.push_back(MidiEvent{MidiEvent::Type::NoteOn, 2, 45, 127});
out.push_back(MidiEvent{MidiEvent::Type::NoteOff, 2, 45, 0});
}
prev_dpad_up_ = in.dpad_up;
prev_dpad_down_ = in.dpad_down;

// ---- R3 ----
// LB+RB chord + R3 rising edge: Ultimate Active-Deck Reset — all 7 knobs of
// the active deck (EQ hi/mid/lo, filter, gain, rate = 64; volume = 100) are
// latched to their defaults and force-emitted. The single-node R3 path is
// skipped on that frame, and the chord latch keeps bumper releases silent.
// Plain R3 rising edge (no chord): reset the focused [KNOB] (force emit), or
// clear the focused deck hotcue on D1_HC1..4 / D2_HC1..4 (notes 51..54 =
// 0x33..0x36 per deck channel: ch 0 = Deck 1, ch 1 = Deck 2).
if (in.r3 && !prev_r3_) {
if (in.lb && in.rb) {
bumper_chord_ = true;
const int ch = active_deck_ - 1; // 0 = Deck 1, 1 = Deck 2
// {cc, def}: EQ_HIGH, EQ_MID, EQ_LOW, FILTER, GAIN, RATE, VOL.
static constexpr int kDeckKnobs[7][2] = {
{2, 64}, {3, 64}, {4, 64}, {5, 64}, {1, 64}, {10, 64}, {7, 100}};
for (const auto& kd : kDeckKnobs) {
KnobState& k = knobs_[knob_idx(ch, kd[0])];
k.value = kd[1];
k.sent = kd[1];
out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
static_cast<std::uint8_t>(ch),
static_cast<std::uint8_t>(kd[0]),
static_cast<std::uint8_t>(kd[1])});
}
record_event(active_deck_ == 2 ? "RESET D2" : "RESET D1");
} else {
const Node& n = kNodes[focused_];
if (n.knob) {
KnobState& k = knobs_[knob_idx(n.channel, n.cc)];
k.value = n.def;
k.sent = n.def;
out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
static_cast<std::uint8_t>(n.channel),
static_cast<std::uint8_t>(n.cc),
static_cast<std::uint8_t>(n.def)});
        } else if ((n.id >= D1_HC1 && n.id <= D1_HC4) ||
                   (n.id >= D2_HC1 && n.id <= D2_HC4)) {
            // Hotcue index 0..3 within the deck (the two decks are separate
            // enum ranges, so subtract the range base, not D1_HC1).
            const int k = (n.id >= D2_HC1)
                              ? static_cast<int>(n.id) - static_cast<int>(D2_HC1)
                              : static_cast<int>(n.id) - static_cast<int>(D1_HC1);
const int note = 51 + k;
out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
static_cast<std::uint8_t>(n.channel),
static_cast<std::uint8_t>(note), 127});
out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
static_cast<std::uint8_t>(n.channel),
static_cast<std::uint8_t>(note), 0});
record_event("CLR HC" + std::to_string(k + 1));
}
}
}
prev_r3_ = in.r3;

// ---- LT / RT: always-on crossfader (ch 2 CC 8), shares the exact same
// latched state as the CROSSFADER node. ----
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
if (auto v = find_number("nav_threshold"); v && *v > 0.0 && *v <= 1.0) cfg.nav_threshold = *v;
if (auto v = find_number("nav_initial_delay_ms"); v && *v >= 0 && *v <= 5000)
cfg.nav_initial_delay_ms = static_cast<int>(*v);
if (auto v = find_number("nav_repeat_ms"); v && *v > 0 && *v <= 2000)
cfg.nav_repeat_ms = static_cast<int>(*v);
return cfg;
}
} // namespace xboxdj
