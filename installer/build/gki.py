#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Rebuild AOSP common GKI as an EFI-stub Image with an embedded initramfs.

Why this stage exists
---------------------
GBL (the device bootloader) only loads a PE32+/machine-0xAA64 EFI application,
and we cannot rely on it handing the kernel an initrd.  A stock GKI Image is
neither EFI-stub nor self-contained, so we rebuild the *same KMI* from source
with three additions (see fragments/installer.config.fragment):

    CONFIG_EFI_STUB        -> Image becomes a PE32+ EFI application
    CONFIG_INITRAMFS_SOURCE-> rootfs is baked into the Image
    CONFIG_CMDLINE         -> sidesteps the 511-byte boot-header cmdline cap

The KMI is pinned by the device: ``android16-6.12`` (see
docs/UNLOCK_AND_ROOT_GUIDE.md, which loads an ``android16-6.12`` KernelSU LKM).
Rebuilding the matching branch is what keeps the stock vendor ``.ko`` set
loadable at runtime.

The build is a plain cross ``make`` (no Bazel/kleaf): gki_defconfig plus our
fragment, which is enough for a bring-up installer image.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

DEFAULT_CROSS = "aarch64-linux-gnu-"
FRAGMENT = Path(__file__).with_name("fragments") / "installer.config.fragment"
CMDLINE_FILE = Path(__file__).with_name("fragments") / "cmdline.txt"


def _quote_config(value: str) -> str:
    """Render a kernel Kconfig string value (always double-quoted)."""
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def render_fragment(
    fragment: Path, *, initramfs_source: str, cmdline: str
) -> str:
    """Return the fragment text with the two build-time placeholders filled.

    ``CONFIG_INITRAMFS_SOURCE`` and ``CONFIG_CMDLINE`` are intentionally left
    empty in the tracked fragment so the file stays a pure, reviewable config
    and the volatile paths live here.
    """
    out: list[str] = []
    for line in fragment.read_text(encoding="utf-8").splitlines():
        if line.startswith("CONFIG_INITRAMFS_SOURCE="):
            out.append("CONFIG_INITRAMFS_SOURCE=" + _quote_config(initramfs_source))
        elif line.startswith("CONFIG_CMDLINE="):
            out.append("CONFIG_CMDLINE=" + _quote_config(cmdline))
        else:
            out.append(line)
    return "\n".join(out) + "\n"


def _run(cmd: list[str], cwd: Path, env: dict[str, str]) -> None:
    print("gki: $ " + " ".join(cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, env=env, check=True)


def run(
    src_dir: Path,
    config: Path | None,
    out: Path,
    *,
    initramfs_dir: Path | None = None,
    cross: str = DEFAULT_CROSS,
    jobs: int | None = None,
    defconfig: str = "gki_defconfig",
) -> int:
    if not src_dir.is_dir():
        print(f"gki: SKIP (no kernel tree at {src_dir})")
        return 0
    if not (src_dir / "Makefile").is_file():
        print(f"ERROR: {src_dir} is not a kernel tree (no Makefile)", file=sys.stderr)
        return 1
    if not shutil.which(cross + "gcc"):
        print(f"ERROR: cross compiler {cross}gcc not found in PATH", file=sys.stderr)
        return 1

    out.mkdir(parents=True, exist_ok=True)
    jobs = jobs or (os.cpu_count() or 4)
    env = dict(os.environ, ARCH="arm64", CROSS_COMPILE=cross, LLVM="", LLVM_IAS="")
    make = ["make", f"-j{jobs}", f"O={out.resolve()}", "ARCH=arm64", f"CROSS_COMPILE={cross}"]

    # 1. base defconfig (or the IKCONFIG-derived .config from the device)
    if config is not None and config.is_file():
        print(f"gki: seeding .config from {config}")
        shutil.copyfile(config, out / ".config")
        _run(make + ["olddefconfig"], src_dir, env)
    else:
        print(f"gki: seeding .config from {defconfig} (no IKCONFIG supplied)")
        _run(make + [defconfig], src_dir, env)

    # 2. merge our installer fragment
    initramfs_source = str(initramfs_dir.resolve()) if initramfs_dir else ""
    cmdline = CMDLINE_FILE.read_text(encoding="utf-8").strip() if CMDLINE_FILE.is_file() else ""
    rendered = out / "installer.fragment"
    rendered.write_text(
        render_fragment(FRAGMENT, initramfs_source=initramfs_source, cmdline=cmdline),
        encoding="utf-8",
    )
    merge = src_dir / "scripts" / "kconfig" / "merge_config.sh"
    _run(
        [
            str(merge),
            "-m",
            "-O",
            str(out.resolve()),
            str((out / ".config").resolve()),
            str(rendered.resolve()),
        ],
        src_dir,
        env,
    )
    _run(make + ["olddefconfig"], src_dir, env)

    # 3. verify the three decisive options actually survived olddefconfig
    final = (out / ".config").read_text(encoding="utf-8")
    missing = [k for k in ("CONFIG_EFI_STUB=y", "CONFIG_BLK_DEV_INITRD=y") if k not in final]
    if missing:
        print(f"ERROR: config lost required options: {missing}", file=sys.stderr)
        return 1

    # 4. build the Image
    _run(make + ["Image"], src_dir, env)
    image = out / "arch" / "arm64" / "boot" / "Image"
    if not image.is_file():
        print(f"ERROR: build produced no Image at {image}", file=sys.stderr)
        return 1
    print(f"gki: built {image} ({image.stat().st_size} B)")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", type=Path, default=Path("work/installer-src/linux"))
    ap.add_argument("--config", type=Path, default=None)
    ap.add_argument("--out", type=Path, default=Path("work/installer-gki"))
    ap.add_argument("--initramfs", type=Path, default=None, help="rootfs dir to embed")
    ap.add_argument("--cross", default=DEFAULT_CROSS)
    ap.add_argument("--jobs", type=int, default=None)
    args = ap.parse_args(argv)
    return run(
        args.src,
        args.config,
        args.out,
        initramfs_dir=args.initramfs,
        cross=args.cross,
        jobs=args.jobs,
    )


if __name__ == "__main__":
    raise SystemExit(main())
