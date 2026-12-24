# PWR-01 社区 PR 技术审计（#81 / #89 / #57 / #72）

> 阶段 2 功耗线第一项。只读审计，**不改驱动/补丁/series**。  
> 本地对照基线：本 worktree `HEAD`（含 S0-2 `COMMIT-AUDIT.md` 已定位的 hash）。  
> 审计日：2026-12-24。

## 0. 范围、材料与四档口径

| 项 | 值 |
|---|---|
| 远端 PR | `#81` draft / 作者「先不要合并」；`#89` open + maintainer **changes requested**；`#57` open |
| Issue | `#72` open（目标：真 s2idle/SS3、8h 3–5%、百次唤醒）——**是目标不是现状** |
| Diff 来源 | `https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/{81,89,57}.diff` |
| Diff 体量 | #81 **31 文件 +3500/−69**；#89 **7 文件 +474/−20**；#57 **22 文件 +1790/−55** |
| 本地对照 hash（S0-2） | fake-sleep：`257cbbe` `bdd2a17` `ccae8e3` `9103c83` `0ea7944` `980ea30` `e0cc3b1` `df88fd7`；UFS AHIT：`bfa4c47` `752d959`；T1 Wi-Fi 退避：`2681d80`；T6 调频退避：`e0b77aa` |
| 后续合入但未改结论的文件 | `Opd2515PlatformSleep.cpp` 已在树内，**尚未接到** `opd2515_enter_platform_sleep()`（该函数仍 `return 0`） |

**四档（只评功能块，不评整 PR 一刀切）：**

| 档 | 含义 |
|---|---|
| **可直接吸收** | 与本地无文件号/语义冲突；默认 OFF 或已是热开关；不踩三红线 |
| **需改造** | 能用，但必须改编号/默认值/门控/与本地 API 接线后才能合 |
| **与本地冲突** | 同路径不同语义，硬合会坏现有 T1/T6/调度/UFS gate |
| **不可用** | 依赖一加板级、或违反 Hot-Toggle / HARDWARE_REFERENCE 三红线，本轮不吸收 |

**三红线（`docs/HARDWARE_REFERENCE.md:16`）贯穿全文：**

1. **SCMI RX 禁写**：禁止写 `0x17610000` 或 64-bit RMW。  
2. **DDR 低带宽禁投**：无完整 ICC 投票时禁止把 `MC0/SH0` 投到 `<16.5 GB/s`（UFS/APFS 哈希会坏）。  
3. **UFS 数据完整性**：禁止碰 `0xd48d9000` UTRL；写 `REG_AHIT` / UIC HIBERN8 时必须 `UTRLDBR==0` 且无在途命令。

另：**Hot-Toggle First** —— 新深度休眠 / 激进门控首轮默认 OFF。

---

## 1. 两个特别问题（先给结论）

### 1.1 #89 Auto-Hibern8 定时值 vs 本地 1 ms AHIT：替代还是互补？

**互补，但同一时刻只能走一条 UFS 休眠机制；不能两套同时开。**

| | 本地（`bfa4c47` / `Opd2515UfsBlockStorage.cpp:216`） | PR #89 |
|---|---|---|
| 编码 | `ahitEncodeMs(1)` → `(3<<10)\|1` = **`0x0c01`**（scale=1 ms，timer=1） | `ufsAh8ValidateAndEncode(..., 10)` → **`0x0c0a`**（同 scale，timer=10）；单测锁死 `10→0x0c0a`、`1→0x0c01` |
| 何时写入 | **仅** `ufsPowerOff()`：s2idle sequencer 已经 `set_gated(1)`、drain 完在途命令之后 | **常亮联网熄屏**：Stage 7 `lvl>=2` 后台线程 `runUfsAh8(true, 10u)`，UFS 仍服务 IO |
| 之后做什么 | 立刻 `DME_HIBER_ENTER`（软件 UIC，opcode `0x17`） | **不**发 UIC；硬件按 AHIT 自动进/出 HIBERN8 |
| 退出 | `ufsPowerOn`：`ufsAhitSetMs(0)` + `DME_HIBER_EXIT` | `ufs ah8 0` 或写 AHIT=0 |
| 校验 | **无** CAP.AUTOH8 / HCLKDIV / 全 `0xFF` 拒绝 | 有 JEDEC 校验（这是 #89 比本地强的部分） |
| `UTRLDBR==0` | drain 循环看 inflight，**未读 `REG_UTRLDBR`** | maintainer 已 **阻断**：`runUfsAh8` 独立 `ml_io_map` 写 AHIT，未与 `sm8845_ufs.c` 串行、未等 DBR |
| 实测收益 | **无 E3**（路径还是 fake-sleep） | 单变量 `ufs ah8 10`：**−627.8 mW**（v0.5.0 拔线 `pm sleep chg`，#89 正文） |

