#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Static, environment-dependent knobs for the installer backend.

Everything a step needs to know about *where things are* (tool names, helper
script paths, partition names, mountpoints, credentials) lives here instead of
being hard-coded inside the steps, so that:

* the initramfs build can relocate helpers without touching step logic;
* host unit tests can point every path at a temporary directory;
* the UI/user-supplied bits (GitHub client id, installer.img source) stay out
  of the protocol and out of ``state.json``.

Loaded from an optional JSON file (``installerd --settings FILE``) layered over
the defaults below.  **Secrets never go here**: the GitHub token exists only in
memory inside the ``payload`` step.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import json
import os
from dataclasses import asdict, dataclass, field, fields
from pathlib import Path
from typing import Any, Mapping

#: Where the initramfs stages the repo helper scripts it reuses verbatim
#: (``build_shngroot.py``, ``firmware_pins.py``, ``pack_sensors_registry.py``,
#: ``prepare_esp_upgrade.py``, ``patch_bootimg_args.py``, ``extract_esp_kit.py``).
#: Must match ``installer/build/initramfs/manifest.txt`` ``/opt/scripts/`` dests.
DEFAULT_SCRIPTS_DIR = "/opt/scripts"

#: Where the initramfs stages non-script data files (pins, prereqs, upstream
#: ``gpt.py`` from UniXNU ``scripts/dual_sys/``).
DEFAULT_SHARE_DIR = "/usr/lib/installer"


