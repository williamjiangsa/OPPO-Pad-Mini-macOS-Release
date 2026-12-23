# installer NDJSON 协议规范（UI ↔ 后端）

> 适用对象：`installer.img` 内的安装后端（`installer/backend/`，initramfs 内 Python 3.11 仅标准库）与触控 UI（LVGL 前端）。
>
> **本文件 + [`step_ids.py`](step_ids.py) + [`messages.schema.json`](messages.schema.json) + [`state.schema.json`](state.schema.json) 是全项目唯一共享契约。**
> 其它子项目（UI、构建脚本、CI 冒烟测试）只读依赖本目录，**严禁**在各自实现里另立字段名或消息名；
> 需要新增消息/字段时，先改本目录并同步 `messages.schema.json`，再改实现。

---

## 1. 传输层（Framing）

- 双向均为 **NDJSON**：一行一个 JSON 对象，`\n` 结尾，**行内不得出现裸换行**。
- 每个对象**必含 `type` 字段**（字符串），接收方据此分派。
- 编码固定 **UTF-8**，序列化使用 `ensure_ascii=False`（中文文案直出）、`sort_keys=True`（字节级可复现，便于 CI 比对）。
- 后端 → UI 走 **stdout**；UI → 后端走 **stdin**。**stderr 永远不属于协议**（只放 Python traceback 与 BusyBox 噪声，UI 必须忽略或仅落盘）。
- 后端每写一行必须 `flush()`；initramfs 下 stdout 可能是管道（全缓冲），不 flush 会导致 UI 卡死在等待。
- 未知 `type`、未知字段：**接收方必须忽略并继续**，不得崩溃（前向兼容）。但发送方不得依赖这一点新增语义——新语义必须升 `proto`。
- 单行长度软上限 **64 KiB**；超长内容（日志、错误堆栈）由发送方自行截断，不得分片。

### 1.1 版本协商

握手由后端发起：后端启动后第一行**必须**是 `hello`，其中 `proto` 为整数协议版本（当前 **1**）。
UI 若不支持该 `proto`，应自行显示"版本不匹配"并退出，**不要**尝试降级解析。
`proto` 仅在**不兼容**变更时 +1（删除消息、改字段语义、改字段类型）；纯新增可选字段不升版本。

---

## 2. 后端 → UI 消息

| `type` | 语义 | 时机 |
|---|---|---|
| `hello` | 握手 | 启动后第一行，仅一次 |
| `step_list` | 步骤清单与当前状态 | `hello` 之后、以及每次 resume/状态批量变化时 |
| `step_status` | 单步状态变化 | 每步 pending→running→done/failed/skipped |
| `progress` | 步骤内细粒度进度 | 下载/写盘等长耗时操作中 |
| `wifi_scan_result` | WiFi 扫描结果 | 响应 `wifi_scan` |
| `ask` | 向用户提问并**阻塞**等待 `answer` | 任意时刻 |
| `log` | 人类可读日志 | 任意时刻 |
| `done` | 全流程成功结束 | 最后一行（成功路径） |
| `fatal` | 不可恢复失败，后端即将退出 | 最后一行（失败路径） |

### 2.1 `hello`

```json
{"type":"hello","proto":1,"installer_version":"0.6.0-installer.1"}
```

- `proto`（int，必填）：协议版本，当前 `1`。
- `installer_version`（string，必填）：installer.img 自身版本号；与 `state.json.installer_version` 必须一致。

### 2.2 `step_list`

```json
{"type":"step_list","steps":[{"id":"check","title":"设备体检","status":"done"},{"id":"probe","title":"存储空间评估","status":"running"}]}
```

- `steps`（array，必填）：**必须按 `STEP_ORDER` 顺序给出全部 9 步，一步不少**（UI 据此画进度条与断点续装位置）。
- `steps[].id`：取值见 §5 `STEP_ORDER`。
- `steps[].title`：中文短标题，取自 `step_ids.STEP_TITLES`（UI 可自行本地化覆盖，但 `id` 是唯一键）。
- `steps[].status`：`pending` | `running` | `done` | `failed` | `skipped`。

### 2.3 `step_status`

```json
{"type":"step_status","step":"gpt","status":"failed","error":{"code":"gpt.readback_mismatch","message":"主 GPT 回读与期望不一致","recoverable":true}}
```

