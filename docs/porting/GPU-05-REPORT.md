# GPU-05 · oneplus 0031 「跨进程 reclaim / NoMemory retry / 角色预算 / 顶部 VA」移植 UniXNU 报告（工人 C，阶段 2 · GPU 线）

> 任务：在 UniXNU 本地分支 `opd2515-gpu05` 的 `patches/mesa/turnip-darwin-bo-cache-trim.patch` 上补齐 GPU-04 有意推迟的 0031 剩余机制：跨进程 `gpu-reclaim` notify、NoMemory retry ladder、按进程角色预算、小 BO 顶部 VA 分配。本仓仅新增本报告，未改构建钉扎、未部署、未推送。
> 参考源：`/Users/mac/Project/onepluspad-2pro-macos/userland/turnip/patches/0031-turnip-darwin-idle-trim-reclaim.patch`。
> 当前状态：UniXNU `opd2515-gpu05` 工作树已修改 `patches/mesa/turnip-darwin-bo-cache-trim.patch`，但**尚未本地提交**；本仓报告也**尚未提交**，等待总指挥确认提交策略冲突。

---

## 0. 一句话结论

**0031 的四层非 memory-pressure 回收路径已静态移植进 `turnip-darwin-bo-cache-trim.patch`，并在重建的 `tu_knl_darwin.cc` patch-stack base 上通过 `git apply --check` / `git apply` 验证。** 新增路径默认不改变既有分配行为：角色预算默认关闭；notify 仅在收到 `org.unixnu.opd2515.gpu-reclaim` 广播时触发本地 cached BO 归还；retry 只在 `kIOReturnNoMemory` 分支生效；顶部 VA 只对小 cached BO 优先尝试并允许回退。证据等级仍为 **E1 静态审查 + patch-stack apply 验证**，未编 Turnip、未跑 host smoke、未上 OPD2515。

| 事项 | 状态 |
|------|------|
| `org.unixnu.opd2515.gpu-reclaim` 跨进程通知 | ✅ 已接入，广播到达后调用本地 reclaim kick |
| 50ms 每进程通知节流 | ✅ `darwin_ask_reclaim()` 使用 `darwin_reclaim_posted_ns` 限频 |
| NoMemory 4/8/16/32/64ms retry ladder | ✅ `kIOReturnNoMemory` 分支接入 `darwin_retry_wait_for_reclaim()` |
| render server / 普通进程角色预算 | ✅ 已建模，默认关闭，环境变量 opt-in |
| 小 BO 独立预算 | ✅ `darwin_bo_cache_max_bo_bytes()`；`MAX_BO_MB` 优先，否则角色 small budget |
| 小 BO 顶部 VA 分配 | ✅ `darwin_allocate_iova_small()`，失败回退普通 `darwin_allocate_iova()` |
| 不释放在用 / fence-pending BO | ✅ 仍只经 `darwin_cache_evict()` / `darwin_cache_flush()` 安全路径 |
| 不依赖 macOS memory pressure | ✅ `notify_register_dispatch` 是独立跨进程触发路径 |
| 真实 Mesa full apply / 编译 / hostsmoke | ⛔ BLOCKED（本机无完整 Mesa tree / 构建环境） |
| UniXNU `opd2515-gpu05` 本地提交 | ⚠️ 未做，等待确认“只改报告”与“本地提交”冲突 |

---

## 1. 移植映射：0031 → UniXNU `bo-cache-trim`

