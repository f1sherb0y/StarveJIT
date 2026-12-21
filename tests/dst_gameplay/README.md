# StarveJIT DST Full-Gameplay & Story-Progression Test Suite

End-to-end live gameplay verification suite for **StarveJIT** running against a real, visible **Don't Starve Together Dedicated Server + Win64 Client** rig via [`dst-debugger`](../../../dst-debugger).

Every scene executes on the live server with the connected Win64 Client camera focused on the action, exercising real client-server entity replication, RM3 NetVars, StateGraphs, AI brains, combat, crafting, bosses, sailing, and Win64 Client rendering (`dbghelp.dll`) on screen.

For performance testing, see the [visible-client stress runner](stress/README.md) and [765779 measurements](../../docs/stress-765779.md). Use a disposable arena and review both endpoint activity and the screenshots.

The suite checks the debugger timeline and new lines in the local game logs across all active shards, including time spent migrating. The exit code can indicate failure even when each scene passes. Check `suite_errors` in the JSON report for errors outside individual scenes. The per-scene crash counters cover only that scene's active shard and the client.

## Native Windows frame pacing

Run [the frame timing test](frame_pacing/run.ps1) in Windows PowerShell 5.1 on the desktop with the client closed. It needs a supported local game installation, a Win64 StarveJIT build and a temporary directory that supports NTFS junctions. Choose an unused output filename. Supply `-Dll` if the DLL is outside `lib\win64`.

```powershell
.\tests\dst_gameplay\frame_pacing\run.ps1 -GameDir 'C:\Games\DST' -OutputFile .\frames.json
```

The runner copies the binaries to a temporary directory. Mods, `unsafedata`, profile, logs and saves are private. NTFS junctions let the game read static assets such as animations, images and sounds in place. Leave the installation unchanged during the test. The runner removes the temporary directory when the game closes.

Keep the window visible and the character stationary. The runner creates a small offline world, checks the logger during setup and measures 120 stationary pigmen and 12 campfires. Four blocks alternate fixed 120 FPS, Auto and uncapped with tweening on and off. Each window includes the first interval after selecting its settings.

The JSON records setup log durations and pairs every client wall interval with estimated game-thread CPU time in nanoseconds. Each window's `start_ns` uses the same monotonic clock as `starvejit.profiler.clock_ns()`. Add the cumulative `intervals_ns` to it to align frames with a trace. Wall time includes pacing. A large gap with little CPU time suggests a wait and needs a trace to identify the cause. The summary reports mean, p95, p99, maximum and the count of intervals at least 30 ms long. These samples do not measure monitor scanout or server tick duration.

For native frame measurements, launch the client without routing stdout to a file. That extra output path can block the game thread on disk writes for each Lua print. Read `client_log.txt` after exit and buffer benchmark records until timing ends. Keep first-run profile creation and cache writes separate from the gameplay sample. The [1,060 and 1,504 entity tests](stress/README.md) retain their own full-run acceptance criteria.

## Offline Linux and Windows parity checks

Run the [dedicated server checks](parity/run.py) on the native target OS. Use a fresh results path and a parent folder with one complete installation per build returned by `tools.dst_build.get_supported_build_ids()`. For example, `$SERVERS/768736/` needs its own `version.txt`, `bin64/` and `data/databundles/scripts.zip`. The runner verifies the build and file hashes before starting any game. Each test installation has its own mods directory. On Linux it links the contents of the data directory individually so that the server resolves `../mods` within the test installation.

```sh
export STARVEJIT_REPORTS=0
make dst
python3 tests/dst_gameplay/parity/run.py --dst-dir "$SERVERS" --matrix /tmp/parity-release-1
```

An unsuccessful check fails the matrix. Independent builds and shard controls continue, with the runtime and failing shard named in the log. A shutdown message alone cannot certify a clean exit.

On Windows, also test a hosted world with caves. Record the exit status of each child process when saving and returning to the menu. Each StarveJIT server should log exactly one `Steam game server at exit` result, even if it closed several Lua states. Test both a server that cleaned up Steam itself and an offline server that left its connection open. The client should never log a game-server exit callback. Keep the actual exit status for a failing mod startup.

The matrix records stock, JIT and interpreter observations, numeric inputs and ordered diagnostics per build. Linux adds a JIT control with Opt 70D disabled. Each build also runs both shard controls. Pass `--libs /path/to/pgo_out` for a staged Linux build. On Windows build with `make dst-win64` first, then use the same Python command with local paths.

