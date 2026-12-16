#include "mapper.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

namespace xboxdj {

std::string MidiEvent::describe() const {
    const char* tn = type == Type::NoteOn   ? "NOTEON "
                   : type == Type::NoteOff  ? "NOTEOFF"
                                            : "CC     ";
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
    crossfader_ = cfg_.crossfader_initial;
    crossfader_sent_ = cfg_.crossfader_initial;
    for (int d = 0; d < 2; ++d) {
        volume_[d] = cfg_.volume_initial[d];
        volume_sent_[d] = cfg_.volume_initial[d];
        filter_[d] = cfg_.filter_initial[d];
        filter_sent_[d] = cfg_.filter_initial[d];
        low_eq_[d] = cfg_.low_eq_initial[d];
        low_eq_sent_[d] = cfg_.low_eq_initial[d];
        pitch_[d] = 64;
        pitch_sent_[d] = 64;
    }
    prev_btn_.fill(false);
    btn_ch_.fill(0);
    shift_ = false;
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

// L3/R3: reset one deck's Filter (CC 11) and Low EQ (CC 12) to 64.
void Mapper::reset_deck(int deck, std::vector<MidiEvent>& out) {
    // Reset is a discrete action, not analog tracking: always emit both CCs so
    // the receiver resynchronizes even when already at 64.
    filter_[deck] = 64.0;
    low_eq_[deck] = 64.0;
    filter_sent_[deck] = 64;
    low_eq_sent_[deck] = 64;
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                            static_cast<std::uint8_t>(deck),
                            static_cast<std::uint8_t>(kCcFilter), 64});
    out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                            static_cast<std::uint8_t>(deck),
                            static_cast<std::uint8_t>(kCcLowEq), 64});
}

int Mapper::volume(int deck) const { return static_cast<int>(std::lround(volume_[deck])); }
int Mapper::filter(int deck) const { return static_cast<int>(std::lround(filter_[deck])); }
int Mapper::low_eq(int deck) const { return static_cast<int>(std::lround(low_eq_[deck])); }
int Mapper::pitch(int deck) const { return pitch_[deck]; }

