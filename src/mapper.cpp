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
// Spatial DJ Console Grid: 5 columns x 9 rows, exact Left <-> Right symmetry.
// {knob, channel, cc, note, def, horizontal, label}
// ---------------------------------------------------------------------------
const GridCell kGrid[kGridRows][kGridCols] = {
    // row 0
    {{false, 0,  0, 44,  0, false, "Load D1"},
     {true,  0,  1,  0, 64, false, "Gain D1"},
     {true,  2,  1,  0, 64, false, "Main Gain"},
     {true,  1,  1,  0, 64, false, "Gain D2"},
     {false, 1,  0, 44,  0, false, "Load D2"}},
    // row 1
    {{true,  0, 10,  0, 64, false, "Speed D1"},
     {true,  0,  2,  0, 64, false, "High EQ D1"},
     {true,  2,  2,  0, 64, false, "Head Gain"},
     {true,  1,  2,  0, 64, false, "High EQ D2"},
     {true,  1, 10,  0, 64, false, "Speed D2"}},
    // row 2
    {{false, 0,  0, 38,  0, false, "Sync D1"},
     {true,  0,  3,  0, 64, false, "Mid EQ D1"},
     {true,  2,  3,  0,  0, false, "FX1 Mix"},
     {true,  1,  3,  0, 64, false, "Mid EQ D2"},
     {false, 1,  0, 38,  0, false, "Sync D2"}},
    // row 3
    {{false, 0,  0, 39,  0, false, "Hotcue 1 D1"},
     {true,  0,  4,  0, 64, false, "Low EQ D1"},
     {false, 0,  0, 45,  0, false, "FX1 D1"},
     {true,  1,  4,  0, 64, false, "Low EQ D2"},
     {false, 1,  0, 39,  0, false, "Hotcue 1 D2"}},
    // row 4
    {{false, 0,  0, 40,  0, false, "Hotcue 2 D1"},
     {true,  0,  5,  0, 64, false, "Filter D1"},
     {false, 1,  0, 45,  0, false, "FX1 D2"},
     {true,  1,  5,  0, 64, false, "Filter D2"},
     {false, 1,  0, 40,  0, false, "Hotcue 2 D2"}},
    // row 5
    {{false, 0,  0, 41,  0, false, "Hotcue 3 D1"},
     {true,  0,  7,  0, 100, false, "Volume D1"},
     {false, 2,  0, 44,  0, false, "Lib Up"},
     {true,  1,  7,  0, 100, false, "Volume D2"},
     {false, 1,  0, 41,  0, false, "Hotcue 3 D2"}},
    // row 6
    {{false, 0,  0, 42,  0, false, "Hotcue 4 D1"},
     {false, 0,  0, 43,  0, false, "PFL D1"},
     {false, 2,  0, 45,  0, false, "Lib Down"},
     {false, 1,  0, 43,  0, false, "PFL D2"},
     {false, 1,  0, 42,  0, false, "Hotcue 4 D2"}},
    // row 7
    {{false, 0,  0, 37,  0, false, "Cue D1"},
     {false, 0,  0, 46,  0, false, "Loop4 D1"},
     {true,  2,  4,  0, 64, true,  "Master Bal"},
     {false, 1,  0, 46,  0, false, "Loop4 D2"},
     {false, 1,  0, 37,  0, false, "Cue D2"}},
    // row 8
    {{false, 0,  0, 36,  0, false, "Play D1"},
     {false, 0,  0, 47,  0, false, "Rate0 D1"},
     {true,  2,  8,  0, 64, true,  "Crossfader"},
     {false, 1,  0, 47,  0, false, "Rate0 D2"},
     {false, 1,  0, 36,  0, false, "Play D2"}},
};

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
    col_ = 2;
    row_ = 8; // start on the Crossfader
    nav_active_ = false;
    nav_axis_ = 0;
    nav_sign_ = 0;
    nav_timer_ms_ = 0;
    prev_a_ = false;
    active_ch_ = -1;
    active_note_ = 0;
    prev_lb_ = false;
    prev_rb_ = false;
    prev_r3_ = false;
    knobs_.fill(KnobState{});
    // Every KNOB cell starts latched at its per-control default (no emission).
    for (int r = 0; r < kGridRows; ++r)
        for (int c = 0; c < kGridCols; ++c) {
            const GridCell& cell = kGrid[r][c];
            if (cell.knob) {
                KnobState& k = knobs_[knob_idx(cell.channel, cell.cc)];
                k.value = cell.def;
                k.sent = cell.def;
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

void Mapper::move_nav(int axis, int sign) {
    if (axis == 1) col_ = std::clamp(col_ + sign, 0, kGridCols - 1);
    else row_ = std::clamp(row_ + sign, 0, kGridRows - 1);
}

int Mapper::knob_value(int ch, int cc) const {
    return knobs_[knob_idx(ch, cc)].sent;
}

std::vector<MidiEvent> Mapper::update(const GamepadInput& in, int dt_ms) {
    std::vector<MidiEvent> out;
    if (dt_ms < 1) dt_ms = 1;
    const double rate = static_cast<double>(dt_ms) / 20.0; // normalize to 20 ms frames
    const double step = cfg_.relative_step * 127.0 * rate;

    // ---- LB / RB: polar-opposite mirror jump on rising edge, same row ----
    if (in.lb && !prev_lb_) col_ = (col_ == 4) ? 0 : (col_ >= 2 ? 1 : col_);
    if (in.rb && !prev_rb_) col_ = (col_ == 0) ? 4 : (col_ <= 2 ? 3 : col_);
    prev_lb_ = in.lb;
    prev_rb_ = in.rb;

    // ---- Left stick: master spatial picker, gated by holding B ----
    if (!in.b) {
        // B not held: left stick does nothing, repeat state resets.
        nav_active_ = false;
        nav_axis_ = 0;
        nav_sign_ = 0;
        nav_timer_ms_ = 0;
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
            // Fresh press or direction change: move one cell immediately.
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

    // ---- Right stick: master knob turner (focused [KNOB] cell only) ----
    {
        const GridCell& cell = focused();
        if (cell.knob) {
            double d;
            if (cell.horizontal) {
                // +rightx drives horizontal knobs; fall back to -righty when
                // |rightx| is inside the deadzone.
                d = std::fabs(in.rightx) >= cfg_.deadzone ? static_cast<double>(in.rightx)
                                                          : -static_cast<double>(in.righty);
            } else {
                d = -static_cast<double>(in.righty); // stick up = increase
            }
            const double shaped = shape_stick(d);
            if (shaped != 0.0) {
                KnobState& k = knobs_[knob_idx(cell.channel, cell.cc)];
                k.value = std::clamp(k.value + shaped * step, 0.0, 127.0);
                emit_cc(out, cell.channel, cell.cc,
                        static_cast<int>(std::lround(k.value)), k.sent);
            }
        }
        // Right stick NEVER moves the cursor.
    }

    // ---- A: activate focused [BTN] ----
    if (in.a && !prev_a_) {
        const GridCell& cell = focused();
        if (cell.knob) {
            active_ch_ = -1; // A on a knob does nothing
        } else {
            active_ch_ = cell.channel;
            active_note_ = cell.note;
            out.push_back(MidiEvent{MidiEvent::Type::NoteOn,
                                    static_cast<std::uint8_t>(cell.channel),
                                    static_cast<std::uint8_t>(cell.note), 127});
        }
    } else if (!in.a && prev_a_) {
        // Falling edge ALWAYS replays NoteOff for the remembered (ch, note),
        // even if the cursor moved before A was released.
        if (active_ch_ >= 0) {
            out.push_back(MidiEvent{MidiEvent::Type::NoteOff,
                                    static_cast<std::uint8_t>(active_ch_),
                                    static_cast<std::uint8_t>(active_note_), 0});
            active_ch_ = -1;
        }
    }
    prev_a_ = in.a;

    // ---- R3: reset focused [KNOB] to its per-control default (force emit) ----
    if (in.r3 && !prev_r3_) {
        const GridCell& cell = focused();
        if (cell.knob) {
            KnobState& k = knobs_[knob_idx(cell.channel, cell.cc)];
            k.value = cell.def;
            k.sent = cell.def;
            out.push_back(MidiEvent{MidiEvent::Type::ControlChange,
                                    static_cast<std::uint8_t>(cell.channel),
                                    static_cast<std::uint8_t>(cell.cc),
                                    static_cast<std::uint8_t>(cell.def)});
        }
    }
    prev_r3_ = in.r3;

    // ---- LT / RT: always-on dedicated crossfader (ch 2 CC 8), shares the
    // exact same latched state as grid cell (2, 8). ----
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