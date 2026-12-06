# StarveJIT

A JIT-accelerated Lua 5.1 engine tailored for *Don't Starve Together* (DST), built as a custom fork of LuaJIT 2.1 with a native PUC-Rio Lua 5.1 (`\x1bLuaQ`) bytecode frontend/emitter, full DST Lua 5.1 parity layer, and Linux x86-64 DST Dedicated Server integration.

See [REQUIREMENTS.md](REQUIREMENTS.md) for the authoritative requirement specification.

## Architecture

- **`vm/`** — Custom LuaJIT 2.1 VM (`-DLUAJIT_DISABLE_FFI -DSTARVEJIT=1`):
  - **FR-2 / FR-3 (`sj_luac51.c/.h`)**: Native PUC-Rio Lua 5.1 (`\x1bLuaQ`) bytecode loader & JIT transpiler (32-bit & 64-bit, big/little endian, canonical JIT loop lowering + obfuscated/anti-decompiler bytecode fallback).
  - **FR-4 (Stealth Isolation)**: Zero `_G.jit`, `package.loaded.jit`, `package.preload.jit`, `ffi`, `table.new`/`table.clear`, or `string.buffer` exposure; runtime control uses the `starvejit` namespace (`starvejit`, `starvejit.opt`, `starvejit.profile`, `starvejit.profiler`, `starvejit.util`).
  - **Advanced Native Profiler (`sj_profiler.c/.h`, `tools/sjprof.py`, `bin/starvejit-prof`)**: Ultra-low-overhead native C profiler with lock-free per-thread Wall+CPU zone timelines (hooking Klei's native `cProfiler::Push/Pop` + `cScopedProfile` and Lua `TheSim:ProfilerPush/Pop`), async wall-clock VM/C++ stall sampling, pure-C zero-allocation Lua+JIT stack sampling (0 trace flushes in default `mode="z"`), JIT trace/compile/abort/exit/eviction & generational GC pause instrumentation, per-frame MSPT spike snapshots, compact `.sjprof` binary dumps, Chrome Trace / Perfetto JSON (single & merged Server+Client), Speedscope JSON, and offline interactive HTML5 flamegraph/timeline reports.
  - **PR-1**: Lua 5.1 language & stdlib parity (`LUAJIT_ENABLE_LUA52COMPAT` disabled, `VARARG_NEEDSARG` implicit `arg` table in source & `.luac`, `setfenv`/`getfenv(level)`, `newproxy(true)` with `__gc`/`__len`, `module`, `unpack`, `package.loaders`, `table.getn`/`setn`, `math.atan2`/`pow`/`mod`, `string.gfind`, `bit.*`).
  - **PR-2**: Extended constant pool via `GCproto->kext` and `BC_KEXT0..7` (>262,144 constants per function), 200 locals, and **160 upvalues** (matching DST's `LUAI_MAXUPVALUES = 160` required by `scripts/components/weather.lua`).
  - **PR-3**: Exact Lua 5.1 call-stack depth & virtual tail-call frames (`what="tail"`, `func=nil`, `(tail call)`), `getfenv`/`setfenv` tail-call errors, upvalue/local/lineinfo reflection across `.lua` and `.luac`, and JIT-safe `debug.sethook` (including infinite-loop termination).
  - **PR-4**: Standard PUC-Rio Lua 5.1 (`\x1bLuaQ`) emitter for `string.dump()` and `lua_dump()`.
  - **PR-5**: Deterministic `math.random` / `math.randomseed` parity (glibc `srand`/`rand` standalone; Klei's thread-local PCG32 PRNG via `starvejit_set_prng_hooks` when injected into DST).
  - **PR-6**: Bit-for-bit PUC-Rio Lua 5.1 `pairs()` / `next()` iteration order (PUC-Rio string hash in `GCstr->sid`, 1-based array partition with key `0` in hash part, PUC-Rio `hashnum` `(lo + hi) % (hmask | 1)` in both interpreter and x86-64 JIT `asm_href`).
- **`dst/`** — PR-7, VER-2 & PLAT-2 DST Engine Integration:
  - `sj_dst_bindings.c/.h` -> `lib/libstarvejit_dst_bindings.a`: Standalone/embeddable DST parity bindings (`kleiloadlua`, `kleifileexists`, `kleiregistermods`, sandboxed `io.open`, restricted `os`, crash-reporter `debug.traceback` integration).
  - `sj_dst_inject.c` -> `lib/libstarvejit_dst.so` + `bin/starvejit-dst-launch`: Linux x86-64 `LD_PRELOAD` injector that verifies the DST Dedicated Server GNU Build-ID (build `765779`) and detours its 115 statically-linked Lua 5.1 C API, Klei helper, and `cProfiler`/`cScopedProfile` entrypoints directly into StarveJIT while preserving Klei's native VFS/sandboxed `io`, restricted `os`, and shared thread-local PCG32 PRNG.
  - `sj_dst_inject_win64.c` + `dbghelp_proxy.S/.h` + `dbghelp.def` -> `lib/win64/dbghelp.dll` + `bin/starvejit-dst-win64-{install,uninstall}`: Windows x86-64 (native & Proton/Wine) non-destructive `dbghelp.dll` lazy-forwarding proxy injector supporting **both** `dontstarve_steam_x64.exe` (client) and `dontstarve_dedicated_server_nullrenderer_x64.exe` (dedicated & client-hosted worlds, build `765779`). Verifies PE `TimeDateStamp` + `SizeOfImage` + `AddressOfEntryPoint` + all 113 4-byte function prologues (including native `cProfiler::Push/Pop`) before detouring.
- **`tests/` & `benchmarks/`** — VER-1 conformance suite (Linux & Win64 via Wine/Proton), differential harness vs `lua5.1`, PR-7 DST bindings tests, C-API embed tests, and repeatable performance + GC pacing benchmarks.

## Building & Testing

```bash
make            # Builds Linux bin/starvejit, lib/libstarvejit.a, lib/libstarvejit.so
make dst        # Builds Linux lib/libstarvejit_dst.so, lib/libstarvejit_dst_bindings.a, bin/starvejit-dst-launch
make test       # Runs VER-1 conformance, edge-case, 260k-constant, C-API embed, PR-7 DST bindings, & real DST strict/dumper tests
make diff-test  # Differential verification against system PUC-Rio lua5.1 across 6 modes + obfuscated .luac fixtures
make bench      # Benchmarks .lua, .luac, -joff, and PERF-3 GC frame pacing vs lua5.1

# Windows x86-64 cross-compilation (requires x86_64-w64-mingw32-gcc)
make vm-win64   # Builds bin/starvejit.exe and lib/libstarvejit_win64.a
make dst-win64  # Builds self-contained lib/win64/dbghelp.dll + install/uninstall scripts
make test-win64 # Runs Win64 conformance + JIT speedup suite under Wine/Proton
```

## Running Windows x86-64 / Proton DST Client & Hosted Worlds with StarveJIT

```bash
make dst-win64
./bin/starvejit-dst-win64-install     # Installs bin64/dbghelp.dll & per-app Proton DllOverrides
# Launch DST normally via Steam ("Play") or `steam -applaunch 322330`!
./bin/starvejit-dst-win64-uninstall   # Cleanly removes dbghelp.dll & Proton overrides
```

## Running Linux x86-64 DST Dedicated Server with StarveJIT

```bash
./bin/starvejit-dst-launch \
  "/path/to/dontstarve_dedicated_server_nullrenderer_x64" \
  -cluster Cluster_1 -shard Master
```

Environment flags (Linux & Windows/Proton):
- `STARVEJIT_DST_JIT=0` — Run with JIT disabled (assembly interpreter fallback).
- `STARVEJIT_DST_OWN_ALLOC=1` — Use StarveJIT's allocator instead of DST's `lua_Alloc`.
- `STARVEJIT_DST_DISABLE=1` — Bypass injection without removing `LD_PRELOAD` or `dbghelp.dll`.
- `STARVEJIT_DST_DEBUG=1` — Enable verbose panic/pcall/crash diagnostics.

## Advanced Profiler (`starvejit.profiler` & `bin/starvejit-prof`)

```lua
-- Inside DST (server or client console) or standalone Lua:
starvejit.profiler.start({ sample_us = 500, mode = "z", label = "stress" })
-- ... run gameplay / workload ...
local summary = starvejit.profiler.stop("/path/to/capture.sjprof") -- or .json for Perfetto directly
print(starvejit.profiler.format_summary(summary))
```

```bash
# Analyze, export, or generate offline interactive HTML5 report:
./bin/starvejit-prof report capture.sjprof
./bin/starvejit-prof perfetto server.sjprof client.sjprof -o merged.trace.json  # Synchronized Server+Client Perfetto
./bin/starvejit-prof speedscope capture.sjprof -o capture.speedscope.json
./bin/starvejit-prof html server.sjprof client.sjprof -o report.html

# Profile standalone Lua scripts or live dst-debugger (server / client / both):
./bin/starvejit-prof run script.lua --html /tmp/out.html
./bin/starvejit-prof capture --target both --duration 5 --out-dir /mnt/data/tmp_starvejit/cap
```

## Verified Performance Highlights (Linux x86-64)

- **Standalone vs PUC-Rio `lua5.1`**: 6×–27× speedup on `.lua` source, 4.5×–24× on `luac5.1`-compiled `.luac` bytecode, 1.5×–2.3× interpreter-only (`-joff`), and ~2.8× lower max GC frame pause (`0.221 ms` vs `0.622 ms`).
- **Live DST Dedicated Server (build `765779`, 16,600+ live world entities)**: Clean world generation, save interoperability with Stock DST, compiled `.luac` mod loading via `kleiloadlua`/`modimport`, bit-for-bit `math.random` & `pairs()` parity, **3.2×** speedup on C++-boundary `Ents`/`Transform:GetWorldPosition()` loops, and **20.2×** speedup on pure-Lua entity simulation loops.
