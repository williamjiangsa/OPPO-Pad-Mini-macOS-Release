#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors.
"""Tests for optional installer.img metadata in build_ota_manifest.py."""
from __future__ import annotations

import base64
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
BUILD_MANIFEST_PY = SCRIPTS / "build_ota_manifest.py"


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _verify_manifest_sig(
    manifest_bytes: bytes, sig_path: Path, key_path: Path, pub_hex: str
) -> None:
    sig64 = base64.b64decode(sig_path.read_text(encoding="utf-8").strip())
    sys.path.insert(0, str(SCRIPTS))
    import build_ota_manifest as bom  # noqa: E402

    seed = bom.load_ed25519_seed(key_path)
    try:
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

        Ed25519PrivateKey.from_private_bytes(seed).public_key().verify(
            sig64, manifest_bytes
        )
        return
    except ImportError:
        pkcs8_der = bytes.fromhex("302e020100300506032b657004220420") + seed
        with tempfile.TemporaryDirectory(prefix="opd-manifest-verify-") as td:
            td_p = Path(td)
            key_der = td_p / "key.der"
            pub_der = td_p / "pub.der"
            msg_p = td_p / "msg.bin"
            sig_p = td_p / "sig.bin"
            key_der.write_bytes(pkcs8_der)
            msg_p.write_bytes(manifest_bytes)
            sig_p.write_bytes(sig64)
            subprocess.run(
                [
                    "openssl",
                    "pkey",
                    "-in",
                    str(key_der),
                    "-inform",
                    "DER",
                    "-pubout",
                    "-outform",
                    "DER",
                    "-out",
                    str(pub_der),
                ],
                check=True,
            )
            got_pub = pub_der.read_bytes()[-32:].hex()
            if got_pub != pub_hex:
                raise AssertionError("derived public key does not match build output")
            subprocess.run(
                [
                    "openssl",
                    "pkeyutl",
                    "-verify",
                    "-pubin",
                    "-inkey",
                    str(pub_der),
                    "-keyform",
                    "DER",
                    "-rawin",
                    "-in",
                    str(msg_p),
                    "-sigfile",
                    str(sig_p),
                ],
                check=True,
            )


class InstallerManifestTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.work = Path(self.temp.name)
        seed = os.urandom(32)
        self.key_file = self.work / "test.ed25519.key"
        self.key_file.write_text(seed.hex() + "\n", encoding="utf-8")

    def _run_build(self, out: Path, extra: list[str] | None = None) -> subprocess.CompletedProcess[str]:
        cmd = [
            sys.executable,
            str(BUILD_MANIFEST_PY),
            "--mode",
            "oss-only",
            "--release",
            "v-installer-test",
            "--git-sha",
            "deadbeef",
            "--key",
            str(self.key_file),
            "--out",
            str(out),
        ]
        if extra:
            cmd.extend(extra)
        return subprocess.run(cmd, capture_output=True, text=True, check=True)

    def test_installer_section_signed_and_correct(self) -> None:
        installer_img = self.work / "installer.img"
        payload = b"OPD2515-fake-installer-image-" * 128
        installer_img.write_bytes(payload)
        ver = "2026.03.01-m0"
        out = self.work / "ota-with-installer"
        res = self._run_build(
            out,
            [
                "--installer-img",
                str(installer_img),
                "--installer-version",
                ver,
            ],
        )
        pub_hex = [
            ln.split("->")[-1].strip()
            for ln in res.stdout.splitlines()
            if "Ed25519 Public Key" in ln
        ][0]
        manifest_path = out / "manifest.json"
        manifest_bytes = manifest_path.read_bytes()
        manifest = json.loads(manifest_bytes.decode("utf-8"))
        self.assertIn("installer", manifest)
        inst = manifest["installer"]
        self.assertEqual(
            inst,
            {
                "version": ver,
                "sha256": _sha256_file(installer_img),
                "size_bytes": len(payload),
                "min_proto": 1,
            },
        )
        _verify_manifest_sig(
            manifest_bytes, out / "manifest.json.sig", self.key_file, pub_hex
        )

    def test_without_installer_flags_omits_key(self) -> None:
        out = self.work / "ota-plain"
        self._run_build(out)
        manifest = json.loads((out / "manifest.json").read_text(encoding="utf-8"))
        self.assertNotIn("installer", manifest)

    def test_installer_flags_must_be_paired(self) -> None:
        installer_img = self.work / "installer.img"
        installer_img.write_bytes(b"x")
        out = self.work / "ota-bad"
        out.mkdir()
        only_img = subprocess.run(
            [
                sys.executable,
                str(BUILD_MANIFEST_PY),
                "--mode",
                "oss-only",
                "--release",
                "v-x",
                "--key",
                str(self.key_file),
                "--out",
                str(out / "a"),
                "--installer-img",
                str(installer_img),
            ],
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(only_img.returncode, 0)
        self.assertIn("together", only_img.stderr)


if __name__ == "__main__":
    unittest.main()