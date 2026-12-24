# S0-7 小债清偿记录

> **执行**：工人 A · 阶段 0 / S0-7 · 2026-12-24  
> **范围**：`daily_workload.py` T7.2 `refus` 解析；`disable-mobileactivationd.sh` grep 静态核对（**未改 shell**）

---

## ① `daily_workload.py` — T7.2 GPU 配额拒绝计数

**Telemetry 来源**（内核，`board/opd2515/package/Opd2515AgxAccelerator.cpp`）：

| 字段 | 格式 | 说明 |
|------|------|------|
| 每客户端行 | `refus=%u`（行尾，在 `largest=%lluKB` 之后） | `own_refused_`，该连接被 `agx_own_cap_mb` 拒绝的 mBoAlloc 次数 |
| END 行 | `refus_total=%llu` | `agx_own_refus_total`，自启动累计（各客户端 `refus=` 之和） |

**改动**：`parse_agx_mem()` 解析上述字段；`format_agx_mem_checkpoint()` 在 run/watch 起止 checkpoint 打印 `[dw] agx_mem … refus_total=…`；`diff --strict` 的 `_agx_mem_gate()` 在 `refus_total` 跨 run 或窗内增长时发出 `AGX_OWN_REFUS_*` WARN。

**原先状态**：**未解析** `refus` / `refus_total`（仅 T7.1 的 own/imp/leak）。

---

## ② `disable-mobileactivationd.sh` — `launchctl` grep 模式静态核对

脚本路径：`tools/tablet/disable-mobileactivationd.sh`（41 行）。**无 `awk`**；仅 `grep -qF` 与字面 `launchctl disable`。

### 核对表

| 位置 / 模式 | 预期匹配的标准输出 | 风险点 |
|-------------|-------------------|--------|
| L25、L33：`launchctl print-disabled system 2>/dev/null \| grep -qF "\"${LABEL}\" => disabled"`，其中 `LABEL=com.apple.mobileactivationd` | 子串 **`"com.apple.mobileactivationd" => disabled`**，出现在 `print-disabled` 的 `disabled services = { … }` 字典内（本机 macOS 样本：行前 **Tab**、键名双引号、箭头两侧空格、值为小写 **`disabled`**） | **未列入字典 ≠ disabled**：服务从未 `disable` 过时不会出现在列表中，`grep` 为假 → 脚本会执行 `launchctl disable`（符合设计）。**`=> enabled`** 或 plist 布尔表示变更会导致误报「未 disabled」。**`2>/dev/null`** 隐藏 `print-disabled` 失败（权限/旧系统无子命令）→ 可能误判为未 disabled 并重复 `disable`。 |
| L33（成功路径） | 与 L25 相同；`disable` 后应立刻能在 `print-disabled` 中看到上述子串 | **`disable` 异步/需重启**：警告分支（L37–38）已提示 reboot；若 launchd 延迟更新字典，可能 **误报 WARNING 并 exit 1**。 |
| （无 grep）L31：`launchctl disable "system/${LABEL}"` | 不依赖 grep；domain 为 **`system/com.apple.mobileactivationd`** | 标签拼写错误会静默失败或作用在错误 job 上（脚本常量固定，风险低）。 |
| L38 建议人工检查：`launchctl print-disabled system \| grep ${LABEL}` | 输出整行含 `com.apple.mobileactivationd`，**不要求** `=> disabled` 子串 | 用户可能看到 **`=> enabled`** 仍以为已禁用；与 L25 判定标准不一致（仅文档提示，非自动逻辑）。 |

### 参考：`launchctl print-disabled system` 格式（本机 2026-12-24 采样）

```text

	disabled services = {
		"com.apple.CSCSupportd" => disabled
		…
	}

```

- 外层键名：**`disabled services`**（复数、空格）。
- 条目：**`"reverse-DNS.label" => disabled`** 或 **`=> enabled`**（小写英文状态词）。
- **OPD2515 平板实机**未在本任务中执行；以上为 Apple launchd 桌面采样，与脚本假设一致。

### `launchctl print` 对比（脚本未使用）

T3/V3 验收使用 `launchctl print system/com.apple.security.cryptexd` 等；**本脚本不 grep `print` 输出**，故不存在字段级耦合。仅依赖 `print-disabled` 字典视图。

---

## 验收命令（审计用）

```bash
python3 -m py_compile scripts/daily_workload.py
python3 -c "from scripts.daily_workload import parse_agx_mem; s='''[agx] Foo(1): bos=0/0 own=0MB imp=0MB views=0 refus=2\n[agx] END clients=1 busy=0 own_total=0MB imp_total=0MB leak=0MB/0 refus_total=2'''; print(parse_agx_mem(s))"
grep -n grep tools/tablet/disable-mobileactivationd.sh
```