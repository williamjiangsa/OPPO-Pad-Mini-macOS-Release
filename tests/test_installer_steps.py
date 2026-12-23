#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Host unit tests for the nine installer steps (zero network, zero device I/O).

Everything runs against ``--simulate-dev``: a sparse stand-in disk with real
GPT offsets, per-partition stand-in files, fixture trees for the read-only
mounts, and :class:`backend.simulate.SimulatedRunner` in place of every external
tool.  The step logic, the state machine and the NDJSON protocol are the real
ones.

Covered: the full nine-step transaction to ``done``; re-entry after a mid-way
kill (both with the checkpoint intact and with it lost, i.e. medium-truth
``verify()``); a GPT read-back mismatch; the USB boot.img path; a firmware pin
miss staying a warning; and the ``skip`` branch.
"""
from __future__ import annotations

import io
import json
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from typing import Any
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
INSTALLER_ROOT = REPO_ROOT / "installer"
if str(INSTALLER_ROOT) not in sys.path:
    sys.path.insert(0, str(INSTALLER_ROOT))

from backend import installerd  # noqa: E402
from backend.blockdev import BlockDevices  # noqa: E402
from backend.settings import InstallerSettings  # noqa: E402
from backend.simulate import (  # noqa: E402
    SimulatedRunner,
    build_simulation,
    simulation_settings_overrides,
)
from backend.state import StateStore  # noqa: E402
from backend.stepcore import (  # noqa: E402
    RESULT_DONE,
    RESULT_FAILED,
    StepContext,
    build_registry,
    run_pipeline,
)
from backend.steps import build_steps  # noqa: E402
from backend.steps.boot import BOOTENTRY_LINE, menu_entries  # noqa: E402
from backend.steps.common import (  # noqa: E402
    ESP_PAYLOADS_DIR,
    ESP_SELFIMAGE_DIR,
    ESP_UNIXNU_DIR,
    INITDATA_ENTRY_ID,
    PAYLOAD_FILES,
    UNIXNU_TOML,
)
from backend.steps.firmware import FIRMWARE_TABLE, MANIFEST_NAME as FW_MANIFEST  # noqa: E402
from proto.step_ids import (  # noqa: E402
    ESP_INSTALLER_DIR,
    ESP_WORK_RELDIR,
    STATUS_DONE,
    STATUS_SKIPPED,
    STEP_ORDER,
)


class AnsweringUI:
    """Frontend stand-in that answers ``ask`` from a per-kind script."""

    def __init__(self, answers: dict[str, Any] | None = None) -> None:
        self.answers: dict[str, Any] = dict(answers or {})
        self.asks: list[dict[str, Any]] = []
        self.logs: list[tuple[str, str]] = []
        self.statuses: list[tuple[str, str]] = []
        self.progress_events: list[tuple[str, str, float]] = []

    # --- outbound ---------------------------------------------------------
    def log(self, level: str, message: str) -> None:
        self.logs.append((level, message))

    def progress(self, step, stage, message, fraction, bytes_done=0, bytes_total=0) -> None:
        self.progress_events.append((step, stage, fraction))

    def step_status(self, step: str, status: str, error=None) -> None:
        self.statuses.append((step, status))

    # --- inbound ----------------------------------------------------------
    def ask(self, kind: str, prompt: str, *, options=None, meta=None, timeout=None) -> Any:
        self.asks.append({"kind": kind, "prompt": prompt, "options": options, "meta": meta})
        if kind not in self.answers:
            raise AssertionError(f"unexpected ask(kind={kind!r}): {prompt}")
        answer = self.answers[kind]
        if isinstance(answer, list):
            if not answer:
                raise AssertionError(f"ran out of scripted answers for kind={kind!r}")
            return answer.pop(0)
        return answer

    # --- assertions helpers -----------------------------------------------
    def messages(self, level: str | None = None) -> list[str]:
        return [msg for lvl, msg in self.logs if level is None or lvl == level]

    def logged(self, needle: str, level: str | None = None) -> bool:
        return any(needle in msg for msg in self.messages(level))


class Harness:
    """A ready-to-run simulated installer environment."""

    def __init__(
        self,
        root: Path,
        *,
        config: dict[str, Any] | None = None,
        answers: dict[str, Any] | None = None,
        overrides: dict[str, Any] | None = None,
        **fixture_kwargs: Any,
    ) -> None:
        self.root = root
        self.sim = root / "sim"
        self.share = root / "share"
        self.share.mkdir(parents=True, exist_ok=True)
        shutil.copy2(
            REPO_ROOT / "board/opd2515/configs/unixnu.toml.template",
            self.share / "unixnu.toml.template",
        )
        build_simulation(self.sim, **fixture_kwargs)

        settings_overrides: dict[str, Any] = {
            "scripts_dir": str(REPO_ROOT / "scripts"),
            "share_dir": str(self.share),
            "pins_dir": str(REPO_ROOT / "board/opd2515/configs"),
            "prereqs_path": str(REPO_ROOT / "board/opd2515/configs/installer-prereqs.json"),
            "self_image_source": str(self.sim / "installer.img"),
            "usb_search_dirs": (str(self.sim),),
        }
        settings_overrides.update(simulation_settings_overrides(self.sim))
        settings_overrides.update(overrides or {})
        self.settings = InstallerSettings.load(None, settings_overrides)

        self.ui = AnsweringUI(
            answers if answers is not None else {"confirm": True, "usb_pick": str(self.sim / "boot.img")}
        )
        self.runner = SimulatedRunner(self.sim, log=self.ui.log)
        self.blockdev = BlockDevices(simulate_dir=self.sim)
        self.workdir = root / "work"
        self.workdir.mkdir(parents=True, exist_ok=True)
        self.config = config or {"data_gib": 328, "payload_source": "usb", "wifi": None}
        self.store = self._new_store()

    # --- plumbing ----------------------------------------------------------
    @property
    def esp_state_path(self) -> Path:
        return StateStore.esp_state_path(self.settings.esp_mount)

    def _new_store(self) -> StateStore:
        store = StateStore(
            self.root / "tmp-state.json",
            self.esp_state_path if self.esp_state_path.is_file() else None,
            installer_version="0.6.0-test",
        )
        store.load()
        store.set_config(self.config)
        return store

    def reopen(self, *, drop_state: bool = False) -> None:
        """Simulate a power cut: fresh process, same medium.

        With *drop_state* the checkpoint is removed as well, which forces the
        pipeline onto the medium-truth ``verify()`` path.
        """
        if drop_state:
            for path in (
                self.esp_state_path,
                self.esp_state_path.with_name(self.esp_state_path.name + ".bak"),
                self.root / "tmp-state.json",
            ):
                path.unlink(missing_ok=True)
        self.ui = AnsweringUI(dict(self.ui.answers))
        self.runner = SimulatedRunner(self.sim, log=self.ui.log)
        self.store = self._new_store()

    def context(self) -> StepContext:
        ctx = StepContext(
            state=self.store,
            ui=self.ui,
            blockdev=self.blockdev,
            wifi=None,
            runner=self.runner,
            settings=self.settings,
            config=self.store.data["config"],
            device=self.store.data["device"],
            workdir=self.workdir,
            esp_mount=None,
            simulate=True,
        )
        return ctx

    def run_all(self, **kwargs: Any) -> Any:
        return run_pipeline(build_registry(build_steps()), self.context(), **kwargs)

    def esp(self, *parts: str) -> Path:
        return Path(self.settings.esp_mount).joinpath(*parts)

    def toml_text(self) -> str:
        return self.esp(ESP_UNIXNU_DIR, UNIXNU_TOML).read_text(encoding="utf-8")


class StepTestCase(unittest.TestCase):
    """Base fixture: one temp tree per test."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.addCleanup(self._tmp.cleanup)

    def harness(self, **kwargs: Any) -> Harness:
        return Harness(self.root, **kwargs)

    def assertStepFailed(self, result: Any, step: str, code: str) -> None:
        """Assert the pipeline stopped on *step* with error *code*.

        With no failure policy, ``run_pipeline`` answers ``abort`` to a
        recoverable failure, so the status is ``aborted`` and the step error is
        carried in ``result.cause``; a non-recoverable failure surfaces directly
        as ``failed``/``error``.  Both are "stopped because of this step".
        """
        self.assertIn(result.status, (RESULT_FAILED, "aborted"), msg=f"{result}")
        self.assertEqual(result.failed_step, step)
        error = result.error if result.status == RESULT_FAILED else result.cause
        self.assertIsNotNone(error, msg=f"no step error recorded on {result}")
        self.assertEqual(error.code, code)


