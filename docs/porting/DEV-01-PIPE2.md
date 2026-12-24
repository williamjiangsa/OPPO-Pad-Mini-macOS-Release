# DEV-01 · pipe2 syscall ABI 修复核实与移植报告（工人 C，阶段 2 · 开发环境线 · P0）

> 任务：核实 OPPO #100 关闭说明引用的社区 pipe2 修复，移植到本仓基线，补 Fail-before-Fix 回归用例。
> 关联：OPPO #100（closed）/ #74 / #78（Python `os.pipe()`/`subprocess` EBADF）· UniXNU #428（open）·
> UniXNU 修复 `15ed6ae` · 本仓钉扎升级 `c968677`。
> 纪律落点：**先核实再动手**（任务书把全部社区引用标为「待核实」）；**只改 `docs/porting/DEV-01-PIPE2.md` 与 `tests/`**；**未 push、未提交**（见 §7 与「提交冲突说明」）。

---

## 0. 一句话结论

任务书的前提**有一处需要纠正**：`c968677` **不是 UniXNU 提交，而是本仓（OPPO-Pad-Mini-macOS-Release）的钉扎升级提交**
（`chore(build): pin UNIXNU_COMMIT to 15ed6ae`）。真正的内核 pipe2 修复是 **UniXNU `15ed6ae`**，
它已存在于 `GuangYiDing/UniXNU` 的 **`opd2515` 分支**上，恰好是本仓钉扎点 `3af1880` 的**下一个提交**。
本机（本 worktree 基线 `d240bcf`）`setup_build.sh` **仍钉 `3af1880`（含 bug）**，故 DEV-01 的**本仓侧动作 = 采纳 `c968677` 的钉扎升级**，
但 `setup_build.sh` 不在我的可改文件范围，故本文件只记录 + 已补回归用例锁定，升级本身交由总指挥/维护者合入。

| 事项 | 状态 |
|------|------|
| 核实 UniXNU 修复 `15ed6ae` 真实存在且确为 pipe2 retval 修复 | ✅ 已核实（diff 逐行核对，见 §2）|
| 核实 `c968677` 归属 | ✅ 已核实：**本仓**提交，非 UniXNU；内容为 `UNIXNU_COMMIT 3af1880→15ed6ae`（1 行）|
| 移植到钉扎点：本地建 `opd2515-pipe2` 并 cherry-pick | ✅ 完成，**0 冲突**（结果与 `15ed6ae` 逐字节一致，见 §3）|
| 本仓 Fail-before-Fix 回归用例 | ✅ `tests/test_pipe2_abi.py`，主机独立跑 **OK(10)**（见 §4）|
| 真机/内核端到端验证（`os.pipe()`/`subprocess`）| ⛔ **BLOCKED**（本 worktree 非构建机，无法编内核，见 §5）|
| 本仓钉扎升级 `c968677` 合入 | ⏳ 在 `origin/main`，**不在本 worktree 基线**；需面板/维护者合（见 §6）|

---

## 1. 核实环境与方法

- 克隆：`git clone --filter=blob:none https://github.com/GuangYiDing/UniXNU.git /Users/mac/Project/UniXNU`
  （blobless 部分克隆，提交/树齐全，按需取 blob；`git cat-file`/`git show` 均有效）。
- 分支确认：`opd2515` tip=`15ed6ae`；钉扎点 `3af1880` 经 `git merge-base --is-ancestor` 确证为 `opd2515` 祖先。
- 引用完整性核实（关键，纠正任务书前提）：
  ```
  UniXNU 仓内:   git cat-file -t c968677  ->  fatal: Not a valid object name   （c968677 不在 UniXNU）
  本仓内:        git cat-file -t c968677  ->  commit
                 c968677 chore(build): pin UNIXNU_COMMIT to 15ed6ae (fix macOS 27.3 pipe2 syscall ABI, #100)
                 git show --stat c968677  ->  scripts/setup_build.sh | 2 +-  (1 insertion, 1 deletion)
  ```
  → **OPPO #100 关闭说明同时引用了 UniXNU `15ed6ae`（内核补丁）+ 本仓 `c968677`（钉扎升级）**；
  与工人 A 的 `docs/porting/COMMIT-AUDIT.md`（#56 行「合入 UniXNU `15ed6ae` + 本仓 `c968677`」）完全吻合。
