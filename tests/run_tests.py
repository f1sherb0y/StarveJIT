#!/usr/bin/env python3
"""StarveJIT Standalone Conformance & Regression Test Runner (VER-1)."""

import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SJ = os.path.join(ROOT, "bin", "starvejit")
LUAC51 = "luac5.1"
LUA51 = "lua5.1"


def run(cmd, env=None, timeout=30):
    res = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=timeout)
    if res.returncode != 0:
        raise RuntimeError(
            f"Command failed ({res.returncode}): {' '.join(cmd)}\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )
    return res.stdout


def test_lua_file(path, expected_marker, also_luac=True):
    name = os.path.basename(path)
    # 1. Source with JIT ON
    out = run([SJ, path])
    assert expected_marker in out, f"{name} (JIT): missing {expected_marker}"
    # 2. Source with JIT OFF (-joff)
    out = run([SJ, "-joff", path])
    assert expected_marker in out, f"{name} (-joff): missing {expected_marker}"
    if also_luac:
        with tempfile.TemporaryDirectory() as td:
            bc = os.path.join(td, name + ".luac")
            run([LUAC51, "-o", bc, path])
            # 3. Precompiled .luac with JIT ON
            out = run([SJ, bc])
            assert expected_marker in out, f"{name} (.luac JIT): missing {expected_marker}"
            # 4. Precompiled .luac with JIT OFF
            out = run([SJ, "-joff", bc])
            assert expected_marker in out, f"{name} (.luac -joff): missing {expected_marker}"
    print(f"  [PASS] {name} (source JIT/interp + .luac JIT/interp)")


def test_c_api_embed():
    src = os.path.join(ROOT, "tests", "c_api", "test_embed.c")
    inc = os.path.join(ROOT, "vm", "src")
    lib_a = os.path.join(ROOT, "lib", "libstarvejit.a")
    lib_dir = os.path.join(ROOT, "lib")
    with tempfile.TemporaryDirectory() as td:
        luac_f = os.path.join(td, "sum10.luac")
        lua_f = os.path.join(td, "sum10.lua")
        open(lua_f, "w").write("local s=0; for i=1,10 do s=s+i end; return s\n")
        run([LUAC51, "-o", luac_f, lua_f])

        # Static link test against libstarvejit.a
        bin_static = os.path.join(td, "test_embed_static")
        run(["gcc", "-O2", f"-I{inc}", src, lib_a, "-lm", "-ldl", "-o", bin_static])
        out = run([bin_static, luac_f])
        assert "C_API_EMBED_OK" in out

        # Dynamic link test against libstarvejit.so
        bin_dyn = os.path.join(td, "test_embed_dyn")
        run(["gcc", "-O2", f"-I{inc}", src, f"-L{lib_dir}", "-lstarvejit",
             f"-Wl,-rpath,{lib_dir}", "-lm", "-ldl", "-o", bin_dyn])
        out = run([bin_dyn, luac_f])
        assert "C_API_EMBED_OK" in out
    print("  [PASS] C-API embeddable library (libstarvejit.a + libstarvejit.so)")


def test_260k_constants():
    with tempfile.TemporaryDirectory() as td:
        p = os.path.join(td, "bigk.lua")
        bc = os.path.join(td, "bigk.luac")
        lines = ["local function bigk()", "  local t = {"]
        for i in range(260000):
            lines.append(f'    "k{i}",')
        lines += ["  }", "  return #t, t[1], t[131072], t[260000]", "end", "print(bigk())"]
        open(p, "w").write("\n".join(lines))
        run([LUAC51, "-o", bc, p])

        out_l51 = run([LUA51, p]).strip()
        out_sj_src = run([SJ, p]).strip()
        out_sj_bc = run([SJ, bc]).strip()
        assert out_sj_src == out_l51, f"260k src mismatch: {out_sj_src} vs {out_l51}"
        assert out_sj_bc == out_l51, f"260k .luac mismatch: {out_sj_bc} vs {out_l51}"
    print("  [PASS] PR-2 260,000 constants in single function (source + .luac vs lua5.1)")


def test_real_dst_scripts():
    dst_scripts = "/home/fish/Code/DST-Modding/dst_source/scripts"
    strict_p = os.path.join(dst_scripts, "strict.lua")
    dumper_p = os.path.join(dst_scripts, "dumper.lua")
    metaclass_p = os.path.join(dst_scripts, "metaclass.lua")
    if not os.path.exists(strict_p):
        print("  [SKIP] Real DST scripts not present")
        return
    script = f"""
dofile({strict_p!r})
global("DataDumper", "TestGlobal")
TestGlobal = 123
assert(not pcall(function() UNDECLARED_XYZ = 1 end))
dofile({dumper_p!r})
local s = DataDumper({{ a = 1, b = "hello", c = function(x) return x + 1 end }}, nil, false)
local t = assert(loadstring(s))()
assert(t.a == 1 and t.b == "hello" and t.c(9) == 10)
print("REAL_DST_SCRIPTS_OK")
"""
    out_sj = run([SJ, "-e", script]).strip()
    out_l51 = run([LUA51, "-e", script]).strip()
    assert out_sj == "REAL_DST_SCRIPTS_OK" and out_l51 == "REAL_DST_SCRIPTS_OK"
    print("  [PASS] Real DST scripts/strict.lua + scripts/dumper.lua (function serialization!)")


def test_require_luac():
    with tempfile.TemporaryDirectory() as td:
        mod_src = os.path.join(td, "mymod_src.lua")
        mod_luac = os.path.join(td, "mymod.lua")
        open(mod_src, "w").write("local M = {}; function M.add(a, b) return a + b end; return M\n")
        run([LUAC51, "-o", mod_luac, mod_src])
        script = f"""
package.path = {os.path.join(td, '?.lua')!r} .. ";" .. package.path
local M = require("mymod")
assert(M.add(19, 23) == 42)
print("REQUIRE_LUAC_OK")
"""
        assert run([SJ, "-e", script]).strip() == "REQUIRE_LUAC_OK"
        assert run([SJ, "-joff", "-e", script]).strip() == "REQUIRE_LUAC_OK"
    print("  [PASS] FR-2 require() loading precompiled .luac module via package.loaders")


def test_dst_bindings():
    src = os.path.join(ROOT, "tests", "dst", "test_dst_bindings.c")
    vm_inc = os.path.join(ROOT, "vm", "src")
    dst_inc = os.path.join(ROOT, "dst")
    dst_lib = os.path.join(ROOT, "lib", "libstarvejit_dst_bindings.a")
    sj_lib = os.path.join(ROOT, "lib", "libstarvejit.a")
    with tempfile.TemporaryDirectory() as td:
        data_root = os.path.join(td, "data")
        mods_root = os.path.join(td, "mods")
        os.makedirs(os.path.join(data_root, "scripts"), exist_ok=True)
        os.makedirs(os.path.join(data_root, "unsafedata"), exist_ok=True)
        os.makedirs(os.path.join(mods_root, "testmod"), exist_ok=True)

        open(os.path.join(data_root, "scripts", "hello.lua"), "w").write(
            "local x = ...; return (x or 0) + 42\n"
        )
        open(os.path.join(data_root, "scripts", "bad_syntax.lua"), "w").write(
            "local x = ((\n"
        )
        mod_src = os.path.join(td, "modmain_src.lua")
        mod_luac = os.path.join(mods_root, "testmod", "modmain.lua")
        open(mod_src, "w").write(
            "local function f(...) return (arg[1] or 0) + (arg[3] or 0) end\n"
            "return f(...)\n"
        )
        run([LUAC51, "-o", mod_luac, mod_src])

        test_bin = os.path.join(td, "test_dst_bindings")
        run(["gcc", "-O2", f"-I{vm_inc}", f"-I{dst_inc}", src, dst_lib, sj_lib,
             "-lm", "-ldl", "-o", test_bin])
        out = run([test_bin, data_root, mods_root])
        assert "DST_BINDINGS_OK" in out
    print("  [PASS] PR-7 DST bindings (kleiloadlua .lua/.luac, kleifileexists, kleiregistermods, io.open sandbox, crash traceback)")


def main():
    print("=== StarveJIT Standalone Conformance Suite (VER-1) ===")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_lua51_core.lua"),
                  "CONFORMANCE_LUA51_CORE_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_dst_quirks.lua"),
                  "CONFORMANCE_DST_QUIRKS_OK")
    test_lua_file(os.path.join(ROOT, "tests", "conformance", "test_edge_cases.lua"),
                  "CONFORMANCE_EDGE_CASES_OK")
    test_require_luac()
    test_260k_constants()
    test_c_api_embed()
    test_dst_bindings()
    test_real_dst_scripts()
    print("=== ALL CONFORMANCE TESTS PASSED! ===")


if __name__ == "__main__":
    main()
