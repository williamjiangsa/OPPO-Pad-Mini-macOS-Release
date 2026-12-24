# 一加 Pad 2 Pro macOS v0.14.1 移植候选调查（阶段 3C）

> **调查范围**：只读对照，不改内核/用户态代码。  
> **参考仓**：`/Users/mac/Project/onepluspad-2pro-macos`（见 [ONEPLUS-REF-REPO.md](./ONEPLUS-REF-REPO.md)）  
> **参考 HEAD**：`f28ed30f`（`v0.14.1-1-gf28ed30f`，标签 `v0.14.1` 指向 `619a2d3b`）  
> **对照本仓**：OPPO Pad Mini（`OPD2515` / SM8845P / Adreno 830 系）公开树 `board/opd2515/package/` 等。  
> **板级红线**：凡依赖 SM8750 专有 MMIO、固件路径、`Sm8750*` 驱动名或一加 DT 绑定的改动，一律标为 **不可直移，仅移植通用机制/算法**。

---

## 总表（PHASE2-PLAN §3C 四项）

| # | 候选 | 一加 v0.14.1 落点（代表） | 本仓现状（rg 佐证） | 关系 | 移植难度 | 建议工人 |
|---|------|---------------------------|---------------------|------|----------|----------|
| ① | 相机预览优化 / 内存按需 | `7e93a92c`（v0.14.0 线）+ `3449813c`/`b8b51543`（v0.14.1） | `Opd2515Camera.cpp` 懒分配 + `FEATURE-GAP-MATRIX` 已标「做对」 | 内存：**本地已有**；预览/用户态：**一加 v0.14.1 更优** | 内核：**直移思路已落地**；用户态 ISP：**需适配**（传感器/旋转 PR #75） | 内存：无；预览：**A 审 #75 → C** |
| ② | Wi-Fi AP 漫游 / 选点 | `8e42b0e6`（`WifiSta.h` 等 10 文件） | `Opd2515WifiScan.h` `selectJoinBss` + T1/T2 RSSI/LQM | **互补**（关联态弱信号刷新一加新增） | **需适配**（WCN/固件 SM8845P，机制可 port） | **C**（配 `wifi_host_test` Red→Green） |
| ③ | USB 数据角色自动恢复 | `8e85e37b`（`ControllerLoan.h` 等 4 文件） | `Opd2515UsbProto.h` `HostGate` + `Opd2515Usb.cpp` | **机制互补**（架构不同，语义需对照） | **需适配**（DWC3/QSCRATCH 板级，逻辑可移植） | **C**（串口 + 扩展坞 E3） |
| ④ | Metal 性能指标（HUD） | `53105349`（`FramePacing.h` + 前端挂钩） | 本仓 **无** `FramePacing`/`FPCommandBuffer*`（rg 零命中） | **一加独有**（本仓缺口） | **需适配**（落点 `AdrenoMetal` opd2515，GPU 无关） | **C**（Metal 线 + Gate C 主机测） |

---

## ① 相机预览优化 / 相机内存按需分配

### 一加侧（提交与文件）

| 主题 | Commit | 路径与规模 | 核心机制（一句话） |
|------|--------|------------|-------------------|
| **内存按需 / 取消启动预留 16 MiB** | `7e93a92c`（2025-12-16，CHANGELOG #345） | `drivers/soc/camera/CameraSmmuWindow.h`（~126 行级改动）、`Sm8750Camera.cpp`（~165 行）、`CameraStream.h`、`camera_host.cpp`（+307 行测） | 3 级 SMMU 4 KiB L3 表 + **按会话** `dmaAlloc()` 分配非连续页，去掉启动时 wired 连续 16 MiB。 |
| **预览帧率 / 用户态 ISP 合一** | `3449813c`（v0.14.1） | `drivers/soc/camera/ErhaiCameraIsp.h`（1044 行，自 userland 上移）、删 `CameraPreview.h`；`userland/camera/CameraFrame.h`（51 行）、`CameraClient.m` 等 **17 文件 +305/−252** | 相机 App / Extension / 主机测 **共一条** `ErhaiCameraIsp` 路径，减每帧 objc/颜色转换；CHANGELOG 称前摄 ~8→30 fps、后摄 ~6→30 fps。 |
| **直播 fault 轮询** | `b8b51543`（v0.14.1） | `drivers/soc/camera/CameraStream.h`（8 行改动）、`camera_host.cpp` | 取消 100 µs 全 guard 字节扫描，改为 **每帧 BUF_DONE** 检 SMMU fault，降 CPU 占满导致的预览卡顿。 |

板级绑定：`Sm8750Camera.cpp`、TFE/CSID **SM8750** 寄存器与固件 — **不可直移实现**，仅移植 **SMMU 按需页表** 与 **用户态 ISP 架构** 思路。

