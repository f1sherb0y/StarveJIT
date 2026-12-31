"""Multi-anchor 3-role RVA, vtable, and mid-function patch-site solver across DST builds."""

from __future__ import annotations

import bisect
import collections
from collections import Counter
import dataclasses
import difflib
import pathlib
import re
import struct
from typing import Dict, List, Optional, Set, Tuple, Union

try:
    from tools.bin_cfg.binary_disasm import BinaryImage
except ModuleNotFoundError:
    from bin_cfg.binary_disasm import BinaryImage  # type: ignore[no-redef]
from .pe_elf import ELF64Image, PE64Image, open_binary_image
from .schema import BuildBundle, hex_int

RE_HEX_TARGET = re.compile(r"^(?:0x)?([0-9a-f]+)(?:\s+<[^>]+>)?$")
RE_RIP_COMMENT = re.compile(r"^\s*(?:0x)?([0-9a-f]+)\b")
RE_MEM_DISP = re.compile(
    r"(\[(?:r(?:ax|bx|cx|dx|si|di|bp|sp)|e(?:ax|bx|cx|dx|si|di|bp|sp)|r(?:8|9|10|11|12|13|14|15)[dwb]?)"
    r"(?:\+[A-Za-z0-9_*]+)?)[+-]0x[0-9a-fA-F]+\]"
)
RE_IMM_HEX = re.compile(r"\b0x[0-9a-fA-F]{4,}\b")


@dataclasses.dataclass
class ResolutionRecord:
    symbol: str
    role: str
    old_rva: int
    new_rva: int
    method: str
    confidence: float


def normalize_code_span(
    raw_img: Union[ELF64Image, PE64Image],
    bimg: BinaryImage,
    start_rva: int,
    length: int,
) -> Tuple[bytes, Dict[int, int]]:
    """Zero rel32 branch/call targets and [rip+disp32] displacements (including straddling tail instructions)."""
    raw_ext = raw_img.read_rva(start_rva, length + 16)
    if raw_ext is None or len(raw_ext) < length:
        raw_only = raw_img.read_rva(start_rva, length)
        if raw_only is None:
            return b"", {}
        raw_ext = raw_only
    norm = bytearray(raw_ext[:length])
    refs: Dict[int, int] = {}
    all_rvas = bimg.all_insns_sorted_rva
    idx = bisect.bisect_left(all_rvas, start_rva)
    end_rva = start_rva + length
    while idx < len(all_rvas):
        irva = all_rvas[idx]
        if irva >= end_rva:
            break
        nxt_rva = all_rvas[idx + 1] if idx + 1 < len(all_rvas) else irva + 16
        ilen = nxt_rva - irva
        if ilen < 4 or (irva - start_rva) + ilen > len(raw_ext):
            idx += 1
            continue
        ins = bimg.insn_by_rva[irva]
        op_main, _, comment = ins.op.partition("#")
        op_main = op_main.strip()

        if ilen >= 5 and (ins.mn in ("call", "jmp") or ins.mn.startswith("j")):
            mt = RE_HEX_TARGET.match(op_main)
            if mt:
                tgt = int(mt.group(1), 16) - bimg.img_base
                disp = tgt - nxt_rva
                rel_off = (irva - start_rva) + (ilen - 4)
                if -0x80000000 <= disp <= 0x7FFFFFFF and raw_ext[rel_off : rel_off + 4] == struct.pack("<i", disp):
                    if rel_off < length:
                        clip_end = min(length, rel_off + 4)
                        norm[rel_off:clip_end] = b"\x00" * (clip_end - rel_off)
                        if rel_off + 4 <= length:
                            refs[rel_off] = tgt
                idx += 1
                continue

        if "rip" in op_main.lower() and comment:
            mc = RE_RIP_COMMENT.search(comment)
            if mc:
                tgt = int(mc.group(1), 16) - bimg.img_base
                disp = tgt - nxt_rva
                if -0x80000000 <= disp <= 0x7FFFFFFF:
                    exp_b = struct.pack("<i", disp)
                    ins_slice = raw_ext[irva - start_rva : nxt_rva - start_rva]
                    pos = ins_slice.find(exp_b)
                    if pos >= 2:
                        rel_off = (irva - start_rva) + pos
                        if rel_off < length:
                            clip_end = min(length, rel_off + 4)
                            norm[rel_off:clip_end] = b"\x00" * (clip_end - rel_off)
                            if rel_off + 4 <= length:
                                refs[rel_off] = tgt
        idx += 1
    return bytes(norm), refs


def _match_vtables_by_tuples(
    raw_a: Union[ELF64Image, PE64Image],
    raw_b: Union[ELF64Image, PE64Image],
    sec_name: str,
    mapping: Dict[int, int],
) -> Tuple[int, int]:
    if sec_name not in raw_a.sec_map or sec_name not in raw_b.sec_map:
        return 0, 0
    va_a, vsz_a, _, rsz_a = raw_a.sec_map[sec_name]
    va_b, vsz_b, _, rsz_b = raw_b.sec_map[sec_name]
    lim_a = va_a + (min(vsz_a, rsz_a) if rsz_a else vsz_a)
    lim_b = va_b + (min(vsz_b, rsz_b) if rsz_b else vsz_b)

    ptr_b: Dict[int, int] = {}
    for off in range(va_b, lim_b - 7, 8):
        p = raw_b.read_ptr_rva(off)
        if p and raw_b.sec_of_rva(p) == ".text":
            ptr_b[off] = p
    quad_index: Dict[Tuple[int, int, int, int], List[int]] = collections.defaultdict(list)
    for off in sorted(ptr_b):
        if all((off + k * 8) in ptr_b for k in range(4)):
            q = (ptr_b[off], ptr_b[off + 8], ptr_b[off + 16], ptr_b[off + 24])
            quad_index[q].append(off)

    vt_matches = 0
    code_matches = 0
    for off in range(va_a, lim_a - 31, 8):
        ps = [raw_a.read_ptr_rva(off + k * 8) for k in range(4)]
        if all(p and p in mapping for p in ps):
            qm = (mapping[ps[0]], mapping[ps[1]], mapping[ps[2]], mapping[ps[3]])  # type: ignore[index]
            cands = quad_index.get(qm, [])
            if len(cands) != 1:
                continue
            new_off = cands[0]
            d_back = 0
            while (off - (d_back + 1) * 8) >= va_a and (new_off - (d_back + 1) * 8) >= va_b:
                pa = raw_a.read_ptr_rva(off - (d_back + 1) * 8)
                pb = ptr_b.get(new_off - (d_back + 1) * 8)
                if not (pa and pb and raw_a.sec_of_rva(pa) == ".text"):
                    break
                if pa in mapping and mapping[pa] != pb:
                    break
                d_back += 1
            k = -d_back
            while (off + k * 8) < lim_a and (new_off + k * 8) < lim_b:
                pa = raw_a.read_ptr_rva(off + k * 8)
                pb = ptr_b.get(new_off + k * 8)
                if not (pa and pb and raw_a.sec_of_rva(pa) == ".text"):
                    break
                if (off + k * 8) not in mapping:
                    mapping[off + k * 8] = new_off + k * 8
                    vt_matches += 1
                if pa not in mapping:
                    mapping[pa] = pb
                    code_matches += 1
                k += 1
    return vt_matches, code_matches


