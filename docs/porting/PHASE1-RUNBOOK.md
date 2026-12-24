# 阶段 1 · 真机验证执行手册（业主 Runbook）

> 依据 [PHASE2-PLAN.md](./PHASE2-PLAN.md) **第二部分**（1A V1–V7 + 1B 十九项）。  
> **性质**：只读/可逆操作为主；涉及改 boot-arg、睡眠链、密码与系统设置的项需**业主书面确认**。  
> **结果**：每项仅填 **PASS / FAIL / BLOCKED** + 证据路径（禁止 0–10 主观分）。

---

## 安全须知（开工前必读）

1. **工程纪律第 8 条**（`PHASE2-PLAN.md` 第七部分）：**不得**由维护者/工人自动执行 **刷机、GPT 改写、系统升级写入槽位、推送远程仓库、FileVault 开启、批量改密**——须业主确认备份与回滚路径后**自行操作**或明确授权。
2. **推荐备份**：脱线双系统用户保留 `backup-gpt-orig/`、ESP `BOOTENTRIES` 备份（见 `docs/DUALBOOT_GUIDE.md`）；升级试槽用 **next** 槽，稳定槽保持可回滚。
3. **测试账号**：Apple ID / iCloud 建议用**专用测试账号**与命名含 `opd2515-phase1-` 的测试文件；SEP/钥匙串相关失败可能暴露软件密钥边界（见 [SEC-SEP-ANALYSIS.md](./SEC-SEP-ANALYSIS.md)）。
4. **设备租约**：多 worktree 共享一台平板时先 `python3 scripts/device_lease.py acquire --holder phase1-owner`（用完 `release`）。
5. **证据目录**（建议）：`out/phase1-evidence/<YYYYMMDD>-<项>/`（日志、截图、`collect_logs` 脱敏 zip）。

### 环境准备（所有 V 项共用）

| 步骤 | 命令 / 操作 | 预期 |
|------|-------------|------|
| 构建指纹 | 平板：`sysctl -n kern.opd2515.build_info`；记录 ColorOS 版本、`ro.boot.slot_suffix` | 非空；与测试报告一致 |
| 串口（可选） | 宿主机：`python3 scripts/usb_console.py` | 出现 `[s6]` / `[wifi]` 等提示 |
| SSH | USB-C `en1` 或 Wi‑Fi：`ssh macos@<平板>` | 登录成功 |
| 功耗采样 | 宿主机：`python3 scripts/daily_workload.py watch --tag phase1 --duration 60` | 生成 `out/daily-workload/` 目录 |

---

## 1A · V1–V7（Phase 1 成果 E3 验收）

### V1 · T2 链路质量（LinkQuality / apsd / iCloud 先决）

**目的**：确认 en0 上报链路质量非 `off`，apsd 能连，避免假阳性「iCloud 坏了」。

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 | `scutil --nwi` | 默认路由经 `en0`；**Link Quality** 为 **Good / Excellent**（**非 Off**） | 终端输出全文保存 |
| 2 | `ioreg -rxp IODeviceTree -n wlan 2>/dev/null \| head -80` 或 `networksetup -listallhardwareports` | 存在 Wi‑Fi 口 | 输出存档 |
| 3 | `log show --last 10m --predicate 'process == "apsd"' --style compact \| tail -30` | 无持续「link quality off / not connecting」类错误（允许偶发） | 日志文件 |
| 4 | （已登录测试 Apple ID 时）系统设置 → Apple ID → iCloud 开关可开 | UI 不反复弹错 | 截图 `fb snap` 或照片 |
| 5 | 可选推送：`log show --last 5m --predicate 'eventMessage CONTAINS "push"' --style compact \| head` | 有 push 相关活动或 BLOCKED 注明未测推送 | 日志 |

**判定**：**PASS** = 步骤 1 Link Quality **非 Off** 且步骤 3 无持续性 apsd 失败。**FAIL** = Link Quality 仍为 Off 或 apsd 无法建立会话。  
**失败分支**：回查 `Opd2515WifiNet.cpp` / T2 实现；回填 FEATURE-GAP-MATRIX T2。

---

### V2 · T1 Wi‑Fi 服务循环退避

