/*
** StarveJIT Cross-Platform Direct-Bridge Guards, Opt 62A `__index`/Shape Cache
** & `Luna<T>` TValue Extraction Helpers (`dst/opt/common/sj_opt_db_guards.h`)
**
** Unifies:
**   1. Opt 64A / `STARVEJIT-31` / `STARVEJIT-63` IEEE-754 finite-float masks
**      and NaN/Inf rejection
**   2. Physics active/in-world/sleep-callback & `cEntity` Retire/SetParent/
**      SetPosition/SetRotation Lua re-entry guard decision predicates
**   3. Opt 62A `SJShape` / `GCtab` O(1) lookup & read-only `__index` callback
**      absence prover (`sj_common_phys_can_skip_cb_readonly`)
**   4. Opt 70D / 73E / 75D `Luna<T>` registry Node* validation & zero-Lua-API
**      `TValue` userdata / `toarrayornil` / `Pathfinder:IsClear` helpers
**
** NOTE ON VERIFIER #3 (`tools/verify_bin_cfg.py` Check C):
**   Check C parses `.inc` slices to audit struct field offsets read by Direct-
**   Bridge wrappers before engine RVA calls. Keep Direct-Bridge wrapper offset
**   loads inside `linux/<slice>.inc` & `win64_engine/<slice>.inc` and pass
**   extracted values into the pure decision kernels below.
*/

#ifndef SJ_OPT_DB_GUARDS_H
#define SJ_OPT_DB_GUARDS_H

#include "sj_opt_common_base.h"
#include "luajit.h"
#include "lauxlib.h"
#include "lj_tab.h"
#include "lj_gc.h"

/* =========================================================================
** 1. IEEE-754 Finite-Float & NaN/Inf Rejection (`STARVEJIT-31` / Opt 64A)
** ========================================================================= */

/* Pure integer exponent-mask check (`NOFPRCLOBBER` / `target("no-sse")` safe):
   finite iff IEEE-754 biased exponent != 0xff. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_f32_bits_is_finite(uint32_t bits)
{
  return ((bits & 0x7f800000u) != 0x7f800000u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_f64_bits_is_finite(uint64_t bits)
{
  return ((bits & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL) ? 1 : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_f32_is_finite(float x)
{
  uint32_t u;
  memcpy(&u, &x, sizeof(u));
  return sj_common_f32_bits_is_finite(u);
}

SJ_OPT_UNUSED_INLINE int sj_common_f32_vec3_is_finite(float x, float y, float z)
{
  uint32_t ux, uy, uz;
  memcpy(&ux, &x, sizeof(ux));
  memcpy(&uy, &y, sizeof(uy));
  memcpy(&uz, &z, sizeof(uz));
  return (((ux & 0x7f800000u) != 0x7f800000u) &&
          ((uy & 0x7f800000u) != 0x7f800000u) &&
          ((uz & 0x7f800000u) != 0x7f800000u)) ? 1 : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_f64_is_finite(double x)
{
  uint64_t u;
  memcpy(&u, &x, sizeof(u));
  return sj_common_f64_bits_is_finite(u);
}

/* =========================================================================
** 2. `cEntity` & `cPhysicsComponent` Opt 64A / `STARVEJIT-63` Guard Predicates
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_is_retired(const uint8_t *ent)
{
  return (!ent || SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) != 0u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_is_valid(const uint8_t *ent)
{
  return (ent && SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_RETIRED) == 0u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_is_sleeping(const uint8_t *ent)
{
  return (ent && SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING) != 0u) ? 1 : 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_in_spatial_hash(const uint8_t *ent)
{
  return (ent && SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_IN_SPATIAL_HASH) != 0u) ? 1 : 0;
}

/* Exact cPhysicsComponent::ShouldBeActive predicate across Linux & Win64. */
SJ_OPT_UNUSED_INLINE int sj_common_phys_should_be_active(const uint8_t *phys)
{
  const uint8_t *ent;
  if (!phys || SJ_ABI_RD(uint8_t, phys, SJ_PHYS_OFF_ACTIVE) == 0u)
    return 0;
  ent = (const uint8_t *)sj_abi_rd_ptr(phys, SJ_PHYS_OFF_OWNER_ENT);
  if (!ent)
    return 0;
  if (SJ_ABI_RD(uint16_t, phys, SJ_PHYS_OFF_WAKE_CNT) == 0u &&
      SJ_ABI_RD(uint8_t, ent, SJ_ENT_OFF_SLEEPING) != 0u &&
      SJ_ABI_RD(uint8_t, phys, SJ_PHYS_OFF_KEEP_ON_SLEEP) == 0u)
    return 0;
  if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_PARENT) != NULL)
    return 0;
  return 1;
}

