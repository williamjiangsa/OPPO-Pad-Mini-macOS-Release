# SEC-02 · AppleKeyStore / SecureToken / SEP 能力上报路径调研

> 阶段 2 · 安全线任务 **SEC-02**（`docs/porting/PHASE2-PLAN.md:119`）的调研产出。
> **性质：纯调研分析，本次不改任何代码、不改任何配置。**
> 承接任务：SEC-03（修复方案）、SEC-04（《账户安全边界》定稿与用户文档）。

> ## ⚠️ 本文已被 SEC-03 部分更正，请连同 [`SEC-03-PASSWD-RCA.md`](SEC-03-PASSWD-RCA.md) 一起阅读
>
> SEC-03 取回了本文 §2.1 列为「最大盲区」的上游源码（`UniXNU/AppleKeyStoreState`），据此**更正了本文三处结论**。正文相应位置已就地加上 `🔄 SEC-03 更正` 标记，摘要如下：
>
> | 本文原结论 | SEC-03 的更正 | 位置 |
> |---|---|---|
> | **F12**：本仓无 `AppleFDEKeyStore` / `AppleCredentialManager` 等价物 | ⚠️ grep 无误但**推论错误**：这两个 **Apple 原厂 kext 已被 prelink 进内核集合**（UniXNU OS profile `roots`）；被显式排除的是 `AppleSEPManager` / `IOSlaveProcessor` | §3.2 F12、§4.2 H3 |
> | **H3**（`AppleFDEKeyStore` 缺失导致 #97） | ❌ **证伪**。#97 的真实缺口是 **AKS selector 84（`aks_fv_owners_exist`）在本地 pin 中根本不存在** | §4.2 |
> | **问题②**：P-256 失败点未知（E0） | ✅ **已定论（F）**：上游 selector 43 **显式拒绝非对称密钥**（`kt != 0` → `0xe00002c7`）且 macOS 默认整体关闭 → **不是缺口，是上游刻意不支持** | §4.1、§4.4 P1 |
>
> 此外 SEC-03 补充了 §2.2 的编号考据：`UniXNU` 是一个 **GitHub 组织**，`AppleKeyStoreState` 等是其下的独立仓库；代码注释中的 "`UniXNU/AppleKeyStoreState#4`" 指该独立仓库的 PR #4。「UniXNU #413」极可能是跨仓编号误记。

| 项 | 值 |
|---|---|
| 调研人 | 工人 B（攻坚流） |
| 日期 | 2026-12-24 |
| 代码基线 | 分支 `sh/orch/orch_my13vh8p_9vc3o9/B`，`main` @ `31a1710` |
| 对照真机 | 本机 Apple Silicon（`xnu-13432.1.9 RELEASE_ARM64_T6000`，macOS `27.0.1` / `26A434`）——用于「真 SEP 平台长什么样」的基准取样 |
| 目标平台 | OPD2515 / SM8845P，macOS `27.3` (`26C5035r`)，XNU 在 EL1、Gunyah 在 EL2 |

---

## 零、红线与写作纪律（本文件全局约束）

1. **绝不建议伪造安全能力。** 本文列出的所有候选修复方向，凡是"让上层以为有硬件保护"的做法，一律标注为 **禁止**，并给出"如实降级上报"的替代方向。
2. **诊断 ≠ 修复。** 本文只产出"失败点假设 + 判别实验"，不产出"已修复"的任何结论。
3. **无真机证据不得标完整实现。** 本文所有结论的等级见下表，其中**没有任何一条达到 E3**。
4. 社区 issue 编号一律**先核实再引用**（核实结果见 §2.2）。

### 0.1 证据等级（沿用 `.agents/skills/opd2515-rca/SKILL.md:23-26` 的 E0–E3 门禁）

| 等级 | 原始定义 | 在本文中的含义 |
|---|---|---|
| **F（事实）** | （非 RCA 等级）| 可由 `file:line` 直接核验的静态事实，不构成根因主张 |
| **E0 — Hypothesis** | 由症状或**读代码**推测，未测量 | 本文绝大多数"失败点假设"的等级 |
| **E1 — Correlation** | 两个指标/观测在同一窗口内同向变动 | 社区日志中的错误常量与仓库里的常量定义精确对上 |
| **E2 — Accounting Closure** | 互斥分项 ≥80% + 精确 `file:line` 符号化 | **本文无一条达到** |
| **E3 — Causal Intervention** | 同前置条件单变量 A/B | **本文无一条达到** |

> 重要提醒：按 RCA 门禁的字面定义，**"读代码得出的结论"属于 E0**。因此本文严格区分两类陈述：
> - **F（事实）**：代码/配置里确实写了什么，带 `file:line`，可独立复核；
> - **E0/E1（论断）**：由这些事实推导出的因果主张。
>
> `AGENTS.md:67` 明确规定：**未达 E2/E3 的猜测严禁作为根因改码**。本文的全部"失败点假设"因此只能作为 SEC-03 的**实验设计输入**，不能直接拿去改代码。

---

## 一、执行摘要（结论先行）

1. **本设备没有任何安全协处理器可用，这一点维护者早已公开承认**（issue #73 答复，E1）：`Keychain & SEP: Software-backed (AppleKeyStoreState + SoftwareAES); no hardware per-user SEP keybag`。本次调研的价值**不是"发现没有 SEP"**，而是**精确定位"没有 SEP"这件事在哪几个点被上层误读成了"有 SEP"**。
2. **确认了 4 条"能力被错误上报为可用"的具体路径**（§3.3），其中两条已经造成用户可见的功能失败：
   - **C1 · `AppleKeyStore` 类名占位**：`KeyStoreProbe.cpp:102-108` 主动注册一个**类名就叫 `AppleKeyStore`** 的纯软件 IOService。凡是以"`AppleKeyStore` 在不在"作为 SEP 探测手段的上层代码，一律得到"在"。
   - **C2 · `acm_fastsim=1`（Apple Credential Manager 快速模拟）**：`board.toml:208`。这是 **issue #114 的直接病因链起点**——`coreautha` 带着 ACM 数据去问 `opendirectoryd`，`opendirectoryd` 据此认定"必须用 SEP 凭据"，于是**拒绝回退到 ShadowHash**，报 `ODErrorCredentialsMethodNotSupported (5100)`。**管理员密码框 100% 验证失败**。
   - **C3 · `vmm-hide` 选择性隐藏虚拟化标志**：`KeyStoreProbe.cpp:24-31` 让 `akd`/`fairplayd`/`apsd`/`identityservicesd` 等**恰恰是凭据相关**的守护进程读到 `kern.hv_vmm_present = 0`，而内核 `/defaults/vmm-present` 实际是 `1`（`board.toml:346`）。
   - **C4 · `F_SETPROTECTIONCLASS` 静默成功**：`0026-upstream-native-non-cprotect-compat.patch` 让非 `MNT_CPROTECT` 卷上的"设置文件保护等级"**返回 0（成功）而实际不生效**。
3. **问题②（P-256 生成失败）的前提无法证实**：所谓 `UniXNU issue #413` **不存在**（HTTP 404），UniXNU 仓库中**搜不到任何** SEP / P-256 / SecureEnclave 相关 issue（§2.2）。真实存在、且症状同族的是本仓 **#97**（改密码 → 创建首个 SEP 凭据失败，`AKS Code: e00002c7`）与 **#114**。本文据此把问题② 重构为"**AKS 选择器缺口导致的凭据类操作失败**"来分析，并明确标注哪些部分仍是对未证实前提的推演。
   **🔄 SEC-03 已把问题② 结清（F）**：P-256 之所以不可用，不是"选择器缺口"，而是上游 `aks_ref_key_*`（selector 43）**显式拒绝非对称密钥**且在 macOS 上默认关闭——**这是刻意的诚实设计，不是缺陷**。本文 §4.4 P1 已就地更正。
