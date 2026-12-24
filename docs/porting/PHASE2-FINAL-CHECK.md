# Phase 2 启动批 · 终检报告

> 业主要求的最后一道检查。执行人：工人 **B**（攻坚流）。日期：**2026-12-24**。
> 面板已把 A/C/D/E 四条工人分支并入本工作树；本文记录**合并完整性、门禁实跑、一致性、外仓状态**的逐项核查结论与当场修补。

| 项 | 值 |
|---|---|
| 终检分支 | `sh/orch/orch_my13vh8p_9vc3o9/B` |
| 终检前 HEAD | `149e12b`（A 的 fast-forward） |
| 冲突解决后 | `d49910c`（`Merge branch '…/C'`，真正的二父合并） |
| 本文提交 | 见末尾「终检: Phase 2 启动批完整性核查与修补」 |

---

## 〇、结论速览

| 核查项 | 结论 |
|---|---|
| 一① 各工人提交是否都在 | ✅ **完整**（修补了一处：C 的合并原处于冲突未提交状态，补成真正的 merge commit，C 的 11 个提交现已成为 HEAD 祖先） |
| 一② `preflight_audit.py` 登记表冲突 | ✅ **已修**（双方意图全保留，6 条新登记；45 条零重复、零丢失，常量与源文件齐全） |
| 二 门禁实跑 | ✅ **三项全绿**：hygiene `0 error`、preflight `--no-cache` **84 passed / 1 skipped**、`--verify-pins` **19/19** |
| 三① `UNIXNU_COMMIT` 三处一致 | ✅ **一致**（均 `15ed6ae`）；顺手修正 `BASELINE.md` 里"pins/ 仅含 apple.lock.toml"的过期表述 |
| 三② CHANGELOG 后半批 | ✅ **已补全**（新增 10 组条目，统一标「主机测试通过，待真机 E3」；并修正一处错误的补丁文件名） |
| 三③ 越级表述抽查 | ✅ **未发现越级**；反而更新了一条**过时的低估**（遥测修复已交付，矩阵仍写"未实现"→ 改为"主机测试通过"并加限定） |
| 四 外仓分支 | ✅ **都在、都未 push**；**发现两处需处置**：`opd2515-pipe2` 是已入 pin 的重复提交、`opd2515-gpu05` 工作树有未提交改动 |

---

## 一、合并完整性

### 1.1 先处理：`scripts/preflight_audit.py` 冲突

**状态**：合并 C 时该文件处于 `UU`（both modified），冲突位于 Gate C 登记表。

| 侧 | 登记内容 |
|---|---|
| `HEAD`（D 已先行并入） | `agx_exit_reclaim_host_test`、`wifi_roam_host_test`、`usb_role_host_test`、`stylus_lift_host_test`、`agx_bo_hist_host_test` |
| `…/C` | `agx_recovery_host_test` |

**解决方式：两边意图全部保留，共 6 条**，并按「GPU 线在前、硬件体验批在后」重排、加一行说明注释。**没有任何一侧被丢弃。**

**解决后的核对（全部通过）**：

| 核对 | 结果 |
|---|---|
| 冲突标记残留 | **0**（`grep '^<<<<<<<\|^=======$\|^>>>>>>>'` 零命中） |
| Python 语法 | `ast.parse` **OK** |
| 登记表条目数 | **45**（C 收尾 AST 复扫当前 `cpp_suites` 条目数；B 原计数按当时局部口径记录，最终以本合并树复扫为准） |
| 重复条目 | **0**（`Counter` 全量扫描 + 全文件 label 去重扫描均无） |
| 任务书要求的 9 项是否齐全 | ✅ 见下表 |

| 要求登记项 | 登记位置 | 源文件 | `--no-cache` 实跑 |
|---|---|---|---|
| `test_pipe2_abi` | `preflight_audit.py:1333-1339`（独立于 Gate C 列表） | `tests/test_pipe2_abi.py` | **PASS**（10 tests） |
| UFS **AH8 向量** | 并入 `ufs_suspend_host_test` 登记 | `tests/ufs_suspend_host_test.cpp`（`hibern8` 断言 4 处） | **ALL PASS 19/19 suites** |
| `agx_recovery` | Gate C 列表（C 侧） | `board/opd2515/agx_recovery_host_test.cpp` | **PASS** |
| `agx_exit_reclaim` | Gate C 列表（D 侧） | `board/opd2515/agx_exit_reclaim_host_test.cpp` | **PASS** |
| `wifi_roam` | 同上 | `board/opd2515/wifi_roam_host_test.cpp` | **PASS** |
| `usb_role` | 同上 | `board/opd2515/usb_role_host_test.cpp` | **PASS** |
| `stylus_lift` | 同上 | `board/opd2515/stylus_lift_host_test.cpp` | **PASS** |
| `agx_bo_hist` | 同上 | `board/opd2515/agx_bo_hist_host_test.cpp` | **PASS** |
| `tfa9866` | Gate C 列表（先前已有） | `tests/tfa9866_host_test.cpp` | **PASS**（2/2 + PWR-05 resume/periph） |

