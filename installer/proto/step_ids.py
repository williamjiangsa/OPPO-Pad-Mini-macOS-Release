#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Single Python source of truth for the installer UI<->backend contract.

Mirrors ``PROTOCOL.md`` / ``messages.schema.json`` / ``state.schema.json`` in this
directory.  Every other subproject (backend steps, LVGL UI tooling, CI smoke
harnesses) imports constants from here read-only -- it must never redefine
message names, step ids or status strings locally.

Standard library only (Python 3.11, initramfs: no third-party packages).
"""
from __future__ import annotations

# --- Versioning ------------------------------------------------------------
#: Wire protocol version announced in ``hello.proto``.  Bumped only on
#: incompatible changes (removed message, changed field type/semantics).
PROTO_VERSION = 1

#: ``state.json`` schema version (``state.schema.json#/properties/version``).
STATE_VERSION = 1

# --- Steps -----------------------------------------------------------------
#: Linear execution order of the install pipeline.  ``run_pipeline()`` walks
#: this tuple; index in this tuple is the only notion of "before/after".
STEP_ORDER = (
    "check",
    "probe",
    "gpt",
    "esp",
    "shngroot",
    "firmware",
    "payload",
    "selfimage",
    "boot",
)

#: Default Chinese short titles sent in ``step_list[].title``.  The UI may
#: localize/override the text, but ``id`` is the only stable key.
STEP_TITLES = {
    "check": "设备体检",
    "probe": "存储空间评估",
    "gpt": "分区表改写",
    "esp": "ESP 初始化",
    "shngroot": "系统镜像写入",
    "firmware": "厂商固件提取",
    "payload": "载荷导入",
    "selfimage": "安装环境驻留",
    "boot": "收尾与重启",
}

#: First step that performs an irreversible write.  Everything before it leaves
#: the device byte-identical, which is why ``state.json`` may live in tmpfs
#: until ``esp`` completes.
FIRST_DESTRUCTIVE_STEP = "gpt"

#: Step after which ``state.json`` migrates from /tmp to the ESP.
STATE_PROMOTION_STEP = "esp"

#: Steps a user is allowed to ``skip`` after a recoverable failure.
#: ``payload`` can be completed later from macOS; ``selfimage`` is pure
#: convenience.  Everything else is load-bearing for a bootable result.
SKIPPABLE_STEPS = frozenset({"payload", "selfimage"})

# --- Statuses / enums ------------------------------------------------------
STATUS_PENDING = "pending"
STATUS_RUNNING = "running"
STATUS_DONE = "done"
STATUS_FAILED = "failed"
STATUS_SKIPPED = "skipped"

STEP_STATUSES = (
    STATUS_PENDING,
    STATUS_RUNNING,
    STATUS_DONE,
    STATUS_FAILED,
    STATUS_SKIPPED,
)

#: Statuses that ``run_pipeline()`` treats as "no work left for this step".
TERMINAL_STATUSES = frozenset({STATUS_DONE, STATUS_SKIPPED})

LOG_LEVELS = ("debug", "info", "warn", "error")

ASK_KINDS = (
    "confirm",
    "choice",
    "text",
    "password",
    "wifi_select",
    "device_code",
    "usb_pick",
)

#: ``ask`` kinds whose payload must carry a non-empty ``options`` array.
ASK_KINDS_WITH_OPTIONS = frozenset({"choice", "wifi_select", "usb_pick"})

#: ``ask`` kinds whose ``answer.value`` is a boolean rather than a string.
ASK_KINDS_BOOL_ANSWER = frozenset({"confirm", "device_code"})

REBOOT_TARGETS = ("macos", "android", "installer", "none")

WIFI_SECURITIES = (
    "open",
    "wep",
    "wpa-psk",
    "wpa2-psk",
    "wpa3-sae",
    "enterprise",
    "unknown",
)

PAYLOAD_SOURCES = ("github", "usb", "skip")

#: macOS data volume capacity tiers, GiB.  Not losslessly growable after the
#: first ``--init-data``; the UI must hard-confirm before ``gpt``.
DATA_GIB_TIERS = (328, 150, 118, 86)

# --- Message names ---------------------------------------------------------
BACKEND_MESSAGE_TYPES = (
    "hello",
    "step_list",
    "step_status",
    "progress",
    "wifi_scan_result",
    "ask",
    "log",
    "done",
    "fatal",
)

UI_MESSAGE_TYPES = (
    "start",
    "answer",
    "retry",
    "skip",
    "wifi_scan",
    "wifi_join",
    "abort",
)

#: Terminal backend messages: nothing may follow them on stdout.
TERMINAL_MESSAGE_TYPES = frozenset({"done", "fatal"})

# --- Error codes (infrastructure domains owned by backend/) -----------------
ERR_STATE_CORRUPT = "state.corrupt"
ERR_STATE_UNWRITABLE = "state.unwritable"
ERR_STATE_VERSION_MISMATCH = "state.version_mismatch"
ERR_BLOCK_NOT_FOUND = "block.not_found"
ERR_BLOCK_AMBIGUOUS = "block.ambiguous"
ERR_WIFI_SCAN_FAILED = "wifi.scan_failed"
ERR_WIFI_JOIN_FAILED = "wifi.join_failed"
ERR_WIFI_DHCP_FAILED = "wifi.dhcp_failed"
ERR_STEP_MISSING = "step.missing"
ERR_STEP_REQUIRES_UNMET = "step.requires_unmet"
ERR_STEP_MAX_ATTEMPTS = "step.max_attempts"
ERR_STEP_CRASHED = "step.crashed"
ERR_UI_ABORTED = "ui.aborted"
ERR_UI_PROTOCOL_ERROR = "ui.protocol_error"

# --- Exit codes (installerd.py) --------------------------------------------
EXIT_OK = 0
EXIT_FATAL = 2
EXIT_ABORTED = 3
EXIT_USAGE = 4

# --- ESP layout ------------------------------------------------------------
#: Installer-owned subtree on the ESP (p17), relative to the FAT32 root.
ESP_INSTALLER_DIR = "EFI/UniXNU/Installer"
ESP_STATE_RELPATH = ESP_INSTALLER_DIR + "/state.json"
ESP_LOG_RELPATH = ESP_INSTALLER_DIR + "/install.log"
ESP_WORK_RELDIR = ESP_INSTALLER_DIR + "/work"
ESP_BACKUP_RELDIR = ESP_INSTALLER_DIR + "/backup"

#: Pre-``esp`` state location (tmpfs: wiped on power loss by design).
TMP_STATE_PATH = "/tmp/state.json"

#: GPT partition names created by the installer.  p17's GPT *type* must be
#: 0700 and never EF00 (AGENTS.md hard redline).
PART_UNIXNU = "unixnu"
PART_UNIXNU_ESP = "unixnu_esp"


# --- Helpers ---------------------------------------------------------------
def step_index(step: str) -> int:
    """Return the position of *step* in :data:`STEP_ORDER`.

    Raises ``KeyError`` (not ``ValueError``) so callers can treat an unknown
    step id uniformly with an unknown dict key.
    """
    try:
        return STEP_ORDER.index(step)
    except ValueError as exc:  # pragma: no cover - defensive
        raise KeyError(f"unknown step id: {step!r}") from exc


def is_step(step: object) -> bool:
    """True iff *step* is a known step id."""
    return isinstance(step, str) and step in STEP_ORDER


def steps_from(step: str) -> tuple[str, ...]:
    """Return ``STEP_ORDER`` truncated to start at *step* (``--from-step``)."""
    return STEP_ORDER[step_index(step):]


def step_title(step: str) -> str:
    """Return the Chinese short title for *step*."""
    return STEP_TITLES[step] if step in STEP_TITLES else step


def is_destructive(step: str) -> bool:
    """True iff *step* runs at or after the first irreversible write."""
    return step_index(step) >= step_index(FIRST_DESTRUCTIVE_STEP)


def clamp_fraction(value: float) -> float:
    """Clamp a progress fraction into ``[0.0, 1.0]`` like ``emit_progress()``."""
    return max(0.0, min(1.0, float(value)))