4. **`#97` 的错误码与仓库常量精确对上（E1，本文最高等级证据）**：`#97` 日志里的 `AKS Code: e00002c7`，与 `tests/keystore_config_host_test.cpp:20` 中传给 AKS 适配层的 `unsupported = 0xe00002c7`（即 `kIOReturnUnsupported`）**是同一个常量**。这把"未实现的 AKS 选择器返回 `kAksUnsupported`"从猜测提升为"错误码来源高度一致"。
5. **问题③结论：QSEE/TrustZone 与 SEP 的真实兼容面 ≈ 0**（§5）。本移植**已经在用** TrustZone——但只用了 `QCOM_SCM_SVC_PIL`(0x02) 的 PAS 外设认证（`QcomScm.h:10-15`），那是"给固件做签名校验并放行"，与"替苹果 Security 框架保管用户密钥"是完全不同的 API 族。叠加 **XNU 只是 Gunyah 的 EL1 客户机**（`board.toml:7`）这一事实，QSEE Keymaster/Gatekeeper 路线不具备工程可行性。
6. **《本设备账户安全边界》初稿见 §6。** 一句话版本：**这台设备上没有任何"硬件保管的用户密钥"。所有账户与锁屏保护都是软件实现，其安全性上限等于"攻击者能否读到这块盘"。**

---

## 二、调研边界与资料可得性

### 2.1 本次能看到什么、看不到什么

| 资料 | 状态 | 影响 |
|---|---|---|
| 本仓 `board/opd2515/**`、`tools/tablet/OPDUnlock/**`、`tests/keystore_*` | ✅ 完整 | 构成本文全部 **F（事实）** |
| `work/UniXNU`（`board.toml:352` 声明的上游源码树） | ❌ **不存在**（`work/` 下只有 `installer-initramfs`/`installer-rootfs`/`installer-src`） | **`drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` 的 selector dispatch 全文读不到**。这是本次调研最大的盲区，直接导致问题② 只能停在 E0 |
| `drivers/SoftwareAES/NativeAES.cpp`、`kits/VerifiedRoot/**` | ❌ 同上（在 `work/UniXNU` 内） | 软件 AES 的密钥来源细节无法逐行核验 |
| 本机真 Apple Silicon 的 IORegistry / kext 清单 / 设备树 | ✅ 可取样 | 提供"真 SEP 平台基准"对照（§3.1） |
| 目标设备真机日志 / `log stream` | ❌ 本次未接触真机 | **因此本文没有任何 E2/E3** |

> **给指挥部的动作项（不在我的可改文件范围内）**：若要把问题② 推到 E2，必须先在构建机上 `git clone` 出 `work/UniXNU` 并把 `drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` 的 selector 表贴进本文 §4.1。
>
> **🔄 SEC-03 已完成此动作项。** 源码位于 `/Users/mac/Project/UniXNU`（工人 C 克隆，**不在本仓内**）。
> 注意：`drivers/AppleKeyStoreState` 是**独立仓库的子模块**，`git clone` 不带 `--recursive` 时目录为空，需 `git submodule update --init drivers/AppleKeyStoreState`。
> 📌 **另一个本仓缺陷（SEC-03 新发现）**：`pins/` 下**只封存了 Apple 侧版本，完全没有封存任何 UniXNU 侧 commit**，`board.toml:352` 仅写了相对路径。这意味着同一份本仓代码在不同机器上可能编出不同的 AKS 行为。建议阶段 0 的 S0-1 补一个 `pins/unixnu.lock.toml`。

### 2.2 社区 issue 核实结果（阶段 0 纪律：先核实再引用）

| 任务书引用 | 核实结果 | 等级 |
|---|---|---|
| `UniXNU #413`（"SE 可用但 P-256 生成失败，Codex/ChatGPT 远程授权失败"） | ❌ **不存在**。`github.com/GuangYiDing/UniXNU/issues/413` 返回 **HTTP 404**；同仓 `pull/1` 可正常访问（证明仓库公开、不是权限问题）；在该仓内搜索 `SEP OR P-256 OR SecureEnclave` → **No results**。<br>**🔄 SEC-03 补充考据**：`UniXNU` 同时是一个 **GitHub 组织**，`AppleKeyStoreState`、`SoftwareAES`、`GopFramebuffer`、`ArmCpu` 等都是其下的**独立仓库**（见 `UniXNU/.gitmodules`）。代码注释里的 "`UniXNU/AppleKeyStoreState#4`"、"`AppleKeyStoreState#4 (22556aee)`" 指的是**该独立仓库的 PR #4**。→「UniXNU #413」**极可能是跨仓编号误记**。建议 S0-3 按"组织内全部仓库"重新检索，而不是只查 `GuangYiDing/UniXNU` 一个仓。 | F |
| `UniXNU #428` | ❌ 未能证实（同仓无相关 issue） | F |
| `OPPO #97`（本地密码修改失败） | ✅ **真实存在且 Open**。标题：`[Bug] v0.5.2 修改本地登录密码时创建首个 SEP 凭据失败，AKS 返回 0xe00002c7` | F |
| `OPPO #85`（GPU 内存） | ✅ 真实存在且 Open（供 GPU 线交叉确认） | F |
| `OPPO #114`（**本次新发现，任务书未列**） | ✅ 真实存在且 Open：`系统设置→隐私与安全「仍要打开」授权弹窗验证管理员密码始终失败（ODErrorCredentialsMethodNotSupported / 5100）` | F |
| `OPPO #73`（**本次新发现**，已 Closed） | ✅ 真实存在：`[Feature/Question] Security update path and security mechanism status`，**维护者已给出逐项安全机制状态表**，是本文 §6 最权威的外部对照 | F |

> **结论**：问题②"P-256 密钥生成失败 / Codex 远程授权失败"这个**具体症状**在两个仓库里都找不到对应报告。
> **建议**：SEC-02 的症状基线改挂 **#97 + #114**；"Codex/ChatGPT 远程授权失败"若确有其事，请提供第一手日志（`log show --predicate 'subsystem == "com.apple.securityd"'`），否则它应被降级为"报告人个人观察（E0）"而不是本线的立项依据。
> 本文 §4 同时给出"**若** P-256 SEP keygen 确实失败"的候选路径，便于症状一旦被证实即可直接进入实验。

### 2.3 Issue #73 维护者答复（最权威的外部基线，E1）

| 机制 | 维护者原文 |
|---|---|
| Secure Boot / CTRR | "Not supported (unlocked bootloader + custom kernel/EFI chain)." |
| SIP | "Partially active (`VerifiedRoot` RO system windows `wr=0`, Sandbox `rootless.conf` enforced), but not backed by hardware Secure Boot." |
| AMFI | "Relaxed (`cs-lazy=1`, `vmm-present=1`, plus minimal `DarwinBoot` `text_fixups`)." |
| FileVault | "Not supported (`SHNGDATA` is an unencrypted APFS volume)." |
| Keychain & SEP | "Software-backed (`AppleKeyStoreState` + `SoftwareAES`); **no hardware per-user SEP keybag**." |

这份答复与本文 §3/§6 的独立代码取证**完全一致**，互为佐证。本文的增量价值在于：把"software-backed"这个笼统说法**拆到具体的 4 个误报点和 6 条候选失败路径**。

---

## 三、问题① — SEP 可用性在哪里、如何被上报给上层

### 3.1 基准：真 SEP 平台的上报面（本机取样，F）

在本机（真 Apple Silicon，macOS 27.0.1）观测到的 SEP 能力上报面：

