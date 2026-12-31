"""Self-contained ELF64 & PE64 readers, IAT resolver, and Luna<T>::RegType[] table parser."""

from __future__ import annotations

import hashlib
import pathlib
import re
import struct
from typing import Dict, List, Optional, Tuple, Union


class PE64Image:
    """Read-only PE32+ (AMD64) binary inspector with section, .pdata, IAT, and Luna parsers."""

    is_pe = True

    def __init__(self, path: Union[str, pathlib.Path]):
        self.path = pathlib.Path(path)
        self.data = self.path.read_bytes()
        self.size_bytes = len(self.data)
        self._sha256: Optional[str] = None

        if self.size_bytes < 0x100 or self.data[:2] != b"MZ":
            raise ValueError(f"{self.path}: not a valid MZ executable")
        pe_off = struct.unpack_from("<I", self.data, 0x3C)[0]
        if pe_off + 264 > self.size_bytes or self.data[pe_off : pe_off + 4] != b"PE\x00\x00":
            raise ValueError(f"{self.path}: missing PE signature")
        machine, num_sec, self.ts = struct.unpack_from("<HHI", self.data, pe_off + 4)
        if machine != 0x8664:
            raise ValueError(f"{self.path}: expected AMD64 (0x8664), got 0x{machine:x}")
        opt_sz = struct.unpack_from("<H", self.data, pe_off + 20)[0]
        opt_off = pe_off + 24
        magic = struct.unpack_from("<H", self.data, opt_off)[0]
        if magic != 0x20B:
            raise ValueError(f"{self.path}: expected PE32+ (0x20b), got 0x{magic:x}")

        self.ep = struct.unpack_from("<I", self.data, opt_off + 16)[0]
        self.img_base = struct.unpack_from("<Q", self.data, opt_off + 24)[0]
        self.img_sz = struct.unpack_from("<I", self.data, opt_off + 56)[0]
        num_rva_sizes = struct.unpack_from("<I", self.data, opt_off + 108)[0]

        self.data_dirs: List[Tuple[int, int]] = []
        dd_off = opt_off + 112
        for i in range(min(num_rva_sizes, 16)):
            self.data_dirs.append(struct.unpack_from("<II", self.data, dd_off + i * 8))

        self.sections: List[Tuple[str, int, int, int, int]] = []
        self.sec_map: Dict[str, Tuple[int, int, int, int]] = {}
        sec_off = opt_off + opt_sz
        for i in range(num_sec):
            s = sec_off + i * 40
            nm = self.data[s : s + 8].rstrip(b"\x00").decode("ascii", "replace")
            vsz, va, rsz, roff = struct.unpack_from("<IIII", self.data, s + 8)
            self.sections.append((nm, va, vsz, roff, rsz))
            self.sec_map[nm] = (va, vsz, roff, rsz)

        self.fn_ends: Dict[int, int] = {}
        if ".pdata" in self.sec_map:
            pva, pvsz, proff, prsz = self.sec_map[".pdata"]
            lim = min(pvsz, prsz)
            frag_bounds: Dict[int, int] = {}
            parents: Dict[int, int] = {}
            for off in range(0, lim - (lim % 12), 12):
                b, e, unw = struct.unpack_from("<III", self.data, proff + off)
                if b and e > b:
                    frag_bounds[b] = e
                    hdr = self.read_rva(unw, 4)
                    if hdr and (hdr[0] & (4 << 3)):
                        chain_b = self.read_rva(unw + 4 + ((hdr[2] + 1) & ~1) * 2, 4)
                        if chain_b:
                            parents[b] = struct.unpack("<I", chain_b)[0]
            for beg in sorted(frag_bounds):
                root = beg
                while root in parents and parents[root] < root:
                    root = parents[root]
                if self.fn_ends.get(root) == beg:
                    self.fn_ends[root] = frag_bounds[beg]
                else:
                    self.fn_ends[beg] = frag_bounds[beg]

        self._iat_by_rva: Optional[Dict[int, Tuple[str, Optional[int], Optional[str]]]] = None

    @property
    def sha256(self) -> str:
        if self._sha256 is None:
            self._sha256 = hashlib.sha256(self.data).hexdigest()
        return self._sha256

    def sec_of_rva(self, rva: int) -> Optional[str]:
        for nm, va, vsz, _, rsz in self.sections:
            span = max(vsz, rsz)
            if va <= rva < va + span:
                return nm
        return None

    def rva_to_off(self, rva: int) -> Optional[int]:
        for _, va, vsz, roff, rsz in self.sections:
            if va <= rva < va + min(vsz, rsz):
                return roff + (rva - va)
        return None

    def read_rva(self, rva: int, n: int) -> Optional[bytes]:
        for _, va, vsz, roff, rsz in self.sections:
            if va <= rva and (rva - va) + n <= vsz:
                rel = rva - va
                avail = max(0, min(n, rsz - rel))
                raw = self.data[roff + rel : roff + rel + avail]
                if avail < n:
                    raw += b"\x00" * (n - avail)
                return raw
        return None

    def read_u64_rva(self, rva: int) -> Optional[int]:
        b = self.read_rva(rva, 8)
        return struct.unpack("<Q", b)[0] if b is not None else None

    def read_ptr_rva(self, rva: int) -> Optional[int]:
        """Read an absolute VA pointer at `rva` and return its RVA (or 0 for NULL)."""
        val = self.read_u64_rva(rva)
        if val is None:
            return None
        if val == 0:
            return 0
        if val < self.img_base:
            return None
        return val - self.img_base

    def read_cstr_rva(self, rva: int, max_len: int = 256) -> Optional[str]:
        off = self.rva_to_off(rva)
        if off is None:
            return None
        end = self.data.find(b"\x00", off, min(self.size_bytes, off + max_len))
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("ascii")
        except UnicodeDecodeError:
            return None

    def iat_map(self) -> Dict[int, Tuple[str, Optional[int], Optional[str]]]:
        """Map IAT slot RVA -> (dll_name_lower, ordinal_or_None, export_name_or_None)."""
        if self._iat_by_rva is not None:
            return self._iat_by_rva
        res: Dict[int, Tuple[str, Optional[int], Optional[str]]] = {}
        if len(self.data_dirs) > 1 and self.data_dirs[1][0]:
            imp_rva, _ = self.data_dirs[1]
            pos = self.rva_to_off(imp_rva)
            while pos is not None and pos + 20 <= self.size_bytes:
                ilt, _, _, name_rva, iat = struct.unpack_from("<IIIII", self.data, pos)
                if not (ilt or name_rva or iat):
                    break
                dll = self.read_cstr_rva(name_rva) or ""
                dll_low = dll.lower()
                thunk_rva = ilt or iat
                cur_t = self.rva_to_off(thunk_rva)
                cur_iat = iat
                while cur_t is not None and cur_t + 8 <= self.size_bytes:
                    val = struct.unpack_from("<Q", self.data, cur_t)[0]
                    if val == 0:
                        break
                    if val & (1 << 63):
                        res[cur_iat] = (dll_low, int(val & 0xFFFF), None)
                    else:
                        hint_off = self.rva_to_off(int(val & 0x7FFFFFFF))
                        fn_name = None
                        if hint_off is not None and hint_off + 2 < self.size_bytes:
                            end = self.data.find(b"\x00", hint_off + 2, min(self.size_bytes, hint_off + 258))
                            if end > 0:
                                fn_name = self.data[hint_off + 2 : end].decode("ascii", "replace")
                        res[cur_iat] = (dll_low, None, fn_name)
                    cur_t += 8
                    cur_iat += 8
                pos += 20
        self._iat_by_rva = res
        return res

    def parse_luna_reg_table(self, table_rva: int) -> Tuple[Optional[List[Dict]], Optional[str]]:
        return _parse_luna_table_common(self, table_rva)

    def discover_luna_tables(self, class_names: List[str]) -> Dict[str, Tuple[int, int, List[Dict]]]:
        """
        Structurally discover exact (reg_table_rva, tag_rva, entries) for all requested
        Luna<T> classes directly from PE64 .data + .rdata + Luna<T>::Register RIP-rel codegen!
        """
        if ".data" not in self.sec_map or ".text" not in self.sec_map or ".pdata" not in self.sec_map:
            raise ValueError(f"{self.path}: missing .data, .text, or .pdata section")
        d_va, d_vsz, d_roff, d_rsz = self.sec_map[".data"]
        d_len = min(d_vsz, d_rsz)
        t_va, t_vsz, t_roff, t_rsz = self.sec_map[".text"]
        tb = self.data[t_roff : t_roff + min(t_vsz, t_rsz)]
        p_va, p_vsz, p_roff, p_rsz = self.sec_map[".pdata"]
        pb = self.data[p_roff : p_roff + min(p_vsz, p_rsz)]
        funcs = [
            struct.unpack_from("<III", pb, off)[:2]
            for off in range(0, len(pb) - 11, 12)
        ]
        func_starts = [b for b, _ in funcs]

        import bisect

        def enclosing_func_end(code_rva: int) -> int:
            idx = bisect.bisect_right(func_starts, code_rva) - 1
            if 0 <= idx < len(funcs) and funcs[idx][0] <= code_rva < funcs[idx][1]:
                return funcs[idx][1]
            return code_rva + 448

        wanted = set(class_names)
        tag_candidates: Dict[str, List[int]] = {c: [] for c in class_names}
        for rel in range(0, d_len - 7, 8):
            ptr_val = struct.unpack_from("<Q", self.data, d_roff + rel)[0]
            if not (self.img_base <= ptr_val < self.img_base + self.img_sz):
                continue
            target_rva = ptr_val - self.img_base
            if self.sec_of_rva(target_rva) != ".rdata":
                continue
            s = self.read_cstr_rva(target_rva)
            if s in wanted:
                tag_candidates[s].append(d_va + rel)

        refs_to_data: Dict[int, List[int]] = {}
        for m in re.finditer(rb"[\x48\x4c][\x8b\x8d][\x05\x0d\x15\x1d\x25\x2d\x35\x3d](....)", tb, re.S):
            pos = m.start()
            disp = struct.unpack_from("<i", tb, pos + 3)[0]
            tgt = t_va + pos + 7 + disp
            if d_va <= tgt < d_va + d_vsz:
                refs_to_data.setdefault(tgt, []).append(pos)

        found: Dict[str, Tuple[int, int, List[Dict]]] = {}
        for cls_nm in class_names:
            matches: List[Tuple[int, int, List[Dict]]] = []
            for tag_rva in tag_candidates[cls_nm]:
                table_rvas = set()
                for pos in refs_to_data.get(tag_rva, []):
                    code_rva = t_va + pos
                    end_rva = enclosing_func_end(code_rva)
                    w0 = pos + 7
                    w1 = min(len(tb) - 7, end_rva - t_va)
                    for p in range(w0, w1):
                        if tb[p] in (0x48, 0x4C) and tb[p + 1] == 0x8D and (tb[p + 2] & 0xC7) == 0x05:
                            tgt = t_va + p + 7 + struct.unpack_from("<i", tb, p + 3)[0]
                            if tag_rva < tgt < d_va + d_vsz:
                                entries, err = self.parse_luna_reg_table(tgt)
                                if err is None and entries:
                                    ep, errp = self.parse_luna_reg_table(tgt - 24)
                                    if errp is not None or not ep or len(ep) != len(entries) + 1:
                                        table_rvas.add(tgt)
                for trva in sorted(table_rvas):
                    entries, err = self.parse_luna_reg_table(trva)
                    if err is None and entries:
                        matches.append((trva, tag_rva, entries))
            if len(matches) != 1:
                raise ValueError(
                    f"PE64 Luna<{cls_nm}>: expected 1 unique table, found {len(matches)} ({[(hex(a), hex(b)) for a,b,_ in matches]})"
                )
            found[cls_nm] = matches[0]
        return found