**机制正交：**

- #89 = **连接态熄屏待机**（SSH/Wi-Fi 还在，系统不睡）。这是 PWR-02 的对象，也是 `<1 W` 目标的主杠杆。  
- 本地 1 ms = **系统 s2idle 离线路径**上「软件 UIC HIBERN8 之前的一次 AHIT 脉冲」，且目前挂在仍 `return 0` 的 stub 后面，**对熄屏功耗为 0**。  
- #81 `0044` 的 `sm8845_ufs_hibern8()` 也是软件 UIC，且 **先查 `inflight==0 && UTRLDBR==0 && HCS.UCRDY`** —— 比本地 `ufsUicHiber` 更接近 JEDEC。

**合入纪律（PWR-02）：**

1. **不要用本地 1 ms 替代 #89 的 10 ms 常亮 AH8。** 1 ms 不是 −628 mW 那条路径。  
2. **不要两套同时使能。** 进 s2idle 前必须 `AHIT=0` 再软件 UIC；出 s2idle 后再按热开关恢复 AH8。#81 维护者评论已写明这一点。  
3. 本地 `ufsPowerOff` 里「AHIT=1 ms 然后 UIC ENTER」是 **混用 Auto-H8 与手动 UIC**，PWR-02/03 接线时应删掉这次 1 ms 脉冲，改走「先关 AH8 → DBR 排空 → UIC」。  
4. PHASE2-PLAN 写「150 ms 参考一加」；#89 真机 E3 用的是 **10 ms / `0x0c0a`**。PWR-02 默认定时取 **10 ms（有 E3）**，150 ms 仅作可选热开关档，不要静默改成 150。  
5. 无论 10 还是 150：**默认 OFF**，`ufs ah8 <ms>` 热开；写 AHIT 前必须 `UTRLDBR==0 && inflight==0 && UCRDY`（吸收 #81 `0044` 的检查，修掉 #89 的阻断项）。

### 1.2 #81 s2idle vs 本地 fake-sleep：谁做 PWR-02 / PWR-03 的基底？

| 任务 | 基底 | 理由 |
|---|---|---|
| **PWR-02 UFS Auto-Hibern8** | **#89 的 AH8 逻辑**（校验+热开关），**不是**本地 1 ms，也不是 #81 `0044` | PWR-02 是连接态待机。#81 `0044` 是系统睡眠里的软件 UIC，属于 PWR-03/05 |
| **PWR-03 CPU 集群深睡** | **#81 的 `0043-opd2515-s2idle-core.patch`（改号后）+ `pm freeze`/`pm sys`** | 这是唯一真正 `PSCI CPU_SUSPEND` + 停 7 核 + 校准 `mach_absolute_time` 的实现。本地 sequencer 只协调 IOKit `prepare/off/on`，`enter_platform_sleep` 仍 stub |
| 本地骨架留下什么 | **IOKit power-contract / sequencer / UFS gate `0045` / usbcon `0044`+`0046` / T1 / T6** | 这些 #81 没有；丢掉会把已合的息屏节流打回去 |