/* Returns 1 iff `phys->mBody != NULL` and `body->m_broadphaseHandle != NULL`. */
SJ_OPT_UNUSED_INLINE int sj_common_phys_body_in_broadphase(const uint8_t *phys)
{
  const uint8_t *body;
  if (!phys)
    return 0;
  body = (const uint8_t *)sj_abi_rd_ptr(phys, SJ_PHYS_OFF_BODY);
  if (!body)
    return 0;
  return (sj_abi_rd_ptr(body, SJ_BT_BODY_OFF_BROADPHASE_HANDLE) != NULL) ? 1 : 0;
}

/* Opt 64A: UpdateActiveState Direct-Bridge action decision:
   0 = safe inline call (no Lua callback), 1 = safe inline call suppressing
   notify_lua (OnPhysicsWake proven no-op), -1 = bail out to stock Lua C-call. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_phys_direct_action_decide(int has_body,
                                                             int in_world,
                                                             int want_after,
                                                             int notify_lua,
                                                             int wake_skip_proven)
{
  if (!has_body)
    return 0;
  if (want_after) {
    if (in_world || !notify_lua)
      return 0;
    return wake_skip_proven ? 1 : -1;
  }
  if (!in_world || !notify_lua)
    return 0;
  return -1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_phys_sleep_skip_mode_decide(int in_bullet,
                                                               int in_defer,
                                                               int in_flush_batch,
                                                               int comps_empty)
{
  if (!in_bullet && !in_defer)
    return 0;
  if (comps_empty)
    return 1;
  if (in_flush_batch)
    return 2;
  return 3;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_phys_vel_is_leaf_safe_decide(int has_waker,
                                                                int waker_enabled)
{
  return (!has_waker || !waker_enabled) ? 1 : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_setpos_is_leaf_safe(int ent_registered,
                                                       int em_sleep_on,
                                                       int has_parent,
                                                       float dx, float dy, float dz,
                                                       int has_phys,
                                                       int phys_in_bullet,
                                                       int phys_want_active,
                                                       int phys_body_flag0)
{
  if (ent_registered && em_sleep_on) {
    float dist_sq;
    if (has_parent)
      return 0;
    dist_sq = dx * dx + dy * dy + dz * dz;
    if (!(dist_sq <= 1.0f))
      return 0;
  }
  if (has_phys && phys_in_bullet && !phys_want_active && phys_body_flag0)
    return 0;
  return 1;
}

SJ_OPT_UNUSED_INLINE int sj_common_setpos_is_leaf_safe_v2(int ent_registered,
                                                          int em_sleep_on,
                                                          int has_parent,
                                                          int has_platform_children,
                                                          float dx, float dy, float dz,
                                                          int has_phys,
                                                          int phys_in_bullet,
                                                          int phys_want_active,
                                                          int phys_body_flag0)
{
  if (has_platform_children)
    return 0;
  return sj_common_setpos_is_leaf_safe(ent_registered, em_sleep_on, has_parent,
                                       dx, dy, dz, has_phys, phys_in_bullet,
                                       phys_want_active, phys_body_flag0);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_setrot_is_leaf_safe(int has_platform_children,
                                                       int has_phys,
                                                       int phys_vel_safe)
{
  if (has_platform_children)
    return 0;
  if (has_phys && !phys_vel_safe)
    return 0;
  return 1;
}

/* Bounded recursive subtree check for attached mPlatformChildren (depth <= 8). */
SJ_OPT_UNUSED_INLINE int sj_common_ent_subtree_has_plat_children(const uint8_t *ent,
                                                                 int depth)
{
  void *const *cb;
  void *const *ce;
  void *const *it;
  if (!ent)
    return 0;
  if (depth > 8)
    return 1;
  if (sj_abi_rd_ptr(ent, SJ_ENT_OFF_PLATFORM_CHILDREN_BEGIN) !=
      sj_abi_rd_ptr(ent, SJ_ENT_OFF_PLATFORM_CHILDREN_END))
    return 1;
  cb = (void *const *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_BEGIN);
  ce = (void *const *)sj_abi_rd_ptr(ent, SJ_ENT_OFF_CHILDREN_END);
  if (!cb || cb == ce)
    return 0;
  if (ce < cb || (ce - cb) > 64)
    return 1;
  for (it = cb; it < ce; it++) {
    if (sj_common_ent_subtree_has_plat_children((const uint8_t *)(*it), depth + 1))
      return 1;
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_retire_is_nonreentrant(const void *netcomp,
                                                              const void *ch_beg,
                                                              const void *ch_end,
                                                              const void *fl_beg,
                                                              const void *fl_end)
{
  if (netcomp != NULL) return 0;
  if (ch_beg != ch_end) return 0;
  if (fl_beg != fl_end) return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_retire_is_nonreentrant_v2(const void *netcomp,
                                                                 const void *ch_beg,
                                                                 const void *ch_end,
                                                                 const void *fl_beg,
                                                                 const void *fl_end,
                                                                 int has_phys_waker)
{
  if (has_phys_waker)
    return 0;
  return sj_common_ent_retire_is_nonreentrant(netcomp, ch_beg, ch_end, fl_beg, fl_end);
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_setparent_decide_v1(const void *ent,
                                                       const void *cur_parent,
                                                       const void *new_parent,
                                                       uint8_t pre_flush_flag)
{
  if (!ent || cur_parent == new_parent)
    return 0;
  if (pre_flush_flag == 0u || ent == new_parent)
    return -1;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_setparent_decide_v2(const void *ent,
                                                       const void *cur_parent,
                                                       const void *new_parent,
                                                       uint8_t in_pending_add,
                                                       uint8_t in_spatial_hash,
                                                       uint8_t can_sleep,
                                                       uint8_t is_sleeping,
                                                       int has_children)
{
  if (!ent || cur_parent == new_parent)
    return 0;
  if (ent == new_parent)
    return -1;
  if (in_pending_add != 0u)
    return 1;
  if (in_spatial_hash == 0u)
    return 1;
  if (can_sleep == 0u && is_sleeping == 0u && !has_children)
    return 1;
  return -1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_setparent_decide_v3(const void *ent,
                                                       const void *cur_parent,
                                                       const void *new_parent,
                                                       uint8_t is_retired,
                                                       int has_platform,
                                                       int has_platform_children,
                                                       uint8_t in_spatial_hash,
                                                       int em_sleep_on,
                                                       uint8_t can_sleep,
                                                       uint8_t is_sleeping,
                                                       int has_children,
                                                       int same_spawn_tick)
{
  if (!ent || cur_parent == new_parent)
    return 0;
  if (ent == new_parent)
    return -1;
  if (is_retired != 0u)
    return -1;
  if (has_platform || has_platform_children)
    return -1;
  if (in_spatial_hash == 0u)
    return 1;
  if (has_children)
    return -1;
  if (!em_sleep_on)
    return 1;
  if (can_sleep == 0u && is_sleeping == 0u && !same_spawn_tick)
    return 1;
  return -1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_ent_flush_local_dirty_nv_decide(int has_ent,
                                                                   int has_netcomp,
                                                                   uint8_t has_dirty_nv)
{
  if (has_ent && has_netcomp && has_dirty_nv != 0u)
    return -1;
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_addcomp_precheck_v1(int has_ents_tab,
                                                       int ents_has_mt,
                                                       int has_inst_tab,
                                                       int can_setstr_norehash,
                                                       int has_mt_ref,
                                                       int has_mgr_cached)
{
  if (!has_ents_tab || ents_has_mt || !has_inst_tab ||
      !can_setstr_norehash || !has_mt_ref || !has_mgr_cached)
    return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_addcomp_precheck_v2(int ents_tab_ok,
                                                       int ents_has_mt,
                                                       int inst_tab_ok,
                                                       int can_norehash,
                                                       int allow_nothrow_rehash,
                                                       int mt_ref_ok,
                                                       int mgr_cache_ok,
                                                       int *out_need_rehash)
{
  if (out_need_rehash)
    *out_need_rehash = 0;
  if (!ents_tab_ok || ents_has_mt || !inst_tab_ok || !mt_ref_ok || !mgr_cache_ok)
    return 0;
  if (can_norehash)
    return 1;
  if (allow_nothrow_rehash) {
    if (out_need_rehash)
      *out_need_rehash = 1;
    return 1;
  }
  return 0;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_createent_precheck(int has_ents_tab,
                                                      int ents_has_mt,
                                                      uint32_t next_guid,
                                                      int can_setint,
                                                      int has_mt_ref,
                                                      int has_str_entity)
{
  if (!has_ents_tab || ents_has_mt || !has_mt_ref || !has_str_entity)
    return 0;
  if (next_guid > (uint32_t)INT32_MAX || !can_setint)
    return 0;
  return 1;
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_sim_spawnprefab_args_ok(int nargs,
                                                           int arg0_is_str,
                                                           int tail_all_nil,
                                                           int sim_state)
{
  if (sim_state == 2)
    return 0;
  if (nargs < 1 || nargs > 5 || !arg0_is_str)
    return 0;
  if (nargs > 1 && !tail_all_nil)
    return 0;
  return 1;
}

/* =========================================================================
** 3. Opt 62A `SJShape` / `GCtab` O(1) Lookup & Read-Only `__index` Prover
** ========================================================================= */

#if defined(STARVEJIT) && LJ_GC64
SJ_OPT_UNUSED_INLINE int32_t sj_common_shape_find_slot(const SJShape *sh,
                                                       const GCstr *key)
{
  uint32_t mask, idx;
  uint8_t ent;
  if (!sh || sh->nkeys == 0u)
    return -1;
  mask = (uint32_t)sh->hash_mask;
  idx = key->sid & mask;
  while ((ent = sh->slot_hash[idx]) != 0u) {
    uint32_t slot = (uint32_t)ent - 1u;
    if (sh->keys[slot] == key)
      return (int32_t)slot;
    idx = (idx + 1u) & mask;
  }
  return -1;
}
#endif

SJ_OPT_UNUSED_INLINE cTValue *sj_common_lj_tab_getstr_fast(const GCtab *t,
                                                           const GCstr *key)
{
  const Node *n;
  uint64_t ktv;
  if (!t || !key)
    return NULL;
#if defined(STARVEJIT) && LJ_GC64
  if (!(t->sj_str_bloom & (1u << (key->sid & 31u))))
    return NULL;
  if (sj_tab_is_shaped(t)) {
    int32_t slot = sj_common_shape_find_slot(sj_tab_shape(t), key);
    return (slot >= 0) ? &tvref(t->array)[slot] : NULL;
  }
#endif
  n = hashstr(t, key);
  ktv = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)key;
  do {
    if (n->key.u64 == ktv)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

SJ_OPT_UNUSED_INLINE cTValue *sj_common_lj_tab_getu32_fastmod(const GCtab *t,
                                                              uint32_t k,
                                                              uint64_t inv,
                                                              uint32_t divisor)
{
  TValue key;
  const Node *n;
  if (!t)
    return NULL;
  if (inarray(t, k))
    return arrayslot(t, k);
  key.n = (lua_Number)k;
  if (divisor == (t->hmask | 1u)) {
    uint32_t slot = sj_guid_remainder(key.u32.lo + key.u32.hi, inv, divisor);
    n = &noderef(t->node)[slot];
  } else {
    n = hashnum(t, &key);
  }
  do {
    if (tvisnum(&n->key) && n->key.n == key.n)
      return &n->val;
  } while ((n = nextnode(n)));
  return NULL;
}

SJ_OPT_UNUSED_INLINE cTValue *sj_common_lj_tab_getu32_fast(const GCtab *t,
                                                           uint32_t k)
{
  return sj_common_lj_tab_getu32_fastmod(t, k, 0, 0);
}

SJ_OPT_UNUSED_INLINE int sj_common_lj_tab_is_empty_fast(const GCtab *t)
{
  uint32_t i, asz, hm;
  if (!t) return 1;
#if defined(STARVEJIT) && LJ_GC64
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = sj_tab_shape(t);
    const TValue *slots = tvref(t->array);
    uint32_t nk = (uint32_t)sh->nkeys;
    for (i = 0u; i < nk; i++) {
      if (!tvisnil(&slots[i]))
        return 0;
    }
    return 1;
  }
#endif
  asz = t->asize;
  if (asz > 0u) {
    const TValue *arr = tvref(t->array);
    for (i = 0u; i < asz; i++) {
      if (!tvisnil(&arr[i]))
        return 0;
    }
  }
  hm = t->hmask;
  if (hm == 0u) {
    const Node *nd = noderef(t->node);
    return tvisnil(&nd[0].val) ? 1 : 0;
  }
  {
    const Node *nd = noderef(t->node);
    for (i = 0u; i <= hm; i++) {
      if (!tvisnil(&nd[i].val))
        return 0;
    }
  }
  return 1;
}

/* Exact normalized DST stock script path check (A-05). */
SJ_OPT_UNUSED_INLINE int sj_common_source_is_stock_script(const char *src,
                                                          const char *rel_path)
{
  const char *p = src;
  const char *q = rel_path;
  if (!p || !q)
    return 0;
  if (*p == '@' || *p == '=')
    p++;
  while (p[0] == '.' && (p[1] == '/' || p[1] == '\\'))
    p += 2;
  if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == '\\') &&
      p[3] == 'd' && p[4] == 'a' && p[5] == 't' && p[6] == 'a' &&
      (p[7] == '/' || p[7] == '\\')) {
    p += 8;
  } else if (p[0] == 'd' && p[1] == 'a' && p[2] == 't' && p[3] == 'a' &&
             (p[4] == '/' || p[4] == '\\')) {
    p += 5;
  }
  while (*p && *q) {
    char cp = (*p == '\\') ? '/' : *p;
    if (cp != *q)
      return 0;
    p++;
    q++;
  }
  return (*p == '\0' && *q == '\0') ? 1 : 0;
}

SJ_OPT_UNUSED_INLINE int sj_common_pw_ro_tab_has_key(const GCtab *t,
                                                     const GCstr *key)
{
  cTValue *tv = sj_common_lj_tab_getstr_fast(t, key);
  return (tv && !tvisnil(tv)) ? 1 : 0;
}

/* Opt 62A / Opt 72A: Bounded `__index` metatable chain step decision:
   0 = unsafe / bail, 1 = proven absent, 2 = follow table `__index`,
   3 = follow stock `Class(props)` closure `__index` (`_` + `mt`). */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_pw_ro_chain_decide_step(int has_key,
                                                           int has_mt,
                                                           int idx_kind,
                                                           int depth,
                                                           int max_depth)
{
  if (has_key)
    return 0;
  if (!has_mt)
    return 1;
  if (idx_kind == 0)
    return 1;
  if (depth + 1 >= max_depth)
    return 0;
  if (idx_kind == 1)
    return 2;
  if (idx_kind == 2)
    return 3;
  return 0;
}

typedef struct SjCommonPwRoCtx {
  lua_State   *L;
  const GCtab *ents;
  const GCstr *str_ents;
  const GCstr *str_comps;
  const GCstr *str_index;
  const GCstr *str_under;
  const GCstr *str_metatable;
  const void  *class_idx_fn;
} SjCommonPwRoCtx;

SJ_OPT_UNUSED_INLINE int sj_common_pw_ro_chain_lacks_key(const SjCommonPwRoCtx *ctx,
                                                         const GCtab *t,
                                                         const GCstr *key,
                                                         int max_depth)
{
  const GCtab *cur = t;
  int depth;
  if (!cur)
    return 1;
  if (!ctx)
    return 0;
  for (depth = 0; depth < max_depth; depth++) {
    int has_key = sj_common_pw_ro_tab_has_key(cur, key);
    const GCtab *mt = tabref(cur->metatable);
    cTValue *idx_tv = NULL;
    int idx_kind = 0;
    int step;
    if (mt) {
      if (!ctx->str_index)
        return 0;
      idx_tv = sj_common_lj_tab_getstr_fast(mt, ctx->str_index);
      if (!idx_tv || tvisnil(idx_tv))
        idx_kind = 0;
      else if (tvistab(idx_tv))
        idx_kind = 1;
      else if (tvisfunc(idx_tv) && ctx->class_idx_fn != NULL &&
               (const void *)funcV(idx_tv) == ctx->class_idx_fn)
        idx_kind = 2;
      else
        idx_kind = 3;
    }
    step = sj_common_pw_ro_chain_decide_step(has_key, mt != NULL, idx_kind,
                                             depth, max_depth);
    if (step == 1)
      return 1;
    if (step == 0)
      return 0;
    if (step == 2) {
      cur = tabV(idx_tv);
    } else {
      cTValue *utv;
      const GCtab *ut;
      if (!ctx->str_under || !ctx->str_metatable ||
          sj_common_pw_ro_tab_has_key(mt, ctx->str_metatable))
        return 0;
      utv = sj_common_lj_tab_getstr_fast(cur, ctx->str_under);
      if (!utv || !tvistab(utv))
        return 0;
      ut = tabV(utv);
      if (tabref(ut->metatable) != NULL ||
          sj_common_pw_ro_tab_has_key(ut, key))
        return 0;
      cur = mt;
    }
  }
  return 0;
}

/* =========================================================================
** 4. `Luna<T>` Registry Node Validation & `TValue` Extraction (`Opt 70D/73E/75D`)
** ========================================================================= */

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_luna_cached_mt_valid(const void *reg_tab,
                                                        const void *cached_reg_tab,
                                                        uint32_t reg_hmask,
                                                        uint32_t cached_reg_hmask,
                                                        const void *cached_node,
                                                        const void *node_key_str,
                                                        const void *cn_str,
                                                        int node_val_istab,
                                                        const void *node_val_tab,
                                                        const void *mt)
{
  if (!reg_tab || !cached_node || !cn_str || !mt)
    return 0;
  if (reg_tab != cached_reg_tab || reg_hmask != cached_reg_hmask)
    return 0;
  if (node_key_str != cn_str)
    return 0;
  if (!node_val_istab || node_val_tab != mt)
    return 0;
  return 1;
}

/* Opt 75D-1 (P0-2 UAF-safe): Validate reg_tab, reg_node base, hmask, and
   cached_node_idx BEFORE indexing reg_node[idx] or reading 64-bit key/val. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_luna_reg_node_hit_u64(const GCtab *reg_tab,
                                                         const Node *reg_node,
                                                         const GCtab *cached_reg_tab,
                                                         const Node *cached_reg_node,
                                                         uint32_t cached_reg_hmask,
                                                         uint32_t cached_node_idx,
                                                         const GCstr *cn_str,
                                                         const GCtab *cached_mt,
                                                         const GCtab *mt)
{
  uint32_t hmask = reg_tab->hmask;
  if (__builtin_expect(cached_reg_node != NULL &&
                       cached_reg_tab == reg_tab &&
                       cached_reg_node == reg_node &&
                       cached_reg_hmask == hmask &&
                       cached_node_idx <= hmask, 1)) {
    const Node *cn = &reg_node[cached_node_idx];
    uint64_t exp_key = ((uint64_t)LJ_TSTR << 47) | (uint64_t)(uintptr_t)cn_str;
    uint64_t exp_val = ((uint64_t)LJ_TTAB << 47) | (uint64_t)(uintptr_t)mt;
    if (__builtin_expect(cached_mt == mt &&
                         cn_str != NULL &&
                         cn->key.u64 == exp_key &&
                         cn->val.u64 == exp_val, 1))
      return 1;
  }
  return 0;
}

/* Itanium C++ PMF resolver for Luna<T>::RegType `{ fn_or_voff1, adj }`. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_luna_resolve_mfunc(uintptr_t mfunc_raw,
                                                      intptr_t adj,
                                                      void *proxy,
                                                      uintptr_t *out_fn,
                                                      void **out_this)
{
  uint8_t *this_ptr;
  uintptr_t fn;
  if (!proxy || mfunc_raw == 0u || !out_fn || !out_this)
    return 0;
  this_ptr = (uint8_t *)proxy + adj;
  if ((mfunc_raw & 1u) != 0u) {
    const uint8_t *vtbl = *(const uint8_t *const *)this_ptr;
    if (!vtbl)
      return 0;
    fn = *(const uintptr_t *)(vtbl + (mfunc_raw - 1u));
  } else {
    fn = mfunc_raw;
  }
  if (fn == 0u)
    return 0;
  *out_fn = fn;
  *out_this = (void *)this_ptr;
  return 1;
}

/* Opt 73E: Extract `Luna<T>::userdataType::self` from a Lua `TValue` iff its
   metatable matches `expected_mt` (or unconditionally if `expected_mt == NULL`). */
SJ_OPT_UNUSED_INLINE void *sj_common_tv_extract_luna_proxy(cTValue *tv,
                                                           const GCtab *expected_mt)
{
  const GCudata *ud;
  const SjLunaUserdata *lud;
  if (!tv || !tvisudata(tv))
    return NULL;
  ud = udataV(tv);
  if (ud->len < sizeof(SjLunaUserdata))
    return NULL;
  if (expected_mt != NULL && tabref(ud->metatable) != expected_mt)
    return NULL;
  lud = (const SjLunaUserdata *)uddata(ud);
  return lud->obj;
}

/* Opt 73E: Fast 3-float TValue stack extractor (`(x, y, z)` -> `float[3]`). */
SJ_OPT_UNUSED_INLINE int sj_common_tv_extract_f32_3(const TValue *base,
                                                    const TValue *top,
                                                    float out_pos[3])
{
  if ((top - base) < 3 ||
      !tvisnumber(&base[0]) || !tvisnumber(&base[1]) || !tvisnumber(&base[2]))
    return 0;
  out_pos[0] = (float)numberVnum(&base[0]);
  out_pos[1] = (float)numberVnum(&base[1]);
  out_pos[2] = (float)numberVnum(&base[2]);
  return 1;
}

/* Opt 73E: Trailing-nil trim length & zero-Lua-API `toarrayornil` builder. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_toarrayornil_trim_len(const uint8_t *is_nil_flags,
                                                         int top)
{
  int n = top;
  if (!is_nil_flags || n <= 0)
    return 0;
  while (n > 0 && is_nil_flags[n - 1] != 0u)
    n--;
  return n;
}

SJ_OPT_UNUSED_INLINE int sj_common_toarrayornil_fast(lua_State *L,
                                                     int enable_direct_arr)
{
  TValue *base = L->base;
  int n = (int)(L->top - base);
  while (n > 0 && tvisnil(&base[n - 1]))
    n--;
  if (n <= 0)
    return 0;
  lua_createtable(L, n, 0);
  if (enable_direct_arr) {
    GCtab *res = tabV(L->top - 1);
    base = L->base; /* reload after potential stack grow / GC */
    if (res && res->asize > (uint32_t)n && !isblack(obj2gco(res))) {
      TValue *arr = tvref(res->array);
      int i;
      for (i = 0; i < n; i++)
        arr[i + 1].u64 = base[i].u64;
      return 1;
    }
  }
  {
    int i;
    for (i = 1; i <= n; i++) {
      lua_pushvalue(L, i);
      lua_rawseti(L, -2, i);
    }
    return 1;
  }
}

/* Opt 65D: Exact Pathfinder:IsClear option StringHash -> flags[0..5] slot mapper. */
SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_pathfinder_opt_hash_to_slot(uint32_t h)
{
  switch (h) {
  case 0x2583a46fu: return 0; /* ignorecreep -> flags[0] */
  case 0x6080a217u: return 1; /* ignorewalls -> flags[1] */
  case 0xdb2e7e95u: return 2; /* allowocean  -> flags[2] */
  case 0x9390a778u: return 3; /* flags[3]                */
  case 0x173fbd9du: return 4; /* ignoreland  -> flags[4] */
  case 0x5784f61fu: return 5; /* flags[5]                */
  default:          return -1;
  }
}

SJ_OPT_NO_SSE
SJ_OPT_UNUSED_INLINE int sj_common_pf_apply_flag_hash(uint8_t flags[6],
                                                      uint32_t h,
                                                      uint8_t val)
{
  int slot = sj_common_pathfinder_opt_hash_to_slot(h);
  if (slot < 0)
    return 0;
  flags[slot] = val;
  return 1;
}

#endif /* SJ_OPT_DB_GUARDS_H */
