# OPD2515 平板端自助安装环境（installer.img）

本目录是平板端自助安装环境子项目：GKI EFI-stub 内核 + 内嵌 initramfs，经 fastboot boot 临时启动，在触屏上完成全部装机；installer 自驻留 ESP 后，升级/重装/恢复全程免电脑。运行环境为 BusyBox + Python 3.11 标准库，禁止第三方 Python 依赖。

| 目录 | 职责 |
|---|---|
| installer/proto/ | UI↔后端 NDJSON 协议与 state.json schema（共享契约，修改需全员评审） |
| installer/backend/ | Python 步骤状态机后端（installerd） |
| installer/build/ | installer.img 构建系统（GKI 重建+initramfs 组装+EFI 打包） |
| installer/pins/ | 可复现构建的版本锁定 |
| installer/net/ | 分块断点下载器与 GitHub Device Flow |
| installer/ui/ | LVGL 9 触控界面（C，静态链接） |

测试统一放 tests/test_installer_*.py，经 scripts/preflight_audit.py Gate C 注册表接入 CI。