#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Helpers shared by the nine install steps.

Nothing here performs a destructive action on its own; the steps compose these
primitives.  Everything that touches an external tool goes through
``ctx.runner`` so the whole transaction is replayable offline.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import sys
from pathlib import Path
from typing import Any, Iterable, Mapping

from proto.step_ids import (
    ESP_BACKUP_RELDIR,
    ESP_INSTALLER_DIR,
    ESP_WORK_RELDIR,
)
from backend.stepcore import StepError

#: FAT32 ESP layout created by the ``esp`` step (docs/DUALBOOT_GUIDE.md:71-85).
ESP_EFI_DIR = "EFI"
ESP_BOOT_DIR = "EFI/BOOT"
ESP_UNIXNU_DIR = "EFI/UniXNU"
ESP_DRIVERS_DIR = "EFI/UniXNU/Drivers"
ESP_PAYLOADS_DIR = "EFI/UniXNU/Payloads"
ESP_SELFIMAGE_DIR = ESP_INSTALLER_DIR + "/image"

ESP_SKELETON = (
    ESP_EFI_DIR,
    ESP_BOOT_DIR,
    ESP_UNIXNU_DIR,
    ESP_DRIVERS_DIR,
    ESP_PAYLOADS_DIR,
    ESP_INSTALLER_DIR,
    ESP_WORK_RELDIR,
    ESP_BACKUP_RELDIR,
    ESP_SELFIMAGE_DIR,
)

#: The five kernel payload members, mirroring
#: ``scripts/prepare_esp_upgrade.py: PAYLOAD_FILES``.
PAYLOAD_FILES = (
    "kernel.macho",
    "kernel.macho.adt",
    "kernel.macho.vroot",
    "kernel.macho.trustcache",
    "kernel.macho.gpuaddon",
)

#: Name of the UniXNU boot menu configuration on the ESP.
UNIXNU_TOML = "unixnu.toml"

#: One-shot ``data-reset=1`` bookkeeping marker written on the ESP.
INITDATA_MARKER = ESP_INSTALLER_DIR + "/initdata.json"

#: Menu entry id carrying the one-shot ``data-reset=1`` boot-arg.
INITDATA_ENTRY_ID = "macos-initdata"

#: Menu entry id of the resident installer added by ``selfimage``.
INSTALLER_ENTRY_ID = "installer"

CHUNK = 1 << 20
GIB = 1 << 30
MIB = 1 << 20


# --- hashing / IO -----------------------------------------------------------
def sha256_file(path: str | os.PathLike[str]) -> str:
    """SHA-256 of a file, streamed (images are tens of GiB)."""
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(CHUNK), b""):
            digest.update(chunk)
    return digest.hexdigest()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_at(path: str | os.PathLike[str], offset: int, length: int) -> bytes:
    """Read *length* bytes at *offset* from a block device or stand-in file."""
    fd = os.open(str(path), os.O_RDONLY)
    try:
        return os.pread(fd, length, offset)
    finally:
        os.close(fd)


def write_at(path: str | os.PathLike[str], offset: int, data: bytes) -> int:
    """Write *data* at *offset*, fsync, and return the byte count.

    Used instead of ``dd`` for GPT commits: a single ``pwrite`` cannot be
    mis-parameterized the way ``bs=``/``seek=`` can, it works unchanged against
    ``--simulate-dev`` stand-in files, and the fsync is explicit.
    """
    fd = os.open(str(path), os.O_WRONLY)
    try:
        written = os.pwrite(fd, data, offset)
        os.fsync(fd)
    finally:
        os.close(fd)
    if written != len(data):
        raise StepError(
            "block.short_write",
            f"写入 {path} 偏移 {offset} 时只写入 {written}/{len(data)} 字节",
            recoverable=False,
        )
    return written


def atomic_write_bytes(path: str | os.PathLike[str], data: bytes) -> None:
    """``.new`` + fsync + rename, for files committed onto the ESP."""
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name + ".new")
    with open(tmp, "wb") as handle:
        handle.write(data)
        handle.flush()
        os.fsync(handle.fileno())
    os.replace(tmp, target)
    _fsync_dir(target.parent)


def atomic_write_text(path: str | os.PathLike[str], text: str) -> None:
    atomic_write_bytes(path, text.encode("utf-8"))


def atomic_copy(src: str | os.PathLike[str], dst: str | os.PathLike[str]) -> str:
    """Copy *src* to *dst* via ``.new`` + rename; returns the SHA-256.

    The digest is computed from what was *read back* off the destination, which
    is the whole point on FAT32 over UFS.
    """
    source = Path(src)
    target = Path(dst)
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name + ".new")
    digest = hashlib.sha256()
    with source.open("rb") as reader, tmp.open("wb") as writer:
        for chunk in iter(lambda: reader.read(CHUNK), b""):
            digest.update(chunk)
            writer.write(chunk)
        writer.flush()
        os.fsync(writer.fileno())
    expected = digest.hexdigest()
    actual = sha256_file(tmp)
    if actual != expected:
        tmp.unlink(missing_ok=True)
        raise StepError(
            "esp.readback_mismatch",
            f"复制 {source.name} 到 ESP 后回读哈希不符（{actual} != {expected}）",
        )
    os.replace(tmp, target)
    _fsync_dir(target.parent)
    return expected


