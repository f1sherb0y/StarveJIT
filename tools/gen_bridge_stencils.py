#!/usr/bin/env python3
"""Clang ELF64/COFF64 C-bridge stencil generator for StarveJIT Phase 2.

Compiles pure-C Tier-2 cold helper thunks and the Win64 btDbvt::cleanup_midjmp
mid-function ABI adapter with Clang into ELF64/COFF64 object files, extracts
raw .text machine-code stencils and relocation/immediate hole offsets, and
writes (or verifies via --check) vm/src/sj_asm_bridge_stencils.h.
"""

import argparse
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT_HEADER = ROOT / "vm" / "src" / "sj_asm_bridge_stencils.h"
SENT_CURL_I32, SENT_IMM_I32 = -0x2468ACE0, 0x375A5A5A
SENT_BUDGET_U8, SENT_STACKSZ_U8 = 0x5D, 0x53

COLD_C_SRC = r"""
#include <stdint.h>
#define NCSR   __attribute__((no_caller_saved_registers))
#define SYSV   __attribute__((sysv_abi))
#define HIDDEN __attribute__((visibility("hidden")))
HIDDEN SYSV extern void __sj_hole_call_rel32(void);
HIDDEN extern void (SYSV *const __sj_hole_call_rip_ptr)(void);
HIDDEN SYSV extern void __sj_hole_jmp_rel32(void);
HIDDEN NCSR extern void __sj_hole_cont_ncsr(void);
HIDDEN NCSR extern void __sj_hole_exit_ncsr(void);
#ifdef _WIN32
#define SJ_LOAD_CURL(L) __asm__("movq -610839776(%%rbx), %0" : "=r"(L))
#else
#define SJ_LOAD_CURL(L) __asm__("movq -610839776(%%r14), %0" : "=r"(L))
#endif
SYSV void sj_stencil_cold_retf_near(void) {
  __sj_hole_call_rel32();
  __attribute__((musttail)) return __sj_hole_jmp_rel32();
}
SYSV void sj_stencil_cold_retf_far(void) {
  __sj_hole_call_rip_ptr();
  __attribute__((musttail)) return __sj_hole_jmp_rel32();
}
NCSR void sj_stencil_cold_calldepth_check(void) {
  uint8_t *L;
  SJ_LOAD_CURL(L);
  if (__builtin_expect(*(const int32_t *)(L + 0x5d) <= 0x375a5a5a, 0))
    __attribute__((musttail)) return __sj_hole_exit_ncsr();
  __attribute__((musttail)) return __sj_hole_cont_ncsr();
}
NCSR void sj_stencil_cold_calldepth_sub(void) {
  uint8_t *L;
  SJ_LOAD_CURL(L);
  if ((*(const uint32_t *)(L + 0x53) & 0xffff8000u) != 0u)
    *(int32_t *)(L + 0x5d) += 0x375a5a5a;
  __attribute__((musttail)) return __sj_hole_cont_ncsr();
}
"""

WIN64_MIDJMP_C_SRC = r"""
#include <stdint.h>
#define PN     __attribute__((preserve_none))
#define HIDDEN __attribute__((visibility("hidden")))
HIDDEN extern void __sj_hole_fn(void);
HIDDEN PN extern void __sj_hole_end(
    void *a0, void *a1, void *a2, void *a3, uint8_t *a4, int64_t a5);
__attribute__((force_align_arg_pointer))
PN void sj_stencil_win64_bt_dbvt_cleanup_midjmp(
    void *r12_in, void *disp_r13, void *r14_live, void *r15_in,
    uint8_t *bp_rdi, int64_t num_clean_rsi) {
  ((void (*)(uint8_t *, void *, int32_t))(uintptr_t)&__sj_hole_fn)(
      bp_rdi, disp_r13, (int32_t)num_clean_rsi);
  __attribute__((musttail))
  return __sj_hole_end(r12_in, disp_r13, r14_live, r15_in, bp_rdi, num_clean_rsi);
}
"""


def _cstr(buf: bytes, off: int) -> str:
    return buf[off : buf.index(b"\x00", off)].decode("ascii")


def parse_elf64(raw: bytes) -> dict:
    shoff, shentsize, shnum, shstrndx = struct.unpack_from("<Q10xHHH", raw, 40)
    shdrs = [struct.unpack_from("<IIQQQQIIQQ", raw, shoff + i * shentsize) for i in range(shnum)]
    shstr = raw[shdrs[shstrndx][4] : shdrs[shstrndx][4] + shdrs[shstrndx][5]]
    secs = {_cstr(shstr, s[0]): s for s in shdrs}
    sym_s = secs[".symtab"]
    str_s = shdrs[sym_s[6]]
    strtab = raw[str_s[4] : str_s[4] + str_s[5]]
    syms = [_cstr(strtab, struct.unpack_from("<I", raw, sym_s[4] + o)[0]) for o in range(0, sym_s[5], 24)]
    out = {}
    for name, s in secs.items():
        if name.startswith(".text."):
            relocs = {}
            if f".rela{name}" in secs:
                rs = secs[f".rela{name}"]
                for ro in range(0, rs[5], 24):
                    r_off, r_info, _ = struct.unpack_from("<QQq", raw, rs[4] + ro)
                    relocs[syms[r_info >> 32]] = int(r_off)
            out[name[6:]] = (raw[s[4] : s[4] + s[5]], relocs)
    return out


