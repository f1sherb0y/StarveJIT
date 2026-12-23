"""Bidirectional struct layout extractor, contract detector, and semantic function diff auditor."""

from __future__ import annotations

import bisect
from collections import Counter
import copy
import difflib
import hashlib
import pathlib
import re
import struct
from typing import Dict, List, Optional, Set, Tuple, Union
import zipfile

try:
    from tools.bin_cfg.binary_disasm import BinaryImage
except ModuleNotFoundError:
    from bin_cfg.binary_disasm import BinaryImage  # type: ignore[no-redef]
from .pe_elf import ELF64Image, PE64Image
from .schema import BuildBundle, hex_int
from .solver import RE_HEX_TARGET, RE_RIP_COMMENT, RoleSolver
from .verify_all import _waker_loads

RE_STRUCT_MEM = re.compile(
    r"\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))"
    r"(?:\+(0x[0-9a-fA-F]+))?\]"
)


def _insn_struct_disps(ins_op: str) -> List[int]:
    main = ins_op.partition("#")[0]
    out: List[int] = []
    for m in RE_STRUCT_MEM.finditer(main):
        out.append(int(m.group(1), 16) if m.group(1) else 0)
    return out


def _follow_single_tail_jmp(bimg: BinaryImage, fn_rva: int, max_insns: int = 10) -> int:
    insns = bimg.get_function_insns(fn_rva)
    for ins in insns[:max_insns]:
        if ins.mn == "jmp":
            op_main = ins.op.partition("#")[0].strip()
            mt = RE_HEX_TARGET.match(op_main)
            if mt:
                return int(mt.group(1), 16) - bimg.img_base
    return fn_rva


RE_GP64 = re.compile(r"\b(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))\b")
RE_GP32 = re.compile(r"\b(?:e(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15)d)\b")
RE_GP8_16 = re.compile(
    r"\b(?:[abcd]x|[sd]i|bp|[abcd][lh]|(?:si|di|bp)l|r(?:8|9|10|11|12|13|14|15)[wb])\b"
)


def _layout_align_token(solver: RoleSolver, bimg: BinaryImage, rva: int, is_old: bool, fn_start: int, fn_end: int) -> str:
    """Register-allocation-invariant instruction token for aligning modified functions."""
    ins = bimg.insn_by_rva[rva]
    mn = ins.mn
    tgt_info = solver._insn_target(bimg, rva)
    if tgt_info is not None:
        kind, tgt = tgt_info
        if fn_start <= tgt < fn_end:
            return f"{mn} LOCAL_{kind}"
        mapped = solver.mapping.get(tgt) if is_old else tgt
        if mapped is not None and (not is_old or tgt in solver.mapping):
            return f"{mn} {kind}:0x{mapped:x}"
        return f"{mn} {kind}_EXT"
    op_main = ins.op.partition("#")[0].strip()
    op_norm = RE_STRUCT_MEM.sub("[PTR+DISP]", op_main)
    op_norm = re.sub(r"\[rsp(?:[+-]0x[0-9a-fA-F]+)?\]", "[RSP]", op_norm)
    op_norm = re.sub(r"\[rip[+-]0x[0-9a-fA-F]+\]", "[RIP]", op_norm)
    op_norm = RE_GP64.sub("R64", op_norm)
    op_norm = RE_GP32.sub("R32", op_norm)
    op_norm = RE_GP8_16.sub("R8", op_norm)
    op_norm = re.sub(r"\b0x[0-9a-fA-F]{3,}\b", "IMM", op_norm)
    return f"{mn} {op_norm}"


def _extract_aligned_offset(
    solver: RoleSolver,
    old_fn: int,
    new_fn: int,
    old_off: int,
    max_bytes: int = 0x680,
) -> Tuple[Optional[int], str]:
    """
    Extract a struct field offset in `new_fn` by aligning disassembled instructions of
    `old_fn` and `new_fn` (using both exact-register and register-class-invariant passes)
    and reading the displacement at every instruction that carried `old_off`.
    """
    arr_a = solver.bin_old.all_insns_sorted_rva
    arr_b = solver.bin_new.all_insns_sorted_rva
    end_a = min(solver.fn_end_old.get(old_fn, old_fn + max_bytes), old_fn + max_bytes)
    end_b = min(solver.fn_end_new.get(new_fn, new_fn + max_bytes), new_fn + max_bytes)
    if end_a <= old_fn:
        end_a = old_fn + max_bytes
    if end_b <= new_fn:
        end_b = new_fn + max_bytes

    rvas_a = arr_a[bisect.bisect_left(arr_a, old_fn) : bisect.bisect_left(arr_a, end_a)]
    rvas_b = arr_b[bisect.bisect_left(arr_b, new_fn) : bisect.bisect_left(arr_b, end_b)]
    if not rvas_a or not rvas_b:
        return None, "empty_disasm"

    def collect_votes(imap: Dict[int, int]) -> Counter:
        v: Counter = Counter()
        for ra in rvas_a:
            da = _insn_struct_disps(solver.bin_old.insn_by_rva[ra].op)
            if old_off not in da:
                continue
            rb = imap.get(ra)
            if rb is None or rb not in solver.bin_new.insn_by_rva:
                continue
            db = _insn_struct_disps(solver.bin_new.insn_by_rva[rb].op)
            if len(db) == 1:
                v[db[0]] += 1
            elif len(da) == len(db):
                for xa, xb in zip(da, db):
                    if xa == old_off:
                        v[xb] += 1
        return v

    votes = collect_votes(solver.align_function_insns(old_fn, new_fn))
    top_cnt = votes.most_common(1)[0][1] if votes else 0
    if (
        not votes
        or (len(votes) > 1 and top_cnt * 4 < sum(votes.values()) * 3)
        or (top_cnt == 1 and len(rvas_a) > 40)
    ):
        # Pass 2: Register-allocation-invariant alignment (requiring >=2-insn matching blocks on large fns)
        toks_a = [_layout_align_token(solver, solver.bin_old, r, True, old_fn, end_a) for r in rvas_a]
        toks_b = [_layout_align_token(solver, solver.bin_new, r, False, new_fn, end_b) for r in rvas_b]
        sm = difflib.SequenceMatcher(None, toks_a, toks_b, autojunk=False)
        min_blk = 2 if len(rvas_a) > 40 else 1
        reg_imap = {
            rvas_a[ia + t]: rvas_b[ib + t]
            for ia, ib, n in sm.get_matching_blocks()
            if n >= min_blk
            for t in range(n)
        }
        votes2 = collect_votes(reg_imap)
        if votes2:
            votes = votes2

    if votes:
        best, cnt = votes.most_common(1)[0]
        tot = sum(votes.values())
        if cnt == tot or (cnt >= 2 and cnt * 4 >= tot * 3):
            return best, f"aligned({cnt}/{tot})"
        return best, f"AMBIGUOUS({dict(votes)})"

    # Fallback for 1-displacement simple getter/setter when FDE bounds are absent
    all_db: Set[int] = set()
    for rb in rvas_b[:16]:
        ins = solver.bin_new.insn_by_rva[rb]
        for d in _insn_struct_disps(ins.op):
            if d > 0:
                all_db.add(d)
        if ins.mn in ("ret", "retq"):
            break
    if len(all_db) == 1:
        return next(iter(all_db)), "singleton_getter"

    return None, "NOT_FOUND"