- fork PR 排查：`GuangYiDing/UniXNU` 仅有 PR #1（`e93be08` VM_FAULT，无关）、#2（`2d4a433` display 超时，无关）；
  pipe2 修复是**直接提交**进 `opd2515` 分支，非经 PR。
- 上游归属：`git branch -a --contains 15ed6ae` → **仅在 `opd2515` 分支**，**不在 UniXNU `origin/main`（`e23dc72`）**。
  本仓按跨仓规则钉 `opd2515` 分支提交，符合流程；但**修复尚未回流 UniXNU 主干**（对应阶段 4「贡献回上游」长期项）。

---

## 2. 修复本体（逐行核对，确为 pipe2 copyout/retval 修复）

补丁文件：`patches/xnu-12377/darwin26-syscalls.patch`（UniXNU 内部，非本仓 `board/opd2515/patches/xnu/`）。

**修复前 `3af1880`（buggy）**
```c
int
pipe2(proc_t p, struct pipe2_args *uap, __unused int32_t *retval)
{
	int32_t fds[2];
	int error;
	if (uap->flags & ~(O_CLOEXEC | O_CLOFORK | O_NONBLOCK)) {
		return EINVAL;
	}
	error = pipe_common(p, uap->flags, fds);              // 写入本地数组
	if (error) {
		return error;
	}
	error = copyout(fds, uap->fildes, sizeof(fds));       // 写用户指针；retval 全程 __unused 未填
	if (error) {
		kauth_cred_t p_cred = current_cached_proc_cred(p);
		(void)close_nocancel(p, p_cred, fds[0]);
		(void)close_nocancel(p, p_cred, fds[1]);
	}
	return error;
}
```

**修复后 `15ed6ae`**
```c
int
pipe2(proc_t p, struct pipe2_args *uap, int32_t *retval)
{
	if (uap->flags & ~(O_CLOEXEC | O_CLOFORK | O_NONBLOCK)) {
		return EINVAL;
	}
	return pipe_common(p, uap->flags, retval);            // 直接回填 retval[0]/retval[1]
}
```

`pipe_common(proc_t, int flags, int32_t *retval)` 两版都有，负责分配管道对、把两个 fd 写进 `out[0]/out[1]`
并施加 `O_CLOEXEC→FP_CLOEXEC` / `O_CLOFORK→FP_CLOFORK` / `O_NONBLOCK→FNONBLOCK`。

**根因判定（为何 `copyout` 是错的）**：macOS 27.3 `libsystem_kernel` 的 `pipe2` stub 执行 `stp w0, w1, [x9]`——
内核须通过**系统调用返回寄存器 `retval[0]/retval[1]`（→w0/w1）**交回两个 fd，**由 stub 自己写进 `fildes` 缓冲区**。
旧实现把 `retval` 标 `__unused` 从不填写、改用 `copyout` 写用户指针：stub 随后用返回值（{0,0}）覆盖 `fildes`，
于是应用拿到 `{0,0}`（stdin/stdout），而内核真正分配的 fd（如 3、4）无人回收 → **fd 泄漏 → EBADF / 耗尽**（即 #100 现象）。
修复把 `retval` 直接透传给 `pipe_common`，与 `pipe(2)` 走同一 `retval` 约定。**结论：`15ed6ae` 确为该 pipe2 ABI 修复，无误。**

---

## 3. 移植记录（UniXNU 本地分支 `opd2515-pipe2`）

```bash
git -C /Users/mac/Project/UniXNU checkout -b opd2515-pipe2 3af1880
git -C /Users/mac/Project/UniXNU cherry-pick 15ed6ae
# -> [opd2515-pipe2 27084ee] fix(xnu): return pipe2 fds via retval ...  1 file changed, 8 insertions(+), 21 deletions(-)
# cherry-pick exit = 0，**零冲突**
```
- **冲突情况**：无。因 `15ed6ae` 的父提交正是 `3af1880`（钉扎点），cherry-pick 即复现其后继，必然干净。
- **一致性校验**：
  ```
  git diff 15ed6ae opd2515-pipe2 -- patches/xnu-12377/darwin26-syscalls.patch   ->  空（逐字节一致）
  移植后 copyout(fds, uap->fildes 出现次数 : 0   （3af1880 为 1）
  移植后 pipe2(...__unused int32_t *retval) 出现次数 : 0   （3af1880 为 1）
  移植后 return pipe_common(p, uap->flags, retval); : 存在
  ```
