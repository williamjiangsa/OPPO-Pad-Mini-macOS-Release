# OPPO Pad Mini (OPD2515) macOS — Phase 2 开发方案

> 定位：从「能够运行 macOS」推进到「能够稳定替代 MacBook 和 iPad 的日常设备」。
> 基线：本地 main（文件树与已验证提交 `3bf3e4c` 逐字节一致，领先 origin/main 145 提交，未推送）。
> 输入来源：Phase 1 合并报告 + 剩余工作盘点（指挥官）、业主 2026-12-24 审查意见（含社区情报）。
> 编制日期：2026-12-24

---

## 第零部分：Phase 1 完成状态确认（执行边界）

| 已完成（主机级门禁全绿） | 状态说明 |
|---|---|
| T0.1/T0.2 文档与版本号对齐 | 完成 |
| T1 Wi-Fi 服务循环退避 | 代码+单测完成，**真机 E3 未做** |
| T2 Wi-Fi 链路质量上报 | 代码+单测完成，**真机先决验证未做** |
| T3 步骤 1 cryptexd 解禁 | 完成，**模拟器全链路未验证，mobileactivationd 停用副作用未审计** |
| T4 低电量模式 + 三档 UI | 完成，**真机未验证** |
| T5 频率驻留直方图 | 完成（telemetry ABI v2） |
| T6 调频器空闲退避 | 完成，**默认 OFF，真机验稳前不转正** |
| T7.1/T7.2 GPU 可观测性与配额 | 完成（配额默认 0=不限制） |
| T8.1 pins/apple.lock.toml 版本锁 | 完成（text_fixups 重定位器未做） |

**三条认知边界（来自业主审查，全体工人必须遵守）：**
1. 增加诊断能力 ≠ 修复问题；解除服务启动限制 ≠ 功能可用。
2. 没有真机证据的功能不得标记为「完整实现」（对应 AGENTS.md E0–E3 门禁）。
3. 不得通过伪造硬件安全能力、关闭签名验证、绕过 CI 来宣称兼容或修复。

---

## 第一部分：阶段 0 —— 基线固定与审计（必须最先完成，约 1–2 天）

> 目标：让后续所有工作有一个可复现、可回滚、来源清晰的起点。全部任务无需真机。

