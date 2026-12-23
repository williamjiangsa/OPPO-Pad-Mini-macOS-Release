# OPPO Pad Mini 功耗代码只读定位扫描

> 目标：为后续发热、功耗、掉线、卡顿类 PR 提供源码导航。本文只记录静态代码定位与默认状态，不代表已完成 E2/E3 实机根因验证。  
> 注意：`board/opd2515/patches/xnu/*.patch` 中的行号是 patch 文件行号，不是最终 XNU 源码行号。

## 0. 背景与当前状态速览

- `docs/FAQ_AND_RECOVERY.md:20`：断充持续息屏历史功耗已从早期约 `2028 mW` 降到 `1291–1550 mW`，路线目标仍为 `CL5/SS3 < 800 mW`。
- `board/opd2515/board.toml:234`：boot-arg 包含 `usbcon=1`，串口 console 默认启用。
- `board/opd2515/board.toml:250`：boot-arg 包含 `opd-stage7=2`，触发 Stage 7D.4 自动开启部分策略。
- `board/opd2515/package/Opd2515ThermalPower.cpp:12`：CPU governor 与 active thermal throttling 设计为默认 OFF，通过命令或 Stage 7 auto-enable 打开。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2337`：`gStage7BootLevel` 保存 boot-arg level。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2338`：`stage7AutoEnableThread()` 等待 75s 后自动激活 Stage 7 policy。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2343`：auto-enable 打开 `thermGovOn`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2344`：auto-enable 打开 `freqGovOn`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2346`：auto-enable 打开 GPU DCVS。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2348`：level `>=2` 时 auto-enable 打开 GPU IFPC。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2349`：level `>=2` 时 auto-enable 设置 PSCI idle mode 为 C4。

## 1. CPU 调频器（governor）入口、周期、升/降频 rate-limit 常量

### 入口、周期与默认状态

- `board/opd2515/package/Opd2515ThermalPower.cpp:7`：说明 12ms dynamic CPU governor，包含 UI Floor Boost、Prime boost，且 governor 本身默认 OFF。
- `board/opd2515/package/Opd2515ThermalPower.cpp:448`：`gGov.runRequested` 控制 governor 线程是否运行。
- `board/opd2515/package/Opd2515ThermalPower.cpp:450`：`gGov.freqGovOn` 控制动态 CPU frequency scaling。
- `board/opd2515/package/Opd2515ThermalPower.cpp:451`：`gGov.thermGovOn` 控制 thermal ceiling、shell gears、shutdown guard。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1082`：governor tick 中仅当 `freqGovOn != 0` 才执行动态 SCMI CPU 调频。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1148`：`govThreadMain()` 为 CPU governor 主线程。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1158`：`assert_wait_timeout(..., 12u, NSEC_PER_MSEC)`，12ms tick。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1173`：`ensureGovThreadStarted()` 负责启动/维持 governor 线程。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1182`：`kernel_thread_start(govThreadMain, ...)`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1192`：只有 `freqGovOn` 或 `thermGovOn` 等开关仍有效时 governor 线程继续运行。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1901`：`freq gov on` 串口/控制台热开关。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1902`：`freq gov off` 串口/控制台热开关。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2366`：启动初始化时明确注释 governor 本身默认 OFF，`turboOn=1` 只是为后续 hot-toggle 准备。

### SCMI 域、频率 floor 与 boost 配置

- `board/opd2515/package/Opd2515PowerProto.h:198`：`kScmiMaxDomains = 2u`，当前只有 Perf/Prime 两个 SCMI domain。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:2`：板级核分布为 `6x Perf cpu0..5` + `2x Prime cpu6..7`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:869`：per-domain governor 配置初始化入口。
- `board/opd2515/package/Opd2515ThermalPower.cpp:874`：`headroomPct = 145u`，活跃/触摸时目标利用率 headroom。
- `board/opd2515/package/Opd2515ThermalPower.cpp:875`：`uiFloorIdx` 选择至少 `1651200 kHz` 的频率等级。
- `board/opd2515/package/Opd2515ThermalPower.cpp:876`：`yieldFloorIdx` 选择至少 `1267200 kHz` 的压力让行 floor。
- `board/opd2515/package/Opd2515ThermalPower.cpp:879`：`allowBoost = (d == 1u)`，只允许 Prime domain 使用 3.53–3.80 GHz boost。
- `board/opd2515/package/Opd2515ThermalPower.cpp:881`：`nonTouchSmooth = false`，非触摸平滑 ramp 默认 OFF。
- `board/opd2515/package/Opd2515ThermalPower.cpp:883`：`nonTouchMaxUpStep = 2u`，仅在 `nonTouchSmooth` 打开时限每 tick 最多上升 2 个 OPP。