For a focused rerun against one complete installation, use the following commands. The historical probe filename applies to all enabled versions. Build 765779 reports its missing pool, tick-rate and skating APIs separately and excludes retired Transform cases that stock cannot safely evaluate.

```sh
python3 tests/dst_gameplay/parity/run.py --dst-dir "$SERVERS/768736" --stock
python3 tests/dst_gameplay/parity/run.py --dst-dir "$SERVERS/768736"
python3 tests/dst_gameplay/parity/run_768513_probes.py --dst-dir "$SERVERS/768736" --with-luna-control
```

For one-mode recordings made with `--mode` and `--output`, compare changes with `python3 tests/dst_gameplay/parity/compare.py stock.json candidate.json --baseline previous.json`. Use the same build, scripts, suite and runtime mode for both candidates.

Each shard invocation generates a private Master and Caves cluster on loopback with an empty mods directory, temporary storage and crash reporting disabled. The default run verifies injection on both shards. The stock control runs the same assertions in the original runtime.

The Master checks the worm brain's food choice by executing its EAT action once with a dense inventory and five times with slots inserted in order 1, 4, 3. Each trial verifies which item was consumed. The Master also exercises mixed NetVar setters, a second `SetPristine()`, listener changes during dispatch, warmed tag checks, 200 short-lived wakes, replacement shapes, sustained and masked contacts, and the moondial's actual moonstorm drops. Three ordinary saves check the secondary clock, boss and Merm King state. The runner copies both save directories **before shutdown** and opens the copies in two stock servers to verify both chest counts. A final shutdown save could otherwise conceal a missed Caves update.

## Quick Start

1. Start the live Server + Win64 Client rig (if not already running):
   ```bash
   ../dst-debugger/dstd up
   ```
2. Run the full gameplay suite:
   ```bash
   python3 tests/dst_gameplay/run_gameplay_suite.py
   ```
3. Useful options:
   ```bash
   # Filter scenes by id / name / filename substring
   python3 tests/dst_gameplay/run_gameplay_suite.py --filter boss

   # Arrange game window and capture a live screenshot per scene
   python3 tests/dst_gameplay/run_gameplay_suite.py --layout --screenshots /tmp/sj_shots

   # Save structured JSON report (and compare against an Official Lua 5.1 baseline)
   python3 tests/dst_gameplay/run_gameplay_suite.py --out-json /tmp/sj_gameplay.json
   python3 tests/dst_gameplay/run_gameplay_suite.py --allow-official --out-json /tmp/official_gameplay.json --compare-json /tmp/sj_gameplay.json
   ```

## Architecture

