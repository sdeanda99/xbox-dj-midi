// Spatial Console v3.7 self-test: every rule and all 45 graph nodes, driven by
// deterministic synthetic input onto the real ALSA port "Xbox DJ MIDI".
#include "mapper.hpp"
#include "midi_out.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>
#include <queue>
#include <string>
#include <thread>
#include <unordered_set>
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

struct StaticEdge {
    xboxdj::NodeId to;
    float lx, ly;
};
// Static edges of a node (CROSSFADER.up excluded: it is deck-dependent).
std::vector<StaticEdge> static_edges(xboxdj::NodeId n) {
    const xboxdj::Node& nd = xboxdj::kNodes[n];
    std::vector<StaticEdge> e;
    if (nd.right != xboxdj::kNodeNone) e.push_back({nd.right, 1.0f, 0.0f});
    if (nd.left != xboxdj::kNodeNone) e.push_back({nd.left, -1.0f, 0.0f});
    if (nd.down != xboxdj::kNodeNone) e.push_back({nd.down, 0.0f, 1.0f});
    if (nd.up != xboxdj::kNodeNone) e.push_back({nd.up, 0.0f, -1.0f});
    return e;
}
struct PathStep {
    xboxdj::NodeId target; // BFS-discovered destination
    xboxdj::NodeId next;   // first hop from `from`
    float lx, ly;          // stick deflection for that hop
};
// Breadth-first search from `from`; returns the first hop toward the first
// node satisfying pred (or equal to target when pred is null).
std::optional<PathStep> bfs_path(xboxdj::NodeId from,
                                 std::function<bool(xboxdj::NodeId)> pred) {
    std::unordered_set<xboxdj::NodeId> seen{from};
    std::queue<std::pair<xboxdj::NodeId, xboxdj::NodeId>> q; // (node, first-hop)
    for (const auto& e : static_edges(from)) q.push({e.to, e.to});
    while (!q.empty()) {
        auto [node, first] = q.front();
        q.pop();
        if (seen.count(node)) continue;
        seen.insert(node);
        const bool hit = pred ? pred(node) : false;
        if (hit) {
            float lx = 0.0f, ly = 0.0f;
            const xboxdj::Node& c = xboxdj::kNodes[from];
            if (first == c.right) lx = 1.0f;
            else if (first == c.left) lx = -1.0f;
            else if (first == c.down) ly = 1.0f;
            else if (first == c.up) ly = -1.0f;
            return PathStep{node, first, lx, ly};
        }
        for (const auto& e : static_edges(node))
            if (!seen.count(e.to)) q.push({e.to, first});
        // Preserve BFS order: requeue keeps FIFO; `first` carries the hop.
    }
    return std::nullopt;
}

} // namespace

