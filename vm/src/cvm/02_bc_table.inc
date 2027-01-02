/*
** StarveJIT CVM Slice 02 — Table Allocation, Indexing & Write Operations.
**
** Preserves 100% of StarveJIT's Lua 5.1 table parity and JIT guard contracts:
** - Key 0 lives in the hash part (never array[0]).
** - 32-bit sj_str_bloom filter, SJShape shaped-table lookups/writes,
**   SJ_TAB_SELFIDX_BIT inline metatable & userdata fast paths, and
**   SJ_TAB_IS_MT2 / sj_prop_env / sj_g_std_env invalidation epochs.
*/

/* -- Table helper inlines ------------------------------------------------ */

static LJ_AINLINE uint32_t sj_cvm_hashgcref_u64(uint64_t u)
{
  uint32_t lo = (uint32_t)u;
  uint32_t hi = (uint32_t)(u >> 32);
  /* Exact hashrot(lo ^ hi, hi) with HASH_ROT1=14, ROT2=5, ROT3=13 (lj_tab.h). */
  lo ^= hi;
  hi = lj_rol(hi, 14); lo -= hi;
  hi = lj_rol(hi, 5);  hi ^= lo;
  hi -= lj_rol(lo, 13);
  return hi;
}

static LJ_AINLINE int sj_cvm_tsets_needs_watch(const global_State *g, const GCtab *t)
{
  return LJ_UNLIKELY(t == g->sj_prop_env || t == g->sj_g_std_env ||
		     (t->sj_fb_voted & SJ_TAB_IS_MT2) != 0);
}

static LJ_AINLINE void sj_cvm_tsets_watch(global_State *g, GCtab *t, GCstr *s)
{
  if (LJ_UNLIKELY(t == g->sj_prop_env)) {
    if (s == g->sj_prop_s_rg || s == g->sj_prop_s_rs || s == g->sj_prop_s_gm)
      g->sj_prop_builtins_ok = 0;
  }
  if (LJ_UNLIKELY(t == g->sj_g_std_env)) {
    if ((s->hashalg & SJ_STR_STD_GKEY))
      g->sj_g_std_epoch = 1;
  }
  if (LJ_UNLIKELY((t->sj_fb_voted & SJ_TAB_IS_MT2) != 0))
    g->sj_mt2_index_epoch = 1;
}

/* -- Outlined cold table allocation, barrier & metamethod continuations -- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tnew_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t rd = SJ_RD(ins);
  GCtab *t;
  sj_cvm_save_state(L, base, pc);
  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold))
    lj_gc_step_fixtop(L);
  if (rd == 0) {
    t = lj_tab_new_fb(L, pc);
  } else {
    uint32_t asize = rd & 0x7ffu;
    uint32_t hbits = rd >> 11;
    if (asize == 0 && hbits <= 4 && !g->sj_no_shape && g->sj_tnew_presize) {
      t = lj_tab_new_fb(L, pc);
    } else {
      if (asize == 0x7ffu) asize = 0x801u;
      t = lj_tab_new_ctor(L, (int32_t)asize, hbits);
    }
  }
  base = L->base;
  settabV(L, &base[SJ_RA(ins)], t);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tdup_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  GCtab *kt, *t;
  sj_cvm_save_state(L, base, pc);
  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold))
    lj_gc_step_fixtop(L);
  kt = (GCtab *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  t = lj_tab_dup(L, kt);
  base = L->base;
  settabV(L, &base[SJ_RA(ins)], t);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* Dispatch __index metamethod prepared by lj_meta_tgetv (L->top = mm_base). */
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_call_mm_index(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *mm_base = L->top;
  ptrdiff_t delta = (char *)mm_base - (char *)base;
  UNUSED(kbase); UNUSED(ins);
  /* Continuation slot layout (LJ_FR2=1):
  **   [mm_base-4] = cont fn ptr (lj_cont_ra) — already written by lj_meta_tgetv!
  **   [mm_base-3] = saved PC
  **   [mm_base-2] = metamethod GCfunc — written by lj_meta_tgetv
  **   [mm_base-1] = delta | FRAME_CONT */
  setframe_pc(mm_base - 3, pc);
  setframe_ftsz(mm_base - 1, delta | FRAME_CONT);
  {
    GCfunc *fn = funcV(mm_base - 2);
    const BCIns *fpc = isluafunc(fn) ? proto_bc(funcproto(fn)) : mref(fn->c.pc, const BCIns);
    const TValue *new_kbase = isluafunc(fn) ? mref(funcproto(fn)->k, const TValue) : NULL;
    SJ_DISPATCH_FUNC(L, new_kbase, dispatch, fpc, mm_base, 2 + 1);
  }
}

