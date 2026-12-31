// Closed-loop validation: Xbox DJ MIDI XML mapping + JS handlers vs captured
// live ALSA MIDI events (from `aseqdump -p "Xbox DJ MIDI:Xbox DJ MIDI"`).
//
// Spatial Console v3.7: 110 bindings (cue + hotcue1..8 dual-bound to NoteOn AND
// NoteOff; loop double/halve 0x30/0x31; Start/Rew 0x32; hotcue clear
// 0x33..0x36 and 0x3D..0x40; cue-play latch 0x37; scratch touch 0x38
// NoteOn+NoteOff; scratch tick CC 0x0B; hotcue 5..8 notes 0x39..0x3C;
// syncOff 0x41; dropCutPlay 0x42; dropCutHotcue1 0x43;
// library focus prev/next 0x2E/0x2F; library focus tracks/sidebar, enter,
// move left/right 0x30..0x34) across ch1/ch2/ch3.
//
// Usage: node test_mixxx_mapping.mjs [events.json]   (JSON on stdin if no arg)
// JSON:  {"events": [{"status": 144, "data1": 36, "data2": 127}, ...]}
//
// Exit 0 only when schema, VM load, and every feature row pass.
import fs from "node:fs";
import vm from "node:vm";

const ROOT = new URL("..", import.meta.url).pathname;
const XML_PATH = ROOT + "mixxx/Xbox_DJ_MIDI.midi.xml";
const JS_PATH = ROOT + "mixxx/Xbox_DJ_MIDI.midi.js";

let failures = 0;
let total = 0;
const rows = [];
function check(name, ok, detail = "") {
    ++total;
    if (!ok) ++failures;
    rows.push({ name, ok, detail });
}

// ---------------------------------------------------------------- schema ---
const xml = fs.readFileSync(XML_PATH, "utf8");

check('root <MixxxControllerPreset mixxxVersion="2.4+" schemaVersion="1">',
    /<MixxxControllerPreset\s+mixxxVersion="2\.4\+"\s+schemaVersion="1"\s*>/.test(xml));
check("<info> name/author/description",
    /<info>\s*<name>Xbox DJ MIDI<\/name>\s*<author>xbox-dj-midi<\/author>\s*<description>[^<]*<\/description>\s*<\/info>/.test(xml));
check('<controller id="Xbox DJ MIDI">', /<controller\s+id="Xbox DJ MIDI"\s*>/.test(xml));
check("<scriptfiles> Xbox_DJ_MIDI.midi.js functionprefix=XboxDJ",
    /<scriptfiles>\s*<file\s+filename="Xbox_DJ_MIDI\.midi\.js"\s+functionprefix="XboxDJ"\s*\/>\s*<\/scriptfiles>/.test(xml));

const controls = [];
for (const m of xml.matchAll(/<control>([\s\S]*?)<\/control>/g)) {
    const body = m[1];
    const pick = (tag) => (body.match(new RegExp(`<${tag}>([^<]*)</${tag}>`)) || [, ""])[1].trim();
    controls.push({
        group: pick("group"),
        key: pick("key"),
        status: pick("status"),
        midino: pick("midino"),
        statusNum: parseInt(pick("status"), 16),
        midinoNum: parseInt(pick("midino"), 16),
        scriptBinding: /<options>\s*<script-binding\s*\/>\s*<\/options>/.test(body),
    });
}

check("231 <control> entries", controls.length === 231, `found ${controls.length}`);
check("every <key> starts with 'XboxDJ.'",
    controls.length > 0 && controls.every((c) => c.key?.startsWith("XboxDJ.")));
check("every entry has group/numeric status+midino/script-binding",
    controls.every((c) => c.group && Number.isInteger(c.statusNum) &&
        Number.isInteger(c.midinoNum) && c.scriptBinding));

// Exact routing table: [group, status, midino] — guards against drift.
// Per deck: 17 press notes (incl. cue-play 0x37, syncOff 0x41, dropCut 0x42/0x43,
// same-side dropCut 0x44/0x45, arbitrary-pair 4D dropCut 0x46/0x47/0x48)
// + 8 hotcue-clear notes + 10 holdables x 2 statuses (cue, hotcue1..8, scratch touch)
// + 9 CCs (incl. v4.1 soloCutToHotcue 0x0C) = 54.
// Library: 9. Master: 6 (incl. v4.4 autoSyncAll 0x35). 54*4 + 9 + 6 = 231.
const deckRows = (g, sOn, sOff, sCc) => [
    ...["0x24", "0x26", "0x2B", "0x2C", "0x2E", "0x30", "0x31", "0x32", "0x37",
        "0x41", "0x42", "0x43", "0x44", "0x45", "0x46", "0x47", "0x48"].map((m) => [g, sOn, m]),
    ...["0x33", "0x34", "0x35", "0x36", "0x3D", "0x3E", "0x3F", "0x40"].map((m) => [g, sOn, m]),
    ...["0x25", "0x27", "0x28", "0x29", "0x2A", "0x38", "0x39", "0x3A", "0x3B", "0x3C"].flatMap((m) => [[g, sOn, m], [g, sOff, m]]),
    ...["0x01", "0x02", "0x03", "0x04", "0x05", "0x07", "0x0A", "0x0B", "0x0C"].map((m) => [g, sCc, m]),
];
const EXPECTED = [
    ...deckRows("[Channel1]", "0x90", "0x80", "0xB0"),
    ...deckRows("[Channel2]", "0x91", "0x81", "0xB1"),
    ...deckRows("[Channel3]", "0x93", "0x83", "0xB3"),
    ...deckRows("[Channel4]", "0x94", "0x84", "0xB4"),
    ["[Library]", "0x92", "0x2C"], ["[Library]", "0x92", "0x2D"],
    ["[Library]", "0x92", "0x2E"], ["[Library]", "0x92", "0x2F"],
    ["[Library]", "0x92", "0x30"], ["[Library]", "0x92", "0x31"],
    ["[Library]", "0x92", "0x32"], ["[Library]", "0x92", "0x33"],
    ["[Library]", "0x92", "0x34"],
    ["[Master]", "0x92", "0x35"],
    ["[Master]", "0xB2", "0x01"], ["[Master]", "0xB2", "0x02"], ["[Master]", "0xB2", "0x04"],
    ["[Master]", "0xB2", "0x05"], ["[Master]", "0xB2", "0x08"],
].map(([g, s, m]) => `${g}|${parseInt(s, 16)}|${parseInt(m, 16)}`).sort();

