#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""HTTP Range chunked downloader for installer initramfs (stdlib only)."""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import re
import sys
import tempfile
import time
import urllib.error
import urllib.request
from dataclasses import dataclass
from pathlib import Path
from typing import Any, BinaryIO, Callable, Iterator

DEFAULT_CHUNK = 32 * 1024 * 1024
_CONTENT_RANGE_RE = re.compile(
    r"^bytes\s+(\d+)-(\d+)/(\d+|\*)$", re.IGNORECASE
)

ProgressCallback = Callable[[int, int | None], None]


class FetchError(Exception):
    """Base class for fetch failures."""


class FetchRangeNotSupportedError(FetchError):
    """Server returned 200 while a byte offset resume was requested."""


class FetchHTTPStatusError(FetchError):
    """Unexpected HTTP status for a ranged request."""


class FetchContentRangeError(FetchError):
    """Content-Range header missing or does not match the requested interval."""


class FetchChecksumError(FetchError):
    """Downloaded payload SHA-256 does not match the expected digest."""


class FetchNetworkError(FetchError):
    """Transient network failure persisted after all retries."""


class FetchShortReadError(FetchError):
    """Response body shorter than the negotiated byte range."""


@dataclass(frozen=True)
class FetchResult:
    url: str
    bytes_written: int
    sha256_hex: str | None
    resumed_chunks: int


def _parse_content_range(value: str | None) -> tuple[int, int, int | None]:
    if not value:
        raise FetchContentRangeError("missing Content-Range header")
    m = _CONTENT_RANGE_RE.match(value.strip())
    if not m:
        raise FetchContentRangeError(f"malformed Content-Range: {value!r}")
    start, end = int(m.group(1)), int(m.group(2))
    total_s = m.group(3)
    total = None if total_s == "*" else int(total_s)
    if end < start:
        raise FetchContentRangeError(f"invalid Content-Range interval: {value!r}")
    return start, end, total


def _atomic_write_json(path: Path, payload: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(
        prefix=f".{path.name}.", suffix=".tmp", dir=path.parent
    )
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, separators=(",", ":"), sort_keys=True)
            fh.write("\n")
        os.replace(tmp, path)
    except Exception:
        with contextlib.suppress(OSError):
            os.unlink(tmp)
        raise


def _load_part_state(path: Path) -> dict[str, Any] | None:
    if not path.is_file():
        return None
    with path.open(encoding="utf-8") as fh:
        return json.load(fh)


def _chunk_bounds(index: int, chunk_size: int, total: int) -> tuple[int, int]:
    start = index * chunk_size
    if start >= total:
        raise IndexError(index)
    end = min(start + chunk_size - 1, total - 1)
    return start, end


def _iter_chunk_indices(total: int, chunk_size: int) -> Iterator[int]:
    if total <= 0:
        return
    n = (total + chunk_size - 1) // chunk_size
    yield from range(n)


def _head_content_length(url: str, retries: int) -> int:
    headers = {"Accept-Encoding": "identity", "User-Agent": "OPD2515-Installer-Fetch/1.0"}
    last_err: Exception | None = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(url, headers=headers, method="HEAD")
            with urllib.request.urlopen(req, timeout=120) as resp:
                if resp.status != 200:
                    raise FetchHTTPStatusError(
                        f"HEAD expected HTTP 200, got {resp.status}"
                    )
                cl = resp.headers.get("Content-Length")
                if cl is None:
                    raise FetchHTTPStatusError("HEAD missing Content-Length")
                length = int(cl)
                if length < 0:
                    raise FetchHTTPStatusError(f"invalid Content-Length: {length}")
                return length
        except FetchError:
            raise
        except (OSError, urllib.error.URLError, urllib.error.HTTPError) as err:
            if isinstance(err, urllib.error.HTTPError):
                code = err.code
                err.close()
                if code not in (408, 425, 429, 500, 502, 503, 504):
                    raise FetchHTTPStatusError(f"HEAD failed: HTTP {code}") from err
            last_err = err
            if attempt + 1 == retries:
                break
            time.sleep(min(16.0, 2.0**attempt))
    raise FetchNetworkError(f"HEAD failed after {retries} attempts: {last_err}") from last_err


