# 指挥部运行报告 · 两份深度调研都完成了。先给结论，再给对比和可落地的优化路线。

| 项 | 值 |
|---|---|
| 运行 ID | `orch_my0ppjl9_fyvtpk` |
| 项目 | OPPO-Pad-Mini-macOS-Release |
| 状态 | 已完成 |
| 开始 | 2026-12-23T22:36:31.725Z |
| 结束 | 2026-12-24T00:00:19.485Z |
| 耗时 | 84 分钟 |
| 指挥官 | claude / fable |
| 指挥官唤醒 | 34 / 140 次 |
| 工人任务 | 30 / 160 个 |
| 合并顺序 | B → D → E → C → A |

## 本次目标

两份深度调研都完成了。先给结论，再给对比和可落地的优化路线。

## 结论

**有成熟方案，而且几乎是为你量身定做的。** onepluspad-2pro-macos 已经实现了完整的深度睡眠（macOS sleep → 高通 s2idle 映射，睡眠时 CX 电源域断电、内存自刷新，实测 60 秒睡眠中 CX 断电时间占比 98–99%），而且它的睡眠框架本身就是从 UniXNU-xiaomipad8pro（piano）移植来的第二次复用——**这套代码从设计上就是为跨机型移植准备的**，板级参数集中在 board.toml、算法写成可主机测试的纯头文件。OPPO-Pad-Mini 作为同属 UniXNU 生态的骁龙 8 系平台，是天然的第三个移植目标。

## 两个项目的功耗现状对比

| | OPPO-Pad-Mini (v0.5.2) | onepluspad (v0.14.1) |
|---|---|---|
| 睡眠本质 | **没有睡眠状态**。熄屏只是外设节流+面板休眠，内核甚至每 45 秒伪造用户活动阻止 macOS 入睡（`Opd2515TouchHid.cpp:931`） | 完整 s2idle：停核→引导核低频轮询唤醒源→时钟回拨→全驱动 resume |
| 熄屏持续功耗 | **1291–1550 mW**（`FAQ_AND_RECOVERY.md:25`），路线图目标 <800 mW | 睡眠时 CX 塌缩+DDR 自刷新（未公布 mW 数，但塌缩占比 98–99%） |
| 折算一晚掉电 | 8 小时掉 **33–40%**（31Wh 电芯） | 预期接近原厂待机量级 |
| CPU idle | PSCI C4/CL5/SS3 **代码已有**（patch 0014），但默认 WFI，自动最多 C4，CL5/SS3 只能手敲串口 | ret+cl5 日常启用，ss3 用于系统睡眠，含延迟 hold API 和误判修复 |
| 驱动电源模型 | 各驱动各自为政的 screen-off 回调 | 统一两态 kOff/kOn 契约（`Sm8750PowerContract.h`）+ sleep cancel 协议 |
| 唤醒源 | 不适用（没睡） | 电源键+合盖（USB/音量/键盘已实现未默认开；定时唤醒未支持） |
| 可观测性 | 很好：`lpm stats` 已能读 RPMh aosd/cxsd/ddr 驻留 | 很好：SMEM sleep_stats 解码 + PMIC SDAM 跨复位睡眠取证 |

值得注意的巧合：**两边的 PSCI 状态参数几乎相同**（CL5 都是 `0x01000054`，SS3 一个 `0x0200b354` 一个 `0x0200c354`），OPPO 的 patch 0014 已经实现了 OSI last-man 协调、降级逻辑——相当于 onepluspad 的 0061 补丁的等价底座已经在了。**差的不是 cpuidle，而是从"cpuidle"到"系统睡眠"的整条路**。

## 差距的主体（OPPO 侧缺什么）

