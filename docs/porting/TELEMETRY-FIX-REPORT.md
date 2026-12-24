# 遥测静默失效修复报告（runtime-v1 导出 → 零静默）

> 来源：[`GPU-01-RCA.md`](GPU-01-RCA.md) §9.3 发现的独立缺陷。该缺陷直接削弱 **V6 真机取证能力**，必须在阶段 1 真机批之前修好。
> **五件套**：① 缺陷与触发链 ② 修复 ③ Fail-before-Fix 对照 ④ 验证结果 ⑤ 风险/回滚/落码待办。
> 附录 A 为 GPU-01 §9.2 建议的 **BO 尺寸直方图补丁文本**（落点在 `board/`，由 D 的下一单落码）。

| 项 | 值 |
|---|---|
| 执行人 | 工人 B（攻坚流） |
| 日期 | 2026-12-24 |
| 本仓基线 | `sh/orch/orch_my13vh8p_9vc3o9/B` @ `3e02614`（本报告是本仓唯一改动） |
| 代码落点 | **`/Users/mac/Project/AdrenoMetal`，新分支 `opd2515-telemetry-fix`**（从 `opd2515` `c8365c7` 切出），提交 `88587d8`，**未 push** |
| 改动规模 | 3 文件 / +171 −18（含新增 114 行主机单测） |
| 主机验证 | **全部 PASS**（见 §4.1） |
| 真机验证 | **BLOCKED**（见 §4.3） |

---

## 一、缺陷与触发链（Fail）

### 1.1 一句话

**改写后的运行时删掉了 runtime-v1 统计记录，但十个 `nmb_device_*_counts` 导出仍然存在、仍然被每 250 ms / 10 s / 30 s 的定时器调用、并且只会无条件返回 `false`。** 前端对返回值只做 `if(...)` 判断，于是整行整行的遥测**凭空消失，不报错、不留痕**。

### 1.2 触发链（逐步 `file:line`，全部为 F）

> 路径相对 `/Users/mac/Project/AdrenoMetal`。**本节行号全部取自修复前的基线 `opd2515` @ `c8365c7`**；
> §2 起的行号取自修复后的 `opd2515-telemetry-fix` @ `88587d8`（Rust 侧 +17 行、前端 +20 行偏移）。

| 步 | 事件 | 位置 |
|---|---|---|
| 1 | 十个导出的函数体一律 `Err("runtime-v1 statistics schema is unavailable; use runtime-v2 memory and metrics snapshots".into())` | `bridge/NativeMetalObjects.rs:273, 284, 296, 307, 317, 329, 411, 426, 439, 669` |
| 2 | 这些 `Err` 进入 `guard(false, …)`：`Ok(Err(why)) => { set_error(why); fallback }`，**`fallback` 就是 `false`** | `bridge/NativeMetalObjects.rs:59-65` |
| 3 | 错误文本只落到**每线程**的 `nmb_last_error()`，**没有任何日志** | `bridge/NativeMetalObjects.rs:49-56`（`pub(crate) fn set_error`，写入 `:43` 的 `thread_local!` 缓冲） |
| 4 | 前端对返回值只写 `if(fn(...)) { row(...) }`，**没有 `else`**；`false` 时既不写行也不读 `nmb_last_error()` | `NativeBridgeMetalFrontend.mm:8131`（MEM）、`:8143`（MK/MKb/MKc/ML） |
| 5 | 更严重：`logClientMemory()` 对 `false` 直接 `return`，于是**整条按 2 的幂增长写一行的监控线从未写过任何东西** | `NativeBridgeMetalFrontend.mm:7407` `if(!nmb_device_memory_counts(gDevice,mc))return;` |
| 6 | 同样地 `logFlowCounts()` 的 `FL` 行也从未写过（受 `NATIVE_METAL_FLOW` 额外门控） | `NativeBridgeMetalFrontend.mm:7359` |

### 1.3 十个受影响的导出与它们带走的输出（F）

| # | 导出 | 位置（修复前） | 前端消费者 | 带走的输出 |
|---|---|---|---|---|
| 1 | `nmb_device_work_stats` | `:269-277` | `:7597`、`:8264` | 编译/消息/着色器缓存计数行 |
| 2 | `nmb_device_shader_cache_detail` | `:280-288` | `:8273`、`:8293` | 着色器缓存 24 字详表 |
| 3 | `nmb_device_texture_counts` | `:292-300` | `:8380` | 纹理影子拷贝行 |
| 4 | `nmb_device_flow_counts` | `:303-311` | `:7359`、`:8316` | **`FL` os_log 行** + 预热/调度行 |
| 5 | `nmb_device_fast_path_counts` | `:313-321` | `:8306` | 提交分组/命令池复用行 |
| 6 | `nmb_device_pass_counts` | `:325-333` | `:8222` | 渲染通道拆分行 |
| 7 | **`nmb_device_memory_counts`** | `:407-413` | **`:7407`**、`:8131` | **`MEM` 行 + 按 2 的幂增长的 os_log 行** |
| 8 | **`nmb_device_memory_kinds`** | `:422-430` | `:8143` | **`MK` / `MKb` / `MKc` / `ML` 四行** |
| 9 | `nmb_device_pipeline_counts` | `:435-443` | `:8258` | 驱动管线计数行 |
| 10 | `nmb_device_shader_cache_stats` | `:665-673` | `:7594` | `NmbShaderCacheStats` 结构 |

