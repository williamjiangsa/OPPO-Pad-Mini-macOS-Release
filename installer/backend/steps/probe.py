#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 2/9 ``probe`` -- F2FS headroom evaluation and offline shrink.

Runs upstream ``f2fs-shrink`` (static ARM64 ELF already shipped by this
project) against the *unmounted* ``userdata`` partition.  Doing it offline is
strictly safer than the current host-side procedure, whose "online shrink, no
``partprobe``, reboot immediately" constraints exist only because no offline
environment was available (``docs/FIRST_TIME_INSTALL.md:122-127``).

Gate, verbatim from ``docs/FIRST_TIME_INSTALL.md:186``: after shrinking,
``probe`` must report ``blocks <= LIMIT_BLOCKS`` where
``LIMIT_BLOCKS = new_userdata_bytes // 4096`` comes from the *same* GPT plan the
``gpt`` step will commit.

Field semantics, read off that procedure: ``partition_bytes`` is derived from
the *block device* size and therefore does not change until the GPT is rewritten
(``docs/FIRST_TIME_INSTALL.md:245`` expects it to equal ``NEW_BYTES`` only after
the table commit), while ``blocks`` is the F2FS total block count and *is* what
``shrink`` reduces.  So ``blocks <= LIMIT_BLOCKS`` is the one signal that proves
the shrink happened, and it is both this step's exit gate and its ``verify()``.
Whether the user's *data* fits is not knowable from those two fields alone: it
is answered by ``shrink`` itself failing (upstream refuses to drop live data),
which is what drives the clean-or-wipe question.

.. warning::
   The "wipe Android data" branch (``mkfs.f2fs``) is destructive and runs
   *before* ``gpt``, i.e. before the installer's usual "first irreversible write
   is the GPT" point.  It is therefore gated behind an explicit long-press
   confirmation and is never chosen automatically.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import re
from typing import Any

from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import GIB, gpt_plan, human_bytes

_KV_RE = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)\s*[:=]?\s+?([0-9]+)\s*$")


def parse_probe_output(text: str) -> dict[str, int]:
    """Parse ``f2fs-shrink probe`` output tolerantly.

    The upstream tool is a small C program whose exact separator is not pinned
    by this repo's docs (they only name the fields ``partition_bytes`` and
    ``blocks``), so ``key=value``, ``key: value`` and ``key value`` are all
    accepted and anything unrecognized is ignored.
    """
    out: dict[str, int] = {}
    for line in text.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        for separator in ("=", ":"):
            if separator in stripped:
                key, _, value = stripped.partition(separator)
                key = key.strip()
                value = value.strip()
                if key and value.isdigit():
                    out[key] = int(value)
                break
        else:
            match = _KV_RE.match(stripped)
            if match:
                out[match.group(1)] = int(match.group(2))
    return out


