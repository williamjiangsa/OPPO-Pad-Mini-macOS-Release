# 3C 交付报告：Wi-Fi 漫游选点移植（8e42b0e6）+ GPU-03 Gate C 登记

> 阶段 3C。一加 v0.14.1 提交 `8e42b0e6`（5 GHz 优先排序 + 弱信号刷新）落到本仓 `selectJoinBss` / 关联态 worker。  
> 日期：2026-12-24。真机酒店/机场 A/B：**BLOCKED**（待阶段 1）。  
> **PWR-05**：标题保持 `553a629` 原样，本单未改该提交。

## 1. 根因 / 缺口

`ONEPLUS-PORT-CANDIDATES.md` §②：本仓 join 已有 RSSI + 5 GHz +25（`rssi >= -72`）+ 60 s 新鲜度 + BSSID pin；**没有** 一加 `CandidateRank`（雷达信道与非雷达 5 GHz 按 RSSI 竞争、弱 5 GHz 让给 2.4）；**没有** 关联后 RSSI 跌破 Apple 漫游点时刷新扫描表。

一加 `8e42b0e6` 修的是旧 `StaClass` 把雷达信道排在非雷达 5 GHz **之后**，导致更强的合法 DFS AP 被丢掉。本仓原先用分数加成，同样会在酒店/机场多 AP 同 SSID 下选到较弱的 2.4 或非 DFS 5 GHz。

板级 WMI / SM8750 文件 **不直移**；只移植排序与弱信号边沿算法。

## 2. 修改内容

允许路径：`docs/porting/WIFI-ROAM-REPORT.md`、`board/`、`scripts/preflight_audit.py`。未改 `tests/`（既有 `wifi_host_test` 六参 `selectJoinBss` 仍走 legacy 分数，锁死 358 s 陈旧 5 GHz 等向量）。

| 文件 | 做什么 |
|---|---|
| `board/opd2515/package/Opd2515WifiScan.h` | 可调常量：`kMinRssi5Dbm=-82`（IEEE MCS0，同 `Opd2515LinkQuality.h`）、`kRoamTriggerDbm=-75`（Apple HT206207）、`kBgScanAfterOpenMs=10s`、`kRoamScanIntervalMs=15s`、legacy `kJoin5gBoostRssiDbm=-72` / `+25`。`CandidateRank.before()`：兼容 → 频段类 → RSSI → 非雷达并列优先 → 更新鲜。`BeaconSignal` / `roamScanVerdict`。`selectJoinBss` 第七参 `kJoinRankV0141`。 |
| `board/opd2515/package/Opd2515Wifi.cpp` | join 走 `kJoinRankV0141`；关联 UP 记 `staUpAtMs`；`wifiTickRoamRefresh` 在 T1 RSSI 刷新旁，SSID 定向 `pendScan`；`s2idleHold` 期间 `disarm` 且 verdict=`kRoamSkipHold`（**睡眠 hold 不漫游扫描**）；`s6 wifi pace` 打 roam 计数。 |
| `board/opd2515/wifi_roam_host_test.cpp` | 新向量（legacy 回归锁 + 雷达/弱 5G/prefer5 可调 + hold 门控）。 |
| `board/opd2515/agx_exit_reclaim_host_test.cpp` | 未改逻辑；**登记进 Gate C**。 |
| `scripts/preflight_audit.py` | `cpp_suites` 增加 `agx_exit_reclaim_host_test`、`wifi_roam_host_test`。 |

**故意不移植：** `kStaFlagRadarOk` 监管丢弃、StaClass 安全/企业网桶、NameScan 双频分段、SM8750 radio 线程。本仓扫描缓存已收 DFS，只改排序。

**与 PWR-05 / T1：** 不改 `paceServiceLoop` / `kRssiRefreshIntervalMs`。hold 时 worker 仍可 1000 ms 醒来，但 roam 只加 `kRoamSkipHold`，不置 `pendScan`。既有 `pendScan && !s2iHold` 是第二道闸。

## 3. 测试结果

### 主机（本轮）