1. **没有 suspend 路径**：全仓库没有全局下电序列，只有 AWDL 一处监听 sleep 消息；
2. **周期性唤醒源遍地**：按键轮询 30ms、governor tick、USB 网络/串口轮询——只要有线程 10ms 内要醒，SS3 永远进不去；
3. **RPMh sleep set 没清理**：DDR/CX 的票没有睡眠撤回机制（这是 onepluspad 从 0.6.0 到 0.8.0 花三个大版本啃下来的核心）；
4. **一个 OPPO 特有死结**：硬件红线"DDR 带宽 <16.5GB/s 会破坏 UFS/APFS 哈希"（`HARDWARE_REFERENCE.md:16`）。onepluspad 的解法正好对症——真睡眠前 UFS 先 suspend/quiesce（Auto-Hibern8 + native-ufs-suspend），睡着后没有任何 IO，低带宽就不再危险；现在的 `ufsPreReadDdrBoost()` 运行时抬带宽只是亮机状态的补丁。

## 建议的优化路线（按收益/风险排序）

**阶段 A：纯策略优化，不碰睡眠，1–2 个版本可出货**
- **后台/utility 任务不上超大核**（onepluspad 0.12.2，单项收益最大：满载 16→9W，空闲 5.7→4.6W，纯调度策略，任何 AMP 骁龙平台适用）；
- 调频限速改非对称 **500µs 升 / 5ms 降**（onepluspad 实测调频写入 -95%，空载 -15.8%）+ "交互地板只给运行中的核"；
- 把已实现但默认关的东西开到位并实测：CL5 自动启用、GPU IFPC/MINBW 默认开、`pm idle cl5/ss3` 的真实 `sleep_mw` 和 `lpm stats` 驻留率（仓库里至今没有 CL5/SS3 能否真正进入的记录——先回答这个问题）；
- 治理周期唤醒源：按键轮询改 SPMI 中断、息屏后停 USB 网络/console 轮询、锁屏后 assertion 自动清理（#48 的 coreaudiod 类问题）。

**阶段 B：观测先行（移植 onepluspad 的 #28/#29）**
- PMIC SDAM 睡眠取证（跨复位保留 elapsed/poll_count/唤醒原因）+ 每次 suspend 前后打印 SMEM sleep_stats——没有这两样，后面每次失败都是黑砖无从排查。OPPO 的 `lpm stats` 已有一半基础。

**阶段 C：s2idle 骨架移植（0062 补丁 + 电源契约）**
- macOS sleep → 停核+引导核轮询的主流程、两态 kOff/kOn 驱动契约、sleep cancel 协议、**看门狗改由 PMIC RTC 闹钟喂**（CX 塌缩后 CPU 定时器中断到不了 SoC，这是 onepluspad 踩过的最典型的坑）；唤醒源先做电源键+霍尔合盖。目标：先让"睡眠能醒"。

**阶段 D：RPMh 票清理到 CX 真塌缩**
- 撤回引导链幽灵 BCM 票、无主 ARC 唤醒重投 xo.lvl、SoCCP 总线路径保持、IPCC 门铃排空、UFS suspend 解 DDR 死结、mmcx 保留换显示能醒。这是工作量主体——onepluspad 用了三个大版本，但它的 13 条踩坑清单（都有对应补丁）能让你少走大部分弯路。

**两个移植风险要先验证**：① onepluspad 跑在 Gunyah hypervisor 之下，其 cpuidle 逻辑围绕"vCPU 主动投 CPU_SUSPEND"设计；OPD2515 经 GBL/UEFI 启动，hypervisor 环境是否相同需要先确认（OPPO patch 0014 的 OSI 逻辑能工作说明 PSCI 固件接口在，但 SS3 从未实测）。② SS3 state id 两平台有差异（`b354` vs `c354`），参数必须从 OPD2515 自己的 Linux DT 真值取（OPPO 已经这么做了，`capture/live.dts`）。

量化预期：做完 A+B 大概能从 1291–1550 mW 压向路线图的 ~800 mW（8 小时掉 ~20%）；"一晚掉电 <5%"（~197 mW）必须走完 C+D 的真睡眠。

