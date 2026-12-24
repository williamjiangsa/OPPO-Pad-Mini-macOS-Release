# SEC-03 · 本地密码修改失败（OPPO #97）根因分析与修复方案候选

> 阶段 2 · 安全线任务 **SEC-03**（`docs/porting/PHASE2-PLAN.md:120`）。
> **性质：根因分析 + 方案设计，本轮不落码。** 所有 diff 以补丁文本形式写在本文内，
> 落码需等 `board/`（工人 D 占用）与 `tests/`（工人 C 占用）释放后另派。
> 前置：[`SEC-SEP-ANALYSIS.md`](SEC-SEP-ANALYSIS.md)（SEC-02）。本文同时**更正**该文的三处结论（F12 / H3 / 问题②），见 §8。

| 项 | 值 |
|---|---|
| 调研人 | 工人 B（攻坚流） |
| 日期 | 2026-12-24 |
| 本仓基线 | `sh/orch/orch_my13vh8p_9vc3o9/B` @ `7cafa3e`（SEC-02 已入库） |
| 上游源码 | `/Users/mac/Project/UniXNU` @ `27084ee`（**不在本仓内**，由工人 C 克隆） |
| 关键子模块 | `drivers/AppleKeyStoreState`：本地 pin `309cf58`，上游 `origin/main` `2051df3` |
| 对照真机 | 本机 Apple Silicon，macOS `27.0.1` / `26A434`，`xnu-13432.1.9 RELEASE_ARM64_T6000` |

---

## 零、本轮相对 SEC-02 的变化：最大盲区已解除

SEC-02 的 §2.1 把"`drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp` 的 selector dispatch 读不到"列为**最大盲区**，并据此把问题② 停在 E0。本轮该盲区**已完全解除**：

```
$ cd /Users/mac/Project/UniXNU && git submodule update --init drivers/AppleKeyStoreState
Submodule path 'drivers/AppleKeyStoreState': checked out '309cf58559f4671cc8541c9375440801a698c671'
```

> 说明：`drivers/AppleKeyStoreState` 是 **`github.com/UniXNU/AppleKeyStoreState`** 这个**独立仓库**的子模块（`.gitmodules`），不在 `GuangYiDing/UniXNU` 仓内。工人 C 的 `git clone` 未带 `--recursive`，所以目录为空。这同时解释了 SEC-02 §2.2 的一个困惑：代码注释里的 "`UniXNU/AppleKeyStoreState#4`" 指的是**该独立仓库的 PR #4**，不是 `GuangYiDing/UniXNU` 的 issue 编号——**"UniXNU #413" 大概率是编号来源的张冠李戴**（§8.1）。

**读到源码后，本文把下列结论提到了 F（可逐行核验的事实）：**

| SEC-02 时的状态 | 本轮状态 |
|---|---|
| "AKS 未实现选择器返回 `kAksUnsupported`" = 推测 | **F**：`NativeKeyStoreEvents.cpp:236` `IOReturn rc = kAksUnsupported;` + `:280` `default: break;`；`:38` `constexpr IOReturn kAksUnsupported = (IOReturn)0xe00002c7;` |
| "已实现选择器只有 4 项" = 盲区 | **F**：完整清单见 §2.1 |
| "P-256 失败点未知" = E0 | **F**：上游 selector 43 **显式拒绝非对称密钥**（`kt != 0` → `0xe00002c7`），且在 macOS 上**默认整体关闭** |
| "`AppleFDEKeyStore`/`AppleCredentialManager` 本仓零实现" | ⚠️ **更正**：Apple 原厂 kext **已被 prelink 进内核集合**（§3.2），SEC-02 的 F12 表述有误 |

---

## 一、执行摘要

1. **#97 的根因已定位到具体选择器（E2 级因果闭合的两个要素已齐备，只差真机符号化）**：
   `opendirectoryd` 在"添加系统首个 SEP 凭据"前，需要查询**卷归属状态（ownership state）**。上游把该查询实现在 **selector 84（`aks_fv_owners_exist`）的 sub-op 17（`kFvOpOwnersExist`）**。
   **本地 pin `309cf58` 的 dispatch 里根本没有 `case 84`** → 落入 `default: break;` → 返回 `kAksUnsupported = 0xe00002c7` → 日志 `Unable to determine ownership state on device: AKS Code: e00002c7` → `ODRecordChangePassword failed with ODErrorCredentialsOperationFailed`。
   **错误码、错误文案、缺失选择器三者完全对齐。**

2. **上游早已实现该选择器——本地 pin 落后 18 个提交、+5,860 行**：
   `309cf58..origin/main` 新增 `NativeKeyStoreCrypto.h` / `NativeKeyStoreKeybag.h` / `NativeKeyStoreKeybagFile.h` / `NativeKeyStorePasscodePolicy.h` / `NativeKeyStoreRefKey.h`，以及选择器 `8/9/15/31/32/34/42/43/57/74/76/78/84/85/88/94/105/107/139/142`。**SEC-03 的主线因此不是"写新代码"，而是"升 pin + 补板级回调 + 过审计门"。**

3. **#114 的根因是另一条链，但同源**：`acm_fastsim=1` 的语义由上游 OS profile 白纸黑字写明——
   > "Without SEP hardware, boards pass `acm_fastsim=1` to select Apple's built-in software command dispatcher and exclude `AppleSEPManager`/`IOSlaveProcessor`. **This does not provide SEP keys or hardware authentication.**"
   
   即：**`AppleCredentialManager` 原厂 kext 真实加载并能成功创建 ACM 上下文，但背后没有 SEP。** `coreautha` 因此带着 ACM 数据去问 `opendirectoryd`，后者据此坚持走 SEP 凭据、拒绝 ShadowHash 回退 → `5100`。

4. **问题②（P-256 / SEP 密钥生成）得到确定性回答，且答案是"不应该修"**：
   上游 selector 43（`aks_ref_key_*`）的 README 原文：**"rejecting asymmetric `kt != 0` with `0xe00002c7`"**，且**"disabled by default on macOS builds"**。
   也就是说：**即使打开 `aks-refkey=1`，P-256 这类非对称引用密钥仍会被显式拒绝**——上游只实现了 8 个**对称** ref-key 操作。这不是缺口，是上游的**刻意诚实设计**。
   → **SEC 线对 P-256 的正确结论是：如实不支持，并在文档中披露；禁止通过软件 ref-key 冒充 SEP 密钥。**

