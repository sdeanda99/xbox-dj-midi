/* Xbox DJ MIDI — Spatial Console v4.0 controller script for Mixxx 2.5.
 *
 * 85-node Mixxx LateNight spatial graph (Decks 1–4, hotcues 1–8), translated
 * by xbox-dj-midi (SDL3 gamepad -> ALSA Sequencer port "Xbox DJ MIDI").
 *
 * MIDI layout:
 *   Deck 1            = ch 1: NoteOn 0x90 / NoteOff 0x80 / CC 0xB0 ([Channel1])
 *   Deck 2            = ch 2: NoteOn 0x91 / NoteOff 0x81 / CC 0xB1 ([Channel2])
 *   Master / Library  = ch 3: NoteOn 0x92 / CC 0xB2 ([Master] / [Library])
 *   Deck 3 (P1 outer) = ch 4: NoteOn 0x93 / NoteOff 0x83 / CC 0xB3 ([Channel3])
 *   Deck 4 (P2 outer) = ch 5: NoteOn 0x94 / NoteOff 0x84 / CC 0xB4 ([Channel4])
 *
 * NoteOff fix: cue + hotcue1..8 are holdable momentaries. The XML maps BOTH
 * NoteOn (0x9n) and NoteOff (0x8n) to the same <key>; isPress() below turns
 * a press into 1 and a release into 0, so hotcues/cue can never stick on.
 *
 * v3.1: notes 0x30/0x31 = loop double / halve (X held + Left Stick),
 * Y toggles sync_enabled (SYNC indicator lights while locked).
 * v3.2: note 0x32 = Start/Rew transport node ("start" pulse) per deck.
 * v3.3: notes 0x33..0x36 = hotcue 1..4 clear (R3 on a focused hotcue node).
 * v3.4: note 0x37 = cue-play latch (play = 1); note 0x38 = scratch touch;
 *       CC 0x0B = scratch tick; ch3 notes 0x2E/0x2F = library focus prev/next.
 * v3.5: notes 0x39..0x3C = hotcue 5..8; notes 0x3D..0x40 = hotcue 5..8 clear.
 *       Bumper-hold stick spin is the scratch touch.
 * v3.6: ch3 notes 0x30..0x34 = library focus tracks / sidebar, enter, move
 *       left / right. 0x2E/0x2F stay for compatibility.
 * v3.7: notes 0x41 = syncOff (reset turns sync off without resetting rate),
 *       0x42 = dropCutPlay, 0x43 = dropCutHotcue1.
 * v3.8: CC 0x0A (rate) is a true relative encoder (64 = explicit R3 reset to 0.0;
 *       any other value applies signed delta (value - 64) / 126.0 to live rate).
 * v3.9: 2-Player B2B + 4-Deck support ([Channel3] ch4, [Channel4] ch5),
 *       same-side drop-cut notes 0x44/0x45 (D1<->D3, D2<->D4), 4-deck scratch.
 * v4.0: 1P 4-Deck mode arbitrary-pair drop-cut notes 0x46 (dropCutStopOut),
 *       0x47 (dropCutStartIn), 0x48 (dropCutStartInHC1) on all 4 decks.
 * v4.1: Hold X+Y solo clean-cut CC 0x0C (soloCutToHotcue) on all 4 decks:
 *       value 0 = play from playhead; value 1..8 = goto hotcue N + play.
 * v4.4: LB+RB+Y ch 3 note 0x35 (autoSyncAll) locks playing leader first,
 *       then enables sync across all loaded decks.
 *       231 controls, 59 handlers.
 *
 * Only real Mixxx 2.5 Controller Scripting APIs are used:
 * engine.getValue / engine.setValue / engine.setParameter / script.toggleControl
 * and engine.scratchEnable / scratchDisable / scratchTick.
 */
var XboxDJ = {};

// True only for a NoteOn with positive velocity (press), never a release.
function isPress(status, value) {
    return (status & 0xF0) === 0x90 && value > 0;
}

function deckNum(group) {
    if (group === "[Channel2]") return 2;
    if (group === "[Channel3]") return 3;
    if (group === "[Channel4]") return 4;
    return 1;
}

function sameSideOtherGroup(group) {
    if (group === "[Channel1]") return "[Channel3]";
    if (group === "[Channel3]") return "[Channel1]";
    if (group === "[Channel2]") return "[Channel4]";
    if (group === "[Channel4]") return "[Channel2]";
    return "[Channel2]";
}

XboxDJ._show4Conn = null;
XboxDJ._playConns = [];