| 层 | 观测 | 取样方式 |
|---|---|---|
| **设备树** | `sep@96400000`，`compatible = "iop-sep,ascwrap-v4"`，`role = "SEP"`，**`sepfw-loaded = 1`** | `ioreg -p IODeviceTree` |
| **IOKit 服务** | `AppleSEPManager`=1、`AppleKeyStore`=1、**`AppleKeyStoreUserClient`=116**、`AppleFDEKeyStore`=1、`AppleCredentialManager`=1、`AppleCredentialManagerUserClient`=6 | `ioreg -l` 的 `IOKitDiagnostics.Classes` |
| **kext** | `AppleSEPManager.kext`、`AppleSEPKeyStore.kext`、`AppleKeyStore.kext`、`AppleFDEKeyStore.kext`、`AppleCredentialManager.kext`、`SEPHibernation.kext`、`ExclaveSEPManagerProxy.kext` | `ls /System/Library/Extensions` |
| **认证栈** | `LocalAuthentication.framework/Support/ModulePlugins/**ModuleACM.bundle**`（ACM = Apple Credential Manager 模块）+ `MechanismPlugins/{MechPasscode,MechTouchId,MechWatch,MechPushButton}.bundle` | `ls` |
| **Security 框架** | 导出 `_kSecAttrTokenIDSecureEnclave`、`_kSecAttrSecureEnclaveKeyBlob`、`_kSecAttrKeyTypeSecureEnclaveAttestation` 等 | `dyld_info -exports Security` |

> 取样目的：确定"上层到底靠什么判断有没有 SEP"。结论是**不存在单一开关**——设备树节点、IOKit 类、kext、ACM 模块四路并行，任何一路给出肯定答复都会让一部分上层代码走 SEP 路径。这正是"局部占位 → 全局误报"的结构性原因。

### 3.2 OPD2515 的实际上报链路（F，带 `file:line`）

```
            ┌─────────────────────────────────────────────────────────────┐
            │  DarwinBoot / ADT payload                                   │
            │  · chip_id = "6050"（Mac17,11 / K114cAP）  board.toml:269   │
            │  · 无 sep 节点、无 sepfw-loaded                             │
            │  · /defaults/vmm-present = 1               board.toml:346   │
            │    注释原文：「No Apple PMGR / SEP on SM8845P」             │
            └───────────────┬─────────────────────────────────────────────┘
                            │ boot-args: aks=1, offline-key-events=1
                            │            (board.toml:226-227)
                            │            acm_fastsim=1  (board.toml:208)
                            ▼
            ┌─────────────────────────────────────────────────────────────┐
            │  内核：native_keystore_probe()   KeyStoreProbe.cpp:90-135    │
            │  · 若 OSMetaClass 里**没有**名为 "AppleKeyStore" 的类       │
            │    → preModLoad + 静态构造 + postModLoad，**手工注册一个**  │
            │      类名就叫 AppleKeyStore 的 IOService   :102-133          │
            │  · 设备身份 = /chosen/unique-chip-id 原文   :63-78           │
            │  · 锁定状态 = boot-arg `aks-sls`，默认 0，**常量**  :53-61   │
            └───────────────┬─────────────────────────────────────────────┘
                            │
                            ▼
            ┌─────────────────────────────────────────────────────────────┐
            │  内核：SoftwareAES / NativeAES                              │
            │  · 注册 IOAESAccelerator「so AppleImage4 finishes matching」│
            │    SoftwareAesProbe.cpp:3                                   │
            │  · 纯软件 AES，过 NIST KAT 后发布        SoftwareAesProbe:34 │
            └───────────────┬─────────────────────────────────────────────┘
                            │
                            ▼
    ┌───────────────────────────────────────────────────────────────────────┐
    │  用户态消费者                                                          │
    │  · 锁屏/登录：aks_get_configuration(device_keybag = -3)，32 KiB OOL    │
    │      → 固定返回 DER {cf=1, gp=0}  Opd2515KeyStoreConfig.h:33-37        │
    │      （来源注释：tests/keystore_config_host_test.cpp:16「26C5035r      │
    │        Lock Screen」）                                                 │
    │  · dasd / 照片 iCloud 同步：selector 17/35 的 per-user 句柄分类        │
    │      Opd2515KeyStoreState.h:12-22（CHANGELOG.md:105 记录此修复）       │
    │  · coreauthd / coreautha：ACM 模块（acm_fastsim=1 的消费侧）           │
    │  · opendirectoryd：SEP 凭据 / ownership state 查询 ← #97 失败点        │
    └───────────────────────────────────────────────────────────────────────┘
```

**关键事实清单（F）**

| # | 事实 | 位置 |
|---|---|---|
| F1 | 内核会**主动注册**一个类名为 `AppleKeyStore` 的纯软件 IOService；其注册前提仅是"这个类名当前不存在" | `board/opd2515/package/KeyStoreProbe.cpp:102-133` |
| F2 | 该 IOService 的文件头自述：**"Software-only device state and key wrapping keyed from `/chosen/unique-chip-id`"** | `board/opd2515/package/KeyStoreProbe.cpp:3` |
| F3 | 设备身份直接取设备树 `/chosen/unique-chip-id` 的原始字节，只校验"非全零 + 长度 8..capacity" | `board/opd2515/package/KeyStoreProbe.cpp:63-78` |
| F4 | AKS 锁定状态由 boot-arg `aks-sls`（0..7）一次性决定并缓存，**与用户是否真的解锁无关** | `board/opd2515/package/KeyStoreProbe.cpp:53-61` |
| F5 | `aks_get_configuration`（selector 31）是**本仓自己加的 backport**，只接受 `handle == -3`，其余一律返回 `errors.unsupported` | `board/opd2515/package/Opd2515KeyStoreConfig.h:30`；注入点 `board/opd2515/scripts/build-opd2515-drivers.py:2027-2034` |
| F6 | `errors.unsupported` 在宿主测试里被实例化为 **`0xe00002c7`** | `tests/keystore_config_host_test.cpp:19-20` |
| F7 | 构建脚本用 `require()` 断言上游 dispatch 中 `case kSelDeviceState` / `kSelExtendedDeviceState` / `kSelWrapKey` 各只出现一次、且**原本不存在 `case 31`** | `board/opd2515/scripts/build-opd2515-drivers.py:2020-2026` |
| F8 | 设备树**没有** `sep` 节点；`vmm-present = 1` 的注释原文就是"No Apple PMGR / SEP on SM8845P" | `board/opd2515/board.toml:345-346` |
| F9 | `PE_builtin_boot_args` 对 `akd, fairplayd, fairplaydeviceidentityd, apsd, identityservicesd, imagent, sharingd, rapportd, bluetoothd…` 隐藏 VMM 标志 | `board/opd2515/package/KeyStoreProbe.cpp:24-31` |
| F10 | `vmm-hide` 的匹配逻辑被扩到 1024 字节并支持 `+`→空格 转义 | `board/opd2515/patches/xnu/0041-opd2515-vmm-hide-1024-and-space-escape.patch` |
| F11 | `acm_fastsim=1` 在 `kernel_args` 中；**全仓除这一行外无任何其他引用/文档** | `board/opd2515/board.toml:208`（grep 全仓仅此一处） |
| F12 | ~~本仓**完全没有** `AppleFDEKeyStore` / `AppleSEPKeyStore` / `AppleCredentialManager` 的任何等价物（全仓 grep 零命中）~~ **🔄 SEC-03 更正**：grep 结果无误，但推论错误。这三者是 Apple 原厂 kext，由 UniXNU 的 OS profile 决定是否 prelink——实际 `AppleCredentialManager` 与 `AppleFDEKeyStore` **均已 prelink**（`AppleEffaceableStorage` 亦然）；`AppleSEPManager` / `IOSlaveProcessor` 被 `!` 显式排除；`AppleSEPKeyStore` 不在 roots，故须由 shim 提供 `AppleKeyStore`。详见 `SEC-03-PASSWD-RCA.md` §8.3 | `UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml:63`（该 profile 的 `kernelcache_sha256` 与本仓 `pins/apple.lock.toml` 一致） |
| F13 | 本仓**完全没有** FileVault / `newfs_apfs -E` / 卷加密相关代码或文档（全仓 grep 零命中） | — |
| F14 | XNU 运行在 Gunyah EL2 之下的 EL1 客户机；所有 MMIO 被 EL2 陷入，驱动必须保证 ISV=1 | `board/opd2515/board.toml:7`；`board/opd2515/scripts/driver_obj_audit.py:62-74` |

