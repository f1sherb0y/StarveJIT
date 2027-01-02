#!/usr/bin/env python3
"""StarveJIT Windows x86-64 Conformance & Regression Test Runner (PLAT-2).

Runs bin/starvejit.exe under Wine or Proton Wine and verifies full Lua 5.1
source + precompiled .luac parity, hostile .luac rejection, cross-VM
string.dump() -> native lua5.1, 260k constants, and JIT speedup.
"""

import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

from unittest import mock

os.environ.setdefault("STARVEJIT_REPORTS", "0")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ_EXE = os.path.join(ROOT, "bin", "starvejit.exe")
VM_WIN64_BUILD_INC = os.path.join(ROOT, "build", "vm", "win64")
PROXY_DLL = os.path.join(ROOT, "lib", "win64", "dbghelp.dll")
PROXY_OBJ = os.path.join(ROOT, "build", "dst", "win64", "dbghelp_proxy_win64.o")
PROXY_DEF = os.path.join(ROOT, "dst", "inject", "dbghelp.def")
INSTALL_SH = os.path.join(ROOT, "dst", "scripts", "starvejit-dst-win64-install")
UNINSTALL_SH = os.path.join(ROOT, "dst", "scripts", "starvejit-dst-win64-uninstall")
WIN64_CC = shutil.which("x86_64-w64-mingw32-gcc")
WIN64_OBJDUMP = shutil.which("x86_64-w64-mingw32-objdump")
LLVM_READOBJ = shutil.which("llvm-readobj")
LUAC51 = "luac5.1"
LUA51 = "lua5.1"


def find_wine():
    candidates = [
        os.environ.get("STARVEJIT_WINE"),
        shutil.which("wine64"),
        shutil.which("wine"),
    ]
    # Also scan common Steam Proton locations (standard + libraryfolders.vdf)
    steam_roots = [
        os.path.expanduser("~/.local/share/Steam"),
        os.path.expanduser("~/.steam/steam"),
        os.path.expanduser("~/.var/app/com.valvesoftware.Steam/.local/share/Steam"),
    ]
    lib_dirs = []
    for sr in steam_roots:
        if os.path.isdir(sr):
            lib_dirs.append(sr)
            vdf = os.path.join(sr, "steamapps", "libraryfolders.vdf")
            if os.path.isfile(vdf):
                try:
                    import re
                    with open(vdf, "r", encoding="utf-8", errors="ignore") as f:
                        for m in re.finditer(r'"path"\s+"([^"]+)"', f.read()):
                            lib_dirs.append(m.group(1).replace("\\\\", "\\"))
                except OSError:
                    pass
    for ld in lib_dirs:
        for proton in ("Proton - Experimental", "Proton 9.0 (Beta)", "Proton 9.0", "Proton 8.0"):
            for wb in ("wine64", "wine"):
                candidates.append(os.path.join(ld, "steamapps", "common", proton, "files", "bin", wb))
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise RuntimeError("No Wine/Proton runtime found for Win64 testing (set STARVEJIT_WINE)")


WINE = find_wine()


def merge_winedlloverrides(*parts):
    """Disable mscoree and mshtml (Wine Mono / Gecko installer dialogs) while
    preserving any caller-supplied WINEDLLOVERRIDES entries."""
    overrides = {}
    passthrough = []
    for part in parts:
        if not part:
            continue
        for raw in part.split(";"):
            entry = raw.strip()
            if not entry:
                continue
            if "=" not in entry:
                if entry not in passthrough:
                    passthrough.append(entry)
                continue
            lhs, rhs = entry.split("=", 1)
            mode = rhs.strip()
            for dll in lhs.split(","):
                name = dll.strip()
                if not name:
                    continue
                key = name.lower()
                if key.endswith(".dll"):
                    key = key[:-4]
                if key.lstrip("*") in ("mscoree", "mshtml"):
                    continue
                overrides.pop(key, None)
                overrides[key] = f"{name}={mode}"
    return ";".join(["mscoree=", "mshtml=", *overrides.values(), *passthrough])


def enforce_headless_wine_env(env, dll_overrides=None):
    env["WINEDEBUG"] = "-all"
    env["STARVEJIT_REPORTS"] = "0"
    env["DISPLAY"] = ""
    env["WAYLAND_DISPLAY"] = ""
    env.pop("WAYLAND_SOCKET", None)
    env["WINEDLLOVERRIDES"] = merge_winedlloverrides(
        env.get("WINEDLLOVERRIDES", ""), dll_overrides
    )
    return env


def wine_env(extra_env=None, dll_overrides=None):
    env = os.environ.copy()
    caller_overrides = env.get("WINEDLLOVERRIDES", "")
    extra_overrides = ""
    if extra_env:
        env.update(extra_env)
        if "WINEDLLOVERRIDES" in extra_env:
            extra_overrides = extra_env["WINEDLLOVERRIDES"] or ""
    env["WINEDLLOVERRIDES"] = merge_winedlloverrides(caller_overrides, extra_overrides)
    return enforce_headless_wine_env(env, dll_overrides=dll_overrides)


def capture(cmd, env, timeout, cwd=None):
    if cmd and (
        cmd[0] == WINE
        or os.path.basename(str(cmd[0])) in ("wine", "wine64", "wineboot", "wineserver")
    ):
        env = wine_env() if env is None else enforce_headless_wine_env(dict(env))
    # Wine services can inherit pipe writers after the test executable exits.
    # Wait for the executable itself, without waiting for unrelated pipe EOF.
    with tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as out, \
            tempfile.TemporaryFile(mode="w+", encoding="utf-8", errors="replace") as err:
        res = subprocess.run(cmd, stdout=out, stderr=err, env=env, timeout=timeout, cwd=cwd)
        out.seek(0)
        err.seek(0)
        return subprocess.CompletedProcess(cmd, res.returncode, out.read(), err.read())


