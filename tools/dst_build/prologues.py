"""Disassembler-verified per-build hook prologue & trampoline stolen-length generator/verifier."""

from __future__ import annotations

import dataclasses
import pathlib
import re
import subprocess
from typing import Dict, Iterable, List, Optional, Tuple, Union

from .pe_elf import ELF64Image, PE64Image
from .schema import BuildBundle, hex_int


@dataclasses.dataclass(frozen=True)
class LinuxPrologueSpec:
    name: str
    rva_macro: str
    length: Union[int, str]  # int or "contract:<key>"
    kind: str  # "fn_entry", "plt", "mid_fn", "callorig"
    min_stolen: int = 0


@dataclasses.dataclass(frozen=True)
class Win64PrologueSpec:
    name: str
    group: str
    field: str
    length: int
    kind: str  # "fn_entry", "mid_fn", "detour"
    min_stolen: int = 0


LINUX_PROLOGUE_SPECS: Tuple[LinuxPrologueSpec, ...] = (
    LinuxPrologueSpec("FMOD_GETSTATE_PLT", "DST_OFF_FMOD_EV_GETSTATE_PLT", 11, "plt"),
    LinuxPrologueSpec("FMOD_RELEASE_PLT", "DST_OFF_FMOD_EV_RELEASE_PLT", 11, "plt"),
    LinuxPrologueSpec("GET_ENT_BY_GUID", "DST_OFF_GET_ENT_BY_GUID", 12, "fn_entry"),
    LinuxPrologueSpec("NET_COMP_WALL_UPD", "DST_OFF_NET_COMP_WALL_UPDATE", 16, "fn_entry"),
    LinuxPrologueSpec("NV_CLEAR_DIRTY_Q", "DST_OFF_NV_CLEAR_DIRTY_QUEUE", 16, "fn_entry"),
    LinuxPrologueSpec("SIM_FIND_ENT_AFTER", "DST_OFF_SIM_FIND_ENT_AFTER", 12, "mid_fn"),
    LinuxPrologueSpec("PHYS_WORLD_UPD", "DST_OFF_PHYS_WORLD_UPDATE", 16, "callorig", min_stolen=5),
    LinuxPrologueSpec("EM_UPDATE", "DST_OFF_EM_UPDATE", 16, "callorig", min_stolen=5),
    LinuxPrologueSpec("EM_WALL_UPDATE", "DST_OFF_EM_WALL_UPDATE", 16, "callorig", min_stolen=5),
    LinuxPrologueSpec(
        "PHYS_SETSHAPE_DUP",
        "DST_OFF_PHYS_SETSHAPE_DUP_SITE",
        "contract:linux_phys_setshape_dup_len",
        "mid_fn",
    ),
    LinuxPrologueSpec("EM_UPD_ENT_POS", "DST_OFF_EM_UPDATE_ENT_POS_FN", 16, "callorig", min_stolen=5),
    LinuxPrologueSpec("ENT_WAKE_BRANCH", "DST_OFF_ENT_WAKE_BRANCH", 31, "mid_fn"),
    LinuxPrologueSpec("BT_MRES_CTOR", "DST_OFF_BT_MANIFOLD_RES_CTOR", 8, "fn_entry"),
    LinuxPrologueSpec("BT_SOLVER_CTOR", "DST_OFF_BT_SOLVER_CTOR", 8, "fn_entry"),
    LinuxPrologueSpec("BT_SOLVER_DTOR", "DST_OFF_BT_SOLVER_DTOR", 8, "fn_entry"),
    LinuxPrologueSpec("PHYS_SETCOLLIDES_MASK", "DST_OFF_PHYS_SETCOLLIDES_MASK_FN", 13, "fn_entry"),
    LinuxPrologueSpec("RBTREE_INS_REBAL_PLT", "DST_OFF_RBTREE_INS_REBAL", 16, "plt"),
    LinuxPrologueSpec("NETVAR_CTOR", "DST_OFF_NETVAR_CTOR", 16, "callorig", min_stolen=5),
    LinuxPrologueSpec("STR_M_REPLACE_PLT", "DST_OFF_STR_M_REPLACE", 16, "plt"),
    LinuxPrologueSpec("NETCOMP_IS_VIS_INNER", "DST_OFF_NETCOMP_IS_VIS_INNER", 16, "fn_entry"),
    LinuxPrologueSpec("RAKSTR_CTOR", "DST_OFF_RAKSTR_CTOR", 8, "fn_entry"),
    LinuxPrologueSpec("SETSHAPE_DBVT_SITE", "DST_OFF_SETSHAPE_DBVT_SITE", 20, "mid_fn"),
    LinuxPrologueSpec("SIM_SPAWN_PREFAB", "DST_OFF_SIM_SPAWN_PREFAB", 16, "fn_entry"),
    LinuxPrologueSpec("CNODE_DTOR", "DST_OFF_CNODE_DTOR", 15, "fn_entry"),
    LinuxPrologueSpec("NETIDMGR_CTOR", "DST_OFF_NETIDMGR_CTOR", 16, "fn_entry"),
    LinuxPrologueSpec("CNODE_CTOR", "DST_OFF_CNODE_CTOR", 16, "fn_entry"),
    LinuxPrologueSpec("ANIM_ONATTACH_FIND", "DST_OFF_ANIM_ONATTACH_FIND_SITE", 16, "mid_fn"),
)

