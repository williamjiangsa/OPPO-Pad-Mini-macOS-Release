#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Assemble the installer initramfs from ``initramfs/manifest.txt``.

Each line is ``<dest-in-initramfs> <TAB or spaces> <repo-relative-source>``.
Sources ending with ``/`` are directories (copied recursively).  Destinations
under ``/opt/scripts/`` must match the helper scripts the backend actually
imports or execs.
"""
from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
DEFAULT_MANIFEST = HERE / "initramfs" / "manifest.txt"

# Helpers the backend steps import or subprocess (must stay in sync).
REQUIRED_OPT_SCRIPTS = (
    "build_shngroot.py",
    "firmware_pins.py",
    "prepare_esp_upgrade.py",
    "patch_bootimg_args.py",
    "extract_esp_kit.py",
    "pack_sensors_registry.py",
)


def parse_manifest(path: Path) -> list[tuple[str, str]]:
    rows: list[tuple[str, str]] = []
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) != 2:
            raise ValueError(f"{path.name}:{lineno}: expected <dest> <src>")
        dest, src = parts
        rows.append((dest, src))
    if not rows:
        raise ValueError(f"{path.name}: empty manifest")
    return rows


def opt_scripts(rows: list[tuple[str, str]]) -> set[str]:
    names: set[str] = set()
    for dest, _src in rows:
        prefix = "/opt/scripts/"
        if dest.startswith(prefix) and not dest.endswith("/"):
            names.add(dest[len(prefix) :])
    return names


def check_manifest(repo: Path, manifest: Path) -> list[tuple[str, str]]:
    rows = parse_manifest(manifest)
    missing: list[str] = []
    for _dest, src in rows:
        p = repo / src
        if not p.exists():
            missing.append(src)
    if missing:
        raise FileNotFoundError("manifest sources missing: " + ", ".join(missing))
    names = opt_scripts(rows)
    absent = [n for n in REQUIRED_OPT_SCRIPTS if n not in names]
    if absent:
        raise ValueError(
            "/opt/scripts/ is missing backend helpers: " + ", ".join(absent)
        )
    return rows


def assemble(repo: Path, manifest: Path, dest_root: Path) -> int:
    rows = check_manifest(repo, manifest)
    dest_root.mkdir(parents=True, exist_ok=True)
    for dest, src in rows:
        src_p = repo / src
        dest_p = dest_root / dest.lstrip("/")
        if src.endswith("/") or src_p.is_dir():
            if dest_p.exists():
                shutil.rmtree(dest_p)
            shutil.copytree(src_p, dest_p, dirs_exist_ok=True)
        else:
            dest_p.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src_p, dest_p)
    print(f"initramfs: staged {len(rows)} entries under {dest_root}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    ap.add_argument("--out", type=Path, default=Path("work/installer-initramfs"))
    ap.add_argument("--check-only", action="store_true")
    args = ap.parse_args(argv)
    try:
        if args.check_only:
            check_manifest(REPO, args.manifest)
            print("initramfs: manifest ok")
            return 0
        return assemble(REPO, args.manifest, args.out)
    except (OSError, ValueError) as err:
        print(f"ERROR: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
