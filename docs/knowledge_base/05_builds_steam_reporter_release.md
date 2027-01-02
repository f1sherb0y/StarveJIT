# 05 — Multi-Build Porting (`765779`..`770015`), Steamworks Teardown, Crash Reporter v2, Linux `glibc` & Workshop Publishing

> **Part of the [StarveJIT Engineering Knowledge Base](README.md).** Read this document before porting a new DST build, editing `dst/builds/`, `dst/inject/`, `dst/reporter/`, `dst/updater/`, `dst/telemetry/`, `dst/scripts/`, `tools/install.*`, or `tools/release/`.

---

## Part A: Build-Porting, Steamworks, Reporter & Release Architecture Mechanisms

### A.1 Single-Binary Multi-Build Dispatch & Zero-Crash Unknown-Build Fallback

StarveJIT ships **one** Linux shared library (`libstarvejit_dst.so`) and **one** Win64 proxy DLL (`dbghelp.dll`) that carry all active and historical compatibility DST build profiles simultaneously while guaranteeing **100% clean Vanilla fallback** whenever Klei pushes an unrecognized DST update.

1. **Declarative Multi-Build Manifest Store (`dst/builds/` + `tools/dst_build/store.py`)**:
   - `dst/builds/active_build.json` defines `active_build` (`"770015"`) and ordered `compatibility_builds` (`["768999", "768736", "768513", "765779"]`).
   - `dst/builds/luna_schema.json` stores the canonical 33-class `Luna<T>` method name order once; `dst/builds/common.json` stores shared defaults referenced via `"@common"` overlays inside each `dst/builds/<build>/build.json` (`format_version: 2`, deduplicating `-76,845 LOC` in `5c31388`).
   - `python3 tools/dst_build/cli.py sync` (`codegen.py`) generates:
     * Per-build headers in `dst/builds/<build>/`: `meta.inc` (binary fingerprints, `SJ_DST_SIMLUA_PROF_LINE`, 6 boolean contract flags, 45-class / 799-field `SJ_<CLASS>_{LIN,WIN}_OFF_<FIELD>` offsets, and `#include "prologues.inc"`), `prologues.inc` (416 `SJ_{LIN,WIN,WCLI}_{SIG,MASK,STOLEN}_*` macros), `linux_rvas.inc`, `linux_hooks.inc`, `win64_rvas.inc` (solved RVAs + 33 `Luna<T>` tables across server & client), `win64_hooks.inc`, and `win64_client.inc`.
     * Active aliases `dst/builds/active_*.inc` (including `active_prologues.inc`) and the compatibility dispatch table `dst/builds/compat.inc` (`SJ_COMPAT_BUILDS(X)`).
2. **Per-Variant Compilation of Only Profile-Dependent TUs (`dst/Makefile` + `dst/builds/variant.h`)**:
   - VM (`libstarvejit.a`), parity bindings (`sj_dst_bindings.c`), plugin host (`dst/plugins/`), and `dbghelp_proxy.c` are compiled **once** in build-agnostic form.
   - Only profile-dependent TUs (`sj_dst_inject.c` + `sj_dst_opt_linux.c` on Linux; `sj_dst_inject_win64.c` + `sj_dst_opt_win64_server.c` + `sj_dst_opt_win64.c` on Win64) are compiled once for `active_build` and once per `COMPAT_BUILDS` with `-DSJ_DST_VARIANT=<id> -include builds/variant.h`, which rewrites public entrypoints via `SJ_VARIANT(fn)` -> `fn_<id>` and redirects `builds/active_*.inc` includes to `builds/<id>/*.inc`.
3. **Linux Runtime Identification & Safe Bypass (`dst/inject/sj_dst_inject.c`)**:
   - Each compiled variant emits its own `static __attribute__((constructor)) starvejit_dst_inject_init(void)` in `.init_array`.
   - At `LD_PRELOAD` startup, each constructor walks the main PIE executable (`info->dlpi_name[0] == '\0'`) via `dl_iterate_phdr`, parses `PT_NOTE` (`NT_GNU_BUILD_ID`, 20 bytes), and compares `memcmp(build_id, g_expected_build_id, 20)`.
   - Only the single matching variant proceeds; before writing a single byte, it verifies `endbr64` (`f3 0f 1e fa`) at every one of the 6 C stdlib helpers (`math.random`, `math.randomseed`, `io.*`) and 116 Lua 5.1 C-API RVAs, allocates a `±1.5 GB` trampoline island via `mmap`, and patches `site + 4` with a 5-byte `jmp rel32`.
   - If Klei updates DST to an unknown Build-ID, **every** variant returns immediately with zero memory touched, running stock PUC-Rio Lua 5.1 cleanly.
4. **Win64 Runtime Identification, Atomic Rollback & Pure-C Proxy (`dst/inject/sj_win64_entry.inc`, `sj_dst_inject_win64.c`, `dbghelp_proxy.c`)**:
   - `DllMain(DLL_PROCESS_ATTACH)` calls `DisableThreadLibraryCalls` and `sj_start_host(base)`, probing `sj_try_profile(base)` (`770015`) followed by `sj_try_profile_<id>(base)` for each entry in `compat.inc`.
   - Each profile matches the host PE's `(TimeDateStamp, SizeOfImage, AddressOfEntryPoint)` against both `windows_client` (`dontstarve_steam_x64.exe`) and `windows_server` (`dontstarve_dedicated_server_nullrenderer_x64.exe`), then validates exact 4-byte instruction prologues on all 6 stdlib RVAs and 114 Lua C-API hooks.
   - Hook installation saves `saved[i][5]` before overwriting; if any `VirtualProtect` or prologue check fails mid-loop, `sj_unpatch_hooks(base, patched, saved)` atomically restores every modified byte and flushes the instruction cache.
   - Regardless of whether a build matches or falls back to Vanilla, `dst/inject/dbghelp_proxy.c` transparently forwards all 200 `dbghelp.dll` exports to `%SystemRoot%\System32\dbghelp.dll` (via `GetSystemDirectoryW`) using compiler-generated `.pdata`/`.xdata` slow resolvers and zero-frame `__attribute__((musttail))` indirect jumps, rejecting self-aliasing (`real == &__ImageBase`) if misconfigured.
5. **Workshop Companion Main Menu Status & Non-Intrusive Unknown-Build Hint (`workshop/modmain.lua`)**:
   - `workshop/modmain.lua` embeds `SUPPORTED_BUILDS = { ["770015"] = true, ["768999"] = true, ["768736"] = true, ["768513"] = true, ["765779"] = true }` (enforced in sync with `active_build.json` by `tools/check_repo_invariants.py`).
   - When `rawget(GLOBAL, "starvejit") == nil`:
     * On a **supported** build (`build_match`), `x32`, `linux_native`, `missing_fps_caps` (old DLL missing `v1.2.9+` FPS APIs), or `conflict_dlls` (co-loaded `Injector.dll` / `frida-gum.dll`), it shows a one-time dismissible `PopupDialogScreen` (`OfferInstall`, persisted via `TheSim:SetPersistentString("starvejit_setup_prompt", ...)`).
     * On an **unknown** newly-released DST build (`patch_pending`) or `osx`, it **suppresses automatic popups** so players are never nagged on Klei patch day, rendering only a subtle clickable top-right Main Menu badge (`"StarveJIT (Patch pending)"` / `"StarveJIT（等待适配）"` / `"StarveJIT (패치 대기 중)"`) explaining that StarveJIT safely bypassed native injection and fell back to stock DST.

---

### A.2 Automated Multi-Build Porter, 45-Class Unified ABI & Evolution (`765779` -> `770015`)

1. **Automated Porting & Static Binary Verification Pipeline (`tools/dst_build/`)**:
   - `RoleSolver` (`solver.py`): Disassembles old and new ELF64/PE64 binaries (`tools/bin_cfg/binary_disasm.py`), joins `UNW_FLAG_CHAININFO` chained `.pdata` fragments (`pe_elf.py`), normalizes code spans by zeroing `rel32` and `[rip+disp32]` displacements, seeds `Luna<T>` `(entry_rva, mfunc_rva, sfunc_rva)` directly by `(class_name, method_name)` across all 33 classes, matches functions via exact normalized hashes, unique string xrefs, vtable quad-tuples (`.data.rel.ro` / `.rdata`), Bidirectional Call-Graph Propagation, and structural instruction sequence alignment, plus generic structural anchors (`derive_linux_structural_rvas`, `derive_win64_phys_motion_vtbl`, `derive_win64_query_vis_call`, `derive_win64_client_fps_rvas`, `derive_win64_build_and_proc_islands`).
   - `layouts.py` + `layout_specs_ext.py` + `dst/opt/sj_dst_abi.h`: Declaratively extracts and verifies 799 field offsets across **45 C++ classes** (all 42 Klei engine, component, simulation, network, filesystem, and Win64 client renderer classes plus 3 Bullet classes) on both SysV GCC (`LIN_OFF`) and Win64 MSVC (`WIN_OFF`), exposing typed zero-cost accessors (`SJ_ABI_RD`, `SJ_ABI_WR`, `SJ_ABI_PTR`) and exact binary container layouts (`SjGccTagSet` `0x50`B, `SjMsvcMapNode16` with `_Color` at `+0x28` and `_Isnil` at `+0x29`). Hardcoded `SJ_DST_TARGET_BUILD_NUM` `#if` branches and hardcoded Klei prologue arrays / interior hex deltas in `dst/opt/` are banned (`tests/dst/test_dst_build.py`, `tests/dst/test_auto_port_generator.py`).
   - `prologues.py` + `prologue_specs.py`: Computes 416 verified instruction-aligned `SJ_{LIN,WIN,WCLI}_STOLEN_*` lengths (`>= 5` on Linux and Win64 near-island detours, `>= 14` on absolute detours), `SJ_{LIN,WIN,WCLI}_SIG_*` byte signatures, PC-relative `SJ_{LIN,WIN}_MASK_*` masks, and fail-closed cross-build x86-64 opcode-skeleton equivalence (`refresh_and_verify_ported_hooks`), rejecting any stolen window that splits an instruction or contains an unrelocated RIP-relative memory operand or relative branch outside the window.
   - `extract.py` + `verify_all.py` + `tools/verify_win64_rvas.py` + `tools/verify_bin_cfg.py`: Generically extracts `SJ_DST_SIMLUA_PROF_LINE` across all 3 roles and runs fail-closed 3-role binary verification checking ELF Build-ID / PE headers, SHA-256 + `alt_sha256`, required Win64 server load-time imports (`msvcr90.dll!_onexit`, `msvcr90.dll!exit`, `steam_api64.dll!SteamGameServer_Shutdown`, `dbghelp.dll`), all 116/114 Lua C-API hooks, 33 `Luna<T>` method tables, 45-class layouts (`1,115` binary checks/build), `btMotionState` vtable slots, 568 prologue checks/build, and Check A/B/C static CFG no-Lua-reentry proofs on all `IR_CALLXS` Direct-Bridge intrinsics.

2. **Chronological DST Build Matrix (`765779` .. `770015`)**:

| Build | StarveJIT Release | Linux `NT_GNU_BUILD_ID` | Win64 Server `(TS, Size, EP)` | Win64 Client `(TS, Size, EP)` | Key Klei Binary / Layout / Contract Shifts |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`765779`** | v1.0.0 (`739cff6`) | `f8a0fb2ca6c36a0f98186e6eb3f9f35d9778b76e` | `0x6b0f53a4`, `0x006d4000`, `0x43a0ac` | `0x6b0f537a`, `0x00773000`, `0x4acb7c` | Baseline 64-bit build. All 6 boolean contracts `false`; `phys_setshape_dup_len` = Linux `40` / Win64 `39`. |
| **`768513`** | v1.2.8 (`3d8fc3a`) | `b51199e5f579c6d397bee021e70e6ff9d43eb993` | `0x6b2338df`, `0x006da000`, `0x43e8ac` | `0x6b23390c`, `0x00779000`, `0x4b1d8c` | Winter's Feast major ABI shift: (1) `cPhysicsComponent` inserted `mRelatedComponents` (`+0x38` Linux / `+0x40` Win64 shift; `body` crossed signed `disp8` `0x78 -> 0xb0/0xb8`, widening `phys_setshape_dup_len` to `46/46`; `phys_setshape_checks_related_list = true`); (2) `cAnimStateComponent` `+0x40` shift (`hidden_begin 0x130->0x170` Lin, `0x140->0x180` Win), `cDrawableAnim` Win64 `+0x3c` (`time 0x118->0x154`, `ui 0x128->0x164`), `cUITransformComponent` shrank (`-0x38` Lin / `-0x20` Win); (3) `cAnimManager::FindBuild`/`FindAnim` added trailing `uint8_t log_on_miss` (`anim_find_has_log_flag = true`); (4) Linux `cEntity::RegisterNetVar` changed `void -> bool` (`linux_register_netvar_returns_bool = true`); (5) `Transform` wrappers added `ComponentProxy::Validate` (`transform_wrappers_validate_proxy = true`). |
| **`768736`** | v1.2.8 (`3d8fc3a`) | `7afd745b5c312d15e9e2afee5c751ac15afd277e` | `0x6b25aa2e`, `0x006da000`, `0x43e85c` | `0x6b25aa3e`, `0x00779000`, `0x4b1d5c` | Hotfix build: identical C++ struct layouts and contracts to `768513`, shifted code/data RVAs. |
| **`768999`** | v1.2.12 (`b238f7c`) | `4a44440eb7f982022a0ca40352427f74ff442ea2` | `0x6b29dc1e`, `0x006de000`, `0x4412bc` (dual `322330`/`343050` SHA-256) | `0x6b29dc29`, `0x0077e000`, `0x4b466c` | (1) `cEntityManager` inserted `mMovedEntities` queue (`+0x18` Linux / `+0x20` Win64 shift after `awake_ents_end`: `spatial_hash` Lin `0x1b0->0x1c8`, Win `0x208->0x228`; `sleep_on` Lin `0x220->0x238`, Win `0x268->0x288`); (2) `UpdateEntityPosition` deferred sleep queue threshold `dist_sq > 1.6e10f` when `sleep_on == 0` (`em_deferred_pos_sleep = true`); (3) Duplicate `Entity:Add*` reuses existing `Ents[guid][comp_cn]` proxy userdata (`addcomp_reuses_existing_proxy = true`) & inlined `GetComponentById`; (4) Dual Authenticode signatures (`sha256` + `alt_sha256`) between Steam App `322330` and `343050` Windows Dedicated Server EXEs. |
| **`770015`** | v1.3.0 (`460a4e3`) | `6896e82d8d9d4a1875adc8c4c6038ffd4363c002` | `0x6b32a91b`, `0x006de000`, `0x4415ec` (dual `322330`/`343050` SHA-256) | `0x6b32a91b`, `0x0077e000`, `0x4b4a2c` | Same 19-class offsets & 6 contracts as `768999`; shifted RVAs across all 3 binaries; added `bullet.phys_motion_vtbl` structural `.rdata` auto-anchor (fixing drifted RVAs in `768513..768999`); parameterized 4 `BitStream::Write` `call rel32` signatures in `dst/opt/linux/17a_wake_pacing.inc` via `SJ_REL32_BYTES(...)`. |