5. **"能力被错误上报"的最硬证据（F，来自真机）**：真机上 `AppleKeyStore` 这个 IOService 的发布者是
   `"CFBundleIdentifier" = "com.apple.driver.AppleSEPKeyStore"`。
   **在真 macOS 上，"名为 `AppleKeyStore` 的服务"按定义就是 SEP 钥匙库。** 本移植注册同名类（`KeyStoreProbe.cpp:102-133`），于是 `keybagd`/`UserEventAgent`/`powerd`/`bluetoothd`/`securityd`/`opendirectoryd` 等**全部** `libaks` 客户端透明地连到软件 shim，并理所当然地认为对面是 SEP。**这就是误报的结构性机制。**

6. **一条主动排除的误判**：shim 在 `start()` 里设置了名字极具迷惑性的 `KeyOperationsAvailable = true`（`NativeKeyStoreEvents.cpp:308`）。**它不是误报载体**——该属性在真机 IORegistry 中**完全不存在**（`ioreg -l -w 0 | grep -c KeyOperationsAvailable` → `0`），在 UniXNU 全树与本仓全树中也**没有任何读取方**。它是 shim 的自我声明，不被任何 Apple 代码消费。记录在案以免后续工人据此误判。详见 §8.2。

---

## 二、证据基础：上游 AKS 源码现状

### 2.1 本地 pin `309cf58` 实现的完整选择器集（F）

来源：`/Users/mac/Project/UniXNU/drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp`（309cf58，323 行，已逐行通读）

| 选择器 | 行 | 行为 |
|---|---|---|
| `0,4,5,9,12,13,26,27,55,101,102,160` | `:241-244` | 成功，无输出（握手 / bag / assertion / notify 记账） |
| `14` `aks_get_system` | `:245-250` | 系统 keybag 句柄 `0` |
| `7` `aks_get_lock_state` | `:251-255` | 常量 `kUnlockedSinceBoot = 4`（**"自引导以来已解锁"，永远如此**） |
| `17/35` `aks_get_(extended_)device_state` | `:256-271` | DER `SET{ss=4, sls=<aks-sls>, sb,sfa,sgs,sas,sgpe,srcd,sms,bh=0}`；**per-user 句柄（`< -3`）→ `kAksNotFound`(`0xe00002f0`)** |
| `10/11` wrap/unwrap | `:272-273,152-177` | 软件包裹：`SHA-256("UniXNU AppleKeyStore v1" ‖ unique-chip-id)` → 32B 设备密钥，`wrapTag`+`wrapStream`（SHA-256 CTR 式流 + 8B 标签） |
| `23` `aks_get_bag_uuid` | `:274,178-186` | 由设备密钥派生 16B |
| `40` `aks_generation` | `:275-279` | 常量 `0` |
| **其余全部** | **`:236` + `:280`** | **`rc = kAksUnsupported` = `0xe00002c7`** |

本仓另在构建期注入 selector `31`（`board/opd2515/package/Opd2515KeyStoreConfig.h`，注入点 `board/opd2515/scripts/build-opd2515-drivers.py:2027-2034`），并把 `:262` 的 `(int32_t)args->scalarInput[0] < -3` 替换为 `opd2515_aks::isPerUserStateHandle(...)`（豁免 `-6` 系统钥匙串）。

> 文件头自述（`:4-7`，F）：**"no keybag, no passcode, nothing locked … Nothing protects that identity: this offers no hardware data protection and must not be taken for secure storage. Keybag, passcode and reference-key operations stay unsupported."**
> ——上游从一开始就明确声明了边界。本移植的问题不是上游不诚实，而是**pin 停在了"keybag/passcode 操作一律不支持"的那个版本**。

### 2.2 上游 `origin/main` (`2051df3`) 新增的选择器（F）

`git rev-list --count 309cf58..origin/main` → **18**；`git diff --stat` → **10 文件 / +5,860 / −140**。

| 新增选择器 | 语义 | 与本线的关系 |
|---|---|---|
| **`84` `aks_fv_owners_exist`** | sub-op `17`=`kFvOpOwnersExist` / `16`=`GrantOwnership` / `11`=`DeleteVerifier` / `25`=`LockVolumeBag` / `26`=`SidpStatus` | 🔴 **#97 的直接缺口** |
| **`88` / `105`** `aks_change_secret_epilogue` | 两阶段密码变更收尾（105 为 iOS 26/27 选择器） | 🔴 **#97 的密码变更收尾** |
| **`15` `aks_change_secret`** | 变更设备口令；**显式拒绝 KEK-based 变更**（`scalarInput[8] != 0` → `kAksUnsupported`，注释原文 "unsupported without hardware SEP"） | 🔴 #97 主路径 |
| **`42` `aks_verify_password`** | 软件 keybag 口令校验 | 🟡 与 #114 相关 |
| `34` `aks_stash_create`、`3/6` save/load bag | keybag 持久化 | 支撑上述 |
| `8/32` `aks_lock_device`、`9` unlock | macOS 软件锁屏闩锁 | 影响锁屏行为 |
| `31` `aks_get_configuration` | 9 条目配置（`etp,epp,guuid,mua,cf,bd,uuuid,gp=0,cpg=0`） | **取代本仓 2 条目的本地 backport** |
| `43` `aks_ref_key_*` | 对称引用密钥 DER/ACL 引擎 | **问题②：非对称一律拒绝** |
| `57` `aks_remote_peer_get_state` | 返回 `kIOReturnNotReady`（无远端 peer） | sharingd / Apple Watch 自动解锁 |
| `74/76/78/85` | FileVault 访问令牌 / verifier / size / blob state | 与 FileVault 边界相关 |
| `94/107` `aks_se_support_in_rm(_is_set)` | **"SE support in Recovery Mode"**：`94` 返回成功、`107` 返回**值 0** | 📌 **这是"如实上报"的范本**：查询本身受支持，但标志位如实为 0 |
| `139/142` memento / internal state | 诊断 | — |

**全部新选择器都被 `keybagModeEnabled()` 门控**（upstream main `NativeKeyStoreEvents.cpp:138-146`）：

```cpp
bool keybagModeEnabled() {
    int mode = native_aks_keybag_enabled();      // 板级弱回调，默认 -1
    if (mode >= 0) return mode > 0;
    uint32_t arg = 0;
    if (PE_parse_boot_argn("aks-keybag", &arg, sizeof arg)) return arg != 0;
    return false;                                 // ← 默认关闭
}
```

→ **单纯升 pin 不会让 #97 自动好转**：还必须 `aks-keybag=1` 且板侧实现持久化回调（§5.2）。

### 2.3 问题② 的确定性答案（F）

