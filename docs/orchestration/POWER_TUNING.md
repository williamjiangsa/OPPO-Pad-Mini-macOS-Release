# OPD2515 功耗调优 · 真机验证操作手册

> 面向首次拿到 `out/opd2515-stage6b.img` 的验证者。本手册只汇总**已合并进 `sh/orch/orch_my0ppjl9_fyvtpk/C` 分支**的功耗改动，事实全部来自 `board/opd2515/board.toml`、`board/opd2515/package/*`、`board/opd2515/patches/xnu/*` 静态核对。
> 凡未能在源码中锁定、或只能靠实机才能证实的数值/效果，一律标注 **`待真机核对`**，不做臆测。

---

## 0. 一句话现状（务必先读）

- 今天真正落地的收益来自**息屏自适应降频 / 降轮询 / GPU 空载降 bus vote / 调度不上 Prime**，**不是**“深度睡眠”。
- **睡眠骨架已并入全部通道，且六个驱动已注册进 sequencer**（各自 probe 阶段无条件 `opd2515_power_register`，均由 `__atomic_exchange` once-guard 去重）：`gpu`(Leaf)、`dpu`(Display)、`usbnet`/`usbcon`/`awdl`(Net)、`ufs`(Storage)。正常起机后 `gSeq.n` 约为 `6`。
  - 但 `enter_platform_sleep` 仍是 **STUB 返回 0、`platform_live=0`**（Suspend.cpp:124-160），且 `opd-sleep-en=0` 时 sequencer **永不自动运行**（不挂 sleep interest、Touch 45s keepalive 仍在）。
  - 结论：默认起机 `pm sleep status` 显示 `opd-sleep-en=0 n≈6 platform_live=0`；即便 `opd-sleep-en=1` 触发，也只是 **fake sleep**（prepare/off → 立即 Resuming），**不会真把 SoC 睡下去、也不会挂死**（SuspendProto.h:19 保证 fail-safe）。真正的 s2idle 尚未实现。
- 与 #48（power assertion 清理）解耦：`tools/tablet/OPDUnlock/OPDAudioSpinGuard.h`（PR #69）修的是 `audiomxd` 0ms 自旋；在**无真睡眠架构**下，清理 IOPMAssertion 的功耗收益 ≈ 0。见 `docs/orchestration/assertion-cleanup-48.md`。

---

## 1. Boot-arg 总表

> `baked` 列标注该参数是否**写死在 `board/opd2515/board.toml` 的 boot-args**。未在 board.toml 出现的，均由内核代码里的默认值生效，回退才需要手动加 boot-arg。