- `step`（string，必填）、`status`（string，必填，同上五态）。
- `error`（object，**仅 `status=="failed"` 时出现**）：`{code,message,recoverable}`，见 §4。
- 同一步骤的 `attempts`/耗时不进本消息，UI 需要时从 `state.json` 读（避免协议里塞两份真相）。

### 2.4 `progress`

```json
{"type":"progress","step":"shngroot","stage":"download","message":"下载 AEA 分块 12/240…","fraction":0.051,"bytesDone":402653184,"bytesTotal":7838909440}
```

字段命名**与 `scripts/ota_local_build.py: emit_progress()` 既有格式对齐**（`stage` / `message` / `fraction` / `bytesDone` / `bytesTotal` 五字段一字不改，便于首装与 OTA 共享同一套 UI 渲染与 Swift 侧 `OPDUpdaterCore.ProgressEvent` 解码），
installer 侧**仅新增一个 `step` 字段**定位所属步骤：

- `step`（string，必填）：所属步骤 id。
- `stage`（string，必填）：步骤内阶段标识（小写 snake_case，如 `download` / `decrypt` / `write` / `verify` / `mount` / `extract`）。
- `message`（string，必填）：中文人类可读进度文案。
- `fraction`（number，必填）：`0.0`–`1.0`，**本步骤内**的完成比例（不是全局比例；全局比例由 UI 用 `step_list` 自行合成）。发送方必须夹紧到 `[0,1]`。
- `bytesDone` / `bytesTotal`（int，必填，`>= 0`）：字节口径进度；**不适用时固定填 `0`**（与 `emit_progress()` 行为一致，UI 需把 `bytesTotal==0` 当作"无字节口径"而非"0%"）。

`progress` 是**可丢弃**消息：UI 丢几帧不影响正确性，后端不得把状态机推进依赖在 `progress` 上。建议节流到 ≤ 10 条/秒。

### 2.5 `wifi_scan_result`

```json
{"type":"wifi_scan_result","networks":[{"ssid":"Example-5G","rssi":-47,"sec":"wpa2-psk"}]}
```

- `networks`（array，必填，可为空数组）。
- `ssid`（string，必填）：UTF-8 SSID；非 UTF-8 或隐藏 SSID 由后端过滤掉，不上报。
- `rssi`（int，必填）：dBm，负值。
- `sec`（string，必填）：归一化枚举 `open` | `wep` | `wpa-psk` | `wpa2-psk` | `wpa3-sae` | `enterprise` | `unknown`（由 `wpa_cli scan_results` 的 flags 列映射，见 `backend/wifi.py`）。
- 后端按 `rssi` 降序、同 SSID 去重后再上报；UI 不做去重。

### 2.6 `ask`

```json
{"type":"ask","id":"ask-7","kind":"choice","prompt":"选择 macOS 数据盘容量","options":[{"value":"328","label":"328 GiB（推荐）"},{"value":"150","label":"150 GiB"}],"meta":{"danger":true,"confirm_hold_ms":2000}}
```

- `id`（string，必填）：本次会话内唯一的问答关联键（后端生成，形如 `ask-<N>`）。UI 的 `answer` **必须原样回填**。
- `kind`（string，必填）：`confirm` | `choice` | `text` | `password` | `wifi_select` | `device_code` | `usb_pick`。
- `prompt`（string，必填）：中文问题文案。
- `options`（array，可选）：`[{value,label,detail?}]`，`kind` 为 `choice` / `wifi_select` / `usb_pick` 时**必填**；其余 kind 不得出现。
- `meta`（object，可选）：UI 渲染提示，**全部为可选且 UI 可忽略**。约定键：
  - `danger`（bool）：破坏性操作，UI 用警示配色。
  - `confirm_hold_ms`（int）：要求长按确认的毫秒数（GPT 写入等不可逆步骤用）。
  - `default`（string）：默认值/默认选项的 `value`。
  - `placeholder`（string）、`min_len`/`max_len`（int）：`text`/`password` 输入约束。
  - `verification_uri`（string）、`user_code`（string）、`expires_in`（int）、`interval`（int）：`device_code` 专用（GitHub Device Flow 原语透传）。
  - `step`（string）：触发本问题的步骤 id（便于 UI 上下文显示）。