**不要把 `Opd2515PlatformSleep.cpp` 当成已经可替代 #81。** 它实现的是 boot-CPU `IOSleep(100–200 ms)` 轮询电源键，指望 patch 0014 的 OSI last-man 自己掉进 CL5/SS3。`Opd2515Suspend.cpp:124-154` 的 `opd2515_enter_platform_sleep()` **仍 `return 0`，且 `gPlatformLive` 默认 0** → `suspend_go()` 走 FAKE（prepare/off → 立刻 resume）。PlatformSleep **没有被 stub 调用**。这不是 #81 那种 freeze：其他核并未被明确 park，GIC 也不走 `ICC_IAR1`/`EOIR1` 的误唤醒修复。

**PWR-03 推荐接线：**

```
macOS WillSleep
  → 本地 sequencer（已有）：prepare/off（UFS gate、usbcon、GPU/DPU 快照）
  → 替换 stub：调用 #81 opd2515_s2idle_enter()（CPU park + CPU_SUSPEND）
  → 本地 sequencer：on() 逆序恢复
```

`opd-sleep-en` / `kern.opd2515.idle_sleep` / `pm sys` **全部默认 0/off**。

---

## 2. Issue #72 对照（目标 ≠ 现状）

#72 要：真 s2idle/SS3、熄屏不是 1.3–1.55 W、8h 3–5%、唤醒后 Wi-Fi/BT/GPU/触控恢复、无锁屏空转。

| #72 条目 | 现状 | 哪条 PR 可能贡献 |
|---|---|---|
| 真 s2idle/SS3 | 本地 stub + 未接线的 PlatformSleep 轮询 | **#81** 核心（仍 draft） |
| 熄屏 <1 W / 8h 3–5% | 无本窗口 E3。#89 称联网熄屏均值 ~930 mW、AH8 单变量 −628 mW | **#89** 连接态；真深睡仍靠 #81 |
| 百次唤醒 | #81 正文有 14×20 s 等；未在 `.310` 复测 | #81，须 Hot-Toggle 后 E3 |
| 锁屏空转 | origin/main PR #69 已修 audiomxd；清 assertion 无真睡眠则 0 mW | 不在这三 PR 里 |
| 音频恢复 | #81 停 ADSP；**未覆盖 #103 GLINK 卡死** | 吸收 #81 时 PWR-05 必须带 #103 向量 |

---

## 3. PR #81 `feat(pm): system sleep`（31 文件，draft）

作者自己写「还没解决所有问题，先不要合并」。下列「默认可生效、不受 `idle_sleep` 控制」的改动，合入时必须拆开或改默认。

### 3.1 功能块定级

