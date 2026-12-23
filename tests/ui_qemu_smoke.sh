#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# If qemu-aarch64 and the static binary exist, replay flow_happy under qemu-user.
# Otherwise SKIP with exit 0 (no cross toolchain on typical macOS hosts).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UI_DIR="$ROOT/installer/ui"
BIN="$UI_DIR/build/opd-installer-ui-aarch64"
FIX="$ROOT/tests/fixtures/installer/flow_happy.ndjson"
MOCK="$ROOT/tests/mock_backend.py"

make -C "$UI_DIR" aarch64-static

if ! command -v qemu-aarch64 >/dev/null 2>&1; then
  echo "SKIP: ui_qemu_smoke.sh (no qemu-aarch64)"
  exit 0
fi
if [[ ! -x "$BIN" ]]; then
  echo "SKIP: ui_qemu_smoke.sh (no aarch64 static binary)"
  exit 0
fi

export PYTHONUNBUFFERED=1
# Same driver as ui_headless_smoke.sh, wrapping the binary with qemu-aarch64.
python3 - "$BIN" "$MOCK" "$FIX" <<'PY'
import json, subprocess, sys, time

ui_bin, mock, fixture = sys.argv[1], sys.argv[2], sys.argv[3]
backend_cmd = f"{sys.executable} {mock} {fixture}"
proc = subprocess.Popen(
    ["qemu-aarch64", ui_bin, "--headless", "--backend-cmd", backend_cmd],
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

def wait_screen(name, timeout=12.0):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = dump()
        if last.get("screen") == name:
            return last
        time.sleep(0.2)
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
    time.sleep(0.35)

try:
    wait_screen("welcome", 10.0)
    tap_id("btn_continue")
    wait_screen("capacity", 6.0)
    tap_id("btn_gib_86")
    time.sleep(0.2)
    tap_id("btn_confirm")
    wait_screen("wifi", 8.0)
    deadline = time.time() + 10.0
    st = None
    while time.time() < deadline:
        st = dump()
        if widget(st, "wifi_0"):
            break
        time.sleep(0.2)
    else:
        raise SystemExit(f"FAIL: wifi_0 never appeared last={st}")
    tap_id("wifi_0")
    send({"key": "lab-psk-123"})
    tap_id("btn_join")
    wait_screen("payload", 6.0)
    tap_id("btn_github")
    wait_screen("done", 20.0)
    print("PASS: ui_qemu_smoke.sh screen=done", flush=True)
finally:
    try:
        proc.stdin.close()
    except Exception:
        pass
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        proc.kill()
PY