**目的**：关 Wi‑Fi 后 idle 内核唤醒下降；开 Wi‑Fi / 扫描 / AWDL **不回归**。

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 基线 | Wi‑Fi **开**、连上 AP；宿主机 `python3 scripts/daily_workload.py watch --tag v2-wifi-on --duration 120` | 稳定采样 | `out/daily-workload/v2-wifi-on/` |
| 2 关 Wi‑Fi | 平板关闭 Wi‑Fi；再 `watch --tag v2-wifi-off --duration 120` | **idle 相关 wake / CPU broker 线程**较步骤 1 **明显下降**（具体对比 `diff --strict`） | 两目录 |
| 3 对比 | `python3 scripts/daily_workload.py diff out/daily-workload/v2-wifi-on out/daily-workload/v2-wifi-off --strict` | 前置 `freq_gov`/`gpu_*` 一致；关 Wi‑Fi 段更省电或更少 wakeup | diff 输出 |
| 4 回归 | Wi‑Fi **开关 ≥10 次**；连接 AP；控制中心 AirDrop「所有人 10 分钟」；`python3 scripts/diag_airdrop.py` | 扫描/关联成功；diag 无 RED 层（允许 YELLOW 记备注） | diag 输出 |
| 5 逃生 | 串口：`s6 wifi pace off` | 打印 `pace … off`；若 V2 FAIL 用此回滚 T1 行为 | 串口摘录 |

**判定**：**PASS** = 步骤 3 显示关 Wi‑Fi 改善且步骤 4 无功能回归。**FAIL** = 关 Wi‑Fi 无改善或 AirDrop/关联明显变差。  
**失败分支**：保持 `s6 wifi pace off`，回查 `Opd2515Wifi.cpp` 退避；勿在未证据下改 scan/AWDL 1 ms 不变式。

---

### V3 · T3 cryptexd / 模拟器 / mobileactivationd 副作用

**目的**：cryptexd 能跑；模拟器 runtime 可见；**同时**审计 App Store / Apple ID 是否被 mobileactivationd 策略伤害。

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 cryptexd | `launchctl print system/com.apple.security.cryptexd` | **`last exit code` ≠ 78**；`runs` 在 5 分钟内**不持续飙升** | 输出全文 |
| 2 挂载 | `ls -la /private/var/run/com.apple.security.cryptexd/mnt 2>&1` | 目录存在且非长期空挂错误 | 输出 |
| 3 Simulator | 宿主机 Mac：`xcrun simctl list runtimes` | 列出 iOS 模拟器 runtime（若从未安装则先 Xcode 下载） | 列表截图 |
| 4 启动壳 | 宿主机：`xcrun simctl boot "iPhone 16" 2>&1`（或已有设备 UUID） | Boot 成功或明确 BLOCKED（无 runtime） | 日志 |
| 5 App Store | 平板打开 App Store，浏览 30s；`log show --last 10m --predicate 'process == "appstoreagent" OR process == "mobileactivationd"' --style compact \| tail -40` | 无卡死 55s+；mobileactivationd 若被 disable 应在报告中 **注明策略** | 日志 + 截图 |
| 6 策略核对 | `launchctl print-disabled system \| grep -i mobileactivation`；`cat tools/tablet/disable-mobileactivationd.sh` 对照 | 记录 disable 状态 | 文本 |

**判定**：**PASS** = 步骤 1–2 通过 **且** 步骤 5 App Store/Apple ID 无不可接受回归。**FAIL** = cryptexd 仍 78 或模拟器链无法启动。  
**失败分支（硬门控）**：**终止 T3（deny-exec/cryptexd）路线** → 阶段 3 **T8 单容器 APFS 布局**；**不再**投入 deny-exec 微调。DEV-04 模拟器挂起到 T8 后。

---

### V4 · T4/T5 低电量模式与热/功耗

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 sysctl | `sysctl -n kern.opd2515.lpm`（关）；控制中心打开**低电量模式**；再读一次 | 打开后 **lpm 非 0**（与 UI 同步） | 两次数值 |
| 2 守护 | `launchctl print system/org.unixnu.opd-lpmd 2>&1 \| head -20` | 服务在跑或记录 BLOCKED | 输出 |
| 3 负载 | 8 线程压力（如 `yes > /dev/null` ×8 或 Instruments 等价）持续 **10 min**；串口 `tcap` / OPDTouchControl 遥测 | **低电量 ON** 时最热核温 / `est_total_mw` **低于 OFF**（或 T5 直方图 CPU 驻留低于性能档上限） | `daily_workload` watch 两段 |
| 4 直方图 | 串口或遥测读 T5 频率驻留（`Opd2515ThermalPower` /  hw-check） | 低电量档下驻留不超过策略上限 | 摘录 |