const actual = controls.map((c) => `${c.group}|${c.statusNum}|${c.midinoNum}`).sort();
check("routing table matches v4.4 4-deck spec exactly (231 rows)",
    JSON.stringify(actual) === JSON.stringify(EXPECTED),
    JSON.stringify(actual) === JSON.stringify(EXPECTED) ? "" : `got ${actual.length} rows, mismatch`);

// NoteOff fix: cue + hotcue1..8 must be bound to BOTH NoteOn and NoteOff on
// every deck (1..4), so a release (0x8n) reaches the same handler and clears the key.
{
    const holdNotes = {
        cue: 0x25, hotcue1: 0x27, hotcue2: 0x28, hotcue3: 0x29, hotcue4: 0x2A,
        hotcue5: 0x39, hotcue6: 0x3A, hotcue7: 0x3B, hotcue8: 0x3C,
    };
    let dualOK = true;
    for (const [k, note] of Object.entries(holdNotes)) {
        for (const [sOn, sOff] of [[0x90, 0x80], [0x91, 0x81], [0x93, 0x83], [0x94, 0x84]]) {
            const on = controls.some((c) => c.key === `XboxDJ.${k}` && c.statusNum === sOn && c.midinoNum === note);
            const off = controls.some((c) => c.key === `XboxDJ.${k}` && c.statusNum === sOff && c.midinoNum === note);
            if (!on || !off) dualOK = false;
        }
    }
    check("cue + hotcue1..8 dual-bound to NoteOn AND NoteOff across Decks 1..4", dualOK);
}
{
    let scratchOK = true;
    for (const [sOn, sOff, sCc] of [[0x90, 0x80, 0xB0], [0x91, 0x81, 0xB1], [0x93, 0x83, 0xB3], [0x94, 0x84, 0xB4]]) {
        const on = controls.some((c) => c.key === "XboxDJ.scratchTouch" && c.statusNum === sOn && c.midinoNum === 0x38);
        const off = controls.some((c) => c.key === "XboxDJ.scratchTouch" && c.statusNum === sOff && c.midinoNum === 0x38);
        const cc = controls.some((c) => c.key === "XboxDJ.scratchTick" && c.statusNum === sCc && c.midinoNum === 0x0B);
        const latch = controls.filter((c) => c.key === "XboxDJ.cuePlayLatch" && c.midinoNum === 0x37 && c.statusNum === sOn);
        const latchOff = controls.some((c) => c.key === "XboxDJ.cuePlayLatch" && c.midinoNum === 0x37 && c.statusNum === sOff);
        if (!on || !off || !cc || latch.length !== 1 || latchOff) scratchOK = false;
    }
    check("scratchTouch NoteOn+NoteOff, scratchTick CC 11, cuePlayLatch NoteOn-only (Decks 1..4)", scratchOK);
}

// ------------------------------------------------------------------- VM ----
const jsSrc = fs.readFileSync(JS_PATH, "utf8");
const calls = [];
const connections = [];
const engineState = { loop_enabled: 0, hotcue_1_enabled: 0 };
const rateState = { "[Channel1]": 0, "[Channel2]": 0, "[Channel3]": 0, "[Channel4]": 0 };
const playState = { "[Channel1]": 0, "[Channel2]": 0, "[Channel3]": 0, "[Channel4]": 0 };
const trackLoadedState = { "[Channel1]": 0, "[Channel2]": 0, "[Channel3]": 0, "[Channel4]": 0 };
const engine = {
    getValue: (group, key) => {
        calls.push({ fn: "getValue", args: [group, key] });
        if (key === "rate") return rateState[group] ?? 0;
        if (key === "play") return playState[group] ?? 0;
        if (key === "track_loaded") return trackLoadedState[group] ?? 0;
        return engineState[key] ?? 0;
    },
    setValue: (group, key, value) => {
        calls.push({ fn: "setValue", args: [group, key, value] });
        if (key === "rate") rateState[group] = value;
    },
    setParameter: (group, key, value) => { calls.push({ fn: "setParameter", args: [group, key, value] }); },
    makeConnection: (group, key, cb) => {
        const conn = {
            group,
            key,
            cb,
            disconnected: false,
            disconnect: () => { conn.disconnected = true; },
        };
        connections.push(conn);
        calls.push({ fn: "makeConnection", args: [group, key] });
        return conn;
    },
    scratchEnable: (...args) => { calls.push({ fn: "scratchEnable", args }); },
    scratchDisable: (...args) => { calls.push({ fn: "scratchDisable", args }); },
    scratchTick: (...args) => { calls.push({ fn: "scratchTick", args }); },
};
const script = {
    toggleControl: (group, key) => { calls.push({ fn: "toggleControl", args: [group, key] }); },
};
const midi = {
    sendShortMsg: (s, d1, d2) => { calls.push({ fn: "sendShortMsg", args: [s, d1, d2] }); },
};
const sandbox = { engine, script, midi };
vm.createContext(sandbox);
vm.runInContext(jsSrc, sandbox, { filename: "Xbox_DJ_MIDI.midi.js" });

