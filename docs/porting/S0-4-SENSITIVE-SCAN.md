# S0-4 敏感信息扫描报告

- 扫描日期：2026-12-24
- 扫描方式：`grep -niE`，模式：`password|passwd|token|secret|api[_-]?key|BEGIN (RSA|OPENSSH|EC) PRIVATE KEY|ssh-rsa|ssh-ed25519|@gmail|@qq|@163|tailscale|/Users/[a-z]+/|100\.[0-9]+\.[0-9]+\.[0-9]+|192\.168\.`
- 扫描范围：`docs/orchestration/` 全部 .md、`docs/porting/PHASE2-PLAN.md`、`docs/porting/FEATURE-GAP-MATRIX.md`、`BASELINE.md`

## 逐文件结果

| 文件 | 结果 |
|---|---|
| `docs/orchestration/POWER_TUNING.md` | 无命中 |
| `docs/orchestration/assertion-cleanup-48.md` | 无命中 |
| `docs/orchestration/power-survey.md` | 无命中 |
| `docs/porting/PHASE2-PLAN.md` | 文件不存在 |
| `docs/porting/FEATURE-GAP-MATRIX.md` | 文件不存在 |
| `BASELINE.md` | 无命中 |

## 处置

- 零命中文件（4 个）：
  - `docs/orchestration/POWER_TUNING.md`、`docs/orchestration/assertion-cleanup-48.md`、`docs/orchestration/power-survey.md` —— 本已受 git 追踪且无变更，无需新动作（已处于入库状态）。
  - `BASELINE.md` 与本报告 —— 已 `git add` 并本地提交（提交信息「S0-4: 入库已审查文档」）；未推送远程。
- 有命中文件（0 个）：无。
- 文件不存在（2 个）：`docs/porting/PHASE2-PLAN.md`、`docs/porting/FEATURE-GAP-MATRIX.md`（扫描时 `docs/porting/` 目录尚不存在，未做查找，仅报告不存在）。