// Unit tests for the pure-C++ mapper (no SDL/ALSA). Run under CTest.
#include "../src/mapper.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace xboxdj;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

std::vector<MidiEvent> feed(Mapper& m, const GamepadInput& in, int frames) {
    std::vector<MidiEvent> out;
    for (int i = 0; i < frames; ++i) {
        const auto evs = m.update(in);
        out.insert(out.end(), evs.begin(), evs.end());
    }
    return out;
}

bool has_cc(const std::vector<MidiEvent>& evs, int ch, int cc, int val) {
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::ControlChange && e.channel == ch &&
            e.data1 == cc && e.data2 == val)
            return true;
    return false;
}

bool has_note(const std::vector<MidiEvent>& evs, MidiEvent::Type t, int ch, int note, int vel) {
    for (const auto& e : evs)
        if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel)
            return true;
    return false;
}

std::vector<int> cc_values(const std::vector<MidiEvent>& evs, int ch, int cc) {
    std::vector<int> vals;
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::ControlChange && e.channel == ch && e.data1 == cc)
            vals.push_back(e.data2);
    return vals;
}

// ---------------------------------------------------------------------------

void test_defaults() {
    Mapper m;
    check(m.config().deadzone == 0.12, "default deadzone 0.12");
    check(m.config().curve == 1.6, "default curve 1.6");
    check(m.config().relative_step == 0.025, "default relative_step 0.025");
    check(m.crossfader() == 64, "crossfader starts at 64");
    check(m.volume(0) == 100 && m.volume(1) == 100, "volumes start at 100");
    check(m.filter(0) == 64 && m.filter(1) == 64, "filters start at 64");
    check(m.low_eq(0) == 64 && m.low_eq(1) == 64, "low EQs start at 64");
    check(m.pitch(0) == 64 && m.pitch(1) == 64, "pitch centered at 64");
    check(!m.shift_active(), "no shift at rest");
}

void test_deadzone() {
    Mapper m;
    GamepadInput g;
    g.lefty = -0.10f; // inside 0.12 deadzone
    check(feed(m, g, 5).empty(), "deadzone: no events inside gate");
    g.lefty = -0.5f; // outside gate -> visible integer change
    const auto evs = feed(m, g, 1);
    check(!evs.empty(), "deadzone: events outside gate");
    // boundary: exactly at deadzone is still gated (a <= dz)
    Mapper m2;
    GamepadInput g2;
    g2.lefty = -0.12f;
    check(feed(m2, g2, 3).empty(), "deadzone: value exactly at gate is gated");
}

void test_curve() {
    // Full deflection: shaped = 1 -> delta = 0.025*127 = 3.175 -> 64+3 = 67.
    Mapper m;
    GamepadInput g;
    g.lefty = -1.0f;
    auto v = cc_values(feed(m, g, 1), 0, 11);
    check(v.size() == 1 && v[0] == 67, "curve: full deflection -> CC11 67 (got " +
          (v.empty() ? "none" : std::to_string(v[0])) + ")");

    // Half deflection through the 1.6 curve: n=(0.5-0.12)/0.88=0.43182,
    // 0.43182^1.6=0.26088, delta=0.828 -> 64+1 = 65 (compressed, not 66).
    Mapper m2;
    GamepadInput g2;
    g2.lefty = -0.5f;
    auto v2 = cc_values(feed(m2, g2, 1), 0, 11);
    check(v2.size() == 1 && v2[0] == 65, "curve: half deflection compressed to 65 (got " +
          (v2.empty() ? "none" : std::to_string(v2[0])) + ")");
}

void test_latched_crossfader() {
    Mapper m;
    GamepadInput g;
    g.rt = 1.0f;
    auto v = cc_values(feed(m, g, 2), 0, 8);
    // 64 + 3.175 = 67.175 -> 67 ; 67.175 + 3.175 = 70.35 -> 70
    check(v.size() == 2 && v[0] == 67 && v[1] == 70, "crossfader RT latches 67 then 70");
    check(m.crossfader() == 70, "crossfader state 70 after release-pending");
    // Release: latched, no snap-back, no new events.
    const auto after = feed(m, GamepadInput{}, 5);
    check(cc_values(after, 0, 8).empty(), "crossfader holds position after release");
    check(m.crossfader() == 70, "crossfader stays 70");
    // LT pulls it back down.
    GamepadInput d;
    d.lt = 1.0f;
    auto v2 = cc_values(feed(m, d, 1), 0, 8);
    check(v2.size() == 1 && v2[0] == 67, "crossfader LT moves back down (70-3=67)");
}