### 3.3 「能力被错误上报为可用」的 4 个确认点

#### C1 · `AppleKeyStore` 类名占位 —— 结构性误报的总开关

**事实**：F1/F2。**论断（E0）**：任何以"`AppleKeyStore` 类/服务存在"作为 SEP 探测手段的上层代码，在本设备上都会得到肯定答复，而其背后既无 SEP、也无硬件密钥。

> **🔄 SEC-03 补强（本条已提到 F）**：真机取样证明这不只是"可能被误读"，而是**定义层面的等同**——真 Apple Silicon 上 `AppleKeyStore` 服务的发布者就是 SEP 钥匙库本身：
> ```
> +-o AppleKeyStore  <class AppleKeyStore, ...>
>     "IOClass"              = "AppleKeyStore"
>     "CFBundleIdentifier"   = "com.apple.driver.AppleSEPKeyStore"   ← 发布者即 SEP 钥匙库
>     "IOUserClientClass"    = "AppleKeyStoreUserClient"
> ```
> 且其 user client 由 `keybagd` / `UserEventAgent` / `powerd` / `bluetoothd` 等持有（共 116 个实例）。
> → **在真 macOS 上，"名为 `AppleKeyStore` 的服务" ≡ `AppleSEPKeyStore`。** 本移植注册同名类，所有 `libaks` 客户端便透明地连上软件 shim。这就是误报的结构性机制，**也是为什么单改属性或加标志都修不了它**。

需要说明的是——**这个设计本身是有正当理由的**：没有 `AppleKeyStore`，`securityd`/`dasd`/`loginwindow` 会在更早的地方硬失败，系统根本进不了桌面。它属于"为了能开机而必须存在的兼容层"，不是恶意伪造。**问题不在于它存在，而在于它没有任何"我不是真 SEP"的带内信号**：上层无法区分"AKS 在、但只实现了 4 个 selector"和"AKS 在、功能完整"。

> **禁止方向**：为了让 `#97` 过去而**继续补齐 selector 让 `ownership state` 返回"已拥有"**。那是在无硬件根的前提下伪造 ownership 断言，会让系统进一步相信存在它并不具备的保护。
> **可行方向（SEC-03 候选）**：让未实现的凭据类 selector **稳定返回 `kIOReturnUnsupported`（现状即如此）**，同时在**用户态**提供一条如实的降级路径（见 §4.3 D3）。

#### C2 · `acm_fastsim=1` —— 已造成 100% 可复现的认证失败（#114）

**事实**：F11 + 本机对照（真机存在 `AppleCredentialManager.kext` 与 `ModuleACM.bundle`）。

**#114 报告的日志链（E1，用户第一手日志）**：
```
user is NOT a SEP credential user / is a ShadowHash user
ACM data was provided, only a SEP credential can be used
no auth methods available
Authentication failed: ODErrorCredentialsMethodNotSupported   (5100)
```

**论断（E0→E1）**：`acm_fastsim=1` 让 ACM 侧**成功**（这是"快速模拟"的本意），于是 `coreautha` 在向 `opendirectoryd` 发起校验时**附带了 ACM 数据**；`opendirectoryd` 看到 ACM 数据就认定"这必须走 SEP 凭据"，从而**主动拒绝**回退到用户实际持有的 ShadowHash 认证权威。结果是：**密码本身是对的，但根本没有一条可用的认证方法**。

- 等级说明：错误消息三句话构成一条自洽因果链，且与 F11 的开关名（`acm_**fastsim**`，"快速模拟"）语义吻合 → **E1**。
- 之所以**不是 E2**：`acm_fastsim` 的消费代码在 `work/UniXNU`（不可得），无法做 `file:line` 符号化；也未做 `acm_fastsim=0` 的 A/B。
- **这是本次调研里性价比最高的一条**：`acm_fastsim` 是一个**布尔 boot-arg**，§4.3 的 D1 实验只需改一个字符就能把它推到 E3。

> **注意**：`acm_fastsim=0` 可能反过来破坏别的东西（它当初被打开必有原因，很可能是为了让 `coreauthd` 不卡死）。因此 D1 必须是"单变量 A/B + 全量回归"，不是"直接关掉"。

#### C3 · `vmm-hide` 对凭据守护进程选择性说谎

**事实**：F8/F9/F10。内核 `/defaults/vmm-present = 1`（给 AMFI/WindowServer 看），而 `akd`/`fairplayd`/`apsd`/`identityservicesd` 等读到的 `kern.hv_vmm_present` 是 `0`。

**论断（E0）**：这组进程恰好是 Apple ID、设备身份、FairPlay/Anisette、推送与 iMessage 的凭据栈。让它们相信"运行在裸机"，会使任何"VM 环境下降级/拒绝"的分支失效，从而把问题推到更深、更难诊断的位置（例如远端服务端的设备证明失败，而本地看不到任何"我是 VM"的线索）。

**与"Codex/ChatGPT 远程授权失败"的关系（E0，纯推演）**：如果那类失败确实存在，`vmm-hide` + `chip_id=6050` + `model=Mac17,11` 共同构成的"我是一台真 Mac17,11"画像，正是最可能的上游触发点——设备声称自己是具备 SEP 的 Mac17,11，于是远端/本地的设备绑定流程去要一把 SEP 密钥，而本地给不出。**此条必须等 §4.3 D2 取到真实日志才能升级，当前严禁作为改码依据。**

#### C4 · `F_SETPROTECTIONCLASS` 静默成功

**事实（F）**：`board/opd2515/patches/xnu/0026-upstream-native-non-cprotect-compat.patch` 的补丁说明原文：
- `F_GETPROTECTIONCLASS: fall back to PROTECTION_CLASS_D when the mount has no MNT_CPROTECT`
- `F_SETPROTECTIONCLASS: **return 0** when VNOP_SETATTR rejects with EINVAL/ENOTSUP on a non-MNT_CPROTECT mount`
- 同时还 strip 掉 `open_dprotected_np` 创建路径上的 `va_dataprotect_class`

同一补丁的首句还顺带坐实了 F13：**"Unencrypted APFS Data volumes do not enable MNT_CPROTECT"** —— 这是"Data 卷未加密"在内核补丁里的书面确认。

**分级论断**：
- `F_GETPROTECTIONCLASS → PROTECTION_CLASS_D`：**诚实**。Class D 就是"无保护/始终可访问"，如实反映了现状。✅
- `F_SETPROTECTIONCLASS → 0`：**误报（E0）**。调用方请求"把这个文件设为 Class A/B/C（需解锁才可读）"，内核回答"成功"，而实际什么都没做。任何按返回值判断的应用都会认为自己的数据受保护。
- 该补丁的动机是真实的兼容性需求（SplashBoard 快照为 0 字节），**不是为了伪造**；但副作用确实落在"误报"一类。

> **可行方向（SEC-03/04 候选）**：行为保持不变（改成返回错误会退回 0 字节快照的 bug），但**必须写进 §6 的边界文档**：本设备上文件级 Data Protection 不生效，`F_SETPROTECTIONCLASS` 的成功返回值无意义。这是"如实披露"而非"伪造"。

---

## 四、问题② — P-256 / SEP 凭据生成失败的失败点假设

### 4.0 症状重定义

任务书给的症状（"SE 可用但 P-256 keygen 失败"）**源自一个不存在的 issue**（§2.2）。本节因此分两层写：

- **4.1–4.2：已证实症状**（#97 改密码 / #114 管理员验证）的候选失败点 —— 这是本节的主体；
- **4.4：假定症状**（P-256 SEP keygen）的候选失败点 —— 明确标注为"前提未证实"。

### 4.1 已实现的 AKS 选择器面（F，含盲区标注）