| Boot-arg | 默认值 / 生效方式 | 作用 | 回退（恢复旧行为） | 风险 |
|---|---|---|---|---|
| `opd-stage7` | **`2`（baked, board.toml:250）**；ThermalPower 内 `s7=2u` | 75s settle 后自动开启 Stage 7 策略：CPU governor + GPU DCVS + IFPC + C4/CL5 idle（`Opd2515ThermalPower.cpp:2348-2407`） | `opd-stage7=0` 或 `opd-stage7-off=1` 恢复 Hot-Toggle 默认 OFF（`:8,13,2407-2409`） | 中：影响整机主动调频，首轮验证建议先 `opd-stage7-off=1` 观测再放开 |
| `opd-cl5-off` | `0`（代码默认，baked 中**无**）；LpmProto:42 / 0014 patch | `=1` 时 Stage 7 idle **只到 C4、不进 CL5**（默认允许 CL5，SS3 从不自动） | 去掉该 arg 即恢复 CL5 自动；连续 8 次 SMC 错误 fail-closed 降回 C4 | 中：CL5 属深度休眠，按 AGENTS “Hot-Toggle First” 首验应置 `1`（关 CL5） |
| `opd-gpu-minbw-off` | `0`（代码默认，baked 中**无**）；GpuProbe:1637 | `=1` 关闭 GPU 空载 MINBW 降 bus vote（默认 MINBW **ON**，空闲把互联 vote 降到 OPP-matched bus idx / idle idx 0） | 去掉该 arg 恢复 MINBW 开启 | 低-中：GPU 带宽/延迟敏感，需 `gpu minbw` 实测 |
| `opd-sleep-en` | `0`（Suspend:50,280） | `=1` 挂 `IOPMrootDomain` sleep/wake interest，并**停用 Touch 45s fake user-activity keepalive**（TouchHid:937-1122），让 macOS 可 idle-sleep | 保持 `0` 即默认不排 sequencer、keepalive 仍在 | 高：六个驱动虽已注册进 sequencer，但 `enter_platform_sleep` 仍是返回 0 的 STUB、`platform_live=0`，`=1` 只 fake-sleep 不真下电；深度睡眠未实测，**首验必须 `0`** |
| `opd-con-sleep` | `0`（代码默认，baked 中**无**；Suspend:102-104） | 仅当 `opd-sleep-en=1` 才有意义：`opd-con-sleep=1` 让 usbcon 在 s2idle 期间**保留**其 poll（不彻底静默）；默认 0 = 睡眠时停串口轮询 | 去掉该 arg 恢复“睡眠即停 console poll” | 低：属 s2idle 串口门控（patch 0046），真睡眠前不影响默认路径 |
| `opd-ss3-en` | **代码/patch/board.toml 均未找到该 boot-arg** | 期望的 SS3（最深 idle）门控 | — | — ：**`待真机核对` / 疑未实现**；SS3 目前只是 stub（SuspendProto:19），`lpm idle` 里 SS3 计数应恒 0 |
| `btn-poll-slow` | `200`（Buttons:134 `kPollMsSlowDefault`，baked 中**无**） | 息屏**空闲**观测轮询周期：默认从旧 `30ms` 自适应退避到 `200ms`（screen-off 后 `3000ms` 内、或 `1500ms` 内有任何按键仍维持 30ms 快档；Buttons:116-143,856-873） | `btn-poll-slow=0` 或 `=30` 回退固定 30ms；串口 `btn poll off` 亦停 | 低-中：最坏按下→亮屏 200ms 检测 + 45ms 释放确认 = 245ms，仍在 <300ms 唤醒预算内 |
| `opd2515_amp_mode` | 非 0（0033 patch） | AMP 边界调度：FG/IN/非系统 FIXPRI 落 Prime，DF/UT/BG 落 Perf(E) | `opd2515_amp_mode=0` → 全 8 核对称 free_spill、全部走 boot_pset（E） | 中：核心调度改动，需 `sched_amp_host_test` 与实机负载双验 |
| `opd2515_bg_no_prime` | 非 0（0033 patch） | 叠加在 amp_mode 之上：BG/UT **永不偏好 Prime**，且 E→P 边强制 no_spill（BG 上 Prime 唤醒率 0%） | `opd2515_bg_no_prime=0` 关掉 T4.4 背景门（配合 `opd2515_amp_mode=0` 才完全恢复 stock 行为） | 中：见下 sysctl 运行时开关 |
| `opd-fastchg` | **`61`（baked, board.toml:254）** | SuperVOOC v5 67W 快充档位（非本手册调优项，列出避免误改） | `opd-fastchg=0` 或 `sysctl -w kern.opd2515_fastchg=0` | 高：涉及充电硬件，勿在无引导下改动 |

**运行时 sysctl（非 boot-arg，热调即可）：**

| sysctl | 默认 | 作用 | 回退 |
|---|---|---|---|
| `kern.opd2515_sched_bg_no_prime` | 启用（gate ON） | 0043 patch：动态开关 BG/UT 不上 Prime 门（patch:49） | 置 `0` 即撤门；等价 boot `opd2515_bg_no_prime=0` |
| `kern.opd2515_usbcon_paced_poll_ms` | `250`u（0044，无新 boot-arg） | 息屏时 USB 串口 console 读轮询降频（`ms==4u && paced>4u` 生效） | 置 `4` 或 ≤4 恢复原快轮询 |

---

## 2. 串口命令表（`python3 scripts/usb_console.py`，只读）

> 所有命令经 `sm8845_usbcon_printf` 输出，属**只读断言**；驱动动作请走真实物理/系统入口（见 AGENTS 第 6 条）。

