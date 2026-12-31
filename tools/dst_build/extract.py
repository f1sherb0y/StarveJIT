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
from .layouts import eval_linux_rva_dict, extract_all_struct_layouts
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
    return eval_linux_rva_dict(pairs)


def _luna_mfunc_rva(
    img: Union[ELF64Image, PE64Image],
    luna_role_tables: Dict,
    cls_name: str,
    method_name: str,
) -> int:
    reg_rva = hex_int(luna_role_tables[cls_name]["reg_table_rva"])
    ents, _ = img.parse_luna_reg_table(reg_rva)
    return next(e["mfunc_rva"] for e in (ents or []) if e["name"] == method_name)


def extract_simlua_profiler_line(
    raw_img: Union[ELF64Image, PE64Image],
    bimg: BinaryImage,
    luna_role_tables: Dict,
    prof_push_rva: int,
    simlua_file_rva: int,
    is_pe: bool,
) -> Optional[int]:
    """
    Generically extract the `simluaproxy.cpp` `__LINE__` immediate passed to
    `dst_profiler_push(profiler, name, "simluaproxy.cpp", __LINE__)` inside
    `Luna<Sim>::ProfilerPush` (`ecx` on SysV, `r9d` on Win64).
    """
    if not prof_push_rva or not simlua_file_rva or "Sim" not in luna_role_tables:
        return None
    try:
        fn_rva = _luna_mfunc_rva(raw_img, luna_role_tables, "Sim", "ProfilerPush")
    except StopIteration:
        return None
    insns = bimg.get_function_insns(fn_rva)
    if not insns:
        return None
    line_reg = "r9d" if is_pe else "ecx"
    file_reg = "r8" if is_pe else "rdx"
    has_file_ref = False
    has_push_call = False
    line_imms: List[int] = []
    for ins in insns:
        op_main, _, comment = ins.op.partition("#")
        op_main = op_main.strip()
        if ins.mn == "lea" and op_main.startswith(f"{file_reg},") and "[rip" in op_main:
            mc = RE_RIP_COMMENT.match(comment)
            if mc and (int(mc.group(1), 16) - bimg.img_base) == simlua_file_rva:
                has_file_ref = True
        elif ins.mn == "mov" and op_main.startswith(f"{line_reg},"):
            rhs = op_main.split(",", 1)[1].strip()
            if re.fullmatch(r"0x[0-9a-fA-F]+|\d+", rhs):
                line_imms.append(int(rhs, 0))
        elif ins.mn == "call":
            mt = RE_HEX_TARGET.match(op_main)
            if mt and (int(mt.group(1), 16) - bimg.img_base) == prof_push_rva:
                has_push_call = True
    if has_file_ref and has_push_call and len(line_imms) == 1 and line_imms[0] > 0:
        return line_imms[0]
    return None


def extract_struct_layouts(
    old_bundle: BuildBundle,
    role_paths_new: Dict[str, pathlib.Path],
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
    has_related_list: bool,
) -> Tuple[Dict, List[str]]:
    """
    Automatically extract all 19 C++ struct layouts across Linux x86-64 and Win64 MSVC
    directly from the new binaries' disassembled methods and anchor sites.
    """
    return extract_all_struct_layouts(
        old_bundle, role_paths_new, solvers, new_bindings, has_related_list, _waker_loads
    )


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
        arr_w = s_srv.bin_new.all_insns_sorted_rva
        pos_w = bisect.bisect_left(arr_w, wdup)
        direct_calls_w = 0
        for k in range(pos_w, min(len(arr_w) - 1, pos_w + 16)):
            ins_w = s_srv.bin_new.insn_by_rva[arr_w[k]]
            if ins_w.mn == "call" and not ins_w.op.strip().startswith(("QWORD", "*")):
                direct_calls_w += 1
                if direct_calls_w == 2:
                    contracts["win64_phys_setshape_dup_len"] = int(arr_w[k + 1] - wdup)
                    break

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

    # 8. simlua_profiler_line: extract __LINE__ immediate from Luna<Sim>::ProfilerPush across all 3 roles
    prof_lines: Dict[str, Optional[int]] = {}
    for role in ("linux_server", "windows_server", "windows_client"):
        sr = solvers[role]
        if role == "linux_server":
            hlp = new_bindings["linux_inject_helpers"]
        else:
            hlp = new_bindings["win64_inject_helpers"][role]
        prof_lines[role] = extract_simlua_profiler_line(
            sr.raw_new,
            sr.bin_new,
            new_bindings["luna_tables"][role],
            hex_int(hlp["dst_profiler_push"]),
            hex_int(hlp["simlua_file"]),
            sr.is_pe,
        )
    if any(v is None for v in prof_lines.values()) or len(set(prof_lines.values())) != 1:
        raise ValueError(f"Fail-closed: could not extract unanimous simluaproxy.cpp profiler line across roles: {prof_lines}")
    contracts["simlua_profiler_line"] = int(next(iter(prof_lines.values())))  # type: ignore[arg-type]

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
