# GPU-06 交付报告：GPU 故障恢复骨架（原 T9）

> 阶段 2 GPU 线第六项。落点在本仓内核 `Opd2515AgxAccelerator`（工人 A 已确认用户态 AdrenoMetal `opd2515` **无** Recovery 对应物）。  
> 参考一加仓 `/Users/mac/Project/onepluspad-2pro-macos`：`A830Recovery.h`（约 201 行头文件；计划里的「393 行」含实现侧）+ `drivers/soc/gpu/tests/hang-recovery.cpp`（main 上 829 行）。  
> 日期：2026-12-24。本设备真机 A/B：**BLOCKED**（待阶段 1）。未推送。  
> **入库**：面板先以 `6b93326`（「指挥部工人 D 的改动」）收下 8 文件；其后 `0d610ef` 合入 E，无法改写该提交信息。本提交将标题对齐任务书，并更正本段状态。

## 1. 根因

OPPO 现状（`FEATURE-GAP-MATRIX.md` T9 / `Opd2515AgxAccelerator.cpp` `unmapAll`）：GPU hang 时 `idle=false` **故意泄漏全部 BO**（wired 计数 `agx_leak_bytes`），没有恢复状态机，WindowServer 与无辜客户端一起死。

一加方案（SM8750/A830，**控制流**可移植，板级值不可抄）：

| 不变量 | 一加 | 本包 |
|---|---|---|
| SMMU page fault | 只罚 FAR 归属的一个连接 | `planSmmu`：`global=0`，`failed=1`，无辜 job 仍 inflight |
| hang 类 | 全局 11 步恢复 + 无辜 job 重放 | `planHang` + `recoverHang` 走 11 步 |
| WindowServer | 另有 inflight job 时不归责 WS | `firstAfterRender && altFence` → 罚下一个 |
| 看门狗 | Linux msm 250 / 500 ms，3 次 rptr 进步 | `kWdPeriodMs=250` `kWdLimitMs=500` `kWdProgressRetries=3` |
| 注入 | `fault_test` 1/2、`fault_hold` pid>1 | `kern.opd2515.gpu_fault_test` / `gpu_fault_hold` |
| 默认 | boot-arg 才注册 sysctl | sysctl **始终注册**，恢复路径默认 **OFF** |
| 红线 | 不得释放在用资源 | `mayReleaseBo(inUse && !idle)=false`；recovery on 时 hang 走 keep-mapped，**不算 leak** |

一加寄存器/CB/GBIF halt **值**（SM8750/A830）一律不抄。本包 `static_assert` 钉死本仓 `Opd2515Gen8Regs.h`：`RBBM_INT_0_MASK=0x00062`、`GBIF_HALT=0x03c45`；halt **位**取自本仓 `Opd2515GpuProbe.cpp` `coreDown`（client `1<<0` + arb `1<<1`）。GX 侧 halt **value** 标 **TODO(E1)**。

## 2. 修改内容

