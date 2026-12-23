#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""NDJSON stdio codec between the installer backend and the touch UI.

Wire rules (``installer/proto/PROTOCOL.md`` sections 1-3):

* one JSON object per line, UTF-8, ``ensure_ascii=False`` + ``sort_keys=True``;
* backend -> UI on stdout (flushed on every line: in initramfs stdout is a pipe
  and an unflushed line deadlocks the UI), UI -> backend on stdin;
* unknown ``type`` / unknown fields are ignored, never fatal;
* :meth:`Frontend.ask` blocks until the ``answer`` whose ``id`` matches arrives;
  at most one ask is outstanding, late answers are dropped with a warning;
* while blocked, only ``abort`` (stop) and ``wifi_scan`` (the WiFi picker
  re-scan button) are still serviced.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import json
import queue
import sys
import threading
import time
from pathlib import Path
from typing import Any, Callable, IO, Mapping, Sequence

from proto.step_ids import (
    ASK_KINDS,
    ASK_KINDS_BOOL_ANSWER,
    ASK_KINDS_WITH_OPTIONS,
    LOG_LEVELS,
    PROTO_VERSION,
    REBOOT_TARGETS,
    UI_MESSAGE_TYPES,
    clamp_fraction,
)
from backend.stepcore import Aborted

#: Max serialized line length; longer payloads are truncated by the sender.
MAX_LINE_BYTES = 64 * 1024

#: Inbound message types that stay serviceable while an ``ask`` is blocking.
_ASK_PASSTHROUGH = ("abort", "wifi_scan")


class ProtocolError(Exception):
    """A UI message violated the contract (maps to ``ui.protocol_error``)."""


