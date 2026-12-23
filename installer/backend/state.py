#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Crash-safe ``state.json`` store with two-phase (tmpfs -> ESP) placement.

Invariants (``installer/proto/PROTOCOL.md`` section 6):

* **Atomic writes only.**  Write to ``<name>.tmp`` in the same directory,
  ``flush()`` + ``fsync()`` the file, ``os.replace()`` onto the target, then
  ``fsync()`` the directory.  A power loss therefore either leaves the previous
  file or the new one -- never a truncated hybrid.
* **A rolling ``.bak``.**  The previous good copy is kept as ``<name>.bak``
  before each replace, so a torn FAT32 directory entry still leaves one
  readable checkpoint.
* **Two-phase placement.**  Until the ``esp`` step has created and formatted
  p17 there is nothing durable to write to, and by design there must be
  nothing durable: before ``gpt`` the installer has not touched the device, so
  state lives in ``/tmp`` (tmpfs, wiped on power loss).  Once the ESP exists
  the state migrates there via :meth:`StateStore.promote_to_esp`.
* **No secrets.**  WiFi PSKs and GitHub tokens never enter this file.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import json
import os
import time
import uuid
from pathlib import Path
from typing import Any, Iterable, Mapping

from proto.step_ids import (
    ESP_STATE_RELPATH,
    STATE_VERSION,
    STATUS_DONE,
    STATUS_PENDING,
    STEP_ORDER,
    TERMINAL_STATUSES,
    TMP_STATE_PATH,
)


class StateError(Exception):
    """Raised when state cannot be persisted (maps to ``state.unwritable``)."""


def utc_now() -> str:
    """UTC timestamp matching ``state.schema.json#/$defs/timestamp``.

    Second resolution, ``Z`` suffix.  In initramfs the RTC may be wrong; these
    stamps are diagnostics only and must never drive control flow.
    """
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def new_step_record() -> dict[str, Any]:
    """A freshly initialized ``steps[<id>]`` entry."""
    return {
        "status": STATUS_PENDING,
        "attempts": 0,
        "started": None,
        "finished": None,
        "error": None,
        "detail": {},
    }


def new_state(installer_version: str, run_id: str | None = None) -> dict[str, Any]:
    """Build a brand-new ``state.json`` document."""
    stamp = utc_now()
    return {
        "version": STATE_VERSION,
        "run_id": run_id or uuid.uuid4().hex,
        "installer_version": installer_version,
        "created": stamp,
        "updated": stamp,
        "device": {"model": None, "ufs_bytes": None, "slot": None, "battery_pct": None},
        "config": {"data_gib": None, "payload_source": None, "wifi": None},
        "steps": {name: new_step_record() for name in STEP_ORDER},
    }


def _normalize(doc: Any, installer_version: str) -> dict[str, Any]:
    """Repair a loaded document to the schema's required shape.

    Tolerates files written by an older patch release that lacked a key; a
    *version* mismatch is not tolerated and is reported by the caller.
    """
    if not isinstance(doc, dict):
        raise ValueError("state.json root is not an object")
    out = dict(doc)
    out.setdefault("version", STATE_VERSION)
    out.setdefault("run_id", uuid.uuid4().hex)
    out.setdefault("installer_version", installer_version)
    out.setdefault("created", utc_now())
    out.setdefault("updated", out["created"])

    device = out.get("device")
    out["device"] = {
        key: (device or {}).get(key) if isinstance(device, dict) else None
        for key in ("model", "ufs_bytes", "slot", "battery_pct")
    }

    config = out.get("config")
    out["config"] = {
        key: (config or {}).get(key) if isinstance(config, dict) else None
        for key in ("data_gib", "payload_source", "wifi")
    }

    steps_in = out.get("steps")
    steps_in = steps_in if isinstance(steps_in, dict) else {}
    steps_out: dict[str, Any] = {}
    for name in STEP_ORDER:
        rec = steps_in.get(name)
        base = new_step_record()
        if isinstance(rec, dict):
            for key in base:
                if key in rec:
                    base[key] = rec[key]
            if not isinstance(base.get("detail"), dict):
                base["detail"] = {}
            try:
                base["attempts"] = int(base.get("attempts") or 0)
            except (TypeError, ValueError):
                base["attempts"] = 0
        steps_out[name] = base
    out["steps"] = steps_out
    # Drop unknown top-level keys: additionalProperties is false in the schema.
    return {
        key: out[key]
        for key in (
            "version",
            "run_id",
            "installer_version",
            "created",
            "updated",
            "device",
            "config",
            "steps",
        )
    }