class TestFullTransaction(StepTestCase):
    def test_nine_steps_reach_done_and_populate_the_esp(self) -> None:
        h = self.harness()
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertEqual(result.executed, STEP_ORDER)
        self.assertEqual(h.store.pending_steps(), ())

        # GPT: both partitions exist with the documented geometry.
        self.assertTrue(h.blockdev.exists("unixnu"))
        self.assertTrue(h.blockdev.exists("unixnu_esp"))
        self.assertGreaterEqual(h.blockdev.size_bytes("unixnu_esp"), 512 * 1024 * 1024)

        # ESP: skeleton, backups, state, firmware, payload, self image, menu.
        for relative in (
            f"{ESP_INSTALLER_DIR}/state.json",
            f"{ESP_INSTALLER_DIR}/backup/sda-gpt-primary.orig",
            f"{ESP_INSTALLER_DIR}/backup/sda-gpt-backup.orig",
            f"{ESP_WORK_RELDIR}/{FW_MANIFEST}",
            f"{ESP_SELFIMAGE_DIR}/installer.img",
            f"{ESP_SELFIMAGE_DIR}/installer-release.json",
            f"{ESP_UNIXNU_DIR}/{UNIXNU_TOML}",
            f"{ESP_UNIXNU_DIR}/UniXNU.efi",
            "EFI/BOOT/BOOTAA64.EFI",
            f"{ESP_UNIXNU_DIR}/Drivers/DarwinBoot.efi",
        ):
            self.assertTrue(h.esp(relative).is_file(), f"missing on ESP: {relative}")
        for name in PAYLOAD_FILES:
            for slot in ("stable", "next"):
                payload = h.esp(ESP_PAYLOADS_DIR, name.replace("kernel", f"kernel-{slot}", 1))
                self.assertTrue(payload.is_file(), f"missing payload: {payload.name}")
        for item in FIRMWARE_TABLE:
            self.assertTrue(h.esp(ESP_WORK_RELDIR, item.name).is_file(), item.name)

        # Menu: boot guard, one-shot init-data default, resident installer entry.
        text = h.toml_text()
        ids = [entry.get("id") for entry in menu_entries(text)]
        self.assertIn("macos-stable", ids)
        self.assertIn(INITDATA_ENTRY_ID, ids)
        self.assertIn("installer", ids)
        self.assertIn('fallback = "macos-stable"', text)
        self.assertIn("max_failures = 2", text)
        self.assertIn(f'default = "{INITDATA_ENTRY_ID}"', text)
        self.assertIn("data-reset=1", text)
        self.assertNotIn(
            "data-reset=1",
            text.split("[[entry]]")[1],
            "the normal stable slot must never carry data-reset=1",
        )

        # The factory GBL default is preserved and ours appended.
        entries = (Path(h.settings.persist_mount) / "efisp/BOOTENTRIES").read_text(
            encoding="utf-8"
        )
        self.assertIn("Normal Boot:ABL_normal.efi", entries)
        self.assertIn(BOOTENTRY_LINE, entries)
        self.assertTrue(h.esp(ESP_INSTALLER_DIR, "backup/BOOTENTRIES.orig").is_file())

        detail = h.store.step("boot")["detail"]
        self.assertEqual(detail.get("reboot_target"), "macos")

    def test_installerd_main_speaks_the_ndjson_protocol(self) -> None:
        """End-to-end through the real frontend, argparse and event loop."""
        h = self.harness()
        settings_file = self.root / "settings.json"
        settings_file.write_text(
            json.dumps(
                {
                    key: (list(value) if isinstance(value, tuple) else value)
                    for key, value in h.settings.as_dict().items()
                    if key != "extra"
                }
            ),
            encoding="utf-8",
        )
        script = self.root / "ui.ndjson"
        script.write_text(
            "\n".join(
                [
                    json.dumps({"type": "start", "config": h.config}),
                    json.dumps({"type": "answer", "id": "ask-1", "value": True}),
                    json.dumps({"type": "answer", "id": "ask-2", "value": str(h.sim / "boot.img")}),
                    json.dumps({"type": "answer", "id": "ask-3", "value": True}),
                ]
            )
            + "\n",
            encoding="utf-8",
        )
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            rc = installerd.main(
                [
                    "--state",
                    str(self.root / "main-state.json"),
                    "--frontend",
                    f"script:{script}",
                    "--simulate-dev",
                    str(h.sim),
                    "--settings",
                    str(settings_file),
                    "--installer-version",
                    "0.6.0-test",
                    "--workdir",
                    str(self.root / "main-work"),
                ]
            )
        self.assertEqual(rc, 0, msg=buffer.getvalue()[-2000:])
        log = Path(h.settings.esp_mount) / ESP_INSTALLER_DIR / "install.log"
        self.assertTrue(log.is_file(), "install.log must be persisted on the ESP")
        log_text = log.read_text(encoding="utf-8")
        self.assertIn("体检通过", log_text)
        self.assertIn("[debug] exec", log_text.replace("simulate:", "exec"))
        events = [json.loads(line) for line in buffer.getvalue().splitlines() if line.strip()]
        self.assertEqual(events[0]["type"], "hello")
        self.assertEqual(events[-1], {"type": "done", "reboot_target": "macos"})
        done = {e["step"] for e in events if e["type"] == "step_status" and e["status"] == "done"}
        self.assertEqual(done, set(STEP_ORDER))
        progress = [e for e in events if e["type"] == "progress"]
        self.assertTrue(progress)
        for event in progress:
            self.assertEqual(
                set(event),
                {"type", "step", "stage", "message", "fraction", "bytesDone", "bytesTotal"},
            )
            self.assertIn(event["step"], STEP_ORDER)
            self.assertGreaterEqual(event["fraction"], 0.0)
            self.assertLessEqual(event["fraction"], 1.0)
        # build_shngroot.py's NDJSON must arrive as `shngroot` progress.
        self.assertTrue(any(e["step"] == "shngroot" and e["stage"] == "download" for e in progress))