void test_latched_volumes_shift() {
    Mapper m;
    GamepadInput g;
    g.lb = true;
    g.rt = 1.0f;
    auto v1 = cc_values(feed(m, g, 1), 1, 7);
    check(v1.size() == 1 && v1[0] == 103, "shift RT -> Deck2 volume ch1 CC7 103");
    check(m.shift_active(), "LB held -> shift active");
    GamepadInput g2;
    g2.lb = true;
    g2.lt = 1.0f;
    auto v0 = cc_values(feed(m, g2, 1), 0, 7);
    check(v0.size() == 1 && v0[0] == 97, "shift LT -> Deck1 volume ch0 CC7 97");
    // Latch on LB release: no snap, no further events.
    const auto after = feed(m, GamepadInput{}, 4);
    check(cc_values(after, 0, 7).empty() && cc_values(after, 1, 7).empty(),
          "volumes latch on release without snapping");
    check(m.volume(0) == 97 && m.volume(1) == 103, "volume state preserved");
    // Unshifted trigger must NOT move volumes.
    GamepadInput g3;
    g3.rt = 1.0f;
    const auto unshifted = feed(m, g3, 3);
    check(cc_values(unshifted, 1, 7).empty(), "unshifted RT does not touch Deck2 volume");
    check(!cc_values(unshifted, 0, 8).empty(), "unshifted RT moves crossfader instead");
}

void test_filter_low_eq_shift() {
    Mapper m;
    GamepadInput f;
    f.lefty = -1.0f;
    check(has_cc(feed(m, f, 1), 0, 11, 67), "normal LEFTY -> Deck1 filter ch0 CC11 67");
    GamepadInput f2;
    f2.righty = -1.0f;
    check(has_cc(feed(m, f2, 1), 1, 11, 67), "normal RIGHTY -> Deck2 filter ch1 CC11 67");

    Mapper m2;
    GamepadInput e;
    e.lb = true;
    e.lefty = -1.0f;
    check(has_cc(feed(m2, e, 1), 0, 12, 67), "LB+LEFTY -> Deck1 low EQ ch0 CC12 67");
    check(cc_values(feed(m2, e, 1), 0, 11).empty(), "shifted LEFTY does not touch filter");
    GamepadInput e2;
    e2.lb = true;
    e2.righty = -1.0f;
    check(has_cc(feed(m2, e2, 1), 1, 12, 67), "LB+RIGHTY -> Deck2 low EQ ch1 CC12 67");
}

void test_pitch_springback() {
    Mapper m;
    GamepadInput g;
    g.leftx = 1.0f;
    auto v0 = cc_values(feed(m, g, 1), 0, 10);
    check(v0.size() == 1 && v0[0] == 127, "pitch LEFTX full right -> ch0 CC10 127");
    // Releasing LEFTX while pushing RIGHTX: Deck1 springs back in that same frame.
    GamepadInput g2;
    g2.rightx = -1.0f;
    const auto evs2 = feed(m, g2, 1);
    auto back = cc_values(evs2, 0, 10);
    check(back.size() == 1 && back[0] == 64, "pitch springs back to 64 once");
    auto v1 = cc_values(evs2, 1, 10);
    check(v1.size() == 1 && v1[0] == 1, "pitch RIGHTX full left -> ch1 CC10 1");
    // Release RIGHTX: Deck2 springs back to 64 once, then silence.
    const auto rel = feed(m, GamepadInput{}, 2);
    auto back1 = cc_values(rel, 1, 10);
    check(back1.size() == 1 && back1[0] == 64, "pitch Deck2 springs back to 64 once");
    check(feed(m, GamepadInput{}, 2).empty(), "no pitch events once centered");
    // Deadzone keeps it centered.
    Mapper m2;
    GamepadInput g3;
    g3.leftx = 0.05f;
    check(feed(m2, g3, 3).empty(), "pitch deadcentered inside deadzone");
}

