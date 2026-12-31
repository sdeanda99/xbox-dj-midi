// Unit tests for the Spatial Console v3.7 mapper (pure C++, no SDL/ALSA).
#include "../src/mapper.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <queue>
#include <string>
#include <unordered_set>
#include <vector>

using xboxdj::GamepadInput;
using xboxdj::Mapper;
using xboxdj::MidiEvent;
using xboxdj::Node;
using xboxdj::NodeId;
using xboxdj::kNodes;

static int g_failures = 0;
static int g_checks = 0;

static void check(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        std::printf("  FAIL: %s\n", what.c_str());
        ++g_failures;
    }
}

static void feed(Mapper& m, const GamepadInput& in, int frames) {
    for (int i = 0; i < frames; ++i) m.update(in);
}

static std::vector<MidiEvent> run_col(Mapper& m, const GamepadInput& g, int frames) {
    std::vector<MidiEvent> evs;
    for (int i = 0; i < frames; ++i) {
        auto r = m.update(g);
        evs.insert(evs.end(), r.begin(), r.end());
    }
    return evs;
}

static bool has_note(const std::vector<MidiEvent>& evs, MidiEvent::Type t, int ch,
                     int note, int vel) {
    for (const auto& e : evs)
        if (e.type == t && e.channel == ch && e.data1 == note && e.data2 == vel)
            return true;
    return false;
}

static int count_note(const std::vector<MidiEvent>& evs, MidiEvent::Type t, int ch,
                      int note) {
    int n = 0;
    for (const auto& e : evs)
        if (e.type == t && e.channel == ch && e.data1 == note) ++n;
    return n;
}

static std::vector<int> cc_values(const std::vector<MidiEvent>& evs, int ch, int cc) {
    std::vector<int> out;
    for (const auto& e : evs)
        if (e.type == MidiEvent::Type::ControlChange && e.channel == ch && e.data1 == cc)
            out.push_back(e.data2);
    return out;
}

// Static-edge BFS: first hop toward the first node satisfying pred (or target).
struct Hop {
    NodeId next;
    float lx, ly;
};
static std::optional<Hop> bfs_hop(NodeId from, std::function<bool(NodeId)> pred) {
    std::unordered_set<NodeId> seen{from};
    std::queue<std::pair<NodeId, NodeId>> q; // (node, first hop from `from`)
    {
        // Direct children of `from`: the first hop toward them is themselves.
        const Node& f0 = kNodes[from];
        if (f0.right != xboxdj::kNodeNone) q.push({f0.right, f0.right});
        if (f0.left != xboxdj::kNodeNone) q.push({f0.left, f0.left});
        if (f0.down != xboxdj::kNodeNone) q.push({f0.down, f0.down});
        if (f0.up != xboxdj::kNodeNone) q.push({f0.up, f0.up}); // CROSSFADER.up static = none
    }
    while (!q.empty()) {
        auto [node, first] = q.front();
        q.pop();
        if (seen.count(node)) continue;
        seen.insert(node);
        if (pred(node)) {
            float lx = 0.0f, ly = 0.0f;
            const Node& c = kNodes[from];
            if (first == c.right) lx = 1.0f;
            else if (first == c.left) lx = -1.0f;
            else if (first == c.down) ly = 1.0f;
            else if (first == c.up) ly = -1.0f;
            return Hop{first, lx, ly};
        }
        const Node& nd = kNodes[node];
        if (nd.right != xboxdj::kNodeNone) q.push({nd.right, first});
        if (nd.left != xboxdj::kNodeNone) q.push({nd.left, first});
        if (nd.down != xboxdj::kNodeNone) q.push({nd.down, first});
        if (nd.up != xboxdj::kNodeNone) q.push({nd.up, first});
    }
    return std::nullopt;
}

// Walk to a target node one verified edge at a time (fresh deflection per hop).
static bool walk_to(Mapper& m, NodeId target) {
    for (int guard = 0; guard < 200 && m.focused() != target; ++guard) {
        auto hop = bfs_hop(m.focused(), [target](NodeId n) { return n == target; });
        if (!hop) return false;
        GamepadInput g;
        g.leftx = hop->lx;
        g.lefty = hop->ly;
        feed(m, g, 1);
        feed(m, GamepadInput{}, 1);
        if (m.focused() != hop->next) return false;
    }
    return m.focused() == target;
}

static void ensure_deck(Mapper& m, int d) {
    if (m.active_deck() != d) walk_to(m, d == 1 ? xboxdj::D1_CUE : xboxdj::D2_CUE);
}

static void test_initial_state() {
    Mapper m;
    check(m.focused() == xboxdj::CROSSFADER, "initial node is CROSSFADER");
    check(m.active_deck() == 1, "initial active deck is 1");
    const Node& f = m.focused_node();
    check(std::string(f.label) == "Crossfader" && f.knob && f.horizontal &&
              f.channel == 2 && f.cc == 8 && f.def == 64,
          "CROSSFADER is horizontal ch2 CC8 def 64");
    check(m.knob_value(2, 8) == 64, "Crossfader latched at 64");
    check(m.knob_value(0, 7) == 100 && m.knob_value(1, 7) == 100, "Volumes default 100");
    check(m.knob_value(0, 10) == 64 && m.knob_value(2, 1) == 64, "Rate/Main default 64");
    check(!m.nav_navigating() && !m.button_active(), "no nav / no button held at rest");
}

static void test_always_on_nav() {
    Mapper m;
    // Left stick navigates WITHOUT holding B.
    GamepadInput g;
    g.leftx = 1.0f;
    feed(m, g, 3);
    check(m.focused() == xboxdj::D2_FILTER, "always-on: right moves Crossfader -> Filter D2");
    feed(m, GamepadInput{}, 2);
    // Sub-threshold deflection is ignored.
    g = GamepadInput{};
    g.leftx = 0.3f; // < nav_threshold 0.60
    feed(m, g, 10);
    check(m.focused() == xboxdj::D2_FILTER, "sub-threshold deflection ignored");
    // Dominant axis: |x| >= |y| -> horizontal (left here: Filter D2 -> Crossfader).
    g = GamepadInput{};
    g.leftx = -0.8f;
    g.lefty = -0.75f;
    feed(m, g, 1);
    check(m.focused() == xboxdj::CROSSFADER, "dominant x axis: Filter D2 -> Crossfader");
    feed(m, GamepadInput{}, 1);
    // Release resets repeat: a fresh deflection moves immediately again.
    g = GamepadInput{};
    g.leftx = -1.0f;
    feed(m, g, 1);
    check(m.focused() == xboxdj::D1_FILTER, "fresh press moves immediately");
    feed(m, GamepadInput{}, 2);
    feed(m, g, 1);
    check(m.focused() == xboxdj::D1_RATE, "release reset: immediate re-move");
    // SDL y negative = up.
    g = GamepadInput{};
    g.lefty = -1.0f;
    feed(m, g, 1);
    check(m.focused() == xboxdj::D1_SYNC, "y negative = up: Rate D1 -> Sync D1");
    feed(m, GamepadInput{}, 1);
    check(!m.nav_navigating(), "centered stick stops navigation");
}

static void test_nav_timing() {
    Mapper m;
    walk_to(m, xboxdj::CROSSFADER);
    GamepadInput g;
    g.leftx = 1.0f;
    // Frame 1: immediate move, timer = 380.
    feed(m, g, 1);
    check(m.focused() == xboxdj::D2_FILTER, "timing: immediate first move");
    // Frames 2..19 (360 ms): no repeat yet.
    feed(m, g, 18);
    check(m.focused() == xboxdj::D2_FILTER, "timing: 380 ms initial delay holds");
    // Frame 20: first repeat.
    feed(m, g, 1);
    check(m.focused() == xboxdj::MASTER_HEAD, "timing: repeat fires at 380 ms");
    // Cadence 160 ms = 8 frames: next move at frame 28.
    feed(m, g, 7);
    check(m.focused() == xboxdj::MASTER_HEAD, "timing: 160 ms cadence gap");
    feed(m, g, 1);
    check(m.focused() == xboxdj::MASTER_HMIX, "timing: repeat every 160 ms");
    // Keep holding: clamp at the chain's right edge (Rate D2, right = none).
    feed(m, g, 400);
    check(m.focused() == xboxdj::D2_RATE, "timing: right edge clamps at Rate D2");
    feed(m, g, 20);
    check(m.focused() == xboxdj::D2_RATE, "timing: clamped position holds");
    // Boundary: D2_SYNC right = none stays.
    feed(m, GamepadInput{}, 1);
    walk_to(m, xboxdj::D2_SYNC);
    g = GamepadInput{};
    g.leftx = 1.0f;
    feed(m, g, 30);
    check(m.focused() == xboxdj::D2_SYNC, "boundary: D2_SYNC right edge stays");
}

static void test_neighbor_walks() {
    Mapper m;
    // Exact screenshot chain: HiEq D1 -> Gain -> Pfl D1 -> Pfl D2 -> Gain D2 ->
    // HiEq D2 -> Main -> Balance -> Cue D2 (all right edges).
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "walk to HiEq D1");
    const NodeId chain[] = {xboxdj::D1_GAIN, xboxdj::D1_PFL, xboxdj::D2_PFL,
                            xboxdj::D2_GAIN, xboxdj::D2_EQ_HIGH, xboxdj::MASTER_MAIN,
                            xboxdj::MASTER_BAL, xboxdj::D2_CUE};
    bool chain_ok = true;
    for (NodeId expect : chain) {
        GamepadInput g;
        g.leftx = 1.0f;
        feed(m, g, 1);
        feed(m, GamepadInput{}, 1);
        if (m.focused() != expect) chain_ok = false;
    }
    check(chain_ok, "screenshot chain walk (8 right edges)");
    // CROSSFADER up follows the active deck.
    ensure_deck(m, 1);
    check(walk_to(m, xboxdj::CROSSFADER), "walk to Crossfader (deck 1)");
    GamepadInput up;
    up.lefty = -1.0f;
    feed(m, up, 1);
    check(m.focused() == xboxdj::D1_VOL, "Crossfader up -> Vol D1 when deck 1");
    feed(m, GamepadInput{}, 1);
    ensure_deck(m, 2);
    check(walk_to(m, xboxdj::CROSSFADER), "walk to Crossfader (deck 2)");
    feed(m, up, 1);
    check(m.focused() == xboxdj::D2_VOL, "Crossfader up -> Vol D2 when deck 2");
    // Boundary: D1_CUE up = none stays; D1_PLAY left = none stays.
    feed(m, GamepadInput{}, 1);
    walk_to(m, xboxdj::D1_CUE);
    feed(m, up, 10);
    check(m.focused() == xboxdj::D1_CUE, "boundary: D1_CUE up stays");
    GamepadInput left;
    left.leftx = -1.0f;
    walk_to(m, xboxdj::D1_PLAY);
    feed(m, left, 10);
    check(m.focused() == xboxdj::D1_PLAY, "boundary: D1_PLAY left stays");
}

static void test_deck_tracking() {
    Mapper m;
    check(m.active_deck() == 1, "starts on deck 1");
    // Landing on deck nodes updates active_deck; deck-0 nodes keep it.
    walk_to(m, xboxdj::D1_PLAY);
    check(m.active_deck() == 1, "D1 node keeps deck 1");
    walk_to(m, xboxdj::D2_CUE);
    check(m.active_deck() == 2, "D2 node sets deck 2");
    walk_to(m, xboxdj::MASTER_MAIN);
    check(m.active_deck() == 2, "master node keeps deck 2");
    walk_to(m, xboxdj::CROSSFADER);
    check(m.active_deck() == 2, "crossfader keeps deck 2");
    walk_to(m, xboxdj::D1_VOL);
    check(m.active_deck() == 1, "D1 node resets deck 1");
}

static void test_b_y_x() {
    Mapper m;
    // B / Y / X target the active deck; NoteOff replays the pressed deck.
    ensure_deck(m, 1);
    GamepadInput g;
    g.b = true;
    auto evs = run_col(m, g, 2);
    check(has_note(evs, MidiEvent::Type::NoteOn, 0, 46, 127), "B deck 1 -> NoteOn ch0 46");
    // Flip deck mid-hold via LB mirror, release B: NoteOff must stay ch0.
    walk_to(m, xboxdj::D1_CUE); // deck 1 anchor
    g = GamepadInput{};
    g.b = true;
    run_col(m, g, 1);
    g.lb = true;
    run_col(m, g, 1); // LB press on deck 1: stays (tap-on-release, deck 1 no-op)
    check(m.active_deck() == 1, "LB press on deck 1 stays (B still ch0)");
    g = GamepadInput{};
    g.b = true;
    run_col(m, g, 1); // LB release on deck 1: stays
    check(m.active_deck() == 1, "LB release on deck 1 stays");
    g.rb = true;
    run_col(m, g, 1); // RB press: no jump yet (tap-on-release)
    check(m.focused() == xboxdj::D1_CUE, "RB press does not jump yet");
    g = GamepadInput{};
    g.b = true;
    run_col(m, g, 1); // RB release: D1_CUE -> D2_CUE, deck flips to 2
    check(m.active_deck() == 2 && m.focused() == xboxdj::D2_CUE, "RB tap flipped deck mid-hold");
    g.b = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOff, 0, 46) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 1, 46) == 0,
          "B NoteOff safety: ch0 46 once, never ch1");
    // Y / X on deck 2. Y jumps the cursor to the deck's Sync node.
    g = GamepadInput{};
    g.y = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 38, 127) &&
    m.focused() == xboxdj::D2_SYNC,
    "Y deck 2 -> NoteOn ch1 38 + jump to Sync D2");
    // X: press is silent; a tap fires the Load pulse on release.
    run_col(m, GamepadInput{}, 1); // flush Y's release NoteOff
    g = GamepadInput{};
    g.x = true;
    evs = run_col(m, g, 2);
    check(evs.empty(), "X press is silent (Load fires on release)");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 44, 127) &&
    has_note(evs, MidiEvent::Type::NoteOff, 1, 44, 0),
    "X tap deck 2 -> Load pulse on release");
    // B on a deck-0 node targets the active deck (2 here).
    walk_to(m, xboxdj::MASTER_MAIN);
    g = GamepadInput{};
    g.b = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 46, 127), "B on master node -> active deck ch1");
}

// X hold + Left Stick Up/Down = loop double/halve on the pressed deck;
// the cursor never moves, and release after loop sizing skips Load.
static void test_x_hold_loop() {
    Mapper m;
    ensure_deck(m, 1);
    check(walk_to(m, xboxdj::CROSSFADER), "anchor crossfader");
    GamepadInput g;
    g.x = true;
    auto evs = run_col(m, g, 2);
    check(evs.empty(), "X hold: silent on press");
    // Fresh flick up: one loop double, cursor frozen.
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 48) == 1 &&
    count_note(evs, MidiEvent::Type::NoteOff, 0, 48) == 1 &&
    m.focused() == xboxdj::CROSSFADER,
    "X+LStick up: one loop double ch0 48, cursor frozen");
    // Centering resets the loop-size repeat state.
    g.lefty = 0.0f;
    evs = run_col(m, g, 1);
    check(evs.empty(), "centering resets loop-size state");
    // Hold up 21 frames: immediate + 1 repeat at the 380/160 ms cadence.
    g.lefty = -1.0f;
    evs = run_col(m, g, 21);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 48) == 2,
    "X+LStick held: repeat at 380+160 ms cadence");
    // Horizontal stick while X held: inert, no cursor move.
    g = xboxdj::GamepadInput{};
    g.x = true;
    g.leftx = 1.0f;
    evs = run_col(m, g, 3);
    check(evs.empty() && m.focused() == xboxdj::CROSSFADER,
    "X hold + horizontal stick: inert, no cursor move");
    // Flick down: loop halve; release X after loop sizing: no Load pulse.
    g = xboxdj::GamepadInput{};
    g.x = true;
    run_col(m, g, 1);
    g.lefty = 1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 49) == 1,
    "X+LStick down: loop halve ch0 49");
    g.lefty = 0.0f;
    run_col(m, g, 1);
    g.x = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0,
    "X release after loop sizing: no Load pulse");
    // Deck 2: loop sizing targets ch1.
    ensure_deck(m, 2);
    g = xboxdj::GamepadInput{};
    g.x = true;
    run_col(m, g, 1);
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 48) == 1 &&
    count_note(evs, MidiEvent::Type::NoteOn, 0, 48) == 0,
    "deck 2: X+LStick up -> loop double ch1 48");
    g.lefty = 0.0f;
    run_col(m, g, 1);
    g.x = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0,
    "deck 2 X release after loop: no Load");
}

// Instant zone jumps: DPad Left/Right (M1/M2), L3, Back, Start on both decks.
static void test_zone_jumps() {
    Mapper m;
    GamepadInput g;
    g.dpad_left = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_VOL && m.active_deck() == 1, "M1/Left -> Vol D1 (deck 1)");
    g = GamepadInput{};
    g.dpad_right = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_PLAY, "M2/Right -> Play D1");
    g = GamepadInput{};
    g.l3 = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_HC1 && m.scratch_deck() == 0 && !m.library_mode(),
          "L3 rising edge -> Hotcue 1 D1");
    g.l3 = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_HC1, "L3 release does not jump again");
    g = GamepadInput{};
    g.back = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_FILTER, "Back -> Filter D1");
    g = GamepadInput{};
    g.start = true;
    run_col(m, g, 1);
    check(m.library_mode() && m.focused() == xboxdj::D1_FILTER && m.active_deck() == 1 &&
              m.last_event() == "LIBRARY D1",
          "Start -> Library Mode D1, focus and deck kept");
    g.start = false;
    run_col(m, g, 1);
    g.start = true;
    run_col(m, g, 1);
    check(!m.library_mode() && m.focused() == xboxdj::D1_FILTER && m.active_deck() == 1 &&
              m.last_event() == "LIBRARY D1",
          "Start again exits Library Mode, focus unchanged");
    g = GamepadInput{};
    run_col(m, g, 1);
    // Deck 2.
    ensure_deck(m, 2);
    g = GamepadInput{};
    g.dpad_left = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL, "M1/Left -> Vol D2");
    g = GamepadInput{};
    g.dpad_right = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_PLAY, "M2/Right -> Play D2");
    g = GamepadInput{};
    g.l3 = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_HC1 && m.scratch_deck() == 0,
          "L3 rising edge -> Hotcue 1 D2");
    g.l3 = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_HC1, "L3 release does not jump again (deck 2)");
    g = GamepadInput{};
    g.back = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_FILTER, "Back -> Filter D2");
    g = GamepadInput{};
    g.start = true;
    run_col(m, g, 1);
    check(m.library_mode() && m.focused() == xboxdj::D2_FILTER && m.active_deck() == 2 &&
              m.last_event() == "LIBRARY D2",
          "Start -> Library Mode D2, focus and deck kept");
    g.start = false;
    run_col(m, g, 1);
    g.start = true;
    run_col(m, g, 1);
    check(!m.library_mode() && m.focused() == xboxdj::D2_FILTER && m.active_deck() == 2,
          "Start again exits Library Mode D2, focus unchanged");
    g = GamepadInput{};
    run_col(m, g, 1);
    // Edge-only: a held zone button jumps exactly once.
    g = GamepadInput{};
    g.dpad_left = true;
    auto evs = run_col(m, g, 5);
    check(evs.empty() && m.focused() == xboxdj::D2_VOL,
    "zone jump is edge-only (held = one jump, silent)");
    // Y jumps to the active deck's Sync node.
    ensure_deck(m, 1);
    g = GamepadInput{};
    g.y = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_SYNC, "Y -> jump to Sync D1");
}

// v3.2: Start/Rew transport node (note 50) wiring, activation, and mirrors.
static void test_start_nodes() {
    check(xboxdj::kNodeCount == 85, "kNodeCount == 85");
    Mapper m;
    // Deck 1 wiring: CUE right -> START; START up -> CUE; START right -> HC1;
    // HC1 left -> START.
    check(walk_to(m, xboxdj::D1_CUE), "walk to Cue D1");
    GamepadInput right;
    right.leftx = 1.0f;
    feed(m, right, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_START, "D1_CUE right -> Start/Rew D1");
    GamepadInput up;
    up.lefty = -1.0f;
    feed(m, up, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_CUE, "D1_START up -> Cue D1");
    feed(m, right, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_START, "back on Start/Rew D1");
    feed(m, right, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_HC1, "D1_START right -> Hc1 D1");
    GamepadInput left;
    left.leftx = -1.0f;
    feed(m, left, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_START, "D1_HC1 left -> Start/Rew D1");
    // A activates the START node: note 50 pulse on ch 0.
    GamepadInput g;
    g.a = true;
    auto evs = run_col(m, g, 2);
    check(has_note(evs, MidiEvent::Type::NoteOn, 0, 50, 127), "A on Start D1 -> NoteOn ch0 50");
    g.a = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOff, 0, 50) == 1,
          "A release -> NoteOff ch0 50");
    // Deck 2: same wiring + mirror taps (RB from D1_START, LB from D2_START).
    check(walk_to(m, xboxdj::D2_CUE), "walk to Cue D2");
    feed(m, right, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D2_START, "D2_CUE right -> Start/Rew D2");
    check(walk_to(m, xboxdj::D1_START), "walk back to Start/Rew D1");
    g = GamepadInput{};
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1); // RB tap: jump fires on release
    check(m.focused() == xboxdj::D2_START, "RB tap on Start D1 -> mirror Start D2");
    g.lb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1); // LB tap: jump fires on release
    check(m.focused() == xboxdj::D1_START, "LB tap on Start D2 -> mirror Start D1");
}

// v3.3: mirror jumps fire on TAP (release), never on press or while held.
static void test_lb_rb_mirror() {
    Mapper m;
    // Master (deck 0): LB tap -> Vol D1, RB tap -> Vol D2.
    check(m.focused() == xboxdj::CROSSFADER, "mirror test starts on Crossfader");
    GamepadInput g;
    g.lb = true;
    run_col(m, g, 2);
    check(m.focused() == xboxdj::CROSSFADER, "LB press alone does not jump (tap-on-release)");
    g = GamepadInput{};
    run_col(m, g, 1); // release -> jump
    check(m.focused() == xboxdj::D1_VOL && m.active_deck() == 1, "LB tap on master -> Vol D1");
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL && m.active_deck() == 2, "RB tap on deck 1 -> mirror Vol D2");
    // Deck 2: LB tap jumps to the mirror; deck 1 stays under LB tap.
    g.lb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_VOL, "LB tap on deck 2 -> mirror Vol D1");
    g.lb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_VOL, "LB tap on deck 1 stays");
    // Deck 1: RB tap jumps to the mirror; deck 2 stays under RB tap.
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL, "RB tap on deck 1 -> mirror Vol D2");
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL, "RB tap on deck 2 stays");
    // Tap-on-release: holding LB never jumps; the release fires it once.
    walk_to(m, xboxdj::D2_CUE);
    g.lb = true;
    run_col(m, g, 5);
    check(m.focused() == xboxdj::D2_CUE, "LB held: no jump while held");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_CUE, "LB release jump D2_CUE -> D1_CUE");
}

