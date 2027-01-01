# StarveJIT Environment Variables Reference

This document catalogs the supported runtime, VM, engine, crash-reporter, diagnostic, and build/test environment variables in StarveJIT.

Boolean toggles generally treat `"0"` (or case-insensitive `0`/`false`/`off`/`no` for `STARVEJIT_REPORTS` and `STARVEJIT_AUTO_UPDATE`) as disabled and `"1"` as enabled.

---

## 1. Core Injector, Recovery & Safety Toggles (Windows & Linux)

| Variable | Default | Scope | Description |
|---|---|---|---|
| `STARVEJIT_DST_DISABLE` | unset (`0`) | Injectors | Set to `1` to completely bypass StarveJIT injection and run Vanilla DST without uninstalling. |
| `STARVEJIT_DST_JIT` | `1` (ON) | Injectors | Set to `0` to run StarveJIT in interpreter-only mode (disables Trace JIT and MJIT). |
| `STARVEJIT_AUTO_UPDATE` | `1` (ON) | Launchers, injectors & updater | Allows signed native engine updates from Steam Workshop (`3853257361`) and GitHub Releases. Set `0`, `false`, `off` or `no` to disable automatic checks and staging. The per-install `updates.disabled` marker also disables them. |
| `STARVEJIT_REPORTS` | `1` (ON) | Injectors & Reporter | Controls automatic Sentry crash reporting (`0`/`false`/`off`/`no` disables; `1`/`true`/`on`/`yes` forces on). Overrides per-user `reporting.disabled` marker. **Always set `STARVEJIT_REPORTS=0` during local dev/live testing.** |
| `STARVEJIT_DST_ENGINE_OPT` | `1` (ON) | Injectors & Engine Opts | Master switch for all native C++ DST engine hooks (`0` disables all C++ engine opts while keeping the StarveJIT Lua VM active). |
| `STARVEJIT_DST_DIRECT_BRIDGE` | `1` (ON) | Injectors & Engine Opts | Set to `0` to disable Direct-to-Native C++ JIT leaf intrinsics (271 Linux / 251 Win64). |
| `STARVEJIT_DST_PLUGINS` | Client: `1`, Server: `0` | Injectors | Controls the `DontStarveLuaJIT2`-compatible Lua plugin host (`plugin.json` / `plugin_main.lua` with isolated `ffi`/`jit`/`io2` surface). Set to `0` to disable on Client; set to `1` to opt in on Dedicated Server. |
| `STARVEJIT_DST_OWN_ALLOC` | `1` (ON) | Injectors | Use StarveJIT's allocator instead of DST's allocator (`0` reverts to Klei's allocator). |
| `STARVEJIT_DST_AUTO_GC` | `0` (OFF) | Injectors | By default DST drives GC explicitly via Klei's `lua_gc(L, 8, flag)` extension; set `1` to keep automatic GC enabled. |
| `STARVEJIT_DST_ALLOW_BYTECODE` | `0` (OFF) | Injectors | By default DST injection rejects precompiled (`\x1b`) bytecode chunks identically to Vanilla DST (`"<name>: Disallowed functionality in precompiled chunk"`); set `1` to allow loading precompiled Lua 5.1 bytecode inside DST. |
| `STARVEJIT_DST_DEBUG` | `0` (OFF) | Injectors | Set to `1` for verbose panic/pcall and hook diagnostics in the StarveJIT log. |
| `STARVEJIT_DST_LOG` | platform default | Injectors, Reporter, Diagnose | Override log file path (default on Win64: `<bin64>\starvejit_dst.log` or `%TEMP%`; on Linux: stderr / temp log). |
| `STARVEJIT_NO_MALLOPT` | `0` (OFF) | Linux Injector | Set to `1` to skip glibc `mallopt()` arena/trim tuning on Linux dedicated servers. |

### Automatic engine updates and recovery

`STARVEJIT_AUTO_UPDATE` and `STARVEJIT_REPORTS` are independent. With `STARVEJIT_REPORTS=0` the updater can still run and contact GitHub. With `STARVEJIT_AUTO_UPDATE=0` crash reporting keeps its own setting. Set both to `0` to disable both features.

For a persistent opt-out, create an empty `<DST>/bin64/StarveJIT/updates.disabled` on Windows or Proton. On a Linux dedicated server, use `StarveJIT/updates.disabled` beside `starvejit-dst-launch` in the server tools directory. The marker takes precedence even with `STARVEJIT_AUTO_UPDATE=1`. Reinstalling keeps it. Remove it and clear any disabling environment setting to resume updates. Disabling checks leaves previously staged engines on disk. Windows and Proton can still select a compatible staged engine at startup. Use `STARVEJIT_DST_DISABLE=1` to bypass injection entirely.

The updater checks the manifest signature and payload hashes before staging an engine. Only after it commits the update to the installation directory does it write a single `ready_version=X.Y.Z` line to `StarveJIT/updater_status.txt`. When StarveJIT is active on Windows or Proton, the Workshop companion queries that file directly through the read-only C getter `starvejit.updater_ready_version()`. On an unported DST build where StarveJIT fell back to Vanilla Lua (`_G.starvejit == nil`), the background updater also writes `starvejit_updater_status.txt` under Klei's VFS `PersistUserStorage` (`Documents/Klei/<conf_dir>/[<userid>/]client_save/unsafedata/`, never `<DST>/data/unsafedata/`) so the companion mod can display a restart notice once a compatible engine has been staged. It ignores missing, malformed or oversized records and versions at or below the active engine.

Restart DST to pick up a compatible staged engine. Linux servers should restart through `starvejit-dst-launch` so a local update can be applied before the server loads.

If no engine matches the installed DST build, the game runs Vanilla without StarveJIT hooks. Enabled update checks can still look for a compatible release. A status file alone cannot activate an engine or override the build check.

---

## 2. VM, JIT, Method JIT, GC & Memory Toggles (`vm/src/`)

| Variable | Default | Scope | Description |
|---|---|---|---|
| `STARVEJIT_MJIT` | `1` (ON, Linux x64 only) | `lj_mjit.c` | Set to `0` to disable Tier-1 Baseline Method JIT (falls back to interpreter + Tier-2 Trace JIT). |
| `STARVEJIT_MJIT_HOTFUNC` | `4` | `lj_mjit.c` | Call-count threshold before compiling a function with Tier-1 MJIT. |
| `STARVEJIT_MJIT_T2_HOTFUNC` | `48` | `lj_mjit.c` | Promotion countdown from Tier-1 MJIT to Tier-2 Trace JIT for hot fixed-arg functions (`0` disables promotion). |
| `STARVEJIT_MJIT_MAX_MB` | `128` (max `4096`) | `lj_mjit.c` | Maximum MJIT machine-code pool size in MiB. |
| `STARVEJIT_MJIT_STATS` | `0` | `lj_mjit.c` | Set to `1` to print Tier-1 MJIT compile statistics on VM shutdown. |
| `STARVEJIT_JIT_FRAME_BUDGET_US` | `0` (disabled) | `lj_trace.c` / `lj_mjit.c` | Per-frame combined trace + method compilation budget in microseconds (opt-in). |
| `STARVEJIT_GC_DEFER_FRAME_US` | `10000` (10 ms) | `lj_state.c` | Heavy-frame GC deferral threshold in microseconds (capped at a 12-frame streak). |
| `STARVEJIT_SLAB_RESERVE_MB` | `32` (max `128`) | `lj_gc.c` | Boot-time GC slab superblock reserve size in MiB (`0` disables pre-reserve). |
| `STARVEJIT_TNEW_PRESIZE` | `0` (OFF in DST) | `lj_state.c` | Adaptive table capacity pre-sizing. **Kept OFF by default in DST** for strict PR-6 `pairs()`/`next()` order parity. |
| `STARVEJIT_TNEW_TEMPLATE` | `1` (when presize ON) | `lj_state.c` | Kill switch (`0`) for `SJProtoTpl` table-template cloning when `STARVEJIT_TNEW_PRESIZE=1`. |
| `STARVEJIT_SHAPE` / `STARVEJIT_NO_SHAPE` | `SHAPE=0` (opt-in) | `lj_state.c` | Experimental hidden-class (`SJShape`) table optimization. Opt-in via `STARVEJIT_SHAPE=1`; force off via `STARVEJIT_NO_SHAPE=1`. |
| `STARVEJIT_EAGER_THP` | `0` (OFF) | `sj_page_policy.h` | Set to `1` to enable eager 2 MiB transparent huge page pools on managed Linux hosts. |
| `STARVEJIT_MCODE_LOG` | unset | `sj_profiler.c` | Output path for binary emitted-code captures (only active when VM is built with `-DSTARVEJIT_MCODE_DIAGNOSTICS=1`; decoded by `tools/sjcode.py`). |

---

## 3. DST Engine Optimization Toggles (`dst/`)

### Win64 Client-Exclusive (`dst/opt/sj_dst_opt_win64.c`)

| Variable | Default | Description |
|---|---|---|
| `STARVEJIT_DST_CLIENT_FPS` | unset (`60` or mod config) | Target client render/camera FPS (`60` / `default`, `auto` / `vsync` / `-1`, explicit `30..1000` such as `120`/`144`/`240`, or `uncapped` / `0` with a 1,000 FPS ceiling). When set in env, overrides Workshop mod configuration. Automatically scales `NetPace` and per-frame Lua GC slices above 60 FPS while keeping 30 Hz world simulation untouched. |
| `STARVEJIT_DST_OPT_FPS_UNLOCK` | `1` (ON) | Set to `0` to disable Opt 9 (`libEGL.dll` `eglSwapBuffers` / `eglSwapInterval` IAT hook and `[cGame+0x1d0]` pacing). |
| `STARVEJIT_DST_ANIM_TWEEN` | unset (`auto` or mod config) | `auto` / `2` blends when the effective pacing budget exceeds 60 FPS. `on` / `1` forces blending and `off` / `0` disables it. The renderer follows local and replicated animation pauses, playback speed and `AnimateWhilePaused`. It yields to the `dst_animation_tween` plugin or Workshop item `3844633071`. |
| `STARVEJIT_DST_CLIENT_NET_BUDGET_MS` | `5.0` | Per-frame millisecond budget for Client Opt 3 (`NetPace` packet-boundary pacing & `PhysDefer` 16-body Bullet wake slices). Auto-scales by `60 / effective_fps` (floor `1.5 ms`) at >60 FPS unless explicitly set in env. Set to `0` to disable Opt 3 pacing. Note: `CONSTRUCT..SERIALIZE` within a single packet always completes atomically regardless of budget. |
| `STARVEJIT_DST_OPT_BLOOM_CULL` | `1` (ON) | Set to `0` to disable Opt 7 bit-identical bloom occluder culling. |
| `STARVEJIT_DST_OPT_UNIFORM_CACHE` | `1` (ON) | Set to `0` to disable Opt 8 GLES2 uniform value/hash cache and `fastanim_bones` trim. |
| `STARVEJIT_DST_OPT_ANIM_MESH_CACHE` | `0` | Set to `1` to test the Windows / Proton animation mesh cache. Verify `AnimMeshCache=ON` and a first upload in the client log. Original triangle boundaries are retained. |
| `STARVEJIT_DST_OPT_RENDERBUFFER_RELEASE` | `0` | Test renderbuffer cleanup independently of mesh caching. |
| `STARVEJIT_DST_ANIM_COMPOSITE` | `0` | Apply opacity to the whole cached object. Overlapping translucent layers can look different. |
| `STARVEJIT_DST_ANIM_MESH_ENTRIES` | `8192` | Cache capacity. Smaller choices are `512` and `4096`. |
| `STARVEJIT_DST_ANIM_MESH_PAGES` | `5` | Maximum atlas pages per mesh. Accepts 2 through 5. |

On released v1.3.1, set `STARVEJIT_DST_OPT_SIM_CATCHUP_PACE=0` before launch to restore native simulation timing. Disabling FPS unlock alone does not do this. The current source leaves simulation updates untouched at every render FPS and ignores this retired switch.

The following switches only affect an enabled mesh cache. Use `0` to isolate a rendering problem with symbol effects (`STARVEJIT_DST_ANIM_SYMBOL_EFFECTS`), stencil passes (`STARVEJIT_DST_ANIM_STENCIL`), transparent draws (`STARVEJIT_DST_ANIM_SKIP_TRANSPARENT`), attached animations (`STARVEJIT_DST_ANIM_CHILDREN`), siblings (`STARVEJIT_DST_ANIM_SIBLINGS`) or child advancement (`STARVEJIT_DST_ANIM_CHILD_ADVANCE`). Unavailable shader paths use the original draw routine.

### Win64 Unified Dual-Profile Engine (`dst/opt/sj_dst_opt_win64_server.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual subsystem switches (all default `1`, set `0` to disable):

- **Physics / Bullet:** `STARVEJIT_DST_BULLET_OPT` (master), `STARVEJIT_DST_BULLET_SLAB` (incl. `Opt 66A` 5-class `{64..672B}` aligned slab), `STARVEJIT_DST_BT_STEP_FAST_OPT`, `STARVEJIT_DST_BT_INTEG_FAST_OPT`, `STARVEJIT_DST_PHYS_SETSHAPE_OPT`, `STARVEJIT_DST_BT_PHYS_W5_OPT`, `STARVEJIT_DST_PHYS_MASK_INPLACE_OPT`, `STARVEJIT_DST_BT_SYNC_MOTION_OPT`, `STARVEJIT_DST_BT_MAX_SUBSTEPS` (integer substep cap), plus `STARVEJIT_DST_PHYSICS_THREADS` (`Opt 42` pure-Win32 parallel Bullet worker pool count on Dedicated Server & Self-Hosted Client; defaults to `min(hw_cpus, 4)`, `0`/`1` disables, automatically disabled on pure remote clients).
- **Spatial / Entity / Core:** `STARVEJIT_DST_SPATIAL_OPT`, `STARVEJIT_DST_FINDENTS_V5_OPT`, `STARVEJIT_DST_MAT4_OPT`, `STARVEJIT_DST_STRHASH_OPT`, `STARVEJIT_DST_POSTUPDATE_OPT`, `STARVEJIT_DST_POSTUPD_ENT_OPT`, `STARVEJIT_DST_GETENT_OPT`, `STARVEJIT_DST_EM_UPDATE_OPT`, `STARVEJIT_DST_LUNA_THUNK_OPT`, `STARVEJIT_DST_DIRECT_BRIDGE`, `STARVEJIT_DST_PROXY_FAST_OPT`, `STARVEJIT_DST_IDLE_PREFAULT_OPT`, `STARVEJIT_DST_JIT_FRAME_BUDGET`.
- **Assets / Anim:** `STARVEJIT_DST_LOADLUA_OPT`, `STARVEJIT_DST_ANIM_CACHE_OPT`.
- **Networking / RM3 / NetVars:** `STARVEJIT_DST_RM3_CLEAN_OPT` (master), `STARVEJIT_DST_RM3_SER_V3_OPT`, `STARVEJIT_DST_RM3_FULL_OPT`, `STARVEJIT_DST_RM3_VISMASK_OPT`, `STARVEJIT_DST_RM3_PRESER_OPT`, `STARVEJIT_DST_CLIENT_VIS_OPT`, `STARVEJIT_DST_NV_SET_FAST_OPT`.

### Linux Dedicated Server (`dst/opt/sj_dst_opt_linux.c`)

Master switch is `STARVEJIT_DST_ENGINE_OPT=0`. Individual optimizations follow two legacy naming conventions (checked via `env_opt_enabled(opt_var, no_var)`):
- Descriptive toggle: `STARVEJIT_DST_OPT_<FEATURE>=0` (e.g. `STARVEJIT_DST_OPT_PHYS_SLEEP_SKIP=0`, `STARVEJIT_DST_OPT_MULTITAG_FAST=0`, `STARVEJIT_DST_OPT_PREFAULT_IDLE_R33=0`).
- Historical per-round kill switch: `STARVEJIT_NO_OPT<NN><LETTER>=1` (covering Rounds 19–34 / Opts `60A`–`75D`, plus `STARVEJIT_NO_PREFAULT_IDLE=1`).

Linux dispatches observable `OnEntityWake` and `OnEntitySleep` callbacks synchronously. `STARVEJIT_DST_OPT_EVENT_WAKE_SKIP` controls the checks for work that can be skipped. The legacy `STARVEJIT_DST_OPT_WAKE_PACE=0` and `STARVEJIT_DST_OPT_WAKE_BUDGET=0` still opt out of the sleep hook. Positive budgets no longer defer callbacks to later ticks.

To list the active toggles for a specific optimization, check `dst/opt/linux/21_profiler_aba_init.inc`.

---

## 4. Crash Reporter, Diagnostics, Packaging & Test Harness Variables

| Variable | Scope | Description |
|---|---|---|
| `SENTRY_DSN` | Reporter & `diagnose.bat` | Fallback DSN when `dsn.txt` is absent (or override in test fixtures). **Test builds reject non-`127.0.0.1` endpoints.** Never pass an auth token as a DSN. |
| `SENTRY_ENVIRONMENT` | Reporter & `diagnose.bat` | Set to `development` for local test captures (default: `production`). |
| `SJ_DIAG_LANG`, `SJ_DIAG_KLEI_DIR`, `SJ_DIAG_STEAM_ROOT`, `SJ_DIAG_INSTALL_LOG`, `SJ_DIAG_FB_URL` | `diagnose.bat` | Override language (`en`/`zh-CN`), Klei log dir, Steam root, installer log path, or fallback upload URL in automated tests. |
| `SJ_REPORTER_DIR` / `SJ_REPORTER_LINUX_DIR` | `tools/release/stage_reporter.sh` | Override production reporter staging directories (`lib/win64/StarveJIT` / `lib/StarveJIT`) during `package_release.sh` / `package_workshop.sh`. |
| `STARVEJIT_DST_BIN_DIR` / `STARVEJIT_PGO_EXTRA_LUA` | `tools/release/build_pgo.sh` | Override Linux DST Dedicated Server `bin64/` path or add extra Lua training scripts during 3-stage PGO+LTO builds. |
| `STARVEJIT_SERVER_DIR` | `tools/install.sh` | Override Linux dedicated server install directory. |
| `DST_WIN64_SERVER` / `DST_WIN64_CLIENT` | `tools/verify_win64_rvas.py`, `tests/dst/test_win64_rvas.py` | Paths to matching Win64 Server and Client executables for PE64 RVA & disassembly verification. |
| `STARVEJIT_WINE` | `tests/run_tests_win64.py` | Explicit path to `wine64`/`wine` binary for standalone Win64 VM smoke tests. |
| `SJ_REPORTER_TEST_BIN` / `SJ_REPORTER_WINE` | `tests/reporter/test_reporter.py` | Override reporter test build dir and opt into Wine execution for reporter fixtures. |
