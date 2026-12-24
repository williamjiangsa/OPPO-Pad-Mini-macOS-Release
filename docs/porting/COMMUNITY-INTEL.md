# 社区情报核实（S0-3）

> **执行**：工人 A · 阶段 0 / S0-3  
> **分支 / HEAD**：`sh/orch/orch_my13vh8p_9vc3o9__A` @ `31a1710`  
> **核实时间**：2026-12-24  
> **说明**：本 worktree **未包含** `docs/porting/PHASE2-PLAN.md`（指挥官文档可能在其他分支）；下列编号按任务书与 PHASE2-PLAN 摘要列出。

## 核实方法

| 来源 | 用途 |
|------|------|
| GitHub REST API（`api.github.com`，无 token） | OPPO Issue/PR、UniXNU Issue、一加 Release 元数据 |
| `raw.githubusercontent.com` | 钉扎 `GuangYiDing/UniXNU@3af1880` 内 `pipe2` 补丁原文 |
| 本仓 `git log` / `rg` | 与 `main` 线本地源码关系 |
| 本机路径探测 | 一加参考仓是否已克隆 |

**局限**：本机无 `gh` CLI；API 在批量拉取 PR files 时触发 **HTTP 403 rate limit**，PR #75/#77/#81/#89/#95/#106 的改动文件列表未再拉取，关系判断改以 PR 正文 + 本地 `rg`/路径存在性为准（下表已注明）。

---

## 总表（每编号一行）

