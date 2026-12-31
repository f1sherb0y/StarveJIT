"""Unit tests for tools/dst_build (symmetric build comparison, drift checker & waker layout verifier)."""

from __future__ import annotations

import copy
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path
import sys
from unittest import TestCase, main
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.dst_build.cli import main as cli_main  # noqa: E402
from tools.dst_build.codegen import (  # noqa: E402
    build_slices,
    check_active_build_drift,
    generate_profiles,
    render_meta_inc,
    render_prologues_inc,
    render_win64_client_inc,
)
from tools.dst_build.compare_builds import compare_build_bundles  # noqa: E402
from tools.dst_build.layouts import (  # noqa: E402
    CLASS_FIELD_SPECS,
    LAYOUT_CLASS_PREFIXES,
    eval_linux_rva_dict,
    insn_signed_struct_disps,
)
from tools.dst_build.pe_elf import ELF64Image, PE64Image  # noqa: E402
from tools.dst_build.port import port_dst_build  # noqa: E402
from tools.dst_build.prologues import (  # noqa: E402
    LINUX_PROLOGUE_SPECS,
    WIN64_CLIENT_PROLOGUE_SPECS,
    WIN64_PROLOGUE_SPECS,
    compute_safe_stolen_len,
    verify_stolen_window,
)
from tools.dst_build.schema import (  # noqa: E402
    builds_root,
    discover_binary_triple,
    find_supported_build,
    get_supported_build_ids,
    list_known_builds,
    load_active_build,
    load_build,
)
from tools.dst_build.store import COMMON_FILE, COMMON_REF, LUNA_SCHEMA_FILE, WIDTH, save_build  # noqa: E402
from tools.dst_build.verify_all import (  # noqa: E402
    _waker_loads,
    extract_c_int_defines,
    parse_c_byte_list,
    preprocess_sj_conditionals,
    verify_runtime_profiles,
    verify_struct_layouts,
    verify_win64_client_exclusive,
)


