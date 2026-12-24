#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""PWR-07: single-variable power ablation (OFF sample → ON → OFF restore).

Reuses `daily_workload` SSH/collector and `daily_workload_lib.summarize_phase`.
L-19: refuses to run when `pmset -g assertions` shows active Speaker audio clients.

Default is --dry-run (prints hook commands only). Live tablet path: Phase 1 E3.
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from daily_workload import (  # noqa: E402
    StreamCollector,
    resolve_ssh_target,
    ssh_quick,
)
from daily_workload_lib import (  # noqa: E402
    parse_assertions_summary,
    parse_pm_idle,
    summarize_phase,
    diff_pm_idle,
)


def l19_speaker_violations(assertions_raw: str) -> list[str]:
    """L-19 / FEATURE-GAP-MATRIX: block if pmset shows active Speaker audio clients."""
    hits: list[str] = []
    for line in assertions_raw.splitlines():
        if "Speaker" not in line and "speaker" not in line:
            continue
        low = line.lower()
        if "prevent" in low or "noidle" in low or "created for" in low or "coreaudiod" in low:
            hits.append(line.strip())
    return hits


def fetch_pmset_assertions(target: str, is_ipv6: bool, *, dry_run: bool) -> str:
    if dry_run:
        return ""
    rc, out, err = ssh_quick(
        target,
        is_ipv6,
        "pmset -g assertions 2>/dev/null | head -n 80",
        timeout=12.0,
    )
    if rc != 0:
        raise RuntimeError(f"pmset assertions failed rc={rc}: {err[:200]}")
    return out


def _ssh_shell(target: str, is_ipv6: bool, script: str, *, timeout: float) -> tuple[int, str, str]:
    import subprocess

    cmd = [
        "ssh",
        "-o",
        "BatchMode=yes",
        "-o",
        "ConnectTimeout=8",
        "-o",
        "StrictHostKeyChecking=accept-new",
    ]
    if is_ipv6:
        cmd.extend(["-6"])
    cmd.extend([target, "/bin/sh", "-c", script])
    try:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout or ""
        err = (exc.stderr or "") + " (timeout)"
        return 124, out if isinstance(out, str) else out.decode(), err


@dataclass
class HookContext:
    dry_run: bool
    target: str
    is_ipv6: bool
    verbose: bool
    journal: list[str] = field(default_factory=list)

    def emit(self, kind: str, cmd: str) -> None:
        line = f"[pwr] {kind}: {cmd}"
        self.journal.append(line)
        print(line, flush=True)

    def serial(self, cmd: str) -> None:
        if self.dry_run:
            self.emit("serial(dry-run)", cmd)
            return
        # Kernel `sm8845_usbcon` / `s6` commands are USB-C serial in production probes
        # (`scripts/usb_console.py`, `.steps` `exec:`). Phase 1 E3 wires this hook.
        self.emit("serial(phase1-TBD)", f"usb_console.py → {cmd}")

    def sysctl_write(self, expr: str) -> None:
        cmd = f"sysctl -w {expr}"
        if self.dry_run:
            self.emit("sysctl(dry-run)", cmd)
            return
        rc, out, err = ssh_quick(self.target, self.is_ipv6, cmd, timeout=10.0)
        if rc != 0:
            raise RuntimeError(f"sysctl failed: {expr!r} rc={rc} err={err[:200]}")
        if self.verbose and out.strip():
            print(out.strip(), flush=True)


SwitchHook = Callable[[HookContext], None]


def _hooks_ufs_ah8() -> tuple[SwitchHook, SwitchHook]:
    def off(ctx: HookContext) -> None:
        ctx.serial("ufs ah8 0")

    def on(ctx: HookContext) -> None:
        ctx.serial("ufs ah8 10")

    return off, on


def _hooks_freq_idle() -> tuple[SwitchHook, SwitchHook]:
    """CPU/thermal governors (Stage 7 probes: freq gov / thermal gov)."""

    def off(ctx: HookContext) -> None:
        ctx.serial("s6 freq gov off")
        ctx.serial("s6 thermal gov off")

    def on(ctx: HookContext) -> None:
        ctx.serial("s6 freq gov on")
        ctx.serial("s6 thermal gov on")

    return off, on


def _hooks_s2idle() -> tuple[SwitchHook, SwitchHook]:
    """System sleep knobs (Hot-Toggle; default off on device — Phase 1 only)."""

    def off(ctx: HookContext) -> None:
        ctx.sysctl_write("kern.opd2515.idle_sleep=0")
        ctx.serial("opd-sleep-en 0")

    def on(ctx: HookContext) -> None:
        ctx.sysctl_write("kern.opd2515.idle_sleep=1")
        ctx.serial("opd-sleep-en 1")

    return off, on


SWITCHES: dict[str, dict[str, Any]] = {
    "ufs_ah8": {
        "label": "UFS Auto-Hibern8 (AHIT timer, PR #89 track)",
        "factory": _hooks_ufs_ah8,
    },
    "freq_idle": {
        "label": "s6 freq + thermal governor (idle DVFS path)",
        "factory": _hooks_freq_idle,
    },
    "s2idle": {
        "label": "Platform sleep sequencer (idle_sleep / opd-sleep-en)",
        "factory": _hooks_s2idle,
    },
}