从构建脚本的 `require()` 断言（F7）与两个宿主测试可以反推出**本移植实际覆盖的 AKS 语义**：

| 选择器 | 状态 | 证据 |
|---|---|---|
| `kSelDeviceState` | 上游已实现 | `build-opd2515-drivers.py:2023-2026` |
| `kSelExtendedDeviceState` | 上游已实现；本仓 backport 了 macOS 系统钥匙串句柄 `-6` 的分类 | 同上 + `Opd2515KeyStoreState.h:16-21` + `tests/keystore_state_host_test.cpp` |
| `kSelWrapKey` | 上游已实现（纯软件包裹，密钥源自 `unique-chip-id`） | `build-opd2515-drivers.py:2020`；`KeyStoreProbe.cpp:3` |
| `31`（`aks_get_configuration`） | **本仓新增**，仅接受 `handle == -3`，返回固定 DER `{cf=1, gp=0}` | `Opd2515KeyStoreConfig.h:30-37` |
| 其余全部选择器（**含凭据/ownership/密钥生成族**） | **未知 → 默认 unsupported** | ⚠️ **盲区**：dispatch 全文在不可得的 `work/UniXNU` 中 |

> **这张表是本文最重要的盲区声明**：我**不能**断言"keygen selector 不存在"，只能说"在可见的证据里，只有上面 4 项被明确处理过，而 `#97` 收到的正是 unsupported 错误码"。
>
> **🔄 SEC-03 更正：此盲区已解除。** 源码取自 `github.com/UniXNU/AppleKeyStoreState`（独立仓库，经 `git submodule update --init` 取回）。
> 本地 pin `309cf58` 的**完整**已实现集为：`0,4,5,7,9,10,11,12,13,14,17,23,26,27,35,40,55,101,102,160` +（本仓注入的）`31`；
> **其余一律 `default: break;` → `kAksUnsupported = 0xe00002c7`**（`NativeKeyStoreEvents.cpp:236,280,38`）。
> 其中 **`case 84`（`aks_fv_owners_exist`，#97 需要的 ownership 查询）确实不存在**。完整清单与上游 `origin/main` 的 18 个提交差异见 `SEC-03-PASSWD-RCA.md` §2.1–§2.2。

### 4.2 候选失败路径（#97 / #114 方向）

| ID | 候选路径 | 预测可观测特征 | 等级 | 理由 |
|---|---|---|---|---|
| **H1** | **AKS 凭据/ownership 选择器缺口**：`opendirectoryd` 在"添加系统首个 SEP 凭据"前查询 ownership state → 命中未实现选择器 → 返回 `kAksUnsupported`（`0xe00002c7`） | `Unable to determine ownership state on device: AKS Code: e00002c7` | **E1** | #97 日志里的常量与 `tests/keystore_config_host_test.cpp:20` 的 `unsupported = 0xe00002c7` **逐位相同**；且 `0xe00002c7 == kIOReturnUnsupported`。两个独立观测同向吻合 → 够 E1，**不够 E2**（缺 `file:line` 符号化） |
| **H2** | **ACM 模拟压制 ShadowHash 回退**（即 C2） | `ACM data was provided, only a SEP credential can be used` + `5100` | **E1** | 见 §3.3 C2。**H1 与 H2 很可能是同一根因的两个出口**：都是"上层因为看到 SEP 迹象而选择了 SEP 专用路径" |
| **H3** | ~~**`AppleFDEKeyStore` 完全缺失**~~ | — | ❌ **已证伪（SEC-03 §8.3）** | 该 kext **已 prelink**，在场；缺的是它背后的 SEP。#97 的真实缺口是 **AKS selector 84 在本地 pin 中不存在**（见 `SEC-03-PASSWD-RCA.md` §3.1 链 A） |
| **H4** | **Data 卷无 APFS 加密 → 无 crypto-user → 无 SecureToken 持有者**（F13 + 补丁 0026 首句 + #73 "SHNGDATA is an unencrypted APFS volume"） | `sysadminctl -secureTokenStatus` → `DISABLED`；`diskutil apfs listCryptoUsers` → 空 | **E0** | 事实扎实（F 级），但"因此导致改密码失败"这一步是推演。**注意**：macOS 上无 SecureToken 的用户**本应**仍可改密码，所以 H4 单独不足以解释 #97，它更像是 H1 的**前置条件** |
| **H5** | **OPDUnlock 金库与账户密码不同步**：金库里存的是**旧密码密文**（`OPDUnlockCore.h:719-748`），改密码成功后金库失效 | 改密码**成功**但之后 PIN 解锁失败 | **E0** | 这是**改密码成功之后**的次生问题，**不解释 #97 的"改密码失败"**。列在此处是为了提醒 SEC-03：修好 #97 之后会立刻暴露这一条 |
| **H6** | **AuthorizationDB 被改动导致权限拒绝** | `system.preferences.accounts` 被篡改 | **已排除（F）** | 实测 grep：OPDUnlock 只写 `system.login.console` 与 `system.login.screensaver` 两个 right（`OPDUnlockSystem.h:351,494,514-519`；`restore_authdb.sh:129-130`），**完全没有碰**密码修改相关的 right |

**倾向性判断（E0，需 §4.3 验证）**：H1 与 H2 是同一结构性根因的两个表现——**上层被"SEP 可用"的局部信号诱导，选择了 SEP 专用代码路径，而该路径在本平台上完全没有后端**。H3/H4 是使这条路径必然失败的底层条件。H5 是修复后的下一个坑。

### 4.3 判别实验设计（交 SEC-03 / 阶段 1 真机批执行）

> 全部为**只读或单变量可回滚**操作；按成本从低到高排列。每条都标注了"能把哪条假设推到哪一级"。

| ID | 实验 | 产出 | 可达等级 |
|---|---|---|---|
| **D0** | 取回 `work/UniXNU`，把 `drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` 的完整 selector dispatch 贴进 §4.1 | 消除本文最大盲区；直接判定 keygen/ownership selector 是否存在 | 把 H1 的"缺口"部分提到 **F** |
| **D1** | **`acm_fastsim=1` → `0` 单变量 A/B**（改 `board.toml:208`，其余一切不变），复现 #114 的"仍要打开"密码框 | 若 5100 消失 → C2/H2 成立；同时记录 `coreauthd` 是否因此卡死/回归 | **E3**（本文唯一一条能单步到 E3 的实验） |
| **D2** | 真机只读取证：<br>`log show --predicate 'subsystem=="com.apple.opendirectoryd" OR subsystem=="com.apple.securityd" OR subsystem=="com.apple.LocalAuthentication"' --last 30m`<br>+ `ioreg -c AppleKeyStore -l`、`ioreg -p IODeviceTree -n sep`<br>+ `sysadminctl -secureTokenStatus <user>`、`diskutil apfs listCryptoUsers <data>` | 一次性坐实 H3/H4 的前置条件，并抓到 #97 的完整调用链 | H3/H4 → **E1**，H1 → 具备 **E2** 所需的符号化素材 |
| **D3** | **如实降级验证**：在 `acm_fastsim=0`（或等价条件）下，确认 ShadowHash 路径能否完成 `security authorizationdb` 系的管理员验证 | 验证"如实上报 → 上层自行回退"这条**不伪造**的修复方向是否可行 | **E3** |
| **D4** | **仅当 P-256 症状被第一手日志证实后**才做：最小复现程序调用 `SecKeyCreateRandomKey` + `kSecAttrTokenIDSecureEnclave`，对照 `CryptoKit.SecureEnclave.isAvailable` 的返回值，抓 `securityd` 日志 | 判定"isAvailable 报 true 但 keygen 失败"是否属实 | 把 §4.4 从 E0 提到 **E1** |

### 4.4 假定症状（P-256 SEP keygen）的候选路径 —— 前提未证实

> ⚠️ 以下全部建立在"该症状真实存在"这一**未证实前提**上，**一律 E0，严禁作为改码依据**。按可能性排序：