> ⚠️ **一处必须记录的修补**：解决冲突后 `git status` 已不显示 `UU`，但 `.git/worktrees/…/MERGE_HEAD` 仍在（worktree 的 `.git` 是文件不是目录，`ls .git/MERGE_HEAD` 会误报不存在）。
> 若此时直接 `git commit` 普通提交，**C 的 11 个提交只会以文件内容形式存在、不会成为 HEAD 的祖先**，面板后续按序合并会把 C 判为"未合并"。
> 已按正规方式提交为 **二父 merge commit `d49910c`**，核验 `bad6376` / `31622a2` / `4ffef75` / `456cabb` 均已 `IN-TREE`。

### 1.2 工人报告过的提交逐一核对

| 提交 | 主题 | 结论 |
|---|---|---|
| `bad6376` | DEV-01 pipe2 钉扎 `3af1880`→`15ed6ae` + 回归用例 | ✅ IN-TREE（经 `d49910c`） |
| `1b1ef68` | DEV-01 钉扎提升后门禁复跑记录 | ✅ IN-TREE |
| `0047/0048/0049` 补丁 | UFS Auto-Hibern8 / s2idle core / GPU hang recovery | ✅ 三个文件均在 `board/opd2515/patches/xnu/` |
| `2a9f383` | PWR-03 s2idle core + 平台睡眠接线（默认 OFF） | ✅ IN-TREE |
| `723f2a7` | PWR-02 Auto-Hibern8 10 ms 热开关（默认 OFF） | ✅ IN-TREE |
| **PWR-05** | 外设休眠 / 音频恢复 | ✅ 内容在 `553a629`（「指挥部工人 D 的改动」）+ `tests/tfa9866_host_test.cpp:7,63,91,139`；报告 `PWR-05-REPORT.md` 在库 |
| `09c4566` | GPU-06 故障恢复骨架 + 注入口（默认 OFF） | ✅ IN-TREE |
| `24e4da6` | GPU-03 退出回收接线（默认 ON） | ✅ IN-TREE |
| `97a7f7d` | cherry-pick TFA9866 双声道槽位（#105） | ✅ IN-TREE |
| `5c09ab3` | cherry-pick OTA IPSW Range 校验（#62） | ✅ IN-TREE |
| `b5fa0f0` | Wi-Fi 漫游移植（3B） | ✅ IN-TREE |
| `20e7471` | USB 数据角色自动恢复（3C） | ✅ IN-TREE |
| `995e195` | 手写笔迟滞修复（3D / #99） | ✅ IN-TREE |
| `8e2ffa4` | BO 尺寸直方图遥测 | ✅ IN-TREE |
| `33b5abb` | `pins/unixnu.lock.toml`（S0-1 补遗） | ✅ IN-TREE |
| `31622a2` | CI 固化 pipe2/AH8/GPU 恢复进 Gate C | ✅ IN-TREE（经 `d49910c`） |
| `4ffef75` | GPU-04 一加 0031 移植报告 | ✅ IN-TREE（经 `d49910c`） |
| SEC 系列 | `SEC-SEP-ANALYSIS` / `SEC-03-PASSWD-RCA` / `SECURITY-BOUNDARY` / `SEC-01-ECOSYSTEM-MATRIX` | ✅ 四份均在库 |
| `04849a6` | Phase 2 启动批变更记录与状态同步 | ✅ IN-TREE |
| `149e12b` | 安全边界文档三处交叉同步 | ✅ IN-TREE |

**四条工人分支全部已合并**：

| 分支 | tip | 状态 |
|---|---|---|
| `…/A` | `149e12b` | MERGED |
| `…/C` | `456cabb` | MERGED（本次 `d49910c`） |
| `…/D` | `8e2ffa4` | MERGED |
| `…/E` | `33b5abb` | MERGED |

---

## 二、门禁实跑（合并树上，全量）