- **`harness.lua`**: Server-side coroutine test harness loaded into the live DST world (`_G._SJ_GAMEPLAY`).
  - Drives each scene inside a Lua coroutine resumed every real DST simulation tick via `TheWorld:DoPeriodicTask(0, ...)` and exposed through `dbg.defer(...)`.
  - Automatically reuses the live connected player (`dbg.player()` / `AllPlayers[1]`) when no alternate character prefab is requested, teleporting them to the clean `dbg.home()` arena (and onto nearby shore vantage points for ocean scenes) so the visible Win64 Client renders every entity and FX.
  - Suspends `dbg.keep` / `dbg.guard` while a scene runs so bosses and hostile mobs are not auto-deleted mid-fight, then cleans up tracked entities, sweeps the arena/ocean sites, resets player vitals & inventory, restores `autumn` / `day` / clear weather, and runs GC between scenes.
  - Strictly DST-safe: never calls `debug.traceback` (avoids raising DST's crash screen) and accesses all globals via `rawget`/`rawset` (`strict.lua` compliant).
- **`run_gameplay_suite.py`**: Live `dst-debugger` orchestrator.
  - Preflights `starvejit.version` on **both** `server` and `client` (pass `--allow-official` for Official Lua 5.1 baseline runs).
  - After each scene completes (while entities are still live on screen for `--settle-ticks`), probes the Win64 Client for HUD screen, connection state, replicated entity count, client TPS/FPS, and `dbg.crashes`, and optionally captures a live window screenshot (`--screenshots DIR`).
  - Scans the merged `dst-debugger` Server+Client timeline for `LUA ERROR`, `Stale Component Reference`, and `[dst-debugger] CRASH #`.
- **`scenes/*.lua`**: Ordered gameplay & story-progression scene modules (returning an array of `{ id, name, run = function(ctx) ... end }` tables).

## Scene `ctx` API

| Method | Description |
|---|---|
| `ctx.step(n)` | Yield for `n` real DST simulation ticks (`math.max(1, n or 1)`). |
| `ctx.wait_until(fn, max_ticks, desc)` | Poll `fn()` each tick up to `max_ticks` (default `90`); returns elapsed ticks or errors on timeout. |
| `ctx.assert(cond, msg)` | Throw clear error if `cond` is falsy. |
| `ctx.assert_eq(a, b, msg)` | Throw clear error if `a ~= b`. |
| `ctx.info(msg)` | Print `[SCENE-INFO] <id>: <msg>` and record in report. |
| `ctx.arena_origin()` | Return `(ax, az)` on guaranteed passable land (`dbg.home()` arena). |
| `ctx.find_land(min_r)` | Find passable land `(x, z)` at least `min_r` from arena origin. |
| `ctx.find_ocean(min_r)` | Find open ocean `(x, z)` with 4+ unit ocean radius and move live player to nearby shore vantage so the client renders it. |
| `ctx.move_player(x, z)` | Teleport the live connected player to `(x, 0, z)` so the visible camera follows. |
| `ctx.track(inst)` | Register `inst` for post-scene cleanup (never removes the live connected player or `TheWorld`). |
| `ctx.spawn(prefab, dx, dz)` | Spawn `prefab` at `(ax + dx, 0, az + dz)`, `entity:SetCanSleep(false)`, track, return `inst`. |
| `ctx.spawn_at(prefab, x, y, z)` | Spawn `prefab` at `(x, y or 0, z)`, `entity:SetCanSleep(false)`, track, return `inst`. |
| `ctx.player(prefab)` | Reuse live connected player (reset & invincible at arena origin) when `prefab` is `nil` or matches; otherwise spawn a temporary character right beside the live player (tracked for cleanup, dummy `userid` so removal never disconnects the client). |
| `ctx.give(p, prefab, count)` | Give `count` of `prefab` to `p.components.inventory` (handles stackable splitting and non-stackable loops), tracked for cleanup. |
| `ctx.kill(target, attacker)` | Cleanly kill `target` via `health:DoDelta` (bypassing damage caps/invincibility) so death events, stategraphs, and `lootdropper` fire genuinely. |
| `ctx.clear_area(x, z, r)` | Remove non-world, non-player, non-essential entities within radius `r` of `(x, z)`. |

## CLI Reference (`run_gameplay_suite.py`)

| Flag | Default | Description |
|---|---|---|
| `--filter SUBSTR` | `""` | Substring filter on scene `id`, `name`, or filename |
| `--scenes-dir PATH` | `scenes/` | Directory containing `*.lua` scene modules |
| `--dstd-dir PATH` | `$DSTD_DIR` or `../dst-debugger` | Path to `dst-debugger` checkout |
| `--dstd-port PORT` | daemon default | Override `dst-debugger` daemon HTTP port |
| `--scene-timeout SEC` | `90` | Per-scene timeout in seconds |
| `--settle-ticks N` | `5` | Extra ticks to keep entities live on screen before client check & screenshot |
| `--layout` | off | Run `dstd layout` at startup to arrange the game window |
| `--screenshots DIR` | off | Capture one live Win64 Client screenshot per scene |
| `--allow-official` | off | Allow running without `starvejit.version` (Official Lua 5.1 baseline) |
| `--out-json PATH` | off | Write full structured JSON report |
| `--compare-json PATH` | off | Print side-by-side parity table against a saved JSON report |
| `--stop-on-fail` | off | Stop immediately after the first failing scene |
| `--verbose` | off | Print `[SCENE-INFO]` lines for passing scenes too |

## Character replication regression

Use a disposable, already joined, single-client dedicated test world. Character changes despawn the current player. This probe leaves the world running and requests the original character on completion. Use a high-density portal area with more than 256 relevant network entities, then compare the same save and mod set on both runtimes.

```sh
python3 tests/dst_gameplay/check_character_swap.py --out /tmp/respawns wilson willow wilson willow
```

The probe checks the server character, the client's player and inventory parent links, the HUD, native log errors, and recovered crashes. Inspect every saved screenshot as well. A missing-parent warning fails the run even if the new HUD is visible. Pre-existing mod warnings such as stale widget references also fail the strict check. Preserve the logs and repeat on vanilla to distinguish these from a replication regression.