// v3.7: LB+RB chord + R3 resets EQ/filter/volume, turns Sync off (note 65),
// and leaves Gain (CC 1) AND Rate (CC 10) untouched.
// The chord latches so bumper releases never mirror-jump.
static void test_bumper_chord_reset() {
    Mapper m;
    ensure_deck(m, 1);
    // Move Gain AND Rate off 64 first. The chord must not touch or emit either.
    check(walk_to(m, xboxdj::D1_GAIN), "walk to Gain D1");
    GamepadInput g;
    g.righty = -1.0f;
    run_col(m, g, 10);
    const int gain1 = m.knob_value(0, 1);
    check(gain1 != 64, "Gain D1 moved off 64 before chord reset");
    check(walk_to(m, xboxdj::D1_RATE), "walk to Rate D1");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10);
    const int rate1 = m.knob_value(0, 10);
    check(rate1 != 64, "Rate D1 moved off 64 before chord reset");
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "walk to HiEq D1");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10); // EQ high up
    walk_to(m, xboxdj::D1_VOL);
    g = GamepadInput{};
    g.righty = 1.0f;
    run_col(m, g, 10); // vol down
    check(m.knob_value(0, 2) != 64 && m.knob_value(0, 7) != 100 &&
              m.knob_value(0, 1) == gain1 && m.knob_value(0, 10) == rate1,
          "deck 1 knobs moved off defaults, Gain & Rate unchanged by the walk");
    // LB+RB chord: held bumpers alone never mirror-jump.
    g = GamepadInput{}; // stick centered: the reset must not be re-twisted
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_VOL, "LB+RB chord held: no mirror jump on press");
    // +R3 rising edge: reset the 5 deck knobs, leave Gain & Rate, pulse syncOff (65), RESET D1.
    g.r3 = true;
    auto evs = run_col(m, g, 2); // frame 1: chord reset; frame 2: held, silent
    check(m.knob_value(0, 2) == 64 && m.knob_value(0, 3) == 64 &&
              m.knob_value(0, 4) == 64 && m.knob_value(0, 5) == 64 &&
              m.knob_value(0, 7) == 100 &&
              m.knob_value(0, 1) == gain1 && m.knob_value(0, 10) == rate1,
          "LB+RB+R3 resets 5 deck 1 knobs (Vol = 100) and leaves Gain & Rate");
    check(cc_values(evs, 0, 1).empty() && cc_values(evs, 0, 10).empty() &&
              cc_values(evs, 0, 2).size() == 1 && cc_values(evs, 0, 3).size() == 1 &&
              cc_values(evs, 0, 4).size() == 1 && cc_values(evs, 0, 5).size() == 1 &&
              cc_values(evs, 0, 7).size() == 1,
          "chord reset force-emits the 5 CCs and does not emit Gain or Rate");
    check(!cc_values(evs, 0, 2).empty() && cc_values(evs, 0, 2).front() == 64 &&
              cc_values(evs, 0, 7).front() == 100,
          "chord reset CC values: knobs 64, Vol 100");
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 65) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 0, 65) == 1,
          "chord reset pulses syncOff (ch0 note 65)");
    check(m.last_event() == "RESET D1", "RESET D1 event recorded");
    // Chord latch: releasing either bumper never mirror-jumps. RB release on
    // deck 1 would normally mirror to Vol D2 — it must stay put.
    g = GamepadInput{};
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1); // hold chord again (R3 released)
    g.rb = false;
    run_col(m, g, 1); // RB release while chord latched: suppressed
    check(m.focused() == xboxdj::D1_VOL, "chord suppresses RB mirror jump");
    g = GamepadInput{};
    run_col(m, g, 1); // LB release: suppressed too; latch clears at frame end
    check(m.focused() == xboxdj::D1_VOL, "chord suppresses LB mirror jump");
    // After both bumpers release, plain taps mirror again.
    walk_to(m, xboxdj::D2_CUE);
    g.lb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_CUE, "mirror taps work again after chord release");
    // Deck 2: chord resets ch1 knobs, leaves Gain & Rate, pulses syncOff; single-node R3 is skipped.
    ensure_deck(m, 2);
    check(walk_to(m, xboxdj::D2_GAIN), "walk to Gain D2");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10);
    const int gain2 = m.knob_value(1, 1);
    check(gain2 != 64, "Gain D2 moved off 64 before chord reset");
    check(walk_to(m, xboxdj::D2_RATE), "walk to Rate D2");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10);
    const int rate2 = m.knob_value(1, 10);
    check(rate2 != 64, "Rate D2 moved off 64 before chord reset");
    check(walk_to(m, xboxdj::D2_EQ_HIGH), "walk to HiEq D2");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10);
    check(m.knob_value(1, 2) != 64 && m.knob_value(1, 1) == gain2 && m.knob_value(1, 10) == rate2,
          "deck 2 knob moved off default");
    g = GamepadInput{}; // stick centered: the reset must not be re-twisted
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    g.r3 = true;
    evs = run_col(m, g, 2);
    check(m.knob_value(1, 2) == 64 && m.knob_value(1, 7) == 100 &&
              m.knob_value(1, 10) == rate2 && m.knob_value(1, 1) == gain2,
          "LB+RB+R3 resets deck 2 knobs and leaves Gain & Rate");
    check(cc_values(evs, 1, 1).empty() && cc_values(evs, 1, 10).empty(),
          "deck 2 chord reset does not emit Gain or Rate");
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 65) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 1, 65) == 1,
          "deck 2 chord reset pulses syncOff (ch1 note 65)");
    check(m.last_event() == "RESET D2", "RESET D2 event recorded");
    // Focused D2_EQ_HIGH would double-emit CC 2 if single-node R3 also fired.
    check(cc_values(evs, 1, 2).size() == 1, "chord frame skips single-node R3 emit");
    // Latch cleared: plain R3 resets the focused knob on the rising edge.
    g = GamepadInput{};
    run_col(m, g, 1);
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 2).size() == 1, "plain R3 still resets after chord");
    g.r3 = false;
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 2).empty(), "R3 release does not emit a second reset");
}

// v3.5: R3 rising edge on a focused hotcue clears it.
// HC1–4 use notes 51..54. HC5–8 are not contiguous and use notes 61..64.
static void test_r3_hotcue_clear() {
    Mapper m;
    struct HcCase { NodeId node; int ch; int note; const char* event; };
    const HcCase cases[] = {
        {xboxdj::D1_HC1, 0, 51, "CLR HC1"},
        {xboxdj::D1_HC2, 0, 52, "CLR HC2"},
        {xboxdj::D1_HC3, 0, 53, "CLR HC3"},
        {xboxdj::D1_HC4, 0, 54, "CLR HC4"},
        {xboxdj::D1_HC5, 0, 61, "CLR HC5"},
        {xboxdj::D1_HC6, 0, 62, "CLR HC6"},
        {xboxdj::D1_HC7, 0, 63, "CLR HC7"},
        {xboxdj::D1_HC8, 0, 64, "CLR HC8"},
        {xboxdj::D2_HC1, 1, 51, "CLR HC1"},
        {xboxdj::D2_HC4, 1, 54, "CLR HC4"},
        {xboxdj::D2_HC5, 1, 61, "CLR HC5"},
        {xboxdj::D2_HC6, 1, 62, "CLR HC6"},
        {xboxdj::D2_HC7, 1, 63, "CLR HC7"},
        {xboxdj::D2_HC8, 1, 64, "CLR HC8"},
    };
    for (const auto& c : cases) {
        check(walk_to(m, c.node), "walk to hotcue node");
        GamepadInput g;
        g.r3 = true;
        auto evs = run_col(m, g, 1); // rising edge fires the clear
        check(count_note(evs, MidiEvent::Type::NoteOn, c.ch, c.note) == 1 &&
                  has_note(evs, MidiEvent::Type::NoteOff, c.ch, c.note, 0),
                  "R3 on hotcue -> single clear pulse On+Off");
        check(m.last_event() == c.event, "hotcue clear event recorded");
        g.r3 = false;
        evs = run_col(m, g, 1);
        check(count_note(evs, MidiEvent::Type::NoteOn, c.ch, c.note) == 0,
              "R3 release does not clear again");
    }
    // R3 on a non-hotcue BTN (Cue) stays silent; chord+R3 on a hotcue does
    // NOT clear (the chord reset takes over).
    walk_to(m, xboxdj::D1_CUE);
    GamepadInput g;
    g.r3 = true;
    auto evs = run_col(m, g, 1);
    check(evs.empty(), "R3 on Cue (non-hotcue BTN) silent");
    walk_to(m, xboxdj::D2_HC2);
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    g.r3 = true;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 52) == 0,
          "LB+RB+R3 on hotcue: chord reset, not hotcue clear");
    check(m.last_event() == "RESET D2", "chord on hotcue records RESET D2");
}

static void test_right_stick() {
    Mapper m;
    // Vertical knob: stick up (-righty) increases, latched 0..127.
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "walk to HiEq D1");
    GamepadInput g;
    g.righty = -1.0f;
    auto evs = run_col(m, g, 10);
    auto vals = cc_values(evs, 0, 2);
    check(!vals.empty() && vals.front() > 64, "vertical knob: up increases (CC emitted)");
    check(m.knob_value(0, 2) == vals.back(), "latch tracks last emitted integer");
    // Latch persists when leaving and returning to the node.
    const int turned = m.knob_value(0, 2);
    feed(m, GamepadInput{}, 1);
    walk_to(m, xboxdj::D1_EQ_MID);
    walk_to(m, xboxdj::D1_EQ_HIGH);
    check(m.knob_value(0, 2) == turned, "latched value persists across navigation");
    // Horizontal knob: +rightx drives it; -righty fallback inside deadzone.
    check(walk_to(m, xboxdj::CROSSFADER), "walk to Crossfader");
    const int x0 = m.knob_value(2, 8);
    g = GamepadInput{};
    g.rightx = 1.0f;
    evs = run_col(m, g, 10);
    check(m.knob_value(2, 8) > x0 && !cc_values(evs, 2, 8).empty(), "horizontal knob: +rightx increases");
    const int x1 = m.knob_value(2, 8);
    g = GamepadInput{};
    g.rightx = 0.0f; // |rightx| < deadzone -> fall back to -righty
    g.righty = -1.0f;
    run_col(m, g, 10);
    check(m.knob_value(2, 8) > x1, "horizontal knob: -righty fallback increases");
    // Right stick NEVER moves the cursor and is silent on [BTN] nodes.
    const NodeId f0 = m.focused();
    g = GamepadInput{};
    g.rightx = 1.0f;
    g.righty = -1.0f;
    run_col(m, g, 20);
    check(m.focused() == f0, "right stick never moves the cursor");
    check(walk_to(m, xboxdj::D1_CUE), "walk to Cue D1 [BTN]");
    g = GamepadInput{};
    g.righty = -1.0f;
    evs = run_col(m, g, 10);
    check(evs.empty(), "right stick on [BTN] emits nothing");
    // Deadzone: tiny deflections emit nothing.
    check(walk_to(m, xboxdj::D1_EQ_MID), "walk to MidEq D1");
    g = GamepadInput{};
    g.righty = -0.10f; // < deadzone 0.12
    evs = run_col(m, g, 10);
    check(evs.empty(), "deadzone gate: tiny deflection silent");
}

static void test_r3_reset() {
    Mapper m;
    check(walk_to(m, xboxdj::D1_VOL), "walk to Vol D1");
    // Turn it away from the default, then R3 force-emits the default.
    GamepadInput g;
    g.righty = 1.0f; // down = decrease
    run_col(m, g, 5);
    check(m.knob_value(0, 7) < 100, "Vol D1 lowered below 100");
    g = GamepadInput{};
    g.r3 = true;
    auto evs = run_col(m, g, 1); // rising edge force-emits
    check(m.knob_value(0, 7) == 100, "R3 resets Vol D1 to 100");
    check(cc_values(evs, 0, 7).size() == 1 && evs[0].data2 == 100,
          "R3 force-emits exactly one CC 100");
    g.r3 = false;
    evs = run_col(m, g, 1);
    check(cc_values(evs, 0, 7).empty(), "R3 release does not emit again");
    // R3 on the crossfader (def 64).
    walk_to(m, xboxdj::CROSSFADER);
    g = GamepadInput{};
    g.rightx = 1.0f;
    run_col(m, g, 10);
    check(m.knob_value(2, 8) != 64, "crossfader moved off default");
    g = GamepadInput{};
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(m.knob_value(2, 8) == 64 && has_note(evs, MidiEvent::Type::ControlChange, 2, 8, 64),
          "R3 resets Crossfader to 64 with forced CC");
    // A focused Gain node still resets on its own. The chord is what skips it.
    walk_to(m, xboxdj::D1_GAIN);
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 8);
    check(m.knob_value(0, 1) != 64, "Gain D1 moved before single-node R3");
    g = GamepadInput{};
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(m.knob_value(0, 1) == 64 && has_note(evs, MidiEvent::Type::ControlChange, 0, 1, 64),
          "R3 on Gain D1 still resets CC 1");
    walk_to(m, xboxdj::D2_GAIN);
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 8);
    check(m.knob_value(1, 1) != 64, "Gain D2 moved before single-node R3");
    g = GamepadInput{};
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(m.knob_value(1, 1) == 64 && has_note(evs, MidiEvent::Type::ControlChange, 1, 1, 64),
          "R3 on Gain D2 still resets CC 1");
    // R3 on a [BTN] node is a no-op.
    walk_to(m, xboxdj::D1_CUE);
    g = GamepadInput{};
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(evs.empty(), "R3 on [BTN] emits nothing");
}

static void test_a_activate() {
    Mapper m;
    check(walk_to(m, xboxdj::D1_PLAY), "walk to Play D1");
    GamepadInput g;
    g.a = true;
    auto evs = run_col(m, g, 2);
    check(has_note(evs, MidiEvent::Type::NoteOn, 0, 36, 127), "A on Play D1 -> NoteOn ch0 36");
    check(m.button_active() && m.active_ch() == 0 && m.active_note() == 36,
          "A hold tracked for HUD");
    // Cursor jumps mid-press (RB tap mirror); release replays NoteOff on ch0.
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    g.a = true; // A stays held
    run_col(m, g, 1); // RB release -> mirror jump mid-press
    check(m.focused() == xboxdj::D2_PLAY, "RB tap mirror mid-press -> Play D2");
    g.a = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOff, 0, 36) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 1, 36) == 0,
          "A NoteOff safety: original (ch, note) always");
    check(!m.button_active(), "button released");
    // A on a [KNOB] node does nothing.
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "walk to HiEq D1");
    g = GamepadInput{};
    g.a = true;
    evs = run_col(m, g, 2);
    check(evs.empty(), "A on [KNOB] emits nothing");
}

static void test_dpad() {
    Mapper m;
    GamepadInput g;
    g.dpad_up = true;
    auto evs = run_col(m, g, 5); // held: edge only
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 44) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 2, 44) == 1,
          "D-pad up: single library-up tap on ch2 44");
    g = GamepadInput{};
    g.dpad_down = true;
    evs = run_col(m, g, 5);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 45) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 2, 45) == 1,
          "D-pad down: single library-down tap on ch2 45");
}

static void test_lt_rt_crossfader() {
    Mapper m;
    // Triggers work from any node and share the CROSSFADER node's latch.
    check(walk_to(m, xboxdj::D1_CUE), "walk to Cue D1");
    const int l0 = m.knob_value(2, 8);
    GamepadInput g;
    g.lt = 1.0f;
    auto evs = run_col(m, g, 10);
    check(!cc_values(evs, 2, 8).empty() && m.knob_value(2, 8) < l0, "LT lowers crossfader");
    g = GamepadInput{};
    g.rt = 1.0f;
    evs = run_col(m, g, 20);
    check(m.knob_value(2, 8) > l0 - 32, "RT raises crossfader back up");
    const int latched = m.knob_value(2, 8);
    // The CROSSFADER node reads the exact same latch.
    check(walk_to(m, xboxdj::CROSSFADER), "walk to Crossfader");
    check(m.knob_value(2, 8) == latched, "crossfader state shared with node");
    // Trigger deadzone: tiny pull is silent.
    g = GamepadInput{};
    g.lt = 0.10f; // < deadzone 0.12
    evs = run_col(m, g, 10);
    check(evs.empty(), "trigger deadzone silent");
}

static void test_json_config() {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "xbox-dj-midi-test-cfg";
    std::filesystem::create_directories(dir);
    const std::filesystem::path p = dir / "config.json";
    {
        std::FILE* f = std::fopen(p.c_str(), "wb");
        std::fputs("{\"deadzone\": 0.2, \"curve\": 2.0, \"relative_step\": 0.05, "
                   "\"nav_threshold\": 0.7, \"nav_initial_delay_ms\": 300, "
                   "\"nav_repeat_ms\": 100}",
                  f);
        std::fclose(f);
        xboxdj::MapperConfig c = xboxdj::load_config(p.string());
        check(std::fabs(c.deadzone - 0.2) < 1e-9, "JSON deadzone");
        check(std::fabs(c.curve - 2.0) < 1e-9, "JSON curve");
        check(std::fabs(c.relative_step - 0.05) < 1e-9, "JSON relative_step");
        check(std::fabs(c.nav_threshold - 0.7) < 1e-9, "JSON nav_threshold");
        check(c.nav_initial_delay_ms == 300, "JSON nav_initial_delay_ms");
        check(c.nav_repeat_ms == 100, "JSON nav_repeat_ms");
    }
    { // Missing file -> v3 defaults.
        xboxdj::MapperConfig c = xboxdj::load_config((dir / "nope.json").string());
        check(std::fabs(c.deadzone - 0.12) < 1e-9 && std::fabs(c.curve - 1.6) < 1e-9 &&
                  std::fabs(c.relative_step - 0.025) < 1e-9,
              "Missing file falls back to defaults");
        check(std::fabs(c.nav_threshold - 0.60) < 1e-9 && c.nav_initial_delay_ms == 380 &&
                  c.nav_repeat_ms == 160,
              "v3 nav defaults 0.60 / 380 / 160");
    }
    { // Out-of-range values -> defaults.
        std::FILE* f = std::fopen(p.c_str(), "wb");
        std::fputs("{\"deadzone\": 5.0, \"nav_threshold\": -1, \"nav_repeat_ms\": 0}", f);
        std::fclose(f);
        xboxdj::MapperConfig c = xboxdj::load_config(p.string());
        check(std::fabs(c.deadzone - 0.12) < 1e-9, "Out-of-range deadzone rejected");
        check(std::fabs(c.nav_threshold - 0.60) < 1e-9, "Out-of-range nav_threshold rejected");
        check(c.nav_repeat_ms == 160, "Out-of-range nav_repeat_ms rejected");
    }
    std::filesystem::remove_all(dir);
}

