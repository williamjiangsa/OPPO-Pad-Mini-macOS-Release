# PWR-02 交付报告：UFS Auto-Hibern8 最小包

> 阶段 2 功耗线第二项。按 `docs/porting/PWR-01-PR-AUDIT.md` 结论实现，**不吸收** #89 的 MDSS clkgate / Stage7 自动 AH8+CL5 / 暗屏 CPU·DDR。  
> 日期：2026-12-24。本设备真机 A/B：**BLOCKED**（待阶段 1）。

## 1. 根因（引用 PWR-01）

PWR-01 §1.1 / §4 / §7.1：

- 熄屏联网待机的主杠杆是 **连接态 Auto-Hibern8**（PR #89，社区单变量声称 **−627.8 mW**），不是本地 `bfa4c47` 在 `ufsPowerOff` 里脉冲的 **1 ms AHIT**。1 ms 脉冲挂在仍 `return 0` 的 fake-sleep 后面，对熄屏功耗为 0，且与软件 UIC **混用**。
- #89 的 `runUfsAh8` 被维护者阻断：独立 `ml_io_map` 写 `REG_AHIT`，**不经 `sm8845_ufs.c`、不等 `UTRLDBR==0`**，踩 HARDWARE_REFERENCE 红线 3。
- 两套不能同时开：进 s2idle 必须 **先 `AHIT=0` 再软件 UIC**；出 s2idle 再按热开关恢复 10 ms。
- 定时取 **10 ms / `0x0c0a`**（有社区 E3），不是本地 1 ms，也先不默认 150 ms。
- **Hot-Toggle First**：全部默认 OFF，禁止 Stage7 自动 `runUfsAh8(true,10)`。

本包只修这条轨。PWR-03（#81 s2idle core）未做。

## 2. 修改内容

