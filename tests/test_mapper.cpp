// Unit tests for the Spatial Console v3.4 mapper (pure C++, no SDL/ALSA).
#include "../src/mapper.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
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
    check(m.focused() == xboxdj::D1_PLAY && m.scratch_deck() == 0,
          "L3 press does not jump until release");
    g.l3 = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_HC1 && !m.library_mode(),
          "L3 quick tap release -> Hotcue 1 D1");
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
    check(m.focused() == xboxdj::D2_PLAY && m.scratch_deck() == 0,
          "L3 press does not jump until release (deck 2)");
    g.l3 = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D2_HC1, "L3 quick tap release -> Hotcue 1 D2");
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
    check(xboxdj::kNodeCount == 37, "kNodeCount == 37");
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

// v3.3: LB+RB chord + R3 = ultimate active-deck reset (all 7 knobs incl.
// Volume); the chord latches so bumper releases never mirror-jump.
static void test_bumper_chord_reset() {
    Mapper m;
    ensure_deck(m, 1);
    // Move deck 1 knobs off their defaults.
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "walk to HiEq D1");
    GamepadInput g;
    g.righty = -1.0f;
    run_col(m, g, 10); // EQ high up
    walk_to(m, xboxdj::D1_VOL);
    g = GamepadInput{};
    g.righty = 1.0f;
    run_col(m, g, 10); // vol down
    check(m.knob_value(0, 2) != 64 && m.knob_value(0, 7) != 100,
          "deck 1 knobs moved off defaults");
    // LB+RB chord: held bumpers alone never mirror-jump.
    g = GamepadInput{}; // stick centered: the reset must not be re-twisted
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_VOL, "LB+RB chord held: no mirror jump on press");
    // +R3 rising edge: reset all 7 deck-1 knobs, force-emit, event RESET D1.
    g.r3 = true;
    auto evs = run_col(m, g, 2); // frame 1: chord reset; frame 2: held, silent
    check(m.knob_value(0, 2) == 64 && m.knob_value(0, 3) == 64 &&
              m.knob_value(0, 4) == 64 && m.knob_value(0, 5) == 64 &&
              m.knob_value(0, 1) == 64 && m.knob_value(0, 10) == 64 &&
              m.knob_value(0, 7) == 100,
          "LB+RB+R3 resets all 7 deck 1 knobs (Vol = 100)");
    check(cc_values(evs, 0, 1).size() == 1 && cc_values(evs, 0, 2).size() == 1 &&
              cc_values(evs, 0, 3).size() == 1 && cc_values(evs, 0, 4).size() == 1 &&
              cc_values(evs, 0, 5).size() == 1 && cc_values(evs, 0, 10).size() == 1 &&
              cc_values(evs, 0, 7).size() == 1,
          "chord reset force-emits each of the 7 CCs exactly once");
    check(!cc_values(evs, 0, 2).empty() && cc_values(evs, 0, 2).front() == 64 &&
              cc_values(evs, 0, 7).front() == 100,
          "chord reset CC values: knobs 64, Vol 100");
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
    // Deck 2: chord resets ch1 knobs; single-node R3 is skipped that frame.
    ensure_deck(m, 2);
    check(walk_to(m, xboxdj::D2_EQ_HIGH), "walk to HiEq D2");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 10);
    check(m.knob_value(1, 2) != 64, "deck 2 knob moved off default");
    g = GamepadInput{}; // stick centered: the reset must not be re-twisted
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    g.r3 = true;
    evs = run_col(m, g, 2);
    check(m.knob_value(1, 2) == 64 && m.knob_value(1, 7) == 100 &&
              m.knob_value(1, 10) == 64,
          "LB+RB+R3 resets deck 2 knobs");
    check(m.last_event() == "RESET D2", "RESET D2 event recorded");
    // Focused D2_EQ_HIGH would double-emit CC 2 if single-node R3 also fired.
    check(cc_values(evs, 1, 2).size() == 1, "chord frame skips single-node R3 emit");
    // Latch cleared: plain R3 resets the focused knob again.
    g = GamepadInput{};
    run_col(m, g, 1);
    g.r3 = true;
    run_col(m, g, 1); // under 180 ms: arm only, reset waits for release
    g.r3 = false;
    evs = run_col(m, g, 1);
    check(cc_values(evs, 1, 2).size() == 1, "plain R3 still resets after chord");
}

