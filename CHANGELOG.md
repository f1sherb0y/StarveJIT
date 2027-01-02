# Changelog

All notable changes to **StarveJIT** will be documented in this file.

## [1.3.4] - 2027-01-02

- Fixed **Lua 5.1 stdlib, parser, environment & encrypted-mod parity bugs** (`vm/src/lib_table.c`, `vm/src/lj_parse.c`, `vm/src/lj_lex.c`, `vm/src/lj_debug.c`, `vm/src/lib_base.c`, `vm/src/lj_api.c`):
  - **`table.sort` comparator bounds parity (`STARVEJIT-WM`):** Aligned `auxsort` strict comparison bounds (`i > u` / `j < l`) with DST's shipped PUC-Rio Lua 5.1.4, fixing `invalid order function for sorting` in *Craft Pot* (`workshop-727774324`) and other custom recipe sorters.
  - **Nested streaming parser & extended-constant cleanup (`STARVEJIT-1KW`):** Fixed `proto_begin` `LexState` resolution across nested streaming chunks and linked extended-constant `SJKPinList` nodes lazily onto `LexState.sj_kpinned` so lexer errors and throwing `load(reader)` callbacks never leak pinned constant arrays while keeping `FuncState` on the C stack.
  - **Chilla-VM / vararg tail-call & shaped environment parity (`STARVEJIT-142`, `STARVEJIT-143`):** Unwrapped `FRAME_VARG` frames before `sj_tailcall_count` in `lj_debug.c` and unshaped shaped function/thread environments in `lua_setfenv` (`setfenv` / `debug.setfenv`).
- Hardened **Tier-0 CVM, Tier-1.5 MJIT, Tier-2 TraceJIT, and GC64 Slab/Allocator soundness** (`vm/src/cvm/`, `vm/src/mjit/`, `vm/src/lj_record.c`, `vm/src/lj_ffrecord.c`, `vm/src/lj_snap.c`, `vm/src/lj_asm.c`, `vm/src/lj_tab.c`, `vm/src/sj_gc_slab.inc`, `vm/src/lj_alloc.c`):
  - **Off-stack `CallInfo` frame-link preservation (`STARVEJIT-1GK`, `STARVEJIT-1B6`):** Saved and restored `LJ_FR2` `[base - 2]`/`[base - 1]` frame links across `sj_cvm_funcc_do` and `mjit_h_call` when 0-arg `lua_CFunction`s perform negative-index stack writes, fixed FFI `LJ_CONT_TAILCALL` continuations and `LUA_MASKRET` stack-reallocation caller recovery, and bounded `mjit_h_growstack` to `pt->numparams + 1u`.
  - **TraceJIT Clean-Above-Top invariant & mutable `io.file` metatable guards (`STARVEJIT-19T`, `STARVEJIT-CZ`, `STARVEJIT-1JD`):** Cleared vacated `J->slot[]` entries on frame pops, slot shrinks, and 1-result `next(t)` calls, guarded `uint8_t` `baseslot`/`topslot` bounds, and added `IRFL_UDATA_META` guards for mutable `UDTYPE_IO_FILE` metatables.
  - **Transactional shaped-table resize & GC64 slab/`dlmalloc` hardening (`STARVEJIT-1DG`, `STARVEJIT-1F0`, `STARVEJIT-15W`):** Preserved `sj_shape_hbits` in `lj_tab_reasize` (`BC_TSETM`), made `lj_tab_resize` OOM-transactional without `g->gc.total` drift, cleared exhausted bump cursors with cycle detection in `sj_slab_trim`, bounded 64-bit `GCSize` doubling in `lj_mem_grow`, and verified 47-bit `LJ_GC64` bounds on Linux `CALL_MREMAP_NOMOVE`.
- Hardened **Windows Dedicated Server Steamworks teardown, Win64 VEH priority, and Crash Reporter v2** (`dst/inject/sj_dst_inject_win64.c`, `dst/telemetry/`, `dst/reporter/`):
  - **Dedicated Server `_onexit` `crashhandler64.dll` pinning & fault bypass (`STARVEJIT-1PP`, `STARVEJIT-S2`, `STARVEJIT-QQ`):** Pinned `crashhandler64.dll` and `steamclient64.dll` before `SteamGameServer_Shutdown()` on clean exits and bypassed shutdown on open-VM `exit(6)` / panic / fatal hardware faults; registered Win64 VEH with `First=1` and timestamp-ranked `CloudSaves` / `userdata` `server_log.txt` discovery (`STARVEJIT-2R`, `STARVEJIT-DV`, `STARVEJIT-3H`).
  - **Crash Reporter signal/exit attribution & `LuaError` parser accuracy (`STARVEJIT-66`, `STARVEJIT-T1`, `STARVEJIT-1H6`, `STARVEJIT-XM`):** Suppressed external force-kills (`0xffffffff`, `0x40010004`, Linux `SIGHUP` `0x81`, Klei `0xe04f4f4d` host OOM, benign `0x80000003`), prioritized pending server `LuaError` reports over teardown faults, and upgraded `log.cpp` across `#`/`@` nested `StackTrace`, delimited `CRSM` blocks, encrypted chunk locations, and console/diagnostic traceback filtering.
- **`v1.3.3` installations** will stage `v1.3.4` automatically in the background and activate it on the next restart; **`v1.3.2` and older installations** should quit DST and run the installer once to enable signed automatic updates.

## [1.3.3] - 2027-01-02

- Added **Cross-Platform Zero-Wait Signed Native Auto-Updater** across Windows Client, Self-Hosted worlds, Windows Dedicated Server, Proton, and Linux x86-64 Dedicated Server (`dst/updater/`, `dst/inject/`, `dst/reporter/`, `tools/release/updater_manifest.py`, `workshop/modmain.lua`):
  - **Cryptographic Verification & Cold-Spare Key Rotation (`sj_minisign.c`, `sj_archive_min.c`):** Pure-C Ed25519 + BLAKE2b `minisign` verification (with `[8]A == O` / `[8]R == O` small-order torsion rejection, exact `starvejit:dst:x64:<version>` trusted-comment binding, durable `primary_revoked=1` rotation on cold-spare key acceptance, and per-file SHA-512 + ZIP LFH-vs-CD / TAR/PAX validation).
  - **Zero-Duplicate-Download Tiered Delivery (`sj_updater_worker.cpp`):** Reuses already-synced local Steam Workshop (`3853257361`) binaries with zero network traffic when up to date, and automatically falls back to signed GitHub Releases (`manifest.json` + `manifest.json.minisig`) when Steam has not synced yet — including on newly released unported DST builds where hooks safely bypassed to Vanilla Lua.
  - **Post-Loader-Lock Win64 Engine Chaining, Linux Pre-`exec` Promotion & Crash Rollback (`sj_win64_entry.inc`, `sj_updater.c`, `starvejit-dst-launch`):** On Windows, a 14-byte `AddressOfEntryPoint` bootstrapper activates verified staged engines (`StarveJIT\engines\<ver>\starvejit_engine.dll`) immediately on the next game launch and promotes `bin64\dbghelp.dll` on clean exit, with `--self-test` child-process preflight and automatic 2-strike boot-crash blacklisting/rollback to `previous\`. On Linux, `starvejit-dst-launch` applies verified local updates pre-`exec` while `LD_PRELOAD` runs background staging independently of `STARVEJIT_REPORTS`.
  - **Main Menu Status Notice & Independent Opt-Out (`workshop/modmain.lua`, `sj_dst_inject_win64.c`):** Exposes read-only C getter `starvejit.updater_ready_version()` (with Klei `PersistUserStorage` `client_save/unsafedata/` fallback on unported builds) and highlights staged updates on the Main Menu (`StarveJIT vX.Y.Z (Restart to activate)` / `（重启生效）`) with live background refresh. Disable automatic updates anytime via `STARVEJIT_AUTO_UPDATE=0` or `bin64/StarveJIT/updates.disabled`.
- **Existing `v1.3.2` and older installations:** Quit DST, stop any local dedicated servers, and run the installer **one last time** to upgrade to `v1.3.3`; subsequent signed StarveJIT and DST build updates will stage automatically in the background and take effect on restart.

## [1.3.2] - 2027-01-01

- Fixed ***Don't Starve Alone / 独行长路* (`workshop-2657513551`) Cave entrance/exit portal spawning** (players spawning at the Florid Postern / `multiplayer_portal` instead of the linked Cave sinkhole or stairs) and **sustained `< 30 FPS` simulation time loss** (`dst/opt/win64_client/sj_fps_tween_{kernels,win64}.h`):
  - Retired the Win64 client `cSimulation::Update` catch-up pacer (`STARVEJIT_DST_OPT_SIM_CATCHUP_PACE`), preserving Klei's native `StaticScheduler` -> `SimScheduler` multi-tick frame ordering while keeping `FPSUnlock`, `AnimTween`, adaptive JIT frame budgets, gameplay GC soft-collect, async Auto-Hz monitor polling, and FMOD one-shot burst coalescing intact.
- Hardened **Windows, Proton, and Linux installers & uninstallers** (`tools/install.ps1`, `dst/scripts/starvejit-dst-win64-{install,uninstall}.bat`, `tools/install.sh`):
  - Verified per-file `StarveJITReporter` ownership (`StarveJITReporter.exe`, `starvejit-reporter`, `dsn.txt`) when `reporter.version` is missing so partial `bin64\StarveJIT\` folders recover and uninstall cleanly instead of failing with a false `"Close DST and the reporter"` / `unrelated_reporter_file` rollback, while continuing to protect genuinely unrelated files.
  - Added automatic post-exit `StarveJITReporter.exe` drain waiting, stale `.sj-setup-*`/`.sj-rb` cleanup, cross-disk Steam Workshop library discovery when DST was moved across drives, conflicting `bin64\` proxy-DLL warnings, and an offline local-Workshop PowerShell command for networks unable to reach `raw.githubusercontent.com`.
- Supports **Don't Starve Together builds `770015`, `768999`, `768736`, `768513`, and `765779` (64-bit)**. After updating, quit DST, stop any local dedicated servers, and rerun the installer to replace `dbghelp.dll` / `libstarvejit_dst.so`.

## [1.3.1] - 2026-12-31

- Eliminated **120+ stacked boulder/tree (`tree_rock`) bulk chop/mine physics lag spikes** and completed **Win64 / *Don't Starve Alone* (`DSA`) multi-threaded Bullet pipeline parity** (`dst/opt/common/sj_opt_bullet_*.h`, `dst/opt/linux/`, `dst/opt/win64_engine/`):
  - Single-pass deferred tombstone compaction across `removeCollisionObject` and `cleanProxyFromPairs`, eliminating quadratic `btHashedOverlappingPairCache` shifting when dozens of stacked rigid bodies are destroyed or spawned in a single tick.
  - Extended Bullet slab allocator to 6 classes including **`896 B` `btPersistentManifold` slabs**, parallelized narrowphase Phase 3B contact manifold updates, pre-masked parallel `btDbvt` collision culling (`Opt 55A`), hooked Win64 `ddw_vtable[25]` parallel island solving, and added a Client-Host / *Don't Starve Alone* `maxSubSteps = 2` catch-up cap to prevent physics spiral-of-death stalls.
- Eliminated **Win64 / Proton Unlocked-FPS (`120–240+ FPS`) 1%-low frame spikes** and gameplay GC pauses (`dst/opt/win64_client/`, `vm/src/lj_gc.c`, `vm/src/lj_trace.c`):
  - Bounded `collectgarbage("collect")` during active gameplay into `256 KiB` incremental soft-collect slices and sub-stepped `GCStrmark` `grayagain` atomic traversal (`~500 ms -> ~1.0 ms`), while preserving full synchronous collections on world load/save/reset.
  - Replaced global 900+-trace JIT flushes on C-closure hot-swaps with surgical per-`lua_CFunction` trace eviction, moved Auto-Hz `EnumDisplaySettingsW` monitor polling to an asynchronous background worker thread, added a `cSimulation::Update` catch-up pacer and Win64 `starvejit_prefault_reserve` arena pre-faulting, and introduced a per-frame FMOD one-shot sound burst coalescer (`125` simultaneous chop/hit sounds: `~14 ms -> 0.33 ms`).
- Fixed **Multiplayer `ReplicaManager3` `ShardClient` & `Follower` state synchronization** (`dst/opt/common/sj_opt_caches_rm3.h`, fixing remote dedicated server player-table / auto-pause sync) by guarding clean `PostSerialize` skips with `BitStream` cookie verification and `ShardClient`/`Follower` dirty checks.
- Fixed **VM closure, upvalue, bitmask, unlimited-thread Win64 SEH, and DST mod parity bugs** (including *Day & Night Shadows (Client) / 明与晦（客户端版）* `workshop-3835974651` compatibility):
  - Fixed dead `SLOAD #0` (`DCE` + `LJ_TRERR_GFAIL` `loop_undo`) trace recording, restricted `PROTO_UV_PRECLOSE` to post-close-dead slots with `lua_setupvalue` flag clearing, enforced unconditional function-environment guards on Tier-2 & MJIT property proxies across `setfenv`, added mandatory `lj_trace_flushall` + flag clearing in `lua_upvaluejoin` (preventing `asm_uref` Heap UAF), and hardened `\x1bLuaQ` `OP_CLOSURE` pseudo-op bounds verification.
  - Eliminated magic VM/allocator heuristics: separated overlapping `GCtab` `sj_fb_slot`/`colo` bitmasks, unified `!LJ_HASJIT` slab table allocation, paged `SJDirectTable` dynamically beyond 384 C bindings, replaced the 256-thread Win64 CVM SEH unwind table with a lock-free stack-canary frame slot + Win32 TLS (supporting unlimited threads), added `SJAllocBridge` multi-switch `lua_setallocf` safety, and tightened case-insensitive `HashedString`/tag/FMOD hash collision guards.