### 本仓现状（rg / 矩阵）

```text
board/opd2515/package/Opd2515Camera.cpp:13   — 100% lazy OFF at boot
board/opd2515/package/Opd2515Camera.cpp:777-807 — ensureShmAllocatedLocked() 按需 16 MiB ring + SMMU 表
docs/porting/FEATURE-GAP-MATRIX.md:596       — 明确「OPPO 已做对：懒分配 + 非连续页」
tools/tablet/OPDCamera/OPDRaw10Isp.h         — Extension 侧 ISP（无单独 Camera.app 与一加同级合一）
```

### 结论

- **内存按需**：两边目标一致；一加 `7e93a92c` 与本仓 `ensureShmAllocatedLocked` **同源设计**，**无需再跟一加抢内存线**。
- **预览优化**：v0.14.1 价值在 **用户态 ISP 合一 + fault 轮询**；本仓可对标 `OPDRaw10Isp` + `OPDCameraExtension.mm`，吸收算法时注意 **PR #75 镜像/旋转**（见 `HW-PR-AUDIT.md`），属 **SM8845P 传感器标定**，非一加补丁直 copy。
- **移植难度**：内核懒分配 **直移（已完成）**；v0.14.1 预览相关 **需适配**；MMIO/传感器 **板级不可移**。

---

## ② Wi-Fi AP 漫游 / 选点（酒店、机场）

### 一加侧

| Commit | 路径与行数 | 核心机制（一句话） |
|--------|------------|-------------------|
| **`8e42b0e6`**（v0.14.1，"rank eligible 5 GHz peers…"） | `Sm8750Wifi.cpp` (+44/−22)、`WifiSta.h` (+73 行级)、**新建** `WifiNameScan.h`（265 行）、`WifiApple80211.h`、`sta_host.cpp` (+85)、`apple80211_host.cpp` (+29) 等 **10 文件 +280/−46** | 将候选 AP 按 **兼容类 + 5 GHz RSSI** 排序（强信号雷达信道不再被「类顺序」误删）；**关联后弱信号跃迁** 时用既有 radio worker **刷新扫描表**，扫描宽限期与 beacon 读指针与 **本关联** 绑定。 |

通用机制：`StaClass` / `minRssi5` / 新鲜度优先 — 与 Apple「约 -75 dBm 开始找漫游候选」文档一致（见一加 `WifiApple80211.h` 注释，本仓 `Opd2515LinkQuality.h` 同源阈值）。

板级绑定：`Sm8750Wifi`、WCN7750 同类固件 WMI — **不可直移文件**，需落在 `Opd2515Wifi*.cpp/h`。

### 本仓现状

```text
board/opd2515/package/Opd2515WifiScan.h:82-104  — selectJoinBss()：RSSI + 5 GHz 加分 + 60 s 新鲜度 + BSSID pin
tests/wifi_host_test.cpp:1524-1586              — testJoinBssSelection（含 358 s 陈旧 BSS 输给更新弱 AP）
board/opd2515/package/Opd2515WifiNet.cpp:162    — ifnet_set_link_quality（与一加 #190 同族）
board/opd2515/package/Opd2515Wifi.cpp:574+     — 关联态 beacon-RSSI 陈旧时 WMI_REQUEST_STATS（T1/T2）
```

**缺口**：本仓 **无** 一加式 `StaClass` 雷达/弱 5G 分桶排序；**无** `8e42b0e6` 描述的「弱信号跃迁触发扫描表刷新」整块（关联态漫游体验可能弱于 v0.14.1）。

### 结论

- **互补**：Join 选点本仓已有基线；一加 v0.14.1 加强 **多 AP 同名 SSID / 雷达信道 / 关联态弱链路**。
- **移植难度**：**需适配**（算法 + STA 状态机合入 `Opd2515Wifi.cpp` / 扫描缓存）；固件 WMI **板级绑定**。
- **建议工人**：**C**；先用 `wifi_host_test.cpp` 移植一加 `sta_host.cpp` 向量（Fail-before-Fix），再谈真机酒店 AP。

---

## ③ USB 数据角色自动恢复（扩展坞）

### 一加侧

| Commit | 路径与行数 | 核心机制（一句话） |
|--------|------------|-------------------|
| **`8e85e37b`**（v0.14.1，@Ayuilos；CHANGELOG.en「USB: resume host mode after…」） | `ControllerLoan.h`（46 行，+20/−?）、`Sm8750UsbHost.cpp`（4 行）、`host_session.cpp`（+107 行测）、`lifecycle.cpp`（8 行） | 同连接 **UFP→DFP→UFP** 数据角色交换时：`LoanEnd::role` **不再** `loanEndBars` 锁死连接；干净退回 device 后 **清 latched**，可按 Linux `ucsi_partner_change` 再次 `begin()` host。 |

