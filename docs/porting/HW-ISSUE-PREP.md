# 阶段 3D 社区硬件 Issue 开工前置（#105 / #99 / #80）

> **范围**：只读调查，不改代码。对应 [PHASE2-PLAN.md](./PHASE2-PLAN.md) §3D「无 PR 的三项」；一加参考见 [ONEPLUS-REF-REPO.md](./ONEPLUS-REF-REPO.md)。  
> **调查时间**：2026-12-24 · 工人 A  
> **情报采集**：`api.github.com` 无 token → **REST 403 rate limit**；改用 `curl -L` 抓取 Issue 页面 HTML，提取 `og:description` 与 `markdown-body`（含 maintainer / 社区长评）。**未**使用 `gh`（本机未安装）。

---

## 总览

| Issue | 状态 | PHASE2 承接 | 本 worktree 相对 `origin/main` |
|-------|------|-------------|--------------------------------|
| [#105](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/105) 扬声器假立体声/破音 | **open**（**立体声部分已合入，待真机 E3**；破音仍 open） | **D** 破音 → **C** 验收 | 本地 **`97a7f7d`**（D cherry-pick `240f12d`）：`0x34→0x0210` / `0x35→0x0211`，`Opd2515Tfa9866Proto.h` + Gate C 单测 |
| [#99](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/99) Pencil 3 Pro 断续/误抬 | **open** | **D** | 驱动侧已有 **3 帧 inRange 迟滞**（与 Issue 标题一致） |
| [#80](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/80) 密集环境 AirDrop 不稳 | **open** | **C** | AWDL 8 槽 + ADDBA 路径在树内；**无** 评论中 `awdlfix18` 大补丁 |

---

## OPPO #105 · 双 TFA9866 I2S 槽位 / 高音量破音

### Issue 要点（正文 + 评论）

| 维度 | 内容 |
|------|------|
| **环境** | v0.5.2 · OPD2515 · 脱线双系统；ColorOS `.500` `_b`；阶段 E |
| **症状 ①** | 左右功放 **0x34 / 0x35** 寄存器 **0x22** 均为 **0x0210** → 均读 **I2S Slot 0** → 右声道丢失 / 假立体声 |
| **症状 ②** | 系统音量 **>13/16** 易 **破音**（与热/冲程/DCDC 相关，Reporter 有完整 `rproc tfa scan/dump`） |
| **触发** | 任意立体声播放；高音量更易复现 ② |
| **社区自证** | `rproc tfa w 35 22 0211` 在线改写右功放 slot → 听感恢复立体声（Issue 内寄存器转储） |
| **Maintainer 评论** | **main `240f12d`**：抽离 `Opd2515Tfa9866Proto.h`，**0x34→0x0210、0x35→0x0211**；`runTfaInit()` 打日志；`tests/tfa9866_host_test.cpp`。**Issue 仍 open** 跟踪问题 ②（破音/保护） |

### 本仓模块落点（`rg`）

| 路径 | 行号/说明 |
|------|-----------|
| **`board/opd2515/package/Opd2515Tfa9866Proto.h`** | 左右 TFA9866 **RX slot** 常量（**0x34→0x0210、0x35→0x0211**） |
| `board/opd2515/package/Opd2515Rproc.cpp` | `runTfaInit()` 按功放地址选用 **`Opd2515Tfa9866Proto`**，**不再**双写 `0x0210`（**`97a7f7d`**） |
| `tests/tfa9866_host_test.cpp` | Gate C 同源主机单测（随 #105 cherry-pick） |
| `board/opd2515/package/qcom/ShengAudioReach.c` | `ar_config_speaker_device_sd` / **I2S_SD1** — ADSP **下发** MI2S 数据线，与功放 **RX slot** 是不同层 |
| `board/opd2515/package/Opd2515Stage6.cpp` | 串口 `rproc tfa` 读写、扬声器先起再麦（`L-19` 相关注释） |
| `docs/LESSONS_LEARNED.md` **L-19** | `pmset` **Speaker** 断言 — 功耗/消融禁在活跃音频流时 `rproc audio stop` |
| `scripts/pwr_ablation.py` | L-19 Speaker 门禁（与 #105 播放测试互斥，验收需 idle） |

**合入记录**：上游 **`240f12d`** → 编排线本地 **`97a7f7d`**（工人 D cherry-pick，2026-12-24）。**立体声**：主机单测已通过，**待真机 E3**（双声道 / `rproc tfa dump` 右槽 `0x0211`）。**破音（>13/16）**：Issue **仍 open**，未在本提交范围内。

### 一加参考仓（`/Users/mac/Project/onepluspad-2pro-macos`）

`git log --grep=speaker|stereo|channel|slot`：**无** TFA9866 **0x0210/0x0211** 同类修复（一加 **TFA 系列 / ErhaiAudio** 栈与 OPD2515 **双 0x34/0x35** 拓扑不同）。近期音频提交示例：`59ae6a58`（IOAudio2 固定源）、`dff99dd3`（ADSP 扬声器集成）— **不可直搬**，仅流程参考。

### 修复路径假设与工人

| 子问题 | 证据级 | 假设 | 建议工人 |
|--------|--------|------|----------|
| 假立体声 | **E2**（Issue 寄存器 + 在线 `w 35 22 0211`；代码已 **`97a7f7d`**） | **待真机 E3**：立体声听感 + 串口 `rproc tfa dump 35` 确认 **0x22=0x0211** | **C** 组织 E3；通过后可在 Issue 注释/request 关闭子项 ① |
| 高音量破音 | **E0–E1** | OTP 已保 48k/32fs；可能需 **限幅/DCDC/温度曲线**（dump 中 `0x70–0x7c` 等），**禁止**盲写功放保护寄存器 | **D**（需 E2：播放 + 示波/失真复现后再改） |

---

## OPPO #99 · OPPO Pencil 3 Pro 落笔断续 / 光标闪烁

### Issue 要点

| 维度 | 内容 |
|------|------|
| **环境** | main `@ 2cae5f8`（v0.5.2-2）· 26C5035r · `.310` `_b` · Pencil 3 Pro **VID 0x22D9 / PID 0x386A** |
| **现象** | 笔记应用 **长笔画被切成多段**；**笔尖未接触时光标仍闪**；压感/定位数值正常 |
| **已排除** | `OPDPenBridge` **scaled == raw**（非压感映射） |
| **评论** | HTML 抓取 **仅 Issue 正文**，**未见** maintainer 回复线程（可能无评论或需登录渲染） |

Issue 标题直指：**`inRange` 丢帧 → 3 帧抬笔判定** — 与本仓实现 **同名机制**。

### 本仓模块落点

| 路径 | 说明 |
|------|------|
| `board/opd2515/package/Opd2515StylusProto.h` | **:350–368** `filterStylusSample` — **`missCount < 3`** 不抬笔，第 3 次丢 `inRange` 发 **InRange=0** → 上层视为 **抬笔** → **笔画断开** |
| `board/opd2515/package/Opd2515TouchProbe.cpp` | **:2375–2416** GT9966 **type=0x05** 笔帧 → `decodeStylusSample` + `filterStylusSample`；**:2279** 40 ms proximity 超时 |
| `board/opd2515/package/Opd2515TouchHid.cpp` | Stylus HID / palm 拒绝 / `inRange` 标志 **:2553+** |
| `tools/tablet/OPDPenBridge/` | BLE 压感 HUD；**无** inRange 逻辑 |
| `tests/touch_host_test.cpp` | 触控/笔协议主机测（需 D 补 **Fail-before-Fix** 丢帧向量） |

**链路**：Goodix **HBP SPI**（面板）+ **BLE** 压感 → 内核 HID → 用户态笔桥。

### 一加 v0.14.1 ·「触控传感器事件驱动」（§3C → 工人 D）

| Commit | 日期线 | 文件 | 与 #99 关系 |
|--------|--------|------|-------------|
| **`305c16b3`** | v0.14.1 | `drivers/board/erhai/touch/` + `TouchSpiTiming.h` | **降低 SPI 读笔/指丢帧**（MISO 节拍、纯 RX 路径）；OPD 为 **GT9966**，原理可借鉴，**不可直拷** |
| **`5dbf2bae`** | v0.14.1 | ErhaiTouch `displayUUID` ← `NativeGopDisplay` | 旋转/坐标一致性；OPD 触控 HID 已有 display 路径，可 diff 行为 |
| **`a50ccdaf`** | v0.14.1 | `Sm8750Sensors.cpp` + **`SensorsWatch.h`** | **传感器**跟 display/键盘 **notification**，非笔帧解析；§3C「事件驱动」**部分指此模式** |
| **`f3de8227`** | v0.14.0 线 | `ErhaiTouch` → native **direct-touch HID** 8-slot | 架构参考（OPD `Opd2515TouchProto.h` 已 digitizer） |
| **`7cd482ef`** | v0.13/v0.14 前 | `Nt36536.cpp` / `StylusHid.h` — **ignore 0xF0**、pen types 1..6 | **高相关模式**：过滤无效笔帧，减轻误 `inRange`；OPD 需查 GT9966 **等效 filler 帧** |

```bash
# 一加侧重读（D 起手）
git -C /Users/mac/Project/onepluspad-2pro-macos show 7cd482ef --stat
git -C /Users/mac/Project/onepluspad-2pro-macos show 305c16b3 --stat
git -C /Users/mac/Project/onepluspad-2pro-macos show a50ccdaf --stat
```

### 一加 `git log`（笔/触控关键词）

- `7cd482ef` touch, stylus: NT36536 pen + **ignore 0xF0**
- `f3de8227` ErhaiTouch native direct-touch HID
- `305c16b3` NT36536 GPIO SPI RX pacing

### 修复路径假设与工人

| 假设 | 证据级 | 方向 |
|------|--------|------|
| **H1** 面板偶发缺 type=0x05 → `missCount` 满 3 → 假抬笔 | **E1**（标题 + 代码行号闭合） | 放宽迟滞（**Hot-Toggle** boot-arg）、或 **SPI 侧减丢帧**（对照 `305c16b3`）、或 **BLE proximity 辅助 inRange** |
| **H2** 无效帧未过滤导致 `decode` 失败计入 miss | **E0** | 对照 `7cd482ef` 的 **0xF0 ignore**；`penstat` / `pentrace` 串口取证 |
| **H3** 光标闪而笔未接触 = **inRange=1 tipDown=0** 上报过频 | **E1** | `Opd2515TouchHid.cpp` palm/悬停路径 + App 侧光标策略 |

**建议工人**：**D**（内核笔链路 + 可选吸收一加 SPI/过滤思路）；验收走 **opd2515-pad-gui** 真实笔记 App，禁串口后门冒充 UI 通过。

---

## OPPO #80 · 密集 Apple 环境 + 跨信道 MCC 下 AirDrop 不稳

### Issue 要点

| 维度 | 内容 |
|------|------|
| **环境** | v0.5.2 / next 槽试验包 · **STA ch36 (5180)** + 周围 **20+ AWDL @ ch149 (5745)**，弱信号 **-74~-89 dBm** |
| **症状** | 「未找到用户」；**awdl0** 能见 MIF/mDNS，**sharingd → :8770 SYN 全超时**；内核 **`RX ADDBA_REQ vdev=1 ... q=0x0 -> REO=0 WMI=0 RESP=1`** 刷屏 |
| **社区尝试** | 本地 **Opd2515Wifi.cpp**「硬件 Peer 防驱逐/防僵尸」试验 → **q=0x0 清零**、完成 2 次 Pad→iPhone；**跨信道 MCC + 20+ 邻居** 仍发现极不稳 |
| **长评（awdlfix2–18）** | 分支 `nansi00@awdl-ble-airdrop-v18-findings` **`c614226`**（10 文件 +1496/-208）：BLE Multi-Adv、A-MSDU、在途限流、airportd 后台扫描拦截、AWDL 期间关 STA PS、TSF 校准等 **7 项已验**；**遗留** `WMI_MGMT_TX_BUNDLE_COMP` 风暴 + **`WMI_PEER_STA_KICKOUT`**（8–10 台 -70~-88 dBm 环境） |

### 本仓模块落点

| 路径 | 说明 |
|------|------|
| `board/opd2515/package/Opd2515Wifi.cpp` | **`kAwdlHwMaxPeers = 8`** **:121**；**ADDBA** 处理 **:1316–1364**（`q=0x0` 日志格式与 Issue 一致）；**kickout** **:2343+** |
| `board/opd2515/package/Opd2515WifiAwdlCore.h` / `Opd2515WifiAwdlBridge.h` | AWDL IOCTL、peer traffic、MIF 优先级 |
| `board/opd2515/package/Opd2515Wifi.h` / `.cpp` | **T1 pace backoff** **:172–258, :5610, :6449** — **扫描/AWDL/握手永不退避 1 ms**；idle STA 可 200–1000 ms |
| `board/opd2515/patches/xnu/` | `0015-opd2515-awdl-allow-wifip2pd.patch`（历史 #25 类修复） |
| `tests/awdl_host_test.cpp` | AWDL L2 / pairing 服务优先级单测 |
| `scripts/diag_airdrop.py` | 5 层 AirDrop 只读诊断（#80 取证入口） |
| `FEATURE-GAP-MATRIX.md` | T1/T2：AWDL 活跃期不得被 pace 误伤；**sharingd/rapportd** text fixups |

### 与 T1 Wi-Fi pace 的交互（**E1**）

- **不变式**（`Opd2515Wifi.h` + `tests/wifi_host_test.cpp`）：**AWDL 活跃 → 保持 1 ms**，不受 `s6 wifi pace` 退避影响。  
- **#80 主矛盾** 在 **MCC（ch36 infra + ch149 AWDL）**、**8 peer 槽驱逐/僵尸**、**ADDBA/REO qdesc**，非单纯 radio idle 退避。  
- **风险**：吸收 **#81 PWR** 或改 `LISTEN_INTERVAL` / STA PS 时，须与评论中 **「AWDL 期间关 vdev0 STA PS」** 策略一起做回归，避免与 T1 门禁冲突。

### 一加参考仓

`git log --grep=awdl|airdrop`：**整段 AWDL 栈**（`396b5e27` IO80211AWDL、`1322185f` sync template 等）在一加较完整；**无** OPPO #80 所述 **8 槽 kickout + ch36/149 MCC** 同构 Issue 提交。移植价值在 **协议/时序** 片段，非一键 cherry-pick。

### 修复路径假设与工人

| 假设 | 证据级 | 方向 |
|------|--------|------|
| **H1** 弱信号邻居占满 **8 HW peer** → 近距 iPhone peer **ADDBA q=0** | **E2**（Issue 日志 + 试验补丁部分缓解） | 合入/审查 **`c614226`** 中 peer 保活、防僵尸、REO 分配；主机测扩 `awdl_host_test` |
| **H2** **MCC** 下管理帧 / TSF / 信道切换 → `KICKOUT` 风暴 | **E1**（awdlfix 长评） | TSF 校准、A-MSDU 在途限流、切信道保护带；可能与 **WPSS 固件** 交界 |
| **H3** **discovery** 失败 vs **传输** 失败分离 | **E1** | BLE 发现已有多 Adv 修复提议；**sharingd TCP** 失败需 **ND6/post_presence** + `diag_airdrop.py` 分层 |

**建议工人**：**C**（Wi-Fi/BT 合入社区 awdlfix + PR 吸收）；**E** 固化 `diag_airdrop.py --matrix` 进阶段 1 V2 回归。

---

## 派工小结

| Issue | 首选 | 次选 | 阻塞/依赖 |
|-------|------|------|-----------|
| #105 | **C** 立体声 E3 验收 | **D** 破音 E2 | 立体声已 **`97a7f7d`**；破音仍 open |
| #99 | **D** | A 审一加 `7cd482ef`/`305c16b3` | 真机 Pencil + 笔记 App |
| #80 | **C** | B 若 kickout 需固件 RCA | 勿与 T1 pace / #81 睡眠改码纠缠；密集环境 E3 |

---

## 复现命令（审计）

```bash
# Issue HTML（API 限流时）
python3 -c "import urllib.request; print(urllib.request.urlopen(urllib.request.Request('https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/105', headers={'User-Agent':'x'})).read()[:200])"

# 本仓
rg -n '0x0210|runTfaInit|filterStylusSample|missCount|kAwdlHwMaxPeers|ADDBA_REQ|paceBackoff' board/opd2515/package

# 一加
git -C /Users/mac/Project/onepluspad-2pro-macos log --oneline --grep='stylus|awdl|speaker' -i | head -20
```

---

*关联：[COMMUNITY-INTEL.md](./COMMUNITY-INTEL.md)、[HW-PR-AUDIT.md](./HW-PR-AUDIT.md)、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) T1/T2、`scripts/diag_airdrop.py`。*