> **GPU-01 §9.3 只点了 2 个导出 / 5 行；实际是 10 个导出。** 本轮把范围核清并全部覆盖。

### 1.4 为什么这条最致命 —— `logClientMemory` 的注释自己说了（F）

`NativeBridgeMetalFrontend.mm:7389-7398` 的注释原文解释了那条增长线存在的理由：

> "a process the kernel ends within seconds of its start (**iconservicesagent, which reached 450 to 700 MiB of blocks in 2 to 6 s**) never reaches the 30 s line above"

**这正是 issue #85 的失败形态**：进程在 30 s 遥测周期到来之前就被内核杀掉。专门为此写的那条线，因为第 5 步的 `return` **一个字都没写过**。GPU-01 把 #85 的根因框架重判为「渲染后不回收」时，恰恰最需要这条线的数据。

### 1.5 违反了哪条纪律

**方案第七部分 · 工程纪律第 10 条「零静默」**：任何能力探测 / 统计路径失败时必须留下可见输出。
本缺陷是**双重静默**：源头（Rust）不记日志，消费端（前端）不看错误。

---

## 二、修复（Fix）

### 2.1 落点判定

| 候选落点 | 判定 |
|---|---|
| `board/`（本仓内核） | ❌ 不涉及。内核 `[agx]` 行工作正常 |
| **AdrenoMetal fork** | ✅ **全部改动在此**。按指令切本地新分支 `opd2515-telemetry-fix`，**未 push** |
| 本仓 `docs/porting/` | ✅ 仅本报告 |

### 2.2 设计取舍：**不**把 v1 从 v2 伪造出来

能不能"让导出真实工作"？逐字段核对后的结论是 **不能忠实重建**：

| v1 `mc[0..9]` 语义（`bridge/NativeMetalObjects.rs:420-422` 的文档注释） | runtime-v2 是否有等价字段（`NmbRuntimeMemory`，`:352-376`） |
|---|---|
| `mc[0]` 有 placement 的池块字节 | 🟡 近似 `shared_allocation_bytes + private_allocation_bytes` |
| `mc[1]` 其中已放置字节 | ✅ `shared_placed_bytes + private_placed_bytes` |
| `mc[2]` 空置保留池块字节 | ✅ `shared_idle_bytes + private_idle_bytes` |
| `mc[3]` dedicated 块字节 | ❌ **无** |
| `mc[4]` host import 字节 | ✅ `import_bytes` |
| `mc[5]` 累计分配字节 | ❌ **无**（`allocations_freed` 是次数不是字节） |
| `mc[6]`/`mc[7]` 活跃池块/dedicated 块**个数** | ❌ **无** |
| `mc[8]`/`mc[9]` GPU 池块 made/released | ❌ **无** |

**十个字段里有五个无法重建。** 把它们填 0 再按 v1 格式打印，等于**静默输出错误数字** —— 那是另一种、而且更坏的静默。

> **因此采用的方案**：① **源头零静默**（点名是哪个导出哑了）；② **消费端零静默**（说清哪些行缺席、为什么）；③ **只对唯一真正关键的那条线做真实修复**，并**改用 v2 的字段名**，绝不让读者把 v2 数字误读成 v1 语义。

### 2.3 改动一 · Rust 源头点名（`bridge/NativeMetalObjects.rs`）

新增 `v1_unavailable()`，插在 `guard()` 之后、`boxed()` 之前：

```rust
/// Zero silence for the retired runtime-v1 statistics schema. The rewritten runtime no longer keeps the v1 counter
/// records, so every `nmb_device_*_counts` export below answers `false`. Leaving the reason only in `nmb_last_error()`
/// made the frontend drop whole telemetry rows -- MEM, MK, MKb, MKc, ML and the per-doubling growth line -- with no
/// trace at all (OPPO-Pad-Mini-macOS-Release docs/porting/GPU-01-RCA.md 9.3). Name the export that went quiet once per
/// export per process on the runtime's stderr; with diag=1 the frontend redirects that to
/// <cache>/runtime-stderr.log (NativeBridgeMetalFrontend.mm native_bridge_metal_open).
fn v1_unavailable(export: &'static str) -> String {
    static SAID: std::sync::Mutex<Vec<&'static str>> = std::sync::Mutex::new(Vec::new());
    let why = format!("{export}: runtime-v1 statistics schema is unavailable; use runtime-v2 memory and metrics snapshots");
    let mut said = SAID.lock().unwrap_or_else(|poisoned| poisoned.into_inner());
    if !said.contains(&export) {
        said.push(export);
        eprintln!("NativeAdrenoMetal telemetry: {why}");
    }
    why
}
```

