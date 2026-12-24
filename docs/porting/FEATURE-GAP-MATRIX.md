# OPPO Pad Mini (OPD2515) ← OnePlus Pad 2 Pro (OPD2413) 单向移植：功能差距矩阵与优化路线

> 审计基线：OPPO `v0.5.2`（本仓 `f30d313`） vs 一加 `0.14.1`（`f28ed30f`）
> 审计方式：双仓只读源码审计 + GitHub Issue 核实。所有结论附 `file:line`。
> 审计日期：2026-12-24  
> **五档状态（S0-5，2026-12-24）**：依据 `PHASE2-PLAN.md` 第零部分 Phase 1 主机门禁 + `COMMUNITY-INTEL.md`；真机专项验收 **未做**，未标「部分/完整真机验证」者默认等待阶段 1 的 **V1–V7**。

---

## 第零部分：先更正五个前提错误

动手前必须先修正这些，否则会把工程量花在不存在的问题上。

| # | 原始前提 | 核实结果 |
|---|---|---|
| 1 | 「一加 PR #571 硬件光标与屏幕拷贝解耦」「PR #577 GPU 缓冲区并发与锁竞争优化」 | **这两个编号在一加仓库不存在。** `CHANGELOG.md` / `CHANGELOG.en.md` / 全部 git 提交中最大 PR 号约为 **#512**。真实对应物：硬件光标是 **#263 / #269**（`CHANGELOG.md:251,224,213`）；GPU 缓冲区并发是 Turnip 补丁 `userland/turnip/patches/0051-turnip-darwin-bo-cache-async-reclaim.patch`（无 PR 号） |
| 2 | 「OPPO 已有均衡模式，应在其基础上完善」 | **OPPO 的「均衡」是磁盘分区预设**（`docs/FIRST_TIME_INSTALL.md:101,504`「12+256 GB · 均衡双系统 = 96 GiB」），与功耗无关。真正的三档功耗 profile 存在于 `board/opd2515/package/Opd2515PowerProto.h:445-506`，但**只能从 USB 串口控制台切换**，macOS 侧完全无法触达 |
| 3 | 「CPU 调度：前台 UI 线程优化，P1，难度高」 | **OPPO 在这一项上领先于一加，不需要移植。** 一加用设备树声明 + 库存 `sched_amp`；OPPO 用 `sched_edge` + 自定义 `preferred_pset` 钩子（`0033-opd2515-arm64-amp-edge-scheduler.patch`），并**额外**有一加完全没有的「后台 QoS 频率封顶」（BG → 1.805 GHz，0-tick 释放，`Opd2515PowerProto.h:1756-1836`） |
| 4 | 「GPU 内存管理：参考一加 PR #577/#518/#519 比较锁机制」 | 方向正确但落点错了。**OPPO 内核侧已排除**：`mBoAlloc` 纯按需、无池、无缓存，`boHold` 延迟队列证实无泄漏。根因在**仓库外的 AdrenoMetal**（7 个独立 Fork 之一，`AGENTS.md:43-46`） |
| 5 | 「低电量模式：OPPO 已有温控调频，在现有能力上完善」 | 内核机制确实齐备，但 **macOS 低电量模式接入为零**：`低电量` / `lowPowerMode` / `NSProcessInfoPowerStateDidChange` 全仓零命中。注意 `Opd2515Lpm.h:2` 的 "LPM" 指的是深度睡眠 PSCI，**不是** Low Power Mode |

---

## 第一部分：18 项功能差距矩阵

**五档状态定义**（S0-5，取代原 ✅/🟡/🔴/⚫ 表情档）：

| 档位 | 含义 |
|------|------|
| **已实现** | 能力在 OPPO 线上已闭环，**无需从一加减量移植**（可有文档缺口） |
| **主机测试通过** | Phase 1 代码/协议已合入且 **Gate C 主机单测或 hygiene/preflight 门禁全绿**；**无**阶段 1 V1–V7 真机 E3 |
| **部分真机验证** | 有零星真机使用证据，但 **无** PHASE2-PLAN 规定的 V1–V7 完整签字 |
| **完整真机验证** | 阶段 1 V1–V7（及 1B 回归项，如适用）**PASS** 并附证据 |
| **未实现** | 确认差距仍在；无有效修复或仅诊断/基础设施 |

**纪律**：仅有主机级证据的 **不得** 标「部分真机验证」及以上（见 `PHASE2-PLAN.md` 认知边界 §2）。

| # | 研究方向 | OPPO 现状（证据） | 一加现状 | 五档状态 | 备注 | 实际难度 | 新优先级 |
|---|---|---|---|---|---|---|---|
| 1 | **GPU 内存管理** | 内核侧按需分配、无池无缓存（`Opd2515AgxAccelerator.cpp:2441-2543`）；`boHold` 无泄漏；但**无跨进程回收、无每客户端配额、`gpu agx` 不报 BO 字节数**（`:1759-1761` 跳过静默客户端） | 三层回收：跨进程 `gpu-reclaim` 广播 + 空闲老化 + 有界重试阶梯（`0031-turnip-darwin-idle-trim-reclaim.patch`） | **主机测试通过** | Phase 1 **T7.1/T7.2**（可观测性+可选配额，默认 0）；**T7.3/GPU-01~05 未实现**；Issue **#85** 仍 open；等待 **V6** | 中（内核侧）/ 高（AdrenoMetal 侧） | **P0** |
| 2 | **Xcode 模拟器 / cryptexd** | deny-exec 默认列表含 `/usr/libexec/cryptexd`（`patches/xnu/0015-*.patch:18`），作者自述刻意保留 | 上游默认列表从不含 cryptexd；v0.11.1 整机制删除，改 launchd `disabled-jobs` | **主机测试通过** | Phase 1 **T3 步骤 1**（cryptexd 解禁 + mobileactivationd 停用脚本）；模拟器全链路 / 副作用 **未验**；等待 **V3**；步骤 2 仍可能阻塞于 T8 | 中（解禁）/ 很高（布局阻塞） | **P0（第一步）** |
| 3 | **系统服务 Spotlight/SMB/企业登录** | 三项全部零命中，README 支持表无条目 | 已实现，但其工程量源于自建 KC 裁剪 kext | **未实现** | **T11** 纯实机清单未跑；等待 **V7**；通过后可升为「完整真机验证」 | 极低（可能零代码） | **P0（先测）** |
| 4 | **macOS 正式版 26C62 迁移** | 232 处硬编码 `26C5035r` / 45 文件，无集中锁文件；8+ 条 dyld cache 绝对字节 `text_fixups`（`board.toml:108-180`） | 已完成，3 次提交；私有结构「仅地址变化」 | **主机测试通过** | Phase 1 **T8.1** `pins`/`apple.lock.toml` 版本锁；**text_fixups 重定位器 / W1 launch constraints 未做** | 高 | P2 |
| 5 | **深度睡眠** | 无 suspend 路径；息屏持续 **1291–1550 mW**；PSCI CL5/SS3 代码已有但默认 WFI、自动仅到 C4 | s2idle 完整；CX 断电占比 **98–99%** | **未实现** | `opd2515_enter_platform_sleep` 仍为 stub（`POWER_TUNING.md`）；社区 PR **#81/#89** 未合并；阶段 2 PWR 线 | 很高 | P2 |
| 6 | **原生低电量模式** | Phase 1 已接 sysctl + `opd-lpmd` + 三档 UI 链路 | 完整链路 4 段（`erhai-thermald.m` → sysctl → Policy → Governor） | **主机测试通过** | Phase 1 **T4** 代码+单测；真机温度/mW **未验**；等待 **V4** | **低** | **P1（高性价比）** |
| 7 | **空闲功耗 / 后台唤醒** | Phase 1：**T1** `radioOff`/退避 + **T6** 调频空闲退避（**默认 OFF**） | #347 关闭 Wi-Fi 后 50→0；#350 GPU 邮箱 10Hz→1Hz | **主机测试通过** | Gate C / 主机单测；**无** E3 功耗曲线；等待 **V2**（T1）、**V5**（T6 转正） | **低** | **P1（最高性价比）** |
| 8 | **CPU 调度** | `sched_edge` 分层 + BG 频率封顶，**比一加完整** | `sched_amp` + 设备树声明 | **已实现** | v0.5.x 日常可用；Phase 1 **未**专项回归；**不做移植** | — | 不做 |
| 9 | **GPU 渲染速度 / IOSurface** | 本仓无 Metal 转译层源码 | #331 memoryless 附件（滚动 60→86 fps）、IOSurface 导入缓存 | **未实现** | 落点 **AdrenoMetal** / 跨仓；无 Phase 1 交付 | 高（跨仓） | P3 |
| 10 | **CoreML / Vision** | 仅 3 条 metallib 预热路径，无兼容代码 | 用户态 Metal 前端修复（`NativeBridgeMetalFrontend.mm:6933-6936` 等） | **未实现** | 随模拟器/T8 路线；无主机/真机验收 | 高（跨仓） | P3（随 #2） |
| 11 | **SMB / NFS** | 零命中 | `desktop-kc-keep.txt:34-36` | **未实现** | 同 #3，依赖 **T11/V7** | 极低 | **P0（先测）** |
| 12 | **Wi-Fi 企业认证 802.1X** | AKM 硬编码 clamp 到 PSK/SAE（`Opd2515Wpa2.h:528,948`），AKM 1/5 被静默降级 | 三层实现，复用系统 `eapolclient` | **未实现** | 社区 **PR #67** 未合并；T10 未启动 | 高 | P3 |
| 13 | **Apple 服务网络状态 / iCloud** | Phase 1：**T2** 已实现 `ifnet_set_link_quality`（`Opd2515WifiNet.cpp`） | #190 已修（`WifiApple80211.h:130-141`） | **主机测试通过** | 主机单测+代码在树；**V1** 先决（LinkQuality/apsd/iCloud）**未做** | **极低（约 15 行）** | **P1（最高性价比）** |
| 14 | **UFS 存储** | bounce buffer 拷贝、QD16；s2idle 路径有 `ufsAhitSetMs`（≠ 日常熄屏 PR #89） | 零拷贝一致性 DMA、31+1 槽、Auto-Hibern8 150ms、TRIM | **未实现** | 全量零拷贝/TRIM/SMMU **未做**；PR **#89** 未合并 | 高 | P2 |
| 15 | **APFS 磁盘结构** | 跨容器伪造卷组（2 个重型补丁 `0022`/`0030`）；Data 窗口固定 20GiB 偏移，浪费 3.6+1 GiB；首次 init-data 后不可无损扩容 | 单容器真卷组 | **未实现** | T8.2 半步方案 / 单容器 **未做** | 很高 | P2（半步方案可先做） |
| 16 | **图形化安装器** | 纯命令行 7 步 | `fastboot boot installer.img` + LVGL 触控向导 | **未实现** | 本仓 `installer/` 为宿主机路线，无一加 `installer.img` | 高 | P3 |
| 17 | **蓝牙键盘 / 触控板** | 触屏虚拟触控板 11 手势完备；**无官方键盘硬件**；蓝牙仅 A2DP/HFP，HID 无记载 | 键盘盖完整 + GATT MTU 512 修复 | **部分真机验证** | 虚拟触控板随 v0.5 真机可用；**T12** GATT MTU / 第三方 HID **未实现** | 低（仅 MTU） | P3 |
| 18 | **Ubuntu 三系统** | 设备 Linux 资产为零 | 已实现 | **未实现** | 基座缺失；**不做** | 极高（基座缺失） | 不做 |