/* Dispatch __newindex metamethod prepared by lj_meta_tsetv (L->top = mm_base). */
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_call_mm_newindex(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t val_ra)
{
  TValue *mm_base = L->top;
  ptrdiff_t delta = (char *)mm_base - (char *)base;
  UNUSED(kbase);
  setframe_pc(mm_base - 3, pc);
  copyTV(L, mm_base + 2, &base[val_ra]);  /* 3rd arg: v in func(t, k, v). */
  setframe_ftsz(mm_base - 1, delta | FRAME_CONT);
  {
    GCfunc *fn = funcV(mm_base - 2);
    const BCIns *fpc = isluafunc(fn) ? proto_bc(funcproto(fn)) : mref(fn->c.pc, const BCIns);
    const TValue *new_kbase = isluafunc(fn) ? mref(funcproto(fn)->k, const TValue) : NULL;
    SJ_DISPATCH_FUNC(L, new_kbase, dispatch, fpc, mm_base, 3 + 1);
  }
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tget_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  BCOp op = SJ_OP(ins);
  TValue ktv;
  cTValue *o, *k, *res;

  if (op == BC_GGET) {
    GCtab *env = tabref(frame_func(base - 1)->l.env);
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
    settabV(L, &g->tmptv, env);
    o = &g->tmptv;
    setstrV(L, &ktv, s);
    k = &ktv;
  } else if (op == BC_TGETS) {
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
    o = &base[SJ_RB(ins)];
    setstrV(L, &ktv, s);
    k = &ktv;
  } else if (op == BC_TGETB) {
    o = &base[SJ_RB(ins)];
    setnumV(&ktv, (lua_Number)SJ_RC(ins));
    k = &ktv;
  } else {
    o = &base[SJ_RB(ins)];
    k = &base[SJ_RC(ins)];
  }

  sj_cvm_save_state(L, base, pc);
  res = lj_meta_tget(L, o, k);
  base = L->base;
  if (res == NULL) {
    SJ_MUSTTAIL return sj_cvm_call_mm_index(L, kbase, dispatch, pc, base, ins);
  }
  copyTV(L, &base[SJ_RA(ins)], res);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tgetr_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  int32_t key = (int32_t)numV(&base[SJ_RC(ins)]);
  cTValue *v = lj_tab_getinth(t, key);
  if (v != NULL)
    copyTV(L, &base[SJ_RA(ins)], v);
  else
    setnilV(&base[SJ_RA(ins)]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tset_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  BCOp op = SJ_OP(ins);
  TValue ktv;
  cTValue *o, *k;
  TValue *slot;

  if (op == BC_GSET) {
    GCtab *env = tabref(frame_func(base - 1)->l.env);
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
    settabV(L, &g->tmptv, env);
    o = &g->tmptv;
    setstrV(L, &ktv, s);
    k = &ktv;
  } else if (op == BC_TSETS) {
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
    o = &base[SJ_RB(ins)];
    setstrV(L, &ktv, s);
    k = &ktv;
  } else if (op == BC_TSETB) {
    o = &base[SJ_RB(ins)];
    setnumV(&ktv, (lua_Number)SJ_RC(ins));
    k = &ktv;
  } else {
    o = &base[SJ_RB(ins)];
    k = &base[SJ_RC(ins)];
  }

  sj_cvm_save_state(L, base, pc);
  slot = lj_meta_tsetv(L, o, k, &base[SJ_RA(ins)]);
  base = L->base;
  if (slot == NULL) {
    SJ_MUSTTAIL return sj_cvm_call_mm_newindex(L, kbase, dispatch, pc, base, SJ_RA(ins));
  }
  /* NOBARRIER: lj_meta_tsetv handled the checked table write barrier. */
  copyTV(L, slot, &base[SJ_RA(ins)]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tsets_newkey_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  BCOp op = SJ_OP(ins);
  GCtab *t = (op == BC_GSET) ? tabref(frame_func(base - 1)->l.env)
			     : tabV(&base[SJ_RB(ins)]);
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)(op == BC_GSET ? SJ_RD(ins) : SJ_RC(ins))])->gcr, void);
  TValue ktv, *slot, val;
  setstrV(L, &ktv, s);
  sj_cvm_save_state(L, base, pc);
  slot = lj_tab_newkey(L, t, &ktv);
  base = L->base;
  val = base[SJ_RA(ins)];
  slot->u64 = val.u64;
  if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val))))
    lj_gc_barrierback(g, t);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tsetr_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  int32_t key = (int32_t)numV(&base[SJ_RC(ins)]);
  TValue *slot, val;
  if (LJ_UNLIKELY(isblack(obj2gco(t)))) {
    TValue v0 = base[SJ_RA(ins)];
    if (tvisgcv(&v0) && iswhite(gcV(&v0)))
      lj_gc_barrierback(g, t);
  }
  sj_cvm_save_state(L, base, pc);
  slot = lj_tab_setinth(L, t, key);
  base = L->base;
  val = base[SJ_RA(ins)];
  slot->u64 = val.u64;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_barriertab_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  BCOp op = SJ_OP(ins);
  GCtab *t = (op == BC_GSET) ? tabref(frame_func(base - 1)->l.env)
			     : tabV(&base[SJ_RB(ins)]);
  lj_gc_barrierback(g, t);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tsetm_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t start_idx = kbase[SJ_RD(ins)].u32.lo;
  uint32_t ra = SJ_RA(ins);
  GCtab *t = tabV(&base[ra - 1]);
  uint32_t nres = sj_cvm_multres(L) - 1u;

  if (isblack(obj2gco(t)))
    lj_gc_barrierback(g, t);
  if (nres > 0) {
    uint32_t need = start_idx + nres;
    if (need > t->asize) {
      sj_cvm_save_state(L, base, pc);
      L->top = curr_topL(L);
      if (base + ra + nres > L->top) L->top = base + ra + nres;
      lj_tab_reasize(L, t, (int32_t)(need - 1u));
      base = L->base;
      t = tabV(&base[ra - 1]);
      if (isblack(obj2gco(t)))
	lj_gc_barrierback(g, t);
    }
    {
      TValue *dst = tvref(t->array) + start_idx;
      TValue *src = &base[ra];
      uint32_t i;
      for (i = 0; i < nres; i++)
	dst[i].u64 = src[i].u64;
    }
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* -- Per-PC monomorphic inline-cache hints (zero BCIns mutation) --------- */
/*
** Deegen-style per-PC inline caching WITHOUT rewriting GCproto bytecode
** (string.dump, \x1bLuaQ dumping, lj_record.c and debug.sethook all observe
** canonical BCIns). Each GGET/GSET/TGETS/TSETS site owns one direct-mapped
** 16-bit hint, indexed by its PC:
**
**   bit 15 (SJ_CVM_IC_MT) clear: own-table hit. Low 15 bits = Node index in
**                                t's hash part (t->hmask != 0), or the slot
**                                index of a shaped table (SJShape slot).
**   bit 15 (SJ_CVM_IC_MT) set:   key absent from t (sj_str_bloom proves it)
**                                and found in the SJ_TAB_SELFIDX_BIT metatable
**                                (`__index == mt` OOP class): low 15 bits =
**                                Node index in mt's hash part. Also used for
**                                GCudata receivers (always via metatable).
**
** A hint is ONLY a guess of *where to look*; it never carries table, shape,
** key or lua_State identity. Every hit is re-validated against the LIVE
** objects exactly like a normal hash probe:
**   - index bounds-checked against the live t->hmask / mt->hmask / nkeys,
**   - Node key compared against the live (GCstr *)kbase constant of THIS
**     proto (n->key.u64 == key_tv) / shape key == s,
**   - value must be non-nil (nil -> __index / __newindex semantics apply),
**   - MT hits additionally re-check t->metatable, mt->nomm SELFIDX bit and
**     the live t->sj_str_bloom (proves t does not shadow the key).
** Hence PC aliasing (direct-mapped conflicts), GC address reuse, multiple
** lua_State / global_State instances, metatable / __index mutation, shape
** transitions, rehash/resize and even concurrent OS threads sharing this
** table (racy relaxed 16-bit stores) can only cause an IC *miss*, never a
** false hit. Misses fall through to the unchanged full probe, which then
** refreshes the hint.
*/
/* 16-bit per-PC IC hint encoding:
**   0x0000..0x3fff : SJ_CVM_IC_SHAPE — shaped table slot 0..55 (slots 0..7 hit
**                    inline_keys[] directly; default .bss 0 tests slot 0!).
**   0x4000..0x7fff : SJ_CVM_IC_HASH  — own hash Node index 0..16383.
**   0x8000..0xbfff : SJ_CVM_IC_MT    — SELFIDX metatable Node index 0..16383.
** Only 3 tags (never >= 4), so Clang never lowers IC dispatch to an indirect
** rodata jump table! */
#define SJ_CVM_IC_BITS		13
#define SJ_CVM_IC_SIZE		(1u << SJ_CVM_IC_BITS)
#define SJ_CVM_IC_SHAPE		0x0000u
#define SJ_CVM_IC_HASH		0x4000u
#define SJ_CVM_IC_MT		0x8000u
#define SJ_CVM_IC_TAGMASK	0xc000u
#define SJ_CVM_IC_IDXMASK	0x3fffu

static uint16_t sj_cvm_ic_hint[SJ_CVM_IC_SIZE] __attribute__((aligned(64)));

static LJ_AINLINE uint16_t *sj_cvm_ic_slot(const BCIns *pc)
{
  return &sj_cvm_ic_hint[((uintptr_t)pc >> 2) & (SJ_CVM_IC_SIZE - 1u)];
}

static LJ_AINLINE uint32_t sj_cvm_ic_get(const uint16_t *icp)
{
  return __atomic_load_n(icp, __ATOMIC_RELAXED);
}

static LJ_AINLINE void sj_cvm_ic_put(uint16_t *icp, uint32_t hint)
{
  if (icp != NULL && hint <= 0xffffu &&
      __atomic_load_n(icp, __ATOMIC_RELAXED) != (uint16_t)hint)
    __atomic_store_n(icp, (uint16_t)hint, __ATOMIC_RELAXED);
}

static LJ_AINLINE void sj_cvm_ic_put_shape(uint16_t *icp, uint32_t slot)
{
  sj_cvm_ic_put(icp, slot);
}

static LJ_AINLINE void sj_cvm_ic_put_node(uint16_t *icp, const GCtab *t,
					  const Node *n, uint32_t tag)
{
  uint32_t idx = (uint32_t)(n - noderef(t->node));
  if (idx <= SJ_CVM_IC_IDXMASK)
    sj_cvm_ic_put(icp, idx | tag);
}

/* Fast O(1) proof that `t` has no own entry for `s` (for SJ_CVM_IC_MT hits).
** First checks `sj_str_bloom`; if the 32-bit bloom bit collides (e.g. tables
** with >= 32 string keys), does a single-probe check on `t`'s main hash bucket
** or shape `slot_hash` head. Returns 1 only when `s` is provably absent. */
static LJ_AINLINE int sj_cvm_tab_proves_absent(
  const GCtab *t, const GCstr *s, uint64_t key_tv)
{
  if (LJ_LIKELY((t->sj_str_bloom & (1u << (s->sid & 31u))) == 0))
    return 1;
  if (t->hmask != 0) {
    const Node *tn = &noderef(t->node)[s->sid & t->hmask];
    do {
      if (tn->key.u64 == key_tv)
	return tvisnil(&tn->val);
      tn = nextnode(tn);
    } while (tn != NULL);
    return 1;
  }
  if (sj_tab_is_shaped(t)) {
    const SJShape *sh = (const SJShape *)mref(t->node, void);
    return (sh->slot_hash == NULL ||
	    sh->slot_hash[s->sid & sh->hash_mask] == 0);
  }
  return 1;
}

/* Validated per-PC IC probe for a string key. Returns 1 and fills *out only
** when the live table proves the cached location holds a non-nil value for
** exactly this key; 0 means "miss, run the full probe". */
static LJ_AINLINE int sj_cvm_ic_tgets_hit(
  GCtab *t, GCstr *s, uint64_t key_tv, uint32_t hint, TValue *out)
{
  if (hint < SJ_CVM_IC_HASH) {
    if (LJ_LIKELY(sj_tab_is_shaped(t))) {
      const SJShape *sh = (const SJShape *)mref(t->node, void);
      GCstr *k = LJ_LIKELY(hint < 8u)
		 ? sh->inline_keys[hint]
		 : (hint < sh->nkeys ? sh->keys[hint] : NULL);
      if (LJ_LIKELY(k == s)) {
	TValue v = tvref(t->array)[hint];
	if (LJ_LIKELY(!tvisnil(&v))) {
	  *out = v;
	  return 1;
	}
      }
    }
  } else if ((hint & SJ_CVM_IC_MT) == 0) {
    uint32_t idx = hint & SJ_CVM_IC_IDXMASK;
    if (LJ_LIKELY(idx <= t->hmask)) {
      const Node *n = &noderef(t->node)[idx];
      if (LJ_LIKELY(n->key.u64 == key_tv) && LJ_LIKELY(!tvisnil(&n->val))) {
	*out = n->val;
	return 1;
      }
    }
  } else {
    GCtab *mt = tabref(t->metatable);
    if (mt != NULL &&
	(mt->nomm & (SJ_TAB_SELFIDX_BIT | (1u << MM_index))) == SJ_TAB_SELFIDX_BIT &&
	sj_cvm_tab_proves_absent(t, s, key_tv)) {
      uint32_t idx = hint & SJ_CVM_IC_IDXMASK;
      if (LJ_LIKELY(idx <= mt->hmask)) {
	const Node *n = &noderef(mt->node)[idx];
	if (LJ_LIKELY(n->key.u64 == key_tv) && LJ_LIKELY(!tvisnil(&n->val))) {
	  *out = n->val;
	  return 1;
	}
      }
    }
  }
  return 0;
}

static LJ_AINLINE int sj_cvm_ic_hash_hit(
  GCtab *t, uint64_t key_tv, uint32_t hint, TValue *out)
{
  if (LJ_LIKELY((hint & SJ_CVM_IC_TAGMASK) == SJ_CVM_IC_HASH)) {
    uint32_t idx = hint & SJ_CVM_IC_IDXMASK;
    if (LJ_LIKELY(idx <= t->hmask)) {
      const Node *n = &noderef(t->node)[idx];
      if (LJ_LIKELY(n->key.u64 == key_tv) && LJ_LIKELY(!tvisnil(&n->val))) {
	*out = n->val;
	return 1;
      }
    }
  }
  return 0;
}

static LJ_AINLINE int sj_cvm_ic_udata_hit(
  GCudata *ud, uint64_t key_tv, uint32_t hint, TValue *out)
{
  if ((hint & SJ_CVM_IC_TAGMASK) == SJ_CVM_IC_MT) {
    GCtab *mt = tabref(ud->metatable);
    if (mt != NULL &&
	(mt->nomm & (SJ_TAB_SELFIDX_BIT | (1u << MM_index))) == SJ_TAB_SELFIDX_BIT) {
      uint32_t idx = hint & SJ_CVM_IC_IDXMASK;
      if (LJ_LIKELY(idx <= mt->hmask)) {
	const Node *n = &noderef(mt->node)[idx];
	if (LJ_LIKELY(n->key.u64 == key_tv) && LJ_LIKELY(!tvisnil(&n->val))) {
	  *out = n->val;
	  return 1;
	}
      }
    }
  }
  return 0;
}

/* Validated per-PC IC slot for a string-key store into an EXISTING non-nil
** own key (hash Node value or shaped slot). NULL means "miss". */
static LJ_AINLINE TValue *sj_cvm_ic_tsets_slot(
  GCtab *t, GCstr *s, uint64_t key_tv, uint32_t hint)
{
  if (hint < SJ_CVM_IC_HASH) {
    if (LJ_LIKELY(sj_tab_is_shaped(t))) {
      const SJShape *sh = (const SJShape *)mref(t->node, void);
      GCstr *k = LJ_LIKELY(hint < 8u)
		 ? sh->inline_keys[hint]
		 : (hint < sh->nkeys ? sh->keys[hint] : NULL);
      if (LJ_LIKELY(k == s)) {
	TValue *slot = &tvref(t->array)[hint];
	if (LJ_LIKELY(!tvisnil(slot)))
	  return slot;
      }
    }
  } else if (LJ_LIKELY((hint & SJ_CVM_IC_MT) == 0)) {
    uint32_t idx = hint & SJ_CVM_IC_IDXMASK;
    if (LJ_LIKELY(idx <= t->hmask)) {
      Node *n = &noderef(t->node)[idx];
      if (LJ_LIKELY(n->key.u64 == key_tv) && LJ_LIKELY(!tvisnil(&n->val)))
	return &n->val;
    }
  }
  return NULL;
}

/* -- Shared hot string-key lookup & write helpers (GGET/TGETS/TGETV & GSET/TSETS/TSETV) -- */

/* Full probe (old fast path). `icp` (may be NULL) receives a refreshed
** per-PC hint on every hit. */
static LJ_AINLINE int sj_cvm_probe_tgets_tab(
  global_State *g, GCtab *t, GCstr *s, uint16_t *icp, TValue *out)
{
  uint64_t key_tv = (uint64_t)(uintptr_t)s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hmask = t->hmask;
  uint32_t bloom_bit = 1u << (s->sid & 31u);

  if (hmask != 0) {
    if ((t->sj_str_bloom & bloom_bit) != 0) {
      Node *n = &noderef(t->node)[s->sid & hmask];
      do {
	if (n->key.u64 == key_tv) {
	  if (!tvisnil(&n->val)) {
	    sj_cvm_ic_put_node(icp, t, n, SJ_CVM_IC_HASH);
	    *out = n->val;
	    return 1;
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    }
  } else if (sj_tab_is_shaped(t)) {
    /* Shaped table (SJShape * in t->node, values in t->array).
    ** t->sj_str_bloom mirrors sh->str_bloom (superset of the shape keys,
    ** see lj_tab_getstr), so a clear bit proves the key is absent and
    ** skips the open-addressing probe (OOP method lookups on instances). */
    SJShape *sh = (SJShape *)mref(t->node, void);
    const uint8_t *shash = sh->slot_hash;
    if (shash != NULL && (t->sj_str_bloom & bloom_bit) != 0) {
      uint32_t mask = sh->hash_mask;
      uint32_t h = s->sid & mask;
      GCstr *const *keys = sh->keys;
      for (;;) {
	uint32_t slot = shash[h];
	if (slot == 0)
	  break;
	if (keys[slot - 1] == s) {
	  TValue v = tvref(t->array)[slot - 1];
	  if (!tvisnil(&v)) {
	    sj_cvm_ic_put_shape(icp, slot - 1);
	    *out = v;
	    return 1;
	  }
	  break;
	}
	h = (h + 1u) & mask;
      }
    }
  }

  /* Key missing or nil: check metatable __index. */
  {
    GCtab *mt = tabref(t->metatable);
    if (mt == NULL) {
      setnilV(out);
      return 1;
    }
    if ((mt->nomm & (1u << MM_index)) != 0) {
      if (!(t->sj_fb_voted & SJ_TAB_NOMETA_INDEX) && !g->sj_mt2_index_epoch) {
	mt->sj_fb_voted |= SJ_TAB_IS_MT2;
	t->sj_fb_voted |= SJ_TAB_NOMETA_INDEX;
      }
      setnilV(out);
      return 1;
    }
    if ((mt->nomm & SJ_TAB_SELFIDX_BIT) != 0 && mt->hmask != 0) {
      Node *n = &noderef(mt->node)[s->sid & mt->hmask];
      do {
	if (n->key.u64 == key_tv) {
	  if (!tvisnil(&n->val)) {
	    sj_cvm_ic_put_node(icp, mt, n, SJ_CVM_IC_MT);
	    *out = n->val;
	    return 1;
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
      /* Absent or nil in SELFIDX mt: fast-nil if mt itself has no __index! */
      {
	GCtab *mt2 = tabref(mt->metatable);
	if (mt2 == NULL || (mt2->nomm & (1u << MM_index)) != 0) {
	  setnilV(out);
	  return 1;
	}
      }
    }
  }
  return 0;  /* Must call lj_meta_tgetv slow path. */
}

/* Returns: 1 = done, 2 = done but needs barrierback(t), 0 = slow path, -1 = newkey slow path. */
static LJ_AINLINE int sj_cvm_try_tsets_tab(
  global_State *g, GCtab *t, GCstr *s, TValue newval, uint16_t *icp)
{
  uint64_t key_tv = (uint64_t)(uintptr_t)s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hmask = t->hmask;
  TValue *val_slot = NULL;

  sj_cvm_tsets_watch(g, t, s);

  if (hmask != 0) {
    Node *n = &noderef(t->node)[s->sid & hmask];
    t->nomm = 0;
    do {
      if (n->key.u64 == key_tv) {
	val_slot = &n->val;
	break;
      }
      n = nextnode(n);
    } while (n != NULL);
  } else if (sj_tab_is_shaped(t)) {
    SJShape *sh = (SJShape *)mref(t->node, void);
    const uint8_t *shash = sh->slot_hash;
    if (shash != NULL) {
      uint32_t mask = sh->hash_mask;
      uint32_t h = s->sid & mask;
      GCstr *const *keys = sh->keys;
      for (;;) {
	uint32_t slot = shash[h];
	if (slot == 0)
	  break;
	if (keys[slot - 1] == s) {
	  t->nomm = 0;
	  val_slot = &tvref(t->array)[slot - 1];
	  break;
	}
	h = (h + 1u) & mask;
      }
    }
  }

  if (val_slot != NULL) {
    if (LJ_LIKELY(!tvisnil(val_slot))) {
      if (icp != NULL) {
	if (hmask != 0)
	  sj_cvm_ic_put_node(icp, t, (const Node *)val_slot, SJ_CVM_IC_HASH);
	else
	  sj_cvm_ic_put_shape(icp, (uint32_t)(val_slot - tvref(t->array)));
      }
      val_slot->u64 = newval.u64;
      if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&newval) && iswhite(gcV(&newval))))
	return 2;
      return 1;
    }
    /* Tombstone (prev val == nil): check __newindex first! */
    {
      GCtab *mt = tabref(t->metatable);
      if (mt != NULL && !(mt->nomm & (1u << MM_newindex)))
	return 0;
    }
    val_slot->u64 = newval.u64;
    if (LJ_UNLIKELY(isblack(obj2gco(t)) && !tvisnil(&newval))) {
      if (iswhite(obj2gco(s)) || (tvisgcv(&newval) && iswhite(gcV(&newval))))
	return 2;
    }
    return 1;
  }

  /* Key not present: check __newindex before lj_tab_newkey. */
  t->nomm = 0;
  {
    GCtab *mt = tabref(t->metatable);
    if (mt != NULL && !(mt->nomm & (1u << MM_newindex)))
      return 0;
  }
  return -1;
}

/* -- Outlined IC-miss continuations (keep hot handlers 0-frame & compact) - */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_gget_miss(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  TValue out;
  if (LJ_LIKELY(sj_cvm_probe_tgets_tab(
	sj_disp2g(dispatch), env, s, sj_cvm_ic_slot(pc), &out))) {
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
    base[SJ_RA(ins)] = out;
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_gset_miss(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  int st = sj_cvm_try_tsets_tab(
    sj_disp2g(dispatch), env, s, base[SJ_RA(ins)], sj_cvm_ic_slot(pc));
  if (LJ_LIKELY(st == 1)) {
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  if (st == 2) {
    SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
  }
  if (st < 0) {
    SJ_MUSTTAIL return sj_cvm_tsets_newkey_slow(L, kbase, dispatch, pc, base, ins);
  }
  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tgets_miss(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
  uint16_t *icp = sj_cvm_ic_slot(pc);
  if (LJ_LIKELY(tvistab(tb))) {
    TValue out;
    if (LJ_LIKELY(sj_cvm_probe_tgets_tab(
	  sj_disp2g(dispatch), tabV(tb), s, icp, &out))) {
      SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
      base[SJ_RA(ins)] = out;
      SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
    }
  } else if (tvisudata(tb)) {
    /* DST hot path: inst.Transform / inst.AnimState / inst.Physics on GCudata! */
    GCtab *mt = tabref(udataV(tb)->metatable);
    if (mt != NULL && (mt->nomm & SJ_TAB_SELFIDX_BIT) != 0 &&
	!sj_tab_is_shaped(mt) && mt->hmask != 0) {
      uint64_t key_tv = (uint64_t)(uintptr_t)s | ((uint64_t)LJ_TSTR << 47);
      Node *n = &noderef(mt->node)[s->sid & mt->hmask];
      do {
	if (n->key.u64 == key_tv) {
	  if (LJ_LIKELY(!tvisnil(&n->val))) {
	    TValue out = n->val;
	    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	    sj_cvm_ic_put_node(icp, mt, n, SJ_CVM_IC_MT);
	    base[SJ_RA(ins)] = out;
	    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    }
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tsets_miss(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
    int st = sj_cvm_try_tsets_tab(
      sj_disp2g(dispatch), tabV(tb), s, base[SJ_RA(ins)], sj_cvm_ic_slot(pc));
    if (LJ_LIKELY(st == 1)) {
      SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
    }
    if (st == 2) {
      SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
    }
    if (st < 0) {
      SJ_MUSTTAIL return sj_cvm_tsets_newkey_slow(L, kbase, dispatch, pc, base, ins);
    }
  }
  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tgetv_nonnum(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  cTValue *kv = &base[SJ_RC(ins)];
  if (tvisstr(kv)) {
    TValue out;
    if (LJ_LIKELY(sj_cvm_probe_tgets_tab(sj_disp2g(dispatch), t, strV(kv), NULL, &out))) {
      uint32_t ra = SJ_RA(ins);
      SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
      base[ra] = out;
      SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
    }
  } else {
    uint32_t it = itype(kv);
    if (it >= LJ_TUDATA && it < LJ_TSTR) {
      if (t->hmask != 0) {
	Node *n = &noderef(t->node)[sj_cvm_hashgcref_u64(kv->u64) & t->hmask];
	do {
	  if (n->key.u64 == kv->u64) {
	    if (LJ_LIKELY(!tvisnil(&n->val))) {
	      TValue v = n->val;
	      uint32_t ra = SJ_RA(ins);
	      SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	      base[ra] = v;
	      SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	    }
	    break;
	  }
	  n = nextnode(n);
	} while (n != NULL);
      }
      {
	GCtab *mt = tabref(t->metatable);
	if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	  uint32_t ra = SJ_RA(ins);
	  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	  setnilV(&base[ra]);
	  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	}
      }
    }
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_tsetv_nonnum(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  cTValue *kv = &base[SJ_RC(ins)];
  if (tvisstr(kv)) {
    int st = sj_cvm_try_tsets_tab(
      sj_disp2g(dispatch), t, strV(kv), base[SJ_RA(ins)], NULL);
    if (LJ_LIKELY(st == 1)) {
      SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
    }
    if (st == 2) {
      SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
    }
  } else {
    uint32_t it = itype(kv);
    if (it >= LJ_TUDATA && it < LJ_TSTR && t->hmask != 0) {
      Node *n = &noderef(t->node)[sj_cvm_hashgcref_u64(kv->u64) & t->hmask];
      do {
	if (n->key.u64 == kv->u64) {
	  if (LJ_LIKELY(!tvisnil(&n->val))) {
	    TValue val = base[SJ_RA(ins)];
	    n->val.u64 = val.u64;
	    if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	      SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	    }
	    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    }
  }
  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
}

/* -- Hot Bytecode Handlers: Table Ops ------------------------------------ */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins);

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TNEW(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_tnew_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TDUP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_tdup_slow(L, kbase, dispatch, pc, base, ins);
}

/* DISPMODE_INS (0x04) in g->dispatchmode is set iff dynamic instruction
** dispatch is overridden by lj_vm_record, lj_vm_inshook or lj_vm_profhook
** (lj_dispatch.c:125-136). When clear, TGETS/MOV chains can fuse directly. */
#define SJ_CVM_CAN_CHAIN_INS(dispatch) \
  (((sj_disp2g(dispatch)->dispatchmode) & 0x04u) == 0)

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_GGET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  uint64_t raw_s = kbase[~(intptr_t)SJ_RD(ins)].u64;
  uint64_t key_tv = raw_s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hint = sj_cvm_ic_get(sj_cvm_ic_slot(pc));
  TValue out;
  if (LJ_LIKELY(sj_cvm_ic_hash_hit(env, key_tv, hint, &out))) {
    uint32_t ra = SJ_RA(ins);
    uint32_t next_ins = *pc++;
    BCOp next_op = SJ_OP(next_ins);
    sj_cvm_fn next_fn = (sj_cvm_fn)(uintptr_t)dispatch[next_op];
    base[ra] = out;
    if (next_op == BC_TGETS && LJ_LIKELY(SJ_CVM_CAN_CHAIN_INS(dispatch))) {
      SJ_MUSTTAIL return sj_bc_TGETS(L, kbase, dispatch, pc, base, next_ins);
    }
    SJ_MUSTTAIL return next_fn(L, kbase, dispatch, pc, base, next_ins);
  }
  SJ_MUSTTAIL return sj_cvm_gget_miss(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_GSET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  global_State *g = sj_disp2g(dispatch);
  if (LJ_LIKELY(!sj_cvm_tsets_needs_watch(g, env))) {
    uint64_t raw_s = kbase[~(intptr_t)SJ_RD(ins)].u64;
    GCstr *s = (GCstr *)(uintptr_t)raw_s;
    uint64_t key_tv = raw_s | ((uint64_t)LJ_TSTR << 47);
    uint32_t hint = sj_cvm_ic_get(sj_cvm_ic_slot(pc));
    TValue *slot = sj_cvm_ic_tsets_slot(env, s, key_tv, hint);
    if (LJ_LIKELY(slot != NULL)) {
      TValue val = base[SJ_RA(ins)];
      uint32_t next_ins = *pc++;
      env->nomm = 0;
      slot->u64 = val.u64;
      if (LJ_UNLIKELY(isblack(obj2gco(env)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	pc--;
	SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
      }
      SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins);
    }
  }
  SJ_MUSTTAIL return sj_cvm_gset_miss(L, kbase, dispatch, pc, base, ins);
}

/* Non-recursive 2-stage musttail chaining for BC_TGETS:
** Splitting `sj_bc_TGETS` -> `sj_cvm_tgets_chain` avoids self-tail-recursion,
** preventing Clang TRE + LICM from turning `sj_bc_TGETS` into a loop with 3
** hoisted constants and a `push %rbp` stack spill on standalone TGETS calls! */
static SJ_NOINLINE SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cvm_tgets_chain(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  uint64_t raw_s = kbase[~(intptr_t)SJ_RC(ins)].u64;
  GCstr *s = (GCstr *)(uintptr_t)raw_s;
  uint64_t key_tv = raw_s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hint = sj_cvm_ic_get(sj_cvm_ic_slot(pc));
  TValue out;

  if (LJ_LIKELY(tvistab(tb))) {
    if (LJ_UNLIKELY(!sj_cvm_ic_tgets_hit(tabV(tb), s, key_tv, hint, &out))) {
      SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
    }
  } else if (tvisudata(tb)) {
    if (LJ_UNLIKELY(!sj_cvm_ic_udata_hit(udataV(tb), key_tv, hint, &out))) {
      SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
    }
  } else {
    SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
  }

  {
    uint32_t ra = SJ_RA(ins);
    uint32_t next_ins = *pc++;
    BCOp next_op = SJ_OP(next_ins);
    sj_cvm_fn next_fn = (sj_cvm_fn)(uintptr_t)dispatch[next_op];
    base[ra] = out;

    if (next_op == BC_MOV && SJ_OP(*pc) == BC_TGETS &&
	LJ_LIKELY(SJ_CVM_CAN_CHAIN_INS(dispatch))) {
      uint32_t mov_rd = SJ_RD(next_ins);
      uint32_t mov_ra = SJ_RA(next_ins);
      uint32_t tgets_ins = *pc++;
      sj_cvm_fn tgets_fn = (sj_cvm_fn)(uintptr_t)dispatch[BC_TGETS];
      base[mov_ra] = (mov_rd == ra) ? out : base[mov_rd];
      SJ_MUSTTAIL return tgets_fn(L, kbase, dispatch, pc, base, tgets_ins);
    }
    SJ_MUSTTAIL return next_fn(L, kbase, dispatch, pc, base, next_ins);
  }
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  uint64_t raw_s = kbase[~(intptr_t)SJ_RC(ins)].u64;
  GCstr *s = (GCstr *)(uintptr_t)raw_s;
  uint64_t key_tv = raw_s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hint = sj_cvm_ic_get(sj_cvm_ic_slot(pc));
  TValue out;

  if (LJ_LIKELY(tvistab(tb))) {
    if (LJ_UNLIKELY(!sj_cvm_ic_tgets_hit(tabV(tb), s, key_tv, hint, &out))) {
      SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
    }
  } else if (tvisudata(tb)) {
    if (LJ_UNLIKELY(!sj_cvm_ic_udata_hit(udataV(tb), key_tv, hint, &out))) {
      SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
    }
  } else {
    SJ_MUSTTAIL return sj_cvm_tgets_miss(L, kbase, dispatch, pc, base, ins);
  }

  {
    uint32_t ra = SJ_RA(ins);
    uint32_t next_ins = *pc++;
    BCOp next_op = SJ_OP(next_ins);
    sj_cvm_fn next_fn = (sj_cvm_fn)(uintptr_t)dispatch[next_op];
    base[ra] = out;

    /* Non-hooked direct jump chaining for TGETS -> TGETS and TGETS -> MOV + TGETS
    ** (LuaJIT lowered BC_SELF for `inst.components.health:DoDelta(...)`). */
    if (next_op == BC_TGETS && LJ_LIKELY(SJ_CVM_CAN_CHAIN_INS(dispatch))) {
      SJ_MUSTTAIL return sj_cvm_tgets_chain(L, kbase, dispatch, pc, base, next_ins);
    }
    if (next_op == BC_MOV && SJ_OP(*pc) == BC_TGETS &&
	LJ_LIKELY(SJ_CVM_CAN_CHAIN_INS(dispatch))) {
      uint32_t mov_rd = SJ_RD(next_ins);
      uint32_t mov_ra = SJ_RA(next_ins);
      uint32_t tgets_ins = *pc++;
      base[mov_ra] = (mov_rd == ra) ? out : base[mov_rd];
      SJ_MUSTTAIL return sj_cvm_tgets_chain(L, kbase, dispatch, pc, base, tgets_ins);
    }
    SJ_MUSTTAIL return next_fn(L, kbase, dispatch, pc, base, next_ins);
  }
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCtab *t = tabV(tb);
    global_State *g = sj_disp2g(dispatch);
    if (LJ_LIKELY(!sj_cvm_tsets_needs_watch(g, t))) {
      uint64_t raw_s = kbase[~(intptr_t)SJ_RC(ins)].u64;
      GCstr *s = (GCstr *)(uintptr_t)raw_s;
      uint64_t key_tv = raw_s | ((uint64_t)LJ_TSTR << 47);
      uint32_t hint = sj_cvm_ic_get(sj_cvm_ic_slot(pc));
      TValue *slot = sj_cvm_ic_tsets_slot(t, s, key_tv, hint);
      if (LJ_LIKELY(slot != NULL)) {
	TValue val = base[SJ_RA(ins)];
	uint32_t next_ins = *pc++;
	t->nomm = 0;
	slot->u64 = val.u64;
	if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	  pc--;
	  SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	}
	SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins);
      }
    }
  }
  SJ_MUSTTAIL return sj_cvm_tsets_miss(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  cTValue *kv = &base[SJ_RC(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCtab *t = tabV(tb);
    if (LJ_LIKELY(tvisnum(kv))) {
      double d = numV(kv);
      int32_t k = lj_num2int(d);
      /* Key 0 lives in hash part (StarveJIT Lua 5.1 parity!). */
      if (k > 0 && (double)k == d && (uint32_t)k < t->asize) {
	TValue v = tvref(t->array)[k];
	if (LJ_LIKELY(!tvisnil(&v))) {
	  uint32_t ra = SJ_RA(ins);
	  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	  base[ra] = v;
	  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	}
	{
	  GCtab *mt = tabref(t->metatable);
	  if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	    uint32_t ra = SJ_RA(ins);
	    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	    setnilV(&base[ra]);
	    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	  }
	}
      }
      SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
    }
    SJ_MUSTTAIL return sj_cvm_tgetv_nonnum(L, kbase, dispatch, pc, base, ins);
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  cTValue *kv = &base[SJ_RC(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCtab *t = tabV(tb);
    if (LJ_LIKELY(tvisnum(kv))) {
      double d = numV(kv);
      int32_t k = lj_num2int(d);
      if (k > 0 && (double)k == d && (uint32_t)k < t->asize) {
	TValue *slot = &tvref(t->array)[k];
	if (tvisnil(slot)) {
	  GCtab *mt = tabref(t->metatable);
	  if (mt != NULL && !(mt->nomm & (1u << MM_newindex))) {
	    SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
	  }
	}
	{
	  TValue val = base[SJ_RA(ins)];
	  uint32_t next_ins = *pc++;
	  slot->u64 = val.u64;
	  if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	    pc--;
	    SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	  }
	  SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins);
	}
      }
      SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
    }
    SJ_MUSTTAIL return sj_cvm_tsetv_nonnum(L, kbase, dispatch, pc, base, ins);
  }
  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETB(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  uint32_t k = SJ_RC(ins);
  if (LJ_LIKELY(tvistab(tb) && k > 0)) {
    GCtab *t = tabV(tb);
    if (LJ_LIKELY(k < t->asize)) {
      TValue v = tvref(t->array)[k];
      if (LJ_LIKELY(!tvisnil(&v))) {
	uint32_t ra = SJ_RA(ins);
	SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	base[ra] = v;
	SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
      }
      {
	GCtab *mt = tabref(t->metatable);
	if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	  uint32_t ra = SJ_RA(ins);
	  SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
	  setnilV(&base[ra]);
	  SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
	}
      }
    }
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETB(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  uint32_t k = SJ_RC(ins);
  if (LJ_LIKELY(tvistab(tb) && k > 0)) {
    GCtab *t = tabV(tb);
    if (LJ_LIKELY(k < t->asize)) {
      TValue *slot = &tvref(t->array)[k];
      if (tvisnil(slot)) {
	GCtab *mt = tabref(t->metatable);
	if (mt != NULL && !(mt->nomm & (1u << MM_newindex))) {
	  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
	}
      }
      {
	TValue val = base[SJ_RA(ins)];
	uint32_t next_ins = *pc++;
	slot->u64 = val.u64;
	if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	  pc--;
	  SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	}
	SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins);
      }
    }
  }
  SJ_MUSTTAIL return sj_cvm_tset_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETR(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  int32_t k = (int32_t)numV(&base[SJ_RC(ins)]);
  if (LJ_LIKELY(k > 0 && (uint32_t)k < t->asize)) {
    TValue v = tvref(t->array)[k];
    uint32_t ra = SJ_RA(ins);
    SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn);
    base[ra] = v;
    SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_tgetr_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETR(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *t = tabV(&base[SJ_RB(ins)]);
  int32_t k = (int32_t)numV(&base[SJ_RC(ins)]);
  if (LJ_LIKELY(k > 0 && (uint32_t)k < t->asize)) {
    TValue val = base[SJ_RA(ins)];
    uint32_t next_ins = *pc++;
    tvref(t->array)[k].u64 = val.u64;
    if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
      pc--;
      SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
    }
    SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins);
  }
  SJ_MUSTTAIL return sj_cvm_tsetr_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_tsetm_slow(L, kbase, dispatch, pc, base, ins);
}