十处 `Err("runtime-v1 …".into())` 全部替换为 `Err(v1_unavailable("<导出名>"))`。

**三个设计点**：
1. **一次性**：这些导出来自 250 ms / 10 s / 30 s 定时器，逐次打印会变成日志风暴。按导出名去重，**每进程每导出一次**。
2. **stderr 而不是 `os_log`**：Rust 侧没有 `os_log` 绑定；而前端在 `diag=1` 下已经把运行时 stderr 重定向到 `<cache>/runtime-stderr.log`（`NativeBridgeMetalFrontend.mm:7461-7468`），Turnip 侧的 `darwin_cache_log` 同样用 `fprintf(stderr, …)` —— 与既有约定一致。
3. **错误文本现在带导出名**，所以 `nmb_last_error()` 也一并变得可诊断。

> 风格一致性核对：`std::sync::Mutex::new(Vec::new())` 作为 `static` 需要 const 构造（`Mutex::new` 自 1.63、`Vec::new` 均为 const fn）；`unwrap_or_else(|poisoned| poisoned.into_inner())` 的毒化恢复与 `bridge/NativeMetalBufferArena.rs:29-30` 同款；内联格式参数 `{export}` / `{why}` 在同文件 `:69` 已有先例。

### 2.4 改动二 · 前端消费端点名（`NativeBridgeMetalFrontend.mm`）

两个 `if` 各补一个 `else`，各写**一行**说明哪些行缺席：

```c
  } else {
   // Zero silence: the runtime-v1 schema is retired, so this row and the MK/MKb/MKc/ML rows below are absent. Say so in
   // one row instead of dropping five without a word; nmb_last_error and the runtime's stderr name the export.
   row("%s","MEM off: runtime-v1 memory_counts gone; MEM/MK/MKb/MKc/ML absent (see stderr)");
  }
...
  } else {
   row("%s","MK off: runtime-v1 memory_kinds gone; block size-class rows absent (see stderr)");
  }
```

**为什么只补这两处、不补其余八处**：`native_bridge_metal_telemetry` 的每行被硬截断到 **90 字符**，且内核只保留**前 48 行**（`:8104-8105` 的 `row` lambda 与 `:8099-8101` 注释，均为修复后行号）。给十个导出各加一行会吃掉 1/5 的行预算且互相挤掉有用数据。**源头的 stderr 日志已经点名了全部十个**；遥测行只为 V6 最需要的内存五行留下显式标记。两行实测 **77 / 79 字符**，不会被截断（§4.1 的单测断言了这一点）。

### 2.5 改动三 · 真实修复那条增长线（`NativeBridgeMetalFrontend.mm` `logClientMemory`）

改用 runtime-v2 快照，并**改前缀为 `memory2:`、改用 v2 字段名**：

```c
  NmbRuntimeMemory m={};uint64_t pg[16]={};
  // Was nmb_device_memory_counts, whose runtime-v1 schema is retired: it answered false on every tick, so this line --
  // the one that catches a process the kernel ends within seconds of its start -- never wrote anything. Read the
  // runtime-v2 snapshot instead and keep the v2 field names, so no reader mistakes these for the v1 figures.
  if(!nmb_device_runtime_memory(gDevice,&m) || m.version!=2) {
   static bool said;
   if(!said) {
    said=true;
    os_log_error(OS_LOG_DEFAULT,"NativeAdrenoMetal memory2: runtime-v2 snapshot unavailable (version=%llu, SHENG_DIAG must be exactly \"1\"): the growth line is off: %{public}s",
     (unsigned long long)m.version,nmb_last_error());
   }
   return;
  }
  const uint64_t allocation=m.shared_allocation_bytes+m.private_allocation_bytes;
  if(allocation<next)return;
  while(next<=allocation)next<<=1;
```

**补上的第三处静默**：`diagOn()` 只要求 `SHENG_DIAG` **存在**（`:254`），而 Rust 侧的 `nmb_device_runtime_memory` 要求它**恰好等于 `"1"`**（`bridge/NativeMetalObjects.rs:383`，修复后行号；修复前 `:366`）。`SHENG_DIAG=2` 会让 `diagOn()` 为真而快照为假 —— 原先也是静默 `return`。现在会一次性报错说明。

