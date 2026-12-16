/* Xbox DJ MIDI — Spatial Console v2 controller script for Mixxx 2.5.
 *
 * Receives the 5x9 grid's MIDI output from the xbox-dj-midi ALSA bridge:
 *   Deck 1  [Channel1]  ch1  notes 0x24-0x2F, CCs 0x01-0x05, 0x07, 0x0A
 *   Deck 2  [Channel2]  ch2  same layout
 *   Ch 3    [Library]   notes 0x2C/0x2D;  [Master]/[EffectRack1_EffectUnit1] CCs
 *
 * Uses only real Mixxx Controller Scripting APIs:
 *   engine.getValue / engine.setValue / engine.setParameter / script.toggleControl
 */
var XboxDJ = {};

XboxDJ.init = function (id, debugging) {};

XboxDJ.shutdown = function () {};

// ---- Buttons ----------------------------------------------------------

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

XboxDJ.hotcue2 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "hotcue_2_activate", 1);
};

XboxDJ.hotcue3 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "hotcue_3_activate", 1);
};

XboxDJ.hotcue4 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "hotcue_4_activate", 1);
};

XboxDJ.pfl = function (channel, control, value, status, group) {
    if (value > 0) script.toggleControl(group, "pfl");
};

XboxDJ.loadTrack = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "LoadSelectedTrack", 1);
};

XboxDJ.fxRoute = function (channel, control, value, status, group) {
    if (value > 0) script.toggleControl("[EffectRack1_EffectUnit1]", "group_" + group + "_enable");
};

XboxDJ.beatloop4 = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "beatloop_4_toggle", 1);
};

XboxDJ.rateReset = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue(group, "rate", 0.0);
};

XboxDJ.libraryUp = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Library]", "MoveVertical", -1);
};

XboxDJ.libraryDown = function (channel, control, value, status, group) {
    if (value > 0) engine.setValue("[Library]", "MoveVertical", 1);
};

// ---- Deck knobs (latched relative CCs, 0..127) ------------------------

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

// Pitch fader: 64 = center (rate 0), spring range clamped to [-1, 1].
XboxDJ.rate = function (channel, control, value, status, group) {
    engine.setValue(group, "rate",
        Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// ---- Master / FX knobs -------------------------------------------------

XboxDJ.mainGain = function (channel, control, value, status, group) {
    engine.setParameter("[Master]", "gain", value / 127.0);
};

XboxDJ.headGain = function (channel, control, value, status, group) {
    engine.setParameter("[Master]", "headGain", value / 127.0);
};

XboxDJ.fx1Mix = function (channel, control, value, status, group) {
    engine.setParameter("[EffectRack1_EffectUnit1]", "mix", value / 127.0);
};

// Horizontal knob: 64 = center balance.
XboxDJ.masterBalance = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "balance",
        Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};

// Always-on crossfader (LT/RT or grid cell 2,8): 64 = center.
XboxDJ.crossfader = function (channel, control, value, status, group) {
    engine.setValue("[Master]", "crossfader",
        Math.max(-1.0, Math.min(1.0, value === 64 ? 0.0 : (value - 64) / 63.0)));
};