- Fixed the recommended Windows one-line online installer (`irm ... | iex`) in Windows PowerShell 5.1 (removing the UTF-8 BOM from `tools/install.ps1`) and removed `api.github.com` calls from the Windows and Linux online installers so shared/VPN addresses never hit `403 rate limit exceeded`.
- Added a generic, zero-overfit multi-build RVA, prologue, and struct-offset auto-port generator (`tools/dst_build/`) verified across all 5 supported DST builds (`770015`, `768999`, `768736`, `768513`, `765779`).
- After updating, quit DST, stop any local dedicated servers, and rerun the installer to replace `dbghelp.dll` / `libstarvejit_dst.so`.

## [1.3.0] - 2026-12-30

- Added full support for **Don't Starve Together Build `770015` (64-bit)** across Windows Client, Self-Hosted worlds, Proton, Windows Dedicated Server, and Linux x86-64 Dedicated Server, while preserving single-binary multi-build compatibility with `768999`, `768736`, `768513`, and `765779` (including dual Authenticode signatures for Steam `322330` and standalone `343050` Windows Dedicated Server binaries).
- Introduced the **Clang `preserve_none + musttail` CVM Interpreter (`vm/src/cvm/`)** with zero-overhead direct tail-call dispatch and per-PC polymorphic/monomorphic inline table caches (`TGETS`/`TSETS`/`TGETV`/`TSETV`/`TGETB`/`TSETB`).
- Upgraded **Tier-1 Method JIT & Tier-1.5 Super-Stencils (`vm/src/mjit/`, `vm/src/cvm/stencils/`)** to a cross-ABI **Copy-and-Patch** stencil architecture across both Linux SysV x86-64 and Windows x64 (`RtlAddFunctionTable` SEH unwind parity), eliminating handwritten x64 assembly divergence while accelerating cold/warm Lua method compilation.
- Ported all flagship Linux C++ engine optimizations (**Opts 33–75D**) onto a unified cross-platform kernel library (`dst/opt/common/sj_opt_*.h`) and brought full parity to the **Win64 Unified Dual-Profile Engine (`dst/opt/win64_engine/12_opts_33_75_port.inc`)** across Windows Client, Self-Hosted worlds, and Windows Dedicated Server:
  - **Opt 42 Pure-Win32 Parallel Bullet Worker Pool (`STARVEJIT_DST_PHYSICS_THREADS`):** Zero-dependency `SRWLOCK` + `CONDITION_VARIABLE` worker pool (`kernel32.dll` only, zero `libwinpthread` DLLs) accelerating `predictUnconstrainedMotion`, `integrateTransforms`, `updateActivationState`, `btDbvt` SSE2 AABB checks, and LPT / 128-color constraint batching on Dedicated Servers and Self-Hosted Clients (automatically idle on pure remote clients).
  - **Opt 66A 5-Class Aligned Bullet Slab Allocator:** `{64, 80, 128, 256, 672B}` 16B/32B/64B-aligned thread-safe slabs covering `btRigidBody` (`664B`) and `btCapsuleShape` (`72B`).
  - **EMPU v6 (`Opts 46B/46C/68A/69C`) & `FindEntities v6` (`Opts 44/60A–B/61C–D/68B/73B`):** 4,096-slot self-verifying entity active-component bitmask cache, `cTransform::Update` no-op interpolation skip, `cTagSet::HasTag` SSE2 detour, inline `add_merged_u32`/`try_remove_u32`, 2,048-slot `AddTag` & `HashedString` intern caches, 16-slot mutation-exact Lua tag-table query cache, top-K distance selection, and two-circle `CheckSleepers` spatial culling.
  - **Opts 54A/59D-1/62A/65B/71B/74B:** 256-slot UAF-safe metatable `__index` prover cache for `OnPhysicsWake` read-only skip, 64-slot `btCompoundShape` inertia memoization cache, `btDiscreteDynamicsWorld::synchronizeSingleMotionState` translate-only detour, and hoisted `ServerSleepPred` evaluation.
- Unified all 19 C++ engine class layouts onto disassembler-verified `dst/opt/sj_dst_abi.h` + `meta.inc` typed offset macros (`SJ_<CLASS>_OFF_*`, zero raw magic-hex struct offsets), compacted per-build `bindings.json` schemas (`-76,845 LOC` deduplication), and added fail-closed `bullet.phys_motion_vtbl` RVA verification across all 5 builds.
- After updating, quit DST, stop any local dedicated servers, and rerun the installer to replace `dbghelp.dll` / `libstarvejit_dst.so`.

## [1.2.13] - 2026-12-27

- Fixed the *Functional Medal / 能力勋章* (`workshop-1909182187`) + *Action Preview / RB3动作预览* (`workshop-3479690934`) box-select planting crash (`STARVEJIT-A8`: Tier-1 MJIT `BC_CAT` now OSR-exits to the interpreter before `lj_meta_cat` mutates coroutine stack slots across yields).
- Fixed Win64 / Proton Client `AnimTween` (Opt 10) multi-element cross-matching visual glitches on fireflies, pond ripples, and the character burning overlay (`fire_over`).
- Restored Linux x86-64 Dedicated Server & CLI compatibility with `glibc >= 2.29` (fixing `GLIBC_2.38 not found` on Debian 12 `glibc 2.36` and Ubuntu 20.04 containers via `sj_glibc_compat` symbol wrappers and `-static-libstdc++`) and enforced an automated ELF64 symbol-version release gate (`check_release_packages.py`).
- Resolved 30+ Sentry Cloud VM, JIT, GC64/slab, and Win64 SEH unwind issues (`STARVEJIT-SJ`/`RS` mid-recording trace flush/abort NULL-slot crashes and root unpatching, `STARVEJIT-TJ` 64-bit bounds-checked wide-jump parser lists, O(1) empty-cache short-circuit + progressive backoff for ~200k `debug.sethook` trace-flush storms, `STARVEJIT-VW` Win64/Linux `lj_trace_exit` OOM unwind `CFRAME` wrapper, `STARVEJIT-V5`/`RJ`/`G0`/`V4`/`WX`/`J8`/`10R` `!retire` non-string tombstone marking & `GCROOT_FFI_FIN` minor-GC traversal, `STARVEJIT-T3`/`10K` transactional OOM-safe `lj_tab_resize` & 47-bit `checkptrGC` range checks, `STARVEJIT-J5` NULL-`CTState` `lj_cdata_free`, `rev_emit` Win32 CRT OOM double-free & headless Wine test isolation, and `STARVEJIT-H8`/`VB` PUC-Rio Lua 5.1 `symbexec`-style `lj_debug_slotname` & `\x1bLuaQ` colon-method error parity).
- Hardened Crash Reporter v2 (`STARVEJIT-2R` dump-less `debug_meta.images` emission + Win64 `RtlVirtualUnwind` stack walking, `STARVEJIT-NR` post-`LuaError` dedicated server `exit(6)` deduplication, and `STARVEJIT-SW` multi-line `require()` error headline preservation).
- Supports **Don't Starve Together builds `768999`, `768736`, `768513`, and `765779` (64-bit)**. After updating, quit DST, stop any local dedicated servers, and rerun the installer to replace `dbghelp.dll` / `libstarvejit_dst.so`.

## [1.2.12] - 2026-12-23

