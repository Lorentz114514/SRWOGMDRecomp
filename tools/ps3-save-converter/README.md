# PS3 存档互换工具（OGMD Save Converter）

「超级机器人大战 OG 月之民」PS3（RPCS3）与 PS4（SRWOGMDRecomp）存档双向互换的辅助工具。

## 限制与适用范围（重要）

1. **社区贡献辅助工具，仅适用本作**：目前仅在 `BLJS10335`（PS3 / RPCS3）↔ `CUSA04712`（SRWOGMDRecomp）之间验证。
2. **目前为 Windows 专用**：依赖系统命令 `tasklist` 检测游戏 / 模拟器是否在运行。
3. **`PS4/recomp → PS3` 方向尚未在 RPCS3 中实机加载验证**，请自行确认可用性后再覆盖原始存档。

## 特性

- 只搬运已解密的明文 SAV 数据文件，**不做任何加密、签名或重签**。
- 两侧数据文件结构一致，互换 = 复制数据文件 + 同步元数据：
  - PS3 侧：`PARAM.SFO` 的 `DETAIL` 字段（定长池 1024 字节）；
  - PS4 侧：`param.bin` 固定偏移（`detail` 在 `0x100` 起 1024 字节，`mtime` 在 `0x508` 起 `int64_t`）。
- 支持系统槽与剧情槽；简繁字段名与常见用字自动互换。
- 写入前自动备份到**用户临时目录**下的 `ogmd_save_converter_backups\`，同一秒重复执行会自动追加序号。
- 游戏（`srwogmd_runtime.exe`）运行中拒绝操作；写回 PS3 侧前额外检查 RPCS3（`rpcs3.exe`）是否在运行。
- 缺少 `SYS` 模板时会直接生成 1328 字节（`0x530`）的空 `param.bin`；recomp `v1.2.5` 的存档界面已兼容缺失 `icon0.png`。

## 使用

1. 需要 Python 3.8+（仅使用标准库：`tkinter`、`struct`、`shutil`、`subprocess`）。
2. 运行：

   ```bat
   python ogmd_save_converter.py
   ```

3. 首次启动会尝试自动探测常见的 RPCS3 / recomp 安装位置；探测不到时点「浏览…」手动选择：
   - PS3 侧：`dev_hdd0\home\<用户ID>\savedata\BLJS10335_OMI-SYS`（或 `BLJS10335_OMI-SCN*`）
   - PS4 侧：`recompdata\saves\<槽号>\CUSA04712\SAVEDATA-OMI-SYS`
4. 选择槽位与方向（`PS3 → PS4` / `PS4 → PS3`），执行前请确认游戏与 RPCS3 均已退出。

## 说明

- 请勿把 PyInstaller 打包的 `.exe` 提交到仓库（`tools/` 目录已被打包脚本排除，也不会进入 RecompLauncher 主 Release zip）。
- 存档目录结构细节可参考本仓库 `src/runtime_savedata.c` 中的 `struct Param`（`sizeof == 1328`，字段 `title[128]`、`subtitle[128]`、`detail[1024]`、`user_param`、`pad`、`mtime`、`reserved[32]`）。

## 许可证

GNU General Public License v2.0（GPL-2.0），详见仓库根目录 `LICENSE`。

作者：zukawei（社区贡献者）
