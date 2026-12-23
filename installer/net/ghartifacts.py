#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""GitHub Actions artifacts client for installer initramfs."""
from __future__ import annotations

import json
import os
import re
import tempfile
import urllib.error
import urllib.request
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import Callable

from installer.net import fetch as fetch_mod

USER_AGENT = "OPD2515-Installer-GHArtifacts/1.0"
ProgressCallback = Callable[[int, int | None], None]

_LINK_NEXT_RE = re.compile(r'<([^>]+)>;\s*rel="next"', re.IGNORECASE)


class GhArtifactsError(Exception):
    """Base class for GitHub artifact API failures."""


class GhArtifactsHTTPError(GhArtifactsError):
    """Unexpected HTTP status from GitHub API."""


class GhArtifactsZipError(GhArtifactsError):
    """Zip archive did not contain the expected member."""


@dataclass(frozen=True)
class Artifact:
    id: int
    name: str
    size_in_bytes: int
    created_at: str
    workflow_run_id: int
    archive_download_url: str


def _parse_artifact(row: dict) -> Artifact:
    return Artifact(
        id=int(row["id"]),
        name=str(row["name"]),
        size_in_bytes=int(row["size_in_bytes"]),
        created_at=str(row["created_at"]),
        workflow_run_id=int(row["workflow_run_id"]),
        archive_download_url=str(row["archive_download_url"]),
    )


def list_artifacts(
    token: str,
    repo: str,
    *,
    name_filter: str | None = None,
    api_base: str = "https://api.github.com",
) -> list[Artifact]:
    base = api_base.rstrip("/")
    url: str | None = f"{base}/repos/{repo}/actions/artifacts?per_page=100"
    out: list[Artifact] = []
    while url:
        req = urllib.request.Request(
            url,
            method="GET",
            headers={
                "Authorization": f"Bearer {token}",
                "Accept": "application/vnd.github+json",
                "User-Agent": USER_AGENT,
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=120) as resp:
                raw = resp.read()
                headers = resp.headers
        except urllib.error.HTTPError as err:
            body = err.read().decode("utf-8", errors="replace")
            raise GhArtifactsHTTPError(
                f"GET {url} failed: HTTP {err.code}: {body}"
            ) from err
        data = json.loads(raw.decode("utf-8"))
        for row in data.get("artifacts", []):
            art = _parse_artifact(row)
            if name_filter is None or name_filter in art.name:
                out.append(art)
        link = headers.get("Link") or headers.get("link")
        url = None
        if link:
            m = _LINK_NEXT_RE.search(link)
            if m:
                url = m.group(1)
    return out


def _resolve_redirect_download_url(url: str, token: str) -> str:
    """Return final URL after GitHub artifact 302 without downloading the archive."""

    class _NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, req, fp, code, msg, headers, newurl):  # noqa: ARG002
            return None

    req = urllib.request.Request(
        url,
        method="GET",
        headers={
            "Authorization": f"Bearer {token}",
            "Accept": "application/vnd.github+json",
            "User-Agent": USER_AGENT,
        },
    )
    opener = urllib.request.build_opener(_NoRedirect)
    try:
        with opener.open(req, timeout=120) as resp:
            return resp.url
    except urllib.error.HTTPError as err:
        if err.code in (301, 302, 303, 307, 308):
            location = err.headers.get("Location")
            if not location:
                raise GhArtifactsHTTPError(
                    f"redirect from {url} missing Location header"
                ) from err
            return location
        body = err.read().decode("utf-8", errors="replace")
        raise GhArtifactsHTTPError(
            f"GET {url} failed: HTTP {err.code}: {body}"
        ) from err


def _pick_zip_member(names: list[str], member: str | None) -> str:
    if member is not None:
        if member not in names:
            raise GhArtifactsZipError(f"member {member!r} not found in archive")
        return member
    images = [n for n in names if n.lower().endswith(".img")]
    if len(images) == 1:
        return images[0]
    if not images:
        raise GhArtifactsZipError("archive contains no .img member")
    raise GhArtifactsZipError(
        f"archive contains multiple .img members; specify member= ({images!r})"
    )


def download_artifact(
    token: str,
    artifact: Artifact,
    dest_dir: Path | str,
    *,
    member: str | None = None,
    progress: ProgressCallback | None = None,
) -> Path:
    dest = Path(dest_dir)
    dest.mkdir(parents=True, exist_ok=True)
    final_url = _resolve_redirect_download_url(artifact.archive_download_url, token)

    fd, tmp_name = tempfile.mkstemp(prefix="artifact-", suffix=".zip", dir=dest)
    os.close(fd)
    tmp_path = Path(tmp_name)
    part_state = Path(f"{tmp_name}.part.json")
    try:
        with tmp_path.open("wb") as sink:
            fetch_mod.fetch(
                final_url,
                sink,
                total=artifact.size_in_bytes,
                progress=progress,
                use_part_state=True,
                state_path=part_state,
            )
        member_name = _pick_zip_member(
            zipfile.ZipFile(tmp_name).namelist(), member
        )
        out_path = dest / Path(member_name).name
        with zipfile.ZipFile(tmp_name) as zf:
            with zf.open(member_name) as src, out_path.open("wb") as dst:
                while True:
                    block = src.read(1 << 20)
                    if not block:
                        break
                    dst.write(block)
        return out_path
    finally:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        try:
            part_state.unlink(missing_ok=True)
        except OSError:
            pass