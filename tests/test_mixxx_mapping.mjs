// Closed-loop validation: Xbox DJ MIDI XML mapping + JS handlers vs captured
// live ALSA MIDI events (from `aseqdump -p "Xbox DJ MIDI:Xbox DJ MIDI"`).
//
// Spatial Console v2: 45 controls (19 CCs + 26 notes) across ch1/ch2/ch3.
//
// Usage: node test_mixxx_mapping.mjs [events.json]   (JSON on stdin if no arg)
// JSON:  {"events": [{"status": 144, "data1": 36, "data2": 127}, ...]}
//
// Exit 0 only when schema, VM load, and all 45 feature rows pass.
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

check("45 <control> entries", controls.length === 45, `found ${controls.length}`);
check("every <key> starts with 'XboxDJ.'",
    controls.length > 0 && controls.every((c) => c.key?.startsWith("XboxDJ.")));
check("every entry has group/numeric status+midino/script-binding",
    controls.every((c) => c.group && Number.isInteger(c.statusNum) &&
        Number.isInteger(c.midinoNum) && c.scriptBinding));

// Exact routing table: [group, status, midino] — guards against drift.
const D1N = [
    ["[Channel1]", "0x90", "0x24"], ["[Channel1]", "0x90", "0x25"], ["[Channel1]", "0x90", "0x26"],
    ["[Channel1]", "0x90", "0x27"], ["[Channel1]", "0x90", "0x28"], ["[Channel1]", "0x90", "0x29"],
    ["[Channel1]", "0x90", "0x2A"], ["[Channel1]", "0x90", "0x2B"], ["[Channel1]", "0x90", "0x2C"],
    ["[Channel1]", "0x90", "0x2D"], ["[Channel1]", "0x90", "0x2E"], ["[Channel1]", "0x90", "0x2F"],
];
const D1C = [
    ["[Channel1]", "0xB0", "0x01"], ["[Channel1]", "0xB0", "0x02"], ["[Channel1]", "0xB0", "0x03"],
    ["[Channel1]", "0xB0", "0x04"], ["[Channel1]", "0xB0", "0x05"], ["[Channel1]", "0xB0", "0x07"],
    ["[Channel1]", "0xB0", "0x0A"],
];
const MASTER = [
    ["[Library]", "0x92", "0x2C"], ["[Library]", "0x92", "0x2D"],
    ["[Master]", "0xB2", "0x01"], ["[Master]", "0xB2", "0x02"],
    ["[EffectRack1_EffectUnit1]", "0xB2", "0x03"], ["[Master]", "0xB2", "0x04"],
    ["[Master]", "0xB2", "0x08"],
];
const D2 = (rows, sFrom, sTo) =>
    rows.map(([g, s, m]) => [g.replace("[Channel1]", "[Channel2]"), s.replace(sFrom, sTo), m]);
const EXPECTED = [
    ...D1N, ...D1C,
    ...D2(D1N, "0x90", "0x91"),
    ...D2(D1C, "0xB0", "0xB1"),
    ...MASTER,
].map(([g, s, m]) => `${g}|${parseInt(s, 16)}|${parseInt(m, 16)}`).sort();

const actual = controls.map((c) => `${c.group}|${c.statusNum}|${c.midinoNum}`).sort();
check("routing table matches kGrid spec exactly (45 rows)",
    JSON.stringify(actual) === JSON.stringify(EXPECTED),
    JSON.stringify(actual) === JSON.stringify(EXPECTED) ? "" : `got ${actual.length} rows, mismatch`);

// ------------------------------------------------------------------- VM ----
const jsSrc = fs.readFileSync(JS_PATH, "utf8");
const calls = [];
const engine = {
    getValue: (group, key) => { calls.push({ fn: "getValue", args: [group, key] }); return 0; },
    setValue: (group, key, value) => { calls.push({ fn: "setValue", args: [group, key, value] }); },
    setParameter: (group, key, value) => { calls.push({ fn: "setParameter", args: [group, key, value] }); },
};
const script = {
    toggleControl: (group, key) => { calls.push({ fn: "toggleControl", args: [group, key] }); },
};
const sandbox = { engine, script };
vm.createContext(sandbox);
vm.runInContext(jsSrc, sandbox, { filename: "Xbox_DJ_MIDI.midi.js" });

const HANDLERS = ["playPause", "cue", "sync", "hotcue1", "hotcue2", "hotcue3", "hotcue4",
    "pfl", "loadTrack", "fxRoute", "beatloop4", "rateReset", "libraryUp", "libraryDown",
    "pregain", "eqHigh", "eqMid", "eqLow", "filter", "volume", "rate", "mainGain",
    "headGain", "fx1Mix", "masterBalance", "crossfader"];
