# PWR-05 交付报告：外设休眠（Wi-Fi / BT / 音频 quiesce + #103 恢复）

> 阶段 2 功耗线第五项。按 `docs/porting/PWR-01-PR-AUDIT.md` §3.1 / §7 与 `COMMUNITY-INTEL.md` **OPPO #103** 实现：s2idle 路径上 Wi-Fi/BT/音频暂停与唤醒恢复。  
> **吸收** #81 外设 quiesce **形状**（进睡前停扫描/UART RX/音频泵，醒后恢复）。  
> **不吸收** #81 默认可生效项：Wi-Fi WoW / RBM 8→6 / `LISTEN_INTERVAL=1` / dbglog 不全关 / 删 AWDL vdev 1 / ADSP GRAPH_STOP+LLCC island / USB PHY。  
> `HW-ISSUE-PREP.md` **无 #103 专节**（仅 #105/#99/#80）；#103 情报来自 COMMUNITY-INTEL + PWR-01 §3.1。  
> 日期：2026-12-24。本设备真机 A/B：**BLOCKED**（待阶段 1）。未提交、未推送。无新 xnu 补丁（IOKit-only，不占 0050）。

## 1. 根因（引用 PWR-01 / #103）

| 问题 | 社区/审计结论 | 本包做法 |
|---|---|---|
| 息屏后外放无声需重启（**#103**） | ADSP GLINK TX `inFlight=4` 卡死；#81 用 GRAPH_STOP + island **未覆盖**此卡死，且踩 **L-19** | 进睡 **只暂停 DMA pump**（不 GRAPH_STOP）；**仅当 0048 真正 freeze** 后清 `slotBusy`/`inFlight`，再在 `resume_done` 后 `runTfaInit()`+`runTfaPower(true)`（slot **0x0210/0x0211**，同 `97a7f7d`） |
| Wi-Fi 进睡仍扫描 | #81 WoW 与 T1 **互补**；不得改 T1 常数 | `s2idleHold` 叠 T1 `kPaceIdleLongMs=1000`，挂起 scan/join 队列；不翻 `paceBackoffEnabled`；无 WoW |
| BT UART RX 空转 | #81 停 RX、保持配对；Hot-Toggle | 停 UART RX/TX drain，**保留 IBS/配对**；wait 100 ms（已有 `lpm_is_sleeping` 路径） |
| fake-sleep 误 quiesce | sequencer `skipPlatform` 仍跑 `off()` | `periphArmed = s6 sleep on && platform_live`；未武装则 `off()`/`TFA hook` 全 no-op |

**接线：**

```
s6 sleep on（唯一武装）
  → sequencer prepare/off：periph off = wifi hold + bt rx pause + audio pump pause
  → PWR-03 0048 freeze  → PlatState.didFreeze=1
  → sequencer on()：bt unhold + audio unpause（若 freeze 则 inFlight 清零）+ wifi unhold（掉线则 re-queue join）
  → resume_done (0x62) 之后：仅 didFreeze 时 enqueue runTfaInit+unmute
```

两道门：无 `s6 sleep on` → 不 quiesce、不 TFA。息屏但未走 s2idle **不修 #103**（Hot-Toggle；留给阶段 1 / 后续 PWR）。

## 2. 修改内容

