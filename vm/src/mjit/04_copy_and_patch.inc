/* ======================================================================== */
/* == Section 4: Pure-C Copy-and-Patch Stencil Linker & Bytecode Compiler == */
/* ======================================================================== */

#define MJIT_NOP_BYTE  0x90u

#if defined(SJ_VERIFIER) && LJ_TARGET_X64 && LJ_HASJIT
/* Post-patch x86-64 MCode verifier for per-arena bridges & compiled MJIT methods!
** Verifies:
**  1. Complete x86-64 decode of `[code .. code + len)` (zero unknown/truncated/INT3 bytes).
**  2. Every internal relative JMP/Jcc/CALL lands on an exact instruction boundary.
**  3. Exact CFG fixed-point `RSP % 16` tracking from all entry points (`rsp_mod16 == 8`),
**     proving `RSP % 16 == 0` at every direct/indirect `CALL` instruction!
**  4. Every `movabs rax, target; call rax` passes `!sj_mcv_callee_reads_rax(target)`. */
static void sj_mjit_verify_mcode(const uint8_t *code, size_t len,
                                 const uint32_t *entries, size_t nentries,
                                 const char *label)
{
  size_t bitset_sz, max_insns, ninsns = 0, off = 0, i;
  uint8_t *insn_starts, *rsp_seen, *rsp_val;
  uint32_t *offs, *ofs2idx, *work;
  size_t whead = 0, wtail = 0;
  SJX64Insn *insns;

  (void)sj_mcode_verify_trace;
  sj_mcv_init_once();
  if (!g_sj_mcv_enabled || len == 0) return;

  bitset_sz = (len + 7u) >> 3;
  max_insns = len + 4u;
  insn_starts = (uint8_t *)calloc(bitset_sz, 1);
  rsp_seen = (uint8_t *)calloc(max_insns, 1);
  rsp_val = (uint8_t *)calloc(max_insns, 1);
  offs = (uint32_t *)malloc(max_insns * sizeof(uint32_t));
  ofs2idx = (uint32_t *)malloc((len + 1u) * sizeof(uint32_t));
  work = (uint32_t *)malloc(max_insns * sizeof(uint32_t));
  insns = (SJX64Insn *)malloc(max_insns * sizeof(SJX64Insn));
  if (!insn_starts || !rsp_seen || !rsp_val || !offs || !ofs2idx || !work || !insns) {
    free(insn_starts); free(rsp_seen); free(rsp_val);
    free(offs); free(ofs2idx); free(work); free(insns);
    return;
  }
  memset(ofs2idx, 0xff, (len + 1u) * sizeof(uint32_t));

  while (off < len) {
    SJX64Insn ins;
    int ilen = sj_x64_decode(code + off, len - off, &ins);
    if (ilen <= 0 || off + (size_t)ilen > len || ins.is_int3) {
      fprintf(stderr,
              "[SJ-MJIT-VERIFY FAIL] DECODE/INT3 in %s at +0x%zx (bytes=%02x %02x %02x %02x)\n",
              label, off, code[off],
              (off + 1 < len) ? code[off + 1] : 0,
              (off + 2 < len) ? code[off + 2] : 0,
              (off + 3 < len) ? code[off + 3] : 0);
      fflush(stderr);
      abort();
    }
    insn_starts[off >> 3] |= (uint8_t)(1u << (off & 7u));
    ofs2idx[off] = (uint32_t)ninsns;
    insns[ninsns] = ins;
    offs[ninsns] = (uint32_t)off;
    ninsns++;
    g_sj_mcv_stats.insns_decoded++;
    off += (size_t)ilen;
  }

  for (i = 0; i < ninsns; i++) {
    const SJX64Insn *ins = &insns[i];
    uintptr_t pc = (uintptr_t)code + offs[i];
    uintptr_t next_pc = pc + ins->len;
    if (ins->is_rel_branch) {
      uintptr_t tgt = (uintptr_t)((intptr_t)next_pc + (intptr_t)ins->disp32);
      g_sj_mcv_stats.branches_checked++;
      if (tgt >= (uintptr_t)code && tgt < (uintptr_t)code + len) {
        size_t trel = (size_t)(tgt - (uintptr_t)code);
        if (!(insn_starts[trel >> 3] & (1u << (trel & 7u)))) {
          fprintf(stderr,
                  "[SJ-MJIT-VERIFY FAIL] BRANCH_MID_INSN in %s at +0x%x -> +0x%zx\n",
                  label, offs[i], trel);
          fflush(stderr);
          abort();
        }
      }
    }
    if (ins->is_movabs_rax && i + 1 < ninsns && insns[i + 1].is_call_rax &&
        offs[i + 1] == offs[i] + ins->len) {
      uintptr_t r_pc = 0;
      g_sj_mcv_stats.far_calls_checked++;
      if (sj_mcv_callee_reads_rax((uintptr_t)ins->imm64, &r_pc)) {
        fprintf(stderr,
                "[SJ-MJIT-VERIFY FAIL] FAR_CALL_RAX_CLOBBER in %s at +0x%x -> 0x%llx\n",
                label, offs[i], (unsigned long long)ins->imm64);
        fflush(stderr);
        abort();
      }
    }
  }

  /* Seed CFG `RSP % 16 == 8` at every function/stencil entry offset. */
  for (i = 0; i < nentries; i++) {
    if (entries[i] < len && ofs2idx[entries[i]] != UINT32_MAX) {
      uint32_t idx0 = ofs2idx[entries[i]];
      if (!rsp_seen[idx0]) {
        rsp_seen[idx0] = 1;
        rsp_val[idx0] = 8;
        work[wtail++] = idx0;
      }
    }
  }

  while (whead < wtail) {
    uint32_t idx = work[whead++];
    const SJX64Insn *ins = &insns[idx];
    const uint8_t *raw = code + offs[idx];
    int32_t eff_delta = ins->rsp_delta32;
    /* Clang may adjust RSP without clobbering EFLAGS via `lea disp(%rsp), %rsp`
    ** (`48 8d 64 24 ib` or `48 8d a4 24 id`), which `sj_x64_decode` leaves at 0. */
    if (eff_delta == 0) {
      if (ins->len == 5 && raw[0] == 0x48 && raw[1] == 0x8d &&
          raw[2] == 0x64 && raw[3] == 0x24) {
        eff_delta = (int32_t)(int8_t)raw[4];
      } else if (ins->len == 8 && raw[0] == 0x48 && raw[1] == 0x8d &&
                 raw[2] == 0xa4 && raw[3] == 0x24) {
        memcpy(&eff_delta, raw + 4, 4);
      }
    }
    uint8_t cur_rsp = rsp_val[idx];
    uint8_t next_rsp = (uint8_t)((cur_rsp + (eff_delta & 15)) & 15);
    uintptr_t pc = (uintptr_t)code + offs[idx];
    uintptr_t next_pc = pc + ins->len;

    if (ins->is_rel_branch == 2 || ins->is_indirect_call) {
      g_sj_mcv_stats.calls_checked++;
      if (cur_rsp != 0) {
        fprintf(stderr,
                "[SJ-MJIT-VERIFY FAIL] RSP_ALIGN in %s at +0x%x (RSP mod 16 = %u, expected 0)\n",
                label, offs[idx], (unsigned)cur_rsp);
        fflush(stderr);
        abort();
      }
      if (ins->is_rel_branch == 2) {
        uintptr_t tgt = (uintptr_t)((intptr_t)next_pc + (intptr_t)ins->disp32);
        if (tgt >= (uintptr_t)code && tgt < (uintptr_t)code + len) {
          uint32_t tidx = ofs2idx[tgt - (uintptr_t)code];
          if (tidx != UINT32_MAX && !rsp_seen[tidx]) {
            rsp_seen[tidx] = 1;
            rsp_val[tidx] = 8;
            work[wtail++] = tidx;
          }
        }
      }
    } else if (ins->is_rel_branch == 1) {
      uintptr_t tgt = (uintptr_t)((intptr_t)next_pc + (intptr_t)ins->disp32);
      if (tgt >= (uintptr_t)code && tgt < (uintptr_t)code + len) {
        uint32_t tidx = ofs2idx[tgt - (uintptr_t)code];
        if (tidx != UINT32_MAX) {
          if (!rsp_seen[tidx]) {
            rsp_seen[tidx] = 1;
            rsp_val[tidx] = next_rsp;
            work[wtail++] = tidx;
          } else if (rsp_val[tidx] != next_rsp) {
            fprintf(stderr,
                    "[SJ-MJIT-VERIFY FAIL] RSP_JOIN_MISMATCH in %s at +0x%x (%u vs %u)\n",
                    label, offs[tidx], (unsigned)rsp_val[tidx], (unsigned)next_rsp);
            fflush(stderr);
            abort();
          }
        }
      }
    }

    if (!ins->is_ret_or_jmp && idx + 1 < ninsns) {
      if (!rsp_seen[idx + 1]) {
        rsp_seen[idx + 1] = 1;
        rsp_val[idx + 1] = next_rsp;
        work[wtail++] = idx + 1;
      } else if (rsp_val[idx + 1] != next_rsp) {
        /* Skip unreachable NOP padding between separate entry blocks. */
        if (code[offs[idx + 1]] != MJIT_NOP_BYTE) {
          fprintf(stderr,
                  "[SJ-MJIT-VERIFY FAIL] RSP_FALL_MISMATCH in %s at +0x%x (%u vs %u)\n",
                  label, offs[idx + 1], (unsigned)rsp_val[idx + 1], (unsigned)next_rsp);
          fflush(stderr);
          abort();
        }
      }
    }
  }

  g_sj_mcv_stats.traces_checked++;
  free(insn_starts);
  free(rsp_seen);
  free(rsp_val);
  free(offs);
  free(ofs2idx);
  free(work);
  free(insns);
}
#endif

