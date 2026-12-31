// Pure C++20 mapper: Xbox DJ controller input -> MIDI events.
// Spatial Console v4.0: 85-node explicit spatial graph (Mixxx LateNight layout,
// Decks 1–4, hotcues 1–8), single-player 2-deck & 4-deck pro controls, and
// 2-Player B2B / 4-Deck mode.
// Left stick = always-on navigator along graph edges; right stick = master
// knob turner (relative CC 10 tempo/rate lever on Deck 1..4);
// A activates focused button; B = Loop on the active deck;
// X = tap Load / hold + Left Stick Up/Down = loop double/halve;
// Hold X + B = Drop Cut Play paired deck / Hold X + A = Drop Cut HC1 + Play /
// Hold X + Y = Solo Clean-Cut into focused deck / hotcue (stops all other decks);
// Hold X + M2 = EQ Blend / Bass-Swap Drop into focused deck / hotcue (outgoing keeps playing);
// Y = Sync + jump cursor to the active deck's Sync node;
// D-Pad Left/Right, L3, Back = instant zone jumps;
// Start opens the 3-stage library browser (Tracks -> Sidebar/Deck Pick);
// LB/RB pure tap = polar-mirror jumps (1P 2D), side/stack deck switch (1P 4D),
//   or same-side deck switch (2P: P1 Left: LB=D3, RB=D1; P2 Right: LB=D2, RB=D4);
// LB or RB held = off-deck override and vinyl scratch (Left Stick only in 1P 4D;
//   Right Stick triggers same-side D3<->D1 / D2<->D4 dual swap in 1P 4D);
// LB+RB+RightStick = rapid opposite-direction dual swap (default 12x,
//   full 0..127 range; Hi/Mid/Lo EQ when focused on EQ, Volume elsewhere);
//   in 1P 4D, LB+RB+LeftStick = diagonal cross-side swap (D3<->D2 / D1<->D4);
// LB+RB+Y = auto-sync all loaded decks to playing leader (ch 2 note 53);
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

// Target parameter pair for LB+RB+RightStick rapid opposite-direction swap.
enum class DualSwapTarget : int { None = 0, Vol = 1, EqHigh = 2, EqMid = 3, EqLow = 4 };

inline constexpr int dual_swap_cc(DualSwapTarget t) {
    switch (t) {
    case DualSwapTarget::Vol: return 7;
    case DualSwapTarget::EqHigh: return 2;
    case DualSwapTarget::EqMid: return 3;
    case DualSwapTarget::EqLow: return 4;
    default: return 0;
    }
}

// Player operating mode. Single uses the full 2-deck graph (D1/D2).
// Left (P1) owns outer-left D3 (LB) and inner-left D1 (RB).
// Right (P2) owns inner-right D2 (LB) and outer-right D4 (RB).
enum class PlayerSide : int { Single = 0, Left = 1, Right = 2 };

// 1-based deck (1..4) <-> 0-based MIDI channel (ch 2 is Master / Library).
inline constexpr int deck_to_channel(int deck) {
    switch (deck) {
    case 1: return 0;
    case 2: return 1;
    case 3: return 3;
    case 4: return 4;
    default: return 0;
    }
}

inline constexpr int channel_to_deck(int ch) {
    switch (ch) {
    case 0: return 1;
    case 1: return 2;
    case 3: return 3;
    case 4: return 4;
    default: return 0;
    }
}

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

// The 85 spatial nodes. Neighbor fields use kNodeNone (-1) for boundaries.
// Indices 0..44 are the original 2-deck graph (unchanged for 2D/2P compat).
// Indices 45..84 append Deck 3 (ch 3) and Deck 4 (ch 4) for 1P 4-Deck mode.
// Hotcues 5–8 are not contiguous with HC1–4 in Decks 1–2.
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
// ---- Deck 3 (indices 45..64, ch 3) ----
D3_START, D3_CUE, D3_PLAY,
D3_HC1, D3_HC2, D3_HC3, D3_HC4, D3_HC5, D3_HC6, D3_HC7, D3_HC8,
D3_SYNC, D3_RATE,
D3_EQ_HIGH, D3_EQ_MID, D3_EQ_LOW, D3_FILTER, D3_GAIN, D3_PFL, D3_VOL,
// ---- Deck 4 (indices 65..84, ch 4) ----
D4_START, D4_CUE, D4_PLAY,
D4_HC1, D4_HC2, D4_HC3, D4_HC4, D4_HC5, D4_HC6, D4_HC7, D4_HC8,
D4_SYNC, D4_RATE,
D4_EQ_HIGH, D4_EQ_MID, D4_EQ_LOW, D4_FILTER, D4_GAIN, D4_PFL, D4_VOL,
NODE_COUNT
};
constexpr int kNodeCount = NODE_COUNT; // 85
constexpr NodeId kNodeNone = static_cast<NodeId>(-1);

