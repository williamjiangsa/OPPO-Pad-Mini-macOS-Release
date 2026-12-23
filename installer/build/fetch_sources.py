#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Download and verify the pinned installer.img source artifacts.

Pin format is the canonical ``<sha256> <bytes> <filename>`` triple shared with
``scripts/firmware_pins.py``.  Because that format has no URL column, each
artifact's download location is carried in a structured comment that
``pinslib.read_pins`` already ignores:

    # url <filename> <url>

All-zero SHA-256 pins are placeholders: they document the *slot* for an
artifact whose digest has not been locked yet.  Fetching them is a hard error
unless ``--allow-placeholder-pins`` is set (in which case the slot is skipped,
never silently treated as a successful download).

Every download is verified against both the pinned digest and the pinned byte
count before it is accepted; a file that is already present and matches its
pin is left alone, which makes the stage idempotent and resumable.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent.parent))

from pinslib import (  # noqa: E402
    ZERO_SHA256,
    fingerprint_file,
    is_placeholder_digest,
    matches_pin,
    read_pins,
)

DEFAULT_PINS = Path(__file__).resolve().parent.parent / "pins" / "sources.pins"
DEFAULT_DEST = Path("work/installer-src")


class PlaceholderPinError(RuntimeError):
    """Raised when an all-zero pin is encountered without an explicit override."""


class MissingUrlError(RuntimeError):
    """Raised when a non-placeholder pin has no ``# url`` directive."""


def read_urls(path: Path) -> dict[str, str]:
    """Parse ``# url <filename> <url>`` directives out of a pin file."""
    urls: dict[str, str] = {}
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        stripped = raw.strip()
        if not stripped.startswith("#"):
            continue
        parts = stripped.lstrip("#").split()
        if len(parts) != 3 or parts[0] != "url":
            continue
        name, url = parts[1], parts[2]
        if not url.startswith(("https://", "http://")):
            raise ValueError(f"{path.name}:{lineno}: url must be http(s): {url!r}")
        if name in urls and urls[name] != url:
            raise ValueError(f"{path.name}:{lineno}: duplicate url for {name}")
        urls[name] = url
    return urls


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
    placeholders: list[str] = []
    for name, variants in pins.items():
        if any(is_placeholder_digest(digest) for digest, _size in variants):
            placeholders.append(name)
    if placeholders and not allow_placeholder:
        listing = ", ".join(placeholders)
        raise PlaceholderPinError(
            f"refusing all-zero placeholder pin(s) for {listing}; "
            f"pass --allow-placeholder-pins to skip those slots "
            f"(digest {ZERO_SHA256})"
        )
    return pins, placeholders


def _verify(path: Path, variants: list[tuple[str, int | None]]) -> bool:
    digest, size = fingerprint_file(path)
    return matches_pin(variants, digest, size)


def fetch_one(
    name: str,
    url: str,
    variants: list[tuple[str, int | None]],
    dest: Path,
    *,
    progress_ndjson: bool = False,
) -> bool:
    """Download ``url`` to ``dest/name`` and verify it against ``variants``.

    Returns True when the file ends up present and matching its pin.
    """
    target = dest / name
    if target.is_file() and _verify(target, variants):
        print(f"fetch: {name} already present and pinned-ok")
        return True

    expected_sha, expected_size = variants[0]
    part = target.with_suffix(target.suffix + ".part")
    part.parent.mkdir(parents=True, exist_ok=True)

    from installer.net import fetch as netfetch  # noqa: E402  (stdlib-only module)

    def _on_progress(done: int, total: int) -> None:
        if progress_ndjson and total:
            import json

            print(
                json.dumps(
                    {
                        "type": "progress",
                        "stage": "fetch",
                        "message": name,
                        "fraction": round(done / total, 4),
                        "bytesDone": done,
                        "bytesTotal": total,
                    }
                ),
                flush=True,
            )

    print(f"fetch: downloading {name} <- {url}")
    with part.open("wb") as sink:
        netfetch.fetch(
            url,
            sink,
            total=expected_size,
            sha256=expected_sha,
            progress=_on_progress if progress_ndjson else None,
        )
    part.replace(target)

    if not _verify(target, variants):
        digest, size = fingerprint_file(target)
        target.unlink(missing_ok=True)
        print(
            f"ERROR: {name} failed pin check (got {digest} {size} B)",
            file=sys.stderr,
        )
        return False
    print(f"fetch: {name} verified ({target.stat().st_size} B)")
    return True


def run(
    pins_path: Path,
    dest: Path,
    *,
    allow_placeholder: bool = False,
    progress_ndjson: bool = False,
    only: list[str] | None = None,
) -> list[str]:
    """Host-side fetch: download every non-placeholder pinned artifact.

    Returns the list of placeholder names that were skipped.
    """
    pins, skipped = check_pins_for_fetch(pins_path, allow_placeholder=allow_placeholder)
    urls = read_urls(pins_path)
    dest.mkdir(parents=True, exist_ok=True)

    wanted = [n for n in pins if n not in skipped and (only is None or n in only)]
    missing_urls = [n for n in wanted if n not in urls]
    if missing_urls:
        raise MissingUrlError(
            "no '# url <name> <url>' directive for: " + ", ".join(missing_urls)
        )

    failures: list[str] = []
    for name in wanted:
        if not fetch_one(
            name, urls[name], pins[name], dest, progress_ndjson=progress_ndjson
        ):
            failures.append(name)
    if failures:
        raise RuntimeError("pin verification failed for: " + ", ".join(failures))
    return skipped


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--pins", type=Path, default=DEFAULT_PINS)
    ap.add_argument("--dest", type=Path, default=DEFAULT_DEST)
    ap.add_argument(
        "--allow-placeholder-pins",
        action="store_true",
        help="skip all-zero pin slots instead of aborting",
    )
    ap.add_argument("--progress-ndjson", action="store_true")
    ap.add_argument("--only", action="append", default=None, help="fetch just this name")
    args = ap.parse_args(argv)
    try:
        skipped = run(
            args.pins,
            args.dest,
            allow_placeholder=args.allow_placeholder_pins,
            progress_ndjson=args.progress_ndjson,
            only=args.only,
        )
    except (OSError, ValueError, PlaceholderPinError, MissingUrlError, RuntimeError) as err:
        print(f"ERROR: {err}", file=sys.stderr)
        return 1
    if skipped:
        print(f"fetch: skipped placeholder pins: {', '.join(skipped)}")
    else:
        print("fetch: pins ok, no placeholders")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
