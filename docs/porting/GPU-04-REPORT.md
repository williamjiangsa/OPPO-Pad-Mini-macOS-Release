# GPU-04 · oneplus 0031 「空闲老化 / 跨进程回收」移植 UniXNU 报告（工人 C，阶段 2 · GPU 线 · P1）

> 任务：把 oneplus 参考仓 Turnip 补丁 `0031-turnip-darwin-idle-trim-reclaim.patch` 的 **BO 空闲老化回收机制**移植到本仓适配的 UniXNU 侧建模（`patches/mesa/turnip-darwin-*.patch`），落点分支 `opd2515-gpu04`（**本地、不推送**），本仓仅新增本报告。
> 参考源：oneplus repo HEAD `f28ed30`；0031 补丁 `sha256:a4691e304b4fe50d…`；UniXNU 钉扎 Mesa `85fda3b36405`。
> 纪律落点：**先核实再动手**——逐行对比 0031 与 UniXNU 现有 `bo-cache-trim` 建模后，**只移植能静态自证、且不改变默认行为**的核心；对需要未见源码上下文 / 无 hostsim 覆盖的子机制**显式降级为“本轮不移植”**（见 §4），不写无法验证的大改。
> 授权：本轮产物**仅本地提交、不推送、不部署**。本仓唯一可改文件为 `docs/porting/GPU-04-REPORT.md`；UniXNU 克隆（仓外）改动仅留在本地 `opd2515-gpu04`。

---

## 0. 一句话结论

**0031 的“空闲老化”核心已按 UniXNU 建模结构移植进 `patches/mesa/turnip-darwin-bo-cache-trim.patch`**：新增可调的 `TU_DARWIN_BO_CACHE_AGE_MS`（默认 2000ms、`0` 关闭，与一加默认一致）+ `darwin_cache_age_locked()` 老化回收器（在既有 idle-trim 回调里、仅回收**已 fence 通过的空闲 cached BO**），并把原先硬编码 2s 的一次性 `dispatch_after` 改为 **AGE_MS 驱动**。整条机制继续受**既有** `TU_DARWIN_BO_CACHE_IDLE_TRIM`（默认 `false`）总开关约束 → **默认行为不变、可独立关闭、不释放在用资源、不以限额掩盖问题**。
0031 的**跨进程 `gpu-reclaim` notify、NoMemory 重试阶梯、按 GPU window 的默认预算**因需未见源码上下文与 hostsim 覆盖，**本轮显式不移植**（§4）。
验证等级：**E1（仅静态审查）**——本 checkout 无 Mesa 树 / 构建环境，未编 Turnip、未跑 host smoke、未上真机（§5）。**严禁据此翻转任何默认开启**。

| 事项 | 状态 |
|------|------|
| 逐行核实 0031 机制与 UniXNU `bo-cache-trim` 现状差异 | ✅ 完成（§1/§2）|
| 移植“空闲老化回收”核心（AGE_MS + `darwin_cache_age_locked` + 定时器 AGE 化）| ✅ 完成，落点 `44131f3`（本地 `opd2515-gpu04`，不推送）|
| 保持默认行为不变 + 可独立关闭 | ✅ 全部 `+` 侧新行为仍被既有默认 `false` 的 `TU_DARWIN_BO_CACHE_IDLE_TRIM` 门控（§3）|
| 红线：不释放在用/fence-pending BO | ✅ 复用 `darwin_cache_evict`（`VK_NOT_READY` 拒用在用项，§3）|
| 红线：不用限额掩盖问题 | ✅ 未新增/收紧任何上限；仅新增“按空闲时长回收”的真实老化（§3）|
| 补丁良构 + 与原始补丁 apply 关键行逐字节一致 | ✅ 自建 unified-diff 校验器 PASS（§5）|
| 编 Turnip / host smoke / 真机老化验证 | ⛔ **BLOCKED**（无 Mesa 树 / 构建环境 / 真机，见 §5）|
| 跨进程 reclaim notify / NoMemory retry / window 预算移植 | ⛔ **本轮有意不做**（见 §4 续做指引）|

---

## 1. 落点判定（为什么改这一个补丁文件）

