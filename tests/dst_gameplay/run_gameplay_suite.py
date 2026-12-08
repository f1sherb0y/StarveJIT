#!/usr/bin/env python3
"""StarveJIT DST Full-Gameplay & Story-Progression Test Suite Runner.

Drives real, visible gameplay scenes against a live `dst-debugger` (`dstd`)
Server + Win64 Client rig:
  - Verifies StarveJIT is active on BOTH server and client (unless --allow-official).
  - Keeps the connected Win64 Client player & camera focused on every scene so
    all client-server replication, RM3 NetVars, StateGraphs, animations, and
    Win64 rendering are exercised live on screen.
  - Checks `dbg.crashes`, timeline logs (`LUA ERROR`, `Stale Component Reference`,
    `CRASH #`), client HUD/join health, replicated entities, and tick rate
    before & after every scene.
  - Optionally captures per-scene live screenshots via `dstd` (`--screenshots DIR`).
  - Supports `--out-json` and `--compare-json` for StarveJIT vs Official DST parity.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path
from typing import Any


SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_SCENES_DIR = SCRIPT_DIR / "scenes"
DEFAULT_HARNESS_PATH = SCRIPT_DIR / "harness.lua"
DEFAULT_DSTD_DIR = Path("/home/fish/Code/DST-Modding/dst-debugger")

ERROR_LOG_PATTERN = r"LUA ERROR|Stale Component Reference|\[dst-debugger\] CRASH #"


def lua_quote(text: str) -> str:
    """Encode an arbitrary UTF-8 string as a safe Lua 5.1 string literal."""
    out: list[str] = ['"']
    for ch in text:
        code = ord(ch)
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif code < 32 or code == 127:
            out.append(f"\\{code:03d}")
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def safe_filename(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9_.-]+", "_", name).strip("_") or "scene"


def load_dstd_modules(dstd_dir: Path):
    dstd_str = str(dstd_dir)
    if dstd_str not in sys.path:
        sys.path.insert(0, dstd_str)
    try:
        from dbg import api as dbg_api  # type: ignore
        from dbg import rig as dbg_rig  # type: ignore
    except ImportError as exc:
        raise SystemExit(
            f"ERROR: Could not import dst-debugger from {dstd_dir}: {exc}\n"
            f"Pass --dstd-dir /path/to/dst-debugger"
        ) from exc
    return dbg_api, dbg_rig


def probe_engine_info(debugger, role: str) -> dict[str, Any]:
    lua = """
local sj = rawget(_G, "starvejit")
local dbg_t = rawget(_G, "dbg")
local sim = rawget(_G, "TheSim")
local world = rawget(_G, "TheWorld")
local player = (dbg_t ~= nil and type(dbg_t.player) == "function") and dbg_t.player() or rawget(_G, "ThePlayer")
return {
    starvejit_version = (type(sj) == "table" and sj.version) or nil,
    starvejit_mjit = (type(sj) == "table" and sj.mjit) or nil,
    lua_version = _VERSION,
    crashes = (type(dbg_t) == "table" and dbg_t.crashes) or 0,
    screen = (type(dbg_t) == "table" and type(dbg_t.screen) == "function") and dbg_t.screen() or nil,
    has_world = world ~= nil,
    has_player = player ~= nil and player:IsValid(),
    player_prefab = (player ~= nil and player:IsValid()) and player.prefab or nil,
    tick = (sim ~= nil and sim.GetTick ~= nil) and sim:GetTick() or 0,
}
"""
    info = debugger.call(role, lua, timeout=10.0)
    return info[0] if info and isinstance(info[0], dict) else {}


def probe_client_live(debugger) -> dict[str, Any]:
    lua = """
local dbg_t = rawget(_G, "dbg")
local sim = rawget(_G, "TheSim")
local p = rawget(_G, "ThePlayer")
local valid = p ~= nil and p:IsValid()
local rep_count = 0
local px, pz = nil, nil
if valid and sim ~= nil then
    px, _, pz = p.Transform:GetWorldPosition()
    local ents = sim:FindEntities(px, 0, pz, 48, nil, { "INLIMBO" })
    rep_count = #ents
