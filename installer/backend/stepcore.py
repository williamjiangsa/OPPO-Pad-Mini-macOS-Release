#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step abstraction and the resume-capable pipeline scheduler.

Design contract (see ``installer/proto/PROTOCOL.md`` section 5.2):

* Steps execute linearly over :data:`proto.step_ids.STEP_ORDER`.
* **Before every ``run()`` the scheduler calls ``verify(ctx)`` first.**  A True
  verdict means the step's artefacts already exist on the medium and are
  self-consistent, so the step is marked ``done`` *without* running.  That one
  rule is what makes "power loss -> re-enter via ``fastboot boot
  installer.img`` -> installation continues by itself" work.
* ``verify()`` must be side-effect free and must **not** consult ``state.json``
  (the file may be missing or corrupt); it inspects the real medium.
* ``run()`` must be idempotent: re-running after a mid-way power loss must not
  leave the medium in a worse state.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import time
import traceback
from abc import ABC, abstractmethod
from dataclasses import dataclass, field
from typing import Any, Callable, Iterable, Mapping, Sequence

from proto.step_ids import (
    ERR_STEP_CRASHED,
    ERR_STEP_MAX_ATTEMPTS,
    ERR_STEP_MISSING,
    ERR_STEP_REQUIRES_UNMET,
    ERR_UI_ABORTED,
    SKIPPABLE_STEPS,
    STATUS_DONE,
    STATUS_FAILED,
    STATUS_RUNNING,
    STATUS_SKIPPED,
    STEP_ORDER,
    TERMINAL_STATUSES,
    step_index,
    step_title,
    steps_from,
)

#: Failure-policy verdicts.
ON_FAILURE_RETRY = "retry"
ON_FAILURE_SKIP = "skip"
ON_FAILURE_ABORT = "abort"

#: Pipeline outcomes.
RESULT_DONE = "done"
RESULT_FAILED = "failed"
RESULT_ABORTED = "aborted"


class StepError(Exception):
    """A step failed in a way the step itself understands.

    ``recoverable=True`` means retry/skip may be offered to the user;
    ``False`` means the pipeline must stop and the user has to change an
    external precondition (free up space, supply another boot.img, charge the
    tablet, ...).
    """

    def __init__(self, code: str, message: str, recoverable: bool = True) -> None:
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message
        self.recoverable = bool(recoverable)

    def as_dict(self) -> dict[str, Any]:
        """Serialize to the protocol's ``error`` object."""
        return {"code": self.code, "message": self.message, "recoverable": self.recoverable}

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"StepError(code={self.code!r}, recoverable={self.recoverable!r})"


class Aborted(Exception):
    """Raised when the user requested ``abort`` (or the frontend died)."""


@dataclass
class StepContext:
    """Everything a step is allowed to touch.

    Deliberately duck-typed (``Any``) so host unit tests can inject fakes
    without dragging block devices, wpa_supplicant or a real frontend in.

    :param state: :class:`backend.state.StateStore` (or a fake).
    :param ui: :class:`backend.frontend.Frontend` (or a fake); also used as the
        progress/log reporter.
    :param blockdev: :class:`backend.blockdev.BlockDevices` (or a fake).
    :param wifi: :class:`backend.wifi.WifiManager` (or a fake).
    :param runner: :class:`backend.runner.CommandRunner` (or
        :class:`backend.simulate.SimulatedRunner`) -- the single seam through
        which steps reach external tools and mounts.
    :param settings: :class:`backend.settings.InstallerSettings`.
    :param config: the user configuration (``state.json.config``).
    :param device: probed device facts (``state.json.device``).
    :param workdir: scratch directory inside the initramfs (tmpfs).
    :param esp_mount: mountpoint of p17 once ``esp`` has run, else ``None``.
    :param simulate: True when running against ``--simulate-dev`` fixtures.
    :param extras: step-to-step handoff bag; keys are owned by the steps.
    """

    state: Any = None
    ui: Any = None
    blockdev: Any = None
    wifi: Any = None
    runner: Any = None
    settings: Any = None
    config: dict[str, Any] = field(default_factory=dict)
    device: dict[str, Any] = field(default_factory=dict)
    workdir: Any = None
    esp_mount: Any = None
    simulate: bool = False
    extras: dict[str, Any] = field(default_factory=dict)
    #: Callable returning True once the user asked to abort.
    abort_requested: Callable[[], bool] = lambda: False

    def check_abort(self) -> None:
        """Raise :class:`Aborted` if the user asked to stop.

        Steps must call this between discrete operations -- never in the middle
        of a single block write (a torn write is worse than a late abort).
        """
        if self.abort_requested():
            raise Aborted("user requested abort")

    def log(self, level: str, message: str) -> None:
        if self.ui is not None:
            self.ui.log(level, message)

    def progress(
        self,
        step: str,
        stage: str,
        message: str,
        fraction: float,
        bytes_done: int = 0,
        bytes_total: int = 0,
    ) -> None:
        if self.ui is not None:
            self.ui.progress(step, stage, message, fraction, bytes_done, bytes_total)


