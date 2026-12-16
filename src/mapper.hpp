// Pure C++20 mapper: Xbox DJ controller input -> MIDI events.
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

struct MapperConfig {
    double deadzone = 0.12;
    double curve = 1.6;
    double relative_step = 0.025;
    int crossfader_initial = 64;
    std::array<int, 2> volume_initial = {100, 100}; // deck 1, deck 2 (CC 7)
    std::array<int, 2> filter_initial = {64, 64};   // CC 11
    std::array<int, 2> low_eq_initial = {64, 64};   // CC 12
};

// Loads the JSON config subset {deadzone, curve, relative_step} from `path`.
// Missing file, malformed JSON, or out-of-range values fall back to defaults.
MapperConfig load_config(const std::string& path);

class Mapper {
public:
    explicit Mapper(MapperConfig cfg = {});

    // Processes one poll frame; returns the MIDI events to send, in order.
    std::vector<MidiEvent> update(const GamepadInput& in);

    // Live state for the dashboard.
    int crossfader() const { return static_cast<int>(std::lround(crossfader_)); }
    int volume(int deck) const;  // deck: 0 = Deck 1, 1 = Deck 2
    int filter(int deck) const;
    int low_eq(int deck) const;
    int pitch(int deck) const;
    bool shift_active() const { return shift_; }
    const MapperConfig& config() const { return cfg_; }

    void reset(); // re-latch everything to initial values

    // Button note numbers (public so the self-test can assert without magic numbers).
    static constexpr int kNoteA = 36, kNoteB = 37, kNoteX = 38, kNoteY = 39,
                         kNoteRb = 40, kNoteL3R3 = 41, kNoteStart = 42,
                         kNoteBack = 43, kNoteDpadUp = 44, kNoteDpadDown = 45,
                         kNoteDpadLeft = 46, kNoteDpadRight = 47;
    // CC numbers.
    static constexpr int kCcVolume = 7, kCcCrossfader = 8, kCcPitch = 10,
                         kCcFilter = 11, kCcLowEq = 12;

private:
    enum BtnIdx {
        BtnA, BtnB, BtnX, BtnY, BtnRb, BtnLb, BtnStart, BtnBack,
        BtnL3, BtnR3, BtnDUp, BtnDDown, BtnDLeft, BtnDRight, BtnCount
    };

    double shape_stick(double v) const;   // v in [-1, 1] -> [-1, 1]
    double shape_trigger(double t) const; // t in [0, 1]  -> [0, 1]
    void emit_cc(std::vector<MidiEvent>& out, int channel, int cc, int value, int& sent);
    void reset_deck(int deck, std::vector<MidiEvent>& out); // L3/R3 reset to 64

    MapperConfig cfg_;
    bool shift_ = false;

    // Latched relative controls: float accumulator + last integer sent.
    double crossfader_ = 64.0;
    int crossfader_sent_ = 64;
    std::array<double, 2> volume_ = {100.0, 100.0};
    std::array<int, 2> volume_sent_ = {100, 100};
    std::array<double, 2> filter_ = {64.0, 64.0};
    std::array<int, 2> filter_sent_ = {64, 64};
    std::array<double, 2> low_eq_ = {64.0, 64.0};
    std::array<int, 2> low_eq_sent_ = {64, 64};
    std::array<int, 2> pitch_ = {64, 64};   // spring-back, never latched
    std::array<int, 2> pitch_sent_ = {64, 64};

    std::array<bool, BtnCount> prev_btn_{};
    // Channel each shifted button's NoteOn used; its NoteOff replays this.
    std::array<std::uint8_t, BtnCount> btn_ch_{};
};

} // namespace xboxdj
