#!/usr/bin/env python3
"""Check callbacks, cross-shard inventory saves, and pre-shutdown stock reload on Linux or Win64 DST."""

from __future__ import annotations

import argparse
from contextlib import ExitStack, contextmanager
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))
if str(ROOT / "tools") not in sys.path:
    sys.path.insert(0, str(ROOT / "tools"))

from oracle_run import find_linux_dst_dir  # noqa: E402
import run_768513_probes as probes  # noqa: E402
from staging import (  # noqa: E402
    DEDICATED_EXE,
    IS_WIN,
    build_server_env,
    free_udp_port,
    lan_ports,
    lua_quote,
    resolve_and_verify_dst_root,
    stage_dedicated_server,
    verify_clean_shutdown,
    verify_linux_injection_banner,
    verify_runtime_identity,
    verify_win64_injection_log,
)
from tools.dst_build.schema import get_supported_build_ids  # noqa: E402

SHARDS = ("Master", "Caves")


def prepare(work: Path) -> Path:
    cluster = work / "DoNotStarveTogether/Parity"
    cluster.mkdir(parents=True)
    (cluster / "cluster.ini").write_text(
        f"""[GAMEPLAY]
game_mode = survival
max_players = 4
pause_when_empty = false
[NETWORK]
cluster_name = StarveJITParity
offline_cluster = true
lan_only_cluster = true
cluster_password = {secrets.token_hex(12)}
[MISC]
console_enabled = true
[SHARD]
shard_enabled = true
bind_ip = 127.0.0.1
master_ip = 127.0.0.1
master_port = {free_udp_port()}
cluster_key = {secrets.token_hex(12)}
""",
        encoding="utf-8",
    )
    ports = lan_ports()
    for i, name in enumerate(SHARDS, 1):
        shard = cluster / name
        shard.mkdir()
        (shard / "server.ini").write_text(
            f"""[NETWORK]
server_port = {next(ports)}
[SHARD]
is_master = {str(i == 1).lower()}
name = {name}
id = {i}
[STEAM]
master_server_port = {free_udp_port()}
authentication_port = {free_udp_port()}
""",
            encoding="utf-8",
        )
        preset = "SURVIVAL_TOGETHER" if i == 1 else "DST_CAVE"
        (shard / "worldgenoverride.lua").write_text(
            f'return {{override_enabled=true,worldgen_preset="{preset}",'
            f'settings_preset="{preset}",overrides={{world_size="small"}}}}\n',
            encoding="utf-8",
        )
    return cluster


class Server:
    def __init__(self, proc: subprocess.Popen, log, name: str):
        self.proc, self.log, self.name = proc, log, name

    def send(self, command: str) -> None:
        self.proc.stdin.write((command + "\n").encode("utf-8"))
        self.proc.stdin.flush()

    def wait(self, marker: str, timeout: float = 20) -> str:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            pos = self.log.tell()
            line = self.log.readline()
            if not line.endswith(b"\n"):
                if self.proc.poll() is not None:
                    raise RuntimeError(f"{self.name} exited with {self.proc.returncode} before {marker}")
                self.log.seek(pos)
                time.sleep(0.05)
                continue
            text = line.decode("utf-8", errors="replace").strip()
            if "RemoteCommandInput:" in text:
                continue
            if any(
                e in text
                for e in (
                    "Server failed to start!",
                    "LUA ERROR",
                    "cannot open @",
                    "Error loading Lua",
                    "Stale Component Reference",
                )
            ):
                raise RuntimeError(f"{self.name} {text}")
            if "[PARITY]" in text:
                print(self.name, text, flush=True)
            if marker in text:
                return text.split(marker, 1)[1].strip()
        raise TimeoutError(f"{self.name} waiting for {marker}")

    def chests(self, create: bool) -> int:
        self.send(f"ParityChest({str(create).lower()})")
        return int(self.wait("[PARITY] chests "))


