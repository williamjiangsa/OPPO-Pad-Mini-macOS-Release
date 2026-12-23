#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""Host tests for installer.net.fetch (stdlib HTTP mock server)."""
from __future__ import annotations

import hashlib
import http.server
import json
import socket
import sys
import tempfile
import threading
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from installer.net import fetch as fetch_mod  # noqa: E402


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def _parse_range(header: str, total: int) -> tuple[int, int] | None:
    if not header.startswith("bytes="):
        return None
    spec = header[6:].strip()
    if "-" not in spec:
        return None
    a, b = spec.split("-", 1)
    start = int(a) if a else 0
    end = int(b) if b else total - 1
    end = min(end, total - 1)
    return start, end


class RangeHandler(http.server.BaseHTTPRequestHandler):
    payload: bytes = b""
    mode: str = "ok"
    fail_on_request: int = -1

    def log_message(self, *_args) -> None:
        return

    def _bump_get(self) -> int:
        httpd = self.server  # type: ignore[attr-defined]
        httpd.get_requests = getattr(httpd, "get_requests", 0) + 1
        return httpd.get_requests

    def do_HEAD(self) -> None:
        self.send_response(200)
        self.send_header("Content-Length", str(len(self.payload)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()

    def do_GET(self) -> None:
        total = len(self.payload)
        rng = self.headers.get("Range")
        if self.mode == "no_range":
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(total))
            self.end_headers()
            self.wfile.write(self.payload)
            return

        if rng is None:
            self.send_error(400, "Range required")
            return

        parsed = _parse_range(rng, total)
        if parsed is None:
            self.send_error(400, "bad range")
            return
        start, end = parsed
        body = self.payload[start : end + 1]

        req_n = self._bump_get()
        if (
            self.mode == "disconnect"
            and self.fail_on_request >= 0
            and req_n == self.fail_on_request
        ):
            self.close_connection = True
            self.connection.close()
            return

        if self.mode == "bad_content_range":
            self.send_response(206)
            self.send_header("Content-Type", "application/octet-stream")
            bogus_end = min(end + 5, total - 1)
            self.send_header(
                "Content-Range", f"bytes {start}-{bogus_end}/{total}"
            )
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return

        self.send_response(206)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Range", f"bytes {start}-{end}/{total}")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


class MockHttpServer:
    def __init__(self, payload: bytes, mode: str = "ok", **kwargs) -> None:
        self.payload = payload
        self.mode = mode
        self.kwargs = kwargs
        self.port = _free_port()
        self._httpd: http.server.HTTPServer | None = None
        self._thread: threading.Thread | None = None

    def __enter__(self) -> str:
        handler = type(
            "BoundHandler",
            (RangeHandler,),
            {},
        )
        handler.payload = self.payload
        handler.mode = self.mode
        handler.fail_on_request = int(self.kwargs.get("fail_on_request", -1))

        self._httpd = http.server.HTTPServer(("127.0.0.1", self.port), handler)
        self._httpd.get_requests = 0  # type: ignore[attr-defined]
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()
        return f"http://127.0.0.1:{self.port}/obj.bin"

    def __exit__(self, *_exc) -> None:
        if self._httpd is not None:
            self._httpd.shutdown()
            self._httpd.server_close()


class InstallerFetchTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        # ~96 KiB payload exercises multi-chunk with small chunk size in tests.
        self.payload = (b"OPD2515-installer-fetch-" * 4000)[: 96 * 1024]
        self.digest = hashlib.sha256(self.payload).hexdigest()
        self.chunk = 32 * 1024

    def _out(self, name: str = "out.bin") -> Path:
        return self.root / name

    def _part_path(self, out: Path) -> Path:
        return out.with_suffix(out.suffix + ".part.json")

    def test_happy_path_range_206(self) -> None:
        out = self._out()
        with MockHttpServer(self.payload) as url:
            with out.open("wb") as sink:
                result = fetch_mod.fetch(
                    url,
                    sink,
                    total=len(self.payload),
                    sha256=self.digest,
                    chunk=self.chunk,
                )
        self.assertEqual(out.read_bytes(), self.payload)
        self.assertEqual(result.sha256_hex, self.digest)
        self.assertFalse(self._part_path(out).exists())

    def test_resume_after_disconnect(self) -> None:
        out = self._out()

        with MockHttpServer(
            self.payload, mode="disconnect", fail_on_request=2
        ) as url:
            with self.assertRaises(fetch_mod.FetchError):
                with out.open("wb") as sink:
                    fetch_mod.fetch(
                        url,
                        sink,
                        total=len(self.payload),
                        chunk=self.chunk,
                        retries=1,
                    )

            self.assertTrue(self._part_path(out).exists())
            partial = out.read_bytes()
            self.assertGreater(len(partial), 0)
            self.assertLess(len(partial), len(self.payload))

            with out.open("r+b") as sink:
                result = fetch_mod.fetch(
                    url,
                    sink,
                    total=len(self.payload),
                    sha256=self.digest,
                    chunk=self.chunk,
                )
        self.assertEqual(out.read_bytes(), self.payload)
        self.assertGreaterEqual(result.resumed_chunks, 1)
        self.assertFalse(self._part_path(out).exists())

    def test_wrong_content_range_raises(self) -> None:
        out = self._out()
        with MockHttpServer(self.payload, mode="bad_content_range") as url:
            with self.assertRaises(fetch_mod.FetchContentRangeError):
                with out.open("wb") as sink:
                    fetch_mod.fetch(
                        url,
                        sink,
                        total=len(self.payload),
                        chunk=self.chunk,
                        retries=1,
                    )
        self.assertFalse(self._part_path(out).exists())

    def test_checksum_mismatch_clears_part_state(self) -> None:
        out = self._out()
        good = b"x" * len(self.payload)
        bad_digest = hashlib.sha256(good).hexdigest()
        with MockHttpServer(self.payload) as url:
            with self.assertRaises(fetch_mod.FetchChecksumError):
                with out.open("wb") as sink:
                    fetch_mod.fetch(
                        url,
                        sink,
                        total=len(self.payload),
                        sha256=bad_digest,
                        chunk=self.chunk,
                    )
        self.assertFalse(self._part_path(out).exists())

    def test_no_range_200_errors_on_resume_offset(self) -> None:
        out = self._out()
        with MockHttpServer(self.payload, mode="no_range") as url:
            with self.assertRaises(fetch_mod.FetchRangeNotSupportedError):
                with out.open("wb") as sink:
                    fetch_mod.fetch(
                        url,
                        sink,
                        total=len(self.payload),
                        chunk=self.chunk,
                        resume_offset=self.chunk,
                        retries=1,
                    )
        self.assertFalse(self._part_path(out).exists())

    def test_no_range_200_errors_fresh_download(self) -> None:
        out = self._out()
        with MockHttpServer(self.payload, mode="no_range") as url:
            with self.assertRaises(fetch_mod.FetchRangeNotSupportedError):
                with out.open("wb") as sink:
                    fetch_mod.fetch(
                        url,
                        sink,
                        total=len(self.payload),
                        chunk=self.chunk,
                        retries=1,
                    )
        self.assertFalse(self._part_path(out).exists())

    def test_cli_progress_ndjson(self) -> None:
        out = self._out("cli-out.bin")
        with MockHttpServer(self.payload) as url:
            rc = fetch_mod.main(
                [url, str(out), "--sha256", self.digest, "--progress-ndjson"]
            )
        self.assertEqual(rc, 0)
        self.assertEqual(out.read_bytes(), self.payload)


if __name__ == "__main__":
    unittest.main()