**`%{public}s` 而不是 `%s`**：`os_log` 默认把 `%s` 脱敏成 `<private>`，那等于白记。本文件全部 8 处字符串 `os_log` 都用 `%{public}s`，**零处**用裸 `%s`（§4.1 的静态检查守住这一点）。

---

## 三、Fail-before-Fix 对照

### 3.1 失效侧（基线 `opd2515` @ `c8365c7`）

**结构复现**（`/tmp/amfix/fbf.cpp`，以返回 `false` 的桩复现 `if(export(...)) row(...)` 的确切形状；**不是**真函数）：

```
baseline rows=0
fixed    rows=1
PASS: silence before = 0 row(s); after = 1 row(s)
```

即：基线下该 `if` **一行不写**；修复后写一行。真机侧的失效表现是**五行 + 一条 os_log 全部不存在**，这一点只能由 §4.3 的 V6 验证。

### 3.2 修复后这五行应该输出什么

| 场景 | 预期输出 |
|---|---|
| **A. v1 仍然退休（当前代码的真实状态）** | **遥测表**多出两行：<br>`MEM off: runtime-v1 memory_counts gone; MEM/MK/MKb/MKc/ML absent (see stderr)`<br>`MK off: runtime-v1 memory_kinds gone; block size-class rows absent (see stderr)`<br>**运行时 stderr**（`<cache>/runtime-stderr.log`，`diag=1`）每个导出**恰好一行**，共十行：<br>`NativeAdrenoMetal telemetry: nmb_device_memory_counts: runtime-v1 statistics schema is unavailable; use runtime-v2 memory and metrics snapshots`<br>（其余九行同形，导出名不同）<br>**os_log** 在块字节每翻一倍时写一行 `NativeAdrenoMetal memory2: allocation …M placed …M idle …M reserve …M texture …M held …M imported …M buffers …M/…M \| purgeable … \| discarded …` |
| **B. 将来有人把 v1 接回 v2（或恢复记录）** | 两条 `… off:` 行消失，原来的 `MEM` / `MK` / `MKb` / `MKc` / `ML` 五行恢复；stderr 不再有 `telemetry:` 行 |
| **C. `SHENG_DIAG` 存在但不等于 `"1"`** | os_log 一次性错误：`NativeAdrenoMetal memory2: runtime-v2 snapshot unavailable (version=0, SHENG_DIAG must be exactly "1"): the growth line is off: <nmb_last_error>` |

**判据（给 V6 执行人）**：开 `diag=1` 后，`<cache>/runtime-stderr.log` 里**必须**出现 `NativeAdrenoMetal telemetry:` 行；遥测表里 `MEM off:` / `MK off:` **必须**出现或 `MEM`/`MK` 本体出现 —— **三者全无 = 修复未生效**。

### 3.3 字段语义对照（防止把 v2 当 v1 读）

| 旧 `memory:` 字段（v1） | 新 `memory2:` 字段（v2） | 说明 |
|---|---|---|
| `pooled` | `allocation` | v2 的 `shared+private allocation_bytes` |
| `placed` | `placed` | `shared+private placed_bytes` |
| `empty` | `idle` | `shared+private idle_bytes` |
| `dedicated` | — **已移除** | v2 无等价字段，**不编造** |
| `imported` | `imported` | `import_bytes` |
| `blocks %llu+%llu`（个数） | — **已移除** | v2 无块计数 |
| — | `reserve` **新增** | `shared+private reserve_bytes`（GPU-01 §4.3 M6 关心的量） |
| — | `texture` / `held` **新增** | `texture_block_bytes` / `texture_block_held_bytes` |
| — | `buffers` **新增** | `shared_buffer_bytes` / `private_buffer_bytes` |

> 前缀从 `memory:` 改为 `memory2:` 是**刻意的**：语义变了就必须换名。已核实本仓 `scripts/daily_workload.py` 的 `parse_agx_mem()` 解析的是**内核 `[agx]` 行**，不碰这条 os_log，全仓也没有其他解析方 → **无下游破坏**。

---

## 四、验证

### 4.1 主机验证（全部 **PASS**）