| 编号 | ① 存在性 | ② 最新状态 | ③ 核心内容摘要 | ④ 与本地代码关系 |
|------|----------|------------|----------------|------------------|
| **OPPO #85** | 是 | **open** | 零 GPU 提交时每个 `AGXDeviceUserClient` 仍预占 ~204–218 个 `AGXBoView`（~315–334 MiB Wired），多客户端挤爆 RAM → Jetsam / Safari·活动监视器卡死（v0.5.1 必现） | **部分含**：已合入 `AGXBoView` backing 生命周期修复（`64cf077`，`Opd2515AgxAccelerator.cpp` + `tests/agx_bo_hold_host_test.cpp`），但 Issue 仍 open，针对的是**预分配 BoView 数量/内存占用**，本地 `rg` 无对应限额/懒分配改动；`git log --grep="#85"` 无命中 |
| **OPPO #97** | 是 | **open** | 系统设置 / `passwd` 改密时创建首个 SEP 凭据失败，AKS `0xe00002c7`；Secure Token disabled | **未含**：`board/opd2515/board.toml` 明示 SM8845P 无 Apple PMGR/SEP；`KeyStoreProbe.cpp` 为软件 AKS 路径；`tests/keystore_config_host_test.cpp` 仅列预期错误码含 `0xe00002c7`，无 P-256/SEP 凭据创建修复；`git log --grep="#97"` 无命中 |
| **OPPO #100** | 是 | **closed** | `os.pipe()` / `subprocess` EBADF：根因在 UniXNU `pipe2`（#148）syscall ABI（`copyout` vs `retval[0..1]`），关联 #74/#78 | **未含（上游钉扎仍复现）**：`scripts/setup_build.sh` 钉 `UNIXNU_COMMIT=3af1880`；`raw.githubusercontent.com/.../darwin26-syscalls.patch` 中 `pipe2` 仍 `copyout(fds,...)` 且 `__unused int32_t *retval`；本仓 `board/opd2515/patches/xnu` **无** `pipe2` 修复；`rg pipe2` 全仓无命中 |
| **OPPO #103** | 是 | **open** | 息屏后 ADSP GLINK TX 卡死（`inFlight=4`），外放永久无声直至重启（v0.5.2 / .500 槽） | **未含**：`rg` 无 #103/GLINK 息屏卡死修复；`QcomGlink.h`/`ShengGpr.h` 仅为协议层；Issue open |
| **OPPO #105** | 是 | **open** | 双 TFA9866 均读 I2S Slot0（`0x35[0x22]=0x0210`）→ 假立体声/右声道丢失；高音量破音 | **未含**：`rg -i tfa9866|0x0210` 在 `board/` 无功放槽位修复；Issue open |
| **OPPO #99** | 是 | **open** | OPPO Pencil 3 Pro 落笔断续：`inRange` 丢帧触发 3 帧抬笔判定（v0.5.2） | **部分含**：CHANGELOG `v0.5.1`/`#29` 有 Pencil 压感与套件修复；`tools/tablet/OPDPenBridge/` 存在；但 **无** `inRange`/3 帧抬笔逻辑关键字（`rg inRange` 无驱动侧命中）；Issue 仍 open |
| **OPPO #80** | 是 | **open** | 高密度 Apple 设备 + 跨信道 MCC 下 AirDrop 不稳：AWDL 8 槽 peer 僵尸化、`RX ADDBA_REQ q=0x0`（v0.5.2） | **部分含**：`CHANGELOG`/`3bf3c72` 曾 Closes #25 的 AWDL 全栈修复；`board/.../Opd2515WifiAwdl*.h` 与 xnu `0015-opd2515-awdl-allow-wifip2pd.patch` 在树内；Issue #80 仍 open（更新场景/弱信号驱逐） |
| **OPPO #107** | 是 | **open** | 系统设置 Wi‑Fi「个人热点」分组间歇消失：`sharingd`/`SDHotspotAgent`/BLE Family CLink | **部分含**：`tests/test_unixnu_kernel_patches.py` 含 `sharingd` `SDHotspotAgent` 补丁位点；`scripts/diag_airdrop.py` 诊断 sharingd；**无**热点 UI 可见性根因修复；Issue open |
| **OPPO #72** | 是 | **open** | Feature：真 s2idle/SS3 深睡与待机功耗，目标 8h 耗电 3–5% | **部分含**：`Opd2515PlatformSleep*.cpp`/`Opd2515Suspend.cpp` 已有 SS3 参数 `0x0200b354`、sequencer 与 `opd-sleep-en`；`Opd2515Suspend.cpp` 中 `opd2515_enter_platform_sleep` **仍为 stub**，`platform_live=0`；`docs/orchestration/POWER_TUNING.md` 写明真 s2idle 未实测 |
| **OPPO PR #57** | 是 | **open**（未合并） | `OPDTouchControl` 可选 OLED 空闲 ULPS（默认关，Hot-Toggle） | **未含**：本地无 `Opd2515IdleDisplay*.h`（`glob **/Opd2515IdleDisplay*` 0 文件）；`rg ULPS` 仅有 `Opd2515DpuProbe`/热管理路径，非 PR #57 套件；API 列出 PR 改 22 文件含 `Opd2515IdleDisplayProto.h` |
| **OPPO PR #67** | 是 | **open**（未合并） | 实验性 WPA2-Enterprise / 802.1X（EAP-TLS、`AUTH_UPPER=0x0080`、MSK 注入） | **未含**：`Opd2515Wpa2.h` 以 WPA2-PSK/WPA3-SAE 为主；`rg Enterprise\|EAP-TLS\|AUTH_UPPER` 无企业网路径；PR 改 `Opd2515Wifi.cpp` 等 8 文件 |
| **OPPO PR #75** | 是 | **open**（未合并） | 相机预览：横屏 `rotationDeg=270` 上下颠倒；前后置 `mirrorX` 错误 | **冲突/未含**：`Opd2515CameraProto.h` 仍 `kCamFront → (270+disp)%360`（PR 提议统一 `(90+disp)%360`）；`rg mirrorX` 在 camera 包无命中；PR 未合并 |
| **OPPO PR #77** | 是 | **open**（未合并） | 可选 tap-to-wake + 锁屏短时自动息屏（低功耗整型状态机） | **未含**：`rg tapWake\|TapWake` 全仓 0 命中；PR 未合并 |
| **OPPO PR #81** | 是 | **open**（未合并） | 系统睡眠（默认关）：XNU `0043–0045` suspend、`Opd2515Lpm`、UFS Hibern8、电源键 PDC 唤醒 | **部分含**：本仓已有 **不同语义** 的 `0043-opd2515-sched-bg-no-prime-sysctl.patch`、`0045-opd2515-ufs-s2idle-gate.patch`、`0046-opd2515-usbcon-s2idle-gate.patch`（`board/opd2515/patches/xnu/series`）；`ufs` s2idle 路径见 `Opd2515UfsBlockStorage.cpp`；但 PR 描述的 **IOPM 真系统睡眠 + 板级 `enter_platform_sleep` 实装** 与本地 stub **不等价** |
| **OPPO PR #89** | 是 | **open**（未合并） | 常亮待机：UFS 4.0 Auto-Hibern8（`REG_AHIT=0x0c0a`，声称 ~628 mW）、熄屏 `pacedOff` <1 W | **部分含**：`Opd2515UfsBlockStorage.cpp` 已有 `ufsAhitSetMs(1u)`，但仅 **`ufsPowerOff` s2idle 离线路径**（约 216 行）；PR 主张 **日常熄屏即启用 AHIT** + 热管理节拍，未合并；`Opd2515ThermalPower.cpp` 有 `pacedOff` 调频钩子 |
| **OPPO PR #92** | 是 | **open**（未合并） | 安装时自定义账户/密码；无 OPDUnlock 时锁屏软键盘（loginwindow prelogin 约束） | **未含**：`prepare_runtime_inputs.py` `build-data-seed` 默认 `--user macos:macos`（约 1183 行），无安装期交互式账户；PR 未合并 |
| **OPPO PR #95** | 是 | **open**（未合并） | WPA3-SAE H2E token IE 顺序、256-BSS **堆**缓存、热点扫描排队 | **部分含/可能冲突**：`Opd2515Sae.h` `saeBuildCommitFrame` 已有 H2E Container IE 路径（764–775 行），是否与 PR IEEE 顺序一致 **未 diff**（PR 未合并）；本地 `Opd2515WifiScan.h` 有 BSS 缓存辅助但 **未见** PR 所述 256 堆分配改动；`git log --grep="#95"` 无命中 |
| **OPPO PR #101** | 是 | **open**（未合并） | 只读从 ColorOS QDCM JSON 提取 ICC（`scripts/extract_display...`） | **未含**：`glob **/extract_disp*` 0 文件；PR 未合并 |
| **OPPO PR #106** | 是 | **open**（未合并） | DP EDID 分段 AUX 读取重试（HDMI 桥 MOT/全 0xFF） | **未含**：`Opd2515Dp.cpp` 有 EDID 读取但 `rg readEdidBlockRobust\|EdidBlockIo` 0 命中；PR 未合并 |
| **UniXNU #413** | 是 | **open**（issue） | OPD2515：`SecureEnclave.isAvailable==true` 但 P-256 Secure Enclave 密钥创建失败（-26275），影响 Codex 远程授权 | **未含**：与 OPPO #97 同类；`board.toml` 无硬件 SEP；无 UniXNU 安全处理器仿真修复；本仓仅软件 AES/KeyStore 探针 |
| **UniXNU #428** | 是 | **open**（issue） | `pipe2` #148：`copyout` 写 fd 但未填 `retval[0..1]` → 用户态得到 `{0,0}` 并泄漏 fd | **未含**：与 OPPO #100 同源；钉扎 `UniXNU@3af1880` 补丁仍为上表 #100 所证 buggy 实现；Issue open |
| **一加 v0.13.0** | 是（Release） | 已发布 | `yzddmr6/onepluspad-2pro-macos`：macOS **26C62** 正式版、预构建包免 Xcode/KDK、12/16 GB 通用内存表、低电量模式、Turnip/图形补丁清理、文档重写 | **未移植**：本 OPPO 线仍 **26C5035r**（`board.toml`/文档）；无 `tools/build bundle --prebuilt` 一加式流水线；仅设计借鉴（注释中 onepluspad 睡眠/安装思路） |
| **一加 v0.13.1** | 是（Release） | 已发布 | 修复预构建驱动指纹随 Python 版本漂移（#396）；合入 7 项社区 PR（键盘盖蓝牙键位、触控 SPI 性能、Wi‑Fi 省电、调频、Metal Inf、状态栏、跑分） | **未含**：OPPO 构建链仍 `prepare_runtime_inputs.py` + 自有 Gate C，无一加 #396 指纹算法；个别主题（Wi‑Fi 省电、Metal）可能在 AdrenoMetal 分叉独立演进，**无**自动跟踪 |
| **一加 v0.14.0** | 是（Release） | 已发布 | 平板端安装器、`tools/install update` 保数据；USB 外设/80 W 快充；EEVEE/Telegram/Spotlight 修复；存储性能；Pad 4 Pro / Pad 3 型号 | **部分含（异构）**：本仓 `installer/` 自有 Python 后端（注释声明 follow onepluspad 设计）；**无**一加 `installer.img`/`erhai-installer` 同款产物；USB/快充/存储与 OPPO 驱动独立 |
| **一加 v0.14.1** | 是（Release） | 已发布 | 修复 0.14.0 分区/codepage 850；合入 **16 个社区 PR**；夜览、相机流畅、缩放接缝；安装网络/电量等修复 | **未含**：Release 笔记未逐条映射到 OPPO commit；本地无 v0.14.1 标签；阶段 3 移植需逐项 diff |