class RoleSolver:
    """Multi-anchor RVA & mid-function site solver between two binaries of the same role."""

    def __init__(
        self,
        role: str,
        old_path: pathlib.Path,
        new_path: pathlib.Path,
        luna_class_order: List[str],
    ):
        self.role = role
        self.is_pe = role != "linux_server"
        abi = "win64" if self.is_pe else "sysv"
        self.raw_old = open_binary_image(old_path)
        self.raw_new = open_binary_image(new_path)
        self.bin_old = BinaryImage(f"{role}_old", old_path, is_pe=self.is_pe, abi=abi)
        self.bin_new = BinaryImage(f"{role}_new", new_path, is_pe=self.is_pe, abi=abi)

        self.fn_end_old: Dict[int, int] = {
            root: max(e for _, e in spans) for root, spans in self.bin_old.fn_chunks.items()
        }
        self.fn_end_new: Dict[int, int] = {
            root: max(e for _, e in spans) for root, spans in self.bin_new.fn_chunks.items()
        }
        self.fn_starts_old = sorted(self.fn_end_old)
        self.fn_starts_new = sorted(self.fn_end_new)

        self.mapping: Dict[int, int] = {}
        self.ref_votes: Dict[int, Counter] = collections.defaultdict(Counter)
        self.luna_old = self.raw_old.discover_luna_tables(luna_class_order)
        self.luna_new = self.raw_new.discover_luna_tables(luna_class_order)
        self.luna_diffs: List[Dict] = []
        self.stats: Dict[str, int] = {}
        self._fn_align_cache: Dict[Tuple[int, int], Dict[int, int]] = {}
        self._new_fn_norm24: Dict[bytes, List[int]] = collections.defaultdict(list)
        self._mapped_new_cache: Set[int] = set()
        self._mapped_new_len: int = -1

        self._seed_and_propagate(luna_class_order)

    def _seed_and_propagate(self, luna_class_order: List[str]) -> None:
        xa, xb = self.fn_starts_old, self.fn_starts_new
        ka = [(self.fn_end_old[r] - r, xa[i + 1] - r if i + 1 < len(xa) else 0) for i, r in enumerate(xa)]
        kb = [(self.fn_end_new[r] - r, xb[i + 1] - r if i + 1 < len(xb) else 0) for i, r in enumerate(xb)]
        sm = difflib.SequenceMatcher(None, ka, kb, autojunk=False)
        blocks = sm.get_matching_blocks()
        for i, j, n in blocks:
            for t in range(n):
                ra, rb = xa[i + t], xb[j + t]
                if n <= 2:
                    p_off = 0 if self.is_pe else 4
                    if self.raw_old.read_rva(ra + p_off, 1) != self.raw_new.read_rva(rb + p_off, 1):
                        continue
                self.mapping[ra] = rb
        for idx in range(len(blocks) - 1):
            i1, j1, n1 = blocks[idx]
            i2, j2, _ = blocks[idx + 1]
            if (i2 - (i1 + n1)) == 1 and (j2 - (j1 + n1)) == 1:
                ra, rb = xa[i1 + n1], xb[j1 + n1]
                p_off = 0 if self.is_pe else 4
                if self.raw_old.read_rva(ra + p_off, 1) == self.raw_new.read_rva(rb + p_off, 1):
                    self.mapping[ra] = rb
        self.stats["fde_paired"] = len(self.mapping)
        strong_anchors: Set[int] = set()

        # Seed 2: Luna<T> tables matched by method (name, kind) so added/removed methods never crash
        for cls in luna_class_order:
            reg_a, tag_a, ents_a = self.luna_old[cls]
            reg_b, tag_b, ents_b = self.luna_new[cls]
            self.mapping[reg_a] = reg_b
            self.mapping[tag_a] = tag_b
            strong_anchors.update((reg_a, tag_a))
            map_a = {(e["name"], e["kind"]): e for e in ents_a}
            map_b = {(e["name"], e["kind"]): e for e in ents_b}
            seq_a = [(e["name"], e["kind"]) for e in ents_a]
            seq_b = [(e["name"], e["kind"]) for e in ents_b]
            if seq_a != seq_b:
                self.luna_diffs.append(
                    {
                        "role": self.role,
                        "class": cls,
                        "added": sorted(nm for nm, _ in (set(seq_b) - set(seq_a))),
                        "removed": sorted(nm for nm, _ in (set(seq_a) - set(seq_b))),
                        "reordered": set(seq_a) == set(seq_b),
                    }
                )
            for key, ea in map_a.items():
                eb = map_b.get(key)
                if eb is None:
                    continue
                for fk in ("entry_rva", "mfunc_rva", "sfunc_rva"):
                    if ea.get(fk) and eb.get(fk):
                        self.mapping[ea[fk]] = eb[fk]
                        strong_anchors.add(ea[fk])
        self.stats["after_luna"] = len(self.mapping)

        # Seed 3: PE IAT or ELF PLT imports
        if self.is_pe:
            assert isinstance(self.raw_old, PE64Image) and isinstance(self.raw_new, PE64Image)
            iat_a = self.raw_old.iat_map()
            rev_iat_b = {spec: rva for rva, spec in self.raw_new.iat_map().items()}
            paired = 0
            for rva_a, spec in iat_a.items():
                if spec in rev_iat_b:
                    self.mapping[rva_a] = rev_iat_b[spec]
                    strong_anchors.add(rva_a)
                    paired += 1
            self.stats["import_paired"] = paired
        else:
            rev_plt_b = {nm: rva for rva, nm in self.bin_new.plt_rva_to_name.items()}
            paired = 0
            for rva_a, nm in self.bin_old.plt_rva_to_name.items():
                if nm in rev_plt_b:
                    self.mapping[rva_a] = rev_plt_b[nm]
                    strong_anchors.add(rva_a)
                    paired += 1
            self.stats["import_paired"] = paired

        # Seed 4: Cross-TU string-literal xref fingerprint & whole-.text 24B normalized function index
        # (survives MSVC / ld .obj translation-unit reordering across major engine updates!)
        for r_new in xb:
            n24, _ = normalize_code_span(self.raw_new, self.bin_new, r_new, 24)
            if len(n24) == 24:
                self._new_fn_norm24[n24].append(r_new)

        def fn_string_tuple(raw_img: Union[ELF64Image, PE64Image], bimg: BinaryImage, fn_map: Dict[int, int]) -> Dict[Tuple[str, ...], List[int]]:
            by_strs: Dict[Tuple[str, ...], List[int]] = collections.defaultdict(list)
            ro_secs = (".rdata",) if self.is_pe else (".rodata",)
            for f_start, f_end in fn_map.items():
                if f_end - f_start > 8192:
                    continue
                strs: List[str] = []
                for irva in self._slice_insn_rvas(bimg, f_start, f_end):
                    ti = self._insn_target(bimg, irva)
                    if ti and ti[0] == "RIP" and raw_img.sec_of_rva(ti[1]) in ro_secs:
                        s = raw_img.read_cstr_rva(ti[1], max_len=160)
                        if s and len(s) >= 5 and "simluaproxy" not in s:
                            strs.append(s)
                if strs:
                    by_strs[tuple(strs)].append(f_start)
            return by_strs

        strs_old = fn_string_tuple(self.raw_old, self.bin_old, self.fn_end_old)
        strs_new = fn_string_tuple(self.raw_new, self.bin_new, self.fn_end_new)
        str_paired = 0
        used_new = set(self.mapping.values())
        for st_key, old_fns in strs_old.items():
            new_fns = strs_new.get(st_key, [])
            if len(old_fns) == 1 and len(new_fns) == 1:
                fo, fn_t = old_fns[0], new_fns[0]
                if fo not in self.mapping and fn_t not in used_new:
                    self.mapping[fo] = fn_t
                    used_new.add(fn_t)
                    str_paired += 1
        # Secondary single-string xref match (survives cold error-log block reordering!)
        single_old: Dict[str, Set[int]] = collections.defaultdict(set)
        single_new: Dict[str, Set[int]] = collections.defaultdict(set)
        for st_key, old_fns in strs_old.items():
            for s in st_key:
                if len(s) >= 12:
                    single_old[s].update(old_fns)
        for st_key, new_fns in strs_new.items():
            for s in st_key:
                if len(s) >= 12:
                    single_new[s].update(new_fns)
        for s, old_set in single_old.items():
            new_set = single_new.get(s, set())
            if len(old_set) == 1 and len(new_set) == 1:
                fo, fn_t = next(iter(old_set)), next(iter(new_set))
                if fo not in self.mapping and fn_t not in used_new:
                    self.mapping[fo] = fn_t
                    used_new.add(fn_t)
                    str_paired += 1
        for fo in xa:
            if fo in self.mapping:
                continue
            n24_o, _ = normalize_code_span(self.raw_old, self.bin_old, fo, 24)
            cands = self._new_fn_norm24.get(n24_o, [])
            free_cands = [c for c in cands if c not in used_new]
            if len(cands) == 1 and len(free_cands) == 1:
                # Confirm full normalized 48B or function length matches
                n48_o, _ = normalize_code_span(self.raw_old, self.bin_old, fo, 48)
                n48_n, _ = normalize_code_span(self.raw_new, self.bin_new, free_cands[0], 48)
                if n48_o == n48_n:
                    self.mapping[fo] = free_cands[0]
                    used_new.add(free_cands[0])
                    str_paired += 1
        self.stats["cross_tu_paired"] = str_paired

        # Iterative reference-graph propagation + contiguous vtable tuple matching
        exact_code: Set[int] = set()
        harvested_mod: Set[Tuple[int, int]] = set()
        vt_sec = ".rdata" if self.is_pe else ".data.rel.ro"
        for _ in range(3):
            for _ in range(6):
                added = 0
                for r_old, r_new in list(self.mapping.items()):
                    if r_old in exact_code:
                        continue
                    if self.raw_old.sec_of_rva(r_old) != ".text" or self.raw_new.sec_of_rva(r_new) != ".text":
                        continue
                    sz_a = self.fn_end_old.get(r_old, 0) - r_old
                    if sz_a <= 0:
                        ins_a = self.bin_old.get_function_insns(r_old)
                        if ins_a:
                            last_r = ins_a[-1].rva
                            i_idx = bisect.bisect_left(self.bin_old.all_insns_sorted_rva, last_r)
                            nxt = (
                                self.bin_old.all_insns_sorted_rva[i_idx + 1]
                                if i_idx + 1 < len(self.bin_old.all_insns_sorted_rva)
                                else last_r + 8
                            )
                            sz_a = max(16, min(512, nxt - r_old))
                        else:
                            sz_a = 64
                    sz_a = min(sz_a, 4096)
                    na, refs_a = normalize_code_span(self.raw_old, self.bin_old, r_old, sz_a)
                    nb, refs_b = normalize_code_span(self.raw_new, self.bin_new, r_new, sz_a)
                    if na and na == nb and (
                        self.fn_end_old.get(r_old, 0) - r_old == self.fn_end_new.get(r_new, 0) - r_new
                    ):
                        exact_code.add(r_old)
                        for off, tgt_a in refs_a.items():
                            tgt_b = refs_b.get(off)
                            if tgt_b is not None:
                                self.ref_votes[tgt_a][tgt_b] += 1
                    elif (r_old, r_new) not in harvested_mod:
                        # Evict weak Seed-1 FDE size coincidences (e.g. two 114B fns with sim < 0.35)
                        if r_old not in strong_anchors and not self._verify_modified_fn_pair(r_old, r_new):
                            del self.mapping[r_old]
                            added += 1
                            continue
                        # Harvest references from structurally aligned modified functions!
                        self._harvest_modified_fn_refs(r_old, r_new)
                        harvested_mod.add((r_old, r_new))
                for tgt_a, cnt in list(self.ref_votes.items()):
                    best_b, votes = cnt.most_common(1)[0]
                    total = sum(cnt.values())
                    if tgt_a in self.mapping:
                        # Allow unanimous multi-caller reference votes to override a non-exact FDE size guess
                        if (
                            self.mapping[tgt_a] != best_b
                            and tgt_a not in strong_anchors
                            and tgt_a not in exact_code
                            and votes >= 2
                            and votes == total
                        ):
                            self.mapping[tgt_a] = best_b
                            self._mapped_new_len = -1
                            self._fn_align_cache.clear()
                            added += 1
                        continue
                    if votes == total or (votes >= 3 and votes * 4 >= total * 3):
                        self.mapping[tgt_a] = best_b
                        self._mapped_new_len = -1
                        added += 1
                if added == 0:
                    break
            _match_vtables_by_tuples(self.raw_old, self.raw_new, vt_sec, self.mapping)
            self._mapped_new_len = -1
        self._mapped_new_cache = set(self.mapping.values())
        self._mapped_new_len = len(self.mapping)
        self.stats["total_mapped"] = len(self.mapping)

    def is_mapped_new_rva(self, rva: int) -> bool:
        if len(self.mapping) != self._mapped_new_len:
            self._mapped_new_cache = set(self.mapping.values())
            self._mapped_new_len = len(self.mapping)
        return rva in self._mapped_new_cache

    def _insn_target(self, bimg: BinaryImage, rva: int) -> Optional[Tuple[str, int]]:
        ins = bimg.insn_by_rva.get(rva)
        if ins is None:
            return None
        op_main, _, comment = ins.op.partition("#")
        op_main = op_main.strip()
        if ins.mn in ("call", "jmp") or ins.mn.startswith("j"):
            mt = RE_HEX_TARGET.match(op_main)
            if mt:
                return ("BR", int(mt.group(1), 16) - bimg.img_base)
        if "rip" in op_main.lower() and comment:
            mc = RE_RIP_COMMENT.search(comment)
            if mc:
                return ("RIP", int(mc.group(1), 16) - bimg.img_base)
        return None

    def _structural_token(self, bimg: BinaryImage, rva: int, is_old: bool, fn_start: int, fn_end: int) -> str:
        ins = bimg.insn_by_rva[rva]
        mn = ins.mn
        op_main = ins.op.partition("#")[0].strip()
        tgt_info = self._insn_target(bimg, rva)
        if tgt_info is not None:
            kind, tgt = tgt_info
            if fn_start <= tgt < fn_end:
                return f"{mn} LOCAL_{kind}"
            if is_old:
                mapped = self.mapping.get(tgt)
                if mapped is not None:
                    return f"{mn} {kind}:0x{mapped:x}"
            elif self.is_mapped_new_rva(tgt):
                return f"{mn} {kind}:0x{tgt:x}"
            return f"{mn} {kind}_EXT"
        op_norm = RE_MEM_DISP.sub(r"\1+DISP]", op_main)
        op_norm = re.sub(r"\[rip[+-]0x[0-9a-fA-F]+\]", "[rip+DISP]", op_norm)
        if mn == "mov" and ",0x" in op_norm:
            # Normalize profiler __LINE__ constants (`mov ecx, 0x230` -> `mov ecx, IMM`)
            op_norm = RE_IMM_HEX.sub("IMM", op_norm)
        return f"{mn} {op_norm}"

    def _verify_modified_fn_pair(self, old_fn: int, new_fn: int) -> bool:
        end_a = self.fn_end_old.get(old_fn, 0)
        end_b = self.fn_end_new.get(new_fn, 0)
        if end_a <= old_fn or end_b <= new_fn or (end_a - old_fn) > 4096 or (end_b - new_fn) > 4096:
            return True
        rvas_a = self._slice_insn_rvas(self.bin_old, old_fn, end_a)
        rvas_b = self._slice_insn_rvas(self.bin_new, new_fn, end_b)
        if not rvas_a or not rvas_b:
            return True
        toks_a = [self._structural_token(self.bin_old, r, True, old_fn, end_a) for r in rvas_a]
        toks_b = [self._structural_token(self.bin_new, r, False, new_fn, end_b) for r in rvas_b]
        return difflib.SequenceMatcher(None, toks_a, toks_b, autojunk=False).ratio() >= 0.35

    def _harvest_modified_fn_refs(self, old_fn: int, new_fn: int) -> None:
        end_a = self.fn_end_old.get(old_fn, 0)
        end_b = self.fn_end_new.get(new_fn, 0)
        if end_a <= old_fn or end_b <= new_fn or (end_a - old_fn) > 4096 or (end_b - new_fn) > 4096:
            return
        rvas_a = self._slice_insn_rvas(self.bin_old, old_fn, end_a)
        rvas_b = self._slice_insn_rvas(self.bin_new, new_fn, end_b)
        if not rvas_a or not rvas_b:
            return
        toks_a = [self._structural_token(self.bin_old, r, True, old_fn, end_a) for r in rvas_a]
        toks_b = [self._structural_token(self.bin_new, r, False, new_fn, end_b) for r in rvas_b]
        sm = difflib.SequenceMatcher(None, toks_a, toks_b, autojunk=False)
        if sm.ratio() < 0.45:
            return
        for ia, ib, n in sm.get_matching_blocks():
            if n < 2 and sm.ratio() < 0.72:
                continue
            for t in range(n):
                ta = self._insn_target(self.bin_old, rvas_a[ia + t])
                tb = self._insn_target(self.bin_new, rvas_b[ib + t])
                if ta and tb and ta[0] == tb[0]:
                    if not (old_fn <= ta[1] < end_a) and not (new_fn <= tb[1] < end_b):
                        self.ref_votes[ta[1]][tb[1]] += 1

    @staticmethod
    def _slice_insn_rvas(bimg: BinaryImage, start: int, end: int) -> List[int]:
        arr = bimg.all_insns_sorted_rva
        lo = bisect.bisect_left(arr, start)
        hi = bisect.bisect_left(arr, end)
        return arr[lo:hi]

    def enclosing_old_fn(self, rva: int) -> Optional[int]:
        idx = bisect.bisect_right(self.fn_starts_old, rva) - 1
        if idx >= 0:
            fn = self.fn_starts_old[idx]
            if fn <= rva < self.fn_end_old[fn]:
                return fn
        return None

    def align_function_insns(self, old_fn: int, new_fn: int) -> Dict[int, int]:
        key = (old_fn, new_fn)
        if key in self._fn_align_cache:
            return self._fn_align_cache[key]
        end_a = self.fn_end_old.get(old_fn, old_fn + 0x400)
        end_b = self.fn_end_new.get(new_fn, new_fn + 0x400)
        rvas_a = self._slice_insn_rvas(self.bin_old, old_fn, end_a)
        rvas_b = self._slice_insn_rvas(self.bin_new, new_fn, end_b)
        insn_map: Dict[int, int] = {}
        if not rvas_a or not rvas_b:
            self._fn_align_cache[key] = insn_map
            return insn_map
        toks_a = [self._structural_token(self.bin_old, r, True, old_fn, end_a) for r in rvas_a]
        toks_b = [self._structural_token(self.bin_new, r, False, new_fn, end_b) for r in rvas_b]
        sm = difflib.SequenceMatcher(None, toks_a, toks_b, autojunk=False)
        blocks = sm.get_matching_blocks()
        for ia, ib, n in blocks:
            for t in range(n):
                insn_map[rvas_a[ia + t]] = rvas_b[ib + t]
        # Map the entry of non-empty replacement gaps (gi0 -> gj0) when bounded on both sides!
        for idx in range(len(blocks) - 1):
            i1, j1, n1 = blocks[idx]
            i2, j2, n2 = blocks[idx + 1]
            gi0, gi1 = i1 + n1, i2
            gj0, gj1 = j1 + n1, j2
            if n2 > 0 and gi1 > gi0 and gj1 > gj0:
                insn_map.setdefault(rvas_a[gi0], rvas_b[gj0])
                if (gi1 - gi0) == (gj1 - gj0):
                    for t in range(gi1 - gi0):
                        insn_map.setdefault(rvas_a[gi0 + t], rvas_b[gj0 + t])
        self._fn_align_cache[key] = insn_map
        return insn_map

    def resolve_rva(self, old_rva: int, symbol: str = "") -> ResolutionRecord:
        if old_rva == 0:
            return ResolutionRecord(symbol, self.role, 0, 0, "zero", 1.0)
        if old_rva in self.mapping:
            return ResolutionRecord(symbol, self.role, old_rva, self.mapping[old_rva], "direct", 1.0)
        if old_rva in self.ref_votes and self.ref_votes[old_rva]:
            best, cnt = self.ref_votes[old_rva].most_common(1)[0]
            tot = sum(self.ref_votes[old_rva].values())
            conf = cnt / max(1, tot)
            if conf >= 0.75:
                return ResolutionRecord(symbol, self.role, old_rva, best, f"ref_vote({cnt}/{tot})", conf)

        sec = self.raw_old.sec_of_rva(old_rva)
        if sec == ".text":
            parent_old = self.enclosing_old_fn(old_rva)
            if parent_old is not None and parent_old != old_rva:
                parent_new = self.mapping.get(parent_old)
                if parent_new is None:
                    prec = self.resolve_rva(parent_old, f"{symbol}$parent")
                    if prec.confidence >= 0.85:
                        parent_new = prec.new_rva
                        self.mapping[parent_old] = parent_new
            else:
                parent_new = None
            if parent_old is not None and parent_new is not None:
                # 1. Byte-identical normalized offset inside unchanged parent function
                cand = parent_new + (old_rva - parent_old)
                na, _ = normalize_code_span(self.raw_old, self.bin_old, old_rva, 16)
                nb, _ = normalize_code_span(self.raw_new, self.bin_new, cand, 16)
                if na and na == nb and (
                    self.fn_end_old.get(parent_old, 0) - parent_old
                    == self.fn_end_new.get(parent_new, 0) - parent_new
                ):
                    return ResolutionRecord(symbol, self.role, old_rva, cand, f"rel_fn_exact(0x{parent_old:x})", 0.99)
                # 2. Structural instruction-sequence alignment inside modified parent function!
                imap = self.align_function_insns(parent_old, parent_new)
                aligned_new = imap.get(old_rva)
                old_ti = self._insn_target(self.bin_old, old_rva)
                if old_ti is not None and old_ti[0] == "BR" and old_ti[1] in self.mapping:
                    exp_tgt = self.mapping[old_ti[1]]
                    if aligned_new is None or self._insn_target(self.bin_new, aligned_new) != ("BR", exp_tgt):
                        old_mn = self.bin_old.insn_by_rva[old_rva].mn
                        p_end_new = self.fn_end_new.get(parent_new, parent_new + 0x800)
                        callee_sites = [
                            rb
                            for rb in self._slice_insn_rvas(self.bin_new, parent_new, p_end_new)
                            if self.bin_new.insn_by_rva[rb].mn == old_mn
                            and self._insn_target(self.bin_new, rb) == ("BR", exp_tgt)
                        ]
                        if len(callee_sites) == 1:
                            return ResolutionRecord(
                                symbol,
                                self.role,
                                old_rva,
                                callee_sites[0],
                                f"mid_fn_callee_exact(0x{parent_old:x}->0x{exp_tgt:x})",
                                0.98,
                            )
                        if len(callee_sites) > 1:
                            old_span = max(1, self.fn_end_old.get(parent_old, old_rva + 1) - parent_old)
                            new_span = max(1, p_end_new - parent_new)
                            old_rel = (old_rva - parent_old) / old_span
                            best_rb = min(callee_sites, key=lambda rb: abs(((rb - parent_new) / new_span) - old_rel))
                            return ResolutionRecord(
                                symbol,
                                self.role,
                                old_rva,
                                best_rb,
                                f"mid_fn_callee_rel(0x{parent_old:x}->0x{exp_tgt:x})",
                                0.96,
                            )
                if aligned_new is not None:
                    return ResolutionRecord(
                        symbol, self.role, old_rva, aligned_new, f"mid_fn_aligned(0x{parent_old:x})", 0.95
                    )

            # 3. Relative to nearest anchored neighbor function if byte-normalized 24B span matches
            idx = bisect.bisect_right(self.fn_starts_old, old_rva) - 1
            for k in (idx, idx - 1, idx + 1, idx - 2, idx + 2):
                if 0 <= k < len(self.fn_starts_old) and self.fn_starts_old[k] in self.mapping:
                    base_old = self.fn_starts_old[k]
                    cand = self.mapping[base_old] + (old_rva - base_old)
                    na, _ = normalize_code_span(self.raw_old, self.bin_old, old_rva, 24)
                    nb, _ = normalize_code_span(self.raw_new, self.bin_new, cand, 24)
                    if na and na == nb:
                        return ResolutionRecord(symbol, self.role, old_rva, cand, f"rel_neighbor(0x{base_old:x})", 0.94)

            # 4. Unique normalized instruction window near local delta
            est_delta = 0
            for j in range(max(0, idx - 25), min(len(self.fn_starts_old), idx + 26)):
                if self.fn_starts_old[j] in self.mapping:
                    est_delta = self.mapping[self.fn_starts_old[j]] - self.fn_starts_old[j]
                    break
            for win_sz in (48, 32, 24, 16):
                na, _ = normalize_code_span(self.raw_old, self.bin_old, old_rva, win_sz)
                if not na:
                    continue
                p2 = self.raw_old.read_rva(old_rva, 2)
                hits = []
                for delta in range(est_delta - 0x2000, est_delta + 0x2001):
                    cand = old_rva + delta
                    if self.raw_new.read_rva(cand, 2) == p2:
                        nb, _ = normalize_code_span(self.raw_new, self.bin_new, cand, win_sz)
                        if nb == na:
                            hits.append(cand)
                if len(hits) == 1:
                    return ResolutionRecord(symbol, self.role, old_rva, hits[0], f"window_unique_{win_sz}b", 0.90)

            # 5. Global cross-TU function-start fallback for reordered translation units
            n24, _ = normalize_code_span(self.raw_old, self.bin_old, old_rva, 24)
            g_cands = self._new_fn_norm24.get(n24, [])
            if len(g_cands) == 1:
                return ResolutionRecord(symbol, self.role, old_rva, g_cands[0], "global_fn_unique_24b", 0.89)

            return ResolutionRecord(symbol, self.role, old_rva, old_rva + est_delta, "UNRESOLVED_TEXT", 0.0)

        # Non-.text sections (.rodata, .rdata, .data.rel.ro, .data, .bss)
        if sec in (".rodata", ".rdata"):
            cstr = self.raw_old.read_cstr_rva(old_rva, max_len=256)
            if cstr and len(cstr) >= 4:
                va_r, _, roff_r, rsz_r = self.raw_new.sec_map[sec]
                buf_r = self.raw_new.data[roff_r : roff_r + rsz_r]
                needle_s = cstr.encode("ascii") + b"\x00"
                # Prefer null-preceded full C-string match if old_rva was null-preceded
                prev_b = self.raw_old.read_rva(old_rva - 1, 1) if old_rva > 0 else b"\x00"
                if prev_b == b"\x00":
                    p1 = buf_r.find(b"\x00" + needle_s)
                    if p1 >= 0 and buf_r.find(b"\x00" + needle_s, p1 + 1) < 0:
                        return ResolutionRecord(symbol, self.role, old_rva, va_r + p1 + 1, "rodata_cstr_exact", 0.98)
            for nbytes in (32, 24, 16):
                needle = self.raw_old.read_rva(old_rva, nbytes)
                if not needle:
                    continue
                va_r, _, roff_r, rsz_r = self.raw_new.sec_map[sec]
                buf_r = self.raw_new.data[roff_r : roff_r + rsz_r]
                p1 = buf_r.find(needle)
                if p1 >= 0 and buf_r.find(needle, p1 + 1) < 0:
                    return ResolutionRecord(symbol, self.role, old_rva, va_r + p1, f"rodata_unique_{nbytes}b", 0.95)

        same_sec = sorted(
            (k, v)
            for k, v in self.mapping.items()
            if self.raw_old.sec_of_rva(k) == sec and self.raw_new.sec_of_rva(v) == sec
        )
        if same_sec:
            keys = [k for k, _ in same_sec]
            pos = bisect.bisect_right(keys, old_rva) - 1
            nb_deltas = {same_sec[j][1] - same_sec[j][0] for j in (pos, pos + 1) if 0 <= j < len(same_sec)}
            if len(nb_deltas) == 1:
                dlt = next(iter(nb_deltas))
                return ResolutionRecord(
                    symbol, self.role, old_rva, old_rva + dlt, f"sec_bracketed({sec},{dlt:+#x})", 0.88
                )
        return ResolutionRecord(symbol, self.role, old_rva, old_rva, f"UNRESOLVED({sec})", 0.0)


