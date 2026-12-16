// Spatial Console v2 self-test: every rule and all 45 grid controls, driven by
// deterministic synthetic input onto the real ALSA port "Xbox DJ MIDI".
#include "mapper.hpp"
#include "midi_out.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

struct CheckResult {
    std::string name;
    std::string expected;
    std::string observed;
    bool pass = false;
};

void send_event(xboxdj::MidiOut& midi, const xboxdj::MidiEvent& ev, int delay_ms) {
    switch (ev.type) {
    case xboxdj::MidiEvent::Type::NoteOn:
        midi.send_note_on(ev.channel, ev.data1, ev.data2);
        break;
    case xboxdj::MidiEvent::Type::NoteOff:
        midi.send_note_off(ev.channel, ev.data1, ev.data2);
        break;
    case xboxdj::MidiEvent::Type::ControlChange:
        midi.send_cc(ev.channel, ev.data1, ev.data2);
        break;
    }
    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
}

} // namespace

int run_self_test(int delay_ms, int wait_subscriber_ms) {
    std::printf("=== xbox-dj-midi self-test (Spatial Console v2) ===\n");

    xboxdj::MidiOut midi;
    std::string err;
    if (!midi.open(err)) {
        std::printf("FAIL: cannot open ALSA port: %s\n", err.c_str());
        return 1;
    }
    std::printf("ALSA port: Xbox DJ MIDI (client %d, port %d)\n", midi.client_id(), midi.port_id());

    if (wait_subscriber_ms > 0) {
        std::printf("Waiting up to %d ms for a subscriber...\n", wait_subscriber_ms);
        const auto t0 = std::chrono::steady_clock::now();
        while (midi.subscriber_count() == 0) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0).count();
            if (elapsed >= wait_subscriber_ms) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        std::printf("Subscribers: %d\n", midi.subscriber_count());
    }

    xboxdj::Mapper mapper; // default config
    std::vector<xboxdj::MidiEvent> all;
    auto run = [&](const xboxdj::GamepadInput& in, int frames) {
        for (int i = 0; i < frames; ++i) {
            for (const auto& ev : mapper.update(in)) {
                all.push_back(ev);
                send_event(midi, ev, delay_ms);
            }
        }
    };
    auto idle = [&](int frames) { run(xboxdj::GamepadInput{}, frames); };
    // One navigation step: B + deflection for a single frame, then release.
    auto nav_step = [&](float lx, float ly) {
        xboxdj::GamepadInput g;
        g.b = true;
        g.leftx = lx;
        g.lefty = ly;
        run(g, 1);
        idle(1);
    };
    auto nav_to = [&](int tc, int tr) {
        while (mapper.cursor_col() != tc) nav_step(tc > mapper.cursor_col() ? 1.0f : -1.0f, 0.0f);
        while (mapper.cursor_row() != tr) nav_step(0.0f, tr > mapper.cursor_row() ? 1.0f : -1.0f);
    };

    std::vector<CheckResult> checks;
    auto add = [&](const char* name, const char* expected, bool pass, const std::string& observed) {
        checks.push_back({name, expected, observed, pass});
    };
    auto has_note = [&](xboxdj::MidiEvent::Type t, int ch, int note, int vel) {
        for (const auto& e : all)
            if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel) return true;
        return false;
    };
    auto cc_stream = [&](int ch, int cc) {
        std::vector<int> vals;
        for (const auto& e : all)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == ch && e.data1 == cc)
                vals.push_back(e.data2);
        return vals;
    };

    // --- Phase 0: initial cursor sits on the Crossfader ---
    add("Initial cursor (2,8) Crossfader", "focused = knob ch2 CC8 @64",
        mapper.cursor_col() == 2 && mapper.cursor_row() == 8 &&
            mapper.focused().knob && mapper.focused().channel == 2 &&
            mapper.focused().cc == 8 && mapper.knob_value(2, 8) == 64,
        "col=2 row=8, latched=" + std::to_string(mapper.knob_value(2, 8)));

    // --- Phase 1: B gate — left stick does nothing without B ---
    {
        const std::size_t before = all.size();
        xboxdj::GamepadInput g;
        g.leftx = 1.0f;
        run(g, 30);
        g = xboxdj::GamepadInput{};
        g.lefty = -1.0f;
        run(g, 15);
        idle(3);
        add("B gate: left stick ignored", "cursor (2,8), 0 events",
            mapper.cursor_col() == 2 && mapper.cursor_row() == 8 && all.size() == before,
            "col=2 row=8, events+" + std::to_string(all.size() - before));
        // B held but deflection below nav_threshold: still ignored.
        xboxdj::GamepadInput g2;
        g2.b = true;
        g2.leftx = 0.3f;
        run(g2, 10);
        idle(2);
        add("B gate: sub-threshold deflection ignored", "cursor (2,8)",
            mapper.cursor_col() == 2 && mapper.cursor_row() == 8,
            "col=" + std::to_string(mapper.cursor_col()) + " row=" + std::to_string(mapper.cursor_row()));
    }

    // --- Phase 2: navigation timing + edge clamps ---
    {
        xboxdj::GamepadInput g;
        g.b = true;
        g.leftx = 1.0f;
        run(g, 1); // fresh press: immediate move (2,8) -> (3,8)
        const bool imm = mapper.cursor_col() == 3;
        run(g, 12); // 260 ms initial delay elapses exactly on the next frame
        const int after_delay = mapper.cursor_col();
        run(g, 1); // first repeat step
        const int after_repeat = mapper.cursor_col();
        run(g, 10); // push into the edge
        idle(1);
        add("Nav: fresh press + initial delay + repeat", "3 -> 3 (260ms) -> 4",
            imm && after_delay == 3 && after_repeat == 4,
            "imm=" + std::to_string(imm) + " after_delay=" + std::to_string(after_delay) +
                " after_repeat=" + std::to_string(after_repeat));
        add("Nav: right edge clamps at col 4", "col 4", mapper.cursor_col() == 4,
            "col=" + std::to_string(mapper.cursor_col()));
        // Vertical: hold B + up to the top edge (clamped at row 0), B kept held.
        g.leftx = 0.0f;
        g.lefty = -1.0f;
        run(g, 1);
        run(g, 60);
        const bool top_clamp = mapper.cursor_row() == 0;
        // Direction change mid-hold: fresh immediate step.
        g.lefty = 1.0f;
        run(g, 1);
        const bool dir_change = mapper.cursor_row() == 1;
        idle(1);
        add("Nav: up edge clamps at row 0", "row 0", top_clamp,
            "row=" + std::to_string(mapper.cursor_row()));
        add("Nav: direction change mid-hold", "immediate row 0 -> 1", dir_change,
            "row=" + std::to_string(mapper.cursor_row()));
    }

    // --- Phase 3: LB / RB polar-opposite mirror jumps ---
    {
        struct Jump { int from, lb_to, rb_to; };
        const Jump jumps[] = {{4, 0, 4}, {3, 1, 3}, {2, 1, 3}, {0, 0, 4}, {1, 1, 3}};
        bool lb_ok = true, rb_ok = true;
        for (const auto& j : jumps) {
            nav_to(j.from, 4);
            xboxdj::GamepadInput g;
            g.lb = true;
            run(g, 1);
            idle(1);
            if (mapper.cursor_col() != j.lb_to) lb_ok = false;
            nav_to(j.from, 4);
            g = xboxdj::GamepadInput{};
            g.rb = true;
            run(g, 1);
            idle(1);
            if (mapper.cursor_col() != j.rb_to) rb_ok = false;
        }
        add("LB mirror map 4->0 3->1 2->1", "col jumps, row kept", lb_ok, lb_ok ? "all 5 ok" : "mismatch");
        add("RB mirror map 0->4 1->3 2->3", "col jumps, row kept", rb_ok, rb_ok ? "all 5 ok" : "mismatch");
    }
    {
        // Spec example: Play D2 (4,8) + LB -> Play D1 (0,8), then A triggers Play D1.
        nav_to(4, 8);
        xboxdj::GamepadInput g;
        g.lb = true;
        run(g, 1);
        idle(1);
        const bool lb_jump = mapper.cursor_col() == 0 && mapper.cursor_row() == 8;
        g = xboxdj::GamepadInput{};
        g.a = true;
        run(g, 2);
        g.a = false;
        run(g, 2);
        idle(1);
        const bool play = has_note(xboxdj::MidiEvent::Type::NoteOn, 0, 36, 127) &&
                          has_note(xboxdj::MidiEvent::Type::NoteOff, 0, 36, 0);
        add("LB: Play D2 (4,8) -> Play D1 (0,8)", "col 4 -> 0, same row", lb_jump,
            "col=" + std::to_string(mapper.cursor_col()));
        add("A on Play D1", "NoteOn+NoteOff 36 ch0", play, play ? "seen" : "missing");
    }
    {
        // RB: Filter D1 (1,4) -> Filter D2 (3,4), then turn its knob.
        nav_to(1, 4);
        xboxdj::GamepadInput g;
        g.rb = true;
        run(g, 1);
        idle(1);
        const bool jump = mapper.cursor_col() == 3 && mapper.cursor_row() == 4;
        const std::size_t before = all.size();
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        run(g, 10);
        idle(1);
        bool emitted = false;
        for (std::size_t k = before; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[k].channel == 1 && all[k].data1 == 5)
                emitted = true;
        const auto f2 = cc_stream(1, 5);
        add("RB: Filter D1 -> Filter D2 + knob turn", "(1,4)->(3,4), CC5 ch1 emits",
            jump && emitted && !f2.empty() && f2.back() != 64,
            "jump=" + std::to_string(jump) + " CC5 ch1 events=" + std::to_string(f2.size()));
    }

    // --- Phase 4: visit every one of the 45 cells (snake sweep) ---
    {
        nav_to(0, 0);
        int knob_cells = 0, btn_cells = 0;
        std::vector<std::pair<int, int>> turned; // (ch*16+cc, latched value)
        bool sweep_ok = true;
        std::string first_fail;
        for (int r = 0; r < xboxdj::kGridRows; ++r) {
            const bool ltr = (r % 2 == 0);
            for (int i = 0; i < xboxdj::kGridCols; ++i) {
                const int c = ltr ? i : xboxdj::kGridCols - 1 - i;
                nav_to(c, r);
                const xboxdj::GridCell& cell = mapper.focused();
                char nm[64];
                std::snprintf(nm, sizeof(nm), "(%d,%d) %s", c, r, cell.label);
                if (mapper.cursor_col() != c || mapper.cursor_row() != r) {
                    sweep_ok = false;
                    if (first_fail.empty()) first_fail = std::string(nm) + " nav";
                    continue;
                }
                if (cell.knob) {
                    ++knob_cells;
                    const std::size_t before = all.size();
                    xboxdj::GamepadInput g;
                    if (cell.horizontal) g.rightx = 1.0f;
                    else g.righty = -1.0f;
                    run(g, 10);
                    idle(1);
                    bool emitted = false;
                    for (std::size_t k = before; k < all.size(); ++k)
                        if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                            all[k].channel == cell.channel && all[k].data1 == cell.cc)
                            emitted = true;
                    const int v = mapper.knob_value(cell.channel, cell.cc);
                    if (!emitted || v == cell.def) {
                        sweep_ok = false;
                        if (first_fail.empty()) first_fail = nm;
                    }
                    turned.push_back({cell.channel * 16 + cell.cc, v});
                } else {
                    ++btn_cells;
                    xboxdj::GamepadInput g;
                    g.a = true;
                    run(g, 2);
                    g.a = false;
                    run(g, 2);
                    idle(1);
                    const bool on = has_note(xboxdj::MidiEvent::Type::NoteOn, cell.channel, cell.note, 127);
                    const bool off = has_note(xboxdj::MidiEvent::Type::NoteOff, cell.channel, cell.note, 0);
                    if (!on || !off) {
                        sweep_ok = false;
                        if (first_fail.empty()) first_fail = nm;
                    }
                }
            }
        }
        add("Sweep: all 45 cells visited", "19 knobs turned + 26 buttons fired",
            sweep_ok && knob_cells == 19 && btn_cells == 26,
            std::to_string(knob_cells) + " knobs, " + std::to_string(btn_cells) + " buttons" +
                (first_fail.empty() ? "" : ", first fail: " + first_fail));
        // Every unique knob (ch, cc) emitted at least one CC.
        const int pairs[][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 7}, {0, 10},
                                {1, 1}, {1, 2}, {1, 3}, {1, 4}, {1, 5}, {1, 7}, {1, 10},
                                {2, 1}, {2, 2}, {2, 3}, {2, 4}, {2, 8}};
        int cc_pairs = 0;
        for (const auto& p : pairs)
            if (!cc_stream(p[0], p[1]).empty()) ++cc_pairs;
        add("All 19 knob CCs emitted", "19/19 (ch,cc) pairs", cc_pairs == 19,
            std::to_string(cc_pairs) + "/19");
        // Latched values survive leaving the cell.
        bool persist = true;
        for (const auto& t : turned) {
            const int ch = t.first / 16, cc = t.first % 16;
            if (mapper.knob_value(ch, cc) != t.second) persist = false;
        }
        add("Latched persistence after leaving cell", "knob values unchanged", persist,
            persist ? "all held" : "value drifted");
    }

    // --- Phase 5: R3 resets the focused [KNOB] to its per-control default ---
    {
        // Volume D1 (1,5): turn up, R3 -> 100, then force-emit at default.
        nav_to(1, 5);
        xboxdj::GamepadInput g;
        g.righty = -1.0f;
        run(g, 10);
        idle(1);
        const int turned_v = mapper.knob_value(0, 7);
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 1);
        idle(1);
        const int after_r3 = mapper.knob_value(0, 7);
        const auto v7 = cc_stream(0, 7);
        const std::size_t before_force = all.size();
        g = xboxdj::GamepadInput{}; // release
        run(g, 1);
        g.r3 = true;
        run(g, 1);
        idle(1);
        int force_events = 0;
        for (std::size_t k = before_force; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[k].channel == 0 && all[k].data1 == 7)
                ++force_events;
        add("R3 resets Volume D1 -> 100", "latched 100, CC7 ch0 last 100",
            turned_v != 100 && after_r3 == 100 && !v7.empty() && v7.back() == 100,
            "turned=" + std::to_string(turned_v) + " after=" + std::to_string(after_r3));
        add("R3 force-emits at default", "CC7 ch0 emitted again", force_events == 1,
            std::to_string(force_events) + " events");
        // FX1 Mix (2,2): default 0.
        nav_to(2, 2);
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        run(g, 10);
        idle(1);
        const int turned_fx = mapper.knob_value(2, 3);
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 1);
        idle(1);
        const auto v3 = cc_stream(2, 3);
        add("R3 resets FX1 Mix -> 0", "latched 0, CC3 ch2 last 0",
            turned_fx != 0 && mapper.knob_value(2, 3) == 0 && !v3.empty() && v3.back() == 0,
            "turned=" + std::to_string(turned_fx) + " after=" + std::to_string(mapper.knob_value(2, 3)));
        // Filter D1 (1,4): R3 edge fires once during a 5-frame hold.
        nav_to(1, 4);
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        run(g, 8);
        idle(1);
        const std::size_t hold_before = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 5);
        idle(1);
        int hold_emits = 0;
        for (std::size_t k = hold_before; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[k].channel == 0 && all[k].data1 == 5)
                ++hold_emits;
        const auto v5 = cc_stream(0, 5);
        add("R3 resets Filter D1 -> 64, edge only", "CC5 last 64, 1 emit in 5-frame hold",
            mapper.knob_value(0, 5) == 64 && !v5.empty() && v5.back() == 64 && hold_emits == 1,
            "hold_emits=" + std::to_string(hold_emits));
        // R3 on a [BTN] cell does nothing.
        nav_to(0, 8);
        const std::size_t btn_before = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 2);
        idle(1);
        add("R3 on [BTN] cell does nothing", "0 events", all.size() == btn_before,
            "events+" + std::to_string(all.size() - btn_before));
    }

    // --- Phase 6: LT / RT always-on crossfader (ch2 CC8) from elsewhere ---
    {
        nav_to(2, 8);
        xboxdj::GamepadInput g;
        g.r3 = true; // reset crossfader to 64
        run(g, 1);
        idle(1);
        nav_to(0, 0); // cursor far away
        const std::size_t lt_before = all.size();
        g = xboxdj::GamepadInput{};
        g.lt = 1.0f;
        run(g, 10);
        idle(2); // release -> latched
        int lt_first = -1;
        for (std::size_t k = lt_before; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[k].channel == 2 && all[k].data1 == 8 && lt_first < 0)
                lt_first = all[k].data2;
        g = xboxdj::GamepadInput{};
        g.rt = 1.0f;
        run(g, 20);
        idle(2);
        const int latched = mapper.knob_value(2, 8);
        const auto cf = cc_stream(2, 8);
        add("LT/RT crossfader from elsewhere", "CC8 ch2 <64 then rises, latches",
            lt_first > 0 && lt_first < 64 && !cf.empty() && cf.back() > lt_first &&
                latched == cf.back(),
            "LT first=" + std::to_string(lt_first) + " last=" +
                std::to_string(cf.empty() ? -1 : cf.back()));
        // Shared state: cursor back on (2,8) sees the same latch; R-stick continues.
        nav_to(2, 8);
        const int seen = mapper.knob_value(2, 8);
        g = xboxdj::GamepadInput{};
        g.rightx = 1.0f;
        run(g, 5);
        idle(1);
        const int after = mapper.knob_value(2, 8);
        add("Crossfader state shared with cell (2,8)", "same latch, R-stick continues",
            seen == latched && after > seen,
            "seen=" + std::to_string(seen) + " after=" + std::to_string(after));
    }

    // --- Phase 7: right stick never moves the cursor; [BTN] cells stay silent ---
    {
        const int c0 = mapper.cursor_col(), r0 = mapper.cursor_row();
        xboxdj::GamepadInput g;
        g.rightx = 1.0f;
        g.righty = -1.0f;
        run(g, 20);
        idle(1);
        add("Right stick never moves cursor", "cursor unchanged",
            mapper.cursor_col() == c0 && mapper.cursor_row() == r0,
            "cursor (" + std::to_string(mapper.cursor_col()) + "," +
                std::to_string(mapper.cursor_row()) + ")");
        nav_to(0, 8); // Play D1 [BTN]
        const std::size_t before = all.size();
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        g.rightx = -1.0f;
        run(g, 10);
        idle(1);
        add("Right stick on [BTN] emits nothing", "0 events", all.size() == before,
            "events+" + std::to_string(all.size() - before));
    }

    // --- Phase 8: A NoteOff safety — cursor moves mid-press ---
    {
        nav_to(0, 8); // Play D1
        const std::size_t a_start = all.size();
        xboxdj::GamepadInput g;
        g.a = true;
        run(g, 2); // NoteOn 36 ch0
        g.rb = true; // rising edge while A held: col 0 -> 4 (Play D2)
        run(g, 1);
        g.a = false; // release A at (4,8): must replay NoteOff 36 ch0
        g.rb = false;
        run(g, 2);
        idle(1);
        int off_count = 0;
        bool ok_ch0 = false, bad_ch1 = false;
        for (std::size_t k = a_start; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::NoteOff && all[k].data1 == 36) {
                ++off_count;
                if (all[k].channel == 0) ok_ch0 = true;
                else bad_ch1 = true;
            }
        add("A NoteOff safety: cursor moved mid-press", "NoteOff 36 ch0 once, not ch1",
            off_count == 1 && ok_ch0 && !bad_ch1,
            "offs=" + std::to_string(off_count) + " ch0=" + std::to_string(ok_ch0) +
                " ch1=" + std::to_string(bad_ch1));
    }

    // --- Phase 9: rest quiescence + ALSA delivery ---
    {
        const std::size_t before_rest = all.size();
        idle(5);
        add("Rest quiescence", "0 events while idle", all.size() == before_rest,
            std::to_string(all.size() - before_rest) + " extra events");
        add("ALSA delivery", "events_sent == generated, 0 errors",
            midi.events_sent() == all.size() && midi.send_errors() == 0,
            std::to_string(midi.events_sent()) + " sent, " +
                std::to_string(midi.send_errors()) + " errors");
    }

    // ---- Report ----
    std::printf("\n%-44s %-44s %-44s %s\n", "CHECK", "EXPECTED", "OBSERVED", "RESULT");
    std::printf("%-44s %-44s %-44s %s\n", std::string(44, '-').c_str(), std::string(44, '-').c_str(),
                std::string(44, '-').c_str(), std::string(6, '-').c_str());
    int passed = 0;
    for (const auto& c : checks) {
        std::printf("%-44s %-44s %-44s %s\n", c.name.c_str(), c.expected.c_str(), c.observed.c_str(),
                    c.pass ? "\033[32mPASS\033[0m" : "\033[31mFAIL\033[0m");
        if (c.pass) ++passed;
    }
    std::printf("\n%d/%d checks passed\n", passed, static_cast<int>(checks.size()));
    midi.close();
    return passed == static_cast<int>(checks.size()) ? 0 : 1;
}