**判定**：**PASS** = lpm 与 UI 同步且步骤 3 有可测改善。**FAIL** = UI 切换无 sysctl 变化或温控 noop。  
**失败分支**：回查 `opd-lpmd`、`kern.opd2515.lpm`、erhai-thermald 链。

---

### V5 · T6 调频空闲退避验稳

**默认 OFF**；本项为 **是否转正** 决策数据。

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 打开 | 串口：`freq idle on`（或文档等价 `s6 freq gov on` 若引导已接） | 打印确认 on | 串口 |
| 2 场景 A | 桌面空闲 **30 min**，`daily_workload.py watch --tag v5-idle` | 无异常重启；卡顿主观 **不得**填分——只记 `sqa_res`/`spin count`/视频掉帧 **有/无** | watch 目录 |
| 3 场景 B | 在线视频 30 min | 同上 | 第二目录 |
| 4 场景 C | 轻游戏 / Safari 多标签 30 min | 同上 | 第三目录 |
| 5 关闭 | `freq idle off` | 回到默认 OFF | 串口 |
| 6 温度 | 对比 on/off 最热核 `tcap` 峰值 | on 时温度/功耗 **不劣于** off 超过可接受范围（由业主记 FAIL 阈值，建议 +3°C 为 FAIL） | 表格式记录 |

**判定**：**PASS** = 三场景无重启、无持续性 UI 卡死 → 建议下一版默认 on。**FAIL** = 任一场景卡顿/过热 → **保持 OFF**。  
**失败分支**：保持 `freq idle off`；不进入阶段 2 默认开启。

---

### V6 · T7 / Issue #85 GPU 取证（阶段 2 GPU 线输入）

**只读 boot-arg / 用户态 env**；需**一次重启**（改 boot-arg 时）→ **业主授权**。取证配方见 [GPU-01-RCA.md](./GPU-01-RCA.md) §9.1（工人 B）。

**置顶判定项 G7（必须先回答）**：先确认 **#85 在当前 HEAD 是否仍复现（三个 M6 开关已默认 ON 之后）**（`GPU-01-RCA.md` §9.4）。**G7 必须最先回答。** 若 #85 已被 `m2v-lazy-staging` / `m2v-trim-reserves` / `tu-bo-cache-trim` 三个默认 ON 部分缓解，**GPU-01 的目标数字就必须先重测再定**。

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 0 G7 | 在**未改** M6 默认开关的前提下按下列步骤取证，对照 Issue #85 现象是否仍出现 | 明确「仍复现 / 已缓解 / 不复现」 | 结论一行写入 V6 摘要 |
| 1 加参 | GBL 启动项或 `boot-args` 增加（`GPU-01-RCA.md` §9.1.1）：<br>`icemem=30 icerender=30 diag=1 tu-debug=bos`<br>（30s 周期，可改 60）<br>另：**V6-1** boot-arg **`diag=1`**（`NativeAdrenoMetalPlugin.mm:526-527` → `SHENG_DIAG=1`）→ 前端每周期打印 **`MEM2`（6 行）+ `RT2`（6 行）+ `TUC`（1 行）**；**`RT2 alloc-bytes texture/block/ring/stage`**（`:8120-8121`）<br>**V6-2**：boot-arg **`tu-debug=bos`** 或写 **`/private/var/ngpu/tu_debug`**（`NativeAdrenoMetalPlugin.mm:385-388`）**完全不占 boot-args，推荐用文件方式** → Mesa `tu_debug_bos` 按**名字**统计 BO | 内核接受（boot-args 总长 **< 1020 B**，见 L-18）；`diag=1 tu-debug=bos` 约 20 B，余量充足 | `sysctl kern.bootargs` / 串口 / `log show` |
| 2 复现 | 打开 Safari + 微信 + 备忘录等 3–5 个 GPU 客户端；使用 10–15 min | 串口 / `log show` 出现 `icemem:` / `icerender:` / `MEM2` / `RT2` / `TUC` 行 | `python3 scripts/collect_logs.py --topic gpu` |
| 3 记录 | ① **分开抄录**：串口 **`gpu agx`** → **`[agx]` 行的生命周期 `subs`**（`usbconDump()`，**V6-4**），与 **`icerender:` 行的窗口 `subs`**（每窗口清零）——**不分开抄录则 G5 无解**（§1.5）。<br>② **`icerender:` 行**：记录 **`viewed MB` 与 `own MB` 两个数**，以及 `largest … '<meta>'` 的名字（**V6-3**）。<br>③ 内核侧：**own/imp/views/largest(bos)**、Top 进程名。<br>④ 用户态：**`RT2 alloc-bytes texture/block/ring/stage`**；`MEM2 reserve=/idle=`、`MEM2 tex_block=/held=`；按名字 BO 统计（**V6-2**）。 | 出现 **~1.53–1.54 MiB/BO** 指纹（315MiB/204 量级）或记录实际值 | 表格抄录 |
| 4 限额 | 确认 `gpu wired 限额` boot-arg **为 0 或未设**（不得用限额掩盖） | T7.2 默认不限制 | boot-args |
| 5 收尾 | 去掉取证 boot-arg、删除或清空 `/private/var/ngpu/tu_debug`（若用过），或恢复 ESP **active** 槽纯配置 | 系统正常启动 | — |

