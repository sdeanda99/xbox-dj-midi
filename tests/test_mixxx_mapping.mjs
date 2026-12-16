// Closed-loop validation: Xbox DJ MIDI XML mapping + JS handlers vs captured
// live ALSA MIDI events (from `aseqdump -p "Xbox DJ MIDI:Xbox DJ MIDI"`).
//
// Usage: node test_mixxx_mapping.mjs [events.json]   (JSON on stdin if no arg)
// JSON:  {"events": [{"status": 144, "data1": 36, "data2": 127}, ...]}
//
// Exit 0 only when schema, VM load, and all 29 feature rows pass.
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

check("root <MixxxControllerPreset mixxxVersion=\"2.4+\" schemaVersion=\"1\">",
    /<MixxxControllerPreset\s+mixxxVersion="2\.4\+"\s+schemaVersion="1"\s*>/.test(xml));
check("<info> name/author/description",
    /<info>\s*<name>Xbox DJ MIDI<\/name>\s*<author>xbox-dj-midi<\/author>\s*<description>[^<]*<\/description>\s*<\/info>/.test(xml));
check("<controller id=\"Xbox DJ MIDI\">", /<controller\s+id="Xbox DJ MIDI"\s*>/.test(xml));
check("<scriptfiles> Xbox_DJ_MIDI.midi.js functionprefix=XboxDJ",
    /<scriptfiles>\s*<file\s+filename="Xbox_DJ_MIDI\.midi\.js"\s+functionprefix="XboxDJ"\s*\/>\s*<\/scriptfiles>/.test(xml));

const controls = [];
for (const m of xml.matchAll(/<control>([\s\S]*?)<\/control>/g)) {
    const block = m[1];
    const pick = (tag) => {
        const t = block.match(new RegExp("<" + tag + ">([^<]*)</" + tag + ">"));
        return t ? t[1].trim() : null;
    };
    controls.push({
        group: pick("group"),
        key: pick("key"),
        status: pick("status")?.toLowerCase() ?? null,
        midino: pick("midino")?.toLowerCase() ?? null,
        statusNum: parseInt(pick("status") ?? "0", 16),
        midinoNum: parseInt(pick("midino") ?? "0", 16),
        scriptBinding: /<options>\s*<script-binding\s*\/>\s*<\/options>/.test(block),
    });
}

check("29 <control> entries", controls.length === 29, `found ${controls.length}`);
check("every <key> starts with 'XboxDJ.'",
    controls.length > 0 && controls.every((c) => c.key?.startsWith("XboxDJ.")));
check("every entry has group/status/midino/script-binding",
    controls.every((c) => c.group && c.status && c.midino && c.scriptBinding));

// Exact routing table: [group, status, midino] — guards against drift.
const EXPECTED = [
    ["[Channel1]", "0x90", "0x24"], ["[Channel1]", "0x90", "0x25"], ["[Channel1]", "0x90", "0x26"],
    ["[Channel1]", "0x90", "0x27"], ["[Channel1]", "0x90", "0x28"], ["[Channel1]", "0x90", "0x29"],
    ["[Channel1]", "0x90", "0x2a"], ["[Channel1]", "0x90", "0x2b"], ["[Channel1]", "0x90", "0x2e"],
    ["[Channel2]", "0x91", "0x24"], ["[Channel2]", "0x91", "0x25"], ["[Channel2]", "0x91", "0x26"],
    ["[Channel2]", "0x91", "0x27"], ["[Channel2]", "0x91", "0x28"], ["[Channel2]", "0x91", "0x29"],
    ["[Channel2]", "0x91", "0x2a"], ["[Channel2]", "0x91", "0x2b"], ["[Channel2]", "0x90", "0x2f"],
    ["[Library]", "0x90", "0x2c"], ["[Library]", "0x90", "0x2d"],
    ["[Master]", "0xb0", "0x08"],
    ["[Channel1]", "0xb0", "0x07"], ["[Channel1]", "0xb0", "0x0a"], ["[Channel1]", "0xb0", "0x0b"],
    ["[Channel1]", "0xb0", "0x0c"],
    ["[Channel2]", "0xb1", "0x07"], ["[Channel2]", "0xb1", "0x0a"], ["[Channel2]", "0xb1", "0x0b"],
    ["[Channel2]", "0xb1", "0x0c"],
].map(([g, s, m]) => `${g}|${parseInt(s, 16)}|${parseInt(m, 16)}`).sort();