上游 `README.md`（origin/main）关于 selector 43 的原文：

> Selector `43` (`0x2b`, `aks_ref_key_*` …) provides … key-class validation (rejecting `kKeyClassAkpu = 12` with `kIOReturnNotFound`), ACL evaluation (… rejecting `"prp": true` and passcode/biometry constraints with `0xe007c008`, and **rejecting asymmetric `kt != 0` with `0xe00002c7`**), and all 8 **symmetric** ref-key operations …
> Selector `43` is enabled by default on iPadOS/iOS builds, **disabled by default on macOS builds**, and controllable via the `aks-refkey` boot-arg …

代码侧门控（upstream main `NativeKeyStoreEvents.cpp:180-192`）：

```cpp
bool refKeyEnabled() {
    ...
    if (PE_parse_boot_argn("aks-refkey", &arg, sizeof arg)) return arg != 0;
#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX
    return false;      // ← macOS 默认关闭
#else
    return true;
#endif
}
```

**结论（F）**：P-256（非对称）SEP 引用密钥在上游**被设计为永不支持**。任何"让 `SecKeyCreateRandomKey(kSecAttrTokenIDSecureEnclave)` 成功"的改动，都必然是在**用软件密钥冒充硬件密钥**——落在 SEC-02 §7.2 的红线 2 之内，**禁止**。

---

## 三、根因链（逐步标注证据等级）

### 3.1 链 A — #97：修改本地登录密码失败

| 步 | 事件 | 证据 | 等级 |
|---|---|---|---|
| A1 | 用户在「系统设置 → 用户与群组」或 `passwd` 中修改密码；密码校验与策略检查**均通过** | issue #97 正文 | **E1**（第一手报告） |
| A2 | `opendirectoryd` 判定需要"在本机添加第一条 SEP 凭据"，日志 `Adding first SEP credential on the system` | issue #97 日志 | **E1** |
| A3 | 添加前查询卷归属状态 → 日志 `Unable to determine ownership state on device: AKS Code: e00002c7` | issue #97 日志 | **E1** |
| A4 | 该查询对应 AKS **selector 84 / sub-op 17**（`aks_fv_owners_exist`，上游 `kFvOpOwnersExist = 17`，返回 `DER 30 03 04 01 <0|1>` 并以 `hasOwner ? success : kAksNotFound` 作为 rc） | upstream main `NativeKeyStoreEvents.cpp:92,1078-1099` | **E1**（语义名称与日志文案"ownership state"对应；选择器号本身**尚未在本设备上抓包确认** → 这是本链唯一未闭合环节） |
| A5 | 本地 pin `309cf58` 的 dispatch **无 `case 84`** → `default: break;` → `rc` 保持初始值 `kAksUnsupported` | `NativeKeyStoreEvents.cpp:236,280`（309cf58，已逐行通读） | **F** |
| A6 | `kAksUnsupported` 的字面值 = `0xe00002c7`，与 A3 日志逐位相同 | `NativeKeyStoreEvents.cpp:38`；交叉印证 `tests/keystore_config_host_test.cpp:19-20` | **F** |
| A7 | 上层把该错误转成 `ODErrorCredentialsOperationFailed`，整个密码修改回滚 | issue #97 日志 `Failed to add/update SEP credential / ODRecordChangePassword failed` | **E1** |

**链 A 的等级裁定**：A5/A6 是 **F**，A1–A3/A7 是 **E1**，唯一待闭合的是 **A4（选择器号的真机确认）**。
按 `AGENTS.md:67` 的门禁，**这条链目前是 E1，不是 E2** —— 差的正是 "精确 `file:line` 符号化"所需的真机侧观测（见 §6 的 V-A1）。拿到真机 `native_aks_call_detail` 或 `log stream` 中的 selector 号后，立即可升 **E2**。

> **为什么不是 `kAksNotFound`**：上游对 per-user 句柄（`< -3`）返回 `0xe00002f0`。#97 的码是 `0xe00002c7`，**不是** `0xe00002f0` —— 这恰好排除了"per-user keybag NotFound 路径"，把范围锁死在"**选择器压根不存在**"。这是链 A 最有力的一步排除推理。

### 3.2 链 B — #114：管理员授权弹窗验证失败

| 步 | 事件 | 证据 | 等级 |
|---|---|---|---|
| B1 | `com.apple.driver.AppleCredentialManager`（Apple 原厂 kext）**被 prelink 进内核集合** | UniXNU `profiles/os/macos-27.3-26C5035r/profile.toml:63` `roots` 列表含该 bundle ID；同 profile 的 `kernelcache_sha256` 与本仓 `pins/apple.lock.toml` **完全一致** | **F** |
| B2 | 同 profile **排除** `!com.apple.driver.AppleSEPManager`、`!com.apple.driver.IOSlaveProcessor`；且 `AppleSEPKeyStore` **不在 roots 中**（`grep -c` → 0） | 同上 | **F** |
| B3 | `acm_fastsim=1` 的作用是"选择 Apple 内置的**软件命令分发器**"，profile 注释原文：**"This does not provide SEP keys or hardware authentication."** | `profile.toml:52-54`；本仓 `board/opd2515/board.toml:208` 传入该参数 | **F** |
| B4 | 于是 `ACMContextCreate` 成功，`coreauthd`/`coreautha` 获得可用的凭据上下文 | B1+B3 推导 | **E0** |
| B5 | `coreautha` 向 `opendirectoryd` 提交校验请求时**附带 ACM 数据** | #114 日志 `ACM data was provided, only a SEP credential can be used` | **E1** |
| B6 | `opendirectoryd` 据此要求 SEP 凭据；实际用户是 ShadowHash → 拒绝回退 | #114 日志 `user is NOT a SEP credential user / is a ShadowHash user` + `no auth methods available` | **E1** |
| B7 | 返回 `ODErrorCredentialsMethodNotSupported (5100)`，密码正确也无法通过 | #114 日志 | **E1** |

**链 B 的等级裁定**：**E1**。B4 是唯一纯推导步，可由 §6 的 V-B1（`acm_fastsim=0` 单变量 A/B）一步推到 **E3**。

### 3.3 两链的共同上游：结构性误报