const HANDLERS = ["playPause", "cue", "sync", "syncOff", "autoSyncAll", "dropCutPlay", "dropCutHotcue1",
    "dropCutSameSidePlay", "dropCutSameSideHotcue1",
    "dropCutStopOut", "dropCutStartIn", "dropCutStartInHC1",
    "soloCutToHotcue",
    "hotcue1", "hotcue2", "hotcue3", "hotcue4",
    "hotcue5", "hotcue6", "hotcue7", "hotcue8",
    "hotcue1Clear", "hotcue2Clear", "hotcue3Clear", "hotcue4Clear",
    "hotcue5Clear", "hotcue6Clear", "hotcue7Clear", "hotcue8Clear",
    "pfl", "loadTrack", "beatloop", "loopDouble", "loopHalve", "startTrack",
    "libraryUp", "libraryDown", "pregain", "eqHigh", "eqMid", "eqLow", "filter",
    "volume", "rate", "mainGain", "headGain", "masterBalance", "headMix", "crossfader",
    "cuePlayLatch", "scratchTouch", "scratchTick", "libraryFocusPrev", "libraryFocusNext",
    "libraryFocusTracks", "libraryFocusSidebar", "libraryEnter",
    "libraryMoveLeft", "libraryMoveRight"];
check("var XboxDJ defined with all 59 handlers",
    typeof sandbox.XboxDJ === "object" && sandbox.XboxDJ !== null
    && HANDLERS.every((h) => typeof sandbox.XboxDJ[h] === "function"));

// -------------------------------------------------------------- dispatch ---
let events = [];
try {
    const raw = process.argv[2] ? fs.readFileSync(process.argv[2], "utf8")
        : fs.readFileSync(0, "utf8");
    events = JSON.parse(raw).events;
    check("load captured events JSON", Array.isArray(events) && events.length > 0,
        `${events.length} events`);
} catch (e) {
    check("load captured events JSON", false, String(e));
}

const dispatch = (ev) => {
    const c = controls.find((c) => c.statusNum === ev.status && c.midinoNum === ev.data1);
    if (!c) return; // unbound NoteOff (play/sync/pfl/load/loop releases) skipped by design
    const fn = c.key.split(".").slice(1).join(".");
    const handler = sandbox.XboxDJ?.[fn];
    if (typeof handler === "function") {
        handler(ev.status & 0x0f, ev.data1, ev.data2, ev.status, c.group);
    }
};
for (const ev of events) dispatch(ev);

const nonNoteOffUnmatched = events.filter((ev) =>
    (ev.status & 0xf0) !== 0x80
    && !controls.some((c) => c.statusNum === ev.status && c.midinoNum === ev.data1)).length;
const unmatched = events.length
    - events.filter((ev) => controls.some((c) => c.statusNum === ev.status && c.midinoNum === ev.data1)).length;
check("every NoteOn/CC event routed to a binding",
    nonNoteOffUnmatched === 0,
    `${events.length} events, ${unmatched} unbound NoteOffs skipped by design, ${nonNoteOffUnmatched} unexpected`);

// ------------------------------------------------------------ feature rows -
const F = (fn, group, key, pred) => (c) =>
    c.fn === fn && c.args[0] === group && c.args[1] === key && (pred ? pred(c.args[2]) : true);
const anyCall = (p) => calls.some(p);
const ccVals = (fn, group, key) => calls.filter(F(fn, group, key)).map((c) => c.args[2]);
const distinct = (a) => new Set(a).size;
const sweepOK = (vals) => vals.length >= 2 && distinct(vals) >= 2;
const centerMap = (v) => Math.max(-1, Math.min(1, v === 64 ? 0 : (v - 64) / 63));

const DECKS = [
    ["[Channel1]", "Deck 1"],
    ["[Channel2]", "Deck 2"],
];
const EQ_P = { eqHigh: "parameter3", eqMid: "parameter2", eqLow: "parameter1" };