struct Node {
NodeId id;
int deck;       // 1..4, or 0 (master / crossfader)
bool knob;      // true = [KNOB] (CC), false = [BTN] (NoteOn/Off)
int channel;    // 0 = D1, 1 = D2, 2 = Master / Library, 3 = D3, 4 = D4
int cc;         // KNOB: CC number
int note;       // BTN: note number
int def;        // KNOB: latched default (R3 reset target)
bool horizontal;// KNOB: +rightx axis (else -righty, stick up = increase)
NodeId up = kNodeNone, down = kNodeNone, left = kNodeNone, right = kNodeNone;
NodeId mirror = kNodeNone; // LB/RB polar-opposite jump target
const char* label;
};

// The exact 85-node neighbor graph. CROSSFADER.up is dynamic (see Mapper).
extern const Node kNodes[kNodeCount];

struct MapperConfig {
double deadzone = 0.12;
double curve = 1.6;
double relative_step = 0.025;
double dual_swap_mult = 12.0;    // LB+RB+RightStick swap speed multiplier (~3-4 frames full sweep)
double nav_threshold = 0.60;     // left-stick deflection that starts navigation
int nav_initial_delay_ms = 380;  // pause after the first navigation step
int nav_repeat_ms = 160;         // continuous step interval once repeating
};

// Loads the JSON config subset {deadzone, curve, relative_step, dual_swap_mult,
// nav_threshold, nav_initial_delay_ms, nav_repeat_ms} from `path`. Missing file,
// malformed JSON, or out-of-range values fall back to defaults.
MapperConfig load_config(const std::string& path);

