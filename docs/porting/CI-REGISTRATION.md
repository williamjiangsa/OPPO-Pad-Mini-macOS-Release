# E 线收尾：本轮验收测试固化进 Gate C（CI）

> 目标：把 DEV-01 / PWR-02 / GPU-06 本轮真实产出的验收测试从「本机一次性跑」升级为「CI 每次 PR 必跑」，消除 `pr-hygiene: allow` 有意的孤儿登记，并按 AGENTS.md 第 4 条（真·同源主机单测）锁死预期向量来源。
>
> 本文件仅记录 CI 登记动作与验证结果，**不新增任何业务代码**。

## 前置：UNIXNU_COMMIT 钉扎确认

- `scripts/setup_build.sh:20` 现为 `UNIXNU_COMMIT="15ed6ae"`（DEV-01 已把 `3af1880 → 15ed6ae`，见本仓 commit `bad6376`）。
- 本轮无需再次修正；`tests/test_pipe2_abi.py` 已把 `scripts/setup_build.sh` 纳入 watched 依赖，钉扎回退会被 CI 立即发现。

## ① `test_pipe2_abi.py` 登记进 Gate C + 移除孤儿标记

- 在 `scripts/preflight_audit.py` Python 注册区新增块（`tg_test` 之后）：
  ```python
  pipe2_test = ROOT / "tests/test_pipe2_abi.py"
  if run_portable and pipe2_test.is_file():
      jobs.append(lambda: _run_workspace_unittest(
          "test_pipe2_abi", pipe2_test, [ROOT / "scripts/setup_build.sh"]))
  ```
- 删除 `tests/test_pipe2_abi.py` 第 4–5 行的 `# pr-hygiene: allow ...` 注释，改为登记说明。
- 依据：`check_pr_hygiene.py::_check_registered_host_test` 在 `fname in preflight_text` 时直接放行（不再需要 allow marker）；该文件本就带 `SPDX-License-Identifier`，移除 allow marker 不影响 SPDX 检查。
- 结果：CI 执行 `Ran 10 tests ... OK (skipped=1)`（唯一 skip 为可选 `capture/` 现场项）。

## ② PWR-02 AH8 向量迁入 `tests/ufs_suspend_host_test.cpp`

- 依 `docs/porting/PWR-02-REPORT.md` §4「后续应把 `/tmp/pwr02-ah8_extra` 向量迁进该文件」的明确要求，新增 6 个 AH8 套件（13/13 → **19/19**）：
  - `testAh8IdleAhitContract`：锁死 10 ms → `0x0c0a`、`ahitEncode/Decode` 往返、CAP bit23、DBR 超时阈值与 0047 同步。
  - `testAh8ValidateEncodeVectors`：`ufsAh8ValidateAndEncode` 的 Ok / BusFault(CAP·HCLKDIV 全 `0xFF`) / NoAutoh8 / Unclocked / MsRange(>1023 拒绝非饱和) / BadPtr，以及「关闭强制 AHIT=0 且不要求 AUTOH8」。
  - `testAh8WouldAcceptVectors`：`ufsAh8WouldAccept` 与 validate 交叉一致。
  - `testAh8MsForHwNeverDoubleArm`：`s2idleHold=1` 强制 0 ms（s2idle 与 connected-idle 绝不同时 arm），默认 OFF（Hot-Toggle First）。
  - `testAh8DbrBeforeTimeoutDoesNotWrite`：写前等 `UTRLDBR==0 && inflight==0 && ucrdy`，500 ms / 100 ms = 5 tick 超时则 `fail=1`、**AHIT 绝不写入**。
  - `testAh8DbrAfterWriteWarnsNotRollback`：写后 DBR 仍非 0 计 `afterWarn`、**不回滚 AHIT**（在途命令撤销更危险，§4）。
- **预期向量来源非自证**：全部由 JESD223E 5.2.6 + 0007 硅片 CAP 实测值 `kJedecCapOpd2515=0xd5c7031f` + PR #89 语义推出；`Opd2515UfsProto.h` 头内 `static_assert` 与运行时用例同源编译（同一份生产头，非抄写副本）。
- 未触碰 `tests/tfa9866_host_test.cpp`（D 占用）。

## ③ `board/opd2515/agx_recovery_host_test.cpp` 登记进 Gate C

- `scripts/preflight_audit.py` 新增常量 `AGX_RECOVERY_HOST_TEST_CPP = ROOT / "board/opd2515/agx_recovery_host_test.cpp"`，并在 `cpp_suites` 末尾追加 `("agx_recovery_host_test", AGX_RECOVERY_HOST_TEST_CPP)`。
- 无需移动文件或改 include 路径：`_run_cpp` 已带 `-I PKG_DIR`，测试的 `#include "Opd2515AgxRecoveryProto.h"` 由 `board/opd2515/package/` 解析；`_collect_local_includes` 亦以 `PKG_DIR` 为扫描根自动纳入缓存键依赖。
- `RE_HOST_TEST_FILE` 只匹配 `^tests/`，故 `board/` 下该测试不触发孤儿检查（登记纯为 CI 覆盖）。

## ④ 全量验证（本机，Apple Silicon macOS）

- Gate C（同源 ASan+UBSan）：`python3 scripts/preflight_audit.py --public --gate-c-only --no-cache`
  - `SUMMARY: 79 passed (0 cached), 1 skipped` → `ALL PRE-FLIGHT GATES PASSED (100% GREEN)`
  - 关键增量行：`ufs_suspend_host_test: ALL PASS (19/19 suites)`、`agx_recovery_host_test: PASS`、`PASS: test_pipe2_abi (Ran 10 tests in 0.004s)`
  - 唯一 SKIP 为 `kbd_rime_host_test`（缺 librime 头，环境相关，非本轮改动）。
- PR Hygiene：`python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD`
  - `PASSED (0 errors, 12 warning(s))`；孤儿登记检查在移除 allow marker 后仍通过；warnings 均为既有高风险路径/子系统广度提示，与本 CI 登记无关。

## ⑤ 改动面

| 文件 | 变更 |
| --- | --- |
| `scripts/preflight_audit.py` | +AGX 常量、+AGX cpp 元组、+pipe2 Python 块 |
| `tests/ufs_suspend_host_test.cpp` | +6 AH8 套件，13/13 → 19/19 |
| `tests/test_pipe2_abi.py` | 删除 `pr-hygiene: allow` 注释，改为登记说明 |
| `docs/porting/CI-REGISTRATION.md` | 本文件（新增） |
| `scripts/setup_build.sh` | 无改动（`15ed6ae` 已确认） |

## 边界与说明

- 全程零写盘、零真机操作；仅本地提交，不推送、不开 PR（按 E 线收尾要求）。
- 未修改任何 `board/opd2515/package/*.h` 生产头，仅新增/复用其已导出的 `constexpr`/`inline` API，满足「测试非自证」与同源编译铁律。
- 未触碰 D 占用的 `tests/tfa9866_host_test.cpp` 与 `board/opd2515/` 内 D 的 GPU 恢复源文件（仅将其测试登记进 CI）。
