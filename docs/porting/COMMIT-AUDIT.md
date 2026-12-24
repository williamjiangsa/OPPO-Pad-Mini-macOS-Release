# S0-2 本地提交审计：`origin/main`..`HEAD`（145）

> 阶段 0 / S0-2。只读审计。范围是本地 `main` 领先 `origin/main` 的 **145** 个提交。
> 除本文件外未改任何文件。不提交、不推送。

## 0. 审计范围与基线

| 项 | 值 |
|---|---|
| 审计日 | 2026-12-24 |
| 远端基线 `origin/main` | `2cae5f8ce1618bdc926a9f8b203f816f00e581e6`（2026-12-22 `ci(release): add Telegram release notification workflow`） |
| 本地 `HEAD` / `main` | `31a17106e7e39ca2674091f7095d8a5e89fc11d6`（`Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/C'`） |
| `git rev-list --count origin/main..HEAD` | **145** |
| 派工提到的「基线 3bf3e4c」 | `3bf3e4c331afa47a58befec579ac223175c6a7e5`（`Merge .../A into .../C`，**位于这 145 之内**，距 HEAD 10 个提交、距 origin/main 135 个提交） |
| 作者 | 145/145 `William <william.jiang@dddi.com.au>` |
| 日期窗 | 全部为 2026-12-24 01:46–11:36 +1030 |

**基线澄清（事实，不是猜测）**：派工写「基线 3bf3e4c」。该 hash **不是** `origin/main`。`origin/main` 是 `2cae5f8`。`3bf3e4c` 是上一轮编排 `orch_my0sxbcy_mdwy46` 的一次工人分支互合。本审计按派工正文「领先 origin/main 的 145 个提交」执行，覆盖 `2cae5f8..31a1710`；`3bf3e4c` 只作为该窗口内的一个编排合并点列出。

本仓当前 **没有** `docs/porting/PHASE2-PLAN.md`（工人 D 只读、不创建该文件）。社区 PR 编号取自派工摘要与 GitHub 实查，供工人 A 的情报核实表交叉比对。

## 1. 分类规则

| 类别 | 判定 |
|---|---|
| **上游同步** | bump `UNIXNU_COMMIT` / `GBL_COMMIT`，或明确 cherry-pick/subtree 七个 Fork（UniXNU、DarwinBoot、RamBlock、ArmSmmu4K、XnuPrelink、AdrenoMetal、gbl_root_canoe） |
| **社区 PR 移植** | 提交说明或 diff 表明从本仓/UniXNU **已编号 PR** cherry-pick 或逐行移植 |
| **原创修改** | 本地编排工人写出的新代码/文档/测试；含对照一加 v0.14.1 **自行重写** 的骨架（不是把社区 PR 搬进来） |

「疑似重复」列只回答两件事：① 是否与 **`origin/main` 已合入内容** 功能重复；② 是否与 **未合入社区 PR**（#81/#89/#57/#85 等）主题重叠。重叠 ≠ 已移植。

77/79 非合并提交的 subject 是「指挥部工人 X 的改动」。来源按 **diff 文件与提交正文** 重建，不把含糊标题算作「来源不明」。

---

## 2. 重点 ① 来源不明的提交

**目标：零。结果：零。**

64 个有 diff 的非合并提交都能从路径+hunk 还原一句话内容。15 个空提交和 66 个合并提交都能归到三轮编排（`orch_my09e3wf_od3mwl` / `orch_my0ppjl9_fyvtpk` / `orch_my0sxbcy_mdwy46`）。没有作者不明、没有无法归类到三列之一的提交。

标题含糊是编排器写入习惯，不是来源不明。

---

## 3. 重点 ② 与 PHASE2-PLAN 所引社区编号的对应（给 A 的核实表）

GitHub 状态是 2026-12-24 只读抓取。工人 A 复核时请再打一次实时状态。

