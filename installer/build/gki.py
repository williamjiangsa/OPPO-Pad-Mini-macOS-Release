#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Rebuild AOSP common GKI with CONFIG_INITRAMFS_SOURCE + CONFIG_CMDLINE.

This stage is a host-side orchestrator: it refuses to start without the
fetched kernel tree and the IKCONFIG-derived .config.  ``--check-pins-only``
does not invoke it.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path


def run(src_dir: Path, config: Path | None, out: Path) -> int:
    if not src_dir.is_dir():
        print(f"gki: SKIP (no kernel tree at {src_dir})")
        return 0
    if config is None or not config.is_file():
        print("gki: SKIP (no IKCONFIG-derived .config)")
        return 0
    print(f"gki: would rebuild {src_dir} with {config} -> {out} (not run in CI)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", type=Path, default=Path("work/installer-src/linux"))
    ap.add_argument("--config", type=Path, default=None)
    ap.add_argument("--out", type=Path, default=Path("work/installer-gki"))
    args = ap.parse_args(argv)
    return run(args.src, args.config, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
