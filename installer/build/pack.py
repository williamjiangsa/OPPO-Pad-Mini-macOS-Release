#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pack the EFI-stub GKI Image into a GBL-bootable Android boot.img.

The initramfs is already *inside* the Image (CONFIG_INITRAMFS_SOURCE), so the
ramdisk slot of the boot header is intentionally left empty: we must not depend
on GBL handing the kernel an initrd.  What ships is therefore a boot image whose
kernel slot is a PE32+/machine-0xAA64 EFI application -- exactly the shape
``scripts/pack_bootimg.py:verify_aarch64_pe`` enforces for UniXNU.efi, which is
what makes ``fastboot boot installer.img`` work.

Offsets mirror the values the board port already uses for its own boot image so
GBL lays the payload out identically.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent.parent
PAGE = 4096

# Matches the board's existing boot image geometry (scripts/pack_bootimg.py).
DEFAULT_BASE = 0x80000000
DEFAULT_KERNEL_OFFSET = 0x00008000
DEFAULT_RAMDISK_OFFSET = 0x01000000
DEFAULT_TAGS_OFFSET = 0x00000100

# Gate D accepts 100..256 MiB (scripts/preflight_audit.py).
MIN_IMAGE = 100 * 1024 * 1024
MAX_IMAGE = 256 * 1024 * 1024


def _pad(data: bytes, align: int = PAGE) -> bytes:
    rem = len(data) % align
    return data if rem == 0 else data + b"\0" * (align - rem)


def build_bootimg(
    kernel: Path,
    out: Path,
    *,
    cmdline: str = "",
    base: int = DEFAULT_BASE,
    kernel_offset: int = DEFAULT_KERNEL_OFFSET,
    ramdisk_offset: int = DEFAULT_RAMDISK_OFFSET,
    tags_offset: int = DEFAULT_TAGS_OFFSET,
) -> dict[str, object]:
    sys.path.insert(0, str(REPO / "scripts"))
    import pack_bootimg as pb  # noqa: E402

    data = kernel.read_bytes()
    pb.verify_aarch64_pe(data, str(kernel))

    # Android boot header v0, empty ramdisk slot (initramfs is inside the kernel).
    digest = hashlib.sha1()
    digest.update(struct.pack("<I", len(data)))
    digest.update(data)
    digest.update(struct.pack("<I", 0))
    image_id = digest.digest() + b"\0" * 12

    cmdline_bytes = cmdline.encode("ascii")[:511]
    header = struct.pack(
        "<8s10I16s512s32s1024s",
        b"ANDROID!",
        len(data),
        base + kernel_offset,
        0,
        base + ramdisk_offset,
        0,
        0,
        base + tags_offset,
        PAGE,
        0,
        0,
        b"\0" * 16,
        cmdline_bytes + b"\0" * (512 - len(cmdline_bytes)),
        image_id,
        b"\0" * 1024,
    )

    out.parent.mkdir(parents=True, exist_ok=True)
    blob = _pad(header) + _pad(data)
    out.write_bytes(blob)

    info = {
        "image": str(out),
        "bytes": len(blob),
        "mib": round(len(blob) / 1048576, 2),
        "kernel_bytes": len(data),
        "kernel_sha256": hashlib.sha256(data).hexdigest(),
        "image_sha256": hashlib.sha256(blob).hexdigest(),
        "ramdisk_bytes": 0,
        "cmdline": cmdline,
        "gate_d_window_ok": MIN_IMAGE <= len(blob) <= MAX_IMAGE,
    }
    return info


def run(kernel: Path | None, initramfs: Path | None, out: Path, *, cmdline: str = "") -> int:
    if kernel is None or not kernel.is_file():
        print("pack: SKIP (no EFI-stub GKI Image)")
        return 0
    if initramfs is not None:
        print(f"pack: note: initramfs is embedded in the kernel; {initramfs} is informational")

    info = build_bootimg(kernel, out, cmdline=cmdline)
    print(f"pack: wrote {info['image']} ({info['bytes']} B = {info['mib']} MiB)")
    print(f"pack: kernel sha256 {info['kernel_sha256']}")
    print(f"pack: image  sha256 {info['image_sha256']}")

    sidecar = out.with_suffix(out.suffix + ".json")
    sidecar.write_text(json.dumps(info, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    (out.parent / (out.name + ".sha256")).write_text(
        f"{info['image_sha256']}  {out.name}\n", encoding="utf-8"
    )

    if not info["gate_d_window_ok"]:
        print(
            f"ERROR: image {info['mib']} MiB outside the 100..256 MiB GBL window",
            file=sys.stderr,
        )
        return 1
    print("pack: Gate D size window OK (100..256 MiB)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--kernel", type=Path, default=None)
    ap.add_argument("--initramfs", type=Path, default=None)
    ap.add_argument("--out", type=Path, default=Path("out/installer.img"))
    ap.add_argument("--cmdline", default="", help="boot-header cmdline (CONFIG_CMDLINE already applies)")
    args = ap.parse_args(argv)
    return run(args.kernel, args.initramfs, args.out, cmdline=args.cmdline)


if __name__ == "__main__":
    raise SystemExit(main())
