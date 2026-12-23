#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 7/9 ``payload`` -- import the user's own boot.img and split it onto the ESP.

``out/opd2515-stage6b.img`` carries Apple closed-source payload, Qualcomm/OPPO
proprietary firmware and a GPL-2.0-only combined kernel, and its build requires
macOS + Xcode (``README.md:190``, ``docs/BUILD_FROM_SOURCE.md:261``).  It can
therefore never be shipped inside a public installer image.  It is modelled as a
**user-supplied external input** with three sources:

``github``
    GitHub Device Flow login, then pull the artifact from the user's *own*
    private repository.  Fetching one's own private artifact is not
    redistribution.  Requires ``settings.github_client_id`` and
    ``settings.github_repo``; without them the option is withheld.
``usb``
    A ``.img`` picked from a mounted USB-OTG stick.
``skip``
    Install the system image now and import the kernel later.  The tablet is
    not bootable into macOS until a later run supplies one.

Splitting reuses ``scripts/prepare_esp_upgrade.py`` *functions* (boot header
parsing, ``args`` extraction, slot-TOML patching) rather than a transcribed
copy.  The FAT32 member extraction is re-done here through ``ctx.runner`` --
``prepare_esp_upgrade.extract_from_fat32`` shells out to mtools itself, which
would be untestable and unsimulatable from inside the installer.
``scripts/extract_esp_kit.py`` has no importable logic (everything lives in its
``main()``), so only its ``::/EFI`` layout convention is followed here.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import re
import shutil
from pathlib import Path
from typing import Any

from proto.step_ids import ESP_INSTALLER_DIR
from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    INITDATA_ENTRY_ID,
    INITDATA_MARKER,
    MIB,
    PAYLOAD_FILES,
    UNIXNU_TOML,
    ESP_BOOT_DIR,
    ESP_DRIVERS_DIR,
    ESP_PAYLOADS_DIR,
    ESP_UNIXNU_DIR,
    atomic_copy,
    atomic_write_text,
    ensure_esp_mounted,
    esp_path,
    human_bytes,
    import_script,
    manifest_entry,
    read_json,
    sha256_file,
    verify_manifest,
    write_json,
)

#: FAT32 members pulled out of the boot.img ramdisk, mapped to local names.
FAT_MEMBERS = {
    "EFI/UniXNU/UniXNU.efi": "UniXNU.efi",
    "EFI/BOOT/BOOTAA64.EFI": "BOOTAA64.EFI",
    "EFI/UniXNU/Drivers/DarwinBoot.efi": "DarwinBoot.efi",
    "EFI/UniXNU/Payloads/scratch-data.img": "scratch-data.img",
    **{f"EFI/UniXNU/Payloads/{name}": name for name in PAYLOAD_FILES},
}

#: ``unixnu.toml`` inside the ramdisk, read for the exact kernel ``args``.
FAT_TOML_MEMBER = "EFI/UniXNU/unixnu.toml"

MANIFEST_NAME = "payload-manifest.json"
KERNEL_ARGS_NAME = "kernel-args.txt"

#: Android boot image magic (``prepare_esp_upgrade.extract_ramdisk_bytes``).
BOOT_MAGIC = b"ANDROID!"

_ENTRY_SPLIT_RE = re.compile(r"(?m)^\[\[entry\]\]\s*$")