def run(cmd, env=None, timeout=60):
    res = capture(cmd, env, timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout.replace("\r\n", "\n")


def run_sj(args, timeout=60, extra_env=None):
    env = wine_env(extra_env=extra_env)
    return run([WINE, SJ_EXE] + args, env=env, timeout=timeout)


def discover_conformance_tests():
    conf_dir = Path(ROOT) / "tests" / "conformance"
    found = []
    for path in sorted(conf_dir.rglob("test_*.lua")):
        rel = path.relative_to(conf_dir).as_posix()
        markers = re.findall(r'print\(["\']([A-Z0-9_]+_OK)["\']\)', path.read_text())
        assert markers, f"Conformance test missing *_OK marker: {rel}"
        found.append((rel, str(path), markers[-1]))
    return found


def test_lua_file(path, expected_marker, also_mjit0=True):
    conf_dir = os.path.join(ROOT, "tests", "conformance")
    rel = os.path.relpath(path, conf_dir) if path.startswith(conf_dir) else os.path.basename(path)
    name = os.path.basename(path)
    out = run_sj([path])
    assert expected_marker in out, f"{rel} (Win64 JIT): missing {expected_marker}"
    out = run_sj(["-joff", path])
    assert expected_marker in out, f"{rel} (Win64 -joff): missing {expected_marker}"
    with tempfile.TemporaryDirectory() as td:
        bc = os.path.join(td, name + ".luac")
        run([LUAC51, "-o", bc, path])
        out = run_sj([bc])
        assert expected_marker in out, f"{rel} (Win64 .luac JIT): missing {expected_marker}"
        out = run_sj(["-joff", bc])
        assert expected_marker in out, f"{rel} (Win64 .luac -joff): missing {expected_marker}"
    if also_mjit0:
        out = run_sj([path], extra_env={"STARVEJIT_MJIT": "0"})
        assert expected_marker in out, f"{rel} (Win64 MJIT=0): missing {expected_marker}"
    print(f"  [PASS] {rel} (Win64 source JIT/interp + .luac JIT/interp" + (" + MJIT=0" if also_mjit0 else "") + ")")


def test_hostile_luac():
    def make_luac(insns, maxstack=2, nups=0):
        hdr = b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00"
        body = bytearray()
        body += struct.pack("<Q", 0)
        body += struct.pack("<iiBBBB", 0, 0, nups, 0, 0, maxstack)
        body += struct.pack("<i", len(insns))
        for i in insns:
            body += struct.pack("<I", i)
        body += struct.pack("<iiiiii", 0, 0, 0, 0, 0, 0)
        return hdr + bytes(body)

    def pack_abc(op, a, b, c):
        return (op & 0x3f) | ((a & 0xff) << 6) | ((c & 0x1ff) << 14) | ((b & 0x1ff) << 23)

    cases = [
        ("oob_reg", make_luac([pack_abc(0, 250, 251, 0), pack_abc(30, 0, 1, 0)])),
        ("oob_upval", make_luac([pack_abc(4, 0, 200, 0), pack_abc(30, 0, 1, 0)])),
        ("huge_nups", make_luac([pack_abc(30, 0, 1, 0)], nups=200)),
        ("bad_str_sz", b"\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00" + struct.pack("<Q", 0xffffffffffffffff)),
    ]
    with tempfile.TemporaryDirectory() as td:
        for name, blob in cases:
            p = os.path.join(td, name + ".luac")
            open(p, "wb").write(blob)
            out = run_sj(["-e", f"local f, e = loadfile({p!r}); assert(f == nil and type(e) == 'string', {name!r})"])
            assert out.strip() == ""
    print(f"  [PASS] Win64 hostile .luac safety ({len(cases)} cases rejected cleanly)")


def test_cross_vm_dump_and_260k():
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "big.lua")
        dumped = os.path.join(td, "big.luac")
        with open(src, "w") as f:
            f.write("local function g() return 10, 20 end\n")
            f.write("local function h(a, b) return a + b end\n")
            f.write("local function f(flag) local c=7; if flag then return h(g()) end; return (function() return c end)() end\n")
            f.write("local t = {\n")
            for i in range(70000):
                f.write(f"  {i % 97},\n")
            f.write("  42 }\n")
            f.write("return #t, t[1], t[70001], f(true), f(false)\n")
        run_sj(["-e",
                f"local fn = assert(loadfile({src!r})); "
                f"local bc = assert(string.dump(fn)); "
                f"assert(bc:sub(1, 5) == '\\27LuaQ'); "
                f"local fp = assert(io.open({dumped!r}, 'wb')); fp:write(bc); fp:close()"])
        out_51 = run([LUA51, "-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        out_w64 = run_sj(["-e", f"print(assert(loadfile({dumped!r}))())"]).strip()
        assert out_51 == out_w64 == "70001\t0\t42\t30\t7", f"mismatch: {out_51!r} vs {out_w64!r}"

        # 260k constants in single function
        p260 = os.path.join(td, "k260.lua")
        bc260 = os.path.join(td, "k260.luac")
        lines = ["local function bigk()", "  local t = {"]
        lines += [f'    "k{i}",' for i in range(260000)]
        lines += ["  }", "  return #t, t[1], t[131072], t[260000]", "end", "print(bigk())"]
        open(p260, "w").write("\n".join(lines))
        run([LUAC51, "-o", bc260, p260])
        out_l51 = run([LUA51, p260]).strip()
        out_w64_src = run_sj([p260]).strip()
        out_w64_bc = run_sj([bc260]).strip()
        assert out_w64_src == out_l51 and out_w64_bc == out_l51
    print("  [PASS] Win64 cross-VM string.dump() -> lua5.1 & 260,000 constants")


def test_jit_speedup():
    code = (
        "local t0 = os.clock(); "
        "local s = 0; "
        "for i = 1, 50000000 do s = s + i * 0.5 - (i - 1) * 0.25 end; "
        "local dt = os.clock() - t0; "
        "assert(s > 3.12e14 and s < 3.13e14); "
        "print(string.format('%.4f', dt))"
    )
    dt_jit = float(run_sj(["-e", code]).strip().splitlines()[-1])
    dt_int = float(run_sj(["-joff", "-e", code]).strip().splitlines()[-1])
    ratio = dt_int / max(dt_jit, 0.0001)
    assert ratio > 2.5, f"Expected Win64 JIT speedup >2.5x, got jit={dt_jit:.4f}s interp={dt_int:.4f}s ({ratio:.1f}x)"
    print(f"  [PASS] Win64 JIT active & fast: JIT={dt_jit:.4f}s vs interp={dt_int:.4f}s ({ratio:.1f}x speedup)")


def test_win64_gather():
    inc_flags = (
        [f"-I{VM_WIN64_BUILD_INC}"] if os.path.isdir(VM_WIN64_BUILD_INC) else []
    ) + ["-I" + os.path.join(ROOT, "vm", "src")]
    with tempfile.TemporaryDirectory() as td:
        for subdir, name, marker in (("dst_win64", "test_win64_gather", "WIN_GATHER_OK"),
                                     ("plugins", "test_guid_lookup", "GUID_LOOKUP_OK"),
                                     ("vm", "test_r13_core_fast_c", "R13_CORE_FAST_C_OK")):
            exe = os.path.join(td, name + ".exe")
            run([WIN64_CC, "-O2", "-fno-strict-aliasing", "-DSTARVEJIT=1",
                 *inc_flags,
                 "-I" + os.path.join(ROOT, "dst", "opt"),
                 "-I" + os.path.join(ROOT, "dst", "inject"),
                 os.path.join(ROOT, "tests", "c_api", subdir, name + ".c"),
                 os.path.join(ROOT, "lib", "libstarvejit_win64.a"),
                 "-static-libgcc", "-lm", "-o", exe])
            assert marker in run([WINE, exe], env=wine_env())
    print("  [PASS] Win64 ordered GUID gathers, rebinding and Lua method identity")


def test_win64_dedi_teardown_and_veh():
    inc_flags = (
        [f"-I{VM_WIN64_BUILD_INC}"] if os.path.isdir(VM_WIN64_BUILD_INC) else []
    ) + [
        "-I" + os.path.join(ROOT, "vm", "src"),
        "-I" + os.path.join(ROOT, "dst"),
        "-I" + os.path.join(ROOT, "dst", "opt"),
        "-I" + os.path.join(ROOT, "dst", "inject"),
        "-I" + os.path.join(ROOT, "dst", "plugins"),
        "-I" + os.path.join(ROOT, "dst", "telemetry"),
        "-I" + os.path.join(ROOT, "dst", "oracle"),
        "-I" + os.path.join(ROOT, "dst", "updater"),
    ]
    shared_objs = [
        os.path.join(ROOT, "build", "dst", "win64", o)
        for o in (
            "sj_dst_bindings_win64.o",
            "sj_dst_plugins_win64.o",
            "sj_minisign_win64.o",
            "sj_archive_min_win64.o",
            "sj_updater_win64.o",
        )
    ]
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "test_win64_dedi_teardown_and_veh.exe")
        run([
            WIN64_CC, "-O2", "-Wall", "-Wextra", "-Werror", "-DSTARVEJIT=1",
            *inc_flags,
            os.path.join(ROOT, "tests", "c_api", "dst_win64", "test_win64_dedi_teardown_and_veh.c"),
            *shared_objs,
            os.path.join(ROOT, "lib", "libstarvejit_win64.a"),
            "-static", "-static-libgcc", "-luser32", "-lshell32", "-ladvapi32", "-lm",
            "-o", exe,
        ])
        out = run([WINE, exe], env=wine_env(), timeout=60)
        assert "(0 failed)" in out and "WIN64_DEDI_TEARDOWN_AND_VEH:" in out, (
            f"Unexpected Win64 teardown/VEH test output: {out!r}"
        )
    print("  [PASS] Win64 Dedicated Server Steam teardown pinning/bypass, VEH First=1 priority & server_log discovery")


def test_cvm_unwind_win64():
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "test_cvm_unwind_c.exe")
        run([WIN64_CC, "-O2", "-Wall", "-Wextra", "-Werror", "-DSTARVEJIT=1",
             "-I" + os.path.join(ROOT, "vm", "src"),
             os.path.join(ROOT, "tests", "c_api", "vm", "test_cvm_unwind_c.c"),
             os.path.join(ROOT, "lib", "libstarvejit_win64.a"),
             "-static", "-static-libgcc", "-lm", "-o", exe])
        for mjit in ("1", "0"):
            env = wine_env()
            env["STARVEJIT_MJIT"] = mjit
            out = run([WINE, exe], env=env, timeout=60)
            assert "CVM_UNWIND_C_OK" in out, f"Unexpected Win64 CVM unwind output (MJIT={mjit}): {out!r}"
    print("  [PASS] Win64 Phase 3 CVM SEH unwind, trace-exit/on-trace OOM & colliding-TEB re-entry (MJIT=1/0)")


