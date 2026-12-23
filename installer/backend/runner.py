#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Injectable external-command runner used by every installer step.

All subprocess and mount traffic goes through this one seam so that the whole
install transaction can be replayed offline:

* :class:`CommandRunner` -- the real thing (BusyBox/util-linux in initramfs);
* :class:`backend.simulate.SimulatedRunner` -- a fake that satisfies the same
  interface against ``--simulate-dev`` stand-in files, used by CI and by
  ``tests/test_installer_steps.py``.

Steps must never call :mod:`subprocess` directly; a step that does is untestable
on a host and unauditable in review.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import subprocess
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

#: Default per-command timeout (seconds).  Long jobs pass their own.
DEFAULT_TIMEOUT = 120.0

#: Exit codes this module synthesizes for failures that never reached execve().
RC_NOT_FOUND = 127
RC_TIMEOUT = 124


class CommandResult:
    """Outcome of one external command."""

    __slots__ = ("argv", "returncode", "stdout", "stderr")

    def __init__(
        self,
        returncode: int,
        stdout: str = "",
        stderr: str = "",
        argv: Sequence[str] = (),
    ) -> None:
        self.returncode = int(returncode)
        self.stdout = stdout
        self.stderr = stderr
        self.argv = tuple(argv)

    @property
    def ok(self) -> bool:
        return self.returncode == 0

    @property
    def output(self) -> str:
        """stdout, falling back to stderr -- for error messages."""
        return (self.stdout or self.stderr or "").strip()

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"<CommandResult rc={self.returncode} argv={' '.join(self.argv)!r}>"