class PayloadStep(Step):
    """Import boot.img, split its ESP kit, write the slot's boot menu."""

    name = "payload"
    requires = ("esp",)

    def verify(self, ctx: StepContext) -> bool:
        """True when this slot's payload kit is already staged and intact."""
        try:
            ensure_esp_mounted(ctx, required=False)
        except StepError:
            return False
        manifest = read_json(esp_path(ctx, ESP_INSTALLER_DIR, MANIFEST_NAME))
        if not isinstance(manifest, dict):
            return False
        if manifest.get("slot") != ctx.settings.slot:
            return False
        if manifest.get("source") == "skip":
            return True
        if not esp_path(ctx, ESP_UNIXNU_DIR, UNIXNU_TOML).is_file():
            return False
        return verify_manifest(esp_path(ctx), manifest)

    def run(self, ctx: StepContext) -> dict[str, Any]:
        ensure_esp_mounted(ctx)
        source = self._resolve_source(ctx)
        if source == "skip":
            ctx.log(
                "warn",
                "已跳过 boot.img 导入：系统镜像已写入，但在补齐内核载荷前无法启动 macOS",
            )
            ctx.extras["payload_skipped"] = True
            manifest = {"version": 1, "slot": ctx.settings.slot, "source": "skip", "files": []}
            write_json(esp_path(ctx, ESP_INSTALLER_DIR, MANIFEST_NAME), manifest)
            return {"source": "skip"}

        ctx.progress(self.name, "fetch", "获取 boot.img…", 0.1)
        boot_img = self._obtain(ctx, source)

        ctx.progress(self.name, "verify", "校验 boot.img…", 0.4)
        facts = self.validate_boot_img(ctx, boot_img)

        ctx.progress(self.name, "extract", "拆分内核载荷与 EFI 套件…", 0.55)
        staged = self._split(ctx, boot_img)

        ctx.progress(self.name, "write", "写入 ESP 并生成启动菜单…", 0.8)
        entries, kernel_args = self._install(ctx, staged)

        manifest = {
            "version": 1,
            "slot": ctx.settings.slot,
            "source": source,
            "boot_img": {"name": boot_img.name, **facts},
            "files": entries,
        }
        write_json(esp_path(ctx, ESP_INSTALLER_DIR, MANIFEST_NAME), manifest)
        atomic_write_text(esp_path(ctx, ESP_INSTALLER_DIR, KERNEL_ARGS_NAME), kernel_args + "\n")
        ctx.log("info", f"已从 {source} 导入 boot.img 并写入 {len(entries)} 个 ESP 文件")
        return {"source": source, "boot_img": facts, "files": entries, "kernel_args": kernel_args}

    # --- source selection ----------------------------------------------------
    def _resolve_source(self, ctx: StepContext) -> str:
        """Use the configured source, asking the user when it is absent/unusable."""
        configured = (ctx.config or {}).get("payload_source")
        github_ready = bool(ctx.settings.github_client_id and ctx.settings.github_repo)
        if configured == "github" and not github_ready:
            ctx.log(
                "warn",
                "本镜像未配置 GitHub client_id / 仓库，无法使用「从私有 CI 拉取」，请改选其它来源",
            )
            configured = None
        if configured in ("github", "usb", "skip"):
            return str(configured)

        options = []
        if github_ready:
            options.append(
                {
                    "value": "github",
                    "label": "登录 GitHub 拉取我自己的私有 CI 产物",
                    "detail": ctx.settings.github_repo,
                }
            )
        options.append({"value": "usb", "label": "从 USB-OTG U 盘导入 boot.img"})
        options.append({"value": "skip", "label": "暂时跳过（之后再补）"})
        return str(
            ctx.ui.ask(
                "choice",
                "请选择 boot.img（你自己构建或私有 CI 产出的内核镜像）来源：",
                options=options,
                meta={"step": self.name, "default": options[0]["value"]},
            )
        )

    def _obtain(self, ctx: StepContext, source: str) -> Path:
        if source == "usb":
            return self._from_usb(ctx)
        if source == "github":
            return self._from_github(ctx)
        raise StepError("payload.source_invalid", f"未知的 boot.img 来源 {source!r}", recoverable=False)

    def _from_usb(self, ctx: StepContext) -> Path:
        """Let the user pick a ``.img`` from any mounted USB storage."""
        candidates: list[Path] = []
        minimum = ctx.settings.boot_img_min_bytes
        for directory in ctx.settings.usb_search_dirs:
            base = Path(directory)
            if not base.is_dir():
                continue
            for entry in sorted(base.rglob("*.img")):
                # Filter by the size window up front: offering a 2 MiB stray
                # .img only to reject it after the user picks it is worse UX
                # than not offering it.
                if (
                    entry.is_file()
                    and entry not in candidates
                    and minimum <= entry.stat().st_size <= ctx.settings.boot_img_max_bytes
                ):
                    candidates.append(entry)
        if not candidates:
            raise StepError(
                "payload.usb_empty",
                f"未在 {', '.join(ctx.settings.usb_search_dirs)} 找到候选 boot.img，"
                "请插入 U 盘后重试",
            )
        picked = ctx.ui.ask(
            "usb_pick",
            "请选择 U 盘上的 boot.img：",
            options=[
                {
                    "value": str(path),
                    "label": path.name,
                    "detail": human_bytes(path.stat().st_size),
                }
                for path in candidates[:32]
            ],
            meta={"step": self.name},
        )
        chosen = Path(str(picked))
        if not chosen.is_file():
            raise StepError("payload.usb_empty", f"所选文件不存在: {chosen}")
        return chosen

    def _from_github(self, ctx: StepContext) -> Path:
        """GitHub Device Flow -> newest matching artifact of the user's own repo."""
        settings = ctx.settings
        devflow = _import_net("devflow")
        ghartifacts = _import_net("ghartifacts")
        try:
            code = devflow.device_authorize(settings.github_client_id)
        except Exception as exc:  # noqa: BLE001 - network/HTTP errors are recoverable
            raise StepError(
                "payload.devflow_failed", f"获取设备码失败: {type(exc).__name__}: {exc}"
            ) from exc

        proceed = ctx.ui.ask(
            "device_code",
            f"请在手机或电脑上打开 {code.verification_uri} 并输入配对码 {code.user_code}，"
            "完成授权后点击「已完成授权」。",
            meta={
                "step": self.name,
                "verification_uri": code.verification_uri,
                "user_code": code.user_code,
                "expires_in": int(code.expires_in),
                "interval": int(code.interval),
            },
        )
        if not proceed:
            raise StepError("payload.devflow_cancelled", "用户取消了 GitHub 授权")

        ctx.progress(self.name, "auth", "等待 GitHub 授权…", 0.2)
        try:
            token = devflow.poll_token(code)
        except Exception as exc:  # noqa: BLE001
            raise StepError(
                "payload.devflow_failed", f"GitHub 授权失败: {type(exc).__name__}: {exc}"
            ) from exc

        ctx.progress(self.name, "download", "查询私有仓库 CI 产物…", 0.25)
        try:
            artifacts = ghartifacts.list_artifacts(
                token, settings.github_repo, name_filter=settings.github_artifact_name or None
            )
        except Exception as exc:  # noqa: BLE001
            raise StepError(
                "payload.artifact_failed", f"列举 CI 产物失败: {type(exc).__name__}: {exc}"
            ) from exc
        if not artifacts:
            raise StepError(
                "payload.artifact_missing",
                f"{settings.github_repo} 中没有名称包含 "
                f"{settings.github_artifact_name!r} 的 CI 产物",
            )
        newest = max(artifacts, key=lambda art: (art.created_at, art.id))
        ctx.log(
            "info",
            f"选中产物 {newest.name}（{human_bytes(newest.size_in_bytes)}，{newest.created_at}）",
        )

        dest = Path(ctx.workdir) / "payload"
        dest.mkdir(parents=True, exist_ok=True)
        total = newest.size_in_bytes

        def on_progress(done: int, expected: int | None) -> None:
            ctx.progress(
                self.name,
                "download",
                "下载私有 CI 产物…",
                0.25 + 0.3 * (done / expected if expected else 0.0),
                done,
                expected or total,
            )

        try:
            return Path(
                ghartifacts.download_artifact(
                    token,
                    newest,
                    dest,
                    member=settings.github_artifact_member or None,
                    progress=on_progress,
                )
            )
        except Exception as exc:  # noqa: BLE001
            raise StepError(
                "payload.artifact_failed", f"下载 CI 产物失败: {type(exc).__name__}: {exc}"
            ) from exc
        finally:
            del token  # never persisted, never logged

    # --- validation -----------------------------------------------------------
    def validate_boot_img(self, ctx: StepContext, path: Path) -> dict[str, Any]:
        """Lightweight Gate-D equivalent for a user-supplied boot image.

        Checks the three things that actually stop a bad import: the size window
        a GBL-loadable image must sit in (``settings.boot_img_min_bytes`` ..
        ``boot_img_max_bytes``; the 256 MiB ceiling is Gate D's, see
        ``scripts/preflight_audit.py:1190``), the ``ANDROID!`` header v0 with a
        sane page size, and that the ramdisk region is actually present.  The
        full Gate-D audit is a host-side, Mach-O-deep check and is deliberately
        not reimplemented in the initramfs.
        """
        settings = ctx.settings
        size = path.stat().st_size
        if size < settings.boot_img_min_bytes or size > settings.boot_img_max_bytes:
            raise StepError(
                "payload.size_rejected",
                f"{path.name} 体积 {human_bytes(size)} 不在允许范围 "
                f"{human_bytes(settings.boot_img_min_bytes)}–{human_bytes(settings.boot_img_max_bytes)} 内",
            )
        with path.open("rb") as handle:
            header = handle.read(4096)
        if len(header) < 4096 or header[:8] != BOOT_MAGIC:
            raise StepError(
                "payload.magic_rejected",
                f"{path.name} 不是 Android boot 镜像（缺少 ANDROID! 魔数）",
            )
        helper = import_script(ctx, "prepare_esp_upgrade.py")
        try:
            ramdisk = helper.extract_ramdisk_bytes(path)
        except ValueError as exc:
            raise StepError("payload.header_rejected", f"{path.name}: {exc}") from exc
        if not ramdisk:
            raise StepError("payload.header_rejected", f"{path.name} 的 ramdisk 为空")
        expected = settings.boot_img_expected_mib * MIB
        if abs(size - expected) > 32 * MIB:
            ctx.log(
                "warn",
                f"{path.name} 体积 {human_bytes(size)} 与参考值 "
                f"{settings.boot_img_expected_mib} MiB 偏离较大，请确认是本机型的构建产物",
            )
        return {
            "bytes": size,
            "sha256": sha256_file(path),
            "ramdisk_bytes": len(ramdisk),
        }

    # --- split & install --------------------------------------------------------
    def _split(self, ctx: StepContext, boot_img: Path) -> dict[str, Any]:
        """Write the ramdisk out and pull the ``::/EFI`` tree from it."""
        helper = import_script(ctx, "prepare_esp_upgrade.py")
        work = Path(ctx.workdir) / "payload-split"
        if work.exists():
            shutil.rmtree(work, ignore_errors=True)
        work.mkdir(parents=True, exist_ok=True)
        ramdisk_path = work / "payload-ramdisk.fat32.img"
        ramdisk_path.write_bytes(helper.extract_ramdisk_bytes(boot_img))
        # The simulated runner serves members from <boot.img>.fatdir; the real
        # one runs mcopy against the extracted FAT32 image.
        image = boot_img if getattr(ctx.runner, "simulated", False) else ramdisk_path
        extracted = ctx.runner.fat_extract(image, FAT_MEMBERS, work)
        required_missing = [
            member
            for member, local in FAT_MEMBERS.items()
            if local in PAYLOAD_FILES and not (work / local).is_file()
        ]
        if required_missing:
            raise StepError(
                "payload.kit_incomplete",
                f"boot.img 的 FAT32 载荷缺少: {', '.join(required_missing)}",
            )
        toml_text = ctx.runner.fat_read_text(image, FAT_TOML_MEMBER)
        return {"dir": work, "extracted": extracted, "toml": toml_text}

    def _install(self, ctx: StepContext, staged: dict[str, Any]) -> tuple[list[dict], str]:
        """Copy the kit onto the ESP and write this slot's ``unixnu.toml``."""
        helper = import_script(ctx, "prepare_esp_upgrade.py")
        work: Path = staged["dir"]
        slot = ctx.settings.slot
        entries: list[dict[str, Any]] = []

        for target_slot in self._slots_to_fill(ctx, slot):
            if target_slot != slot:
                ctx.log(
                    "info",
                    f"首次部署：同时向 {target_slot} 槽位写入同一份已验内核"
                    "（docs/DUALBOOT_GUIDE.md:71），避免菜单项指向缺失文件",
                )
            for name in PAYLOAD_FILES:
                source = work / name
                target = esp_path(
                    ctx, ESP_PAYLOADS_DIR, name.replace("kernel", f"kernel-{target_slot}", 1)
                )
                atomic_copy(source, target)
                entries.append(self._entry(ctx, target))

        optional = {
            "scratch-data.img": esp_path(ctx, ESP_PAYLOADS_DIR, "scratch-data.img"),
            "UniXNU.efi": esp_path(ctx, ESP_UNIXNU_DIR, "UniXNU.efi"),
            "BOOTAA64.EFI": esp_path(ctx, ESP_BOOT_DIR, "BOOTAA64.EFI"),
            "DarwinBoot.efi": esp_path(ctx, ESP_DRIVERS_DIR, "DarwinBoot.efi"),
        }
        for local_name, target in optional.items():
            source = work / local_name
            if not source.is_file():
                ctx.log("warn", f"boot.img 中缺少 {local_name}，已跳过（可能影响启动）")
                continue
            atomic_copy(source, target)
            entries.append(self._entry(ctx, target))

        kernel_args = self._kernel_args(ctx, helper, staged.get("toml"))
        toml_text = self._build_toml(ctx, helper, kernel_args)
        atomic_write_text(esp_path(ctx, ESP_UNIXNU_DIR, UNIXNU_TOML), toml_text)
        # unixnu.toml is deliberately NOT hashed into this manifest: the `boot`
        # step owns its final content (boot guard, default entry, installer
        # entry), so pinning a digest here would make this step's verify() fail
        # after a perfectly correct finalization and rebuild the whole payload.
        shutil.rmtree(work, ignore_errors=True)
        return entries, kernel_args

    def _slots_to_fill(self, ctx: StepContext, slot: str) -> list[str]:
        """This slot, plus any sibling slot that has no kernel yet.

        The shipped menu template carries both ``macos-stable`` and
        ``macos-next``; on a first deploy only one kit exists, so the same
        verified kernel is written to both rather than leaving the other entry
        pointing at a missing file (``docs/DUALBOOT_GUIDE.md:71``).
        """
        slots = [slot]
        for sibling in ("stable", "next"):
            if sibling == slot:
                continue
            kernel = esp_path(ctx, ESP_PAYLOADS_DIR, f"kernel-{sibling}.macho")
            if not kernel.is_file():
                slots.append(sibling)
        return slots

    def _entry(self, ctx: StepContext, path: Path) -> dict[str, Any]:
        record = manifest_entry(path)
        record["name"] = str(path.relative_to(esp_path(ctx)))
        return record

    def _kernel_args(self, ctx: StepContext, helper: Any, toml_text: str | None) -> str:
        if not toml_text:
            raise StepError(
                "payload.args_missing",
                "无法从 boot.img 的 unixnu.toml 读取 kernel args",
            )
        try:
            return str(helper.parse_xnu_args(toml_text))
        except ValueError as exc:
            raise StepError("payload.args_missing", f"解析 kernel args 失败: {exc}") from exc

    def _build_toml(self, ctx: StepContext, helper: Any, kernel_args: str) -> str:
        """Produce ``unixnu.toml`` for this slot, incl. the one-shot init-data entry.

        Base, in order of preference: the ESP's current TOML (an upgrade keeps
        the other slot untouched), then the staged
        ``board/opd2515/configs/unixnu.toml.template``.
        """
        slot = ctx.settings.slot
        entry_id = f"macos-{slot}"
        existing = esp_path(ctx, ESP_UNIXNU_DIR, UNIXNU_TOML)
        base: str | None = None
        if existing.is_file():
            base = existing.read_text(encoding="utf-8")
        else:
            template = ctx.settings.share("unixnu.toml.template")
            if template.is_file():
                base = template.read_text(encoding="utf-8").replace("@KERNEL_ARGS@", kernel_args)
        if base is None:
            raise StepError(
                "payload.template_missing",
                f"ESP 上无 unixnu.toml 且镜像中缺少模板 {ctx.settings.share('unixnu.toml.template')}",
                recoverable=False,
            )
        try:
            patched, old_args = helper.patch_slot_toml(base, entry_id, kernel_args)
        except ValueError as exc:
            raise StepError(
                "payload.toml_patch_failed",
                f"写入槽位 {entry_id} 的 args 失败: {exc}",
                recoverable=False,
            ) from exc
        if old_args and old_args != kernel_args:
            ctx.log("info", f"槽位 {entry_id} 的 kernel args 已更新")
        patched, _ = helper.ensure_ui_scale(patched, ctx.settings.ui_scale)
        if self._initdata_pending(ctx):
            patched = add_initdata_entry(patched, entry_id, kernel_args)
            write_json(
                esp_path(ctx, INITDATA_MARKER),
                {
                    "version": 1,
                    "state": "pending",
                    "entry": INITDATA_ENTRY_ID,
                    "slot": slot,
                    "note": "首次启动用一次性 data-reset=1 展开数据盘；完成后应由 macOS 侧置为 done",
                },
            )
        return patched

    def _initdata_pending(self, ctx: StepContext) -> bool:
        """Whether the one-shot ``data-reset=1`` entry is still needed."""
        marker = read_json(esp_path(ctx, INITDATA_MARKER))
        if isinstance(marker, dict) and marker.get("state") == "done":
            return False
        return True