| 门禁 | 命令 | 结果 |
|---|---|---|
| PR 卫生 | `python3 scripts/check_pr_hygiene.py` | ✅ **PASSED（0 errors）**。冲突解决后首跑 13 warnings，本文全部修补落地后终跑 **12 warnings**；均为 high-risk-path / 多子系统提醒（`board.toml`、`setup_build.sh`、`preflight_audit.py`、`releases/*`、9 个驱动子系统），属启动批合并的预期告警，非错误 |
| 预检 Gate C | `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | ✅ **SUMMARY: 84 passed (0 cached), 1 skipped** → `ALL PRE-FLIGHT GATES PASSED (100% GREEN)`，耗时 **1 分 27 秒** |
| Apple 钉扎 | `python3 scripts/apple_pins.py --verify-pins` | ✅ **PASS: 19 pin fields match frozen 26C5035r literals** |

**`0 cached` 已确认所有新登记项真实执行**（非缓存命中）。逐项输出摘录：

```
agx_recovery_host_test: PASS
PASS: agx_exit_reclaim_host_test (default ON, defer vs leak, T7.1 zero, GPU-06 no in-use)
PASS: agx_bo_hist_host_test (edges + 1.25/1.50/1.75/2.00 distinct + H-A vs H-B)
PASS: wifi_roam_host_test (legacy lock + 8e42b0e6 rank + hold-gated refresh)
PASS: usb_role_host_test (8e85e37b UFP-DFP-UFP + fail bar + usbcon-resume gate)
PASS: stylus_lift_host_test (3×8333µs=25.0ms lock + 40ms window + ignore-invalid)
PASS: tfa9866_host_test (2/2 suites: stereo L/R I2S slot mapping …; + PWR-05 resume/periph)
ufs_suspend_host_test: ALL PASS (19/19 suites)
PASS: test_pipe2_abi (Ran 10 tests in 0.004s)
```

**唯一的 1 项 skip**：`kbd_rime_host_test`（`librime headers not found; set RIME_PREFIX or install librime`）。
→ **环境性跳过，与本批改动无关**，修复方式是装 librime，不是改码。**如实记录，不视为红项。**

> **无红项需要修复。** 冲突解决后首次实跑即全绿；本文所有修补落地后**又完整复跑一遍三项门禁，结果不变**
> （hygiene `0 errors / 12 warnings`、preflight `84 passed / 1 skipped`、pins `19/19`）。没有"修完再跑才绿"的回合。

---

## 三、一致性

### 3.1 `UNIXNU_COMMIT` 三处一致 ✅

| 位置 | 值 |
|---|---|
| `scripts/setup_build.sh:20` | `UNIXNU_COMMIT="15ed6ae"` |
| `BASELINE.md:9` | `15ed6ae` |
| `pins/unixnu.lock.toml` `[unixnu] commit` | `"15ed6ae"` |

**已修补一处过期表述**：`BASELINE.md:19` 原写「`pins/` 目录当前仅含 `apple.lock.toml`」—— `unixnu.lock.toml` 已由 E 在 `33b5abb` 新增。改为列出两份锁文件，并**明确标注 `unixnu.lock.toml` 目前只是记录、尚未接入任何验证脚本**（`--verify-pins` 只校验 `apple.lock.toml` 的 19 个字段）。接线任务进遗留清单。

### 3.2 CHANGELOG 后半批 ✅ 已补全

Phase 2 段原只写到「OTA IPSW Range 校验」，**后半批缺失**。本次补入 **10 组**条目，全部沿用「**主机测试通过，待真机 E3**」或更保守的「**仅静态分析**」标注：

| 补入条目 | 标注 |
|---|---|
| GPU-03 退出回收接线 | 主机测试通过，待真机 E3 |
| GPU-04 / GPU-05 空闲老化与内存压力 | **仅静态分析，未落码** |
| BO 尺寸直方图遥测 | 主机测试通过，待真机 E3 |
| GPU-01 #85 根因框架重判 | **仅静态分析，F/E0，无 E2/E3** |
| Wi-Fi 漫游移植（3B） | 主机测试通过，待真机 E3 |
| USB 数据角色自动恢复（3C） | 主机测试通过，待真机 E3 |
| 手写笔落笔断续修复（3D / #99） | 主机测试通过，待真机 E3 |
| 外设休眠与音频恢复（PWR-05 / #103） | 主机测试通过，待真机 E3 |
| GPU 遥测静默失效修复 | 主机测试通过，待真机 E3 + **「需 Rust 构建机编译后才可 push」** |
| SEC-03 / SEC-04 | **仅静态分析，F/E0/E1，无 E2/E3** |
| CI 固化（E 线） | 主机测试通过 |

**顺带修正一处事实错误**：原 CHANGELOG 写 `0049-opd2515-gpu-hang-recovery-skeleton.patch`，**仓库里实际文件名是** `0049-opd2515-gpu-hang-recovery.patch`（无 `-skeleton`）。已改正。
另把文档清单补上本轮新增的 14 份报告。

### 3.3 越级表述抽查 ✅ 未发现越级

全仓扫 `完整实现` / `完全实现` / `已完整` / `完整真机`（排除「未实现」）共 10 处命中，**逐条核对后全部是"禁止越级"的纪律句本身**，不是越级表述：

- `GPU-06-REPORT.md:89`、`PWR-02-REPORT.md:65`、`PWR-03-REPORT.md:89`、`PWR-05-REPORT.md:72`：均为「**BLOCKED。**…不得把本包标成「完整实现」…」
- `PHASE2-PLAN.md:26,223`、`DEV-01-PIPE2.md:171`、`SEC-SEP-ANALYSIS.md:33`：纪律条文
- `FEATURE-GAP-MATRIX.md:6,33,36`：五档定义与「仅有主机级证据的**不得**标『部分真机验证』及以上」

`README.md` 对本批新增项（漫游 / USB 角色 / 手写笔 / 退出回收 / 直方图 / AH8 / s2idle）**零提及** → 无对外越级宣称。

**反向发现并修补了一条"过时的低估"**：`FEATURE-GAP-MATRIX.md:66` 的「GPU 遥测五行静默失效」仍写 **未实现 / "B 正在出补丁"**，而修复已交付。改为 **主机测试通过**，同时写明三条限定：① 落在 `AdrenoMetal@opd2515-telemetry-fix` `88587d8` **本地未 push**；② 核清后实为 **10 个**导出而非 2 个；③ **本机无 Rust 工具链，Rust 侧未编译**，真机判据待 V6。

---

## 四、外仓核对（均**未 push**）

### 4.1 `/Users/mac/Project/UniXNU`

| 分支 | HEAD | 相对 `origin/opd2515` | 结论 |
|---|---|---|---|
| `opd2515`（跟踪分支） | `15ed6ae` | 同步 | ✅ 与本仓 pin 一致 |
| `opd2515-pipe2` | `27084ee` | **ahead 1，未 push** | ⚠️ 见下 |
| `opd2515-gpu04` | `44131f3` | **ahead 1，未 push** | ✅ 存在 |
| `opd2515-gpu05` | `44131f3` | **ahead 1，未 push** | ⚠️ 与 `gpu04` **同一提交**，无 gpu05 专属提交 |

**⚠️ 发现一 · `opd2515-pipe2` 是已入 pin 的重复提交，不应 push**
`27084ee` 与 pin 的 `15ed6ae` **树哈希完全相同**（`8c932110…`）、**父提交同为 `3af1880``**、主题与日期一致 —— 它们是**同一个改动被提交了两次**（仅作者/提交者时间戳不同），彼此互不为祖先。
→ `origin/opd2515` 上已有 `15ed6ae`，`setup_build.sh` 的钉扎**本来就能工作**。`opd2515-pipe2` 属**本地冗余再推导**，**push 它会在远端产生重复提交**。
→ **建议：直接删除该本地分支，或至少永不 push。**（本终检未动他人仓库分支。）

