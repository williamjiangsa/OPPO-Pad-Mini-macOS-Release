# #48 锁屏 power assertion 自动清理 —— 只读调查与落点结论

> 目标：判断在当前架构下「锁屏后自动清理 IOPMAssertion（coreaudiod 类问题）」是否有实际功耗收益，并给出该做还是不改的结论与后续落点。
> 纪律：只记录静态代码定位与逻辑推导，未做真机 E2/E3；「无收益」当前为架构级 E1/E2 推导，需在真睡眠落地后单变量 A/B 复核（见 §5）。
> 行号：`board/opd2515/package/*.cpp` 为源码行号；`patches/xnu/*.patch` 为 patch 文件行号。

## 1. #48 的真实根因（已在随行套件修复，非 assertion 问题）

- `CHANGELOG.md:15` / `README.md:41` / `docs/UPGRADE_GUIDE.md:28`：#48 由 PR [#69](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/69) 关闭，描述为「锁屏后后台音频服务异常占用 CPU 引发的发热掉电 + 解锁卡死」，修复随 `OPDUnlock` 随行包发布。
- 精确根因（`tools/tablet/OPDUnlock/OPDAudioSpinGuard.h:8-14`）：OPDUnlock Path 2B 调 `SACSwitchToLoginWindow()` 把控制台切到 UID 0（loginwindow）后，`audioaccessoryd` 退出；若此时有音频会话跨切换更新状态，`audiomxd` 的 `-[MXSessionManager audioAccessoryServerDiedCallback:]` 进入 **0ms-backoff 死循环**（`UpdateAudioState → SCDynamicStoreCopyConsoleUser`），把 `audiomxd` 钉在 ~76%、`configd` ~41% CPU 直到解锁。
- 已落地的防线（`opd-unlockd` Layer 2，`OPDAudioSpinGuard.h:16-26`，生产码 `tools/tablet/OPDUnlock/opd-unlockd.mm`，同源主机单测 `tests/unlock_host_test.cpp`）：仅在控制台 UID 0 时采样；`audiomxd` 连续 ≥2 次 ≥30% CPU 才 `SIGSTOP`；`touch_release` / 控制台转 UID≠0 / 启动自愈 / 退出，四处无条件 `SIGCONT` + PID 复核。

结论一：#48 的掉电本质是**用户态 busy-loop 烧 CPU**，不是「一条 IOPMAssertion 卡住了睡眠」。它已在 `OPDUnlock` 用 SIGSTOP 停转修好（停转进程也会随之释放其音频 assertion）。这是一条已交付的用户态修复，不是内核侧可继续加的东西。

## 2. 关键架构事实：当前「没有真睡眠」

- 平台睡眠体是桩：`Opd2515Suspend.cpp:77-107` 的 `opd2515_enter_platform_sleep()` 直接 `return 0`，注释明示「Phase C does NOT idle the SoC」，需 LPM/PSCI（patch 0014）替换并 `opd2515_suspend_set_platform_live(1)` 才是真 s2idle。
- `gPlatformLive` 默认 0（`Opd2515Suspend.cpp:55`）→ `runGoLocked()` 走 FAKE 分支（`Opd2515Suspend.cpp:210-217`）：`prepare/off → 立即 resume`，并不会挂住、也不会真正下电。
- 总开关默认关：`Opd2515Suspend.cpp:50-51` 的 `opd-sleep-en=0`；`sleepInterest()` 仅当 `gSleepEn!=0` 才 `queueCmd(kCmdGo)`（`Opd2515Suspend.cpp:123-125`），`tryRegisterInterest()` 在未开启时直接 return（`Opd2515Suspend.cpp:138`）。即默认路径连 sleep/wake interest 都不挂。

## 3. 内核里 IOPMrootDomain 的三处消费者（均非「按 assertion 决定硬件下电」）

- 伪造用户活动：`Opd2515TouchHid.cpp:959-964` `reportPmUserActivity()` → `pm->requestUserActive()`，`gKeepaliveSec=45`（`:931`）每 45s 阻止空闲断显/入睡。
- 热压力广播：`Opd2515ThermalPower.cpp:858-870` `notifyIopmThermal()` 用 `getPMRootDomain()` 只是 `systemPowerEventOccurred()` 上报 thermal warning，不参与 sleep 门控。
- 睡眠 interest：`Opd2515Suspend.cpp:117-134` `sleepInterest()`（默认关）。

## 4. 为什么现在清 assertion 无功耗收益（核心论证）

