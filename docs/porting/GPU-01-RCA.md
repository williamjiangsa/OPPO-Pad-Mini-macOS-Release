# GPU-01 · Metal 初始化批量分配根因分析（静态部分）

> 阶段 2 · GPU 线任务 **GPU-01**（`docs/porting/PHASE2-PLAN.md`）。对应社区 Issue **#85**。
> **性质：纯静态只读分析，本轮不改任何代码。** 所有建议改动以说明或补丁文本形式留在本文内。
> 前置输入：[`GPU-PREP.md`](GPU-PREP.md)（工人 A）、[`FEATURE-GAP-MATRIX.md`](FEATURE-GAP-MATRIX.md) T7 节。
> **V6 真机取证未到**：凡依赖真机的论断一律进 **【待 V6】** 栏，不占用 F/E 等级。

| 项 | 值 |
|---|---|
| 调研人 | 工人 B（攻坚流） |
| 日期 | 2026-12-24 |
| 本仓基线 | `sh/orch/orch_my13vh8p_9vc3o9/B` @ `3e02614` |
| AdrenoMetal | `/Users/mac/Project/AdrenoMetal` @ `opd2515` / `c8365c7`（**只读**） |
| 本仓内核 | `board/opd2515/package/Opd2515AgxAccelerator.cpp`（5096 行，**只读**；工人 D 在该目录做 GPU-06） |
| UniXNU | `/Users/mac/Project/UniXNU` @ `27084ee`（工作树是 **C 的分支**，本轮观察到先后为 `opd2515-pipe2` → `opd2515-gpu04`）。**本文全程不切分支、不改工作树**，一律用 `git show opd2515:<path>` 读取；收尾复核 `git status --porcelain` 为空 |

---

## 零、证据等级约定与红线

### 0.1 等级（沿用 `.agents/skills/opd2515-rca/SKILL.md:23-26`）

| 记号 | 含义 |
|---|---|
| **F** | 可由 `file:line` 直接核验的静态事实（代码里确实这么写） |
| **E0** | 由读代码推导出的因果/数量主张，**未测量** |
| **E1/E2/E3** | 需要真机测量，本文**无一条达到** |
| **【待 V6】** | 必须由阶段 1 的 V6 真机取证回答的问题，本文只给配方 |

> `AGENTS.md:67`：未达 E2/E3 的猜测**严禁作为根因改码**。本文全部论断处于 F/E0，**因此 GPU-01 的产出只能作为 GPU-02 的设计输入与 V6 的取证脚本，不能直接落码。**

### 0.2 红线（GPU 线验收红线，原样重申）

1. **不得用限额掩盖问题。** 具体到本设备，以下三个开关**不得**被当作 #85 的修复：
   - `agx_own_cap_mb=<MB>`（内核每连接 owned 配额，`Opd2515AgxAccelerator.cpp:785-801`，默认 0=无限）
   - `tu-bo-cache-max-mb=` / `tu-bo-cache-max-bo-mb=`（Turnip BO 缓存字节上限，`NativeAdrenoMetalPlugin.mm:462-465`）
   它们的正当用途是**取证时制造可控拒绝以定位调用方**，不是修复。把配额调低只会把 `NoMemory` 推给某个倒霉进程，总量问题原样存在。
2. **不得释放在用资源。** `AGXBoView` 的生命周期契约（`Opd2515AgxBoHold.h:10-27`）要求 backing pages 在 **BO 槽位**与 **device_pager view** 两个引用都归零后才释放；任何"主动回收"都必须走 `agx_bo_hold_drop_*` + 延迟退休队列，**不得**绕过。
3. **诊断 ≠ 修复。** 本文定位到的分配点，在 V6 给出每 BO 尺寸直方图之前，都不构成"已知根因"。

---

## 一、执行摘要

1. **静态加总**无法解释 315–334 MiB。按当前 `opd2515` 分支的**默认开关**逐项清点（§4），Metal 设备创建路径上**仍然 eager** 的固定分配只剩 2 项（`Internal::ZeroSource`、`Internal::RingBlock`），其余三大件（staging 区、`memory::stock()` 预热、每类 reserve 预分配）**都已经默认关闭**。静态可确认的 eager 预算是**个位数 MiB 量级**，与 315 MiB 差两个数量级。**→ #85 的主体不是"初始化期批量预分配"。**

2. **算术本身就排除了"大池"假说**：315 MiB / 204 ≈ 1.54 MiB/BO。而 metal2vulkan 的池块尺寸档位是 **16 / 32 / 40 / 48 / 56 / 64 MiB**（`NativeBridgeMetalFrontend.mm:8143-8145` 的 `MK` 行注释，F），注释原文还写明"a pooled block grows from 4 to 64 MiB"。**~200 个 1.5 MiB 的 BO 在形状上与 m2v 池块不兼容**，故 m2v 池被静态排除出"主要质量来源"。剩下的只能是 **Turnip 自己的 BO**（命令流、着色器、它自己背的附件）——这正是 AdrenoMetal 遥测注释自己给出的归因法（`:8128-8131`，F）。

3. **找到了 1.53–1.54 MiB 粒度的确切来源**（GPU-PREP 在 AdrenoMetal 里搜不到是正确的——它不在那）：
   `UniXNU/patches/mesa/turnip-darwin-kmd.patch:813-822` 的 **`darwin_size_class()`**，把每个**可缓存** BO 的分配尺寸向上取整到"其下方 2 的幂的四分之一"。在 1–2 MiB 区间，档位恰好是 **1.00 / 1.25 / **1.50** / 1.75 / 2.00 MiB**。**1.5 MiB（1,572,864 B）是一个精确档位**，吸收所有 (1.25, 1.50] MiB 的请求。内核侧**不做任何尺寸取整**（只 `round_page_64`，F，§6.2），所以粒度一定来自这里。

4. **但平均值不能定案。** 均值 1.53/1.54 既可能是"绝大多数落在 1.5 MiB 档"，也可能是"一半 1.0 + 一半 2.0"。**只有尺寸直方图能区分**，而现有内核行**恰好缺这一项**（§9.2）。这是 GPU-01 唯一真正的仪器缺口。

5. **一个必须先澄清的测量歧义（F，影响整个根因框架）**：内核有两条客户端行，`subs` 的语义**不同**——
   - `usbconDump()` → `[agx]` 行：`subs = c->submits_`（**生命周期**累计，`:1788`）
   - `renderRows()` → `icerender:` 行：`subs = c->submits_ - c->rSubs_`（**窗口内**，每窗口清零，`:1656`）
   
   若 #85 的"0 次 GPU 提交"取自 `icerender:`，它只说明"**本窗口没提交**"，不说明"从未提交"。那样根因就从"初始化期预分配"变成"**渲染过后不回收**"——这与一加 0031 补丁引用的现场完全一致（"十九个 GPU 进程持有 GPU 内存……每个进程缓存或已释放的东西都留着"）。**V6 必须用 `[agx]` 行而不是 `icerender:` 行来区分这两者。**

6. **AGXBoView ≠ BO**（F）：view 只在**首次 `mBoCpuMap`** 时创建（`Opd2515AgxAccelerator.cpp:3113-3114`），且 import 永远没有 view（`:3108`）。所以 "204–218 个 AGXBoView" = **204–218 个被 CPU 映射过的 owned BO**，不等于该客户端的 BO 总数。#85 用它作分母算出的 1.54 MiB/BO 因此是一个**上界而非均值**（`own_bytes_` 还包含没被映射的 owned BO）。现成的 `icerender:` 行其实**已经分别打印了 `viewed` 字节与 `own` 字节**（`:1687`、`:1716-1717`），V6 取这两个数即可消除该歧义。

7. **好消息：取证仪器全部现成，零改码。** `diag=1`（→ `SHENG_DIAG=1`）打开 `MEM2`/`RT2` 行，其中 **`RT2 alloc-bytes texture/block/ring/stage`**（`:8120-8121`）正是本任务要的"池/环/staging 各多大"；`tu-debug=bos` 打开 Turnip 自己的按名字 BO 统计；`icerender=`/`icemem=` 给内核侧。完整配方见 §9.1。