**⚠️ 发现二 · `opd2515-gpu05` 工作树有未提交改动**
当前 checkout 在 `opd2515-gpu05`，`git status` 显示 `M patches/mesa/turnip-darwin-bo-cache-trim.patch` —— C 的未提交改动。
→ **本终检未代为提交**（跨仓且属他人工作）。**需 C 自行决定提交或丢弃**，否则下次有人切分支会把它带走。

### 4.2 `/Users/mac/Project/AdrenoMetal`

| 分支 | HEAD | 相对 `origin/opd2515` | 工作树 | 结论 |
|---|---|---|---|---|
| `opd2515` | `c8365c7` | 同步 | 干净 | ✅ 未被触碰 |
| **`opd2515-telemetry-fix`** | **`88587d8`** | **ahead 1，未 push** | **干净** | ✅ 符合预期 |

### 4.3 工人 C 外仓收尾终态（后续处置，覆盖上述待处置项）

> 依据总指挥最新小单：C 自行处理 B 终检发现的两处 UniXNU 收尾项，并把三个相关引用的最终状态写入本文；本仓后续收尾以「全部 staged 改动本地提交，不推送」为最终指令。

#### A/B 并入冲突处理

- `scripts/preflight_audit.py`：B 并入后出现 Gate C 登记表冲突。
  - HEAD/C 侧意图：保留 `agx_recovery_host_test` 与 A 批次新增测试。
  - B 侧意图：保留 Phase 2 重排后的登记表，并避免重复条目。
  - 处置：保留 B 的 Phase 2 分组注释与 6 条 Gate C 登记；删除 C 侧历史重复的 `agx_bo_hist_host_test`，最终无冲突标记。
  - 验证：`python3 -m py_compile scripts/preflight_audit.py` 通过；AST 扫描无重复 label。
- `docs/porting/PHASE2-FINAL-CHECK.md`：C 的小单与 B 的完整终检报告发生整文件冲突。
  - 处置：保留 B 报告作为终检主体，并在「四、外仓核对」下方追加 C 的外仓收尾终态；没有删除 B 的历史判断或 C 的交付事实。

#### UniXNU GPU-05 提交

- 分支：`opd2515-gpu05`
- 提交：`1ca41c1`
- 提交信息：`GPU-05: 内存压力响应移植（notify/重试阶梯/角色预算，默认行为不变）`
- 改动范围：仅 `patches/mesa/turnip-darwin-bo-cache-trim.patch`，`235` 行新增、`13` 行删除。
- 本地验证：当前 patch 在重建的 `tu_knl_darwin.cc` patch-stack base 上通过 `git apply --check` / `git apply`。
- 未验证：完整 Mesa tree、Turnip 编译、host smoke、真机 V6。

#### UniXNU pipe2 冗余分支删除

- B 终检结论：`opd2515-pipe2` 是冗余本地副本。
- 已执行：

  ```bash
  git -C /Users/mac/Project/UniXNU branch -D opd2515-pipe2
  ```

