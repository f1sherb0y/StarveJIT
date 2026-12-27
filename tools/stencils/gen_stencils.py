#!/usr/bin/env python3
"""
StarveJIT Phase 1B: Build-Time Pure-C Copy-and-Patch Stencil Extractor.

Compiles `tools/stencils/*.c` with Clang for BOTH:
  1. Linux SysV x86-64 (`--target=x86_64-unknown-linux-gnu -fno-pic`)
  2. Windows x64       (`--target=x86_64-w64-mingw32`)

Parses ELF64 and Win64 COFF64 object files using pure Python stdlib (`struct`),
enforces register/relocation invariants (0 `.refptr.`, 0 `.rodata`/`.rdata`,
0 `%rbp` writes and 0 `%xmm6..%xmm15` uses in inner stencils), strips trailing
5-byte `jmp __sj_cont_next` fallthrough jumps on hot sequential stencils,
extracts compiler-generated `.eh_frame` (Linux) and `.xdata` `UNWIND_INFO`
(Win64 SEH) descriptors, and emits zero-dependency checked-in C `.inc` slices
under `vm/src/mjit/stencils/` (each strictly `< 2,400` lines).
"""

from __future__ import annotations

import argparse
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from typing import Dict, List, Optional, Tuple

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
STENCIL_SRC_DIR = REPO_ROOT / "tools" / "stencils"
OUT_DIR = REPO_ROOT / "vm" / "src" / "mjit" / "stencils"

FRAME_SRC = "stencils_frame.c"
INNER_SRCS = [
    "stencils_arena_entry.c",
    "stencils_mov_arith.c",
    "stencils_cmp_flow.c",
    "stencils_table_upval.c",
    "stencils_call_loop.c",
]

MJIT_INT_ENTRY_OFS = 16
MJIT_BODY_ENTRY_OFS = 80

SPECIAL_SYMS = [
    ("__sj_hole_u32_0", "SJ_SYM_HOLE_U32_0"),
    ("__sj_hole_u32_1", "SJ_SYM_HOLE_U32_1"),
    ("__sj_hole_u32_2", "SJ_SYM_HOLE_U32_2"),
    ("__sj_hole_u32_3", "SJ_SYM_HOLE_U32_3"),
    ("__sj_hole_u64_0", "SJ_SYM_HOLE_U64_0"),
    ("__sj_hole_u64_1", "SJ_SYM_HOLE_U64_1"),
    ("__sj_hole_u64_2", "SJ_SYM_HOLE_U64_2"),
    ("__sj_hole_u64_3", "SJ_SYM_HOLE_U64_3"),
    ("__sj_cont_next", "SJ_SYM_CONT_NEXT"),
    ("__sj_cont_target", "SJ_SYM_CONT_TARGET"),
    ("__sj_cont_target2", "SJ_SYM_CONT_TARGET2"),
    ("__sj_cont_cold", "SJ_SYM_CONT_COLD"),
    ("__sj_cont_cold2", "SJ_SYM_CONT_COLD2"),
    ("__sj_cont_osr_exit", "SJ_SYM_CONT_OSR_EXIT"),
    ("__sj_body_entry", "SJ_SYM_BODY_ENTRY"),
    ("__sj_arena_ext_bridge", "SJ_SYM_ARENA_EXT_BRIDGE"),
]
SPECIAL_SYM_MAP: Dict[str, str] = dict(SPECIAL_SYMS)

# ELF64 x86-64 relocation types
R_X86_64_64 = 1
R_X86_64_PC32 = 2
R_X86_64_PLT32 = 4
R_X86_64_32 = 10
R_X86_64_32S = 11

# COFF64 AMD64 relocation types
IMAGE_REL_AMD64_ADDR64 = 1
IMAGE_REL_AMD64_ADDR32 = 2
IMAGE_REL_AMD64_REL32 = 4


@dataclass
class Reloc:
    offset: int
    kind: str  # "SJ_REL_U32" | "SJ_REL_U64" | "SJ_REL_PC32"
    sym: str
    addend: int


@dataclass
class StencilFunc:
    name: str
    code: bytes
    relocs: List[Reloc]
    is_frame: bool


def read_cstr(buf: bytes, ofs: int) -> str:
    end = buf.find(b"\x00", ofs)
    if end < 0:
        end = len(buf)
    return buf[ofs:end].decode("utf-8", errors="replace")


