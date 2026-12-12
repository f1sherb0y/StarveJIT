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
DEFAULT_DSTD_DIR = Path(
    os.environ.get("DSTD_DIR", str(SCRIPT_DIR.parent.parent.parent / "dst-debugger"))
)

ERROR_LOG_PATTERN = r"LUA ERROR|Stale Component Reference|Deserialized invalid parent for entity|\[dst-debugger\] CRASH #"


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


def capture_game_window(rig, width: int, path: Path | None = None) -> tuple[Path, int]:
    """Ask dst-debugger for the game window again after an X11 capture race."""
    for attempt in range(1, 4):
        try:
            result = rig.screenshot(path=path, width=width, index=1)
            with result.open("rb") as stream:
                if stream.read(2) != b"\xff\xd8":
                    raise ValueError("Game screenshot has no JPEG header")
                stream.seek(-2, 2)
                if stream.read(2) != b"\xff\xd9":
                    raise ValueError("Incomplete game screenshot")
            return result, attempt
        except SystemExit as exc:
            # xwd can lose the colormap while Proton changes its drawable.
            # Keep terminal errors visible, including a missing client.
            if attempt == 3 or not any(code in str(exc) for code in (
                    "BadColor", "BadMatch", "BadDrawable", "BadWindow")):
                raise
            print(f"       [WARN] retrying game screenshot after X11 error (attempt {attempt})")
            time.sleep(0.2 * attempt)
    raise AssertionError("Unreachable screenshot retry state")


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
local mjit
if type(sj) == "table" then
    local ok, util = pcall(require, "starvejit.util")
    if ok and type(util.mjitstats) == "function" then
        mjit = util.mjitstats()
    end
