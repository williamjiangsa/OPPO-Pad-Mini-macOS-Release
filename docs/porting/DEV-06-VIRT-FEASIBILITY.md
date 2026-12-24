# DEV-06：Docker / 虚拟化可行性调研（P3）

> **范围**：仅调研，**不预设**在 OPD2515 平板 macOS 上支持 Docker Desktop / colima / lima；不改内核与用户态代码。  
> **证据等级**：本稿以仓库 `rg`、已核实 [COMMUNITY-INTEL.md](./COMMUNITY-INTEL.md) 与 2026-12-24 GitHub Search API（无 token）为主；**未在 OPD2515 真机执行** Docker/VM 启动实验。  
> **工人**：A · 对应 [PHASE2-PLAN.md](./PHASE2-PLAN.md) **DEV-06**。

---

## 问题 a）依赖链卡点（Virtualization.framework ↔ 内核 ↔ 本仓）

### 1. Docker Desktop / colima / lima 在 macOS 上的典型链路（**E1**：公开产品文档共识，非本仓实测）

| 组件 | 在 Apple Silicon **真 Mac** 上的依赖 |
|------|--------------------------------------|
| **Docker Desktop 4+** | Linux VM 由 **Virtualization.framework**（`VZVirtualMachine`）承载，底层走 **Apple Hypervisor** 用户 API（`Hypervisor.framework` / `hv_vm_*`）与特权扩展，而非 QEMU 全软件模拟。 |
| **colima** | 默认在 macOS 上通过 **Lima** 调 **VZ**；Linux 主机才走 KVM。 |
| **lima** | `vmType: vz`（Apple Silicon）→ Virtualization.framework；`qemu` 回退无硬件加速时性能与可移植性均差。 |

**卡点摘要**：需要 **① 内核/硬件能提供 Apple 风格嵌套虚拟化**；**②** `Virtualization.framework` / `Hypervisor.framework` 对当前 CPU 与 I/O 模型可用；**③** 足够 RAM/磁盘给 Linux VM（与 OPD2515 16 GiB 机型相关，属容量约束，非本稿主结论）。

### 2. 本仓 UniXNU / OPD2515 当前「暴露」的与虚拟化相关的实现（**E2**：`rg` 命中）

| 符号/机制 | 本仓证据 | 与 Docker/colima 的关系 |
|-----------|----------|-------------------------|
| **`kern.hv_vmm_present` / `vmm-hide`** | `board/opd2515/patches/xnu/0041-opd2515-vmm-hide-1024-and-space-escape.patch` 改 `bsd/kern/hvg_sysctl.c`；`KeyStoreProbe.cpp:21-31` 内建 `vmm-hide=...` 长名单；`tests/test_unixnu_kernel_patches.py` 校验名单与 1024B 上限 | **策略是向多数守护进程报告「不在 VMM 内」**（Continuity / Apple ID / AirPlay 等），**不是**启用嵌套 VM 宿主能力。 |
| **`hv_` / `hv_vm_` / `Hypervisor.framework` 驱动实现** | 本公开仓 `rg 'hypervisor\|hv_vm\|APPLEHV\|Virtualization'` → **除 `hvg_sysctl` 补丁与注释外无板级 Hypervisor 端口** | **无证据**表明 SM8845P 上已实现可创建 guest VM 的 Apple HV 栈。 |
| **`vt-paravirt=1`** | `board/opd2515/board.toml:258`；`VtParavirt.cpp` / `Opd2515VideoProbe.cpp` 发布 `AppleVideoToolboxParavirtualizationDriver` | **VideoToolbox 面向 iOS 模拟器/来宾 GPU 的半虚拟通道**（与 [FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) **T3** 同族），**≠** Linux 容器 VM，**≠** Docker。 |
| **Gunyah EL2 `ISV=1`** | `scripts/preflight_audit.py` Gate A 文案；`docs/BUILD_FROM_SOURCE.md` | **构建期二进制审计**（驱动与 hypervisor 感知 XNU 的 MMIO 约定），**不表示**运行时已开 EL2 宿主。 |
| **安装器注释中的 hypervisor** | 一加参考仓 `tools/installer-build` 仅在 **Linux 安装环境** cmdline 写明 `cpuidle.off=1` 以免「hypervisor 冻住 watchdog」（与平板 macOS 宿主干无关） | 不支撑 OPD2515 macOS 作 Docker 宿主。 |