```
                    ┌──────────────────────────────────────────────┐
                    │ 真 macOS 的隐含前提：                         │
                    │  「名为 AppleKeyStore 的服务 = AppleSEPKeyStore」│
                    │  「ACM 上下文可创建 = 有硬件凭据管理器」        │
                    └───────────────┬──────────────────────────────┘
                                    │ 本移植同时满足这两个表象
                    ┌───────────────┴──────────────────────────────┐
                    │                                              │
          ┌─────────▼──────────┐                      ┌────────────▼───────────┐
          │ 软件 AppleKeyStore │                      │ 原厂 ACM + acm_fastsim │
          │ KeyStoreProbe:102  │                      │ board.toml:208         │
          └─────────┬──────────┘                      └────────────┬───────────┘
                    │ 上层走 SEP 钥匙库路径                         │ 上层走 SEP 凭据路径
          ┌─────────▼──────────┐                      ┌────────────▼───────────┐
          │ sel 84 不存在      │                      │ OD 拒绝 ShadowHash 回退 │
          │ → 0xe00002c7       │                      │ → 5100                 │
          │ → #97 改密码失败   │                      │ → #114 授权框失败       │
          └────────────────────┘                      └────────────────────────┘
```

**一句话**：两个 bug 都不是"某个函数写错了"，而是**系统被诱导走上了一条本平台没有后端的代码路径**。因此修复的正确方向是二选一——**要么把那条路径的后端如实补齐（软件 keybag，并如实标注为软件），要么让上层知道这条路径不存在从而走回退路径**。**绝不是**让路径"假装成功"。

---

## 四、红线复核：哪些修法是被禁止的

| 修法 | 判定 | 理由 |
|---|---|---|
| 打开 `aks-refkey=1` 让 P-256 "可用" | 🔴 **禁止** | 上游明确拒绝非对称 ref-key；若绕过该拒绝，等于用软件密钥冒充 SEP 密钥（SEC-02 §7.2 红线 2） |
| 让 selector 84 无条件返回 `hasOwner = 1` | 🔴 **禁止** | 在无硬件根时伪造卷归属断言（SEC-02 §7.2 红线 1） |
| 让 `aks_change_secret` 在 KEK 路径上返回成功 | 🔴 **禁止** | 上游 `:815-819` 刻意返回 `kAksUnsupported` 并注明 "unsupported without hardware SEP"，这是**正确行为**，不得改 |
| 扩大 `vmm-hide` 名单"顺带解决" | 🔴 **禁止** | SEC-02 §7.2 红线 3 |
| 升 pin + 开 `aks-keybag=1`，提供**真实的软件 keybag**（持久化、口令校验、归属登记、指数退避） | 🟢 **允许** | 这是"把软件路径的后端如实补齐"。**前提**：文档必须写明它是软件 keybag、无硬件保护（§7） |
| `acm_fastsim=0`，让 ACM 不再声称可用，迫使 OD 走 ShadowHash | 🟢 **允许** | 这是"如实降级上报"，让失败/回退显式化 |

> **本轮最重要的自律判断**：升 pin 之后，系统会拥有一个**能工作的软件 keybag 和口令校验**。这在功能上令人高兴，但它**没有把安全性提高一个等级**——`NativeKeyStoreCrypto.h` 的 Argon2id/PBKDF2/AES-256 再规范，密钥仍派生自可公开读取的 `unique-chip-id`，盘仍未加密。**SEC-04 必须把这一点写死，否则「密码修改能用了」会被误读成「账户安全了」。**

---

## 五、修复方案候选

### R1 ·「单字符实验」：`acm_fastsim=1 → 0`（针对 #114，最低成本）

**确切 diff**（⚠️ 本轮不落码，`board/` 由工人 D 占用）：

```diff
--- a/board/opd2515/board.toml
+++ b/board/opd2515/board.toml
@@ -205,7 +205,7 @@ kernel_args = [
   "use_contiguous_hint=0",
   "reclaim-bs=1",
   "outside-splash-tail=0",
-  "acm_fastsim=1",
+  "acm_fastsim=0",
   "offline-mobile-graphics-load=1",
   "offline-legacy-register=1",
   "offline-legacy-gop=1",
```

| 项 | 内容 |
|---|---|
| **预期现象（若 B4 成立）** | `coreautha` 不再取得 ACM 上下文 → 不再附带 ACM 数据 → `opendirectoryd` 允许 ShadowHash → 「仍要打开」密码框**验证通过**；`5100` 消失 |
| **预期现象（若 B4 不成立）** | `5100` 依旧 → 链 B 的 B4 被证伪，须改查 `coreauthd` 的 `ModuleACM` 侧 |
| **风险 H（高）** | `acm_fastsim=1` 当初被加入必有原因。上游 profile 注释称其用于"选择 Apple 内置的软件命令分发器"——**关闭后 ACM 可能转而去找被排除的 `AppleSEPManager`/`IOSlaveProcessor`**，导致 `coreauthd` 卡死、挂起或 panic。**必须准备好串口与回滚。** |
| **风险 M（中）** | 可能影响其它依赖 `ACMContextCreate` 的 GUI 授权（安装 pkg、修改系统设置、钥匙串访问提权） |
| **回滚** | 改回 `1` 重新出镜像；或在双槽 OTA 的 `next` 槽做实验，`stable` 槽保持 `1`（**强烈建议走这条**） |
| **验证归属** | 必须真机（§6 V-B1） |

> ⚠️ **不建议把 R1 作为最终修复**。它只是**判别实验**。即使成功，也应该进一步评估"ACM 完全不可用"对其它授权场景的影响，再决定是否转正。

---

### R2 ·（主线）升级 `AppleKeyStoreState` pin 到 `origin/main` + 开启软件 keybag

这是 #97 的主线修复。它**不是一个 diff，而是一个四步迁移**，每步都有独立的失败模式。

#### R2-a · 升 pin（在 UniXNU 工作树内，**不在本仓**）

```bash
cd /Users/mac/Project/UniXNU/drivers/AppleKeyStoreState
git fetch origin && git checkout 2051df3     # origin/main
cd /Users/mac/Project/UniXNU
git add drivers/AppleKeyStoreState            # gitlink 309cf58 -> 2051df3
```

> **落点约束**：这是 UniXNU 仓的改动，**不进本仓**。本仓需要做的是在 `pins/` 下**新增对 UniXNU 及其子模块的版本封存**（阶段 0 的 S0-1「封存七个上游 Fork 的依赖版本」正是这件事）。
> 📌 **现状缺陷（新发现）**：本仓 `pins/apple.lock.toml` 只封存 Apple 侧（IPSW/kernelcache/trustcache），**完全没有封存任何 UniXNU 侧的 commit**。`board.toml:352` 只写了路径 `../../work/UniXNU`。这意味着**同一份本仓代码在不同机器上会编出不同的 AKS 行为**——`#97` 的可复现性本身就是不确定的。建议 S0-1 补一个 `pins/unixnu.lock.toml`。