**阻塞语义**：后端发出 `ask` 后**阻塞等待**配对 `answer`，期间不推进状态机，但仍会处理 `abort`（立即中止）与 `wifi_scan`（因为 `wifi_select` 界面上用户会要求重扫）。
同一时刻**最多一个未决 `ask`**。后端收到 `id` 不匹配的 `answer`（迟到/过期）时**必须丢弃并打一条 `log`**，不得误用为当前问题的答案。

各 `kind` 的 `answer.value` 类型见 §3.2。

### 2.7 `log`

```json
{"type":"log","level":"warn","message":"persist 分区只读挂载失败，回退 ro,noload"}
```

- `level`（string，必填）：`debug` | `info` | `warn` | `error`。
- `message`（string，必填）：单行文案；多行内容必须拆成多条或替换换行。
- `log` 同时由后端落盘到 ESP 的 `install.log`（见 §6），UI 侧只需渲染 `info` 及以上。

### 2.8 `done`

```json
{"type":"done","reboot_target":"macos"}
```

- `reboot_target`（string，必填）：`macos` | `android` | `installer` | `none`。
  - `macos`：安装完成，重启后由 UniXNU.efi 菜单进 macOS（首装带一次性 `data-reset=1`）。
  - `android`：仅做了体检/收缩前置，需回 Android 继续清理。
  - `installer`：需再次进入安装环境（例如分步安装的中途节点）。
  - `none`：不需要重启。
- `done` 之后后端**不再发任何消息**并以退出码 `0` 退出。

### 2.9 `fatal`

```json
{"type":"fatal","code":"state.unwritable","message":"ESP 上 state.json 落盘失败，安装已安全停止"}
```

- `code`（string，必填）：见 §4 错误码规范。
- `message`（string，必填）：中文可读原因。
- `fatal` 之后后端**不再发任何消息**并以非零退出码退出（见 §7）。
- **`fatal` 的契约是"已停在安全点"**：发出前后端必须已完成 `state.json` 落盘，使得下次 `fastboot boot installer.img` 能从同一位置续装。

---

## 3. UI → 后端 消息

| `type` | 语义 |
|---|---|
| `start` | 携带用户配置，启动安装流水线 |
| `answer` | 回答一个未决 `ask` |
| `retry` | 重试某个 `failed` 步骤 |
| `skip` | 跳过某个 `failed` 步骤（仅 `recoverable` 失败且步骤可跳过时允许） |
| `wifi_scan` | 请求扫描 WiFi |
| `wifi_join` | 请求连接 WiFi |
| `abort` | 请求中止安装 |

### 3.1 `start`

```json
{"type":"start","config":{"data_gib":328,"payload_source":"github","wifi":{"ssid":"Example-5G"}}}
```

- `config`（object，必填）：与 `state.schema.json` 的 `config` **同构**（后端会原样存进 `state.json.config`）。
  - `data_gib`（int，必填）：macOS 数据盘容量档位，取值 `328` | `150` | `118` | `86`。
    **首次 `--init-data` 之后不可无损扩容**，UI 必须在此之前用 `confirm` + `confirm_hold_ms` 做强确认。
  - `payload_source`（string，必填）：`github` | `usb` | `skip`，即 boot.img（私有 CI 产物）的来源。
  - `wifi`（object，可选）：`{ssid, saved?}`；**`psk` 永不出现在 `config` 里，也永不落盘**（只经 `wifi_join` 一次性传递）。
- 续装场景：UI 仍发 `start`；后端若在 `state.json` 中发现已有 `config`，**以已落盘的为准**，并对冲突项发 `log level=warn`（防止续装时用户改档位导致分区与数据盘尺寸不一致）。

### 3.2 `answer`

```json
{"type":"answer","id":"ask-7","value":"328"}
```

- `id`（string，必填）：必须等于对应 `ask.id`。
- `value`（必填）：类型按 `kind` 约定——

| `ask.kind` | `value` 类型 | 说明 |
|---|---|---|
| `confirm` | bool | `true` 同意 / `false` 拒绝 |
| `choice` | string | 必须是某个 `options[].value` |
| `text` | string | 原始文本 |
| `password` | string | 明文口令；后端**绝不**写入 `state.json` 或 `install.log` |
| `wifi_select` | string | 选中的 SSID（即某个 `options[].value`） |
| `device_code` | bool | `true` = 用户已在别处完成授权、请后端去轮询；`false` = 放弃 |
| `usb_pick` | string | 选中的 U 盘文件路径（某个 `options[].value`） |

