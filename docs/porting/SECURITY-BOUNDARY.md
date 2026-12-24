# 本设备账户安全边界（OPPO Pad Mini · OPD2515 · macOS 27.3）

> 阶段 2 · 安全线任务 **SEC-04**（`docs/porting/PHASE2-PLAN.md:121`）的正式产出。
> 由 [`SEC-SEP-ANALYSIS.md`](SEC-SEP-ANALYSIS.md) §6 的初稿升格，**并已吸收 [`SEC-03-PASSWD-RCA.md`](SEC-03-PASSWD-RCA.md) 的全部 7 处更正（以更正后为准）**。
> 面向对象：最终用户（业主）+ 需要判断「能否在本设备上处理敏感数据」的人 + 后续接手安全线的工人。

---

## 〇、文档声明（请先读完这一节）

### 0.1 证据等级与本文的位置

本仓沿用 `.agents/skills/opd2515-rca/SKILL.md:23-26` 的 E0–E3 证据门禁。本文另加一级 **F** 表示「可由 `file:line` 直接核验的静态事实」：

| 记号 | 含义 |
|---|---|
| **F** | 代码/配置里确实这么写，带 `file:line`，任何人可独立复核 |
| **E0** | 由读代码推导出的因果或数量主张，**未经测量** |
| **E1** | 两个独立观测在同一窗口内吻合（例如社区日志里的错误常量与仓库里的常量定义逐位相同） |
| **E2 / E3** | 需要真机的会计闭合 / 单变量干预 |

> ⚠️ **本文全部结论均为主机静态分析，等级为 F / E0 / E1，没有任何一条达到 E2 或 E3。**
> 这意味着：本文可以**放心地用来判断「不要依赖什么」**（因为"不存在的东西"由代码缺席即可证明），但**不足以用来声称「某项保护已经生效到什么强度」**。所有"强度"类表述都标了等级，请连等级一起读。
> 依 `AGENTS.md:67`，未达 E2/E3 的结论**严禁作为根因直接改码**。待真机验证清单见 §五。

### 0.2 写作原则

