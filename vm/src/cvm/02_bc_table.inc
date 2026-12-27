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
  uint32_t nres = cframe_multres(cframe_raw(L->cframe)) - 1u;

  if (isblack(obj2gco(t)))
    lj_gc_barrierback(g, t);
  if (nres > 0) {
    uint32_t need = start_idx + nres;
    if (need > t->asize) {
      sj_cvm_save_state(L, base, pc);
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

/* -- Shared hot string-key lookup & write helpers (GGET/TGETS/TGETV & GSET/TSETS/TSETV) -- */

static LJ_AINLINE int sj_cvm_probe_tgets_tab(
  global_State *g, GCtab *t, GCstr *s, TValue *out)
{
  uint64_t key_tv = (uint64_t)(uintptr_t)s | ((uint64_t)LJ_TSTR << 47);
  uint32_t hmask = t->hmask;

  if (hmask != 0) {
    if ((t->sj_str_bloom & (1u << (s->sid & 31u))) != 0) {
      Node *n = &noderef(t->node)[s->sid & hmask];
      do {
	if (n->key.u64 == key_tv) {
	  if (!tvisnil(&n->val)) {
	    *out = n->val;
	    return 1;
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    }
  } else if (sj_tab_is_shaped(t)) {
    /* Shaped table (SJShape * in t->node, values in t->array). */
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
	  TValue v = tvref(t->array)[slot - 1];
	  if (!tvisnil(&v)) {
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
  global_State *g, GCtab *t, GCstr *s, TValue newval)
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

/* -- Hot Bytecode Handlers: Table Ops ------------------------------------ */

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

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_GGET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  TValue out;
  if (LJ_LIKELY(sj_cvm_probe_tgets_tab(sj_disp2g(dispatch), env, s, &out))) {
    base[SJ_RA(ins)] = out;
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_GSET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCtab *env = tabref(frame_func(base - 1)->l.env);
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RD(ins)])->gcr, void);
  int st = sj_cvm_try_tsets_tab(sj_disp2g(dispatch), env, s, base[SJ_RA(ins)]);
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

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
  if (LJ_LIKELY(tvistab(tb))) {
    TValue out;
    if (LJ_LIKELY(sj_cvm_probe_tgets_tab(sj_disp2g(dispatch), tabV(tb), s, &out))) {
      base[SJ_RA(ins)] = out;
      SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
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
	    base[SJ_RA(ins)] = n->val;
	    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	  }
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    }
  }
  SJ_MUSTTAIL return sj_cvm_tget_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETS(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCstr *s = (GCstr *)gcrefp((&kbase[~(intptr_t)SJ_RC(ins)])->gcr, void);
    int st = sj_cvm_try_tsets_tab(sj_disp2g(dispatch), tabV(tb), s, base[SJ_RA(ins)]);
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

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TGETV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  cTValue *tb = &base[SJ_RB(ins)];
  cTValue *kv = &base[SJ_RC(ins)];
  if (LJ_LIKELY(tvistab(tb))) {
    GCtab *t = tabV(tb);
    if (tvisnum(kv)) {
      double d = numV(kv);
      int32_t k = lj_num2int(d);
      /* Key 0 lives in hash part (StarveJIT Lua 5.1 parity!). */
      if (k > 0 && (double)k == d && (uint32_t)k < t->asize) {
	TValue v = tvref(t->array)[k];
	if (LJ_LIKELY(!tvisnil(&v))) {
	  base[SJ_RA(ins)] = v;
	  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	}
	{
	  GCtab *mt = tabref(t->metatable);
	  if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	    setnilV(&base[SJ_RA(ins)]);
	    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	  }
	}
      }
    } else if (tvisstr(kv)) {
      TValue out;
      if (LJ_LIKELY(sj_cvm_probe_tgets_tab(sj_disp2g(dispatch), t, strV(kv), &out))) {
	base[SJ_RA(ins)] = out;
	SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
      }
    } else {
      uint32_t it = itype(kv);
      if (it >= LJ_TUDATA && it < LJ_TSTR) {
	/* GC-object key (table / userdata / func / thread) inline hash probe. */
	if (t->hmask != 0) {
	  Node *n = &noderef(t->node)[sj_cvm_hashgcref_u64(kv->u64) & t->hmask];
	  do {
	    if (n->key.u64 == kv->u64) {
	      if (LJ_LIKELY(!tvisnil(&n->val))) {
		base[SJ_RA(ins)] = n->val;
		SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	      }
	      break;
	    }
	    n = nextnode(n);
	  } while (n != NULL);
	}
	{
	  GCtab *mt = tabref(t->metatable);
	  if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	    setnilV(&base[SJ_RA(ins)]);
	    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	  }
	}
      }
    }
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
    if (tvisnum(kv)) {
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
	  slot->u64 = val.u64;
	  if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	    SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	  }
	  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	}
      }
    } else if (tvisstr(kv)) {
      int st = sj_cvm_try_tsets_tab(sj_disp2g(dispatch), t, strV(kv), base[SJ_RA(ins)]);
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
	base[SJ_RA(ins)] = v;
	SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
      }
      {
	GCtab *mt = tabref(t->metatable);
	if (mt == NULL || (mt->nomm & (1u << MM_index)) != 0) {
	  setnilV(&base[SJ_RA(ins)]);
	  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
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
	slot->u64 = val.u64;
	if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
	  SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
	}
	SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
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
    base[SJ_RA(ins)] = tvref(t->array)[k];
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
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
    tvref(t->array)[k].u64 = val.u64;
    if (LJ_UNLIKELY(isblack(obj2gco(t)) && tvisgcv(&val) && iswhite(gcV(&val)))) {
      SJ_MUSTTAIL return sj_cvm_barriertab_slow(L, kbase, dispatch, pc, base, ins);
    }
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_tsetr_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_TSETM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_tsetm_slow(L, kbase, dispatch, pc, base, ins);
}