请你开始理解上面的任务，并安排工人开始优化这部分逻辑，请让工人逐个完成优化，确保电池使用能够优化更多。将工人的内容最后合并到一起。

## 工人通道

| 通道 | CLI / 模型 | 分支 | 派活 | 汇报 | 异常汇报 | 用时 | 最终状态 | 已合并 |
|---|---|---|---|---|---|---|---|---|
| A | cursor / composer-2.5 | `sh/orch/orch_my0ppjl9_fyvtpk/A` | 8 | 9 | 0 | 6 分钟 | 空闲 | 是 |
| B | claude / opus | `sh/orch/orch_my0ppjl9_fyvtpk/B` | 4 | 4 | 0 | 65 分钟 | 空闲 | 是 |
| C | opencode / aliyun/auto | `sh/orch/orch_my0ppjl9_fyvtpk/C` | 6 | 6 | 0 | 64 分钟 | 空闲 | 是 |
| D | cursor / cursor-grok-4.6-high | `sh/orch/orch_my0ppjl9_fyvtpk/D` | 11 | 12 | 1 | 40 分钟 | 空闲 | 是 |
| E | opencode / strata/qwen4-35b-a3b-balanced-q8 | `sh/orch/orch_my0ppjl9_fyvtpk/E` | 1 | 2 | 0 | 1 分钟 | 空闲 | 是 |

## 改动文件

| 文件 | 增加行 | 删除行 |
|---|---|---|
| board/opd2515/package/Opd2515ButtonPaceProto.h | 148 | 0 |
| board/opd2515/package/Opd2515Buttons.cpp | 255 | 14 |
| board/opd2515/package/Opd2515DisplayProto.h | 86 | 0 |
| board/opd2515/package/Opd2515DpuProbe.cpp | 60 | 0 |
| board/opd2515/package/Opd2515GpuProbe.cpp | 148 | 17 |
| board/opd2515/package/Opd2515Lpm.cpp | 167 | 9 |
| board/opd2515/package/Opd2515Lpm.h | 22 | 0 |
| board/opd2515/package/Opd2515LpmProto.h | 152 | 1 |
| board/opd2515/package/Opd2515NetProto.h | 135 | 0 |
| board/opd2515/package/Opd2515PlatformSleep.cpp | 444 | 0 |
| board/opd2515/package/Opd2515PlatformSleep.h | 46 | 0 |
| board/opd2515/package/Opd2515PlatformSleepProto.h | 317 | 0 |
| board/opd2515/package/Opd2515PowerContract.h | 98 | 0 |
| board/opd2515/package/Opd2515PowerProto.h | 28 | 5 |
| board/opd2515/package/Opd2515Rtc.cpp | 98 | 1 |
| board/opd2515/package/Opd2515SchedProto.h | 174 | 0 |
| board/opd2515/package/Opd2515SleepForensics.cpp | 412 | 0 |
| board/opd2515/package/Opd2515SleepForensics.h | 53 | 0 |
| board/opd2515/package/Opd2515SleepForensicsProto.h | 351 | 0 |
| board/opd2515/package/Opd2515Suspend.cpp | 394 | 0 |
| board/opd2515/package/Opd2515Suspend.h | 43 | 0 |
| board/opd2515/package/Opd2515SuspendProto.h | 363 | 0 |
| board/opd2515/package/Opd2515ThermalPower.cpp | 49 | 16 |
| board/opd2515/package/Opd2515TouchHid.cpp | 22 | 1 |
| board/opd2515/package/Opd2515UfsBlockStorage.cpp | 194 | 0 |
| board/opd2515/package/Opd2515UfsProto.h | 189 | 0 |
| board/opd2515/package/Opd2515UsbNet.cpp | 177 | 6 |
| board/opd2515/package/Opd2515WifiAwdl.cpp | 42 | 1 |
| board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch | 93 | 2 |
| board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch | 131 | 21 |
| board/opd2515/patches/xnu/0043-opd2515-sched-bg-no-prime-sysctl.patch | 131 | 0 |
| board/opd2515/patches/xnu/0044-opd2515-usbcon-screen-off-pacing.patch | 59 | 0 |
| board/opd2515/patches/xnu/0045-opd2515-ufs-s2idle-gate.patch | 112 | 0 |
| board/opd2515/patches/xnu/0046-opd2515-usbcon-s2idle-gate.patch | 102 | 0 |
| board/opd2515/patches/xnu/series | 4 | 0 |
| board/opd2515/scripts/build-opd2515-drivers.py | 9 | 0 |
| docs/orchestration/POWER_TUNING.md | 131 | 0 |
| docs/orchestration/assertion-cleanup-48.md | 53 | 0 |
| docs/orchestration/power-survey.md | 346 | 0 |
| installer/build/fetch_sources.py | 159 | 30 |
| installer/build/fragments/cmdline.txt | 1 | 0 |
| installer/build/fragments/installer.config.fragment | 106 | 0 |
| installer/build/gki.py | 135 | 10 |
| installer/build/initramfs/init | 103 | 0 |
| installer/build/pack.py | 111 | 10 |
| installer/build/userspace.py | 116 | 9 |
| installer/pins/sources.pins | 37 | 10 |
| scripts/preflight_audit.py | 14 | 0 |
| tests/btn_pace_host_test.cpp | 295 | 0 |
| tests/lpm_host_test.cpp | 67 | 1 |
| tests/net_suspend_host_test.cpp | 139 | 0 |
| tests/platform_sleep_host_test.cpp | 321 | 0 |
| tests/power_host_test.cpp | 50 | 9 |
| tests/sched_amp_host_test.cpp | 216 | 0 |
| tests/sleep_forensics_host_test.cpp | 253 | 0 |
| tests/suspend_host_test.cpp | 435 | 0 |
| tests/test_installer_build_manifest.py | 103 | 22 |
| tests/ufs_suspend_host_test.cpp | 188 | 0 |