def add_initdata_entry(toml_text: str, source_entry_id: str, kernel_args: str) -> str:
    """Append a one-shot ``data-reset=1`` clone of *source_entry_id*.

    ``data-reset=1`` must never sit on a normal slot entry: that would re-expand
    (and thereby wipe) the data volume on *every* boot.  Instead it lives on its
    own entry, appended last so a loader that rejects it still parses every
    preceding entry, and the ``boot`` step makes it the default only while the
    marker says ``pending``.
    """
    if f'id = "{INITDATA_ENTRY_ID}"' in toml_text:
        return toml_text
    blocks = _ENTRY_SPLIT_RE.split(toml_text)
    source_block = next(
        (block for block in blocks[1:] if re.search(rf'^id\s*=\s*"{re.escape(source_entry_id)}"\s*$', block, re.M)),
        None,
    )
    if source_block is None:
        return toml_text
    path_match = re.search(r'^path\s*=\s*"(.*)"\s*$', source_block, re.M)
    initrd_match = re.search(r'^initrd\s*=\s*"(.*)"\s*$', source_block, re.M)
    args = " ".join(
        [token for token in kernel_args.split() if not token.startswith("data-reset=")]
        + ["data-reset=1"]
    )
    lines = [
        "",
        "[[entry]]",
        f'id = "{INITDATA_ENTRY_ID}"',
        'title = "OPPO Pad Mini (OPD2515) - macOS 首次启动（一次性展开数据盘）"',
        'type = "xnu"',
    ]
    if path_match:
        lines.append(f'path = "{path_match.group(1)}"')
    if initrd_match:
        lines.append(f'initrd = "{initrd_match.group(1)}"')
    lines.append(f'args = "{args}"')
    suffix = "" if toml_text.endswith("\n") else "\n"
    return toml_text + suffix + "\n".join(lines) + "\n"


def _import_net(module: str) -> Any:
    """Import ``installer/net/<module>.py`` (sibling package of ``backend``)."""
    import importlib

    try:
        return importlib.import_module(f"net.{module}")
    except ImportError as exc:  # pragma: no cover - packaging error
        raise StepError(
            "payload.helper_missing",
            f"镜像中缺少 installer/net/{module}.py: {exc}",
            recoverable=False,
        ) from exc
