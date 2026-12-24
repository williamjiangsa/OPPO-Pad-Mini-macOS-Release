# OPD2515 installer.img 实机验证作业手册（给 AI 执行）

> **这份文档是写给 AI 助手执行的。** 把整份文档连同一句「按 docs/INSTALLER_RUNBOOK.md 执行」交给 AI 即可。
>
> **执行前必读（最重要的一条）：**
> 这个 `installer.img` **从未在真机上启动过**。它的格式、体积、内部组件都已逐项验证通过，
> 但「GBL 是否真的会加载它」「屏幕会不会亮」「触摸能不能用」三件事**没有任何人验证过**。
> 本次任务的性质是 **M0 可行性验证**，不是「安装 macOS」。
> **第一次执行的预期结果是「拿到串口日志」，而不是「装完系统」。**

---

## 0. 任务目标与边界

### 本次要回答的三个问题（按失败概率从高到低）

| # | 问题 | 判定方式 |
|---|---|---|
| G1 | GBL 是否接受并加载 EFI-stub GKI 镜像 | 串口是否出现 `[init] installer.img boot:` |
| G2 | 本机 vendor `.ko` 能否 insmod（socinfo→wifi→display→touch） | 串口 `[init] vendor modules loaded: N` 的 N 值 |
| G3 | 屏幕是否点亮、触摸是否响应 | 平板屏幕是否出现欢迎界面 |

### 硬性边界（AI 必须遵守）

1. **禁止 `fastboot flash` / `fastboot erase` / `fastboot format` / `fastboot --set-active`。**
   本任务**只用** `fastboot boot`，它把镜像载入内存运行，**不写任何分区**。
2. **GPT 写入之前，设备完全无状态。** 在平板上点到「分区表改写」确认页之前，
   随时断电/重启都不会留下任何痕迹。
3. **第一次执行不要走完安装流程。** 验证 G1–G3 后即可重启退出。
   是否继续安装由人类决定，不要自行推进到破坏性步骤。
4. **遇到任何非预期输出，停下来报告，不要自行猜测重试。**

---

## 1. 前置条件检查

### 1.1 设备侧（人类已完成，AI 需确认）

设备必须已完成 `docs/UNLOCK_AND_ROOT_GUIDE.md` 的全部流程：
- 固件基准 `OPD2515_16.0.8.310(CN01)`
- 已部署 GBL、**Bootloader 已真实解锁**（`fastboot oem device-info` 应为 `unlocked`）
- 已刷入 KernelSU LKM 永久 Root（KMI `android16-6.12`）

**AI 执行：**
```bash
fastboot devices
fastboot getvar product
fastboot oem device-info 2>&1 | head -5
```
**通过条件**：能看到设备序列号；`device-info` 中 unlocked 为 `true`/`unlocked`。
**不通过则停止**，报告「Bootloader 未解锁，无法 fastboot boot」。

### 1.2 镜像完整性（必做，不可跳过）

```bash
cd <仓库根目录>
ls -l out/installer.img
# 注意：.sha256 里记的是相对文件名，必须在 out/ 目录内校验
(cd out && shasum -a 256 -c installer.img.sha256)
```
Linux 上把 `shasum -a 256` 换成 `sha256sum`。

**通过条件**：输出 `installer.img: OK`。

**预期值（2026-12-24 构建）：**
```
大小    116,944,896 B  (111.53 MiB)
sha256  852fc4caa54212553f0899f30199af763a0f41f0ab1936f68f05f34a7349339a
```

### 1.3 镜像内容自检（建议执行，30 秒）

```bash
python3 - <<'PY'
import struct, sys, zlib
sys.path.insert(0, "scripts")
import pack_bootimg as pb
d = open("out/installer.img", "rb").read()
assert d[:8] == b"ANDROID!", "not an Android boot image"
kl, _ka, rl, _ra, _sl, _sa, _ta, page = struct.unpack_from("<8I", d, 8)
k = d[page:page + kl]
pb.verify_aarch64_pe(k, "installer.img")          # GBL 只认这个格式
assert 100*1048576 <= len(d) <= 256*1048576, "outside GBL size window"
print("OK: PE32+/0xAA64, ramdisk_size=%d (embedded), %.2f MiB" % (rl, len(d)/1048576))
PY
```
**通过条件**：打印 `OK: PE32+/0xAA64, ramdisk_size=0 (embedded), 111.53 MiB`。

### 1.4 串口监听（**本次任务的核心，务必先接好**）

镜像内置 cmdline 为：
```
console=ttyGS0,115200 androidboot.hardware=qcom loglevel=7 printk.devkmsg=on panic=20 init=/init
```
`/init` 会把 USB 配置成 ACM 串口。**如果屏幕不亮，串口是唯一的信息来源。**