## 指挥官总结

### 总体执行情况
按调研给出的 A→B→C 路线推进：A 阶段（纯策略优化）与 B 阶段（观测先行）全部落地；C 阶段完成 s2idle 骨架——统一电源契约、全局 suspend 序列器、六个驱动适配和平台睡眠主流程，整条睡眠链路放在三层 boot-arg 门控后面默认关闭（SS3 从未实测，默认不冒险）；D 阶段完成了 UFS/DDR 死结解法和部分观测地基。合并过程中 series 文件因多通道各自新增补丁行先后冲突四次，均已消解；最终合并验证（A 收尾轮，零修复）：九套主机单测（ASan/UBSan、-Werror）9/0 全绿、python 单测 21 项 OK、补丁系列一致、无冲突残留、工作树 clean。内核全量构建与一切真机行为未验证（本机无 arm64e 工具链、无设备）。

### 新增功能
- **电源契约与 suspend 序列器**：两态 kOff/kOn 契约（Opd2515PowerContract.h，prepare 可拒绝、cancel 逆序回滚、失败记账）、可主机测试的状态机（Opd2515SuspendProto.h）、串口 pm suspendlist / pm suspend dryrun / pm sleep status。
- **六个驱动接入契约**：GPU（prio 10）、DPU 面板（20）、USB 网络 / USB console / AWDL（40）、UFS（50）。UFS off()=IO 门+排空+Auto-Hibern8/DME_HIBER_ENTER，超时即回滚，绝不半静默。
- **平台睡眠主流程**（Opd2515PlatformSleep）：macOS IOPM sleep → 驱动 off 链 → 引导核 100–200ms 轮询电源键+霍尔合盖 → 其余核自然落入 idle 由既有 OSI last-man 投 CL5/SS3 → 唤醒回滚。门控 opd-sleep-en / platform_live / opd-ss3-en 默认全关：默认态下假睡全回滚、不会挂死，真机验证通过后置 1 即启用。
- **跨复位睡眠取证**：PMIC SDAM 0xac–0xb7 三 cell 记录（阶段标记/elapsed/poll_count/唤醒原因，带校验和、外来数据拒写），串口 pm forensics。
- **SMEM sleep_stats 解码**：lpm sleepstats 按子系统打印睡眠计数与驻留（item/pid 槽位标注待真机核对）。
- **CL5 观测**：lpm idle 输出 enter/try/abort/降级计数，首次能直接回答『CL5 到底进没进去』。
- **btn irqinfo**：零写入的 PMIC 中断现状取证命令。