| 编号 | 远端状态（抓取时） | 本地 145 里有没有对应提交 | 本地 hash | 判定 |
|---|---|---|---|---|
| 本仓 **PR #81** 系统睡眠（Refs #52） | 仍 **open / draft**，作者写「先不要合并」 | 无 cherry-pick。有一组**独立重写的 fake-sleep 骨架** | `257cbbe` `bdd2a17` `ccae8e3` `9103c83` `0ea7944` `980ea30` `e0cc3b1` `df88fd7` | **功能重叠、实现不同**。本地 `enter_platform_sleep` 仍 stub、`platform_live=0`、`opd-sleep-en=0`。#81 是真 s2idle（PSCI CPU_SUSPEND、UFS HIBERN8、Wi-Fi WoW 等）。阶段 2 PWR 线应 **先审 #81 再写**，不要把本地 stub 当成 #81 已移植 |
| 本仓 **PR #89** UFS Auto-Hibern8（据报 −628 mW，Refs #72） | 仍 **open**，维护者 **changes requested**（Hot-Toggle First / MDSS 门控 / `UTRLDBR==0`） | 无 cherry-pick。有本地 UFS AHIT + s2idle gate | `bfa4c47` `752d959`（GPU 侧 `b93c948` 弱相关） | **功能重叠、参数不同**。本地 AHIT **1 ms**；#89 为 **10 ms + JEDEC 校验 + 暗屏 CPU/DDR/CL5 一整包**。不得把本地 1 ms 门控当成 #89 的 −628 mW 已落地 |
| 本仓 **PR #57** 闲置 OLED ULPS | 仍 **open** | **无对应代码**。本地 `1c94d8a` 是按键轮询+调度，不是 ULPS 状态机 | — | 未移植。不要和 `1c94d8a` 混为一谈 |
| 本仓 **#85** AGXBoView 预占 ~315 MiB/客户端 | 仍 **open** | 有**诊断与可选限额**，没有根因修复 | `a29a503`（dump 不再跳过 0 提交客户端）`3d0a896`（`agx_own_cap_mb` 默认 0） | dump 补丁**吻合** #85 建议的「不要跳过静默客户端」。限额默认关，符合「不得用限额掩盖问题」。`origin/main` 的 `64cf077` 修的是 `pmap_assert_free` 生命周期，**不是** #85 的预分配泄漏 |
| 本仓 **#100** / **UniXNU #428** pipe2 ABI | GitHub **#100 已 close**，评论写合入 UniXNU `15ed6ae` + 本仓 `c968677`；**UniXNU #428 仍 open** | **145 里零提交**。本 clone 无 `c968677` 对象。`scripts/setup_build.sh` 的 `UNIXNU_COMMIT` 在 origin/main 与 HEAD **都是 `3af1880`** | — | **未进入这 145 条**。A 必须核对：GitHub 评论里的 `c968677` 是否在更新后的 `origin/main`，还是只写在 issue 里、本地/当前 origin 都没有 |
| **UniXNU #413** SEP P-256 / CryptoKit `0xe00002c7` | 仍 **open** | **无对应提交** | — | 未做。`8a706ac` 只改 `deny-exec`，与 SEP 无关 |
| 本仓 **#97** 改本地密码失败（AKS `0xe00002c7`） | 仍 **open** | **无对应提交** | — | 与 #413 同一 SEP 缺口，145 未碰账户/Keybag |
| 本仓 **#98** cryptexd / iOS Simulator | GitHub 显示 **closed** | 有解禁铺路，不是模拟器修复本身 | `8a706ac` `a6cf996` `721195d` | 原创。收窄 deny-exec + 禁 mobileactivationd。**解禁 ≠ 模拟器可用**（阶段 1 V3 / DEV 线仍要编译并跑一个测试 App） |
| 本仓 **#72** 深睡 8h 3–5% | 仍 **open** | 有文档+骨架，无真 s2idle | `af291a2` `e5c1500` `257cbbe` 及后续 suspend/UFS/net gate | 手册自己写了「不是深度睡眠」。目标值不是现状 |
| 本仓 **#52** 闲置自动息屏 | 仍 **open** | 无 #57 那套 ULPS。有息屏按键轮询 | `1c94d8a` | 弱相关，未实现系统设置「不活动关闭显示器」 |
| 本仓 **#48** assertion / audiomxd | 代码已在 origin/main **PR #69** | 本地只有只读文档 | `48aec01` | 不重复开发。文档结论：无真睡眠则清 assertion ≈ 0 mW |
| 本仓 **#74/#78** Python/CLT `os.pipe` | 被 #100 指到 pipe2 | 145 无 pipe2 | — | 同 #100：不在本窗口 |
| 本仓 **#80** AirDrop / AWDL | open | 无对应 | — | `f8f0b1c` 是 LQM/apsd，不是 AWDL 僵尸 peer |
| 本仓 **#53** Wi-Fi PCSS watchdog 未重连 | closed | 无对应 | — | `2681d80` 是服务循环空闲退避，不是 PCSS 恢复后重关联 |
| 本仓 **#56** 发热/限频 | closed | 无对应修复；有调频观察性 | `89e53c6` `e0b77aa` | 遥测与默认关的 idle backoff，不是 #56 根因修复 |
| 本仓 **#103** 息屏 ADSP GLINK 卡死无声 | open | 无对应 | — | 未做。#81 含 ADSP 睡眠路径，审 #81 时一并看 |
| 本仓 **#105** 双 TFA9866 右声道 | open | 无对应 | — | 未做 |
| 本仓 **#99** Pencil 3 Pro 落笔断续 | open | 无对应 | — | 未做 |
| 本仓 **#107** 个人热点 | open | 无对应 | — | 未做 |
| 本仓 **#106** DP-HDMI EDID | open（PR 亦 open） | 无对应 | — | 未做 |
| 本仓 **#104** 输入法闪烁 area:gpu | open | 无对应 | — | 未做。不要用 `3d0a896` 限额冒充修复 |
| 本仓 **#114** 授权弹窗密码 5100 | open | 无对应 | — | 与 #97/#413 同类账户/凭据，145 未碰 |
| 一加 Pad 2 Pro **#190** LinkQuality=off | 姊妹项目缺陷（写入本地注释） | 本地重写了 LQM 映射 | `f8f0b1c` | **原创对照**，不是 cherry-pick 本仓 PR |

**给 A 的三条硬事实：**

1. 这 145 条里 **没有** 任何一次 `UNIXNU_COMMIT`/`GBL_COMMIT` 变更（两端都是 `3af1880`）→ 上游同步 = 0。
2. 这 145 条里 **没有** cherry-pick 本仓 #81/#89/#57 或 UniXNU #413/#428 → 社区 PR 移植 = 0。电源线是对照一加 v0.14.1 **重写骨架**。
3. GitHub #100 关闭词与本地 `origin/main@2cae5f8` **对不上**（本 clone 无 `c968677`）。pipe2 是否已在更新后的远端 main，必须由 A 再 fetch 核实，不能从这 145 条推断「已移植」。

PWR-01 已按 PR `.diff` 全文做技术审计（四档结论 + AHIT 1 ms vs 10 ms + s2idle 基底选择）：见 [`docs/porting/PWR-01-PR-AUDIT.md`](PWR-01-PR-AUDIT.md)。

---

## 4. 按子系统的三列清单

每个子系统三列：**上游同步 / 社区 PR 移植 / 原创修改**。空列明确写「（无）」。