**判定**：**PASS** = G7 已结论 + 取得完整 `icemem`/`icerender` + **`[agx]`/`icerender:` 分项 subs** + `MEM2`/`RT2`（含 **ring/stage**）+ Top 进程（E2 素材）。**BLOCKED** = 无法重启或无法加 boot-arg。  
**失败分支**：无「转向」——仅补采；阶段 2 GPU-01 依赖本证据。

---

### V7 · T11 系统服务（Spotlight / 文件共享 / Open Directory）

| 步骤 | 命令 | 预期 / 阈值 | 证据 |
|------|------|-------------|------|
| 1 Spotlight | `mdutil -s /` | **Indexing enabled**（非 explicitly disabled） | 输出 |
| 2 搜索 | 访达 Spotlight 搜索新建文件 `opd2515-phase1-spotlight.txt` 内容 | 60s 内能命中 | 截图 |
| 3 SMB | 访达 → 连接服务器 `smb://<局域网NAS或Mac共享>`（或 SKIP） | 能列目录或 BLOCKED | 截图/错误 |
| 4 NFS | `mount -t nfs …`（若环境有）或 BLOCKED | — | — |
| 5 OD | `sudo dscl . -read /Users/macos`；`log show --last 5m --predicate 'process == "opendirectoryd"' --style compact \| tail -20` | 用户记录可读；od 无 crash 循环 | 日志 |

**判定**：**PASS** = 1–2 必过；3–4 可 BLOCKED；5 无 od 异常。**FAIL** = Spotlight 永不出结果或 od 持续崩溃 → 进阶段 3 T11 代码任务。  
**通过时**：README 中 T11 🟡 可申请改 ✅（由维护者 PR）。

---

## 1B · 十九项业主清单（四组核对表）

填写列：**PASS / FAIL / BLOCKED**。

### 组 A · 启动与数据安全

| # | 操作 | 证据要求 | PASS | FAIL | BLOCKED |
|---|------|----------|------|------|---------|
| A1 | **冷启动/软重启 ×20**（非刷机）；记录失败次数 | 每次异常记串口/ Panic 路径；`sysctl kern.opd2515.build_info` | 20/20 进桌面 | 任一 panic/卡 logo | 未测满 |
| A2 | **Android ↔ macOS** 各切换 ≥3 次（GBL 菜单） | 双系统仍可见；`fastboot getvar product=canoe` 仅 GBL 路径 | 切换成功 | 变砖/丢菜单 | 无 Android 槽 |
| A3 | **用户数据卷**：`ls /Volumes/SHNGDATA` 或桌面文件哈希前后一致 | `shasum` 固定文件；无 `--init-data` 误用 | 数据完好 | 丢文件 | — |
| A4 | **升级失败回滚**（**须业主授权**：仅 next 槽试 OTA/ESP） | 回滚前后 GPT/ESP SHA 记录 | 可回滚 | 数据损 | 未授权 |

### 组 B · 苹果生态

