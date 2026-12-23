#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host tests for installer.img build CLI, pins, and initramfs manifest.

Fail-before-fix coverage:

* ``installer-build --check-pins-only`` parses pins + manifest and exits 0
  even when pins are all-zero placeholders;
* ``fetch_sources`` refuses those placeholders unless
  ``--allow-placeholder-pins`` is passed;
* ``initramfs/manifest.txt`` sources exist on disk and ``/opt/scripts/``
  matches the helper set the backend actually imports / subprocesses;
* ``pinslib.read_pins`` accepts the same canonical
  ``<sha256> <bytes> <filename>`` rows as ``scripts/firmware_pins.py``.
"""
from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BUILD = REPO / "installer/build"
PINS = REPO / "installer/pins/sources.pins"
MANIFEST = BUILD / "initramfs/manifest.txt"
CLI = BUILD / "installer-build"
FW_PINS = REPO / "scripts/firmware_pins.py"

STAGES = ("fetch", "ikconfig", "gki", "userspace", "initramfs", "pack")

#: Helpers the backend steps import or subprocess (must match initramfs dests).
BACKEND_OPT_SCRIPTS = (
    "build_shngroot.py",
    "firmware_pins.py",
    "prepare_esp_upgrade.py",
    "patch_bootimg_args.py",
    "extract_esp_kit.py",
    "pack_sensors_registry.py",
)


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"cannot load {path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def _run(argv: list[str], *, cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, *argv],
        cwd=str(cwd or REPO),
        capture_output=True,
        text=True,
        check=False,
    )


class InstallerBuildCliTests(unittest.TestCase):
    def test_check_pins_only_passes(self) -> None:
        proc = _run([str(CLI), "--check-pins-only"])
        self.assertEqual(
            proc.returncode,
            0,
            f"stdout={proc.stdout!r} stderr={proc.stderr!r}",
        )
        self.assertIn("check-pins-only:", proc.stdout)
        self.assertIn("initramfs manifest ok", proc.stdout)

    def test_six_stages_parse_help(self) -> None:
        proc = _run([str(CLI), "--help"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for stage in STAGES:
            with self.subTest(cli_help=stage):
                self.assertIn(stage, proc.stdout)
        for stage in STAGES:
            script = BUILD / ("fetch_sources.py" if stage == "fetch" else f"{stage}.py")
            with self.subTest(stage_help=stage):
                self.assertTrue(script.is_file(), f"missing {script}")
                help_proc = _run([str(script), "--help"])
                self.assertEqual(
                    help_proc.returncode,
                    0,
                    f"{script.name} --help failed: {help_proc.stderr}",
                )

    def test_stage_flag_runs_each_parser(self) -> None:
        """Each --stage name is accepted; fetch without the override must fail."""
        for stage in STAGES:
            extra: list[str] = []
            if stage == "fetch":
                extra = ["--allow-placeholder-pins"]
            proc = _run([str(CLI), "--stage", stage, *extra])
            self.assertEqual(
                proc.returncode,
                0,
                f"--stage {stage} rc={proc.returncode} stderr={proc.stderr!r} stdout={proc.stdout!r}",
            )


class FetchPlaceholderPinTests(unittest.TestCase):
    def test_fetch_rejects_all_zero_pins(self) -> None:
        proc = _run([str(BUILD / "fetch_sources.py"), "--pins", str(PINS)])
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("placeholder", proc.stderr.lower())
        self.assertIn("allow-placeholder-pins", proc.stderr)

    def test_fetch_allow_placeholder_skips(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            dest = Path(tmp) / "src"
            proc = _run(
                [
                    str(BUILD / "fetch_sources.py"),
                    "--pins",
                    str(PINS),
                    "--dest",
                    str(dest),
                    "--allow-placeholder-pins",
                ]
            )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("skipped placeholder", proc.stdout)

    def test_stage_fetch_without_override_fails(self) -> None:
        proc = _run([str(CLI), "--stage", "fetch"])
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("placeholder", proc.stderr.lower())


class InitramfsManifestTests(unittest.TestCase):
    def test_manifest_sources_exist(self) -> None:
        initramfs = _load("installer_initramfs", BUILD / "initramfs.py")
        rows = initramfs.check_manifest(REPO, MANIFEST)
        self.assertGreater(len(rows), 0)
        for dest, src in rows:
            self.assertTrue(
                (REPO / src).exists(),
                f"manifest source missing: {src} (dest {dest})",
            )

    def test_opt_scripts_match_backend_helpers(self) -> None:
        initramfs = _load("installer_initramfs", BUILD / "initramfs.py")
        rows = initramfs.parse_manifest(MANIFEST)
        names = initramfs.opt_scripts(rows)
        self.assertTrue(
            set(BACKEND_OPT_SCRIPTS).issubset(names),
            f"/opt/scripts/ missing {set(BACKEND_OPT_SCRIPTS) - names}; have {names}",
        )
        trees = {dest.rstrip("/") for dest, _src in rows if dest.endswith("/")}
        self.assertIn("/usr/lib/installer/backend", trees)
        self.assertIn("/usr/lib/installer/proto", trees)

    def test_settings_scripts_dir_is_opt_scripts(self) -> None:
        settings = _load("installer_backend_settings", REPO / "installer/backend/settings.py")
        self.assertEqual(settings.DEFAULT_SCRIPTS_DIR, "/opt/scripts")


class PinslibFormatTests(unittest.TestCase):
    def test_canonical_triple_matches_firmware_pins(self) -> None:
        pinslib = _load("installer_pinslib", BUILD / "pinslib.py")
        fw = _load("scripts_firmware_pins", FW_PINS)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "sample.pins"
            digest = "a" * 64
            path.write_text(f"{digest} 12 foo.bin\n", encoding="utf-8")
            self.assertEqual(pinslib.read_pins(path), fw.read_pins(path))

    def test_placeholder_digest_is_64_zeros(self) -> None:
        pinslib = _load("installer_pinslib", BUILD / "pinslib.py")
        self.assertEqual(pinslib.ZERO_SHA256, "0" * 64)
        self.assertTrue(pinslib.is_placeholder_digest("0" * 64))
        self.assertFalse(pinslib.is_placeholder_digest("a" * 64))

    def test_sources_pins_parses_as_placeholders(self) -> None:
        pinslib = _load("installer_pinslib", BUILD / "pinslib.py")
        fw = _load("scripts_firmware_pins", FW_PINS)
        ours = pinslib.read_pins(PINS)
        theirs = fw.read_pins(PINS)
        self.assertEqual(ours, theirs)
        self.assertTrue(ours)
        for name, variants in ours.items():
            self.assertTrue(
                any(pinslib.is_placeholder_digest(d) for d, _sz in variants),
                f"{name} is not a placeholder pin",
            )


if __name__ == "__main__":
    unittest.main()