### 4.1 安装器

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `23519fe` | 新增 installer/net HTTP 抓取与 digest/size 双校验（可离线单测） | A / `my09e3wf_od3mwl` | +715/−0 | 否 |
| `1903ce4` | 新增安装器前置依赖 JSON，并写 INSTALLER_GUIDE / installer README | E / `my09e3wf_od3mwl` | +98/−0 | 否 |
| `5a999e8` | 新增安装器 GitHub 产物与 devflow 网络层 | A / `my09e3wf_od3mwl` | +650/−0 | 否 |
| `e7090de` | 加固 build_shngroot 并补同源主机单测 | D / `my09e3wf_od3mwl` | +951/−73 | 否 |
| `cd95ceb` | 新增 OTA manifest 生成脚本与安装器 manifest 单测 | A / `my09e3wf_od3mwl` | +229/−0 | 否 |
| `35cbe62` | OPDTouchControl 引导流程：本机固件导入 Swift 实现 + 单测 | D / `my09e3wf_od3mwl` | +501/−0 | 否 |
| `a16d58b` | OPDUpdater 核心/系统层落地与 Swift 单测 | D / `my09e3wf_od3mwl` | +522/−2 | 否 |
| `6262a69` | 安装器 backend 骨架（blockdev/state/wifi）与协议 schema | B / `my09e3wf_od3mwl` | +4184/−0 | 否 |
| `b525f9d` | 安装器 LVGL 图形 UI（welcome/wifi/progress/error 等屏） | D / `my09e3wf_od3mwl` | +3619/−0 | 否 |
| `e8e1c18` | 新增 installer-image GitHub Actions 工作流 | A / `my09e3wf_od3mwl` | +124/−0 | 否 |
| `f40b6d1` | preflight 接入安装器协议单测 | D / `my09e3wf_od3mwl` | +429/−0 | 否 |
| `7f5dd81` | 安装器九步 runner（gpt/esp/firmware/payload/shngroot/boot…） | B / `my09e3wf_od3mwl` | +5636/−38 | 否 |
| `b7df7bf` | 安装器 GKI/initramfs/pack 构建链骨架与 pins | D / `my09e3wf_od3mwl` | +886/−16 | 否 |
| `f30d313` | 落地真实 fetch/build 阶段，产出可引导 installer.img | named / `my0ppjl9_fyvtpk` | +755/−82 | 否 |
| `9925695` | 安装器 rootfs 补 aarch64 动态链接运行时，否则 python 无法启动 | named / `my0ppjl9_fyvtpk` | +116/−9 | 否 |

### 4.2 电源/睡眠

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `af291a2` | 功耗代码只读定位扫描（power-survey，非修复） | C / `my0ppjl9_fyvtpk` | +346/−0 | 否（只读定位文档） |
| `3f7ecee` | CPU 调频 quiet-hold 拉长至 ~400ms，floor 改按域生效（对照一加 DVFS） | D / `my0ppjl9_fyvtpk` | +62/−20 | 对照一加 v0.14.1 DVFS 精神，非本仓社区 PR 移植；与 #89 暗屏 CPU 上限主题弱相关 |
| `e0cc3b1` | LPM/PSCI idle 与 0014 patch 衔接，允许 CL5 路径 | D / `my0ppjl9_fyvtpk` | +71/−7 | 对照一加 s2idle/CL5；与 PR #81/#89 的 CL5/C4 主题重叠 |
| `dcd5555` | 补 power_host_test 回归向量 | A / `my0ppjl9_fyvtpk` | +48/−9 | 否 |
| `570717a` | 调频/单测小修，对齐新 quiet-hold 常量 | A / `my0ppjl9_fyvtpk` | +13/−4 | 否 |
| `980ea30` | 补齐 LPM 实现与 lpm_host_test | D / `my0ppjl9_fyvtpk` | +370/−10 | 否 |
| `257cbbe` | 新增 s2idle 骨架 Opd2515Suspend（默认 opd-sleep-en=0，仍为 fake-sleep stub） | D / `my0ppjl9_fyvtpk` | +939/−0 | 疑似与未合入 PR #81（系统睡眠）功能重叠；本提交明确仍是 fake-sleep stub，不是 #81 的真 s2idle |
| `bdd2a17` | suspend 与 TouchHid 45s keepalive 解耦，补单测 | D / `my0ppjl9_fyvtpk` | +323/−22 | 疑似与 PR #81 / #52 主题相邻（停 keepalive 以便 macOS idle-sleep）；非 cherry-pick |
| `3fa2948` | build-opd2515-drivers 登记新电源头文件 | A / `my0ppjl9_fyvtpk` | +3/−0 | 否 |
| `ccae8e3` | GPU/DPU s2idle kOff/kOn 快照契约与恢复规则 | D / `my0ppjl9_fyvtpk` | +321/−22 | 疑似与 PR #81 GPU/DPU 睡眠路径重叠；本提交是 kOff/kOn 快照契约 |
| `df88fd7` | 新增睡眠取证 SleepForensics 与 RTC 钩子 | B / `my0ppjl9_fyvtpk` | +1142/−1 | 否（本地取证框架）。产出可作阶段 1 V6/#85 取证输入，但本身不是 #85 修复 |
| `bfa4c47` | UFS Auto-Hibern8（AHIT 1ms）与 suspend 协议头 | D / `my0ppjl9_fyvtpk` | +457/−0 | 疑似与未合入 PR #89（UFS Auto-Hibern8，据报 -628mW）及 PR #81 0044 HIBERN8 功能重叠；编码不同（本提交 AHIT=1ms，#89 为 10ms + JEDEC 校验） |
| `48aec01` | #48 IOPMAssertion 只读结论：无真睡眠则清 assertion 无功耗收益（代码已由 PR #69 修 audiomxd） | C / `my0ppjl9_fyvtpk` | +53/−0 | 否（文档）。#48 用户态根因已由 origin/main PR #69 修复；本提交论证清 assertion 目前无收益 |
| `752d959` | UFS s2idle 门控 patch 0045，睡眠前静默链路 | D / `my0ppjl9_fyvtpk` | +233/−6 | 疑似与 PR #81 UFS HIBERN8 / PR #89 REG_AHIT 重叠；本提交是 s2idle sequencer 门控 patch 0045 |
| `e5c1500` | POWER_TUNING 真机验证操作手册（标明 stub 非真睡眠） | C / `my0ppjl9_fyvtpk` | +128/−0 | 否（文档）。手册写明 enter_platform_sleep 仍是 stub |
| `d3dfb02` | 驱动构建脚本与 preflight 登记 suspend 相关对象 | A / `my0ppjl9_fyvtpk` | +11/−0 | 否 |
| `9103c83` | usbcon/UsbNet/AWDL s2idle 门控 patch 0046 | D / `my0ppjl9_fyvtpk` | +608/−7 | 疑似与 PR #81 USB/Wi-Fi/AWDL 睡眠路径重叠；本提交是 0046 usbcon s2idle gate |
| `0ea7944` | Suspend 注册进 preflight 审计 | A / `my0ppjl9_fyvtpk` | +8/−0 | 否 |
| `29a87cb` | 用户态 opd-lpmd + kern.opd2515.lpm 桥，对接低电量模式 | D / `my0sxbcy_mdwy46` | +387/−0 | 否。用户态低电量守护；与 #72 深睡目标相邻但不是 s2idle |
| `e0b77aa` | 调频空闲退避 gov_idle_backoff（默认关，串口 freq idle） | D / `my0sxbcy_mdwy46` | +157/−17 | 否。实验性调频退避，默认关（阶段 1 V5 转正对象） |
| `adabf20` | 新增 lpm_bridge_host_test | C / `my0sxbcy_mdwy46` | +253/−0 | 否 |
| `7b2a562` | ThermalPower 小修 | D / `my0sxbcy_mdwy46` | +6/−5 | 否 |