class ProbeStep(Step):
    """Make ``userdata`` small enough for the planned ``unixnu``."""

    name = "probe"
    requires = ("check",)

    def verify(self, ctx: StepContext) -> bool:
        """True when the medium already satisfies the shrink gate.

        Two independent medium-truth signals, in order of certainty:

        1. ``unixnu`` already exists -- the split is committed, so the shrink
           that preceded it must have succeeded;
        2. otherwise ``f2fs-shrink probe`` reports an F2FS block count already
           within the planned ceiling (a stock, un-shrunk filesystem spans the
           whole partition and is therefore far above it).
        """
        if ctx.blockdev.exists(ctx.settings.unixnu_partname):
            return True
        state = self._probe(ctx, quiet=True)
        if not state:
            return False
        plan = gpt_plan(ctx)
        blocks = state.get("blocks")
        return blocks is not None and blocks <= plan.limit_blocks

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        if ctx.blockdev.exists(settings.unixnu_partname):
            ctx.log("info", "unixnu 分区已存在，跳过 F2FS 收缩")
            return {"skipped_reason": "unixnu_present"}

        plan = gpt_plan(ctx)
        limit_blocks = plan.limit_blocks
        block_size = 4096

        ctx.progress(self.name, "probe", "探测 userdata 当前文件系统边界…", 0.1)
        state = self._probe(ctx)
        if not state or "blocks" not in state:
            raise StepError("probe.unreadable", "f2fs-shrink probe 未返回 blocks 字段")

        partition_bytes = state.get("partition_bytes")
        if partition_bytes is not None and partition_bytes != plan.old_userdata_bytes:
            raise StepError(
                "probe.partition_mismatch",
                f"f2fs-shrink 报告的 partition_bytes {partition_bytes} 与 GPT 计算的 "
                f"{plan.old_userdata_bytes} 不一致，拒绝继续（磁盘可能已被改动）",
                recoverable=False,
            )

        if state["blocks"] <= limit_blocks:
            ctx.log(
                "info",
                f"F2FS 已在新边界内（{state['blocks']} ≤ {limit_blocks} 块），无需再次收缩",
            )
            return {
                "blocks_before": state["blocks"],
                "blocks_after": state["blocks"],
                "limit_blocks": limit_blocks,
                "partition_bytes": partition_bytes,
                "wiped_android_data": False,
                "already_within_limit": True,
            }

        ctx.progress(self.name, "shrink", "离线收缩 F2FS 到新边界…", 0.4)
        wiped = False
        shrink = self._shrink(ctx, state, limit_blocks)
        if not shrink.ok:
            wiped = self._handle_no_room(ctx, state, limit_blocks, shrink.output, block_size)
            state = self._probe(ctx)
            retry = self._shrink(ctx, state, limit_blocks)
            if not retry.ok:
                raise StepError(
                    "probe.shrink_failed",
                    f"重建文件系统后收缩仍失败: {retry.output}",
                    recoverable=False,
                )

        ctx.progress(self.name, "verify", "复核收缩后的边界…", 0.9)
        after = self._probe(ctx)
        if not after or "blocks" not in after:
            raise StepError("probe.unreadable", "收缩后 f2fs-shrink probe 失败")
        if after["blocks"] > limit_blocks:
            raise StepError(
                "probe.gate_failed",
                f"收缩后 blocks={after['blocks']} 仍大于上限 {limit_blocks}，严禁继续写 GPT",
                recoverable=False,
            )
        ctx.log(
            "info",
            f"F2FS 收缩完成：{after['blocks']} 块（{human_bytes(after['blocks'] * block_size)}）"
            f" ≤ 上限 {limit_blocks} 块",
        )
        return {
            "blocks_before": state.get("blocks"),
            "blocks_after": after["blocks"],
            "limit_blocks": limit_blocks,
            "partition_bytes": after.get("partition_bytes"),
            "wiped_android_data": wiped,
        }

    def _handle_no_room(
        self,
        ctx: StepContext,
        state: dict[str, int],
        limit_blocks: int,
        detail: str,
        block_size: int,
    ) -> bool:
        """Shrink refused: ask the user to clean up in Android, or wipe.

        :returns: True when the user chose to rebuild the filesystem.
        :raises StepError: ``probe.insufficient_space`` when they chose to clean
            up (recoverable: they reboot to Android, free space and come back).
        """
        allow_gib = (limit_blocks * block_size) / GIB
        ctx.log("warn", f"离线收缩被拒绝：{detail or '无输出'}")
        choice = ctx.ui.ask(
            "choice",
            f"Android 数据占用过多，无法收缩到所选容量档位允许的 {allow_gib:.1f} GiB。"
            "请选择处理方式：",
            options=[
                {
                    "value": "clean",
                    "label": "我去 Android 里清理后重试",
                    "detail": f"需清理到 {allow_gib:.1f} GiB 以下",
                },
                {
                    "value": "wipe",
                    "label": "清空 Android 全部数据并重建",
                    "detail": "不可恢复，会抹掉 Android 内的照片/应用/设置",
                },
            ],
            meta={"danger": True, "step": self.name, "default": "clean"},
        )
        if choice != "wipe":
            raise StepError(
                "probe.insufficient_space",
                f"请重启回 Android 将占用清理到 {allow_gib:.1f} GiB 以下，"
                "再重新进入安装环境重试",
            )
        confirmed = ctx.ui.ask(
            "confirm",
            "确认清空 Android 全部数据？此操作不可逆，且会在改写分区表之前立即生效。",
            meta={"danger": True, "confirm_hold_ms": 3000, "step": self.name},
        )
        if not confirmed:
            raise StepError("probe.insufficient_space", "已取消清空操作，请清理数据后重试")
        self._wipe_userdata(ctx)
        return True

    # --- tool wrappers ------------------------------------------------------
    def _device(self, ctx: StepContext) -> str:
        return str(ctx.blockdev.resolve(ctx.settings.userdata_partname))

    def _probe(self, ctx: StepContext, *, quiet: bool = False) -> dict[str, int]:
        result = ctx.runner.run(
            [ctx.settings.f2fs_shrink, "probe", self._device(ctx)], timeout=120.0
        )
        if not result.ok:
            if quiet:
                return {}
            raise StepError(
                "probe.tool_failed",
                f"f2fs-shrink probe 失败: {result.output or 'rc=' + str(result.returncode)}",
            )
        return parse_probe_output(result.stdout)

    def _shrink(self, ctx: StepContext, state: dict[str, int], limit_blocks: int) -> Any:
        """Run ``f2fs-shrink shrink OLD_BYTES OLD_BLOCKS LIMIT_BLOCKS``.

        Returns the raw result instead of raising: a refusal is a normal,
        user-answerable outcome (not enough free space), not a crash.
        """
        old_bytes = state.get("partition_bytes")
        old_blocks = state.get("blocks")
        if old_bytes is None or old_blocks is None:
            raise StepError("probe.unreadable", "缺少收缩所需的 partition_bytes/blocks")
        return ctx.runner.run(
            [
                ctx.settings.f2fs_shrink,
                "shrink",
                self._device(ctx),
                str(old_bytes),
                str(old_blocks),
                str(limit_blocks),
            ],
            timeout=1800.0,
        )

    def _wipe_userdata(self, ctx: StepContext) -> None:
        ctx.log("warn", "按用户确认，正在重建 userdata 文件系统（Android 数据将被清空）")
        result = ctx.runner.run(
            [ctx.settings.mkfs_f2fs, "-f", self._device(ctx)], timeout=1800.0
        )
        if not result.ok:
            raise StepError("probe.mkfs_failed", f"mkfs.f2fs 失败: {result.output}")
