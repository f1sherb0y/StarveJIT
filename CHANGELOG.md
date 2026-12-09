# Changelog

All notable changes to **StarveJIT** will be documented in this file.

## [1.0.0] - 2026-12-09

Initial public release targeting **Don't Starve Together Build `765779` (64-bit)**.

### Highlights
- **StarveJIT Lua 5.1 VM & JIT Engine (`vm/`)**:
  - Custom LuaJIT 2.1 engine with full PUC-Rio Lua 5.1 language, stdlib, `debug`, tail-call, `pairs()`/`next()` iteration order, `math.random`, and 260k-constant / 160-upvalue parity.
  - Native `\x1bLuaQ` bytecode loader/transpiler (supporting standard, obfuscated, and anti-decompiler `.luac` mods) and `\x1bLuaQ` `string.dump()` emitter.
  - Stealth isolation (`starvejit` namespace only; zero `jit.*`/`ffi` leakage).
  - Extensive pure-generic VM/JIT breakthroughs (Rounds 1–34): generational/budgeted GC, boot-only 2MB THP slab & MCode/MJIT pools, inline caches, polymorphic `pairs()`/HREF optimizations, and `vm_fnew_imm_fast` slab stubs.
- **DST Engine Integration & Native C++ Optimizations (`dst/`)**:
  - **Linux x86-64 Dedicated Server (`libstarvejit_dst.so`)**: GNU Build-ID verified `LD_PRELOAD` injector with 115 hooked Lua/Klei/Profiler entrypoints, 271 Direct-Bridge C++ leaves, spatial-hash & `FindEntities` v5.5, Bullet physics, RM3 dirty-only replication, and 3-stage multi-scene GCC LTO+PGO pipeline (`tools/build_pgo.sh`).
  - **Windows x86-64 / Proton Client & Hosted/Dedicated Server (`dbghelp.dll`)**: Non-destructive lazy-forwarding `dbghelp.dll` proxy supporting both `dontstarve_steam_x64.exe` and `dontstarve_dedicated_server_nullrenderer_x64.exe`, PE header + prologue verified, with Win64 Client optimizations and Win64 Server Waves 1–8 (251 Direct-Bridge leaves).
- **Advanced Native Profiler (`starvejit.profiler` & `tools/sjprof.py`)**:
  - Lock-free Wall+CPU zone timelines hooking Klei `cProfiler::Push/Pop` and `TheSim:ProfilerPush/Pop`, zero-allocation Lua+JIT stack sampling, JIT trace/abort/exit & GC pause diagnostics, Perfetto/Speedscope/Tracy/HTML5 flamegraph exports.
- **Verification & Distribution**:
  - Full VER-1 conformance, 6-mode PUC-Rio Lua 5.1 differential suite, Win64 Wine/Proton suite, and 35-scene live Master+Caves DST gameplay verification suite.
  - Native Windows (`install_windows.bat` / `uninstall_windows.bat`) & Linux/Proton installers, GitHub Release packager (`tools/package_release.sh`), and Steam Workshop companion mod (`workshop/` + `tools/package_workshop.sh`).
