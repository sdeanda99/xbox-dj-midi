#!/usr/bin/env python3
"""Closed-loop E2E verification for xbox-dj-midi (Spatial Console v3.7).

Steps:
  1. ctest unit tests (mapper v3.7 45-node LateNight graph rules).
  2. xbox-dj-midi --check-device (live gamepad or 1a34:f517 dongle).
  3. xbox-dj-midi --self-test on the real ALSA port, captured live with
     aseqdump (all NoteOn/NoteOff/CC events).
  4. Node closed-loop test: dispatch captured events through the 110-binding
     Mixxx XML table into the JS handlers; assert every feature row,
     including press+release for cue/hotcues, the reloop_toggle path, the
     Start/Rew transport pulse, hotcue clear pulses, syncOff, and dropCut.

Exit 0 only on 100% PASS.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time

MAC = sys.platform == "darwin"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BRIDGE = f"{ROOT}/build/xbox-dj-midi"
DUMP = f"{ROOT}/build/xbox-dj-mididump"
MJS = f"{ROOT}/tests/test_mixxx_mapping.mjs"
PORT_SPEC = "Xbox DJ MIDI:Xbox DJ MIDI"

results = []


def record(name, ok, detail=""):
    results.append((name, ok, detail))
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f"  [{detail}]" if detail else ""))


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def step_ctest():
    print("== Step 1: unit tests (ctest) ==")
    r = sh(["ctest", "--test-dir", f"{ROOT}/build", "--output-on-failure"])
    ok = r.returncode == 0
    tail = [ln for ln in r.stdout.splitlines() if "tests passed" in ln or "Failed" in ln]
    record("ctest mapper unit tests", ok, tail[-1] if tail else f"exit {r.returncode}")
    return ok


def step_check_device():
    print("== Step 2: --check-device ==")
    r = sh([BRIDGE, "--check-device"])
    out = r.stdout + r.stderr
    m = re.search(r"SDL3 gamepads \((\d+)\)", out)
    gamepad = bool(m and int(m.group(1)) > 0) or "Xbox 360" in out
    dongle = "1a34:f517" in out
    record("--check-device exits 0", r.returncode == 0, f"exit {r.returncode}")
    record("live gamepad or 1a34:f517 dongle detected", gamepad or dongle)
    return r.returncode == 0


def step_selftest_capture():
    print("== Step 3: --self-test + aseqdump capture ==")
    log = tempfile.NamedTemporaryFile("w+", suffix=".selftest.log", delete=False)
    proc = subprocess.Popen(
        [BRIDGE, "--self-test", "--wait-subscriber-ms", "5000", "--delay-ms", "10"],
        stdout=log, stderr=subprocess.STDOUT, text=True)

    # Wait for this self-test process's own ALSA port to appear (avoids colliding
    # with an already-running live xbox-dj-midi session).
    deadline = time.time() + 15
    target_port = None
    pid_pat = re.compile(rf"client (\d+): 'Xbox DJ MIDI' \[type=user,pid={proc.pid}\]")
    while time.time() < deadline:
        if proc.poll() is not None:
            break
        if MAC:
            # CoreMIDI sources carry no PID: stop any live bridge before running this.
            if "Xbox DJ MIDI" in sh([BRIDGE, "--check-device"]).stdout:
                target_port = PORT_SPEC
                break
        else:
            m = pid_pat.search(sh(["aconnect", "-l"]).stdout)
            if m:
                target_port = f"{m.group(1)}:0"
                break
        time.sleep(0.1)
    port_up = target_port is not None
    record("ALSA port 'Xbox DJ MIDI' appears", port_up, target_port or "")
    if not port_up:
        proc.kill()
        proc.wait()
        log.close()
        return []

    # Attach the capture (self-test waits up to 5 s for a subscriber).
    cap = subprocess.Popen([DUMP] if MAC else ["aseqdump", "-p", target_port],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    time.sleep(0.7)

    try:
        proc.wait(timeout=120)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        record("--self-test finishes", False, "killed after 120 s")
    time.sleep(0.5)  # let in-flight events drain into aseqdump
    cap.terminate()
    cap_out, _ = cap.communicate(timeout=10)
    log.close()

    st = open(log.name).read()
    os.unlink(log.name)
    st_tail = [ln for ln in st.splitlines() if "SELF-TEST" in ln or "PASS" in ln][-3:]
    record("--self-test exits 0", proc.returncode == 0, f"exit {proc.returncode}")
    for ln in st_tail:
        print(f"      | {ln}")

    events = parse_aseqdump(cap_out)
    record("aseqdump captured MIDI events", len(events) > 0, f"{len(events)} events")
    return events


NOTE_RE = re.compile(r"Note (on|off)\s+(\d+), note (\d+), velocity (\d+)")
CC_RE = re.compile(r"Control change\s+(\d+), controller (\d+), value (\d+)")


def parse_aseqdump(out):
    events = []
    for line in out.splitlines():
        m = NOTE_RE.search(line)
        if m:
            kind, ch, note, vel = m.groups()
            events.append({"status": (0x90 if kind == "on" else 0x80) | int(ch),
                           "data1": int(note), "data2": int(vel)})
            continue
        m = CC_RE.search(line)
        if m:
            ch, cc, val = m.groups()
            events.append({"status": 0xB0 | int(ch), "data1": int(cc), "data2": int(val)})
    return events


def step_mixxx(events):
    print("== Step 4: Mixxx closed-loop mapping (110 bindings) ==")
    if not events:
        record("node mapping test", False, "no captured events")
        return False
    fd, jpath = tempfile.mkstemp(suffix=".json")
    with os.fdopen(fd, "w") as f:
        json.dump({"events": events}, f)
    r = sh(["node", MJS, jpath])
    os.unlink(jpath)
    m = re.search(r"(\d+)/(\d+) checks passed", r.stdout)
    passed = int(m.group(1)) if m else 0
    total = int(m.group(2)) if m else 0
    fails = [ln for ln in r.stdout.splitlines() if ln.startswith("FAIL")]
    record("node mapping test 100% PASS",
           r.returncode == 0 and total > 0 and passed == total,
           f"{passed}/{total}" + (f", {len(fails)} FAIL rows" if fails else ""))
    for ln in fails[:10]:
        print(f"      | {ln}")
    return r.returncode == 0 and passed == total


def main():
    ok = step_ctest()
    if not ok:
        print("\nUnit tests failed — aborting.")
        sys.exit(1)
    step_check_device()
    events = step_selftest_capture()
    step_mixxx(events)

    print("\n== Summary ==")
    passed = sum(1 for _, ok, _ in results if ok)
    for name, ok, detail in results:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f"  [{detail}]" if detail else ""))
    print(f"\n{passed}/{len(results)} checks passed")
    sys.exit(0 if passed == len(results) else 1)


if __name__ == "__main__":
    main()