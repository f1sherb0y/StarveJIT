# StarveJIT DST Full-Gameplay & Story-Progression Test Suite

End-to-end live gameplay verification suite for **StarveJIT** running against a real, visible **Don't Starve Together Dedicated Server + Win64 Client** rig via [`dst-debugger`](../../../dst-debugger).

Every scene executes on the live server with the connected Win64 Client camera focused on the action, exercising real client-server entity replication, RM3 NetVars, StateGraphs, AI brains, combat, crafting, bosses, sailing, and Win64 Client rendering (`dbghelp.dll`) on screen.

For performance testing, see the [visible-client stress runner](stress/README.md) and [765779 measurements](../../docs/stress-765779.md). Use a disposable arena and review both endpoint activity and the screenshots.

The suite checks the debugger timeline and new lines in the local game logs across all active shards, including time spent migrating. The exit code can indicate failure even when each scene passes. Check `suite_errors` in the JSON report for errors outside individual scenes. The per-scene crash counters cover only that scene's active shard and the client.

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