#if !LJ_ABI_WIN
/* Append one 8-byte-aligned DWARF `"zR"` FDE record into `mem[*pos_io..]`. */
static void mjit_emit_dwarf_fde(uint8_t *mem, uint32_t *pos_io,
                                uint32_t code_beg, uint32_t code_range,
                                const uint8_t *insns, size_t insn_len)
{
  uint32_t start = *pos_io;
  uint32_t body_end = start + 17u + (uint32_t)insn_len;
  uint32_t end = (body_end + 7u) & ~7u;
  uint32_t fde_len = (end - start) - 4u;
  uint32_t cie_back = start + 4u;
  int32_t pc_rel = (int32_t)code_beg - (int32_t)(start + 8u);
  memset(mem + start, 0, end - start);
  memcpy(mem + start, &fde_len, 4);
  memcpy(mem + start + 4u, &cie_back, 4);
  memcpy(mem + start + 8u, &pc_rel, 4);
  memcpy(mem + start + 12u, &code_range, 4);
  mem[start + 16u] = 0u;
  memcpy(mem + start + 17u, insns, insn_len);
  *pos_io = end;
}
#endif

/* Copy & patch one standalone bridge stencil (`sj_arena_ext_bridge`, `sj_arena_osr_exit`). */
static uint32_t mjit_copy_arena_bridge(SJMjitArena *a, SJMJitStencilId sid)
{
  const SJMJitStencil *st = &sj_mjit_stencils[sid];
  uint32_t ofs = (uint32_t)a->used;
  uint8_t *dst = a->base + ofs;
  uint32_t aligned_sz = ((uint32_t)st->size + 15u) & ~15u;
  uint32_t i;
  memcpy(dst, st->code, st->size);
  if (aligned_sz > st->size)
    memset(dst + st->size, MJIT_NOP_BYTE, aligned_sz - st->size);
  for (i = 0; i < st->nrelocs; i++) {
    const SJMJitReloc *r = &st->relocs[i];
    uintptr_t addr = sj_mjit_resolve_ext_sym(r->sym);
    lj_assertX(addr != 0u && r->kind == SJ_REL_U64, "unexpected arena bridge reloc");
    {
      uint64_t val = (uint64_t)addr + (uint64_t)(int64_t)r->addend;
      memcpy(dst + r->offset, &val, 8);
    }
  }
#if defined(SJ_VERIFIER) && LJ_TARGET_X64 && LJ_HASJIT
  {
    uint32_t ent0 = 0u;
    sj_mjit_verify_mcode(dst, st->size, &ent0, 1u, "arena_bridge");
  }
#endif
  a->used += aligned_sz;
  return ofs;
}

/* Initialize per-arena entry/OSR bridges and register compiler-extracted unwind tables! */
static int mjit_arena_init_bridges_and_eh(SJMjitArena *a)
{
  uint8_t *mem = a->base;
  size_t sz = a->size;
  if (a->used + 256u > sz) return 0;

  a->ext_bridge_ofs = mjit_copy_arena_bridge(a, SJ_STENCIL_sj_arena_ext_bridge);
  a->osr_exit_ofs = mjit_copy_arena_bridge(a, SJ_STENCIL_sj_arena_osr_exit);
  a->methods_ofs = (uint32_t)a->used;

#if SJ_PROF_MCODE
  sj_prof_mcode(SJ_CODE_STUB, STUB_EXT_BRIDGE, mem + a->ext_bridge_ofs,
                a->osr_exit_ofs - a->ext_bridge_ofs, NULL, NULL, 0);
  sj_prof_mcode(SJ_CODE_STUB, STUB_OSR_EXIT, mem + a->osr_exit_ofs,
                a->methods_ofs - a->osr_exit_ofs, NULL, NULL, 0);
#endif

#if LJ_ABI_WIN
  {
    RUNTIME_FUNCTION *rfs = (RUNTIME_FUNCTION *)mem;
    LJ_STATIC_ASSERT(MJIT_WIN64_UW_EXT_OFS + sizeof(sj_mjit_win64_uw_sj_arena_ext_bridge) <= MJIT_WIN64_UW_OSR_OFS);
    LJ_STATIC_ASSERT(MJIT_WIN64_UW_OSR_OFS + sizeof(sj_mjit_win64_uw_sj_arena_osr_exit) <= MJIT_WIN64_UW_SHL_OFS);
    LJ_STATIC_ASSERT(MJIT_WIN64_UW_SHL_OFS + sizeof(sj_mjit_win64_uw_sj_method_shell) <= MJIT_EH_HEADER_SIZE);
    memset(mem, 0, MJIT_EH_HEADER_SIZE);
    memcpy(mem + MJIT_WIN64_UW_EXT_OFS, sj_mjit_win64_uw_sj_arena_ext_bridge,
           sizeof(sj_mjit_win64_uw_sj_arena_ext_bridge));
    memcpy(mem + MJIT_WIN64_UW_OSR_OFS, sj_mjit_win64_uw_sj_arena_osr_exit,
           sizeof(sj_mjit_win64_uw_sj_arena_osr_exit));
    memcpy(mem + MJIT_WIN64_UW_SHL_OFS, sj_mjit_win64_uw_sj_method_shell,
           sizeof(sj_mjit_win64_uw_sj_method_shell));
    rfs[0].BeginAddress = a->ext_bridge_ofs;
    rfs[0].EndAddress   = a->osr_exit_ofs;
    rfs[0].UnwindData   = MJIT_WIN64_UW_EXT_OFS;
    rfs[1].BeginAddress = a->osr_exit_ofs;
    rfs[1].EndAddress   = a->methods_ofs;
    rfs[1].UnwindData   = MJIT_WIN64_UW_OSR_OFS;
    rfs[2].BeginAddress = a->methods_ofs;
    rfs[2].EndAddress   = (DWORD)sz;
    rfs[2].UnwindData   = MJIT_WIN64_UW_SHL_OFS;
    if (!RtlAddFunctionTable(rfs, 3u, (DWORD64)(uintptr_t)mem))
      return 0;
    a->eh_registered = 1;
#ifdef LUA_USE_ASSERT
    {
      DWORD64 ibase = 0;
      lj_assertX(RtlLookupFunctionEntry((DWORD64)(uintptr_t)(mem + a->ext_bridge_ofs + 1u), &ibase, NULL) != NULL,
                 "bad Win64 MJIT SEH table (ext_bridge)");
      lj_assertX(RtlLookupFunctionEntry((DWORD64)(uintptr_t)(mem + a->osr_exit_ofs + 1u), &ibase, NULL) != NULL,
                 "bad Win64 MJIT SEH table (osr_exit)");
      lj_assertX(RtlLookupFunctionEntry((DWORD64)(uintptr_t)(mem + a->methods_ofs + 1u), &ibase, NULL) != NULL,
                 "bad Win64 MJIT SEH table (methods)");
    }
#endif
  }
#else
  {
    uint32_t pos = (uint32_t)sizeof(sj_mjit_eh_cie);
    memset(mem, 0, MJIT_EH_HEADER_SIZE);
    memcpy(mem, sj_mjit_eh_cie, sizeof(sj_mjit_eh_cie));
    mjit_emit_dwarf_fde(mem, &pos, a->ext_bridge_ofs,
                        a->osr_exit_ofs - a->ext_bridge_ofs,
                        sj_mjit_eh_fde_sj_arena_ext_bridge,
                        sizeof(sj_mjit_eh_fde_sj_arena_ext_bridge));
    mjit_emit_dwarf_fde(mem, &pos, a->osr_exit_ofs,
                        a->methods_ofs - a->osr_exit_ofs,
                        sj_mjit_eh_fde_sj_arena_osr_exit,
                        sizeof(sj_mjit_eh_fde_sj_arena_osr_exit));
    mjit_emit_dwarf_fde(mem, &pos, a->methods_ofs,
                        (uint32_t)sz - a->methods_ofs,
                        sj_mjit_eh_fde_sj_method_shell,
                        sizeof(sj_mjit_eh_fde_sj_method_shell));
    if (pos + 4u > MJIT_EH_HEADER_SIZE)
      return 0;
  }
#if LJ_UNWIND_EXT
  __register_frame(mem);
  a->eh_registered = 1;
#ifdef LUA_USE_ASSERT
  {
    struct dwarf_eh_bases ehb;
    lj_assertX(_Unwind_Find_FDE(mem + a->ext_bridge_ofs + 1u, &ehb),
               "bad MJIT DWARF FDE (ext_bridge)");
    lj_assertX(_Unwind_Find_FDE(mem + a->osr_exit_ofs + 1u, &ehb),
               "bad MJIT DWARF FDE (osr_exit)");
    lj_assertX(_Unwind_Find_FDE(mem + a->methods_ofs + 1u, &ehb),
               "bad MJIT DWARF FDE (methods)");
  }
#endif
#endif
#endif
  return 1;
}

/* -- Copy-and-Patch Buffer & Relocation Structures ----------------------- */

