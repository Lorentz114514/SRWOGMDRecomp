# Credits & Third-Party Licenses

## Project License
- **SRWOGMDRecomp**: Native PC port of *Super Robot Wars OG: The Moon Dwellers* (`CUSA04712` / `CUSA04590` / `CUSA04713`) licensed under **GPL-2.0-or-later** (`LICENSE`).
- **Zero Copyrighted Assets**: This repository contains zero Sony/Bandai Namco assets, firmware, keys, game archives, or binaries. Users supply their own legally dumped PlayStation 4 game copy (`--prepare` / BYOG).

## Core Upstream & Open-Source Components
- **shadPS4 Emulator Project**: Derived Vulkan GCN GPU / Shader Recompiler (`gpu/shadps4`), licensed under **GPL-2.0-or-later**.
- **SDL3**: Windowing, multi-device gamepad hot-plug, keyboard/mouse input, and rumble.
- **Dear ImGui**: In-game `F1` / `Insert` overlay interface.
- **FFmpeg (`libavcodec`, `libswscale`, `libavutil`)**: `libSceVideodec` H.264 movie decoding.
- **miniz**: Streamed PKG / PFSC archive decompression in the BYOG preparer.
- **Zydis**: x86-64 ISA inspection and instruction-set compatibility rewriting.
- **xxHash**: High-speed archive indexing and integrity hashing.

## Built-in Cheat Table Attribution (`CUSA04712 v1.01`)
- Built-in optional code cheats for `CUSA04712` v1.01 (HK/Asia Traditional Chinese) are adapted with gratitude from cheat author **allyzc** (disabled by default in both `Cheats/Enabled=false` and every session's initial cheat state).