// v3.4: cue-play latch, bumper-hold override, scratch, and library mode.
static void test_v34() {
    Mapper m;
    check(walk_to(m, xboxdj::D1_CUE), "v34 walk to Cue D1");
    const NodeId cue = m.focused();
    GamepadInput g;
    g.a = true;
    run_col(m, g, 1);
    check(m.button_active() && m.active_note() == 37 && m.focused() == cue, "A holds Cue");
    g.b = true;
    auto evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 55) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 0, 55) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              m.focused() == cue && m.last_event() == "CUE->PLAY D1",
          "A+B cue-play latch D1, no beatloop, no cursor jump");
    g.b = false;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0, "swallowed B stays silent");
    g.dpad_right = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 55) == 1 && m.focused() == cue &&
              m.last_event() == "CUE->PLAY D1",
          "A+M2 cue-play latch, M2 does not jump to Play");
    g = GamepadInput{};
    run_col(m, g, 1);

    // Deck 2 cue-play under RB override, focus stays put.
    check(m.focused() == xboxdj::D1_CUE, "still on Cue D1");
    g.rb = true;
    run_col(m, g, 1);
    check(m.override_deck() == 2 && m.focused() == xboxdj::D1_CUE, "RB override deck 2, focus stays");
    g.a = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 37, 127) && m.focused() == xboxdj::D1_CUE,
          "override A is Cue on deck 2");
    g.dpad_right = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 55) == 1 &&
              m.last_event() == "CUE->PLAY D2" && m.focused() == xboxdj::D1_CUE &&
              m.active_deck() == 1,
          "override cue-play uses the cue channel and does not move focus");
    g = GamepadInput{};
    g.a = true;
    g.rb = true;
    run_col(m, g, 1); // release M2, keep A+RB
    g.dpad_right = false;
    g.b = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 55) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "override A+B cue-play, no beatloop");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_CUE, "used bumper release does not mirror");

    // Override routes the off deck without moving focused_ or active_deck_.
    g.rb = true;
    run_col(m, g, 1);
    g.y = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 38, 127) && m.focused() == xboxdj::D1_CUE &&
              m.active_deck() == 1 && m.y_held(),
          "override Y is Sync on deck 2, no cursor jump");
    g.y = false;
    g.dpad_left = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 43) == 1 && m.focused() == xboxdj::D1_CUE,
          "override M1 is PFL, no volume jump");
    g.dpad_left = false;
    g.dpad_right = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 36) == 1 && m.focused() == xboxdj::D1_CUE,
          "override M2 without Cue A is Play/Pause");
    g.dpad_right = false;
    g.b = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 46, 127) && m.focused() == xboxdj::D1_CUE,
          "override B is beatloop on deck 2");
    g.b = false;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOff, 1, 46) == 1, "override beatloop NoteOff on ch1");
    g.dpad_up = true;
    evs = run_col(m, g, 2);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 39) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 44) == 0,
          "override D-pad Up is hotcue 1, not a library pulse");
    g.dpad_up = false;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOff, 1, 39) == 1, "hotcue NoteOff matches pressed channel");
    g.back = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 41, 127) && m.focused() == xboxdj::D1_CUE,
          "override Back is hotcue 3");
    g.back = false;
    run_col(m, g, 1);
    g.start = true;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::NoteOn, 1, 42, 127) && !m.library_mode(),
          "override Start is hotcue 4, not Library Mode");
    g.start = false;
    run_col(m, g, 1);
    g.x = true;
    run_col(m, g, 1);
    g.x = false;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 1 && m.focused() == xboxdj::D1_CUE,
          "override X tap loads deck 2");
    g.rb = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_CUE && m.override_deck() == 0,
          "RB release after use does not mirror");

    // LB override + X hold loop size, right stick still turns the focused knob.
    check(walk_to(m, xboxdj::D1_VOL), "v34 walk to Vol D1");
    const int vol0 = m.knob_value(0, 7);
    g = GamepadInput{};
    g.lb = true;
    run_col(m, g, 1);
    check(m.override_deck() == 1 && m.focused() == xboxdj::D1_VOL, "LB override deck 1");
    g.x = true;
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 48) == 1 && m.focused() == xboxdj::D1_VOL,
          "override X+LStick loop-doubles deck 1, cursor frozen");
    g.x = false;
    g.lefty = 0.0f;
    g.righty = 0.40f; // inside the 0.45 engage radius, and the gate still freezes knobs
    evs = run_col(m, g, 4);
    check(m.knob_value(0, 7) == vol0 && m.scratch_deck() == 0 &&
              m.focused() == xboxdj::D1_VOL &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 0,
          "bumper hold freezes the knob; radius 0.40 does not scratch");
    g = GamepadInput{};
    run_col(m, g, 1);

    // Bumper + circular stick. SDL +y is down, so CCW decreases atan2 and
    // is forward (CC 11 > 64). One 0.3 rad step is trunc(0.3*128/(2*pi)) = 6.
    const NodeId before = m.focused();
    const double kR = 0.8;
    const double kStep = 0.3;
    auto place = [&](GamepadInput& stick, int which, double theta, double radius) {
        const float x = static_cast<float>(radius * std::cos(theta));
        const float y = static_cast<float>(radius * std::sin(theta));
        if (which == 1) {
            stick.leftx = x;
            stick.lefty = y;
        } else {
            stick.rightx = x;
            stick.righty = y;
        }
    };
    g = GamepadInput{};
    g.rb = true;
    place(g, 2, 0.0, kR);
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 2 && count_note(evs, MidiEvent::Type::NoteOn, 1, 56) == 1 &&
              cc_values(evs, 1, 11).empty() && m.last_event() == "SCRATCH D2" &&
              m.focused() == before,
          "RB + rim engages scratch D2 with no tick");
    double theta = -kStep;
    place(g, 2, theta, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).size() == 1 && cc_values(evs, 1, 11).front() == 70,
          "RB+CCW emits CC 11 = 70 (forward)");
    theta -= kStep;
    place(g, 2, theta, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).size() == 1 && cc_values(evs, 1, 11).front() == 70,
          "constant-speed next frame emits CC 70 again");
    theta += kStep;
    place(g, 2, theta, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).size() == 1 && cc_values(evs, 1, 11).front() < 64,
          "CW step emits CC 11 < 64 (rewind)");
    // Center drops the angle. The opposite rim reseeds without a spring-back.
    g.rightx = 0.0f;
    g.righty = 0.0f;
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).empty() && m.scratch_deck() == 2,
          "center hysteresis emits no reverse CC");
    place(g, 2, theta + 3.14159265358979323846, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).empty() && m.scratch_deck() == 2,
          "opposite rim reseeds the angle with no discontinuity");
    place(g, 2, theta + 3.14159265358979323846 - kStep, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 11).size() == 1 && cc_values(evs, 1, 11).front() == 70,
          "small step after reseed emits only that delta");
    // X loop size ends scratch and wins the frame.
    g.x = true;
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 0 && count_note(evs, MidiEvent::Type::NoteOff, 1, 56) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 48) == 1 &&
              cc_values(evs, 1, 11).empty() && m.focused() == before,
          "X loop size ends scratch, then loop-doubles, with no scratch CC");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == before, "used bumper release does not mirror after scratch");

    // LB + left stick scratches deck 1. A pure bumper tap still mirrors.
    g.lb = true;
    place(g, 1, 0.0, kR);
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 1 && count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 1 &&
              m.last_event() == "SCRATCH D1" && m.focused() == before,
          "LB + left stick engages scratch D1");
    place(g, 1, -kStep, kR);
    evs = run_col(m, g, 1);
    check(cc_values(evs, 0, 11).size() == 1 && cc_values(evs, 0, 11).front() > 64,
          "LB+CCW left stick is forward on deck 1");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 0 && count_note(evs, MidiEvent::Type::NoteOff, 0, 56) == 1 &&
              m.focused() == before,
          "LB release ends scratch and does not mirror");
    g.rb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL && m.scratch_deck() == 0,
          "pure RB tap still mirrors");
    g.lb = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.focused() == before, "pure LB tap mirrors back");

    // LB+RB+R3 never scratches, and a centered L3 is only the HC1 jump.
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "v35 walk to HiEq D1");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 6);
    const int eq = m.knob_value(0, 2);
    check(eq != 64, "eq moved before chord");
    g = GamepadInput{};
    g.lb = true;
    g.rb = true;
    g.rightx = 1.0f;
    run_col(m, g, 1);
    check(m.scratch_deck() == 0, "both bumpers do not scratch");
    g.r3 = true;
    evs = run_col(m, g, 1);
    check(m.last_event() == "RESET D1" && m.scratch_deck() == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 56) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 0 &&
              m.knob_value(0, 2) == 64 && m.focused() == xboxdj::D1_EQ_HIGH,
          "LB+RB+R3 resets immediately and never scratches");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(cc_values(evs, 0, 2).empty() && m.focused() == xboxdj::D1_EQ_HIGH,
          "chord release is not a second reset");
    g.l3 = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_HC1 && m.scratch_deck() == 0,
          "centered L3 rising edge jumps to Hotcue 1");

    // v3.6: 3-stage library (Tracks -> Sidebar -> off, then Deck Pick).
    check(walk_to(m, xboxdj::D2_FILTER), "v36 walk to Filter D2");
    check(m.active_deck() == 2, "deck 2 active before library");
    g = GamepadInput{};
    g.start = true;
    evs = run_col(m, g, 1);
    check(m.library_mode() && m.library_stage() == 2 && m.library_target_deck() == 2 &&
              m.focused() == xboxdj::D2_FILTER && m.active_deck() == 2 &&
              m.last_event() == "LIBRARY D2" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 48) == 1,
          "Start enters Tracks (ch2 note 48, LIBRARY D2)");
    g = GamepadInput{};
    g.lt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 2,
          "LT crossfader stays live in Tracks");
    g = GamepadInput{};
    g.rt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 2,
          "RT crossfader stays live in Tracks");
    g = GamepadInput{};
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 44) == 1 &&
              m.focused() == xboxdj::D2_FILTER && m.library_stage() == 2,
          "Tracks stick up is ch2 note 44");
    g.lefty = 0.0f;
    run_col(m, g, 1);
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 48) == 1 &&
              m.library_stage() == 2 && m.focused() == xboxdj::D2_FILTER,
          "Tracks stick right refocuses tracks (ch2 note 48)");
    g.leftx = 0.0f;
    run_col(m, g, 1);
    g = GamepadInput{};
    g.dpad_down = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 45) == 1 &&
              m.focused() == xboxdj::D2_FILTER && m.library_stage() == 2,
          "Tracks D-pad down is ch2 note 45");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.dpad_left = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_VOL && m.library_stage() == 2,
          "M1 outside DeckPick still jumps to Volume");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.back = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_FILTER && m.library_stage() == 2,
          "Back returns to Filter inside library");
    const int filt = m.knob_value(1, 5);
    g = GamepadInput{};
    g.righty = -1.0f;
    evs = run_col(m, g, 5);
    check(evs.empty() && m.knob_value(1, 5) == filt, "right stick gated off in library");
    g = GamepadInput{};
    g.y = true;
    run_col(m, g, 1);
    check(!m.y_held() && m.focused() == xboxdj::D2_FILTER, "Y gated off in library");
    g = GamepadInput{};
    g.x = true;
    run_col(m, g, 1);
    g.x = false;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 && m.library_mode(),
          "X gated off in library");
    g = GamepadInput{};
    g.b = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 1 && m.last_event() == "LIBRARY SIDEBAR" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 49) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "B from Tracks opens Sidebar (ch2 note 49) without a beatloop");
    g = GamepadInput{};
    g.lt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 1,
          "LT crossfader stays live in Sidebar");
    g = GamepadInput{};
    g.rt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 1,
          "RT crossfader stays live in Sidebar");
    g = GamepadInput{};
    g.leftx = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 51) == 1 && m.library_stage() == 1,
          "Sidebar stick left collapses (ch2 note 51)");
    g.leftx = 0.0f;
    run_col(m, g, 1);
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 52) == 1 && m.library_stage() == 1,
          "Sidebar stick right expands (ch2 note 52)");
    g = GamepadInput{};
    g.b = true;
    evs = run_col(m, g, 1);
    check(!m.library_mode() && m.library_stage() == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "B from Sidebar exits with no beatloop");
    evs = run_col(m, g, 1);
    check(!m.library_mode() && count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "held B after library exit does not start a beatloop");
    g = GamepadInput{};
    run_col(m, g, 1);

    g.start = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 2 && m.last_event() == "LIBRARY D2" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 48) == 1,
          "Start re-enters Tracks");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.b = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 1 && count_note(evs, MidiEvent::Type::NoteOn, 2, 49) == 1,
          "B returns to Sidebar");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 2 && m.last_event() == "LIBRARY TRACKS" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 50) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0 &&
              m.focused() == xboxdj::D2_FILTER,
          "Sidebar A opens Tracks (ch2 note 50) and does not load");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 3 && m.last_event() == "PICK DECK" &&
              m.library_target_deck() == 2 && m.active_deck() == 2 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0 &&
              m.focused() == xboxdj::D2_FILTER,
          "Tracks A opens Deck Pick and does not load");
    g = GamepadInput{};
    g.lt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 3,
          "LT crossfader stays live in Deck Pick");
    g = GamepadInput{};
    g.rt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty() && m.library_stage() == 3,
          "RT crossfader stays live in Deck Pick");
    g = GamepadInput{};
    g.leftx = -1.0f;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 1 && m.library_stage() == 3,
          "Deck Pick stick left selects deck 1 with no MIDI");
    g.leftx = 0.0f;
    run_col(m, g, 1);
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 2 && m.focused() == xboxdj::D2_FILTER,
          "Deck Pick stick right selects deck 2 with no MIDI");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.lb = true;
    run_col(m, g, 1);
    g.lb = false;
    run_col(m, g, 1);
    check(m.library_stage() == 3 && m.active_deck() == 1 && m.library_target_deck() == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "LB tap in Deck Pick selects deck 1 without moving focus");
    g.rb = true;
    run_col(m, g, 1);
    g.rb = false;
    run_col(m, g, 1);
    check(m.library_stage() == 3 && m.active_deck() == 2 && m.library_target_deck() == 2 &&
              m.focused() == xboxdj::D2_FILTER,
          "RB tap in Deck Pick selects deck 2 without moving focus");
    g = GamepadInput{};
    g.dpad_left = true;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 1 && m.focused() == xboxdj::D2_FILTER,
          "M1 in Deck Pick selects deck 1 and does not jump to Volume");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.dpad_right = true;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 2 && m.focused() == xboxdj::D2_FILTER,
          "M2 in Deck Pick selects deck 2 and does not jump to Play");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.dpad_up = true;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 1 && m.library_stage() == 3,
          "D-pad up in Deck Pick toggles the deck and does not scroll");
    g = GamepadInput{};
    g.righty = -1.0f;
    evs = run_col(m, g, 3);
    check(evs.empty() && m.library_stage() == 3, "right stick stays gated in Deck Pick");
    g = GamepadInput{};
    g.b = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 2 && m.last_event() == "LIBRARY TRACKS" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 48) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "B from Deck Pick returns to Tracks (ch2 note 48)");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 3 && m.last_event() == "PICK DECK" &&
              m.library_target_deck() == m.active_deck() &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0,
          "A from Tracks reopens Deck Pick and still does not load");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.leftx = -1.0f;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 1, "stick left picks deck 1 again");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 1);
    check(!m.library_mode() && m.library_stage() == 0 && m.active_deck() == 1 &&
              m.last_event() == "LOAD D1" &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "Deck Pick A loads deck 1 (ch0 note 44) and exits");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.start = true;
    evs = run_col(m, g, 1);
    check(m.library_stage() == 2 && m.library_target_deck() == 1 &&
              m.last_event() == "LIBRARY D1" &&
              count_note(evs, MidiEvent::Type::NoteOn, 2, 48) == 1,
          "Start enters Tracks on deck 1");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    run_col(m, g, 1);
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.library_stage() == 3 && m.library_target_deck() == 1, "deck 1 Deck Pick is armed");
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(evs.empty() && m.library_target_deck() == 2, "stick right picks deck 2");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 1);
    check(!m.library_mode() && m.active_deck() == 2 && m.last_event() == "LOAD D2" &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "Deck Pick A loads deck 2 (ch1 note 44) and exits");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(walk_to(m, xboxdj::CROSSFADER), "graph walk still reaches Crossfader after library");

    // Hotcues 5–8 sit under 1–4. Play's right edge enters the row; A holds the note.
    check(walk_to(m, xboxdj::D1_PLAY), "v35 walk to Play D1");
    g = GamepadInput{};
    g.leftx = 1.0f;
    feed(m, g, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_HC5, "D1_PLAY right -> Hc5 D1");
    g.leftx = -1.0f;
    feed(m, g, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_PLAY, "D1_HC5 left -> Play D1");
    const NodeId hc_down[][2] = {
        {xboxdj::D1_HC1, xboxdj::D1_HC5}, {xboxdj::D1_HC2, xboxdj::D1_HC6},
        {xboxdj::D1_HC3, xboxdj::D1_HC7}, {xboxdj::D1_HC4, xboxdj::D1_HC8},
        {xboxdj::D2_HC1, xboxdj::D2_HC5}, {xboxdj::D2_HC2, xboxdj::D2_HC6},
        {xboxdj::D2_HC3, xboxdj::D2_HC7}, {xboxdj::D2_HC4, xboxdj::D2_HC8},
    };
    bool down_ok = true;
    for (const auto& pair : hc_down) {
        if (!walk_to(m, pair[0])) down_ok = false;
        GamepadInput down;
        down.lefty = 1.0f;
        feed(m, down, 1);
        feed(m, GamepadInput{}, 1);
        if (m.focused() != pair[1]) down_ok = false;
    }
    check(down_ok, "HC1-4 down -> HC5-8 on both decks");
    check(walk_to(m, xboxdj::D1_HC5), "v35 walk to Hc5 D1");
    g = GamepadInput{};
    g.lefty = -1.0f;
    feed(m, g, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_HC1, "D1_HC5 up -> Hc1 D1");
    check(walk_to(m, xboxdj::D1_HC8), "v35 walk to Hc8 D1");
    g.lefty = 0.0f;
    g.leftx = 1.0f;
    feed(m, g, 1);
    feed(m, GamepadInput{}, 1);
    check(m.focused() == xboxdj::D1_RATE, "D1_HC8 right -> Rate D1");
    const NodeId hc_hold[] = {xboxdj::D1_HC5, xboxdj::D1_HC6, xboxdj::D1_HC7, xboxdj::D1_HC8,
                              xboxdj::D2_HC5, xboxdj::D2_HC6, xboxdj::D2_HC7, xboxdj::D2_HC8};
    bool hold_ok = true;
    for (int i = 0; i < 8; ++i) {
        if (!walk_to(m, hc_hold[i])) hold_ok = false;
        const int ch = i < 4 ? 0 : 1;
        const int note = 57 + (i % 4);
        GamepadInput a;
        a.a = true;
        auto on = run_col(m, a, 1);
        a.a = false;
        auto off = run_col(m, a, 1);
        if (count_note(on, MidiEvent::Type::NoteOn, ch, note) != 1 ||
            count_note(off, MidiEvent::Type::NoteOff, ch, note) != 1)
            hold_ok = false;
    }
    check(hold_ok, "A hold/release on HC5-8 emits notes 57-60");
    check(xboxdj::kNodeCount == 85, "v4.0 has 85 nodes");
    // In 2-deck mode, exactly 45 nodes are reachable from CROSSFADER.
    {
        Mapper m2;
        std::unordered_set<NodeId> seen{xboxdj::CROSSFADER};
        std::queue<NodeId> q;
        q.push(xboxdj::CROSSFADER);
        while (!q.empty()) {
            const NodeId cur = q.front();
            q.pop();
            const int dirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& d : dirs) {
                const NodeId nxt = m2.neighbor(cur, d[0] != 0 ? 1 : 2, d[0] != 0 ? d[0] : d[1]);
                if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                    q.push(nxt);
                }
            }
        }
        check(seen.size() == 45, "2-deck mode reaches exactly 45 nodes from CROSSFADER");
    }
}

// v3.7: LB+RB+RightStick dual-volume lever swap (default 12x rate) and X+B/X+A drop-cut combos.
static void test_v37() {
    Mapper m;
    // Focus a non-volume, non-EQ knob (Gain D1) and verify LB+RB+RStick does NOT turn it,
    // freezes Left Stick nav & X-loop sizing, and drives D1_VOL/D2_VOL oppositely.
    check(walk_to(m, xboxdj::D1_GAIN), "v37 walk to Gain D1");
    const int gain0 = m.knob_value(0, 1);
    const int d1_0 = m.knob_value(0, 7); // 100
    const int d2_0 = m.knob_value(1, 7); // 100
    // 1. Horizontal right: D2_VOL rises, D1_VOL drops at 12x rate (~38.1 units/frame).
    GamepadInput g;
    g.lb = true;
    g.rb = true;
    g.rightx = 1.0f;
    g.leftx = -1.0f; // must be frozen
    auto evs = run_col(m, g, 3);
    check(m.vol_swap_active() && m.dual_swap_target() == xboxdj::DualSwapTarget::Vol &&
              m.dual_swap_cc() == 7,
          "vol_swap_active() true while LB+RB held on non-EQ node");
    check(m.focused() == xboxdj::D1_GAIN, "LB+RB freezes Left Stick nav");
    check(m.knob_value(0, 1) == gain0 && cc_values(evs, 0, 1).empty(),
          "LB+RB does not turn focused Gain knob");
    const int d1_h = m.knob_value(0, 7);
    const int d2_h = m.knob_value(1, 7);
    // 3 frames * 0.025 * 127 * 12 = 114.3 units: D1 drops from 100 to 0, D2 clamps at 127.
    check(d1_h == 0 && d2_h == 127 && d1_h < d1_0 && d2_h > d2_0 &&
              !cc_values(evs, 0, 7).empty() && !cc_values(evs, 1, 7).empty(),
          "LB+RB+RightStick right slams D1_VOL to 0 (12x rate) and D2_VOL to 127");
    // 2. Vertical up while active deck 1: raises D1_VOL, lowers D2_VOL.
    g = GamepadInput{};
    g.lb = true;
    g.rb = true;
    g.righty = -1.0f;
    g.x = true;
    g.lefty = -1.0f; // X loop size must also stay frozen during LB+RB
    evs = run_col(m, g, 4);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 48) == 0,
          "LB+RB freezes X loop sizing");
    check(m.knob_value(0, 7) > d1_h && m.knob_value(1, 7) < d2_h,
          "LB+RB+RightStick up raises active deck (D1) Vol and lowers D2 Vol");
    // Vertical up while active deck 2: raises D2_VOL, lowers D1_VOL.
    g = GamepadInput{};
    run_col(m, g, 1); // release bumpers (chord suppresses mirror)
    check(!m.vol_swap_active() && !m.dual_swap_active(),
          "vol_swap_active() false after bumper release");
    check(m.focused() == xboxdj::D1_GAIN, "LB+RB release suppresses mirror jump");
    ensure_deck(m, 2);
    const int d1_pre2 = m.knob_value(0, 7);
    const int d2_pre2 = m.knob_value(1, 7);
    g = GamepadInput{};
    g.lb = true;
    g.rb = true;
    g.righty = -1.0f;
    run_col(m, g, 3);
    check(m.knob_value(1, 7) > d2_pre2 && m.knob_value(0, 7) < d1_pre2,
          "LB+RB+RightStick up on deck 2 raises D2 Vol and lowers D1 Vol");
    g = GamepadInput{};
    run_col(m, g, 1);

    // 3. X+B Drop Cut -> Play other deck (from Deck 1 to Deck 2).
    check(walk_to(m, xboxdj::D1_VOL), "v37 walk to Vol D1");
    // Move crossfader off 64 so drop_cut must center it.
    g = GamepadInput{};
    g.lt = 1.0f;
    run_col(m, g, 5);
    check(m.knob_value(2, 8) != 64, "crossfader moved off center before drop cut");
    g = GamepadInput{};
    g.x = true;
    run_col(m, g, 1);
    g.b = true;
    evs = run_col(m, g, 2);
    check(m.knob_value(0, 7) == 0 && m.knob_value(1, 7) == 100 && m.knob_value(2, 8) == 64,
          "X+B sets D1_VOL=0, D2_VOL=100, crossfader=64");
    check(cc_values(evs, 0, 7).size() == 1 && cc_values(evs, 0, 7).front() == 0 &&
              cc_values(evs, 1, 7).size() == 1 && cc_values(evs, 1, 7).front() == 100 &&
              cc_values(evs, 2, 8).size() == 1 && cc_values(evs, 2, 8).front() == 64,
          "X+B emits CC7 swap and CC8=64");
    check(count_note(evs, MidiEvent::Type::NoteOn, 1, 66) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 1, 66) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "X+B pulses ch1 note 66 (dropCutPlay) and suppresses beatloop");
    check(m.focused() == xboxdj::D2_VOL && m.active_deck() == 2 &&
              m.last_event() == "DROP->D2",
          "X+B mirrors focus to D2_VOL, active_deck=2, DROP->D2");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0,
          "X release after X+B suppresses Track Load (note 44)");

    // 4. X+A Drop Cut -> Hotcue 1 + Play other deck (from Deck 2 to Deck 1).
    g = GamepadInput{};
    g.x = true;
    run_col(m, g, 1);
    g.a = true;
    evs = run_col(m, g, 2);
    check(m.knob_value(1, 7) == 0 && m.knob_value(0, 7) == 100 && m.knob_value(2, 8) == 64,
          "X+A sets D2_VOL=0, D1_VOL=100, crossfader=64");
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 67) == 1 &&
              count_note(evs, MidiEvent::Type::NoteOff, 0, 67) == 1 &&
              !m.button_active(),
          "X+A pulses ch0 note 67 (dropCutHotcue1) and does not hold A");
    check(m.focused() == xboxdj::D1_VOL && m.active_deck() == 1 &&
              m.last_event() == "DROP HC1 D1",
          "X+A mirrors focus to D1_VOL, active_deck=1, DROP HC1 D1");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 44) == 0,
          "X release after X+A suppresses Track Load (note 44)");
}

// v3.8: true relative tempo/rate lever on D1_RATE / D2_RATE (CC 10).
static void test_v38_relative_rate() {
    for (int d = 0; d < 2; ++d) {
        Mapper m;
        const NodeId node = (d == 0) ? xboxdj::D1_RATE : xboxdj::D2_RATE;
        const std::string tag = (d == 0) ? "D1_RATE" : "D2_RATE";
        check(walk_to(m, node), "v38 walk to " + tag);

        // Sustained righty > 0 emits repeated non-dedup CC 10 < 64 (never 64).
        GamepadInput g;
        g.righty = 1.0f;
        auto down_evs = run_col(m, g, 6);
        auto down_vals = cc_values(down_evs, d, 10);
        bool all_lt64 = !down_vals.empty();
        bool has_repeat = false;
        for (std::size_t i = 0; i < down_vals.size(); ++i) {
            if (down_vals[i] >= 64) all_lt64 = false;
            if (i > 0 && down_vals[i] == down_vals[i - 1]) has_repeat = true;
        }
        check(down_vals.size() >= 4 && all_lt64 && has_repeat,
              "v38 " + tag + " righty>0 emits repeated CC10 < 64 (never 64)");

        // Release clears accumulator cleanly (no emission).
        auto rel = run_col(m, GamepadInput{}, 2);
        check(cc_values(rel, d, 10).empty(), "v38 " + tag + " release silent");

        // Sustained righty < 0 emits repeated non-dedup CC 10 > 64 (never 64).
        g = GamepadInput{};
        g.righty = -1.0f;
        auto up_evs = run_col(m, g, 6);
        auto up_vals = cc_values(up_evs, d, 10);
        bool all_gt64 = !up_vals.empty();
        bool up_repeat = false;
        for (std::size_t i = 0; i < up_vals.size(); ++i) {
            if (up_vals[i] <= 64) all_gt64 = false;
            if (i > 0 && up_vals[i] == up_vals[i - 1]) up_repeat = true;
        }
        check(up_vals.size() >= 4 && all_gt64 && up_repeat,
              "v38 " + tag + " righty<0 emits repeated CC10 > 64 (never 64)");

        // Gentle nudge accumulates sub-tick fractions across frames and clears on release.
        run_col(m, GamepadInput{}, 1);
        g = GamepadInput{};
        g.righty = 0.25f; // sub-tick per frame: (0.25-0.12)/0.88^1.6 * 3.175 ~= 0.149/frame
        auto f1 = cc_values(run_col(m, g, 1), d, 10);
        auto f_more = cc_values(run_col(m, g, 12), d, 10);
        check(f1.empty() && !f_more.empty() && f_more.front() == 63,
              "v38 " + tag + " gentle nudge accumulates sub-tick fractions to CC10=63");
        run_col(m, GamepadInput{}, 1); // clears residual accumulator
        auto after_clear = cc_values(run_col(m, g, 1), d, 10);
        check(after_clear.empty(),
              "v38 " + tag + " release clears rate_accum_ (fresh single gentle frame silent)");
        run_col(m, GamepadInput{}, 1);

        // Move off center, verify LB+RB+R3 does NOT emit CC 10 and preserves drift.
        g = GamepadInput{};
        g.righty = -1.0f;
        run_col(m, g, 10);
        const int drifted = m.knob_value(d, 10);
        check(drifted != 64, "v38 " + tag + " cumulative drift tracked off 64");
        g = GamepadInput{};
        g.lb = true;
        g.rb = true;
        run_col(m, g, 1);
        g.r3 = true;
        auto chord_evs = run_col(m, g, 1);
        check(cc_values(chord_evs, d, 10).empty() && m.knob_value(d, 10) == drifted,
              "v38 " + tag + " LB+RB+R3 preserves knob_value and omits CC10");
        run_col(m, GamepadInput{}, 1);

        // Plain R3 emits explicit CC 10 = 64 reset and restores knob_value to 64.
        g = GamepadInput{};
        g.r3 = true;
        auto rst_vals = cc_values(run_col(m, g, 1), d, 10);
        check(rst_vals.size() == 1 && rst_vals.front() == 64 && m.knob_value(d, 10) == 64,
              "v38 " + tag + " R3 emits CC10=64 and resets knob_value to 64");
    }
}