WIN64_PROLOGUE_SPECS: Tuple[Win64PrologueSpec, ...] = (
    Win64PrologueSpec("DB_ENT_RETIRE", "direct", "fn_ent_retire", 8, "fn_entry"),
    Win64PrologueSpec("EM_UPD_ENT_POS", "spatial", "em_upd_ent_pos", 16, "detour", min_stolen=5),
)

_OBJDUMP_LINE_RE = re.compile(r"^\s*([0-9a-fA-F]+):\s+((?:[0-9a-fA-F]{2}\s)+)\s*(.*)$")


def disassemble_windows_batch(
    bin_path: pathlib.Path,
    img_base: int,
    windows: Iterable[Tuple[int, int]],
) -> Dict[int, List[Tuple[int, int, str]]]:
    """
    Disassemble requested `(start_rva, byte_len)` windows via objdump.
    Returns `{start_rva: [(insn_rva, insn_len, text), ...]}`.
    """
    result: Dict[int, List[Tuple[int, int, str]]] = {}
    for start_rva, length in windows:
        if start_rva in result:
            continue
        va0 = img_base + start_rva
        va1 = va0 + max(length, 24)
        out = subprocess.check_output(
            [
                "objdump",
                "-d",
                "-M",
                "intel",
                "--insn-width=16",
                f"--start-address=0x{va0:x}",
                f"--stop-address=0x{va1:x}",
                str(bin_path),
            ],
            text=True,
            timeout=30,
        )
        insns: List[Tuple[int, int, str]] = []
        for line in out.splitlines():
            m = _OBJDUMP_LINE_RE.match(line)
            if not m:
                continue
            irva = int(m.group(1), 16) - img_base
            raw_bytes = bytes.fromhex(m.group(2).replace(" ", ""))
            txt = re.sub(r"\s+", " ", m.group(3).split("#")[0].strip())
            if not txt and insns and irva == insns[-1][0] + insns[-1][1]:
                # Continuation line for an instruction wider than objdump's column width
                prev_rva, prev_len, prev_txt = insns[-1]
                insns[-1] = (prev_rva, prev_len + len(raw_bytes), prev_txt)
            elif txt:
                insns.append((irva, len(raw_bytes), txt))
        result[start_rva] = insns
    return result


_PC_REL_TARGET_RE = re.compile(r"^(?:0x)?[0-9a-f]+(?:\s|$|<)")


def is_insn_relocation_unsafe(insn_text: str) -> bool:
    """Return True if copying this x86-64 instruction verbatim to another VA breaks semantics."""
    low = insn_text.lower().strip()
    if "rip" in low:
        return True
    parts = low.split(" ", 1)
    mn = parts[0]
    op = parts[1].strip() if len(parts) > 1 else ""
    if mn in ("call", "callq", "jmp", "jmpq"):
        # Register/vtable-indirect jumps/calls (`jmp QWORD PTR [rax+0x30]`) are PC-independent
        return bool(_PC_REL_TARGET_RE.match(op))
    if mn in ("loop", "loope", "loopne", "jrcxz", "jecxz"):
        return True
    if mn.startswith("j"):
        return True
    return False


def verify_stolen_window(
    insns: List[Tuple[int, int, str]],
    stolen_start_rva: int,
    stolen_len: int,
    allow_rip_rel: bool = False,
) -> Optional[str]:
    """
    Verify that `[stolen_start_rva, stolen_start_rva + stolen_len)` starts and ends on
    exact x86-64 instruction boundaries and contains zero RIP-relative or branch instructions.
    Returns None if valid, or a human-readable error message.
    """
    target_end = stolen_start_rva + stolen_len
    cur = stolen_start_rva
    by_rva = {r: (ln, txt) for r, ln, txt in insns}
    while cur < target_end:
        item = by_rva.get(cur)
        if item is None:
            return (
                f"stolen window [0x{stolen_start_rva:x}..0x{target_end:x}) missing instruction at 0x{cur:x}"
            )
        ilen, txt = item
        if cur + ilen > target_end:
            return (
                f"stolen_len={stolen_len} slices mid-instruction at +0x{cur - stolen_start_rva:x} "
                f"({txt!r}, len={ilen}B, ends at +0x{cur + ilen - stolen_start_rva:x})"
            )
        if not allow_rip_rel and is_insn_relocation_unsafe(txt):
            return (
                f"stolen window [0x{stolen_start_rva:x}..0x{target_end:x}) contains "
                f"unrelocatable instruction at +0x{cur - stolen_start_rva:x}: {txt!r}"
            )
        cur += ilen
    return None