后端收到类型不符的 `value` 时，**重发同一个 `ask`（新 `id`）并打 `log level=warn`**，不得猜测用户意图。

### 3.3 `retry` / `skip`

```json
{"type":"retry","step":"firmware"}
{"type":"skip","step":"payload"}
```

- `step`（string，必填）：必须是当前处于 `failed` 的步骤 id。
- `retry`：`attempts` +1 后重跑该步骤（重跑前仍会先 `verify`，见 §5.2）。
- `skip`：标记 `skipped` 并继续后续步骤。**后端有权拒绝**：若该步骤被后续步骤 `requires`，或失败 `recoverable == false`，后端回 `log level=error` 并保持 `failed`。
  当前仅 `payload`（可事后在 macOS 侧补）与 `selfimage`（纯便利功能）允许 `skip`。
- 不针对 `failed` 步骤的 `retry`/`skip` 一律忽略并 `log level=warn`。

### 3.4 `wifi_scan` / `wifi_join`

```json
{"type":"wifi_scan"}
{"type":"wifi_join","ssid":"Example-5G","psk":"……"}
```

- `wifi_scan` 无参数；后端以 `wifi_scan_result` 应答（失败则 `log level=error` + 空 `networks`）。
- `wifi_join`：`ssid`（string，必填）、`psk`（string，必填；开放网络传空字符串 `""`）。
  结果通过 `log` + 后续流程体现；**`psk` 绝不进 `state.json`、`install.log` 或任何 `progress`/`log` 文案**。

### 3.5 `abort`

```json
{"type":"abort"}
```

- 无参数。后端**尽快停在最近的安全点**：不中断正在进行的单次块写入（防撕裂），但不再开始下一个破坏性操作；随后落盘 `state.json` 并以 `fatal{code:"ui.aborted"}` + 退出码 `3` 结束。
- `abort` 在 `ask` 阻塞期间同样生效（这是 `ask` 阻塞期唯一必须处理的两类消息之一）。

---

## 4. 错误码（`code`）规范

- 形如 `<domain>.<reason>`，全小写 `snake_case`，正则 `^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$`。
- `domain` 约定：`check` / `probe` / `gpt` / `esp` / `shngroot` / `firmware` / `payload` / `selfimage` / `boot`（步骤域）+ `state` / `block` / `wifi` / `ui` / `step`（基础设施域）。
- UI **只依据 `code` 做分支**（文案可变、`code` 不可变）。新增 `code` 不升 `proto`。
- `recoverable`（bool）：`true` = 允许 `retry`/`skip` 继续；`false` = 必须 `fatal` 并要求用户介入外部条件（换 boot.img、回 Android 清理空间等）。

基础设施域已占用的 `code`（由 `backend/` 直接产生）：

| `code` | 含义 | `recoverable` |
|---|---|---|
| `state.corrupt` | `state.json` 解析失败，已另存 `.corrupt` 并回退 | `true` |
| `state.unwritable` | 状态落盘失败（ESP 满/只读/掉盘） | `false` |
| `state.version_mismatch` | `state.json.version` 与当前后端不兼容 | `true` |
| `block.not_found` | 按 partname 解析块设备失败 | `false` |
| `block.ambiguous` | 同名 partname 命中多个块设备 | `false` |
| `wifi.scan_failed` | `wpa_cli scan` 失败或 supplicant 未就绪 | `true` |
| `wifi.join_failed` | 关联/认证失败 | `true` |
| `wifi.dhcp_failed` | `udhcpc` 未取得地址 | `true` |
| `step.missing` | `STEP_ORDER` 中的步骤没有注册实现 | `false` |
| `step.requires_unmet` | 前置步骤未 `done` | `false` |
| `step.max_attempts` | 重试次数耗尽 | `false` |
| `step.crashed` | 步骤抛出非 `StepError` 异常 | `true` |
| `ui.aborted` | 用户主动中止 | `false` |
| `ui.protocol_error` | UI 发来不可解析/违约消息 | `true` |

---

## 5. 步骤模型

### 5.1 `STEP_ORDER`

Python 侧唯一真相是 [`step_ids.py`](step_ids.py)：

```python
STEP_ORDER = ("check", "probe", "gpt", "esp", "shngroot", "firmware", "payload", "selfimage", "boot")
```

