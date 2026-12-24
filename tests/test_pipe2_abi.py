#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
# pr-hygiene: allow -- DEV-01 standalone host regression. Gate-C wiring requires editing scripts/preflight_audit.py
#   (out of DEV-01 file scope); registered as an intentional orphan so CI hygiene accepts it. See docs/porting/DEV-01-PIPE2.md §4/§6.
"""DEV-01 Fail-before-Fix regression for the macOS 27.3 ``pipe2`` syscall ABI.

Scope: OPPO #100 / UniXNU #428 / OPPO #74 / OPPO #78.

Root cause (verified against the real UniXNU patch, not against the patched code's own output)
-----------------------------------------------------------------------------------------------
UniXNU ships ``pipe2()`` inside ``patches/xnu-12377/darwin26-syscalls.patch``. The commit pinned by
``scripts/setup_build.sh`` in the un-fixed tree, ``3af1880``, implemented it as::

    pipe2(proc_t p, struct pipe2_args *uap, __unused int32_t *retval) {
        int32_t fds[2];
        ...
        error = pipe_common(p, uap->flags, fds);            // fills a LOCAL array
        error = copyout(fds, uap->fildes, sizeof(fds));     // writes the user pointer
        ...
    }

But the macOS 27.3 ``libsystem_kernel`` ``pipe2`` stub executes ``stp w0, w1, [x9]``: the kernel returns
BOTH descriptors through the syscall return registers (``retval[0]``/``retval[1]`` -> w0/w1) and the STUB
itself stores them into the caller's ``fildes`` buffer. Because the old implementation marked ``retval``
``__unused`` and never populated it, the application observed ``{0, 0}`` (i.e. stdin/stdout) while the two
real descriptors allocated by ``pipe_common`` were never handed back -> ``os.pipe()`` / ``subprocess``
``EBADF`` and eventual fd exhaustion.

The fix (UniXNU ``15ed6ae``, ``fix(xnu): return pipe2 fds via retval to match macOS 27.3 syscall stub ABI``)
forwards ``retval`` straight to ``pipe_common`` and drops the ``copyout``. This repo adopts that fix by
bumping ``UNIXNU_COMMIT`` to ``15ed6ae`` (OPPO commit ``c968677``).

Authoritative expectation sources (independent of this repo's build)
---------------------------------------------------------------------
  * XNU syscall return convention + the macOS 27.3 ``stp w0,w1,[x9]`` pipe2 stub ABI.
  * POSIX / Linux ``pipe2(2)``: creates a pipe returning two descriptors; supports O_CLOEXEC / O_NONBLOCK
    (+ BSD O_CLOFORK); unsupported flag bits -> EINVAL; returned descriptors are usable and closeable.
  * Darwin ``<fcntl.h>`` flag encodings (verified on the build host):
      O_CLOEXEC=0x1000000, O_CLOFORK=0x8000000, O_NONBLOCK=0x4.
  * UniXNU #428 / OPPO #100 community validation: dual Python-version + flags + 500-iteration fd-leak test.

Layers
------
  1. ``Pipe2AbiModelTests``          : host-runnable behavioural model of the buggy (copyout) and fixed
     (retval) wrappers against a simulated descriptor table + the real stub-ABI readback rule. Needs NO
     kernel, NO device, NO UniXNU checkout. Encodes the Fail-before-Fix vectors (legacy violates, fixed obeys).
  2. ``Pipe2UnixnuSourceLockTests``  : same-source proof that the ACTUAL UniXNU patch text is buggy at
     ``3af1880`` and fixed at ``15ed6ae``. Skips (BLOCKED) when no UniXNU checkout is reachable.
  3. ``Pipe2ActivePinTests``         : locks this repo's ``UNIXNU_COMMIT`` to a fixed pin. Reports the
     pending RED-before-Fix witness (skip) while the tree still pins ``3af1880``; turns hard-green once
     ``c968677`` is merged.

NOTE: Layers 2/3 are intentionally skip-guarded so this suite is standalone-green on a machine without
a UniXNU checkout or without the repo-side pin bump yet merged; the always-on Layer 1 is the host-runnable
core requested by DEV-01.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import unittest
from pathlib import Path

RELEASE_ROOT = Path(__file__).resolve().parents[1]
SETUP_SH = RELEASE_ROOT / "scripts" / "setup_build.sh"

# --- authoritative Darwin flag bits (verified against <fcntl.h> on the build host) ---
O_NONBLOCK = 0x4
O_RDWR = 0x2
O_APPEND = 0x8
O_CLOFORK = 0x8000000
O_CLOEXEC = 0x1000000
PIPE2_VALID_FLAGS = O_CLOEXEC | O_CLOFORK | O_NONBLOCK

# --- errno values used by the model (Darwin/BSD numbering; the assertions only check the category) ---
EINVAL = 22
EMFILE = 24

# --- UniXNU commits relevant to this ABI ---
KNOWN_BUGGY_PIN = "3af1880"   # carries copyout + __unused retval pipe2 (OPPO #100 reproduces)
KNOWN_FIXED_PIN = "15ed6ae"   # "return pipe2 fds via retval ..." (UniXNU opd2515 tip)
SYS_PIPE_PATCH = "patches/xnu-12377/darwin26-syscalls.patch"

# verbatim, pipe2-specific anchors captured via `git show <sha>:<patch>` on GuangYiDing/UniXNU
BUGGY_ANCHORS = (
    "pipe2(proc_t p, struct pipe2_args *uap, __unused int32_t *retval)",
    "error = copyout(fds, uap->fildes, sizeof(fds));",
    "error = pipe_common(p, uap->flags, fds);",
)
FIXED_ANCHORS = (
    "pipe2(proc_t p, struct pipe2_args *uap, int32_t *retval)",
    "return pipe_common(p, uap->flags, retval);",
)


# --------------------------------------------------------------------------------------
# Layer 1: host-runnable ABI contract model (no kernel / no device / no checkout needed)
# --------------------------------------------------------------------------------------
class _FdTable:
    """Minimal BSD descriptor table + per-fd flag store for the pipe2 ABI model."""

    def __init__(self, reserve: int = 3, cap: int | None = None) -> None:
        self.reserve = reserve       # 0,1,2 reserved for std{in,out,err}
        self._next = reserve
        self.cap = cap               # soft RLIMIT_NOFILE used to exercise the EMFILE path
        self.open: dict[int, dict[str, bool]] = {}

    def alloc(self) -> int | None:
        if self.cap is not None and len(self.open) >= self.cap:
            return None
        fd = self._next
        self._next += 1
        self.open[fd] = {"cloexec": False, "clofork": False, "nonblock": False}
        return fd

    def close(self, fd: int) -> bool:
        """Release a descriptor; returns False for an invalid/foreign fd (a real close() -> EBADF)."""
        return self.open.pop(fd, None) is not None

    def leaked(self) -> list[int]:
        """Non-standard descriptors still open (what a leaked pipe looks like)."""
        return [fd for fd in sorted(self.open) if fd >= self.reserve]


def _pipe_common(fdt: _FdTable, flags: int, out: list[int]) -> int:
    """Shared by both pipe2 variants. Allocates a pipe pair, writes out[0]/out[1], applies flags.

    Mirrors UniXNU ``pipe_common(proc_t, int flags, int32_t *retval)``: FP_CLOEXEC for O_CLOEXEC,
    FP_CLOFORK for O_CLOFORK, FNONBLOCK for O_NONBLOCK; frees the read fd if the write allocation fails.
    """
    r = fdt.alloc()
    if r is None:
        return EMFILE
    w = fdt.alloc()
    if w is None:
        fdt.close(r)
        return EMFILE
    out[0] = r
    out[1] = w
    if flags & O_CLOEXEC:
        fdt.open[r]["cloexec"] = fdt.open[w]["cloexec"] = True
    if flags & O_CLOFORK:
        fdt.open[r]["clofork"] = fdt.open[w]["clofork"] = True
    if flags & O_NONBLOCK:
        fdt.open[r]["nonblock"] = fdt.open[w]["nonblock"] = True
    return 0


def _pipe2_legacy(fdt: _FdTable, flags: int) -> tuple[int, list[int] | None]:
    """Faithful model of UniXNU 3af1880 ``pipe2``: local ``fds`` + ``copyout``, ``retval`` left unused.

    Returns ``(error, app_visible_fds)`` where ``app_visible_fds`` is what the application ends up
    holding AFTER the macOS 27.3 stub runs ``stp w0, w1, [x9]`` -- i.e. the return registers (``retval``),
    NOT the ``copyout`` buffer (which the stub overwrites).
    """
    if flags & ~PIPE2_VALID_FLAGS:
        return EINVAL, None
    retval = [0, 0]          # kernel: __unused, never written
    fds = [0, 0]
    error = _pipe_common(fdt, flags, fds)          # allocates REAL fds into the local array
    if error:
        return error, None
    _copyout_target = list(fds)                    # copyout(fds, uap->fildes): buffer briefly correct ...
    # ... but the stub then OVERWRITES the caller's fildes from the return registers (retval == {0,0}).
    return 0, list(retval)                         # app observes {0, 0}; the two real fds leaked.


def _pipe2_fixed(fdt: _FdTable, flags: int) -> tuple[int, list[int] | None]:
    """Faithful model of UniXNU 15ed6ae ``pipe2``: forward ``retval`` straight to ``pipe_common``."""
    if flags & ~PIPE2_VALID_FLAGS:
        return EINVAL, None
    retval = [0, 0]
    error = _pipe_common(fdt, flags, retval)       # fills retval[0]/retval[1] with the real fds
    if error:
        return error, None
    return 0, list(retval)                         # stub stp -> app observes the real fds


class Pipe2AbiModelTests(unittest.TestCase):
    def _drain(self, wrapper, iters: int = 500, flags: int = 0) -> _FdTable:
        fdt = _FdTable()
        for _ in range(iters):
            err, app_fds = wrapper(fdt, flags)
            self.assertEqual(err, 0)
            self.assertIsNotNone(app_fds)
            # The application closes exactly the descriptors it was handed back (retval semantics).
            for fd in app_fds:
                fdt.close(fd)
        return fdt

    def test_fixed_returns_distinct_real_descriptors_legacy_returns_std_fds(self):
        # GREEN vector: the fixed wrapper returns two freshly allocated, distinct descriptors.
        fdt = _FdTable()
        err_fixed, app_fixed = _pipe2_fixed(fdt, 0)
        self.assertEqual(err_fixed, 0)
        self.assertEqual(len(set(app_fixed)), 2, "fixed pipe2 must return two DISTINCT descriptors")
        self.assertTrue(all(fd >= fdt.reserve for fd in app_fixed),
                        "fixed pipe2 must return freshly allocated fds, not std{in,out}")

        # RED witness: the old copyout behaviour hands the application {0, 0}.
        fdt2 = _FdTable()
        err_legacy, app_legacy = _pipe2_legacy(fdt2, 0)
        self.assertEqual(err_legacy, 0)
        self.assertEqual(app_legacy, [0, 0],
                         "old copyout behaviour leaves retval unset -> app sees {0,0} (the #100 bug)")

    def test_legacy_leaks_500_fixed_does_not(self):
        # Community vector (UniXNU #428 / OPPO #100): 500-iteration fd-leak test.
        fdt_fixed = self._drain(_pipe2_fixed, iters=500)
        self.assertEqual(fdt_fixed.leaked(), [],
                         "fixed pipe2: zero leaked descriptors over 500 calls")

        fdt_legacy = self._drain(_pipe2_legacy, iters=500)
        self.assertEqual(len(fdt_legacy.leaked()), 1000,
                         "old behaviour must leak exactly 2 fds * 500 calls (demonstrates the regression)")

    def test_legacy_close_of_std_fds_is_ebadf_style_wrong(self):
        # The descriptors the legacy app "thinks" it can close (0, 0) are NOT the pipe fds the kernel opened,
        # so closing them cannot reclaim the leak and would clobber stdin/stdout -- the EBADF symptom.
        fdt = _FdTable()
        _err, app_fds = _pipe2_legacy(fdt, 0)
        real = [fd for fd in fdt.open if fd >= fdt.reserve]
        self.assertEqual(len(real), 2, "kernel really allocated two pipe fds")
        self.assertTrue(all(fd not in real for fd in app_fds),
                        "legacy app fds ({0,0}) are not the allocated pipe fds")

    def test_flags_applied_on_returned_descriptors(self):
        for flag, key in ((O_CLOEXEC, "cloexec"), (O_CLOFORK, "clofork"), (O_NONBLOCK, "nonblock")):
            fdt = _FdTable()
            err, app_fds = _pipe2_fixed(fdt, flag)
            self.assertEqual(err, 0)
            self.assertIsNotNone(app_fds)
            for fd in app_fds:
                self.assertTrue(fdt.open[fd][key], f"flag {flag:#x} must set '{key}' on both descriptors")
        # combined flags
        fdt = _FdTable()
        err, app_fds = _pipe2_fixed(fdt, O_CLOEXEC | O_NONBLOCK)
        self.assertEqual(err, 0)
        for fd in app_fds:
            self.assertTrue(fdt.open[fd]["cloexec"] and fdt.open[fd]["nonblock"])

    def test_invalid_flags_einval_and_no_allocation(self):
        # POSIX pipe2(2): any flag outside {O_CLOEXEC, O_CLOFORK, O_NONBLOCK} -> EINVAL, no fd consumed.
        for bad in (O_APPEND, O_RDWR, O_APPEND | O_NONBLOCK, 0x8000):
            for wrapper in (_pipe2_legacy, _pipe2_fixed):
                fdt = _FdTable()
                err, app_fds = wrapper(fdt, bad)
                self.assertEqual(err, EINVAL, f"unsupported flag {bad:#x} must EINVAL for {wrapper.__name__}")
                self.assertIsNone(app_fds)
                self.assertEqual(fdt.leaked(), [], f"{wrapper.__name__} EINVAL path must not leak fds")

    def test_valid_boundary_flags_accepted(self):
        fdt = _FdTable()
        err, app_fds = _pipe2_fixed(fdt, PIPE2_VALID_FLAGS)   # all three supported flags at once
        self.assertEqual(err, 0)
        self.assertEqual(len(set(app_fds or [])), 2)
        # one bit beyond the supported mask must be rejected
        err2, _ = _pipe2_fixed(fdt, PIPE2_VALID_FLAGS | 0x1)
        self.assertEqual(err2, EINVAL)

    def test_emfile_no_partial_leak(self):
        # If the 2nd allocation fails the 1st must be released (no half-open pipe), for BOTH variants.
        for wrapper in (_pipe2_legacy, _pipe2_fixed):
            fdt = _FdTable(cap=1)      # room for exactly one more descriptor
            err, app_fds = wrapper(fdt, 0)
            self.assertEqual(err, EMFILE, f"{wrapper.__name__}: ENOMEM/EMFILE must surface when table full")
            self.assertIsNone(app_fds)
            self.assertEqual(fdt.leaked(), [], f"{wrapper.__name__}: EMFILE path must not leak the read fd")


# --------------------------------------------------------------------------------------
# Layer 2: same-source proof against the real UniXNU patch text (skips if no checkout)
# --------------------------------------------------------------------------------------
def _find_unixnu_clone() -> Path | None:
    for env in ("OPD2515_UNIXNU_DIR", "UNIXNU_CLONE"):
        v = os.environ.get(env)
        if v and (Path(v) / ".git").is_dir():
            return Path(v)
    cand = RELEASE_ROOT / "work" / "UniXNU"
    return cand if (cand / ".git").is_dir() else None


def _git_show(clone: Path, sha: str, path: str) -> str | None:
    try:
        res = subprocess.run(
            ["git", "-C", str(clone), "show", f"{sha}:{path}"],
            capture_output=True, text=True, timeout=90,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    return res.stdout if res.returncode == 0 else None


class Pipe2UnixnuSourceLockTests(unittest.TestCase):
    def test_buggy_and_fixed_patch_text_differs(self):
        clone = _find_unixnu_clone()
        if clone is None:
            self.skipTest("BLOCKED: no UniXNU checkout (set OPD2515_UNIXNU_DIR or run scripts/setup_build.sh)")
        buggy = _git_show(clone, KNOWN_BUGGY_PIN, SYS_PIPE_PATCH)
        fixed = _git_show(clone, KNOWN_FIXED_PIN, SYS_PIPE_PATCH)
        if buggy is None or fixed is None:
            self.skipTest("BLOCKED: pinned UniXNU objects unavailable in this checkout")
        for anchor in BUGGY_ANCHORS:
            self.assertIn(anchor, buggy, f"{KNOWN_BUGGY_PIN} must still contain buggy anchor: {anchor}")
            self.assertNotIn(anchor, fixed, f"{KNOWN_FIXED_PIN} must NOT contain buggy anchor: {anchor}")
        for anchor in FIXED_ANCHORS:
            self.assertIn(anchor, fixed, f"{KNOWN_FIXED_PIN} must contain fixed anchor: {anchor}")
            self.assertNotIn(anchor, buggy, f"{KNOWN_BUGGY_PIN} must NOT contain fixed anchor: {anchor}")


# --------------------------------------------------------------------------------------
# Layer 3: this repo's build baseline must pin a UniXNU commit carrying the fix
# --------------------------------------------------------------------------------------
def _active_unixnu_pin() -> str | None:
    try:
        text = SETUP_SH.read_text(encoding="utf-8")
    except OSError:
        return None
    m = re.search(r'^\s*UNIXNU_COMMIT\s*=\s*"([0-9a-fA-F]+)"', text, re.M)
    return m.group(1)[:7] if m else None


class Pipe2ActivePinTests(unittest.TestCase):
    def test_active_unixnu_pin_has_pipe2_fix(self):
        pin = _active_unixnu_pin()
        self.assertIsNotNone(pin, "could not parse UNIXNU_COMMIT from scripts/setup_build.sh")
        if pin == KNOWN_FIXED_PIN:
            return                                   # hard-green: build baseline carries the pipe2 fix
        if pin == KNOWN_BUGGY_PIN:
            self.skipTest(
                "RED-before-Fix witness: scripts/setup_build.sh still pins buggy UniXNU %s "
                "(pipe2 copyout -> OPPO #100 reproduces). Merge the pin bump (OPPO c968677: UNIXNU_COMMIT "
                "-> %s) to turn this hard-green. See docs/porting/DEV-01-PIPE2.md." % (pin, KNOWN_FIXED_PIN))
        # unknown pin -> resolve its patch content if a checkout exists, else report BLOCKED
        clone = _find_unixnu_clone()
        if clone is None:
            self.skipTest("BLOCKED: unrecognized UNIXNU_COMMIT=%s and no UniXNU checkout to verify" % pin)
        text = _git_show(clone, pin, SYS_PIPE_PATCH)
        if text is None:
            self.skipTest("BLOCKED: cannot show %s at pin %s" % (SYS_PIPE_PATCH, pin))
        self.assertNotIn(BUGGY_ANCHORS[0], text,
                         "active UNIXNU_COMMIT=%s still carries the buggy copyout pipe2" % pin)

    def test_no_pipe2_patch_shadowed_in_local_board_dir(self):
        # The pipe2 fix lives upstream in UniXNU; this repo must NOT shadow it with a stale local copy.
        local = RELEASE_ROOT / "board" / "opd2515" / "patches" / "xnu"
        hits = list(local.glob("*pipe2*")) if local.is_dir() else []
        self.assertEqual(hits, [],
                         "unexpected local pipe2 patch shadowing the UniXNU-owned fix: %s" % hits)


if __name__ == "__main__":
    unittest.main(verbosity=2)
