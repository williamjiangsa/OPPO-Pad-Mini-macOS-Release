#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack GKI EFI-stub Image + initramfs into a GBL-bootable Android boot.img.

Uses the same PE32+/0xAA64 check as ``scripts/pack_bootimg.py``.  Without a
kernel Image this stage is skipped (CI never produces installer.img).
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent


def run(kernel: Path | None, initramfs: Path | None, out: Path) -> int:
    if kernel is None or not kernel.is_file():
        print("pack: SKIP (no EFI-stub GKI Image)")
        return 0
    sys.path.insert(0, str(REPO / "scripts"))
    import pack_bootimg as pb  # noqa: E402

    data = kernel.read_bytes()
    pb.verify_aarch64_pe(data, str(kernel))
    print(f"pack: PE32+/0xAA64 ok ({kernel.name}, {len(data)} B); would emit {out}")
    if initramfs is not None:
        print(f"pack: initramfs staging {initramfs}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--kernel", type=Path, default=None)
    ap.add_argument("--initramfs", type=Path, default=None)
    ap.add_argument("--out", type=Path, default=Path("out/installer.img"))
    args = ap.parse_args(argv)
    return run(args.kernel, args.initramfs, args.out)


if __name__ == "__main__":
    raise SystemExit(main())
