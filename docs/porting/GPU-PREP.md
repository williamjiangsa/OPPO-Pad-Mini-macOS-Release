# GPU 线开工前置调查（AdrenoMetal + 一加对照）

> **范围**：只读调查，不改代码。供 **B**（GPU-01 根因）、**C**（GPU-04 空闲老化）、**D**（GPU-06 故障恢复）开工。  
> **调查时间**：2026-12-24 · 工人 A  
> **仓路径**：`/Users/mac/Project/AdrenoMetal`（本次 **clone**）；一加 `/Users/mac/Project/onepluspad-2pro-macos`（已存在）

---

## 1. GuangYiDing/AdrenoMetal 分支与 HEAD

| 引用 | Commit | 说明 |
|------|--------|------|
| **`origin/opd2515`** | `c8365c7d4d4b9b5997d5bd6f7b8fae1e28ee3129` | `Merge pull request #8`（ANGLE prefer Metal）；**OPD2515 工程落点** |
| **`origin/main`** | `a28c12ee2abee7ad6297c43f54a2629a6c3c33d1` | README 标注 deprecated，倾向 NativeMetal 路线 |
| 本地 | `opd2515` 已 checkout 并 track `origin/opd2515` | 以下 `rg` 均在 **opd2515** 工作树 |

**分支差异**：仅见 `main` 与 `origin/opd2515` 两条活跃远程分支；无其它命名 fork 分支。

**与本 OPPO 公开仓关系**：`scripts/setup_build.sh` 写明 AdrenoMetal **`opd2515` 补丁已进 fork 子模块**（本 worktree 不 vendoring 全树）；用户态 Metal 桥 + `bridge/patches/*.patch`（metal2vulkan-runtime）是 **GPU-01~05 主战场**；Turnip `tu_knl_darwin.cc` 在 **UniXNU/Mesa 构建产物** 中，由 AdrenoMetal **dlsym** 挂钩，不在本仓源码树内。

---

## 2. GPU-01 ~ GPU-05 在 AdrenoMetal（`opd2515`）的落点

对照 [PHASE2-PLAN.md](./PHASE2-PLAN.md) 任务编号。

### GPU-01 · Metal 初始化批量分配 / 着色器编译（B）

| 主题 | 文件与行号 | 机制（一句话） |
|------|------------|----------------|
| **4 槽 MTLCodeGen 并发池** | `NativeBridgeMetalFrontend.mm:965-1130` | `kCodeGenPoolSize=4`，`NBCodeGenSlot` + `MTLCodeGenServiceCreate` / `BuildRequest`；与 PHASE2「4 槽 MTLCodeGen」一致 |
| **着色器磁盘缓存 / singleflight** | 同文件 `:1077-1116`、`ShaderCache/`、`tools/build-shader-cache-app.py` | `shaderCacheRead`、进程内 `inflight` 去重；`Shader Cache compilation` IOPM 断言（`tools/test-shader-cache-activity.mm`） |
| **metal2vulkan 观测与 staging 体积** | `bridge/patches/0012-runtime-m6-wired-memory-reclaim.patch`（`REGION_LEN` / lazy staging）；`0014-runtime-m65-compact-descriptor-pool-and-slabs.patch`（原 `16<<20` staging/分配粒度收紧） | 初始化阶段 **eager 16 MiB staging** 路径与 M6.2 `METAL2VULKAN_LAZY_STAGING` 开关 |
| **Sandbox 着色器包上限** | `bridge/patches/0098-adreno-sandbox-metal-cache.patch`：`PACK_MAX_ENTRY: 16 << 20` | 单条目 16 MiB cap，与「大块池化」同类但非 #85 的 1.53 MiB 指纹 |

**UniXNU 侧（本调查未展开 diff）**：PHASE2 要求同查 **turnip-darwin-kmd / runtime-capabilities**（在 UniXNU `opd2515` 分支，非 AdrenoMetal 树内文件）。

### GPU-02 · 延迟分配（B）

| 落点 | 证据 |
|------|------|
| `METAL2VULKAN_LAZY_STAGING` | `NativeAdrenoMetalPlugin.mm:451-452` boot-arg `m2v-lazy-staging=0` 关闭；默认 **开启** lazy staging |
| 补丁逻辑 | `bridge/patches/0012-runtime-m6-wired-memory-reclaim.patch`：`lazy_staging_allowed_value`、`make_staging_region` 首次上传串行化 |
| 描述符池 / slab | `0014-runtime-m65-compact-descriptor-pool-and-slabs.patch`：缩小 Private 预留、compact pool |