---

## 一加参考仓（GPU-06 / `A830Recovery.h` / `0031`）

| 项 | 核实结论 |
|----|----------|
| **公开仓库** | 存在：`https://github.com/yzddmr6/onepluspad-2pro-macos`（API `releases/tags/v0.13.0`–`v0.14.1` 返回 200） |
| **`A830Recovery.h`** | 存在于上游树：`drivers/soc/gpu/Sm8750Gpu/adreno830/A830Recovery.h`（及 `.cpp`）；**本 OPPO 仓 `rg A830Recovery` 0 命中** |
| **`0031` 补丁** | **与 OPPO 本地 `0031-opd2515-usbcon-klog-snapshot-and-ring.patch` 不是同一文件**。一加侧示例：`userland/turnip/patches/0031-turnip-darwin-idle-trim-reclaim.patch`（GPU idle trim/reclaim，与 GPU 故障恢复/内存回收路线相关） |
| **本机获取方式** | **无内置脚本**：`scripts/setup_build.sh` 仅克隆 `GuangYiDing/UniXNU` 等 7 个 Fork，**不包含**一加仓。标准获取：`git clone https://github.com/yzddmr6/onepluspad-2pro-macos.git`（或 `git fetch --tags` 检出 `v0.13.0`…`v0.14.1` 作只读参考）。本机执行 `ls /Users/mac/onepluspad*`：**无已克隆目录**（2026-12-24） |
| **GPU-06 依赖含义** | 要在 OPPO/AdrenoMetal `opd2515` 线实现一加已验证的 **Adreno 830 故障恢复**，需对照上游 `A830Recovery.*` 与 Turnip `0031` 系列补丁手工端口；**不能**假设 OPPO `board/opd2515/patches/xnu/0031-*` 已包含该逻辑 |