#### R2-b · 删除两处已被上游吸收的本地 backport

`build-opd2515-drivers.py:2017-2034` 目前做两件事，**两件都已在上游 PR #4（`22556ae`）落地**，构建脚本自己也写明了"Drop this backport once the OPD2515 pin includes `UniXNU/AppleKeyStoreState#4`"：

1. 把 `(int32_t)args->scalarInput[0] < -3` 替换为 `opd2515_aks::isPerUserStateHandle(...)` —— 上游现用 `isPerUserBag()` + `perUserNotFoundEnabled()`（macOS 默认 `true`），**语义等价且更完整**；
2. 注入 `case 31: opd2515_aks::getConfiguration(...)` —— 上游 `case kSelGetConfiguration` 返回 **9 条目**配置（`etp,epp,guuid,mua,cf,bd,uuuid,gp=0,cpg=0`），**优于**本地的 2 条目（`cf=1,gp=0`）。

**升 pin 后构建会在何处停下（已逐字核对）**：

| `require()` | 位置 | 升 pin 后 |
|---|---|---|
| `state_cases.count(state_check) == 1 and keyevents_text.count(state_check) == 1` | `:2021-2022` | 🔴 **FAIL**（`'(int32_t)args->scalarInput[0] < -3'` 在 main 中出现 **0** 次）→ 报 `AppleKeyStoreState query changed: recheck the OPD2515 system keychain backport` |
| `state_labels` / `case kSelDeviceState:` / `case kSelExtendedDeviceState:` 各 1 次 且 无 `'case 31:'` | `:2024-2026` | 🟢 **PASS**（已实测：`state_labels` 的 8 空格缩进在 main 中仍精确匹配 1 次；`'case 31:'` 字面量 0 次——上游用的是 `case kSelGetConfiguration:`） |

→ **这是设计使然的"安全刹车"**：断言就是为了在上游变动时让构建停下。R2-b 的工作就是把这两段替换逻辑连同 `Opd2515KeyStoreConfig.h`、`Opd2515KeyStoreState.h`、`tests/keystore_config_host_test.cpp`、`tests/keystore_state_host_test.cpp` 一并退役。

> ⚠️ `tests/` 由工人 C 占用，`board/` 由工人 D 占用 → **R2-b 本轮不可执行**。

#### R2-c · 板侧补齐 keybag 回调（**新代码，工作量主体**）

上游 main 的弱符号默认值（upstream main `NativeKeyStoreEvents.cpp:52-80`）在没有板级实现时是**失效值**：

| 弱符号 | 默认实现 | 后果 |
|---|---|---|
| `native_aks_keybag_write_slot(idx, uint8_t[4096])` | `return false;` | **keybag 无法持久化** |
| `native_aks_keybag_copyin(uaddr, dst, len)` | `return 14;`（EFAULT） | **selector 42/84 的用户态入参全部拿不到** |
| `native_aks_keybag_alloc_scratch(bytes)` | `return nullptr;` | 需要暂存的操作全部失败 |
| `native_aks_keybag_free_scratch` / `_lock` / `_unlock` | 空实现 | **无互斥** → 并发下 keybag 可能损坏 |
| `native_aks_keybag_now_seconds()` | `return 0;` | **指数退避（`0,0,0,0,60,300,900,900,3600` 秒）完全失效** → 防暴力破解形同虚设 |
| `native_aks_per_user_not_found` / `native_aks_soft_screen_lock` / `native_aks_call_detail` | **`weak_import`，无定义** | 见 R2-d |

→ **必须在 `KeyStoreProbe.cpp` 侧实现至少 7 个回调**，其中 `write_slot` 需要对接 `/private/var/.unixnu-aks-keybag-v1`（上游 `NativeKeyStoreKeybagFile.h` 已给出 `VNODE_LOOKUP_NOFOLLOW_ANY` + Data 设备校验 + root `0600` 单链接校验 + `F_FULLFSYNC` 的安全骨架，板侧主要是接 vnode 与 Data 卷身份）。
📌 **注意本设备的特殊性**：Stage 3 的 Data 是 **2 GiB 易失 RAM 盘**，`data-persist=2` 才是持久 UFS Data。**在 RAM Data 配置下 keybag 不可能持久化** → 必须显式判定并**如实失败**，不得静默成功。

#### R2-d · 过审计门（**已预判出两处必然失败**）

| 门 | 位置 | 升 pin 后的预判 | 等级 |
|---|---|---|---|
| **未定义弱导入禁止** | `board/opd2515/scripts/driver_obj_audit.py:11,108`（"Any undefined weak import (unsupported by XnuPrelink chained-fixups)"） | 🔴 **必然 FAIL**：main 新增 3 个 `__attribute__((weak_import))` 声明（`native_aks_per_user_not_found`、`native_aks_soft_screen_lock`、`native_aks_call_detail`），而 `309cf58` **一个都没有**。→ 板侧**必须提供强定义**，否则必须改审计允许清单（**不建议改审计**） | **E0**（静态推导，未实跑构建） |
| **单函数栈帧 ≤ 512 B / 禁 `___chkstk_darwin`** | `driver_obj_audit.py:14,31,48,110-147`；`scripts/preflight_audit.py:199-211` | 🔴 **很可能 FAIL**：新代码含 `uint8_t slotData[4096]`、`derIn[kMaxFvDerInBytes]`、`packed[kMaxPackedVerifyBytes]`、Argon2id/AES-256 实现 → 极易触发 >512 B 栈帧甚至 `___chkstk_darwin` | **E0** |
| MMIO ISV=1 | 同上 | 🟢 无 MMIO，不受影响 | F |

→ **R2-d 很可能需要把大缓冲从栈搬到 `alloc_scratch`**（上游已经为此预留了 `native_aks_keybag_alloc_scratch`，说明上游也预期板侧不用栈）。**这正是 R2 的真实工作量所在，不是"升个 pin"那么简单。**

#### R2 总评