enum {
  MJIT_FX_HOT_OFS = 1,	/* Target is exact offset in `hot` buffer. */
  MJIT_FX_COLD_OFS = 2,	/* Target is exact offset in `cold` buffer. */
  MJIT_FX_BC_PC = 3,	/* Target is `c->bc_off[target_val]`. */
  MJIT_FX_ARENA_EXT = 4,/* Target is `arena->base + arena->ext_bridge_ofs`. */
  MJIT_FX_ARENA_OSR = 5	/* Target is `arena->base + arena->osr_exit_ofs`. */
};

typedef struct MjitRelFixup {
  uint32_t patch_ofs;
  uint32_t target_val;
  int32_t  addend;
  uint8_t  in_cold;
  uint8_t  kind;
} MjitRelFixup;

typedef struct MjitBuf {
  uint8_t *data;
  uint32_t len;
  uint32_t cap;
} MjitBuf;

typedef struct MjitPatchArgs {
  uint32_t u32[4];
  uint64_t u64[4];
  uint32_t target_bc;
  uint32_t target2_bc;
  uint32_t cold_ofs;
  uint32_t cold2_ofs;
  uint32_t cont_next_hot_ofs;
  uint8_t  cont_next_is_bc;
} MjitPatchArgs;

typedef struct MjitCtx {
  lua_State *L;
  GCproto *pt;
  const BCIns *bc;
  uint32_t sizebc;
  MjitBuf hot;
  MjitBuf cold;
  MjitRelFixup *fixups;
  uint32_t nfixups;
  uint32_t capfixups;
  int oom;
  int32_t *bc_off;
  uint8_t *is_target;
  int acc_slot;		/* Bytecode slot whose value is live in the `acc` register. */
  int acc_alias;	/* Second slot holding the same value (`BC_MOV ra, rd`). */
  SJMjitGGetIC *gget_ics;
  uint32_t gget_ic_next;
  uint32_t ngget_ics;
  SJMjitCallIC *call_ics;
  uint32_t call_ic_next;
  uint32_t ncall_ics;
  SJMjitIC *tab_ics;
  uint32_t tab_ic_next;
  uint32_t ntab_ics;
} MjitCtx;

static uint8_t *mjit_buf_reserve(MjitCtx *c, MjitBuf *b, uint32_t need)
{
  if (LJ_UNLIKELY(b->len + need > b->cap)) {
    uint32_t ncap = b->cap ? b->cap * 2u : 2048u;
    uint8_t *nd;
    while (ncap < b->len + need) ncap *= 2u;
    nd = (uint8_t *)realloc(b->data, ncap);
    if (!nd) { c->oom = 1; return NULL; }
    b->data = nd;
    b->cap = ncap;
  }
  return b->data + b->len;
}

static void mjit_pad_nops_to(MjitCtx *c, MjitBuf *b, uint32_t target_len)
{
  if (b->len < target_len) {
    uint32_t pad = target_len - b->len;
    uint8_t *p = mjit_buf_reserve(c, b, pad);
    if (!p) return;
    memset(p, MJIT_NOP_BYTE, pad);
    b->len = target_len;
  }
}

static void mjit_add_rel_fixup(MjitCtx *c, int in_cold, uint32_t patch_ofs,
                               uint8_t kind, uint32_t target_val, int32_t addend)
{
  if (LJ_UNLIKELY(c->nfixups >= c->capfixups)) {
    uint32_t ncap = c->capfixups ? c->capfixups * 2u : 64u;
    MjitRelFixup *nf = (MjitRelFixup *)realloc(c->fixups, ncap * sizeof(MjitRelFixup));
    if (!nf) { c->oom = 1; return; }
    c->fixups = nf;
    c->capfixups = ncap;
  }
  {
    MjitRelFixup *f = &c->fixups[c->nfixups++];
    f->patch_ofs = patch_ofs;
    f->target_val = target_val;
    f->addend = addend;
    f->in_cold = (uint8_t)in_cold;
    f->kind = kind;
  }
}

/* Core Copy-and-Patch operation: `memcpy` stencil bytes + patch 4B/8B holes! */
static uint32_t mjit_emit_stencil(MjitCtx *c, int in_cold, SJMJitStencilId sid,
                                  const MjitPatchArgs *pa)
{
  const SJMJitStencil *st = &sj_mjit_stencils[sid];
  MjitBuf *b = in_cold ? &c->cold : &c->hot;
  uint32_t base_ofs = b->len;
  uint8_t *dst = mjit_buf_reserve(c, b, st->size);
  uint32_t i;
  if (!dst) return base_ofs;
  memcpy(dst, st->code, st->size);
  b->len += st->size;

  for (i = 0; i < st->nrelocs; i++) {
    const SJMJitReloc *r = &st->relocs[i];
    uint32_t pofs = base_ofs + r->offset;
    uint8_t sym = r->sym;

    if (r->kind == SJ_REL_U32) {
      uint32_t hv = 0u;
      if (sym >= SJ_SYM_HOLE_U32_0 && sym <= SJ_SYM_HOLE_U32_3)
        hv = pa->u32[sym - SJ_SYM_HOLE_U32_0];
      else
        hv = (uint32_t)sj_mjit_resolve_ext_sym(sym);
      hv += (uint32_t)r->addend;
      memcpy(b->data + pofs, &hv, 4);
    } else if (r->kind == SJ_REL_U64) {
      uint64_t hv = 0ULL;
      if (sym >= SJ_SYM_HOLE_U64_0 && sym <= SJ_SYM_HOLE_U64_3)
        hv = pa->u64[sym - SJ_SYM_HOLE_U64_0];
      else
        hv = (uint64_t)sj_mjit_resolve_ext_sym(sym);
      hv += (uint64_t)(int64_t)r->addend;
      memcpy(b->data + pofs, &hv, 8);
    } else if (r->kind == SJ_REL_PC32) {
      switch ((SJMJitSymId)sym) {
      case SJ_SYM_BODY_ENTRY:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_HOT_OFS, MJIT_BODY_ENTRY_OFS, r->addend);
        break;
      case SJ_SYM_ARENA_EXT_BRIDGE:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_ARENA_EXT, 0u, r->addend);
        break;
      case SJ_SYM_CONT_OSR_EXIT:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_ARENA_OSR, 0u, r->addend);
        break;
      case SJ_SYM_CONT_COLD:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_COLD_OFS, pa->cold_ofs, r->addend);
        break;
      case SJ_SYM_CONT_COLD2:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_COLD_OFS, pa->cold2_ofs, r->addend);
        break;
      case SJ_SYM_CONT_TARGET:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_BC_PC, pa->target_bc, r->addend);
        break;
      case SJ_SYM_CONT_TARGET2:
        mjit_add_rel_fixup(c, in_cold, pofs, MJIT_FX_BC_PC, pa->target2_bc, r->addend);
        break;
      case SJ_SYM_CONT_NEXT:
        if (!in_cold) {
          mjit_add_rel_fixup(c, 0, pofs, MJIT_FX_HOT_OFS, base_ofs + st->size, r->addend);
        } else if (pa->cont_next_is_bc) {
          mjit_add_rel_fixup(c, 1, pofs, MJIT_FX_BC_PC, pa->cont_next_hot_ofs, r->addend);
        } else {
          mjit_add_rel_fixup(c, 1, pofs, MJIT_FX_HOT_OFS, pa->cont_next_hot_ofs, r->addend);
        }
        break;
      default:
        c->oom = 1;
        break;
      }
    }
  }
  return base_ofs;
}

static LJ_AINLINE uint64_t m_tag_gc(const void *ptr, uint32_t tp)
{
  return (uint64_t)(uintptr_t)ptr | ((uint64_t)tp << 47);
}

static LJ_AINLINE uint64_t m_pri_bits(uint32_t d)
{
  return ~((uint64_t)d << 47);
}

static BCIns mjit_orig_loop_ins(global_State *g, BCIns ins)
{
#if LJ_HASJIT
  BCOp op = bc_op(ins);
  if (op == BC_JFORL || op == BC_JITERL || op == BC_JLOOP) {
    jit_State *J = G2J(g);
    TraceNo tr = (TraceNo)bc_d(ins);
    if (tr > 0 && tr < J->sizetrace && traceref(J, tr) != NULL)
      return traceref(J, tr)->startins;
  }
#else
  UNUSED(g);
#endif
  return ins;
}

static void mjit_emit_osr_imm(MjitCtx *c, int in_cold, uint32_t bc_idx)
{
  MjitPatchArgs pa;
  memset(&pa, 0, sizeof(pa));
  pa.u64[0] = (uint64_t)(uintptr_t)(c->bc + bc_idx);
  (void)mjit_emit_stencil(c, in_cold, SJ_STENCIL_stencil_osr_imm, &pa);
}

static void mjit_emit_loop_t2(MjitCtx *c, uint32_t pc_idx, BCOp orig_op, BCOp interp_op)
{
  MjitPatchArgs pa, cpa;
  memset(&pa, 0, sizeof(pa));
  memset(&cpa, 0, sizeof(cpa));

  if (c->pt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME || sj_mjit_no_t2) {
    /* Bridged protos and `STARVEJIT_TRACE=0` (Tier-1.5-only) loops keep only the
    ** `sj_mjit_active` hook/deopt guard, with no Tier-2 hotcount promotion. */
    pa.cold_ofs = c->cold.len;
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_loop_bridge_guard, &pa);
    mjit_emit_osr_imm(c, 1, pc_idx);
    return;
  }

  pa.u32[0] = (uint32_t)orig_op;
  pa.u32[1] = (uint32_t)((((uintptr_t)(c->bc + pc_idx + 1u)) >> 1) & HOTCOUNT_PCMASK);
  pa.u64[0] = (uint64_t)(uintptr_t)(c->bc + pc_idx);
  pa.cold_ofs = c->cold.len;
  pa.cold2_ofs = c->cold.len;
  (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_loop_t2_hotcount, &pa);

  cpa.u32[0] = (uint32_t)orig_op | ((uint32_t)interp_op << 8);
  cpa.u64[0] = (uint64_t)(uintptr_t)(c->bc + pc_idx);
  cpa.cont_next_hot_ofs = c->hot.len;
  (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_loop_t2_cold, &cpa);
}