### 清单外的新发现（优先级高于清单中若干项）

| 项 | 证据 | 五档状态 | 备注 | 优先级 |
|---|---|---|---|---|
| **Wi-Fi 服务循环恒定唤醒** | Phase 1 **T1**：`radioOff` + 退避（`Opd2515Wifi.h` / `Opd2515Wifi.cpp`） | **主机测试通过** | 等待 **V2** E3 | **P1 最高** |
| **链路质量从不上报** | Phase 1 **T2**：`ifnet_set_link_quality`（`Opd2515WifiNet.cpp:36,151`） | **主机测试通过** | 等待 **V1** | **P1 最高** |
| **GPU hang 时故意泄漏 wired 内存** | `Opd2515AgxAccelerator.cpp:2133-2138`，注释 "leaked on purpose" | **未实现** | 计数器/恢复见 **T9/GPU-06**；无 Phase 1 修复 | P1（加计数器） |
| **GPU 遥测 MEM / MK / MKb / MKc / ML 五行静默失效** | B 定位（`GPU-01-RCA.md` §9.3 **F**）：`nmb_device_memory_counts` / `nmb_device_memory_kinds` 无条件 `Err("runtime-v1 statistics schema is unavailable; …")`，经 `guard(false, …)` → 行被跳过；`MEM` / `MK` / `MKb` / `MKc` / `ML` 五行**永远不出现** | **主机测试通过** | 修复已出（`AdrenoMetal@opd2515-telemetry-fix` **`88587d8`，本地未 push**）：核清后实为 **10 个** runtime-v1 导出静默，源头按导出名去重点名 + 消费端显式标注缺席行 + `logClientMemory` 改读 runtime-v2 快照 + 新增主机单测；**host/arm64-ios 两个 `-Werror` 编译 + 单测全 PASS**。⚠️ 本机无 Rust 工具链，**Rust 侧未编译**，需构建机复核后才可 push；真机判据待 **V6**。见 [TELEMETRY-FIX-REPORT.md](./TELEMETRY-FIX-REPORT.md) | P0 |
| **pipe2 系统调用 ABI**（OPPO **#100**） | 钉扎 `UNIXNU@3af1880` 仍 `copyout` 且未填 `retval`（见 `COMMUNITY-INTEL.md`；**UniXNU #428 网页 404，非有效 issue**）；`os.pipe()`/`subprocess` EBADF | **未实现** | Phase 2 **DEV-01**；影响 Codex/Python/Homebrew | **P0** |
| **本地密码修改**（OPPO **#97**） | 链 A：本地 pin 无 selector **84** → `kAksUnsupported = 0xe00002c7`（[SECURITY-BOUNDARY.md](./SECURITY-BOUNDARY.md) §4.1） | **未实现**（已定位到缺失选择器，根因未达 E2） | Phase 2 **SEC**；**V-A1**；**不得伪造** ownership | **P0** |
| **管理员授权弹窗**（OPPO **#114**） | 链 B：`acm_fastsim=1` → OD 坚持 SEP 凭据 → `ODErrorCredentialsMethodNotSupported` (5100)（§4.2，**E1**） | **未实现**（有 E1 因果链 + 一步可测的 A/B） | **V-B1** / RUNBOOK `D1`；[SEC-03-PASSWD-RCA.md](./SEC-03-PASSWD-RCA.md) | **P0** |
| **硬件 SEP / SecureToken / FileVault / Data Protection / Secure Boot** | §2.3 逐项（无 `sep` 节点、未加密 `SHNGDATA`、`F_SETPROTECTIONCLASS` 静默成功等） | **未实现，且不计划实现**（无硬件基础） | #73；**不得伪造** SE 能力 | — |
| **P-256 / SEP 引用密钥**（`kSecAttrTokenIDSecureEnclave`） | §3.4：selector 43 **刻意**拒绝非对称 `kt != 0`；macOS 默认关闭 | **永久不支持**（文案不得写"暂未实现"） | 外部安全密钥；禁止 `aks-refkey` 冒充修复 | — |
| **文件级保护等级上报诚实性** | `F_GETPROTECTIONCLASS` 返回 D；`F_SETPROTECTIONCLASS` 假装成功（`0026-*.patch`） | **需修文档**（行为不改，但必须披露） | [SECURITY-BOUNDARY.md](./SECURITY-BOUNDARY.md) §2.3 | P2 |
| **`UNIXNU_COMMIT` 文档/脚本一致** | Phase 1 **T0.1** 对齐 | **主机测试通过** | 维持与 `setup_build.sh` 一致即可 | P0（一行修复） |

### 附：Phase 1 优化任务五档状态（对齐 `PHASE2-PLAN.md` 第零部分）

| 任务 | 五档状态 | 备注（真机） |
|------|----------|----------------|
| T0.1 / T0.2 | **主机测试通过** | 文档与 `UNIXNU_COMMIT` 对齐 |
| T1 Wi-Fi 退避 | **主机测试通过** | 等待 **V2** |
| T2 链路质量 | **主机测试通过** | 等待 **V1** |
| T3 cryptexd | **主机测试通过** | 仅步骤 1；等待 **V3** |
| T4 低电量模式 + UI | **主机测试通过** | 等待 **V4** |
| T5 频率驻留直方图 | **主机测试通过** | telemetry ABI v2；供 V4/V5 分析 |
| T6 调频空闲退避 | **主机测试通过** | **默认 OFF**；等待 **V5** |
| T7.1 / T7.2 GPU 可观测性/配额 | **主机测试通过** | 等待 **V6**；配额默认 0 |
| T7.3 AdrenoMetal 根治 | **未实现** | GPU-01~05 |
| T8.1 pins / 版本锁 | **主机测试通过** | text_fixups 重定位器未做 |
| T8.2 APFS 半步 / 单容器 | **未实现** | 阶段 3 W 线 |
| T9 GPU 故障恢复 | **未实现** | 并入 **GPU-06**；需一加仓参考 |
| T10 802.1X | **未实现** | PR #67 未合并 |
| T11 系统服务实测 | **未实现** | 等待 **V7** |
| T12 蓝牙 GATT MTU | **未实现** | 可选 |

