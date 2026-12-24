# PHASE2-FINAL-CHECK · 工人 C 收尾小单（外仓 + A 冲突处理）

> 本轮触发：B 终检发现两处外仓收尾项，且并入工人 A 改动时 `scripts/preflight_audit.py` 发生冲突。  
> 本轮边界：只处理外仓本地状态、`docs/porting/DEV-01-PIPE2.md`、`docs/porting/PHASE2-FINAL-CHECK.md`；不推送、不部署。  
> 提交策略冲突：任务顶部要求本仓 PHASE2-FINAL-CHECK **本地提交**，尾部又要求“**不要提交**”；本报告按更严格收尾规则**仅落盘，不自动 commit**，等待总指挥确认。

---

## 1. A 并入冲突：`scripts/preflight_audit.py`

- 冲突位置：Gate C `cpp_suites` 列表末尾。
- HEAD/C 侧意图：保留 `agx_recovery_host_test` 注册。
- A 侧意图：保留新增主机测试注册：
  - `agx_exit_reclaim_host_test`
  - `wifi_roam_host_test`
  - `usb_role_host_test`
  - `stylus_lift_host_test`
  - `agx_bo_hist_host_test`
- 处置：保留双方全部条目，顺序为 C 侧 recovery 在前、A 侧五项在后。
- 验证：
  - 无 `<<<<<<< / ======= / >>>>>>>` 冲突标记。
  - `python3 -m py_compile scripts/preflight_audit.py` 通过。
  - AST 扫描 `cpp_suites` 无重复 label。

---

## 2. 外仓节：最终引用状态

| 外部仓 / 分支 | HEAD | 含义 | 推送状态 |
|---|---:|---|---|
| UniXNU `opd2515` | `15ed6ae` | DEV-01 pipe2 修复上游提交，本仓 `UNIXNU_COMMIT` 钉扎目标 | 本地引用，未 push |
| UniXNU `opd2515-gpu04` | `44131f3` | GPU-04 Turnip idle age / cache trim 移植 | 本地分支，未 push |
| UniXNU `opd2515-gpu05` | `1ca41c1` | GPU-05 内存压力响应移植（notify / 重试阶梯 / 角色预算，默认行为不变） | 本地分支，未 push |
| AdrenoMetal `opd2515-telemetry-fix` | `88587d8` | Telemetry fix 收尾引用，PHASE2 面板合并需按此状态校验 | 本地分支，未 push |

### GPU-05 UniXNU 提交

- 分支：`opd2515-gpu05`
- 提交：`1ca41c1`
- 提交信息：`GPU-05: 内存压力响应移植（notify/重试阶梯/角色预算，默认行为不变）`
- 改动范围：仅 `patches/mesa/turnip-darwin-bo-cache-trim.patch`，`235` 行新增、`13` 行删除。
- 本地验证：当前 patch 在重建的 `tu_knl_darwin.cc` patch-stack base 上通过 `git apply --check` / `git apply`。
- 未验证：完整 Mesa tree、Turnip 编译、host smoke、真机 V6。

### UniXNU pipe2 冗余分支删除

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

---

## 3. 本仓文档处理

- `docs/porting/DEV-01-PIPE2.md`
  - 已把 pipe2 分支引用更新为「直接使用上游 `15ed6ae`，冗余本地分支已删」。
  - 保留历史验证记录，但明确 `opd2515-pipe2` 已删除，不作为交付分支。
- `docs/porting/GPU-05-REPORT.md`
  - 当前 HEAD 中仍保留上一轮文本，称 UniXNU GPU-05「尚未本地提交」。本轮已在外部 UniXNU 本地提交 `1ca41c1`。
  - 由于本轮只允许改 `DEV-01-PIPE2.md` 与 `PHASE2-FINAL-CHECK.md`，未同步修改 `GPU-05-REPORT.md`；后续面板合并或 C 下一轮应把该过期表述改为已提交状态。

---

## 4. 剩余门禁风险

- 本轮未跑完整 Gate C：当前 worktree 同时处于 A 并入后的批量 staged changes 状态，跑全量 Gate C 会混合验证 C 冲突消解与 A 新增 host tests，结果归因不清。
- `scripts/preflight_audit.py` 冲突已消且已 `git add` 标记解决，但未提交，以便总指挥/面板决定是否 squash。
- GPU-05 仍是 E1 静态审查 + patch-stack apply 验证；不得据此开启任何新默认值。
