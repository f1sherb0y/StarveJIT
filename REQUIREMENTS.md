# StarveJIT Requirements

> **Scope:** Requirement decisions only. This document intentionally omits an implementation plan so architecture and task plans can evolve during development.

---

## 1. Project Overview & Foundation Decision

- **Name:** `StarveJIT`
- **Goal:** A JIT-accelerated Lua 5.1 engine tailored specifically for *Don't Starve Together* (DST), delivering LuaJIT 2–class performance for both Lua source code and Lua 5.1 bytecode while maintaining full behavioral parity with DST's official Lua 5.1 engine.
- **Chosen Foundation (Option A):** Custom fork of **LuaJIT 2.1**, extended with:
  1. A native Lua 5.1 bytecode (`\x1bLuaQ`) frontend/transpiler into LuaJIT 2's execution engine.
  2. A full DST Lua 5.1 parity runtime & compiler layer.
  3. A DST engine integration/injection layer.

---

## 2. Functional Requirements

### FR-1: Lua 5.1 Source Compilation & JIT Execution
- Compile and JIT-execute standard Lua 5.1 source code loaded from files, strings, or streaming reader functions.

### FR-2: Native Lua 5.1 Bytecode Loading & JIT Execution
- Accept, load, and JIT-execute standard PUC-Rio Lua 5.1 binary bytecode (`\x1bLuaQ`) transparently through **every** Lua 5.1 and DST loading path:
  - C API: `lua_load`, `luaL_loadbuffer`, `luaL_loadfile`, `luaL_loadstring`
  - Lua base/package APIs: `loadstring`, `load`, `loadfile`, `dofile`, `require` / `package.loaders`
  - DST APIs & entrypoints: `kleiloadlua`, `modimport`, `modinfo.lua`, `modmain.lua`, `modworldgenmain.lua`, `PrefabFiles` (`LoadPrefabFile`), `LoadScript` / `RunScript`, `ExecuteConsoleCommand`

### FR-3: Encrypted & Obfuscated Mod Compatibility
Support all four categories of encrypted/obfuscated DST mods:
1. **Standard `\x1bLuaQ` bytecode** shipped directly in `.lua` / asset files or decrypted at runtime into `loadstring` / `load`.
2. **Obfuscated / anti-decompiler `\x1bLuaQ` bytecode** (stripped debug info, dead code, non-structured control flow, unusual `LOADBOOL`/`TEST`+`JMP`/`FORPREP`/`CLOSURE` idioms).
3. **Pure-Lua VM-in-Lua obfuscators** (e.g., FiOne, Rerubi, IronBrew, Luraph, MoonSec, Prometheus, custom Lua VMs).
4. **Anti-LuaJIT / anti-tamper checks** (see FR-4 and PR-3/PR-4).

### FR-4: Stealth & Naming Isolation (`starvejit` instead of `*.jit`)
- **No `*.jit` exposure:** Do not expose `_G.jit`, `package.loaded.jit`, `package.preload.jit`, `ffi`, or any `*.jit` identifiers/modules in the standard Lua global or package tables visible to scripts and mods.
- **`starvejit` namespace:** Any StarveJIT-specific runtime control, configuration, or diagnostics API must use the **`starvejit`** name rather than `jit`.
- Scripts probing for LuaJIT via `jit` / `ffi` globals, `package.loaded`, or `string.dump` magic headers must observe standard DST Lua 5.1 behavior.

---

## 3. Full Parity Requirements (Hard Requirements)

Full behavioral parity with DST's official Lua 5.1 engine is a **hard requirement**.

### PR-1: Lua 5.1 Language & Standard Library Parity
- `LUAJIT_ENABLE_LUA52COMPAT` must remain **disabled**.
- **Implicit `arg` table (`VARARG_NEEDSARG` / `LUA_COMPAT_VARARG`):** Supported identically in **both** Lua source compilation and `.luac` bytecode loading (required e.g. by DST's `runmodfn` in `scripts/mods.lua`).
- **`setfenv` / `getfenv`:** Full support for function and numeric stack-level forms (`getfenv(level)`), used by DST's mod sandboxes and call-stack mod discovery (`scripts/modindex.lua`, `scripts/modutil.lua`).
- **`newproxy(true)`:** Full userdata proxy support enabling `__gc` and `__len` metamethods (`scripts/metaclass.lua`).
- **All Lua 5.1 APIs used by DST:** `module()`, global `unpack`, `loadstring`, `load`, `package.loaders`, `table.getn`, `math.atan2`, `math.pow`, single IEEE-754 `double` numeric type, and global `bit.*` (LuaBitOp).

### PR-2: Lua 5.1 Compiler & VM Limits
- Support Lua 5.1's full constant pool capacity (**up to $2^{18} = 262{,}144$ constants per function**, exceeding LuaJIT 2's default $2^{16} = 65{,}536$ limit).
- Support Lua 5.1's stack/register, local variable (200), and upvalue (60) limits per function without failing on transpiled functions near the limit.

