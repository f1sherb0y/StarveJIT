"""Shared dedicated-server staging and python -O-safe runtime/log/shutdown gates for DST parity suites."""

from __future__ import annotations

import hashlib
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
from typing import Dict, Iterable, Iterator, Optional, Sequence, Tuple

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.dst_build.schema import BuildBundle, get_supported_build_ids, load_build  # noqa: E402

IS_WIN = os.name == "nt"
DEDICATED_EXE = (
    "dontstarve_dedicated_server_nullrenderer_x64.exe"
    if IS_WIN
    else "dontstarve_dedicated_server_nullrenderer_x64"
)


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def free_udp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def lan_ports() -> Iterator[int]:
    """Yield unbound UDP ports within DST's offline LAN advertisement range [10998, 11018]."""
    for port in range(11018, 10997, -1):
        ok = True
        for host in ("0.0.0.0", "127.0.0.1"):
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
                try:
                    s.bind((host, port))
                except OSError:
                    ok = False
                    break
        if ok:
            yield port
    raise RuntimeError("No free LAN UDP port in [10998, 11018]")


def free_lan_port() -> int:
    return next(lan_ports())


def lua_quote(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def resolve_and_verify_dst_root(
    dst_dir: Path,
    repo: Path = ROOT,
    verify_hashes: bool = True,
) -> Tuple[Path, BuildBundle, str, str]:
    """
    Resolve a DST Dedicated Server root directory and validate `version.txt`
    (and optionally executable + scripts.zip SHA-256) against authoritative
    `dst/builds/<version>/build.json`.
    Returns `(game_root, bundle, exe_sha256, scripts_sha256)`.
    """
    cand = dst_dir.resolve()
    game = cand.parent if cand.name.lower() == "bin64" else cand
    ver_file = game / "version.txt"
    if not ver_file.is_file():
        raise RuntimeError(f"Missing version.txt in {game}")
    build_id = ver_file.read_text(encoding="utf-8").strip()
    supported = get_supported_build_ids(repo)
    if build_id not in supported:
        raise RuntimeError(f"Unsupported DST build {build_id!r} in {ver_file}, expected one of {supported}")
    bundle = load_build(build_id, repo=repo, require_bindings=False)

    exe_path = game / "bin64" / DEDICATED_EXE
    if not exe_path.is_file():
        raise RuntimeError(f"Missing dedicated server executable: {exe_path}")
    scripts_path = game / "data/databundles/scripts.zip"
    if not scripts_path.is_file():
        raise RuntimeError(f"Missing scripts bundle: {scripts_path}")

    exe_sha = sha256_file(exe_path)
    scripts_sha = sha256_file(scripts_path)
    if verify_hashes:
        role = "windows_server" if IS_WIN else "linux_server"
        rm = bundle.role_meta(role)
        allowed_exes = {rm["sha256"].lower(), *(x.lower() for x in rm.get("alt_sha256", ()))}
        if exe_sha.lower() not in allowed_exes:
            raise RuntimeError(
                f"Dedicated server SHA-256 mismatch for {role} Build {build_id}: "
                f"expected {rm['sha256']}, observed {exe_sha}"
            )
        allowed_scripts = set(bundle.meta["scripts_bundles"]["scripts_zip_sha256"])
        if scripts_sha not in allowed_scripts:
            raise RuntimeError(
                f"Unknown scripts.zip SHA-256 for Build {build_id}: {scripts_sha}"
            )
    return game, bundle, exe_sha, scripts_sha


def stage_dedicated_server(
    dst_root: Path,
    stage_dir: Path,
    libs_dir: Optional[Path] = None,
    stock: bool = False,
) -> Path:
    """Stage an isolated disposable dedicated server copy and return its executable path."""
    stage_dir.mkdir(parents=True, exist_ok=True)
    (stage_dir / "mods").mkdir(exist_ok=True)
    if IS_WIN:
        shutil.copytree(dst_root / "bin64", stage_dir / "bin64")
        staged_dll = stage_dir / "bin64/dbghelp.dll"
        if staged_dll.exists():
            staged_dll.unlink()
        shutil.copy2(dst_root / "version.txt", stage_dir / "version.txt")
        try:
            os.symlink(dst_root / "data", stage_dir / "data", target_is_directory=True)
        except OSError:
            subprocess.check_call(
                ["cmd", "/c", "mklink", "/J", str(stage_dir / "data"), str(dst_root / "data")],
                stdout=subprocess.DEVNULL,
            )
        if not stock:
            if libs_dir is None:
                raise RuntimeError("libs_dir is required when staging Win64 StarveJIT")
            shutil.copy2(libs_dir / "win64/dbghelp.dll", staged_dll)
    else:
        # DST changes directory to data and looks for ../mods from there.
        # On Linux a symlink to data would expose the installed game's mods.
        data = stage_dir / "data"
        data.mkdir()
        for entry in (dst_root / "data").resolve().iterdir():
            (data / entry.name).symlink_to(entry)
        for part in ("bin64", "linux64"):
            shutil.copytree(dst_root / part, stage_dir / part)
        for part in ("libsteamwebrtc.so", "steamclient.so", "version.txt"):
            if (dst_root / part).exists():
                shutil.copy2(dst_root / part, stage_dir / part)
        if not stock:
            if libs_dir is None:
                raise RuntimeError("libs_dir is required when staging Linux StarveJIT")
            for name in ("libstarvejit.so", "libstarvejit_dst.so"):
                shutil.copy2(libs_dir / name, stage_dir / "bin64" / name)
    return stage_dir / "bin64" / DEDICATED_EXE


def build_server_env(
    work_dir: Path,
    stock: bool,
    jit: bool = True,
    disable_vars: Sequence[str] = (),
    win_log_path: Optional[Path] = None,
) -> Dict[str, str]:
    env = {
        k: v
        for k, v in os.environ.items()
        if not k.startswith(("STARVEJIT", "LD_PRELOAD", "LUA_", "LUAJIT", "SENTRY_"))
    }
    env["STARVEJIT_REPORTS"] = "0"
    if not IS_WIN:
        env["HOME"] = str(work_dir)
    if not stock:
        for opt in disable_vars:
            env[opt] = "0"
        env["STARVEJIT_DST_JIT"] = "1" if jit else "0"
        env["STARVEJIT_MJIT"] = "1" if jit else "0"
        if IS_WIN:
            if win_log_path is None:
                win_log_path = work_dir / "starvejit_dst.log"
            env["STARVEJIT_DST_LOG"] = str(win_log_path)
        else:
            env["LD_PRELOAD"] = "./libstarvejit_dst.so"
    return env


def verify_linux_injection_banner(banner_line: str, build_id: str, jit: bool) -> None:
    expected_jit = "JIT=ON" if jit else "JIT=OFF"
    if "[StarveJIT] Injected into DST" not in banner_line:
        raise RuntimeError(f"Missing Linux StarveJIT injection banner: {banner_line!r}")
    if f"build {build_id}" not in banner_line:
        raise RuntimeError(f"Expected build {build_id} in Linux injection banner: {banner_line!r}")
    if expected_jit not in banner_line:
        raise RuntimeError(f"Expected {expected_jit} in Linux injection banner: {banner_line!r}")


def verify_runtime_identity(runtime_type: str, stock: bool, label: str = "server") -> None:
    expected = "nil" if stock else "table"
    if runtime_type != expected:
        raise RuntimeError(
            f"{label} started with wrong runtime (_G.starvejit type={runtime_type!r}, expected {expected!r})"
        )


def verify_runtime_mode(observed_mode: str, expected_mode: str, label: str = "server") -> None:
    if observed_mode != expected_mode:
        raise RuntimeError(f"{label} ran in mode {observed_mode!r}, expected {expected_mode!r}")


def verify_win64_injection_log(
    sj_win_log: str,
    build_id: str,
    jit: bool,
    require_full_engine: bool = True,
    label: str = "Win64 server",
) -> None:
    if not sj_win_log or not sj_win_log.strip():
        raise RuntimeError(f"{label} produced missing or empty starvejit_dst.log")
    expected_jit = "JIT=ON" if jit else "JIT=OFF"
    required: Tuple[str, ...] = (
        "Injected into DST Dedicated Server",
        f"build {build_id}",
        expected_jit,
    )
    if require_full_engine:
        required += ("LunaThunk=33/33", "registered 252/")
    missing = [m for m in required if m not in sj_win_log]
    if missing:
        raise RuntimeError(f"{label} starvejit_dst.log missing required markers {missing!r}:\n{sj_win_log}")
    if "SKIP" in sj_win_log:
        raise RuntimeError(f"{label} starvejit_dst.log contains unexpected SKIP:\n{sj_win_log}")
    if "failed" in sj_win_log.lower():
        raise RuntimeError(f"{label} starvejit_dst.log contains hook failure:\n{sj_win_log}")
    # The executable's exit callback must run once, even after Lua resets.
    exits = re.findall(
        r"^\[StarveJIT pid=\d+\] Steam game server at exit: (already closed|closed remaining connection)\r?$",
        sj_win_log, re.MULTILINE,
    )
    if len(exits) != 1:
        raise RuntimeError(f"{label} expected one Steam game server exit callback, observed {len(exits)}")


def verify_clean_shutdown(returncode: Optional[int], full_log: str, label: str = "server") -> None:
    if "Engine opt skipped" in full_log:
        skipped = [ln.strip() for ln in full_log.splitlines() if "Engine opt skipped" in ln]
        raise RuntimeError(f"{label} skipped Linux engine hooks: {skipped[:10]}")
    if returncode != 0 or not re.search(r"^\[\d+:\d+:\d+\]: Shutting down[ \t]*\r?$", full_log, re.MULTILINE):
        markers = [
            line.split("]: ", 1)[-1][:125]
            for line in full_log.splitlines()
            if any(
                w in line
                for w in (
                    "Shutting down",
                    "shutdown",
                    "Shutdown",
                    "Shutting Down",
                    "unload",
                    "Deallocating",
                    "Clean up",
                    "CleanUp",
                    "Freed",
                    "Unloading",
                    "Segmentation fault",
                    "ALL_DONE",
                )
            )
            and not re.search(r"password|auth|cookie|token|secret|dsn|@|https?", line, re.I)
        ]
        raise RuntimeError(
            f"{label} unclean shutdown (rc={returncode}), last markers {markers[-10:]}"
        )
