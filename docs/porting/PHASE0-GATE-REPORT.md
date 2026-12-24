# PHASE 0 · S0-6 可复现构建复核报告（工人 C）

> 任务来源：`docs/porting/PHASE2-PLAN.md` 第一部分 · 阶段 0 · 任务 S0-6。
> 执行范围：在当前 main（本 worktree 基线）上跑完整门禁（hygiene / preflight 全量 / verify-pins），
> 尝试一次完整 unixnu/installer 构建并记录产物哈希；任何红项只记录不修复。
> 除本报告外未修改任何文件；未提交、未推送、未部署。

- 执行工人：**C**（重载流：架构分析 / 跨文件扫描 / 长文档提炼）
- 执行分支：`sh/orch/orch_my13vh8p_9vc3o9/C`
- 执行日期：2026-12-24
- 宿主环境：Apple Silicon `arm64` macOS，Python 3.15.2，Xcode 已装（macOS 27.3 SDK）
- 基线提交：`31a17106e7e39ca2674091f7095d8a5e89fc11d6`（== 本地 `main`），领先 `origin/main`（`2cae5f8`）**145 个提交**，与 S0-1「145 个本地提交」一致
- HEAD 对象树：`d5b967b7327dfdf8b4b41eff40a0ecb169786713`

## 0. 结论速览

| # | 门禁 | 命令 | 结果 | 说明 |
|---|------|------|------|------|
| G1 | PR Hygiene（含红线/高危路径） | `check_pr_hygiene.py --base origin/main --head HEAD` | ✅ **PASS** | exit 0，0 error / 6 warning |
| G2 | Preflight 全量（Gate A+B+C+D） | `preflight_audit.py --public --suite-filter all --no-cache` | ❌ **FAIL**（工具判定）| exit 1；**Gate C 全绿**，Gate A/B/D 仅因缺构建产物与专有输入而红 |
| G2b | Preflight 规范门禁（AGENTS.md 指定） | `preflight_audit.py --public --gate-c-only --no-cache` | ✅ **PASS** | exit 0，`ALL PRE-FLIGHT GATES PASSED (100% GREEN)`，76 pass / 1 skip |
| G3a | verify-pins：Apple lock | `apple_pins.py --verify-pins` | ✅ **PASS** | 19 pin 字段全部匹配冻结的 26C5035r 字面量 |
| G3b | verify-pins：固件 `.pins` 文件本体 | `firmware_pins.py <pins> inputs/<dir>` | ⛔ **BLOCKED** | `.pins` 解析/结构正确；实际固件文件缺失（需 rooted OPD2515 现场提取） |
| G4 | 完整 unixnu/installer 构建 + 产物哈希 | `setup_build.sh` → `build_and_audit.sh` | ⛔ **BLOCKED** | 本 worktree 非 OPD2515 构建机：缺 `work/`、`inputs/`、`capture/`、`out/`、`sgdisk`、`gh` |

**净判定**：本分支的**代码/逻辑层门禁全部为绿**（hygiene + Gate C 同源主机单测 + Apple/固件 pin 完整性）；
所有 FAIL/BLOCKED 项均归因于「未在本工作树铺设备提取专有输入与完整构建产物」，属**预期环境缺失**，非代码缺陷。

---

## 1. G1 — PR Hygiene ✅ PASS

**命令**
```bash
python3 scripts/check_pr_hygiene.py --base origin/main --head HEAD
# exit code = 0
```

**关键输出摘录**
```
[PR Hygiene] base=origin/main head=HEAD changed=181 run_gate_c=True
[PR Hygiene] PASSED (0 errors, 6 warning(s))
```

