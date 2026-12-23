#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Host unit tests for the tablet installer state store and pipeline resume.

Zero network, zero device I/O, zero third-party packages (the installer backend
runs in an initramfs with Python 3.11 standard library only).

Covered:

* atomic ``state.json`` writes (tmp + rename, rolling ``.bak``, crash safety);
* the two-phase ``/tmp`` -> ESP migration and its read-back gate;
* corrupt / truncated / version-mismatched checkpoint tolerance;
* resume semantics: verify-first short circuit, power-loss continuation,
  ``--from-step`` bypass, skip policy and retry caps.
"""
from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parent.parent
INSTALLER_ROOT = REPO_ROOT / "installer"
if str(INSTALLER_ROOT) not in sys.path:
    sys.path.insert(0, str(INSTALLER_ROOT))

from backend.state import StateError, StateStore, atomic_write_json, new_state  # noqa: E402
from backend.stepcore import (  # noqa: E402
    ON_FAILURE_ABORT,
    ON_FAILURE_RETRY,
    ON_FAILURE_SKIP,
    RESULT_ABORTED,
    RESULT_DONE,
    RESULT_FAILED,
    Step,
    StepContext,
    StepError,
    build_registry,
    run_pipeline,
)
from proto.step_ids import (  # noqa: E402
    ERR_STEP_MAX_ATTEMPTS,
    ERR_STEP_MISSING,
    ERR_STEP_REQUIRES_UNMET,
    ERR_UI_ABORTED,
    ESP_STATE_RELPATH,
    STATE_VERSION,
    STATUS_DONE,
    STATUS_FAILED,
    STATUS_PENDING,
    STATUS_SKIPPED,
    STEP_ORDER,
)


class RecordingUI:
    """Minimal frontend stand-in that records what the pipeline reported."""

    def __init__(self) -> None:
        self.statuses: list[tuple[str, str]] = []
        self.logs: list[tuple[str, str]] = []
        self.errors: list[dict] = []

    def step_status(self, step: str, status: str, error=None) -> None:
        self.statuses.append((step, status))
        if error:
            self.errors.append(dict(error))

    def log(self, level: str, message: str) -> None:
        self.logs.append((level, message))

    def progress(self, *args, **kwargs) -> None:  # pragma: no cover - unused here
        pass


class ScriptedStep(Step):
    """A step whose ``verify``/``run`` behaviour is dictated by the test."""

    def __init__(
        self,
        name: str,
        *,
        verify_result=False,
        run_raises: Exception | None = None,
        detail: dict | None = None,
        requires: tuple[str, ...] = (),
    ) -> None:
        self.name = name
        self.requires = requires
        self._verify_result = verify_result
        self._run_raises = run_raises
        self._detail = detail if detail is not None else {"ran": True}
        self.verify_calls = 0
        self.run_calls = 0
        super().__init__()

    def verify(self, ctx: StepContext) -> bool:
        self.verify_calls += 1
        if callable(self._verify_result):
            return bool(self._verify_result(self))
        return bool(self._verify_result)

    def run(self, ctx: StepContext) -> dict:
        self.run_calls += 1
        if self._run_raises is not None:
            raise self._run_raises
        return dict(self._detail)


class InstallerTestCase(unittest.TestCase):
    """Shared fixtures."""

    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)
        self.tmp_state = self.root / "tmp" / "state.json"
        self.esp_mount = self.root / "esp"
        self.esp_state = self.esp_mount / ESP_STATE_RELPATH
        self.addCleanup(self._tmp.cleanup)

    def make_store(
        self, esp: bool = False, version: str = "0.6.0-test", name: str = "state.json"
    ) -> StateStore:
        return StateStore(
            self.tmp_state.with_name(name),
            self.esp_state if esp else None,
            installer_version=version,
        )

    def make_ctx(self, store: StateStore, ui: RecordingUI | None = None) -> StepContext:
        return StepContext(state=store, ui=ui or RecordingUI(), config={}, device={})


class TestAtomicWrite(InstallerTestCase):
    def test_save_creates_parsable_document_with_no_tmp_left_behind(self) -> None:
        store = self.make_store()
        store.save()
        self.assertTrue(self.tmp_state.is_file())
        self.assertFalse(self.tmp_state.with_name("state.json.tmp").exists())
        raw = self.tmp_state.read_text(encoding="utf-8")
        self.assertTrue(raw.endswith("\n"), "state.json must end with a newline")
        doc = json.loads(raw)
        self.assertEqual(doc["version"], STATE_VERSION)
        self.assertEqual(doc["installer_version"], "0.6.0-test")
        self.assertEqual(sorted(doc["steps"]), sorted(STEP_ORDER))
        self.assertEqual(set(doc["steps"]["check"]), {
            "status", "attempts", "started", "finished", "error", "detail",
        })

    def test_document_matches_state_schema_required_shape(self) -> None:
        """Keys and enums must match installer/proto/state.schema.json."""
        schema = json.loads(
            (INSTALLER_ROOT / "proto" / "state.schema.json").read_text(encoding="utf-8")
        )
        store = self.make_store()
        store.save()
        doc = json.loads(self.tmp_state.read_text(encoding="utf-8"))
        self.assertEqual(sorted(doc), sorted(schema["required"]))
        self.assertEqual(sorted(doc), sorted(schema["properties"]))
        step_schema = schema["$defs"]["step"]
        self.assertEqual(sorted(doc["steps"]["check"]), sorted(step_schema["required"]))
        self.assertEqual(
            sorted(doc["device"]), sorted(schema["properties"]["device"]["properties"])
        )
        self.assertEqual(
            sorted(doc["config"]), sorted(schema["properties"]["config"]["properties"])
        )
        self.assertEqual(
            sorted(schema["properties"]["steps"]["required"]), sorted(STEP_ORDER)
        )

    def test_second_save_keeps_previous_copy_as_bak(self) -> None:
        store = self.make_store()
        store.save()
        first = json.loads(self.tmp_state.read_text(encoding="utf-8"))
        store.set_step("check", status=STATUS_DONE, attempts=1)
        backup = self.tmp_state.with_name("state.json.bak")
        self.assertTrue(backup.is_file(), "previous checkpoint must survive as .bak")
        self.assertEqual(json.loads(backup.read_text(encoding="utf-8")), first)
        self.assertEqual(
            json.loads(self.tmp_state.read_text(encoding="utf-8"))["steps"]["check"]["status"],
            STATUS_DONE,
        )

    def test_write_creates_missing_parent_directories(self) -> None:
        target = self.root / "deep" / "nested" / "state.json"
        atomic_write_json(target, {"version": STATE_VERSION})
        self.assertEqual(json.loads(target.read_text(encoding="utf-8")), {"version": STATE_VERSION})

    def test_interrupted_replace_leaves_previous_file_intact(self) -> None:
        """A power loss during the rename must not corrupt the committed file."""
        store = self.make_store()
        store.save()
        good = self.tmp_state.read_text(encoding="utf-8")
        store.data["steps"]["check"]["status"] = STATUS_DONE
        with mock.patch("backend.state.os.replace", side_effect=OSError("power loss")):
            with self.assertRaises(StateError):
                store.save()
        self.assertEqual(self.tmp_state.read_text(encoding="utf-8"), good)
        self.assertFalse(
            self.tmp_state.with_name("state.json.tmp").exists(),
            "the partial temp file must be cleaned up",
        )

    def test_unwritable_target_raises_state_error(self) -> None:
        blocker = self.root / "blocker"
        blocker.write_text("not a directory", encoding="utf-8")
        with self.assertRaises(StateError):
            atomic_write_json(blocker / "state.json", {"version": STATE_VERSION})

    def test_set_step_rejects_unknown_fields_and_steps(self) -> None:
        store = self.make_store()
        with self.assertRaises(KeyError):
            store.set_step("check", bogus=1)
        with self.assertRaises(KeyError):
            store.set_step("not_a_step", status=STATUS_DONE)

    def test_reaching_done_clears_a_previous_error(self) -> None:
        store = self.make_store()
        store.set_step(
            "check",
            status=STATUS_FAILED,
            error={"code": "check.battery_low", "message": "电量不足", "recoverable": True},
        )
        self.assertIsNotNone(store.step("check")["error"])
        store.set_step("check", status=STATUS_DONE)
        self.assertIsNone(store.step("check")["error"])


class TestEspPromotion(InstallerTestCase):
    def test_promote_moves_state_to_esp_and_drops_tmp_copy(self) -> None:
        store = self.make_store()
        store.set_step("gpt", status=STATUS_DONE, attempts=1)
        self.assertFalse(store.on_esp)
        self.assertEqual(store.path, self.tmp_state)

        target = store.promote_to_esp(StateStore.esp_state_path(self.esp_mount))

        self.assertEqual(target, self.esp_state)
        self.assertTrue(self.esp_state.is_file())
        self.assertTrue(store.on_esp)
        self.assertEqual(store.path, self.esp_state)
        self.assertFalse(self.tmp_state.exists(), "tmpfs copy must be removed after migration")
        self.assertFalse(self.tmp_state.with_name("state.json.bak").exists())
        migrated = json.loads(self.esp_state.read_text(encoding="utf-8"))
        self.assertEqual(migrated["steps"]["gpt"]["status"], STATUS_DONE)
        self.assertEqual(migrated["run_id"], store.data["run_id"])

    def test_canonical_esp_path_matches_protocol(self) -> None:
        self.assertEqual(
            StateStore.esp_state_path("/mnt/esp"),
            Path("/mnt/esp") / "EFI/UniXNU/Installer/state.json",
        )
        self.assertEqual(ESP_STATE_RELPATH, "EFI/UniXNU/Installer/state.json")

    def test_saves_after_promotion_land_on_esp_only(self) -> None:
        store = self.make_store()
        store.promote_to_esp(self.esp_state)
        store.set_step("esp", status=STATUS_DONE)
        self.assertEqual(
            json.loads(self.esp_state.read_text(encoding="utf-8"))["steps"]["esp"]["status"],
            STATUS_DONE,
        )
        self.assertFalse(self.tmp_state.exists())

    def test_promote_is_idempotent(self) -> None:
        store = self.make_store()
        store.promote_to_esp(self.esp_state)
        run_id = store.data["run_id"]
        store.promote_to_esp(self.esp_state)
        self.assertEqual(json.loads(self.esp_state.read_text(encoding="utf-8"))["run_id"], run_id)

    def test_readback_mismatch_keeps_tmp_copy_and_raises(self) -> None:
        """If the ESP write does not read back byte-for-byte, do not drop /tmp."""
        store = self.make_store()
        store.save()

        def lying_write(path, doc, **kwargs):
            Path(path).parent.mkdir(parents=True, exist_ok=True)
            Path(path).write_text(json.dumps({"version": STATE_VERSION}), encoding="utf-8")

        with mock.patch("backend.state.atomic_write_json", side_effect=lying_write):
            with self.assertRaises(StateError):
                store.promote_to_esp(self.esp_state)
        self.assertTrue(self.tmp_state.is_file(), "a failed migration must keep the /tmp copy")
        self.assertFalse(store.on_esp)
        self.assertEqual(store.path, self.tmp_state)

    def test_unreadable_esp_target_raises_and_preserves_tmp(self) -> None:
        store = self.make_store()
        store.save()
        with mock.patch("backend.state.atomic_write_json", return_value=None):
            with self.assertRaises(StateError):
                store.promote_to_esp(self.esp_state)
        self.assertTrue(self.tmp_state.is_file())
        self.assertFalse(store.on_esp)


class TestCorruptionTolerance(InstallerTestCase):
    def _write(self, path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def test_truncated_esp_file_falls_back_to_backup(self) -> None:
        store = self.make_store(esp=True)
        store.set_step("check", status=STATUS_DONE)
        store.set_step("probe", status=STATUS_DONE)  # pushes the previous copy into .bak
        self._write(self.esp_state, '{"version": 1, "steps": {"chec')

        reopened = self.make_store(esp=True)
        self.assertTrue(reopened.load())
        self.assertEqual(reopened.loaded_from, self.esp_state.with_name("state.json.bak"))
        self.assertEqual(reopened.step("check")["status"], STATUS_DONE)
        self.assertTrue(self.esp_state.with_name("state.json.corrupt").is_file())
        self.assertTrue(any("解析失败" in msg for msg in reopened.load_warnings))

    def test_all_esp_copies_corrupt_falls_back_to_tmp(self) -> None:
        tmp_store = self.make_store()
        tmp_store.set_step("check", status=STATUS_DONE)
        self._write(self.esp_state, "}{ not json")
        self._write(self.esp_state.with_name("state.json.bak"), "also not json")

        reopened = self.make_store(esp=True)
        self.assertTrue(reopened.load())
        self.assertEqual(reopened.loaded_from, self.tmp_state)
        self.assertEqual(reopened.step("check")["status"], STATUS_DONE)
        self.assertTrue(self.esp_state.with_name("state.json.corrupt").is_file())

    def test_version_mismatch_is_quarantined_not_guessed(self) -> None:
        doc = new_state("0.6.0-test")
        doc["version"] = STATE_VERSION + 1
        doc["steps"]["check"]["status"] = STATUS_DONE
        self._write(self.esp_state, json.dumps(doc))

        reopened = self.make_store(esp=True)
        self.assertFalse(reopened.load(), "an incompatible version must not be adopted")
        self.assertEqual(reopened.step("check")["status"], STATUS_PENDING)
        self.assertTrue(self.esp_state.with_name("state.json.corrupt").is_file())
        self.assertTrue(any("version" in msg for msg in reopened.load_warnings))

    def test_non_object_root_is_quarantined(self) -> None:
        self._write(self.esp_state, "[1, 2, 3]")
        reopened = self.make_store(esp=True)
        self.assertFalse(reopened.load())
        self.assertTrue(self.esp_state.with_name("state.json.corrupt").is_file())

    def test_no_usable_checkpoint_starts_fresh_without_raising(self) -> None:
        store = self.make_store(esp=True)
        self.assertFalse(store.load())
        self.assertIsNone(store.loaded_from)
        self.assertEqual(store.pending_steps(), STEP_ORDER)
        store.save()  # fresh state must still be persistable
        self.assertTrue(self.esp_state.is_file())

    def test_partial_document_is_repaired_to_schema_shape(self) -> None:
        self._write(
            self.esp_state,
            json.dumps(
                {
                    "version": STATE_VERSION,
                    "run_id": "f" * 32,
                    "steps": {"check": {"status": STATUS_DONE}},
                    "unknown_key": "dropped",
                }
            ),
        )
        store = self.make_store(esp=True)
        self.assertTrue(store.load())
        self.assertEqual(store.step("check")["status"], STATUS_DONE)
        self.assertEqual(store.step("check")["attempts"], 0)
        self.assertEqual(store.step("check")["detail"], {})
        self.assertEqual(store.step("gpt")["status"], STATUS_PENDING)
        self.assertNotIn("unknown_key", store.data)
        self.assertEqual(store.data["device"]["model"], None)
        self.assertEqual(store.data["run_id"], "f" * 32)

    def test_loaded_state_adopts_the_running_installer_version(self) -> None:
        old = self.make_store(esp=True, version="0.5.0-old")
        old.save()
        new = self.make_store(esp=True, version="0.6.0-test")
        self.assertTrue(new.load())
        self.assertEqual(new.data["installer_version"], "0.6.0-test")
        self.assertEqual(new.data["run_id"], old.data["run_id"], "run_id survives a resume")


class TestResumeSemantics(InstallerTestCase):
    def _all_steps(self, **overrides) -> dict[str, ScriptedStep]:
        steps = {}
        for name in STEP_ORDER:
            steps[name] = overrides.get(name, ScriptedStep(name))
        return steps

    def test_pending_and_resume_helpers(self) -> None:
        store = self.make_store()
        self.assertEqual(store.pending_steps(), STEP_ORDER)
        self.assertEqual(store.resume_step(), "check")
        self.assertFalse(store.is_complete())
        store.set_step("check", status=STATUS_DONE)
        store.set_step("probe", status=STATUS_SKIPPED)
        self.assertEqual(store.resume_step(), "gpt")
        for name in STEP_ORDER:
            store.set_step(name, status=STATUS_DONE)
        self.assertTrue(store.is_complete())
        self.assertIsNone(store.resume_step())

    def test_step_list_payload_covers_every_step_once(self) -> None:
        store = self.make_store()
        store.set_step("check", status=STATUS_DONE)
        listing = store.step_list()
        self.assertEqual([entry["id"] for entry in listing], list(STEP_ORDER))
        self.assertEqual(listing[0]["status"], STATUS_DONE)
        self.assertTrue(all(entry["title"] for entry in listing))

    def test_verify_true_marks_done_without_running(self) -> None:
        """The resume mechanism: an already-present artefact is never rebuilt."""
        store = self.make_store()
        ui = RecordingUI()
        steps = self._all_steps(
            check=ScriptedStep("check", verify_result=True),
            probe=ScriptedStep("probe", verify_result=True),
        )
        result = run_pipeline(build_registry(steps.values()), self.make_ctx(store, ui))
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(result.verified[:2], ("check", "probe"))
        self.assertEqual(steps["check"].run_calls, 0)
        self.assertEqual(steps["probe"].run_calls, 0)
        self.assertEqual(steps["gpt"].run_calls, 1)
        self.assertEqual(store.step("check")["detail"], {"verified": True})
        self.assertEqual(store.step("check")["attempts"], 0)
        self.assertEqual(store.step("gpt")["detail"], {"ran": True})
        self.assertEqual(store.step("gpt")["attempts"], 1)
        self.assertTrue(store.is_complete())

    def test_power_loss_resume_continues_from_the_failed_step(self) -> None:
        """Process 1 dies at `gpt`; process 2 reloads state and picks up there."""
        store = self.make_store()
        first_steps = self._all_steps(
            gpt=ScriptedStep(
                "gpt", run_raises=StepError("gpt.readback_mismatch", "回读不一致", False)
            )
        )
        first = run_pipeline(build_registry(first_steps.values()), self.make_ctx(store))
        self.assertEqual(first.status, RESULT_FAILED)
        self.assertEqual(first.failed_step, "gpt")
        self.assertEqual(store.step("check")["status"], STATUS_DONE)
        self.assertEqual(store.step("gpt")["status"], STATUS_FAILED)
        self.assertEqual(store.step("gpt")["attempts"], 1)

        # --- simulated power cycle: brand new process, same medium ---------
        resumed = self.make_store()
        self.assertTrue(resumed.load())
        self.assertEqual(resumed.resume_step(), "gpt")
        second_steps = self._all_steps()
        second = run_pipeline(build_registry(second_steps.values()), self.make_ctx(resumed))
        self.assertEqual(second.status, RESULT_DONE)
        self.assertEqual(second_steps["check"].run_calls, 0, "done steps are not re-run")
        self.assertEqual(second_steps["check"].verify_calls, 0, "done steps are trusted")
        self.assertEqual(second_steps["gpt"].run_calls, 1)
        self.assertEqual(resumed.step("gpt")["attempts"], 2, "attempts accumulate across boots")
        self.assertIsNone(resumed.step("gpt")["error"])

    def test_resume_without_state_file_relies_on_verify(self) -> None:
        """state.json lost entirely: verify() must re-derive progress from the medium."""
        store = self.make_store()
        done_on_medium = {"check", "probe", "gpt", "esp"}
        steps = self._all_steps(
            **{
                name: ScriptedStep(name, verify_result=True)
                for name in done_on_medium
            }
        )
        result = run_pipeline(build_registry(steps.values()), self.make_ctx(store))
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(set(result.verified), done_on_medium)
        for name in done_on_medium:
            self.assertEqual(steps[name].verify_calls, 1)
            self.assertEqual(steps[name].run_calls, 0)
        self.assertEqual(steps["shngroot"].run_calls, 1)

    def test_revalidate_reruns_a_done_step_whose_artefact_vanished(self) -> None:
        store = self.make_store()
        store.set_step("check", status=STATUS_DONE)
        steps = self._all_steps()
        result = run_pipeline(
            build_registry(steps.values()), self.make_ctx(store), revalidate=True
        )
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(steps["check"].verify_calls, 1)
        self.assertEqual(steps["check"].run_calls, 1)

    def test_from_step_bypass_leaves_earlier_records_untouched(self) -> None:
        store = self.make_store()
        store.set_step(
            "check",
            status=STATUS_FAILED,
            error={"code": "check.battery_low", "message": "电量不足", "recoverable": True},
        )
        steps = self._all_steps()
        result = run_pipeline(
            build_registry(steps.values()), self.make_ctx(store), from_step="esp"
        )
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(store.step("check")["status"], STATUS_FAILED)
        self.assertEqual(steps["check"].verify_calls, 0)
        self.assertEqual(steps["probe"].run_calls, 0)
        self.assertEqual(steps["esp"].run_calls, 1)
        self.assertEqual(store.step("boot")["status"], STATUS_DONE)

    def test_retry_then_success_records_attempts(self) -> None:
        flaky = ScriptedStep("firmware", run_raises=StepError("firmware.mount_failed", "挂载失败"))
        steps = self._all_steps(firmware=flaky)
        store = self.make_store()

        def heal(step, error, attempts):
            flaky._run_raises = None  # the user fixed the condition, then retried
            return ON_FAILURE_RETRY

        result = run_pipeline(
            build_registry(steps.values()), self.make_ctx(store), on_failure=heal
        )
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(flaky.run_calls, 2)
        self.assertEqual(store.step("firmware")["attempts"], 2)
        self.assertEqual(store.step("firmware")["status"], STATUS_DONE)
        self.assertIsNone(store.step("firmware")["error"])

    def test_retry_cap_stops_with_max_attempts(self) -> None:
        steps = self._all_steps(
            firmware=ScriptedStep("firmware", run_raises=StepError("firmware.mount_failed", "挂载失败"))
        )
        store = self.make_store()
        result = run_pipeline(
            build_registry(steps.values()),
            self.make_ctx(store),
            on_failure=lambda *a: ON_FAILURE_RETRY,
            max_attempts=2,
        )
        self.assertEqual(result.status, RESULT_FAILED)
        self.assertEqual(result.error.code, ERR_STEP_MAX_ATTEMPTS)
        self.assertEqual(steps["firmware"].run_calls, 2)

    def test_skip_is_allowed_only_for_skippable_steps(self) -> None:
        store = self.make_store()
        steps = self._all_steps(
            payload=ScriptedStep("payload", run_raises=StepError("payload.gate_d_failed", "校验失败"))
        )
        result = run_pipeline(
            build_registry(steps.values()),
            self.make_ctx(store),
            on_failure=lambda *a: ON_FAILURE_SKIP,
        )
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(store.step("payload")["status"], STATUS_SKIPPED)
        self.assertEqual(store.step("boot")["status"], STATUS_DONE)

        store2 = self.make_store(name="state2.json")
        ui = RecordingUI()
        steps2 = self._all_steps(
            shngroot=ScriptedStep("shngroot", run_raises=StepError("shngroot.hash_mismatch", "哈希不符"))
        )
        refused = run_pipeline(
            build_registry(steps2.values()),
            self.make_ctx(store2, ui),
            on_failure=lambda *a: ON_FAILURE_SKIP,
        )
        self.assertEqual(refused.status, RESULT_FAILED)
        self.assertEqual(refused.failed_step, "shngroot")
        self.assertEqual(store2.step("shngroot")["status"], STATUS_FAILED)
        self.assertTrue(any("不允许跳过" in msg for _, msg in ui.logs))

    def test_skipped_step_survives_a_resume(self) -> None:
        store = self.make_store()
        store.set_step("payload", status=STATUS_SKIPPED)
        steps = self._all_steps()
        result = run_pipeline(build_registry(steps.values()), self.make_ctx(store))
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(steps["payload"].run_calls, 0)
        self.assertEqual(store.step("payload")["status"], STATUS_SKIPPED)

    def test_abort_verdict_stops_the_pipeline(self) -> None:
        store = self.make_store()
        steps = self._all_steps(
            esp=ScriptedStep("esp", run_raises=StepError("esp.mkfs_failed", "格式化失败"))
        )
        result = run_pipeline(
            build_registry(steps.values()),
            self.make_ctx(store),
            on_failure=lambda *a: ON_FAILURE_ABORT,
        )
        self.assertEqual(result.status, RESULT_ABORTED)
        self.assertEqual(result.error.code, ERR_UI_ABORTED)
        self.assertEqual(store.step("esp")["status"], STATUS_FAILED)
        self.assertEqual(store.step("shngroot")["status"], STATUS_PENDING)

    def test_user_abort_between_steps_is_honoured(self) -> None:
        store = self.make_store()
        steps = self._all_steps()
        flag = {"abort": False}

        def abort_after_check() -> bool:
            return flag["abort"]

        ctx = StepContext(state=store, ui=RecordingUI(), abort_requested=abort_after_check)
        steps["check"] = ScriptedStep("check", detail={"ran": True})
        original_run = steps["check"].run

        def run_and_request_abort(c):
            flag["abort"] = True
            return original_run(c)

        steps["check"].run = run_and_request_abort  # type: ignore[method-assign]
        result = run_pipeline(build_registry(steps.values()), ctx)
        self.assertEqual(result.status, RESULT_ABORTED)
        self.assertEqual(store.step("check")["status"], STATUS_DONE)
        self.assertEqual(store.step("probe")["status"], STATUS_PENDING)

    def test_missing_implementation_is_fatal(self) -> None:
        store = self.make_store()
        result = run_pipeline({}, self.make_ctx(store))
        self.assertEqual(result.status, RESULT_FAILED)
        self.assertEqual(result.error.code, ERR_STEP_MISSING)
        self.assertFalse(result.error.recoverable)
        self.assertEqual(store.step("check")["status"], STATUS_FAILED)

    def test_unmet_requires_is_fatal(self) -> None:
        store = self.make_store()
        store.set_step("check", status=STATUS_DONE)
        steps = self._all_steps(payload=ScriptedStep("payload", requires=("esp",)))
        result = run_pipeline(
            build_registry(steps.values()), self.make_ctx(store), from_step="payload"
        )
        self.assertEqual(result.status, RESULT_FAILED)
        self.assertEqual(result.error.code, ERR_STEP_REQUIRES_UNMET)

    def test_verify_exception_is_downgraded_not_fatal(self) -> None:
        store = self.make_store()
        ui = RecordingUI()

        class ExplodingVerify(ScriptedStep):
            def verify(self, ctx):
                self.verify_calls += 1
                raise OSError("sysfs disappeared")

        steps = self._all_steps(check=ExplodingVerify("check"))
        result = run_pipeline(build_registry(steps.values()), self.make_ctx(store, ui))
        self.assertEqual(result.status, RESULT_DONE)
        self.assertEqual(steps["check"].run_calls, 1)
        self.assertTrue(any("预检抛出" in msg for _, msg in ui.logs))

    def test_unexpected_crash_is_recoverable_once(self) -> None:
        store = self.make_store()
        steps = self._all_steps(check=ScriptedStep("check", run_raises=RuntimeError("boom")))
        verdicts: list[str] = []

        def policy(step, error, attempts):
            verdicts.append(error.code)
            return ON_FAILURE_ABORT

        result = run_pipeline(
            build_registry(steps.values()), self.make_ctx(store), on_failure=policy
        )
        self.assertEqual(result.status, RESULT_ABORTED)
        self.assertEqual(verdicts, ["step.crashed"])

    def test_step_declaration_is_validated(self) -> None:
        with self.assertRaises(ValueError):
            ScriptedStep("not_a_step_id")
        with self.assertRaises(ValueError):
            ScriptedStep("check", requires=("esp",))  # forward dependency
        with self.assertRaises(ValueError):
            build_registry([ScriptedStep("check"), ScriptedStep("check")])


class TestContractCoherence(unittest.TestCase):
    """The four files in installer/proto must not drift apart."""

    @classmethod
    def setUpClass(cls) -> None:
        cls.messages = json.loads(
            (INSTALLER_ROOT / "proto" / "messages.schema.json").read_text(encoding="utf-8")
        )
        cls.state_schema = json.loads(
            (INSTALLER_ROOT / "proto" / "state.schema.json").read_text(encoding="utf-8")
        )
        cls.protocol_md = (INSTALLER_ROOT / "proto" / "PROTOCOL.md").read_text(encoding="utf-8")

    def test_message_schema_covers_exactly_the_declared_message_types(self) -> None:
        from proto.step_ids import BACKEND_MESSAGE_TYPES, UI_MESSAGE_TYPES

        declared = set(BACKEND_MESSAGE_TYPES) | set(UI_MESSAGE_TYPES)
        in_schema = {
            ref["$ref"].rsplit("/", 1)[-1] for ref in self.messages["oneOf"]
        }
        self.assertEqual(in_schema, declared)

    def test_step_enums_match_step_order(self) -> None:
        self.assertEqual(self.messages["$defs"]["step_id"]["enum"], list(STEP_ORDER))
        self.assertEqual(
            self.messages["$defs"]["step_list"]["properties"]["steps"]["minItems"],
            len(STEP_ORDER),
        )
        self.assertEqual(
            sorted(self.state_schema["properties"]["steps"]["properties"]), sorted(STEP_ORDER)
        )

    def test_status_ask_and_wifi_enums_match_step_ids(self) -> None:
        from proto.step_ids import (
            ASK_KINDS,
            DATA_GIB_TIERS,
            LOG_LEVELS,
            PAYLOAD_SOURCES,
            REBOOT_TARGETS,
            STEP_STATUSES,
            WIFI_SECURITIES,
        )

        defs = self.messages["$defs"]
        self.assertEqual(defs["step_status_value"]["enum"], list(STEP_STATUSES))
        self.assertEqual(defs["ask"]["properties"]["kind"]["enum"], list(ASK_KINDS))
        self.assertEqual(defs["log"]["properties"]["level"]["enum"], list(LOG_LEVELS))
        self.assertEqual(
            defs["done"]["properties"]["reboot_target"]["enum"], list(REBOOT_TARGETS)
        )
        self.assertEqual(defs["wifi_security"]["enum"], list(WIFI_SECURITIES))
        self.assertEqual(
            defs["config"]["properties"]["data_gib"]["enum"], list(DATA_GIB_TIERS)
        )
        self.assertEqual(
            defs["config"]["properties"]["payload_source"]["enum"], list(PAYLOAD_SOURCES)
        )

    def test_versions_and_paths_are_consistent(self) -> None:
        from proto.step_ids import ESP_STATE_RELPATH, PROTO_VERSION, TMP_STATE_PATH

        self.assertEqual(self.state_schema["properties"]["version"]["const"], STATE_VERSION)
        self.assertEqual(
            self.messages["$defs"]["hello"]["properties"]["proto"]["minimum"], 1
        )
        self.assertIn(f"当前 **{PROTO_VERSION}**", self.protocol_md)
        self.assertIn(ESP_STATE_RELPATH, self.protocol_md)
        self.assertIn(TMP_STATE_PATH, self.protocol_md)

    def test_progress_fields_match_ota_local_build_emit_progress(self) -> None:
        """First-install and OTA must share one progress renderer."""
        emit = (REPO_ROOT / "scripts" / "ota_local_build.py").read_text(encoding="utf-8")
        ota_fields = {"stage", "message", "fraction", "bytesDone", "bytesTotal"}
        for field in ota_fields:
            self.assertIn(f'"{field}"', emit, f"{field} vanished from emit_progress()")
        proto_fields = set(self.messages["$defs"]["progress"]["properties"]) - {"type"}
        self.assertEqual(proto_fields, ota_fields | {"step"})


if __name__ == "__main__":
    unittest.main()