| 功能块 | 落点（PR diff） | 本地对应 | 档 | 依据 |
|---|---|---|---|---|
| **s2idle 核心**（停 7 核、boot CPU `CPU_SUSPEND`、校准时间） | **新文件** `0043-opd2515-s2idle-core.patch` → `osfmk/arm64/opd2515_s2idle.c` | 本地 **已占用** `0043` = `sched-bg-no-prime-sysctl`；`enter_platform_sleep` stub | **需改造** | 内容可作 PWR-03 基底；**必须改号**（建议本地 `0047+`），禁止覆盖 0043。注释写明改编自一加 k27 0062，但是 OPD2515 板级文件，不是「不可用的一加路径」 |
| **UFS 软件 UIC HIBERN8** | `0044-opd2515-ufs-hibern8.patch`：`sm8845_ufs_hibern8()`，**先查 inflight+UTRLDBR+UCRDY** | 本地 `0044` = usbcon 息屏 pacing；UFS UIC 在 `Opd2515UfsBlockStorage.cpp` `ufsUicHiber`，**不读 DBR** | **需改造** | 把函数并进本地 `0045-ufs-s2idle-gate` 或新号 `0047`，**不要新建第二个 0044**。s2idle 路径用这个函数替换本地「AHIT=1ms + UIC」 |
| **IOCPUSleepKernel 挂钩** | `0045-opd2515-system-sleep.patch` | 本地 `0045` = UFS s2idle **命令门**（`sm8845_ufs_set_gated`） | **与本地冲突** | 同号不同补丁。#81 的 0045 是 IOPM 真睡眠入口；本地 0045 是 VFS 门。两者都要，**#81 改号**，本地 0045 保留 |
| **LPM freeze / RSC 睡眠投票 / 关 DPU·GCC 钟** | `Opd2515Lpm.cpp` +668、`Opd2515LpmProto.h` +247 | 本地已有 LPM/0014 CL5 路径（`e0cc3b1` `980ea30`），无这套 freeze 投票表 | **需改造** | 可吸收为 `opd2515_lpm_freeze()`，默认仅 `pm freeze`/`idle_sleep=2` 调用。投票表必须对 **OPD2515 live.dts** 复核，不能假设一加 SM8750 的 28 项总线票在 canoe 上一字不差 |
| **`kern.opd2515.idle_sleep` + `pm sys`** | ThermalPower/HwMon；默认 mode=0 | 本地 `opd-sleep-en`（默认 0）+ `pm sleep status` | **需改造** | 两套开关并存会乱。建议：保留 `opd-sleep-en` 为 sequencer 总门；`idle_sleep` 仅映射 0/1/2 到「不睡 / 只熄屏 / 熄屏+系统睡」，**默认 0** |
| **电源键 PDC 唤醒 + `ICC_IAR1`/`EOIR1`** | Buttons + s2idle ops | 本地 PlatformSleep 只 SPMI 轮询电源键，**不 EOI GIC** | **需改造** | #81 正文 E3：只 mask 会 2 ms 误唤醒；读 IAR+写 EOIR 才睡得住。PWR-03 必带。不替代本地 SPMI 轮询，而是 freeze 环里的 IRQ 路径 |
| **Wi-Fi WoW / 魔术包 / ARP 代答** | `Opd2515Wifi.cpp` +269、`WifiProto.h` | T1（`2681d80`）是 **host 服务循环 200–1000 ms 退避**，射频仍在 CAM/PS | **需改造**（与 T1 **互补**，见 §6） | WoW 只在系统睡眠里启用。T1 的 `s6 wifi pace` 保持。合入时 WoW 不得改 T1 的 8 ms 逃生开关 |
| **默认可生效：RX RBM 8→6** | `WifiDpProto.h` / `wifi_host_test` | 本地仍 `kRbmRxSw3=8` | **需改造** | 作者说固件代答 ARP 时 RBM=8 会 `cmnos_assert`。**不受 idle_sleep 控制**。必须单独 PR + `.310` 回归，禁止绑进睡眠大包 |
| **默认可生效：LISTEN_INTERVAL 10→1** | `wifiApplyPostConnectParams` | 本地无此行 | **需改造** | 作者承认「对功耗的影响没有测量」。会增加收 beacon 次数，可能吃掉 T1 退避收益。改为热开关，默认保持现状 |
| **默认可生效：dbglog 不全关** | `wifiSetDbglogEnable` | 本地可关全部模块 | **需改造** | 作者：全关后第一次 `VDEV_DOWN` 起固件拒 `WOW_ENABLE`。仅在即将 WoW 时保留 WMI error 日志，不要全局改默认 |
| **默认可生效：删 AWDL vdev 1** | `wifiAwdlDoStop` | 本地 AWDL 驱动独立 | **需改造** | vdev 1 残留会拒 WoW。停 AWDL 时删 peer 可吸收；须确认不破坏 `awdl=1` 日常路径（#80 仍 open） |
| **ADSP 停麦/播 + LLCC ISLAND1** | Rproc/Stage6/`configureAdspIsland` | 本地无 | **需改造** | 睡眠前停音频才能让 ADSP 睡。但 **L-19**：`coreaudiod` 有活跃流时禁 `rproc audio stop`。必须加白名单。`configureAdspIsland` 默认生效 → 改 opt-in。**#103 未修** |
| **USB 设备端停 + eUSB2/HS PHY 复位** | `Opd2515Usb.cpp` | 本地 usbcon s2idle 只停 poll（`9103c83`/`0046`） | **需改造** | 睡眠停 gadget 合理；PHY 复位是「默认可生效」。与本地 `0046` 不互斥，但不要在非睡眠路径复位 PHY |
| **BT 停 UART RX、睡眠后保持配对** | `Opd2515Bluetooth.c` | 本地无 BT s2idle | **需改造** | PWR-05。Hot-Toggle |
| **电池：睡眠中只问是否在充电** | Battery.cpp | 本地无 | **可直接吸收**（进 s2idle 路径） | 减小睡眠中断；不写 SCMI RX、不动 DDR |
| **合盖/插电唤醒、dark wake、定时唤醒** | Sensors/ThermalPower | PlatformSleep 写明 Hall **不可**在 ADSP 下电后经 QMI 读 | **需改造** | 电源键路径可吸收。Hall 在 #81 用串口模拟；真盖唤醒未测。Dark wake / WoW 默认关 |
| **GPU probe 睡眠钩** | GpuProbe +14 | 本地已有 kOff/kOn 快照（`ccae8e3`） | **需改造** | 接到本地 contract，不要第二套 GPU 睡眠状态 |
| **Boot Guard 写成功重试 5 次** | BootGuard.cpp | 无关睡眠 | **需改造** | 从睡眠 PR **拆出**；默认生效但不是功耗块 |
| **测试** | `lpm_host_test` / `wifi_host_test` / `power_host_test` | 已有同源单测 | **需改造** | 向量留下；断言改成与改号后的 API 一致。禁止用 PR 自己的输出当预期 |