| id | 标题 | 破坏性 | 摘要 |
|---|---|---|---|
| `check` | 设备体检 | 否 | 机型/解锁/电量/GBL 探针，SHNGROOT/SHNGDATA 魔数与容量反算 |
| `probe` | 存储空间评估 | 否 | `f2fs-shrink probe`；不达标时引导回 Android 清理或选择清空 Android 数据 |
| `gpt` | 分区表改写 | **是（首个不可逆）** | 离线算表 → 写备份/主 GPT → 回读核对 → 建 `p16 unixnu` + `p17 unixnu_esp`（类型必须 `0700`） |
| `esp` | ESP 初始化 | 是 | `mkfs.fat` p17、原厂 GPT/boot 备份、`state.json` 从 `/tmp` 迁入 ESP |
| `shngroot` | 系统镜像写入 | 是 | Apple CDN 流式下载 → AEA 解密 → 按最终偏移直写 p16，6 个 SHA-256 pin 强校验 |
| `firmware` | 厂商固件提取 | 否（只读源） | persist/vendor/odm 只读挂载提取 7 个固件 → pin 门禁 → 暂存 ESP `work/` |
| `payload` | 载荷导入 | 是 | 导入用户自有 boot.img（`github`/`usb`/`skip`）→ Gate-D 校验 → 拆 payload 写 ESP → 生成 `unixnu.toml` |
| `selfimage` | 安装环境驻留 | 是 | installer 自校验后写入 ESP + 加"安装与更新"菜单项，此后免电脑 |
| `boot` | 收尾与重启 | 是 | 启动项读回核对 → `done{reboot_target:"macos"}` |

**第一次破坏性写入发生在 `gpt`**：在此之前后端完全无状态（`state.json` 只在 `/tmp`，掉电即净），这是与 onepluspad 一致的安全不变式。

### 5.2 断点续装（resume）语义

调度器 `run_pipeline()` 对 `STEP_ORDER` 线性执行，**每步 `run()` 前先 `verify(ctx)`**：

1. `verify()` 返回 `True` → 该步骤的产物已存在且自洽 → 直接标 `done`（`detail.verified=true`），**不执行 `run()`**；
2. `verify()` 返回 `False` → 执行 `run()`，成功则标 `done` 并把 `run()` 的返回 dict 存进 `detail`；
3. `run()` 抛 `StepError(recoverable=True)` → 标 `failed` 并发 `step_status`，由失败策略（UI 的 `retry`/`skip`/`abort`）决定下一步；
4. `run()` 抛 `StepError(recoverable=False)` 或非 `StepError` 异常达上限 → `fatal`。

已记录为 `done` 的步骤（`state.json` 读得到）默认**直接信任并跳过**（快路径，不再调 `verify()`）；
当 `state.json` 丢失或损坏时，所有步骤回到 `pending`，由 `verify()` 直接从介质上重新判定真相（慢路径）。
两条路径合起来即构成**掉电后重新 `fastboot boot installer.img` 自动续装**。
`installerd --revalidate` 可强制对 `done` 步骤也跑一遍 `verify()`（怀疑介质被外部改动时用）。

推论（所有步骤实现必须遵守）：

- `verify()` **只读**，不得有副作用，不得依赖 `state.json`（`state.json` 可能已损坏/丢失；`verify()` 必须直接校验介质上的真实产物）；
- `run()` 必须**幂等**：对同一输入重复执行结果一致，中途掉电后重跑不得使介质进入更坏状态；
- 引导相关产物（`unixnu.toml`、启动菜单）**最后写、写完读回核对**。

`--from-step NAME` 是调试旁路：跳过 `NAME` 之前的全部步骤**且不改写它们已记录的状态**，仅供开发使用，不走 UI。

---

## 6. 状态文件与 ESP 布局

`state.json` 的结构定义见 [`state.schema.json`](state.schema.json)。两段式存放：

| 阶段 | 路径 |
|---|---|
| `esp` 步骤完成前 | `/tmp/state.json`（tmpfs，掉电即净 —— 保证首个破坏性写入前完全无状态） |
| `esp` 步骤完成后 | ESP（p17）上的 `EFI/UniXNU/Installer/state.json` |

迁移由 `backend/state.py: StateStore.promote_to_esp()` 完成：ESP 路径原子写 → 读回逐字段核对 → 成功后才删除 `/tmp` 副本。
加载时按 `[ESP, /tmp]` 顺序取**第一个可解析且 `version` 匹配**的文件；损坏文件另存为 `<name>.corrupt` 并尝试 `<name>.bak`，全失败则以全新状态开始（并发 `log level=warn` + `fatal`/`log` 中带 `state.corrupt`）。

