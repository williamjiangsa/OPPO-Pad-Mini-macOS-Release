#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Offline GPT planning: read the live table, compute the new one, never write.

The arithmetic itself is upstream UniXNU ``scripts/dual_sys/gpt.py``
(``GPT(primary, backup, sector, total_lba).split(size, userdata_index=15)``),
which this module loads by path and calls -- deliberately *not* reimplemented,
because a transcribed GPT builder is the single most dangerous kind of copy in
this project.  What lives here is only:

* reading just enough of the on-disk header to size the two byte slabs
  (``docs/FIRST_TIME_INSTALL.md:124`` hands ``dd count=6`` / ``count=5`` slabs
  to ``gpt.py``; the installer derives those counts instead of hard-coding);
* a :class:`GptPlan` value object the ``gpt`` step commits and reads back;
* a simulated planner so the full transaction runs with no device attached.

Writing is the ``gpt`` step's job and happens via ``pwrite`` + read-back ``cmp``.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import importlib.util
import struct
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from backend.steps.common import read_at
from backend.stepcore import StepError

GPT_SIGNATURE = b"EFI PART"

#: Partition index of ``userdata`` on OPD2515 (p15), the partition that is
#: shrunk to free space for p16 (docs/FIRST_TIME_INSTALL.md:102).
USERDATA_INDEX = 15


@dataclass(frozen=True)
class GptGeometry:
    """Sizes derived from the live primary GPT header."""

    sector: int
    total_lba: int
    entry_blocks: int
    """Blocks occupied by the partition entry array."""
    primary_lba: int = 0
    partition_entry_lba: int = 2

    @property
    def primary_blocks(self) -> int:
        """Protective MBR + header + entries (``2 + blocks`` in the docs)."""
        return self.partition_entry_lba + self.entry_blocks

    @property
    def backup_lba(self) -> int:
        """First LBA of the backup GPT (``total - 1 - blocks``)."""
        return self.total_lba - 1 - self.entry_blocks

    @property
    def backup_blocks(self) -> int:
        """Entries + header (``1 + blocks`` in the docs)."""
        return self.entry_blocks + 1

    @property
    def primary_bytes(self) -> int:
        return self.primary_blocks * self.sector

    @property
    def backup_bytes(self) -> int:
        return self.backup_blocks * self.sector


@dataclass(frozen=True)
class GptPlan:
    """A fully computed, not-yet-committed partition table change."""

    geometry: GptGeometry
    old_primary: bytes
    old_backup: bytes
    new_primary: bytes
    new_backup: bytes
    layout: dict[str, Any]

    @property
    def unixnu_bytes(self) -> int:
        return int(self.layout["unixnu_bytes"])

    @property
    def new_userdata_bytes(self) -> int:
        return int(self.layout["new_userdata_bytes"])

    @property
    def old_userdata_bytes(self) -> int:
        return int(self.layout["old_userdata_bytes"])

    @property
    def limit_blocks(self) -> int:
        """``f2fs-shrink`` block ceiling: ``new_userdata_bytes // 4096``."""
        return self.new_userdata_bytes // 4096

    def summary(self) -> dict[str, Any]:
        """Log/state-friendly digest (no raw table bytes)."""
        return {
            "sector": self.geometry.sector,
            "total_lba": self.geometry.total_lba,
            "primary_blocks": self.geometry.primary_blocks,
            "backup_lba": self.geometry.backup_lba,
            "backup_blocks": self.geometry.backup_blocks,
            "old_userdata_bytes": self.old_userdata_bytes,
            "new_userdata_bytes": self.new_userdata_bytes,
            "limit_blocks": self.limit_blocks,
            "unixnu_bytes": self.unixnu_bytes,
            "unixnu_start": self.layout.get("unixnu_start"),
            "unixnu_end": self.layout.get("unixnu_end"),
        }


def read_geometry(disk: str | Path, sector: int, total_bytes: int) -> GptGeometry:
    """Parse the primary GPT header just enough to size the slab reads.

    :raises StepError: ``gpt.unreadable`` when LBA 1 is not a GPT header.
    """
    header = read_at(disk, sector, sector)
    if len(header) < 92 or header[:8] != GPT_SIGNATURE:
        raise StepError(
            "gpt.unreadable",
            f"{disk} 的 LBA1 不是 GPT 头（签名 {header[:8]!r}），拒绝继续",
            recoverable=False,
        )
    (
        my_lba,
        alternate_lba,
        _first_usable,
        _last_usable,
    ) = struct.unpack_from("<QQQQ", header, 24)
    partition_entry_lba, num_entries, entry_size = struct.unpack_from("<QII", header, 72)
    if num_entries == 0 or entry_size == 0:
        raise StepError(
            "gpt.unreadable", f"{disk} 的 GPT 头分区项参数非法", recoverable=False
        )
    entry_blocks = (num_entries * entry_size + sector - 1) // sector
    total_lba = total_bytes // sector
    if alternate_lba and alternate_lba != total_lba - 1:
        # Trust the device size, but say so: a mismatch means the table was
        # built for a different capacity and must not be split blindly.
        raise StepError(
            "gpt.geometry_mismatch",
            f"GPT 备份头 LBA {alternate_lba} 与磁盘末 LBA {total_lba - 1} 不一致，拒绝改表",
            recoverable=False,
        )
    if my_lba != 1:
        raise StepError(
            "gpt.geometry_mismatch", f"GPT 主头 my_lba={my_lba}，期望 1", recoverable=False
        )
    return GptGeometry(
        sector=sector,
        total_lba=total_lba,
        entry_blocks=int(entry_blocks),
        partition_entry_lba=int(partition_entry_lba),
    )


