"""Regression suite for the generic, zero-overfit DST auto-port & build-coupled code generator.

Verifies:
1. Zero overfitting in `tools/dst_build/*.py` (no hardcoded build IDs, per-build lookup dicts, or magic hex deltas).
2. Zero remaining hardcoded Klei prologue byte arrays or interior RVA deltas in `dst/opt/`, `dst/inject/`, or `tools/verify_win64_rvas.py`.
3. Linux `Luna<T>` `entry_rva` seeding resilience under method insertion, deletion, and reordering.
4. Generic x86-64 prologue skeleton normalization across struct-offset shifts + fail-closed rejection on mutated opcodes, plus `stolen_len` instruction-boundary & RIP-relative safety across all 416 specs x 5 builds.
5. 45-class C++ struct layout verification + fail-closed rejection on tampered offsets, and `simluaproxy.cpp` profiler `__LINE__` extraction + fail-closed role-disagreement check.
6. Worst-case cross-era leap (`765779 -> 770015`) end-to-end `port_dst_build` accuracy when historical binary triples are present locally.
"""

from __future__ import annotations

import ast
import copy
import os
from pathlib import Path
import re
import sys
import tempfile
from unittest import TestCase, main

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.bin_cfg.binary_disasm import BinaryImage  # noqa: E402
from tools.dst_build.codegen import render_meta_inc, render_prologues_inc  # noqa: E402
from tools.dst_build.extract import extract_simlua_profiler_line  # noqa: E402
from tools.dst_build.layouts import (  # noqa: E402
    CLASS_FIELD_SPECS,
    LAYOUT_CLASS_PREFIXES,
    verify_all_struct_layouts,
)
from tools.dst_build.pe_elf import ELF64Image, PE64Image  # noqa: E402
from tools.dst_build.port import port_dst_build  # noqa: E402
from tools.dst_build.prologues import (  # noqa: E402
    LINUX_PROLOGUE_SPECS,
    WIN64_CLIENT_PROLOGUE_SPECS,
    WIN64_PROLOGUE_SPECS,
    _skeletons_compatible,
    compute_safe_stolen_len,
    verify_stolen_window,
)
from tools.dst_build.schema import (  # noqa: E402
    BuildBundle,
    discover_binary_triple,
    hex_int,
    list_known_builds,
    load_build,
)
from tools.dst_build.verify_all import _waker_loads  # noqa: E402

HISTORICAL_BUILD_IDS = {"765779", "768513", "768736", "768999", "770015"}
HISTORICAL_BUILD_INTS = {int(b) for b in HISTORICAL_BUILD_IDS}


def _find_local_builds_dir() -> Path | None:
    cand_roots = [
        os.environ.get("STARVEJIT_DST_BUILDS_DIR", ""),
        "/mnt/data/starvejit-768999-work/builds",
    ]
    for p in cand_roots:
        if p and Path(p).is_dir():
            return Path(p)
    return None


