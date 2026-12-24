# W9 · 上游 macOS 27.3 正式版 **26C62** 支持面探明

> **任务**：阶段 3A 外部依赖 **W9**（[PHASE2-PLAN.md](./PHASE2-PLAN.md) §3A 第 6 条）。**只调查，不改码。**  
> **调查时间**：2026-12-24 · 工人 A  
> **克隆路径**：`/Users/mac/Project/UniXNU`（`GuangYiDing/UniXNU`）、`/Users/mac/Project/onepluspad-2pro-macos`

---

## 执行摘要（三档结论）

| 对象 | 三档状态 | 一句话 |
|------|----------|--------|
| **GuangYiDing/UniXNU** 官方 profile `macos-27.3-26C62` | **无迹象** | 仅有 **`macos-27.3-26C5035r`**（Golden Gate **beta**）；全库 **`git grep 26C62` → 0** |
| **UniXNU/UniXNU** 组织上游 | **无迹象** | `profiles/os/` 下无 `*26C62*` 目录；GitHub issue 搜 `26C62` → **0** |
| **一加 Pad 2 Pro 设备仓**（参考路线） | **已有（设备侧迁移）** | **`90c912a6`** 完成 **26C5035r → 26C62** 锁与 ABI 重导；**不等于**上游 UniXNU 新 profile |
| **OPPO 公开仓当前目标版本** | **26C5035r（非 26C62）** | `pins/apple.lock.toml`、`board.toml`、`README*` 均钉 **Golden Gate `26C5035r`** |

**对阶段 3 启动时机的建议**（照方案门控）：在 **GuangYiDing/UniXNU 出现可构建的 `macos-27.3-26C62` profile**（或维护者书面等价承诺与 commit）之前，**3A「整线迁移」应等待 W9**；**W1 launch constraints**、**text_fixups 重定位器** 等可与上游并行的准备工作可在**独立实验分支**推进，但 **W2–W3（SHNGROOT / ABI JSON / apple.lock）依赖新 IPSW 与 profile，不得按 26C62 假设合入 main**。

---

## ① GuangYiDing/UniXNU（`/Users/mac/Project/UniXNU`）

### 命令与结果

```bash
git fetch --all   # 已执行
git rev-parse origin/opd2515   # → 15ed6ae（pipe2 钉扎相关，与 OS profile 无关）
git branch -ra                 # main, opd2515, docs/register-opd2515-guangyiding 等；无 *26C62*
git tag -l '*26C*'             # （空）
git log --all --oneline -i --grep='26C62'   # （空）
git log --all --oneline -i --grep='27.3'    # 多条 macOS 27.3 工作，均围绕 26C5035r / macosx target
git grep -i '26C62' origin/opd2515          # 无命中
git grep 'macos-27.3' origin/opd2515      # devices.toml / components.toml → macos-27.3-26C5035r
git ls-tree -r --name-only origin/main | rg 'profiles/os/macos'
```

### 现网 profile 树（`origin/main`）

| 路径 | 说明 |
|------|------|
| `profiles/os/macos-27.3-26C5035r/` | **唯一** macOS 27.3 完整 profile（`profile.toml`、`configs/macos.config`、xnu-12377 补丁系列） |
| `profiles/os/macos-27.3-26C62/` | **不存在** |
| `scripts/data/ioaccelerator-base-abi-26C5035r.json` | ABI 钉 **26C5035r** |

**历史锚点**：`1519ca8` — `feat: the macOS 27.3 profile and the macosx kernel target`（引入 **`macos-27.3-26C5035r`**，非 26C62）。

**W9 判定**：**无迹象** — 无分支/标签/提交/profile 目录指向 **26C62 正式版**。

---

## ② GitHub：UniXNU 组织与 GuangYiDing fork

| 查询 | 方式 | 结果 |
|------|------|------|
| `repo:GuangYiDing/UniXNU 26C62` issues | REST API | **total_count = 0** |
| `repo:UniXNU/UniXNU 26C62` issues | REST API | **total_count = 0** |
| `repo:UniXNU/UniXNU macos-27.3` issues | REST API | **74**（活跃 porting 讨论，如 **#422** opd2515 注册等） |
| `26C62 repo:GuangYiDing/UniXNU` code | REST API | **403 rate limit**（未拿到 code 索引；以本地 clone **`git grep`** 为准，已覆盖） |
| `gh` CLI | 本机 | **未安装** |

**说明**：匿名 API 已触发限流；issue 侧对 **26C62** 为零命中，与本地树一致。

---

## ③ 一加参考仓（`onepluspad-2pro-macos`）

一加在**设备仓**完成 **26C62 正式版**迁移（SoC **SM8750** / 集合 **mac17j**），可作为 **W2–W8 操作顺序**参考，**禁止**直拷板级/固件到 OPD2515。