### 升频、降频、热保护 rate-limit

- `board/opd2515/package/Opd2515PowerProto.h:387`：`kThermalRiseGuardDeciC = 800`，即 80.0C 触发升频 slew guard。
- `board/opd2515/package/Opd2515PowerProto.h:388`：`kThermalRiseMaxStep = 2u`，高于 80.0C 时每 12ms tick 最多上跳 2 个等级。
- `board/opd2515/package/Opd2515PowerProto.h:665`：`kCpuGovQuietTicks = 7u`，普通降频前需约 84ms quiet hold。
- `board/opd2515/package/Opd2515PowerProto.h:674`：`nonTouchSmooth` 字段，默认 false；开启后非触摸升频受 step limit 约束。
- `board/opd2515/package/Opd2515PowerProto.h:676`：`nonTouchMaxUpStep` 字段，默认语义为 2。
- `board/opd2515/package/Opd2515PowerProto.h:697`：`cpuGovStep()` 为 CPU 调频核心决策函数。
- `board/opd2515/package/Opd2515PowerProto.h:709`：`shutdownLatched` 时把目标等级直接压到 0。
- `board/opd2515/package/Opd2515PowerProto.h:717`：Prime boost 条件：`allowBoost`、非 smooth、`pressure == 0`、busy > 82%、温度低于 boost cap。
- `board/opd2515/package/Opd2515PowerProto.h:730`：普通利用率 headroom 计算，按 busyPm 与 headroom 求目标频率。
- `board/opd2515/package/Opd2515PowerProto.h:732`：非 smooth 且 busy >= 75% 时启用 fast burst，至少翻倍目标频率，避免冷启动从 384MHz 多 tick 爬升。
- `board/opd2515/package/Opd2515PowerProto.h:740`：进入 boost 且 busy > 88% 时直接跳到 boost top。
- `board/opd2515/package/Opd2515PowerProto.h:759`：当 `nonTouchSmooth` 打开且非触摸时，限制每 tick 最大上升步长。
- `board/opd2515/package/Opd2515PowerProto.h:764`：温度 > 80.0C 时限制每 tick 最多上升 `kThermalRiseMaxStep`。
- `board/opd2515/package/Opd2515PowerProto.h:771`：若目标低于当前等级且 `quietTicks < 7`，本次 tick 不降频；连续 7 tick 后才允许普通 downshift。

### 交互 floor 与 screen-off 对 CPU governor 的影响