| # | 操作 | 证据要求 | PASS | FAIL | BLOCKED |
|---|------|----------|------|------|---------|
| B1 | **Apple ID** 登录 + 软重启保持 | SEC-01 #1 步骤；`scutil --nwi` | 重启仍登录 | 掉线/循环认证 | 无测试账号 |
| B2 | **iCloud Drive** 双向 + 大文件 + 断网 2min 恢复 | `brctl`/`bird` 日志；SHA-256 | 双向一致 | 卡上传 | 未开 Drive |
| B3 | **App Store** 下载或更新一个小应用 | appstoreagent 日志 | 完成 | 超时/错误 | 无 Apple ID |
| B4 | **iCloud 照片** 开关 + 1 张测试图同步 | 照片 App 状态 | 同步完成 | 一直待处理 | 未开照片 |
| B5 | **与 iPhone 双向 AirDrop** | `python3 scripts/diag_airdrop.py`；已知 **#80** 密集环境可 FAIL 并记 | 近距离成功 | 发现失败 | 无 iPhone |

### 组 C · 稳定性与续航

| # | 操作 | 证据要求 | PASS | FAIL | BLOCKED |
|---|------|----------|------|------|---------|
| C1 | **连续办公 8h**（办公浏览+笔记，非压力机） | `daily_workload` 每小时 1 点；无过热关机 | 无 panic/重启 | 重启/烫手关机 | 未跑满 |
| C2 | **多应用 GPU 压力**（结合 **V6** 客户端列表） | V6 日志 + 8h 内是否 worsening wired | 无单调涨到 OOM | 持续增长 | — |
| C3 | **熄屏待机 8h**（联网、盖盖或闲置） | `pmset -g assertions`；`opd-hw-check --json` **mW** | 记录均值；目标 **<1W 为阶段 2 目标**，现基线 **1291–1550 mW** 照实记 | panic | 未过夜 |
| C4 | **睡眠/唤醒 ×20**（合盖或菜单睡眠） | `pm sleep status` 串口；每次能亮屏 | 20/20 | 唤醒黑屏 | — |
| C5 | **低电量模式** 开/关各 1h 功耗对比 | 同 V4 watch 两段 `diff` | 有可测差异或如实 FAIL | UI 无效 | — |

### 组 D · 生产力

| # | 操作 | 证据要求 | PASS | FAIL | BLOCKED |
|---|------|----------|------|------|---------|
| D1 | **Codex CLI** 实机一条开发任务 | 终端 log；**#100 pipe2** 未修则 Python subprocess 可能 FAIL | 任务完成 | EBADF/崩溃 | 未装 CLI |
| D2 | **ChatGPT 远程 Codex 授权** | 预期可能 **FAIL** → 归档 securityd 日志供 SEC | 成功或 **预期失败有日志** | 无日志 | 未测 |
| D3 | **Python / Node / Homebrew** 编译小项目 | `python3 -c 'import os; os.pipe()'`；`brew install hello` 或等价 | 通过 | pipe2/编译失败 | 离线 |
| D4 | **Xcode** 编译并跑测试 App（依赖 **V3**） | 模拟器截图；V3 FAIL 则标 **BLOCKED(T8)** | 跑通 | 构建失败 | V3 未过 |
| D5 | **USB-C 扩展坞 + 外接屏** | 显示设置分辨率；DP 日志 | 有画面 | 无显示 | 无坞 |

---

## 本轮新增 · 待真机验证（阶段 2 前置探针）

### PWR-02 · UFS Auto-Hibern8 单变量 A/B

见 [PWR-07-ABLATION.md](./PWR-07-ABLATION.md)。

**前置**：`pmset -g assertions` **无**活跃 Speaker（L-19）；停止音乐/视频。

```bash
# 平板 SSH 可达时（示例 120s×2 窗口）
python3 scripts/pwr_ablation.py ufs_ah8 120 --live --host <tablet-ssh> \
  --ticks-dir out/pwr-ablation --tag phase1-pwr02

# 合入前 dry-run 仅熟悉流程（非 E3）
python3 scripts/pwr_ablation.py ufs_ah8 30
```

| 判定 | 说明 |
|------|------|
| **PASS** | ON 段 `est_total_mw` 或 `pm_idle` 改善，且 **OFF 恢复**后功能正常；`daily_workload.py diff --strict` 前置一致 |
| **FAIL** | 存储错误、`ufs` 命令失败或功耗反升 |
| **BLOCKED** | `--live` 串口 hook 未接（脚本标注 phase1-TBD）时仅记 dry-run，不算 E3 |

---

### PWR-03 · 平台睡眠短测（`pm sleep` / `opd-sleep-en`）