const actual = controls.map((c) => `${c.group}|${c.statusNum}|${c.midinoNum}`).sort();
check("routing table matches spec exactly (29 rows)",
    JSON.stringify(actual) === JSON.stringify(EXPECTED),
    JSON.stringify(actual) === JSON.stringify(EXPECTED) ? "" : `got ${actual.length} rows, mismatch`);

// ------------------------------------------------------------------- VM ----
const jsSrc = fs.readFileSync(JS_PATH, "utf8");
const calls = [];
const engine = {
    getValue: () => 0,
    setValue: (group, key, value) => { calls.push({ fn: "setValue", args: [group, key, value] }); },
    setParameter: (group, key, value) => { calls.push({ fn: "setParameter", args: [group, key, value] }); },
};
const script = {
    toggleControl: (group, key) => { calls.push({ fn: "toggleControl", args: [group, key] }); },
};
const sandbox = { engine, script };
vm.createContext(sandbox);
vm.runInContext(jsSrc, sandbox, { filename: "Xbox_DJ_MIDI.midi.js" });

const HANDLERS = ["playPause", "cue", "sync", "hotcue1", "beatloop4", "resetFilterEq", "pfl",
    "fxToggle", "libraryUp", "libraryDown", "loadDeck1", "loadDeck2", "crossfader",
    "volume", "pitchBend", "filter", "lowEq"];
check("var XboxDJ defined with all 17 handlers",
    typeof sandbox.XboxDJ === "object" && sandbox.XboxDJ !== null
    && HANDLERS.every((h) => typeof sandbox.XboxDJ[h] === "function"));

// -------------------------------------------------------------- dispatch ---
let events = [];
try {
    const arg = process.argv[2];
    const raw = arg ? fs.readFileSync(arg, "utf8") : fs.readFileSync(0, "utf8");
    events = JSON.parse(raw).events ?? [];
} catch (e) {
    check("load captured events JSON", false, String(e));
}

