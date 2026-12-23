#!/usr/bin/env python3
"""Differential DST server parity runner for all supported builds.

The counts below apply to the Winter's Feast builds. The runner explicitly
reports tests unavailable on earlier builds. Linux --with-luna-control adds
a fourth run with only Opt 70D disabled.

Supports two workflows:
  1. Single recording (`--mode {stock,jit,interpreter} --output <path.json>`):
     Executes `cases.lua` (up to 3,164 observations across 34 groups) plus optional
     `windows_hex_grid.lua` (384 hex inputs + 13 additional rows) and `probes_768513.lua`
     (14 contract/negative-diagnostic probes), writing a JSON recording
     for `compare.py`.
  2. Full 3-way comparison (default when `--mode` is omitted):
     Runs `stock`, `jit`, and `interpreter` back-to-back on the exact same DST
     dedicated server binary and asserts 0 differences across all 3,178 named
     observations, all 397 hex-grid/number observations, and all ordered diagnostic streams.
"""

from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from typing import Dict, List, Optional, Sequence

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import compare as parity_compare  # noqa: E402
from staging import (  # noqa: E402
    BuildBundle,
    DEDICATED_EXE,
    IS_WIN,
    build_server_env,
    free_lan_port,
    free_udp_port,
    lua_quote,
    resolve_and_verify_dst_root,
    sha256_file,
    stage_dedicated_server,
    verify_clean_shutdown,
    verify_linux_injection_banner,
    verify_runtime_identity,
    verify_runtime_mode,
    verify_win64_injection_log,
)

EXPECTED_CASES_COUNT = 3164
EXPECTED_CONTRACT_COUNT = 15
EXPECTED_HEX_GRID_COUNT = 384

ISOLATION: Dict[str, List[str]] = {
    "default": [],
    "luna": ["STARVEJIT_DST_OPT_LUNA_THUNK_V2"],
    "vm": ["STARVEJIT_DST_ENGINE_OPT"],
    "mat4": ["STARVEJIT_DST_MAT4_OPT"],
    "trs": ["STARVEJIT_DST_OPT_TRANSFORM_MAT"],
    "find": ["STARVEJIT_DST_OPT_FIND_ENTITIES", "STARVEJIT_DST_SPATIAL_OPT"],
    "spatialhash": ["STARVEJIT_DST_SPATIALHASH_OPT"],
    "v4": ["STARVEJIT_DST_OPT_FINDENTS_V4_R30"],
    "v5": ["STARVEJIT_DST_OPT_FINDENTS_V5_R31", "STARVEJIT_DST_FINDENTS_V5_OPT"],
}


def _audit_tail(path: Path) -> str:
    data = path.read_text("utf-8", "replace").splitlines()
    return "\n".join(
        line[:400]
        for line in data[-100:]
        if any(
            t in line
            for t in (
                "[AUDIT]",
                "[P768513]",
                "[HXGRID]",
                "cases.lua",
                "probes_768513.lua",
                "LUA ERROR",
                "stack traceback",
                "Could not find an asset",
                '[string "scripts/',
            )
        )
    )[-1800:]


def _lua51_string_literal(raw: bytes) -> str:
    """Encode raw bytes into a single-line Lua 5.1 double-quoted string literal."""
    out: List[str] = ['"']
    for b in raw:
        if b == 0x5C:  # backslash
            out.append("\\\\")
        elif b == 0x22:  # double quote
            out.append('\\"')
        elif b == 0x0A:
            out.append("\\n")
        elif b == 0x0D:
            out.append("\\r")
        elif b < 0x20 or b >= 0x7F:
            out.append(f"\\{b:03d}")
        else:
            out.append(chr(b))
    out.append('"')
    return "".join(out)