---

## 第二部分：可派发的优化任务（按建议顺序）

每个任务给出：根因证据等级、精确改动点、验收标准、门禁要求。
**所有性能/发热/功耗/卡顿/稳定性类任务必须遵守 `AGENTS.md:65-71` 的 E0–E3 证据门禁**（见第三部分）。

---

### T0 — 零风险前置修复（半天，无需实机）

**T0.1 修复 `UNIXNU_COMMIT` 不一致**
- 改动点：`scripts/setup_build.sh:20` 与 `docs/BUILD_FROM_SOURCE.md:26,74` 对齐到同一 commit
- 验收：`grep -rn "UNIXNU_COMMIT\|ec9c337\|3af1880" scripts/ docs/` 结果一致
- 门禁：仅需 `scripts/check_pr_hygiene.py`

**T0.2 补齐 README 支持状态表的系统服务层**
- 现状：`README.md:169-184` 是 14 行硬件子系统表（状态词「已完备/演进中」），**完全不覆盖系统服务层**
- 已实现但用户无从得知的：Apple ID / iCloud（`CHANGELOG.md:119` 已实现，README 无条目）
- 建议照搬一加 `README.md:60-110` 的信息架构：按「系统 / 显示与输入 / 网络与外设 / 电源 / 影音」五类分组，逐项 ✅🟡❌ + 一句话说明
- 验收：新增条目覆盖 Apple ID/iCloud、Spotlight、文件共享、企业 Wi-Fi、蓝牙 HID、iOS 模拟器、深度睡眠

---

### T1 — Wi-Fi 服务循环空闲退避【最高性价比】

**根因（E2 级，静态可证）**

```c
// board/opd2515/package/Opd2515Wifi.cpp:5474-5483
uint32_t sleepMs = 8u;                       // ← 初值即下限
if (gWifi.scanActive || gWifi.awdlEnabled ||
    (gWifi.staState >= OPD_STA_AUTH && gWifi.staState < OPD_STA_UP)) {
    sleepMs = 1u;
} else if (gWifi.staState == OPD_STA_UP) {
    uint64_t idleMs = …;
    sleepMs = (idleMs < 100u) ? 1u : (idleMs < 1000u) ? 4u : 8u;
}
IOSleep(sleepMs);
```

- `Opd2515Wifi.cpp:5355` 是无退出条件的 `for (;;)`，`opd2515_wifi_autostart()`（`:5540`）起来后永久运行
- STA 未连接 / 用户在 macOS 关掉 Wi-Fi 时，两个 `if` 都不成立 → 固定 `IOSleep(8)` → **~125 次/秒**
- 每轮还要跑 `wmiDrainEvents(16u, false)`（`:5435`）和 `wifiPollDp()`（`:5437` → `dpPollReoRing` ×2，`:3188,3221-3228`）
- `setPowerState` / `IFF_UP` / `SIOCSIFFLAGS` / `radioOff` 在 `Opd2515Wifi.cpp` 与 `Opd2515WifiNet.cpp` 中**零命中** → 驱动完全不感知 macOS 的 Wi-Fi 开关
- 对比：一加 #347 修掉的是 50 次/秒（`CHANGELOG.md:102`）

**改动点**
1. `Opd2515Wifi.cpp:5474` 退避链前插入「radio off / STA down 且非扫描且非 AWDL」分支 → 200–1000 ms
2. 在 `Opd2515WifiNet.cpp` 的 ifnet flags 变更处（参考 `:135 postLink()`、`:281`）置位一个 `gWifi.radioOff` 状态
3. 必须保留的不变式：扫描期 1 ms、AWDL 活跃期 1 ms、握手期（`OPD_STA_AUTH..UP`）1 ms 不可退避（`L-07` 要求 WCN7750 多 VDEV 并发须「扫描期暂停 + 零静默恢复」）

**验收（E3 单变量 A/B）**
- 关闭 Wi-Fi 前后，`daily_workload.py` 的 `top -stats idlew` 中该内核线程的 idle wakeups 下降
- `python3 scripts/daily_workload.py diff <base> <curr> --strict` 验证 `gpu_dcvs`/`gpu_ifpc`/`ddr_auto`/`freq_gov` 前置状态与窗口时长一致
- 回归：Wi-Fi 开关切换 ≥10 次、扫描/连接/AWDL/AirDrop 不回归（`L-07` 自愈看门狗仍生效）

---

### T2 — Wi-Fi 链路质量上报【最高性价比，约 15 行】

**根因（一加 #190 已验证的同源缺陷）**

一加 `CHANGELOG.md:263` 原文：802.11 介质下没有组件设置链路质量（`IOEthernetInterface` 只为以太网介质设置），configd 发布的 LinkQuality 一直是 off，**apsd 因此从不连接，iCloud 登录也走不完**。

OPPO 侧核实：
- `ifnet_set_link_quality` / `IFNET_LQM` 在全仓（含 `installer/`、`work/`）**零命中**
- OPPO 发布的恰恰就是 802.11 介质：`Opd2515Ethernet.cpp:744` 的 `kIOMediumIEEE80211Auto`，**是全仓唯一一处**
- 只调用 `setLinkStatus`（`:682-683,690`），无任何 link-quality 上报

**可直接复制的纯函数**（一加 `drivers/soc/wifi/Sm8750Wifi/WifiApple80211.h:130-141`，零依赖）

```c
enum : int32_t { kLqmOff = -2, kLqmMinimallyViable = 20, kLqmPoor = 50, kLqmGood = 100 };
inline int32_t linkQuality(bool authorized, int32_t rssiDbm)
{
  if (!authorized) return kLqmOff;
  if (!rssiDbm || rssiDbm >= kMacRoamTriggerDbm /* -75 */) return kLqmGood;
  return rssiDbm >= -82 ? kLqmPoor : kLqmMinimallyViable;
}
```
门槛依据：-75 dBm 是 macOS 开始漫游的点（Apple 官方文档）；-82 dBm 是 802.11 在 20 MHz MCS 0 的最低灵敏度；**Abort(10) 永不上报**（内核会在该值上断开 TCP 连接）。

**OPPO 侧所需输入全部现成**

| 需要的输入 | 现有位置 |
|---|---|
| 关联期实时 RSSI | `Opd2515WifiNet.cpp:289`（`ev.rssi = st.rssiDbm`）、`:472`、`:982` |
| 固件 SNR→dBm 换算 | `Opd2515Wifi.cpp:1586-1590`、`:1843`（`snr - 96`） |
| `authorized`（握手完成） | `Opd2515Wpa2.h:915` `bool handshakeDone;`、`:1211` |
| 链路状态变化插桩点 | `Opd2515WifiNet.cpp:135 postLink(bool up)`、`:281`；`Opd2515Ethernet.cpp:892 gWifiLink = up` |
| `ifnet_t` 句柄 | `Opd2515Ethernet.cpp:693 bsdIfnet()` |
| 符号表机制 | `board/opd2515/scripts/net-ether-26C5035r.json` |

**改动点**
1. 新增 `extern "C" errno_t ifnet_set_link_quality(ifnet_t, int);` 声明（参考一加 `Sm8750Wifi80211.h:51`）并在符号表中解析
2. 把 `linkQuality()` 纯函数抽成零内核依赖头文件（满足 `AGENTS.md:56` 的「同源主机单测」要求）
3. 在 `postLink()` 内部按 `quality != fLinkQuality` 才调用（参考一加 `Sm8750Wifi80211.h:1308-1312`）
4. 建议同时移植一加的「每 5 秒向固件要一次信标信号」（`CHANGELOG.md:264`），否则 RSSI 是加入网络前扫描到的陈旧值

**先决验证（改码前必做）**
在实机用 `scutil`/`ioreg` 核实 LinkQuality 当前是否真的为 `off`、`apsd` 是否真的未连接。**这是 E3 证据的前置条件**——如果本来就正常，这个任务应取消。

**验收**
- `scutil --nwi` / `ioreg` 显示 LinkQuality 非 off
- `apsd` 连接成功；iCloud 登录/同步、APNs 推送可用
- Gate C 单测覆盖 `linkQuality()` 的 5 个边界（未授权 / rssi=0 / ≥-75 / -75..-82 / <-82）

---

### T3 — Xcode 模拟器 / cryptexd【分两步，第二步有阻塞】

**根因（E2 级，证据链闭合）**