def atomic_write_json(path: Path, doc: Mapping[str, Any], *, keep_backup: bool = True) -> None:
    """Atomically serialize *doc* to *path* (tmp + fsync + rename + dir fsync).

    :param keep_backup: copy any existing target to ``<name>.bak`` first.
    :raises StateError: on any I/O failure (the caller maps this to the
        ``state.unwritable`` fatal, which must stop the install).
    """
    path = Path(path)
    payload = json.dumps(doc, ensure_ascii=False, sort_keys=True, indent=2) + "\n"
    tmp = path.with_name(path.name + ".tmp")
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        if keep_backup and path.is_file():
            backup = path.with_name(path.name + ".bak")
            # Copy (not rename): the target must stay in place until replace().
            backup.write_bytes(path.read_bytes())
            _fsync_path(backup)
        with open(tmp, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(payload)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(tmp, path)
        _fsync_dir(path.parent)
    except OSError as exc:
        try:
            tmp.unlink()
        except OSError:
            pass
        raise StateError(f"写入 {path} 失败: {exc}") from exc


def _fsync_path(path: Path) -> None:
    try:
        fd = os.open(str(path), os.O_RDONLY)
    except OSError:
        return
    try:
        os.fsync(fd)
    except OSError:
        # FAT32 via a simple block driver may not support fsync on a file
        # handle; the directory fsync below is the load-bearing one.
        pass
    finally:
        os.close(fd)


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


class StateStore:
    """Load/mutate/persist ``state.json`` across power cycles.

    :param tmp_path: pre-``esp`` location (tmpfs).
    :param esp_path: post-``esp`` location on the ESP; may be set later via
        :meth:`promote_to_esp`.
    :param installer_version: stamped into new documents.
    """

    def __init__(
        self,
        tmp_path: str | os.PathLike[str] = TMP_STATE_PATH,
        esp_path: str | os.PathLike[str] | None = None,
        *,
        installer_version: str = "unknown",
    ) -> None:
        self.tmp_path = Path(tmp_path)
        self.esp_path = Path(esp_path) if esp_path else None
        self.installer_version = installer_version
        self.data: dict[str, Any] = new_state(installer_version)
        #: Which file the last successful load came from (``None`` = fresh).
        self.loaded_from: Path | None = None
        #: Non-fatal problems hit while loading, for ``log``/``install.log``.
        self.load_warnings: list[str] = []

    # --- placement ---------------------------------------------------------
    @property
    def path(self) -> Path:
        """Current authoritative path (ESP once promoted, else tmp)."""
        return self.esp_path if self.esp_path is not None else self.tmp_path

    @property
    def on_esp(self) -> bool:
        """True once state lives on the ESP."""
        return self.esp_path is not None

    @staticmethod
    def esp_state_path(esp_mount: str | os.PathLike[str]) -> Path:
        """Return the canonical ``state.json`` path under an ESP mountpoint."""
        return Path(esp_mount) / ESP_STATE_RELPATH

    # --- load --------------------------------------------------------------
    def load(self) -> bool:
        """Load the newest usable checkpoint.

        Candidate order is ``[esp, esp.bak, tmp, tmp.bak]``: the ESP copy wins
        because it is the one that survives a power cycle.  A candidate that
        does not parse, or whose ``version`` differs, is renamed to
        ``<name>.corrupt`` and the next candidate is tried.  If none is usable
        the store keeps its fresh document.

        :returns: True if an existing checkpoint was adopted.
        """
        for candidate in self._load_candidates():
            if not candidate.is_file():
                continue
            try:
                raw = candidate.read_text(encoding="utf-8")
            except OSError as exc:
                self.load_warnings.append(f"读取 {candidate} 失败: {exc}")
                continue
            try:
                doc = json.loads(raw)
            except (ValueError, UnicodeDecodeError) as exc:
                self.load_warnings.append(f"{candidate} 解析失败（已另存 .corrupt）: {exc}")
                self._quarantine(candidate)
                continue
            if isinstance(doc, dict) and doc.get("version") != STATE_VERSION:
                self.load_warnings.append(
                    f"{candidate} 的 version={doc.get('version')!r} 与当前后端 "
                    f"({STATE_VERSION}) 不兼容（已另存 .corrupt）"
                )
                self._quarantine(candidate)
                continue
            try:
                self.data = _normalize(doc, self.installer_version)
            except ValueError as exc:
                self.load_warnings.append(f"{candidate} 结构不合法（已另存 .corrupt）: {exc}")
                self._quarantine(candidate)
                continue
            self.loaded_from = candidate
            if candidate.name.endswith(".bak"):
                self.load_warnings.append(f"主状态文件不可用，已从备份 {candidate} 恢复")
            # A resumed run keeps its run_id but records the installer build
            # that is actually driving it now.
            self.data["installer_version"] = self.installer_version
            return True
        return False

    def _load_candidates(self) -> Iterable[Path]:
        paths: list[Path] = []
        if self.esp_path is not None:
            paths += [self.esp_path, self.esp_path.with_name(self.esp_path.name + ".bak")]
        paths += [self.tmp_path, self.tmp_path.with_name(self.tmp_path.name + ".bak")]
        return paths

    @staticmethod
    def _quarantine(path: Path) -> None:
        """Move an unusable checkpoint aside so the next boot does not retry it."""
        try:
            os.replace(path, path.with_name(path.name + ".corrupt"))
        except OSError:
            try:
                path.unlink()
            except OSError:
                pass

    # --- save --------------------------------------------------------------
    def save(self) -> None:
        """Persist to :attr:`path` atomically, refreshing ``updated``."""
        self.data["updated"] = utc_now()
        atomic_write_json(self.path, self.data)

    # --- mutation ----------------------------------------------------------
    def step(self, name: str) -> dict[str, Any]:
        """Return the (mutable) record for *name*."""
        if name not in STEP_ORDER:
            raise KeyError(f"unknown step id: {name!r}")
        return self.data["steps"][name]

    def set_step(self, name: str, **fields: Any) -> dict[str, Any]:
        """Update one step record and immediately commit.

        Accepted keys: ``status``, ``attempts``, ``started``, ``finished``,
        ``error``, ``detail``.  Reaching ``done``/``skipped`` clears ``error``
        unless an explicit ``error`` was passed.
        """
        record = self.step(name)
        allowed = {"status", "attempts", "started", "finished", "error", "detail"}
        unknown = set(fields) - allowed
        if unknown:
            raise KeyError(f"set_step got unknown field(s): {sorted(unknown)}")
        if "detail" in fields:
            detail = fields.pop("detail")
            record["detail"] = dict(detail or {})
        record.update(fields)
        if record.get("status") in TERMINAL_STATUSES and "error" not in fields:
            record["error"] = None
        self.save()
        return record

    def set_device(self, **fields: Any) -> dict[str, Any]:
        """Update probed device facts and commit."""
        allowed = {"model", "ufs_bytes", "slot", "battery_pct"}
        unknown = set(fields) - allowed
        if unknown:
            raise KeyError(f"set_device got unknown field(s): {sorted(unknown)}")
        self.data["device"].update(fields)
        self.save()
        return self.data["device"]

    def set_config(self, config: Mapping[str, Any], *, overwrite: bool = False) -> dict[str, Any]:
        """Merge *config* into the persisted configuration and commit.

        On resume the persisted value wins (``overwrite=False``): changing the
        capacity tier halfway would desynchronize the partition table from the
        data volume size.  Conflicting keys are returned so the caller can warn
        the UI.
        """
        current = self.data["config"]
        conflicts: dict[str, Any] = {}
        for key in ("data_gib", "payload_source", "wifi"):
            if key not in config:
                continue
            incoming = config[key]
            if key == "wifi" and isinstance(incoming, Mapping):
                incoming = {k: v for k, v in incoming.items() if k in ("ssid", "saved")}
            existing = current.get(key)
            if existing is not None and existing != incoming and not overwrite:
                conflicts[key] = existing
                continue
            current[key] = incoming
        self.save()
        return conflicts

    # --- promotion ---------------------------------------------------------
    def promote_to_esp(self, esp_path: str | os.PathLike[str]) -> Path:
        """Migrate state from tmpfs to the ESP and make it authoritative.

        Writes atomically to *esp_path*, reads it back and compares it field by
        field against the in-memory document, and only then removes the tmpfs
        copy (and its ``.bak``).  Idempotent: calling it again when already
        promoted just rewrites the ESP copy.

        :raises StateError: if the write or the read-back comparison fails --
            the tmpfs copy is then left intact so the caller can still report a
            safe stopping point.
        """
        target = Path(esp_path)
        previous = self.esp_path
        self.data["updated"] = utc_now()
        atomic_write_json(target, self.data)
        try:
            readback = json.loads(target.read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            self.esp_path = previous
            raise StateError(f"迁移后回读 {target} 失败: {exc}") from exc
        if readback != self.data:
            self.esp_path = previous
            raise StateError(f"迁移后回读 {target} 与内存状态不一致，已保留 /tmp 副本")
        self.esp_path = target
        if self.tmp_path != target:
            for stale in (self.tmp_path, self.tmp_path.with_name(self.tmp_path.name + ".bak")):
                try:
                    stale.unlink()
                except OSError:
                    pass
        return target

    # --- resume ------------------------------------------------------------
    def pending_steps(self) -> tuple[str, ...]:
        """Steps still needing work, in :data:`STEP_ORDER` order."""
        return tuple(
            name
            for name in STEP_ORDER
            if self.data["steps"][name].get("status") not in TERMINAL_STATUSES
        )

    def resume_step(self) -> str | None:
        """First step needing work, or ``None`` when the install is complete."""
        pending = self.pending_steps()
        return pending[0] if pending else None

    def is_complete(self) -> bool:
        """True when every step reached a terminal status."""
        return not self.pending_steps()

    def step_list(self) -> list[dict[str, str]]:
        """Build the ``step_list.steps`` payload for the UI."""
        from proto.step_ids import step_title  # local: keeps module import graph flat

        return [
            {
                "id": name,
                "title": step_title(name),
                "status": self.data["steps"][name].get("status", STATUS_PENDING),
            }
            for name in STEP_ORDER
        ]

    def mark_done(self, name: str, detail: Mapping[str, Any] | None = None) -> dict[str, Any]:
        """Convenience wrapper used by steps that finish out-of-band."""
        return self.set_step(
            name,
            status=STATUS_DONE,
            finished=utc_now(),
            detail=dict(detail or {}),
        )

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"<StateStore path={self.path} run_id={self.data.get('run_id')}>"