class DstBuildToolTests(TestCase):
    def test_active_build_has_zero_drift(self) -> None:
        active = load_active_build(repo=ROOT)
        self.assertEqual(check_active_build_drift(active, repo=ROOT), [])

    def test_release_set_is_explicit_and_unambiguous(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            builds = repo / "dst/builds"
            (builds / "999999").mkdir(parents=True)
            file = builds / "active_build.json"
            cfg = {"active_build": "768736", "compatibility_builds": ["768513", "765779"]}
            file.write_text(json.dumps(cfg))
            self.assertEqual(get_supported_build_ids(repo), ["768736", "768513", "765779"])
            for invalid in (["768736"], ["765779", "765779"], ["../draft"], "765779"):
                file.write_text(json.dumps(dict(cfg, compatibility_builds=invalid)))
                with self.subTest(value=invalid), self.assertRaises(ValueError):
                    get_supported_build_ids(repo)

    def test_promote_profile_syncs_all_consumers_and_preflights_inputs(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            shutil.copytree(ROOT / "dst/builds", repo / "dst/builds")
            for rel in ("workshop/modmain.lua", "workshop/modinfo.lua",
                        "workshop/modinfo_chs.lua", "workshop/modinfo_cht.lua",
                        "workshop/README.txt",
                        "workshop/description_en.txt", "workshop/description_zh.txt",
                        "workshop/description_zht.txt", "workshop/description_ko.txt",
                        "dst/scripts/starvejit-dst-win64-diagnose.bat", "tools/release/package_release.sh"):
                (repo / rel).parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / rel, repo / rel)
            active, new, *older = get_supported_build_ids(repo)
            generate_profiles(repo, new, set_active=True)
            self.assertEqual(get_supported_build_ids(repo), [new, active, *older])
            self.assertEqual(check_active_build_drift(load_active_build(repo), repo), [])
            self.assertIn(f'SJ_DST_BUILD({active})', (repo / "dst/builds/compat.inc").read_text())
            self.assertIn(f'{{ "{new}", "{active}"', (repo / "workshop/modmain.lua").read_text())
            self.assertIn(f"Build {new} / {active}", (repo / "workshop/modinfo.lua").read_text())
            for lang in ("zh", "en", "zht", "ko"):
                desc = Path(f"workshop/description_{lang}.txt")
                self.assertEqual((repo / desc).read_bytes().split(b"[h2]", 1)[1],
                                 (ROOT / desc).read_bytes().split(b"[h2]", 1)[1])
            bat = repo / "dst/scripts/starvejit-dst-win64-diagnose.bat"
            self.assertNotIn(b"\n", bat.read_bytes().replace(b"\r\n", b""))
            bat.write_text("incomplete")
            with self.assertRaisesRegex(ValueError, "markers"):
                generate_profiles(repo, active, set_active=True)
            self.assertEqual(get_supported_build_ids(repo)[0], new)
            self.assertIn(f'{{ "{new}", "{active}"', (repo / "workshop/modmain.lua").read_text())

    def test_runtime_profiles_reject_stale_pgo_or_partial_windows_builds(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            so, dll = Path(td) / "linux.so", Path(td) / "windows.dll"
            ids = get_supported_build_ids(ROOT)
            linux = [f"[StarveJIT] Injected into DST Dedicated Server (build {v}): %zu" for v in ids]
            clients = [f"DST Client x64 (build {v})" for v in ids]
            servers = [f"DST Dedicated Server x64 (build {v})" for v in ids]
            so.write_bytes("\0".join(linux[1:]).encode())
            dll.write_bytes("\0".join(clients + servers).encode())
            issues = verify_runtime_profiles(so, dll)
            self.assertEqual(len(issues), 1)
            self.assertIn("linux_server", issues[0])
            self.assertIn(ids[0], issues[0])
            so.write_bytes("\0".join(linux).encode())
            self.assertEqual(verify_runtime_profiles(so, dll), [])
            dll.write_bytes("\0".join(clients[1:] + servers + ["DST Dedicated Server x64 (build 999999)"]).encode())
            issues = verify_runtime_profiles(so, dll)
            self.assertEqual(len(issues), 2)
            self.assertIn("windows_client", " ".join(issues))
            self.assertIn("999999", " ".join(issues))

    def test_explicit_profile_directory_takes_precedence_over_host_settings(self) -> None:
        with tempfile.TemporaryDirectory() as td, patch.dict(os.environ, {
                "DST_DIR": "/other-version", "DST_WIN64_CLIENT": "/other-client.exe"}):
            client = Path(td) / "bin64/dontstarve_steam_x64.exe"
            client.parent.mkdir()
            client.touch()
            self.assertEqual(discover_binary_triple(dst_dir=td)["windows_client"], client)
            override = Path(td) / "explicit.exe"
            self.assertEqual(discover_binary_triple(dst_dir=td, bin_cli=override)["windows_client"], override)

    def test_truncated_renderer_check_cannot_be_generated(self) -> None:
        bundle = load_active_build(repo=ROOT)
        checks = bundle.bindings["win64_client_exclusive"]["byte_checks"]
        checks["mesh_child_loop"] = checks["mesh_child_loop"][:32]
        with self.assertRaisesRegex(ValueError, "mesh_child_loop"):
            render_win64_client_inc(bundle)

    def test_compare_765779_to_768513_reports_all_layout_and_contract_deltas(self) -> None:
        old_b = load_build("765779", repo=ROOT)
        new_b = load_build("768513", repo=ROOT)
        diff = compare_build_bundles(old_b, new_b)

        by_key = {
            (d["class"], d["abi"], d["field"]): d
            for d in diff["layout_diffs"]
        }
        self.assertEqual(by_key[("cPhysicsComponent", "linux_x64", "waker")]["delta"], 0x38)
        self.assertEqual(by_key[("cPhysicsComponent", "win64_msvc", "waker")]["delta"], 0x40)
        self.assertEqual(by_key[("cAnimStateComponent", "linux_x64", "hidden_begin")]["delta"], 0x40)
        self.assertEqual(by_key[("cAnimStateComponent", "win64_msvc", "hidden_begin")]["delta"], 0x40)
        self.assertEqual(by_key[("cDrawableAnim", "win64_msvc", "time")]["delta"], 0x3C)
        self.assertEqual(by_key[("cDrawableAnim", "win64_msvc", "ui")]["delta"], 0x3C)
        self.assertEqual(len(diff["contract_diffs"]), 6)
        # All three reports used to read nonexistent keys and always show zero.
        hooks = diff["hook_diffs"]
        self.assertEqual(hooks["win64_client_lua_hooks"]["changed"], 114)
        self.assertEqual(hooks["win64_server_lua_hooks"]["changed"], 114)
        self.assertGreater(hooks["win64_client_sites"]["changed"], 100)
        for bundle in (old_b, new_b):
            self.assertEqual(render_win64_client_inc(bundle),
                             (bundle.build_dir / "win64_client.inc").read_text(encoding="utf-8"))

    def test_client_rejects_stale_drawable_layout_and_swapped_shader_globals(self) -> None:
        client = discover_binary_triple()["windows_client"]
        explicit = any(os.environ.get(key) for key in ("DST_WIN64_CLIENT", "DST_WIN64_CLI", "DST_DIR"))
        if not client.is_file() and not explicit:
            self.skipTest("Set DST_WIN64_CLIENT to a supported client executable")
        bundle = find_supported_build(client, "windows_client", ROOT)
        if bundle is None and not explicit:
            self.skipTest("Installed client is outside the supported release set")
        self.assertIsNotNone(bundle)
        image = PE64Image(client)
        _, errors = verify_win64_client_exclusive(bundle, image)
        self.assertEqual(errors, [])
        # A drawable time offset from the other layout still points inside
        # the object. Verify both the simulation write and the render read.
        other = load_build("768513" if bundle.build_id == "765779" else "765779", repo=ROOT)
        drawable = bundle.meta["layouts"]["cDrawableAnim"]["win64_msvc"]
        with patch.dict(drawable, time=other.meta["layouts"]["cDrawableAnim"]["win64_msvc"]["time"]):
            _, errors = verify_win64_client_exclusive(bundle, image)
            self.assertEqual(len(errors), 2)
            self.assertTrue(all("cDrawableAnim.time" in msg for msg in errors))
        rvas = bundle.bindings["win64_client_exclusive"]["rvas"]
        rvas["mesh_shader"], rvas["mesh_bloom_shader"] = rvas["mesh_bloom_shader"], rvas["mesh_shader"]
        _, errors = verify_win64_client_exclusive(bundle, image)
        self.assertEqual(len(errors), 2)
        self.assertTrue(all("mesh_shader_pair" in msg for msg in errors))

    def test_compare_detects_synthetic_added_and_removed_fields_contracts_luna_and_rvas(self) -> None:
        b1 = copy.deepcopy(load_build("768513", repo=ROOT))
        b2 = copy.deepcopy(b1)
        b2.build_id = "999999"

        b2.bindings["win64_client_exclusive"]["rvas"]["new_renderer"] = "0x123456"
        del b2.meta["layouts"]["cPhysicsComponent"]["linux_x64"]["related_end"]
        b2.meta["layouts"]["cPhysicsComponent"]["linux_x64"]["future_flag"] = "0xf8"
        b2.meta["layouts"]["cFutureComponent"] = {"linux_x64": {"field0": "0x10"}}
        del b2.meta["contracts"]["anim_find_has_log_flag"]
        b2.meta["contracts"]["new_future_contract"] = True
        b2.bindings["linux_engine_rvas"].append(["DST_OFF_FUTURE_HELPER", "0x123450UL"])
        b2.bindings["luna_tables"]["linux_server"]["Transform"]["methods"].append(["FutureMethod", "member"])

        diff = compare_build_bundles(b1, b2)
        statuses = {(d["class"], d["abi"], d["field"]): d["status"] for d in diff["layout_diffs"]}
        self.assertEqual(statuses[("cPhysicsComponent", "linux_x64", "related_end")], "removed")
        self.assertEqual(statuses[("cPhysicsComponent", "linux_x64", "future_flag")], "added")
        self.assertEqual(statuses[("cFutureComponent", "linux_x64", "field0")], "added")
        self.assertIn("anim_find_has_log_flag", diff["contract_diffs"])
        self.assertEqual(diff["contract_diffs"]["anim_find_has_log_flag"][1], None)
        self.assertEqual(diff["contract_diffs"]["new_future_contract"], (None, True))
        self.assertEqual(
            diff["symbol_key_diffs"]["linux_engine_rvas"]["added"],
            ["DST_OFF_FUTURE_HELPER"],
        )
        self.assertEqual(diff["hook_diffs"]["win64_client_sites"]["added"], ["new_renderer"])
        self.assertEqual(len(diff["luna_method_table_diffs"]), 1)
        self.assertEqual(diff["luna_method_table_diffs"][0]["added_methods"], ["FutureMethod"])

    def test_waker_loads_extracts_sysv_and_win64_displacements(self) -> None:
        # Linux SysV SetMotorVel -> jmp 0x12ad00 -> mov rdi, [rbx+0x58]; test rdi, rdi; je ...
        def fake_ops_linux(_path: Path, rva: int, _base: int, _max_bytes: int = 0x260) -> list[str]:
            if rva == 0x12B140:
                return ["mov eax,0x0", "jmp 12ad00"]
            return [
                "mov rax,QWORD PTR [rbx+0x20]",
                "mov rdi,QWORD PTR [rbx+0x58]",
                "test rdi,rdi",
                "je 12ad80",
            ]

        with patch("tools.dst_build.verify_all._fn_ops", side_effect=fake_ops_linux):
            self.assertEqual(_waker_loads(Path("lin"), 0x12B140, 0), {0x58})

        # Win64 MSVC SetMotorVel -> jmp 0x14009c2b0 -> mov rcx, [rbx+0x60]; movaps xmm1, xmm0; call ...
        def fake_ops_win(_path: Path, rva: int, _base: int, _max_bytes: int = 0x260) -> list[str]:
            if rva == 0x9C3B0:
                return ["jmp 14009c2b0"]
            return [
                "mov rax,QWORD PTR [rbx+0x20]",
                "mov rcx,QWORD PTR [rbx+0x60]",
                "movaps xmm1,xmm0",
                "call 14009c100",
            ]

        with patch("tools.dst_build.verify_all._fn_ops", side_effect=fake_ops_win):
            self.assertEqual(_waker_loads(Path("win"), 0x9C3B0, 0x140000000), {0x60})

    def test_compare_768736_to_768999_reports_em_layout_and_contracts(self) -> None:
        old_b = load_build("768736", repo=ROOT)
        new_b = load_build("768999", repo=ROOT)
        diff = compare_build_bundles(old_b, new_b)
        by_key = {(d["class"], d["abi"], d["field"]): d for d in diff["layout_diffs"]}
        self.assertEqual(by_key[("cEntityManager", "linux_x64", "sleep_on")]["delta"], 0x18)
        self.assertEqual(by_key[("cEntityManager", "win64_msvc", "sleep_on")]["delta"], 0x20)
        self.assertEqual(diff["contract_diffs"]["em_deferred_pos_sleep"], (False, True))
        self.assertEqual(diff["contract_diffs"]["addcomp_reuses_existing_proxy"], (False, True))
        self.assertEqual(
            diff["symbol_key_diffs"]["linux_engine_rvas"]["removed"],
            ["DST_OFF_ENT_GETCOMP_BY_ID"],
        )

    def test_zero_hardcoded_build_num_conditionals_in_dst_opt(self) -> None:
        offenders = []
        for path in sorted((ROOT / "dst/opt").rglob("*")):
            if path.is_file() and path.suffix in (".c", ".h", ".inc"):
                if "SJ_DST_TARGET_BUILD_NUM" in path.read_text(encoding="utf-8"):
                    offenders.append(str(path.relative_to(ROOT)))
        self.assertEqual(
            offenders,
            [],
            f"Use generated SJ_LIN_SIG_*/SJ_WIN_SIG_*/SJ_DST_CONTRACT_* instead of SJ_DST_TARGET_BUILD_NUM in: {offenders}",
        )

    def test_all_checked_in_builds_define_verified_prologues(self) -> None:
        lin_names = {sp.name for sp in LINUX_PROLOGUE_SPECS}
        win_names = {sp.name for sp in WIN64_PROLOGUE_SPECS}
        wcli_names = {sp.name for sp in WIN64_CLIENT_PROLOGUE_SPECS}
        for bid in list_known_builds(ROOT):
            bundle = load_build(bid, repo=ROOT)
            prols = bundle.bindings.get("prologues", {})
            exp_lin = lin_names - (
                {"ENT_GETCOMP"} if bundle.meta["contracts"].get("addcomp_reuses_existing_proxy") else set()
            )
            self.assertEqual(set(prols.get("linux", {}).keys()), exp_lin, bid)
            self.assertEqual(set(prols.get("win64", {}).keys()), win_names, bid)
            self.assertEqual(set(prols.get("win64_client", {}).keys()), wcli_names, bid)
            rendered_meta = render_meta_inc(bundle)
            rendered_prol = render_prologues_inc(bundle)
            self.assertEqual(rendered_meta, (bundle.build_dir / "meta.inc").read_text(encoding="utf-8"), bid)
            self.assertEqual(rendered_prol, (bundle.build_dir / "prologues.inc").read_text(encoding="utf-8"), bid)
            self.assertIn('#include "prologues.inc"', rendered_meta)
            self.assertIn("#define SJ_DST_SIMLUA_PROF_LINE", rendered_meta)
            self.assertIn("#define SJ_LIN_SIG_EM_UPD_ENT_POS", rendered_prol)
            self.assertIn("#define SJ_LIN_STOLEN_EM_UPD_ENT_POS", rendered_prol)
            self.assertIn("#define SJ_WIN_SIG_EM_UPD_ENT_POS", rendered_prol)
            self.assertIn("#define SJ_WIN_STOLEN_EM_UPD_ENT_POS", rendered_prol)
            self.assertIn("#define SJ_WCLI_SIG_SIM_UPDATE", rendered_prol)
            self.assertIn("#define SJ_WCLI_STOLEN_SIM_UPDATE", rendered_prol)

    def test_stolen_window_verifier_rejects_mid_insn_rip_rel_and_branches(self) -> None:
        # Clean SysV prologue after 4B endbr64 at 0x1004: push rbp (1); mov rax,rsi (3); push rbx (1); sub rsp,0x38 (4)
        clean_insns = [
            (0x1000, 4, "endbr64"),
            (0x1004, 1, "push rbp"),
            (0x1005, 3, "mov rax,rsi"),
            (0x1008, 1, "push rbx"),
            (0x1009, 4, "sub rsp,0x38"),
            (0x100D, 7, "lea rdx,[rip+0x12345]"),
        ]
        st, err = compute_safe_stolen_len(clean_insns, 0x1004, 5, 12)
        self.assertIsNone(err)
        self.assertEqual(st, 5)
        self.assertIsNone(verify_stolen_window(clean_insns, 0x1004, 5))
        self.assertIsNone(verify_stolen_window(clean_insns, 0x1004, 9))
        # Slicing mid-instruction (7B cuts inside `sub rsp,0x38`) must fail
        self.assertIn("slices mid-instruction", verify_stolen_window(clean_insns, 0x1004, 7) or "")
        # Including RIP-relative `lea rdx,[rip+...]` (16B) must fail
        self.assertIn("unrelocatable instruction", verify_stolen_window(clean_insns, 0x1004, 16) or "")

        # Branch inside first 5B must fail compute_safe_stolen_len
        branch_insns = [
            (0x2000, 3, "test rdx,rdx"),
            (0x2003, 2, "je 0x2020"),
            (0x2005, 4, "sub rsp,0x20"),
        ]
        st_b, err_b = compute_safe_stolen_len(branch_insns, 0x2000, 5, 12)
        self.assertIsNone(st_b)
        self.assertIn("unrelocatable instruction", err_b or "")

        # Register-indirect vtable thunk (`mov rax,[rcx]; jmp QWORD PTR [rax+0x30]`) is PC-independent (safe),
        # whereas RIP-indirect `jmp QWORD PTR [rip+0x1234]` is PC-relative (unsafe).
        vthunk_insns = [
            (0x3000, 3, "mov rax,QWORD PTR [rcx]"),
            (0x3003, 3, "jmp QWORD PTR [rax+0x30]"),
        ]
        self.assertIsNone(verify_stolen_window(vthunk_insns, 0x3000, 6))
        rip_jmp_insns = [(0x3000, 6, "jmp QWORD PTR [rip+0x1234]")]
        self.assertIn("unrelocatable instruction", verify_stolen_window(rip_jmp_insns, 0x3000, 6) or "")

    def test_preprocess_sj_conditionals_expands_sig_macros_and_stolen_lens(self) -> None:
        sample = (
            "#define SJ_LIN_SIG_FOO 0xf3, 0x0f, 0x1e, 0xfa, 0x55\n"
            "#define SJ_LIN_STOLEN_FOO 6\n"
            "static const uint8_t p_foo[5] = { SJ_LIN_SIG_FOO };\n"
        )
        defs = extract_c_int_defines(sample)
        self.assertEqual(defs["SJ_LIN_STOLEN_FOO"], 6)
        expanded = preprocess_sj_conditionals(sample, defs)
        self.assertIn("{ 0xf3, 0x0f, 0x1e, 0xfa, 0x55 }", expanded)
        m_list = expanded.split("{", 1)[1].split("}", 1)[0]
        self.assertEqual(parse_c_byte_list(m_list, defs), b"\xf3\x0f\x1e\xfa\x55")

    def test_port_end_to_end_on_available_dst_triples(self) -> None:
        cand_roots = [
            os.environ.get("STARVEJIT_DST_BUILDS_DIR", ""),
            "/mnt/data/starvejit-768999-work/builds",
            "/tmp/starvejit-pr.3ViahEpG/builds",
        ]
        builds_dir = next((Path(p) for p in cand_roots if p and Path(p).is_dir()), None)
        if builds_dir is None or not all((builds_dir / b).is_dir() for b in ("768513", "768736", "768999")):
            self.skipTest("Local 3-role DST binary sets (768513/768736/768999) not present")

        p513 = discover_binary_triple(dst_dir=builds_dir / "768513")
        p736 = discover_binary_triple(dst_dir=builds_dir / "768736")
        p999 = discover_binary_triple(dst_dir=builds_dir / "768999")
        if not all(p.is_file() for d in (p513, p736, p999) for p in d.values()):
            self.skipTest("Incomplete 3-role binaries in local staging dir")

        with tempfile.TemporaryDirectory() as td:
            tdir = Path(td)
            # 1. Stale/mixed target binary must be rejected immediately
            with self.assertRaisesRegex(ValueError, "Stale/mixed target binary rejected"):
                port_dst_build(
                    "768736",
                    "768999",
                    p736,
                    {**p999, "linux_server": p513["linux_server"]},
                    repo=ROOT,
                    out_dir=tdir / "bad_mix",
                )

            # 2. Routine maintenance build (768513 -> 768736): 0 semantic diffs -> ready_ok=True directly
            ok_736, _, rep_736 = port_dst_build(
                "768513", "768736", p513, p736, repo=ROOT, out_dir=tdir / "out_768736"
            )
            self.assertTrue(ok_736, rep_736)
            self.assertEqual(rep_736["unresolved_rvas"], [])
            self.assertEqual(rep_736["verification_errors"], [])
            self.assertEqual(rep_736["critical_semantic_changes"], [])

            # 3. Engine-layout & contract-changing build (768736 -> 768999):
            #    0 unresolved RVAs & 0 verification errors, auto-detects contracts + layout shifts,
            #    blocks unreviewed activation (`ready_ok=False`), and succeeds with allow_semantic_diffs=True.
            ok_999_blocked, bun_999, rep_999 = port_dst_build(
                "768736", "768999", p736, p999, repo=ROOT, out_dir=tdir / "out_768999"
            )
            self.assertFalse(ok_999_blocked)
            self.assertEqual(rep_999["unresolved_rvas"], [])
            self.assertEqual(rep_999["layout_warnings"], [])
            self.assertEqual(rep_999["verification_errors"], [])
            self.assertGreater(len(rep_999["critical_semantic_changes"]), 0)
            self.assertTrue(bun_999.meta["contracts"]["em_deferred_pos_sleep"])
            self.assertTrue(bun_999.meta["contracts"]["addcomp_reuses_existing_proxy"])
            self.assertEqual(bun_999.meta["layouts"]["cEntityManager"]["linux_x64"]["sleep_on"], "0x238")
            self.assertEqual(bun_999.meta["layouts"]["cEntityManager"]["win64_msvc"]["sleep_on"], "0x288")

    def test_expanded_layouts_and_meta_codegen_determinism_across_all_builds(self) -> None:
        # Vtable indirect call/jmp [reg+disp] must never be mistaken for struct field displacements
        self.assertEqual(insn_signed_struct_disps("QWORD PTR [rax+0x18]", ins_mn="call"), [])
        self.assertEqual(insn_signed_struct_disps("QWORD PTR [rax+0x30]", ins_mn="jmp"), [])
        self.assertEqual(insn_signed_struct_disps("r8,QWORD PTR [rdx+0x18]", ins_mn="mov"), [0x18])

        abi_hdr = (ROOT / "dst/opt/sj_dst_abi.h").read_text(encoding="utf-8")
        self.assertIn("#define SJ_ENT_NV_REARM_CLEAN_VAL", abi_hdr)

        for cls_name, (prefix, _) in LAYOUT_CLASS_PREFIXES.items():
            abis = CLASS_FIELD_SPECS[cls_name]
            if "linux_x64" in abis and "win64_msvc" in abis:
                lin_fields = {sp.field for sp in abis["linux_x64"]}
                win_fields = {sp.field for sp in abis["win64_msvc"]}
                for shared_field in sorted(lin_fields & win_fields):
                    unified_macro = f"{prefix}_OFF_{shared_field.upper()}"
                    self.assertRegex(
                        abi_hdr,
                        re.compile(rf"^\s*#\s*define\s+{re.escape(unified_macro)}\b", re.M),
                        f"Missing platform-unified macro {unified_macro} in dst/opt/sj_dst_abi.h",
                    )

        for bid in list_known_builds(ROOT):
            bundle = load_build(bid, repo=ROOT)
            layouts = bundle.meta["layouts"]
            self.assertEqual(set(layouts.keys()), set(LAYOUT_CLASS_PREFIXES.keys()), bid)
            for cls_name, abis in CLASS_FIELD_SPECS.items():
                for abi_name, specs in abis.items():
                    self.assertIn(abi_name, layouts[cls_name], f"{bid}:{cls_name}")
                    expected_fields = {sp.field for sp in specs}
                    self.assertEqual(
                        set(layouts[cls_name][abi_name].keys()),
                        expected_fields,
                        f"{bid}:{cls_name}.{abi_name}",
                    )
            rendered_a = render_meta_inc(bundle)
            rendered_b = render_meta_inc(bundle)
            self.assertEqual(rendered_a, rendered_b, bid)
            self.assertEqual(rendered_a, (bundle.build_dir / "meta.inc").read_text(encoding="utf-8"), bid)

        b999 = load_build("768999", repo=ROOT)
        self.assertEqual(b999.meta["layouts"]["cEntity"]["linux_x64"]["nv_dirty_rearm"], "0x1a9")
        self.assertEqual(b999.meta["layouts"]["cEntity"]["win64_msvc"]["nv_dirty_rearm"], "0x1c1")

    def test_layout_verifier_fails_closed_on_tampered_offset_and_mutated_binary(self) -> None:
        cand_roots = [
            os.environ.get("STARVEJIT_DST_BUILDS_DIR", ""),
            "/mnt/data/starvejit-768999-work/builds",
            "/tmp/starvejit-pr.3ViahEpG/builds",
        ]
        builds_dir = next((Path(p) for p in cand_roots if p and (Path(p) / "768999").is_dir()), None)
        if builds_dir is None:
            self.skipTest("Local 768999 3-role DST binary set not present")
        p999 = discover_binary_triple(dst_dir=builds_dir / "768999")
        if not all(p.is_file() for p in p999.values()):
            self.skipTest("Incomplete 768999 3-role binaries")

        bundle = load_build("768999", repo=ROOT)
        lin_img = ELF64Image(p999["linux_server"])
        srv_img = PE64Image(p999["windows_server"])
        cli_img = PE64Image(p999["windows_client"])

        # 1. Tampered offset in build.json must fail closed naming the exact class.field
        bad_bundle = copy.deepcopy(bundle)
        bad_bundle.meta["layouts"]["cEntity"]["linux_x64"]["nv_dirty_rearm"] = "0x1ab"
        bad_bundle.meta["layouts"]["btRigidBody"]["win64_msvc"]["linear_velocity"] = "0x16c"
        _, errs_json = verify_struct_layouts(bad_bundle, p999, lin_img, srv_img, cli_img)
        joined_json = "\n".join(errs_json)
        self.assertIn("linux_server layout cEntity.nv_dirty_rearm=0x1ab", joined_json)
        self.assertIn("windows_server layout btRigidBody.linear_velocity=0x16c", joined_json)
        self.assertIn("windows_client layout btRigidBody.linear_velocity=0x16c", joined_json)

        # 2. Mutated displacement byte inside temporary binary copies must fail closed!
        with tempfile.TemporaryDirectory() as td:
            tdir = Path(td)
            tmp_lin = tdir / p999["linux_server"].name
            tmp_srv = tdir / p999["windows_server"].name
            shutil.copy2(p999["linux_server"], tmp_lin)
            shutil.copy2(p999["windows_server"], tmp_srv)

            lr = eval_linux_rva_dict(bundle.bindings["linux_engine_rvas"])
            lin_fn_rva = lr["DST_OFF_ENT_POST_SERIALIZE"]
            t_va_l, _, t_raw_l, _ = lin_img.sec_map[".text"]
            lin_off0 = t_raw_l + (lin_fn_rva - t_va_l)
            lin_bytes = bytearray(tmp_lin.read_bytes())
            old_disp_l = struct.pack("<I", 0x1A9)
            new_disp_l = struct.pack("<I", 0x1AF)
            window_l = bytes(lin_bytes[lin_off0 : lin_off0 + 0x350])
            self.assertIn(old_disp_l, window_l)
            lin_bytes[lin_off0 : lin_off0 + 0x350] = window_l.replace(old_disp_l, new_disp_l)
            tmp_lin.write_bytes(lin_bytes)

            srv_fn_rva = int(bundle.bindings["win64_engine_profiles"]["windows_server"]["rm3"]["ent_postser_fn"], 16)
            t_va_w, _, t_raw_w, _ = srv_img.sec_map[".text"]
            srv_off0 = t_raw_w + (srv_fn_rva - t_va_w)
            srv_bytes = bytearray(tmp_srv.read_bytes())
            old_disp_w = struct.pack("<I", 0x1C1)
            new_disp_w = struct.pack("<I", 0x1C7)
            window_w = bytes(srv_bytes[srv_off0 : srv_off0 + 0x350])
            self.assertIn(old_disp_w, window_w)
            srv_bytes[srv_off0 : srv_off0 + 0x350] = window_w.replace(old_disp_w, new_disp_w)
            tmp_srv.write_bytes(srv_bytes)

            tampered_paths = {
                "linux_server": tmp_lin,
                "windows_server": tmp_srv,
                "windows_client": p999["windows_client"],
            }
            _, errs_bin = verify_struct_layouts(
                bundle,
                tampered_paths,
                ELF64Image(tmp_lin),
                PE64Image(tmp_srv),
                cli_img,
            )
            joined_bin = "\n".join(errs_bin)
            self.assertIn("linux_server layout cEntity.nv_dirty_rearm=0x1a9", joined_bin)
            self.assertIn("windows_server layout cEntity.nv_dirty_rearm=0x1c1", joined_bin)

    def test_sj_dst_abi_header_compiles_cleanly_on_linux_gcc_and_win64_mingw(self) -> None:
        c_src = r"""
#include "sj_dst_abi.h"

#ifdef _WIN32
_Static_assert(sizeof(SjDstPtrVec) == 32, "Win64 SjDstPtrVec");
_Static_assert(sizeof(SjDstSsoStr) == 40, "Win64 SjDstSsoStr");
_Static_assert(sizeof(SjDstLunaReg) == 24, "Win64 SjDstLunaReg");
_Static_assert(SJ_ENT_OFF_NV_DIRTY_REARM == SJ_ENT_WIN_OFF_NV_DIRTY_REARM, "Win64 alias");
_Static_assert(SJ_BT_BODY_OFF_LINEAR_VELOCITY == SJ_BT_BODY_WIN_OFF_LINEAR_VELOCITY, "Win64 bt alias");
#else
_Static_assert(sizeof(SjDstPtrVec) == 24, "Linux SjDstPtrVec");
_Static_assert(sizeof(SjDstSsoStr) == 32, "Linux SjDstSsoStr");
_Static_assert(sizeof(SjDstLunaReg) == 32, "Linux SjDstLunaReg");
_Static_assert(SJ_ENT_OFF_NV_DIRTY_REARM == SJ_ENT_LIN_OFF_NV_DIRTY_REARM, "Linux alias");
_Static_assert(SJ_BT_BODY_OFF_LINEAR_VELOCITY == SJ_BT_BODY_LIN_OFF_LINEAR_VELOCITY, "Linux bt alias");
#endif

int main(void)
{
  uint8_t fake_ent[0x240];
  void *items[3] = { (void *)0x11, (void *)0x22, (void *)0x33 };
  SjDstPtrVec vec;
  SjGccRbTreeHeader gcc_tree;
  SjGccRbNode gcc_n1;
  SjMsvcTreeHeader msvc_tree;
  SjMsvcMapNode16 msvc_head, msvc_n1;
  SjDstSsoStr sso;
  SjLunaUserdata ud;
  SjEntityProxy ep;
  SjComponentProxy cp;
  SjDstHashedString hs;
  SjDstTagSet ts;
  SjDstSpatialCell cell;

  memset(fake_ent, 0, sizeof(fake_ent));
  memset(&vec, 0, sizeof(vec));
  memset(&gcc_tree, 0, sizeof(gcc_tree));
  memset(&gcc_n1, 0, sizeof(gcc_n1));
  memset(&msvc_tree, 0, sizeof(msvc_tree));
  memset(&msvc_head, 0, sizeof(msvc_head));
  memset(&msvc_n1, 0, sizeof(msvc_n1));
  memset(&sso, 0, sizeof(sso));
  memset(&ud, 0, sizeof(ud));
  memset(&ep, 0, sizeof(ep));
  memset(&cp, 0, sizeof(cp));
  memset(&hs, 0, sizeof(hs));
  memset(&ts, 0, sizeof(ts));
  memset(&cell, 0, sizeof(cell));

  SJ_ABI_WR(uint32_t, fake_ent, SJ_ENT_OFF_GUID, 0x12345678u);
  SJ_ABI_WR(uint8_t, fake_ent, SJ_ENT_OFF_NV_DIRTY_REARM, SJ_ENT_NV_REARM_CLEAN_VAL);
  sj_abi_wr_f32(fake_ent, SJ_ENT_OFF_CACHED_POS_X, 42.5f);
  if (SJ_ABI_RD(uint32_t, fake_ent, SJ_ENT_OFF_GUID) != 0x12345678u)
    return 1;
  if (sj_abi_rd_u8(fake_ent, SJ_ENT_OFF_NV_DIRTY_REARM) != 0x02u)
    return 2;
  if (sj_abi_rd_f32(fake_ent, SJ_ENT_OFF_CACHED_POS_X) != 42.5f)
    return 3;

  vec.begin = &items[0];
  vec.end = &items[3];
  vec.cap = &items[3];
  if (sj_dst_vec_count(&vec) != 3u || sj_dst_vec_empty(&vec))
    return 4;

  sj_abi_wr_ptr(fake_ent, SJ_ENT_OFF_COMPS_BEGIN, &items[0]);
  sj_abi_wr_ptr(fake_ent, SJ_ENT_OFF_COMPS_END, &items[2]);
  if (sj_abi_vec_count(fake_ent, SJ_ENT_OFF_COMPS_BEGIN, SJ_ENT_OFF_COMPS_END) != 2u)
    return 5;

  gcc_tree.header.parent = &gcc_n1;
  gcc_tree.header.left = &gcc_n1;
  gcc_tree.header.right = &gcc_n1;
  gcc_tree.node_count = 1u;
  gcc_n1.parent = &gcc_tree.header;
  if (sj_gcc_rbtree_first(&gcc_tree) != &gcc_n1 ||
      sj_gcc_rbtree_next(&gcc_tree, &gcc_n1) != NULL)
    return 6;

  msvc_head.is_nil = 1u;
  msvc_head.links.left = &msvc_n1.links;
  msvc_head.links.right = &msvc_n1.links;
  msvc_head.links.parent = &msvc_n1.links;
  /* Populate _Myval byte +0x19 with 0xff to prove VC9 iterator checks +0x29, NEVER +0x19! */
  memset(msvc_n1.val, 0xff, sizeof(msvc_n1.val));
  msvc_n1.is_nil = 0u;
  msvc_n1.links.parent = &msvc_head.links;
  msvc_n1.links.left = &msvc_head.links;
  msvc_n1.links.right = &msvc_head.links;
  msvc_tree.head = &msvc_head.links;
  msvc_tree.size = 1u;
  if (sj_msvc_map16_first(&msvc_tree) != &msvc_n1 ||
      sj_msvc_map16_next(&msvc_tree, &msvc_n1) != NULL)
    return 7;

  /* Verify TagSet is 0x50 bytes with dirty at +0x48 on BOTH Linux GCC and Win64 MSVC */
  if (sizeof(SjDstTagSet) != 0x50u || offsetof(SjDstTagSet, dirty) != 0x48u ||
      offsetof(SjDstTagSet, count) != 0x40u)
    return 11;

#ifdef _WIN32
  memcpy(sso.raw.bx.buf, "wilson", 7);
  sso.raw.len = 6u;
  sso.raw.res = 15u;
#else
  memcpy(sso.u.local_buf, "wilson", 7);
  sso.data = sso.u.local_buf;
  sso.len = 6u;
#endif
  if (sj_dst_sso_len(&sso) != 6u || strcmp(sj_dst_sso_cstr(&sso), "wilson") != 0)
    return 8;

  if (!sj_phys_related_empty(fake_ent))
    return 9;

  /* Exercise representative unified macros across all shared classes */
  {
    size_t sum = (size_t)SJ_TR_OFF_LOCAL_POS_X + SJ_PHYS_OFF_WAKER +
                 SJ_ANIM_OFF_DRAWABLE + SJ_DRAWABLE_ANIM_OFF_LAYER +
                 SJ_NETCOMP_OFF_VIS_MASK + SJ_NETVAR_OFF_VAL +
                 SJ_SOUND_OFF_VOLUME_MULT + SJ_LIGHT_OFF_RADIUS +
                 SJ_FOLLOWER_OFF_OFFSET_X + SJ_MINIMAP_OFF_ICON_HASH +
                 SJ_UITR_OFF_ROTATION + SJ_EM_OFF_SPATIAL_HASH +
                 SJ_SH_OFF_CELL_SIZE + SJ_SIM_OFF_LUA_STATE +
                 SJ_BT_BODY_OFF_LINEAR_VELOCITY + SJ_BT_WORLD_OFF_BROADPHASE +
                 SJ_BT_PROXY_OFF_COLLISION_FILTER_MASK;
    if (sum == 0u)
      return 10;
  }
  (void)ud; (void)ep; (void)cp; (void)hs; (void)ts; (void)cell;
  return 0;
}
"""
        inc_dir = str(ROOT / "dst/opt")
        with tempfile.TemporaryDirectory() as td:
            tdir = Path(td)
            src_file = tdir / "test_abi.c"
            src_file.write_text(c_src, encoding="utf-8")

            for extra_defs in ([], ["-DSTARVEJIT_OPT_UNIT_TEST"]):
                out_bin = tdir / "test_abi_lin"
                subprocess.run(
                    ["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", *extra_defs,
                     f"-I{inc_dir}", str(src_file), "-o", str(out_bin)],
                    check=True,
                )
                subprocess.run([str(out_bin)], check=True)

            mingw = shutil.which("x86_64-w64-mingw32-gcc")
            self.assertIsNotNone(mingw, "x86_64-w64-mingw32-gcc is required for Win64 ABI compile check")
            for extra_defs in (
                [],
                ["-DSTARVEJIT_WIN64_SRV_UNIT_TEST"],
                ["-DSTARVEJIT_WIN64_CLI_UNIT_TEST"],
            ):
                out_exe = tdir / "test_abi_win.exe"
                subprocess.run(
                    [str(mingw), "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", *extra_defs,
                     f"-I{inc_dir}", str(src_file), "-o", str(out_exe)],
                    check=True,
                )

    def test_shared_luna_schema_and_common_compaction_is_canonical_and_byte_identical(self) -> None:
        self.assertEqual(cli_main(["--repo", str(ROOT), "compact", "--check"]), 0)
        root = builds_root(ROOT)
        self.assertTrue((root / LUNA_SCHEMA_FILE).is_file())
        self.assertTrue((root / COMMON_FILE).is_file())
        for p in sorted(root.rglob("*.json")):
            if p.name == "active_build.json":
                continue
            for line in p.read_text(encoding="utf-8").splitlines():
                if len(line) > WIDTH:
                    # Only a single indivisible `"key": "long_scalar"` token may exceed WIDTH.
                    parsed = json.loads("{" + line.strip().rstrip(",") + "}")
                    self.assertEqual(len(parsed), 1, f"{p}: packed line exceeds {WIDTH} cols: {line}")
                    self.assertNotIsInstance(next(iter(parsed.values())), (dict, list))

        for bid in list_known_builds(ROOT):
            raw_bind = json.loads((root / bid / "bindings.json").read_text(encoding="utf-8"))
            self.assertNotIn("luna_class_order", raw_bind)
            self.assertIsInstance(raw_bind["linux_engine_rvas"], dict)
            self.assertEqual(raw_bind["win64_engine_schema"], COMMON_REF)
            for role_tbl in raw_bind["luna_tables"].values():
                for cls_spec in role_tbl.values():
                    self.assertNotIn("methods", cls_spec)

            bundle = load_build(bid, repo=ROOT)
            self.assertEqual(len(bundle.bindings["luna_class_order"]), 33)
            self.assertIsInstance(bundle.bindings["linux_engine_rvas"], list)
            for slice_name, rendered in build_slices(bundle).items():
                checked_in = (bundle.build_dir / slice_name).read_text(encoding="utf-8")
                self.assertEqual(rendered, checked_in, f"{bid}/{slice_name} diverged")

    def test_legacy_expanded_manifests_and_per_build_luna_overrides_round_trip(self) -> None:
        src = load_build("768999", repo=ROOT)
        expected_slices = build_slices(src)

        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            # 1. Backward compatibility: legacy uncompacted build.json + bindings.json load with
            #    neither luna_schema.json nor common.json present and emit byte-identical .inc slices.
            legacy_dir = repo / "dst/builds/768999"
            legacy_dir.mkdir(parents=True)
            (repo / "dst/builds/active_build.json").write_text(
                json.dumps({"active_build": "768999", "compatibility_builds": []}) + "\n",
                encoding="utf-8",
            )
            (legacy_dir / "build.json").write_text(json.dumps(src.meta, indent=2) + "\n", encoding="utf-8")
            (legacy_dir / "bindings.json").write_text(json.dumps(src.bindings, indent=2) + "\n", encoding="utf-8")
            legacy_loaded = load_build("768999", repo=repo)
            self.assertEqual(json.dumps(legacy_loaded.meta), json.dumps(src.meta))
            self.assertEqual(json.dumps(legacy_loaded.bindings), json.dumps(src.bindings))
            self.assertEqual(build_slices(legacy_loaded), expected_slices)

            # 2. Per-build Luna method override & @common section override in a compacted tree:
            shutil.rmtree(repo / "dst/builds")
            shutil.copytree(ROOT / "dst/builds", repo / "dst/builds")
            for rel in (
                "workshop/modmain.lua",
                "workshop/modinfo.lua",
                "workshop/modinfo_chs.lua",
                "workshop/modinfo_cht.lua",
                "workshop/README.txt",
                "workshop/description_en.txt",
                "workshop/description_zh.txt",
                "workshop/description_zht.txt",
                "workshop/description_ko.txt",
                "dst/scripts/starvejit-dst-win64-diagnose.bat",
                "tools/release/package_release.sh",
            ):
                dst_p = repo / rel
                dst_p.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / rel, dst_p)

            self.assertEqual(cli_main(["--repo", str(repo), "codegen"]), 0)
            for bid in list_known_builds(repo):
                for sname in expected_slices:
                    self.assertEqual(
                        (repo / "dst/builds" / bid / sname).read_bytes(),
                        (ROOT / "dst/builds" / bid / sname).read_bytes(),
                    )

            # Synthetic future build 770000 adding a Luna method on Transform and changing an @common hook
            fut_meta = copy.deepcopy(src.meta)
            fut_meta["build"] = "770000"
            fut_bind = copy.deepcopy(src.bindings)
            fut_bind["build"] = "770000"
            fut_bind["luna_tables"]["linux_server"]["Transform"]["methods"].append(["FutureMethod", "member"])
            fut_bind["linux_inject_hooks"] = fut_bind["linux_inject_hooks"][:-1]

            fut_dir = repo / "dst/builds/770000"
            save_build(fut_dir, fut_meta, fut_bind, repo / "dst/builds", use_shared=True)
            raw_fut = json.loads((fut_dir / "bindings.json").read_text(encoding="utf-8"))
            self.assertIn("methods", raw_fut["luna_tables"]["linux_server"]["Transform"])
            self.assertNotIn("methods", raw_fut["luna_tables"]["linux_server"]["Entity"])
            self.assertNotEqual(raw_fut["linux_inject_hooks"], COMMON_REF)

            fut_loaded = load_build("770000", repo=repo)
            self.assertEqual(json.dumps(fut_loaded.bindings), json.dumps(fut_bind))
            diff = compare_build_bundles(load_build("768999", repo=repo), fut_loaded)
            self.assertEqual(len(diff["luna_method_table_diffs"]), 1)
            self.assertEqual(diff["luna_method_table_diffs"][0]["added_methods"], ["FutureMethod"])

            # Re-compacting the whole tree preserves every build 100% losslessly
            self.assertEqual(cli_main(["--repo", str(repo), "compact"]), 0)
            self.assertEqual(cli_main(["--repo", str(repo), "compact", "--check"]), 0)
            self.assertEqual(json.dumps(load_build("770000", repo=repo).bindings), json.dumps(fut_bind))
            self.assertEqual(json.dumps(load_build("768999", repo=repo).bindings), json.dumps(src.bindings))


if __name__ == "__main__":
    main()
