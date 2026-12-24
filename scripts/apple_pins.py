#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Load pins/apple.lock.toml — the single source of truth for pinned Apple macOS.

Wired consumers (this change-set):
  scripts/build_shngroot.py
  board/opd2515/scripts/build-opd2515-drivers.py

Self-check (frozen 26C5035r literals as expected values):
  python3 scripts/apple_pins.py --verify-pins
"""
from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path
from typing import Any

try:
    import tomllib  # Python 3.11+
except ImportError as exc:  # pragma: no cover
    raise SystemExit("scripts/apple_pins.py requires Python 3.11+ (stdlib tomllib)") from exc

LOCK_REL = Path("pins") / "apple.lock.toml"

# Frozen pre-refactor literals from:
#   scripts/build_shngroot.py:58-104, :1525, :1550, :1645
#   board/opd2515/scripts/build-opd2515-drivers.py:30
#   board/opd2515/board.toml:20, :264
#   tools/tablet/OPDUpdater/OPDUpdaterCore.swift:28-32
#   scripts/ota_local_build.py:59 (kernelcache; stored in lock, not yet wired)
# --verify-pins asserts the lock file parses to exactly these values.
EXPECTED: dict[str, Any] = {
    "build": "26C5035r",
    "version": "27.3",
    "product": "Mac17,11",
    "device_class": "k114cap",
    "chip_id": 0x6050,
    "chip_id_hex": "6050",
    "board_id": 4,
    "os_profile": "macos-27.3-26C5035r",
    "ipsw_url": (
        "https://updates.cdn-apple.com/2026FallSeed/"
        "53df7654-4865-4259-8dae-30177b76f104/"
        "UniversalMac_27.3_26C5035r_Restore.ipsw"
    ),
    "ipsw_filename": "UniversalMac_27.3_26C5035r_Restore.ipsw",
    "kernelcache_sha256": "d1003b5143ffd88439b4d45b6017f587171cfe6855660bed05370a2ea5db9fe9",
    "shngroot_cache_dir": ".shngroot-cache/26C5035r",
    "shngroot_out": "shngroot-opd2515-26C5035r.img",
    "shngroot_report": "shngroot-opd2515-26C5035r.json",
    "unixnu_os_out": "out/opd2515/macos-27.3-26C5035r",
    "vroot_content_sha256": "01a067531ff2fc3c200718373aabdefb1c64642859e50afa8cb9661c74a3dfd1",
    "vroot_official_bundle_sha256": "51a95d311f3d4174cb2aed739a45c3eb466b995d8d89a98d4fe26f65f3f1d620",
    "windows": [
        {
            "name": "OS",
            "component": "OS",
            "volume_uuid": "84581E99-85BE-4957-AC53-2947E887B3E4",
            "image_bytes": 14493417472,
            "blocks": 3538432,
            "image_sha256": "40d8282eb8650da9b4d7437a981764c48d47ee4bdc5b8b362248f25ecbce0e70",
            "table_sha256": "f10b77a0b2f0475c296a66c69ec3c1d26598dbca3e6b09751a0b1cc31af533b0",
        },
        {
            "name": "SystemOS",
            "component": "Cryptex1,SystemOS",
            "volume_uuid": "6678E466-2F88-4C56-9408-DC7361BAA0BA",
            "image_bytes": 2917138432,
            "blocks": 712192,
            "image_sha256": "14330ed990fe7022114b10718f4defe3049d49b6e5d52fd3ac71a487541cd1f3",
            "table_sha256": "48402d8eccea26cd5e226830f97a08fe3c1d8d2265bdd38977c39b761a79d608",
        },
        {
            "name": "App",
            "component": "Cryptex1,AppOS",
            "volume_uuid": "F2AEA010-C8EB-4AF8-92A9-4B90781CD668",
            "image_bytes": 54525952,
            "blocks": 13312,
            "image_sha256": "797bb1e07e354e80e75d3be2658d8f586b343dbdc05cb93cb880e772ab0d23d1",
            "table_sha256": "8e0bfe4d34f4bda99b8f04fb2dc7af157ebf587631ed093b344023c4a092ec62",
        },
    ],
    "trustcaches": [
        ("OS", "05cc954fe7395ce37d838574f245403bdecd3ff345cdcbb1d7524984ce338f55"),
        ("Cryptex1,SystemOS", "28053cd170ead6c723f1d9e27ea8a0a5f94af91f19b961319751cfd8aa7b3eb3"),
        ("Cryptex1,AppOS", "1db4326f40b9e7a81d58da167bfc448a2f22479854beab0132ee18dd2e004c58"),
    ],
}

_WINDOW_KEYS = (
    "name",
    "component",
    "volume_uuid",
    "image_bytes",
    "blocks",
    "image_sha256",
    "table_sha256",
)


class ApplePinsError(RuntimeError):
    pass


def _require(table: dict[str, Any], key: str, *, where: str) -> Any:
    if key not in table:
        raise ApplePinsError(f"{where}: missing key {key!r}")
    return table[key]


def _require_str(table: dict[str, Any], key: str, *, where: str) -> str:
    val = _require(table, key, where=where)
    if not isinstance(val, str) or not val:
        raise ApplePinsError(f"{where}: {key!r} must be a non-empty string")
    return val


def _require_int(table: dict[str, Any], key: str, *, where: str) -> int:
    val = _require(table, key, where=where)
    if isinstance(val, bool) or not isinstance(val, int):
        raise ApplePinsError(f"{where}: {key!r} must be an integer")
    return val


def find_lock_path(start: Path | None = None) -> Path:
    env = os.environ.get("APPLE_LOCK_TOML")
    if env:
        path = Path(env).expanduser()
        if not path.is_file():
            raise ApplePinsError(f"APPLE_LOCK_TOML is not a file: {path}")
        return path.resolve()

    here = Path(__file__).resolve()
    sibling = here.parent.parent / LOCK_REL
    if sibling.is_file():
        return sibling

    roots: list[Path] = []
    if start is not None:
        roots.append(Path(start).resolve())
    roots.append(Path.cwd().resolve())
    seen: set[Path] = set()
    for root in roots:
        cur = root if root.is_dir() else root.parent
        for parent in [cur, *cur.parents]:
            if parent in seen:
                continue
            seen.add(parent)
            cand = parent / LOCK_REL
            if cand.is_file():
                return cand
    raise ApplePinsError(
        f"{LOCK_REL} not found (looked next to scripts/ and from cwd); "
        "set APPLE_LOCK_TOML or run from the public repo"
    )


def _parse_windows(raw: Any) -> list[dict[str, Any]]:
    if not isinstance(raw, list) or not raw:
        raise ApplePinsError("[[windows]] must be a non-empty array of tables")
    out: list[dict[str, Any]] = []
    for i, item in enumerate(raw):
        where = f"[[windows]][{i}]"
        if not isinstance(item, dict):
            raise ApplePinsError(f"{where}: expected a table")
        win: dict[str, Any] = {
            "name": _require_str(item, "name", where=where),
            "component": _require_str(item, "component", where=where),
            "volume_uuid": _require_str(item, "volume_uuid", where=where),
            "image_bytes": _require_int(item, "image_bytes", where=where),
            "blocks": _require_int(item, "blocks", where=where),
            "image_sha256": _require_str(item, "image_sha256", where=where).lower(),
            "table_sha256": _require_str(item, "table_sha256", where=where).lower(),
        }
        extra = set(item) - set(_WINDOW_KEYS)
        if extra:
            raise ApplePinsError(f"{where}: unexpected keys {sorted(extra)}")
        out.append(win)
    return out


def _parse_trustcaches(raw: Any) -> list[tuple[str, str]]:
    if not isinstance(raw, list) or not raw:
        raise ApplePinsError("[ipsw.trustcaches] must be a non-empty array of tables")
    out: list[tuple[str, str]] = []
    for i, item in enumerate(raw):
        where = f"[ipsw.trustcaches][{i}]"
        if not isinstance(item, dict):
            raise ApplePinsError(f"{where}: expected a table")
        out.append(
            (
                _require_str(item, "name", where=where),
                _require_str(item, "sha256", where=where).lower(),
            )
        )
    return out


class ApplePins:
    """Parsed apple.lock.toml. Plain class so importlib loaders do not need sys.modules."""

    __slots__ = (
        "lock_path",
        "build",
        "version",
        "product",
        "device_class",
        "chip_id",
        "chip_id_hex",
        "board_id",
        "os_profile",
        "ipsw_url",
        "ipsw_filename",
        "kernelcache_sha256",
        "shngroot_cache_dir",
        "shngroot_out",
        "shngroot_report",
        "unixnu_os_out",
        "vroot_content_sha256",
        "vroot_official_bundle_sha256",
        "windows",
        "trustcaches",
    )

    def __init__(
        self,
        *,
        lock_path: Path,
        build: str,
        version: str,
        product: str,
        device_class: str,
        chip_id: int,
        chip_id_hex: str,
        board_id: int,
        os_profile: str,
        ipsw_url: str,
        ipsw_filename: str,
        kernelcache_sha256: str,
        shngroot_cache_dir: str,
        shngroot_out: str,
        shngroot_report: str,
        unixnu_os_out: str,
        vroot_content_sha256: str,
        vroot_official_bundle_sha256: str,
        windows: tuple[dict[str, Any], ...],
        trustcaches: tuple[tuple[str, str], ...],
    ) -> None:
        self.lock_path = lock_path
        self.build = build
        self.version = version
        self.product = product
        self.device_class = device_class
        self.chip_id = chip_id
        self.chip_id_hex = chip_id_hex
        self.board_id = board_id
        self.os_profile = os_profile
        self.ipsw_url = ipsw_url
        self.ipsw_filename = ipsw_filename
        self.kernelcache_sha256 = kernelcache_sha256
        self.shngroot_cache_dir = shngroot_cache_dir
        self.shngroot_out = shngroot_out
        self.shngroot_report = shngroot_report
        self.unixnu_os_out = unixnu_os_out
        self.vroot_content_sha256 = vroot_content_sha256
        self.vroot_official_bundle_sha256 = vroot_official_bundle_sha256
        self.windows = windows
        self.trustcaches = trustcaches

    @property
    def target_profile(self) -> dict[str, Any]:
        """Shape consumed by scripts/build_shngroot.py as TARGET_PROFILE."""
        return {
            "product": self.product,
            "version": self.version,
            "build": self.build,
            "device_class": self.device_class,
            "chip_id": self.chip_id,
            "board_id": self.board_id,
        }

    @property
    def pinned_windows(self) -> list[dict[str, Any]]:
        """Shape consumed by scripts/build_shngroot.py as PINNED_WINDOWS."""
        return [dict(w) for w in self.windows]

    def as_expected_dict(self) -> dict[str, Any]:
        return {
            "build": self.build,
            "version": self.version,
            "product": self.product,
            "device_class": self.device_class,
            "chip_id": self.chip_id,
            "chip_id_hex": self.chip_id_hex,
            "board_id": self.board_id,
            "os_profile": self.os_profile,
            "ipsw_url": self.ipsw_url,
            "ipsw_filename": self.ipsw_filename,
            "kernelcache_sha256": self.kernelcache_sha256,
            "shngroot_cache_dir": self.shngroot_cache_dir,
            "shngroot_out": self.shngroot_out,
            "shngroot_report": self.shngroot_report,
            "unixnu_os_out": self.unixnu_os_out,
            "vroot_content_sha256": self.vroot_content_sha256,
            "vroot_official_bundle_sha256": self.vroot_official_bundle_sha256,
            "windows": [dict(w) for w in self.windows],
            "trustcaches": list(self.trustcaches),
        }


def load_apple_pins(path: Path | None = None) -> ApplePins:
    lock = Path(path).resolve() if path is not None else find_lock_path()
    try:
        raw = lock.read_bytes()
    except OSError as exc:
        raise ApplePinsError(f"cannot read {lock}: {exc}") from exc
    try:
        data = tomllib.loads(raw.decode("utf-8"))
    except tomllib.TOMLDecodeError as exc:
        raise ApplePinsError(f"{lock}: TOML parse error: {exc}") from exc

    macos = data.get("macos")
    ipsw = data.get("ipsw")
    paths = data.get("paths")
    vroot = data.get("vroot")
    if not isinstance(macos, dict):
        raise ApplePinsError(f"{lock}: missing [macos]")
    if not isinstance(ipsw, dict):
        raise ApplePinsError(f"{lock}: missing [ipsw]")
    if not isinstance(paths, dict):
        raise ApplePinsError(f"{lock}: missing [paths]")
    if not isinstance(vroot, dict):
        raise ApplePinsError(f"{lock}: missing [vroot]")

    kc = ipsw.get("kernelcache")
    if not isinstance(kc, dict):
        raise ApplePinsError(f"{lock}: missing [ipsw.kernelcache]")

    chip_id = _require_int(macos, "chip_id", where="[macos]")
    chip_id_hex = _require_str(macos, "chip_id_hex", where="[macos]").lower()
    if int(chip_id_hex, 16) != chip_id:
        raise ApplePinsError(
            f"[macos]: chip_id_hex={chip_id_hex!r} does not match chip_id={chip_id:#x}"
        )

    windows = _parse_windows(data.get("windows"))
    trustcaches = _parse_trustcaches(ipsw.get("trustcaches"))

    return ApplePins(
        lock_path=lock,
        build=_require_str(macos, "build", where="[macos]"),
        version=_require_str(macos, "version", where="[macos]"),
        product=_require_str(macos, "product", where="[macos]"),
        device_class=_require_str(macos, "device_class", where="[macos]"),
        chip_id=chip_id,
        chip_id_hex=chip_id_hex,
        board_id=_require_int(macos, "board_id", where="[macos]"),
        os_profile=_require_str(macos, "os_profile", where="[macos]"),
        ipsw_url=_require_str(ipsw, "url", where="[ipsw]"),
        ipsw_filename=_require_str(ipsw, "filename", where="[ipsw]"),
        kernelcache_sha256=_require_str(kc, "sha256", where="[ipsw.kernelcache]").lower(),
        shngroot_cache_dir=_require_str(paths, "shngroot_cache_dir", where="[paths]"),
        shngroot_out=_require_str(paths, "shngroot_out", where="[paths]"),
        shngroot_report=_require_str(paths, "shngroot_report", where="[paths]"),
        unixnu_os_out=_require_str(paths, "unixnu_os_out", where="[paths]"),
        vroot_content_sha256=_require_str(vroot, "content_sha256", where="[vroot]").lower(),
        vroot_official_bundle_sha256=_require_str(
            vroot, "official_bundle_sha256", where="[vroot]"
        ).lower(),
        windows=tuple(windows),
        trustcaches=tuple(trustcaches),
    )


def verify_pins(path: Path | None = None) -> list[str]:
    """Return a list of mismatch descriptions; empty means lock == frozen literals."""
    pins = load_apple_pins(path)
    got = pins.as_expected_dict()
    mismatches: list[str] = []
    for key, expected in EXPECTED.items():
        actual = got.get(key)
        if actual != expected:
            mismatches.append(f"{key}: expected {expected!r}, got {actual!r}")
    extra = set(got) - set(EXPECTED)
    if extra:
        mismatches.append(f"unexpected parsed keys: {sorted(extra)}")
    missing = set(EXPECTED) - set(got)
    if missing:
        mismatches.append(f"missing parsed keys: {sorted(missing)}")
    return mismatches


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--verify-pins",
        action="store_true",
        help="Assert every parsed lock-file value equals the frozen 26C5035r literals",
    )
    ap.add_argument(
        "--lock",
        type=Path,
        default=None,
        help="Override path to apple.lock.toml (default: search / APPLE_LOCK_TOML)",
    )
    args = ap.parse_args(argv)
    try:
        if args.verify_pins:
            mismatches = verify_pins(args.lock)
            if mismatches:
                print("FAIL: pins/apple.lock.toml does not match frozen 26C5035r literals:", file=sys.stderr)
                for row in mismatches:
                    print(f"  {row}", file=sys.stderr)
                return 1
            pins = load_apple_pins(args.lock)
            n = len(EXPECTED)
            print(
                f"PASS: {n} pin fields match frozen 26C5035r literals "
                f"({pins.lock_path})"
            )
            return 0
        pins = load_apple_pins(args.lock)
        print(f"lock: {pins.lock_path}")
        print(f"build: {pins.build}  os_profile: {pins.os_profile}")
        print(f"ipsw: {pins.ipsw_url}")
        return 0
    except ApplePinsError as err:
        print(f"ERROR: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