| # | 检查 | 命令 | 结果 |
|---|---|---|---|
| H1 | 前端 host 编译（`-Werror`，与 UniXNU `check-native-metal-frontend-host.py:31` 同口径） | `xcrun clang++ -std=c++17 -fobjc-arc -O1 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-deprecated-declarations -I . -c NativeBridgeMetalFrontend.mm` | **PASS**（基线亦 PASS，用于对照） |
| H2 | 前端 **arm64-apple-ios17.0** 交叉编译（同脚本 `:35-36`） | 同上 + `-target arm64-apple-ios17.0 -isysroot $(xcrun --sdk iphoneos --show-sdk-path)` | **PASS** |
| H3 | **新增主机单测** `bridge/telemetry_silence_host.cpp` | `xcrun clang++ -std=c++17 -Wall -Wextra -Werror bridge/telemetry_silence_host.cpp -o t && ./t` | **PASS**（10 导出 / 2 行） |
| H4 | 既有独立主机测试回归（不依赖 bridge 静态库） | `xcrun clang++ … bridge/queue_priority_host.cpp && ./a.out` | **PASS**（`PASS current queue priorities: …`，未受影响） |
| H5 | Rust 静态检查 | `v1_unavailable` 定义 **1** 处、调用 **10** 处、残留旧错误串 **0** 处；花括号平衡差值 **0** | **PASS** |
| H6 | `os_log` 脱敏检查 | 全文裸 `%s` 的 `os_log` 调用数 = **0**（约定为 `%{public}s`） | **PASS** |
| H7 | Fail-before-Fix 结构复现 | `/tmp/amfix/fbf.cpp` | **PASS**（before 0 行 / after 1 行） |

`telemetry_silence_host` 断言的两条不变量：
1. **每个退休导出被点名恰好一次**：十个导出各记一行；再跑 100 轮**不增加任何日志行**；每行只含自己的导出名。
2. **替换行能活过 90 字符截断**：实测 **77** 与 **79** 字符。

> H3 这条单测是**新增的常驻回归**（提交在同一分支）。它无法编译 Rust，只能守住算法与行长，这一点在文件头注释里写明了。

### 4.2 无法在主机验证的部分

| 项 | 原因 |
|---|---|
| **Rust 侧编译** | 本机**无 Rust 工具链**（`rustc`/`cargo`/`rustfmt` 均 not found），且 `bridge/NativeMetalObjects.rs` 依赖 `metal2vulkan_runtime` crate —— 该 crate 源码本机不可得（见 GPU-01 §2）。→ **只做了评审 + 静态检查（H5）**，未编译 |
| **完整 `check-native-metal-frontend-host.py`** | 需要 `scripts/build-adreno-metal-bridge.py` 产出 `libadreno_metal_bridge.a`（需 Rust + 上述 crate），且需 MoltenVK（`/opt/homebrew/lib/libMoltenVK.dylib` 不存在） |

### 4.3 真机验证 — **BLOCKED**

| 待验项 | 判据 | 阻塞原因 |
|---|---|---|
| T1 十行 `NativeAdrenoMetal telemetry:` 出现在 `<cache>/runtime-stderr.log` | §3.2 场景 A | 需出镜像 + 真机 `diag=1`，并入 **V6** |
| T2 遥测表出现 `MEM off:` / `MK off:` 两行 | 同上 | 同上 |
| T3 `memory2:` 增长线在块字节翻倍时写出 | 同上 | 同上；**这是本修复最重要的一条**，直接给 GPU-01 §9.4 的 G1 供数 |
| T4 一次性语义成立（长时间运行不刷屏） | stderr 中每个导出仅一行 | 同上 |
| T5 `-Werror` 之外的运行时回归（`row()` 行预算、os_log 速率） | 遥测表仍 ≤48 行 | 同上 |

> **必须纳入 V6 的 boot-arg**：`diag=1`（GPU-01 §9.1.1 已建议扩充 `PHASE1-RUNBOOK.md` 的 V6 步骤 1）。本修复的全部真机判据都依赖它。

---

## 五、风险、回滚与落码待办

### 5.1 风险

| 风险 | 等级 | 缓解 |
|---|---|---|
| Rust 侧未编译，可能有语法/借用错误 | **中** | H5 静态检查 + 刻意写成最简形态（无泛型、无生命周期、无新 import）；三处风格均在同文件/同仓有先例。**落 fork 前必须在有 Rust 工具链的构建机上编一次** |
| `eprintln!` 在未重定向 stderr 的进程里打到控制台 | 低 | 一次性；且仅在这些导出被调用时（`diag=1` 才有定时器） |
| `static SAID` 的 `Mutex` 在极早期初始化竞争 | 低 | const 构造，无惰性初始化；毒化已恢复 |
| `memory2:` 前缀变更破坏下游解析 | **已排除** | 全仓 grep 确认无解析方（§3.3） |
| 遥测表多两行挤掉后面的行 | 低 | 只在 v1 失效时出现，而此时原本就少五行 → **净减 3 行** |
| `os_log_error` 速率 | 低 | `static bool said` 一次性 |

### 5.2 回滚

