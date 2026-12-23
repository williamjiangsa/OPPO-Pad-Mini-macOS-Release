#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Resolve block devices by GPT partition name, with a CI simulation mode.

On the tablet the authoritative mapping is the Android/GKI sysfs attribute
``/sys/class/block/<dev>/partname`` (e.g. ``sda16`` -> ``unixnu``).  Two
fallbacks are tried because a bare GKI build may expose only some of them:

1. ``/sys/class/block/<dev>/partname``;
2. ``/dev/disk/by-partlabel/<name>`` symlinks (udev/mdev rule based);
3. ``PARTNAME=`` inside ``/sys/class/block/<dev>/uevent``.

``--simulate-dev DIR`` swaps the whole resolver for regular files in *DIR*
named after the partition they stand in for, so the full install transaction
can be regression-tested in an x86 container with no device attached.

Never resolves by partition *number*: the numbering shifts the moment the GPT
is rewritten, which is exactly what the ``gpt`` step does.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import os
import re
from pathlib import Path
from typing import Iterator

from proto.step_ids import ERR_BLOCK_AMBIGUOUS, ERR_BLOCK_NOT_FOUND
from backend.stepcore import StepError

#: Linux reports block device sizes in 512-byte sectors regardless of the real
#: logical block size of the medium.
SYSFS_SECTOR_BYTES = 512

#: Name of the file standing in for the whole disk in ``--simulate-dev`` mode.
SIMULATED_DISK_NAME = "disk"

_PARTNAME_RE = re.compile(r"^PARTNAME=(.+)$", re.MULTILINE)
_PART_SUFFIX_RE = re.compile(r"^(?P<disk>.*?)(?:p?)(?P<num>\d+)$")