def _verify_dbghelp_proxy_codegen_and_pdata():
    """Verify Phase 1A pure-C dbghelp_proxy.c invariants:
      (a) dbghelp_proxy.S is retired, dbghelp_proxy.c has 0 inline asm, and all
          200 fast-path stubs in dbghelp_proxy_win64.o have 0 'sub rsp' stack
          allocations, 0 'call' instructions, and end in an indirect 'jmp'.
      (b) All 200 outlined sj_dbghelp_call_slow_* resolvers have valid Win64
          .pdata RuntimeFunction + .xdata UNWIND_INFO records.
      (c) lib/win64/dbghelp.dll exports all 200 symbols and has 0 MinGW runtime
          DLL imports.
    """
    legacy_asm = os.path.join(ROOT, "dst", "inject", "dbghelp_proxy.S")
    proxy_c = os.path.join(ROOT, "dst", "inject", "dbghelp_proxy.c")
    assert not os.path.exists(legacy_asm), f"Legacy {legacy_asm} must be deleted"
    assert os.path.isfile(proxy_c), f"Missing {proxy_c}"
    c_txt = re.sub(r"/\*.*?\*/", "", open(proxy_c, "r", encoding="utf-8").read(), flags=re.S)
    c_txt = re.sub(r"//[^\n]*", "", c_txt)
    assert not re.search(r"\b(__asm__|__asm|asm)\b", c_txt), "dbghelp_proxy.c must contain zero inline assembly!"

    def_exports = [
        m.group(1)
        for ln in open(PROXY_DEF, "r", encoding="utf-8")
        if (m := re.match(r"\s*([A-Za-z0-9_]+)\s*=\s*sj_dbghelp_stub_([A-Za-z0-9_]+)", ln))
    ]
    assert len(def_exports) == 200, f"Expected 200 exports in dbghelp.def, got {len(def_exports)}"

    assert os.path.isfile(PROXY_OBJ), f"Missing {PROXY_OBJ} — run 'make dst-win64' first"
    assert WIN64_OBJDUMP, "Missing x86_64-w64-mingw32-objdump"

    dis = run([WIN64_OBJDUMP, "-dr", PROXY_OBJ])
    blocks = {}
    for blk in dis.split("\n\n"):
        m = re.search(r"^([0-9a-fA-F]+)\s+<([^>]+)>:", blk, re.M)
        if m:
            blocks[m.group(2)] = (int(m.group(1), 16), blk)

    slow_addrs = {}
    for sym in def_exports:
        stub_name = f"sj_dbghelp_stub_{sym}"
        slow_name = f"sj_dbghelp_call_slow_{sym}"
        assert stub_name in blocks, f"Missing stub symbol {stub_name} in {PROXY_OBJ}"
        assert slow_name in blocks, f"Missing slow resolver {slow_name} in {PROXY_OBJ}"
        _, stub_blk = blocks[stub_name]
        slow_addr, _ = blocks[slow_name]
        slow_addrs[slow_name] = slow_addr

        insns = [
            ln.strip()
            for ln in stub_blk.splitlines()[1:]
            if re.match(r"^\s*[0-9a-fA-F]+:\s+[0-9a-fA-F]{2}\b", ln)
        ]
        assert insns, f"Empty disassembly for {stub_name}"
        for ins in insns:
            assert not re.search(r"\bsub[ql]?\b.*%rsp", ins), (
                f"Fast-path stub {stub_name} must have 0 'sub rsp' stack allocations:\n{stub_blk}"
            )
            assert not re.search(r"\bcall[ql]?\b", ins), (
                f"Fast-path stub {stub_name} must use tail jumps (0 'call' instructions):\n{stub_blk}"
            )
        has_indirect_jmp = any(
            re.search(r"\bjmp[ql]?\s+\*%r[a-z0-9]+", ins) for ins in insns
        )
        assert has_indirect_jmp, (
            f"Fast-path stub {stub_name} must end its hot branch in an indirect jmp *%reg:\n{stub_blk}"
        )

    # Parse COFF64 .pdata + .xdata directly from dbghelp_proxy_win64.o to verify
    # all 200 sj_dbghelp_call_slow_* functions have valid Win64 RuntimeFunction unwind info.
    raw = open(PROXY_OBJ, "rb").read()
    _, nsecs, _, symtab_off, nsyms, opt_sz, _ = struct.unpack_from("<HHIIIHH", raw, 0)
    secs = {}
    sec_hdr_base = 20 + opt_sz
    for i in range(nsecs):
        nm_raw, _, _, rsz, roff, rel_off, _, nrel, _, _ = struct.unpack_from(
            "<8sIIIIIIHHI", raw, sec_hdr_base + i * 40
        )
        nm = nm_raw.rstrip(b"\0").decode("ascii", errors="replace")
        secs[nm] = (roff, rsz, rel_off, nrel)
    assert ".pdata" in secs and ".xdata" in secs, f"Missing .pdata/.xdata in {PROXY_OBJ}"
    pdata_off, pdata_sz, _, _ = secs[".pdata"]
    xdata_off, xdata_sz, _, _ = secs[".xdata"]
    assert pdata_sz >= 200 * 12 and pdata_sz % 12 == 0, f"Unexpected .pdata size: {pdata_sz}"
    pdata_starts = {}
    for off in range(0, pdata_sz, 12):
        start_rva, end_rva, unw_rva = struct.unpack_from("<III", raw, pdata_off + off)
        assert end_rva > start_rva, f"Invalid RuntimeFunction range {start_rva:#x}..{end_rva:#x}"
        assert unw_rva + 4 <= xdata_sz, f"Out-of-bounds UnwindInfo offset {unw_rva:#x}"
        ver_flags, prolog_sz, code_cnt, _ = struct.unpack_from("<BBBB", raw, xdata_off + unw_rva)
        assert (ver_flags & 0x7) == 1, f"Unexpected UNWIND_INFO version {ver_flags & 0x7}"
        pdata_starts[start_rva] = (end_rva, prolog_sz, code_cnt)

    for slow_name, slow_addr in slow_addrs.items():
        assert slow_addr in pdata_starts, f"Missing .pdata RuntimeFunction for {slow_name} @ {slow_addr:#x}"
        _, prolog_sz, code_cnt = pdata_starts[slow_addr]
        assert prolog_sz > 0 and code_cnt > 0, (
            f"Slow resolver {slow_name} must record non-empty prolog UNWIND_INFO (got prolog={prolog_sz}, codes={code_cnt})"
        )

    if LLVM_READOBJ:
        unw_txt = run([LLVM_READOBJ, "--unwind", PROXY_OBJ])
        assert unw_txt.count("RuntimeFunction {") >= 200, "llvm-readobj --unwind expected >=200 RuntimeFunctions"

    # Check lib/win64/dbghelp.dll has 0 MinGW runtime DLL imports and exports all 200 symbols.
    pe_dump = run([WIN64_OBJDUMP, "-p", PROXY_DLL])
    imported_dlls = [m.group(1).lower() for m in re.finditer(r"^\s*DLL Name:\s*(\S+)", pe_dump, re.M)]
    assert imported_dlls, f"Expected Win32 DLL imports in {PROXY_DLL}"
    forbidden_prefixes = ("libgcc_s", "libstdc++", "libwinpthread", "libssp", "libgomp")
    leaked = [d for d in imported_dlls if d.startswith(forbidden_prefixes)]
    assert not leaked, f"Forbidden MinGW runtime DLL imports in {PROXY_DLL}: {leaked}"
    for sym in def_exports:
        assert re.search(rf"\b{re.escape(sym)}\b", pe_dump), f"Missing export {sym} in {PROXY_DLL}"