### 4.3 GPU

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `b93c948` | GPU 空闲 MINBW 默认 ON（boot-arg opd-gpu-minbw-off 可回退） | D / `my0ppjl9_fyvtpk` | +45/−9 | 疑似与 PR #89 暗屏 GPU MINBW/IFPC 节流主题重叠（#89 未合入；本提交只翻 MINBW 默认） |
| `a29a503` | gpu agx dump 不再跳过 0 提交客户端，补 leak/own/import 计数（#85 诊断向） | C / `my0sxbcy_mdwy46` | +181/−6 | 否（上游已合 64cf077 是 AGXBoView 生命周期 panic；本提交是 dump 诊断，面向未合入的 #85） |
| `3d0a896` | 新增 boot-arg agx_own_cap_mb 连接级 own 配额（默认 0=不限额） | C / `my0sxbcy_mdwy46` | +95/−5 | 否（限额默认 0；与 #85 根因修复不是同一件事。PHASE2 GPU 红线：不得用限额掩盖问题） |

### 4.4 Wi-Fi

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `f8f0b1c` | en0 上报 802.11 Link Quality（对照一加 Pad #190 LinkQuality=off / apsd） | B / `my0sxbcy_mdwy46` | +192/−1 | 对照一加 Pad 2 Pro #190，非本仓 PR。与本仓 #80 AirDrop 不是同一缺陷 |
| `2681d80` | Wi-Fi 服务循环空闲退避 200–1000ms + 关联 BSS RSSI 5s 刷新 | B / `my0sxbcy_mdwy46` | +565/−11 | 否（空闲退避）。与 #53 PCSS watchdog 掉线不是同一根因 |

### 4.5 调度/按键/USB

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `1c94d8a` | 息屏按键自适应轮询 + AMP 调度 BG/UT 不上 Prime（patch 0043） | B / `my0ppjl9_fyvtpk` | +1325/−35 | 与 PR #57 闲置 ULPS / #52 自动息屏不是同一条路径（本提交是按键轮询+调度）；弱相关 |
| `328a435` | UsbNet/usbcon 息屏轮询降频（初号 0043，后改 0044） | C / `my0ppjl9_fyvtpk` | +106/−4 | 与 PR #89 UsbNet/BT pacedOff 轮询放宽主题重叠；本提交走 usbcon patch |
| `960d61e` | usbcon 息屏 patch 改号 0043→0044，避开调度 0043 撞号 | E / `my0ppjl9_fyvtpk` | +60/−60 | 否（纯改号，无新功能） |

### 4.6 安全/系统服务

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `8a706ac` | deny-exec 收窄为仅 /usr/libexec/mobileactivationd（为 cryptexd 解禁铺路） | E / `my0sxbcy_mdwy46` | +2/−1 | 面向 #98 cryptexd/模拟器；不是 SEP/#97/#413。origin/main 无此 deny-exec 收窄 |
| `721195d` | RAM data seed 写入 launchd disabled.plist（新装自动禁 mobileactivationd） | A / `my0sxbcy_mdwy46` | +12/−0 | 配套 #98 新装 seed |
| `a6cf996` | 存量用户一次性 disable-mobileactivationd.sh | A / `my0sxbcy_mdwy46` | +40/−0 | 配套 #98 存量用户脚本 |

### 4.7 遥测/随行套件

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `071f4a3` | LiquidGlass UI 微调并改安装脚本 | A / `my09e3wf_od3mwl` | +9/−0 | 否 |
| `89e53c6` | 遥测 ABI v2：CPU 频率驻留直方图（opd-hw-check 可读） | D / `my0sxbcy_mdwy46` | +110/−55 | 否 |
| `2210257` | OPDTelemetryBridge 适配新遥测 ABI | D / `my0sxbcy_mdwy46` | +128/−15 | 否 |
| `c8b85db` | OPDTouchControl 硬件监视页：高性能/均衡/低功耗三档 | D / `my0sxbcy_mdwy46` | +252/−32 | 否 |
| `899bf79` | 更新 telemetry_host_test 对齐 ABI v2 | A / `my0sxbcy_mdwy46` | +28/−11 | 否 |

### 4.8 文档/构建

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

