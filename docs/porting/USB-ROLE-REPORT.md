# 3C 交付报告：USB 数据角色自动恢复（8e85e37b → HostGate）

> 阶段 3C。一加 v0.14.1 提交 `8e85e37b`（同连接 UFP→DFP→UFP 后恢复 host）适配本仓 `HostGate`。  
> 日期：2026-12-24。真机扩展坞 A/B：**BLOCKED**（待阶段 1）。  
> **Wi-Fi 漫游提交**：工作区在本单开工时已干净，内容在面板提交 `b5fa0f0`（「指挥部工人 D 的改动」）；未 amend、未按任务书标题改写（同 PWR-05 `553a629`）。

## 1. 根因 / 缺口

`ONEPLUS-PORT-CANDIDATES.md` §③：一加 `ControllerLoan` 在数据角色交换时用 `LoanEnd::role` 结束租约；旧代码 `loanEndBars(role)=true` 把 `failedThisConnection` 钉死到拔线，同连接再变回 UFP 无法 `begin()` host。Linux `ucsi_partner_change` 在同一连接上每次 partner 变化都会更新 USB 角色。

本仓没有 `ControllerLoan` / `RoleSwitch`，用 `HostGate` + 单次 xHCI 租约。`hostGateMarkFailed` **只**在 xHCI enter 失败时置位；角色离开本身本来不 latch。缺口是：

1. **未用主机向量锁死**「同连接 UFP→DFP→UFP 必须再进 host、xHCI 失败仍要等到拔线」。
2. **唤醒路径**：PWR-05 `usbcon` s2idle `conOn` 恢复 4 ms poll 后，**没有**踢 `otgCall` 重评 HostGate；睡眠期间 `hostRoleMayEnter` 必须挡住新的 host enter。

板级 DWC3/QSCRATCH/SMMU CB2 **不直移**。一加 `Sm8750UsbHost.cpp` 的 `liveDown` / domain-pin / `LoanPhase::held` **无等价接口** → 标 **E1 TODO**，不盲写。

## 2. 修改内容

允许路径：`docs/porting/USB-ROLE-REPORT.md`、`board/`、`scripts/preflight_audit.py`。未改 `tests/`（既有 `usb_host_test` `hostGateStep` 六参签名不变）。

| 文件 | 做什么 |
|---|---|
| `Opd2515UsbProto.h` | `HostLeaveKind` / `hostLeaveBars`（unplug+role 不 bar，fail 才 bar）/ `hostGateApplyLeave` / `hostRoleMayEnter`（usbcon ready）/ `HostGate.lastLeave` |
| `Opd2515Usb.cpp` | `onOtg` 分类 leave=`role` vs `cable`；s2idle 未 ready 不 `enterHost`；`opd2515_usb_on_usbcon_s2idle`；计数；`usb role-resume on\|off` |
| `Opd2515Usb.h` | C ABI |
| `Opd2515Suspend.cpp` | `conOff`：`set_s2idle(1)` 后 `usb_on_usbcon_s2idle(1)`；`conOn`：**usbcon resume 之后**才 `usb_on_usbcon_s2idle(0)`（踢 otg 100 ms） |
| `Opd2515HwMon.cpp` | `kern.opd2515.usb_role_resume`（`kRwIntRoot`，默认 1） |
| `board/opd2515/usb_role_host_test.cpp` | 新向量 |
| `scripts/preflight_audit.py` | Gate C 登记 |

**默认 ON（正确性修复，留逃生）：** 同连接角色交换不 bar 是 Linux/UCSI 语义，不是新深睡特性。逃生 `usb_role_resume=0` 恢复一加旧行为（role 也 latch 到拔线）并关闭唤醒重评。

```
sysctl kern.opd2515.usb_role_resume=1   # 默认
sysctl kern.opd2515.usb_role_resume=0   # 逃生
usb role-resume on|off                  # 串口等价
```

**与 PWR-05：** 不改 usbcon 0046 poll 门；角色恢复 **严格在** `sm8845_usbcon_set_s2idle(0)` + `finishOn` **之后**。睡眠中 `usbconReady=0`，`act>0` 只记 `roleSkipS2idle`，不 `enterHostInternal`（那会 `usbcon_suspend_for_host`）。leave 仍允许（拔线/角色）。xHCI 租约内的 `usbcon_resume_from_host` 仍在 `leaveHostInternal` 末尾，下一次 enter 发生在它之后。

**E1 TODO（无等价接口，未写寄存器）：**

- `LoanPhase::held` / reclaim 失败永久占控制器：本仓 `leaveHostInternal` 总是 `smmuDisableHost` + GCTL device，没有 held 锁。SMMU 失败时的 boot-guard 占位 **未移植**。
- `RoleSwitch::deadline()` 防 1 ms 空转：本仓是 250 ms `otgCall`，无 past-deadline 自旋。
- 一加 `ControllerLoan` diagnostic 预算超时：本仓已有 `returnSec` 定时 leave，未改。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `usb_host_test`（既有 HostGate/Own-Bus） | **PASS**（不回归） |
| `usb_role_host_test` | **PASS**（UFP-DFP-UFP、fail 到拔线、escape bar-on-role、usbcon ready 门） |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **80 passed, 1 skipped, 0 fail**；含 `usb_host_test` 与新登记 `usb_role_host_test` |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED** 0 error / 13 warn |

### 扩展坞 / 唤醒行为（主机向量，非真机）

| 场景 | 移植前 | 移植后（默认 ON） |
|---|---|---|
| 同连接 UFP→DFP→UFP | HostGate 理论上可再进（不 latch），**无测试** | 锁死：leave=`role`、`failedGen=0`、debounce 后再 `+1` |
| xHCI enter 失败 | `hostGateMarkFailed` 到拔线 | 不变；`lastLeave=fail` |
| s2idle 中 autodock 想 enter | 可能在 usbcon poll 暂停时 `enterHost` | `usbconReady=0` 跳过 enter，醒后 `conOn` 再评 |
| `usb_role_resume=0` | — | role leave 也 latch（一加旧 bug，负对照） |

### 真机（阶段 1）**全部 BLOCKED**

1. 扩展坞枚举 host → 口上设备角色交换 DFP → 再 UFP：应在 debounce 后自动再进 host（`usb status` 见 `reenter`）。
2. `s6 sleep on` 短 freeze：`[usbcon] s2idle ON` 之后才出现 host 重进，不在 `s2idle OFF` 窗口。
3. `usb_role_resume=0` 负对照：同连接 DFP→UFP **不应**再进，直到拔插。
4. 机型 OPD2515 / ColorOS **16.0.8.310(CN01)** `_a`。

## 4. 残留风险

- **真机未跑。** 睡眠中 skip enter 若 otgCall 被取消，依赖 `conOn` 的 100 ms 重臂；`roleResumeEnabled=0` 时 `conOn` 不踢 otg。
- autodock 本仓启动默认 ON，未改。
- 未改 DWC3 角色寄存器序列；enter/leave 仍走现有 `enterHostInternal` / `leaveHostInternal`。

## 5. 后续

- 阶段 1 扩展坞 E3 + s2idle 顺序对照。
- E1：SMMU reclaim 失败是否要 held 锁，需只读 dump 后再议，禁止盲写 QSCRATCH。
- `tests/usb_host_test.cpp` 未加 v0141 向量（禁止改 `tests/`）；生产语义由 `board/opd2515/usb_role_host_test.cpp` + Gate C 锁死。