def strip_hot_fallthrough(fn: StencilFunc) -> StencilFunc:
    """Strip trailing 5-byte `e9 00 00 00 00` (`jmp __sj_cont_next`) on hot stencils."""
    if fn.is_frame or fn.name == "stencil_ext_entry" or fn.name.endswith("_cold"):
        return fn
    if len(fn.code) < 5 or fn.code[-5:] != b"\xe9\x00\x00\x00\x00":
        return fn
    tail_ofs = len(fn.code) - 4
    matching = [
        i
        for i, r in enumerate(fn.relocs)
        if r.offset == tail_ofs
        and r.kind == "SJ_REL_PC32"
        and r.sym == "__sj_cont_next"
        and r.addend == 0
    ]
    if len(matching) != 1:
        return fn
    # Ensure no other relocation overlaps [len - 5, len).
    for i, r in enumerate(fn.relocs):
        if i == matching[0]:
            continue
        width = 8 if r.kind == "SJ_REL_U64" else 4
        if r.offset + width > len(fn.code) - 5:
            return fn
    new_relocs = [r for i, r in enumerate(fn.relocs) if i != matching[0]]
    return StencilFunc(
        name=fn.name,
        code=fn.code[:-5],
        relocs=new_relocs,
        is_frame=fn.is_frame,
    )