// v3.9: 2-Player B2B + 4-Deck mode (P1 Left: LB=D3 / RB=D1; P2 Right: LB=D2 / RB=D4).
static void test_v39_2p_4deck() {
    Mapper p1(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Left);
    Mapper p2(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Right);

    // 1. Initial sides, active decks, labels, and MIDI channels.
    check(p1.side() == xboxdj::PlayerSide::Left && p1.active_deck() == 1 &&
              p1.focused() == xboxdj::D1_VOL && p1.focused_channel() == 0 &&
              p1.focused_id_str() == "D1_VOL" && p1.lb_deck() == 3 && p1.rb_deck() == 1,
          "v39 P1 starts on D1_VOL (ch0), LB=D3, RB=D1");
    check(p2.side() == xboxdj::PlayerSide::Right && p2.active_deck() == 2 &&
              p2.focused() == xboxdj::D2_VOL && p2.focused_channel() == 1 &&
              p2.focused_id_str() == "D2_VOL" && p2.lb_deck() == 2 && p2.rb_deck() == 4,
          "v39 P2 starts on D2_VOL (ch1), LB=D2, RB=D4");

    // 2. Side isolation: P1 cannot cross right into D2 or down into Crossfader.
    {
        GamepadInput g;
        g.leftx = 1.0f;
        run_col(p1, g, 3);
        check(p1.focused() == xboxdj::D1_VOL, "v39 P1 clamped from crossing right into D2");
        g = GamepadInput{};
        g.lefty = 1.0f;
        run_col(p1, g, 3);
        check(p1.focused() == xboxdj::D1_VOL, "v39 P1 clamped from crossing down into Crossfader");
        run_col(p1, GamepadInput{}, 1);
    }

    // 3. P2 side isolation + clean bridge over Master panel (D2_EQ_HIGH <-> D2_CUE).
    {
        GamepadInput g;
        g.leftx = -1.0f;
        run_col(p2, g, 3);
        check(p2.focused() == xboxdj::D2_VOL, "v39 P2 clamped from crossing left into D1");
        run_col(p2, GamepadInput{}, 1);
        g = GamepadInput{};
        g.leftx = 1.0f; // D2_VOL -> D2_EQ_LOW
        run_col(p2, g, 1);
        check(p2.focused() == xboxdj::D2_EQ_LOW, "v39 P2 steps right D2_VOL -> D2_EQ_LOW");
        run_col(p2, GamepadInput{}, 1);
        g = GamepadInput{};
        g.leftx = 1.0f; // D2_EQ_LOW -> bridges over Master -> D2_PLAY
        run_col(p2, g, 1);
        check(p2.focused() == xboxdj::D2_PLAY, "v39 P2 bridges right over Master to D2_PLAY");
        run_col(p2, GamepadInput{}, 1);
        g = GamepadInput{};
        g.lefty = -1.0f; // D2_PLAY -> D2_CUE
        run_col(p2, g, 1);
        check(p2.focused() == xboxdj::D2_CUE, "v39 P2 steps up to D2_CUE");
        run_col(p2, GamepadInput{}, 1);
        g = GamepadInput{};
        g.leftx = -1.0f; // D2_CUE -> bridges over Master -> D2_EQ_HIGH
        run_col(p2, g, 1);
        check(p2.focused() == xboxdj::D2_EQ_HIGH, "v39 P2 bridges left over Master to D2_EQ_HIGH");
        run_col(p2, GamepadInput{}, 1);
    }

    // 4. LB/RB same-side deck switch with focus preservation & ch3/ch4 MIDI emission.
    {
        // P1 navigates to D1_EQ_LOW, taps LB -> switches to D3 keeping relative EQ_LOW focus.
        GamepadInput g;
        g.leftx = -1.0f;
        run_col(p1, g, 1);
        check(p1.focused() == xboxdj::D1_EQ_LOW, "v39 P1 on D1_EQ_LOW before LB tap");
        run_col(p1, GamepadInput{}, 1);

        g = GamepadInput{};
        g.lb = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1); // release LB -> tap
        check(p1.active_deck() == 3 && p1.focused() == xboxdj::D1_EQ_LOW &&
                  p1.focused_channel() == 3 && p1.focused_id_str() == "D3_EQ_LOW" &&
                  p1.focused_label() == "LoEq D3",
              "v39 P1 LB tap switches to D3 (ch3) preserving EQ_LOW focus");

        // Turning knob emits on ch 3 (Deck 3), leaving ch 0 (Deck 1) untouched.
        const int d1_lo0 = p1.knob_value(0, 4);
        g = GamepadInput{};
        g.righty = -1.0f;
        auto evs = run_col(p1, g, 3);
        check(!cc_values(evs, 3, 4).empty() && cc_values(evs, 0, 4).empty() &&
                  p1.knob_value(0, 4) == d1_lo0 && p1.knob_value(3, 4) > 64,
              "v39 P1 knob turn on D3 emits ch3 CC4 without touching D1 ch0");
        run_col(p1, GamepadInput{}, 1);

        // Tap RB -> switches back to D1 (ch0) preserving EQ_LOW focus.
        g = GamepadInput{};
        g.rb = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        check(p1.active_deck() == 1 && p1.focused() == xboxdj::D1_EQ_LOW &&
                  p1.focused_channel() == 0 && p1.focused_id_str() == "D1_EQ_LOW",
              "v39 P1 RB tap switches back to D1 (ch0) preserving EQ_LOW focus");

        // P2 on D2_EQ_HIGH: tap RB -> switches to D4 (ch4) preserving EQ_HIGH focus.
        g = GamepadInput{};
        g.rb = true;
        run_col(p2, g, 1);
        run_col(p2, GamepadInput{}, 1);
        check(p2.active_deck() == 4 && p2.focused() == xboxdj::D2_EQ_HIGH &&
                  p2.focused_channel() == 4 && p2.focused_id_str() == "D4_EQ_HIGH" &&
                  p2.focused_label() == "HiEq D4",
              "v39 P2 RB tap switches to D4 (ch4) preserving EQ_HIGH focus");

        // P2 turns HiEq on D4 -> emits ch4 CC2 without touching ch1.
        g = GamepadInput{};
        g.righty = -1.0f;
        auto ev2 = run_col(p2, g, 3);
        check(!cc_values(ev2, 4, 2).empty() && cc_values(ev2, 1, 2).empty(),
              "v39 P2 knob turn on D4 emits ch4 CC2 without touching D2 ch1");
        run_col(p2, GamepadInput{}, 1);

        // P2 taps LB -> switches back to D2 (ch1).
        g = GamepadInput{};
        g.lb = true;
        run_col(p2, g, 1);
        run_col(p2, GamepadInput{}, 1);
        check(p2.active_deck() == 2 && p2.focused_channel() == 1 &&
                  p2.focused_id_str() == "D2_EQ_HIGH",
              "v39 P2 LB tap switches back to D2 (ch1) preserving EQ_HIGH focus");
    }

    // 5. Mid-hold NoteOff safety & release_all_holds() on disconnect.
    {
        // P1 jumps M2 -> Play, steps up -> Cue, holds A (ch0 note 37), then release_all_holds.
        GamepadInput g;
        g.dpad_right = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        g = GamepadInput{};
        g.lefty = -1.0f;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        check(p1.focused() == xboxdj::D1_CUE, "v39 P1 on D1_CUE");
        g = GamepadInput{};
        g.a = true;
        auto on = run_col(p1, g, 1);
        check(count_note(on, MidiEvent::Type::NoteOn, 0, 37) == 1 && p1.button_active(),
              "v39 P1 A hold emits ch0 note 37 NoteOn");
        // Tap LB mid-hold -> switches to D3, then release A -> NoteOff MUST go to ch0!
        g.lb = true;
        run_col(p1, g, 1);
        g.lb = false;
        run_col(p1, g, 1);
        check(p1.active_deck() == 3, "v39 P1 switched to D3 while holding A");
        g.a = false;
        auto off = run_col(p1, g, 1);
        check(count_note(off, MidiEvent::Type::NoteOff, 0, 37) == 1 &&
                  count_note(off, MidiEvent::Type::NoteOff, 3, 37) == 0,
              "v39 mid-hold deck switch still sends NoteOff to original ch0");

        // Hold A on D3_CUE (ch3 note 37), then disconnect via release_all_holds().
        g = GamepadInput{};
        g.a = true;
        auto on3 = run_col(p1, g, 1);
        check(count_note(on3, MidiEvent::Type::NoteOn, 3, 37) == 1, "v39 P1 A on D3_CUE emits ch3 note 37");
        auto rel = p1.release_all_holds();
        check(count_note(rel, MidiEvent::Type::NoteOff, 3, 37) == 1 && !p1.button_active(),
              "v39 release_all_holds() flushes ch3 note 37 NoteOff cleanly");
    }

    // 6. Same-side dual-volume swap (LB+RB+RightStick) & same-side drop-cut (X+B / X+A).
    {
        // P1 vol swap: LB=D3 (ch3), RB=D1 (ch0). Stick right raises D1 (ch0), lowers D3 (ch3).
        GamepadInput g;
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        auto ev1 = run_col(p1, g, 3);
        check(!cc_values(ev1, 0, 7).empty() && !cc_values(ev1, 3, 7).empty() &&
                  cc_values(ev1, 1, 7).empty() && cc_values(ev1, 4, 7).empty(),
              "v39 P1 LB+RB+RStick swaps D3(ch3) <-> D1(ch0) without touching P2");
        run_col(p1, GamepadInput{}, 1);

        // P2 vol swap: move off D2_EQ_HIGH (to D2_VOL via M1) so LB+RB targets volume.
        // LB=D2 (ch1), RB=D4 (ch4). Stick right raises D4 (ch4), lowers D2 (ch1).
        g = GamepadInput{};
        g.dpad_left = true;
        run_col(p2, g, 1);
        run_col(p2, GamepadInput{}, 1);
        g = GamepadInput{};
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        auto ev2 = run_col(p2, g, 3);
        check(!cc_values(ev2, 1, 7).empty() && !cc_values(ev2, 4, 7).empty() &&
                  cc_values(ev2, 0, 7).empty() && cc_values(ev2, 3, 7).empty(),
              "v39 P2 LB+RB+RStick swaps D2(ch1) <-> D4(ch4) without touching P1");
        run_col(p2, GamepadInput{}, 1);

        // P1 same-side Drop Cut (X+B from D3 -> D1): emits ch3 CC7=0, ch0 CC7=100, ch0 note 68, NO xfade CC8.
        p1.sync_crossfader(30.0, 30);
        g = GamepadInput{};
        g.x = true;
        run_col(p1, g, 1);
        g.b = true;
        auto dc1 = run_col(p1, g, 1);
        check(p1.active_deck() == 1 && p1.knob_value(3, 7) == 0 && p1.knob_value(0, 7) == 100 &&
                  count_note(dc1, MidiEvent::Type::NoteOn, 0, 68) == 1 &&
                  cc_values(dc1, 2, 8).empty() && p1.crossfader_sent() == 30,
              "v39 P1 X+B drop-cuts D3->D1 with note 68 and leaves crossfader untouched");
        run_col(p1, GamepadInput{}, 1);

        // P2 same-side Drop Cut HC1 (X+A from D2 -> D4): emits ch1 CC7=0, ch4 CC7=100, ch4 note 69, NO xfade CC8.
        g = GamepadInput{};
        g.x = true;
        run_col(p2, g, 1);
        g.a = true;
        auto dc2 = run_col(p2, g, 1);
        check(p2.active_deck() == 4 && p2.knob_value(1, 7) == 0 && p2.knob_value(4, 7) == 100 &&
                  count_note(dc2, MidiEvent::Type::NoteOn, 4, 69) == 1 &&
                  cc_values(dc2, 2, 8).empty(),
              "v39 P2 X+A drop-cuts D2->D4 with note 69 and leaves crossfader untouched");
        run_col(p2, GamepadInput{}, 1);
    }

    // 7. Bumper-hold scratch & LB+RB+R3 Ultimate Reset on D3/D4.
    {
        // P1 holds LB (=D3) + spins right stick -> scratch on ch3 note 56 + CC11.
        GamepadInput g;
        g.lb = true;
        g.rightx = 1.0f;
        auto s1 = run_col(p1, g, 1);
        g.rightx = 0.0f;
        g.righty = -1.0f; // CCW quarter turn
        auto s2 = run_col(p1, g, 1);
        check(p1.scratch_deck() == 3 && count_note(s1, MidiEvent::Type::NoteOn, 3, 56) == 1 &&
                  !cc_values(s2, 3, 11).empty(),
              "v39 P1 LB+spin scratches D3 on ch3 note 56 / CC11");
        auto s3 = run_col(p1, GamepadInput{}, 1);
        check(p1.scratch_deck() == 0 && count_note(s3, MidiEvent::Type::NoteOff, 3, 56) == 1,
              "v39 P1 LB release ends D3 scratch on ch3 note 56 NoteOff");

        // P2 on D4: LB+RB+R3 resets D4 (ch4 CCs 2,3,4,5=64, 7=100 + note 65 syncOff).
        g = GamepadInput{};
        g.lb = true;
        g.rb = true;
        run_col(p2, g, 1);
        g.r3 = true;
        auto rst = run_col(p2, g, 1);
        check(count_note(rst, MidiEvent::Type::NoteOn, 4, 65) == 1 &&
                  p2.knob_value(4, 7) == 100 && p2.last_event() == "RESET D4",
              "v39 P2 LB+RB+R3 resets D4 (ch4) and emits syncOff");
        run_col(p2, GamepadInput{}, 1);
    }

    // 8. Shared Library mutex & same-side DeckPick (P1: D3/D1, P2: D2/D4).
    {
        GamepadInput st;
        st.start = true;
        auto e1 = p1.update(st, 20, false);
        check(p1.library_mode() && count_note(e1, MidiEvent::Type::NoteOn, 2, 48) == 1,
              "v39 P1 Start enters shared Library");
        // P2 tries Start while P1 owns Library -> blocked with LIB BUSY, zero MIDI.
        auto e2 = p2.update(st, 20, true);
        check(!p2.library_mode() && e2.empty() && p2.last_event() == "LIB BUSY",
              "v39 P2 Start blocked while P1 owns Library (LIB BUSY)");
        p2.update(GamepadInput{}, 20, true);
        // P2 D-Pad Up also blocked while P1 owns Library.
        GamepadInput up;
        up.dpad_up = true;
        auto e2u = p2.update(up, 20, true);
        check(e2u.empty() && p2.last_event() == "LIB BUSY",
              "v39 P2 D-Pad Up blocked while P1 owns Library");
        p2.update(GamepadInput{}, 20, true);

        // P1 presses A -> DeckPick, taps LB -> D3, presses A -> loads D3 (ch3 note 44) & exits.
        p1.update(GamepadInput{}, 20, false);
        GamepadInput a;
        a.a = true;
        p1.update(a, 20, false);
        check(p1.library_stage() == 3, "v39 P1 enters DeckPick stage");
        p1.update(GamepadInput{}, 20, false);
        GamepadInput lb;
        lb.lb = true;
        p1.update(lb, 20, false);
        p1.update(GamepadInput{}, 20, false);
        check(p1.library_target_deck() == 3, "v39 P1 DeckPick LB selects D3");
        auto load3 = p1.update(a, 20, false);
        check(!p1.library_mode() && p1.active_deck() == 3 &&
                  count_note(load3, MidiEvent::Type::NoteOn, 3, 44) == 1 &&
                  p1.last_event() == "LOAD D3",
              "v39 P1 DeckPick A loads D3 (ch3 note 44) and releases Library mutex");
        p1.update(GamepadInput{}, 20, false);

        // Now P2 can enter Library, pick D4 via RB, and load D4 (ch4 note 44).
        p2.update(st, 20, false);
        check(p2.library_mode(), "v39 P2 enters Library after P1 releases lock");
        p2.update(GamepadInput{}, 20, false);
        p2.update(a, 20, false);
        p2.update(GamepadInput{}, 20, false);
        GamepadInput rb;
        rb.rb = true;
        p2.update(rb, 20, false);
        p2.update(GamepadInput{}, 20, false);
        check(p2.library_target_deck() == 4, "v39 P2 DeckPick RB selects D4");
        auto load4 = p2.update(a, 20, false);
        check(!p2.library_mode() && p2.active_deck() == 4 &&
                  count_note(load4, MidiEvent::Type::NoteOn, 4, 44) == 1 &&
                  p2.last_event() == "LOAD D4",
              "v39 P2 DeckPick A loads D4 (ch4 note 44)");
        p2.update(GamepadInput{}, 20, false);
    }

    // 9. Shared LT/RT crossfader stays enabled & conflict-free between P1 and P2.
    {
        double xf_val = 64.0;
        int xf_sent = 64;
        p1.sync_crossfader(xf_val, xf_sent);
        p2.sync_crossfader(xf_val, xf_sent);
        GamepadInput g1;
        g1.lt = 1.0f;
        auto ev1 = p1.update(g1, 20, false);
        xf_val = p1.crossfader_value();
        xf_sent = p1.crossfader_sent();
        p2.sync_crossfader(xf_val, xf_sent);
        auto ev2_idle = p2.update(GamepadInput{}, 20, false);
        check(!cc_values(ev1, 2, 8).empty() && xf_sent < 64 &&
                  cc_values(ev2_idle, 2, 8).empty() && p2.crossfader_sent() == xf_sent,
              "v39 P1 LT moves shared crossfader left and idle P2 does not fight it");
        GamepadInput g2;
        g2.rt = 1.0f;
        auto ev2 = p2.update(g2, 20, false);
        check(!cc_values(ev2, 2, 8).empty() && p2.crossfader_sent() > xf_sent,
              "v39 P2 RT nudges shared crossfader right from P1's live position");
    }

    // 10. Clean fallback set_side(Single) preserves latched knobs.
    {
        const int d1_vol = p1.knob_value(0, 7);
        p1.set_side(xboxdj::PlayerSide::Single);
        check(p1.side() == xboxdj::PlayerSide::Single && p1.active_deck() == 1 &&
                  p1.knob_value(0, 7) == d1_vol,
              "v39 set_side(Single) falls back cleanly from D3->D1 preserving knobs");
    }
}

static void test_dual_eq_swap() {
    struct BandCase {
        xboxdj::NodeId d1_node;
        xboxdj::NodeId d2_node;
        xboxdj::DualSwapTarget target;
        int cc;
        const char* name;
    };
    const BandCase bands[] = {
        {xboxdj::D1_EQ_HIGH, xboxdj::D2_EQ_HIGH, xboxdj::DualSwapTarget::EqHigh, 2, "HiEq"},
        {xboxdj::D1_EQ_MID, xboxdj::D2_EQ_MID, xboxdj::DualSwapTarget::EqMid, 3, "MidEq"},
        {xboxdj::D1_EQ_LOW, xboxdj::D2_EQ_LOW, xboxdj::DualSwapTarget::EqLow, 4, "LoEq"},
    };

    // 1P mode: verify each EQ band (from both D1 and D2 focus) swaps oppositely across full
    // 0..127 range at 12x rate without touching Vol (CC 7) or the other EQ bands, freezes
    // nav/X-loop, suppresses mirror, and keeps LB+RB+R3 Ultimate Reset intact.
    for (const auto& b : bands) {
        Mapper m;
        check(walk_to(m, b.d1_node), std::string("eq-swap walk to ") + b.name + " D1");
        // Both start at 64 (middle). Flicking right drives D1 64->0 and D2 64->127.
        GamepadInput g;
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        g.leftx = -1.0f; // nav must stay frozen
        auto evs = run_col(m, g, 3);
        check(m.dual_swap_active() && !m.vol_swap_active() &&
                  m.dual_swap_target() == b.target && m.dual_swap_cc() == b.cc,
              std::string("eq-swap target active for ") + b.name);
        check(m.focused() == b.d1_node,
              std::string("eq-swap freezes Left Stick nav on ") + b.name);
        check(m.knob_value(0, b.cc) == 0 && m.knob_value(1, b.cc) == 127 &&
                  !cc_values(evs, 0, b.cc).empty() && !cc_values(evs, 1, b.cc).empty(),
              std::string("eq-swap horizontal right flips ") + b.name + " D1 64->0 and D2 64->127");
        check(cc_values(evs, 0, 7).empty() && cc_values(evs, 1, 7).empty(),
              std::string("eq-swap ") + b.name + " does not touch Vol CC 7");
        for (int other_cc : {2, 3, 4}) {
            if (other_cc == b.cc) continue;
            check(cc_values(evs, 0, other_cc).empty() && cc_values(evs, 1, other_cc).empty(),
                  std::string("eq-swap ") + b.name + " does not touch other EQ CC");
        }
        // Flick left: full opposite reversal D1 0->127 and D2 127->0.
        g.rightx = -1.0f;
        auto ev_back = run_col(m, g, 4);
        check(m.knob_value(0, b.cc) == 127 && m.knob_value(1, b.cc) == 0 &&
                  !cc_values(ev_back, 0, b.cc).empty() && !cc_values(ev_back, 1, b.cc).empty(),
              std::string("eq-swap horizontal left flips ") + b.name + " D1 0->127 and D2 127->0");
        // Vertical down on D1: lowers active deck (D1 127->0) and raises D2 (0->127).
        g.rightx = 0.0f;
        g.righty = 1.0f;
        auto ev_down = run_col(m, g, 4);
        check(m.knob_value(0, b.cc) == 0 && m.knob_value(1, b.cc) == 127 &&
                  !cc_values(ev_down, 0, b.cc).empty() && !cc_values(ev_down, 1, b.cc).empty(),
              std::string("eq-swap D1 vertical down lowers D1->0 and raises D2->127 on ") + b.name);
        // Release bumpers -> chord suppresses mirror jump.
        run_col(m, GamepadInput{}, 1);
        check(!m.dual_swap_active() && m.focused() == b.d1_node,
              std::string("eq-swap release clears state and suppresses mirror on ") + b.name);

        // From D2 focus (currently D1=0, D2=127): vertical down lowers D2->0, raises D1->127,
        // then vertical up raises D2->127, lowers D1->0.
        check(walk_to(m, b.d2_node), std::string("eq-swap walk to ") + b.name + " D2");
        g = GamepadInput{};
        g.lb = true;
        g.rb = true;
        g.righty = 1.0f;
        g.x = true;
        g.lefty = -1.0f;
        auto ev2 = run_col(m, g, 4);
        check(count_note(ev2, MidiEvent::Type::NoteOn, 1, 48) == 0,
              std::string("eq-swap freezes X loop sizing on ") + b.name);
        check(m.knob_value(1, b.cc) == 0 && m.knob_value(0, b.cc) == 127 &&
                  !cc_values(ev2, 0, b.cc).empty() && !cc_values(ev2, 1, b.cc).empty(),
              std::string("eq-swap D2 vertical down lowers D2->0 and raises D1->127 on ") + b.name);
        g.righty = -1.0f;
        run_col(m, g, 4);
        check(m.knob_value(1, b.cc) == 127 && m.knob_value(0, b.cc) == 0,
              std::string("eq-swap D2 vertical up raises D2->127 and lowers D1->0 on ") + b.name);
        // LB+RB+R3 still performs Ultimate Reset on active deck (D2).
        g.r3 = true;
        auto rst = run_col(m, g, 1);
        check(count_note(rst, MidiEvent::Type::NoteOn, 1, 65) == 1 && m.last_event() == "RESET D2",
              std::string("eq-swap preserves LB+RB+R3 reset on ") + b.name);
        run_col(m, GamepadInput{}, 1);
    }

    // Filter stays on Vol Swap fallback (only Hi/Mid/Lo EQ opt into dual EQ swap).
    {
        Mapper m;
        check(walk_to(m, xboxdj::D1_FILTER), "eq-swap walk to Filter D1");
        GamepadInput g;
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        auto evs = run_col(m, g, 2);
        check(m.vol_swap_active() && m.dual_swap_cc() == 7 &&
                  cc_values(evs, 0, 5).empty() && !cc_values(evs, 0, 7).empty(),
              "Filter focus still falls back to Vol Swap");
    }

    // 2P mode: P1 swaps D3(ch3)<->D1(ch0) on LoEq (full 0..127),
    //          P2 swaps D2(ch1)<->D4(ch4) on HiEq (full 0..127).
    {
        Mapper p1(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Left);
        Mapper p2(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Right);
        check(walk_to(p1, xboxdj::D1_EQ_LOW), "eq-swap 2P P1 walk to D1_EQ_LOW");
        check(walk_to(p2, xboxdj::D2_EQ_HIGH), "eq-swap 2P P2 walk to D2_EQ_HIGH");
        GamepadInput g;
        g.lb = true;
        g.rb = true;
        g.rightx = 1.0f;
        auto e1 = run_col(p1, g, 3); // D3 64->0, D1 64->127
        auto e2 = run_col(p2, g, 3); // D2 64->0, D4 64->127
        check(p1.dual_swap_cc() == 4 && p1.knob_value(3, 4) == 0 && p1.knob_value(0, 4) == 127 &&
                  !cc_values(e1, 3, 4).empty() && !cc_values(e1, 0, 4).empty() &&
                  cc_values(e1, 1, 4).empty() && cc_values(e1, 4, 4).empty(),
              "eq-swap 2P P1 swaps D3(ch3)->0 <-> D1(ch0)->127 LoEq without touching P2");
        check(p2.dual_swap_cc() == 2 && p2.knob_value(1, 2) == 0 && p2.knob_value(4, 2) == 127 &&
                  !cc_values(e2, 1, 2).empty() && !cc_values(e2, 4, 2).empty() &&
                  cc_values(e2, 0, 2).empty() && cc_values(e2, 3, 2).empty(),
              "eq-swap 2P P2 swaps D2(ch1)->0 <-> D4(ch4)->127 HiEq without touching P1");
    }

    // Config loader reads dual_swap_mult and rejects invalid values.
    {
        const std::string path = "/tmp/opencode/test_dual_swap_cfg.json";
        {
            std::ofstream f(path);
            f << "{\"dual_swap_mult\": 8.5}\n";
        }
        auto cfg = xboxdj::load_config(path);
        check(std::fabs(cfg.dual_swap_mult - 8.5) < 1e-9, "load_config reads dual_swap_mult");
        {
            std::ofstream f(path);
            f << "{\"dual_swap_mult\": 0}\n";
        }
        auto cfg_bad = xboxdj::load_config(path);
        check(std::fabs(cfg_bad.dual_swap_mult - 12.0) < 1e-9,
              "load_config ignores invalid dual_swap_mult <= 0");
    }
}