class Step(ABC):
    """Base class for one installer step.

    Subclasses set :attr:`name` to a :data:`STEP_ORDER` id and implement
    :meth:`verify` and :meth:`run`.
    """

    #: Step id; must be a member of :data:`proto.step_ids.STEP_ORDER`.
    name: str = ""
    #: Human readable title; defaults to the shared ``STEP_TITLES`` entry.
    title: str = ""
    #: Step ids that must be ``done``/``skipped`` before this one may run.
    requires: tuple[str, ...] = ()

    def __init__(self) -> None:
        if not self.name:
            raise ValueError(f"{type(self).__name__} must define a step name")
        if self.name not in STEP_ORDER:
            raise ValueError(f"{type(self).__name__}.name={self.name!r} is not in STEP_ORDER")
        if not self.title:
            self.title = step_title(self.name)
        for dep in self.requires:
            if dep not in STEP_ORDER:
                raise ValueError(f"{self.name}.requires references unknown step {dep!r}")
            if step_index(dep) >= step_index(self.name):
                raise ValueError(f"{self.name}.requires must only name earlier steps, got {dep!r}")

    @abstractmethod
    def verify(self, ctx: StepContext) -> bool:
        """Return True iff this step's result is already present and sound.

        Must be read-only, must not consult ``state.json``, and must be cheap
        enough to run on every boot of the installer.
        """

    @abstractmethod
    def run(self, ctx: StepContext) -> dict[str, Any]:
        """Perform the step; return a JSON-serializable detail dict.

        Raise :class:`StepError` for understood failures.  Must be idempotent
        and must never persist secrets into the returned dict.
        """

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"<Step {self.name}>"


@dataclass
class PipelineResult:
    """Outcome of :func:`run_pipeline`."""

    status: str
    failed_step: str | None = None
    error: StepError | None = None
    cause: StepError | None = None
    """The step failure behind an ``aborted`` result, if any.

    When the failure policy answers ``abort``, :attr:`status` is
    ``aborted`` and :attr:`error` is ``ui.aborted`` (the user's decision), but
    the *reason* they were asked is kept here so callers can report it.
    """
    executed: tuple[str, ...] = ()
    verified: tuple[str, ...] = ()
    skipped: tuple[str, ...] = ()

    @property
    def ok(self) -> bool:
        return self.status == RESULT_DONE


def build_registry(steps: Iterable[Step]) -> dict[str, Step]:
    """Index *steps* by name, rejecting duplicates and unknown ids."""
    registry: dict[str, Step] = {}
    for step in steps:
        if step.name in registry:
            raise ValueError(f"duplicate implementation for step {step.name!r}")
        registry[step.name] = step
    return registry


