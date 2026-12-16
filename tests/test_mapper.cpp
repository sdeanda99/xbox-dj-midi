// Unit tests for the Spatial Console v2 mapper (pure C++, no SDL/ALSA).
#include "../src/mapper.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using xboxdj::GamepadInput;
using xboxdj::Mapper;
using xboxdj::MidiEvent;
using xboxdj::GridCell;
using xboxdj::kGrid;

static int g_failures = 0;

static void check(bool cond, const std::string& what) {
    if (!cond) {
        std::printf("  FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

static void feed(Mapper& m, const GamepadInput& in, int frames) {
    for (int i = 0; i < frames; ++i) m.update(in);
}

static bool has_cc(const std::vector<MidiEvent>& evs, int ch, int cc, int val) {
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::ControlChange && e.channel == ch &&
            e.data1 == cc && e.data2 == val)
            return true;
    return false;
}

static bool has_note(const std::vector<MidiEvent>& evs, MidiEvent::Type t, int ch, int note, int vel) {
    for (const auto& e : evs)
        if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel)
            return true;
    return false;
}

static std::vector<MidiEvent> run_col(Mapper& m, const GamepadInput& g, int frames) {
    std::vector<MidiEvent> evs;
    for (int i = 0; i < frames; ++i) {
        auto r = m.update(g);
        evs.insert(evs.end(), r.begin(), r.end());
    }
    return evs;
}

static std::vector<int> cc_values(const std::vector<MidiEvent>& evs, int ch, int cc) {
    std::vector<int> out;
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::ControlChange && e.channel == ch && e.data1 == cc)
            out.push_back(e.data2);
    return out;
}

// Single-step navigation (fresh press each hop: B released between frames).
static void nav_to(Mapper& m, int tc, int tr) {
    while (m.cursor_col() != tc) {
        GamepadInput g;
        g.b = true;
        g.leftx = tc > m.cursor_col() ? 1.0f : -1.0f;
        feed(m, g, 1);
        feed(m, GamepadInput{}, 1);
    }
    while (m.cursor_row() != tr) {
        GamepadInput g;
        g.b = true;
        g.lefty = tr > m.cursor_row() ? 1.0f : -1.0f;
        feed(m, g, 1);
        feed(m, GamepadInput{}, 1);
    }
}

static void test_initial_state() {
    Mapper m;
    check(m.cursor_col() == 2 && m.cursor_row() == 8, "initial cursor is (2,8) Crossfader");
    const GridCell& f = m.focused();
    check(std::string(f.label) == "Crossfader", "focused cell is Crossfader");
    check(f.knob && f.channel == 2 && f.cc == 8 && f.def == 64, "Crossfader is ch2 CC8 def 64");
    check(m.knob_value(2, 8) == 64, "Crossfader latched at 64");
    check(m.knob_value(0, 7) == 100, "Volume D1 defaults to 100");
    check(m.knob_value(2, 3) == 0, "FX1 Mix defaults to 0");
}

static void test_b_gate() {
    Mapper m;
    std::vector<MidiEvent> evs;
    {
        GamepadInput g;
        g.leftx = 1.0f;
        evs = m.update(g);
        feed(m, g, 29);
    }
    check(m.cursor_col() == 2 && m.cursor_row() == 8, "Left stick alone never moves cursor");
    check(evs.empty(), "Left stick alone emits nothing");
    {
        GamepadInput g;
        g.lefty = -1.0f;
        evs = m.update(g);
        feed(m, g, 14);
    }
    check(m.cursor_col() == 2 && m.cursor_row() == 8, "Left stick Y alone never moves cursor");
    check(evs.empty(), "Left stick Y alone emits nothing");
    {
        GamepadInput g;
        g.b = true;
        g.leftx = 0.3f; // below nav_threshold 0.50
        evs = m.update(g);
        feed(m, g, 9);
    }
    check(m.cursor_col() == 2, "B held but sub-threshold deflection does not move");
    check(evs.empty(), "Sub-threshold nav emits nothing");
}

