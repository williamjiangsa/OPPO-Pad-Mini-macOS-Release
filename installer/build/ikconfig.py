#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract IKCONFIG from a GKI Image (IKCFG_ST magic) for rebuild.

Without a local ``boot_a`` Image this stage is a documented no-op: the
rebuild needs the device's own kernelrelease/.config and those are never
committed.  ``--check-pins-only`` does not run this stage.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

IKCFG_MAGIC = b"IKCFG_ST"


def extract_ikconfig(image: Path) -> bytes | None:
    data = image.read_bytes()
    start = data.find(IKCFG_MAGIC)
    if start < 0:
        return None
    # The blob after the magic is a gzip stream in stock GKI Images.
    return data[start + len(IKCFG_MAGIC) :]


def run(image: Path | None, out_dir: Path) -> int:
    if image is None or not image.is_file():
        print("ikconfig: SKIP (no boot Image; pass --boot-image after extracting boot_a)")
        return 0
    blob = extract_ikconfig(image)
    if blob is None:
        print(f"ERROR: {image} has no IKCFG_ST segment", file=sys.stderr)
        return 1
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "ikconfig.gz").write_bytes(blob)
    print(f"ikconfig: wrote {out_dir / 'ikconfig.gz'} ({len(blob)} B)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--boot-image", type=Path, default=None)
    ap.add_argument("--out", type=Path, default=Path("work/installer-ikconfig"))
    args = ap.parse_args(argv)
    return run(args.boot_image, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
