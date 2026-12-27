#!/usr/bin/env python3
"""Regression test for out-of-tree isolated parallel Linux + Win64 builds.

Verifies:
  1. Single-invocation `make -j4 dst dst-win64` from `make clean` builds Linux
     and Win64 concurrently under `build/vm/{linux,win64}` without ever writing
     `.o`/`.a`/`.so`/`.exe`/`.target`/internal headers/temp files inside `vm/src/`
     (sampled continuously at 20 ms intervals during the build), while keeping
     `git status --short` 100% empty.
  2. Two independent `make -j2 dst` and `make -j2 dst-win64` processes started
     at the exact same instant from `make clean` succeed race-free, and
     `make clean` leaves `git status --short --ignored` 100% empty.
  3. Built Linux binaries satisfy `<= GLIBC_2.29`, Win64 PE64 binaries have 0
     MinGW runtime DLL imports, both multi-build DST libraries pass runtime
     profile checks, standalone `-Ivm/src` C-API callers compile for Linux and
     Win64, and `bin/starvejit`, `lib/libstarvejit_dst.so`, and headless-Wine
     `bin/starvejit.exe` execute cleanly.
  4. Standalone backward-compatible `make -C vm/src` (default `BUILD_DIR=.`)
     still works and cleans cleanly.
"""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time

os.environ["STARVEJIT_REPORTS"] = "0"

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tests.dst.check_release_packages import check_linux_elf_abi  # noqa: E402
from tools.dst_build.pe_elf import ELF64Image, PE64Image  # noqa: E402
from tools.dst_build.verify_all import verify_runtime_profiles  # noqa: E402

FORBIDDEN_MINGW_DLL_PREFIXES = (
    "libwinpthread",
    "libgcc_s",
    "libstdc++",
    "libssp",
    "libgomp",
)


def _check_pe64_no_mingw_dlls(path: Path, label: str) -> None:
    pe = PE64Image(path)
    dlls = sorted({entry[0].lower() for entry in pe.iat_map().values()})
    assert dlls, f"{label}: expected non-empty Win32 DLL import table"
    bad = [d for d in dlls if d.startswith(FORBIDDEN_MINGW_DLL_PREFIXES)]
    assert not bad, f"{label}: forbidden MinGW runtime DLL imports: {bad} (all={dlls})"


def _headless_wine_env() -> dict[str, str]:
    env = os.environ.copy()
    env["STARVEJIT_REPORTS"] = "0"
    env["WINEDEBUG"] = "-all"
    env["DISPLAY"] = ""
    env["WAYLAND_DISPLAY"] = ""
    env.pop("WAYLAND_SOCKET", None)
    env["WINEDLLOVERRIDES"] = "mscoree=;mshtml="
    return env


def _find_optional_wine() -> str | None:
    candidates = [
        os.environ.get("STARVEJIT_WINE"),
        shutil.which("wine64"),
        shutil.which("wine"),
    ]
    for sr in (
        Path.home() / ".local/share/Steam",
        Path.home() / ".steam/steam",
        Path.home() / ".var/app/com.valvesoftware.Steam/.local/share/Steam",
    ):
        for proton in ("Proton - Experimental", "Proton 9.0 (Beta)", "Proton 9.0", "Proton 8.0"):
            for wb in ("wine64", "wine"):
                candidates.append(str(sr / "steamapps/common" / proton / "files/bin" / wb))
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    return None


def _run(cmd: list[str], *, cwd: Path, env: dict[str, str] | None = None, timeout: int = 240) -> str:
    run_env = os.environ.copy() if env is None else dict(env)
    run_env["STARVEJIT_REPORTS"] = "0"
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as out, \
            tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as err:
        res = subprocess.run(cmd, cwd=cwd, env=run_env, stdout=out, stderr=err, timeout=timeout)
        out.seek(0)
        err.seek(0)
        stdout = out.read()
        stderr = err.read()
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}) in {cwd}: {' '.join(cmd)}\n"
            f"STDOUT:\n{stdout}\nSTDERR:\n{stderr}"
        )
    return stdout