/* Handle fused comparison + `BC_JMP` at `pc + 1`, preserving direct jump targets into `pc + 1`. */
static void mjit_finish_fused_jmp(MjitCtx *c, uint32_t *pc_io)
{
  uint32_t pc = *pc_io;
  if (pc + 1u < c->sizebc) {
    if (!c->is_target[pc + 1u]) {
      c->bc_off[pc + 1u] = (int32_t)c->hot.len;
      *pc_io = pc + 1u;
    } else {
      MjitPatchArgs jpa;
      memset(&jpa, 0, sizeof(jpa));
      jpa.target_bc = pc + 2u;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_JMP, &jpa);
    }
  }
}

/* Is `slot`'s current value guaranteed live in the `acc` register on entry? */
static LJ_AINLINE int mjit_acc_has(const MjitCtx *c, uint32_t slot)
{
  return c->acc_slot == (int)slot || c->acc_alias == (int)slot;
}

static int mjit_compile_proto(MjitCtx *c)
{
  global_State *g = G(c->L);
  GCproto *pt = c->pt;
  const BCIns *bc = c->bc;
  uint32_t sizebc = c->sizebc;
  uint32_t pc;
  int is_vararg = (pt->flags & PROTO_VARARG) != 0;

  for (pc = 1; pc < sizebc; pc++) {
    BCIns ins = bc[pc];
    BCOp op = bc_op(ins);
    switch (op) {
    case BC_JMP: case BC_UCLO:
    case BC_FORI: case BC_JFORI:
    case BC_FORL: case BC_IFORL: case BC_JFORL:
    case BC_ITERL: case BC_IITERL: case BC_JITERL:
    case BC_ISNEXT: {
      BCIns oins = mjit_orig_loop_ins(g, ins);
      int32_t tgt = (int32_t)pc + 1 + (int32_t)bc_j(oins);
      if (tgt >= 1 && (uint32_t)tgt < sizebc)
        c->is_target[tgt] = 1;
      break;
    }
    default:
      break;
    }
  }

  /* ---- 1. External Entry Thunk (`entry + 0`) + Method Frame Shell (`entry + 16`) ---- */
  c->bc_off[0] = 0;
  {
    MjitPatchArgs pa;
    memset(&pa, 0, sizeof(pa));
    pa.u64[0] = (uint64_t)(uintptr_t)pt;
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_ext_entry, &pa);
    mjit_pad_nops_to(c, &c->hot, MJIT_INT_ENTRY_OFS);
    memset(&pa, 0, sizeof(pa));
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_sj_method_shell, &pa);
    mjit_pad_nops_to(c, &c->hot, MJIT_BODY_ENTRY_OFS);
  }

  /* ---- 2. Prologue Stack/Budget Guard, Nil Param Padding & Tier-2 Countdown ---- */
  {
    MjitPatchArgs pa, cpa;
    memset(&pa, 0, sizeof(pa));
    memset(&cpa, 0, sizeof(cpa));
    pa.u32[0] = (uint32_t)pt->framesize * 8u;
    pa.cold_ofs = c->cold.len;
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_prologue_check, &pa);

    cpa.u32[0] = (uint32_t)pt->framesize;
    cpa.u64[0] = (uint64_t)(uintptr_t)(bc + 1);
    cpa.cont_next_hot_ofs = c->hot.len;
    (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_prologue_growstack_cold, &cpa);
  }

  if (!is_vararg && pt->numparams > 0) {
    MjitPatchArgs pa;
    memset(&pa, 0, sizeof(pa));
    pa.u32[0] = (uint32_t)pt->numparams;
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_prologue_pad_params, &pa);
  }

  if (!is_vararg && g->sj_mjit_t2_hotfunc > 0 &&
      !(pt->flags & PROTO_NOJIT) &&
      !(pt->sj_mjit_flags & SJ_MJIT_F_NO_T2_FUNC) &&
      ((pt->flags & 0xe0u) < PROTO_CLC_POLY)) {
    MjitPatchArgs pa, cpa;
    memset(&pa, 0, sizeof(pa));
    memset(&cpa, 0, sizeof(cpa));
    pa.u64[0] = (uint64_t)(uintptr_t)&pt->sj_mjit_t2_cnt;
    pa.cold_ofs = c->cold.len;
    (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_prologue_t2_cnt, &pa);

    cpa.cont_next_hot_ofs = c->hot.len;
    (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_prologue_t2_promote_cold, &cpa);
  }

  /* ---- 3. Main Single-Pass Copy-and-Patch Bytecode Loop ---- */
  c->acc_slot = -1;
  c->acc_alias = -1;
  for (pc = 1; pc < sizebc; pc++) {
    BCIns ins = bc[pc];
    BCOp op = bc_op(ins);
    uint32_t ra, rb, rc, rd;
    int next_acc = -1, next_alias = -1;
    MjitPatchArgs pa, cpa;

    if (c->oom) return 0;
    c->bc_off[pc] = (int32_t)c->hot.len;
    if (c->is_target[pc]) c->acc_slot = c->acc_alias = -1;

    if (LJ_UNLIKELY(op == BC_JLOOP)) {
      ins = mjit_orig_loop_ins(g, ins);
      op = bc_op(ins);
      if (LJ_UNLIKELY(op == BC_JLOOP)) {
        mjit_emit_osr_imm(c, 0, pc);
        c->acc_slot = c->acc_alias = -1;
        continue;
      }
    }
    ra = bc_a(ins);
    rb = bc_b(ins);
    rc = bc_c(ins);
    rd = bc_d(ins);
    memset(&pa, 0, sizeof(pa));
    memset(&cpa, 0, sizeof(cpa));

    switch (op) {

    /* -- Moves & Constants ---------------------------------------------- */
    case BC_MOV:
      pa.u32[0] = ra * 8u;
      if (mjit_acc_has(c, rd)) {
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_MOV_acc, &pa);
      } else {
        pa.u32[1] = rd * 8u;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_MOV, &pa);
      }
      next_acc = (int)ra;
      next_alias = (int)rd;  /* `acc == base[ra] == base[rd]` (method `MOV func+2, obj`). */
      break;

    case BC_KSHORT: {
      TValue tv;
      tv.n = (double)(int16_t)rd;
      pa.u32[0] = ra * 8u;
      pa.u64[0] = tv.u64;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KCONST64, &pa);
      next_acc = (int)ra;
      break;
    }

    case BC_KNUM:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KNUM, &pa);
      next_acc = (int)ra;
      break;

    case BC_KSTR:
      pa.u32[0] = ra * 8u;
      pa.u64[0] = m_tag_gc(proto_kgc(pt, ~(ptrdiff_t)rd), LJ_TSTR);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KCONST64, &pa);
      next_acc = (int)ra;
      break;

    case BC_KPRI:
      pa.u32[0] = ra * 8u;
      if (rd == 0u) {
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KNIL_1, &pa);
      } else {
        pa.u64[0] = m_pri_bits(rd);
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KCONST64, &pa);
      }
      next_acc = (int)ra;
      break;

    case BC_KNIL:
      if (rd == ra) {
        pa.u32[0] = ra * 8u;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KNIL_1, &pa);
        next_acc = (int)ra;
      } else {
        pa.u32[0] = ra * 8u;
        pa.u32[1] = rd - ra + 1u;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KNIL_range, &pa);
      }
      break;

    case BC_KEXT0: case BC_KEXT1: case BC_KEXT2: case BC_KEXT3:
    case BC_KEXT4: case BC_KEXT5: case BC_KEXT6: case BC_KEXT7:
    case BC_KEXT8: case BC_KEXT9: case BC_KEXT10: case BC_KEXT11:
    case BC_KEXT12: case BC_KEXT13: case BC_KEXT14: case BC_KEXT15:
    case BC_KEXT16: case BC_KEXT17: case BC_KEXT18: case BC_KEXT19:
    case BC_KEXT20: case BC_KEXT21: case BC_KEXT22: case BC_KEXT23:
    case BC_KEXT24: case BC_KEXT25: case BC_KEXT26: case BC_KEXT27:
    case BC_KEXT28: case BC_KEXT29: case BC_KEXT30: case BC_KEXT31: {
      uint32_t kidx = ((uint32_t)(op - BC_KEXT0) << 16) + rd;
      pa.u32[0] = ra * 8u;
      pa.u64[0] = pt->kext[kidx].u64;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KCONST64, &pa);
      next_acc = (int)ra;
      break;
    }

    case BC_KCDATA:
      pa.u32[0] = ra * 8u;
      pa.u64[0] = m_tag_gc(proto_kgc(pt, ~(ptrdiff_t)rd), LJ_TCDATA);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_KCONST64, &pa);
      next_acc = (int)ra;
      break;

    /* -- Unary, Arithmetic, Concat & Bitwise ---------------------------- */
    case BC_NOT:
      pa.u32[0] = ra * 8u;
      if (mjit_acc_has(c, rd)) {
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_NOT_acc, &pa);
      } else {
        pa.u32[1] = rd * 8u;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_NOT, &pa);
      }
      next_acc = (int)ra;
      break;

    case BC_UNM:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_UNM, &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ARITH_cold, &cpa);
      break;

    case BC_LEN:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_LEN, &pa);
      cpa.u32[0] = ra;
      cpa.u32[1] = rd;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_LEN_cold, &cpa);
      break;

    case BC_ADDVN: case BC_SUBVN: case BC_MULVN: case BC_DIVVN: case BC_MODVN: {
      static const SJMJitStencilId vn_ids[5] = {
        SJ_STENCIL_stencil_BC_ADDVN, SJ_STENCIL_stencil_BC_SUBVN,
        SJ_STENCIL_stencil_BC_MULVN, SJ_STENCIL_stencil_BC_DIVVN,
        SJ_STENCIL_stencil_BC_MODVN
      };
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, vn_ids[op - BC_ADDVN], &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ARITH_cold, &cpa);
      break;
    }

    case BC_ADDNV: case BC_SUBNV: case BC_MULNV: case BC_DIVNV: case BC_MODNV: {
      static const SJMJitStencilId nv_ids[5] = {
        SJ_STENCIL_stencil_BC_ADDNV, SJ_STENCIL_stencil_BC_SUBNV,
        SJ_STENCIL_stencil_BC_MULNV, SJ_STENCIL_stencil_BC_DIVNV,
        SJ_STENCIL_stencil_BC_MODNV
      };
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, nv_ids[op - BC_ADDNV], &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ARITH_cold, &cpa);
      break;
    }

    case BC_ADDVV: case BC_SUBVV: case BC_MULVV: case BC_DIVVV: case BC_MODVV: {
      static const SJMJitStencilId vv_ids[5] = {
        SJ_STENCIL_stencil_BC_ADDVV, SJ_STENCIL_stencil_BC_SUBVV,
        SJ_STENCIL_stencil_BC_MULVV, SJ_STENCIL_stencil_BC_DIVVV,
        SJ_STENCIL_stencil_BC_MODVV
      };
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, vv_ids[op - BC_ADDVV], &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ARITH_cold, &cpa);
      break;
    }

    case BC_POW:
      pa.u32[0] = (uint32_t)ins;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ARITH_cold, &pa);
      break;

    case BC_CAT:
      pa.u32[0] = (uint32_t)ins;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CAT, &pa);
      break;

    case BC_BNOT: case BC_BAND: case BC_BOR: case BC_BXOR:
    case BC_BSHL: case BC_BSHR: case BC_BSAR:
      pa.u32[0] = (uint32_t)ins;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_BITOP, &pa);
      break;

    /* -- Comparisons & Branches (fused with following `BC_JMP`) --------- */
    case BC_IST: case BC_ISF: {
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      int use_acc = mjit_acc_has(c, rd);
      pa.u32[0] = rd * 8u;
      pa.target_bc = target;
      (void)mjit_emit_stencil(c, 0, (op == BC_IST)
                              ? (use_acc ? SJ_STENCIL_stencil_BC_IST_acc : SJ_STENCIL_stencil_BC_IST)
                              : (use_acc ? SJ_STENCIL_stencil_BC_ISF_acc : SJ_STENCIL_stencil_BC_ISF),
                              &pa);
      next_acc = (int)rd;
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISTC: case BC_ISFC: {
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.target_bc = target;
      (void)mjit_emit_stencil(c, 0, (op == BC_ISTC) ? SJ_STENCIL_stencil_BC_ISTC
                                                    : SJ_STENCIL_stencil_BC_ISFC, &pa);
      next_acc = (int)rd;
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISEQP: case BC_ISNEP:
    case BC_ISEQS: case BC_ISNES: {
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      int is_ne = (op == BC_ISNEP || op == BC_ISNES);
      int use_acc = mjit_acc_has(c, ra);
      pa.u32[0] = ra * 8u;
      pa.u64[0] = (op == BC_ISEQP || op == BC_ISNEP)
                  ? ((rd == 0u) ? (uint64_t)-1 : m_pri_bits(rd))
                  : m_tag_gc(proto_kgc(pt, ~(ptrdiff_t)rd), LJ_TSTR);
      pa.target_bc = target;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, is_ne
                              ? (use_acc ? SJ_STENCIL_stencil_BC_ISNE_K64_acc : SJ_STENCIL_stencil_BC_ISNE_K64)
                              : (use_acc ? SJ_STENCIL_stencil_BC_ISEQ_K64_acc : SJ_STENCIL_stencil_BC_ISEQ_K64),
                              &pa);
#if LJ_HASFFI
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.target_bc = target;
      cpa.cont_next_is_bc = 1;
      cpa.cont_next_hot_ofs = pc + 2u;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_EQUAL_CD_cold, &cpa);
#endif
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISEQN: case BC_ISNEN: {
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      int use_acc = mjit_acc_has(c, ra);
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.target_bc = target;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, (op == BC_ISNEN)
                              ? (use_acc ? SJ_STENCIL_stencil_BC_ISNEN_acc : SJ_STENCIL_stencil_BC_ISNEN)
                              : (use_acc ? SJ_STENCIL_stencil_BC_ISEQN_acc : SJ_STENCIL_stencil_BC_ISEQN),
                              &pa);
#if LJ_HASFFI
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.target_bc = target;
      cpa.cont_next_is_bc = 1;
      cpa.cont_next_hot_ofs = pc + 2u;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_EQUAL_CD_cold, &cpa);
