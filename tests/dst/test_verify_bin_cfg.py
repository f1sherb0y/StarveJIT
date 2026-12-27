"""Unit and supported-build integration tests for tools/verify_bin_cfg.py (Check C sleep-predicate devirtualization)."""

from __future__ import annotations

import collections
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import verify_bin_cfg as vbc  # noqa: E402
from bin_cfg.runner import profile_overrides  # noqa: E402


class _StubBinaryImage:
    """Minimal BinaryImage stand-in for pure-Python Check C unit tests (no DST binaries needed)."""

    def __init__(self, abi: str, img_base: int, fn_insns: dict[int, list[vbc.Insn]]):
        self.name = f"stub_{abi}"
        self.abi = abi
        self.is_pe = abi == "win64"
        self.img_base = img_base
        self.text_va = 0x1000
        self.text_end = 0x100000
        self._fn_insns = fn_insns

    def get_function_insns(self, fn_rva: int) -> list[vbc.Insn]:
        return self._fn_insns.get(fn_rva, [])


class VerifyBinCfgUnitTests(unittest.TestCase):
    def test_strict_rejects_missing_component_coverage(self) -> None:
        # 768513 with the 765779 Linux component anchors still found sleep
        # dispatchers but lost the virtual path through AttachComponent.
        result = {
            "counts": {
                "linux_srv_comp_vtables": 0,
                "linux_srv_sleep_vtables": 3,
                "linux_srv_sleep_dispatchers": 6,
            },
            "check_c": {"linux_srv": [{"status": "SAFE_LEAF"}]},
        }
        self.assertIn(
            "Check C [linux_srv]: no comp_vtables discovered",
            vbc.evaluate_strict_failures(result),
        )

    def test_extract_branch_guard_info_slot0_and_gcc_epilogue(self) -> None:
        # Synthetic TrySleepEntity-like function with slot-0 vcall (`call QWORD PTR [rax]`)
        # guarded by a forward skip on [rdx+0x1c9] and an unrelated RIP-relative indirect call.
        base = 0x140000000
        insns_vcall = [
            vbc.Insn(0x1000, "cmp", "BYTE PTR [rdx+0x1c9],0x0"),
            vbc.Insn(0x1007, "je", f"{base + 0x1030:#x}"),
            vbc.Insn(0x100D, "mov", "rax,QWORD PTR [rcx]"),
            vbc.Insn(0x1010, "call", "QWORD PTR [rax]"),
            vbc.Insn(0x1012, "call", "QWORD PTR [rip+0x2000]"),
            vbc.Insn(0x1030, "ret", ""),
        ]
        # Synthetic Linux GCC function with a shared early-exit epilogue BEFORE the call.
        insns_linux_epilogue = [
            vbc.Insn(0x2000, "cmp", "BYTE PTR [rsi+0x1b1],0x0"),
            vbc.Insn(0x2007, "jne", "0x2020"),
            # Shared epilogue at 0x2010 (< call_rva 0x2050)
            vbc.Insn(0x2010, "pop", "rbx"),
            vbc.Insn(0x2011, "ret", ""),
            # True backward epilogue guard on [rbx+0x220]
            vbc.Insn(0x2020, "cmp", "BYTE PTR [rbx+0x220],0x0"),
            vbc.Insn(0x2027, "je", "0x2010"),
            vbc.Insn(0x2050, "call", "0x3000"),
            vbc.Insn(0x2055, "jmp", "0x2010"),
        ]
        # Synthetic Linux GCC unconditional call preceded ONLY by a cold bounce-back stub
        # (like SetPosition_inner 0x150bb0 dirty-flag stubs).
        insns_linux_bounce = [
            vbc.Insn(0x2100, "movss", "xmm0,DWORD PTR [rdi+0x38]"),
            vbc.Insn(0x2105, "ucomiss", "xmm0,DWORD PTR [rsi]"),
            vbc.Insn(0x2109, "jne", "0x2140"),
            vbc.Insn(0x2110, "call", "0x3000"),
            vbc.Insn(0x2115, "ret", ""),
            vbc.Insn(0x2140, "or", "ecx,0x2"),
            vbc.Insn(0x2143, "jmp", "0x2110"),
        ]
        stub_win = _StubBinaryImage("win64", base, {0x1000: insns_vcall})
        vp, go = vbc.extract_branch_guard_info(stub_win, 0x1000, 0x9999, is_vcall_slot=0, include_uncond_pre=False)
        self.assertEqual(vp, set())
        self.assertEqual(go, {0x1C9})

        stub_lin = _StubBinaryImage("sysv", 0, {0x2000: insns_linux_epilogue, 0x2100: insns_linux_bounce})
        vp2, go2 = vbc.extract_branch_guard_info(stub_lin, 0x2000, 0x3000, include_uncond_pre=False)
        self.assertEqual(vp2, set())
        self.assertIn(0x1B1, go2)
        self.assertIn(0x220, go2)

        # Cold bounce-back stub (+0x38) MUST NOT be mistaken for a dominating guard!
        vp3, go3 = vbc.extract_branch_guard_info(stub_lin, 0x2100, 0x3000, include_uncond_pre=False)
        self.assertEqual(vp3, set())
        self.assertEqual(go3, set())

    def test_linux_fnptr_arg_and_float_dist_guard_parsing(self) -> None:
        lin_c = vbc.read_repo_file(ROOT, "dst/opt/sj_dst_opt_linux.c", "WORKTREE")
        lin_defs = vbc.parse_linux_defines(lin_c)
        lin_funcs = vbc.parse_c_functions(lin_c)
        _, lin_calls, _ = vbc.parse_linux_specs_and_calls(lin_c, lin_defs, lin_funcs)

        retire_calls = [c for c in lin_calls if c.rva_name == "DST_OFF_DB_ENTITY_RETIRE_FN"]
        self.assertTrue(retire_calls, "DST_OFF_DB_ENTITY_RETIRE_FN must be parsed via fnptr-arg call")
        self.assertTrue(retire_calls[0].has_reentry_guard)

        setpos_calls = [c for c in lin_calls if c.rva_name == "DST_OFF_DB_TRANSFORM_SETPOS_FN"]
        self.assertTrue(setpos_calls)
        self.assertTrue(setpos_calls[0].has_float_dist_guard)
        self.assertIn(0x50, setpos_calls[0].guard_offsets)

    def test_sj_abi_macro_aliases_and_comma_arg_guard_offsets(self) -> None:
        from bin_cfg.c_parser import parse_c_int_macros

        sample = """
        #define SJ_PHYS_LIN_OFF_BODY 0x0b0u
        #define SJ_PHYS_WIN_OFF_BODY 0x0b8u
        #define SJ_PHYS_OFF_BODY SJ_ABI_PICK(SJ_PHYS_LIN_OFF_BODY, SJ_PHYS_WIN_OFF_BODY)
        #define SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ 0x020u
        #define SJ_NETCOMP_LIN_OFF_VIS_MASK 0x1b0u
        #define SJ_REPLICA3_LIN_OFF_VIS_MASK (SJ_NETCOMP_LIN_OFF_VIS_MASK - SJ_NETCOMP_LIN_OFF_REPLICA_SUBOBJ)
        #define SJ_SOME_NON_OFFSET_ENUM 0x01cu
        """
        lin_macros = parse_c_int_macros(sample, abi="sysv")
        win_macros = parse_c_int_macros(sample, abi="win64")
        self.assertEqual(lin_macros["SJ_PHYS_OFF_BODY"], 0xB0)
        self.assertEqual(win_macros["SJ_PHYS_OFF_BODY"], 0xB8)
        self.assertEqual(lin_macros["SJ_REPLICA3_LIN_OFF_VIS_MASK"], 0x190)

        offs = vbc.extract_struct_offsets_from_c(
            "if (!sj_abi_rd_ptr(comp, SJ_PHYS_OFF_BODY)) return 0; "
            "foo(comp, SJ_SOME_NON_OFFSET_ENUM); "
            "SJ_ABI_WR(uint64_t, rep, SJ_REPLICA3_LIN_OFF_VIS_MASK, m);",
            lin_macros,
        )
        self.assertEqual(offs, {0xB0, 0x190})

        # End-to-end check on sj_dir_phys_set_active & sj_dir_phys_set_dont_rem_sleep
        # when active_meta.inc + sj_dst_abi.h + sj_dst_opt_linux.c are combined.
        meta = vbc.read_repo_file(ROOT, "dst/builds/active_meta.inc", "WORKTREE")
        abi_h = vbc.read_repo_file(ROOT, "dst/opt/sj_dst_abi.h", "WORKTREE")
        lin_c = meta + abi_h + vbc.read_repo_file(ROOT, "dst/opt/sj_dst_opt_linux.c", "WORKTREE")
        lin_defs = vbc.parse_linux_defines(lin_c)
        lin_funcs = vbc.parse_c_functions(lin_c)
        _, lin_calls, _ = vbc.parse_linux_specs_and_calls(lin_c, lin_defs, lin_funcs)
        for rva_nm in ("DST_OFF_DB_PHYSICS_SETACTIVE_FN", "DST_OFF_DB_PHYSICS_SETDONTREM_FN"):
            calls = [c for c in lin_calls if c.rva_name == rva_nm]
            self.assertTrue(calls, f"Missing {rva_nm}")
            for cs in calls:
                self.assertTrue(cs.has_reentry_guard, rva_nm)
                self.assertTrue({0x18, 0x88, 0xB0, 0xC0, 0x1AC}.issubset(cs.guard_offsets), cs.guard_offsets)

    def test_profile_override_expands_non_active_build_slices(self) -> None:
        sys.path.insert(0, str(ROOT))
        overrides = profile_overrides("765779")
        rvas_765779 = vbc.read_repo_file(
            ROOT, "dst/opt/sj_dst_win64_rvas.h", "WORKTREE", overrides=overrides
        )
        self.assertIn('#define SJ_DST_TARGET_BUILD_STR "765779"', rvas_765779)
        self.assertEqual(rvas_765779.count("#define SJ_DST_TARGET_BUILD_STR "), 1)

    def test_check_b_scans_all_pgo_lto_cold_fragments(self) -> None:
        from tools.bin_cfg.check_b_nofpr import run_check_b

        # Hot fragment is clean, but GCC LTO `.cold` fragment clobbers xmm0.
        stub = _StubBinaryImage(
            "sysv",
            0,
            {
                0x1000: [vbc.Insn(0x1000, "xor", "eax,eax"), vbc.Insn(0x1002, "ret", "")],
                0x2000: [vbc.Insn(0x2000, "ret", "")],
                0x9000: [vbc.Insn(0x9000, "xorps", "xmm0,xmm0"), vbc.Insn(0x9003, "ret", "")],
            },
        )
        # Note `.cold` appears at a different address than the hot entry.
        stub.sym_to_rvas = {
            "sj_dir_test_wrapper.cold": {0x9000, 0x2000},
            "sj_dir_test_wrapper.lto_priv.0": {0x1000},
        }
        stub.rva_to_sym = {0x9000: "sj_dir_test_wrapper.cold", 0x1000: "sj_dir_test_wrapper.lto_priv.0"}
        stub.cg_direct = {}
        stub.indirect_calls = {}
        stub.plt_rva_to_name = {}

        findings = run_check_b(stub, {"sj_dir_test_wrapper": ["Test:Method"]}, [], [])
        self.assertEqual(len(findings), 1)
        self.assertEqual(findings[0].status, "XMM_VIOLATION")
        self.assertEqual(findings[0].functions_scanned, 3)
        self.assertTrue(any("sj_dir_test_wrapper.cold" in v for v in findings[0].violations))

    def test_cli_explicit_missing_inputs_fail_with_exit_2(self) -> None:
        import subprocess

        for extra_args in (
            ["--dst-dir", "/nonexistent/sj_missing_dst_dir"],
            ["--bin-lin", "/nonexistent/dontstarve_dedicated_server_nullrenderer_x64"],
            ["--build", "765779", "--dst-dir", "/nonexistent/sj_missing_765779"],
        ):
            proc = subprocess.run(
                [sys.executable, str(ROOT / "tools/verify_bin_cfg.py"), *extra_args],
                capture_output=True,
                text=True,
            )
            self.assertEqual(proc.returncode, 2, f"Expected exit 2 for {extra_args}, got {proc.returncode}: {proc.stdout} {proc.stderr}")


