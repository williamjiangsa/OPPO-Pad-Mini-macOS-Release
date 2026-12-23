#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 5/9 ``shngroot`` -- stream the macOS system image straight onto p16.

Delegates everything to ``scripts/build_shngroot.py``, invoked in its tablet
mode::

    build_shngroot.py --out-blockdev /dev/<unixnu> --allow-blockdev \\
                      --progress-ndjson --resume-state <ESP>/Installer/shngroot-resume.json

That script refuses ``--out-blockdev`` unless it is on Linux, was given
``--allow-blockdev`` and the sysfs partition name really is ``unixnu``
(``scripts/build_shngroot.py:459-476``) -- three independent guards against
writing 16 GiB of Apple image onto the wrong device, so they are relied upon
rather than duplicated here.

Its stdout is NDJSON with exactly the fields this project's progress protocol
uses (``stage``/``message``/``fraction``/``bytesDone``/``bytesTotal``), so each
line is forwarded to the UI as a ``progress`` message with ``step`` filled in;
human-readable logs come on stderr and are kept for error reporting.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import json
from typing import Any

from proto.step_ids import ESP_INSTALLER_DIR, clamp_fraction
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    ensure_esp_mounted,
    esp_path,
    prereq,
    read_at,
)

#: ``--resume-state`` file, kept on the ESP so a power cut resumes the download
#: instead of restarting 16 GiB of it.
RESUME_STATE_RELPATH = ESP_INSTALLER_DIR + "/shngroot-resume.json"

#: Substrings in build_shngroot.py's stderr that mean "retrying may help".
_RECOVERABLE_HINTS = (
    "timed out",
    "timeout",
    "Connection",
    "HTTP",
    "Range",
    "network",
    "temporarily",
)


class ShngrootStep(Step):
    """Download, decrypt and write the SHNGROOT image onto ``unixnu``."""

    name = "shngroot"
    requires = ("gpt", "esp")

    def verify(self, ctx: StepContext) -> bool:
        """True when both magics are already on p16.

        Same two reads ``check_prereqs.sh:266-273`` performs: ``SHNGROOT`` at
        offset 0 and ``SHNGDATA`` at 20 GiB
        (``installer-prereqs.json: shngdata_magic_offset_blocks``).
        """
        device = ctx.blockdev.try_resolve(ctx.settings.unixnu_partname)
        if device is None:
            return False
        try:
            return self._magics_present(ctx, device)
        except OSError:
            return False

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        device = ctx.blockdev.resolve(settings.unixnu_partname)
        ensure_esp_mounted(ctx)
        resume_state = esp_path(ctx, RESUME_STATE_RELPATH)
        resume_state.parent.mkdir(parents=True, exist_ok=True)

        script = settings.script("build_shngroot.py")
        if not script.is_file():
            raise StepError(
                "shngroot.helper_missing",
                f"镜像中缺少 {script}",
                recoverable=False,
            )
        argv = [
            settings.python,
            str(script),
            "--out-blockdev",
            str(device),
            "--allow-blockdev",
            "--progress-ndjson",
            "--resume-state",
            str(resume_state),
        ]
        cache_dir = getattr(settings, "shngroot_cache_dir", "")
        if cache_dir:
            argv += ["--cache-dir", str(cache_dir)]

        if resume_state.is_file():
            ctx.log("info", "检测到断点记录，将继续上次的下载与写入")

        forwarded = {"count": 0}

        def on_line(line: str) -> None:
            self._forward(ctx, line, forwarded)

        ctx.progress(self.name, "start", "启动系统镜像流式下载与直写…", 0.01)
        result = ctx.runner.stream(argv, on_line, timeout=None)
        if not result.ok:
            detail = (result.stderr or result.stdout or "").strip()[-600:]
            recoverable = any(hint.lower() in detail.lower() for hint in _RECOVERABLE_HINTS)
            raise StepError(
                "shngroot.build_failed",
                f"build_shngroot.py 失败（rc={result.returncode}）：{detail or '无输出'}",
                recoverable=recoverable,
            )

        ctx.progress(self.name, "verify", "核对 unixnu 上的 SHNGROOT/SHNGDATA 魔数…", 0.98)
        if not self._magics_present(ctx, device):
            raise StepError(
                "shngroot.magic_missing",
                f"写入完成但 {device} 上未读到 SHNGROOT/SHNGDATA 魔数，拒绝标记成功",
            )
        ctx.log("info", "系统镜像写入完成，魔数校验通过")
        return {
            "device": str(device),
            "resume_state": str(resume_state),
            "progress_events": forwarded["count"],
        }

    # --- helpers ------------------------------------------------------------
    def _magics_present(self, ctx: StepContext, device: Any) -> bool:
        root_magic = str(prereq(ctx, "root_magic")).encode("ascii")
        data_magic = str(prereq(ctx, "data_magic")).encode("ascii")
        block = int(prereq(ctx, "flash_block_size_bytes"))
        data_offset = int(prereq(ctx, "shngdata_magic_offset_blocks")) * block
        if read_at(device, 0, len(root_magic)) != root_magic:
            return False
        return read_at(device, data_offset, len(data_magic)) == data_magic

    def _forward(self, ctx: StepContext, line: str, counter: dict[str, int]) -> None:
        """Re-emit one build_shngroot.py NDJSON line as a ``progress`` message."""
        try:
            event = json.loads(line)
        except ValueError:
            ctx.log("debug", f"build_shngroot: {line[:400]}")
            return
        if not isinstance(event, dict) or event.get("type") != "progress":
            ctx.log("debug", f"build_shngroot: {line[:400]}")
            return
        counter["count"] += 1
        ctx.progress(
            self.name,
            str(event.get("stage", "build")),
            str(event.get("message", "")),
            clamp_fraction(event.get("fraction", 0.0)),
            int(event.get("bytesDone", 0) or 0),
            int(event.get("bytesTotal", 0) or 0),
        )