void test_button_edges() {
    Mapper m;
    GamepadInput g;
    g.a = true;
    auto evs = feed(m, g, 3);
    int ons = 0;
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::NoteOn && e.channel == 0 && e.data1 == 36) ++ons;
    check(ons == 1, "A press emits exactly one NoteOn 36");
    check(has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "NoteOn vel 127");
    g.a = false;
    auto rel = feed(m, g, 2);
    check(has_note(rel, MidiEvent::Type::NoteOff, 0, 36, 0), "release emits NoteOff 36");
    check(!has_note(rel, MidiEvent::Type::NoteOn, 0, 36, 127), "no repeat NoteOn while held/released");

    // All momentary notes.
    Mapper m2;
    const int notes[7] = {36, 37, 38, 39, 40, 42, 43};
    for (int i = 0; i < 7; ++i) {
        GamepadInput b;
        switch (i) {
        case 0: b.a = true; break;
        case 1: b.b = true; break;
        case 2: b.x = true; break;
        case 3: b.y = true; break;
        case 4: b.rb = true; break;
        case 5: b.start = true; break;
        case 6: b.back = true; break;
        default: break;
        }
        auto evs2 = feed(m2, b, 1);
        check(has_note(evs2, MidiEvent::Type::NoteOn, 0, notes[i], 127),
              "button note " + std::to_string(notes[i]) + " on ch0");
    }
    // DPAD notes.
    const int dpad[4] = {44, 45, 46, 47};
    for (int i = 0; i < 4; ++i) {
        GamepadInput d;
        switch (i) {
        case 0: d.dpad_up = true; break;
        case 1: d.dpad_down = true; break;
        case 2: d.dpad_left = true; break;
        case 3: d.dpad_right = true; break;
        default: break;
        }
        auto evs3 = feed(m2, d, 1);
        check(has_note(evs3, MidiEvent::Type::NoteOn, 0, dpad[i], 127),
              "dpad note " + std::to_string(dpad[i]) + " on ch0");
    }
}

void test_l3_r3_reset() {
    Mapper m;
    // Move Deck 1 filter + low EQ away from 64.
    GamepadInput f;
    f.lefty = -1.0f;
    feed(m, f, 6); // filter -> ~83
    GamepadInput e;
    e.lb = true;
    e.lefty = -1.0f;
    feed(m, e, 6); // low EQ -> ~83
    check(m.filter(0) > 64 && m.low_eq(0) > 64, "precondition: D1 filter/EQ moved off 64");

    GamepadInput l3;
    l3.l3 = true;
    auto evs = feed(m, l3, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 0, 41, 127), "L3 -> NoteOn 41 ch0");
    check(has_cc(evs, 0, 11, 64), "L3 resets Deck1 filter to 64");
    check(has_cc(evs, 0, 12, 64), "L3 resets Deck1 low EQ to 64");
    check(m.filter(0) == 64 && m.low_eq(0) == 64, "L3 state reset");
    l3.l3 = false;
    auto rel = feed(m, l3, 1);
    check(has_note(rel, MidiEvent::Type::NoteOff, 0, 41, 0), "L3 release -> NoteOff 41 ch0");

    // R3 on Deck 2.
    GamepadInput f2;
    f2.righty = -1.0f;
    feed(m, f2, 6);
    GamepadInput r3;
    r3.r3 = true;
    auto evs2 = feed(m, r3, 1);
    check(has_note(evs2, MidiEvent::Type::NoteOn, 1, 41, 127), "R3 -> NoteOn 41 ch1");
    check(has_cc(evs2, 1, 11, 64) && has_cc(evs2, 1, 12, 64), "R3 resets Deck2 filter+low EQ to 64");
    r3.r3 = false;
    auto rel2 = feed(m, r3, 1);
    check(has_note(rel2, MidiEvent::Type::NoteOff, 1, 41, 0), "R3 release -> NoteOff 41 ch1");
    // L3 must not touch Deck 2.
    check(m.filter(1) == 64 && m.low_eq(1) == 64, "Deck2 untouched by D1 reset (already 64 via R3)");
}

