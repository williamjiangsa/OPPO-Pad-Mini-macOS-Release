#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 3/9 ``gpt`` -- the first irreversible write.

Commit order is the one proven on real hardware
(``docs/FIRST_TIME_INSTALL.md:203-229``):

1. plan offline with upstream ``gpt.py`` (see :mod:`backend.gptplan`);
2. re-read the live tables and compare them byte-for-byte with what the plan was
   computed from -- if the disk moved under us, stop;
3. write the **backup** GPT first, read it back, ``cmp``;
4. then the **primary** GPT, read it back, ``cmp``;
5. create ``p17 unixnu_esp`` with ``sgdisk`` (upstream ``gpt.py: split()`` only
   creates p16);
6. ``sgdisk --verify`` then ``partprobe``.

``partprobe`` is legal here, unlike in the host-side online procedure: nothing
is mounted in the installer, which is exactly why the offline environment is
safer (``docs/FIRST_TIME_INSTALL.md:122-127``).

Raw table bytes are committed with ``pwrite`` + ``fsync`` rather than ``dd``:
one syscall with explicit offsets cannot be mis-parameterized the way
``bs=``/``seek=`` can, and it works unchanged against ``--simulate-dev``
stand-in files.  Everything else (``sgdisk``, ``partprobe``) goes through the
injectable runner.

