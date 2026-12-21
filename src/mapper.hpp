// Pure C++20 mapper: Xbox DJ controller input -> MIDI events.
// Spatial Console v3.8: 45-node explicit spatial graph (Mixxx LateNight layout,
// hotcues 1–8) plus single-player pro controls.
// Left stick = always-on navigator along graph edges; right stick = master
// knob turner (relative CC 10 tempo/rate lever on D1_RATE / D2_RATE);
// A activates focused button; B = Loop on the active deck;
// X = tap Load / hold + Left Stick Up/Down = loop double/halve;
// Hold X + B = Drop Cut Play other deck / Hold X + A = Drop Cut HC1 + Play;
// Y = Sync + jump cursor to the active deck's Sync node;
// D-Pad Left/Right, L3, Back = instant zone jumps;
// Start opens the 3-stage library browser (Tracks -> Sidebar/Deck Pick);
// LB/RB pure tap = polar-mirror jumps;
// LB or RB held = off-deck override and vinyl scratch (spin a stick);
// LB+RB+RightStick = rapid opposite-direction dual-volume lever swap (3x);
// LB+RB+R3 = ultimate active-deck reset (Gain & Rate preserved, Sync off);
// A-on-Cue + M2/B = cue-play latch; LT/RT always-on crossfader.
// No SDL / ALSA dependency; unit-testable in isolation.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
namespace xboxdj {

// Interactive library browser. Off is the normal console. Start enters Tracks.
enum class LibraryStage : int { Off = 0, Sidebar = 1, Tracks = 2, DeckPick = 3 };

// One MIDI message produced by the mapper.
struct MidiEvent {
enum class Type : std::uint8_t { NoteOn, NoteOff, ControlChange };
Type type = Type::NoteOn;
std::uint8_t channel = 0; // 0-based MIDI channel
std::uint8_t data1 = 0;   // note number (buttons) or CC number
std::uint8_t data2 = 0;   // velocity (notes) or CC value
std::string describe() const;
};

// Normalized controller snapshot for one poll frame.
struct GamepadInput {
// Momentary buttons
bool a = false, b = false, x = false, y = false;
bool rb = false, lb = false;
bool start = false, back = false;
bool l3 = false, r3 = false;
bool dpad_up = false, dpad_down = false, dpad_left = false, dpad_right = false;
// Sticks: [-1, 1], SDL convention (up/left is negative)
float leftx = 0.0f, lefty = 0.0f, rightx = 0.0f, righty = 0.0f;
// Triggers: [0, 1]
float lt = 0.0f, rt = 0.0f;
};

// The 45 spatial nodes. Neighbor fields use kNodeNone (-1) for boundaries.
// Hotcues 5–8 are appended (they are not contiguous with HC1–4).
enum NodeId : int {
D1_CUE = 0, D1_PLAY, D1_HC1, D1_HC2, D1_HC3, D1_HC4, D1_SYNC, D1_RATE,
D1_EQ_HIGH, D1_EQ_MID, D1_EQ_LOW, D1_FILTER, D1_GAIN, D1_PFL, D1_VOL,
CROSSFADER,
D2_PFL, D2_GAIN, D2_VOL, D2_EQ_HIGH, D2_EQ_MID, D2_EQ_LOW, D2_FILTER,
MASTER_MAIN, MASTER_BAL, MASTER_HEAD, MASTER_HMIX,
D2_CUE, D2_PLAY, D2_HC1, D2_HC2, D2_HC3, D2_HC4, D2_SYNC, D2_RATE,
D1_START, D2_START,
D1_HC5, D1_HC6, D1_HC7, D1_HC8,
D2_HC5, D2_HC6, D2_HC7, D2_HC8,
NODE_COUNT
};
constexpr int kNodeCount = NODE_COUNT; // 45
constexpr NodeId kNodeNone = static_cast<NodeId>(-1);

struct Node {
NodeId id;
int deck;       // 1, 2, or 0 (master / crossfader)
bool knob;      // true = [KNOB] (CC), false = [BTN] (NoteOn/Off)
int channel;    // 0 = Deck 1, 1 = Deck 2, 2 = Master / Library
int cc;         // KNOB: CC number
int note;       // BTN: note number
int def;        // KNOB: latched default (R3 reset target)
bool horizontal;// KNOB: +rightx axis (else -righty, stick up = increase)
NodeId up = kNodeNone, down = kNodeNone, left = kNodeNone, right = kNodeNone;
NodeId mirror = kNodeNone; // LB/RB polar-opposite jump target
const char* label;
};

// The exact 45-node neighbor graph. CROSSFADER.up is dynamic (see Mapper).
extern const Node kNodes[kNodeCount];

struct MapperConfig {
double deadzone = 0.12;
double curve = 1.6;
double relative_step = 0.025;
double nav_threshold = 0.60;     // left-stick deflection that starts navigation
int nav_initial_delay_ms = 380;  // pause after the first navigation step
int nav_repeat_ms = 160;         // continuous step interval once repeating
};

// Loads the JSON config subset {deadzone, curve, relative_step, nav_threshold,
// nav_initial_delay_ms, nav_repeat_ms} from `path`. Missing file, malformed
// JSON, or out-of-range values fall back to defaults.
MapperConfig load_config(const std::string& path);

class Mapper {
public:
explicit Mapper(MapperConfig cfg = {});

// Processes one poll frame; returns the MIDI events to send, in order.
// dt_ms is real elapsed frame time (used for nav repeat + knob rate).
std::vector<MidiEvent> update(const GamepadInput& in, int dt_ms = 20);

// Spatial state (HUD + self-test).
NodeId focused() const { return focused_; }
const Node& focused_node() const { return kNodes[focused_]; }
int active_deck() const { return active_deck_; } // 1 or 2
bool library_mode() const { return library_stage_ != LibraryStage::Off; }
int library_stage() const { return static_cast<int>(library_stage_); }
int library_target_deck() const { return library_deck_; }
// 0 = not scratching, 1 = Deck 1 (LB), 2 = Deck 2 (RB).
int scratch_deck() const { return scratch_deck_; }
// 1 = LB held alone, 2 = RB held alone, 0 = neither or both.
int override_deck() const {
return lb_held_ && !rb_held_ ? 1 : rb_held_ && !lb_held_ ? 2 : 0;
}
bool nav_navigating() const { return nav_active_; } // stick deflected past threshold
bool button_active() const { return hold_a_.held; } // A held on a [BTN]
int active_ch() const { return hold_a_.held ? hold_a_.ch : -1; } // A-held button ch, -1 none
int active_note() const { return hold_a_.note; }   // A-held button note
bool b_held() const { return hold_b_.held; }    // Loop held (HUD indicator)
bool y_held() const { return hold_y_.held; }    // Sync held (HUD indicator)
bool x_held() const { return x_held_; }         // X held (loop-size mode HUD)
bool vol_swap_active() const { return vol_swap_active_; } // LB+RB dual-volume lever swap
// Latched (last emitted) integer value of knob (ch, cc); 0 if never a knob.
int knob_value(int ch, int cc) const;
// Last recorded high-level event ("RESET D1", "CLR HC1" ...); "" if none.
// event_seq() increments on every recorded event so consumers can detect
// fresh events without missing repeats of the same string.
const std::string& last_event() const { return last_event_; }
std::uint64_t event_seq() const { return event_seq_; }
const MapperConfig& config() const { return cfg_; }
// Neighbor queries (HUD compass / UDP broadcast): axis 1 = x, 2 = y;
// sign -1 = up/left, +1 = down/right. CROSSFADER up follows active_deck.
NodeId up_of(NodeId n) const;
NodeId neighbor(NodeId n, int axis, int sign) const;

void reset(); // re-latch every knob to its node default; cursor -> CROSSFADER

private:
struct KnobState {
double value = 0.0; // float accumulator (0..127)
int sent = 0;       // last emitted integer
};
// Momentary hold with NoteOff safety: remembers the pressed (ch, note) so
// the falling edge always replays NoteOff there, even if state moved on.
struct Hold {
bool held = false;
int ch = -1;
int note = 0;
};

double shape_stick(double v) const;   // v in [-1, 1] -> [-1, 1]
double shape_trigger(double t) const; // t in [0, 1]  -> [0, 1]
void emit_cc(std::vector<MidiEvent>& out, int channel, int cc, int value, int& sent);
void update_hold(Hold& h, bool pressed, int ch, int note, std::vector<MidiEvent>& out);
void emit_loop_size(std::vector<MidiEvent>& out, int sign); // -1 double, +1 halve
void set_focused(NodeId n); // updates active_deck when the node belongs to a deck
void move_nav(int axis, int sign);
void reset_nav();
void pulse_note(std::vector<MidiEvent>& out, int ch, int note);
void mark_override_used(int ovr);
void end_scratch(std::vector<MidiEvent>& out);
void apply_circular_scratch(const GamepadInput& in, int ovr, std::vector<MidiEvent>& out);
void ultimate_reset(std::vector<MidiEvent>& out);
void drop_cut(std::vector<MidiEvent>& out, bool use_hotcue1);
void quick_r3(std::vector<MidiEvent>& out);
void enter_library(std::vector<MidiEvent>& out);
void emit_library_step(std::vector<MidiEvent>& out, int axis, int sign);
void emit_cue_play(std::vector<MidiEvent>& out);
void record_event(std::string e) { last_event_ = std::move(e); ++event_seq_; }
static int knob_idx(int ch, int cc) { return ch * 16 + cc; }

MapperConfig cfg_;

// Cursor + active deck.
NodeId focused_ = CROSSFADER;
int active_deck_ = 1;

// Navigation state machine (always-on left stick).
bool nav_active_ = false;
int nav_axis_ = 0;  // 0 none, 1 horizontal, 2 vertical
int nav_sign_ = 0;  // -1 / +1
int nav_timer_ms_ = 0;

// Button holds (A on focused [BTN]; B / Y on the active deck).
Hold hold_a_, hold_b_, hold_y_;

// X hold state: tap = Load on release; hold + Left Stick Up/Down =
// loop double (note 48) / halve (note 49) on the deck active at press.
bool x_held_ = false;
int x_deck_ = 1;               // active deck captured on the X rising edge
bool x_used_for_loop_ = false; // loop sizing fired -> suppress Load on release
int loop_sign_ = 0;            // loop-size stick direction: -1 up, +1 down, 0 none
int loop_timer_ms_ = 0;        // loop-size repeat timer (nav cadence)

bool prev_dpad_up_ = false, prev_dpad_down_ = false;

// LB / RB tap-on-release state: held flags + the LB+RB chord latch that
// suppresses mirror jumps after an Ultimate Reset (LB+RB+R3).
// lb_used_ / rb_used_ latch when a new button rises during that bumper hold,
// so the release does not mirror (or switch library decks).
bool lb_held_ = false, rb_held_ = false, bumper_chord_ = false;
bool lb_used_ = false, rb_used_ = false;
bool vol_swap_active_ = false;

// 3-stage library browser (Start). Off until Start; Tracks is the entry stage.
LibraryStage library_stage_ = LibraryStage::Off;
int library_deck_ = 1;
bool b_swallowed_ = false; // B rising edge consumed (cue-play or library exit)
bool y_swallowed_ = false; // Y gated off (library) until release
// Vinyl scratch while exactly one bumper is held. scratch_deck_ is 0/1/2.
// scratch_stick_ is 0 none, 1 left stick, 2 right stick.
int scratch_deck_ = 0;
int scratch_stick_ = 0;
bool scratch_angle_valid_ = false;
double scratch_last_angle_ = 0.0;
double scratch_accum_ = 0.0;

// Hotcue holds under bumper override (notes 39..42). NoteOff uses the
// channel captured at the press, even if the override ends mid-hold.
Hold hold_hc_up_, hold_hc_down_, hold_hc_back_, hold_hc_start_;

// Edge trackers for A / R3 / X / Y / zone-jump buttons.
bool prev_a_ = false, prev_r3_ = false;
bool prev_x_ = false, prev_y_ = false;
bool prev_start_ = false, prev_back_ = false, prev_l3_ = false;
bool prev_dpad_left_ = false, prev_dpad_right_ = false;

// Latched knob state, indexed by ch*16+cc (ch 0..2, cc 0..15).
std::array<KnobState, 3 * 16> knobs_{};

// Fractional delta accumulators for relative CC 10 tempo/rate (ch 0..1).
std::array<double, 2> rate_accum_{0.0, 0.0};

// Telemetry: last high-level event string + monotonically increasing counter.
std::string last_event_;
std::uint64_t event_seq_ = 0;
};

// Exact enum-name string for every node ("D1_CUE" .. "D2_START"); "" if out
// of range. Used by the HUD UDP telemetry ("id" field).
const char* node_id_str(NodeId n);

} // namespace xboxdj