const FEATURES = [];
for (const [group, label] of DECKS) {
    FEATURES.push([`${label} Play`, anyCall(F("toggleControl", group, "play"))]);
    FEATURES.push([`${label} Cue press & release`,
        anyCall(F("setValue", group, "cue_default", (v) => v === 1))
        && anyCall(F("setValue", group, "cue_default", (v) => v === 0))]);
    FEATURES.push([`${label} Sync toggle`,
        anyCall(F("toggleControl", group, "sync_enabled"))]);
    FEATURES.push([`${label} Sync Off`,
        anyCall(F("setValue", group, "sync_enabled", (v) => v === 0))]);
    const other = group === "[Channel1]" ? "[Channel2]" : "[Channel1]";
    FEATURES.push([`${label} Drop Cut Play`,
        anyCall(F("setValue", other, "play", (v) => v === 0))
        && anyCall(F("setValue", group, "play", (v) => v === 1))]);
    for (let i = 1; i <= 8; ++i)
        FEATURES.push([`${label} Hotcue ${i} press & release`,
            anyCall(F("setValue", group, `hotcue_${i}_activate`, (v) => v === 1))
            && anyCall(F("setValue", group, `hotcue_${i}_activate`, (v) => v === 0))]);
    // R3 on a focused hotcue clears it (notes 0x33..0x36 and 0x3D..0x40).
    // The self-test sweep services every hotcue node on both decks.
    for (let i = 1; i <= 8; ++i)
        FEATURES.push([`${label} Hotcue ${i} clear pulse`,
            anyCall(F("setValue", group, `hotcue_${i}_clear`, (v) => v === 1))]);
    FEATURES.push([`${label} PFL`, anyCall(F("toggleControl", group, "pfl"))]);
    FEATURES.push([`${label} Beatloop pulse`,
        anyCall(F("setValue", group, "beatloop_activate", (v) => v === 1))
        && anyCall(F("setValue", group, "beatloop_activate", (v) => v === 0))]);
    FEATURES.push([`${label} Loop Double`,
        anyCall(F("setValue", group, "loop_double", (v) => v === 1))
        && anyCall(F("setValue", group, "loop_double", (v) => v === 0))]);
    FEATURES.push([`${label} Loop Halve`,
        anyCall(F("setValue", group, "loop_halve", (v) => v === 1))
        && anyCall(F("setValue", group, "loop_halve", (v) => v === 0))]);
    // v3.2 Start/Rew transport node (note 0x32): the self-test sweep presses
    // every BTN node, so both decks emit the start pulse.
    FEATURES.push([`${label} Start pulse`,
        anyCall(F("setValue", group, "start", (v) => v === 1))
        && anyCall(F("setValue", group, "start", (v) => v === 0))]);
    // Knobs (latched relative CC sweeps)
    FEATURES.push([`${label} Gain`, sweepOK(ccVals("setParameter", group, "pregain"))]);
    for (const [fn, param] of Object.entries(EQ_P))
        FEATURES.push([`${label} ${fn.slice(2)} EQ`,
            sweepOK(ccVals("setParameter", `[EqualizerRack1_${group}_Effect1]`, param))]);
    FEATURES.push([`${label} Filter`,
        sweepOK(ccVals("setParameter", `[QuickEffectRack1_${group}]`, "super1"))]);
    FEATURES.push([`${label} Volume`, sweepOK(ccVals("setParameter", group, "volume"))]);
    FEATURES.push([`${label} Speed/rate`, sweepOK(ccVals("setValue", group, "rate"))]);
}
// X (Load) is only pressed on deck 1 by the self-test.
FEATURES.push(["Deck 1 Load pulse",
    anyCall(F("setValue", "[Channel1]", "LoadSelectedTrack", (v) => v === 1))
    && anyCall(F("setValue", "[Channel1]", "LoadSelectedTrack", (v) => v === 0))]);
// Master / Library (ch3)
FEATURES.push(["Main Gain", sweepOK(ccVals("setParameter", "[Master]", "gain"))]);
FEATURES.push(["Head Gain", sweepOK(ccVals("setParameter", "[Master]", "headGain"))]);
FEATURES.push(["Master Balance", sweepOK(ccVals("setValue", "[Master]", "balance"))]);
FEATURES.push(["Head Mix", sweepOK(ccVals("setValue", "[Master]", "headMix"))]);
FEATURES.push(["Library Up", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === -1))]);
FEATURES.push(["Library Down", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === 1))]);
FEATURES.push(["libraryFocusTracks", anyCall(F("setValue", "[Library]", "focused_widget", (v) => v === 3))]);
FEATURES.push(["libraryFocusSidebar", anyCall(F("setValue", "[Library]", "focused_widget", (v) => v === 2))]);
FEATURES.push(["libraryEnter", anyCall(F("setValue", "[Library]", "GoToItem", (v) => v === 1))]);
FEATURES.push(["libraryMoveLeft", anyCall(F("setValue", "[Library]", "MoveLeft", (v) => v === 1))]);
FEATURES.push(["libraryMoveRight", anyCall(F("setValue", "[Library]", "MoveRight", (v) => v === 1))]);
{
    const xf = ccVals("setValue", "[Master]", "crossfader");
    const lastCC8 = events.filter((e) => e.status === 0xB2 && e.data1 === 8).pop();
    const latched = lastCC8 ? centerMap(lastCC8.data2) : null;
    FEATURES.push(["Crossfader moved & latched",
        sweepOK(xf) && xf.length > 0 && xf[xf.length - 1] === latched]);
}