| 项 | 内容 |
|---|---|
| **预期现象** | selector 84/88/105/15 被实现 → #97 的 `e00002c7` 消失；改密码**要么成功，要么以明确原因失败**（例如 RAM Data 下 keybag 不可持久化 → `kAksNotPermitted`） |
| **风险 H** | ① 审计门两处预判失败；② keybag 一旦损坏是 **fail-closed**（上游双损坏返回 `0xe00002e2`）→ **可能把用户锁在系统外**，必须有 `passcode-reset=1` 恢复路径与文档；③ 软件锁屏闩锁（sel 8/9/32）会改变现有 `OPDUnlock` 的锁屏行为，**与 `autologin=1` / `OPDUnlockPlugin` 的交互未知** |
| **风险 M** | selector 31 从 2 条目变 9 条目，可能改变「系统设置 → 锁屏」页面的行为（本仓 CHANGELOG `#46` 修过该页面） |
| **回滚** | 恢复 gitlink 到 `309cf58` + 恢复两处 backport；建议全程在 OTA `next` 槽验证 |
| **验证归属** | **全部需要真机**（§6 V-A2/V-A3/V-A4） |

---

### R3 ·（兜底）不升 pin，仅为 selector 84 增加"如实回答"

如果 R2 的审计门代价过高，可用最小改动让**失败显式化**而非让**成功假象化**：在构建期注入一个 `case 84`，**只实现 sub-op 17 且一律回答"无归属者"**：

```c
/* 概念示意，非最终代码：board/opd2515/package/Opd2515KeyStoreOwnership.h */
/* sub-op 17 (kFvOpOwnersExist): 本平台无硬件 SEP、Data 卷未加密，
 * 故如实回答「不存在卷归属者」。切勿返回 1。 */
case 84:
    if (args->scalarInputCount != 4 || !args->scalarInput) { rc = kIOReturnBadArgument; break; }
    if (args->scalarInput[0] != 17) { rc = kAksUnsupported; break; }   /* 其余 sub-op 仍如实不支持 */
    { static const uint8_t der[5] = {0x30, 0x03, 0x04, 0x01, 0x00};     /* hasOwner = 0 */
      rc = writeOutput(args, der, sizeof der);
      if (rc == kIOReturnSuccess) rc = kAksNotFound; }                  /* 与上游语义一致 */
    break;
```

| 项 | 内容 |
|---|---|
| **预期现象** | `opendirectoryd` 不再报 `Unable to determine ownership state`，改为得到一个**明确的"无归属者"**答复。随后它**可能**选择不走 SEP 凭据路径（→ #97 修复），**也可能**报一个不同的、更清晰的错误（→ 至少错误信息变得可诊断） |
| **优点** | 改动极小；**语义与上游 `hasOwner=false` 分支完全一致**（`rc = kAksNotFound`），不是臆造 |
| **缺点** | 不解决 #114；不提供 keybag；只是把"不支持"换成"明确为空" |
| **红线核验** | 🟢 **符合**。返回 `hasOwner = 0` 是**如实**（本设备确实没有卷归属者）；返回 `1` 才是伪造 |
| **验证归属** | 真机（§6 V-A5） |

---

### R4 ·（必做，与代码无关）文档与用户侧披露

无论 R1–R3 采用哪条，**SEC-04 都必须交付**：

1. 《账户安全边界》定稿（SEC-SEP-ANALYSIS.md §6 已有初稿），**新增一节说明软件 keybag ≠ 硬件保护**；
2. `#114` 的临时绕过（`xattr -dr com.apple.quarantine`）**必须附带风险说明**——它绕过的是 Gatekeeper，不是本 bug；
3. `#97` 在修复前的**官方说法**：本设备暂不支持通过系统设置修改本地登录密码；可用 `dscl` / `sysadminctl` 的非 SEP 路径（**待 §6 V-A6 验证后才可写入文档**）。

---

### R5 · 方案选择建议

| 优先级 | 动作 | 理由 |
|---|---|---|
| 1 | **§6 的 V-A1 真机取证**（只读，零风险） | 把链 A 从 E1 推到 E2；**在此之前任何落码都违反 `AGENTS.md:67`** |
| 2 | **R1 在 OTA `next` 槽做单变量 A/B** | 一步把链 B 推到 E3，成本最低 |
| 3 | **R3**（如 V-A1 证实 selector 84） | 小改动、符合红线、可快速给 #97 一个确定答复 |
| 4 | **R2**（主线，但按四步分批） | 工作量主体；建议拆成 R2-a/b（升 pin+退役 backport）与 R2-c/d（keybag 回调+过审计）两个独立任务 |
| 5 | **R4** | 贯穿全程 |

---

## 六、依赖真机验证的明确标注

> ⚠️ **本文没有任何一条结论达到 E2 或 E3。** 下列验证项**全部必须在真机上完成**，在此之前严禁落码（`AGENTS.md:67`）。

| ID | 验证项 | 方式 | 可达等级 | 风险 |
|---|---|---|---|---|
| **V-A1** | 确认 #97 失败的**选择器号**确实是 84 | 真机复现改密码，同时抓 `log stream --predicate 'subsystem=="com.apple.opendirectoryd"'`；若信息不足，临时提供 `native_aks_call_detail()` 强定义把 `(selector, scalar_in0, rc)` 打到 `IOLog`（**此即上游预留该弱符号的用途**） | 链 A → **E2** | 只读/只加日志，低 |
| **V-A2** | 升 pin 后构建是否在预判的 `require()` 处停下 | 宿主构建，无需真机 | R2-b → **F** | 无 |
| **V-A3** | 升 pin 后 `driver_obj_audit` 的弱导入 / 512 B 栈帧两门是否失败 | 宿主构建 + `scripts/preflight_audit.py` | R2-d → **F** | 无 |
| **V-A4** | 软件 keybag 在**持久 UFS Data（`data-persist=2`）**与 **RAM Data** 两种配置下的行为差异 | 真机双配置对照 | R2-c → **E3** | **高**：keybag fail-closed 可能锁死登录，需串口 + `passcode-reset=1` 预案 |
| **V-A5** | R3 注入后 `opendirectoryd` 的后续行为 | 真机改密码 + 日志 | R3 → **E3** | 中 |
| **V-A6** | 在**不改任何代码**的前提下，`dscl . -passwd` / `sysadminctl -resetPasswordFor` 能否绕过 SEP 凭据路径成功改密码 | 真机，只读验证后再写文档 | 给用户一个**立刻可用**的绕过 | 低（但会改密码，需先备份 `OPDUnlock` 金库） |
| **V-B1** | `acm_fastsim=1 → 0` 单变量 A/B（R1） | OTA `next` 槽 | 链 B → **E3** | **高**：`coreauthd` 可能卡死 |
| **V-B2** | `acm_fastsim=0` 下其它 GUI 授权场景（装 pkg、改系统设置、钥匙串提权）是否仍可用 | 真机回归 | 决定 R1 能否转正 | 中 |

