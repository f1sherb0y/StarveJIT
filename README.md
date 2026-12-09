<p align="center">
  <img src="docs/logo.png" width="148" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  专为《饥荒联机版》（Don't Starve Together）打造的 Lua 5.1 JIT 加速引擎与 C++ 引擎级优化层。<br/>
  基于 LuaJIT 2.1 深度定制，完整兼容原版 Lua 5.1 语义、加密/混淆 <code>.luac</code> 模组与 DST 引擎特性。<br/>
  <a href="README.en.md">English</a> ·
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam 创意工坊</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">下载发布版</a> ·
  <a href="CHANGELOG.md">更新日志</a> ·
  <a href="REQUIREMENTS.md">需求规格</a>
</p>

---

## 核心特性

- **原版 Lua 5.1 完整语义等价**：完整支持 `setfenv`/`getfenv(level)`、隐式 `arg` 表（`VARARG_NEEDSARG`）、`newproxy(true)`、`debug.getinfo` 精确栈深与尾调用帧、`debug.sethook`、单函数 260,000+ 常量与 160 上值（兼容 `weather.lua`）、与原版一致的 `pairs()`/`next()` 迭代顺序及 Klei 线程局部 PCG32 `math.random`（相同世界种子生成一致地形）。
- **原生 `\x1bLuaQ` 字节码加载与 JIT 加速**：原生前端转译与标准 `\x1bLuaQ` `string.dump()` 发射器，支持各类加密/混淆/防反编译模组以及 Lua-in-Lua 虚拟机混淆模组；严格隔离 `jit`/`ffi` 全局与 `package.loaded` 暴露（防反 LuaJIT 检测），所有运行时接口均位于独立的 `starvejit` 命名空间。
- **深度 VM/JIT + C++ 引擎协同优化**：
  - **Linux x86-64 专用服务器（`LD_PRELOAD`）**：271 项 Direct-Bridge 零开销 C++ 桥接、空间哈希与 `FindEntities` 加速、Bullet 物理与 RM3 网络复制优化、GC 帧预算与 2MB THP 分配优化，并支持三阶段多场景 GCC LTO+PGO 构建。
  - **Windows x86-64 / Proton 客户端与主机/专用服（`dbghelp.dll` 代理）**：单个无侵入代理 DLL 同时支持 `dontstarve_steam_x64.exe` 客户端与 `dontstarve_dedicated_server_nullrenderer_x64.exe` 自建房/专用服，包含客户端渲染/脚本优化与 251 项 Win64 服务端 Direct-Bridge 优化。
- **安全校验与零破坏更新保护**：注入前严格校验 ELF GNU Build-ID / PE `TimeDateStamp` + `SizeOfImage` + `AddressOfEntryPoint` 以及全部百余个目标函数的机器码序言；游戏更新导致版本不匹配时**自动安全跳过注入**，回落原版引擎，不修改游戏本体文件，也不影响存档互通。
- **内置低开销原生性能分析器（`starvejit.profiler` & `starvejit-prof`）**：支持服务端与客户端同步采样、Klei 原生 `cProfiler` 区域抓取、JIT 追踪/退出/GC 停顿诊断，可导出 Chrome Trace / Perfetto JSON、Speedscope、Tracy 及离线交互式 HTML5 火焰图报告。

---

## 平台与版本支持

当前针对 **Don't Starve Together Build `765779`（64 位）** 构建并验证：

| 目标环境 | 注入方式 | 支持进程 | 状态 |
| --- | --- | --- | --- |
| **Windows x86-64**（原生 Steam） | `bin64/dbghelp.dll` 代理 | 客户端 + 自建房 / 专用服 | 已支持 |
| **Linux / Steam Deck（Proton / Wine）** | `bin64/dbghelp.dll` + Per-App `DllOverrides` | 客户端 + 自建房 | 已支持 |
| **Linux x86-64 专用服务器** | `LD_PRELOAD=libstarvejit_dst.so` | `dontstarve_dedicated_server_nullrenderer_x64` | 已支持 |