### 3.2 #81 与本地 series 撞号（硬冲突表）

| 号 | 本地（已合） | PR #81 | 处置 |
|---|---|---|---|
| 0043 | AMP BG 不上 Prime sysctl | s2idle core | **#81 改号**（0047+） |
| 0044 | usbcon 息屏 250 ms poll | UFS UIC HIBERN8 | **#81 并入本地 0045 或新号** |
| 0045 | UFS `set_gated` 门 | `IOCPUSleepKernel` | **两者都留，#81 改号** |
| 0046 | usbcon s2idle 停 poll | （无） | 保留本地 |

`series` 不能按 #81 diff 末尾那三行直接追加。

### 3.3 三红线 / Hot-Toggle

- **SCMI RX**：#81 diff 未出现 `0x17610000`。LPM freeze 写的是 RSC **睡眠投票**（`0x50040` 等），不是 SCMI RX。仍须用 OPD2515 真值表核对，禁止从一加 SM8750 照抄。  
- **DDR <16.5**：#81 依赖「引导票写入睡眠票否则 DDR 自刷新为 0」。这是 **提高** 睡眠票覆盖，不是把活跃 UFS 的 MC0 打到 4.8G。与红线 2 不直接冲突；但 freeze 前必须 UFS 已 quiesce（用本地 0045 gate + #81 DBR 检查）。  
- **UFS**：#81 `0044` **有** DBR 检查，优于本地。  
- **Hot-Toggle**：`idle_sleep` 默认 0 合格。不合格的是表中「默认可生效」六项（RBM、LISTEN_INTERVAL、dbglog、AWDL 删 vdev、ADSP island、USB PHY）。

**整 PR 结论：** 禁止 squash 合入。拆成：(A) 改号后的 s2idle core + UIC HIBERN8 + IOPM 钩（PWR-03 基底，默认关）；(B) 外设 quiesce（Wi-Fi WoW/ADSP/USB/BT，PWR-05，默认关）；(C) 默认可生效的 Wi-Fi/USB 行为，各自独立、先 `.310`。

---

## 4. PR #89 `feat(power): UFS 4.0 Auto-Hibern8 + dark standby`（7 文件）

维护者已 **changes requested** 三项硬阻断。本审计同意这三项，并加上与本地 1 ms 路径的关系。

### 4.1 功能块定级