end
local fps = nil
if sim ~= nil and type(sim.GetFPS) == "function" then
    local ok, val = pcall(function() return sim:GetFPS() end)
    if ok and type(val) == "number" then fps = val end
end
return {
    joined = valid,
    screen = (type(dbg_t) == "table" and type(dbg_t.screen) == "function") and dbg_t.screen() or nil,
    crashes = (type(dbg_t) == "table" and dbg_t.crashes) or 0,
    last_crash = (type(dbg_t) == "table" and dbg_t.last_crash) or nil,
    tick = (sim ~= nil and sim.GetTick ~= nil) and sim:GetTick() or 0,
    replicated_ents = rep_count,
    fps = fps,
    px = px,
    pz = pz,
}
"""
    res = debugger.call("client", lua, timeout=10.0)
    return res[0] if res and isinstance(res[0], dict) else {}


def probe_server_crashes(debugger) -> tuple[int, str | None, int]:
    lua = """
local dbg_t = rawget(_G, "dbg")
local sim = rawget(_G, "TheSim")
return {
    crashes = (type(dbg_t) == "table" and dbg_t.crashes) or 0,
    last_crash = (type(dbg_t) == "table" and dbg_t.last_crash) or nil,
    tick = (sim ~= nil and sim.GetTick ~= nil) and sim:GetTick() or 0,
}
"""
    res = debugger.call("server", lua, timeout=10.0)
    d = res[0] if res and isinstance(res[0], dict) else {}
    return int(d.get("crashes") or 0), d.get("last_crash"), int(d.get("tick") or 0)


def collect_error_logs(debugger, since_seq: int) -> list[str]:
    try:
        data = debugger.logs(since=since_seq, grep=ERROR_LOG_PATTERN)
    except Exception:
        return []
    lines = data.get("lines") or []
    hits: list[str] = []
    for item in lines:
        if isinstance(item, (list, tuple)) and len(item) >= 4:
            tag, text = item[2], str(item[3])
            # Ignore harness's own summary lines
            if "[SJ-GAMEPLAY]" in text or "[SCENE-INFO]" in text:
                continue
            hits.append(f"[{tag}] {text}")
    return hits


def print_comparison_table(current_report: dict[str, Any], other_path: Path) -> None:
    try:
        other = json.loads(other_path.read_text(encoding="utf-8"))
    except Exception as exc:
        print(f"\n[WARN] Could not load --compare-json {other_path}: {exc}")
        return

    cur_map = {r["id"]: r for r in current_report.get("results", [])}
    oth_map = {r["id"]: r for r in other.get("results", [])}
    all_ids = sorted(set(cur_map) | set(oth_map))

    cur_lbl = current_report.get("server_engine", {}).get("starvejit_version") or "Current"
    oth_lbl = other.get("server_engine", {}).get("starvejit_version") or "Reference"

    print("\n" + "=" * 92)
    print(f"PARITY COMPARISON: {cur_lbl}  vs  {oth_lbl}")
    print("=" * 92)
    print(f"{'Scene ID':<34} {'Current':<10} {'Time':>7}   {'Reference':<10} {'Time':>7}   {'Parity'}")
    print("-" * 92)
    mismatches = 0
    for sid in all_ids:
        c = cur_map.get(sid)
        o = oth_map.get(sid)
        c_st = ("PASS" if c["ok"] else "FAIL") if c else "N/A"
        o_st = ("PASS" if o["ok"] else "FAIL") if o else "N/A"
        c_t = f"{c['wall_s']:.2f}s" if c else "-"
        o_t = f"{o['wall_s']:.2f}s" if o else "-"
        if c_st == o_st:
            parity = "MATCH"
        else:
            parity = "DIFF!"
            mismatches += 1
        print(f"{sid:<34} {c_st:<10} {c_t:>7}   {o_st:<10} {o_t:>7}   {parity}")
    print("-" * 92)
    print(f"Parity mismatches: {mismatches} / {len(all_ids)}")


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    p = argparse.ArgumentParser(
        description="Run StarveJIT DST Full-Gameplay Test Suite live on dst-debugger (Server + Win64 Client)."
    )
    p.add_argument("--filter", default="", help="Substring filter on scene id, name, or filename.")
    p.add_argument("--scenes-dir", type=Path, default=DEFAULT_SCENES_DIR, help="Directory of scene *.lua files.")
    p.add_argument("--harness", type=Path, default=DEFAULT_HARNESS_PATH, help="Path to harness.lua.")
    p.add_argument("--dstd-dir", type=Path, default=DEFAULT_DSTD_DIR, help="Path to dst-debugger checkout.")
    p.add_argument("--dstd-port", type=int, default=None, help="Override dst-debugger daemon port.")
    p.add_argument("--scene-timeout", type=float, default=90.0, help="Per-scene timeout in seconds (default: 90).")
    p.add_argument(
        "--settle-ticks",
        type=int,
        default=5,
        help="Extra ticks to keep entities visible on screen before client check/screenshot/cleanup (default: 5).",
    )
    p.add_argument("--layout", action="store_true", help="Run `dstd layout` at start so the game window is visible.")
    p.add_argument(
        "--screenshots",
        type=Path,
        default=None,
        help="Directory to save per-scene live screenshots via dst-debugger.",
    )
    p.add_argument(
        "--allow-official",
        action="store_true",
        help="Allow running when StarveJIT is not loaded (e.g., Official Lua 5.1 baseline comparison).",
    )
    p.add_argument("--out-json", type=Path, default=None, help="Write full JSON report to this path.")
    p.add_argument("--compare-json", type=Path, default=None, help="Compare results side-by-side against another JSON report.")
    p.add_argument("--stop-on-fail", action="store_true", help="Stop immediately on first scene failure.")
    p.add_argument("--verbose", action="store_true", help="Print [SCENE-INFO] lines for every scene.")
    return p.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)

    if not args.harness.is_file():
        print(f"ERROR: harness not found at {args.harness}", file=sys.stderr)
        return 2
    if not args.scenes_dir.is_dir():
        print(f"ERROR: scenes directory not found at {args.scenes_dir}", file=sys.stderr)
        return 2

    scene_files = sorted(args.scenes_dir.glob("*.lua"))
    if not scene_files:
        print(f"ERROR: no *.lua scene files found in {args.scenes_dir}", file=sys.stderr)
        return 2

    dbg_api, dbg_rig = load_dstd_modules(args.dstd_dir)
    debugger = dbg_api.Debugger(port=args.dstd_port)

    # 1. Preflight: verify live dst-debugger daemon, server, and visible Win64 client.
    if not debugger.alive():
        print(
            "ERROR: dst-debugger daemon is not running.\n"
            "Start the live visible Server + Win64 Client rig first:\n"
            f"  {args.dstd_dir / 'dstd'} up",
            file=sys.stderr,
        )
        return 2

    status = debugger.status()
    sessions = status.get("sessions") or {}
    srv_sess = sessions.get("server")
    cli_sess = sessions.get("client")
    if not srv_sess or not srv_sess.get("alive"):
        print("ERROR: dst-debugger 'server' is not alive. Run `dstd up` first.", file=sys.stderr)
        return 2
    if not cli_sess or not cli_sess.get("alive"):
        print("ERROR: dst-debugger 'client' (Win64 Client) is not alive. Run `dstd up` first.", file=sys.stderr)
        return 2

    srv_info = probe_engine_info(debugger, "server")
    cli_info = probe_engine_info(debugger, "client")

    if not srv_info.get("has_world"):
        print("ERROR: server is not in a loaded world yet.", file=sys.stderr)
        return 2
    if not cli_info.get("has_player") or cli_info.get("screen") != "HUD":
        print(
            f"ERROR: Win64 client is not joined to the world HUD "
            f"(has_player={cli_info.get('has_player')}, screen={cli_info.get('screen')}).",
            file=sys.stderr,
        )
        return 2

    srv_sj = srv_info.get("starvejit_version")
    cli_sj = cli_info.get("starvejit_version")
    print("=" * 98)
    print("StarveJIT DST Live Full-Gameplay & Story-Progression Test Suite (dst-debugger)")
    print("=" * 98)
    print(f"  Server : {srv_sj or 'Official ' + str(srv_info.get('lua_version'))}  (mjit={srv_info.get('starvejit_mjit')}, crashes={srv_info.get('crashes')})")
    print(f"  Client : {cli_sj or 'Official ' + str(cli_info.get('lua_version'))}  (mjit={cli_info.get('starvejit_mjit')}, screen={cli_info.get('screen')}, prefab={cli_info.get('player_prefab')}, crashes={cli_info.get('crashes')})")
    print(f"  Scenes : {args.scenes_dir} ({len(scene_files)} file(s), filter={args.filter!r})")
    if args.screenshots:
        args.screenshots.mkdir(parents=True, exist_ok=True)
        print(f"  Shots  : {args.screenshots}")
    print("=" * 98)

    if not args.allow_official and (not srv_sj or not cli_sj):
        print(
            "ERROR: StarveJIT is not active on both server and client!\n"
            f"  server starvejit.version = {srv_sj!r}\n"
            f"  client starvejit.version = {cli_sj!r}\n"
            "Pass --allow-official if you intentionally want to run against Official Lua 5.1.",
            file=sys.stderr,
        )
        return 2

    if args.layout:
        dstd_bin = args.dstd_dir / "dstd"
        if dstd_bin.exists():
            subprocess.run([str(dstd_bin), "layout"], check=False)

    # 2. Push harness.lua and every scene file into the live server via eval
    #    (works identically on Linux dedicated server and Win64 --host mode).
    harness_src = args.harness.read_text(encoding="utf-8")
    debugger.call("server", harness_src, timeout=15.0)
    debugger.call("server", "return rawget(_G, '_SJ_GAMEPLAY').reset()", timeout=10.0)

    loaded_total = 0
    for sf in scene_files:
        src = sf.read_text(encoding="utf-8")
        lua_call = (
            f"return rawget(_G, '_SJ_GAMEPLAY').load_source("
            f"{lua_quote(sf.name)}, {lua_quote(src)})"
        )
        res = debugger.call("server", lua_call, timeout=15.0)
        count = int(res[0]) if res and res[0] is not None else 0
        loaded_total += count

    queue_res = debugger.call(
        "server",
        f"return rawget(_G, '_SJ_GAMEPLAY').list_scenes({lua_quote(args.filter)})",
        timeout=10.0,
    )
    queue: list[dict[str, Any]] = queue_res[0] if queue_res and isinstance(queue_res[0], list) else []
    if not queue:
        print(f"ERROR: 0 scenes matched filter {args.filter!r} (loaded {loaded_total} scenes total).", file=sys.stderr)
        return 2

    print(f"Running {len(queue)} scene(s) live on Server + Win64 Client...\n")
    print(f"{'#':>6} {'Result':<6} {'Scene ID':<34} {'Wall':>6} {'Ticks':>6} {'CliEnt':>6} {'CliTPS':>7} {'Crash(S/C)':>10}")
    print("-" * 98)

    suite_t0 = time.monotonic()
    results: list[dict[str, Any]] = []
    passed = 0
    failed = 0
    total_srv_crashes = 0
    total_cli_crashes = 0

    try:
        for pos, item in enumerate(queue, start=1):
            idx = int(item["index"])
            sid = str(item["id"])
            sname = str(item.get("name") or sid)
            sfile = str(item.get("file") or "")

            srv_c0, _, _ = probe_server_crashes(debugger)
            cli_pre = probe_client_live(debugger)
            cli_c0 = int(cli_pre.get("crashes") or 0)
            cli_tick0 = int(cli_pre.get("tick") or 0)
            mark_seq = debugger.mark(f"sj_gameplay_{sid}")

            t0 = time.monotonic()
            lua_err: str | None = None
            srv_res: dict[str, Any] = {}
            try:
                call_out = debugger.call(
                    "server",
                    (
                        f"return rawget(_G, '_SJ_GAMEPLAY').run_scene({idx}, "
                        f"{{ defer_cleanup = true, settle_ticks = {int(args.settle_ticks)} }})"
                    ),
                    timeout=args.scene_timeout,
                )
                if call_out and isinstance(call_out[0], dict):
                    srv_res = call_out[0]
                else:
                    lua_err = f"unexpected run_scene return: {call_out!r}"
            except Exception as exc:
                lua_err = str(exc)

            wall_s = time.monotonic() - t0

            # Live Win64 Client probe while scene entities are still visible on screen!
            cli_live: dict[str, Any] = {}
            cli_probe_err: str | None = None
            try:
                cli_live = probe_client_live(debugger)
            except Exception as exc:
                cli_probe_err = str(exc)

            # Optional live screenshot of the Win64 Client window.
            shot_path_str: str | None = None
            if args.screenshots is not None:
                shot_file = args.screenshots / f"{pos:02d}_{safe_filename(sid)}.jpg"
                try:
                    saved = dbg_rig.screenshot(path=shot_file, width=1280, index=1)
                    shot_path_str = str(saved)
                except (SystemExit, Exception) as exc:
                    print(f"       [WARN] screenshot failed for {sid}: {exc}")

            # Clean up arena, restore live player home & world state.
            cleanup_err: str | None = None
            try:
                debugger.call("server", "return rawget(_G, '_SJ_GAMEPLAY').cleanup_scene()", timeout=30.0)
            except Exception as exc:
                cleanup_err = str(exc)

            # Post-cleanup crash & client health verification.
            srv_c1, srv_last_crash, _ = probe_server_crashes(debugger)
            cli_post: dict[str, Any] = {}
            try:
                cli_post = probe_client_live(debugger)
            except Exception as exc:
                if cli_probe_err is None:
                    cli_probe_err = str(exc)

            cli_c1 = int(cli_post.get("crashes") or cli_live.get("crashes") or cli_c0)
            srv_crash_delta = max(0, srv_c1 - srv_c0)
            cli_crash_delta = max(0, cli_c1 - cli_c0)
            total_srv_crashes += srv_crash_delta
            total_cli_crashes += cli_crash_delta

            log_errors = collect_error_logs(debugger, mark_seq)

            cli_tick1 = int(cli_live.get("tick") or cli_tick0)
            cli_tps = (cli_tick1 - cli_tick0) / wall_s if wall_s > 0.05 and cli_tick1 >= cli_tick0 else 0.0
            cli_fps = cli_live.get("fps")
            cli_ents = int(cli_live.get("replicated_ents") or 0)
            cli_joined_ok = bool(cli_live.get("joined")) and bool(cli_post.get("joined"))
            cli_screen_live = cli_live.get("screen")
            cli_screen_post = cli_post.get("screen")

            reasons: list[str] = []
            if lua_err is not None:
                reasons.append(f"runner: {lua_err}")
            if srv_res and not srv_res.get("lua_ok", True):
                reasons.append(f"scene: {srv_res.get('err')}")
            if srv_res and int(srv_res.get("engine_errors") or 0) > 0:
                reasons.append(f"server_engine_errors={srv_res.get('engine_errors')}")
            if srv_crash_delta > 0:
                reasons.append(f"server_crashes=+{srv_crash_delta} ({srv_last_crash})")
            if cli_crash_delta > 0:
                reasons.append(f"client_crashes=+{cli_crash_delta} ({cli_post.get('last_crash') or cli_live.get('last_crash')})")
            if cli_probe_err is not None:
                reasons.append(f"client_probe: {cli_probe_err}")
            if not cli_joined_ok:
                reasons.append("client_disconnected")
            if cli_screen_live != "HUD" or cli_screen_post != "HUD":
                reasons.append(f"client_screen={cli_screen_live}->{cli_screen_post}")
            if cleanup_err is not None:
                reasons.append(f"cleanup: {cleanup_err}")
            if log_errors:
                reasons.append(f"log_errors={len(log_errors)}")

            ok = len(reasons) == 0 and bool(srv_res.get("ok", False))
            if ok:
                passed += 1
            else:
                failed += 1

            ticks = int(srv_res.get("ticks") or 0)
            rate_str = f"{cli_fps:.0f}fps" if isinstance(cli_fps, (int, float)) and cli_fps > 0 else f"{cli_tps:5.1f}"
            status_lbl = "PASS" if ok else "FAIL"
            idx_lbl = f"[{pos}/{len(queue)}]"
            print(
                f"{idx_lbl:>6} {status_lbl:<6} {sid:<34} {wall_s:5.2f}s {ticks:6d} "
                f"{cli_ents:6d} {rate_str:>7} {srv_crash_delta:>4}/{cli_crash_delta:<4}",
                flush=True,
            )

            info_lines = srv_res.get("info_lines") or []
            if args.verbose and info_lines:
                for ln in info_lines:
                    print(f"       [INFO] {ln}")

            if not ok:
                for r in reasons:
                    print(f"       [FAIL] {r}")
                for el in (srv_res.get("error_lines") or [])[:5]:
                    print(f"       [SRV-ERR] {el}")
                for le in log_errors[:5]:
                    print(f"       [LOG-ERR] {le}")

            record = {
                "index": pos,
                "id": sid,
                "name": sname,
                "file": sfile,
                "ok": ok,
                "reasons": reasons,
                "wall_s": round(wall_s, 3),
                "server_ticks": ticks,
                "server_sim_ticks": int(srv_res.get("sim_ticks") or 0),
                "server_spawned": int(srv_res.get("spawned_count") or 0),
                "server_crash_delta": srv_crash_delta,
                "client_crash_delta": cli_crash_delta,
                "client_replicated_ents": cli_ents,
                "client_tps": round(cli_tps, 2),
                "client_fps": cli_fps,
                "client_screen_live": cli_screen_live,
                "client_screen_post": cli_screen_post,
                "client_joined": cli_joined_ok,
                "server_error_lines": srv_res.get("error_lines") or [],
                "log_errors": log_errors,
                "info_lines": info_lines,
                "screenshot": shot_path_str,
            }
            results.append(record)

            if not ok and args.stop_on_fail:
                print("\nStopping early (--stop-on-fail).")
                break
    finally:
        # Always leave the live dst-debugger world clean and dbg.keep restored.
        try:
            debugger.call(
                "server",
                "local g = rawget(_G, '_SJ_GAMEPLAY'); if g ~= nil then g.cleanup_scene() end; return true",
                timeout=15.0,
            )
        except Exception:
            pass

    total_wall = time.monotonic() - suite_t0
    print("-" * 98)
    print(
        f"SUMMARY: passed={passed}  failed={failed}  total={len(results)}  "
        f"wall={total_wall:.2f}s  crashes(S/C)={total_srv_crashes}/{total_cli_crashes}"
    )
    print("=" * 98)

    report = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "server_engine": srv_info,
        "client_engine": cli_info,
        "filter": args.filter,
        "passed": passed,
        "failed": failed,
        "total": len(results),
        "wall_s": round(total_wall, 3),
        "total_server_crashes": total_srv_crashes,
        "total_client_crashes": total_cli_crashes,
        "results": results,
    }

    if args.out_json is not None:
        args.out_json.parent.mkdir(parents=True, exist_ok=True)
        args.out_json.write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(f"Wrote JSON report: {args.out_json}")

    if args.compare_json is not None:
        print_comparison_table(report, args.compare_json)

    return 0 if (failed == 0 and passed > 0) else 1


if __name__ == "__main__":
    raise SystemExit(main())
