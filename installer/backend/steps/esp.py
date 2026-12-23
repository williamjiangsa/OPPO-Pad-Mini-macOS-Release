#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 4/9 ``esp`` -- format p17, lay out the ESP, take the first backups.

This is where the installer stops being stateless: ``state.json`` migrates from
tmpfs to the ESP here (``installer/proto/PROTOCOL.md`` section 6), which is what
makes every later step resumable after a power cut.

Backup policy follows onepluspad's: **only the first backup is kept**.  A second
run must never overwrite the pristine factory copy with a post-modification one.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import shutil
from pathlib import Path
from typing import Any

from proto.step_ids import ESP_BACKUP_RELDIR, ESP_LOG_RELPATH
from backend.state import StateStore
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    ESP_SKELETON,
    MIB,
    atomic_write_bytes,
    copy_device_bytes,
    ensure_esp_mounted,
    esp_path,
    esp_ready,
    human_bytes,
    read_at,
    write_json,
)

#: Headroom the dual-slot kernel payloads need on the 512 MiB ESP
#: (~310.7 MiB per docs/DUALBOOT_GUIDE.md:86); a boot-partition backup is only
#: taken when it still leaves this much free.
PAYLOAD_RESERVE_BYTES = 340 * MIB


class EspStep(Step):
    """``mkfs.vfat`` p17, create the directory skeleton, commit state onto it."""

    name = "esp"
    requires = ("gpt",)

    def verify(self, ctx: StepContext) -> bool:
        """True when the ESP mounts and already carries the skeleton + GPT backup."""
        if not esp_ready(ctx):
            return False
        backup_dir = esp_path(ctx, ESP_BACKUP_RELDIR)
        return (backup_dir / "sda-gpt-primary.orig").is_file()

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        device = ctx.blockdev.resolve(settings.esp_partname)
        mount_point = Path(settings.esp_mount)

        # --- format only when it is not already a usable filesystem --------
        ctx.progress(self.name, "mount", "挂载 ESP…", 0.1)
        formatted = False
        if not esp_ready(ctx):
            mounted = ctx.runner.mount(device, mount_point, "vfat", ("rw", "noatime"))
            if not mounted.ok or not (mount_point / "EFI").is_dir():
                ctx.runner.umount(mount_point)
                ctx.progress(self.name, "mkfs", "格式化 p17 为 FAT32…", 0.2)
                result = ctx.runner.run(
                    [settings.mkfs_vfat, "-F", "32", "-n", "UNIXNU_ESP", str(device)],
                    timeout=600.0,
                )
                if not result.ok:
                    raise StepError(
                        "esp.mkfs_failed", f"mkfs.vfat 格式化 {device} 失败: {result.output}"
                    )
                formatted = True
                mounted = ctx.runner.mount(device, mount_point, "vfat", ("rw", "noatime"))
                if not mounted.ok:
                    raise StepError(
                        "esp.mount_failed",
                        f"格式化后挂载 {device} 到 {mount_point} 失败: {mounted.output}",
                    )
        ctx.esp_mount = mount_point
        ensure_esp_mounted(ctx)

        # --- skeleton -------------------------------------------------------
        ctx.progress(self.name, "layout", "创建 ESP 目录骨架…", 0.4)
        for relative in ESP_SKELETON:
            (mount_point / relative).mkdir(parents=True, exist_ok=True)

        # --- backups (first one wins) ---------------------------------------
        ctx.progress(self.name, "backup", "备份原厂 GPT…", 0.6)
        backups = self._backup_gpt(ctx)
        ctx.progress(self.name, "backup", "备份原厂 boot 分区…", 0.75)
        backups.update(self._backup_boot(ctx))
        write_json(esp_path(ctx, ESP_BACKUP_RELDIR, "manifest.json"), backups)

        # --- state migration -------------------------------------------------
        ctx.progress(self.name, "state", "将安装状态迁移到 ESP…", 0.9)
        target = StateStore.esp_state_path(mount_point)
        ctx.state.promote_to_esp(target)
        sink = ctx.extras.get("log_sink")
        if sink is not None and hasattr(sink, "set_path"):
            sink.set_path(mount_point / ESP_LOG_RELPATH)
        ctx.log("info", f"安装状态已迁移到 {target}，此后掉电可从 ESP 续装")

        free = shutil.disk_usage(mount_point).free
        return {
            "device": str(device),
            "mount": str(mount_point),
            "formatted": formatted,
            "free_bytes": free,
            "backups": backups,
            "state_path": str(target),
        }

    # --- backups ------------------------------------------------------------
    def _backup_gpt(self, ctx: StepContext) -> dict[str, Any]:
        """Copy the live primary/backup GPT slabs onto the ESP, once."""
        from backend.gptplan import read_geometry

        settings = ctx.settings
        disk = ctx.blockdev.disk_of(settings.disk_partname)
        total = ctx.blockdev.disk_size_bytes(settings.disk_partname)
        out: dict[str, Any] = {}
        try:
            geometry = read_geometry(disk, settings.sector_bytes, total)
            slabs = {
                "sda-gpt-primary.orig": (0, geometry.primary_bytes),
                "sda-gpt-backup.orig": (
                    geometry.backup_lba * geometry.sector,
                    geometry.backup_bytes,
                ),
            }
        except StepError:
            # The simulated planner does not maintain a parsable header; fall
            # back to fixed slabs so the backup still exists and is comparable.
            sector = settings.sector_bytes
            entry_blocks = 4
            backup_lba = total // sector - 1 - entry_blocks
            slabs = {
                "sda-gpt-primary.orig": (0, (2 + entry_blocks) * sector),
                "sda-gpt-backup.orig": (backup_lba * sector, (1 + entry_blocks) * sector),
            }
        for name, (offset, length) in slabs.items():
            target = esp_path(ctx, ESP_BACKUP_RELDIR, name)
            if target.is_file():
                out[name] = "kept-existing"
                continue
            atomic_write_bytes(target, read_at(disk, offset, length))
            out[name] = {"offset": offset, "bytes": length}
        return out

    def _backup_boot(self, ctx: StepContext) -> dict[str, Any]:
        """Copy the active ``boot_<slot>`` partition onto the ESP if it fits.

        The ESP is only 512 MiB and the dual-slot kernel payloads need ~310 MiB
        of it, so a ~128 MiB boot image is copied only when the remaining free
        space still clears :data:`PAYLOAD_RESERVE_BYTES`.  Skipping is logged,
        never silent -- the GPT backup above is the one that is mandatory.
        """
        slot = (ctx.device or {}).get("slot") or "a"
        partname = f"boot_{slot}"
        device = ctx.blockdev.try_resolve(partname)
        if device is None:
            ctx.log("warn", f"未找到 {partname}，跳过 boot 分区备份")
            return {"boot_backup": "missing"}
        target = esp_path(ctx, ESP_BACKUP_RELDIR, f"{partname}.orig")
        if target.is_file():
            return {"boot_backup": "kept-existing"}
        try:
            size = ctx.blockdev.size_bytes(partname)
        except StepError:
            return {"boot_backup": "unreadable"}
        free = shutil.disk_usage(esp_path(ctx)).free
        if free - size < PAYLOAD_RESERVE_BYTES:
            ctx.log(
                "warn",
                f"ESP 剩余 {human_bytes(free)} 不足以在保留内核载荷空间的前提下备份 "
                f"{partname}（{human_bytes(size)}），已跳过",
            )
            return {"boot_backup": "skipped_no_space", "boot_bytes": size}
        digest = copy_device_bytes(device, size, target)
        return {"boot_backup": {"name": target.name, "bytes": size, "sha256": digest}}
