# 部署清单：把本分支的 229 个提交落到真机

> 适用范围：`origin/main`（上游 `v0.5.2`）→ 本分支 `main`（`36c789a` 起）
> 面向对象：执行部署的人（业主或维护者），不是终端用户
> 配套文档：部署后的验证项见 [PHASE1-RUNBOOK.md](PHASE1-RUNBOOK.md)；改动清单见 [../../CHANGELOG.md](../../CHANGELOG.md) 未发布节

---

## 开工前必读

### 这批改动未经真机验证

229 个提交全部停留在「主机测试通过」档，**没有任何一条达到项目要求的 E3（真机单变量 A/B）证据等级**。本清单只负责「把东西装上去」，装上去之后是否正常必须按 Runbook 逐项验证。

### 风险分级

| 步骤 | 可逆性 |
|---|---|
| 零写盘 RAM 试跑 | 完全可逆，不写任何存储 |
| 随行套件更新 | 可逆，保留旧 `.app` 即可回退 |
| 写入 `macos-next` 槽 | 可逆，`stable` 不动，引导器两次失败自动回退 |
| 晋升至 `stable` | 需用升级前的 ESP 备份恢复（一分钟） |
| `--init-data` | **不可逆，会清空个人数据——本次部署全程禁止使用** |

### 绝对红线

1. **全程禁止 `--init-data`**。本次没有任何一步需要它。
2. **开工前必须备份 `p17 unixnu_esp`**（第 0 步），这是晋升后唯一的回退凭据。
3. 平板必须电量 ≥ 30% 或接充电器。

---

## 第 0 步 · 备份与基线采集（不可跳过）

```bash
# 1. 备份 ESP 分区（晋升后的唯一回退凭据）
adb shell su -c 'dd if=/dev/block/by-name/unixnu_esp of=/data/local/tmp/unixnu_esp-backup.img bs=4M'
adb pull /data/local/tmp/unixnu_esp-backup.img esp-backup/

# 2. 备份现有 unixnu.toml（后续 prepare_esp_upgrade 要用）
#    从备份镜像中提取，或从平板 ESP 直接取

# 3. 采集改动前基线（E3 对比的「前」半边，缺了就无法证明收益）
#    子命令是 run，不是 collect；scenario 用 list-scenarios 查看
python3 scripts/daily_workload.py run baseline_light --tag before-phase1
python3 scripts/daily_workload.py run daily_mix      --tag before-phase1-mix
```

> 第 3 条容易被跳过，但 `daily_workload.py diff --strict` 要求前后窗口的前置状态（`gpu_dcvs` / `gpu_ifpc` / `ddr_auto` / `freq_gov`）与时长一致。**没有「前」基线，这批功耗改动就永远拿不到 E3 证据。**
>
> 可用场景：`baseline_light`（30 秒桌面空闲稳态）、`daily_mix`（空闲→Notes→Safari→终端→降温五阶段）、`app_launch_matrix`（应用启动矩阵）。功耗类改动至少要有 `baseline_light`。

---

## 第 1 步 · 零写盘试跑（先确认新内核能起来）

这一步不写任何存储，失败了重启回 Android 即可，零代价。

```bash
# 构建（已有 work/UniXNU 与 inputs/ 的情况下约 3 分钟）
bash scripts/setup_build.sh            # 会对齐到 UNIXNU_COMMIT=15ed6ae
python3 scripts/prepare_runtime_inputs.py import-from-esp \
  --esp-img esp-backup/unixnu_esp-backup.img     # 3 秒导入现成 GPU 插件与数据种子
bash scripts/build_and_audit.sh

# 进 GBL Fastboot（product 必须是 canoe），纯内存启动
bash scripts/check_prereqs.sh
bash scripts/boot_macos.sh             # 注意：不带任何参数
```

**判据**：能进桌面、触控正常、`smmu_err=0`。

**失败就停在这里**，不要继续往下写盘。失败时按 `docs/DEV_WORKFLOW.md` 采集串口日志定位。

---

## 第 2 步 · 更新随行套件（有顺序依赖，别跳序）

本批改动动了 `tools/tablet/` 下 13 个文件，其中包含**更新器自己**，所以顺序很重要。

### 2.1 先更新控制中心 App

```bash
bash tools/tablet/OPDTouchControl/build_and_install.sh
```

本批对它的改动包括：三档性能选择器（`OPDSettingsViews.swift`）、CPU 频率驻留直方图显示（`OPDHardwareMonitorView.swift`）、遥测桥接（`OPDTelemetryBridge.mm`）。

### 2.2 再同步更新器守护进程

**这一步必须在 2.1 之后**：`OPDUpdaterCore.swift` 与 `OPDUpdaterSystem.swift` 本次都有改动，意味着设备上正在运行的 `opd-updaterd` 是旧版。要先把新版 App 装上去，再用它里面的新 helper 去替换守护进程本体。

