<p align="center">
  <img src="docs/logo.png" width="128" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  <b>简体中文</b> ｜ <a href="README.en.md"><b>English Documentation</b></a>
</p>

<p align="center">
  用于《饥荒联机版》（Don't Starve Together）的性能优化引擎，主打高帧率与模组兼容性。<br/>
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam 创意工坊</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">下载发布版</a> ·
  <a href="https://www.bilibili.com/video/BV1GSyPzhEdj/">Bilibili 视频</a> ·
  <a href="CHANGELOG.md">更新日志</a>
</p>

**StarveJIT v1.3.4** 支持 64 位 DST **770015、768999、768736、768513、765779**。启动时自动匹配游戏版本。Windows 客户端、自建房、Windows 专用服务器及 Linux / Steam Deck 的 Proton 客户端使用 Windows 包。原生 Linux 专用服务器使用 Linux 包。

联机时，客户端和服务端仍需使用相同的游戏版本。遇到未适配版本时，游戏沿用原版 Lua 运行时。

## 性能对比

<p align="center">
  <img src="workshop/media/stress1500_compare.gif" width="540" alt="原版 3.0 TPS 与 StarveJIT 31.7 TPS 实机对比" />
</p>

同屏常驻 1,504 个持续活跃实体（781 只多阵营无敌混战生物、50 座持续开火的眼球炮塔、38 台供电运行的投石机、375 只高频移动生物、50 座龙蝇火炉及浆果丛/花丛；无灭火、无冰冻、零减员）。生成后预热 10 秒，连续采集 20 秒纯稳态数据，同脚本各测 3 轮取中位数：

| 指标 | 原版 | HyperCore | DontStarveLuaJIT2 | StarveJIT |
| --- | --- | --- | --- | --- |
| 服务端帧率 (TPS) | 3.0 FPS | 3.4 FPS | 4.3 FPS | **31.7 FPS** |
| 服务端平均帧耗时 | 332.7 ms | 295.6 ms | 233.8 ms | **31.6 ms** |
| 服务端 P99 耗时 | 378.8 ms | 364.0 ms | 332.4 ms | **45.8 ms** |
| 服务端峰值耗时 | 1000.0 ms | 765.3 ms | 365.8 ms | **49.2 ms** |
| 服务端 >100ms 帧占比 | 100% (61/61) | 100% (69/69) | 100% (87/87) | **0% (0/640)** |
| 客户端平均帧率 | 45.9 FPS | 36.8 FPS | 45.5 FPS | **49.3 FPS** |
| 客户端 P99 / 峰值耗时 | 33.7 / 46.1 ms | 42.0 / 53.1 ms | 32.7 / 38.9 ms | **27.2 / 29.5 ms** |

测试平台：**天选 Air 2025（ASUS TUF Gaming A14）**｜CPU：AMD Ryzen AI 9 HX 370｜内存：32 GB｜显卡：NVIDIA GeForce RTX 4060 Laptop GPU（8 GB）。

对比版本：原版 DST（Build 765779）、HyperCore Server v1.6.0-beta6 + HyperSmooth Pro v3.0.0、DontStarveLuaJIT2 v3.6.1、StarveJIT v1.0.0（均为默认配置）。

## 兼容性

- **高刷帧率解锁与原生 C++ 动画补帧**：客户端内置帧率上限解锁（支持跟随显示器垂直同步、模组菜单预设 75~240 帧、环境变量/接口显式 30~1000 帧及无上限，60 帧为原版默认，保持 30Hz 世界逻辑不变）与原生 C++ 骨骼/图层子帧动画补帧，可在模组配置页一键调整。
- **加密与大型模组**：无需额外配置即可加载加密/混淆模组与超大型模组，实测可正常运行《岛屿冒险》《登仙》《能力勋章》《璇儿》《热带体验》《行为排队》《连锁采集》等模组（[查看已测试支持的加密模组清单](docs/encrypted-mods.md)）。
- **DontStarveLuaJIT2 插件生态兼容**：客户端默认支持常见 LuaJIT 插件（如《快速加载》《中文输入法兼容》《DST动画补帧》《FmodLimit》等，专服默认关闭；可通过 `STARVEJIT_DST_PLUGINS=0|1` 控制）。
- **存档与世界生成**：与原版保持一致，随时安装或卸载均不影响已有存档。
- **联机与自建房**：纯客户端伴生模组，队友无需订阅；单次安装同时加速客户端与本地自建房（地上 + 洞穴）。
- **无侵入与版本回退**：不修改游戏本体文件；游戏更新后若暂未适配，会自动跳过并回退至原版运行。

## 安装与卸载

