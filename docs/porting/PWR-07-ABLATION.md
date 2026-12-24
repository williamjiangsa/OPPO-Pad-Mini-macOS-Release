# PWR-07：功耗单变量 A/B 消融脚本

> **脚本**：`scripts/pwr_ablation.py`  
> **相位**：阶段 2 功耗线 PWR-07（验收体系）；真机 E3 归属 **阶段 1**（`--live`）。  
> **纪律**：单变量（一次只测一个开关）；对比前必须满足 **L-19**（无活跃 Speaker 音频断言）。

---

## 依赖与复用

| 能力 | 来源 |
|------|------|
| SSH 遥测采样 | `daily_workload.StreamCollector` + `resolve_ssh_target` / `ssh_quick` |
| 段汇总（功耗均值/峰值等） | `daily_workload_lib.summarize_phase` |
| `pmset` 断言解析 | `daily_workload_lib.parse_assertions_summary`（L-19 补充 **Speaker** 行匹配） |
| 空闲深度计数增量 | `parse_pm_idle` + `diff_pm_idle`（`pm idle` 串口/SSH；dry-run 为占位） |

不复制 collector 脚本；采样间隔与 `daily_workload.py watch` 同源（`opd-hw-check --json` + `top`/`vm_stat`）。

---

## 流程（四步）

1. **L-19 门禁**：`pmset -g assertions`（live）或 `--assertions-fixture`；若存在活跃 **Speaker** 音频客户端行 → **退出码 3**，打印命中行。
2. **确保 OFF** → 采样 `duration` 秒（**OFF 基线**）。
3. **施加 ON** → `settle` 秒稳定 → 再采样 `duration` 秒（**ON 处理**）。
4. **恢复 OFF** → 打印两段 `est_total_mw` 与 `pm_idle_delta` 对比。

内置开关（`SWITCHES`，可扩展 hook 工厂）：

| 名称 | OFF hook | ON hook | 说明 |
|------|----------|---------|------|
| `ufs_ah8` | `ufs ah8 0` | `ufs ah8 10` | UFS AHIT（#89 轨；默认应 OFF） |
| `freq_idle` | `s6 freq gov off` + `s6 thermal gov off` | `s6 freq gov on` + `s6 thermal gov on` | Stage 7 调频 |
| `s2idle` | `sysctl -w kern.opd2515.idle_sleep=0` + `opd-sleep-en 0` | `idle_sleep=1` + `opd-sleep-en 1` | 系统睡（**Hot-Toggle，Phase 1 前勿默开**） |

- **dry-run（默认）**：只打印 `[pwr] serial(dry-run)` / `sysctl(dry-run)`；采样用**合成 tick**（演示用，**非 E3**）。
- **`--live`**：SSH 上真实 `StreamCollector` + `sysctl`；**串口类 hook 标为 `phase1-TBD`**（应对接 `usb_console.py`，与 `scripts/probes/*.steps` 的 `exec:` 一致）。

---

## 用法

```bash
# 编译检查
python3 -m py_compile scripts/pwr_ablation.py

# 默认 dry-run：30s×2 窗口，UFS AH8
python3 scripts/pwr_ablation.py ufs_ah8 30

# 其它开关与 JSON 报告
python3 scripts/pwr_ablation.py freq_idle 60 --interval 5 --json

# L-19 负例（应拒绝）
python3 scripts/pwr_ablation.py ufs_ah8 10 \
  --assertions-fixture 'pid 99(coreaudiod): PreventUserIdleSystemSleep named: "Speaker"'

# 阶段 1 真机（需租约 + en1 SSH；串口 hook 待接）
python3 scripts/pwr_ablation.py ufs_ah8 120 --live --host <tablet-ssh> \
  --ticks-dir out/pwr-ablation --tag e3-001
```

| 参数 | 含义 |
|------|------|
| `switch` | `ufs_ah8` / `freq_idle` / `s2idle` |
| `duration` | 每个采样窗口秒数（默认 60） |
| `--interval` | collector 间隔（默认 5s） |
| `--settle` | ON 后等待秒数（默认 3） |
| `--live` | 关闭 dry-run，连平板 SSH |
| `--assertions-fixture` | 注入 pmset 文本测 L-19 |
| `--skip-l19` | 仅测试用，**禁止**正式 E3 |
| `--json` | 附加机器可读报告 |

正式 E3 仍须：`daily_workload.py diff <base> <curr> --strict` 核对 `gpu_dcvs` / `gpu_ifpc` / `ddr_auto` / `freq_gov` 前置一致（`opd2515-rca` 纪律）。

---

## dry-run 演示输出（本机 2026-12-24）

命令：

```bash
python3 scripts/pwr_ablation.py ufs_ah8 30 --interval 5
```

```
[pwr] dry-run: hooks only; no SSH sampling (pass --live for Phase 1 tablet)
[pwr] switch=ufs_ah8 (UFS Auto-Hibern8 (AHIT timer, PR #89 track))
[pwr] step 1/4: ensure OFF
[pwr] serial(dry-run): ufs ah8 0
[pwr] sample 'ufs_ah8_off_baseline' duration=30.0s interval=5s
[pwr] step 2/4: apply ON
[pwr] serial(dry-run): ufs ah8 10
[pwr] step 3/4: ON sample
[pwr] sample 'ufs_ah8_on' duration=30.0s interval=5s
[pwr] step 4/4: restore OFF
[pwr] serial(dry-run): ufs ah8 0

[pwr] === comparison ===
  OFF baseline: est_total_mw mean=1184.0 max=1188.0 mW; samples=6 duration_s=25.0
                pm_idle_delta: wfi=+0 c4=+0 cl5=+0 ss3=+0 ui_skip=+0
  ON treated:   est_total_mw mean=556.0 max=560.0 mW; samples=6 duration_s=25.0
                pm_idle_delta: wfi=+40 c4=+12 cl5=+0 ss3=+0 ui_skip=+0
  delta mean est_total_mw: -628.0 mW (ON − OFF)
```

说明：合成 tick 的 **−628 mW** 仅作流程演示数量级（与社区 #89 叙事同号），**不是**真机证据；E3 必须 `--live` + 纯电池隔离（见 `daily_workload` `batt suspend`）。

---

## 扩展 hook

在 `scripts/pwr_ablation.py` 的 `SWITCHES` 增加项，提供 `factory()` 返回 `(off, on)` 两个 `HookContext` 回调即可；串口命令保持 `ctx.serial()`，sysctl 用 `ctx.sysctl_write()`。

---

*工人 A · PWR-07 脚本部分 · 2026-12-24*