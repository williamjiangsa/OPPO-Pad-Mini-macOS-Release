#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Download (or refuse) pinned installer.img source tarballs.

All-zero SHA-256 pins are placeholders: they document the *slot* for a
future GKI/BusyBox/Python tarball without claiming a real digest.  Fetching
them is a hard error unless ``--allow-placeholder-pins`` is set (in which
case the slot is skipped, never silently treated as a successful download).
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from pinslib import ZERO_SHA256, is_placeholder_digest, read_pins  # noqa: E402

REPO = HERE.parent.parent
DEFAULT_PINS = REPO / "installer/pins/sources.pins"


class PlaceholderPinError(RuntimeError):
    """Raised when a all-zero pin is encountered without an explicit override."""


def check_pins_for_fetch(
    pins_path: Path,
    *,
    allow_placeholder: bool = False,
) -> tuple[dict[str, list[tuple[str, int | None]]], list[str]]:
    """Return (parsed pins, names that were skipped as placeholders).

    Raises :class:`PlaceholderPinError` if a zero digest is present and
    ``allow_placeholder`` is false.
    """
    pins = read_pins(pins_path)
    skipped: list[str] = []
    blocked: list[str] = []
    for name, variants in pins.items():
        if any(is_placeholder_digest(digest) for digest, _size in variants):
            if allow_placeholder:
                skipped.append(name)
            else:
                blocked.append(name)
    if blocked:
        listing = ", ".join(blocked)
        raise PlaceholderPinError(
            f"refusing all-zero placeholder pin(s) for {listing}; "
            f"pass --allow-placeholder-pins to skip those slots "
            f"(digest {ZERO_SHA256})"
        )
    return pins, skipped


def fetch_sources(
    pins_path: Path,
    dest_dir: Path,
    *,
    allow_placeholder: bool = False,
) -> list[str]:
    """Host-side fetch.  Currently only validates pins; real HTTP is later.

    Returns the list of placeholder names that were skipped.
    """
    _pins, skipped = check_pins_for_fetch(pins_path, allow_placeholder=allow_placeholder)
    dest_dir.mkdir(parents=True, exist_ok=True)
    return skipped


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--pins", type=Path, default=DEFAULT_PINS)
    ap.add_argument("--dest", type=Path, default=REPO / "work/installer-src")
    ap.add_argument(
        "--allow-placeholder-pins",
        action="store_true",
        help="skip all-zero pin slots instead of aborting",
    )
    args = ap.parse_args(argv)
    try:
        skipped = fetch_sources(
            args.pins, args.dest, allow_placeholder=args.allow_placeholder_pins
        )
    except (OSError, ValueError, PlaceholderPinError) as err:
        print(f"ERROR: {err}", file=sys.stderr)
        return 1
    if skipped:
        print(f"fetch: skipped placeholder pins: {', '.join(skipped)}")
    else:
        print("fetch: pins ok, no placeholders")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