for (const [name, ok] of FEATURES)
    check(name, ok, ok ? "" : "no matching engine call in captured stream");

// ------------------------------------------- reloop_toggle second pass ----
// With loop_enabled = 1, the beatloop press must route to reloop_toggle
// instead of beatloop_activate (press 1 + release 0), on every deck pressed.
{
    engineState.loop_enabled = 1;
    calls.length = 0;
    const blOn = events.filter((ev) =>
        (ev.status === 0x90 || ev.status === 0x91) && ev.data1 === 0x2E);
    for (const ev of blOn) dispatch(ev);
    const rl = calls.filter((c) => c.fn === "setValue" && c.args[1] === "reloop_toggle");
    const act = calls.filter((c) => c.fn === "setValue" && c.args[1] === "beatloop_activate");
    check("Beatloop reloop_toggle when loop_enabled (press 1 + release 0)",
        blOn.length > 0
        && rl.some((c) => c.args[2] === 1) && rl.some((c) => c.args[2] === 0)
        && act.length === 0,
        `${blOn.length} loop presses, ${rl.length} reloop calls, ${act.length} activate calls`);
}

// ------------------------------------------- v3.7 dropCut second pass ------
// With loop_enabled = 1 and hotcue_1_enabled = 1, dropCutPlay exits the
// outgoing loop via reloop_toggle and dropCutHotcue1 jumps hotcue_1_goto.
{
    engineState.loop_enabled = 1;
    engineState.hotcue_1_enabled = 1;
    for (const [group, label, status] of [["[Channel1]", "Deck 1", 0x90], ["[Channel2]", "Deck 2", 0x91]]) {
        const other = group === "[Channel1]" ? "[Channel2]" : "[Channel1]";
        // dropCutPlay (0x42)
        calls.length = 0;
        const dcPlay = events.filter((ev) => ev.status === status && ev.data1 === 0x42);
        for (const ev of dcPlay) dispatch(ev);
        check(`${label} Drop Cut Play exits outgoing loop`,
            dcPlay.length > 0
            && anyCall(F("setValue", other, "reloop_toggle", (v) => v === 1))
            && anyCall(F("setValue", other, "reloop_toggle", (v) => v === 0))
            && anyCall(F("setValue", other, "play", (v) => v === 0))
            && anyCall(F("setValue", group, "play", (v) => v === 1)),
            `${dcPlay.length} dropCutPlay events`);
        // dropCutHotcue1 (0x43)
        calls.length = 0;
        const dcHc1 = events.filter((ev) => ev.status === status && ev.data1 === 0x43);
        for (const ev of dcHc1) dispatch(ev);
        check(`${label} Drop Cut Hotcue 1`,
            dcHc1.length > 0
            && anyCall(F("setValue", other, "reloop_toggle", (v) => v === 1))
            && anyCall(F("setValue", other, "play", (v) => v === 0))
            && anyCall(F("setValue", group, "hotcue_1_goto", (v) => v === 1))
            && anyCall(F("setValue", group, "hotcue_1_goto", (v) => v === 0))
            && anyCall(F("setValue", group, "play", (v) => v === 1)),
            `${dcHc1.length} dropCutHotcue1 events`);
    }
}

// ------------------------------------------- v3.8 relative rate pass -------
// CC 10 != 64 applies a signed delta (value - 64) / 126.0 to Mixxx's live rate;
// CC 10 == 64 is an explicit R3 reset to 0.0. Verify smooth progression and clamping.
{
    const approx = (a, b) => Math.abs(a - b) < 1e-9;
    rateState["[Channel1]"] = 0.75;
    rateState["[Channel2]"] = -0.5;
    dispatch({ status: 0xB0, data1: 10, data2: 63 });
    const d1Step1 = rateState["[Channel1]"];
    dispatch({ status: 0xB0, data1: 10, data2: 63 });
    const d1Step2 = rateState["[Channel1]"];
    dispatch({ status: 0xB0, data1: 10, data2: 65 });
    const d1Up = rateState["[Channel1]"];
    dispatch({ status: 0xB0, data1: 10, data2: 64 });
    const d1Reset = rateState["[Channel1]"];
    rateState["[Channel1]"] = 0.995;
    dispatch({ status: 0xB0, data1: 10, data2: 67 });
    const d1ClampHi = rateState["[Channel1]"];
    rateState["[Channel1]"] = -0.995;
    dispatch({ status: 0xB0, data1: 10, data2: 61 });
    const d1ClampLo = rateState["[Channel1]"];
    check("Deck 1 relative rate progression, reset & clamp",
        approx(d1Step1, 0.75 - 1 / 126)
        && approx(d1Step2, 0.75 - 2 / 126)
        && approx(d1Up, 0.75 - 1 / 126)
        && d1Reset === 0.0
        && d1ClampHi === 1.0
        && d1ClampLo === -1.0,
        `s1=${d1Step1.toFixed(5)} s2=${d1Step2.toFixed(5)} up=${d1Up.toFixed(5)} rst=${d1Reset}`);

    dispatch({ status: 0xB1, data1: 10, data2: 63 });
    const d2Step1 = rateState["[Channel2]"];
    dispatch({ status: 0xB1, data1: 10, data2: 63 });
    const d2Step2 = rateState["[Channel2]"];
    dispatch({ status: 0xB1, data1: 10, data2: 65 });
    const d2Up = rateState["[Channel2]"];
    dispatch({ status: 0xB1, data1: 10, data2: 64 });
    const d2Reset = rateState["[Channel2]"];
    rateState["[Channel2]"] = 0.995;
    dispatch({ status: 0xB1, data1: 10, data2: 67 });
    const d2ClampHi = rateState["[Channel2]"];
    rateState["[Channel2]"] = -0.995;
    dispatch({ status: 0xB1, data1: 10, data2: 61 });
    const d2ClampLo = rateState["[Channel2]"];
    check("Deck 2 relative rate progression, reset & clamp",
        approx(d2Step1, -0.5 - 1 / 126)
        && approx(d2Step2, -0.5 - 2 / 126)
        && approx(d2Up, -0.5 - 1 / 126)
        && d2Reset === 0.0
        && d2ClampHi === 1.0
        && d2ClampLo === -1.0,
        `s1=${d2Step1.toFixed(5)} s2=${d2Step2.toFixed(5)} up=${d2Up.toFixed(5)} rst=${d2Reset}`);
}