def _run_lua_file_with_stable_source(
    proc: subprocess.Popen,
    work_dir: Path,
    path: Path,
    chunk_name: str,
    flags: tuple[bool, ...] = (),
) -> str:
    """Execute `path` via a staged `loadstring(..., chunk_name)` wrapper.

    On Win64 stock DST, Klei's patched `luaL_loadfile` (`0x1404226c0`) calls
    `errfile(L, "OLDFILEACCESSMETHOD", fnameindex)` unconditionally and passes
    `"cannot OLDFILEACCESSMETHOD @<path>: <MSVCR90!strerror(*_errno())>"` as
    the `chunkname` to `lua_load`, causing direct `dofile`/`loadfile` `ar.source`
    labels to inherit prior `MSVCR90` `errno` mutations (e.g. `ERANGE` from
    `1e309` / `0x100000000`). Compiling the payload via `loadstring(src, "@<name>")`
    gives every inner function a deterministic `ar.source` and exact line numbers
    independent of prior CRT `errno`, while keeping ordered diagnostic checks strict.
    """
    assert proc.stdin is not None
    source = path.read_bytes()
    lit = _lua51_string_literal(source)
    args = ", ".join("true" if v else "false" for v in flags)
    wrapper = work_dir / f"_sj_wrap_{path.name}"
    wrapper.write_text(
        f"return assert(loadstring({lit}, {lua_quote(chunk_name)}))({args})\n",
        encoding="ascii",
    )
    proc.stdin.write(f"dofile({lua_quote(str(wrapper))})\n".encode("utf-8"))
    proc.stdin.flush()
    return hashlib.sha256(source).hexdigest()


def parse_probe_lines(
    p_lines: Sequence[str],
    expected_mode: str,
    include_contract_probes: bool,
    label: str = "server",
    expected_cases_count: int = EXPECTED_CASES_COUNT,
    expected_contract_count: int = EXPECTED_CONTRACT_COUNT,
) -> Dict[str, str]:
    """Parse `[P768513]` output blocks and enforce fixed independent probe counts."""
    blocks: List[List[str]] = []
    cur: List[str] = []
    for line in p_lines:
        if line == "ALL_DONE":
            blocks.append(cur)
            cur = []
        else:
            cur.append(line)
    if cur:
        raise RuntimeError(f"{label} missing ALL_DONE terminator after {len(cur)} trailing line(s)")

    want_blocks = 2 if include_contract_probes else 1
    if len(blocks) != want_blocks:
        raise RuntimeError(
            f"{label} completed {len(blocks)} probe block(s), expected {want_blocks}"
        )

    rows: Dict[str, str] = {}
    reported_total: Optional[int] = None
    observed_mode: Optional[str] = None
    for line in blocks[0]:
        key, sep, value = line.partition("=")
        if key == "AUDIT_COUNT":
            reported_total = int(value)
        elif key == "MODE":
            observed_mode = value
        elif sep and re.fullmatch(r"[a-z0-9_]+/[a-zA-Z0-9_./-]+", key) and key not in rows:
            rows[key] = value
        else:
            raise ValueError(f"Invalid or duplicate cases.lua output: {line[:120]}")

    verify_runtime_mode(observed_mode or "", expected_mode, label=label)
    if reported_total != expected_cases_count or len(rows) != expected_cases_count:
        raise RuntimeError(
            f"{label} incomplete cases.lua count: got {len(rows)} rows "
            f"(AUDIT_COUNT={reported_total}), expected {expected_cases_count}"
        )

    if include_contract_probes:
        contract_block = blocks[1]
        seen_tags = set()
        for contract_idx, line in enumerate(contract_block, start=1):
            ckey, sep, cval = line.partition("=")
            if not sep or not re.fullmatch(r"[A-Za-z0-9_.-]+", ckey) or ckey in seen_tags:
                raise ValueError(f"Invalid or duplicate probes_768513.lua output: {line[:120]}")
            seen_tags.add(ckey)
            rows[f"contract/{contract_idx:02d}_{ckey}"] = cval
        if len(seen_tags) != expected_contract_count:
            raise RuntimeError(
                f"{label} incomplete contract probe count: got {len(seen_tags)}, "
                f"expected {expected_contract_count}"
            )

    want_total = expected_cases_count + (expected_contract_count if include_contract_probes else 0)
    if len(rows) != want_total:
        raise RuntimeError(f"{label} incomplete total probe count: got {len(rows)}, expected {want_total}")
    return rows