### 修改与优化
- **调度（最大单项收益）**：BG/UT/tg_background 不上 Prime 簇（E→P 禁 spill/steal），P→E 对降级线程 free_spill 反滞留；boot-arg+sysctl 可回退（patch 0033/0043）。参考机型同改动实测满载 16→9W、空闲 5.7→4.6W。
- **CPU 调频**：降频迟滞 84ms→408ms（升频仍 12ms）、同 OPP 跳过 SCMI 写入（参考实测写入 -95%）、UI floor 只给 busy≥5% 的域（空闲 Prime 不再被触摸抬频）。
- **默认开启**：opd-stage7=2 成默认（governor/GPU DCVS/IFPC/C4 75s 后自启）、CL5 自动启用（9144µs 阈值取本机 DT 真值）、GPU MINBW 默认开并修复其与 DCVS 对打。各有独立回退 boot-arg。
- **周期唤醒源**：按键息屏轮询 30→200ms（最坏唤醒延迟 245ms，空闲唤醒 -85%）；USB 网络/console 息屏降速；真睡眠时经契约彻底停轮询。
- **UFS/DDR 死结**：睡前 hibern8 + run_cmd_slot 层 IO 门（0045 补丁，连 RootWindows 直读也拦住），顺序不变量『UFS 先睡带宽后降、带宽先升 UFS 后醒』，16.5GB/s 红线在睡眠中不再构成约束。
- **#48 结论**：根因是 OPDUnlock 切 UID 后 audiomxd 自旋，已由 PR #69 修复；无真睡眠架构下 assertion 清理无额外收益，分析存档 docs/orchestration/assertion-cleanup-48.md。
- **文档**：docs/orchestration/POWER_TUNING.md（boot-arg/串口命令总表+真机验证 checklist）、power-survey.md（功耗代码地图）。

### 验证结果
- 最终合并态（收尾轮，零修复）：九套主机单测全部编译运行通过——power、lpm、suspend(12/12)、ufs_suspend(13/13)、net_suspend(7/7)、sleep_forensics、platform_sleep、btn_pace、sched_amp（clang++ -O2 -Werror + ASan/UBSan 全干净）。
- python unittest：test_unixnu_kernel_patches + test_license_compliance 21 项 OK（2 项因 work/UniXNU 未 checkout 属预期 skip）。
- 两个构建脚本 py_compile 通过；series 0043–0046 各一次升序、四补丁在盘、全仓无冲突标记；新补丁均经 patch -p1 干净应用验证；最终工作树 clean。
- **未验证**：内核全量构建（需 arm64e macOS 26C5035r 工具链）、真 XNU 树补丁应用、以及一切真机行为——CL5/SS3 实际驻留、RTC alarm PON 位、SMEM 槽位、实际 sleep_mw 均待真机，步骤已写入 POWER_TUNING.md checklist。

