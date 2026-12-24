# installer.img — 平板端自助安装环境（M0 验证版）

> **状态：从未在真机上启动过。** 格式、体积、内部组件都已逐项实测通过，
> 但「GBL 是否真的会加载它」「屏幕会不会亮」「触摸能不能用」**没有任何人验证过**。
> 拿到它之后要做的是 **M0 可行性验证**，不是「安装 macOS」。
> 执行步骤见 [`docs/INSTALLER_RUNBOOK.md`](../../docs/INSTALLER_RUNBOOK.md)。

## 这是什么

一个 GKI Linux EFI-stub 内核 + 内嵌 initramfs 的镜像，用 `fastboot boot` 在平板上**临时**启动，
在触屏上完成全部装机。它**只在内存里跑，不写任何分区**，GPT 改写之前随时断电都不留痕迹。

与 `boot.img` 的区别：`boot.img` 含 Apple 闭源 payload、高通/OPPO 私有固件与 GPL-2.0-only 组合内核，
**不可分发**；本镜像 100% 由开源组件构成，可以公开分发（见 [`BUILD-PROVENANCE.md`](BUILD-PROVENANCE.md)）。

## 取用方式

仓库里存的是 zstd 压缩版（GitHub 单文件上限 100 MiB，原图 111.53 MiB 放不下）。

```bash
# 1) 解压（需要 zstd：macOS `brew install zstd`，Ubuntu `apt install zstd`）
zstd -d installer.img.zst -o installer.img

# 2) 校验解压后的镜像（这一步不能跳过）
shasum -a 256 -c installer.img.sha256      # Linux 用 sha256sum -c
#   期望输出：installer.img: OK
```

如果只想确认压缩包本身没在传输中损坏：
```bash
shasum -a 256 -c installer.img.zst.sha256
```

## 指纹

| | 值 |
|---|---|
| 解压后大小 | 116,944,896 B（111.53 MiB） |
| 解压后 sha256 | `852fc4caa54212553f0899f30199af763a0f41f0ab1936f68f05f34a7349339a` |
| 压缩包大小 | 93,317,620 B（89.0 MiB） |
| 压缩包 sha256 | `9798964286138a1683313e4c7d37cd7cbbfd437f988db0cff329efc389595cd4` |

`installer.img.json` 是构建时产出的元数据（含内核 sha256 与 Gate D 判定结果）。

## 已验证 / 未验证

**已在构建机上实测通过**（不是推测）：

| 项 | 结果 |
|---|---|
| KMI 匹配 | `android16-6.12`（内核 6.12.52），与设备 KernelSU LKM 一致 |
| GBL 格式 | PE32+ / machine 0xAA64 / subsystem=10，经 `scripts/pack_bootimg.py:verify_aarch64_pe()` 确认 |
| 体积 | 111.53 MiB，在 GBL 的 100–256 MiB 窗口内 |
| 内嵌 initramfs | 1965 个条目，展开 246.7 MiB |
| busybox / f2fs-shrink / sgdisk / python3.11 | 均为 aarch64，**qemu 实测可执行** |
| 安装后端 | `installerd.py --list-steps` 在 qemu-aarch64 下跑通，**九步全部注册** |

**未验证（这正是本次要测的）**：GBL 实际加载、vendor `.ko` insmod 链（socinfo→wifi→display→touch）、面板点亮与触摸。

## 怎么开始

```bash
fastboot boot installer.img
```

就这一条命令。但**在按下之前**请先读 [`docs/INSTALLER_RUNBOOK.md`](../../docs/INSTALLER_RUNBOOK.md)——
尤其是「串口必须先接好」这一条：如果屏幕不亮，USB ACM 串口（115200）是唯一的信息来源，
开机前几秒的日志错过就没了。

验证失败时的回退路径是 [`docs/FIRST_TIME_INSTALL.md`](../../docs/FIRST_TIME_INSTALL.md)，
那是目前唯一经实机验证的安装方式。
