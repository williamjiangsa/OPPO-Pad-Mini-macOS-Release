# SEC-01 · Apple 生态专项测试矩阵（模板）

> **用途**：阶段 1 / 线 3（`PHASE2-PLAN.md` SEC-01）真机执行清单；**建立**部分由工人 A 完成，**执行**需业主在 OPD2515 实机配合。  
> **纪律**：仅允许判定 **PASS / FAIL / BLOCKED**；**禁止**在无真机证据时填 PASS（对齐 `PHASE2-PLAN.md` 认知边界 §2）。  
> **建议**：专用**测试用 Apple ID**、专用测试文件（命名含 `opd2515-sec01-` + 日期），避免个人 iCloud 照片/钥匙串与生产数据混淆。

## 总览

| # | 测试项 | 当前状态 | 执行人 | 执行日期 | 结果 | 证据归档路径 |
|---|--------|----------|--------|----------|------|----------------|
| 1 | Apple ID（登录 / 2FA / 重启保持） | **待执行** | | | | |
| 2 | iCloud Drive | **待执行** | | | | |
| 3 | iCloud Photos | **待执行** | | | | |
| 4 | App Store | **待执行** | | | | |
| 5 | iMessage | **待执行** | | | | |
| 6 | FaceTime | **待执行** | | | | |
| 7 | 钥匙串（Keychain） | **待执行** | | | | |
| 8 | 高级数据保护（ADP，仅调研定位） | **待执行** | | | | |
| 9 | AirDrop | **待执行** | | | | |
| 10 | Handoff / 连续性 | **待执行** | | | | |
| 11 | Instant Hotspot（个人热点） | **待执行** | | | | |
| 12 | FileVault（仅评估定位） | **待执行** | | | | |

**结果列**：填 `PASS` / `FAIL` / `BLOCKED` 之一；`BLOCKED` 须写明阻塞原因（环境、账号、已知硬件限制等）。

---

## 1. Apple ID（登录 / 2FA / 重启保持）

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 专用测试 Apple ID（已开启 2FA）；平板已进桌面、Wi‑Fi 可用；**勿**与生产 Apple ID 混用；记录 `sysctl -n kern.opd2515.build_info`、ColorOS 版本与 A/B 槽位 |
| **操作步骤** | 1. 系统设置 → Apple ID → 使用测试账号登录，完成 2FA。2. 确认「媒体与购买项目」等子项可打开且无反复掉线。3. **软重启**一次（非刷机）。4. 解锁后确认仍保持登录，无需重新输入密码/2FA（或记录实际要求）。5. （可选）对比 `mobileactivationd` 策略：若曾跑 T3 步骤 1，记录是否执行过 `disable-mobileactivationd.sh` |
| **证据采集** | `log show --last 30m --predicate 'process == "accountsd" OR process == "akd" OR process == "loginwindow"' --style compact`（脱敏后归档）；`defaults read MobileMeAccounts 2>/dev/null \| head -40`；`scutil --nwi`；重启前后各一张 **系统设置 → Apple ID** 全屏截图（`scripts/pad_ui.py` `fb snap` 或手动）；`python3 scripts/collect_logs.py` 导出片段（若可用） |
| **判定标准** | **PASS**：登录成功、2FA 完成、重启后同账号仍显示已登录且无反复认证循环。**FAIL**：无法登录、2FA 无法完成、重启后强制重新登录或账户服务崩溃。**BLOCKED**：无测试 Apple ID、网络不可达、或业主禁止联网登录 |
| **已知关联问题** | **V3** `mobileactivationd` 停用副作用（`PHASE2-PLAN.md` 1A）；**OPPO #100** / **UniXNU #428** `pipe2` 影响部分 CLI/自动化（非 UI 登录主路径，但影响 `collect_logs`/Python 工具） |

---

## 2. iCloud Drive

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 测试项 1 已 **PASS** 或同会话已登录 Apple ID；iCloud Drive 开关打开；准备 ≥50 MB 测试文件 `opd2515-sec01-drive-<date>.bin` |
| **操作步骤** | 1. 系统设置 → Apple ID → iCloud → 打开 iCloud 云盘。2. 在「访达」桌面拖入测试文件，等待同步图标完成。3. 在 **另一台已登录同账号的 Apple 设备**（或 iCloud.com）确认文件出现。4. 反向：在外部创建 `opd2515-sec01-pull-<date>.txt`，等待平板拉取。5. **断网 2 分钟**再恢复，观察队列是否自愈 |
| **证据采集** | `brctl log --wait --shorten` 观察 60s（若命令存在）；`ls -la ~/Library/Mobile\ Documents/com~apple~CloudDocs/`；`log show --last 20m --predicate 'subsystem == "com.apple.bird" OR process == "bird"' --style compact`；同步前后访达窗口截图；记录文件 SHA-256：`shasum -a 256 <testfile>` |
| **判定标准** | **PASS**：双向同步在合理时间内完成，断网恢复后无永久卡在「正在上传」。**FAIL**：单向不同步、checksum 不一致、或进程持续报错。**BLOCKED**：无第二验证端、iCloud 账号未开通 Drive、或磁盘空间不足 |
| **已知关联问题** | **T2/V1** LinkQuality：`scutil --nwi` 中 Link Quality 应为 Good/Excellent（非 Off），否则 apsd/CloudKit 可能异常（`FEATURE-GAP-MATRIX.md` T2） |