**macOS：**
```bash
ls /dev/cu.usbmodem*          # fastboot boot 之后再执行，设备会重新枚举
screen /dev/cu.usbmodem* 115200
# 退出 screen：Ctrl-A 然后按 K，再按 y
```
**Linux：**
```bash
ls /dev/ttyACM*
screen /dev/ttyACM0 115200
```

> 建议：另开一个终端窗口专门跑 `screen`，**在执行 `fastboot boot` 之前就准备好命令**，
> 启动后立刻回车执行，避免错过开机前几秒的日志。

---

## 2. 执行：唯一的一条命令

```bash
fastboot boot out/installer.img
```

这是**整个流程里电脑端需要做的全部操作**。之后所有交互都在平板上完成。

### 2.1 立即观察并按下表分类

| 现象 | 含义 | 下一步 |
|---|---|---|
| `fastboot` 报错 / 设备无反应 | **G1 失败**：GBL 拒绝加载 | 记录完整报错，转 §4.1 |
| `fastboot` 成功但设备黑屏、无串口 | **G1 存疑**：可能加载了但内核未起 | 等 60 秒，转 §4.1 |
| 串口出现 `[init] installer.img boot: Linux 6.12.52 aarch64` | **G1 通过** ✅ | 继续看 G2 |
| 屏幕亮起出现欢迎界面 | **G1+G2+G3 全通过** ✅✅✅ | 转 §3 |

### 2.2 串口日志判读（G2）

`/init` 会按顺序打印这些行。**逐行核对：**

```
[init] installer.img boot: Linux 6.12.52 aarch64     <- G1 通过
[init] USB ACM console up on <udc> (/dev/ttyGS0)     <- 串口就绪
[init] mounted /dev/block/by-name/vendor_dlkm ...    <- 找到 vendor 分区
[init] insmod <模块名>.ko                            <- 每成功一个打一行
[init] vendor modules loaded: N                      <- G2 结果，看 N
[init] starting UI + backend                         <- 准备拉起界面
```

**G2 判读标准：**
- `N` 为 0 或 `no vendor modules found` → **G2 失败**，屏幕必然不亮，转 §4.2
- `N` 较小但 > 0 → **G2 部分通过**，记录哪些 `insmod` 成功、哪些没出现
- 出现 `starting UI + backend` 但屏幕仍黑 → display 模块缺失或需要用户态守护进程，转 §4.2

**无论结果如何，完整保存串口日志。** 这是本次任务最有价值的产物。

---

## 3. 如果屏幕亮了（G1–G3 全通过）

### 3.1 先确认，再推进 — 这里是人机决策点

**AI 到此必须停下，向人类报告「三个闸门全部通过」并等待指示。**
后续步骤涉及**不可逆的分区表改写**，不要自行点击推进。

### 3.2 平板上的界面流程（供参考，由人类操作）

界面只用触摸操作，顺序为：

1. **欢迎** — 显示检测到的设备事实
2. **容量档位** — 四选一：`328 GiB` / `150 GiB` / `118 GiB` / `86 GiB`
   > ⚠️ 这里有一个**强确认**：首次初始化数据卷后**不可无损扩容**。选定即定终身，慎选。
3. **WiFi** — 触屏键盘输入密码（后续从 Apple CDN 下载系统需要联网）
4. **boot.img 来源** — 三选一：
   - GitHub 登录拉取**你自己私有仓**的 CI 产物
   - USB-OTG U盘
   - 跳过（可事后再导入）
5. **长按确认** — **这是第一次破坏性写入的分界点**，按下之前重启仍可无痕退出
6. **进度** — 九个步骤依次执行
7. **完成 / 错误**

### 3.3 九个步骤的含义

| 步骤 | 做什么 | 破坏性 |
|---|---|---|
| `check` 设备体检 | 机型/槽位/电量/必需分区 | 只读 |
| `probe` 存储空间评估 | f2fs 离线探测，空间不足时让你选「回 Android 清理」或「清空 Android 数据」 | 只读 |
| `gpt` 分区表改写 | 收缩 userdata，新建 p16 `unixnu` + p17 `unixnu_esp` | **⚠️ 破坏性起点** |
| `esp` ESP 初始化 | 格式化 p17，写入原厂 GPT/boot 备份（只保留第一份）+ state.json | 写入 |
| `shngroot` 系统镜像写入 | Apple CDN 流式下载解密直写 p16，六个 SHA-256 强校验 | 写入 |
| `firmware` 厂商固件提取 | 从本机 vendor/odm/persist 提 7 个固件暂存 ESP（**一个字节都不经网络**） | 只读+写 ESP |
| `payload` 载荷导入 | 导入你的 boot.img，拆 payload 写 ESP | 写 ESP |
| `selfimage` 安装环境驻留 | installer 写入 ESP，加「安装与更新」启动项 | 写 ESP |
| `boot` 收尾与重启 | 写启动菜单（含一次性 `data-reset=1`），写后读回核对 | 写 ESP |