8. **坏消息：三条遥测行已经静默失效**（F，§9.3）。`MEM` / `MK` / `MKb` / `MKc` / `ML` 五行依赖 `nmb_device_memory_counts` / `nmb_device_memory_kinds`，而这两个导出在当前 Rust 侧**无条件返回错误**（`bridge/NativeMetalObjects.rs:407-430`："runtime-v1 statistics schema is unavailable"），经 `guard(false, …)`（`:59-65`）变成 `false` → **行被跳过，不报错也不留痕**。所以"BO 按尺寸分档"这条线索在用户态**也**断了。这是一个独立于 #85 的可观测性回归，应单独记一条。

---

## 二、调研边界与资料可得性

| 资料 | 状态 | 影响 |
|---|---|---|
| `AdrenoMetal` `opd2515` 全树 | ✅ 完整 | 前端、插件 boot-arg、`bridge/patches/*` 构成本文主要 **F** |
| `Opd2515AgxAccelerator.cpp` / `Opd2515AgxBoHold.h` | ✅ 完整（只读） | 内核侧分配/生命周期的 **F** |
| `UniXNU/patches/mesa/turnip-*.patch`（37 个） | ✅ 完整（经 `git show opd2515:`） | `darwin_size_class` 等 **F** |
| **`crates/metal2vulkan-runtime` 源码** | ❌ **不可得**（本机只有 `bridge/patches/*.patch`，仓里无 crate；`onepluspad-2pro-macos/pins/metal2vulkan.lock.toml` 只有 pin） | `enum Internal` 全集、`ZeroSource`/`RingBlock` 的尺寸、描述符数组的每描述符字节数**读不到** |
| **Mesa / Turnip 源码树** | ❌ **不可得**（UniXNU 只存补丁，无 mesa 子模块；全机无 mesa checkout） | `tu_device_init` 的设备级 BO 清单、A7xx 每描述符字节数**读不到** |
| 真机 `gpu agx` / `icerender` / `MEM2` 输出 | ❌ 本轮未接触真机 | **本文无 E1/E2/E3** |

> **给指挥部的动作项（不在我的可改文件范围）**：
> 1. 构建机上补齐 `crates/metal2vulkan-runtime` 与 Mesa 源码（或至少 `src/freedreno/vulkan/tu_device.cc` + `src/freedreno/vulkan/tu_knl_darwin.cc` 应用补丁后的产物），否则 §4 的"未知尺寸"两项永远停在 E0。
> 2. 本仓 `pins/` 目前**只封存 Apple 侧**，没有 AdrenoMetal / UniXNU / metal2vulkan 的 commit 锁（一加仓有 `pins/metal2vulkan.lock.toml` 可直接借鉴）。阶段 0 的 S0-1 应补齐——否则 #85 的可复现性本身不确定。

---

## 三、分配链路全景

```
  应用 / WindowServer
        │ MTLCreateSystemDefaultDevice → _MTLAddDevice(plugin)
        ▼
  ① AdrenoMetal 前端  NativeBridgeMetalFrontend.mm
        │  native_bridge_metal_open  :7449
        │   · configureShaderDiskCache（磁盘，非 GPU 内存）      :7459
        │   · nmb_device_open_with_worker_start                  :7471
        │   · objc_allocateClassPair + [cls new]（纯 ObjC）       :7557-7574
        │  → 本层自身不分配 GPU 内存
        ▼
  ② metal2vulkan-runtime（Rust，crate 源码不可得；只有 bridge/patches/*）
        │  Pool::new  →  asked: [true; INTERNALS]
        │               「设备的固定尺寸内部件：block-maker 线程的第一批活」
        │   · Internal::StagingRegion  REGION_LEN = 4 MiB   ← lazy_staging 已关
        │   · Internal::ZeroSource     尺寸未知             ← 仍 eager
        │   · Internal::RingBlock      尺寸未知             ← 仍 eager
        │   · memory::stock(core)      预热                 ← trim_reserves 已关
        │   · 每 MemoryClass 的 reserve 预分配（4 MiB 单位） ← 出生即 suppressed
        │  池块尺寸档位：16/32/40/48/56/64 MiB（与 1.5 MiB 指纹不兼容）
        ▼
  ③ Turnip（Vulkan，Mesa 源码不可得；只有 UniXNU/patches/mesa/*）
        │  tu_physical_device_init / tu_device_init 的设备级 BO  ← 清单不可得
        │  描述符"identity set"数组（floor.rs / link.rs 的 6 个常量决定元素数）
        │  darwin_bo_init → darwin_size_class(size)  ← **1.5 MiB 档位在这里**
        │  darwin BO cache（按尺寸档缓存已释放 BO，无字节/条目上限）
        ▼
  ④ 内核 AGX  Opd2515AgxAccelerator.cpp
        │  mount(): IONewZero(AGXBo, 64)  :1907-1908   ← 唯一的"开连接即分配"
        │  mBoAlloc: 纯按需，只 round_page_64，**零取整零池零缓存**
        │  mBoCpuMap: 首次才造 AGXBoView  :3113-3114
```

---

## 四、① 分配清单（file:line + 大小 + 触发时机 + 当前默认）

> 口径：**一个不执行任何 GPU 运算的客户端连接 Metal 设备时**，静态可确认会发生的分配。
> "当前默认"一列按 `AdrenoMetal@c8365c7` 的 `NativeAdrenoMetalPlugin.mm` 实际 `setenv` 结果判定（F）。

### 4.1 内核侧（本仓，只读核验）

| # | 分配 | 位置 | 大小 | 触发时机 | 等级 |
|---|---|---|---|---|---|
| K1 | `AGXBo` 槽位表 | `Opd2515AgxAccelerator.cpp:1907-1908` `IONewZero(AGXBo, 64)` | 64 × `sizeof(AGXBo)`。结构体 `:1047-1070`（5×u64 + 3 指针 + 2×u32 + 布尔若干 + meta 缓冲）→ **约 10 KB**（沿用 FEATURE-GAP-MATRIX T7 的 E2 结论） | `AGXDeviceUserClient::mount()`，即 `IOServiceOpen` | F |
| K2 | GPU 地址空间（ASID） | `:1904` `gpu_->space_create(&space_)` | 无 DRAM 占用（页表按需） | 同上 | F |
| K3 | 槽位表翻倍 | `:1967-1986` `slot()` | `2 × cap_ × sizeof(AGXBo)`，上限 `cap_ < 0x100000` | 第 65 个 BO 起，**按需** | F |
| — | **内核侧 eager 合计** | — | **≈ 10 KB** | — | **F** |

**内核侧已被排除（F，本轮复核通过）**：`mBoAlloc`（`:2556-2640+`）只校验 `(bytes & 4095) == 0`、`round_page_64`，**无尺寸档、无池、无 free list、无预热**；全文 `pool`/`freelist`/`prewarm` 零命中。与 FEATURE-GAP-MATRIX T7 的结论一致。

### 4.2 AdrenoMetal 前端侧

| # | 分配 | 位置 | 大小 | 触发时机 | 当前默认 | 等级 |
|---|---|---|---|---|---|---|
| A1 | `MTLCodeGen` 服务槽池 | `NativeBridgeMetalFrontend.mm:965-979` `kCodeGenPoolSize = 4`，`NBCodeGenSlot { std::mutex; void *service; }` | **结构体本身 ~数百字节**。4 个 `MTLCodeGenServiceCreate` 句柄（`:1065` `dlsym`）各自 mmap Apple 的 Metal 编译器 | **懒创建**：`:1119-1122` 在 `createMu` 下按需取槽；只有真正编译着色器时才建 service | 开 | F |
| A2 | 着色器磁盘缓存 | `:7459` `configureShaderDiskCache(cache, …)` | **磁盘**，不是 GPU BO | 设备 open | 开 | F |
| A3 | ObjC 设备类合成 | `:7557-7574` `objc_allocateClassPair` + `[cls new]` | ObjC 对象，**零 GPU 内存** | 设备 open | — | F |
| A4 | 帧追踪缓冲 | `:617` `kFramesTraceCap = 64 << 20` | 64 MiB **上限**（非预分配） | 仅 `gpu-trace=1` | **关** | F |
| A5 | 沙盒着色器包条目上限 | `bridge/patches/0098-adreno-sandbox-metal-cache.patch` `PACK_MAX_ENTRY: 16 << 20` | 单条目 16 MiB **cap** | 着色器缓存写入 | 开 | F |
| A6 | 小 buffer 竞技场 granule | `bridge/NativeMetalBufferArena.rs:6` `GRANULE = 64 << 10` | 64 KiB/chunk，**按需** | 第一次建小 buffer | 开 | F |