> **故障上报说明**：故障上报默认开启。游戏或专服发生故障时，会向 Sentry 发送未经隐私过滤的日志、Lua 局部变量、模组、硬件、运行数据，以及 Windows / Proton 小型转储或 Linux 调用栈（可能包含聊天、个人信息和内存片段）。关闭可设置 `STARVEJIT_REPORTS=0`（Proton 启动选项使用 `STARVEJIT_REPORTS=0 %command%`）。详见 [上报内容、离线缓存和关闭方法](docs/windows-crash-reporting.md)。
>
> **版本更新提示**：Steam 更新创意工坊文件后不会自动替换游戏目录内的引擎文件；每次更新只需**退出游戏或专服后重新运行一次安装脚本**即可原地覆盖更新，无需先卸载。

| 平台 \ 角色 | 客户端（含游戏内自建房地上 + 洞穴） | 独立专用服务器（Dedicated Server） |
| --- | --- | --- |
| **Windows (64-bit)** | [1. Windows 客户端](#1-windows-客户端含本地自建房)（`StarveJIT-*-win64-dst.zip` / 创意工坊） | [2. Windows 专用服务器](#2-windows-专用服务器)（`StarveJIT-*-win64-dst.zip` / 创意工坊） |
| **Linux / Steam Deck (64-bit)** | [3. Linux 客户端 (Proton)](#3-linux--steam-deck-客户端proton含本地自建房)（`StarveJIT-*-win64-dst.zip` / 创意工坊） | [4. Linux 专用服务器](#4-linux-专用服务器)（`StarveJIT-*-linux-x64-dst-server.tar.gz`） |

---

### 1. Windows 客户端（含本地自建房）

单次安装同时加速 64 位客户端与游戏内创建的自建房（地上 + 洞穴）。

- **安装 / 更新**（请先关闭正在运行的游戏及同机所有 Windows 专服分片进程，任选一种——**方式 1、2 自动识别游戏目录，无需自己找路径**）：
  1. **PowerShell 一行命令（推荐，免找目录、免解压）**：按 `Win + X` 打开「终端 / PowerShell」，粘贴回车（若已订阅 [StarveJIT 创意工坊](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361) 会直接复用本地工坊文件，否则自动拉取最新版并校验 SHA-256）：
     ```powershell
     irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
     ```
     - **国内免连 GitHub 离线一键命令**（若执行上方在线命令提示 `无法连接到远程服务器`，先在 Steam 订阅本模组等待下载完成，再粘贴以下本地命令回车，全程不访问 GitHub）：
       ```powershell
       $s=(gp 'HKCU:\Software\Valve\Steam' -EA 0).SteamPath;$p=@($s)+([regex]::Matches(""+(gc -Raw -Encoding UTF8 "$s/steamapps/libraryfolders.vdf" -EA 0),'"path"\s+"([^"]+)"')|%{$_.Groups[1].Value-replace'\\\\','\'})|?{$_}|%{"$_\steamapps\workshop\content\322330\3853257361\install_windows.bat"}|?{Test-Path -LiteralPath $_}|select -First 1;if($p){& $p}else{"请先在 Steam 订阅 StarveJIT 创意工坊并等待下载完成"}
       ```
     *（范围说明：不带参数的在线一行命令会同时更新本机检测到的**所有** 64 位《饥荒联机版》客户端与 Windows 专用服务器目录，执行前请关闭全部相关进程；若只想更新单个指定目录，请改用：`& ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -DstDir "C:\你的游戏目录"`。）*
  2. **下载压缩包双击即装（免找目录，单次仅更新一个目标）**：从 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) 下载 `StarveJIT-*-win64-dst.zip`，**完整解压到桌面或任意位置**，直接双击 **`install_windows.bat`**（自动跨盘扫描 Steam 库并优先安装到客户端）。
  3. **从 Steam 快捷打开工坊目录安装（纯鼠标操作）**：订阅 [StarveJIT 创意工坊](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361) 下载完成后，在 Steam 库右键 **《Don't Starve Together》→ 管理 → 浏览本地文件**，点击资源管理器上方地址栏中的 **`steamapps`** 退回上级，依次进入 **`workshop\content\322330\3853257361\`**，双击 **`install_windows.bat`**。（若采用纯手动复制：请先备份目标 `<游戏根目录>\bin64\` 中原有的 `dbghelp.dll`（如有），再将 `bin64\` 下的 `dbghelp.dll` 及 `StarveJIT\` 中的 `StarveJITReporter.exe`、`dsn.txt`、`reporter.version` 复制过去。）
  - 安装后启动 64 位游戏并启用伴生模组，即可在主菜单右下角确认引擎状态。
- **卸载**：
  - **通过脚本安装的用户**：请退出游戏（及同机受影响的专服进程），运行对应的卸载脚本以自动恢复备份的 `dbghelp.dll.bak` 并保留无关文件——双击 **`uninstall_windows.bat`**，或在 PowerShell 执行 `& ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall`（仅卸载单个目录可追加 `-DstDir "C:\你的游戏目录"`）。
  - **纯手动复制安装的用户**：退出游戏后，仅移除当初手动复制到 `<游戏根目录>\bin64\` 的 `dbghelp.dll` 及 `StarveJIT\` 内的那三个上报程序文件，并恢复此前自行备份的原 `dbghelp.dll`（请勿整目录强删包含其他无关文件的文件夹）。
- **故障诊断与杀软误报**：若安装或启动失败，可双击 `diagnose_windows.bat` 上传诊断报告并获取诊断编号（仅本地保存请运行 `diagnose_windows.bat --no-upload`）。部分杀毒软件可能对未签名代理 `dbghelp.dll` 误报，可核对发布页 SHA-256 后添加信任，或从源码自行编译。

---

### 2. Windows 专用服务器

Windows 64 位独立专服（`dontstarve_dedicated_server_nullrenderer_x64.exe`）与客户端共用同一份 Windows 安装包（`StarveJIT-*-win64-dst.zip` 或工坊目录 `3853257361\bin64\`）。

- **安装 / 更新**（先关闭所有 Master / Caves 专服进程）：
  - **脚本指定目录安装（推荐，自动备份已有 DLL）**：直接将 `<专服根目录>` 文件夹**拖拽到 `install_windows.bat` 图标上**，或在终端执行：
    ```bat
    install_windows.bat "C:\你的专服目录"
    ```
    *（注：当同一台电脑同时装有客户端与专服时，直接双击无参数的 `install_windows.bat` 默认仅安装到客户端；而在线 PowerShell 一行命令默认同时更新所有检测到的客户端与专服，亦可通过 `-DstDir "C:\你的专服目录"` 仅更新指定专服。）*
  - **手动复制（适用于无脚本环境的面板专服）**：复制前若 `<专服根目录>\bin64\` 已存在其他 `dbghelp.dll` 请先自行备份，再从 `StarveJIT-*-win64-dst.zip`（或工坊 `3853257361\bin64\`）将 **`dbghelp.dll`** 及 **`StarveJIT\`** 下的三个上报文件复制到 `<专服根目录>\bin64\`（与 `dontstarve_dedicated_server_nullrenderer_x64.exe` 同目录）。
- **卸载**：关闭专服后，若由脚本安装请将 `<专服根目录>` 拖到 `uninstall_windows.bat` 上（或执行 `uninstall_windows.bat "C:\你的专服目录"`）以自动恢复备份文件；仅在当初纯手动复制时才手动移除所复制的文件并恢复原备份（请勿盲目整目录删除其他无关文件）。

---

### 3. Linux / Steam Deck 客户端（Proton，含本地自建房）

Linux 与 Steam Deck 客户端通过 Steam Proton 运行 64 位 Windows 版《饥荒联机版》，需要 `bash` 与 `python3`（3.8+）。**首次安装前请先用 Proton 启动一次 64 位游戏并退出**，以生成 Wine 前缀配置（`compatdata/322330/pfx/user.reg`）。

- **安装 / 更新**（先退出游戏，任选一种方式）：
  1. **一行命令（免找目录，仅安装 Proton 客户端；若已订阅工坊会优先直接复用本地工坊文件）**：
     ```bash
     curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --proton
     ```
  2. **压缩包或创意工坊本地脚本**：解压 `StarveJIT-*-win64-dst.zip` 到任意目录，或在 Steam 库右键游戏 → **管理 → 浏览本地文件** 后退回上级 `steamapps/workshop/content/322330/3853257361/`，运行：
     ```bash
     bash install_proton.sh
     ```
     启动 64 位游戏并开启伴生模组即可在主菜单确认状态。
- **卸载**：退出游戏后运行 `bash uninstall_proton.sh`，或执行：
  ```bash
  curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --proton --uninstall
  ```
  *（卸载会自动恢复原 DLL 与 Wine 注册表项；若曾手动在 Steam 启动选项添加过 `WINEDLLOVERRIDES="dbghelp=n,b"`，请一并移除。）*

<details>
<summary>Linux 客户端进阶：多 Steam 库、手动指定路径与预览 (--dry-run)</summary>

脚本会读取 Steam 库清单并优先匹配游戏所在库下的 `compatdata/322330/pfx/user.reg`。存在多个库时可在终端交互选择，或加 `--gui` 调用 Zenity / KDialog，也可手动指定路径或只预览不写入：

```bash
bash install_proton.sh --dry-run
bash install_proton.sh --dst-dir "/path/to/Don't Starve Together" --compat-dir "/path/to/steamapps/compatdata/322330"
```
</details>

---

### 4. Linux 专用服务器

原生 Linux x86-64 专用服务器（`dontstarve_dedicated_server_nullrenderer_x64`）通过 `LD_PRELOAD` 注入 `libstarvejit_dst.so`。

- **安装与启动**（任选一种方式）：
  1. **解压即用（推荐 SteamCMD / 容器 / 面板服）**：从 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) 下载并解压 `StarveJIT-*-linux-x64-dst-server.tar.gz`，在专服启动命令前加上 `starvejit-dst-launch` 或 `LD_PRELOAD`：
     ```bash
     ./starvejit-dst-launch "/path/to/dontstarve_dedicated_server_nullrenderer_x64" -cluster Cluster_1 -shard Master
     # 或直接使用 LD_PRELOAD：
     LD_PRELOAD="/path/to/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 -cluster Cluster_1 -shard Master
     ```
  2. **安装到 `~/.local/share/StarveJIT`**：
     ```bash
     # 在线一行安装（仅处理 Linux 专服；SteamCMD 自定义目录可追加 --server-dir "/path/to/server"）
     curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --server
     # 或在专服包 / 工坊目录下运行本地脚本：
     bash install_linux.sh --server
     ```
     随后使用终端输出的封装命令启动 Master / Caves 各分片。
- **更新**：关闭专服进程后，覆盖解压新版文件或重新运行一次上述安装命令，再重启专服。
- **卸载**：移除启动脚本中的 `starvejit-dst-launch` / `LD_PRELOAD` 前缀即可恢复原版；若安装到了 `~/.local/share/StarveJIT`，可运行 `bash install_linux.sh --server --uninstall`（或在线命令末尾加 `--server --uninstall`）清理文件。

<details>
<summary>从源码构建与常用环境变量</summary>

依赖：`gcc`、`make`、`python3`（交叉编译 Windows 需 `x86_64-w64-mingw32-gcc`）。

```bash
make            # 构建 Linux 引擎库
make dst        # 构建 Linux DST 专用服注入库
make dst-win64  # 交叉编译 Windows dbghelp.dll 与安装脚本
make test       # 运行自动化测试套件
```

常用调试环境变量（Windows / Linux 通用，完整列表见 [docs/env-vars.md](docs/env-vars.md)）：
- `STARVEJIT_DST_DISABLE=1`：临时跳过注入，直接以原版运行
- `STARVEJIT_DST_JIT=0`：关闭 JIT 编译器，仅使用解释器模式
- `STARVEJIT_DST_CLIENT_FPS=<mode>`：客户端目标帧率覆盖（`60` 原版默认 / `auto` / `30..1000` / `uncapped`）
- `STARVEJIT_DST_ANIM_TWEEN=auto|on|off`：客户端原生 C++ 子帧动画补帧开关
- `STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1`：在 Windows 或 Proton 客户端试用动画网格缓存（默认关闭）
- `STARVEJIT_REPORTS=0`：关闭本进程故障上报（开发与实机测试务必开启）

开发者与协作文档：[AGENTS.md](AGENTS.md)（架构图、避坑守则与测试矩阵）· [REQUIREMENTS.md](REQUIREMENTS.md) · [docs/updating-dst-build.md](docs/updating-dst-build.md) · [docs/windows-crash-reporting.md](docs/windows-crash-reporting.md)

</details>

## 开源协议与致谢

本项目基于 [MIT License](LICENSE) 开源，基于 [LuaJIT 2.1](https://luajit.org/) 构建（上游版权见 [vm/COPYRIGHT](vm/COPYRIGHT)），自动化实机测试由 [dst-debugger](https://github.com/f1sherb0y/dst-debugger) 驱动。特别感谢代码贡献者 [Noctice（亚丹）](https://github.com/Noctice)（[Steam](https://steamcommunity.com/profiles/76561199024158991) · [Bilibili](https://space.bilibili.com/433998558)，动画网格缓存与多纹理渲染合批 [#3](https://github.com/f1sherb0y/StarveJIT/pull/3)）与 [bgColorGray](https://github.com/bgColorGray)（原版行为差分对照与跨分片/物理探针 [#1](https://github.com/f1sherb0y/StarveJIT/issues/1)、[#2](https://github.com/f1sherb0y/StarveJIT/pull/2)）；致敬 [DontStarveLuaJIT2](https://github.com/fesily/DontStarveLuaJIT2)、[HyperCore / HyperSmooth](https://github.com/wangxu1428/DST-HyperSmooth-240FPS) 等《饥荒联机版》性能优化模组与社区插件作者，也感谢每一位测试与反馈的玩家。祝大家在饥荒玩得开心！