// v4.0: 1-Player 4-Deck mode (85-node LateNight graph, smart LB/RB, 6 dual-swap
// pairs, Left-Stick-only scratch, 4-deck DeckPick, arbitrary-pair drop-cuts).
static void test_v40_1p_4deck() {
    auto bfs_hop_4d = [](const Mapper& m, NodeId from, NodeId target) -> std::optional<Hop> {
        if (from == target) return std::nullopt;
        std::unordered_set<NodeId> seen{from};
        struct QItem { NodeId node; NodeId first; int axis; int sign; };
        std::queue<QItem> q;
        const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
        for (const auto& d : dirs) {
            const NodeId nxt = m.neighbor(from, d[0], d[1]);
            if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                q.push({nxt, nxt, d[0], d[1]});
            }
        }
        while (!q.empty()) {
            const QItem cur = q.front();
            q.pop();
            if (cur.node == target) {
                return Hop{cur.first,
                           cur.axis == 1 ? static_cast<float>(cur.sign) : 0.0f,
                           cur.axis == 2 ? static_cast<float>(cur.sign) : 0.0f};
            }
            for (const auto& d : dirs) {
                const NodeId nxt = m.neighbor(cur.node, d[0], d[1]);
                if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                    q.push({nxt, cur.first, cur.axis, cur.sign});
                }
            }
        }
        return std::nullopt;
    };

    auto walk_4d = [&](Mapper& m, NodeId target) -> bool {
        for (int guard = 0; guard < 200 && m.focused() != target; ++guard) {
            auto hop = bfs_hop_4d(m, m.focused(), target);
            if (!hop) return false;
            GamepadInput g;
            g.leftx = hop->lx;
            g.lefty = hop->ly;
            feed(m, g, 1);
            feed(m, GamepadInput{}, 1);
            if (m.focused() != hop->next) return false;
        }
        return m.focused() == target;
    };

    auto step_dir = [&](Mapper& m, int axis, int sign) -> NodeId {
        GamepadInput g;
        if (axis == 1) g.leftx = static_cast<float>(sign);
        else g.lefty = static_cast<float>(sign);
        feed(m, g, 1);
        feed(m, GamepadInput{}, 1);
        return m.focused();
    };

    auto tap_lb = [&](Mapper& m) {
        GamepadInput g;
        g.lb = true;
        auto evs = run_col(m, g, 1);
        auto rel = run_col(m, GamepadInput{}, 1);
        evs.insert(evs.end(), rel.begin(), rel.end());
        return evs;
    };

    auto tap_rb = [&](Mapper& m) {
        GamepadInput g;
        g.rb = true;
        auto evs = run_col(m, g, 1);
        auto rel = run_col(m, GamepadInput{}, 1);
        evs.insert(evs.end(), rel.begin(), rel.end());
        return evs;
    };

    auto place_stick = [](GamepadInput& stick, int which, double theta, double radius) {
        const float x = static_cast<float>(radius * std::cos(theta));
        const float y = static_cast<float>(radius * std::sin(theta));
        if (which == 1) {
            stick.leftx = x;
            stick.lefty = y;
        } else {
            stick.rightx = x;
            stick.righty = y;
        }
    };

    // 1. 85-node strong connectivity: every node 0..84 reachable from CROSSFADER and back.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(m.four_deck() && m.is_1p_4deck() && m.left_deck() == 1 && m.right_deck() == 2 &&
                  m.active_deck() == 1 && m.focused() == xboxdj::CROSSFADER,
              "v40 1P 4-deck initial state: CROSSFADER, active=1, left=1, right=2");

        const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
        std::unordered_set<NodeId> forward;
        std::queue<NodeId> q;
        forward.insert(xboxdj::CROSSFADER);
        q.push(xboxdj::CROSSFADER);
        while (!q.empty()) {
            const NodeId cur = q.front();
            q.pop();
            for (const auto& d : dirs) {
                const NodeId nxt = m.neighbor(cur, d[0], d[1]);
                if (nxt != xboxdj::kNodeNone && forward.insert(nxt).second) q.push(nxt);
            }
        }
        check(static_cast<int>(forward.size()) == xboxdj::kNodeCount &&
                  xboxdj::kNodeCount == 85,
              "v40 all 85 nodes reachable from CROSSFADER");

        bool all_back = true;
        for (int i = 0; i < xboxdj::kNodeCount; ++i) {
            const NodeId start = static_cast<NodeId>(i);
            std::unordered_set<NodeId> seen{start};
            std::queue<NodeId> qb;
            qb.push(start);
            bool hit = (start == xboxdj::CROSSFADER);
            while (!qb.empty() && !hit) {
                const NodeId cur = qb.front();
                qb.pop();
                for (const auto& d : dirs) {
                    const NodeId nxt = m.neighbor(cur, d[0], d[1]);
                    if (nxt == xboxdj::CROSSFADER) {
                        hit = true;
                        break;
                    }
                    if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) qb.push(nxt);
                }
            }
            if (!hit) all_back = false;
        }
        check(all_back, "v40 every node 0..84 can walk back to CROSSFADER (strong connectivity)");
    }

    // 2. 4-Deck LateNight topology edges.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        // Stacked deck vertical bridges (down and reverse up).
        const NodeId stack_pairs[][2] = {
            {xboxdj::D1_PLAY, xboxdj::D3_CUE},
            {xboxdj::D1_HC5, xboxdj::D3_HC1},
            {xboxdj::D1_HC6, xboxdj::D3_HC2},
            {xboxdj::D1_HC7, xboxdj::D3_HC3},
            {xboxdj::D1_HC8, xboxdj::D3_HC4},
            {xboxdj::D1_RATE, xboxdj::D3_SYNC},
            {xboxdj::D2_PLAY, xboxdj::D4_CUE},
            {xboxdj::D2_HC5, xboxdj::D4_HC1},
            {xboxdj::D2_HC6, xboxdj::D4_HC2},
            {xboxdj::D2_HC7, xboxdj::D4_HC3},
            {xboxdj::D2_HC8, xboxdj::D4_HC4},
            {xboxdj::D2_RATE, xboxdj::D4_SYNC},
        };
        bool stack_ok = true;
        for (const auto& pair : stack_pairs) {
            if (!walk_4d(m, pair[0])) stack_ok = false;
            if (step_dir(m, 2, 1) != pair[1]) stack_ok = false;
            if (step_dir(m, 2, -1) != pair[0]) stack_ok = false;
        }
        check(stack_ok, "v40 stacked deck vertical bridges D1<->D3 and D2<->D4");

        // Single-column mixer strips [D3 | D1 | D2 | D4]: vertical + horizontal.
        const NodeId strips[4][7] = {
            {xboxdj::D3_GAIN, xboxdj::D3_EQ_HIGH, xboxdj::D3_EQ_MID, xboxdj::D3_EQ_LOW,
             xboxdj::D3_FILTER, xboxdj::D3_PFL, xboxdj::D3_VOL},
            {xboxdj::D1_GAIN, xboxdj::D1_EQ_HIGH, xboxdj::D1_EQ_MID, xboxdj::D1_EQ_LOW,
             xboxdj::D1_FILTER, xboxdj::D1_PFL, xboxdj::D1_VOL},
            {xboxdj::D2_GAIN, xboxdj::D2_EQ_HIGH, xboxdj::D2_EQ_MID, xboxdj::D2_EQ_LOW,
             xboxdj::D2_FILTER, xboxdj::D2_PFL, xboxdj::D2_VOL},
            {xboxdj::D4_GAIN, xboxdj::D4_EQ_HIGH, xboxdj::D4_EQ_MID, xboxdj::D4_EQ_LOW,
             xboxdj::D4_FILTER, xboxdj::D4_PFL, xboxdj::D4_VOL},
        };
        bool col_ok = true;
        for (int c = 0; c < 4; ++c) {
            if (!walk_4d(m, strips[c][0])) col_ok = false;
            for (int r = 1; r < 7; ++r) {
                if (step_dir(m, 2, 1) != strips[c][r]) col_ok = false;
            }
            if (step_dir(m, 2, 1) != xboxdj::CROSSFADER) col_ok = false;
            if (step_dir(m, 2, -1) != strips[c][6]) col_ok = false;
            for (int r = 5; r >= 0; --r) {
                if (step_dir(m, 2, -1) != strips[c][r]) col_ok = false;
            }
        }
        check(col_ok, "v40 vertical mixer strip column walks on all 4 decks");

        bool row_ok = true;
        for (int r = 0; r < 7; ++r) {
            if (!walk_4d(m, strips[0][r])) row_ok = false;
            for (int c = 1; c < 4; ++c) {
                if (step_dir(m, 1, 1) != strips[c][r]) row_ok = false;
            }
            for (int c = 2; c >= 0; --c) {
                if (step_dir(m, 1, -1) != strips[c][r]) row_ok = false;
            }
        }
        check(row_ok, "v40 horizontal mixer strip row walks D3<->D1<->D2<->D4");

        // CROSSFADER up follows active deck across all 4 decks.
        const std::pair<NodeId, NodeId> xf_cases[] = {
            {xboxdj::D1_VOL, xboxdj::D1_VOL},
            {xboxdj::D2_VOL, xboxdj::D2_VOL},
            {xboxdj::D3_VOL, xboxdj::D3_VOL},
            {xboxdj::D4_VOL, xboxdj::D4_VOL},
        };
        bool xf_ok = true;
        for (const auto& [anchor, expect_vol] : xf_cases) {
            if (!walk_4d(m, anchor)) xf_ok = false;
            if (step_dir(m, 2, 1) != xboxdj::CROSSFADER) xf_ok = false;
            if (step_dir(m, 2, -1) != expect_vol) xf_ok = false;
        }
        check(xf_ok, "v40 CROSSFADER up lands on active deck VOL for D1/D2/D3/D4");
    }

    // 3. Smart LB/RB switching + left_deck() / right_deck() memory.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D1_EQ_LOW), "v40 walk to D1_EQ_LOW");
        tap_lb(m);
        check(m.focused() == xboxdj::D3_EQ_LOW && m.active_deck() == 3 &&
                  m.left_deck() == 3 && m.last_event() == "DECK D3",
              "v40 LB on D1_EQ_LOW -> D3_EQ_LOW (left=3)");
        tap_lb(m);
        check(m.focused() == xboxdj::D1_EQ_LOW && m.active_deck() == 1 && m.left_deck() == 1,
              "v40 LB on D3_EQ_LOW -> D1_EQ_LOW (left=1)");
        tap_rb(m);
        check(m.focused() == xboxdj::D2_EQ_LOW && m.active_deck() == 2 && m.right_deck() == 2,
              "v40 RB on D1_EQ_LOW -> D2_EQ_LOW (right=2)");
        tap_rb(m);
        check(m.focused() == xboxdj::D4_EQ_LOW && m.active_deck() == 4 && m.right_deck() == 4,
              "v40 RB on D2_EQ_LOW -> D4_EQ_LOW (right=4)");
        tap_lb(m);
        check(m.focused() == xboxdj::D1_EQ_LOW && m.active_deck() == 1 && m.left_deck() == 1,
              "v40 LB from D4_EQ_LOW remembers left_deck=1");
        tap_lb(m);
        check(m.focused() == xboxdj::D3_EQ_LOW && m.active_deck() == 3 && m.left_deck() == 3,
              "v40 LB on D1_EQ_LOW flips to D3_EQ_LOW");
        tap_rb(m);
        check(m.focused() == xboxdj::D4_EQ_LOW && m.active_deck() == 4 && m.right_deck() == 4,
              "v40 RB from D3_EQ_LOW remembers right_deck=4");

        // From CROSSFADER: LB -> D<left_deck>_VOL, RB -> D<right_deck>_VOL.
        check(walk_4d(m, xboxdj::CROSSFADER), "v40 walk to CROSSFADER with left=3, right=4");
        tap_lb(m);
        check(m.focused() == xboxdj::D3_VOL && m.active_deck() == 3,
              "v40 LB from CROSSFADER -> D3_VOL (remembered left_deck=3)");
        check(walk_4d(m, xboxdj::CROSSFADER), "v40 back to CROSSFADER");
        tap_rb(m);
        check(m.focused() == xboxdj::D4_VOL && m.active_deck() == 4,
              "v40 RB from CROSSFADER -> D4_VOL (remembered right_deck=4)");
    }

    // 4. Zone jumps (M1, M2, L3, Back, Y) & R3 (Rate, HC1..8 clear, Ultimate Reset) on D3/D4.
    {
        struct DeckInfo { int deck; int ch; NodeId anchor; NodeId vol; NodeId play;
                          NodeId hc1; NodeId filter; NodeId sync; NodeId rate;
                          NodeId hcs[8]; const char* rst; };
        const DeckInfo decks[2] = {
            {3, 3, xboxdj::D3_VOL, xboxdj::D3_VOL, xboxdj::D3_PLAY, xboxdj::D3_HC1,
             xboxdj::D3_FILTER, xboxdj::D3_SYNC, xboxdj::D3_RATE,
             {xboxdj::D3_HC1, xboxdj::D3_HC2, xboxdj::D3_HC3, xboxdj::D3_HC4,
              xboxdj::D3_HC5, xboxdj::D3_HC6, xboxdj::D3_HC7, xboxdj::D3_HC8}, "RESET D3"},
            {4, 4, xboxdj::D4_VOL, xboxdj::D4_VOL, xboxdj::D4_PLAY, xboxdj::D4_HC1,
             xboxdj::D4_FILTER, xboxdj::D4_SYNC, xboxdj::D4_RATE,
             {xboxdj::D4_HC1, xboxdj::D4_HC2, xboxdj::D4_HC3, xboxdj::D4_HC4,
              xboxdj::D4_HC5, xboxdj::D4_HC6, xboxdj::D4_HC7, xboxdj::D4_HC8}, "RESET D4"},
        };
        for (const auto& d : decks) {
            Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            check(walk_4d(m, d.anchor), "v40 zone test anchor D" + std::to_string(d.deck));
            GamepadInput g;
            g.dpad_right = true;
            run_col(m, g, 1);
            check(m.focused() == d.play, "v40 M2 -> Play D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.dpad_left = true;
            run_col(m, g, 1);
            check(m.focused() == d.vol, "v40 M1 -> Vol D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.l3 = true;
            run_col(m, g, 1);
            check(m.focused() == d.hc1, "v40 L3 -> HC1 D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.back = true;
            run_col(m, g, 1);
            check(m.focused() == d.filter, "v40 Back -> Filter D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.y = true;
            auto yev = run_col(m, g, 1);
            check(m.focused() == d.sync &&
                      count_note(yev, MidiEvent::Type::NoteOn, d.ch, 38) == 1,
                  "v40 Y -> Sync D" + std::to_string(d.deck) + " on ch" + std::to_string(d.ch));
            run_col(m, GamepadInput{}, 1);

            // Relative CC 10 on D3_RATE / D4_RATE + R3 reset to 64.
            check(walk_4d(m, d.rate), "v40 walk to Rate D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.righty = -1.0f;
            auto r_up = cc_values(run_col(m, g, 5), d.ch, 10);
            check(r_up.size() >= 3 && r_up.front() > 64 && m.knob_value(d.ch, 10) != 64,
                  "v40 Rate D" + std::to_string(d.deck) + " emits relative CC10 > 64 on ch" +
                      std::to_string(d.ch));
            const int saved_rate = m.knob_value(d.ch, 10);
            run_col(m, GamepadInput{}, 1);

            // Move Gain off 64 so Ultimate Reset preserves both Gain & Rate.
            const NodeId gain_node = d.deck == 3 ? xboxdj::D3_GAIN : xboxdj::D4_GAIN;
            check(walk_4d(m, gain_node), "v40 walk to Gain D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.righty = -1.0f;
            run_col(m, g, 8);
            const int saved_gain = m.knob_value(d.ch, 1);
            check(saved_gain != 64, "v40 Gain moved off 64 on D" + std::to_string(d.deck));
            run_col(m, GamepadInput{}, 1);

            // Move Vol off 100 and trigger LB+RB+R3 Ultimate Reset.
            check(walk_4d(m, d.vol), "v40 walk to Vol D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.righty = 1.0f;
            run_col(m, g, 6);
            check(m.knob_value(d.ch, 7) < 100, "v40 Vol lowered on D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.lb = true;
            g.rb = true;
            run_col(m, g, 1);
            g.r3 = true;
            auto rst_ev = run_col(m, g, 1);
            check(m.knob_value(d.ch, 2) == 64 && m.knob_value(d.ch, 3) == 64 &&
                      m.knob_value(d.ch, 4) == 64 && m.knob_value(d.ch, 5) == 64 &&
                      m.knob_value(d.ch, 7) == 100 && m.knob_value(d.ch, 1) == saved_gain &&
                      m.knob_value(d.ch, 10) == saved_rate &&
                      cc_values(rst_ev, d.ch, 1).empty() &&
                      cc_values(rst_ev, d.ch, 10).empty() &&
                      count_note(rst_ev, MidiEvent::Type::NoteOn, d.ch, 65) == 1 &&
                      count_note(rst_ev, MidiEvent::Type::NoteOff, d.ch, 65) == 1 &&
                      m.last_event() == d.rst,
                  std::string("v40 LB+RB+R3 ") + d.rst + " preserves Gain & Rate and pulses note 65");
            run_col(m, GamepadInput{}, 1);

            // Plain R3 on Rate emits CC 10 = 64.
            check(walk_4d(m, d.rate), "v40 return to Rate D" + std::to_string(d.deck));
            g = GamepadInput{};
            g.r3 = true;
            auto rate_rst = cc_values(run_col(m, g, 1), d.ch, 10);
            check(rate_rst.size() == 1 && rate_rst.front() == 64 && m.knob_value(d.ch, 10) == 64,
                  "v40 R3 resets Rate D" + std::to_string(d.deck) + " to CC10=64");
            run_col(m, GamepadInput{}, 1);

            // R3 on HC1..8 emits clear notes 51..54 / 61..64 on ch 3 / ch 4.
            const int clr_notes[8] = {51, 52, 53, 54, 61, 62, 63, 64};
            bool clr_ok = true;
            for (int i = 0; i < 8; ++i) {
                if (!walk_4d(m, d.hcs[i])) clr_ok = false;
                g = GamepadInput{};
                g.r3 = true;
                auto cev = run_col(m, g, 1);
                if (count_note(cev, MidiEvent::Type::NoteOn, d.ch, clr_notes[i]) != 1 ||
                    count_note(cev, MidiEvent::Type::NoteOff, d.ch, clr_notes[i]) != 1)
                    clr_ok = false;
                run_col(m, GamepadInput{}, 1);
            }
            check(clr_ok, "v40 R3 on HC1..8 clears notes 51..54/61..64 on D" +
                              std::to_string(d.deck));
        }
    }

    // 5. Dual Vol/EQ Swaps (ALL 6 pairs) + Filter fallback + Scratch isolation.
    {
        // 5a. LB + Right Stick: Left same-side swap D3(ch3) <-> D1(ch0) on Vol, Filter fallback, and Hi/Mid/Lo EQ.
        struct SwapNode { NodeId node; xboxdj::DualSwapTarget target; int cc; const char* name; };
        const SwapNode lb_nodes[] = {
            {xboxdj::D1_VOL, xboxdj::DualSwapTarget::Vol, 7, "Vol"},
            {xboxdj::D3_FILTER, xboxdj::DualSwapTarget::Vol, 7, "Filter->Vol"},
            {xboxdj::D1_EQ_HIGH, xboxdj::DualSwapTarget::EqHigh, 2, "HiEq"},
            {xboxdj::D1_EQ_MID, xboxdj::DualSwapTarget::EqMid, 3, "MidEq"},
            {xboxdj::D1_EQ_LOW, xboxdj::DualSwapTarget::EqLow, 4, "LoEq"},
        };
        for (const auto& sn : lb_nodes) {
            Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            check(walk_4d(m, sn.node), std::string("v40 LB-swap walk to ") + sn.name);
            const int pre_deck = m.active_deck();
            GamepadInput g;
            g.lb = true;
            g.rightx = 1.0f; // D3 -> 0, D1 -> 127
            auto evs = run_col(m, g, 4);
            check(m.dual_swap_active() && m.dual_swap_target() == sn.target &&
                      m.dual_swap_cc() == sn.cc && m.dual_swap_left_deck() == 3 &&
                      m.dual_swap_right_deck() == 1 && m.scratch_deck() == 0 &&
                      count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 0 &&
                      count_note(evs, MidiEvent::Type::NoteOn, 3, 56) == 0 &&
                      m.knob_value(3, sn.cc) == 0 && m.knob_value(0, sn.cc) == 127 &&
                      !cc_values(evs, 3, sn.cc).empty() && !cc_values(evs, 0, sn.cc).empty(),
                  std::string("v40 LB+RStick swaps D3(ch3)->0 <-> D1(ch0)->127 on ") + sn.name);
            g.rightx = -1.0f; // reverse: D3 -> 127, D1 -> 0
            run_col(m, g, 4);
            check(m.knob_value(3, sn.cc) == 127 && m.knob_value(0, sn.cc) == 0,
                  std::string("v40 LB+RStick left reverses full 0..127 on ") + sn.name);
            run_col(m, GamepadInput{}, 1);
            check(!m.dual_swap_active() && m.focused() == sn.node && m.active_deck() == pre_deck,
                  std::string("v40 LB release after swap does NOT flip deck on ") + sn.name);
        }

        // 5b. RB + Left Stick: Right same-side swap D2(ch1) <-> D4(ch4) on Vol, Filter fallback, and Hi/Mid/Lo EQ
        //     (both horizontal & vertical stick up/down, Left Stick nav frozen, 0 scratch events).
        const SwapNode rb_nodes[] = {
            {xboxdj::D2_VOL, xboxdj::DualSwapTarget::Vol, 7, "Vol"},
            {xboxdj::D4_FILTER, xboxdj::DualSwapTarget::Vol, 7, "Filter->Vol"},
            {xboxdj::D2_EQ_HIGH, xboxdj::DualSwapTarget::EqHigh, 2, "HiEq"},
            {xboxdj::D2_EQ_MID, xboxdj::DualSwapTarget::EqMid, 3, "MidEq"},
            {xboxdj::D2_EQ_LOW, xboxdj::DualSwapTarget::EqLow, 4, "LoEq"},
        };
        for (const auto& sn : rb_nodes) {
            Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            check(walk_4d(m, sn.node), std::string("v40 RB-swap walk to ") + sn.name);
            const int pre_deck = m.active_deck();
            GamepadInput g;
            g.rb = true;
            g.leftx = 1.0f; // D2 -> 0, D4 -> 127
            auto evs = run_col(m, g, 4);
            check(m.dual_swap_active() && m.dual_swap_target() == sn.target &&
                      m.dual_swap_cc() == sn.cc && m.dual_swap_left_deck() == 2 &&
                      m.dual_swap_right_deck() == 4 && m.scratch_deck() == 0 &&
                      m.focused() == sn.node &&
                      count_note(evs, MidiEvent::Type::NoteOn, 1, 56) == 0 &&
                      count_note(evs, MidiEvent::Type::NoteOn, 4, 56) == 0 &&
                      m.knob_value(1, sn.cc) == 0 && m.knob_value(4, sn.cc) == 127 &&
                      !cc_values(evs, 1, sn.cc).empty() && !cc_values(evs, 4, sn.cc).empty(),
                  std::string("v40 RB+LStick right swaps D2(ch1)->0 <-> D4(ch4)->127 on ") + sn.name);
            g.leftx = -1.0f; // reverse: D2 -> 127, D4 -> 0
            auto ev_l = run_col(m, g, 4);
            check(m.knob_value(1, sn.cc) == 127 && m.knob_value(4, sn.cc) == 0 &&
                      m.focused() == sn.node &&
                      !cc_values(ev_l, 1, sn.cc).empty() && !cc_values(ev_l, 4, sn.cc).empty(),
                  std::string("v40 RB+LStick left reverses full 0..127 on ") + sn.name);
            // Vertical stick: up (-lefty) raises active_deck to 127 and lowers partner to 0;
            // down (+lefty) lowers active_deck to 0 and raises partner to 127.
            // Start from (D2=127, D4=0) so the first vertical move always traverses full 0..127.
            g.leftx = 0.0f;
            const bool active_is_d4 = (pre_deck == 4);
            const float first_y = active_is_d4 ? -1.0f : 1.0f;
            const float second_y = -first_y;
            g.lefty = first_y;
            auto ev_v1 = run_col(m, g, 4);
            check(m.focused() == sn.node && m.scratch_deck() == 0 &&
                      m.knob_value(1, sn.cc) == 0 && m.knob_value(4, sn.cc) == 127 &&
                      !cc_values(ev_v1, 1, sn.cc).empty() && !cc_values(ev_v1, 4, sn.cc).empty(),
                  std::string("v40 RB+LStick ") + (first_y < 0 ? "up" : "down") +
                      " drives D2->0, D4->127 (active=D" + std::to_string(pre_deck) +
                      ") on " + sn.name);
            g.lefty = second_y;
            auto ev_v2 = run_col(m, g, 4);
            check(m.focused() == sn.node && m.scratch_deck() == 0 &&
                      m.knob_value(1, sn.cc) == 127 && m.knob_value(4, sn.cc) == 0 &&
                      !cc_values(ev_v2, 1, sn.cc).empty() && !cc_values(ev_v2, 4, sn.cc).empty(),
                  std::string("v40 RB+LStick ") + (second_y < 0 ? "up" : "down") +
                      " drives D2->127, D4->0 (active=D" + std::to_string(pre_deck) +
                      ") on " + sn.name);
            run_col(m, GamepadInput{}, 1);
            check(!m.dual_swap_active() && m.focused() == sn.node && m.active_deck() == pre_deck,
                  std::string("v40 RB release after swap does NOT flip deck on ") + sn.name);
        }

        // 5c. Polar-mirror LB + RB + Right Stick:
        //     D1/D2 focus (or CROSSFADER w/ active 1/2) -> ALWAYS Inner Pair D1 <-> D2 (ch0/ch1).
        //     D3/D4 focus (or CROSSFADER w/ active 3/4) -> ALWAYS Outer Pair D3 <-> D4 (ch3/ch4).
        {
            struct PolarCase {
                NodeId node;
                int left_d;
                int right_d;
                int cc;
                const char* tag;
            };
            const PolarCase polar_cases[] = {
                {xboxdj::D1_VOL,     1, 2, 7, "D1_VOL->D1<->D2"},
                {xboxdj::D2_VOL,     1, 2, 7, "D2_VOL->D1<->D2"},
                {xboxdj::D1_EQ_MID,  1, 2, 3, "D1_EQ_MID->D1<->D2"},
                {xboxdj::D2_EQ_MID,  1, 2, 3, "D2_EQ_MID->D1<->D2"},
                {xboxdj::D3_VOL,     3, 4, 7, "D3_VOL->D3<->D4"},
                {xboxdj::D4_VOL,     3, 4, 7, "D4_VOL->D3<->D4"},
                {xboxdj::D3_EQ_HIGH, 3, 4, 2, "D3_EQ_HIGH->D3<->D4"},
                {xboxdj::D4_EQ_LOW,  3, 4, 4, "D4_EQ_LOW->D3<->D4"},
            };
            for (const auto& pc : polar_cases) {
                Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
                check(walk_4d(m, pc.node), std::string("v40 polar walk to ") + pc.tag);
                const int lch = xboxdj::deck_to_channel(pc.left_d);
                const int rch = xboxdj::deck_to_channel(pc.right_d);
                const int other_lch = pc.left_d == 1 ? 3 : 0;
                const int other_rch = pc.right_d == 2 ? 4 : 1;
                GamepadInput g;
                g.lb = true;
                g.rb = true;
                g.rightx = 1.0f;
                auto ev = run_col(m, g, 4);
                check(m.dual_swap_left_deck() == pc.left_d && m.dual_swap_right_deck() == pc.right_d &&
                          m.dual_swap_cc() == pc.cc &&
                          m.knob_value(lch, pc.cc) == 0 && m.knob_value(rch, pc.cc) == 127 &&
                          !cc_values(ev, lch, pc.cc).empty() && !cc_values(ev, rch, pc.cc).empty() &&
                          cc_values(ev, other_lch, pc.cc).empty() &&
                          cc_values(ev, other_rch, pc.cc).empty(),
                      std::string("v40 polar LB+RB+RStick ") + pc.tag + " (other pair untouched)");
                run_col(m, GamepadInput{}, 1);
            }

            // Walking via Left Stick from D3_EQ_LOW -> D1_EQ_LOW -> D2_EQ_LOW -> D4_EQ_LOW:
            // LB+RB+RStick MUST still swap Outer Pair D3 <-> D4 (ch3 CC4 & ch4 CC4, ch0/ch1 untouched).
            Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            check(walk_4d(m, xboxdj::D3_EQ_LOW), "v40 polar-walk start D3_EQ_LOW");
            check(step_dir(m, 1, 1) == xboxdj::D1_EQ_LOW, "v40 polar-walk D3_EQ_LOW -> D1_EQ_LOW");
            check(step_dir(m, 1, 1) == xboxdj::D2_EQ_LOW, "v40 polar-walk D1_EQ_LOW -> D2_EQ_LOW");
            check(step_dir(m, 1, 1) == xboxdj::D4_EQ_LOW, "v40 polar-walk D2_EQ_LOW -> D4_EQ_LOW");
            GamepadInput g;
            g.lb = true;
            g.rb = true;
            g.rightx = 1.0f;
            auto ev_outer = run_col(m, g, 4);
            check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 4 &&
                      m.dual_swap_cc() == 4 &&
                      m.knob_value(3, 4) == 0 && m.knob_value(4, 4) == 127 &&
                      !cc_values(ev_outer, 3, 4).empty() && !cc_values(ev_outer, 4, 4).empty() &&
                      cc_values(ev_outer, 0, 4).empty() && cc_values(ev_outer, 1, 4).empty(),
                  "v40 polar-walk D3->D1->D2->D4_EQ_LOW: LB+RB+RStick swaps Outer D3<->D4 (ch0/ch1 untouched)");
            run_col(m, GamepadInput{}, 1);

            // From CROSSFADER while active_deck == 3 -> swaps Outer Pair D3 <-> D4 (ch3/ch4 CC7).
            check(walk_4d(m, xboxdj::D3_VOL), "v40 polar xfade seed D3_VOL");
            check(step_dir(m, 2, 1) == xboxdj::CROSSFADER && m.active_deck() == 3,
                  "v40 polar xfade down to CROSSFADER with active_deck=3");
            g = GamepadInput{};
            g.lb = true;
            g.rb = true;
            g.rightx = 1.0f;
            auto ev_xf3 = run_col(m, g, 4);
            check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 4 &&
                      m.dual_swap_cc() == 7 &&
                      m.knob_value(3, 7) == 0 && m.knob_value(4, 7) == 127 &&
                      !cc_values(ev_xf3, 3, 7).empty() && !cc_values(ev_xf3, 4, 7).empty() &&
                      cc_values(ev_xf3, 0, 7).empty() && cc_values(ev_xf3, 1, 7).empty(),
                  "v40 CROSSFADER active_deck=3: LB+RB+RStick swaps Outer D3<->D4");
            run_col(m, GamepadInput{}, 1);

            // From CROSSFADER while active_deck == 1 -> swaps Inner Pair D1 <-> D2 (ch0/ch1 CC7).
            check(walk_4d(m, xboxdj::D1_VOL), "v40 polar xfade seed D1_VOL");
            check(step_dir(m, 2, 1) == xboxdj::CROSSFADER && m.active_deck() == 1,
                  "v40 polar xfade down to CROSSFADER with active_deck=1");
            g = GamepadInput{};
            g.lb = true;
            g.rb = true;
            g.rightx = 1.0f;
            auto ev_xf1 = run_col(m, g, 4);
            check(m.dual_swap_left_deck() == 1 && m.dual_swap_right_deck() == 2 &&
                      m.dual_swap_cc() == 7 &&
                      m.knob_value(0, 7) == 0 && m.knob_value(1, 7) == 127 &&
                      !cc_values(ev_xf1, 0, 7).empty() && !cc_values(ev_xf1, 1, 7).empty() &&
                      cc_values(ev_xf1, 3, 7).empty() && cc_values(ev_xf1, 4, 7).empty(),
                  "v40 CROSSFADER active_deck=1: LB+RB+RStick swaps Inner D1<->D2");
            run_col(m, GamepadInput{}, 1);
        }

        // 5c-diag. Diagonal LB + RB + Left Stick (completes ALL 6/6 pairs!):
        //          D3 or D2 focus -> D3(ch3) <-> D2(ch1)
        //          D1 or D4 focus -> D1(ch0) <-> D4(ch4)
        {
            struct DiagCase {
                NodeId node;
                int left_d;
                int right_d;
                xboxdj::DualSwapTarget target;
                int cc;
                const char* tag;
            };
            const DiagCase diag_cases[] = {
                {xboxdj::D3_EQ_LOW,  3, 2, xboxdj::DualSwapTarget::EqLow,  4, "D3_EQ_LOW->D3<->D2"},
                {xboxdj::D2_EQ_LOW,  3, 2, xboxdj::DualSwapTarget::EqLow,  4, "D2_EQ_LOW->D3<->D2"},
                {xboxdj::D1_EQ_HIGH, 1, 4, xboxdj::DualSwapTarget::EqHigh, 2, "D1_EQ_HIGH->D1<->D4"},
                {xboxdj::D4_EQ_HIGH, 1, 4, xboxdj::DualSwapTarget::EqHigh, 2, "D4_EQ_HIGH->D1<->D4"},
            };
            for (const auto& dc : diag_cases) {
                Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
                check(walk_4d(m, dc.node), std::string("v40 diag walk to ") + dc.tag);
                const int pre_deck = m.active_deck();
                const int lch = xboxdj::deck_to_channel(dc.left_d);
                const int rch = xboxdj::deck_to_channel(dc.right_d);
                const int other_lch = dc.left_d == 3 ? 0 : 1;
                const int other_rch = dc.right_d == 2 ? 4 : 3;

                GamepadInput g;
                g.lb = true;
                g.rb = true;
                g.leftx = 1.0f; // left_d -> 0, right_d -> 127
                auto ev_r = run_col(m, g, 4);
                check(m.dual_swap_active() && m.dual_swap_target() == dc.target &&
                          m.dual_swap_cc() == dc.cc &&
                          m.dual_swap_left_deck() == dc.left_d &&
                          m.dual_swap_right_deck() == dc.right_d &&
                          m.focused() == dc.node && m.scratch_deck() == 0 &&
                          m.knob_value(lch, dc.cc) == 0 && m.knob_value(rch, dc.cc) == 127 &&
                          !cc_values(ev_r, lch, dc.cc).empty() &&
                          !cc_values(ev_r, rch, dc.cc).empty() &&
                          cc_values(ev_r, other_lch, dc.cc).empty() &&
                          cc_values(ev_r, other_rch, dc.cc).empty(),
                      std::string("v40 diag LB+RB+LStick right ") + dc.tag +
                          " (other pair untouched, cursor frozen)");

                // Reverse horizontally: left_d -> 127, right_d -> 0.
                g.leftx = -1.0f;
                auto ev_l = run_col(m, g, 4);
                check(m.focused() == dc.node &&
                          m.knob_value(lch, dc.cc) == 127 && m.knob_value(rch, dc.cc) == 0 &&
                          !cc_values(ev_l, lch, dc.cc).empty() &&
                          !cc_values(ev_l, rch, dc.cc).empty(),
                      std::string("v40 diag LB+RB+LStick left reverses full 0..127 on ") + dc.tag);

                // Vertical polarity on D3_EQ_LOW / D2_EQ_LOW (and D1_EQ_HIGH / D4_EQ_HIGH):
                // stick up (-lefty) raises active_deck_ to 127 and lowers partner to 0.
                // Start from (left_d=127, right_d=0).
                g.leftx = 0.0f;
                const bool active_is_right = (pre_deck == dc.right_d);
                const float first_y = active_is_right ? -1.0f : 1.0f;
                const float second_y = -first_y;
                g.lefty = first_y;
                auto ev_v1 = run_col(m, g, 4);
                check(m.focused() == dc.node && m.scratch_deck() == 0 &&
                          m.knob_value(lch, dc.cc) == 0 && m.knob_value(rch, dc.cc) == 127 &&
                          !cc_values(ev_v1, lch, dc.cc).empty() &&
                          !cc_values(ev_v1, rch, dc.cc).empty() &&
                          cc_values(ev_v1, other_lch, dc.cc).empty() &&
                          cc_values(ev_v1, other_rch, dc.cc).empty(),
                      std::string("v40 diag LB+RB+LStick vertical ") +
                          (first_y < 0 ? "up" : "down") + " drives " + dc.tag);
                g.lefty = second_y;
                auto ev_v2 = run_col(m, g, 4);
                check(m.focused() == dc.node && m.scratch_deck() == 0 &&
                          m.knob_value(lch, dc.cc) == 127 && m.knob_value(rch, dc.cc) == 0 &&
                          !cc_values(ev_v2, lch, dc.cc).empty() &&
                          !cc_values(ev_v2, rch, dc.cc).empty(),
                      std::string("v40 diag LB+RB+LStick vertical ") +
                          (second_y < 0 ? "up" : "down") + " reverses " + dc.tag);

                // Releasing Left Stick while holding LB+RB keeps diagonal pair latched.
                g.lefty = 0.0f;
                run_col(m, g, 1);
                check(m.dual_swap_active() && m.dual_swap_left_deck() == dc.left_d &&
                          m.dual_swap_right_deck() == dc.right_d,
                      std::string("v40 diag LB+RB LStick neutral keeps pair latched on ") + dc.tag);

                run_col(m, GamepadInput{}, 1);
                check(!m.dual_swap_active() && m.focused() == dc.node &&
                          m.active_deck() == pre_deck,
                      std::string("v40 diag LB+RB release clears swap without flip on ") + dc.tag);
            }

            // Fallback from D3_FILTER -> swaps D3(ch3) <-> D2(ch1) Vol (CC 7), Filter CC 5 untouched.
            {
                Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
                check(walk_4d(m, xboxdj::D3_FILTER), "v40 diag walk to D3_FILTER");
                GamepadInput g;
                g.lb = true;
                g.rb = true;
                g.leftx = 1.0f;
                auto ev = run_col(m, g, 4);
                check(m.dual_swap_active() && m.dual_swap_target() == xboxdj::DualSwapTarget::Vol &&
                          m.dual_swap_cc() == 7 && m.dual_swap_left_deck() == 3 &&
                          m.dual_swap_right_deck() == 2 && m.focused() == xboxdj::D3_FILTER &&
                          m.knob_value(3, 7) == 0 && m.knob_value(1, 7) == 127 &&
                          !cc_values(ev, 3, 7).empty() && !cc_values(ev, 1, 7).empty() &&
                          cc_values(ev, 3, 5).empty() && cc_values(ev, 1, 5).empty() &&
                          cc_values(ev, 0, 7).empty() && cc_values(ev, 4, 7).empty(),
                      "v40 diag LB+RB+LStick on D3_FILTER swaps D3<->D2 Vol (CC5 untouched)");
                run_col(m, GamepadInput{}, 1);
            }

            // Seamless switch between RStick (D3<->D4) and LStick (D3<->D2) while holding LB+RB on D3_EQ_MID.
            {
                Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
                check(walk_4d(m, xboxdj::D3_EQ_MID), "v40 diag switch walk to D3_EQ_MID");
                GamepadInput g;
                g.lb = true;
                g.rb = true;
                g.rightx = 1.0f; // Parallel: D3(ch3) -> 0, D4(ch4) -> 127
                auto ev_p = run_col(m, g, 4);
                check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 4 &&
                          m.dual_swap_cc() == 3 && m.knob_value(3, 3) == 0 &&
                          m.knob_value(4, 3) == 127 && cc_values(ev_p, 1, 3).empty(),
                      "v40 diag seamless phase 1: RStick swaps D3<->D4 MidEq");

                // Switch to LStick without releasing LB+RB -> Diagonal: D3(ch3) <-> D2(ch1).
                g.rightx = 0.0f;
                g.leftx = -1.0f; // D3 -> 127, D2 -> 0
                auto ev_d = run_col(m, g, 4);
                check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 2 &&
                          m.dual_swap_cc() == 3 && m.focused() == xboxdj::D3_EQ_MID &&
                          m.knob_value(3, 3) == 127 && m.knob_value(1, 3) == 0 &&
                          !cc_values(ev_d, 3, 3).empty() && !cc_values(ev_d, 1, 3).empty() &&
                          cc_values(ev_d, 4, 3).empty(),
                      "v40 diag seamless phase 2: LStick switches to D3<->D2 MidEq");

                // Center LStick -> stays latched on D3<->D2.
                g.leftx = 0.0f;
                run_col(m, g, 1);
                check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 2,
                      "v40 diag seamless phase 3: neutral keeps D3<->D2 latched");

                // Switch back to RStick without releasing LB+RB -> Parallel: D3<->D4.
                g.rightx = 1.0f; // D3 -> 0, D4 -> 127
                auto ev_p2 = run_col(m, g, 4);
                check(m.dual_swap_left_deck() == 3 && m.dual_swap_right_deck() == 4 &&
                          m.dual_swap_cc() == 3 && m.focused() == xboxdj::D3_EQ_MID &&
                          m.knob_value(3, 3) == 0 && m.knob_value(4, 3) == 127 &&
                          !cc_values(ev_p2, 3, 3).empty() && cc_values(ev_p2, 1, 3).empty(),
                      "v40 diag seamless phase 4: RStick switches back to D3<->D4 MidEq");

                run_col(m, GamepadInput{}, 1);
                check(!m.dual_swap_active() && m.focused() == xboxdj::D3_EQ_MID,
                      "v40 diag seamless release keeps focus on D3_EQ_MID");
            }

            // 2-deck mode: LB + RB + Left Stick MUST stay frozen (no swap, no nav).
            {
                Mapper m2(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/false);
                GamepadInput g;
                g.lb = true;
                g.rb = true;
                g.leftx = 1.0f;
                auto ev2 = run_col(m2, g, 4);
                check(m2.dual_swap_active() && m2.dual_swap_left_deck() == 1 &&
                          m2.dual_swap_right_deck() == 2 && m2.focused() == xboxdj::CROSSFADER &&
                          m2.knob_value(0, 7) == 100 && m2.knob_value(1, 7) == 100 &&
                          ev2.empty(),
                      "v40 2-deck LB+RB+LStick stays frozen (no swap MIDI, no nav)");
            }
        }

        // 5d. Mirror-symmetric single-bumper Scratch (LB+LStick Left, RB+RStick Right)
        //     + clean mid-scratch transition into same-side swap on BOTH sides.
        {
            const double kR = 0.8;
            const double kStep = 0.3;

            // Default D1 / D2 scratch (ch 0 / ch 1).
            Mapper m12(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            GamepadInput g;
            g.lb = true;
            place_stick(g, 1, 0.0, kR);
            auto l1 = run_col(m12, g, 1);
            place_stick(g, 1, -kStep, kR);
            auto l2 = run_col(m12, g, 1);
            check(m12.scratch_deck() == 1 && count_note(l1, MidiEvent::Type::NoteOn, 0, 56) == 1 &&
                      !cc_values(l2, 0, 11).empty(),
                  "v40 LB + Left Stick scratches left_deck D1 (ch0)");
            auto l_end = run_col(m12, GamepadInput{}, 1);
            check(m12.scratch_deck() == 0 && count_note(l_end, MidiEvent::Type::NoteOff, 0, 56) == 1,
                  "v40 LB release ends D1 scratch on ch0 note 56 NoteOff");

            g = GamepadInput{};
            g.rb = true;
            place_stick(g, 2, 0.0, kR);
            auto r12_1 = run_col(m12, g, 1);
            place_stick(g, 2, -kStep, kR);
            auto r12_2 = run_col(m12, g, 1);
            check(m12.scratch_deck() == 2 && count_note(r12_1, MidiEvent::Type::NoteOn, 1, 56) == 1 &&
                      !cc_values(r12_2, 1, 11).empty(),
                  "v40 RB + Right Stick scratches right_deck D2 (ch1)");
            auto r12_end = run_col(m12, GamepadInput{}, 1);
            check(m12.scratch_deck() == 0 && count_note(r12_end, MidiEvent::Type::NoteOff, 1, 56) == 1,
                  "v40 RB release ends D2 scratch on ch1 note 56 NoteOff");

            // D3 / D4 scratch (ch 3 / ch 4) + mid-scratch transition to swap on BOTH sides.
            Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
            check(walk_4d(m, xboxdj::D3_VOL), "v40 scratch test seed left=3");
            check(walk_4d(m, xboxdj::D4_VOL), "v40 scratch test seed right=4");

            // LB + Left Stick scratches left_deck_ = 3 (ch 3).
            g = GamepadInput{};
            g.lb = true;
            place_stick(g, 1, 0.0, kR);
            auto s1 = run_col(m, g, 1);
            place_stick(g, 1, -kStep, kR);
            auto s2 = run_col(m, g, 1);
            check(m.scratch_deck() == 3 && count_note(s1, MidiEvent::Type::NoteOn, 3, 56) == 1 &&
                      !cc_values(s2, 3, 11).empty(),
                  "v40 LB + Left Stick scratches left_deck D3 (ch3)");

            // Moving Right Stick mid-scratch cleanly ends scratch and enters D3<->D1 same-side swap!
            g.rightx = 1.0f;
            auto sw = run_col(m, g, 1);
            check(m.scratch_deck() == 0 && count_note(sw, MidiEvent::Type::NoteOff, 3, 56) == 1 &&
                      m.dual_swap_active() && m.dual_swap_left_deck() == 3 &&
                      m.dual_swap_right_deck() == 1 && !cc_values(sw, 3, 7).empty() &&
                      !cc_values(sw, 0, 7).empty(),
                  "v40 LB mid-scratch Right Stick ends D3 scratch and enters D3<->D1 swap");
            run_col(m, GamepadInput{}, 1);

            // RB + Right Stick scratches right_deck_ = 4 (ch 4).
            g = GamepadInput{};
            g.rb = true;
            place_stick(g, 2, 0.0, kR);
            auto r1 = run_col(m, g, 1);
            place_stick(g, 2, -kStep, kR);
            auto r2 = run_col(m, g, 1);
            check(m.scratch_deck() == 4 && count_note(r1, MidiEvent::Type::NoteOn, 4, 56) == 1 &&
                      !cc_values(r2, 4, 11).empty(),
                  "v40 RB + Right Stick scratches right_deck D4 (ch4)");

            // Moving Left Stick mid-scratch cleanly ends scratch and enters D2<->D4 same-side swap!
            g.leftx = 1.0f;
            auto rsw = run_col(m, g, 1);
            check(m.scratch_deck() == 0 && count_note(rsw, MidiEvent::Type::NoteOff, 4, 56) == 1 &&
                      m.dual_swap_active() && m.dual_swap_left_deck() == 2 &&
                      m.dual_swap_right_deck() == 4 && !cc_values(rsw, 1, 7).empty() &&
                      !cc_values(rsw, 4, 7).empty(),
                  "v40 RB mid-scratch Left Stick ends D4 scratch and enters D2<->D4 swap");
            run_col(m, GamepadInput{}, 1);

            // Pure RB + Right Stick release ends D4 scratch cleanly on ch4 note 56 NoteOff.
            g = GamepadInput{};
            g.rb = true;
            place_stick(g, 2, 0.0, kR);
            run_col(m, g, 1);
            auto r_end = run_col(m, GamepadInput{}, 1);
            check(m.scratch_deck() == 0 && count_note(r_end, MidiEvent::Type::NoteOff, 4, 56) == 1,
                  "v40 RB release ends D4 scratch on ch4 note 56 NoteOff");
        }
    }

    // 6. 4-Deck Library Deck Picker (Start -> A -> DeckPick).
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        GamepadInput st;
        st.start = true;
        run_col(m, st, 1);
        run_col(m, GamepadInput{}, 1);
        GamepadInput a;
        a.a = true;
        run_col(m, a, 1);
        run_col(m, GamepadInput{}, 1);
        check(m.library_stage() == 3 && m.library_target_deck() == 1,
              "v40 DeckPick starts at active deck 1");

        // Left Stick right wraps across {1 -> 2 -> 4 -> 3 -> 1}.
        GamepadInput r;
        r.leftx = 1.0f;
        const int expect_r[4] = {2, 4, 3, 1};
        bool r_ok = true;
        for (int e : expect_r) {
            run_col(m, r, 1);
            run_col(m, GamepadInput{}, 1);
            if (m.library_target_deck() != e) r_ok = false;
        }
        check(r_ok, "v40 DeckPick stick right wraps 1->2->4->3->1");

        // Left Stick left wraps across {1 -> 3 -> 4 -> 2 -> 1}.
        GamepadInput l;
        l.leftx = -1.0f;
        const int expect_l[4] = {3, 4, 2, 1};
        bool l_ok = true;
        for (int e : expect_l) {
            run_col(m, l, 1);
            run_col(m, GamepadInput{}, 1);
            if (m.library_target_deck() != e) l_ok = false;
        }
        check(l_ok, "v40 DeckPick stick left wraps 1->3->4->2->1");

        // Up/Down toggles same-side (1<->3, 2<->4).
        GamepadInput up;
        up.lefty = -1.0f;
        run_col(m, up, 1);
        run_col(m, GamepadInput{}, 1);
        check(m.library_target_deck() == 3, "v40 DeckPick up toggles 1->3");
        GamepadInput dn;
        dn.lefty = 1.0f;
        run_col(m, dn, 1);
        run_col(m, GamepadInput{}, 1);
        check(m.library_target_deck() == 1, "v40 DeckPick down toggles 3->1");

        // LB/RB taps select/flip left/right.
        tap_lb(m);
        check(m.library_target_deck() == 3 && m.left_deck() == 3,
              "v40 DeckPick LB flips left side 1->3");
        tap_rb(m);
        check(m.library_target_deck() == 2 && m.right_deck() == 2,
              "v40 DeckPick RB selects remembered right deck 2");
        tap_rb(m);
        check(m.library_target_deck() == 4 && m.right_deck() == 4,
              "v40 DeckPick RB flips right side 2->4");

        // A loads to D4 (ch 4) and updates active_deck_ & right_deck_.
        auto load4 = run_col(m, a, 1);
        check(!m.library_mode() && count_note(load4, MidiEvent::Type::NoteOn, 4, 44) == 1 &&
                  m.active_deck() == 4 && m.right_deck() == 4 && m.last_event() == "LOAD D4",
              "v40 DeckPick A loads D4 (ch4 note 44) and updates active/right deck");
        run_col(m, GamepadInput{}, 1);

        // Load D3 (ch 3) as well.
        run_col(m, st, 1);
        run_col(m, GamepadInput{}, 1);
        run_col(m, a, 1);
        run_col(m, GamepadInput{}, 1);
        tap_lb(m); // remembered left_deck=3
        check(m.library_target_deck() == 3, "v40 DeckPick LB recalls left deck 3");
        auto load3 = run_col(m, a, 1);
        check(!m.library_mode() && count_note(load3, MidiEvent::Type::NoteOn, 3, 44) == 1 &&
                  m.active_deck() == 3 && m.left_deck() == 3 && m.last_event() == "LOAD D3",
              "v40 DeckPick A loads D3 (ch3 note 44) and updates active/left deck");
    }

    // 7. 4-Deck Arbitrary-Pair Drop-Cut (X+B / X+A).
    {
        // D1 -> D2 (X+B): legacy 0x42 (66) on ch 1.
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D1_VOL), "v40 drop-cut start D1_VOL");
        GamepadInput g;
        g.x = true;
        run_col(m, g, 1);
        g.b = true;
        auto ev12 = run_col(m, g, 1);
        check(count_note(ev12, MidiEvent::Type::NoteOn, 1, 66) == 1 &&
                  count_note(ev12, MidiEvent::Type::NoteOn, 0, 70) == 0 &&
                  m.knob_value(0, 7) == 0 && m.knob_value(1, 7) == 100 &&
                  m.knob_value(2, 8) == 64 && m.focused() == xboxdj::D2_VOL &&
                  m.active_deck() == 2,
              "v40 drop-cut D1->D2 emits legacy note 66 on ch1");
        run_col(m, GamepadInput{}, 1);

        // D3 -> D2 (X+B): emits 0x46 (70) on ch 3 + 0x47 (71) on ch 1, focuses D2.
        check(walk_4d(m, xboxdj::D3_VOL), "v40 drop-cut walk D3_VOL");
        g = GamepadInput{};
        g.lt = 1.0f;
        run_col(m, g, 4); // move crossfader off center
        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.b = true;
        auto ev32 = run_col(m, g, 1);
        check(count_note(ev32, MidiEvent::Type::NoteOn, 3, 70) == 1 &&
                  count_note(ev32, MidiEvent::Type::NoteOn, 1, 71) == 1 &&
                  m.knob_value(3, 7) == 0 && m.knob_value(1, 7) == 100 &&
                  m.knob_value(2, 8) == 64 && m.focused() == xboxdj::D2_VOL &&
                  m.active_deck() == 2,
              "v40 drop-cut D3->D2 (X+B) emits ch3 note 70 + ch1 note 71 and centers XF");
        run_col(m, GamepadInput{}, 1);

        // D1 -> D4 (X+A): emits 0x46 (70) on ch 0 + 0x48 (72) on ch 4, focuses D4.
        check(walk_4d(m, xboxdj::D1_VOL), "v40 drop-cut anchor D1_VOL for D1->D4");
        tap_rb(m); // -> D2_VOL (right=2)
        tap_rb(m); // -> D4_VOL (right=4)
        tap_lb(m); // -> D1_VOL (left=1, right=4)
        check(m.focused() == xboxdj::D1_VOL && m.left_deck() == 1 && m.right_deck() == 4,
              "v40 drop-cut armed left=1, right=4");
        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.a = true;
        auto ev14 = run_col(m, g, 1);
        check(count_note(ev14, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  count_note(ev14, MidiEvent::Type::NoteOn, 4, 72) == 1 &&
                  m.knob_value(0, 7) == 0 && m.knob_value(4, 7) == 100 &&
                  m.knob_value(2, 8) == 64 && m.focused() == xboxdj::D4_VOL &&
                  m.active_deck() == 4,
              "v40 drop-cut D1->D4 (X+A) emits ch0 note 70 + ch4 note 72");
        run_col(m, GamepadInput{}, 1);

        // D4 -> D3 (X+A): emits 0x46 (70) on ch 4 + 0x48 (72) on ch 3, focuses D3.
        check(walk_4d(m, xboxdj::D3_VOL), "v40 drop-cut seed left=3");
        check(walk_4d(m, xboxdj::D4_VOL), "v40 drop-cut walk D4_VOL");
        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.a = true;
        auto ev43 = run_col(m, g, 1);
        check(count_note(ev43, MidiEvent::Type::NoteOn, 4, 70) == 1 &&
                  count_note(ev43, MidiEvent::Type::NoteOn, 3, 72) == 1 &&
                  m.knob_value(4, 7) == 0 && m.knob_value(3, 7) == 100 &&
                  m.knob_value(2, 8) == 64 && m.focused() == xboxdj::D3_VOL &&
                  m.active_deck() == 3,
              "v40 drop-cut D4->D3 (X+A) emits ch4 note 70 + ch3 note 72");
        run_col(m, GamepadInput{}, 1);
    }

    // 8. Runtime mode switch set_four_deck(false) preserves knob values.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D1_EQ_LOW), "v40 switch test walk D1_EQ_LOW");
        GamepadInput g;
        g.righty = -1.0f;
        run_col(m, g, 6);
        const int d1_eq = m.knob_value(0, 4);
        check(walk_4d(m, xboxdj::D3_EQ_LOW), "v40 switch test walk D3_EQ_LOW");
        m.set_four_deck(false);
        check(!m.four_deck() && !m.is_1p_4deck() && m.focused() == xboxdj::D1_EQ_LOW &&
                  m.active_deck() == 1 && m.knob_value(0, 4) == d1_eq,
              "v40 set_four_deck(false) from D3_EQ_LOW -> D1_EQ_LOW preserving knobs");

        m.set_four_deck(true);
        check(m.is_1p_4deck(), "v40 set_four_deck(true) re-enables 4-deck mode");
        check(walk_4d(m, xboxdj::D2_VOL), "v40 switch test walk D2_VOL");
        g = GamepadInput{};
        g.righty = 1.0f;
        run_col(m, g, 5);
        const int d2_vol = m.knob_value(1, 7);
        check(walk_4d(m, xboxdj::D4_PLAY), "v40 switch test walk D4_PLAY");
        m.set_four_deck(false);
        check(!m.four_deck() && m.focused() == xboxdj::D2_PLAY && m.active_deck() == 2 &&
                  m.knob_value(1, 7) == d2_vol,
              "v40 set_four_deck(false) from D4_PLAY -> D2_PLAY preserving knobs");
    }
}

