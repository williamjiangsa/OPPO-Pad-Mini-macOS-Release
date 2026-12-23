#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""GitHub Device Flow OAuth (stdlib urllib, installer initramfs)."""
from __future__ import annotations

import json
import threading
import time
import urllib.error
import urllib.request
from dataclasses import dataclass
from typing import Callable

USER_AGENT = "OPD2515-Installer-DevFlow/1.0"
DEVICE_GRANT = "urn:ietf:params:oauth:grant-type:device_code"

WaitCallback = Callable[[int], None]


class DevFlowError(Exception):
    """Base class for device-flow failures."""


class DevFlowCancelledError(DevFlowError):
    """Polling cancelled via threading.Event."""


class DevFlowExpiredError(DevFlowError):
    """Device code expired before user authorization."""


class DevFlowDeniedError(DevFlowError):
    """User denied authorization."""


class DevFlowHTTPError(DevFlowError):
    """Unexpected HTTP status from GitHub OAuth endpoints."""


@dataclass(frozen=True)
class DeviceCode:
    client_id: str
    device_code: str
    user_code: str
    verification_uri: str
    interval: int
    expires_in: int
    expires_at: float


def _post_json(url: str, payload: dict[str, str]) -> dict:
    body = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=body,
        method="POST",
        headers={
            "Accept": "application/json",
            "Content-Type": "application/json",
            "User-Agent": USER_AGENT,
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            raw = resp.read()
    except urllib.error.HTTPError as err:
        detail = err.read().decode("utf-8", errors="replace")
        raise DevFlowHTTPError(
            f"POST {url} failed: HTTP {err.code}: {detail}"
        ) from err
    return json.loads(raw.decode("utf-8"))


def device_authorize(
    client_id: str,
    scope: str = "repo",
    base_url: str = "https://github.com",
) -> DeviceCode:
    url = f"{base_url.rstrip('/')}/login/device/code"
    data = _post_json(url, {"client_id": client_id, "scope": scope})
    try:
        interval = int(data["interval"])
        expires_in = int(data["expires_in"])
    except (KeyError, TypeError, ValueError) as err:
        raise DevFlowHTTPError(f"invalid device code response: {data!r}") from err
    for key in ("device_code", "user_code", "verification_uri"):
        if key not in data:
            raise DevFlowHTTPError(f"missing {key} in device code response")
    return DeviceCode(
        client_id=client_id,
        device_code=str(data["device_code"]),
        user_code=str(data["user_code"]),
        verification_uri=str(data["verification_uri"]),
        interval=max(1, interval),
        expires_in=expires_in,
        expires_at=time.monotonic() + float(expires_in),
    )


def _poll_once(dc: DeviceCode, base_url: str) -> dict:
    url = f"{base_url.rstrip('/')}/login/oauth/access_token"
    payload = {
        "client_id": dc.client_id,
        "device_code": dc.device_code,
        "grant_type": DEVICE_GRANT,
    }
    body = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=body,
        method="POST",
        headers={
            "Accept": "application/json",
            "Content-Type": "application/json",
            "User-Agent": USER_AGENT,
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            raw = resp.read()
    except urllib.error.HTTPError as err:
        raw = err.read()
        if err.code not in (400, 401, 403, 404, 422):
            raise DevFlowHTTPError(
                f"token poll failed: HTTP {err.code}: "
                f"{raw.decode('utf-8', errors='replace')}"
            ) from err
    return json.loads(raw.decode("utf-8"))


def poll_token(
    dc: DeviceCode,
    *,
    on_wait: WaitCallback | None = None,
    cancel: threading.Event | None = None,
    base_url: str = "https://github.com",
) -> str:
    interval = dc.interval
    while True:
        if cancel is not None and cancel.is_set():
            raise DevFlowCancelledError("device flow polling cancelled")
        remaining = int(max(0, dc.expires_at - time.monotonic()))
        if remaining <= 0:
            raise DevFlowExpiredError("device code expired before authorization")
        if on_wait is not None:
            on_wait(remaining)

        data = _poll_once(dc, base_url)
        if "access_token" in data and data["access_token"]:
            return str(data["access_token"])

        error = str(data.get("error", ""))
        if error == "authorization_pending":
            if _sleep_or_cancel(interval, cancel):
                raise DevFlowCancelledError("device flow polling cancelled")
            continue
        if error == "slow_down":
            interval += 5
            if _sleep_or_cancel(interval, cancel):
                raise DevFlowCancelledError("device flow polling cancelled")
            continue
        if error == "expired_token":
            raise DevFlowExpiredError("device code expired (expired_token)")
        if error == "access_denied":
            raise DevFlowDeniedError("user denied device flow authorization")
        if error:
            raise DevFlowHTTPError(f"unexpected OAuth error: {error!r}: {data!r}")
        raise DevFlowHTTPError(f"missing access_token in poll response: {data!r}")


def _sleep_or_cancel(seconds: float, cancel: threading.Event | None) -> bool:
    if cancel is None:
        time.sleep(seconds)
        return False
    return cancel.wait(seconds)