def _stage_isolated_repo(dst: Path) -> set[str]:
    res = subprocess.run(
        ["git", "ls-files", "-z"],
        cwd=ROOT,
        capture_output=True,
        check=True,
    )
    tracked = [raw.decode("utf-8") for raw in res.stdout.split(b"\0") if raw]
    for rel in tracked:
        src_p = ROOT / rel
        if not src_p.is_file():
            continue
        out_p = dst / rel
        out_p.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_p, out_p, follow_symlinks=False)

    relver = subprocess.run(
        ["git", "show", "-s", "--format=%ct"],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    _run(["git", "init", "-q"], cwd=dst)
    _run(["git", "config", "user.email", "test@starvejit.local"], cwd=dst)
    _run(["git", "config", "user.name", "StarveJIT Test"], cwd=dst)
    _run(["git", "add", "-A"], cwd=dst)
    commit_env = dict(
        os.environ,
        GIT_AUTHOR_DATE=f"{relver} +0000",
        GIT_COMMITTER_DATE=f"{relver} +0000",
    )
    _run(["git", "commit", "-qm", "isolated parallel build snapshot"], cwd=dst, env=commit_env)
    vm_tracked = {
        rel[len("vm/src/") :]
        for rel in tracked
        if rel.startswith("vm/src/") and (dst / rel).is_file()
    }
    return vm_tracked


def _scan_vm_src_violations(repo: Path, vm_tracked: set[str]) -> list[str]:
    vm_src = repo / "vm/src"
    bad = []
    for p in vm_src.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(vm_src).as_posix()
        if rel in vm_tracked or rel == "luajit.h":
            continue
        bad.append(rel)
    return sorted(bad)


def _run_with_vm_watcher(cmds: list[list[str]], repo: Path, vm_tracked: set[str]) -> None:
    observed_violations: set[str] = set()
    stop_ev = threading.Event()

    def watcher() -> None:
        while not stop_ev.is_set():
            for rel in _scan_vm_src_violations(repo, vm_tracked):
                observed_violations.add(rel)
            time.sleep(0.02)

    th = threading.Thread(target=watcher, daemon=True)
    th.start()
    procs = []
    out_files = []
    try:
        env = dict(os.environ, STARVEJIT_REPORTS="0")
        for cmd in cmds:
            f_out = tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace")
            f_err = tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace")
            out_files.append((cmd, f_out, f_err))
            procs.append(subprocess.Popen(cmd, cwd=repo, env=env, stdout=f_out, stderr=f_err))
        for p in procs:
            p.wait(timeout=300)
    finally:
        stop_ev.set()
        th.join(timeout=5)
        results = []
        for (cmd, f_out, f_err), p in zip(out_files, procs):
            f_out.seek(0)
            f_err.seek(0)
            results.append((cmd, p.returncode, f_out.read(), f_err.read()))
            f_out.close()
            f_err.close()

    for cmd, rc, stdout, stderr in results:
        if rc != 0:
            raise AssertionError(
                f"Concurrent build failed (rc={rc}): {' '.join(cmd)}\n"
                f"STDOUT:\n{stdout}\nSTDERR:\n{stderr}"
            )
    observed_violations.update(_scan_vm_src_violations(repo, vm_tracked))
    assert not observed_violations, (
        f"Build leaked artifacts/temp files into vm/src/: {sorted(observed_violations)}"
    )


def _verify_built_outputs(repo: Path) -> None:
    status = _run(["git", "status", "--short"], cwd=repo).strip()
    assert status == "", f"Expected clean git status --short, got:\n{status}"

    for target, expected in (
        ("linux", ("host/minilua", "host/buildvm", "lj_bcdef.h", "lj_ffdef.h",
                   "lj_libdef.h", "lj_recdef.h", "lj_folddef.h", "luajit.h",
                   "luajit_relver.txt", "jit/vmdef.lua", "libluajit.a",
                   "libluajit.so", "libsj_glibc_compat.a", "luajit")),
        ("win64", ("host/minilua", "host/buildvm", "lj_bcdef.h", "lj_ffdef.h",
                   "lj_libdef.h", "lj_recdef.h", "lj_folddef.h", "luajit.h",
                   "luajit_relver.txt", "jit/vmdef.lua", "libluajit.a",
                   "luajit.exe")),
    ):
        bdir = repo / "build/vm" / target
        for rel in expected:
            assert (bdir / rel).is_file(), f"Missing out-of-tree artifact build/vm/{target}/{rel}"

    h_lin = (repo / "build/vm/linux/luajit.h").read_bytes()
    h_win = (repo / "build/vm/win64/luajit.h").read_bytes()
    h_src = (repo / "vm/src/luajit.h").read_bytes()
    assert h_lin == h_win == h_src, "luajit.h mismatch across linux, win64, and staged vm/src/luajit.h"
    assert b"ROLLING" not in h_src, "luajit.h failed to resolve git commit timestamp"

    # 1. Linux ELF ABI <= GLIBC_2.29
    for rel in (
        "bin/starvejit",
        "lib/libstarvejit.so",
        "lib/libstarvejit_dst.so",
        "lib/StarveJIT/starvejit-reporter",
    ):
        p = repo / rel
        assert p.is_file(), f"Missing Linux output {rel}"
        check_linux_elf_abi(ELF64Image(p), rel)

    # 2. Win64 PE64 0 MinGW runtime DLL imports
    for rel in (
        "bin/starvejit.exe",
        "lib/win64/dbghelp.dll",
        "lib/win64/StarveJIT/StarveJITReporter.exe",
    ):
        p = repo / rel
        assert p.is_file(), f"Missing Win64 output {rel}"
        _check_pe64_no_mingw_dlls(p, rel)

    # 3. DST runtime profiles in both Linux .so and Win64 .dll
    issues = verify_runtime_profiles(repo / "lib/libstarvejit_dst.so", repo / "lib/win64/dbghelp.dll", repo)
    assert not issues, f"Runtime profile verification failed: {issues}"

    # 4. Standalone -Ivm/src C-API compilation (Linux + Win64)
    with tempfile.TemporaryDirectory(prefix="sj_par_capi_") as ctd:
        c_test = repo / "tests/c_api/vm/test_embed.c"
        lin_embed = Path(ctd) / "test_embed_lin"
        win_embed = Path(ctd) / "test_embed_win.exe"
        _run(
            ["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-Ivm/src",
             str(c_test), "lib/libstarvejit.a", "-lm", "-ldl", "-o", str(lin_embed)],
            cwd=repo,
        )
        win_cc = os.environ.get("WIN64_CROSS", "x86_64-w64-mingw32-") + "gcc"
        _run(
            [win_cc, "-O2", "-Wall", "-Wextra", "-Werror", "-Ivm/src",
             str(c_test), "lib/libstarvejit_win64.a", "-static", "-static-libgcc", "-lm", "-o", str(win_embed)],
            cwd=repo,
        )
        _check_pe64_no_mingw_dlls(win_embed, "test_embed_win.exe")

    # 5. Execute Linux CLI, LD_PRELOAD injector, and headless Wine Win64 CLI
    out_lin = _run(
        [str(repo / "bin/starvejit"), "-e",
         "assert(_VERSION == 'Lua 5.1'); local s=0; for i=1,10000 do s=s+i end; assert(s==50005000); print('LINUX_OK')"],
        cwd=repo,
    )
    assert "LINUX_OK" in out_lin
    preload_env = dict(os.environ, STARVEJIT_REPORTS="0", LD_PRELOAD=str(repo / "lib/libstarvejit_dst.so"))
    _run(["/bin/true"], cwd=repo, env=preload_env, timeout=15)

    wine = _find_optional_wine()
    if wine:
        out_win = _run(
            [wine, str(repo / "bin/starvejit.exe"), "-e",
             "assert(_VERSION == 'Lua 5.1'); local s=0; for i=1,10000 do s=s+i end; assert(s==50005000); print('WIN64_OK')"],
            cwd=repo,
            env=_headless_wine_env(),
            timeout=60,
        )
        assert "WIN64_OK" in out_win


def main() -> None:
    print("=== StarveJIT Parallel Out-of-Tree Build Regression Test ===")
    with tempfile.TemporaryDirectory(prefix="sj_parallel_build_") as td:
        repo = Path(td) / "repo"
        repo.mkdir()
        vm_tracked = _stage_isolated_repo(repo)

        # Clean baseline check
        _run(["make", "clean"], cwd=repo)
        assert _run(["git", "status", "--short", "--ignored"], cwd=repo).strip() == ""

        # Case 1: Single-invocation `make -j4 dst dst-win64`
        _run_with_vm_watcher([["make", "-j4", "dst", "dst-win64"]], repo, vm_tracked)
        _verify_built_outputs(repo)
        print("  [PASS] Case 1: `make -j4 dst dst-win64` concurrent build, ABI/import gates & execution")

        # Verify `make clean` leaves zero untracked OR ignored files anywhere in repo
        _run(["make", "clean"], cwd=repo)
        ignored_after_clean = _run(["git", "status", "--short", "--ignored"], cwd=repo).strip()
        assert ignored_after_clean == "", f"make clean left ignored/untracked files:\n{ignored_after_clean}"
        print("  [PASS] `make clean` leaves 100% clean working tree (`git status --short --ignored` empty)")

        # Case 2: Two independent concurrent make processes starting simultaneously
        _run_with_vm_watcher(
            [["make", "-j2", "dst"], ["make", "-j2", "dst-win64"]],
            repo,
            vm_tracked,
        )
        _verify_built_outputs(repo)
        print("  [PASS] Case 2: Dual simultaneous `make -j2 dst` & `make -j2 dst-win64` processes")

        # Case 3: Standalone backward-compatible `make -C vm/src` (default BUILD_DIR=.)
        _run(["make", "clean"], cwd=repo)
        _run(["make", "-C", "vm/src", "-j4", "luajit.h", "lj_bcdef.h"], cwd=repo)
        assert (repo / "vm/src/luajit.h").is_file() and (repo / "vm/src/lj_bcdef.h").is_file()
        _run(["make", "-C", "vm/src", "clean"], cwd=repo)
        assert _run(["git", "status", "--short", "--ignored"], cwd=repo).strip() == ""
        print("  [PASS] Case 3: Standalone `make -C vm/src` backward compatibility & clean")

    print("=== PARALLEL OUT-OF-TREE BUILD TEST PASSED! ===")


if __name__ == "__main__":
    main()
