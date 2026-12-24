# origin/main 分叉审计（orch 线 vs 远端前进）

> **范围**：工人 A 只读审计；工人 D 于 2026-12-24 按任务书 **cherry-pick** 修复类（见下表处置列）。  
> **审计时间**：2026-12-24 · 工人 A；**D 处置**：同日  
> **本 worktree**：`sh/orch/orch_my13vh8p_9vc3o9/D`  
> **fetch 后**：`origin/main=3e0f31e` · **共同祖先** `merge-base=2cae5f8`（Telegram release workflow）

## 拓扑摘要

| 方向 | 数量 | 说明 |
|------|------|------|
| `HEAD..origin/main` | **7** | 本审计对象：本地**缺少**的远端提交 |
| `origin/main..HEAD` | **172** | orch 编排线本地独有（任务书所称 ~145 条主线前插/并行工程，以 `git rev-list --count` 为准） |
| 分叉含义 | — | 祖先 `2cae5f8` 之后 **main 仍前进 7 笔**；orch 线 **未跟踪**这 7 笔，并叠加大批 S0/工人文档与驱动试验 |

**本轮工人改动与冲突面（审计标注用）**

- **UFS AH8 / s2idle**：`752d959` 等改 `Opd2515UfsBlockStorage.cpp` / `Opd2515UfsProto.h`（**无** xnu `0047` 新补丁文件名；系列仍 `0045-opd2515-ufs-s2idle-gate`）— 与下列 7 笔 **无文件交集**。
- **setup_build 钉扎**：本地 `HEAD` 仍为 **`UNIXNU_COMMIT=3af1880`**（与祖先一致）；**未**合入 `c968677`。
- **工人 C pipe2**：分支 `sh/orch/.../C` 上 `2baffa1` 增 `docs/porting/DEV-01-PIPE2.md` + `tests/test_pipe2_abi.py`；**C 仓内 setup_build 仍为 3af1880** — 「等价」指 **核实 UniXNU@15ed6ae + 回归用例**，**非**本地已钉扎。
- **S0 系列文档**：`f0b20d3` S0-4、`8caa0f4` S0-5、`COMMIT-AUDIT.md` 等与远端 **README/FAQ 文档提交** 可能同文件冲突。

---

## `git log --oneline HEAD..origin/main`（全文，由旧到新）

```
184dfd2 docs: document 16.0.10.501, CN matte 12+256GB, cryptexd limit, and security status
8bb4430 docs: remove emoji from FAQ_AND_RECOVERY.md additions
3894c4c fix(ota): validate IPSW range responses before reading (#62)
c968677 chore(build): pin UNIXNU_COMMIT to 15ed6ae (fix macOS 27.3 pipe2 syscall ABI, #100)
240f12d fix(audio): assign distinct I2S RX slots to dual TFA9866 speakers (0x34->0x0210, 0x35->0x0211, #105)
767fe52 fix(ota): handle GitHub API 403 rate limits with token auth and direct release fallback (#86)
3e0f31e chore(release): add package_companions.sh, require full companion repack per release, and refresh kits
```

---

## 逐条分类、冲突与处置

| Commit | 类型 | Issue/PR | 触及路径（摘要） | 与 orch 线冲突风险 | 处置建议 |
|--------|------|----------|------------------|-------------------|----------|
| **184dfd2** | 文档 | — | `README.md`、`README_EN.md`、`docs/DUALBOOT_GUIDE.md`、`FAQ_AND_RECOVERY.md`、`UNLOCK_AND_ROOT_GUIDE.md`（固件 `.501`、国行柔光 12+256、cryptexd 上限、安全状态） | **高**：orch 上 **A/E/D** 多次改 `README*` / `FAQ*`（如 `f0c4ae4`、`cdc62bb`、`85c0bdb`） | **需人工合并**：吸收 `.501`/柔光/cryptexd 事实，保留 S0/矩阵表述；勿盲目覆盖 orch 新增段落 |
| **8bb4430** | 文档 | — | `docs/FAQ_AND_RECOVERY.md`（去 emoji） | **中**：同上 FAQ 并行编辑 | **需人工合并**（通常可跟 `184dfd2` 一次解决） |
| **3894c4c** | **修复** | **#62** | `scripts/ota_local_build.py`、`tests/test_ota_local_build.py`（IPSW Range 校验） | **中**：orch **D** 有 OTA 相关提交（`f40b6d1` 等） | **已 cherry-pick → `5c09ab3`**：`merge-tree --merge-base=3894c4c^ HEAD 3894c4c` 干净；未碰 OPDUpdater/README/FAQ |
| **c968677** | 构建配置 | **#100**（pipe2，钉扎 UniXNU） | `scripts/setup_build.sh`：`3af1880` → **`15ed6ae`**（1 行） | **低**（本地自 `2cae5f8` 起 **未**改 `setup_build.sh`）；**中**：合入后须同步 orch 文档里仍写 `3af1880` 的 `BUILD_FROM_SOURCE.md`、`sources.pins`、`COMMUNITY-INTEL` | 见 **§ 特审 c968677** |
| **240f12d** | **修复** | **#105**（立体声 slot） | 新建 `Opd2515Tfa9866Proto.h`、`Opd2515Rproc.cpp`、`tests/tfa9866_host_test.cpp`、`preflight_audit.py` | **低–中**：orch **未**改 `Opd2515Rproc.cpp`（自祖先）；`preflight_audit.py` 若有 E 线改动需看一眼 | **已 cherry-pick → `97a7f7d`**：见 **§ 特审 240f12d** |
| **767fe52** | **修复** | **#86** | `OPDUpdaterCore.swift`、`OPDUpdaterSystem.swift`、`ota_updater_swift_test.swift`（GitHub 403 + release 回退） | **高**：orch **D/E** 改 `OPDUpdater*`（`1aa9bf8`、`1c8eb20`、`d6aced8`）；`merge-tree` 多文件 **changed in both** | **需人工合并**（保留 403 回退 + 本地编排功能） |
| **3e0f31e** | 构建/发布 | — | 新增 `scripts/package_companions.sh`，`AGENTS.md`、`DEV_WORKFLOW.md`，`releases/companion/*.tar.zst`、`SHA256SUMS.txt` | **中**：二进制 kit 与 orch **releases** 可能分叉；文档与 S0 可能叠字 | **需人工合并** 或 **分两阶段**：先合脚本+文档，kit 哈希由发布工人重打；勿静默覆盖 orch 未审 kit |

