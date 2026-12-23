#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""Protocol-consistency checks for installer/proto vs the LVGL UI codec.

stdlib only — no jsonschema. Missing proto files skip (merge-order); when
present, type sets and required fields are asserted strictly.
"""
from __future__ import annotations

import importlib.util
import json
import re
import unittest
from pathlib import Path
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
PROTO_DIR = ROOT / "installer/proto"
MESSAGES_SCHEMA = PROTO_DIR / "messages.schema.json"
STATE_SCHEMA = PROTO_DIR / "state.schema.json"
STEP_IDS_PY = PROTO_DIR / "step_ids.py"
PROTOCOL_MD = PROTO_DIR / "PROTOCOL.md"
PROTO_C = ROOT / "installer/ui/src/proto.c"

# Contract from the NDJSON spec (backend→UI / UI→backend).
BACKEND_TO_UI = frozenset(
    {
        "hello",
        "step_list",
        "step_status",
        "progress",
        "wifi_scan_result",
        "ask",
        "log",
        "done",
        "fatal",
    }
)
UI_TO_BACKEND = frozenset(
    {
        "start",
        "answer",
        "retry",
        "skip",
        "wifi_scan",
        "wifi_join",
        "abort",
    }
)
CANONICAL_TYPES = BACKEND_TO_UI | UI_TO_BACKEND
CANONICAL_STEPS = (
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

REQUIRED_BY_TYPE: dict[str, tuple[str, ...]] = {
    "hello": ("type", "proto", "installer_version"),
    "step_list": ("type", "steps"),
    "step_status": ("type", "step", "status"),
    "progress": ("type", "step", "stage", "message", "fraction"),
    "wifi_scan_result": ("type", "networks"),
    "ask": ("type", "id", "kind", "prompt"),
    "log": ("type", "level", "message"),
    "done": ("type", "reboot_target"),
    "fatal": ("type", "code", "message"),
    "start": ("type", "config"),
    "answer": ("type", "id", "value"),
    "retry": ("type", "step"),
    "skip": ("type", "step"),
    "wifi_scan": ("type",),
    "wifi_join": ("type", "ssid", "psk"),
    "abort": ("type",),
}

_IN_TYPE_RE = re.compile(r'strcmp\(\s*type\s*,\s*"([A-Za-z0-9_]+)"\s*\)')
_OUT_TYPE_RE = re.compile(
    r'cJSON_AddStringToObject\(\s*\w+\s*,\s*"type"\s*,\s*"([A-Za-z0-9_]+)"\s*\)'
)
_K_STEPS_RE = re.compile(
    r"k_steps\[PROTO_STEP_COUNT\]\s*=\s*\{([^}]+)\}", re.S
)


def _load_json(path: Path) -> Any:
    return json.loads(path.read_text(encoding="utf-8"))


def _schema_type_consts(node: Any, found: set[str] | None = None) -> set[str]:
    """Walk a JSON Schema document and collect properties.type const/enum values."""
    if found is None:
        found = set()
    if isinstance(node, dict):
        props = node.get("properties")
        if isinstance(props, dict):
            typ = props.get("type")
            if isinstance(typ, dict):
                const = typ.get("const")
                if isinstance(const, str):
                    found.add(const)
                enum = typ.get("enum")
                if isinstance(enum, list):
                    found.update(x for x in enum if isinstance(x, str))
            elif isinstance(typ, str) and typ in CANONICAL_TYPES:
                found.add(typ)
        for key in ("oneOf", "anyOf", "allOf", "prefixItems"):
            val = node.get(key)
            if isinstance(val, list):
                for item in val:
                    _schema_type_consts(item, found)
        for key in ("$defs", "definitions", "items", "if", "then", "else", "not"):
            val = node.get(key)
            if val is not None:
                _schema_type_consts(val, found)
        extra = node.get("enum")
        if isinstance(extra, list) and node.get("type") == "string":
            found.update(x for x in extra if isinstance(x, str) and x in CANONICAL_TYPES)
        for v in node.values():
            if isinstance(v, (dict, list)):
                _schema_type_consts(v, found)
    elif isinstance(node, list):
        for item in node:
            _schema_type_consts(item, found)
    return found


def _proto_c_types(src: str) -> tuple[set[str], set[str]]:
    inbound = set(_IN_TYPE_RE.findall(src))
    outbound = set(_OUT_TYPE_RE.findall(src))
    return inbound, outbound


def _proto_c_steps(src: str) -> list[str]:
    m = _K_STEPS_RE.search(src)
    if not m:
        return []
    return re.findall(r'"([A-Za-z0-9_]+)"', m.group(1))


def _load_step_order(path: Path) -> list[str]:
    spec = importlib.util.spec_from_file_location("installer_step_ids", path)
    if spec is None or spec.loader is None:
        raise unittest.SkipTest(f"cannot import {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    order = getattr(mod, "STEP_ORDER", None)
    if order is None:
        raise AssertionError(f"{path} has no STEP_ORDER")
    return [str(x) for x in list(order)]


def _steps_declared_in_protocol_md(text: str) -> list[str]:
    m = re.search(r"STEP_ORDER\s*=\s*\[([^\]]+)\]", text)
    if m:
        ids = [a or b for a, b in re.findall(r"'([^']+)'|\"([^\"]+)\"", m.group(1))]
        if ids:
            return ids
    # Ordered first hits of canonical ids (and self-image alias) in backticks or table cells.
    found: list[str] = []
    seen: set[str] = set()
    for raw in re.findall(r"`([A-Za-z0-9_-]+)`", text):
        key = "selfimage" if raw in ("selfimage", "self-image") else raw
        if key in CANONICAL_STEPS and key not in seen:
            seen.add(key)
            found.append(raw if raw in CANONICAL_STEPS else key)
    return found


def _json_fences(text: str) -> list[dict[str, Any]]:
    blobs: list[dict[str, Any]] = []
    for raw in re.findall(r"```(?:json)?\s*(\{.*?\})\s*```", text, re.S):
        try:
            obj = json.loads(raw)
        except json.JSONDecodeError:
            continue
        if isinstance(obj, dict) and isinstance(obj.get("type"), str):
            blobs.append(obj)
    return blobs


class InstallerProtoTests(unittest.TestCase):
    def test_schema_json_parseable(self) -> None:
        if not MESSAGES_SCHEMA.is_file() or not STATE_SCHEMA.is_file():
            self.skipTest("installer/proto schema JSON not in this tree yet")
        for path in (MESSAGES_SCHEMA, STATE_SCHEMA):
            obj = _load_json(path)
            self.assertIsInstance(obj, dict, f"{path.name} must be a JSON object")
            self.assertTrue(obj, f"{path.name} must not be empty")

    def test_step_order_matches_protocol_md(self) -> None:
        if not STEP_IDS_PY.is_file() or not PROTOCOL_MD.is_file():
            self.skipTest("step_ids.py / PROTOCOL.md not in this tree yet")
        order = _load_step_order(STEP_IDS_PY)
        self.assertEqual(
            tuple(order),
            CANONICAL_STEPS,
            "STEP_ORDER must be the nine installer step ids",
        )
        declared = _steps_declared_in_protocol_md(PROTOCOL_MD.read_text(encoding="utf-8"))
        self.assertEqual(
            [x if x != "self-image" else "selfimage" for x in declared],
            list(CANONICAL_STEPS),
            "PROTOCOL.md step id declaration must match STEP_ORDER",
        )

    def test_proto_c_type_tables(self) -> None:
        if not PROTO_C.is_file():
            self.skipTest("installer/ui/src/proto.c missing")
        src = PROTO_C.read_text(encoding="utf-8")
        inbound, outbound = _proto_c_types(src)
        self.assertEqual(inbound, set(BACKEND_TO_UI), "proto.c inbound type table")
        self.assertEqual(outbound, set(UI_TO_BACKEND), "proto.c outbound type table")
        c_steps = _proto_c_steps(src)
        self.assertEqual(tuple(c_steps), CANONICAL_STEPS, "proto.c k_steps")

    def test_message_types_match_proto_c(self) -> None:
        if not MESSAGES_SCHEMA.is_file() or not PROTO_C.is_file():
            self.skipTest("messages.schema.json or proto.c not in this tree yet")
        src = PROTO_C.read_text(encoding="utf-8")
        inbound, outbound = _proto_c_types(src)
        schema_types = _schema_type_consts(_load_json(MESSAGES_SCHEMA))
        self.assertEqual(
            schema_types,
            inbound | outbound,
            "messages.schema.json type set must match proto.c codec tables",
        )

    def test_protocol_md_example_required_fields(self) -> None:
        if not PROTOCOL_MD.is_file():
            self.skipTest("PROTOCOL.md not in this tree yet")
        examples = _json_fences(PROTOCOL_MD.read_text(encoding="utf-8"))
        if not examples:
            self.skipTest("PROTOCOL.md has no JSON example objects")
        checked = 0
        for obj in examples:
            typ = obj["type"]
            if typ not in REQUIRED_BY_TYPE:
                self.fail(f"PROTOCOL.md example has unknown type {typ!r}: {obj}")
            missing = [k for k in REQUIRED_BY_TYPE[typ] if k not in obj]
            self.assertEqual(
                missing,
                [],
                f"PROTOCOL.md example type={typ!r} missing required fields {missing}: {obj}",
            )
            checked += 1
        self.assertGreater(checked, 0)


if __name__ == "__main__":
    unittest.main()
