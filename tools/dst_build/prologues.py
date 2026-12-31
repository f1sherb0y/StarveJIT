"""Disassembler-verified per-build hook prologue, mask, instruction-offset & stolen-length generator."""

from __future__ import annotations

import bisect
import pathlib
import re
import struct
import subprocess
from typing import Dict, Iterable, List, Optional, Tuple, Union

try:
    from tools.bin_cfg.binary_disasm import BinaryImage
except ModuleNotFoundError:
    from bin_cfg.binary_disasm import BinaryImage  # type: ignore[no-redef]

from .pe_elf import ELF64Image, PE64Image
from .prologue_specs import (
    LINUX_PROLOGUE_SPECS,
    WIN64_CLIENT_PROLOGUE_SPECS,
    WIN64_PROLOGUE_SPECS,
    LinuxPrologueSpec,
    Win64ClientPrologueSpec,
    Win64PrologueSpec,
)
from .schema import BuildBundle, hex_int
from .solver import RoleSolver

__all__ = [
    "LINUX_PROLOGUE_SPECS",
    "WIN64_PROLOGUE_SPECS",
    "WIN64_CLIENT_PROLOGUE_SPECS",
    "LinuxPrologueSpec",
    "Win64PrologueSpec",
    "Win64ClientPrologueSpec",
    "compute_safe_stolen_len",
    "disassemble_windows_batch",
    "extract_build_prologues",
    "is_insn_relocation_unsafe",
    "refresh_and_verify_ported_hooks",
    "verify_build_prologues",
    "verify_stolen_window",
]

_OBJDUMP_LINE_RE = re.compile(r"^\s*([0-9a-fA-F]+):\s+((?:[0-9a-fA-F]{2}\s)+)\s*(.*)$")
_PC_REL_TARGET_RE = re.compile(r"^(?:0x)?[0-9a-f]+(?:\s|$|<)")
_STRUCT_DISP_RE = re.compile(
    r"(\[(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))"
    r"(?:\+(?:r(?:ax|bx|cx|dx|si|di|bp)|r(?:8|9|10|11|12|13|14|15))(?:\*[1248])?)?)"
    r"\+(0x[0-9a-fA-F]+)\]"
)


def _parse_objdump_output(out: str, img_base: int) -> List[Tuple[int, int, str]]:
    insns: List[Tuple[int, int, str]] = []
    for line in out.splitlines():
        m = _OBJDUMP_LINE_RE.match(line)
        if not m:
            continue
        irva = int(m.group(1), 16) - img_base
        raw_bytes = bytes.fromhex(m.group(2).replace(" ", ""))
        txt = re.sub(r"\s+", " ", m.group(3).split("#")[0].strip())
        if not txt and insns and irva == insns[-1][0] + insns[-1][1]:
            prev_rva, prev_len, prev_txt = insns[-1]
            insns[-1] = (prev_rva, prev_len + len(raw_bytes), prev_txt)
        elif txt:
            insns.append((irva, len(raw_bytes), txt))
    return insns


def disassemble_windows_batch(
    bin_path: Union[str, pathlib.Path],
    img_base: int,
    windows: Iterable[Tuple[int, int]],
) -> Dict[int, List[Tuple[int, int, str]]]:
    """
    Disassemble requested `(start_rva, byte_len)` windows via objdump.
    Coalesces nearby windows into merged address spans when batching many sites.
    Returns `{start_rva: [(insn_rva, insn_len, text), ...]}`.
    """
    dedup: Dict[int, int] = {}
    for start_rva, length in windows:
        if start_rva > 0:
            span = max(int(length) + 16, 28)
            if span > dedup.get(start_rva, 0):
                dedup[start_rva] = span
    if not dedup:
        return {}

    sorted_wins = sorted(dedup.items())
    clusters: List[Tuple[int, int, List[Tuple[int, int]]]] = []
    merge_gap = 0x10000 if len(sorted_wins) > 8 else 0
    for s_rva, span in sorted_wins:
        e_rva = s_rva + span
        if clusters and s_rva <= clusters[-1][1] + merge_gap:
            c0, c1, members = clusters[-1]
            members.append((s_rva, e_rva))
            clusters[-1] = (c0, max(c1, e_rva), members)
        else:
            clusters.append((s_rva, e_rva, [(s_rva, e_rva)]))

    result: Dict[int, List[Tuple[int, int, str]]] = {}
    for c_start, c_end, members in clusters:
        va0 = img_base + c_start
        va1 = img_base + c_end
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
            timeout=60,
        )
        all_insns = _parse_objdump_output(out, img_base)
        rvas = [r for r, _, _ in all_insns]
        for s_rva, e_rva in members:
            i0 = bisect.bisect_left(rvas, s_rva)
            i1 = bisect.bisect_left(rvas, e_rva)
            result[s_rva] = all_insns[i0:i1]
    return result


