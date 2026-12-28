/*
** StarveJIT Phase 1B: Comparisons, Type Guards & Control-Flow Branch Stencils.
*/

#include "mjit_stencils.h"

/* Unconditional bytecode branch (`BC_JMP`). */
SJ_CC uint64_t stencil_BC_JMP(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  SJ_MT return __sj_cont_target(L, kbase, dispatch, base, acc);
}

/* -- Truthiness Branches (`BC_IST`, `BC_ISF`, `BC_ISTC`, `BC_ISFC`) ------ */

/* `_acc` variants test the value still live in `acc` (`TGETS -> ISF`, `if self.x then`). */
#define DEF_ISTF(NAME, COND, V_EXPR) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint64_t v = (V_EXPR); \
  (void)acc; \
  if (sj_tv_itype(v) COND LJ_TISTRUECOND) \
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, v); \
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v); \
}

DEF_ISTF(IST, <, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISTF(ISF, >=, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISTF(IST_acc, <, acc)
DEF_ISTF(ISF_acc, >=, acc)

SJ_CC uint64_t stencil_BC_ISTC(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  (void)acc;
  if (sj_tv_itype(v) < LJ_TISTRUECOND) {
    sj_slot(base, ra_ofs)->u64 = v;
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, v);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_ISFC(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  (void)acc;
  if (sj_tv_itype(v) >= LJ_TISTRUECOND) {
    sj_slot(base, ra_ofs)->u64 = v;
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, v);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

/* -- Primitive & String Equality (`BC_ISEQP/NEP`, `BC_ISEQS/NES`) -------- */

/* Unified `BC_ISEQP` & `BC_ISEQS`: compare `base[ra]` (or live `acc`) against tagged `kv`! */
#if LJ_HASFFI
#define SJ_K64_CDATA_COLD(va) \
  if (__builtin_expect(sj_tv_itype(va) == LJ_TCDATA, 0)) \
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, va);
#else
#define SJ_K64_CDATA_COLD(va)
#endif

#define DEF_ISK64(NAME, ON_EQ, ON_NE, VA_EXPR) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint64_t va = (VA_EXPR); \
  (void)acc; \
  if (va == SJ_HOLE_U64(0)) \
    SJ_MT return ON_EQ(L, kbase, dispatch, base, va); \
  SJ_K64_CDATA_COLD(va) \
  SJ_MT return ON_NE(L, kbase, dispatch, base, va); \
}

DEF_ISK64(ISEQ_K64, __sj_cont_target, __sj_cont_next, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISK64(ISNE_K64, __sj_cont_next, __sj_cont_target, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISK64(ISEQ_K64_acc, __sj_cont_target, __sj_cont_next, acc)
DEF_ISK64(ISNE_K64_acc, __sj_cont_next, __sj_cont_target, acc)

/* Number constant equality (`BC_ISEQN`, `BC_ISNEN`): IEEE-754 `-0.0 == +0.0` & `NaN != NaN`! */
#define DEF_ISKN(NAME, ON_EQ, ON_NE, VA_EXPR) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint64_t va = (VA_EXPR); \
  (void)acc; \
  if (__builtin_expect(sj_tv_isnum(va), 1)) { \
    if (sj_u64_to_num(va) == sj_kslot(kbase, SJ_HOLE_U32(1))->n) \
      SJ_MT return ON_EQ(L, kbase, dispatch, base, va); \
    SJ_MT return ON_NE(L, kbase, dispatch, base, va); \
  } \
  SJ_K64_CDATA_COLD(va) \
  SJ_MT return ON_NE(L, kbase, dispatch, base, va); \
}

DEF_ISKN(ISEQN, __sj_cont_target, __sj_cont_next, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISKN(ISNEN, __sj_cont_next, __sj_cont_target, sj_slot(base, SJ_HOLE_U32(0))->u64)
DEF_ISKN(ISEQN_acc, __sj_cont_target, __sj_cont_next, acc)
DEF_ISKN(ISNEN_acc, __sj_cont_next, __sj_cont_target, acc)

#if LJ_HASFFI
/* Cold cdata equality helper (`mjit_h_equal_cd_fast`: 0=fall, 1=jump, >1=osr_pc). */
SJ_CC uint64_t stencil_BC_EQUAL_CD_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  uintptr_t res;
  TValue *nbase;
  (void)acc;
  res = SJ_CALL_HELPER(
      uintptr_t, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_equal_cd_fast, L, base, ins, pc_next);
  nbase = L->base;
  if (res == 0u)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
  if (res == 1u)
    SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, res);
}
#endif

/* -- Variable Equality (`BC_ISEQV`, `BC_ISNEV`) -------------------------- */

SJ_CC uint64_t stencil_BC_ISEQV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t va = sj_slot(base, ra_ofs)->u64;
  uint64_t vd = sj_slot(base, rd_ofs)->u64;
  uint32_t ita, itd;
  (void)acc;
  if (__builtin_expect(sj_tv_isnum(va) && sj_tv_isnum(vd), 1)) {
    if (sj_u64_to_num(va) == sj_u64_to_num(vd))
      SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
  }
  ita = sj_tv_itype(va);
  itd = sj_tv_itype(vd);
#if LJ_HASFFI
  if (__builtin_expect(ita == LJ_TCDATA || itd == LJ_TCDATA, 0))
    SJ_MT return __sj_cont_cold2(L, kbase, dispatch, base, 0);
#endif
  if (va == vd)
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  if (ita != itd)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
  if (__builtin_expect(ita == LJ_TTAB || ita == LJ_TUDATA, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_ISNEV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  uint64_t va = sj_slot(base, ra_ofs)->u64;
  uint64_t vd = sj_slot(base, rd_ofs)->u64;
  uint32_t ita, itd;
  (void)acc;
  if (__builtin_expect(sj_tv_isnum(va) && sj_tv_isnum(vd), 1)) {
    if (sj_u64_to_num(va) == sj_u64_to_num(vd))
      SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  }
  ita = sj_tv_itype(va);
  itd = sj_tv_itype(vd);
#if LJ_HASFFI
  if (__builtin_expect(ita == LJ_TCDATA || itd == LJ_TCDATA, 0))
    SJ_MT return __sj_cont_cold2(L, kbase, dispatch, base, 0);
#endif
  if (va == vd)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
  if (ita != itd)
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
  if (__builtin_expect(ita == LJ_TTAB || ita == LJ_TUDATA, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_EQUAL_MM_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  uint32_t is_ne = SJ_HOLE_U32(2);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  uintptr_t res;
  TValue *nbase;
  (void)acc;
  res = SJ_CALL_HELPER(
      uintptr_t, (lua_State *, TValue *, uint32_t, uint32_t, uint32_t, const BCIns *),
      mjit_h_equal_fast, L, base, ra, rd, is_ne, pc_next);
  nbase = L->base;
  if (res == 0u)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
  if (res == 1u)
    SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, res);
}

/* -- Relational Comparisons (`BC_ISLT`, `BC_ISGE`, `BC_ISLE`, `BC_ISGT`) - */

/* `_acca` / `_accd` variants take `ra` / `rd` from the live `acc` register
** (`KSHORT tmp, k; ISLT x, tmp`, `TGETS t, self, k; ISGE t, x`). Unordered (NaN)
** operands always fail `isless`/`islessequal`, so ISGE/ISGT take the branch. */
#define DEF_CMP_NUM(NAME, EXPR, VA_EXPR, VD_EXPR) \
SJ_CC uint64_t stencil_BC_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint64_t va = (VA_EXPR); \
  uint64_t vd = (VD_EXPR); \
  double na, nd; \
  (void)acc; \
  if (__builtin_expect(!sj_tv_isnum(va) || !sj_tv_isnum(vd), 0)) \
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0); \
  na = sj_u64_to_num(va); \
  nd = sj_u64_to_num(vd); \
  if (EXPR) \
    SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0); \
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0); \
}