---

## 横切结论（供指挥官派工）

1. **所列 OPPO PR #57–#106 均未合并**（API `merged: false`，`git log --grep="PR#"` 无合并记录）。  
2. **P0 阻塞项**：`pipe2`（#100 closed 但 #428 open，钉扎 UniXNU 仍有问题）、SEP/P-256（#97 + UniXNU #413）在本地树 **无修复**。  
3. **功耗/睡眠**：#72、PR #81/#89 与本地 `Opd2515Suspend`/`POWER_TUNING.md` 表述一致——**基础设施部分在树内，真深睡与 <1 W 目标未 closing**。  
4. **一加 v0.13–v0.14.1**：Release 情报已联网核实；**移植工作未开始**，参考仓需维护者本机自行 clone。  
5. **BLOCKED 项**：无（Issue/PR/Release 均成功命中）；仅 **PR 文件级 API 明细**因 rate limit 未拉全，已用本地 grep 补足关系判断。

---

## 复现命令（审计用）

```bash
# OPPO 远程元数据（示例）
curl -sS "https://api.github.com/repos/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/85" | python3 -c "import sys,json; d=json.load(sys.stdin,strict=False); print(d['state'], d['title'][:80])"

# UniXNU pipe2 钉扎抽检
curl -sS "https://raw.githubusercontent.com/GuangYiDing/UniXNU/3af1880/patches/xnu-12377/darwin26-syscalls.patch" | rg "pipe2|retval"

# 本地佐证
git log --oneline --grep='#85' -5
rg -l 'TapWake|Opd2515IdleDisplay|readEdidBlockRobust' .
```