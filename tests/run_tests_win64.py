#!/usr/bin/env python3
"""StarveJIT Windows x86-64 Conformance & Regression Test Runner (PLAT-2).

Runs bin/starvejit.exe under Wine or Proton Wine and verifies full Lua 5.1
source + precompiled .luac parity, hostile .luac rejection, cross-VM
string.dump() -> native lua5.1, 260k constants, and JIT speedup.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ_EXE = os.path.join(ROOT, "bin", "starvejit.exe")
LUAC51 = "luac5.1"
LUA51 = "lua5.1"


def find_wine():
    candidates = [
        os.environ.get("STARVEJIT_WINE"),
        "/mnt/data/SteamLibrary/steamapps/common/Proton - Experimental/files/bin/wine64",
        "/mnt/data/SteamLibrary/steamapps/common/Proton - Experimental/files/bin/wine",
        shutil.which("wine64"),
        shutil.which("wine"),
    ]
    for c in candidates:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return c
    raise RuntimeError("No Wine/Proton runtime found for Win64 testing")


WINE = find_wine()


def wine_env():
    env = os.environ.copy()
    env["WINEDEBUG"] = "-all"
    env.setdefault("DISPLAY", "")
    return env


def run(cmd, env=None, timeout=60):
    res = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout.replace("\r\n", "\n")


def run_sj(args, timeout=60):
    return run([WINE, SJ_EXE] + args, env=wine_env(), timeout=timeout)


def test_lua_file(path, expected_marker):
    name = os.path.basename(path)
    out = run_sj([path])
    assert expected_marker in out, f"{name} (Win64 JIT): missing {expected_marker}"
    out = run_sj(["-joff", path])
    assert expected_marker in out, f"{name} (Win64 -joff): missing {expected_marker}"
    with tempfile.TemporaryDirectory() as td:
        bc = os.path.join(td, name + ".luac")
        run([LUAC51, "-o", bc, path])
        out = run_sj([bc])
        assert expected_marker in out, f"{name} (Win64 .luac JIT): missing {expected_marker}"
        out = run_sj(["-joff", bc])
        assert expected_marker in out, f"{name} (Win64 .luac -joff): missing {expected_marker}"
    print(f"  [PASS] {name} (Win64 source JIT/interp + .luac JIT/interp)")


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


def main():
    print(f"=== StarveJIT Windows x86-64 Conformance Suite (wine={WINE}) ===")
    assert os.path.isfile(SJ_EXE), f"Missing {SJ_EXE} — run 'make vm-win64' first"
    ver = run_sj(["-e", "assert(_VERSION == 'Lua 5.1' and _G.jit == nil and starvejit and starvejit.status()); print('OK')"]).strip()
    assert ver == "OK", f"Unexpected version/stealth check: {ver!r}"
    print("  [PASS] Win64 version & stealth (_VERSION=='Lua 5.1', _G.jit==nil, starvejit.status()==true)")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_lua51_core.lua"),
                  "CONFORMANCE_LUA51_CORE_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_dst_quirks.lua"),
                  "CONFORMANCE_DST_QUIRKS_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_edge_cases.lua"),
                  "CONFORMANCE_EDGE_CASES_OK")
    test_hostile_luac()
    test_cross_vm_dump_and_260k()
    test_jit_speedup()
    print("=== ALL WIN64 CONFORMANCE TESTS PASSED! ===")


if __name__ == "__main__":
    main()