def _now() -> str:
    """UTC timestamp matching ``state.schema.json#/$defs/timestamp``.

    Local import keeps :mod:`backend.state` out of this module's import graph.
    """
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def run_pipeline(
    registry: Mapping[str, Step],
    ctx: StepContext,
    *,
    order: Sequence[str] = STEP_ORDER,
    from_step: str | None = None,
    on_failure: Callable[[Step, StepError, int], str] | None = None,
    max_attempts: int = 3,
    revalidate: bool = False,
) -> PipelineResult:
    """Execute the install pipeline with verify-first resume semantics.

    :param registry: step id -> :class:`Step`.  Every id in *order* that is
        actually going to be executed must be present, otherwise the pipeline
        fails with ``step.missing`` (non-recoverable).
    :param ctx: shared :class:`StepContext`.
    :param order: execution order, defaults to :data:`STEP_ORDER`.
    :param from_step: debug bypass -- start at this step and leave the recorded
        status of earlier steps untouched.
    :param on_failure: policy called on a recoverable failure with
        ``(step, error, attempts)``; returns ``retry`` / ``skip`` / ``abort``.
        Defaults to aborting, which is the safe choice for headless runs.
    :param max_attempts: hard cap on ``run()`` entries per step.
    :param revalidate: when True, steps already recorded as ``done`` are still
        put through ``verify()`` and re-run if it says the artefact is gone.
        Default False trusts ``state.json`` (fast path); the medium-truth path
        is the one that runs when ``state.json`` was lost or corrupted.
    """
    state = ctx.state
    reporter = ctx.ui
    executed: list[str] = []
    verified: list[str] = []
    skipped: list[str] = []

    plan = list(steps_from(from_step)) if from_step else list(order)
    if from_step:
        plan = [s for s in order if s in set(plan)]

    def _set(step_name: str, **fields: Any) -> None:
        if state is not None:
            state.set_step(step_name, **fields)

    def _status(step_name: str, status: str, error: StepError | None = None) -> None:
        if reporter is not None:
            reporter.step_status(step_name, status, error.as_dict() if error else None)

    def _fail(step_name: str, err: StepError) -> PipelineResult:
        _set(step_name, status=STATUS_FAILED, error=err.as_dict(), finished=_now())
        _status(step_name, STATUS_FAILED, err)
        return PipelineResult(
            status=RESULT_FAILED,
            failed_step=step_name,
            error=err,
            executed=tuple(executed),
            verified=tuple(verified),
            skipped=tuple(skipped),
        )

    def _aborted(
        step_name: str | None = None, cause: StepError | None = None
    ) -> PipelineResult:
        return PipelineResult(
            status=RESULT_ABORTED,
            failed_step=step_name,
            error=StepError(ERR_UI_ABORTED, "用户已中止安装", recoverable=False),
            cause=cause,
            executed=tuple(executed),
            verified=tuple(verified),
            skipped=tuple(skipped),
        )

    for name in plan:
        recorded = state.step(name) if state is not None else {}
        recorded_status = (recorded or {}).get("status")
        if recorded_status == STATUS_SKIPPED:
            skipped.append(name)
            continue
        if recorded_status == STATUS_DONE and not revalidate:
            # Trust the committed checkpoint.  When state.json was lost or
            # corrupted the status is back to pending and verify() below
            # re-derives the truth straight from the medium.
            continue

        step = registry.get(name)
        if step is None:
            return _fail(
                name,
                StepError(ERR_STEP_MISSING, f"步骤 {name} 没有注册实现", recoverable=False),
            )

        unmet = [
            dep
            for dep in step.requires
            if ((state.step(dep) or {}).get("status") if state is not None else None)
            not in TERMINAL_STATUSES
        ]
        if unmet:
            return _fail(
                name,
                StepError(
                    ERR_STEP_REQUIRES_UNMET,
                    f"步骤 {name} 的前置步骤未完成：{', '.join(unmet)}",
                    recoverable=False,
                ),
            )

        try:
            ctx.check_abort()
        except Aborted:
            return _aborted()

        attempts = int((recorded or {}).get("attempts", 0) or 0)
        while True:
            # --- verify-first: the resume mechanism ---------------------
            try:
                already_done = bool(step.verify(ctx))
            except Aborted:
                return _aborted()
            except StepError as exc:
                already_done = False
                if reporter is not None:
                    reporter.log("warn", f"{name} 预检异常（按未完成处理）：{exc.message}")
            except Exception as exc:  # noqa: BLE001 - verify must never be fatal
                already_done = False
                if reporter is not None:
                    reporter.log("warn", f"{name} 预检抛出 {type(exc).__name__}（按未完成处理）：{exc}")

            if already_done:
                _set(
                    name,
                    status=STATUS_DONE,
                    error=None,
                    finished=_now(),
                    detail={"verified": True},
                )
                _status(name, STATUS_DONE)
                verified.append(name)
                break

            if attempts >= max_attempts:
                return _fail(
                    name,
                    StepError(
                        ERR_STEP_MAX_ATTEMPTS,
                        f"步骤 {name} 重试 {attempts} 次仍未成功",
                        recoverable=False,
                    ),
                )

            attempts += 1
            _set(name, status=STATUS_RUNNING, attempts=attempts, started=_now(), error=None)
            _status(name, STATUS_RUNNING)

            try:
                detail = step.run(ctx)
            except Aborted:
                return _aborted()
            except StepError as exc:
                err = exc
            except Exception as exc:  # noqa: BLE001 - unknown crash -> recoverable once
                if reporter is not None:
                    reporter.log("debug", f"{name} 崩溃回溯：{traceback.format_exc(limit=6)}")
                err = StepError(
                    ERR_STEP_CRASHED,
                    f"步骤 {name} 抛出未预期异常 {type(exc).__name__}: {exc}",
                    recoverable=True,
                )
            else:
                _set(
                    name,
                    status=STATUS_DONE,
                    error=None,
                    finished=_now(),
                    detail=dict(detail or {}),
                )
                _status(name, STATUS_DONE)
                executed.append(name)
                break

            # --- failure handling ---------------------------------------
            _set(name, status=STATUS_FAILED, error=err.as_dict(), finished=_now())
            _status(name, STATUS_FAILED, err)
            if not err.recoverable:
                return PipelineResult(
                    status=RESULT_FAILED,
                    failed_step=name,
                    error=err,
                    executed=tuple(executed),
                    verified=tuple(verified),
                    skipped=tuple(skipped),
                )

            verdict = on_failure(step, err, attempts) if on_failure else ON_FAILURE_ABORT
            if verdict == ON_FAILURE_RETRY:
                continue
            if verdict == ON_FAILURE_SKIP:
                if name not in SKIPPABLE_STEPS:
                    if reporter is not None:
                        reporter.log("error", f"步骤 {name} 不允许跳过（后续步骤依赖其产物）")
                    return PipelineResult(
                        status=RESULT_FAILED,
                        failed_step=name,
                        error=err,
                        executed=tuple(executed),
                        verified=tuple(verified),
                        skipped=tuple(skipped),
                    )
                _set(name, status=STATUS_SKIPPED, error=None, finished=_now())
                _status(name, STATUS_SKIPPED)
                skipped.append(name)
                break
            if verdict == ON_FAILURE_ABORT:
                return _aborted(name, err)
            raise ValueError(f"on_failure returned unknown verdict {verdict!r}")

    return PipelineResult(
        status=RESULT_DONE,
        executed=tuple(executed),
        verified=tuple(verified),
        skipped=tuple(skipped),
    )