- 删除前校验：
  - `opd2515-pipe2` tip：`27084ee`
  - `15ed6ae` 父提交：`3af18800f86683b054043c6ef3f87f511f7dd3d2`
  - `opd2515-pipe2` 父提交：`3af18800f86683b054043c6ef3f87f511f7dd3d2`
  - 两侧树内容一致，pipe2 补丁文本一致。
- 最终处理：DEV-01 不再引用该本地分支作为交付物；统一表述为「直接使用上游 `15ed6ae`，冗余本地分支已删」。

#### 外仓最终引用状态

| 外部仓 / 分支 | HEAD | 含义 | 推送状态 |
|---|---:|---|---|
| UniXNU `opd2515` | `15ed6ae` | DEV-01 pipe2 修复上游提交，本仓 `UNIXNU_COMMIT` 钉扎目标 | 本地引用，未 push |
| UniXNU `opd2515-gpu04` | `44131f3` | GPU-04 Turnip idle age / cache trim 移植 | 本地分支，未 push |
| UniXNU `opd2515-gpu05` | `1ca41c1` | GPU-05 内存压力响应移植（notify / 重试阶梯 / 角色预算，默认行为不变） | 本地分支，未 push |
| AdrenoMetal `opd2515-telemetry-fix` | `88587d8` | Telemetry fix 收尾引用，PHASE2 面板合并需按此状态校验 | 本地分支，未 push |

#### 本仓文档处理

- `docs/porting/DEV-01-PIPE2.md`
  - 已把 pipe2 分支引用更新为「直接使用上游 `15ed6ae`，冗余本地分支已删」。
  - 保留历史验证记录，但明确 `opd2515-pipe2` 已删除，不作为交付分支。
- `docs/porting/GPU-05-REPORT.md`
  - 当前 HEAD 中仍保留上一轮文本，称 UniXNU GPU-05「尚未本地提交」。本轮已在外部 UniXNU 本地提交 `1ca41c1`。
  - 由于最新小单只要求本文件记录收尾终态，未在本轮继续越界修改 `GPU-05-REPORT.md`；后续面板合并或 C 下一轮应把该过期表述改为已提交状态。

#### 剩余风险

- GPU-05 仍是 E1 静态审查 + patch-stack apply 验证；不得据此开启任何新默认值。
- B 并入后的 staged changes 已按最新指令本地提交为 `e32b0285f62e1b52da72a8602a43eab00e1f2f04`；提交后复跑 Gate C / hygiene 的结果见 §4.4。

### 4.4 C 收尾门禁实跑（提交 `e32b0285f62e1b52da72a8602a43eab00e1f2f04` 后回填）