| ID | 候选 | 可能性 | 说明 |
|---|---|---|---|
| **P1** | 与 H1 同源：`SecKeyCreateRandomKey(kSecAttrTokenIDSecureEnclave)` → `securityd` → `aks_ref_key_create` 类选择器 → 未实现 → `kIOReturnUnsupported` → `errSecUnimplemented` | ~~高~~ → **🔄 SEC-03 已定论（F），且结论反转** | 上游 **selector 43（`aks_ref_key_*`）已实现**，但 ① **显式拒绝非对称密钥**（`kt != 0` → `0xe00002c7`，只支持 8 个**对称** ref-key 操作），② 在 macOS 上**默认整体关闭**（`refKeyEnabled()` → `false`，boot-arg `aks-refkey`）。→ **P-256 不是"未实现"，是上游"刻意不支持"**，因此 **SEC 线不得通过打开 `aks-refkey` 来"修复"它**（那等于用软件密钥冒充 SEP 密钥，违反 §7.2 红线 2） |
| **P2** | `CryptoKit.SecureEnclave.isAvailable` 在 Apple Silicon 上**恒为 true**（不做实际探测），因此"系统认为可用"是**预期行为而非 bug**；真正的 bug 只在 keygen 侧 | 高 | 若 D4 证实，则"系统误以为可用"这个说法应被修正为"CryptoKit 在 arm64 Mac 上不做运行时探测" |
| **P3** | 密钥**生成**成功但**证明/attestation** 失败（`kSecAttrKeyTypeSecureEnclaveAttestation` 需要 SEP 出厂证书链，本平台绝无可能具备） | 中 | 若远程授权要求设备证明，这条**无论如何都无法修复**，只能如实上报不支持 |
| **P4** | 熵源/corecrypto 路径问题（`CONFIG_XNU_SOURCE_CORECRYPTO14=y`、`CONFIG_XNU_CRYPTO_BOOTSTRAP="source"`，见 `configs/opd2515_macos_defconfig:10,16`） | **低** | 反证：`SecRandomCopyBytes` 在 OPDUnlock 里是正常工作的（`OPDUnlockSystem.h:58-60`，且有宿主测试覆盖），说明 CSPRNG 本身没坏 |
| **P5** | ARMv8 Crypto 扩展上报不全导致 corecrypto 走错分支（`0017-opd2515-arm-crypto-isar0.patch` 要求 AES+PMULL+SHA1+SHA256 **四项全有**才置 `kHasARMv8Crypto`） | **很低** | ① `docs/FEATURES_SHOWCASE.md:68` 记录四项实测均为 1；② P-256 是椭圆曲线运算，ARMv8 Crypto 扩展里**本就没有** ECC 指令，走的是通用代码路径。列出仅为排除 |

---

## 五、问题③ — 高通 QSEE/TrustZone 与苹果 SEP 的真实兼容面评估

### 5.1 结论

**真实兼容面 ≈ 0。** 不是"工作量大"，而是"架构上不对位"。建议 **SEC 线不投入任何 QSEE 适配工时**。

### 5.2 分层评估

| 维度 | Apple SEP | 高通 QSEE / TrustZone | 兼容性 |
|---|---|---|---|
| **物理形态** | 独立协处理器（本机取样：`sep@96400000`，`compatible = "iop-sep,ascwrap-v4"`，有自己的固件 `sepfw-loaded=1`、自己的 ROM/UID 熔丝） | 同一批 ARM 核的 EL3/S-EL1 安全世界，**没有独立处理器** | ❌ 根本不同 |
| **通信通道** | ASC mailbox + 端点协议（`AppleSEPEndpoint`/`AppleSEPCommand`/`AppleSEPSharedMemoryChannel`，本机可见） | `smc #0`，SMCCC 函数号编码（`QcomScm.h:22-25`） | ❌ 完全不同 |
| **密钥 API 族** | AKS selector（`aks_get_configuration`、device/extended device state、wrap key、ownership…） | KeyMaster/KeyMint TA、Gatekeeper TA、ICE 内联加密密钥槽 | ❌ 语义与生命周期模型都不同 |
| **本移植实际已用的 TZ 能力** | — | **只有** `QCOM_SCM_SVC_PIL`(0x02) 的 PAS 族：`PAS_INIT_IMAGE`(1)、`PAS_MEM_SETUP`(2)、`PAS_AUTH_AND_RESET`(5)、`PAS_SHUTDOWN`(6)、`PAS_IS_SUPPORTED`(7)（`QcomScm.h:10-15`；调用点 `Opd2515VideoProbe.cpp:546-609`、`Opd2515Rproc.cpp:721-742`） | 这是**固件镜像认证**，不是用户密钥保管 |
| **执行上下文** | XNU 直接拥有硬件 | **XNU 只是 Gunyah EL2 之下的 EL1 客户机**（`board.toml:7`；MMIO 全部被 EL2 陷入，`driver_obj_audit.py:62-74` 专门审计 ISV=1） | ❌ **决定性障碍**：即便写出 KeyMaster 客户端，SMC 是否放行由 Gunyah 决定，而 Gunyah 策略由 OEM 固件固化 |
| **信任根** | SEP UID 熔丝，软件永不可读 | QFPROM 熔丝，**仅 S-EL1 可读**；对 EL1 客户机不可见 | ❌ 拿不到 |

### 5.3 几个必须说清的要点

1. **"已经在用 TrustZone"不等于"能用 TrustZone 保管密钥"。** PAS 是"把一个签名固件镜像交给安全世界校验并启动"，调用者不接触任何密钥材料。把它当作"TZ 已打通"的论据是错误类比。
2. **QSEE 的密钥服务是给 Android Keystore 用的，语义绑定在 Android 的用户/应用模型上**（`uid`、`auth token`、`Gatekeeper` 的 HMAC 密码验证）。即便技术上能调通，它**产不出** macOS `securityd` 需要的那种 keybag/class-key 结构。
3. **UFS 内联加密引擎（ICE）**：本移植的 UFS 驱动中**未发现**任何 ICE/内联加密相关代码（全仓 grep 零命中），且 UFS 当前是 `wr=0` 只读 + RAM Data 卷/持久 Data 的组合。ICE 的密钥槽由 TZ 管理，同样不对 EL1 客户机开放。
4. **唯一有理论价值的交集**：若某天需要"设备唯一、软件不可读的根密钥"，QFPROM 是这块硬件上**唯一**的候选物理载体——但访问它需要 OEM 签名的 TA + Gunyah 放行，这属于**需要 OPPO 配合**的范畴，不是移植项目能自主完成的。**建议作为长期备注记录，不排期。**

---

## 六、《本设备账户安全边界》初稿

> 面向对象：最终用户 + 评估是否能在本设备上处理敏感数据的人。
> 写作原则：**宁可把保护说弱，也绝不把保护说强。** 与 issue #73 维护者答复逐条对齐。

### 6.1 一句话

**这台设备上没有任何"由硬件保管、软件读不到"的用户密钥。** 所有账户与锁屏保护都是运行在普通内核/用户态里的软件实现；它们能挡住"顺手拿起平板乱点"的人，**挡不住**"能把这块存储读出来"的人。

### 6.2 ✅ 有真实硬件保护的部分

| 项 | 硬件事实 | 保护的到底是什么 | 等级 |
|---|---|---|---|
| ARMv8 Crypto 指令（AES / PMULL / SHA1 / SHA256） | Oryon 核原生指令，`ID_AA64ISAR0_EL1` 实测四项全为 1（`docs/FEATURES_SHOWCASE.md:68`；上报逻辑 `0017-opd2515-arm-crypto-isar0.patch`） | **只是"算得快"**，不提供任何密钥保管或隔离。⚠️ 常见误解：硬件 AES 指令 ≠ 硬件密钥保护 | F |
| TrustZone 外设固件认证（PAS） | `QcomScm.h:10-15`，实际用于 VPU/远程处理器加载 | 保护的是**固件镜像完整性**，与用户账户完全无关 | F |
| QFPROM 熔丝 | 物理存在 | **本系统无法访问**（见 §5.2）。列出仅为说明"硬件上有，但我们用不到" | F |

