/*
** StarveJIT Phase 1B: External Entry Thunk, Prologue Guards, OSR & Return Stencils.
** Compiled with `-fomit-frame-pointer` so every stencil leaves `RBP` untouched.
*/

#include "mjit_stencils.h"

/* ------------------------------------------------------------------------ */
/* 1. Per-method 15-byte external VM entry thunk (`pt->sj_mjit_entry` + 0). */
/*    Forwards (r12, r13, r14=disp, r15=L, edx=nargs1) + r8=pt to the       */
/*    per-arena `sj_arena_ext_bridge` with zero stack touches.              */
/* ------------------------------------------------------------------------ */
SJ_CC uint64_t stencil_ext_entry(
    uint64_t host_r12, uint64_t host_r13, void *disp, lua_State *L,
    uint64_t u_rdi, uint64_t u_rsi, uint64_t nargs1, uint64_t u_rcx,
    uint64_t pt_unused)
{
  (void)pt_unused;
  SJ_MT return __sj_arena_ext_bridge(
      host_r12, host_r13, disp, L, u_rdi, u_rsi, nargs1, u_rcx,
      SJ_HOLE_U64(0));
}

/* ------------------------------------------------------------------------ */
/* 2. Internal Method Prologue Guard Stencils                               */
/* ------------------------------------------------------------------------ */

/* Stack headroom, host C-stack bound (`<= 256 KiB` from `L->cframe`), & deep call budget! */
SJ_CC uint64_t stencil_prologue_check(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t fsz_bytes = SJ_HOLE_U32(0);
  TValue *need_top = (TValue *)((char *)base + fsz_bytes);
  uintptr_t cf_sp = (uintptr_t)cframe_raw(L->cframe);
  uintptr_t cur_sp;
  __asm__("movq %%rsp, %0" : "=r"(cur_sp));
  if (__builtin_expect(need_top > tvref(L->maxstack) ||
                       (cf_sp - cur_sp) > (256u * 1024u), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, acc);
  if (__builtin_expect((L->stacksize & ~0x7fffu) != 0u, 0)) {
    int32_t nb = L->sj_call_budget - 1;
    L->sj_call_budget = nb;
    if (__builtin_expect(nb < 0, 0))
      SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, acc);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, acc);
}

SJ_CC uint64_t stencil_prologue_growstack_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t framesize = SJ_HOLE_U32(0);
  const BCIns *pc_first = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  TValue *nbase = SJ_CALL_HELPER(
      TValue *, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
      mjit_h_growstack, L, base, (uint32_t)acc, framesize, pc_first);
  if (__builtin_expect(nbase == NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, L->base, (uintptr_t)pc_first);
  {
    uint32_t nargs1 = (uint32_t)(L->top - nbase) + 1u;
    SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, nargs1);
  }
}

/* Pad missing fixed parameters with nil when `nargs1 <= numparams`. */
SJ_CC uint64_t stencil_prologue_pad_params(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t numparams = SJ_HOLE_U32(0);
  uint32_t idx1 = (uint32_t)acc;
  if (__builtin_expect(idx1 <= numparams, 0)) {
    do {
      base[idx1 - 1u].u64 = (uint64_t)-1;
      idx1++;
    } while (idx1 <= numparams);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

/* 3-Tier Adaptive Promotion countdown (`pt->sj_mjit_t2_cnt`). */
SJ_CC uint64_t stencil_prologue_t2_cnt(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint16_t *cnt_ptr = (uint16_t *)(uintptr_t)SJ_HOLE_U64(0);
  uint16_t c = *cnt_ptr;
  (void)acc;
  if (__builtin_expect(c != 0u, 0)) {
    c--;
    *cnt_ptr = c;
    if (__builtin_expect(c == 0u, 0))
      SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_prologue_t2_promote_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(const BCIns *, (lua_State *, TValue *),
                       mjit_h_promote_t2, L, base);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* ------------------------------------------------------------------------ */
/* 3. Return & OSR Stencils (`BC_RET0`, `BC_RET1`, `BC_RET`, `BC_RETM`)     */
/* ------------------------------------------------------------------------ */

SJ_CC uint64_t stencil_osr_imm(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint64_t pc_target = SJ_HOLE_U64(0);
  (void)acc;
  SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, base, pc_target);
}

/* Fixed-arg return (`hole_u32_0` = res_ofs_bytes, `hole_u32_1` = multres). */
SJ_CC uint64_t stencil_ret_fixed(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t res_ofs = SJ_HOLE_U32(0);
  uint32_t multres = SJ_HOLE_U32(1);
  uint64_t packed = ((uint64_t)res_ofs << 32) | (uint64_t)multres;
  (void)kbase; (void)dispatch; (void)acc;
  L->base = base;
  if (__builtin_expect(L->sj_tc_len != 0u, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_prune_tc, L, base);
  }
  return packed;
}

/* Vararg return (`FRAME_VARG` stripped from `base` and added to `res_ofs`). */
SJ_CC uint64_t stencil_ret_varg(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t res_ofs = SJ_HOLE_U32(0);
  uint32_t multres = SJ_HOLE_U32(1);
  ptrdiff_t delta = frame_ftsz(base - 1) - FRAME_VARG;
  TValue *cbase = (TValue *)((char *)base - delta);
  uint64_t packed = ((uint64_t)(res_ofs + (uint32_t)delta) << 32) | (uint64_t)multres;
  (void)kbase; (void)dispatch; (void)acc;
  L->base = cbase;
  if (__builtin_expect(L->sj_tc_len != 0u, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_prune_tc, L, cbase);
  }
  return packed;
}

/* `BC_RETM` fixed-arg (`hole_u32_0` = ra_ofs_bytes, `hole_u32_1` = rd_extra). */
SJ_CC uint64_t stencil_retm_fixed(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  GCobj *ouv = gcref(L->openupval);
  uint32_t multres;
  uint64_t packed;
  (void)kbase; (void)dispatch; (void)acc;
  if (__builtin_expect(ouv != NULL && uvval(gco2uv(ouv)) >= base, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_closeuv_fast, L, base);
  }
  multres = cframe_multres_n(cframe_raw(L->cframe)) + rd;
  packed = ((uint64_t)ra_ofs << 32) | (uint64_t)multres;
  L->base = base;
  if (__builtin_expect(L->sj_tc_len != 0u, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_prune_tc, L, base);
  }
  return packed;
}

/* `BC_RETM` vararg (`FRAME_VARG` stripped after closing open upvalues >= varg `base`). */
SJ_CC uint64_t stencil_retm_varg(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  GCobj *ouv = gcref(L->openupval);
  ptrdiff_t delta;
  TValue *cbase;
  uint32_t multres;
  uint64_t packed;
  (void)kbase; (void)dispatch; (void)acc;
  if (__builtin_expect(ouv != NULL && uvval(gco2uv(ouv)) >= base, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_closeuv_fast, L, base);
  }
  multres = cframe_multres_n(cframe_raw(L->cframe)) + rd;
  delta = frame_ftsz(base - 1) - FRAME_VARG;
  cbase = (TValue *)((char *)base - delta);
  packed = ((uint64_t)(ra_ofs + (uint32_t)delta) << 32) | (uint64_t)multres;
  L->base = cbase;
  if (__builtin_expect(L->sj_tc_len != 0u, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_prune_tc, L, cbase);
  }
  return packed;
}