| Hash | 一句话 | 工人/轮次 | +/− | 疑似与上游已合或社区 PR 重复 |
|---|---|---|---|---|
| `a2f2109` | 补 .gitignore 与根目录 THIRD_PARTY_NOTICES | A / `my09e3wf_od3mwl` | +53/−0 | 否 |
| `cdc62bb` | README / 首次安装文档点到图形安装器 | A / `my09e3wf_od3mwl` | +4/−0 | 否 |
| `1c8eb20` | releases/ 增加 THIRD_PARTY_NOTICES | E / `my09e3wf_od3mwl` | +48/−0 | 否 |
| `d6aced8` | 更新 releases/SHA256SUMS.txt | E / `my09e3wf_od3mwl` | +1/−1 | 否 |
| `2ff53bf` | 构建/安装/升级文档把 UNIXNU_COMMIT 对齐 3af1880 | A / `my0sxbcy_mdwy46` | +6/−6 | 否。只把文档钉到已有 pin 3af1880 |
| `85c0bdb` | README 增加系统服务支持状态表 | E / `my0sxbcy_mdwy46` | +12/−0 | 否 |
| `f0c4ae4` | README / README_EN 双语同步系统服务说明 | A / `my0sxbcy_mdwy46` | +15/−1 | 否 |
| `c5c6cf5` | UPGRADE_GUIDE 补充升级后一次性操作 | E / `my0sxbcy_mdwy46` | +12/−0 | 否 |
| `1aa9bf8` | 新增 pins/apple.lock.toml 与 apple_pins 统一加载器 | D / `my0sxbcy_mdwy46` | +663/−60 | 否。UNIXNU_COMMIT 仍为 3af1880，不是上游 Fork 同步 |
| `8d71b7f` | preflight 小补 | E / `my0sxbcy_mdwy46` | +2/−0 | 否 |
| `03ff654` | CHANGELOG 增加 [未发布] 条目，汇总本轮本地工作 | A / `my0sxbcy_mdwy46` | +20/−0 | 否。CHANGELOG 描述本地未发布工作 |

### 4.9 编排合并与空提交

#### 上游同步

（无）

#### 社区 PR 移植

（无）

#### 原创修改

合并提交 **66** 个、空提交 **15** 个。无独立功能 diff。全部算原创编排产物，不是上游同步。

##### 空提交（15，subject 均为「指挥部工人 X 的改动」，tree 与父提交相同）

| Hash | 工人 | 轮次 |
|---|---|---|
| `5cf1606` | E | `orch_my09e3wf_od3mwl` |
| `2a0e9c6` | A | `orch_my09e3wf_od3mwl` |
| `bcb7ac6` | B | `orch_my09e3wf_od3mwl` |
| `a58cf7b` | B | `orch_my0ppjl9_fyvtpk` |
| `d2702e0` | D | `orch_my0ppjl9_fyvtpk` |
| `3905845` | B | `orch_my0ppjl9_fyvtpk` |
| `48575e4` | D | `orch_my0ppjl9_fyvtpk` |
| `768999b` | E | `orch_my0ppjl9_fyvtpk` |
| `e78c816` | C | `orch_my0ppjl9_fyvtpk` |
| `e9107f7` | A | `orch_my0ppjl9_fyvtpk` |
| `ca402f3` | A | `orch_my0sxbcy_mdwy46` |
| `136fb49` | E | `orch_my0sxbcy_mdwy46` |
| `522d3b5` | B | `orch_my0sxbcy_mdwy46` |
| `5fd187b` | D | `orch_my0sxbcy_mdwy46` |
| `66566e0` | C | `orch_my0sxbcy_mdwy46` |

##### 合并提交（66）

| Hash | subject |
|---|---|
| `99d171f` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/A |
| `e0688e9` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/D |
| `7c69648` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' into sh/orch/orch_my09e3wf_od3mwl/A |
| `5f818f8` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| `a3fc09b` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/B |
| `91ed9c0` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| `7816884` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' into sh/orch/orch_my09e3wf_od3mwl/E |
| `c8d302f` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| `1de9ac3` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/B' into sh/orch/orch_my09e3wf_od3mwl/D |
| `8bcfe9b` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/D |
| `22f9128` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' |
| `474ab8a` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' |
| `9488214` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/B' |
| `659447d` | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' |
| `2bf9162` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| `4fbdd4f` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| `b175401` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/B |
| `7aeba26` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' into sh/orch/orch_my0ppjl9_fyvtpk/E |
| `5689dd6` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| `28e16e1` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| `d94f74e` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/E' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| `ef62dae` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| `df5e8d5` | 指挥部工人 A 的改动 |
| `0947a1c` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| `c792a54` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| `c1c5cd8` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| `5296806` | 指挥部工人 B 的改动 |
| `af4865f` | 指挥部工人 C 的改动 |
| `9382d99` | 指挥部工人 A 的改动 |
| `c4d1539` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| `54038c6` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' |
| `8e6e32e` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| `189b7f9` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| `b30ba36` | 指挥部工人 D 的改动 |
| `a980f12` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| `f9721f4` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' |
| `169bb66` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' |
| `433607d` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/E' |
| `02a1cd5` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' |
| `f97e64f` | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' |
| `e0e9c19` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/E |
| `e4dbe04` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `3e8314c` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/D |
| `5ccc6e0` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/D |
| `8c1d3e2` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/D |
| `6d2b38a` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `126518e` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `31de3aa` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/B |
| `530b721` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/B |
| `e28cb03` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `41102c8` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `432bc95` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `542b9bc` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/D |
| `3419c2b` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `fb7ae86` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/C' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `961093f` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `48b270e` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `3c82f44` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/A |
| `957bff9` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `c8359b5` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `3bf3e4c` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| `a9cccd2` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' |
| `0418470` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' |
| `2ac4d9f` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' |
| `9f6c4df` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' |
| `31a1710` | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/C' |

---

## 5. 145 提交编年索引（oldest → newest）

便于按 hash 反查。类别列对这 145 条全部是「原创修改」（见 §6）。