1. **宁可把保护说弱，绝不把保护说强。**
2. **绝不伪造安全能力**（方案开篇"认知边界"第三条 + 本文 §六红线）。
3. 与 issue [#73](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/73) 维护者公开答复**逐条对齐**；凡本文与 #73 不一致处均已注明。

### 0.3 适用范围

| 项 | 值 |
|---|---|
| 设备 | OPPO Pad Mini `OPD2515`（SM8845P / Snapdragon 8 Gen 3 家族） |
| 系统 | macOS `27.3`（`26C5035r`），XNU 在 EL1、**Gunyah 在 EL2**（`board/opd2515/board.toml:7`） |
| 身份 | ADT 声明 `model = "Mac17,11"`、`chip_id = "6050"`（`board.toml:269`） |
| 引导 | **bootloader 已解锁** + 自定义 EFI/内核链 |
| 本文基线 | 分支 `sh/orch/orch_my13vh8p_9vc3o9/B` @ `a5d2a75` |
| 日期 | 2026-12-24 |

---

## 一、一句话结论

> **这台设备上没有任何"由硬件保管、软件读不到"的用户密钥。**
>
> 所有账户与锁屏保护都是运行在普通内核 / 用户态里的**软件实现**。它们能挡住"顺手拿起平板乱点"的人；**挡不住**"能把这块存储读出来"的人。

三条支撑事实（均为 F）：

1. **SM8845P 没有 Secure Enclave**，设备树里**没有 `sep` 节点**；`board.toml:345` 的注释原文就是 `No Apple PMGR / SEP on SM8845P`。
2. **Data 卷（`SHNGDATA`）未加密**——内核补丁 `0026-upstream-native-non-cprotect-compat.patch` 的首句自述：`Unencrypted APFS Data volumes do not enable MNT_CPROTECT`。
3. **钥匙串的包裹密钥派生自一个可公开读取的设备标识**（`/chosen/unique-chip-id`），而不是任何硬件秘密（`board/opd2515/package/KeyStoreProbe.cpp:3,63-78`）。

---

## 二、三张能力表

### 2.1 ✅ 有真实硬件保护的部分

> 这一张表很短，而且**没有一项在保护你的账户或数据**。列出来是为了杜绝"硬件 AES = 硬件密钥保护"这类误解。

| 项 | 硬件事实 | 它实际保护的是什么 | 等级 |
|---|---|---|---|
| **ARMv8 Crypto 指令**（AES / PMULL / SHA1 / SHA256） | Oryon 核原生指令，`ID_AA64ISAR0_EL1` 四项实测全为 1（`docs/FEATURES_SHOWCASE.md:68`；上报逻辑 `board/opd2515/patches/xnu/0017-opd2515-arm-crypto-isar0.patch`，boot-arg `arm-crypto` 默认 1，四项**全有**才置 `kHasARMv8Crypto`） | **只是"算得快"。** 不提供任何密钥保管、隔离或访问控制。⚠️ **硬件 AES 指令 ≠ 硬件密钥保护** | F |
| **TrustZone 外设固件认证（PAS）** | 内核确实在用：`QCOM_SCM_SVC_PIL`(0x02) 的 `PAS_INIT_IMAGE` / `PAS_MEM_SETUP` / `PAS_AUTH_AND_RESET` / `PAS_SHUTDOWN` / `PAS_IS_SUPPORTED`（`board/opd2515/package/qcom/QcomScm.h:10-15`；调用点 `Opd2515VideoProbe.cpp:546-609`、`Opd2515Rproc.cpp:721-742`） | **固件镜像的完整性**（VPU / 远程处理器加载），**与用户账户完全无关**。调用方不接触任何密钥材料 | F |
| **QFPROM 熔丝** | 物理存在，仅 S-EL1 可读 | **本系统访问不到。** XNU 只是 Gunyah EL2 之下的客户机，SMC 是否放行由 OEM 固化的 Gunyah 策略决定。列出仅为说明"硬件上有、我们用不到" | F |

> **"已经在用 TrustZone" ≠ "能用 TrustZone 保管密钥"。** PAS 是"把签名固件交给安全世界校验并启动"；QSEE 的 KeyMaster / Gatekeeper 属于完全不同的 API 族，且需要 OEM 签名的 TA + Gunyah 放行。详见 `SEC-SEP-ANALYSIS.md` §5。

### 2.2 🟡 软件模拟 / 软件实现的部分

> 这些**确实在工作**，而且实现得规范。但它们的强度上限全部等于一句话：**"攻击者能否读到这块盘"**。

| 项 | 实现（`file:line`） | 真实强度与注意事项 | 等级 |
|---|---|---|---|
| **钥匙串 / `AppleKeyStore`** | 内核主动注册一个**类名就叫 `AppleKeyStore`** 的纯软件 IOService（`board/opd2515/package/KeyStoreProbe.cpp:102-133`）；设备身份与密钥包裹取自 `/chosen/unique-chip-id`（`:3,63-78`）；软件 AES（`board/opd2515/package/SoftwareAesProbe.cpp`） | ⚠️ **包裹密钥派生自一个可公开读取的设备标识，不是秘密。** 能读到设备树或存储的人都能重建它。钥匙串在**本机运行中正常**，但**离线不具备保密性**。<br>📌 为什么上层会误以为有 SEP：真 Apple Silicon 上 `AppleKeyStore` 服务的发布者就是 `com.apple.driver.AppleSEPKeyStore`（本机 `ioreg -r -c AppleKeyStore -l` 实测），**"名为 AppleKeyStore 的服务"在真 macOS 上按定义就是 SEP 钥匙库** | F |
| **AKS 锁定状态** | boot-arg `aks-sls` 决定的**常量**，默认 0（`KeyStoreProbe.cpp:53-61`）；上游同时把 `aks_get_lock_state` 固定为 `kUnlockedSinceBoot = 4` | ⚠️ **不随你真实的锁屏 / 解锁变化。** 任何依赖 `kSecAttrAccessibleWhenUnlocked` 语义的保护在本设备上**不成立** | F |
| **PIN / 手势锁屏（OPDUnlock）** | PBKDF2-HMAC-SHA256 **150,000 轮** + AES-256-GCM；金库 `vault.json` 权限 `0600 root:wheel`（`tools/tablet/OPDUnlock/OPDUnlockCore.h:37,719-748`；`OPDUnlockSystem.h:33`） | 实现**规范**（CSPRNG 盐/IV、GCM 认证、安全擦除）。但两个前提叠起来很危险：**金库里存的是账户密码的密文**，而 **PIN 只有 4–8 位**（`OPDUnlockCore.h:695`）。一旦 `vault.json` 被拷走，4 位 PIN 的 10⁴ 空间即便过 150k 轮 PBKDF2 也能在可接受时间内离线穷举 → **账户密码泄露** | F + E0 |
| **IOPlatformUUID「硬件绑定」** | `makeVaultAad()`（`OPDUnlockCore.h:712-717`） | ⚠️ **术语澄清**：UUID 只进 **AAD**（附加认证数据），**不参与密钥派生**。它能防止密文被张冠李戴地解到别的用户/机器名下，**不增加任何一比特破解难度**；而且 UUID 可从设备树公开读取。`OPDUnlockSystem.h:4` 的 `IOPlatformUUID hardware binding AAD` 措辞**容易被误读为硬件保护**，建议改写（见 §七 移交清单 #9） | F |
| **防暴力破解锁定** | 5 次→30 s，8 次→300 s，10 次→强制回退原生密码（`OPDUnlockCore.h:49-53`），抗时钟回拨 | 对**在设备上手动试**有效；对**离线穷举完全无效**（锁定状态只是一个 root 拥有的 JSON 文件）。⚠️ 与硬件 SEP 的指数退避不同：SEP 的退避由协处理器强制，拿走盘也绕不开 | F |
| **SIP** | `VerifiedRoot` 只读系统窗口 `wr=0` + Sandbox `rootless.conf` | #73 维护者原文："Partially active …, **but not backed by hardware Secure Boot**" | E1 |
| **VerifiedRoot 系统卷完整性** | RSA-3072 owner anchor，OS / SystemOS / App 三份策略共用同一 395 字节锚（`board/opd2515/scripts/build-opd2515-drivers.py:2759-2795`） | **密码学上是真的**，能挡住离线篡改系统镜像。但信任锚在**你自己构建的内核镜像**里，引导链又是**已解锁 bootloader + 自定义 EFI** —— **能改 ESP 的人就能换掉锚** | F + E0 |
| **冷启动自动登录** | `autologin=1`（`board.toml:262`）+ `/etc/kcpassword`（`OPDUnlockSystem.h:38`；解码逻辑 `OPDUnlockCore.h:1084-1086` 的 11 字节循环 XOR） | 🔴 **`/etc/kcpassword` 本质等同明文**（XOR 混淆，算法公开、Apple 自己的格式）。只要启用自动登录，**账户密码就以可逆形式躺在盘上** | F |
| **Apple Credential Manager（ACM）** | **Apple 原厂 kext 真实加载**（`UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml:63` 的 `roots` 含 `com.apple.driver.AppleCredentialManager`），配 boot-arg `acm_fastsim=1`（`board.toml:208`） | 上游 profile 注释原文：`boards pass acm_fastsim=1 to select Apple's built-in software command dispatcher and exclude AppleSEPManager/IOSlaveProcessor. **This does not provide SEP keys or hardware authentication.**` → **能创建凭据上下文，但背后没有 SEP**。这正是 #114 的病因起点（§四） | F |

> 📌 **SEC-03 §7 的硬性约束（文案纪律）**：若将来按 `SEC-03-PASSWD-RCA.md` §5 的 R2 升级 `AppleKeyStoreState` pin 并开启**软件 keybag**，系统会获得可用的口令校验与 keybag —— 届时文案**禁止**表述为"安全性提升"。正确表述是：**"补齐了 macOS 期待的接口，使密码修改等功能可用；保护强度不变，仍为软件实现。"**

### 2.3 ❌ 完全不可用的部分（请勿依赖）

| 项 | 状态 | 依据 | 等级 |
|---|---|---|---|
| **Secure Enclave（硬件）** | **不存在。** SM8845P 无 SEP；设备树无 `sep` 节点 | `board.toml:345-346` 注释原文 `No Apple PMGR / SEP on SM8845P`；#73："no hardware per-user SEP keybag"；对照真机设备树确有 `sep@96400000` / `role="SEP"` / `sepfw-loaded=1` | F |
| **Touch ID / 生物识别** | 无硬件、无路径 | 真机需 `MechTouchId.bundle` + ACM + SEP 三者；本设备只有 ACM（且为软件分发器） | F |
| **FileVault / 全盘加密** | **不支持**，`SHNGDATA` 是**未加密** APFS 卷 | #73 原文 "Not supported (`SHNGDATA` is an unencrypted APFS volume)"；`0026-*.patch` 首句；全仓无 FileVault / `newfs_apfs -E` 代码 | F |
| **SecureToken / 卷 Ownership** | 不可用。相关 AKS 查询返回 `kIOReturnUnsupported`(`0xe00002c7`) | **🔄 依据已按 SEC-03 更正**：原因**不是** `AppleFDEKeyStore` 缺席（该 kext **已 prelink**，见 §3.3），而是**本地 pin 的 AKS dispatch 里根本没有 `case 84`（`aks_fv_owners_exist`）** → 落入 `default: break;` → 返回 `kAksUnsupported`。详见 §四链 A 与 `SEC-03-PASSWD-RCA.md` §3.1 | F + E1 |
| **文件级 Data Protection（Class A/B/C）** | 不生效。`F_GETPROTECTIONCLASS` **如实**返回 `PROTECTION_CLASS_D`；但 **`F_SETPROTECTIONCLASS` 会假装成功（返回 0）** | `board/opd2515/patches/xnu/0026-upstream-native-non-cprotect-compat.patch` 补丁说明 | F |
| **Secure Boot / CTRR** | 不支持（解锁 bootloader + 自定义内核/EFI 链） | #73 原文；`board.toml:297` `kernel-ctrr-to-be-enabled = 0` | F |
| **AMFI 完整强制** | 放宽 | #73 原文 "Relaxed (`cs-lazy=1`, `vmm-present=1`, plus minimal `DarwinBoot` `text_fixups`)"；`board.toml:233-234,346` | F |
| **激活锁 / 查找 / 设备级防盗** | 不可用 | `mobileactivationd` 被内核 `deny-exec`（`KeyStoreProbe.cpp:31`）并被 `launchctl disable`（`tools/tablet/disable-mobileactivationd.sh`） | F |
| **Apple 官方安全更新** | 不走 Apple Software Update，依赖本项目双槽 OTA | #73 原文 | E1 |
| **P-256 / SEP 引用密钥（`kSecAttrTokenIDSecureEnclave`）** | **永久不支持** —— 不是"暂未实现" | **🔄 SEC-03 定论**：上游 selector 43（`aks_ref_key_*`）**已实现**，但 README 原文明确 `rejecting asymmetric kt != 0 with 0xe00002c7`，只支持 8 个**对称** ref-key 操作；且 `refKeyEnabled()` 在 macOS 上**默认 false**。详见 §3.4 | F |
| **远程证明 / App Attest / DeviceCheck** | **原理上不可能具备**（无 SEP 出厂证书链） | `SEC-SEP-ANALYSIS.md` §4.4 P3 | E0 |

---

## 三、已证伪 / 已更正的说法（避免后续工人重复踩坑）

> 本节是 SEC-04 的核心增量之一：**把"查过且不成立"的说法固定下来**，免得下一轮又当成待办。

### 3.1 ❌ `UniXNU #413` / `#428` 不存在

| 核实动作 | 结果 |
|---|---|
| `github.com/GuangYiDing/UniXNU/issues/413` | **HTTP 404** |
| 同仓 `pull/1` | 可正常访问 → **证明仓库公开、不是权限问题** |
| 该仓内搜索 `SEP OR P-256 OR SecureEnclave` | **No results** |
| `#428` | 同样未能证实 |

**🔄 SEC-03 补充考据（编号来源）**：`UniXNU` 同时是一个 **GitHub 组织**，`AppleKeyStoreState`、`SoftwareAES`、`GopFramebuffer`、`ArmCpu` 等都是其下的**独立仓库**（见 `UniXNU/.gitmodules`）。代码注释里的 `UniXNU/AppleKeyStoreState#4`、`AppleKeyStoreState#4 (22556aee)` 指的是**那个独立仓库的 PR #4**。
→ **「UniXNU #413」极可能是跨仓编号误记。**

**影响**：方案把 SEC-02 挂在 `UniXNU #413` 上（"直接影响 Codex 远程授权"）。该前提**无法证实**。真实存在且症状同族的是本仓 **#97** 与 **#114**（后者为 SEC-02 本轮新发现、方案原未列）。
**建议**：阶段 0 的 **S0-3** 把检索范围从单仓扩到"组织内全部仓库"再结案。
**已同步**：工人 A 已把该结论写进 `PHASE2-PLAN.md:119` 的 SEC-02 备注（"UniXNU **#413 经查不存在**…立项依据改为本仓 **#97** / **#114**"）与 `COMMUNITY-INTEL.md`，本文与之一致。

### 3.2 ❌ `KeyOperationsAvailable` **不是**误报载体

上游 shim 在 `start()` 里设置了名字极具迷惑性的两个属性（`UniXNU/drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp:307-308`）：

```cpp
if (!setProperty("NativeKeyStoreEvents", true) ||
    !setProperty("KeyOperationsAvailable", true)) { ... }
```

**实测为否**：
- 真机 IORegistry 中该属性**完全不存在**：`ioreg -l -w 0 | grep -c KeyOperationsAvailable` → **0**；
- UniXNU 全树与本仓全树**均无任何读取方**（只有这一处 `setProperty`）。

→ 它是 shim 的**自我声明，不被任何 Apple 代码消费**。
**真正的误报载体是类名本身**（§2.2 第一行的 📌）。记录在案，避免后续工人据名字误判。

### 3.3 ❌ 「H3：`AppleFDEKeyStore` 完全缺失」已证伪

SEC-02 曾把 #97 归因于 `AppleFDEKeyStore` 缺席（假设 H3），依据是"全仓 grep 零命中"。
**grep 结果无误，但推论错误**（SEC-03 §8.3）：这些是 **Apple 原厂 kext**，由 UniXNU 的 OS profile 决定是否 prelink，**不需要本仓实现**。实际状态（`UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml:63` 的 `roots`；该 profile 的 `kernelcache_sha256` 与本仓 `pins/apple.lock.toml` **一致**，故确实适用于 OPD2515）：

| kext | 状态 |
|---|---|
| `com.apple.driver.AppleCredentialManager` | ✅ **已 prelink**（配 `acm_fastsim=1` 走 Apple 内置软件命令分发器） |
| `com.apple.driver.AppleFDEKeyStore` | ✅ **已 prelink** |
| `com.apple.driver.AppleEffaceableStorage` | ✅ 已 prelink |
| `com.apple.driver.AppleSEPManager` | ❌ **显式排除**（`!` 前缀） |
| `com.apple.driver.IOSlaveProcessor` | ❌ **显式排除** |
| `com.apple.driver.AppleSEPKeyStore` | ❌ **不在 roots** → 故必须由 shim 提供 `AppleKeyStore` |

→ **缺的不是 kext，是它背后的 SEP。** #97 的真实缺口见 §四链 A。

### 3.4 ❌ 「P-256 是实现缺口」已证伪 —— 它是上游**刻意不支持**

上游 `UniXNU/AppleKeyStoreState` README（`origin/main`）关于 selector 43 的原文：

> Selector `43` (`0x2b`, `aks_ref_key_*`…) provides … key-class validation …, ACL evaluation (… **rejecting asymmetric `kt != 0` with `0xe00002c7`**), and all 8 **symmetric** ref-key operations …
> Selector `43` is enabled by default on iPadOS/iOS builds, **disabled by default on macOS builds**, and controllable via the `aks-refkey` boot-arg …

代码侧门控（`origin/main` 的 `NativeKeyStoreEvents.cpp:180-192`）：macOS 下 `refKeyEnabled()` 返回 `false`。注意 **selector 43 与该门控在本地 pin `309cf58` 中都还不存在** —— 当前落在 `default: break;` 返回同一个 `0xe00002c7`，所以「现在失败」和「升 pin 后仍然失败」是两个不同原因、同一个错误码。

**两层结论（均为 F）**：
1. 即便打开 `aks-refkey=1`，**P-256 这类非对称引用密钥仍会被显式拒绝**；
2. 这不是缺陷，是上游的**刻意诚实设计** —— 它只实现了对称 ref-key，因为对称 ref-key 可以用设备密钥如实包裹，而非对称 SEP 密钥**无法在没有 SEP 的情况下诚实提供**。

> ### 🔴 红线重申：禁止用 `aks-refkey` 伪造修复
>
> **禁止**通过打开 `aks-refkey=1`（或绕过 selector 43 的 `kt != 0` 拒绝分支）来让 `SecKeyCreateRandomKey(kSecAttrTokenIDSecureEnclave)` "成功"。
> 那等于**用软件密钥冒充硬件密钥**：上层会据此相信自己持有一把 SEP 保管的私钥，并在设备绑定、远程授权、密钥证明等场景上做出错误的安全假设。
> **正确做法是如实报不支持**，让调用方走软件回退或明确失败。
> **文案纪律**：写"永久不支持"，**不要**写"暂未实现"——后者会暗示将来会有。

### 3.5 ✅ 已解除：上游 AKS 源码盲区

SEC-02 把"读不到 `NativeKeyStoreEvents.cpp` 的 selector dispatch"列为最大盲区。SEC-03 已取回（`/Users/mac/Project/UniXNU/drivers/AppleKeyStoreState`，独立仓库子模块，需 `git submodule update --init`）。
本地 pin `309cf58` 的**完整**已实现选择器集：`0,4,5,7,9,10,11,12,13,14,17,23,26,27,35,40,55,101,102,160` +（本仓构建期注入的）`31`；**其余一律 `default: break;` → `kAksUnsupported = 0xe00002c7`**。

### 3.6 ⚠️ 新发现的债：`pins/` 未封存任何 UniXNU 侧 commit

本仓 `pins/` 只有 `apple.lock.toml`（封存 Apple 侧 IPSW / kernelcache / trustcache），`board.toml:352` 只写了相对路径 `../../work/UniXNU`。
→ **同一份本仓代码在不同机器上可能编出不同的 AKS 行为**，#97 的可复现性本身就不确定。
→ 归属阶段 0 **S0-1**（"封存七个上游 Fork 的依赖版本"），见 §七 移交清单 #7。

### 3.7 📌 可引用的"如实上报"范本

上游 selector `94`/`107`（`aks_se_support_in_rm` / `..._is_set`）的做法值得本项目引用为技术范本：**查询本身受支持（返回成功），但标志位如实为 0**。
这是"不伪造"原则的正面示例——**不是拒绝回答，也不是假装拥有，而是如实回答"没有"**。

---

## 四、#97 / #114 根因链摘要

> 完整链条、等级标注与修复方案候选见 **[`SEC-03-PASSWD-RCA.md`](SEC-03-PASSWD-RCA.md)**（§3 根因链、§5 方案 R1–R4、§6 真机验证清单）。本节只保留边界文档需要的结论。

### 4.1 链 A · #97 改本地登录密码失败（**E1**）

```
用户改密码（系统设置 或 passwd）—— 密码校验与策略检查都通过
        │
        ▼
opendirectoryd 判定需要「在本机添加第一条 SEP 凭据」
        │  日志: Adding first SEP credential on the system
        ▼
查询卷归属状态 (ownership state)
        │  对应 AKS selector 84 / sub-op 17 (aks_fv_owners_exist)
        ▼
本地 pin 309cf58 的 dispatch 里根本没有 case 84
        │  NativeKeyStoreEvents.cpp:236 (rc 初值) + :280 (default: break;)
        ▼
返回 kAksUnsupported = 0xe00002c7      ← :38 常量定义
        │  日志: Unable to determine ownership state on device: AKS Code: e00002c7
        ▼
ODRecordChangePassword failed with ODErrorCredentialsOperationFailed  → 整个改密回滚
```

**为什么这条链站得住（排除推理）**：上游对 per-user 句柄返回的是 `kAksNotFound = 0xe00002f0`。#97 的错误码是 `0xe00002c7`，**不是** `0xe00002f0` —— 这恰好排除了"per-user keybag NotFound 路径"，把范围锁死在"**选择器压根不存在**"。
**待闭合环节**：选择器号 84 的真机确认（§五 V-A1）。

### 4.2 链 B · #114 管理员授权弹窗验证失败（**E1**）

`acm_fastsim=1` 的语义由上游 OS profile 白纸黑字写明（§2.2 末行，F）：**选择 Apple 内置的软件命令分发器，并排除 `AppleSEPManager` / `IOSlaveProcessor`；"does not provide SEP keys or hardware authentication"。**

于是：

```
AppleCredentialManager（原厂 kext，已 prelink）+ acm_fastsim=1
        │  ACMContextCreate 成功 —— 上层得到一个「可用」的凭据上下文
        ▼
coreautha 向 opendirectoryd 提交校验请求时「附带 ACM 数据」
        │  日志: ACM data was provided, only a SEP credential can be used
        ▼
opendirectoryd 据此坚持走 SEP 凭据，拒绝回退到 ShadowHash
        │  日志: user is NOT a SEP credential user / is a ShadowHash user
        │  日志: no auth methods available
        ▼
ODErrorCredentialsMethodNotSupported (5100)   ← 密码正确也通不过
```

### 4.3 两链共同的上游：结构性误报

两个 bug 都**不是"某个函数写错了"**，而是**系统被诱导走上了一条本平台没有后端的代码路径**：

| 诱导信号 | 位置 |
|---|---|
| 一个**类名就叫 `AppleKeyStore`** 的软件服务（真 macOS 上该名字按定义即 SEP 钥匙库） | `KeyStoreProbe.cpp:102-133` |
| ACM 上下文可创建（原厂 kext + 软件分发器） | `board.toml:208` + profile `roots` |
| `vmm-hide` 对 `akd`/`fairplayd`/`apsd`/`identityservicesd` 等**凭据相关**守护进程隐藏虚拟化标志 | `KeyStoreProbe.cpp:24-31` |
| ADT 声明 `model = Mac17,11`、`chip_id = 6050` | `board.toml:269` + profile |

**因此修复的正确方向只有两个**：要么**把那条路径的后端如实补齐**（软件 keybag，并如实标注为软件），要么**让上层知道这条路径不存在从而走回退路径**。**绝不是**让路径"假装成功"。

---

## 五、待真机验证清单

> ⚠️ 本文无 E2/E3。下列项目**全部必须在真机完成**，在此之前严禁据本文改任何安全相关代码（`AGENTS.md:67`）。
> 与 [`PHASE1-RUNBOOK.md`](PHASE1-RUNBOOK.md) **§SEC · #97 改密复现 + #114 `acm_fastsim` 单字符实验** 互相引用；该节的 `SEC-97` / `SEC-114` / `D1 实验` / `只读 D2` 四行对应下表。

| ID | 验证项 | 方式 | 授权要求 | 可达等级 | 对应 RUNBOOK 行 |
|---|---|---|---|---|---|
| **V-A1** | 确认 #97 失败的**选择器号确实是 84** | 真机复现改密码 + `log show --predicate 'subsystem CONTAINS "opendirectory" OR subsystem CONTAINS "securityd"' --last 30m`；若信息不足，临时给 `native_aks_call_detail()` 一个强定义，把 `(selector, scalar_in0, rc)` 打到 `IOLog`（**这正是上游预留该弱符号的用途**） | 只读 / 只加日志 | 链 A → **E2** | `SEC-97` |
| **V-A2** | 升 pin 后构建是否在预判的 `require()` 处停下 | **宿主构建，无需真机**：`build-opd2515-drivers.py:2021-2022` 的 `require()` 应失败（`state_check` 在上游 main 中出现 **0** 次），`:2024-2026` 应仍通过 | 无 | → **F** | — |
| **V-A3** | 升 pin 后 `driver_obj_audit` 的两道门禁是否失败 | **宿主构建** + `scripts/preflight_audit.py`：预判「禁未定义弱导入」**必然失败**（上游 main 新增 3 个 `weak_import`，`309cf58` 为 0 个）、「单函数栈帧 ≤512 B」**很可能失败**（4 KiB keybag 缓冲） | 无 | → **F** | — |
| **V-A4** | 软件 keybag 在**持久 UFS Data**（`data-persist=2`）与 **RAM Data** 两种配置下的行为差异 | 真机双配置对照 | 需授权 | → **E3** | （建议新增） |
| **V-A6** | 不改任何代码的前提下，`dscl . -passwd` / `sysadminctl -resetPasswordFor` 能否绕过 SEP 凭据路径成功改密码 | 真机只读验证后再写入用户文档 | 低（会改密码，**须先备份 OPDUnlock 金库**） | 给用户一条立刻可用的绕过 | `只读 D2` 可扩充 |
| **V-B1** | **#114 单字符实验**：`board.toml:208` `acm_fastsim=1` → **`0`**（**单变量**） | 建议在 OTA **`next` 槽**做，`stable` 槽保持 `1`；复现「仍要打开」密码框 | 🔴 **须业主书面授权**（改 boot 链） | 链 B → **E3** | `D1 实验` |
| **V-B2** | `acm_fastsim=0` 下其它 GUI 授权场景（装 pkg、改系统设置、钥匙串提权）是否仍可用 | 真机回归 | 同上 | 决定 V-B1 能否转正 | （建议新增） |

### 5.1 执行纪律

1. **V-A2 / V-A3 零风险、无需真机，应最先做** —— 它们能在不碰设备的情况下把升 pin 的代价摸清。
2. **V-B1 的风险是高的**：`acm_fastsim=1` 当初被打开必有理由（上游 profile 说它是为了让 `coreauthd` 有可用的凭据上下文），关掉后 ACM 可能转而去找被排除的 `AppleSEPManager` → `coreauthd` 卡死。**必须准备串口与回滚**，并走 OTA `next` 槽。
3. **V-A4 与 V-B1 都改动登录/授权路径**，必须与阶段 1 的 `OPDUnlock` 回归一并安排，且**不得同时变更两个变量**。
4. **keybag fail-closed 风险**：上游双损坏返回 `0xe00002e2`，**可能把用户锁在系统外**。启用 keybag 前必须先把 `passcode-reset=1` 恢复路径写进 `docs/FAQ_AND_RECOVERY.md`（见 §七 移交清单 #8）。
5. **判定口径**（沿用 RUNBOOK）：复现失败记 **FAIL（症状确认）** 亦算阶段 2 输入；未获授权记 **BLOCKED**。**禁止为通过测试而伪造 SEP / SecureToken。**

---

## 六、给业主的使用建议

> 原 6 条，已按 SEC-03 的更正逐条校对；第 4 条按本单要求加强，第 5、6 条补充了更正后的事实。

1. **不要在本设备上存放"设备丢失 = 数据泄露"你无法承受的任何数据。**
   盘未加密、bootloader 已解锁，**物理接触即可全量读取**。

2. **强烈建议关闭冷启动自动登录。**
   `sudo opd-unlock-ctl autologin off`（或构建时从 `board.toml` 去掉 `autologin=1`）。开着它等于把账户密码以**可逆形式**写在盘上（`/etc/kcpassword` 是公开算法的 11 字节 XOR 混淆）。

3. **PIN 请用 8 位而不是 4 位。**
   `OPDUnlockCore.h:695` 支持 4–8 位。这把离线穷举空间从 **10⁴** 抬到 **10⁸** —— 在金库被拷走的前提下，这是唯一还能起作用的一道防线。

4. **🔴 在安全问题解决之前，本机不要存：敏感文件、主密码库、任何文件的唯一副本。**
   - **敏感文件**：财务、医疗、身份证件、未公开的商业资料；
   - **主密码库**：1Password / KeePass / Bitwarden 的本地库，以及它们的恢复码；
   - **唯一副本**：任何在别处没有备份的东西 —— 本机还同时缺少 Apple 官方安全更新通道与激活锁/查找，设备本身的可恢复性也弱于正规 Mac。
   
   本机钥匙串可以用来存"丢了只是麻烦"的东西（网站登录之类），**不要**存"丢了就出事"的东西（主密码、恢复码、代码签名私钥、生产环境凭据）。

5. **需要硬件保护的二步验证，请用外部安全密钥**（YubiKey 之类走 USB/NFC）。
   **不要**依赖本机的 Secure Enclave —— 它**不存在**；也不要指望 `kSecAttrTokenIDSecureEnclave` 的 P-256 密钥**将来**会可用（§3.4：上游刻意不支持）。

6. **两个已知会失败的操作，以及它们当前的状态：**
   | 操作 | 现状 | 临时绕过 |
   |---|---|---|
   | 系统设置 → 用户与群组 → 更改密码（#97） | **会失败**（`AKS 0xe00002c7`） | 命令行 `dscl` / `sysadminctl` 路径**可能**可用，但**尚未验证**（§五 V-A6）。在验证前不要依赖 |
   | 系统设置 → 隐私与安全 →「仍要打开」（#114） | **会失败**（`ODError 5100`） | `xattr -dr com.apple.quarantine <App路径>`。⚠️ **这绕过的是 Gatekeeper 检查本身，不是修复本 bug** —— 只对你自己确认来源可信的 App 使用 |

7. **一句给评估者的话**：如果你在评估"能否用这台设备处理合规数据"，答案是**不能**。缺少的不是某一项功能，而是**整条硬件信任链**（Secure Boot / CTRR / SEP / FileVault 四项全缺）。

---

## 七、红线清单（派发安全线任务时原样附带）

1. 🔴 **禁止**为了让 #97 通过而让 AKS 的 ownership / credential 选择器返回"已拥有 / 成功"。无硬件根时伪造 ownership 断言，会让系统在更多地方相信它并不具备的保护。
   → **允许**的做法：如实回答"不存在卷归属者"（`hasOwner = 0` + `kAksNotFound`，与上游 `darwin` 实现语义一致）。
2. 🔴 **禁止**实现"假的 SEP 密钥生成" —— 包括打开 `aks-refkey=1` 或绕过 selector 43 对 `kt != 0` 的拒绝（§3.4）。
3. 🔴 **禁止**把上游 `aks_change_secret`（selector 15）对 KEK-based 变更的 `kAksUnsupported` 拒绝改成成功。那个拒绝带着注释 `unsupported without hardware SEP`，**它是正确行为**。
4. 🔴 **禁止**扩大 `vmm-hide` 名单来"顺便修好"凭据类问题。每加一个进程名，就多一处"系统对自己的运行环境说谎"。
5. 🔴 **禁止**在任何用户可见文案里把 §2.2 的软件实现描述为"硬件级 / 安全隔区级"保护。包括但不限于 `README.md`、`FEATURES_SHOWCASE.md`、应用内 UI、发布说明。
6. 🔴 **禁止**把 `F_SETPROTECTIONCLASS` 的"静默成功"当作已实现的 Data Protection 来宣传或记账。
7. 🔴 **禁止**把"升 pin 后软件 keybag 可用"表述为"安全性提升"（§2.2 末的文案纪律）。
8. 🔴 **零静默**：任何能力探测 / 统计路径失败时必须留下可见输出。本线已经吃过一次亏（见 [`TELEMETRY-FIX-REPORT.md`](TELEMETRY-FIX-REPORT.md)：五行遥测无声消失）。
9. 🔴 任何修复进入代码前，**必须**先达到 `AGENTS.md:67` 要求的 **E2/E3**，并通过独立 Skeptic 审查。**本文没有任何一条满足该门槛。**

---

## 附录 A · 移交清单（供指挥部收尾派工）

> 来源：[`TELEMETRY-FIX-REPORT.md`](TELEMETRY-FIX-REPORT.md) §5.3 的 6 条，加上本文新增的 4 条安全线越界项。
> 全部**不在工人 B 的可改文件范围内**。「建议承接」按方案的工人分工原则（A=调查核实、C=移植、D=内核改动、E=自动化机械活）给出。

### A.1 来自 TELEMETRY-FIX-REPORT §5.3（遥测修复）

| # | 事项 | 落点 | 建议承接 | 优先级 |
|---|---|---|---|---|
| 1 | **在有 Rust 工具链的构建机上编译 `AdrenoMetal@opd2515-telemetry-fix`** 并跑 `check-native-metal-frontend-host.py`（本机无 `rustc`/`cargo`、无 MoltenVK，Rust 侧只做了评审 + 静态检查） | 构建机 | **任何工人，但必须先于 push** | **P0**（阻塞该分支合入） |
| 2 | 把 `bridge/telemetry_silence_host.cpp` 接进 `UniXNU/scripts/check-native-metal-frontend-host.py`（仿 `:47-50` 的 `queue_priority_host` 写法，约 2 行） | UniXNU | **E**（自动化） | P1 |
| 3 | V6 步骤 1 加 `diag=1`（并按 `GPU-01-RCA.md` §9.1.1 扩充为 `icemem=30 icerender=30 diag=1 tu-debug=bos`） | `docs/porting/PHASE1-RUNBOOK.md` | **指挥部**（真机批编排） | **P0**（否则 V6 拿不到用户态证据） |
| 4 | 差距矩阵新增一条「GPU 遥测可观测性：runtime-v1 导出静默失效」，状态 **主机测试通过 / 等待 V6** | `docs/porting/FEATURE-GAP-MATRIX.md` | **A 或 E** | P1 |
| 5 | **BO 尺寸直方图补丁落码**（补丁文本见 `TELEMETRY-FIX-REPORT.md` 附录 A，`git apply --check` 已验证干净应用、零 offset） | `board/opd2515/package/Opd2515AgxAccelerator.cpp` | **D 的下一单** | **P0**（`GPU-01-RCA.md` §9.4 的缺口 G4） |
| 6 | 长期：要么把十个 runtime-v1 导出接到 v2，要么从 `bridge/NativeMetalObjects.h` 与前端一并删除。**保留一个永远返回 false 的导出本身就是债** | AdrenoMetal | **GPU 线** | P2 |

### A.2 本文新增的安全线越界项

| # | 事项 | 落点 | 建议承接 | 优先级 |
|---|---|---|---|---|
| 7 | 新增 `pins/unixnu.lock.toml`，封存 UniXNU 及其子模块（尤其 `drivers/AppleKeyStoreState`，当前 `309cf58`）的 commit。**现状是同一份本仓代码在不同机器上可能编出不同 AKS 行为**（§3.6） | `pins/` | **A**（归属阶段 0 **S0-1**） | **P0**（#97 的可复现性前提） |
| 8 | `passcode-reset=1` 恢复路径写进恢复手册 —— 启用软件 keybag 后它是**必需**条目（双损坏 fail-closed 会把用户锁在系统外） | `docs/FAQ_AND_RECOVERY.md` | **A 或 C** | P1（**启用 keybag 之前必须完成**） |
| 9 | 改写 `IOPlatformUUID hardware binding AAD` 的措辞 —— UUID 只进 AAD、不进密钥派生、且可公开读取，"hardware binding" 会被误读为硬件保护（§2.2） | `tools/tablet/OPDUnlock/OPDUnlockSystem.h:4` | **C** | P2（纯注释，零行为变更） |
| 10 | 把 **#114** 补进差距矩阵与社区情报表（SEC-02 新发现，方案原未列）；并按 §3.1 的考据把 **S0-3** 的检索范围从 `GuangYiDing/UniXNU` 单仓扩到 `UniXNU` **组织内全部仓库**后给 `#413`/`#428` 结案 | `docs/porting/FEATURE-GAP-MATRIX.md`、`COMMUNITY-INTEL.md` | **A** | P1 |

### A.3 其它应在矩阵中登记的状态变更（本文已有依据）

| 条目 | 建议档位 | 依据 |
|---|---|---|
| 本地密码修改（#97） | **未实现**（已定位到缺失选择器，根因未达 E2） | §4.1 |
| 管理员授权弹窗（#114） | **未实现**（有 E1 因果链 + 一步可测的 A/B） | §4.2 |
| 硬件 SEP / SecureToken / FileVault / Data Protection / Secure Boot | **未实现，且不计划实现**（无硬件基础） | §2.3 |
| **P-256 / SEP 引用密钥** | **永久不支持**（文案不得写"暂未实现"） | §3.4 |
| 文件级保护等级上报诚实性 | **需修文档**（行为不改，但必须披露） | §2.3 |

---

## 附录 B · 证据台账（关键条目）

| 编号 | 事实 / 论断 | 位置 | 等级 |
|---|---|---|---|
| B01 | 内核主动注册类名为 `AppleKeyStore` 的纯软件 IOService | `board/opd2515/package/KeyStoreProbe.cpp:102-133` | F |
| B02 | 该服务自述 software-only，密钥包裹源自 `/chosen/unique-chip-id` | 同上 `:3,63-78` | F |
| B03 | AKS 锁定状态为 boot-arg `aks-sls` 的常量，默认 0 | 同上 `:53-61` | F |
| B04 | `vmm-hide` 对 `akd`/`fairplayd`/`apsd`/`identityservicesd` 等隐藏虚拟化标志 | 同上 `:24-31` | F |
| B05 | `mobileactivationd` 被内核 `deny-exec` | 同上 `:31` + `tools/tablet/disable-mobileactivationd.sh` | F |
| B06 | `/defaults/vmm-present = 1`，注释写明 `No Apple PMGR / SEP on SM8845P` | `board/opd2515/board.toml:345-346` | F |
| B07 | `acm_fastsim=1` / `cs-lazy=1` / `no-lc=1` / `autologin=1` / `kernel-ctrr-to-be-enabled = 0` | `board.toml:208,233,234,262,297` | F |
| B08 | 未实现选择器一律返回 `kAksUnsupported = 0xe00002c7` | `UniXNU/drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp:38,236,280`（pin `309cf58`） | F |
| B09 | #97 日志 `AKS Code: e00002c7` 与 B08 的常量逐位相同 | issue #97 + B08 | **E1** |
| B10 | selector 84 = `aks_fv_owners_exist`，sub-op 17 = `kFvOpOwnersExist`（上游 `origin/main` 才有） | upstream main `:89,92,1078-1099` | F |
| B11 | selector 43 显式拒绝非对称 `kt != 0`；macOS 默认关闭 | upstream **`origin/main`** 的 `README.md` + `NativeKeyStoreEvents.cpp:180-192`（`refKeyEnabled()`，**本地 pin `309cf58` 中尚不存在该函数**） | F |
| B12 | selector 15 显式拒绝 KEK-based 变更（`unsupported without hardware SEP`） | upstream main `:804-819` | F |
| B13 | `acm_fastsim=1` 选择 Apple 内置软件分发器，`does not provide SEP keys or hardware authentication` | `UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml:52-54` | F |
| B14 | `AppleCredentialManager` / `AppleFDEKeyStore` / `AppleEffaceableStorage` **已 prelink**；`AppleSEPManager` / `IOSlaveProcessor` 显式排除；`AppleSEPKeyStore` 不在 roots | 同上 `:63` | F |
| B15 | 该 profile 的 `kernelcache_sha256` 与本仓 `pins/apple.lock.toml` 一致（profile 确实适用于 OPD2515） | `profile.toml:40` ↔ `pins/apple.lock.toml` | F |
| B16 | 真机 `AppleKeyStore` 的发布者是 `com.apple.driver.AppleSEPKeyStore` | 本机 `ioreg -r -c AppleKeyStore -l` | F |
| B17 | 真机 IORegistry 无 `KeyOperationsAvailable`；两树均无读取方 | `ioreg -l -w 0 \| grep -c` → 0 | F |
| B18 | 仅用到 `QCOM_SCM_SVC_PIL`(0x02) 的 PAS 族 | `board/opd2515/package/qcom/QcomScm.h:10-15` | F |
| B19 | XNU 为 Gunyah EL2 之下的 EL1 客户机，MMIO 全陷入 | `board.toml:7`；`board/opd2515/scripts/driver_obj_audit.py:62-74` | F |
| B20 | OPDUnlock：PBKDF2 150k + AES-256-GCM，PIN 4–8 位，金库 `0600 root:wheel` | `tools/tablet/OPDUnlock/OPDUnlockCore.h:37,695,719-748`；`OPDUnlockSystem.h:33` | F |
| B21 | `IOPlatformUUID` 仅作 AAD，不参与密钥派生 | `OPDUnlockCore.h:712-717,731-735` | F |
| B22 | 防暴力破解退避 5→30 s / 8→300 s / 10→强制原生密码 | `OPDUnlockCore.h:49-53` | F |
| B23 | `/etc/kcpassword` 为 11 字节循环 XOR 混淆 | `OPDUnlockCore.h:1084-1086`；`OPDUnlockSystem.h:38` | F |
| B24 | OPDUnlock 只改 `system.login.console` / `system.login.screensaver` 两个 right（**未**触碰密码修改相关 right） | `OPDUnlockSystem.h:351,494,514-519`；`restore_authdb.sh:129-130` | F |
| B25 | VerifiedRoot 使用 395 字节 owner RSA-3072 锚 | `board/opd2515/scripts/build-opd2515-drivers.py:2759-2795` | F |
| B26 | Data 卷未加密；`F_SETPROTECTIONCLASS` 静默返回 0 | `board/opd2515/patches/xnu/0026-upstream-native-non-cprotect-compat.patch` | F |
| B27 | ARMv8 Crypto 四项实测全为 1 | `docs/FEATURES_SHOWCASE.md:68`；上报逻辑 `0017-opd2515-arm-crypto-isar0.patch` | F |
| B28 | `UniXNU #413` 不存在（404）；同仓 `pull/1` 可访问；仓内无 SEP/P-256 issue | GitHub 核实 | F |
| B29 | #73 维护者逐项安全状态答复（Secure Boot/CTRR、SIP、AMFI、FileVault、Keychain & SEP） | issue #73 | **E1** |
| B30 | 本仓 `pins/` 未封存任何 UniXNU 侧 commit | `ls pins/` → 仅 `apple.lock.toml` | F |

---

## 附录 C · 只读复核命令

```bash
# 本仓侧（全部只读）
grep -n 'AppleKeyStore\|aks=1\|offline-key-events\|acm_fastsim\|vmm-present\|autologin' board/opd2515/board.toml
sed -n '3p;24,31p;53,61p;63,78p;102,133p' board/opd2515/package/KeyStoreProbe.cpp
sed -n '37p;49,53p;695p;712,717p;1084,1086p'  tools/tablet/OPDUnlock/OPDUnlockCore.h
grep -rn 'FileVault\|AppleFDEKeyStore\|newfs_apfs' .              # 本仓零命中（但见 §3.3：kext 在 profile 里）
grep -n 'QCOM_SCM_SVC\|QCOM_SCM_PAS' board/opd2515/package/qcom/QcomScm.h

# 上游侧（/Users/mac/Project/UniXNU，只读，勿切分支）
git -C /Users/mac/Project/UniXNU show opd2515:patches/mesa/turnip-darwin-kmd.patch | sed -n '813,822p'
sed -n '50,65p' /Users/mac/Project/UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml
AKS=/Users/mac/Project/UniXNU/drivers/AppleKeyStoreState   # 需先 git submodule update --init drivers/AppleKeyStoreState
sed -n '38p;236p;280p;307,308p' "$AKS/NativeKeyStoreEvents.cpp"   # 本地 pin 309cf58（323 行）
git -C "$AKS" show origin/main:NativeKeyStoreEvents.cpp | sed -n '180,192p'   # refKeyEnabled() 只在 origin/main 才有

# 真机对照（在一台真 Apple Silicon Mac 上）
ioreg -r -c AppleKeyStore -l -w 0 | head -20        # CFBundleIdentifier = com.apple.driver.AppleSEPKeyStore
ioreg -l -w 0 | grep -c KeyOperationsAvailable      # -> 0
ioreg -p IODeviceTree -l -w 0 | grep -A20 'sep@'    # 真机有 sep 节点；本设备没有
ls /System/Library/Extensions | grep -i -e sep -e keystore -e credential
```

---

*关联文档：[SEC-SEP-ANALYSIS.md](./SEC-SEP-ANALYSIS.md)（SEC-02 调研全文）、[SEC-03-PASSWD-RCA.md](./SEC-03-PASSWD-RCA.md)（#97 根因与方案候选）、[SEC-01-ECOSYSTEM-MATRIX.md](./SEC-01-ECOSYSTEM-MATRIX.md)、[PHASE1-RUNBOOK.md](./PHASE1-RUNBOOK.md) §SEC、[TELEMETRY-FIX-REPORT.md](./TELEMETRY-FIX-REPORT.md)、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md)、[PHASE2-PLAN.md](./PHASE2-PLAN.md) SEC-01~04。*