def compute_safe_stolen_len(
    insns: List[Tuple[int, int, str]],
    stolen_start_rva: int,
    min_stolen: int,
    max_stolen: int,
) -> Tuple[Optional[int], Optional[str]]:
    """Find the smallest exact, relocation-safe instruction boundary in `[min_stolen, max_stolen]`."""
    cur = stolen_start_rva
    by_rva = {r: (ln, txt) for r, ln, txt in insns}
    while cur - stolen_start_rva < min_stolen:
        item = by_rva.get(cur)
        if item is None:
            return None, f"missing instruction at 0x{cur:x} while scanning stolen prologue"
        ilen, txt = item
        if is_insn_relocation_unsafe(txt):
            return None, f"unrelocatable instruction {txt!r} at +0x{cur - stolen_start_rva:x} before {min_stolen}B"
        cur += ilen
    stolen = cur - stolen_start_rva
    if stolen > max_stolen:
        return None, f"smallest instruction boundary {stolen}B exceeds max_stolen={max_stolen}B"
    return stolen, None


def _eval_lin_rvas(bindings: Dict) -> Dict[str, int]:
    lr: Dict[str, int] = {}
    for k, expr in bindings["linux_engine_rvas"]:
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", expr)
        for ok, ov in list(lr.items()):
            e = re.sub(rf"\b{ok}\b", str(ov), e)
        try:
            lr[k] = int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            pass
    return lr


def _spec_byte_len(spec: LinuxPrologueSpec, contracts: Dict) -> int:
    if isinstance(spec.length, int):
        return spec.length
    assert spec.length.startswith("contract:")
    ckey = spec.length.split(":", 1)[1]
    return int(contracts[ckey])


def extract_build_prologues(
    contracts: Dict,
    bindings: Dict,
    role_paths: Dict[str, pathlib.Path],
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
) -> Tuple[Dict, List[str]]:
    """
    Extract and disassembler-verify all build-sensitive Linux & Win64 hook prologues and
    trampoline stolen lengths directly from the 3 role binaries.
    """
    errors: List[str] = []
    lr = _eval_lin_rvas(bindings)
    endbr = b"\xf3\x0f\x1e\xfa"

    lin_windows = []
    for sp in LINUX_PROLOGUE_SPECS:
        rva = lr.get(sp.rva_macro, 0)
        blen = _spec_byte_len(sp, contracts)
        if rva and sp.kind == "callorig":
            lin_windows.append((rva, blen))
    lin_dis = disassemble_windows_batch(role_paths["linux_server"], 0, lin_windows)

    lin_out: Dict[str, Dict] = {}
    for sp in LINUX_PROLOGUE_SPECS:
        rva = lr.get(sp.rva_macro)
        blen = _spec_byte_len(sp, contracts)
        if not rva:
            errors.append(f"linux prologue {sp.name}: missing RVA macro {sp.rva_macro}")
            continue
        raw = lin_img.read_rva(rva, blen)
        if raw is None or len(raw) != blen:
            errors.append(f"linux prologue {sp.name} ({sp.rva_macro}=0x{rva:x}): failed to read {blen}B")
            continue
        if sp.kind in ("fn_entry", "plt", "callorig") and raw[:4] != endbr:
            errors.append(
                f"linux prologue {sp.name} ({sp.rva_macro}=0x{rva:x}): missing endbr64 ({raw[:4].hex()})"
            )
            continue
        entry: Dict[str, Union[str, int]] = {"sig": raw.hex()}
        if sp.kind == "callorig":
            stolen, err = compute_safe_stolen_len(
                lin_dis[rva], rva + 4, sp.min_stolen, min(16, blen - 4)
            )
            if err is not None or stolen is None:
                errors.append(f"linux callorig {sp.name} (0x{rva:x}): {err}")
                continue
            entry["stolen_len"] = stolen
        lin_out[sp.name] = entry

    wsrv_prof = bindings["win64_engine_profiles"]["windows_server"]
    wcli_prof = bindings["win64_engine_profiles"]["windows_client"]
    srv_windows = []
    cli_windows = []
    for sp in WIN64_PROLOGUE_SPECS:
        if sp.kind == "detour":
            srv_windows.append((hex_int(wsrv_prof[sp.group][sp.field]), sp.length))
            cli_windows.append((hex_int(wcli_prof[sp.group][sp.field]), sp.length))
    srv_dis = disassemble_windows_batch(role_paths["windows_server"], srv_img.img_base, srv_windows)
    cli_dis = disassemble_windows_batch(role_paths["windows_client"], cli_img.img_base, cli_windows)

    win_out: Dict[str, Dict] = {}
    for sp in WIN64_PROLOGUE_SPECS:
        r_srv = hex_int(wsrv_prof[sp.group][sp.field])
        r_cli = hex_int(wcli_prof[sp.group][sp.field])
        b_srv = srv_img.read_rva(r_srv, sp.length)
        b_cli = cli_img.read_rva(r_cli, sp.length)
        if not b_srv or not b_cli:
            errors.append(f"win64 prologue {sp.name}: could not read {sp.length}B")
            continue
        if b_srv != b_cli:
            errors.append(
                f"win64 prologue {sp.name} server/client mismatch: srv@0x{r_srv:x}={b_srv.hex()} "
                f"!= cli@0x{r_cli:x}={b_cli.hex()}"
            )
            continue
        entry_w: Dict[str, Union[str, int]] = {"sig": b_srv.hex()}
        if sp.kind == "detour":
            st_srv, err_s = compute_safe_stolen_len(srv_dis[r_srv], r_srv, sp.min_stolen, min(16, sp.length))
            st_cli, err_c = compute_safe_stolen_len(cli_dis[r_cli], r_cli, sp.min_stolen, min(16, sp.length))
            if err_s or err_c or st_srv is None or st_srv != st_cli:
                errors.append(
                    f"win64 detour {sp.name}: stolen boundary error (srv={st_srv}/{err_s}, cli={st_cli}/{err_c})"
                )
                continue
            entry_w["stolen_len"] = st_srv
        win_out[sp.name] = entry_w

    return {"linux": lin_out, "win64": win_out}, errors