```c
// board/opd2515/patches/xnu/0015-opd2515-awdl-allow-wifip2pd.patch:18
static TUNABLE_STR(native_deny_exec, 256, "deny-exec",
    "/usr/libexec/mobileactivationd,/usr/libexec/cryptexd,/usr/libexec/wifip2pd");
```
补丁说明 `:6-7` 作者自述：
> "Avoids overflowing XNU's 1024-byte BOOT_LINE_LENGTH with an explicit `deny-exec=...` override **while keeping mobileactivationd and cryptexd denied**."

证据链：命中 → `exec_check_permissions()` 返 `EPERM` → Issue #98 的 `posix_spawn(/usr/libexec/cryptexd), error 0x1 - Operation not permitted` 逐字对应 → `launchctl print` 的 `runs=747` / `exit code=78(EX_CONFIG)` → `/private/var/run/com.apple.security.cryptexd/mnt` 无人管理 → `simdiskimaged` 注册阶段悬停 → `State: Copying / Mounted: NO`。

**关键对比**：一加上游 deny-exec 默认列表**只有 `mobileactivationd` 一项，从不含 cryptexd**；且 v0.11.1（commit `eafb14c8`）把整个机制删掉，提交说明直指 OPPO 现在踩的坑：
> "launchd keeps the job loaded and **retries the spawn every 10 s**" —— 他们实测 mobileactivationd 10 分钟 68 次、App Store 挂 55 秒。

**步骤 1：解除内核禁止（低成本，但不要单独做）**

- 覆盖通道已存在且可用：boot-arg 名就叫 `deny-exec`，写空串即整体关闭
- **零命令行开销的做法**：`0035-opd2515-builtin-boot-args.patch:31-38` 已把 `PE_parse_boot_arg_str()` 改成「命令行缺失则回落 `PE_builtin_boot_args`」，而 `TUNABLE_STR` 正走这条路径。因此在 `board/opd2515/package/KeyStoreProbe.cpp:24` 的 `PE_builtin_boot_args[]` 加一行 `deny-exec=/usr/libexec/mobileactivationd` 即可解禁 cryptexd
- 补充事实：当前 `kernel_args` 拼接后 935 字节、距 1023 上限还剩 88 字节，而 `deny-exec=/usr/libexec/mobileactivationd` 只占 40 字节——`0015` 补丁「会撑爆 BOOT_LINE_LENGTH」的理由在当前配置下**并不成立**
- **必须同时做**：按一加 `image/disabled-jobs` 的做法 `launchctl disable system/com.apple.mobileactivationd`，否则只是把问题从「cryptexd 起不来」换成「mobileactivationd 每 10 秒重试 + App Store 悬停」

**步骤 2：磁盘布局阻塞项（与 T8 绑定）**

OPPO 当前是 **SystemOS union over SystemCryptex + bindfs**（`patches/xnu/0022-*.patch:6-25`、`0030-*.patch:6-28`），这正是一加所说的 "the earlier **static cryptex union**"。一加是在换成**单容器 APFS 卷组、OS cryptex 原样放 Preboot 卷**之后才敢重新启用 cryptexd（commit `1642ed76`）：
> "With the single-container APFS volume group, stock cryptexd starts cleanly and manages `/private/var/run/com.apple.security.cryptexd/mnt` so Xcode can mount iOS Simulator Runtimes."

**未找到任何证据表明 stock cryptexd 能在 union 布局下工作。** 所以步骤 1 做完后若仍失败，不要继续在 deny-exec 上投入，转 T8。

**验收**
- 步骤 1：`launchctl print system/com.apple.security.cryptexd` 的 `last exit code` 不再是 78，`runs` 停止增长
- 最终：`xcrun simctl list runtimes` 能列出已安装 runtime，`Mounted: YES`
- 回归：`mobileactivationd` 禁用后 Apple ID / App Store / iCloud 不回归（这是 OPPO 已实现的能力，不能破坏）

---

### T4 — 接入 macOS 原生低电量模式【低难度，内核机制已齐】

**现状：内核侧已有全部机制和实测标定，只差 macOS 侧的一条通路**

OPPO 已有的（`board/opd2515/package/Opd2515PowerProto.h:445-506`）：

```c
enum ThermalProfile : uint8_t {
    kThermalProfileBalanced = 0u,   // 默认
    kThermalProfilePerf     = 1u,
    kThermalProfileLegacy   = 2u,
};
```
每档 11 个字段（Die 软/硬限温、压力三级跳变点、Prime 3.80 GHz boost 允许温度、全核热上限 `mcHotCapKhz[2]`、壳温偏移、GPU 是否与 Die 解耦、GPU 四级压力 MHz 上限 `gpuShellCapMhz[4]`）。

实测标定（`Opd2515PowerProto.h:471-475`）：
- Balanced：GPU 86/81 °C，**~7.89 W**，975 MHz，1951.7 GFLOPS；CPU 限温 80/86/92 °C，mcap 2800/2500 MHz
- Perf：GPU 98/93 °C，**~9.06 W**，1053 MHz，2104.7 GFLOPS；CPU 84/89/95 °C，mcap 关闭
- Legacy：mcap 2500/2400 MHz，GPU 压力档 795/646/403 MHz

切换入口（**唯一缺口**）：
- 串口：`Opd2515ThermalPower.cpp:1872-1889` `thermal profile <0|1|2>`
- 内核 C API：`:2219-2231` `opd2515_thermal_get_profile()` / `opd2515_thermal_set_profile(uint32_t)`
- 应用：`:669-679 applyThermalProfile()`（原子发布 `profile` + `profileGen`）

**一加的完整链路（4 段，可照抄）**

1. macOS 感知：**不是 notify token、不是 IOPM**，而是 `NSProcessInfoPowerStateDidChangeNotification`（`userland/thermald/erhai-thermald.m:205-211`）+ 启动时同步一次（`:212`）
2. 去抖 + 写 sysctl：`:70-89 sync_low_power_mode()` 读 `NSProcessInfo.processInfo.lowPowerModeEnabled` → `sysctlbyname("machdep.sm8750_policy_lpm", …)`
3. 内核策略：`Sm8750Policy.cpp:363` 注册 `CTLTYPE_INT|CTLFLAG_RW|CTLFLAG_LOCKED` sysctl；`Policy.h:127-134` 映射为 `Profile::saver`；`Policy.h:63` `kPowerSaverGpuKhz = 342000`
4. 驱动限频：`Governor.h:50-52 kLowPowerCapKhz = 2400000`（注释：固件能耗模型的能效拐点），`:55-58 effectiveCapKhz()` 与用户手动 cap 取较低值
5. 常驻方式：`org.erhai.thermald.plist:9-15`，root LaunchDaemon，`RunAtLoad` + `KeepAlive`，**零轮询零定时器**

**OPPO 改动点**
1. 加一个 `kern.opd2515.lpm` RW sysctl —— 照 `Opd2515HwMon.cpp:984-990` 已有的 `kRwIntRoot` / `regChild` 模式，**约 10 行**
2. 新建 ~200 行 LaunchDaemon（照抄 `erhai-thermald.m` 结构），映射 `lowPowerModeEnabled` → `opd2515_thermal_set_profile()`
3. 档位映射：低电量 → Balanced（或新增一个更保守的 Saver 档）；关闭 → 用户上次选择
4. 可选：同时把 `thermal-state` 反向桥接成 `com.apple.system.thermalpressurelevel` notify token（一加 `erhai-thermald.m:41-67`），让 `ProcessInfo.thermalState` / powerd 正常工作

**建议顺带做的三档 UI**：现有三档只能串口切换，接入 sysctl 后可在 `OPDTouchControl` 加一个「高性能 / 均衡 / 低功耗」选择器——这正是原始清单第 4 项想要的东西，且**不需要重写任何电源管理逻辑**。

**验收**
- `ioreg -r -n Opd2515ThermalPower -l` 能读回生效上限
- 系统设置 → 电池 / 控制中心切换低电量模式，`opd2515_thermal_get_profile()` 同步变化
- 8 线程满载对比最热核心温度与整机 mW（需先做 T5 的频率驻留直方图才能证明 CPU 真的待在上限以下）

---

### T5 — 每档频率驻留直方图【T4/T6 的验证前置】

**为什么必须先做**：没有它就无法证明 T4 的限频和 T6 的退避真的生效，E3 证据不成立。

- 一加做法：`userland/bench/erhai-bench.c:1287-1311` 读 ioreg 的 `cpu<d>-levels-khz` × `cpu<d>-residency-ms` 差值
- OPPO 现状：只有瞬时频率 + C-state 残留（`sys snap` 的 `cstate=%u(%u/%u/%u%%)`），**无每档驻留**
- 改动点：SCMI 档位表已在 `gScmi.dom[d].levels`，加 per-level 驻留计数器累加进 `kern.opd2515.telemetry`（`Opd2515TelemetryProto.h`），并在 `opd-hw-check.c:139-168` 的 JSON 中暴露
- 难度：低