| # | Hash | 形态 | 子系统 | 一句话 |
|---|---|---|---|---|
| 1 | `23519fe` | 内容 | 安装器 | 新增 installer/net HTTP 抓取与 digest/size 双校验（可离线单测） |
| 2 | `99d171f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/A |
| 3 | `1903ce4` | 内容 | 安装器 | 新增安装器前置依赖 JSON，并写 INSTALLER_GUIDE / installer README |
| 4 | `5a999e8` | 内容 | 安装器 | 新增安装器 GitHub 产物与 devflow 网络层 |
| 5 | `e7090de` | 内容 | 安装器 | 加固 build_shngroot 并补同源主机单测 |
| 6 | `e0688e9` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/D |
| 7 | `cd95ceb` | 内容 | 安装器 | 新增 OTA manifest 生成脚本与安装器 manifest 单测 |
| 8 | `7c69648` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' into sh/orch/orch_my09e3wf_od3mwl/A |
| 9 | `35cbe62` | 内容 | 安装器 | OPDTouchControl 引导流程：本机固件导入 Swift 实现 + 单测 |
| 10 | `071f4a3` | 内容 | 遥测/随行套件 | LiquidGlass UI 微调并改安装脚本 |
| 11 | `a16d58b` | 内容 | 安装器 | OPDUpdater 核心/系统层落地与 Swift 单测 |
| 12 | `5f818f8` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| 13 | `6262a69` | 内容 | 安装器 | 安装器 backend 骨架（blockdev/state/wifi）与协议 schema |
| 14 | `a2f2109` | 内容 | 文档/构建 | 补 .gitignore 与根目录 THIRD_PARTY_NOTICES |
| 15 | `a3fc09b` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/B |
| 16 | `b525f9d` | 内容 | 安装器 | 安装器 LVGL 图形 UI（welcome/wifi/progress/error 等屏） |
| 17 | `91ed9c0` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| 18 | `e8e1c18` | 内容 | 安装器 | 新增 installer-image GitHub Actions 工作流 |
| 19 | `cdc62bb` | 内容 | 文档/构建 | README / 首次安装文档点到图形安装器 |
| 20 | `7816884` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' into sh/orch/orch_my09e3wf_od3mwl/E |
| 21 | `f40b6d1` | 内容 | 安装器 | preflight 接入安装器协议单测 |
| 22 | `1c8eb20` | 内容 | 文档/构建 | releases/ 增加 THIRD_PARTY_NOTICES |
| 23 | `c8d302f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' into sh/orch/orch_my09e3wf_od3mwl/D |
| 24 | `1de9ac3` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/B' into sh/orch/orch_my09e3wf_od3mwl/D |
| 25 | `7f5dd81` | 内容 | 安装器 | 安装器九步 runner（gpt/esp/firmware/payload/shngroot/boot…） |
| 26 | `d6aced8` | 内容 | 文档/构建 | 更新 releases/SHA256SUMS.txt |
| 27 | `8bcfe9b` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' into sh/orch/orch_my09e3wf_od3mwl/D |
| 28 | `5cf1606` | 空 | 编排 | 空提交（工人 E，无 diff） |
| 29 | `2a0e9c6` | 空 | 编排 | 空提交（工人 A，无 diff） |
| 30 | `22f9128` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/E' |
| 31 | `bcb7ac6` | 空 | 编排 | 空提交（工人 B，无 diff） |
| 32 | `474ab8a` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/A' |
| 33 | `b7df7bf` | 内容 | 安装器 | 安装器 GKI/initramfs/pack 构建链骨架与 pins |
| 34 | `9488214` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/B' |
| 35 | `659447d` | 合并 | 编排 | Merge branch 'sh/orch/orch_my09e3wf_od3mwl/D' |
| 36 | `af291a2` | 内容 | 电源/睡眠 | 功耗代码只读定位扫描（power-survey，非修复） |
| 37 | `3f7ecee` | 内容 | 电源/睡眠 | CPU 调频 quiet-hold 拉长至 ~400ms，floor 改按域生效（对照一加 DVFS） |
| 38 | `e0cc3b1` | 内容 | 电源/睡眠 | LPM/PSCI idle 与 0014 patch 衔接，允许 CL5 路径 |
| 39 | `2bf9162` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| 40 | `dcd5555` | 内容 | 电源/睡眠 | 补 power_host_test 回归向量 |
| 41 | `b93c948` | 内容 | GPU | GPU 空闲 MINBW 默认 ON（boot-arg opd-gpu-minbw-off 可回退） |
| 42 | `570717a` | 内容 | 电源/睡眠 | 调频/单测小修，对齐新 quiet-hold 常量 |
| 43 | `4fbdd4f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| 44 | `1c94d8a` | 内容 | 调度/按键/USB | 息屏按键自适应轮询 + AMP 调度 BG/UT 不上 Prime（patch 0043） |
| 45 | `b175401` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/B |
| 46 | `980ea30` | 内容 | 电源/睡眠 | 补齐 LPM 实现与 lpm_host_test |
| 47 | `257cbbe` | 内容 | 电源/睡眠 | 新增 s2idle 骨架 Opd2515Suspend（默认 opd-sleep-en=0，仍为 fake-sleep stub） |
| 48 | `bdd2a17` | 内容 | 电源/睡眠 | suspend 与 TouchHid 45s keepalive 解耦，补单测 |
| 49 | `328a435` | 内容 | 调度/按键/USB | UsbNet/usbcon 息屏轮询降频（初号 0043，后改 0044） |
| 50 | `7aeba26` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' into sh/orch/orch_my0ppjl9_fyvtpk/E |
| 51 | `3fa2948` | 内容 | 电源/睡眠 | build-opd2515-drivers 登记新电源头文件 |
| 52 | `5689dd6` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| 53 | `f30d313` | 内容 | 安装器 | 落地真实 fetch/build 阶段，产出可引导 installer.img |
| 54 | `ccae8e3` | 内容 | 电源/睡眠 | GPU/DPU s2idle kOff/kOn 快照契约与恢复规则 |
| 55 | `28e16e1` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| 56 | `d94f74e` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/E' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| 57 | `960d61e` | 内容 | 调度/按键/USB | usbcon 息屏 patch 改号 0043→0044，避开调度 0043 撞号 |
| 58 | `ef62dae` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| 59 | `df88fd7` | 内容 | 电源/睡眠 | 新增睡眠取证 SleepForensics 与 RTC 钩子 |
| 60 | `bfa4c47` | 内容 | 电源/睡眠 | UFS Auto-Hibern8（AHIT 1ms）与 suspend 协议头 |
| 61 | `48aec01` | 内容 | 电源/睡眠 | #48 IOPMAssertion 只读结论：无真睡眠则清 assertion 无功耗收益（代码已由 PR #69 修 audiomxd） |
| 62 | `df5e8d5` | 合并 | 编排 | 指挥部工人 A 的改动 |
| 63 | `0947a1c` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| 64 | `752d959` | 内容 | 电源/睡眠 | UFS s2idle 门控 patch 0045，睡眠前静默链路 |
| 65 | `c792a54` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/D |
| 66 | `e5c1500` | 内容 | 电源/睡眠 | POWER_TUNING 真机验证操作手册（标明 stub 非真睡眠） |
| 67 | `9925695` | 内容 | 安装器 | 安装器 rootfs 补 aarch64 动态链接运行时，否则 python 无法启动 |
| 68 | `d3dfb02` | 内容 | 电源/睡眠 | 驱动构建脚本与 preflight 登记 suspend 相关对象 |
| 69 | `9103c83` | 内容 | 电源/睡眠 | usbcon/UsbNet/AWDL s2idle 门控 patch 0046 |
| 70 | `c1c5cd8` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| 71 | `0ea7944` | 内容 | 电源/睡眠 | Suspend 注册进 preflight 审计 |
| 72 | `5296806` | 合并 | 编排 | 指挥部工人 B 的改动 |
| 73 | `af4865f` | 合并 | 编排 | 指挥部工人 C 的改动 |
| 74 | `9382d99` | 合并 | 编排 | 指挥部工人 A 的改动 |
| 75 | `c4d1539` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' into sh/orch/orch_my0ppjl9_fyvtpk/C |
| 76 | `a58cf7b` | 空 | 编排 | 空提交（工人 B，无 diff） |
| 77 | `d2702e0` | 空 | 编排 | 空提交（工人 D，无 diff） |
| 78 | `54038c6` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' |
| 79 | `8e6e32e` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| 80 | `189b7f9` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| 81 | `b30ba36` | 合并 | 编排 | 指挥部工人 D 的改动 |
| 82 | `a980f12` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' into sh/orch/orch_my0ppjl9_fyvtpk/A |
| 83 | `3905845` | 空 | 编排 | 空提交（工人 B，无 diff） |
| 84 | `48575e4` | 空 | 编排 | 空提交（工人 D，无 diff） |
| 85 | `f9721f4` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/B' |
| 86 | `768999b` | 空 | 编排 | 空提交（工人 E，无 diff） |
| 87 | `169bb66` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/D' |
| 88 | `e78c816` | 空 | 编排 | 空提交（工人 C，无 diff） |
| 89 | `433607d` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/E' |
| 90 | `e9107f7` | 空 | 编排 | 空提交（工人 A，无 diff） |
| 91 | `02a1cd5` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/C' |
| 92 | `f97e64f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0ppjl9_fyvtpk/A' |
| 93 | `2ff53bf` | 内容 | 文档/构建 | 构建/安装/升级文档把 UNIXNU_COMMIT 对齐 3af1880 |
| 94 | `85c0bdb` | 内容 | 文档/构建 | README 增加系统服务支持状态表 |
| 95 | `e0e9c19` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/E |
| 96 | `8a706ac` | 内容 | 安全/系统服务 | deny-exec 收窄为仅 /usr/libexec/mobileactivationd（为 cryptexd 解禁铺路） |
| 97 | `721195d` | 内容 | 安全/系统服务 | RAM data seed 写入 launchd disabled.plist（新装自动禁 mobileactivationd） |
| 98 | `29a87cb` | 内容 | 电源/睡眠 | 用户态 opd-lpmd + kern.opd2515.lpm 桥，对接低电量模式 |
| 99 | `e4dbe04` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 100 | `3e8314c` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/D |
| 101 | `a6cf996` | 内容 | 安全/系统服务 | 存量用户一次性 disable-mobileactivationd.sh |
| 102 | `89e53c6` | 内容 | 遥测/随行套件 | 遥测 ABI v2：CPU 频率驻留直方图（opd-hw-check 可读） |
| 103 | `5ccc6e0` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/D |
| 104 | `f0c4ae4` | 内容 | 文档/构建 | README / README_EN 双语同步系统服务说明 |
| 105 | `8c1d3e2` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/D |
| 106 | `c5c6cf5` | 内容 | 文档/构建 | UPGRADE_GUIDE 补充升级后一次性操作 |
| 107 | `a29a503` | 内容 | GPU | gpu agx dump 不再跳过 0 提交客户端，补 leak/own/import 计数（#85 诊断向） |
| 108 | `6d2b38a` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 109 | `126518e` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 110 | `2210257` | 内容 | 遥测/随行套件 | OPDTelemetryBridge 适配新遥测 ABI |
| 111 | `c8b85db` | 内容 | 遥测/随行套件 | OPDTouchControl 硬件监视页：高性能/均衡/低功耗三档 |
| 112 | `f8f0b1c` | 内容 | Wi-Fi | en0 上报 802.11 Link Quality（对照一加 Pad #190 LinkQuality=off / apsd） |
| 113 | `31de3aa` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/B |
| 114 | `530b721` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/B |
| 115 | `e28cb03` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 116 | `3d0a896` | 内容 | GPU | 新增 boot-arg agx_own_cap_mb 连接级 own 配额（默认 0=不限额） |
| 117 | `41102c8` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 118 | `e0b77aa` | 内容 | 电源/睡眠 | 调频空闲退避 gov_idle_backoff（默认关，串口 freq idle） |
| 119 | `432bc95` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 120 | `899bf79` | 内容 | 遥测/随行套件 | 更新 telemetry_host_test 对齐 ABI v2 |
| 121 | `542b9bc` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/D |
| 122 | `1aa9bf8` | 内容 | 文档/构建 | 新增 pins/apple.lock.toml 与 apple_pins 统一加载器 |
| 123 | `adabf20` | 内容 | 电源/睡眠 | 新增 lpm_bridge_host_test |
| 124 | `3419c2b` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 125 | `fb7ae86` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/C' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 126 | `961093f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 127 | `48b270e` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 128 | `3c82f44` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/A |
| 129 | `8d71b7f` | 内容 | 文档/构建 | preflight 小补 |
| 130 | `2681d80` | 内容 | Wi-Fi | Wi-Fi 服务循环空闲退避 200–1000ms + 关联 BSS RSSI 5s 刷新 |
| 131 | `7b2a562` | 内容 | 电源/睡眠 | ThermalPower 小修 |
| 132 | `957bff9` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 133 | `c8359b5` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 134 | `03ff654` | 内容 | 文档/构建 | CHANGELOG 增加 [未发布] 条目，汇总本轮本地工作 |
| 135 | `3bf3e4c` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' into sh/orch/orch_my0sxbcy_mdwy46/C |
| 136 | `ca402f3` | 空 | 编排 | 空提交（工人 A，无 diff） |
| 137 | `136fb49` | 空 | 编排 | 空提交（工人 E，无 diff） |
| 138 | `a9cccd2` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/A' |
| 139 | `522d3b5` | 空 | 编排 | 空提交（工人 B，无 diff） |
| 140 | `0418470` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/E' |
| 141 | `5fd187b` | 空 | 编排 | 空提交（工人 D，无 diff） |
| 142 | `2ac4d9f` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/B' |
| 143 | `66566e0` | 空 | 编排 | 空提交（工人 C，无 diff） |
| 144 | `9f6c4df` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/D' |
| 145 | `31a1710` | 合并 | 编排 | Merge branch 'sh/orch/orch_my0sxbcy_mdwy46/C' |

