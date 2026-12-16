// Pure C++20 mapper: Xbox DJ controller input -> MIDI events.
// Spatial Console v2: 5x9 grid, B-gated left-stick navigation, right-stick
// knob turning, A activates focused button, R3 resets focused knob,
// LB/RB polar-mirror jumps, LT/RT always-on crossfader.
// No SDL / ALSA dependency; unit-testable in isolation.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace xboxdj {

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

// One cell of the Spatial DJ Console Grid.
struct GridCell {
    bool knob = false;      // true = [KNOB] (CC), false = [BTN] (NoteOn/Off)
    int channel = 0;        // 0-based MIDI channel
    int cc = 0;             // KNOB: CC number
    int note = 0;           // BTN: note number
    int def = 0;            // KNOB: latched default (R3 reset target)
    bool horizontal = false;// KNOB: +rightx axis (else -righty, stick up = increase)
    const char* label = "";
};

constexpr int kGridRows = 9;
constexpr int kGridCols = 5;

// The 45-cell grid, indexed [row][col]; row 0 = top, row 8 = bottom.
// Cursor starts at (col 2, row 8) = Crossfader. Left/right are mirror-symmetric.
extern const GridCell kGrid[kGridRows][kGridCols];

struct MapperConfig {
    double deadzone = 0.12;
    double curve = 1.6;
    double relative_step = 0.025;
    double nav_threshold = 0.50;      // left-stick deflection that starts navigation
    int nav_initial_delay_ms = 260;   // pause after the first navigation step
    int nav_repeat_ms = 130;          // continuous step interval once repeating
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
    int cursor_col() const { return col_; }
    int cursor_row() const { return row_; }
    const GridCell& focused() const { return kGrid[row_][col_]; }
    bool nav_navigating() const { return nav_active_; } // B held + stick deflected
    bool button_active() const { return active_ch_ >= 0; } // A held on a [BTN]
    int active_ch() const { return active_ch_; }   // channel of A-held button, -1 none
    int active_note() const { return active_note_; } // note of A-held button
    // Latched (last emitted) integer value of knob (ch, cc); 0 if never a knob cell.
    int knob_value(int ch, int cc) const;
    const MapperConfig& config() const { return cfg_; }

    void reset(); // re-latch every knob to its grid default

private:
    struct KnobState {
        double value = 0.0; // float accumulator (0..127)
        int sent = 0;       // last emitted integer
    };

    double shape_stick(double v) const;   // v in [-1, 1] -> [-1, 1]
    double shape_trigger(double t) const; // t in [0, 1]  -> [0, 1]
    void emit_cc(std::vector<MidiEvent>& out, int channel, int cc, int value, int& sent);
    void move_nav(int axis, int sign); // axis 1 = col, 2 = row; sign ±1
    static int knob_idx(int ch, int cc) { return ch * 16 + cc; }

    MapperConfig cfg_;

    // Cursor.
    int col_ = 2, row_ = 8;

    // Navigation state machine (B-gated left stick).
    bool nav_active_ = false;
    int nav_axis_ = 0;  // 0 none, 1 horizontal, 2 vertical
    int nav_sign_ = 0;  // -1 / +1
    int nav_timer_ms_ = 0;

    // A-button activation: remembers (ch, note) so NoteOff always replays.
    bool prev_a_ = false;
    int active_ch_ = -1;
    int active_note_ = 0;

    // Edge trackers for LB / RB / R3.
    bool prev_lb_ = false, prev_rb_ = false, prev_r3_ = false;

    // Latched knob state, indexed by ch*16+cc (ch 0..2, cc 0..15).
    std::array<KnobState, 3 * 16> knobs_{};
};

} // namespace xboxdj