- UniXNU **不 vendor 全量 Turnip 源**，而是以 `patches/mesa/turnip-darwin-*.patch` 对**外部 Mesa**（`scripts/data/adreno-compiler-inputs.json` 钉 `85fda3b36405`）建模；`src/freedreno/vulkan/tu_knl_darwin.cc` 是 oneplus 0031 与本组 patch 的同一目标文件（GPU-PREP.md §3 逐文件对齐结论）。
- 与 0031 **直接对应**的既有 patch 就是 `patches/mesa/turnip-darwin-bo-cache-trim.patch`（已含 `trim_timer_armed`、`darwin_stats_lock`、预算式 `darwin_cache_trim`、导出的 `tu_darwin_bo_cache_trim(max_age_s)`）。
- **就地改此 patch 而非新增文件**的关键收益：
  1. `pins['patches']` 是**有序路径列表、不含逐补丁 sha256**（已核 `adreno-compiler-inputs.json`）→ 编辑现有 patch **无需改 manifest / 无需重排顺序**；
  2. `scripts/mesa_patch_identity.py` 的 `validate_recorded_patches` 是“反向前向”自洽校验（把 patch 反打回 pinned 源码比对），**就地改 `+` 侧不破坏该自洽性**；
  3. 该 patch 的 `@@` 上下文已反映其之前所有 turnip patch 的叠加态，改 `+` 侧即改“应用后源码”，落点最小。
- 分支：`git checkout -b opd2515-gpu04 opd2515`（`opd2515` tip=`15ed6ae`，与 DEV-01 后基线一致）。**不 push、不改 `opd2515`、不动 `main`。**

## 2. 0031 机制 × UniXNU 现状差异矩阵（逐子机制）

| 0031 子机制 | oneplus 0031 做法 | UniXNU 现有 `bo-cache-trim` | 本轮处置 |
|---|---|---|---|
| 老化阈值可配 | `TU_DARWIN_BO_CACHE_AGE_MS` 默认 2000ms；`0`=旧“cached forever” | 无 AGE 变量；idle 定时器硬编码 **2s**；导出 `tu_darwin_bo_cache_trim(max_age_s)` 走 **秒级** `freed_s` | ✅ **移植**：新增 `TU_DARWIN_BO_CACHE_AGE_MS`（默认 2000、0 关）并驱动老化 + 定时器延迟 |
| 按空闲时长逐个回收 cached BO | `darwin_cache_age()` 扫 `cached_ns` 超龄项逐个 evict | **idle 回调里只有预算式 `darwin_cache_trim`，无按时龄回收** | ✅ **移植**：新增 `darwin_cache_age_locked()`，在既有 `darwin_idle_trim_cb` 内先于预算 trim 调用 |
| 一次性定时 + leeway | dispatch_source 一次性定时器，leeway=age/2 上限 1s | `dispatch_after_f` 一次性（**无 leeway API**） | ⚠️ **等价改造**：保留 `dispatch_after_f`，延迟改由 AGE_MS 推导（见 §3 结构差异） |
| reap fence-passed retired BO | 同 | 已有 `darwin_reap_locked`（在回调内）| ➖ 复用，不重复 |
| 跨进程 `org.erhai.sm8750.gpu-reclaim` notify | `notify_register_dispatch` + `notify_post` + devices[] 广播 | **完全没有** | ⛔ **本轮不移植**（§4）|
| NoMemory 重试阶梯 | `darwin_bo_init` 分配失败处 4/8/16/32/64ms 重试 | **没有** | ⛔ **本轮不移植**（§4）|
| 按 GPU window 的默认 cache 预算 | 依 active/inactive window 选默认 MB | 走 `MAX_MB`/`MAX_BO_MB` env（**上限式**，非 window 默认）| ⛔ **本轮不移植**（§4，且改默认会破坏“行为不变”）|
| 总开关 / 默认关闭 | 老化在 cached 路径生效 | `TU_DARWIN_BO_CACHE_IDLE_TRIM` 默认 **false** | ✅ **沿用该总开关门控新代码**，默认不变 |
| teardown 安全 | close 前 `darwin_trim_stop()` | 已有 `darwin_stats_lock` 保护 + `darwin_device_finish` 先清 `darwin_stats_state` 再关连接 | ➖ 既有更安全，复用（回调已校验 `darwin_stats_state != expected`）|

## 3. 本轮移植内容（全部落在 `bo-cache-trim.patch` 的 `+` 侧）

新增/改动三处，均**只在既有 hunk 内追加 `+` 行**（不动任何上下文/删除行）：