**结论（F）**：**AdrenoMetal 前端在"开设备但不渲染"时不分配任何 GPU 内存。** `GPU-PREP.md:31` 把 4 槽 MTLCodeGen 列为 GPU-01 主题是对的——但它是**编译并发度**而非**内存**，且是懒创建。**本文据此把"4 槽 MTLCodeGen 导致内存预占"这一嫌疑降级为：与 #85 的 1.5 MiB×200 质量无关（E0，可由 V6 的 `RT2` 行证伪/证实）。** 它仍然是 CPU/编译延迟与 wired 编译器映射的嫌疑，归 GPU-01 的另一条线。

### 4.3 metal2vulkan-runtime 侧（**本任务的核心**）

`Pool::new` 的注释原文（`bridge/patches/0012-runtime-m6-wired-memory-reclaim.patch:159-161`，F）：

> `// The device's fixed-size internals: the block-maker thread's first work.`
> `asked: [true; INTERNALS],`

即**设备创建时把所有 `INTERNALS` 个固定尺寸内部件一次性排队交给 `m2v-blocks` 线程分配**。`lazy_staging` 只摘掉其中一个：

```rust
let mut asked = [true; INTERNALS];
if policy.lazy_staging {
    asked[Internal::StagingRegion.index()] = false;     // 0012 patch :146-148
}
```

同补丁自带的单测把内部件枚举暴露了出来（`0012:437-439` / `:452-454`，F）：

```rust
assert!(pool_default.lock().asked[Internal::StagingRegion.index()]);
assert!(pool_default.lock().asked[Internal::ZeroSource.index()]);
assert!(pool_default.lock().asked[Internal::RingBlock.index()]);
// lazy_staging 开启后：
assert!(!state.asked[Internal::StagingRegion.index()]);
assert!( state.asked[Internal::ZeroSource.index()]);   // ← 仍 eager
assert!( state.asked[Internal::RingBlock.index()]);    // ← 仍 eager
```

| # | 分配 | 位置 | 大小 | 触发时机 | 当前默认 | 等级 |
|---|---|---|---|---|---|---|
| M1 | **`Internal::StagingRegion`** | `staging.rs` `REGION_LEN`，经 `bridge/patches/0014:116-117` 由 `16 << 20` 收紧为 **`4 << 20`** | **4 MiB** | 原为设备创建时 eager | **已延迟**：`m2v-lazy-staging` 默认 ON（`NativeAdrenoMetalPlugin.mm:451-452` `setenv(METAL2VULKAN_LAZY_STAGING,"1")`） | F |
| M2 | **`Internal::ZeroSource`** | `memory.rs` `enum Internal`（**源码不可得**） | **未知** | 设备创建 | **仍 eager** | F（存在性）/ 【待源码】（尺寸） |
| M3 | **`Internal::RingBlock`** | 同上 | **未知** | 设备创建 | **仍 eager** | F（存在性）/ 【待源码】（尺寸） |
| M4 | `INTERNALS` 中的其余项 | 同上 | **未知，项数也未知** | 设备创建 | 仍 eager | 【待源码】 |
| M5 | `memory::stock(core)` 预热 | `0012:62-69`（`device.rs`） | 未知 | 设备创建 | **已跳过**：`skip_eager_stock = pool_policy.trim_reserves`，而 `m2v-trim-reserves` 默认 ON（`Plugin:453-454`） | F |
| M6 | 每 `MemoryClass` 的 reserve 预分配 | `0012:135-136,158`；单位 `memory.rs ALLOCATION_LEN`，经 `0014:60-61` 由 `16 << 20` 收紧为 **`4 << 20`** | **4 MiB × 2 类（Private/Shared）= 8 MiB** | 原为 block-maker "ahead-of-need" 预填 | **出生即抑制**：`reserve_suppressed: [policy.trim_reserves, policy.trim_reserves]` → `[true, true]` | F |
| M7 | reserve 低水位 | `device.rs` / `memory.rs` `reserve_low_water_bytes`，经 `0014:9-10,69-70` 由 `4` → **`1 << 20`** | 1 MiB 阈值（非分配） | — | 开 | F |
| M8 | 池块（`Allocation`） | `ALLOCATION_LEN = 4 MiB` 起，档位 **16/32/40/48/56/64 MiB**（`NativeBridgeMetalFrontend.mm:8143-8145` 注释） | 4 → 64 MiB，**按需增长** | 第一次 `take` | 开 | F |
| M9 | identity 描述符数组 | `0014` 改过的 6 个常量：`floor.rs TEXTURES 65,536→16,384`、`LEVEL_ELEMENTS 65,536→4,096`、`LEVEL_RUN 16`、`SAMPLERS 4,000→2,000`、`SAMPLER_VARIANTS 4,000→2,000`；`pipeline/link.rs IDENTITY_TEXTURES 65,536→16,384`、`IDENTITY_SAMPLERS 4,000→2,000` | **= 元素数 × Turnip A7xx 每描述符字节数**，后者**不可得** | 第一次建管线/描述符集（**不是** 0 运算的客户端） | 开 | F（常量）/ 【待源码】（字节数） |

**metal2vulkan 侧小结（E0）**：当前默认下，**三件最大的 eager 分配（M1 staging 4 MiB、M5 stock、M6 reserve 2×4 MiB）都已关闭**。静态上仍 eager 的只剩 **M2 `ZeroSource` + M3 `RingBlock` + M4 未知项**。按"fixed-size internals"的命名与用途（零填充源、环形缓冲），其量级大概率在 **单 MiB 到十几 MiB** 之间，**不可能构成 315 MiB 的主体**。

### 4.4 Turnip 侧

| # | 分配 | 位置 | 大小 | 触发时机 | 等级 |
|---|---|---|---|---|---|
| T1 | `tu_physical_device_init` + `tu_device_init` 的设备级 BO（global BO、scratch、border color、命令流首块等） | **Mesa 源码不可得** | **未知** | 设备创建 | 【待源码】+【待 V6】 |
| T2 | 探测期连接 | `turnip-darwin-runtime-capabilities.patch`：`tu_physical_device_init` 后连打两次 `NativeAdrenoMethodGetTimestamp`，随后 `dw_close_connection()` | 零 BO | 枚举期 | F |
| T3 | **darwin BO 缓存** | `turnip-darwin-kmd.patch:347-353` | **"No byte or entry limit"**（补丁注释原文）。只在内存压力/分配失败时整体 flush | BO 释放时入缓存 | F |
| T4 | BO 分配尺寸取整 | `turnip-darwin-kmd.patch:813-822` `darwin_size_class()`，调用点 `:1053` | 见 §6 | 每次 `darwin_bo_init`（可缓存者） | F |

**T3 是本文认为最值得怀疑的一项（E0）**：缓存**没有字节上限也没有条目上限**，只靠 ① `DISPATCH_SOURCE_TYPE_MEMORYPRESSURE` ② 分配失败 两个信号清空。而 FEATURE-GAP-MATRIX T7 已经给出核心洞察：**显存是 wired 系统内存时 macOS 的 memory pressure 阈值根本不触发**。二者相乘的后果正是 #85 的形状：**渲染过的进程把 BO 全留在缓存里，外界没有任何信号能让它吐出来**。`TU_DARWIN_BO_CACHE_IDLE_TRIM=1`（`Plugin:460-461`，默认 ON）是现有的缓解，其有效性**必须由 V6 的 `TUC` 行验证**。

