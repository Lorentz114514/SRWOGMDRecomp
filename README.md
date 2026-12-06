<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

# SRWOGMDRecomp

[中文说明 (README.zh-CN.md)](README.zh-CN.md)

**SRWOGMDRecomp** is a native Windows x64 PlayStation 4 recompilation / native compatibility port of ***Super Robot Wars OG: The Moon Dwellers*** (`超級機器人大戰OG 月之民`), built cleanly to the **RecompLauncher Format 1** BYOG (Bring Your Own Game) specification.

## Highlights
- **RecompLauncher Format 1 Ready**: Clean `{install}` / `{data}` isolation, atomic `build-stamp.json`, fast `keeps_copy: true` incremental updates, headless `--prepare` progress protocol, and Win32 Job Object worker lifecycle management.
- **Multi-Region Dump Compatibility**:
  - Primary tested target: **CUSA04712** (Hong Kong / Asia Traditional Chinese `v1.00` Base + `v1.01` Patch).
  - Also compatible with **CUSA04590** (Japan), **CUSA04713** (Asia English), and **CUSA04711** (Korea).
- **Zero-Tool BYOG Extraction**: Accepts PlayStation 4 `.pkg` packages (Base + optional v1.01 Update) or decrypted dump folders directly inside `SRWOGMDRecomp.exe --prepare` with streamed PFS/PFSC extraction.
- **Native PC Experience**:
  - Multi-language `F1` / `Insert` in-game overlay (`繁體中文`, `简体中文`, `日本語`, `한국어`, `English`).
  - Optional built-in `F1` cheats via universal AOB scanning across all supported regions (`Cheats/Enabled=false` and all codes OFF by default; credits: `allyzc`).
  - `F11` / `Alt+Enter` windowed ↔ borderless toggle, windowed cursor visibility, customizable multi-binding keyboard & mouse controls, and auto-detected PlayStation / Xbox / Switch prompts.

## Hotkeys
| Key / Combo | Action |
| :--- | :--- |
| **`Insert`** or **`R3 + L2`** | Open / close in-game settings overlay |
| **`F1`** | Jump directly to built-in Cheats tab |
| **`F2`** | Open / close built-in Walkthrough & SR Point Guide (ZH / EN / KO) |
| **`F11`** or **`Alt + Enter`** | Toggle Windowed / Borderless Fullscreen |
| **`F12`** | Capture PNG screenshot to `{data}/logs/` |

## Building from Source (MSYS2 CLANG64 on Windows x64)
```powershell
cmake -S gpu -B out/gpu -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build out/gpu --target ps4rt srwogmd-launcher -j 8
.\scripts\package-windows.ps1 -BuildDir out\gpu -OutDir dist
```