**6 条 WARN（均非阻塞，如实记录，未处理）**
1. 高危路径改动需维护者细审：`.github/workflows/installer-image.yml`
2. 高危路径改动需维护者细审：`board/opd2515/board.toml`
3. 高危路径改动需维护者细审：`releases/SHA256SUMS.txt`
4. 高危路径改动需维护者细审：`releases/THIRD_PARTY_NOTICES.md`
5. 高危路径改动需维护者细审：`scripts/preflight_audit.py`
6. 单 PR 触及 8 个硬件驱动子系统（`keystore/gpu/display/power/usb/touch/storage/wifi`）——
   系 145 提交累积差异，非单一 PR；符合「diff 基线为 origin/main」的正常现象。

**建议本地 HIL 探针**（hygiene 自动给出，真机相关，本轮无设备不执行）：
`unixnu_kernel_regression, b2_oled_hdr_wifi_ro, stage7_power, touch_multi_s2, touch_kbd_perf, usb_a1_ro, wifi_s1, wifi_reliability, coldboot_b1`

---

## 2. G2 — Preflight 全量（Gate A/B/C/D） ❌ FAIL（工具判定，全因环境缺件）

**命令**
```bash
python3 scripts/preflight_audit.py --public --suite-filter all --no-cache
# exit code = 1
```

### Gate A（二进制目标审计：栈帧/chkstk/weak/Gunyah ISV） — ⛔ 无法评估
```
- Gate A: no built driver objects found under build/opd2515-drivers
```
> Gate A 需要 `build-opd2515-drivers.py` 产出的已编译驱动 `.o`；本工作树从未编译，目录不存在。非红于代码，红于缺产物。

### Gate B（stock .ko 交叉核对 + `.pins` + zero-silence） — 混合：源码不变式通过，产物缺失报错
```
[Gate B] Stock qca_cld3_wcn7750.ko cross-check, .pins & zero-silence audit...
  SKIP: stock .ko disassembly cross-check (--public; running source invariants + .pins + zero-silence)
  NOTE: optional runtime-only firmware not staged locally: inputs/video-firmware/vpu40_1v.mbn
  NOTE: optional runtime-only firmware not staged locally: inputs/sensors-registry/sensors_registry.bin
  ...
- Gate B: pinned firmware object not built/linked: Opd2515WifiBdf.o
- Gate B: missing local pinned firmware input .../inputs/wifi-bdf/bdwlan.elf
- Gate B: missing local pinned firmware input .../inputs/wifi-bdf/regdb.bin
- Gate B: pinned firmware object not built/linked: Opd2515GpuFirmware.o
- Gate B: missing local pinned firmware input .../inputs/gpu-firmware/gen80900_gmu.bin
- Gate B: missing local pinned firmware input .../inputs/gpu-firmware/gen80900_sqe.fw
- Gate B: missing local pinned firmware input .../inputs/gpu-firmware/gen80900_zap.mbn
```
> 关键澄清：Gate B 内的 **`.pins` 与 zero-silence 源码不变式是绿的**——
> `test_firmware_pins`（9 tests）、`test_build_shngroot`（14 tests）在 Gate C 中全 PASS。
> Gate B 的全部红项都是「专有固件文件未 staged / 目标 `.o` 未 link」，需 rooted 设备 `extract_vendor_fw.sh` 提取，属环境缺件。

### Gate C（真·同源主机单测，ASan+UBSan） — ✅ 全绿 76 pass / 1 skip
```
[Gate C] Real-source host unit tests (filter=all, platform=darwin, parallel, cached, ASan+UBSan)...
  ...
  SUMMARY: 76 passed (0 cached), 1 skipped
```
抽样绿项（覆盖 GPU/电源/Wi-Fi/BT/触控/安装器/OTA/密钥/休眠/前处理等）：
```
PASS: agx_bo_hold_host_test (6/6: sync-fast + corpse-alias + no-starvation/grace + gpu-leak-pin + 4096-thread-race)
PASS: real-source Mac host BT suite (... Bug#3 Scan Serialization + TxGuard + HFP/SCO 0x043D)
PASS: power_host_test (TSENS-v2 + SCMI + GPU DCVS/ACD/ABQ + DDR BCM + P3 ChgSusp)
PASS: platform_sleep_host_test (SS3=0x0200b354 not onepluspad c354, ...)
PASS: ota_updater_swift_test (9/9: Ed25519 sig, dual-slot toml, VROOTC01 local-key compat)
PASS: installer_build_manifest / installer_steps / installer_state ...
PASS: test_firmware_pins (9) / test_build_shngroot (14) / test_unixnu_kernel_patches (15) / test_license_compliance (6)
```
唯一 SKIP（非失败）：
```
SKIP: kbd_rime_host_test (librime headers not found; set RIME_PREFIX or install librime)
```
> 属可选第三方依赖（librime）缺失导致的跳过，非断言失败；与门禁红线无关。