1. **熄屏省电走的是直接硬件拆解，不查 assertion。** `Opd2515Buttons.cpp:281-287` 在 screen-off 时逐一 `touch/DPU panel/sensors/penchg/torch/camera/DP` 直接下电或降频；CPU 侧 `Opd2515PowerProto.h:681` `screenOffCeiling()` 把 paced screen-off ceiling 压到 ≤1.2GHz、Stage 7 打开 PSCI C4 idle（`patches/xnu/0014`）。这些路径的触发条件是 `opd2515_buttons_is_screen_off()` / `is_sleep_paced()`，**与 IOPMAssertion、macOS 睡眠态无任何耦合**。
2. **板子自己那条「防睡眠」已经主动撤掉。** screen-off 时 `Opd2515Buttons.cpp:271` `opd2515_kbd_set_keepalive(0u)` 关闭 45s `requestUserActive` 脉冲（screen-on 再 `:296` 恢复）。也就是说锁屏后内核本来就不再伪造用户活动，OS 侧「板子故意不让睡」已解除。
3. **没有真睡眠 = 没有可被 assertion 挡住的功耗塌缩。** §2 已证：默认连 interest 都不挂；即便 `opd-sleep-en=1`，`enter_platform_sleep` 仍是桩、`platform_live=0` → FAKE sleep 立即 resume。因此无论 coreaudiod/其它用户态进程持有多少 assertion，都不会改变当前熄屏 mW —— 断言只是让 `IOPMrootDomain` 不进入软件睡眠态，而该睡眠态在本板当前不映射到任何硬件掉电。
4. **残留熄屏功耗来源不是 assertion。** `docs/orchestration/power-survey.md:8`（`FAQ_AND_RECOVERY.md` 同）记录断充息屏 1291–1550 mW、目标 CL5/SS3 <800 mW；`power-survey.md:343` 列出息屏仍有周期功耗的真实入口是 USB 网络/console 轮询（`Opd2515UsbNet.cpp:85/105`、`patches/xnu/0006 ...:1792/1816`）、GPU 服务 tick、penchg 轮询等，靠 0043/console+UsbNet 分档节流（本 worker 已交付的 `board/opd2515/patches/xnu/0043-...patch` 已并入 series）与 CL5/SS3 深睡推进，**同样与用户态 assertion 无关**。

结论二：在「没有真睡眠」的当前架构下，锁屏自动清 assertion 对功耗**无正收益（≈0 mW）**；强行在内核加「忽略/丢弃其它进程 assertion」的机制，既无收益、又要与 Apple `IOPMrootDomain` 语义对抗、并可能踩 `AGENTS.md` 的 L-19（活跃音频流时禁 `rproc audio stop`）与 L-12（动态 sysctl 必须挂 `kern.*`）雷区。故本轮 C **不改内核代码**。

## 5. 该项应落到 `opd-sleep-en=1` 真睡眠链路（属主：D / `Opd2515Suspend.*`，本 worker 禁改）

真正让 assertion 变「有价值」的前提是 §2 的桩被替换为真实 PSCI SS3 + `platform_live=1`。届时 macOS 会经 sequencer 驱动一次真 s2idle，一条滞留的用户态音频/显示 assertion 会**否决 `kIOMessageSystemWillSleep` 传播 → 整次 suspend 不发生 → 显著掉电**。建议的落点：

- 控制点在 suspend 门，而非「强删他人 assertion」。在 `sleepInterest()` 收到 `SystemWillSleep` 后、`queueCmd(kCmdGo)` 前，加一条 `opd2515_should_suspend()` 谓词：
  `screen_off == 1 && platform_live == 1 && !whitelist_active()` 才放行 `suspend_go()`；否则按非白名单 assertion 也不阻塞（即「忽略非白名单用户态 keepalive」），但只对**白名单**保留 stay-awake。
- 白名单（与任务一致）：
  - 活跃音频流：存在 `coreaudiod`/`audiomxd` 的活跃 Speaker 客户端时不清、不睡（复用 §1 的 `AudioSpinGuard` 停转思路与 `daily_workload.py` 的 `parse_assertions_summary`；严禁对活跃音频流 `rproc audio stop`，见 L-19）。
  - 外接供电/充电：`Opd2515Battery.cpp:626-635`（`charging`/`ext`）与 `:973-987`（`usbOnline`/`vbusMv`/`ibusMa`）为现成信号，插电场景不强制清理/休眠。
- 默认与回退（遵守 AGENTS §3 Hot-Toggle First）：以既有 `opd-sleep-en` 为总门（默认 0）；assertion-override 子开关首轮默认 OFF，串口/`kern.*` sysctl 热验证（严禁 `CTL_HW`，L-12）稳定后再设默认；CL5/SS3 未真机验稳前不进默认路径。
- 机制取舍：优先「内核谓词 + 白名单」（不改动 IOPMAssertion 语义、不与 Apple PM 抢方向盘）；若确需让 OS 在有无关 assertion 时仍下发睡眠，才评估 XNU 侧 hook —— 那会新增 patch、必须与 worker E 的 `board/opd2515/patches/xnu/series` 协调，本 worker 不自行改 series。
- 验证要求：真睡眠落地后，用 `scripts/daily_workload.py diff <base> <curr> --strict` 做单变量 A/B（前置态 `gpu_dcvs/gpu_ifpc/ddr_auto/freq_gov` 一致），并核 `pmset -g assertions` 在锁屏窗口的 `Speaker` 客户端与 suspend 实际发生率，才能把本结论从 E1/E2 升为 E3。

## 6. 给指挥部/后续 owner 的处置建议

- 本 #48 剩余工作应从「C 的独立内核 assertion 清理」重定义为「D 的 `opd-sleep-en=1` suspend 门内白名单清理」；在真睡眠落地前该子项对功耗无收益，建议标为 design-delivered / 随 D 的 §5 一并实现，不单开 C 侧内核 PR。
- 路线图把「assertion 自动清理」挂到 #48 名下，实际混装了两件事：(a) audiomxd CPU 自旋（真功耗因，已在 `OPDUnlock` PR #69 修复），(b) 真·IOPMAssertion 清理（仅在有真睡眠后才有意义）。二者都不需要 C 现在再改内核。
- 本轮 C 仅新增本只读分析文档，未改动任何内核/驱动/patch/series；`Opd2515Suspend.*`、`Opd2515SleepForensics*`、`Opd2515Rtc.cpp`、`Opd2515GpuProbe.cpp`、显示驱动、`patches/xnu/series` 均未触碰。