---

## 3. iCloud Photos

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | Apple ID 已登录；iCloud 照片已开启；测试相册仅含 **2–3 张** 小图（勿用私人库）；足够存储空间 |
| **操作步骤** | 1. 照片 App → 设置 → 打开 iCloud 照片。2. 导入测试图片，等待「已上传到 iCloud」状态。3. 在 iPhone/ Mac 照片库确认出现。4. 在平板上删除本地副本（保留 iCloud）后再「下载原片」验证 |
| **证据采集** | `log show --last 30m --predicate 'process CONTAINS "photo" OR subsystem CONTAINS "cloudphotod"' --style compact`；`photos/cloudsync` 相关进程 `launchctl print gui/$(id -u)/com.apple.cloudphotosd 2>/dev/null`；照片 App 图库截图（含 iCloud 状态文案） |
| **判定标准** | **PASS**：上传、跨设备可见、删除后仍可重新下载原片。**FAIL**：永久「正在上传到 iCloud」、缩略图全灰、或大量 `cloudphotod` 错误。**BLOCKED**：账号未开 iCloud 照片、或业主拒绝上传测试图 |
| **已知关联问题** | 同 **#2** LinkQuality/apsd；大文件/弱网场景未在本矩阵强制 |

---

## 4. App Store

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | Apple ID 已登录；App Store 可打开；测试用免费 App（建议 Apple 第一方小工具，如已上架的轻量应用） |
| **操作步骤** | 1. 打开 App Store，搜索并安装测试 App。2. 启动一次确认可运行。3. App Store → 账户 → 检查更新（对刚装 App 或系统组件）。4. 若执行过 **T3** `cryptexd` / `mobileactivationd` 变更，在本项重复「获取」操作并观察是否悬停 |
| **证据采集** | `log show --last 20m --predicate 'process == "appstored" OR process == "storedownloadd"' --style compact`；`launchctl print system/com.apple.mobileactivationd 2>&1 \| head -30`（若未禁用）；安装完成截图；`defaults read com.apple.appstore 2>/dev/null` |
| **判定标准** | **PASS**：安装与首次启动成功，更新检查无无限转圈。**FAIL**：无法下载、签名校验失败、或 App Store UI 永久加载。**BLOCKED**：未登录、地区限制、或业主禁止安装 |
| **已知关联问题** | **PHASE2-PLAN V3**：`mobileactivationd` 停用与 App Store 副作用审计；**OPPO #100** / **#428** 影响部分脚本环境 |

---

## 5. iMessage

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 测试 Apple ID；**另一台 Apple 设备**（建议 iPhone）登录 **同一账号或已配对号码**；平板 Wi‑Fi + 建议同时验证蜂窝型号是否适用（OPD2515 无蜂窝则仅 Wi‑Fi） |
| **操作步骤** | 1. 信息 App → 设置 → 打开 iMessage，等待激活完成。2. 从平板向 iPhone 发送测试消息 `opd2515-sec01-imsg-<timestamp>`。3. iPhone 回复，平板收信。4. 重启平板后重复收发各一条 |
| **证据采集** | `log show --last 30m --predicate 'process CONTAINS "imagent" OR process == "identityservicesd"' --style compact`；信息 App 设置页截图（显示「iMessage：已开启」及地址）；`defaults read com.apple.madrid 2>/dev/null` |
| **判定标准** | **PASS**：双向实时送达，重启后 iMessage 仍激活。**FAIL**：无法激活、仅 SMS、或消息永久「尚未送达」。**BLOCKED**：无对端设备、无可用电话号码/Apple ID 邮箱、或运营商 SMS 网关不可用 |
| **已知关联问题** | **identityservicesd** / **NECP** 与 Wi‑Fi 栈相关；**#80** AWDL 不稳可能影响与 iPhone 同生态发现（非 iMessage 主路径，但密集 Apple 环境需记录） |

---