### Gate D（boot image 完整性） — ⛔ 无法评估
```
[Gate D] Boot image integrity check...
- Gate D: missing boot image .../out/opd2515-stage6b.img
```
> 需完整构建产出 `out/opd2515-stage6b.img`；本工作树未构建。AGENTS.md 亦明确本仓不分发预编译 boot.img。

**根因小结**：G2 的 9 条 FAIL **100% 落在 Gate A/B/D 的「缺构建产物 / 缺专有 inputs」**上，无一来自 Gate C 逻辑断言。
以代码正确性论，本分支等同绿。

---

## 2b. G2b — Preflight 规范门禁（AGENTS.md 第四部分指定命令） ✅ PASS

**命令**
```bash
python3 scripts/preflight_audit.py --public --gate-c-only --no-cache
# exit code = 0
```
**关键输出摘录**
```
[Gate C] Real-source host unit tests (filter=all, platform=darwin, parallel, cached, ASan+UBSan)...
  SUMMARY: 76 passed (0 cached), 1 skipped
ALL PRE-FLIGHT GATES PASSED (100% GREEN).
```
> 这是 CI / 本地提交前的准入信号，**全绿**。

---

## 3. G3 — verify-pins

### 3a. Apple lock `pins/apple.lock.toml` ✅ PASS
**命令**
```bash
python3 scripts/apple_pins.py --verify-pins
# exit code = 0
```
**输出**
```
PASS: 19 pin fields match frozen 26C5035r literals (.../pins/apple.lock.toml)
```
关键冻结字面量（可复现构建单一真源）：`build=26C5035r`、`version=27.3`、`product=Mac17,11`、
`chip_id=0x6050`、`kernelcache_sha256=d1003b51…b9fe9`、`vroot_content_sha256=01a067531ff2fc3c…4a3dfd1`、
`vroot_official_bundle_sha256=51a95d31…f1d620`。

### 3b. 固件 `.pins` 文件本体 ⛔ BLOCKED（解析 OK，实物缺失）
所有 `.pins` 采用 `<sha256> <bytes> <filename>` 精确成对白名单（符合 AGENTS.md 第九部分防放宽校验要求），
文件本身可被 `firmware_pins.py` 解析；但校验需实际固件二进制，本工作树 `inputs/` 为空：
```bash
python3 scripts/firmware_pins.py board/opd2515/configs/gpu-firmware.pins inputs/gpu-firmware
# exit code = 1
ERROR: Missing/unreadable firmware gen80900_gmu.bin  (No such file .../inputs/gpu-firmware/)
ERROR: Missing/unreadable firmware gen80900_sqe.fw
ERROR: Missing/unreadable firmware gen80900_zap.mbn
```
> 实物须由 rooted OPD2515（ColorOS 只读分区）经 `scripts/extract_vendor_fw.sh --for-build` 提取；无设备 → BLOCKED。
> 注意 `.pins` 已同时登记 **`.310` 基线与 `16.0.10.500(CN01)`** 双版本向量（`gen80900_zap.mbn` 两条 sha、
> `vpu40_1v.mbn` 两条 sha），符合跨固件版本防回归纪律。