void test_no_spurious_cc() {
    Mapper m;
    // Rest: no events at all.
    check(feed(m, GamepadInput{}, 10).empty(), "rest emits nothing");
    // Positional control (pitch): fixed deflection emits once, then stays silent.
    GamepadInput g;
    g.leftx = 0.5f;
    check(!cc_values(feed(m, g, 1), 0, 10).empty(), "positional pitch emits on deflection");
    check(cc_values(feed(m, g, 3), 0, 10).empty(), "no repeat CC while held steady");

    // Latched relative: sub-integer movement emits nothing until the integer changes.
    Mapper m2;
    GamepadInput g2;
    g2.lt = 0.2f; // shaped delta ~0.07/frame -> integer holds for several frames
    check(feed(m2, g2, 5).empty(), "sub-integer latch movement emits no CC");
}

void test_json_config() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "xboxdj-cfg-test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "config.json";

    // Defaults when file missing.
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
        auto cfg = load_config(path.string());
        check(cfg.deadzone == 0.12 && cfg.curve == 1.6 && cfg.relative_step == 0.025,
              "missing file -> defaults");
    }
    // Valid overrides.
    {
        std::ofstream f(path);
        f << R"({ "deadzone": 0.2, "curve": 2.0, "relative_step": 0.05 })";
        f.close();
        auto cfg = load_config(path.string());
        check(cfg.deadzone == 0.2, "json deadzone override");
        check(cfg.curve == 2.0, "json curve override");
        check(cfg.relative_step == 0.05, "json relative_step override");
    }
    // Malformed -> defaults.
    {
        std::ofstream f(path);
        f << "{ this is not json ";
        f.close();
        auto cfg = load_config(path.string());
        check(cfg.deadzone == 0.12 && cfg.curve == 1.6 && cfg.relative_step == 0.025,
              "malformed json -> defaults");
    }
    // Out-of-range -> that key falls back, others kept.
    {
        std::ofstream f(path);
        f << R"({"deadzone": 5.0, "curve": 1.6})";
        f.close();
        auto cfg = load_config(path.string());
        check(cfg.deadzone == 0.12, "out-of-range deadzone -> default");
        check(cfg.curve == 1.6, "valid curve kept");
    }
    // Partial keys.
    {
        std::ofstream f(path);
        f << R"({"relative_step": 0.1})";
        f.close();
        auto cfg = load_config(path.string());
        check(cfg.relative_step == 0.1 && cfg.deadzone == 0.12, "partial json merge");
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void test_shift_buttons() {
    // LB held reroutes face buttons to Deck 2 (ch 1).
    Mapper m;
    GamepadInput g;
    g.lb = true;
    g.a = true;
    auto evs = feed(m, g, 2);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 36, 127), "LB+A -> NoteOn 36 ch1");
    check(!has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "LB+A does not hit ch0");
    // Release the button while LB stays held -> NoteOff on ch1.
    g.a = false;
    auto rel = feed(m, g, 1);
    check(has_note(rel, MidiEvent::Type::NoteOff, 1, 36, 0), "release under LB -> NoteOff 36 ch1");
    // Press under LB, release LB first, then the button: the NoteOff must
    // still follow the NoteOn's channel (no stranded note on ch1).
    GamepadInput p;
    p.lb = true;
    p.b = true;
    feed(m, p, 1);
    GamepadInput n; // LB released, B still held
    n.b = true;
    feed(m, n, 1);
    n = GamepadInput{}; // both released
    auto rel2 = feed(m, n, 1);
    check(has_note(rel2, MidiEvent::Type::NoteOff, 1, 37, 0),
          "LB released mid-press -> NoteOff still ch1");
    check(!has_note(rel2, MidiEvent::Type::NoteOff, 0, 37, 0), "no stray ch0 NoteOff");
    // Unshifted press still goes to Deck 1; DPAD stays ch0 even under LB.
    GamepadInput u;
    u.x = true;
    auto evs2 = feed(m, u, 1);
    check(has_note(evs2, MidiEvent::Type::NoteOn, 0, 38, 127), "unshifted X -> ch0");
    GamepadInput d;
    d.lb = true;
    d.dpad_left = true;
    auto evs3 = feed(m, d, 1);
    check(has_note(evs3, MidiEvent::Type::NoteOn, 0, 46, 127), "LB+DPAD_LEFT still ch0");
}

} // namespace

int main() {
    test_defaults();
    test_deadzone();
    test_curve();
    test_latched_crossfader();
    test_latched_volumes_shift();
    test_filter_low_eq_shift();
    test_pitch_springback();
    test_button_edges();
    test_shift_buttons();
    test_l3_r3_reset();
    test_no_spurious_cc();
    test_json_config();

    std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