---

## 4. 失败处置

### 4.1 G1 失败：GBL 不加载镜像

**先确认不是低级错误：**
```bash
(cd out && shasum -a 256 -c installer.img.sha256)   # 文件损坏？
fastboot getvar max-download-size                    # 小于 117 MB 就是放不下
```

**需要收集并报告：**
- `fastboot boot` 的**完整**输出（含 `FAILED (...)` 全文）
- `fastboot getvar all 2>&1 | head -40`
- 设备当时的屏幕状态（黑屏 / fastboot 界面 / 重启进 Android）

**不要做**：不要改刷分区、不要换槽位、不要清数据。G1 失败不影响设备，重启即回 Android。

**已知的可能原因（供分析方向，不要盲目尝试）：**
- `max-download-size` 不足 → 需要缩减镜像（裁 ipsw 或改用压缩 initramfs）
- GBL 要求的 PE 子系统/入口约定与我们生成的不同 → 需要对比 `releases/efi/UniXNU.efi` 的 PE 头

### 4.2 G2 失败：vendor 模块起不来

这是**预期中风险最高**的一环。方案里写明了降级预案。

**需要收集并报告：**
- 完整串口日志
- 在平板上（如果还能进 Android）执行：
  ```bash
  adb shell ls -l /dev/block/by-name/ | grep -iE "vendor|super|persist"
  adb shell su -c 'ls /vendor/lib/modules/ 2>/dev/null | head -40'
  ```

**降级预案（由人类决定是否启用）：** 同一套 Python 后端改为运行在 Root 后的 ColorOS 内
（Android 侧 App），损失「离线收缩」的安全优势，但保留约 80% 代码与全部 UX 收益，且零未知数。

### 4.3 安装中途失败（仅当已过 §3.1 确认点）

**installer 的断点续装是设计好的，直接重来即可：**
```bash
fastboot boot out/installer.img
```
它会自动在 ESP 上找到 `state.json`，从断点继续，**已完成的步骤不会重做**
（例如已写好的 p16 系统镜像不会重新下载）。

**恢复 Android**：ESP 上保留了首份原厂 GPT/boot 备份，可回写恢复。

---

## 5. 执行完成后，AI 需要提交的报告

请按这个结构回报，**缺项要写明「未取得」而不是省略**：

```
## 闸门结果
G1 (GBL 加载)      : 通过 / 失败 / 存疑  —— 依据：
G2 (vendor 模块)   : 通过 / 部分 / 失败  —— N = ，成功的模块：
G3 (屏幕+触摸)     : 通过 / 失败        —— 依据：

## 串口日志
（完整粘贴，不要截断；未取得则说明原因）

## 执行的命令与原始输出
（逐条，含失败的）

## 设备当前状态
（已重启回 Android / 停在 fastboot / 黑屏 / 已进入安装界面）

## 我没做的事
（明确列出，例如：未推进到 gpt 步骤，等待人类确认）
```

---

## 6. 本次镜像的已验证事实（AI 不需重复验证，供判读参考）

这些在构建机上已逐项实测通过，**不是推测**：

| 项 | 结果 |
|---|---|
| KMI 匹配 | `android16-6.12`（内核 6.12.52），与设备 KernelSU LKM 一致 |
| EFI-stub | `CONFIG_EFI_STUB=y` 挺过 `olddefconfig`，Image 为 PE32+/machine 0xAA64、subsystem=10 |
| 内嵌 initramfs | `CONFIG_INITRAMFS_SOURCE` 生效，1965 个条目、展开 246.7 MiB |
| 体积 | 111.53 MiB，在 GBL 的 100–256 MiB 窗口内 |
| busybox | aarch64 静态，401 applet，qemu 实测可运行 |
| f2fs-shrink | aarch64 静态，qemu 实测可运行（含 `offline` 模式） |
| sgdisk | 1.0.10 aarch64，qemu 实测可运行 |
| python3.11 | 3.11.18 aarch64，qemu 实测可运行，全部所需标准库可导入 |
| 后端 | `installerd.py --list-steps` 在 qemu-aarch64 下跑通，**九步全部注册** |

**仍未验证的只有一件事：这个镜像在真实设备上的行为。** 那正是本次任务要解决的。

---

## 附：相关文档

| 文档 | 用途 |
|---|---|
| `docs/UNLOCK_AND_ROOT_GUIDE.md` | 解锁 BL + Root（前置条件） |
| `docs/FIRST_TIME_INSTALL.md` | **当前唯一经实机验证的安装路径**（电脑端手工流程）；installer 验证失败时回退到它 |
| `docs/FAQ_AND_RECOVERY.md` | 救砖与恢复 |
| `installer/proto/PROTOCOL.md` | UI↔后端 NDJSON 协议（排查界面无响应时有用） |
| `installer/README.md` | installer 子项目结构 |