允许路径：`docs/porting/PWR-05-REPORT.md`、`board/`、`tests/tfa9866_host_test.cpp`。未改 `scripts/`（故 **无新 `.cpp` TU**，glue 进现有 Suspend/Rproc/Wifi/Bluetooth/PlatformSleep）。未改 xnu `series`（不占 0050）。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515PeriphSleepProto.h` | 零内核 FSM：armed / pause-pump / inFlight reset / T1 1000 ms overlay / reconnect 谓词；`kDefaultOn=0` |
| `board/opd2515/package/Opd2515PeriphSleep.h` | C ABI |
| `board/opd2515/package/Opd2515Tfa9866Proto.h` | `tfaResumePlan()`：freeze+s6 → init+unmute，slot 锁死 0x0210/0x0211 |
| `Opd2515Suspend.cpp` | `"periph"` 契约 `kOpdPrioAudio=30`；off/on/resume_hooks 全包在 `s6 sleep` 内 |
| `Opd2515PlatformSleep.cpp` | `didFreeze` 仅在调用 `opd2515_s2idle_enter()` 时置位；`resume_done` 消费后调 hooks |
| `Opd2515Rproc.cpp` | pump `s2idlePause`；freeze 后清 inFlight；`kCmdTfaS2idleResume` 在 rproc worker 上 `runTfaInit`+`runTfaPower(true)` |
| `Opd2515Wifi.cpp` | hold 停 scan/join；pace overlay 1000 ms；掉线 re-queue `activeConnReq` |
| `Opd2515Bluetooth.c` | `gS2idleRxHold` 停 UART drain，IBS 仍 tick |
| `tests/tfa9866_host_test.cpp` | **原 2/2 立体声不回归** + PWR-05 resume/periph 向量 |

**热开关（默认全关，无新串口命令）：**

```
s6 sleep on     # 武装 PWR-03 freeze **和** 本包外设 quiesce
s6 sleep off    # 下次 go 仍 FAKE；periph off() no-op
```

**故意不进本包：**

- #81 WoW / 魔术包 / ARP 代答、RBM、LISTEN_INTERVAL、dbglog 默认、AWDL vdev 删除
- ADSP GRAPH_STOP / `configureAdspIsland`（L-19 + #103 未修的那条路径）
- USB PHY、SCMI RX `0x17610000`、UFS AHIT（PWR-02 已管）
- 无 `s6 sleep` 的普通息屏 #103（需另开热开关，本包不改默认行为）

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `clang++` `tfa9866_host_test` ASan+UBSan | **PASS**（原 2/2 立体声 0x34→0x0210 / 0x35→0x0211 + fail-closed **不回归**；另跑 PWR-05 resume/periph 谓词） |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **77 passed, 1 skipped, 0 fail** |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED** 0 error / 13 warn（整分支 vs main，非本包独有） |

### 真机 A/B（阶段 1）

**全部 BLOCKED。** 未持设备租约，未 `fastboot boot`。不得把本包标成「#103 已修复」或「外设深睡已完整实现」。

建议阶段 1 单变量（Hot-Toggle，前置 `gpu_dcvs`/`gpu_ifpc`/`ddr_auto`/`freq_gov`/`ufs ah8` 对齐；机型 OPD2515 / ColorOS **16.0.8.310(CN01)** `_a`）：

1. **负对照：** `s6 sleep off`，熄屏再亮 → 外放仍应走原路径（本包不触发 TFA/inFlight reset）。
2. **#103 正对照：** `s6 sleep on` → 一次短 freeze → 唤醒后 `rproc audio beep` 可听；`inFlight` 不再钉死 4；左右 TFA `0x22` 仍为 0x0210/0x0211。
3. **Wi-Fi：** freeze 前已关联 → 醒后仍 UP 或自动 re-join；`s6 wifi pace` 开关未被翻转。
4. **BT：** 配对仍在；UART RX 在 freeze 期间不空转（串口 `[periph] s2idle OFF/ON`）。
5. 稳定：`pid_drift=={}`、`new_ips==0`、`smmu_err==0`。**禁止**在 Speakers 活跃时 `rproc audio stop`（L-19）。

## 4. 残留风险

- **真机未跑。** TFA I2C 在 rproc worker 上串行，若 cmd ring 满会丢 `kCmdTfaS2idleResume`（现有 drop 计数）。
- **普通息屏 #103 未修。** 只有真正走过 0048 freeze 才清 inFlight / 重跑 TFA。
- **Wi-Fi reconnect** 依赖 `activeConnReq` 仍带 SSID/PSK；若从未 join 过则不重连。
- **BT hold** 期间主机 HCI 命令会积在 FIFO；长睡后需验证 BlueZ/IOBluetooth 不超时断链。
- **未做：** WoW、ADSP island、USB PHY、无 freeze 的息屏音频看门狗。
- 本 worktree **无** `work/UniXNU`；本包无新内核补丁。

## 5. 后续 / 不在本包

- 阶段 1 runbook 跑上表 5 项；E3 后再考虑是否把 #103 钩到非 s2idle 息屏（仍须独立热开关）。
- PWR-06/07 不要把 RBM/LISTEN/WoW 从这里「顺手打开」。
- 工人若要把 periph proto 向量迁出 `tfa9866_host_test`，须改 `scripts/preflight_audit.py`（本包未动 `scripts/`）。
