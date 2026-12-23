# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""OPD2515 installer backend (runs inside installer.img's initramfs).

Python 3.11 standard library only -- no third-party packages exist in the
initramfs.  Importing this package puts the installer root on ``sys.path`` so
that the shared contract package :mod:`proto` resolves regardless of whether
the tree is used as ``installer/`` on ``sys.path`` or as a sibling of it.
"""
from __future__ import annotations

import sys
from pathlib import Path

_INSTALLER_ROOT = str(Path(__file__).resolve().parent.parent)
if _INSTALLER_ROOT not in sys.path:
    sys.path.insert(0, _INSTALLER_ROOT)
