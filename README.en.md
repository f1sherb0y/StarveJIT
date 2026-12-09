<p align="center">
  <img src="docs/logo.png" width="148" alt="StarveJIT logo" />
</p>

<h1 align="center">StarveJIT</h1>

<p align="center">
  A JIT-accelerated Lua 5.1 engine and native C++ optimization layer tailored for <em>Don't Starve Together</em> (DST).<br/>
  Built on a custom fork of LuaJIT 2.1 with full PUC-Rio Lua 5.1 parity, encrypted/obfuscated <code>.luac</code> mod support, and Linux/Win64 DST engine integration.<br/>
  <a href="README.md">简体中文</a> ·
  <a href="https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361">Steam Workshop</a> ·
  <a href="https://github.com/f1sherb0y/StarveJIT/releases/latest">Releases</a> ·
  <a href="CHANGELOG.md">Changelog</a> ·
  <a href="REQUIREMENTS.md">Requirements</a>
</p>

---

## Highlights

- **Full PUC-Rio Lua 5.1 Behavioral Parity**: Exact `setfenv`/`getfenv(level)`, implicit `arg` tables (`VARARG_NEEDSARG`), `newproxy(true)` with `__gc`/`__len`, Lua 5.1 `debug.getinfo` stack depth and virtual tail-call frames, JIT-safe `debug.sethook`, 260,000+ constants and 160 upvalues per function (matching DST's `weather.lua`), bit-for-bit `pairs()`/`next()` iteration order, and Klei's thread-local PCG32 `math.random` (identical worldgen from identical seeds).
- **Native `\x1bLuaQ` Bytecode Frontend & Stealth Isolation**: Loads and JIT-compiles standard and obfuscated/anti-decompiler PUC-Rio Lua 5.1 bytecode across all loading APIs (`kleiloadlua`, `modimport`, `loadstring`, `load`, etc.), emits standard `\x1bLuaQ` from `string.dump()`, and exposes zero `_G.jit`/`ffi`/`package.loaded.jit` identifiers (all runtime controls live under `starvejit`).
- **Deep VM/JIT + Native C++ Engine Optimizations**:
  - **Linux x86-64 Dedicated Server (`LD_PRELOAD`)**: 271 Direct-Bridge zero-overhead C++ bindings, spatial-hash & `FindEntities` acceleration, Bullet physics & RM3 replication fast paths, budgeted GC + 2MB THP allocation tuning, and a 3-stage multi-scene GCC LTO+PGO build pipeline.
  - **Windows x86-64 / Proton Client & Hosted/Dedicated Server (`dbghelp.dll` proxy)**: Single non-destructive lazy-forwarding proxy DLL supporting both `dontstarve_steam_x64.exe` (client) and `dontstarve_dedicated_server_nullrenderer_x64.exe` (hosted/dedicated server), including 251 Win64 server Direct-Bridge optimizations.
- **Strict Verification & Safe Update Fallback**: Verifies the host binary's GNU Build-ID (Linux) or PE `TimeDateStamp` + `SizeOfImage` + `AddressOfEntryPoint` (Win64) and every hooked function's machine-code prologue before patching a single byte. When DST updates to a newer build, StarveJIT **cleanly no-ops** and falls back to stock Lua 5.1 without modifying game files or breaking saves.
- **Built-in Native Profiler (`starvejit.profiler` & `starvejit-prof`)**: Ultra-low-overhead C profiler capturing Klei's native `cProfiler` zones, Lua/JIT stacks, trace compiles/exits, and GC pauses, exporting synchronized Server+Client Chrome Trace / Perfetto JSON, Speedscope, Tracy, and offline interactive HTML5 flamegraphs.

---

## Supported Platforms & DST Build

Built and verified for **Don't Starve Together Build `765779` (64-bit)**:

| Target | Injection Mechanism | Supported Binaries | Status |
| --- | --- | --- | --- |
| **Windows x86-64** (Native Steam) | `bin64/dbghelp.dll` proxy | Client + Hosted / Dedicated Server | Supported |
| **Linux / Steam Deck (Proton / Wine)** | `bin64/dbghelp.dll` + Per-App `DllOverrides` | Client + Hosted World | Supported |
| **Linux x86-64 Dedicated Server** | `LD_PRELOAD=libstarvejit_dst.so` | `dontstarve_dedicated_server_nullrenderer_x64` | Supported |

> **Safety & Antivirus Note**: StarveJIT never modifies game executables on disk — uninstalling is simply removing `bin64/dbghelp.dll` or dropping `LD_PRELOAD`. Because `dbghelp.dll` is an unsigned proxy DLL, some antivirus products (such as Windows Defender) may flag it as a false positive; verify the release SHA-256 checksums or build directly from source.

---

## Quick Installation

### Option 1: GUI 1-Step Install (Easiest — No Folder Hunting!)

1. Subscribe to the **StarveJIT** companion mod on [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3853257361) and enable it in Client Mods (or go straight to [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest)).
   - On the Main Menu, click the **"StarveJIT · Click to Install"** badge in the bottom-right → **"Download Installer"**.
2. Extract `StarveJIT-v1.0.0-win64-dst.zip` anywhere:
   - **Windows (Client + Hosted Worlds Master/Caves)**: Double-click `install_windows.bat` (auto-detects your Steam library; uninstall with `uninstall_windows.bat`).
   - **Linux / Steam Deck (Proton)**: Run `./install_proton.sh` (auto-configures Proton `DllOverrides`; uninstall with `./uninstall_proton.sh`).
3. Restart 64-bit Don't Starve Together — both Client and Client-Hosted Worlds are accelerated automatically!

### Option 2: One-Line Terminal Installer (Auto-detects Steam Libraries + Local Workshop Cache)

- **Windows (PowerShell)**:
  ```powershell
  irm https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.ps1 | iex
  ```
- **Linux / Steam Deck (Proton Client and/or Linux Dedicated Server)**:
  ```bash
  curl -fsSL https://raw.githubusercontent.com/f1sherb0y/StarveJIT/main/tools/install.sh | bash
  ```

### Option 3: Linux x86-64 Dedicated Server (Manual)

1. Download & extract `StarveJIT-v1.0.0-linux-x64-dst-server.tar.gz` from [Releases](https://github.com/f1sherb0y/StarveJIT/releases/latest) (keep `libstarvejit_dst.so` and `libstarvejit.so` in the same directory).
2. Launch with the bundled wrapper or `LD_PRELOAD`:
   ```bash
   ./starvejit-dst-launch \
     "/path/to/dontstarve_dedicated_server_nullrenderer_x64" \
     -cluster Cluster_1 -shard Master
   ```

---

## Environment Toggles

Supported on both Linux and Windows/Proton:

| Variable | Effect |
| --- | --- |
| `STARVEJIT_DST_DISABLE=1` | Bypass injection without removing `dbghelp.dll` or `LD_PRELOAD` |
| `STARVEJIT_DST_JIT=0` | Disable JIT compiler (assembly interpreter fallback) |
| `STARVEJIT_DST_OWN_ALLOC=1` / `0` | Select StarveJIT allocator vs DST's `lua_Alloc` (default `1` on Win64) |
| `STARVEJIT_DST_DEBUG=1` | Verbose panic / pcall / crash diagnostics |
| `STARVEJIT_DST_LOG=<path>` | (Win64) Override diagnostic log path |

---

## Verified Performance & Compatibility

- **Standalone vs PUC-Rio `lua5.1` (Linux x86-64)**:
  - **6× – 27×** speedup on `.lua` source, **4.5× – 24×** on `luac5.1`-compiled `.luac` bytecode, **1.5× – 2.3×** interpreter-only (`-joff`), and **~2.8×** lower max GC frame pause (`0.221 ms` vs `0.622 ms`).
- **Live DST Integration (Build `765779`)**:
  - Save-compatible with stock DST, loads compiled `.luac` mods via `kleiloadlua`/`modimport`, bit-for-bit `math.random` & `pairs()` parity.
  - 16,600+ live entity world benchmarks: **3.2×** speedup on C++-boundary `Ents`/`Transform:GetWorldPosition()` loops and **20.2×** speedup on pure-Lua entity simulation loops, plus 271 (Linux) / 251 (Win64) Direct-Bridge and native C++ engine optimizations.
  - Passes the **35-scene live DST gameplay suite** ([`tests/dst_gameplay/`](tests/dst_gameplay/README.md)) across Master & Caves shards, seasonal giants, ocean/lunar islands, ruins, rifts, character perks, and Win64 client rendering with zero `LUA ERROR`s or crashes.

---

## Built-in Profiler (`starvejit.profiler` & `bin/starvejit-prof`)

```lua
-- Inside DST (server or client console) or standalone Lua:
starvejit.profiler.start({ sample_us = 500, mode = "z", label = "stress" })
-- ... run gameplay / workload ...
local summary = starvejit.profiler.stop("/tmp/capture.sjprof") -- or .json directly
print(starvejit.profiler.format_summary(summary))
```

```bash
./bin/starvejit-prof report capture.sjprof
./bin/starvejit-prof perfetto server.sjprof client.sjprof -o merged.trace.json
./bin/starvejit-prof speedscope capture.sjprof -o capture.speedscope.json
./bin/starvejit-prof html server.sjprof client.sjprof -o report.html
./bin/starvejit-prof run script.lua --html /tmp/out.html
```

---

## Building from Source & Testing

Requirements: `gcc`, `make`, `python3`; `x86_64-w64-mingw32-gcc` for Win64 cross-compilation; `lua5.1` / `luac5.1` for differential tests.

```bash
make            # Linux bin/starvejit, lib/libstarvejit.a, lib/libstarvejit.so
make dst        # Linux lib/libstarvejit_dst.so, lib/libstarvejit_dst_bindings.a, bin/starvejit-dst-launch
./tools/build_pgo.sh --out pgo_out   # 3-stage multi-scene GCC LTO + PGO release build

make vm-win64   # Win64 bin/starvejit.exe, lib/libstarvejit_win64.a
make dst-win64  # Win64 lib/win64/dbghelp.dll + installers

make test       # Full conformance, 260k constants, C-API embed, PR-7 bindings, profiler CLI
make diff-test  # 6-mode differential verification vs system PUC-Rio lua5.1
make test-win64 # Win64 verification suite under Wine/Proton
make bench      # Performance + GC pacing benchmarks vs lua5.1

./tools/package_release.sh v1.0.0    # Build GitHub Release archives + SHA256SUMS.txt
./tools/package_workshop.sh          # Stage Steam Workshop companion mod folder
```

---

## License & Acknowledgements

Released under the [MIT License](LICENSE).

StarveJIT is built upon [LuaJIT 2.1](https://luajit.org/) by Mike Pall and preserves all upstream LuaJIT, PUC-Rio Lua 5.1/5.2, and dlmalloc copyright notices (see [vm/COPYRIGHT](vm/COPYRIGHT)). Live DST gameplay verification is powered by [dst-debugger](https://github.com/f1sherb0y/dst-debugger).