def verify_linux_luna(log: str, build_id: str, enabled: bool) -> None:
    prefix = f"[StarveJIT] Engine opts (Linux Server {build_id}): "
    summaries = [line[len(prefix):].split() for line in log.splitlines() if line.startswith(prefix)]
    if len(summaries) != 1 or not summaries[0] or ("luna-thunk-v2" in summaries[0]) != enabled:
        raise RuntimeError(f"Expected one Linux engine summary with luna-thunk-v2 enabled={enabled}")


def record_mode(
    dst_root: Path,
    bundle: BuildBundle,
    exe_sha: str,
    scripts_sha: str,
    libs_dir: Optional[Path],
    mode: str,
    disable: str = "default",
    include_contract_probes: bool = False,
    include_hex_grid: bool = False,
) -> Dict:
    build_id = bundle.build_id
    legacy = build_id == "765779"  # Before the Winter's Feast script APIs.
    retired = bundle.meta["contracts"]["transform_wrappers_validate_proxy"]
    exclusions = []
    if legacy:
        exclusions.append("entity pools (74 cases)")
        if include_contract_probes:
            exclusions.append("pool, tick rate and ice skating APIs (5 contracts)")
    if not retired:
        exclusions.append("retired Transform (4 cases" + (", 2 contracts)" if include_contract_probes else ")"))
    if exclusions:
        print(f"[SKIP] Build {build_id}: {', '.join(exclusions)}", flush=True)
    stock = mode == "stock"
    jit = mode == "jit"
    label = f"DST-{build_id} ({mode})"
    with tempfile.TemporaryDirectory(prefix=f"sj-diff-{mode}-") as tmp:
        work = Path(tmp).resolve()
        stage = work / "game"
        staged_exe = stage_dedicated_server(dst_root, stage, libs_dir=libs_dir, stock=stock)
        if sha256_file(staged_exe) != exe_sha:
            raise RuntimeError(f"{label} executable changed during staging")
        runtime_hashes = {}
        if not stock:
            libraries = ("win64/dbghelp.dll",) if IS_WIN else ("libstarvejit_dst.so", "libstarvejit.so")
            for rel in libraries:
                runtime_hashes[rel] = sha256_file(staged_exe.parent / Path(rel).name)

        storage = work / "storage"
        cluster = storage / "DoNotStarveTogether/Probes"
        (cluster / "Master").mkdir(parents=True)
        (cluster / "cluster.ini").write_text(
            f"[GAMEPLAY]\ngame_mode = survival\nmax_players = 2\npause_when_empty = false\n"
            f"[NETWORK]\ncluster_name = SJOfflineAudit{build_id}\noffline_cluster = true\nlan_only_cluster = true\n"
            f"cluster_password = {secrets.token_hex(8)}\n"
            f"[MISC]\nconsole_enabled = true\n[SHARD]\nshard_enabled = false\n",
            encoding="utf-8",
        )
        (cluster / "Master/server.ini").write_text(
            f"[NETWORK]\nserver_port = {free_lan_port()}\n"
            f"[STEAM]\nmaster_server_port = {free_udp_port()}\nauthentication_port = {free_udp_port()}\n",
            encoding="utf-8",
        )
        (cluster / "Master/worldgenoverride.lua").write_text(
            'return {override_enabled=true,worldgen_preset="SURVIVAL_TOGETHER",'
            'settings_preset="SURVIVAL_TOGETHER",overrides={world_size="small"}}\n',
            encoding="utf-8",
        )

        win_log_path = work / "starvejit_dst.log"
        env = build_server_env(
            work,
            stock=stock,
            jit=jit,
            disable_vars=ISOLATION[disable],
            win_log_path=win_log_path,
        )
        exe_cmd = str(stage / "bin64" / DEDICATED_EXE) if IS_WIN else ("./" + DEDICATED_EXE)
        cmd = [
            exe_cmd,
            "-persistent_storage_root",
            str(storage),
            "-conf_dir",
            "DoNotStarveTogether",
            "-cluster",
            "Probes",
            "-shard",
            "Master",
            "-bind_ip",
            "127.0.0.1",
            "-offline",
            "-skip_update_server_mods",
        ]
        log_path = work / "server.log"
        print(f"[DIFF-AUDIT] Starting {label} server (disable={disable})...", flush=True)
        with log_path.open("wb") as out, log_path.open("rb") as log_r:
            proc = subprocess.Popen(
                cmd,
                cwd=stage / "bin64",
                env=env,
                stdin=subprocess.PIPE,
                stdout=out,
                stderr=subprocess.STDOUT,
            )

            def wait_for(marker: str, timeout_s: float = 180.0) -> str:
                deadline = time.monotonic() + timeout_s
                while time.monotonic() < deadline:
                    pos = log_r.tell()
                    raw = log_r.readline()
                    if not raw.endswith(b"\n"):
                        if proc.poll() is not None:
                            raise RuntimeError(
                                f"{label} exited ({proc.returncode}) before {marker!r}:\n{_audit_tail(log_path)}"
                            )
                        log_r.seek(pos)
                        time.sleep(0.05)
                        continue
                    txt = raw.decode("utf-8", "replace").strip()
                    if "RemoteCommandInput:" in txt:
                        continue
                    if any(err in txt for err in ("Server failed to start!", "LUA ERROR", "Error loading Lua")):
                        raise RuntimeError(f"{label} fatal log line: {txt}\n{_audit_tail(log_path)}")
                    if marker in txt:
                        return txt
                raise TimeoutError(f"{label} timed out waiting for {marker!r}\n{_audit_tail(log_path)}")

            try:
                if not stock and not IS_WIN:
                    inj = wait_for("[StarveJIT] Injected into DST", 30.0)
                    verify_linux_injection_banner(inj, build_id=build_id, jit=jit)
                wait_for("Telling Client our new session identifier:", 180.0)
                proc.stdin.write(b'print("[SJ-RUNTIME] "..type(rawget(_G,"starvejit")))\n')
                proc.stdin.flush()
                rt_type = wait_for("[SJ-RUNTIME] ", 20.0).split("[SJ-RUNTIME] ", 1)[1].strip()
                verify_runtime_identity(rt_type, stock=stock, label=label)

                # Hash the exact Lua input supplied to each process. A build in
                # another shell may change the working copy during a long run.
                scripts = [("cases.lua", (legacy, retired), "[P768513] ALL_DONE", 120.0)]
                if include_contract_probes:
                    scripts.append(("probes_768513.lua", (legacy, retired), "[P768513] ALL_DONE", 60.0))
                if include_hex_grid:
                    scripts.append(("windows_hex_grid.lua", (), f"[HXGRID] ALL_DONE {EXPECTED_HEX_GRID_COUNT}", 60.0))
                hashes = []
                for script, flags, marker, timeout in scripts:
                    hashes.append(_run_lua_file_with_stable_source(proc, work, HERE / script, "@" + script, flags))
                    wait_for(marker, timeout)

                proc.stdin.write(b"c_shutdown(false)\n")
                proc.stdin.flush()
                proc.wait(timeout=20.0)
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5.0)
                proc.stdin.close()

        full_log = log_path.read_text("utf-8", "replace")
        verify_clean_shutdown(proc.returncode, full_log, label=label)
        if sha256_file(stage / "data/databundles/scripts.zip") != scripts_sha:
            raise RuntimeError(f"{label} game scripts changed during the recording")
        if not IS_WIN and not stock and disable in ("default", "luna"):
            verify_linux_luna(full_log, build_id, enabled=disable == "default")
        if IS_WIN and not stock:
            sj_win_log = win_log_path.read_text("utf-8", "replace") if win_log_path.is_file() else ""
            verify_win64_injection_log(
                sj_win_log,
                build_id=build_id,
                jit=jit,
                require_full_engine=(disable == "default"),
                label=label,
            )

        p_lines: List[str] = []
        hex_lines: List[str] = []
        stale_lines: List[str] = []
        dup_nv_lines: List[str] = []
        anim_miss_lines: List[str] = []
        cases_str = str(HERE / "cases.lua")
        probes_str = str(HERE / "probes_768513.lua")
        for raw_l in full_log.splitlines():
            clean = re.sub(r"^\[\d+:\d+:\d+\]:\s*", "", raw_l.strip())
            if "RemoteCommandInput:" in clean:
                continue
            norm_diag = re.sub(r"\bentity \[\d+\]", "entity [GUID]", clean)
            norm_diag = re.sub(r"\bGUID(?: =)? \d+\b", "GUID N", norm_diag)
            norm_diag = norm_diag.replace(cases_str, "cases.lua").replace(probes_str, "probes_768513.lua")
            if "[P768513] " in clean:
                p_lines.append(clean.split("[P768513] ", 1)[1])
            if "[SJ-NUM] " in clean or "[HXGRID] " in clean:
                hex_lines.append(clean)
            if "Stale Component Reference" in clean:
                stale_lines.append(norm_diag)
            if (
                "p768.dup" in clean
                or "p768.ownerless" in clean
                or "RegisterNetVar" in clean
                or "already registered" in clean.lower()
            ):
                dup_nv_lines.append(norm_diag)
            if "nonexistent_" in clean and "_768513" in clean:
                anim_miss_lines.append(norm_diag)

    rows = parse_probe_lines(
        p_lines,
        expected_mode=mode,
        expected_cases_count=EXPECTED_CASES_COUNT - (74 if legacy else 0) - (0 if retired else 4),
        expected_contract_count=EXPECTED_CONTRACT_COUNT - (5 if legacy else 0) - (0 if retired else 2),
        include_contract_probes=include_contract_probes,
        label=label,
    )
    if include_hex_grid:
        hx_count = sum(
            1
            for x in hex_lines
            if x.startswith("[HXGRID] ") and not x.startswith("[HXGRID] ALL_DONE")
        )
        if hx_count != EXPECTED_HEX_GRID_COUNT:
            raise RuntimeError(
                f"{label} incomplete hex grid: got {hx_count}/{EXPECTED_HEX_GRID_COUNT} rows"
            )

    result: Dict = {
        "build": build_id,
        "disabled": disable,
        "exclusions": exclusions,
        "os": "windows" if IS_WIN else "linux",
        "mode": mode,
        "exe_sha256": exe_sha,
        "scripts_sha256": scripts_sha,
        "runtime_sha256": runtime_hashes,
        "suite_sha256": ":".join(hashes),
        "stale_refs": stale_lines,
        "dup_nv": dup_nv_lines,
        "anim_miss": anim_miss_lines,
        "rows": rows,
    }
    if include_hex_grid:
        result["hex_grid"] = hex_lines
    return result


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--dst-dir", type=Path, required=True, help="DST Dedicated Server root or bin64")
    ap.add_argument("--libs", type=Path, default=ROOT / "lib", help="StarveJIT lib directory")
    ap.add_argument("--mode", choices=("stock", "jit", "interpreter"), default=None)
    ap.add_argument("--disable", choices=sorted(ISOLATION), default="default")
    ap.add_argument("--output", type=Path, default=None, help="Output JSON path (required with --mode)")
    ap.add_argument("--include-hex-grid", action="store_true", help="Also run 384-input windows_hex_grid.lua")
    ap.add_argument("--include-contract-probes", action="store_true", help="Also run 14-probe probes_768513.lua")
    ap.add_argument("--with-luna-control", action="store_true",
                    help="Compare an additional Linux JIT run with only Opt 70D disabled")
    args = ap.parse_args(argv)
    if args.with_luna_control and (IS_WIN or args.mode or args.disable != "default"):
        ap.error("--with-luna-control requires the standard Linux comparison")
    if args.mode == "stock" and args.disable != "default":
        ap.error("Stock runs do not have engine optimizations to disable")
    if args.disable == "luna" and IS_WIN:
        ap.error("--disable luna requires an accelerated Linux server")

    if args.output is not None and args.output.exists():
        ap.error(f"Output file already exists: {args.output}")
    dst_root, bundle, exe_sha, scripts_sha = resolve_and_verify_dst_root(
        args.dst_dir, repo=ROOT, verify_hashes=True
    )

    if args.mode is not None:
        if args.output is None:
            ap.error("--output is required when --mode is specified")
        libs = None if args.mode == "stock" else args.libs.resolve()
        data = record_mode(
            dst_root,
            bundle,
            exe_sha,
            scripts_sha,
            libs,
            mode=args.mode,
            disable=args.disable,
            include_contract_probes=args.include_contract_probes,
            include_hex_grid=args.include_hex_grid,
        )
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("x", encoding="utf-8") as f:
            json.dump(data, f, indent=2, ensure_ascii=False)
        rows = data["rows"]
        errors = [k for k, v in rows.items() if str(v).startswith("UNEXPECTED")]
        print(
            "RESULT",
            args.mode,
            len(rows),
            "unexpected",
            len(errors),
            dict(Counter(k.split("/")[0] for k in rows)),
            flush=True,
        )
        for k in errors[:12]:
            print("ERROR", k, rows[k][:200])
        return 1 if errors else 0

    # Compare the same game, runtime libraries and probe inputs on every run.
    compare_modes(dst_root, bundle, exe_sha, scripts_sha, args.libs.resolve(),
                  output=args.output, disable=args.disable, with_luna_control=args.with_luna_control)
    return 0