> 当前 `enter_platform_sleep` 可能仍为 **stub**（`platform_live=0`）；本项验证 **挂起链不 panic**，不是宣称深睡达标。

| 步骤 | 命令 | 预期 | 证据 |
|------|------|------|------|
| 1 | 串口：`pm sleep status` | 打印 `opd-sleep-en=` / `platform_live=` | 前后各一次 |
| 2 | **短冻** | `pm sleep` 或 `pm sleep 30`（Stage7，默认约 18s） | 串口完成 `[pm] sleep` 流；系统仍响应 | 串口录屏 |
| 3 | （**须授权重启**）`opd-sleep-en=1` 再测合盖睡眠 5 min | `interest=1`；无 panic | 记录是否真睡 |
| 4 | 恢复 | `opd-sleep-en=0` 或还原 boot-args | 正常桌面 | — |

**判定**：**PASS** = 步骤 2 无 panic/黑屏死。**FAIL** = panic 或无法唤醒。  
**注意**：与 **V2 AWDL** 同测时注意 pace 不变式；睡眠试验单独时段做。

---

### SEC · #97 改密复现 + #114 `acm_fastsim` 单字符实验

与 [SECURITY-BOUNDARY.md](./SECURITY-BOUNDARY.md) **§五、附录 A** 互相引用（根因链见 §四；背景见 [SEC-SEP-ANALYSIS.md](./SEC-SEP-ANALYSIS.md) / [SEC-03-PASSWD-RCA.md](./SEC-03-PASSWD-RCA.md)）。

> **置顶**：**V-A2 / V-A3 零风险且无需真机，应最先执行**（宿主构建摸清升 pin 代价，见 SECURITY-BOUNDARY §5.1-1）；**V-B1 须业主书面授权**，建议走 OTA **`next` 槽**、`stable` 槽保持原配置（§5.1-2）。

| ID | 操作 | 授权 | 证据 | ↔ SECURITY-BOUNDARY |
|----|------|------|------|---------------------|
| **SEC-97** | 系统设置 → 用户与群组 → 更改密码（测试账号） | 业主知悉：**可能失败**（`AKS 0xe00002c7`） | `log show --predicate 'subsystem CONTAINS "opendirectory" OR subsystem CONTAINS "securityd"' --last 30m`；截图错误 | **[V-A1](SECURITY-BOUNDARY.md#五待真机验证清单)**：确认失败选择器号是否为 **84** |
| **SEC-114** | 系统设置 → 隐私与安全 → 需管理员授权的「仍要打开」 | 同上 | 是否 `ODError 5100` / `CredentialsMethodNotSupported` | 链 B（§4.2）；**V-B1** 前后对照 |
| **D1 实验** | 将 `board/opd2515/board.toml` 中 `acm_fastsim=1` → **`0`**（**单变量**），重编内核/重启 | 🔴 **须业主书面授权**（改 boot 链）；**串口 + 回滚**必备 | 重复 SEC-114：5100 是否消失；同时盯 `coreauthd` 是否卡死 | **[V-B1](SECURITY-BOUNDARY.md#五待真机验证清单)**：`#114` 单字符实验 |
| **只读 D2** | `sysadminctl -secureTokenStatus macos`；`diskutil apfs listCryptoUsers`；`ioreg -c AppleKeyStore -l \| head -40`；可扩 **`dscl . -passwd` / `sysadminctl -resetPasswordFor`**（改密前备份 OPDUnlock 金库） | 无需改 boot 链 | 文本归档 | **[V-A6](SECURITY-BOUNDARY.md#五待真机验证清单)**（绕过 SEP 凭据路径是否可用） |

**判定**：复现失败记 **FAIL（症状确认）** 亦算阶段 2 输入；D1 未授权记 **BLOCKED**（§5.1-5）。  
**禁止**：为通过测试而伪造 SEP/SecureToken。

---

## 收尾

1. 将全部表格汇入 `out/phase1-evidence/SUMMARY.md`（PASS/FAIL/BLOCKED + 路径）。  
2. 更新 [FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) 五档（仅在有证据处升档）。  
3. **门控**：V3 FAIL → 指挥官启动 **T8** 路线；V6 完成 → 派发 **GPU-01**；PWR/SEC 探针结果交给 **D/B** 线。

---

*编制：工人 A · 2026-12-24 · 仅 `docs/porting/PHASE1-RUNBOOK.md`。*