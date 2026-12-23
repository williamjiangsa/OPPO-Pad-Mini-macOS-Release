#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 9/9 ``boot`` -- finalize the boot menu, read it back, then hand over.

The project's third iron law applies here and only here: **boot-related things
are written last, and read back after writing**.  Concretely:

1. every ``path``/``initrd`` an entry references must exist on the ESP *before*
   the menu is committed (a menu pointing at a missing payload is how a device
   becomes unbootable);
2. ``[boot]`` gets ``fallback``/``max_failures``/``boot_guard_platform`` via
   ``prepare_esp_upgrade.ensure_boot_guard`` so a bad ``next`` slot falls back
   to ``stable`` automatically (``docs/DUALBOOT_GUIDE.md:133``);
3. the file is written atomically and re-read; a mismatch fails the step;
4. only then is ``UniXNU.efi`` added to persist's ``efisp/BOOTENTRIES`` -- the
   factory ``Normal Boot:ABL_normal.efi`` default is never touched, the original
   file is backed up to the ESP first, and the user confirms explicitly
   (``docs/DUALBOOT_GUIDE.md:17,102-110``; AGENTS.md requires explicit approval
   before any write under ``/mnt/vendor/persist/efisp/``).

The ``sde88``/``efisp`` *block device* is never written -- only files inside the
``persist`` filesystem, which is exactly what the official guide does.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import re
from pathlib import Path
from typing import Any

from proto.step_ids import ESP_BACKUP_RELDIR, ESP_INSTALLER_DIR, STATUS_DONE
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    ESP_SELFIMAGE_DIR,
    ESP_UNIXNU_DIR,
    INITDATA_ENTRY_ID,
    INITDATA_MARKER,
    INSTALLER_ENTRY_ID,
    UNIXNU_TOML,
    atomic_write_text,
    ensure_esp_mounted,
    esp_path,
    import_script,
    read_json,
    write_json,
)

MARKER_NAME = "boot-finalized.json"

#: Menu line appended to persist's BOOTENTRIES (docs/DUALBOOT_GUIDE.md:108).
BOOTENTRY_LINE = "macOS 27.3:UniXNU.efi"

_ENTRY_RE = re.compile(r"(?m)^\[\[entry\]\]\s*$")
_ID_RE = re.compile(r'(?m)^id\s*=\s*"([^"]*)"\s*$')
_PATH_RE = re.compile(r'(?m)^path\s*=\s*"([^"]*)"\s*$')
_INITRD_RE = re.compile(r'(?m)^initrd\s*=\s*"([^"]*)"\s*$')
_TYPE_RE = re.compile(r'(?m)^type\s*=\s*"([^"]*)"\s*$')


def menu_entries(toml_text: str) -> list[dict[str, str]]:
    """Parse ``[[entry]]`` blocks into ``{id,type,path,initrd}`` dicts.

    A deliberately tiny parser: the installer only needs the handful of keys it
    must cross-check against the filesystem, and ``tomllib`` would still not tell
    it whether the referenced files exist.
    """
    out: list[dict[str, str]] = []
    for block in _ENTRY_RE.split(toml_text)[1:]:
        # Stop at the next table header so sibling sections do not bleed in.
        body = re.split(r"(?m)^\[", block)[0]
        entry = {}
        for key, pattern in (
            ("id", _ID_RE),
            ("type", _TYPE_RE),
            ("path", _PATH_RE),
            ("initrd", _INITRD_RE),
        ):
            match = pattern.search(body)
            if match:
                entry[key] = match.group(1)
        if entry:
            out.append(entry)
    return out


def set_default_entry(toml_text: str, entry_id: str) -> str:
    """Point ``[boot] default`` at *entry_id*, inserting the key if absent."""
    lines = toml_text.splitlines(keepends=True)
    eol = "\r\n" if "\r\n" in toml_text else "\n"
    out: list[str] = []
    in_boot = False
    replaced = False
    for line in lines:
        stripped = line.strip()
        if re.fullmatch(r"\[boot\](?:\s*#.*)?", stripped):
            in_boot = True
            out.append(line)
            continue
        if stripped.startswith("["):
            if in_boot and not replaced:
                out.append(f'default = "{entry_id}"{eol}')
                replaced = True
            in_boot = False
            out.append(line)
            continue
        if in_boot and re.match(r"^default\s*=", stripped):
            out.append(f'default = "{entry_id}"{eol}')
            replaced = True
            continue
        out.append(line)
    if in_boot and not replaced:
        out.append(f'default = "{entry_id}"{eol}')
        replaced = True
    if not replaced:
        out.insert(0, f'[boot]{eol}default = "{entry_id}"{eol}{eol}')
    return "".join(out)