- `board/opd2515/package/Opd2515ThermalPower.cpp:1073`：`inputActive` 由 touch/HID 最近 400ms 活动判定。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1077`：`off` 来自 `opd2515_buttons_is_screen_off()`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1078`：`pacedOff` 来自 `opd2515_buttons_is_sleep_paced()`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1080`：`uiActive = !off && (inputActive || fastSwapBoost)`，熄屏后 UI floor 不再提升。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1086`：交互期间设置 PSCI UI hold window，`inputActive` 为 30ms，fast swap 为 24ms。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1107`：`pacedOff` 或非 Prime 或 `turboOn` 关闭时禁用 Prime boost。
- `board/opd2515/package/Opd2515PowerProto.h:681`：`screenOffCeiling()` 在 paced screen-off 时将 ceiling 压到不超过 `1200000 kHz`。

## 2. 调度器侧核分配与 BG/UT 任务限核

### AMP cluster 路由与 spill 规则

- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:2`：6 个 Perf `cpu0..5` 作为 E-cluster pset 0，2 个 Prime `cpu6..7` 作为 P-cluster pset 1。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:7`：未启用 Apple CLPC 时 stock sched_edge 会把所有 bucket 固定到 boot/E pset，并导致 Prime starvation。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:11`：FG、IN、non-system FIXPRI 路由到 Prime/P-cluster。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:13`：DF、UT、BG、`tg_background`、`tg_system FIXPRI` 路由到 Perf/E-cluster。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:15`：设计目标是 DF 允许 weighted spill，而 UT/BG 严格降低 Prime 唤醒。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:44`：`sched_edge_clutch_bucket_group_preferred_pset()` 被改为 AMP 感知 preferred pset。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:55`：`bucket >= TH_BUCKET_SHARE_DF || tg_id == 1 || FIXPRI kernel_task` 留在 boot/E pset。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:60`：否则路由到 `opd2515_p_pset_id`，即 Prime/P pset。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:76`：`opd2515_amp_mode` boot-arg 不存在时默认 1，即启用 AMP stratification。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:94`：P -> E 默认 `weighted_spill`。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:96`：E -> P 基础默认 `no_spill`。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:97`：`opd2515_amp_mode == 0` 为 boot-arg rollback 路径，会把两侧改成 free_spill。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:110`：AMP 模式下 E -> P 且 `bucket <= TH_BUCKET_SHARE_DF` 时改为 weighted_spill，让 DF 可以 spill 到 Prime。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:111`：上述 DF spill 条件包括 bucket 上限。
- `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:112`：满足条件时设置 `edge_config = weighted_spill`。

### BG cap / QoS 限核限频

- `board/opd2515/package/Opd2515PowerProto.h:1769`：`BgCapConfig` 定义后台限频配置。
- `board/opd2515/package/Opd2515PowerProto.h:1770`：默认 `capKhz = 1805000u`，纯 BG 时 Perf cluster cap 约 1.80GHz。
- `board/opd2515/package/Opd2515PowerProto.h:1771`：默认 `enterTicks = 2u`，连续 2 个 12ms tick 后进入 cap。
- `board/opd2515/package/Opd2515PowerProto.h:1772`：默认 `idleExitTicks = 2u`，idle 2 tick 后解除 cap。
- `board/opd2515/package/Opd2515PowerProto.h:1773`：默认不 cap UTILITY，只 cap pure BACKGROUND。
- `board/opd2515/package/Opd2515PowerProto.h:1791`：`bgCapStep()` 根据 cluster QoS mask、UI activity 与配置决定是否返回 cap。
- `board/opd2515/package/Opd2515PowerProto.h:1793`：disabled、UI active 或 capKhz 为 0 时立即释放 BG cap。
- `board/opd2515/package/Opd2515PowerProto.h:1801`：FG 或 UT 存在且未 include UT 时立即释放 BG cap。
- `board/opd2515/package/Opd2515ThermalPower.cpp:470`：`bgCapOn` 字段。
- `board/opd2515/package/Opd2515ThermalPower.cpp:761`：`govTickBgCap()` 读取 cluster QoS mask 并计算 BG cap。
- `board/opd2515/package/Opd2515ThermalPower.cpp:762`：读取 Perf cluster QoS mask。
- `board/opd2515/package/Opd2515ThermalPower.cpp:763`：读取 Prime cluster QoS mask。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1091`：governor tick 中调用 `govTickBgCap(uiActive)`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2148`：`freq bgcap ...` 命令入口。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2368`：初始化时默认 `gGov.bgCapOn = 1u`，但只有 governor 运行时才真正生效。

## 3. TouchHid 45 秒保活

- `board/opd2515/package/Opd2515TouchHid.cpp:931`：`gKeepaliveSec = 45u`，默认 silent `IOPMrootDomain::reportUserInput()` keepalive 间隔为 45 秒，0 表示关闭。
- `board/opd2515/package/Opd2515TouchHid.cpp:942`：`reportPmUserActivity()` 上报 macOS PM user activity，用于防止空闲断显/断交互。
- `board/opd2515/package/Opd2515TouchHid.cpp:1102`：kbd worker 周期性读取 `gKeepaliveSec`。
- `board/opd2515/package/Opd2515TouchHid.cpp:1109`：达到 keepalive 间隔后调用 `reportPmUserActivity()`。
- `board/opd2515/package/Opd2515TouchHid.cpp:1153`：普通键盘 HID 输出路径也会上报 user activity。
- `board/opd2515/package/Opd2515TouchHid.cpp:1209`：虚拟键盘路径上报 `Opd2515VirtualKbd`。
- `board/opd2515/package/Opd2515TouchHid.cpp:1387`：`kbd help` 暴露 `kbd keepalive [0|sec]`，说明默认 45 秒。
- `board/opd2515/package/Opd2515TouchHid.cpp:1477`：`kbd keepalive` 命令处理入口。
- `board/opd2515/package/Opd2515TouchHid.cpp:1484`：命令写入新的 `gKeepaliveSec`。
- `board/opd2515/package/Opd2515TouchHid.cpp:2479`：`opd2515_kbd_set_keepalive()` 供其他驱动调用。
- `board/opd2515/package/Opd2515TouchHid.cpp:2484`：`opd2515_kbd_get_keepalive()` 供 screen-off 保存旧值。
- `board/opd2515/package/Opd2515Buttons.cpp:268`：screen-off 前保存当前 keepalive。
- `board/opd2515/package/Opd2515Buttons.cpp:271`：screen-off 时设置 keepalive 为 0。
- `board/opd2515/package/Opd2515Buttons.cpp:296`：screen-on 时恢复保存的 keepalive，缺失则回退 45 秒。