end
local dbg_t = rawget(_G, "dbg")
local sim = rawget(_G, "TheSim")
local world = rawget(_G, "TheWorld")
local player = (dbg_t ~= nil and type(dbg_t.player) == "function") and dbg_t.player() or rawget(_G, "ThePlayer")
return {
    starvejit_version = (type(sj) == "table" and sj.version) or nil,
    starvejit_mjit = mjit,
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
    character = valid and p.prefab or nil,
    player_link = valid and p.player_classified ~= nil and p.player_classified._parent == p,
    inventory_link = valid and p.replica.inventory ~= nil and p.replica.inventory.classified ~= nil
        and p.replica.inventory.classified.entity:GetParent() == p,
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


def probe_server_crashes(debugger, role: str = "master") -> tuple[int, str | None, int]:
    lua = """
local dbg_t = rawget(_G, "dbg")
local sim = rawget(_G, "TheSim")
return {
    crashes = (type(dbg_t) == "table" and dbg_t.crashes) or 0,
    last_crash = (type(dbg_t) == "table" and dbg_t.last_crash) or nil,
    tick = (sim ~= nil and sim.GetTick ~= nil) and sim:GetTick() or 0,
}
"""
    res = debugger.call(role, lua, timeout=10.0)
    d = res[0] if res and isinstance(res[0], dict) else {}
    return int(d.get("crashes") or 0), d.get("last_crash"), int(d.get("tick") or 0)


def set_client_cave_light(debugger, enable: bool) -> None:
    """Attach or remove a smooth player-following client light in Caves so
    underground biomes (Ruins, Atrium, Archive, Toadstool, Labyrinth) are
    clearly visible on screen."""
    if enable:
        lua = """
local p = rawget(_G, "ThePlayer")
local old = rawget(_G, "_SJ_CAVE_LIGHT")
if old ~= nil and old:IsValid() then old:Remove() end
if p ~= nil and p:IsValid() then
    local l = CreateEntity()
    l.entity:AddTransform()
    l.entity:AddLight()
    l:AddTag("FX")
    l:AddTag("NOCLICK")
    l:AddTag("NOBLOCK")
    l.persists = false
    l.Light:SetRadius(38)
    l.Light:SetIntensity(0.9)
    l.Light:SetFalloff(0.32)
    l.Light:SetColour(1, 0.96, 0.88)
    l.Light:Enable(true)
    l.entity:SetParent(p.entity)
    rawset(_G, "_SJ_CAVE_LIGHT", l)
end
return true
"""
    else:
        lua = """
local old = rawget(_G, "_SJ_CAVE_LIGHT")
if old ~= nil and old:IsValid() then old:Remove() end
rawset(_G, "_SJ_CAVE_LIGHT", nil)
local dbg_t = rawget(_G, "dbg")
if type(dbg_t) == "table" and type(dbg_t.light) == "function" then
    pcall(dbg_t.light)
end
return true
"""
    try:
        debugger.call("client", lua, timeout=8.0)
    except Exception:
        pass


def snap_client_camera(debugger) -> None:
    try:
        debugger.call(
            "client",
            "local c = rawget(_G, 'TheCamera'); if c ~= nil and type(c.Snap) == 'function' then c:Snap() end; return true",
            timeout=5.0,
        )
    except Exception:
        pass


def migrate_to_shard(debugger, target_shard: str, timeout: float = 45.0) -> bool:
    """Migrate the live connected player between 'master' and 'caves' via
    dst-debugger's built-in shard migration automation and wait for HUD ready."""
    want_val = "caves" if target_shard == "caves" else None
    sess_key = "caves" if target_shard == "caves" else "server"
    print(f"\n>>> Migrating live player to shard: {target_shard.upper()} ...", flush=True)
    debugger.want(shard=want_val)
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        st = debugger.status()
        sessions = st.get("sessions") or {}
        s_state = (sessions.get(sess_key) or {}).get("state") or {}
        c_state = (sessions.get("client") or {}).get("state") or {}
        players = int(s_state.get("players") or 0)
        cli_screen = c_state.get("screen")
        want_ok = (st.get("shard") == ("caves" if target_shard == "caves" else "server"))
        if want_ok and bool(st.get("joined")) and players >= 1 and cli_screen == "HUD":
            # Give client a beat to finish initial replication & snap camera.
            time.sleep(0.8)
            set_client_cave_light(debugger, target_shard == "caves")
            snap_client_camera(debugger)
            print(f">>> Arrived in {target_shard.upper()} (HUD ready, players={players})!\n", flush=True)
            return True
        time.sleep(0.5)
    return False


def order_scenes_by_story_shard(queue: list[dict[str, Any]], has_caves: bool) -> list[dict[str, Any]]:
    """Keep canonical story order while minimizing shard migrations when Caves
    is active: Surface Acts 1-3 + Shadow Pieces -> Caves Act 4 + Ruins/Archive
    -> Surface Act 5 Endgame (1 descent, 1 ascent)."""
    if not has_caves:
        return queue
    pre_caves: list[dict[str, Any]] = []
    in_caves: list[dict[str, Any]] = []
    post_caves: list[dict[str, Any]] = []
    seen_caves = False
    for item in queue:
        sh = str(item.get("shard") or "master")
        sid = str(item.get("id") or "")
        if sh == "caves":
            seen_caves = True
            in_caves.append(item)
        elif not seen_caves or sid == "04_shadow_pieces_l1_to_l3":
            # Shadow Pieces earn the Shadow Heart on Surface right before Caves!
            pre_caves.append(item)
        else:
            post_caves.append(item)
    return pre_caves + in_caves + post_caves


def collect_error_logs(debugger, since_seq: int) -> list[str]:
    try:
        data = debugger.logs(since=since_seq, grep=ERROR_LOG_PATTERN)
    except Exception as exc:
        return [f"unable to verify logs: {exc}"]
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


def native_log_offsets(config, caves: bool):
    """The Lua timeline misses engine-only diagnostics such as stale handles."""
    paths = {"master": config.server_log(), "client": config.client_log()}
    if caves:
        paths["caves"] = config.caves_log()
    return {role: (path, path.stat().st_size if path.is_file() else 0)
            for role, path in paths.items()}


def native_log_errors(offsets):
    errors = []
    for role, (path, start) in offsets.items():
        try:
            with path.open("rb") as log:
                if log.seek(0, 2) < start:
                    errors.append(f"{role}: log truncated during suite")
                    start = 0
                log.seek(start)
                for raw in log:
                    line = raw.decode("utf-8", errors="replace").strip()
                    if re.search(ERROR_LOG_PATTERN, line):
                        errors.append(f"[{role}] {line}")
        except OSError as exc:
            errors.append(f"{role}: unable to check game log ({exc.strerror})")
    return errors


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
    caves_sess = sessions.get("caves")
    cli_sess = sessions.get("client")
    if not srv_sess or not srv_sess.get("alive"):
        print("ERROR: dst-debugger 'server' (Master) is not alive. Run `dstd up` first.", file=sys.stderr)
        return 2
    if not cli_sess or not cli_sess.get("alive"):
        print("ERROR: dst-debugger 'client' (Win64 Client) is not alive. Run `dstd up` first.", file=sys.stderr)
        return 2

    has_caves = bool(caves_sess and caves_sess.get("alive") and (caves_sess.get("state") or {}).get("phase") == "world")
    srv_info = probe_engine_info(debugger, "master")
    caves_info = probe_engine_info(debugger, "caves") if has_caves else {}
    cli_info = probe_engine_info(debugger, "client")

    if not srv_info.get("has_world"):
        print("ERROR: master server is not in a loaded world yet.", file=sys.stderr)
        return 2
    if not cli_info.get("has_player") or cli_info.get("screen") != "HUD":
        print(
            f"ERROR: Win64 client is not joined to the world HUD "
            f"(has_player={cli_info.get('has_player')}, screen={cli_info.get('screen')}).",
            file=sys.stderr,
        )
        return 2

    srv_sj = srv_info.get("starvejit_version")
    caves_sj = caves_info.get("starvejit_version") if has_caves else None
    cli_sj = cli_info.get("starvejit_version")
    print("=" * 114)
    print("StarveJIT DST Live Full-Gameplay & Story-Progression Test Suite (dst-debugger, Multi-Biome & Multi-Shard)")
    print("=" * 114)
    print(f"  Master : {srv_sj or 'Official ' + str(srv_info.get('lua_version'))}  (mjit={srv_info.get('starvejit_mjit')}, crashes={srv_info.get('crashes')})")
    if has_caves:
        print(f"  Caves  : {caves_sj or 'Official ' + str(caves_info.get('lua_version'))}  (mjit={caves_info.get('starvejit_mjit')}, crashes={caves_info.get('crashes')})  [ACTIVE - REAL SHARD MIGRATION]")
    else:
        print("  Caves  : not running (cave scenes will fall back to Master shard)")
    print(f"  Client : {cli_sj or 'Official ' + str(cli_info.get('lua_version'))}  (mjit={cli_info.get('starvejit_mjit')}, screen={cli_info.get('screen')}, prefab={cli_info.get('player_prefab')}, crashes={cli_info.get('crashes')})")
    print(f"  Scenes : {args.scenes_dir} ({len(scene_files)} file(s), filter={args.filter!r})")
    if args.screenshots:
        args.screenshots.mkdir(parents=True, exist_ok=True)
        print(f"  Shots  : {args.screenshots}")
    print("=" * 114)

    if not args.allow_official and (not srv_sj or not cli_sj or (has_caves and not caves_sj)):
        print(
            "ERROR: StarveJIT is not active on all running shards and client!\n"
            f"  master starvejit.version = {srv_sj!r}\n"
            f"  caves  starvejit.version = {caves_sj!r}\n"
            f"  client starvejit.version = {cli_sj!r}\n"
            "Pass --allow-official if you intentionally want to run against Official Lua 5.1.",
            file=sys.stderr,
        )
        return 2

    if args.layout:
        dstd_bin = args.dstd_dir / "dstd"
        if dstd_bin.exists():
            subprocess.run([str(dstd_bin), "layout"], check=False)

    # 2. Push harness.lua and every scene file into Master (and Caves when running).
    harness_src = args.harness.read_text(encoding="utf-8")
    target_roles = ["master", "caves"] if has_caves else ["master"]
    loaded_total = 0
    for role in target_roles:
        debugger.call(role, harness_src, timeout=15.0)
        debugger.call(role, "return rawget(_G, '_SJ_GAMEPLAY').reset()", timeout=10.0)
        role_total = 0
        for sf in scene_files:
            src = sf.read_text(encoding="utf-8")
            lua_call = (
                f"return rawget(_G, '_SJ_GAMEPLAY').load_source("
                f"{lua_quote(sf.name)}, {lua_quote(src)})"
            )
            res = debugger.call(role, lua_call, timeout=15.0)
            role_total += int(res[0]) if res and res[0] is not None else 0
        if role == "master":
            loaded_total = role_total

    queue_res = debugger.call(
        "master",
        f"return rawget(_G, '_SJ_GAMEPLAY').list_scenes({lua_quote(args.filter)})",
        timeout=10.0,
    )
    queue: list[dict[str, Any]] = queue_res[0] if queue_res and isinstance(queue_res[0], list) else []
    if not queue:
        print(f"ERROR: 0 scenes matched filter {args.filter!r} (loaded {loaded_total} scenes total).", file=sys.stderr)
        return 2

    queue = order_scenes_by_story_shard(queue, has_caves)
    current_shard = "caves" if status.get("shard") == "caves" else "master"

    print(f"Running {len(queue)} scene(s) live on {'Master + Caves' if has_caves else 'Master'} + Win64 Client...\n")
    print(f"{'#':>6} {'Result':<6} {'Shard':<6} {'Scene ID':<34} {'Wall':>6} {'Ticks':>6} {'CliEnt':>6} {'CliRate':>7} {'Crash':>7}  {'Location'}")
    print("-" * 114)

    # Per-scene checks miss failures on the other shard and during travel.
    logs_start = native_log_offsets(dbg_rig.config, has_caves)
    suite_mark = debugger.mark("sj_gameplay_start")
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
            want_shard = str(item.get("shard") or "master")
            exec_shard = "caves" if (want_shard == "caves" and has_caves) else "master"

            if exec_shard != current_shard:
                if not migrate_to_shard(debugger, exec_shard, timeout=45.0):
                    print(f"ERROR: failed to migrate live player to shard '{exec_shard}' before {sid}!", file=sys.stderr)
                    failed += 1
                    if args.stop_on_fail:
                        break
                    continue
                current_shard = exec_shard
            elif current_shard == "caves":
                set_client_cave_light(debugger, True)

            srv_c0, _, _ = probe_server_crashes(debugger, exec_shard)
            cli_start = time.monotonic()
            cli_pre = probe_client_live(debugger)
            cli_c0 = int(cli_pre.get("crashes") or 0)
            cli_tick0 = int(cli_pre.get("tick") or 0)
            mark_seq = debugger.mark(f"sj_gameplay_{sid}")

            t0 = time.monotonic()
            lua_err: str | None = None
            srv_res: dict[str, Any] = {}
            try:
                call_out = debugger.call(
                    exec_shard,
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
            snap_client_camera(debugger)

            # Live Win64 Client probe while scene entities are still visible on screen!
            cli_live: dict[str, Any] = {}
            cli_probe_err: str | None = None
            try:
                cli_live = probe_client_live(debugger)
            except Exception as exc:
                cli_probe_err = str(exc)

            cli_elapsed = time.monotonic() - cli_start

            # Optional live screenshot of the Win64 Client window.
            shot_path_str: str | None = None
            if args.screenshots is not None:
                shot_file = args.screenshots / f"{pos:02d}_{safe_filename(sid)}.jpg"
                try:
                    saved, _ = capture_game_window(dbg_rig, width=1280, path=shot_file)
                    shot_path_str = str(saved)
                except (SystemExit, Exception) as exc:
                    print(f"       [WARN] screenshot failed for {sid}: {exc}")

            # Clean up arena, preserve real world landmarks, reset player in place.
            cleanup_err: str | None = None
            try:
                debugger.call(exec_shard, "return rawget(_G, '_SJ_GAMEPLAY').cleanup_scene()", timeout=30.0)
            except Exception as exc:
                cleanup_err = str(exc)

            # Post-cleanup crash & client health verification.
            srv_c1, srv_last_crash, _ = probe_server_crashes(debugger, exec_shard)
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
            cli_tps = (cli_tick1 - cli_tick0) / cli_elapsed if cli_elapsed > 0.05 and cli_tick1 >= cli_tick0 else 0.0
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
            for label, sample in (("live", cli_live), ("post", cli_post)):
                for field in ("player_link", "inventory_link"):
                    if not sample.get(field):
                        reasons.append(f"{label}: missing {field}")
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
            rate_str = f"{cli_fps:.0f}fps" if isinstance(cli_fps, (int, float)) and cli_fps > 0 else f"{cli_tps:.1f}tps"
            status_lbl = "PASS" if ok else "FAIL"
            idx_lbl = f"[{pos}/{len(queue)}]"
            loc_lbl = str(srv_res.get("location_label") or item.get("location_label") or "")
            shard_lbl = exec_shard.upper()
            print(
                f"{idx_lbl:>6} {status_lbl:<6} {shard_lbl:<6} {sid:<34} {wall_s:5.2f}s {ticks:6d} "
                f"{cli_ents:6d} {rate_str:>7} {srv_crash_delta:>3}/{cli_crash_delta:<3}  {loc_lbl}",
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
                "shard": exec_shard,
                "location": loc_lbl,
                "arena_x": srv_res.get("arena_x"),
                "arena_z": srv_res.get("arena_z"),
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
        # Always leave every shard clean, remove client cave light, and restore dbg.keep.
        set_client_cave_light(debugger, False)
        for role in target_roles:
            try:
                debugger.call(
                    role,
                    "local g = rawget(_G, '_SJ_GAMEPLAY'); if g ~= nil then g.cleanup_scene() end; return true",
                    timeout=15.0,
                )
            except Exception:
                pass
        if current_shard == "caves":
            try:
                migrate_to_shard(debugger, "master", timeout=35.0)
            except Exception:
                pass

    suite_errors = collect_error_logs(debugger, suite_mark)
    suite_errors.extend(native_log_errors(logs_start))
    if suite_errors:
        print(f"Suite-wide errors (including migration and inactive shards): {len(suite_errors)}")
        for line in suite_errors[:5]:
            print(f"  {line}")
    total_wall = time.monotonic() - suite_t0
    print("-" * 114)
    print(
        f"SUMMARY: passed={passed}  failed={failed}  total={len(results)}  "
        f"wall={total_wall:.2f}s  scene crashes(S/C)={total_srv_crashes}/{total_cli_crashes}  suite error lines={len(suite_errors)}"
    )
    print("=" * 114)

    report = {
        "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "server_engine": srv_info,
        "caves_engine": caves_info,
        "suite_errors": suite_errors,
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

    return 0 if (failed == 0 and passed > 0 and not suite_errors) else 1


if __name__ == "__main__":
    raise SystemExit(main())