def _verify_dbghelp_mock_dll_multiarg_forwarding():
    """Compile a real PE64 mock target dbghelp DLL + real PE64 proxy dbghelp.dll
    linked from dbghelp_proxy_win64.o + dbghelp.def, and verify cold lazy
    LoadLibraryA/GetProcAddress resolution + hot cached forwarding for 3-arg
    SymInitialize, 7-arg MiniDumpWriteDump, 9-arg StackWalk64, and 10-arg
    StackWalkEx / SymFindFileInPath.
    """
    mock_target_c = r"""
#include <windows.h>
#include <stdint.h>

__declspec(dllexport) BOOL WINAPI SymInitialize(HANDLE hProcess, PCSTR path, BOOL invade) {
  return (hProcess == (HANDLE)(uintptr_t)0x1111222233334444ULL &&
          path == (PCSTR)(uintptr_t)0x5555666677778888ULL &&
          invade == 1) ? 1 : 0;
}

__declspec(dllexport) BOOL WINAPI MiniDumpWriteDump(
    HANDLE a0, DWORD a1, HANDLE a2, DWORD a3, PVOID a4, PVOID a5, PVOID a6) {
  return (a0 == (HANDLE)(uintptr_t)0xA000000000000001ULL &&
          a1 == 0xA1A1A1A1UL &&
          a2 == (HANDLE)(uintptr_t)0xA200000000000003ULL &&
          a3 == 0xA3A3A3A3UL &&
          a4 == (PVOID)(uintptr_t)0xA400000000000005ULL &&
          a5 == (PVOID)(uintptr_t)0xA500000000000006ULL &&
          a6 == (PVOID)(uintptr_t)0xA600000000000007ULL) ? 77 : 0;
}

__declspec(dllexport) BOOL WINAPI StackWalk64(
    DWORD a0, HANDLE a1, HANDLE a2, PVOID a3, PVOID a4,
    PVOID a5, PVOID a6, PVOID a7, PVOID a8) {
  return (a0 == 0x8664UL &&
          a1 == (HANDLE)(uintptr_t)0xB100000000000001ULL &&
          a2 == (HANDLE)(uintptr_t)0xB200000000000002ULL &&
          a3 == (PVOID)(uintptr_t)0xB300000000000003ULL &&
          a4 == (PVOID)(uintptr_t)0xB400000000000004ULL &&
          a5 == (PVOID)(uintptr_t)0xB500000000000005ULL &&
          a6 == (PVOID)(uintptr_t)0xB600000000000006ULL &&
          a7 == (PVOID)(uintptr_t)0xB700000000000007ULL &&
          a8 == (PVOID)(uintptr_t)0xB800000000000008ULL) ? 99 : 0;
}

__declspec(dllexport) BOOL WINAPI StackWalkEx(
    DWORD a0, HANDLE a1, HANDLE a2, PVOID a3, PVOID a4,
    PVOID a5, PVOID a6, PVOID a7, PVOID a8, DWORD a9) {
  return (a0 == 0x8664UL &&
          a1 == (HANDLE)(uintptr_t)0xC100000000000001ULL &&
          a2 == (HANDLE)(uintptr_t)0xC200000000000002ULL &&
          a3 == (PVOID)(uintptr_t)0xC300000000000003ULL &&
          a4 == (PVOID)(uintptr_t)0xC400000000000004ULL &&
          a5 == (PVOID)(uintptr_t)0xC500000000000005ULL &&
          a6 == (PVOID)(uintptr_t)0xC600000000000006ULL &&
          a7 == (PVOID)(uintptr_t)0xC700000000000007ULL &&
          a8 == (PVOID)(uintptr_t)0xC800000000000008ULL &&
          a9 == 0xC9C9C9C9UL) ? 101 : 0;
}
"""
    proxy_host_c = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include "dbghelp_proxy.h"