| 功能块 | 落点 | 本地 | 档 | 依据 |
|---|---|---|---|---|
| **JEDEC `ufsAh8ValidateAndEncode`** | `Opd2515PowerProto.h` | 本地 `ahitEncodeMs` **无** CAP/HCLKDIV/0xFF 拒绝 | **需改造** | 吸收校验函数；拒绝条件保留。不要用本地无校验编码器写常亮 AH8 |
| **`ufs ah8` 热开关 + `runUfsAh8`** | ThermalPower | 本地无串口命令；AHIT 只在 `ufsPowerOff` | **需改造** | 命令可吸收。**必须**：经 `sm8845_ufs.c` 串行化；写前 `UTRLDBR==0 && inflight==0 && UCRDY`；**默认不在 Stage7 自动 `runUfsAh8(true,10)`** |
| **Stage7 自动 AH8 10 ms + 自动 CL5** | `stage7AutoEnableThread`：`gDarkCl5Enable=1` + `runUfsAh8(true,10u)` | Stage7 已自动开 gov/DCVS/IFPC/C4（`opd-stage7=2` baked） | **不可用（按当前形态）** | 违反 Hot-Toggle First **和** `.310` 零回归。PWR-02 把这两行改成默认 0，热开关后再谈转正 |
| **暗屏 CPU 557 MHz 顶** `darkStandbyCpuCeiling` | PowerProto + govTick | 本地 `screenOffCeiling` ≤1200 MHz；T6 `gov_idle_backoff` 默认 **关**、只把 tick 12→80 ms | **需改造**（与 T6 **互补**，见 §6） | 557 MHz 顶是 OPP 上限，T6 是 tick 间隔。可并存。557 顶 **默认 OFF**（`pacedOff` 仍用 1200） |
| **暗屏 DDR 2-tick 回落** `darkStandbyDdrConfig` | govTickDdrAuto 在 pacedOff 把 CPU busy 清零 | 本地 UFS pre-read 仍抬 16.5G（测试断言保留） | **需改造** | 测试显示 UFS 活跃时仍 16.5G，红线 2 形式上保住。须确认 `ufsActive` 在 APFS 后台 flush 时为真，否则会把 MC0 打到 low。默认 OFF |
| **暗屏自动 C4↔CL5** `darkCl5ModeTransition` | `gDarkCl5Enable` 初值 0，但 Stage7 置 1 | 本地 CL5 经 `opd-cl5-off` / `pm idle` | **需改造** | 逻辑可吸收；**禁止 Stage7 自动置 1**。亮屏恢复 C4 失败会残留 CL5（maintainer 次要项）——补失败时不清 `gDarkCl5Applied` |
| **MDSS `dpu clkgate`** | DpuProbe：`gDispClkGateEnable=1` **默认开**；关 `mdp_cbcr` + `gcc_disp_hf_axi` | 本地 DPU 无此门控 | **不可用（按当前形态）** | maintainer 阻断四点全部成立：① 未查 DP 仍关 MDSS → 外接屏踩已关 MMIO；② `flip` 无锁 TOCTOU（L-20）；③ `direct_undo`/`reboot gbl` 不先开钟；④ 亮屏清标志过早。**−19.4 mW 不值得在修完这四项之前合** |
| **GPU 暗屏 96 ms tick / 跳过 IPS 扫盘 / 保持 MINBW** | GpuProbe | 本地 MINBW 已默认 ON（`b93c948`，`opd-gpu-minbw-off` 回退） | **需改造** | 96 ms 与跳过扫盘可吸收，默认关或并入已有 `gpu ifpc` 热开关。不要再做一套 MINBW 默认 |
| **UsbNet/BT pacedOff 拉长 poll** | UsbNet + Bluetooth | 本地 usbcon 已有息屏 250 ms（`328a435`/`960d61e`）；UsbNet 只认 `lpm_is_sleeping` | **需改造** | 把条件扩到 `buttons_is_sleep_paced()` 合理，与 T1 不冲突。Hot-Toggle 或并入现有 paced 开关 |
| **`power_host_test` AH8/Dark 向量** | 67 行新断言 | 已有 power_host_test | **可直接吸收**（测试） | 向量来自 JEDEC + 显式 CAP 真值 `0xd5c7031f`，不是自证。与生产码同头文件 |

### 4.2 三红线