static void test_nav_timing() {
    Mapper m;
    GamepadInput g;
    g.b = true;
    g.leftx = 1.0f;
    feed(m, g, 1); // fresh press -> immediate move
    check(m.cursor_col() == 3, "Fresh B+press moves 1 cell immediately");
    feed(m, g, 12); // 260ms initial delay: 13 frames x 20ms = 260ms, no repeat yet
    check(m.cursor_col() == 3, "No repeat during initial delay");
    feed(m, g, 1); // frame 14: timer hits 0 -> repeat
    check(m.cursor_col() == 4, "Continuous repeat after initial delay");
    feed(m, g, 10);
    check(m.cursor_col() == 4, "Column clamps at right edge");
    // Release B, then stick alone must do nothing.
    feed(m, GamepadInput{}, 1);
    g.b = false;
    feed(m, g, 20);
    check(m.cursor_col() == 4 && m.cursor_row() == 8, "Releasing B stops nav");
    // Direction change mid-hold moves immediately.
    g.b = true;
    g.leftx = 0.0f;
    g.lefty = -1.0f;
    feed(m, g, 1);
    check(m.cursor_row() == 7, "Fresh press moves up 1 row");
    g.lefty = 1.0f;
    feed(m, g, 1);
    check(m.cursor_row() == 8, "Direction change mid-hold moves immediately");
    // Dominant axis: tie (|x| >= |y|) picks horizontal. At col 4 a vertical
    // tie would clamp the row; horizontal -x must move col 4 -> 3.
    g.leftx = -0.6f;
    g.lefty = 0.6f;
    feed(m, g, 1);
    check(m.cursor_col() == 3 && m.cursor_row() == 8, "Tie deflection resolves to horizontal axis");
    // Vertical edge clamp.
    nav_to(m, 4, 8);
    g = GamepadInput{};
    g.b = true;
    g.lefty = -1.0f;
    feed(m, g, 60);
    check(m.cursor_row() == 0, "Row clamps at top edge");
    g.lefty = 1.0f;
    feed(m, g, 60);
    check(m.cursor_row() == 8, "Row clamps at bottom edge");
}