---

### T6 — 调频器空闲退避

**根因（E2 级）**

```c
// board/opd2515/package/Opd2515ThermalPower.cpp:1148-1171
while (gGov.runRequested != 0u) {
    if (opd2515_lpm_is_sleeping()) {
        IOSleep(250u);
    } else {
        assert_wait_timeout(&gGovWakeEvt, THREAD_UNINT, 12u, NSEC_PER_MSEC);
        thread_block(THREAD_CONTINUE_NULL);
    }
    govTickOnce();
}
```
只要不在深睡就**无条件每 12 ms 唤醒（~83 Hz）**，每次 `govTickOnce()` 读 **49 路 TSENS**（`:956`）。唯一退避是深度睡眠路径的 250 ms（`:1154-1155`），**「屏幕亮着但桌面空闲」没有任何退避**。

对比一加 #350：GPU 邮箱空闲轮询 10 Hz → 1 Hz。

**改动点**
- 现成的空闲信号已在驱动里但没被用在这里：`opd2515_buttons_is_screen_off()`（已声明于 `:34`）、`opd2515_ui_swap_abs` / `opd2515_ui_fast_swap_abs`（`LegacyDisplayProbe.cpp:321,334`）
- 桌面空闲（无 swap 活动 + 温度远低于 `dieSoftDeciC` + 无 BG cap 状态变化）时节拍退到 48–100 ms
- 有活动 0-tick 立即恢复——`gGovWakeEvt` 的 `thread_wakeup` 机制已在（`:1145`），`opd2515_gov_wake_on_input()`（`:1134-1147`）也已存在

**必须回归的不变式**
- `tcap` 预测限温不被破坏
- `bgCapStep()` 的 `enterTicks=2`（24 ms）语义（`Opd2515PowerProto.h:1791-1836`）——退避后这个计数的时间含义会变，需要改成按绝对时间而非 tick 数

**注意已经做对的部分**：GPU BO 退休走的是**自熄火延迟 thread_call**（`Opd2515AgxAccelerator.cpp:1100-1121,1162-1172`），队列空 → 零定时器，这一块不要动。

---

### T7 — GPU 内存管理（Issue #85）

**根因分层（已完成 E2 级定位）**

内核侧**已排除**：
- `mBoAlloc`（`Opd2515AgxAccelerator.cpp:2441-2543`）纯按需分配、零预热
- 客户端创建只分配 64 槽元数据（`mount()` `:1830-1831`，约 10 KB）
- **无内存池、无缓存、无 free list**（全文 `pool`/`freelist`/`prewarm`/`preallocat` 零命中）
- `boHold` 延迟释放队列**证实无泄漏**（报告者的 `sync:5618,def:0,ret:0,pend:0` 解读正确）

指向用户态的指纹：**315 MiB / 204 ≈ 1.54 MiB/BO，334 / 218 ≈ 1.53 MiB/BO**，平均值高度一致 → 固定尺寸批量分配（典型 Metal heap/ring/staging 池）。

内存为何不可见：`inTaskWithOptions(**NULL**, ...)` 宿主 task 为空 → 不属于任何进程 vm_map → 不进 `phys_footprint`、Jetsam 看不见；`prepare()` 无条件 wire；`agx_zero_and_push_phys`（`:2485`）强制 touch 全部页。代码注释自己标了这是 "prime suspect row"（`:1502-1503`）。

**一加踩过完全相同的坑**（`0031-turnip-darwin-idle-trim-reclaim.patch:8-27`）：
> WindowServer 的 BoAlloc 失败、纹理被拒 OutOfMemory、**SkyLight 五分钟内 abort 两次**。当时**十九个 GPU 进程持有 GPU 内存，而它们没有一个处在框架会清理的内存压力之下（memory_pressure: 22% 空闲）：每个进程缓存或已释放的东西都留着。**

**核心洞察**：当显存是 wired 系统内存时，**macOS 的 memory pressure 阈值根本不触发**。这解释了 #85 为何能一路吃到 Jetsam 杀 1720 个进程。指望系统自动回收是无效的。

#### T7.1 补可观测性（本仓内，纯内核侧，立即可做）

| # | 改动点 | 动作 |
|---|---|---|
| a | `Opd2515AgxAccelerator.cpp:1759-1761` | 删除 `if (subs == 0 && waits == 0) { continue; }`——这 3 行正是让 #85 成为盲区的元凶 |
| b | `:1742-1757`（`IOLockTryLock` 之后、`:1758 IOLockUnlock` 之前） | 插入逐槽循环（照抄 `:1630-1662` 的形状），累计 `count_`/`cap_`/`own_bytes`/`imp_bytes`/`views`/`largest` |
| c | `:1763-1772` | 格式串补 `bos=%u/%u own=%lluMB imp=%lluMB views=%u` |
| d | `:1774` | `[agx] END` 行补 `own_total=%lluMB imp_total=%lluMB` |
| e | `:2133-2138` | GPU hang 时「故意泄漏」的 wired 字节加全局计数器并在 END 行暴露（同类还有 `icegpu_tlbkeep=1` 的 `:2112-2119`、`:2932-2944`） |
| f | `scripts/daily_workload.py:476` | 新增 `parse_agx_mem` 解析 (d) 的总量，纳入 `diff --strict` 回归门禁 |

**并发契约（不可破坏）**：必须先取 `agx_clients_lock` 再 `IOLockTryLock(c->lock_)`（`:1504-1506,1590-1591` 注释），对 busy 客户端只能计入 `busy++` 不可阻塞等待——这是 `stop()` 用的锁序。

**注意：仓库里已有两个现成工具，不改一行代码就能补齐 E2 证据**
- `icerender=<s>` boot-arg → `renderRows`（`:1593-1691`）：**≥32 MB 门槛会打印静默客户端**的 `bos/views/own/imp/largest`
- `icemem=<s>` boot-arg → `memRow`（`:1508-1575`）：打印全局 `own_all`/`imp_all` + Top 6 进程
**第一步应该是用这两个开关复现 #85 并取证，而不是先改代码。**

建议照抄的两个一加做法：
- **BO 按大小分 5 档统计**（`NativeAdrenoUserClient.h:66-72`，<1MiB / 1-16 / 16-64 / ≥64 / imports）。动机注释原文：「WindowServer 持有 1.2 GiB 自有 BO，而没有任何东西说明它们是什么」
- **结构化拒绝原因**（`NativeAdrenoUserClient.h:51-87`）：每个 why 码配具名字段并逐码注释。动机：「首批桌面只会说 `BoAlloc -> BadArgument` 和不带任何数字的 `NoMemory`」

#### T7.2 内核侧止血（可选，治标）

`Opd2515AgxAccelerator.cpp:2446` 的参数校验处新增 per-connection own 字节总额上限（字段加在 `:1352` 的 `cap_, count_` 旁），超限返回 `kIOReturnNoMemory`。
**注意 `count_` 的增减点有六处**，加字段时都要同步：`:2533`(alloc)、`:2578`(import)、`:2955`/`:2944`(free)、`:2176`(shut)、`:2132`(hang 泄漏)。

#### T7.3 根治（必须出仓库 → `GuangYiDing/AdrenoMetal` 的 `opd2515` 分支）

**落点规则**：`AGENTS.md:43-46` 规定本仓只保留 `board/opd2515/patches/xnu/`，AdrenoMetal 是 7 个独立 Fork 之一，**严禁在本仓重建其 patch 目录**；改动合入 fork 后同步更新 `scripts/setup_build.sh` 的 `UNIXNU_COMMIT`。

- 当前版本只锁到 `UNIXNU_COMMIT="3af1880"` 这一层，AdrenoMetal 自身 commit 由该 UniXNU 的 submodule gitlink 决定、本仓不可见
- 头号嫌疑：`CHANGELOG.md:120` 的「**AdrenoMetal 4 槽并发 MTLCodeGen 与 Apple 沙盒原生着色器缓存**」（Wave 1–4B）
- 同时检查 `UniXNU@3af1880` 内的 `turnip-darwin-kmd.patch`、`turnip-darwin-runtime-capabilities.patch`（源码注释 `:866-870,2451,930-934` 有引用）