### 4.5 加总：能否解释 315–334 MiB？

| 层 | 当前默认下的静态 eager 预算 |
|---|---|
| 内核（K1+K2） | ≈ 10 KB |
| AdrenoMetal 前端 | **0**（GPU 内存） |
| metal2vulkan（M2+M3+M4） | **未知，量级估计单 MiB ~ 十几 MiB** |
| Turnip（T1） | **未知** |
| **合计** | **远不足 315 MiB** |

**结论（E0，但论证强度高）**：
**"一个不执行 GPU 运算的客户端连接时的 eager 分配"无法解释 315–334 MiB。** 三条独立证据互相印证：

1. **形状不符**：1.54 MiB × 204 的分布与 m2v 池块档位（16–64 MiB）不兼容（§1.2）。
2. **开关已关**：三件最大的 eager 分配已默认关闭（§4.3）。
3. **语义歧义**："0 次提交"若取自 `icerender:` 则只是"本窗口没提交"（§1.5）。

**因此 GPU-01 的根因框架应从「初始化期批量预分配」改为「渲染后不回收 + 无上限缓存 + 压力信号对 wired 内存无效」**，而"是否还有初始化期的残余预分配"降为次要问题（由 `RT2 alloc-bytes` 一行即可量化）。

> ⚠️ **这是一个 E0 级的框架性重判，不是定案。** 它的证伪条件很明确：若 V6 在一个**生命周期 `subs == 0`**（用 `[agx]` 行而非 `icerender:` 行确认）的客户端上仍观测到 315 MiB，则本节结论被推翻，必须回到"存在未被静态发现的 eager 分配"这条路，并优先补齐 §2 的两项源码缺口。

---

## 五、哪些可以延迟（GPU-02 设计输入）

### 5.1 已经存在的延迟机制（可直接复用的模式）

`0012` 补丁已经把"延迟某个固定内部件"这件事做成了**一行一个**的模式：

```rust
// crates/metal2vulkan-runtime/src/memory.rs  (Pool::new)
let mut asked = [true; INTERNALS];
if policy.lazy_staging {
    asked[Internal::StagingRegion.index()] = false;
}
```

配套的首次使用物化路径（`make_staging_region` 串行化）也已经在同一补丁里验证过。**GPU-02 不需要发明新架构，只需把同一模式套到其余内部件上。**

### 5.2 建议延迟的项（按收益/风险排序）

| 优先级 | 项 | 改动点 | 做法 | 风险 | 前置 |
|---|---|---|---|---|---|
| **1** | `Internal::RingBlock` | `crates/metal2vulkan-runtime/src/memory.rs` `Pool::new`（**新建 `bridge/patches/00NN-runtime-lazy-internals.patch`**） | 新增 `PoolPolicy::lazy_internals`，`if policy.lazy_internals { asked[Internal::RingBlock.index()] = false; }`；环块在第一次提交时物化 | **中**：环块很可能在第一次提交的关键路径上，延迟会把分配延迟计入首帧 | 先用 `RT2 alloc-bytes ring` 量化它到底多大（§9.1） |
| **2** | `Internal::ZeroSource` | 同上 | 同模式；零源在第一次需要"零填充"时物化 | **低**：零填充不在稳态热路径 | 同上 |
| **3** | `INTERNALS` 其余项 | 同上 | 逐项评估 | — | **先要拿到 `enum Internal` 全集**（§2 动作项 1） |
| **4** | identity 描述符数组（M9） | `floor.rs` / `pipeline/link.rs` 六个常量 | **不是延迟而是分级**：按进程角色给两档（WindowServer/渲染服务用大档，普通 app 用小档），用环境变量选择 | **高**：常量是 ABI 的一部分（`IDENTITY_TEXTURES` 有 `is_power_of_two` 静态断言，`0014:144`），且 resource-ID 掩码依赖它 | 必须先证明描述符数组确实是质量来源（V6 直方图） |
| **5** | Turnip 设备级 BO（T1） | Mesa `tu_device.cc` | 逐项评估哪些能推迟到首次使用 | — | **源码不可得** |

### 5.3 明确**不建议**动的项

| 项 | 理由 |
|---|---|
| 内核 `IONewZero(AGXBo, 64)`（K1） | 10 KB，延迟它毫无收益且会在 `mBoAlloc` 热路径引入分配失败分支 |
| `kCodeGenPoolSize = 4`（A1） | 已是懒创建；调小只会降低着色器编译并发度，不省内存 |
| 把 `TU_DARWIN_BO_CACHE_MAX_MB` 调低当修复 | **违反红线 1**。正当用途仅限取证 |
| 给 `agx_own_cap_mb` 设非零默认值 | **违反红线 1**。它是"配额止血带"，不是回收机制 |

### 5.4 回收侧（与 GPU-02 并行，属 GPU-03/04/05）

本文静态定位到的真正杠杆是 **T3 的"无上限缓存 + 无效压力信号"**。现有可用件：
- `nmb_device_release_kept_memory` / `nmb_device_purge*`（`bridge/NativeMetalObjects.rs:557-589`，前端 `:1629-1674`）
- `tu_darwin_bo_cache_trim(max_age_s)`（`turnip-darwin-bo-cache-trim.patch:159-161`，前端经 `dlsym` 调用）
- `watchImportPressure` → `native_bridge_metal_relieve_memory`（前端 `:1698-1712`）

一加 0031 的 `org.erhai.sm8750.gpu-reclaim` 跨进程广播在 AdrenoMetal 树内**不存在**（GPU-PREP 已核实），这与本文结论一致：**缺的正是"有人能主动叫所有进程吐出来"的那个信号**。

---

## 六、② 1.53–1.54 MiB 分配粒度的来源常量

### 6.1 找到了：`darwin_size_class()`（F）

`UniXNU/patches/mesa/turnip-darwin-kmd.patch:813-822`（应用到 `src/freedreno/vulkan/tu_knl_darwin.cc`）：

```c
/* The size class of an allocation: a multiple of 4 KiB, then of a quarter of the power of two below it (at most 12.5 % over). */
static uint64_t
darwin_size_class(uint64_t size)
{
   size = (size + 4095) & ~(uint64_t)4095;
   if (size <= 16384)
      return size;
   const uint64_t step = ((uint64_t)1 << (63 - __builtin_clzll(size - 1))) / 4;
   return (size + step - 1) / step * step;
}
```

调用点（`:1053`，F）：
```c
uint64_t alloc_size = cacheable ? darwin_size_class(size) : size;
```
其中 `cacheable = cache_enabled && !(flags & TU_BO_ALLOC_REPLAYABLE) && !lazy_vma`（`:1049`）。
→ **取整只作用于"可进缓存"的 BO**；replayable（客户端指定地址）与 lazy/sparse BO 按原尺寸分配。

### 6.2 1–2 MiB 区间的档位（F，纯算术）

对 `size ∈ (2^k, 2^(k+1)]`：`63 - clzll(size-1) = k`，`step = 2^(k-2)`。于是 k=20 时：

| 档位 | 字节 | 吸收的请求区间 |
|---|---|---|
| 1.00 MiB | 1,048,576 | （恰好 1 MiB） |
| 1.25 MiB | 1,310,720 | (1.00, 1.25] MiB |
| **1.50 MiB** | **1,572,864** | **(1.25, 1.50] MiB** |
| 1.75 MiB | 1,835,008 | (1.50, 1.75] MiB |
| 2.00 MiB | 2,097,152 | (1.75, 2.00] MiB |

**1.5 MiB 是一个精确档位。** 这解释了为什么 `GPU-PREP.md:99` 在 AdrenoMetal 里 `rg '1572864|0x180000'` 搜不到常量——**它是算出来的，而且算它的代码在 Turnip，不在 AdrenoMetal**。

**内核侧确认不参与取整（F）**：`mBoAlloc`（`Opd2515AgxAccelerator.cpp:2561-2563`）要求 `(a->bytes & 4095) == 0`，之后只做 `round_page_64(a->bytes)`；**全文无任何尺寸档位逻辑**。所以粒度必然来自用户态。