## 6. FaceTime

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 同 iMessage；摄像头/麦克风可用；对端 iPhone/Mac 可接听 FaceTime |
| **操作步骤** | 1. FaceTime → 设置 → 打开 FaceTime。2. 发起 **音频**通话 30s（先不测视频以降复杂度，可选第二步测视频）。3. 对端呼叫平板，接听 30s。4. 挂断后检查无媒体服务僵死 |
| **证据采集** | `log show --last 20m --predicate 'process CONTAINS "avconference" OR process CONTAINS "callservicesd"' --style compact`；FaceTime 设置截图；通话中 `fb snap`（勿录入对端隐私） |
| **判定标准** | **PASS**：双向音频接通、无明显单通、挂断后 App 可再次呼叫。**FAIL**：无法注册 FaceTime、呼叫永远连接中、或 ADSP 音频路径崩溃。**BLOCKED**：无对端、无麦克风权限、或业主拒接测试通话 |
| **已知关联问题** | **OPPO #103** 息屏后 ADSP/外放卡死（若测试前曾息屏，先记录音频状态）；蜂窝/FaceTime 链接非本机必测 |

---

## 7. 钥匙串（Keychain）

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 本地用户密码已知；**勿**在生产钥匙串保存真实银行密码；使用 Safari 保存一条测试站密码或「密码」App 手动条目 `opd2515-sec01-kc` |
| **操作步骤** | 1. Safari 访问 https://example.com ，创建并保存测试密码（或使用钥匙串访问 → 新建密码条目）。2. 锁屏再解锁，Safari 自动填充或钥匙串访问可查看条目。3. 尝试 **修改本地登录密码**（系统设置 → 用户与群组）→ 若失败，**停止**并归档日志（与 #97 复现路径相关，勿循环重试） |
| **证据采集** | `security dump-keychain -d login.keychain 2>/dev/null \| head -5`（仅确认可读，**勿**将 dump 提交 Git）；`log show --last 15m --predicate 'process == "securityd" OR process == "AppleKeyStore"' --style compact`；改密失败时 `log show --predicate 'eventMessage CONTAINS "e00002c7" OR eventMessage CONTAINS "AKS"' --last 10m`；截图：钥匙串访问列表（条目名打码） |
| **判定标准** | **PASS**：测试条目可创建、锁屏后仍可读取/填充，且**未**触发改密失败。**FAIL**：钥匙串无法解锁、保存即丢失、或改密路径稳定失败。**BLOCKED**：无法登录桌面、或业主禁止改密测试 |
| **已知关联问题** | **OPPO #97** SEP 凭据 / `0xe00002c7`；**UniXNU #413** P-256 Secure Enclave（影响需要 SE 的密钥，与 Codex/远程授权同源） |

---

## 8. 高级数据保护（ADP，仅调研定位）

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | Apple ID 已登录；阅读 Apple ADP 文档；**本项不要求打开 ADP**（可能不可逆） |
| **操作步骤** | 1. 系统设置 → Apple ID → 确认是否存在「高级数据保护」入口。2. 记录灰显/可用状态及说明文案。3. 阅读 Requirements：是否要求硬件密钥/恢复联系人。4. **不要**在生产账号开启 ADP；若入口可点，仅记录 UI，由业主决定是否继续 |
| **证据采集** | 设置页完整截图（含不可用原因）；`sysctl hw.optional.arm64 2>/dev/null`；`ioreg -l \| grep -i secure 2>/dev/null \| head -5`；`sw_vers`；备注 `board/opd2515/board.toml` 关于无 Apple SEP 的陈述 |
| **判定标准** | **PASS**（调研）：已记录 ADP 入口状态、限制文案与硬件声明，且**未**伪造「已开启 ADP」。**FAIL**：UI 谎称已保护但无文档化依据。**BLOCKED**：无 Apple ID |
| **已知关联问题** | **UniXNU #413** / **#97**：无真硬件 SEP 时 ADP/SE 类能力应为 **软件边界或未提供**，禁止宣称等价于 T2/Apple Silicon Mac（`PHASE2-PLAN.md` SEC 线） |

---

## 9. AirDrop

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 平板与 **iPhone 或 Mac** 登录同一 Apple ID 或互为联系人；双方 Wi‑Fi/蓝牙打开；建议先跑只读诊断 |
| **操作步骤** | 1. 控制 центр → AirDrop → 所有人（10 分钟）或仅联系人。2. iPhone → 分享 1 张测试图到平板，平板接受。3. 平板 → 分享 `opd2515-sec01-airdrop.txt` 到 iPhone。4. （可选）高密度 Apple 环境重复 3 次，记录失败率 |
| **证据采集** | `python3 scripts/diag_airdrop.py` 输出归档；`defaults read com.apple.sharingd DiscoverableMode`；`log show --last 15m --predicate 'process == "sharingd" OR process == "rapportd" OR process == "wifip2pd"' --style compact`；接受后访达「下载」或文件 App 截图 |
| **判定标准** | **PASS**：双向各至少 1 次在 2 分钟内完成传递。**FAIL**：发现列表永空、传输 0% 卡住、或接受后 0 字节文件。**BLOCKED**：无对端设备、或业主禁止改 DiscoverableMode |
| **已知关联问题** | **OPPO #80** 高密度 AWDL/弱信号；CHANGELOG #25 修复历史（回归需实测）；**T2** LinkQuality |