#define SJ_CMP_VA sj_slot(base, SJ_HOLE_U32(0))->u64
#define SJ_CMP_VD sj_slot(base, SJ_HOLE_U32(1))->u64
#define DEF_CMP_NUM3(NAME, EXPR) \
  DEF_CMP_NUM(NAME, EXPR, SJ_CMP_VA, SJ_CMP_VD) \
  DEF_CMP_NUM(NAME##_acca, EXPR, acc, SJ_CMP_VD) \
  DEF_CMP_NUM(NAME##_accd, EXPR, SJ_CMP_VA, acc)

DEF_CMP_NUM3(ISLT, __builtin_isless(na, nd))
DEF_CMP_NUM3(ISGE, !__builtin_isless(na, nd))
DEF_CMP_NUM3(ISLE, __builtin_islessequal(na, nd))
DEF_CMP_NUM3(ISGT, !__builtin_islessequal(na, nd))

SJ_CC uint64_t stencil_BC_COMP_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  uint32_t op = SJ_HOLE_U32(2);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  uintptr_t res;
  TValue *nbase;
  (void)acc;
  res = SJ_CALL_HELPER(
      uintptr_t, (lua_State *, TValue *, uint32_t, uint32_t, uint32_t, const BCIns *),
      mjit_h_comp_fast, L, base, ra, rd, op, pc_next);
  nbase = L->base;
  if (res == 0u)
    SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
  if (res == 1u)
    SJ_MT return __sj_cont_target(L, kbase, dispatch, nbase, 0);
  SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, res);
}

/* -- Type Guards (`BC_ISTYPE`, `BC_ISNUM`) ------------------------------- */

SJ_CC uint64_t stencil_BC_ISTYPE(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  uint64_t va = sj_slot(base, ra_ofs)->u64;
  (void)acc;
  if (__builtin_expect((uint32_t)(sj_tv_itype(va) + rd) != 0u, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, va);
}

SJ_CC uint64_t stencil_BC_ISNUM(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint64_t va = sj_slot(base, ra_ofs)->u64;
  (void)acc;
  if (__builtin_expect(!sj_tv_isnum(va), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, va);
}

SJ_CC uint64_t stencil_BC_ISTYPE_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(
      void, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
      mjit_h_istype, L, base, ra, rd, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}