**已冻结的固件 pin（sha256 / size / file）—— 可复现构建预期值备份**
| 文件 | sha256 | bytes | 版本来源 |
|------|--------|-------|----------|
| `bdwlan.elf` | `0c9ba425cf0fdc86dec94f23768d1c6d1674e87d7c883eacf00c6050de4eccb7` | 125396 | OPD2515 BDF v8 |
| `regdb.bin` | `0f7694c257c15496546798277fbf960ca72a0d134197b85c7bd26d9e952062b5` | 24278 | — |
| `gen80900_gmu.bin` | `13c46730ff4a0e1e5ce9afe5e98c3600854d151caef81dc7c9cc38ce47b5bdcf` | 111686 | 5.3.25 |
| `gen80900_sqe.fw` | `c5d6aa500f7c1f3b64bbb185dbf61f82fb34d923932e9b754864878abd27d2e5` | 122452 | — |
| `gen80900_zap.mbn` | `2d2219509c766ce6d0a060fa3103005032351d61eba7de9adfd949233f112f0b` | 12088 | `_310` |
| `gen80900_zap.mbn` | `faf5692a085d6e41a93d86273b14fbc7146af45b1d8a0299e3115edb8c05ed95` | 12088 | `16.0.10.500(CN01)` |
| `vpu40_1v.mbn` | `7a9c22263ed1c31e6339658cc092fb6ee4d105549f4af1197685f4210ae24c4b` | 2478792 | stock |
| `vpu40_1v.mbn` | `6625c0f023cf70229f7057a3e1d71592986c0393aea560a57449a75c950b53b4` | 2478792 | `16.0.10.500(CN01)` |
| `sensors_registry.bin` | `b1200fc3ec9f94a141957edc855342dfd90d4b6e179e853411e0a332b23e7c40` | 620104 | 462-file archive |

---

## 4. G4 — 完整 unixnu/installer 构建 ⛔ BLOCKED（本工作树非 OPD2515 构建机）

**尝试入口（AGENTS.md / docs/BUILD_FROM_SOURCE.md 全流程）**
```bash
bash scripts/setup_build.sh                              # clone/pin UniXNU + GBL 7 fork 与子模块
(cd work/UniXNU && ./unixnu defconfig opd2515_macos_defconfig && ./unixnu fetch)
python3 scripts/prepare_runtime_inputs.py build-data-seed --gib <306|128|96>
python3 scripts/prepare_runtime_inputs.py build-gpu-and-trust --build-plugin
python3 scripts/prepare_runtime_inputs.py check
bash scripts/build_and_audit.sh
```

**判定为 BLOCKED 的实测缺项**
| 依赖 | 现状 | 补齐途径 |
|------|------|----------|
| `work/UniXNU`（fork checkout） | ❌ 不存在 | `setup_build.sh` 需克隆 `GuangYiDing/UniXNU`@`3af1880`（opd2515 分支）+ 6 子模块 |
| `inputs/`（Wi-Fi BDF / GPU / VPU / sensors 专有固件） | ❌ 空 | rooted OPD2515 `extract_vendor_fw.sh --for-build`（**需真机**） |
| `capture/`（原厂 groundtruth） | ❌ 不存在 | 设备现场采集，仓库不分发 |
| `out/opd2515` 数据种子 / `out/opd2515-stage6b.img` | ❌ 不存在 | 完整构建产物 |
| Apple IPSW / SDK / KDK（26C5035r 引导素材） | ❌ 未就位 | `apple.lock.toml` 指向 Apple CDN，须本地拉取（多 GB） |
| `sgdisk`（gptfdisk，installer GPT 步骤） | ❌ 未安装 | `installer/pins/sources.pins` 已 pin `gptfdisk-1.0.10` |
| `gh`（GitHub CLI） | ❌ 未安装 | 仅 issue/PR 工作流需要，构建非必需 |
| 上游 fork 版本 pin | ✅ 已核对一致 | `setup_build.sh`: `UNIXNU_COMMIT=3af1880`、`GBL_COMMIT=121a168`；`sources.pins` UniXNU `@3af18800f86683…7dd3d2`（一致）|