```bash
sudo /Applications/OPDTouchControl.app/Contents/Helpers/opd-updater install-daemon
```

> 顺序反了的后果：用旧守护进程去应用新格式的更新，可能校验失败或行为不一致。

### 2.3 安装低电量模式守护进程（本次新增，不是替换）

```bash
sudo bash userland/opd-lpmd/build_and_install.sh --install
```

注意这是 `--install`，脚本会把二进制装到 `/usr/local/libexec/opd-lpmd`、plist 装到 `/Library/LaunchDaemons/`，然后 `launchctl bootstrap`。**不带 `--install` 只编译不安装。**

这一步需要平板上有 Xcode 或 CLT（脚本要调 `xcrun --sdk macosx`）。

### 2.4 更新硬件体检工具

`tools/tablet/opd-hw-check.c` 本次有改动（新增频率驻留直方图字段），按 `releases/companion/opd-hw-check.tar.zst` 的方式重新打包安装。

---

## 第 3 步 · 写入内核到 next 槽（可逆）

```bash
python3 scripts/prepare_esp_upgrade.py out/opd2515-stage6b.img \
  --slot next \
  --existing-toml esp-backup/unixnu.toml.orig \
  --enable-boot-guard \
  --out esp-stage/next
```

或更省事：把 `out/opd2515-stage6b.img` AirDrop 到平板，拖进「控制中心 → 系统更新」的离线更新框。

写入后重启试飞。**`macos-stable` 全程未动**，两次进不了桌面会自动回退。

---

## 第 4 步 · 一次性操作（本批特有）

因为这批改动把内核 deny-exec 列表收窄到只剩 `mobileactivationd`、改为在 launchd 层禁用，存量机器需要手动补一次：

```bash
sudo bash tools/tablet/disable-mobileactivationd.sh
```

脚本幂等，可重复执行，完成后重启一次。

> 新装用户由数据种子自动完成，不需要这一步。

---

## 第 5 步 · 打开默认关闭的开关（逐个单变量验证）

本批有 5 项按 Hot-Toggle-First 规矩默认关闭。**必须一次只开一个**，否则无法归因。

| 项 | 开关 | 验证参考 |
|---|---|---|
| UFS Auto-Hibern8 | 串口 `ufs ah8 on` | Runbook PWR-02 |
| 平台睡眠 / s2idle | `kern.opd2515.idle_sleep=1` 或 `opd-sleep-en` | Runbook PWR-03 |
| 调频器空闲退避 | `kern.opd2515.gov_idle_backoff=1` / 串口 `freq idle on` | Runbook V5 |
| GPU 挂死恢复 | 注入 sysctl | Runbook V6 |
| 单连接显存配额 | boot-arg `agx_own_cap_mb` | Runbook V6 |

每项都要配 `scripts/pwr_ablation.py` 做单变量 A/B，并遵守 `L-19`（消融前先确认 `pmset -g assertions` 无活跃音频客户端）。

---

## 第 6 步 · 验证与晋升

1. 按 [PHASE1-RUNBOOK.md](PHASE1-RUNBOOK.md) 跑完 V1–V7
2. 跑 `python3 scripts/daily_workload.py diff out/daily/before-phase1 out/daily/after-phase1 --strict`
3. 日常使用观察至少一天
4. 确认无回归后，在控制中心点「晋升至 Stable」

**晋升之前**随时可以在开机菜单选 `macOS 27.3 (Stable)` 一秒回退。

---

## 回滚路径

| 情况 | 操作 | 耗时 |
|---|---|---|
| 只写了 next 槽 | 开机按音量上键 → 选 `macOS 27.3 (Stable)`；或放任引导器两次失败自动回退 | 1 秒 |
| 已晋升 stable | 回 Android，用第 0 步的备份 `dd` 回写 `unixnu_esp` | 1 分钟 |
| 随行套件有问题 | 装回旧版 `.app`，重跑 `install-daemon` | 3 秒 |
| 低电量守护进程有问题 | `sudo launchctl bootout system/org.unixnu.opd-lpmd` | 立即 |

全部回滚路径**都不触碰 `userdata` / `SHNGROOT` / `SHNGDATA`**，个人数据在任何情况下都不受影响。

---

## 未覆盖事项

1. **AdrenoMetal 遥测修复未部署**：`opd2515-telemetry-fix`（`88587d8`）仍在本地分支，因缺 Rust 工具链未编译。该修复不在本次部署范围内，意味着五行 GPU 遥测仍处于静默失效状态——`gpu agx` 的新增诊断输出可用，但 runtime-v1 导出的 `MEM`/`MK`/`MKb`/`MKc`/`ML` 行仍然不会出现。
2. **安装器 `installer.img` 不在本清单内**：那是 M0 上机验证产物，走独立流程。
3. **GPU-04 / GPU-05 只有静态分析**，没有可部署的代码。