## 4. 按键轮询实现与 PMIC/SPMI 中断基础设施

### 按键轮询

- `board/opd2515/package/Opd2515Buttons.cpp:2`：按钮驱动为 SPMI PMIC Arbiter v8.0 实现。
- `board/opd2515/package/Opd2515Buttons.cpp:14`：明确不触碰 SPMI write channels、PDC、PMIC IRQ config。
- `board/opd2515/package/Opd2515Buttons.cpp:15`：只使用硬件只读 SPMI Observer channel。
- `board/opd2515/package/Opd2515Buttons.cpp:214`：注释说明按钮状态读取走 SPMI v8.0 Observer 只读 bus op。
- `board/opd2515/package/Opd2515Buttons.cpp:378`：`buttonPollThread()` 主轮询线程。
- `board/opd2515/package/Opd2515Buttons.cpp:382`：启动日志称 40Hz SPMI observer poll。
- `board/opd2515/package/Opd2515Buttons.cpp:411`：screen-off 状态从 `gScreenOff` 读取。
- `board/opd2515/package/Opd2515Buttons.cpp:412`：默认轮询间隔 `pollMs = 25u`。
- `board/opd2515/package/Opd2515Buttons.cpp:414`：检测到候选状态变化时使用 `15ms` 快速 debounce。
- `board/opd2515/package/Opd2515Buttons.cpp:416`：LPM sleeping 时使用 `150ms` backoff。
- `board/opd2515/package/Opd2515Buttons.cpp:418`：screen-off 时使用 `30ms`，兼顾短按功耗与响应。
- `board/opd2515/package/Opd2515Buttons.cpp:420`：`IOSleep(pollMs)` 实际睡眠。

### SPMI/PMIC IRQ 与可复用基础设施

- `board/opd2515/package/Opd2515Buttons.cpp:14`：当前没有接入 PDC 或 PMIC IRQ 配置，按钮仍依赖轮询。
- `board/opd2515/package/Opd2515Buttons.cpp:449`：按钮 probe 会打印 SPMI version、feature、max APIDs、PON/VolDown APID map/owner 等只读信息。
- `board/opd2515/package/Opd2515Buttons.cpp:463`：支持全 SPMI SID0/SID1 PON/GPIO APID scan。
- `board/opd2515/package/Opd2515Buttons.cpp:483`：支持 SPMI Observer single-shot probe。
- `board/opd2515/package/Opd2515Rtc.cpp:11`：PMK8550 `sdam@7100` 已识别为 APPS 可写，PPID `0x071`。
- `board/opd2515/package/Opd2515Rtc.cpp:40`：`kSpmiChnPhys = 0x0c900000`，SPMI write channel 基址。
- `board/opd2515/package/Opd2515Rtc.cpp:170`：当 SDAM owner 为 APPS 时映射 write channel。
- `board/opd2515/package/Opd2515Rtc.cpp:195`：SDAM 写入是严格白名单 4-byte LE write。
- `board/opd2515/package/Opd2515Rtc.cpp:401`：`opd2515_sdam71_write_u32_bg()` 提供 PMK8550 SDAM 写接口。
- 结论：已有 SPMI write-channel/SDAM 基础设施可复用，但没有发现按键 PMIC IRQ/PDC 注册路径；若做中断唤醒优化，需要新增或复用 PMIC IRQ 配置验证。

## 5. USB 网络与串口 console 周期轮询

### USB 网络