- Added support for **Don't Starve Together Build `768999` (64-bit)** across Windows Client, Self-Hosted worlds, Proton, Windows Dedicated Server, and Linux x86-64 Dedicated Server, while preserving single-binary multi-build compatibility with `768736`, `768513`, and `765779`.
- Adapted Linux and Windows C++ engine optimizations for Build `768999` (`cEntityManager::mMovedEntities` layout shift and deferred `1.6e10f` sleep queue threshold in `UpdateEntityPosition`, duplicate `Entity:Add*` component proxy reuse, inlined `GetComponentById` scan, and Authenticode dual-signature verification for `322330` vs `343050` Windows server binaries).
- Upgraded the multi-build profile pipeline (`tools/dst_build/cli.py port` & `verify_all.py`) with automated multi-anchor RVA/layout/contract extraction, generated per-build hook prologue macros (`SJ_LIN_SIG_*` / `SJ_WIN_SIG_*`), and disassembler instruction-boundary & PC-relocation checks across all Linux and Win64 detour windows.
- After updating, quit DST, stop any local dedicated servers, and rerun the installer to replace `dbghelp.dll` / `libstarvejit_dst.so`.

## [1.2.11] - 2026-12-21

- Fixed a Windows dedicated server exit crash (`0xc0000409`, STARVEJIT-2N). This also affected the Master and Caves processes when leaving a locally hosted world, even when the client exited normally.
- Dedicated servers now close a remaining Steam game-server connection once, after DST's own shutdown work and before Windows unloads Steam. Lua resets leave the connection alone. The change preserves the original exit status on startup errors.
- After updating, quit DST, stop local servers and rerun the installer to replace the installed `dbghelp.dll`. A host with separate client and server directories should update both.

## [1.2.10] - 2026-12-21

- Reduced the unpacked Workshop bundle from 12.39 MB to about 7.8 MB. The Windows and Linux crash reporters use size-optimized builds, and packaging strips private symbols from distribution copies.
- Kept the 1.2.9 gameplay features, crash reporting controls and support for DST builds `768736`, `768513` and `765779`. The Linux server release continues to target glibc 2.29.
- Added package checks for runtime sections, unwind data, imports, crash identifiers and matching native files across GitHub and Steam. The Breakpad exporter accepts `--image` to match symbols to the shipped binary.
- To update an existing installation, quit DST, stop any local dedicated servers and rerun the installer after downloading the new files.

## [1.2.9] - 2026-12-20

Built-in Win64 / Proton **Client High-Refresh FPS Unlock (Opt 9)** and **Native C++ Sub-Frame Animation Interpolation (Opt 10)**, multi-language Steam Workshop localization (`EN` / `ZH-CN` / `ZH-TW` / `KO`), scoped & atomic animation plugin handoff, and Workshop publisher / upgrade / removal safety hardening for **Don't Starve Together builds `768736`, `768513` and `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Proton client users — unlocks high-refresh display pacing (`Match Monitor VSync`, `30–1000 FPS`, `Uncapped`) and native C++ sub-frame skeletal/element animation tweening while keeping 30 Hz world simulation and saves 100% identical to Vanilla. Quit DST (and any local Windows Dedicated Server shards if using the online PowerShell installer) and re-run the installer (`install_windows.bat` / `install.ps1` or `bash install_proton.sh`) to update `<DST>/bin64/dbghelp.dll` in place.
- **Win64 / Proton Client High-Refresh FPS Unlock & EGL VSync Control (Opt 9, `dst/opt/win64_client/sj_fps_tween_{kernels,win64}.h`, `dst/inject/sj_dst_inject_win64.c`)**:
  - Added monitor-refresh VSync pacing (`auto` / `-1`), explicit `30–1000 FPS` targets, and `uncapped` (`0`, 1,000 FPS ceiling) with automatic 30 FPS throttling in Netbook Mode or when minimized, proportional `NetPace` & per-frame Lua GC slice scaling above 60 FPS, `EGLBoolean`-verified `eglSwapInterval` commit with bounded retries & surface-recreation re-application, and strict finite/integral Lua numeric validation.
- **Native C++ Sub-Frame Skeletal/Element Animation Interpolation (Opt 10, `dst/opt/win64_client/sj_fps_tween_{kernels,win64}.h`, `dst/opt/win64_client/04_opt7_8_bloom_gles2_init.inc`)**:
  - Added 32-bit FP32 polar-basis 2D affine bone/element interpolation across both the GPU `FastAnim` uniform path and the CPU per-element `mesh_matrix` path (including recursive child attachments, joint-socket sprite swaps, and `UniformCache=0` FP16 scratch fallback).
  - Fixed a repeated hold when DST removes a cycle from the animation clock. The renderer follows animation speed, local and replicated pauses, world pause and `AnimateWhilePaused` across render passes. It handles seeks and off-screen gaps and retains the single-sweep matching path for frame-swapped sprites.
  - Minimized windows throttle to 30 FPS without changing the graphics driver’s swap interval. Restoring the window applies pending VSync settings with a fresh retry budget and clears obsolete failures.
  - The renderer hands control to `dst_animation_tween` or `workshop-3844633071`. Other plugins can use words such as “animation” in their names without disabling interpolation or the mesh cache.
  - The client companion now refreshes the two storm overlays when a direct sandstorm-to-lunar-storm transition leaves the storm strength unchanged.
- **Workshop Companion, Localization & Publisher Hardening (`workshop/`, `tools/release/publish_workshop.py`)**:
  - Added full Simplified Chinese, Traditional Chinese, English, and Korean localization (`modinfo_{chs,cht}.lua`, third-party language-pack locale detection in `modmain.lua`, and localized Workshop descriptions), missing native capability detection when an older `dbghelp.dll` is loaded, safe scripted vs manual uninstall guidance, and metadata-preserving `--descriptions-only` / partial-failure reporting in `publish_workshop.py`.

## [1.2.8] - 2026-12-19

Support for **Don't Starve Together builds `768736`, `768513` and `765779` (64-bit)** across Linux x86-64 Dedicated Server, Windows x86-64 Dedicated Server, Windows x86-64 Client / Self-Hosted, and Proton, centralized multi-build profile & static verification architecture (`dst/builds/<build>/` + `tools/dst_build/`), and Win64 SEH nested callback unwind & cross-shard save parity fixes.