### 6.3 🟡 软件模拟 / 软件实现的部分（有效，但强度取决于"盘是否被读走"）

| 项 | 实现 | 真实强度 | 等级 |
|---|---|---|---|
| **钥匙串 / AppleKeyStore** | 纯软件 IOService；设备身份与密钥包裹取自 `/chosen/unique-chip-id`（`KeyStoreProbe.cpp:3,63-78`）；软件 AES（`SoftwareAesProbe.cpp`） | ⚠️ **包裹密钥源自一个可公开读取的设备标识，不是秘密。** 任何能读到设备树/存储的人都能重建它。钥匙串在**本机运行中**是正常的，但**离线不具备保密性** | F + E0 |
| **AKS 锁定状态** | boot-arg `aks-sls` 的**常量**，默认 0（`KeyStoreProbe.cpp:53-61`） | ⚠️ **不随用户真实锁屏/解锁变化。** 依赖 `kSecAttrAccessibleWhenUnlocked` 语义的保护在本设备上**不成立** | F |
| **PIN / 手势锁屏（OPDUnlock）** | PBKDF2-HMAC-SHA256 **150,000 轮** + AES-256-GCM，金库 `0600 root:wheel`（`OPDUnlockCore.h:37,719-748`；`OPDUnlockSystem.h:33`） | 实现是**规范的**（CSPRNG 盐/IV、GCM 认证、安全擦除）。但：**金库里存的是账户明文密码的密文**，而 **PIN 只有 4–8 位**（`OPDUnlockCore.h:695`）。一旦 `vault.json` 被拷走，4 位 PIN 的 10⁴ 空间在 150k 轮 PBKDF2 下仍可在**可接受时间内**离线穷举 → **账户密码泄露** | F + E0 |
| **IOPlatformUUID「硬件绑定」** | `makeVaultAad()`（`OPDUnlockCore.h:712-717`） | ⚠️ **术语澄清**：UUID 只进 **AAD**（附加认证数据），**不进密钥派生**。它能防止密文被张冠李戴地解到别的用户/机器名下，**不增加任何一比特的破解难度**——而且 UUID 本身可从设备树公开读取。原注释 `OPDUnlockSystem.h:4` 的 "hardware binding" 措辞**容易被误读为硬件保护**，建议 SEC-04 改写 | F |
| **防暴力破解锁定** | 5 次→30 s，8 次→300 s，10 次→强制回退原生密码（`OPDUnlockCore.h:49-53`），抗时钟回拨 | 对**在设备上手动试**有效；对**离线穷举完全无效**（锁定状态只是一个 root 拥有的 JSON 文件） | F |
| **SIP** | `VerifiedRoot` 只读系统窗口 `wr=0` + `rootless.conf`（#73 维护者答复） | 部分生效，但**没有硬件 Secure Boot 兜底** | E1 |
| **VerifiedRoot 系统卷完整性** | RSA-3072 owner anchor，三份策略（OS/SystemOS/App）共用同一 395 字节锚（`build-opd2515-drivers.py:2759-2795`） | **密码学上是真的**，能挡住离线篡改系统镜像。但信任锚在**自己构建的内核镜像**里，而引导链是**已解锁的 bootloader + 自定义 EFI**——**能改 ESP 的人就能换掉锚** | F + E0 |
| **冷启动自动登录** | `autologin=1`（`board.toml:262`）+ `/etc/kcpassword`（`OPDUnlockSystem.h:38`，`OPDUnlockCore.h:1084` 的 11 字节循环 XOR） | 🔴 **`/etc/kcpassword` 本质等同明文**（XOR 混淆，公开算法）。只要启用自动登录，**账户密码就以可逆形式存在盘上** | F |

### 6.4 ❌ 完全不可用的部分（请勿依赖）

| 项 | 状态 | 依据 |
|---|---|---|
| **Secure Enclave（硬件）** | 不存在。SM8845P 无 SEP；设备树无 `sep` 节点 | F8；#73："no hardware per-user SEP keybag" |
| **Touch ID / 生物识别** | 无硬件，无路径 | 真机需 `MechTouchId.bundle` + ACM + SEP，本设备三缺二 |
| **FileVault / 全盘加密** | **不支持**，`SHNGDATA` 是**未加密** APFS 卷 | F13；#73 原文；`0026-*.patch` 首句 |
| **SecureToken / 卷 Ownership** | 不可用；相关 AKS 查询返回 `kIOReturnUnsupported` | #97（E1）；F12（无 `AppleFDEKeyStore`） |
| **文件级 Data Protection（Class A/B/C）** | 不生效。`F_GETPROTECTIONCLASS` 如实返回 Class D；但 **`F_SETPROTECTIONCLASS` 会假装成功** | C4 |
| **Secure Boot / CTRR** | 不支持（解锁 bootloader + 自定义内核/EFI 链） | #73 原文；`board/opd2515/board.toml:297` `kernel-ctrr-to-be-enabled = 0` |
| **AMFI 完整强制** | 放宽（`cs-lazy=1`、`vmm-present=1`、`text_fixups`） | `board.toml:233-234,346`；#73 原文 |
| **激活锁 / 查找 / 设备级防盗** | 不可用——`mobileactivationd` 被内核 `deny-exec` 并被 `launchctl disable`（`KeyStoreProbe.cpp:31`；`tools/tablet/disable-mobileactivationd.sh`） | F |
| **Apple 官方安全更新** | 不走 Apple Software Update；依赖本项目双槽 OTA | #73 原文 |
| **远程证明 / App Attest / DeviceCheck** | 无 SEP 出厂证书链，**原理上不可能具备** | §4.4 P3（E0，但属于"不可能"而非"未实现"） |

### 6.5 给用户的实用建议（SEC-04 可直接转为用户文档）

1. **不要在本设备上存放你不愿意在"设备丢失=数据泄露"前提下承担的任何数据。** 盘未加密、bootloader 已解锁，物理接触即全量读取。
2. **强烈建议关闭冷启动自动登录**（`opd-unlock-ctl autologin off`，或 `board.toml` 去掉 `autologin=1`）。开着它等于把账户密码以可逆形式写在盘上。
3. **PIN 请用 8 位而不是 4 位**（`OPDUnlockCore.h:695` 支持 4–8），把离线穷举空间从 10⁴ 抬到 10⁸。
4. **本机钥匙串可以用来存"丢了也只是麻烦"的东西，不要存"丢了就出事"的东西**（主密码库、恢复码、代码签名私钥、生产环境凭据）。
5. **需要硬件保护的二步验证，请用外部安全密钥**（YubiKey 之类走 USB/NFC），不要依赖本机 SEP——它不存在。
6. **改本地密码目前会失败（#97）、"仍要打开"授权框目前会失败（#114）**。#114 的临时绕过是 `xattr -dr com.apple.quarantine <App>`（来自 issue），**但这会绕过 Gatekeeper 检查，请自行判断风险**。

---

## 七、交给 SEC-03 / SEC-04 的结论与禁止清单

### 7.1 建议的下一步顺序

1. **D0（取回 `work/UniXNU`）** —— 零风险、解除最大盲区，必须最先做。
2. **D2（真机只读取证）** —— 与阶段 1 真机批合并执行，一次拿全 #97/#114 的调用链。
3. **D1（`acm_fastsim` 单变量 A/B）** —— 本线唯一能一步到 E3 的实验；但**必须配全量回归**，因为这个开关当初被打开必有理由。
4. **D3（如实降级验证）** —— 验证"不伪造"的修复方向是否成立。
5. **D4** —— **仅在 P-256 症状拿到第一手日志后**才启动。