def is_insn_relocation_unsafe(insn_text: str) -> bool:
    """Return True if copying this x86-64 instruction verbatim to another VA breaks semantics."""
    low = insn_text.lower().strip()
    if "rip" in low:
        return True
    parts = low.split(" ", 1)
    mn = parts[0]
    op = parts[1].strip() if len(parts) > 1 else ""
    if mn in ("call", "callq", "jmp", "jmpq"):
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
    """
    target_end = stolen_start_rva + stolen_len
    cur = stolen_start_rva
    by_rva = {r: (ln, txt) for r, ln, txt in insns}
    while cur < target_end:
        item = by_rva.get(cur)
        if item is None:
            return f"stolen window [0x{stolen_start_rva:x}..0x{target_end:x}) missing instruction at 0x{cur:x}"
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


def _pc_rel_disp_span_in_insn(raw_insn: bytes, insn_text: str) -> Optional[Tuple[int, int]]:
    """
    Locate `(disp_offset, disp_len)` of a PC-relative `rel32` or `[rip+disp32]`
    operand inside a single disassembled x86-64 instruction, or None if not PC-relative.
    """
    ilen = len(raw_insn)
    low = insn_text.lower().strip()
    parts = low.split(" ", 1)
    mn = parts[0]
    op = parts[1].strip() if len(parts) > 1 else ""

    if mn in ("call", "callq", "jmp", "jmpq") and _PC_REL_TARGET_RE.match(op):
        if ilen == 5 and raw_insn[0] in (0xE8, 0xE9):
            return (1, 4)
    if mn.startswith("j") and mn not in ("jmp", "jmpq") and ilen == 6 and raw_insn[0] == 0x0F and (0x80 <= raw_insn[1] <= 0x8F):
        return (2, 4)
    if "rip" in low and ilen >= 6:
        pos = 0
        while pos < ilen and raw_insn[pos] in (0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3):
            pos += 1
        if pos < ilen and (0x40 <= raw_insn[pos] <= 0x4F):
            pos += 1
        if pos < ilen and raw_insn[pos] == 0x0F:
            pos += 1
            if pos < ilen and raw_insn[pos] in (0x38, 0x3A):
                pos += 1
        pos += 1  # opcode byte
        if pos < ilen and (raw_insn[pos] & 0xC7) == 0x05 and pos + 5 <= ilen:
            return (pos + 1, 4)
    return None


def _build_masked_sig(
    img: Union[ELF64Image, PE64Image],
    start_rva: int,
    blen: int,
    insns: List[Tuple[int, int, str]],
) -> Tuple[Optional[bytes], Optional[bytes], Optional[str]]:
    """Zero any 4-byte `rel32` / `[rip+disp32]` operand bytes in `sig` and `mask`."""
    raw_ext = img.read_rva(start_rva, blen + 16)
    if raw_ext is None or len(raw_ext) < blen:
        return None, None, f"could not read {blen}B at 0x{start_rva:x}"
    sig = bytearray(raw_ext[:blen])
    mask = bytearray(b"\xff" * blen)
    masked_any = False
    for irva, ilen, txt in insns:
        rel_off = irva - start_rva
        if rel_off >= blen:
            break
        if rel_off < 0 or rel_off + ilen > len(raw_ext):
            continue
        span = _pc_rel_disp_span_in_insn(raw_ext[rel_off : rel_off + ilen], txt)
        if span is not None:
            d_off, d_len = span
            for k in range(rel_off + d_off, min(blen, rel_off + d_off + d_len)):
                if k >= 0:
                    sig[k] = 0x00
                    mask[k] = 0x00
                    masked_any = True
    if not masked_any:
        return None, None, f"masked spec at 0x{start_rva:x} found no PC-relative disp32 operand in {blen}B window"
    return bytes(sig), bytes(mask), None


def _extract_insn_op_bounds(
    img: Union[ELF64Image, PE64Image],
    start_rva: int,
    insns: List[Tuple[int, int, str]],
    insn_op: str,
) -> Tuple[Optional[int], Optional[int], Optional[str]]:
    """Extract `(disp32_byte_off, insn_end_byte_off)` for `jmp_rel` or `rip_disp` check sites."""
    raw_ext = img.read_rva(start_rva, 32)
    if not raw_ext:
        return None, None, f"could not read bytes at 0x{start_rva:x}"
    for irva, ilen, txt in insns:
        rel_off = irva - start_rva
        if rel_off < 0 or rel_off + ilen > len(raw_ext):
            continue
        span = _pc_rel_disp_span_in_insn(raw_ext[rel_off : rel_off + ilen], txt)
        if span is None:
            continue
        low = txt.lower()
        if insn_op == "jmp_rel" and low.startswith("jmp"):
            return rel_off + span[0], rel_off + ilen, None
        if insn_op == "rip_disp" and "rip" in low:
            return rel_off + span[0], rel_off + ilen, None
    return None, None, f"could not locate {insn_op} instruction from 0x{start_rva:x}"


def _eval_lin_rvas(bindings: Dict) -> Dict[str, int]:
    lr: Dict[str, int] = {}
    for k, expr in bindings["linux_engine_rvas"]:
        e = re.sub(r"\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", expr)
        e = re.sub(r"\bDST_\w+\b", lambda m: str(lr.get(m.group(0), m.group(0))), e)
        try:
            lr[k] = int(eval(e, {"__builtins__": {}}, {}))
        except Exception:
            pass
    return lr


def _resolve_lin_spec_rva(sp: LinuxPrologueSpec, bindings: Dict, lr: Dict[str, int]) -> Optional[int]:
    src = sp.rva_macro
    if src.startswith("helper:"):
        key = src.split(":", 1)[1]
        if key in bindings.get("linux_lua_symbols", {}):
            return hex_int(bindings["linux_lua_symbols"][key])
        return hex_int(bindings["linux_inject_helpers"].get(key, "0"))
    if src.startswith("luna_thunk:"):
        cls = src.split(":", 1)[1]
        return hex_int(bindings["luna_tables"]["linux_server"][cls]["thunk_rva"])
    # Optional build-retired RVA (e.g. DST_OFF_ENT_GETCOMP_BY_ID in 768999+ when addcomp_reuses_existing_proxy==True)
    if src not in lr:
        return None
    return lr.get(src, 0)


def _resolve_win_spec_rva(
    sp: Win64PrologueSpec,
    bindings: Dict,
    role: str,
    pe_img: Optional[PE64Image] = None,
) -> int:
    if sp.group == "luna_thunk":
        return hex_int(bindings["luna_tables"][role][sp.field]["thunk_rva"])
    if sp.group == "helper":
        if sp.field in bindings["win64_lua_symbols"][role]:
            return hex_int(bindings["win64_lua_symbols"][role][sp.field])
        return hex_int(bindings["win64_inject_helpers"][role][sp.field])
    if sp.group == "vtable_slot":
        vt_path, slot_s = sp.field.split(":", 1)
        vt_grp, vt_fld = vt_path.split(".", 1)
        vt_rva = hex_int(bindings["win64_engine_profiles"][role][vt_grp][vt_fld])
        if not vt_rva or pe_img is None:
            return 0
        return pe_img.read_ptr_rva(vt_rva + int(slot_s) * 8) or 0
    prof = bindings["win64_engine_profiles"][role]
    return hex_int(prof[sp.group][sp.field])


def _resolve_wcli_spec_rva(sp: Win64ClientPrologueSpec, bindings: Dict) -> int:
    wcli = bindings["win64_client_exclusive"]["rvas"]
    if sp.field in wcli:
        return hex_int(wcli[sp.field])
    cli_eng = bindings["win64_engine_profiles"]["windows_client"]
    if sp.field == "vtbl_comp_animstate":
        return hex_int(cli_eng["rm3"]["vtbl_comp_animstate"])
    return hex_int(cli_eng["direct"].get(sp.field, "0"))


def _spec_byte_len(length_spec: Union[int, str], contracts: Dict) -> int:
    if isinstance(length_spec, int):
        return length_spec
    assert length_spec.startswith("contract:")
    ckey = length_spec.split(":", 1)[1]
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
    Extract and disassembler-verify all Linux, Win64 Dual-Profile & Win64 Client hook prologues,
    PC-relative masks, instruction-operand offsets, and trampoline stolen lengths.
    """
    errors: List[str] = []
    lr = _eval_lin_rvas(bindings)
    endbr = b"\xf3\x0f\x1e\xfa"

    # 1. Linux prologues
    lin_windows: List[Tuple[int, int]] = []
    for sp in LINUX_PROLOGUE_SPECS:
        rva = _resolve_lin_spec_rva(sp, bindings, lr)
        blen = _spec_byte_len(sp.length, contracts)
        if rva and sp.kind == "callorig":
            lin_windows.append((rva, blen))
    lin_dis = disassemble_windows_batch(role_paths["linux_server"], 0, lin_windows)

    lin_out: Dict[str, Dict] = {}
    for sp in LINUX_PROLOGUE_SPECS:
        rva = _resolve_lin_spec_rva(sp, bindings, lr)
        if rva is None and sp.rva_macro == "DST_OFF_ENT_GETCOMP_BY_ID" and contracts.get("addcomp_reuses_existing_proxy"):
            continue
        blen = _spec_byte_len(sp.length, contracts)
        if not rva:
            errors.append(f"linux prologue {sp.name}: missing RVA {sp.rva_macro}")
            continue
        raw = lin_img.read_rva(rva, blen)
        if raw is None or len(raw) != blen:
            errors.append(f"linux prologue {sp.name} ({sp.rva_macro}=0x{rva:x}): failed to read {blen}B")
            continue
        if sp.kind in ("fn_entry", "plt", "callorig") and raw[:4] != endbr:
            errors.append(f"linux prologue {sp.name} ({sp.rva_macro}=0x{rva:x}): missing endbr64 ({raw[:4].hex()})")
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

    # 2. Win64 Dual-Profile (Server + Client) & Win64 Client-Exclusive disassembly windows
    srv_windows: List[Tuple[int, int]] = []
    cli_windows: List[Tuple[int, int]] = []
    for sp_w in WIN64_PROLOGUE_SPECS:
        blen_w = _spec_byte_len(sp_w.length, contracts)
        if sp_w.kind == "detour" or sp_w.masked or sp_w.insn_op:
            r_s = _resolve_win_spec_rva(sp_w, bindings, "windows_server", srv_img)
            r_c = _resolve_win_spec_rva(sp_w, bindings, "windows_client", cli_img)
            if r_s:
                srv_windows.append((r_s, max(blen_w, 20)))
            if r_c:
                cli_windows.append((r_c, max(blen_w, 20)))

    for sp_c in WIN64_CLIENT_PROLOGUE_SPECS:
        if sp_c.kind == "detour":
            r_wc = _resolve_wcli_spec_rva(sp_c, bindings)
            if r_wc:
                cli_windows.append((r_wc, max(sp_c.length, 20)))

    srv_dis = disassemble_windows_batch(role_paths["windows_server"], srv_img.img_base, srv_windows)
    cli_dis = disassemble_windows_batch(role_paths["windows_client"], cli_img.img_base, cli_windows)

    win_out: Dict[str, Dict] = {}
    for sp_w in WIN64_PROLOGUE_SPECS:
        blen_w = _spec_byte_len(sp_w.length, contracts)
        r_srv = _resolve_win_spec_rva(sp_w, bindings, "windows_server", srv_img)
        r_cli = _resolve_win_spec_rva(sp_w, bindings, "windows_client", cli_img)
        if not r_srv or not r_cli:
            errors.append(f"win64 prologue {sp_w.name}: missing RVA ({sp_w.group}.{sp_w.field})")
            continue

        if sp_w.masked:
            b_srv, m_srv, me_s = _build_masked_sig(srv_img, r_srv, blen_w, srv_dis.get(r_srv, []))
            b_cli, m_cli, me_c = _build_masked_sig(cli_img, r_cli, blen_w, cli_dis.get(r_cli, []))
            if me_s or me_c or b_srv is None or b_cli is None or m_srv is None or m_cli is None:
                errors.append(f"win64 masked prologue {sp_w.name}: srv={me_s}, cli={me_c}")
                continue
        else:
            b_srv = srv_img.read_rva(r_srv, blen_w)
            b_cli = cli_img.read_rva(r_cli, blen_w)
            m_srv = m_cli = None
            if not b_srv or not b_cli or len(b_srv) != blen_w or len(b_cli) != blen_w:
                errors.append(f"win64 prologue {sp_w.name}: could not read {blen_w}B")
                continue

        entry_w: Dict[str, Union[str, int]] = {}
        if b_srv == b_cli and not sp_w.allow_dual:
            entry_w["sig"] = b_srv.hex()
        elif sp_w.allow_dual:
            if b_srv == b_cli:
                entry_w["sig"] = b_srv.hex()
            entry_w["srv_sig"] = b_srv.hex()
            entry_w["cli_sig"] = b_cli.hex()
        else:
            errors.append(
                f"win64 prologue {sp_w.name} server/client mismatch: srv@0x{r_srv:x}={b_srv.hex()} "
                f"!= cli@0x{r_cli:x}={b_cli.hex()}"
            )
            continue

        if sp_w.masked and m_srv is not None and m_cli is not None:
            if m_srv != m_cli:
                errors.append(f"win64 masked prologue {sp_w.name}: server/client mask mismatch")
                continue
            entry_w["mask"] = m_srv.hex()

        if sp_w.kind == "detour":
            st_srv, err_s = compute_safe_stolen_len(
                srv_dis.get(r_srv, []), r_srv, sp_w.min_stolen, min(16, blen_w)
            )
            st_cli, err_c = compute_safe_stolen_len(
                cli_dis.get(r_cli, []), r_cli, sp_w.min_stolen, min(16, blen_w)
            )
            if err_s or err_c or st_srv is None or st_cli is None:
                errors.append(f"win64 detour {sp_w.name}: stolen boundary error (srv={err_s}, cli={err_c})")
                continue
            if st_srv == st_cli and not sp_w.allow_dual:
                entry_w["stolen_len"] = st_srv
            elif sp_w.allow_dual:
                if st_srv == st_cli:
                    entry_w["stolen_len"] = st_srv
                entry_w["srv_stolen"] = st_srv
                entry_w["cli_stolen"] = st_cli
            else:
                errors.append(
                    f"win64 detour {sp_w.name}: unexpected server/client stolen_len divergence ({st_srv} vs {st_cli})"
                )
                continue

        if sp_w.insn_op:
            do_s, eo_s, oe_s = _extract_insn_op_bounds(srv_img, r_srv, srv_dis.get(r_srv, []), sp_w.insn_op)
            do_c, eo_c, oe_c = _extract_insn_op_bounds(cli_img, r_cli, cli_dis.get(r_cli, []), sp_w.insn_op)
            if oe_s or oe_c or do_s is None or eo_s is None or (do_s, eo_s) != (do_c, eo_c):
                errors.append(
                    f"win64 insn_op {sp_w.name} ({sp_w.insn_op}): srv=({do_s},{eo_s},{oe_s}) cli=({do_c},{eo_c},{oe_c})"
                )
                continue
            entry_w["op_disp_off"] = do_s
            entry_w["op_end_off"] = eo_s

        if sp_w.group == "bullet" and sp_w.field == "phys_setshape_dup":
            for r_lbl, p_img, r_site in (
                ("windows_server", srv_img, r_srv),
                ("windows_client", cli_img, r_cli),
            ):
                upd_iner = hex_int(bindings["win64_engine_profiles"][r_lbl]["bullet"]["update_inertia"])
                tail5 = p_img.read_rva(r_site + blen_w - 5, 5)
                if not tail5 or tail5[0] != 0xE8 or (r_site + blen_w + struct.unpack_from("<i", tail5, 1)[0]) != upd_iner:
                    errors.append(
                        f"win64 {r_lbl} phys_setshape_dup@0x{r_site:x}+{blen_w} does not end with call update_inertia (0x{upd_iner:x})"
                    )

        win_out[sp_w.name] = entry_w

    # 3. Win64 Client-Exclusive prologues
    wcli_out: Dict[str, Dict] = {}
    for sp_c in WIN64_CLIENT_PROLOGUE_SPECS:
        r_wc = _resolve_wcli_spec_rva(sp_c, bindings)
        if not r_wc:
            errors.append(f"win64_client prologue {sp_c.name}: missing RVA {sp_c.field}")
            continue
        b_wc = cli_img.read_rva(r_wc, sp_c.length)
        if not b_wc or len(b_wc) != sp_c.length:
            errors.append(f"win64_client prologue {sp_c.name} (0x{r_wc:x}): failed to read {sp_c.length}B")
            continue
        entry_c: Dict[str, Union[str, int]] = {"sig": b_wc.hex()}
        if sp_c.kind == "detour":
            st_wc, err_wc = compute_safe_stolen_len(
                cli_dis.get(r_wc, []), r_wc, sp_c.min_stolen, min(16, sp_c.length)
            )
            if err_wc is not None or st_wc is None:
                errors.append(f"win64_client detour {sp_c.name} (0x{r_wc:x}): {err_wc}")
                continue
            entry_c["stolen_len"] = st_wc
        wcli_out[sp_c.name] = entry_c

    return {"linux": lin_out, "win64": win_out, "win64_client": wcli_out}, errors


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
    lr = _eval_lin_rvas(bundle.bindings)
    contracts = bundle.meta.get("contracts", {})

    for plat, specs in (
        ("linux", LINUX_PROLOGUE_SPECS),
        ("win64", WIN64_PROLOGUE_SPECS),
        ("win64_client", WIN64_CLIENT_PROLOGUE_SPECS),
    ):
        got_map = prologues.get(plat, {})
        exp_map = exp.get(plat, {})
        for sp in specs:
            if (
                plat == "linux"
                and getattr(sp, "rva_macro", "") == "DST_OFF_ENT_GETCOMP_BY_ID"
                and contracts.get("addcomp_reuses_existing_proxy")
            ):
                continue
            checks += 1
            if sp.name not in got_map:
                errors.append(f"prologues.{plat}.{sp.name}: missing from bindings.json")
                continue
            if sp.name not in exp_map:
                continue
            g = got_map[sp.name]
            e = exp_map[sp.name]
            for skey in ("sig", "srv_sig", "cli_sig", "mask"):
                if skey in e and str(g.get(skey, "")).lower() != str(e[skey]).lower():
                    errors.append(
                        f"prologues.{plat}.{sp.name}.{skey} mismatch: bindings={g.get(skey)} != binary={e[skey]}"
                    )
            for okey in ("op_disp_off", "op_end_off"):
                if okey in e and int(g.get(okey, -1)) != int(e[okey]):
                    errors.append(
                        f"prologues.{plat}.{sp.name}.{okey} mismatch: bindings={g.get(okey)} != binary={e[okey]}"
                    )
            for st_key, role_for_st in (
                ("stolen_len", "primary"),
                ("srv_stolen", "windows_server"),
                ("cli_stolen", "windows_client"),
            ):
                if st_key not in e:
                    continue
                checks += 1
                gst = int(g.get(st_key, -1))
                if gst != int(e[st_key]):
                    if plat == "linux":
                        rva = _resolve_lin_spec_rva(sp, bundle.bindings, lr) or 0  # type: ignore[arg-type]
                        dis = disassemble_windows_batch(role_paths["linux_server"], 0, [(rva, 28)])[rva]
                        verr = verify_stolen_window(dis, rva + 4, gst)
                    elif plat == "win64_client":
                        rva = _resolve_wcli_spec_rva(sp, bundle.bindings)  # type: ignore[arg-type]
                        dis = disassemble_windows_batch(role_paths["windows_client"], cli_img.img_base, [(rva, 28)])[rva]
                        verr = verify_stolen_window(dis, rva, gst)
                    else:
                        role_q = "windows_client" if role_for_st == "windows_client" else "windows_server"
                        p_img = cli_img if role_q == "windows_client" else srv_img
                        rva = _resolve_win_spec_rva(sp, bundle.bindings, role_q, p_img)  # type: ignore[arg-type]
                        dis = disassemble_windows_batch(role_paths[role_q], p_img.img_base, [(rva, 28)])[rva]
                        verr = verify_stolen_window(dis, rva, gst)
                    if verr is not None:
                        errors.append(f"prologues.{plat}.{sp.name}.{st_key}={gst} invalid: {verr}")
    return checks, errors


