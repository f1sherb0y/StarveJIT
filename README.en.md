<p align="center">
  <img src="docs/logo.png" width="128" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  <a href="README.md"><b>简体中文文档</b></a> ｜ <b>English</b>
</p>

<p align="center">
  A performance engine replacement for <em>Don't Starve Together</em>, focused on high frame rates and broad mod compatibility.<br/>
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam Workshop</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">Releases</a> ·
  <a href="https://www.bilibili.com/video/BV1GSyPzhEdj/">Bilibili Video</a> ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

**StarveJIT v1.2.13** supports 64-bit DST builds **770015, 768999, 768736, 768513 and 765779**. Each platform package selects the matching game build at startup. Use the Windows package for the client, hosted worlds, Windows dedicated servers and Proton on Linux or Steam Deck. Use the Linux server package for native dedicated servers.

Keep your client and server on matching game versions. An unknown build runs with the game's original Lua runtime.

## Performance Comparison

<p align="center">
  <img src="workshop/media/stress1500_compare.gif" width="540" alt="Vanilla 3.0 TPS vs StarveJIT 31.7 TPS live comparison" />
</p>

Sustained stress test with 1,504 persistent active entities on screen (781 invincible multi-faction fighting mobs, 50 continuously firing Houndius Shootius turrets, 38 powered Winona's Catapults, 375 active critters, and 50 Scaled Furnaces plus bushes/flowers — zero extinguishing, zero freezing, zero deaths). 10s warmup followed by 20s pure steady-state recording using the same probe script (median of 3 runs):

| Metric | Vanilla | HyperCore | DontStarveLuaJIT2 | StarveJIT |
| --- | --- | --- | --- | --- |
| Server Tick Rate (TPS) | 3.0 FPS | 3.4 FPS | 4.3 FPS | **31.7 FPS** |
| Server Avg Tick Time | 332.7 ms | 295.6 ms | 233.8 ms | **31.6 ms** |
| Server P99 Tick Time | 378.8 ms | 364.0 ms | 332.4 ms | **45.8 ms** |
| Server Peak Frame | 1000.0 ms | 765.3 ms | 365.8 ms | **49.2 ms** |
| Server >100ms Frames | 100% (61/61) | 100% (69/69) | 100% (87/87) | **0% (0/640)** |
| Client Avg FPS | 45.9 FPS | 36.8 FPS | 45.5 FPS | **49.3 FPS** |
| Client P99 / Peak | 33.7 / 46.1 ms | 42.0 / 53.1 ms | 32.7 / 38.9 ms | **27.2 / 29.5 ms** |

Test machine: **ASUS TUF Gaming A14 (2025 / Tianxuan Air 2025)** | CPU: AMD Ryzen AI 9 HX 370 | RAM: 32 GB | GPU: NVIDIA GeForce RTX 4060 Laptop GPU (8 GB).

Tested builds (all default settings): Vanilla DST (Build 765779), HyperCore Server v1.6.0-beta6 + HyperSmooth Pro v3.0.0, DontStarveLuaJIT2 v3.6.1, and StarveJIT v1.0.0.

## Compatibility

- **High-refresh FPS unlock & native C++ animation interpolation**: Built-in client frame-rate unlocker (Monitor VSync, menu presets 75–240 FPS, explicit 30–1000 FPS via env/Lua API, or Uncapped, with 60 reserved for stock pacing and 30 Hz world simulation kept 100% intact) paired with native C++ sub-frame skeletal/element animation tweening, configurable directly in the in-game mod settings.
- **Encrypted & large mods**: Supports encrypted, obfuscated, and giant content mods (such as *Island Adventures*, *Dengxian*, *Functional Medal*, *Xuan'er*, and *Tropical Experience*) out of the box ([Tested Encrypted Mods List](docs/encrypted-mods.md#tested-encrypted-mods)).
- **DontStarveLuaJIT2 plugin compatibility**: Client-side drop-in support for popular DLJ2 plugins (such as *Fast Loading*, *Chinese IME Compat*, *DST Animation Interpolation*, and *FmodLimit*; off by default on dedicated servers, configurable via `STARVEJIT_DST_PLUGINS=0|1`).
- **Saves & worldgen**: Same world generation and save format as Vanilla; safe to install or remove at any time.
- **Client & self-hosted**: Client-only companion mod — teammates do not need to subscribe. A single install covers both the Client and Self-Hosted worlds (Master + Caves).
- **Non-destructive & update-safe**: Does not modify game executables; automatically falls back to Vanilla after DST updates until a matching build is released.

## Install & Uninstall

> **Crash reporting notice**: Crash reporting is on by default. On faults, Sentry receives unfiltered logs, Lua locals, mods, hardware, telemetry, and Windows/Proton minidumps or Linux stacks (which may include chat, personal data, and memory fragments). Set `STARVEJIT_REPORTS=0` to disable (on Proton, use `STARVEJIT_REPORTS=0 %command%` in Steam Launch Options). See [Report contents, offline cache and controls](docs/windows-crash-reporting.md).
>
> **Upgrading**: Steam updates Workshop files separately from the engine installed in your game directory. To update, simply **quit DST / your dedicated server and run the installer again** to overwrite in place — no need to uninstall first.

| OS \ Role | Client (incl. Self-Hosted Master + Caves) | Dedicated Server |
| --- | --- | --- |
| **Windows (64-bit)** | [1. Windows Client](#1-windows-client-incl-self-hosted-worlds) (`StarveJIT-*-win64-dst.zip` / Workshop) | [2. Windows Dedicated Server](#2-windows-dedicated-server) (`StarveJIT-*-win64-dst.zip` / Workshop) |
| **Linux / Steam Deck (64-bit)** | [3. Linux Client (Proton)](#3-linux--steam-deck-client-proton-incl-self-hosted-worlds) (`StarveJIT-*-win64-dst.zip` / Workshop) | [4. Linux Dedicated Server](#4-linux-dedicated-server) (`StarveJIT-*-linux-x64-dst-server.tar.gz`) |

---

### 1. Windows Client (incl. Self-Hosted Worlds)

A single installation accelerates both the 64-bit DST Client and local Self-Hosted worlds (Master + Caves).

- **Install / Update** (stop DST and any running local Windows Dedicated Server processes first, then pick any method — **Methods 1 & 2 auto-detect your DST folder across all drives with zero path hunting**):
  1. **PowerShell one-liner (Recommended, zero path hunting, no unzip)**: Press `Win + X` → **Terminal / PowerShell** and run (reuses local [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361) files if subscribed; otherwise downloads & SHA-256-verifies the latest release from GitHub):
     ```powershell
     irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
     ```
     *(Scope note: Without `-DstDir`, the online PowerShell command updates **every** detected 64-bit DST installation on the machine — both the Client and any Windows Dedicated Server — so stop all affected client/server processes first. To target a single installation only, run: `& ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -DstDir "C:\Path\To\Don't Starve Together"`.)*
  2. **Extract ZIP anywhere & double-click (zero path hunting, single target)**: Download `StarveJIT-*-win64-dst.zip` from [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest), **extract it to your Desktop or Downloads folder**, and double-click **`install_windows.bat`** (scans all Steam libraries and prioritizes the Client).
  3. **Open Workshop folder quickly via Steam UI (mouse-only)**: After subscribing to [StarveJIT on Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361), right-click **Don't Starve Together** in your Steam Library → **Manage → Browse local files**, click **`steamapps`** in the File Explorer address bar, open **`workshop\content\322330\3853257361\`**, and double-click **`install_windows.bat`**. *(For a manual install: back up any pre-existing `<DST>\bin64\dbghelp.dll` first, then copy `dbghelp.dll` and the three reporter files `StarveJITReporter.exe`, `dsn.txt`, `reporter.version` into `<DST>\bin64\` and `<DST>\bin64\StarveJIT\`.)*
  - Launch 64-bit DST and enable the companion mod to confirm the engine status on the main menu.
- **Uninstall**:
  - **If you installed with a script**: Quit DST (and any affected Dedicated Server processes) and run the matching uninstaller so backed-up DLLs (`dbghelp.dll.bak`) are restored and unrelated files are preserved — double-click **`uninstall_windows.bat`**, or run `& ([scriptblock]::Create((irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1))) -Uninstall` (add `-DstDir "C:\Path\To\Don't Starve Together"` to target a single folder).
  - **If you installed manually**: Quit DST, remove only the `dbghelp.dll` and the three StarveJIT reporter files you copied, and restore any `dbghelp.dll` you backed up beforehand (do not delete `bin64\StarveJIT\` as a whole if other files exist inside it).
- **Diagnostics & AV false positives**: If installation or startup fails, run `diagnose_windows.bat` to generate and upload a diagnostic report (or `diagnose_windows.bat --no-upload` to save locally only). Some antivirus tools may flag the unsigned `dbghelp.dll` proxy; verify the release SHA-256 checksums or build from source.

---

### 2. Windows Dedicated Server

The 64-bit Windows Dedicated Server (`dontstarve_dedicated_server_nullrenderer_x64.exe`) uses the exact same Windows bundle (`StarveJIT-*-win64-dst.zip` or Workshop `3853257361\bin64\`).

- **Install / Update** (stop all Master / Caves server processes first):
  - **Scripted install to a specific server folder (Recommended, backs up any prior DLL)**: Drag and drop `<ServerDir>` directly onto **`install_windows.bat`**, or run in a terminal:
    ```bat
    install_windows.bat "C:\Path\To\DSTServer"
    ```
    *(Note: Double-clicking `install_windows.bat` without an argument updates one installation and prioritizes the Client, whereas the online PowerShell one-liner updates all detected Client and Server installations unless narrowed with `-DstDir "C:\Path\To\DSTServer"`.)*
  - **Manual copy (for scriptless panel hosts)**: Back up any pre-existing `<ServerDir>\bin64\dbghelp.dll` first, then copy **`dbghelp.dll`** and the three reporter files under **`StarveJIT\`** from `StarveJIT-*-win64-dst.zip` (or Workshop `3853257361\bin64\`) into `<ServerDir>\bin64\` (next to `dontstarve_dedicated_server_nullrenderer_x64.exe`).
- **Uninstall**: Stop the server. If installed via script, drag `<ServerDir>` onto `uninstall_windows.bat` (or run `uninstall_windows.bat "C:\Path\To\DSTServer"`) so any backup DLL is restored; only if you installed manually, remove the files you copied and restore any saved `dbghelp.dll` (do not blanket-delete unrelated files in `StarveJIT\`).

---

### 3. Linux / Steam Deck Client (Proton, incl. Self-Hosted Worlds)

On Linux and Steam Deck, the graphical DST client runs the 64-bit Windows build under Steam Proton. Requires `bash` and `python3` (3.8+). **Launch 64-bit DST once under Proton and quit before first install** so Proton initializes `compatdata/322330/pfx/user.reg`.

- **Install / Update** (quit DST first, then pick either method):
  1. **One-line installer (zero path hunting, Proton client only; automatically reuses local Workshop files if subscribed)**:
     ```bash
     curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --proton
     ```
  2. **ZIP or local Workshop script**: Extract `StarveJIT-*-win64-dst.zip` anywhere, or right-click DST in Steam → **Manage → Browse local files** and step up to `steamapps/workshop/content/322330/3853257361/`, then run:
     ```bash
     bash install_proton.sh
     ```
     Start 64-bit DST and enable the companion mod to verify the engine status on the main menu.
- **Uninstall**: Quit DST and run `bash uninstall_proton.sh`, or run:
  ```bash
  curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --proton --uninstall
  ```
  *(Uninstall restores the original DLL and managed Wine registry entries; remove any `WINEDLLOVERRIDES="dbghelp=n,b"` you manually added to Steam Launch Options.)*

<details>
<summary>Advanced Linux Client: Multiple Steam libraries, manual paths & preview (--dry-run)</summary>

Setup inspects Steam library manifests and prefers `compatdata/322330/pfx/user.reg` in the game's library. When multiple installs match, select interactively in the terminal, pass `--gui` for Zenity / KDialog, specify paths explicitly, or preview without writing:

```bash
bash install_proton.sh --dry-run
bash install_proton.sh --dst-dir "/path/to/Don't Starve Together" --compat-dir "/path/to/steamapps/compatdata/322330"
```
</details>

---

### 4. Linux Dedicated Server

Native Linux x86-64 dedicated servers (`dontstarve_dedicated_server_nullrenderer_x64`) load `libstarvejit_dst.so` via `LD_PRELOAD`.

- **Install & Launch** (pick either method):
  1. **Extract & launch directly (Recommended for SteamCMD / Docker / panels)**: Download and extract `StarveJIT-*-linux-x64-dst-server.tar.gz` from [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest), then prefix your server command with `starvejit-dst-launch` or `LD_PRELOAD`:
     ```bash
     ./starvejit-dst-launch "/path/to/dontstarve_dedicated_server_nullrenderer_x64" -cluster Cluster_1 -shard Master
     # or directly via LD_PRELOAD:
     LD_PRELOAD="/path/to/libstarvejit_dst.so" ./dontstarve_dedicated_server_nullrenderer_x64 -cluster Cluster_1 -shard Master
     ```
  2. **Install into `~/.local/share/StarveJIT`**:
     ```bash
     # Online one-liner (Linux dedicated server only; append --server-dir "/path/to/server" for custom SteamCMD paths)
     curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash -s -- --server
     # Or from the extracted bundle / Workshop folder:
     bash install_linux.sh --server
     ```
     Then start your Master / Caves shards using the wrapper command printed by the installer.
- **Update**: Stop the server processes, extract/overwrite the new release files or re-run the install command above, and restart your shards.
- **Uninstall**: Remove the `starvejit-dst-launch` / `LD_PRELOAD` prefix from your startup command to return to Vanilla; if installed into `~/.local/share/StarveJIT`, run `bash install_linux.sh --server --uninstall` (or append `--server --uninstall` to the online command) to remove the files.

<details>
<summary>Build from Source & Environment Toggles</summary>

Requirements: `gcc`, `make`, `python3` (`x86_64-w64-mingw32-gcc` for Win64 cross-compilation).

```bash
make            # Build Linux VM library
make dst        # Build Linux DST dedicated server library
make dst-win64  # Cross-compile Win64 dbghelp.dll + install scripts
make test       # Run automated test suite
```

Useful environment variables (Windows & Linux; see [docs/env-vars.md](docs/env-vars.md) for the full reference):
- `STARVEJIT_DST_DISABLE=1` — bypass injection and run Vanilla without uninstalling
- `STARVEJIT_DST_JIT=0` — disable JIT compilation (interpreter mode only)
- `STARVEJIT_DST_CLIENT_FPS=<mode>` — override client target FPS (`60` stock default / `auto` / `30..1000` / `uncapped`)
- `STARVEJIT_DST_ANIM_TWEEN=auto|on|off` — control native C++ sub-frame animation interpolation
- `STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1` — test animation mesh caching on Windows or Proton (off by default)
- `STARVEJIT_REPORTS=0` — disable crash reporting for this process (required during local dev/testing)

Contributor & agent docs: [AGENTS.md](AGENTS.md) (architecture map, footguns & test matrix) · [REQUIREMENTS.md](REQUIREMENTS.md) · [docs/updating-dst-build.md](docs/updating-dst-build.md) · [docs/windows-crash-reporting.md](docs/windows-crash-reporting.md)

</details>

## License & Acknowledgements

Released under the [MIT License](LICENSE) and built upon [LuaJIT 2.1](https://luajit.org/) (see [vm/COPYRIGHT](vm/COPYRIGHT)); live DST verification is powered by [dst-debugger](https://github.com/f1sherb0y/dst-debugger). Special thanks to contributors [Noctice (Ardent / 亚丹)](https://github.com/Noctice) ([Steam](https://steamcommunity.com/profiles/76561199024158991) · [Bilibili](https://space.bilibili.com/433998558) — animation mesh cache & multi-atlas batching [#3](https://github.com/f1sherb0y/StarveJIT/pull/3)) and [bgColorGray](https://github.com/bgColorGray) (stock DST differential parity suite & cross-shard/physics probes [#1](https://github.com/f1sherb0y/StarveJIT/issues/1), [#2](https://github.com/f1sherb0y/StarveJIT/pull/2)), to [DontStarveLuaJIT2](https://github.com/fesily/DontStarveLuaJIT2), [HyperCore / HyperSmooth](https://github.com/wangxu1428/DST-HyperSmooth-240FPS), and other DST optimization mods & plugin authors, as well as every player who shared feedback. Have a great time playing DST!
