# GPU: BO 尺寸直方图遥测（V6 取证依赖）

> 阶段 2 GPU-01 / 阶段 1 **V6** 内核侧仪器。补 #85 均值 1.53–1.54 MiB/BO 无法区分「集中在 1.5 档」与「1.0/2.0 双峰」。  
> 日期：2026-12-24。真机 V6：**BLOCKED**（待阶段 1）。  
> 补丁文本来源：B `docs/porting/TELEMETRY-FIX-REPORT.md` **附录 A**（只读，未改该文件）。本仓 `git apply` 因 `usbconDump` 行号已相对 `3e02614` 漂移，按附录语义手工落码。

## 1. 根因 / 缺口

现有 `[agx] name(pid): … bos= own=MB largest=KB` 只有总量与最大块。GPU-01 §6.4：均值 **1.53–1.54 MiB/BO** 对 H-A（几乎全是 1.50 档）与 H-B（一半 1.00、一半 2.00）给出同一均值。Turnip `darwin_size_class()` 在 1–2 MiB 的网格是 **1.00 / 1.25 / 1.50 / 1.75 / 2.00 MiB**；一加 5 档（`<1 / 1–16 / 16–64 / ≥64 / imports`）会把这五档压进同一桶。

算术（GPU-01-RCA §6.2）：`1.50 MiB = 1536 KiB = 1,572,864 B`，吸收请求 `(1.25, 1.50] MiB`。

## 2. 修改内容

只动 `GPU-BO-HISTO-REPORT.md`、`board/`、`scripts/preflight_audit.py`。未改 `tests/`、未改 B 的 TELEMETRY 报告。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515AgxBoHist.h` | `agx_hist_bucket` / `agx_hist_add`；比较链、无 rodata 表 |
| `Opd2515AgxAccelerator.cpp` `usbconDump` | 持 `lock_` 时按 `b->bytes` 入桶；原 `[agx]` 行形状不变；下一行 hist |
| `board/opd2515/agx_bo_hist_host_test.cpp` | 闭区间边界 + Turnip 四桶互异 + H-A/H-B 均值碰撞 |
| `scripts/preflight_audit.py` | Gate C 登记 |

**相对附录 A 的适配（门禁）：** 9×`uint32` + 9×`uint64` = 108 B 若放进已很大的 `usbconDump`，可能顶 `Opd2515AgxAccelerator.late.o` 遗产上限 **1088 B** 或新帧 **512 B**。计数改放 **BSS**（`gAgxDumpHistN/B`），由已有 `agx_clients_lock` 串行 dump，不新增锁、不改 `stop()` 锁序（先 `agx_clients_lock` 再 `IOLockTryLock(c->lock_)`，busy 只计数）。`agx_hist_snapshot` / `agx_hist_print_row` 标 `noinline`，避免弱导入。未引入 `__attribute__((weak))`。

默认即开（只读遥测，不是行为开关）。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `agx_bo_hist_host_test` | **PASS**（闭区间边界、Turnip 1.25/1.50/1.75/2.00 四桶互异、H-A/H-B 均值同为 1.50 MiB 但直方图不同） |
| Gate C `--public --gate-c-only --no-cache` | **82 passed, 1 skipped**（`kbd_rime_host_test` 无 librime） |
| `check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED**（0 errors / 13 既有 WARN） |
| Gate A / `driver_obj_audit.py` | **无 .o**：`no built driver objects found under build/opd2515-drivers`（exit 1）。未交叉编译内核，栈帧/弱导入未在目标 .o 上实证 |

### 真机 V6 怎么读这些桶（阶段 1）**BLOCKED**

机型 OPD2515 / ColorOS **16.0.8.310(CN01)** `_a`。串口或 `gpu agx`：

```
[agx] WindowServer(142): wc=… bos=206/256 own=315MB … largest=4096KB refus=0
[agx] WindowServer(142): hist 64K/256K/1M/1.25M/1.5M/1.75M/2M/16M/+ = 1/3/8/4/186/2/1/1/0 MB 0/0/8/5/279/3/2/16/0
```

列顺序 = 桶 0..8：**≤64K / ≤256K / ≤1.00M / ≤1.25M / ≤1.50M / ≤1.75M / ≤2.00M / ≤16M / >16M**。  
`=` 后九个是 **个数**；`MB` 后九个是该桶字节 `>>20`（向下取整到 MiB）。

| 读法 | 结论 |
|---|---|
| 第 5 列（1.5M）个数 ≈ `bos`，1M 与 2M 接近 0 | **H-A**：Turnip 1.50 档主导 |
| 1M 与 2M 两列接近各半，1.5M 接近 0 | **H-B**：双峰，均值骗人 |
| 1.25M/1.75M 也高 | 请求落在档位边界两侧，不只 1.5 |
| `parse_agx_mem()` 仍只吃 `bos=` / `own=` / `END` 行 | hist 是另起一行，**不破坏**既有解析 |

前置：GPU-01 建议的 `diag=1` / `tu-debug=bos`（boot-args 注意 L-18）。不得把本包标成「#85 已修复」——这是取证仪器。

## 4. 残留风险

- **未跑内核 .o 的 driver_obj_audit。** BSS  scratch 是为 512 B/1088 B 门禁预留；真机编内核后需再跑 Gate A。
- dump 中途 `printf` 时 BSS 快照属于当前客户端；下一客户端会清桶。busy 客户端无 hist 行。
- `renderRows()` **未**加 hist（附录 A 明确只改 `usbconDump`）。
- 未改 `daily_workload.py`（路径禁止）；hist 行暂不进 `diff --strict`。

## 5. 后续

- 阶段 1 V6：按上表读桶，把 H-A/H-B 写入 GPU 线输入。
- 有 `work/UniXNU/.../Opd2515AgxAccelerator.late.o` 后跑 Gate A。
- 可选：E 工人把 hist 列进 `parse_agx_mem`（需动 `scripts/daily_workload.py`）。