class ELF64Image:
    """Read-only PIE ELF64 (x86-64) binary inspector with Build-ID, .rela.dyn, and Luna parsers."""

    is_pe = False

    def __init__(self, path: Union[str, pathlib.Path]):
        self.path = pathlib.Path(path)
        self.data = self.path.read_bytes()
        self.size_bytes = len(self.data)
        self._sha256: Optional[str] = None

        if self.size_bytes < 64 or self.data[:4] != b"\x7fELF" or self.data[4] != 2 or self.data[5] != 1:
            raise ValueError(f"{self.path}: not a 64-bit little-endian ELF binary")
        e_machine = struct.unpack_from("<H", self.data, 18)[0]
        if e_machine != 62:
            raise ValueError(f"{self.path}: expected EM_X86_64 (62), got {e_machine}")

        e_phoff, e_shoff = struct.unpack_from("<QQ", self.data, 32)
        e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHHHH", self.data, 54)

        self.sections: List[Tuple[str, int, int, int, int, int]] = []
        self.sec_map: Dict[str, Tuple[int, int, int, int]] = {}
        sh_str = b""
        if e_shoff and e_shstrndx < e_shnum:
            s0 = e_shoff + e_shstrndx * e_shentsize
            str_off, str_sz = struct.unpack_from("<QQ", self.data, s0 + 24)
            sh_str = self.data[str_off : str_off + str_sz]

        for i in range(e_shnum):
            s = e_shoff + i * e_shentsize
            nm_off, sh_type, _ = struct.unpack_from("<IIQ", self.data, s)
            sh_addr, sh_off, sh_sz = struct.unpack_from("<QQQ", self.data, s + 16)
            end = sh_str.find(b"\x00", nm_off)
            nm = sh_str[nm_off : (end if end >= 0 else nm_off)].decode("ascii", "replace")
            raw_sz = 0 if sh_type == 8 else sh_sz  # SHT_NOBITS == 8 (.bss)
            if nm:
                self.sections.append((nm, sh_addr, sh_sz, sh_off, raw_sz, sh_type))
                self.sec_map[nm] = (sh_addr, sh_sz, sh_off, raw_sz)

        self.build_id: Optional[str] = None
        for nm, _, _, sh_off, raw_sz, sh_type in self.sections:
            if sh_type == 7 and nm == ".note.gnu.build-id" and raw_sz >= 16:
                namesz, descsz, ntype = struct.unpack_from("<III", self.data, sh_off)
                if ntype == 3:
                    aligned_name = (namesz + 3) & ~3
                    desc_start = sh_off + 12 + aligned_name
                    if desc_start + descsz <= sh_off + raw_sz:
                        self.build_id = self.data[desc_start : desc_start + descsz].hex()
                        break
        if self.build_id is None and e_phoff:
            for i in range(e_phnum):
                p = e_phoff + i * e_phentsize
                p_type, _ = struct.unpack_from("<II", self.data, p)
                p_off, _, _, p_filesz, _ = struct.unpack_from("<QQQQQ", self.data, p + 8)
                if p_type == 4 and p_filesz >= 16:  # PT_NOTE
                    pos = p_off
                    lim = p_off + p_filesz
                    while pos + 12 <= lim:
                        namesz, descsz, ntype = struct.unpack_from("<III", self.data, pos)
                        an = (namesz + 3) & ~3
                        ad = (descsz + 3) & ~3
                        if ntype == 3 and pos + 12 + an + descsz <= lim:
                            nm_bytes = self.data[pos + 12 : pos + 12 + namesz]
                            if nm_bytes.startswith(b"GNU"):
                                self.build_id = self.data[pos + 12 + an : pos + 12 + an + descsz].hex()
                                break
                        pos += 12 + an + ad

        self.load_segments: List[Tuple[int, int, int]] = []
        if e_phoff:
            for i in range(e_phnum):
                p = e_phoff + i * e_phentsize
                p_type, p_flags = struct.unpack_from("<II", self.data, p)
                _, p_vaddr, _, _, p_memsz = struct.unpack_from("<QQQQQ", self.data, p + 8)
                if p_type == 1:  # PT_LOAD
                    self.load_segments.append((p_vaddr, p_memsz, p_flags))

        self.rel_map: Dict[int, int] = {}
        if ".rela.dyn" in self.sec_map:
            _, rsz, roff, _ = self.sec_map[".rela.dyn"]
            for pos in range(roff, roff + rsz, 24):
                r_offset, r_info, r_addend = struct.unpack_from("<QQq", self.data, pos)
                if (r_info & 0xFFFFFFFF) == 8:  # R_X86_64_RELATIVE
                    self.rel_map[r_offset] = r_addend

    @staticmethod
    def _read_strtab(blob: bytes, off: int) -> str:
        if off < 0 or off >= len(blob):
            return ""
        end = blob.find(b"\x00", off)
        raw = blob[off:] if end < 0 else blob[off:end]
        return raw.decode("utf-8", "replace")

    def _dynstr_bytes(self) -> bytes:
        if ".dynstr" in self.sec_map:
            _, _, off, rsz = self.sec_map[".dynstr"]
            return self.data[off : off + rsz]
        return b""

    def needed_libs(self) -> List[str]:
        """Return ordered DT_NEEDED shared-library SONAMEs from .dynamic."""
        if ".dynamic" not in self.sec_map:
            return []
        dynstr = self._dynstr_bytes()
        _, _, off, rsz = self.sec_map[".dynamic"]
        needed: List[str] = []
        for pos in range(off, off + rsz - (rsz % 16), 16):
            d_tag, d_val = struct.unpack_from("<qQ", self.data, pos)
            if d_tag == 0:  # DT_NULL
                break
            if d_tag == 1:  # DT_NEEDED
                needed.append(self._read_strtab(dynstr, int(d_val)))
        return needed

    def verneed_entries(self) -> List[Tuple[str, str, int, int]]:
        """Parse .gnu.version_r -> list of (vn_file, vna_name, ver_idx, vna_flags)."""
        if ".gnu.version_r" not in self.sec_map:
            return []
        dynstr = self._dynstr_bytes()
        _, _, sec_off, rsz = self.sec_map[".gnu.version_r"]
        sec = self.data[sec_off : sec_off + rsz]
        entries: List[Tuple[str, str, int, int]] = []
        vn_pos = 0
        seen_vn = set()
        while 0 <= vn_pos <= len(sec) - 16 and vn_pos not in seen_vn:
            seen_vn.add(vn_pos)
            vn_ver, vn_cnt, vn_file, vn_aux, vn_next = struct.unpack_from("<HHIII", sec, vn_pos)
            if vn_ver != 1:
                raise ValueError(f"{self.path}: unsupported Elf64_Verneed version {vn_ver}")
            file_name = self._read_strtab(dynstr, vn_file)
            aux_pos = vn_pos + vn_aux
            for _ in range(vn_cnt):
                if aux_pos < 0 or aux_pos > len(sec) - 16:
                    raise ValueError(f"{self.path}: truncated Elf64_Vernaux in .gnu.version_r")
                _, vna_flags, vna_other, vna_name, vna_next = struct.unpack_from("<IHHII", sec, aux_pos)
                ver_name = self._read_strtab(dynstr, vna_name)
                entries.append((file_name, ver_name, vna_other & 0x7FFF, vna_flags))
                if vna_next == 0:
                    break
                aux_pos += vna_next
            if vn_next == 0:
                break
            vn_pos += vn_next
        return entries

    def dynsym_versions(self) -> List[Tuple[str, Optional[str], Optional[str], bool, int, int]]:
        """Parse .dynsym + .gnu.version -> (name, ver_name, ver_file, is_undef, st_bind, st_type)."""
        if ".dynsym" not in self.sec_map:
            return []
        dynstr = self._dynstr_bytes()
        ver_map: Dict[int, Tuple[str, Optional[str]]] = {}
        for file_name, ver_name, ver_idx, _ in self.verneed_entries():
            ver_map[ver_idx] = (ver_name, file_name)
        if ".gnu.version_d" in self.sec_map:
            _, _, vd_off, vd_rsz = self.sec_map[".gnu.version_d"]
            vd_sec = self.data[vd_off : vd_off + vd_rsz]
            pos = 0
            seen_vd = set()
            while 0 <= pos <= len(vd_sec) - 20 and pos not in seen_vd:
                seen_vd.add(pos)
                _, vd_flags, vd_ndx, vd_cnt, _, vd_aux, vd_next = struct.unpack_from("<HHHHIII", vd_sec, pos)
                if not (vd_flags & 1) and vd_cnt >= 1 and pos + vd_aux <= len(vd_sec) - 8:
                    vda_name, _ = struct.unpack_from("<II", vd_sec, pos + vd_aux)
                    ver_map[vd_ndx & 0x7FFF] = (self._read_strtab(dynstr, vda_name), None)
                if vd_next == 0:
                    break
                pos += vd_next

        _, _, sym_off, sym_rsz = self.sec_map[".dynsym"]
        num_syms = sym_rsz // 24
        versym_sec = b""
        if ".gnu.version" in self.sec_map:
            _, _, vs_off, vs_rsz = self.sec_map[".gnu.version"]
            versym_sec = self.data[vs_off : vs_off + vs_rsz]

        out: List[Tuple[str, Optional[str], Optional[str], bool, int, int]] = []
        for idx in range(1, num_syms):
            st_name, st_info, _, st_shndx, _, _ = struct.unpack_from("<IBBHQQ", self.data, sym_off + idx * 24)
            name = self._read_strtab(dynstr, st_name)
            ver_name: Optional[str] = None
            ver_file: Optional[str] = None
            if (idx + 1) * 2 <= len(versym_sec):
                raw_vs = struct.unpack_from("<H", versym_sec, idx * 2)[0]
                v_idx = raw_vs & 0x7FFF
                if v_idx >= 2:
                    ver_name, ver_file = ver_map.get(v_idx, (f"<unknown_ver_{v_idx}>", None))
            out.append((name, ver_name, ver_file, st_shndx == 0, st_info >> 4, st_info & 0xF))
        return out

    @property
    def sha256(self) -> str:
        if self._sha256 is None:
            self._sha256 = hashlib.sha256(self.data).hexdigest()
        return self._sha256

    def sec_of_rva(self, rva: int) -> Optional[str]:
        for nm, va, vsz, _, _, _ in self.sections:
            if va and va <= rva < va + vsz:
                return nm
        return None

    def rva_to_off(self, rva: int) -> Optional[int]:
        for _, va, vsz, roff, rsz, _ in self.sections:
            if va and va <= rva < va + min(vsz, rsz):
                return roff + (rva - va)
        return None

    def read_rva(self, rva: int, n: int) -> Optional[bytes]:
        for _, va, vsz, roff, rsz, _ in self.sections:
            if va and va <= rva and (rva - va) + n <= vsz:
                rel = rva - va
                avail = max(0, min(n, rsz - rel))
                raw = self.data[roff + rel : roff + rel + avail]
                if avail < n:
                    raw += b"\x00" * (n - avail)
                return raw
        return None

    def read_u64_rva(self, rva: int) -> Optional[int]:
        if rva in self.rel_map:
            return self.rel_map[rva]
        b = self.read_rva(rva, 8)
        return struct.unpack("<Q", b)[0] if b is not None else None

    def read_ptr_rva(self, rva: int) -> Optional[int]:
        if rva in self.rel_map:
            return self.rel_map[rva]
        return self.read_u64_rva(rva)

    def read_cstr_rva(self, rva: int, max_len: int = 256) -> Optional[str]:
        off = self.rva_to_off(rva)
        if off is None:
            return None
        end = self.data.find(b"\x00", off, min(self.size_bytes, off + max_len))
        if end < 0:
            return None
        try:
            return self.data[off:end].decode("ascii")
        except UnicodeDecodeError:
            return None

    def parse_luna_reg_table(self, table_rva: int) -> Tuple[Optional[List[Dict]], Optional[str]]:
        return _parse_luna_table_common(self, table_rva)

    def discover_luna_tables(self, class_names: List[str]) -> Dict[str, Tuple[int, int, List[Dict]]]:
        """
        Structurally discover exact (reg_table_rva, tag_rva, entries) for all requested
        Luna<T> classes directly from ELF64 .rela.dyn + .rodata + .text!
        """
        wanted = set(class_names)
        tag_candidates: Dict[str, List[int]] = {c: [] for c in class_names}
        for slot_rva, target_rva in sorted(self.rel_map.items()):
            sec = self.sec_of_rva(slot_rva)
            if sec not in (".data", ".data.rel.ro"):
                continue
            if self.sec_of_rva(target_rva) != ".rodata":
                continue
            s = self.read_cstr_rva(target_rva)
            if s in wanted:
                tag_candidates[s].append(slot_rva)

        found: Dict[str, Tuple[int, int, List[Dict]]] = {}
        for cls_nm in class_names:
            matches: List[Tuple[int, int, List[Dict]]] = []
            for tag_rva in tag_candidates[cls_nm]:
                # Luna<T>::methods[] ends with a 32-byte NULL terminator immediately before tag_rva
                # (aligned down to 32 bytes if preceded by another class tag).
                term_rva = tag_rva - 32
                if self.read_rva(term_rva, 32) != b"\x00" * 32:
                    continue
                cur = term_rva
                while cur >= 32:
                    prev = cur - 32
                    nm_rva = self.read_ptr_rva(prev)
                    mf = self.read_ptr_rva(prev + 8)
                    adj = self.read_u64_rva(prev + 16)
                    sf = self.read_ptr_rva(prev + 24)
                    if not nm_rva or self.sec_of_rva(nm_rva) != ".rodata":
                        break
                    nm = self.read_cstr_rva(nm_rva)
                    if not nm or not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", nm):
                        break
                    if adj is None or adj >= 0x1000:
                        break
                    if not mf and not sf:
                        break
                    is_virt_mf = (
                        ((prev + 8) not in self.rel_map)
                        and (mf & 1) == 1
                        and ((mf - 1) % 8) == 0
                        and 0 < mf < 0x400
                    )
                    if mf and not is_virt_mf and self.sec_of_rva(mf) != ".text":
                        break
                    if sf and self.sec_of_rva(sf) != ".text":
                        break
                    cur = prev
                if cur < term_rva:
                    entries, err = self.parse_luna_reg_table(cur)
                    if err is None and entries:
                        matches.append((cur, tag_rva, entries))
            if len(matches) != 1:
                raise ValueError(
                    f"ELF64 Luna<{cls_nm}>: expected 1 unique table, found {len(matches)} ({[(hex(a), hex(b)) for a,b,_ in matches]})"
                )
            found[cls_nm] = matches[0]
        return found