def _fetch_range(
    url: str,
    start: int,
    end: int,
    *,
    retries: int,
    resume_active: bool,
) -> tuple[bytes, int | None]:
    """Return body and total size from Content-Range (when present)."""
    headers = {
        "Accept-Encoding": "identity",
        "User-Agent": "OPD2515-Installer-Fetch/1.0",
        "Range": f"bytes={start}-{end}",
    }
    expected_len = end - start + 1
    last_err: Exception | None = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(url, headers=headers, method="GET")
            with urllib.request.urlopen(req, timeout=180) as resp:
                status = resp.status
                if status == 200:
                    raise FetchRangeNotSupportedError(
                        "server returned HTTP 200 full body; byte-range download is not supported"
                    )
                if status != 206:
                    raise FetchHTTPStatusError(
                        f"range bytes={start}-{end} expected HTTP 206, got {status}"
                    )
                cr = _parse_content_range(resp.headers.get("Content-Range"))
                got_start, got_end, total = cr
                if got_start != start or got_end != end:
                    raise FetchContentRangeError(
                        f"Content-Range {got_start}-{got_end} does not match "
                        f"requested bytes={start}-{end}"
                    )
                buf = bytearray()
                while len(buf) < expected_len:
                    part = resp.read(min(1 << 20, expected_len - len(buf)))
                    if not part:
                        break
                    buf.extend(part)
                if len(buf) != expected_len:
                    raise FetchShortReadError(
                        f"short range read: got {len(buf)} of {expected_len} "
                        f"(bytes={start}-{end})"
                    )
                return bytes(buf), total
        except FetchError:
            raise
        except (OSError, urllib.error.URLError, urllib.error.HTTPError) as err:
            if isinstance(err, urllib.error.HTTPError):
                code = err.code
                err.close()
                if code == 416:
                    raise FetchHTTPStatusError(
                        f"range bytes={start}-{end} not satisfiable: HTTP 416"
                    ) from err
                if code not in (408, 425, 429, 500, 502, 503, 504):
                    raise FetchHTTPStatusError(
                        f"range bytes={start}-{end} failed: HTTP {code}"
                    ) from err
            last_err = err
            if attempt + 1 == retries:
                break
            time.sleep(min(16.0, 2.0**attempt))
    raise FetchNetworkError(
        f"range bytes={start}-{end} failed after {retries} attempts: {last_err}"
    ) from last_err


def _replay_chunk_hash(
    hasher: hashlib._Hash, sink: BinaryIO, start: int, length: int
) -> None:
    read = getattr(sink, "read", None)
    if callable(read):
        sink.seek(start)
        remaining = length
        while remaining > 0:
            block = read(min(1 << 20, remaining))
            if not block:
                raise FetchShortReadError(
                    f"cannot hash resumed chunk at {start}: short read"
                )
            hasher.update(block)
            remaining -= len(block)
        return
    raise FetchError(
        "sink has no read(); cannot verify sha256 across resumed chunks"
    )


def _resolve_state_path(sink: BinaryIO, state_path: Path | None) -> Path | None:
    if state_path is not None:
        return state_path
    name = getattr(sink, "name", None)
    if not name or name == "<stdin>":
        return None
    return Path(name).with_suffix(Path(name).suffix + ".part.json")