static void test_lb_rb_mirror() {
    // LB: 4->0, 3->1, 2->1, 0->0, 1->1.  RB: 0->4, 1->3, 2->3, 3->3, 4->4.
    struct Jump { int from, to; };
    const Jump lb[] = {{4, 0}, {3, 1}, {2, 1}, {0, 0}, {1, 1}};
    const Jump rb[] = {{0, 4}, {1, 3}, {2, 3}, {3, 3}, {4, 4}};
    for (const Jump& j : lb) {
        Mapper m;
        nav_to(m, j.from, 5);
        GamepadInput g;
        g.lb = true;
        const std::vector<MidiEvent> evs = m.update(g);
        check(m.cursor_col() == j.to && m.cursor_row() == 5,
              "LB mirror " + std::to_string(j.from) + "->" + std::to_string(j.to));
        check(evs.empty(), "LB jump emits no MIDI");
    }
    for (const Jump& j : rb) {
        Mapper m;
        nav_to(m, j.from, 5);
        GamepadInput g;
        g.rb = true;
        const std::vector<MidiEvent> evs = m.update(g);
        check(m.cursor_col() == j.to && m.cursor_row() == 5,
              "RB mirror " + std::to_string(j.from) + "->" + std::to_string(j.to));
        check(evs.empty(), "RB jump emits no MIDI");
    }
    // Spec example: Play D2 (4,8) + LB -> Play D1 (0,8); Filter D1 (1,4) + RB -> Filter D2 (3,4).
    {
        Mapper m;
        nav_to(m, 4, 8);
        GamepadInput g;
        g.lb = true;
        m.update(g);
        check(m.cursor_col() == 0 && m.cursor_row() == 8, "Play D2 + LB -> Play D1");
    }
    {
        Mapper m;
        nav_to(m, 1, 4);
        GamepadInput g;
        g.rb = true;
        m.update(g);
        check(m.cursor_col() == 3 && m.cursor_row() == 4, "Filter D1 + RB -> Filter D2");
    }
}
static void test_right_stick_knobs() {
    // Vertical knob: Gain D1 (1,0), ch0 CC1, def 64. Stick up (-righty) increases.
    // Full deflection: shaped 1.0, step 0.025*127 = 3.175/frame -> first CC 67.
    {
        Mapper m;
        nav_to(m, 1, 0);
        GamepadInput g;
        g.righty = -1.0f;
        std::vector<MidiEvent> evs = run_col(m, g, 10);
        check(has_cc(evs, 0, 1, 67), "Gain D1 up emits ch0 CC1 67");
        check(m.knob_value(0, 1) > 64, "Gain D1 rises above default");
        g.righty = 1.0f;
        run_col(m, g, 19);
        check(m.knob_value(0, 1) < 96, "Gain D1 comes back down");
    }
    // Horizontal knob: Master Bal (2,7), ch2 CC4, +rightx increases.
    {
        Mapper m;
        nav_to(m, 2, 7);
        GamepadInput g;
        g.rightx = 1.0f;
        std::vector<MidiEvent> evs = run_col(m, g, 10);
        check(has_cc(evs, 2, 4, 67), "Master Bal right emits ch2 CC4 67");
        check(m.knob_value(2, 4) > 64, "Master Bal rises");
    }
    // Horizontal fallback: |rightx| < deadzone -> use -righty.
    {
        Mapper m;
        nav_to(m, 2, 8); // Crossfader
        GamepadInput g;
        g.rightx = 0.1f;  // deadzone 0.12
        g.righty = -1.0f;
        std::vector<MidiEvent> evs = run_col(m, g, 1);
        check(has_cc(evs, 2, 8, 67), "Crossfader falls back to -righty");
    }
    // Both sticks in deadzone -> nothing.
    {
        Mapper m;
        nav_to(m, 1, 0);
        GamepadInput g;
        g.rightx = 0.05f;
        g.righty = 0.05f;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 9);
        check(evs.empty(), "Deadzoned right stick emits nothing");
    }
    // Right stick never moves the cursor; silent on [BTN] cells.
    {
        Mapper m;
        nav_to(m, 0, 8); // Play D1 [BTN]
        const int c0 = m.cursor_col(), r0 = m.cursor_row();
        GamepadInput g;
        g.righty = -1.0f;
        g.rightx = 1.0f;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 9);
        check(m.cursor_col() == c0 && m.cursor_row() == r0, "Right stick never moves cursor");
        check(evs.empty(), "Right stick on [BTN] emits nothing");
    }
    // Latched persistence: leaving a cell preserves its value.
    {
        Mapper m;
        nav_to(m, 1, 0);
        GamepadInput g;
        g.righty = -1.0f;
        run_col(m, g, 10);
        const int v = m.knob_value(0, 1);
        check(v > 64, "Gain D1 turned up past default");
        nav_to(m, 3, 0); // leave the cell
        check(m.knob_value(0, 1) == v, "Value persists after leaving cell");
        nav_to(m, 1, 0); // return
        g = GamepadInput{};
        g.righty = -1.0f;
        std::vector<MidiEvent> evs = run_col(m, g, 10);
        check(!evs.empty() && m.knob_value(0, 1) > v, "Turning continues from latched value");
    }
}

