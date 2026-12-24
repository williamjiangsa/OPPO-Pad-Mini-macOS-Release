# OPD2515 平板端自助安装指南（installer.img）

> 状态：开发中。本文描述 installer.img 落地后的目标流程；标注【待真机验证】的条目尚未在实机确认。
>
> 要**实际执行**真机验证，请用 [docs/INSTALLER_RUNBOOK.md](INSTALLER_RUNBOOK.md)——那是一份可直接交给 AI 执行的作业手册，含逐条命令、判读标准与失败处置。

## 准备工作

- 解锁 Bootloader 并 Root（流程不变，见 docs/UNLOCK_AND_ROOT_GUIDE.md）
- 电脑上仅需执行一条命令：`fastboot boot installer.img`
- 可选：准备你自己的 boot.img（私有 CI 产物或本地构建，见 docs/BUILD_FROM_SOURCE.md）——boot.img 含不可分发内容，永远不随 installer 分发

## 首次安装流程（平板触屏完成）

1. check：机型/解锁状态/容量前置检查
2. probe：f2fs 离线探测，空间不足时提示回 Android 清理或选择清空 Android 数据
3. gpt：收缩 userdata 并新建 p16 unixnu 与 p17 unixnu_esp 分区
4. esp：格式化 ESP，写入原厂 GPT 备份与安装状态 state.json
5. shngroot：连接 WiFi，从 Apple CDN 流式下载解密并直写 p16（六个 SHA-256 pin 强校验）
6. firmware：从本机 vendor/odm/persist 分区提取 7 个厂商固件暂存 ESP（一个字节都不经网络分发）
7. payload：导入你的 boot.img（GitHub 登录拉取私有 CI 产物 / USB-OTG U盘 / 跳过）
8. selfimage：installer 自驻留 ESP，新增“安装与更新”启动菜单项
9. boot：写入含一次性 data-reset=1 的启动项并重启进 macOS

## 后续升级 / 重装 / 恢复（完全免电脑）

- 升级：启动菜单进入“安装与更新”，走 OTA 同源的 Ed25519 manifest 校验链
- 重装 macOS：同一入口重跑 shngroot/payload 步骤，ESP 上的 state.json 支持断点续装
- 恢复 Android：从 ESP 保留的首份原厂 GPT/boot 备份回写

## 故障恢复

- 任何步骤失败：重新 `fastboot boot installer.img`（或从 ESP 启动菜单进入），自动读取 state.json 从断点继续
- GPT 写入前完全无状态：第一次破坏性写入之前，直接重启即可无痕退出

## 待真机验证项

- 【待真机验证】GBL 能否 fastboot boot EFI-stub GKI Image（整个方案的生死闸）
- 【待真机验证】本机 vendor 模块 insmod 链：socinfo → WiFi(WCN7750) → DRM display → touch
- 【待真机验证】p16 分区 Type GUID 实测确认
- 【待真机验证】CONFIG_CMDLINE 与 GBL 传参的交互行为

开发者文档见 installer/README.md 与 installer/proto/PROTOCOL.md。