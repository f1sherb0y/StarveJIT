"""End-to-end multi-role DST build porter with fail-closed verification & semantic audit."""

from __future__ import annotations

import copy
import pathlib
import re
import struct
from typing import Dict, List, Optional, Tuple

from .codegen import build_slices, generate_profiles, write_generated
from .store import save_build
from .compare_builds import compare_build_bundles
from .extract import (
    audit_semantic_changes,
    detect_contracts,
    diff_scripts_bundles,
    extract_struct_layouts,
)
from .pe_elf import ELF64Image, PE64Image, open_binary_image
from .prologues import extract_build_prologues, refresh_and_verify_ported_hooks
from .schema import (
    BUILD_ROLES,
    BuildBundle,
    DEFAULT_REPO,
    builds_root,
    discover_binary_triple,
    hex_int,
    identify_known_build,
    load_build,
    verify_triple_identities,
)
from .solver import (
    ResolutionRecord,
    RoleSolver,
    derive_linux_structural_rvas,
    derive_win64_build_and_proc_islands,
    derive_win64_client_fps_rvas,
    derive_win64_phys_motion_vtbl,
    derive_win64_query_vis_call,
)
from .verify_all import NON_RVA_LINUX_MACROS, run_full_build_verification


def _fmt_same(old_str: str, new_val: int) -> str:
    s = old_str.strip()
    m = re.fullmatch(r"0x([0-9a-fA-F]+)([uUlL]*)", s)
    if m:
        w = len(m.group(1))
        suf = m.group(2)
        return f"0x{new_val:0{w}x}{suf}"
    return f"0x{new_val:06x}"


def _find_scripts_zips(dst_dir: Optional[pathlib.Path]) -> List[pathlib.Path]:
    if dst_dir is None or not dst_dir.is_dir():
        return []
    out: List[pathlib.Path] = []
    for rel in ("scripts.zip", "data/databundles/scripts.zip", "../data/databundles/scripts.zip"):
        cand = (dst_dir / rel).resolve()
        if cand.is_file() and cand not in out:
            out.append(cand)
    return out


def _verify_win64_c_signatures(
    bundle: BuildBundle,
    raw_wsrv: PE64Image,
    raw_wcli: PE64Image,
    repo: pathlib.Path,
) -> Tuple[int, List[str]]:
    """Run verify_win64_rvas C-source prologue & stdlib signature checks against `bundle`."""
    from tools import verify_win64_rvas as vw

    hdr_path = str(repo / "dst/opt/sj_dst_win64_rvas.h")
    srv_c_path = str(repo / "dst/opt/sj_dst_opt_win64_server.c")
    inj_c_path = str(repo / "dst/inject/sj_dst_inject_win64.c")

    try:
        _, sigs, _ = vw.parse_srv_c_metadata(srv_c_path, hdr_path, bundle=bundle)
        (srv_s, _), (cli_s, _) = vw.parse_rva_header(hdr_path, bundle=bundle)
        _, isigs = vw.parse_inject_c_metadata(inj_c_path, bundle=bundle)
    except Exception as exc:
        return 0, [f"verify_win64_c_signatures parse error: {exc}"]

    errs: List[str] = []
    checked = 0
    for field, (e_srv, e_cli, msk) in sorted(sigs.items()):
        for role_lbl, rmap, img, exp in (
            ("win64_srv", srv_s, raw_wsrv, e_srv),
            ("win64_cli", cli_s, raw_wcli, e_cli),
        ):
            checked += 1
            rva = rmap[field]
            got = img.read_rva(rva, len(exp))
            if got is None or any((got[i] & msk[i]) != (exp[i] & msk[i]) for i in range(len(exp))):
                errs.append(
                    f"{role_lbl} {field} (0x{rva:x}): got {got.hex() if got else None} != {exp.hex()}"
                )
    for field, (e_srv, e_cli, _) in sorted(isigs.items()):
        for role_lbl, rmap, img, exp in (
            ("win64_srv_inj", srv_s, raw_wsrv, e_srv),
            ("win64_cli_inj", cli_s, raw_wcli, e_cli),
        ):
            checked += 1
            rva = rmap[field]
            got = img.read_rva(rva, len(exp))
            if got != exp:
                errs.append(
                    f"{role_lbl} {field} (0x{rva:x}): got {got.hex() if got else None} != {exp.hex()}"
                )
    return checked, errs