参考语义（可移植，非寄存器）：`ControllerLoan.h:43-45` — `loanEndBars` 对 `unplug`/`role` 返回 false。

板级：一加 `Sm8750UsbHost` + UCSI 消息布局 — **不可直移源文件**。

### 本仓现状

```text
board/opd2515/package/Opd2515UsbProto.h:676-700  — HostGate（debounce、failedGenPlus1）
board/opd2515/package/Opd2515Usb.cpp:1006-1028     — hostGateStep → enterHost/leaveHost("cable")
```

架构差异：本仓用 **`HostGate` + 单次 xhci 租约**，无一加 `ControllerLoan`/`RoleSwitch` 状态机；`hostGateMarkFailed` 仅在 **xHCI enter 失败** 时置位（`:581`），**未见** 一加 PR 中「role 结束误锁死」的同名 bug，但 **同连接角色反转是否总能再进 host** 未经 8e85e37b 级主机测锁定。

### 结论

- **互补**：应移植 **语义**（role 结束 ≠ 永久 failedGen），对照 `Opd2515Usb.cpp` OTG tick 与 `partnerType`/`generation` 变迁写 **Red→Green**（可抄一加 `host_session.cpp` 场景，改绑 `HostGate` API）。
- **移植难度**：**需适配**；DWC3/QSCRATCH/SMMU CB2 **板级不可直移**。
- **建议工人**：**C**（扩展坞 + `usb otg` 串口场景 E3）。

---

## ④ Metal 性能指标（Performance HUD）

### 一加侧

| Commit | 路径与行数 | 核心机制（一句话） |
|--------|------------|-------------------|
| **`53105349`**（v0.14.1，@minjeg） | `userland/metal/NativeMetal/FramePacing.h`（**59 行**）、`NativeBridgeMetalFrontend.mm`（+21 行级）、`tests/metal/test_frame_pacing.cpp`（90 行）、`tests/metal/frame_pacing.py`（67 行） | `MTL_HUD_ENABLED=1` 时 weak-import **`_FPCommandBuffer*`**，在 command buffer 创建/提交/调度/完成时上报 **mach_absolute_time** 刻度 GPU 时间，修 HUD「GPU 0.00 ms」。 |

关联变更（同版本 CHANGELOG #413）：显示驱动回传帧时间 → HUD **真实帧率**（一加显示栈，**SM8750 DPU** — 本仓若要对标需查 `Opd2515Display` 是否已有，本次 rg 未展开）。

GPU：**Adreno 830 vs 本仓 Adreno 同族** — `FramePacing` 挂钩在 **NativeMetal 前端**，与 GPU 寄存器无关，**可跨板移植到 AdrenoMetal fork**。

### 本仓现状

```text
rg 'FramePacing|FPCommandBuffer|MTL_HUD' → 无匹配
scripts/setup_build.sh                  — Metal 补丁在 GuangYiDing/AdrenoMetal opd2515（本公开仓无 NativeBridge 源码树）
```

### 结论

- **一加更优 / 本仓缺口**：HUD GPU 时间与命令缓冲计数依赖 **FramePacing 桥**，本仓未合入。
- **移植难度**：**需适配** — 在 **AdrenoMetal `opd2515` 分支** 增同等 weak hooks + Gate C 主机测（禁止在本仓重建整棵 metal 补丁目录，遵守 AGENTS.md 跨仓铁律）。
- **建议工人**：**C**（与 GPU-01~07 可观测性并列，不替代内存根因线）。

---

## 调查方法记录

```bash
# 参考仓
cd /Users/mac/Project/onepluspad-2pro-macos
git describe --tags --always   # → v0.14.1-1-gf28ed30f
git log v0.14.0..v0.14.1 --oneline
git log v0.13.0..HEAD --oneline -i --grep=camera
git show <commit> --stat

# 本仓（worktree）
rg -i 'camera|preview|lazy|FramePacing|loanEnd|selectJoinBss|HostGate' board/opd2515 package tests docs/porting
```

---

## 与 PHASE2-PLAN §3C 派工对齐

| PHASE2-PLAN 行 | 本调查结论 |
|----------------|------------|
| 相机…先确认差距再动 | **差距在预览/用户态与 fault 轮询，不在内核懒分配** → A 已调查；动刀前走 **#75 + Erhai 式合一** |
| Wi-Fi AP 漫游 | **优先 port `8e42b0e6` 算法块** |
| USB 数据角色 | **优先 port `8e85e37b` 语义到 HostGate** |
| Metal 性能指标 | **优先 port `53105349` 至 AdrenoMetal** |

*文档版本：调查工人 A，2026-12-24。*