| 一加 0031 | UniXNU 移植落点 | 处置 |
|---|---|---|
| `org.erhai.sm8750.gpu-reclaim` | `DARWIN_RECLAIM_NOTIFICATION = "org.unixnu.opd2515.gpu-reclaim"` | 命名改为 OPPO/UniXNU 项目前缀，避免冒用外部项目 namespace |
| `notify_post()` 广播 | `darwin_ask_reclaim()` | 分配失败首次进入 retry 时广播，通知其他 GPU 进程归还 cached BO |
| `notify_register_dispatch()` | `darwin_reclaim_notify_install()` | `pthread_once` 注册，回调仅触发本地 `darwin_kick_reclaim_now()` |
| 50ms throttle | `darwin_reclaim_posted_ns` | 每进程 50ms 最多一次 notify_post；重复失败不会形成通知风暴 |
| retry ladder `4/8/16/32/64ms` | `darwin_retry_wait_for_reclaim()` | `usleep(4000u << retries)`，最多 5 次，即 4/8/16/32/64ms |
| retry 后回收 | 同函数内 `darwin_reap_locked()` + `darwin_give_cache_back_now_locked()` | 每次等待后 reap retired/fence-passed entries，并尝试 age/flush cached BO |
| retry 全失败节流 | `darwin_retry_failed_ns` | 一轮 5 次仍失败后，1 秒内不再重复跑阶梯，避免忙等 |
| 成功恢复 | `darwin_retry_done(retries, true)` | 清除失败节流并按 1/10/100... 计数输出低频日志 |
| window / role budgets | `darwin_bo_cache_role_main_bytes()` / `darwin_bo_cache_role_small_bytes()` | 用 env opt-in 角色预算替代默认 hard-limit；未标定前不翻默认 |
| render server 大预算 | `TU_DARWIN_BO_CACHE_RENDER_SURFACES=6`, `TU_DARWIN_BO_CACHE_RENDER_SURFACE_MB=16`, small `16MiB` | 可 env 覆盖，当前无可靠自动角色探测，需 V6 真机标定 |
| 普通进程预算 | main `16MiB`, small `8MiB` | 可 env 覆盖；仅当 `TU_DARWIN_BO_CACHE_ROLE_BUDGETS=true` 时生效 |
| small BO top VA | `darwin_allocate_iova_small(..., top=true)` | 小 cached BO 优先 `darwin_va_alloc(..., true)` 顶部 hole；失败回退普通分配 |
| memory pressure 不触发 wired GPU reclaim | `darwin_reclaim_notify_install()` + retry path | 新增非 Darwin memory-pressure 的独立触发路径 |

---

## 2. 代码落点与行为边界

### 2.1 环境变量与默认值

所有 GPU-05 新能力均优先保持默认行为：

| 变量 | 默认 | 含义 |
|---|---:|---|
| `TU_DARWIN_BO_CACHE_ROLE_BUDGETS` | `false` | 开启角色预算；关闭时不改变原 `MAX_MB` / `MAX_BO_MB` 语义 |
| `TU_DARWIN_BO_CACHE_ROLE` | 空 | `render/server` 或 `client/other/small` 显式角色覆盖 |
| `TU_DARWIN_BO_CACHE_RENDER_SERVER` | `false` | 无自动探测下的显式 render-server 标记 |
| `TU_DARWIN_BO_CACHE_RENDER_SURFACES` | `6` | render server main surface 数 |
| `TU_DARWIN_BO_CACHE_RENDER_SURFACE_MB` | `16` | render server 单 surface MB |
| `TU_DARWIN_BO_CACHE_RENDER_SURFACE_SMALL_MB` | 未使用 | 预留；当前 small 使用角色默认/env |
| `TU_DARWIN_BO_CACHE_OTHER_MAIN_MB` | `16` | 普通进程 main cache MB |
| `TU_DARWIN_BO_CACHE_ROLE_MAIN_MB` | 空 | 强制覆盖 main cache MB，优先级最高 |
| `TU_DARWIN_BO_CACHE_ROLE_SMALL_MB` | 空 | 强制覆盖 small BO MB |
| `TU_DARWIN_BO_CACHE_MAX_MB` | 既有 | 强覆盖 main cache，优先级高于角色预算 |
| `TU_DARWIN_BO_CACHE_MAX_BO_MB` | 既有 | 强覆盖 small cache，优先级高于角色 small budget |
| `TU_DARWIN_BO_CACHE_AGE_MS` | `2000` | 沿用 GPU-04 老化阈值，`0` 关闭按龄回收 |
| `TU_DARWIN_BO_CACHE_IDLE_TRIM` | `false` | 沿用 GPU-04 总开关，新 retry/notify 不依赖它，但 idle timer 仍受它约束 |

