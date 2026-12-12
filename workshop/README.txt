StarveJIT v1.1.2 — Installation Guide / 安装说明
========================================================================

[中文说明]
本模组包含适用于《饥荒联机版》（Build 765779，64位）的原生加速文件：

1. Windows 客户端 / 自建房 / 专用服：
   - 安装：双击运行 install_windows.bat
   - 卸载：双击运行 uninstall_windows.bat
   - （手动方式：将 bin64\dbghelp.dll 复制到游戏根目录的 bin64\ 文件夹）

2. Linux / Steam Deck (Proton) 客户端：
   - 安装：终端运行 ./install_proton.sh
   - 卸载：终端运行 ./uninstall_proton.sh

3. Linux x86-64 专用服务器：
   - 使用 ./linux64/starvejit-dst-launch <服务器可执行文件路径> [参数...]
   - 或设置 LD_PRELOAD="<本目录>/linux64/libstarvejit_dst.so"

------------------------------------------------------------------------

[English]
This mod bundles StarveJIT native binaries for Don't Starve Together
(Build 765779, 64-bit):

1. Windows Client / Self-Hosted / Dedicated Server:
   - Install:   Double-click install_windows.bat
   - Uninstall: Double-click uninstall_windows.bat
   - (Manual: copy bin64\dbghelp.dll into <DST>\bin64\)

2. Linux / Steam Deck (Proton):
   - Install:   ./install_proton.sh
   - Uninstall: ./uninstall_proton.sh

3. Linux x86-64 Dedicated Server:
   - Run: ./linux64/starvejit-dst-launch <path-to-server-bin> [args...]
   - Or:  LD_PRELOAD="<this-dir>/linux64/libstarvejit_dst.so"

GitHub: https://github.com/f1sherb0y/StarveJIT
License: MIT
