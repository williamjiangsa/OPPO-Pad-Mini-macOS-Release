#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build (and optionally install) opd-lpmd, the root LaunchDaemon that mirrors
# macOS Low Power Mode into kern.opd2515.lpm.
#
# Usage:
#   bash userland/opd-lpmd/build_and_install.sh
#   sudo bash userland/opd-lpmd/build_and_install.sh --install
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/out/opd-lpmd}"
INSTALL=0
for arg in "$@"; do
    case "$arg" in
        --install) INSTALL=1 ;;
        *) echo "Unknown argument: $arg" >&2; exit 2 ;;
    esac
done

unset SDKROOT
if [ -d "/Applications/Xcode.app/Contents/Developer" ]; then
    export DEVELOPER_DIR="/Applications/Xcode.app/Contents/Developer"
fi
SDK="$(xcrun --sdk macosx --show-sdk-path)"

mkdir -p "$OUT_DIR"
clang++ -arch arm64 -mmacosx-version-min=26.0 -isysroot "$SDK" \
    -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror \
    -I"$REPO_ROOT/board/opd2515/package" \
    "$SCRIPT_DIR/opd-lpmd.mm" \
    -framework Foundation \
    -o "$OUT_DIR/opd-lpmd"
echo "Built $OUT_DIR/opd-lpmd"

if [ "$INSTALL" -eq 1 ]; then
    install -o root -g wheel -m 0755 "$OUT_DIR/opd-lpmd" /usr/local/libexec/opd-lpmd
    install -o root -g wheel -m 0644 "$SCRIPT_DIR/org.unixnu.opd-lpmd.plist" \
        /Library/LaunchDaemons/org.unixnu.opd-lpmd.plist
    launchctl bootout system/org.unixnu.opd-lpmd 2>/dev/null || true
    launchctl bootstrap system /Library/LaunchDaemons/org.unixnu.opd-lpmd.plist
    echo "Installed org.unixnu.opd-lpmd"
fi