class BlockDevices:
    """Partition-name -> device path resolver.

    :param sysfs_root: usually ``/sys/class/block``.
    :param dev_root: usually ``/dev``.
    :param simulate_dir: when set, resolve to regular files in this directory
        instead of touching sysfs at all.
    """

    def __init__(
        self,
        sysfs_root: str | os.PathLike[str] = "/sys/class/block",
        dev_root: str | os.PathLike[str] = "/dev",
        simulate_dir: str | os.PathLike[str] | None = None,
    ) -> None:
        self.sysfs_root = Path(sysfs_root)
        self.dev_root = Path(dev_root)
        self.simulate_dir = Path(simulate_dir) if simulate_dir else None

    @property
    def simulated(self) -> bool:
        """True when running against ``--simulate-dev`` fixtures."""
        return self.simulate_dir is not None

    # --- enumeration -------------------------------------------------------
    def partitions(self) -> dict[str, Path]:
        """Return ``{partname: device path}`` for everything resolvable.

        A partition name that maps to more than one device is dropped here and
        only reported (as ``block.ambiguous``) when it is actually requested.
        """
        if self.simulate_dir is not None:
            return {
                entry.name: entry
                for entry in sorted(self.simulate_dir.iterdir())
                if entry.is_file() and entry.name != SIMULATED_DISK_NAME
            }
        found: dict[str, list[Path]] = {}
        for name, device in self._iter_sysfs_partnames():
            found.setdefault(name, [])
            if device not in found[name]:
                found[name].append(device)
        return {name: devices[0] for name, devices in found.items() if len(devices) == 1}

    def _iter_sysfs_partnames(self) -> Iterator[tuple[str, Path]]:
        if not self.sysfs_root.is_dir():
            return
        for entry in sorted(self.sysfs_root.iterdir()):
            partname = self._read_partname(entry)
            if partname:
                yield partname, self.dev_root / entry.name

    def _read_partname(self, sysfs_entry: Path) -> str | None:
        attr = sysfs_entry / "partname"
        try:
            if attr.is_file():
                value = attr.read_text(encoding="utf-8", errors="replace").strip()
                if value:
                    return value
        except OSError:
            pass
        uevent = sysfs_entry / "uevent"
        try:
            if uevent.is_file():
                match = _PARTNAME_RE.search(uevent.read_text(encoding="utf-8", errors="replace"))
                if match:
                    return match.group(1).strip() or None
        except OSError:
            pass
        return None

    # --- resolution --------------------------------------------------------
    def try_resolve(self, partname: str) -> Path | None:
        """Resolve *partname*, returning ``None`` instead of raising."""
        if self.simulate_dir is not None:
            candidate = self.simulate_dir / partname
            return candidate if candidate.is_file() else None

        matches: list[Path] = []
        for name, device in self._iter_sysfs_partnames():
            if name == partname and device not in matches:
                matches.append(device)
        if len(matches) == 1:
            return matches[0]
        if len(matches) > 1:
            return None

        by_label = self.dev_root / "disk" / "by-partlabel" / partname
        try:
            if by_label.exists():
                return Path(os.path.realpath(by_label))
        except OSError:
            pass
        return None

    def resolve(self, partname: str) -> Path:
        """Resolve *partname* to a device path.

        :raises StepError: ``block.not_found`` when absent, ``block.ambiguous``
            when several devices claim the same name (never guess which disk to
            write to).
        """
        duplicates = [
            device for name, device in self._iter_sysfs_partnames() if name == partname
        ] if self.simulate_dir is None else []
        if len(set(duplicates)) > 1:
            raise StepError(
                ERR_BLOCK_AMBIGUOUS,
                f"分区名 {partname} 命中多个块设备: {', '.join(str(d) for d in sorted(set(duplicates)))}",
                recoverable=False,
            )
        device = self.try_resolve(partname)
        if device is None:
            where = self.simulate_dir if self.simulate_dir is not None else self.sysfs_root
            raise StepError(
                ERR_BLOCK_NOT_FOUND,
                f"未能按分区名解析块设备 {partname}（查找位置: {where}）",
                recoverable=False,
            )
        return device

    def exists(self, partname: str) -> bool:
        """True iff *partname* currently resolves (used by ``verify()``)."""
        return self.try_resolve(partname) is not None

    # --- geometry ----------------------------------------------------------
    def size_bytes(self, partname: str) -> int:
        """Size of the partition in bytes.

        Simulation mode reports the stand-in file's size, so fixtures can be
        made byte-exact with ``truncate``.
        """
        if self.simulate_dir is not None:
            return self.resolve(partname).stat().st_size
        device = self.resolve(partname)
        sysfs_size = self.sysfs_root / device.name / "size"
        try:
            return int(sysfs_size.read_text(encoding="utf-8").strip()) * SYSFS_SECTOR_BYTES
        except (OSError, ValueError) as exc:
            raise StepError(
                ERR_BLOCK_NOT_FOUND,
                f"读取 {sysfs_size} 失败，无法获取 {partname} 容量: {exc}",
                recoverable=False,
            ) from exc

    def logical_block_size(self, partname: str) -> int:
        """Logical block size of the partition's parent disk (bytes)."""
        if self.simulate_dir is not None:
            return SYSFS_SECTOR_BYTES
        device = self.resolve(partname)
        for attr in (
            self.sysfs_root / device.name / "queue" / "logical_block_size",
            self.sysfs_root / device.name / ".." / "queue" / "logical_block_size",
        ):
            try:
                return int(attr.read_text(encoding="utf-8").strip())
            except (OSError, ValueError):
                continue
        return SYSFS_SECTOR_BYTES

    # --- whole disk --------------------------------------------------------
    def disk_of(self, partname: str) -> Path:
        """Return the whole-disk device that hosts *partname*.

        Needed by the ``gpt`` step, which rewrites the partition table on the
        parent disk rather than on any partition.
        """
        if self.simulate_dir is not None:
            candidate = self.simulate_dir / SIMULATED_DISK_NAME
            if not candidate.is_file():
                raise StepError(
                    ERR_BLOCK_NOT_FOUND,
                    f"模拟目录缺少整盘替身文件 {candidate}",
                    recoverable=False,
                )
            return candidate
        device = self.resolve(partname)
        sysfs_part = self.sysfs_root / device.name
        try:
            # /sys/class/block/sda16 -> ../../devices/.../sda/sda16
            parent = Path(os.path.realpath(sysfs_part)).parent
            if (parent / "dev").is_file() and (parent / "queue").is_dir():
                return self.dev_root / parent.name
        except OSError:
            pass
        match = _PART_SUFFIX_RE.match(device.name)
        if match and match.group("disk"):
            return self.dev_root / match.group("disk")
        raise StepError(
            ERR_BLOCK_NOT_FOUND,
            f"无法确定承载 {partname} 的整盘设备（partition={device}）",
            recoverable=False,
        )

    def disk_size_bytes(self, partname: str) -> int:
        """Total capacity of the disk hosting *partname* (UFS size)."""
        disk = self.disk_of(partname)
        if self.simulate_dir is not None:
            return disk.stat().st_size
        try:
            return (
                int((self.sysfs_root / disk.name / "size").read_text(encoding="utf-8").strip())
                * SYSFS_SECTOR_BYTES
            )
        except (OSError, ValueError) as exc:
            raise StepError(
                ERR_BLOCK_NOT_FOUND,
                f"读取整盘 {disk} 容量失败: {exc}",
                recoverable=False,
            ) from exc

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        mode = f"simulate={self.simulate_dir}" if self.simulated else f"sysfs={self.sysfs_root}"
        return f"<BlockDevices {mode}>"