只动 `docs/porting/GPU-06-REPORT.md` 与 `board/`。未改 `tests/`（工人 C 占用）、`scripts/`、AdrenoMetal、`FEATURE-GAP-MATRIX.md`。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515AgxRecoveryProto.h` | 零内核依赖状态机：默认 OFF、11 步、hang vs SMMU、WS 保活、wd 250/500、keep-mapped 红线、hook 化硬件步 |
| `board/opd2515/package/Opd2515AgxRecovery.h` | IOKit C ABI + 0049 xnu trampoline 声明 |
| `board/opd2515/package/Opd2515AgxAccelerator.cpp` | `gRec`/`gRecOps`（hook 现为 nop，`zapResident=1` 跳过 fw reload）；`unmapAll` hang+on 保映射；gate≠open 拒新连接/方法；`fault_hold` 在 `externalMethod` 消费后 `report(Hang)` |
| `board/opd2515/package/Opd2515HwMon.cpp` | `kern.opd2515.gpu_recovery` / `gpu_fault_test` / `gpu_fault_hold`（`kRwIntRoot`，默认 0） |
| `board/opd2515/patches/xnu/0049-opd2515-gpu-hang-recovery.patch` | 新 `osfmk/arm64/opd2515_gpu_recovery.c`：250/500 常量、SMMU hook 默认空、enabled=0；`files.arm64` 接在 0048 `opd2515_s2idle.c` 之后 |
| `board/opd2515/patches/xnu/series` | 追加 `0049-…` |
| `board/opd2515/agx_recovery_host_test.cpp` | 一加 829 行 hang-recovery **不变量**改编（旁路 `package/`，避免链进 kext；旁路 `tests/`） |

**热开关（默认全关）：**

```
sysctl kern.opd2515.gpu_recovery=0     # 默认；=1 才走 11 步
sysctl kern.opd2515.gpu_fault_test=1   # 注入 watchdog hang（recovery=0 时只计数）
sysctl kern.opd2515.gpu_fault_test=2   # 注入 CP hang
sysctl kern.opd2515.gpu_fault_hold=<pid>  # pid>1；该 pid 下一次 submit 当 hang culprit
```

**11 步（hang 类；SMMU 不走全局）：**

1. gate=Recovering（拒 `newUserClient` / `externalMethod`）
2. IRQ mask（hook；现 nop）
3. snapshot（optional hook）
4. GBIF halt（hook；位用本仓 `kGbifClientHalt|kGbifArbHalt`）
5. GMU/SQE off（hook；应对接本仓 `coreDown`，现 nop）
6. fw reload — `zapResident=1` **跳过**（不写 SCMI RX）
7. hw_init（hook）
8. resume（optional）
9. fence wake（optional）
10. IRQ restore（hook）
11. gate=Open，`recoveries++`

某步 hook 失败 → `gate=Lost`，永久丢设备（对齐一加：不设全局 hang 次数上限，只罚恢复自身失败）。

**故意不进本包：**

- 一加 A830 MMIO 配方、CB0/CB2、SM8750 GBIF halt value
- 把 `GpuProbe::coreDown` 从匿名命名空间导出（需另派；现 hook nop）
- FAR→connection 页表反查（TODO E1）
- 用户态 fence 页 epoch ABI（AdrenoMetal 无 Recovery）
- 把 host test 迁入 `tests/` + Gate C 登记（工人 C 占用 `tests/`）

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `clang++ -std=c++17 -fsanitize=address,undefined -I board/opd2515/package board/opd2515/agx_recovery_host_test.cpp` | **PASS**（默认 OFF、注入解析、SMMU 单连接、hang 罚非 WS、gmu 全重放、11 步、步失败→Lost、250/500、`mayReleaseBo`） |
| `series` 与磁盘 `*.patch` 一致、末条 0049 | PASS（44 条） |
| `git apply --check` 0049 | PASS：合成 `files.arm64`（含 0048 `opd2515_s2idle.c`）hunk offset −70；新文件 `opd2515_gpu_recovery.c` |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **76 passed, 1 skipped (librime), 0 fail** |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | PASSED 0 error / 13 warn（整分支 vs main；`--head HEAD` **不含** 未提交 GPU-06 工作树） |

本 worktree **无** `work/UniXNU`，0049 的 `files.arm64` 上下文取自 0048 已插入的 `opd2515_s2idle.c` 行。

### 真机 A/B（阶段 1）

**BLOCKED。** 未持设备租约，未 `fastboot boot`。不得把本包标成「完整实现」或「4 次 hang 全恢复」。硬件 hook 现为 **nop**：`gpu_recovery=1` 只走状态机与 gate，**不** halt GBIF / 不 `coreDown`。

建议阶段 1 单变量（前置 `gpu_dcvs`/`gpu_ifpc` 对齐，**默认仍 OFF**）：

1. 基线：`gpu_recovery=0`，注入 `gpu_fault_test=1` → `recoveries` 仍 0，桌面不进 gate。
2. 干预：先导出/接线真实 `gbifHalt`/`gmuOff`（否则不要开），再 `gpu_recovery=1` + `gpu_fault_hold=<Safari pid>` 一次；断言 `smmu_err==0`、WindowServer pid 仍在、`pid_drift` 不含 WS。
3. 机型：`OPD2515` / ColorOS **16.0.8.310(CN01)** `_a`。SM8845 ≠ SM8750。

## 4. 残留风险（E1）

- **真机未跑。** 状态机主机绿 ≠ 恢复可用。
- **HwOps 全 nop。** 开 `gpu_recovery=1` 而不接 `coreDown` 会关 gate 再立刻开，**GPU 仍 hang**。接线前保持默认 0。
- **TODO(E1) GX GBIF halt value：** 本仓 `coreDown` 只写 client+arb；一加还有 GX 侧配方，禁止照抄。
- **TODO(E1) GPU CB FSR/FAR：** 0049 trampoline 有 `cb` 参数，CB 号须 OPD2515 只读 dump，不假设一加 CB0/CB2。
- **TODO(E1) FAR→connection：** `opd2515_gpu_recovery_smmu_fault(conn, far)` 现信调用方给的 `conn`。
- **看门狗未挂 thread_call：** `wdTick` 在 proto / host test 里闭合；IOKit 尚未 250 ms 周期调用。
- **`files.arm64` 合成树行号。** 全量 UniXNU apply 可能要再调 offset。
- **AdrenoMetal 无 Recovery：** 用户态 fence epoch / 三态 gate 页未做。
- `tests/` 未加 `agx_recovery_host_test.cpp`。向量见附录。

## 5. 回滚

1. **即时（不重编）：** `sysctl -w kern.opd2515.gpu_recovery=0`。BSS 默认 enabled=0，冷启动即关。
2. **撤代码：** 从 `series` 删 `0049-opd2515-gpu-hang-recovery.patch`，revert 本工作树 `board/` + 本报告。不要改 0048。

## 6. 三红线 / Hot-Toggle 自检

| 红线 | 本包 |
|---|---|
| 不得释放在用资源 | `mayReleaseBo`；hang+recovery 早退 `unmapAll`，不 `unmap`、不计 leak |
| 恢复路径默认不启用 | `kRecoveryDefaultOn=0`；`gpu_recovery` 默认 0；inject 在 off 时只计数 |
| 不抄一加板级值 | 偏移/halt 位用本仓；GX halt value / CB / FSR 标 E1 |
| SCMI RX `0x17610000` | **不写**；fw reload 在 zapResident 时跳过 |
| SMMU `S2CR[0]=0x10000` | 不写 |
| `__attribute__((weak))` | 未用 |
| 补丁号 | **0049**（0048=s2idle） |
| `tests/` | 未改 |

## 附录 A — 后续迁入 `tests/` 的向量

权威：`Opd2515AgxRecoveryProto.h` + 一加 hang-recovery **不变量**（RFC/Linux hangcheck / 本仓 Gen8 偏移），不是本包运行时输出。

| 输入 | 预期 |
|---|---|
| `kRecoveryDefaultOn` | `0` |
| `parseFaultTestWrite(1)` | watchdog inject |
| `parseFaultTestWrite(2)` | hang inject |
| `parseFaultTestWrite(0\|3)` | none |
| `faultHoldPidOk(1)` | false；`(2)` true |
| `planSmmu(p, 7)` | `global=0` `culpritConn=7` `failed=1` |
| hang：WS fence1 + Safari fence2 + WS fence3 | culprit=Safari；replay 两个 WS |
| hang：仅 WS | culprit=WS |
| `kCauseGmu` 三 job | `failed=0` `replayN=3` |
| `jobKeptMapped(1, 0)` | true |
| `mayReleaseBo(1, 0, 1)` | false |
| `wdTick` 500 ms 无进度 | hang true |
| `recoverHang` enabled=0 | `-2` |
| `recoverHang` hang + nop hooks | `0`，`recoveries=1` `gate=Open` |
| `recoverHang` SMMU | `smmuPunish++`，不关 gate |
| `gmuOff` hook fail | `lost=1` `gate=Lost` `recoveries=0` |
| `RBBM_INT_0_MASK` / `GBIF_HALT` | `0x00062` / `0x03c45`（本仓，非一加） |

实现：`board/opd2515/agx_recovery_host_test.cpp`。迁入时登记 `scripts/preflight_audit.py`（本轮禁止改 `scripts/` / `tests/`）。