**联动提醒**：V-A4 与 V-B1 都会改动登录/授权路径，**必须与阶段 1 真机批的 `OPDUnlock` 回归一并安排**，且**不得同时变更两个变量**。

---

## 七、给 SEC-04 的硬性输入

1. 升 pin 后系统会获得**可用的软件 keybag 与口令校验**。文案上**禁止**表述为"安全性提升"。正确表述：**"补齐了 macOS 期待的接口，使密码修改等功能可用；保护强度不变，仍为软件实现。"**
2. 上游 selector `94/107`（`aks_se_support_in_rm`）是"如实上报"的范本——**查询受支持，但标志位如实为 0**。SEC-04 可引用它作为本项目"不伪造"原则的技术示例。
3. P-256 / SEP 引用密钥：**写明永久不支持**，并给出替代建议（外部安全密钥）。不要写"暂未实现"——那会暗示将来会有。
4. `passcode-reset=1` 一旦启用 keybag 就是**恢复手册的必需条目**，须写进 `docs/FAQ_AND_RECOVERY.md`（**不在我的可改文件范围**）。

---

## 八、对 SEC-02（`SEC-SEP-ANALYSIS.md`）的更正清单

> 以下更正已同步写入 `SEC-SEP-ANALYSIS.md` 的对应位置。

### 8.1 更正 1 ——「UniXNU #413」的编号来源

SEC-02 §2.2 结论"`UniXNU #413` 不存在"**事实正确**（404 仍然成立），但缺了一个重要解释：
`drivers/AppleKeyStoreState` 是 **`github.com/UniXNU/AppleKeyStoreState`** 独立仓库（`UniXNU` 是一个 **GitHub 组织**，不只是 `GuangYiDing/UniXNU` 一个仓）。代码注释里的 "`UniXNU/AppleKeyStoreState#4`"、"`AppleKeyStoreState#4 (22556aee)`" 指的是**该独立仓库的 PR #4**。
→ **「UniXNU #413」极可能是把某个组织内仓库的编号错记成了 `GuangYiDing/UniXNU` 的 issue 号。** 建议 S0-3 按"组织内全部仓库"重新检索，而不是只查一个仓。

### 8.2 补充 2 ——`KeyOperationsAvailable` **不是**误报载体（读到源码后的主动排除）

读到源码后会看到 shim 在 `start()` 里执行 `setProperty("NativeKeyStoreEvents", true)` 与 `setProperty("KeyOperationsAvailable", true)`（`NativeKeyStoreEvents.cpp:307-308`）。**单看名字极易把后者当成一处"能力被错误上报为可用"**，本文在此主动排除这条误判（SEC-02 并未提出该说法，此处是**预防性澄清**）。**实测为否**：

- 真机 IORegistry 中该属性**完全不存在**：`ioreg -l -w 0 | grep -c KeyOperationsAvailable` → **0**；
- UniXNU 全树与本仓全树**均无任何读取方**（仅有这一处 `setProperty`）。

→ 它是 shim 的**自我声明**，不被任何 Apple 代码消费。
**真正的误报载体是类名本身**，且这一点现在有真机硬证据：真机 `AppleKeyStore` 服务的 `CFBundleIdentifier` = **`com.apple.driver.AppleSEPKeyStore`** —— 在真 macOS 上，"名为 `AppleKeyStore` 的服务"按定义就是 SEP 钥匙库。

### 8.3 更正 3 ——F12 表述有误（重要）

SEC-02 的 **F12** 写的是"本仓完全没有 `AppleFDEKeyStore` / `AppleSEPKeyStore` / `AppleCredentialManager` 的任何等价物（全仓 grep 零命中）"。
**grep 结果本身无误，但推论错了**：这三者**不需要本仓实现**——它们是 Apple 原厂 kext，由 UniXNU 的 OS profile 决定是否 prelink。实际情况（`profiles/os/macos-27.3-26C5035r/profile.toml:63`，F）：

| kext | 状态 |
|---|---|
| `com.apple.driver.AppleCredentialManager` | ✅ **已 prelink**（配 `acm_fastsim=1` 走 Apple 内置软件命令分发器） |
| `com.apple.driver.AppleFDEKeyStore` | ✅ **已 prelink** |
| `com.apple.driver.AppleEffaceableStorage` | ✅ 已 prelink |
| `com.apple.driver.AppleSEPManager` | ❌ **显式排除**（`!` 前缀） |
| `com.apple.driver.IOSlaveProcessor` | ❌ **显式排除** |
| `com.apple.driver.AppleSEPKeyStore` | ❌ **不在 roots 中**（`grep -c` → 0）→ 故必须由 shim 提供 `AppleKeyStore` |

→ 因此 SEC-02 §4.2 的 **H3（"`AppleFDEKeyStore` 完全缺失"）应判定为证伪**：该 kext 在场，只是它背后的 SEP 不在场。#97 的根因是 **selector 84 缺失（链 A）**，不是 FDEKeyStore 缺席。

### 8.4 补强 ——SEC-02 §4.2 各假设的最新裁定

| 假设 | SEC-02 等级 | 本轮裁定 |
|---|---|---|
| H1 AKS 凭据/ownership 选择器缺口 | E1 | ✅ **成立，并已定位到 selector 84 / sub-op 17**；链 A 现为 E1（缺 V-A1 以升 E2） |
| H2 ACM 模拟压制 ShadowHash 回退 | E1 | ✅ **成立**，并补齐了 `acm_fastsim` 的上游权威语义（B3，F） |
| H3 `AppleFDEKeyStore` 缺失 | E0 | ❌ **证伪**（§8.3） |
| H4 Data 卷无加密 → 无 SecureToken | E0 | 🟡 **维持 E0**，且确认它只是**前置条件**，不是 #97 的直接原因 |
| H5 OPDUnlock 金库与密码不同步 | E0 | 🟡 **维持**，并升级为 R2 的**必检回归项**（软件锁屏闩锁 sel 8/9/32 会与 `OPDUnlock` 交互） |
| H6 AuthorizationDB 被改 | 已排除 | ✅ 维持排除 |
| P1 ref-key 选择器未实现 | E0 | ✅ **部分成立但结论反转**：selector 43 上游**已实现**，但**非对称一律拒绝** + macOS 默认关闭 → **不是"未实现"，是"刻意不支持"** |
| P2 `SecureEnclave.isAvailable` 恒真 | E0 | 🟡 维持 E0（未验证） |
| P3 attestation 不可能 | E0 | ✅ 维持（属"不可能"而非"未实现"） |
| P4 熵源/corecrypto | 低 | ✅ 维持排除 |
| P5 ARMv8 Crypto 上报 | 很低 | ✅ 维持排除 |