void *g_dbghelp_procs[SJ_DBGHELP_NUM_EXPORTS] = { 0 };
static HMODULE volatile g_mock_real = NULL;
static volatile LONG g_resolve_count = 0;

__declspec(dllexport) LONG WINAPI sj_test_get_resolve_count(void) {
  return g_resolve_count;
}

void *sj_resolve_dbghelp(uint32_t idx) {
  HMODULE mod;
  FARPROC fn;
  if (idx >= SJ_DBGHELP_NUM_EXPORTS) return NULL;
  InterlockedIncrement(&g_resolve_count);
  mod = (HMODULE)g_mock_real;
  if (!mod) {
    HMODULE loaded = LoadLibraryA("mock_real_dbghelp.dll");
    if (!loaded) return NULL;
    HMODULE prev = (HMODULE)InterlockedCompareExchangePointer(
        (PVOID volatile *)&g_mock_real, loaded, NULL);
    if (prev) { FreeLibrary(loaded); mod = prev; } else { mod = loaded; }
  }
  fn = GetProcAddress(mod, g_dbghelp_names[idx]);
  if (fn) InterlockedExchangePointer(&g_dbghelp_procs[idx], (PVOID)fn);
  return (void *)fn;
}

int starvejit_win64_activate(uintptr_t exe_base) {
  (void)exe_base;
  return 0;
}

int starvejit_engine_self_test(const char *target_exe_utf8) {
  (void)target_exe_utf8;
  return 0;
}
"""
    runner_c = r"""
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>

typedef BOOL (WINAPI *pfn_SymInitialize)(HANDLE, PCSTR, BOOL);
typedef BOOL (WINAPI *pfn_MiniDumpWriteDump)(HANDLE, DWORD, HANDLE, DWORD, PVOID, PVOID, PVOID);
typedef BOOL (WINAPI *pfn_StackWalk64)(DWORD, HANDLE, HANDLE, PVOID, PVOID, PVOID, PVOID, PVOID, PVOID);
typedef BOOL (WINAPI *pfn_StackWalkEx)(DWORD, HANDLE, HANDLE, PVOID, PVOID, PVOID, PVOID, PVOID, PVOID, DWORD);
typedef LONG (WINAPI *pfn_get_cnt)(void);

int main(void) {
  HMODULE h = LoadLibraryA("proxy_dbghelp.dll");
  if (!h) return 10;
  pfn_SymInitialize f3 = (pfn_SymInitialize)GetProcAddress(h, "SymInitialize");
  pfn_MiniDumpWriteDump f7 = (pfn_MiniDumpWriteDump)GetProcAddress(h, "MiniDumpWriteDump");
  pfn_StackWalk64 f9 = (pfn_StackWalk64)GetProcAddress(h, "StackWalk64");
  pfn_StackWalkEx f10 = (pfn_StackWalkEx)GetProcAddress(h, "StackWalkEx");
  pfn_get_cnt fcnt = (pfn_get_cnt)GetProcAddress(h, "sj_test_get_resolve_count");
  if (!f3 || !f7 || !f9 || !f10 || !fcnt) return 11;

  for (int pass = 0; pass < 2; pass++) {
    if (f3((HANDLE)(uintptr_t)0x1111222233334444ULL,
           (PCSTR)(uintptr_t)0x5555666677778888ULL, 1) != 1) return 12 + pass * 10;
    if (f7((HANDLE)(uintptr_t)0xA000000000000001ULL, 0xA1A1A1A1UL,
           (HANDLE)(uintptr_t)0xA200000000000003ULL, 0xA3A3A3A3UL,
           (PVOID)(uintptr_t)0xA400000000000005ULL,
           (PVOID)(uintptr_t)0xA500000000000006ULL,
           (PVOID)(uintptr_t)0xA600000000000007ULL) != 77) return 13 + pass * 10;
    if (f9(0x8664UL,
           (HANDLE)(uintptr_t)0xB100000000000001ULL,
           (HANDLE)(uintptr_t)0xB200000000000002ULL,
           (PVOID)(uintptr_t)0xB300000000000003ULL,
           (PVOID)(uintptr_t)0xB400000000000004ULL,
           (PVOID)(uintptr_t)0xB500000000000005ULL,
           (PVOID)(uintptr_t)0xB600000000000006ULL,
           (PVOID)(uintptr_t)0xB700000000000007ULL,
           (PVOID)(uintptr_t)0xB800000000000008ULL) != 99) return 14 + pass * 10;
    if (f10(0x8664UL,
            (HANDLE)(uintptr_t)0xC100000000000001ULL,
            (HANDLE)(uintptr_t)0xC200000000000002ULL,
            (PVOID)(uintptr_t)0xC300000000000003ULL,
            (PVOID)(uintptr_t)0xC400000000000004ULL,
            (PVOID)(uintptr_t)0xC500000000000005ULL,
            (PVOID)(uintptr_t)0xC600000000000006ULL,
            (PVOID)(uintptr_t)0xC700000000000007ULL,
            (PVOID)(uintptr_t)0xC800000000000008ULL,
            0xC9C9C9C9UL) != 101) return 15 + pass * 10;
    /* Pass 0 resolves 4 symbols lazily; pass 1 hits cached g_dbghelp_procs (still 4). */
    if (fcnt() != 4) return 16 + pass * 10;
  }
  printf("MOCK_DLL_MULTIARG_OK resolves=%ld\n", (long)fcnt());
  return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="sj_proxy_c_unit_") as td:
        # 1. Run standalone 200-export + .pdata + PAGE_NOACCESS guard + XMM test executable.
        unit_exe = os.path.join(td, "test_dbghelp_proxy_c.exe")
        run([
            WIN64_CC, "-O2", "-Wall", "-Wextra", "-Werror", "-funwind-tables",
            "-I" + os.path.join(ROOT, "dst", "inject"),
            os.path.join(ROOT, "tests", "c_api", "dst_win64", "test_dbghelp_proxy_c.c"),
            PROXY_OBJ,
            "-static", "-static-libgcc", "-o", unit_exe,
        ])
        unit_out = run([WINE, unit_exe], env=wine_env())
        assert "DBGHELP_PROXY_C_OK exports=200 pdata_slow=201" in unit_out, unit_out

        # 2. Build mock target DLL + real PE64 proxy DLL (using production dbghelp_proxy_win64.o + dbghelp.def) + runner.
        mock_c_path = os.path.join(td, "mock_target.c")
        host_c_path = os.path.join(td, "proxy_host.c")
        host_def_path = os.path.join(td, "proxy_test.def")
        run_c_path = os.path.join(td, "runner.c")
        open(mock_c_path, "w").write(mock_target_c)
        open(host_c_path, "w").write(proxy_host_c)
        def_txt = open(PROXY_DEF, "r", encoding="utf-8").read().rstrip() + "\n  sj_test_get_resolve_count\n"
        open(host_def_path, "w").write(def_txt)
        open(run_c_path, "w").write(runner_c)

        run([WIN64_CC, "-O2", "-shared", "-static", "-static-libgcc", mock_c_path,
             "-o", os.path.join(td, "mock_real_dbghelp.dll")])
        run([WIN64_CC, "-O2", "-shared", "-static", "-static-libgcc",
             "-I" + os.path.join(ROOT, "dst", "inject"),
             host_c_path, PROXY_OBJ, host_def_path,
             "-Wl,--enable-stdcall-fixup",
             "-o", os.path.join(td, "proxy_dbghelp.dll")])
        runner_exe = os.path.join(td, "runner.exe")
        run([WIN64_CC, "-O2", "-static", "-static-libgcc", run_c_path, "-o", runner_exe])
        res = capture([WINE, runner_exe], cwd=td, env=wine_env(), timeout=30)
        assert res.returncode == 0 and "MOCK_DLL_MULTIARG_OK resolves=4" in res.stdout, (
            f"Mock multi-arg DLL forwarding failed ({res.returncode}): {res.stdout}\n{res.stderr}"
        )


