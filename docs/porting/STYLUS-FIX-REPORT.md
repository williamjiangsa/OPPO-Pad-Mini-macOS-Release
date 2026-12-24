# 3D 交付报告：#99 手写笔三帧 inRange 迟滞（可调）

> 阶段 3D。社区 [#99](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/issues/99) Pencil 3 Pro 长笔画被切段 / 悬停光标闪。  
> 日期：2026-12-24。真机笔记 App 连续性：**BLOCKED**（待阶段 1）。  
> **Wi-Fi**：`b5fa0f0` 标题保持原样，未 amend。

## 1. 根因（含算术）

`filterStylusSample`：`!raw.inRange` 时 `missCount` 到 **3** 才发 `InRange=0`。GT9966 HBP 与 OLED 锁 **120 Hz**：

```
gTargetPeriodUs = 8333          // Opd2515TouchProbe.cpp
window = 3 × 8333 µs = 24999 µs ≈ 25.0 ms
```

同 3 帧在 240 Hz（4167 µs）会变成 **≈12.5 ms**。面板若因 SPI 拉长到 ~16 ms/帧，三帧约 **48 ms**。

驱动里 `decodeStylusSample` 失败时 `valid=false, inRange=false`，**仍送进 filter**，所以 IQ 偶发低于 `kTipDetectThresh` 的三帧就会假抬笔。另有独立 **40 ms** proximity：没有 type=0x05 才超时。两条路径不一致：无效 0x05 流走 25 ms 三帧，完全无帧走 40 ms。

### 一加三提交（可吸收判定）

| Commit | 语义 | 对本仓 |
|--------|------|--------|
| **`7cd482ef`** | NT36536 `PenDecode::Ignore`：`0xF0` / 未知 ID / 校验失败 **不 Release**，笔画保持 | **可吸收**：GT9966 `!valid` 对应 Ignore；默认关（见下） |
| **`305c16b3`** | GPIO bitbang SPI 纯 RX/MISO 节拍，减丢帧 | **不可直移**（本仓 GENI SE-DMA，非 GPIO） |
| **`a50ccdaf`** | Sensors 跟 display/键盘 **notification**，去掉 2s/30s 轮询 | **与 inRange 无关**，不吸收 |

H1 为 **E1**（标题+代码闭合，无真机 E2/E3），故 **默认保持 3 帧**，新策略挂开关。

## 2. 修改内容

允许路径：`STYLUS-FIX-REPORT.md`、`board/`、`scripts/preflight_audit.py`。未改 `tests/`（既有 `stylus_host_test` 三参 `filterStylusSample` 仍走 legacy）。

| 文件 | 做什么 |
|---|---|
| `Opd2515StylusProto.h` | `stylusFrameLiftWindowUs`、`StylusLiftCfg`（`holdMs` / `missFrames` / `ignoreInvalid` / `nowMs`）；时间窗 lift；legacy 三参 overload |
| `Opd2515TouchProbe.cpp` | 读 sysctl 调 filter；`touch styluslift` / `stylusinv` |
| `Opd2515HwMon.cpp` | `kern.opd2515.stylus_lift_ms`、`stylus_ignore_invalid` |
| `board/opd2515/stylus_lift_host_test.cpp` | 25.0 ms 算术锁 + 40 ms 窗 + Ignore |
| `scripts/preflight_audit.py` | Gate C 登记 |

**默认保持现状（行为调整，非已证实正确性）：**

```
sysctl kern.opd2515.stylus_lift_ms=0          # 默认：3 帧 ≈ 25.0 ms @ 120 Hz
sysctl kern.opd2515.stylus_lift_ms=40         # 时间窗，与 40 ms proximity 对齐（阶段 1 建议）
sysctl kern.opd2515.stylus_ignore_invalid=0   # 默认：!valid 计 miss
sysctl kern.opd2515.stylus_ignore_invalid=1   # 7cd482ef：填料不抬笔
```

串口：`touch styluslift 0|N`、`touch stylusinv 0|1`。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `stylus_host_test`（既有 3 帧向量） | **PASS**（三参 legacy 不回归） |
| `stylus_lift_host_test` | **PASS**（24999 µs 锁、40 ms 窗在 24 ms 不抬、Ignore 三次仍不抬、窗内恢复不抬） |
| Gate C `--public --gate-c-only --no-cache` | **81 passed, 1 skipped**（`kbd_rime_host_test` 无 librime） |
| `check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED**（0 errors；相对 `origin/main` 的 13 warning 含既有跨子系统 WARN，非本包引入） |

### 真机（阶段 1）**全部 BLOCKED**

走 `pad_ui.py` 真实笔记 App，禁串口后门。机型 OPD2515 / ColorOS **16.0.8.310(CN01)**。

1. 负对照 `stylus_lift_ms=0`：复现长笔画切段则 H1 成立。
2. `stylus_lift_ms=40`：同一套笔画切段应减少；真抬笔延迟不超过 proximity 40 ms。
3. 可选 `stylus_ignore_invalid=1` 单变量。
4. `pid_drift=={}`、`new_ips==0`、`smmu_err==0`，不改 `touch_mode`（L-07）。

不得把本包标成「#99 已修复」。

## 4. 残留风险

- **E1 未升 E2。** 25 ms 窗是代码算术，不是抓包证实的 IQ 掉线分布。
- `ignore_invalid=1` 时 filter 几乎不再因 decode 失败抬笔，只靠 40 ms 无 valid 的 proximity（`raw.valid` 才刷新 `gStylusLastAbs`）。
- 未动 GENI SPI（305c16b3 板级不可拷）。

## 5. 后续

- 阶段 1 笔记 App E3 后，若切段消失且无抬笔变钝，再考虑把默认改为 `stylus_lift_ms=40`。
- `tests/stylus_host_test.cpp` 未加新向量（禁止改 `tests/`）。
