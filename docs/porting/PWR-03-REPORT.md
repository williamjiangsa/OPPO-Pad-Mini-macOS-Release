# PWR-03 交付报告：CPU 集群深睡接线（#81 s2idle core）

> 阶段 2 功耗线第三项。按 `docs/porting/PWR-01-PR-AUDIT.md` §1.2 / §7.2 实现：以 PR #81 的 s2idle **核心**为基底，改号 0048，接到本地 sequencer。  
> **不吸收** #81 默认可生效项（RBM 8→6、LISTEN_INTERVAL=1、dbglog、AWDL vdev 删除、IOCPUSleepKernel、LPM RSC freeze 票表、Wi-Fi WoW）。  
> 日期：2026-12-24。本设备真机 A/B：**BLOCKED**（待阶段 1）。未提交、未推送。

## 1. 根因（引用 PWR-01）

PWR-01 §1.2：本地 fake-sleep **不能**代替 #81 freeze。

| 本地（PWR-03 前） | PR #81 核心 |
|---|---|
| `opd2515_enter_platform_sleep()` **`return 0` stub** | `opd2515_s2idle_enter()`：停 7 核 `PSCI CPU_SUSPEND`，boot CPU freeze |
| `Opd2515PlatformSleep.cpp` 已有但 **stub 不调用**；init 在 config usable 时 **自动 `platform_live=1`** | IAR1/EOIR1 处理误唤醒；校准 `mach_absolute_time` / calendar |
| sequencer `skipPlatform`：`n==0 \|\| live==0` → prepare/off 立刻 resume | 依赖 `opd2515_psci_idle_set_strict` / `_missed`（0014 **没有**，#81 补进 `cpu.c`） |
| 指望 0014 OSI last-man 自己掉进 CL5/SS3 | 明确 park + strict last-man，轻状态不能撑完整段 freeze |

**接线（本包）：**

```
macOS WillSleep（仅 opd-sleep-en=1，由 s6 sleep on 顺带打开）
  → 本地 sequencer：prepare/off（UFS gate + PWR-02 AHIT=0→UIC、usbcon、T1/T6）
  → stub 改为 opd2515_platform_sleep_enter()
       settle（IOSleep + SPMI，电源键必须松开）
       → 0048 opd2515_s2idle_enter()（CPU park + CPU_SUSPEND + IAR/EOIR）
  → 本地 sequencer：on() 逆序；resume_done 记 0x62
```

两道门：`opd-sleep-en` 单独仍 fake；**只有 `s6 sleep on` 置 `platform_live`**。全部默认 OFF。

## 2. 修改内容