// v4.1: Hold X + Y solo clean-cut into the focused deck or focused hotcue (HC1..HC8).
static void test_v41_solo_cut() {
    auto bfs_hop_4d = [](const Mapper& m, NodeId from, NodeId target) -> std::optional<Hop> {
        if (from == target) return std::nullopt;
        std::unordered_set<NodeId> seen{from};
        struct QItem { NodeId node; NodeId first; int axis; int sign; };
        std::queue<QItem> q;
        const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
        for (const auto& d : dirs) {
            const NodeId nxt = m.neighbor(from, d[0], d[1]);
            if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                q.push({nxt, nxt, d[0], d[1]});
            }
        }
        while (!q.empty()) {
            const QItem cur = q.front();
            q.pop();
            if (cur.node == target) {
                return Hop{cur.first,
                           cur.axis == 1 ? static_cast<float>(cur.sign) : 0.0f,
                           cur.axis == 2 ? static_cast<float>(cur.sign) : 0.0f};
            }
            for (const auto& d : dirs) {
                const NodeId nxt = m.neighbor(cur.node, d[0], d[1]);
                if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                    q.push({nxt, cur.first, cur.axis, cur.sign});
                }
            }
        }
        return std::nullopt;
    };

    auto walk_4d = [&](Mapper& m, NodeId target) -> bool {
        for (int guard = 0; guard < 200 && m.focused() != target; ++guard) {
            auto hop = bfs_hop_4d(m, m.focused(), target);
            if (!hop) return false;
            GamepadInput g;
            g.leftx = hop->lx;
            g.lefty = hop->ly;
            feed(m, g, 1);
            feed(m, GamepadInput{}, 1);
            if (m.focused() != hop->next) return false;
        }
        return m.focused() == target;
    };

    auto any_note = [](const std::vector<MidiEvent>& evs, int note) {
        for (const auto& e : evs)
            if ((e.type == MidiEvent::Type::NoteOn || e.type == MidiEvent::Type::NoteOff) &&
                e.data1 == note)
                return true;
        return false;
    };

    auto any_ch = [](const std::vector<MidiEvent>& evs, int ch) {
        for (const auto& e : evs)
            if (e.channel == ch) return true;
        return false;
    };

    // a. 1P 4-Deck on hotcue (D3_HC3)
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        // Move XF off center and lower D3 Vol below 100 so cut/raise effects are observable.
        GamepadInput g;
        g.lt = 1.0f;
        run_col(m, g, 4);
        check(m.knob_value(2, 8) != 64, "v41 4D-a XF moved off center");
        check(walk_4d(m, xboxdj::D3_VOL), "v41 4D-a walk to D3_VOL");
        g = GamepadInput{};
        g.righty = 1.0f;
        run_col(m, g, 16);
        check(m.knob_value(3, 7) <= 50, "v41 4D-a D3 Vol lowered <= 50");
        check(walk_4d(m, xboxdj::D3_HC3), "v41 4D-a walk to D3_HC3");

        g = GamepadInput{};
        g.x = true;
        auto ev_x = run_col(m, g, 1);
        check(ev_x.empty(), "v41 4D-a X press is silent");
        g.y = true;
        auto ev_xy = run_col(m, g, 2); // frame 1 triggers solo cut; frame 2 held is silent

        for (int ch : {0, 1, 4}) {
            auto vols = cc_values(ev_xy, ch, 7);
            check(vols.size() == 1 && vols.front() == 0 && m.knob_value(ch, 7) == 0,
                  "v41 4D-a cuts Vol ch" + std::to_string(ch) + " to 0");
            check(count_note(ev_xy, MidiEvent::Type::NoteOn, ch, 70) == 1 &&
                      count_note(ev_xy, MidiEvent::Type::NoteOff, ch, 70) == 1,
                  "v41 4D-a pulses note 70 on ch" + std::to_string(ch));
        }
        auto xfs = cc_values(ev_xy, 2, 8);
        check(xfs.size() == 1 && xfs.front() == 64 && m.knob_value(2, 8) == 64,
              "v41 4D-a centers Crossfader ch2 CC8 = 64");
        auto d3v = cc_values(ev_xy, 3, 7);
        check(d3v.size() == 1 && d3v.front() == 127 && m.knob_value(3, 7) == 127,
              "v41 4D-a slams D3 Vol ch3 CC7 = 127");
        auto cc12 = cc_values(ev_xy, 3, 12);
        check(cc12.size() == 1 && cc12.front() == 3,
              "v41 4D-a emits ch3 CC12 = 3");
        check(m.focused() == xboxdj::D3_HC3 && m.active_deck() == 3,
              "v41 4D-a keeps focus on D3_HC3");
        check(m.last_event() == "SOLO->D3 HC3",
              "v41 4D-a records SOLO->D3 HC3");
        check(!any_note(ev_xy, 38), "v41 4D-a emits NO Sync (note 38)");

        // Release Y then X: no Sync, no Track Load (note 44).
        g.y = false;
        auto ev_ry = run_col(m, g, 1);
        g.x = false;
        auto ev_rx = run_col(m, g, 1);
        check(!any_note(ev_ry, 38) && !any_note(ev_ry, 44) &&
                  !any_note(ev_rx, 38) && !any_note(ev_rx, 44),
              "v41 4D-a releasing Y then X emits NO Sync and NO Track Load (note 44)");
    }

    // b. 1P 4-Deck on non-hotcue (D4_PLAY) always slams Vol to 127.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D4_VOL), "v41 4D-b walk to D4_VOL");
        GamepadInput g;
        g.righty = -1.0f;
        run_col(m, g, 10);
        const int start_vol = m.knob_value(4, 7);
        check(start_vol >= 120, "v41 4D-b D4 Vol raised >= 120");
        check(walk_4d(m, xboxdj::D4_PLAY), "v41 4D-b walk to D4_PLAY");

        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev_xy = run_col(m, g, 1);

        for (int ch : {0, 1, 3}) {
            auto vols = cc_values(ev_xy, ch, 7);
            check(vols.size() == 1 && vols.front() == 0 && m.knob_value(ch, 7) == 0,
                  "v41 4D-b cuts Vol ch" + std::to_string(ch) + " to 0");
            check(count_note(ev_xy, MidiEvent::Type::NoteOn, ch, 70) == 1 &&
                      count_note(ev_xy, MidiEvent::Type::NoteOff, ch, 70) == 1,
                  "v41 4D-b pulses note 70 on ch" + std::to_string(ch));
        }
        auto d4v = cc_values(ev_xy, 4, 7);
        check(d4v.size() == 1 && d4v.front() == 127 && m.knob_value(4, 7) == 127,
              "v41 4D-b slams D4 Vol ch4 CC7 = 127");
        auto cc12 = cc_values(ev_xy, 4, 12);
        check(cc12.size() == 1 && cc12.front() == 0,
              "v41 4D-b emits ch4 CC12 = 0");
        check(m.last_event() == "SOLO->D4" && m.focused() == xboxdj::D4_PLAY &&
                  !any_note(ev_xy, 38),
              "v41 4D-b records SOLO->D4, keeps focus on D4_PLAY, no Sync");

        g.y = false;
        run_col(m, g, 1);
        g.x = false;
        auto ev_rx = run_col(m, g, 1);
        check(!any_note(ev_rx, 44), "v41 4D-b X release emits NO Track Load (note 44)");
    }

    // c. 1P 2-Deck on hotcue (D2_HC6) & repeat emission.
    {
        Mapper m;
        GamepadInput g;
        g.rt = 1.0f;
        run_col(m, g, 4);
        check(walk_to(m, xboxdj::D2_VOL), "v41 2D-c walk to D2_VOL");
        g = GamepadInput{};
        g.righty = 1.0f;
        run_col(m, g, 6);
        check(m.knob_value(1, 7) < 100, "v41 2D-c D2 Vol lowered below 100");
        check(walk_to(m, xboxdj::D2_HC6), "v41 2D-c walk to D2_HC6");

        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev1 = run_col(m, g, 1);

        check(cc_values(ev1, 0, 7).size() == 1 && cc_values(ev1, 0, 7).front() == 0 &&
                  count_note(ev1, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  count_note(ev1, MidiEvent::Type::NoteOff, 0, 70) == 1,
              "v41 2D-c cuts D1 (ch0 CC7=0 + note 70)");
        check(cc_values(ev1, 2, 8).size() == 1 && cc_values(ev1, 2, 8).front() == 64 &&
                  cc_values(ev1, 1, 7).size() == 1 && cc_values(ev1, 1, 7).front() == 127 &&
                  cc_values(ev1, 1, 12).size() == 1 && cc_values(ev1, 1, 12).front() == 6,
              "v41 2D-c XF=64, D2 Vol=127, ch1 CC12=6");
        check(!any_ch(ev1, 3) && !any_ch(ev1, 4), "v41 2D-c leaves ch3/ch4 untouched");
        check(m.last_event() == "SOLO->D2 HC6" && m.focused() == xboxdj::D2_HC6 &&
                  !any_note(ev1, 38),
              "v41 2D-c records SOLO->D2 HC6, keeps focus on D2_HC6, no Sync");

        g.y = false;
        run_col(m, g, 1);
        g.x = false;
        auto rel1 = run_col(m, g, 1);
        check(!any_note(rel1, 44), "v41 2D-c first release emits NO Track Load");

        // Second X+Y press unconditionally emits ch1 CC12 = 6 again.
        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev2 = run_col(m, g, 1);
        check(cc_values(ev2, 1, 12).size() == 1 && cc_values(ev2, 1, 12).front() == 6 &&
                  cc_values(ev2, 0, 7).size() == 1 && cc_values(ev2, 0, 7).front() == 0 &&
                  count_note(ev2, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  m.last_event() == "SOLO->D2 HC6",
              "v41 2D-c second X+Y unconditionally emits ch1 CC12=6 again");
        g.y = false;
        run_col(m, g, 1);
        g.x = false;
        auto rel2 = run_col(m, g, 1);
        check(!any_note(rel2, 44), "v41 2D-c second release emits NO Track Load");
    }

    // d. 2P B2B isolation: P1 (Left) on D3_HC2 (active_deck=3).
    {
        Mapper p1(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Left);
        // Move shared XF off center to confirm solo cut leaves it untouched.
        p1.sync_crossfader(28.0, 28);
        // Tap LB to switch P1 to D3.
        GamepadInput g;
        g.lb = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        check(p1.active_deck() == 3, "v41 2P-d P1 switched to D3 via LB tap");

        // Navigate on Left side to HC2 slot (D1_HC2 maps to D3_HC2 when active_deck=3).
        check(walk_to(p1, xboxdj::D1_HC2), "v41 2P-d P1 walk to D3_HC2 slot");
        check(p1.focused_id_str() == "D3_HC2" && p1.active_deck() == 3,
              "v41 2P-d P1 focused on D3_HC2");

        g = GamepadInput{};
        g.x = true;
        run_col(p1, g, 1);
        g.y = true;
        auto ev = run_col(p1, g, 1);

        check(cc_values(ev, 0, 7).size() == 1 && cc_values(ev, 0, 7).front() == 0 &&
                  count_note(ev, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  count_note(ev, MidiEvent::Type::NoteOff, 0, 70) == 1,
              "v41 2P-d cuts ONLY D1 (ch0 CC7=0 + note 70)");
        check(cc_values(ev, 3, 12).size() == 1 && cc_values(ev, 3, 12).front() == 2 &&
                  cc_values(ev, 3, 7).size() == 1 && cc_values(ev, 3, 7).front() == 127,
              "v41 2P-d emits ch3 CC12=2 and ch3 CC7=127");
        check(cc_values(ev, 2, 8).empty() && p1.crossfader_sent() == 28,
              "v41 2P-d leaves shared Crossfader (ch2 CC8) untouched");
        check(!any_ch(ev, 1) && !any_ch(ev, 4),
              "v41 2P-d leaves P2 channels ch1/ch4 completely untouched");
        check(p1.last_event() == "SOLO->D3 HC2" && !any_note(ev, 38),
              "v41 2P-d records SOLO->D3 HC2 and emits NO Sync");

        g.y = false;
        run_col(p1, g, 1);
        g.x = false;
        auto rel = run_col(p1, g, 1);
        check(!any_note(rel, 44), "v41 2P-d release emits NO Track Load");
    }
}

// v4.2: Hold X + M2 (dpad_right) automated EQ blend / bass-swap drop.
static void test_v42_eq_blend_drop() {
    auto bfs_hop_4d = [](const Mapper& m, NodeId from, NodeId target) -> std::optional<Hop> {
        if (from == target) return std::nullopt;
        std::unordered_set<NodeId> seen{from};
        struct QItem { NodeId node; NodeId first; int axis; int sign; };
        std::queue<QItem> q;
        const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
        for (const auto& d : dirs) {
            const NodeId nxt = m.neighbor(from, d[0], d[1]);
            if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                q.push({nxt, nxt, d[0], d[1]});
            }
        }
        while (!q.empty()) {
            const QItem cur = q.front();
            q.pop();
            if (cur.node == target) {
                return Hop{cur.first,
                           cur.axis == 1 ? static_cast<float>(cur.sign) : 0.0f,
                           cur.axis == 2 ? static_cast<float>(cur.sign) : 0.0f};
            }
            for (const auto& d : dirs) {
                const NodeId nxt = m.neighbor(cur.node, d[0], d[1]);
                if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                    q.push({nxt, cur.first, cur.axis, cur.sign});
                }
            }
        }
        return std::nullopt;
    };

    auto walk_4d = [&](Mapper& m, NodeId target) -> bool {
        for (int guard = 0; guard < 200 && m.focused() != target; ++guard) {
            auto hop = bfs_hop_4d(m, m.focused(), target);
            if (!hop) return false;
            GamepadInput g;
            g.leftx = hop->lx;
            g.lefty = hop->ly;
            feed(m, g, 1);
            feed(m, GamepadInput{}, 1);
            if (m.focused() != hop->next) return false;
        }
        return m.focused() == target;
    };

    auto any_note = [](const std::vector<MidiEvent>& evs, int note) {
        for (const auto& e : evs)
            if ((e.type == MidiEvent::Type::NoteOn || e.type == MidiEvent::Type::NoteOff) &&
                e.data1 == note)
                return true;
        return false;
    };

    auto any_ch = [](const std::vector<MidiEvent>& evs, int ch) {
        for (const auto& e : evs)
            if (e.channel == ch) return true;
        return false;
    };

    // a. 1P 4-Deck on D3_HC3
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        GamepadInput g;
        g.lt = 1.0f;
        run_col(m, g, 4);
        check(m.knob_value(2, 8) != 64, "v42 4D-a XF moved off center");

        // Tweak D3 knobs off neutral so incoming reset to 127/127/127/64/127 is verified.
        check(walk_4d(m, xboxdj::D3_VOL), "v42 4D-a walk to D3_VOL");
        g = GamepadInput{}; g.righty = 1.0f; run_col(m, g, 16);
        check(m.knob_value(3, 7) <= 50, "v42 4D-a D3 Vol lowered <= 50");
        check(walk_4d(m, xboxdj::D3_EQ_HIGH), "v42 4D-a walk to D3_EQ_HIGH");
        g = GamepadInput{}; g.righty = -1.0f; run_col(m, g, 6);
        check(walk_4d(m, xboxdj::D3_EQ_MID), "v42 4D-a walk to D3_EQ_MID");
        g = GamepadInput{}; g.righty = 1.0f; run_col(m, g, 6);
        check(walk_4d(m, xboxdj::D3_EQ_LOW), "v42 4D-a walk to D3_EQ_LOW");
        g = GamepadInput{}; g.righty = 1.0f; run_col(m, g, 6);
        check(walk_4d(m, xboxdj::D3_FILTER), "v42 4D-a walk to D3_FILTER");
        g = GamepadInput{}; g.righty = -1.0f; run_col(m, g, 6);

        // Remember outgoing volumes (all default 100, adjust D1 to 84 to verify preservation).
        check(walk_4d(m, xboxdj::D1_VOL), "v42 4D-a walk to D1_VOL");
        g = GamepadInput{}; g.righty = 1.0f; run_col(m, g, 5);
        const int d1_vol = m.knob_value(0, 7);
        const int d2_vol = m.knob_value(1, 7);
        const int d4_vol = m.knob_value(4, 7);

        check(walk_4d(m, xboxdj::D3_HC3), "v42 4D-a walk to D3_HC3");
        // Mark all other decks (D1, D2, D4) as playing to exercise multi-deck EQ blend drop.
        m.set_playing_mask(0b1011);

        g = GamepadInput{};
        g.x = true;
        auto ev_x = run_col(m, g, 1);
        check(ev_x.empty(), "v42 4D-a X press is silent");
        g.dpad_right = true;
        auto ev_xm2 = run_col(m, g, 2); // frame 1 triggers EQ drop; frame 2 held is silent

        for (int ch : {0, 1, 4}) {
            auto hi = cc_values(ev_xm2, ch, 2);
            auto mid = cc_values(ev_xm2, ch, 3);
            auto lo = cc_values(ev_xm2, ch, 4);
            check(hi.size() == 1 && hi.front() == 95 && m.knob_value(ch, 2) == 95,
                  "v42 4D-a outgoing ch" + std::to_string(ch) + " Hi=95");
            check(mid.size() == 1 && mid.front() == 95 && m.knob_value(ch, 3) == 95,
                  "v42 4D-a outgoing ch" + std::to_string(ch) + " Mid=95");
            check(lo.size() == 1 && lo.front() == 0 && m.knob_value(ch, 4) == 0,
                  "v42 4D-a outgoing ch" + std::to_string(ch) + " Lo=0");
            check(cc_values(ev_xm2, ch, 7).empty(),
                  "v42 4D-a outgoing ch" + std::to_string(ch) + " Vol untouched");
            check(count_note(ev_xm2, MidiEvent::Type::NoteOn, ch, 70) == 0 &&
                      count_note(ev_xm2, MidiEvent::Type::NoteOff, ch, 70) == 0,
                  "v42 4D-a outgoing ch" + std::to_string(ch) + " NO stop note 70");
        }
        check(m.knob_value(0, 7) == d1_vol && m.knob_value(1, 7) == d2_vol &&
                  m.knob_value(4, 7) == d4_vol,
              "v42 4D-a outgoing Vol latches preserved");
        check(cc_values(ev_xm2, 2, 8).size() == 1 && cc_values(ev_xm2, 2, 8).front() == 64 &&
                  m.knob_value(2, 8) == 64,
              "v42 4D-a centers Crossfader ch2 CC8 = 64");
        check(cc_values(ev_xm2, 3, 2).size() == 1 && cc_values(ev_xm2, 3, 2).front() == 95 &&
                  cc_values(ev_xm2, 3, 3).size() == 1 && cc_values(ev_xm2, 3, 3).front() == 95 &&
                  cc_values(ev_xm2, 3, 4).size() == 1 && cc_values(ev_xm2, 3, 4).front() == 127 &&
                  cc_values(ev_xm2, 3, 5).size() == 1 && cc_values(ev_xm2, 3, 5).front() == 64 &&
                  cc_values(ev_xm2, 3, 7).size() == 1 && cc_values(ev_xm2, 3, 7).front() == 127 &&
                  m.knob_value(3, 7) == 127,
              "v42 4D-a incoming D3 Hi=95 Mid=95 Lo=127, Filter=64, Vol=127");
        check(cc_values(ev_xm2, 3, 12).size() == 1 && cc_values(ev_xm2, 3, 12).front() == 3,
              "v42 4D-a emits ch3 CC12 = 3");
        check(m.focused() == xboxdj::D3_HC3 && m.active_deck() == 3,
              "v42 4D-a keeps focus on D3_HC3");
        check(m.last_event() == "EQ DROP->D3 HC3",
              "v42 4D-a records EQ DROP->D3 HC3");

        g.dpad_right = false;
        run_col(m, g, 1);
        g.x = false;
        auto ev_rx = run_col(m, g, 1);
        check(!any_note(ev_rx, 44), "v42 4D-a releasing X emits NO Track Load (note 44)");
    }

    // b. 1P 2-Deck on D2_VOL (focus must NOT jump to D2_PLAY)
    {
        Mapper m;
        GamepadInput g;
        g.rt = 1.0f;
        run_col(m, g, 4);
        const int d1_vol = m.knob_value(0, 7);
        check(walk_to(m, xboxdj::D2_VOL), "v42 2D-b walk to D2_VOL");
        g = GamepadInput{}; g.righty = 1.0f; run_col(m, g, 6);
        check(m.knob_value(1, 7) < 100, "v42 2D-b D2 Vol lowered");

        g = GamepadInput{};
        g.x = true;
        run_col(m, g, 1);
        g.dpad_right = true;
        auto ev = run_col(m, g, 1);

        check(cc_values(ev, 0, 2).size() == 1 && cc_values(ev, 0, 2).front() == 95 &&
                  cc_values(ev, 0, 3).size() == 1 && cc_values(ev, 0, 3).front() == 95 &&
                  cc_values(ev, 0, 4).size() == 1 && cc_values(ev, 0, 4).front() == 0 &&
                  cc_values(ev, 0, 7).empty() && m.knob_value(0, 7) == d1_vol &&
                  !any_note(ev, 70),
              "v42 2D-b outgoing D1 Hi=95 Mid=95 Lo=0, Vol untouched, no note 70");
        check(cc_values(ev, 2, 8).size() == 1 && cc_values(ev, 2, 8).front() == 64,
              "v42 2D-b centers XF=64");
        check(cc_values(ev, 1, 2).size() == 1 && cc_values(ev, 1, 2).front() == 95 &&
                  cc_values(ev, 1, 3).size() == 1 && cc_values(ev, 1, 3).front() == 95 &&
                  cc_values(ev, 1, 4).size() == 1 && cc_values(ev, 1, 4).front() == 127 &&
                  cc_values(ev, 1, 5).size() == 1 && cc_values(ev, 1, 5).front() == 64 &&
                  cc_values(ev, 1, 7).size() == 1 && cc_values(ev, 1, 7).front() == 127 &&
                  cc_values(ev, 1, 12).size() == 1 && cc_values(ev, 1, 12).front() == 0,
              "v42 2D-b incoming D2 Hi=95 Mid=95 Lo=127, Filter=64, Vol=127, ch1 CC12=0");
        check(!any_ch(ev, 3) && !any_ch(ev, 4), "v42 2D-b leaves ch3/ch4 untouched");
        check(m.focused() == xboxdj::D2_VOL && m.last_event() == "EQ DROP->D2",
              "v42 2D-b keeps focus on D2_VOL (no PLAY jump) and records EQ DROP->D2");

        g.dpad_right = false;
        run_col(m, g, 1);
        g.x = false;
        auto ev_rx = run_col(m, g, 1);
        check(!any_note(ev_rx, 44), "v42 2D-b releasing X emits NO Track Load");
    }

    // c. 2P B2B isolation: P1 on D3_HC4 cuts EQ only on D1 (ch 0)
    {
        Mapper p1(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Left);
        p1.sync_crossfader(28.0, 28);
        GamepadInput g;
        g.lb = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        check(p1.active_deck() == 3, "v42 2P-c P1 switched to D3 via LB tap");
        check(walk_to(p1, xboxdj::D1_HC4), "v42 2P-c P1 walk to D3_HC4 slot");
        check(p1.focused_id_str() == "D3_HC4" && p1.active_deck() == 3,
              "v42 2P-c P1 focused on D3_HC4");

        g = GamepadInput{};
        g.x = true;
        run_col(p1, g, 1);
        g.dpad_right = true;
        auto ev = run_col(p1, g, 1);

        check(cc_values(ev, 0, 2).size() == 1 && cc_values(ev, 0, 2).front() == 95 &&
                  cc_values(ev, 0, 3).size() == 1 && cc_values(ev, 0, 3).front() == 95 &&
                  cc_values(ev, 0, 4).size() == 1 && cc_values(ev, 0, 4).front() == 0 &&
                  cc_values(ev, 0, 7).empty() && !any_note(ev, 70),
              "v42 2P-c cuts EQ ONLY on D1 (ch0, 95/95/0), Vol untouched, no note 70");
        check(cc_values(ev, 3, 2).size() == 1 && cc_values(ev, 3, 2).front() == 95 &&
                  cc_values(ev, 3, 3).size() == 1 && cc_values(ev, 3, 3).front() == 95 &&
                  cc_values(ev, 3, 4).size() == 1 && cc_values(ev, 3, 4).front() == 127 &&
                  cc_values(ev, 3, 5).size() == 1 && cc_values(ev, 3, 5).front() == 64 &&
                  cc_values(ev, 3, 7).size() == 1 && cc_values(ev, 3, 7).front() == 127 &&
                  cc_values(ev, 3, 12).size() == 1 && cc_values(ev, 3, 12).front() == 4,
              "v42 2P-c emits ch3 Hi=95 Mid=95 Lo=127, Filter=64, Vol=127, CC12=4");
        check(cc_values(ev, 2, 8).empty() && p1.crossfader_sent() == 28,
              "v42 2P-c leaves shared Crossfader untouched");
        check(!any_ch(ev, 1) && !any_ch(ev, 4),
              "v42 2P-c leaves P2 channels ch1/ch4 completely untouched");
        check(p1.last_event() == "EQ DROP->D3 HC4" && p1.focused_id_str() == "D3_HC4",
              "v42 2P-c records EQ DROP->D3 HC4 and keeps focus");

        g.dpad_right = false;
        run_col(p1, g, 1);
        g.x = false;
        auto rel = run_col(p1, g, 1);
        check(!any_note(rel, 44), "v42 2P-c release emits NO Track Load");
    }
}