class TestResume(StepTestCase):
    def test_kill_mid_shngroot_then_reenter_continues(self) -> None:
        """Power cut inside ``shngroot``; the next boot picks up there."""
        h = self.harness()
        h.runner.failures["build_shngroot.py"] = (1, "Connection reset by peer")
        first = h.run_all()
        self.assertStepFailed(first, "shngroot", "shngroot.build_failed")
        self.assertEqual(h.store.step("gpt")["status"], STATUS_DONE)
        self.assertEqual(h.store.step("esp")["status"], STATUS_DONE)
        # State already migrated onto the ESP before the failure.
        self.assertTrue(h.esp_state_path.is_file())
        self.assertTrue(
            (first.cause or first.error).recoverable, "a network failure must be retryable"
        )

        h.reopen()
        self.assertEqual(h.store.resume_step(), "shngroot")
        second = h.run_all()
        self.assertEqual(second.status, RESULT_DONE, msg=f"{second.error}")
        self.assertEqual(second.executed, ("shngroot", "firmware", "payload", "selfimage", "boot"))
        self.assertEqual(h.store.step("probe")["status"], STATUS_DONE)
        self.assertNotIn("gpt", second.executed)
        self.assertFalse(
            any(call[0].endswith("sgdisk") for call in h.runner.calls),
            "a resumed run must not touch the partition table again",
        )

    def test_resume_with_lost_state_rebuilds_progress_from_the_medium(self) -> None:
        """``state.json`` gone: every finished step must prove itself via verify()."""
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)

        h.reopen(drop_state=True)
        self.assertEqual(h.store.pending_steps(), STEP_ORDER)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        # `check` is intentionally always re-run (battery/model can change);
        # everything else must be recognized as already done on the medium.
        self.assertEqual(result.executed, ("check",))
        self.assertEqual(
            set(result.verified),
            set(STEP_ORDER) - {"check"},
        )
        self.assertFalse(
            any(call[0].endswith("sgdisk") for call in h.runner.calls),
            "medium-truth resume must not rewrite the partition table",
        )

    def test_verify_detects_a_vanished_payload_and_rebuilds_it(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        h.esp(ESP_PAYLOADS_DIR, "kernel-stable.macho").unlink()

        h.reopen(drop_state=True)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertIn("payload", result.executed)
        self.assertTrue(h.esp(ESP_PAYLOADS_DIR, "kernel-stable.macho").is_file())

    def test_shngroot_resume_state_is_kept_on_the_esp(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        resume = h.esp(ESP_INSTALLER_DIR, "shngroot-resume.json")
        self.assertTrue(resume.is_file())
        self.assertEqual(json.loads(resume.read_text(encoding="utf-8"))["version"], 1)


class TestComputerFreeReentry(StepTestCase):
    """The headline goal: later upgrade / reinstall / recovery need no computer."""

    def test_installerd_finds_the_esp_checkpoint_without_any_flag(self) -> None:
        """Booting the resident installer must resume with no --esp-state."""
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)

        settings_file = self.root / "settings2.json"
        settings_file.write_text(
            json.dumps(
                {
                    key: (list(value) if isinstance(value, tuple) else value)
                    for key, value in h.settings.as_dict().items()
                    if key != "extra"
                }
            ),
            encoding="utf-8",
        )
        script = self.root / "ui2.ndjson"
        script.write_text(
            json.dumps({"type": "start", "config": h.config}) + "\n", encoding="utf-8"
        )
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            rc = installerd.main(
                [
                    "--state",
                    str(self.root / "fresh-state.json"),
                    "--frontend",
                    f"script:{script}",
                    "--simulate-dev",
                    str(h.sim),
                    "--settings",
                    str(settings_file),
                    "--installer-version",
                    "0.6.0-test",
                    "--workdir",
                    str(self.root / "reentry-work"),
                ]
            )
        output = buffer.getvalue()
        self.assertEqual(rc, 0, msg=output[-2000:])
        self.assertIn("恢复安装状态", output)
        events = [json.loads(line) for line in output.splitlines() if line.strip()]
        self.assertEqual(events[-1], {"type": "done", "reboot_target": "macos"})
        self.assertFalse(
            [e for e in events if e["type"] == "step_status" and e["status"] == "running"],
            "a completed install must not re-run anything",
        )

    def test_upgrading_the_next_slot_leaves_stable_and_the_table_alone(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        stable_before = h.esp(ESP_PAYLOADS_DIR, "kernel-stable.macho").read_bytes()

        # A later run from the resident installer, targeting the canary slot.
        h.settings.slot = "next"
        h.reopen(drop_state=True)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertEqual(set(result.executed), {"check", "payload", "boot"})
        self.assertFalse(
            any(call[0].endswith(("sgdisk", "mkfs.vfat")) for call in h.runner.calls),
            "an upgrade must not repartition or reformat anything",
        )
        self.assertEqual(
            h.esp(ESP_PAYLOADS_DIR, "kernel-stable.macho").read_bytes(),
            stable_before,
            "the verified stable slot must stay byte-identical",
        )
        manifest = json.loads(
            h.esp(ESP_INSTALLER_DIR, "payload-manifest.json").read_text(encoding="utf-8")
        )
        self.assertEqual(manifest["slot"], "next")
        text = h.toml_text()
        self.assertIn('fallback = "macos-stable"', text)
        self.assertIn("macos-next", [entry.get("id") for entry in menu_entries(text)])

    def test_reinstall_after_wiping_the_esp_rebuilds_everything_but_the_image(self) -> None:
        """Recovery case: the ESP is lost, p16 still holds the system image."""
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        shutil.rmtree(h.settings.esp_mount)

        h.reopen(drop_state=True)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertIn("esp", result.executed)
        self.assertIn("payload", result.executed)
        self.assertIn("shngroot", result.verified, "p16 still has the image: do not refetch")
        self.assertTrue(h.esp(ESP_UNIXNU_DIR, UNIXNU_TOML).is_file())


class TestGptCommit(StepTestCase):
    def test_readback_mismatch_aborts_before_creating_partitions(self) -> None:
        """A torn table write must fail loudly, not continue."""
        h = self.harness()

        def corrupting_write(path, offset, data):
            from backend.steps.common import write_at as original

            return original(path, offset, data[:-1] + bytes([data[-1] ^ 0xFF]))

        with mock.patch("backend.steps.gpt.write_at", side_effect=corrupting_write):
            result = h.run_all()
        self.assertStepFailed(result, "gpt", "gpt.readback_mismatch")
        self.assertFalse(result.error.recoverable)
        self.assertIn("回读", result.error.message)
        self.assertNotIn("unixnu_esp", h.blockdev.partitions())
        self.assertFalse(
            any(call[0].endswith("sgdisk") for call in h.runner.calls),
            "p17 must not be created after a failed table commit",
        )

    def test_declining_the_confirmation_stops_without_writing(self) -> None:
        h = self.harness(answers={"confirm": False})
        result = h.run_all()
        self.assertStepFailed(result, "gpt", "gpt.user_declined")
        self.assertFalse(h.blockdev.exists("unixnu"))

    def test_plan_matches_the_documented_512gb_geometry(self) -> None:
        """Primary/backup slab geometry must match docs/FIRST_TIME_INSTALL.md:229."""
        from backend.steps.common import gpt_plan

        h = self.harness()
        plan = gpt_plan(h.context())
        self.assertEqual(plan.geometry.primary_blocks, 6)
        self.assertEqual(plan.geometry.backup_blocks, 5)
        self.assertEqual(plan.geometry.backup_lba, 124334075)
        self.assertEqual(plan.unixnu_bytes, 328 * (1 << 30))
        self.assertLess(plan.new_userdata_bytes, plan.old_userdata_bytes)
        self.assertEqual(plan.limit_blocks, plan.new_userdata_bytes // 4096)


class TestProbe(StepTestCase):
    def test_oversized_android_data_offers_cleanup_or_wipe(self) -> None:
        h = self.harness(
            # ~480 GiB of live data: far over what a 328 GiB plan leaves behind,
            # so the offline shrink refuses and the user must choose.
            f2fs_used_blocks=120 * 1024 * 1024,
            answers={"confirm": True, "choice": "clean"},
        )
        result = h.run_all()
        self.assertStepFailed(result, "probe", "probe.insufficient_space")
        self.assertTrue((result.cause or result.error).recoverable)
        self.assertEqual(h.ui.asks[0]["kind"], "choice")
        self.assertEqual(
            [option["value"] for option in h.ui.asks[0]["options"]], ["clean", "wipe"]
        )
        self.assertFalse(h.blockdev.exists("unixnu"))

    def test_wipe_branch_rebuilds_f2fs_then_continues(self) -> None:
        h = self.harness(
            f2fs_used_blocks=120 * 1024 * 1024,
            answers={"confirm": True, "choice": "wipe", "usb_pick": None},
        )
        h.ui.answers["usb_pick"] = str(h.sim / "boot.img")
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertTrue(
            any(call[0].endswith("mkfs.f2fs") for call in h.runner.calls),
            "the wipe branch must actually rebuild the filesystem",
        )
        self.assertTrue(h.store.step("probe")["detail"]["wiped_android_data"])
        # Destructive, so it must have been double-confirmed.
        self.assertTrue(any(ask["kind"] == "confirm" for ask in h.ui.asks[:2]))

    def test_shrink_gate_rejects_a_tool_that_reports_success_without_shrinking(self) -> None:
        """exit 0 is not evidence: the block count must actually come down."""
        h = self.harness()
        original = h.runner._tool_f2fs_shrink

        def lying_shrink(argv):
            result = original(argv)
            if len(argv) > 1 and argv[1] == "shrink":
                state = h.runner._f2fs_state()
                state["blocks"] = 120 * 1024 * 1024
                h.runner._write_f2fs_state(state)
            return result

        h.runner._tool_f2fs_shrink = lying_shrink  # type: ignore[method-assign]
        result = h.run_all()
        self.assertStepFailed(result, "probe", "probe.gate_failed")
        self.assertFalse(h.blockdev.exists("unixnu"), "no table write after a failed shrink")

    def test_happy_path_really_shrinks_the_filesystem(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        detail = h.store.step("probe")["detail"]
        self.assertGreater(detail["blocks_before"], detail["limit_blocks"])
        self.assertLessEqual(detail["blocks_after"], detail["limit_blocks"])
        self.assertFalse(detail["wiped_android_data"])


class TestFirmware(StepTestCase):
    def test_pin_miss_is_a_warning_not_a_failure(self) -> None:
        h = self.harness()
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        manifest = json.loads(
            h.esp(ESP_WORK_RELDIR, FW_MANIFEST).read_text(encoding="utf-8")
        )
        self.assertEqual(
            {entry["name"] for entry in manifest["files"]},
            {item.name for item in FIRMWARE_TABLE},
        )
        # Fixture blobs are synthetic, so no digest can be in the real pins.
        self.assertTrue(all(value is False for value in manifest["pins"].values()))
        self.assertTrue(h.ui.logged("不在 pins 清单内", "warn"))
        self.assertEqual(h.store.step("firmware")["status"], STATUS_DONE)

    def test_pin_hit_is_reported_as_matched(self) -> None:
        """Guards against the pin check being vacuously false for everything."""
        from backend.steps.common import sha256_file

        h = self.harness()
        blob = h.sim / "fixtures/vendor/firmware/vpu40_1v.mbn"
        pins_dir = self.root / "pins"
        pins_dir.mkdir(parents=True, exist_ok=True)
        (pins_dir / "video-firmware.pins").write_text(
            f"{sha256_file(blob)}  {blob.stat().st_size}  video-firmware/vpu40_1v.mbn\n",
            encoding="utf-8",
        )
        h.settings.pins_dir = str(pins_dir)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        manifest = json.loads(
            h.esp(ESP_WORK_RELDIR, FW_MANIFEST).read_text(encoding="utf-8")
        )
        self.assertIs(manifest["pins"]["vpu40_1v.mbn"], True)
        self.assertIsNone(manifest["pins"]["bdwlan.elf"], "absent manifest -> unknown, not False")

    def test_missing_vendor_blob_fails_the_step(self) -> None:
        h = self.harness()
        (h.sim / "fixtures/vendor/firmware/gen80900_sqe.fw").unlink()

        result = h.run_all()
        self.assertStepFailed(result, "firmware", "firmware.file_missing")

    def test_read_only_mounts_are_released(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        self.assertNotIn(h.settings.persist_mount, h.runner.mounts)
        self.assertNotIn(h.settings.vendor_mount, h.runner.mounts)
        self.assertTrue(any(call[0] == "umount" for call in h.runner.calls))


class TestPayload(StepTestCase):
    def test_usb_source_imports_validates_and_splits(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        manifest = json.loads(
            h.esp(ESP_INSTALLER_DIR, "payload-manifest.json").read_text(encoding="utf-8")
        )
        self.assertEqual(manifest["source"], "usb")
        self.assertEqual(manifest["slot"], "stable")
        self.assertEqual(manifest["boot_img"]["bytes"], (h.sim / "boot.img").stat().st_size)
        self.assertEqual(len(manifest["boot_img"]["sha256"]), 64)
        args = h.esp(ESP_INSTALLER_DIR, "kernel-args.txt").read_text(encoding="utf-8").strip()
        self.assertEqual(args, "-v debug=0x8 serial=3")
        self.assertIn(f'args = "{args}"', h.toml_text())
        self.assertEqual(h.ui.asks[-1]["kind"], "confirm")  # the efisp confirmation
        self.assertTrue(any(ask["kind"] == "usb_pick" for ask in h.ui.asks))

    def test_undersized_boot_img_is_rejected_by_the_size_gate(self) -> None:
        h = self.harness(boot_img_bytes=40 * 1024 * 1024)

        result = h.run_all()
        self.assertStepFailed(result, "payload", "payload.usb_empty")

    def test_non_android_image_is_rejected_by_the_magic_gate(self) -> None:
        h = self.harness()
        boot = h.sim / "boot.img"
        with boot.open("r+b") as handle:
            handle.write(b"NOTANDRD")

        result = h.run_all()
        self.assertStepFailed(result, "payload", "payload.magic_rejected")

    def test_github_option_is_withheld_without_credentials(self) -> None:
        h = self.harness(
            config={"data_gib": 328, "payload_source": "github", "wifi": None},
            answers={"confirm": True, "choice": "skip"},
        )
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertTrue(h.ui.logged("未配置 GitHub client_id", "warn"))
        choice_asks = [ask for ask in h.ui.asks if ask["kind"] == "choice"]
        self.assertTrue(choice_asks)
        self.assertNotIn(
            "github", [option["value"] for option in choice_asks[0]["options"]]
        )

    def test_github_option_is_offered_when_configured(self) -> None:
        h = self.harness(
            config={"data_gib": 328, "payload_source": None, "wifi": None},
            answers={"confirm": True, "choice": "usb", "usb_pick": None},
            overrides={"github_client_id": "Iv1.testclientid", "github_repo": "user/private"},
        )
        h.ui.answers["usb_pick"] = str(h.sim / "boot.img")
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        choice_asks = [ask for ask in h.ui.asks if ask["kind"] == "choice"]
        self.assertEqual(
            [option["value"] for option in choice_asks[0]["options"]],
            ["github", "usb", "skip"],
        )


class TestSkipBranch(StepTestCase):
    def test_skipping_boot_img_still_finishes_with_an_android_reboot(self) -> None:
        h = self.harness(config={"data_gib": 328, "payload_source": "skip", "wifi": None})
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        manifest = json.loads(
            h.esp(ESP_INSTALLER_DIR, "payload-manifest.json").read_text(encoding="utf-8")
        )
        self.assertEqual(manifest["source"], "skip")
        self.assertFalse(h.esp(ESP_UNIXNU_DIR, UNIXNU_TOML).exists())
        detail = h.store.step("boot")["detail"]
        self.assertEqual(detail["reboot_target"], "android")
        self.assertFalse(detail["finalized"])
        self.assertTrue(h.ui.logged("无法启动 macOS", "warn"))
        # The system image and the resident installer are still in place, so the
        # user can finish later without a computer.
        self.assertTrue(h.esp(ESP_SELFIMAGE_DIR, "installer.img").is_file())

    def test_failed_payload_can_be_skipped_by_the_user(self) -> None:
        from backend.stepcore import ON_FAILURE_SKIP

        h = self.harness()
        (h.sim / "boot.img").unlink()
        result = h.run_all(on_failure=lambda *_: ON_FAILURE_SKIP)
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertEqual(h.store.step("payload")["status"], STATUS_SKIPPED)
        self.assertEqual(h.store.step("boot")["detail"]["reboot_target"], "android")

    def test_selfimage_skips_without_a_configured_source(self) -> None:
        h = self.harness(overrides={"self_image_source": ""})
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertEqual(h.store.step("selfimage")["detail"]["status"], "skipped")
        self.assertTrue(h.ui.logged("仍需连接电脑", "warn"))
        self.assertNotIn("installer", [e.get("id") for e in menu_entries(h.toml_text())])


class TestCheckGates(StepTestCase):
    def test_low_battery_blocks_the_install(self) -> None:
        h = self.harness(battery_pct=11)
        result = h.run_all()
        self.assertStepFailed(result, "check", "check.battery_low")
        self.assertTrue((result.cause or result.error).recoverable)

    def test_derivative_model_is_rejected(self) -> None:
        h = self.harness(model="OPD2516")
        result = h.run_all()
        self.assertStepFailed(result, "check", "check.model_rejected")
        self.assertFalse(result.error.recoverable)

    def test_device_facts_land_in_state(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        device = h.store.data["device"]
        self.assertEqual(device["model"], "OPD2515")
        self.assertEqual(device["slot"], "a")
        self.assertEqual(device["battery_pct"], 88)
        self.assertGreater(device["ufs_bytes"], 400 * (1 << 30))
        detail = h.store.step("check")["detail"]
        self.assertEqual(detail["seed_logical_gib"], 306)
        self.assertLessEqual(detail["min_unixnu_bytes"], 328 * (1 << 30))

    def test_missing_factory_partition_is_fatal(self) -> None:
        h = self.harness()
        (h.sim / "persist").unlink()
        result = h.run_all()
        self.assertStepFailed(result, "check", "check.partition_missing")
        self.assertFalse(result.error.recoverable)


class TestShngroot(StepTestCase):
    def test_magic_check_rejects_a_silent_no_op_build(self) -> None:
        """A tool that exits 0 without writing must not be accepted."""
        h = self.harness()
        with mock.patch.object(
            SimulatedRunner, "_simulate_shngroot", autospec=True
        ) as fake:
            fake.side_effect = lambda self, argv, on_line: __import__(
                "backend.runner", fromlist=["CommandResult"]
            ).CommandResult(0, "", "", argv)
            result = h.run_all()
        self.assertStepFailed(result, "shngroot", "shngroot.magic_missing")
        self.assertStepFailed(result, "shngroot", "shngroot.magic_missing")

    def test_already_written_image_is_not_downloaded_again(self) -> None:
        h = self.harness()
        self.assertEqual(h.run_all().status, RESULT_DONE)
        self.assertTrue(
            any("build_shngroot.py" in " ".join(call) for call in h.runner.calls)
        )
        h.reopen(drop_state=True)
        result = h.run_all()
        self.assertEqual(result.status, RESULT_DONE, msg=f"{result.error}")
        self.assertIn("shngroot", result.verified)
        self.assertFalse(
            any("build_shngroot.py" in " ".join(call) for call in h.runner.calls),
            "an image whose magics are already on p16 must not be re-downloaded",
        )


class TestSimulationContract(StepTestCase):
    def test_unknown_tool_is_loudly_unsupported(self) -> None:
        """A new external dependency must fail CI, not silently succeed."""
        h = self.harness()
        result = h.runner.run(["some-new-tool", "--do-it"])
        self.assertEqual(result.returncode, 127)
        self.assertIn("没有 some-new-tool 的模拟实现", result.stderr)

    def test_real_runner_reports_a_missing_binary(self) -> None:
        from backend.runner import CommandRunner

        result = CommandRunner().run(["opd2515-definitely-not-a-real-binary"])
        self.assertEqual(result.returncode, 127)
        self.assertFalse(result.ok)


if __name__ == "__main__":
    unittest.main()