### PR-3: `debug` Library & Call-Stack Parity
- **Exact stack-frame depth:** `debug.getinfo(level, ...)` must report the exact frame depth and `.what` classification expected by DST (e.g., `strict.lua`'s `debug.getinfo(2, "S").what` inside `_G.__index` / `_G.__newindex`).
- **Tail-call frame parity:** Match Lua 5.1's `debug.getinfo` tail-call frame behavior (including `func == nil` / stack-level counting semantics relied on by `scripts/modutil.lua` and obfuscated mods).
- **Reflection & upvalue hacking:** Preserve exact upvalue ordering/names (`debug.getupvalue` / `debug.setupvalue`), local variable names/scopes (`debug.getlocal` / `debug.setlocal`), and source line numbers (`lineinfo`) across both `.lua` source and transpiled `.luac` bytecode.
- **Debug hooks:** Support `debug.sethook` (call, return, line, and instruction-count hooks), including infinite-loop termination in `RunInSandboxSafeCatchInfiniteLoops` (`scripts/util.lua`).

### PR-4: `string.dump()` Bytecode Format Parity
- `string.dump(fn)` must emit standard **Lua 5.1 bytecode (`\x1bLuaQ`)**, matching official DST so header checks (`\27Lua`), function serialization (`scripts/dumper.lua`), and cross-VM round-tripping behave identically.

### PR-5: Deterministic `math.random` / `math.randomseed` Parity
- Match the exact PRNG sequence of official DST's Lua 5.1 on the target platform so identical worldgen seeds produce identical worlds.

### PR-6: Exact `pairs()` / `next()` Iteration Order Parity
- Match official PUC-Rio Lua 5.1's table/hash iteration order.
- **Known Engineering Constraint:** LuaJIT 2's assembly interpreter and tracing JIT are tightly coupled to LuaJIT's internal table layout and hash function. Preserving bit-for-bit PUC-Rio Lua 5.1 `pairs()` order without sacrificing PERF-1 (3×–50× JIT speedup) is a primary technical risk to evaluate carefully during design.

### PR-7: DST Engine C-API & Custom Binding Parity
- Drop-in ABI compatibility with the Lua 5.1 C API (`lua_*` / `luaL_*`) used by DST's C++ engine.
- Exact behavioral parity with Klei's engine hooks and customizations:
  - `kleiloadlua`, `kleifileexists`, `kleiregistermods`
  - Sandboxed `io.open` (restricted to the game's data tree)
  - `debug.traceback` integration with DST's crash reporter

---

## 4. Performance Requirements

- **PERF-1 (JIT Speedup):** Reach typical LuaJIT / LuaJIT 2 speedup (**3× – 50×** over PUC-Rio Lua 5.1) for **both**:
  - Plain Lua 5.1 source code (`.lua`)
  - Precompiled Lua 5.1 bytecode (`.luac`)
- **PERF-2 (Interpreter / Fallback Speed):** When JIT is disabled or traces abort (e.g., C-API boundaries or NYI paths), execution must still outperform PUC-Rio Lua 5.1 (targeting LuaJIT 2 interpreter-class speed, ~2×–4×).
- **PERF-3 (Frame Pacing / GC):** No severe GC stutter regressions compared to official DST; suitable for 60 FPS clients and long-running dedicated servers.

---

## 5. Platform & Delivery Scope

- **PLAT-1 (Primary Target):** **Linux x86-64** — standalone CLI/library first, then integration with DST Linux x86-64 client and dedicated server.
- **PLAT-2 (Future Portability):** Keep core VM, transpiler, and parity logic clean and portable for eventual Windows x86-64 (`bin64`) support.

---

## 6. Verification & Acceptance Requirements

### VER-1: Standalone Verification Gate (Before DST Integration)
StarveJIT must first ship and pass verification as a **standalone CLI (`starvejit`) + embeddable library** with:
1. **Conformance suite:** Lua 5.1 language test suite + DST-specific quirk regression tests (`arg`/`VARARG_NEEDSARG`, `setfenv`/`getfenv(level)`, `newproxy`, `strict.lua`, tail-call `debug.getinfo`, `pairs()` order, `math.random` sequences, `string.dump` `\x1bLuaQ` format, >65,536 constants, upvalue hacking, `debug.sethook`, `starvejit` stealth checks).
2. **Differential test harness:** Automated comparison against reference PUC-Rio Lua 5.1.4 on identical `.lua` sources, `.luac` bytecode files, and obfuscated bytecode fixtures.
3. **Benchmark suite:** Repeatable benchmarks measuring speedup vs. reference PUC-Rio Lua 5.1.4 on both `.lua` source and compiled `.luac` bytecode to verify the **3× – 50×** target.

### VER-2: DST Integration Gate
Once VER-1 passes, verify inside Linux x86-64 DST (dedicated server + client):
1. Clean boot, world generation (matching official DST seed output), and gameplay.
2. Compatibility with vanilla scripts, heavy modpacks, upvalue-hacking mods, and encrypted workshop mods.
3. Measurable Lua simulation / tick CPU time reduction in heavy late-game or modded worlds.
