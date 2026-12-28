/*
** StarveJIT Phase 1B: Upvalues, Closures & Inline-Cached Table Stencils.
*/

#include "mjit_stencils.h"

/* -- Upvalues & Closures (`UGET`, `USET*`, `UCLO`, `FNEW`) --------------- */

static LJ_AINLINE GCupval *sj_curr_uv(TValue *base, uint32_t uv_ofs_bytes)
{
  GCfuncL *fn = (GCfuncL *)sj_tv_gcptr((base - 2)->u64);
  GCRef *uvp = (GCRef *)((char *)fn->uvptr + uv_ofs_bytes);
  return gco2uv(gcref(*uvp));
}

SJ_CC uint64_t stencil_BC_UGET(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t uv_ofs = SJ_HOLE_U32(1);
  GCupval *uv = sj_curr_uv(base, uv_ofs);
  uint64_t v = uvval(uv)->u64;
  (void)acc;
  sj_slot(base, ra_ofs)->u64 = v;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_USETV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t uv_ofs = SJ_HOLE_U32(0);
  uint32_t rd_ofs = SJ_HOLE_U32(1);
  GCupval *uv = sj_curr_uv(base, uv_ofs);
  TValue *tv = uvval(uv);
  uint64_t v = sj_slot(base, rd_ofs)->u64;
  (void)acc;
  tv->u64 = v;
  if (__builtin_expect(uv->closed != 0 && sj_tv_isgcv(v), 0)) {
    GCobj *o = (GCobj *)sj_tv_gcptr(v);
    if (__builtin_expect(iswhite(o), 0))
      SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, (uintptr_t)tv);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_USETS(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t uv_ofs = SJ_HOLE_U32(0);
  GCobj *str_gco = (GCobj *)(uintptr_t)SJ_HOLE_U64(0);
  uint64_t tagged_str = ((uint64_t)LJ_TSTR << 47) | (uintptr_t)str_gco;
  GCupval *uv = sj_curr_uv(base, uv_ofs);
  TValue *tv = uvval(uv);
  (void)acc;
  tv->u64 = tagged_str;
  if (__builtin_expect(uv->closed != 0 && iswhite(str_gco), 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, (uintptr_t)tv);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, tagged_str);
}

SJ_CC uint64_t stencil_BC_USET_barrier_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  SJ_CALL_HELPER(void, (lua_State *, TValue *),
                 mjit_h_barrieruv, L, (TValue *)(uintptr_t)acc);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_USETN(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t uv_ofs = SJ_HOLE_U32(0);
  uint32_t kd_ofs = SJ_HOLE_U32(1);
  GCupval *uv = sj_curr_uv(base, uv_ofs);
  uint64_t v = sj_kslot(kbase, kd_ofs)->u64;
  (void)acc;
  uvval(uv)->u64 = v;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
}

SJ_CC uint64_t stencil_BC_USETP(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t uv_ofs = SJ_HOLE_U32(0);
  uint64_t pri_u64 = SJ_HOLE_U64(0);
  GCupval *uv = sj_curr_uv(base, uv_ofs);
  (void)acc;
  uvval(uv)->u64 = pri_u64;
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, pri_u64);
}