def test_dbghelp_proxy():
    if not os.path.isfile(PROXY_DLL) or not WIN64_CC:
        print("  [SKIP] Win64 dbghelp.dll proxy forwarding test (missing dbghelp.dll or mingw gcc)")
        return
    _verify_dbghelp_proxy_codegen_and_pdata()
    _verify_dbghelp_mock_dll_multiarg_forwarding()
    c_src = r"""
#include <windows.h>
#include <dbghelp.h>
#include <stdio.h>

static int g_cb_count = 0;

static BOOL CALLBACK my_cb(PVOID param, PMINIDUMP_CALLBACK_INPUT input,
                           PMINIDUMP_CALLBACK_OUTPUT output) {
  (void)input; (void)output;
  if (param == (PVOID)0x12345678ULL) g_cb_count++;
  return TRUE;
}

int main(void) {
  typedef int (*pfn_self_test)(const char *);
  typedef int (*pfn_activate)(uintptr_t);
  HMODULE h = GetModuleHandleA("dbghelp.dll");
  char modpath[MAX_PATH] = {0};
  pfn_self_test fn_st;
  pfn_activate fn_act;
  GetModuleFileNameA(h, modpath, MAX_PATH);
  if (!strstr(modpath, "proxy_test")) {
    printf("FAIL: unexpected dbghelp path: %s\n", modpath);
    return 10;
  }
  fn_st = (pfn_self_test)(void *)GetProcAddress(h, "starvejit_engine_self_test");
  fn_act = (pfn_activate)(void *)GetProcAddress(h, "starvejit_win64_activate");
  if (!fn_st || !fn_act || fn_st(NULL) != 1) {
    printf("FAIL: missing or broken updater exports in dbghelp.dll\n");
    return 13;
  }
  BOOL init_ok = SymInitialize(GetCurrentProcess(), NULL, FALSE);
  MINIDUMP_CALLBACK_INFORMATION cbi;
  cbi.CallbackRoutine = my_cb;
  cbi.CallbackParam = (PVOID)0x12345678ULL;
  HANDLE hf = CreateFileA("proxy_test.dmp", GENERIC_WRITE, 0, NULL,
                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (hf == INVALID_HANDLE_VALUE) return 11;
  BOOL dump_ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(),
                                   hf, MiniDumpNormal, NULL, NULL, &cbi);
  DWORD sz = GetFileSize(hf, NULL);
  CloseHandle(hf);
  BOOL clean_ok = SymCleanup(GetCurrentProcess());
  printf("PROXY_OK init=%d dump=%d sz=%lu cb=%d clean=%d\n",
         init_ok, dump_ok, (unsigned long)sz, g_cb_count, clean_ok);
  return (init_ok && dump_ok && sz > 0 && g_cb_count > 0 && clean_ok) ? 0 : 12;
}
"""
    with tempfile.TemporaryDirectory(prefix="sj_proxy_test_") as td:
        pdir = os.path.join(td, "proxy_test")
        os.makedirs(pdir)
        shutil.copy2(PROXY_DLL, os.path.join(pdir, "dbghelp.dll"))
        c_path = os.path.join(pdir, "t.c")
        exe_path = os.path.join(pdir, "t.exe")
        open(c_path, "w").write(c_src)
        run([WIN64_CC, "-O2", c_path, "-ldbghelp", "-o", exe_path])
        env = wine_env(dll_overrides="dbghelp=n,b")
        res = capture([WINE, exe_path], cwd=pdir, env=env, timeout=30)
        assert res.returncode == 0, f"dbghelp proxy test failed ({res.returncode}): {res.stdout}\n{res.stderr}"
        assert "PROXY_OK" in res.stdout, f"Missing PROXY_OK: {res.stdout}"
        # Also verify native-only override (no builtin system32 dbghelp) returns cleanly without infinite loop
        env_n = wine_env(dll_overrides="dbghelp=n")
        res_n = capture([WINE, exe_path], cwd=pdir, env=env_n, timeout=15)
        assert res_n.returncode == 12, f"Expected clean rc=12 with dbghelp=n, got {res_n.returncode}"
    print("  [PASS] Win64 dbghelp.dll pure-C proxy (200 zero-stack tail stubs, 200 .pdata slow resolvers, 0 MinGW DLLs, 1..10 arg + guard-page + XMM + MiniDumpWriteDump/StackWalk64)")