// v3.3: R3 on a focused hotcue node clears it (notes 51..54, deck channel).
static void test_r3_hotcue_clear() {
    Mapper m;
    struct HcCase { NodeId node; int ch; int note; const char* event; };
    const HcCase cases[] = {
        {xboxdj::D1_HC1, 0, 51, "CLR HC1"},
        {xboxdj::D1_HC2, 0, 52, "CLR HC2"},
        {xboxdj::D1_HC3, 0, 53, "CLR HC3"},
        {xboxdj::D1_HC4, 0, 54, "CLR HC4"},
        {xboxdj::D2_HC1, 1, 51, "CLR HC1"},
        {xboxdj::D2_HC4, 1, 54, "CLR HC4"},
    };
    for (const auto& c : cases) {
        check(walk_to(m, c.node), "walk to hotcue node");
        GamepadInput g;
        g.r3 = true;
        run_col(m, g, 2); // held under 180 ms: no clear yet
        g.r3 = false;
        auto evs = run_col(m, g, 1); // quick tap fires on release
        check(count_note(evs, MidiEvent::Type::NoteOn, c.ch, c.note) == 1 &&
                  has_note(evs, MidiEvent::Type::NoteOff, c.ch, c.note, 0),
                  "R3 on hotcue -> single clear pulse On+Off");
        check(m.last_event() == c.event, "hotcue clear event recorded");
    }
    // R3 on a non-hotcue BTN (Cue) stays silent; chord+R3 on a hotcue does
    // NOT clear (the chord reset takes over).
    walk_to(m, xboxdj::D1_CUE);
    GamepadInput g;
    g.r3 = true;
    run_col(m, g, 2);
    g.r3 = false;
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
    run_col(m, g, 3); // held under 180 ms: reset waits for release
    g.r3 = false;
    auto evs = run_col(m, g, 1);
    check(m.knob_value(0, 7) == 100, "R3 resets Vol D1 to 100");
    check(cc_values(evs, 0, 7).size() == 1 && evs[0].data2 == 100,
          "R3 force-emits exactly one CC 100");
    // R3 on the crossfader (def 64).
    walk_to(m, xboxdj::CROSSFADER);
    g = GamepadInput{};
    g.rightx = 1.0f;
    run_col(m, g, 10);
    check(m.knob_value(2, 8) != 64, "crossfader moved off default");
    g = GamepadInput{};
    g.r3 = true;
    run_col(m, g, 1);
    g.r3 = false;
    evs = run_col(m, g, 1);
    check(m.knob_value(2, 8) == 64 && has_note(evs, MidiEvent::Type::ControlChange, 2, 8, 64),
          "R3 resets Crossfader to 64 with forced CC");
    // R3 on a [BTN] node is a no-op.
    walk_to(m, xboxdj::D1_CUE);
    g = GamepadInput{};
    g.r3 = true;
    run_col(m, g, 2);
    g.r3 = false;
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
    g.righty = 1.0f;
    evs = run_col(m, g, 4);
    check(m.knob_value(0, 7) < vol0 && m.focused() == xboxdj::D1_VOL,
          "right stick still turns the focused knob during override");
    g = GamepadInput{};
    run_col(m, g, 1);

    // L3 scratch: time arm, stick tick, release is NoteOff (no zone jump).
    const NodeId before = m.focused();
    g.l3 = true;
    evs = run_col(m, g, 8); // 160 ms
    check(m.scratch_deck() == 0 && count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 0 &&
              m.focused() == before,
          "L3 under 180 ms centered does not scratch or jump");
    evs = run_col(m, g, 1); // 180 ms
    check(m.scratch_deck() == 1 && count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 1 &&
              m.last_event() == "SCRATCH D1" && m.focused() == before,
          "L3 at 180 ms enters scratch D1");
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(has_note(evs, MidiEvent::Type::ControlChange, 0, 11, 80) && m.focused() == before,
          "L3 scratch tick is CC 11 centered at 64");
    g.l3 = false;
    g.leftx = 0.0f;
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 0 && count_note(evs, MidiEvent::Type::NoteOff, 0, 56) == 1 &&
              m.focused() == before,
          "scratch release is NoteOff, not a zone jump");

    // Immediate scratch on deflection, and a quick centered tap still jumps.
    g.l3 = true;
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 1 && count_note(evs, MidiEvent::Type::NoteOn, 0, 56) == 1 &&
              has_note(evs, MidiEvent::Type::ControlChange, 0, 11, 80),
          "L3 deflection enters scratch on the first frame");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(m.scratch_deck() == 0, "deflect scratch released");
    g.l3 = true;
    run_col(m, g, 1);
    g.l3 = false;
    run_col(m, g, 1);
    check(m.focused() == xboxdj::D1_HC1 && m.scratch_deck() == 0,
          "quick centered L3 tap jumps to Hotcue 1");

    // R3 scratch vs quick reset, and LB+RB+R3 never scratches.
    check(walk_to(m, xboxdj::D1_EQ_HIGH), "v34 walk to HiEq D1");
    g = GamepadInput{};
    g.righty = -1.0f;
    run_col(m, g, 6);
    const int eq = m.knob_value(0, 2);
    check(eq != 64, "eq moved before scratch");
    g = GamepadInput{};
    g.r3 = true;
    g.rightx = 1.0f;
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 2 && count_note(evs, MidiEvent::Type::NoteOn, 1, 56) == 1 &&
              has_note(evs, MidiEvent::Type::ControlChange, 1, 11, 80) &&
              m.last_event() == "SCRATCH D2" && m.knob_value(0, 2) == eq &&
              m.focused() == xboxdj::D1_EQ_HIGH,
          "R3 deflection scratches deck 2 and freezes the knob");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(m.scratch_deck() == 0 && count_note(evs, MidiEvent::Type::NoteOff, 1, 56) == 1 &&
              m.knob_value(0, 2) == eq,
          "R3 scratch release does not reset the knob");
    g.lb = true;
    g.rb = true;
    run_col(m, g, 1);
    g.r3 = true;
    g.rightx = 1.0f;
    evs = run_col(m, g, 2);
    check(m.last_event() == "RESET D1" && m.scratch_deck() == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 56) == 0 &&
              m.knob_value(0, 2) == 64 && m.focused() == xboxdj::D1_EQ_HIGH,
          "LB+RB+R3 resets immediately and never scratches");
    g = GamepadInput{};
    evs = run_col(m, g, 1);
    check(cc_values(evs, 0, 2).empty() && m.focused() == xboxdj::D1_EQ_HIGH,
          "chord release is not a second reset");

    // Library mode.
    check(walk_to(m, xboxdj::D2_FILTER), "v34 walk to Filter D2");
    check(m.active_deck() == 2, "deck 2 active before library");
    g = GamepadInput{};
    g.start = true;
    run_col(m, g, 1);
    check(m.library_mode() && m.focused() == xboxdj::D2_FILTER && m.active_deck() == 2 &&
              m.last_event() == "LIBRARY D2",
          "Start toggles Library Mode");
    g = GamepadInput{};
    g.lefty = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 44) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "library stick up is ch2 note 44");
    g.lefty = 0.0f;
    run_col(m, g, 1);
    g.leftx = 1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 47) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "library stick right is ch2 note 47");
    g.leftx = -1.0f;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 46) == 1, "library stick left is ch2 note 46");
    g = GamepadInput{};
    g.dpad_down = true;
    evs = run_col(m, g, 1);
    check(count_note(evs, MidiEvent::Type::NoteOn, 2, 45) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "library D-pad down is ch2 note 45");
    g = GamepadInput{};
    g.lb = true;
    run_col(m, g, 1);
    g.lb = false;
    run_col(m, g, 1);
    check(m.library_mode() && m.active_deck() == 1 && m.focused() == xboxdj::D2_FILTER,
          "LB tap in library switches to deck 1 without moving focus");
    const int filt = m.knob_value(1, 5);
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
    g.lt = 1.0f;
    evs = run_col(m, g, 4);
    check(!cc_values(evs, 2, 8).empty(), "LT crossfader stays active in library");
    g = GamepadInput{};
    g.a = true;
    evs = run_col(m, g, 1);
    check(!m.library_mode() && m.last_event() == "LOAD D1" &&
              count_note(evs, MidiEvent::Type::NoteOn, 0, 44) == 1 &&
              m.focused() == xboxdj::D2_FILTER,
          "library A loads the active deck and exits");
    g = GamepadInput{};
    run_col(m, g, 1);
    g.start = true;
    run_col(m, g, 1);
    check(m.library_mode(), "Start re-enters library");
    g.start = false;
    run_col(m, g, 1);
    g.b = true;
    evs = run_col(m, g, 1);
    check(!m.library_mode() && count_note(evs, MidiEvent::Type::NoteOn, 0, 46) == 0 &&
              count_note(evs, MidiEvent::Type::NoteOn, 1, 46) == 0,
          "B exits library without a beatloop");
    g = GamepadInput{};
    run_col(m, g, 1);
    check(walk_to(m, xboxdj::CROSSFADER), "graph walk still reaches Crossfader after library");
    check(xboxdj::kNodeCount == 37, "v3.4 keeps 37 nodes");
}

int main() {
    std::printf("Spatial Console v3.4 mapper tests\n");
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