### 3. SoC / 平台差异（**E1**）

- OPD2515 为 **高通 SM8845P（canoe）**，非 Apple T 系列；Apple 的 **Virtualization.framework 实现与 Qcom 平台无对应公开绑定**。本仓工程重心在 **裸金属 macOS 端口**（AGENTS.md 安全红线、板级 `Opd2515*` 包），**未列出** Hypervisor 分项。
- 与本项目已规划的 **iOS Simulator（T3/T8 + `vt-paravirt`）** 相比，Docker 链路需要的是 **完整 Linux VM + cgroup/virtio**，技术栈 **正交**；T3 成功 **不能** 推导 Docker 可行。

---

## 问题 b）社区是否已有虚拟化 / Docker 讨论或尝试

### OPPO 公开仓（`GuangYiDing/OPPO-Pad-Mini-macOS-Release`）

2026-12-24 GitHub Search API（`repo:...` 关键词）：

| 关键词 | `total_count` | 说明 |
|--------|-------------|------|
| `docker` | **0** | 无 issue/PR 标题或正文命中 |
| `virtualization` | **0** | |
| `UTM` | **0** | |
| `colima` | **0** | |
| `qemu` | **0** | |
| `hypervisor` | **1** | **#50**（机型适配建议，与 Docker/嵌套 VM **无关**） |

文档侧：[COMMUNITY-INTEL.md](./COMMUNITY-INTEL.md) **未收录** Docker/UTM 类条目；[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) 虚拟化语境为 **Xcode iOS Simulator + cryptexd**（T3），非容器。

### UniXNU（`GuangYiDing/UniXNU`）

同日主搜：`docker` / `virtualization` / `UTM` → **`total_count` 均为 0**（与 COMMUNITY-INTEL 中 #413/#428 等 **无交集**）。

### 一加参考仓（`yzddmr6/onepluspad-2pro-macos`）

`repo:... docker` → **21** 条（多为 **Design/build** 在 **Apple Silicon Mac 宿主机**上构建/打包 macOS 镜像，例如搜索结果中的 **#260**「在 Apple Silicon Mac 上组装并校验单容器 macOS 系统盘」）。

`virtual` / `vm` 相关标题示例（API 曾返回，后续单 issue 拉取遇 rate limit，**仅以搜索标题为 E1**）：

- **#548** — `vm: preserve transient shared-cache page faults`（来宾/VM 内存语义，**非**「平板跑 Docker」产品需求）
- 本仓 `rg vmcli|VZVirtualMachine|Virtualization` → **0**；一加仓亦 **0**（2026-12-24 本机 `rg`）

**结论（E1）**：三仓 **均无「OPD2515 / 一加平板 macOS 上跑 Docker Desktop」的闭合社区实践**；一加/docker 命中主要是 **Mac 侧构建流水线**，与 DEV-06「平板作宿主」不同。

---

## 问题 c）三档结论与最薄验证实验

### 档位 A — **当前即可行**（在 OPD2515 平板 macOS **作 Docker 宿主**）

**无（E1）**。本仓代码与社区检索 **不支持** 将此档标为可行；**未做**真机 `docker run` / `colima start`（**E0** 空缺）。

**旁路（不在 DEV-06 平板宿主范围）**：在 **Apple Silicon Mac** 上按 [BUILD_FROM_SOURCE.md](../BUILD_FROM_SOURCE.md) 编译/刷机——属正常开发机能力，**不依赖**平板嵌套虚拟化。

### 档位 B — **需前置工作后可再评估**（仍未承诺支持）

若坚持探索「平板 macOS 跑 Linux VM/容器」，下列为 **证据链推导的前置项**（均为 **E1 规划**，非已实现）：