@contextmanager
def server(stage: Path, work: Path, name: str, stock: bool, build_id: str):
    sj_log = work / f"{name}_starvejit_dst.log"
    env = build_server_env(work, stock=stock, jit=True, win_log_path=sj_log)
    if not stock:
        # Probes leave these options unset. Shard tests cover launchers
        # that explicitly write the documented defaults instead.
        env.update(STARVEJIT_DST_DISABLE="0", STARVEJIT_DST_AUTO_GC="0", STARVEJIT_DST_DEBUG="0")
    exe_cmd = str(stage / "bin64" / DEDICATED_EXE) if IS_WIN else ("./" + DEDICATED_EXE)
    cmd = [
        exe_cmd,
        "-persistent_storage_root",
        str(work),
        "-conf_dir",
        "DoNotStarveTogether",
        "-cluster",
        "Parity",
        "-shard",
        name,
        "-bind_ip",
        "127.0.0.1",
        "-offline",
        "-skip_update_server_mods",
    ]
    path = work / (name + ".log")
    print("Starting", name, "stock" if stock else "StarveJIT", flush=True)
    with path.open("xb") as out, path.open("rb") as log:
        p = subprocess.Popen(
            cmd,
            cwd=stage / "bin64",
            env=env,
            stdin=subprocess.PIPE,
            stdout=out,
            stderr=subprocess.STDOUT,
        )
        s = Server(p, log, name)
        try:
            if not stock and not IS_WIN:
                inj = "[StarveJIT] Injected into DST " + s.wait("[StarveJIT] Injected into DST", 30)
                verify_linux_injection_banner(inj, build_id, jit=True)
            s.wait("Telling Client our new session identifier:", 180)
            s.send('print("[PARITY] runtime "..type(rawget(_G,"starvejit")))')
            verify_runtime_identity(s.wait("[PARITY] runtime "), stock=stock, label=name)
            yield s
        finally:
            if p.poll() is None:
                try:
                    s.send("c_shutdown(false)")
                except BrokenPipeError:
                    pass
            try:
                p.wait(timeout=15)
            except subprocess.TimeoutExpired:
                p.terminate()
                try:
                    p.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait(timeout=5)
            p.stdin.close()
        runtime = "stock" if stock else "StarveJIT"
        verify_clean_shutdown(p.returncode, path.read_text("utf-8", "replace"), label=f"{runtime} {name}")
        if not stock and IS_WIN:
            verify_win64_injection_log(sj_log.read_text("utf-8", "replace"), build_id=build_id, jit=True, label=name)


@contextmanager
def pair(stage: Path, work: Path, stock: bool, build_id: str):
    with ExitStack() as stack:
        master, caves = [stack.enter_context(server(stage, work, name, stock, build_id)) for name in SHARDS]
        master.wait("World 2(Caves) is now connected")
        caves.wait("secondary shard LUA is now ready!")
        for shard in (master, caves):
            shard.send(f'dofile({lua_quote(str(HERE / "shards.lua"))})')
        for shard in (master, caves):
            shard.wait("[PARITY] linked")
        yield master, caves


def run(stage: Path, stock: bool, build_id: str) -> None:
    current, reload = stage / "run", stage / "reload"
    source, frozen = prepare(current), prepare(reload)
    with pair(stage, current, stock, build_id) as shards:
        master = shards[0]
        master.send(f'dofile({lua_quote(str(HERE / "entities.lua"))})')
        master.wait("[PARITY] entities passed", 40)
        for season in ("autumn", "winter", "spring", "summer", "autumn", "winter"):
            for shard in shards:
                shard.send(f'ParitySeason("{season}")')
            master_days, caves_days = [s.wait(f"[PARITY] season {season} ") for s in shards]
            if master_days != caves_days:
                raise RuntimeError(f"{season} remaining days differ: Master={master_days}, Caves={caves_days}")
        counts = [s.chests(True) for s in shards]
        for step in (1, 2, 3):
            for s in shards:
                s.send(f"ParityInventory({step})")
            for s in shards:
                s.wait(f"[PARITY] prepared {step}")
            master.send(f"ParityStep({step})")
            for s in shards:
                s.wait("Serializing world: session/")
            for s in shards:
                s.send(f"ParityCheck({step})")
            for s in shards:
                s.wait(f"[PARITY] step {step} passed")
        positions = [s.wait("[PARITY] inventory ") for s in shards]
        # Shutdown writes its own save and would hide a missed secondary save.
        for name in SHARDS:
            shutil.copytree(source / name / "save", frozen / name / "save")
    if IS_WIN and (stage / "bin64/dbghelp.dll").exists():
        (stage / "bin64/dbghelp.dll").unlink()
    with pair(stage, reload, True, build_id) as shards:
        actual = [s.chests(False) for s in shards]
        if actual != counts:
            raise RuntimeError(f"Stock reload changed Master/Caves chest counts {counts} -> {actual}")
        loaded = [s.wait("[PARITY] inventory ") for s in shards]
        if loaded != positions:
            raise RuntimeError(f"Chest positions changed on reload {positions} -> {loaded}")
    print("PASS  Stock reloaded both shard inventories, slot positions, stacks, axe uses and world positions")


