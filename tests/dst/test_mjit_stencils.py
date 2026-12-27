#!/usr/bin/env python3
"""
Unit & invariant tests for StarveJIT Phase 1B Clang Copy-and-Patch MJIT Stencils.

Covers:
  1. `tools/stencils/gen_stencils.py --check` zero-drift verification.
  2. ELF64 (`linux_x64`) & Win64 COFF64 (`win64_x64`) stencil/relocation/unwind extraction.
  3. Fallthrough `jmp __sj_cont_next` stripping on hot stencils vs retention on `*_cold` / frame stencils.
  4. Complete retirement of `STUB_WIN64_CCALL` and raw x86-64 hex byte emitters in `vm/src/mjit/`.
"""

from __future__ import annotations

import importlib.util
import pathlib
import subprocess
import sys
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
GEN_SCRIPT = REPO_ROOT / "tools" / "stencils" / "gen_stencils.py"
MJIT_DIR = REPO_ROOT / "vm" / "src" / "mjit"
MJIT_STENCILS_DIR = MJIT_DIR / "stencils"
TOOLS_STENCILS_DIR = REPO_ROOT / "tools" / "stencils"


def load_gen_module():
    spec = importlib.util.spec_from_file_location("gen_stencils", GEN_SCRIPT)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules["gen_stencils"] = mod
    spec.loader.exec_module(mod)
    return mod


class TestMjitStencils(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.gen = load_gen_module()

    def test_check_zero_drift(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(GEN_SCRIPT), "--check"],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
        )
        self.assertEqual(
            proc.returncode,
            0,
            f"gen_stencils.py --check failed:\nstdout={proc.stdout}\nstderr={proc.stderr}",
        )
        self.assertIn("0 drift", proc.stdout)

    def test_fallthrough_stripping_rules(self) -> None:
        gen = self.gen
        # Hot stencil ending in `e9 00 00 00 00` targeting `__sj_cont_next` +0 is stripped.
        hot_fn = gen.StencilFunc(
            name="stencil_BC_TEST",
            code=b"\x48\x89\xc7\xe9\x00\x00\x00\x00",
            relocs=[gen.Reloc(offset=4, kind="SJ_REL_PC32", sym="__sj_cont_next", addend=0)],
            is_frame=False,
        )
        stripped = gen.strip_hot_fallthrough(hot_fn)
        self.assertEqual(stripped.code, b"\x48\x89\xc7")
        self.assertEqual(stripped.relocs, [])

        # Cold stencil MUST preserve trailing `jmp __sj_cont_next` so it jumps back to hot code.
        cold_fn = gen.StencilFunc(
            name="stencil_BC_TEST_cold",
            code=b"\x48\x89\xc7\xe9\x00\x00\x00\x00",
            relocs=[gen.Reloc(offset=4, kind="SJ_REL_PC32", sym="__sj_cont_next", addend=0)],
            is_frame=False,
        )
        kept_cold = gen.strip_hot_fallthrough(cold_fn)
        self.assertEqual(kept_cold.code, cold_fn.code)
        self.assertEqual(len(kept_cold.relocs), 1)

        # Frame stencil MUST preserve trailing `jmp`.
        frame_fn = gen.StencilFunc(
            name="sj_frame_test",
            code=b"\x48\x89\xc7\xe9\x00\x00\x00\x00",
            relocs=[gen.Reloc(offset=4, kind="SJ_REL_PC32", sym="__sj_cont_next", addend=0)],
            is_frame=True,
        )
        kept_frame = gen.strip_hot_fallthrough(frame_fn)
        self.assertEqual(kept_frame.code, frame_fn.code)

    def test_generated_slices_and_unwind_metadata(self) -> None:
        files = self.gen.generate_all("clang")
        self.assertIn("stencils_common.inc", files)
        self.assertIn("stencils_linux_x64_1.inc", files)
        self.assertIn("stencils_linux_x64_2.inc", files)
        self.assertIn("stencils_win64_x64_1.inc", files)
        self.assertIn("stencils_win64_x64_2.inc", files)

        # Verify compiler-extracted DWARF & Win64 SEH unwind arrays exist.
        self.assertIn("sj_mjit_eh_cie", files["stencils_linux_x64_2.inc"])
        self.assertIn("sj_mjit_eh_fde_sj_method_shell", files["stencils_linux_x64_2.inc"])
        self.assertIn("sj_mjit_win64_uw_sj_arena_ext_bridge", files["stencils_win64_x64_2.inc"])
        self.assertIn("sj_mjit_win64_uw_sj_method_shell", files["stencils_win64_x64_2.inc"])

        for fname, content in files.items():
            self.assertLessEqual(
                content.count("\n") + 1,
                2500,
                f"{fname} exceeded 2,500-line slice budget",
            )

    def test_zero_hex_emitters_and_modularity_budgets(self) -> None:
        # Modularity budgets: <= 18 direct files per directory, <= 3,000 lines per file.
        for d in (TOOLS_STENCILS_DIR, MJIT_DIR, MJIT_STENCILS_DIR):
            direct_files = [p for p in d.iterdir() if p.is_file()]
            self.assertLessEqual(
                len(direct_files),
                18,
                f"{d.relative_to(REPO_ROOT)} has {len(direct_files)} direct files (> 18)",
            )
            for p in direct_files:
                lines = p.read_text(encoding="utf-8").count("\n") + 1
                self.assertLessEqual(
                    lines,
                    3000,
                    f"{p.relative_to(REPO_ROOT)} has {lines} lines (> 3,000)",
                )

        # Ensure old hex-emitter slices and STUB_WIN64_CCALL are completely gone.
        retired_files = (
            "03_x64_emitter.inc",
            "04_stubs_table_arith.inc",
            "05_stubs_call_dispatch.inc",
            "06_stubs_iter_alloc_t2.inc",
            "07_bc_compiler.inc",
        )
        for rf in retired_files:
            self.assertFalse((MJIT_DIR / rf).exists(), f"Retired slice {rf} still exists")

        forbidden_tokens = (
            "STUB_WIN64_CCALL",
            "m_modrm_disp",
            "m_modrm_sib",
            "e_jcc_rel32",
            "e_mov_rm_sib",
        )
        c_sources = [REPO_ROOT / "vm" / "src" / "lj_mjit.c"] + sorted(MJIT_DIR.glob("*.inc"))
        for src in c_sources:
            txt = src.read_text(encoding="utf-8")
            for tok in forbidden_tokens:
                self.assertNotIn(
                    tok,
                    txt,
                    f"Forbidden legacy hex-emitter token `{tok}` found in {src.relative_to(REPO_ROOT)}",
                )


if __name__ == "__main__":
    unittest.main()