def verify_build_prologues(
    bundle: BuildBundle,
    role_paths: Dict[str, pathlib.Path],
    lin_img: ELF64Image,
    srv_img: PE64Image,
    cli_img: PE64Image,
) -> Tuple[int, List[str]]:
    """Verify stored `prologues` in `bindings.json` against binary bytes and instruction boundaries."""
    prologues = bundle.bindings.get("prologues")
    if not prologues:
        return 0, [f"DST {bundle.build_id}: bindings.json missing 'prologues' section"]
    exp, errs = extract_build_prologues(
        bundle.meta["contracts"], bundle.bindings, role_paths, lin_img, srv_img, cli_img
    )
    errors = list(errs)
    checks = 0
    for plat, specs in (("linux", LINUX_PROLOGUE_SPECS), ("win64", WIN64_PROLOGUE_SPECS)):
        got_map = prologues.get(plat, {})
        exp_map = exp.get(plat, {})
        for sp in specs:
            checks += 1
            if sp.name not in got_map:
                errors.append(f"prologues.{plat}.{sp.name}: missing from bindings.json")
                continue
            if sp.name not in exp_map:
                continue
            g = got_map[sp.name]
            e = exp_map[sp.name]
            if g.get("sig", "").lower() != str(e["sig"]).lower():
                errors.append(
                    f"prologues.{plat}.{sp.name}.sig mismatch: bindings={g.get('sig')} != binary={e['sig']}"
                )
            if "stolen_len" in e:
                checks += 1
                gst = int(g.get("stolen_len", -1))
                # Any valid instruction boundary in [min_stolen, len] is acceptable, not just smallest
                if gst != e["stolen_len"]:
                    # Re-check if explicit gst is also a valid relocation-safe instruction boundary
                    if plat == "linux":
                        lr = _eval_lin_rvas(bundle.bindings)
                        rva = lr[sp.rva_macro]  # type: ignore[attr-defined]
                        dis = disassemble_windows_batch(role_paths["linux_server"], 0, [(rva, 24)])[rva]
                        verr = verify_stolen_window(dis, rva + 4, gst)
                    else:
                        rva = hex_int(
                            bundle.bindings["win64_engine_profiles"]["windows_server"][sp.group][sp.field]  # type: ignore[attr-defined]
                        )
                        dis = disassemble_windows_batch(
                            role_paths["windows_server"], srv_img.img_base, [(rva, 24)]
                        )[rva]
                        verr = verify_stolen_window(dis, rva, gst)
                    if verr is not None:
                        errors.append(f"prologues.{plat}.{sp.name}.stolen_len={gst} invalid: {verr}")
    return checks, errors