XboxDJ.init = function (id, debugging) {
    var sync4 = function (val) {
        if (typeof midi !== "undefined" && midi && typeof midi.sendShortMsg === "function") {
            midi.sendShortMsg(0xB2, 0x7E, val ? 127 : 0);
        }
    };
    if (typeof engine.makeConnection === "function") {
        XboxDJ._show4Conn = engine.makeConnection("[Skin]", "show_4decks", sync4);
    }
    sync4(engine.getValue("[Skin]", "show_4decks"));

    var syncPlay = function () {
        if (typeof midi !== "undefined" && midi && typeof midi.sendShortMsg === "function") {
            var mask = 0;
            for (var d = 1; d <= 4; ++d) {
                if (engine.getValue("[Channel" + d + "]", "play") > 0) mask |= (1 << (d - 1));
            }
            midi.sendShortMsg(0xB2, 0x7D, mask);
        }
    };
    XboxDJ._playConns = [];
    if (typeof engine.makeConnection === "function") {
        for (var d = 1; d <= 4; ++d) {
            var c = engine.makeConnection("[Channel" + d + "]", "play", syncPlay);
            if (c) XboxDJ._playConns.push(c);
        }
    }
    syncPlay();
};

XboxDJ.shutdown = function () {
    if (XboxDJ._show4Conn && typeof XboxDJ._show4Conn.disconnect === "function") {
        XboxDJ._show4Conn.disconnect();
    }
    XboxDJ._show4Conn = null;
    if (XboxDJ._playConns) {
        for (var i = 0; i < XboxDJ._playConns.length; ++i) {
            var c = XboxDJ._playConns[i];
            if (c && typeof c.disconnect === "function") {
                c.disconnect();
            }
        }
    }
    XboxDJ._playConns = [];
};

// ---- Deck buttons -------------------------------------------------------

XboxDJ.playPause = function (channel, control, value, status, group) {
    if (isPress(status, value)) script.toggleControl(group, "play");
};

XboxDJ.cue = function (channel, control, value, status, group) {
    // Holdable: press = 1, release = 0 (NoteOff arrives via the 0x8n binding).
    engine.setValue(group, "cue_default", isPress(status, value) ? 1 : 0);
};

XboxDJ.sync = function (channel, control, value, status, group) {
    // Y = Sync lock toggle: Mixxx lights the SYNC indicator while enabled.
    if (isPress(status, value)) script.toggleControl(group, "sync_enabled");
};

XboxDJ.syncOff = function (channel, control, value, status, group) {
    // v3.7 LB+RB+R3 deck reset turns Sync off without resetting rate.
    if (isPress(status, value)) engine.setValue(group, "sync_enabled", 0);
};

XboxDJ.autoSyncAll = function (channel, control, value, status, group) {
    // v4.4 LB+RB+Y: lock playing deck as Sync Leader first (so its BPM never jumps),
    // then enable Sync across all loaded decks so queued tracks snap straight to it.
    if (!isPress(status, value)) return;
    var leader = 0;
    for (var d = 1; d <= 4; ++d) {
        var grp = "[Channel" + d + "]";
        if (engine.getValue(grp, "play") > 0) {
            if (leader === 0) leader = d;
            engine.setValue(grp, "sync_enabled", 1);
        }
    }
    if (leader > 0) {
        engine.setValue("[Channel" + leader + "]", "sync_leader", 1);
    }
    for (var d = 1; d <= 4; ++d) {
        var grp = "[Channel" + d + "]";
        if (engine.getValue(grp, "track_loaded") > 0 || engine.getValue(grp, "play") > 0) {
            engine.setValue(grp, "sync_enabled", 1);
        }
    }
};

