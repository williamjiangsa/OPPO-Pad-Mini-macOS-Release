#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 1/9 ``check`` -- read-only device fitness probe.

Ports the decision logic of ``scripts/check_prereqs.sh:230-297`` to the tablet
side, reading its thresholds from
``board/opd2515/configs/installer-prereqs.json`` (each entry carries the
``check_prereqs.sh`` line it was transcribed from) rather than re-hard-coding
them here.

Deviation from the host script, stated explicitly: ``check_prereqs.sh`` runs on
a computer and therefore has **no battery probe at all**.  The tablet-side
installer defines its own floor (``settings.battery_min_pct``, default 30%) by
reading ``/sys/class/power_supply/*/capacity``, because every destructive step
after ``gpt`` is unsafe to interrupt.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import re
from pathlib import Path
from typing import Any

from proto.step_ids import DATA_GIB_TIERS
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    GIB,
    human_bytes,
    import_script,
    prereq,
    read_at,
    require_config,
)

_SLOT_RE = re.compile(r"androidboot\.slot_suffix=_?([ab])")


class CheckStep(Step):
    """Model / capacity / battery / required-partition gate."""

    name = "check"
    requires = ()

    def verify(self, ctx: StepContext) -> bool:
        """Always re-run.

        ``check`` produces no artefact on the medium -- only facts.  Battery
        level and attached partitions change between boots, so trusting a
        previous verdict would defeat the point of the gate.  Re-running costs
        a few sysfs reads.
        """
        return False

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        ctx.progress(self.name, "probe", "读取机型与分区信息…", 0.1)

        model = self._detect_model(ctx)
        slot = self._detect_slot(ctx)
        partitions = ctx.blockdev.partitions()
        ufs_bytes = ctx.blockdev.disk_size_bytes(settings.disk_partname)

        ctx.progress(self.name, "probe", "读取电量…", 0.4)
        battery = self._detect_battery(ctx)

        ctx.state.set_device(
            model=model, ufs_bytes=ufs_bytes, slot=slot, battery_pct=battery
        )
        ctx.device.update(
            {"model": model, "ufs_bytes": ufs_bytes, "slot": slot, "battery_pct": battery}
        )

        # --- gates ---------------------------------------------------------
        accepted = tuple(prereq(ctx, "device_model_strings"))
        rejected = tuple(prereq(ctx, "rejected_derivative_model_strings"))
        if model and any(bad in model for bad in rejected):
            raise StepError(
                "check.model_rejected",
                f"检测到衍生机型 {model}，本安装器仅支持 {', '.join(accepted)}",
                recoverable=False,
            )
        if not model or not any(good in model for good in accepted):
            raise StepError(
                "check.model_unknown",
                f"无法确认机型为 {' / '.join(accepted)}（读到 {model or '空'}），拒绝继续",
                recoverable=False,
            )

        minimum = int(settings.battery_min_pct)
        if battery is None:
            raise StepError(
                "check.battery_unknown",
                f"无法读取电量（{settings.power_supply_root}），拒绝开始破坏性安装",
            )
        if battery < minimum:
            raise StepError(
                "check.battery_low",
                f"当前电量 {battery}% 低于 {minimum}%，请充电后重试",
            )

        ctx.progress(self.name, "probe", "核对必需分区…", 0.6)
        missing = [
            name
            for name in (
                settings.userdata_partname,
                settings.super_partname,
                settings.persist_partname,
            )
            if name not in partitions and not ctx.blockdev.exists(name)
        ]
        if missing:
            raise StepError(
                "check.partition_missing",
                f"未找到必需的原厂分区: {', '.join(missing)}（本机可能不是 OPD2515 或内核缺少 UFS 驱动）",
                recoverable=False,
            )

        # --- capacity back-calculation --------------------------------------
        ctx.progress(self.name, "probe", "反算数据盘可用容量…", 0.8)
        data_gib = int(require_config(ctx, "data_gib"))
        if data_gib not in DATA_GIB_TIERS:
            raise StepError(
                "check.tier_invalid",
                f"容量档位 {data_gib} 不在允许值 {DATA_GIB_TIERS} 内",
                recoverable=False,
            )
        seed_gib, min_unixnu = self._seed_capacity(ctx, data_gib)
        if (data_gib * GIB) > ufs_bytes:
            raise StepError(
                "check.capacity_too_small",
                f"所选 {data_gib} GiB 超过本机 UFS 总容量 {human_bytes(ufs_bytes)}",
                recoverable=False,
            )

        # --- reinstall detection ---------------------------------------------
        existing = self._existing_install(ctx)
        if existing["unixnu_present"]:
            ctx.log(
                "info",
                "检测到已存在的 unixnu 分区"
                + ("（含 SHNGROOT 魔数）" if existing["shngroot_magic"] else "（无 SHNGROOT 魔数）"),
            )

        ctx.log(
            "info",
            f"体检通过：{model} / UFS {human_bytes(ufs_bytes)} / 槽位 {slot or '未知'} / 电量 {battery}%"
            f"，{data_gib} GiB 档位对应数据盘上限约 {seed_gib} GiB",
        )
        return {
            "model": model,
            "slot": slot,
            "ufs_bytes": ufs_bytes,
            "battery_pct": battery,
            "partitions": sorted(partitions),
            "data_gib": data_gib,
            "seed_logical_gib": seed_gib,
            "min_unixnu_bytes": min_unixnu,
            **existing,
        }

    # --- probes ------------------------------------------------------------
    def _detect_model(self, ctx: StepContext) -> str | None:
        """Read the model string from DT / soc0 (no Android userspace here)."""
        settings = ctx.settings
        candidates = (
            Path(settings.device_tree_model),
            Path(settings.soc0_root) / "machine",
            Path(settings.soc0_root) / "hw_platform",
        )
        for path in candidates:
            try:
                if path.is_file():
                    text = path.read_text(encoding="utf-8", errors="replace")
                    value = text.replace("\x00", " ").strip()
                    if value:
                        return value
            except OSError:
                continue
        return None

    def _detect_slot(self, ctx: StepContext) -> str | None:
        """Parse ``androidboot.slot_suffix`` out of the kernel command line."""
        try:
            cmdline = Path(ctx.settings.cmdline_path).read_text(
                encoding="utf-8", errors="replace"
            )
        except OSError:
            return None
        match = _SLOT_RE.search(cmdline)
        return match.group(1) if match else None

    def _detect_battery(self, ctx: StepContext) -> int | None:
        """Percent charge of the first power supply that looks like a battery."""
        root = Path(ctx.settings.power_supply_root)
        if not root.is_dir():
            return None
        entries = sorted(root.iterdir())
        batteries = []
        for entry in entries:
            kind = ""
            try:
                type_file = entry / "type"
                if type_file.is_file():
                    kind = type_file.read_text(encoding="utf-8", errors="replace").strip()
            except OSError:
                kind = ""
            if kind.lower() == "battery" or "bat" in entry.name.lower():
                batteries.append(entry)
        for entry in batteries or entries:
            capacity = entry / "capacity"
            try:
                if capacity.is_file():
                    return max(0, min(100, int(capacity.read_text(encoding="utf-8").strip())))
            except (OSError, ValueError):
                continue
        return None

    def _seed_capacity(self, ctx: StepContext, data_gib: int) -> tuple[int, int]:
        """Largest data-volume seed (GiB) that fits a *data_gib* ``unixnu``.

        Uses ``scripts/patch_bootimg_args.py: min_unixnu_bytes()`` -- the same
        function the host tooling uses -- instead of re-deriving the 20 GiB root
        region + blockmap + 1 GiB tail-guard arithmetic
        (``installer-prereqs.json: root_region_gib / tail_guard_gib /
        blockmap_overhead_blocks``).
        """
        helper = import_script(ctx, "patch_bootimg_args.py")
        budget = data_gib * GIB
        low, high = 1, data_gib
        best = 0
        while low <= high:
            mid = (low + high) // 2
            if helper.min_unixnu_bytes(mid * GIB) <= budget:
                best = mid
                low = mid + 1
            else:
                high = mid - 1
        if best <= 0:
            raise StepError(
                "check.capacity_too_small",
                f"{data_gib} GiB 不足以容纳 20 GiB 根区 + 数据盘窗口 + 1 GiB 尾部保护带",
                recoverable=False,
            )
        return best, helper.min_unixnu_bytes(best * GIB)

    def _existing_install(self, ctx: StepContext) -> dict[str, Any]:
        """Detect a previous installation by reading the two magics."""
        settings = ctx.settings
        device = ctx.blockdev.try_resolve(settings.unixnu_partname)
        info = {
            "unixnu_present": device is not None,
            "esp_present": ctx.blockdev.exists(settings.esp_partname),
            "shngroot_magic": False,
            "shngdata_magic": False,
        }
        if device is None:
            return info
        root_magic = str(prereq(ctx, "root_magic")).encode("ascii")
        data_magic = str(prereq(ctx, "data_magic")).encode("ascii")
        block = int(prereq(ctx, "flash_block_size_bytes"))
        data_offset = int(prereq(ctx, "shngdata_magic_offset_blocks")) * block
        try:
            info["shngroot_magic"] = read_at(device, 0, len(root_magic)) == root_magic
            info["shngdata_magic"] = (
                read_at(device, data_offset, len(data_magic)) == data_magic
            )
        except OSError as exc:
            ctx.log("warn", f"读取 {device} 魔数失败: {exc}")
        return info