**三层可移植解法（全部不依赖 SM8750）**
1. **跨进程 reclaim 广播**：BoAlloc 拿不到内存时 `notify_post("<project>.gpu-reclaim")`（每进程最多 50 ms 一次），所有注册进程立刻交还全部缓存，然后按 **4/8/16/32/64 ms** 阶梯重试；接收端用 `notify_register_dispatch`
2. **每进程空闲老化**：缓存 BO 超过 2000 ms 无人认领就还给内核，由**只在「有缓存或有待 fence 的已释放 BO」时才武装的一次性 timer** 驱动（leeway 取 age 的一半、最多 1 秒），空闲且无缓存的进程永不被唤醒
3. **按角色而非地址空间给缓存预算**（`0039-turnip-darwin-bo-cache-panel-budget.patch:18-25`）：render server 保留 6 个全屏 surface + 16 MiB 小 BO（面板分辨率 ×4 字节）；其余客户端一律 16+8 MiB。理由：后台守护进程本来就已到 jetsam 限额（约 86 MB）
4. 配套：**小 BO（≤1 MiB）独立预算**（`0018`）+ **小 BO 顶部 VA 分配**（`0055`），防止小的命令流/描述符 BO 钉在大 surface 释放后的洞里

**一加踩过、可以跳过的三个坑**
- 不要为 tiler 写硬性 GMEM 偏好（他们 #57/#127 加、0.7.3 回退、0.12.2 才根治，代价 77 fps vs 116 fps）
- 不要指望 macOS memory pressure 通知（见上）
- 空闲 extent 表不要开小（512 不够；约 1000 个混合大小 BO 碎出约 500 个 gap 后，每次需要 slot 的 release 都被静默丢弃，池在一次开机内慢慢漏干）

**验收**
- 20+ GPU 客户端同时存在时，wired 内存不再线性增长
- 应用退出后内存正常回收
- Safari / 微信 / VS Code 并发稳定，无 Jetsam 风暴
- GPU 错误不引发整桌面卡死（需配合 T9）

---

### T8 — APFS 结构与 macOS 26C62 迁移（建议打包为同一大版本）

#### T8.1 版本迁移（W1 为阻塞项）

**有利基线**：两边 XNU 同为 `xnu-12377.121.6`，共享 UniXNU `profiles/os/macos-27.3-26C5035r` 补丁集；一加已走通并留下三次提交可抄（`1fc9d07a` / `90c912a6` / `a8490c70`）。

| 工作项 | 依据 | 量级 | 风险 |
|---|---|---|---|
| **W1 launch constraints 补丁【阻塞】** | 一加 `local/codesign-pass-exec-and-the-caller-in-launch-constraint-data.patch`（137 行，改 `bsd/kern/kern_cs.c` + `kern_exec.c`）。正式版 AMFI 多读 `launch_constraint_data_get_is_exec` / `_get_caller_is_platform_binary` / `_get_caller_is_xpc_launcher` 三个字段 | 小（可直接移植） | **不做则 AMFI 无法链接进 KC，系统起不来**（补丁 `:11` 原话） |
| W2 重建 SHNGROOT 三窗口 pin | `scripts/build_shngroot.py:58-104`（IPSW URL `2026FallSeed`→`2026FallFCS`、3 组 `image_bytes`/`blocks`/`volume_uuid` + 6 个 SHA-256） | 小（机械） | 中（需 ~55 GiB 临时空间 + 完整下载） |
| W3 重导 5 份 ABI JSON | `board/opd2515/scripts/{hid-device,legacy-display,net-ether,software-aes,usb-xhci}-26C5035r.json` + `build-opd2515-drivers.py:2006,2049,2100,2488,2561` 五处硬 `require(kernelcache_sha256)` | 中–大。一加有 `xhci-abi.py check-kc` / `awdl-abi.py` 自动核对，**OPPO 无等价工具** | 中–高 |
| **W4 `text_fixups` 字节偏移重定位【最易出错】** | `board/opd2515/board.toml:108-180`，8+ 条 dyld_shared_cache 绝对偏移（WindowServer 8-bit BGRA、QuartzCore、CoreUI、SkyLight、MenuBarAgent、appstoreagent、Sharing/sharingd/rapportd）。**一加完全没有这类东西** | 大 | **高**。错一条 = 黑屏 / 触控偏移 / AirDrop 失效 / App Store 不识别 |
| W5 内核集合段偏移 | 一加改 `pins/kernel-build.lock.toml:47-64`（`__DATA_CONST` 起 +0x4000 / +0xc000）；OPPO 等价数据在外部 `work/UniXNU` | 中（不透明） | 中 |
| W6 私有结构核对 | 一加结论：**仅地址变化、结构不变**（commit `a8490c70` 仅 7 行）。OPPO 对位：`Opd2515WifiAwdlCore.h:87-233`、`Opd2515WifiScan.h`、`Opd2515Ethernet.cpp`、`Opd2515XhciHost.cpp`、`Opd2515Backlight.cpp`、`Opd2515AgxAccelerator.cpp` | 中（核对量大、改动量小） | 低–中 |
| W7 版本号替换 | 232 处 / 45 文件；`prepare_runtime_inputs.py`(28)、`root_policies_host_test.cpp`(19)、`ota_local_build.py`(16) 最密集 | 中 | 低 |
| W8 OTA 双版本共存 | `OPDUpdaterCore.swift:28-32,990-1037` 需同时认 26C5035r 与 26C62 的 `vroot_content` | 中 | 中 |
| **W9 上游 UniXNU profile【外部依赖】** | 需要 `profiles/os/macos-27.3-26C62/`（含 `window-memory-excluded-ranges` 等内存窗口补丁） | 不可控 | **高** |
| W10 存量用户迁移 | 根盘 `vroot_content` 变 → 所有已装用户需重建 16.395 GiB 根盘；但 **Data 卷可保**（`SHNGDATA` 与根盘解耦），比一加的「必须重装」处境好 | 中 | 中 |

**强烈建议的前置重构（与换不换版本无关，但做了之后下次换版本成本降一个量级）**：
建立 `pins/apple.lock.toml` 等价物，把 `build_shngroot.py:58-104`、`board.toml:20/263`、`build-opd2515-drivers.py:30`、`OPDUpdaterCore.swift:28-32` 的硬编码收口到单一锁文件 + 一个 `fetch-inputs.py` 式的 `pin` 子命令（一加 `tools/fetch-inputs.py:19-27` 可直接参考，含 `BuildManifest.plist` 的 `ProductBuildVersion` 校验）。
再为 `text_fixups` 写一个**按符号名在 dyld cache 里查**的自动重定位器，而不是记死偏移。

#### T8.2 APFS 结构：建议先做「半步方案」

**当前限制**（`docs/FIRST_TIME_INSTALL.md:494-509`、`Opd2515RootWindows.cpp:1088-1091`）
- 根镜像固定 16.395 GiB，6 个 SHA-256 硬钉
- Data 窗口**固定在 20 GiB 偏移**，根镜像只占 16.4 GiB → 中间永久浪费 **3.6 GiB**，尾部再浪费 **1 GiB**
- `SHNGDATA` 头绑定种子逻辑大小与 SHA-256 → **首次 `--init-data` 后不可无损扩容或换种子**
- 容量档位是离散枚举 `DATA_GIB_TIERS = (328,150,118,86)`（`installer/proto/step_ids.py:117`）
- `grow_data_seed.py` 只能在 macOS 上跑（`:7` 依赖 `hdiutil`/`diskutil apfs`），与「无 Mac 也能装」的卖点冲突
- 跨容器卷组是**模拟的**，需 2 个重型 XNU 补丁 + 1 处 `appstoreagent` 字节 patch 维持

**有利条件：持久层格式已经同源** —— 两边都是 `SHNGDATA` 头 + 位图 + 页、`DBRDISK1` 空种子，均来自 UniXNU `NativeRamBlock/PersistOverlay.h`（对比 `scripts/grow_data_seed.py:44-57` 与一加 `image/apfs-tools/scripts/data_store.py:24-30`）。一加只多一个 `SHNGEXT1` 扩展头（标记 `SELF_CONTAINED|SYSTEM`）。

**真正的难点不是容器布局，是根信任模型**：OPPO 的 VerifiedRoot 用 `.vroot` 做固定偏移只读窗口的 4 KiB 块级哈希表（`build_shngroot.py:1031-1037`，启动时 136 MiB 常驻），与「可原地扩容的单容器」语义冲突。**一加根本不用这套**（`docs/ARCHITECTURE.md:106`：内核把构建时记下的 System 卷作为根卷挂载，靠 trust cache + boot policy `lp-sip0=2`）。所以完整单容器化**不是移植，是换一套根信任模型**。

**推荐的半步方案（风险可控，解掉 4 个限制）**
1. 保留 SHNGROOT 三窗口只读结构与 VerifiedRoot 不动
2. 把 Data 窗口起点从硬编码 20 GiB（`Opd2515RootWindows.cpp:1088 kRootGuardBlocks`）改为「根镜像末尾对齐后紧接」→ 回收 3.6 GiB
3. 移植一加 `image/apfs-tools/scripts/grow-data-store.py` 替换 `scripts/grow_data_seed.py`，实现 **Data 就地无损扩容**（含 `spaceman_expect()` 对 macOS 27 apfs kext `spaceman_sanity_check` 的复刻，注意这是版本敏感的逆向产物）→ 解掉「选错档位就要重装」
4. 引入 `apfs_vm.py` 式的 KVM 隔离 + `mkapfs`/`apfsck`，让扩容能在 Linux/平板上跑 → **反而强化「无 Mac 也能装」的卖点**