ESP 上 installer 相关布局（与既有 `/EFI/UniXNU/` 结构同居）：

```
/EFI/UniXNU/Payloads/        # 既有：kernel.macho 等 5 项载荷
/EFI/UniXNU/unixnu.toml      # 既有：启动配置
/EFI/UniXNU/Installer/state.json      # 安装状态机
/EFI/UniXNU/Installer/install.log     # 全量 log 落盘（含 debug）
/EFI/UniXNU/Installer/work/           # 7 个厂商固件暂存（供 OPDTouchControl 首启拷贝）
/EFI/UniXNU/Installer/backup/         # 原厂 GPT / boot 分区备份（只保留第一份）
```

---

## 7. 进程与退出码

后端入口 `backend/installerd.py`：

```
installerd.py [--state PATH] [--esp-state PATH] [--frontend stdio|script:FILE]
              [--simulate-dev DIR] [--from-step NAME] [--installer-version V]
              [--workdir DIR] [--iface NAME] [--max-attempts N]
              [--revalidate] [--no-wait-start] [--list-steps]
```

- `--state`：`esp` 之前的状态文件（默认 `/tmp/state.json`）。
- `--esp-state`：给出即视为 ESP 已就绪并直接以它为权威（续装/免电脑重装入口）。
- `--from-step`：调试旁路，见 §5.2。`--revalidate`：对 `done` 步骤也重跑 `verify()`。
- `--no-wait-start`：不等 UI 的 `start`，直接用已落盘配置续装（串口无 UI 调试）。
- `--list-steps`：只打印步骤顺序与实现注册情况（制表符分隔）后退出，**不产生任何协议输出**，供 CI 冒烟。

| 退出码 | 含义 |
|---|---|
| `0` | 发出了 `done` |
| `2` | 发出了 `fatal`（非用户中止） |
| `3` | 用户 `abort`（`fatal{code:"ui.aborted"}`） |
| `4` | 命令行/环境装配错误（未发出 `hello`，此时 stdout 上无协议数据） |

`--frontend script:FILE`：从 `FILE` 按行读取 UI→后端消息（同一套 NDJSON），输出仍走 stdout。
用于**无设备 CI 回归**：配合 `--simulate-dev DIR`（用 DIR 下的普通文件冒充块设备）可在 x86 容器里跑完整安装事务。

---

## 8. 一次完整会话示例（节选）

```jsonl
{"type":"hello","installer_version":"0.6.0-installer.1","proto":1}
{"type":"step_list","steps":[{"id":"check","status":"pending","title":"设备体检"}, ...]}
{"type":"ask","id":"ask-1","kind":"choice","options":[{"label":"328 GiB（推荐）","value":"328"}],"prompt":"选择 macOS 数据盘容量"}
{"type":"answer","id":"ask-1","value":"328"}
{"type":"start","config":{"data_gib":328,"payload_source":"github"}}
{"type":"step_status","status":"running","step":"check"}
{"type":"progress","bytesDone":0,"bytesTotal":0,"fraction":0.4,"message":"读取 GBL 变量…","stage":"probe","step":"check"}
{"type":"step_status","status":"done","step":"check"}
{"type":"step_status","status":"running","step":"gpt"}
{"type":"ask","id":"ask-2","kind":"confirm","meta":{"confirm_hold_ms":2000,"danger":true},"prompt":"即将改写分区表，此操作不可逆。长按 2 秒确认。"}
{"type":"answer","id":"ask-2","value":true}
...
{"type":"done","reboot_target":"macos"}
```

---

## 9. 变更纪律

1. 改协议 = 改本目录四个文件（`PROTOCOL.md` / `messages.schema.json` / `state.schema.json` / `step_ids.py`）**同一个 PR 内**同步。
2. 删除/改语义 → `proto` +1 + 升 `state.schema.json` 的 `version`；纯新增可选字段 → 不升版本。
3. 任何实现（后端、LVGL UI、CI 冒烟脚本）**不得**自行扩展消息；`messages.schema.json` 的 `additionalProperties:false` 是刻意的，用来在 CI 里卡住拼写漂移。
4. 协议相关改动必须附带 `tests/test_installer_state.py`（及后续协议测试）的 Fail-before-Fix 回归用例。