```bash
cd /Users/mac/Project/AdrenoMetal
git checkout opd2515            # 回到 c8365c7，分支 opd2515 未被触碰
git branch -D opd2515-telemetry-fix   # 需要时彻底丢弃
```
单文件回滚：`git checkout opd2515 -- NativeBridgeMetalFrontend.mm` 或 `-- bridge/NativeMetalObjects.rs`。
**本仓零风险**：本轮对本仓只新增了这份文档。

### 5.3 落码待办（**不在我的可改范围，请指挥部派工**）

> 📌 **本表的 6 条已与安全线新增的 4 条合并，整理为统一的「移交清单」**（含建议承接工人与优先级），见
> [`SECURITY-BOUNDARY.md`](SECURITY-BOUNDARY.md) **附录 A**。指挥部收尾派工请以该附录为准，本表保留原始出处。

| # | 事项 | 落点 | 归属 |
|---|---|---|---|
| 1 | **在有 Rust 工具链的构建机上编译 `opd2515-telemetry-fix`** 并跑 `check-native-metal-frontend-host.py` | 构建机 | 任何工人，**先于 push** |
| 2 | 把 `bridge/telemetry_silence_host.cpp` 接进 `UniXNU/scripts/check-native-metal-frontend-host.py`（仿 `:47-50` 的 `queue_priority_host` 写法，2 行） | UniXNU | E（自动化） |
| 3 | V6 步骤 1 加 `diag=1`（GPU-01 §9.1.1 已给建议） | `docs/porting/PHASE1-RUNBOOK.md` | 指挥部 |
| 4 | 差距矩阵新增一条「GPU 遥测可观测性：runtime-v1 导出静默失效」，状态 **主机测试通过 / 等待 V6** | `docs/porting/FEATURE-GAP-MATRIX.md` | A 或 E |
| 5 | **附录 A 的 BO 尺寸直方图补丁落码** | `board/opd2515/package/Opd2515AgxAccelerator.cpp` | **D 的下一单** |
| 6 | 长期：要么把十个 v1 导出接到 v2、要么从 `bridge/NativeMetalObjects.h` 与前端一并删除。**保留一个永远返回 false 的导出本身就是债** | AdrenoMetal | GPU 线 |

---

## 附录 A · BO 尺寸直方图补丁（`board/`，D 的下一单落码）

来源：[`GPU-01-RCA.md`](GPU-01-RCA.md) §9.2 / §6.4 —— 均值 1.53–1.54 MiB/BO **无法**区分「集中在 1.5 MiB 档」与「1.0/2.0 双峰」，必须要直方图。

### A.1 补丁已验证的事项

| 检查 | 结果 |
|---|---|
| `git apply --check` 对 `3e02614` 的 `board/opd2515/package/Opd2515AgxAccelerator.cpp` | **干净应用，零 offset** |
| 在 `/tmp` 的**副本**上实际应用（**从未写入 `board/`**） | OK，+38 行 |
| 应用后花括号 / 圆括号平衡差值 | **0 / 0** |
| 格式串占位符 vs 实参 | `%s`+`%d`+9×`%u`+9×`%llu` = **20** vs 实参 **20** ✓ |
| **分档边界 vs Turnip `darwin_size_class()`** | 独立 C++ 单测 **PASS**：1–2 MiB binade 的尺寸档恰好落在 **4 个互不相同的桶**（1.25/1.50/1.75/2.00），正是所需的区分力 |

> ⚠️ **未验证**：内核编译（需 XNU 头与交叉工具链）、`driver_obj_audit.py` 的栈帧/弱导入门禁、真机输出。落码者必须补上。
> 设计上已为审计让路：**不用查表、不产生 rodata 符号**，只用比较链；`hist[9]`+`histBytes[9]` = 36+72 = **108 B 栈**，远低于 512 B 门限（`driver_obj_audit.py:31`）。

### A.2 设计要点

1. **桶边界对齐 Turnip 的 `darwin_size_class()` 网格**（`turnip-darwin-kmd.patch:813-822`），而不是一加的 5 档粗分 —— 一加的 `<1MiB / 1–16 / 16–64 / ≥64 / imports` 会把 1.0/1.25/1.5/1.75/2.0 全部压进同一个桶，**恰好丢掉本题需要的那个维度**。
2. **单独一行**（`[agx] <name>(<pid>): hist …`），不改原 `[agx]` 行的形状 —— `scripts/daily_workload.py:405` 的 `parse_agx_mem()` 依赖它（本仓 `:571` 以 `gpu agx` 的输出喂它）。
3. **并发契约照旧**：计数全部是既有逐槽循环内的**局部变量**，不引入任何新共享状态；锁序仍是 `agx_clients_lock` → `IOLockTryLock(c->lock_)`，busy 客户端只计数不等待（`Opd2515AgxAccelerator.cpp:1559-1560` 注释原文：「agx_clients_lock, then each connection's lock_ TRIED (the order stop() uses); a connection busy in its own lock is counted as busy, not waited for」）。
4. 只改 `usbconDump()`（生命周期语义的 `[agx]` 行），**不动** `renderRows()` —— 后者已有 `largest` + metadata 名，且其 `subs` 是窗口语义（GPU-01 §1.5）。