| 命令 | 用途 | 关键字段读法 |
|---|---|---|
| `sys snap` | 全量快照，健康基线 | 必须 `smmu_err=0`；对齐前后 `new_ips==0`、`pid_drift=={}` |
| `pm sleep status` | 睡眠门控状态（Suspend:11,181） | `opd-sleep-en=%u interest=%u n=%u platform_live=%u skip=%u state=%s`；**首验应见 `opd-sleep-en=0 n≈6 platform_live=0`**（驱动已注册，但 sleep-en 关、平台 stub，故不排 sequencer） |
| `pm suspendlist` | 列出已注册电源驱动（Suspend:162-168） | 应列出约 6 条：`gpu(prio10)/dpu(20)/usbnet(40)/usbcon(40)/awdl(40)/ufs(50)`，off-order 低 prio 先；空表只会出现在这些驱动 probe 之前 |
| `pm suspend dryrun` | 跑一遍 sequencer 但不真正下电（Suspend:210-227） | 读 `prepared/offed/resumed`、`endReason`；验证 off→on 逆序 & 两阶段屏障（L-20） |
| `pm forensics` | 读 PMK8550 SDAM 跨复位取证（SleepForensics / Rtc） | 关键 cells `0xac / 0xb0 / 0xb4`；boot# / stage / reason / elapsed / polls / marks |
| `pm forensics mark <n>` | 手动打标记点，验证记录写入 | 打完立即 `pm forensics` 应见新 mark |
| `pm forensics clear` | 清 SDAM 取证区 | 清后再读应回空 |
| `gpu minbw` | GPU 空载 bus vote 现状（GpuProbe:4861） | `want/active/bw_idx(K)/opp(MHz)`；提示 `opd-gpu-minbw-off=1 to disable` |
| `gpu dcvs` | GPU 动态调压调频状态 | 与 `daily_workload.py diff` 的 `gpu_dcvs` 前置对齐核对 |
| `btn irqinfo` | 按钮 SPMI APID/中断信息（Buttons:808） | `PON=APID%d VOLDOWN=APID%d`；观测 poll 快/慢档 |
| `btn poll off` | 关闭按钮观测线程 | 停 `btn-poll-slow` 轮询（回退/排障用） |
| `lpm idle` | CPU 深度 idle 计数（Lpm） | `CL5 enter/try/abort_den/c4_fb/res_ms` + `wfi/c4/cl5/ss3 %`；**SS3 应恒 0**（未自动，见 `opd-ss3-en`） |
| `lpm stats` | RPMh LPM 只读统计 | 对照 `L-20` 两阶段屏障，不清页表前不下电 |
| `lpm sleepstats` | SMEM `sleep_stats` 各子系统占用（LpmProto:148） | items 605/606/…/631；**SM8845P/canoe 槽位占用 UNVERIFIED → `待真机核对`**，命令路径本身已实现但数值含义先别当真 |

---

## 3. 行为变化清单（相较未调优基线）

**调度（0033 AMP edge + 0043 sysctl）**
- BG/UT **永不被 prefer 到 Prime**；E→P 边对 UT/BG 强制 `no_spill`（`sce_migration_allowed=sce_steal_allowed=0`）→ BG 上 Prime 唤醒率 0%。
- **P→E 反滞留（anti-stranding）**：对 UT/BG 的 P→E 边强制 `free_spill`，卡在 Prime 上的后台线程可**无条件离开的 Prime**，不必等 stock 的 load-gated `weighted_spill` 释放（0033:22-25,170-173；`sched_amp_host_test` `canLeavePrimeFreely(UT/BG)=true, FG=false`）。
- FG/IN/非系统 FIXPRI 仍在 Prime，保留 stock `weighted_spill`（多线程仍能占满 8 核）。

**调频 governor（PowerProto）**
- 降频迟滞：`kCpuGovQuietMs = 400u` → 折算 `kCpuGovQuietTicks` 个连续 quiet tick 才降频（约 **408ms**；`power_host_test` 注释 ~400ms）；升频不对称（1 tick 即升）。**408ms 精确值 `待真机核对`**。
- 同 OPP 跳写：`scmiFastSetShouldSkip()` 在目标 OPP 与上次已下发 level/kHz 相同时**不重复写 SCMI**（`power_host_test:266`），减少 SCMI 往返。
- UI floor 只给“有负载”的域：`kCpuGovFloorBusyPm = 50u`（5.0%），busy < 5% 的域即使 UIActive 也**不被抬到 UI floor**（`power_host_test:259-264`、PowerProto:678-683）。

**GPU（GpuProbe）**
- 息屏/空载 MINBW 默认开启：把 GPU 互联 vote 降到 OPP-matched bus idx（空闲 idx 0）；`opd-gpu-minbw-off=1` 回退。DCVS / IFPC 随 Stage 7。

