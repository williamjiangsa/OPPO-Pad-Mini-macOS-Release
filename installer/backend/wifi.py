#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""wpa_supplicant / wpa_cli / udhcpc subprocess wrappers for the initramfs.

The installer has no NetworkManager and no Python networking packages: the only
tools in the ramdisk are BusyBox ``udhcpc`` plus upstream ``wpa_supplicant`` and
``wpa_cli``.  This module keeps all of the string parsing in one place so the
steps only deal with normalized dicts.

Security contract: the PSK is passed to ``wpa_cli set_network`` and nowhere
else.  It is never logged, never returned, and never written to ``state.json``
(``installer/proto/PROTOCOL.md`` sections 3.4 / 6).

Standard library only (Python 3.11).
"""
from __future__ import annotations

import subprocess
import time
from typing import Any, Callable, Mapping, Sequence

from proto.step_ids import ERR_WIFI_DHCP_FAILED, ERR_WIFI_JOIN_FAILED, ERR_WIFI_SCAN_FAILED
from backend.stepcore import StepError

#: Default interface name exposed by the vendor WCN7750 driver on this SoC.
DEFAULT_IFACE = "wlan0"

#: Default control socket directory used when this module starts supplicant.
DEFAULT_CTRL_DIR = "/var/run/wpa_supplicant"

#: wpa_states that mean "associated and keyed".
_CONNECTED_STATES = frozenset({"COMPLETED"})

#: Canned scan results for ``simulate=True`` (CI without a radio).
_SIMULATED_NETWORKS = (
    {"ssid": "OPD2515-Installer-Test", "rssi": -42, "sec": "wpa2-psk"},
    {"ssid": "OPD2515-Open-Test", "rssi": -71, "sec": "open"},
)


class CommandResult:
    """Minimal result object so tests can inject a fake runner."""

    def __init__(self, returncode: int, stdout: str = "", stderr: str = "") -> None:
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr

    @property
    def ok(self) -> bool:
        return self.returncode == 0


def _default_runner(argv: Sequence[str], timeout: float) -> CommandResult:
    try:
        proc = subprocess.run(  # noqa: S603 - fixed argv, no shell
            list(argv),
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
    except FileNotFoundError as exc:
        return CommandResult(127, "", f"{exc}")
    except subprocess.TimeoutExpired:
        return CommandResult(124, "", f"timeout after {timeout}s: {' '.join(argv)}")
    return CommandResult(proc.returncode, proc.stdout or "", proc.stderr or "")


def classify_security(flags: str) -> str:
    """Map a ``wpa_cli scan_results`` flags column to the protocol enum.

    Returns one of ``open`` / ``wep`` / ``wpa-psk`` / ``wpa2-psk`` /
    ``wpa3-sae`` / ``enterprise`` / ``unknown``.
    """
    upper = (flags or "").upper()
    if "SAE" in upper or "WPA3" in upper:
        return "wpa3-sae"
    if "EAP" in upper:
        return "enterprise"
    if "RSN" in upper or "WPA2" in upper:
        return "wpa2-psk"
    if "WPA" in upper:
        return "wpa-psk"
    if "WEP" in upper:
        return "wep"
    if upper.strip("[]") == "" or "ESS" in upper:
        return "open"
    return "unknown"


def parse_scan_results(text: str) -> list[dict[str, Any]]:
    """Parse ``wpa_cli scan_results`` output.

    Columns are tab separated: ``bssid / frequency / signal level / flags /
    ssid``.  Hidden (empty) SSIDs are dropped, duplicates are collapsed keeping
    the strongest signal, and the result is sorted by RSSI descending so the UI
    can render it verbatim.
    """
    best: dict[str, dict[str, Any]] = {}
    for line in text.splitlines():
        if not line.strip() or line.lower().startswith("bssid"):
            continue
        cols = line.split("\t")
        if len(cols) < 5:
            continue
        ssid = cols[4].strip()
        if not ssid:
            continue
        try:
            rssi = int(float(cols[2].strip()))
        except ValueError:
            continue
        entry = {"ssid": ssid, "rssi": rssi, "sec": classify_security(cols[3])}
        previous = best.get(ssid)
        if previous is None or rssi > previous["rssi"]:
            best[ssid] = entry
    return sorted(best.values(), key=lambda n: (-n["rssi"], n["ssid"]))


def parse_status(text: str) -> dict[str, str]:
    """Parse ``wpa_cli status`` ``key=value`` output."""
    out: dict[str, str] = {}
    for line in text.splitlines():
        if "=" in line:
            key, _, value = line.partition("=")
            out[key.strip()] = value.strip()
    return out


class WifiManager:
    """Thin, testable wrapper over the ramdisk's WiFi tooling.

    :param iface: wireless interface name.
    :param runner: ``(argv, timeout) -> CommandResult``; injected in tests.
    :param simulate: return canned data instead of touching the radio (CI).
    :param log: optional ``(level, message)`` sink.
    """

    def __init__(
        self,
        iface: str = DEFAULT_IFACE,
        *,
        runner: Callable[[Sequence[str], float], CommandResult] | None = None,
        simulate: bool = False,
        log: Callable[[str, str], None] | None = None,
    ) -> None:
        self.iface = iface
        self._run = runner or _default_runner
        self.simulate = simulate
        self._log = log
        self._supplicant: subprocess.Popen[bytes] | None = None

    # --- helpers -----------------------------------------------------------
    def _note(self, level: str, message: str) -> None:
        if self._log is not None:
            self._log(level, message)

    def wpa_cli(self, *args: str, timeout: float = 10.0) -> CommandResult:
        """Run ``wpa_cli -i <iface> <args...>``."""
        return self._run(["wpa_cli", "-i", self.iface, *args], timeout)

    # --- lifecycle ----------------------------------------------------------
    def start_supplicant(
        self,
        conf_path: str = "/tmp/wpa_supplicant.conf",
        *,
        driver: str = "nl80211",
        ctrl_dir: str = DEFAULT_CTRL_DIR,
        wait_s: float = 10.0,
    ) -> bool:
        """Launch ``wpa_supplicant`` in the background and wait for its socket.

        Returns True when ``wpa_cli status`` starts answering.  Safe to call
        repeatedly: if the control interface already answers, nothing is
        started.
        """
        if self.simulate:
            return True
        if self.wpa_cli("status", timeout=3.0).ok:
            return True
        try:
            with open(conf_path, "w", encoding="utf-8") as handle:
                handle.write(f"ctrl_interface={ctrl_dir}\nupdate_config=1\n")
        except OSError as exc:
            raise StepError(
                ERR_WIFI_SCAN_FAILED, f"写入 {conf_path} 失败: {exc}", recoverable=True
            ) from exc
        try:
            self._supplicant = subprocess.Popen(  # noqa: S603 - fixed argv, no shell
                ["wpa_supplicant", "-B", "-i", self.iface, "-D", driver, "-c", conf_path],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except (OSError, ValueError) as exc:
            raise StepError(
                ERR_WIFI_SCAN_FAILED, f"启动 wpa_supplicant 失败: {exc}", recoverable=True
            ) from exc
        deadline = time.monotonic() + wait_s
        while time.monotonic() < deadline:
            if self.wpa_cli("status", timeout=3.0).ok:
                return True
            time.sleep(0.5)
        self._note("warn", "wpa_supplicant 控制接口在超时内未就绪")
        return False

    # --- operations ---------------------------------------------------------
    def scan(self, *, settle_s: float = 3.0, retries: int = 2) -> list[dict[str, Any]]:
        """Trigger a scan and return normalized networks.

        :raises StepError: ``wifi.scan_failed`` when the control interface is
            unusable (recoverable: the UI offers a re-scan button).
        """
        if self.simulate:
            return [dict(n) for n in _SIMULATED_NETWORKS]
        last_error = ""
        for attempt in range(max(1, retries)):
            result = self.wpa_cli("scan")
            if not result.ok and "FAIL-BUSY" not in result.stdout:
                last_error = (result.stderr or result.stdout).strip()
                time.sleep(1.0)
                continue
            time.sleep(settle_s)
            listing = self.wpa_cli("scan_results", timeout=15.0)
            if not listing.ok:
                last_error = (listing.stderr or listing.stdout).strip()
                continue
            networks = parse_scan_results(listing.stdout)
            if networks or attempt + 1 >= max(1, retries):
                return networks
        raise StepError(
            ERR_WIFI_SCAN_FAILED,
            f"WiFi 扫描失败: {last_error or 'wpa_cli 无可用输出'}",
            recoverable=True,
        )

    def join(
        self,
        ssid: str,
        psk: str,
        *,
        connect_timeout_s: float = 30.0,
        dhcp: bool = True,
    ) -> dict[str, Any]:
        """Associate with *ssid* and (optionally) obtain a DHCP lease.

        An empty *psk* selects ``key_mgmt=NONE`` (open network).  The PSK value
        itself is never logged.

        :returns: ``status()`` of the connected interface.
        :raises StepError: ``wifi.join_failed`` / ``wifi.dhcp_failed``.
        """
        if self.simulate:
            return {"wpa_state": "COMPLETED", "ssid": ssid, "ip_address": "10.0.2.15"}

        add = self.wpa_cli("add_network")
        net_id = (add.stdout or "").strip().splitlines()[-1].strip() if add.ok else ""
        if not net_id.isdigit():
            raise StepError(
                ERR_WIFI_JOIN_FAILED,
                f"wpa_cli add_network 失败: {(add.stderr or add.stdout).strip() or '无输出'}",
                recoverable=True,
            )

        commands = [("set_network", net_id, "ssid", _quote(ssid))]
        if psk:
            commands.append(("set_network", net_id, "psk", _quote(psk)))
        else:
            commands.append(("set_network", net_id, "key_mgmt", "NONE"))
        for command in commands:
            result = self.wpa_cli(*command)
            if not result.ok or "FAIL" in result.stdout.upper():
                # Never echo the argv: it may hold the PSK.
                self.wpa_cli("remove_network", net_id)
                raise StepError(
                    ERR_WIFI_JOIN_FAILED,
                    f"配置网络参数 {command[2]} 失败",
                    recoverable=True,
                )

        if not self.wpa_cli("select_network", net_id).ok:
            raise StepError(ERR_WIFI_JOIN_FAILED, "wpa_cli select_network 失败", recoverable=True)

        deadline = time.monotonic() + connect_timeout_s
        state: dict[str, str] = {}
        while time.monotonic() < deadline:
            state = self.status()
            if state.get("wpa_state") in _CONNECTED_STATES:
                break
            time.sleep(1.0)
        else:
            raise StepError(
                ERR_WIFI_JOIN_FAILED,
                f"连接 {ssid} 超时（最后状态 {state.get('wpa_state', 'UNKNOWN')}）",
                recoverable=True,
            )

        self.wpa_cli("save_config")
        if dhcp:
            lease = self.dhcp()
            state.update(lease)
        return state

    def dhcp(self, *, timeout_s: float = 30.0) -> dict[str, Any]:
        """Run BusyBox ``udhcpc`` once and return the resulting address info.

        :raises StepError: ``wifi.dhcp_failed`` when no address was obtained.
        """
        if self.simulate:
            return {"ip_address": "10.0.2.15"}
        result = self._run(
            ["udhcpc", "-i", self.iface, "-n", "-q", "-f", "-t", "5", "-T", "3"], timeout_s
        )
        if not result.ok:
            raise StepError(
                ERR_WIFI_DHCP_FAILED,
                f"udhcpc 未取得地址: {(result.stderr or result.stdout).strip() or 'rc=' + str(result.returncode)}",
                recoverable=True,
            )
        state = self.status()
        if not state.get("ip_address"):
            raise StepError(
                ERR_WIFI_DHCP_FAILED, "udhcpc 返回成功但接口仍无 IP 地址", recoverable=True
            )
        return {"ip_address": state["ip_address"]}

    def status(self) -> dict[str, str]:
        """Return the parsed ``wpa_cli status`` map (empty when unavailable)."""
        if self.simulate:
            return {"wpa_state": "COMPLETED", "ip_address": "10.0.2.15"}
        result = self.wpa_cli("status")
        return parse_status(result.stdout) if result.ok else {}

    def is_connected(self) -> bool:
        """True iff associated *and* holding an IP address."""
        state = self.status()
        return state.get("wpa_state") in _CONNECTED_STATES and bool(state.get("ip_address"))

    def current_ssid(self) -> str | None:
        """SSID of the current association, if any."""
        return self.status().get("ssid") or None

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"<WifiManager iface={self.iface} simulate={self.simulate}>"


def _quote(value: str) -> str:
    """Quote a value for ``wpa_cli set_network`` (it wants literal quotes)."""
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    return f'"{escaped}"'


def networks_for_ui(networks: Sequence[Mapping[str, Any]]) -> list[dict[str, Any]]:
    """Project scan results onto exactly the three protocol fields."""
    return [
        {"ssid": n["ssid"], "rssi": int(n["rssi"]), "sec": n.get("sec", "unknown")}
        for n in networks
    ]