- **仅本地分支，未 push**：`git ls-remote origin opd2515-pipe2` 返回空；本仓远端 `GuangYiDing/*` 分支未受影响。
- 说明：因修复本就在 fork 的 `opd2515` 分支上、且是本仓钉扎点的直接后继，本步骤产物等价于「把钉扎点从 `3af1880` 前进到 `15ed6ae`」，
  正是本仓侧 `c968677` 所做的动作。移植本身不需 UniXNU 新提交。

---

## 4. 本仓 Fail-before-Fix 回归用例 `tests/test_pipe2_abi.py`

按 AGENTS.md 第 4 条「真·同源 + 测试非自证」，分三层，断言的**预期向量取自权威源**
（POSIX/Linux `pipe2(2)`、XNU 系统调用 `retval` 返回约定、macOS 27.3 `stp w0,w1,[x9]` stub、UniXNU `#428` 社区 500 次 fd 泄漏法），
**不用改后代码自身输出充当预期**。

| 层 | 类 | 是否主机可跑 | 当前结果 |
|----|----|------------|----------|
| L1 | `Pipe2AbiModelTests` | ✅ 纯主机（无需内核/设备/checkout）| **全绿** |
| L2 | `Pipe2UnixnuSourceLockTests` | ⛔ 依赖 UniXNU checkout | 有 clone 时绿；无则 **SKIP(BLOCKED)** |
| L3 | `Pipe2ActivePinTests` | ⛔ 依赖本仓钉扎已升级 / checkout | 本基线为 **SKIP(RED 见证)**；`c968677` 合入后转**硬绿** |

**Fail-before-Fix 语义（核心）**——L1 内置「旧行为=红、新行为=绿」对照模型：
```
legacy  app fds: [0, 0]  leaked: [3, 4]   -> 违反“不泄漏 / 回填 retval”契约 = RED（复现 #100）
fixed   app fds: [3, 4]  leaked: []        -> 满足契约 = GREEN
```
覆盖断言：
- `test_fixed_returns_distinct_real_descriptors_legacy_returns_std_fds`：新行为回两个新建 distinct fd；旧行为回 `{0,0}`。
- `test_legacy_leaks_500_fixed_does_not`：**社区 500 次 fd 泄漏向量**——旧行为净泄漏 1000 个 fd，新行为 0。
- `test_flags_applied_on_returned_descriptors`：`O_CLOEXEC/O_CLOFORK/O_NONBLOCK` 及组合正确施加（含 0x1000000/0x8000000/0x4，取自本机 `<fcntl.h>`）。
- `test_invalid_flags_einval_and_no_allocation`：掩码外标志位（`O_APPEND/O_RDWR/…`）两版都 EINVAL 且不分配 fd。
- `test_emfile_no_partial_leak`：第二个 fd 分配失败时第一个须释放（两版）。

**运行记录**
```bash
# 无 checkout：L1 全过，L2/L3 按设计 SKIP
python3 tests/test_pipe2_abi.py            ->  Ran 10 tests  OK (skipped=2)
# 暴露 UniXNU clone：L2 同源补丁文本红/绿对照转绿
OPD2515_UNIXNU_DIR=/Users/mac/Project/UniXNU python3 tests/test_pipe2_abi.py  ->  Ran 10 tests  OK (skipped=1)
# L3 非空转证明（monkeypatch，不改 setup_build.sh）：pin=3af1880->SKIP(RED) / 15ed6ae->PASS / deadbee->SKIP(BLOCKED)
```
> 集成提示：`scripts/preflight_audit.py` 以**显式常量**枚举 python 单测（非 glob），故本用例目前只在**手动/独立**运行；
> 若需纳入 Gate C，须编辑 `preflight_audit.py` 增列 `tests/test_pipe2_abi.py`——**不在本次可改范围**，交总指挥决策。

---

## 5. 残留风险（诚实标注，勿据此判「已修复」）

1. **⛔ 内核端到端未验证（BLOCKED）**：本 worktree 非 OPD2515 构建机，无法 `build_and_audit.sh` 编 UniXNU 内核
   （缺 `work/`、`inputs/` 专有固件、`capture/`、数据种子、`sgdisk`——见 `docs/porting/PHASE0-GATE-REPORT.md`）。
   因此「`os.pipe()`/`subprocess` 在真机 macOS 上不再 EBADF、500 次循环无 fd 泄漏」的**真机验收未做**。
   按「无真机证据不得标完整实现 / 诊断≠修复」铁律，本项最多到 **主机测试（L1/L2）+ 移植完成**，**不得标完整真机**。