- `board/opd2515/package/Opd2515UsbNet.cpp:36`：引入 `opd2515_lpm_is_sleeping()` 作为降速条件。
- `board/opd2515/package/Opd2515UsbNet.cpp:82`：`rxLoop()` 是 USB 网络 RX 工作循环。
- `board/opd2515/package/Opd2515UsbNet.cpp:85`：LPM sleeping 时无活动睡 250ms，否则睡 20ms。
- `board/opd2515/package/Opd2515UsbNet.cpp:105`：有批次包睡 1ms；无包时 LPM sleeping 睡 200ms，否则睡 4ms。
- `board/opd2515/package/Opd2515UsbNet.cpp` 当前未引用 `opd2515_buttons_is_screen_off()` 或 `opd2515_buttons_is_sleep_paced()`，因此 USB 网络只按 LPM sleeping 降速，不按 screen-off 自动降速。

### 串口 console / usbcon

- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:13`：patch 新增 `bsd/dev/sm8845_usbcon.c`。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1766`：`sm8845_usbcon_set_quiet(sec)` 提供临时降速。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1769`：`sec == 0` 时 quiet OFF，恢复 poll=4ms。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1779`：quiet ON 时 poll=250ms，并在 timeout 或 RX 后自动恢复。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1783`：`usbcon_thread()` 为 console 主线程。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1792`：有事件或数据时 `ms=1u`，否则 `ms=4u`。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1806`：quiet mode 下且仍有 timeout 时强制 `ms=250u`。
- `board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1816`：`delay_for_interval(ms, NSEC_PER_MSEC)` 控制周期。
- 可挂 screen-off 回调的现有入口：`board/opd2515/package/Opd2515Buttons.cpp:674` 提供 `opd2515_buttons_is_screen_off()`，`:682` 提供 `opd2515_buttons_is_sleep_paced()`。

### USB 主机相关 idle mode 例外

- `board/opd2515/package/Opd2515Usb.cpp:526`：进入 USB host 前保存当前 PSCI idle mode。
- `board/opd2515/package/Opd2515Usb.cpp:527`：host 期间强制 PSCI idle mode 为 0/WFI，规避 SM8845/8850 inbound transfer quirk。
- `board/opd2515/package/Opd2515Usb.cpp:533`：host 初始化失败路径恢复 saved idle mode。
- `board/opd2515/package/Opd2515Usb.cpp:628`：host 退出路径恢复 saved idle mode。

### 其它相关周期线程

- `board/opd2515/package/Opd2515GpuProbe.cpp:4115`：GPU service thread 在 DCVS/IFPC want/on 时 16ms tick，否则 2000ms tick。
- `board/opd2515/package/Opd2515PenChg.cpp:632`：pen charger worker 在 attached 时 5ms poll，否则 20ms poll。
- `board/opd2515/package/Opd2515PenChg.cpp:962`：`opd2515_penchg_set_screen_on()` 接收 screen-off 快扫/慢扫切换信号。

## 6. GPU IFPC / MINBW 实现与默认值

### 默认状态

- `board/opd2515/package/Opd2515GpuProbe.cpp:672`：`gGpuDcvsWant = 0u`，GPU DCVS 默认 OFF。
- `board/opd2515/package/Opd2515GpuProbe.cpp:1631`：Stage 7D.2 GMU IFPC & MINBW runtime state，严格默认 OFF。
- `board/opd2515/package/Opd2515GpuProbe.cpp:1633`：`gGpuMinbwWant = 0u`，MINBW 默认 OFF。
- `board/opd2515/package/Opd2515GpuProbe.cpp:1635`：`gGpuIfpcWant = 0u`，IFPC 默认 OFF。
- `board/opd2515/package/Opd2515GpuProbe.cpp:1637`：`gGpuIfpcFast = 1u`，IFPC enable 后默认走 fast autonomous mode。
- `board/opd2515/package/Opd2515GpuProbe.cpp:2107`：日志说明 HFI FEATURE_CTRL(IFPC) 默认 OFF，直到 `gpu ifpc on`。

### Stage 7 自动开启路径

- `board/opd2515/package/Opd2515ThermalPower.cpp:2346`：Stage 7 auto-enable 打开 GPU DCVS。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2348`：Stage 7 level `>=2` 时打开 GPU IFPC。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4696`：`opd2515_gpu_set_dcvs()` 设置 `gGpuDcvsWant`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4701`：`opd2515_gpu_set_ifpc()` 设置 `gGpuIfpcWant`。

### 手动命令与 tick