def _fsync_dir(path: Path) -> None:
    try:
        fd = os.open(str(path), os.O_RDONLY)
    except OSError:
        return
    try:
        os.fsync(fd)
    except OSError:
        pass
    finally:
        os.close(fd)


def copy_device_bytes(
    src: str | os.PathLike[str], size: int, dst: str | os.PathLike[str]
) -> str:
    """Stream *size* bytes from a block device into a file; returns the SHA-256.

    Streaming matters here: the installer runs from a RAM-backed initramfs, so
    slurping a 128 MiB partition into a bytes object to write it back out could
    exhaust memory on a device that is mid-install.
    """
    target = Path(dst)
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name + ".new")
    digest = hashlib.sha256()
    remaining = size
    fd = os.open(str(src), os.O_RDONLY)
    try:
        with tmp.open("wb") as writer:
            offset = 0
            while remaining > 0:
                chunk = os.pread(fd, min(CHUNK, remaining), offset)
                if not chunk:
                    break
                digest.update(chunk)
                writer.write(chunk)
                offset += len(chunk)
                remaining -= len(chunk)
            writer.flush()
            os.fsync(writer.fileno())
    finally:
        os.close(fd)
    os.replace(tmp, target)
    _fsync_dir(target.parent)
    return digest.hexdigest()


def read_json(path: str | os.PathLike[str], default: Any = None) -> Any:
    """Parse JSON, returning *default* on any read/parse failure."""
    try:
        return json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return default


def write_json(path: str | os.PathLike[str], doc: Any) -> None:
    atomic_write_text(path, json.dumps(doc, ensure_ascii=False, sort_keys=True, indent=2) + "\n")


# --- prereqs ----------------------------------------------------------------
def load_prereqs(ctx: Any) -> dict[str, Any]:
    """Load ``installer-prereqs.json`` once per run and cache it on *ctx*.

    The file is 41 thresholds/identifiers transcribed from
    ``scripts/check_prereqs.sh`` with per-entry ``source`` line numbers; values
    are stored as ``{"value": ..., "source": "check_prereqs.sh:NNN"}``.
    """
    cached = ctx.extras.get("prereqs")
    if cached is not None:
        return cached
    settings = ctx.settings
    path = Path(settings.prereqs_path) if settings and settings.prereqs_path else None
    if path is None or not path.is_file():
        raise StepError(
            "check.prereqs_missing",
            f"缺少装机前提配置 installer-prereqs.json（查找位置: {path or '未配置'}）",
            recoverable=False,
        )
    doc = read_json(path)
    if not isinstance(doc, dict) or not doc:
        raise StepError(
            "check.prereqs_invalid", f"{path} 不是合法的前提配置对象", recoverable=False
        )
    ctx.extras["prereqs"] = doc
    return doc


def prereq(ctx: Any, key: str, default: Any = None) -> Any:
    """Return one prereq value (unwrapping the ``{"value": ...}`` envelope)."""
    doc = load_prereqs(ctx)
    entry = doc.get(key)
    if entry is None:
        if default is not None:
            return default
        raise StepError(
            "check.prereqs_invalid", f"installer-prereqs.json 缺少键 {key}", recoverable=False
        )
    return entry.get("value", entry) if isinstance(entry, dict) else entry


# --- repo helper imports ----------------------------------------------------
def import_script(ctx: Any, filename: str, module_name: str | None = None) -> Any:
    """Import one of the reused ``scripts/*.py`` helpers by path.

    They are plain stdlib modules staged into the initramfs; importing them
    keeps a single implementation of the pin/TOML/boot-image logic shared with
    the host-side tooling instead of a transcribed copy.
    """
    settings = ctx.settings
    path = settings.script(filename) if settings else Path(filename)
    cache_key = f"module:{filename}"
    cached = ctx.extras.get(cache_key)
    if cached is not None:
        return cached
    if not Path(path).is_file():
        raise StepError(
            "step.helper_missing",
            f"镜像中缺少辅助脚本 {path}",
            recoverable=False,
        )
    name = module_name or ("opd_" + Path(filename).stem)
    spec = importlib.util.spec_from_file_location(name, str(path))
    if spec is None or spec.loader is None:
        raise StepError("step.helper_missing", f"无法加载 {path}", recoverable=False)
    module = importlib.util.module_from_spec(spec)
    sys.modules.setdefault(name, module)
    try:
        spec.loader.exec_module(module)
    except Exception as exc:  # noqa: BLE001 - surfaces as a step error
        raise StepError(
            "step.helper_missing", f"加载 {path} 失败: {type(exc).__name__}: {exc}", recoverable=False
        ) from exc
    ctx.extras[cache_key] = module
    return module


