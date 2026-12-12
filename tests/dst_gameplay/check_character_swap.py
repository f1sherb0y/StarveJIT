"""Exercise real character respawns on a disposable, already joined, dedicated test world."""
from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

from run_gameplay_suite import (
    DEFAULT_DSTD_DIR, capture_game_window, load_dstd_modules, lua_quote, native_log_errors,
    native_log_offsets, probe_client_live, safe_filename,
)


def check(debugger, rig, characters: list[str], out: Path) -> None:
    state = debugger.status()
    if not state.get("joined") or state.get("hosting") or state.get("shard") != "server":
        raise RuntimeError("Join the dedicated test world's surface before starting")
    if not debugger.server("return #AllPlayers == 1 and dbg.player() ~= nil"):
        raise RuntimeError("Use a disposable single-player test session")
    initial = probe_client_live(debugger)
    original = initial["character"]
    if initial["crashes"] or not initial["player_link"] or not initial["inventory_link"]:
        raise RuntimeError("Start with a clean client and a fully replicated player")
    for name in characters:
        if not debugger.server(f"return Prefabs[{lua_quote(name)}] ~= nil"):
            raise ValueError(f"Unknown prefab {name}")
    out.mkdir(parents=True, exist_ok=True)
    results = []
    try:
        for name in [*characters, original]:
            if debugger.server("return dbg.player().prefab") == name:
                continue
            offsets = native_log_offsets(rig.config, False)
            old_guid = debugger.client("return ThePlayer.GUID")
            ready, _, _ = debugger.wait(
                "server", "dbg.player().player_classified.iscontrollerenabled:value()", timeout=10)
            if not ready:
                raise TimeoutError("Portal animation did not finish")
            debugger.want(character=name)
            debugger.server("c_despawn(dbg.player()) return true")
            ready, _, _ = debugger.wait(
                "client", f"ThePlayer ~= nil and ThePlayer.GUID ~= {int(old_guid)} "
                f"and ThePlayer.prefab == {lua_quote(name)} and ThePlayer:GetTimeAlive() >= 4", timeout=45)
            if not ready:
                raise TimeoutError(f"Client never respawned as {name}")
            # Check after the portal fade. A recovered error may leave a working HUD
            # with a missing classified even if the world and character look valid.
            time.sleep(0.5)
            sample = probe_client_live(debugger)
            server = debugger.server("local p=dbg.player() return {name=p.prefab, "
                                     "link=p.player_classified~=nil, crashes=dbg.crashes or 0}")
            errors = native_log_errors(offsets)
            sample.update(server=server, expected=name, errors=errors)
            sample["ok"] = (not errors and not sample["crashes"] and not server["crashes"]
                            and sample["character"] == server["name"] == name and server["link"]
                            and sample["screen"] == "HUD" and sample["player_link"] and sample["inventory_link"])
            results.append(sample)
            (out / "results.json").write_text(json.dumps(results, indent=2) + "\n")
            capture_game_window(rig, 1280, out / f"{len(results):02d}-{safe_filename(name)}.jpg")
            print(f"{name}  tick {sample['tick']}  links {sample['player_link']}/{sample['inventory_link']}"
                  f"  errors {len(errors)}  crashes {sample['crashes']}", flush=True)
            if not sample["ok"]:
                raise RuntimeError(f"Broken respawn, see {out}")
        if not results:
            raise ValueError("Specify a different character to exercise a respawn")
    finally:
        debugger.want(character=original)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("characters", nargs="+")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--dstd-dir", type=Path, default=DEFAULT_DSTD_DIR)
    args = parser.parse_args()
    api, rig = load_dstd_modules(args.dstd_dir)
    check(api.Debugger(), rig, args.characters, args.out.resolve())