**周期唤醒源削减**
- 按钮观测：息屏空闲轮询 **30ms → 200ms** 自适应（去抖/快档逻辑不变，见 Boot-arg `btn-poll-slow`）。
- USB 串口 console：息屏 `kern.opd2515_usbcon_paced_poll_ms=250` 降轮询（0044）。
- USB net：息屏 paced idle（`Opd2515UsbNet.cpp` `opd2515_buttons_is_sleep_paced()` + `kUsbNetPacedIdleNs` + `fLastActivityAbs`）。
- Touch HID：`opd-sleep-en=1` 时才停 45s fake user-activity pulse；默认仍发。

**睡眠骨架（机制就绪、未通电）**
- 两态 `kOff/kOn` 契约 + 优先级带 `kOpdPrioLeaf(GPU/传感)=10 … kOpdPrioStorage(UFS, Auto-Hibern8 先于 DDR vote drop)=50 … kOpdPrioPlatform(RPMh last)=100`。
- sequencer prepare→off（正序）/ resume→cancel（逆序）+ dry-run + fail 记录 + `skipPlatform` 计算。
- **六个驱动已无条件注册进 sequencer**（`gpu/dpu/usbnet/usbcon/awdl/ufs`，各带 once-guard），off-order 即按上表优先级排布：`UFS(50) 先于 interconnect(80)/platform(100) → 真睡眠时 UFS Auto-Hibern8 在 DDR vote drop 之前静默，正面化解 “DDR<16.5GB/s 破坏 UFS/APFS 哈希” 死结`（对应 patch `0045-opd2515-ufs-s2idle-gate` / `0046-opd2515-usbcon-s2idle-gate`）。
- **但 `enter_platform_sleep` 仍是返回 0 的 STUB、`platform_live=0`、SS3 是 stub、默认 `opd-sleep-en=0`**：契约与下/上电顺序“已接线、可 dry-run、可观测”，**真 s2idle 尚未实现**，不得据此宣称已省电。

---

## 4. 首次真机验证 checklist（严格按序）

1. **进 GBL Fastboot（禁用 `adb reboot bootloader`）**：关机 → 按住「音量上」再按「电源」→ 见 `Entering Boot Menu` 松手等 3s → 选 `Enter Fastboot` → 见 `FASTBOOT MODE` 插 USB-C。
2. 只读体检：`bash scripts/check_prereqs.sh`，须 `FAIL: 0`；`fastboot getvar product` **必须 `canoe`**。
3. 纯内存启动（**不写盘、不加 `--init-data`**）：`bash scripts/boot_macos.sh`。
4. 起串口：`python3 scripts/usb_console.py`，控制台就绪后 `sys snap` → 确认 **`smmu_err=0`**。
5. 确认“契约已接线、但非真睡”基线：`pm sleep status` → 应 `opd-sleep-en=0 n≈6 platform_live=0`；`pm suspendlist` → 列出 `gpu/dpu/usbnet/usbcon/awdl/ufs`；`pm suspend dryrun` → 走 prepare/off→on 逆序但 `enter_platform_sleep` 返回 0（fake sleep），确认无驱动报错。
6. 采集调优前/后前置一致状态（AGENTS 第 5 条）：`python3 scripts/daily_workload.py diff <base> <curr> --strict`，核对 `gpu_dcvs / gpu_ifpc / ddr_auto / freq_gov` 与窗口时长一致。
7. 逐项 A/B（每轮只动一个变量，E3 单变量干预）：
   - 调度：boot `opd2515_amp_mode=0 opd2515_bg_no_prime=0` vs 默认，观察 Prime 上 UT/BG 分布与负载/发热。
   - governor：关注降频迟滞与 UI floor 是否误抬低负载域（`gpu dcvs`、`lpm idle` 交叉）。
   - GPU：`opd-gpu-minbw-off=1` vs 默认，`gpu minbw` 前后对比。
   - 轮询：`btn-poll-slow=0` vs 默认，`btn irqinfo`、唤醒延迟实测（目标 <300ms，理论 245ms）。
   - **深度 idle / 睡眠**：首验一律保持 `opd-sleep-en=0`、`opd-cl5-off=1`；仅当 `pm suspend dryrun` 与串口稳定后，再按 “Hot-Toggle First” 逐步放开（SS3 暂不放开，见风险）。
8. 留证：`scripts/pad_ui.py fb snap`（旋正 PNG）、`fb hash` 帧变化；关键进程 `pid_drift=={}`、`new_ips==0`、`smmu_err==0`；不篡改 `touch_mode`（L-07）。