2. **L1 是行为契约模型非内核**：模型验证「retval-vs-copyout 的 ABI 后果」逻辑正确性；L2 验证真实补丁文本；
   但两者都非「编译出的内核 + 真机 syscall」。真正闭环须在构建机 `--repro` 跑 OPPO #74/#78/#100 的 Python 复现脚本。
3. **修复未回流 UniXNU 主干**：`15ed6ae` 仅在 `opd2515` 分支；若 UniXNU `main` 后续分叉或本仓换钉其他分支，需重新确认包含关系。
4. **`pipe_common` 语义假设**：模型假设 `pipe_common` 把两个 fd 写入 `out[0]/out[1]` 且失败时释放已分配者（与补丁上下文一致）；
   真机 `fp_allocflags`/fd 分配最低号细节以内核实现为准。

---

## 6. 本仓侧待办（超出 C 的可改范围，交总指挥/维护者）

- **合入钉扎升级**：把本仓 `scripts/setup_build.sh` 的 `UNIXNU_COMMIT` 由 `3af1880` 升到 `15ed6ae`
  （内容等同已在 `origin/main` 上的 `c968677`）。**不在本次「只改 DEV-01 文档 + tests」范围，未擅改。**
  合入后 `Pipe2ActivePinTests.test_active_unixnu_pin_has_pipe2_fix` 由 SKIP 自动转**硬绿**，无需再动测试。
- **CI 集成**（可选）：在 `preflight_audit.py` 的 python 单测枚举里加 `tests/test_pipe2_abi.py`（需授权改该文件）。
- **真机 E3 验收**（阶段 1 配合）：构建机出 `out/opd2515-stage6b.img` 后，在 macOS 上跑
  `python3 -c "import os; os.pipe()"` × 500 + `subprocess` 冒烟，确认无 EBADF/无 fd 增长。

---

## 7. 回滚方式

**全部为本地、可逆；未 push、未提交。**

- UniXNU clone 的移植分支（仅本地）：
  ```bash
  git -C /Users/mac/Project/UniXNU checkout opd2515
  git -C /Users/mac/Project/UniXNU branch -D opd2515-pipe2
  # 若整体作废： rm -rf /Users/mac/Project/UniXNU   （clone 在仓库外，删除不影响本仓）
  ```
- 本仓新增文件（本任务仅这两处，均**未提交**）：删除 `tests/test_pipe2_abi.py` 与本文件 `docs/porting/DEV-01-PIPE2.md` 即完全回滚。
- `scripts/setup_build.sh` 未被本任务触碰，无需回滚。

---

## 8. 提交冲突说明（写给总指挥）

任务书步骤 ⑤ 写「连同测试一起**本地提交**」，但派发尾部的硬约束写「**不要提交**」。二者冲突。
本次**遵循尾部硬约束**（面板按序合并各分支）：产物**未 `git add`、未 `git commit`、未 `git push`**，
仅落盘 `tests/test_pipe2_abi.py` 与本 `docs/porting/DEV-01-PIPE2.md` 两个文件，待面板合并。
若你确需我先行本地提交，请回一句明确指令，我再执行。

---

## 附：本任务涉及的关键哈希 / 标识（可复核）

| 项 | 值 |
|----|----|
| 本仓 worktree 基线 | `d240bcf`（== 本地 main，已含 D/E 分支合并）|
| 本仓钉扎（现状，含 bug）| `UNIXNU_COMMIT=3af1880` @ `scripts/setup_build.sh` |
| UniXNU 修复提交 | `15ed6ae221d8c502668fc25792db6eaf0800bfe9`（`fix(xnu): return pipe2 fds via retval ...`）|
| UniXNU 修复父 = 本仓钉扎点 | `3af18800f86683b054043c6ef3f87f511f7dd3d2` |
| 本地移植提交（`opd2515-pipe2`）| `27084ee`（cherry-pick 15ed6ae，0 冲突，补丁文本与 15ed6ae 逐字节一致）|
| 本仓钉扎升级提交 | `c968677a16179d2cb885da6818a561291a8a96d9`（在 `origin/main`，不在本基线）|
| UniXNU `opd2515` 分支 tip | `15ed6ae`；UniXNU `origin/main` tip `e23dc72`（**不含修复**）|
| 新增回归用例 | `tests/test_pipe2_abi.py` |
