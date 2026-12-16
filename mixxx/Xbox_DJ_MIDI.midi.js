/**
 * Xbox DJ MIDI — Mixxx 2.5 controller script.
 *
 * Input arrives from the xbox-dj-midi ALSA bridge (client/port "Xbox DJ MIDI"):
 *   notes  0x24..0x2F  momentary buttons (ch1 = Deck 1, ch2 = Deck 2 under LB shift)
 *   CC 7   volume      (latched relative, initial 100)
 *   CC 8   crossfader  (latched relative, center 64)
 *   CC 10  pitch       (positional, spring-back to 64)
 *   CC 11  filter      (latched relative, center 64)
 *   CC 12  low EQ      (latched relative, center 64)
 *
 * Only real Mixxx 2.5 scripting globals are used: engine.getValue/setValue/
 * setParameter and script.toggleControl. `var XboxDJ = {};` first — strict
 * QJSEngine safe.
 */
var XboxDJ = {};

XboxDJ.init = function (id, debugging) {};

XboxDJ.shutdown = function () {};

// --- Buttons ---------------------------------------------------------------

XboxDJ.playPause = function (channel, control, value, status, group) {
    if (value > 0) script.toggleControl(group, "play");
};

XboxDJ.cue = function (channel, control, value, status, group) {
    engine.setValue(group, "cue_default", value > 0 ? 1 : 0);
};

XboxDJ.sync = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "beatsync", 1);
};

XboxDJ.hotcue1 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "hotcue_1_activate", 1);
};

XboxDJ.beatloop4 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "beatloop_4_toggle", 1);
};

XboxDJ.resetFilterEq = function (channel, control, value, status, group) {
    if (value > 0) {
        engine.setParameter("[QuickEffectRack1_" + group + "]", "super1", 0.5);
        engine.setParameter("[EqualizerRack1_" + group + "_Effect1]", "parameter1", 0.5);
    }
};

XboxDJ.pfl = function (channel, control, value, status, group) {
    if (value > 0) script.toggleControl(group, "pfl");
};

XboxDJ.fxToggle = function (channel, control, value, status, group) {
    if (value > 0) script.toggleControl("[EffectRack1_EffectUnit1]", "group_" + group + "_enable");
};

// --- Library / load ----------------------------------------------------------

XboxDJ.libraryUp = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Library]", "MoveVertical", -1);
};

XboxDJ.libraryDown = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Library]", "MoveVertical", 1);
};

XboxDJ.loadDeck1 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Channel1]", "LoadSelectedTrack", 1);
};

XboxDJ.loadDeck2 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Channel2]", "LoadSelectedTrack", 1);
};

// --- Analog controls ----------------------------------------------------------

// CC 8: latched relative 0..127, center 64 -> crossfader -1..1, 0 at center.
XboxDJ.crossfader = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "crossfader",
                    Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// CC 7: latched relative, initial 100 -> volume 0..1.
XboxDJ.volume = function (channel, control, value, status, group) {
    engine.setParameter(group, "volume", value / 127.0);
};

// CC 10: positional pitch, spring-back centered at 64 -> rate -1..1.
XboxDJ.pitchBend = function (channel, control, value, status, group) {
    engine.setValue(group, "rate",
                    Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// CC 11: latched filter sweep, center 64 -> QuickEffect super1 0..1.
XboxDJ.filter = function (channel, control, value, status, group) {
    engine.setParameter("[QuickEffectRack1_" + group + "]", "super1", value / 127.0);
};

// CC 12: latched low EQ, center 64 -> Equalizer parameter1 0..1.
XboxDJ.lowEq = function (channel, control, value, status, group) {
    engine.setParameter("[EqualizerRack1_" + group + "_Effect1]", "parameter1", value / 127.0);
};
