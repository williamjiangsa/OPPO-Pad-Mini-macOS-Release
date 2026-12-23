#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Step registry assembly point -- **implementations land in the next batch**.

This module deliberately contains no step logic.  It only declares the wiring
contract that the nine ``STEP_ORDER`` implementations will plug into:

* each implementation subclasses :class:`backend.stepcore.Step`;
* each is appended to :data:`STEP_CLASSES` in :data:`STEP_ORDER` order;
* :func:`build_steps` instantiates them and :func:`missing_steps` tells
  ``installerd`` which ids still have no implementation, so an incomplete
  ramdisk fails loudly with ``step.missing`` instead of silently skipping work.

Standard library only (Python 3.11).
"""
from __future__ import annotations

from typing import Sequence

from proto.step_ids import STEP_ORDER
from backend.stepcore import Step, build_registry

#: Step classes to instantiate, in :data:`STEP_ORDER` order.
#: Empty for now: ``check`` / ``probe`` / ``gpt`` / ``esp`` / ``shngroot`` /
#: ``firmware`` / ``payload`` / ``selfimage`` / ``boot`` arrive in the next
#: batch, each as its own module in this package.
STEP_CLASSES: tuple[type[Step], ...] = ()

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