---

## 附录 A · 本轮证据台账

| 编号 | 事实 / 论断 | 位置 | 等级 |
|---|---|---|---|
| B01 | 未实现选择器一律返回 `kAksUnsupported` | `UniXNU/drivers/AppleKeyStoreState/NativeKeyStoreEvents.cpp:236,280`（309cf58） | F |
| B02 | `kAksUnsupported = 0xe00002c7` | 同上 `:38` | F |
| B03 | pin `309cf58` 已实现选择器完整清单 | 同上 `:31-32,241-279` | F |
| B04 | per-user 句柄返回 `kAksNotFound = 0xe00002f0`（≠ #97 的码） | 同上 `:39,256-265` | F |
| B05 | 设备密钥 = `SHA-256("UniXNU AppleKeyStore v1" ‖ unique-chip-id)` | 同上 `:105-121` | F |
| B06 | 文件头自述"Keybag, passcode and reference-key operations stay unsupported" | 同上 `:7` | F |
| B07 | 上游 `origin/main` = `2051df3`，领先 **18** 提交 / **+5,860** 行 | `git rev-list --count 309cf58..origin/main`、`git diff --stat` | F |
| B08 | selector `84` = `aks_fv_owners_exist`，sub-op `17` = `kFvOpOwnersExist` | upstream main `:89,92,1078-1099` | F |
| B09 | selector `88/105` = `aks_change_secret_epilogue` | upstream main `:90,1191-1199` | F |
| B10 | selector `15` 显式拒绝 KEK-based 变更（"unsupported without hardware SEP"） | upstream main `:804-819` | F |
| B11 | 全部新选择器受 `keybagModeEnabled()` 门控，默认**关闭**，boot-arg `aks-keybag` | upstream main `:138-146` | F |
| B12 | `refKeyEnabled()` 在 macOS 上默认 **false**，boot-arg `aks-refkey` | upstream main `:180-192` | F |
| B13 | selector 43 **拒绝非对称 `kt != 0`**，返回 `0xe00002c7` | upstream `README.md`（origin/main） | F |
| B14 | 板侧未实现的 keybag 弱回调默认值为失效值（`now_seconds=0`、`write_slot=false`、`alloc_scratch=nullptr`、`copyin=EFAULT(14)`） | upstream main `:57,58-62,63-66,73-78` | F |
| B15 | main 新增 3 个 `weak_import` 声明（`:52,53,80`）；`309cf58` 为 **0** 个 | upstream main `:52,53,80` vs 309cf58 `:23-28` | F |
| B16 | 审计门禁止未定义弱导入、禁止 >512 B 栈帧 / `___chkstk_darwin` | `board/opd2515/scripts/driver_obj_audit.py:11-14,31,108,110-147` | F |
| B17 | `acm_fastsim=1` 选择 Apple 内置软件命令分发器，"does not provide SEP keys or hardware authentication" | `UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml:52-54` | F |
| B18 | `AppleCredentialManager` / `AppleFDEKeyStore` **已 prelink**；`AppleSEPManager` / `IOSlaveProcessor` **显式排除**；`AppleSEPKeyStore` 不在 roots | 同上 `:63` roots 列表 | F |
| B19 | 该 profile 的 `kernelcache_sha256` 与本仓 `pins/apple.lock.toml` 一致（profile 确实适用于 OPD2515） | `profile.toml:40` ↔ `pins/apple.lock.toml` | F |
| B20 | 真机 `AppleKeyStore` 的发布者是 `com.apple.driver.AppleSEPKeyStore` | 本机 `ioreg -r -c AppleKeyStore -l` | F |
| B21 | 真机 IORegistry 无 `KeyOperationsAvailable`；全树无读取方 | 本机 `ioreg -l \| grep -c` → 0；两树 grep | F |
| B22 | 真机 `AppleKeyStoreUserClient` 由 `keybagd`/`UserEventAgent`/`powerd`/`bluetoothd` 等持有（共 116 个实例） | 本机 `ioreg -r -c AppleKeyStore -l` | F |
| B23 | UniXNU@`27084ee` 把 `drivers/AppleKeyStoreState` 固定在 `309cf58` | `git ls-tree HEAD drivers/AppleKeyStoreState` | F |
| B24 | 本仓 `pins/` **未封存任何 UniXNU 侧 commit** | `ls pins/` → 仅 `apple.lock.toml` | F |
| B25 | #97 根因链 A（A1–A7） | §3.1 | **E1** |
| B26 | #114 根因链 B（B1–B7） | §3.2 | **E1** |
| B27 | 升 pin 将触发 `build-opd2515-drivers.py:2021-2022` 的 `require()` 失败，`:2024-2026` 仍通过 | 逐字比对 `state_check`（main 中 0 次）、`state_labels`（main 中 1 次）、`'case 31:'`（main 中 0 次） | F |
| B28 | 升 pin 将触发弱导入审计失败、很可能触发栈帧审计失败 | B15 + B16 推导 | **E0** |

## 附录 B · 本轮使用的只读取证命令（可复现）

```bash
# 解除盲区（在 UniXNU 工作树内，不进本仓）
cd /Users/mac/Project/UniXNU
git submodule update --init drivers/AppleKeyStoreState
cd drivers/AppleKeyStoreState
git fetch origin
git log --oneline origin/main | head -30
git rev-list --count 309cf58..origin/main          # -> 18
git diff --stat 309cf58 origin/main
git show origin/main:NativeKeyStoreEvents.cpp > /tmp/aks_main.cpp
grep -n 'case \|kSel\|default:' /tmp/aks_main.cpp

# acm_fastsim 的上游权威语义
sed -n '50,65p' /Users/mac/Project/UniXNU/profiles/os/macos-27.3-26C5035r/profile.toml

# 真机对照（真 Apple Silicon Mac）
ioreg -r -c AppleKeyStore -l -w 0 | head -40       # CFBundleIdentifier=com.apple.driver.AppleSEPKeyStore
ioreg -l -w 0 | grep -c KeyOperationsAvailable     # -> 0

# 构建期断言比对
grep -n 'require(' board/opd2515/scripts/build-opd2515-drivers.py | sed -n '1,20p'
grep -c '(int32_t)args->scalarInput\[0\] < -3' /tmp/aks_main.cpp   # -> 0（断言将失败）
grep -c 'case 31:' /tmp/aks_main.cpp                               # -> 0（断言仍通过）
```