> **安全说明**：StarveJIT 不修改游戏本体 `.exe`/二进制文件，仅在运行时于内存中替换脚本引擎与热路径函数，并通过严格校验保证仅对匹配的 DST 进程生效。卸载仅需删除 `bin64/dbghelp.dll` 或去掉 `LD_PRELOAD`。部分杀毒软件（如 Windows Defender）可能对未签名的代理 `dbghelp.dll` 产生误报，可在确认 SHA-256 校验值后放行或自行从源码编译。

---

## 快速安装

### 方式一：图形界面一键安装（最简单，推荐 Windows 用户）

1. 在 [Steam 创意工坊](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361) 订阅并启用 **StarveJIT** 伴生模组（或在浏览器直接打开 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest)）。
   - 启用伴生模组后，游戏主菜单右下角会出现 **「StarveJIT · 点击一键安装」**，点击弹窗中的 **「下载安装包」** 即可直接打开下载页，无需自己翻找任何 Steam 文件夹。
2. 下载 `StarveJIT-v1.0.0-win64-dst.zip` 并解压到任意位置：
   - **Windows（客户端 + 自建房地上/洞穴）**：双击运行 `install_windows.bat`（自动定位游戏目录并备份原文件；卸载双击 `uninstall_windows.bat`）。
   - **Linux / Steam Deck (Proton)**：终端运行 `./install_proton.sh`（自动写入 Proton `DllOverrides`；卸载运行 `./uninstall_proton.sh`）。
3. 重启 64 位《饥荒联机版》即生效（客户端与自建房均自动加速）。

### 方式二：终端一行命令安装（自动检测 Steam 多盘库 + 优先复用本地工坊缓存）

- **Windows（PowerShell）**：
  ```powershell
  irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
  ```
- **Linux / Steam Deck（Proton 客户端与/或 Linux 专用服）**：
  ```bash
  curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash
  ```

### 方式三：Linux x86-64 专用服务器手动部署

1. 从 [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) 下载并解压 `StarveJIT-v1.0.0-linux-x64-dst-server.tar.gz`（确保 `libstarvejit_dst.so` 与 `libstarvejit.so` 位于同一目录）。
2. 使用封装脚本或 `LD_PRELOAD` 启动服务器：
   ```bash
   ./starvejit-dst-launch \
     "/path/to/dontstarve_dedicated_server_nullrenderer_x64" \
     -cluster Cluster_1 -shard Master
   ```
   或直接在现有启动脚本前添加：
   ```bash
   LD_PRELOAD="/path/to/libstarvejit_dst.so" \
     ./dontstarve_dedicated_server_nullrenderer_x64 -cluster Cluster_1 -shard Master
   ```

---

## 环境变量开关

Linux 与 Windows/Proton 均支持以下环境变量：

| 变量 | 说明 |
| --- | --- |
| `STARVEJIT_DST_DISABLE=1` | 临时跳过 StarveJIT 注入（无需删除 `dbghelp.dll` 或 `LD_PRELOAD`） |
| `STARVEJIT_DST_JIT=0` | 禁用 JIT 编译器，仅使用汇编解释器运行 |
| `STARVEJIT_DST_OWN_ALLOC=1` / `0` | 切换 StarveJIT 内部内存分配器与 DST `lua_Alloc`（Win64 默认 `1`） |
| `STARVEJIT_DST_DEBUG=1` | 输出详细的 panic / pcall / 崩溃诊断日志 |
| `STARVEJIT_DST_LOG=<path>` | （Win64）自定义日志文件输出路径 |

---

## 性能与兼容性验证

- **独立引擎对比 PUC-Rio `lua5.1`（Linux x86-64）**：
  - `.lua` 源码：**6× – 27×** 加速
  - `luac5.1` 预编译 `.luac` 字节码：**4.5× – 24×** 加速
  - 纯解释器模式（`-joff`）：**1.5× – 2.3×** 加速
  - GC 帧最大停顿降低约 **2.8×**（`0.221 ms` vs `0.622 ms`）