### 6.3 一处注释与算术不符（F，文档瑕疵，非 bug）

注释写 "at most 12.5 % over"，但按上式，**二进制区间底部的最坏开销约 25%**：
- `size = 1 MiB + 4 KiB = 1,052,672` → `step = 262,144` → `ceil(1,052,672/262,144) = 5` → **1,310,720**（1.25 MiB）→ 开销 **+24.5%**。

12.5% 更接近**区间内的平均**开销，而非上界。
**影响**：315 MiB 里有多少是纯取整浪费，取决于请求尺寸的真实分布——若请求集中在区间底部，浪费可达 ~20%（约 60 MiB）；若均匀分布则约 12%（约 38 MiB）。**这是 V6 直方图能直接回答的第二个问题。** 建议顺手把注释改成 "at most 25 % over (about 12.5 % on average)"（改动点在 UniXNU 的补丁文本，不在本仓）。

### 6.4 为什么"均值 1.53–1.54"仍然不能定案（E0）

均值 1.532–1.544 MiB 与下列至少两种分布都相容：

| 假说 | 构成 | 均值 |
|---|---|---|
| H-A「集中在 1.5 档」 | 190 × 1.5 MiB + 14 × ~2.2 MiB | 1.548 |
| H-B「双峰」 | 102 × 1.0 MiB + 102 × 2.0 MiB | 1.500 |
| H-C「宽分布」 | 1.0/1.25/1.5/1.75/2.0 各约 1/5 + 少量大块 | ~1.5 |

**均值本身无法区分**，而三者指向完全不同的调用方。**→ 必须要直方图。** 一加已经踩过同一个坑并给出了做法（`NativeAdrenoUserClient.h:66-72`，5 档：<1 MiB / 1–16 / 16–64 / ≥64 / imports），其动机注释原文："WindowServer 持有 1.2 GiB 自有 BO，而没有任何东西说明它们是什么"。**本设备需要的是更细的档**（至少要能分开 1.0/1.25/1.5/1.75/2.0），见 §9.2。

---

## 七、③ UniXNU turnip 补丁对分配行为的影响

> 读取方式：`git -C /Users/mac/Project/UniXNU show opd2515:patches/mesa/<name>.patch`（**未切分支**，C 的 `opd2515-pipe2` 工作树未受影响）。

### 7.1 `turnip-darwin-kmd.patch`（1,952 行）—— 决定性

| 机制 | 位置 | 对分配行为的影响 | 等级 |
|---|---|---|---|
| **BO 尺寸档位** | `:813-822` `darwin_size_class`，调用 `:1053` | **1.53–1.54 MiB 指纹的唯一来源**（§6） | **F** |
| **BO 缓存无上限** | `:347-353` 注释："**No byte or entry limit**"；只在 ① memorypressure（warning/critical）② 分配或 GPU 地址范围取不到 时整体 flush | **#85 的首要嫌疑机制**：wired 内存不触发 macOS 压力阈值 ⇒ 第一个信号永不来；第二个信号只在**自己**分配失败时触发，**对别的进程无效** | F（机制）/ E0（归因） |
| 缓存键 | `:1061` `darwin_cache_get(retire, alloc_size, read_only, INTERNAL_RESOURCE, &hit)` | 按 (尺寸档, 只读, 是否内部资源) 命中；命中则**整个保留**（kernel handle + GPU 映射 + CPU lease） | F |
| 内部资源清零 | `:1070-1071` 命中且 `TU_BO_ALLOC_INTERNAL_RESOURCE` 时 `memset(cached_mapping, 0, size)` | 复用时按**请求尺寸**清零，而非档位尺寸 → **档位尾部的残留字节不清零**（对 app 内存走"不复用"分支，故非安全问题；但对 internal 资源意味着尾部可能带旧内容，仅内核内部可见） | F |
| GPU 地址空间红黑树 | `:365-377` 双 rb_tree（by_address / by_size） | 分配/释放/合并 O(log n)，替代原先 O(n) 链表 | F |
| 关闭开关 | `:1047-1048` `TU_DARWIN_BO_CACHE`（默认 **true**） | `=0` 可让每次 free 都回内核 —— **取证用**（能直接量出缓存吃掉多少） | F |
| `maxSamplerAllocationCount` | `:91` `64 * 1024` | 上报能力值，非分配 | F |
| host import | `:139-144,193-204,1202` `bo_init_host` / `tu_bo_init_host` | 导入客户端自有页，**内核侧永不计入 own_bytes_**（`Opd2515AgxAccelerator.cpp:1388-1389`） | F |

### 7.2 `turnip-darwin-runtime-capabilities.patch`（40 行）

| 改动 | 对分配行为的影响 | 等级 |
|---|---|---|
| `has_cached_coherent_memory` 的来源从 `info->flags & NativeAdrenoDeviceCachedCoherent` 改为 `dw.params.flags & NativeAdrenoParamsOwnedCoherent`，注释："The CPU view and the kernel's owned mappings must use the same ABI contract." | **不改尺寸，改属性**：它决定 Vulkan 是否暴露 cached-coherent 内存类型，进而决定内核把 owned BO 的页做成 **write-back（IO-coherent，`cc=1`）还是 write-combine**（`Opd2515AgxAccelerator.cpp:2615-2620`）。影响的是**每页的缓存维护开销与 `agx_zero_and_push_phys` 是否 push**，不是字节数 | **F** |
| `KHR/EXT_calibrated_timestamps` 按两次 `GetTimestamp` 的实际结果上报 | 纯能力上报，零分配 | F |
| `SHENG_DIAG=1` 时 `mesa_logi("NativeAdreno contract: device_flags=… params_flags=… cached_coherent=… ticks=…")` | **V6 可用的一行自检**：确认 ABI 契约与 cc 模式 | F |

**结论（F）**：`runtime-capabilities` 对 #85 的**字节数无直接影响**；但它决定 `cc` 模式，而 `cc` 模式决定内核 `mBoAlloc` 走哪条分支（`iceagx_cc`），**因此在 V6 做 A/B 时必须记录它**，否则两次测量的前置条件不一致（RCA 门禁的"precondition consistency"）。

### 7.3 `turnip-darwin-bo-cache-trim.patch`（248 行）

| 机制 | 位置 | 影响 | 等级 |
|---|---|---|---|
| `TU_DARWIN_BO_CACHE_MAX_MB` / `..._MAX_BO_MB` 字节上限 | `:38` `darwin_env_mb_to_bytes` | **给 T3 补上了上限**——但默认**不设**（env 未设则无限）。插件只在 boot-arg 给值时才 `setenv`（`Plugin:462-465`） | F |
| `TU_DARWIN_BO_CACHE_IDLE_TRIM`（代码内默认 **false**，`:45`） | `debug_get_bool_option(..., false)` | **插件把它强制设为 1**（`Plugin:460-461`），所以本设备上默认 ON | F |
| `tu_darwin_bo_cache_trim(max_age_s)` 导出 | `:159-180`；`max_age_s == 0` 为全清 | AdrenoMetal 经 `dlsym` 调用（前端 `:1650-1661`） | F |
| `tu_darwin_bo_cache_stats(uint64_t out[8])` 导出 | `:51-67` | → 前端 `TUC` 行（look/hit/put/evict/flush）+ `MEM` 行的 `tuc` 字段 | F |

**结论（E0）**：缓存的**老化回收路径是通的**（默认 ON），**字节上限路径默认关闭**。因此 #85 若仍复现，优先怀疑"老化阈值不够激进"或"老化定时器在进程空闲时不跑"，而**不是**"没有回收机制"。**这正是 GPU-04 的落点**，且 V6 的 `TUC` 行（evict/flush 计数）能一眼看出老化有没有在工作。

### 7.4 其余 34 个 mesa 补丁