// ------------------------------------------- v3.9 4-deck & same-side pass --
{
    engineState.loop_enabled = 1;
    engineState.hotcue_1_enabled = 1;
    for (const [toGrp, fromGrp, ch] of [
        ["[Channel1]", "[Channel3]", 0],
        ["[Channel3]", "[Channel1]", 3],
        ["[Channel2]", "[Channel4]", 1],
        ["[Channel4]", "[Channel2]", 4],
    ]) {
        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x44, data2: 127 });
        check(`v3.9 same-side DropCutPlay ${fromGrp}->${toGrp}`,
            anyCall(F("setValue", fromGrp, "reloop_toggle", (v) => v === 1))
            && anyCall(F("setValue", fromGrp, "play", (v) => v === 0))
            && anyCall(F("setValue", toGrp, "play", (v) => v === 1)));
        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x45, data2: 127 });
        check(`v3.9 same-side DropCutHC1 ${fromGrp}->${toGrp}`,
            anyCall(F("setValue", fromGrp, "play", (v) => v === 0))
            && anyCall(F("setValue", toGrp, "hotcue_1_goto", (v) => v === 1))
            && anyCall(F("setValue", toGrp, "play", (v) => v === 1)));
    }
    // Deck 3 & Deck 4 scratch, volume, playPause, and relative rate
    for (const [deck, grp, ch] of [[3, "[Channel3]", 3], [4, "[Channel4]", 4]]) {
        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x38, data2: 127 });
        dispatch({ status: 0xB0 | ch, data1: 0x0B, data2: 67 });
        dispatch({ status: 0x80 | ch, data1: 0x38, data2: 0 });
        dispatch({ status: 0xB0 | ch, data1: 0x07, data2: 100 });
        dispatch({ status: 0x90 | ch, data1: 0x24, data2: 127 });
        rateState[grp] = 0.25;
        dispatch({ status: 0xB0 | ch, data1: 0x0A, data2: 65 });
        check(`v3.9 Deck ${deck} scratch/vol/play/rate`,
            calls.some((c) => c.fn === "scratchEnable" && c.args[0] === deck)
            && calls.some((c) => c.fn === "scratchTick" && c.args[0] === deck && c.args[1] === 3)
            && calls.some((c) => c.fn === "scratchDisable" && c.args[0] === deck)
            && anyCall(F("setParameter", grp, "volume", (v) => Math.abs(v - 100 / 127) < 1e-6))
            && calls.some((c) => c.fn === "toggleControl" && c.args[0] === grp && c.args[1] === "play")
            && Math.abs(rateState[grp] - (0.25 + 1 / 126)) < 1e-9);
    }
}

// ------------------------------------------- v4.0 arbitrary-pair drop-cut --
{
    engineState.loop_enabled = 1;
    engineState.hotcue_1_enabled = 1;
    for (const [grp, ch] of [
        ["[Channel1]", 0],
        ["[Channel2]", 1],
        ["[Channel3]", 3],
        ["[Channel4]", 4],
    ]) {
        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x46, data2: 127 });
        check(`v4.0 dropCutStopOut (0x46) ${grp}`,
            anyCall(F("setValue", grp, "reloop_toggle", (v) => v === 1))
            && anyCall(F("setValue", grp, "reloop_toggle", (v) => v === 0))
            && anyCall(F("setValue", grp, "play", (v) => v === 0)));

        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x47, data2: 127 });
        check(`v4.0 dropCutStartIn (0x47) ${grp}`,
            anyCall(F("setValue", grp, "play", (v) => v === 1)));

        calls.length = 0;
        dispatch({ status: 0x90 | ch, data1: 0x48, data2: 127 });
        check(`v4.0 dropCutStartInHC1 (0x48) ${grp}`,
            anyCall(F("setValue", grp, "hotcue_1_goto", (v) => v === 1))
            && anyCall(F("setValue", grp, "hotcue_1_goto", (v) => v === 0))
            && anyCall(F("setValue", grp, "play", (v) => v === 1)));
    }
}

