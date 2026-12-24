#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Disable system/com.apple.mobileactivationd for OPPO Pad Mini (OPD2515) macOS.
#
# Motivation (FEATURE-GAP-MATRIX T3 step 1): kernel deny-exec was narrowed to unblock
# cryptexd but must keep mobileactivationd from respawning; otherwise launchd retries
# spawn about every 10s and App Store UI can hover/jank.
#
# New installs: work/UniXNU data seed writes /var/db/com.apple.xpc.launchd/disabled.plist.
# This script is for upgraded tablets that already have SHNGDATA — run once as root after upgrade.
#
# Usage:
#   sudo bash disable-mobileactivationd.sh

set -euo pipefail

LABEL="com.apple.mobileactivationd"
DOMAIN="system/${LABEL}"

if [ "$(id -u)" -ne 0 ]; then
    echo "ERROR: must run as root (e.g. sudo bash disable-mobileactivationd.sh)." >&2
    exit 1
fi

if launchctl print-disabled system 2>/dev/null | grep -qF "\"${LABEL}\" => disabled"; then
    echo "==> ${DOMAIN} is already disabled; nothing to do."
    exit 0
fi

echo "==> Disabling ${DOMAIN}..."
launchctl disable "${DOMAIN}"

if launchctl print-disabled system 2>/dev/null | grep -qF "\"${LABEL}\" => disabled"; then
    echo "SUCCESS: ${DOMAIN} disabled."
    echo "Suggest rebooting once so launchd stops respawn retries on a clean slate."
else
    echo "WARNING: disable was issued but print-disabled does not show ${LABEL} yet." >&2
    echo "Suggest reboot, then re-check: launchctl print-disabled system | grep ${LABEL}" >&2
    exit 1
fi