逐一核对文件名与主题后，**与"0 运算客户端的分配量"相关的只有上述三个**。其余分属渲染模式（`render-mode-*`、`gmem-*`）、编译/缓存（`graphics-cache-feedback`、`shaders-shared-across-pipeline-caches`、`builtin-shader-pack`）、提交路径（`submit-cuts`、`timeline-wait-many`、`obs3-submit-manifest`）、诊断（`frame-diagnostics`、`phase1-observation`）与 ir3 编译器。**其中 `turnip-transient-attachments-in-gmem.patch` 与 `turnip-render-mode-for-attachment-memory.patch` 影响的是"附件是否需要 DRAM 背书"**，属 #85 的**次级**线索（渲染过后的驻留量），列为 GPU-05 输入，不在 GPU-01 本轮范围。

---

## 八、对 GPU-PREP 的两处补强

| GPU-PREP 结论 | 本文补强 |
|---|---|
| `:111`「AdrenoMetal 树内无与 1.53–1.54 MiB/BO 直接对应的常量；BO 尺寸指纹很可能在内核 AGX 分配路径」 | **前半句正确，后半句需更正（F）**：内核 `mBoAlloc` 只 `round_page_64`，**无任何尺寸档位**。指纹来源是 **Turnip 的 `darwin_size_class()`**（`UniXNU/patches/mesa/turnip-darwin-kmd.patch:813-822`），既不在 AdrenoMetal 也不在内核 |
| `:31`「4 槽 MTLCodeGen 并发池」列为 GPU-01 内存主题 | **降级（F）**：`NBCodeGenSlot` 只含 `std::mutex + void *service`，且 service 为**懒创建**（`:1119-1122`）。与 1.5 MiB×200 的质量无关。它仍是**编译延迟/编译器 wired 映射**的嫌疑，但应与内存线分开记账 |

---

## 九、【待 V6】证据缺口与取证配方

### 9.1 零改码取证配方（全部用现成 boot-arg / env）

| 步 | 动作 | 产出 | 回答什么 |
|---|---|---|---|
| **V6-1** | boot-arg **`diag=1`**（`NativeAdrenoMetalPlugin.mm:526-527` → `SHENG_DIAG=1`） | 前端每周期打印 `MEM2`（6 行）+ `RT2`（6 行）+ `TUC`（1 行） | **本任务 ① 的定量答案**：`RT2 alloc-bytes texture/block/**ring**/**stage**`（`:8120-8121`）直接给出环块与 staging 的字节数；`MEM2 reserve=/idle=`（`:8106`）给出 reserve 与空闲块；`MEM2 tex_block=/held=`（`:8108`）给出纹理块 |
| **V6-2** | boot-arg **`tu-debug=bos`**（`Plugin:391-400`；也可写 `/private/var/ngpu/tu_debug`，`:385-388`） | Mesa 的 `tu_debug_bos` 按**名字**统计 BO（`turnip-darwin-kmd.patch:1130` `name = tu_debug_bos_add(dev, size, name)`） | **哪一类 BO 占了 315 MiB**——这是绕开"Mesa 源码不可得"的唯一现成手段 |
| **V6-3** | boot-arg **`icerender=<s>`**（`Opd2515AgxAccelerator.cpp:1593-1740`） | 对持有 ≥32 MiB 的**安静**客户端打印 `bos %u: viewed %u = %llu MB of own %llu MB, imported %llu MB; largest %llu KB '%s'`（`:1716-1717`） | ① 消除 §1.6 的 viewed/own 歧义；② `'%s'` 是**最大 BO 的 metadata 名**（`:1692-1697`），直接点名调用方 |
| **V6-4** | 串口 `gpu agx` → `usbconDump()` | `[agx] <name>(<pid>): … subs=%u … bos=%u/%u own=%lluMB imp=%lluMB views=%u largest=%lluKB refus=%u` + `[agx] END … own_total/imp_total/leak/refus_total` | **用生命周期 `subs`（`:1788`）判定"是否真的从未提交"** —— 回答 §1.5 的测量歧义 |
| **V6-5** | boot-arg `icemem=<s>`（`:1508-1575` `memRow`） | 全局 `own_all`/`imp_all` + Top 6 进程 | 跨进程总量与分布 |
| **V6-6** | 环境 `TU_DARWIN_BO_CACHE=0`（`turnip-darwin-kmd.patch:1047-1048`） | 关掉 BO 缓存后重测 | **单变量 A/B**：缓存吃掉多少。⚠️ 这是**取证**，不是修复候选 |
| **V6-7** | `NATIVE_METAL_INIT_TIMING=1`（前端 `:7451,7580-7584`） | `[nmb-init-timing] pre=… nmb_device_open=… objc_reg=… total=…` | 初始化耗时分解（配合 ① 判断 eager 分配是否仍在关键路径） |

**执行纪律**：V6-1..V6-5 可同时开（纯观测）；V6-6 必须**单变量**且与 V6-1 同前置条件（含 §7.2 的 `cached_coherent` 记录）。

#### 9.1.1 建议扩充现有 V6 清单（**`PHASE1-RUNBOOK.md` 不在我的可改文件范围，请指挥部派工**）

`PHASE1-RUNBOOK.md:114-128` 的 V6 目前**只有内核侧两个 boot-arg**（`icemem=30 icerender=30`），而本文定位出的四类关键证据**全部在用户态**。建议把 V6 的步骤 1 扩充为：

```
icemem=30 icerender=30 diag=1 tu-debug=bos
```

| 对 V6 现有步骤的补充 | 理由 |
|---|---|
| 步骤 1 增加 `diag=1 tu-debug=bos` | 否则拿不到 `RT2 alloc-bytes ring/stage`（本任务 ① 的唯一定量来源）与按名字的 BO 统计（G2） |
| 步骤 3 增加"记录 **`[agx]` 行的生命周期 `subs`**（串口 `gpu agx`），与 `icerender:` 行的窗口 `subs` 分开抄录" | §1.5 的测量歧义，**不分开抄录则 G5 无解** |
| 步骤 3 增加"记录 `icerender:` 行的 `viewed MB` 与 `own MB` **两个数**，以及 `largest … '<meta>'` 的名字" | §1.6 的分母歧义 + 直接点名最大 BO 的调用方 |
| 步骤 3 增加"记录 `TUC look/hit/put/evict/flush`" | G6：缓存老化是否在工作 |
| **新增步骤**：在同一前置条件下以 `TU_DARWIN_BO_CACHE=0` 复测一次 | 单变量 A/B，量出缓存占了多少（**取证专用，测完必须复原**） |

⚠️ **boot-args 长度约束**：`docs/LESSONS_LEARNED.md` **L-18** 严禁 `unixnu.toml` / `board.toml` 的内核 `boot-args` 总长 **≥ 1,023 B**（V6 步骤 1 转述为「< 1020 B」）。`diag=1 tu-debug=bos` 约 20 B，余量充足；但 `TU_DEBUG` 也可改走 **`/private/var/ngpu/tu_debug` 文件**（`NativeAdrenoMetalPlugin.mm:385-388`）完全不占 boot-args，**推荐用文件方式**。

### 9.2 需要补的唯一仪器：BO 尺寸直方图

现有内核行给了 `bos / views / viewed MB / own MB / imp MB / largest KB`，**唯独没有尺寸分布**（F）。这是 §6.4 三个假说无法区分的直接原因。

**建议改动（落点在 `board/`，工人 D 的目录；本轮只写建议，不改）**：
在 `renderRows()`（`Opd2515AgxAccelerator.cpp:1674-1697`）与 `usbconDump()`（`:1809-1826`）已有的逐槽循环里，复用同一个 `b->bytes`，追加一组计数器。**档位必须比一加的 5 档更细**，以便直接落在 `darwin_size_class` 的网格上：