#endif
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISEQV: case BC_ISNEV: {
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      int is_ne = (op == BC_ISNEV);
      uint32_t mm_cold_ofs = c->cold.len;
      cpa.u32[0] = ra;
      cpa.u32[1] = rd;
      cpa.u32[2] = (uint32_t)is_ne;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.target_bc = target;
      cpa.cont_next_is_bc = 1;
      cpa.cont_next_hot_ofs = pc + 2u;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_EQUAL_MM_cold, &cpa);
      {
        uint32_t cd_cold_ofs = c->cold.len;
#if LJ_HASFFI
        MjitPatchArgs cdpa;
        memset(&cdpa, 0, sizeof(cdpa));
        cdpa.u32[0] = (uint32_t)ins;
        cdpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        cdpa.target_bc = target;
        cdpa.cont_next_is_bc = 1;
        cdpa.cont_next_hot_ofs = pc + 2u;
        (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_EQUAL_CD_cold, &cdpa);
#endif
        pa.u32[0] = ra * 8u;
        pa.u32[1] = rd * 8u;
        pa.target_bc = target;
        pa.cold_ofs = mm_cold_ofs;
        pa.cold2_ofs = cd_cold_ofs;
        (void)mjit_emit_stencil(c, 0, is_ne ? SJ_STENCIL_stencil_BC_ISNEV
                                            : SJ_STENCIL_stencil_BC_ISEQV, &pa);
      }
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISLT: case BC_ISGE: case BC_ISLE: case BC_ISGT: {
      static const SJMJitStencilId cmp_ids[4][3] = {
        { SJ_STENCIL_stencil_BC_ISLT, SJ_STENCIL_stencil_BC_ISLT_acca, SJ_STENCIL_stencil_BC_ISLT_accd },
        { SJ_STENCIL_stencil_BC_ISGE, SJ_STENCIL_stencil_BC_ISGE_acca, SJ_STENCIL_stencil_BC_ISGE_accd },
        { SJ_STENCIL_stencil_BC_ISLE, SJ_STENCIL_stencil_BC_ISLE_acca, SJ_STENCIL_stencil_BC_ISLE_accd },
        { SJ_STENCIL_stencil_BC_ISGT, SJ_STENCIL_stencil_BC_ISGT_acca, SJ_STENCIL_stencil_BC_ISGT_accd }
      };
      uint32_t target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(bc[pc + 1u]));
      uint32_t acc_v = mjit_acc_has(c, ra) ? 1u : (mjit_acc_has(c, rd) ? 2u : 0u);
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.target_bc = target;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, cmp_ids[op - BC_ISLT][acc_v], &pa);

      cpa.u32[0] = ra;
      cpa.u32[1] = rd;
      cpa.u32[2] = (uint32_t)op;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.target_bc = target;
      cpa.cont_next_is_bc = 1;
      cpa.cont_next_hot_ofs = pc + 2u;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_COMP_cold, &cpa);
      mjit_finish_fused_jmp(c, &pc);
      break;
    }

    case BC_ISTYPE:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ISTYPE, &pa);
      cpa.u32[0] = ra;
      cpa.u32[1] = rd;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ISTYPE_cold, &cpa);
      break;

    case BC_ISNUM:
      pa.u32[0] = ra * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ISNUM, &pa);
      cpa.u32[0] = ra;
      cpa.u32[1] = rd;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ISTYPE_cold, &cpa);
      break;

    case BC_JMP:
      pa.target_bc = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(ins));
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_JMP, &pa);
      break;

    /* -- Upvalues & Closures -------------------------------------------- */
    case BC_UGET:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_UGET, &pa);
      next_acc = (int)ra;
      break;

    case BC_USETV:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_USETV, &pa);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_USET_barrier_cold, &cpa);
      break;

    case BC_USETS:
      pa.u32[0] = ra * 8u;
      pa.u64[0] = (uint64_t)(uintptr_t)proto_kgc(pt, ~(ptrdiff_t)rd);
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_USETS, &pa);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_USET_barrier_cold, &cpa);
      break;

    case BC_USETN:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd * 8u;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_USETN, &pa);
      break;

    case BC_USETP:
      pa.u32[0] = ra * 8u;
      pa.u64[0] = (rd == 0u) ? (uint64_t)-1 : m_pri_bits(rd);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_USETP, &pa);
      break;

    case BC_UCLO: {
      uint32_t target = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(ins));
      pa.u32[0] = ra * 8u;
      if (target == pc + 1u) {
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_UCLO_fall, &pa);
      } else {
        pa.target_bc = target;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_UCLO_jmp, &pa);
      }
      break;
    }

    case BC_FNEW:
      pa.u32[0] = ra;
      pa.u32[1] = rd;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_FNEW, &pa);
      break;

    /* -- Table Allocation & Inline-Cached Table Access ------------------ */
    case BC_TNEW:
      pa.u32[0] = ra;
      pa.u32[1] = rd;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TNEW, &pa);
      break;

    case BC_TDUP:
      pa.u32[0] = ra;
      pa.u32[1] = rd;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TDUP, &pa);
      break;

    case BC_GGET: {
      GCstr *ks = gco2str(proto_kgc(pt, ~(ptrdiff_t)rd));
      SJMjitGGetIC *ic = (c->gget_ics && c->gget_ic_next < c->ngget_ics)
                         ? &c->gget_ics[c->gget_ic_next++] : NULL;
      if (ic != NULL) {
        pa.u32[0] = ra * 8u;
        pa.u64[0] = (uint64_t)(uintptr_t)ic;
        pa.u64[1] = m_tag_gc(ks, LJ_TSTR);
        pa.cold_ofs = c->cold.len;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_GGET_IC, &pa);

        cpa.u32[0] = ra;
        cpa.u64[0] = (uint64_t)(uintptr_t)ks;
        cpa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        cpa.u64[2] = (uint64_t)(uintptr_t)ic;
        cpa.cont_next_hot_ofs = c->hot.len;
        (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_GGET_cold, &cpa);
        next_acc = (int)ra;
      } else {
        pa.u32[0] = ra;
        pa.u64[0] = (uint64_t)(uintptr_t)ks;
        pa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        pa.u64[2] = 0ULL;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_GGET_cold, &pa);
        next_acc = (int)ra;
      }
      break;
    }

    case BC_GSET:
      pa.u32[0] = ra | (1u << 16);
      pa.u64[0] = (uint64_t)(uintptr_t)gco2str(proto_kgc(pt, ~(ptrdiff_t)rd));
      pa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_GSET, &pa);
      break;

    case BC_TGETS: {
      GCstr *ks = gco2str(proto_kgc(pt, ~(ptrdiff_t)rc));
      SJMjitIC *ic = (c->tab_ics && c->tab_ic_next < c->ntab_ics)
                     ? &c->tab_ics[c->tab_ic_next++] : NULL;
      if (ic != NULL) {
        pa.u32[0] = ra * 8u;
        pa.u32[1] = rb * 8u;
        pa.u32[2] = 1u << (ks->sid & 31u);  /* Own-table bloom bit (1-hop OOP IC). */
        pa.u64[0] = (uint64_t)(uintptr_t)ic;
        pa.u64[1] = m_tag_gc(ks, LJ_TSTR);
        pa.cold_ofs = c->cold.len;
        (void)mjit_emit_stencil(c, 0, mjit_acc_has(c, rb) ? SJ_STENCIL_stencil_BC_TGETS_IC_acc
                                                          : SJ_STENCIL_stencil_BC_TGETS_IC, &pa);

        cpa.u32[0] = ra | (rb << 8);
        cpa.u64[0] = (uint64_t)(uintptr_t)ks;
        cpa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        cpa.u64[2] = (uint64_t)(uintptr_t)ic;
        cpa.cont_next_hot_ofs = c->hot.len;
        (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TGETS_cold, &cpa);
        next_acc = (int)ra;
      } else {
        pa.u32[0] = ra | (rb << 8);
        pa.u64[0] = (uint64_t)(uintptr_t)ks;
        pa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        pa.u64[2] = 0ULL;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TGETS_cold, &pa);
        next_acc = (int)ra;
      }
      break;
    }

    case BC_TSETS: {
      GCstr *ks = gco2str(proto_kgc(pt, ~(ptrdiff_t)rc));
      SJMjitIC *ic = (c->tab_ics && c->tab_ic_next < c->ntab_ics)
                     ? &c->tab_ics[c->tab_ic_next++] : NULL;
      if (ic != NULL) {
        SJMJitStencilId sid = sj_is_std_gkey_str(ks)
                              ? SJ_STENCIL_stencil_BC_TSETS_IC_stdk
                              : SJ_STENCIL_stencil_BC_TSETS_IC;
        pa.u32[0] = ra * 8u;
        pa.u32[1] = rb * 8u;
        pa.u64[0] = (uint64_t)(uintptr_t)ic;
        pa.u64[1] = m_tag_gc(ks, LJ_TSTR);
        pa.cold_ofs = c->cold.len;
        (void)mjit_emit_stencil(c, 0, sid, &pa);

        cpa.u32[0] = ra | (rb << 8);
        cpa.u64[0] = (uint64_t)(uintptr_t)ks;
        cpa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        cpa.u64[2] = (uint64_t)(uintptr_t)ic;
        cpa.cont_next_hot_ofs = c->hot.len;
        (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TSETS_cold, &cpa);
      } else {
        pa.u32[0] = ra | (rb << 8);
        pa.u64[0] = (uint64_t)(uintptr_t)ks;
        pa.u64[1] = (uint64_t)(uintptr_t)(bc + pc + 1u);
        pa.u64[2] = 0ULL;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TSETS_cold, &pa);
      }
      break;
    }

    case BC_TGETB:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TGETB, &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TGET_cold, &cpa);
      break;

    case BC_TSETB:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TSETB, &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TSET_cold, &cpa);
      break;

    case BC_TGETV:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TGETV, &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TGETV_cold, &cpa);
      break;

    case BC_TSETV:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb * 8u;
      pa.u32[2] = rc * 8u;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TSETV, &pa);
      cpa.u32[0] = (uint32_t)ins;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_TSETV_cold, &cpa);
      break;

    case BC_TGETR:
      pa.u32[0] = (uint32_t)ins;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TGET_cold, &pa);
      break;

    case BC_TSETR:
      pa.u32[0] = (uint32_t)ins;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TSET_cold, &pa);
      break;

    case BC_TSETM:
      pa.u32[0] = ra;
      pa.u32[1] = rd;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_TSETM, &pa);
      break;

    /* -- Calls, Tail Calls, Varargs & Returns --------------------------- */
    case BC_FR2:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_FR2, &pa);
      break;

    case BC_CALL: {
      SJMjitCallIC *ic = NULL;
      if (c->call_ics && c->call_ic_next < c->ncall_ics &&
          rb >= 1u && rb <= 4u && rc >= 2u)
        ic = &c->call_ics[c->call_ic_next++];
      pa.u32[0] = ra * 8u;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      pa.cold_ofs = c->cold.len;
      if (rb == 2u) {
        pa.u32[1] = rc;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CALL_1res, &pa);
      } else if (rb == 1u) {
        pa.u32[1] = rc;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CALL_0res, &pa);
      } else {
        pa.u32[1] = rb;
        pa.u32[2] = rc;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CALL_nres, &pa);
      }
      cpa.u32[0] = ra | (rb << 8);
      cpa.u32[1] = rc;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.u64[1] = (uint64_t)(uintptr_t)ic;
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_CALL_cold, &cpa);
      break;
    }

    case BC_CALLM:
      pa.u32[0] = ra | (rb << 8);
      pa.u32[1] = rc;
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CALLM, &pa);
      break;

    case BC_CALLT:
      if (is_vararg) {
        mjit_emit_osr_imm(c, 0, pc);
      } else {
        pa.u32[0] = ra * 8u;
        pa.u32[1] = rd;
        pa.cold_ofs = c->cold.len;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_CALLT, &pa);
        if (rd == 2u && g->sj_direct_count &&
            pc + 1u < sizebc && bc[pc + 1u] == BCINS_AD(BC_RETM, ra, 0)) {
          cpa.u32[0] = ra * 8u;
          cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc);
          (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_CALLT_pred_cold, &cpa);
        } else {
          mjit_emit_osr_imm(c, 1, pc);
        }
      }
      if (pc + 2u == sizebc && !c->is_target[pc + 1u] &&
          bc_op(bc[pc + 1u]) == BC_RETM && pc > 1u &&
          bc_op(bc[pc - 1u]) > BC_ISNUM)
        ++pc;
      break;

    case BC_CALLMT:
      mjit_emit_osr_imm(c, 0, pc);
      break;

    case BC_VARG:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb;
      pa.u32[2] = rc;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_VARG, &pa);
      cpa.u32[0] = ra;
      cpa.u32[1] = rb;
      cpa.u32[2] = rc;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_VARG_cold, &cpa);
      break;

    case BC_RET0:
      pa.u32[0] = 0u;
      pa.u32[1] = 1u;
      (void)mjit_emit_stencil(c, 0, is_vararg ? SJ_STENCIL_stencil_ret_varg
                                              : SJ_STENCIL_stencil_ret_fixed, &pa);
      break;

    case BC_RET1:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = 2u;
      (void)mjit_emit_stencil(c, 0, is_vararg ? SJ_STENCIL_stencil_ret_varg
                                              : SJ_STENCIL_stencil_ret_fixed, &pa);
      break;

    case BC_RET:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd;
      (void)mjit_emit_stencil(c, 0, is_vararg ? SJ_STENCIL_stencil_ret_varg
                                              : SJ_STENCIL_stencil_ret_fixed, &pa);
      break;

    case BC_RETM:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rd;
      (void)mjit_emit_stencil(c, 0, is_vararg ? SJ_STENCIL_stencil_retm_varg
                                              : SJ_STENCIL_stencil_retm_fixed, &pa);
      break;

    /* -- Loops & Tier-2 Coexistence ------------------------------------- */
    case BC_FORI: case BC_JFORI: {
      uint32_t target = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(ins));
      if (!(pt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME)) {
        MjitPatchArgs jpa;
        memset(&jpa, 0, sizeof(jpa));
        jpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc);
        jpa.u64[1] = (uint64_t)(uintptr_t)&pt->sj_mjit_flags;
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_FORI_jcheck, &jpa);
      }
      pa.u32[0] = ra * 8u;
      pa.target_bc = target;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_FORI, &pa);

      cpa.u32[0] = ra;
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.target_bc = target;
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_FORI_cold, &cpa);
      break;
    }

    case BC_FORL: case BC_IFORL: case BC_JFORL: {
      BCIns oins = mjit_orig_loop_ins(g, ins);
      if (bc_op(oins) == BC_JFORL) {
        mjit_emit_osr_imm(c, 0, pc);
      } else {
        mjit_emit_loop_t2(c, pc, BC_FORL, BC_IFORL);
        pa.u32[0] = ra * 8u;
        pa.target_bc = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(oins));
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_FORL_step, &pa);
      }
      break;
    }

    case BC_LOOP: case BC_ILOOP:
      mjit_emit_loop_t2(c, pc, BC_LOOP, BC_ILOOP);
      break;

    case BC_ISNEXT:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = (uint32_t)FF_next_N;
      pa.target_bc = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(ins));
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ISNEXT, &pa);
      break;

    case BC_ITERN: {
      BCIns liter = mjit_orig_loop_ins(g, bc[pc + 1u]);
      uint32_t iterl_target = (uint32_t)((int32_t)(pc + 2u) + (int32_t)bc_j(liter));
      mjit_emit_loop_t2(c, pc, BC_ITERN, BC_ITERC);
      pa.u32[0] = ra | (rb << 8);
      pa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      pa.target_bc = iterl_target;
      pa.target2_bc = pc + 2u;
      (void)mjit_emit_stencil(c, 0, (bc_op(liter) != BC_JITERL)
                                    ? SJ_STENCIL_stencil_BC_ITERN
                                    : SJ_STENCIL_stencil_BC_ITERN_jiterl, &pa);
      break;
    }

    case BC_ITERC:
      pa.u32[0] = ra * 8u;
      pa.u32[1] = rb;
      pa.u32[2] = (uint32_t)FF_ipairs_aux;
      pa.cold_ofs = c->cold.len;
      (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ITERC, &pa);
      cpa.u32[0] = ra | (rb << 8);
      cpa.u64[0] = (uint64_t)(uintptr_t)(bc + pc + 1u);
      cpa.cont_next_hot_ofs = c->hot.len;
      (void)mjit_emit_stencil(c, 1, SJ_STENCIL_stencil_BC_ITERC_cold, &cpa);
      break;

    case BC_ITERL: case BC_IITERL: case BC_JITERL: {
      BCIns oins = mjit_orig_loop_ins(g, ins);
      if (bc_op(oins) == BC_JITERL) {
        mjit_emit_osr_imm(c, 0, pc);
      } else {
        mjit_emit_loop_t2(c, pc, BC_ITERL, BC_IITERL);
        pa.u32[0] = ra * 8u;
        pa.target_bc = (uint32_t)((int32_t)(pc + 1u) + (int32_t)bc_j(oins));
        (void)mjit_emit_stencil(c, 0, SJ_STENCIL_stencil_BC_ITERL_step, &pa);
      }
      break;
    }

    default:
      mjit_emit_osr_imm(c, 0, pc);
      break;
    }
    c->acc_slot = next_acc;
    c->acc_alias = next_alias;
  }

  return !c->oom;
}