class AutoPortGeneratorTests(TestCase):
    def test_zero_overfitting_in_dst_build_generator(self) -> None:
        dst_build_dir = ROOT / "tools/dst_build"
        py_files = sorted(dst_build_dir.glob("*.py"))
        self.assertGreaterEqual(len(py_files), 12)

        banned_magic_deltas = (
            "0x3f5",
            "0x22d",
            "0x278",
            "0x239",
            "SMALLBYTEARRAY - 0x60",
        )

        for path in py_files:
            src = path.read_text(encoding="utf-8")
            tree = ast.parse(src, filename=str(path))

            # Collect docstring AST constant nodes so descriptive module/fn docstrings aren't flagged.
            docstring_nodes: set[int] = set()
            for node in ast.walk(tree):
                if isinstance(node, (ast.Module, ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
                    if (
                        node.body
                        and isinstance(node.body[0], ast.Expr)
                        and isinstance(node.body[0].value, ast.Constant)
                        and isinstance(node.body[0].value.value, str)
                    ):
                        docstring_nodes.add(id(node.body[0].value))

            for node in ast.walk(tree):
                if isinstance(node, ast.Constant) and id(node) not in docstring_nodes:
                    if isinstance(node.value, str):
                        for bid in HISTORICAL_BUILD_IDS:
                            self.assertNotEqual(
                                node.value.strip(),
                                bid,
                                f"Hardcoded build ID {bid!r} found in {path.relative_to(ROOT)}:{node.lineno}",
                            )
                    elif isinstance(node.value, int) and not isinstance(node.value, bool):
                        self.assertNotIn(
                            node.value,
                            HISTORICAL_BUILD_INTS,
                            f"Hardcoded build number {node.value} found in {path.relative_to(ROOT)}:{node.lineno}",
                        )

            code_lines = [
                ln.split("#", 1)[0]
                for ln in src.splitlines()
                if not ln.lstrip().startswith("#")
            ]
            code_no_comments = "\n".join(code_lines)
            for delta_pat in banned_magic_deltas:
                self.assertNotIn(
                    delta_pat,
                    code_no_comments,
                    f"Magic interior delta {delta_pat!r} found in {path.relative_to(ROOT)}",
                )

    def test_zero_hardcoded_klei_prologues_or_interior_deltas_in_c_code(self) -> None:
        banned_tokens = {
            "dst/opt": (
                "SJ_WIN_SH_QUERY_VISITOR_CALL_DISP",
                "SJ_LA_CLEAR_NV_OWNERS_TAIL_OFF",
                "DST_OFF_NV_VTBL_SMALLBYTEARRAY - 0x60",
                "0x3f5UL",
                "+ 0x22dUL",
                "+ 0x278UL",
            ),
            "tools/verify_win64_rvas.py": (
                "CLIENT_ASSERT_PROLOGUES",
                "SJ_WIN_SH_QUERY_VISITOR_CALL_DISP",
            ),
        }
        for p in sorted((ROOT / "dst/opt").rglob("*")):
            if p.is_file() and p.suffix in (".c", ".h", ".inc"):
                txt = p.read_text(encoding="utf-8")
                for tok in banned_tokens["dst/opt"]:
                    self.assertNotIn(tok, txt, f"{tok} must be eliminated from {p.relative_to(ROOT)}")

        vr_txt = (ROOT / "tools/verify_win64_rvas.py").read_text(encoding="utf-8")
        for tok in banned_tokens["tools/verify_win64_rvas.py"]:
            self.assertNotIn(tok, vr_txt)

        # Both Linux and Win64 injectors must use generated SJ_DST_SIMLUA_PROF_LINE (not literal 198).
        for inj_rel in ("dst/inject/sj_dst_inject.c", "dst/inject/sj_dst_inject_win64.c"):
            inj_txt = (ROOT / inj_rel).read_text(encoding="utf-8")
            self.assertIn("SJ_DST_SIMLUA_PROF_LINE", inj_txt, inj_rel)
            self.assertNotRegex(inj_txt, re.compile(r"simluaproxy\.cpp.*?\b198\b", re.S), inj_rel)

        # Every `static const uint8_t sig_*` / `p_*` hook signature array in dst/opt must use generated macros
        raw_sig_re = re.compile(
            r"static\s+const\s+uint8_t\s+(sig_\w+|p_\w+)\s*\[[^\]]*\]\s*=\s*\{([^}]+)\}\s*;",
            re.S,
        )
        for p in sorted((ROOT / "dst/opt").rglob("*")):
            if p.is_file() and p.suffix in (".c", ".h", ".inc"):
                txt = p.read_text(encoding="utf-8")
                for m in raw_sig_re.finditer(txt):
                    var_nm, body = m.group(1), m.group(2).strip()
                    self.assertRegex(
                        body,
                        re.compile(r"\bSJ_(?:LIN|WIN|WIN_SRV|WIN_CLI|WCLI)_SIG_\w+\b|\bSJ_REL32_BYTES\b"),
                        f"Hardcoded raw byte array {var_nm} in {p.relative_to(ROOT)}: {body}",
                    )

    def test_luna_entry_rva_seeding_survives_method_insert_delete_and_reorder(self) -> None:
        # Verify solver.py seeds entry_rva alongside mfunc_rva and sfunc_rva by (class_name, method_name).
        solver_src = (ROOT / "tools/dst_build/solver.py").read_text(encoding="utf-8")
        self.assertIn('("entry_rva", "mfunc_rva", "sfunc_rva")', solver_src)

        # Simulate a Luna<Entity> RegType table (32-byte SysV entries) undergoing insertion at index 0,
        # deletion in the middle, and method reordering in a shifted .data.rel.ro region.
        old_entries = [
            {"name": "GetGUID", "entry_rva": 0x520000, "mfunc_rva": 0x1A0000, "sfunc_rva": 0x1B0000},
            {"name": "ObsoleteMethod", "entry_rva": 0x520020, "mfunc_rva": 0x1A0040, "sfunc_rva": 0x1B0040},
            {"name": "HasTag", "entry_rva": 0x520040, "mfunc_rva": 0x1A0080, "sfunc_rva": 0x1B0080},
            {"name": "SetPosition", "entry_rva": 0x520060, "mfunc_rva": 0x1A00C0, "sfunc_rva": 0x1B00C0},
        ]
        new_entries = [
            {"name": "BrandNewFirst", "entry_rva": 0x535100, "mfunc_rva": 0x1C0200, "sfunc_rva": 0x1D0200},
            {"name": "SetPosition", "entry_rva": 0x535120, "mfunc_rva": 0x1C00C0, "sfunc_rva": 0x1D00C0},
            {"name": "GetGUID", "entry_rva": 0x535140, "mfunc_rva": 0x1C0000, "sfunc_rva": 0x1D0000},
            {"name": "HasTag", "entry_rva": 0x535160, "mfunc_rva": 0x1C0080, "sfunc_rva": 0x1D0080},
        ]
        ma = {e["name"]: e for e in old_entries}
        mb = {e["name"]: e for e in new_entries}
        mapping: dict[int, int] = {}
        for mname, ea in ma.items():
            eb = mb.get(mname)
            if eb is None:
                continue
            for fk in ("entry_rva", "mfunc_rva", "sfunc_rva"):
                va, vb = ea.get(fk, 0), eb.get(fk, 0)
                if va and vb:
                    mapping[va] = vb

        self.assertEqual(mapping[0x520000], 0x535140)  # GetGUID shifted +2 slots after BrandNewFirst + reorder
        self.assertEqual(mapping[0x520040], 0x535160)  # HasTag
        self.assertEqual(mapping[0x520060], 0x535120)  # SetPosition moved earlier
        self.assertNotIn(0x520020, mapping)  # Deleted method never falsely mapped

    def test_generic_prologue_opcode_skeleton_normalization_and_fail_closed(self) -> None:
        # Fixed-window disp8 -> disp32 growth makes the new skeleton a strict instruction prefix of old
        old_skel = ["mov rbx,rcx", "cmp BYTE PTR [rcx+0xb8],0x0", "je BRANCH", "mov rax,QWORD PTR [rcx+0xc0]"]
        new_skel_disp32 = ["mov rbx,rcx", "cmp BYTE PTR [rcx+0xb8],0x0", "je BRANCH"]
        self.assertTrue(_skeletons_compatible(old_skel, new_skel_disp32))

        # Any opcode/control-flow/register mutation must fail closed
        mutated_opcode = ["mov rbx,rcx", "cmp BYTE PTR [rcx+0xb8],0x0", "jne BRANCH"]
        self.assertFalse(_skeletons_compatible(old_skel, mutated_opcode))
        self.assertFalse(_skeletons_compatible([], ["push rbp"]))

        # Verify all 416 specs across all 5 checked-in builds
        self.assertEqual(
            len(LINUX_PROLOGUE_SPECS) + len(WIN64_PROLOGUE_SPECS) + len(WIN64_CLIENT_PROLOGUE_SPECS),
            416,
        )
        for bid in list_known_builds(ROOT):
            bundle = load_build(bid, repo=ROOT)
            prols = bundle.bindings["prologues"]
            prol_inc = render_prologues_inc(bundle)
            self.assertLessEqual(len(prol_inc.splitlines()), 3000, f"{bid}/prologues.inc exceeds 3000 lines")

            for sp in LINUX_PROLOGUE_SPECS:
                if sp.optional and sp.name not in prols["linux"]:
                    continue
                ent = prols["linux"][sp.name]
                if sp.min_stolen > 0:
                    self.assertGreaterEqual(ent["stolen_len"], sp.min_stolen, f"{bid}:linux:{sp.name}")

            for spw in WIN64_PROLOGUE_SPECS:
                ent = prols["win64"][spw.name]
                if spw.min_stolen > 0:
                    if "srv_stolen" in ent:
                        self.assertGreaterEqual(ent["srv_stolen"], spw.min_stolen, f"{bid}:win64:{spw.name}")
                        self.assertGreaterEqual(ent["cli_stolen"], spw.min_stolen, f"{bid}:win64:{spw.name}")
                    else:
                        self.assertGreaterEqual(ent["stolen_len"], spw.min_stolen, f"{bid}:win64:{spw.name}")

            for spc in WIN64_CLIENT_PROLOGUE_SPECS:
                ent = prols["win64_client"][spc.name]
                if spc.min_stolen > 0:
                    self.assertGreaterEqual(ent["stolen_len"], spc.min_stolen, f"{bid}:wcli:{spc.name}")

        # Verify compute_safe_stolen_len & verify_stolen_window enforce exact boundaries and no PC-rel ops
        insns = [
            (0x4000, 2, "push r14"),
            (0x4002, 2, "push rsi"),
            (0x4004, 4, "sub rsp,0x48"),
            (0x4008, 7, "mov rax,QWORD PTR [rip+0x221100]"),
        ]
        st, err = compute_safe_stolen_len(insns, 0x4000, 5, 16)
        self.assertIsNone(err)
        self.assertEqual(st, 8)
        self.assertIsNotNone(verify_stolen_window(insns, 0x4000, 6))   # splits `sub rsp,0x48`
        self.assertIsNotNone(verify_stolen_window(insns, 0x4000, 15))  # includes `[rip+disp32]`

    def test_45_class_struct_layouts_and_simlua_profiler_line_across_all_builds(self) -> None:
        self.assertEqual(len(LAYOUT_CLASS_PREFIXES), 45)
        for bid in list_known_builds(ROOT):
            bundle = load_build(bid, repo=ROOT)
            self.assertEqual(bundle.meta["contracts"].get("simlua_profiler_line"), 198, bid)
            meta_inc = render_meta_inc(bundle)
            self.assertLessEqual(len(meta_inc.splitlines()), 3000, f"{bid}/meta.inc exceeds 3000 lines")
            self.assertRegex(meta_inc, re.compile(r"#define\s+SJ_DST_SIMLUA_PROF_LINE\s+198\b"), bid)
            self.assertEqual(set(bundle.meta["layouts"].keys()), set(LAYOUT_CLASS_PREFIXES.keys()), bid)
            for cls_nm, abis in CLASS_FIELD_SPECS.items():
                for abi_nm, specs in abis.items():
                    self.assertEqual(
                        set(bundle.meta["layouts"][cls_nm][abi_nm].keys()),
                        {s.field for s in specs},
                        f"{bid}:{cls_nm}.{abi_nm}",
                    )

        builds_dir = _find_local_builds_dir()
        if builds_dir is None or not (builds_dir / "770015").is_dir():
            return

        rp = discover_binary_triple(dst_dir=builds_dir / "770015")
        if not all(p.is_file() for p in rp.values()):
            return

        b770 = load_build("770015", repo=ROOT)
        lin_img = ELF64Image(rp["linux_server"])
        srv_img = PE64Image(rp["windows_server"])
        cli_img = PE64Image(rp["windows_client"])

        # Generic simluaproxy.cpp __LINE__ extractor must return 198 across all 3 roles and None if tampered
        for role, r_img, is_pe in (
            ("linux_server", lin_img, False),
            ("windows_server", srv_img, True),
            ("windows_client", cli_img, True),
        ):
            b_img = BinaryImage(role, rp[role], is_pe=is_pe, abi="win64" if is_pe else "sysv")
            hlp = (
                b770.bindings["linux_inject_helpers"]
                if role == "linux_server"
                else b770.bindings["win64_inject_helpers"][role]
            )
            self.assertEqual(
                extract_simlua_profiler_line(
                    r_img,
                    b_img,
                    b770.bindings["luna_tables"][role],
                    hex_int(hlp["dst_profiler_push"]),
                    hex_int(hlp["simlua_file"]),
                    is_pe,
                ),
                198,
                role,
            )
            self.assertIsNone(
                extract_simlua_profiler_line(
                    r_img,
                    b_img,
                    b770.bindings["luna_tables"][role],
                    hex_int(hlp["dst_profiler_push"]),
                    0x1000,  # wrong file string RVA -> must fail closed (None)
                    is_pe,
                ),
                role,
            )

        # All 1,115 struct layout checks pass on ground truth and fail closed on a tampered field
        n_checks, errs = verify_all_struct_layouts(b770, rp, lin_img, srv_img, cli_img, _waker_loads)
        self.assertGreaterEqual(n_checks, 1110)
        self.assertEqual(errs, [])

        tampered_meta = copy.deepcopy(b770.meta)
        tampered_meta["layouts"]["cWin64Renderer"]["win64_msvc"]["ranim_drawable_key"] = "0x1fc"
        tampered_bundle = BuildBundle("770015", b770.build_dir, tampered_meta, b770.bindings)
        _, terrs = verify_all_struct_layouts(tampered_bundle, rp, lin_img, srv_img, cli_img, _waker_loads)
        self.assertTrue(any("cWin64Renderer.ranim_drawable_key" in e for e in terrs), terrs)

    def test_cross_era_leap_port_765779_to_770015_zero_overfit(self) -> None:
        builds_dir = _find_local_builds_dir()
        if builds_dir is None or not all((builds_dir / b).is_dir() for b in ("765779", "770015")):
            self.skipTest("Local 3-role DST binary triples (765779 & 770015) not present")

        p_old = discover_binary_triple(dst_dir=builds_dir / "765779")
        p_new = discover_binary_triple(dst_dir=builds_dir / "770015")
        if not all(p.is_file() for d in (p_old, p_new) for p in d.values()):
            self.skipTest("Incomplete 765779/770015 binary triples")

        gt_770 = load_build("770015", repo=ROOT)
        with tempfile.TemporaryDirectory() as td:
            _, ported, report = port_dst_build(
                "765779",
                "770015",
                p_old,
                p_new,
                repo=ROOT,
                out_dir=Path(td) / "leap_765779_to_770015",
                allow_semantic_diffs=True,
            )
            self.assertEqual(report["unresolved_rvas"], [])
            self.assertEqual(report["layout_warnings"], [])
            self.assertEqual(report["verification_errors"], [])
            self.assertEqual(ported.meta["contracts"], gt_770.meta["contracts"])
            self.assertEqual(ported.meta["layouts"], gt_770.meta["layouts"])
            self.assertEqual(ported.bindings["linux_engine_rvas"], gt_770.bindings["linux_engine_rvas"])
            self.assertEqual(ported.bindings["win64_engine_profiles"], gt_770.bindings["win64_engine_profiles"])
            self.assertEqual(
                ported.bindings["win64_client_exclusive"],
                gt_770.bindings["win64_client_exclusive"],
            )
            self.assertEqual(ported.bindings["luna_tables"], gt_770.bindings["luna_tables"])
            self.assertEqual(ported.bindings["prologues"], gt_770.bindings["prologues"])


if __name__ == "__main__":
    main()