---

## 特审：`240f12d`（#105 立体声）

| 项 | 结论 |
|----|------|
| **本地是否已有等价修复** | **cherry-pick 前：否**（双写 `0x0210`，无 `Opd2515Tfa9866Proto.h`）。**现已含** `97a7f7d`。 |
| **与 orch 独有提交** | **无** `Opd2515Rproc.cpp` 本地 diff（`2cae5f8..HEAD`）。 |
| **merge-tree 抽样** | `Opd2515Rproc.cpp` 可自动并入 `#include Opd2515Tfa9866Proto.h`；**README 类**若整支 merge `origin/main` 会与 orch 文档冲突（非本 commit 独有问题）。 |
| **处置** | **已 cherry-pick `240f12d` → `97a7f7d`（2026-12-24 工人 D）**。`runTfaInit()` 不再双写 `0x0210`：`0x34→0x0210` / `0x35→0x0211`（远端修复语义替换本地双写）。冲突点：`scripts/preflight_audit.py` 在 trivial `merge-tree` 标 **changed in both**（orch 增了大量 host test 登记，远端只插 `tfa9866_host_test`）；`git cherry-pick` **自动合并成功、无手工冲突**，本地新增 Gate C 项保留。`Opd2515Rproc.cpp` 无冲突。**#105 破音子项**仍 open，不在此 commit。 |
| **承接工人** | **D** 已合入立体声 slot；破音仍待真机 E2 |

---

## 特审：`c968677`（#100 pipe2 钉扎）与工人 C「等价」

| 项 | 结论 |
|----|------|
| **远端 commit 内容** | 仅 `scripts/setup_build.sh`：**`UNIXNU_COMMIT="15ed6ae"`**（内核修复在 **UniXNU `15ed6ae`**，非本仓补丁）。 |
| **本地 HEAD** | 仍为 **`3af1880`** — **未**等价合入。 |
| **工人 C 已完成**（分支 `sh/orch/orch_my13vh8p_9vc3o9/C`） | `DEV-01-PIPE2.md`：核实 UniXNU@15ed6ae；`tests/test_pipe2_abi.py`（主机回归）；**明确**钉扎升级 = **`c968677` 这一行**。C **未**改 `setup_build.sh`（权限范围外）。 |
| **是否可忽略** | **不可忽略**。除非 orch 已手动把 `work/UniXNU` 检出 `15ed6ae` 且准备改 pin，否则构建仍带 **pipe2 bug**（OPPO **#100**）。 |
| **与 C 工件关系** | Cherry-pick `c968677` **不重复** C 工作：C 提供 **证据+测试**；`c968677` 提供 **官方 pin**。合入后应 **把 C 分支的 `tests/test_pipe2_abi.py` 一并并进** orch（若尚未在 A 线）。 |
| **后续必须同步（非 c968677 自带）** | orch 文档/pins 仍写 `3af1880`：`docs/BUILD_FROM_SOURCE.md:26,69,74`、`installer/pins/sources.pins`、`docs/porting/COMMUNITY-INTEL.md` — **人工跟进**，避免 T0.1 文档与脚本不一致。 |
| **处置** | **建议 cherry-pick `c968677`**（极低冲突面）；然后 **人工合并** 文档 pin + 并入 C 的 `tests/test_pipe2_abi.py` / `DEV-01-PIPE2.md`。 |
| **真机** | 钉扎后需 **重编内核** 方算 DEV-01 闭环（C 报告已标 BLOCKED）。 |

---

## 推荐合入顺序（供总指挥，非本次执行）

1. **`c968677`** + C 线测试/文档（DEV-01，P0）— **未**本轮（`scripts/setup_build.sh` 不在 D 权限；且非本任务）  
2. **`240f12d`** — **已合入 `97a7f7d`**  
3. **`3894c4c`** — **已合入 `5c09ab3`**  
4. **`767fe52`**（#86，与 OPDUpdater 并行开发处人工合）  
5. **`184dfd2` + `8bb4430`**（文档事实合并）  
6. **`3e0f31e`**（发布脚本 + companion 重打，最后）

**整支 merge `origin/main`**：README/FAQ/OPDUpdater/releases **冲突面大**；优先 **按上表 cherry-pick** 修复类，再一次性处理文档与二进制。

---

## 复现命令

```bash
git fetch origin
git merge-base HEAD origin/main
git log --oneline HEAD..origin/main
git rev-list --count origin/main..HEAD   # 本地独有 ≈172
git diff 2cae5f8..HEAD -- scripts/setup_build.sh   # 应为空
git merge-tree $(git merge-base HEAD origin/main) HEAD 767fe52 | rg 'changed in both'
```

---

*关联：[HW-ISSUE-PREP.md](./HW-ISSUE-PREP.md)（#105）、[COMMIT-AUDIT.md](./COMMIT-AUDIT.md)、工人 C `DEV-01-PIPE2.md`（`sh/orch/.../C` 分支）。*