def add_installer_entry(toml_text: str, image_relpath: str, entry_type: str) -> str:
    """Append the resident-installer menu entry if it is not there yet."""
    if f'id = "{INSTALLER_ENTRY_ID}"' in toml_text:
        return toml_text
    suffix = "" if toml_text.endswith("\n") else "\n"
    block = "\n".join(
        [
            "",
            "[[entry]]",
            f'id = "{INSTALLER_ENTRY_ID}"',
            'title = "安装与更新（Installer）"',
            f'type = "{entry_type}"',
            f'path = "{image_relpath}"',
            "",
        ]
    )
    return toml_text + suffix + block


class BootStep(Step):
    """Commit the boot menu and report where to reboot to."""

    name = "boot"
    requires = ("esp",)

    def verify(self, ctx: StepContext) -> bool:
        """True when the finalization marker matches the committed menu."""
        try:
            ensure_esp_mounted(ctx, required=False)
        except StepError:
            return False
        marker = read_json(esp_path(ctx, ESP_INSTALLER_DIR, MARKER_NAME))
        toml_file = esp_path(ctx, ESP_UNIXNU_DIR, UNIXNU_TOML)
        if not isinstance(marker, dict) or not toml_file.is_file():
            return False
        if marker.get("slot") != ctx.settings.slot:
            return False
        text = toml_file.read_text(encoding="utf-8")
        if marker.get("default") and f'default = "{marker["default"]}"' not in text:
            return False
        missing = self._missing_referenced_files(ctx, text)
        return not missing

    def run(self, ctx: StepContext) -> dict[str, Any]:
        ensure_esp_mounted(ctx)
        toml_file = esp_path(ctx, ESP_UNIXNU_DIR, UNIXNU_TOML)
        if not toml_file.is_file():
            if ctx.extras.get("payload_skipped") or self._payload_skipped(ctx):
                ctx.log(
                    "warn",
                    "未导入 boot.img，无法生成 macOS 启动菜单；"
                    "系统镜像已写入，补齐 boot.img 后可再次进入安装环境完成",
                )
                return {"reboot_target": "android", "finalized": False, "reason": "payload_skipped"}
            raise StepError(
                "boot.menu_missing",
                f"ESP 上缺少 {UNIXNU_TOML}，无法生成启动菜单",
                recoverable=False,
            )

        helper = import_script(ctx, "prepare_esp_upgrade.py")
        text = toml_file.read_text(encoding="utf-8")

        ctx.progress(self.name, "menu", "写入双槽 Boot Guard 与默认启动项…", 0.2)
        text, _ = helper.ensure_boot_guard(
            text,
            ctx.settings.boot_guard_fallback,
            ctx.settings.boot_guard_max_failures,
            ctx.settings.boot_guard_platform,
        )
        text, _ = helper.ensure_ui_scale(text, ctx.settings.ui_scale)

        release = read_json(esp_path(ctx, ESP_SELFIMAGE_DIR, "installer-release.json"))
        if isinstance(release, dict) and release.get("image"):
            # Menu paths are relative to \EFI\UniXNU\, and ESP_SELFIMAGE_DIR
            # lives under it, so strip that prefix.
            relative = f"{ESP_SELFIMAGE_DIR}/{release['image']}"[len(ESP_UNIXNU_DIR) + 1 :]
            text = add_installer_entry(
                text, relative, str(release.get("entry_type") or ctx.settings.installer_entry_type)
            )

        default_entry = self._default_entry(ctx, text)
        text = set_default_entry(text, default_entry)

        ctx.progress(self.name, "verify", "核对菜单引用的必备文件…", 0.5)
        missing = self._missing_referenced_files(ctx, text)
        if missing:
            raise StepError(
                "boot.payload_missing",
                f"启动菜单引用的文件在 ESP 上不存在: {', '.join(missing)}；拒绝写入菜单",
                recoverable=False,
            )

        ctx.progress(self.name, "write", "写入启动菜单并回读核对…", 0.65)
        atomic_write_text(toml_file, text)
        readback = toml_file.read_text(encoding="utf-8")
        if readback != text:
            raise StepError(
                "boot.readback_mismatch",
                f"{UNIXNU_TOML} 回读内容与写入不一致，拒绝标记完成",
            )

        ctx.progress(self.name, "efisp", "接入 GBL 启动菜单…", 0.85)
        efisp = self._write_efisp_entry(ctx)

        marker = {
            "version": 1,
            "slot": ctx.settings.slot,
            "default": default_entry,
            "entries": [entry.get("id", "") for entry in menu_entries(text)],
            "efisp": efisp,
            "installer_resident": bool(isinstance(release, dict) and release.get("image")),
        }
        write_json(esp_path(ctx, ESP_INSTALLER_DIR, MARKER_NAME), marker)
        ctx.log("info", f"启动菜单已就绪，默认启动项 {default_entry}")
        return {"reboot_target": "macos", "finalized": True, **marker}

    # --- helpers --------------------------------------------------------------
    def _payload_skipped(self, ctx: StepContext) -> bool:
        """True when no kernel payload was imported (chosen skip, or skipped failure)."""
        manifest = read_json(esp_path(ctx, ESP_INSTALLER_DIR, "payload-manifest.json"))
        if isinstance(manifest, dict) and manifest.get("source") == "skip":
            return True
        if ctx.state is None:
            return False
        return (ctx.state.step("payload") or {}).get("status") != STATUS_DONE

    def _default_entry(self, ctx: StepContext, text: str) -> str:
        """One-shot init-data entry while pending, else this slot's entry.

        ``data-reset=1`` expands the data volume on first boot and must run
        exactly once; it lives on its own entry (see
        ``backend.steps.payload.add_initdata_entry``) and is only made the
        default while ``Installer/initdata.json`` says ``pending``.
        """
        slot_entry = f"macos-{ctx.settings.slot}"
        marker = read_json(esp_path(ctx, INITDATA_MARKER))
        pending = not (isinstance(marker, dict) and marker.get("state") == "done")
        if pending and f'id = "{INITDATA_ENTRY_ID}"' in text:
            return INITDATA_ENTRY_ID
        return slot_entry

    def _missing_referenced_files(self, ctx: StepContext, text: str) -> list[str]:
        """Every ``path``/``initrd`` an entry names must exist on the ESP.

        Entry paths are resolved relative to ``\\EFI\\UniXNU\\`` -- that is what
        ``unixnu.toml.template`` means by ``Payloads/...`` / ``Drivers/...``.
        """
        root = esp_path(ctx, ESP_UNIXNU_DIR)
        missing: list[str] = []
        for entry in menu_entries(text):
            if entry.get("type") in ("action", None):
                continue
            for key in ("path", "initrd"):
                relative = entry.get(key)
                if not relative:
                    continue
                target = root / relative.replace("\\", "/").lstrip("/")
                if not target.is_file():
                    missing.append(f"{entry.get('id', '?')}:{relative}")
        return missing

    def _write_efisp_entry(self, ctx: StepContext) -> dict[str, Any]:
        """Copy ``UniXNU.efi`` into persist's ``efisp/`` and append one menu line."""
        settings = ctx.settings
        if not settings.write_efisp_entry:
            return {"status": "disabled"}
        efi_source = esp_path(ctx, ESP_UNIXNU_DIR, "UniXNU.efi")
        if not efi_source.is_file():
            ctx.log("warn", "ESP 上没有 UniXNU.efi，跳过 GBL 菜单接入")
            return {"status": "no_efi"}

        confirmed = ctx.ui.ask(
            "confirm",
            "最后一步：向原厂 persist 分区的 efisp 目录加入 macOS 启动项"
            "（不改动原厂默认项 Normal Boot，原文件会先备份到 ESP）。确认继续？",
            meta={"danger": True, "confirm_hold_ms": 1500, "step": self.name},
        )
        if not confirmed:
            ctx.log("warn", "用户拒绝接入 GBL 菜单；可稍后在 macOS 或下次安装时补做")
            return {"status": "declined"}

        device = ctx.blockdev.resolve(settings.persist_partname)
        mount_point = Path(settings.persist_mount)
        mounted = ctx.runner.mount(device, mount_point, "ext4", ("rw",))
        if not mounted.ok:
            raise StepError(
                "boot.persist_mount_failed",
                f"以读写方式挂载 persist 失败: {mounted.output}",
            )
        try:
            efisp_dir = mount_point / settings.efisp_dir_relpath
            if not efisp_dir.is_dir():
                raise StepError(
                    "boot.efisp_missing",
                    f"persist 中没有 {settings.efisp_dir_relpath} 目录，GBL 环境可能未就绪",
                )
            entries_file = efisp_dir / settings.bootentries_name
            original = (
                entries_file.read_text(encoding="utf-8", errors="replace")
                if entries_file.is_file()
                else ""
            )
            backup = esp_path(ctx, ESP_BACKUP_RELDIR, "BOOTENTRIES.orig")
            if original and not backup.is_file():
                atomic_write_text(backup, original)

            efi_target = efisp_dir / "UniXNU.efi"
            efi_bytes = efi_source.read_bytes()
            if not efi_target.is_file() or efi_target.read_bytes() != efi_bytes:
                efi_target.write_bytes(efi_bytes)
            if efi_target.read_bytes() != efi_bytes:
                raise StepError(
                    "boot.efisp_write_failed", "写入 efisp/UniXNU.efi 后回读不一致"
                )

            appended = False
            if BOOTENTRY_LINE not in original:
                updated = original
                if updated and not updated.endswith("\n"):
                    updated += "\n"
                updated += BOOTENTRY_LINE + "\n"
                entries_file.write_text(updated, encoding="utf-8")
                appended = True
                if BOOTENTRY_LINE not in entries_file.read_text(
                    encoding="utf-8", errors="replace"
                ):
                    raise StepError(
                        "boot.efisp_write_failed", "追加 BOOTENTRIES 菜单项后回读失败"
                    )
            return {
                "status": "ok",
                "appended": appended,
                "entry": BOOTENTRY_LINE,
                "backup": str(backup) if backup.is_file() else None,
            }
        finally:
            ctx.runner.umount(mount_point)