def port_dst_build(
    old_build_id: str,
    new_build_id: str,
    old_role_paths: Dict[str, pathlib.Path],
    new_role_paths: Dict[str, pathlib.Path],
    *,
    repo: pathlib.Path = DEFAULT_REPO,
    out_dir: Optional[pathlib.Path] = None,
    alt_win_srv_paths: Optional[List[pathlib.Path]] = None,
    old_scripts_zip: Optional[pathlib.Path] = None,
    new_scripts_zips: Optional[List[pathlib.Path]] = None,
    set_active: bool = False,
    allow_semantic_diffs: bool = False,
) -> Tuple[bool, BuildBundle, Dict]:
    """
    Port `old_build_id` -> `new_build_id` directly from 3-role binary triples.
    Returns `(ready_ok, candidate_bundle, report_dict)`.
    """
    if not str(new_build_id).isascii() or not str(new_build_id).isdecimal():
        raise ValueError(f"Invalid target DST build ID: {new_build_id!r}")

    old_bundle = load_build(old_build_id, repo=repo)
    ok_old, _, old_errs = verify_triple_identities(old_bundle, old_role_paths, repo=repo)
    if not ok_old:
        raise ValueError(f"Reference build {old_build_id} binary triple mismatch: {old_errs}")

    for role in BUILD_ROLES:
        p = new_role_paths[role]
        if not p.is_file():
            raise FileNotFoundError(f"Missing target {role} binary: {p}")
        img = open_binary_image(p)
        known = identify_known_build(img, role, repo=repo)
        if known is not None and known != str(new_build_id):
            raise ValueError(
                f"Stale/mixed target binary rejected: {role} ({p}) matches existing DST build {known}"
            )

    luna_order: List[str] = old_bundle.bindings["luna_class_order"]
    solvers: Dict[str, RoleSolver] = {
        role: RoleSolver(role, old_role_paths[role], new_role_paths[role], luna_order)
        for role in BUILD_ROLES
    }
    raw_lin = solvers["linux_server"].raw_new
    raw_wsrv = solvers["windows_server"].raw_new
    raw_wcli = solvers["windows_client"].raw_new
    assert isinstance(raw_lin, ELF64Image)
    assert isinstance(raw_wsrv, PE64Image) and isinstance(raw_wcli, PE64Image)

    unresolved: List[Dict] = []

    def track_resolve(role: str, old_rva: int, label: str) -> ResolutionRecord:
        rec = solvers[role].resolve_rva(old_rva, label)
        if "UNRESOLVED" in rec.method:
            unresolved.append(
                {
                    "role": role,
                    "symbol": label,
                    "old_rva": f"0x{old_rva:x}",
                    "fallback_rva": f"0x{rec.new_rva:x}",
                    "method": rec.method,
                }
            )
        return rec

    # 1. Initialize build.json metadata
    meta = copy.deepcopy(old_bundle.meta)
    meta["build"] = str(new_build_id)

    ro_segs = [(va, msz) for (va, msz, fl) in raw_lin.load_segments if fl == 4 and va > 0]
    if not ro_segs:
        raise ValueError(f"{raw_lin.path}: missing read-only PT_LOAD segment (fl==4, va>0)")
    lin_rodata_va, lin_rodata_sz = ro_segs[0]

    lin_anchors: Dict[str, str] = {}
    lin_anchors_int: Dict[int, int] = {}
    for slot_k, old_fn_s in old_bundle.meta["roles"]["linux_server"]["comp_vtable_anchors"].items():
        rec = track_resolve("linux_server", hex_int(old_fn_s), f"comp_vtable_anchors.{slot_k}")
        lin_anchors[slot_k] = _fmt_same(old_fn_s, rec.new_rva)
        lin_anchors_int[hex_int(slot_k)] = rec.new_rva

    meta["roles"]["linux_server"].update(
        {
            "size_bytes": raw_lin.size_bytes,
            "sha256": raw_lin.sha256,
            "gnu_build_id": raw_lin.build_id,
            "rodata_rva": f"0x{lin_rodata_va:06x}",
            "rodata_size": f"0x{lin_rodata_sz:06x}",
            "comp_vtable_anchors": lin_anchors,
        }
    )

    alt_shas: List[str] = []
    for alt_p in alt_win_srv_paths or []:
        if alt_p and alt_p.is_file():
            alt_img = PE64Image(alt_p)
            if (alt_img.ts, alt_img.img_sz, alt_img.ep) != (raw_wsrv.ts, raw_wsrv.img_sz, raw_wsrv.ep):
                raise ValueError(
                    f"--alt-win-srv {alt_p} PE identity (ts={alt_img.ts:#x}, sz={alt_img.img_sz:#x}, ep={alt_img.ep:#x}) "
                    f"does not match primary windows_server"
                )
            if alt_img.sha256.lower() != raw_wsrv.sha256.lower() and alt_img.sha256 not in alt_shas:
                alt_shas.append(alt_img.sha256)

    wsrv_meta = {
        "size_bytes": raw_wsrv.size_bytes,
        "sha256": raw_wsrv.sha256,
        "timestamp": f"0x{raw_wsrv.ts:08x}",
        "size_of_image": f"0x{raw_wsrv.img_sz:08x}",
        "entry_point": f"0x{raw_wsrv.ep:06x}",
        "rdata_rva": f"0x{raw_wsrv.sec_map['.rdata'][0]:06x}",
        "rdata_size": f"0x{raw_wsrv.sec_map['.rdata'][1]:06x}",
    }
    meta["roles"]["windows_server"].pop("alt_sha256", None)
    meta["roles"]["windows_server"].update(wsrv_meta)
    if alt_shas:
        meta["roles"]["windows_server"]["alt_sha256"] = alt_shas

    meta["roles"]["windows_client"].pop("alt_sha256", None)
    meta["roles"]["windows_client"].update(
        {
            "size_bytes": raw_wcli.size_bytes,
            "sha256": raw_wcli.sha256,
            "timestamp": f"0x{raw_wcli.ts:08x}",
            "size_of_image": f"0x{raw_wcli.img_sz:08x}",
            "entry_point": f"0x{raw_wcli.ep:06x}",
            "rdata_rva": f"0x{raw_wcli.sec_map['.rdata'][0]:06x}",
            "rdata_size": f"0x{raw_wcli.sec_map['.rdata'][1]:06x}",
        }
    )

    script_shas, scripts_diff = diff_scripts_bundles(old_scripts_zip, new_scripts_zips or [])
    if script_shas:
        meta["scripts_bundles"]["scripts_zip_sha256"] = script_shas

    # 2. Resolve bindings.json across all 3 roles
    bind = copy.deepcopy(old_bundle.bindings)
    bind["build"] = str(new_build_id)

    for grp in ("linux_lua_symbols", "linux_inject_helpers"):
        for k, v in bind[grp].items():
            rec = track_resolve("linux_server", hex_int(v), f"{grp}.{k}")
            bind[grp][k] = _fmt_same(v, rec.new_rva)

    lin_all_new = {
        **{k: hex_int(v) for k, v in bind["linux_lua_symbols"].items()},
        **{k: hex_int(v) for k, v in bind["linux_inject_helpers"].items()},
    }
    for oh in bind["linux_oracle_hooks"]:
        nm = oh["name"]
        rva = lin_all_new[nm]
        slen = int(oh["sig_len"])
        got = raw_lin.read_rva(rva, slen)
        if got:
            oh["sig"] = got.hex()
            if oh["reloc_off"] >= 0 and oh["reloc_target"] != "luaG_errormsg":
                disp_pos = 4 + int(oh["reloc_off"])
                disp = struct.unpack_from("<i", got, disp_pos)[0]
                tgt = rva + disp_pos + 4 + disp
                oh["reloc_target"] = _fmt_same(oh["reloc_target"], tgt)

    lin_rva_ints: Dict[str, int] = {}
    lin_rva_fmts: Dict[str, str] = {}
    new_lin_pairs: List[List[str]] = []
    for k, expr in old_bundle.bindings["linux_engine_rvas"]:
        if k == "DST_OFF_RODATA_SIZE":
            new_lin_pairs.append([k, f"0x{lin_rodata_sz:06x}UL"])
            continue
        if k in NON_RVA_LINUX_MACROS:
            new_lin_pairs.append([k, expr])
            continue
        m_hex = re.fullmatch(r"0x[0-9a-fA-F]+[uUlL]*", expr.strip())
        if m_hex:
            rec = track_resolve("linux_server", hex_int(expr.rstrip("ULul")), k)
            lin_rva_ints[k] = rec.new_rva
            lin_rva_fmts[k] = expr
            new_lin_pairs.append([k, _fmt_same(expr, rec.new_rva)])
        else:
            new_lin_pairs.append([k, expr])

    # Apply structural vtable derivations & Check C cUITransform discovery
    allow_cfg = meta.get("check_c_allowlist", [])
    vslot_gt = 0x38
    vslot_oa = 0x90
    excl_tid = 0xD74DAE38
    if allow_cfg and "receiver_exclusion_proof" in allow_cfg[0]:
        prf = allow_cfg[0]["receiver_exclusion_proof"]
        vslot_gt = hex_int(prf["vtable_get_type_id_slot"])
        vslot_oa = hex_int(prf["vtable_on_added_slot"])
        excl_tid = hex_int(prf["excluded_type_id"])

    lin_overrides, ui_on_added = derive_linux_structural_rvas(
        raw_lin,
        lin_rva_ints,
        lin_anchors_int,
        vslot_gt,
        vslot_oa,
        excl_tid,
        bin_lin=solvers["linux_server"].bin_new,
    )
    if lin_overrides:
        unresolved = [u for u in unresolved if not (u["role"] == "linux_server" and u["symbol"] in lin_overrides)]
        existing_lin_keys = {pair[0] for pair in new_lin_pairs}
        for pair in new_lin_pairs:
            k = pair[0]
            if k in lin_overrides:
                pair[1] = _fmt_same(lin_rva_fmts.get(k, "0x000000UL"), lin_overrides[k][0])
        ins_pos = next(
            (i for i, pair in enumerate(new_lin_pairs) if pair[0] == "DST_OFF_NV_SMALLARRAY_BASE_VTBL"),
            len(new_lin_pairs),
        )
        for k, (val, _) in lin_overrides.items():
            if k not in existing_lin_keys:
                new_lin_pairs.insert(ins_pos, [k, f"0x{val:06x}UL"])
                ins_pos += 1
    if ui_on_added is not None and allow_cfg:
        allow_cfg[0]["allowed_vcall_targets"] = [f"0x{ui_on_added:06x}"]
        allow_cfg[0]["reason"] = re.sub(
            r"0x[0-9a-fA-F]+",
            lambda m: f"0x{ui_on_added:x}" if m.start() < 120 and "vcall+" not in allow_cfg[0]["reason"][max(0, m.start() - 7) : m.start()] else m.group(0),
            allow_cfg[0]["reason"],
        )

    bind["linux_engine_rvas"] = new_lin_pairs

    # Win64 Dual-Profile symbols, helpers, oracle sig, engine profiles & Luna tables
    for role, rimg in (("windows_server", raw_wsrv), ("windows_client", raw_wcli)):
        for grp in ("win64_lua_symbols", "win64_inject_helpers"):
            for k, v in bind[grp][role].items():
                rec = track_resolve(role, hex_int(v), f"{grp}.{k}")
                bind[grp][role][k] = _fmt_same(v, rec.new_rva)
        err_rva = hex_int(bind["win64_lua_symbols"][role]["lua_error"])
        got_err = rimg.read_rva(err_rva, 9)
        if got_err:
            bind["win64_oracle_lua_error_sig"][role] = got_err.hex()

        wp = bind["win64_engine_profiles"][role]
        for k, v in list(wp.items()):
            if k in ("island_anchor", "np_is_hosting_off"):
                continue
            if isinstance(v, str):
                rec = track_resolve(role, hex_int(v), f"engine.{k}")
                wp[k] = _fmt_same(v, rec.new_rva)
            else:
                for fk, fv in list(v.items()):
                    rec = track_resolve(role, hex_int(fv), f"engine.{k}.{fk}")
                    v[fk] = _fmt_same(fv, rec.new_rva)
        if "bullet" in wp and "phys_threaded_flag" in wp["bullet"] and "phys_motion_vtbl" in wp["bullet"]:
            derived_mvt = derive_win64_phys_motion_vtbl(rimg, hex_int(wp["bullet"]["phys_threaded_flag"]))
            if derived_mvt is not None:
                wp["bullet"]["phys_motion_vtbl"] = _fmt_same(wp["bullet"]["phys_motion_vtbl"], derived_mvt)
                unresolved = [
                    u for u in unresolved if not (u["role"] == role and u["symbol"] == "engine.bullet.phys_motion_vtbl")
                ]
        if "bullet" in wp and "ddw_vtable" in wp["bullet"]:
            derived_bpi = derive_win64_build_and_proc_islands(
                rimg, solvers[role].bin_new, hex_int(wp["bullet"]["ddw_vtable"])
            )
            if derived_bpi is not None:
                wp["bullet"]["build_and_proc_islands"] = _fmt_same(
                    wp["bullet"].get("build_and_proc_islands", "0x000000"), derived_bpi
                )
                unresolved = [
                    u
                    for u in unresolved
                    if not (u["role"] == role and u["symbol"] == "engine.bullet.build_and_proc_islands")
                ]
        if "spatial" in wp:
            sp_w = wp["spatial"]
            for q_key, v_key, call_key in (
                ("query_cached", "vis_cached", "query_cached_vis_call"),
                ("query_raw", "vis_raw", "query_raw_vis_call"),
            ):
                if q_key in sp_w and v_key in sp_w:
                    derived_call = derive_win64_query_vis_call(
                        solvers[role].bin_new, hex_int(sp_w[q_key]), hex_int(sp_w[v_key])
                    )
                    if derived_call is not None:
                        sp_w[call_key] = _fmt_same(sp_w.get(call_key, "0x000000"), derived_call)
                        unresolved = [
                            u
                            for u in unresolved
                            if not (u["role"] == role and u["symbol"] == f"engine.spatial.{call_key}")
                        ]

    luna_diffs_all: List[Dict] = []
    for role in BUILD_ROLES:
        luna_diffs_all.extend(solvers[role].luna_diffs)
        luna_new = solvers[role].luna_new
        for cls, spec in bind["luna_tables"][role].items():
            reg_b, tag_b, ents_b = luna_new[cls]
            spec["reg_table_rva"] = _fmt_same(spec["reg_table_rva"], reg_b)
            spec["tag_rva"] = _fmt_same(spec["tag_rva"], tag_b)
            spec["methods"] = [[e["name"], e["kind"]] for e in ents_b]
            for fk in ("thunk_rva", "vtbl_rva"):
                ov = hex_int(spec[fk])
                if ov:
                    rec = track_resolve(role, ov, f"luna.{cls}.{fk}")
                    spec[fk] = _fmt_same(spec[fk], rec.new_rva)

    # Win64 Client-exclusive RVAs, structural IAT & RIP-ref derivations, and signatures
    wcli_ex = bind["win64_client_exclusive"]
    wcli_ex["g_netmgr"] = bind["win64_engine_profiles"]["windows_client"]["g_netmgr"]
    cli_iat = raw_wcli.iat_map()
    iat_lookup: Dict[Tuple[str, Optional[int], Optional[str]], int] = {
        (dll, ord_n, fn_nm): slot_rva for slot_rva, (dll, ord_n, fn_nm) in cli_iat.items()
    }
    iat_fields = set(wcli_ex.get("iat_imports", {}).keys())

    for k, v in list(wcli_ex["rvas"].items()):
        if k in iat_fields:
            ispec = wcli_ex["iat_imports"][k]
            key = (ispec["dll"].lower(), ispec.get("ordinal"), ispec.get("name"))
            slot = iat_lookup.get(key)
            if slot is not None:
                wcli_ex["rvas"][k] = _fmt_same(v, slot)
                continue
        rec = track_resolve("windows_client", hex_int(v), f"client.{k}")
        wcli_ex["rvas"][k] = _fmt_same(v, rec.new_rva)

    # Structurally derive render_references .data targets & vtable_checks function slots
    for src_field, disp_off, tgt_field in wcli_ex.get("render_references", []):
        if src_field in wcli_ex["rvas"] and tgt_field in wcli_ex["rvas"]:
            site = hex_int(wcli_ex["rvas"][src_field]) + int(disp_off)
            raw_d = raw_wcli.read_rva(site, 4)
            if raw_d:
                tgt_rva = site + 4 + struct.unpack("<i", raw_d)[0]
                if raw_wcli.sec_of_rva(tgt_rva) == ".data":
                    wcli_ex["rvas"][tgt_field] = _fmt_same(wcli_ex["rvas"][tgt_field], tgt_rva)
                    unresolved = [
                        u for u in unresolved if not (u["role"] == "windows_client" and u["symbol"] == f"client.{tgt_field}")
                    ]

    unresolved_syms = {(u["role"], u["symbol"]) for u in unresolved}
    for vt_field, slot_idx, fn_field in wcli_ex.get("vtable_checks", []):
        if vt_field in wcli_ex["rvas"] and fn_field in wcli_ex["rvas"]:
            vt_unres = ("windows_client", f"client.{vt_field}") in unresolved_syms
            fn_unres = ("windows_client", f"client.{fn_field}") in unresolved_syms
            if vt_unres and not fn_unres and ".rdata" in raw_wcli.sec_map:
                # Reverse vtable derivation for <4-slot vtables (e.g. vtbl_render_anim -> render_anim_fn)
                fn_rva = hex_int(wcli_ex["rvas"][fn_field])
                if fn_rva and raw_wcli.sec_of_rva(fn_rva) == ".text":
                    rd_va, rd_vsz, rd_raw, _ = raw_wcli.sec_map[".rdata"]
                    rd_buf = raw_wcli.data[rd_raw : rd_raw + rd_vsz]
                    needle_ptr = struct.pack("<Q", raw_wcli.img_base + fn_rva)
                    cand_vts: List[int] = []
                    for off in range(0, len(rd_buf) - 7, 8):
                        if rd_buf[off : off + 8] == needle_ptr:
                            cand_vt = rd_va + off - int(slot_idx) * 8
                            if rd_va <= cand_vt < rd_va + rd_vsz:
                                cand_vts.append(cand_vt)
                    if len(cand_vts) == 1:
                        wcli_ex["rvas"][vt_field] = _fmt_same(wcli_ex["rvas"][vt_field], cand_vts[0])
                        unresolved = [
                            u
                            for u in unresolved
                            if not (u["role"] == "windows_client" and u["symbol"] == f"client.{vt_field}")
                        ]
                        unresolved_syms.discard(("windows_client", f"client.{vt_field}"))
                        continue
            vt_rva = hex_int(wcli_ex["rvas"][vt_field])
            fn_rva = raw_wcli.read_ptr_rva(vt_rva + int(slot_idx) * 8)
            if fn_rva and raw_wcli.sec_of_rva(fn_rva) == ".text":
                wcli_ex["rvas"][fn_field] = _fmt_same(wcli_ex["rvas"][fn_field], fn_rva)
                unresolved = [
                    u for u in unresolved if not (u["role"] == "windows_client" and u["symbol"] == f"client.{fn_field}")
                ]
                unresolved_syms.discard(("windows_client", f"client.{fn_field}"))

    # Structurally derive Win64 client FPS/audio target RVAs from .pdata bounds & call graph
    cli_dir = bind["win64_engine_profiles"]["windows_client"]["direct"]
    fps_derived = derive_win64_client_fps_rvas(
        solvers["windows_client"].bin_new,
        hex_int(wcli_ex["rvas"].get("sim_frame_step", "0")),
        hex_int(cli_dir.get("fn_snd_play1", "0")),
        hex_int(cli_dir.get("fn_snd_play2", "0")),
    )
    for fk, fval in fps_derived.items():
        wcli_ex["rvas"][fk] = _fmt_same(wcli_ex["rvas"].get(fk, "0x000000"), fval)
        unresolved = [
            u for u in unresolved if not (u["role"] == "windows_client" and u["symbol"] == f"client.{fk}")
        ]

    # 3. Detect contracts, drop retired symbols, extract struct layouts, refresh/verify hooks, and extract prologues
    contracts = detect_contracts(old_bundle, solvers, bind)
    meta["contracts"] = contracts
    if contracts.get("addcomp_reuses_existing_proxy"):
        bind["linux_engine_rvas"] = [
            pair for pair in bind["linux_engine_rvas"] if pair[0] != "DST_OFF_ENT_GETCOMP_BY_ID"
        ]
        unresolved = [u for u in unresolved if u["symbol"] != "DST_OFF_ENT_GETCOMP_BY_ID"]

    layouts, layout_warnings = extract_struct_layouts(
        old_bundle,
        new_role_paths,
        solvers,
        bind,
        bool(contracts.get("phys_setshape_checks_related_list")),
    )
    meta["layouts"] = layouts
    wcli_hosting = layouts.get("cWin64Client", {}).get("win64_msvc", {}).get("netmgr_is_hosting")
    if wcli_hosting:
        bind["win64_engine_profiles"]["windows_client"]["np_is_hosting_off"] = _fmt_same(
            bind["win64_engine_profiles"]["windows_client"]["np_is_hosting_off"],
            hex_int(wcli_hosting),
        )

    hook_errors, hook_semantic_diffs = refresh_and_verify_ported_hooks(
        old_bundle, solvers, bind, contracts, layouts
    )

    prologues, prologue_errors = extract_build_prologues(
        contracts, bind, new_role_paths, raw_lin, raw_wsrv, raw_wcli
    )
    bind["prologues"] = prologues

    # 4. Write candidate profile & generated .inc slices. Builds under dst/builds/ are stored
    # compactly against luna_schema.json + common.json; --out-dir candidates stay self-contained.
    target_dir = (out_dir.resolve() if out_dir else (builds_root(repo) / str(new_build_id)))
    target_dir.mkdir(parents=True, exist_ok=True)
    in_tree = target_dir.parent.resolve() == builds_root(repo).resolve()
    save_build(target_dir, meta, bind, builds_root(repo), use_shared=in_tree)

    new_bundle = BuildBundle(build_id=str(new_build_id), build_dir=target_dir, meta=meta, bindings=bind)
    for fnm, content in build_slices(new_bundle).items():
        write_generated(target_dir / fnm, content)

    # 5. Full static verification + semantic audit
    ok_ver, ver_report, ver_errors = run_full_build_verification(
        new_bundle, new_role_paths, repo=repo, check_sha256=True
    )
    w_sig_cnt, w_sig_errs = _verify_win64_c_signatures(new_bundle, raw_wsrv, raw_wcli, repo)
    ver_report["checks"]["win64_engine_c_signatures"] = w_sig_cnt
    all_ver_errors = list(hook_errors) + list(prologue_errors) + list(ver_errors) + list(w_sig_errs)

    semantic_changes = list(hook_semantic_diffs) + audit_semantic_changes(old_bundle, layouts, solvers, bind)
    critical_semantic = [s for s in semantic_changes if s["severity"] == "CRITICAL"]
    bundle_diff = compare_build_bundles(old_bundle, new_bundle)

    ready_ok = (
        len(unresolved) == 0
        and len(layout_warnings) == 0
        and len(all_ver_errors) == 0
        and (allow_semantic_diffs or len(critical_semantic) == 0)
    )

    if set_active:
        if out_dir is not None and target_dir != (builds_root(repo) / str(new_build_id)).resolve():
            raise ValueError("--set-active requires writing directly into dst/builds/<build>")
        if not ready_ok:
            raise RuntimeError(
                f"Refusing --set-active for DST {new_build_id}: "
                f"unresolved={len(unresolved)}, layout_warnings={len(layout_warnings)}, "
                f"verification_errors={len(all_ver_errors)}, critical_semantic_diffs={len(critical_semantic)} "
                f"(audit semantic diffs first, then re-run or pass --allow-semantic-diffs)"
            )
        generate_profiles(repo, str(new_build_id), set_active=True)

    report = {
        "from_build": old_build_id,
        "to_build": str(new_build_id),
        "output_dir": str(target_dir),
        "solver_stats": {r: solvers[r].stats for r in BUILD_ROLES},
        "contract_diffs": bundle_diff["contract_diffs"],
        "layout_diffs": bundle_diff["layout_diffs"],
        "layout_warnings": layout_warnings,
        "luna_table_diffs": luna_diffs_all,
        "unresolved_rvas": unresolved,
        "verification_checks": ver_report["checks"],
        "verification_errors": all_ver_errors,
        "critical_semantic_changes": critical_semantic,
        "info_semantic_changes_count": len(semantic_changes) - len(critical_semantic),
        "scripts_diff": scripts_diff,
        "ready_to_activate": ready_ok,
    }
    return ready_ok, new_bundle, report