XboxDJ.dropCutPlay = function (channel, control, value, status, group) {
    // v3.7 X+B: exit outgoing loop, stop outgoing deck, play incoming deck.
    if (isPress(status, value)) {
        var fromGroup = (group === "[Channel2]") ? "[Channel1]" : "[Channel2]";
        if (engine.getValue(fromGroup, "loop_enabled")) {
            engine.setValue(fromGroup, "reloop_toggle", 1);
            engine.setValue(fromGroup, "reloop_toggle", 0);
        }
        engine.setValue(fromGroup, "play", 0);
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.dropCutHotcue1 = function (channel, control, value, status, group) {
    // v3.7 X+A: exit outgoing loop, stop outgoing deck, jump HC1 + play incoming deck.
    if (isPress(status, value)) {
        var fromGroup = (group === "[Channel2]") ? "[Channel1]" : "[Channel2]";
        if (engine.getValue(fromGroup, "loop_enabled")) {
            engine.setValue(fromGroup, "reloop_toggle", 1);
            engine.setValue(fromGroup, "reloop_toggle", 0);
        }
        engine.setValue(fromGroup, "play", 0);
        if (engine.getValue(group, "hotcue_1_enabled")) {
            engine.setValue(group, "hotcue_1_goto", 1);
            engine.setValue(group, "hotcue_1_goto", 0);
        }
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.dropCutSameSidePlay = function (channel, control, value, status, group) {
    // v3.9 2P X+B: same-side drop-cut (D1<->D3 or D2<->D4).
    if (isPress(status, value)) {
        var fromGroup = sameSideOtherGroup(group);
        if (engine.getValue(fromGroup, "loop_enabled")) {
            engine.setValue(fromGroup, "reloop_toggle", 1);
            engine.setValue(fromGroup, "reloop_toggle", 0);
        }
        engine.setValue(fromGroup, "play", 0);
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.dropCutSameSideHotcue1 = function (channel, control, value, status, group) {
    // v3.9 2P X+A: same-side drop-cut to HC1 + play (D1<->D3 or D2<->D4).
    if (isPress(status, value)) {
        var fromGroup = sameSideOtherGroup(group);
        if (engine.getValue(fromGroup, "loop_enabled")) {
            engine.setValue(fromGroup, "reloop_toggle", 1);
            engine.setValue(fromGroup, "reloop_toggle", 0);
        }
        engine.setValue(fromGroup, "play", 0);
        if (engine.getValue(group, "hotcue_1_enabled")) {
            engine.setValue(group, "hotcue_1_goto", 1);
            engine.setValue(group, "hotcue_1_goto", 0);
        }
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.dropCutStopOut = function (channel, control, value, status, group) {
    // v4.0 1P 4-Deck arbitrary-pair drop-cut outgoing deck: exit loop + stop.
    if (isPress(status, value)) {
        if (engine.getValue(group, "loop_enabled")) {
            engine.setValue(group, "reloop_toggle", 1);
            engine.setValue(group, "reloop_toggle", 0);
        }
        engine.setValue(group, "play", 0);
    }
};

XboxDJ.dropCutStartIn = function (channel, control, value, status, group) {
    // v4.0 1P 4-Deck arbitrary-pair drop-cut incoming deck: play.
    if (isPress(status, value)) {
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.dropCutStartInHC1 = function (channel, control, value, status, group) {
    // v4.0 1P 4-Deck arbitrary-pair drop-cut incoming deck: HC1 + play.
    if (isPress(status, value)) {
        if (engine.getValue(group, "hotcue_1_enabled")) {
            engine.setValue(group, "hotcue_1_goto", 1);
            engine.setValue(group, "hotcue_1_goto", 0);
        }
        engine.setValue(group, "play", 1);
    }
};

XboxDJ.soloCutToHotcue = function (channel, control, value, status, group) {
    // v4.1 Hold X+Y solo clean-cut into focused deck/hotcue:
    // value 0 = play from current playhead; value 1..8 = goto hotcue N (if enabled) + play.
    if (value >= 1 && value <= 8) {
        var prefix = "hotcue_" + value + "_";
        if (engine.getValue(group, prefix + "enabled")) {
            engine.setValue(group, prefix + "goto", 1);
            engine.setValue(group, prefix + "goto", 0);
        }
    }
    engine.setValue(group, "play", 1);
};

XboxDJ.hotcue1 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_1_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue2 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_2_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue3 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_3_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue4 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_4_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue5 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_5_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue6 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_6_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue7 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_7_activate", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue8 = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_8_activate", isPress(status, value) ? 1 : 0);
};

// R3 on a focused hotcue node: clear hotcue N (v3.3). Press fires the clear
// pulse (1); the paired NoteOff sends 0, which Mixxx ignores.
XboxDJ.hotcue1Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_1_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue2Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_2_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue3Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_3_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue4Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_4_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue5Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_5_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue6Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_6_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue7Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_7_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.hotcue8Clear = function (channel, control, value, status, group) {
    engine.setValue(group, "hotcue_8_clear", isPress(status, value) ? 1 : 0);
};

XboxDJ.pfl = function (channel, control, value, status, group) {
    if (isPress(status, value)) script.toggleControl(group, "pfl");
};

XboxDJ.loadTrack = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        engine.setValue("[Library]", "focused_widget", 3);
        engine.setValue(group, "LoadSelectedTrack", 1);
        engine.setValue(group, "LoadSelectedTrack", 0);
    }
};

XboxDJ.beatloop = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        // Loop already running -> reloop/exit; otherwise start a beatloop.
        var k = engine.getValue(group, "loop_enabled") ? "reloop_toggle" : "beatloop_activate";
        engine.setValue(group, k, 1);
        engine.setValue(group, k, 0);
    }
};

// X held + Left Stick Up/Down: loop double / halve on the active deck.
XboxDJ.loopDouble = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        engine.setValue(group, "loop_double", 1);
        engine.setValue(group, "loop_double", 0);
    }
};

XboxDJ.loopHalve = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        engine.setValue(group, "loop_halve", 1);
        engine.setValue(group, "loop_halve", 0);
    }
};