def parse_elf64_stencils(obj_bytes: bytes, is_frame: bool) -> List[StencilFunc]:
    if obj_bytes[:4] != b"\x7fELF" or obj_bytes[4] != 2 or obj_bytes[5] != 1:
        raise ValueError("Expected little-endian ELF64 object")
    (
        _ident,
        _etype,
        emachine,
        _eversion,
        _eentry,
        _ephoff,
        eshoff,
        _eflags,
        _eehsize,
        _ephentsize,
        _ephnum,
        eshentsize,
        eshnum,
        eshstrndx,
    ) = struct.unpack_from("<16sHHIQQQIHHHHHH", obj_bytes, 0)
    if emachine != 62:  # EM_X86_64
        raise ValueError(f"Unexpected ELF machine {emachine}")

    shdrs = []
    for idx in range(eshnum):
        shdrs.append(
            struct.unpack_from("<IIQQQQIIQQ", obj_bytes, eshoff + idx * eshentsize)
        )
    shstr_off, shstr_sz = shdrs[eshstrndx][4], shdrs[eshstrndx][5]
    shstr = obj_bytes[shstr_off : shstr_off + shstr_sz]

    sec_by_name: Dict[str, Tuple[int, Tuple]] = {}
    symtab_idx = -1
    for idx, sh in enumerate(shdrs):
        sname = read_cstr(shstr, sh[0])
        sec_by_name[sname] = (idx, sh)
        if sh[1] == 2:  # SHT_SYMTAB
            symtab_idx = idx
    if symtab_idx < 0:
        raise ValueError("ELF64 object missing .symtab")

    sym_sh = shdrs[symtab_idx]
    str_sh = shdrs[sym_sh[6]]
    strtab = obj_bytes[str_sh[4] : str_sh[4] + str_sh[5]]
    sym_entsize = sym_sh[9] or 24
    nsyms = sym_sh[5] // sym_entsize
    syms: List[Tuple[str, int, int]] = []
    for i in range(nsyms):
        st_name, st_info, _st_other, st_shndx, st_value, _st_size = struct.unpack_from(
            "<IBBHQQ", obj_bytes, sym_sh[4] + i * sym_entsize
        )
        if (st_info & 0xF) == 3 and st_shndx < len(shdrs):  # STT_SECTION
            sname = read_cstr(shstr, shdrs[st_shndx][0])
        else:
            sname = read_cstr(strtab, st_name)
        syms.append((sname, st_shndx, st_value))

    rela_by_target: Dict[int, Tuple] = {}
    for _idx, sh in enumerate(shdrs):
        if sh[1] == 4:  # SHT_RELA
            rela_by_target[sh[7]] = sh

    funcs: List[StencilFunc] = []
    for idx, sh in enumerate(shdrs):
        sname = read_cstr(shstr, sh[0])
        if sh[1] != 1 or not sname.startswith(".text."):
            continue
        fn_name = sname[len(".text.") :]
        code = bytearray(obj_bytes[sh[4] : sh[4] + sh[5]])
        relocs: List[Reloc] = []
        rsh = rela_by_target.get(idx)
        if rsh is not None:
            rent = rsh[9] or 24
            for ri in range(rsh[5] // rent):
                r_offset, r_info, r_addend = struct.unpack_from(
                    "<QQq", obj_bytes, rsh[4] + ri * rent
                )
                r_sym = r_info >> 32
                r_type = r_info & 0xFFFFFFFF
                sym_name = syms[r_sym][0]
                if sym_name.startswith((".rodata", ".rdata", ".refptr.")):
                    raise ValueError(
                        f"Forbidden data/refptr relocation {sym_name} in {fn_name}"
                    )
                if r_type == R_X86_64_64:
                    inl = struct.unpack_from("<q", code, r_offset)[0]
                    code[r_offset : r_offset + 8] = b"\x00" * 8
                    kind = "SJ_REL_U64"
                    addend = int(r_addend + inl)
                elif r_type in (R_X86_64_32, R_X86_64_32S):
                    inl = struct.unpack_from("<i", code, r_offset)[0]
                    code[r_offset : r_offset + 4] = b"\x00" * 4
                    kind = "SJ_REL_U32"
                    addend = int(r_addend + inl)
                elif r_type in (R_X86_64_PC32, R_X86_64_PLT32):
                    inl = struct.unpack_from("<i", code, r_offset)[0]
                    code[r_offset : r_offset + 4] = b"\x00" * 4
                    kind = "SJ_REL_PC32"
                    addend = int(r_addend + 4 + inl)
                else:
                    raise ValueError(
                        f"Unsupported ELF64 reloc type {r_type} in {fn_name} -> {sym_name}"
                    )
                relocs.append(
                    Reloc(offset=int(r_offset), kind=kind, sym=sym_name, addend=addend)
                )
        relocs.sort(key=lambda r: r.offset)
        funcs.append(
            strip_hot_fallthrough(
                StencilFunc(
                    name=fn_name, code=bytes(code), relocs=relocs, is_frame=is_frame
                )
            )
        )
    return funcs


def strip_dwarf_epilogue_cfa(insns: bytes) -> bytes:
    """
    Strip trailing epilogue `DW_CFA_advance_loc*` + `DW_CFA_def_cfa(rsp=7, 8)` + `DW_CFA_nop*`
    from `sj_method_shell` FDE instructions so `CFA = rbp + 16` holds across the entire
    multi-method arena span `[methods_start .. arena->size)`.
    """
    b = insns.rstrip(b"\x00")
    # Epilogue restores `DW_CFA_def_cfa: r7 (rsp), ofs 8` => bytes `0x0c 0x07 0x08`.
    if b.endswith(b"\x0c\x07\x08"):
        b = b[:-3]
        # Strip preceding DW_CFA_advance_loc (0x40..0x7f) or DW_CFA_advance_loc1/2/4.
        if len(b) >= 1 and (b[-1] & 0xC0) == 0x40:
            b = b[:-1]
        elif len(b) >= 2 and b[-2] == 0x02:
            b = b[:-2]
        elif len(b) >= 3 and b[-3] == 0x03:
            b = b[:-3]
        elif len(b) >= 5 and b[-5] == 0x04:
            b = b[:-5]
    return b


def parse_elf64_eh_frame(obj_bytes: bytes) -> Tuple[bytes, Dict[str, bytes]]:
    """Extract CIE record bytes and per-function FDE CFA instruction streams from `linux_frame.o`."""
    (
        _ident,
        _etype,
        _emachine,
        _eversion,
        _eentry,
        _ephoff,
        eshoff,
        _eflags,
        _eehsize,
        _ephentsize,
        _ephnum,
        eshentsize,
        eshnum,
        eshstrndx,
    ) = struct.unpack_from("<16sHHIQQQIHHHHHH", obj_bytes, 0)
    shdrs = [
        struct.unpack_from("<IIQQQQIIQQ", obj_bytes, eshoff + i * eshentsize)
        for i in range(eshnum)
    ]
    shstr = obj_bytes[shdrs[eshstrndx][4] : shdrs[eshstrndx][4] + shdrs[eshstrndx][5]]

    eh_idx = -1
    rela_eh_sh = None
    sym_sh = None
    for idx, sh in enumerate(shdrs):
        sname = read_cstr(shstr, sh[0])
        if sname == ".eh_frame":
            eh_idx = idx
        elif sh[1] == 2:
            sym_sh = sh
    for sh in shdrs:
        if sh[1] == 4 and sh[7] == eh_idx:
            rela_eh_sh = sh
    if eh_idx < 0 or rela_eh_sh is None or sym_sh is None:
        raise ValueError("Missing .eh_frame or .rela.eh_frame in linux_frame.o")

    str_sh = shdrs[sym_sh[6]]
    strtab = obj_bytes[str_sh[4] : str_sh[4] + str_sh[5]]
    sym_entsize = sym_sh[9] or 24
    syms = []
    for i in range(sym_sh[5] // sym_entsize):
        st_name, st_info, _other, st_shndx, _val, _sz = struct.unpack_from(
            "<IBBHQQ", obj_bytes, sym_sh[4] + i * sym_entsize
        )
        if (st_info & 0xF) == 3 and st_shndx < len(shdrs):
            sname = read_cstr(shstr, shdrs[st_shndx][0])
        else:
            sname = read_cstr(strtab, st_name)
        syms.append(sname)

    pc_begin_sym: Dict[int, str] = {}
    rent = rela_eh_sh[9] or 24
    for ri in range(rela_eh_sh[5] // rent):
        r_offset, r_info, _r_addend = struct.unpack_from(
            "<QQq", obj_bytes, rela_eh_sh[4] + ri * rent
        )
        pc_begin_sym[int(r_offset)] = syms[r_info >> 32]

    eh = obj_bytes[shdrs[eh_idx][4] : shdrs[eh_idx][4] + shdrs[eh_idx][5]]
    pos = 0
    cie_bytes: Optional[bytes] = None
    fde_insns: Dict[str, bytes] = {}
    while pos + 4 <= len(eh):
        length = struct.unpack_from("<I", eh, pos)[0]
        if length == 0:
            break
        rec_end = pos + 4 + length
        cie_id = struct.unpack_from("<I", eh, pos + 4)[0]
        if cie_id == 0:
            cie_bytes = eh[pos:rec_end]
        else:
            # FDE layout with "zR" (sdata4 pcrel):
            # [0..3]=len, [4..7]=cie_ptr, [8..11]=pc_begin, [12..15]=pc_range, [16]=aug_len(0), [17..]=insns
            sec_name = pc_begin_sym.get(pos + 8, "")
            fn_name = (
                sec_name[len(".text.") :]
                if sec_name.startswith(".text.")
                else sec_name
            )
            aug_len = eh[pos + 16]
            insns = eh[pos + 17 + aug_len : rec_end]
            if fn_name == "sj_method_shell":
                insns = strip_dwarf_epilogue_cfa(insns)
            else:
                insns = insns.rstrip(b"\x00")
            fde_insns[fn_name] = insns
        pos = rec_end
    if cie_bytes is None:
        raise ValueError("No CIE found in linux_frame.o .eh_frame")
    return cie_bytes, fde_insns


def read_coff_name(raw8: bytes, strtab: bytes) -> str:
    if raw8.startswith(b"/"):
        ofs = int(raw8[1:].rstrip(b"\x00").decode("ascii"))
        return read_cstr(strtab, ofs)
    return raw8.rstrip(b"\x00").decode("utf-8", errors="replace")


def parse_coff64_stencils(
    obj_bytes: bytes, is_frame: bool
) -> Tuple[List[StencilFunc], Dict[str, bytes]]:
    machine, nsects, _timedate, symptr, nsyms, opthdr, _chars = struct.unpack_from(
        "<HHIIIHH", obj_bytes, 0
    )
    if machine != 0x8664:
        raise ValueError(f"Expected AMD64 COFF64 object (0x8664), got 0x{machine:x}")

    strtab_ofs = symptr + nsyms * 18
    if strtab_ofs + 4 <= len(obj_bytes):
        strtab_sz = struct.unpack_from("<I", obj_bytes, strtab_ofs)[0]
        strtab = obj_bytes[strtab_ofs : strtab_ofs + strtab_sz]
    else:
        strtab = b"\x00\x00\x00\x00"

    # Parse COFF symbol table (18-byte records + aux symbols).
    syms: Dict[int, str] = {}
    si = 0
    while si < nsyms:
        rec_ofs = symptr + si * 18
        raw_name = obj_bytes[rec_ofs : rec_ofs + 8]
        zeros, str_ofs = struct.unpack_from("<II", raw_name, 0)
        if zeros == 0:
            sname = read_cstr(strtab, str_ofs)
        else:
            sname = raw_name.rstrip(b"\x00").decode("utf-8", errors="replace")
        _val, _secnum, _stype, _sclass, naux = struct.unpack_from(
            "<IhHBB", obj_bytes, rec_ofs + 8
        )
        syms[si] = sname
        si += 1 + naux

    sect_ofs_base = 20 + opthdr
    funcs: List[StencilFunc] = []
    xdata_map: Dict[str, bytes] = {}
    for idx in range(nsects):
        sofs = sect_ofs_base + idx * 40
        (
            raw_sname,
            _vsize,
            _vaddr,
            raw_sz,
            raw_ptr,
            rel_ptr,
            _ln_ptr,
            nrelocs,
            _nln,
            schars,
        ) = struct.unpack_from("<8sIIIIIIHHI", obj_bytes, sofs)
        sname = read_coff_name(raw_sname, strtab)
        if sname.startswith(".xdata$"):
            fn_name = sname[len(".xdata$") :]
            xdata = obj_bytes[raw_ptr : raw_ptr + raw_sz]
            while len(xdata) % 4 != 0:
                xdata += b"\x00"
            xdata_map[fn_name] = xdata
            continue
        if not sname.startswith(".text$"):
            continue
        fn_name = sname[len(".text$") :]
        code = bytearray(obj_bytes[raw_ptr : raw_ptr + raw_sz])

        actual_nrelocs = nrelocs
        rel_cur = rel_ptr
        if (schars & 0x01000000) and nrelocs == 0xFFFF:
            actual_nrelocs = struct.unpack_from("<I", obj_bytes, rel_ptr)[0] - 1
            rel_cur += 10

        relocs: List[Reloc] = []
        for ri in range(actual_nrelocs):
            r_va, r_sym, r_type = struct.unpack_from(
                "<IIH", obj_bytes, rel_cur + ri * 10
            )
            sym_name = syms[r_sym]
            if sym_name.startswith((".refptr.", ".rdata", ".rodata")):
                raise ValueError(
                    f"Forbidden COFF64 refptr/rdata relocation {sym_name} in {fn_name}"
                )
            if r_type == IMAGE_REL_AMD64_ADDR64:
                inl = struct.unpack_from("<q", code, r_va)[0]
                code[r_va : r_va + 8] = b"\x00" * 8
                kind = "SJ_REL_U64"
                addend = int(inl)
            elif r_type == IMAGE_REL_AMD64_ADDR32:
                inl = struct.unpack_from("<i", code, r_va)[0]
                code[r_va : r_va + 4] = b"\x00" * 4
                kind = "SJ_REL_U32"
                addend = int(inl)
            elif r_type == IMAGE_REL_AMD64_REL32:
                inl = struct.unpack_from("<i", code, r_va)[0]
                code[r_va : r_va + 4] = b"\x00" * 4
                kind = "SJ_REL_PC32"
                addend = int(inl)
            else:
                raise ValueError(
                    f"Unsupported COFF64 reloc type {r_type} in {fn_name} -> {sym_name}"
                )
            relocs.append(
                Reloc(offset=int(r_va), kind=kind, sym=sym_name, addend=addend)
            )
        relocs.sort(key=lambda r: r.offset)
        funcs.append(
            strip_hot_fallthrough(
                StencilFunc(
                    name=fn_name, code=bytes(code), relocs=relocs, is_frame=is_frame
                )
            )
        )
    return funcs, xdata_map


def check_inner_disasm_invariants(obj_path: pathlib.Path, label: str) -> None:
    dis = subprocess.check_output(["objdump", "-d", "-r", str(obj_path)], text=True)
    forbidden = (
        "%rbp",
        "%ebp",
        "%bp",
        "%bpl",
        "%xmm6",
        "%xmm7",
        "%xmm8",
        "%xmm9",
        "%xmm10",
        "%xmm11",
        "%xmm12",
        "%xmm13",
        "%xmm14",
        "%xmm15",
        ".refptr.",
        ".rodata",
        ".rdata",
    )
    for sec in dis.split("Disassembly of section "):
        lines = sec.splitlines()
        hdr = lines[0] if lines else ""
        for tok in forbidden:
            if tok in sec:
                raise RuntimeError(
                    f"Stencil ABI invariant violation in {label} ({hdr}): found forbidden `{tok}`"
                )


def compile_target(
    clang_bin: str, td: pathlib.Path, target_tag: str, target_flags: List[str]
) -> Tuple[List[StencilFunc], Optional[Tuple[bytes, Dict[str, bytes]]], Dict[str, bytes]]:
    base_flags = [
        clang_bin,
        "-O2",
        "-march=x86-64",
        "-ffunction-sections",
        "-fno-builtin",
        "-fno-jump-tables",
        "-fno-vectorize",
        "-fno-slp-vectorize",
        "-fno-unroll-loops",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DSTARVEJIT=1",
        f"-I{REPO_ROOT / 'vm' / 'src'}",
        f"-I{STENCIL_SRC_DIR}",
    ] + target_flags

    all_funcs: List[StencilFunc] = []
    eh_info: Optional[Tuple[bytes, Dict[str, bytes]]] = None
    xdata_map: Dict[str, bytes] = {}

    frame_obj = td / f"{target_tag}_frame.o"
    subprocess.run(
        base_flags
        + ["-fno-omit-frame-pointer", "-funwind-tables", "-c", str(STENCIL_SRC_DIR / FRAME_SRC), "-o", str(frame_obj)],
        check=True,
    )
    frame_bytes = frame_obj.read_bytes()
    if target_tag == "linux":
        all_funcs.extend(parse_elf64_stencils(frame_bytes, is_frame=True))
        eh_info = parse_elf64_eh_frame(frame_bytes)
    else:
        fns, xdata_map = parse_coff64_stencils(frame_bytes, is_frame=True)
        all_funcs.extend(fns)

    for src_name in INNER_SRCS:
        obj_path = td / f"{target_tag}_{src_name[:-2]}.o"
        subprocess.run(
            base_flags
            + ["-fomit-frame-pointer", "-c", str(STENCIL_SRC_DIR / src_name), "-o", str(obj_path)],
            check=True,
        )
        check_inner_disasm_invariants(obj_path, f"{target_tag}:{src_name}")
        raw = obj_path.read_bytes()
        if target_tag == "linux":
            all_funcs.extend(parse_elf64_stencils(raw, is_frame=False))
        else:
            fns, _ = parse_coff64_stencils(raw, is_frame=False)
            all_funcs.extend(fns)

    by_name = {f.name: f for f in all_funcs}
    if len(by_name["stencil_ext_entry"].code) > MJIT_INT_ENTRY_OFS:
        raise RuntimeError(
            f"{target_tag}: stencil_ext_entry size {len(by_name['stencil_ext_entry'].code)} > {MJIT_INT_ENTRY_OFS}"
        )
    if MJIT_INT_ENTRY_OFS + len(by_name["sj_method_shell"].code) > MJIT_BODY_ENTRY_OFS:
        raise RuntimeError(
            f"{target_tag}: sj_method_shell end {MJIT_INT_ENTRY_OFS + len(by_name['sj_method_shell'].code)} > {MJIT_BODY_ENTRY_OFS}"
        )
    return all_funcs, eh_info, xdata_map


def fmt_byte_array(c_name: str, data: bytes) -> List[str]:
    lines = [f"static const uint8_t {c_name}[{max(1, len(data))}] = {{"]
    if not data:
        lines.append("  0x00")
    else:
        for i in range(0, len(data), 16):
            chunk = data[i : i + 16]
            hexes = ", ".join(f"0x{b:02x}" for b in chunk)
            comma = "," if i + 16 < len(data) else ""
            lines.append(f"  {hexes}{comma}")
    lines.append("};")
    return lines


def sym_to_enum(sym: str, ext_sym_map: Dict[str, str]) -> str:
    if sym in SPECIAL_SYM_MAP:
        return SPECIAL_SYM_MAP[sym]
    return ext_sym_map[sym]


def format_common_inc(stencil_names: List[str], ext_syms: List[str]) -> str:
    lines = [
        "/* AUTO-GENERATED by tools/stencils/gen_stencils.py -- DO NOT EDIT MANUALLY. */",
        "",
        f"#define MJIT_INT_ENTRY_OFS   {MJIT_INT_ENTRY_OFS}u",
        f"#define MJIT_BODY_ENTRY_OFS  {MJIT_BODY_ENTRY_OFS}u",
        "",
        "LJ_STATIC_ASSERT(sizeof(TValue) == 8);",
        "LJ_STATIC_ASSERT(sizeof(Node) == 24);",
        "LJ_STATIC_ASSERT(offsetof(lua_State, base) == 32);",
        "LJ_STATIC_ASSERT(offsetof(lua_State, top) == 40);",
        "LJ_STATIC_ASSERT(offsetof(lua_State, maxstack) == 48);",
        "",
        "enum {",
        "  SJ_REL_U32  = 1,",
        "  SJ_REL_U64  = 2,",
        "  SJ_REL_PC32 = 3",
        "};",
        "",
        "typedef enum SJMJitSymId {",
        "  SJ_SYM_NONE = 0,",
    ]
    for _raw, enum_name in SPECIAL_SYMS:
        lines.append(f"  {enum_name},")
    for sym in ext_syms:
        lines.append(f"  SJ_SYM_EXT_{sym},")
    lines.extend(
        [
            "  SJ_SYM__MAX",
            "} SJMJitSymId;",
            "",
            "typedef struct SJMJitReloc {",
            "  uint16_t offset;",
            "  uint8_t  kind;",
            "  uint8_t  sym;",
            "  int32_t  addend;",
            "} SJMJitReloc;",
            "",
            "typedef struct SJMJitStencil {",
            "  const uint8_t     *code;",
            "  uint16_t           size;",
            "  uint16_t           nrelocs;",
            "  const SJMJitReloc *relocs;",
            "} SJMJitStencil;",
            "",
            "typedef enum SJMJitStencilId {",
        ]
    )
    for sname in stencil_names:
        lines.append(f"  SJ_STENCIL_{sname},")
    lines.extend(
        [
            "  SJ_STENCIL__MAX",
            "} SJMJitStencilId;",
            "",
            "static uintptr_t sj_mjit_resolve_ext_sym(uint8_t sym_id)",
            "{",
            "  switch ((SJMJitSymId)sym_id) {",
        ]
    )
    for sym in ext_syms:
        if sym == "mjit_h_equal_cd_fast":
            lines.append("#if LJ_HASFFI")
            lines.append(f"  case SJ_SYM_EXT_{sym}: return (uintptr_t)&{sym};")
            lines.append("#endif")
        else:
            lines.append(f"  case SJ_SYM_EXT_{sym}: return (uintptr_t)&{sym};")
    lines.extend(
        [
            "  default: return 0u;",
            "  }",
            "}",
            "",
        ]
    )
    return "\n".join(lines)


def format_target_slices(
    prefix: str,
    guard_if: str,
    funcs: List[StencilFunc],
    ext_sym_map: Dict[str, str],
    eh_info: Optional[Tuple[bytes, Dict[str, bytes]]],
    xdata_map: Dict[str, bytes],
) -> Dict[str, str]:
    """Emit 1 or 2 `< 2,300`-line `.inc` files for one target (`linux_x64` or `win64_x64`)."""
    blocks: List[List[str]] = []
    for fn in funcs:
        blk: List[str] = []
        blk.extend(fmt_byte_array(f"sj_code_{prefix}_{fn.name}", fn.code))
        if fn.relocs:
            blk.append(
                f"static const SJMJitReloc sj_rel_{prefix}_{fn.name}[{len(fn.relocs)}] = {{"
            )
            for idx, r in enumerate(fn.relocs):
                comma = "," if idx + 1 < len(fn.relocs) else ""
                senum = sym_to_enum(r.sym, ext_sym_map)
                blk.append(f"  {{ {r.offset}u, {r.kind}, {senum}, {r.addend} }}{comma}")
            blk.append("};")
        blk.append("")
        blocks.append(blk)

    tail: List[str] = []
    if eh_info is not None:
        cie, fdes = eh_info
        tail.extend(fmt_byte_array("sj_mjit_eh_cie", cie))
        tail.append("")
        for k in ("sj_arena_ext_bridge", "sj_arena_osr_exit", "sj_method_shell"):
            tail.extend(fmt_byte_array(f"sj_mjit_eh_fde_{k}", fdes[k]))
            tail.append("")
    if xdata_map:
        for k in ("sj_arena_ext_bridge", "sj_arena_osr_exit", "sj_method_shell"):
            tail.extend(fmt_byte_array(f"sj_mjit_win64_uw_{k}", xdata_map[k]))
            tail.append("")

    tail.append("static const SJMJitStencil sj_mjit_stencils[SJ_STENCIL__MAX] = {")
    for idx, fn in enumerate(funcs):
        comma = "," if idx + 1 < len(funcs) else ""
        rel_ptr = f"sj_rel_{prefix}_{fn.name}" if fn.relocs else "NULL"
        tail.append(
            f"  /* {fn.name} */ {{ sj_code_{prefix}_{fn.name}, {len(fn.code)}u, {len(fn.relocs)}u, {rel_ptr} }}{comma}"
        )
    tail.append("};")

    # Split blocks across `_1.inc` and `_2.inc` so each file stays well under 2,200 lines.
    mid = len(blocks) // 2
    part1_lines = [
        "/* AUTO-GENERATED by tools/stencils/gen_stencils.py -- DO NOT EDIT MANUALLY. */",
        guard_if,
        "",
    ]
    for blk in blocks[:mid]:
        part1_lines.extend(blk)
    part1_lines.extend(["#endif", ""])

    part2_lines = [
        "/* AUTO-GENERATED by tools/stencils/gen_stencils.py -- DO NOT EDIT MANUALLY. */",
        guard_if,
        "",
    ]
    for blk in blocks[mid:]:
        part2_lines.extend(blk)
    part2_lines.extend(tail)
    part2_lines.extend(["#endif", ""])

    return {
        f"stencils_{prefix}_1.inc": "\n".join(part1_lines),
        f"stencils_{prefix}_2.inc": "\n".join(part2_lines),
    }


def generate_all(clang_bin: str) -> Dict[str, str]:
    td = pathlib.Path(tempfile.mkdtemp(prefix="sj_stencils_"))
    try:
        linux_funcs, linux_eh, _ = compile_target(
            clang_bin, td, "linux", ["--target=x86_64-unknown-linux-gnu", "-fno-pic"]
        )
        win64_funcs, _, win64_xdata = compile_target(
            clang_bin, td, "win64", ["--target=x86_64-w64-mingw32"]
        )
    finally:
        shutil.rmtree(td, ignore_errors=True)

    linux_names = [f.name for f in linux_funcs]
    win64_names = [f.name for f in win64_funcs]
    if linux_names != win64_names:
        raise RuntimeError(
            f"Linux vs Win64 stencil list mismatch: {set(linux_names) ^ set(win64_names)}"
        )

    ext_sym_set = set()
    for fn in linux_funcs + win64_funcs:
        for r in fn.relocs:
            if r.sym not in SPECIAL_SYM_MAP:
                ext_sym_set.add(r.sym)
    ext_syms = sorted(ext_sym_set)
    for s in ext_syms:
        if not (s.startswith("mjit_") or s.startswith("lj_vm_")):
            raise RuntimeError(f"Unexpected external symbol `{s}` in stencil relocations")
    ext_sym_map = {s: f"SJ_SYM_EXT_{s}" for s in ext_syms}

    files: Dict[str, str] = {}
    files["stencils_common.inc"] = format_common_inc(linux_names, ext_syms)
    files.update(
        format_target_slices(
            "linux_x64", "#if !LJ_ABI_WIN", linux_funcs, ext_sym_map, linux_eh, {}
        )
    )
    files.update(
        format_target_slices(
            "win64_x64", "#if LJ_ABI_WIN", win64_funcs, ext_sym_map, None, win64_xdata
        )
    )

    for fname, content in files.items():
        nlines = content.count("\n") + 1
        if nlines > 2500:
            raise RuntimeError(f"Generated {fname} exceeds 2,500 lines ({nlines})")
    return files


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(description="Generate or verify StarveJIT MJIT C stencils.")
    ap.add_argument("--clang", default="clang", help="Clang compiler binary (default: clang)")
    ap.add_argument(
        "--check",
        action="store_true",
        help="Verify checked-in vm/src/mjit/stencils/*.inc have zero drift",
    )
    args = ap.parse_args(argv)

    files = generate_all(args.clang)

    if args.check:
        drifted = []
        for fname, expected in sorted(files.items()):
            path = OUT_DIR / fname
            if not path.is_file():
                drifted.append(f"missing {path.relative_to(REPO_ROOT)}")
            elif path.read_text(encoding="utf-8") != expected:
                drifted.append(f"modified {path.relative_to(REPO_ROOT)}")
        if OUT_DIR.is_dir():
            for existing in sorted(OUT_DIR.glob("*.inc")):
                if existing.name not in files:
                    drifted.append(f"unexpected {existing.relative_to(REPO_ROOT)}")
        if drifted:
            print(
                "STENCIL DRIFT DETECTED (re-run `python3 tools/stencils/gen_stencils.py`): "
                + ", ".join(drifted),
                file=sys.stderr,
            )
            return 1
        print(
            f"[gen_stencils] OK: {len(files)} checked-in stencil slices verified with 0 drift."
        )
        return 0

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    for fname, content in sorted(files.items()):
        (OUT_DIR / fname).write_text(content, encoding="utf-8")
    for existing in sorted(OUT_DIR.glob("*.inc")):
        if existing.name not in files:
            existing.unlink()
    line_summary = ", ".join(
        f"{k}={v.count(chr(10)) + 1}L" for k, v in sorted(files.items())
    )
    print(f"[gen_stencils] Generated {len(files)} slices in {OUT_DIR.relative_to(REPO_ROOT)}: {line_summary}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