SJ_CC uint64_t stencil_BC_UCLO_fall(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  GCobj *ouv = gcref(L->openupval);
  TValue *lvl = sj_slot(base, ra_ofs);
  (void)acc;
  if (__builtin_expect(ouv != NULL && uvval(gco2uv(ouv)) >= lvl, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_closeuv_fast, L, lvl);
  }
  SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_UCLO_jmp(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  GCobj *ouv = gcref(L->openupval);
  TValue *lvl = sj_slot(base, ra_ofs);
  (void)acc;
  if (__builtin_expect(ouv != NULL && uvval(gco2uv(ouv)) >= lvl, 0)) {
    SJ_CALL_HELPER(void, (lua_State *, TValue *), mjit_h_closeuv_fast, L, lvl);
  }
  SJ_MT return __sj_cont_target(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_FNEW(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(void, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
                 mjit_h_fnew_fast, L, base, ra, rd, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}

/* -- Table Allocation (`BC_TNEW`, `BC_TDUP`) ----------------------------- */

SJ_CC uint64_t stencil_BC_TNEW(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(void, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
                 mjit_h_tnew_fast, L, base, ra, rd, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}

SJ_CC uint64_t stencil_BC_TDUP(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(void, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
                 mjit_h_tdup_fast, L, base, ra, rd, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}

/* -- Inline-Cached Globals & String Fields (`GGET`, `GSET`, `TGETS`, `TSETS`) */

SJ_CC uint64_t stencil_BC_GGET_IC(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  SJMjitGGetIC *ic = (SJMjitGGetIC *)(uintptr_t)SJ_HOLE_U64(0);
  uint64_t tagged_ks = SJ_HOLE_U64(1);
  GCfuncL *fn = (GCfuncL *)sj_tv_gcptr((base - 2)->u64);
  GCtab *env = tabref(fn->env);
  Node *nbase;
  (void)acc;
  if (__builtin_expect(env == ic->env, 1)) {
    nbase = noderef(env->node);
    if (__builtin_expect(nbase == ic->node_base && env->hmask == ic->hmask, 1)) {
      Node *n = (Node *)((char *)nbase + ic->node_ofs);
      if (__builtin_expect(n->key.u64 == tagged_ks, 1)) {
        uint64_t v = n->val.u64;
        if (__builtin_expect(v != (uint64_t)-1, 1)) {
          sj_slot(base, ra_ofs)->u64 = v;
          SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
        }
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_GGET_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  GCstr *key = (GCstr *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(1);
  SJMjitGGetIC *ic = (SJMjitGGetIC *)(uintptr_t)SJ_HOLE_U64(2);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, GCstr *, const BCIns *, SJMjitGGetIC *),
      mjit_h_gget_ic, L, base, ra, key, pc_next, ic);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, nbase[ra].u64);
}

SJ_CC uint64_t stencil_BC_GSET(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_isgset = SJ_HOLE_U32(0);
  GCstr *key = (GCstr *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(1);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, GCstr *, const BCIns *),
      mjit_h_tsets, L, base, ra_isgset, key, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* Monomorphic `BC_TGETS` IC probe shared by every `stencil_BC_TGETS_IC*` super-stencil.
** Returns the non-nil hit value, or nil (`-1`) for any miss (-> cold `mjit_h_tgets_ic`):
**  1. Own-field node hit (`ic->hmask`/`ic->node_ofs`, `inst.components`).
**  2. Inline 1-hop self-indexing OOP method hit (`obj:Method()`), bit-identical to the
**     `mjit_h_tgets_ic` step-3 IC: own bloom proves `key` absent from `t`, live
**     `t->metatable == ic->mt` (compared, never dereferenced through `ic`), live
**     `SJ_TAB_SELFIDX_BIT` (`mt.__index == mt`), live `mt->hmask == ic->mt_hmask`
**     (bounds `mt_node_ofs`), live node key == `key` and live value != nil. */
static LJ_AINLINE uint64_t sj_tgets_ic_probe(GCtab *t, const SJMjitIC *ic,
                                             uint64_t tagged_ks, uint32_t bloom_bit)
{
  uint32_t hm = ic->hmask;
  GCtab *mt;
  if (__builtin_expect(hm != 0u && hm == t->hmask, 1)) {
    Node *n = (Node *)((char *)noderef(t->node) + ic->node_ofs);
    if (__builtin_expect(n->key.u64 == tagged_ks, 1))
      return n->val.u64;
  }
  mt = tabref(t->metatable);
  if (mt == NULL || mt != ic->mt) return (uint64_t)-1;
  if (!(mt->nomm & SJ_TAB_SELFIDX_BIT)) return (uint64_t)-1;
  if (t->sj_str_bloom & bloom_bit) return (uint64_t)-1;
  {
    uint32_t mofs = ic->mt_node_ofs;
    uint32_t mhm = ic->mt_hmask;
    if ((mofs & 1u) || mhm == 0u) return (uint64_t)-1;
    if (mhm != mt->hmask) return (uint64_t)-1;
    {
      Node *n = (Node *)((char *)noderef(mt->node) + mofs);
      if (n->key.u64 == tagged_ks)
        return n->val.u64;
    }
  }
  return (uint64_t)-1;
}

/* `BC_TGETS` IC super-stencils: `_IC` loads `base[rb]`; `_IC_acc` consumes the table
** still live in the `acc` register from the previous instruction (`TGETS -> TGETS`
** chains, `GGET/UGET -> TGETS`, and the `MOV func+2, obj; TGETS func, obj, k`
** method-call pair), skipping the store->load->tag-check stall. */
#define DEF_TGETS_IC(NAME, TV_EXPR) \
SJ_CC uint64_t stencil_##NAME( \
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc) \
{ \
  uint32_t ra_ofs = SJ_HOLE_U32(0); \
  SJMjitIC *ic = (SJMjitIC *)(uintptr_t)SJ_HOLE_U64(0); \
  uint64_t tagged_ks = SJ_HOLE_U64(1); \
  uint64_t tv = (TV_EXPR); \
  (void)acc; \
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB, 1)) { \
    uint64_t v = sj_tgets_ic_probe((GCtab *)sj_tv_gcptr(tv), ic, tagged_ks, \
                                   SJ_HOLE_U32(2)); \
    if (__builtin_expect(v != (uint64_t)-1, 1)) { \
      sj_slot(base, ra_ofs)->u64 = v; \
      SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v); \
    } \
  } \
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0); \
}

DEF_TGETS_IC(BC_TGETS_IC, sj_slot(base, SJ_HOLE_U32(1))->u64)
DEF_TGETS_IC(BC_TGETS_IC_acc, acc)

SJ_CC uint64_t stencil_BC_TGETS_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_rb = SJ_HOLE_U32(0);
  GCstr *key = (GCstr *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(1);
  SJMjitIC *ic = (SJMjitIC *)(uintptr_t)SJ_HOLE_U64(2);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, GCstr *, const BCIns *, SJMjitIC *),
      mjit_h_tgets_ic, L, base, ra_rb, key, pc_next, ic);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, nbase[ra_rb & 0xffu].u64);
}

