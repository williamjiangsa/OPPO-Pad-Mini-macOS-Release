# GPU-03 交付报告：退出回收（T7.1 own/leak）

> 阶段 2 GPU 线第三项。落点本仓内核 `Opd2515AgxAccelerator`（GPU-PREP：用户态 purge 在 AdrenoMetal；本任务要求内核 clientClose 侧归还缓存 BO）。  
> 日期：2026-12-24。真机 A/B：**BLOCKED**（待阶段 1）。无新 xnu 0050（sysctl 走已有 `kern.opd2515.*` IOKit 节点，同 GPU-06）。  
> **PWR-05**：工作区已干净，内容在面板提交 `553a629`（「指挥部工人 D 的改动」）；HEAD 已是与 A 的 merge，无法按任务书标题改写该提交。

## 1. 根因（现状为什么漏）

关闭路径：`clientClose` → `shut()` → `unmapAll(true)`。

| 位置 | 现状 | 后果 |
|---|---|---|
| `Opd2515AgxAccelerator.cpp` `clientClose`（`AGXDeviceUserClient::clientClose`） | 调 `shut()`，二次 close 返 `NotOpen` | 进程退出 / `free()` 无 close 也会 `shut()` |
| `shut()` | `unmapAll` 后只把 `handle≠0 && memory≠NULL` 的槽 `releaseBo` | hang 泄漏路径把 `memory=NULL`，这些页**不会**进 `releaseBo` |
| `unmapAll` 原 `:2209-2211` | `last_` fence 最多等 **2 s** | 退出时 GPU 仍忙（Turnip/Metal **缓存 BO 从未 BoFree**）→ 超时 |
| `unmapAll` 原 `:2241-2258` | `!idle`：**故意泄漏**（`memory=NULL`，`agx_leak_bytes/bos +=`，`count_=0`） | T7.1：`own_total` 因客户端摘链而掉，**`leak=` 永久上升**，页仍 wired |
| GPU-06 `:2213-2216` | hang + recovery on：**提前 return**，不设 `stopped_` | `shut()` 仍把 `memory≠NULL` 送进 `releaseBo` → **释放在用资源**（与 GPU-06 红线冲突） |

FEATURE-GAP-MATRIX T7：内核 `mBoAlloc` 无池；泄漏来自**用户态缓存 + 内核在 fence 超时后选择 leak 而不是等待/转移**。T7.1 dump 的 `own`/`leak` 是验收标尺。

一加 0031 的用户态 trim 不在本仓（AdrenoMetal/Mesa）；本包只修内核最后机会：连接关闭时同步归还或 defer 到 fence，**绝不**把在用 BO `complete()`。

## 2. 修改内容

只动 `docs/porting/GPU-03-REPORT.md` 与 `board/`。未改 `tests/`、`scripts/`（新 host test **不登记** Gate C，留给下一单）。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515AgxExitReclaimProto.h` | 默认 **ON**；`exitAction`：idle 释放 / pending+on defer / off 走旧 leak / stop+recovery keep-mapped；T7.1 `applyExit`/`applyDeferDone`/`t71ExitClean`；复用 GPU-06 `mayReleaseBo` |
| `board/opd2515/package/Opd2515AgxExitReclaim.h` | C ABI |
| `Opd2515AgxAccelerator.cpp` | `unmapAll(wait, closing)` 按 action 分支；`shut()` pending 时 `agx_exit_push` 转移到内核队列，20 ms 轮询 `done(last_)` 后再 unmap+`agx_free_wired_bo`；own 在摘链前清零；alloc 失败才记 leak（仍不 `complete` 在用页） |
| `Opd2515HwMon.cpp` | `kern.opd2515.gpu_exit_reclaim`（`kRwIntRoot`，默认 1，写 0 逃生） |
| `board/opd2515/agx_exit_reclaim_host_test.cpp` | 旁路 `tests/` 的主机向量 |

**默认开，逃生（不是 Hot-Toggle）：**

```
sysctl kern.opd2515.gpu_exit_reclaim=1   # 默认；退出 defer/释放，leak 不因正常退出上升
sysctl kern.opd2515.gpu_exit_reclaim=0   # 旧行为：fence 2s 超时后 leak-on-purpose
```

dump 在原 `[agx] END ... leak=...` **下一行**加 `reclaim on= pend=MB/n freed=MB`，不改 END 字段（`parse_agx_mem` 不破）。

**与 GPU-06：** `stop()` 仍 `closing=false` → recovery hang **keep-mapped**，不 `releaseBo`。`clientClose` + reclaim on → **defer**（保映射直到 fence，再释放）。`mayReleaseNow(defer)=0`。

**故意不进本包：** AdrenoMetal `nmb_device_release_kept_memory` / Turnip 0031（跨仓）；xnu 0050；把测试登记进 `preflight_audit.py`。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `clang++ … board/opd2515/agx_exit_reclaim_host_test.cpp` | **PASS**（default ON、defer vs leak、T7.1 zero、GPU-06 no in-use） |
| `agx_recovery_host_test`（GPU-06 不回归） | **PASS** |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **77 passed, 1 skipped, 0 fail**（新测试 **未** 登记） |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED** 0 error / 13 warn |

### 真机（阶段 1）**全部 BLOCKED**

1. Safari 开关 ×20 后 `gpu agx`：`own_total` 不线性涨；`leak=` 不随每次退出增加。
2. `reclaim pend=` 在退出瞬间可非零，随后 `freed=` 上升、`pend=0`。
3. `gpu_exit_reclaim=0` 负对照：忙退出应见 `leak=` 上升（旧行为）。
4. `gpu_recovery=1` 注入 hang 时不得因 close 把在用 BO `complete`（`smmu_err==0`）。
5. 机型 OPD2515 / ColorOS **16.0.8.310(CN01)** `_a`。

## 4. 残留风险

- **真机未跑。** defer 队列在 fence 永不完成（真 hang 且 recovery off）时会一直 `pend`，直到 `gpu_exit_reclaim=0` 的下次关闭才走 leak；recovery on 依赖 GPU-06 fenceWake。
- 20 ms 轮询粒度；不是 0031 的 2000 ms 用户态老化（那是 GPU-04）。
- `dropViews` 仍绑在 UC 上；defer 路径依赖进程已死、hold 节点收 VM 别名。
- `IONewZero(AgxExitDefer)` 失败会把该批记入 **leak**（不释放在用）。

## 5. 后续

- 下一单：把 `agx_exit_reclaim_host_test.cpp` 登入 `scripts/preflight_audit.py`（本包未动 `scripts/`）。
- GPU-04 空闲老化仍走 AdrenoMetal/Turnip，不要和本内核 defer 抢同一批 BO。
- 阶段 1 用 T7.1 `own_total`/`leak` 做 E3，不得把配额当修复。