---

## 6. 统计汇总

### 6.1 三类计数

| 类别 | 提交数 | 占比 |
|---|---:|---:|
| 上游同步 | **0** | 0% |
| 社区 PR 移植 | **0** | 0% |
| 原创修改 | **145** | 100% |
| 合计 | **145** | 100% |

### 6.2 形态

| 形态 | 数 |
|---|---:|
| 合并（2 parents） | 66 |
| 空非合并（0 文件） | 15 |
| 有实质 diff 的非合并 | 64 |
| 合计 | 145 |
| 有 diff 累计 | +29340 / −663 |
| 触及唯一路径 | 178（其中 120 条在 origin/main 不存在） |

### 6.3 三轮编排

| 轮次 | 提交数 | 主题（从 diff 归纳） |
|---|---:|---|
| `orch_my09e3wf_od3mwl`（01:46–02:58） | 35 | 图形安装器 0→1：net/backend/LVGL/GKI 骨架、OPDUpdater、CI |
| `orch_my0ppjl9_fyvtpk`（09:24–10:30） | 57 | 功耗/s2idle 骨架、UFS AH8、usbcon 节流、调度 BG 不上 Prime、安装器真正能出 img |
| `orch_my0sxbcy_mdwy46`（10:39–11:36） | 53 | 差距矩阵任务：Wi-Fi LQM/空闲退避、AGX dump/限额、cryptexd 解禁、opd-lpmd、apple.lock.toml、CHANGELOG |