```c
/* GPU-01: BO 尺寸直方图。档位对齐 Turnip darwin_size_class() 在 1-2 MiB 区间的
 * 网格（1.00/1.25/1.50/1.75/2.00 MiB），这样一眼就能区分「集中在 1.5 档」与
 * 「1.0/2.0 双峰」——均值无法区分二者（docs/porting/GPU-01-RCA.md 6.4）。 */
enum { kAgxHistBuckets = 9 };
static const uint64_t kAgxHistEdges[kAgxHistBuckets - 1] = {
	64ull << 10, 256ull << 10, 1024ull << 10,          /* <64K, <256K, <1M      */
	1280ull << 10, 1536ull << 10, 1792ull << 10,       /* 1.25M, 1.50M, 1.75M   */
	2048ull << 10, 16ull << 20,                        /* 2M, 16M, 其余 >=16M   */
};
/* 逐槽循环内： */
{
	unsigned b = 0;
	while (b < kAgxHistBuckets - 1 && bo->bytes > kAgxHistEdges[b]) b++;
	hist[b]++;
	histBytes[b] += bo->bytes;
}
```
格式串追加 `hist=%u/%u/%u/%u/%u/%u/%u/%u/%u`（计数）与可选的 `histMB=` 一行。

**并发契约（不可破坏，照抄现有注释 `:1504-1506,1590-1591`）**：必须先取 `agx_clients_lock` 再 `IOLockTryLock(c->lock_)`，busy 客户端只能 `busy++`，**不得阻塞等待**——这是 `stop()` 用的锁序。新增计数器全部是循环内局部变量，**不引入任何新的共享状态**。

### 9.3 独立缺陷：五行遥测已静默失效（F）

`nmb_device_memory_counts`（`bridge/NativeMetalObjects.rs:407-413`）与 `nmb_device_memory_kinds`（`:422-430`）在当前 Rust 侧**无条件** `Err("runtime-v1 statistics schema is unavailable; use runtime-v2 memory and metrics snapshots")`，经 `guard(false, …)`（`:59-65`）返回 `false`。前端对返回值只做 `if(...)` 判断（`:8131`、`:8143`），**不打印任何失败提示**。

**后果**：`MEM` / `MK` / `MKb` / `MKc` / `ML` 五行**永远不出现**，其中 `MK` 行正是"池块按尺寸分档"的唯一用户态视图（`:8143-8145` 注释）。

**建议（落点在 AdrenoMetal，不在本仓）**：① 把这两个导出改为映射到 runtime-v2 的等价字段，或 ② 至少在 `diagOn()` 下打印一次 `nmb_last_error()`，让失效可见。**建议作为 GPU-01 的独立交付项记入差距矩阵**——它本身就是"诊断能力缺失"，与 #85 的修复互为前提。

### 9.4 缺口汇总表

| ID | 缺口 | 谁能补 | 阻塞什么 |
|---|---|---|---|
| G1 | `enum Internal` 全集与 `ZeroSource` / `RingBlock` 的尺寸 | 构建机补 `crates/metal2vulkan-runtime` 源码；或 **V6-1 的 `RT2 alloc-bytes ring/stage`** | §4.3 M2/M3/M4 的"未知" |
| G2 | Turnip 设备级 BO 清单 | 补 Mesa 源码；或 **V6-2 `tu-debug=bos`** | §4.4 T1 |
| G3 | A7xx 每描述符字节数 → identity 数组实际字节 | 补 Mesa 源码 | §4.3 M9 |
| G4 | **BO 尺寸直方图** | §9.2 的内核改动（工人 D 目录） | §6.4 三假说的区分 —— **最关键** |
| G5 | "0 次提交"到底取自哪条行 | **V6-4**（`[agx]` 生命周期 `subs`） | §1.5 的根因框架 |
| G6 | BO 缓存老化是否真的在跑 | **V6-1 的 `TUC evict/flush`** | §7.3 的结论 |
| G7 | #85 在当前 HEAD 是否仍复现（三个 M6 开关已默认 ON 之后） | V6 全套 | **整个 GPU-01 的前提** |

> **G7 必须最先回答。** #85 报于 v0.5.1；`m2v-lazy-staging` / `m2v-trim-reserves` / `tu-bo-cache-trim` 三个默认 ON 来自 AdrenoMetal 的 `95f8a0d`（"M5.0 (#816): promote proven winners to default ON"）与 `59ec797`（"M6.2-M6.4: rebase Phase 2 wired memory reclaim onto M4.8"）。**若 #85 已被这批默认值部分缓解，GPU-01 的目标数字就必须先重测再定。**

---

## 十、红线重申（派发 GPU-02 时原样附带）

1. 🔴 **不得用限额掩盖问题。** 禁止把 `agx_own_cap_mb`、`tu-bo-cache-max-mb`、`tu-bo-cache-max-bo-mb` 设成非零默认值当作 #85 的修复。它们只许用于取证（制造可控拒绝以定位调用方），且取证后必须复原。
2. 🔴 **不得释放在用资源。** 任何回收路径都必须经 `agx_bo_hold_drop_bo` / `agx_bo_hold_drop_view` 的双引用契约与延迟退休队列（`Opd2515AgxBoHold.h:10-27`、`:84-118`）；禁止在 `releaseBo()` 之外直接 free backing pages；禁止绕过 `ready_at + grace`。
3. 🔴 **不得破坏锁序。** 新增任何遍历客户端的诊断代码，一律 `agx_clients_lock` → `IOLockTryLock(c->lock_)`，busy 只计数不等待。
4. 🔴 **不得静默失败。** §9.3 已经吃过一次亏（五行遥测无声消失）。新增的任何能力探测/统计路径，失败时必须留下一行可见输出。
5. 🔴 **诊断 ≠ 修复。** 本文全部论断处于 F/E0；在 V6 的 G4/G5/G7 回答之前，**不得**据此改任何分配逻辑。

---

## 附录 A · 证据台账

