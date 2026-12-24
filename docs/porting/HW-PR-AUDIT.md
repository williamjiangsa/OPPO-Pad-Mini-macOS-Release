# 阶段 3D · 社区硬件 PR 初筛（只审不改码）

> **执行**：工人 A · 2026-12-24  
> **方法**：逐 PR 拉取 GitHub `.diff`（HTTP 200 即视为拉取成功）；本地对照 `rg` / 路径存在性（分支 `sh/orch/orch_my13vh8p_9vc3o9__A`）。  
> **四档结论**：`可直接吸收` / `需改造` / `冲突` / `不可用`  
> **承接工人**：对齐 `PHASE2-PLAN.md` §3D 表（A 审核后由列名工人吸收/把关）。

| PR | 标题（GitHub） | 合并状态 | Diff |
|----|----------------|----------|------|
| [#106](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/106) | fix(dp): retry segmented EDID block reads across DP-to-HDMI bridges | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/106.diff |
| [#95](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/95) | fix(wifi): WPA3-SAE H2E token order, 256-BSS heap cache, hotspot scan | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/95.diff |
| [#92](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/92) | feat(touch-ui): lock screen keyboard and custom account at install | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/92.diff |
| [#77](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/77) | feat(touch): opt-in tap-to-wake and lockscreen idle auto-off | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/77.diff |
| [#75](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/75) | fix(camera): correct upright rotation and natural horizontal mirroring | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/75.diff |
| [#101](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/101) | feat(display): read-only ColorOS QDCM → macOS ICC profile extractor | open，未合并 | https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/101.diff |

---

## PR #106 — DP→HDMI 桥接 EDID

| 项 | 内容 |
|----|------|
| **规模** | **3** 文件，**+379 / −31** 行（diff **469** 行） |
| **文件清单** | `board/opd2515/package/Opd2515DpProto.h` (+90/−0)；`Opd2515Dp.cpp` (+42/−11)；`tests/dp_host_test.cpp` (+247/−20) |
| **核心改动** | 抽出共享 `EdidBlockIo` / `readEdidBlockRobust` 等，对 DP AUX 分段 EDID 读增加重试与块校验，修复桥接器 MOT/全 0xFF 导致外接屏不亮。 |
| **本地冲突面** | 本地 **有** `Opd2515Dp.cpp` EDID 路径，**无** `readEdidBlockRobust`/`EdidBlockIo`（`rg` 全仓 0）；与 Phase 1/T1/T2 **无交叠**。外接屏与 **SEC-01 #11** 热点/Wi‑Fi 无关。 |
| **四档结论** | **可直接吸收** |
| **建议工人** | **A** 审核已完成 → **C** 合并 + Gate C `dp_host_test`；真机 HDMI 桥验收（阶段 3 硬件项 / 外接屏） |

---

## PR #95 — WPA3-SAE H2E / 256 BSS / 热点扫描

| 项 | 内容 |
|----|------|
| **规模** | **6** 文件，**+371 / −43** 行（diff **698** 行） |
| **文件清单** | `Opd2515WifiScan.h` (+124/−3)；`Opd2515WifiNet.cpp` (+82/−5)；`Opd2515Wifi.cpp` (+41/−18)；`Opd2515Sae.h` (+14/−16)；`Opd2515Wifi.h` (+1/−1)；`tests/wifi_host_test.cpp` (+109/−0) |
| **核心改动** | SAE Commit 帧 **H2E Anti-Clogging Token 移到 Scalar/Element 之后**（IEEE 顺序）；BSS 缓存 **64→256 且堆分配**（避 `__NATIVE_DATA` 启动卡死）；`scan_covers` 增 `maxAgeMs`；`WifiNet` 扫描链/排队。 |
| **本地冲突面** | **高交叠**：Phase 1 **T1** 已在 `Opd2515Wifi.cpp` 引入 `radioOff`/`paceBackoff`/`wifiPaceWait`（约 5608–6456 行）；**T2** 已在 `Opd2515WifiNet.cpp` 实现 `ifnet_set_link_quality`（约 36–176 行）。PR diff 触及 **同一文件** 的扫描表、`opd2515_wifi_scan_covers`、mgmt 解析等 hunks（`.diff` 约 4902、5521、5616 行附近），**需三方合并**。`Opd2515Sae.h` 本地已有 H2E Container IE，但 PR 将 token **从 scalar 前改为 scalar/element 后**——与现主线 **语义冲突**，须以 PR 的 IEEE 顺序为准并 **重写/扩展** `wifi_host_test` Fail-before-Fix。`Opd2515Wifi.cpp:631` 仍为注释 **「Scan cache (64 APs)」**，PR 改为 256 堆分配——吸收后替换 T0 静态布局。 |
| **四档结论** | **需改造**（非单纯 cherry-pick；合并 + 单测 + V2 回归） |
| **建议工人** | **A** 初筛 → **B** 把关 Wi‑Fi/SAE 与 T1/T2 合并策略 → **C** 实施合并；关联 **OPPO #107** / **SEC-01 §11** |

---

## PR #92 — 锁屏软键盘 / 安装期账户

| 项 | 内容 |
|----|------|
| **规模** | **58** 文件，**+1466 / −170** 行（diff **2980** 行） |
| **文件清单（按体量）** | 新增：`OPDLockScreenCoordinator.swift` (+201)、`lock_screen_core_swift_test.swift` (+144)、`OPDOwnWindowKeys.swift` (+135)、`kbd_ui_render_test.swift` (+134)、`OPDLockScreenCore/Space.swift` (+116/+113)、`OPDAccountName.h` (+51)；改动：`prepare_runtime_inputs.py` (+57/−17)、`OPDKeyboardPanel.swift`、`OPDHidBridge.mm`、`OPDUnlock*` 多处；文档与 `macos:macos` 默认路径批量替换（README/docs/scripts 等 **20+** 文件）。 |
| **核心改动** | 安装阶段可设用户名密码；loginwindow 锁屏 **独立 SkyLight space + 自有窗口** 软键盘；`__CGPreLoginApp` 合规；Gate C Swift 单测。 |
| **本地冲突面** | 本地 **无** `OPDLockScreen*` 新文件（纯增量）。**交叠**：`prepare_runtime_inputs.py` 与 `build-data-seed --user macos:macos` 默认（本仓仍有）；`scripts/daily_workload.py` PR 有 ±7 行 touch（本分支 **S0-7** 已改同一文件，后续合并须人工）；`OPDUnlockSettingsView.swift` 与 **PR #77** 均改锁屏设置；`unlock_host_test.cpp` 与 **#77** 双改。`opd-unlockd.mm` 在 #77 有大改，**#92 与 #77 需定序**（建议先 #92 账户/键盘基座，再 #77 tapwake，或一次集成分支）。 |
| **四档结论** | **需改造**（大范围 + 与 #77 定序 + 文档/默认用户策略） |
| **建议工人** | **A** 审核 → **C** 吸收（UI/脚本）；**pad-gui** E2E 红线验收（`opd2515-pad-gui`）；关联 **#97** 改密/SEP 仅测不改安全宣称 |

---

## PR #77 — Tap-to-wake / 锁屏自动熄屏

| 项 | 内容 |
|----|------|
| **规模** | **8** 文件，**+819 / −59** 行（diff **1323** 行） |
| **文件清单** | `Opd2515TouchProto.h` (+175/−0)；`Opd2515Buttons.cpp` (+144/−8)；`Opd2515TouchProbe.cpp` (+112/−20)；`tests/touch_host_test.cpp` (+94/−1)；`opd-unlockd.mm` (+151/−12)；`OPDUnlockCore.h`、`OPDUnlockSettingsView.swift`、`unlock_host_test.cpp` |
| **核心改动** | `TapWakeState` 整型状态机 + 息屏 2× 快扫；**默认 OFF**（`gTouchTapWakeEnable`、`tapwake` boot-arg）；锁屏 `touch_idle` 自动熄屏与 `opd2515_lock_idle_sec` sysctl。 |
| **本地冲突面** | 本地 **无** `tapWake`/`opd2515_lock_idle`（`rg` 0）。**有** `Opd2515Buttons.cpp` `applyScreenOffState`（356 行起）——PR 在同文件挂 `touch_idle` 与锁屏计时，与未合并 **PR #57**（OLED ULPS 息屏）及 **PWR 线** `pacedOff`/熄屏 **<1W** 目标 **功能交叠**（非同一 hunk 必然冲突，但验收与默认策略须 D 线统一）。`Opd2515TouchProbe.cpp` 为 GT9966 主路径，合并后须跑 **touch_host_test** + **L-07** 真机。 |
| **四档结论** | **需改造**（Hot-Toggle 已满足；须与 PWR/#57/#92 联动定默认） |
| **建议工人** | **A** 审核 → **C** 内核/触控合并 → **D** PWR 线验待机（默认 OFF，串口转正）；与 **PR #92** 定序 |

---

## PR #75 — 相机方向 / 镜像

| 项 | 内容 |
|----|------|
| **规模** | **6** 文件，**+16 / −15** 行（diff **98** 行）；含二进制 `OPDCamera-kit.tar.zst` 与 `SHA256SUMS` |
| **文件清单** | `Opd2515CameraProto.h` (+4/−6)；`OPDCameraExtension.mm` (+5/−2)；`camera_host_test.cpp`；`OPDRaw10Isp.h`；`releases/*` |
| **核心改动** | 前后置统一 `(90+disp)%360` 直立旋转；**仅后置** `mirrorX`（修复前置被误镜像、后置仍反）。 |
| **本地冲突面** | 本地 `Opd2515CameraProto.h:286` 仍 **前置 `(270+disp)%360`** 且注释「live-verified」——与 PR **直接相反**，吸收即 **推翻现网标定**。`OPDCameraExtension.mm` 本地 `mirrorX = (front)`，PR 改为 `(rear)`。**无** T1/T2 交叠。 |
| **四档结论** | **需改造**（逻辑小但需 **真机 E3** 重标定后方可替换注释；binary kit 须重打包） |
| **建议工人** | **A** 审核 → **C** 合并 + `camera_host_test`；真机预览/拍照 **pad-ui** 验收 |

---

## PR #101 — ColorOS QDCM → ICC

| 项 | 内容 |
|----|------|
| **规模** | **4** 文件，**+780 / −0** 行（diff **809** 行） |
| **文件清单** | `scripts/extract_display_icc.py` (+520)；`tests/test_display_icc_extractor.py` (+202)；`docs/DISPLAY_CALIBRATION.md` (+48)；`scripts/preflight_audit.py` (+10) |
| **核心改动** | 只读解析 ColorOS `qdcm_calib_data_*` JSON，生成 macOS ICC；Gate C 向量来自独立 JSON fixture；preflight 登记新测。 |
| **本地冲突面** | 本地 **无** `extract_display_icc.py`（`glob` 0）；`preflight_audit.py` 本地已有 **S0-7 / 其他** 增量时合并仅小 hunks（+10 行注册）。**无** 内核/Phase1 Wi‑Fi 交叠。专有 QDCM **不得入库**，脚本仅主机运行。 |
| **四档结论** | **可直接吸收** |
| **建议工人** | **A** 审核 → **E** 或 **C** 合并 + `preflight_audit --gate-c-only`；可选与 `tools/tablet/opd-colorspace.c` 文档交叉 |

---

## 汇总排队建议

| 优先级 | PR | 结论 | 下一步 |
|--------|-----|------|--------|
| P1 | **#101** | 可直接吸收 | 独立 PR，无设备依赖 |
| P1 | **#106** | 可直接吸收 | 合并 + `dp_host_test` → 外接屏真机 |
| P2 | **#75** | 需改造 | 真机确认后合并 + 重打 `OPDCamera-kit` |
| P2 | **#95** | 需改造 | **B** 出合并方案 → **C** + T1/T2/V2 回归 |
| P3 | **#92** | 需改造 | 与 **#77** 定序；大 PR 专分支 |
| P3 | **#77** | 需改造 | 合并后 **D** 待机/PWR；默认保持 OFF |

**BLOCKED**：无（6 个 `.diff` 均 HTTP 200 拉取成功）。

## 复现

```bash
for n in 106 95 92 77 75 101; do
  curl -sSL -o "/tmp/opd_pr_${n}.diff" \
    "https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/pull/${n}.diff"
done
```