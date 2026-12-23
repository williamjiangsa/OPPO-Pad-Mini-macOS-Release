#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step registry assembly point for the nine ``STEP_ORDER`` implementations.

Wiring contract:

* each implementation subclasses :class:`backend.stepcore.Step` and lives in its
  own module in this package;
* each is listed in :data:`STEP_CLASSES` in :data:`STEP_ORDER` order;
* :func:`build_steps` instantiates them and :func:`missing_steps` tells
  ``installerd`` which ids have no implementation, so an incomplete ramdisk
  fails loudly with ``step.missing`` instead of silently skipping work.

Standard library only (Python 3.11).
"""
from __future__ import annotations

from typing import Sequence

from proto.step_ids import STEP_ORDER
from backend.stepcore import Step, build_registry
from backend.steps.boot import BootStep
from backend.steps.check import CheckStep
from backend.steps.esp import EspStep
from backend.steps.firmware import FirmwareStep
from backend.steps.gpt import GptStep
from backend.steps.payload import PayloadStep
from backend.steps.probe import ProbeStep
from backend.steps.selfimage import SelfImageStep
from backend.steps.shngroot import ShngrootStep

#: Step classes to instantiate, in :data:`STEP_ORDER` order.
STEP_CLASSES: tuple[type[Step], ...] = (
    CheckStep,
    ProbeStep,
    GptStep,
    EspStep,
    ShngrootStep,
    FirmwareStep,
    PayloadStep,
    SelfImageStep,
    BootStep,
)

__all__ = ["STEP_CLASSES", "build_steps", "build_step_registry", "missing_steps"]


def build_steps() -> tuple[Step, ...]:
    """Instantiate every registered step class."""
    return tuple(cls() for cls in STEP_CLASSES)


def build_step_registry() -> dict[str, Step]:
    """Return the ``{step id: Step}`` mapping consumed by ``run_pipeline()``."""
    return build_registry(build_steps())


def missing_steps(order: Sequence[str] = STEP_ORDER) -> tuple[str, ...]:
    """Step ids in *order* that currently have no implementation."""
    registry = build_step_registry()
    return tuple(name for name in order if name not in registry)