### A.3 补丁文本

> 保存为 `/tmp/agx-hist.patch` 后 `git apply /tmp/agx-hist.patch`。**缩进为制表符**，复制时勿转空格。

```diff
diff --git a/board/opd2515/package/Opd2515AgxAccelerator.cpp b/board/opd2515/package/Opd2515AgxAccelerator.cpp
--- a/board/opd2515/package/Opd2515AgxAccelerator.cpp
+++ b/board/opd2515/package/Opd2515AgxAccelerator.cpp
@@ -1760,6 +1760,26 @@
 opd2515_agx_get_rt_nc(void)
 {
 	return __atomic_load_n(&gAgxRtNc, __ATOMIC_ACQUIRE);
 }
+
+/*
+ * GPU-01 (docs/porting/GPU-01-RCA.md 9.2): the size bucket of one BO. The edges follow Turnip's darwin_size_class()
+ * grid in the 1-2 MiB binade (1.00 / 1.25 / 1.50 / 1.75 / 2.00 MiB, turnip-darwin-kmd.patch:813-822), so the row tells
+ * "almost every BO sits in the 1.5 MiB class" apart from "half at 1.0 MiB and half at 2.0 MiB" -- the 1.53-1.54 MiB/BO
+ * mean of issue #85 cannot. Comparisons only: no table, no rodata symbol, nothing for driver_obj_audit.py to weigh.
+ */
+static inline unsigned
+agx_hist_bucket(uint64_t bytes)
+{
+	if (bytes <= (64ull << 10)) return 0;
+	if (bytes <= (256ull << 10)) return 1;
+	if (bytes <= (1024ull << 10)) return 2;
+	if (bytes <= (1280ull << 10)) return 3;
+	if (bytes <= (1536ull << 10)) return 4;
+	if (bytes <= (1792ull << 10)) return 5;
+	if (bytes <= (2048ull << 10)) return 6;
+	if (bytes <= (16ull << 20)) return 7;
+	return 8;
+}
 
 __attribute__((noinline))
@@ -1816,42 +1836,60 @@
 		const uint32_t cap = c->cap_;
 		uint64_t own = 0, imp = 0, big = 0;
 		uint32_t bos = 0, views = 0;
+		uint32_t hist[9] = {}; uint64_t histBytes[9] = {};   /* GPU-01: BO size buckets (agx_hist_bucket) */
 		for (uint32_t i = 0; i < cap; i++) {
 			const AGXBo * b = &c->bos_[i];
 
 			if (b->handle == 0 || b->memory == NULL) {
 				continue;
 			}
 			bos++;
 			if (b->imported) {
 				imp += b->bytes;
 			} else {
 				own += b->bytes;
 				if (b->view != NULL) {
 					views++;
 				}
 			}
 			if (b->bytes > big) {
 				big = b->bytes;
 			}
+			{
+				const unsigned bucket = agx_hist_bucket(b->bytes);   /* GPU-01: one bucket per live BO */
+				hist[bucket]++;
+				histBytes[bucket] += b->bytes;
+			}
 		}
 		const uint32_t refus = (uint32_t)__atomic_load_n(&c->own_refused_, __ATOMIC_RELAXED);   /* T7.2: cap refusals */
 		IOLockUnlock(c->lock_);
 		ownAll += own;
 		impAll += imp;
 		/* (name_ and pid_ are set once at birth; the connection stays linked while agx_clients_lock is held) */
 		sm8845_usbcon_printf(
 		    "[agx] %s(%d): wc=%u kfp=%u subs=%u walk=%lluus(max=%llu) clean=%u(%lluus/max=%llu) inv=%u wait=%u(%lluus,>=9ms=%u) man=%u(skip=%u,kb=%llu) bos=%u/%u own=%lluMB imp=%lluMB views=%u largest=%lluKB refus=%u\r\n",
 		    c->name_, c->pid_, wc, kfp, subs,
 		    (unsigned long long)(subs ? (lookNs / 1000ull) / subs : 0ull),
 		    (unsigned long long)(lookMaxNs / 1000ull),
 		    csubs,
 		    (unsigned long long)(csubs ? (cleanNs / 1000ull) / csubs : 0ull),
 		    (unsigned long long)(cleanMaxNs / 1000ull),
 		    invw, waits,
 		    (unsigned long long)(waits ? (waitNs / 1000ull) / waits : 0ull),
 		    longw, msubs, mskips, (unsigned long long)mckb,
 		    bos, cap, (unsigned long long)(own >> 20), (unsigned long long)(imp >> 20), views,
 		    (unsigned long long)(big >> 10), refus);
+		/* GPU-01: the same buffers by size. A separate row, so the row above keeps its shape for parse_agx_mem(). */
+		if (bos != 0) {
+			sm8845_usbcon_printf(
+			    "[agx] %s(%d): hist 64K/256K/1M/1.25M/1.5M/1.75M/2M/16M/+ = %u/%u/%u/%u/%u/%u/%u/%u/%u"
+			    " MB %llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu/%llu\r\n",
+			    c->name_, c->pid_, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7], hist[8],
+			    (unsigned long long)(histBytes[0] >> 20), (unsigned long long)(histBytes[1] >> 20),
+			    (unsigned long long)(histBytes[2] >> 20), (unsigned long long)(histBytes[3] >> 20),
+			    (unsigned long long)(histBytes[4] >> 20), (unsigned long long)(histBytes[5] >> 20),
+			    (unsigned long long)(histBytes[6] >> 20), (unsigned long long)(histBytes[7] >> 20),
+			    (unsigned long long)(histBytes[8] >> 20));
+		}
 	}
 	IOLockUnlock(agx_clients_lock);
```