---

## 5. 已知遗留与风险

- **`opd-ss3-en` 疑不存在**：全仓 boot-arg 检索无此参数，SS3 仅 stub；`lpm idle` 的 SS3 计数预期恒 0。**`待真机核对`（很可能是“未实现”，不是“默认关”）**。
- **真 s2idle 仍未实现、未实测**：六个驱动（`gpu/dpu/usbnet/usbcon/awdl/ufs`）已注册进 sequencer，off/on 顺序与 UFS-Hibern8-before-DDR-drop 已接线（patch 0045/0046），但 `enter_platform_sleep` 是返回 0 的 STUB、`platform_live=0`；`opd-sleep-en=1` 现只 fake-sleep。**不得据“驱动已接线”宣称已实现真睡眠或省电**，CX 塌缩/DDR 自刷新的真实驻留率尚未在 OPD2515 上取证。
- **SMEM `sleep_stats` 槽位未证实**：`lpm sleepstats` items 605..631 的 SM8845P/canoe 占用是命令路径先行，数值含义 **`待真机核对`**。
- **Forensics SDAM 跨复位值未证实**：cells `0xac/0xb0/0xb4` 上电保留性、复位前后差值 **`待真机核对`**。
- **主动调频数值待实测**：governor `408ms` 迟滞、同 OPP 跳写命中、UI floor `5%` 阈值的真实功耗收益，本轮仅静态核对，**未做 E2/E3**；作为根因/收益结论前需按 `opd2515-rca` 补实机 A/B 会计闭合（≥80%）。
- **#48 解耦提醒**：`OPDAudioSpinGuard`（PR #69）修的是 `audiomxd` 自旋；在无真睡眠时清理 power assertion 收益 ≈ 0，属未来 `opd-sleep-en=1` 门控项，归 worker D 的 `Opd2515Suspend.*`。
- **跨 worker 单测登记（已在合并中消解）**：先前 `check_pr_hygiene` 报的 `tests/suspend_host_test.cpp` 未登记 ERROR，已由 `scripts/preflight_audit.py` 补齐九套主机单测（power/lpm/suspend/ufs_suspend/net_suspend/sleep_forensics/platform_sleep/btn_pace/sched_amp）消解；本轮 `check_pr_hygiene` = **0 error / 5 warning**、Gate C = **75 passed / 1 skipped (librime) 全绿**。`preflight_audit.py` 属高风险路径（hygiene 已 WARN），合入前仍需 maintainer 复核。

---

### 溯源（本手册事实来自）
- `board/opd2515/board.toml:234(usbcon=1),250(opd-stage7=2),254(opd-fastchg=61)`
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch`、`0033-opd2515-arm64-amp-edge-scheduler.patch`、`0043-opd2515-sched-bg-no-prime-sysctl.patch`、`0044-opd2515-usbcon-screen-off-pacing.patch`、`0045-opd2515-ufs-s2idle-gate.patch`、`0046-opd2515-usbcon-s2idle-gate.patch`
- `board/opd2515/package/`: `Opd2515ThermalPower.cpp`、`Opd2515PowerProto.h`、`Opd2515Lpm.cpp/LpmProto.h`、`Opd2515GpuProbe.cpp`、`Opd2515Buttons.cpp`、`Opd2515TouchHid.cpp`、`Opd2515UsbNet.cpp`、`Opd2515SchedProto.h`、`Opd2515Suspend.*`、`Opd2515SuspendProto.h`、`Opd2515PowerContract.h`、`Opd2515SleepForensics.*`、`Opd2515Rtc.cpp`；合并通道新入 `Opd2515PlatformSleep.*` 与 sequencer 注册方 `Opd2515DpuProbe.cpp:1357`、`Opd2515UfsBlockStorage.cpp:254`、`Opd2515WifiAwdl.cpp:541`、`Opd2515GpuProbe.cpp:3055`、`Opd2515UsbNet.cpp:252`、`Opd2515Suspend.cpp:106`
- `tests/`: `sched_amp_host_test.cpp`、`power_host_test.cpp`、`btn_pace_host_test.cpp`、`sleep_forensics_host_test.cpp`
- 关联：`docs/orchestration/assertion-cleanup-48.md`、`docs/orchestration/power-survey.md`、`docs/LESSONS_LEARNED.md`（L-07/L-12/L-17/L-18/L-19/L-20）