有 diff 的非合并提交按工人：

| 工人 | 有 diff 提交 |
|---|---:|
| A | 18 |
| B | 6 |
| C | 7 |
| D | 23 |
| E | 8 |
| named | 2 |

### 6.4 有 diff 提交按子系统

| 子系统 | 有 diff 提交 |
|---|---:|
| 安装器 | 15 |
| 电源/睡眠 | 22 |
| GPU | 3 |
| Wi-Fi | 2 |
| 调度/按键/USB | 3 |
| 安全/系统服务 | 3 |
| 遥测/随行套件 | 5 |
| 文档/构建 | 11 |
| 编排合并 | 66 |
| 编排空提交 | 15 |

### 6.5 与「已合入上游」重复

| 结论 | 数 |
|---|---|
| 确认与 origin/main 已合功能重复、应丢掉的提交 | **0** |
| 主题相邻但不是同一修复（例：#85 dump vs `64cf077` lifetime；#48 文档 vs PR #69） | 见 §3 |
| 与 **未合入** 社区 PR 功能重叠、阶段 2 必须先审后写 | **#81 ← 8 hash；#89 ← 2–3 hash；#85 诊断 ← 2 hash** |

origin/main 上已经存在、本窗口没有再造一遍的：`64cf077` AGXBoView `pmap_assert_free`；PR #69 / #48 audiomxd SIGSTOP。

### 6.6 对阶段 2 派工的含义（审计结论，不是改码）

1. **不要把这 145 条当成「已经从社区 PR 吸收完毕」。** 社区移植计数是 0。PWR-01 仍应先审 #81/#89/#57。
2. **不要把本地 Suspend 骨架标成完整真睡眠。** 代码与 `POWER_TUNING.md` 都写了 stub。诊断 ≠ 修复。
3. **不要把 `agx_own_cap_mb` 当 #85 修复。** 默认 0；PHASE2 红线禁止用限额掩盖预分配。
4. **pipe2 / SEP / 扬声器 / 触控笔 / 热点 / 外接屏** 不在这 145 条里。
5. 图形安装器是这 145 条里最大块原创（15 个安装器内容提交 + 若干文档/CI），属阶段 4 P2 方向，但本地已经铺了能出 `installer.img` 的骨架。
6. `3bf3e4c` 不宜单独当 phase1-baseline：它不是 origin/main，也不是 145 的起点。若阶段 0 要打 `phase1-baseline` 标签，应打在 **`31a1710`（当前 main）或先与 origin/main `2cae5f8` 对齐策略**，由指挥官决定，本审计不打标签。

---

## 7. 方法与限制

- 数据源：`git rev-list` / `git diff-tree --numstat` / `git log -p`（本 worktree）。
- GitHub：WebFetch 本仓 issues/PRs、`UniXNU/UniXNU` #413/#428。本环境无 `gh` CLI。
- 未对社区 PR 分支做 `git fetch` 逐行 diff（工人 D 只改本文件）。A 做情报核实时应把 #81/#89/#57 的文件列表与上表 hash 做一次对照。
- 未跑 `check_pr_hygiene.py` / 真机。这是提交分类，不是 E2/E3。
- `docs/porting/PHASE2-PLAN.md` 与 `FEATURE-GAP-MATRIX.md` 在本 worktree 不存在；第三轮提交正文引用了后者。

