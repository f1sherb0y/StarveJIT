/*
** StarveJIT Phase 1B: Moves, Constants, Unary, Arithmetic, Bitwise & Concat Stencils.
*/

#include "mjit_stencils.h"

/* -- Moves & Constants --------------------------------------------------- */

SJ_CC uint64_t stencil_BC_MOV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = v;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_MOV_acc(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  sj_slot(base, ra_ofs)->u64 = acc;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, acc);
}

/* Unified 64-bit constant store (`BC_KSHORT`, `BC_KSTR`, `BC_KPRI`, `BC_KEXT*`, `BC_KCDATA`). */
SJ_CC uint64_t stencil_BC_KCONST64(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint64_t kv = SJ_HOLE_U64(0);
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = kv;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, kv);
}

SJ_CC uint64_t stencil_BC_KNIL_1(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = (uint64_t)-1;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, (uint64_t)-1);
}

SJ_CC uint64_t stencil_BC_KNIL_range(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t count = SJ_HOLE_U32(1);
  TValue *p = sj_slot(base, ra_ofs);
  uint32_t i;
  (void)acc;
  for (i = 0; i < count; i++)
    p[i].u64 = (uint64_t)-1;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, (uint64_t)-1);
}

SJ_CC uint64_t stencil_BC_KNUM(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t kd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_kslot(kbase, kd_ofs)->u64;
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = v;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

/* -- Unary Ops (`BC_NOT`, `BC_UNM`, `BC_LEN`) ---------------------------- */

SJ_CC uint64_t stencil_BC_NOT(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  /* LJ_TISTRUECOND: itype < LJ_TISTRUECOND (-3) is truthy -> false (~1<<47), else true (~2<<47). */
  uint64_t res = (sj_tv_itype(v) < LJ_TISTRUECOND)
                 ? ~((uint64_t)1 << 47)
                 : ~((uint64_t)2 << 47);
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = res;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, res);
}

SJ_CC uint64_t stencil_BC_NOT_acc(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint64_t res = (sj_tv_itype(acc) < LJ_TISTRUECOND)
                 ? ~((uint64_t)1 << 47)
                 : ~((uint64_t)2 << 47);
  sj_slot(base, ra_ofs)->u64 = res;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, res);
}

SJ_CC uint64_t stencil_BC_UNM(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  (void)acc;
  if (__builtin_expect(!sj_tv_isnum(v), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, v);
  v ^= U64x(80000000, 00000000);
  sj_slot(base, ra_ofs)->u64 = v;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_LEN(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  uint32_t it = sj_tv_itype(v);
  (void)acc;
  if (__builtin_expect(it == LJ_TSTR, 1)) {
    const GCstr *s = (const GCstr *)sj_tv_gcptr(v);
    uint64_t r = sj_num_to_u64((double)s->len);
    sj_slot(base, ra_ofs)->u64 = r;
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, r);
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_LEN_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
      mjit_h_len, L, base, ra, rd, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* -- Binary Arithmetic (`ADD*`, `SUB*`, `MUL*`, `DIV*`, `MOD*`, `POW`) --- */

#define DEF_ARITH_VN(NAME, OP) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint32_t ra_ofs = SJ_HOLE_U32(0); \
  uint32_t rb_ofs = SJ_HOLE_U32(1); \
  uint32_t rc_ofs = SJ_HOLE_U32(2); \
  uint64_t vb = sj_slot(base, rb_ofs)->u64; \
  uint64_t res; \
  (void)acc; \
  if (__builtin_expect(!sj_tv_isnum(vb), 0)) \
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, vb); \
  res = sj_num_to_u64(sj_u64_to_num(vb) OP sj_kslot(kbase, rc_ofs)->n); \
  sj_slot(base, ra_ofs)->u64 = res; \
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, res); \
}

#define DEF_ARITH_NV(NAME, OP) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint32_t ra_ofs = SJ_HOLE_U32(0); \
  uint32_t rb_ofs = SJ_HOLE_U32(1); \
  uint32_t rc_ofs = SJ_HOLE_U32(2); \
  uint64_t vb = sj_slot(base, rb_ofs)->u64; \
  uint64_t res; \
  (void)acc; \
  if (__builtin_expect(!sj_tv_isnum(vb), 0)) \
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, vb); \
  res = sj_num_to_u64(sj_kslot(kbase, rc_ofs)->n OP sj_u64_to_num(vb)); \
  sj_slot(base, ra_ofs)->u64 = res; \
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, res); \
}

#define DEF_ARITH_VV(NAME, OP) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint32_t ra_ofs = SJ_HOLE_U32(0); \
  uint32_t rb_ofs = SJ_HOLE_U32(1); \
  uint32_t rc_ofs = SJ_HOLE_U32(2); \
  uint64_t vb = sj_slot(base, rb_ofs)->u64; \
  uint64_t vc = sj_slot(base, rc_ofs)->u64; \
  uint64_t res; \
  (void)acc; \
  if (__builtin_expect(!sj_tv_isnum(vb) || !sj_tv_isnum(vc), 0)) \
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0); \
  res = sj_num_to_u64(sj_u64_to_num(vb) OP sj_u64_to_num(vc)); \
  sj_slot(base, ra_ofs)->u64 = res; \
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, res); \
}

DEF_ARITH_VN(ADDVN, +)
DEF_ARITH_VN(SUBVN, -)
DEF_ARITH_VN(MULVN, *)
DEF_ARITH_VN(DIVVN, /)

DEF_ARITH_NV(ADDNV, +)
DEF_ARITH_NV(SUBNV, -)
DEF_ARITH_NV(MULNV, *)
DEF_ARITH_NV(DIVNV, /)

DEF_ARITH_VV(ADDVV, +)
DEF_ARITH_VV(SUBVV, -)
DEF_ARITH_VV(MULVV, *)
DEF_ARITH_VV(DIVVV, /)

/* Shared cold/direct arithmetic C helper stencil (`UNM`, `ADD..DIV`, `MOD*`, `POW`). */
SJ_CC uint64_t stencil_BC_ARITH_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_arith, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* `BC_CAT` (`STARVEJIT-A8`: `mjit_h_cat` checks `cframe_canyield` before `lj_meta_cat`!). */
SJ_CC uint64_t stencil_BC_CAT(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_cat, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* Bitwise ops (`BC_BNOT`, `BC_BAND`, `BC_BOR`, `BC_BXOR`, `BC_BSHL`, `BC_BSHR`, `BC_BSAR`). */
SJ_CC uint64_t stencil_BC_BITOP(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(
      void, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_bitop, L, base, ins, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}