完整单容器化留到根信任模型决策之后，且必须与一次接受「重装 macOS」的大版本绑定发布。

---

### T9 — GPU 故障恢复（一加最值得抄的第二块）

OPPO 现状：`unmapAll(idle=false)` 在 GPU hang 时**故意泄漏全部 BO**（`:2131-2138`），没有恢复机制。

一加方案（`drivers/soc/gpu/Sm8750Gpu/adreno830/A830Recovery.h`，393 行实现 + 2000+ 行测试）：
- **两类故障严格分开**（`:8-10`）：SMMU page fault **只罚一个连接**（按 FAR 归属），只有 hang 类才走全局恢复
- 11 步恢复流程（`:12-17`）：gate → 关中断 → 快照 → GBIF halt → GMU forceOff → 固件重载 → hw_init → resume → 唤醒 fence waiter → 恢复中断 → 开 gate
- **归责 + 重放**（`:22-26`）：只 fault 肇事连接（CP 停在的那个 job 算完成），**其余在飞 job 全部重新入 ring**，「无辜客户端（WindowServer 优先）保住设备和画面」
- **不设全局 hang 计数上限**（`:20-21`，对齐 Linux msm），只有恢复自身某步失败才永久丢设备
- 三态 gate 通过**只读共享 fence 页 + epoch** 暴露给用户态（`NativeAdrenoABI.h:151-174`）
- **故障注入 sysctl**（`Sm8750Gpu.cpp:1140-1196`）：`fault_test` 直接报故障、`fault_hold` 制造真实 hang 且 culprit 已知
- 实测：Safari GPU 进程与 WindowServer 各制造 2 次真实挂死，**4 次全部恢复、会话保留**（`CHANGELOG.md:278`）

**移植建议**：**先把两个故障注入口和 `tests/hang-recovery.cpp`（829 行）搬过去，再写恢复逻辑。** 看门狗参数照搬 Linux（250 / 500 ms，`A830Recovery.h:99-101`）。

---

### T10 — 802.1X 企业认证（P3）

**根因**：`Opd2515Wpa2.h:528` 和 `:948` 两处都做了 AKM clamp：
```c
const uint8_t akm = (akmSuite == kRsnAkmSae || akmSuite == kRsnAkmPskSha256) ? akmSuite : kRsnAkmPsk;
```
→ **AKM 1（802.1X）与 AKM 5（802.1X-SHA256）被静默降级为 PSK**。

一加三层实现（认证本体复用系统 `eapolclient`）：
1. 内核驱动 PMK 入口 + 平台签名校验 + 关联代际绑定（`WifiAssocSnapshot.h:50,118-119`；安全模型见 `SECURITY.md:14`）
2. 内核数据通路 EAPOL 分流（`WifiDp.h:767-780`，EtherType `0x888e` → 802.1X 端口，默认不进 en0）
3. root 独占单客户端内核控制套接字（`WifiNet.h:43`）+ 用户态 `sm8750-wifi-supplicant`

**有利条件**：`userland/wifi-services/sm8750-wifi-supplicant/EnterpriseState.h` 是**纯 C11、152 行、零依赖，可整文件移植**（含 `ent_akm_is_enterprise()` 与按 AKM 选 EAPOL-Key descriptor version）；OPPO 的 EAPOL-Key 解析/MIC/GTK 解包（`Opd2515Wpa2.h:1016-1127`）与 EAPOL 优先级 TID（`Opd2515WifiDpProto.h:380`）已齐备。
**注意一加踩过的坑**（`CHANGELOG.md:127`）：有的 AP 在关联后约 10 ms 就发出唯一一次 EAP 请求，早于系统认证进程开始监听 → 必须把该帧留存到监听开始后再交付（`EnterpriseState.h:19-21` 的 `early_m1[]`）。

---

### T11 — 系统服务验证（极低成本，先测后改）

**判断依据**：一加为 SMB/NFS/Spotlight 付出的全部工程量（kext 段重定位、`desktop-kc-keep.txt` 保留清单、launchd 停用表收敛）**都源于它自建 kernel collection 时裁剪了 kext**。OPPO 用 Apple 原厂 KernelCache + `XnuPrelink` 注入（`docs/BUILD_FROM_SOURCE.md:223`）、**不裁剪 kext、也没有任何 launchd 停用清单** → `smbfs`/`nfs`/`autofs` 大概率原生就在。

**任务：纯实机验证，不改代码**
1. `mdutil -s /` / Spotlight 搜索是否可用（一加修的是 `CONFIG_VOLFS` 导致 `mds` 的 `_oidParentForOid` 报错；OPPO 有自己的 ROSV/bindfs 改造 `0022`/`0030`，需实测是否触发同类问题）
2. 连接 SMB 共享（`smb://`）、NAS
3. NFS 挂载
4. `opendirectoryd` 健康检查
5. 结果写入 README 支持表（T0.2）

**只有实测失败才进入代码阶段。** 若 Spotlight 失败，参考一加 `local/vfs-enable-CONFIG_VOLFS-and-traverse-union-mounts-in-volfs.patch`，但注意与 OPPO 的 `0022-*.patch:367`（`vnode_getfromid`）冲突面不小。

---

### T12 — 蓝牙 HID 键盘（低成本，若你要用第三方键鼠）

OPPO 蓝牙只声明 A2DP/HFP（`README.md:178`），HID keyboard/mouse profile 无实现或声明。
**唯一可借鉴且通用的一条**：一加 #287（`CHANGELOG.md:155`）—— 键盘经蓝牙提供的 HID 报告描述符有 **567 字节，超过 ATT 属性 512 字节上限**，系统只读到前 516 字节；**把 GATT MTU 改为 512** 后系统读得到完整描述符。任何第三方蓝牙键盘都会撞同一上限，这是低成本改动。

---

## 第三部分：派发给 AI 开发的强制约束

这些不是建议，是本项目 CI 会拦截的硬性要求。**把这一节原样贴给执行开发的 AI。**

### 3.1 E0–E3 证据门禁（`AGENTS.md:65-71` + `.agents/skills/opd2515-rca/SKILL.md`）

凡涉及**性能 / 发热 / 功耗 / 掉帧 / 掉线 / 稳定性**的改动，每条论断必须标注等级：

| 等级 | 定义 | 可用于 |
|---|---|---|
| **E0 假设** | 看症状或读代码的猜测，未测量 | 仅「待验证假设」章节 |
| **E1 相关** | 两个指标在同一窗口同向变动 | 仅「相关性」章节（须核对指标来源并隔离） |
| **E2 会计闭合** | 互斥分项求和 **≥ 80%** 总量，且有精确 `file:line` 符号化 | **已验证根因**（定性/占比） |
| **E3 因果干预** | 相同前置条件下的单变量 A/B 开关（关→降、开→回） | **已验证根因 + 定量影响** |

**硬规则**
- **E0 / E1 的论断严禁作为根因改码**
- 没有 E3 不得声称精确 mW/ms 收益；若某组件没有运行期热开关，只能给 E2 占比并把 mW 差标为「待测缺口」
- 引用任何派生指标前必须先核对源码定义（防 `L-17` 误读）
- 优化前后对比必须跑 `python3 scripts/daily_workload.py diff <base> <curr> --strict`，验证前置状态（`gpu_dcvs`/`gpu_ifpc`/`ddr_auto`/`freq_gov`）与窗口时长一致
- 排查 `kernel_task > 15%` 须用 `daily_workload.py profile-kernel` 完成 `LC_UUID` 精确匹配符号化
- 改码前必须完成独立只读的 **Adversarial Skeptic 四门禁审查**，并在 PR 描述贴出 E2/E3 证据摘要

### 3.2 其它铁律