### A.4 落码后预期输出

```
[agx] WindowServer(142): wc=2 kfp=3 subs=0 ... bos=206/256 own=315MB imp=12MB views=204 largest=4096KB refus=0
[agx] WindowServer(142): hist 64K/256K/1M/1.25M/1.5M/1.75M/2M/16M/+ = 1/3/8/4/186/2/1/1/0 MB 0/0/8/5/279/3/2/16/0
```
→ 一眼看出 **186 个 BO 落在 1.5 MiB 档、合计 279 MB**（即 GPU-01 §6.4 的假说 **H-A** 成立），或看到 1.0/2.0 两列各占一半（假说 **H-B**）。这是 GPU-01 §9.4 的缺口 **G4**。

---

## 附录 B · 复现命令（全部只读或在 `/tmp` 内）

```bash
AM=/Users/mac/Project/AdrenoMetal

# 修复前后对照编译（H1 / H2）
git -C "$AM" checkout opd2515                  # 基线
xcrun clang++ -std=c++17 -fobjc-arc -O1 -Wall -Wextra -Werror \
  -Wno-unused-parameter -Wno-deprecated-declarations -I "$AM" \
  -c "$AM/NativeBridgeMetalFrontend.mm" -o /tmp/frontend-baseline.o
git -C "$AM" checkout opd2515-telemetry-fix    # 修复
xcrun clang++ -std=c++17 -fobjc-arc -O1 -Wall -Wextra -Werror \
  -Wno-unused-parameter -Wno-deprecated-declarations -I "$AM" \
  -c "$AM/NativeBridgeMetalFrontend.mm" -o /tmp/frontend-fixed.o
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun clang++ -target arm64-apple-ios17.0 -isysroot "$SDK" -std=c++17 -fobjc-arc -O1 \
  -Wall -Wextra -Werror -Wno-unused-parameter -Wno-deprecated-declarations -I "$AM" \
  -c "$AM/NativeBridgeMetalFrontend.mm" -o /tmp/frontend-ios.o

# 新增主机单测（H3）与既有回归（H4）
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$AM/bridge/telemetry_silence_host.cpp" -o /tmp/t && /tmp/t
xcrun clang++ -std=c++17 -Wall -Wextra -Werror "$AM/bridge/queue_priority_host.cpp"    -o /tmp/q && /tmp/q

# Rust 静态检查（H5）与 os_log 脱敏检查（H6）
grep -c '^fn v1_unavailable'   "$AM/bridge/NativeMetalObjects.rs"      # 1
grep -c 'Err(v1_unavailable('  "$AM/bridge/NativeMetalObjects.rs"      # 10
grep -c 'statistics schema is unavailable; use runtime-v2 memory and metrics snapshots".into()' \
                               "$AM/bridge/NativeMetalObjects.rs"      # 0
grep -c 'os_log[a-z_]*(OS_LOG_DEFAULT,"[^"]*[^}]%s' "$AM/NativeBridgeMetalFrontend.mm"   # 0

# 直方图补丁（附录 A）：只检查、不写入 board/
git apply --check --verbose /tmp/agx-hist.patch
```

---

*关联文档：[GPU-01-RCA.md](./GPU-01-RCA.md) §9.2 / §9.3 / §9.4、[PHASE1-RUNBOOK.md](./PHASE1-RUNBOOK.md) V6、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md) T7。*