未改 `installer/`、`scripts/setup_build.sh`（不需要）。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515UfsProto.h` | JEDEC `ufsAh8ValidateAndEncode`（CAP.AUTOH8 / 全 `0xFF` / HCLKDIV / 范围）；10 ms → `0x0c0a` 编译期 `static_assert`；DBR 等待模型；`ah8MsForHw`（s2idle hold 强制 0） |
| `board/opd2515/patches/xnu/0047-opd2515-ufs-auto-hibern8.patch` | **唯一**写 `REG_AHIT` 的路径：`sm8845_ufs_ah8_set_ms` / `s2idle_hold`；写前/后等 `UTRLDBR==0 && inflight==0`；`run_cmd_slot` 经 `ufs_wait_ah8_prog` 串行化；各失败分支独立计数器 |
| `board/opd2515/patches/xnu/series` | 追加 `0047-…`（**不占用** 0043–0046） |
| `board/opd2515/package/Opd2515UfsBlockStorage.cpp` | **删掉** `ufsAhitSetMs(1)` 脉冲。`ufsPowerOff`：`s2idle_hold(1)` → UIC ENTER；`ufsPowerOn`：UIC EXIT → `s2idle_hold(0)` 恢复 want |
| `board/opd2515/package/Opd2515ThermalPower.cpp` | 串口 `ufs ah8` / `on` / `off` / `<ms>`，照 T6 `freq idle` 注册；**不**在 `stage7AutoEnableThread` 里打开 |
| `board/opd2515/package/Opd2515HwMon.cpp` | `kern.opd2515.ufs_ah8_ms`（`kRwIntRoot`，0..1023，默认 0，L-12） |

**热开关（默认全关）：**

```
ufs ah8              # 状态
ufs ah8 on           # 10 ms / 0x0c0a（#89 E3 档）
ufs ah8 off          # AHIT=0
ufs ah8 10           # 同上
ufs ah8 150          # 可选档，非默认
sysctl kern.opd2515.ufs_ah8_ms   # 0=OFF，10=ON
```

`ufs ah8 1` 表示 **1 ms 定时**，不是 on（避免和 T6 的 `1`=`on` 混读）。

**编码（JESD223E 5.2.6，与 #89 单测一致）：**

- scale=011b（1 ms），timer=10 → `(3<<10)|10` = **`0x0c0a`**
- 关闭：`AHIT=0`。关闭**不要求** AUTOH8，保证 s2idle 总能拆掉 AH8。
- 开启：CAP bit23 AUTOH8、HCLKDIV[15:0]≠0、ms∈1..1023；拒绝 `0xFFFFFFFF` 总线故障。预期向量来自 0007 硅上 CAP `0xd5c7031f` 与 JEDEC，不是本包输出。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `series` 与磁盘 `*.patch` 一致、0047 编号单调 | PASS（`test_unixnu_kernel_patches` 15/15，含在 Gate C） |
| `git apply --check` 0047 | PASS（在 0007→0045 叠好的 `sm8845_ufs.c` 上；本 worktree **无** `work/UniXNU`） |
| `ufs_suspend_host_test` 同源头 | PASS 13/13（`ahitEncodeMs(1)` 仍 0x0c01，只是运行时不再脉冲） |
| JEDEC / DBR 模型额外向量 | PASS（`/tmp/pwr02-ah8_extra`，未入库：`tests/` 不在本单允许改动面） |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **76 passed, 1 skipped, 0 fail** |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | 提交前 HEAD 已绿（0 error）；提交后再跑一次覆盖本包文件 |

### 真机 A/B（阶段 1）

**BLOCKED。** 未持设备租约，未 `fastboot boot`，未复测 #89 的 −628 mW。不得把本包标成「完整实现」或「已省 628 mW」。

建议阶段 1 单变量（Hot-Toggle，前置 `gpu_dcvs`/`gpu_ifpc`/`ddr_auto`/`freq_gov` 对齐）：

1. 基线：`ufs ah8 off`，熄屏联网 `pm sleep chg` 或等价窗口。
2. 干预：`ufs ah8 on`（仅 AH8，不开 clkgate/CL5）。
3. 恢复：`ufs ah8 off`，功耗应回到基线。
4. 完整性：AH8 on 期间随机读 + APFS 校验；s2idle 路径（即便仍是 fake-sleep sequencer）确认 `ah8 hold=1` 时 AHIT=0。
5. 机型：`OPD2515` / ColorOS **16.0.8.310(CN01)** `_a`。

## 4. 残留风险

- **−628 mW 未在本设备复测**（社区 E3 声称，等级止于引用）。
- **Qualcomm `REG_HCLKDIV=0xfc` 本轮未对照 live.dts / 只读转储。** 只读、写失败则拒绝 enable（偏安全）。若偏移不对且读到 0，热开关会 `clk_fail` 打不开——到时补转储，不要猜写。
- 写后 DBR 仍非 0：计 `after_warn`，**不回滚 AHIT**（在途命令时撤销更危险）。
- `ufs_wait_ah8_prog` 2 s 后仍 proceed（防卡死），与写 AHIT 有残余竞态；计数 `prog_to`。宁可不把超时改成无限等。
- s2idle 仍是 fake-sleep：`hold(1)` 的 UIC 路径要等 PWR-03 才有真实 CPU_SUSPEND。本包只保证「一旦那条路径跑起来，不会带着 AH8 进 UIC」。
- `tests/ufs_suspend_host_test.cpp` **未**加 AH8 套件（允许目录不含 `tests/`）。生产头已有 `static_assert`；后续应把 `/tmp/pwr02-ah8_extra` 向量迁进该文件。
- 未做：MDSS clkgate、暗屏 557 MHz、DDR 2-tick、Stage7 自动 AH8/CL5、软件 UIC 进内核（#81 0044 整函数属 PWR-03）。

## 5. 回滚

1. **即时（不重编）：** `ufs ah8 off` 或 `sysctl -w kern.opd2515.ufs_ah8_ms=0`。BSS 默认 0，冷启动即关。
2. **撤代码：** 从 `board/opd2515/patches/xnu/series` 删 `0047-opd2515-ufs-auto-hibern8.patch`，revert 本提交。不要改 0043–0046。

## 6. 三红线 / Hot-Toggle 自检

| 红线 | 本包 |
|---|---|
| SCMI RX `0x17610000` | 不写 |
| DDR `<16.5 GB/s` | 不改投票；AH8 不经 `ufsPreReadDdrBoost` |
| UFS 完整性：`UTRLDBR==0`、不碰 `0xd48d9000` | 写 AHIT 只在 0047；前后等 DBR+inflight；超时不写 |
| Hot-Toggle | 默认 `want_ms=0`；Stage7 不自动开；无新 boot-arg |
| 补丁号 | 0047，避开 0043–0046 |

## 7. PWR-03 接口

`ufsPowerOff` 已是「AHIT=0 → UIC ENTER」。PWR-03 把 #81 s2idle core **改号后**接到 `opd2515_enter_platform_sleep()` 即可，不必再改 AHIT 时序。不要把 #81 的 0044 再加一套 AHIT 写入。
