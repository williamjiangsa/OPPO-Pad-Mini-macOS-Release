# BASELINE — 阶段 0 · S0-1 基线封存

七个上游 Fork（均在 `GuangYiDing/*` 下以 `opd2515` 分支维护）的当前锁定版本，照抄自 `scripts/setup_build.sh` 的 `*_COMMIT` 变量与 `pins/`；未做任何推断。

## 上游 Fork 锁定表

| 上游 Fork | 锁定分支 | 锁定 commit | 数据来源 |
|---|---|---|---|
| UniXNU | `opd2515` | `15ed6ae` | `scripts/setup_build.sh`：`UNIXNU_BRANCH="opd2515"`、`UNIXNU_COMMIT="15ed6ae"`（:19-20） |
| DarwinBoot | `opd2515` | 无独立 `*_COMMIT` 锁 | `scripts/setup_build.sh:4-6`、`docs/BUILD_FROM_SOURCE.md:75`：作为 UniXNU 子模块直接指向 `GuangYiDing/DarwinBoot` 的 `opd2515` 分支 |
| RamBlock | `opd2515` | 无独立 `*_COMMIT` 锁 | 同上：UniXNU 子模块指向 `GuangYiDing/RamBlock` 的 `opd2515` 分支 |
| ArmSmmu4K | `opd2515` | 无独立 `*_COMMIT` 锁 | 同上：UniXNU 子模块指向 `GuangYiDing/ArmSmmu4K` 的 `opd2515` 分支 |
| XnuPrelink | `opd2515` | 无独立 `*_COMMIT` 锁 | 同上：UniXNU 子模块指向 `GuangYiDing/XnuPrelink` 的 `opd2515` 分支 |
| AdrenoMetal | `opd2515` | 无独立 `*_COMMIT` 锁 | 同上：UniXNU 子模块指向 `GuangYiDing/AdrenoMetal` 的 `opd2515` 分支（`setup_build.sh:32` 注明 patch 已并入 fork 子模块） |
| gbl_root_canoe | `opd2515` | `121a168` | `scripts/setup_build.sh`：`GBL_BRANCH="opd2515"`、`GBL_COMMIT="121a168"`（:23-24） |

> **备注（DEV-01）**：2026-12-24 DEV-01：吸收 pipe2 修复，对齐 origin/main c968677——`scripts/setup_build.sh` 的 `UNIXNU_COMMIT` 由 `3af1880` 提升至 `15ed6ae`（修复 macOS 27.3 `pipe2` syscall ABI，OPPO #100）。

> 说明（2026-12-24 终检更新）：`pins/` 现含两份锁文件 —— `apple.lock.toml`（Apple macOS 26C5035r IPSW 单点锁定，与上述七个 Fork 无关）与 **`unixnu.lock.toml`**（SEC-03 建议新增，封存 UniXNU `15ed6ae`、其子模块 `AppleKeyStoreState 309cf58`、`AdrenoMetal c8365c7`、`gbl_root_canoe 121a168`）。
> ⚠️ `unixnu.lock.toml` 目前**只是记录，尚未接入任何验证脚本**（`apple_pins.py --verify-pins` 只校验 `apple.lock.toml` 的 19 个字段）。余下子模块仍由 UniXNU fork 的子模块指针承载，无逐 commit 锁。接线任务见 `docs/porting/PHASE2-FINAL-CHECK.md` 遗留清单。

## 封存记录

| 项目 | 值 |
|---|---|
| 固件版本（实机回归基线，`_a` 槽位） | ColorOS `16.0.8.310(CN01)` |
| 基线提交 | `3bf3e4c` |
| 基线标签 | `phase1-baseline`（轻量标签，当前指向 main HEAD `31a1710`） |
| 封存日期 | 2026-12-24 |