| # | 任务 | 执行内容 | 验收 | 建议工人 |
|---|---|---|---|---|
| S0-1 | 基线封存 | 为当前 main 打标签（如 `phase1-baseline`）；记录全部上游仓库/依赖 commit（UniXNU、DarwinBoot、RamBlock、ArmSmmu4K、XnuPrelink、AdrenoMetal、gbl_root_canoe 七个 Fork + 固件版本 16.0.8.310(CN01)）到 pins/ 或独立 BASELINE.md | 标签存在；依赖清单完整且可复查 | E |
| S0-2 | 145 提交审计 | 逐一分类本地领先 origin/main 的 145 个提交：上游同步 / 社区 PR 移植 / 原创修改，输出三列清单；识别与上游已合并 PR 重复的部分 | 分类清单，无「来源不明」项 | A |
| S0-3 | 社区情报核实 | 核实业主引用的全部 issue/PR 当前状态与内容：OPPO #85/#97/#100/#103/#105/#99/#80/#107/#72、PR #57/#67/#75/#77/#81/#89/#92/#95/#101/#106、UniXNU #413/#428、一加 v0.13.0–v0.14.1 变更。逐条记录：真实存在性、最新状态、与本地代码的关系（已含/部分含/未含/冲突） | 情报核实表（本方案引用的每个编号都有结论） | A |
| S0-4 | 敏感信息审查 | 审查未入库的 docs/orchestration/*.md 与 docs/porting/*，确认无账号、路径、密钥等敏感信息后入库提交 | 文档入库或标记不入库原因 | E |
| S0-5 | FEATURE-GAP-MATRIX 升级 | 把矩阵状态列细化为五档：已实现 / 主机测试通过 / 部分真机验证 / 完整真机验证 / 未实现；按 Phase 1 结果逐项更新 | 更新后的矩阵（**工人 A 2026-12-24 已完成**，见 `FEATURE-GAP-MATRIX.md` 五档表 + Phase 1 附表） | A ✅ |
| S0-6 | 可复现构建复核 | 重跑完整门禁（hygiene + preflight 全量 + verify-pins）+ 尝试一次完整 unixnu/installer 构建（如构建环境可用），确认基线可复现 | 门禁全绿记录；构建产物哈希 | C |
| S0-7 | 小债清偿 | ① daily_workload.py 补解析 T7.2 的 refus 拒绝计数；② 实机前先静态核对 disable-mobileactivationd.sh 的 grep 模式与 launchctl 输出格式文档 | 门禁绿 | E |

**阶段 0 完成标准**：有标签、有依赖清单、有提交分类、矩阵五档化、门禁全绿。未完成不得进入阶段 2 的改码任务。

---

## 第二部分：阶段 1 —— 真机验证批（需要业主配合，约一个下午 + 一个过夜）

> 目标：为 Phase 1 成果盖章，并产出阶段 2 所需的决策数据。全部为只读/可逆操作；涉及刷机、分区、升级的项需业主先确认备份与恢复路径并明确授权。
> Apple ID 相关测试建议先用独立测试账户与测试文件。

### 1A. Phase 1 成果验收（决定转正/转向）

| # | 测试 | 方法 | 决策影响 |
|---|---|---|---|
| V1 | T2 链路质量 | `scutil --nwi`/`ioreg` 看 LinkQuality 非 off；apsd 连接；iCloud 登录/APNs 推送 | 失败→回查 T2 实现 |
| V2 | T1 Wi-Fi 退避 | 关 Wi-Fi 前后 `daily_workload.py` 对比内核线程 idle wakeups；Wi-Fi 开关 ≥10 次、扫描/连接/AWDL/AirDrop 回归 | 失败→串口 `s6 wifi pace off` 回滚并回查 |
| V3 | T3 cryptexd | `launchctl print system/com.apple.security.cryptexd`（exit code ≠78、runs 停增）；`xcrun simctl list runtimes`；同时回归 Apple ID/App Store（mobileactivationd 停用副作用审计） | **失败→T3 终止，模拟器路线转 T8 单容器布局，不再投入 deny-exec** |
| V4 | T4/T5 低电量模式 | 控制中心切换低电量，`opd2515_thermal_get_profile()` 同步；8 线程满载对比最热核心温度/整机 mW，用 T5 驻留直方图证明 CPU 驻留在上限以下 | 失败→回查 opd-lpmd 链路 |
| V5 | T6 调频退避验稳 | 串口 `freq idle on`，桌面空闲/视频/游戏三场景各 30 分钟，`tcap`/温度/卡顿回归 | 稳定→下一版默认开启；不稳→保持 OFF |
| V6 | T7 #85 取证 | 用现成 `icemem=`/`icerender=` boot-arg 复现 Issue #85，记录每客户端 own/imp/views/largest 与 Top 进程 | **产出 GPU-01 根因分析的 E2 证据，阶段 2 GPU 线的输入** |
| V7 | T11 系统服务 | `mdutil -s /` + Spotlight 搜索；SMB/NFS 挂载；`opendirectoryd` 健康检查 | 通过→README 三个 🟡 改 ✅，T11 关闭；失败→进阶段 3 代码任务 |

### 1B. 业主 19 项真机验收清单（建立长期回归基线）

**启动与数据安全**：冷启动/重启 ×20；Android↔macOS 切换；用户数据卷不受影响确认；升级失败回滚验证（此项需授权）。
**苹果生态**：Apple ID 登录+重启保持；iCloud Drive 双向同步+大文件+断网恢复；App Store 下载/更新；iCloud 照片同步；与 iPhone 双向 AirDrop。
**稳定性与续航**：连续办公 8 小时；多应用并行 GPU 内存压力（结合 V6）；熄屏待机 8 小时（记录 mW 基线，当前已知 1291–1550 mW）；连续睡眠唤醒；低电量模式前后功耗对比。
**生产力**：Codex CLI 实际开发任务；ChatGPT 远程 Codex 授权（预期失败→SEP 问题证据，见 SEC 线）；Python/Node.js/Homebrew 编译；Xcode 编译测试项目；USB-C 扩展坞+外接屏。

> 每项记录 PASS/FAIL/BLOCKED + 真实证据（截图/日志/数值），禁止主观评分（AGENTS.md L-07 风格约束）。结果回填 FEATURE-GAP-MATRIX 五档状态。

---

## 第三部分：阶段 2 —— P0 核心攻坚（五条并行线）

### 线 1：GPU 内存管理根治（最高优先级，Issue #85）

> 前置：V6 取证完成。落点：`GuangYiDing/AdrenoMetal` 的 `opd2515` 分支（AGENTS.md:43-46 禁止在本仓重建其补丁）。Phase 1 的 T7.1 可观测性是本线的诊断基础。
> 验收总目标：Safari/微信/Office/VS Code 并发稳定；反复开关应用后 wired 内存不再线性增长；**不得用强制限额掩盖问题，不得释放 GPU 在用资源**。

| # | 任务 | 执行内容 | 关键参考 | 工人 |
|---|---|---|---|---|
| GPU-01 | 根因分析 | 用 V6 证据（315–334 MiB/客户端、1.53–1.54 MiB/BO 固定尺寸指纹）在 AdrenoMetal 中定位 Metal 初始化阶段的批量分配点；头号嫌疑：4 槽并发 MTLCodeGen 与着色器缓存（CHANGELOG:120）；同查 UniXNU 内 turnip-darwin-kmd / runtime-capabilities 补丁 | FEATURE-GAP-MATRIX T7.3 | B |
| GPU-02 | 延迟分配 | 对不执行实际 GPU 运算的客户端推迟非必要池/环/staging 分配 | 根因报告 | B |
| GPU-03 | 退出回收 | 应用退出后缓存 BO 正确归还内核（T7.1 的 leak/own 计数做验收标尺） | — | B/C |
| GPU-04 | 空闲老化 | 每进程缓存 BO >2000ms 无人认领归还；只在「有缓存或待 fence」时武装的一次性 timer（leeway=age/2，上限 1s） | 一加 0031 补丁方案 | C |
| GPU-05 | 内存压力响应 | 跨进程 `gpu-reclaim` notify 广播（每进程 ≤1 次/50ms）+ 4/8/16/32/64ms 重试阶梯 + 按角色预算（render server 6 全屏 surface+16MiB；其余 16+8MiB）+ 小 BO 独立预算与顶部 VA 分配 | 一加三层方案；**注意**：macOS memory pressure 对 wired 显存不触发，不能依赖 | B/C |
| GPU-06 | 故障恢复（原 T9） | 先移植故障注入口（fault_test/fault_hold sysctl）与 hang-recovery 测试（829 行），再实现 11 步恢复：SMMU fault 只罚肇事连接、hang 类全局恢复+无辜 job 重放、WindowServer 优先保活；看门狗 250/500ms 照 Linux | 一加 A830Recovery.h（393 行+2000 行测试）；需一加仓库在工人机器可见（阶段 0 S0-3 确认获取方式） | D |
| GPU-07 | 图形兼容性 | 微信输入法闪烁、文字缺失等渲染问题：先建最小复现用例，再定位转译层 | 社区反馈 | C |

**三个已知的坑（一加踩过，直接跳过）**：不为 tiler 写硬性 GMEM 偏好；不指望 memory pressure 通知；空闲 extent 表 ≥1000。

**工程纪律**：改动合入 AdrenoMetal fork 后同步 `scripts/setup_build.sh` 的 `UNIXNU_COMMIT`；跨仓提交分别成 PR、注明依赖与许可证。

### 线 2：真正的深度睡眠与续航

> 与 Phase 1 的「减少唤醒次数」是两个层次：这里做整 SoC 休眠。受 Hot-Toggle First 硬约束：全部特性首轮默认 OFF、串口热开关验稳后再转正；严禁违反 HARDWARE_REFERENCE 三红线（SCMI RX 禁写、DDR 低带宽禁投、UFS 数据完整性）。

| # | 任务 | 执行内容 | 工人 |
|---|---|---|---|
| PWR-01 | 社区 PR 审计（先做） | 逐行审查社区 PR #81（s2idle/CPU 挂起/UFS 休眠/网络唤醒，草稿）、#89（UFS Auto-Hibern8 +628mW 实测、显示时钟门控）、#57（OLED 空闲低功耗）、Issue #72，与本地 T1/T6 改动做差异分析；输出「可直接吸收 / 需改造 / 冲突 / 不可用」四档结论。**先审后写，不重复开发** | A（调查）+D（技术判断） |
| PWR-02 | UFS Auto-Hibern8 | 基于 PR #89 结论实现/移植（150ms 参考一加），串口热开关，E3 单变量 A/B | D |
| PWR-03 | CPU 集群深睡 | 现有 PSCI CL5/SS3 代码从「默认 WFI、自动仅到 C4」推进到集群级断电；配合 T5 驻留直方图验证 | D |
| PWR-04 | DDR 低功耗态 + 显示/GPU 电源门控 | 注意 DDR 带宽红线（≥9.6 GB/s 下限保 UFS 完整性）；GPU IFPC 默认 OFF | D |
| PWR-05 | 外设休眠 | Wi-Fi/BT/音频模块睡眠与唤醒恢复；**结合社区 #103（息屏后外放无声需重启）一并解决音频恢复** | D/C |
| PWR-06 | 唤醒通路 | 磁吸保护盖开合唤醒、定时唤醒、睡眠期间网络保活（dark wake 级别调研） | D |
| PWR-07 | 验收体系 | 建立 A/B 消融脚本（注意 L-19：先确认无活跃 Speaker 音频断言） | E（脚本）|

**验收指标（目标值，非现状）**：联网熄屏 <1W；深睡 8 小时耗电 3–5%；睡眠唤醒 ×100 无异常重启；唤醒后 Wi-Fi 自动重连、音频正常、iCloud 恢复同步。

### 线 3：Apple ID、iCloud 与账户安全（SEC）

| # | 任务 | 执行内容 | 工人 |
|---|---|---|---|
| SEC-01 | 生态专项测试矩阵 | 建立并执行：Apple ID（登录/2FA/重启保持）、iCloud Drive/Photos、App Store、iMessage、FaceTime、钥匙串、高级数据保护（调研）、AirDrop、Handoff、Instant Hotspot、FileVault（评估）共 12 项，逐项 PASS/FAIL/BLOCKED+证据 | A（脚本与记录）|
| SEC-02 | SEP/P-256 根因 | 分析 AppleKeyStore/SecureToken/ACM 路径，确认「能力是否被错误上报」；评估 QSEE/TrustZone 与苹果接口兼容面。**备注**：UniXNU **#413 经查不存在**（`issues/413` HTTP 404，见 `COMMUNITY-INTEL.md`），立项依据改为本仓 **#97** / **#114**，见 [SEC-SEP-ANALYSIS.md](./SEC-SEP-ANALYSIS.md) | B |
| SEC-03 | 本地密码修改（OPPO #97） | 复现→定位（大概率与 SEC-02 同根：SecureToken 依赖 SEP）→修复或给出依赖结论 | B |
| SEC-04 | 安全边界文档 | 输出《本设备账户安全边界》：哪些有真实硬件保护、哪些是软件模拟、哪些不可用；**红线：不伪造安全能力** | B |

> 业主已知晓：安全问题解决前，不在本设备存放敏感文件、主密码库或唯一数据副本。

### 线 4：开发环境兼容（DEV，Codex 生产力）

| # | 任务 | 执行内容 | 工人 |
|---|---|---|---|
| DEV-01 | pipe2 ABI 修复（P0，Phase 1 漏项） | 核实 OPPO #100 / UniXNU #428 的社区修复（报告称已过双 Python 版本+标志位+500 次 fd 泄漏测试）：确认本地分支是否已含→未含则审核移植（落点大概率在 UniXNU，按跨仓规则走 fork 分支）；本仓补 Fail-before-Fix 回归用例 | C |
| DEV-02 | P0 工具链验收 | Python（pip/venv/subprocess，依赖 DEV-01）、Homebrew、Git、SSH、Codex CLI、ChatGPT/Codex App（远程授权依赖 SEC-02） | C |
| DEV-03 | P1 工具链 | Node.js(npm/pnpm)、VS Code（扩展/终端/Remote-SSH）、Xcode Swift 编译、PHP/Laravel/Composer | C |
| DEV-04 | iOS Simulator 全链路 | 依赖 V3 结论：runtime 下载→注册→启动→**编译并运行一个测试 App**（唯一算「实现」的标准）；若 V3 失败此项挂起至 T8 | C |
| DEV-05 | CoreML/Vision（P2）| CPU/GPU 路径兼容性调研（跨仓，随 GPU 线） | B |
| DEV-06 | Docker/虚拟化（P3）| 仅调研可行性，不预设支持 | A |

### 线 5：阶段 2 内的机动保障

- E 工人常驻：诊断工具、回归测试矩阵自动化、精确小补丁、把各线的验收脚本固化进 preflight/daily_workload。
- 每条线产出必须附：根因、修改内容、测试结果、残留风险、回滚方案（业主纪律第 8 条）。

---

## 第四部分：阶段 3 —— P1 生产力与正式版迁移

> 进入条件：阶段 2 的 P0 线出阶段性报告后，由业主决定是否启动（尤其 T8 涉及重装风险）。

### 3A. macOS 27.3 正式版 26C62 迁移（原 T8.1 十工作项）

执行顺序（利用 Phase 1 建好的 pins 版本锁）：
1. **W1 launch constraints 补丁**（阻塞项，一加 137 行补丁可移植；不做则 AMFI 无法链接、系统起不来）→ B
2. 先写 **text_fixups 符号名自动重定位器**（替代 8+ 条死偏移，W4 最易出错项的保险）→ B/C
3. W2 重建 SHNGROOT 三窗口 pin（机械，需 ~55GiB 临时空间）→ E 脚本 + 业主机器执行
4. W3 重导 5 份 ABI JSON（先补一个 `xhci-abi.py check-kc` 式自动核对工具，OPPO 现无等价物）→ C
5. W5–W8：内核集合段偏移 / 私有结构核对（一加结论「仅地址变化」）/ 232 处版本号批量替换（E 可做）/ OTA 双版本共存 → C/D/E 分工
6. **W9 上游 UniXNU `macos-27.3-26C62` profile 为外部依赖**：阶段 0 S0-3 先确认其进度，不可控则整线等待
7. W10 存量迁移：根盘需重建 16.395 GiB，**Data 卷可保留**（比一加「必须重装」有利）；回滚路线先验证（阶段 1 已测）
8. 全程在**独立实验分支**进行，不影响当前可启动版本；OPPO 与一加 SoC/GPU 不同，只移植通用机制，禁止直接复制板级寄存器/固件/设备树

### 3B. APFS 半步方案（原 T8.2，建议与 26C62 同一大版本发布）

1. 保留 SHNGROOT 三窗口+VerifiedRoot 不动；2. Data 窗口起点从硬编码 20GiB 改为根镜像末尾对齐紧接（回收 3.6GiB）；3. 移植一加 grow-data-store.py 实现就地无损扩容（注意 spaceman_sanity_check 复刻是版本敏感逆向产物）；4. apfs_vm.py 式 KVM 隔离让扩容在 Linux/平板可跑。完整单容器化（根信任模型更换）留待之后单独决策。

### 3C. 一加 v0.14.1 可移植改进 + 社区 PR 吸收

| 项 | 来源 | 工人 |
|---|---|---|
| 相机预览优化 / 相机内存按需分配核对 | 一加 v0.14.1；OPPO 已有懒分配，先确认差距再动 | A 调查 → C |
| Wi-Fi AP 漫游/选点（酒店/机场体验） | 一加 v0.14.1 | C |
| USB 数据角色自动恢复（扩展坞） | 一加 v0.14.1 | C |
| Metal 性能指标 | 一加 v0.14.1 | C |
| 触控传感器事件驱动 | 一加 v0.14.1 | D |
| Spotlight/SMB/企业 SSO 服务恢复 | 依 V7 结果：通过则只补文档；失败才移植（注意 CONFIG_VOLFS 补丁与本仓 0022 补丁冲突面） | C |
| 企业 Wi-Fi 802.1X（原 T10） | 一加三层方案 + PR #67 对照；EnterpriseState.h 152 行纯 C11 可整移；注意 early_m1 帧留存坑 | B |

### 3D. 平板硬件体验（先审社区 PR，再补全，不重复造轮子）

| 问题 | 社区资料 | 处理方式 |
|---|---|---|
| 扬声器声道分离/破音 | #105 | A 核实→C/D 修复 |
| 息屏后音频需重启 | #103 | 并入 PWR-05 |
| 手写笔断续/误抬 | #99 | D |
| AirDrop 密集环境发现不稳 | #80 | C |
| iPhone 热点间歇不可见 | #107 | C（与 Instant Hotspot/SEC-01 联动） |
| DP→HDMI 桥接兼容 | PR #106 | A 审核 PR→吸收 |
| WPA3/热点扫描优化 | PR #95 | A 审核→B 把关（与 T1/T2 改动有交叠面，需冲突分析） |
| 锁屏密码/键盘 | PR #92 | A 审核→吸收 |
| 双击唤醒/锁屏熄屏 | PR #77 | A 审核→吸收（与 PWR 线联动） |
| 相机方向/镜像 | PR #75 | A 审核→吸收 |
| ColorOS 色彩→ICC | PR #101 | A 审核→吸收 |

---

## 第五部分：阶段 4 —— P2/P3 完善项

- 图形化安装与恢复（LVGL 安装器，降低刷机门槛）
- CoreML/Vision 完整兼容（随 GPU 线进展）
- Linux 第三系统（P3，基座缺失，仅立项调研）
- 双设备对照测试体系：一加 Pad 2 Pro 与 OPPO Pad Mini 同场景 A/B（续航、GPU、生态），作为长期回归基线
- **上游回馈**：通用内核修复、GPU 优化、兼容性改进整理成 PR 贡献回 UniXNU 等共同上游（长期最有价值的工作）

---

## 第六部分：工人分配与调度原则

| 工人 | 模型 | Phase 2 主责 | 难度定位 |
|---|---|---|---|
| A | cursor/composer-2.5 | 上游/社区 PR 调查核实、版本差异对比、测试脚本与文档、PR 审核初筛 | 中低·快 |
| B | claude/opus | AdrenoMetal 内存根因（GPU-01/02/05）、SEP/安全接口（SEC-02/03/04）、W1 补丁、802.1X | 极高·未知根因 |
| C | opencode/aliyun-auto | pipe2 修复、开发环境兼容矩阵、GPU-03/04/07、ABI 工具、批量移植 | 高·吞吐 |
| D | cursor/grok-4.6-high | 深度睡眠全线（PWR-02~06）、GPU-06 故障恢复、触控 | 极高·长输出 |
| E | opencode/qwen4-35b | 诊断工具、回归矩阵自动化、精确小补丁、W7 批量替换、基线封存 | 中低·机械 |

调度原则：根因未知的问题给最强模型；改动点和验收已明确的任务给低成本模型；所有工人独立分支+隔离工作树；文件占用冲突由指挥部统一排程。

## 第七部分：工程纪律（CI 强制 + 业主新增，派发时原样附带）

1. E0–E3 证据门禁：性能/功耗/稳定性论断必须标注等级，E0/E1 严禁作为根因改码，无 E3 不得声称定量收益。
2. 先调查上游/社区现有实现，避免重复开发（每个功能任务的第一步是 S0-3 式核实）。
3. 跨仓落点铁律：七个 Fork 的改动进各自 `opd2515` 分支，严禁在本仓重建补丁目录。
4. Hot-Toggle First：深睡/IFPC/激进调频首轮默认 OFF，串口热开关验稳后再转正。
5. 只读先行：未文档化的寄存器/时钟/电源先做只读转储对真值，严禁盲写。
6. 测试非自证：共享头同源单测、Fail-before-Fix、预期向量来自独立权威来源。
7. 不绕过 CI、不伪造硬件安全能力、无真机证据不标「完整实现」。
8. 不自动执行刷机、分区修改、系统升级、推送远程仓库——一律先请业主授权。
9. 每任务交付五件套：根因、修改内容、测试结果、残留风险、回滚方案。
10. 零静默：每个提前丢弃分支挂独立计数器；主观评分禁止，只报 PASS/FAIL/BLOCKED+证据。

## 第八部分：三大核心目标与整体门控

若资源只够集中三件事（业主最终建议）：
1. **彻底解决 GPU 内存过度分配**（线 1）——12GB 内存体验的决定因素；
2. **稳定的系统级深度睡眠**（线 2）——能否当日常便携设备的关键；
3. **Apple ID/iCloud/账户安全/Codex 兼容**（线 3+4）——能否成为办公生产力设备的关键。

**阶段门控**：阶段 0 完成 → 阶段 1 真机批（业主授权）→ 阶段 2 P0 并行 → P0 阶段性报告 → 业主决策是否进入阶段 3（26C62 迁移等高风险项）→ 阶段 4。