def parse_coff64(raw: bytes) -> dict:
    _, nsecs, _, symoff, nsyms, opthdr, _ = struct.unpack_from("<HHIIIHH", raw, 0)
    stroff, syms, i = symoff + nsyms * 18, {}, 0
    while i < nsyms:
        nm8, _, _, _, _, naux = struct.unpack_from("<8sIhHBB", raw, symoff + i * 18)
        syms[i] = _cstr(raw, stroff + struct.unpack_from("<I", nm8, 4)[0]) if nm8[:4] == b"\0\0\0\0" else nm8.rstrip(b"\0").decode("ascii")
        i += 1 + naux
    out = {}
    for idx in range(nsecs):
        nm8, _, _, rawsz, rawptr, relptr, _, nrel, _, _ = struct.unpack_from("<8sIIIIIIHHI", raw, 20 + opthdr + idx * 40)
        sname = _cstr(raw, stroff + int(nm8[1:].rstrip(b"\0"))) if nm8.startswith(b"/") else nm8.rstrip(b"\0").decode("ascii")
        if sname.startswith(".text$"):
            code, relocs = bytearray(raw[rawptr : rawptr + rawsz]), {}
            for r in range(nrel):
                va, symi, rtype = struct.unpack_from("<IIH", raw, relptr + r * 10)
                relocs[syms[symi]] = int(va)
                code[va : va + (8 if rtype == 1 else 4)] = b"\0" * (8 if rtype == 1 else 4)
            out[sname[6:]] = (bytes(code), relocs)
    return out


def find_unique(code: bytes, needle: bytes, label: str) -> int:
    if code.count(needle) != 1:
        raise RuntimeError(f"{label}: expected unique {needle.hex()} in {code.hex()}")
    return code.index(needle)