// Start/Rew transport node (v3.2): note 0x32 -> "start" pulse.
XboxDJ.startTrack = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        engine.setValue(group, "start", 1);
        engine.setValue(group, "start", 0);
    }
};

XboxDJ.libraryUp = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        if (engine.getValue("[Library]", "focused_widget") === 0)
            engine.setValue("[Library]", "focused_widget", 3);
        engine.setValue("[Library]", "MoveVertical", -1);
    }
};

XboxDJ.libraryDown = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        if (engine.getValue("[Library]", "focused_widget") === 0)
            engine.setValue("[Library]", "focused_widget", 3);
        engine.setValue("[Library]", "MoveVertical", 1);
    }
};

// Holding Cue and tapping M2 or B: start playback without a separate play tap.
XboxDJ.cuePlayLatch = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue(group, "play", 1);
};

// Bumper-hold spin scratch (Deck 1..4). NoteOn enables, NoteOff disables.
XboxDJ.scratchTouch = function (channel, control, value, status, group) {
    var d = deckNum(group);
    if (isPress(status, value)) engine.scratchEnable(d, 128, 33 + 1 / 3, 1 / 8, (1 / 8) / 32);
    else engine.scratchDisable(d);
};

// CC 11 is centered at 64. A zero delta is not a tick.
XboxDJ.scratchTick = function (channel, control, value, status, group) {
    var d = deckNum(group);
    var dt = value - 64;
    if (dt !== 0) engine.scratchTick(d, dt);
};

XboxDJ.libraryFocusPrev = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "MoveFocusBackward", 1);
};

XboxDJ.libraryFocusNext = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "MoveFocusForward", 1);
};

// v3.6 library browser. focused_widget: 2 = sidebar, 3 = tracks.
XboxDJ.libraryFocusTracks = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "focused_widget", 3);
};

XboxDJ.libraryFocusSidebar = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "focused_widget", 2);
};

XboxDJ.libraryEnter = function (channel, control, value, status, group) {
    if (isPress(status, value)) {
        engine.setValue("[Library]", "GoToItem", 1);
        engine.setValue("[Library]", "focused_widget", 3);
    }
};

XboxDJ.libraryMoveLeft = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "MoveLeft", 1);
};

XboxDJ.libraryMoveRight = function (channel, control, value, status, group) {
    if (isPress(status, value)) engine.setValue("[Library]", "MoveRight", 1);
};

// ---- Deck knobs (latched relative CCs, 0..127) ---------------------------

XboxDJ.pregain = function (channel, control, value, status, group) {
    engine.setParameter(group, "pregain", value / 127.0);
};

XboxDJ.eqHigh = function (channel, control, value, status, group) {
    engine.setParameter("[EqualizerRack1_" + group + "_Effect1]", "parameter3", value / 127.0);
};

XboxDJ.eqMid = function (channel, control, value, status, group) {
    engine.setParameter("[EqualizerRack1_" + group + "_Effect1]", "parameter2", value / 127.0);
};

XboxDJ.eqLow = function (channel, control, value, status, group) {
    engine.setParameter("[EqualizerRack1_" + group + "_Effect1]", "parameter1", value / 127.0);
};

XboxDJ.filter = function (channel, control, value, status, group) {
    engine.setParameter("[QuickEffectRack1_" + group + "]", "super1", value / 127.0);
};

XboxDJ.volume = function (channel, control, value, status, group) {
    engine.setParameter(group, "volume", value / 127.0);
};

// Pitch/speed (v3.8 relative encoder): CC 10 = 64 is an explicit R3 reset to 0.0;
// any other value is a signed delta (value - 64) applied to Mixxx's live rate so
// nudging after Sync progresses smoothly instead of snapping back to midpoint.
XboxDJ.rate = function (channel, control, value, status, group) {
    if (value === 64) {
        engine.setValue(group, "rate", 0.0);
        return;
    }
    var cur = engine.getValue(group, "rate");
    var next = Math.max(-1.0, Math.min(1.0, cur + (value - 64) / 126.0));
    engine.setValue(group, "rate", next);
};

// ---- Master / Library knobs (ch 3) ---------------------------------------

XboxDJ.mainGain = function (channel, control, value, status, group) {
    engine.setParameter("[Master]", "gain", value / 127.0);
};

XboxDJ.headGain = function (channel, control, value, status, group) {
    engine.setParameter("[Master]", "headGain", value / 127.0);
};

// Horizontal knob: 64 = center.
XboxDJ.masterBalance = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "balance", Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// Horizontal headphone mix knob: 64 = center.
XboxDJ.headMix = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "headMix", Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// Always-on crossfader (LT/RT or CROSSFADER node): 64 = center.
XboxDJ.crossfader = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "crossfader", Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};