注意：`darwin_reclaim_notify_install()` 在 `darwin_device_init()` 成功后注册。它是跨进程通知监听，不是默认改变缓存大小；广播到达后只释放安全可释放的 cached/retired resources。

### 2.2 跨进程 reclaim notify

新增流程：

```text
A 进程 BoAlloc 返回 kIOReturnNoMemory
  → darwin_retry_wait_for_reclaim(retries=0)
  → darwin_ask_reclaim()
  → notify_post("org.unixnu.opd2515.gpu-reclaim")
  → 其他进程 notify callback
  → p_atomic_inc(&darwin_memory_pressure)
  → darwin_kick_reclaim_now()
  → darwin_give_cache_back_now_locked()
```

安全边界：

- 回调拿 `darwin_stats_lock`，再拿 `retire->lock`；若 `darwin_stats_state != expected` 或 device 不存在则直接返回。
- 不遍历 `darwin_devices[]`，因为当前 UniXNU 建模仍是单 `darwin_stats_state` / `fence_watcher_dev`；这是有意缩小改动面，后续若支持多 device 需补 V6 场景。
- `notify_post` 每进程最多 50ms 一次。
- `notify_register_dispatch` token 为进程生命周期级注册，不做 device finish 注销；回调依赖 `darwin_stats_lock` 和 `darwin_stats_state` 清空避免 UAF。

### 2.3 NoMemory retry ladder

接入点：`darwin_bo_init()` 的 kernel `BoAlloc` 失败路径。

行为：

1. 首次失败：广播一次 reclaim，并等待 `4ms`。
2. 随后等待 `8/16/32/64ms`，共 5 次 retry。
3. 每次等待后锁住 retire，执行：
   - `darwin_reap_locked()`
   - `darwin_give_cache_back_now_locked()`（age + flush + rearm timer）
4. 若 ladder 全部失败：记录 `darwin_retry_failed_ns`，1 秒内不再重跑。
5. 若后续成功：`darwin_retry_done(..., true)` 清除失败节流，并在 1/10/100... 次结果时低频日志。

### 2.4 角色预算

`darwin_bo_cache_role_main_bytes()` / `darwin_bo_cache_role_small_bytes()` 只在 `TU_DARWIN_BO_CACHE_ROLE_BUDGETS=true` 时生效。`darwin_bo_cache_max_bytes()` / `darwin_bo_cache_max_bo_bytes()` 的优先级为：

```text
TU_DARWIN_BO_CACHE_MAX_MB / MAX_BO_MB 强覆盖
  > 角色预算（默认关闭）
  > 0（保持旧行为）
```

这满足“预算触发 reclaim request，而不是用硬限掩盖问题”的红线：预算关闭时不改变默认；预算开启时，`darwin_cache_put()` 仍只会拒绝超大 BO 入缓存或对已缓存项走安全 evict，不在分配路径直接拒绝应用请求。

### 2.5 小 BO 顶部 VA

`darwin_allocate_iova_small()` 仅对 `cacheable && max_bo_bytes && size <= max_bo_bytes` 的小 cached BO 尝试 top VA：

- top VA 分配使用现有 `darwin_va_alloc(va, size, os_page_size, true)`；
- 若分配失败，回退 `darwin_allocate_iova(dev, size, client_iova, flags, iova)`；
- 不改变非 cached、large BO、lazy VMA 或 `TU_BO_ALLOC_REPLAYABLE` 指定 client_iova 的普通路径。

---

## 3. 补丁良构与验证

### 3.1 UniXNU patch 结构

`patches/mesa/turnip-darwin-bo-cache-trim.patch` 当前包含 **13 个 hunk**，相对 GPU-04 基线新增 **235 行 / 删除 13 行**（patch 文件本身 diffstat）。

关键 hunk：