// v4.3: Live 4-bit play-mask targeting (CC 125) and prev_deck_ fallback.
static void test_v43_playing_mask_targeting() {
    auto bfs_hop_4d = [](const Mapper& m, NodeId from, NodeId target) -> std::optional<Hop> {
        if (from == target) return std::nullopt;
        std::unordered_set<NodeId> seen{from};
        struct QItem { NodeId node; NodeId first; int axis; int sign; };
        std::queue<QItem> q;
        const int dirs[4][2] = {{1, 1}, {1, -1}, {2, 1}, {2, -1}};
        for (const auto& d : dirs) {
            const NodeId nxt = m.neighbor(from, d[0], d[1]);
            if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                q.push({nxt, nxt, d[0], d[1]});
            }
        }
        while (!q.empty()) {
            const QItem cur = q.front();
            q.pop();
            if (cur.node == target) {
                return Hop{cur.first,
                           cur.axis == 1 ? static_cast<float>(cur.sign) : 0.0f,
                           cur.axis == 2 ? static_cast<float>(cur.sign) : 0.0f};
            }
            for (const auto& d : dirs) {
                const NodeId nxt = m.neighbor(cur.node, d[0], d[1]);
                if (nxt != xboxdj::kNodeNone && seen.insert(nxt).second) {
                    q.push({nxt, cur.first, cur.axis, cur.sign});
                }
            }
        }
        return std::nullopt;
    };

    auto walk_4d = [&](Mapper& m, NodeId target) -> bool {
        for (int guard = 0; guard < 200 && m.focused() != target; ++guard) {
            auto hop = bfs_hop_4d(m, m.focused(), target);
            if (!hop) return false;
            GamepadInput g;
            g.leftx = hop->lx;
            g.lefty = hop->ly;
            feed(m, g, 1);
            feed(m, GamepadInput{}, 1);
            if (m.focused() != hop->next) return false;
        }
        return m.focused() == target;
    };

    auto any_note = [](const std::vector<MidiEvent>& evs, int note) {
        for (const auto& e : evs)
            if ((e.type == MidiEvent::Type::NoteOn || e.type == MidiEvent::Type::NoteOff) &&
                e.data1 == note)
                return true;
        return false;
    };

    auto any_ch = [](const std::vector<MidiEvent>& evs, int ch) {
        for (const auto& e : evs)
            if (e.channel == ch) return true;
        return false;
    };

    // a. 1P 4-Deck with playing_mask = 0b0001 (ONLY D1 playing) on D2_HC3: Hold X + M2.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D2_HC3), "v43 a walk to D2_HC3");
        m.set_playing_mask(0b0001);
        check(m.playing_mask() == 0b0001, "v43 a playing_mask == 0b0001");

        GamepadInput g;
        g.x = true;
        run_col(m, g, 1);
        g.dpad_right = true;
        auto ev = run_col(m, g, 1);

        check(cc_values(ev, 0, 2).size() == 1 && cc_values(ev, 0, 2).front() == 95 &&
                  cc_values(ev, 0, 3).size() == 1 && cc_values(ev, 0, 3).front() == 95 &&
                  cc_values(ev, 0, 4).size() == 1 && cc_values(ev, 0, 4).front() == 0 &&
                  cc_values(ev, 0, 7).empty() && !any_note(ev, 70),
              "v43 a ch0 (D1) gets Hi=95 Mid=95 Lo=0, no Vol/stop");
        check(cc_values(ev, 1, 2).size() == 1 && cc_values(ev, 1, 2).front() == 95 &&
                  cc_values(ev, 1, 3).size() == 1 && cc_values(ev, 1, 3).front() == 95 &&
                  cc_values(ev, 1, 4).size() == 1 && cc_values(ev, 1, 4).front() == 127 &&
                  cc_values(ev, 1, 5).size() == 1 && cc_values(ev, 1, 5).front() == 64 &&
                  cc_values(ev, 1, 7).size() == 1 && cc_values(ev, 1, 7).front() == 127 &&
                  cc_values(ev, 1, 12).size() == 1 && cc_values(ev, 1, 12).front() == 3,
              "v43 a ch1 (D2) gets 95/95/127/64/127 + CC12=3");
        check(cc_values(ev, 2, 8).size() == 1 && cc_values(ev, 2, 8).front() == 64,
              "v43 a ch2 CC8=64");
        check(!any_ch(ev, 3) && !any_ch(ev, 4),
              "v43 a ZERO MIDI events on ch3 (D3) and ch4 (D4)");
        check(m.knob_value(3, 4) == 64 && m.knob_value(4, 4) == 64,
              "v43 a idle D3/D4 EQ latches untouched");
    }

    // b. 1P 4-Deck with playing_mask = 0b0101 (D1 + D3 playing) on D2_PLAY: Hold X + M2.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D2_PLAY), "v43 b walk to D2_PLAY");
        m.set_playing_mask(0b0101);

        GamepadInput g;
        g.x = true;
        run_col(m, g, 1);
        g.dpad_right = true;
        auto ev = run_col(m, g, 1);

        for (int ch : {0, 3}) {
            check(cc_values(ev, ch, 2).size() == 1 && cc_values(ev, ch, 2).front() == 95 &&
                      cc_values(ev, ch, 3).size() == 1 && cc_values(ev, ch, 3).front() == 95 &&
                      cc_values(ev, ch, 4).size() == 1 && cc_values(ev, ch, 4).front() == 0 &&
                      cc_values(ev, ch, 7).empty() && !any_note(ev, 70),
                  "v43 b ch" + std::to_string(ch) + " gets Hi=95 Mid=95 Lo=0, no Vol/stop");
        }
        check(cc_values(ev, 1, 2).size() == 1 && cc_values(ev, 1, 2).front() == 95 &&
                  cc_values(ev, 1, 3).size() == 1 && cc_values(ev, 1, 3).front() == 95 &&
                  cc_values(ev, 1, 4).size() == 1 && cc_values(ev, 1, 4).front() == 127 &&
                  cc_values(ev, 1, 5).size() == 1 && cc_values(ev, 1, 5).front() == 64 &&
                  cc_values(ev, 1, 7).size() == 1 && cc_values(ev, 1, 7).front() == 127 &&
                  cc_values(ev, 1, 12).size() == 1 && cc_values(ev, 1, 12).front() == 0,
              "v43 b ch1 (D2) gets 95/95/127/64/127 + CC12=0");
        check(cc_values(ev, 2, 8).size() == 1 && cc_values(ev, 2, 8).front() == 64,
              "v43 b ch2 CC8=64");
        check(!any_ch(ev, 4), "v43 b ZERO MIDI events on ch4 (D4)");
        check(m.knob_value(4, 4) == 64, "v43 b idle D4 EQ latch untouched");
    }

    // c. 1P 4-Deck with playing_mask = 0 (prev_deck_ fallback): D1 -> D2_VOL.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D1_VOL), "v43 c walk to D1_VOL");
        GamepadInput step;
        step.leftx = 1.0f;
        feed(m, step, 1);
        feed(m, GamepadInput{}, 1);
        check(m.focused() == xboxdj::D2_VOL && m.prev_deck() == 1 && m.playing_mask() == 0,
              "v43 c walked D1_VOL -> D2_VOL with prev_deck() == 1 and playing_mask == 0");

        GamepadInput g;
        g.x = true;
        run_col(m, g, 1);
        g.dpad_right = true;
        auto ev = run_col(m, g, 1);

        check(cc_values(ev, 0, 2).size() == 1 && cc_values(ev, 0, 2).front() == 95 &&
                  cc_values(ev, 0, 3).size() == 1 && cc_values(ev, 0, 3).front() == 95 &&
                  cc_values(ev, 0, 4).size() == 1 && cc_values(ev, 0, 4).front() == 0 &&
                  cc_values(ev, 0, 7).empty() && !any_note(ev, 70),
              "v43 c fallback targets ONLY D1 (ch0) 95/95/0, no Vol/stop");
        check(cc_values(ev, 1, 2).size() == 1 && cc_values(ev, 1, 2).front() == 95 &&
                  cc_values(ev, 1, 3).size() == 1 && cc_values(ev, 1, 3).front() == 95 &&
                  cc_values(ev, 1, 4).size() == 1 && cc_values(ev, 1, 4).front() == 127 &&
                  cc_values(ev, 1, 5).size() == 1 && cc_values(ev, 1, 5).front() == 64 &&
                  cc_values(ev, 1, 7).size() == 1 && cc_values(ev, 1, 7).front() == 127 &&
                  cc_values(ev, 1, 12).size() == 1 && cc_values(ev, 1, 12).front() == 0,
              "v43 c incoming D2 (ch1) gets 95/95/127/64/127 + CC12=0");
        check(cc_values(ev, 2, 8).size() == 1 && cc_values(ev, 2, 8).front() == 64,
              "v43 c ch2 CC8=64");
        check(!any_ch(ev, 3) && !any_ch(ev, 4),
              "v43 c ZERO MIDI events on ch3 (D3) and ch4 (D4)");
        check(m.knob_value(3, 2) == 64 && m.knob_value(3, 4) == 64 &&
                  m.knob_value(4, 2) == 64 && m.knob_value(4, 4) == 64,
              "v43 c idle D3/D4 latches completely untouched");
    }

    // d. 1P 4-Deck Hold X + Y with playing_mask = 0b0001 (ONLY D1 playing) on D2_HC3.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        check(walk_4d(m, xboxdj::D2_HC3), "v43 d walk to D2_HC3");
        m.set_playing_mask(0b0001);
        const int d3_vol = m.knob_value(3, 7);
        const int d4_vol = m.knob_value(4, 7);

        GamepadInput g;
        g.x = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev = run_col(m, g, 1);

        check(cc_values(ev, 0, 7).size() == 1 && cc_values(ev, 0, 7).front() == 0 &&
                  count_note(ev, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  count_note(ev, MidiEvent::Type::NoteOff, 0, 70) == 1,
              "v43 d cuts & stops ONLY D1 (ch0 CC7=0 + note 70)");
        check(cc_values(ev, 1, 7).size() == 1 && cc_values(ev, 1, 7).front() == 127 &&
                  cc_values(ev, 1, 12).size() == 1 && cc_values(ev, 1, 12).front() == 3,
              "v43 d launches D2 (ch1 CC7=127 + CC12=3)");
        check(cc_values(ev, 2, 8).size() == 1 && cc_values(ev, 2, 8).front() == 64,
              "v43 d ch2 CC8=64");
        check(!any_ch(ev, 3) && !any_ch(ev, 4),
              "v43 d ZERO MIDI events on ch3 (D3) and ch4 (D4)");
        check(m.knob_value(3, 7) == d3_vol && m.knob_value(4, 7) == d4_vol,
              "v43 d idle D3/D4 Vol knobs unchanged");
    }

    // e. 1P 2-Deck & 2P B2B isolation even when playing_mask = 0x0F.
    {
        // 1P 2-Deck
        Mapper m2;
        check(walk_to(m2, xboxdj::D2_HC1), "v43 e 2D walk to D2_HC1");
        m2.set_playing_mask(0x0F);
        GamepadInput g;
        g.x = true;
        run_col(m2, g, 1);
        g.dpad_right = true;
        auto ev2 = run_col(m2, g, 1);
        check(cc_values(ev2, 0, 2).size() == 1 && cc_values(ev2, 0, 2).front() == 95 &&
                  cc_values(ev2, 0, 3).size() == 1 && cc_values(ev2, 0, 3).front() == 95 &&
                  cc_values(ev2, 0, 4).size() == 1 && cc_values(ev2, 0, 4).front() == 0 &&
                  cc_values(ev2, 0, 7).empty() && !any_note(ev2, 70),
              "v43 e 2D outgoing ch0 95/95/0, no Vol/stop");
        check(cc_values(ev2, 1, 2).size() == 1 && cc_values(ev2, 1, 2).front() == 95 &&
                  cc_values(ev2, 1, 3).size() == 1 && cc_values(ev2, 1, 3).front() == 95 &&
                  cc_values(ev2, 1, 4).size() == 1 && cc_values(ev2, 1, 4).front() == 127 &&
                  cc_values(ev2, 1, 5).size() == 1 && cc_values(ev2, 1, 5).front() == 64 &&
                  cc_values(ev2, 1, 7).size() == 1 && cc_values(ev2, 1, 7).front() == 127 &&
                  cc_values(ev2, 1, 12).size() == 1 && cc_values(ev2, 1, 12).front() == 1,
              "v43 e 2D incoming ch1 95/95/127/64/127 + CC12=1");
        check(!any_ch(ev2, 3) && !any_ch(ev2, 4),
              "v43 e 2D ignores D3/D4 bits even when playing_mask=0x0F");

        // 2P B2B P1 isolation (both X+M2 and X+Y)
        Mapper p1(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Left);
        p1.sync_crossfader(28.0, 28);
        p1.set_playing_mask(0x0F);
        g = GamepadInput{};
        g.lb = true;
        run_col(p1, g, 1);
        run_col(p1, GamepadInput{}, 1);
        check(walk_to(p1, xboxdj::D1_HC2), "v43 e 2P P1 walk to D3_HC2 slot");

        g = GamepadInput{};
        g.x = true;
        run_col(p1, g, 1);
        g.dpad_right = true;
        auto ev_m2 = run_col(p1, g, 1);
        check(cc_values(ev_m2, 0, 2).size() == 1 && cc_values(ev_m2, 0, 2).front() == 95 &&
                  cc_values(ev_m2, 0, 3).size() == 1 && cc_values(ev_m2, 0, 3).front() == 95 &&
                  cc_values(ev_m2, 0, 4).size() == 1 && cc_values(ev_m2, 0, 4).front() == 0 &&
                  cc_values(ev_m2, 0, 7).empty() && !any_note(ev_m2, 70),
              "v43 e 2P X+M2 outgoing ONLY D1 (ch0) 95/95/0");
        check(cc_values(ev_m2, 3, 2).size() == 1 && cc_values(ev_m2, 3, 2).front() == 95 &&
                  cc_values(ev_m2, 3, 3).size() == 1 && cc_values(ev_m2, 3, 3).front() == 95 &&
                  cc_values(ev_m2, 3, 4).size() == 1 && cc_values(ev_m2, 3, 4).front() == 127 &&
                  cc_values(ev_m2, 3, 5).size() == 1 && cc_values(ev_m2, 3, 5).front() == 64 &&
                  cc_values(ev_m2, 3, 7).size() == 1 && cc_values(ev_m2, 3, 7).front() == 127 &&
                  cc_values(ev_m2, 3, 12).size() == 1 && cc_values(ev_m2, 3, 12).front() == 2,
              "v43 e 2P X+M2 incoming D3 (ch3) 95/95/127/64/127 + CC12=2");
        check(!any_ch(ev_m2, 1) && !any_ch(ev_m2, 2) && !any_ch(ev_m2, 4),
              "v43 e 2P X+M2 never touches P2 (ch1/ch4) or XF (ch2) even with playing_mask=0x0F");

        g.dpad_right = false;
        run_col(p1, g, 1);
        g.x = false;
        run_col(p1, g, 1);

        g = GamepadInput{};
        g.x = true;
        run_col(p1, g, 1);
        g.y = true;
        auto ev_xy = run_col(p1, g, 1);
        check(cc_values(ev_xy, 0, 7).size() == 1 && cc_values(ev_xy, 0, 7).front() == 0 &&
                  count_note(ev_xy, MidiEvent::Type::NoteOn, 0, 70) == 1 &&
                  count_note(ev_xy, MidiEvent::Type::NoteOff, 0, 70) == 1,
              "v43 e 2P X+Y cuts ONLY D1 (ch0 CC7=0 + note 70)");
        check(cc_values(ev_xy, 3, 7).size() == 1 && cc_values(ev_xy, 3, 7).front() == 127 &&
                  cc_values(ev_xy, 3, 12).size() == 1 && cc_values(ev_xy, 3, 12).front() == 2,
              "v43 e 2P X+Y launches D3 (ch3 CC7=127 + CC12=2)");
        check(!any_ch(ev_xy, 1) && !any_ch(ev_xy, 2) && !any_ch(ev_xy, 4),
              "v43 e 2P X+Y never touches P2 (ch1/ch4) or XF (ch2) even with playing_mask=0x0F");
    }
}