| 项 | 结果 |
|---|---|
| `wifi_host_test`（既有 join 选点） | **PASS**（legacy 默认，358 s / -72 bonus 不破） |
| `wifi_roam_host_test` | **PASS**（v0141 雷达 vs 5G、弱 5G 让 2.4、hold 不扫描、BeaconSignal 边沿） |
| `agx_exit_reclaim_host_test` | **PASS**（Gate C 新登记，确认真实执行） |
| `python3 scripts/preflight_audit.py --public --gate-c-only --no-cache` | **79 passed, 1 skipped, 0 fail**；含新登记 `agx_exit_reclaim_host_test` 与 `wifi_roam_host_test` 各一行 PASS |
| `python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD` | **PASSED** 0 error / 13 warn |

### 酒店 / 机场多 AP 行为变化（主机向量，非真机）

同一 SSID、多 BSSID：

| 场景 | 移植前（legacy 分数） | 移植后（驱动 `kJoinRankV0141`） |
|---|---|---|
| 大厅：2.4 GHz -50，UNII-1 -73，DFS -70 | 2.4 赢（-73 无 +25 加成；-70 仍可能因 -70+25=-45 接近 2.4） | DFS -70 赢：可用 5 GHz 整档先于 2.4，同档比 RSSI |
| 走廊：当前 AP 从 -70 掉到 -75 | 只靠 T1 5 s `WMI_REQUEST_STATS` 更新 LQM，**不**主动扫同 ESS 其它 BSSID | 弱信号**上升沿**排队 **SSID 定向**后台扫描，join 缓存更新后下次重选可切到更强 5 GHz |
| 睡眠 s2idle hold | PWR-05 已跳过 scan/join | 仍跳过；hold 期间弱沿被 `disarm`，醒来后若仍弱会再触发一次（不在 hold 窗口内发扫描） |
| 关联后 10 s 内 | （无漫游扫描） | 与一加 `kBgScanAfterOpenMs` 相同，不扫 |

**未改：** BSSID pin / 隐藏 SSID 仍立即命中；60 s 不新鲜的 BSS 仍丢（358 s 陈旧 5 GHz 继续输）。

### 真机（阶段 1）**全部 BLOCKED**

1. 酒店/机场同 SSID 多 AP：应停在更强 5 GHz（含 DFS），而非贴墙 2.4。
2. 走到 -75 dBm 以下：`s6 wifi pace` 见 `roam: ok` 增加，随后 BSS 表出现其它 BSSID。
3. 睡眠 hold 期间 `roam skip hold` 上升、`ok` 不增加；醒来后若仍弱才扫描。
4. T1 pace 计数（`up` / `idle`）不因本单改变。
5. 机型 OPD2515 / ColorOS **16.0.8.310(CN01)** `_a`。

## 4. 残留风险

- **真机未跑。** 弱沿扫描是 SSID 定向 off-channel，单 MAC 会短时离开当前信道；AWDL 活跃时既有 3 s 跳扫逻辑仍适用（worker 对非定向扫描才 skip）。定向 roam 扫描**不会**走那条 AWDL skip。
- 15 s 速率限制是本仓加的（一加只靠边沿）；酒店 RSSI 在 -75 上下抖动时不会连扫。
- 本仓无监管 `RadarOk` 过滤：DFS 一直可 join，只是现在能排到前面。
- `tests/wifi_host_test.cpp` 未加 v0141 向量（本单禁止改 `tests/`）；生产路径由 `board/opd2515/wifi_roam_host_test.cpp` + Gate C 锁死。

## 5. 后续

- 阶段 1 酒店/机场 E3：同一 SSID 下记录 join BSSID/freq，弱走走廊看是否换 AP；hold 对照。
- 若要把 v0141 设成 `wifi_host_test` 默认，需工人改 `tests/` 并重写 `-72` bonus 断言。
- `agx_recovery_host_test` 本 worktree 的 `preflight_audit.py` 里仍未登记（C 的条目未合并）；本单只加了 `agx_exit_reclaim_host_test`。