```text
@@ -140,8 +140,127      env / role budget helpers
@@ -668,10 +791,15     cache max bytes gate
@@ -686,6 +814,30      cache trim + idle arm
@@ -836,6 +988,221     age / idle cb / notify / retry / top VA helpers
@@ -871,7 +1238,10     darwin_bo_init retry counter + small cacheable gate
@@ -901,5 +1271,6      BoAlloc IOVA 路径接入 small top VA helper
@@ -929,5 +1300,11     kIOReturnNoMemory retry ladder
@@ -2125,7 +2506,10    device_init 安装 reclaim notify
@@ -2136,6 +2520,12    device_finish 先清 stats_state
```

### 3.2 已完成的静态验证

1. `python3 /tmp/gpu05_diffcheck.py /tmp/gpu05_bo_orig.patch /Users/mac/Project/UniXNU/patches/mesa/turnip-darwin-bo-cache-trim.patch /Users/mac/Project/UniXNU/patches/mesa/turnip-darwin-kmd.patch --recompute`  
   - 原始 old-side context/delete parity 保持。
   - 新 hunk 使用 kmd/stack context 校验，输出 `NEW-HUNK OK`。
   - 13 hunks `@@` self-consistent。

2. 重建真实 patch-stack base：  
   从 `turnip-darwin-kmd.patch` 生成 `src/freedreno/vulkan/tu_knl_darwin.cc` 初始 new-file（1622 行），再按 `scripts/data/adreno-compiler-inputs.json` 中 `turnip-darwin-kmd.patch` 与 `turnip-darwin-bo-cache-trim.patch` 之间的 Mesa patch 顺序，仅 apply 涉及 `src/freedreno/vulkan/tu_knl_darwin.cc` 的 patch：

   ```text
   turnip-gmem-mutable-swap.patch
   turnip-current-queue-priorities.patch
   turnip-frame-diagnostics.patch
   turnip-transient-attachments-in-gmem.patch
   turnip-darwin-submit-cuts.patch
   turnip-darwin-keep-device-after-restart.patch
   turnip-darwin-sweep-retired-on-cache-miss.patch
   turnip-darwin-bo-finish-clears-under-lock.patch
   turnip-darwin-runtime-capabilities.patch
   turnip-darwin-timeline-wait-many.patch
   turnip-phase1-observation.patch
   turnip-obs3-submit-manifest.patch
   turnip-m48-impw-seed-skip-and-surface-gen.patch
   ```

   该重建 base 位于 `/tmp/gpu05_stack_work`。

3. 当前编辑后的 `bo-cache-trim.patch` 在重建 base 上通过：

   ```bash
   git -C /tmp/gpu05_stack_work apply --check \
     --include=src/freedreno/vulkan/tu_knl_darwin.cc \
     /Users/mac/Project/UniXNU/patches/mesa/turnip-darwin-bo-cache-trim.patch
   ```

4. 实际 apply 后最终目标文件为 2784 行；关键 symbol 存在：

   ```text
   org.unixnu.opd2515.gpu-reclaim       1
   darwin_reclaim_notify_install        2
   darwin_retry_wait_for_reclaim        2
   darwin_bo_cache_role_main_bytes      2
   darwin_allocate_iova_small           2
   ```

### 3.3 未做 / BLOCKED

- ❌ 未跑完整 `python3 scripts/build-turnip-darwin.py --target host`：本机没有完整 Mesa tree 和构建环境。
- ❌ 未跑 `scripts/mesa_patch_identity.py::validate_recorded_patches`：需要 pinned Mesa 源码树反向 apply。
- ❌ 未编 Turnip / clang `-fsyntax-only`：依赖 Mesa internal headers 与 NativeAdrenoABI headers。
- ❌ 未跑 hostsim `deferred_bo`：没有构建产物。
- ❌ 未上 OPD2515 真机：无设备租约/现场验证。

因此本报告不声明性能/稳定性收益，不达到 E2/E3，不能据此把任何新默认设为 ON。

---

## 4. 红线核对