// v4.4: LB+RB+Y auto-sync all loaded decks to playing leader (ch 2 note 53 / 0x35).
static void test_v44_auto_sync_all() {
    auto has_note_38 = [](const std::vector<MidiEvent>& evs) {
        for (const auto& e : evs)
            if ((e.type == MidiEvent::Type::NoteOn || e.type == MidiEvent::Type::NoteOff) &&
                e.data1 == 38)
                return true;
        return false;
    };

    // 1. 1P 2-Deck: emits ch 2 note 53 On/Off, records "SYNC ALL", no note 38,
    //    focus unchanged, no repeat while Y held, suppresses mirror on bumper release.
    {
        Mapper m;
        check(walk_to(m, xboxdj::D1_VOL), "v44 2D walk to D1_VOL");
        GamepadInput g;
        g.lb = true;
        g.rb = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev = run_col(m, g, 3); // frame 1 triggers; frames 2..3 must NOT repeat
        check(count_note(ev, MidiEvent::Type::NoteOn, 2, 53) == 1 &&
                  count_note(ev, MidiEvent::Type::NoteOff, 2, 53) == 1 &&
                  !has_note_38(ev) &&
                  m.last_event() == "SYNC ALL" &&
                  m.focused() == xboxdj::D1_VOL &&
                  m.active_deck() == 1 &&
                  !m.y_held(),
              "v44 2D LB+RB+Y emits single ch2 note 53 On/Off, SYNC ALL, no note 38, focus kept");
        // Release RB then LB: chord suppresses mirror jump from D1_VOL to D2_VOL.
        g.y = false;
        run_col(m, g, 1);
        g.rb = false;
        run_col(m, g, 1);
        g.lb = false;
        run_col(m, g, 1);
        check(m.focused() == xboxdj::D1_VOL && m.active_deck() == 1,
              "v44 2D LB+RB+Y suppresses mirror jump on bumper release");

        // Gated off in Library Mode.
        g = GamepadInput{};
        g.start = true;
        run_col(m, g, 1);
        run_col(m, GamepadInput{}, 1);
        check(m.library_mode(), "v44 2D entered Library Mode");
        g = GamepadInput{};
        g.lb = true;
        g.rb = true;
        g.y = true;
        auto ev_lib = run_col(m, g, 2);
        check(count_note(ev_lib, MidiEvent::Type::NoteOn, 2, 53) == 0 &&
                  !has_note_38(ev_lib) &&
                  m.library_mode(),
              "v44 2D LB+RB+Y gated off in Library Mode");
    }

    // 2. 1P 4-Deck on D3_EQ_LOW: emits ch 2 note 53, no deck-flip on release, focus preserved.
    {
        Mapper m(xboxdj::MapperConfig{}, xboxdj::PlayerSide::Single, /*four_deck=*/true);
        // Walk CROSSFADER -> D1_VOL -> D1_PFL -> D1_FILTER -> D1_EQ_LOW, then LB flip to D3_EQ_LOW.
        GamepadInput up;
        up.lefty = -1.0f;
        for (int i = 0; i < 4; ++i) {
            feed(m, up, 1);
            feed(m, GamepadInput{}, 1);
        }
        GamepadInput lb;
        lb.lb = true;
        run_col(m, lb, 1);
        run_col(m, GamepadInput{}, 1);
        check(m.focused() == xboxdj::D3_EQ_LOW && m.active_deck() == 3,
              "v44 4D anchored on D3_EQ_LOW");

        GamepadInput g;
        g.lb = true;
        g.rb = true;
        run_col(m, g, 1);
        g.y = true;
        auto ev = run_col(m, g, 3);
        check(count_note(ev, MidiEvent::Type::NoteOn, 2, 53) == 1 &&
                  count_note(ev, MidiEvent::Type::NoteOff, 2, 53) == 1 &&
                  !has_note_38(ev) &&
                  m.last_event() == "SYNC ALL" &&
                  m.focused() == xboxdj::D3_EQ_LOW &&
                  m.active_deck() == 3,
              "v44 4D LB+RB+Y on D3_EQ_LOW emits single ch2 note 53, SYNC ALL, no note 38");
        g.y = false;
        run_col(m, g, 1);
        g.lb = false;
        run_col(m, g, 1);
        g.rb = false;
        run_col(m, g, 1);
        check(m.focused() == xboxdj::D3_EQ_LOW && m.active_deck() == 3,
              "v44 4D LB+RB+Y suppresses deck-flip on bumper release");
    }

    // 3. 2P B2B (both Left and Right sides).
    {
        for (auto side : {xboxdj::PlayerSide::Left, xboxdj::PlayerSide::Right}) {
            Mapper m(xboxdj::MapperConfig{}, side);
            const NodeId start_focus = m.focused();
            const int start_deck = m.active_deck();
            const std::string tag = (side == xboxdj::PlayerSide::Left) ? "P1" : "P2";

            GamepadInput g;
            g.lb = true;
            g.rb = true;
            run_col(m, g, 1);
            g.y = true;
            auto ev = run_col(m, g, 3);
            check(count_note(ev, MidiEvent::Type::NoteOn, 2, 53) == 1 &&
                      count_note(ev, MidiEvent::Type::NoteOff, 2, 53) == 1 &&
                      !has_note_38(ev) &&
                      m.last_event() == "SYNC ALL" &&
                      m.focused() == start_focus &&
                      m.active_deck() == start_deck,
                  "v44 2P " + tag + " LB+RB+Y emits single ch2 note 53, SYNC ALL, focus kept");
            g.y = false;
            run_col(m, g, 1);
            g.lb = false;
            run_col(m, g, 1);
            g.rb = false;
            run_col(m, g, 1);
            check(m.focused() == start_focus && m.active_deck() == start_deck,
                  "v44 2P " + tag + " LB+RB+Y suppresses deck-flip on bumper release");
        }
    }
}

int main() {
    std::printf("Spatial Console v4.4 mapper tests\n");
    test_initial_state();
    test_always_on_nav();
    test_nav_timing();
    test_neighbor_walks();
    test_start_nodes();
    test_deck_tracking();
    test_b_y_x();
    test_x_hold_loop();
    test_zone_jumps();
    test_lb_rb_mirror();
    test_bumper_chord_reset();
    test_right_stick();
    test_r3_reset();
    test_r3_hotcue_clear();
    test_a_activate();
    test_v34();
    test_v37();
    test_v38_relative_rate();
    test_v39_2p_4deck();
    test_dual_eq_swap();
    test_v40_1p_4deck();
    test_v41_solo_cut();
    test_v42_eq_blend_drop();
    test_v43_playing_mask_targeting();
    test_v44_auto_sync_all();
    test_dpad();
    test_lt_rt_crossfader();
    test_json_config();
    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::printf("%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}