def derive_linux_structural_rvas(
    lin_img: ELF64Image,
    rva_map: Dict[str, int],
    comp_anchors: Dict[int, int],
    vslot_get_type: int = 0x38,
    vslot_on_added: int = 0x90,
    excluded_type_id: int = 0xD74DAE38,
    bin_lin: Optional[BinaryImage] = None,
) -> Tuple[Dict[str, Tuple[int, str]], Optional[int]]:
    """
    Re-derive table-driven / vtable-slot function RVAs structurally from resolved vtable bases
    so dtor0 vs vtbl[1] deleting dtor1 (and NetVar / Bullet vtable slots) can never diverge.
    Also discovers cUITransform::OnAddedToEntity (TypeID 0xd74dae38) for Check C allowlist.
    """
    overrides: Dict[str, Tuple[int, str]] = {}

    for k, v in list(rva_map.items()):
        if k.startswith("DST_OFF_COMP_PROXY_VTBL_"):
            suf = k[len("DST_OFF_COMP_PROXY_VTBL_") :]
            dk = f"DST_OFF_COMP_PROXY_DTOR1_{suf}"
            fn = lin_img.read_ptr_rva(v + 0x08)
            if dk in rva_map and fn and lin_img.sec_of_rva(fn) == ".text":
                overrides[dk] = (fn, f"vtable_slot({k}+0x8)")
        elif k.startswith("DST_OFF_NV_VTBL_"):
            suf = k[len("DST_OFF_NV_VTBL_") :]
            slot_specs = [
                (0x00, f"DST_OFF_NV_DTOR0_{suf}"),
                (0x08, f"DST_OFF_NV_DTOR1_{suf}"),
                (0x18, f"DST_OFF_NV_DESER_{suf}"),
                (0x38, f"DST_OFF_NV_SL_{suf}"),
                (0x40, f"DST_OFF_NV_SET_{suf}"),
            ]
            for off, pk in slot_specs:
                fn = lin_img.read_ptr_rva(v + off)
                if pk in rva_map and fn and lin_img.sec_of_rva(fn) == ".text":
                    overrides[pk] = (fn, f"vtable_slot({k}+0x{off:x})")

    explicit_slots = [
        ("DST_OFF_TMOTION_VTBL", 0x08, "DST_OFF_TMOTION_DEL_DTOR"),
        ("DST_OFF_BT_CC_VTBL", 0x10, "DST_OFF_BT_CC_PROCESS"),
        ("DST_OFF_BT_PRED_UNCON_SLOT", 0x00, "DST_OFF_BT_PRED_UNCON_FN"),
        ("DST_OFF_BT_SOLVER_VTBL", 0x48, "DST_OFF_BT_SOLVER_FINISH"),
        ("DST_OFF_BT_SOLVER_VTBL", 0x58, "DST_OFF_BT_SOLVER_SETUP"),
        ("DST_OFF_BT_SOLVER_VTBL", 0x60, "DST_OFF_BT_SOLVER_ITERS"),
    ]
    for base_k, off, dst_k in explicit_slots:
        if base_k in rva_map and dst_k in rva_map:
            fn = lin_img.read_ptr_rva(rva_map[base_k] + off)
            if fn and lin_img.sec_of_rva(fn) == ".text":
                overrides[dst_k] = (fn, f"vtable_slot({base_k}+0x{off:x})")

    # Derive duplicate-NetVar logger symbols from cNetVar::cNetVar when contract is active
    nv_ctor = rva_map.get("DST_OFF_NETVAR_CTOR", 0)
    if nv_ctor and bin_lin is not None:
        nv_insns = bin_lin.fn_insns.get(nv_ctor, [])
        for idx, ins in enumerate(nv_insns):
            op_main, _, comment = ins.op.partition("#")
            if "rip" in op_main.lower() and comment:
                mc = RE_RIP_COMMENT.search(comment)
                if mc:
                    cand_str_rva = int(mc.group(1), 16) - bin_lin.img_base
                    if lin_img.sec_of_rva(cand_str_rva) == ".rodata":
                        s = lin_img.read_cstr_rva(cand_str_rva, max_len=128) or ""
                        if s.startswith("[Net] duplicate lua network variable"):
                            glogger_rva = 0
                            for prev in reversed(nv_insns[max(0, idx - 12) : idx]):
                                pm, _, pc = prev.op.partition("#")
                                if prev.mn == "mov" and "rip" in pm.lower() and pc:
                                    mg = RE_RIP_COMMENT.search(pc)
                                    if mg:
                                        glogger_rva = int(mg.group(1), 16) - bin_lin.img_base
                                        break
                            clogger_rva = 0
                            for nxt in nv_insns[idx + 1 : idx + 8]:
                                if nxt.mn == "call":
                                    mt = RE_HEX_TARGET.match(nxt.op.partition("#")[0].strip())
                                    if mt:
                                        clogger_rva = int(mt.group(1), 16) - bin_lin.img_base
                                        break
                            if glogger_rva and clogger_rva:
                                overrides["DST_OFF_GLOGGER_PTR"] = (
                                    glogger_rva,
                                    "netvar_ctor_dup_log(glogger_ptr)",
                                )
                                overrides["DST_OFF_CLOGGER_LOG"] = (
                                    clogger_rva,
                                    "netvar_ctor_dup_log(clogger_log)",
                                )
                                overrides["DST_OFF_STR_DUP_NETVAR_FMT"] = (
                                    cand_str_rva,
                                    "netvar_ctor_dup_log(dup_netvar_fmt)",
                                )
                            break

    # Derive cNetSmallArray<uint8_t> intermediate base vtable from net_smallbytearray::~net_smallbytearray
    sba_dtor1 = overrides.get(
        "DST_OFF_NV_DTOR1_SMALLBYTEARRAY",
        (rva_map.get("DST_OFF_NV_DTOR1_SMALLBYTEARRAY", 0), ""),
    )[0]
    if sba_dtor1:
        b11 = lin_img.read_rva(sba_dtor1, 11)
        if b11 and len(b11) == 11 and b11[:7] == b"\xf3\x0f\x1e\xfa\x48\x8d\x05":
            base_vt = sba_dtor1 + 11 + struct.unpack_from("<i", b11, 7)[0]
            if lin_img.sec_of_rva(base_vt) == ".data.rel.ro":
                overrides["DST_OFF_NV_SMALLARRAY_BASE_VTBL"] = (
                    base_vt,
                    "dtor1_rip_lea(DST_OFF_NV_DTOR1_SMALLBYTEARRAY)",
                )

    # Derive ClearNetVarOwners -> ClearNetVarDirtyQueue tail-jump site on instruction boundaries
    cnv_fn = rva_map.get("DST_OFF_ENT_CLEAR_NV_OWNERS", 0)
    cdq_fn = rva_map.get("DST_OFF_NV_CLEAR_DIRTY_QUEUE", 0)
    if cnv_fn and cdq_fn:
        tail_sites: List[int] = []
        if bin_lin is not None:
            for site, tgt, kind in bin_lin.cg_direct.get(cnv_fn, []):
                if kind == "tail_jmp" and tgt == cdq_fn:
                    tail_sites.append(site)
        else:
            raw_cnv = lin_img.read_rva(cnv_fn, 160) or b""
            for off in range(max(0, len(raw_cnv) - 5)):
                if raw_cnv[off] == 0xE9:
                    disp = struct.unpack_from("<i", raw_cnv, off + 1)[0]
                    if cnv_fn + off + 5 + disp == cdq_fn:
                        tail_sites.append(cnv_fn + off)
        if len(tail_sites) == 1:
            overrides["DST_OFF_ENT_CLEAR_NV_OWNERS_TAIL"] = (
                tail_sites[0],
                "tail_jmp(DST_OFF_ENT_CLEAR_NV_OWNERS->DST_OFF_NV_CLEAR_DIRTY_QUEUE)",
            )

    # Discover cUITransform::OnAddedToEntity (TypeID 0xd74dae38) from component vtables
    ui_on_added: Optional[int] = None
    cand_vtbls: Set[int] = set()
    for addr, val in lin_img.rel_map.items():
        for slot_off, anchor_fn in comp_anchors.items():
            if val == anchor_fn:
                cand_vtbls.add(addr - slot_off)
    for vbase in sorted(cand_vtbls):
        gt_fn = lin_img.rel_map.get(vbase + vslot_get_type, 0)
        gt_bytes = lin_img.read_rva(gt_fn, 10) if gt_fn else None
        if gt_bytes and len(gt_bytes) >= 9 and gt_bytes[:5] == b"\xf3\x0f\x1e\xfa\xe9":
            gt_fn = gt_fn + 9 + struct.unpack_from("<i", gt_bytes, 5)[0]
            gt_bytes = lin_img.read_rva(gt_fn, 10)
        if gt_bytes and len(gt_bytes) >= 10 and gt_bytes[:5] == b"\xf3\x0f\x1e\xfa\xb8":
            tid = struct.unpack_from("<I", gt_bytes, 5)[0]
            if tid == excluded_type_id:
                cand_fn = lin_img.rel_map.get(vbase + vslot_on_added, 0)
                if cand_fn and lin_img.sec_of_rva(cand_fn) == ".text":
                    ui_on_added = cand_fn
                    break

    return overrides, ui_on_added