### GPU-03 · 退出回收（B/C）

| 落点 | 证据 |
|------|------|
| **m2v purge / kept memory** | `NativeBridgeMetalFrontend.mm:1629-1674` `native_bridge_metal_purge`、`nmb_device_release_kept_memory` |
| **Rust 导出** | `bridge/NativeMetalObjects.rs:557-589` `nmb_device_release_kept_memory`、`nmb_device_purge*` |
| **补丁** | `0012` trim_reserves / aging；注释提及 `bridge patches 0021 and 0034`（purge 与 spare block） |
| **Turnip BO 缓存 flush** | `trimTurnipBoCache` → `dlsym(..., "tu_darwin_bo_cache_trim")`（`:1650-1661`） |

内核 **AGXBoView** 生命周期在 **OPPO** `Opd2515AgxAccelerator.cpp`（非 AdrenoMetal）。

### GPU-04 · 空闲老化 timer（C）

| 机制 | AdrenoMetal 现状 | 与一加 0031 关系 |
|------|------------------|------------------|
| **Turnip idle trim** | `TU_DARWIN_BO_CACHE_IDLE_TRIM=1` 默认开（`NativeAdrenoMetalPlugin.mm:460-461`）；`tu_darwin_bo_cache_trim(maxAgeS)` | 0031 核心在 **`tu_knl_darwin.cc`**，本树 **无源文件**，仅 **运行时符号** |
| **m2v age purge** | `armPurgeAge()`（`:1680-1696`），`nmb_purge_age_ms()`，leeway `age/2` | 针对 **Volatile/Empty** Metal 资源，与 Turnip BO cache **并行** |
| **M6.3 reserve aging** | `METAL2VULKAN_TRIM_RESERVES` + `0012` 补丁 `trim_reserves`、`state.aging(class)` | 用户态 wired 池老化，**非** 0031 全文 |

### GPU-05 · 内存压力 / gpu-reclaim（B/C）

| 落点 | 证据 |
|------|------|
| **memorypressure handler** | `watchImportPressure` → `native_bridge_metal_relieve_memory`（`:1698-1712`） |
| **Turnip 侧 reclaim 通知** | 一加 0031：`org.erhai.sm8750.gpu-reclaim` + BoAlloc 重试阶梯 — **在 Mesa `tu_knl_darwin.cc`**；AdrenoMetal 仅调用 trim/stats **符号**，**未见** notification 字符串在本树 |
| **boot-arg 预算** | `tu-bo-cache-max-mb` / `tu-bo-cache-max-bo-mb`（`NativeAdrenoMetalPlugin.mm:462-465`） |

**纪律提醒**：PHASE2 写明 macOS memory pressure **对 wired 显存常无效**；验收不能仅靠 pressure，需结合 `tu_darwin_bo_cache_*` 与 `gpu agx` 串口（V6）。

---

## 3. 一加 0031 补丁与 `A830Recovery.h` 对齐评估

| 一加路径 | 行数/规模 | AdrenoMetal / OPPO 侧 | 结论 |
|----------|-----------|------------------------|------|
| `userland/turnip/patches/0031-turnip-darwin-idle-trim-reclaim.patch` | 改 **`src/freedreno/vulkan/tu_knl_darwin.cc`**（`darwin_cached_bo`、`trim_timer`、`DARWIN_RECLAIM_NOTIFICATION`、2000 ms age 等） | AdrenoMetal **无** `tu_knl_darwin.cc`；仅有 `tu_darwin_bo_cache_trim/stats` **dlsym** + `TU_DARWIN_*` env（Plugin + Frontend） | **结构不同需改造**：0031 合入点在 **Turnip/UniXNU Mesa 构建**；AdrenoMetal 为 **消费方 + boot-arg 开关** |
| `drivers/soc/gpu/Sm8750Gpu/adreno830/A830Recovery.h` | **201** 行头文件（SM8750 内核 hang/recovery 状态机） | AdrenoMetal **`rg Recovery` → 0**；OPPO **`Opd2515AgxAccelerator.cpp`** 含 adreno830 移植注释，**无** `A830Recovery.h` 同名文件 | **不存在（用户态仓）**；GPU-06 落 **OPPO 内核包** + 一加参考实现，**非** AdrenoMetal |
| `A830Recovery.cpp`（一加仓，未逐行统计） | 与 `.h` 配套 | 同上 | **不存在** |