def _insn_skeleton_tokens(
    bimg: BinaryImage,
    start_rva: int,
    byte_len: int,
    mig_map: Dict[int, int],
    is_old: bool,
    max_insns: Optional[int] = None,
) -> List[str]:
    """
    Normalize disassembled x86-64 instructions starting in `[start_rva, start_rva + byte_len)`
    into an architectural opcode-skeleton sequence invariant to `rel32`, `[rip+disp32]`,
    profiler `__LINE__` immediates, and `layouts.py`-known struct offset migrations.
    """
    arr = bimg.all_insns_sorted_rva
    i0 = bisect.bisect_left(arr, start_rva)
    i1 = bisect.bisect_left(arr, start_rva + byte_len)
    if max_insns is not None:
        i1 = max(i1, min(len(arr), i0 + max_insns))
    tokens: List[str] = []
    for k in range(i0, i1):
        ins = bimg.insn_by_rva[arr[k]]
        mn = ins.mn.lower()
        if mn == "endbr64" or mn.startswith("nop"):
            continue
        op = re.sub(r"\s+", " ", ins.op.partition("#")[0].strip())
        if mn in ("call", "callq", "jmp", "jmpq") and _PC_REL_TARGET_RE.match(op):
            tokens.append(f"{mn} REL")
            continue
        if mn.startswith("j") and mn not in ("jmp", "jmpq") and _PC_REL_TARGET_RE.match(op):
            tokens.append(f"{mn} JREL")
            continue
        if "rip" in op.lower():
            op = re.sub(r"\[rip[+-]0x[0-9a-fA-F]+\]", "[RIP]", op, flags=re.I)
        if mn == "mov" and re.match(r"^(?:ecx|r8d|r9d),\s*0x[0-9a-fA-F]+$", op):
            reg_nm = op.split(",", 1)[0].strip()
            tokens.append(f"mov {reg_nm},PROF_IMM")
            continue
        if is_old and mig_map:
            def _sub_d(m: re.Match) -> str:
                val = int(m.group(2), 16)
                return f"{m.group(1)}+0x{mig_map.get(val, val):x}]"

            op = _STRUCT_DISP_RE.sub(_sub_d, op)
        tokens.append(f"{mn} {op}".strip())
    return tokens