| Commit | 说明 |
|--------|------|
| **`90c912a6`** | `macos: move to macOS 27.3 (26C62)` — 替换 Apple lock 中 **13 个 IPSW 成员**、desktop collection pin、**内核段地址**（`__PRELINK_TEXT` +1 页、`__TEXT_EXEC` +2 页，自 `__DATA_CONST` 起 **+0x4000 / +0xc000**）；**重导** AirLink/xHCI ABI（**vtable 布局不变，仅地址平移**） |
| **`a8490c70`** | `drivers: name 26C62 where the private layouts were checked` |
| **`1fc9d07a`** | `kernel: pass exec and the caller in launch constraint data`（**W1 同类**，一加已合） |
| **`43924be7`** | `release: 0.13.0`（文档/build 切到 **26C62**） |

**文件落点示例**：`abi-26C5035r-mac17j.json` → **`abi-26C62-mac17j.json`**；`docs/BUILD.md` 验收 `sw_vers` → **BuildVersion `26C62`**。

**与 UniXNU 关系**：一加走 **`pins/apple.lock.toml` + 本仓 ABI JSON** 路线；**未**要求上游存在名为 `macos-27.3-26C62` 的 UniXNU profile 目录（与 OPD 当前 **UniXNU `os_profile` 字符串** 模型不同，迁移时需对齐 PHASE2 **W3/W5**）。

**W9 参照结论**：一加证明 **「26C5035r → 26C62」可机械+ABI 重导**；OPPO 仍需 **自有** lock/SHNGROOT/ABI（**canoe / Mac17,x 与一加不同**）。

---

## ④ OPPO 公开仓当前声明的目标 macOS 版本

| 来源 | 声明 |
|------|------|
| **`pins/apple.lock.toml`** | `build = "26C5035r"`；`os_profile = "macos-27.3-26C5035r"`；文内写明 **独立于未来 26C62 迁移** |
| **`board/opd2515/board.toml`** | `os_profile = "macos-27.3-26C5035r"`；`text_fixups` 注释均指 **26C5035r** dyld 偏移 |
| **`README.md` / `README_EN.md`** | **macOS 27.3 Golden Gate `26C5035r`**；`build_shngroot.py` / IPSW 官方 **26C5035r** |
| **`releases/`** | 仅 **companion 套件** + **EFI** 模板；**不分发** 26C5035r/26C62 根镜像或 kernel（与 README 一致） |
| **`scripts/setup_build.sh`** | 钉 `GuangYiDing/UniXNU` **`opd2515`**（当前调查 tip **`15ed6ae`**）— profile 仍解析为 **26C5035r** 系 |

**OPPO 侧 W9**：工程目标仍为 **26C5035r beta**；**26C62 正式版未立项入 pin**。

---

## 阶段 3A 派工影响（对照 PHASE2 十工作项）

| 工作项 | W9 未满足时 |
|--------|-------------|
| **W9 自身** | 持续跟踪 UniXNU `profiles/os/macos-27.3-26C62` 或维护者 roadmap |
| **W1** launch constraints | **可先做**（一加 `1fc9d07a` 可参考）；不依赖 26C62 IPSW |
| **W2** SHNGROOT 三窗口 | **阻塞** — 需 **26C62** IPSW 与 digest（一加已换 lock） |
| **W3** ABI JSON 五份 | **阻塞** — 需 26C62 kernelcollection + `xhci-abi.py` 类核对 |
| **W4–W8** | 部分可预备（重定位器、版本号脚本）；**真值**依赖 W2/W3 |
| **W10** 存量迁移 | 保持「Data 可留、根盘重建」；**勿**对业主承诺 26C62 时间点 |

**纪律**：外部依赖不可控 → **整线等待**（方案原文）；避免在 **26C5035r** 生产线上半套 26C62 符号。

---

## 复现命令

```bash
UNI=/Users/mac/Project/UniXNU
git -C "$UNI" fetch --all
git -C "$UNI" branch -ra
git -C "$UNI" log --all --oneline -i --grep=26C62
git -C "$UNI" grep -i 26C62 origin/opd2515
git -C "$UNI" ls-tree -r --name-only origin/main | rg 'profiles/os/macos'

OP=/Users/mac/Project/onepluspad-2pro-macos
git -C "$OP" show 90c912a6 --stat

# API（无 token 可能限流）
curl -sS 'https://api.github.com/search/issues?q=repo:GuangYiDing/UniXNU+26C62'
```

---

*关联：[ORIGIN-DIVERGENCE.md](./ORIGIN-DIVERGENCE.md)、[ONEPLUS-PORT-CANDIDATES.md](./ONEPLUS-PORT-CANDIDATES.md)、`pins/apple.lock.toml`。*