check("var XboxDJ defined with all 26 handlers",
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

let unmatched = 0;
for (const ev of events) {
    const c = controls.find((c) => c.statusNum === ev.status && c.midinoNum === ev.data1);
    if (!c) continue; // NoteOff (0x80) and other unbound statuses skipped by design
    const fn = c.key.split(".").slice(1).join(".");
    const handler = sandbox.XboxDJ?.[fn];
    if (typeof handler === "function") {
        handler(ev.status & 0x0f, ev.data1, ev.data2, ev.status, c.group);
    }
}
const nonNoteOffUnmatched = events.filter((ev) =>
    (ev.status & 0xf0) !== 0x80
    && !controls.some((c) => c.statusNum === ev.status && c.midinoNum === ev.data1)).length;
check("every NoteOn/CC event routed to a binding (only NoteOff unbound)",
    nonNoteOffUnmatched === 0,
    `${events.length} events, ${unmatched} NoteOffs skipped by design, ${nonNoteOffUnmatched} unexpected`);

// ------------------------------------------------------------ feature rows -
const F = (fn, group, key, pred) => (c) =>
    c.fn === fn && c.args[0] === group && c.args[1] === key && (pred ? pred(c.args[2]) : true);
const anyCall = (p) => calls.some(p);
const ccVals = (fn, group, key) => calls.filter(F(fn, group, key)).map((c) => c.args[2]);
const distinct = (a) => new Set(a).size;
const sweepOK = (vals) => vals.length >= 2 && distinct(vals) >= 2;
const centerMap = (v) => Math.max(-1, Math.min(1, v === 64 ? 0 : (v - 64) / 63));

// Per-deck knob groups: [name, cc, handler fn, engine call, group/key]
const DECKS = [
    ["[Channel1]", "Deck 1"],
    ["[Channel2]", "Deck 2"],
];
const EQ_P = { eqHigh: "parameter3", eqMid: "parameter2", eqLow: "parameter1" };

const FEATURES = [];
for (const [group, label] of DECKS) {
    // Buttons (NoteOn-driven, value 1)
    FEATURES.push([`${label} Play`, anyCall(F("toggleControl", group, "play"))]);
    FEATURES.push([`${label} Cue`, anyCall(F("setValue", group, "cue_default", (v) => v === 1))]);
    FEATURES.push([`${label} Sync`, anyCall(F("setValue", group, "beatsync", (v) => v === 1))]);
    for (let i = 1; i <= 4; ++i)
        FEATURES.push([`${label} Hotcue ${i}`,
            anyCall(F("setValue", group, `hotcue_${i}_activate`, (v) => v === 1))]);
    FEATURES.push([`${label} PFL`, anyCall(F("toggleControl", group, "pfl"))]);
    FEATURES.push([`${label} Load track`,
        anyCall(F("setValue", group, "LoadSelectedTrack", (v) => v === 1))]);
    FEATURES.push([`${label} FX1 route`,
        anyCall(F("toggleControl", "[EffectRack1_EffectUnit1]", `group_${group}_enable`))]);
    FEATURES.push([`${label} Loop4`,
        anyCall(F("setValue", group, "beatloop_4_toggle", (v) => v === 1))]);
    FEATURES.push([`${label} Rate0`, anyCall(F("setValue", group, "rate", (v) => v === 0))]);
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
// Master / FX / Library (ch3)
FEATURES.push(["Main Gain", sweepOK(ccVals("setParameter", "[Master]", "gain"))]);
FEATURES.push(["Head Gain", sweepOK(ccVals("setParameter", "[Master]", "headGain"))]);
FEATURES.push(["FX1 Mix", sweepOK(ccVals("setParameter", "[EffectRack1_EffectUnit1]", "mix"))]);
FEATURES.push(["Library Up", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === -1))]);
FEATURES.push(["Library Down", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === 1))]);
FEATURES.push(["Master Balance", sweepOK(ccVals("setValue", "[Master]", "balance"))]);
{
    const xf = ccVals("setValue", "[Master]", "crossfader");
    const lastCC8 = events.filter((e) => e.status === 0xB2 && e.data1 === 8).pop();
    const latched = lastCC8 ? centerMap(lastCC8.data2) : null;
    FEATURES.push(["Crossfader moved & latched",
        sweepOK(xf) && xf.length > 0 && xf[xf.length - 1] === latched]);
}

for (const [name, ok] of FEATURES)
    check(name, ok, ok ? "" : "no matching engine call in captured stream");

// ---------------------------------------------------------------- report ---
for (const r of rows) {
    console.log(`${r.ok ? "PASS" : "FAIL"}  ${r.name}${r.detail ? `  [${r.detail}]` : ""}`);
}
console.log(`\n${total - failures}/${total} checks passed`);
process.exit(failures === 0 ? 0 : 1);