# --- ESP --------------------------------------------------------------------
def esp_root(ctx: Any) -> Path:
    """Mountpoint of the ESP (p17)."""
    if ctx.esp_mount is not None:
        return Path(ctx.esp_mount)
    return Path(ctx.settings.esp_mount) if ctx.settings else Path("/mnt/esp")


def esp_path(ctx: Any, *relative: str) -> Path:
    """Join a path under the ESP mountpoint."""
    return esp_root(ctx).joinpath(*relative)


def ensure_esp_mounted(ctx: Any, *, required: bool = True) -> Path:
    """Mount p17 at the configured mountpoint if it is not mounted yet.

    Mounting is idempotent and non-destructive, which is why ``verify()`` of the
    post-``esp`` steps is allowed to call it even though verifies are otherwise
    side-effect free: without it they could not see their own artefacts after a
    power cycle.
    """
    mount_point = esp_root(ctx)
    if (mount_point / ESP_UNIXNU_DIR).is_dir() or (mount_point / ESP_INSTALLER_DIR).is_dir():
        ctx.esp_mount = mount_point
        return mount_point
    device = ctx.blockdev.try_resolve(ctx.settings.esp_partname)
    if device is None:
        if required:
            raise StepError(
                "esp.not_found",
                f"未找到 ESP 分区 {ctx.settings.esp_partname}，无法挂载",
                recoverable=False,
            )
        return mount_point
    result = ctx.runner.mount(device, mount_point, "vfat", ("rw", "noatime"))
    if not result.ok and required:
        raise StepError(
            "esp.mount_failed",
            f"挂载 ESP {device} 到 {mount_point} 失败: {result.output}",
        )
    ctx.esp_mount = mount_point
    return mount_point


def esp_ready(ctx: Any) -> bool:
    """True iff the ESP is mounted and carries the installer skeleton."""
    try:
        root = ensure_esp_mounted(ctx, required=False)
    except StepError:
        return False
    return (root / ESP_UNIXNU_DIR).is_dir() and (root / ESP_INSTALLER_DIR).is_dir()


# --- misc -------------------------------------------------------------------
def human_bytes(value: int) -> str:
    """Format a byte count the way the install log and UI expect."""
    if value >= GIB:
        return f"{value / GIB:.2f} GiB"
    if value >= MIB:
        return f"{value / MIB:.2f} MiB"
    return f"{value} B"


def first_existing(paths: Iterable[str | os.PathLike[str]]) -> Path | None:
    """Return the first path in *paths* that exists as a file."""
    for candidate in paths:
        path = Path(candidate)
        if path.is_file():
            return path
    return None


def require_config(ctx: Any, key: str) -> Any:
    """Fetch a required ``state.json.config`` value."""
    value = (ctx.config or {}).get(key)
    if value in (None, ""):
        raise StepError(
            "step.config_missing",
            f"安装配置缺少必填项 {key}（UI 的 start.config 未提供）",
            recoverable=False,
        )
    return value


def manifest_entry(path: Path) -> dict[str, Any]:
    """``{name, size, sha256}`` record used by the firmware/payload manifests."""
    return {"name": path.name, "size": path.stat().st_size, "sha256": sha256_file(path)}


def verify_manifest(root: Path, manifest: Mapping[str, Any]) -> bool:
    """Re-check every entry of a manifest against the files on disk."""
    files = manifest.get("files")
    if not isinstance(files, list) or not files:
        return False
    for entry in files:
        if not isinstance(entry, dict):
            return False
        target = root / str(entry.get("name", ""))
        if not target.is_file():
            return False
        if target.stat().st_size != entry.get("size"):
            return False
        if sha256_file(target) != entry.get("sha256"):
            return False
    return True


# --- GPT planning -----------------------------------------------------------
def gpt_planner(ctx: Any) -> Any:
    """Return (and cache) the GPT planner for this run."""
    cached = ctx.extras.get("gpt_planner")
    if cached is not None:
        return cached
    from backend.gptplan import make_planner

    planner = make_planner(ctx.settings, bool(ctx.simulate))
    ctx.extras["gpt_planner"] = planner
    return planner


def gpt_plan(ctx: Any, *, refresh: bool = False) -> Any:
    """Compute (and cache) the partition-table plan for the chosen tier.

    Pure computation: reads the current table and returns the proposed one.
    Both ``probe`` (for the F2FS block ceiling) and ``gpt`` (for the commit)
    call this, so the shrink limit and the table that gets written can never
    disagree.
    """
    cached = ctx.extras.get("gpt_plan")
    if cached is not None and not refresh:
        return cached
    settings = ctx.settings
    disk = ctx.blockdev.disk_of(settings.disk_partname)
    total_bytes = ctx.blockdev.disk_size_bytes(settings.disk_partname)
    data_gib = int(require_config(ctx, "data_gib"))
    plan = gpt_planner(ctx).plan(disk, settings.sector_bytes, total_bytes, data_gib)
    ctx.extras["gpt_plan"] = plan
    return plan