只动 `docs/porting/PWR-03-REPORT.md` 与 `board/`。未改 `tests/`（工人 C 占用）、`installer/`、`scripts/setup_build.sh`。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/patches/xnu/0048-opd2515-s2idle-core.patch` | #81 `opd2515_s2idle.c` + `files.arm64` + `clock.c` UTC fallback；`cpu.c` strict/missed **按 0014 上下文**插在 `get_cl5_obs` 之后、`idle_wfi` 之前（#81 原 hunk 在 `get_ext` 后，对本树是错的） |
| `board/opd2515/patches/xnu/series` | 追加 `0048-…`（**不占用** 0043–0047） |
| `board/opd2515/package/Opd2515S2idle.h` | IOKit 侧 C ABI，布局对齐 `opd2515_s2idle.c` |
| `board/opd2515/package/Opd2515S2idleProto.h` | 零内核依赖：热开关解析、两道门 skip、wake 映射、`static_assert` SS3=`0x0200b354` |
| `board/opd2515/package/Opd2515Suspend.cpp` | stub → `platform_sleep_enter()`；`s6 sleep on\|off\|status`；go 后 `resume_done` |
| `board/opd2515/package/Opd2515PlatformSleep.cpp` | **禁止** init 自动 live=1；settle 后调 `s2idle_enter`；`irq=NULL`（未知 SPI 唤醒，核心仍 IAR/EOIR） |
| `board/opd2515/package/Opd2515Stage6.cpp` | `s6 sleep …` 在 stage7 之前吃掉；help 一行 |

**热开关（默认全关）：**

```
s6 sleep                 # 状态（同 status）
s6 sleep on              # platform_live=1 + s2i_core=1 + opd-sleep-en=1
s6 sleep off             # 立刻 cancel + live=0 + core=0 + sleep-en=0 → 下次 go 仍 FAKE
s6 sleep status
pm platformsleep         # core / last s2i out[] / SS3 门
pm platformsleep ss3 1   # 仍默认 0；不随 s6 sleep on 打开
```

`opd-ss3-en` / PSCI mode 3 仍独立、默认 0。UFS 进睡路径不改：PWR-02 已是 AHIT=0→UIC。

**故意不进本包（Hot-Toggle / 与本地冲突）：**

- #81 `0045` `IOCPUSleepKernel`（本地 0045 是 UFS `set_gated`；IOPM 走已有 sequencer WillSleep）
- #81 LPM RSC freeze 票表（E1：须对 OPD2515 live.dts 复核，禁止抄一加 SM8750）
- RBM 8→6、LISTEN_INTERVAL=1、dbglog 不全关、AWDL vdev 1 删除、Wi-Fi WoW、ADSP/USB PHY/BT UART
- 新 PSCI 状态号、任何 SCMI RX `0x17610000` 写

**PSCI 集群断电推进（按证据，止于 E1）：**

- **写进代码：** 0014 已有 C4=`0x04` / CL5=`0x01000054` / SS3=`0x0200b354` OSI last-man；0048 只加 `set_strict(boot+1)`，逼 freeze 期间 last-man 真的落到当前 mode，DENIED 则 miss+retry，**不**改 state id，**不**写 SCMI RX。
- **TODO(E1) 留在 0048 注释：** `delay(20)` 关中断忙等未在 OPD2515 测过 residency；#81 LPM freeze 票表未吸收。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `series` 与磁盘 `*.patch` 一致、0048 编号单调、0043–0047 各一 | PASS（43 条，末条 0048；`test_unixnu_kernel_patches` 15/15 含在 Gate C） |
| `git apply --check` 0048 | PASS：在 **0014 `cpu.c` 尾** + #81 上下文的 `files.arm64`/`clock.c` 上；叠 **0010→0047** 的 `sm8845_ufs.c` **字节不变**（0048 无 UFS hunk）。`files.arm64` hunk offset −70、`clock.c` offset −1293（合成树行号，上下文命中） |
| `suspend_host_test` | PASS 12/12（未改 `tests/`，proto skip 语义不变） |
| `platform_sleep_host_test` | PASS（SS3 仍 `0x0200b354`，settle/deadman/cancel 未改 pollStep） |
| `ufs_suspend_host_test` | PASS 13/13 |
| PWR-03 额外向量 `/tmp/pwr03_s2i_extra.cpp` | PASS 24（未入库：`tests/` 占用） |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **76 passed, 1 skipped, 0 fail** |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | PASSED 0 error / 13 warn（整分支 vs main，非本包独有） |

本 worktree **无** `work/UniXNU`，未能对完整 `osfmk/arm64/cpu.c` 做一次真实行号 apply。0048 的 cpu hunk 上下文取自 **本仓 0014 已合入的函数尾**（`get_cl5_obs` → `idle_wfi`），比 #81 原 hunk 更贴这棵树。

### 真机 A/B（阶段 1）

**BLOCKED。** 未持设备租约，未 `fastboot boot`。不得把本包标成「完整实现」「CX 断电 98%」或「#72 已完成」。

建议阶段 1 单变量（Hot-Toggle，前置 `gpu_dcvs`/`gpu_ifpc`/`ddr_auto`/`freq_gov`/`ufs ah8` 对齐）：

1. 基线：`s6 sleep off`，熄屏 `pm sleep status` 见 `skip=1` / FAKE。
2. 干预：`s6 sleep on`（**不开** `opd-ss3-en`）→ `pm suspend dryrun` 然后一次短 `go`；串口应见 `s2i_rc` / `slept_ns`，唤醒后 `pid_drift=={}`、`smmu_err==0`。
3. 再开 `pm platformsleep ss3 1` 做第二组（SS3 单独变量）。
4. 机型：`OPD2515` / ColorOS **16.0.8.310(CN01)** `_a`。

## 4. 残留风险

- **真机未跑。** park 失败会 `panic("opd2515-s2idle: CPUs … did not leave the park")`（#81 原样，不可恢复才 panic）。
- **`delay(20)` E1：** 关中断 busy-wait；DENIED 重试时序未测。
- **`files.arm64` / `clock.c` 上下文来自 #81 UniXNU。** 本树 `UNIXNU_COMMIT` 若布局不同，全量 apply 可能要再调 offset。cpu.c 已按 0014 重写。
- **poll() 在 freeze 里读 SPMI。** settle 阶段（IRQs on）先跑完 `discoverButtonsReadOnly()`；freeze 只走已映射的 observer。未知 SPI 因 `irq=NULL` 会唤醒（偏安全，可能睡不深）。
- **Hall 盖仍不可在 ADSP 下电后读。** 与 PlatformSleep 原注释一致。
- **未做：** IOCPUSleepKernel、LPM freeze 票、WoW、RBM、LISTEN_INTERVAL。本地 `kRbmRxSw3` 仍为 **8**。
- `tests/` 未加 `s2idle_host_test.cpp`。下面向量供后续迁入。

### 后续迁入 `tests/` 的向量（权威：本 proto + 0014/JEDEC/PWR-01，不是本包运行时输出）

预期（`Opd2515S2idleProto.h`）：

| 输入 | 预期 |
|---|---|
| `kS2idleDefaultOn` | `0` |
| `parseS6SleepArg("")` / `"status"` | status |
| `"on"` / `"1"` | on |
| `"off"` / `"0"` | off |
| `"wow"` | bad |
| `s2iShouldSkipPlatform(3, 0)` | `1`（core off → fake） |
| `s2iShouldSkipPlatform(3, 1)` | `0` |
| `s2iShouldSkipPlatform(0, 1)` | `1`（无驱动） |
| `mapS2idleRcToWake(0)` | deadman |
| `mapS2idleRcToWake(-1)` | cancel（SPI 唤醒，不砖） |
| `mapS2idleRcToWake(-2)` | abort |
| `mapS2idleRcToWake(1)` | power key |
| `kPsciStateSs3` | `0x0200b354` ≠ `0x0200c354` |
| `kPollMsMin..Max` | 100..200 ⊂ s2idle 20..300000 |

实现草稿现于 `/tmp/pwr03_s2i_extra.cpp`（clang++ `-std=c++17 -I board/opd2515/package`，本轮 PASS 24）。

## 5. 回滚

1. **即时（不重编）：** `s6 sleep off`。BSS 默认 core=0 / live=0，冷启动即关。
2. **撤代码：** 从 `series` 删 `0048-opd2515-s2idle-core.patch`，revert 本工作树 `board/` + 本报告。不要改 0043–0047。

## 6. 三红线 / Hot-Toggle 自检

| 红线 | 本包 |
|---|---|
| SCMI RX `0x17610000` | **不写**（仅注释出现） |
| DDR `<16.5 GB/s` | 不改投票；freeze 前 UFS 已走本地 0045 gate + PWR-02 AHIT=0→UIC |
| UFS 完整性：不碰 `0xd48d9000` | 0048 无 UFS hunk；叠 0047 后 `sm8845_ufs.c` cmp 相等 |
| Hot-Toggle | 默认 core=0；init **不再** 自动 live=1；无新默认-on boot-arg |
| 补丁号 | **0048**，避开 0043–0047（0047=AH8） |
| `__attribute__((weak))` | 0048 未用 |

## 7. PWR-04 / PWR-05 接口

- 本包只把 CPU freeze 接到 sequencer。外设 quiesce（WoW / ADSP / USB PHY / BT）仍属 **PWR-05**，必须另开热开关。
- 不要把 #81 `0044` 再加一套 AHIT/UIC 写入（PWR-02 已是唯一 AHIT 路径）。
- LPM RSC freeze 票表若做，必须先只读 dump 对 live.dts，标 E2 后再写；在那之前保持 TODO(E1)。