1. **不得释放在用资源**：仍只调用既有 `darwin_cache_evict()`；在用 / fence-pending BO 返回 `VK_NOT_READY`，不会被释放。`darwin_cache_flush()` 也只走该安全 evict 路径。
2. **不得用预算硬限掩盖问题**：角色预算默认关闭；开启时只控制 cache 容量和 small cacheable gate，不直接拒绝 app allocation。分配路径只在 `kIOReturnNoMemory` 上 retry/reclaim。
3. **不得依赖 macOS memory pressure 作为唯一触发**：新增 `notify_register_dispatch` 跨进程 reclaim notify；macOS pressure watcher 仍保留作为原有路径。
4. **不得破坏默认行为**：所有新 env 默认关闭/保持旧语义；notify 只在分配失败时发送；top VA 只在小 cached BO 且 small budget 生效时优先尝试。
5. **不得触碰 ABL Fastboot / userdata / boot 分区**：本轮只改 UniXNU patch 文件和本仓报告；无刷写、无部署、无 push。
6. **不得提交外部 fork**：`opd2515-gpu05` 仅本地工作树，未 commit、未 push。

---

## 5. 风险与待标定项

| 风险 | 当前处置 | 后续验证 |
|---|---|---|
| 一加 window-size 角色与 OPPO 12GB 内存不完全等价 | 默认关闭角色预算；用 env 覆盖 | V6 真机分别测 render server / client / small |
| 当前无可靠 in-process render-server 自动探测 | `TU_DARWIN_BO_CACHE_ROLE` / `TU_DARWIN_BO_CACHE_RENDER_SERVER` 显式 opt-in | hostsim 多进程 + 真机 App 场景确认角色标记 |
| 跨进程 notify 可能多进程同时回收 | 每进程 50ms post throttle；callback 只 reclaim safe cache | hostsim A/B 进程回收计数、日志风暴检查 |
| NoMemory retry 可能造成短延迟 | ladder 4/8/16/32/64ms；全失败后 1s throttle | deferred_bo 失败注入测最大等待 |
| top VA 分配可能引入碎片 | 失败回退普通 `darwin_allocate_iova()` | VA hole 统计 / `tu_darwin_bo_cache_stats[7]` 对比 |
| notify token 不注销 | 进程生命周期级 callback；device finish 先清 `darwin_stats_state` | hostsim finish-after-notify 竞态用例 |
| 仅目标文件重建 base，非完整 Mesa identity | `git apply --check` 已对 `tu_knl_darwin.cc` 通过 | 构建机跑完整 `validate_recorded_patches` |

---

## 6. 回滚方案

### 代码回滚

- UniXNU 当前未提交：若接受前需要撤销，直接恢复该文件：

  ```bash
  git -C /Users/mac/Project/UniXNU restore patches/mesa/turnip-darwin-bo-cache-trim.patch
  ```

- 若后续本地提交 GPU-05，可 revert 单个 commit；该 commit 应只包含 `patches/mesa/turnip-darwin-bo-cache-trim.patch`。

### 运行时回滚

- 关闭角色预算：`TU_DARWIN_BO_CACHE_ROLE_BUDGETS=0`（默认已是 off）。
- 关闭 idle trim：`TU_DARWIN_BO_CACHE_IDLE_TRIM=0`。
- 关闭按龄回收：`TU_DARWIN_BO_CACHE_AGE_MS=0`。
- 关闭整个 cache：`TU_DARWIN_BO_CACHE=0`（既有强回退，但性能会差）。

---

## 7. 需要总指挥确认的冲突

任务正文与派工脚注存在提交策略冲突：

- 正文要求：更新本仓 `docs/porting/GPU-05-REPORT.md`，并可能本地提交。
- 脚注要求：只修改 `docs/porting/GPU-05-REPORT.md`，**不要提交、不要推送、不要部署**。

当前处理：**按更严格脚注执行，仅落盘报告，不执行 `git commit`。** 如需纳入本地分支面板，请先明确是否允许本仓本地 commit；若要提交，建议 commit 范围仅本报告，UniXNU GPU-05 patch 是否同步本地 commit 也需单独确认。