class VerifyBinCfgActiveBuildTests(unittest.TestCase):
    """Integration & empirical recall tests against active DST build binaries (auto-skipped if absent/mismatched)."""

    bundle: object
    bin_cli: vbc.BinaryImage
    bin_srv: vbc.BinaryImage
    bin_lin: vbc.BinaryImage
    cli_sinks: dict[int, str]
    srv_sinks: dict[int, str]
    lin_sinks: dict[int, str]

    @classmethod
    def setUpClass(cls) -> None:
        sys.path.insert(0, str(ROOT))
        from tools.dst_build.schema import (
            discover_binary_triple,
            find_supported_build,
            verify_triple_identities,
        )

        triple = discover_binary_triple()
        missing = [p for p in triple.values() if not p.is_file()]
        if missing:
            raise unittest.SkipTest(f"DST binaries not installed: {missing}")
        bundle = find_supported_build(triple["windows_client"], "windows_client", ROOT)
        if bundle is None:
            raise unittest.SkipTest("Installed client is outside the release set")
        cls.bundle = bundle
        ok_id, _, id_errs = verify_triple_identities(bundle, triple, repo=ROOT)
        if not ok_id:
            raise unittest.SkipTest(
                f"Installed DST binaries do not match client Build {bundle.build_id}: {id_errs}"
            )

        overrides = profile_overrides(bundle.build_id)
        rvas_h = vbc.read_repo_file(ROOT, "dst/opt/sj_dst_win64_rvas.h", "WORKTREE", overrides=overrides)
        inj_win = vbc.read_repo_file(ROOT, "dst/inject/sj_dst_inject_win64.c", "WORKTREE", overrides=overrides)
        inj_lin = vbc.read_repo_file(ROOT, "dst/inject/sj_dst_inject.c", "WORKTREE", overrides=overrides)
        rvas_map = vbc.parse_win64_rvas(rvas_h)
        cls.cli_sinks, cls.srv_sinks, cls.lin_sinks = vbc.parse_lua_sinks(inj_win, inj_lin)
        cls.rvas_map = rvas_map
        cls.lin_rvas = {
            e[0]: int(e[1].rstrip("ULu"), 16)
            for e in bundle.bindings["linux_engine_rvas"]
            if e[1].startswith("0x")
        }

        cls.bin_cli = vbc.BinaryImage("win64_cli", triple["windows_client"], is_pe=True, abi="win64")
        cls.bin_srv = vbc.BinaryImage("win64_srv", triple["windows_server"], is_pe=True, abi="win64")
        cls.bin_lin = vbc.BinaryImage("linux_srv", triple["linux_server"], is_pe=False, abi="sysv")

        cls.bin_srv.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][0],
                rvas_map["rm3.comp_getnet_null"][0],
                rvas_map["rm3.comp_getnet_this"][0],
            )
        )
        cls.bin_cli.discover_component_vtables(
            (
                rvas_map["rm3.vtbl_comp_transform"][1],
                rvas_map["rm3.comp_getnet_null"][1],
                rvas_map["rm3.comp_getnet_this"][1],
            )
        )
        cls.bin_lin.discover_component_vtables(linux_anchors=bundle.linux_comp_anchors())
        cls.bin_srv.discover_sleep_predicate_vtables()
        cls.bin_cli.discover_sleep_predicate_vtables()
        cls.bin_lin.discover_sleep_predicate_vtables()

    def test_discover_sleep_predicate_vtables_all_binaries(self) -> None:
        exp_cli_nm = int(self.bundle.bindings["win64_engine_profiles"]["windows_client"]["g_netmgr"], 16)
        exp_srv_nm = int(self.bundle.bindings["win64_engine_profiles"]["windows_server"]["g_netmgr"], 16)
        exp_lin_nm = self.lin_rvas["DST_OFF_NM_GLOBAL_PTR"]

        for bimg, exp_nm, min_comps in (
            (self.bin_cli, exp_cli_nm, 60),
            (self.bin_srv, exp_srv_nm, 60),
            (self.bin_lin, exp_lin_nm, 43),
        ):
            self.assertGreaterEqual(len(bimg.comp_vtables), min_comps, bimg.name)
            self.assertEqual(bimg.sleep_singleton_rvas, [exp_nm], bimg.name)
            self.assertEqual(len(bimg.sleep_vtables), 3, bimg.name)
            self.assertEqual(len(bimg.sleep_vslot0_targets), 3, bimg.name)
            self.assertGreaterEqual(len(bimg.sleep_vcall_fns), 2, bimg.name)

    def test_check_c_worktree_zero_fp_and_trysleepentity_traced(self) -> None:
        res = vbc.run_verification_for_rev(
            ROOT, "WORKTREE", self.bin_cli, self.bin_srv, self.bin_lin, None, None, {"C"}, bundle=self.bundle
        )
        self.assertEqual(vbc.evaluate_strict_failures(res), [])

        expected_sleep_targets = {
            "win64_cli": ("direct.fn_tr_set_pos", "sj_srv_dir_tr_set_pos", self.bin_cli),
            "win64_srv": ("direct.fn_tr_set_pos", "sj_srv_dir_tr_set_pos", self.bin_srv),
            "linux_srv": ("DST_OFF_DB_TRANSFORM_SETPOS_FN", "sj_dir_transform_set_pos", self.bin_lin),
        }
        for bname, (rva_nm, wrap_nm, bimg) in expected_sleep_targets.items():
            hits = [
                f
                for f in res["check_c"][bname]
                if f["rva_name"] == rva_nm and f["wrapper_fn"] == wrap_nm
            ]
            self.assertEqual(len(hits), 1, f"Missing {rva_nm} in {bname}")
            finding = hits[0]
            self.assertEqual(finding["status"], "GUARDED")
            sleep_paths = [p for p in finding["vcall_tier1_paths"] if p["via_sleep_vcall"]]
            self.assertEqual(len(sleep_paths), 3, f"Expected all 3 sleep predicates in {bname}")
            for tgt in bimg.sleep_vslot0_targets:
                needle = f"[vcall+0x0]->0x{tgt:x}"
                self.assertTrue(any(needle in p["path_str"] for p in sleep_paths), f"{bname} missing {needle}")
            self.assertTrue(all(p["distance_pos_offset"] == 0x50 for p in sleep_paths))

    def test_check_c_catches_synthetic_unguarded_and_starvejit63_regressions(self) -> None:
        tr_srv, tr_cli = self.rvas_map["direct.fn_tr_set_pos"]
        tr_lin = self.lin_rvas["DST_OFF_DB_TRANSFORM_SETPOS_FN"]
        em_layouts = self.bundle.meta.get("layouts", {}).get("cEntityManager", {})
        win_sleep_on = int(em_layouts.get("win64_msvc", {}).get("sleep_on", "0x268"), 0)
        lin_sleep_on = int(em_layouts.get("linux_x64", {}).get("sleep_on", "0x220"), 0)
        cases = [
            (self.bin_cli, self.cli_sinks, True, tr_cli, tr_cli, {0x18, 0xB0, 0xB8}, {0x18, 0x38, 0x3C, 0x40, 0xB0, 0xB8, 0x1C9, win_sleep_on}, win_sleep_on),
            (self.bin_srv, self.srv_sinks, False, tr_srv, None, {0x18, 0xB0, 0xB8}, {0x18, 0x38, 0x3C, 0x40, 0xB0, 0xB8, 0x1C9, win_sleep_on}, win_sleep_on),
            (self.bin_lin, self.lin_sinks, False, tr_lin, None, {0x18, 0x90, 0x98}, {0x18, 0x38, 0x3C, 0x40, 0x90, 0x98, 0x1B1, lin_sleep_on}, lin_sleep_on),
        ]
        for bimg, sinks, use_cli, rva_srv, rva_cli, plat_only_offs, localpos_offs, sleep_on_off in cases:
            # 1. Completely unguarded SetPosition wrapper -> UNGUARDED_REENTRY
            cs_ung = vbc.EngineCallSite(
                platform="win64" if bimg.is_pe else "linux",
                wrapper_fn="test_unguarded_setpos",
                caller_fn="test_unguarded_setpos",
                spec_methods=["Transform:SetPosition"],
                rva_name="test.fn_tr_set_pos",
                rva_srv=rva_srv,
                rva_cli=rva_cli,
                c_typedef_name="fn_t",
                c_ret_type="void",
                c_params_str="void *, void *",
                c_provided_slots=set(),
                c_param_count=2,
                c_is_varargs=False,
                source_line=1,
                is_direct_bridge=True,
                is_disabled=False,
                has_reentry_guard=False,
                guard_offsets=set(),
                guard_helpers=[],
            )
            f_ung = vbc.run_check_c(
                bimg, [cs_ung], sinks, use_cli_rva=use_cli, em_sleep_on_offset=sleep_on_off
            )[0]
            self.assertEqual(f_ung.status, "UNGUARDED_REENTRY")
            self.assertEqual(len([p for p in f_ung.vcall_tier1_paths if p.via_sleep_vcall]), 3)

            # 2. Guard checking ONLY mPlatformChildren + tr->mEntity (+0x18) (NO sleep fields!)
            #    -> PARTIAL_GUARD (MISSING_FIELD_GUARD on TrySleepEntity path)
            cs_nosleep = vbc.EngineCallSite(
                **{
                    **cs_ung.__dict__,
                    "wrapper_fn": "test_plat_only_setpos",
                    "caller_fn": "test_plat_only_setpos",
                    "has_reentry_guard": True,
                    "guard_offsets": set(plat_only_offs),
                }
            )
            f_nosleep = vbc.run_check_c(
                bimg, [cs_nosleep], sinks, use_cli_rva=use_cli, em_sleep_on_offset=sleep_on_off
            )[0]
            self.assertEqual(f_nosleep.status, "PARTIAL_GUARD")
            self.assertTrue(
                any("MISSING_FIELD_GUARD" in u and "[vcall+0x0]->" in u for u in f_nosleep.uncovered_paths),
                f"Expected MISSING_FIELD_GUARD on sleep path for {bimg.name}, got {f_nosleep.uncovered_paths}",
            )

            # 3. Exact STARVEJIT-63 regression: float-distance guard reading mLocalPos (+0x38)
            #    instead of mWorldPos (+0x50) -> PARTIAL_GUARD (MISSING_WORLDPOS_GUARD(+0x50))
            cs_sj63 = vbc.EngineCallSite(
                **{
                    **cs_ung.__dict__,
                    "wrapper_fn": "test_starvejit63_localpos_setpos",
                    "caller_fn": "test_starvejit63_localpos_setpos",
                    "has_reentry_guard": True,
                    "guard_offsets": set(localpos_offs),
                    "has_float_dist_guard": True,
                }
            )
            f_sj63 = vbc.run_check_c(
                bimg, [cs_sj63], sinks, use_cli_rva=use_cli, em_sleep_on_offset=sleep_on_off
            )[0]
            self.assertEqual(f_sj63.status, "PARTIAL_GUARD")
            self.assertTrue(
                any("MISSING_WORLDPOS_GUARD(+0x50)" in u for u in f_sj63.uncovered_paths),
                f"Expected MISSING_WORLDPOS_GUARD(+0x50) for {bimg.name}, got {f_sj63.uncovered_paths}",
            )


if __name__ == "__main__":
    unittest.main()
