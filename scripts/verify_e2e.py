#!/usr/bin/env python3
"""Closed-loop E2E verification for xbox-dj-midi.

Steps:
  1. ctest unit suite
  2. --check-device (exit 0, live gamepad or 1a34:f517 dongle detected)
  3. --self-test in background; aseqdump captures every live ALSA event
  4. captured events -> tests/test_mixxx_mapping.mjs (Mixxx closed loop)

Exit 0 only on 100% pass.
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import time

ROOT = "/home/slientbob/Projects/xbox-dj-midi"
BRIDGE = os.path.expanduser("~/.local/bin/xbox-dj-midi")
MJS = f"{ROOT}/tests/test_mixxx_mapping.mjs"
PORT_SPEC = "Xbox DJ MIDI:Xbox DJ MIDI"

results = []


def record(name, ok, detail=""):
    results.append((name, ok, detail))
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f"  [{detail}]" if detail else ""))


def sh(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


def step_check_device():
    print("== Step 2: --check-device ==")
    r = sh([BRIDGE, "--check-device"])
    record("exit code 0", r.returncode == 0, f"rc={r.returncode}")
    out = r.stdout + r.stderr
    gamepad = "Xbox 360 Controller" in out
    dongle = "1a34:f517" in out
    record("live gamepad or 1a34:f517 dongle detected", gamepad or dongle,
           "gamepad" if gamepad else ("dongle" if dongle else "neither found"))
    if not (gamepad or dongle):
        print(out)
    return r.returncode == 0 and (gamepad or dongle)


def step_selftest_capture():
    print("== Step 3: --self-test + aseqdump capture ==")
    st = subprocess.Popen(
        [BRIDGE, "--self-test", "--wait-subscriber-ms", "5000", "--delay-ms", "20"],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    cap = None
    try:
        deadline = time.time() + 15
        port_seen = False
        while time.time() < deadline:
            if "Xbox DJ MIDI" in sh(["aconnect", "-l"]).stdout:
                port_seen = True
                break
            time.sleep(0.2)
        record("ALSA port 'Xbox DJ MIDI' appears", port_seen)
        if not port_seen:
            return [], ""

        cap = subprocess.Popen(["aseqdump", "-p", PORT_SPEC],
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        time.sleep(0.5)  # subscription settles before the self-test emits

        st_out, _ = st.communicate(timeout=180)
        time.sleep(0.5)
        cap.terminate()
        try:
            cap_out, _ = cap.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            cap.kill()
            cap_out, _ = cap.communicate()

        m = re.search(r"(\d+)/(\d+) checks passed", st_out)
        record("self-test all checks passed",
               bool(m) and m.group(1) == m.group(2), m.group(0) if m else "no summary line")
        return parse_aseqdump(cap_out), st_out
    finally:
        if st.poll() is None:
            st.kill()
        if cap is not None and cap.poll() is None:
            cap.kill()


NOTE_RE = re.compile(r"Note (on|off)\s+(\d+), note (\d+), velocity (\d+)")
CC_RE = re.compile(r"Control change\s+(\d+), controller (\d+), value (\d+)")


def parse_aseqdump(out):
    events = []
    for line in out.splitlines():
        m = NOTE_RE.search(line)
        if m:
            kind, ch, note, vel = m.groups()
            status = (0x90 if kind == "on" else 0x80) | int(ch)
            events.append({"status": status, "data1": int(note), "data2": int(vel)})
            continue
        m = CC_RE.search(line)
        if m:
            ch, cc, val = m.groups()
            events.append({"status": 0xB0 | int(ch), "data1": int(cc), "data2": int(val)})
    return events


def step_mixxx(events):
    print("== Step 4: Mixxx closed-loop mapping ==")
    record("captured event count >= 100", len(events) >= 100, f"{len(events)} events")
    fd, jpath = tempfile.mkstemp(suffix=".json", prefix="xboxdj-events-")
    try:
        with os.fdopen(fd, "w") as f:
            json.dump({"events": events}, f)
        r = sh(["node", MJS, jpath])
        record("node test_mixxx_mapping.mjs exit 0", r.returncode == 0, f"rc={r.returncode}")
        print(r.stdout.rstrip())
        return r.returncode == 0
    finally:
        os.unlink(jpath)


def main():
    print("== Step 1: unit tests (ctest) ==")
    r = sh(["ctest", "--test-dir", f"{ROOT}/build", "--output-on-failure"])
    tail = [l for l in r.stdout.splitlines() if "tests passed" in l or "Failed" in l]
    record("ctest suite", r.returncode == 0, tail[-1] if tail else f"rc={r.returncode}")
    if r.returncode != 0:
        print(r.stdout)
        return finish()

    ok = step_check_device()
    events, _ = step_selftest_capture()
    ok = step_mixxx(events) and ok
    return finish()


def finish():
    print("\n== Summary ==")
    passed = sum(1 for _, ok, _ in results if ok)
    for name, ok, detail in results:
        print(f"  [{'PASS' if ok else 'FAIL'}] {name}" + (f"  [{detail}]" if detail else ""))
    print(f"\n{passed}/{len(results)} steps passed")
    sys.exit(0 if passed == len(results) else 1)


if __name__ == "__main__":
    main()
