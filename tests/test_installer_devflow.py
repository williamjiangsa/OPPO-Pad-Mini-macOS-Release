#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""Host tests for installer GitHub device flow and artifacts clients."""
from __future__ import annotations

import http.server
import io
import json
import socket
import sys
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from installer.net import devflow, ghartifacts  # noqa: E402


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def _parse_range(header: str, total: int) -> tuple[int, int] | None:
    if not header or not header.startswith("bytes="):
        return None
    spec = header[6:].strip()
    a, b = spec.split("-", 1)
    start = int(a)
    end = int(b) if b else total - 1
    return start, min(end, total - 1)


class GitHubMockHandler(http.server.BaseHTTPRequestHandler):
    state: dict = {}

    def log_message(self, *_args) -> None:
        return

    def _read_json(self) -> dict:
        length = int(self.headers.get("Content-Length", "0"))
        if length <= 0:
            return {}
        return json.loads(self.rfile.read(length).decode("utf-8"))

    def _json_response(self, code: int, payload: dict, headers: dict | None = None) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        if headers:
            for k, v in headers.items():
                self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self) -> None:
        if self.path == "/login/device/code":
            self._json_response(
                200,
                {
                    "device_code": "dev_test_001",
                    "user_code": "ABCD-1234",
                    "verification_uri": "https://github.com/login/device",
                    "interval": 1,
                    "expires_in": 120,
                },
            )
            return

        if self.path == "/login/oauth/access_token":
            polls = self.state.setdefault("polls", 0)
            self.state["polls"] = polls + 1
            mode = self.state.get("token_mode", "pending_then_ok")
            if mode == "pending_then_ok":
                if polls < 2:
                    self._json_response(200, {"error": "authorization_pending"})
                    return
                self._json_response(200, {"access_token": "gho_test_token_xyz"})
                return
            if mode == "slow_down":
                if polls == 0:
                    self._json_response(200, {"error": "slow_down"})
                    return
                if polls == 1:
                    self._json_response(200, {"error": "authorization_pending"})
                    return
                self._json_response(200, {"access_token": "gho_slow_token"})
                return
            if mode == "expired_token":
                self._json_response(200, {"error": "expired_token"})
                return
            self._json_response(400, {"error": "unsupported_test_mode"})
            return

        self.send_error(404)

    def do_GET(self) -> None:
        if self.path.startswith("/repos/") and "/actions/artifacts" in self.path:
            page = 1
            if "page=2" in self.path:
                page = 2
            if page == 1:
                payload = {
                    "artifacts": [
                        {
                            "id": 1,
                            "name": "boot-stage6b",
                            "size_in_bytes": len(self.state["zip_bytes"]),
                            "created_at": "2026-01-01T00:00:00Z",
                            "workflow_run_id": 99,
                            "archive_download_url": self.state["download_url"],
                        }
                    ]
                }
                nxt = f"http://127.0.0.1:{self.state['port']}/repos/o/r/actions/artifacts?page=2"
                self._json_response(
                    200,
                    payload,
                    headers={"Link": f'<{nxt}>; rel="next"'},
                )
                return
            self._json_response(
                200,
                {
                    "artifacts": [
                        {
                            "id": 2,
                            "name": "boot-other",
                            "size_in_bytes": 10,
                            "created_at": "2026-01-02T00:00:00Z",
                            "workflow_run_id": 100,
                            "archive_download_url": "http://example.invalid/none",
                        }
                    ]
                },
            )
            return

        if self.path.startswith("/artifact-download/"):
            self.send_response(302)
            loc = self.state["zip_url"]
            self.send_header("Location", loc)
            self.end_headers()
            return

        if self.path.startswith("/artifact.zip"):
            payload = self.state["zip_bytes"]
            total = len(payload)
            rng = self.headers.get("Range")
            if rng:
                parsed = _parse_range(rng, total)
                if parsed is None:
                    self.send_error(400)
                    return
                start, end = parsed
                body = payload[start : end + 1]
                self.send_response(206)
                self.send_header("Content-Type", "application/zip")
                self.send_header(
                    "Content-Range", f"bytes {start}-{end}/{total}"
                )
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/zip")
            self.send_header("Content-Length", str(total))
            self.end_headers()
            self.wfile.write(payload)
            return

        self.send_error(404)