**0031 补丁 diff 主文件清单（patch 内）**：

- `src/freedreno/vulkan/tu_knl_darwin.cc` — **Turnip**（**可对齐**目标语义，需在 Mesa 树 port，非 AdrenoMetal 直拷）
- 无 `NativeBridgeMetalFrontend.mm` / `bridge/patches` 条目 — 与 AdrenoMetal **分叉**

---

## 4. Issue #85「1.53–1.54 MiB/BO」指纹 vs AdrenoMetal 常量搜索

**指纹来源（E2）**：`FEATURE-GAP-MATRIX.md` — `315 MiB/204 ≈ 1.54 MiB/BO`，`334/218 ≈ 1.53 MiB/BO`；来自内核 **`gpu agx` / `AGXBoView`** 统计（**客户端 Wired**），非 AdrenoMetal 单一 `#define`。

在 **`/Users/mac/Project/AdrenoMetal`（opd2515）** 检索：

```text
rg '1572864|1605632|0x180000|1536\s*\*\s*1024' → 无 BO 粒度命中（0x180000 未出现）
rg '1\.53|1\.54' → 无
```

**邻近、但非 1.53 MiB 指纹的分配粒度**：

| 值 | 位置 | 说明 |
|----|------|------|
| `16 << 20` (16 MiB) | `bridge/patches/0012`、`0014`、`0098`（staging / pack max） | 大块 staging/沙箱条目，**数量级大于** 1.53 MiB |
| `1 << 20` (1 MiB) | `bridge/purge_host.mm` 测试纹理；`0012` reserve low water | 测试/水位，**非** 1.53 MiB |
| `4096` + align `12` | `NativeAdrenoUserTest.h:128` `NativeAdrenoAbiBoAlloc` | 单测 BO，非批量指纹 |

**结论**：**AdrenoMetal 树内无与 1.53–1.54 MiB/BO 直接对应的常量**；GPU-01 应继续从 **(1) 每客户端 ~200 个 BO 的批量行为**（内核 `Opd2515AgxAccelerator` + V6 `icemem` 取证）与 **(2) MTLCodeGen/ShaderCache/staging 池** 两条线交叉；用户态改动在 AdrenoMetal，**BO 尺寸指纹很可能在内核 AGX 分配路径**。

---

## 5. 工人派工摘要

| 工人 | 任务 | 建议起手仓/路径 |
|------|------|----------------|
| **B** | GPU-01/02/05 根因与延迟/压力 | `AdrenoMetal` `opd2515`：`NativeBridgeMetalFrontend.mm`（CodeGen + purge）、`bridge/patches/0012`/`0014`；**并行** V6 内核 `Opd2515AgxAccelerator.cpp` |
| **C** | GPU-03/04 | AdrenoMetal Plugin boot-args + `tu_darwin_bo_cache_*`；**Turnip 0031 全文** port 到 UniXNU Mesa（非 AdrenoMetal 单仓） |
| **D** | GPU-06 | 一加 `A830Recovery.h/.cpp` → OPPO `Opd2515AgxAccelerator` Hang/Recovery（**不经过 AdrenoMetal**） |

---

## 6. 复现命令（审计）

```bash
AM=/Users/mac/Project/AdrenoMetal
git -C "$AM" fetch origin && git -C "$AM" checkout opd2515
git -C "$AM" rev-parse opd2515 origin/main

rg -n 'kCodeGenPoolSize|NBCodeGenSlot|tu_darwin_bo_cache|METAL2VULKAN_LAZY|trim_reserves' "$AM"
rg -n '1572864|0x180000|16 << 20' "$AM"

test -f /Users/mac/Project/onepluspad-2pro-macos/userland/turnip/patches/0031-turnip-darwin-idle-trim-reclaim.patch
test -f /Users/mac/Project/onepluspad-2pro-macos/drivers/soc/gpu/Sm8750Gpu/adreno830/A830Recovery.h
```

---

*关联文档：[ONEPLUS-REF-REPO.md](./ONEPLUS-REF-REPO.md)、[COMMUNITY-INTEL.md](./COMMUNITY-INTEL.md) GPU-06 节、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) T7/#85。*