class Frontend:
    """Bidirectional NDJSON endpoint.

    :param out: stream for backend -> UI lines (default ``sys.stdout``).
    :param inp: stream for UI -> backend lines (default ``sys.stdin``).
    :param log_sink: optional callable receiving every ``log`` message as
        ``(level, message)`` for ``install.log`` persistence.  Unlike the UI it
        also receives ``debug``.
    """

    def __init__(
        self,
        out: IO[str] | None = None,
        inp: IO[str] | None = None,
        *,
        log_sink: Callable[[str, str], None] | None = None,
    ) -> None:
        self._out = out if out is not None else sys.stdout
        self._in = inp if inp is not None else sys.stdin
        self._log_sink = log_sink
        self._write_lock = threading.Lock()
        self._inbox: queue.Queue[dict[str, Any]] = queue.Queue()
        self._handlers: dict[str, Callable[[Mapping[str, Any]], None]] = {}
        self._abort = threading.Event()
        self._closed = threading.Event()
        self._ask_seq = 0
        self._pending_ask: str | None = None
        self._reader: threading.Thread | None = None
        self._terminated = False

    # --- lifecycle ---------------------------------------------------------
    def start_reader(self) -> None:
        """Spawn the stdin reader thread (idempotent)."""
        if self._reader is not None:
            return
        self._reader = threading.Thread(target=self._read_loop, name="ui-reader", daemon=True)
        self._reader.start()

    def close(self) -> None:
        """Stop accepting input; the reader thread exits on its own at EOF."""
        self._closed.set()

    @classmethod
    def from_spec(
        cls,
        spec: str,
        *,
        log_sink: Callable[[str, str], None] | None = None,
    ) -> "Frontend":
        """Build a frontend from ``--frontend stdio`` or ``--frontend script:FILE``.

        ``script:FILE`` replays a recorded UI->backend NDJSON transcript, which
        is how the installer is regression-tested with no device attached.
        Output still goes to stdout so CI can diff the full conversation.
        """
        if spec == "stdio":
            return cls(log_sink=log_sink)
        if spec.startswith("script:"):
            path = Path(spec.split(":", 1)[1]).expanduser()
            if not path.is_file():
                raise ProtocolError(f"--frontend script 文件不存在: {path}")
            handle = path.open("r", encoding="utf-8")
            return cls(inp=handle, log_sink=log_sink)
        raise ProtocolError(f"未知的 --frontend 取值: {spec!r}（应为 stdio 或 script:FILE）")

    # --- outbound ----------------------------------------------------------
    def send(self, message: Mapping[str, Any]) -> None:
        """Serialize and write one NDJSON line, flushing immediately."""
        if self._terminated:
            # done/fatal are terminal: nothing may follow them on the wire.
            return
        line = json.dumps(message, ensure_ascii=False, sort_keys=True)
        if len(line.encode("utf-8")) > MAX_LINE_BYTES:
            line = json.dumps(
                {
                    "type": "log",
                    "level": "warn",
                    "message": f"丢弃超长协议消息 type={message.get('type')!r}",
                },
                ensure_ascii=False,
                sort_keys=True,
            )
        with self._write_lock:
            self._out.write(line + "\n")
            self._out.flush()

    def hello(self, installer_version: str) -> None:
        self.send(
            {"type": "hello", "proto": PROTO_VERSION, "installer_version": installer_version}
        )

    def step_list(self, steps: Sequence[Mapping[str, Any]]) -> None:
        self.send({"type": "step_list", "steps": [dict(s) for s in steps]})

    def step_status(
        self, step: str, status: str, error: Mapping[str, Any] | None = None
    ) -> None:
        message: dict[str, Any] = {"type": "step_status", "step": step, "status": status}
        if status == "failed":
            message["error"] = dict(
                error or {"code": "step.crashed", "message": "未提供错误详情", "recoverable": False}
            )
        self.send(message)

    def progress(
        self,
        step: str,
        stage: str,
        message: str,
        fraction: float,
        bytes_done: int = 0,
        bytes_total: int = 0,
    ) -> None:
        """Emit a ``progress`` line.

        Field names mirror ``scripts/ota_local_build.py: emit_progress()`` so
        first-install and OTA share one renderer; ``step`` is the only addition.
        """
        self.send(
            {
                "type": "progress",
                "step": step,
                "stage": stage,
                "message": message,
                "fraction": clamp_fraction(fraction),
                "bytesDone": max(0, int(bytes_done)),
                "bytesTotal": max(0, int(bytes_total)),
            }
        )

    def wifi_scan_result(self, networks: Sequence[Mapping[str, Any]]) -> None:
        self.send(
            {
                "type": "wifi_scan_result",
                "networks": [
                    {"ssid": n["ssid"], "rssi": int(n["rssi"]), "sec": n["sec"]} for n in networks
                ],
            }
        )

    def log(self, level: str, message: str) -> None:
        """Emit one log line to the UI and (if configured) to ``install.log``."""
        level = level if level in LOG_LEVELS else "info"
        text = str(message).replace("\n", " ⏎ ")
        if self._log_sink is not None:
            try:
                self._log_sink(level, text)
            except Exception:  # noqa: BLE001 - logging must never break the install
                pass
        self.send({"type": "log", "level": level, "message": text})

    def done(self, reboot_target: str) -> None:
        """Terminal success message; nothing may be sent afterwards."""
        if reboot_target not in REBOOT_TARGETS:
            raise ValueError(f"unknown reboot_target: {reboot_target!r}")
        self.send({"type": "done", "reboot_target": reboot_target})
        self._terminated = True

    def fatal(self, code: str, message: str) -> None:
        """Terminal failure message; nothing may be sent afterwards."""
        self.send({"type": "fatal", "code": code, "message": str(message).replace("\n", " ⏎ ")})
        self._terminated = True

    # --- inbound -----------------------------------------------------------
    def on(self, msg_type: str, handler: Callable[[Mapping[str, Any]], None]) -> None:
        """Register a handler for an unsolicited UI message type."""
        if msg_type not in UI_MESSAGE_TYPES:
            raise ValueError(f"unknown UI message type: {msg_type!r}")
        self._handlers[msg_type] = handler

    @property
    def aborted(self) -> bool:
        """True once the UI sent ``abort`` (or the input stream died)."""
        return self._abort.is_set()

    def abort_requested(self) -> bool:
        """Callable form for :class:`backend.stepcore.StepContext`."""
        return self._abort.is_set()

    def pump(self, timeout: float = 0.0) -> int:
        """Dispatch queued UI messages; returns how many were handled.

        Called between steps so ``abort`` / ``wifi_scan`` are serviced even
        when no ``ask`` is outstanding.
        """
        handled = 0
        while True:
            try:
                message = self._inbox.get(timeout=timeout) if timeout else self._inbox.get_nowait()
            except queue.Empty:
                return handled
            timeout = 0.0
            self._dispatch(message)
            handled += 1

    def wait_for(self, msg_type: str, timeout: float | None = None) -> dict[str, Any]:
        """Block until a message of *msg_type* arrives (e.g. ``start``).

        Other messages are dispatched to their handlers meanwhile.

        :raises Aborted: on ``abort`` or input EOF.
        :raises TimeoutError: when *timeout* elapses.
        """
        deadline = None if timeout is None else time.monotonic() + timeout
        while True:
            self._raise_if_aborted()
            remaining = None if deadline is None else max(0.0, deadline - time.monotonic())
            if remaining == 0.0:
                raise TimeoutError(f"等待 {msg_type} 超时")
            try:
                message = self._inbox.get(timeout=remaining if remaining is not None else 0.25)
            except queue.Empty:
                if deadline is None and self._closed.is_set() and self._inbox.empty():
                    raise Aborted("UI 输入流已关闭")
                continue
            if message.get("type") == msg_type:
                return message
            self._dispatch(message)

    def ask(
        self,
        kind: str,
        prompt: str,
        *,
        options: Sequence[Mapping[str, Any]] | None = None,
        meta: Mapping[str, Any] | None = None,
        timeout: float | None = None,
    ) -> Any:
        """Send an ``ask`` and block until the matching ``answer`` arrives.

        :returns: ``answer.value`` (bool for ``confirm``/``device_code``, else
            ``str``).
        :raises ProtocolError: on an invalid *kind*/*options* combination.
        :raises Aborted: if the user aborts or the input stream closes.
        :raises TimeoutError: when *timeout* elapses with no answer.
        """
        if kind not in ASK_KINDS:
            raise ProtocolError(f"未知的 ask kind: {kind!r}")
        if kind in ASK_KINDS_WITH_OPTIONS and not options:
            raise ProtocolError(f"ask kind={kind} 必须提供非空 options")
        if kind not in ASK_KINDS_WITH_OPTIONS and options:
            raise ProtocolError(f"ask kind={kind} 不得携带 options")

        self._ask_seq += 1
        ask_id = f"ask-{self._ask_seq}"
        message: dict[str, Any] = {"type": "ask", "id": ask_id, "kind": kind, "prompt": prompt}
        if options:
            message["options"] = [dict(o) for o in options]
        if meta:
            message["meta"] = dict(meta)

        self._pending_ask = ask_id
        try:
            self.send(message)
            deadline = None if timeout is None else time.monotonic() + timeout
            while True:
                self._raise_if_aborted()
                remaining = None if deadline is None else max(0.0, deadline - time.monotonic())
                if remaining == 0.0:
                    raise TimeoutError(f"等待 {ask_id} 的 answer 超时")
                try:
                    inbound = self._inbox.get(
                        timeout=remaining if remaining is not None else 0.25
                    )
                except queue.Empty:
                    if deadline is None and self._closed.is_set() and self._inbox.empty():
                        raise Aborted("UI 输入流已关闭，无法获得 answer")
                    continue

                msg_type = inbound.get("type")
                if msg_type == "answer":
                    if inbound.get("id") != ask_id:
                        self.log(
                            "warn",
                            f"丢弃过期 answer id={inbound.get('id')!r}（当前未决问题是 {ask_id}）",
                        )
                        continue
                    value = inbound.get("value")
                    if not self._value_type_ok(kind, value):
                        raise ProtocolError(
                            f"answer {ask_id} 的 value 类型与 kind={kind} 不符: {type(value).__name__}"
                        )
                    if kind in ASK_KINDS_WITH_OPTIONS:
                        allowed = {str(o["value"]) for o in (options or ())}
                        if str(value) not in allowed:
                            raise ProtocolError(
                                f"answer {ask_id} 的 value 不在 options 之内"
                            )
                    return value
                if msg_type in _ASK_PASSTHROUGH:
                    self._dispatch(inbound)
                    continue
                # retry/skip/start arriving mid-ask are out of order: keep the
                # contract simple and tell the UI rather than guessing.
                self.log("warn", f"ask 阻塞期间忽略 type={msg_type!r} 消息")
        finally:
            self._pending_ask = None

    @staticmethod
    def _value_type_ok(kind: str, value: Any) -> bool:
        if kind in ASK_KINDS_BOOL_ANSWER:
            return isinstance(value, bool)
        return isinstance(value, str)

    # --- internals ---------------------------------------------------------
    def _raise_if_aborted(self) -> None:
        if self._abort.is_set():
            raise Aborted("用户已中止安装")

    def _dispatch(self, message: Mapping[str, Any]) -> None:
        msg_type = message.get("type")
        if msg_type == "abort":
            self._abort.set()
            return
        if msg_type == "answer":
            self.log("warn", f"丢弃无主 answer id={message.get('id')!r}（当前没有未决问题）")
            return
        handler = self._handlers.get(str(msg_type))
        if handler is None:
            self.log("debug", f"忽略未注册的 UI 消息 type={msg_type!r}")
            return
        try:
            handler(message)
        except Aborted:
            self._abort.set()
        except Exception as exc:  # noqa: BLE001 - a UI handler must not kill the run
            self.log("error", f"处理 UI 消息 {msg_type!r} 时异常: {type(exc).__name__}: {exc}")

    def _read_loop(self) -> None:
        try:
            for raw in self._in:
                if self._closed.is_set():
                    break
                line = raw.strip()
                if not line:
                    continue
                try:
                    message = json.loads(line)
                except ValueError:
                    self.log("warn", "丢弃无法解析为 JSON 的输入行")
                    continue
                if not isinstance(message, dict) or not isinstance(message.get("type"), str):
                    self.log("warn", "丢弃缺少 type 字段的输入消息")
                    continue
                if message["type"] == "abort":
                    # Honour abort the instant it lands, not when it is dequeued.
                    self._abort.set()
                self._inbox.put(message)
        except (OSError, ValueError):
            pass
        finally:
            self._closed.set()