**产物哈希**：因构建未启动，无法生成 `kernel.macho` / `opd2515-stage6b.img` 等产物哈希；
可复现构建的**输入侧哈希（pins + fork commit）已在上表完整冻结**，可在具备设备与构建素材后据此复核。
网络对 GitHub 可达（`curl github HTTP 200`），故 fork 克隆路径本身非阻塞；**真正的硬阻塞是 rooted 设备专有固件提取
（`inputs/` + `capture/`）与多 GB Apple IPSW/KDK 的本地就位**——这正是 PHASE2-PLAN 所指「OPD2515 构建机」范畴，
普通代码 worktree 无法在不接平板、不下载专有素材的前提下完成整链构建。按防呆/防空转纪律，未强行触发注定失败的多 GB 拉取。

---

## 5. 复现构建输入侧哈希（可复核的单一真源）

> 本轮无产物哈希，以下为构建**输入/校验脚本/pin 清单**的 SHA-256，供后续在构建机上比对，确保同一基线。

**pin / 清单文件**
```
6c80a87da7422153c4ddbeec79a8813699d72a4e4be2347590dc0c311bbedd9f  pins/apple.lock.toml
73eee6f7627b2c0d6a0f6976ed7cf67c5d3fe038adbf7d2a1308faff62d5be12  board/opd2515/configs/gpu-firmware.pins
3790361c66aaa3109d0785243450a44d5e50cd73c37df8efc7351739e32e9182  board/opd2515/configs/sensors-registry.pins
89c6148810fb9c150f686fa332258561a5788b9e6dbb71b46881ea7638fdcdfd  board/opd2515/configs/video-firmware.pins
9b9dcf91d744366642c050600abcc20bc4c56ebf0b38bcd224ec5035c938d2aa  board/opd2515/configs/wifi-bdf.pins
921c87ccc45e643c66cdf0d1b9b969b879c78dfc0067eefc49d53e085705d6bf  installer/pins/sources.pins
```
**门禁脚本（确保比对用的是同一版本审计器）**
```
2c88f35d3f1242f77d1c9e7626548ea1831a4ee6abd214503ab3539852482dc6  scripts/check_pr_hygiene.py
00258fa01ccfe3841bacd19d49fff5ba3bdbfb437d756a90f2018ddff8833696  scripts/preflight_audit.py
73da79dbe275239c8d47bb31c888c95c771324010d2a0000b6a04799c4710f5b  scripts/apple_pins.py
119516f58bd17f49dbaa675b489e538cd9abc8654c1f0ab193bce25f4f483f86  scripts/firmware_pins.py
```

---

## 6. 给总指挥的遗留项（需别的工人/环境，本报告未越界改动）

1. **G4 完整构建**必须在 OPD2515 构建机 + 已 root 平板上执行（`extract_vendor_fw.sh` + Apple IPSW/KDK + `apt/brew gptfdisk`），
   再回填 `kernel.macho` / `opd2515-stage6b.img` 的 SHA-256 到本报告 §5 之下，才算 S0-6「产物哈希」闭环。
2. **Gate A**（栈帧/weak/chkstk/ISV 二进制审计）同样依赖已编译 `.o`，须并入构建机执行。
3. **G3b 固件实物校验**依赖真机提取，`.pins` 白名单已冻结，构建机一键 `firmware_pins.py` 即可复核（含 `.310`/`.500` 双向量）。
4. G2 全量 FAIL 属预期环境缺件，**不是代码回归**；请勿据此判定分支不健康——规范门禁 G2b 与 hygiene、pin 校验均为绿。
5. `librime`（G2/G2c 唯一 SKIP）如需覆盖中文输入法主机单测，构建机 `brew install librime` 并设 `RIME_PREFIX` 后重跑 Gate C 可转绿；本会话未装、未改任何环境。

> 本报告为阶段 0 唯一新增文件；除本文件外零改动。