class UpstreamGptPlanner:
    """Plan a split with upstream ``gpt.py``.

    :param module_path: path of UniXNU ``scripts/dual_sys/gpt.py`` staged into
        the initramfs.
    """

    simulated = False

    def __init__(self, module_path: str | Path) -> None:
        self.module_path = Path(module_path)
        self._module: Any = None

    def module(self) -> Any:
        """Import ``gpt.py`` by path (cached)."""
        if self._module is not None:
            return self._module
        if not self.module_path.is_file():
            raise StepError(
                "gpt.module_missing",
                f"镜像中缺少上游 gpt.py（期望 {self.module_path}）",
                recoverable=False,
            )
        spec = importlib.util.spec_from_file_location("unixnu_gpt", str(self.module_path))
        if spec is None or spec.loader is None:
            raise StepError("gpt.module_missing", f"无法加载 {self.module_path}", recoverable=False)
        module = importlib.util.module_from_spec(spec)
        sys.modules.setdefault("unixnu_gpt", module)
        try:
            spec.loader.exec_module(module)
        except Exception as exc:  # noqa: BLE001 - surfaces as a step error
            raise StepError(
                "gpt.module_missing",
                f"加载上游 gpt.py 失败: {type(exc).__name__}: {exc}",
                recoverable=False,
            ) from exc
        self._module = module
        return module

    def plan(self, disk: str | Path, sector: int, total_bytes: int, data_gib: int) -> GptPlan:
        """Compute the new primary/backup tables without touching the disk."""
        module = self.module()
        geometry = read_geometry(disk, sector, total_bytes)
        primary = read_at(disk, 0, geometry.primary_bytes)
        backup = read_at(disk, geometry.backup_lba * sector, geometry.backup_bytes)
        if len(primary) != geometry.primary_bytes or len(backup) != geometry.backup_bytes:
            raise StepError(
                "gpt.unreadable",
                f"读取 {disk} 的主/备 GPT 不完整（{len(primary)}/{len(backup)} 字节）",
                recoverable=False,
            )
        try:
            gpt = module.GPT(primary, backup, sector, geometry.total_lba)
            new_primary, new_backup, layout = gpt.split(
                module.size_bytes(str(data_gib)), userdata_index=USERDATA_INDEX
            )
        except StepError:
            raise
        except Exception as exc:  # noqa: BLE001 - upstream raises plain exceptions
            raise StepError(
                "gpt.plan_failed",
                f"上游 gpt.py 计算新分区表失败: {type(exc).__name__}: {exc}",
                recoverable=False,
            ) from exc
        # Upstream reports its own entry-block count; prefer it over ours.
        entry_blocks = int(getattr(gpt, "h", {}).get("blocks", geometry.entry_blocks))
        if entry_blocks != geometry.entry_blocks:
            geometry = GptGeometry(
                sector=geometry.sector,
                total_lba=geometry.total_lba,
                entry_blocks=entry_blocks,
                partition_entry_lba=geometry.partition_entry_lba,
            )
            primary = read_at(disk, 0, geometry.primary_bytes)
            backup = read_at(disk, geometry.backup_lba * sector, geometry.backup_bytes)
        _validate_layout(layout)
        return GptPlan(
            geometry=geometry,
            old_primary=primary,
            old_backup=backup,
            new_primary=bytes(new_primary),
            new_backup=bytes(new_backup),
            layout=dict(layout),
        )


def _validate_layout(layout: Any) -> None:
    required = ("old_userdata_bytes", "new_userdata_bytes", "unixnu_bytes", "unixnu_start", "unixnu_end")
    if not isinstance(layout, dict):
        raise StepError("gpt.plan_failed", "gpt.py 返回的 layout 不是字典", recoverable=False)
    missing = [key for key in required if key not in layout]
    if missing:
        raise StepError(
            "gpt.plan_failed",
            f"gpt.py 返回的 layout 缺少字段: {', '.join(missing)}",
            recoverable=False,
        )
    if int(layout["new_userdata_bytes"]) >= int(layout["old_userdata_bytes"]):
        raise StepError(
            "gpt.plan_failed",
            "gpt.py 计算出的新 userdata 未变小，拒绝改表",
            recoverable=False,
        )
    if int(layout["unixnu_bytes"]) <= 0:
        raise StepError("gpt.plan_failed", "gpt.py 计算出的 unixnu 容量为 0", recoverable=False)


def make_planner(settings: Any, simulate: bool = False) -> Any:
    """Pick the planner: upstream ``gpt.py`` if staged, simulated otherwise.

    Refuses to fall back to the simulated planner on a real device -- a
    synthesized table must never reach a block device.
    """
    module_path = getattr(settings, "gpt_module_path", "") if settings else ""
    if module_path:
        return UpstreamGptPlanner(module_path)
    if not simulate:
        raise StepError(
            "gpt.module_missing",
            "未配置上游 gpt.py 路径（settings.gpt_module_path），且当前不是模拟模式，拒绝改表",
            recoverable=False,
        )
    from backend.simulate import SimulatedGptPlanner

    return SimulatedGptPlanner()