| 条款 | 要求 | 出处 |
|---|---|---|
| **跨仓落点** | 本仓只保留 `board/opd2515/patches/xnu/`。`UniXNU` / `DarwinBoot` / `RamBlock` / `ArmSmmu4K` / `XnuPrelink` / **`AdrenoMetal`** / `gbl_root_canoe` 七个 Fork 的改动**必须提到各自 `opd2515` 分支**，合入后同步 `scripts/setup_build.sh` 的 `UNIXNU_COMMIT`/`GBL_COMMIT`。严禁在本仓重建其 `.patch` 目录 | `AGENTS.md:43-46`、`CONTRIBUTING.md:61-64` |
| **只读先行** | 接入/修改任何未充分文档化的 Qualcomm 寄存器块、时钟、电源或固件状态机前，先实现纯只读转储并与实机真值核对，**严禁盲写控制寄存器** | `AGENTS.md:47-50` |
| **零静默** | 协议/帧解析的每个提前 `return` 丢弃分支必须挂独立细分计数器；`MISS`/异常日志**严禁**用总成功请求数限流（`L-06`） | `AGENTS.md:49-50` |
| **Hot-Toggle First** | 新增深度休眠（`C4/CL5/SS3`）、IFPC、真息屏或激进调频特性，**首轮验证必须默认 OFF**，先经串口热开关实机验稳后再设默认开启 | `AGENTS.md:55` |
| **测试非自证** | 协议/状态机/算法逻辑必须抽成零内核依赖共享头，**内核驱动与 `tests/` 主机单测必须 `#include` 同一份生产源码**（严禁测抄写副本）。Bug 修复必须附 **Fail-before-Fix** 回归用例，预期向量来自独立权威来源（RFC/IEEE/AOSP/原厂真值），**禁止用修改后代码自身输出当断言预期** | `AGENTS.md:57-62` |
| **提交前门禁** | `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD`<br>`python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | `AGENTS.md:62-64` |
| **UI 类 Act vs Assert 分离** | 内部调试后门（`dump`/`probe`）**只允许只读断言**；驱动测试动作必须走真实物理/系统入口（`scripts/pad_ui.py` HID、真实开 App）。**严禁主观 0–10 自评分**，只报 PASS/FAIL/BLOCKED + 真实证据。须覆盖 ≥3 类控件宿主，验证 `pid_drift == {}`、`new_ips == 0`、`smmu_err == 0`，且不得篡改 `touch_mode`（`L-07`） | `AGENTS.md:72-78` |
| **固件版本与槽位** | 实机回归以 `16.0.8.310(CN01)`（`_a` 槽位）为主，**严禁破坏 `.310` 默认路径**。涉及 Wi-Fi/BT/GPU/VPU/ADSP/引导/构建的 PR 或 Issue 必须注明 ColorOS 完整版本号、Android A/B 槽位、macOS 启动槽位 | `AGENTS.md:86-93` |
| **LESSONS_LEARNED 准入** | 仅当发现**跨子系统可复用且经 E2/E3 实证**的隐蔽雷区才加 `L-XX`；普通单点 Bug 只靠 Gate C `Red → Green` 单测锁死，**严禁灌水** | `AGENTS.md:83-85` |

### 3.3 必读的平台硬红线（动电源/调频/存储前）

`docs/HARDWARE_REFERENCE.md:16` 的三条，每条都对应一次真实事故：
1. **严禁写 SCMI RX `0x17610000` 或 64-bit RMW** → 触发 `900e` Crashdump（SoC 级复位）
2. **严禁在无完整 ICC 投票时向 `MC0/SH0` 写入低带宽（< 16.5 GB/s）** → **UFS/APFS 哈希不匹配**。硅片级根因见 `patches/xnu/0034-opd2515-ufs-ddr-qos-guard.patch:1-13`：DDR ≤ 4.8 GB/s 且 ACV=0 时，UFS 4.0 Gear 5 DMA 读出现间歇性**单比特 1→0 翻转**，集中在 bit 200，**每 192 MiB 约 14%（8/56 次）**，p < 1e-6；抬到 ≥ 9.6 GB/s 后 0/98 次、18.8 GiB 零损坏
3. **新增深度休眠/激进调频特性首轮验证默认 OFF**

另见 `docs/LESSONS_LEARNED.md`：
- `L-19`（`:49-51`）：功耗/分轨消融前必须先确认 `pmset -g assertions` 无活跃 `Speaker` 音频客户端（v0.5.2 的锁屏耗电 bug 同源）
- `L-20`（`:31`）：硬件/SMMU 卸载须严格两阶段屏障，须防 `DEVELOPMENT` XNU `500 us` `ml_io_read` 超时与并发重入
- `L-07`（`:57-59`）：WCN7750 多 VDEV 并发必须「扫描期暂停 + 零静默恢复」，并保留连续失败自愈看门狗

---

## 第四部分：建议的派发顺序

### 第 1 批：零风险 / 先取证（无需等平板，或纯只读）

| 任务 | 预估 | 产出 |
|---|---|---|
| T0.1 `UNIXNU_COMMIT` 对齐 | 10 分钟 | 一行修复 |
| T0.2 README 支持表重构 | 半天 | 用户可见的能力清单 |
| T11 系统服务实机验证（Spotlight/SMB/NFS） | 半天 | 可能直接关闭 3 个清单项 |
| T7.1 用现成的 `icemem=` / `icerender=` boot-arg 复现 #85 取证 | 半天 | **#85 的 E2 证据，不改一行代码** |
| T2 先决验证：`scutil`/`ioreg` 核实 LinkQuality 是否为 off | 1 小时 | 决定 T2 是否成立 |

### 第 2 批：高性价比单点修复

| 任务 | 预估 | 依据 |
|---|---|---|
| T1 Wi-Fi 服务循环退避 | 1–2 天 | 削掉 ~125 次/秒恒定唤醒 |
| T2 Wi-Fi 链路质量上报（约 15 行） | 1–2 天 | 可能是 iCloud/APNs 不可靠的根因 |
| T7.1 GPU 内存可观测性（a–f） | 2–3 天 | 补上 #85 的盲区 |
| T5 频率驻留直方图 | 2 天 | T4/T6 的验证前置 |

### 第 3 批：中等工程量

| 任务 | 预估 | 备注 |
|---|---|---|
| T4 低电量模式接入 + 三档 UI | 1 周 | 内核机制已齐，只缺 sysctl + daemon |
| T6 调频器空闲退避 | 3–5 天 | 需 T5 验证，须回归 `tcap` 与 `bgCapStep` |
| T3 步骤 1 cryptexd 解禁 + mobileactivationd launchd 禁用 | 3 天 | 若仍失败则转 T8 |
| T12 蓝牙 GATT MTU 512 | 2–3 天 | 仅当你要用第三方键鼠 |

### 第 4 批：跨仓 / 大工程（按第 1–3 批的数据决定取舍）

T7.3（AdrenoMetal 跨进程回收）、T9（GPU 故障恢复）、T8（26C62 + APFS）、T10（802.1X）、深度睡眠、安装器。

### 不建议投入

- **CPU 调度**（OPPO 已领先）
- **Ubuntu 三系统**（设备 Linux 资产为零，非代码移植问题）
- **摄像头缓冲按需分配**（OPPO 已做对：`Opd2515Camera.cpp:779-793` 懒分配 + 非连续页）
- **亮度请求合并**（OPPO 架构上已避免：专属 worker + 位掩码合并 + 硬件 DSI DMA 而非 bit-bang I2C；只剩一行「同值早退」的微优化，收益很小）
- **触控提频调参**（OPPO 的 1.65 GHz UI 地板 + 独立 3.80 GHz Prime Boost 比一加更细）

---

## 第五部分：明确「未找到证据」的项

诚实记录，避免后续重复查找：

- 一加仓库中的 **PR #571 / #577**（最大约 #512）
- OPPO 的 **CoreML / MLModel / ANE / MobileAsset / modelcatalogd / simulator / simctl / simdiskimaged** 任何功能性实现或文档
- OPPO 的**用户态 Metal 前端源码**（含 `newCommandQueueWithDescriptor:`）—— 构建时从 `work/UniXNU` 取得，本次审计无法判定该 SPI 是否已实现
- OPPO 的 **launch constraint / boot policy (`lp-sip*`)** 实现
- OPPO 的 **UNMAP/TRIM、Auto-Hibern8、SMMU 接管、CPU 退出延迟 QoS**
- OPPO 的**顺序写性能数据**
- OPPO 本地的 **`arm64-ui-critical-tg-ageout`** 补丁（`0033` 补丁 `:6` 声称保留，但本仓 `patches/xnu/` 下无此文件，疑在上游 UniXNU）
- OPPO 的 **XNU 版本锁文件**（只有补丁正文里的 `xnu-12377.121.6` 字样）
- 两仓均未使用 **`kmutil`**
- 两仓均无 **LDAP / AD 域绑定**实现
- 一加侧的 **DDR 带宽 / UFS DMA 数据完整性问题**（无对应条目——因其走设备树 `dma-coherent` + SMMU stage-1，而非 `kvtophys` 裸物理地址 + 手工 cache 维护）
- 一加的 **Metal 版本专属适配代码**（其 Metal 为自研转译层，不绑 Apple 私有地址）
- 一加「**在平板上用 Xcode 编译**」的面向用户文档（功能上支持 Simulator runtime 挂载，但无编译文档）