- **SCMI RX**：#89 不写 `0x17610000`。CPU 顶通过已有 `cpuGovStep`/`scmiLevelAtMostKhz`。  
- **DDR**：`darkStandbyDdrConfig` 只改 `downStreakTicks=2`；UFS 活跃断言仍回 `highKbps`。**风险**在 `pacedOff` 把 CPU/GPU busy 强制 0 —— 若 `ufsActive` 漏检就会投低档。PWR-02 合入前必须读 `ddrAutoStepCpuOnly` 的 `ufsActive` 定义。  
- **UFS**：当前 `runUfsAh8` **踩红线 3**（无 DBR）。修完才能从「不可用/需改造」升到可吸收。

**整 PR 结论：** PWR-02 的正确来源。先拆出「校验 + `ufs ah8` 命令 + DBR 等待 + 默认 OFF」最小 PR；MDSS clkgate 单独、修完 L-20 再谈；Dark CPU/DDR/CL5 第三包，全部默认关。**−628 mW 只属于 AH8 这一轨**，不要把 clkgate/CL5 绑进同一默认。

---

## 5. PR #57 OLED 空闲 ULPS（22 文件）

与本地 `1c94d8a`（按键 poll 30→200 ms + AMP BG 不上 Prime）**不是同一条路径**。COMMUNITY-INTEL 已写「未含 IdleDisplay」。

| 功能块 | 落点 | 本地 | 档 | 依据 |
|---|---|---|---|---|
| **IdleDisplay 纯协议头**（mode 0/1/2、token、相机/DP 否决） | 新 `Opd2515IdleDisplayProto.h` / `.h`；`kDefaultMode=0` | **无此文件** | **可直接吸收** | 默认 OFF，符合 Hot-Toggle；51 个 host 向量在 `idle_display_cases.h` |
| **Buttons `btn idle` + 拆分 snprintf 降栈** | Buttons.cpp | 本地 Buttons 已有 pace proto（`1c94d8a`） | **需改造** | 可加命令，但必须 rebase 到带 `Opd2515ButtonPaceProto` 的树，避免把 200 ms 自适应 poll 打回去 |
| **sysctl `idle_display_*`** | HwMon | 本地 HwMon 已挂 lpm/gov_idle_backoff/遥测 | **需改造** | 名称不冲突。锁 `gIdleStatusLock` 可留。挂 `kern.opd2515.*`（L-12），不要 `CTL_HW` |
| **DPU：完整 ULPS 结果 + 跳过重复锁屏 ULPS** | DpuProbe | 本地已有 panel sleep/ULPS 电源键路径 | **需改造** | 接到现有 `opd2515_dpu_set_panel_sleep`，不要第二套 DCS 状态机 |
| **DP：仅 HPD 真激活才算占用** | Dp.cpp | 本地 Dp 存在 | **可直接吸收** | 避免底座误报占屏；与 #106 EDID 重试正交 |
| **用户态 `OPDIdleDisplayMonitor` + 偏好 JSON** | OPDUnlock | 本地 OPDUnlock 无此监视器 | **需改造** | 可吸收。缺 UniXNU#2 时「系统设置 displaysleep」不持久——PR 已声明。不要在无 UniXNU#2 时宣称「系统设置开关可用」 |
| **OPDTouchControl「显示休眠」开关** | Settings views + HidBridge | 本地 Settings 刚加三档功耗（`c8b85db`） | **需改造** | UI 可加；与 #81 `idle_sleep`、电源键息屏并列时必须文案区分：「闲置 ULPS」≠「系统睡眠」 |
| **依赖 UniXNU#2 / PR #46 锁屏设置** | PR 正文 | 本仓 `UNIXNU_COMMIT` 仍 `3af1880` | **需改造** | 内核路径（btn idle）可独立测；设置 App 持久化等 fork 合入 |

**与 #81/#89：** #57 解决「macOS 不活动关显示器 → 真 OLED ULPS」，#81 是系统睡，#89 是已熄屏后的 UFS/钟。三层可叠，但开关必须三套、默认都关。

**三红线：** 不写 SCMI、不投 DDR、不碰 UFS。栈帧 PR 自称 Buttons.o max 336 B，吸收时重跑 `driver_obj_audit`。

---

## 6. 本地 T1 / T6 与三 PR 的改动面