def test_install_uninstall_scripts():
    if not os.path.isfile(PROXY_DLL):
        print("  [SKIP] Win64 install/uninstall script test (missing dbghelp.dll)")
        return
    with tempfile.TemporaryDirectory(prefix="sj_inst_test_") as td:
        dst_dir = os.path.join(td, "dst")
        os.makedirs(os.path.join(dst_dir, "bin64"))
        open(os.path.join(dst_dir, "bin64", "dontstarve_steam_x64.exe"), "wb").write(b"MZ")
        compat_dir = os.path.join(td, "compat")
        os.makedirs(os.path.join(compat_dir, "pfx"))
        reg_path = os.path.join(compat_dir, "pfx", "user.reg")
        orig_reg = (
            'WINE REGISTRY Version 2\n'
            '[Software\\\\Wine\\\\AppDefaults\\\\dontstarve_steam_x64.exe\\\\DllOverrides] 1700000000\n'
            '#time=1da000000000000\n'
            '"dinput8"="native,builtin"\n'
            '"winmm"="native"\n'
            '\n'
            '[Software\\\\Wine\\\\DllOverrides] 1700000000\n'
            '"foo"="bar"\n'
        )
        open(reg_path, "w").write(orig_reg)

        run([INSTALL_SH, dst_dir, compat_dir])
        after1 = open(reg_path).read()
        assert os.path.isfile(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        assert '"dinput8"="native,builtin"' in after1, "install wiped dinput8!"
        assert '"winmm"="native"' in after1, "install wiped winmm!"
        assert '#time=1da000000000000' in after1, "install wiped #time!"
        assert after1.count('"dbghelp"="native,builtin"') == 2, f"expected 2 dbghelp entries:\n{after1}"

        # Idempotency check
        run([INSTALL_SH, dst_dir, compat_dir])
        after2 = open(reg_path).read()
        assert after2 == after1, "install is not idempotent!"

        # Simulate Wine adding a #time=... metadata line under the server DllOverrides section.
        srv_hdr = '[Software\\\\Wine\\\\AppDefaults\\\\dontstarve_dedicated_server_nullrenderer_x64.exe\\\\DllOverrides]'
        idx = after1.index(srv_hdr)
        nl = after1.index('\n', idx) + 1
        open(reg_path, "w").write(after1[:nl] + "#time=1da000000000001\n" + after1[nl:])

        # Uninstall must preserve dinput8/winmm section while removing #time-only server section
        run([UNINSTALL_SH, dst_dir, compat_dir])
        after_un = open(reg_path).read()
        assert not os.path.exists(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        assert '"dbghelp"' not in after_un, f"uninstall left dbghelp:\n{after_un}"
        assert '"dinput8"="native,builtin"' in after_un, f"uninstall wiped dinput8:\n{after_un}"
        assert '"winmm"="native"' in after_un, f"uninstall wiped winmm:\n{after_un}"
        assert 'dontstarve_dedicated_server_nullrenderer_x64.exe' not in after_un, f"uninstall left empty server section:\n{after_un}"
        assert '#time=1da000000000001' not in after_un, f"uninstall left orphan #time:\n{after_un}"
        assert '"foo"="bar"' in after_un
        # Proton uninstall must clean StarveJIT/ and user.reg even if dbghelp.dll is deleted
        run([INSTALL_SH, dst_dir, compat_dir])
        os.makedirs(os.path.join(dst_dir, "bin64", "StarveJIT"), exist_ok=True)
        for fn in ("StarveJITReporter.exe", "reporter.version", "dsn.txt"):
            open(os.path.join(dst_dir, "bin64", "StarveJIT", fn), "wb").write(b"fixture")
        os.remove(os.path.join(dst_dir, "bin64", "dbghelp.dll"))
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert not os.path.exists(os.path.join(dst_dir, "bin64", "StarveJIT")), "uninstall leaked StarveJIT/!"
        assert not os.path.exists(reg_path + ".starvejit.json"), "uninstall leaked user.reg.starvejit.json!"
        assert '"dbghelp"' not in open(reg_path).read(), "uninstall leaked dbghelp override!"
        # Verify Windows installer/uninstaller .bat strict CRLF + ASCII-only & install.ps1 ASCII-only
        for bat_name in ("starvejit-dst-win64-install.bat", "starvejit-dst-win64-uninstall.bat"):
            bat_bytes = open(os.path.join(ROOT, "dst", "scripts", bat_name), "rb").read()
            assert bat_bytes.replace(b"\r\n", b"").count(b"\n") == 0, f"{bat_name} has bare LF!"
            assert bat_bytes.replace(b"\r\n", b"").count(b"\r") == 0, f"{bat_name} has bare CR!"
            assert not bat_bytes.startswith(b"\xef\xbb\xbf"), f"{bat_name} must not have UTF-8 BOM!"
            assert all(b < 128 for b in bat_bytes), f"{bat_name} must be strictly ASCII-only!"
        ps1_bytes = open(os.path.join(ROOT, "tools", "install.ps1"), "rb").read()
        assert ps1_bytes.isascii(), "tools/install.ps1 must be ASCII without a BOM for irm | iex!"
        # A third-party proxy must survive an upgrade and repeated removal.
        dll = os.path.join(dst_dir, "bin64", "dbghelp.dll")
        original = b"other DLL with a reference to StarveJIT"
        with open(dll, "wb") as f:
            f.write(original)
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert open(dll, "rb").read() == original
        os.remove(reg_path + ".starvejit.bak")
        with open(reg_path, "w") as f:
            f.write(orig_reg.replace('"winmm"', '"dbghelp"="builtin"\n"winmm"'))
        run([INSTALL_SH, dst_dir, compat_dir])
        run([INSTALL_SH, dst_dir, compat_dir])
        run([UNINSTALL_SH, dst_dir, compat_dir])
        run([UNINSTALL_SH, dst_dir, compat_dir])
        assert open(dll, "rb").read() == original
        assert '"dbghelp"="builtin"' in open(reg_path).read()
        with open(dll + ".bak", "wb") as f:
            f.write(b"older backup")
        assert capture([INSTALL_SH, dst_dir, compat_dir], os.environ, 30).returncode != 0
        assert open(dll, "rb").read() == original
        assert open(dll + ".bak", "rb").read() == b"older backup"
    print("  [PASS] Win64 install/uninstall scripts (preserves existing DllOverrides, idempotent, clean removal)")


def test_wine_headless_env():
    with mock.patch.dict(
        os.environ,
        {
            "DISPLAY": ":0",
            "WAYLAND_DISPLAY": "wayland-0",
            "WAYLAND_SOCKET": "7",
            "WINEDEBUG": "+all",
            "WINEDLLOVERRIDES": "winmm=n,b;mscoree=b",
        },
        clear=False,
    ):
        env = wine_env()
        assert env["DISPLAY"] == "", f"DISPLAY leaked: {env['DISPLAY']!r}"
        assert env["WAYLAND_DISPLAY"] == "", f"WAYLAND_DISPLAY leaked: {env['WAYLAND_DISPLAY']!r}"
        assert "WAYLAND_SOCKET" not in env, "WAYLAND_SOCKET leaked"
        assert env["WINEDEBUG"] == "-all", f"Unexpected WINEDEBUG: {env['WINEDEBUG']!r}"
        assert env["STARVEJIT_REPORTS"] == "0"
        assert env["WINEDLLOVERRIDES"] == "mscoree=;mshtml=;winmm=n,b", env["WINEDLLOVERRIDES"]

        env_dbg = wine_env(
            extra_env={"DISPLAY": ":1", "WAYLAND_DISPLAY": "wayland-1", "WINEDLLOVERRIDES": "version=n"},
            dll_overrides="dbghelp=n,b",
        )
        assert env_dbg["DISPLAY"] == ""
        assert env_dbg["WAYLAND_DISPLAY"] == ""
        assert env_dbg["WINEDLLOVERRIDES"] == "mscoree=;mshtml=;winmm=n,b;version=n;dbghelp=n,b", (
            env_dbg["WINEDLLOVERRIDES"]
        )
    with mock.patch.dict(os.environ, {}, clear=False):
        os.environ.pop("WINEDLLOVERRIDES", None)
        assert wine_env()["WINEDLLOVERRIDES"] == "mscoree=;mshtml="
    print("  [PASS] Wine headless env isolation (DISPLAY=\"\", WAYLAND_DISPLAY=\"\", mscoree=;mshtml=)")


def test_vm_src_out_of_tree_clean():
    if not os.path.isdir(VM_WIN64_BUILD_INC):
        return
    vm_src = Path(ROOT) / "vm" / "src"
    forbidden = []
    for p in vm_src.rglob("*"):
        if not p.is_file():
            continue
        rel = p.relative_to(vm_src).as_posix()
        if (
            rel == ".target"
            or p.suffix in (".o", ".a", ".so", ".dll", ".exe")
            or rel in (
                "luajit",
                "luajit_relver.txt",
                "lj_bcdef.h",
                "lj_ffdef.h",
                "lj_libdef.h",
                "lj_recdef.h",
                "lj_folddef.h",
                "host/minilua",
                "host/buildvm",
                "host/buildvm_arch.h",
                "jit/vmdef.lua",
            )
        ):
            forbidden.append(rel)
    assert not forbidden, f"In-tree build artifacts leaked into vm/src/: {forbidden}"
    print("  [PASS] Out-of-tree Win64 VM build isolation (zero .o/.a/.exe/.target/internal headers in vm/src/)")


def main():
    print(f"=== StarveJIT Windows x86-64 Conformance Suite (wine={WINE}) ===")
    test_wine_headless_env()
    test_vm_src_out_of_tree_clean()
    assert os.path.isfile(SJ_EXE), f"Missing {SJ_EXE} — run 'make vm-win64' first"
    ver = run_sj(["-e", "assert(_VERSION == 'Lua 5.1' and _G.jit == nil and starvejit and starvejit.status()); print('OK')"]).strip()
    assert ver == "OK", f"Unexpected version/stealth check: {ver!r}"
    print("  [PASS] Win64 version & stealth (_VERSION=='Lua 5.1', _G.jit==nil, starvejit.status()==true)")
    conformance_tests = discover_conformance_tests()
    assert len(conformance_tests) >= 42, f"Expected >=42 conformance tests, found {len(conformance_tests)}"
    for rel, path, marker in conformance_tests:
        base = os.path.basename(path)
        if base == "test_mjit_rearm.lua":
            with tempfile.TemporaryDirectory() as td:
                bc = os.path.join(td, "rearm.luac")
                run([LUAC51, "-o", bc, path])
                for case in (path, bc):
                    assert marker in run_sj([case], extra_env={"STARVEJIT_MJIT": "1", "STARVEJIT_MJIT_HOTFUNC": "4"})
            print(f"  [PASS] {rel} (Win64 MJIT off / on / flush, source + .luac)")
        elif base == "test_mjit_tree.lua":
            with tempfile.TemporaryDirectory() as td:
                bytecode = os.path.join(td, "tree.luac")
                stripped = os.path.join(td, "tree-stripped.luac")
                run([LUAC51, "-o", bytecode, path])
                run([LUAC51, "-s", "-o", stripped, path])
                for case in (path, bytecode, stripped):
                    for enabled in ("0", "1"):
                        assert marker in run_sj([case], extra_env={"STARVEJIT_MJIT": enabled, "STARVEJIT_MJIT_HOTFUNC": "4", "EXPECT_TREE": "0"})
                    assert marker in run_sj(["-joff", case])
            print(f"  [PASS] {rel} (Win64 source, .luac, stripped .luac; MJIT=0/1 + -joff)")
        else:
            test_lua_file(path, marker, also_mjit0=True)
    print(f"  [OK] Win64 conformance discovery: {len(conformance_tests)}/{len(conformance_tests)} tests passed")

    rounds_dir = os.path.join(ROOT, "tests", "conformance", "rounds")
    for fname, marker in (
        ("test_r3_tnew.lua", "CONFORMANCE_R3_TNEW_OK"),
        ("test_r10_vm_opt.lua", "CONFORMANCE_R10_VM_OPT_OK"),
        ("test_r11_vm_opt.lua", "CONFORMANCE_R11_VM_OPT_OK"),
        ("test_r12_vm_opt.lua", "CONFORMANCE_R12_VM_OPT_OK"),
    ):
        p = os.path.join(rounds_dir, fname)
        assert marker in run_sj([p], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"}), f"{fname} (Win64 PRESIZE=1 JIT) failed"
        assert marker in run_sj(["-joff", p], extra_env={"STARVEJIT_TNEW_PRESIZE": "1"}), f"{fname} (Win64 PRESIZE=1 interp) failed"
        print(f"  [PASS] rounds/{fname} (Win64 STARVEJIT_TNEW_PRESIZE=1 JIT/interp)")
    test_hostile_luac()
    test_cross_vm_dump_and_260k()
    test_jit_speedup()
    test_win64_gather()
    test_cvm_unwind_win64()
    test_win64_dedi_teardown_and_veh()
    test_dbghelp_proxy()
    test_install_uninstall_scripts()
    print("=== ALL WIN64 CONFORMANCE TESTS PASSED! ===")


if __name__ == "__main__":
    main()