_WIN64_MOTION_GET_WT_SIG = bytes.fromhex(
    "0f284110660f7f020f284920660f7f4a100f284130660f7f42200f284940660f7f4a30c3"
)


def derive_win64_phys_motion_vtbl(pe_img: PE64Image, threaded_flag_rva: int) -> Optional[int]:
    """
    Structurally locate the 3-slot `cPhysicsComponent` btMotionState `.rdata` vtable
    (`[dtor, getWorldTransform, setWorldTransform]`), anchored by its 36B SSE2
    `getWorldTransform` body and `setWorldTransform`'s RIP-relative check of
    `bullet.phys_threaded_flag`.
    """
    if ".text" not in pe_img.sec_map or ".rdata" not in pe_img.sec_map or not threaded_flag_rva:
        return None
    va_t, _, off_t, sz_t = pe_img.sec_map[".text"]
    va_r, _, off_r, sz_r = pe_img.sec_map[".rdata"]
    text = pe_img.data[off_t : off_t + sz_t]
    rdata = pe_img.data[off_r : off_r + sz_r]

    slot1_vas: Set[int] = set()
    pos = 0
    while True:
        idx = text.find(_WIN64_MOTION_GET_WT_SIG, pos)
        if idx < 0:
            break
        slot1_vas.add(pe_img.img_base + va_t + idx)
        pos = idx + 1
    if not slot1_vas:
        return None

    cands: List[int] = []
    for off in range(0, len(rdata) - 23, 8):
        s0, s1, s2 = struct.unpack_from("<3Q", rdata, off)
        if s1 not in slot1_vas:
            continue
        r0, r2 = s0 - pe_img.img_base, s2 - pe_img.img_base
        if pe_img.sec_of_rva(r0) != ".text" or pe_img.sec_of_rva(r2) != ".text":
            continue
        b2 = pe_img.read_rva(r2, 64) or b""
        for i in range(len(b2) - 7):
            if b2[i] == 0x80 and b2[i + 1] == 0x3D and b2[i + 6] == 0x00:
                disp = struct.unpack_from("<i", b2, i + 2)[0]
                if r2 + i + 7 + disp == threaded_flag_rva:
                    cands.append(va_r + off)
                    break
    return cands[0] if len(cands) == 1 else None