/* Link `hot + cold` into `arena` and resolve all intra-method & intra-arena `PC32` relocations. */
static int mjit_link_into_arena(MjitCtx *c, SJMjitArena *arena, uint8_t *entry)
{
  uint32_t hot_len = c->hot.len;
  uint32_t total_len = hot_len + c->cold.len;
  uint32_t i;

  memcpy(entry, c->hot.data, hot_len);
  if (c->cold.len > 0)
    memcpy(entry + hot_len, c->cold.data, c->cold.len);

  for (i = 0; i < c->nfixups; i++) {
    const MjitRelFixup *f = &c->fixups[i];
    uint32_t pos = f->in_cold ? (hot_len + f->patch_ofs) : f->patch_ofs;
    intptr_t next_ip = (intptr_t)(entry + pos + 4u);
    intptr_t target_addr = 0;
    intptr_t diff;
    int32_t rel32;

    if (pos + 4u > total_len) return 0;
    switch (f->kind) {
    case MJIT_FX_HOT_OFS:
      if (f->target_val > total_len) return 0;
      target_addr = (intptr_t)(entry + f->target_val);
      break;
    case MJIT_FX_COLD_OFS:
      if (f->target_val >= c->cold.len) return 0;
      target_addr = (intptr_t)(entry + hot_len + f->target_val);
      break;
    case MJIT_FX_BC_PC:
      if (f->target_val >= c->sizebc || c->bc_off[f->target_val] < 0) return 0;
      target_addr = (intptr_t)(entry + (uint32_t)c->bc_off[f->target_val]);
      break;
    case MJIT_FX_ARENA_EXT:
      target_addr = (intptr_t)(arena->base + arena->ext_bridge_ofs);
      break;
    case MJIT_FX_ARENA_OSR:
      target_addr = (intptr_t)(arena->base + arena->osr_exit_ofs);
      break;
    default:
      return 0;
    }
    diff = (target_addr + (intptr_t)f->addend) - next_ip;
    if (diff < INT32_MIN || diff > INT32_MAX) return 0;
    rel32 = (int32_t)diff;
    memcpy(entry + pos, &rel32, 4);
  }

#if defined(SJ_VERIFIER) && LJ_TARGET_X64 && LJ_HASJIT
  {
    static const uint32_t method_entries[3] = {
      0u, MJIT_INT_ENTRY_OFS, MJIT_BODY_ENTRY_OFS
    };
    sj_mjit_verify_mcode(entry, total_len, method_entries, 3u, "mjit_method");
  }
#endif
  return 1;
}

