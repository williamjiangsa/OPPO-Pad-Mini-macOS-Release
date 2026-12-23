#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Replay installerd NDJSON events and check the UI→backend message sequence.

Fixture file (NDJSON), one object per line:
  {"send": { ... backend→UI message ... }}
  {"expect": { ... subset of a UI→backend message ... }}
  {"sleep_ms": 50}
"""
from __future__ import annotations

import json
import select
import sys
import time
from pathlib import Path
from typing import Any


def _eprint(*args: object) -> None:
    print(*args, file=sys.stderr, flush=True)


def _subset(expected: Any, actual: Any) -> bool:
    if isinstance(expected, dict):
        if not isinstance(actual, dict):
            return False
        return all(k in actual and _subset(v, actual[k]) for k, v in expected.items())
    if isinstance(expected, list):
        if not isinstance(actual, list) or len(actual) < len(expected):
            return False
        return all(_subset(e, a) for e, a in zip(expected, actual))
    return expected == actual


def _read_line(timeout: float) -> str | None:
    r, _, _ = select.select([sys.stdin], [], [], timeout)
    if not r:
        return None
    line = sys.stdin.readline()
    if line == "":
        return None
    return line


def run_fixture(path: Path, expect_timeout: float = 20.0) -> int:
    steps: list[dict[str, Any]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        steps.append(json.loads(line))

    for i, step in enumerate(steps):
        if "sleep_ms" in step:
            time.sleep(max(0, int(step["sleep_ms"])) / 1000.0)
            continue
        if "send" in step:
            sys.stdout.write(json.dumps(step["send"], separators=(",", ":")) + "\n")
            sys.stdout.flush()
            _eprint(f"mock send [{i}] {step['send'].get('type')}")
            continue
        if "expect" in step:
            want = step["expect"]
            deadline = time.monotonic() + expect_timeout
            got = None
            while time.monotonic() < deadline:
                raw = _read_line(max(0.05, deadline - time.monotonic()))
                if raw is None:
                    continue
                raw = raw.strip()
                if not raw:
                    continue
                try:
                    got = json.loads(raw)
                except json.JSONDecodeError:
                    _eprint(f"mock skip non-json: {raw[:120]}")
                    continue
                _eprint(f"mock recv [{i}] {got.get('type')} {got}")
                if _subset(want, got):
                    break
                _eprint(f"mock extra (ignored until match): {got}")
            else:
                _eprint(f"FAIL: timeout waiting for expect {want} last={got}")
                return 1
            continue
        _eprint(f"FAIL: unknown fixture step {step}")
        return 1
    _eprint(f"PASS: mock_backend {path.name} ({len(steps)} steps)")
    # Keep stdin open until the UI exits so a late abort/dump does not SIGPIPE.
    time.sleep(2.0)
    return 0


def main() -> int:
    if len(sys.argv) < 2:
        _eprint("usage: mock_backend.py <fixture.ndjson>")
        return 2
    return run_fixture(Path(sys.argv[1]))


if __name__ == "__main__":
    raise SystemExit(main())