int run_self_test(int delay_ms, int wait_subscriber_ms) {
    std::printf("=== xbox-dj-midi self-test (Spatial Console v3.7) ===\n");

    xboxdj::MidiOut midi;
    std::string err;
    if (!midi.open(err)) {
        std::printf("FAIL: cannot open ALSA port: %s\n", err.c_str());
        return 1;
    }
    std::printf("ALSA port: Xbox DJ MIDI (client %d, port %d)\n",
                midi.client_id(), midi.port_id());

    if (wait_subscriber_ms > 0) {
        std::printf("Waiting up to %d ms for a subscriber...\n", wait_subscriber_ms);
        const auto t0 = std::chrono::steady_clock::now();
        while (midi.subscriber_count() == 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - t0).count();
            if (elapsed >= wait_subscriber_ms) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        std::printf("Subscribers: %d\n", midi.subscriber_count());
    }

    xboxdj::Mapper mapper; // default config: nav_threshold 0.60, 380 ms, 160 ms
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
    // One deflected frame (immediate nav step), then release so repeat resets.
    auto nav = [&](float lx, float ly, int frames = 1) {
        xboxdj::GamepadInput g;
        g.leftx = lx;
        g.lefty = ly;
        run(g, frames);
        idle(1);
    };
    auto window = [&](std::size_t mark) {
        return std::vector<xboxdj::MidiEvent>(all.begin() + static_cast<long>(mark), all.end());
    };
    auto has_note = [&](const std::vector<xboxdj::MidiEvent>& w,
                        xboxdj::MidiEvent::Type t, int ch, int note, int vel) {
        for (const auto& e : w)
            if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel)
                return true;
        return false;
    };
    auto count_note = [&](const std::vector<xboxdj::MidiEvent>& w,
                          xboxdj::MidiEvent::Type t, int ch, int note) {
        int n = 0;
        for (const auto& e : w)
            if (e.type == t && e.channel == ch && e.data1 == note) ++n;
        return n;
    };

    // BFS walk to a target node over static edges (verified step by step).
    bool walk_ok = true;
    std::string walk_note;
    auto walk_to = [&](xboxdj::NodeId target) {
        int guard = 0;
        while (mapper.focused() != target && guard++ < 200) {
            auto step = bfs_path(mapper.focused(),
                                 [target](xboxdj::NodeId n) { return n == target; });
            if (!step) {
                walk_ok = false;
                walk_note = "no static path";
                return;
            }
            nav(step->lx, step->ly);
            if (mapper.focused() != step->next) {
                walk_ok = false;
                walk_note = std::string("step landed on ") +
                            xboxdj::kNodes[mapper.focused()].label + ", expected " +
                            xboxdj::kNodes[step->next].label;
                return;
            }
        }
    };
    auto ensure_deck = [&](int d) {
        if (mapper.active_deck() != d) walk_to(d == 1 ? xboxdj::D1_CUE : xboxdj::D2_CUE);
    };

    std::vector<CheckResult> checks;
    auto add = [&](const char* name, const char* expected, bool pass,
                   const std::string& observed) {
        checks.push_back({name, expected, observed, pass});
    };
    auto label_of = [](xboxdj::NodeId n) { return std::string(xboxdj::kNodes[n].label); };

    // --- P0: initial state — cursor on CROSSFADER, deck 1 active ---
    add("P0 initial state", "focused=Crossfader, deck 1, xfade latched 64",
        mapper.focused() == xboxdj::CROSSFADER && mapper.active_deck() == 1 &&
            mapper.knob_value(2, 8) == 64 && mapper.knob_value(0, 7) == 100,
        "focused=" + label_of(mapper.focused()) + " deck=" +
            std::to_string(mapper.active_deck()) + " xfade=" +
            std::to_string(mapper.knob_value(2, 8)));

    // --- P1: left stick is ALWAYS-ON; threshold + dominant axis + reset ---
    {
        nav(1.0f, 0.0f, 3); // no B held: frame 1 moves CROSSFADER -> D2_FILTER
        add("P1 always-on nav (no B)", "Crossfader -> Filter D2",
            mapper.focused() == xboxdj::D2_FILTER, "focused=" + label_of(mapper.focused()));
        nav(0.3f, 0.0f, 10); // 0.3 < nav_threshold 0.60: ignored
        add("P1 sub-threshold ignored", "still Filter D2",
            mapper.focused() == xboxdj::D2_FILTER, "focused=" + label_of(mapper.focused()));
        nav(-0.8f, -0.75f); // |x| >= |y| -> horizontal: Filter D2 -> Crossfader (left)
        add("P1 dominant axis = x", "Filter D2 -> Crossfader",
            mapper.focused() == xboxdj::CROSSFADER, "focused=" + label_of(mapper.focused()));
        nav(-1.0f, 0.0f); // Crossfader -> Filter D1
        nav(-1.0f, 0.0f); // release reset: fresh immediate move -> Rate D1
        add("P1 release resets repeat", "immediate re-move Filter D1 -> Rate D1",
            mapper.focused() == xboxdj::D1_RATE, "focused=" + label_of(mapper.focused()));
        nav(0.0f, -1.0f); // SDL y negative = up: Rate D1 -> Sync D1
        add("P1 y-negative = up", "Rate D1 -> Sync D1",
            mapper.focused() == xboxdj::D1_SYNC, "focused=" + label_of(mapper.focused()));
    }

    // --- P2: exact screenshot neighbor chain + dynamic CROSSFADER up ---
    {
        walk_to(xboxdj::D1_EQ_HIGH);
        struct Step { xboxdj::NodeId expect; };
        const xboxdj::NodeId chain[] = {xboxdj::D1_GAIN, xboxdj::D1_PFL, xboxdj::D2_PFL,
                                        xboxdj::D2_GAIN, xboxdj::D2_EQ_HIGH,
                                        xboxdj::MASTER_MAIN, xboxdj::MASTER_BAL, xboxdj::D2_CUE};
        int ok_steps = 0;
        std::string first_fail;
        for (xboxdj::NodeId expect : chain) {
            nav(1.0f, 0.0f); // right
            if (mapper.focused() == expect) {
                ++ok_steps;
            } else if (first_fail.empty()) {
                first_fail = std::string("after right: ") + label_of(mapper.focused()) +
                             ", expected " + label_of(expect);
            }
        }
        add("P2 screenshot chain walk", "8/8 right-edge steps exact",
            ok_steps == 8 && walk_ok,
            ok_steps == 8 ? "8/8 steps" : (first_fail.empty() ? "walk broke" : first_fail));
        // CROSSFADER up follows the active deck.
        ensure_deck(1);
        walk_to(xboxdj::CROSSFADER);
        nav(0.0f, -1.0f); // up, deck 1 -> Vol D1
        add("P2 xfade up -> Vol D1 (deck 1)", "Crossfader -> Vol D1",
            mapper.focused() == xboxdj::D1_VOL, "focused=" + label_of(mapper.focused()));
        ensure_deck(2);
        walk_to(xboxdj::CROSSFADER);
        nav(0.0f, -1.0f); // up, deck 2 -> Vol D2
        add("P2 xfade up -> Vol D2 (deck 2)", "Crossfader -> Vol D2",
            mapper.focused() == xboxdj::D2_VOL, "focused=" + label_of(mapper.focused()));
    }

    // --- P2b: v3.2 Start/Rew transport node wiring (both decks) ---
    {
        // Deck 1: CUE right -> START; START up -> CUE, right -> HC1, left -> START.
        walk_to(xboxdj::D1_CUE);
        nav(1.0f, 0.0f); // -> D1_START
        const bool s1 = mapper.focused() == xboxdj::D1_START;
        nav(0.0f, -1.0f); // up -> D1_CUE
        const bool u1 = mapper.focused() == xboxdj::D1_CUE;
        nav(1.0f, 0.0f); // right -> D1_START
        nav(1.0f, 0.0f); // right -> D1_HC1
        const bool r1 = mapper.focused() == xboxdj::D1_HC1;
        nav(-1.0f, 0.0f); // left -> D1_START
        const bool l1 = mapper.focused() == xboxdj::D1_START;
        // Deck 2: same wiring around D2_START.
        walk_to(xboxdj::D2_START);
        const bool s2 = mapper.focused() == xboxdj::D2_START;
        nav(0.0f, -1.0f); // up -> D2_CUE
        const bool u2 = mapper.focused() == xboxdj::D2_CUE;
        nav(1.0f, 0.0f); // right -> D2_START
        nav(1.0f, 0.0f); // right -> D2_HC1
        const bool r2 = mapper.focused() == xboxdj::D2_HC1;
        nav(-1.0f, 0.0f); // left -> D2_START
        const bool l2 = mapper.focused() == xboxdj::D2_START;
        bool wiring = true;
        std::string wnote;
        for (auto [ok, what] : {std::pair{s1, "D1_START right of CUE"},
                                std::pair{u1, "D1_START up -> CUE"},
                                std::pair{r1, "D1_START right -> HC1"},
                                std::pair{l1, "D1_START left -> START"},
                                std::pair{s2, "D2_START reachable"},
                                std::pair{u2, "D2_START up -> CUE"},
                                std::pair{r2, "D2_START right -> HC1"},
                                std::pair{l2, "D2_START left -> START"}}) {
            if (!ok && wnote.empty()) wnote = what;
            wiring = wiring && ok;
        }
        add("P2b Start/Rew node wiring", "START neighbours exact on D1+D2", wiring,
            wnote.empty() ? "8/8 edges exact" : wnote);
        walk_to(xboxdj::D2_VOL); // restore P3's starting position
    }

    // --- P3: hold repeat timing (380 ms initial, 160 ms cadence) + clamp ---
    {
        nav(0.0f, 1.0f); // Vol D2 down -> Crossfader
        xboxdj::GamepadInput g;
        g.leftx = 1.0f;
        run(g, 1);  // frame 1: immediate move -> D2_FILTER, timer = 380
        const bool moved1 = mapper.focused() == xboxdj::D2_FILTER;
        run(g, 18); // frames 2..19: timer 380-360 = 20 > 0, no move
        const bool held = mapper.focused() == xboxdj::D2_FILTER;
        run(g, 1);  // frame 20: timer 0 -> repeat move -> MASTER_HEAD
        const bool repeated = mapper.focused() == xboxdj::MASTER_HEAD;
        run(g, 400); // keep holding: clamp at the chain's right edge (Rate D2)
        const bool clamped = mapper.focused() == xboxdj::D2_RATE;
        run(g, 20); // beyond the edge: still clamped
        add("P3 380 ms delay + 160 ms repeat + clamp", "2 moves in 20 frames, clamp D2_RATE",
            moved1 && held && repeated && clamped && mapper.focused() == xboxdj::D2_RATE,
            std::string("moved1=") + std::to_string(moved1) + " held19=" +
                std::to_string(held) + " repeat@20=" + std::to_string(repeated) +
                " clamp=" + std::to_string(clamped));
        idle(1);
    }

    // --- P4: B / Y / X target the active deck; NoteOff safety ---
    {
        // At D2_RATE (deck 2): B -> NoteOn ch1 note 46.
        std::size_t mark = all.size();
        xboxdj::GamepadInput g;
        g.b = true;
        run(g, 2);
        auto w = window(mark);
        add("P4 B on deck 2", "NoteOn ch1 46 127",
            has_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 46, 127),
            "on=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 46)));
        // Flip deck mid-hold with an LB tap (mirror D2_RATE -> D1_RATE fires on
        // RELEASE), then release B: the NoteOff must replay on ch1 (the pressed
        // deck), never ch0.
        g.lb = true;
        run(g, 1);
        g.lb = false;
        run(g, 1);
        g.b = false;
        run(g, 2);
        idle(1);
        w = window(mark);
        add("P4 B NoteOff safety after deck flip", "NoteOff ch1 46 once, none ch0",
            count_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 46) == 1 &&
                count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 46) == 0 &&
                mapper.focused() == xboxdj::D1_RATE,
            "offs ch1=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 46)) +
                " offs ch0=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 46)));
        // Now deck 1: Y -> sync 38 + jump cursor to the deck's Sync node;
        // X tap -> Load 44 pulse on RELEASE (press is silent).
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.y = true;
        run(g, 2);
        g.y = false;
        run(g, 1);
        add("P4 Y on deck 1", "NoteOn ch0 38 127 + jump to Sync D1",
        has_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 38, 127) &&
        mapper.focused() == xboxdj::D1_SYNC,
        "deck=" + std::to_string(mapper.active_deck()) +
        " focused=" + label_of(mapper.focused()));
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 2);
        const bool x_silent_on_press = all.size() == mark;
        g.x = false;
        run(g, 1);
        auto wX = window(mark);
        add("P4 X tap -> Load pulse on release", "silent press, NoteOn+NoteOff ch0 44",
        x_silent_on_press &&
        has_note(wX, xboxdj::MidiEvent::Type::NoteOn, 0, 44, 127) &&
        has_note(wX, xboxdj::MidiEvent::Type::NoteOff, 0, 44, 0),
        "press_silent=" + std::to_string(x_silent_on_press) +
        " on=" + std::to_string(count_note(wX, xboxdj::MidiEvent::Type::NoteOn, 0, 44)));
        // B on a deck-0 node targets the active deck (stays 1 here).
        walk_to(xboxdj::CROSSFADER);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.b = true;
        run(g, 2);
        g.b = false;
        run(g, 1);
        add("P4 B on master node -> active deck", "NoteOn ch0 46 127 (deck 1)",
            has_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 46, 127),
            "deck=" + std::to_string(mapper.active_deck()));
        idle(1);
    }

    // --- P4b: X hold + Left Stick = loop double/halve on the pressed deck ---
    {
        // Anchored on CROSSFADER (deck 0): X captures active deck 1 at press.
        xboxdj::GamepadInput g;
        std::size_t mark = all.size();
        g.x = true;
        run(g, 2);
        add("P4X X hold silent on press", "0 events while X held", all.size() == mark,
        std::to_string(all.size() - mark) + " events");
        g.lefty = -1.0f; // fresh flick up: one loop double, cursor frozen
        run(g, 1);
        auto w = window(mark);
        add("P4X X+LStick up = loop double", "NoteOn+NoteOff ch0 48, focus frozen",
        count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 48) == 1 &&
        count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 48) == 1 &&
        mapper.focused() == xboxdj::CROSSFADER,
        "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 48)));
        g.lefty = 0.0f; // centering resets the loop-size repeat state
        run(g, 1);
        mark = all.size();
        g.lefty = -1.0f; // hold up 21 frames: immediate + 1 repeat (380 + 160 ms)
        run(g, 21);
        add("P4X loop size repeats (380 ms + 160 ms)", "2 loop doubles in 21 frames",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 48) == 2,
        "ons=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 48)));
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.x = true;
        g.leftx = 1.0f; // horizontal stick while X held: inert, no cursor move
        run(g, 3);
        add("P4X X hold + horizontal stick inert", "0 events, focus frozen",
        all.size() == mark && mapper.focused() == xboxdj::CROSSFADER,
        std::to_string(all.size() - mark) + " events");
    // Flick down: loop halve; X release after loop sizing must NOT fire Load.
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.lefty = 1.0f;
        mark = all.size();
        run(g, 1);
        add("P4X X+LStick down = loop halve", "NoteOn+NoteOff ch0 49",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 49) == 1 &&
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOff, 0, 49) == 1,
        "ons=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 49)));
        g.lefty = 0.0f;
        run(g, 1);
        mark = all.size();
        g.x = false;
        run(g, 2);
        add("P4X X release after loop sizing: no Load", "0 NoteOn ch0 44",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44) == 0,
        "ons=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44)));
    // Deck 2: loop sizing targets ch1 (X captures deck 2 at press).
        ensure_deck(2); // nav walk to D2_CUE; X not held
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.lefty = -1.0f;
        mark = all.size();
        run(g, 1);
        add("P4X deck 2: X+LStick up = loop double ch1", "NoteOn ch1 48, none ch0",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 48) == 1 &&
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 48) == 0,
        "ons ch1=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 48)));
        g.lefty = 1.0f; // direction change while held: fresh immediate halve
        run(g, 1);
        add("P4X deck 2: X+LStick down = loop halve ch1", "NoteOn ch1 49",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 49) == 1,
        "ons=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 49)));
        g.lefty = 0.0f;
        run(g, 1);
        mark = all.size();
        g.x = false;
        run(g, 2);
        add("P4X deck 2 X release: no Load", "0 NoteOn ch1 44",
        count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 44) == 0,
        "ons=" + std::to_string(count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 44)));
    // Restore P5 entry state: deck 1, cursor on Crossfader.
        ensure_deck(1);
        walk_to(xboxdj::CROSSFADER);
        idle(1);
    }

    // --- P5: LB / RB polar-opposite mirror jumps (v3.3: tap-on-release) ---
    {
        nav(0.0f, 0.0f); // centered at Crossfader (deck 0)
        xboxdj::GamepadInput g;
        g.lb = true; // deck 0: press alone must NOT jump
        run(g, 1);
        add("P5 LB press alone does not jump", "still Crossfader",
            mapper.focused() == xboxdj::CROSSFADER, label_of(mapper.focused()));
        g.lb = false; // release -> Vol D1
        run(g, 1);
        add("P5 LB tap on master -> Vol D1", "focused=Vol D1, deck 1",
            mapper.focused() == xboxdj::D1_VOL && mapper.active_deck() == 1,
            label_of(mapper.focused()) + " deck=" + std::to_string(mapper.active_deck()));
        g.rb = true; // deck 1: tap -> mirror Vol D2
        run(g, 1);
        g.rb = false;
        run(g, 1);
        add("P5 RB tap on deck 1 -> mirror Vol D2", "focused=Vol D2, deck 2",
            mapper.focused() == xboxdj::D2_VOL && mapper.active_deck() == 2,
            label_of(mapper.focused()) + " deck=" + std::to_string(mapper.active_deck()));
        g.lb = true; // deck 2: tap -> mirror Vol D1
        run(g, 1);
        g.lb = false;
        run(g, 1);
        add("P5 LB tap on deck 2 -> mirror Vol D1", "focused=Vol D1",
            mapper.focused() == xboxdj::D1_VOL, label_of(mapper.focused()));
        g.lb = true; // deck 1 stays
        run(g, 1);
        g.lb = false;
        run(g, 1);
        add("P5 LB tap on deck 1 stays", "focused=Vol D1",
            mapper.focused() == xboxdj::D1_VOL, label_of(mapper.focused()));
        g.rb = true; // deck 1 -> mirror Vol D2
        run(g, 1);
        g.rb = false;
        run(g, 1);
        g.rb = true; // deck 2 stays
        run(g, 1);
        g.rb = false;
        run(g, 1);
        add("P5 RB tap on deck 2 stays", "focused=Vol D2",
            mapper.focused() == xboxdj::D2_VOL, label_of(mapper.focused()));
        idle(1);
    }

    // --- P6: visit all 45 2-deck nodes: turn every KNOB, press every BTN ---
    {
        constexpr int kTwoDeckNodeCount = 45;
        std::vector<bool> visited(kTwoDeckNodeCount, false);
        visited[mapper.focused()] = true;
        int visited_count = 1;
        bool sweep_ok = walk_ok;
        std::string sweep_note = walk_ok ? std::string() : std::string("walk broke before sweep");
        auto service = [&](xboxdj::NodeId id) {
            const xboxdj::Node& n = xboxdj::kNodes[id];
            const std::size_t mark = all.size();
            if (n.knob) {
                xboxdj::GamepadInput g;
                if (n.horizontal) g.rightx = 1.0f;
                else g.righty = -1.0f; // stick up = increase
                run(g, 10);
                idle(1);
                bool cc_seen = false;
                for (std::size_t k = mark; k < all.size(); ++k)
                    if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                        all[k].channel == n.channel && all[k].data1 == n.cc)
                        cc_seen = true;
                return cc_seen && mapper.knob_value(n.channel, n.cc) != n.def;
            }
            xboxdj::GamepadInput g;
            g.a = true;
            run(g, 2);
            g.a = false;
            run(g, 1);
            // Hotcue nodes also answer R3 with a clear pulse.
            // HC1–4 are notes 51..54. HC5–8 are notes 61..64 (not contiguous).
            auto clear_note_of = [](xboxdj::NodeId nid) -> int {
                if (nid >= xboxdj::D1_HC1 && nid <= xboxdj::D1_HC4)
                    return 51 + (static_cast<int>(nid) - static_cast<int>(xboxdj::D1_HC1));
                if (nid >= xboxdj::D2_HC1 && nid <= xboxdj::D2_HC4)
                    return 51 + (static_cast<int>(nid) - static_cast<int>(xboxdj::D2_HC1));
                if (nid == xboxdj::D1_HC5 || nid == xboxdj::D2_HC5) return 61;
                if (nid == xboxdj::D1_HC6 || nid == xboxdj::D2_HC6) return 62;
                if (nid == xboxdj::D1_HC7 || nid == xboxdj::D2_HC7) return 63;
                if (nid == xboxdj::D1_HC8 || nid == xboxdj::D2_HC8) return 64;
                return 0;
            };
            bool hc_ok = true;
            const int clear_note = clear_note_of(id);
            if (clear_note != 0) {
                xboxdj::GamepadInput r;
                r.r3 = true;
                run(r, 1);
                r = xboxdj::GamepadInput{};
                run(r, 1);
                auto w2 = window(mark);
                hc_ok = count_note(w2, xboxdj::MidiEvent::Type::NoteOn, n.channel, clear_note) == 1 &&
                        has_note(w2, xboxdj::MidiEvent::Type::NoteOff, n.channel, clear_note, 0);
            }
            idle(1);
            auto w = window(mark);
            return hc_ok &&
                   has_note(w, xboxdj::MidiEvent::Type::NoteOn, n.channel, n.note, 127) &&
                   has_note(w, xboxdj::MidiEvent::Type::NoteOff, n.channel, n.note, 0);
        };
        // Service the starting node, then hop to the nearest unvisited node and
        // service it ON ARRIVAL. Pass-through hops are never serviced or counted.
        if (!service(mapper.focused())) {
            sweep_ok = false;
            if (sweep_note.empty())
                sweep_note = std::string("service failed at ") + label_of(mapper.focused());
        }
        while (visited_count < kTwoDeckNodeCount) {
            auto probe = bfs_path(mapper.focused(),
                                  [&](xboxdj::NodeId n) { return n < kTwoDeckNodeCount && !visited[n]; });
            if (!probe) {
                sweep_ok = false;
                if (sweep_note.empty()) sweep_note = "no unvisited node reachable";
                break;
            }
            const xboxdj::NodeId target = probe->target;
            int guard = 0;
            bool arrived = false;
            while (mapper.focused() != target && guard++ < 100) {
                auto step = bfs_path(mapper.focused(),
                                     [target](xboxdj::NodeId n) { return n == target; });
                if (!step) {
                    sweep_ok = false;
                    if (sweep_note.empty()) sweep_note = "path to target broke";
                    break;
                }
                nav(step->lx, step->ly);
                if (mapper.focused() != step->next) {
                    sweep_ok = false;
                    if (sweep_note.empty())
                        sweep_note = std::string("step landed on ") + label_of(mapper.focused()) +
                                     ", expected " + label_of(step->next);
                    break;
                }
            }
            if (mapper.focused() == target) {
                arrived = true;
                if (!service(target)) {
                    sweep_ok = false;
                    if (sweep_note.empty())
                        sweep_note = std::string("service failed at ") + label_of(target);
                }
            }
            if (!arrived) break;
            visited[target] = true;
            ++visited_count;
        }
        std::unordered_set<int> cc_pairs;
        for (const auto& e : all)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange)
                cc_pairs.insert(e.channel * 16 + e.data1);
        bool latches_moved = true;
        for (int i = 0; i < kTwoDeckNodeCount; ++i) {
            const xboxdj::Node& n = xboxdj::kNodes[i];
            if (n.knob && mapper.knob_value(n.channel, n.cc) == n.def) latches_moved = false;
        }
        add("P6 sweep all 45 nodes", "45 visited, 19 unique CCs, latches moved",
            sweep_ok && visited_count == kTwoDeckNodeCount && cc_pairs.size() == 19 &&
                latches_moved,
            "visited=" + std::to_string(visited_count) + " cc_pairs=" +
                std::to_string(cc_pairs.size()) +
                (sweep_note.empty() ? std::string() : " " + sweep_note));
    }

    // --- P7: R3 resets the focused KNOB to its default (force emit) ---
    {
        walk_to(xboxdj::D1_VOL);
        xboxdj::GamepadInput g;
        g.righty = 1.0f; // stick down = decrease (sweep left it at 127)
        run(g, 5);
        idle(1);
        const int lowered = mapper.knob_value(0, 7);
        std::size_t mark = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 3); // held: edge only, exactly one force emit
        g.r3 = false;
        run(g, 1);
        idle(1);
        auto w = window(mark);
        bool cc100 = false;
        int cc_count = 0;
        for (const auto& e : w)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 &&
                e.data1 == 7) {
                ++cc_count;
                if (e.data2 == 100) cc100 = true;
            }
        add("P7 R3 reset Vol D1 -> 100", "lowered then forced CC 100 once",
            lowered < 127 && cc100 && cc_count == 1 && mapper.knob_value(0, 7) == 100,
            "lowered=" + std::to_string(lowered) + " cc100=" + std::to_string(cc100) +
                " cc_count=" + std::to_string(cc_count));
        walk_to(xboxdj::CROSSFADER);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 1);
        g.r3 = false;
        run(g, 1);
        add("P7 R3 reset Crossfader -> 64", "forced CC ch2 8 = 64",
            has_note(window(mark), xboxdj::MidiEvent::Type::ControlChange, 2, 8, 64) &&
                mapper.knob_value(2, 8) == 64,
            "xfade=" + std::to_string(mapper.knob_value(2, 8)));
        walk_to(xboxdj::D1_CUE); // [BTN] node: R3 is silent
        mark = all.size();
        g.r3 = true;
        run(g, 2);
        g.r3 = false;
        run(g, 1);
        add("P7 R3 on [BTN] silent", "0 events", all.size() == mark,
            std::to_string(all.size() - mark) + " events");
        idle(1);
    }

    // --- P7b: v3.3 R3 on a focused hotcue node clears it (notes 51..54) ---
    {
        walk_to(xboxdj::D1_HC1);
        xboxdj::GamepadInput g;
        std::size_t mark = all.size();
        g.r3 = true;
        run(g, 2); // held: edge only, exactly one clear pulse
        g.r3 = false;
        run(g, 1);
        idle(1);
        auto w = window(mark);
        add("P7b R3 on Hc1 D1 -> clear pulse", "NoteOn+NoteOff ch0 51, event CLR HC1",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 51) == 1 &&
                has_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 51, 0) &&
                mapper.last_event() == "CLR HC1",
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 51)) +
                " event=" + mapper.last_event());
        walk_to(xboxdj::D2_HC4);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 2);
        g.r3 = false;
        run(g, 1);
        idle(1);
        w = window(mark);
        add("P7b R3 on Hc4 D2 -> clear pulse", "NoteOn+NoteOff ch1 54, event CLR HC4",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 54) == 1 &&
                has_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 54, 0) &&
                mapper.last_event() == "CLR HC4",
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 54)) +
                " event=" + mapper.last_event());
        walk_to(xboxdj::D1_HC5);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 1);
        g.r3 = false;
        run(g, 1);
        idle(1);
        w = window(mark);
        add("P7b R3 on Hc5 D1 -> clear pulse", "NoteOn+NoteOff ch0 61, event CLR HC5",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 61) == 1 &&
                has_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 61, 0) &&
                mapper.last_event() == "CLR HC5",
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 61)) +
                " event=" + mapper.last_event());
        walk_to(xboxdj::D2_HC8);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.r3 = true;
        run(g, 1);
        g.r3 = false;
        run(g, 1);
        idle(1);
        w = window(mark);
        add("P7b R3 on Hc8 D2 -> clear pulse", "NoteOn+NoteOff ch1 64, event CLR HC8",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 64) == 1 &&
                has_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 64, 0) &&
                mapper.last_event() == "CLR HC8",
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 1, 64)) +
                " event=" + mapper.last_event());
    }

    // --- P7c: LB+RB+R3 resets 5 knobs, pulses syncOff (65), leaves Gain & Rate ---
    {
        ensure_deck(1);
        walk_to(xboxdj::D1_GAIN);
        xboxdj::GamepadInput g;
        g.righty = -1.0f;
        run(g, 8);
        idle(1);
        const int gain = mapper.knob_value(0, 1);
        walk_to(xboxdj::D1_RATE);
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        run(g, 8);
        idle(1);
        const int rate = mapper.knob_value(0, 10);
        walk_to(xboxdj::D1_VOL);
        g = xboxdj::GamepadInput{};
        g.righty = 1.0f; // Vol down off its default
        run(g, 5);
        idle(1);
        const int lowered = mapper.knob_value(0, 7);
        std::size_t mark = all.size();
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        run(g, 1); // chord held: no mirror jump, no reset yet
        g.r3 = true;
        run(g, 2); // frame 1: Ultimate Reset; frame 2: held, silent
        g.r3 = false;
        run(g, 1);
        g = xboxdj::GamepadInput{};
        run(g, 1); // bumpers released: chord latch suppresses any mirror jump
        idle(1);
        auto w = window(mark);
        int cc7 = 0;
        bool cc7_100 = false;
        for (const auto& e : w)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 &&
                e.data1 == 7) {
                ++cc7;
                if (e.data2 == 100) cc7_100 = true;
            }
        int cc1 = 0, cc10 = 0;
        for (const auto& e : w) {
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 && e.data1 == 1)
                ++cc1;
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 && e.data1 == 10)
                ++cc10;
        }
        const bool sync_off = count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 65) == 1 &&
                              count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 65) == 1;
        const bool five = mapper.knob_value(0, 2) == 64 && mapper.knob_value(0, 3) == 64 &&
                          mapper.knob_value(0, 4) == 64 && mapper.knob_value(0, 5) == 64 &&
                          mapper.knob_value(0, 7) == 100 &&
                          mapper.knob_value(0, 1) == gain && gain != 64 &&
                          mapper.knob_value(0, 10) == rate && rate != 64;
        add("P7c LB+RB+R3 Ultimate Reset D1",
            "5 knobs reset, Gain+Rate kept, syncOff 65, RESET D1",
            lowered < 100 && five && cc7 == 1 && cc7_100 && cc1 == 0 && cc10 == 0 &&
                sync_off && mapper.last_event() == "RESET D1" &&
                mapper.focused() == xboxdj::D1_VOL && mapper.active_deck() == 1,
            "lowered=" + std::to_string(lowered) + " gain=" + std::to_string(gain) +
                " rate=" + std::to_string(rate) + " cc1=" + std::to_string(cc1) +
                " cc10=" + std::to_string(cc10) + " cc7=" + std::to_string(cc7) +
                " syncOff=" + std::to_string(sync_off) +
                " event=" + mapper.last_event());
    }

    // --- P8: LT / RT always-on crossfader, shared with the CROSSFADER node ---
    {
        walk_to(xboxdj::D1_CUE); // far corner: triggers must still work
        const int l0 = mapper.knob_value(2, 8); // 64 after R3
        std::size_t mark = all.size();
        xboxdj::GamepadInput g;
        g.lt = 1.0f;
        run(g, 10);
        g.lt = 0.0f;
        run(g, 1);
        idle(1);
        const int after_lt = mapper.knob_value(2, 8);
        bool cc_seen = false;
        for (std::size_t k = mark; k < all.size(); ++k)
            if (all[k].type == xboxdj::MidiEvent::Type::ControlChange &&
                all[k].channel == 2 && all[k].data1 == 8)
                cc_seen = true;
        add("P8 LT lowers crossfader from anywhere", "ch2 CC8 decreases",
            cc_seen && after_lt < l0,
            std::to_string(l0) + " -> " + std::to_string(after_lt));
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.rt = 1.0f;
        run(g, 20);
        g.rt = 0.0f;
        run(g, 1);
        idle(1);
        const int after_rt = mapper.knob_value(2, 8);
        add("P8 RT raises crossfader", "ch2 CC8 increases", after_rt > after_lt,
            std::to_string(after_lt) + " -> " + std::to_string(after_rt));
        walk_to(xboxdj::CROSSFADER); // node shares the exact same latch
        const int shared = mapper.knob_value(2, 8);
        xboxdj::GamepadInput g2;
        g2.rightx = 1.0f; // horizontal knob: +rightx continues from the latch
        run(g2, 5);
        idle(1);
        add("P8 crossfader state shared with node", "R-stick continues from latch",
            shared == after_rt && mapper.knob_value(2, 8) > shared,
            std::to_string(shared) + " -> " + std::to_string(mapper.knob_value(2, 8)));
    }

    // --- P9: right stick never moves the cursor; [BTN] nodes stay silent ---
    {
        const xboxdj::NodeId f0 = mapper.focused();
        xboxdj::GamepadInput g;
        g.rightx = 1.0f;
        g.righty = -1.0f;
        run(g, 20);
        idle(1);
        add("P9 right stick never moves cursor", "focus unchanged",
            mapper.focused() == f0, label_of(mapper.focused()));
        walk_to(xboxdj::D1_CUE); // [BTN]
        const std::size_t mark = all.size();
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        g.rightx = -1.0f;
        run(g, 10);
        idle(1);
        add("P9 right stick on [BTN] silent", "0 events", all.size() == mark,
            std::to_string(all.size() - mark) + " events");
    }

    // --- P10: A NoteOff safety — cursor jumps mid-press (RB mirror) ---
    {
        nav(0.0f, 1.0f); // D1_CUE down -> D1_PLAY
        std::size_t mark = all.size();
        xboxdj::GamepadInput g;
        g.a = true;
        run(g, 2); // NoteOn ch0 36
        g.rb = true; // RB press while A held: no jump yet (tap-on-release)
        run(g, 1);
        g = xboxdj::GamepadInput{};
        g.a = true; // A stays held
        run(g, 1); // RB release -> mirror jump D1_PLAY -> D2_PLAY
        g.a = false;
        run(g, 2); // NoteOff must replay ch0 36, never ch1
        idle(1);
        auto w = window(mark);
        add("P10 A NoteOff safety mid-press jump", "NoteOff ch0 36 once, none ch1",
            count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 36) == 1 &&
                count_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 36) == 0 &&
                mapper.focused() == xboxdj::D2_PLAY,
            "offs ch0=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOff, 0, 36)) +
                " ch1=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOff, 1, 36)));
    }

    // --- P11: D-Pad library browse (edge-only taps on ch2) ---
    {
        std::size_t mark = all.size();
        xboxdj::GamepadInput g;
        g.dpad_up = true;
        run(g, 5); // held: edge only, exactly one On/Off pair
        g.dpad_up = false;
        run(g, 1);
        auto w = window(mark);
        add("P11 D-pad up = library up tap", "NoteOn+NoteOff ch2 44 once",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 2, 44) == 1 &&
                count_note(w, xboxdj::MidiEvent::Type::NoteOff, 2, 44) == 1,
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 2, 44)));
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.dpad_down = true;
        run(g, 5);
        g.dpad_down = false;
        run(g, 1);
        w = window(mark);
        add("P11 D-pad down = library down tap", "NoteOn+NoteOff ch2 45 once",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 2, 45) == 1 &&
                count_note(w, xboxdj::MidiEvent::Type::NoteOff, 2, 45) == 1,
            "ons=" + std::to_string(count_note(w, xboxdj::MidiEvent::Type::NoteOn, 2, 45)));
    }

    // --- P12: quiescence, unique-pair totals, ALSA delivery ---
    {
        const std::size_t before_rest = all.size();
        idle(5);
        add("P12 rest quiescence", "0 events while idle", all.size() == before_rest,
            std::to_string(all.size() - before_rest) + " extra events");
        std::unordered_set<int> cc_pairs, note_pairs;
        for (const auto& e : all) {
            // Key = channel * 256 + data1: notes reach 54, so the old
            // channel * 16 encoding collided (ch0 note 52 == ch1 note 36).
            if (e.type == xboxdj::MidiEvent::Type::ControlChange)
                cc_pairs.insert(e.channel * 256 + e.data1);
            else
                note_pairs.insert(e.channel * 256 + e.data1);
        }
        // 19 knob CCs. Scratch CC 11 is emitted only in P13, after this total.
        // Notes: ch0 = 8 node buttons + Load 44 + Loop 46 + loop-size 48/49 +
        // Start 50 + hotcue-clear 51..54 + hotcue 57..60 + clear 61..64 + syncOff 65 = 26.
        // ch1 = 8 node buttons + Loop 46 + loop-size 48/49 + Start 50 +
        // hotcue-clear 51..54 + hotcue 57..60 + clear 61..64 = 24.
        // Library 44/45 on ch2 = 2. 26 + 24 + 2 = 52 unique (ch, note) pairs.
        add("P12 unique MIDI pairs", "19 CC pairs, 52 note pairs",
        cc_pairs.size() == 19 && note_pairs.size() == 52,
            "cc=" + std::to_string(cc_pairs.size()) + " notes=" +
                std::to_string(note_pairs.size()));
        add("P12 graph walks intact", "every BFS step landed exactly", walk_ok,
            walk_note.empty() ? std::string("all steps exact") : walk_note);
        add("P12 ALSA delivery", "events_sent == generated, 0 errors",
            midi.events_sent() == all.size() && midi.send_errors() == 0,
            std::to_string(midi.events_sent()) + " sent, " +
                std::to_string(midi.send_errors()) + " errors");
    }

    // --- P13: cue-play, library, override, then bumper scratch. After P12. ---
    {
        walk_to(xboxdj::D1_CUE);
        const auto stayed = mapper.focused();
        xboxdj::GamepadInput g;
        g.a = true;
        run(g, 1);
        g.b = true;
        std::size_t mark = all.size();
        run(g, 1);
        auto w = window(mark);
        add("P13 cue-play latch D1", "note 55 ch0, no beatloop, focus stays",
            count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 55) == 1 &&
                count_note(w, xboxdj::MidiEvent::Type::NoteOn, 0, 46) == 0 &&
                mapper.focused() == stayed && mapper.last_event() == "CUE->PLAY D1",
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.start = true;
        mark = all.size();
        run(g, 1);
        add("P13 library enter tracks", "ch2 note 48, Tracks, LIBRARY D1, focus stays",
            mapper.library_mode() && mapper.library_stage() == 2 &&
                mapper.library_target_deck() == 1 && mapper.focused() == stayed &&
                mapper.last_event() == "LIBRARY D1" &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 48) == 1,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.b = true;
        mark = all.size();
        run(g, 1);
        add("P13 library B to sidebar", "ch2 note 49, LIBRARY SIDEBAR, no beatloop",
            mapper.library_stage() == 1 && mapper.last_event() == "LIBRARY SIDEBAR" &&
                mapper.focused() == stayed &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 49) == 1 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 46) == 0 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 46) == 0,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.leftx = -1.0f;
        mark = all.size();
        run(g, 1);
        add("P13 sidebar stick left", "ch2 note 51",
            mapper.library_stage() == 1 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 51) == 1,
            "ons=" + std::to_string(
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 51)));
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.leftx = 1.0f;
        mark = all.size();
        run(g, 1);
        add("P13 sidebar stick right", "ch2 note 52",
            mapper.library_stage() == 1 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 52) == 1,
            "ons=" + std::to_string(
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 52)));
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.a = true;
        mark = all.size();
        run(g, 1);
        add("P13 sidebar A opens tracks", "ch2 note 50, LIBRARY TRACKS, no load",
            mapper.library_stage() == 2 && mapper.last_event() == "LIBRARY TRACKS" &&
                mapper.focused() == stayed &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 50) == 1 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44) == 0,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.a = true;
        mark = all.size();
        run(g, 1);
        add("P13 tracks A opens deck pick", "PICK DECK, no load yet",
            mapper.library_stage() == 3 && mapper.last_event() == "PICK DECK" &&
                mapper.library_target_deck() == mapper.active_deck() &&
                mapper.focused() == stayed &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44) == 0 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 44) == 0,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.leftx = 1.0f;
        mark = all.size();
        run(g, 1);
        add("P13 deck pick stick right", "target deck 2, no MIDI",
            mapper.library_stage() == 3 && mapper.library_target_deck() == 2 &&
                mapper.focused() == stayed && window(mark).empty(),
            "deck=" + std::to_string(mapper.library_target_deck()));
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.b = true;
        mark = all.size();
        run(g, 1);
        add("P13 deck pick B back to tracks", "ch2 note 48, LIBRARY TRACKS",
            mapper.library_stage() == 2 && mapper.last_event() == "LIBRARY TRACKS" &&
                mapper.focused() == stayed &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 2, 48) == 1 &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 46) == 0,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.a = true;
        mark = all.size();
        run(g, 1);
        add("P13 tracks A reopens deck pick", "PICK DECK again, no load",
            mapper.library_stage() == 3 && mapper.last_event() == "PICK DECK" &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44) == 0 &&
                mapper.focused() == stayed,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.leftx = -1.0f;
        mark = all.size();
        run(g, 1);
        add("P13 deck pick stick left", "target deck 1, no MIDI",
            mapper.library_stage() == 3 && mapper.library_target_deck() == 1 &&
                mapper.focused() == stayed && window(mark).empty(),
            "deck=" + std::to_string(mapper.library_target_deck()));
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.a = true;
        mark = all.size();
        run(g, 1);
        add("P13 deck pick A loads D1", "LOAD D1 note 44 ch0, library exits",
            !mapper.library_mode() && mapper.library_stage() == 0 &&
                mapper.last_event() == "LOAD D1" && mapper.focused() == stayed &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 0, 44) == 1,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        g.rb = true;
        run(g, 1);
        const auto deck = mapper.active_deck();
        g.y = true;
        mark = all.size();
        run(g, 1);
        add("P13 RB override sync", "note 38 ch1, focus and deck stay",
            mapper.override_deck() == 2 && mapper.focused() == stayed &&
                mapper.active_deck() == deck &&
                count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 38) == 1,
            "ovr=" + std::to_string(mapper.override_deck()));
        g = xboxdj::GamepadInput{};
        run(g, 1);
        add("P13 override suppresses mirror", "focus stays after RB release",
            mapper.focused() == stayed && mapper.override_deck() == 0,
            std::string(label_of(mapper.focused())));

        // RB + circular stick. CCW (decreasing atan2) is forward, CW is rewind.
        const double kR = 0.8;
        const double kStep = 0.3;
        g.rb = true;
        g.rightx = static_cast<float>(kR);
        g.righty = 0.0f;
        mark = all.size();
        run(g, 1);
        add("P13 RB scratch engage", "NoteOn 56 ch1, focus stays",
            count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 56) == 1 &&
                mapper.scratch_deck() == 2 && mapper.focused() == stayed &&
                mapper.last_event() == "SCRATCH D2",
            mapper.last_event());
        double theta = -kStep;
        g.rightx = static_cast<float>(kR * std::cos(theta));
        g.righty = static_cast<float>(kR * std::sin(theta));
        mark = all.size();
        run(g, 1);
        int cc_fwd = -1;
        for (const auto& e : window(mark))
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 &&
                e.data1 == 11)
                cc_fwd = e.data2;
        add("P13 RB CCW scratch forward", "CC ch1 11 > 64",
            cc_fwd > 64 && mapper.focused() == stayed,
            "cc11=" + std::to_string(cc_fwd));
        theta += kStep;
        g.rightx = static_cast<float>(kR * std::cos(theta));
        g.righty = static_cast<float>(kR * std::sin(theta));
        mark = all.size();
        run(g, 1);
        int cc_rew = 127;
        for (const auto& e : window(mark))
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 &&
                e.data1 == 11)
                cc_rew = e.data2;
        add("P13 RB CW scratch rewind", "CC ch1 11 < 64",
            cc_rew < 64 && mapper.focused() == stayed,
            "cc11=" + std::to_string(cc_rew));
        g = xboxdj::GamepadInput{};
        mark = all.size();
        run(g, 1);
        add("P13 scratch release", "NoteOff 56, mirror suppressed",
            count_note(window(mark), xboxdj::MidiEvent::Type::NoteOff, 1, 56) == 1 &&
                mapper.scratch_deck() == 0 && mapper.focused() == stayed &&
                mapper.override_deck() == 0,
            "focus=" + std::string(label_of(mapper.focused())));
        g.l3 = true;
        run(g, 1);
        add("P13 L3 rising edge", "jump to Hc1 D1",
            mapper.focused() == xboxdj::D1_HC1 && mapper.scratch_deck() == 0,
            std::string(label_of(mapper.focused())));
        idle(1);

        // --- v3.7: Vol Swap, Drop Cut Play (D2 & D1), Drop Cut HC1 (D1 & D2), D2 syncOff ---
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        const int vs_d1 = mapper.knob_value(0, 7);
        const int vs_d2 = mapper.knob_value(1, 7);
        // Move toward whichever deck has lower volume so both faders move and emit CC 7.
        const float rx = (vs_d2 > vs_d1) ? -1.0f : 1.0f;
        g.rightx = rx;
        mark = all.size();
        run(g, 2);
        auto wvs = window(mark);
        bool vs_cc0 = false, vs_cc1 = false;
        for (const auto& e : wvs) {
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 && e.data1 == 7)
                vs_cc0 = true;
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 && e.data1 == 7)
                vs_cc1 = true;
        }
        const bool moved_opp = (rx > 0)
            ? (mapper.knob_value(0, 7) < vs_d1 && mapper.knob_value(1, 7) > vs_d2)
            : (mapper.knob_value(0, 7) > vs_d1 && mapper.knob_value(1, 7) < vs_d2);
        const bool vs_ok = mapper.vol_swap_active() && moved_opp && vs_cc0 && vs_cc1;
        add("P13 v3.7 LB+RB+RStick Vol Swap", "opposite D1/D2 VOL move, vol_swap active",
            vs_ok, "d1=" + std::to_string(vs_d1) + "->" + std::to_string(mapper.knob_value(0, 7)) +
                " d2=" + std::to_string(vs_d2) + "->" + std::to_string(mapper.knob_value(1, 7)));
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // --- Dual EQ Swap: HiEq (CC 2), MidEq (CC 3), LoEq (CC 4), full 0..127 range ---
        struct EqCheck {
            xboxdj::NodeId node;
            int cc;
            const char* label;
        };
        const EqCheck eq_checks[] = {
            {xboxdj::D1_EQ_HIGH, 2, "P13 Dual HiEq Swap"},
            {xboxdj::D1_EQ_MID, 3, "P13 Dual MidEq Swap"},
            {xboxdj::D1_EQ_LOW, 4, "P13 Dual LoEq Swap"},
        };
        for (const auto& ec : eq_checks) {
            walk_to(ec.node);
            if (mapper.focused() != ec.node) {
                add(ec.label, "walk to node", false, "walk failed");
                continue;
            }
            const int eq0 = mapper.knob_value(0, ec.cc);
            const int eq1 = mapper.knob_value(1, ec.cc);
            const float erx = (eq1 > eq0) ? -1.0f : 1.0f;
            g = xboxdj::GamepadInput{};
            g.lb = true;
            g.rb = true;
            g.rightx = erx;
            mark = all.size();
            run(g, 4);
            auto weq = window(mark);
            bool eq_cc0 = false, eq_cc1 = false;
            for (const auto& e : weq) {
                if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 0 && e.data1 == ec.cc)
                    eq_cc0 = true;
                if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 && e.data1 == ec.cc)
                    eq_cc1 = true;
            }
            const int end0 = mapper.knob_value(0, ec.cc);
            const int end1 = mapper.knob_value(1, ec.cc);
            const bool eq_ok = (erx > 0)
                ? (end0 == 0 && end1 == 127 && end0 < eq0 && end1 > eq1)
                : (end0 == 127 && end1 == 0 && end0 > eq0 && end1 < eq1);
            add(ec.label,
                "opposite D1/D2 EQ full 0..127 swap, dual_swap_cc matches",
                mapper.dual_swap_cc() == ec.cc && !mapper.vol_swap_active() && eq_ok && eq_cc0 && eq_cc1,
                "d1=" + std::to_string(eq0) + "->" + std::to_string(end0) +
                    " d2=" + std::to_string(eq1) + "->" + std::to_string(end1));
            g = xboxdj::GamepadInput{};
            run(g, 1);
        }

        // X+B from D1 -> Drop Cut Play D2 (ch1 note 66)
        ensure_deck(1);
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.b = true;
        mark = all.size();
        run(g, 1);
        auto wd1 = window(mark);
        add("P13 v3.7 X+B Drop Cut -> D2 Play", "ch1 note 66, D1=0, D2=100, xf=64",
            count_note(wd1, xboxdj::MidiEvent::Type::NoteOn, 1, 66) == 1 &&
                mapper.knob_value(0, 7) == 0 && mapper.knob_value(1, 7) == 100 &&
                mapper.knob_value(2, 8) == 64 && mapper.active_deck() == 2,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // LB+RB+R3 on Deck 2 -> ch1 note 65 syncOff (covers ch1 XML binding)
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        run(g, 1);
        g.r3 = true;
        mark = all.size();
        run(g, 1);
        add("P13 v3.7 Reset D2 syncOff", "ch1 note 65",
            count_note(window(mark), xboxdj::MidiEvent::Type::NoteOn, 1, 65) == 1,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // X+A from D2 -> Drop Cut HC1 D1 (ch0 note 67)
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.a = true;
        mark = all.size();
        run(g, 1);
        auto wd2 = window(mark);
        add("P13 v3.7 X+A Drop Cut -> D1 HC1", "ch0 note 67, D2=0, D1=100, xf=64",
            count_note(wd2, xboxdj::MidiEvent::Type::NoteOn, 0, 67) == 1 &&
                mapper.knob_value(1, 7) == 0 && mapper.knob_value(0, 7) == 100 &&
                mapper.active_deck() == 1,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // X+B from D2 -> Drop Cut Play D1 (ch0 note 66)
        ensure_deck(2);
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.b = true;
        mark = all.size();
        run(g, 1);
        auto wd3 = window(mark);
        add("P13 v3.7 X+B Drop Cut -> D1 Play", "ch0 note 66, D2=0, D1=100, active=1",
            count_note(wd3, xboxdj::MidiEvent::Type::NoteOn, 0, 66) == 1 &&
                mapper.active_deck() == 1,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // X+A from D1 -> Drop Cut HC1 D2 (ch1 note 67)
        g = xboxdj::GamepadInput{};
        g.x = true;
        run(g, 1);
        g.a = true;
        mark = all.size();
        run(g, 1);
        auto wd4 = window(mark);
        add("P13 v3.7 X+A Drop Cut -> D2 HC1", "ch1 note 67, D1=0, D2=100, active=2",
            count_note(wd4, xboxdj::MidiEvent::Type::NoteOn, 1, 67) == 1 &&
                mapper.active_deck() == 2,
            mapper.last_event());
        g = xboxdj::GamepadInput{};
        run(g, 1);

        // --- v3.8: relative CC 10 tempo/rate lever + repeated non-dedup + R3 reset 64 ---
        walk_to(xboxdj::D2_RATE);
        mark = all.size();
        g = xboxdj::GamepadInput{};
        g.righty = 1.0f;
        run(g, 6);
        auto wrel = window(mark);
        std::vector<int> rvals;
        for (const auto& e : wrel)
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 &&
                e.data1 == 10)
                rvals.push_back(e.data2);
        bool rel_lt64 = !rvals.empty();
        bool rel_dup = false;
        for (std::size_t i = 0; i < rvals.size(); ++i) {
            if (rvals[i] >= 64) rel_lt64 = false;
            if (i > 0 && rvals[i] == rvals[i - 1]) rel_dup = true;
        }
        g = xboxdj::GamepadInput{};
        run(g, 1);
        mark = all.size();
        g.r3 = true;
        run(g, 1);
        int rst_val = -1;
        for (const auto& e : window(mark))
            if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == 1 &&
                e.data1 == 10)
                rst_val = e.data2;
        add("P13 v3.8 relative CC10 + R3 reset", "repeated <64 (no 64), R3 -> 64",
            rvals.size() >= 4 && rel_lt64 && rel_dup && rst_val == 64 &&
                mapper.knob_value(1, 10) == 64,
            "n=" + std::to_string(rvals.size()) + " dup=" + std::to_string(rel_dup) +
                " rst=" + std::to_string(rst_val));
        g = xboxdj::GamepadInput{};
        run(g, 1);
    }

    // --- P14: v4.0 1P 4-Deck (fresh Mapper emitting on the real ALSA port) ---
    {
        xboxdj::Mapper m4(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        std::vector<xboxdj::MidiEvent> p14;
        auto run4 = [&](const xboxdj::GamepadInput& in, int frames) {
            for (int i = 0; i < frames; ++i) {
                for (const auto& ev : m4.update(in)) {
                    p14.push_back(ev);
                    all.push_back(ev);
                    send_event(midi, ev, delay_ms);
                }
            }
        };
        auto idle4 = [&](int frames) { run4(xboxdj::GamepadInput{}, frames); };
        auto nav4 = [&](float lx, float ly) {
            xboxdj::GamepadInput g;
            g.leftx = lx;
            g.lefty = ly;
            run4(g, 1);
            idle4(1);
        };
        auto win4 = [&](std::size_t mark) {
            return std::vector<xboxdj::MidiEvent>(p14.begin() + static_cast<long>(mark), p14.end());
        };
        auto has_cc = [](const std::vector<xboxdj::MidiEvent>& w, int ch, int cc) {
            for (const auto& e : w)
                if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == ch &&
                    e.data1 == cc)
                    return true;
            return false;
        };

        // 1. Navigate CROSSFADER -> D1_EQ_LOW, LB flip D1 -> D3, turn D3 LoEq (ch3 CC4).
        nav4(0.0f, -1.0f); // CROSSFADER -> D1_VOL
        nav4(0.0f, -1.0f); // -> D1_PFL
        nav4(0.0f, -1.0f); // -> D1_FILTER
        nav4(0.0f, -1.0f); // -> D1_EQ_LOW
        xboxdj::GamepadInput g;
        g.lb = true;
        run4(g, 1);
        idle4(1);
        std::size_t mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.righty = -1.0f;
        run4(g, 4);
        idle4(1);
        auto w1 = win4(mark);
        add("P14 v4.0 LB flip D1->D3 + LoEq ch3 CC4", "D3_EQ_LOW active, ch3 CC4 > 64",
            m4.focused() == xboxdj::D3_EQ_LOW && m4.active_deck() == 3 &&
                has_cc(w1, 3, 4) && m4.knob_value(3, 4) > 64,
            "focused=" + label_of(m4.focused()) + " lo3=" + std::to_string(m4.knob_value(3, 4)));

        // 2. LB + Right Stick same-side D3<->D1 Vol swap (ch3 CC7 + ch0 CC7).
        g = xboxdj::GamepadInput{};
        g.back = true; // -> D3_FILTER (dual-swap resolves to Vol)
        run4(g, 1);
        idle4(1);
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rightx = 1.0f;
        run4(g, 3);
        const bool lb_swap_ok = m4.dual_swap_left_deck() == 3 && m4.dual_swap_right_deck() == 1 &&
                                m4.dual_swap_cc() == 7 && m4.scratch_deck() == 0;
        idle4(1);
        auto w2 = win4(mark);
        add("P14 v4.0 LB+RStick D3<->D1 Vol swap", "ch3+ch0 CC7, no deck flip",
            lb_swap_ok && has_cc(w2, 3, 7) && has_cc(w2, 0, 7) &&
                m4.focused() == xboxdj::D3_FILTER && m4.active_deck() == 3,
            "d3=" + std::to_string(m4.knob_value(3, 7)) +
                " d1=" + std::to_string(m4.knob_value(0, 7)));

        // 3. RB + Left Stick same-side D2<->D4 HiEq swap (ch1 CC2 + ch4 CC2).
        nav4(0.0f, -1.0f); // D3_FILTER -> D3_EQ_LOW
        nav4(0.0f, -1.0f); // -> D3_EQ_MID
        nav4(0.0f, -1.0f); // -> D3_EQ_HIGH
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.rb = true;
        g.leftx = 1.0f;
        run4(g, 3);
        const bool rb_swap_ok = m4.dual_swap_left_deck() == 2 && m4.dual_swap_right_deck() == 4 &&
                                m4.dual_swap_cc() == 2 && m4.scratch_deck() == 0;
        idle4(1);
        auto w3 = win4(mark);
        add("P14 v4.0 RB+LStick D2<->D4 HiEq swap", "ch1+ch4 CC2, no deck flip",
            rb_swap_ok && has_cc(w3, 1, 2) && has_cc(w3, 4, 2) &&
                m4.focused() == xboxdj::D3_EQ_HIGH && m4.active_deck() == 3,
            "d2=" + std::to_string(m4.knob_value(1, 2)) +
                " d4=" + std::to_string(m4.knob_value(4, 2)));

        // 4. LB + RB + Right Stick polar-mirror Outer Pair D3<->D4 LoEq swap (ch3 CC4 + ch4 CC4).
        // Tap RB twice to switch right_deck_ 2 -> 4, then step down to D4_EQ_LOW.
        g = xboxdj::GamepadInput{};
        g.rb = true;
        run4(g, 1);
        idle4(1);
        g = xboxdj::GamepadInput{};
        g.rb = true;
        run4(g, 1);
        idle4(1);
        nav4(0.0f, 1.0f); // D4_EQ_HIGH -> D4_EQ_MID
        nav4(0.0f, 1.0f); // -> D4_EQ_LOW
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        run4(g, 3);
        const bool cross_ok = m4.dual_swap_left_deck() == 3 && m4.dual_swap_right_deck() == 4 &&
                              m4.dual_swap_cc() == 4;
        idle4(1);
        auto w4 = win4(mark);
        add("P14 v4.0 LB+RB+RStick D3<->D4 LoEq swap", "ch3+ch4 CC4, ch0/ch1 untouched",
            cross_ok && has_cc(w4, 3, 4) && has_cc(w4, 4, 4) &&
                !has_cc(w4, 0, 4) && !has_cc(w4, 1, 4),
            "d3=" + std::to_string(m4.knob_value(3, 4)) +
                " d4=" + std::to_string(m4.knob_value(4, 4)));

        // 4a-diag. LB + RB + Left Stick diagonal D3<->D2 LoEq swap (ch3 CC4 + ch1 CC4).
        // Switch focus to D3_EQ_LOW via LB tap (keeps right_deck_=4), then drive Left Stick left
        // (D3 is already 0 from step 4, so left reverses D3->127 and D2->0).
        g = xboxdj::GamepadInput{};
        g.lb = true;
        run4(g, 1);
        idle4(1);
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        g.leftx = -1.0f;
        run4(g, 3);
        const bool diag_ok = m4.dual_swap_left_deck() == 3 && m4.dual_swap_right_deck() == 2 &&
                             m4.dual_swap_cc() == 4 && m4.focused() == xboxdj::D3_EQ_LOW;
        idle4(1);
        auto w4d = win4(mark);
        add("P14 v4.0 LB+RB+LStick D3<->D2 LoEq swap", "ch3+ch1 CC4, ch0/ch4 untouched",
            diag_ok && has_cc(w4d, 3, 4) && has_cc(w4d, 1, 4) &&
                !has_cc(w4d, 0, 4) && !has_cc(w4d, 4, 4),
            "d3=" + std::to_string(m4.knob_value(3, 4)) +
                " d2=" + std::to_string(m4.knob_value(1, 4)));
        // Restore focus to D4_EQ_LOW for subsequent checks.
        g = xboxdj::GamepadInput{};
        g.rb = true;
        run4(g, 1);
        idle4(1);

        // 4b. RB + Right Stick scratch on right_deck_ = 4 (ch4 note 56 + CC11).
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.rb = true;
        g.rightx = 0.8f;
        run4(g, 1);
        const bool rb_scr_on = m4.scratch_deck() == 4 && !m4.dual_swap_active();
        g.rightx = static_cast<float>(0.8 * std::cos(-0.3));
        g.righty = static_cast<float>(0.8 * std::sin(-0.3));
        run4(g, 1);
        idle4(1);
        auto w4s = win4(mark);
        add("P14 v4.0 RB+RStick scratch D4", "ch4 note 56 On/Off + CC11",
            rb_scr_on && m4.scratch_deck() == 0 &&
                count_note(w4s, xboxdj::MidiEvent::Type::NoteOn, 4, 56) == 1 &&
                count_note(w4s, xboxdj::MidiEvent::Type::NoteOff, 4, 56) == 1 &&
                has_cc(w4s, 4, 11),
            "scr_on=" + std::to_string(rb_scr_on) + " cc11=" + std::to_string(has_cc(w4s, 4, 11)));

        // 5. X + A arbitrary-pair drop-cut D3 -> D4 (ch3 note 70 + ch4 note 72).
        g = xboxdj::GamepadInput{};
        g.lb = true; // focus D3_EQ_LOW (left_deck=3, right_deck=4)
        run4(g, 1);
        idle4(1);
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.x = true;
        run4(g, 1);
        g.a = true;
        run4(g, 1);
        idle4(1);
        auto w5 = win4(mark);
        add("P14 v4.0 X+A drop-cut D3->D4", "ch3 note 70 + ch4 note 72, active=4",
            count_note(w5, xboxdj::MidiEvent::Type::NoteOn, 3, 70) == 1 &&
                count_note(w5, xboxdj::MidiEvent::Type::NoteOn, 4, 72) == 1 &&
                m4.knob_value(3, 7) == 0 && m4.knob_value(4, 7) == 100 &&
                m4.knob_value(2, 8) == 64 && m4.active_deck() == 4,
            m4.last_event());

        // 5b. v4.1 X+Y solo-cut on D3_HC3.
        auto walk4 = [&](xboxdj::NodeId target) -> bool {
            for (int guard = 0; guard < 200 && m4.focused() != target; ++guard) {
                std::unordered_set<xboxdj::NodeId> seen{m4.focused()};
                struct QItem { xboxdj::NodeId node; int axis; int sign; };
                std::queue<QItem> q;
                const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
                for (const auto& d : dirs) {
                    const xboxdj::NodeId nxt = m4.neighbor(m4.focused(), d[0], d[1]);
                    if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second)
                        q.push({nxt, d[0], d[1]});
                }
                bool found = false;
                int step_axis = 0, step_sign = 0;
                while (!q.empty()) {
                    const QItem cur = q.front();
                    q.pop();
                    if (cur.node == target) {
                        step_axis = cur.axis;
                        step_sign = cur.sign;
                        found = true;
                        break;
                    }
                    for (const auto& d : dirs) {
                        const xboxdj::NodeId nxt = m4.neighbor(cur.node, d[0], d[1]);
                        if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second)
                            q.push({nxt, cur.axis, cur.sign});
                    }
                }
                if (!found) return false;
                nav4(step_axis == 1 ? static_cast<float>(step_sign) : 0.0f,
                     step_axis == 2 ? static_cast<float>(step_sign) : 0.0f);
            }
            return m4.focused() == target;
        };
        const bool walked_hc3 = walk4(xboxdj::D3_HC3);
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.x = true;
        run4(g, 1);
        g.y = true;
        run4(g, 1);
        g.y = false;
        run4(g, 1);
        g.x = false;
        run4(g, 1);
        idle4(1);
        auto w_solo = win4(mark);
        auto has_cc_val = [](const std::vector<xboxdj::MidiEvent>& w, int ch, int cc, int val) {
            for (const auto& e : w)
                if (e.type == xboxdj::MidiEvent::Type::ControlChange && e.channel == ch &&
                    e.data1 == cc && e.data2 == val)
                    return true;
            return false;
        };
        bool no_load44 = true;
        bool no_sync38 = true;
        for (const auto& e : w_solo) {
            if ((e.type == xboxdj::MidiEvent::Type::NoteOn ||
                 e.type == xboxdj::MidiEvent::Type::NoteOff) &&
                e.data1 == 44)
                no_load44 = false;
            if ((e.type == xboxdj::MidiEvent::Type::NoteOn ||
                 e.type == xboxdj::MidiEvent::Type::NoteOff) &&
                e.data1 == 38)
                no_sync38 = false;
        }
        add("P14 v4.1 X+Y solo-cut D3_HC3", "ch0/1/4 note 70, ch3 CC12=3, Vol=127",
            walked_hc3 &&
                count_note(w_solo, xboxdj::MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                count_note(w_solo, xboxdj::MidiEvent::Type::NoteOn, 1, 70) == 1 &&
                count_note(w_solo, xboxdj::MidiEvent::Type::NoteOn, 4, 70) == 1 &&
                has_cc_val(w_solo, 3, 12, 3) &&
                has_cc_val(w_solo, 2, 8, 64) &&
                m4.knob_value(3, 7) == 127 &&
                m4.focused() == xboxdj::D3_HC3 &&
                m4.last_event() == "SOLO->D3 HC3" &&
                no_load44 && no_sync38,
            m4.last_event());

        // 5c. v4.2/v4.3 X+M2 eq-drop on D4_HC2 (ensure prev_deck_ == 3 via D3_HC2 -> RB -> D4_HC2).
        nav4(-1.0f, 0.0f); // D3_HC3 -> D3_HC2
        auto tap_bumper = [&](bool right) {
            xboxdj::GamepadInput gb;
            if (right) gb.rb = true;
            else gb.lb = true;
            run4(gb, 1);
            idle4(1);
        };
        tap_bumper(true);
        if (m4.focused() == xboxdj::D2_HC2) tap_bumper(true); // ensure right_deck_ == 4
        tap_bumper(false); // D4_HC2 -> D3_HC2 (left_deck_ == 3, right_deck_ == 4)
        tap_bumper(true);  // D3_HC2 -> D4_HC2 (prev_deck_ == 3)
        const bool on_d4_hc2 = (m4.focused() == xboxdj::D4_HC2 && m4.prev_deck() == 3);
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.x = true;
        run4(g, 1);
        g.dpad_right = true;
        run4(g, 1);
        g.dpad_right = false;
        run4(g, 1);
        g.x = false;
        run4(g, 1);
        idle4(1);
        auto w_eqd = win4(mark);
        bool eqd_no_load44 = true;
        bool eqd_no_stop70 = true;
        bool eqd_idle_untouched = true;
        for (const auto& e : w_eqd) {
            if ((e.type == xboxdj::MidiEvent::Type::NoteOn ||
                 e.type == xboxdj::MidiEvent::Type::NoteOff) &&
                e.data1 == 44)
                eqd_no_load44 = false;
            if ((e.type == xboxdj::MidiEvent::Type::NoteOn ||
                 e.type == xboxdj::MidiEvent::Type::NoteOff) &&
                e.data1 == 70)
                eqd_no_stop70 = false;
            if (e.channel == 0 || e.channel == 1)
                eqd_idle_untouched = false;
        }
        const bool eqd_out_ok = has_cc_val(w_eqd, 3, 2, 95) &&
                                has_cc_val(w_eqd, 3, 3, 95) &&
                                has_cc_val(w_eqd, 3, 4, 0) &&
                                !has_cc(w_eqd, 3, 7);
        add("P14 v4.2 X+M2 eq-drop D4_HC2", "D3 95/95/0 (D1/D2 untouched), D4 95/95/127/64/127 CC12=2",
            on_d4_hc2 && eqd_out_ok && eqd_idle_untouched && eqd_no_stop70 && eqd_no_load44 &&
                has_cc_val(w_eqd, 2, 8, 64) &&
                has_cc_val(w_eqd, 4, 2, 95) &&
                has_cc_val(w_eqd, 4, 3, 95) &&
                has_cc_val(w_eqd, 4, 4, 127) &&
                has_cc_val(w_eqd, 4, 5, 64) &&
                has_cc_val(w_eqd, 4, 7, 127) &&
                has_cc_val(w_eqd, 4, 12, 2) &&
                m4.knob_value(4, 7) == 127 &&
                m4.focused() == xboxdj::D4_HC2 &&
                m4.last_event() == "EQ DROP->D4 HC2",
            m4.last_event());

        // 5d. v4.4 LB+RB+Y auto-sync all loaded decks to playing leader (ch 2 note 53 / 0x35).
        const auto sync_all_focus = m4.focused();
        mark = p14.size();
        g = xboxdj::GamepadInput{};
        g.lb = true;
        g.rb = true;
        run4(g, 1);
        g.y = true;
        run4(g, 2);
        g.y = false;
        run4(g, 1);
        g.lb = false;
        g.rb = false;
        run4(g, 1);
        idle4(1);
        auto w_sa = win4(mark);
        bool sa_no_sync38 = true;
        for (const auto& e : w_sa) {
            if ((e.type == xboxdj::MidiEvent::Type::NoteOn ||
                 e.type == xboxdj::MidiEvent::Type::NoteOff) &&
                e.data1 == 38)
                sa_no_sync38 = false;
        }
        add("P14 v4.4 LB+RB+Y auto-sync all", "ch2 note 53 On/Off, SYNC ALL, focus kept, no note 38",
            count_note(w_sa, xboxdj::MidiEvent::Type::NoteOn, 2, 53) == 1 &&
                count_note(w_sa, xboxdj::MidiEvent::Type::NoteOff, 2, 53) == 1 &&
                m4.last_event() == "SYNC ALL" &&
                m4.focused() == sync_all_focus &&
                sa_no_sync38,
            m4.last_event());

        // 6. Validate all P14 MIDI bytes & zero stuck NoteOns + ALSA delivery.
        bool valid_midi = true;
        std::unordered_set<int> open_notes;
        for (const auto& e : p14) {
            if (e.channel > 4 || e.data1 > 127 || e.data2 > 127) valid_midi = false;
            const int key = e.channel * 256 + e.data1;
            if (e.type == xboxdj::MidiEvent::Type::NoteOn && e.data2 > 0) open_notes.insert(key);
            else if (e.type == xboxdj::MidiEvent::Type::NoteOff ||
                     (e.type == xboxdj::MidiEvent::Type::NoteOn && e.data2 == 0))
                open_notes.erase(key);
        }
        add("P14 v4.0 MIDI valid, 0 stuck notes, ALSA ok", "valid bytes, open=0, 0 errors",
            valid_midi && open_notes.empty() && midi.events_sent() == all.size() &&
                midi.send_errors() == 0,
            "events=" + std::to_string(p14.size()) + " open=" +
                std::to_string(open_notes.size()) + " errs=" + std::to_string(midi.send_errors()));
    }

    // ---- Report ----
    std::printf("\n%-44s %-44s %-44s %s\n", "CHECK", "EXPECTED", "OBSERVED", "RESULT");
    std::printf("%-44s %-44s %-44s %s\n", std::string(44, '-').c_str(),
                std::string(44, '-').c_str(), std::string(44, '-').c_str(),
                std::string(6, '-').c_str());
    int passed = 0;
    for (const auto& c : checks) {
        std::printf("%-44s %-44s %-44s %s\n", c.name.c_str(), c.expected.c_str(),
                    c.observed.c_str(),
                    c.pass ? "\033[32mPASS\033[0m" : "\033[31mFAIL\033[0m");
        if (c.pass) ++passed;
    }
    std::printf("\n%d/%d checks passed\n", passed, static_cast<int>(checks.size()));
    midi.close();
    return passed == static_cast<int>(checks.size()) ? 0 : 1;
}