| 门禁 | 命令 | 结果 | 红项 / 需要处理 |
|---|---|---|---|
| PR 卫生 | `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | ✅ **PASSED**：`0 errors, 12 warning(s)`；`changed=263`，`run_gate_c=True` | **无红项**。12 warnings 均为高影响路径或子系统面过宽提醒：`.github/workflows/installer-image.yml`、`AGENTS.md`、`board/opd2515/board.toml`、`releases/SHA256SUMS.txt`、`releases/THIRD_PARTY_NOTICES.md`、4 个 `releases/companion/*.tar.zst`、`opd-hw-check`、`scripts/preflight_audit.py`，以及「单 PR 触及 9 个硬件驱动子系统」批量合并提醒 |
| 预检 Gate C | `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | ✅ **ALL PRE-FLIGHT GATES PASSED (100% GREEN)**：`SUMMARY: 84 passed (0 cached), 1 skipped` | **无红项**。唯一 skip 为 `kbd_rime_host_test`：`librime headers not found; set RIME_PREFIX or install librime`，属本机环境缺依赖，不是改动失败；不视为红项 |

**结论**：本次终检收尾提交 `e32b0285f62e1b52da72a8602a43eab00e1f2f04` 后，PR hygiene 与 Gate C 均无红项；无需额外改码。本文 §4.3 已把 UniXNU `opd2515-gpu05 @1ca41c1`、`opd2515-pipe2` 删除与 AdrenoMetal `88587d8` 写入外仓终态；`opd2515-gpu05` 后续仍禁止 push / 部署，直至完成构建机与真机 E3 验证。

---

## 五、逐工人核查结论

| 工人 | 接单 | 交付 | 核查结论 |
|---|---|---|---|
| **A**（调查核实 / PR 初筛） | 阶段 0 全部 7 项、issue/PR 逐条核实、阶段 1 Runbook、方案与矩阵维护 | `PHASE2-PLAN.md`、`FEATURE-GAP-MATRIX.md`、`COMMUNITY-INTEL.md`、`COMMIT-AUDIT.md`、`PHASE0-GATE-REPORT.md`、`S0-4-SENSITIVE-SCAN.md`、`S0-7-NOTES.md`、`GPU-PREP.md`、`HW-ISSUE-PREP.md`、`HW-PR-AUDIT.md`、`ORIGIN-DIVERGENCE.md`、`W9-UPSTREAM-PROBE.md`、`ONEPLUS-*`、`PWR-01-PR-AUDIT.md`、`SEC-01-ECOSYSTEM-MATRIX.md`、`PHASE1-RUNBOOK.md`、CHANGELOG `04849a6`/`149e12b` | ✅ **完整**。issue 核实纪律执行到位——`#413`/`#428` 的"不存在"结论已写进 `PHASE2-PLAN.md:119` 与 `COMMUNITY-INTEL.md`，与 B 的独立核实一致。**唯一缺口（已由本终检补）**：CHANGELOG Phase 2 段只写到一半 |
| **B**（未知根因：GPU 内存 / SEP 安全） | GPU-01/02/05 根因、SEC-02/03/04 | `GPU-01-RCA.md`、`SEC-SEP-ANALYSIS.md`、`SEC-03-PASSWD-RCA.md`、`SECURITY-BOUNDARY.md`、`TELEMETRY-FIX-REPORT.md` + `AdrenoMetal@opd2515-telemetry-fix` `88587d8` | ✅ **完整**（自评，含已知缺口）。#85 根因框架重判、#97 定位到缺 `case 84`、P-256 定为上游刻意不支持。**已知缺口**：全部结论停在 F/E0/E1，**无 E2/E3**；AdrenoMetal 分支的 **Rust 侧未编译**；**GPU-02 未动**（依赖 V6 的 G7 先回答"#85 在当前默认下是否仍复现"） |
| **C**（pipe2 / 开发环境 / 批量移植） | DEV-01 pipe2、GPU-04/05 移植评估、CI 固化 | `bad6376`+`1b1ef68`（钉扎 `15ed6ae` + `tests/test_pipe2_abi.py`）、`DEV-01-PIPE2.md`、`GPU-04-REPORT.md`、`GPU-05-REPORT.md`、`31622a2`+`CI-REGISTRATION.md`、UniXNU `opd2515-pipe2`/`gpu04`/`gpu05` | ✅ **完整 + 已补**。合并冲突已由本终检保留双方意图解决。**两处需 C 自行处置**：① `opd2515-pipe2` 是与 pin 重复的提交，建议删除/永不 push；② `opd2515-gpu05` 工作树有未提交的 `turnip-darwin-bo-cache-trim.patch` 改动。**C 终态见 §4.3**：`opd2515-pipe2` 已删，`opd2515-gpu05` 已本地提交 `1ca41c1` |
| **D**（深度睡眠全线 + GPU 故障恢复 + 硬件批） | PWR-02/03/05、GPU-06、GPU-03、BO 直方图、3B/3C/3D | `723f2a7`、`2a9f383`、`553a629`、`09c4566`、`24e4da6`、`8e2ffa4`、`b5fa0f0`、`20e7471`、`995e195` + 对应 8 份报告 | ✅ **完整**。所有 Hot-Toggle 默认态与报告自述一致（AH8 OFF、s2idle OFF、GPU 恢复 OFF、退出回收 ON）；四份报告均自带「BLOCKED，不得标完整实现」声明，纪律到位 |
| **E**（自动化与机械活） | 回归矩阵自动化、验收脚本进 CI、S0-1 补遗 | `1ef4da1`（`scripts/pwr_ablation.py` + `PWR-07-ABLATION.md`）、`daily_workload.py` 解析 T7.2 `refus`、`33b5abb`（`pins/unixnu.lock.toml`） | ✅ **完整 + 已补**。`unixnu.lock.toml` 已封存四个 fork commit。**缺口（已由本终检在 BASELINE.md 标注）**：该锁文件**尚未接入任何验证脚本**，目前只是记录 |

---

## 六、遗留清单

### 6.1 未合入的 `origin/main` 提交（共 7 个）

| 提交 | 主题 | 内容是否已在本地 | 处置建议 |
|---|---|---|---|
| **`767fe52`** | `fix(ota)`: GitHub API 403 限流 token 认证 + release 直连回退（**#86**） | ❌ **否** | **需合入**。与本地 OTA 改动同文件族，建议 A 做一次定向合并 |
| **`3e0f31e`** | `chore(release)`: `package_companions.sh` + 每次发布全量重打随行包 | ❌ **否** | **需合入**（发布流程改动，影响 `releases/companion/*`） |
| `240f12d` | TFA9866 双声道槽位（#105） | ✅ 已 cherry-pick 为 `97a7f7d`（本地还多 32 行） | 合并时取"ours"或正常三方合并 |
| `c968677` | 钉扎 `UNIXNU_COMMIT=15ed6ae`（#100） | ✅ 内容一致 | 同上 |
| `3894c4c` | IPSW Range 校验（#62） | ✅ 已 cherry-pick 为 `5c09ab3`（`ota_local_build.py` 零差异） | 同上 |
| **`184dfd2`** | docs: 16.0.10.501 / CN 哑光 12+256 GB / cryptexd 限制 / **安全状态** | ❌ **否**（README 与 FAQ 两边各有改动） | **「FAQ/README 两笔」之一**，需三方合并。⚠️ 其中的"安全状态"段应与 `SECURITY-BOUNDARY.md` 对齐 |
| **`8bb4430`** | docs: 去掉 FAQ 新增段的 emoji | ❌ **否** | **「FAQ/README 两笔」之二** |

### 6.2 功能与验证遗留

| # | 遗留项 | 现状 | 归属 / 优先级 |
|---|---|---|---|
| 1 | **#105 高音量破音** | 槽位修复已入（`97a7f7d`），**破音 issue 仍 open** | D / P1 |
| 2 | **#80 AirDrop 高密度环境不稳** | 未动 | A→D / P1 |
| 3 | **一加 v0.14.1 Metal 性能指标移植** | 列为候选，未动 | C / P2 |
| 4 | **GPU-02 延迟分配** | **未动**。依赖 GPU-01 §9.4 的 **G7** 先回答"#85 在三个 M6 默认 ON 之后是否仍复现" | B / P0（但被 V6 阻塞） |
| 5 | **PWR-04 / PWR-06** | 未动 | D / P1 |
| 6 | **全部真机 BLOCKED 项** | V1–V7、1B 十九项、SEC-97/SEC-114/D1/只读 D2、PWR-02/03/05 的 E3、GPU-06 的 4 次 hang、V-A1/V-A4/V-A6/V-B1/V-B2 | 指挥部编排阶段 1 / **P0** |
| 7 | **`AdrenoMetal@opd2515-telemetry-fix` 需构建机编译后才可 push** | 本机无 `rustc`/`cargo`/MoltenVK；Rust 侧仅评审 + 静态检查；前端 host + arm64-ios 两个 `-Werror` 编译与单测已 PASS | 任何工人 / **P0（阻塞该分支合入）** |
| 8 | **`pins/unixnu.lock.toml` 未接入验证脚本** | 只是记录；`--verify-pins` 仅校验 `apple.lock.toml` | E / P1 |
| 9 | **`UniXNU@opd2515-pipe2` 冗余分支** | 已删除；若历史现场仍残留，删除命令与校验见 §4.3 | C / P2 |
| 10 | **`UniXNU@opd2515-gpu05` 工作树未提交改动** | 已本地提交 `1ca41c1`；未 push；仍需完整 Mesa/hostsim/真机验证 | C / P1 |
| 11 | **`bridge/telemetry_silence_host.cpp` 未接进 UniXNU 的 host 检查脚本** | 需仿 `check-native-metal-frontend-host.py:47-50` 加 2 行 | E / P1 |
| 12 | **BO 尺寸直方图已落码，但 `driver_obj_audit` / 内核编译未验** | 补丁已进 `8e2ffa4`；主机 Gate C 通过，但**内核交叉编译与栈帧门禁未跑** | D / P1 |
| 13 | **V6 步骤 1 需加 `diag=1`（并建议扩为 `icemem=30 icerender=30 diag=1 tu-debug=bos`）** | `PHASE1-RUNBOOK.md:114-128` 目前只有两个内核 boot-arg，拿不到用户态证据 | 指挥部 / **P0** |
| 14 | **`OPDUnlockSystem.h:4` 的 "hardware binding" 措辞** | UUID 只进 AAD、不进密钥派生，易被误读为硬件保护 | C / P2（纯注释） |
| 15 | **#114 需进差距矩阵与社区情报表** | SEC-02 新发现，方案原未列 | A / P1 |
| 16 | **十个 runtime-v1 导出的长期处置** | 要么接到 v2、要么连同头文件一起删除 | GPU 线 / P2 |

> ✅ **已销账**：`passcode-reset=1` 恢复路径已由 A/C 写入 `docs/FAQ_AND_RECOVERY.md:69-92`（终检顺手把其中 L-18 的转述「< 1,020 B」改为字面规则「严禁 ≥ 1,023 B」）。

---

## 七、本终检的全部改动

| 文件 | 改动 |
|---|---|
| `scripts/preflight_audit.py` | 解决 Gate C 登记表冲突，保留 C+D 双方共 6 条登记并重排 |
| `BASELINE.md` | 更新「pins/ 仅含 apple.lock.toml」的过期表述；标注 `unixnu.lock.toml` 尚未接线 |
| `CHANGELOG.md` | 补全 Phase 2 后半批 10 组条目 + 14 份新报告清单；修正 `0049-*` 补丁文件名 |
| `docs/porting/FEATURE-GAP-MATRIX.md` | 遥测静默失效行：**未实现 → 主机测试通过**（附三条限定） |
| `docs/FAQ_AND_RECOVERY.md` | L-18 转述改为字面规则 |
| `docs/porting/PHASE2-FINAL-CHECK.md` | 本文；保留 B 终检主体，并在外仓节下方追加 C 收尾终态 |

**未改（越界，写在汇报里）**：`README.md` / `README_EN.md`、`docs/LESSONS_LEARNED.md`、`board/**`、`tests/**`、两个外部仓库的任何分支与工作树。**C 后续小单另行处理了 UniXNU 本地分支。**

---

## 八、合并验证（面板并入全部工人后终跑）

> 终跑分支：`sh/orch/orch_my13vh8p_9vc3o9/C`。终跑前 `git status --short` 为空，无 `AA/UU` 冲突残留；`scripts/preflight_audit.py` 与本文均无 `<<<<<<< / ======= / >>>>>>>` 标记。本轮只验证合并树并记录数字，未改动 `scripts/preflight_audit.py` 与测试源码。

### 8.1 全量门禁

| 门禁 | 命令 | 精确结果 | 结论 |
|---|---|---|---|
| PR 卫生 | `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | `changed=263`；`run_gate_c=True`；**PASSED (0 errors, 12 warning(s))** | ✅ 全绿。12 warnings 仍为高影响路径 / 单 PR 跨 9 硬件驱动子系统提醒，非红项 |
| Gate C | `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **SUMMARY: 84 passed (0 cached), 1 skipped**；`ALL PRE-FLIGHT GATES PASSED (100% GREEN)` | ✅ 全绿。唯一 skip：`kbd_rime_host_test`，原因是本机缺 librime headers；环境性跳过，不是改动失败 |
| Apple pins | `python3 scripts/apple_pins.py --verify-pins` | **PASS: 19 pin fields match frozen 26C5035r literals** | ✅ 19/19 通过 |

### 8.2 九个新 host test 直接编译/运行终跑

| host test | 直接执行方式 | 结果 |
|---|---|---|
| pipe2 | `python3 tests/test_pipe2_abi.py` | ✅ **PASS**：`Ran 10 tests`，`OK (skipped=1)`；skip 为「无 UniXNU checkout」环境限制，不改变合并树 pipe2 pin/测试语义通过 |
| ufs_suspend | `clang++ -std=c++17 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -I board/opd2515/package -I tools/tablet/OPDUnlock tests/ufs_suspend_host_test.cpp -o ufs_suspend && ./ufs_suspend` | ✅ **PASS**：`ufs_suspend_host_test: ALL PASS (19/19 suites)` |
| agx_recovery | 同上，编译 `board/opd2515/agx_recovery_host_test.cpp` | ✅ **PASS**：`agx_recovery_host_test: PASS` |
| agx_exit_reclaim | 同上，编译 `board/opd2515/agx_exit_reclaim_host_test.cpp` | ✅ **PASS**：default ON、defer vs leak、T7.1 zero、GPU-06 no in-use |
| wifi_roam | 同上，编译 `board/opd2515/wifi_roam_host_test.cpp` | ✅ **PASS**：legacy lock、`8e42b0e6` rank、hold-gated refresh |
| usb_role | 同上，编译 `board/opd2515/usb_role_host_test.cpp` | ✅ **PASS**：`8e85e37b` UFP-DFP-UFP、fail bar、usbcon-resume gate |
| stylus_lift | 同上，编译 `board/opd2515/stylus_lift_host_test.cpp` | ✅ **PASS**：3×8333µs=25.0ms lock、40ms window、ignore-invalid |
| agx_bo_hist | 同上，编译 `board/opd2515/agx_bo_hist_host_test.cpp` | ✅ **PASS**：edges + 1.25/1.50/1.75/2.00 distinct + H-A vs H-B |
| tfa9866 | 同上，编译 `tests/tfa9866_host_test.cpp` | ✅ **PASS**：2/2 suites；stereo L/R I2S slot mapping、fail-closed invalid addr；含 PWR-05 resume/periph |

### 8.3 修复与残留

- **无需现场修复**：上述三项全量门禁与九个直接 host test 均已一次通过；本轮没有为了“变绿”修改 `board/**`、`tests/**`、驱动源码或外部仓。
- **非红项记录**：`kbd_rime_host_test` 的 skip 来自本机 librime headers 缺失；`pipe2` Python 用例里 1 个 skip 来自本机无 UniXNU checkout 的环境判断，不表示当前 pin 不含 pipe2 修复（本仓 `UNIXNU_COMMIT=15ed6ae` 已记录且 Gate C 全绿）。
- **推送边界**：本验证只在本地 worktree 进行；未 push、未部署、未刷写任何设备。

---

*关联：[PHASE2-PLAN.md](./PHASE2-PLAN.md)、[FEATURE-GAP-MATRIX.md](./FEATURE-GAP-MATRIX.md)、[PHASE1-RUNBOOK.md](./PHASE1-RUNBOOK.md)、[CI-REGISTRATION.md](./CI-REGISTRATION.md)、[TELEMETRY-FIX-REPORT.md](./TELEMETRY-FIX-REPORT.md)、[SECURITY-BOUNDARY.md](./SECURITY-BOUNDARY.md)、[GPU-01-RCA.md](./GPU-01-RCA.md)。*