1. **硬件 + 内核**：证明 SM8845P 上存在可工作的 **Apple Hypervisor 等价物**（或官方明确 unsupported）——需 UniXNU 上游或新子项目，**超出本仓 `board/opd2515` 现有补丁集**。
2. **与现有策略冲突评估**：默认 **`vmm-hide` 广泛伪装非 VMM** 是否必须与「真实 nested virt」共存；若 Docker 依赖真实 `hv_vmm_present`，需 **产品级决策**，非单行 boot-arg。
3. **资源与功耗**：16 GiB RAM 下 GPU/Metal 已吃紧（OPPO #85 类问题）；Linux VM + Docker 与 **PWR/GPU 线** 资源竞争，需 RCA 门禁后方可设目标。
4. **区分 T3**：iOS Simulator 路线（cryptexd + T8 磁盘 + `vt-paravirt`）**不替代** Docker；可并行立项但 **不得混验收**。

完成以上后，才值得做档位 C 实验的「加强版」。

### 档位 C — **基座缺失，暂不可行**（**本调研主结论，E1**）

| 依据 | 等级 |
|------|------|
| 本仓 **无** Hypervisor/Virtualization 宿主实现；仅有 **`vmm-hide` + `vt-paravirt`（模拟器 GPU）** | E2 |
| OPPO / UniXNU issue **零** Docker/UTM；一加 docker 命中为 **Mac 构建** | E1 |
| PHASE2-PLAN DEV-06 定为 **P3 仅调研**；矩阵 **无** Docker 行 | E2 |

**推荐指挥标签**：**P3 搁置**，除非产品明确升 P 并分配 B + UniXNU 上游。

---

### 最薄验证实验（建议派 C / 真机租约，**只读、可回滚**）

在 **单次 GBL `fastboot boot` 会话**内（遵守 AGENTS.md，不写盘）：

```bash
# 1) 全局与进程视角（vmm-hide 可能使部分进程读到 0）
sysctl kern.hv_vmm_present
# 对比：从 Terminal vs 若可抽样 bluetoothd 类进程上下文（可选）

# 2) 框架是否存在（仅说明镜像携带，不证明可用）
ls -d /System/Library/Frameworks/Hypervisor.framework \
       /System/Library/Frameworks/Virtualization.framework 2>/dev/null

# 3) 最小 Hypervisor API 探测（若无现成二进制，可用极简 hv_vm_create 探针，需签名/本地编译）
#    预期在 OPD2515：创建失败或缺失 entitlement — 记录 errno / 崩溃栈即可，勿重复盲试。

# 4) Docker 栈（仅当你方明确要求消耗 E3 带宽时）
#    colima start / docker run hello-world → 记录首条失败日志一行（通常 VZ/hv 不可用）
```

**不推荐**在无硬件加速条件下长时间跑 QEMU 全系统模拟作为「Docker 替代」——本仓 **无** 文档化维护路径，且与 DEV-06 P3 范围无关（**E1**）。

**与 iOS Simulator 的最薄实验区分**：优先复用 Phase 1 **V3/T3**（`cryptexd` + `simctl`），**不要**用 Simulator 通过代替 Docker 可行性结论。

---

## 复现命令（审计）

```bash
# 本仓
rg -i 'hypervisor|hv_vm|Virtualization|vmm-hide|hv_vmm|vt-paravirt' board/opd2515 docs scripts tests
rg -l 'FramePacing' .   # 对照：无 Docker 相关

# GitHub（无 token，易 rate limit）
curl -sS "https://api.github.com/search/issues?q=repo:GuangYiDing/OPPO-Pad-Mini-macOS-Release+docker"
curl -sS "https://api.github.com/search/issues?q=repo:GuangYiDing/UniXNU+virtualization"
curl -sS "https://api.github.com/search/issues?q=repo:yzddmr6/onepluspad-2pro-macos+docker"
```

---

*文档版本：工人 A，2026-12-24。关联产物：[ONEPLUS-PORT-CANDIDATES.md](./ONEPLUS-PORT-CANDIDATES.md)（3C，同批提交）。*