/* Return borrowed compiler scratch to `ms` for the next compile (or free on races). */
static void mjit_scratch_put(SJMjitState *ms, MjitCtx *c)
{
  if (ms->scr_bc_off == NULL && ms->scr_is_target == NULL && c->bc_off && c->is_target) {
    ms->scr_bc_off = c->bc_off;
    ms->scr_is_target = c->is_target;
  } else {
    if (c->bc_off != ms->scr_bc_off) free(c->bc_off);
    if (c->is_target != ms->scr_is_target) free(c->is_target);
    if (!ms->scr_bc_off || !ms->scr_is_target) ms->scr_bc_cap = 0u;
  }
  if (ms->scr_hot == NULL) { ms->scr_hot = c->hot.data; ms->scr_hot_cap = c->hot.cap; }
  else free(c->hot.data);
  if (ms->scr_cold == NULL) { ms->scr_cold = c->cold.data; ms->scr_cold_cap = c->cold.cap; }
  else free(c->cold.data);
  if (ms->scr_fixups == NULL) { ms->scr_fixups = c->fixups; ms->scr_fixups_cap = c->capfixups; }
  else free(c->fixups);
  c->bc_off = NULL; c->is_target = NULL;
  c->hot.data = c->cold.data = NULL;
  c->fixups = NULL;
}