let unmatched = 0;
for (const ev of events) {
    const ctl = controls.find((c) => c.statusNum === ev.status && c.midinoNum === ev.data1);
    if (!ctl) { ++unmatched; continue; } // NoteOff (0x80) — no binding by design
    const fn = ctl.key.split(".")[1];
    const handler = sandbox.XboxDJ[fn];
    if (typeof handler !== "function") { ++unmatched; continue; }
    handler(ev.status & 0x0f, ev.data1, ev.data2, ev.status, ctl.group);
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
const lastVal = (p) => { for (let i = calls.length - 1; i >= 0; --i) if (p(calls[i])) return calls[i].args[2]; return null; };
const ccVals = (fn, group, key) => calls.filter(F(fn, group, key)).map((c) => c.args[2]);
const distinct = (a) => new Set(a).size;

const sweepOK = (vals) => {
    const swept = vals.filter((v) => v > 0.51); // excludes resync/reset at 0.5/0.5039
    return distinct(swept) >= 2;
};

const xf = ccVals("setValue", "[Master]", "crossfader");
const vol1 = ccVals("setParameter", "[Channel1]", "volume");
const vol2 = ccVals("setParameter", "[Channel2]", "volume");
const rate1 = ccVals("setValue", "[Channel1]", "rate");
const rate2 = ccVals("setValue", "[Channel2]", "rate");
const filt1 = ccVals("setParameter", "[QuickEffectRack1_[Channel1]]", "super1");
const filt2 = ccVals("setParameter", "[QuickEffectRack1_[Channel2]]", "super1");
const eq1 = ccVals("setParameter", "[EqualizerRack1_[Channel1]_Effect1]", "parameter1");
const eq2 = ccVals("setParameter", "[EqualizerRack1_[Channel2]_Effect1]", "parameter1");

const FEATURES = [
    ["Deck 1 A  play/pause", anyCall(F("toggleControl", "[Channel1]", "play"))],
    ["Deck 1 B  cue", anyCall(F("setValue", "[Channel1]", "cue_default", (v) => v === 1))],
    ["Deck 1 X  sync", anyCall(F("setValue", "[Channel1]", "beatsync", (v) => v === 1))],
    ["Deck 1 Y  hotcue 1", anyCall(F("setValue", "[Channel1]", "hotcue_1_activate", (v) => v === 1))],
    ["Deck 1 RB beatloop 4", anyCall(F("setValue", "[Channel1]", "beatloop_4_toggle", (v) => v === 1))],
    ["Deck 1 START PFL", anyCall(F("toggleControl", "[Channel1]", "pfl"))],
    ["Deck 1 BACK FX unit 1", anyCall(F("toggleControl", "[EffectRack1_EffectUnit1]", "group_[Channel1]_enable"))],
    ["Deck 1 L3 reset filter+EQ",
        anyCall(F("setParameter", "[QuickEffectRack1_[Channel1]]", "super1", (v) => v === 0.5))
        && anyCall(F("setParameter", "[EqualizerRack1_[Channel1]_Effect1]", "parameter1", (v) => v === 0.5))],
    ["Deck 2 A  play/pause", anyCall(F("toggleControl", "[Channel2]", "play"))],
    ["Deck 2 B  cue", anyCall(F("setValue", "[Channel2]", "cue_default", (v) => v === 1))],
    ["Deck 2 X  sync", anyCall(F("setValue", "[Channel2]", "beatsync", (v) => v === 1))],
    ["Deck 2 Y  hotcue 1", anyCall(F("setValue", "[Channel2]", "hotcue_1_activate", (v) => v === 1))],
    ["Deck 2 RB beatloop 4", anyCall(F("setValue", "[Channel2]", "beatloop_4_toggle", (v) => v === 1))],
    ["Deck 2 START PFL", anyCall(F("toggleControl", "[Channel2]", "pfl"))],
    ["Deck 2 BACK FX unit 1", anyCall(F("toggleControl", "[EffectRack1_EffectUnit1]", "group_[Channel2]_enable"))],
    ["Deck 2 R3 reset filter+EQ",
        anyCall(F("setParameter", "[QuickEffectRack1_[Channel2]]", "super1", (v) => v === 0.5))
        && anyCall(F("setParameter", "[EqualizerRack1_[Channel2]_Effect1]", "parameter1", (v) => v === 0.5))],
    ["Library browse up", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === -1))],
    ["Library browse down", anyCall(F("setValue", "[Library]", "MoveVertical", (v) => v === 1))],
    ["Load track into Deck 1", anyCall(F("setValue", "[Channel1]", "LoadSelectedTrack", (v) => v === 1))],
    ["Load track into Deck 2", anyCall(F("setValue", "[Channel2]", "LoadSelectedTrack", (v) => v === 1))],
    // Crossfader: pulled below center, pushed above, final position off-center
    // (latched — no snap back to 0.0 after the last trigger release).
    ["Crossfader moved & latched",
        xf.some((v) => v < -0.05) && xf.some((v) => v > 0.05)
        && xf.length > 0 && Math.abs(xf[xf.length - 1]) > 0.05],
    ["Deck 1 volume swept down", vol1.some((v) => v < 0.78)],
    ["Deck 2 volume swept up", vol2.some((v) => v > 0.79)],
    ["Deck 1 pitch moved + spring-back", rate1.some((v) => v > 0.05) && lastVal(F("setValue", "[Channel1]", "rate")) === 0.0],
    ["Deck 2 pitch moved + spring-back", rate2.some((v) => v < -0.05) && lastVal(F("setValue", "[Channel2]", "rate")) === 0.0],
    ["Deck 1 filter sweep", sweepOK(filt1)],
    ["Deck 2 filter sweep", sweepOK(filt2)],
    ["Deck 1 low EQ sweep", sweepOK(eq1)],
    ["Deck 2 low EQ sweep", sweepOK(eq2)],
];

for (const [name, ok] of FEATURES) check(name, ok, ok ? "" : "no matching engine call in captured stream");

// ---------------------------------------------------------------- report ---
for (const r of rows) {
    console.log(`${r.ok ? "PASS" : "FAIL"}  ${r.name}${r.detail ? `  [${r.detail}]` : ""}`);
}
console.log(`\n${total - failures}/${total} checks passed`);
process.exit(failures === 0 ? 0 : 1);
