#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""OPD2515 installer.img host builder.

Six stages, in order:

    fetch → ikconfig → gki → userspace → initramfs → pack

``--check-pins-only`` parses the source pin file, verifies the initramfs
manifest (in-repo sources exist, ``/opt/scripts/`` matches backend helpers),
and exits 0.  It does **not** fetch tarballs and therefore accepts
all-zero placeholder pins — those are refused only by ``fetch_sources``
unless ``--allow-placeholder-pins`` is set.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent

STAGES = ("fetch", "ikconfig", "gki", "userspace", "initramfs", "pack")


def _import_stage(name: str):
    sys.path.insert(0, str(HERE))
    return __import__(name)


def check_pins_only(pins: Path, manifest: Path) -> int:
    pinslib = _import_stage("pinslib")
    initramfs = _import_stage("initramfs")
    try:
        parsed = pinslib.read_pins(pins)
    except (OSError, ValueError) as err:
        print(f"ERROR: pins: {err}", file=sys.stderr)
        return 1
    placeholders = [
        name
        for name, variants in parsed.items()
        if any(pinslib.is_placeholder_digest(d) for d, _ in variants)
    ]
    try:
        initramfs.check_manifest(REPO, manifest)
    except (OSError, ValueError, FileNotFoundError) as err:
        print(f"ERROR: initramfs: {err}", file=sys.stderr)
        return 1
    print(f"check-pins-only: {pins.name} ok ({len(parsed)} name(s))")
    if placeholders:
        print(
            "check-pins-only: placeholder pin(s) present (fetch will refuse "
            f"without --allow-placeholder-pins): {', '.join(placeholders)}"
        )
    print("check-pins-only: initramfs manifest ok")
    return 0


def run_stage(name: str, argv: list[str]) -> int:
    if name not in STAGES:
        print(f"ERROR: unknown stage {name!r}; expected one of {STAGES}", file=sys.stderr)
        return 2
    mod = _import_stage(name if name != "fetch" else "fetch_sources")
    return int(mod.main(argv))


def run_all(args: argparse.Namespace) -> int:
    fetch = _import_stage("fetch_sources")
    rc = fetch.main(
        [
            "--pins",
            str(args.pins),
            "--dest",
            str(args.work / "src"),
            *(["--allow-placeholder-pins"] if args.allow_placeholder_pins else []),
        ]
    )
    if rc != 0:
        return rc
    ik = _import_stage("ikconfig")
    rc = ik.main(["--out", str(args.work / "ikconfig")])
    if rc != 0:
        return rc
    gki = _import_stage("gki")
    rc = gki.main(
        [
            "--src",
            str(args.work / "src" / "linux"),
            "--out",
            str(args.work / "gki"),
        ]
    )
    if rc != 0:
        return rc
    us = _import_stage("userspace")
    rc = us.main(["--src", str(args.work / "src"), "--out", str(args.work / "rootfs")])
    if rc != 0:
        return rc
    ir = _import_stage("initramfs")
    rc = ir.main(["--manifest", str(args.manifest), "--out", str(args.work / "initramfs")])
    if rc != 0:
        return rc
    pack = _import_stage("pack")
    return pack.main(["--out", str(args.out)])


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        prog="installer-build",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument(
        "--check-pins-only",
        action="store_true",
        help="parse pins + initramfs manifest and exit (placeholders allowed)",
    )
    ap.add_argument(
        "--stage",
        choices=STAGES,
        help="run a single stage (default: all six in order)",
    )
    ap.add_argument(
        "--allow-placeholder-pins",
        action="store_true",
        help="let the fetch stage skip all-zero pin slots",
    )
    ap.add_argument("--pins", type=Path, default=REPO / "installer/pins/sources.pins")
    ap.add_argument(
        "--manifest",
        type=Path,
        default=HERE / "initramfs" / "manifest.txt",
    )
    ap.add_argument("--work", type=Path, default=REPO / "work/installer-build")
    ap.add_argument("--out", type=Path, default=REPO / "out/installer.img")
    ap.add_argument("stage_args", nargs=argparse.REMAINDER, help=argparse.SUPPRESS)
    return ap


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.check_pins_only:
        return check_pins_only(args.pins, args.manifest)
    if args.stage:
        extra = list(args.stage_args)
        if extra and extra[0] == "--":
            extra = extra[1:]
        if args.stage == "fetch" and args.allow_placeholder_pins:
            extra = ["--allow-placeholder-pins", *extra]
        return run_stage(args.stage, extra)
    return run_all(args)


if __name__ == "__main__":
    raise SystemExit(main())