def _fmt_off_like(old_val: str, new_int: int) -> str:
    m = re.fullmatch(r"0x([0-9a-fA-F]+)", old_val.strip())
    w = len(m.group(1)) if m else 2
    return f"0x{new_int:0{w}x}"


def _eval_linux_rva_dict(pairs: List[List[str]] | List[Tuple[str, str]]) -> Dict[str, int]:
    lr: Dict[str, int] = {}
    for k, expr in pairs:
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", expr)
        for ok, ov in list(lr.items()):
            e = re.sub(rf"\b{ok}\b", str(ov), e)
        try:
            lr[k] = int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            pass
    return lr


def _luna_mfunc_rva(
    img: Union[ELF64Image, PE64Image],
    luna_role_tables: Dict,
    cls_name: str,
    method_name: str,
) -> int:
    reg_rva = hex_int(luna_role_tables[cls_name]["reg_table_rva"])
    ents, _ = img.parse_luna_reg_table(reg_rva)
    return next(e["mfunc_rva"] for e in (ents or []) if e["name"] == method_name)


def extract_struct_layouts(
    old_bundle: BuildBundle,
    role_paths_new: Dict[str, pathlib.Path],
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
    has_related_list: bool,
) -> Tuple[Dict, List[str]]:
    """
    Automatically extract cPhysicsComponent, cAnimStateComponent, cDrawableAnim, and
    cEntityManager field offsets across Linux x86-64 and Win64 MSVC directly from the
    new binaries' disassembled accessor methods.
    """
    layouts = copy.deepcopy(old_bundle.meta["layouts"])
    warnings: List[str] = []

    old_lr = _eval_linux_rva_dict(old_bundle.bindings["linux_engine_rvas"])
    new_lr = _eval_linux_rva_dict(new_bindings["linux_engine_rvas"])

    s_lin = solvers["linux_server"]
    s_srv = solvers["windows_server"]
    s_cli = solvers["windows_client"]

    # 1. Linux cPhysicsComponent, cAnimStateComponent, cEntityManager
    old_phys_lin = old_bundle.meta["layouts"]["cPhysicsComponent"]["linux_x64"]
    new_phys_lin = layouts["cPhysicsComponent"]["linux_x64"]

    waker_lin = _waker_loads(role_paths_new["linux_server"], new_lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"], 0)
    if len(waker_lin) == 1:
        new_phys_lin["waker"] = _fmt_off_like(old_phys_lin["waker"], next(iter(waker_lin)))
    else:
        warnings.append(f"linux_server cPhysicsComponent.waker ambiguous: {sorted(hex(x) for x in waker_lin)}")

    old_lin_postser = s_lin.raw_old.read_ptr_rva(old_lr["DST_OFF_VTBL_COMP_PHYSICS"] + 0xB0) or 0
    new_lin_postser = s_lin.raw_new.read_ptr_rva(new_lr["DST_OFF_VTBL_COMP_PHYSICS"] + 0xB0) or 0

    def old_lin_luna(cls: str, mth: str) -> int:
        return _luna_mfunc_rva(s_lin.raw_old, old_bundle.bindings["luna_tables"]["linux_server"], cls, mth)

    def new_lin_luna(cls: str, mth: str) -> int:
        return _luna_mfunc_rva(s_lin.raw_new, new_bindings["luna_tables"]["linux_server"], cls, mth)

    lin_phys_sources = [
        ("owner_ent", old_lr["DST_OFF_PHYS_UPDATE_ACTIVE"], new_lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("transform", old_lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"], new_lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"]),
        ("radius", old_lin_luna("Physics", "GetRadius"), new_lin_luna("Physics", "GetRadius")),
        ("mass", old_lin_luna("Physics", "GetMass"), new_lin_luna("Physics", "GetMass")),
        ("height", old_lin_luna("Physics", "GetHeight"), new_lin_luna("Physics", "GetHeight")),
        ("world", old_lr["DST_OFF_PHYS_ADD_TO_WORLD"], new_lr["DST_OFF_PHYS_ADD_TO_WORLD"]),
        ("motor_x", old_lin_luna("Physics", "GetMotorVel"), new_lin_luna("Physics", "GetMotorVel")),
        ("motor_y", old_lin_luna("Physics", "GetMotorVel"), new_lin_luna("Physics", "GetMotorVel")),
        ("motor_z", old_lin_luna("Physics", "GetMotorVel"), new_lin_luna("Physics", "GetMotorVel")),
        ("body", old_lr["DST_OFF_PHYS_UPDATE_ACTIVE"], new_lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("shape", old_lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"], new_lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"]),
        ("sec_world_obj", old_lr["DST_OFF_PHYS_REM_FROM_WORLD"], new_lr["DST_OFF_PHYS_REM_FROM_WORLD"]),
        ("motion_state", old_lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"], new_lr["DST_OFF_DB_PHYSICS_SETSHAPE_FN"]),
        ("active", old_lin_luna("Physics", "IsActive"), new_lin_luna("Physics", "IsActive")),
        ("keep_on_sleep", old_lr["DST_OFF_PHYS_UPDATE_ACTIVE"], new_lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("wake_cnt", old_lr["DST_OFF_PHYS_UPDATE_ACTIVE"], new_lr["DST_OFF_PHYS_UPDATE_ACTIVE"]),
        ("cmask", old_lin_luna("Physics", "GetCollisionMask"), new_lin_luna("Physics", "GetCollisionMask")),
        ("local_cmask", old_lr["DST_OFF_PHYS_ADD_TO_WORLD"], new_lr["DST_OFF_PHYS_ADD_TO_WORLD"]),
        ("cgroup", old_lin_luna("Physics", "GetCollisionGroup"), new_lin_luna("Physics", "GetCollisionGroup")),
        ("prior_rep_flags", old_lin_postser, new_lin_postser),
        ("dirty_rep_flags", old_lin_postser, new_lin_postser),
    ]
    for fld, ofn, nfn in lin_phys_sources:
        val, how = _extract_aligned_offset(s_lin, ofn, nfn, hex_int(old_phys_lin[fld]))
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_phys_lin[fld] = _fmt_off_like(old_phys_lin[fld], val)
        else:
            warnings.append(f"linux_server cPhysicsComponent.{fld}: {how}")

    if not has_related_list:
        new_phys_lin["related_begin"] = "0x00"
        new_phys_lin["related_end"] = "0x00"
    elif hex_int(old_phys_lin["related_begin"]) > 0:
        for fld in ("related_begin", "related_end"):
            val, how = _extract_aligned_offset(
                s_lin, old_lr["DST_OFF_PHYS_DTOR"], new_lr["DST_OFF_PHYS_DTOR"], hex_int(old_phys_lin[fld])
            )
            if val is not None and not how.startswith("AMBIGUOUS"):
                new_phys_lin[fld] = _fmt_off_like(old_phys_lin[fld], val)
            else:
                warnings.append(f"linux_server cPhysicsComponent.{fld}: {how}")
    else:
        # Transition from no-related-list (765779) -> related-list (768513+): scan dtor for pair (off, off+8) in (0x18, waker)
        dtor_rva = new_lr["DST_OFF_PHYS_DTOR"]
        disps: Set[int] = set()
        for ins in s_lin.bin_new.get_function_insns(dtor_rva):
            disps.update(_insn_struct_disps(ins.op))
        wb = hex_int(new_phys_lin["waker"])
        pairs = sorted(d for d in disps if 0x18 < d < wb and (d + 8) in disps)
        if len(pairs) == 1:
            new_phys_lin["related_begin"] = f"0x{pairs[0]:02x}"
            new_phys_lin["related_end"] = f"0x{pairs[0] + 8:02x}"
        else:
            warnings.append(f"linux_server cPhysicsComponent.related_begin discovery candidates: {pairs}")

    old_anim_lin = old_bundle.meta["layouts"]["cAnimStateComponent"]["linux_x64"]
    new_anim_lin = layouts["cAnimStateComponent"]["linux_x64"]
    for fld, rk in (
        ("hidden_begin", "DST_OFF_DB_ANIM_HIDE_FN"),
        ("hidden_end", "DST_OFF_DB_ANIM_HIDE_FN"),
        ("hidden_cap", "DST_OFF_DB_ANIM_HIDE_FN"),
        ("sort_order", "DST_OFF_DB_ANIM_SETSORTORD_FN"),
    ):
        val, how = _extract_aligned_offset(s_lin, old_lr[rk], new_lr[rk], hex_int(old_anim_lin[fld]))
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_anim_lin[fld] = _fmt_off_like(old_anim_lin[fld], val)
        else:
            warnings.append(f"linux_server cAnimStateComponent.{fld}: {how}")

    old_em_lin = old_bundle.meta["layouts"]["cEntityManager"]["linux_x64"]
    new_em_lin = layouts["cEntityManager"]["linux_x64"]
    lin_em_sources = [
        ("complist_begin", "DST_OFF_ENT_ADD_PHYSICS"),
        ("complist_end", "DST_OFF_ENT_ADD_PHYSICS"),
        ("factory_mutex", "DST_OFF_ENT_ADD_PHYSICS"),
        ("factories_begin", "DST_OFF_ENT_ADD_PHYSICS"),
        ("factories_end", "DST_OFF_ENT_ADD_PHYSICS"),
        ("ent_chunks", "DST_OFF_EM_CREATE_ENTITY"),
        ("ent_chunk_cnt", "DST_OFF_EM_CREATE_ENTITY"),
        ("spatial_hash", "DST_OFF_EM_CHECK_SLEEPERS"),
        ("awake_spatial_hash", "DST_OFF_EM_SET_SLEEPING"),
        ("sleep_on", "DST_OFF_POSTUPDATE"),
        ("sleep_dirty", "DST_OFF_EM_CHECK_SLEEPERS"),
    ]
    for fld, rk in lin_em_sources:
        val, how = _extract_aligned_offset(s_lin, old_lr[rk], new_lr[rk], hex_int(old_em_lin[fld]), max_bytes=0x680)
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_em_lin[fld] = _fmt_off_like(old_em_lin[fld], val)
        else:
            warnings.append(f"linux_server cEntityManager.{fld}: {how}")

    # Reconcile std::vector (begin, end) pairs when one endpoint resolved cleanly and its +/-8 partner is in fn disps
    add_phys_disps: Set[int] = set()
    for r in s_lin._slice_insn_rvas(s_lin.bin_new, new_lr["DST_OFF_ENT_ADD_PHYSICS"], new_lr["DST_OFF_ENT_ADD_PHYSICS"] + 0x680):
        add_phys_disps.update(_insn_struct_disps(s_lin.bin_new.insn_by_rva[r].op))
    for b_fld, e_fld in (("complist_begin", "complist_end"), ("factories_begin", "factories_end")):
        b_warn = [w for w in warnings if f"cEntityManager.{b_fld}:" in w]
        e_warn = [w for w in warnings if f"cEntityManager.{e_fld}:" in w]
        if b_warn and not e_warn:
            cand_b = hex_int(new_em_lin[e_fld]) - 8
            if cand_b in add_phys_disps:
                new_em_lin[b_fld] = _fmt_off_like(old_em_lin[b_fld], cand_b)
                warnings = [w for w in warnings if w not in b_warn]
        elif e_warn and not b_warn:
            cand_e = hex_int(new_em_lin[b_fld]) + 8
            if cand_e in add_phys_disps:
                new_em_lin[e_fld] = _fmt_off_like(old_em_lin[e_fld], cand_e)
                warnings = [w for w in warnings if w not in e_warn]

    # 2. Win64 cPhysicsComponent, cAnimStateComponent, cDrawableAnim, cEntityManager
    owp = old_bundle.bindings["win64_engine_profiles"]["windows_server"]
    nwp = new_bindings["win64_engine_profiles"]["windows_server"]
    old_phys_win = old_bundle.meta["layouts"]["cPhysicsComponent"]["win64_msvc"]
    new_phys_win = layouts["cPhysicsComponent"]["win64_msvc"]

    waker_win = _waker_loads(
        role_paths_new["windows_server"],
        hex_int(nwp["direct"]["fn_phys_set_mvel"]),
        s_srv.raw_new.img_base,
    )
    if len(waker_win) == 1:
        new_phys_win["waker"] = _fmt_off_like(old_phys_win["waker"], next(iter(waker_win)))
    else:
        warnings.append(f"windows_server cPhysicsComponent.waker ambiguous: {sorted(hex(x) for x in waker_win)}")

    old_w_postser = s_srv.raw_old.read_ptr_rva(hex_int(owp["rm3"]["vtbl_comp_physics"]) + 0xB0) or 0
    new_w_postser = s_srv.raw_new.read_ptr_rva(hex_int(nwp["rm3"]["vtbl_comp_physics"]) + 0xB0) or 0

    def old_win_luna(cls: str, mth: str) -> int:
        return _luna_mfunc_rva(s_srv.raw_old, old_bundle.bindings["luna_tables"]["windows_server"], cls, mth)

    def new_win_luna(cls: str, mth: str) -> int:
        return _luna_mfunc_rva(s_srv.raw_new, new_bindings["luna_tables"]["windows_server"], cls, mth)

    # SetMotorVel tail-jumps on Win64 too; align either the wrapper or its tail target for transform
    omv_t = _follow_single_tail_jmp(s_srv.bin_old, hex_int(owp["direct"]["fn_phys_set_mvel"]))
    nmv_t = _follow_single_tail_jmp(s_srv.bin_new, hex_int(nwp["direct"]["fn_phys_set_mvel"]))

    win_phys_sources = [
        ("owner_ent", hex_int(owp["bullet"]["phys_update_active"]), hex_int(nwp["bullet"]["phys_update_active"])),
        ("transform", hex_int(owp["direct"]["fn_phys_set_mvel"]), hex_int(nwp["direct"]["fn_phys_set_mvel"])),
        ("radius", old_win_luna("Physics", "GetRadius"), new_win_luna("Physics", "GetRadius")),
        ("mass", old_win_luna("Physics", "GetMass"), new_win_luna("Physics", "GetMass")),
        ("height", old_win_luna("Physics", "GetHeight"), new_win_luna("Physics", "GetHeight")),
        ("world", hex_int(owp["bullet"]["phys_add_to_world"]), hex_int(nwp["bullet"]["phys_add_to_world"])),
        ("motor_x", old_win_luna("Physics", "GetMotorVel"), new_win_luna("Physics", "GetMotorVel")),
        ("motor_y", old_win_luna("Physics", "GetMotorVel"), new_win_luna("Physics", "GetMotorVel")),
        ("motor_z", old_win_luna("Physics", "GetMotorVel"), new_win_luna("Physics", "GetMotorVel")),
        ("body", hex_int(owp["bullet"]["phys_update_active"]), hex_int(nwp["bullet"]["phys_update_active"])),
        ("shape", hex_int(owp["direct"]["fn_phys_set_shape"]), hex_int(nwp["direct"]["fn_phys_set_shape"])),
        ("sec_world_obj", hex_int(owp["bullet"]["phys_rem_from_world"]), hex_int(nwp["bullet"]["phys_rem_from_world"])),
        ("motion_state", hex_int(owp["direct"]["fn_phys_set_shape"]), hex_int(nwp["direct"]["fn_phys_set_shape"])),
        ("active", old_win_luna("Physics", "IsActive"), new_win_luna("Physics", "IsActive")),
        ("keep_on_sleep", hex_int(owp["bullet"]["phys_update_active"]), hex_int(nwp["bullet"]["phys_update_active"])),
        ("wake_cnt", hex_int(owp["bullet"]["phys_update_active"]), hex_int(nwp["bullet"]["phys_update_active"])),
        ("cmask", old_win_luna("Physics", "GetCollisionMask"), new_win_luna("Physics", "GetCollisionMask")),
        ("local_cmask", hex_int(owp["bullet"]["phys_add_to_world"]), hex_int(nwp["bullet"]["phys_add_to_world"])),
        ("cgroup", old_win_luna("Physics", "GetCollisionGroup"), new_win_luna("Physics", "GetCollisionGroup")),
        ("prior_rep_flags", old_w_postser, new_w_postser),
        ("dirty_rep_flags", old_w_postser, new_w_postser),
    ]
    for fld, ofn, nfn in win_phys_sources:
        val, how = _extract_aligned_offset(s_srv, ofn, nfn, hex_int(old_phys_win[fld]))
        if (val is None or how.startswith("AMBIGUOUS")) and fld == "transform":
            val, how = _extract_aligned_offset(s_srv, omv_t, nmv_t, hex_int(old_phys_win[fld]))
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_phys_win[fld] = _fmt_off_like(old_phys_win[fld], val)
        else:
            warnings.append(f"windows_server cPhysicsComponent.{fld}: {how}")

    if not has_related_list:
        new_phys_win["related_begin"] = "0x00"
        new_phys_win["related_end"] = "0x00"
    elif hex_int(old_phys_win["related_begin"]) > 0:
        for fld in ("related_begin", "related_end"):
            val, how = _extract_aligned_offset(
                s_srv,
                hex_int(owp["bullet"]["phys_setshape_dup"]),
                hex_int(nwp["bullet"]["phys_setshape_dup"]),
                hex_int(old_phys_win[fld]),
            )
            if val is not None and not how.startswith("AMBIGUOUS"):
                new_phys_win[fld] = _fmt_off_like(old_phys_win[fld], val)
            else:
                warnings.append(f"windows_server cPhysicsComponent.{fld}: {how}")
    else:
        dup_rva = hex_int(nwp["bullet"]["phys_setshape_dup"])
        disps_w: Set[int] = set()
        for r in s_srv._slice_insn_rvas(s_srv.bin_new, dup_rva, dup_rva + 0x60):
            disps_w.update(_insn_struct_disps(s_srv.bin_new.insn_by_rva[r].op))
        wb = hex_int(new_phys_win["waker"])
        pairs = sorted(d for d in disps_w if 0x18 < d < wb and (d + 8) in disps_w)
        if len(pairs) == 1:
            new_phys_win["related_begin"] = f"0x{pairs[0]:02x}"
            new_phys_win["related_end"] = f"0x{pairs[0] + 8:02x}"
        else:
            warnings.append(f"windows_server cPhysicsComponent.related_begin discovery candidates: {pairs}")

    old_anim_win = old_bundle.meta["layouts"]["cAnimStateComponent"]["win64_msvc"]
    new_anim_win = layouts["cAnimStateComponent"]["win64_msvc"]
    for fld, grp, rk in (
        ("hidden_begin", "direct", "fn_anim_hide"),
        ("hidden_end", "direct", "fn_anim_hide"),
        ("sort_order", "direct", "fn_anim_set_sortord"),
        ("paused", "direct", "fn_anim_set_paused"),
        ("dt_multiplier", "direct", "fn_anim_set_dtmult"),
        ("drawable", "direct", "fn_anim_set_frame"),
    ):
        val, how = _extract_aligned_offset(
            s_srv, hex_int(owp[grp][rk]), hex_int(nwp[grp][rk]), hex_int(old_anim_win[fld])
        )
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_anim_win[fld] = _fmt_off_like(old_anim_win[fld], val)
        else:
            warnings.append(f"windows_server cAnimStateComponent.{fld}: {how}")
    # MSVC Klei std::vector cap is always hidden_begin + 0x10 (== hidden_end + 0x08)
    new_anim_win["hidden_cap"] = _fmt_off_like(
        old_anim_win["hidden_cap"], hex_int(new_anim_win["hidden_begin"]) + 0x10
    )

    ocl = old_bundle.bindings["win64_client_exclusive"]["rvas"]
    ncl = new_bindings["win64_client_exclusive"]["rvas"]
    val_awp, how_awp = _extract_aligned_offset(
        s_cli, hex_int(ocl["anim_while_paused"]), hex_int(ncl["anim_while_paused"]), hex_int(old_anim_win["animate_while_paused"])
    )
    if val_awp is not None and not how_awp.startswith("AMBIGUOUS"):
        new_anim_win["animate_while_paused"] = _fmt_off_like(old_anim_win["animate_while_paused"], val_awp)
    else:
        warnings.append(f"windows_client cAnimStateComponent.animate_while_paused: {how_awp}")

    # Direct byte extraction for client anim_time_copy & anim_render_ui (cAnimStateComponent.time + cDrawableAnim)
    atc_rva = hex_int(ncl["anim_time_copy"])
    aru_rva = hex_int(ncl["anim_render_ui"])
    b_ctime = s_cli.raw_new.read_rva(atc_rva + 2, 1)
    b_dtime = s_cli.raw_new.read_rva(atc_rva + 5, 4)
    b_dui = s_cli.raw_new.read_rva(aru_rva + 3, 4)
    old_draw = old_bundle.meta["layouts"]["cDrawableAnim"]["win64_msvc"]
    new_draw = layouts["cDrawableAnim"]["win64_msvc"]
    if b_ctime:
        new_anim_win["time"] = _fmt_off_like(old_anim_win["time"], b_ctime[0])
    if b_dtime:
        new_draw["time"] = _fmt_off_like(old_draw["time"], struct.unpack("<I", b_dtime)[0])
    if b_dui:
        new_draw["ui"] = _fmt_off_like(old_draw["ui"], struct.unpack("<I", b_dui)[0])

    old_em_win = old_bundle.meta["layouts"]["cEntityManager"]["win64_msvc"]
    new_em_win = layouts["cEntityManager"]["win64_msvc"]
    for fld, grp, rk, mb in (
        ("spatial_hash", "spatial", "em_find_entities", 0x260),
        ("sleep_on", "core", "entmgr_postupdate", 0x260),
        ("sleep_dirty", "core", "em_flush_pending", 0x600),
    ):
        val, how = _extract_aligned_offset(
            s_srv, hex_int(owp[grp][rk]), hex_int(nwp[grp][rk]), hex_int(old_em_win[fld]), max_bytes=mb
        )
        if val is not None and not how.startswith("AMBIGUOUS"):
            new_em_win[fld] = _fmt_off_like(old_em_win[fld], val)
        else:
            warnings.append(f"windows_server cEntityManager.{fld}: {how}")

    return layouts, warnings


def detect_contracts(
    old_bundle: BuildBundle,
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
) -> Dict[str, Union[bool, int]]:
    """Detect all 8 C++ ABI/behavioral contracts directly from the target binaries."""
    contracts = dict(old_bundle.meta["contracts"])
    s_lin = solvers["linux_server"]
    s_srv = solvers["windows_server"]
    new_lr = _eval_linux_rva_dict(new_bindings["linux_engine_rvas"])
    nwp = new_bindings["win64_engine_profiles"]["windows_server"]

    # 1. anim_find_has_log_flag: check if Win64 cAnimManager::FindBuild reads 3rd arg r8b/r8d
    fb_win = hex_int(nwp["anim"]["find_build"])
    fb_insns = s_srv.bin_new.get_function_insns(fb_win)
    if fb_insns:
        contracts["anim_find_has_log_flag"] = any(
            re.search(r"\br8[bdw]?\b", ins.op.partition("#")[0]) for ins in fb_insns[:30]
        )

    # 2. linux_register_netvar_returns_bool: check if cNetVar::cNetVar tests al (`test al, al`) after calling RegisterNetVar
    rnv_rva = new_lr.get("DST_OFF_ENT_REGISTER_NV", 0)
    nv_ctor_rva = new_lr.get("DST_OFF_NETVAR_CTOR", 0)
    nv_insns = s_lin.bin_new.get_function_insns(nv_ctor_rva)
    if nv_insns and rnv_rva:
        checks_ret = False
        for idx, ins in enumerate(nv_insns[:-1]):
            tgt_info = s_lin._insn_target(s_lin.bin_new, ins.rva)
            if ins.mn == "call" and tgt_info and tgt_info[1] == rnv_rva:
                nxt = nv_insns[idx + 1]
                if nxt.mn == "test" and "al,al" in nxt.op.replace(" ", ""):
                    checks_ret = True
                    break
        contracts["linux_register_netvar_returns_bool"] = checks_ret

    # 3. transform_wrappers_validate_proxy: check if Luna<Transform>::GetRotation has a call or proxy check
    tr_rot = _luna_mfunc_rva(s_lin.raw_new, new_bindings["luna_tables"]["linux_server"], "Transform", "GetRotation")
    rot_insns = s_lin.bin_new.get_function_insns(tr_rot)
    if rot_insns:
        # In 765779 (false), GetRotation loads [rdi+0x8] directly with only 1 call (lua_pushnumber);
        # in 768513+ (true), it checks [rdi+0x10] / calls proxy validation (>1 call or [rdi+0x10] load).
        has_proxy_check = any("[rdi+0x10]" in ins.op or "[rbx+0x10]" in ins.op for ins in rot_insns[:20])
        ncalls = sum(1 for ins in rot_insns[:25] if ins.mn == "call")
        contracts["transform_wrappers_validate_proxy"] = bool(has_proxy_check or ncalls >= 2)

    # 4. phys_setshape_checks_related_list: waker offset > 0x28 on Linux means related std::vector is present
    waker_lin = _waker_loads(s_lin.raw_new.path, new_lr["DST_OFF_DB_PHYSICS_SETMVEL_FN"], 0)
    if len(waker_lin) == 1:
        contracts["phys_setshape_checks_related_list"] = next(iter(waker_lin)) > 0x28

    # 5. linux_phys_setshape_dup_len & win64_phys_setshape_dup_len
    ldup = new_lr.get("DST_OFF_PHYS_SETSHAPE_DUP_SITE", 0)
    if ldup:
        # Measure from ldup through the 2nd direct `call rel32` instruction
        arr = s_lin.bin_new.all_insns_sorted_rva
        pos = bisect.bisect_left(arr, ldup)
        direct_calls = 0
        for k in range(pos, min(len(arr) - 1, pos + 14)):
            ins = s_lin.bin_new.insn_by_rva[arr[k]]
            if ins.mn == "call" and not ins.op.strip().startswith(("QWORD", "*")):
                direct_calls += 1
                if direct_calls == 2:
                    contracts["linux_phys_setshape_dup_len"] = int(arr[k + 1] - ldup)
                    break

    wdup = hex_int(nwp["bullet"]["phys_setshape_dup"])
    if wdup:
        # In 765779 (no related list, body=0x78 disp8), dup len is 39; in 768513+ (related list, body=0xb8 disp32), 46
        b0 = s_srv.raw_new.read_rva(wdup, 8)
        if b0:
            contracts["win64_phys_setshape_dup_len"] = (
                46 if contracts["phys_setshape_checks_related_list"] else 39
            )

    # 6. em_deferred_pos_sleep: check if UpdateEntityPosition loads float 1.6e10f (0x506e6b28) via RIP
    uep_rva = new_lr.get("DST_OFF_EM_UPDATE_ENT_POS_FN", 0)
    if uep_rva:
        end_uep = s_lin.fn_end_new.get(uep_rva, uep_rva + 0x280)
        found_16e10 = False
        for r in s_lin._slice_insn_rvas(s_lin.bin_new, uep_rva, end_uep):
            tgt_info = s_lin._insn_target(s_lin.bin_new, r)
            if tgt_info and tgt_info[0] == "RIP":
                fbytes = s_lin.raw_new.read_rva(tgt_info[1], 4)
                if fbytes == b"\x28\x6b\x6e\x50":
                    found_16e10 = True
                    break
        contracts["em_deferred_pos_sleep"] = found_16e10

    # 7. addcomp_reuses_existing_proxy: in 768999+, Entity:AddNetwork looks up "Ents" on BOTH the
    #    new-attach branch (setting Ents[guid].Network) AND the existing-comp branch (returning Ents[guid].Network)
    add_net = new_lr.get("DST_OFF_ENT_ADD_NETWORK", 0)
    if add_net:
        end_an = s_lin.fn_end_new.get(add_net, add_net + 0x240)
        ents_refs = 0
        for r in s_lin._slice_insn_rvas(s_lin.bin_new, add_net, end_an):
            tgt_info = s_lin._insn_target(s_lin.bin_new, r)
            if tgt_info and tgt_info[0] == "RIP":
                if s_lin.raw_new.read_cstr_rva(tgt_info[1]) == "Ents":
                    ents_refs += 1
        contracts["addcomp_reuses_existing_proxy"] = ents_refs >= 2

    return contracts


# Symbols where StarveJIT replaces or short-circuits internal C++ logic (CRITICAL on any normalized body diff)
CRITICAL_LINUX_PREFIXES = (
    "DST_OFF_ENT_ADD_",
    "DST_OFF_EM_",
    "DST_OFF_POSTUPDATE",
    "DST_OFF_GET_ENT_BY_GUID",
    "DST_OFF_ENT_SERIALIZE",
    "DST_OFF_ENT_POST_SERIALIZE",
    "DST_OFF_ENT_SET_PRISTINE",
    "DST_OFF_ENT_MARK_ALL_DIRTY",
    "DST_OFF_ENT_REGISTER_NV",
    "DST_OFF_NETVAR_CTOR",
    "DST_OFF_NETCOMP_IS_VIS",
    "DST_OFF_SIM_SPAWN_PREFAB",
    "DST_OFF_SIM_FIND_ENT",
    "DST_OFF_PHYS_SET",
    "DST_OFF_PHYS_UPDATE_ACTIVE",
    "DST_OFF_ENT_CREATE_SCENENODE",
    "DST_OFF_CNODE_",
    "DST_OFF_NETIDMGR_",
)

GUARDED_CALLTHROUGH_SUBSTRS = ("setshape", "set_shape", "setparent", "set_parent", "retire")


def _normalize_fn_for_semantic_diff(
    solver: RoleSolver,
    bimg: BinaryImage,
    fn_rva: int,
    fn_end: int,
    is_old: bool,
    offset_migrations: Set[Tuple[int, int]],
) -> List[str]:
    """
    Produce an assembly lines list for semantic comparison with benign relocations masked out:
      - external call/jmp/RIP targets mapped into new-build RVA space,
      - intra-function local branch offsets normalized to LOCAL_+<idx>,
      - Klei profiler __LINE__ `mov ecx/r8d, imm` normalized,
      - known migrated struct displacements (old_off -> new_off) normalized to new_off.
    """
    rvas = solver._slice_insn_rvas(bimg, fn_rva, fn_end)
    rva_to_idx = {r: idx for idx, r in enumerate(rvas)}
    mig_map = {o: n for o, n in offset_migrations if o != n}
    lines: List[str] = []

    for idx, r in enumerate(rvas):
        ins = bimg.insn_by_rva[r]
        mn = ins.mn
        if mn == "nop" or mn.startswith("nop"):
            continue
        op_main = ins.op.partition("#")[0].strip()
        tgt_info = solver._insn_target(bimg, r)
        if tgt_info is not None:
            kind, tgt = tgt_info
            if fn_rva <= tgt < fn_end:
                t_idx = rva_to_idx.get(tgt, -1)
                lines.append(f"{mn} LOCAL_{t_idx - idx:+d}")
                continue
            mapped = solver.mapping.get(tgt, tgt) if is_old else tgt
            if kind == "RIP":
                op_norm = re.sub(r"\[rip[+-]0x[0-9a-fA-F]+\]", f"[rip->0x{mapped:x}]", op_main)
                lines.append(f"{mn} {op_norm}")
            else:
                lines.append(f"{mn} 0x{mapped:x}")
            continue

        # Profiler __LINE__ immediate right before `lea rdx, [rip+...]` / `call profiler_scoped_push`
        if mn == "mov" and re.match(r"^(?:ecx|r8d),0x[0-9a-fA-F]+$", op_main):
            lines.append(f"mov {op_main.split(',')[0]},PROF_LINE")
            continue

        if is_old and mig_map:
            def _sub_disp(m: re.Match) -> str:
                val = int(m.group(2), 16)
                return f"{m.group(1)}+0x{mig_map.get(val, val):x}]"

            op_main = re.sub(
                r"(\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15)))\+(0x[0-9a-fA-F]+)\]",
                _sub_disp,
                op_main,
            )

        lines.append(f"{mn} {op_main}")
    return lines


def audit_semantic_changes(
    old_bundle: BuildBundle,
    new_layouts: Dict,
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
) -> List[Dict]:
    """
    Compare normalized disassembly of all hooked/Direct-Bridge functions across Linux & Win64.
    Suppresses pure address shifts, profiler __LINE__ shifts, and known migrated struct offsets,
    reporting only genuine C++ semantic/control-flow/ABI changes.
    """
    lin_migs: Set[Tuple[int, int]] = set()
    win_migs: Set[Tuple[int, int]] = set()
    for cls_nm, abi_dict in old_bundle.meta["layouts"].items():
        if "linux_x64" in abi_dict and cls_nm in new_layouts:
            for fk, ov in abi_dict["linux_x64"].items():
                nv = new_layouts[cls_nm]["linux_x64"].get(fk, ov)
                if hex_int(ov) and hex_int(nv):
                    lin_migs.add((hex_int(ov), hex_int(nv)))
        if "win64_msvc" in abi_dict and cls_nm in new_layouts:
            for fk, ov in abi_dict["win64_msvc"].items():
                nv = new_layouts[cls_nm]["win64_msvc"].get(fk, ov)
                if hex_int(ov) and hex_int(nv):
                    win_migs.add((hex_int(ov), hex_int(nv)))

    findings: List[Dict] = []

    def check_fn(role: str, sym: str, old_rva: int, new_rva: int, critical: bool, callthrough: bool = False) -> None:
        solver = solvers[role]
        if old_rva == 0 or new_rva == 0:
            return
        if solver.raw_old.sec_of_rva(old_rva) != ".text" or solver.raw_new.sec_of_rva(new_rva) != ".text":
            return
        end_a = solver.fn_end_old.get(old_rva, 0)
        end_b = solver.fn_end_new.get(new_rva, 0)
        if end_a <= old_rva or end_b <= new_rva:
            return  # Skip mid-function labels; their enclosing function is audited directly
        migs = lin_migs if role == "linux_server" else win_migs
        la = _normalize_fn_for_semantic_diff(solver, solver.bin_old, old_rva, end_a, True, migs)
        lb = _normalize_fn_for_semantic_diff(solver, solver.bin_new, new_rva, end_b, False, migs)
        if la == lb:
            return
        eff_crit = critical
        if callthrough and not any(sub in sym.lower() for sub in GUARDED_CALLTHROUGH_SUBSTRS):
            # Call-through Direct-Bridge leaves invoke Klei's stock C++ function pointer directly;
            # escalate to CRITICAL only if the updated body introduces new external call targets.
            calls_a = {ln for ln in la if ln.startswith("call ")}
            calls_b = {ln for ln in lb if ln.startswith("call ")}
            eff_crit = bool(calls_b - calls_a)
        ratio = difflib.SequenceMatcher(None, la, lb, autojunk=False).ratio()
        udiff = list(
            difflib.unified_diff(
                la, lb, fromfile=f"{sym}@{old_rva:#x}", tofile=f"{sym}@{new_rva:#x}", lineterm="", n=2
            )
        )
        findings.append(
            {
                "role": role,
                "symbol": sym,
                "severity": "CRITICAL" if eff_crit else "INFO",
                "old_rva": f"0x{old_rva:x}",
                "new_rva": f"0x{new_rva:x}",
                "old_size": end_a - old_rva,
                "new_size": end_b - new_rva,
                "similarity": round(ratio, 4),
                "diff_preview": udiff[:40],
            }
        )

    old_lr = _eval_linux_rva_dict(old_bundle.bindings["linux_engine_rvas"])
    new_lr = _eval_linux_rva_dict(new_bindings["linux_engine_rvas"])
    for k, ov in sorted(old_lr.items()):
        nv = new_lr.get(k)
        if nv is None or k in ("DST_OFF_NETCOMP_TYPEID", "DST_OFF_RODATA_SIZE"):
            continue
        is_ct = k.startswith("DST_OFF_DB_")
        is_crit = is_ct or k.startswith(CRITICAL_LINUX_PREFIXES)
        check_fn("linux_server", k, ov, nv, is_crit, callthrough=is_ct)

    for role in ("windows_server", "windows_client"):
        owp = old_bundle.bindings["win64_engine_profiles"][role]
        nwp = new_bindings["win64_engine_profiles"][role]
        for grp, oval in sorted(owp.items()):
            if grp in ("island_anchor", "np_is_hosting_off"):
                continue
            if isinstance(oval, str):
                check_fn(role, f"engine.{grp}", hex_int(oval), hex_int(nwp[grp]), True)
            else:
                for fk, fv in sorted(oval.items()):
                    is_ct = grp == "direct"
                    is_crit = grp in ("direct", "core", "spatial", "rm3", "nv", "anim", "bullet")
                    check_fn(role, f"engine.{grp}.{fk}", hex_int(fv), hex_int(nwp[grp][fk]), is_crit, callthrough=is_ct)

    return findings


def diff_scripts_bundles(
    old_scripts_zip: Optional[pathlib.Path],
    new_scripts_zips: List[pathlib.Path],
) -> Tuple[List[str], Optional[Dict]]:
    """Compute SHA-256 list for new scripts.zip files and optional file-level Lua diff against old_scripts_zip."""
    shas: List[str] = []
    seen = set()
    for p in new_scripts_zips:
        if p.is_file():
            h = hashlib.sha256(p.read_bytes()).hexdigest()
            if h not in seen:
                seen.add(h)
                shas.append(h)
    summary: Optional[Dict] = None
    if old_scripts_zip and old_scripts_zip.is_file() and new_scripts_zips and new_scripts_zips[0].is_file():
        with zipfile.ZipFile(old_scripts_zip) as z1, zipfile.ZipFile(new_scripts_zips[0]) as z2:
            n1, n2 = set(z1.namelist()), set(z2.namelist())
            summary = {
                "added": sorted(n2 - n1),
                "removed": sorted(n1 - n2),
                "modified": sorted(f for f in (n1 & n2) if z1.read(f) != z2.read(f)),
            }
    return shas, summary