def compile_stencils(clang: str) -> str:
    curl_b, imm_b = struct.pack("<i", SENT_CURL_I32), struct.pack("<i", SENT_IMM_I32)
    stk_b = bytes([SENT_STACKSZ_U8]) + struct.pack("<I", 0x8000)
    with tempfile.TemporaryDirectory() as td:
        tp = Path(td)
        (tp / "cold.c").write_text(COLD_C_SRC, encoding="utf-8")
        (tp / "mid.c").write_text(WIN64_MIDJMP_C_SRC, encoding="utf-8")
        common = ["-Os", "-ffunction-sections", "-mgeneral-regs-only", "-mstack-alignment=8", "-fno-asynchronous-unwind-tables"]
        subprocess.run([clang, *common, "--target=x86_64-unknown-linux-gnu", "-c", str(tp / "cold.c"), "-o", str(tp / "e.o")], check=True)
        subprocess.run([clang, *common, "--target=x86_64-w64-mingw32", "-c", str(tp / "cold.c"), "-o", str(tp / "c.o")], check=True)
        subprocess.run([clang, "-O3", "-mcmodel=large", "-ffunction-sections", "-fno-asynchronous-unwind-tables",
                        "--target=x86_64-w64-mingw32", "-c", str(tp / "mid.c"), "-o", str(tp / "m.o")], check=True)
        elf, coff, mid = parse_elf64((tp / "e.o").read_bytes()), parse_coff64((tp / "c.o").read_bytes()), parse_coff64((tp / "m.o").read_bytes())

    for k in ("sj_stencil_cold_retf_near", "sj_stencil_cold_retf_far"):
        if elf[k] != coff[k]:
            raise RuntimeError(f"{k} ELF vs COFF mismatch")

    lines = [
        "/* AUTO-GENERATED by tools/gen_bridge_stencils.py — DO NOT EDIT MANUALLY.",
        "** Verify zero drift via: python3 tools/gen_bridge_stencils.py --check",
        "*/",
        "#ifndef SJ_ASM_BRIDGE_STENCILS_H",
        "#define SJ_ASM_BRIDGE_STENCILS_H",
        "",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "#include <string.h>",
        "",
        "static inline void sj_bridge_patch_i32(uint8_t *base, size_t ofs, int32_t val)",
        "{",
        "  memcpy(base + ofs, &val, sizeof(val));",
        "}",
        "",
        "static inline void sj_bridge_patch_u64(uint8_t *base, size_t ofs, uint64_t val)",
        "{",
        "  memcpy(base + ofs, &val, sizeof(val));",
        "}",
        "",
    ]

    def emit_arr(cname: str, data: bytes, max_sz: int, defs: list) -> None:
        if len(data) > max_sz:
            raise RuntimeError(f"{cname}: {len(data)}B > {max_sz}B budget")
        lines.append(f"static const uint8_t {cname}[{len(data)}] = {{")
        for i in range(0, len(data), 12):
            lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i : i + 12]) + ",")
        lines.append("};")
        lines.extend(f"#define {dn} {dv}u" for dn, dv in defs)
        lines.append("")

    rn_c, rn_r = elf["sj_stencil_cold_retf_near"]
    emit_arr("sj_stencil_cold_retf_near", rn_c, 20, [
        ("SJ_STENCIL_COLD_RETF_NEAR_REL32_CALL", rn_r["__sj_hole_call_rel32"]),
        ("SJ_STENCIL_COLD_RETF_NEAR_REL32_JMP", rn_r["__sj_hole_jmp_rel32"]),
    ])
    rf_c, rf_r = elf["sj_stencil_cold_retf_far"]
    emit_arr("sj_stencil_cold_retf_far", rf_c, 12, [
        ("SJ_STENCIL_COLD_RETF_FAR_PC32_PTR", rf_r["__sj_hole_call_rip_ptr"]),
        ("SJ_STENCIL_COLD_RETF_FAR_REL32_JMP", rf_r["__sj_hole_jmp_rel32"]),
        ("SJ_STENCIL_COLD_RETF_FAR_ADDR64_SLOT", len(rf_c)),
        ("SJ_STENCIL_COLD_RETF_FAR_TOTAL_SIZE", len(rf_c) + 8),
    ])

    for tag, smap in (("SYSV", elf), ("WIN64", coff)):
        cc, cr = bytearray(smap["sj_stencil_cold_calldepth_check"][0]), smap["sj_stencil_cold_calldepth_check"][1]
        oc, oi = find_unique(cc, curl_b, f"chk_{tag}_curl"), find_unique(cc, imm_b, f"chk_{tag}_imm")
        assert cc[oi - 1] == SENT_BUDGET_U8
        cc[oc : oc + 4], cc[oi - 1 : oi + 4] = b"\0" * 4, b"\0" * 5
        emit_arr(f"sj_stencil_cold_calldepth_check_{tag.lower()}", bytes(cc), 32, [
            (f"SJ_STENCIL_CD_CHK_{tag}_DISP32_CURL", oc),
            (f"SJ_STENCIL_CD_CHK_{tag}_DISP8_BUDGET", oi - 1),
            (f"SJ_STENCIL_CD_CHK_{tag}_IMM32_NEED_M1", oi),
            (f"SJ_STENCIL_CD_CHK_{tag}_REL32_CONT", cr["__sj_hole_cont_ncsr"]),
            (f"SJ_STENCIL_CD_CHK_{tag}_REL32_EXIT", cr["__sj_hole_exit_ncsr"]),
        ])
        sc, sr = bytearray(smap["sj_stencil_cold_calldepth_sub"][0]), smap["sj_stencil_cold_calldepth_sub"][1]
        scu, sst, sim = find_unique(sc, curl_b, f"sub_{tag}_curl"), find_unique(sc, stk_b, f"sub_{tag}_stksz"), find_unique(sc, imm_b, f"sub_{tag}_imm")
        assert sc[sim - 1] == SENT_BUDGET_U8
        sc[scu : scu + 4], sc[sst], sc[sim - 1 : sim + 4] = b"\0" * 4, 0, b"\0" * 5
        emit_arr(f"sj_stencil_cold_calldepth_sub_{tag.lower()}", bytes(sc), 32, [
            (f"SJ_STENCIL_CD_SUB_{tag}_DISP32_CURL", scu),
            (f"SJ_STENCIL_CD_SUB_{tag}_DISP8_STACKSZ", sst),
            (f"SJ_STENCIL_CD_SUB_{tag}_DISP8_BUDGET", sim - 1),
            (f"SJ_STENCIL_CD_SUB_{tag}_IMM32_NEG_NFRAMES", sim),
            (f"SJ_STENCIL_CD_SUB_{tag}_REL32_CONT", sr["__sj_hole_cont_ncsr"]),
        ])

    mc, mr = mid["sj_stencil_win64_bt_dbvt_cleanup_midjmp"]
    emit_arr("sj_stencil_win64_bt_dbvt_cleanup_midjmp", mc, 64, [
        ("SJ_STENCIL_WIN64_DBVT_CLEANUP_ADDR64_FN", mr["__sj_hole_fn"]),
        ("SJ_STENCIL_WIN64_DBVT_CLEANUP_ADDR64_END", mr["__sj_hole_end"]),
    ])
    lines.append("#endif /* SJ_ASM_BRIDGE_STENCILS_H */\n")
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--clang", default="clang")
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    gen = compile_stencils(args.clang)
    if args.check:
        if not OUT_HEADER.is_file() or OUT_HEADER.read_text(encoding="utf-8") != gen:
            print(f"[FAIL] {OUT_HEADER.relative_to(ROOT)} drifted; re-run tools/gen_bridge_stencils.py", file=sys.stderr)
            sys.exit(1)
        print(f"[OK] {OUT_HEADER.relative_to(ROOT)} matches Clang stencil output (0 drift)")
    else:
        OUT_HEADER.write_text(gen, encoding="utf-8")
        print(f"[OK] Wrote {OUT_HEADER.relative_to(ROOT)} ({len(gen.splitlines())} lines)")


if __name__ == "__main__":
    main()