/* Inline `BC_TSETS` IC hit for non-std-gkey strings (skips `sj_g_std_env` check). */
SJ_CC uint64_t stencil_BC_TSETS_IC(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  SJMjitIC *ic = (SJMjitIC *)(uintptr_t)SJ_HOLE_U64(0);
  uint64_t tagged_ks = SJ_HOLE_U64(1);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  global_State *g = sj_disp2g(dispatch);
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB, 1)) {
    GCtab *t = (GCtab *)sj_tv_gcptr(tv);
    uint32_t hm = ic->hmask;
    if (__builtin_expect(
          !(t->marked & LJ_GC_BLACK) &&
          !(t->sj_fb_voted & (SJ_TAB_IS_MT2 | SJ_TAB_EVER_MT)) &&
          t != g->sj_prop_env &&
          hm != 0u && hm == t->hmask, 1)) {
      Node *n = (Node *)((char *)noderef(t->node) + ic->node_ofs);
      if (__builtin_expect(n->key.u64 == tagged_ks && n->val.u64 != (uint64_t)-1, 1)) {
        uint64_t val = sj_slot(base, ra_ofs)->u64;
        t->nomm = 0;
        n->val.u64 = val;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

/* Inline `BC_TSETS` IC hit for watched `SJ_STR_STD_GKEY` strings (`t != g->sj_g_std_env`). */
SJ_CC uint64_t stencil_BC_TSETS_IC_stdk(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  SJMjitIC *ic = (SJMjitIC *)(uintptr_t)SJ_HOLE_U64(0);
  uint64_t tagged_ks = SJ_HOLE_U64(1);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  global_State *g = sj_disp2g(dispatch);
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB, 1)) {
    GCtab *t = (GCtab *)sj_tv_gcptr(tv);
    uint32_t hm = ic->hmask;
    if (__builtin_expect(
          !(t->marked & LJ_GC_BLACK) &&
          !(t->sj_fb_voted & (SJ_TAB_IS_MT2 | SJ_TAB_EVER_MT)) &&
          t != g->sj_prop_env && t != g->sj_g_std_env &&
          hm != 0u && hm == t->hmask, 1)) {
      Node *n = (Node *)((char *)noderef(t->node) + ic->node_ofs);
      if (__builtin_expect(n->key.u64 == tagged_ks && n->val.u64 != (uint64_t)-1, 1)) {
        uint64_t val = sj_slot(base, ra_ofs)->u64;
        t->nomm = 0;
        n->val.u64 = val;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_TSETS_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_rb = SJ_HOLE_U32(0);
  GCstr *key = (GCstr *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(1);
  SJMjitIC *ic = (SJMjitIC *)(uintptr_t)SJ_HOLE_U64(2);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, GCstr *, const BCIns *, SJMjitIC *),
      mjit_h_tsets_ic, L, base, ra_rb, key, pc_next, ic);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* -- Integer & Variable Table Indexing (`TGETB`, `TSETB`, `TGETV`, `TSETV`, `TGETR`, `TSETR`, `TSETM`) */

SJ_CC uint64_t stencil_BC_TGETB(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  uint32_t idx = SJ_HOLE_U32(2);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB, 1)) {
    GCtab *t = (GCtab *)sj_tv_gcptr(tv);
    if (__builtin_expect(idx > 0u && idx < t->asize, 1)) {
      uint64_t v = tvref(t->array)[idx].u64;
      GCtab *mt;
      if (__builtin_expect(v != (uint64_t)-1, 1)) {
        sj_slot(base, ra_ofs)->u64 = v;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
      }
      mt = tabref(t->metatable);
      if (mt == NULL || (mt->nomm & (1u << MM_index))) {
        sj_slot(base, ra_ofs)->u64 = (uint64_t)-1;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, (uint64_t)-1);
      }
    } else if (idx > 0u && t->hmask == 0u) {
      GCtab *mt = tabref(t->metatable);
      if (mt == NULL || (mt->nomm & (1u << MM_index))) {
        sj_slot(base, ra_ofs)->u64 = (uint64_t)-1;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, (uint64_t)-1);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_TSETB(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  uint32_t idx = SJ_HOLE_U32(2);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB, 1)) {
    GCtab *t = (GCtab *)sj_tv_gcptr(tv);
    if (__builtin_expect(idx > 0u && idx < t->asize &&
                         !(t->sj_fb_voted & SJ_TAB_IS_MT2), 1)) {
      TValue *slot = &tvref(t->array)[idx];
      GCtab *mt;
      if (__builtin_expect(slot->u64 != (uint64_t)-1, 1) ||
          (mt = tabref(t->metatable)) == NULL ||
          (mt->nomm & (1u << MM_newindex))) {
        TValue *val_tv = sj_slot(base, ra_ofs);
        uint64_t val = val_tv->u64;
        slot->u64 = val;
        if (__builtin_expect((t->marked & LJ_GC_BLACK) != 0 && sj_tv_isgcv(val), 0)) {
          SJ_CALL_HELPER(void, (lua_State *, GCtab *, const TValue *),
                         mjit_h_barriert, L, t, val_tv);
        }
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

/* Inline `BC_TGETV` integer array fast path + non-shaped string-key hash probe
** (`self.tags[tag]`, `inst.components[name]`) + `mjit_h_tgetv_fast` fallback. */
SJ_CC uint64_t stencil_BC_TGETV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  uint32_t rc_ofs = SJ_HOLE_U32(2);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  uint64_t kv = sj_slot(base, rc_ofs)->u64;
  GCtab *t;
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) != LJ_TTAB, 0))
    SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
  t = (GCtab *)sj_tv_gcptr(tv);
  if (__builtin_expect(sj_tv_isnum(kv), 1)) {
    double dk = sj_u64_to_num(kv);
    int32_t ik = (int32_t)dk;
    if (__builtin_expect((double)ik == dk && ik > 0 && (uint32_t)ik < t->asize &&
                         !(t->sj_fb_voted & SJ_TAB_IS_MT2), 1)) {
      uint64_t v = tvref(t->array)[ik].u64;
      if (__builtin_expect(v != (uint64_t)-1, 1)) {
        sj_slot(base, ra_ofs)->u64 = v;
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
      }
    }
  } else if (sj_tv_itype(kv) == LJ_TSTR && !sj_tab_is_shaped(t)) {
    /* Bit-identical to `mjit_h_tgetv_fast`'s non-shaped string branch. */
    const GCstr *key = (const GCstr *)sj_tv_gcptr(kv);
    uint64_t v = (uint64_t)-1;
    GCtab *mt;
    if (t->sj_str_bloom & (1u << (key->sid & 31u))) {
      Node *n = &noderef(t->node)[key->sid & t->hmask];
      do {
        if (n->key.u64 == kv) { v = n->val.u64; break; }
        n = nextnode(n);
      } while (n != NULL);
    }
    if (v == (uint64_t)-1) {
      mt = tabref(t->metatable);
      if (__builtin_expect(mt != NULL && !(mt->nomm & (1u << MM_index)), 0))
        SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
    }
    sj_slot(base, ra_ofs)->u64 = v;
    SJ_MT return __sj_cont_next(L, kbase, dispatch, base, v);
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_TGETV_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_tgetv_fast, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

/* Inline `BC_TSETV` integer array fast path + `mjit_h_tsetv_fast` fallback. */
SJ_CC uint64_t stencil_BC_TSETV(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra_ofs = SJ_HOLE_U32(0);
  uint32_t rb_ofs = SJ_HOLE_U32(1);
  uint32_t rc_ofs = SJ_HOLE_U32(2);
  uint64_t tv = sj_slot(base, rb_ofs)->u64;
  uint64_t kv = sj_slot(base, rc_ofs)->u64;
  (void)acc;
  if (__builtin_expect(sj_tv_itype(tv) == LJ_TTAB && sj_tv_isnum(kv), 1)) {
    GCtab *t = (GCtab *)sj_tv_gcptr(tv);
    double dk = sj_u64_to_num(kv);
    int32_t ik = (int32_t)dk;
    if (__builtin_expect((double)ik == dk && ik > 0 && (uint32_t)ik < t->asize &&
                         !(t->sj_fb_voted & SJ_TAB_IS_MT2), 1)) {
      TValue *slot = &tvref(t->array)[ik];
      GCtab *mt;
      if (__builtin_expect(slot->u64 != (uint64_t)-1, 1) ||
          (mt = tabref(t->metatable)) == NULL ||
          (mt->nomm & (1u << MM_newindex))) {
        TValue *val_tv = sj_slot(base, ra_ofs);
        uint64_t val = val_tv->u64;
        slot->u64 = val;
        if (__builtin_expect((t->marked & LJ_GC_BLACK) != 0 && sj_tv_isgcv(val), 0)) {
          SJ_CALL_HELPER(void, (lua_State *, GCtab *, const TValue *),
                         mjit_h_barriert, L, t, val_tv);
        }
        SJ_MT return __sj_cont_next(L, kbase, dispatch, base, 0);
      }
    }
  }
  SJ_MT return __sj_cont_cold(L, kbase, dispatch, base, 0);
}

SJ_CC uint64_t stencil_BC_TSETV_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_tsetv_fast, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_TGET_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_tget, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_TSET_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ins = SJ_HOLE_U32(0);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  const BCIns *osr;
  TValue *nbase;
  (void)acc;
  osr = SJ_CALL_HELPER(
      const BCIns *, (lua_State *, TValue *, uint32_t, const BCIns *),
      mjit_h_tset, L, base, ins, pc_next);
  nbase = L->base;
  if (__builtin_expect(osr != NULL, 0))
    SJ_MT return __sj_cont_osr_exit(L, kbase, dispatch, nbase, (uintptr_t)osr);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, nbase, 0);
}

SJ_CC uint64_t stencil_BC_TSETM(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc)
{
  uint32_t ra = SJ_HOLE_U32(0);
  uint32_t rd = SJ_HOLE_U32(1);
  const BCIns *pc_next = (const BCIns *)(uintptr_t)SJ_HOLE_U64(0);
  (void)acc;
  SJ_CALL_HELPER(
      void, (lua_State *, TValue *, uint32_t, uint32_t, const BCIns *),
      mjit_h_tsetm, L, base, ra, rd, pc_next);
  SJ_MT return __sj_cont_next(L, kbase, dispatch, L->base, 0);
}