def _synthetic_ticks(phase: str, duration_s: float, interval_s: int, *, on_phase: bool) -> list[dict[str, Any]]:
    """Dry-run placeholder ticks so summarize_phase output is non-empty."""
    n = max(2, int(duration_s // max(1, interval_s)))
    t0 = time.time()
    base_mw = 1180.0 if not on_phase else 552.0  # mirrors #89 order-of-magnitude for demo only
    ticks: list[dict[str, Any]] = []
    for i in range(n):
        ticks.append(
            {
                "host_ts": t0 + i * interval_s,
                "phase": phase,
                "power": {"est_total_mw": base_mw + (i % 3) * 4.0, "usb_in_mw": 0.0, "bat_sys_mw": base_mw},
                "thermal": {"max_c": 38.0 + (0.2 if on_phase else 0.0)},
                "cpu": {"wfi_pct": 55 if on_phase else 30, "c4_pct": 8 if on_phase else 3, "ss3_pct": 0},
                "gpu": {"mhz": 150, "busy_pct": 2},
                "kernel_task": {"cpu_pct": 4.0, "idlew": 90.0},
                "mem_free_pct": 42.0,
                "smmu_err": 0,
            }
        )
    return ticks


def _pm_idle_checkpoint(ctx: HookContext) -> dict[str, int]:
    if ctx.dry_run:
        return {"mode": 0, "wfi": 1000, "c4": 50, "cl5": 10, "ss3": 0, "ui_skip": 2}
    rc, out, err = ssh_quick(ctx.target, ctx.is_ipv6, "pm idle", timeout=8.0)
    if rc != 0:
        raise RuntimeError(f"pm idle failed: {err[:200]}")
    parsed = parse_pm_idle(out)
    return parsed or {}


def sample_window(
    ctx: HookContext,
    *,
    label: str,
    duration_s: float,
    interval_s: int,
    on_phase: bool,
    out_ticks: Path | None,
) -> dict[str, Any]:
    print(f"[pwr] sample {label!r} duration={duration_s}s interval={interval_s}s", flush=True)
    pm_before = _pm_idle_checkpoint(ctx)

    if ctx.dry_run:
        ticks = _synthetic_ticks(label, duration_s, interval_s, on_phase=on_phase)
        summary = summarize_phase(label, ticks)
        pm_after = dict(pm_before)
        if on_phase:
            pm_after["wfi"] = pm_before.get("wfi", 0) + 40
            pm_after["c4"] = pm_before.get("c4", 0) + 12
        pm_delta = diff_pm_idle(pm_before, pm_after)
        return {
            "label": label,
            "dry_run": True,
            "summary": summary,
            "pm_idle_before": pm_before,
            "pm_idle_after": pm_after,
            "pm_idle_delta": pm_delta,
            "ticks": len(ticks),
        }

    ticks_path = out_ticks or Path(f"/tmp/pwr_ablation_{label}.jsonl")
    collector = StreamCollector(
        ctx.target,
        ctx.is_ipv6,
        interval_s=interval_s,
        top_n=8,
        ticks_path=ticks_path,
        verbose=ctx.verbose,
    )
    collector.set_phase(label)
    collector.start()
    try:
        end = time.time() + duration_s
        while time.time() < end:
            time.sleep(0.25)
    finally:
        collector.stop()
    if collector.error:
        raise RuntimeError(collector.error)
    ticks = collector.ticks
    summary = summarize_phase(label, ticks)
    pm_after = _pm_idle_checkpoint(ctx)
    pm_delta = diff_pm_idle(pm_before, pm_after)
    return {
        "label": label,
        "dry_run": False,
        "summary": summary,
        "pm_idle_before": pm_before,
        "pm_idle_after": pm_after,
        "pm_idle_delta": pm_delta,
        "ticks_path": str(ticks_path),
        "ticks": len(ticks),
    }


def _power_line(summary: dict[str, Any]) -> str:
    est = summary.get("est_total_mw") or {}
    return (
        f"est_total_mw mean={est.get('mean', '-')} max={est.get('max', '-')} mW; "
        f"samples={summary.get('samples', 0)} duration_s={summary.get('duration_s', 0)}"
    )


def _wake_line(pm_delta: dict[str, Any]) -> str:
    if not pm_delta:
        return "pm_idle_delta: (unavailable)"
    return (
        f"pm_idle_delta: wfi=+{pm_delta.get('wfi', 0)} c4=+{pm_delta.get('c4', 0)} "
        f"cl5=+{pm_delta.get('cl5', 0)} ss3=+{pm_delta.get('ss3', 0)} "
        f"ui_skip=+{pm_delta.get('ui_skip', 0)}"
    )


def run_ablation(args: argparse.Namespace) -> int:
    if args.switch not in SWITCHES:
        print(f"unknown switch {args.switch!r}; choose from: {', '.join(sorted(SWITCHES))}", file=sys.stderr)
        return 2

    dry_run = not args.live
    target, is_ipv6 = "", False
    if not dry_run:
        target, is_ipv6 = resolve_ssh_target(args.host, wait_sec=float(args.ssh_wait))
        print(f"[pwr] live ssh target={target} ipv6={is_ipv6}", flush=True)
    elif not args.live:
        print("[pwr] dry-run: hooks only; no SSH sampling (pass --live for Phase 1 tablet)", flush=True)

    ctx = HookContext(
        dry_run=dry_run,
        target=target,
        is_ipv6=is_ipv6,
        verbose=args.verbose,
    )

    assertions_raw = args.assertions_fixture or ""
    if not dry_run:
        assertions_raw = fetch_pmset_assertions(target, is_ipv6, dry_run=False)
    elif args.assertions_fixture is None:
        assertions_raw = ""

    violations = l19_speaker_violations(assertions_raw)
    if violations and not args.skip_l19:
        print("[pwr] REFUSED (L-19): active Speaker audio assertion(s) — stop playback / lock screen idle first:", file=sys.stderr)
        for v in violations:
            print(f"  {v}", file=sys.stderr)
        summary = parse_assertions_summary(assertions_raw)
        if summary.get("coreaudiod_prevent"):
            print(f"  (also coreaudiod_prevent) {summary['coreaudiod_prevent']}", file=sys.stderr)
        return 3

    off_fn, on_fn = SWITCHES[args.switch]["factory"]()
    spec = SWITCHES[args.switch]

    print(f"[pwr] switch={args.switch} ({spec['label']})", flush=True)
    print("[pwr] step 1/4: ensure OFF", flush=True)
    off_fn(ctx)
    baseline = sample_window(
        ctx,
        label=f"{args.switch}_off_baseline",
        duration_s=float(args.duration),
        interval_s=int(args.interval),
        on_phase=False,
        out_ticks=Path(args.ticks_dir) / f"{args.tag}_off.jsonl" if args.ticks_dir else None,
    )

    print("[pwr] step 2/4: apply ON", flush=True)
    on_fn(ctx)
    if args.settle > 0:
        time.sleep(args.settle)

    print("[pwr] step 3/4: ON sample", flush=True)
    treated = sample_window(
        ctx,
        label=f"{args.switch}_on",
        duration_s=float(args.duration),
        interval_s=int(args.interval),
        on_phase=True,
        out_ticks=Path(args.ticks_dir) / f"{args.tag}_on.jsonl" if args.ticks_dir else None,
    )

    print("[pwr] step 4/4: restore OFF", flush=True)
    off_fn(ctx)

    b_sum = baseline["summary"]
    t_sum = treated["summary"]
    print("\n[pwr] === comparison ===", flush=True)
    print(f"  OFF baseline: {_power_line(b_sum)}", flush=True)
    print(f"                {_wake_line(baseline.get('pm_idle_delta') or {})}", flush=True)
    print(f"  ON treated:   {_power_line(t_sum)}", flush=True)
    print(f"                {_wake_line(treated.get('pm_idle_delta') or {})}", flush=True)
    b_mean = (b_sum.get("est_total_mw") or {}).get("mean")
    t_mean = (t_sum.get("est_total_mw") or {}).get("mean")
    if b_mean is not None and t_mean is not None:
        print(f"  delta mean est_total_mw: {round(t_mean - b_mean, 1)} mW (ON − OFF)", flush=True)

    if args.json:
        payload = {
            "switch": args.switch,
            "dry_run": dry_run,
            "duration_s": args.duration,
            "baseline": baseline,
            "treated": treated,
            "hook_journal": ctx.journal,
        }
        print(json.dumps(payload, ensure_ascii=False, indent=2))

    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="PWR-07 single-variable power ablation (L-19 gated).")
    ap.add_argument("switch", choices=sorted(SWITCHES), help="Hot-toggle under test")
    ap.add_argument("duration", type=float, nargs="?", default=60.0, help="Seconds per OFF/ON sample window")
    ap.add_argument("--interval", type=int, default=5, help="daily_workload collector interval (seconds)")
    ap.add_argument("--settle", type=float, default=3.0, help="Seconds after ON before sampling")
    ap.add_argument("--tag", default="pwr07", help="Output tag when --ticks-dir set")
    ap.add_argument("--ticks-dir", type=Path, default=None, help="Directory for JSONL tick logs (live mode)")
    ap.add_argument("--host", default=None, help="SSH host override (live mode)")
    ap.add_argument("--ssh-wait", type=float, default=15.0)
    ap.add_argument(
        "--live",
        action="store_true",
        help="Execute hooks + SSH sampling on tablet (Phase 1 E3; needs lease + en1 SSH)",
    )
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--json", action="store_true", help="Print machine-readable report on stdout")
    ap.add_argument(
        "--assertions-fixture",
        default=None,
        help="Inject pmset assertions text (for L-19 unit checks); empty string skips Speaker hits in dry-run",
    )
    ap.add_argument(
        "--skip-l19",
        action="store_true",
        help="Unsafe: bypass Speaker assertion gate (for fixture testing only)",
    )
    return run_ablation(ap.parse_args())


if __name__ == "__main__":
    raise SystemExit(main())