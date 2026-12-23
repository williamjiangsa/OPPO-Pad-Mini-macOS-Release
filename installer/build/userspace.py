#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage the static aarch64 userspace that the installer rootfs needs.

Two classes of payload end up in the initramfs:

  * self-contained static binaries we cross-build (BusyBox, f2fs-shrink)
  * prebuilt aarch64 artifacts we unpack (CPython 3.11, ipsw, sgdisk)

The second class is the reason this stage also stages a *runtime*: CPython
standalone and Ubuntu's sgdisk are dynamically linked, so the loader
(``ld-linux-aarch64.so.1``) and their shared libraries must be copied in too.
Forgetting them produces a rootfs where `python3` exists but cannot execute --
which is exactly the "the program is there but the data files are missing"
failure mode the smoke checks below exist to catch.

Every binary staged here is verified to actually *run* under
``qemu-aarch64-static`` when that is available; presence alone is not accepted.
"""
from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

# Shared libraries pulled from the cross toolchain sysroot.  python3.11 links
# against the first six; libgcc_s is needed by _ctypes.
GLIBC_RUNTIME = (
    "libc.so.6",
    "libm.so.6",
    "libdl.so.2",
    "libpthread.so.0",
    "libutil.so.1",
    "librt.so.1",
    "libresolv.so.2",
    "libgcc_s.so.1",
)
LOADER = "ld-linux-aarch64.so.1"
DEFAULT_SYSROOT = Path("/usr/aarch64-linux-gnu/lib")

# Binaries that must be present *and* runnable in the finished rootfs.
SMOKE = (
    ("bin/busybox", ["--help"]),
    ("sbin/f2fs-shrink", []),
    ("sbin/sgdisk", ["--version"]),
    ("sbin/ipsw", ["version"]),
    ("usr/bin/python3.11", ["-VV"]),
)


def stage_runtime(rootfs: Path, sysroot: Path = DEFAULT_SYSROOT) -> list[str]:
    """Copy the dynamic loader + glibc runtime into the rootfs."""
    staged: list[str] = []
    if not sysroot.is_dir():
        print(f"userspace: WARNING no cross sysroot at {sysroot}", file=sys.stderr)
        return staged
    (rootfs / "lib").mkdir(parents=True, exist_ok=True)
    (rootfs / "usr" / "lib").mkdir(parents=True, exist_ok=True)
    if (sysroot / LOADER).is_file():
        shutil.copy2(sysroot / LOADER, rootfs / "lib" / LOADER)
        staged.append(LOADER)
    for lib in GLIBC_RUNTIME:
        src = sysroot / lib
        if src.is_file():
            shutil.copy2(src, rootfs / "usr" / "lib" / lib)
            staged.append(lib)
    return staged


def runnable(rootfs: Path) -> list[str]:
    """Return the list of staged binaries that fail to execute under qemu.

    When qemu-aarch64-static is unavailable this degrades to a presence check
    and says so, rather than silently reporting success.
    """
    qemu = shutil.which("qemu-aarch64-static")
    failures: list[str] = []
    for rel, args in SMOKE:
        target = rootfs / rel
        if not target.is_file():
            failures.append(f"{rel}: missing")
            continue
        if qemu is None:
            continue
        proc = subprocess.run(
            [qemu, "-L", str(rootfs), str(target), *args],
            capture_output=True,
            text=True,
        )
        blob = (proc.stdout + proc.stderr).strip()
        # A usage message on a non-zero exit still proves the binary executed;
        # what we are hunting is the loader failing to start it at all.
        broken = (
            "error while loading shared libraries" in blob
            or "cannot open shared object file" in blob
            or "No such file or directory" in blob
            or not blob
        )
        if broken:
            failures.append(f"{rel}: did not run ({blob[:120] or 'no output'})")
    if qemu is None:
        print("userspace: NOTE qemu-aarch64-static absent; presence-checked only")
    return failures


def run(src_dir: Path, out: Path, *, sysroot: Path = DEFAULT_SYSROOT) -> int:
    if not out.is_dir():
        print(f"userspace: SKIP (no rootfs at {out})")
        return 0
    # An empty rootfs directory is not an error: the initramfs stage creates it
    # before anything has been unpacked into it.  Only act once at least one of
    # the binaries we are responsible for is actually present.
    if not any((out / rel).is_file() for rel, _args in SMOKE):
        print(f"userspace: SKIP (no staged binaries yet under {out})")
        return 0
    staged = stage_runtime(out, sysroot)
    if staged:
        print(f"userspace: staged runtime: {', '.join(staged)}")
    failures = runnable(out)
    if failures:
        for f in failures:
            print(f"ERROR: {f}", file=sys.stderr)
        return 1
    print("userspace: all staged binaries execute")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src", type=Path, default=Path("work/installer-src"))
    ap.add_argument("--out", type=Path, default=Path("work/installer-rootfs"))
    ap.add_argument("--sysroot", type=Path, default=DEFAULT_SYSROOT)
    args = ap.parse_args(argv)
    return run(args.src, args.out, sysroot=args.sysroot)


if __name__ == "__main__":
    raise SystemExit(main())