def chunk_owner_rva(bimg: BinaryImage, rva: int) -> Optional[int]:
    """Return the `.pdata` / `.eh_frame` enclosing root function RVA for `rva`, or None."""
    if not rva:
        return None
    idx = bisect.bisect_right(bimg.chunk_starts, rva) - 1
    if idx >= 0:
        cs, ce, root = bimg.chunks[idx]
        if cs <= rva < ce:
            return root
    return None


def derive_win64_query_vis_call(
    bimg: BinaryImage,
    query_rva: int,
    vis_rva: int,
) -> Optional[int]:
    """
    Structurally locate the unique direct `call rel32` site inside `.pdata`-bounded
    `query_rva` targeting `vis_rva` (zero hardcoded call-site displacement).
    """
    if not query_rva or not vis_rva:
        return None
    hits = [
        site
        for site, tgt, kind in bimg.cg_direct.get(query_rva, [])
        if kind == "call" and tgt == vis_rva
    ]
    return hits[0] if len(hits) == 1 else None


def derive_win64_build_and_proc_islands(
    pe_img: PE64Image,
    bimg: BinaryImage,
    ddw_vtable_rva: int,
) -> Optional[int]:
    """
    Structurally locate `btSimulationIslandManager::buildAndProcessIslands` inside
    `.pdata`-bounded `ddw_vtable[25]` (`solveConstraints`), where `rcx` is loaded from
    `[rsi+<m_islandManager>]` and `r8` receives `this` (`rsi`).
    """
    if not ddw_vtable_rva:
        return None
    sc_rva = pe_img.read_ptr_rva(ddw_vtable_rva + 25 * 8)
    if not sc_rva or pe_img.sec_of_rva(sc_rva) != ".text":
        return None
    insns = bimg.fn_insns.get(sc_rva, [])
    rva_to_idx = {ins.rva: idx for idx, ins in enumerate(insns)}
    cands: List[int] = []
    for site, tgt, kind in bimg.cg_direct.get(sc_rva, []):
        if kind != "call":
            continue
        idx = rva_to_idx.get(site, -1)
        if idx < 2:
            continue
        window = [insns[j] for j in range(max(0, idx - 4), idx)]
        has_r8_rsi = any(w.mn == "mov" and re.match(r"^r8,\s*rsi\b", w.op) for w in window)
        has_rcx_rsi = any(w.mn == "mov" and re.match(r"^rcx,\s*QWORD PTR \[rsi\+0x", w.op) for w in window)
        if has_r8_rsi and has_rcx_rsi:
            cands.append(tgt)
    return cands[0] if len(cands) == 1 else None


