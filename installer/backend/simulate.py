#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""``--simulate-dev`` backing: fake tools, fake GPT planner, fixture builder.

Purpose: run the *entire* nine-step install transaction on a CI host with no
tablet attached, exercising the real step logic, the real state machine and the
real NDJSON protocol -- only the external tools and the raw medium are faked.

Shape of a simulation directory (``--simulate-dev DIR``)::

    DIR/disk                    sparse stand-in for /dev/sda (real GPT offsets)
    DIR/userdata, DIR/super, DIR/persist, DIR/unixnu[, DIR/unixnu_esp]
                                one regular file per partition name
    DIR/fixtures/f2fs.json      {partition_bytes, blocks, block_size}
    DIR/fixtures/persist/...    what mounting `persist` read-only shows
    DIR/fixtures/vendor/...     what mounting the lpunpack'd vendor image shows
    DIR/fixtures/odm/...        ditto for odm
    DIR/fixtures/soc0/...       stands in for /sys/devices/soc0
    DIR/fixtures/power_supply/  stands in for /sys/class/power_supply
    DIR/mnt/...                 mountpoints (settings point here in simulation)
    DIR/boot.img[.fatdir/]      optional user boot.img for the `usb` path

Sparse files keep this honest *and* cheap: the stand-in disk really is
509,272,391,680 bytes with a backup GPT at LBA 124,334,075, but costs ~16 KiB.

Standard library only (Python 3.11).
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import struct
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

from backend.gptplan import GptGeometry, GptPlan
from backend.runner import CommandResult, RC_NOT_FOUND

#: 512 GB OPD2515 reference capacity (docs/FIRST_TIME_INSTALL.md:140).
SIM_DISK_BYTES = 509272391680
SIM_SECTOR = 4096
#: Stock p15 ``userdata`` start LBA (docs/FIRST_TIME_INSTALL.md:102).  On an
#: un-split device userdata runs all the way to the last usable LBA; after the
#: split it ends just below ``unixnu_start`` (the doc's post-shrink reference
#: values are 4,379,372..38,350,591 for p15 and 38,350,592..124,333,823 for p16).
SIM_USERDATA_START_LBA = 4379372
SIM_ENTRY_BLOCKS = 4
#: Last usable LBA = total - 1 (backup header) - entry blocks - 1.
SIM_USERDATA_END_LBA = SIM_DISK_BYTES // SIM_SECTOR - 2 - SIM_ENTRY_BLOCKS

#: Seven vendor firmware files the `firmware` step extracts.
SIM_VENDOR_FIRMWARE = (
    "vpu40_1v.mbn",
    "gen80900_gmu.bin",
    "gen80900_sqe.fw",
    "gen80900_zap.mbn",
)
SIM_WIFI_BDF = ("bdwlan.elf", "regdb.bin")
SIM_SOC0_FILES = (
    "machine",
    "soc_id",
    "hw_platform",
    "platform_subtype",
    "platform_subtype_id",
    "platform_version",
    "revision",
)