def check_shards(game: Path, libs: Path, stock: bool, build_id: str) -> None:
    with tempfile.TemporaryDirectory(prefix="sj-parity-") as tmp:
        stage = Path(tmp).resolve()
        stage_dedicated_server(game, stage, libs_dir=libs, stock=stock)
        run(stage, stock, build_id)


def check_release(parent: Path, libs: Path, output: Path) -> None:
    """Run the same profile set as the package, using a fresh save for each control."""
    games = {}
    for build_id in get_supported_build_ids(ROOT):
        game, bundle, exe_sha, scripts_sha = resolve_and_verify_dst_root(parent / build_id)
        if bundle.build_id != build_id:
            raise RuntimeError(f"Expected DST {build_id} under {parent}, found {bundle.build_id}")
        games[build_id] = (game, bundle, exe_sha, scripts_sha)
    output.mkdir(parents=True, exist_ok=False)
    failures = []
    for build_id, (game, bundle, exe_sha, scripts_sha) in games.items():
        print(f"=== Dedicated server parity for DST {build_id} ===", flush=True)
        for check in ("probes", "stock shards", "accelerated shards"):
            try:
                if check == "probes":
                    probes.compare_modes(game, bundle, exe_sha, scripts_sha, libs,
                                         output=output / f"{build_id}.json", with_luna_control=not IS_WIN)
                else:
                    check_shards(game, libs, check == "stock shards", build_id)
            except (RuntimeError, TimeoutError, ValueError) as exc:
                # A failed stock exit still fails the suite. Keep independent
                # controls and builds running so their evidence is available.
                failures.append(f"{build_id} {check}")
                print(f"FAIL  DST {build_id} {check}: {exc}", file=sys.stderr, flush=True)
            else:
                print(f"PASS  DST {build_id} {check}", flush=True)
    if failures:
        raise RuntimeError("Failed release checks: " + ", ".join(failures))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dst-dir", type=Path, help="Game root, bin64, or parent of version directories with --matrix")
    parser.add_argument("--libs", type=Path, default=ROOT / "lib")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--stock", action="store_true", help="Run the same checks entirely in stock DST")
    group.add_argument("--matrix", type=Path, metavar="NEW_DIR",
                       help="Run probes and both shard controls per supported build. Save recordings in NEW_DIR")
    args = parser.parse_args()
    if args.matrix is not None:
        if args.dst_dir is None:
            parser.error("--matrix requires --dst-dir with one game directory per build ID")
        if args.matrix.exists():
            parser.error(f"Use a new output directory for the matrix: {args.matrix}")
        check_release(args.dst_dir, args.libs.resolve(), args.matrix)
        return 0
    if IS_WIN and not args.dst_dir:
        parser.error("--dst-dir is required on Windows")
    raw_dir = args.dst_dir if IS_WIN else find_linux_dst_dir(args.dst_dir).resolve().parent
    game, bundle, _, _ = resolve_and_verify_dst_root(raw_dir)
    check_shards(game, args.libs.resolve(), args.stock, bundle.build_id)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
