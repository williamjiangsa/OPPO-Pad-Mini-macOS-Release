#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage static userspace (BusyBox, python3.11, ipsw, sgdisk, f2fs-shrink).

Without fetched tarballs this is a no-op.  The initramfs stage still copies
in-tree scripts from ``initramfs/manifest.txt``.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path


def run(src_dir: Path, out: Path) -> int:
    if not src_dir.is_dir():
        print(f"userspace: SKIP (no fetched binaries at {src_dir})")
        return 0
    out.mkdir(parents=True, exist_ok=True)
    print(f"userspace: would unpack {src_dir} -> {out} (not run in CI)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", type=Path, default=Path("work/installer-src"))
    ap.add_argument("--out", type=Path, default=Path("work/installer-rootfs"))
    args = ap.parse_args(argv)
    return run(args.src, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