def fetch(
    url: str,
    sink: BinaryIO,
    *,
    total: int | None = None,
    sha256: str | None = None,
    chunk: int = DEFAULT_CHUNK,
    resume_offset: int = 0,
    retries: int = 5,
    progress: ProgressCallback | None = None,
    state_path: Path | str | None = None,
    use_part_state: bool = True,
) -> FetchResult:
    if chunk <= 0:
        raise ValueError("chunk must be positive")
    if resume_offset < 0:
        raise ValueError("resume_offset must be non-negative")

    state_file = _resolve_state_path(sink, Path(state_path) if state_path else None)
    completed: set[int] = set()
    resumed = 0

    if use_part_state and state_file is not None and state_file.is_file():
        saved = _load_part_state(state_file)
        if saved:
            if saved.get("url") not in (None, url):
                raise FetchError(
                    f"part state URL mismatch: {saved.get('url')!r} vs {url!r}"
                )
            if saved.get("chunk_size") not in (None, chunk):
                raise FetchError("part state chunk_size does not match request")
            if sha256 and saved.get("sha256") not in (None, sha256.lower()):
                raise FetchError("part state sha256 does not match request")
            if total is None and saved.get("total") is not None:
                total = int(saved["total"])
            elif total is not None and saved.get("total") not in (None, total):
                raise FetchError("part state total does not match request")
            for idx in saved.get("completed_chunks", []):
                completed.add(int(idx))
            resumed = len(completed)

    if total is None:
        total = _head_content_length(url, retries)

    if resume_offset > 0:
        skip = resume_offset // chunk
        if resume_offset % chunk != 0:
            raise FetchError("resume_offset must be chunk-aligned")
        for i in range(skip):
            completed.add(i)

    sha256_expected = sha256.lower() if sha256 else None
    hasher = hashlib.sha256() if sha256_expected else None
    bytes_done = 0
    for idx in _iter_chunk_indices(total, chunk):
        start, end = _chunk_bounds(idx, chunk, total)
        if idx in completed:
            if hasher is not None:
                _replay_chunk_hash(hasher, sink, start, end - start + 1)
            bytes_done = end + 1
            if progress is not None:
                progress(bytes_done, total)
            continue

        resume_active = resume_offset > 0 or bool(completed) or start > 0
        data, cr_total = _fetch_range(
            url, start, end, retries=retries, resume_active=resume_active
        )
        if cr_total is not None and cr_total != total:
            total = cr_total
            start, end = _chunk_bounds(idx, chunk, total)

        sink.seek(start)
        sink.write(data)
        sink.flush()
        if hasher is not None:
            hasher.update(data)
        completed.add(idx)
        bytes_done = end + 1

        if progress is not None:
            progress(bytes_done, total)

        if use_part_state and state_file is not None:
            _atomic_write_json(
                state_file,
                {
                    "url": url,
                    "total": total,
                    "chunk_size": chunk,
                    "completed_chunks": sorted(completed),
                    "sha256": sha256_expected,
                },
            )

    if bytes_done < total:
        sink.seek(0, os.SEEK_END)
        if sink.tell() < total:
            raise FetchShortReadError(
                f"download incomplete: {sink.tell()} of {total} bytes on sink"
            )

    digest: str | None = None
    if sha256_expected:
        assert hasher is not None
        digest = hasher.hexdigest()
        if digest != sha256_expected:
            if state_file is not None and state_file.is_file():
                state_file.unlink()
            raise FetchChecksumError(
                f"sha256 mismatch: expected {sha256_expected}, got {digest}"
            )

    if state_file is not None and state_file.is_file():
        state_file.unlink()

    return FetchResult(
        url=url,
        bytes_written=total,
        sha256_hex=digest,
        resumed_chunks=resumed,
    )


def _cli_progress_ndjson(done: int, total: int | None) -> None:
    total_val = total if total is not None else 0
    fraction = (done / total_val) if total_val else 0.0
    line = json.dumps(
        {
            "type": "progress",
            "fraction": fraction,
            "bytesDone": done,
            "bytesTotal": total_val,
        },
        separators=(",", ":"),
    )
    sys.stdout.write(line + "\n")
    sys.stdout.flush()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="HTTP Range chunked downloader")
    parser.add_argument("url", help="remote object URL")
    parser.add_argument("out", type=Path, help="local output path")
    parser.add_argument("--sha256", dest="sha256_hex", metavar="H", help="expected SHA-256")
    parser.add_argument(
        "--resume",
        action="store_true",
        help="resume using existing OUT.part.json state if present",
    )
    parser.add_argument(
        "--progress-ndjson",
        action="store_true",
        help="emit NDJSON progress lines on stdout",
    )
    args = parser.parse_args(argv)

    progress: ProgressCallback | None = None
    if args.progress_ndjson:
        progress = _cli_progress_ndjson

    out_path: Path = args.out
    out_path.parent.mkdir(parents=True, exist_ok=True)
    mode = "r+b" if args.resume and out_path.is_file() else "wb"
    if mode == "wb":
        out_path.write_bytes(b"")

    try:
        with out_path.open(mode) as sink:
            fetch(
                args.url,
                sink,
                sha256=args.sha256_hex,
                progress=progress,
                use_part_state=True,
            )
    except FetchError as err:
        print(f"fetch failed: {err}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())