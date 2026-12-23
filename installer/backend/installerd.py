#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""installerd -- the installer backend entry point (runs inside initramfs).

Assembles the frontend, the state store, the block-device resolver and the WiFi
manager, then drives :func:`backend.stepcore.run_pipeline` over
:data:`proto.step_ids.STEP_ORDER` and reports the result as ``done`` or
``fatal``.

Usage::

    installerd.py [--state PATH] [--esp-state PATH] [--frontend stdio|script:FILE]
                  [--simulate-dev DIR] [--from-step NAME] [--list-steps]

Exit codes: 0 done, 2 fatal, 3 user abort, 4 usage/assembly error
(see ``installer/proto/PROTOCOL.md`` section 7).

Standard library only (Python 3.11).
"""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path
from typing import Any, Mapping

if __package__ in (None, ""):  # executed as `python3 installer/backend/installerd.py`
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from proto.step_ids import (  # noqa: E402 - after the sys.path bootstrap above
    ERR_STATE_CORRUPT,
    ERR_STATE_UNWRITABLE,
    ERR_UI_ABORTED,
    ESP_LOG_RELPATH,
    EXIT_ABORTED,
    EXIT_FATAL,
    EXIT_OK,
    EXIT_USAGE,
    SKIPPABLE_STEPS,
    STATUS_FAILED,
    STEP_ORDER,
    TMP_STATE_PATH,
    step_title,
)
from backend.blockdev import BlockDevices  # noqa: E402
from backend.frontend import Frontend, ProtocolError  # noqa: E402
from backend.state import StateError, StateStore  # noqa: E402
from backend.stepcore import (  # noqa: E402
    Aborted,
    ON_FAILURE_ABORT,
    ON_FAILURE_RETRY,
    ON_FAILURE_SKIP,
    RESULT_ABORTED,
    RESULT_DONE,
    StepContext,
    StepError,
    run_pipeline,
)
from backend.steps import build_step_registry, missing_steps  # noqa: E402
from backend.wifi import WifiManager, networks_for_ui  # noqa: E402

#: Overridable via ``OPD_INSTALLER_VERSION``; the image build stamps it in.
DEFAULT_INSTALLER_VERSION = os.environ.get("OPD_INSTALLER_VERSION", "0.0.0-dev")

#: Scratch directory inside the initramfs (tmpfs).
DEFAULT_WORKDIR = "/tmp/installer"


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="installerd",
        description="OPD2515 平板端自助安装后端（NDJSON over stdio）",
    )
    parser.add_argument(
        "--state",
        default=TMP_STATE_PATH,
        help=f"安装前期的状态文件路径（tmpfs，默认 {TMP_STATE_PATH}）",
    )
    parser.add_argument(
        "--esp-state",
        default=None,
        help="ESP 上的状态文件路径；给出即视为 esp 步骤已完成并直接以它为准",
    )
    parser.add_argument(
        "--frontend",
        default="stdio",
        metavar="stdio|script:FILE",
        help="UI 通道：stdio（默认）或 script:FILE（回放 NDJSON 实现无设备 CI 回归）",
    )
    parser.add_argument(
        "--simulate-dev",
        default=None,
        metavar="DIR",
        help="用 DIR 下的普通文件冒充块设备（按分区名命名，整盘为 disk）",
    )
    parser.add_argument(
        "--from-step",
        default=None,
        choices=STEP_ORDER,
        help="调试旁路：从该步骤开始执行，且不改写更早步骤已记录的状态",
    )
    parser.add_argument(
        "--installer-version",
        default=DEFAULT_INSTALLER_VERSION,
        help="installer.img 版本号（默认取环境变量 OPD_INSTALLER_VERSION）",
    )
    parser.add_argument(
        "--workdir",
        default=DEFAULT_WORKDIR,
        help=f"initramfs 内的临时工作目录（默认 {DEFAULT_WORKDIR}）",
    )
    parser.add_argument(
        "--iface",
        default="wlan0",
        help="WiFi 接口名（默认 wlan0）",
    )
    parser.add_argument(
        "--max-attempts",
        type=int,
        default=3,
        help="单步 run() 的最大执行次数（默认 3）",
    )
    parser.add_argument(
        "--revalidate",
        action="store_true",
        help="即使 state.json 记录为 done 也重新 verify（用于怀疑介质被改动时）",
    )
    parser.add_argument(
        "--no-wait-start",
        action="store_true",
        help="不等待 UI 的 start 消息，直接以已落盘的配置续装（串口/无 UI 调试用）",
    )
    parser.add_argument(
        "--list-steps",
        action="store_true",
        help="打印步骤顺序与实现注册情况后退出（CI 冒烟用，不产生协议输出）",
    )
    return parser


def _make_log_sink(esp_state: Path | None) -> Any:
    """Append every log line to ``install.log`` next to the ESP state file."""
    if esp_state is None:
        return None
    log_path = esp_state.parent / Path(ESP_LOG_RELPATH).name

    def sink(level: str, message: str) -> None:
        try:
            log_path.parent.mkdir(parents=True, exist_ok=True)
            with log_path.open("a", encoding="utf-8") as handle:
                handle.write(f"[{level}] {message}\n")
                handle.flush()
                os.fsync(handle.fileno())
        except OSError:
            # install.log is diagnostics; never let it break the install.
            pass

    return sink


def _install_ui_handlers(ui: Frontend, wifi: WifiManager, pending: dict[str, Any]) -> None:
    """Wire unsolicited UI messages that are valid outside an ``ask``."""

    def on_wifi_scan(_message: Mapping[str, Any]) -> None:
        try:
            ui.wifi_scan_result(networks_for_ui(wifi.scan()))
        except StepError as exc:
            ui.log("error", exc.message)
            ui.wifi_scan_result([])

    def on_wifi_join(message: Mapping[str, Any]) -> None:
        ssid = str(message.get("ssid", ""))
        psk = message.get("psk", "")
        if not ssid or not isinstance(psk, str):
            ui.log("warn", "忽略字段不完整的 wifi_join 消息")
            return
        try:
            wifi.join(ssid, psk)
        except StepError as exc:
            # Never echo the PSK, not even on failure.
            ui.log("error", f"连接 {ssid} 失败：{exc.message}")
            return
        ui.log("info", f"已连接 WiFi {ssid}")

    def on_retry(message: Mapping[str, Any]) -> None:
        pending["verdict"] = (ON_FAILURE_RETRY, message.get("step"))

    def on_skip(message: Mapping[str, Any]) -> None:
        pending["verdict"] = (ON_FAILURE_SKIP, message.get("step"))

    ui.on("wifi_scan", on_wifi_scan)
    ui.on("wifi_join", on_wifi_join)
    ui.on("retry", on_retry)
    ui.on("skip", on_skip)


def _make_failure_policy(ui: Frontend) -> Any:
    """Ask the user what to do with a recoverable step failure.

    Uses a plain ``choice`` ask rather than waiting for an unsolicited
    ``retry``/``skip``, so there is exactly one place where the pipeline can
    block and exactly one correlation id to match.
    """

    def policy(step: Any, error: StepError, attempts: int) -> str:
        options = [{"value": ON_FAILURE_RETRY, "label": f"重试「{step_title(step.name)}」"}]
        if step.name in SKIPPABLE_STEPS:
            options.append({"value": ON_FAILURE_SKIP, "label": "跳过此步骤并继续"})
        options.append({"value": ON_FAILURE_ABORT, "label": "中止安装"})
        try:
            verdict = ui.ask(
                "choice",
                f"步骤「{step_title(step.name)}」失败（第 {attempts} 次）：{error.message}",
                options=options,
                meta={"danger": True, "step": step.name, "default": ON_FAILURE_RETRY},
            )
        except (Aborted, ProtocolError, TimeoutError):
            return ON_FAILURE_ABORT
        return str(verdict)

    return policy


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    if args.list_steps:
        registry = build_step_registry()
        for name in STEP_ORDER:
            state = "registered" if name in registry else "MISSING"
            print(f"{name}\t{step_title(name)}\t{state}")
        return EXIT_OK

    esp_state = Path(args.esp_state) if args.esp_state else None

    # --- assembly (failures here precede `hello`, so stdout stays clean) ---
    try:
        ui = Frontend.from_spec(args.frontend, log_sink=_make_log_sink(esp_state))
    except ProtocolError as exc:
        print(f"installerd: {exc}", file=sys.stderr)
        return EXIT_USAGE
    try:
        workdir = Path(args.workdir)
        workdir.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        print(f"installerd: 无法创建工作目录 {args.workdir}: {exc}", file=sys.stderr)
        return EXIT_USAGE

    simulate = bool(args.simulate_dev)
    blockdev = BlockDevices(simulate_dir=args.simulate_dev)
    wifi = WifiManager(args.iface, simulate=simulate, log=lambda lvl, msg: ui.log(lvl, msg))
    store = StateStore(args.state, esp_state, installer_version=args.installer_version)

    ui.start_reader()
    ui.hello(args.installer_version)

    resumed = store.load()
    for warning in store.load_warnings:
        ui.log("warn", warning)
    if store.load_warnings and not resumed:
        ui.log("warn", f"{ERR_STATE_CORRUPT}: 没有可用的状态检查点，将以全新安装开始")
    try:
        store.save()
    except StateError as exc:
        ui.fatal(ERR_STATE_UNWRITABLE, str(exc))
        return EXIT_FATAL
    if resumed:
        resume_at = store.resume_step()
        ui.log(
            "info",
            f"已从 {store.loaded_from} 恢复安装状态（run_id={store.data['run_id']}，"
            f"续装位置：{step_title(resume_at) if resume_at else '全部完成'}）",
        )
    ui.step_list(store.step_list())

    pending: dict[str, Any] = {}
    _install_ui_handlers(ui, wifi, pending)

    # --- user configuration ------------------------------------------------
    if not args.no_wait_start:
        try:
            start = ui.wait_for("start")
        except Aborted:
            ui.fatal(ERR_UI_ABORTED, "用户在开始安装前中止")
            return EXIT_ABORTED
        incoming = start.get("config")
        if not isinstance(incoming, Mapping):
            ui.fatal("ui.protocol_error", "start 消息缺少 config 对象")
            return EXIT_FATAL
        try:
            conflicts = store.set_config(incoming)
        except StateError as exc:
            ui.fatal(ERR_STATE_UNWRITABLE, str(exc))
            return EXIT_FATAL
        for key, kept in conflicts.items():
            ui.log(
                "warn",
                f"续装时忽略与已落盘配置冲突的 {key}（沿用已落盘值 {kept!r}）",
            )

    # --- pipeline ----------------------------------------------------------
    absent = missing_steps(
        STEP_ORDER[STEP_ORDER.index(args.from_step):] if args.from_step else STEP_ORDER
    )
    if absent:
        ui.log("error", f"本镜像缺少步骤实现：{', '.join(absent)}")

    ctx = StepContext(
        state=store,
        ui=ui,
        blockdev=blockdev,
        wifi=wifi,
        config=store.data["config"],
        device=store.data["device"],
        workdir=workdir,
        esp_mount=esp_state.parent if esp_state else None,
        simulate=simulate,
        abort_requested=ui.abort_requested,
    )

    try:
        result = run_pipeline(
            build_step_registry(),
            ctx,
            from_step=args.from_step,
            on_failure=_make_failure_policy(ui),
            max_attempts=max(1, args.max_attempts),
            revalidate=args.revalidate,
        )
    except StateError as exc:
        ui.fatal(ERR_STATE_UNWRITABLE, str(exc))
        return EXIT_FATAL
    except Aborted:
        ui.fatal(ERR_UI_ABORTED, "用户已中止安装")
        return EXIT_ABORTED

    ui.step_list(store.step_list())
    if result.status == RESULT_DONE:
        ui.done("macos")
        return EXIT_OK
    if result.status == RESULT_ABORTED:
        ui.fatal(ERR_UI_ABORTED, "用户已中止安装，状态已落盘，可重新进入安装环境续装")
        return EXIT_ABORTED

    error = result.error or StepError("step.crashed", "未知失败", recoverable=False)
    failed = result.failed_step
    if failed is not None and store.step(failed).get("status") != STATUS_FAILED:
        ui.log("debug", f"步骤 {failed} 的失败状态未落盘，以协议消息为准")
    ui.fatal(error.code, error.message)
    return EXIT_FATAL


if __name__ == "__main__":
    sys.exit(main())