def compare_modes(dst_root: Path, bundle: BuildBundle, exe_sha: str, scripts_sha: str,
                  libs: Path, *, output: Optional[Path], disable: str = "default",
                  with_luna_control: bool = False) -> None:
    recordings: Dict[str, Dict] = {}
    runs = {
        "stock": ("stock", "default"),
        "jit": ("jit", disable),
        "interpreter": ("interpreter", disable),
    }
    if with_luna_control:
        runs["jit_without_luna"] = ("jit", "luna")
    for m, (mode, disabled) in runs.items():
        rec = record_mode(
            dst_root,
            bundle,
            exe_sha,
            scripts_sha,
            None if m == "stock" else libs,
            mode=mode,
            disable=disabled,
            include_contract_probes=True,
            include_hex_grid=True,
        )
        unexpected = [k for k, v in rec["rows"].items() if str(v).startswith("UNEXPECTED")]
        if unexpected:
            raise RuntimeError(f"Mode {m} reported unexpected probe errors: {unexpected[:10]}")
        if mode != "stock" and "jit" in recordings and rec["runtime_sha256"] != recordings["jit"]["runtime_sha256"]:
            raise RuntimeError(f"Runtime libraries changed between JIT and {m}")
        recordings[m] = rec

    if output is not None:
        output.parent.mkdir(parents=True, exist_ok=True)
        with output.open("x", encoding="utf-8") as f:
            json.dump(recordings, f, indent=2, ensure_ascii=False)

    ref = recordings["stock"]
    rc = 0
    differences = {}
    for m, observed in recordings.items():
        if m == "stock":
            continue
        deltas = list(parity_compare.compare(ref, observed))
        differences[m] = {k for k, _, _ in deltas}
        groups = dict(Counter(k.split("/")[0] for k, _, _ in deltas))
        print(
            f"[COMPARE] stock vs {m}: rows={len(ref['rows'])} hex_rows={len(ref.get('hex_grid', []))} "
            f"differences={len(deltas)} {groups}",
            flush=True,
        )
        for k, left, right in deltas[:25]:
            print(f"  DIFF {k}: stock={left!r} vs {m}={right!r}", flush=True)
        if deltas:
            rc = 1
    if with_luna_control:
        summary = parity_compare.changes(differences["jit"], differences["jit_without_luna"])
        print("[Opt 70D disabled]", json.dumps(summary), flush=True)
    if rc != 0:
        raise RuntimeError("Stock vs StarveJIT differential parity mismatch detected")
    print(
        f"PASS  Build {bundle.build_id} {' vs '.join(recordings)} matched 100% "
        f"({len(ref['rows'])} observations + 384 hex-grid cases + diagnostics)!"
    )


if __name__ == "__main__":
    raise SystemExit(main())