### 替你做的决定
- **按键改 PMIC 中断放弃，改自适应轮询**：缺 SPMI PIC 基址、GIC SPI 号、PDC 映射三项事实，唯一已知可写目标是硬复位控制器（写错即砖），风险收益不成比例；留 btn irqinfo 取证为下次铺路。
- **睡眠链路默认全关**：opd-sleep-en/opd-ss3-en 默认 0。SS3 从未实测，第一次真机必须手动开启并带串口——宁可默认不生效也不冒黑砖风险。
- **停核不用 CPU 热插拔**：PSCI 重上核在本板未验证，改用『驱动全关→核自然 idle→last-man 深睡』，只是 idle 的核一定回得来。
- **看门狗结论推翻调研假设**：证据显示本启动路径 APSS 看门狗未武装、XNU 睡眠看门狗已被 board.toml 关闭，不需要 PMIC RTC 喂狗；仍保留 RTC alarm 兜底代码（其 PON 使能位标注待真机核对）。
- **75s stage7 稳定窗口不缩短**：无证据支持 30s，撞 USB quirk 与 GMU FEATURE_CTRL 时序的风险大于收益。
- **GPU 睡眠不用 PREPARE_SLUMBER**：该原语拆 GMU 后契约内无法恢复，改用 IFPC 的 OOB_GPU_CLEAR。
- **补丁编号冲突自行裁决**：两个 0043 冲突时调度保 0043、usbcon 改 0044，后续顺排 0045/0046。

### 各工人表现
- **A**：9 个任务——单测对齐、scmiFastSet 同源化、三轮构建脚本/preflight 接线、Suspend 接线、冒烟与两轮收尾合并验证。全部一次通过，两次主动解掉 series 冲突；短平快非常可靠。
- **B**：5 个任务——调度器 no-prime（穷举断言防饿死）、按键中断评估+自适应轮询、SDAM 取证（偏移占用表极扎实）、平台睡眠主流程（推翻看门狗假设的论证是本次质量最高的交付）。无返工；一次指令因面板判其忙被忽略（非其过失）。
- **C**：6 个任务——开局调研地图、USB/console 息屏降速（该任务耗时约为其中位的 3 倍）、#48 调查（正确地以不改代码收尾）、POWER_TUNING.md（逐项对码核实）、两轮合并验证。产出可靠、节奏偏慢。
- **D**：9 个任务——调频非对称、CL5 自动启用、GPU MINBW、SMEM sleepstats、契约+序列器、GPU/DPU 适配、UFS 两轮（主动发现并堵死 RootWindows 旁路）、series 冲突消解。产出量最大、寄存器级依据最全，无返工，一次合并冲突由其本人消解。
- **E**：1 个任务——补丁改名，精确执行并主动预警合并冲突位置；本次机械类活太少。
- 冲突情况：series 文件先后冲突四次（B/C/D/E/A 多方新增补丁行），均已消解，终态经补丁一致性单测确认。

### 遗留与后续
1. **真机验证是下一步全部前提**：按 POWER_TUNING.md checklist——先基线功能，再 lpm idle 看 CL5 驻留，实测熄屏 sleep_mw 对比 1291–1550mW；opd-sleep-en=1 实验前备好串口与 EDL 救砖，开 opd-ss3-en 前先在 CL5 轮询降级模式下验证『睡眠能醒』。
2. **RPMh 投票审计（lpm votes）未做**：派发时被面板忽略后未重试——它是阶段 D 撤票工作的观测前提，建议下次运行首先补上。
3. **阶段 D 主体未动**：幽灵 BCM 票撤回、xo.lvl 重投、IPCC 门铃排空、mmcx 保留，需真机迭代，可对照参考机型的 13 条踩坑清单移植；platform_live 置 1 的真睡门控也在此阶段闭环。
4. 待真机核对：SS3 投递、RTC alarm PON 使能位、SMEM item/pid 槽位、SDAM 0xac–0xb7 virgin 假设。
5. 唤醒源仅电源键+合盖；USB/键盘/定时唤醒未做。
6. 需在 arm64e macOS 26C5035r 环境跑一次 build-opd2515-drivers.py 与 Gate C 全量（preflight_audit.py），确认 KITS 同步与新 .o（Suspend/SleepForensics/PlatformSleep）可编链，并在真 XNU 树上 git am 全套补丁确认干净应用。

---

本报告由 Session Hub 指挥部在运行结束时自动生成于 2026-12-24T00:00:19.485Z。
表格里的数字来自运行自己的事件日志，「指挥官总结」一节由指挥官撰写。