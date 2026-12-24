# installer.img 构建溯源与源码获取

本文件记录 `installer.img` 中每一个组件的确切来源，用途有二：
一是让这个二进制可复现，二是履行 **GPL-2.0 / LGPL 对"分发二进制必须提供对应源码"的要求**。

本镜像不含任何专有组件。含专有内容的 `boot.img` 永远不随本仓库分发
（见仓库根 `THIRD_PARTY_NOTICES.md` §6 与 `docs/BUILD_FROM_SOURCE.md`）。

## 构建环境

| 项 | 值 |
|---|---|
| 构建日期 | 2026-12-24 |
| 构建主机 | Ubuntu 24.04.5 LTS, x86_64 |
| 交叉工具链 | `aarch64-linux-gnu-gcc` 13.3.0（Ubuntu 13.3.0-6ubuntu2~24.04.2） |
| 构建命令 | `installer/build/installer-build`（各 stage 见 `installer/build/`） |
| 产物 sha256 | `852fc4caa54212553f0899f30199af763a0f41f0ab1936f68f05f34a7349339a` |

## 内核（GPL-2.0-only）

| 项 | 值 |
|---|---|
| 来源 | `https://github.com/aosp-mirror/kernel_common`（AOSP common 官方 GitHub 镜像） |
| 分支 | `android16-6.12` |
| 构建时 HEAD | `105b5745f`（`UPSTREAM: crypto: essiv - Check ssize for decryption and in-place encryption`） |
| 版本 | 6.12.52 |
| 基线配置 | `arch/arm64/configs/gki_defconfig` |
| 增量配置 | `installer/build/fragments/installer.config.fragment`（本仓内，可审阅） |
| 内置 cmdline | `installer/build/fragments/cmdline.txt` |

> 为何用 GitHub 镜像而非 `android.googlesource.com`：后者在构建所用网络下不可达
> （443 连接超时）。两者内容等价，镜像由 AOSP 官方维护。

复现方式：
```bash
git clone --depth 1 -b android16-6.12 https://github.com/aosp-mirror/kernel_common.git linux
# 然后 installer/build/gki.py 会执行 gki_defconfig + 上述 fragment 合并 + make Image
```

## 用户态组件

所有条目的 sha256 与下载地址锁定在 **`installer/pins/sources.pins`**（本仓内），
格式为 `<sha256> <bytes> <filename>`，下载地址写在同文件的 `# url` 注释行。

| 组件 | 版本 | 许可证 | 形态 |
|---|---|---|---|
| BusyBox | 1.36.1 | GPL-2.0-only | 由源码交叉编译为静态二进制 |
| f2fs-shrink | UniXNU @ `3af18800f86683b054043c6ef3f87f511f7dd3d2` | 见 UniXNU 仓库 | 由 `f2fs-shrink.c` 交叉编译 |
| gpt.py | UniXNU @ 同上 commit | 见 UniXNU 仓库 | 纯 Python，原样打包 |
| gptfdisk / sgdisk | 1.0.10 | GPL-2.0 | Ubuntu ports arm64 预编译包 `gdisk_1.0.10-1build1_arm64.deb` |
| CPython | 3.11.18（python-build-standalone `20261215`） | PSF-2.0 | 预编译 aarch64，已裁去 test/idlelib/tkinter/静态库 |
| blacktop/ipsw | 3.1.763 | MIT | 预编译 aarch64 静态二进制 |
| glibc 运行时 | 2.39（Ubuntu 24.04 交叉 sysroot） | LGPL-2.1+ | `ld-linux-aarch64.so.1` 与 libc/m/dl/pthread/util/rt/resolv |
| libgcc_s | GCC 13.3.0 | GPL-2.0 + GCC Runtime Library Exception | 交叉 sysroot |
| libstdc++ | GCC 14.2.0 | GPL-3.0 + GCC Runtime Library Exception | Ubuntu ports arm64 |
| libuuid | util-linux 2.42.4 | BSD-3-Clause | Ubuntu ports arm64 |
| libpopt | 1.19 | MIT | Ubuntu ports arm64 |

Ubuntu ports 预编译包的对应源码可从 Ubuntu 官方获取：
```bash
apt-get source gdisk util-linux popt gcc-14
# 或 https://launchpad.net/ubuntu/+source/<pkg>
```

## 本仓自有组件

以下来自本仓库，许可证见各文件头的 SPDX 标识：

- `installer/backend/`（安装后端，九步状态机）
- `installer/proto/`（UI↔后端 NDJSON 协议）
- `installer/build/initramfs/init`（PID 1）
- `scripts/` 中经 `installer/build/initramfs/manifest.txt` 打包进 `/opt/scripts/` 的脚本

## 如何复现这个二进制

```bash
# 需要：Linux x86_64、aarch64 交叉工具链、qemu-user-static、约 10 GB 磁盘
python3 installer/build/installer-build --check-pins-only   # 先验证 pins 完整
python3 installer/build/installer-build --stage fetch       # 按 pins 下载并校验
# 其余 stage 见 installer/build/installer_build.py 的 --stage 列表
```

注意：构建**不是逐位可复现的**——内核构建会嵌入时间戳与构建主机信息。
要核对的是功能等价性与各输入组件的 sha256（均已锁定在 `sources.pins`）。