static void *mjit_compile_impl(lua_State *L, GCproto *pt)
{
  global_State *g = G(L);
  SJMjitState *ms;
  MjitCtx ctx;
  uint64_t t0;
  void *entry = NULL;

  if (!g->sj_mjit_enabled || !pt) return NULL;
  if (pt->sj_mjit_entry) return pt->sj_mjit_entry;
  if ((pt->sj_mjit_flags & (SJ_MJIT_F_FAILED | SJ_MJIT_F_DISABLED)))
    return NULL;
  if (pt->sizebc < 2u || pt->sizebc > 4096u) {
    pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_FAILED;
    return NULL;
  }

  ms = (SJMjitState *)g->sj_mjit_state;
  if (!ms) {
    ms = (SJMjitState *)calloc(1, sizeof(SJMjitState));
    if (!ms) return NULL;
    {
      const char *value = getenv("STARVEJIT_MJIT_MAX_MB");
      char *end = NULL;
      unsigned long mb = value ? strtoul(value, &end, 10) : 0;
      if (!value || end == value || *end || mb > 4096) mb = 128;
      ms->arena_limit = mb ? (size_t)mb << 20 : SIZE_MAX;
    }
    g->sj_mjit_state = ms;
  }

  t0 = mjit_now_ns();
  memset(&ctx, 0, sizeof(ctx));
  ctx.L = L;
  ctx.pt = pt;
  ctx.bc = proto_bc(pt);
  ctx.sizebc = pt->sizebc;
  /* Borrow the per-state reusable compiler scratch (returned in `mjit_scratch_put`). */
  if (ms->scr_bc_cap < pt->sizebc || !ms->scr_bc_off || !ms->scr_is_target) {
    free(ms->scr_bc_off);
    free(ms->scr_is_target);
    ms->scr_bc_off = (int32_t *)malloc(4096u * sizeof(int32_t));
    ms->scr_is_target = (uint8_t *)malloc(4096u);
    ms->scr_bc_cap = (ms->scr_bc_off && ms->scr_is_target) ? 4096u : 0u;
  }
  ctx.bc_off = ms->scr_bc_off;
  ctx.is_target = ms->scr_is_target;
  ms->scr_bc_off = NULL;
  ms->scr_is_target = NULL;
  ctx.hot.data = ms->scr_hot;
  ctx.hot.cap = ms->scr_hot_cap;
  ctx.cold.data = ms->scr_cold;
  ctx.cold.cap = ms->scr_cold_cap;
  ctx.fixups = (MjitRelFixup *)ms->scr_fixups;
  ctx.capfixups = ms->scr_fixups_cap;
  ms->scr_hot = ms->scr_cold = NULL;
  ms->scr_fixups = NULL;
  ms->scr_hot_cap = ms->scr_cold_cap = ms->scr_fixups_cap = 0u;
  if (!ctx.bc_off || !ctx.is_target) {
    mjit_scratch_put(ms, &ctx);
    pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_FAILED;
    ms->stats.failed_funcs++;
    return NULL;
  }
  memset(ctx.bc_off, -1, pt->sizebc * sizeof(int32_t));
  memset(ctx.is_target, 0, pt->sizebc);

  {
    SJMjitMeta *existing = (SJMjitMeta *)pt->sj_mjit_meta;
    uint32_t ngget = 0, ncall = 0, ntab = 0, i;
    int has_loop = 0;
    for (i = 1u; i < pt->sizebc; i++) {
      BCIns ins = ctx.bc[i];
      BCOp op = bc_op(ins);
      if (LJ_UNLIKELY(op == BC_JLOOP)) {
        has_loop = 1;
        ins = mjit_orig_loop_ins(g, ins);
        op = bc_op(ins);
      }
      if (op == BC_GGET) {
        ngget++;
      } else if (op == BC_TGETS || op == BC_TSETS) {
        ntab++;
      } else if (op == BC_CALL) {
        uint32_t rb = bc_b(ins), rc = bc_c(ins);
        if (rb >= 1u && rb <= 4u && rc >= 2u) ncall++;
      } else if (op == BC_FORL || op == BC_IFORL || op == BC_JFORL ||
                 op == BC_ITERL || op == BC_IITERL || op == BC_JITERL ||
                 op == BC_ITERN || op == BC_LOOP || op == BC_ILOOP ||
                 op == BC_JLOOP) {
        has_loop = 1;
      }
    }
    if (has_loop)
      pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_HAS_LOOP;
    if (ngget > 0) {
      if (existing && existing->gget_ics && existing->ngget_ics == ngget) {
        memset(existing->gget_ics, 0, ngget * sizeof(SJMjitGGetIC));
        ctx.gget_ics = existing->gget_ics;
      } else {
        ctx.gget_ics = (SJMjitGGetIC *)calloc(ngget, sizeof(SJMjitGGetIC));
      }
      if (ctx.gget_ics) ctx.ngget_ics = ngget;
    }
    if (ntab > 0) {
      if (existing && existing->tab_ics && existing->ntab_ics == ntab) {
        memset(existing->tab_ics, 0, ntab * sizeof(SJMjitIC));
        ctx.tab_ics = existing->tab_ics;
      } else {
        ctx.tab_ics = (SJMjitIC *)calloc(ntab, sizeof(SJMjitIC));
      }
      if (ctx.tab_ics) ctx.ntab_ics = ntab;
    }
    if (ncall > 0) {
      if (existing && existing->call_ics && existing->ncall_ics == ncall) {
        memset(existing->call_ics, 0, ncall * sizeof(SJMjitCallIC));
        ctx.call_ics = existing->call_ics;
      } else {
        ctx.call_ics = (SJMjitCallIC *)calloc(ncall, sizeof(SJMjitCallIC));
      }
      if (ctx.call_ics) ctx.ncall_ics = ncall;
    }
  }

  if (mjit_compile_proto(&ctx) && ctx.hot.len > 0) {
    size_t total_len = (size_t)ctx.hot.len + (size_t)ctx.cold.len;
    SJMjitArena *arena = NULL;
    entry = mjit_arena_alloc(ms, total_len, &arena);
    if (entry && arena) {
      SJMjitMeta *meta = (SJMjitMeta *)pt->sj_mjit_meta;
      if (!mjit_link_into_arena(&ctx, arena, (uint8_t *)entry)) {
        entry = NULL;
        goto finish_compile;
      }
      if (!meta) {
        meta = (SJMjitMeta *)calloc(1, sizeof(SJMjitMeta));
        if (meta) {
          meta->pt = pt;
          meta->next = ms->metas;
          if (ms->metas) ms->metas->prev = meta;
          ms->metas = meta;
          pt->sj_mjit_meta = meta;
        }
      }
      if (!meta) {
        entry = NULL;
        goto finish_compile;
      }
      meta->entry = entry;
      meta->code_size = (uint32_t)total_len;
      if (ctx.gget_ics && meta->gget_ics != ctx.gget_ics) {
        free(meta->gget_ics);
        meta->gget_ics = ctx.gget_ics;
        meta->ngget_ics = ctx.gget_ic_next;
      }
      ctx.gget_ics = NULL;
      if (ctx.call_ics && meta->call_ics != ctx.call_ics) {
        free(meta->call_ics);
        meta->call_ics = ctx.call_ics;
        meta->ncall_ics = ctx.call_ic_next;
      }
      ctx.call_ics = NULL;
      if (ctx.tab_ics && meta->tab_ics != ctx.tab_ics) {
        free(meta->tab_ics);
        meta->tab_ics = ctx.tab_ics;
        meta->ntab_ics = ctx.tab_ic_next;
      }
      ctx.tab_ics = NULL;

      if (!(pt->flags & PROTO_VARARG) && g->sj_mjit_t2_hotfunc > 0 &&
          !(pt->sj_mjit_flags & SJ_MJIT_F_NO_T2_FUNC) &&
          ((pt->flags & 0xe0u) < PROTO_CLC_POLY)) {
        uint16_t t2_cnt = g->sj_mjit_t2_hotfunc;
#if LJ_HASJIT
        {
          jit_State *J = G2J(g);
          int32_t floor_cnt = J->param[JIT_P_hotloop] - J->param[JIT_P_hotexit];
          if (floor_cnt > (int32_t)t2_cnt && floor_cnt <= 65535)
            t2_cnt = (uint16_t)floor_cnt;
        }
#endif
        pt->sj_mjit_t2_cnt = t2_cnt;
        pt->sj_mjit_t2_tries = 2u;
      } else {
        pt->sj_mjit_t2_cnt = 0;
        pt->sj_mjit_t2_tries = 0;
      }
#if SJ_PROF_MCODE
      sj_prof_mcode(SJ_CODE_METHOD, 0, entry, total_len, pt, ctx.bc_off, 0);
#endif
      pt->sj_mjit_entry = entry;
      pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_COMPILED;
      ms->stats.compiled_funcs++;
      ms->stats.mcode_bytes += total_len;
      ms->stats.compile_ns += (mjit_now_ns() - t0);
    }
  }

finish_compile:
  if (!entry) {
    pt->sj_mjit_flags |= (uint16_t)SJ_MJIT_F_FAILED;
    ms->stats.failed_funcs++;
  }
  if (ctx.gget_ics &&
      (!pt->sj_mjit_meta || ((SJMjitMeta *)pt->sj_mjit_meta)->gget_ics != ctx.gget_ics))
    free(ctx.gget_ics);
  if (ctx.call_ics &&
      (!pt->sj_mjit_meta || ((SJMjitMeta *)pt->sj_mjit_meta)->call_ics != ctx.call_ics))
    free(ctx.call_ics);
  if (ctx.tab_ics &&
      (!pt->sj_mjit_meta || ((SJMjitMeta *)pt->sj_mjit_meta)->tab_ics != ctx.tab_ics))
    free(ctx.tab_ics);
  mjit_scratch_put(ms, &ctx);
  return entry;
}

void * LJ_FASTCALL lj_mjit_compile(lua_State *L, GCproto *pt)
{
#if LJ_HASJIT
  jit_State *J = L2J(L);
  if (LJ_UNLIKELY(sj_mjit_no_t2 && J->param[JIT_P_maxrecord] != 0)) {
    J->param[JIT_P_maxrecord] = 0;
    J->param[JIT_P_hotloop] = 32767;
    lj_dispatch_init_hotcount(J2G(J));
  }
  if (J->sj_frame_start_ns && J->sj_frame_budget_ns && pt && !pt->sj_mjit_entry) {
    if (J->sj_frame_compile_ns >= J->sj_frame_budget_ns) {
      pt->sj_mjit_calls = 0;
      return NULL;
    }
    if (J->state == LJ_TRACE_IDLE) {
      uint64_t start = mjit_now_ns();
      void *entry = mjit_compile_impl(L, pt);
      J->sj_frame_compile_ns += mjit_now_ns() - start;
      return entry;
    }
  }
#endif
  return mjit_compile_impl(L, pt);
}