---

### A.3 Steamworks Lifecycle, Windows Teardown & `steam_appid.txt` Staging Rules

1. **Host-CRT `SteamGameServer_Shutdown` Subscription (`STARVEJIT-2N`, `dst/inject/sj_dst_inject_win64.c`, `sj_dst_inject.c`)**:
   - Dedicated servers (both standalone and self-hosted Master/Caves child shards spawned by a GUI client) can initialize Steamworks GameServer (`SteamGameServer_Init`, spawning Steam's background async file-writer/IPC worker thread) without calling `SteamGameServer_Shutdown()` on offline, logged-out, or abrupt exit paths. If `steamclient64.dll` unloads during `ExitProcess` while the GameServer pipe is still open, Steam triggers `__fastfail` (`0xc0000409` `STATUS_STACK_BUFFER_OVERRUN`).
   - **Ordering invariant**: `SteamGameServer_Shutdown()` MUST NOT run inside `lua_close` (which runs on mid-process world resets and before DST's own post-Lua C++ Steam teardown), and MUST NOT run inside `dbghelp.dll`'s MinGW CRT `atexit` or `DllMain(DLL_PROCESS_DETACH)` (too late, under the Windows loader lock).
   - **Win64 implementation**. On a dedicated server, `sj_dst_lua_close` calls `sj_win64_register_steam_cleanup()`. `InitOnceExecuteOnce` registers `sj_finish_steam_server` on the host's `msvcr90.dll!_onexit` list. At normal exit, the callback checks the VM, panic and fault guards before querying the Steam pipe. It pins loaded Steam modules before shutting down a remaining connection (Entry 28).
   - **Linux parity**: `sj_dst_inject.c` declares weak symbols `SteamGameServer_GetHSteamPipe` and `SteamGameServer_Shutdown`; if a GameServer pipe is live at `sj_dst_lua_close`, `pthread_once` registers `atexit(sj_finish_steam_server)` so Steam's worker thread terminates before global C++ static destructors tear down internal queues.
2. **Upstream Valve `crashhandler64.dll` Concurrent Local Shard Teardown Quirk**:
   - When running **two concurrent local Windows Dedicated Server shards** (Master + Caves) on the same Windows host while the desktop `steam.exe` client is running in Session 1, the *second* shard to exit can terminate with `-1073740791` (`0xc0000409`) at `crashhandler64.dll+0x39b49` *after* DST logs `Shutting down` and *after* StarveJIT logs `Steam game server at exit: (already closed|closed remaining connection)`, with zero `.dmp` written.
   - Verified identically on 100% stock Vanilla Windows DST (upstream Valve `crashhandler64.dll` shared-desktop-Steam IPC race). E2E harnesses (`dedi_heavy_mods_1504.ps1`) verify clean `Shutting down` + `Steam game server at exit:` + zero `.dmp`, while `monitor_win.cpp` (`STARVEJIT-2R`) retains unloaded DLL module spans so post-`FreeLibrary` faults inside `crashhandler64.dll` are attributed to `external_module:crashhandler64.dll+0x...` rather than StarveJIT.
3. **`steam_appid.txt` (`322330`) Client-vs-Server Staging Invariant**:
   - **GUI Client (`dontstarve_steam_x64.exe`)**: Launching directly from an isolated/staged `bin64\` directory without `steam_appid.txt` causes `SteamAPI_RestartAppIfNecessary(322330)` to abort the process and ask Steam to relaunch the default Steam library copy (popping a Steam relaunch confirmation dialog). Staged Client `bin64\` directories **MUST** write `steam_appid.txt` containing `322330` (ASCII, no trailing newline).
   - **Dedicated Server (`dontstarve_dedicated_server_nullrenderer_x64.exe`)**: Staged Dedicated Server `bin64\` directories **MUST NOT** contain `steam_appid.txt` (`322330`); forcing Client AppID `322330` onto the dedicated server binary collides with a running desktop `steam.exe` client and breaks GameServer initialization.
4. **Unified Environment Variable `=0` Parsing (`dst/inject/sj_dst_env.h`)**:
   - Both Linux and Win64 injectors share `sj_env_is_true(name)` (`v && v[0] != '\0' && strcmp(v, "0") != 0`) and `sj_env_is_false(name)` (`v && strcmp(v, "0") == 0`), guaranteeing `STARVEJIT_DST_DISABLE=0`, `STARVEJIT_DST_AUTO_GC=0`, `STARVEJIT_DST_DEBUG=0`, and `STARVEJIT_DST_JIT=0` behave identically across OSes instead of treating `"0"` as set/truthy.

---

### A.4 Crash Reporter v2, Shared Telemetry & `diagnose_windows.bat` Architecture

1. **In-Process Telemetry + Out-of-Process Monitor (`dst/telemetry/`, `dst/reporter/`)**:
   - The injected DST process creates a fixed-layout shared-memory segment (`SJSharedTelemetry`, `version = 4`, `SJ_TELEMETRY_MAGIC = 0x544a5353u`) via `CreateFileMappingW` (Win64) or anonymous/temp `mmap` fd (Linux) and spawns `StarveJIT\StarveJITReporter.exe` (Win64/Proton) or `StarveJIT/starvejit-reporter` (Linux) out-of-process with zero third-party SDKs.
   - Transport uses native WinHTTP (`monitor_win.cpp` / `transport.cpp`) on Windows/Proton and `dlopen("libcurl.so.4")` on Linux, writing Sentry envelopes with a file-locked offline retry cache (`<= 16` files / `<= 25 MiB`) and per-session quota (`kMaxReportsPerSession = 5`). Opt-out is honored via `STARVEJIT_REPORTS=0`, `<cache>/reporting.disabled`, `--disable`/`--enable`/`--status`, or the bilingual Windows toggle dialog (`StarveJITReporter.exe` double-click).
2. **Win64 VEH First-Fault Observation, JIT Live Minidump Handshake & Dump-less Unwinding**:
   - `dst/telemetry/sj_reporter_win64.h` installs `AddVectoredExceptionHandler(1, sj_observe_exception)`. The observer in `dst/telemetry/sj_win_crash.h` always returns `EXCEPTION_CONTINUE_SEARCH` so Klei's own handler still runs. First-chance records become crash evidence only on a matching nonzero Windows exit code (Entry 29).
   - The observer serializes writers with `g_sj_veh_busy`, preserves the primary hardware fault through nested unwinding, and publishes registers, `crash_mcode` and up to 32 `crash_bt` addresses before optional enrichment. The telemetry page holds up to three `crash_imgs` PE records.
   - If the range table fills, `sj_win64_trace_lookup` uses `TryAcquireSRWLockShared(&slot->lock)` and `slot->owner_tid` to query only the faulting thread's Lua states. A trace match supplies `crash_trace_no`, `crash_trace_loc` and the missing `SJ_RANGE_TRACE_MCODE` range.
   - For JIT or trampoline faults other than breakpoints and stack overflows, the VEH signals `Local\StarveJITCrashReq_<pid>` and waits up to 2,000 ms for `Local\StarveJITCrashAck_<pid>`. Only a successful signal reserves the live dump.
   - Even when **no minidump is attached** (missing, `>20 MiB` full-memory dump, unmapped `RIP`, JIT-only stack, post-`FreeLibrary` fault like `crashhandler64.dll+0x47bd`, or no-VEH `0xC0000374` `STATUS_HEAP_CORRUPTION`), `monitor.cpp` emits Sentry `debug_meta.images` (combining `crash_imgs[]`, retained live/unloaded `sample_images()`/`/proc/<pid>/maps`, and on-disk PE header reads) so server-side Breakpad `.sym` symbolication always resolves `dbghelp.dll` / `libstarvejit_dst.so` and host binary frames.
3. **Linux Signal Chaining (`dst/telemetry/sj_linux_crash.h`)**:
   - Installs `SA_SIGINFO | SA_ONSTACK | SA_RESETHAND` handlers on `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, `SIGABRT` with a dedicated `sigaltstack`, captures async-signal-safe `RIP`/GPRs and `libunwind.so.8` (`unw_init_local` / `unw_step`) backtraces into `SJSharedTelemetry`, and chains to any prior handler or re-raises the default kernel signal.
4. **Log Parser & Exit Classification State Machine (`dst/reporter/log.cpp`, `monitor.cpp`)**:
   - Incrementally tails `client_log.txt` / `server_log.txt`, tracks session phase (`startup`, `menu`, `worldgen`, `loading`, `gameplay`), folds repeated lines, extracts full mod/script Lua tracebacks + `Local Variables`, and filters noise:
     * Interactive/remote console typos (`ReceiveRemoteExecute` / `Remote execute:` same-second `pcall` errors and 1-frame `[string "..."]:1` snippets without `LUA ERROR stack traceback:`).
     * Re-dumped error wrappers (`[CRSM]`, `[workshop-2189004162 (Insight)]:` `Text:\t`, `----ErrorTraceStart By LogUpLoad---`, `scripts/stacktrace.lua` `inCaseOfPanic = "..."`, standalone `print(debug.traceback())`).
     * Intentional non-crash exits: post-`lua_close` teardown `exit(1)` (`~ShardLuaProxy()` / `~NetworkLuaProxy()` / `[Shard] Stopping shard mode` / `[Steam] Auth ticket cancelled`, reset on `\tLoad FE\t`), server missing-token refusal (`"!!!! Your Server Will Not Start !!!!"`), and post-`LuaError` dedicated server `DisplayError()` `exit(6)` (even when Klei writes a non-exception `.dmp written` marker).
   - Uses non-`0x` symbolic exit fingerprint tokens (`STATUS_ACCESS_VIOLATION`, `STATUS_STACK_BUFFER_OVERRUN`, `exit-%08x`) so Sentry's server-side `<hex>` scrubber never merges distinct Windows exit codes, classifies no-dump `0xcfffffff` as `GameHang`, suppresses standalone `0xffffffff` (`TerminateProcess(-1)`) without crash evidence, and enumerates **live loaded process modules** (`CreateToolhelp32Snapshot` / `EnumProcessModulesEx`) rather than disk files in `bin64\` when tagging `third_party_dlls`.
5. **Read-Only Windows Diagnostic Polyglot (`dst/scripts/starvejit-dst-win64-diagnose.bat`)**:
   - Self-contained CRLF, BOM-free, 100%-ASCII-preamble `.bat` + embedded PowerShell 2.0–7+ polyglot (`#__STARVEJIT_PS__`) with pure-batch fallback when PowerShell is unavailable.
   - Prioritizes DST Client (`322330`) over standalone Dedicated Server (`343050`), inspects PE headers (`Machine`, `TimeDateStamp`, `SizeOfImage`, `EntryPoint`), detects `Mark-of-the-Web` (`Zone.Identifier` ADS) vs actual load blocks, checks prohibited dynamic MinGW runtime DLL imports, redacts tokens/IPs/paths, filters Windows Event Log Application Error (`1000`) and WER (`1001`, `P3:` hex PE `TimeDateStamp`) against the installed DST EXE's exact `TimeDateStamp` so stale historical crashes from older DST builds are never misattributed, and uploads a diagnostic envelope to Sentry returning a one-line Report ID.

---

### A.5 Linux `glibc <= 2.29` Container Portability & ELF64 ABI Gate

1. **Problem Space**: Modern build hosts (GCC 14/15 + `glibc 2.38+`) silently emit symbol versions from `GLIBC_2.32` through `GLIBC_2.38` (`__isoc23_strto*`, `__isoc23_*scanf`, `fmod`/`fmodf`@2.38, `arc4random*`@2.36 from `libstdc++.a`, `hypot*`/`__memcmpeq`@2.35, `__libc_start_main`@2.34 with `init == NULL` in `Scrt1.o` + merged `libdl`/`libpthread`, `stat`/`fstat`/`lstat`@2.33, `__libc_single_threaded`@2.32), causing `GLIBC_2.38 not found` startup failures on Debian 12 (`glibc 2.36`), Ubuntu 22.04 (`2.35`), Debian 11 (`2.31`), and Ubuntu 20.04 (`2.31`) dedicated server containers.
2. **Defense-in-Depth Mechanism (`vm/src/sj_glibc_compat.{c,mk}`, `dst/Makefile`, `dst/reporter/CMakeLists.txt`)**:
   - Compiles `sj_glibc_compat.c` with **`-fno-lto -fno-builtin -fvisibility=hidden`** (preventing GCC LTO from bypassing `--wrap` or constant-folding/re-emitting `@GLIBC_2.38` intrinsics) and links with `-Wl,--wrap=...`:
     * Pins `strtol`, `strtoll`, `strtoul`, `strtoull`, `sscanf`, `fscanf`, `__isoc99_sscanf` (and `__isoc23_*` aliases) to `@GLIBC_2.2.5` / `@GLIBC_2.7`.
     * Implements IEEE-754 bit-exact pure-C `fmod`/`fmodf` and scaling `hypot`/`hypotf`, byte-loop `__memcmpeq`, `syscall(__NR_getrandom)` fallback for `arc4random*`, `__fxstat`/`__xstat`/`__lxstat`/`__fxstatat`@`GLIBC_2.2.5` wrappers for `stat*`, and a `GLIBC_2.2.5` `__libc_start_main` shim supplying a non-NULL dummy `init` callback when `glibc <= 2.33` runs binaries linked against modern `Scrt1.o`.
   - Links `starvejit-reporter` with `-static-libstdc++ -static-libgcc -Wl,-Bsymbolic` (eliminating `libstdc++.so.6` / `GLIBCXX_3.4.30+` mismatches) and passes `-Wl,--no-as-needed -l:libdl.so.2 -l:libpthread.so.0 -Wl,--as-needed` so `DT_NEEDED` entries exist on pre-`2.34` dynamic linkers.
3. **Hard Release Gate (`tests/dst/check_release_packages.py` + `tools/release/build_pgo.sh`)**:
   - Parses raw ELF64 `PT_DYNAMIC`, `SHT_GNU_verneed`, and `.dynsym` on every shipped Linux binary (`libstarvejit_dst.so`, `starvejit-reporter`), enforcing: `GLIBC <= 2.29`, `GCC <= 4.3.0`, zero `GLIBCXX_*` / `CXXABI_*` / `GLIBC_PRIVATE`, zero `libstdc++.so*` `DT_NEEDED`, mandatory `libdl.so.2` & `libpthread.so.0` `DT_NEEDED`, and zero leaked `__isoc23_*`, `__wrap_*`, or `__libc_single_threaded` dynamic symbols.

---

### A.6 Installers, Script Encoding Rules, Stripping / Breakpad `CODE_ID`, and Steam Workshop Publishing

1. **Cross-Platform Installers & Script Encoding Invariants (`tools/install.{sh,ps1}`, `dst/scripts/`, `tools/check_repo_invariants.py`)**:
   - **Windows `.bat` (`install_windows.bat`, `uninstall_windows.bat`, `diagnose_windows.bat`)**: Enforced **CRLF (`\r\n`), NO UTF-8 BOM, and 100% ASCII** (launcher preamble in `diagnose.bat`). UTF-8 BOM breaks byte 0 (`'\xef\xbb\xbf@echo' is not recognized`); bare LF corrupts `cmd.exe` `goto`/loop byte-offset seeks; non-ASCII bytes in `cmd.exe` mojibake or misparse under GBK/OEM codepages. `findstr` checks on `dbghelp.dll` `pushd` into the directory and pass the ASCII relative filename `dbghelp.dll` because `cmd.exe` `findstr` fails on non-ANSI Unicode path arguments.
   - **Windows `.ps1`**: Windows PowerShell 5.1 reads BOM-less `.ps1` files in the legacy system ANSI codepage (e.g. CP936/GBK), corrupting UTF-8 CJK characters into syntax errors, but fails to parse a BOM when the script arrives as a string through `irm ... | iex`. `tools/install.ps1` is used both ways, so it is enforced **ASCII-only without a BOM** (Chinese text as `\uXXXX` in `$zh`). `tests/dst/test_win64_setup.ps1` stays **UTF-8 WITH BOM (`\xef\xbb\xbf`)**. Both online installers use `releases/latest/download/` links instead of `api.github.com` (60 anonymous calls per hour per address). `install.ps1` explicitly enables `[Net.ServicePointManager]::SecurityProtocol = Tls12`, passes `-UseBasicParsing` (so Windows without IE first-run never hangs), reads `libraryfolders.vdf` / `appmanifest_322330.acf` as `[Text.Encoding]::UTF8`, ranks multi-library installs by highest `buildid`, fails closed on exact-token `SHA256SUMS.txt` verification, backs up non-StarveJIT `dbghelp.dll` to `dbghelp.dll.bak` (refusing if `.bak` already exists), and rolls back atomically on locked files.
   - **Linux / Proton / Steam Deck (`tools/install.sh`)**: Discovers Steam roots across native, Flatpak, Snap, `.desktop`, and custom URL handlers; resolves `compatdata/322330/pfx/user.reg` across multi-library Steam setups; performs surgical line-level edits to `[Software\\Wine\\DllOverrides]` (`"dbghelp"="native,builtin"`) preserving existing user overrides and backing up pre-existing overrides so uninstall restores exact prior state.
   - **Static MinGW Runtime Rule**: `dbghelp.dll` and `StarveJITReporter.exe` link with `-static -static-libgcc [-static-libstdc++]`. `stage_reporter.sh`, `check_release_packages.py`, `install.ps1`, `install_windows.bat`, and `diagnose_windows.bat` all reject any binary importing `libwinpthread-1.dll`, `libgcc_s*.dll`, `libstdc++-6.dll`, `libssp-0.dll`, or `libgomp-1.dll`.
2. **Release Binary Stripping & Breakpad `--image` `CODE_ID` Matching (`tools/release/stage_reporter.sh`, `reporter_symbols.py`)**:
   - `stage_reporter.sh` runs `llvm-strip --strip-all` (or `x86_64-w64-mingw32-strip` / `strip`) on staged binaries (keeping unstripped build outputs in `lib/` & `build/`), shrinking the unpacked Workshop native bundle from `12.39 MB` to `~7.8 MB` alongside `-Os -ffunction-sections -fdata-sections -Wl,--gc-sections` on the reporters.
   - **PE64 `CODE_ID` trap**: On Windows PE64 (`dbghelp.dll`, `StarveJITReporter.exe`), stripping `.debug_*` sections reduces `OptionalHeader.SizeOfImage`, which changes the Windows minidump `CODE_ID` (`%08X%x` = `TimeDateStamp` + `SizeOfImage`), whereas `PDBGUID` + `PDBAge` (`debug_id`) and `ImageBase` remain unchanged. `tools/release/reporter_symbols.py` reads `.symtab`/DWARF function names from the unstripped build binary while accepting `--image <shipped_stripped_binary>` to verify `(system, debug_id, base)` match and emit the **shipped** binary's `INFO CODE_ID`, verified by `tests/dst/check_release_packages.py`.
3. **Steam Workshop Native `ISteamUGC_v016` Publisher (`tools/release/publish_workshop.py`)**:
   - Bypasses `steamcmd +login ... +workshop_build_item` completely because: (1) `steamcmd` VDF cannot update Workshop tags, leaving stale `version:<old>` that mismatches `modinfo.lua` and traps all subscribers in an infinite `"Mod Out of Date"` download loop; (2) `steamcmd +login` kicks the running desktop Steam session offline and breaks Steam Cloud Sync.
   - Connects directly to the running desktop Steam client (`SteamAppId=322330`) via `ctypes` + `libsteam_api.so`, driving `ISteamUGC_v016` & `ISteamUtils_v010` with explicit MSVC/SysV 4-byte-packed callback structs (`_pack_ = 4`, plus `_layout_ = "ms"` on Python 3.14+).
   - Uploads `"english"` primary first (populating Steam's global fallback title/description, content folder, `preview.png`, visibility, and exact tag set `["client_only_mod", "tweak", "utility", "version:<ver>"]`), then applies `"schinese"`, `"tchinese"`, and `"koreana"` metadata-only updates, supports `--dry-run` / `--tags-only` / `--descriptions-only`, reports partial multi-language state via `WorkshopPublishError`, and polls `ISteamRemoteStorage/GetPublishedFileDetails/v1/` until `version:<ver>` is confirmed live.
   - Enforces Steam Workshop BBCode invariants (`<= 8,000` UTF-8 bytes per `description_*.txt` so Steam never rejects with `k_EResultInvalidParam (8)`, and zero `[code]...[/code]` tags which Steam renders as broken full-width block boxes).

---

### A.7 Cross-Platform Zero-Wait Native Auto-Updater (`dst/updater/`, `dst/inject/`, `tools/release/updater_manifest.py`)

1. **Zero-Wait (`0 ms` Network Block) & Zero-CDN Two-Tier Source Model**:
   - Enabled by default everywhere (`STARVEJIT_AUTO_UPDATE=1`; opt-out via `STARVEJIT_AUTO_UPDATE=0` or `StarveJIT/updates.disabled`; automatic dormancy for `install_source=workshop` installs when a structurally complete `appworkshop_322330.acf` confirms Workshop `3853257361` was unsubscribed and deleted).
   - **Tier 1 (Local Steam Workshop `3853257361`)**: Discovers Workshop content without waking dead/network drives (`-ugc_directory`, sibling `../../../workshop/content/322330/3853257361`, dedicated server `ugc_mods/`, and Steam `libraryfolders.vdf` `322330` lookup). If Steam already synced a newer signed version on disk, `< 2 ms` startup staging copies and SHA-512-verifies the payload into `StarveJIT/engines/<ver>/` with **zero extra download**.
   - **Tier 2 (Direct GitHub Releases Background Worker)**: Game startup spawns `StarveJITReporter.exe --auto-update` (Win64/Proton) or double-forks `starvejit-reporter --auto-update` with `LD_PRELOAD` scrubbed (Linux, restricted strictly to `/proc/self/exe` == `dontstarve_dedicated_server_nullrenderer_x64`) — **even when `STARVEJIT_REPORTS=0` or when Klei ships an unmatched new DST build (`--force-check`)**.
2. **Post-Loader-Lock Win64 Engine Chaining & Linux Pre-`exec` Promotion**:
   - **Win64 (`dst/inject/sj_win64_entry.inc`)**: `DllMain(DLL_PROCESS_ATTACH)` never calls `LoadLibrary`, `CreateProcess`, or CRT `getenv` under the Windows Loader Lock; when loaded at startup (`reserved != NULL`) as `dbghelp.dll` inside DST Client or Dedicated Server, it installs a one-shot 14-byte `AddressOfEntryPoint` hook (`sj_win64_ep_thunk`, preserving `rax..r11`, `xmm0..xmm5`, 16B stack alignment, 32B shadow space, and `.seh_proc` unwind metadata). At AEP (after Loader Lock release, before CRT/Lua init), `sj_win64_ep_bootstrap` restores the original 14 bytes, selects the newest healthy compatible engine (`StarveJIT/engines/<ver>/starvejit_engine.dll` or self `dbghelp.dll`), activates it via `starvejit_win64_activate`, and spawns `--auto-update`.
   - **Linux (`dst/scripts/starvejit-dst-launch`, `dst/inject/sj_dst_inject.c`)**: `starvejit-dst-launch` runs `starvejit-reporter --apply-local` (with `LD_PRELOAD` scrubbed) before `exec`ing DST so staged updates activate on the current server boot; post-exit root promotion uses atomic `previous/` backup snapshots with reverse rollback on any rename/state-commit error.
3. **Cryptographic Integrity, `--self-test` & 2-Strike Pending-Boot Rollback (`dst/updater/`)**:
   - `dst/updater/sj_minisign.c` implements dependency-free SHA-512, BLAKE2b-512, Ed25519 (rejecting non-canonical `S >= L`, `y >= p`, `-0`, and small-order torsion `[8]A == O` & `[8]R == O`), and `minisign` 0.12 dual-layer (`"ED"` BLAKE2b + trusted-comment global signature) verification before parsing any JSON byte (`starvejit:dst:x64:<version>`). Observing a valid cold-spare signature (`tools/release/updater_spare.pub`) durably sets `primary_revoked=1` in `updater.state`, permanently revoking `tools/release/updater_primary.pub`.
   - `dst/updater/sj_archive_min.c` extracts `.zip` and `.tar.gz` in pure C, cross-checking ZIP Local File Headers against the Central Directory and rejecting symlinks, hardlinks, ZIP64, trailing concatenated GZIP data, path traversal, and >32/64 MiB payloads.
   - Before promoting any candidate engine, the worker runs `starvejit_engine_self_test` (`--self-test`, protected by `lua_cpcall` with distinct exit code `SJ_UPDATER_SELF_TEST_NO_MATCH = 3` for healthy target-build mismatch vs `1` for broken engine). On boot, per-role (`client` vs `server`) live-PID-aware pending-boot records mark healthy after 60 simulation ticks (or clean `lua_close`) and automatically quarantine/roll back a staged engine after 2 consecutive startup crashes.

---

## Part B: Complete Issue Postmortem Entries

### B.1 Multi-Build Porting & Binary ABI Evolution (`765779` -> `770015`)

#### Entry 1: DST Build `768513` & `768736` Winter's Feast Multi-Build ABI/Contract Shift & Unknown-Build Fallback
1. **ID / Commit SHA / Context**: Commits `3d8fc3a` (`v1.2.8`) & `df9ff50`; DST Builds `768513` (Winter's Feast) and `768736` (hotfix) alongside `765779`.
2. **Exact Symptom**: When Klei released Build `768513` (and `768736`), single-build `765779` RVAs no longer matched, and direct port attempts without layout/contract extraction hit 5 binary ABI changes: `cPhysicsComponent` field shifts (`+0x38` Linux / `+0x40` Win64) crossing x86 signed 8-bit displacement `0x80` on `mBody`, `cAnimStateComponent` `+0x40` and Win64 `cDrawableAnim` `+0x3c` shifts, `cAnimManager::FindBuild`/`FindAnim` gaining a 3rd `bool log_on_miss` argument, Linux `cEntity::RegisterNetVar` changing return type `void -> bool`, and `Transform` Lua wrappers adding `ComponentProxy::Validate`. Users on unported Klei updates also needed clear non-intrusive status feedback after graceful Vanilla fallback.
3. **Root Cause**: Klei inserted `mRelatedComponents` into `cPhysicsComponent` (and guarded `SetSphere`/`SetCapsule`/`SetCylinder` when non-empty), expanded `cAnimStateComponent`/`cDrawableAnim`, shrank `cUITransformComponent`, added `log_on_miss` to `FindBuild`/`FindAnim`, added duplicate-NetVar boolean return/logging on Linux `RegisterNetVar`, and added proxy validation in `Transform` wrappers.
4. **Invariant / Fix**:
   - Introduced multi-profile compilation (`dst/builds/active_build.json`, `dst/builds/variant.h`, `dst/builds/compat.inc`, `dst/Makefile`) and 5 explicit per-build contract macros (`SJ_DST_CONTRACT_PHYS_SETSHAPE_RELATED_GUARD`, `SJ_DST_CONTRACT_ANIM_FIND_HAS_LOG_FLAG`, `SJ_DST_CONTRACT_LINUX_REG_NV_RETURNS_BOOL`, `SJ_DST_CONTRACT_TRANSFORM_VALIDATE_PROXY`, plus `phys_setshape_dup_len` `40/39 -> 46/46`) in `dst/builds/{765779,768513,768736}/build.json` and `tools/dst_build/verify_all.py`.
   - Verified zero-touch Vanilla fallback on unknown builds in `dst/inject/sj_dst_inject.c` & `dst/inject/sj_win64_entry.inc`, and added non-intrusive `"StarveJIT (Patch pending)"` Main Menu badge (suppressing auto-popup on unknown builds) in `workshop/modmain.lua`.
5. **Verified Regression Tests**:
   - `tests/dst/test_dst_build.py` (`test_compare_765779_to_768513_reports_all_layout_and_contract_deltas`, `test_client_rejects_stale_drawable_layout_and_swapped_shader_globals`, `test_waker_loads_extracts_sysv_and_win64_displacements`)
   - `tests/dst_gameplay/parity/probes_768513.lua` & `tests/dst_gameplay/parity/run_768513_probes.py`
   - `tests/dst/test_workshop_status.lua`

#### Entry 2: DST Build `768999` `cEntityManager::mMovedEntities` Shift, `1.6e10f` Sleep Queue Threshold, Proxy Reuse & Dual `322330`/`343050` Authenticode Signatures
1. **ID / Commit SHA / Context**: Commit `b238f7c` (`v1.2.12`); DST Build `768999` across Linux Server, Win64 Client (`322330`), and Win64 Dedicated Server (`322330` & `343050`).
2. **Exact Symptom**:
   - `cEntityManager` fields after `awake_ents_end` shifted by `+0x18` on Linux and `+0x20` on Win64 (`spatial_hash`, `awake_spatial_hash`, `sleep_on`, `sleep_dirty`).
   - `cEntityManager::UpdateEntityPosition` changed sleep-queue behavior when `sleep_on == 0` for huge coordinate jumps (`dist_sq > 1.6e10f`).
   - Duplicate `Entity:Add*` calls in Lua expected the existing `Ents[guid][comp_cn]` userdata identity rather than a freshly allocated `cComponentProxy`, and `cEntity::GetComponentById` was inlined.
   - SHA-256 verification rejected standalone SteamCMD App `343050` `dontstarve_dedicated_server_nullrenderer_x64.exe` when ported against the App `322330` client-bundled dedicated server EXE (or vice versa).
3. **Root Cause**:
   - Klei inserted `mMovedEntities` into `cEntityManager`, added a deferred position sleep-queue threshold at `1.6e10f` (`16000000000.0f`), changed `Entity:Add*` to reuse existing Lua proxy userdata, and signed identical PE64 `windows_server` images (`TimeDateStamp = 0x6b29dc1e`, `SizeOfImage = 0x006de000`, `EntryPoint = 0x4412bc`, identical `.text`/`.rdata`) with two separate Authenticode certificates across Steam depots `322330` and `343050`.
4. **Invariant / Fix**:
   - Added automated multi-build porter (`tools/dst_build/{port,solver,extract,prologues}.py`) and `dst/builds/768999/build.json`.
   - Added contracts `em_deferred_pos_sleep` (`SJ_DST_CONTRACT_EM_DEFERRED_POS_SLEEP`, bailing fast `SetPosition`/`Teleport` to stock `UpdateEntityPosition` when `sleep_on == 0 && !(dist_sq <= 1.6e10f)`) and `addcomp_reuses_existing_proxy` (`SJ_DST_CONTRACT_ADDCOMP_REUSES_PROXY`) in `dst/opt/`.
   - Added `alt_sha256` support (`cli.py port --alt-win-srv`) in `tools/dst_build/{schema,port,verify_all}.py` validating that both `322330` and `343050` server EXEs have identical PE headers and code sections.
5. **Verified Regression Tests**:
   - `tests/dst/test_dst_build.py` (`test_compare_768736_to_768999_reports_em_layout_and_contracts`, `test_zero_hardcoded_build_num_conditionals_in_dst_opt`, `test_all_checked_in_builds_define_verified_prologues`, `test_stolen_window_verifier_rejects_mid_insn_rip_rel_and_branches`, `test_port_end_to_end_on_available_dst_triples`)

#### Entry 3: 19-Class Binary ABI Layout Traps (`SjGccTagSet` `0x50`B, MSVC VC9 `_Tree_nod::_Isnil`, `call`/`jmp` Vtable False Positives & `SJ_ABI_*` Check C Guard Resolution)
1. **ID / Commit SHA / Context**: Commits `f2973ed`, `976d5c7`, `d7ba414`, `5c31388`; cross-build `765779..770015` C++ ABI migration.
2. **Exact Symptom**:
   - During migration of raw hex struct offsets in `dst/opt/{linux,win64}/` to `dst/opt/sj_dst_abi.h`, three latent layout/verifier bugs surfaced: (1) assuming `SjGccTagSet` occupied `0x58` bytes overlapped `ent+0x170` (`cEntity::mAnimState` fast pointer!); (2) MSVC VC9 `std::map` (`SjMsvcMapNode16`) `_Isnil` read at `+0x28` instead of `+0x29` (`+0x28` is `_Color`!); (3) `.text` pointer scanning in `layouts.py` occasionally matched `0xE8`/`0xE9` `call`/`jmp` immediate targets as candidate vtables; and (4) `tools/bin_cfg/c_parser.py` Check C failed to resolve `SJ_ABI_*` macro aliases in branch-guard proofs (`STARVEJIT-63` check).
3. **Root Cause**: GCC `libstdc++` `TagSet` (`mTags` at `ent+0x120`) is exactly `0x50` bytes (`[0x120..0x170)`), immediately followed by `mAnimState` at `ent+0x170`; Dinkumware VC9 (`msvcr90`) `std::_Tree_nod::_Node` places `char _Color` at `+0x28` and `char _Isnil` at `+0x29`; and `c_parser.py` previously parsed only raw integer literals or legacy macro names in guard offsets.
4. **Invariant / Fix**:
   - Fixed `SjGccTagSet` (`_Static_assert(sizeof(SjGccTagSet) == 0x50)`) and `SjMsvcMapNode16` (`_Color` at `+0x28`, `_Isnil` at `+0x29`) in `dst/opt/sj_dst_abi.h` (`976d5c7`).
   - Excluded `0xE8`/`0xE9` `call`/`jmp` instructions from vtable pointer candidate scans in `tools/dst_build/layouts.py` (`976d5c7`).
   - Taught `tools/bin_cfg/c_parser.py` to resolve `SJ_ABI_*` typed offset expressions and profile overrides across all active/compat builds (`d7ba414`), and compacted manifests via `dst/builds/{luna_schema,common}.json` (`5c31388`).
5. **Verified Regression Tests**:
   - `tests/dst/test_dst_build.py` (`test_expanded_layouts_and_meta_codegen_determinism_across_all_builds`, `test_layout_verifier_fails_closed_on_tampered_offset_and_mutated_binary`, `test_sj_dst_abi_header_compiles_cleanly_on_linux_gcc_and_win64_mingw`, `test_shared_luna_schema_and_common_compaction_is_canonical_and_byte_identical`)
   - `tests/dst/test_verify_bin_cfg.py` (`test_sj_abi_macro_aliases_and_comma_arg_guard_offsets`, `test_profile_override_expands_non_active_build_slices`, `test_check_c_catches_synthetic_unguarded_and_starvejit63_regressions`)

#### Entry 4: DST Build `770015` `bullet.phys_motion_vtbl` Drift Auto-Anchor & Linux `17a_wake_pacing.inc` Relative `BitStream::Write` Displacements
1. **ID / Commit SHA / Context**: Commit `460a4e3` (`v1.3.0`); DST Build `770015` (and retroactive audit of `768513`, `768736`, `768999`).
2. **Exact Symptom**:
   - Porting to Build `770015` revealed that Win64 `bullet.phys_motion_vtbl` (the 3-slot `btMotionState` `.rdata` sub-vtable `[dtor, getWorldTransform, setWorldTransform]` on `cPhysicsComponent`) could drift in `.rdata` when only 4-slot vtable tuple matching ran — and had silently drifted in `768513`, `768736`, and `768999`!
   - On Linux `770015`, `install_opt_rm3_serialize_fast` (`dst/opt/linux/17a_wake_pacing.inc`) failed prologue/call-site verification on `p_bsw1..4` (`DST_OFF_RM3_SSIC_BSWRITE_1..4`).
   - `tools/verify_bin_cfg.py` needed to expand unified `dst/opt/common/sj_opt_*.h` headers (`SJ_OPT_NO_SSE`, `SJ_OPT_HOT`, `SJ_OPT_COLD`, `SJ_OPT_FORCE_INLINE`).
3. **Root Cause**:
   - `btMotionState` has only 3 virtual slots (below the 4-slot generic quad-tuple threshold in `_match_vtables_by_tuples`), requiring structural verification of slot 1's 36-byte SSE2 `getWorldTransform` body (`0f 28 41 10 ... c3`) and slot 2's `cmp byte ptr [rip+disp], 0` against `bullet.phys_threaded_flag`.
   - `17a_wake_pacing.inc` had hardcoded `765779..768999`'s 4-byte `call rel32` displacement to `BitStream::Write(BitStream*)`, which changed in `770015` when intra-`.text` distance shifted.
4. **Invariant / Fix**:
   - Added `derive_win64_phys_motion_vtbl()` in `tools/dst_build/solver.py` and fail-closed `btMotionState` vtable verification in `tools/verify_win64_rvas.py`, fixing `bullet.phys_motion_vtbl` across `768513`, `768736`, `768999`, and `770015` (`dst/builds/*/build.json`).
   - Replaced hardcoded `call rel32` bytes in `dst/opt/linux/17a_wake_pacing.inc` with compile-time `SJ_REL32_BYTES(DST_OFF_BS_WRITE_BS_FN, DST_OFF_RM3_SSIC_BSWRITE_{1..4} + 5UL)`.
   - Updated `tools/bin_cfg/c_parser.py` to once-expand `sj_opt_*.h` headers and attribute macros.
5. **Verified Regression Tests**:
   - `tests/dst/test_dst_build.py` (`test_active_build_has_zero_drift`, `test_port_end_to_end_on_available_dst_triples`)
   - `tests/dst/test_win64_rvas.py`
   - `tests/dst/test_verify_bin_cfg.py`

#### Entry 5: Win64 Injector Hardening, Pure-C `dbghelp_proxy.c` & Co-Loaded `DontStarveLuaJIT2` Guard
1. **ID / Commit SHA / Context**: Commits `ba98380` (PLAT-2), `09b3db9` (`v1.2.2`), `88885cf` (`v1.2.7`), `6b4d5f3` (`v1.2.13`).
2. **Exact Symptom**:
   - Mid-loop `VirtualProtect`/prologue mismatch without rollback could leave partially patched Lua C-API hooks; self-referential `dbghelp.dll` search paths could infinite-recurse; hand-written `dbghelp_proxy.S` `.seh_proc` assembly required manual maintenance; and users who left `DontStarveLuaJIT2` (`Injector.dll` / `frida-gum.dll` / `version.dll` / `iphlpapi.dll` / `winmm.dll`) installed alongside StarveJIT suffered double execution of `plugin_main.lua` native plugins (e.g. `bbgoat.dst_fastloading`) on the same `lua_State`.
3. **Root Cause**: Co-loading two LuaJIT replacement/plugin hosts in one DST process runs both hosts' `openlibs` / plugin hooks unless detected; hand-written x64 proxy assembly duplicated work Clang/GCC can generate with proper `.pdata`/`.xdata` unwind info.
4. **Invariant / Fix**:
   - Atomic `saved[i][5]` hook rollback and `real == (HMODULE)&__ImageBase` self-recursion rejection in `dst/inject/sj_dst_inject_win64.c` & `dst/inject/dbghelp_proxy.c` (`ba98380`).
   - Replaced `dbghelp_proxy.S` with 200-export pure-C `dst/inject/dbghelp_proxy.c` using compiler-emitted `.pdata`/`.xdata` slow resolvers and `__attribute__((musttail))` fast indirect tail-jumps (`6b4d5f3`).
   - Cold-path `GetModuleHandleA("Injector.dll")` / `"frida-gum.dll"` detection in `dst/plugins/sj_dst_plugins.c` skipping duplicate `plugin_main.lua` dispatch (`09b3db9`), plus Main Menu conflict warnings in `workshop/modmain.lua` (`88885cf`).
5. **Verified Regression Tests**:
   - `tests/c_api/dst_win64/test_dbghelp_proxy_c.c`
   - `tests/c_api/plugins/test_dst_plugins.c` (`test_coload_luajit2_skip`)
   - `tests/dst/test_workshop_status.lua`

---

### B.2 Steamworks Lifecycle, Windows Teardown & Environment Parity

#### Entry 6: `STARVEJIT-2N` — Windows Dedicated Server & Self-Hosted Child Shard `0xc0000409` Exit Crash (Plus Linux `SteamGameServer_Shutdown` Parity)
1. **ID / Commit SHA / Context**: `STARVEJIT-2N`; commits `3b0132a` (`v1.2.11`, Win64) and `3d8fc3a` (`v1.2.8`, Linux parity); Windows Dedicated Server (`dontstarve_dedicated_server_nullrenderer_x64.exe`) and GUI-client self-hosted Master + Caves child shards at world save & exit.
2. **Exact Symptom**: When a Windows Dedicated Server shut down (especially in offline/logged-out mode or when saving and leaving a self-hosted Master + Caves world in the Windows client), the dedicated server child process crashed during process exit with **`0xc0000409`** (`STATUS_STACK_BUFFER_OVERRUN` / `__fastfail`), generating false `NativeCrash: STATUS_STACK_BUFFER_OVERRUN` reports even though the world had already saved and closed cleanly.
3. **Root Cause**: Dedicated server builds initialize Steamworks GameServer (`SteamGameServer_Init`, starting Steam's background async file-writer / IPC worker thread) and on several shutdown paths call `exit()` without calling `SteamGameServer_Shutdown()`. During `ExitProcess` DLL unload, `steamclient64.dll` triggers `__fastfail` (`0xc0000409`) if the GameServer pipe/worker is still active. Calling `SteamGameServer_Shutdown()` inside `lua_close` is unsafe (breaks mid-process world resets and runs before DST's post-Lua C++ Steam calls); calling it from `dbghelp.dll`'s MinGW `atexit` or `DllMain(DLL_PROCESS_DETACH)` runs too late under the loader lock.
4. **Invariant / Fix**:
   - **Win64 (`dst/inject/sj_dst_inject_win64.c`)**: On `!g_profile->is_client`, `sj_dst_lua_close` calls `sj_win64_register_steam_cleanup()` (`InitOnceExecuteOnce`), subscribing `sj_finish_steam_server` once onto the **host executable's `msvcr90.dll!_onexit` table** (never on client, preserving early startup error exit codes). At host CRT exit (after DST finishes shutdown, before DLL unload), `sj_finish_steam_server` checks `steam_api64.dll!SteamGameServer_GetHSteamPipe() != 0`, calls `SteamGameServer_Shutdown()`, and logs `"Steam game server at exit: closed remaining connection"` / `"already closed"`. `tools/dst_build/verify_all.py` enforces load-time imports `msvcr90.dll!_onexit`, `msvcr90.dll!exit`, and `steam_api64.dll!SteamGameServer_Shutdown` on every `windows_server` build.
   - **Linux (`dst/inject/sj_dst_inject.c`)**: Weak-imports `SteamGameServer_GetHSteamPipe` and `SteamGameServer_Shutdown` and registers `atexit(sj_finish_steam_server)` via `pthread_once` at `sj_dst_lua_close` when a GameServer pipe is open.
5. **Verified Regression Tests**:
   - `tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1` (asserts Master & Caves child shards exit `0` and log `Steam game server at exit:`)
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1` (asserts both Master & Caves log `Steam game server at exit: (already closed|closed remaining connection)`)
   - `tests/dst/test_dst_build.py` (via `tools/dst_build/verify_all.py` import contract checks)

#### Entry 7: Upstream Valve `crashhandler64.dll+0x39b49` `0xc0000409` on Second Concurrent Local Windows Dedicated Server Shard
1. **ID / Commit SHA / Context**: Commit `93092b3` (and `47f13ac` `STARVEJIT-2R` unloaded-DLL attribution); Windows 11 with desktop `steam.exe` running in Session 1 + two concurrent local `dontstarve_dedicated_server_nullrenderer_x64.exe` shards (Master + Caves).
2. **Exact Symptom**: When shutting down a 2-shard (Master + Caves) local Windows Dedicated Server cluster while desktop `steam.exe` is running on the same machine, the *second* shard to exit occasionally returns `-1073740791` (`0xc0000409`) at `crashhandler64.dll+0x39b49` *after* logging `Shutting down` in `server_log.txt` and *after* StarveJIT logs `Steam game server at exit: (already closed|closed remaining connection)`, with zero `.dmp` written.
3. **Root Cause**: Upstream Valve `crashhandler64.dll` teardown race when multiple concurrent local server processes share a single desktop `steam.exe` IPC instance — verified to occur identically on 100% stock Vanilla Windows DST without StarveJIT. Furthermore, if `crashhandler64.dll` faults during/after `FreeLibrary` (`crashhandler64.dll+0x47bd`), a naive module snapshot taken after unload would miss `crashhandler64.dll` and leave the crash unattributed.
4. **Invariant / Fix**:
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1` verifies `Shutting down`, `Steam game server at exit: (already closed|closed remaining connection)`, and `0` `.dmp` files, accepting `0` or `-1073740791` on concurrent local dedicated shards while `selfhost_master_caves.ps1` enforces strict `ExitCode == 0` on GUI Client & self-hosted shards.
   - `dst/reporter/monitor_win.cpp` (`STARVEJIT-2R`, `47f13ac`) retains non-overlapping unloaded module ranges across `sample_images()` polls so post-`FreeLibrary` faults inside `crashhandler64.dll` are fingerprinted as `external_module:crashhandler64.dll+0x...`.
5. **Verified Regression Tests**:
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`
   - `tests/reporter/test_reporter.py` (`test_debug_meta_images_and_module_attribution_without_dump`)

#### Entry 8: `steam_appid.txt` (`322330`) Client-vs-Dedicated-Server Staging Trap (`SteamAPI_RestartAppIfNecessary`)
1. **ID / Commit SHA / Context**: Commit `93092b3`; staged Win64 Client (`dontstarve_steam_x64.exe`) vs staged Win64 Dedicated Server (`dontstarve_dedicated_server_nullrenderer_x64.exe`).
2. **Exact Symptom**:
   - Launching a staged copy of `dontstarve_steam_x64.exe` directly without `bin64\steam_appid.txt` causes `SteamAPI_RestartAppIfNecessary(322330)` to immediately exit and pop a Steam relaunch dialog pointing at the default Steam library copy (bypassing the staged test directory).
   - Conversely, leaving `bin64\steam_appid.txt` (`322330`) inside a staged Dedicated Server `bin64\` directory causes `dontstarve_dedicated_server_nullrenderer_x64.exe` to collide with the running desktop `steam.exe` client (`AppID 322330` already active) and fail GameServer startup/teardown.
3. **Root Cause**: Steamworks `SteamAPI_Init` checks `steam_appid.txt` before `SteamAPI_RestartAppIfNecessary(322330)` on the GUI client, whereas `SteamGameServer_Init` on the dedicated server expects dedicated-server context without a forced client `322330` override file.
4. **Invariant / Fix**:
   - Centralized in `tests/dst_gameplay/win64_gui/steam_launch_guard.ps1` (`Initialize-SjWin64GuiLaunch` writes `$ClientBinDir\steam_appid.txt = 322330`, strips `steam_appid.txt` from `$DedicatedServerBinDir`, exports `SteamAppId=322330` / `SteamGameId=322330`, kills lingering `CrashReporter.exe`, and `Clear-SjSteamForegroundModal` + `Wait-SjWin64GuiClient` automatically cancel via `VK_ESCAPE` and minimize any foreground Steam CEF *"Launch Game with custom arguments"* modal while keeping `dontstarve_steam_x64.exe` visible in foreground).
   - Statically enforced across all `tests/dst_gameplay/**/*.ps1` Win64 GUI scripts (`tests/dst_gameplay/frame_pacing/run.ps1`, `tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1`, `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`) by `tools/check_repo_invariants.py` (`check_win64_gui_steam_guard`).
5. **Verified Regression Tests**:
   - `tests/dst_gameplay/frame_pacing/run.ps1`
   - `tests/dst_gameplay/win64_gui/selfhost_master_caves.ps1`
   - `tests/dst_gameplay/win64_gui/dedi_heavy_mods_1504.ps1`

#### Entry 9: Explicit `=0` Environment Variable Handling Across Linux & Win64 (`STARVEJIT_DST_DISABLE=0` / `AUTO_GC=0` / `DEBUG=0`)
1. **ID / Commit SHA / Context**: Commit `3d8fc3a` (`v1.2.8`); Linux `LD_PRELOAD` & Win64 `dbghelp.dll` injectors (`STARVEJIT_DST_DISABLE`, `STARVEJIT_DST_AUTO_GC`, `STARVEJIT_DST_DEBUG`, `STARVEJIT_DST_JIT`).
2. **Exact Symptom**: Passing `STARVEJIT_DST_DISABLE=0` or `STARVEJIT_DST_DEBUG=0` in container/service scripts unexpectedly disabled StarveJIT or enabled verbose debug logging on Linux (diverging from Win64).
3. **Root Cause**: `dst/inject/sj_dst_inject.c` checked `getenv(...) != NULL` (or non-empty string) instead of checking for `"0"`, treating `"0"` as truthy.
4. **Invariant / Fix**: Extracted shared `dst/inject/sj_dst_env.h` (`sj_env_is_true`: `v && v[0] != '\0' && strcmp(v, "0") != 0`; `sj_env_is_false`: `v && strcmp(v, "0") == 0`) used identically across `dst/inject/sj_dst_inject.c`, `dst/inject/sj_dst_inject_win64.c`, and `workshop/modmain.lua` (`bec0ce8`).
5. **Verified Regression Tests**:
   - `tests/dst_gameplay/parity/run.py` & `tests/dst_gameplay/parity/staging.py` (exercises `STARVEJIT_DST_DISABLE=1` vs active runtime env matrix)
   - `tests/reporter/test_reporter.py` (`test_headless_overrides_and_display_isolation`, `STARVEJIT_REPORTS=0`)

---

### B.3 Crash Reporter v2, Telemetry & `diagnose_windows.bat` Postmortems

#### Entry 10: `STARVEJIT-1C` — Win64 `lj_err_unwind_win` SEH Handler Intercepting Hardware Exceptions
1. **ID / Commit SHA / Context**: `STARVEJIT-1C`; commit `6f3672b` (`v1.1.4`); Win64 Client/Server SEH unwinding (`vm/src/lj_err.c`).
2. **Exact Symptom**: A native C++ access violation (`0xC0000005`), stack overflow (`0xC00000FD`), or stack-buffer overrun (`0xC0000409`) inside a Klei/mod C++ call beneath a Lua frame corrupted the SEH unwind chain or crashed inside `lj_err_unwind_win` before Breakpad/VEH could capture clean state.
3. **Root Cause**: `lj_err_unwind_win` inspected `cframe_L(cf)` / `err_unwind` without first filtering out non-Lua hardware NTSTATUS codes, attempting Lua frame inspection on a corrupted or non-Lua hardware fault.
4. **Invariant / Fix**: `lj_err_unwind_win` (`vm/src/lj_err.c`) checks the exception code up front and immediately returns `ExceptionContinueSearch` (`1`) on hardware exceptions (`0xC0000005`, `0xC00000FD`, `0xC0000409`, etc.) without touching `cf` or `L`.
5. **Verified Regression Tests**:
   - `tests/c_api/dst_win64/test_win64_seh_av.c`

#### Entry 11: `STARVEJIT-16` — Sentry `<hex>` Fingerprint Scrubbing, `0xcfffffff` `GameHang` Classification & Nested Win64 VEH First-Fault Preservation
1. **ID / Commit SHA / Context**: `STARVEJIT-16`; commit `6f3672b` (`v1.1.4`); Win64 Crash Reporter v2 (`dst/reporter/monitor.cpp`, `dst/telemetry/sj_win_crash.h`).
2. **Exact Symptom**:
   - Distinct Win64 crash/exit codes (e.g., `0xc0000005` vs `0xc0000409` vs `0x00000001`) were merged into a single Sentry issue.
   - Windows `0xcfffffff` (`STATUS_APPLICATION_HANG`, killed when user closes an unresponsive window) with no minidump was misclassified as `NativeCrash`.
   - When a secondary access violation occurred inside unwinding after an initial crash, `SJSharedTelemetry` reported the secondary unwinder `RIP` instead of the real root-cause fault.
3. **Root Cause**:
   - Sentry's server-side ingestion scrubs any `0x[0-9a-f]+` substring inside custom `fingerprint` arrays to the literal placeholder `<hex>`.
   - `0xcfffffff` matched `(exit_code & 0xc0000000u) == 0xc0000000u`.
   - `sj_veh_observer` overwrote `telemetry->crash_*` fields on re-entrant/nested exceptions instead of claiming the slot atomically on the first fatal fault.
4. **Invariant / Fix**:
   - Added `exit_fingerprint_token()` in `dst/reporter/monitor.cpp` mapping known NTSTATUS codes to symbolic names (`STATUS_ACCESS_VIOLATION`, `STATUS_STACK_BUFFER_OVERRUN`, `STATUS_HEAP_CORRUPTION`, etc.) and unknown codes to `exit-%08x` (no `0x` prefix!).
   - Classified no-dump, no-VEH `0xcfffffff` as `GameHang` (`level = "error"`, `mechanism = "exit_code"`).
   - Added atomic `InterlockedCompareExchange(&t->crash_claimed, 1, 0)` in `dst/telemetry/sj_win_crash.h` so only the first fatal exception records `crash_rip`/GPRs/backtrace.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_win64_non_hex_fingerprints_and_nested_veh`)

#### Entry 12: `STARVEJIT-1J` & `STARVEJIT-2E` — False `UnexpectedExit: exit(1)` After Post-`lua_close` Process Teardown vs `\tLoad FE\t` Return-to-Menu Reset
1. **ID / Commit SHA / Context**: `STARVEJIT-1J` (`6f3672b`, `v1.1.4`) and `STARVEJIT-2E` (`deedf2b`, `v1.1.6`); Win64 Client & Dedicated Server teardown (`dst/reporter/log.cpp`, `dst/reporter/monitor.cpp`).
2. **Exact Symptom**: Players closing DST normally (window close, quit from menu/world, or shard shutdown) occasionally triggered false `UnexpectedExit` (`exit-00000001`) reports after `lua_close took ... seconds`, whereas suppressing all `exit(1)` after any `lua_close` would hide real crashes after returning to the Main Menu (`\tLoad FE\t`) or mid-session `Reset()`.
3. **Root Cause**:
   - Klei's post-`lua_close` C++/Steam/window teardown sometimes calls `exit(1)` after the Lua VM and simulation have completely shut down.
   - Mid-session world resets (`StartNextInstance` / `Load FE`) also close the simulation `lua_State` (`~SimLuaProxy()`), and Klei logs `\tLoad FE\t` indented with literal tab characters (`\t`), which previously defeated exact `"Load FE"` string matching.
   - Full-process teardown uniquely logs `~ShardLuaProxy()`, `~NetworkLuaProxy()`, or `[Shard] Stopping shard mode` within the 40 lines preceding `lua_close took`, or `[Steam] Auth ticket cancelled` after `lua_close`.
4. **Invariant / Fix**:
   - `dst/reporter/log.cpp` trims leading/trailing `\t` on body comparison so `\tLoad FE\t` resets `session = "menu"`, `lua_closed = false`, and `teardown_done = false` (`STARVEJIT-1J`).
   - Sets `teardown_done = true` only when `lua_close` is accompanied by `[Steam] Auth ticket cancelled` (`STARVEJIT-1J`) or preceded within 40 folded lines by `~ShardLuaProxy()`, `~NetworkLuaProxy()`, or `[Shard] Stopping shard mode` — explicitly excluding `~SimLuaProxy()`-only mid-session resets (`STARVEJIT-2E`). `dst/reporter/monitor.cpp` suppresses no-dump `exit_code == 1` when `shutting_down || teardown_done`.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_teardown_exit_one_and_tabbed_load_fe`)

#### Entry 13: `STARVEJIT-3H` & `STARVEJIT-NR` — Dedicated Server Post-`LuaError` `DisplayError()` `exit(6)` & Non-Exception `.dmp written` Deduplication
1. **ID / Commit SHA / Context**: `STARVEJIT-3H` (`da8ab95`, `v1.1.8`) and `STARVEJIT-NR` (`47f13ac`, `v1.2.13`); Dedicated Server fatal mod Lua error teardown (`dst/reporter/monitor.cpp`, `dst/reporter/monitor_win.cpp`).
2. **Exact Symptom**:
   - `STARVEJIT-3H`: Every fatal mod `LuaError` on a Dedicated Server produced **two** Sentry issues: the real `LuaError` plus a duplicate `UnexpectedExit: exit-00000006` 2 seconds later.
   - `STARVEJIT-NR`: On Windows Dedicated Servers where Klei's `DisplayError()` also logged `c:\...\*.dmp written.` (a non-exception process snapshot, often missing/incomplete on disk) and immediately exited with `exit(6)` within `< 3s` (before `flush_lua()`'s 3-second quiet timer elapsed!), the reporter suppressed or lost the `LuaError` and instead emitted a bogus `NativeCrash: 0x00000006`!
3. **Root Cause**: Klei Dedicated Server's `DisplayError()` logs the Lua stack traceback, optionally triggers a diagnostic `.dmp written` line without any hardware exception (`crash_code == 0`), waits ~2s (or `<3s`), and terminates with `exit(6)`. `monitor.cpp` checked `(dump_path || saw_dump_written) -> NativeCrash` *before* flushing pending `LuaError`s!
4. **Invariant / Fix**:
   - `STARVEJIT-3H` (`monitor.cpp`): Tracks `lua_reports_sent > 0` and suppresses standalone `is_server && exit_code == 6` `UnexpectedExit` when a `LuaError` was already reported in the session.
   - `STARVEJIT-NR` (`monitor.cpp`, `monitor_win.cpp`): Defines `server_exit_six = is_server && exit_code == 6 && crash_code == 0`. When `server_exit_six` holds, `monitor.cpp` skips the `NativeCrash` branch even if `.dmp written` was logged, calls `flush_lua(true)` to emit the real `LuaError`, and then exits cleanly without emitting a second `exit(6)` event (while still reporting `UnexpectedExit: exit-00000006` if a server exits `6` with *zero* `LuaError`, and never suppressing `exit(6)` on the GUI client or when `crash_code != 0`).
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_server_exit_six_after_lua_error`)

#### Entry 14: `STARVEJIT-1Z` & Round-3 VEH `owner_tid` — `>8 MiB` JIT Slab Overflow Fallback, Trace-Location Crash Grouping & Thread-Scoped VEH `lua_State` Lookup
1. **ID / Commit SHA / Context**: `STARVEJIT-1Z` (`df5e8bc`, `v1.1.5`) and `dbf7b13` (`v1.2.6` Round-3 audit); `dst/telemetry/sj_win_crash.h`, `dst/telemetry/sj_reporter_win64.h`, `dst/reporter/monitor.cpp`, `dst/reporter/log.cpp`.
2. **Exact Symptom**:
   - `STARVEJIT-1Z`: Heavy-mod sessions allocating `> 64` MCode sub-slabs (`> 8 MiB` JIT code) overflowed `SJ_TELEMETRY_MAX_RANGES (64)`. A crash in slab #65+ fell back to `unknown`, skipped the out-of-process JIT live minidump handshake, and grouped crashes by volatile `+0x<slab_offset>` instead of the compiled Lua trace location.
   - `dbf7b13`: If a background non-Lua thread (audio/render/Bullet worker) crashed while a Lua thread was actively mutating `GCtrace` tables on its `lua_State`, calling `luaSJ_find_trace_by_pc` across all `g_sj_states[]` inside the crashing thread's VEH risked racing with concurrent trace allocation/flushing.
3. **Root Cause**: Fixed 64-entry telemetry range array could saturate under `maxmcode = 128 MB`, and VEH trace lookup must never inspect a `lua_State` owned by a different OS thread or block on an exclusive lock.
4. **Invariant / Fix**:
   - `sj_win_crash.h` falls back on unmatched `RIP`s to `VirtualQuery` (`MEM_COMMIT | MEM_PRIVATE` + executable `Protect`) + `g_sj_trace_lookup`, promoting matched trace PCs to `SJ_RANGE_TRACE_MCODE`, triggering the live JIT minidump handshake (`Local\StarveJITCrashReq_<pid>`), and grouping dynamic JIT crashes in `monitor.cpp` by `<region>:<crash_trace_loc>` (`chunk.lua:line`) instead of volatile hex slab offsets (`STARVEJIT-1Z`).
   - `sj_reporter_win64.h` acquires `g_sj_states_lock` only via non-blocking `TryAcquireSRWLockShared` and strictly filters `slot->owner_tid == GetCurrentThreadId()` (`dbf7b13`).
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_jit_slab_overflow_and_trace_grouping`, `test_win64_crash_telemetry_and_jit_live_dump`)

#### Entry 15: `STARVEJIT-2R` / `STARVEJIT-DB` / `STARVEJIT-TC` — Dump-less `debug_meta.images`, Win64 `RtlVirtualUnwind` Stack Walking, Unloaded-DLL Attribution & `0xc0000374` Heap Corruption
1. **ID / Commit SHA / Context**: `STARVEJIT-2R`, `STARVEJIT-DB`, `STARVEJIT-TC` in commit `47f13ac` (`v1.2.13`) *(note: `STARVEJIT-2R` was also cited in `15d8bc2` v1.2.4 for the `Entity:Retire` stale-proxy engine guard; in v1.2.13 `47f13ac` it tracks dump-less Crash Reporter symbolication & post-`FreeLibrary` module attribution)*.
2. **Exact Symptom**:
   - Native crashes where Klei wrote no `.dmp` (or wrote an oversized `>20 MiB` full-memory dump, crashed via `0xC0000374` `STATUS_HEAP_CORRUPTION` fast-terminate without running VEH [`STARVEJIT-DB`], jumped to an unmapped PC, or faulted inside a DLL right after unload such as `crashhandler64.dll+0x47bd`) arrived in Sentry **without `debug_meta.images`** and with raw unsymbolicated addresses or merged `unmapped` fingerprints.
3. **Root Cause**: `monitor.cpp` previously relied on Sentry's server-side minidump processor to extract loaded module `CODE_ID`/`debug_id` tables, emitting no `debug_meta.images` when no `.dmp` attachment was uploaded; Win64 VEH lacked `RtlVirtualUnwind` `[RSP]` step-0 leaf/unmapped caller recovery and in-process PE `RSDS` capture; and `sample_images()` discarded unloaded DLLs on the next poll.
4. **Invariant / Fix**:
   - Added `sj_capture_win64_backtrace` (`RtlLookupFunctionEntry` + `RtlVirtualUnwind` + step-0 `[RSP]` caller fallback) and `sj_capture_win64_crash_images` (`TimeDateStamp`, `SizeOfImage`, `PDB70` `RSDS` GUID+age for main EXE, `dbghelp.dll`, faulting module, and all backtrace modules) in `dst/telemetry/sj_win_crash.h`, plus `0xC0000374` in `sj_is_fatal_exception`.
   - Retained non-overlapping unloaded module ranges in `dst/reporter/monitor_win.cpp` (`sample_images()`) and `dst/reporter/monitor_linux.cpp` (`update_maps()`), added `read_pe_image_from_disk()` fallback for no-VEH exits (`STARVEJIT-DB`), emitted `debug_meta.images` on every dump-less `NativeCrash` in `dst/reporter/report.cpp` / `monitor.cpp`, and suffixed unmapped fingerprints with `:unmapped-%04llx` low-16-bit page offset so distinct unmapped jumps never merge.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_debug_meta_images_and_module_attribution_without_dump`)

#### Entry 16: `STARVEJIT-SW` (and `E4`/`9W`/`RX`/`CQ`/`D7`/`FH`/`MH`/`SA`/`SY`) — Multi-line `require()` Error Headline Preservation & Truncated Quote Tolerance
1. **ID / Commit SHA / Context**: `STARVEJIT-SW` (`E4`, `9W`, `RX`, `CQ`, `D7`, `FH`, `MH`, `SA`, `SY`); commit `47f13ac` (`v1.2.13`); `dst/reporter/log.cpp`.
2. **Exact Symptom**: Missing-module `require("foo")` crashes (`module 'foo' not found:\n\tno field package.preload['foo']\n\tno file ...` followed by `LUA ERROR stack traceback:\n\t=[C] ?`) had their error headline overwritten by `=[C] ?` (or truncated/dropped when Klei stamped every continuation line with `[00:00:05]: \tno file ...`, when `[CRSM]` re-dumped the error, or when Klei's 2048-byte log buffer truncated `'SavePersistentS` mid-quote).
3. **Root Cause**: `require()` error headers have no `file.lua:line:` prefix (`is_locationless_lua_error_header`), their `\tno field` / `\tno file` search-path lines span 5–20 stamped or unstamped lines before `LUA ERROR stack traceback:`, `parse_traceback_frame()` did not parse `=[C] ?` (with no colon after `[C]`) as a C frame (causing `log.cpp` to mistake `=[C] ?` for a post-header error message!), and frame function-name parsing required a closing `'`.
4. **Invariant / Fix**: Added `is_locationless_lua_error_header()` and `is_require_continuation_line()` in `dst/reporter/log.cpp` to keep `prev_stamped_body` alive across multi-line `require()` search lists, taught `parse_traceback_frame()` to parse `[C] ?` / `=[C] ?` and tolerate buffer-truncated unclosed `'funcname` quotes, and prevented `[CRSM]` re-dumps from duplicating the merged `LuaError`.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_require_multiline_and_c_question_frame_truncation`)

#### Entry 17: LuaError Log Parser Accuracy Wave (`STARVEJIT-17..1H`, `Y/Z`, `2P/2Q`, `48..4P`, `4C/4D`, `50/51`, `66`, `6J`, `6S/85/8Z/8B/7S`, & Plain `debug.traceback()` Spam)
1. **ID / Commit SHA / Context**:
   - `STARVEJIT-17..1B`, `1D..1H`, `Y/Z` (`6f3672b` `v1.1.4`), `2P/2Q` (`deedf2b` `v1.1.6`)
   - `STARVEJIT-48/49/4E/4F/4G/4J/4K`, `4N/4P`, `4C/4D`, `50/51` (`1e0ca7c` `v1.2.2`)
   - `STARVEJIT-66` (`15d8bc2` `v1.2.4`)
   - `STARVEJIT-6J` (`d1ea75d` `v1.2.5`)
   - `STARVEJIT-6S`, `85`, `8Z`, `8B`, `7S` (`78edbe4` & `dbf7b13` `v1.2.6`)
2. **Exact Symptom**:
   - `ModSafeStartup` parentheses frames (`../mods/workshop-.../modmain.lua(93,1)`) were missed; `"Error in modimport"` outer headers lost the inner syntax error; `[CRSM]` (`Crash Reporter / Stack Monitor`), Insight (`[workshop-2189004162 (Insight)]:` `Text:\t`), `LogUpLoad` (`----ErrorTraceStart By LogUpLoad---`), `scripts/stacktrace.lua` multi-line `inCaseOfPanic = "..."` local dumps, and mod `print(debug.traceback())` calls created duplicate or non-error `LuaError` events.
   - `STARVEJIT-48..4K`: Stale `prev_stamped_body` from an earlier second was falsely attached to a later `LUA ERROR stack traceback:` whose real unstamped error message appeared on the line *after* the header.
   - `STARVEJIT-50/51`: External `TerminateProcess(-1)` (`0xffffffff`) without a dump matched `(code & 0xc0000000u) == 0xc0000000u` and reported as `NativeCrash` instead of `UnexpectedExit`.
   - `STARVEJIT-66`: Dedicated server missing/invalid cluster token (`"!!!! Your Server Will Not Start !!!!"`) reported as `UnexpectedExit`.
   - `STARVEJIT-6S/85/8Z/8B/7S`: Player interactive console/remote-execute typos (`c_give("twigs",10` -> `[string "c_give..."]:1: ')' expected`) flooded Sentry as `LuaError`s.
3. **Root Cause**: Klei and third-party mods emit at least 7 distinct traceback/diagnostic formats into `client_log.txt` / `server_log.txt`, and `ExecuteConsoleCommand()` logs `pcall` failures with plain `stack traceback:` (never `LUA ERROR stack traceback:`).
4. **Invariant / Fix**:
   - `dst/reporter/log.cpp`: Added `file.lua(line,col)` frame parser, outer-to-inner header chaining, `[CRSM]`/`Insight`/`LogUpLoad` block state machines, `in_panic_var` multiline quote skipper, exact `prev_stamp == stamp` requirement + unstamped-line clearing + post-header unstamped error override, `"!!!! Your Server Will Not Start !!!!"` -> `shutting_down = true`, standalone plain `"stack traceback:"` suppression, and console-typo filter (`saw_lua_error_banner == false` + one-shot same-second `ReceiveRemoteExecute`/`Remote execute:` or 1-frame non-file `[string "..."]:1` snippet).
   - `dst/reporter/monitor.cpp` & `dst/telemetry/sj_win_crash.h`: Excluded `0xffffffff` from `NativeCrash` NTSTATUS rule (`-> UnexpectedExit: exit-ffffffff`) and waited for process exit on Win64 `.dmp written` (`dbf7b13`).
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_lua_error_dedup_and_modsafestartup_frames`, `test_post_header_lua_error_and_stale_prev_body`, `test_logupload_trace_block_and_unstamped_prev_clear`, `test_console_typo_noise_filter`, `test_plain_debug_traceback_and_unstamped_header_in_collecting`, `test_exit_minus_one_is_unexpected_exit`, `test_win64_dump_written_waits_for_exit`)

#### Entry 18: Unloaded Sibling Proxy DLL Exclusion (`dinput8.dll` / `winmm.dll`) in `bin64/` & Co-Loaded `Injector.dll` Tagging
1. **ID / Commit SHA / Context**: Commits `deedf2b` (`v1.1.6`) and `1e0ca7c` (`v1.2.2`) (also cross-referenced with `STARVEJIT-2N` dedicated-server investigation in `tests/reporter/test_reporter.py:1785`); `dst/reporter/monitor_win.cpp`.
2. **Exact Symptom**: Dedicated servers (`dontstarve_dedicated_server_nullrenderer_x64.exe`) sharing a client's `bin64\` folder were falsely tagged with `third_party_dlls = "dinput8.dll"` or `"winmm.dll"` even though the headless server executable never imports or loads DirectInput/WinMM, while out-of-`bin64` Frida/DontStarveLuaJIT2 DLLs (`Injector.dll`, `frida-gum.dll`) went untagged.
3. **Root Cause**: `monitor_win.cpp` originally scanned `bin64\*.dll` on disk against a proxy filename list instead of inspecting the target process's actually loaded module list.
4. **Invariant / Fix**: Rewrote `detect_third_party_dlls()` in `dst/reporter/monitor_win.cpp` (lines 760–817) to enumerate **actually loaded modules** in the monitored DST PID via `CreateToolhelp32Snapshot(TH32CS_SNAPMODULE)` / `EnumProcessModulesEx`: sibling proxy DLLs (`version.dll`, `winmm.dll`, `winhttp.dll`, `dinput8.dll`, `dxgi.dll`, `d3d9.dll`, `d3d11.dll`, `opengl32.dll`, `xinput1_3.dll`, `xinput1_4.dll`, `xinput9_1_0.dll`, `dsound.dll`, `dwmapi.dll`, `uxtheme.dll`, `msimg32.dll`, `wtsapi32.dll`, `hid.dll`, `iphlpapi.dll`, `wsock32.dll`) are reported **only if loaded from `bin64\`**, and `injector.dll` / `frida-gum.dll` / `luajit.dll` / `lua51.dll` are reported whenever loaded from outside `%SystemRoot%\System32`.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_third_party_dll_detection`)

#### Entry 19: `STARVEJIT-E` & `STARVEJIT-X` — `diagnose_windows.bat` Stale WER Event `1001` `P3:` Bucket Filtering, Client `322330` Priority & Anchored `Version:` Regex
1. **ID / Commit SHA / Context**: `STARVEJIT-E` (`6f3672b`, `v1.1.4`) and `STARVEJIT-X` (`15d8bc2`, `v1.2.4`); `dst/scripts/starvejit-dst-win64-diagnose.bat`.
2. **Exact Symptom**:
   - `STARVEJIT-E`: `diagnose_windows.bat` attached weeks-old Windows Error Reporting (`Event 1001`) and Application Error (`Event 1000`) crash buckets from outdated vanilla DST builds (even when `bin64\dbghelp.dll` wasn't installed yet or had already been removed).
   - `STARVEJIT-X`: On machines with both DST Client (`322330`) and standalone DST Dedicated Server (`343050`) installed where `343050` had a newer Steam `buildid`, `diagnose_windows.bat` picked the Dedicated Server directory instead of the player's Client install; additionally, mods printing `Version:20260402` in `client_log.txt` overwrote the parsed `dst.build` tag!
3. **Root Cause**:
   - Windows Event Log `Event 1000`/`1001` lacks structured JSON fields across locales, but `ReplacementStrings` (`Data`) stably puts the faulting EXE name in `P1` (`Data[0]` / `Data[3]`) and the faulting EXE's hex PE `TimeDateStamp` in `P3` (`Data[1]` / `Data[5]`). Previously, timestamp filtering only ran if `dbghelp.dll` existed.
   - `Find-DstCandidate` ranked `322330` and `343050` in a single pool by `buildid`, and `Version:\s*(\d+)` was unanchored.
4. **Invariant / Fix**:
   - `STARVEJIT-E` (`starvejit-dst-win64-diagnose.bat`): Always reads PE `TimeDateStamp` from `dontstarve_steam_x64.exe` and `dontstarve_dedicated_server_nullrenderer_x64.exe` (even when `dbghelp.dll` is absent) and filters locale-independent `Event 1000`/`1001` `P3` hex timestamps against the installed DST EXE `TimeDateStamp` (plus a 14-day age cap).
   - `STARVEJIT-X` (`starvejit-dst-win64-diagnose.bat`): Prioritizes all valid `dontstarve_steam_x64.exe` (`322330`) installs ahead of server-only (`343050`) installs, and anchors the log build regex to `(?m)^\[\d\d:\d\d:\d\d\]:\s+Version:\s*([0-9]{4,9})\s*$`.
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_wer_event_1001_p3_stale_filtering`, `test_client_priority_and_anchored_version_regex`)

---

### B.4 Linux `glibc` Portability, Installers, Encodings, Breakpad Symbols & Steam Workshop Publishing

#### Entry 20: Linux `GLIBC_2.38 not found` Container Failure (`glibc <= 2.29` Pinning & ELF64 `VERNEED` Release Gate)
1. **ID / Commit SHA / Context**: Commit `7955921` (`v1.2.13`); Linux x86-64 Dedicated Server containers (Debian 12 `glibc 2.36`, Ubuntu 22.04 `2.35`, Debian 11 / Ubuntu 20.04 `2.31`).
2. **Exact Symptom**: Prebuilt `libstarvejit_dst.so` and `starvejit-reporter` built on a rolling Linux toolchain (GCC 15 / `glibc 2.38+`) failed to load on Debian 12 and Ubuntu 20.04/22.04 dedicated servers with `version 'GLIBC_2.38' not found` (followed by `GLIBC_2.36`, `2.35`, `2.34`, `2.33`, `2.32`, and `GLIBCXX_3.4.32` errors).
3. **Root Cause**: GCC 14/15 + `_GNU_SOURCE` redirects `strto*`/`*scanf` to C23 `__isoc23_*@GLIBC_2.38` and `fmod`/`hypot`/`__memcmpeq` to `GLIBC_2.35..2.38`; modern `Scrt1.o` calls `__libc_start_main@GLIBC_2.34` passing `init = NULL` (which causes `glibc <= 2.33` to segfault or skip `.init_array` constructors!) and omits `libdl.so.2` / `libpthread.so.0` `DT_NEEDED`; and dynamic `libstdc++.so.6` pulls `GLIBCXX_3.4.30+` / `arc4random@GLIBC_2.36` / `__libc_single_threaded@GLIBC_2.32`.
4. **Invariant / Fix**:
   - Added non-LTO (`-fno-lto -fno-builtin -fvisibility=hidden`) compatibility shim `vm/src/sj_glibc_compat.{c,mk}` using `-Wl,--wrap=...` and `.symver` to pin all libc/libm symbols to `GLIBC_2.2.5`..`2.17` (`<= 2.29`), linked `starvejit-reporter` with `-static-libstdc++ -static-libgcc`, and forced explicit `libdl.so.2` & `libpthread.so.0` `DT_NEEDED` (`dst/Makefile`, `dst/reporter/CMakeLists.txt`, `tools/release/build_pgo.sh`).
   - Added hard ELF64 `SHT_GNU_verneed` / `DT_NEEDED` / `.dynsym` verification (`MAX_LINUX_GLIBC_VERSION = (2, 29)`) in `tests/dst/check_release_packages.py`.
5. **Verified Regression Tests**:
   - `tests/dst/test_check_release_packages.py` (`test_valid_baseline_elf_passes`, `test_rejects_verneed_above_glibc_2_29`, `test_rejects_glibc_private_and_high_gcc`, `test_rejects_c23_isoc23_symbol_even_if_old_version`, `test_rejects_dynamic_libstdcxx`, `test_rejects_missing_libdl_or_libpthread_dt_needed`, `test_rejects_leaked_wrap_export`, `test_built_workspace_linux_binaries_if_present`)
   - `tests/dst/check_release_packages.py`

#### Entry 21: Dynamic MinGW Runtime DLL Dependency Trap (`libwinpthread-1.dll` / `libgcc_s_seh-1.dll` / `libssp-0.dll`) Stopping Windows DST Before Window Open
1. **ID / Commit SHA / Context**: Commits `6adf215` (`v1.1.3`, fixing `v1.1.2` regression) and `6f3672b` (`v1.1.4`); Win64 `dbghelp.dll` and `StarveJITReporter.exe`.
2. **Exact Symptom**: On clean end-user Windows PCs without MSYS2/MinGW installed in `PATH`, DST `v1.1.2` failed to start before the game window even opened when `bin64\dbghelp.dll` was present.
3. **Root Cause**: MinGW-w64 cross-compilation linked `libwinpthread-1.dll` / `libgcc_s_seh-1.dll` dynamically into `dbghelp.dll`; because DST load-time links `dbghelp.dll`, the Windows PE loader aborted `dontstarve_steam_x64.exe` during process creation before `main()` or Crash Reporter could run.
4. **Invariant / Fix**:
   - Linked Win64 targets with `-static -static-libgcc` (and `-static-libstdc++` on `StarveJITReporter.exe`) in `dst/Makefile` and `dst/reporter/CMakeLists.txt`.
   - Added 4 independent gates rejecting `libwinpthread*.dll`, `libgcc_s*.dll`, `libstdc++*.dll`, `libssp*.dll`, and `libgomp*.dll`: `tools/release/stage_reporter.sh` (`check_windows_imports`), `tests/dst/check_release_packages.py`, `tools/install.ps1` + `dst/scripts/starvejit-dst-win64-install.bat` (`Test-StarveJitProxy` / `findstr`), and `dst/scripts/starvejit-dst-win64-diagnose.bat` (`DBGHELP_MINGW_RUNTIME`).
5. **Verified Regression Tests**:
   - `tests/dst/test_win64_setup.ps1` (injects synthetic `libssp-0.dll` / `libgomp-1.dll` import strings and verifies both PowerShell and pure-batch installers reject installation)
   - `tests/dst/check_release_packages.py`

#### Entry 22: Windows `.bat` (CRLF / No-BOM / ASCII-Only) vs `.ps1` (UTF-8-with-BOM) Encoding Traps & Custom Steam Library Discovery
1. **ID / Commit SHA / Context**: Commits `a67d868` (`v1.1.0`), `87f1cc3`, `17ebb85`, `db6f1c0`, `6adf215` (`v1.1.3`), `6f3672b` (`v1.1.4`); `tools/install.ps1`, `dst/scripts/starvejit-dst-win64-{install,uninstall,diagnose}.bat`, `tools/check_repo_invariants.py`.
2. **Exact Symptom**:
   - Chinese Windows PowerShell 5.1 threw parse errors or garbled paths on `tools/install.ps1` when saved as UTF-8 without BOM, failed to discover DST on custom non-ASCII Steam libraries (`D:\库 [A]!\Steam`), or stalled on `Invoke-WebRequest` when Internet Explorer first-run was unconfigured.
   - Conversely, `.bat` files with a UTF-8 BOM failed on line 1 (`'\xef\xbb\xbf@echo' is not recognized`), LF-only `.bat` files jumped into the middle of commands on `goto`, non-ASCII characters in `diagnose_windows.bat`'s batch preamble broke `cmd.exe` under CP936/GBK, and `findstr ... "%full_unicode_path%\dbghelp.dll"` failed on Unicode directory names.
3. **Root Cause**: `cmd.exe` seeks batch files by raw byte offset (requiring CRLF and zero BOM) and parses under the active OEM/ANSI codepage, whereas Windows PowerShell 5.1 defaults BOM-less `.ps1` scripts to legacy system ANSI instead of UTF-8.
4. **Invariant / Fix**:
   - Enforced in `tools/check_repo_invariants.py`: `.bat` scripts MUST have CRLF, zero UTF-8 BOM, and 100% ASCII bytes (`install.bat`, `uninstall.bat`, and the entire batch launcher before `#__STARVEJIT_PS__` in `diagnose.bat`); `tools/install.ps1` MUST be ASCII-only without a BOM; `tests/dst/test_win64_setup.ps1` MUST start with UTF-8 BOM (`\xef\xbb\xbf`). The earlier BOM on `install.ps1` (`v1.1.0` to `v1.3.0`) broke the README one-liner with `InvalidLeftHandSide` at `param()`.
   - `install.bat` uses `pushd "%src%"` + relative ASCII `dbghelp.dll` for `findstr`, atomic rollback on locked `dbghelp.dll`, and trailing-backslash normalization (`%~1`); `install.ps1` forces TLS 1.2, `-UseBasicParsing`, `[Text.Encoding]::UTF8` VDF parsing, highest-`buildid` library ranking, and fail-closed exact-token `SHA256SUMS.txt` checks.
5. **Verified Regression Tests**:
   - `tests/dst/test_win64_setup.ps1` (tests Unicode + `! []` paths `"库 [A]!"` & `"解压 ! [package]"`, PowerShell + pure-batch fallback, locked-DLL rollback, `.bak` preservation, trailing backslashes, `SHA256SUMS` spoof rejection, `irm | iex` parsing, and `buildid` ranking)
   - `tests/reporter/test_reporter.py` (`test_ascii_launcher`)
   - `tests/dst/test_linux_setup.py` (24 Linux/Proton/Steam Deck `install.sh` & `user.reg` surgical override/rollback tests)

#### Entry 23: Stripped PE64 `SizeOfImage` Drift Breaking Breakpad `INFO CODE_ID` Symbolication (`reporter_symbols.py --image`)
1. **ID / Commit SHA / Context**: Commit `aebeea5` (`v1.2.10`); `tools/release/stage_reporter.sh`, `tools/release/reporter_symbols.py`, `tools/release/package_release.sh`.
2. **Exact Symptom**: After enabling `llvm-strip --strip-all` on staged release binaries in `v1.2.10` (shrinking unpacked Workshop native files from `12.39 MB` to `~7.8 MB`), Breakpad `.sym` files generated solely from the unstripped `lib/win64/dbghelp.dll` had an `INFO CODE_ID` whose `SizeOfImage` suffix no longer matched the stripped `dbghelp.dll` actually shipped to users!
3. **Root Cause**: On PE64, `llvm-strip --strip-all` removes trailing `.debug_*` / symbol sections and recalculates `OptionalHeader.SizeOfImage`. Because Windows crash `CODE_ID` is `format("%08X%x", TimeDateStamp, SizeOfImage)`, stripping changes `CODE_ID` even though `PDBGUID` + `PDBAge` (`debug_id`) and `.text` RVAs are untouched.
4. **Invariant / Fix**: Added `--image <shipped_stripped_binary>` to `tools/release/reporter_symbols.py`: it extracts function symbols from the unstripped build artifact, verifies `(system, debug_id, image_base)` match the stripped shipped binary, and writes the **shipped** binary's `INFO CODE_ID` into the `.sym` bundle. Enforced end-to-end by `tests/dst/check_release_packages.py`.
5. **Verified Regression Tests**:
   - `tests/dst/check_release_packages.py` (verifies every release archive + Workshop `StarveJIT-*-symbols.zip` matches the exact shipped stripped PE/ELF `(debug_id, code_id)`)

#### Entry 24: Steam Workshop `steamcmd` Infinite `"Mod Out of Date"` Loop, Session-Kick Trap, Python 3.14 `_layout_ = "ms"` ABI & BBCode `8,000`-Byte / `[code]` Limits
1. **ID / Commit SHA / Context**: Commits `3d668c5` (`v1.1.5`), `5793002` & `2f73e6e` (`v1.1.8`), `735a30b` (`v1.2.9`); `tools/release/publish_workshop.py`, `workshop/description_{en,zh,zht,ko}.txt`, `tools/check_repo_invariants.py`.
2. **Exact Symptom**:
   - Publishing a Workshop update via `steamcmd +login ... +workshop_build_item` kicked the developer's running Steam desktop client offline (breaking Steam Cloud Sync) AND left the old `version:<old>` Workshop tag on Steam while `modinfo.lua` had `<new>`, trapping every DST subscriber in an infinite `"Mod Out of Date"` re-download loop on launch!
   - When `workshop/description_zh.txt` exceeded `8,000` UTF-8 bytes, Steamworks `SubmitItemUpdate` rejected the upload with `k_EResultInvalidParam (8)`.
   - `[code]...[/code]` tags in Workshop BBCode rendered as giant full-width block boxes breaking bullet lists.
   - On Python 3.14+, `ctypes.Structure` with `_pack_ = 4` defaulted to GCC/SysV bitfield/alignment layout unless `_layout_ = "ms"` was specified for Steamworks' 4-byte-packed callback structs (`SubmitItemUpdateResult_t`).
3. **Root Cause**: `steamcmd` VDF lacks a `tags` field for DST's `version:<ver>` tag protocol; Steam UGC caps per-language descriptions at `8,000` UTF-8 bytes; and Steamworks SDK headers pack callback structs with `#pragma pack(push, 4)` (`_pack_ = 4`, `_layout_ = "ms"`).
4. **Invariant / Fix**:
   - Built `tools/release/publish_workshop.py` driving `libsteam_api.so` (`ISteamUGC_v016` + `ISteamUtils_v010`) through the already-running desktop Steam client (`SteamAppId=322330`), uploading `"english"` primary first with exact tags `["client_only_mod", "tweak", "utility", "version:<ver>"]`, syncing `"schinese"`, `"tchinese"`, and `"koreana"` descriptions, handling partial multi-language failures via `WorkshopPublishError`, and polling `GetPublishedFileDetails/v1/` until `version:<ver>` is live.
   - Enforced `<= 8,000` UTF-8 bytes and zero `[code]`/`[/code]` tags across all 4 `workshop/description_*.txt` files in both `tools/check_repo_invariants.py` and `tools/release/publish_workshop.py`.
5. **Verified Regression Tests**:
   - `tests/dst/test_publish_workshop.py` (`test_descriptions_only_preserves_visibility_and_older_live_version_tag`, `test_tags_only_omits_visibility_and_updates_tags_once`, `test_full_release_sets_selected_visibility_once_and_preserves_agreement_flag`, `test_second_language_failure_reports_partial_state_and_verifies_primary_tags`, `test_primary_failure_advises_checking_remote_state_before_reupload`)

#### Entry 25: Headless Wine GUI / Mono / Gecko Dialog Hang in Automated CI & Reporter Tests
1. **ID / Commit SHA / Context**: Commit `4d83d19` (`v1.2.13`); `tests/reporter/test_reporter.py` and headless Wine test runners.
2. **Exact Symptom**: Running Win64 reporter and conformance tests under Wine on machines with an active `$DISPLAY` / `$WAYLAND_DISPLAY` popped interactive Wine Mono / Gecko installer dialogs or stole focus / hung waiting for GUI input.
3. **Root Cause**: Without `WINEDLLOVERRIDES="mscoree,mshtml="` and display unsetting in headless subprocesses, Wine initializes X11/Wayland windows and prompts to install Mono/Gecko on first prefix touch.
4. **Invariant / Fix**: Stripped `DISPLAY`/`WAYLAND_DISPLAY` in headless Wine test invocations and set `WINEDLLOVERRIDES="mscoree,mshtml="` (`4d83d19`).
5. **Verified Regression Tests**:
   - `tests/reporter/test_reporter.py` (`test_headless_overrides_and_display_isolation`)

#### Entry 26: Partial `bin64\StarveJIT\` (`REPORTER_INCOMPLETE` Missing `reporter.version`) Installer Wedge & Catch-All `"Close DST and the reporter"` False Diagnosis
1. **ID / Commit SHA / Context**: Steam Workshop user report (`化学生命`, matched to Sentry `STARVEJIT-E` `f53221cd835b49589ff3fb0903f23ed4` `starvejit_install.log`); `tools/install.ps1`, `dst/scripts/starvejit-dst-win64-{install,uninstall}.bat`, `tools/install.sh`.
2. **Exact Symptom**: After closing DST completely, running `install_windows.bat` / `install.ps1` repeatedly failed with `"Close DST and the reporter, then retry. 请先关闭游戏和上报程序。"` while `starvejit_install.log` recorded `result=rolled_back reason="Keeping unrelated file: ...\bin64\StarveJIT\StarveJITReporter.exe"` alongside a leftover `bin64\.sj-setup-*` staging folder and a `bin64\StarveJIT\` folder containing only `StarveJITReporter.exe` (missing `reporter.version` and `dsn.txt`).
3. **Root Cause**:
   - If a user manually deleted files while `StarveJITReporter.exe` was still running (or an earlier rollback collided with a running `StarveJITReporter.exe`), `reporter.version` was deleted while our `StarveJITReporter.exe` remained on disk.
   - All installers (`install.ps1`, `install.bat`, `uninstall.bat`, `install.sh`) gated ownership of `StarveJIT\*` exclusively on `reporter.version` existing, mistaking our own `StarveJITReporter.exe` / `starvejit-reporter` / `dsn.txt` for third-party unrelated files and wedging both reinstall and uninstall.
   - `Update-StarveJit` in `tools/install.ps1` moved `StarveJIT\*` before `dbghelp.dll` and wrapped every exception inside `try` (including `"Keeping unrelated file"` and `UnauthorizedAccessException`) with `"Close DST and the reporter, then retry"`.
   - When `install_windows.bat` ran from `steamapps\workshop\content\322330\3853257361`, `install.ps1` only checked the sibling `common\` folder instead of ranking all Steam libraries when DST had been moved to another disk.
4. **Invariant / Fix**:
   - Added per-file ownership verification (`Test-StarveJitReporterFile` in `tools/install.ps1`, `:owned_reporter_exe`/`:owned_reporter_dsn` in `install.bat` & `uninstall.bat`, `is_owned_reporter_file` in `tools/install.sh`) checking `"StarveJIT reporter:"` + `"starvejit-reporter/"` on reporter binaries and Sentry DSN syntax on `dsn.txt`, while still protecting genuinely unrelated files.
   - Added pre-flight `Wait-TargetProcessesIdle` (auto-waiting up to 6s for post-exit `StarveJITReporter.exe` log flush), stale `.sj-setup-*`/`.sj-rb` cleanup, `dbghelp.dll`-first move ordering, separated `Keeping unrelated file` / `UnauthorizedAccessException` / locked-process error messages, and cross-disk `libraryfolders.vdf` ranking from Workshop packages.
5. **Verified Regression Tests**:
   - `tests/dst/test_win64_setup.ps1`
   - `tests/dst/test_linux_setup.py` (`test_partial_reporter_without_version_marker_and_unrelated_guard`)

#### Entry 27: Cross-Platform Zero-Wait Native Auto-Updater — Post-Loader-Lock Win64 Chaining, Minisign Torsion/Comment Binding, Cross-Slice Manifest Triplet & Atomic Root Rollback
1. **ID / Commit SHA / Context**: Native Auto-Updater implementation & 2-slice Pirten Codex audit (`dst/updater/`, `dst/inject/`, `dst/reporter/`, `tools/release/updater_manifest.py`, `tools/install.{ps1,sh}`, `workshop/modmain.lua`).
2. **Exact Symptom**:
   - Updating native binaries (`dbghelp.dll` / `libstarvejit_dst.so` + Crash Reporter) previously required manual script execution on every StarveJIT or Klei DST build release.
   - During Codex adversarial review & fault-injection testing, several subtle cross-platform hazards were uncovered and eliminated before release: (1) Windows Loader Lock deadlock hazard if engine chaining or worker spawning ran inside `DllMain`; (2) Wine/Windows `BaseDllName` collision if a chained engine DLL shared the basename `dbghelp.dll`; (3) `--self-test --require-match` exit-code conflation between a broken installed DLL (`1`) and a healthy build-mismatched DLL (`3`); (4) cross-slice schema mismatch where Workshop-only manifests emitted empty `archive_sha512=""` placeholders and timestamped `minisign` trusted comments rejected by `sj_updater_verify_and_parse_manifest`; (5) `stage_reporter.sh` scanning only ASCII (missing UTF-16LE `SJ_TEST_` wide strings in Win64 binaries); and (6) synchronous double-`fsync` on routine `pending_pid` writes pushing warm-boot check latency above `2 ms`.
3. **Root Cause**:
   - Windows forbids `LoadLibrary`/`CreateProcess` inside `DllMain` and caches loaded modules by `BaseDllName` when resolving unqualified imports.
   - `sj_updater.c` strictly validates `minisign` trusted comment `starvejit:dst:x64:<version>` before JSON parsing and requires `archive`, `archive_size`, and `archive_sha512` to either be all valid or all omitted (for Workshop-only manifests).
4. **Invariant / Fix**:
   - Implemented post-Loader-Lock 14-byte `AddressOfEntryPoint` bootstrapper (`sj_win64_ep_thunk` with 184-byte `.seh_proc` unwind frame saving `rax..r11` & `xmm0..xmm5`) in `dst/inject/sj_win64_entry.inc` chaining `StarveJIT/engines/<ver>/starvejit_engine.dll` via `starvejit_win64_activate`, plus pre-`exec` `--apply-local` in `dst/scripts/starvejit-dst-launch` and `LD_PRELOAD`-scrubbed double-fork `--auto-update` in `dst/inject/sj_dst_inject.c` (even on unmatched DST builds or `STARVEJIT_REPORTS=0`).
   - Hardened `dst/updater/sj_minisign.c` (`[8]A == O` & `[8]R == O` torsion rejection + exact `starvejit:dst:x64:<version>` trusted-comment binding + immediate durable `primary_revoked=1`), `dst/updater/sj_archive_min.c` (LFH-vs-CD ZIP anti-spoofing + single-member GZIP/TAR/PAX validation), `dst/updater/sj_updater.c` (separated `.update.lock` from locked monotonic `updater.state` merges + `< 1.9 ms` warm-boot fast path), and `dst/updater/sj_updater_worker.cpp` (`SJ_UPDATER_SELF_TEST_NO_MATCH = 3`, atomic `previous/` snapshot + reverse rollback on mid-promotion I/O failure).
   - Aligned `tools/release/updater_manifest.py` (omitting `archive*` triplet on Workshop-only manifests, exact trusted comment, deterministic bidirectional `package_release.sh` <-> `package_workshop.sh` signature reuse), added UTF-16LE `SJ_TEST_` leak blocking in `tools/release/stage_reporter.sh`, and routed Main Menu staged-update status (`workshop/modmain.lua`) through read-only C getter `_G.starvejit.updater_ready_version()` reading `<bin64>/StarveJIT/updater_status.txt` directly when active (with `--klei-conf` `<PersistUserStorage>/client_save/unsafedata/starvejit_updater_status.txt` VFS fallback exclusively on unmatched-build Vanilla boots, never writing into `<DST>/data/unsafedata/`).
5. **Verified Regression Tests**:
   - `tests/reporter/test_updater_core.c`
   - `tests/reporter/test_reporter.py` (`TestUpdater`)
   - `tests/dst/test_updater_manifest.py`
   - `tests/dst/test_linux_setup.py`
   - `tests/dst/test_win64_setup.ps1`

### B.5 Dedicated server teardown and crash reporting

#### Entry 28 — Steam worker lifetime during Win64 dedicated server exit

1. **ID / Context** — `STARVEJIT-1PP`, `STARVEJIT-S2`, `STARVEJIT-QQ`. Standalone servers and self-hosted child shards.
2. **Exact symptom** — Steam could fault during shutdown after a fatal mod error. A handled breakpoint or more than 32 concurrent Lua states could also prevent cleanup on a clean exit.
3. **Root cause** — A world reset can register the host exit callback long before the last VM closes. Calling Steam during an abort can unload code beneath a waiting worker. The old VM table counted opens beyond its capacity but lost their closes.
4. **Invariant / Fix** — In `dst/inject/sj_dst_inject_win64.c`, paired atomic VM counts guard `sj_finish_steam_server` on the host's `msvcr90.dll!_onexit` list. Skip shutdown for an open VM, panic or non-breakpoint fault less than five seconds old. A handled `EXCEPTION_BREAKPOINT` alone permits cleanup. For a live pipe, pin loaded `crashhandler64.dll`, `steamclient64.dll`, `tier0_s64.dll` and `vstdlib_s64.dll` before `SteamGameServer_Shutdown`.
5. **Verified regression tests** — `tests/c_api/dst_win64/test_win64_dedi_teardown_and_veh.c` covers 33 states, panic, breakpoint-to-AV replacement, CRT/GS/heap aborts and a child process that unloads pinned test DLLs.

#### Entry 29 — Fault attribution, shard logs and minidump discovery

1. **ID / Context** — `STARVEJIT-66`, `STARVEJIT-T1`, `STARVEJIT-1H6`, `STARVEJIT-2R`, `STARVEJIT-3H`, `STARVEJIT-DV`, `STARVEJIT-XM`, `STARVEJIT-RK`.
2. **Exact symptom** — External stops and host OOMs generated spurious reports. A teardown fault could hide a server Lua error, and stale local logs or truncated Unicode paths could lose the active shard's traceback or dump.
3. **Root cause** — Windows reports first-chance exceptions even when execution resumes. A dump can describe a secondary fault. Klei can log under a user or cloud shard while writing the dump at the configuration root.
4. **Invariant / Fix**
   - `dst/telemetry/sj_reporter_win64.h` registers the VEH with `First=1`. `dst/telemetry/sj_win_crash.h` records `0x80000003` and `0xc0000417` and leaves breakpoint records replaceable. `dst/reporter/monitor.cpp` requires an exact nonzero Windows exit match, flushes pending `LuaError` first and suppresses recent dump-less server teardown noise. StarveJIT or JIT evidence in the PC or callers of either stack survives teardown and host `0xe04f4f4d` filtering. External termination alone stays quiet, including Linux `SIGHUP` in `dst/reporter/monitor_linux.cpp`.
   - The launcher ranks local, `CloudSaves` and Steam `userdata` copies of `server_log.txt` by `ftLastWriteTime` with five seconds of tolerance. Invalid explicit paths fail and stale wildcard hits cannot redirect the watcher. `dst/reporter/monitor.cpp` accepts canonical Base64 `-d` hints with UTF-8 `.dmp` names. `dst/reporter/monitor_win.cpp` checks the log directory and, for servers, the nearest recognized Klei configuration or Steam storage root. Both hinted and default dumps must match the process ID and time window.
5. **Verified regression tests** — `tests/c_api/dst_win64/test_win64_dedi_teardown_and_veh.c`, `tests/reporter/test_reporter_monitor_sentry.py` and `tests/reporter/test_reporter.py`.

#### Entry 30 — Nested Lua tracebacks, recovery and duplicate reports

1. **ID / Context** — `STARVEJIT-1Q7`, `STARVEJIT-1DX`, `STARVEJIT-Y5`, `STARVEJIT-1MG`, `STARVEJIT-KB`, `STARVEJIT-JF`, `STARVEJIT-1QA`, `STARVEJIT-1D2`, `STARVEJIT-VF`.
2. **Exact symptom** — Fatal `SpawnPrefab` rethrows disappeared, recursive locals moved to the wrong frame, and diagnostic copies could duplicate or displace the real mod error.
3. **Root cause** — Klei and mods print partial inner and outer stacks, embedded traceback strings and repeated passes. A `pcall` frame alone cannot establish recovery. A nested CRSM marker can interrupt a delimited block.
4. **Invariant / Fix** — `dst/reporter/log.cpp` merges `#`/`@` StackTrace frames by contiguous overlap, skips embedded `inCaseOfPanic` text and unwraps `DisplayBadMods` iteratively. Suppress direct `pcall(SpawnPrefab)` probes only on positive recovery such as `Sim unpaused`. CRSM delimiters and hard lifecycle resets take priority over nested markers. Preserve unstamped post-banner headlines and multiline `Error loading file` messages. Anchor `location()` while accepting extensionless encrypted chunk names. Filter `RemoteCommandInput:` typos and diagnostic `debugstack()` output. Match Pass-1 and Pass-2 by their shared inner frame prefix in either order, retaining recursive locals and distinct mod callers.
5. **Verified regression tests** — `tests/reporter/test_reporter_log_sentry.py` and `tests/reporter/test_reporter.py`.