- **真实 DST 联机验证（Build `765779`）**：
  - 完整世界生成与原版存档双向互通，支持 `kleiloadlua`/`modimport` 加载 `.luac` 加密模组，精确复现原版 `math.random` 与 `pairs()` 顺序。
  - 16,600+ 实体世界压力测试：C++ 边界 `Ents`/`Transform:GetWorldPosition()` 循环 **3.2×** 加速，纯 Lua 实体模拟循环 **20.2×** 加速；Linux/Win64 服务端含 271/251 项 Direct-Bridge 与物理/空间哈希/网络复制 C++ 级优化。
  - 通过 **35 场景全流程实机联机回归套件**（[`tests/dst_gameplay/`](tests/dst_gameplay/README.md)）：覆盖地表与洞穴双分片、四季 Boss、航海与月岛、远古遗迹、暗影/月亮裂隙、多角色机制与客户端渲染，零 `LUA ERROR` / 崩溃。

---

## 内置性能分析器（`starvejit.profiler`）

在游戏控制台（服务端或客户端）或独立 Lua 中直接调用（无需 `require`）：

```lua
starvejit.profiler.start({ sample_us = 500, mode = "z", label = "stress" })
-- 运行一段游戏或测试负载...
local summary = starvejit.profiler.stop("/tmp/capture.sjprof") -- 也可直接导出 .json
print(starvejit.profiler.format_summary(summary))
```

使用命令行工具 `starvejit-prof` 生成报告：

```bash
./bin/starvejit-prof report capture.sjprof
./bin/starvejit-prof perfetto server.sjprof client.sjprof -o merged.trace.json
./bin/starvejit-prof speedscope capture.sjprof -o capture.speedscope.json
./bin/starvejit-prof html server.sjprof client.sjprof -o report.html
./bin/starvejit-prof run script.lua --html /tmp/out.html
```

---

## 从源码构建与测试

依赖：`gcc`、`make`、`python3`，交叉编译 Windows 目标需 `x86_64-w64-mingw32-gcc`，差分测试需 `lua5.1` / `luac5.1`。

```bash
# Linux x86-64 VM 与 DST 服务端注入器
make            # 构建 bin/starvejit, lib/libstarvejit.a, lib/libstarvejit.so
make dst        # 构建 lib/libstarvejit_dst.so, lib/libstarvejit_dst_bindings.a, bin/starvejit-dst-launch

# Linux 三阶段 LTO + PGO 发布级优化构建
./tools/build_pgo.sh --out pgo_out

# Windows x86-64 交叉编译
make vm-win64   # 构建 bin/starvejit.exe, lib/libstarvejit_win64.a
make dst-win64  # 构建 lib/win64/dbghelp.dll 及安装/卸载脚本

# 自动化测试与基准
make test       # 一致性测试、260k 常量、C-API 嵌入、PR-7 DST 绑定、Profiler CLI 等
make diff-test  # 对比系统 PUC-Rio lua5.1 的 6 模式差分测试
make test-win64 # 在 Wine/Proton 下运行 Win64 完整测试集
make bench      # 对比 lua5.1 的性能与 GC 停顿基准

# 打包 GitHub Release 压缩包与 Steam 创意工坊发布目录
./tools/package_release.sh v1.0.0
./tools/package_workshop.sh
```

---

## 开源协议与致谢

本项目基于 [MIT License](LICENSE) 开源。

StarveJIT 基于 Mike Pall 的 [LuaJIT 2.1](https://luajit.org/) 构建，并遵循上游 LuaJIT、PUC-Rio Lua 5.1/5.2 及 dlmalloc 的版权声明（详见 [vm/COPYRIGHT](vm/COPYRIGHT)）。
使用 [dst-debugger](https://github.com/f1sherb0y/dst-debugger) 完成自动化实机测试与性能联调。