class Mapper {
public:
explicit Mapper(MapperConfig cfg = {}, PlayerSide side = PlayerSide::Single,
                bool four_deck = false);

// Processes one poll frame; returns the MIDI events to send, in order.
// dt_ms is real elapsed frame time (used for nav repeat + knob rate).
// library_blocked: true in 2P mode while the other player owns the Library.
std::vector<MidiEvent> update(const GamepadInput& in, int dt_ms = 20,
                              bool library_blocked = false);

// Switch between 1P (Single) and 2P (Left/Right) preserving knob latches.
void set_side(PlayerSide side);
PlayerSide side() const { return side_; }
// Switch between 1P 2-Deck and 1P 4-Deck mode preserving knob latches.
void set_four_deck(bool enabled);
bool four_deck() const { return four_deck_; }
bool is_1p_4deck() const { return four_deck_ && side_ == PlayerSide::Single; }
int left_deck() const { return left_deck_; }   // 1 or 3 in 1P 4-Deck
int right_deck() const { return right_deck_; } // 2 or 4 in 1P 4-Deck
int lb_deck() const;             // Single 2D: 1, 1P 4D: left_deck_, Left: 3, Right: 2
int rb_deck() const;             // Single 2D: 2, 1P 4D: right_deck_, Left: 1, Right: 4
int other_deck(int deck) const;  // paired deck on this controller
NodeId same_control_on_deck(NodeId cur, int target_deck) const;

// Safely release all active button/hotcue holds and vinyl scratch (e.g. on
// controller disconnect or mode switch) so Mixxx never keeps stuck notes.
std::vector<MidiEvent> release_all_holds();

// Shared crossfader helpers (ch 2 CC 8) for 2P sync between controllers.
double crossfader_value() const { return knobs_[knob_idx(2, 8)].value; }
int crossfader_sent() const { return knobs_[knob_idx(2, 8)].sent; }
void sync_crossfader(double value, int sent) {
    KnobState& k = knobs_[knob_idx(2, 8)];
    k.value = value;
    k.sent = sent;
}

// Spatial state (HUD + self-test).
NodeId focused() const { return focused_; }
const Node& focused_node() const { return kNodes[focused_]; }
int focused_channel() const;      // effective MIDI channel (0..4) for focused node
std::string focused_id_str() const; // e.g. "D3_VOL" when Left player is on Deck 3
std::string focused_label() const;  // e.g. "Vol D3" when Left player is on Deck 3
int active_deck() const { return active_deck_; } // 1..4
int prev_deck() const { return prev_deck_; }     // last deck cursor moved from
void set_playing_mask(std::uint8_t mask) { playing_mask_ = static_cast<std::uint8_t>(mask & 0x0Fu); }
std::uint8_t playing_mask() const { return playing_mask_; }
bool library_mode() const { return library_stage_ != LibraryStage::Off; }
int library_stage() const { return static_cast<int>(library_stage_); }
int library_target_deck() const { return library_deck_; }
// 0 = not scratching, 1..4 = deck being scratched.
int scratch_deck() const { return scratch_deck_; }
// Deck targeted by a single held bumper (lb_deck / rb_deck), or 0.
int override_deck() const {
    return lb_held_ && !rb_held_ ? lb_deck() : rb_held_ && !lb_held_ ? rb_deck() : 0;
}
bool nav_navigating() const { return nav_active_; } // stick deflected past threshold
bool button_active() const { return hold_a_.held; } // A held on a [BTN]
int active_ch() const { return hold_a_.held ? hold_a_.ch : -1; } // A-held button ch, -1 none
int active_note() const { return hold_a_.note; }   // A-held button note
bool b_held() const { return hold_b_.held; }    // Loop held (HUD indicator)
bool y_held() const { return hold_y_.held; }    // Sync held (HUD indicator)
bool x_held() const { return x_held_; }         // X held (loop-size mode HUD)
bool vol_swap_active() const { return dual_swap_target_ == DualSwapTarget::Vol; } // LB+RB dual-volume swap
bool dual_swap_active() const { return dual_swap_target_ != DualSwapTarget::None; }
DualSwapTarget dual_swap_target() const { return dual_swap_target_; }
int dual_swap_cc() const { return xboxdj::dual_swap_cc(dual_swap_target_); }
int dual_swap_left_deck() const { return dual_swap_left_deck_; }
int dual_swap_right_deck() const { return dual_swap_right_deck_; }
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

void reset(); // re-latch every knob to its node default; cursor -> default for side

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
void set_active_deck(int d); // remembers prev_deck_ when switching decks
std::vector<int> outgoing_decks_for_drop(int target_deck, bool single_fallback) const;
void set_focused(NodeId n); // updates active_deck in Single mode
void move_nav(int axis, int sign);
void reset_nav();
void pulse_note(std::vector<MidiEvent>& out, int ch, int note);
void mark_override_used(int ovr);
void end_scratch(std::vector<MidiEvent>& out);
void apply_circular_scratch(const GamepadInput& in, int ovr, std::vector<MidiEvent>& out);
void ultimate_reset(std::vector<MidiEvent>& out);
void drop_cut(std::vector<MidiEvent>& out, bool use_hotcue1);
void solo_cut_focused(std::vector<MidiEvent>& out);
void eq_blend_drop_focused(std::vector<MidiEvent>& out);
void quick_r3(std::vector<MidiEvent>& out);
void enter_library(std::vector<MidiEvent>& out);
void emit_library_step(std::vector<MidiEvent>& out, int axis, int sign);
void emit_cue_play(std::vector<MidiEvent>& out);
NodeId deck_node(NodeId d1_node, NodeId d2_node) const;
DualSwapTarget resolve_dual_swap_target() const;
void record_event(std::string e) { last_event_ = std::move(e); ++event_seq_; }
static int knob_idx(int ch, int cc) { return ch * 16 + cc; }

MapperConfig cfg_;
PlayerSide side_ = PlayerSide::Single;
bool four_deck_ = false;

// Cursor + active deck + per-side remembered decks for 1P 4-Deck mode.
NodeId focused_ = CROSSFADER;
int active_deck_ = 1;
int prev_deck_ = 2;
std::uint8_t playing_mask_ = 0; // bit 0..3 = Deck 1..4 live playing state from Mixxx
int left_deck_ = 1;
int right_deck_ = 2;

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
// so the release does not mirror (or switch library/same-side decks).
bool lb_held_ = false, rb_held_ = false, bumper_chord_ = false;
bool lb_used_ = false, rb_used_ = false;
DualSwapTarget dual_swap_target_ = DualSwapTarget::None;
int dual_swap_left_deck_ = 0;
int dual_swap_right_deck_ = 0;
// 1P 4-Deck LB+RB diagonal swap latch (Left Stick: D3<->D2 / D1<->D4).
bool cross_diag_active_ = false;
// 1P 4-Deck single-bumper same-side swap latch: 0 none, 1 LB (D3<->D1), 2 RB (D2<->D4).
int single_bumper_swap_side_ = 0;

// 3-stage library browser (Start). Off until Start; Tracks is the entry stage.
LibraryStage library_stage_ = LibraryStage::Off;
int library_deck_ = 1;
bool b_swallowed_ = false; // B rising edge consumed (cue-play or library exit)
bool y_swallowed_ = false; // Y gated off (library) until release
// Vinyl scratch while exactly one bumper is held. scratch_deck_ is 0 or 1..4.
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

// Latched knob state, indexed by ch*16+cc (ch 0..4, cc 0..15).
// ch 0=D1, ch 1=D2, ch 2=Master/Lib, ch 3=D3, ch 4=D4.
std::array<KnobState, 5 * 16> knobs_{};

// Fractional delta accumulators for relative CC 10 tempo/rate (indexed by ch 0..4).
std::array<double, 5> rate_accum_{0.0, 0.0, 0.0, 0.0, 0.0};

// Telemetry: last high-level event string + monotonically increasing counter.
std::string last_event_;
std::uint64_t event_seq_ = 0;
};

// Exact enum-name string for every node ("D1_CUE" .. "D4_VOL"); "" if out
// of range. Used by the HUD UDP telemetry ("id" field).
const char* node_id_str(NodeId n);

} // namespace xboxdj