- A single runtime selects the matching Linux or Windows profile at startup. The Workshop companion and offline Windows diagnostic recognize all three releases. Unknown builds continue in vanilla mode.
- Added optional animation mesh caching for Windows and Proton clients, adapted from Noctice's PR #3. Set `STARVEJIT_DST_OPT_ANIM_MESH_CACHE=1` before launch to try it. The cache preserves the original boundaries of trimmed strips. Whole-animation opacity changes remain off by default.
- Extended the stock gameplay comparisons with bidirectional probes, inventory selection, shard season checks and repeated contacts from bgColorGray's issue #1 and PR #2.
- Linux now treats explicit `0` for `STARVEJIT_DST_DISABLE`, `STARVEJIT_DST_AUTO_GC` and `STARVEJIT_DST_DEBUG` the same as leaving them unset.
- Linux dedicated servers now close a Steam game server connection left open on normal offline exit.
- Fixed a Lua table lookup error that could make newly registered mod callbacks disappear after a garbage collection step.
- **Upgrade note**: Required for **DST builds `768513` and `768736` (Winter's Feast, 64-bit)** across Windows and Linux (previous `v1.2.7` safely falls back to Vanilla on Build `768513`). Quit DST and run `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **DST Build `768513` Engine & ABI Port (`dst/builds/768513/`, `dst/opt/{linux,win64_engine,win64_client}/`)**:
  - Updated all 3 role binary identities, Lua 5.1 C-API / oracle hooks, 33 `Luna<T>` registration tables, Linux PIE RVAs, Dual-Profile Win64 RVAs, and Win64 Client-exclusive RVAs for Build `768513` (`0` skipped hooks).
  - Ported all Build `768513` C++ layout & calling-convention changes across SysV and MSVC ABIs: shifted `cPhysicsComponent` fields (`mRelatedComponents`, `waker`, `transform`, `body >= 0x80`, `active`/`sleep`/`masks`/`rep_flags`), shifted `cAnimStateComponent` hidden-symbol vector & `sort_order`, added the trailing `uint8_t log_on_miss` parameter on `cAnimManager::FindBuild` & `FindAnim`, added Linux `cEntity::RegisterNetVar` duplicate-key `bool` return + `luaL_where` / `cLogger::Log` warning parity, enforced `Transform` proxy validation (`ComponentProxy::Validate`) without mutating `proxy->comp` on Direct-Bridge bailouts, and guarded `Physics:SetShape` (`SetSphere`/`SetCapsule`/`SetCylinder`) when `mRelatedComponents` is non-empty.
- **Centralized Multi-Build Architecture & Full-Coverage Static Verifiers (`dst/builds/`, `tools/dst_build/`, `tools/verify_win64_rvas.py`, `tools/verify_bin_cfg.py`, `tools/check_repo_invariants.py`)**:
  - Centralized per-build identities, typed ABI layouts, calling contracts, and bindings under `dst/builds/<build>/{build,bindings}.json`, generating zero-overhead compile-time C slices (`meta.inc`, `linux_rvas.inc`, `linux_hooks.inc`, `win64_rvas.inc`, `win64_hooks.inc`, `win64_client.inc`) while preserving both `765779` and `768513` profiles side by side.
  - Upgraded `tools/dst_build/cli.py` (`generate --all`, `matrix`, `verify`, `compare`, `check-drift`), `tools/verify_win64_rvas.py`, and `tools/verify_bin_cfg.py --strict` to enforce zero empty discovery (all 33 `Luna<T>` tables and component vtables per role), reject mixed-build binary sets, and verify both `765779` and `768513` simultaneously.
- **Win64 SEH Callback Unwind, LLP64/MSVCR90 & Cross-Shard Save Fixes (`vm/src/lj_err.c`, `tests/conformance/`, `tests/dst_gameplay/parity/`)**:
  - Fixed Win64 SEH `STATUS_LONGJUMP` error unwinding across nested C callbacks (such as `pcall` catching an error raised inside a `string.gsub` replacement callback, clearing `rec2.ExceptionFlags = 0` so intermediate callback frames do not clear `ExceptionCode` prematurely), aligned Win64 LLP64/MSVCR90 numeric edge cases and rooted NetVar lifetime tests, and verified Master + Caves cross-shard save & stock-reload parity.

## [1.2.7] - 2026-12-17

Giant DST Cave / modded save-file support (20 MB – 100+ MB `map_fn` chunks with millions of array literals at zero constant-pool cost + 4× `2,097,152`-entry extended constant pool), full 17-parameter **DST Official Lua 5.1.4 (Build `765779`) hardcoded limits parity** (including 250-slot `.lua`/`.luac`/`string.dump` parity, `LUAI_MAXCCALLS = 200` C-stack overflow protection, and 4,096-deep `string.match`), *《DST动画补帧》* (`workshop-3844633071`) out-of-the-box prologue yield, local `bin64/` conflicting proxy DLL auto-detection & Main Menu warning dialog, and `Transform` `mFollowers` Direct-Bridge re-entry guards (`STARVEJIT-AY`) for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — fixes `"has more than 524288 constants"` when loading 20 MB+ late-game Cave/modded world saves, aligns all hardcoded VM/compiler limits with Klei's shipped Lua 5.1 engine, enables out-of-the-box *《DST动画补帧》* (`workshop-3844633071`) compatibility, and automatically detects & warns if leftover proxy DLLs (such as old 240FPS / HyperSmooth `bin64\dinput8.dll`) are present. Quit DST and run `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Giant Save Files & 2.22M Extended Constant Pool (`vm/src/lj_parse.c`, `vm/src/lj_bc.h`, `vm/src/vm_x64.dasc`, `vm/src/mjit/07_bc_compiler.inc`, `vm/src/lj_record.c`, `vm/src/luac51/{02_transpiler,03_emitter_dump}.inc`)**:
  - **Zero-Constant Running Register Counter for Giant Table Constructors:** Synthesizes sequential array indices `narr >= 32,768` via a lazy 2-register counter (`BC_KSHORT 1` + `BC_ADDVV` + `BC_TSETV`) in both `.lua` source (`expr_table`) and `.luac` bytecode (`OP_SETLIST`, also fixing `SETLIST C=0, B=0` >25,550-element trailing multret indexing), consuming **0** constant-pool entries for million-element flat/nested tables (`0` bytecode change for normal `< 32,768`-element tables).
  - **4× Expanded Extended Constant Pool (`BC_KEXT0..BC_KEXT31`):** Expanded `SJ_KEXT_MAX` / `TR_KEXT_MAX` from `524,288` to `2,097,152` (>2.22M genuinely unique constants per function — 8.5× PUC-Rio Lua 5.1's `262,143` limit) across interpreter, Tier-1 MJIT, Tier-2 Trace JIT, `string.dump()`, and bytecode verifier, plus generalized `kpinned` for high-pool numbers.
- **Full DST Official Lua 5.1 (Build `765779`) Limits Parity (`vm/src/luaconf.h`, `vm/src/lj_def.h`, `vm/src/lib_string.c`, `vm/src/lj_parse.c`, `vm/src/lj_api.c`, `vm/src/lj_err.c`, `vm/src/vm_x64.dasc`, `vm/src/luac51/`)**:
  - **Full `MAXSTACK = 250` Slot Parity:** Raised internal `LJ_MAX_SLOTS` to `254` (keeping `LJ_MAX_JSLOTS = 250` and strict `.luac` `maxstacksize <= 250` / Lua 5.1 register `<= 250` validation) with lazy scratch-register sizing in `02_transpiler.inc` and `03_emitter_dump.inc`, so 250-slot functions compile, transpile, and `string.dump()` cleanly.
  - **`LUAI_MAXCCALLS = 200` (`+25` `xpcall` Headroom) C-Stack Protection:** Enforced exact Lua 5.1 `"C stack overflow"` at 200 nested C/resume/callback calls (`"error in error handling"` at 225) with DWARF/SEH unwind recovery and a 64-frame MJIT C-helper recursion threshold (`sj_mjit_cdepth`) that gracefully drops deep `NEEDSARG`/metamethod recursion to the zero-C-stack interpreter up to `LUAI_MAXCALLS = 20,000`.
  - **Deep Pattern Matching & Parameter Error Line Parity:** Raised `string.match` recursion cap from `200` to `LJ_MAX_PATDEPTH = 4,096` to match Lua 5.1.4 on long-text mod patterns, and initialized `fs->minline` prior to `parse_params` so `> 200`-parameter errors report exact function definition lines.
- **Mod Compatibility, Conflict Detection & Direct-Bridge Hardening (`dst/inject/sj_dst_inject_win64.c`, `dst/opt/`, `dst/plugins/`, `vm/src/lj_debug.c`, `workshop/modmain.lua`)**:
  - **Local `bin64/` Conflicting Proxy DLL Detection & Main Menu Alert:** Detects local `bin64\` proxy injectors (`dinput8.dll` from old 240FPS/HyperSmooth, `winmm.dll`/`Injector.dll`/`frida-gum.dll`, `iphlpapi.dll`, `version.dll` — never flagging `System32` DLLs), bypasses colliding Win64 C++ engine/render detours, and displays a Main Menu dialog guiding removal.
  - ***《DST动画补帧》* (`workshop-3844633071`) Prologue Yield:** Automatically restores `DrawAnimFrame` (`0x0f30e0`)'s 5-byte prologue right before dispatching client FFI plugins so `dst_animation_tween`'s 10-byte prologue check succeeds out of the box while keeping Opt 8B `BoneTrim` active whenever no FFI animation plugin is used.
  - **`Transform` `mFollowers` Direct-Bridge Guard (`STARVEJIT-AY`):** Added `ent->mFollowers` non-empty bailout guards on `SetScale`, `UpdateTransform`, `SetPosition`, and `SetRotation` across Win64 (`ent+0xd8..0xe0`) and Linux (`ent+0xb0..0xb8`), plus a `tvisfunc(pframe - 1)` frame-walk guard in `lj_debug_funcname`.

## [1.2.6] - 2026-12-17

Gameplay & simulation fixes (2×/high-speed projectile substep scaling, lag-compensation `NetPace` responsiveness, and *True Range+* polymorphic loop hang fix), deep multi-round VM/JIT & DST engine stability hardening, verified *【璇儿】Xuaner* (`workshop-3014076942`) server+client compatibility, and zero-overhead codebase modularization for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — fixes Ice Flingomatic / projectile landing offsets at `>= 2x` game speed, eliminates sluggish movement prediction ("heavy character feel") when lag compensation is enabled, fixes *True Range+* infinite-loop hangs, and hardens Direct-Bridge / Tier-1 MJIT / NetVar / Bullet edge cases at zero hot-path overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Gameplay, Simulation & Mod Compatibility Fixes (`dst/opt/linux/`, `dst/opt/win64_engine/`, `dst/opt/win64_client/`, `vm/src/mjit/`)**:
  - **2× / High-Speed Bullet Substep Scaling:** Scaled the dynamic Bullet physics `maxSubSteps` cap with `dt / (1/30)` on both Linux and Win64 so `TheSim:SetTimeScale(2+)` (and fast-ticking mods) step projectiles accurately without Ice Flingomatic snowball landing drift.
  - **Lag-Compensation (`NetPace`) Movement Responsiveness:** Tuned Win64 Client `Opt 3` `NetPace` packet pacing so local movement-prediction (`locomotor`) acknowledgements never queue behind deferred construction slices, eliminating sluggish character feel (e.g., Wolfgang / Mighty form) with lag compensation enabled.
  - ***True Range+* Polymorphic Hang Fix & *【璇儿】Xuaner* Compatibility:** Fixed a Tier-1 MJIT polymorphic call/loop interaction triggered by *True Range+* (`0` hangs across all 7 reproduction cases under `MJIT=1/0`), and verified full end-to-end compatibility with *【璇儿】Xuaner* (`workshop-3014076942` v6.2.5, character `moyuxuanli` + 208 prefabs) across Linux Dedicated Server and live Windows 64-bit Server + Steam Client multiplayer.
- **VM, Direct-Bridge & Engine Stability Hardening (`vm/src/`, `dst/opt/`, `dst/reporter/`)**:
  - **Direct-Bridge (`IR_CALLXS`) & Tier-1 MJIT Safety:** Synchronized `L->base = jb` across frameless C-API re-entry slow paths (`lj_api.c`, `lj_state.c`), added cold black-table tombstone write-barrier protection (`mjit_h_anybarriert`) in inline `FF_rawset`, emitted exact SysV DWARF CFA transitions around `STUB_CALL_IC`, added zero-hot-cost cold snapshot frame recovery (`sj_ccall_recover_frames`) while skipping synthetic `vm_jit_ccall_c` frames during `xpcall`/unwind, and guarded `lj_err_mem` `trace_exit_cp` OOM and cross-coroutine `sj_ccall_reenter_end` stack sweeps.
  - **GC-Free Engine Probes & Win64 Error Parity:** Added zero-allocation `starvejit_find_interned_str_pin` so `EntityManager::WallUpdate` dirty-event filtering and `OnPhysicsWake` probes never trigger GC inside `IR_CALLXS` / raw pointer spans; delegated Win64 `SimProxy:SpawnPrefab` Luna errors through `cSimulation::CallLuaFunction`; hardened `Class(props)` / `strict.lua` metatable guards, out-of-band tile invalidation, and 512-item Bullet DBVT frontier preservation.
  - **Crash Reporter Noise Filtering (`dst/reporter/log.cpp`):** Filtered interactive console typo `LUA ERROR` traces (`STARVEJIT-6S`) from telemetry noise.
- **Zero-Overhead Codebase Modularization (`vm/src/{mjit,profiler,luac51}/`, `dst/opt/{linux,win64_engine,win64_client}/`, `dst/plugins/`, `tools/{bin_cfg,sjprof_lib,release}/`, `docs/ARCHITECTURE_MAP.md`)**:
  - Split monolithic C/Python modules and test suites into domain-organized `< 3,000`-line slices enforced by `tools/check_repo_invariants.py` with bit-identical `.text` machine code.

## [1.2.5] - 2026-12-16

Full **Windows x64 ↔ Linux x64 StarveJIT VM parity** (enabling the Tier-1 Baseline Method JIT `SJ_HAS_MJIT=1` and the lean Tier-2 fast C-call trampoline `lj_vm_jit_ccall_c` on Win64 via a unified internal ABI + Win64 SEH), self-contained pure-C zero-dependency `MSVCR90` `strtod` literal parity, Klei DST Lua 5.1.4 `luaO_chunkid`/bytecode parity, and crash-reporter `LogUpLoad` filtering (`STARVEJIT-6J`) for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all Windows and Linux users — brings full Tier-1 Baseline Method JIT and fast C-call trampoline parity to Windows 64-bit Clients, Self-Hosted worlds, and Dedicated Servers, cutting Trace JIT pressure by ~16% and lowering P95/peak frame spikes with native Win64 SEH exception unwinding. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Full Win64 ↔ Linux StarveJIT VM Parity (`vm/src/lj_mjit.{h,c}`, `vm/src/vm_x64.dasc`, `vm/src/lj_frame.h`, `vm/src/lj_asm.c`, `vm/src/lj_ffrecord.c`, `vm/src/lj_vm.h`, `vm/src/host/buildvm_peobj.c`)**:
  - **Tier-1 Baseline Method JIT on Win64 (`SJ_HAS_MJIT=1`):** Ported the entire Tier-1 Method JIT from a single shared source of truth with zero duplicated bytecode lowering — keeping MJIT's unified internal register ABI (`r14/r15/rbx/rbp`, `xmm0..2` only) by saving `r14`/`r15` in `X64WIN` `saveregs`/`restoreregs`, routing all outgoing C-helper calls through a single per-arena 12-instruction `STUB_WIN64_CCALL` adapter (preserving compiler-generated `.seh_proc` on every C helper), registering 4 non-overlapping `RUNTIME_FUNCTION`/`UNWIND_INFO` entries per arena via `RtlAddFunctionTable`/`RtlDeleteFunctionTable`, adapting slab fast allocators (`e_call_vm_slab`) and Win64 positional float Direct-Bridge calls in `STUB_CALL_IC`, and fixing `STUB_TSETS` CFA alignment on both Linux and Win64.
  - **Tier-2 Fast C-Call Trampoline on Win64 (`lj_vm_jit_ccall_c`):** Eliminated the final `!LJ_ABI_WIN`-gated StarveJIT VM optimization by porting `->vm_jit_ccall_c` / `->vm_jit_ccall_fallback` to `X64WIN` with exact shadow-space/16B-aligned stack handling and a dedicated personality-free `.pdata`/`.xdata` entry in `buildvm_peobj.c` so `err_unwind_win_jit` cleanly unwinds throwing traced C calls back to Tier-2 side exits.
  - **Verification (`tests/c_api/test_embed.c`, native Windows 11 `winvm` + real Steam DST Client & Server E2E):** Added automated 8-GPR + 10-XMM callee-saved sentinel & SEH/pcall/OSR/T2→T1/traced-C-error unwind tests; verified 39/39 conformance, 731/731 upstream LuaJIT, 37/37 native Win64 C-API & DST unit suites, real Win64 DST Dedicated Server (8,904 Tier-1 functions compiled, `failed=0`), real Win64 Steam DST Client + Server live multiplayer (`252/253` Client Direct-Bridge, `1,326` in-world Client Tier-1 functions, `failed=0`), and unmodified *Colorful Helper* (`workshop-2845329337`, `1,138` Client Tier-1 functions, `0` errors).
- **Zero-Dependency Pure-C `MSVCR90` `strtod` & Real-DST Lua 5.1.4 Parity (`vm/src/sj_msvcr90_strtod.h`, `vm/src/lj_lex.c`, `vm/src/lj_debug.{c,h}`, `vm/src/lj_err.c`, `vm/src/lj_load.c`, `dst/sj_dst_inject*.c`, `AGENTS.md`)**:
  - Replaced runtime `MSVCR90.dll!strtod` delegation with a self-contained pure-C99 VS2008 `_fltin2`/`__strgtold12_l`/`_ld12tod` implementation (`vm/src/sj_msvcr90_strtod.h`, 0 external imports, `0 / 257,161` mismatches against real WinSxS `MSVCR90.dll`), and codified the permanent zero-external-CRT-delegation rule in `AGENTS.md` §2.4.
  - Aligned `luaO_chunkid` truncation (`43`/`52`/`MAXSRC=80` + `\n\r`) and Klei DST's `"Disallowed functionality in precompiled chunk"` rejection inside DST (overrideable via `STARVEJIT_DST_ALLOW_BYTECODE=1`; standalone `.luac` CLI unchanged), verified 3-way `MATCH` against untouched Klei DST via `tests/dst/test_oracle_tracer.py` (7/7).
- **Crash Reporter (`dst/reporter/log.cpp`, `tests/reporter/test_reporter.py`)**:
  - Fixed `STARVEJIT-6J` by suppressing `----ErrorTraceStart By LogUpLoad---` mod diagnostic blocks and resetting `prev_stamped_body` on unstamped log lines (30/30 Linux reporter tests passing).

## [1.2.4] - 2026-12-16

Critical Win64 Direct-Bridge stability fix (`STARVEJIT-63`), Win64 `MSVCR90.dll` `strtod()` literal parity (`STARVEJIT-62`, *Colorful Helper* `workshop-2845329337`), zero-overhead defensive guard against Klei's same-tick `Entity:Retire` double-free crash (`STARVEJIT-2R`), static CFG sleep-predicate devirtualization, diagnostic/reporter fixes (`STARVEJIT-66` / `STARVEJIT-X`), and a transparent C-level Real-DST Differential Oracle Tracer for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — fixes a Win64 `Transform:SetPosition` / `Physics:Teleport` re-entrancy crash (`STARVEJIT-63`), fixes MSVCR90/Prometheus-obfuscated mods (`STARVEJIT-62`), and prevents a vanilla Klei `Entity:Retire` double-free crash (`STARVEJIT-2R`) at zero runtime hot-path overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Win64 & Linux Engine Stability (`dst/sj_dst_opt_win64_server.c`, `dst/sj_dst_opt_linux.c`, `vm/src/lj_api.c`)**:
  - **Fix `STARVEJIT-63` (`sj_srv_setpos_safe` world-position guard):** Changed Win64 `sj_srv_setpos_safe` (guarding `Transform:SetPosition` and `Physics:Teleport` Direct-Bridge leaves on both Client and Server) to measure displacement against `mWorldPos` (`tr+0x50`) instead of `mLocalPos` (`tr+0x38`), matching Linux and Klei's `cTransformComponent::SetPosition` so post-`SetParent(nil)` calls never trigger `TrySleepEntity -> OnEntityWake/Sleep` Lua re-entrancy inside `IR_CALLXS`.
  - **VM Direct-Reentry Defense-in-Depth (`vm/src/lj_api.c`):** Armed `g->sj_ccall_need_flush = 1` and emitted a one-shot diagnostic warning on unexpected `was_direct == 1` Lua C-API re-entry in `sj_ccall_reenter_begin/end` instead of silently resuming traces.
  - **Prevent `STARVEJIT-2R` (Vanilla Klei `Entity:Retire` Same-Tick Double-Free):** Added zero-overhead `ent->mGUID != proxy->expected_guid` guards across Win64 and Linux `Entity:Retire` LunaThunk (`top >= base + 1`, popping `L->top = L->base` after the call) and Direct-Bridge paths, plus `mGUID == 0xffffffff` guards in `Opt 30` / `Opt 75B-2` `PostUpdateComponents`.
- **Win64 CRT & Vanilla `bit` Compatibility (`vm/src/lj_lex.c`, `dst/sj_dst_inject*.c`)**:
  - **Fix `STARVEJIT-62` (`MSVCR90.dll!strtod` parse-time parity):** On Win64 when `MSVCR90.dll` is loaded, parse-time non-hex decimal float literals `>= 16` chars in `vm/src/lj_lex.c` delegate to `MSVCR90.dll!strtod` (0% runtime hot-path overhead, zero effect on Linux or standalone `starvejit.exe`), matching Klei Win64 DST's exact tie-breaking (e.g. `1.3663645140947707e16 -> 13663645140947706.0`) and fixing Prometheus/MSVCR90-obfuscated mods including *Colorful Helper* (`workshop-2845329337`).
  - **Vanilla `bit` Library Parity:** Removed `{ LUA_BITLIBNAME, luaopen_bit }` from `sj_dst_openlibs()` on Linux and Win64 so `package.loaded["bit"]` / `require("bit")` no longer leaks LuaJIT's signed 32-bit `bit` while Klei's native unsigned `Luna<Bit>` remains in `_G.bit`.
- **Static CFG Verifier & Differential Oracle Tracer (`tools/verify_bin_cfg.py`, `dst/sj_dst_oracle_*`, `tools/oracle_{diff,run}.py`)**:
  - **Sleep-Predicate Vtable Devirtualization (`tools/verify_bin_cfg.py`):** Structurally discovers Klei's sleep-predicate vtables (`0x1405faaf0` / `0x140564400` / `0x57dda8`) and `UpdateEntityPosition` distance-pos offset (`+0x50`) across all 3 Build `765779` binaries with zero hardcoded RVAs, statically catching `STARVEJIT-63` with 0 false positives (`tests/dst/test_verify_bin_cfg.py`).
  - **Transparent C-Level Differential Oracle Tracer (`make dst-oracle`, `make dst-trace`, `make dst-oracle-win64`, `make dst-trace-win64`):** Added standalone obfuscator-invisible C passthrough tracing against real untouched Klei PUC-Rio Lua 5.1.4 alongside schema-identical StarveJIT tracing, `.luac` bytecode/constant-pool structural diffing (`tools/oracle_diff.py`), 3-way automated bisect (`tools/oracle_run.py`), crash-safe ring buffer, and callstack/locals forensics (`docs/oracle-tracing.md`; isolated dev targets with zero production binary impact).
- **Crash Reporter & Windows Diagnostic Tool (`dst/reporter/log.cpp`, `dst/starvejit-dst-win64-diagnose.bat`)**:
  - Suppressed Klei missing/invalid-token startup-refusal exits (`!!!! Your Server Will Not Start !!!!`, `STARVEJIT-66`) from false `UnexpectedExit` reporting.
  - Fixed `starvejit-dst-win64-diagnose.bat` (`STARVEJIT-X`) to prioritize DST Client installs (`322330`) over Dedicated-Server-only installs (`343050`) regardless of Steam `buildid`, and anchored the `Version:` regex so numeric mod versions do not overwrite `dst.build`.

## [1.2.3] - 2026-12-15

Klei VFS parity fix for `dofile()`, `loadfile()`, and `package` (`STARVEJIT-3D` / `STARVEJIT-3F`) unlocking full Steam Workshop UGC compatibility with *Island Adventures* (`3435352667` + `1467214795`) and all VFS-loading mods, plus stricter IR operand-type verifier hardening for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users (essential for *Island Adventures* and any Steam Workshop UGC mod that calls `dofile()`/`loadfile()` or relies on Klei's VFS `package.loaders`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **Klei VFS & Stdlib Sandbox Parity (`dst/sj_dst_bindings.{c,h}`, `dst/sj_dst_inject*.c`, `dst/sj_dst_win64_rvas.h`)**:
  - **VFS `dofile()` & `loadfile()` Routing (`STARVEJIT-3D` / `STARVEJIT-3F`):** Routed `_G.dofile` and `_G.loadfile` through Klei's native VFS `luaL_loadfile` (via zero-upvalue `what=="C"` wrappers in `starvejit_dst_install_vfs_file_funcs`) across Linux Server, Win64 Client, and Win64 Server so Steam UGC virtual paths (`../mods/workshop-<id>/...`), `.zip` archives, and `unsafedata/` resolve identically to Vanilla DST while compiling loaded chunks through StarveJIT's hooked `lua_load` (zero hot-path overhead).
  - **Native Klei `luaopen_package` & Preload Sync:** Restored Klei's native `luaopen_package` in `sj_dst_openlibs()` (fixing VFS `package.loaders[2]` lookup, `package.path`/`package.cpath`, and Klei's native DLL `package.loadlib` sandbox) and synchronized `package.preload -> _PRELOAD` via `starvejit_dst_sync_package_preload()` so internal StarveJIT modules (`starvejit.util`, `table.new`, `string.buffer`, etc.) remain available via `require()`.
  - **Win64 Stdlib RVA Consolidation & Verification:** Consolidated all 6 stdlib RVAs (`luaopen_io`, `luaopen_os`, `luaopen_package`, `db_errorfb`, `lua_geterror`, `lual_loadfile`) into `dst/sj_dst_win64_rvas.h` with attach-time prologue verification (`verify-rvas` `828/828`, `0` errors) and added Section 6 VFS regression tests in `tests/dst/test_dst_bindings.c`. Verified end-to-end with *Island Adventures* (`3435352667` v1.0.83 + `1467214795` v1.0.66) in true Steam UGC virtual VFS layout across Linux Dedicated Server, Win64 Dedicated Server, and Win64 graphical Client (worldgen, boat sailing, ocean/shore shaders, HUD, save/reload — `0` errors).
- **Zero-Release-Overhead Verifier Hardening (`vm/src/sj_ir_verify.h`, `vm/src/lj_record.c`, `vm/src/lj_ffrecord.c`)**:
  - Added exhaustive operand-type checks across all 33 `IRFL_*` fields on `IR_FLOAD`/`IR_FREF`, `GG_State` offset bounds on `IR_FLOAD(REF_NIL, ofs)`, `IR_UREFO`/`IR_UREFC`/`IR_HREF`/`IR_NEWREF`/`IR_HREFK` operand checks (`#ifdef SJ_VERIFIER` only), `getcurrf()` frame-slot assertions (`lj_assertJ` only), and negative recall unit tests (`tests/c_api/test_verifiers_c.c` Cases F–J; `103,933` fuzzed traces verified with `0` failures and `0` false positives).

## [1.2.2] - 2026-12-15

Critical Trace JIT `recff_metacall` stability fix (`STARVEJIT-4A` / `STARVEJIT-4B`), `DontStarveLuaJIT2` co-load protection, and Crash Reporter accuracy improvements for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — fixes rare Trace JIT crashes when tracing C/fast `__tostring`/`__pairs`/`__ipairs` metamethods (such as DST userdata entities during world loading) with zero performance overhead. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Trace Recorder Stability (`vm/src/lj_record.{h,c}`, `vm/src/lj_ffrecord.c`)**:
  - **In-place `recff_metacall_cp` tail-call frame collapse (`STARVEJIT-4A` & `STARVEJIT-4B`):** Split `lj_record_tailcall()` into `lj_record_tailcall()` (`preserve_c_frame=1` for `BC_CALLT`/`BC_CALLMT`) and `lj_record_ff_tailcall()` (`preserve_c_frame=0` for `recff_metacall_cp`), matching `vm_call_tail` in the interpreter and eliminating the phantom frame (`framedepth +1`, `baseslot +2`) previously pushed when tracing `tostring()`/`pairs()`/`ipairs()` on C/fast metamethods (e.g. DST userdata `__tostring` during `PopulateWorld`). Fixes both `canonicalize_slots` `0xffffffff` underflow crashes (`lj_record_stop`) and shifted `L->base`/`KBASE` side-exit crashes (`lj_BC_GGET`) with zero hot-path instructions added.
  - **Defensive Recorder Guards:** Fixed `LJ_FR2=1` off-by-one guards in `recff_c()` and `lj_ffrecord_mjitcall()`, added zero-cost release bounds guards before `baseslot` decrements in `lj_record_ret()` and `canonicalize_slots()`, and cleared stale `TREF_FRAME` slots above `J->maxslot` after `record_tailcall()` `memmove`. Added `tests/conformance/test_metacall_tailcall.lua`, `test_edge_cases.lua` Section 13, and `diff_fuzz.py` Generator 27.
- **Plugin Co-Load Protection (`dst/sj_dst_inject_win64.c`, `dst/sj_dst_plugins.c`)**:
  - Added cold-path-only detection for co-loaded `DontStarveLuaJIT2` (`Injector.dll` / `frida-gum.dll`), logging a single warning in `starvejit.log` and skipping StarveJIT's `plugin_main.lua` dispatch so native plugins (e.g. *Fast Loading*) are never double-executed on the same `lua_State`.
- **Crash Reporter Accuracy (`dst/reporter/`)**:
  - Fixed reversed `LUA ERROR stack traceback:` log parsing by requiring a matching timestamp before adopting the prior line and capturing unstamped post-header error lines (`STARVEJIT-48/49/4E/4F/4G/4J/4K`).
  - Excluded no-dump external `TerminateProcess(-1)` (`0xffffffff`) from `fatal NativeCrash` classification (`STARVEJIT-50/51`), eliminated `inCaseOfPanic` and *Insight* `Text:` duplicate LuaError splits (`STARVEJIT-4N/4P`, `STARVEJIT-4C/4D`), and surfaced `iphlpapi.dll` / `Injector.dll` / `frida-gum.dll` in `third_party_dlls`.

## [1.2.1] - 2026-12-15

Zero-regression VM throughput, GC pause-spike reduction, C-API/Direct-Bridge acceleration, and 5 new compile/runtime verifier upgrades for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — delivers faster late-game combat/megabase simulation, faster burst spawns, and up to `-42%` lower GC major/atomic frame spikes with zero regressions. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Execution, GC Pause & Trace Engine Optimizations (`vm/src/`, `dst/`)**:
  - **Incremental GC Trace-Tree Marking (`#5a`, `vm/src/lj_gc.c`):** Added incremental `GCStrmark` phase with bounded work hops (`64`) and safe evicted-trace white re-marking, cutting `GC:major` max spikes up to **`-42%`** (`12.26 -> 7.14 ms`) and `GC:atomic` max spikes **`-13% to -20%`** across heavy combat and megabase worlds.
  - **Tier-1 Method JIT & Trace Tiering Refinements (`#1b/#1c`, `#8`, `vm/src/lj_mjit.c`, `lj_trace.c`, `lj_record.c`):** Added surgical `trace_hotside` auto-demotion for thrashing `BC_JFUNCF` roots, guarded `BC_CALL` `cut_lim=1500` / `maxrec=1650` / `side_lim=320` with `>= 2 ms` cold-burst deferral (eliminating `TRACEOV` aborts), 256-slot Luna `MJIT_DCACHE`, inline `LOOP_T2`, zero-push `STUB_TAILCALL_REC`, `rax_slot` carry, and compact `e_branch8` inline `TGETS`/`TSETS` ICs with `has_loop`-gated `cold_buf` outlining.
  - **Trace IR & OOP Fast-Path Slimming (`#3`, `#4`, `vm/src/lj_record.c`, `lj_opt_mem.c`, `lj_ircall.h`):** Enabled `CCI_NOFPRCLOBBER` under `LJ_HASFFI=1`, tightened `IR_CALLXS` alias precision (`SJ_CALLXS_SENTINEL` / `sj_callxs_xmem_lim`), added fused boolean `TEST` lowering, and slimmed OOP instance/metatable IR guards (`U8` `FBSLOT`, constant-MT elision, per-key `IRFL_STR_HASHALG` guard).
  - **Closure Sinking, C-API & `FindEntities` Direct-Bridge (`#7c`, `#9`, `vm/src/lj_opt_sink.c`, `lj_api.c`, `lj_tab.c`, `dst/sj_dst_opt_*.c`):** Added 0-byte closure/upvalue allocation sinking, faster `lua_rawseti`/`lua_rawgeti` & `clearapart` `memset`, and table-returning (`SJ_DRET_TAB`) Direct-Bridge bindings for `Sim:FindEntities` and `Sim:FindEntities_Registered` on both Linux (`270` bindings) and Win64 (`252` bindings).
- **Strengthened Automated Verification Suite (`vm/src/sj_*_verify.h`, `tests/`, `Makefile`, `.github/`)**:
  - Added 5 zero-release-overhead verifiers (`nm=0` & `strings=0` verified on all release & PGO artifacts): `#ifdef SJ_VERIFIER` GC invariant checker (`sj_gc_verify.h`), IR SSA/alias/guard verifier (`sj_ir_verify.h`), bytecode/prototype verifier (`sj_bc_verify.h`) + 18-case malformed bytecode negative suite, expanded differential fuzzer + 3-way FFI oracle (`tests/fuzz/diff_fuzz.py`), and ASan+UBSan+LSan sanitizer gate (`make verify-san`).

## [1.2.0] - 2026-12-15

`DontStarveLuaJIT2` 3.6.x plugin ecosystem compatibility (Layer 1 + Layer 2), DST Lua 5.1 long-jump parity for giant mods (`STARVEJIT-3Z`), and Verifier #3 strict hardening for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all users — unlocks drop-in compatibility with popular `DontStarveLuaJIT2` plugins and fixes giant content mods such as *Tropical Experience* (`workshop-1505270912`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **`DontStarveLuaJIT2` 3.6.x Plugin Compatibility — Layer 1 + Layer 2 (`dst/sj_dst_plugins.{c,h}`, `dst/sj_dst_inject*.c`, `vm/src/`)**:
  - **Isolated Private-Registry Runtime Surface (Layer 1):** Exposes `ffi`, `bit`, `jit`, `table.new`, `table.clear`, and `string.buffer` strictly inside the private plugin registry with **zero `_G` / `package.loaded` / `package.preload` leakage** into ordinary DST or mod Lua scripts (preserving strict Lua 5.1 stealth parity).
  - **Plugin Host (Layer 2):** Loads Workshop `plugin.json` / `plugin_main.lua` plugins with `ctx`, `io2`, and `DS_LUAJIT_get_workshop_dir` support; enabled by default on Client and disabled by default on Dedicated Servers (configurable via `STARVEJIT_DST_PLUGINS=0|1`).
  - **Runtime Safety & Compatibility:** Added `WorldGen` thread guard (0-dispatch on worldgen states) and Tier-1 MJIT `LJ_TCDATA` equality & GC root safety — unlocking ~98% of the `DontStarveLuaJIT2` plugin ecosystem including *快速加载* (`3833494568`), *中文输入法兼容* (`3809326873`), *DST动画补帧* (`3844633071`), and *FmodLimit* (`3850992122`), while gracefully skipping incompatible plugins (*无卡顿加载* `3809121160`).
- **DST Lua 5.1 Long-Jump Parity (`STARVEJIT-3Z`, `vm/src/lj_parse.c`, `vm/src/sj_luac51.c`)**:
  - Implemented exact overflow-triggered Jump-Island relaxation in both the source parser (`lj_parse.c`) and the `\x1bLuaQ` bytecode transpiler (`sj_luac51.c`) with **zero overhead on normal functions**, resolving `control structure too long` / jump-offset overflow failures in giant mods such as *Tropical Experience* (`workshop-1505270912`).
- **Verifier #3 Strict Hardening (`vm/src/lj_ircall.h`, `tools/verify_bin_cfg.py`)**:
  - Cleared `CCI_NOFPRCLOBBER` on `lj_vm_errno` under `#ifdef STARVEJIT` (Win64 calls external `msvcrt.dll!_errno`, which is not guaranteed XMM-pure) and upgraded `tools/verify_bin_cfg.py` to parse `CCI_NOFPRCLOBBER` entries directly from `vm/src/lj_ircall.h` (`--require-dst --strict` 100% clean across all 5 binaries).

## [1.1.8] - 2026-12-14

PUC-Rio Lua 5.1 `load(reader)` parity & unwind-safe streaming `.luac` loader fix, plus dedicated-server crash-reporter deduplication for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Recommended for all `v1.1.7` users (essential if using encrypted mods with chunked `load()` decryption such as *Xuaner* `workshop-3014076942`). Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM DST Lua 5.1 Parity & Streaming Bytecode Hardening (`vm/src/`)**:
  - **`load(reader)` PUC-Rio Lua 5.1 call-count parity (`STARVEJIT-3J`):** Matched PUC-Rio Lua 5.1's `f_parser()` (`luaZ_lookahead` + `luaX_setinput`) behavior in `vm/src/lj_lex.c` (`lj_lex_setup`) so empty-stream `load(reader)` calls invoke the reader twice in text mode without re-checking `\x1b`/BOM/`#!` (fixing `workshop-3014076942` *Xuaner* v6.2.5 hanging 150s -> 5.8 GiB OOM; now loads cleanly in `~0.055s` with zero hot-path overhead).
  - **Demand-driven & unwind-safe `\x1bLuaQ` streaming loader (`vm/src/sj_luac51.c`, `lj_lex.h`, `lj_load.c`):** Switched `sj_luac51_read` to demand-driven `l51_ensure()` matching PUC-Rio `luaU_undump` reader call counts (supporting split `\x1bLuaQ` headers and infinite bytecode readers), reused `&ls->sb` with `LexState` `sj_l51_root`/`sj_l51_tr` cleanup in `lj_lex_cleanup`, heap-allocated `TrCtx` with embedded `dbg_sb`, and linked child `L51Proto` slots immediately on allocation — eliminating native heap leaks if a streaming reader throws mid-bytecode.
  - **`debug.sethook` `LUA_MASKCALL` hotcall/JIT suppression parity (`vm/src/lj_dispatch.c`, `vm/src/lj_trace.c`):** Routed `BC_FUNCF`/`BC_FUNCV` (and `BC_JFUNCF`/`BC_JFUNCV`) to non-hotcounting `BC_IFUNCF`/`BC_IFUNCV` inside `lj_dispatch_call` whenever `(g->hookmask & HOOK_EVENTMASK) != 0` and folded `HOOK_EVENTMASK` into `lj_trace_hot`/`trace_hotside`/`lj_trace_stitch` (zero hot-path overhead), preventing Trace JIT from compiling mid-call-hook and swallowing `"c"` hook events (fixing intermittent `cx:d` load failures in encrypted mods such as `workshop-3783735406` *Info Card*).
  - Added `tests/conformance/test_encrypted_mod_quirks.lua` Section 12 (`test_load_reader_lua51_parity_3j`) and Section 13 (`test_call_hook_hotcall_suppression_cxd`) covering `load(reader)` parity, split headers, mid-stream throws, bounded-RSS, and call-hook hotcall suppression.
- **Crash Reporter Accuracy (`dst/reporter/`)**:
  - **Dedicated-server post-`LuaError` `exit(6)` deduplication (`STARVEJIT-3H`):** Suppressed duplicate `UnexpectedExit: 0x00000006` reports on dedicated servers in `dst/reporter/monitor.cpp` when a `LuaError` was already reported in the same session (Klei's intentional 2s `DisplayError()` shutdown timer), while continuing to report standalone server `exit(6)` and all client `exit(6)` events.

## [1.1.7] - 2026-12-14

VM SJPIC & side-trace argument-preservation fixes, Win64/Linux Direct-Bridge ABI & Lua re-entry hardening, and permanent adoption of 4 automated VM/binary verifiers for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.6` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Stability & Codegen Fixes (`vm/src/`)**:
  - **SJPIC side-trace `sj_pic_reg` clobber (`STARVEJIT-3B`):** Excluded `parent->snap[E].sj_pic_reg` from `pallow` in `asm_head_side` so pre-vmstate `asm_stack_check` never overwrites the parent PIC dispatch register before exiting to `exitstub(E)` (fixing `0xC0000005` crashes in `sj_pic_closure_capped` when wide polymorphic children run on fresh stacks), gated `asm_stack_check`/`asm_calldepth_check` PIC disqualification properly, added `!irref_isk(lref)` on `pk == 1`, preserved active PIC hubs on stack-check exits (`sj_pic_has_key`), and added cold-path pointer/tag validation in `lj_trace_exit` (zero hot-path overhead).
  - **`BC_FUNCC`/`BC_FUNCF` side-trace unloaded-slot fix (`STARVEJIT-3C`):** Materialized unloaded `J->base[0..maxslot-1]` slots via `lj_record_sload` (`getslot`) in `lj_ffrecord_func`, `lj_ffrecord_mjitcall`, and `rec_func_vararg`, and added `arg != 0` assertions/runtime guards in `lj_ffrecord_post_ccall` and `sj_record_direct_ccall` so omitted unmodified `IR_SLOAD` arguments on side traces never silently degrade to `nil` (fixing mod errors such as `dychealthbar` `bad argument #1 to '?' (Transform expected, got nil)`).
- **Win64 & Linux Engine Direct-Bridge Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed Win64 Client & Server `AnimState:SetHaunted` (`sj_srv_dir_anim_set_haunted`) calling convention from `void (*)(void *, uint8_t)` to `void (*)(void *, float)` passing `1.0f`/`0.0f` in `xmm1` (matching Build `765779` `ucomiss`/`movss`).
  - Guarded `Transform:SetRotation` and `Transform:SetNoFaced`/`SetTwoFaced`/`SetFourFaced`/`SetSixFaced`/`SetEightFaced` on Win64 & Linux against `mPlatformChildren` and active `cPhysicsWaker` Lua re-entry paths (with fast zero-call no-op when facing mode is unchanged).
  - Guarded Linux `Entity:FlushLocalDirtyNetVars` (`sj_dir_ent_flush_local_dirty_nv_r30`) so clean entities return in O(1) while dirty local netvars (`ent[0x1b3] != 0`) cleanly fall back to Lua for `cSimulation::PushEntityEvent`.
- **Permanent Automated Verification & CI Guardrails**:
  - Adopted all 4 zero-production-overhead verifiers into the repository and GitHub Actions CI: `#ifdef SJ_VERIFIER` post-assembly x86-64 MCode verifier (`vm/src/sj_mcode_verify.h`) & 4-region `>2 GiB` High-VA / `0xCC` poison / contract assertions (`make verify-vm`), Build `765779` binary ABI / `NOFPRCLOBBER` XMM purity / transitive `lua_pcall` CFG verifier (`tools/verify_bin_cfg.py`, `make verify-bin-cfg`), and 22-generator differential Lua 5.1 fuzzer (`tests/fuzz/diff_fuzz.py`, `make fuzz-diff`).

## [1.1.6] - 2026-12-14

Win64/Linux Direct-Bridge re-entry safety, `Follower:StopFollowing` ABI fix, encrypted-mod tail-call depth parity, and crash-reporter accuracy release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.5` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM Stability & Encrypted Mod Parity (`vm/src/`)**:
  - Added VM Direct-Bridge re-entry defense-in-depth (`sj_ccall_depth` in `sj_ccall_reenter_begin`/`end`, `luaSJ_in_jit` C API, deferred `lj_trace_flushall` on `vm_exit_interp` with `SAVE_PC` + safe `L->top` preservation for active `TRACE` vmevent listeners, and GC/stack/snapshot latent guards), preventing trace-stack corruption if an engine callback re-enters Lua.
  - Added Lua 5.1 `LUAI_MAXCALLS` tail-call depth parity across the interpreter (`BC_CALLT_Z` / `vm_callt_depth`), trace recorder (`lj_record_tailcall`), and Linux Method JIT (`lj_mjit.c`), fixing deeply tail-recursive encrypted mods such as `workshop-3783735406` (*信息卡片* `cx:s0101`).
- **Win64 & Linux Engine Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed `Follower:StopFollowing` (`sj_srv_dir_fol_stop`) Win64 7-argument `cFollowerComponent::FollowSymbol` ABI mismatch (plus 16-byte prologue verification), eliminating `0xC0000005` crashes in `cFollowerComponent::SetOffset`.
  - Guarded Win64 and Linux Direct-Bridge fast paths for `Entity:Retire` (`cPhysicsWaker`), `Transform:SetPosition` / `Physics:Teleport` (platform children / 1-level subtree), `Entity:SetParent` (`mPlatform`, `mPlatformChildren`, `mRetired`, same-tick spawn), and `cPhysicsComponent::UpdateActiveState` (`!luaSJ_in_jit`) so Lua callbacks never re-enter while a JIT trace is active on the C stack.
  - Added a `LUAI_MAXCCALLS=200` TLS C-call recursion guard to Win64 `sj_dst_lua_pcall`/`sj_dst_lua_xpcall` while preserving Klei `debug.traceback` / `_TRACEBACK` output.
- **Crash Reporter (`dst/sj_reporter_win64.h`, `dst/reporter/`)**:
  - Resolved Klei's `APP:Klei/` `-persistent_storage_root` prefix to `<Documents>\Klei\` on Win64 so `client_log.txt`/`server_log.txt` attach reliably.
  - Switched third-party DLL detection to loaded-module inspection (`CreateToolhelp32Snapshot` / `EnumProcessModulesEx`), eliminating false `dinput8.dll` tags on dedicated servers that never load it.
  - Added `~ShardLuaProxy()` / `~NetworkLuaProxy()` teardown lookback suppression for clean shard shutdowns and extended `[CRSM]` summary deduplication to vanilla `scripts/` error headers.

## [1.1.5] - 2026-12-14

Win64 JIT codegen hotfix, engine `SJShape` parity, and crash-reporter grouping release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Strongly recommended for all `v1.1.4` users. Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite in place; no need to uninstall first.
- **VM & Win64 `>2 GiB` JIT Codegen Fixes (`vm/src/`)**:
  - Fixed Win64 `asm_fuseloadk64` (`vm/src/lj_asm_x86.h`) using `as->mctop` instead of `as->mctoporig` (matching `emit_loadk64`), resolving all 12/12 `v1.1.4` high-VA JIT crashes and silent 64-bit constant-pool corruption (including encrypted mod decryption errors such as *Harvest Mysterious Realm* `poly_block` nil arithmetic).
  - Fixed Win64 `>2 GiB` traced `table.remove` register clobber (`vm_tab_remove_shift_fast` / `asm_tab_remove_shift_stub`) by passing `len` in `r8d` instead of `eax`, keeping the fast shift stub active across `>2 GiB` MCode slabs with zero stack traffic.
  - Hardened `asm_href` (`lj_vm_href_str_nil_{fast,probe}`, `lj_vm_href_str_shape_fast`) `jmprel_ok` boundary checks against `as->mcp - 64` / `-32`, updated `luaSJ_find_trace_by_pc` and `sj_prof_mcode` to span `T->sj_mcode_alloc_sz` (covering per-trace cold stubs), preserved `SJ_DCALL_NO_TAB_MUT` in `starvejit_register_direct_cfunc`, and saved `PC` before `sj_tailcall_record` in `BC_CALLT_Z`.
- **Win64 & Linux Engine `SJShape` Parity — Zero Performance Compromise (`dst/`)**:
  - Added O(1) `SJShape` lookup/iteration support across `sj_srv_lj_tab_getstr_fast` / `sj_lj_tab_getstr_fast`, `sj_lj_tab_is_empty_fast`, Opt 64A read-only `OnPhysicsWake` proofs, `Pathfinder:IsClear` options parsing, `Entity:HasAnyTag`/`HasAllTags`, and Linux `EntitySleep`/`EntityWake` component scans so callbacks and flags on shaped tables are never missed.
- **Crash Reporter (`dst/sj_win_crash.h`, `dst/reporter/`)**:
  - Switched dynamic JIT crash fingerprints (`jit_trace_mcode`, `jit_mjit`, `jit_estub`) from volatile `+0x<slab_offset>` to stable `<region>:<crash_trace_loc>` grouping (preserving exact `crash_code_range` in context) and added `tags["crash.trace"]`.
  - Added `>8 MiB` (>64 slabs) MCode range-table overflow fallback so `g_sj_trace_lookup` still classifies `jit_trace_mcode`, records the slab range, and triggers the out-of-process JIT minidump handshake.

## [1.1.4] - 2026-12-14

Stability, Lua 5.1 mod compatibility, crash-reporter accuracy, and installer/CI guardrail release for **Don't Starve Together Build `765779` (64-bit)**.

- **Upgrade note**: Quit DST and run the updated `install_windows.bat` (or `bash install_proton.sh` / `bash install_linux.sh --server`) to overwrite an existing installation; no need to uninstall first.
- **VM & Lua 5.1 Mod Compatibility (`vm/src/`)**:
  - Restored Lua 5.1 string literal escape parity (`\c` evaluates to literal `c` under `!LJ_52`), fixing Workshop mods such as *Status Announcements* (`workshop-343753877`) and *Too Many Items* that contain non-Lua-5.2 escape sequences.
  - Hardened encrypted/obfuscated mod tail-call and call-frame handling (`LUAI_MAXCALLS` / `sj_tc`) and added lock-free `luaSJ_find_trace_by_pc` for crash telemetry.
  - Fixed Win64 SEH exception unwinding (`lj_err_unwind_win`) so hardware exceptions (`0xC0000005`, `0xC0000409`, etc.) immediately return `ExceptionContinueSearch` without touching Lua frame state.
- **Win64 Engine Fixes — Zero Performance Compromise (`dst/`)**:
  - Fixed Win64 Client `NetPace` (Opt 3) so `CONSTRUCT..SERIALIZE` always execute atomically within one frame while keeping `PhysDefer` frame-budgeted, eliminating `container_classified.lua:10` (`assert(inst._slottasks == nil)`) during large container bursts.
  - Fixed `Follower:SetOffset` Win64 ABI (`const float[3]` pointer in `RDX`) and ported full Opt 64A / Opt 64A-Fix (`UpdateActiveState` detour + zero-Lua-API read-only `OnPhysicsWake` proof + `!isfinite` `Teleport` guard) so all 5 Physics Direct-Bridge methods stay on `IR_CALLXS`.
- **Crash Reporter & `diagnose_windows.bat` (`dst/reporter/`, `dst/sj_*.h`)**:
  - Added `-ownerdir` / `-clouddir` shard log resolution on Win64 & Linux, clean `"Parent process is dead, exiting"` shutdown handling, active-session `log_attached` tagging, and log-growth `GameHang` suppression with heavy-load headroom.
  - Added Win64 JIT crash telemetry (`fault_addr`, GPRs, RIP mcode, trace location, out-of-process JIT minidump handshake), third-party proxy DLL tagging, assertion-site titles, non-hex Win64 fingerprints, post-`lua_close` exit-1 suppression, and `[CRSM]` / `ModSafeStartup` Lua-error deduplication.
  - Upgraded `diagnose_windows.bat` with locale-independent Event `1000`/`1001` (`P3:`) parsing, stale WER filtering, `%TEMP%\starvejit_install.log` attachment, Workshop `3853257361` AV-survival checks, and multi-library highest `buildid` selection.
- **Installers, Build & CI Guardrails (`tools/`, `Makefile`, `dst/Makefile`, `.github/`)**:
  - Hardened `tools/install.sh` (clean Proton uninstall even when `dbghelp.dll` is missing/replaced, `#time=`-only Wine `user.reg` cleanup, repo-layout `bin/install_linux.sh --server`, `--server-dir` conflict handling), `tools/install.ps1` (fail-closed exact-token `SHA256SUMS.txt`, highest `buildid` ranking, `libssp-0.dll`/`libgomp-1.dll` rejection, `%TEMP%\starvejit_install.log`), and Windows `.bat` installers (full `:basic` rollback, trailing-backslash `:normalize`, highest `buildid` scan, install log).
  - Added dynamic version reading in `tools/package_release.sh`, `-MMD -MP` header auto-dependencies in `dst/Makefile`, automatic `check_windows_imports` in `make dst-win64`, `tools/check_repo_invariants.py`, new `Makefile` targets (`verify-rvas`, `test-reporter`, `test-invariants`, `test-dst-opt`), and native `windows-latest` CI jobs.

## [1.1.3] - 2026-12-13

Windows startup and compatibility fixes for **Don't Starve Together Build `765779` (64-bit)**.

- Quit DST and run the new installer again to update an existing installation. Steam updates the Workshop files separately from the installed engine.
- Link the Windows runtime dependencies statically. A missing `libwinpthread-1.dll` could stop v1.1.2 before the game window opened. Check imports in CI and when packaging releases.
- Fix the Win64 client spatial query target and verify the visitor call to distinguish functions with identical prologues. Check client and server function pairs, hook signatures and Lua methods against the current engine profiles.
- Improve setup on custom Steam libraries and paths containing Chinese characters or punctuation. Preserve existing third-party DLLs and backups during upgrades and repeated uninstalls.
- Bundle `diagnose_windows.bat` with the Windows installer and offer it separately. Use `--no-upload` for local-only diagnostics.
- Include the updated Win64 client and server optimizations and crash reporter. Crash reporting defaults to on. Read [what is collected and how to opt out](docs/windows-crash-reporting.md) before starting the game. Set `STARVEJIT_REPORTS=0` to disable automatic reports.

## [1.1.2] - 2026-12-13

Workshop companion update for **Don't Starve Together Build `765779` (64-bit)**.

- Show the loaded engine version next to the main menu build number. Click the text to see details.
- Offer setup on supported builds when the runtime is inactive. Choosing “Don't show again” keeps the manual link available across restarts.
- Compare numeric version components so an older Workshop download never offers an engine downgrade. Keep the download address visible after requesting the browser.
- Existing v1.1.x engines can keep running. The native version strings and packages are aligned with the companion.

## [1.1.1] - 2026-12-12

Patch release for **Don't Starve Together Build `765779` (64-bit)**.

- Fixed a Linux dedicated server replication issue that could leave the client with a washed-out screen or missing inventory after changing characters in a crowded world. Update the dedicated server to get the fix.
- Removed the 256-entity and 1.8 ms cutoffs that could separate a player from dependent entities across replication updates. Bulk merging stays enabled. The server now ignores `STARVEJIT_DST_SERVER_REPLICA_BUDGET`. Large bursts may take longer in a single update.
- Added a character swap regression test and checks for invalid parent warnings and missing player or inventory links in the gameplay suite.
- Fixed profiler CLI verification in Linux PGO builds from a clean checkout.

## [1.1.0] - 2026-12-12

Engine stability, performance, and installer update targeting **Don't Starve Together Build `765779` (64-bit)**.

### Engine & Runtime Improvements
- **DST Callback & Entity Rebinding Soundness (`dst/`)**:
  - Removed native replacements for game Lua methods so mod hooks and callbacks are always preserved.
  - Resolve current entity and component bindings before native mutations, and dispatch queued removals cleanly once per entry.
  - Added fast GUID lookup helper (`dst/sj_dst_guid.h`), Win64 gather & RM3 `PostSerialize` NetVar re-arm fixes (`ed8aaa3`), and `SJ_STR_IN_OOP_INST` Trace JIT soundness fix (`b7d8f30`).
- **VM, JIT & Profiler Updates (`vm/`, `tools/sjprof.py`)**:
  - Updated MJIT budget/re-arm handling, GC & table reserved-growth tuning, `debug` frame PC handling, and expanded profiler / machine-code inspection tooling.
  - Expanded regression coverage (`make test`, `make diff-test`, `make test-upstream` 731/731, `make test-win64` under Wine).

### Windows Installer & Workshop UX Fixes
- **Reliable Custom Steam Library Detection (`install_windows.bat`, `uninstall_windows.bat`, `tools/install.ps1`)**:
  - Fixed `cmd.exe` quoting/pipe failures in the batch installers by moving the PowerShell detector cleanly to an embedded UTF-8 block with CRLF line endings.
  - Added direct `Steam App 322330` / `343050` Uninstall registry detection, running `steam.exe` path discovery, forced UTF-8 `libraryfolders.vdf` + `appmanifest_*.acf` parsing (fixes Chinese custom library paths on PowerShell 5.1), all-drive scan, 32-bit DST diagnostic warning, and interactive folder picker / drag-and-drop fallback.
  - Enabled TLS 1.2 and `-UseBasicParsing` in `tools/install.ps1` for fresh Windows 10 PowerShell 5.1 environments.
- **Documentation & Localization Parity**:
  - Explicitly named `StarveJIT-*-win64-dst.zip` and documented manual `dbghelp.dll` copy fallback across Workshop descriptions, `modinfo.lua`, `modmain.lua`, and READMEs.
  - Added Traditional Chinese (`zht`) and Korean (`ko`) translations to the in-game status badge and popup in `workshop/modmain.lua`.
  - Generated archive-accurate `README.txt` per GitHub Release bundle in `tools/package_release.sh`.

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