@dataclass
class InstallerSettings:
    """Resolved paths and thresholds for one installerd run."""

    # --- helper locations --------------------------------------------------
    scripts_dir: str = DEFAULT_SCRIPTS_DIR
    share_dir: str = DEFAULT_SHARE_DIR
    prereqs_path: str = ""
    """``board/opd2515/configs/installer-prereqs.json`` (41 thresholds copied
    from ``check_prereqs.sh`` with per-entry source line numbers)."""
    gpt_module_path: str = ""
    """Upstream UniXNU ``scripts/dual_sys/gpt.py``; empty = use the simulated
    planner (only legal together with ``--simulate-dev``)."""
    pins_dir: str = ""
    """``board/opd2515/configs`` holding ``*.pins`` firmware manifests."""

    # --- external tools ----------------------------------------------------
    f2fs_shrink: str = "f2fs-shrink"
    sgdisk: str = "sgdisk"
    mkfs_vfat: str = "mkfs.vfat"
    mkfs_f2fs: str = "mkfs.f2fs"
    partprobe: str = "partprobe"
    lpunpack: str = "lpunpack"
    dmsetup: str = "dmsetup"
    mcopy: str = "mcopy"
    mtype: str = "mtype"
    python: str = "python3"

    # --- partitions & mountpoints -----------------------------------------
    disk_partname: str = "userdata"
    """Partition used to locate the whole disk that carries the GPT."""
    userdata_partname: str = "userdata"
    unixnu_partname: str = "unixnu"
    esp_partname: str = "unixnu_esp"
    super_partname: str = "super"
    persist_partname: str = "persist"
    esp_mount: str = "/mnt/esp"
    persist_mount: str = "/mnt/persist"
    vendor_mount: str = "/mnt/vendor_ro"
    odm_mount: str = "/mnt/odm_ro"
    sector_bytes: int = 4096
    """OPD2515 UFS logical sector size (docs/FIRST_TIME_INSTALL.md:102)."""
    esp_size_mib: int = 512
    """p17 size carved from p16's tail (docs/DUALBOOT_GUIDE.md:28)."""

    # --- GPT type codes ----------------------------------------------------
    esp_type_code: str = "0700"
    """p17 MUST be 0700 Microsoft Basic Data, NEVER EF00 -- an EF00 on LUN0
    would pre-empt the factory LUN4 ``efisp`` scan (docs/DUALBOOT_GUIDE.md:14)."""
    unixnu_type_code: str = "0700"
    """p16 type code applied via ``sgdisk -t``.  NOTE the divergence: upstream
    ``gpt.py split()`` leaves p16 at the generic Linux filesystem GUID and
    docs/DUALBOOT_GUIDE.md:27 lists p16's type as "unchanged"; forcing 0700 here
    is this project's decision.  Set to "" to keep whatever ``gpt.py`` wrote."""

    # --- sysfs roots (overridden in simulation) ----------------------------
    power_supply_root: str = "/sys/class/power_supply"
    soc0_root: str = "/sys/devices/soc0"
    cmdline_path: str = "/proc/cmdline"
    device_tree_model: str = "/proc/device-tree/model"
    firmware_dirs: tuple[str, ...] = ("/vendor/firmware", "/vendor/firmware_mnt/image")
    """Searched in order, mirroring scripts/extract_vendor_fw.sh:70."""

    # --- thresholds --------------------------------------------------------
    battery_min_pct: int = 30
    """Custom gate: check_prereqs.sh has no battery probe (it runs on the host),
    so the tablet-side installer defines its own floor."""
    boot_img_min_bytes: int = 100 * 1024 * 1024
    boot_img_max_bytes: int = 256 * 1024 * 1024
    """Gate D upper bound for a GBL-loadable image (preflight_audit.py:1190)."""
    boot_img_expected_mib: int = 184
    """check_prereqs.sh:287 reference size; deviation is a warning, not a fail."""

    # --- payload / slot ----------------------------------------------------
    slot: str = "stable"
    """Which dual-slot kernel slot the payload is written to."""
    github_client_id: str = ""
    github_repo: str = ""
    """``owner/name`` of the user's OWN private repo holding the CI artifact."""
    github_artifact_name: str = "opd2515-boot-img"
    github_artifact_member: str = ""
    """Member inside the artifact zip; empty = pick the single/boot.img member."""
    usb_search_dirs: tuple[str, ...] = ("/mnt/usb", "/media", "/mnt")

    # --- self image --------------------------------------------------------
    self_image_source: str = ""
    """Path or https:// URL of installer.img to park on the ESP.  Empty = skip
    the ``selfimage`` step with a warning."""
    self_image_sha256: str = ""
    self_image_version: str = ""

    # --- boot finalization -------------------------------------------------
    write_efisp_entry: bool = True
    """Append ``UniXNU.efi`` to persist's ``efisp/BOOTENTRIES`` so the tablet
    boots untethered (docs/DUALBOOT_GUIDE.md:18); always user-confirmed."""
    efisp_dir_relpath: str = "efisp"
    bootentries_name: str = "BOOTENTRIES"
    boot_guard_fallback: str = "macos-stable"
    boot_guard_max_failures: int = 2
    boot_guard_platform: str = "qcom-sm8845"
    ui_scale: int = 4
    installer_entry_type: str = "efi"
    """UniXNU menu entry type used for the resident installer.  The shipped
    template only exercises ``xnu`` and ``action``; this needs upstream
    confirmation, which is why ``selfimage`` is skippable."""

    extra: dict[str, Any] = field(default_factory=dict)

    # --- construction ------------------------------------------------------
    @classmethod
    def load(
        cls,
        path: str | os.PathLike[str] | None = None,
        overrides: Mapping[str, Any] | None = None,
    ) -> "InstallerSettings":
        """Build settings from an optional JSON file plus explicit overrides.

        Unknown JSON keys are kept in :attr:`extra` rather than rejected, so an
        older backend can still boot a newer image's settings file.
        """
        data: dict[str, Any] = {}
        if path:
            raw = Path(path).read_text(encoding="utf-8")
            loaded = json.loads(raw)
            if not isinstance(loaded, dict):
                raise ValueError(f"{path}: settings root must be a JSON object")
            data.update(loaded)
        if overrides:
            data.update({k: v for k, v in overrides.items() if v is not None})

        known = {f.name: f for f in fields(cls)}
        kwargs: dict[str, Any] = {}
        unknown: dict[str, Any] = {}
        for key, value in data.items():
            spec = known.get(key)
            if spec is None or key == "extra":
                unknown[key] = value
                continue
            if spec.type == "tuple[str, ...]" and isinstance(value, list):
                value = tuple(str(v) for v in value)
            kwargs[key] = value
        out = cls(**kwargs)
        out.extra.update(unknown)
        return out

    def as_dict(self) -> dict[str, Any]:
        """JSON-serializable snapshot (safe to log: holds no secrets)."""
        return asdict(self)

    # --- derived paths -----------------------------------------------------
    def script(self, name: str) -> Path:
        """Absolute path of a reused repo helper script."""
        return Path(self.scripts_dir) / name

    def share(self, name: str) -> Path:
        """Absolute path of a staged data file."""
        return Path(self.share_dir) / name

    @property
    def esp_mount_path(self) -> Path:
        return Path(self.esp_mount)

    def pins_file(self, name: str) -> Path:
        """Path of a ``*.pins`` manifest (empty ``pins_dir`` -> share dir)."""
        base = Path(self.pins_dir) if self.pins_dir else Path(self.share_dir)
        return base / name