static void test_a_activate() {
    // A on Play D1 (0,8): rising edge NoteOn, release NoteOff.
    {
        Mapper m;
        nav_to(m, 0, 8);
        GamepadInput g;
        g.a = true;
        std::vector<MidiEvent> evs = m.update(g);
        check(has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "A on Play D1 -> NoteOn 36 ch0");
        check(!has_note(evs, MidiEvent::Type::NoteOff, 0, 36, 0), "No NoteOff while held");
        g.a = false;
        evs = m.update(g);
        check(has_note(evs, MidiEvent::Type::NoteOff, 0, 36, 0), "Release A -> NoteOff 36 ch0");
    }
    // A on a [KNOB] cell does nothing.
    {
        Mapper m;
        nav_to(m, 1, 0); // Gain D1
        GamepadInput g;
        g.a = true;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 5);
        check(evs.empty(), "A on [KNOB] emits nothing");
    }
    // NoteOff safety: cursor moves mid-press -> NoteOff still targets original cell.
    {
        Mapper m;
        nav_to(m, 0, 8);
        GamepadInput g;
        g.a = true;
        std::vector<MidiEvent> evs = m.update(g);
        check(has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "NoteOn before jump");
        g.rb = true; // rising edge while A held: col 0 -> 4 (Play D2)
        evs = m.update(g);
        g.a = false;
        g.rb = false;
        std::vector<MidiEvent> rel = m.update(g);
        int off_ch0 = 0, off_ch1 = 0;
        for (const auto& e : rel)
            if (e.type == MidiEvent::Type::NoteOff && e.data1 == 36) {
                if (e.channel == 0) ++off_ch0;
                if (e.channel == 1) ++off_ch1;
            }
        check(off_ch0 == 1 && off_ch1 == 0, "NoteOff safety: ch0 once, ch1 never");
    }
    // Re-press after release works.
    {
        Mapper m;
        nav_to(m, 0, 8);
        GamepadInput on;
        on.a = true;
        m.update(on);
        GamepadInput off;
        m.update(off);
        std::vector<MidiEvent> evs = m.update(on);
        check(has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "Second A press re-triggers");
    }
}

static void test_r3_reset() {
    // Volume D1 (1,5): turn up, R3 -> 100.
    {
        Mapper m;
        nav_to(m, 1, 5);
        GamepadInput g;
        g.righty = -1.0f;
        feed(m, g, 10);
        const int turned = m.knob_value(0, 7);
        g = GamepadInput{};
        g.r3 = true;
        std::vector<MidiEvent> evs = m.update(g);
        check(turned != 100, "Volume turned off default first");
        check(m.knob_value(0, 7) == 100, "R3 resets Volume D1 to 100");
        check(has_cc(evs, 0, 7, 100), "R3 force-emits CC7 100");
        // Second R3 while already at default: still force-emits.
        g = GamepadInput{};
        m.update(g); // release
        g.r3 = true;
        evs = m.update(g);
        check(has_cc(evs, 0, 7, 100), "R3 at default force-emits again");
    }
    // FX1 Mix (2,2): default 0.
    {
        Mapper m;
        nav_to(m, 2, 2);
        GamepadInput g;
        g.righty = -1.0f;
        feed(m, g, 10);
        check(m.knob_value(2, 3) != 0, "FX1 Mix turned off default");
        g = GamepadInput{};
        g.r3 = true;
        std::vector<MidiEvent> evs = m.update(g);
        check(m.knob_value(2, 3) == 0 && has_cc(evs, 2, 3, 0), "R3 resets FX1 Mix to 0");
    }
    // R3 edge fires once during a hold.
    {
        Mapper m;
        nav_to(m, 1, 4); // Filter D1
        GamepadInput g;
        g.righty = -1.0f;
        feed(m, g, 8);
        g = GamepadInput{};
        g.r3 = true;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 4);
        int emits = 0;
        for (const auto& e : evs)
            if (e.type == MidiEvent::Type::ControlChange && e.channel == 0 && e.data1 == 5)
                ++emits;
        check(emits == 1, "R3 edge fires exactly once in a 5-frame hold");
        check(m.knob_value(0, 5) == 64, "R3 resets Filter D1 to 64");
    }
    // R3 on [BTN] does nothing.
    {
        Mapper m;
        nav_to(m, 0, 8);
        GamepadInput g;
        g.r3 = true;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 3);
        check(evs.empty(), "R3 on [BTN] emits nothing");
    }
}