class CommandRunner:
    """Run real external commands (never through a shell).

    :param log: optional ``(level, message)`` sink; every command is logged at
        ``debug`` so ``install.log`` holds a full audit trail of what the
        installer executed.
    """

    simulated = False

    def __init__(
        self,
        log: Callable[[str, str], None] | None = None,
        *,
        mcopy: str = "mcopy",
        mtype: str = "mtype",
    ) -> None:
        self._log = log
        self._mcopy = mcopy
        self._mtype = mtype

    def _note(self, level: str, message: str) -> None:
        if self._log is not None:
            self._log(level, message)

    def run(
        self,
        argv: Sequence[str],
        *,
        timeout: float = DEFAULT_TIMEOUT,
        input_bytes: bytes | None = None,
        env: Mapping[str, str] | None = None,
        cwd: str | Path | None = None,
    ) -> CommandResult:
        """Execute *argv* and capture its output; never raises on rc != 0."""
        argv = [str(a) for a in argv]
        self._note("debug", f"exec: {' '.join(argv)}")
        try:
            proc = subprocess.run(  # noqa: S603 - explicit argv, shell=False
                argv,
                capture_output=True,
                input=input_bytes,
                env=dict(env) if env is not None else None,
                cwd=str(cwd) if cwd is not None else None,
                timeout=timeout,
                check=False,
            )
        except FileNotFoundError as exc:
            return CommandResult(RC_NOT_FOUND, "", str(exc), argv)
        except subprocess.TimeoutExpired:
            return CommandResult(RC_TIMEOUT, "", f"timeout after {timeout}s", argv)
        except OSError as exc:
            return CommandResult(RC_NOT_FOUND, "", str(exc), argv)
        return CommandResult(
            proc.returncode,
            (proc.stdout or b"").decode("utf-8", errors="replace"),
            (proc.stderr or b"").decode("utf-8", errors="replace"),
            argv,
        )

    def stream(
        self,
        argv: Sequence[str],
        on_line: Callable[[str], None],
        *,
        timeout: float | None = None,
        env: Mapping[str, str] | None = None,
    ) -> CommandResult:
        """Run *argv*, feeding each stdout line to *on_line* as it arrives.

        Used for ``build_shngroot.py --progress-ndjson``, whose NDJSON events are
        forwarded to the UI live.  stderr is collected (it carries the human log)
        and returned, truncated, for error reporting.
        """
        argv = [str(a) for a in argv]
        self._note("debug", f"exec(stream): {' '.join(argv)}")
        try:
            proc = subprocess.Popen(  # noqa: S603 - explicit argv, shell=False
                argv,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                encoding="utf-8",
                errors="replace",
                env=dict(env) if env is not None else None,
            )
        except (OSError, ValueError) as exc:
            return CommandResult(RC_NOT_FOUND, "", str(exc), argv)
        assert proc.stdout is not None
        try:
            for line in proc.stdout:
                line = line.rstrip("\n")
                if line:
                    on_line(line)
            proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            return CommandResult(RC_TIMEOUT, "", f"timeout after {timeout}s", argv)
        finally:
            try:
                proc.stdout.close()
            except OSError:
                pass
        stderr = ""
        if proc.stderr is not None:
            try:
                stderr = proc.stderr.read() or ""
            except OSError:
                stderr = ""
            finally:
                proc.stderr.close()
        return CommandResult(proc.returncode or 0, "", stderr[-4096:], argv)

    # --- mounts -------------------------------------------------------------
    def mount(
        self,
        source: str | Path,
        target: str | Path,
        fstype: str,
        options: Iterable[str] = (),
        *,
        timeout: float = 60.0,
    ) -> CommandResult:
        """Mount *source* on *target*; idempotent if already mounted there."""
        target = Path(target)
        target.mkdir(parents=True, exist_ok=True)
        if self.is_mounted(target):
            return CommandResult(0, f"already mounted: {target}", "", ("mount",))
        argv = ["mount", "-t", fstype]
        opts = ",".join(options)
        if opts:
            argv += ["-o", opts]
        argv += [str(source), str(target)]
        return self.run(argv, timeout=timeout)

    def umount(self, target: str | Path, *, lazy: bool = False) -> CommandResult:
        """Unmount *target* (no-op when not mounted)."""
        if not self.is_mounted(target):
            return CommandResult(0, f"not mounted: {target}", "", ("umount",))
        argv = ["umount"] + (["-l"] if lazy else []) + [str(target)]
        return self.run(argv, timeout=60.0)

    def is_mounted(self, target: str | Path) -> bool:
        """True iff *target* currently is a mountpoint (reads /proc/mounts)."""
        resolved = str(Path(target).resolve())
        try:
            with open("/proc/mounts", "r", encoding="utf-8", errors="replace") as handle:
                for line in handle:
                    fields = line.split()
                    if len(fields) >= 2 and fields[1] == resolved:
                        return True
        except OSError:
            return False
        return False

    # --- FAT32 member access (mtools) ---------------------------------------
    def fat_extract(
        self, image: str | Path, members: Mapping[str, str], dst_dir: str | Path
    ) -> list[str]:
        """Copy members out of a FAT32 *image* with ``mcopy``.

        *members* maps ``EFI/.../name`` inside the image to the local filename
        to write under *dst_dir*.  A member that is absent is skipped silently;
        the caller decides which ones are mandatory.
        """
        dest = Path(dst_dir)
        dest.mkdir(parents=True, exist_ok=True)
        written: list[str] = []
        for member, local_name in members.items():
            result = self.run(
                [
                    self._mcopy,
                    "-o",
                    "-i",
                    str(image),
                    f"::/{member.lstrip('/')}",
                    str(dest / local_name),
                ],
                timeout=300.0,
            )
            if result.ok and (dest / local_name).is_file():
                written.append(local_name)
        return written

    def fat_read_text(self, image: str | Path, member: str) -> str | None:
        """Read one text member out of a FAT32 image with ``mtype``."""
        result = self.run(
            [self._mtype, "-i", str(image), f"::/{member.lstrip('/')}"], timeout=120.0
        )
        return result.stdout if result.ok else None

    def sync(self) -> None:
        """Flush page cache to the medium before a read-back comparison."""
        self.run(["sync"], timeout=120.0)

    def which(self, tool: str) -> str | None:
        """Return *tool* if it is runnable, else ``None``."""
        result = self.run([tool, "--help"], timeout=10.0)
        return None if result.returncode == RC_NOT_FOUND else tool

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return "<CommandRunner real>"


def result_or_error(result: CommandResult, message: str, error_cls: Any, code: str) -> None:
    """Raise ``error_cls(code, ...)`` when *result* failed.

    Keeps the ``if not result.ok: raise StepError(...)`` boilerplate in one
    place while leaving the error type to the caller (steps raise
    :class:`backend.stepcore.StepError`).
    """
    if result.ok:
        return
    detail = result.output or f"rc={result.returncode}"
    raise error_cls(code, f"{message}: {detail}")
