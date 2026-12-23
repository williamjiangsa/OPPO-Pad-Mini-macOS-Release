#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# host-native compile → mock_backend(flow_happy) → tap through wizard → dump done.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UI_DIR="$ROOT/installer/ui"
BIN="$UI_DIR/build/opd-installer-ui"
FIX="$ROOT/tests/fixtures/installer/flow_happy.ndjson"
MOCK="$ROOT/tests/mock_backend.py"

make -C "$UI_DIR" host-native

if [[ ! -x "$BIN" ]]; then
  echo "FAIL: host-native binary missing: $BIN" >&2
  exit 1
fi

export PYTHONUNBUFFERED=1

python3 - "$BIN" "$MOCK" "$FIX" <<'PY'
import json, os, subprocess, sys, time

ui_bin, mock, fixture = sys.argv[1], sys.argv[2], sys.argv[3]
backend_cmd = f"{sys.executable} {mock} {fixture}"
proc = subprocess.Popen(
    [ui_bin, "--headless", "--backend-cmd", backend_cmd],
    stdin=subprocess.PIPE,
    stdout=subprocess.PIPE,
    stderr=subprocess.PIPE,
    text=True,
    bufsize=1,
)

def send(obj):
    proc.stdin.write(json.dumps(obj) + "\n")
    proc.stdin.flush()

def dump(timeout=2.0):
    send({"dump": 1})
    deadline = time.time() + timeout
    while time.time() < deadline:
        line = proc.stdout.readline()
        if not line:
            time.sleep(0.05)
            continue
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue
        if "ui_state" in msg:
            return msg["ui_state"]
    raise SystemExit("FAIL: dump timeout")

def wait_screen(name, timeout=8.0):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = dump()
        if last.get("screen") == name:
            return last
        time.sleep(0.15)
    raise SystemExit(f"FAIL: screen {name!r} not reached, last={last}")

def widget(state, wid):
    for w in state.get("widgets") or []:
        if w.get("id") == wid:
            return w
    return None

def tap_id(wid, hold_ms=80):
    st = dump()
    w = widget(st, wid)
    if not w:
        ids = [x.get("id") for x in st.get("widgets") or []]
        raise SystemExit(f"FAIL: widget {wid!r} missing on {st.get('screen')} ids={ids}")
    x = int(w["x"] + w["w"] / 2)
    y = int(w["y"] + w["h"] / 2)
    send({"tap": [x, y], "hold_ms": hold_ms})
    time.sleep(0.25)
    # extra timer ticks for LVGL click
    time.sleep(0.05)

try:
    wait_screen("welcome", 6.0)
    tap_id("btn_continue")
    wait_screen("capacity", 4.0)
    tap_id("btn_gib_86")
    time.sleep(0.2)
    tap_id("btn_confirm")
    wait_screen("wifi", 6.0)
    # wait until scan results populate wifi_0
    deadline = time.time() + 8.0
    st = None
    while time.time() < deadline:
        st = dump()
        if widget(st, "wifi_0"):
            break
        time.sleep(0.2)
    else:
        raise SystemExit(f"FAIL: wifi_0 never appeared last={st}")
    tap_id("wifi_0")
    time.sleep(0.2)
    send({"key": "lab-psk-123"})
    time.sleep(0.1)
    tap_id("btn_join")
    wait_screen("payload", 4.0)
    tap_id("btn_github")
    wait_screen("done", 12.0)
    st = dump()
    print("PASS: ui_headless_smoke.sh screen=done", flush=True)
    print("ui_state=" + json.dumps(st), flush=True)
finally:
    try:
        proc.stdin.close()
    except Exception:
        pass
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
    err = proc.stderr.read() if proc.stderr else ""
    if err:
        sys.stderr.write(err[-8000:])
    if proc.returncode not in (0, None) and proc.returncode != 0:
        # UI may still be in the run loop; smoke success is the dump assertion.
        pass
PY