1. **Hunk 1（struct/环境助手区）**：新增 `darwin_bo_cache_age_ms()` —— `getenv("TU_DARWIN_BO_CACHE_AGE_MS")`，空/非法回落 **2000**，`>1GiB(ms)` 视作非法回落，**`0` 显式关闭老化**（与 0031 语义一致）。
2. **Hunk 6（`+905,71` → `+919,90`，即三个 darwin 函数区）**：
   - 新增 `darwin_cache_age_locked(dev, retire, age_ms)`：`age_ms==0` 直接返回；否则以 **`freed_s`（秒级）** 计算超龄并**逐个** `darwin_cache_evict(dev, retire, i)`。因缓存里只放 fence 已通过的 BO、且 `darwin_cache_evict` 对在用项返回 `VK_NOT_READY` 保留，**绝不释放在用/未过 fence 的资源**（红线③）。
   - 既有 `darwin_idle_trim_cb` 内：在 `darwin_reap_locked` 后、`darwin_cache_trim`（预算）前，**插入** `darwin_cache_age_locked(..., darwin_bo_cache_age_ms())`。
   - 既有 `darwin_arm_idle_trim_locked`：把 `dispatch_after_f(..., 2LL*NSEC_PER_SEC)` 改为 **AGE_MS 推导**（`age_ms*1e6` ns）；`age_ms==0` 回落 2000ms（保留原节奏，仅关“按龄 evict”而不断定时器）。

**默认行为不变（红线核对）**：以上三段新逻辑**只在 `darwin_bo_cache_idle_trim_enabled()`（`TU_DARWIN_BO_CACHE_IDLE_TRIM`，默认 `false`）为真时才被触达**——arm 只在 bo-finish 路径 `... && darwin_bo_cache_idle_trim_enabled()` 分支里被调，cb 只在 armed 后触发。故：**不改任何默认路径、不以限额掩盖问题（未新增/收紧任何 MAX 上限）、可用既有总开关一键退回旧行为**。

**结构差异（按 GPU-PREP 逐文件对齐结论做的改造，非等价复制）**：
- 时基：UniXNU cached 项以 **`freed_s`（秒）**记录、无 `cached_ns`；`darwin_cached_bo` 结构在更早 patch 中定义（本 patch 不可见），**故复用 `freed_s` 秒粒度**（AGE 默认 2000ms≈2s 落点自然；亚秒老化不支持）。
- 定时原语：UniXNU 用 `dispatch_after_f`（一次性 block），**无 dispatch_source 的 leeway**；因此 0031 的 “leeway=age/2 上限 1s” 不 1:1 移植，改为**延迟=AGE_MS**、由既有 `trim_timer_armed` 去重。此为有意取舍，避免引入 devices[]/source 生命周期改造而无 hostsim 覆盖。
- 设备枚举：UniXNU 用单例 `darwin_stats_state`+`fence_watcher_dev`+`darwin_stats_lock`，**无 `darwin_devices[]` 数组**；跨进程回收需它（§4）。

## 4. 本轮**有意不移植**的子机制 + 续做指引

> 统一原因：均需**本 patch 里看不到的源码上下文**（`darwin_bo_init` 的 kernel-alloc 失败分支、`tu_device` 枚举、IOKit/`notify.h` 头）且**无 hostsim 场景**可证；按纪律不写无法自证的大改。

1. **跨进程 `gpu-reclaim` notify（`notify_register_dispatch` + `notify_post` + devices[] 广播）**
   - 依赖：新增 `static struct tu_device *darwin_devices[]` + 注册/注销锁（0031 在 `darwin_device_init`/`finish` 维护），并在 notify 回调里对**所有存活 device** 调 `darwin_cache_age_locked`/trim。
   - 续做：需完整 `tu_knl_darwin.cc` 上下文；建议在 `deferred_bo.cpp` hostsim 增设 “A 进程分配、B 进程内存压力触发 reclaim、A 收到 notify 后 evict” 用例后再合入。**须独立开关**（如 `TU_DARWIN_BO_RECLAIM`，默认 off），不得与老化共用触发即默认开。
2. **NoMemory 重试阶梯（4/8/16/32/64ms）**
   - 落点在 `darwin_bo_init` 分配失败处（本 patch 未展开该上下文）。这是**回收协调**的一部分，若单独移植、无 notify 配合，会在多进程下形成忙等。续做与 (1) 同批。
