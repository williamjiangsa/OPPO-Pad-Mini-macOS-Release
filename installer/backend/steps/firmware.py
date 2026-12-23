#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 6/9 ``firmware`` -- extract the seven vendor blobs from this device.

Compliance shape, identical to ``scripts/extract_vendor_fw.sh``: every byte
comes off the tablet's own partitions and is staged onto the tablet's own ESP.
Nothing is downloaded and nothing is redistributed.  The only difference is the
access path: no Root ADB, instead read-only mounts of ``persist`` (ext4) and of
the ``vendor``/``odm`` images unpacked from ``super`` (erofs, built into GKI).

The seven files and their source paths are transcribed from the shell script and
kept here as one table -- see :data:`FIRMWARE_TABLE`, each row annotated with the
``extract_vendor_fw.sh`` line it came from.

Pin policy, deliberately different from the build-time gate: a digest that is
not in ``board/opd2515/configs/*.pins`` is a **warning, not a failure**.  Pins
track specific ColorOS builds (``video-firmware.pins`` already lists two), and a
newer OTA legitimately ships a different blob; blocking the install over it
would strand users for no safety gain, since these blobs are only ever consumed
by this device's own drivers.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import shutil
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from proto.step_ids import ESP_WORK_RELDIR
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    atomic_copy,
    ensure_esp_mounted,
    esp_path,
    import_script,
    manifest_entry,
    read_json,
    verify_manifest,
    write_json,
)


@dataclass(frozen=True)
class FirmwareFile:
    """One extracted blob: where it comes from and which pin manifest covers it."""

    name: str
    source: str
    """``vendor_firmware`` | ``odm_wifi`` | ``packed_registry``."""
    pins_file: str
    pins_key: str
    note: str


#: The seven runtime blobs, transcribed from scripts/extract_vendor_fw.sh.
FIRMWARE_TABLE: tuple[FirmwareFile, ...] = (
    FirmwareFile(
        "vpu40_1v.mbn",
        "vendor_firmware",
        "video-firmware.pins",
        "video-firmware/vpu40_1v.mbn",
        "Iris 4 video firmware (extract_vendor_fw.sh:70)",
    ),
    FirmwareFile(
        "gen80900_gmu.bin",
        "vendor_firmware",
        "gpu-firmware.pins",
        "gpu-firmware/gen80900_gmu.bin",
        "Adreno 829 GMU CM3 firmware (extract_vendor_fw.sh:118)",
    ),
    FirmwareFile(
        "gen80900_sqe.fw",
        "vendor_firmware",
        "gpu-firmware.pins",
        "gpu-firmware/gen80900_sqe.fw",
        "Adreno 829 SQE microcode (extract_vendor_fw.sh:118)",
    ),
    FirmwareFile(
        "gen80900_zap.mbn",
        "vendor_firmware",
        "gpu-firmware.pins",
        "gpu-firmware/gen80900_zap.mbn",
        "Adreno 829 ZAP shader (extract_vendor_fw.sh:118)",
    ),
    FirmwareFile(
        "bdwlan.elf",
        "odm_wifi",
        "wifi-bdf.pins",
        "wifi-bdf/bdwlan.elf",
        "WCN7750 board data file (extract_vendor_fw.sh:128)",
    ),
    FirmwareFile(
        "regdb.bin",
        "odm_wifi",
        "wifi-bdf.pins",
        "wifi-bdf/regdb.bin",
        "WCN7750 regulatory database (extract_vendor_fw.sh:128)",
    ),
    FirmwareFile(
        "sensors_registry.bin",
        "packed_registry",
        "sensors-registry.pins",
        "sensors-registry/sensors_registry.bin",
        "ADSP SSC registry packed by pack_sensors_registry.py (extract_vendor_fw.sh:104-107)",
    ),
)

#: Relative path of the WCN7750 BDF directory inside the mounted ``odm`` image
#: (``/odm/etc/wifi/wcn7750`` on a live Android, extract_vendor_fw.sh:128).
ODM_WIFI_RELDIR = "etc/wifi/wcn7750"

#: Capture-tree layout consumed by ``scripts/pack_sensors_registry.py``
#: (``--capture-root``), mirroring extract_vendor_fw.sh:66.
REGISTRY_CAPTURE_DIRS = (
    "soc0",
    "vendor/etc",
    "odm/etc",
    "mnt/vendor/persist/sensors",
)

MANIFEST_NAME = "firmware-manifest.json"


class FirmwareStep(Step):
    """Mount read-only, extract seven files, pin-check, stage onto the ESP."""

    name = "firmware"
    requires = ("esp",)

    def verify(self, ctx: StepContext) -> bool:
        """True when all seven staged files still match the staged manifest."""
        try:
            ensure_esp_mounted(ctx, required=False)
        except StepError:
            return False
        work = esp_path(ctx, ESP_WORK_RELDIR)
        manifest = read_json(work / MANIFEST_NAME)
        if not isinstance(manifest, dict):
            return False
        names = {entry.get("name") for entry in manifest.get("files", []) if isinstance(entry, dict)}
        if names != {item.name for item in FIRMWARE_TABLE}:
            return False
        return verify_manifest(work, manifest)

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        ensure_esp_mounted(ctx)
        work = esp_path(ctx, ESP_WORK_RELDIR)
        work.mkdir(parents=True, exist_ok=True)
        staging = Path(ctx.workdir) / "firmware"
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)
        staging.mkdir(parents=True, exist_ok=True)

        mounted: list[Path] = []
        try:
            ctx.progress(self.name, "mount", "只读挂载 persist…", 0.1)
            persist = self._mount_persist(ctx)
            mounted.append(persist)

            ctx.progress(self.name, "extract", "解包 super 并只读挂载 vendor/odm…", 0.25)
            vendor, odm = self._mount_vendor_odm(ctx)
            mounted.extend([p for p in (vendor, odm) if p is not None])

            ctx.progress(self.name, "extract", "提取固件文件…", 0.5)
            collected = self._collect(ctx, staging, vendor, odm, persist)

            ctx.progress(self.name, "verify", "校验固件 SHA-256 pin…", 0.8)
            pin_report = self._check_pins(ctx, collected)

            ctx.progress(self.name, "write", "暂存固件到 ESP work/…", 0.9)
            entries = []
            for item in FIRMWARE_TABLE:
                source = collected[item.name]
                atomic_copy(source, work / item.name)
                entries.append(manifest_entry(work / item.name))
            manifest = {
                "version": 1,
                "files": entries,
                "pins": pin_report,
                "note": "由 OPDTouchControl 首启时拷贝到 /Users/macos/Library/Firmware/",
            }
            write_json(work / MANIFEST_NAME, manifest)
        finally:
            for point in reversed(mounted):
                ctx.runner.umount(point)
            shutil.rmtree(staging, ignore_errors=True)

        unpinned = [name for name, ok in pin_report.items() if ok is False]
        if unpinned:
            ctx.log(
                "warn",
                f"以下固件的 SHA-256 不在 pins 清单内（新/旧 ColorOS 版本属正常）：{', '.join(unpinned)}",
            )
        ctx.log("info", f"已提取 {len(entries)} 个厂商固件到 ESP work/")
        return {"files": entries, "pins": pin_report, "work_dir": str(work)}

    # --- mounts -------------------------------------------------------------
    def _mount_persist(self, ctx: StepContext) -> Path:
        settings = ctx.settings
        device = ctx.blockdev.resolve(settings.persist_partname)
        target = Path(settings.persist_mount)
        result = ctx.runner.mount(device, target, "ext4", ("ro",))
        if not result.ok:
            # A dirty journal is common on a yanked-power device; `noload`
            # mirrors what the shell script's read-only pull effectively did.
            result = ctx.runner.mount(device, target, "ext4", ("ro", "noload"))
            ctx.log("warn", "persist 以 ro 挂载失败，已回退 ro,noload")
        if not result.ok:
            raise StepError(
                "firmware.mount_failed", f"只读挂载 persist 失败: {result.output}"
            )
        return target

    def _mount_vendor_odm(self, ctx: StepContext) -> tuple[Path | None, Path | None]:
        """``lpunpack`` the dynamic partitions out of ``super`` and mount them ro."""
        settings = ctx.settings
        super_device = ctx.blockdev.try_resolve(settings.super_partname)
        if super_device is None:
            ctx.log("warn", "未找到 super 分区，跳过 vendor/odm 提取")
            return None, None
        out_dir = Path(ctx.workdir) / "super"
        out_dir.mkdir(parents=True, exist_ok=True)
        result = ctx.runner.run(
            [settings.lpunpack, "--partition=vendor", "--partition=odm", str(super_device), str(out_dir)],
            timeout=1800.0,
        )
        if not result.ok:
            raise StepError(
                "firmware.lpunpack_failed",
                f"lpunpack 解包 super 失败: {result.output}",
            )
        vendor_img = out_dir / "vendor.img"
        odm_img = out_dir / "odm.img"
        vendor_point: Path | None = None
        odm_point: Path | None = None
        if vendor_img.is_file():
            vendor_point = Path(settings.vendor_mount)
            mounted = ctx.runner.mount(vendor_img, vendor_point, "erofs", ("ro",))
            if not mounted.ok:
                raise StepError(
                    "firmware.mount_failed", f"只读挂载 vendor 失败: {mounted.output}"
                )
        if odm_img.is_file():
            odm_point = Path(settings.odm_mount)
            mounted = ctx.runner.mount(odm_img, odm_point, "erofs", ("ro",))
            if not mounted.ok:
                raise StepError(
                    "firmware.mount_failed", f"只读挂载 odm 失败: {mounted.output}"
                )
        return vendor_point, odm_point

    # --- extraction ----------------------------------------------------------
    def _collect(
        self,
        ctx: StepContext,
        staging: Path,
        vendor: Path | None,
        odm: Path | None,
        persist: Path,
    ) -> dict[str, Path]:
        """Copy the seven blobs into *staging*, raising on anything missing."""
        out: dict[str, Path] = {}
        for item in FIRMWARE_TABLE:
            if item.source == "vendor_firmware":
                source = self._find_vendor_firmware(ctx, vendor, item.name)
            elif item.source == "odm_wifi":
                source = self._find_odm_wifi(odm, item.name)
            else:
                out[item.name] = self._pack_registry(ctx, staging, vendor, odm, persist)
                continue
            if source is None:
                raise StepError(
                    "firmware.file_missing",
                    f"未能在本机找到 {item.name}（{item.note}）",
                )
            target = staging / item.name
            shutil.copy2(source, target)
            out[item.name] = target
        return out

    def _find_vendor_firmware(
        self, ctx: StepContext, vendor: Path | None, name: str
    ) -> Path | None:
        """Search the configured firmware directories in order."""
        candidates: list[Path] = [Path(d) / name for d in ctx.settings.firmware_dirs]
        if vendor is not None:
            candidates += [
                vendor / "firmware" / name,
                vendor / "firmware_mnt" / "image" / name,
            ]
        for candidate in candidates:
            if candidate.is_file():
                return candidate
        return None

    def _find_odm_wifi(self, odm: Path | None, name: str) -> Path | None:
        if odm is None:
            return None
        candidate = odm / ODM_WIFI_RELDIR / name
        return candidate if candidate.is_file() else None

    def _pack_registry(
        self,
        ctx: StepContext,
        staging: Path,
        vendor: Path | None,
        odm: Path | None,
        persist: Path,
    ) -> Path:
        """Build ``sensors_registry.bin`` with ``scripts/pack_sensors_registry.py``.

        The capture tree it expects is assembled exactly as
        ``extract_vendor_fw.sh:66,102-107`` does, from this device's own
        ``/sys/devices/soc0``, ``vendor/etc/sensors``, ``odm/etc/sensor`` and
        ``persist/sensors/registry``.
        """
        settings = ctx.settings
        capture = staging / "capture"
        for relative in REGISTRY_CAPTURE_DIRS:
            (capture / relative).mkdir(parents=True, exist_ok=True)
        soc0 = Path(settings.soc0_root)
        if soc0.is_dir():
            for entry in soc0.iterdir():
                if entry.is_file():
                    try:
                        shutil.copy2(entry, capture / "soc0" / entry.name)
                    except OSError:
                        continue
        if vendor is not None and (vendor / "etc" / "sensors").is_dir():
            shutil.copytree(
                vendor / "etc" / "sensors", capture / "vendor/etc/sensors", dirs_exist_ok=True
            )
        if odm is not None and (odm / "etc" / "sensor").is_dir():
            shutil.copytree(
                odm / "etc" / "sensor", capture / "odm/etc/sensor", dirs_exist_ok=True
            )
        registry = persist / "sensors" / "registry"
        if registry.is_dir():
            shutil.copytree(
                registry, capture / "mnt/vendor/persist/sensors/registry", dirs_exist_ok=True
            )
        out_path = staging / "sensors_registry.bin"
        script = settings.script("pack_sensors_registry.py")
        result = ctx.runner.run(
            [settings.python, str(script), "--capture-root", str(capture), "--out", str(out_path)],
            timeout=600.0,
        )
        if not result.ok or not out_path.is_file():
            raise StepError(
                "firmware.registry_pack_failed",
                f"pack_sensors_registry.py 失败: {result.output}",
            )
        return out_path

    # --- pins ----------------------------------------------------------------
    def _check_pins(self, ctx: StepContext, collected: dict[str, Path]) -> dict[str, Any]:
        """Compare each blob against its ``*.pins`` manifest (warn-only)."""
        helper = import_script(ctx, "firmware_pins.py")
        report: dict[str, Any] = {}
        for item in FIRMWARE_TABLE:
            pins_path = ctx.settings.pins_file(item.pins_file)
            if not pins_path.is_file():
                report[item.name] = None
                continue
            try:
                pins = helper.read_pins(Path(pins_path))
                digest, size = helper.fingerprint_file(collected[item.name])
                report[item.name] = bool(
                    helper.matches_pin(pins.get(item.pins_key, []), digest, size)
                )
            except Exception as exc:  # noqa: BLE001 - pins are advisory here
                ctx.log("warn", f"读取 {pins_path.name} 失败: {type(exc).__name__}: {exc}")
                report[item.name] = None
        return report