def _skeletons_compatible(toks_a: List[str], toks_b: List[str]) -> bool:
    """
    Compare two instruction skeletons from fixed-byte windows: when a `disp8 -> disp32`
    struct offset shift lengthens an instruction by +3B within a fixed 16B window, one
    skeleton is a strict prefix of the other (>= 1 instruction).
    """
    if not toks_a or not toks_b:
        return toks_a == toks_b
    n = min(len(toks_a), len(toks_b))
    return toks_a[:n] == toks_b[:n]


def refresh_and_verify_ported_hooks(
    old_bundle: BuildBundle,
    solvers: Dict[str, RoleSolver],
    new_bindings: Dict,
    new_contracts: Dict,
    new_layouts: Dict,
) -> Tuple[List[str], List[Dict]]:
    """
    Fail-closed cross-build hook verifier & refresher using the generic x86-64 skeleton analyzer:
      1. Refreshes `win64_inject_hooks[*].sig` (4B) when server & client agree and match `--from` skeleton.
      2. Refreshes `win64_oracle_hooks[*].sig` & `stolen_len` on exact instruction boundaries.
      3. Refreshes `win64_client_exclusive` `signatures` & `byte_checks` only when skeletons match.
      4. Audits normalized opcode-skeleton equivalence across `WIN64_CLIENT_PROLOGUE_SPECS` and
         mid-function `LINUX_PROLOGUE_SPECS` / `WIN64_PROLOGUE_SPECS`, returning `(hard_errors, semantic_diffs)`.
    """
    errors: List[str] = []
    semantic_diffs: List[Dict] = []

    lin_mig: Dict[int, int] = {}
    win_mig: Dict[int, int] = {}
    for cls_nm, abi_dict in old_bundle.meta.get("layouts", {}).items():
        if cls_nm not in new_layouts:
            continue
        if "linux_x64" in abi_dict and "linux_x64" in new_layouts[cls_nm]:
            for fk, ov in abi_dict["linux_x64"].items():
                nv = new_layouts[cls_nm]["linux_x64"].get(fk, ov)
                if hex_int(ov) != hex_int(nv):
                    lin_mig[hex_int(ov)] = hex_int(nv)
        if "win64_msvc" in abi_dict and "win64_msvc" in new_layouts[cls_nm]:
            for fk, ov in abi_dict["win64_msvc"].items():
                nv = new_layouts[cls_nm]["win64_msvc"].get(fk, ov)
                if hex_int(ov) != hex_int(nv):
                    win_mig[hex_int(ov)] = hex_int(nv)

    s_lin = solvers["linux_server"]
    s_srv = solvers["windows_server"]
    s_cli = solvers["windows_client"]
    raw_wsrv = s_srv.raw_new
    raw_wcli = s_cli.raw_new
    assert isinstance(raw_wsrv, PE64Image) and isinstance(raw_wcli, PE64Image)

    def win_sym_rva(bind_d: Dict, role: str, nm: str) -> int:
        if nm in bind_d["win64_lua_symbols"][role]:
            return hex_int(bind_d["win64_lua_symbols"][role][nm])
        return hex_int(bind_d["win64_inject_helpers"][role][nm])

    # 1. Refresh win64_inject_hooks[*].sig (4B) with fail-closed skeleton verification
    for ih in new_bindings.get("win64_inject_hooks", []):
        nm = ih["name"]
        ns = win_sym_rva(new_bindings, "windows_server", nm)
        nc = win_sym_rva(new_bindings, "windows_client", nm)
        os_rva = win_sym_rva(old_bundle.bindings, "windows_server", nm)
        bs = raw_wsrv.read_rva(ns, 4)
        bc = raw_wcli.read_rva(nc, 4)
        if not bs or not bc or len(bs) != 4 or len(bc) != 4:
            errors.append(f"win64_inject_hooks.{nm}: failed to read 4B prologue")
            continue
        if bs != bc:
            errors.append(f"win64_inject_hooks.{nm}: server/client 4B prologue divergence ({bs.hex()} != {bc.hex()})")
            continue
        if bs.hex() != ih["sig"].lower():
            ta = _insn_skeleton_tokens(s_srv.bin_old, os_rva, 8, win_mig, True, max_insns=2)
            tb = _insn_skeleton_tokens(s_srv.bin_new, ns, 8, {}, False, max_insns=2)
            if not _skeletons_compatible(ta, tb):
                errors.append(f"win64_inject_hooks.{nm}: fail-closed opcode change ({ta} -> {tb})")
                continue
            ih["sig"] = bs.hex()

    # 2. Refresh win64_oracle_hooks[*].sig & stolen_len on exact instruction boundaries
    ora_srv_wins = []
    ora_cli_wins = []
    for oh in new_bindings.get("win64_oracle_hooks", []):
        if oh.get("direct_only"):
            continue
        nm = oh["name"]
        ora_srv_wins.append((win_sym_rva(new_bindings, "windows_server", nm), 24))
        ora_cli_wins.append((win_sym_rva(new_bindings, "windows_client", nm), 24))
    ora_s_dis = disassemble_windows_batch(s_srv.raw_new.path, raw_wsrv.img_base, ora_srv_wins)
    ora_c_dis = disassemble_windows_batch(s_cli.raw_new.path, raw_wcli.img_base, ora_cli_wins)
    for oh in new_bindings.get("win64_oracle_hooks", []):
        if oh.get("direct_only"):
            continue
        nm = oh["name"]
        ns = win_sym_rva(new_bindings, "windows_server", nm)
        nc = win_sym_rva(new_bindings, "windows_client", nm)
        os_rva = win_sym_rva(old_bundle.bindings, "windows_server", nm)
        st_s, es = compute_safe_stolen_len(ora_s_dis.get(ns, []), ns, 5, 16)
        st_c, ec = compute_safe_stolen_len(ora_c_dis.get(nc, []), nc, 5, 16)
        if es or ec or st_s is None or st_s != st_c:
            errors.append(f"win64_oracle_hooks.{nm}: unsafe/mismatched stolen boundary (srv={st_s}/{es}, cli={st_c}/{ec})")
            continue
        old_st = int(oh["stolen_len"])
        use_st = (
            old_st
            if (
                verify_stolen_window(ora_s_dis.get(ns, []), ns, old_st) is None
                and verify_stolen_window(ora_c_dis.get(nc, []), nc, old_st) is None
            )
            else st_s
        )
        bs = raw_wsrv.read_rva(ns, use_st)
        bc = raw_wcli.read_rva(nc, use_st)
        if not bs or bs != bc:
            errors.append(
                f"win64_oracle_hooks.{nm}: server/client prologue mismatch ({bs.hex() if bs else None} != {bc.hex() if bc else None})"
            )
            continue
        if bs.hex() != oh["sig"].lower():
            ta = _insn_skeleton_tokens(s_srv.bin_old, os_rva, old_st, win_mig, True)
            tb = _insn_skeleton_tokens(s_srv.bin_new, ns, use_st, {}, False)
            if not _skeletons_compatible(ta, tb):
                errors.append(f"win64_oracle_hooks.{nm}: fail-closed opcode change ({ta} -> {tb})")
                continue
        oh["stolen_len"] = use_st
        oh["sig"] = bs.hex()

    # 3. Refresh win64_client_exclusive signatures & byte_checks with fail-closed skeleton verification
    wcli_ex = new_bindings["win64_client_exclusive"]
    old_cli_rvas = old_bundle.client_render_bindings()["rvas"]
    new_cli_rvas_merged = {
        **wcli_ex["rvas"],
        "vtbl_comp_animstate": new_bindings["win64_engine_profiles"]["windows_client"]["rm3"]["vtbl_comp_animstate"],
        **{
            nm: new_bindings["win64_engine_profiles"]["windows_client"]["direct"][nm]
            for nm in ("fn_anim_set_paused", "fn_anim_set_dtmult", "fn_anim_set_frame")
        },
    }
    for field_nm, sig_key in list(wcli_ex.get("byte_checks", {}).items()):
        if field_nm not in new_cli_rvas_merged or field_nm not in old_cli_rvas:
            continue
        old_site = hex_int(old_cli_rvas[field_nm])
        new_site = hex_int(new_cli_rvas_merged[field_nm])
        is_named_sig = sig_key in wcli_ex.get("signatures", {})
        raw_hex = (wcli_ex["signatures"][sig_key] if is_named_sig else sig_key).replace(" ", "")
        old_len = len(bytes.fromhex(raw_hex))
        if raw_wcli.sec_of_rva(new_site) != ".text":
            errors.append(f"win64_client.byte_checks.{field_nm}: new RVA 0x{new_site:x} is not in .text")
            continue
        if old_site in s_cli.fn_end_old and new_site not in s_cli.fn_end_new:
            errors.append(
                f"win64_client.byte_checks.{field_nm}: function-entry check 0x{new_site:x} is not a .pdata function start"
            )
            continue
        got_b = raw_wcli.read_rva(new_site, old_len)
        if not got_b or len(got_b) != old_len:
            errors.append(f"win64_client.byte_checks.{field_nm}: failed to read {old_len}B at 0x{new_site:x}")
            continue
        if got_b.hex() != raw_hex.lower():
            ta = _insn_skeleton_tokens(s_cli.bin_old, old_site, old_len, win_mig, True)
            tb = _insn_skeleton_tokens(s_cli.bin_new, new_site, old_len, {}, False)
            if not _skeletons_compatible(ta, tb):
                semantic_diffs.append(
                    {
                        "role": "windows_client",
                        "symbol": f"client.byte_checks.{field_nm}",
                        "severity": "CRITICAL",
                        "old_rva": f"0x{old_site:x}",
                        "new_rva": f"0x{new_site:x}",
                        "old_size": old_len,
                        "new_size": old_len,
                        "similarity": 0.0,
                        "diff_preview": [f"- {ta}", f"+ {tb}"],
                    }
                )
            if is_named_sig:
                wcli_ex["signatures"][sig_key] = got_b.hex()
            else:
                wcli_ex["byte_checks"][field_nm] = got_b.hex()

    # 4. Audit Win64 Client prologue specs & Linux/Win64 mid-fn prologue skeletons
    for sp_c in WIN64_CLIENT_PROLOGUE_SPECS:
        r_old = _resolve_wcli_spec_rva(sp_c, old_bundle.bindings)
        r_new = _resolve_wcli_spec_rva(sp_c, new_bindings)
        if r_old and r_new:
            b_old = s_cli.raw_old.read_rva(r_old, sp_c.length)
            b_new = raw_wcli.read_rva(r_new, sp_c.length)
            if b_old != b_new:
                ta = _insn_skeleton_tokens(s_cli.bin_old, r_old, sp_c.length, win_mig, True)
                tb = _insn_skeleton_tokens(s_cli.bin_new, r_new, sp_c.length, {}, False)
                if not _skeletons_compatible(ta, tb):
                    semantic_diffs.append(
                        {
                            "role": "windows_client",
                            "symbol": f"client.prologue.{sp_c.name}",
                            "severity": "CRITICAL",
                            "old_rva": f"0x{r_old:x}",
                            "new_rva": f"0x{r_new:x}",
                            "old_size": sp_c.length,
                            "new_size": sp_c.length,
                            "similarity": 0.0,
                            "diff_preview": [f"- {ta}", f"+ {tb}"],
                        }
                    )

    old_lr = _eval_lin_rvas(old_bundle.bindings)
    new_lr = _eval_lin_rvas(new_bindings)
    old_contracts = old_bundle.meta.get("contracts", {})
    for sp_l in LINUX_PROLOGUE_SPECS:
        if sp_l.kind != "mid_fn":
            continue
        r_old = _resolve_lin_spec_rva(sp_l, old_bundle.bindings, old_lr)
        r_new = _resolve_lin_spec_rva(sp_l, new_bindings, new_lr)
        if r_old and r_new:
            l_old = _spec_byte_len(sp_l.length, old_contracts)
            l_new = _spec_byte_len(sp_l.length, new_contracts)
            if s_lin.raw_old.read_rva(r_old, l_old) != s_lin.raw_new.read_rva(r_new, l_new):
                ta = _insn_skeleton_tokens(s_lin.bin_old, r_old, l_old, lin_mig, True)
                tb = _insn_skeleton_tokens(s_lin.bin_new, r_new, l_new, {}, False)
                if not _skeletons_compatible(ta, tb):
                    semantic_diffs.append(
                        {
                            "role": "linux_server",
                            "symbol": f"prologue.{sp_l.name}",
                            "severity": "CRITICAL",
                            "old_rva": f"0x{r_old:x}",
                            "new_rva": f"0x{r_new:x}",
                            "old_size": l_old,
                            "new_size": l_new,
                            "similarity": 0.0,
                            "diff_preview": [f"- {ta}", f"+ {tb}"],
                        }
                    )

    return errors, semantic_diffs