def _parse_luna_table_common(
    img: Union[PE64Image, ELF64Image], table_rva: int
) -> Tuple[Optional[List[Dict]], Optional[str]]:
    """
    Parse a NULL-terminated Luna<T>::RegType[] array:
      - PE64 / MSVC x64 (24 bytes): { const char *name (+0), mfunc (+8), sfunc (+16) }
      - ELF64 / Itanium C++ ABI (32 bytes): { const char *name (+0), mfunc_ptr (+8), mfunc_adj (+16), sfunc (+24) }
    """
    entries: List[Dict] = []
    cur = table_rva
    stride = 24 if img.is_pe else 32
    for idx in range(512):
        nm_rva = img.read_ptr_rva(cur)
        if nm_rva is None:
            return None, f"Unreadable RegType name slot at 0x{cur:x}"
        if img.is_pe:
            mf = img.read_ptr_rva(cur + 8)
            sf = img.read_ptr_rva(cur + 16)
            if mf is None or sf is None:
                return None, f"Unreadable PE64 RegType entry at 0x{cur:x}"
            if nm_rva == 0:
                if mf != 0 or sf != 0:
                    return None, f"Non-zero fn pointers in PE64 NULL terminator at 0x{cur:x}"
                return entries, None
        else:
            mf = img.read_ptr_rva(cur + 8)
            adj = img.read_u64_rva(cur + 16)
            sf = img.read_ptr_rva(cur + 24)
            if mf is None or adj is None or sf is None:
                return None, f"Unreadable ELF64 RegType entry at 0x{cur:x}"
            if nm_rva == 0:
                if mf != 0 or adj != 0 or sf != 0:
                    return None, f"Non-zero fields in ELF64 NULL terminator at 0x{cur:x}"
                return entries, None
        nm = img.read_cstr_rva(nm_rva)
        if not nm or not re.match(r"^[A-Za-z_][A-Za-z0-9_]*$", nm):
            return None, f"Invalid method name at 0x{cur:x} (str_rva=0x{nm_rva:x}): {nm!r}"
        if not mf and not sf:
            return None, f"Both mfunc and sfunc NULL for {nm} at 0x{cur:x}"
        is_virt_mf = (
            (not img.is_pe)
            and ((cur + 8) not in img.rel_map)
            and (mf & 1) == 1
            and ((mf - 1) % 8) == 0
            and 0 < mf < 0x400
        )
        if mf and not is_virt_mf and img.sec_of_rva(mf) != ".text":
            return None, f"mfunc 0x{mf:x} for {nm} not in .text (sec={img.sec_of_rva(mf)})"
        if sf and img.sec_of_rva(sf) != ".text":
            return None, f"sfunc 0x{sf:x} for {nm} not in .text (sec={img.sec_of_rva(sf)})"
        if is_virt_mf and not sf:
            kind = "virtual_member"
        else:
            kind = "member" if mf and not sf else ("static" if sf and not mf else "both")
        entry: Dict = {
            "index": idx,
            "entry_rva": cur,
            "name": nm,
            "kind": kind,
            "mfunc_rva": mf,
            "sfunc_rva": sf,
        }
        if not img.is_pe:
            entry["this_adj"] = adj
        entries.append(entry)
        cur += stride
    return None, f"Missing NULL terminator after 512 entries from 0x{table_rva:x}"


def open_binary_image(path: Union[str, pathlib.Path]) -> Union[PE64Image, ELF64Image]:
    p = pathlib.Path(path)
    head = p.read_bytes()[:4]
    if head[:2] == b"MZ":
        return PE64Image(p)
    if head == b"\x7fELF":
        return ELF64Image(p)
    raise ValueError(f"{p}: unrecognized binary format (magic={head!r})")