3. **按 GPU window 的默认预算**
   - 属**默认调参**，会改变 `MAX_MB` 默认 → 违背“默认行为不变”，且易被视为“限额掩盖”。若要做，须走 **boot-arg/环境覆盖 + 一加/本仓双版本实测（E2/E3）**，且默认值保持现状不动。

## 5. 验证（诚实分级）

**已做（可在本 checkout 复现）**：
- 自建 unified-diff 良构校验器：逐 hunk 校验 `@@` 声明的 `c/c'` 与 body 组合严格相等 → **LINT OK（11 hunks）**（原始与改后均 PASS）。
- **apply 关键行逐字节对比**：新旧 patch 逐 hunk 比较**上下文行序列 + 删除行序列** → **全部 11 hunk 完全一致（PASS）**；`+` 行数仅在 hunk1 `37→51(+14)`、hunk6 `65→84(+19)` 增长，其余不变。
  → 因 `git apply` 依上下文/删除行定位（对 `+` 侧与起始行漂移容忍），**“上下文/删除不变”即保证：凡能应用原始补丁的 Mesa 树，必能应用本改后补丁**。
- `git -C UniXNU status` 干净；`opd2515-gpu04` 本地提交 `44131f3`（仅 1 文件）。

**未做 / BLOCKED**（本 worktree 非构建机，且 `.cache/mesa-work` 不存在）：
- ❌ `python3 scripts/build-turnip-darwin.py --target host`（需克隆+打补丁后的 Mesa 树）。
- ❌ `scripts/mesa_patch_identity.py::validate_recorded_patches`（需 Mesa 源树反打回 `85fda3b`）。
- ❌ `scripts/check-turnip-darwin-host.py` 全套（含 `deferred_bo` normal/busy/fence-error/pressure 模式、`TU_DARWIN_BO_CACHE=1/0`）——这是**本改动的正解回归宿主**，须在有 Mesa 的构建机跑。
- ❌ 真机老化验证（`TU_DARWIN_BO_CACHE_AGE_MS` 扫参、`tu_darwin_bo_cache_stats` 看 `cache_bytes`/峰值随空闲下降）。
- 故证据等级 **E1（仅静态审查）**：结论基于代码级逐行推理与补丁良构/上下文自洽，**未达 E2/E3**。

## 6. 风险与回滚

- **风险（低，因默认关）**：新代码不在默认路径触达；即便 `opd2515` 后续在 AdrenoMetal 侧把 `TU_DARWIN_BO_CACHE_IDLE_TRIM=1`（GPU-PREP §5 记 AdrenoMetal 默认置 1），本改动仅在该机上让老化生效，且复用既有安全的 `darwin_cache_evict`。
  - 亚秒粒度：秒级 `freed_s` 使 `AGE_MS<1000` 时首个 tick 即回收（`age_s=(ms+999)/1000` 至少 1）；如需 <1s 老化，须引入 `cached_ns`（见 §4 前置）。
- **回滚**：
  - 代码级：`git revert 44131f3`（仅动该 1 patch 文件），或整文件 `git checkout HEAD~1 -- patches/mesa/turnip-darwin-bo-cache-trim.patch`。
  - 运行级（不重编亦退旧）：`TU_DARWIN_BO_CACHE_AGE_MS=0`（关按龄 evict，仅保留原预算 trim + 定时器）；或既有 `TU_DARWIN_BO_CACHE_IDLE_TRIM=0`（关整条 idle 老化）。
  - 本仓报告级：删本报告 / revert 报告提交。
- **钉扎**：本轮**不改** `scripts/setup_build.sh` 的 `UNIXNU_COMMIT`（仍 `15ed6ae`）；`opd2515-gpu04` 系本地实验分支，未推、未进任何 defconfig 默认链。

## 7. 交总指挥 / 下一步（非本轮承诺）

1. 在有 Mesa 的构建机：`build-turnip-darwin.py --target host` + `check-turnip-darwin-host.py`，并把 `deferred_bo` 增加 “空闲超 AGE 后 `cache_bytes` 下降、在用项不被 evict” 断言（把本报告从 **E1→E2**）。
2. 决定跨进程 reclaim/notify 是否作为独立子项 GPU-04b：需先补 `darwin_devices[]` 与 hostsim 多进程场景（§4.1），且默认独立开关。
3. 若要把 AGE 老化在 `opd2515` 默认启用：须先 §5 的 host+E2/E3 达标，并按 `docs/LESSONS_LEARNED.md` 自检是否够格记 `L-XX`（普通单点调参不灌水）。
