#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step 8/9 ``selfimage`` -- park installer.img on the ESP (the "no computer again" step).

Once ``installer.img`` lives on the ESP and the boot menu can start it, every
later upgrade, reinstall and recovery happens on the tablet alone -- which is
the whole point of this project phase.

Trust chain, following onepluspad's self-image design: the image is written as
``.new``, read back, hashed, and only then renamed into place, and the digest is
recorded in ``installer-release.json`` next to it.  ``verify()`` re-hashes the
committed file against that record, so a half-written image after a power cut is
detected and rewritten instead of being booted.

Source (``settings.self_image_source``) may be a local path (the running
initramfs can carry its own image) or an ``https://`` URL fetched with
``installer/net/fetch.py``.  When it is unset the step **skips with a warning**
rather than failing: a tablet without a resident installer is fully usable, it
just needs a computer for the next install.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import os
from pathlib import Path
from typing import Any

from backend.stepcore import Step, StepContext, StepError
from backend.steps.common import (
    ESP_SELFIMAGE_DIR,
    MIB,
    esp_path,
    ensure_esp_mounted,
    human_bytes,
    read_json,
    sha256_file,
    write_json,
)

IMAGE_NAME = "installer.img"
RELEASE_NAME = "installer-release.json"

#: Sanity window for installer.img itself (96-256 MiB per the stage-3 plan).
MIN_IMAGE_BYTES = 32 * MIB
MAX_IMAGE_BYTES = 256 * MIB


class SelfImageStep(Step):
    """Copy/fetch ``installer.img`` onto the ESP and record its release info."""

    name = "selfimage"
    requires = ("esp",)

    def verify(self, ctx: StepContext) -> bool:
        """True when the committed image matches the recorded digest."""
        try:
            ensure_esp_mounted(ctx, required=False)
        except StepError:
            return False
        image = esp_path(ctx, ESP_SELFIMAGE_DIR, IMAGE_NAME)
        release = read_json(esp_path(ctx, ESP_SELFIMAGE_DIR, RELEASE_NAME))
        if not image.is_file() or not isinstance(release, dict):
            return False
        recorded = str(release.get("sha256", ""))
        if not recorded or release.get("bytes") != image.stat().st_size:
            return False
        return sha256_file(image) == recorded

    def run(self, ctx: StepContext) -> dict[str, Any]:
        settings = ctx.settings
        source = (settings.self_image_source or "").strip()
        if not source:
            ctx.log(
                "warn",
                "未配置 installer.img 来源，已跳过安装环境驻留；"
                "之后的升级/重装仍需连接电脑执行 fastboot boot",
            )
            return {"status": "skipped", "reason": "no_source"}

        ensure_esp_mounted(ctx)
        target_dir = esp_path(ctx, ESP_SELFIMAGE_DIR)
        target_dir.mkdir(parents=True, exist_ok=True)
        staged = target_dir / (IMAGE_NAME + ".new")

        ctx.progress(self.name, "fetch", "获取安装环境镜像…", 0.1)
        if source.startswith(("http://", "https://")):
            digest, size = self._fetch_url(ctx, source, staged)
        else:
            digest, size = self._copy_local(ctx, Path(source), staged)

        if not MIN_IMAGE_BYTES <= size <= MAX_IMAGE_BYTES:
            staged.unlink(missing_ok=True)
            raise StepError(
                "selfimage.size_rejected",
                f"installer.img 体积 {human_bytes(size)} 不在 "
                f"{human_bytes(MIN_IMAGE_BYTES)}–{human_bytes(MAX_IMAGE_BYTES)} 内",
            )
        expected = (settings.self_image_sha256 or "").strip().lower()
        if expected and digest != expected:
            staged.unlink(missing_ok=True)
            raise StepError(
                "selfimage.sha_mismatch",
                f"installer.img 哈希不符（期望 {expected[:16]}…，实际 {digest[:16]}…）",
            )

        ctx.progress(self.name, "verify", "回读校验并提交…", 0.8)
        readback = sha256_file(staged)
        if readback != digest:
            staged.unlink(missing_ok=True)
            raise StepError(
                "selfimage.readback_mismatch",
                "写入 ESP 后回读哈希不符，已丢弃临时文件",
            )
        target = target_dir / IMAGE_NAME
        os.replace(staged, target)

        release = {
            "version": 1,
            "image": IMAGE_NAME,
            "bytes": size,
            "sha256": digest,
            "installer_version": settings.self_image_version
            or ctx.state.data.get("installer_version", ""),
            "source": source if not source.startswith("http") else "url",
            "entry_type": settings.installer_entry_type,
        }
        write_json(target_dir / RELEASE_NAME, release)
        ctx.log(
            "info",
            f"安装环境已驻留 ESP（{human_bytes(size)}），此后升级/重装/恢复无需连接电脑",
        )
        return {"status": "installed", **release}

    # --- sources -------------------------------------------------------------
    def _copy_local(self, ctx: StepContext, source: Path, staged: Path) -> tuple[str, int]:
        if not source.is_file():
            raise StepError(
                "selfimage.source_missing", f"找不到 installer.img 源文件 {source}"
            )
        import hashlib

        digest = hashlib.sha256()
        with source.open("rb") as reader, staged.open("wb") as writer:
            while True:
                chunk = reader.read(1 << 20)
                if not chunk:
                    break
                digest.update(chunk)
                writer.write(chunk)
            writer.flush()
            os.fsync(writer.fileno())
        return digest.hexdigest(), staged.stat().st_size

    def _fetch_url(self, ctx: StepContext, url: str, staged: Path) -> tuple[str, int]:
        """Download with the project's chunked, resumable fetcher."""
        import importlib

        try:
            fetch_mod = importlib.import_module("net.fetch")
        except ImportError as exc:  # pragma: no cover - packaging error
            raise StepError(
                "selfimage.helper_missing", f"镜像中缺少 installer/net/fetch.py: {exc}", recoverable=False
            ) from exc

        expected = (ctx.settings.self_image_sha256 or "").strip().lower() or None

        def on_progress(done: int, total: int | None) -> None:
            ctx.progress(
                self.name,
                "download",
                "下载安装环境镜像…",
                0.1 + 0.6 * (done / total if total else 0.0),
                done,
                total or 0,
            )

        try:
            with staged.open("wb") as sink:
                result = fetch_mod.fetch(
                    url,
                    sink,
                    sha256=expected,
                    progress=on_progress,
                    state_path=Path(str(staged) + ".part.json"),
                )
        except Exception as exc:  # noqa: BLE001 - network failures are retryable
            staged.unlink(missing_ok=True)
            raise StepError(
                "selfimage.download_failed",
                f"下载 installer.img 失败: {type(exc).__name__}: {exc}",
            ) from exc
        digest = result.sha256_hex or sha256_file(staged)
        return digest.lower(), staged.stat().st_size