// ------------------------------------------- v4.1 soloCutToHotcue (0x0C) ---
{
    for (const [grp, ch] of [
        ["[Channel1]", 0],
        ["[Channel2]", 1],
        ["[Channel3]", 3],
        ["[Channel4]", 4],
    ]) {
        // value = 0 -> play = 1, no hotcue_*_goto
        calls.length = 0;
        dispatch({ status: 0xB0 | ch, data1: 0x0C, data2: 0 });
        const noGoto0 = !calls.some((c) => c.fn === "setValue" && /^hotcue_\d+_goto$/.test(c.args[1]));
        check(`v4.1 soloCutToHotcue (0x0C val=0) ${grp}`,
            noGoto0 && anyCall(F("setValue", grp, "play", (v) => v === 1)));

        // value = 3 (hotcue_3_enabled = 1) -> hotcue_3_goto pulse + play = 1
        engineState.hotcue_3_enabled = 1;
        calls.length = 0;
        dispatch({ status: 0xB0 | ch, data1: 0x0C, data2: 3 });
        check(`v4.1 soloCutToHotcue (0x0C val=3 enabled) ${grp}`,
            anyCall(F("setValue", grp, "hotcue_3_goto", (v) => v === 1))
            && anyCall(F("setValue", grp, "hotcue_3_goto", (v) => v === 0))
            && anyCall(F("setValue", grp, "play", (v) => v === 1)));

        // value = 6 (hotcue_6_enabled = 0) -> play = 1 without hotcue_6_goto
        engineState.hotcue_6_enabled = 0;
        calls.length = 0;
        dispatch({ status: 0xB0 | ch, data1: 0x0C, data2: 6 });
        const noGoto6 = !calls.some((c) => c.fn === "setValue" && c.args[1] === "hotcue_6_goto");
        check(`v4.1 soloCutToHotcue (0x0C val=6 disabled) ${grp}`,
            noGoto6 && anyCall(F("setValue", grp, "play", (v) => v === 1)));
    }
    delete engineState.hotcue_3_enabled;
    delete engineState.hotcue_6_enabled;
}

// ------------------------------------------- v4.4 autoSyncAll (0x92 0x35) --
{
    // Case 1: [Channel1] playing+loaded, [Channel2] & [Channel3] loaded paused, [Channel4] empty.
    // Assert [Channel1] sync_enabled=1 BEFORE [Channel2]/[Channel3],
    // [Channel1] sync_leader=1, [Channel2] & [Channel3] sync_enabled=1, [Channel4] untouched.
    calls.length = 0;
    playState["[Channel1]"] = 1; trackLoadedState["[Channel1]"] = 1;
    playState["[Channel2]"] = 0; trackLoadedState["[Channel2]"] = 1;
    playState["[Channel3]"] = 0; trackLoadedState["[Channel3]"] = 1;
    playState["[Channel4]"] = 0; trackLoadedState["[Channel4]"] = 0;
    dispatch({ status: 0x92, data1: 0x35, data2: 127 });
    const setCalls1 = calls.filter((c) => c.fn === "setValue");
    const idxD1Sync = setCalls1.findIndex((c) => c.args[0] === "[Channel1]" && c.args[1] === "sync_enabled" && c.args[2] === 1);
    const idxD1Leader = setCalls1.findIndex((c) => c.args[0] === "[Channel1]" && c.args[1] === "sync_leader" && c.args[2] === 1);
    const idxD2Sync = setCalls1.findIndex((c) => c.args[0] === "[Channel2]" && c.args[1] === "sync_enabled" && c.args[2] === 1);
    const idxD3Sync = setCalls1.findIndex((c) => c.args[0] === "[Channel3]" && c.args[1] === "sync_enabled" && c.args[2] === 1);
    const d4Touched = setCalls1.some((c) => c.args[0] === "[Channel4]");
    check("v4.4 autoSyncAll Case 1: playing leader locked before loaded decks, empty D4 untouched",
        idxD1Sync >= 0 && idxD1Leader > idxD1Sync &&
        idxD2Sync > idxD1Leader && idxD3Sync > idxD1Leader &&
        !d4Touched,
        `d1Sync=${idxD1Sync} d1Leader=${idxD1Leader} d2Sync=${idxD2Sync} d3Sync=${idxD3Sync} d4=${d4Touched}`);

    // Case 2: No deck playing, [Channel1] & [Channel2] loaded: enables sync_enabled=1 on both, no sync_leader set.
    calls.length = 0;
    playState["[Channel1]"] = 0; trackLoadedState["[Channel1]"] = 1;
    playState["[Channel2]"] = 0; trackLoadedState["[Channel2]"] = 1;
    playState["[Channel3]"] = 0; trackLoadedState["[Channel3]"] = 0;
    playState["[Channel4]"] = 0; trackLoadedState["[Channel4]"] = 0;
    dispatch({ status: 0x92, data1: 0x35, data2: 127 });
    const setCalls2 = calls.filter((c) => c.fn === "setValue");
    const c2D1 = setCalls2.some((c) => c.args[0] === "[Channel1]" && c.args[1] === "sync_enabled" && c.args[2] === 1);
    const c2D2 = setCalls2.some((c) => c.args[0] === "[Channel2]" && c.args[1] === "sync_enabled" && c.args[2] === 1);
    const c2Leader = setCalls2.some((c) => c.args[1] === "sync_leader");
    const c2Empty = setCalls2.some((c) => c.args[0] === "[Channel3]" || c.args[0] === "[Channel4]");
    check("v4.4 autoSyncAll Case 2: no playing deck enables sync on loaded D1/D2, no leader",
        c2D1 && c2D2 && !c2Leader && !c2Empty,
        `d1=${c2D1} d2=${c2D2} leader=${c2Leader} empty=${c2Empty}`);

    // Release event is ignored.
    calls.length = 0;
    dispatch({ status: 0x92, data1: 0x35, data2: 0 });
    check("v4.4 autoSyncAll ignores release (vel=0)",
        calls.filter((c) => c.fn === "setValue").length === 0);

    for (let d = 1; d <= 4; ++d) {
        playState[`[Channel${d}]`] = 0;
        trackLoadedState[`[Channel${d}]`] = 0;
    }
}