Standard library only (Python 3.11).
"""
from __future__ import annotations

from typing import Any

from proto.step_ids import PART_UNIXNU, PART_UNIXNU_ESP
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    MIB,
    gpt_plan,
    human_bytes,
    read_at,
    write_at,
)


class GptStep(Step):
    """Shrink p15, create ``p16 unixnu`` and ``p17 unixnu_esp``."""

    name = "gpt"
    requires = ("check", "probe")

    def verify(self, ctx: StepContext) -> bool:
        """True when both partitions already exist at a plausible size.

        Medium truth only: partition names resolve to block devices and p17 has
        the expected ESP size.  No ``state.json`` is consulted, so this is what
        makes a power-cut right after the table commit resume correctly.
        """
        settings = ctx.settings
        if not (
            ctx.blockdev.exists(settings.unixnu_partname)
            and ctx.blockdev.exists(settings.esp_partname)
        ):
            return False
        try:
            esp_bytes = ctx.blockdev.size_bytes(settings.esp_partname)
            unixnu_bytes = ctx.blockdev.size_bytes(settings.unixnu_partname)
        except StepError:
            return False
        expected_esp = settings.esp_size_mib * MIB
        if esp_bytes < expected_esp // 2:
            ctx.log(
                "warn",
                f"{settings.esp_partname} 容量 {human_bytes(esp_bytes)} 明显小于预期 "
                f"{human_bytes(expected_esp)}",
            )
            return False
        return unixnu_bytes > 0

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        disk = ctx.blockdev.disk_of(settings.disk_partname)
        plan = gpt_plan(ctx, refresh=True)
        geometry = plan.geometry

        ctx.log(
            "info",
            f"分区计划：userdata {human_bytes(plan.old_userdata_bytes)} → "
            f"{human_bytes(plan.new_userdata_bytes)}，新建 unixnu "
            f"{human_bytes(plan.unixnu_bytes)}（LBA {plan.layout['unixnu_start']}..{plan.layout['unixnu_end']}）",
        )

        confirmed = ctx.ui.ask(
            "confirm",
            "即将改写分区表（这是整个安装过程中第一次不可逆写入）。"
            f"Android 数据分区将缩小到 {human_bytes(plan.new_userdata_bytes)}，"
            f"并新建 {human_bytes(plan.unixnu_bytes)} 的 macOS 分区。长按 2 秒确认。",
            meta={"danger": True, "confirm_hold_ms": 2000, "step": self.name},
        )
        if not confirmed:
            raise StepError("gpt.user_declined", "用户未确认分区表改写", recoverable=False)

        # --- 2. the disk must still be what we planned against --------------
        ctx.progress(self.name, "verify", "核对当前分区表与计划一致…", 0.1)
        self._assert_unchanged(disk, plan)

        # --- 3. backup GPT first -------------------------------------------
        ctx.progress(self.name, "write", "写入备份 GPT…", 0.3)
        backup_offset = geometry.backup_lba * geometry.sector
        write_at(disk, backup_offset, plan.new_backup)
        ctx.runner.sync()
        self._readback(disk, backup_offset, plan.new_backup, "备份 GPT")

        # --- 4. primary GPT -------------------------------------------------
        ctx.progress(self.name, "write", "写入主 GPT…", 0.5)
        write_at(disk, 0, plan.new_primary)
        ctx.runner.sync()
        self._readback(disk, 0, plan.new_primary, "主 GPT")
        ctx.log("info", "GPT_COMMIT_AND_READBACK_OK")

        # --- 5. p17 ----------------------------------------------------------
        ctx.progress(self.name, "partition", "创建 p17 unixnu_esp…", 0.7)
        created_esp = self._create_esp_partition(ctx, disk, plan)

        # --- 6. verify + rescan ---------------------------------------------
        ctx.progress(self.name, "verify", "sgdisk --verify 与分区重扫…", 0.9)
        verify = ctx.runner.run([settings.sgdisk, "--verify", str(disk)], timeout=120.0)
        if not verify.ok:
            raise StepError(
                "gpt.verify_failed",
                f"sgdisk --verify 未通过: {verify.output}",
                recoverable=False,
            )
        if "No problems found" not in verify.stdout:
            ctx.log("warn", f"sgdisk --verify 输出异常: {verify.stdout.strip()[:200]}")

        probe = ctx.runner.run([settings.partprobe, str(disk)], timeout=120.0)
        if not probe.ok:
            # Not fatal: the kernel may still have picked the table up.
            ctx.log("warn", f"partprobe 返回非零（{probe.output}），继续按分区名探测")

        missing = [
            name
            for name in (settings.unixnu_partname, settings.esp_partname)
            if not ctx.blockdev.exists(name)
        ]
        if missing:
            raise StepError(
                "gpt.rescan_failed",
                f"写表后仍未出现分区: {', '.join(missing)}（可重启安装环境后重试）",
            )

        return {
            "disk": str(disk),
            "created_esp": created_esp,
            "unixnu_bytes": ctx.blockdev.size_bytes(settings.unixnu_partname),
            "esp_bytes": ctx.blockdev.size_bytes(settings.esp_partname),
            "unixnu_type_code": settings.unixnu_type_code or "unchanged",
            "esp_type_code": settings.esp_type_code,
            **plan.summary(),
        }

    # --- helpers ------------------------------------------------------------
    def _assert_unchanged(self, disk: Any, plan: Any) -> None:
        """Refuse to write if the live tables differ from the planned-from ones."""
        geometry = plan.geometry
        current_primary = read_at(disk, 0, geometry.primary_bytes)
        current_backup = read_at(
            disk, geometry.backup_lba * geometry.sector, geometry.backup_bytes
        )
        if current_primary != plan.old_primary or current_backup != plan.old_backup:
            raise StepError(
                "gpt.disk_changed",
                "当前磁盘上的 GPT 与计算计划时读到的不一致，拒绝写入",
                recoverable=False,
            )

    def _readback(self, disk: Any, offset: int, expected: bytes, label: str) -> None:
        """``cmp`` equivalent: re-read what was just written and compare."""
        actual = read_at(disk, offset, len(expected))
        if actual != expected:
            index = next(
                (i for i in range(min(len(actual), len(expected))) if actual[i] != expected[i]),
                min(len(actual), len(expected)),
            )
            raise StepError(
                "gpt.readback_mismatch",
                f"{label} 回读与期望不一致（首个差异字节偏移 {offset + index}）。"
                "请勿重启，可用原厂备份按同偏移还原后再排查",
                recoverable=False,
            )

    def _create_esp_partition(self, ctx: StepContext, disk: Any, plan: Any) -> bool:
        """Carve ``p17 unixnu_esp`` out of p16's tail with ``sgdisk``.

        Upstream ``gpt.py: split()`` creates only p16 (with the generic Linux
        filesystem type GUID), so p17 is this project's own addition:
        512 MiB, 1 MiB aligned, type ``0700`` Microsoft Basic Data -- **never**
        ``EF00``, which would pre-empt the factory LUN4 ``efisp`` scan
        (``docs/DUALBOOT_GUIDE.md:14-16``).
        """
        settings = ctx.settings
        if ctx.blockdev.exists(settings.esp_partname):
            ctx.log("info", f"{settings.esp_partname} 已存在，跳过创建")
            return False

        esp_sectors = (settings.esp_size_mib * MIB) // settings.sector_bytes
        align = MIB // settings.sector_bytes  # 1 MiB alignment (256 x 4096 B)
        unixnu_start = int(plan.layout["unixnu_start"])
        unixnu_end = int(plan.layout["unixnu_end"])
        # Carve the ESP out of p16's tail and round its start DOWN to a 1 MiB
        # boundary, so p17 is never smaller than the requested 512 MiB.
        esp_start = ((unixnu_end - esp_sectors + 1) // align) * align
        if esp_start <= unixnu_start:
            raise StepError(
                "gpt.esp_create_failed",
                f"unixnu 容量不足以在尾部划出 {settings.esp_size_mib} MiB 的 ESP",
                recoverable=False,
            )
        esp_index, unixnu_index = 17, 16
        argv = [
            settings.sgdisk,
            # sgdisk has no resize verb: p16 is deleted and recreated 512 MiB
            # shorter, then p17 is created in the freed tail
            # (docs/DUALBOOT_GUIDE.md:92).  Only p16/p17 are touched -- p15
            # userdata and its original Type/Unique GUIDs are never deleted.
            f"--delete={unixnu_index}",
            f"--new={unixnu_index}:{unixnu_start}:{esp_start - 1}",
            f"--change-name={unixnu_index}:{PART_UNIXNU}",
            f"--new={esp_index}:{esp_start}:{unixnu_end}",
            f"--typecode={esp_index}:{settings.esp_type_code}",
            f"--change-name={esp_index}:{PART_UNIXNU_ESP}",
        ]
        if settings.unixnu_type_code:
            # NOTE: divergence from upstream/doc defaults -- gpt.py leaves p16 at
            # the generic Linux filesystem GUID and docs/DUALBOOT_GUIDE.md:27
            # lists p16's type as "unchanged".  Forcing 0700 is this project's
            # decision.  Clearing settings.unixnu_type_code does NOT restore
            # gpt.py's GUID: p16 is deleted and recreated above, so sgdisk's own
            # default (8300 Linux filesystem) would apply instead.
            argv.append(f"--typecode={unixnu_index}:{settings.unixnu_type_code}")
        argv.append(str(disk))

        result = ctx.runner.run(argv, timeout=300.0)
        if not result.ok:
            raise StepError(
                "gpt.esp_create_failed",
                f"sgdisk 创建 {PART_UNIXNU_ESP} 失败: {result.output}",
                recoverable=False,
            )
        return True