std::vector<MidiEvent> Mapper::update(const GamepadInput& in) {
    std::vector<MidiEvent> out;

    // ---- Buttons: edge-triggered momentary NoteOn/NoteOff ----
    const std::array<bool, BtnCount> now = {
        in.a, in.b, in.x, in.y, in.rb, in.lb, in.start, in.back,
        in.l3, in.r3, in.dpad_up, in.dpad_down, in.dpad_left, in.dpad_right
    };
    auto note = [&](int n, int ch, std::uint8_t vel) {
        out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                                static_cast<std::uint8_t>(ch),
                                static_cast<std::uint8_t>(n), vel});
    };
    auto note_off = [&](int n, int ch) {
        out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                                static_cast<std::uint8_t>(ch),
                                static_cast<std::uint8_t>(n), 0});
    };

    // Face buttons A..BACK follow the LB shift layer (Deck 1 = ch 0, Deck 2 =
    // ch 1 while LB is held). NoteOff replays the channel of the matching
    // NoteOn so releasing LB mid-press cannot strand a note on the wrong deck.
    // L3/R3 and DPAD are fixed controls and keep their hard-wired channels.
    const int deck_ch = in.lb ? 1 : 0;
    for (int i = 0; i < BtnCount; ++i) {
        const bool pressed = now[i] && !prev_btn_[i];
        const bool released = !now[i] && prev_btn_[i];
        prev_btn_[i] = now[i];
        if (!pressed && !released) continue;
        switch (i) {
        case BtnA:
            if (pressed) { note(kNoteA, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteA, btn_ch_[i]);
            break;
        case BtnB:
            if (pressed) { note(kNoteB, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteB, btn_ch_[i]);
            break;
        case BtnX:
            if (pressed) { note(kNoteX, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteX, btn_ch_[i]);
            break;
        case BtnY:
            if (pressed) { note(kNoteY, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteY, btn_ch_[i]);
            break;
        case BtnRb:
            if (pressed) { note(kNoteRb, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteRb, btn_ch_[i]);
            break;
        case BtnStart:
            if (pressed) { note(kNoteStart, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteStart, btn_ch_[i]);
            break;
        case BtnBack:
            if (pressed) { note(kNoteBack, deck_ch, 127); btn_ch_[i] = deck_ch; }
            else note_off(kNoteBack, btn_ch_[i]);
            break;
        case BtnDUp:    pressed ? note(kNoteDpadUp, 0, 127) : note_off(kNoteDpadUp, 0); break;
        case BtnDDown:  pressed ? note(kNoteDpadDown, 0, 127) : note_off(kNoteDpadDown, 0); break;
        case BtnDLeft:  pressed ? note(kNoteDpadLeft, 0, 127) : note_off(kNoteDpadLeft, 0); break;
        case BtnDRight: pressed ? note(kNoteDpadRight, 0, 127) : note_off(kNoteDpadRight, 0); break;
        case BtnL3:
            if (pressed) { note(kNoteL3R3, 0, 127); reset_deck(0, out); }
            else note_off(kNoteL3R3, 0);
            break;
        case BtnR3:
            if (pressed) { note(kNoteL3R3, 1, 127); reset_deck(1, out); }
            else note_off(kNoteL3R3, 1);
            break;
        case BtnLb:
            // Shift layer is level-triggered; handled below.
            break;
        default:
            break;
        }
    }

    // ---- Shift layer: LB held switches Deck 1 (ch 0) -> Deck 2 (ch 1) ----
    shift_ = in.lb;

    // ---- Analog controls ----
    const double lt = shape_trigger(in.lt);
    const double rt = shape_trigger(in.rt);
    const double lx = shape_stick(in.leftx);
    const double ly = shape_stick(in.lefty);
    const double rx = shape_stick(in.rightx);
    const double ry = shape_stick(in.righty);
    const double step = cfg_.relative_step * 127.0;

    if (!shift_) {
        // Crossfader: latched relative, ch 0 CC 8, starts at 64, holds on release.
        crossfader_ = std::clamp(crossfader_ + (rt - lt) * step, 0.0, 127.0);
        emit_cc(out, 0, kCcCrossfader, static_cast<int>(std::lround(crossfader_)), crossfader_sent_);
    } else {
        // LB+LT -> Deck 1 volume (ch 0 CC 7), LB+RT -> Deck 2 volume (ch 1 CC 7).
        volume_[0] = std::clamp(volume_[0] - lt * step, 0.0, 127.0);
        volume_[1] = std::clamp(volume_[1] + rt * step, 0.0, 127.0);
        emit_cc(out, 0, kCcVolume, static_cast<int>(std::lround(volume_[0])), volume_sent_[0]);
        emit_cc(out, 1, kCcVolume, static_cast<int>(std::lround(volume_[1])), volume_sent_[1]);
    }

    // Pitch bend: spring-back centered at 64, positional (not latched).
    pitch_[0] = 64 + static_cast<int>(std::lround(lx * 63.0));
    pitch_[1] = 64 + static_cast<int>(std::lround(rx * 63.0));
    emit_cc(out, 0, kCcPitch, pitch_[0], pitch_sent_[0]);
    emit_cc(out, 1, kCcPitch, pitch_[1], pitch_sent_[1]);

    if (!shift_) {
        // Filter sweep: latched relative, stick up = open (increase).
        filter_[0] = std::clamp(filter_[0] + (-ly) * step, 0.0, 127.0);
        filter_[1] = std::clamp(filter_[1] + (-ry) * step, 0.0, 127.0);
        emit_cc(out, 0, kCcFilter, static_cast<int>(std::lround(filter_[0])), filter_sent_[0]);
        emit_cc(out, 1, kCcFilter, static_cast<int>(std::lround(filter_[1])), filter_sent_[1]);
    } else {
        // Low EQ: latched relative, stick up = increase.
        low_eq_[0] = std::clamp(low_eq_[0] + (-ly) * step, 0.0, 127.0);
        low_eq_[1] = std::clamp(low_eq_[1] + (-ry) * step, 0.0, 127.0);
        emit_cc(out, 0, kCcLowEq, static_cast<int>(std::lround(low_eq_[0])), low_eq_sent_[0]);
        emit_cc(out, 1, kCcLowEq, static_cast<int>(std::lround(low_eq_[1])), low_eq_sent_[1]);
    }

    return out;
}

// ---------------------------------------------------------------------------
// Lightweight JSON config loader (subset: deadzone, curve, relative_step).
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
    return cfg;
}

} // namespace xboxdj