| 编号 | 事实 / 论断 | 位置 | 等级 |
|---|---|---|---|
| P01 | 内核开连接只分配 64 个 `AGXBo` 槽（≈10 KB）+ 一个 GPU 地址空间 | `Opd2515AgxAccelerator.cpp:1901-1912` | F |
| P02 | 槽表按需翻倍，上限 `cap_ < 0x100000` | `:1967-1986` | F |
| P03 | `mBoAlloc` 纯按需：校验 `(bytes & 4095)==0`，只 `round_page_64`，无尺寸档/池/缓存 | `:2556-2640` | F |
| P04 | `AGXBoView` 只在**首次 `mBoCpuMap`** 创建；import 永无 view | `:3105-3120` | F |
| P05 | `usbconDump` 的 `subs` 是**生命周期**；`renderRows` 的 `subs` 是**窗口内** | `:1788` vs `:1656` | F |
| P06 | `icerender` 已分别统计 `viewed` 字节与 `own` 字节，并打印最大 BO 的 metadata 名 | `:1684-1697,1716-1717` | F |
| P07 | `[agx]` 行已含 `bos/own/imp/views/largest/refus`；END 行含 `own_total/imp_total/leak/refus_total`（T7.1 (a)–(e) 已落地） | `:1806-1843,1850-1854` | F |
| P08 | 安静客户端的筛选阈值是 `own + imp >= 32 MiB` | `:1727` | F |
| P09 | 配额开关 `agx_own_cap_mb`，默认 0 = 无限 | `:785-801,1526-1528` | F |
| P10 | `AGXBoView` 双引用 + 延迟退休契约 | `Opd2515AgxBoHold.h:10-27,58-118` | F |
| P11 | `kCodeGenPoolSize = 4`，`NBCodeGenSlot` 只含 mutex + `void *service`；service 懒创建 | `NativeBridgeMetalFrontend.mm:965-979,1065,1119-1122` | F |
| P12 | 设备 open 路径：`nmb_device_open_with_worker_start` + ObjC 类合成，前端自身零 GPU 内存 | `:7449-7471,7557-7574` | F |
| P13 | `MEM2` / `RT2` / `TUC` 遥测行（含 `RT2 alloc-bytes texture/block/ring/stage`） | `:8103-8137` | F |
| P14 | `MEM`/`MK`/`MKb`/`MKc`/`ML` 五行因 runtime-v1 导出返回错误而**静默失效** | `:8131,8143` + `bridge/NativeMetalObjects.rs:407-430,59-65` | F |
| P15 | m2v 池块尺寸档位 16/32/40/48/56/64 MiB，"grows from 4 to 64 MiB" | `NativeBridgeMetalFrontend.mm:8143-8145` 注释 | F |
| P16 | 归因法：内核 BO 中"既不属于 runtime 也不属于缓存的，就是 Turnip 自己的" | `:8128-8131` 注释 | F |
| P17 | `Pool::new` 的 `asked: [true; INTERNALS]` = 设备固定内部件一次性排队 | `bridge/patches/0012:159-161` | F |
| P18 | `lazy_staging` 只摘掉 `Internal::StagingRegion`；`ZeroSource`/`RingBlock` 仍 eager | `0012:146-148,437-439,452-454` | F |
| P19 | `skip_eager_stock = pool_policy.trim_reserves` → `memory::stock(core)` 被跳过 | `0012:52,62-69` | F |
| P20 | `reserve_suppressed: [trim_reserves; 2]` → 出生即抑制 reserve 预填 | `0012:158` | F |
| P21 | `0014` 收紧：`ALLOCATION_LEN 16→4 MiB`、`REGION_LEN 16→4 MiB`、`reserve_low_water 4→1 MiB`、`TEXTURES 65,536→16,384`、`LEVEL_ELEMENTS 65,536→4,096`、`SAMPLERS/VARIANTS 4,000→2,000`、`IDENTITY_TEXTURES 65,536→16,384`、`IDENTITY_SAMPLERS 4,000→2,000` | `bridge/patches/0014:9-10,22-23,29-30,40-42,47-48,60-61,69-70,116-117,142-143,149-150` | F |
| P22 | 插件默认：`LAZY_STAGING=1`、`TRIM_RESERVES=1`、`TU_DARWIN_BO_CACHE_IDLE_TRIM=1` | `NativeAdrenoMetalPlugin.mm:451-454,460-461` | F |
| P23 | `diag=1` / `gpu-trace=1` → `SHENG_DIAG=1` | `:526-527` | F |
| P24 | `tu-debug=<flags>` boot-arg 与 `/private/var/ngpu/tu_debug` 都会 `setenv(TU_DEBUG)` | `:385-400` | F |
| P25 | `tu-bo-cache-max-mb` / `tu-bo-cache-max-bo-mb` 仅在 boot-arg 给值时才设（默认无上限） | `:462-465` | F |
| P26 | **`darwin_size_class()`：4 KiB 对齐后再取整到"下方 2 的幂的四分之一"** | `UniXNU opd2515:patches/mesa/turnip-darwin-kmd.patch:813-822`，调用 `:1053` | F |
| P27 | 1–2 MiB 区间档位 = 1.00/1.25/**1.50**/1.75/2.00 MiB；1.5 MiB = 1,572,864 B | 由 P26 推导的纯算术 | F |
| P28 | 注释声称 "at most 12.5 % over"，实际区间底部最坏约 +25%（1 MiB+4 KiB → 1.25 MiB） | 由 P26 推导的纯算术 | F |
| P29 | 取整只作用于 `cacheable`（非 replayable、非 lazy/sparse）BO | `turnip-darwin-kmd.patch:1049,1053` | F |
| P30 | darwin BO 缓存 **"No byte or entry limit"**，只靠 memorypressure / 分配失败整体 flush | `turnip-darwin-kmd.patch:347-353` | F |
| P31 | `TU_DARWIN_BO_CACHE=0` 可整体关闭缓存（取证用） | `turnip-darwin-kmd.patch:1047-1048` | F |
| P32 | `runtime-capabilities` 把 `has_cached_coherent_memory` 改挂 `dw.params.flags`；只影响 cc 属性不影响字节数 | `turnip-darwin-runtime-capabilities.patch` | F |
| P33 | `TU_DARWIN_BO_CACHE_IDLE_TRIM` 代码内默认 false，由插件强制为 1 | `turnip-darwin-bo-cache-trim.patch:45` + P22 | F |
| P34 | `tu_darwin_bo_cache_trim(max_age_s)` / `..._stats(uint64_t[8])` 导出 | `turnip-darwin-bo-cache-trim.patch:51-67,159-180` | F |
| P35 | UniXNU@`27084ee` 的 mesa 补丁共 37 个；与"0 运算客户端分配量"相关的只有 3 个 | `git ls-tree opd2515 patches/mesa/` | F |
| P36 | **静态 eager 预算远不足 315–334 MiB** | §4.5 | **E0** |
| P37 | **m2v 池块（16–64 MiB 档）与 1.54 MiB/BO 形状不兼容 ⇒ 排除为主要质量来源** | P15 + 算术 | **E0** |
| P38 | **根因框架应改为"渲染后不回收 + 缓存无上限 + 压力信号对 wired 无效"** | P30 + FEATURE-GAP-MATRIX T7「核心洞察」+ 一加 0031 现场 | **E0** |
| P39 | 均值 1.53–1.54 与至少三种分布相容 ⇒ 必须直方图 | §6.4 | **E0** |
| P40 | 升 pin / 改常量前必须先回答 G7（#85 在当前默认下是否仍复现） | §9.4 | **E0** |

## 附录 B · 本轮只读取证命令（可复现）

```bash
AM=/Users/mac/Project/AdrenoMetal          # opd2515 @ c8365c7
UX=/Users/mac/Project/UniXNU               # 27084ee；下列命令不切分支
K=board/opd2515/package/Opd2515AgxAccelerator.cpp

# ① AdrenoMetal：eager 分配与默认开关
grep -n 'kCodeGenPoolSize\|NBCodeGenSlot\|MTLCodeGenServiceCreate' "$AM/NativeBridgeMetalFrontend.mm"
sed -n '7449,7500p;7550,7590p;8100,8160p' "$AM/NativeBridgeMetalFrontend.mm"
sed -n '380,400p;450,470p;520,530p'       "$AM/NativeAdrenoMetalPlugin.mm"
grep -n 'Internal::\|INTERNALS\|skip_eager_stock' "$AM/bridge/patches/0012-runtime-m6-wired-memory-reclaim.patch"
cat "$AM/bridge/patches/0014-runtime-m65-compact-descriptor-pool-and-slabs.patch"
grep -n 'runtime-v1 statistics schema' "$AM/bridge/NativeMetalObjects.rs"

# ② 内核：确认零取整、零池、view 创建时机、两种 subs 语义
grep -n 'IONewZero(AGXBo, 64)\|round_page_64(a->bytes)\|AGXBoView::make(' "$K"
sed -n '1650,1700p;1780,1800p;3100,3120p' "$K"
grep -rn 'pool\|freelist\|prewarm\|preallocat' "$K" | wc -l      # -> 0 命中（排除内核池）

# ③ UniXNU turnip 补丁（只读，不切分支）
git -C "$UX" ls-tree opd2515 patches/mesa/ --name-only
git -C "$UX" show opd2515:patches/mesa/turnip-darwin-kmd.patch > /tmp/kmd.patch
sed -n '805,825p;1035,1075p;345,355p' /tmp/kmd.patch
git -C "$UX" show opd2515:patches/mesa/turnip-darwin-runtime-capabilities.patch
git -C "$UX" show opd2515:patches/mesa/turnip-darwin-bo-cache-trim.patch | grep -n 'IDLE_TRIM\|MAX_MB\|cache_trim\|cache_stats'

# 尺寸档位自检（纯算术，无需设备）
python3 -c "
def cls(s):
    s=(s+4095)&~4095
    if s<=16384: return s
    step=(1<<(s-1).bit_length()-1)//4
    return -(-s//step)*step
for n in (1<<20, (1<<20)+4096, 1310720, 1310721, 1572864, 1572865, 1835008):
    print(n, '->', cls(n), '=', round(cls(n)/1048576,4), 'MiB  over=+%.1f%%'%((cls(n)/n-1)*100))
"
```

---

*关联文档：[GPU-PREP.md](./GPU-PREP.md)（本文补强其 §4 与 §2 的两处结论）、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) T7 节、[PHASE1-RUNBOOK.md](./PHASE1-RUNBOOK.md) V6、[PHASE2-PLAN.md](./PHASE2-PLAN.md) GPU-01~07。*