def derive_win64_client_fps_rvas(
    bimg: BinaryImage,
    sim_frame_step_rva: int,
    fn_snd_play1_rva: int,
    fn_snd_play2_rva: int,
) -> Dict[str, int]:
    """
    Structurally derive Win64 Client FPS/audio target function RVAs from `.pdata`
    function bounds and Win64 x64 ABI call-graph edges:
      - `sim_update`: enclosing `.pdata` root function of `sim_frame_step`.
      - `play_sound_local1`: unique callee of `fn_snd_play1` receiving float `volume` in `xmm3`.
      - `play_sound_local2`: unique callee of `fn_snd_play2` receiving float `volume` in `xmm3`.
    """
    out: Dict[str, int] = {}
    sim_upd = chunk_owner_rva(bimg, sim_frame_step_rva)
    if sim_upd:
        out["sim_update"] = sim_upd

    for caller_rva, out_key in (
        (fn_snd_play1_rva, "play_sound_local1"),
        (fn_snd_play2_rva, "play_sound_local2"),
    ):
        if not caller_rva:
            continue
        insns = bimg.fn_insns.get(caller_rva, [])
        rva_to_idx = {ins.rva: idx for idx, ins in enumerate(insns)}
        cands: List[int] = []
        for site, tgt, kind in bimg.cg_direct.get(caller_rva, []):
            if kind != "call":
                continue
            idx = rva_to_idx.get(site, -1)
            if idx < 0:
                continue
            prev_ops = [insns[j].op for j in range(max(0, idx - 6), idx)]
            if any("xmm3" in op for op in prev_ops):
                cands.append(tgt)
        if len(cands) == 1:
            out[out_key] = cands[0]
    return out