class MockGitHubServer:
    def __init__(self, token_mode: str = "pending_then_ok") -> None:
        self.port = _free_port()
        self.token_mode = token_mode
        self._httpd: http.server.HTTPServer | None = None
        self._thread: threading.Thread | None = None

        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as zf:
            zf.writestr("opd2515-stage6b.img", b"fake-boot-img-bytes")
        self.zip_bytes = buf.getvalue()

    def __enter__(self) -> dict[str, str]:
        handler = type("BoundGH", (GitHubMockHandler,), {})
        handler.state = {
            "polls": 0,
            "token_mode": self.token_mode,
            "port": self.port,
            "zip_bytes": self.zip_bytes,
        }
        base = f"http://127.0.0.1:{self.port}"
        handler.state["download_url"] = f"{base}/artifact-download/1"
        handler.state["zip_url"] = f"{base}/artifact.zip"
        self._httpd = http.server.HTTPServer(("127.0.0.1", self.port), handler)
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()
        return {
            "base_url": base,
            "api_base": base,
            "download_url": handler.state["download_url"],
        }

    def __exit__(self, *_exc) -> None:
        if self._httpd is not None:
            self._httpd.shutdown()
            self._httpd.server_close()


class InstallerDevflowTests(unittest.TestCase):
    def test_device_flow_pending_then_token(self) -> None:
        with MockGitHubServer(token_mode="pending_then_ok") as urls:
            dc = devflow.device_authorize("client-id-test", base_url=urls["base_url"])
            self.assertEqual(dc.user_code, "ABCD-1234")
            with patch.object(devflow.time, "sleep", return_value=None):
                token = devflow.poll_token(dc, base_url=urls["base_url"])
        self.assertEqual(token, "gho_test_token_xyz")

    def test_device_flow_slow_down_increases_interval(self) -> None:
        with MockGitHubServer(token_mode="slow_down") as urls:
            dc = devflow.device_authorize("client-id-test", base_url=urls["base_url"])
            sleeps: list[float] = []

            def fake_sleep(sec: float) -> None:
                sleeps.append(sec)

            with patch.object(devflow.time, "sleep", side_effect=fake_sleep):
                token = devflow.poll_token(dc, base_url=urls["base_url"])
        self.assertEqual(token, "gho_slow_token")
        self.assertGreaterEqual(sleeps[-1], 6)

    def test_device_flow_expired_token(self) -> None:
        with MockGitHubServer(token_mode="expired_token") as urls:
            dc = devflow.device_authorize("client-id-test", base_url=urls["base_url"])
            with self.assertRaises(devflow.DevFlowExpiredError):
                with patch.object(devflow.time, "sleep", return_value=None):
                    devflow.poll_token(dc, base_url=urls["base_url"])

    def test_list_artifacts_pagination(self) -> None:
        with MockGitHubServer() as urls:
            arts = ghartifacts.list_artifacts(
                "tok",
                "o/r",
                api_base=urls["api_base"],
            )
        self.assertEqual(len(arts), 2)
        self.assertEqual(arts[0].id, 1)
        self.assertEqual(arts[1].id, 2)

    def test_download_artifact_redirect_and_extract(self) -> None:
        with MockGitHubServer() as urls:
            listed = ghartifacts.list_artifacts("tok", "o/r", api_base=urls["api_base"])
            art = listed[0]
            with tempfile.TemporaryDirectory() as tmp:
                out = ghartifacts.download_artifact("tok", art, tmp)
                self.assertEqual(out.name, "opd2515-stage6b.img")
                self.assertEqual(out.read_bytes(), b"fake-boot-img-bytes")
                self.assertFalse(list(Path(tmp).glob("*.zip")))
                self.assertFalse(out.with_suffix(out.suffix + ".part.json").exists())


if __name__ == "__main__":
    unittest.main()