### 7.2 🔴 禁止清单（红线，SEC-03 必须原样继承）

1. **禁止**为了让 `#97` 通过而让 AKS 的 ownership/credential 选择器返回"已拥有 / 成功"。无硬件根时伪造 ownership 断言，会让系统在更多地方相信它并不具备的保护。
2. **禁止**实现"假的 SEP 密钥生成"（用软件 P-256 冒充 SEP 密钥）。若上层要 SEP 密钥，**正确答案是如实报不支持**，让它走软件回退或明确失败。
3. **禁止**扩大 `vmm-hide` 名单来"顺便修好"凭据类问题。每加一个进程名，就多一处"系统对自己的运行环境说谎"。
4. **禁止**在任何用户可见文案里把 §6.3 的软件实现描述为"硬件级/安全隔区级"保护。包括但不限于 README、FEATURES_SHOWCASE、应用内 UI。
5. **禁止**把 `F_SETPROTECTIONCLASS` 的"静默成功"当作已实现的 Data Protection 来宣传或记账。
6. 任何修复进入代码前，**必须**先达到 `AGENTS.md:67` 要求的 E2/E3，并通过独立 Skeptic 审查。本文**没有任何一条**满足该门槛。

### 7.3 建议追加到差距矩阵的条目（**不在我的可改文件范围，请指挥部派工**）

| 条目 | 建议状态档位 | 依据 |
|---|---|---|
| 本地密码修改（#97） | 未实现（已定位到错误码来源，根因未达 E2） | §4.2 H1 |
| 管理员授权弹窗（#114，**任务书遗漏项**） | 未实现（有 E1 因果链 + 一步可测的 A/B） | §3.3 C2 |
| 硬件 SEP / SecureToken / FileVault / Data Protection | 未实现（**且不计划实现** —— 无硬件基础） | §6.4 |
| 文件级保护等级上报诚实性 | 需修文档（行为不改，但必须披露） | §3.3 C4 |
| **P-256 / SEP 引用密钥**（🔄 SEC-03 新增） | **永久不支持**（上游刻意拒绝非对称 ref-key）——文案不得写"暂未实现" | §4.4 P1 |
| **`pins/` 未封存 UniXNU 侧 commit**（🔄 SEC-03 新增，归属阶段 0 S0-1） | 待办 | §2.1 |

---

## 附录 A · 证据台账

| 编号 | 论断 / 事实 | 位置 | 等级 |
|---|---|---|---|
| A01 | 内核主动注册类名为 `AppleKeyStore` 的软件 IOService | `board/opd2515/package/KeyStoreProbe.cpp:102-133` | F |
| A02 | 该服务自述为 software-only，密钥包裹源自 `/chosen/unique-chip-id` | `board/opd2515/package/KeyStoreProbe.cpp:3,63-78` | F |
| A03 | AKS 锁定状态为 boot-arg 常量 | `board/opd2515/package/KeyStoreProbe.cpp:53-61` | F |
| A04 | `vmm-hide` 对 `akd`/`fairplayd`/`apsd`/`identityservicesd` 等隐藏 VMM 标志 | `board/opd2515/package/KeyStoreProbe.cpp:24-31` | F |
| A05 | `/defaults/vmm-present = 1`，注释写明"No Apple PMGR / SEP on SM8845P" | `board/opd2515/board.toml:345-346` | F |
| A06 | `aks=1` / `offline-key-events=1` / `acm_fastsim=1` 三个 boot-arg | `board/opd2515/board.toml:226-227,208` | F |
| A07 | selector 31 为本仓 backport，仅接受 handle `-3`，否则 unsupported | `board/opd2515/package/Opd2515KeyStoreConfig.h:30-37` | F |
| A08 | `unsupported = 0xe00002c7` | `tests/keystore_config_host_test.cpp:19-20` | F |
| A09 | #97 日志 `AKS Code: e00002c7` 与 A08 逐位相同 | issue #97 + A08 | **E1** |
| A10 | #114 的 ACM → OD → 5100 因果链 | issue #114 | **E1** |
| A11 | 真机存在 `sep@96400000` / `AppleSEPManager` / `AppleFDEKeyStore` / `AppleCredentialManager` / `ModuleACM.bundle` | 本机 `ioreg` + `ls /System/Library/Extensions` + `ls .../ModulePlugins` | F |
| A12 | 本仓无 `AppleFDEKeyStore` / `AppleSEPKeyStore` / `AppleCredentialManager` 等价物 | 全仓 grep 零命中 | F |
| A13 | Data 卷为未加密 APFS；`F_SETPROTECTIONCLASS` 静默返回 0 | `board/opd2515/patches/xnu/0026-upstream-native-non-cprotect-compat.patch` | F |
| A14 | 仅用到 `QCOM_SCM_SVC_PIL`(0x02) 的 PAS 族 | `board/opd2515/package/qcom/QcomScm.h:10-15` | F |
| A15 | XNU 为 Gunyah EL2 之下的 EL1 客户机，MMIO 全陷入 | `board/opd2515/board.toml:7`；`board/opd2515/scripts/driver_obj_audit.py:62-74` | F |
| A16 | OPDUnlock：PBKDF2 150k + AES-256-GCM，PIN 4–8 位，金库 `0600 root:wheel` | `tools/tablet/OPDUnlock/OPDUnlockCore.h:37,695,719-748`；`OPDUnlockSystem.h:33` | F |
| A17 | `IOPlatformUUID` 仅作 AAD，不参与密钥派生 | `tools/tablet/OPDUnlock/OPDUnlockCore.h:712-717,731-735` | F |
| A18 | `/etc/kcpassword` 为 11 字节循环 XOR 混淆 | `tools/tablet/OPDUnlock/OPDUnlockCore.h:1084-1086` | F |
| A19 | OPDUnlock 只改 `system.login.console` / `system.login.screensaver` 两个 right | `tools/tablet/OPDUnlock/OPDUnlockSystem.h:351,494,514-519`；`restore_authdb.sh:129-130` | F |
| A20 | VerifiedRoot 使用 395 字节 owner RSA-3072 锚 | `board/opd2515/scripts/build-opd2515-drivers.py:2759-2795` | F |
| A21 | `mobileactivationd` 被内核 deny-exec 并 launchctl disable | `board/opd2515/package/KeyStoreProbe.cpp:31`；`tools/tablet/disable-mobileactivationd.sh` | F |
| A22 | `UniXNU #413` 不存在（404），UniXNU 仓内无 SEP/P-256 相关 issue | GitHub 核实（`UniXNU/pull/1` 可访问，证明非权限问题） | F |
| A23 | #73 维护者逐项安全状态答复 | issue #73 | **E1** |
| A24 | `work/UniXNU` 在本工作树与主检出中均不存在 | `board/opd2515/board.toml:352` 声明路径 vs. 实际 `work/` 内容 | F |

## 附录 B · 本次使用的只读取证命令（可复现）

```bash
# 真机 SEP 基准（在一台真 Apple Silicon Mac 上执行）
ioreg -p IODeviceTree -l -w 0 | grep -i -A20 'sep@'
ioreg -l -w 0 | grep -o -E '"(AppleKeyStore|AppleSEPManager|AppleFDEKeyStore|AppleCredentialManager)"=[0-9]+'
ls /System/Library/Extensions | grep -i -e sep -e keystore -e credential
ls /System/Library/Frameworks/LocalAuthentication.framework/Support/ModulePlugins
dyld_info -exports /System/Library/Frameworks/Security.framework/Security | grep -i enclave

# 本仓取证
grep -rn 'AppleKeyStore\|aks=1\|offline-key-events\|acm_fastsim\|vmm-present' board/opd2515/
grep -rn 'QCOM_SCM_SVC\|QCOM_SCM_PAS' board/opd2515/package/qcom/QcomScm.h
grep -rn 'FileVault\|AppleFDEKeyStore\|newfs_apfs' .        # 均为零命中
```