- `board/opd2515/package/Opd2515GpuProbe.cpp:4773`：`gpu dcvs on`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4778`：`gpu dcvs off`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4829`：`gpu minbw on`，设置 `gGpuMinbwWant = 1u`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4835`：`gpu minbw off`，设置 `gGpuMinbwWant = 0u`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4841`：`gpu ifpc on`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4846`：`gpu ifpc fast`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4853`：`gpu ifpc legacy`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4866`：`gpu ifpc off`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:4871`：`gpu ifpc status`。
- `board/opd2515/package/Opd2515GpuProbe.cpp:2830`：`gpuIfpcTick()` 根据 `gGpuIfpcWant` 驱动 IFPC。
- `board/opd2515/package/Opd2515GpuProbe.cpp:2848`：fast 与 legacy mode 分叉。
- `board/opd2515/package/Opd2515GpuProbe.cpp:2902`：IFPC idle 80ms 判断路径。
- `board/opd2515/package/Opd2515GpuProbe.cpp:2923`：OOB/legacy 120ms hold 判断路径。

## 7. PSCI CL5/SS3 深睡开关与 `lpm stats` 记录

### Patch 实现与默认模式

- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:9`：`cpu_idle()` 路径改为调用 `opd2515_psci_idle_wfi()`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:10`：传入 CPU number 与 rtcPop。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:35`：`OPD_PSCI_STATE_C4 = 0x00000004u`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:36`：`OPD_PSCI_STATE_CL5 = 0x01000054u`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:37`：`OPD_PSCI_STATE_SS3 = 0x0200b354u`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:40`：`opd_psci_mode` 默认 0，即 WFI；1=C4，2=CL5，3=SS3。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:114`：`opd2515_psci_idle_set_mode()` 入口。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:126`：mode 不合法时回退 WFI。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:130`：mode >= 2 时尝试 `PSCI_SET_SUSPEND_MODE(OS_INITIATED)`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:144`：成功后保存 mode。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:152`：`opd2515_psci_idle_get_mode()`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:214`：`opd2515_psci_idle_wfi()`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:216`：读取当前 `opd_psci_mode`。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:231`：mode >= 1 时选择 C4 参数。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:233`：OSI enabled 后才进一步考虑深睡。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:240`：满足条件时选择 SS3 参数。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:250`：满足条件时选择 CL5 参数。
- `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:274`：deep idle 返回 chosen level 后调整后续 mode 降级。

### 控制命令与 sleep 路径

- `board/opd2515/package/Opd2515ThermalPower.cpp:2046`：`pm idle probe` 命令。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2047`：`pm idle status` / `pm idle` 命令。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2050`：`pm idle wfi` 设置 mode 0。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2051`：`pm idle c4` 设置 mode 1。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2052`：`pm idle cl5` 设置 mode 2。
- `board/opd2515/package/Opd2515ThermalPower.cpp:2053`：`pm idle ss3` 设置 mode 3。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1719`：Stage 7 worker 执行 `opd2515_psci_idle_set_mode(a0)`。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1451`：`runPmSleep()` 开始 `pm sleep` 深色睡眠窗口。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1457`：读取并保存 previous idle mode。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1481`：sleep 前至少设置 C4，如果已有更高 mode 则保留。
- `board/opd2515/package/Opd2515ThermalPower.cpp:1538`：sleep wake 后恢复 previous idle mode。
- 静态结论：代码中存在 CL5/SS3 请求与状态参数，但没有发现全局自动默认打开 CL5/SS3；`opd-stage7=2` 只自动打开 C4，`pm idle cl5|ss3` 仍是手动路径。

### `lpm stats` / idle counters

- `board/opd2515/package/Opd2515Lpm.cpp:5`：`lpm stats` 为只读 RPMh stats dump。
- `board/opd2515/package/Opd2515Lpm.cpp:6`：`lpm idle` 打印 PSCI OSI extended counters。
- `board/opd2515/package/Opd2515Lpm.cpp:53`：`dumpIdle()` 读取 PSCI idle stats。
- `board/opd2515/package/Opd2515Lpm.cpp:60`：调用 `opd2515_psci_idle_get_stats()` 获取 wfi/c4/cl5/ss3 计数。
- `board/opd2515/package/Opd2515Lpm.cpp:62`：调用 `opd2515_psci_idle_get_ext()` 获取 cl5_den/ss3_den/c4_fb 等扩展计数。
- `board/opd2515/package/Opd2515Lpm.cpp:65`：输出 mode、osi、sleeping、cluster idle masks。
- `board/opd2515/package/Opd2515Lpm.cpp:66`：输出 wfi/c4/cl5/ss3 百分比。
- `board/opd2515/package/Opd2515Lpm.cpp:67`：输出 race/denied/fallback 计数。
- `board/opd2515/package/Opd2515Lpm.cpp:130`：`onWork()` 处理 pending LPM commands。
- `board/opd2515/package/Opd2515Lpm.cpp:150`：默认 `lpm` 或 `lpm idle` 入队 idle dump。
- `board/opd2515/package/Opd2515Lpm.cpp:151`：`lpm stats` 入队 RPMh stats。
- `board/opd2515/package/Opd2515Lpm.cpp:153`：`lpm all` 同时执行 idle + stats。

## 8. screen-off 路径已挂哪些回调 / 节流函数

### 集中入口

- `board/opd2515/package/Opd2515Buttons.cpp:255`：声明 `opd2515_buttons_is_screen_off()`。
- `board/opd2515/package/Opd2515Buttons.cpp:256`：声明 `opd2515_buttons_is_sleep_paced()`。
- `board/opd2515/package/Opd2515Buttons.cpp:258`：`applyScreenOffState()` 集中执行 screen-off/screen-on fan-out。
- `board/opd2515/package/Opd2515Buttons.cpp:263`：读取 `wasOff`，避免重复执行同状态。
- `board/opd2515/package/Opd2515Buttons.cpp:268`：screen-off 时保存 TouchHid keepalive。
- `board/opd2515/package/Opd2515Buttons.cpp:269`：记录 screen-off 时间戳。
- `board/opd2515/package/Opd2515Buttons.cpp:270`：设置 `gScreenOff = 1`。
- `board/opd2515/package/Opd2515Buttons.cpp:271`：关闭 TouchHid keepalive。
- `board/opd2515/package/Opd2515Buttons.cpp:281`：Touch 进入 sleep。
- `board/opd2515/package/Opd2515Buttons.cpp:282`：DPU/OLED panel sleep。
- `board/opd2515/package/Opd2515Buttons.cpp:283`：Sensors 流式采集 sleep，Hall 保持。
- `board/opd2515/package/Opd2515Buttons.cpp:284`：PenChg 慢扫。
- `board/opd2515/package/Opd2515Buttons.cpp:285`：Flash/torch screen-off 强制 OFF。
- `board/opd2515/package/Opd2515Buttons.cpp:286`：Camera screen-off 下电。
- `board/opd2515/package/Opd2515Buttons.cpp:287`：DP screen-off 暂停外部流与音频。
- `board/opd2515/package/Opd2515Buttons.cpp:294`：screen-on 恢复 DPU/OLED。
- `board/opd2515/package/Opd2515Buttons.cpp:296`：screen-on 恢复 TouchHid keepalive。
- `board/opd2515/package/Opd2515Buttons.cpp:297`：screen-on 恢复 Touch。
- `board/opd2515/package/Opd2515Buttons.cpp:298`：screen-on 恢复 Sensors。
- `board/opd2515/package/Opd2515Buttons.cpp:299`：screen-on 恢复 PenChg fast scan。
- `board/opd2515/package/Opd2515Buttons.cpp:300`：screen-on 允许 Flash/torch。
- `board/opd2515/package/Opd2515Buttons.cpp:301`：screen-on 恢复 DP。

### 触发源

- `board/opd2515/package/Opd2515Buttons.cpp:352`：电源键 `kPwrToggle` 模式通过 `applyScreenOffState()` 切换。
- `board/opd2515/package/Opd2515Buttons.cpp:355`：`kPwrWake` 模式下 screen-off 时按电源键唤醒。
- `board/opd2515/package/Opd2515Buttons.cpp:368`：`kPwrBl` 模式下按电源键唤醒并调整背光。
- `board/opd2515/package/Opd2515Buttons.cpp:670`：`opd2515_buttons_set_screen_off()` 供外部调用集中入口。
- `board/opd2515/package/Opd2515Sensors.cpp:253`：Hall worker 通过 `opd2515_buttons_set_screen_off()` 驱动 cover screen-off/on。

### screen-off 后各驱动实际 sleep 实现

- `board/opd2515/package/Opd2515TouchProbe.cpp:85`：`opd2515_touch_set_sleep()` 设置 touch sleeping。
- `board/opd2515/package/Opd2515DpuProbe.cpp:1300`：`opd2515_dpu_set_panel_sleep()` 调用 DSI panel sleep/ULPS。
- `board/opd2515/package/Opd2515DpuProbe.cpp:1242`：DPU 使用 `opd2515_buttons_is_sleep_paced()` 控制锁屏/paced 行为。
- `board/opd2515/package/Opd2515Sensors.cpp:1569`：`opd2515_sensors_set_sleep()` 暂停 Accel/DO/ALS 流，保留 Hall。
- `board/opd2515/package/Opd2515PenChg.cpp:962`：`opd2515_penchg_set_screen_on()` 切换 MT5806 快扫/慢扫。
- `board/opd2515/package/Opd2515Flash.cpp:539`：`opd2515_flash_set_screen_off()` 在 display sleep 时强制 torch OFF。
- `board/opd2515/package/Opd2515Camera.cpp:2180`：`opd2515_camera_set_screen_off()` 在 screen-off 时停止 stream 并下电 sensor。
- `board/opd2515/package/Opd2515Dp.cpp:1633`：`opd2515_dp_set_screen_off()` 在 screen-off 时排队 DP reconcile/pause。

### 显示/背光侧 screen-off 门控

- `board/opd2515/package/Opd2515Backlight.cpp:18`：引入 `opd2515_buttons_is_screen_off()`。
- `board/opd2515/package/Opd2515Backlight.cpp:118`：screen-off 时忽略 native backlight request，避免覆盖 wake target。
- `board/opd2515/package/Opd2515Backlight.cpp:169`：screen-off 时等待/延迟 backlight registration。
- `board/opd2515/package/LegacyDisplayProbe.cpp:53`：legacy display 引入 screen-off predicate。
- `board/opd2515/package/LegacyDisplayProbe.cpp:198`：screen-off 时跳过 auto wake。
- `board/opd2515/package/LegacyDisplayProbe.cpp:319`：screen-off 状态参与 legacy display wake/avoid 判断。

## 9. 后续 PR 可优先排查的源码入口

- CPU 频率偏高：先看 `board/opd2515/package/Opd2515ThermalPower.cpp:1082` 是否真的开启 governor，再看 `board/opd2515/package/Opd2515PowerProto.h:697` 的 `cpuGovStep()`、UI floor、quietTicks、thermal rise guard。
- BG/UT 唤醒 Prime 或后台功耗：先看 `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:96` 与 `board/opd2515/patches/xnu/0033-opd2515-arm64-amp-edge-scheduler.patch:110` 的 E->P spill 规则，再看 `board/opd2515/package/Opd2515PowerProto.h:1791` 的 BG cap。
- 熄屏后仍有周期功耗：优先看 `board/opd2515/package/Opd2515UsbNet.cpp:85`、`board/opd2515/package/Opd2515UsbNet.cpp:105`、`board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1792`、`board/opd2515/patches/xnu/0006-sm8845-dwc3-usb-cdc-console.patch:1816`、`board/opd2515/package/Opd2515GpuProbe.cpp:4115`、`board/opd2515/package/Opd2515PenChg.cpp:632`。
- IFPC/MINBW：先看默认 OFF `board/opd2515/package/Opd2515GpuProbe.cpp:1633` 与 `board/opd2515/package/Opd2515GpuProbe.cpp:1635`，再看 Stage 7 auto-enable `board/opd2515/package/Opd2515ThermalPower.cpp:2348` 与命令 `board/opd2515/package/Opd2515GpuProbe.cpp:4829`、`board/opd2515/package/Opd2515GpuProbe.cpp:4841`。
- CL5/SS3 深睡：先看 `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:40` 的默认 mode，以及 `board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:233`、`board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:240`、`board/opd2515/patches/xnu/0014-opd2515-psci-cpu-idle.patch:250` 的 OSI/CL5/SS3 选择，再看 `board/opd2515/package/Opd2515Lpm.cpp:6` 与 `board/opd2515/package/Opd2515ThermalPower.cpp:2052`、`board/opd2515/package/Opd2515ThermalPower.cpp:2053`。
- Screen-off 漏节流的统一挂载点：优先检查 `board/opd2515/package/Opd2515Buttons.cpp:258` 是否已覆盖目标驱动；未覆盖时可复用 `board/opd2515/package/Opd2515Buttons.cpp:674` 与 `board/opd2515/package/Opd2515Buttons.cpp:682`。