---

## 10. Handoff / 连续性

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 平板 + iPhone/Mac 同 Apple ID；蓝牙 + Wi‑Fi；Handoff 在双方均已开启 |
| **操作步骤** | 1. 系统设置 → 通用 → AirPlay 与接力 → 打开「接力」。2. 在 iPhone Safari 打开 `https://example.com/opd2515-handoff`，稍候看平板 Dock 是否出现 Handoff 图标。3. 点击图标，Safari 应在平板打开同 URL。4. 反向：平板 → iPhone（若支持） |
| **证据采集** | `defaults read com.apple.universalclipboard 2>/dev/null`；`log show --last 15m --predicate 'process == "rapportd" OR process CONTAINS "continuity"' --style compact`；Dock Handoff 图标截图 |
| **判定标准** | **PASS**：至少一个方向 60s 内出现并可打开。**FAIL**：从未出现图标或打开空白页。**BLOCKED**：无对端、或 BLE 被关闭 |
| **已知关联问题** | **#80** / **rapportd**；与 **#9** 共享 sharingd/蓝牙栈 |

---

## 11. Instant Hotspot（个人热点）

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | iPhone 开启个人热点（同 Apple ID）；平板 Wi‑Fi 打开；记录问题 #107 场景：菜单栏可见但设置不可见 |
| **操作步骤** | 1. 菜单栏 Wi‑Fi → 查看「个人热点」列表是否出现 iPhone。2. 系统设置 → Wi‑Fi → 查看是否出现「个人热点」分组。3. 从菜单栏连接热点，测速或 `ping -c 3 1.1.1.1`。4. iPhone 关闭再打开热点，重复 2–3 三次 |
| **证据采集** | 菜单栏与系统设置 **对比截图**（同一时刻）；`log show --last 20m --predicate 'process == "sharingd" OR process CONTAINS "hotspot" OR process == "wifid"' --style compact`；`scutil --nc list`；连接后 `ifconfig en0 \| head -15` |
| **判定标准** | **PASS**：设置与菜单栏均一致可见，且可连接上网。**FAIL**：仅一处可见、无法连接、或 #107 间歇复现。**BLOCKED**：无 iPhone 热点、或非同一 Apple ID |
| **已知关联问题** | **OPPO #107** `SDHotspotAgent`/设置页分组缺失；**PR #95**（未合并）热点扫描与 WPA3-SAE |

---

## 12. FileVault（仅评估定位）

| 字段 | 内容 |
|------|------|
| **当前状态** | 待执行 |
| **前置条件** | 了解 OPD2515 使用 APFS + `SHNGDATA` 布局；**禁止**在未备份且未经业主书面批准时启用加密格式化 |
| **操作步骤** | 1. 系统设置 → 隐私与安全性 → FileVault：记录状态（关/开/不可用）。2. `diskutil apfs list` 查看是否已有加密卷。3. 阅读说明：若按钮可点，**不要**在本矩阵流程中点击「打开 FileVault」。4. 记录是否依赖 Secure Token / SEP（与 #97 关联） |
| **证据采集** | `fdesetup status 2>&1`；`diskutil apfs list`；设置页截图；`pmset -g sysobjects 2>/dev/null`（可选）；构建信息 `sysctl -n kern.opd2515.build_info` |
| **判定标准** | **PASS**（评估）：状态、限制与风险已记录，**未**擅自开启全盘加密。**FAIL**：UI 显示已加密但 `fdesetup` 矛盾且无解释。**BLOCKED**： — |
| **已知关联问题** | **OPPO #97** Secure Token / SEP 凭据；**UniXNU #413**；`AGENTS.md` 改盘须用户二次确认——本项 **不执行** 破坏性写入 |

---

## 执行归档约定

1. 每项完成后在总览表填写结果，并将证据存入 **单次运行目录**：`capture/sec01-<date>-<item>/`（不进 Git；可用 `python3 scripts/report_issue.py --bundle` 脱敏 zip）。  
2. 若多项 FAIL 且同源，在总览备注链式根因（例如 LinkQuality Off → #2/#4 共因）。  
3. 阶段 2 SEC-02/03/04 可引用本矩阵条目 ID，无需重复造表。

## 变更记录

| 日期 | 说明 |
|------|------|
| 2026-12-24 | 工人 A：SEC-01「建立」— 12 项模板，总览状态均为 **待执行** |