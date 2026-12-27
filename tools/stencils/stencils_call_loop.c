/*
** StarveJIT Phase 1B: Calls, Tail Calls, Varargs, Numeric/Generic Loops & Tier-2 Hotcounts.
*/

#include "mjit_stencils.h"

/* -- `BC_FR2` & `BC_VARG` ------------------------------------------------ */

SJ_CC uint64_t stencil_BC_FR2(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  uint32_t n = cframe_multres_n(cframe_raw(L->cframe)) + rd;
  TValue *p = sj_slot(base, ra_ofs);
  (void)acc;
  while (--n != 0u) {
    p[n].u64 = p[n - 1u].u64;
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_VARG(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t nres1 = SJ_HOLE_U32(1);
  uint32_t numparams = SJ_HOLE_U32(2);
  ptrdiff_t delta = frame_ftsz(base - 1) - FRAME_VARG;
  TValue *src = (TValue *)((char *)base - delta) + numparams;
  TValue *src_end = base - 2;
  uint32_t nvarg = (src_end > src) ? (uint32_t)(src_end - src) : 0u;
  TValue *dst = sj_slot(base, ra_ofs);
  uint32_t i;
  (void)acc;
  if (nres1 != 0u) {
    uint32_t want = nres1 - 1u;
    uint32_t ncopy = (nvarg < want) ? nvarg : want;
    for (i = 0; i < ncopy; i++) dst[i].u64 = src[i].u64;
    for (; i < want; i++) dst[i].u64 = (uint64_t)-1;
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
  }
  if (__builtin_expect(dst + nvarg > tvref(L->maxstack), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  cframe_multres(cframe_raw(L->cframe)) = nvarg + 1u;
  for (i = 0; i < nvarg; i++) dst[i].u64 = src[i].u64;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_VARG_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t nres1 = SJ_HOLE_U32(1);
  uint32_t numparams = SJ_HOLE_U32(2);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(
      void, (lua_State *, TValue *, uint32_t, uint32_t, uint32_t, const BCIns *),
      mjit_h_varg, L, base, ra, nres1, numparams, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}

/* -- `BC_CALL` Direct Native Tier-1 Fast Path + Cold IC/C Fallback ------- */

static LJ_AINLINE sj_method_fn sj_fast_lua_callee(
    uint64_t fn_tv, global_State *g, const TValue **kbase_out)
{
  GCfuncL *fn;
  const BCIns *fpc;
  const GCproto *cpt;
  void *ext_entry;
  if (__builtin_expect(sj_tv_itype(fn_tv) != LJ_TFUNC, 0))
    return NULL;
  fn = (GCfuncL *)sj_tv_gcptr(fn_tv);
  if (__builtin_expect(fn->ffid != FF_LUA || !g->sj_mjit_active, 0))
    return NULL;
  fpc = mref(fn->pc, const BCIns);
  cpt = (const GCproto *)((const char *)fpc - sizeof(GCproto));
  if (__builtin_expect(bc_op(*fpc) == BC_JFUNCF &&
                       !(cpt->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME), 0))
    return NULL;
  if (__builtin_expect((cpt->flags & PROTO_VARARG) != 0, 0))
    return NULL;
  ext_entry = cpt->sj_mjit_entry;
  if (__builtin_expect(ext_entry == NULL, 0))
    return NULL;
  *kbase_out = mref(cpt->k, const TValue);
  return (sj_method_fn)((uint8_t *)ext_entry + MJIT_INT_ENTRY_OFS);
}

/* `BC_CALL` with `nres1 == 2` (1 return value — hottest case in Lua/DST!). */
SJ_CC uint64_t stencil_BC_CALL_1res(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  TValue *ra_slot = sj_slot(base, SJ_HOLE_U32(0));
  global_State *g = sj_disp2g(dispatch);
  const TValue *callee_k = NULL;
  sj_method_fn callee;
  (void)acc;
  ra_slot[1].u64 = SJ_HOLE_U64(0);
  callee = sj_fast_lua_callee(ra_slot[0].u64, g, &callee_k);
  if (__builtin_expect(callee == NULL, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  {
    TValue *new_base = ra_slot + 2;
    uint64_t packed, res_val;
    uint32_t post_ra_ofs;
    TValue *c_base, *caller_base;
    L->base = new_base;
    packed = callee(L, callee_k, dispatch, new_base, SJ_HOLE_U32(1));
    post_ra_ofs = SJ_HOLE_U32_V(0);
    c_base = L->base;
    caller_base = (TValue *)((char *)c_base - (post_ra_ofs + 16u));
    /* Restore L->base BEFORE overwriting [c_base - 16] (SIGPROF safety!). */
    L->base = caller_base;
    res_val = ((uint32_t)packed > 1u)
              ? ((const TValue *)((const char *)c_base + (uint32_t)(packed >> 32)))->u64
              : (uint64_t)-1;
    sj_slot(caller_base, post_ra_ofs)->u64 = res_val;
    if (__builtin_expect(!g->sj_mjit_active, 0))
      SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, caller_base, SJ_HOLE_U64_V(0));
    SJ_MT return __sj_cont_next(L, kbase, dispatch, caller_base, res_val);
  }
}

/* `BC_CALL` with `nres1 == 1` (0 return values — void statement call!). */
SJ_CC uint64_t stencil_BC_CALL_0res(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  TValue *ra_slot = sj_slot(base, SJ_HOLE_U32(0));
  global_State *g = sj_disp2g(dispatch);
  const TValue *callee_k = NULL;
  sj_method_fn callee;
  (void)acc;
  ra_slot[1].u64 = SJ_HOLE_U64(0);
  callee = sj_fast_lua_callee(ra_slot[0].u64, g, &callee_k);
  if (__builtin_expect(callee == NULL, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  {
    TValue *new_base = ra_slot + 2;
    uint32_t post_ra_ofs;
    TValue *caller_base;
    L->base = new_base;
    (void)callee(L, callee_k, dispatch, new_base, SJ_HOLE_U32(1));
    post_ra_ofs = SJ_HOLE_U32_V(0);
    caller_base = (TValue *)((char *)L->base - (post_ra_ofs + 16u));
    L->base = caller_base;
    if (__builtin_expect(!g->sj_mjit_active, 0))
      SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, caller_base, SJ_HOLE_U64_V(0));
    SJ_MT return __sj_cont_next(L, kbase, dispatch, caller_base, 0);
  }
}

/* `BC_CALL` with `nres1 > 2` (fixed multi-result) or `nres1 == 0` (`MULTRES`). */
SJ_CC uint64_t stencil_BC_CALL_nres(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  TValue *ra_slot = sj_slot(base, SJ_HOLE_U32(0));
  global_State *g = sj_disp2g(dispatch);
  const TValue *callee_k = NULL;
  sj_method_fn callee;
  (void)acc;
  ra_slot[1].u64 = SJ_HOLE_U64(0);
  callee = sj_fast_lua_callee(ra_slot[0].u64, g, &callee_k);
  if (__builtin_expect(callee == NULL, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  {
    TValue *new_base = ra_slot + 2;
    uint64_t packed;
    uint32_t post_ra_ofs, nres1, multres, nret, i;
    TValue *c_base, *caller_base, *dst;
    const TValue *src;
    L->base = new_base;
    packed = callee(L, callee_k, dispatch, new_base, SJ_HOLE_U32(2));
    post_ra_ofs = SJ_HOLE_U32_V(0);
    nres1 = SJ_HOLE_U32_V(1);
    c_base = L->base;
    caller_base = (TValue *)((char *)c_base - (post_ra_ofs + 16u));
    L->base = caller_base;
    multres = (uint32_t)packed;
    nret = (multres > 0u) ? (multres - 1u) : 0u;
    src = (const TValue *)((const char *)c_base + (uint32_t)(packed >> 32));
    dst = sj_slot(caller_base, post_ra_ofs);
    if (nres1 == 0u) {
      cframe_multres(cframe_raw(L->cframe)) = multres;
      for (i = 0; i < nret; i++) dst[i].u64 = src[i].u64;
    } else {
      uint32_t want = nres1 - 1u;
      uint32_t ncopy = (nret < want) ? nret : want;
      for (i = 0; i < ncopy; i++) dst[i].u64 = src[i].u64;
      for (; i < want; i++) dst[i].u64 = (uint64_t)-1;
    }
    if (__builtin_expect(!g->sj_mjit_active, 0))
      SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, caller_base, SJ_HOLE_U64_V(0));
    SJ_MT return __sj_cont_next(L, kbase, dispatch, caller_base, 0);
  }
}

SJ_CC uint64_t stencil_BC_CALL_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_nres1 = SJ_HOLE_U32(0);
  uint32_t nargs1 = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  SJMjitCallIC *ic = (SJMjitCallIC *)(uintptr_t)SJ_HOLE_U64(1);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *, SJMjitCallIC *),
      mjit_h_call_fast, L, base, ra_nres1, nargs1, pc_next, ic);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_CALLM(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_nres1 = SJ_HOLE_U32(0);
  uint32_t extra_nargs = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
      mjit_h_callm_fast, L, base, ra_nres1, extra_nargs, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* -- `BC_CALLT` Zero-Stack-Growth Native Tail Call + `L->sj_tc` Parity --- */

SJ_CC uint64_t stencil_BC_CALLT(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint64_t fn_tv = sj_slot(base, SJ_HOLE_U32(0))->u64;
  global_State *g = sj_disp2g(dispatch);
  const TValue *callee_k = NULL;
  sj_method_fn callee;
  (void)acc;
  callee = sj_fast_lua_callee(fn_tv, g, &callee_k);
  if (__builtin_expect(callee == NULL, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, fn_tv);
  /* Lua 5.1 tail-call depth parity: OSR-exit when deep stack budget <= 0! */
  if (__builtin_expect((L->stacksize & ~0x7fffu) != 0u && L->sj_call_budget <= 0, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, fn_tv);
  {
    GCobj *ouv = gcref(L->openupval);
    if (__builtin_expect(ouv != NULL && uvval(gco2uv(ouv)) >= base, 0)) {
      SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_closeuv_fast, L, base);
    }
  }
  {
    TValue *ra_slot = sj_slot(base, SJ_HOLE_U32_V(0));
    uint32_t nargs1 = SJ_HOLE_U32_V(1);
    uint32_t nargs = (nargs1 > 0u) ? (nargs1 - 1u) : 0u;
    TValue *src = ra_slot + 2;
    uint32_t i;
    (base - 2)->u64 = ra_slot[0].u64;
    for (i = 0; i < nargs; i++)
      base[i].u64 = src[i].u64;
  }
  /* Inline O(1) L->sj_tc tail-call counter update + C realloc/prune fallback! */
  {
    int32_t slot = (int32_t)((base - 1) - tvref(L->stack));
    uint32_t tclen = L->sj_tc_len;
    SJTailCall *tc = L->sj_tc;
    if (__builtin_expect(tclen > 0u && tc[tclen - 1u].frame_slot == slot, 1)) {
      tc[tclen - 1u].count++;
    } else if (tclen < L->sj_tc_cap &&
               (tclen == 0u || tc[tclen - 1u].frame_slot < slot)) {
      tc[tclen].frame_slot = slot;
      tc[tclen].count = 1;
      L->sj_tc_len = tclen + 1u;
      L->sj_tc_top = base - 1;
    } else {
      SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_tailcall_rec, L, base);
      base = L->base;
    }
  }
  /* Reload callee body entry & kbase cleanly and jump with 0 stack growth! */
  {
    GCfuncL *cfn = (GCfuncL *)sj_tv_gcptr((base - 2)->u64);
    const BCIns *fpc = mref(cfn->pc, const BCIns);
    const GCproto *cpt = (const GCproto *)((const char *)fpc - sizeof(GCproto));
    const TValue *ck = mref(cpt->k, const TValue);
    sj_stencil_fn c_body = (sj_stencil_fn)((uint8_t *)cpt->sj_mjit_entry + MJIT_BODY_ENTRY_OFS);
    uint32_t out_nargs1 = SJ_HOLE_U32_V(1);
    L->base = base;
    SJ_MT return c_body(L, ck, dispatch, base, (uint64_t)out_nargs1);
  }
}

/* Optional Direct-Bridge leaf predicate fold on `BC_CALLT + BC_RETM`! */
SJ_CC uint64_t stencil_BC_CALLT_pred_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  const BCIns *pc_cur = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  if (sj_tv_itype(sj_slot(base, SJ_HOLE_U32(0))->u64) == LJ_TFUNC) {
    GCfuncL *fn = (GCfuncL *)sj_tv_gcptr(sj_slot(base, SJ_HOLE_U32(0))->u64);
    if (fn->ffid != FF_LUA) {
      const BCIns *osr = SJ_CALL_HELPER(
          const BCIns *, (lua_State *, TValue *, const BCIns *),
          mjit_h_predicate, L, base, pc_cur);
      TValue *nbase = L->base;
      if (osr == NULL) {
        if (__builtin_expect(L->sj_tc_len != 0u, 0)) {
          SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_prune_tc, L, nbase);
        }
        return 2u;
      }
      SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
    }
  }
  SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, base, (uintptr_t)pc_cur);
}

/* -- Loops & Tier-2 Hotcounts (`FORI`, `FORL`, `LOOP`, `ISNEXT`, `ITERN`, `ITERC`, `ITERL`) */

/* Bridge-mode loop active guard (0 writes, 0 hotcount traffic). */
SJ_CC uint64_t stencil_loop_bridge_guard(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  global_State *g = sj_disp2g(dispatch);
  (void)acc;
  if (__builtin_expect(!g->sj_mjit_active, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

/* Inline Tier-2 hotcount countdown + live opcode check (`FORL`, `LOOP`, `ITERL`, `ITERN`). */
SJ_CC uint64_t stencil_loop_t2_hotcount(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t orig_op = SJ_HOLE_U32(0);
  uint32_t hot_byte_ofs = SJ_HOLE_U32(1);
  const BCIns *pc_ptr = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  uint16_t *hc_ptr;
  uint16_t hc;
  (void)acc;
  if (__builtin_expect(bc_op(*pc_ptr) != orig_op, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  hc_ptr = (uint16_t *)((char *)dispatch + GG_DISP2HOT + (int32_t)hot_byte_ofs);
  hc = *hc_ptr;
  *hc_ptr = (uint16_t)(hc - HOTCOUNT_LOOP);
  if (__builtin_expect(hc < HOTCOUNT_LOOP, 0))
    SJ_MT return __sj_cont_cold2(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_loop_t2_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t orig_interp = SJ_HOLE_U32(0);
  uint32_t interp_op = (orig_interp >> 8) & 0xffu;
  const BCIns *pc_ptr = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  global_State *g = sj_disp2g(dispatch);
  const BCIns *osr;
  (void)acc;
  /* Blacklisted loop (`BC_I*`) while MJIT is active: 0 C calls, 0 writes! */
  if (bc_op(*pc_ptr) == interp_op && g->sj_mjit_active)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, const BCIns *, uint32_t),
      mjit_h_loop_t2, L, base, pc_ptr, orig_interp);
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, L->base, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}

/* `BC_FORI` / `BC_JFORI` non-bridge live `BC_JFORI` Tier-2 entry check. */
SJ_CC uint64_t stencil_BC_FORI_jcheck(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  const BCIns *pc_ptr = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const uint16_t *mflags_ptr = (const uint16_t *)(uintptr_t)SJ_HOLE_U64(1);
  (void)acc;
  if (__builtin_expect(bc_op(*pc_ptr) == BC_JFORI, 0)) {
    if (!(*mflags_ptr & SJ_MJIT_F_BRIDGE_ME))
      SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, base, (uintptr_t)pc_ptr);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_FORI(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  TValue *f = sj_slot(base, ra_ofs);
  uint64_t u_idx = f[FORL_IDX].u64;
  uint64_t u_stop = f[FORL_STOP].u64;
  uint64_t u_step = f[FORL_STEP].u64;
  double idx, stop;
  (void)acc;
  if (__builtin_expect(!sj_tv_isnum(u_idx) || !sj_tv_isnum(u_stop) || !sj_tv_isnum(u_step), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  idx = sj_u64_to_num(u_idx);
  stop = sj_u64_to_num(u_stop);
  f[FORL_EXT].u64 = u_idx;
  if ((int64_t)u_step > 0) {
    if (!__builtin_islessequal(idx, stop))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  } else {
    if (!__builtin_islessequal(stop, idx))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_FORI_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  TValue *nbase, *f;
  double idx, stop;
  int64_t s_step;
  (void)acc;
  SJ_CALL_HELPER(void, (lua_State *, TValue *, uint32_t, const BCIns *),
                 mjit_h_fori, L, base, ra, pc_next);
  nbase = L->base;
  f = nbase + ra;
  idx = f[FORL_IDX].n;
  stop = f[FORL_STOP].n;
  s_step = (int64_t)f[FORL_STEP].u64;
  f[FORL_EXT].u64 = f[FORL_IDX].u64;
  if (s_step > 0) {
    if (!__builtin_islessequal(idx, stop))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  } else {
    if (!__builtin_islessequal(stop, idx))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_FORL_step(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  TValue *f = sj_slot(base, ra_ofs);
  uint64_t u_step = f[FORL_STEP].u64;
  double idx = f[FORL_IDX].n + sj_u64_to_num(u_step);
  double stop = f[FORL_STOP].n;
  uint64_t u_idx = sj_num_to_u64(idx);
  (void)acc;
  f[FORL_IDX].u64 = u_idx;
  f[FORL_EXT].u64 = u_idx;
  if ((int64_t)u_step > 0) {
    if (__builtin_islessequal(idx, stop))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  } else {
    if (__builtin_islessequal(stop, idx))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_ISNEXT(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t ff_next_n = SJ_HOLE_U32(1);
  TValue *ra_slot = sj_slot(base, ra_ofs);
  uint64_t fn_tv = ra_slot[-3].u64;
  uint64_t tab_tv = ra_slot[-2].u64;
  uint64_t ctl_tv = ra_slot[-1].u64;
  (void)acc;
  if (sj_tv_itype(fn_tv) == LJ_TFUNC &&
      ((const GCfuncC *)sj_tv_gcptr(fn_tv))->ffid == ff_next_n &&
      sj_tv_itype(tab_tv) == LJ_TTAB &&
      ctl_tv == (uint64_t)-1) {
    ra_slot[-1].u64 = (uint64_t)LJ_KEYINDEX << 32;
  }
  SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
}

/* `BC_ITERN` (when following `ITERL` is NOT `BC_JITERL`). */
SJ_CC uint64_t stencil_BC_ITERN(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_nres1 = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr = NULL;
  int rc;
  TValue *nbase;
  (void)acc;
  rc = SJ_CALL_HELPER(
      int, (lua_State *, TValue *, uint32_t, const BCIns *, const BCIns **),
      mjit_h_itern_fast, L, base, ra_nres1, pc_next, &osr);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  if (__builtin_expect(rc == 1, 1))
    SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  if (rc == 0)
    SJ_MT return __sj_cont_target2(L, kbase, dispatch, nbase, 0);
  /* rc == 2: custom ITERC ran -> fall through into BC_ITERL! */
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* `BC_ITERN` when `bc[pc+1]` is `BC_JITERL` (`rc == 1` OSR-exits to `pc+1`). */
SJ_CC uint64_t stencil_BC_ITERN_jiterl(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_nres1 = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr = NULL;
  int rc;
  TValue *nbase;
  (void)acc;
  rc = SJ_CALL_HELPER(
      int, (lua_State *, TValue *, uint32_t, const BCIns *, const BCIns **),
      mjit_h_itern_fast, L, base, ra_nres1, pc_next, &osr);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  if (rc == 1)
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)pc_next);
  if (rc == 0)
    SJ_MT return __sj_cont_target2(L, kbase, dispatch, nbase, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* Inline `FF_ipairs_aux` fast path for `BC_ITERC` + `mjit_h_iterc_fast` fallback! */
SJ_CC uint64_t stencil_BC_ITERC(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t nres1 = SJ_HOLE_U32(1);
  uint32_t ff_ipairs_aux = SJ_HOLE_U32(2);
  TValue *ra_slot = sj_slot(base, ra_ofs);
  uint64_t fn_tv = ra_slot[-3].u64;
  uint64_t tab_tv = ra_slot[-2].u64;
  uint64_t idx_tv = ra_slot[-1].u64;
  (void)acc;
  if (__builtin_expect(
        (nres1 == 2u || nres1 == 3u) &&
        sj_tv_itype(fn_tv) == LJ_TFUNC &&
        ((const GCfuncC *)sj_tv_gcptr(fn_tv))->ffid == ff_ipairs_aux &&
        sj_tv_itype(tab_tv) == LJ_TTAB &&
        sj_tv_isnum(idx_tv), 1)) {
    double di = sj_u64_to_num(idx_tv);
    int32_t idx = (int32_t)di;
    if (__builtin_expect(idx >= 0 && (double)idx == di, 1)) {
      GCtab *t = (GCtab *)sj_tv_gcptr(tab_tv);
      uint32_t next_idx = (uint32_t)idx + 1u;
      if (__builtin_expect(next_idx < t->asize, 1)) {
        uint64_t val = tvref(t->array)[next_idx].u64;
        if (__builtin_expect(val != (uint64_t)-1, 1)) {
          ra_slot[0].u64 = sj_num_to_u64((double)next_idx);
          if (nres1 == 3u) ra_slot[1].u64 = val;
          SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
        }
        ra_slot[0].u64 = (uint64_t)-1;
        if (nres1 == 3u) ra_slot[1].u64 = (uint64_t)-1;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
      if (t->hmask == 0u) {
        ra_slot[0].u64 = (uint64_t)-1;
        if (nres1 == 3u) ra_slot[1].u64 = (uint64_t)-1;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_ITERC_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_nres1 = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_iterc_fast, L, base, ra_nres1, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_ITERL_step(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  TValue *ra_slot = sj_slot(base, ra_ofs);
  uint64_t v = ra_slot[0].u64;
  (void)acc;
  if (__builtin_expect(v != (uint64_t)-1, 1)) {
    ra_slot[-1].u64 = v;
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, v);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}
