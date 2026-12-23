#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Pin file parser for installer.img source locks.

Format is the same canonical triple used by ``scripts/firmware_pins.py``:

    <sha256> <bytes> <filename>

A digest of 64 ASCII zeros is the *placeholder* sentinels used before the
corresponding tarball has been fetched.  ``fetch_sources`` refuses those
unless ``--allow-placeholder-pins`` is passed.
"""
from __future__ import annotations

import hashlib
import re
from pathlib import Path, PurePosixPath
from typing import Optional

Pin = tuple[str, Optional[int]]

ZERO_SHA256 = "0" * 64


def is_placeholder_digest(digest: str) -> bool:
    return digest.lower() == ZERO_SHA256


def read_pins(path: Path, *, allow_legacy: bool = False) -> dict[str, list[Pin]]:
    """Group canonical ``<sha256> <bytes> <filename>`` rows by filename.

    Kept byte-compatible with ``scripts/firmware_pins.py:read_pins`` so a pin
    file produced for vendor firmware can be reused here without translation.
    """
    entries: dict[str, list[Pin]] = {}
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        parts = raw.split("#", 1)[0].split()
        if not parts:
            continue
        if len(parts) == 3 and parts[1].isdecimal():
            digest, size_text, name = parts
        elif allow_legacy and len(parts) in (2, 3):
            if re.fullmatch(r"[0-9a-fA-F]{64}", parts[0]):
                digest, name = parts[:2]
            else:
                name, digest = parts[:2]
            size_text = parts[2] if len(parts) == 3 else None
        else:
            raise ValueError(f"{path.name}:{lineno}: expected <sha256> <bytes> <filename>")
        rel = PurePosixPath(name)
        if (
            not re.fullmatch(r"[0-9a-fA-F]{64}", digest)
            or (size_text is not None and (not size_text.isdecimal() or int(size_text) <= 0))
            or rel.is_absolute()
            or not rel.parts
            or ".." in rel.parts
            or "\\" in name
            or ":" in name
        ):
            raise ValueError(f"{path.name}:{lineno}: invalid firmware pin")
        pin = (digest.lower(), int(size_text) if size_text is not None else None)
        variants = entries.setdefault(name, [])
        if pin not in variants:
            variants.append(pin)
    if not entries:
        raise ValueError(f"{path.name}: no firmware pins")
    return entries


def fingerprint_file(path: Path) -> tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
            size += len(chunk)
    return h.hexdigest(), size


def matches_pin(variants: list[Pin], digest: str, size: int) -> bool:
    return any(
        digest == expected_sha and (expected_size is None or size == expected_size)
        for expected_sha, expected_size in variants
    )