// ------------------------------------------- live 4-deck & play feedback ---
{
    calls.length = 0;
    connections.length = 0;
    engineState.show_4decks = 0;
    for (let d = 1; d <= 4; ++d) playState[`[Channel${d}]`] = 0;
    sandbox.XboxDJ.init("Xbox DJ MIDI", false);
    const initConn = connections.find((c) => c.group === "[Skin]" && c.key === "show_4decks");
    const playConns = [1, 2, 3, 4].map((d) =>
        connections.find((c) => c.group === `[Channel${d}]` && c.key === "play"));
    const initMsgs = calls.filter((c) => c.fn === "sendShortMsg");
    const init4Ok = initMsgs.some((m) => m.args[0] === 0xB2 && m.args[1] === 0x7E && m.args[2] === 0);
    const initPlayOk = initMsgs.some((m) => m.args[0] === 0xB2 && m.args[1] === 0x7D && m.args[2] === 0);
    const initOk = Boolean(initConn)
        && playConns.every(Boolean)
        && initMsgs.length === 2
        && init4Ok
        && initPlayOk;

    calls.length = 0;
    engineState.show_4decks = 1;
    if (initConn) initConn.cb(1);
    const onMsg = calls.filter((c) => c.fn === "sendShortMsg");
    const onOk = onMsg.length === 1
        && onMsg[0].args[0] === 0xB2
        && onMsg[0].args[1] === 0x7E
        && onMsg[0].args[2] === 127;

    calls.length = 0;
    engineState.show_4decks = 0;
    if (initConn) initConn.cb(0);
    const offMsg = calls.filter((c) => c.fn === "sendShortMsg");
    const offOk = offMsg.length === 1
        && offMsg[0].args[0] === 0xB2
        && offMsg[0].args[1] === 0x7E
        && offMsg[0].args[2] === 0;

    // Live 4-bit play bitmask (0xB2 0x7D): D1 on -> 0x01, +D3 on -> 0x05, D1 off -> 0x04
    calls.length = 0;
    playState["[Channel1]"] = 1;
    if (playConns[0]) playConns[0].cb(1);
    const p1Msg = calls.filter((c) => c.fn === "sendShortMsg");
    const p1Ok = p1Msg.length === 1
        && p1Msg[0].args[0] === 0xB2
        && p1Msg[0].args[1] === 0x7D
        && p1Msg[0].args[2] === 0x01;

    calls.length = 0;
    playState["[Channel3]"] = 1;
    if (playConns[2]) playConns[2].cb(1);
    const p13Msg = calls.filter((c) => c.fn === "sendShortMsg");
    const p13Ok = p13Msg.length === 1
        && p13Msg[0].args[0] === 0xB2
        && p13Msg[0].args[1] === 0x7D
        && p13Msg[0].args[2] === 0x05;

    calls.length = 0;
    playState["[Channel1]"] = 0;
    if (playConns[0]) playConns[0].cb(0);
    const p3Msg = calls.filter((c) => c.fn === "sendShortMsg");
    const p3Ok = p3Msg.length === 1
        && p3Msg[0].args[0] === 0xB2
        && p3Msg[0].args[1] === 0x7D
        && p3Msg[0].args[2] === 0x04;

    sandbox.XboxDJ.shutdown();
    const disc4Ok = Boolean(initConn) && initConn.disconnected === true && sandbox.XboxDJ._show4Conn === null;
    const discPlayOk = playConns.length === 4
        && playConns.every((c) => Boolean(c) && c.disconnected === true)
        && Array.isArray(sandbox.XboxDJ._playConns)
        && sandbox.XboxDJ._playConns.length === 0;

    check("live 4-deck feedback init/toggle/shutdown (0xB2 0x7E)",
        initOk && onOk && offOk && disc4Ok,
        `init=${initOk} on=${onOk} off=${offOk} disc=${disc4Ok}`);
    check("live play bitmask feedback init/updates/shutdown (0xB2 0x7D)",
        initPlayOk && p1Ok && p13Ok && p3Ok && discPlayOk,
        `init=${initPlayOk} d1=${p1Ok} d1d3=${p13Ok} d3=${p3Ok} disc=${discPlayOk}`);
}

// ---------------------------------------------------------------- report ---
for (const r of rows) {
    console.log(`${r.ok ? "PASS" : "FAIL"}  ${r.name}${r.detail ? `  [${r.detail}]` : ""}`);
}
console.log(`\n${total - failures}/${total} checks passed`);
process.exit(failures === 0 ? 0 : 1);