static void test_lt_rt_crossfader() {
    Mapper m; // cursor starts (2,8) Crossfader
    // R3 resets to 64 and force-emits.
    {
        GamepadInput g;
        g.r3 = true;
        std::vector<MidiEvent> evs = m.update(g);
        check(has_cc(evs, 2, 8, 64), "R3 on Crossfader emits CC8 64");
    }
    // LT pulls below 64, latches on release.
    int lt_first = -1;
    {
        GamepadInput g;
        g.lt = 1.0f;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 9);
        for (const auto& e : evs)
            if (e.type == MidiEvent::Type::ControlChange && e.channel == 2 && e.data1 == 8 && lt_first < 0)
                lt_first = e.data2;
        g = GamepadInput{};
        m.update(g); // release
        const int latched = m.knob_value(2, 8);
        check(lt_first > 0 && lt_first < 64, "LT first emitted value below 64");
        check(latched == lt_first || latched < 64, "Crossfader latches below 64 after release");
    }
    // RT pulls back up past the latched value.
    {
        const int latched = m.knob_value(2, 8);
        GamepadInput g;
        g.rt = 1.0f;
        std::vector<MidiEvent> evs = run_col(m, g, 20);
        const auto vals = cc_values(evs, 2, 8);
        check(!vals.empty() && vals.back() > latched, "RT rises past latched value");
    }
    // Always-on from elsewhere; state shared with cell (2,8).
    {
        nav_to(m, 0, 0);
        const int latched = m.knob_value(2, 8);
        GamepadInput g;
        g.lt = 1.0f;
        std::vector<MidiEvent> evs = m.update(g);
        feed(m, g, 9);
        check(!evs.empty(), "LT emits while cursor is elsewhere");
        check(m.knob_value(2, 8) < latched, "Crossfader state shared with cell (2,8)");
    }
}

static void test_json_config() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "xbox-dj-midi-test-cfg";
    std::filesystem::create_directories(dir);
    const std::filesystem::path p = dir / "config.json";
    {
        std::FILE* f = std::fopen(p.c_str(), "wb");
        std::fputs("{\"deadzone\": 0.2, \"curve\": 2.0, \"relative_step\": 0.05, "
                   "\"nav_threshold\": 0.6, \"nav_initial_delay_ms\": 300, \"nav_repeat_ms\": 100}", f);
        std::fclose(f);
        xboxdj::MapperConfig c = xboxdj::load_config(p.string());
        check(std::fabs(c.deadzone - 0.2) < 1e-9, "JSON deadzone");
        check(std::fabs(c.curve - 2.0) < 1e-9, "JSON curve");
        check(std::fabs(c.relative_step - 0.05) < 1e-9, "JSON relative_step");
        check(std::fabs(c.nav_threshold - 0.6) < 1e-9, "JSON nav_threshold");
        check(c.nav_initial_delay_ms == 300, "JSON nav_initial_delay_ms");
        check(c.nav_repeat_ms == 100, "JSON nav_repeat_ms");
    }
    { // Missing file -> defaults.
        xboxdj::MapperConfig c = xboxdj::load_config((dir / "nope.json").string());
        check(std::fabs(c.deadzone - 0.12) < 1e-9 && std::fabs(c.curve - 1.6) < 1e-9 &&
                  std::fabs(c.relative_step - 0.025) < 1e-9, "Missing file falls back to defaults");
        check(std::fabs(c.nav_threshold - 0.50) < 1e-9 && c.nav_initial_delay_ms == 260 &&
                  c.nav_repeat_ms == 130, "Nav defaults");
    }
    { // Out-of-range values -> defaults.
        std::FILE* f = std::fopen(p.c_str(), "wb");
        std::fputs("{\"deadzone\": 5.0, \"nav_threshold\": -1}", f);
        std::fclose(f);
        xboxdj::MapperConfig c = xboxdj::load_config(p.string());
        check(std::fabs(c.deadzone - 0.12) < 1e-9, "Out-of-range deadzone rejected");
        check(std::fabs(c.nav_threshold - 0.50) < 1e-9, "Out-of-range nav_threshold rejected");
    }
    std::filesystem::remove_all(dir);
}

int main() {
    std::printf("Spatial Console v2 mapper tests\n");
    test_initial_state();
    test_b_gate();
    test_nav_timing();
    test_lb_rb_mirror();
    test_right_stick_knobs();
    test_a_activate();
    test_r3_reset();
    test_lt_rt_crossfader();
    test_json_config();
    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("%d FAILURES\n", g_failures);
    return 1;
}
