<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

# SRWOGMDRecomp —《超级机器人大战OG：月之民》原生 PC 移植版

[English README](README.md)

**SRWOGMDRecomp** 是 PS4 平台独占战棋作品《超级机器人大战OG：月之民》（*Super Robot Wars OG: The Moon Dwellers*）的 Windows x64 原生静态重编译与系统垫片移植工程，完整遵循 **RecompLauncher Format 1** 零资产（BYOG）规范。

## 核心特性
- **严格零版权资产（BYOG）**：代码库与发行包不包含任何原版游戏文件或密钥；首次安装由玩家自备正版转储 `.pkg`（支持底包 + 1.01 更新补丁）或已解密文件夹，通过流式解包完成本地准备。
- **地区版本支持**：
  - 主力实机验证：**`CUSA04712`**（港版繁体中文 v1.00 + 1.01 补丁）。
  - 同步兼容：**`CUSA04590`**（日版）、**`CUSA04713`**（亚版英文）、**`CUSA04711`**（韩版）。
- **`{install}` 与 `{data}` 严格分离**：安装目录完全只读；存档、缓存、日志与 `settings.ini` 持久化在 `{data}`，支持 `keeps_copy: true` 秒级增量更新与 `RECOMPLAUNCHER=1` 规范。
- **PC 原生化交互**：
  - 按 **`F1`** 直接呼出/切换多语言内嵌修改器（繁體中文 / 简体中文 / 日本語 / 한국어 / English），默认总开关及所有作弊项均为关闭（金手指原作者致谢：`allyzc`）。
  - 按 **`F2`** 直接呼出/关闭内置攻略页（全 47 话 SR 点条件、三大路线分歧与结局说明、全隐藏机体/武器/芯片清单，支持中 / 英 / 韩三语实时切换与关键词搜索）。
  - 按 **`Insert`**（或手柄 `R3+L2`）打开全能画质/手柄菜单，**`F11` / `Alt+Enter`** 切换窗口与无边框全屏，窗口模式下保留系统鼠标便于拖拽窗口，**`F12`** 截图至 `{data}/logs/`。

## 快捷键说明
| 按键 | 功能 |
| :--- | :--- |
| **`Insert`** / **`R3 + L2`** | 打开/关闭悬浮设置菜单 |
| **`F1`** | 直达内建修改器页签 |
| **`F11`** / **`Alt + Enter`** | 切换窗口 / 无边框全屏 |
| **`F12`** | 保存当前画面截图到 `{data}/logs/` |