def _sparse(path: Path, size: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as handle:
        handle.truncate(size)


def _blob(path: Path, text: str, size: int = 0) -> None:
    """Write deterministic filler content of at least *size* bytes."""
    path.parent.mkdir(parents=True, exist_ok=True)
    data = text.encode("utf-8")
    if size and len(data) < size:
        pad = hashlib.sha256(data).digest()
        data = (data + pad * (size // len(pad) + 1))[:size]
    path.write_bytes(data)


def build_boot_img(path: Path, *, total_bytes: int, fat_tree: Mapping[str, str]) -> Path:
    """Write a Gate-D-plausible Android boot image v0 plus its FAT sidecar.

    The header is real (``ANDROID!``, ``hdr_ver=0``, ``page_size=4096``) so
    ``prepare_esp_upgrade.extract_ramdisk_bytes`` parses it for real; the FAT32
    content of the ramdisk is served from ``<path>.fatdir`` by
    :meth:`SimulatedRunner.fat_extract` instead of a real filesystem image.
    """
    page = 4096
    kernel_size = 8 * 1024 * 1024
    ramdisk_offset = page + ((kernel_size + page - 1) // page) * page
    ramdisk_size = max(page, total_bytes - ramdisk_offset - page)
    header = bytearray(page)
    header[0:8] = b"ANDROID!"
    struct.pack_into(
        "<9I",
        header,
        8,
        kernel_size,
        0x80008000,
        ramdisk_size,
        0x81000000,
        0,
        0x82000000,
        0x80000000,
        page,
        0,
    )
    _sparse(path, total_bytes)
    with path.open("r+b") as handle:
        handle.write(bytes(header))
        handle.seek(ramdisk_offset)
        handle.write(b"FAT-RAMDISK-STANDIN")
    fat_dir = Path(str(path) + ".fatdir")
    if fat_dir.is_dir():
        shutil.rmtree(fat_dir)
    for rel, content in fat_tree.items():
        target = fat_dir / rel.lstrip("/")
        target.parent.mkdir(parents=True, exist_ok=True)
        if content.startswith("@size:"):
            _blob(target, rel, int(content.split(":", 1)[1]))
        else:
            target.write_text(content, encoding="utf-8")
    return path


def default_fat_tree(kernel_args: str = "-v debug=0x8 serial=3") -> dict[str, str]:
    """The ``::/EFI`` tree a real payload boot.img carries."""
    from backend.steps.common import PAYLOAD_FILES

    tree: dict[str, str] = {
        "EFI/BOOT/BOOTAA64.EFI": "@size:65536",
        "EFI/UniXNU/UniXNU.efi": "@size:65536",
        "EFI/UniXNU/Drivers/DarwinBoot.efi": "@size:32768",
        "EFI/UniXNU/Payloads/scratch-data.img": "@size:131072",
        "EFI/UniXNU/unixnu.toml": (
            "version = 1\n\n"
            "[boot]\ntimeout = 3\ndefault = \"macos-stable\"\n\n"
            "[[driver]]\npath = \"Drivers/DarwinBoot.efi\"\nconnect = false\n\n"
            "[[entry]]\nid = \"macos-stable\"\n"
            "title = \"OPPO Pad Mini (OPD2515) - macOS 27.3 (Stable)\"\n"
            "type = \"xnu\"\npath = \"Payloads/kernel-stable.macho\"\n"
            "initrd = \"Payloads/scratch-data.img\"\n"
            f"args = \"{kernel_args}\"\n"
        ),
    }
    for name in PAYLOAD_FILES:
        tree[f"EFI/UniXNU/Payloads/{name}"] = "@size:262144"
    return tree


def build_simulation(
    root: str | os.PathLike[str],
    *,
    disk_bytes: int = SIM_DISK_BYTES,
    battery_pct: int = 88,
    model: str = "OPD2515",
    f2fs_blocks: int | None = None,
    f2fs_used_blocks: int | None = None,
    with_boot_img: bool = True,
    boot_img_bytes: int = 184 * 1024 * 1024,
    with_unixnu: bool = False,
) -> Path:
    """Materialize a simulation directory and return it.

    :param f2fs_blocks: F2FS total block count of ``userdata``.  Defaults to a
        stock filesystem spanning the whole partition, i.e. far above any plan's
        ceiling, so the happy path really does exercise a shrink.
    :param f2fs_used_blocks: blocks actually occupied by data.  The simulated
        ``f2fs-shrink shrink`` refuses when this exceeds the requested limit,
        mirroring the upstream tool's refusal to drop live data -- that refusal
        is what drives the clean-or-wipe question.
    """
    base = Path(root)
    (base / "fixtures").mkdir(parents=True, exist_ok=True)
    (base / "mnt").mkdir(parents=True, exist_ok=True)

    _sparse(base / "disk", disk_bytes)
    userdata_bytes = (SIM_USERDATA_END_LBA - SIM_USERDATA_START_LBA + 1) * SIM_SECTOR
    _sparse(base / "userdata", userdata_bytes)
    _sparse(base / "super", 8 * 1024 * 1024)
    _sparse(base / "persist", 4 * 1024 * 1024)
    _sparse(base / "boot_a", 16 * 1024 * 1024)
    if with_unixnu:
        _sparse(base / "unixnu", 328 * (1 << 30))

    blocks = f2fs_blocks if f2fs_blocks is not None else userdata_bytes // 4096
    used = f2fs_used_blocks if f2fs_used_blocks is not None else 6 * 1024 * 1024
    (base / "fixtures" / "f2fs.json").write_text(
        json.dumps(
            {
                "partition_bytes": userdata_bytes,
                "blocks": blocks,
                "used_blocks": used,
                "block_size": 4096,
            }
        )
        + "\n",
        encoding="utf-8",
    )

    power = base / "fixtures" / "power_supply" / "battery"
    power.mkdir(parents=True, exist_ok=True)
    (power / "capacity").write_text(f"{battery_pct}\n", encoding="utf-8")
    (power / "status").write_text("Charging\n", encoding="utf-8")

    soc0 = base / "fixtures" / "soc0"
    soc0.mkdir(parents=True, exist_ok=True)
    for name in SIM_SOC0_FILES:
        (soc0 / name).write_text(f"{model}-{name}\n", encoding="utf-8")
    (soc0 / "machine").write_text(f"{model}\n", encoding="utf-8")
    (base / "fixtures" / "cmdline").write_text(
        "androidboot.slot_suffix=_a androidboot.hardware=qcom\n", encoding="utf-8"
    )

    for name in SIM_VENDOR_FIRMWARE:
        _blob(base / "fixtures" / "vendor" / "firmware" / name, name, 4096)
    _blob(base / "fixtures" / "vendor" / "etc" / "sensors" / "sns_reg_config", "sns", 512)
    for name in SIM_WIFI_BDF:
        _blob(base / "fixtures" / "odm" / "etc" / "wifi" / "wcn7750" / name, name, 2048)
    _blob(base / "fixtures" / "odm" / "etc" / "sensor" / "sensor_def.conf", "sensor", 256)
    _blob(
        base / "fixtures" / "persist" / "sensors" / "registry" / "registry" / "sns.bin",
        "registry",
        1024,
    )
    efisp = base / "fixtures" / "persist" / "efisp"
    efisp.mkdir(parents=True, exist_ok=True)
    (efisp / "BOOTENTRIES").write_text("Normal Boot:ABL_normal.efi\n", encoding="utf-8")

    if with_boot_img:
        build_boot_img(base / "boot.img", total_bytes=boot_img_bytes, fat_tree=default_fat_tree())
        _sparse(base / "installer.img", 96 * (1 << 20))
        with (base / "installer.img").open("r+b") as handle:
            handle.write(b"OPD2515-INSTALLER-IMG")
    return base


class SimulatedGptPlanner:
    """Synthesize a plan without parsing a real partition table.

    The produced tables are deterministic filler, *not* valid GPTs: their only
    job is to be written at the right offsets and read back byte-for-byte, which
    is exactly what the ``gpt`` step's commit gate checks.  Real table
    arithmetic is upstream ``gpt.py``'s and is covered by its own tests.
    """

    simulated = True

    def plan(self, disk: str | Path, sector: int, total_bytes: int, data_gib: int) -> GptPlan:
        from backend.steps.common import read_at

        total_lba = total_bytes // sector
        geometry = GptGeometry(
            sector=sector, total_lba=total_lba, entry_blocks=SIM_ENTRY_BLOCKS
        )
        old_primary = read_at(disk, 0, geometry.primary_bytes)
        old_backup = read_at(disk, geometry.backup_lba * sector, geometry.backup_bytes)
        unixnu_bytes = int(data_gib) * (1 << 30)
        old_userdata_bytes = (SIM_USERDATA_END_LBA - SIM_USERDATA_START_LBA + 1) * sector
        unixnu_start = total_lba - 1 - geometry.entry_blocks - unixnu_bytes // sector
        new_userdata_bytes = (unixnu_start - SIM_USERDATA_START_LBA) * sector
        seed = f"OPD2515-SIM-GPT:{data_gib}:{total_lba}".encode("utf-8")
        new_primary = _filler(seed + b":primary", geometry.primary_bytes)
        new_backup = _filler(seed + b":backup", geometry.backup_bytes)
        return GptPlan(
            geometry=geometry,
            old_primary=old_primary,
            old_backup=old_backup,
            new_primary=new_primary,
            new_backup=new_backup,
            layout={
                "old_userdata_bytes": old_userdata_bytes,
                "new_userdata_bytes": new_userdata_bytes,
                "unixnu_bytes": unixnu_bytes,
                "unixnu_start": unixnu_start,
                "unixnu_end": unixnu_start + unixnu_bytes // sector - 1,
                "simulated": True,
            },
        )


def _filler(seed: bytes, size: int) -> bytes:
    out = bytearray()
    counter = 0
    while len(out) < size:
        out += hashlib.sha256(seed + str(counter).encode("ascii")).digest()
        counter += 1
    return bytes(out[:size])


class SimulatedRunner:
    """Stand-in for :class:`backend.runner.CommandRunner`.

    Every tool the steps shell out to is implemented here against the
    simulation directory.  An unrecognized command returns ``rc=127`` with a
    loud message instead of a silent success: a step that grows a new external
    dependency must grow a simulation for it too, or CI stops being evidence.
    """

    simulated = True

    def __init__(
        self,
        sim_dir: str | os.PathLike[str],
        *,
        log: Callable[[str, str], None] | None = None,
    ) -> None:
        self.sim_dir = Path(sim_dir)
        self.fixtures = self.sim_dir / "fixtures"
        self._log = log
        #: Every command the steps attempted, for test assertions.
        self.calls: list[tuple[str, ...]] = []
        self.mounts: dict[str, str] = {}
        #: Set by tests to make a specific tool fail: ``{"sgdisk": (1, "boom")}``.
        self.failures: dict[str, tuple[int, str]] = {}
        #: Set by tests to corrupt what the medium returns after a write.
        self.corrupt_gpt_readback = False

    # --- plumbing ----------------------------------------------------------
    def _note(self, level: str, message: str) -> None:
        if self._log is not None:
            self._log(level, message)

    def _fail_if_requested(self, tool: str, argv: Sequence[str]) -> CommandResult | None:
        spec = self.failures.get(tool)
        if spec is None:
            return None
        rc, message = spec
        return CommandResult(rc, "", message, [str(a) for a in argv])

    def run(
        self,
        argv: Sequence[str],
        *,
        timeout: float = 120.0,
        input_bytes: bytes | None = None,
        env: Mapping[str, str] | None = None,
        cwd: str | Path | None = None,
    ) -> CommandResult:
        argv = [str(a) for a in argv]
        self.calls.append(tuple(argv))
        tool = Path(argv[0]).name
        self._note("debug", f"simulate: {' '.join(argv)}")
        forced = self._fail_if_requested(tool, argv)
        if forced is not None:
            return forced
        handler = getattr(self, f"_tool_{tool.replace('.', '_').replace('-', '_')}", None)
        if handler is None:
            if tool in ("sync", "true"):
                return CommandResult(0, "", "", argv)
            if tool in ("python3", "python"):
                return self._tool_python(argv)
            return CommandResult(
                RC_NOT_FOUND,
                "",
                f"SimulatedRunner 没有 {tool} 的模拟实现（argv={' '.join(argv)}）",
                argv,
            )
        return handler(argv)

    def stream(
        self,
        argv: Sequence[str],
        on_line: Callable[[str], None],
        *,
        timeout: float | None = None,
        env: Mapping[str, str] | None = None,
    ) -> CommandResult:
        argv = [str(a) for a in argv]
        self.calls.append(tuple(argv))
        forced = self._fail_if_requested("build_shngroot.py", argv)
        if forced is not None:
            return forced
        if any("build_shngroot.py" in a for a in argv):
            return self._simulate_shngroot(argv, on_line)
        return self.run(argv, timeout=timeout or 120.0, env=env)

    def sync(self) -> None:
        self.calls.append(("sync",))

    def which(self, tool: str) -> str | None:
        name = Path(tool).name.replace(".", "_").replace("-", "_")
        return tool if hasattr(self, f"_tool_{name}") else None

    # --- mounts ------------------------------------------------------------
    def mount(
        self,
        source: str | Path,
        target: str | Path,
        fstype: str,
        options: Iterable[str] = (),
        *,
        timeout: float = 60.0,
    ) -> CommandResult:
        """Fake a mount by materializing the matching fixture tree.

        ``persist`` -> ``fixtures/persist``, ``vendor.img`` -> ``fixtures/vendor``
        and so on; an unknown source simply yields an empty directory, which
        makes the dependent step fail loudly rather than silently pass.
        """
        source = Path(source)
        target = Path(target)
        self.calls.append(("mount", "-t", fstype, str(source), str(target)))
        forced = self._fail_if_requested("mount", ("mount", str(source), str(target)))
        if forced is not None:
            return forced
        target.mkdir(parents=True, exist_ok=True)
        key = source.name
        for suffix in (".img", ".raw"):
            if key.endswith(suffix):
                key = key[: -len(suffix)]
        fixture = self.fixtures / key
        if fixture.is_dir():
            _copy_tree(fixture, target)
        self.mounts[str(target)] = str(source)
        return CommandResult(0, "", "", ("mount",))

    def umount(self, target: str | Path, *, lazy: bool = False) -> CommandResult:
        self.calls.append(("umount", str(target)))
        self.mounts.pop(str(Path(target)), None)
        return CommandResult(0, "", "", ("umount",))

    def is_mounted(self, target: str | Path) -> bool:
        return str(Path(target)) in self.mounts

    # --- FAT32 member access ------------------------------------------------
    def fat_extract(
        self, image: str | Path, members: Mapping[str, str], dst_dir: str | Path
    ) -> list[str]:
        """Copy FAT members out of ``<image>.fatdir`` (simulation sidecar)."""
        self.calls.append(("mcopy", str(image), *sorted(members)))
        sidecar = Path(str(image) + ".fatdir")
        out: list[str] = []
        dest = Path(dst_dir)
        dest.mkdir(parents=True, exist_ok=True)
        for member, local_name in members.items():
            source = sidecar / member.lstrip("/")
            if not source.is_file():
                continue
            shutil.copy2(source, dest / local_name)
            out.append(local_name)
        return out

    def fat_read_text(self, image: str | Path, member: str) -> str | None:
        self.calls.append(("mtype", str(image), member))
        source = Path(str(image) + ".fatdir") / member.lstrip("/")
        if not source.is_file():
            return None
        return source.read_text(encoding="utf-8")

    # --- individual tools ----------------------------------------------------
    def _tool_sgdisk(self, argv: Sequence[str]) -> CommandResult:
        """Honour ``--verify`` and materialize stand-ins for ``--new`` options.

        Understands both ``-x val`` and ``--long=val`` forms, pairing each
        ``--new=N:START:END`` with the ``--change-name=N:NAME`` that follows so
        the created file lands under the partition's name.
        """
        if "--verify" in argv or "-v" in argv:
            return CommandResult(0, "No problems found\n", "", argv)
        spans: dict[str, tuple[int, int]] = {}
        names: dict[str, str] = {}
        pending: list[str] = []
        index = 0
        while index < len(argv):
            arg = argv[index]
            key, value = None, None
            if arg.startswith("--") and "=" in arg:
                key, value = arg.split("=", 1)
            elif arg in ("-n", "-c", "-t", "-d") and index + 1 < len(argv):
                key, value = {"-n": "--new", "-c": "--change-name", "-t": "--typecode",
                              "-d": "--delete"}[arg], argv[index + 1]
                index += 1
            index += 1
            if key is None or value is None:
                continue
            parts = value.split(":")
            if key == "--new" and len(parts) >= 3:
                try:
                    spans[parts[0]] = (int(parts[1]), int(parts[2]))
                except ValueError:
                    spans[parts[0]] = (0, 0)
                pending.append(parts[0])
            elif key == "--change-name" and len(parts) >= 2:
                names[parts[0]] = parts[1]
            elif key == "--delete" and parts[0] in names:
                target = self.sim_dir / names[parts[0]]
                if target.exists():
                    target.unlink()
        created: list[str] = []
        for number in pending:
            name = names.get(number)
            if not name:
                continue
            start, end = spans.get(number, (0, 0))
            size = max(0, (end - start + 1)) * SIM_SECTOR
            if size <= 0:
                size = 512 * (1 << 20) if name.endswith("_esp") else 1 << 20
            target = self.sim_dir / name
            if target.exists():
                target.unlink()
            _sparse(target, size)
            created.append(f"{name}={size}")
        return CommandResult(0, f"created={','.join(created)}\n", "", argv)

    def _tool_partprobe(self, argv: Sequence[str]) -> CommandResult:
        return CommandResult(0, "", "", argv)

    def _tool_mkfs_vfat(self, argv: Sequence[str]) -> CommandResult:
        """Formatting the ESP clears whatever its mountpoint currently shows."""
        mount_point = self.sim_dir / "mnt" / "esp"
        if mount_point.is_dir():
            shutil.rmtree(mount_point)
        mount_point.mkdir(parents=True, exist_ok=True)
        self.mounts.pop(str(mount_point), None)
        return CommandResult(0, "mkfs.fat 4.2 (simulated)\n", "", argv)

    def _tool_mkfs_f2fs(self, argv: Sequence[str]) -> CommandResult:
        """A rebuilt filesystem spans the partition again but holds no data."""
        state = self._f2fs_state()
        state["blocks"] = int(state.get("partition_bytes", 0)) // 4096
        state["used_blocks"] = 65536
        self._write_f2fs_state(state)
        return CommandResult(0, "Info: format successful (simulated)\n", "", argv)

    def _tool_f2fs_shrink(self, argv: Sequence[str]) -> CommandResult:
        state = self._f2fs_state()
        mode = argv[1] if len(argv) > 1 else ""
        if mode == "probe":
            body = (
                f"partition_bytes={state['partition_bytes']}\n"
                f"blocks={state['blocks']}\n"
                f"block_size={state['block_size']}\n"
            )
            return CommandResult(0, body, "", argv)
        if mode == "shrink":
            # argv = [tool, "shrink", DEV, OLD_BYTES, OLD_BLOCKS, LIMIT_BLOCKS]
            try:
                limit_blocks = int(argv[5])
            except (IndexError, ValueError):
                return CommandResult(1, "", "shrink needs OLD_BYTES OLD_BLOCKS LIMIT_BLOCKS", argv)
            used = int(state.get("used_blocks", 0))
            if used > limit_blocks:
                return CommandResult(
                    1,
                    "",
                    f"refusing to shrink: {used} blocks in use exceed limit {limit_blocks}",
                    argv,
                )
            state["blocks"] = min(int(state["blocks"]), limit_blocks)
            self._write_f2fs_state(state)
            return CommandResult(0, f"shrunk to {state['blocks']} blocks\n", "", argv)
        return CommandResult(1, "", f"unknown f2fs-shrink mode {mode!r}", argv)

    def _tool_lpunpack(self, argv: Sequence[str]) -> CommandResult:
        out_dir = Path(argv[-1])
        out_dir.mkdir(parents=True, exist_ok=True)
        for name in ("vendor", "odm"):
            _sparse(out_dir / f"{name}.img", 1 << 20)
        return CommandResult(0, "", "", argv)

    def _tool_dmsetup(self, argv: Sequence[str]) -> CommandResult:
        return CommandResult(0, "", "", argv)

    def _tool_python(self, argv: Sequence[str]) -> CommandResult:
        script = next((a for a in argv[1:] if a.endswith(".py")), "")
        if "pack_sensors_registry.py" in script:
            out = _argv_value(argv, "--out")
            if out:
                _blob(Path(out), "sensors-registry-simulated", 2048)
            return CommandResult(0, "packed (simulated)\n", "", argv)
        return CommandResult(
            RC_NOT_FOUND, "", f"SimulatedRunner 不支持运行 {script or argv}", argv
        )

    # --- build_shngroot.py --------------------------------------------------
    def _simulate_shngroot(
        self, argv: Sequence[str], on_line: Callable[[str], None]
    ) -> CommandResult:
        """Emit plausible NDJSON and leave the expected magics on the medium."""
        target = _argv_value(argv, "--out-blockdev")
        resume = _argv_value(argv, "--resume-state")
        total = 16 * (1 << 30)
        stages = (
            ("fetch_manifest", "从 Apple 官方 CDN 获取 26C5035r IPSW 目录…", 0.05, 0),
            ("download", "下载并解密 AEA 分块…", 0.45, total // 2),
            ("write", "按最终偏移直写 unixnu…", 0.85, total),
            ("verify", "校验 6 项 SHA-256 pin…", 1.0, total),
        )
        for stage, message, fraction, done in stages:
            on_line(
                json.dumps(
                    {
                        "type": "progress",
                        "stage": stage,
                        "message": message,
                        "fraction": fraction,
                        "bytesDone": done,
                        "bytesTotal": total,
                    },
                    ensure_ascii=False,
                    sort_keys=True,
                )
            )
        if resume:
            Path(resume).parent.mkdir(parents=True, exist_ok=True)
            Path(resume).write_text(
                json.dumps({"version": 1, "total_bytes": total, "completed": True}) + "\n",
                encoding="utf-8",
            )
        if target:
            write_shngroot_magics(Path(target))
        return CommandResult(0, "", "", tuple(str(a) for a in argv))

    # --- helpers ------------------------------------------------------------
    def _f2fs_state(self) -> dict[str, Any]:
        path = self.fixtures / "f2fs.json"
        try:
            return json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {"partition_bytes": 0, "blocks": 0, "block_size": 4096}

    def _write_f2fs_state(self, state: Mapping[str, Any]) -> None:
        (self.fixtures / "f2fs.json").write_text(
            json.dumps(dict(state)) + "\n", encoding="utf-8"
        )

    def __repr__(self) -> str:  # pragma: no cover - debug aid
        return f"<SimulatedRunner {self.sim_dir}>"


def write_shngroot_magics(
    device: Path,
    *,
    root_magic: bytes = b"SHNGROOT",
    data_magic: bytes = b"SHNGDATA",
    data_offset: int = 20 * (1 << 30),
) -> None:
    """Stamp the two magics ``check_prereqs.sh`` looks for onto a stand-in.

    Offsets mirror ``installer-prereqs.json``:
    ``shngdata_magic_offset_blocks=5242880`` x ``4096`` = 20 GiB.
    """
    if not device.exists():
        _sparse(device, data_offset + (1 << 20))
    with device.open("r+b") as handle:
        handle.seek(0)
        handle.write(root_magic)
        handle.seek(data_offset)
        handle.write(data_magic)
        handle.flush()
        os.fsync(handle.fileno())


def _copy_tree(src: Path, dst: Path) -> None:
    for item in src.rglob("*"):
        rel = item.relative_to(src)
        target = dst / rel
        if item.is_dir():
            target.mkdir(parents=True, exist_ok=True)
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            if not target.exists():
                shutil.copy2(item, target)


def _argv_value(argv: Sequence[str], flag: str) -> str | None:
    for index, arg in enumerate(argv):
        if arg == flag and index + 1 < len(argv):
            return str(argv[index + 1])
        if arg.startswith(flag + "="):
            return arg.split("=", 1)[1]
    return None


def simulation_settings_overrides(sim_dir: str | os.PathLike[str]) -> dict[str, Any]:
    """Settings that redirect every absolute path into the simulation tree."""
    base = Path(sim_dir)
    return {
        "esp_mount": str(base / "mnt" / "esp"),
        "persist_mount": str(base / "mnt" / "persist"),
        "vendor_mount": str(base / "mnt" / "vendor_ro"),
        "odm_mount": str(base / "mnt" / "odm_ro"),
        "power_supply_root": str(base / "fixtures" / "power_supply"),
        "soc0_root": str(base / "fixtures" / "soc0"),
        "cmdline_path": str(base / "fixtures" / "cmdline"),
        "device_tree_model": str(base / "fixtures" / "soc0" / "machine"),
        "firmware_dirs": (
            str(base / "mnt" / "vendor_ro" / "firmware"),
            str(base / "mnt" / "vendor_ro" / "firmware_mnt" / "image"),
        ),
    }