### 6.1 T1 Wi-Fi 服务循环退避（`2681d80`，`Opd2515Wifi.h`）

- 行为：STA down / radio off 时 200/500/1000 ms 阶梯；scan/AWDL/joining **永不**退避；`s6 wifi pace off` 回到 8 ms。  
- 默认：**开**（`paceBackoffEnabled = true`）。这是减少 **host 唤醒**，不是固件 WoW。  
- vs #81 WoW：睡眠后固件代答 ARP、魔术包唤醒。T1 在 **系统醒着** 时生效。  
- **冲突：** 无文件级覆盖，但 #81 改 `LISTEN_INTERVAL=1`、RBM、dbglog、AWDL stop 会进同一 `Opd2515Wifi.cpp`。吸收 #81 时 **禁止**改 T1 的 `kPaceIdle*` 常量和 `paceBackoffEnabled` 默认。  
- vs #89：不改 Wi-Fi 服务循环。

### 6.2 T6 调频空闲退避（`e0b77aa`）

- 行为：`kern.opd2515.gov_idle_backoff` / `freq idle on|off`；桌面空闲时 DVFS tick 12→80 ms。  
- 默认：**关**（`gGov = {}` → `idleBackoffOn=0`）。符合 Hot-Toggle；转正是阶段 1 **V5**。  
- vs #89 `darkStandbyCpuCeiling(557 MHz)`：一个改 **周期**，一个改 **OPP 顶**。可同时开。  
- **不要**为了 #89 把 T6 默认打开。  
- vs #81：LPM freeze 期间 gov 应停（#81 已 `lpm_is_sleeping` 则 return）。与 T6 兼容。

---

## 7. 建议吸收顺序（仍不改码）

1. **PWR-02 最小包（#89 的 AH8 轨）**  
   校验函数 + `ufs ah8` 命令 + **DBR/inflight/UCRDY 等待** + 默认 OFF。定时默认候选 **10 ms**（有 E3），不是本地 1 ms，也先不要 150 ms。s2idle `ufsPowerOff` 改为：若 AH8 开着则先 `AHIT=0`，再 UIC。  
2. **PWR-03 基底（#81 s2idle core）**  
   补丁改号到 0047+；IOPM 钩改号；接本地 sequencer 替换 stub；`idle_sleep`/`pm sys`/`opd-sleep-en` 默认关。电源键 IAR/EOIR 一起上。  
3. **#57 IdleDisplay 协议+`btn idle`**（与真睡眠解耦，可并行）默认 OFF。  
4. **#89 暗屏 CPU/DDR/CL5** 与 **#81 外设 WoW/ADSP/USB/BT** 分 PR，全部默认关。  
5. **#89 MDSS clkgate** 修完 L-20/DP 再单列。  
6. **#81 默认可生效 Wi-Fi 项**（RBM、LISTEN_INTERVAL）单独、先 `.310`。

不要把 #81 整包当「可直接吸收」。不要把本地 fake-sleep 或 1 ms AHIT 标成 #72 已实现。

---

## 8. 方法与限制

- Diff：`curl` PR `.diff`（#81 4675 行 / #89 772 行 / #57 2379 行），按 `diff --git` 拆文件。  
- 本地：`Opd2515Suspend.cpp`、`Opd2515UfsBlockStorage.cpp`、`Opd2515UfsProto.h`、`Opd2515Wifi.h`、`Opd2515ThermalPower.cpp`、`patches/xnu/series`、`Opd2515PlatformSleep.cpp`。  
- 未把 #81/#89/#57 分支 fetch 进本仓做 `git merge-tree`（只改 `docs/porting/`）。PWR-02 动手前应用 `git apply --check` 在改号后的 series 上复验。  
- #89 −628 mW / #81 14 次睡眠：引用 PR 正文，本审计 **未复测**，等级止于「社区 E3 声称」。合入后必须在 `OPD2515_16.0.8.310(CN01)` 重做单变量 A/B。  
- 无 `gh` CLI；PR 状态以 WebFetch + 上次 COMMIT-AUDIT 为准。
