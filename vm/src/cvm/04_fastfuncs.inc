/*
** StarveJIT CVM Slice 04 — All 57 Fast Functions (FF_*) & Dispatch Pointer Table.
**
** Every SJ_CVM_CC function in this slice has the exact 6-parameter sj_cvm_fn
** signature (lua_State *, const TValue *, ASMFunction *, const BCIns *,
** TValue *, uint32_t), and SJ_FFF_RES* macros expand inline inside each
** 6-arg fast function for Clang Sema musttail verification.
*/

/* External StarveJIT / LuaJIT helpers called by fast functions. */
LJ_FUNCA GCstr * LJ_FASTCALL lj_str_lower_fast(lua_State *L, GCstr *s);
LJ_FUNCA GCstr * LJ_FASTCALL lj_str_upper_fast(lua_State *L, GCstr *s);
LJ_FUNCA void LJ_FASTCALL lj_ffh_coroutine_wrap_err(lua_State *L, lua_State *co);

/* -- Fast-function result & fallback helpers ----------------------------- */

/* Return nres1 (nresults + 1) values already placed starting at base[-2],
** using ret_pc captured BEFORE any write to base[-1]!
** Signature matches sj_cvm_fn 100%! */
static LJ_AINLINE SJ_CVM_CC int sj_fff_res_fn(
  lua_State *L, const TValue *saved_kb, ASMFunction *dispatch,
  const BCIns *ret_pc, TValue *base, uint32_t nres1)
{
  if (LJ_LIKELY(L->sj_tc_len == 0 && ((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)) {
    uint32_t call_ins = ret_pc[-1];
    uint32_t want1 = SJ_RB(call_ins);
    TValue *caller_base = base - (2 + SJ_RA(call_ins));
    const TValue *caller_kb = LJ_LIKELY(saved_kb != NULL)
			      ? saved_kb : sj_lua_base_kbase(caller_base);
    TValue *dst = base - 2;
    uint32_t n;
    SJ_DISPATCH_HOIST_BEGIN(dispatch, ret_pc, next_ins, next_fn);
    lj_assertL(caller_kb == sj_lua_base_kbase(caller_base),
	       "fast-function caller_kb invariant violated");
    if (LJ_UNLIKELY(want1 == 0))
      cframe_multres(cframe_raw(L->cframe)) = nres1;
#pragma clang loop vectorize(disable) unroll(disable)
    for (n = nres1 - 1u; n + 1u < want1; n++)
      setnilV(&dst[n]);
    SJ_DISPATCH_HOIST_END(L, caller_kb, dispatch, ret_pc, caller_base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)(intptr_t)(-2 * (intptr_t)sizeof(TValue)),
    dispatch, ret_pc, base, nres1);
}

#define SJ_FFF_RES_PC(L, dispatch, ret_pc, base, nres1) \
  do { \
    SJ_MUSTTAIL return sj_fff_res_fn((L), NULL, (dispatch), (ret_pc), (base), (nres1)); \
  } while (0)

#define SJ_FFF_RES0(L, dispatch, base) \
  do { \
    SJ_MUSTTAIL return sj_fff_res_fn((L), kbase, (dispatch), frame_pc((base) - 1), (base), 1u); \
  } while (0)

#define SJ_FFF_RES1(L, dispatch, base) \
  do { \
    SJ_MUSTTAIL return sj_fff_res_fn((L), kbase, (dispatch), frame_pc((base) - 1), (base), 2u); \
  } while (0)

#define SJ_FFF_RESNUM(L, dispatch, base, val) \
  do { \
    setnumV((base) - 2, (val)); \
    SJ_FFF_RES1((L), (dispatch), (base)); \
  } while (0)

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_fff_fallback(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  ptrdiff_t base_ofs = savestack(L, base);
  TValue *top = base + (nargs1 - 1u);
  GCfuncC *fn;
  int rc;
  UNUSED(pc);

  setcframe_pc(cframe_raw(L->cframe), ret_pc);
  L->base = base;
  L->top = top;

  if (LJ_UNLIKELY(top + LUA_MINSTACK > tvref(L->maxstack))) {
    lj_state_growstack(L, LUA_MINSTACK);
    base = L->base;
    nargs1 = (uint32_t)(L->top - base) + 1u;
    SJ_MUSTTAIL return sj_cvm_reenter_func(L, kbase, dispatch, NULL, base, nargs1);
  }

  fn = &funcV(base - 2)->c;
  rc = fn->f(L);
  base = L->base;

  if (rc >= FFH_RES(0)) {
    /* Results already occupy the frame header. Keep both slots intact. */
    SJ_FFF_RES_PC(L, dispatch, ret_pc, base, (uint32_t)rc);
  }

  if (base == restorestack(L, base_ofs))
    setframe_pc(base - 1, ret_pc);

  nargs1 = (uint32_t)(L->top - base) + 1u;
  /* FFH_TAILCALL replaces the current frame, preserving its depth and PC. */
  lj_assertL(rc == FFH_RETRY || rc == FFH_TAILCALL, "invalid fast-function fallback result");
  if (rc == FFH_RETRY || tvisfunc(base - 2)) {
    SJ_MUSTTAIL return sj_cvm_reenter_func(L, NULL, dispatch, NULL, base, nargs1);
  }
  ret_pc = frame_pc(base - 1);
  {
    TValue *old_base;
    if (((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)
      old_base = base - (2 + SJ_RA(ret_pc[-1]));
    else
      old_base = (TValue *)((char *)base - ((intptr_t)ret_pc & ~(intptr_t)FRAME_TYPEP));
    SJ_MUSTTAIL return sj_cvm_vmeta_call(
      L, (const TValue *)old_base, dispatch, ret_pc, base, nargs1);
  }
}

/* -- Base library fast functions ----------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_assert(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvistruecond(&base[0]))) {
    const BCIns *ret_pc = frame_pc(base - 1);
    uint32_t i, n = nargs1 - 1u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (i = 0; i < n; i++) {
      base[(int)i - 2].u64 = base[i].u64;
      __asm__("" : "+r"(i));
    }
    SJ_FFF_RES_PC(L, dispatch, ret_pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_type(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u)) {
    uint32_t it = itype(&base[0]);
    uint32_t idx = (it < LJ_TISNUM) ? ~LJ_TISNUM : ~it;
    GCfuncC *fn = &funcV(base - 2)->c;
    base[-2] = fn->upvalue[idx];
    SJ_FFF_RES1(L, dispatch, base);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_getmetatable(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u)) {
    global_State *g = sj_disp2g(dispatch);
    cTValue *o = &base[0];
    GCtab *mt;
    if (tvistab(o)) {
      mt = tabref(tabV(o)->metatable);
    } else if (tvisudata(o)) {
      mt = tabref(udataV(o)->metatable);
    } else {
      uint32_t it = itype(o);
      uint32_t idx = (it <= LJ_TISNUM) ? ~LJ_TISNUM : ~it;
      mt = tabref(g->gcroot[GCROOT_BASEMT + idx]);
    }
    if (mt == NULL) {
      setnilV(base - 2);
      SJ_FFF_RES1(L, dispatch, base);
    }
    settabV(L, base - 2, mt);
    if (mt->hmask != 0) {
      GCstr *mm_s = gco2str(gcref(g->gcroot[GCROOT_MMNAME + MM_metatable]));
      uint64_t key_tv = (uint64_t)(uintptr_t)mm_s | ((uint64_t)LJ_TSTR << 47);
      Node *n = &noderef(mt->node)[mm_s->sid & mt->hmask];
      do {
	if (n->key.u64 == key_tv) {
	  if (!tvisnil(&n->val))
	    base[-2] = n->val;
	  break;
	}
	n = nextnode(n);
      } while (n != NULL);
    } else if (sj_tab_is_shaped(mt)) {
      GCstr *mm_s = gco2str(gcref(g->gcroot[GCROOT_MMNAME + MM_metatable]));
      TValue out;
      if (sj_cvm_probe_tgets_tab(g, mt, mm_s, NULL, &out) && !tvisnil(&out))
	base[-2] = out;
    }
    SJ_FFF_RES1(L, dispatch, base);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_setmetatable_barrier(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  lj_gc_barrierback(sj_disp2g(dispatch), tabV(&base[0]));
  SJ_FFF_RES1(L, dispatch, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_setmetatable(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (nargs1 >= 3u && tvistab(&base[0]) && tvistab(&base[1])) {
    GCtab *t = tabV(&base[0]);
    GCtab *mt = tabV(&base[1]);
    if (tabref(t->metatable) == NULL &&
	(mt->sj_fb_voted & SJ_TAB_EVER_MT) != 0 &&
	(t->sj_fb_slot & SJ_TAB_UNMARKED_OOP) == 0) {
      setgcref(t->metatable, obj2gco(mt));
      base[-2] = base[0];
      if (LJ_UNLIKELY(isblack(obj2gco(t)) && iswhite(obj2gco(mt)))) {
	SJ_MUSTTAIL return sj_ff_setmetatable_barrier(L, kbase, dispatch, pc, base, nargs1);
      }
      SJ_FFF_RES1(L, dispatch, base);
    }
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_rawget_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  cTValue *v;
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  v = lj_tab_get(L, tabV(&base[0]), &base[1]);
  copyTV(L, base - 2, v);
  SJ_FFF_RES1(L, dispatch, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_rawget(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 3u && tvistab(&base[0]))) {
    SJ_MUSTTAIL return sj_ff_rawget_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_tonumber(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 == 2u && tvisnum(&base[0]))) {
    base[-2] = base[0];
    SJ_FFF_RES1(L, dispatch, base);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_tostring_num(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  global_State *g = sj_disp2g(dispatch);
  GCstr *s;
  UNUSED(kbase); UNUSED(pc);
  L->base = base;
  L->top = base + (nargs1 - 1u);
  setcframe_pc(cframe_raw(L->cframe), frame_pc(base - 1));
  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold)) {
    lj_gc_step(L);
    base = L->base;
  }
  s = lj_strfmt_num(L, (cTValue *)&base[0]);
  base = L->base;
  setstrV(L, base - 2, s);
  SJ_FFF_RES1(L, dispatch, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_tostring(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u)) {
    if (tvisstr(&base[0])) {
      base[-2] = base[0];
      SJ_FFF_RES1(L, dispatch, base);
    }
    if (tvisnum(&base[0]) &&
	gcref(sj_disp2g(dispatch)->gcroot[GCROOT_BASEMT_NUM]) == NULL) {
      SJ_MUSTTAIL return sj_ff_tostring_num(L, kbase, dispatch, pc, base, nargs1);
    }
    SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, 2u);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_next_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  int rc;
  UNUSED(nargs1);
  rc = lj_tab_next(tabV(&base[0]), &base[1], base - 2);
  if (rc > 0) {
    SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 2);
  }
  if (rc == 0) {
    setnilV(base - 2);
    SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 2u);
  }
  setframe_pc(base - 1, ret_pc);
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, 1 + 2);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_next(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvistab(&base[0]))) {
    if (nargs1 == 2u)
      setnilV(&base[1]);
    SJ_MUSTTAIL return sj_ff_next_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_pairs(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvistab(&base[0]))) {
#if LJ_52
    if (tabref(tabV(&base[0])->metatable) != NULL) {
      SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
    }
#endif
    {
      const BCIns *ret_pc = frame_pc(base - 1);
      GCfuncC *fn = &funcV(base - 2)->c;
      TValue tab_tv = base[0];
      base[-2] = fn->upvalue[0];
      base[-1] = tab_tv;
      setnilV(&base[0]);
      SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 3);
    }
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_ipairs_aux_hash(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t idx_u)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  cTValue *v;
  UNUSED(kbase); UNUSED(pc);
  v = lj_tab_getinth(tabV(&base[0]), (int32_t)idx_u);
  if (v != NULL && !tvisnil(v)) {
    base[-1] = *v;
    SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 2);
  }
  SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1u);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_ipairs_aux(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 3u && tvistab(&base[0]) && tvisnum(&base[1]))) {
    GCtab *t = tabV(&base[0]);
    int32_t idx = (int32_t)numV(&base[1]) + 1;
    setnumV(base - 2, (lua_Number)idx);
    if (LJ_LIKELY(idx > 0 && (uint32_t)idx < t->asize)) {
      TValue v = tvref(t->array)[idx];
      if (!tvisnil(&v)) {
	const BCIns *ret_pc = frame_pc(base - 1);
	base[-1] = v;
	SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 2);
      }
      SJ_FFF_RES0(L, dispatch, base);
    }
    if (t->hmask != 0) {
      SJ_MUSTTAIL return sj_ff_ipairs_aux_hash(
	L, kbase, dispatch, pc, base, (uint32_t)idx);
    }
    SJ_FFF_RES0(L, dispatch, base);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_ipairs(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvistab(&base[0]))) {
#if LJ_52
    if (tabref(tabV(&base[0])->metatable) != NULL) {
      SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
    }
#endif
    {
      const BCIns *ret_pc = frame_pc(base - 1);
      GCfuncC *fn = &funcV(base - 2)->c;
      TValue tab_tv = base[0];
      base[-2] = fn->upvalue[0];
      base[-1] = tab_tv;
      setnumV(&base[0], 0.0);
      SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 3);
    }
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

/* -- Protected calls: pcall & xpcall ------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_pcall(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && base + nargs1 <= tvref(L->maxstack))) {
    global_State *g = sj_disp2g(dispatch);
    TValue *new_base = base + 2;
    uint32_t call_nargs1 = nargs1 - 1u;
    ptrdiff_t hook_bit = (g->hookmask >> HOOK_ACTIVE_SHIFT) & 1;
    const BCIns *link_pc = (const BCIns *)(intptr_t)(2 * (ptrdiff_t)sizeof(TValue) + FRAME_PCALL + hook_bit);
    uint32_t i;
    for (i = call_nargs1; i > 1u; i--)
      base[i] = base[i - 1u];
    if (LJ_LIKELY(tvisfunc(new_base - 2))) {
      SJ_MUSTTAIL return sj_cvm_enter_func(
	L, kbase, dispatch, link_pc, new_base, call_nargs1);
    }
    SJ_MUSTTAIL return sj_cvm_vmeta_call(
      L, (const TValue *)base, dispatch, link_pc, new_base, call_nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_xpcall(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 3u && base + 3 <= tvref(L->maxstack))) {
    global_State *g = sj_disp2g(dispatch);
    TValue fn_tv = base[0];
    TValue errh_tv = base[1];
    TValue *new_base = base + 3;
    ptrdiff_t hook_bit = (g->hookmask >> HOOK_ACTIVE_SHIFT) & 1;
    const BCIns *link_pc = (const BCIns *)(intptr_t)(3 * (ptrdiff_t)sizeof(TValue) + FRAME_PCALL + hook_bit);
    base[0] = errh_tv;
    base[1] = fn_tv;
    if (LJ_LIKELY(tvisfunc(new_base - 2))) {
      SJ_MUSTTAIL return sj_cvm_enter_func(
	L, kbase, dispatch, link_pc, new_base, 1u);
    }
    SJ_MUSTTAIL return sj_cvm_vmeta_call(
      L, (const TValue *)base, dispatch, link_pc, new_base, 1u);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

/* -- Coroutine library fast functions ------------------------------------ */

#define SJ_CORO_RESUME_FLAG	0x80000000u

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_coresume_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t packed_nargs)
{
  global_State *g = sj_disp2g(dispatch);
  int is_resume = (packed_nargs & SJ_CORO_RESUME_FLAG) != 0;
  uint32_t nargs1 = packed_nargs & ~SJ_CORO_RESUME_FLAG;
  const BCIns *saved_pc = frame_pc(base - 1);
  lua_State *co;
  TValue *co_base, *co_top;
  uint32_t narg_copy;
  int status;

  if (is_resume) {
    if (nargs1 < 2u || !tvisthread(&base[0])) {
      SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
    }
    co = threadV(&base[0]);
    narg_copy = nargs1 - 2u;
  } else {
    GCfuncC *fn = &funcV(base - 2)->c;
    co = threadV(&fn->upvalue[0]);
    narg_copy = nargs1 - 1u;
  }

  if (g->sj_nccalls >= g->sj_nccalls_lim ||
      co->cframe != NULL || co->status > LUA_YIELD) {
    SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
  }

  co_base = co->top;
  if (co->status == LUA_OK) {
    if (co_base == co->base) {
      SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
    }
    co_base[0] = co_base[-1];
    co_base++;
  }

  co_top = co_base + narg_copy;
  if (LJ_UNLIKELY(co_top > tvref(co->maxstack))) {
    SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
  }
  co->top = co_top;

  setcframe_pc(cframe_raw(L->cframe), saved_pc);
  L->base = base;
  L->top = is_resume ? (base + 1) : base;

  {
    TValue *src = is_resume ? (base + 1) : base;
    uint32_t i;
    for (i = 0; i < narg_copy; i++)
      co_base[i] = src[i];
  }

  g->sj_nccalls++;
  status = lj_vm_resume(co, co_base, 0, 0);
  g->sj_nccalls--;

  base = L->base;
  setgcref(g->cur_L, obj2gco(L));
  setvmstate(g, INTERP);

  if (LJ_UNLIKELY(status > LUA_YIELD)) {
    if (is_resume) {
      TValue *err_slot = co->top - 1;
      co->top = err_slot;
      setboolV(base - 1, 0);
      base[0] = *err_slot;
      SJ_MUSTTAIL return sj_cvm_dispatch_return(
	L, (const TValue *)(intptr_t)(-(intptr_t)sizeof(TValue)),
	dispatch, saved_pc, base, 1 + 2);
    }
    lj_ffh_coroutine_wrap_err(L, co);
  }

  {
    TValue *rbase = co->base;
    TValue *rtop = co->top;
    uint32_t nres = (uint32_t)(rtop - rbase);
    TValue *dst_base = is_resume ? (base + 1) : base;
    if (nres > 0) {
      if (LJ_UNLIKELY(dst_base + nres > tvref(L->maxstack))) {
	lj_state_growstack(L, (int)nres);
	base = L->base;
	dst_base = is_resume ? (base + 1) : base;
      }
      {
	uint32_t i;
	for (i = 0; i < nres; i++)
	  dst_base[i] = rbase[i];
      }
    }
    co->top = rbase;
    if (is_resume) {
      setboolV(base, 1);
      SJ_MUSTTAIL return sj_cvm_dispatch_return(
	L, (const TValue *)0, dispatch, saved_pc, base, nres + 2u);
    }
    SJ_MUSTTAIL return sj_cvm_dispatch_return(
      L, (const TValue *)0, dispatch, saved_pc, base, nres + 1u);
  }
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_coroutine_resume(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_coresume_do(
    L, kbase, dispatch, pc, base, nargs1 | SJ_CORO_RESUME_FLAG);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_coroutine_wrap_aux(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_coresume_do(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_coyield_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  UNUSED(kbase); UNUSED(dispatch);
  L->base = base;
  L->top = base + (nargs1 - 1u);
  if (L->cframe)
    setcframe_pc(cframe_raw(L->cframe), pc);
  sj_check_yield(L);
  L->cframe = NULL;
  L->status = LUA_YIELD;
  return LUA_YIELD;
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_coroutine_yield(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  L->base = base;
  L->top = base + (nargs1 - 1u);
  if (cframe_canyield(L->cframe)) {
    const BCIns *ret_pc = frame_pc(base - 1);
    intptr_t ft = (intptr_t)ret_pc;
    if ((ft & FRAME_TYPE) == FRAME_LUA) {
      if (SJ_OP(ret_pc[-1]) != BC_ITERC) {
	TValue *caller_frame = base - (2 + SJ_RA(ret_pc[-1])) - 1;
	if (frame_ftsz(caller_frame) == (2 * (ptrdiff_t)sizeof(TValue) + FRAME_CP)) {
	  L->cframe = NULL;
	  L->status = LUA_YIELD;
	  return LUA_YIELD;
	}
      }
    }
#if LJ_HASJIT
    else if ((ft & FRAME_TYPEP) == FRAME_CONT &&
	     frame_contf(base - 1) == (ASMFunction)lj_cont_stitch) {
      const BCIns *c_pc = frame_contpc(base - 1);
      if (SJ_OP(c_pc[-1]) != BC_ITERC) {
	ptrdiff_t delta = ft & ~(intptr_t)FRAME_TYPEP;
	TValue *caller_base = (TValue *)((char *)base - delta);
	if (frame_ftsz(caller_base - 1) == (2 * (ptrdiff_t)sizeof(TValue) + FRAME_CP)) {
	  L->cframe = NULL;
	  L->status = LUA_YIELD;
	  return LUA_YIELD;
	}
      }
    }
#endif
  }
  SJ_MUSTTAIL return sj_ff_coyield_slow(L, kbase, dispatch, pc, base, nargs1);
}

/* -- Math library fast functions ----------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_abs(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    base[-2].u64 = base[0].u64 & U64x(7fffffff, ffffffff);
    SJ_FFF_RES1(L, dispatch, base);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_sqrt(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    double x = numV(&base[0]), r;
    __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    SJ_FFF_RESNUM(L, dispatch, base, r);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static LJ_AINLINE double sj_cvm_ieee_ceil(double x)
{
  union { double d; uint64_t u; } ux, ua, ut;
  uint64_t sign;
  ux.d = x;
  sign = ux.u & U64x(80000000, 00000000);
  ua.u = ux.u & U64x(7fffffff, ffffffff);
  if (ua.d < 4503599627370496.0) {
    ut.d = (ua.d + 4503599627370496.0) - 4503599627370496.0;
    ut.u |= sign;
    if (x > ut.d) {
      ut.d += 1.0;
      ut.u |= sign;
    }
    return ut.d;
  }
  return x;
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_floor(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    SJ_FFF_RESNUM(L, dispatch, base, sj_cvm_ieee_floor(numV(&base[0])));
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_ceil(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    SJ_FFF_RESNUM(L, dispatch, base, sj_cvm_ieee_ceil(numV(&base[0])));
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_log_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  SJ_FFF_RESNUM(L, dispatch, base, log(numV(&base[0])));
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_log(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 == 2u && tvisnum(&base[0]))) {
    SJ_MUSTTAIL return sj_ff_math_log_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

#define SJ_DEF_FF_MATH1(NAME, CFUNC) \
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_##NAME##_do( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1); \
  SJ_FFF_RESNUM(L, dispatch, base, CFUNC(numV(&base[0]))); \
} \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) { \
    SJ_MUSTTAIL return sj_ff_math_##NAME##_do(L, kbase, dispatch, pc, base, nargs1); \
  } \
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1); \
}

#define SJ_DEF_FF_MATH2(NAME, CFUNC) \
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_##NAME##_do( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1); \
  SJ_FFF_RESNUM(L, dispatch, base, CFUNC(numV(&base[0]), numV(&base[1]))); \
} \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  if (LJ_LIKELY(nargs1 >= 3u && tvisnum(&base[0]) && tvisnum(&base[1]))) { \
    SJ_MUSTTAIL return sj_ff_math_##NAME##_do(L, kbase, dispatch, pc, base, nargs1); \
  } \
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1); \
}

SJ_DEF_FF_MATH1(log10, log10)
SJ_DEF_FF_MATH1(exp,   exp)
SJ_DEF_FF_MATH1(sin,   sin)
SJ_DEF_FF_MATH1(cos,   cos)
SJ_DEF_FF_MATH1(tan,   tan)
SJ_DEF_FF_MATH1(asin,  asin)
SJ_DEF_FF_MATH1(acos,  acos)
SJ_DEF_FF_MATH1(atan,  atan)
SJ_DEF_FF_MATH1(sinh,  sinh)
SJ_DEF_FF_MATH1(cosh,  cosh)
SJ_DEF_FF_MATH1(tanh,  tanh)

SJ_DEF_FF_MATH2(pow,   pow)
SJ_DEF_FF_MATH2(atan2, atan2)
SJ_DEF_FF_MATH2(fmod,  fmod)

#undef SJ_DEF_FF_MATH1
#undef SJ_DEF_FF_MATH2

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_ldexp_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  double x = numV(&base[0]);
  double e = numV(&base[1]);
  double r;
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  if (LJ_UNLIKELY(e != e)) {
    r = x + e;
  } else {
    int ei = (e > 100000.0) ? 100000 : ((e < -100000.0) ? -100000 : (int)e);
    r = ldexp(x, ei);
  }
  SJ_FFF_RESNUM(L, dispatch, base, r);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_ldexp(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 3u && tvisnum(&base[0]) && tvisnum(&base[1]))) {
    SJ_MUSTTAIL return sj_ff_math_ldexp_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_frexp_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  int e = 0;
  double m;
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  m = frexp(numV(&base[0]), &e);
  setnumV(base - 2, m);
  setnumV(base - 1, (lua_Number)e);
  SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 2);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_frexp(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    SJ_MUSTTAIL return sj_ff_math_frexp_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_math_modf_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  double ip = 0.0, fp;
  UNUSED(kbase); UNUSED(pc); UNUSED(nargs1);
  fp = modf(numV(&base[0]), &ip);
  setnumV(base - 2, ip);
  setnumV(base - 1, fp);
  SJ_FFF_RES_PC(L, dispatch, ret_pc, base, 1 + 2);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_modf(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    SJ_MUSTTAIL return sj_ff_math_modf_do(L, kbase, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_min(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    double acc = numV(&base[0]);
    uint32_t i;
    for (i = 2u; i < nargs1; i++) {
      double v;
      if (LJ_UNLIKELY(!tvisnum(&base[i - 1u]))) {
	SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
      }
      v = numV(&base[i - 1u]);
      __asm__("minsd %1, %0" : "+x"(v) : "x"(acc));
      acc = v;
    }
    SJ_FFF_RESNUM(L, dispatch, base, acc);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_math_max(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    double acc = numV(&base[0]);
    uint32_t i;
    for (i = 2u; i < nargs1; i++) {
      double v;
      if (LJ_UNLIKELY(!tvisnum(&base[i - 1u]))) {
	SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
      }
      v = numV(&base[i - 1u]);
      __asm__("maxsd %1, %0" : "+x"(v) : "x"(acc));
      acc = v;
    }
    SJ_FFF_RESNUM(L, dispatch, base, acc);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

/* -- String library fast functions --------------------------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_byte(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 == 2u && tvisstr(&base[0]))) {
    GCstr *s = strV(&base[0]);
    if (s->len < 1u) {
      SJ_FFF_RES0(L, dispatch, base);
    }
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)(uint8_t)strdata(s)[0]);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_string_char_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  global_State *g = sj_disp2g(dispatch);
  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold)) {
    L->base = base;
    L->top = base + (nargs1 - 1u);
    lj_gc_step(L);
    base = L->base;
    nargs1 = (uint32_t)(L->top - base) + 1u;
  }
  if (nargs1 == 2u && tvisnum(&base[0])) {
    int32_t c = (int32_t)numV(&base[0]);
    if ((uint32_t)c <= 255u) {
      char ch = (char)(uint8_t)c;
      GCstr *s;
      L->base = base;
      setcframe_pc(cframe_raw(L->cframe), frame_pc(base - 1));
      s = lj_str_new(L, &ch, 1);
      base = L->base;
      setstrV(L, base - 2, s);
      SJ_FFF_RES1(L, dispatch, base);
    }
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_char(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_string_char_do(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_string_sub_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  global_State *g = sj_disp2g(dispatch);
  int64_t start, end = -1;
  GCstr *s, *res;
  int64_t len;

  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold)) {
    L->base = base;
    L->top = base + (nargs1 - 1u);
    lj_gc_step(L);
    base = L->base;
    nargs1 = (uint32_t)(L->top - base) + 1u;
  }

  if (nargs1 < 3u)
    goto fallback;
  if (nargs1 > 3u) {
    if (!tvisnum(&base[2]))
      goto fallback;
    end = (int64_t)numV(&base[2]);
  }
  if (!tvisstr(&base[0]) || !tvisnum(&base[1]))
    goto fallback;

  s = strV(&base[0]);
  start = (int64_t)numV(&base[1]);
  len = (int64_t)(uint64_t)s->len;

  if ((uint64_t)len < (uint64_t)end) {
    if (end < 0)
      end += len + 1;
    else
      end = len;
  }
  if (start <= 0) {
    if (start < 0)
      start += len + 1;
    if (start <= 0)
      start = 1;
  }

  L->base = base;
  setcframe_pc(cframe_raw(L->cframe), frame_pc(base - 1));
  if (start > end)
    res = &g->strempty;
  else
    res = lj_str_new(L, strdata(s) + (start - 1), (size_t)(end - start + 1));
  base = L->base;
  setstrV(L, base - 2, res);
  SJ_FFF_RES1(L, dispatch, base);

fallback: ;
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_sub(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_string_sub_do(L, kbase, dispatch, pc, base, nargs1);
}

#define SJ_STRCASE_MODE_SHIFT	29u
#define SJ_STRCASE_NARGS_MASK	((1u << SJ_STRCASE_MODE_SHIFT) - 1u)

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_ff_string_case_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t packed_nargs)
{
  global_State *g = sj_disp2g(dispatch);
  uint32_t mode = packed_nargs >> SJ_STRCASE_MODE_SHIFT;
  uint32_t nargs1 = packed_nargs & SJ_STRCASE_NARGS_MASK;
  GCstr *s, *res;
  if (LJ_UNLIKELY(g->gc.total >= g->gc.threshold)) {
    L->base = base;
    L->top = base + (nargs1 - 1u);
    lj_gc_step(L);
    base = L->base;
    nargs1 = (uint32_t)(L->top - base) + 1u;
  }
  if (nargs1 < 2u || !tvisstr(&base[0])) {
    SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
  }
  s = strV(&base[0]);
  L->base = base;
  setcframe_pc(cframe_raw(L->cframe), frame_pc(base - 1));
  if (mode == 0) {
    SBuf *sb = lj_buf_tmp_(L);
    sb = lj_buf_putstr_reverse(sb, s);
    res = lj_buf_tostr(sb);
  } else if (mode == 1) {
    res = lj_str_lower_fast(L, s);
  } else {
    res = lj_str_upper_fast(L, s);
  }
  base = L->base;
  setstrV(L, base - 2, res);
  SJ_FFF_RES1(L, dispatch, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_reverse(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_string_case_do(
    L, kbase, dispatch, pc, base, nargs1 | (0u << SJ_STRCASE_MODE_SHIFT));
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_lower(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_string_case_do(
    L, kbase, dispatch, pc, base, nargs1 | (1u << SJ_STRCASE_MODE_SHIFT));
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_string_upper(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_ff_string_case_do(
    L, kbase, dispatch, pc, base, nargs1 | (2u << SJ_STRCASE_MODE_SHIFT));
}

/* -- Bit library fast functions ------------------------------------------ */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_bit_tobit(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    int32_t b = sj_cvm_tobit_f64(numV(&base[0]));
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)b);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_bit_bnot(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    int32_t b = ~sj_cvm_tobit_f64(numV(&base[0]));
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)b);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_bit_bswap(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) {
    int32_t b = (int32_t)lj_bswap((uint32_t)sj_cvm_tobit_f64(numV(&base[0])));
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)b);
  }
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1);
}

#define SJ_DEF_FF_BIT_NARY(NAME, OP) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_bit_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  if (LJ_LIKELY(nargs1 >= 2u && tvisnum(&base[0]))) { \
    int32_t acc = sj_cvm_tobit_f64(numV(&base[0])); \
    uint32_t i; \
    for (i = nargs1 - 1u; i > 1u; i--) { \
      if (LJ_UNLIKELY(!tvisnum(&base[i - 1u]))) { \
	SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1); \
      } \
      acc = (int32_t)((uint32_t)acc OP (uint32_t)sj_cvm_tobit_f64(numV(&base[i - 1u]))); \
    } \
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)acc); \
  } \
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1); \
}

SJ_DEF_FF_BIT_NARY(band, &)
SJ_DEF_FF_BIT_NARY(bor,  |)
SJ_DEF_FF_BIT_NARY(bxor, ^)
#undef SJ_DEF_FF_BIT_NARY

#define SJ_DEF_FF_BIT_SHIFT(NAME, EXPR) \
static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_ff_bit_##NAME( \
  lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
  const BCIns *pc, TValue *base, uint32_t nargs1) \
{ \
  if (LJ_LIKELY(nargs1 >= 3u && tvisnum(&base[0]) && tvisnum(&base[1]))) { \
    int32_t x = sj_cvm_tobit_f64(numV(&base[0])); \
    uint32_t sh = (uint32_t)sj_cvm_tobit_f64(numV(&base[1])) & 31u; \
    int32_t r = (int32_t)(EXPR); \
    SJ_FFF_RESNUM(L, dispatch, base, (lua_Number)r); \
  } \
  SJ_MUSTTAIL return sj_fff_fallback(L, kbase, dispatch, pc, base, nargs1); \
}

SJ_DEF_FF_BIT_SHIFT(lshift,  (uint32_t)x << sh)
SJ_DEF_FF_BIT_SHIFT(rshift,  (uint32_t)x >> sh)
SJ_DEF_FF_BIT_SHIFT(arshift, x >> sh)
SJ_DEF_FF_BIT_SHIFT(rol,     lj_rol((uint32_t)x, sh))
SJ_DEF_FF_BIT_SHIFT(ror,     lj_ror((uint32_t)x, sh))
#undef SJ_DEF_FF_BIT_SHIFT

/* -- Master Bytecode + Fast-Function Dispatch Pointer Table -------------- */

#define SJ_BC_PTR_KEXT0  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT1  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT2  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT3  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT4  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT5  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT6  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT7  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT8  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT9  (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT10 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT11 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT12 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT13 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT14 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT15 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT16 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT17 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT18 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT19 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT20 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT21 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT22 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT23 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT24 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT25 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT26 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT27 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT28 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT29 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT30 (ASMFunction)(uintptr_t)sj_bc_KEXT
#define SJ_BC_PTR_KEXT31 (ASMFunction)(uintptr_t)sj_bc_KEXT

#define SJ_BC_PTR_ENTRY(name, ma, mb, mc, mt)	SJ_BC_PTR_##name,
#define SJ_BC_PTR_ISLT    (ASMFunction)(uintptr_t)sj_bc_ISLT
#define SJ_BC_PTR_ISGE    (ASMFunction)(uintptr_t)sj_bc_ISGE
#define SJ_BC_PTR_ISLE    (ASMFunction)(uintptr_t)sj_bc_ISLE
#define SJ_BC_PTR_ISGT    (ASMFunction)(uintptr_t)sj_bc_ISGT
#define SJ_BC_PTR_ISEQV   (ASMFunction)(uintptr_t)sj_bc_ISEQV
#define SJ_BC_PTR_ISNEV   (ASMFunction)(uintptr_t)sj_bc_ISNEV
#define SJ_BC_PTR_ISEQS   (ASMFunction)(uintptr_t)sj_bc_ISEQS
#define SJ_BC_PTR_ISNES   (ASMFunction)(uintptr_t)sj_bc_ISNES
#define SJ_BC_PTR_ISEQN   (ASMFunction)(uintptr_t)sj_bc_ISEQN
#define SJ_BC_PTR_ISNEN   (ASMFunction)(uintptr_t)sj_bc_ISNEN
#define SJ_BC_PTR_ISEQP   (ASMFunction)(uintptr_t)sj_bc_ISEQP
#define SJ_BC_PTR_ISNEP   (ASMFunction)(uintptr_t)sj_bc_ISNEP
#define SJ_BC_PTR_ISTC    (ASMFunction)(uintptr_t)sj_bc_ISTC
#define SJ_BC_PTR_ISFC    (ASMFunction)(uintptr_t)sj_bc_ISFC
#define SJ_BC_PTR_IST     (ASMFunction)(uintptr_t)sj_bc_IST
#define SJ_BC_PTR_ISF     (ASMFunction)(uintptr_t)sj_bc_ISF
#define SJ_BC_PTR_ISTYPE  (ASMFunction)(uintptr_t)sj_bc_ISTYPE
#define SJ_BC_PTR_ISNUM   (ASMFunction)(uintptr_t)sj_bc_ISNUM
#define SJ_BC_PTR_MOV     (ASMFunction)(uintptr_t)sj_bc_MOV
#define SJ_BC_PTR_NOT     (ASMFunction)(uintptr_t)sj_bc_NOT
#define SJ_BC_PTR_UNM     (ASMFunction)(uintptr_t)sj_bc_UNM
#define SJ_BC_PTR_LEN     (ASMFunction)(uintptr_t)sj_bc_LEN
#define SJ_BC_PTR_ADDVN   (ASMFunction)(uintptr_t)sj_bc_ADDVN
#define SJ_BC_PTR_SUBVN   (ASMFunction)(uintptr_t)sj_bc_SUBVN
#define SJ_BC_PTR_MULVN   (ASMFunction)(uintptr_t)sj_bc_MULVN
#define SJ_BC_PTR_DIVVN   (ASMFunction)(uintptr_t)sj_bc_DIVVN
#define SJ_BC_PTR_MODVN   (ASMFunction)(uintptr_t)sj_bc_MODVN
#define SJ_BC_PTR_ADDNV   (ASMFunction)(uintptr_t)sj_bc_ADDNV
#define SJ_BC_PTR_SUBNV   (ASMFunction)(uintptr_t)sj_bc_SUBNV
#define SJ_BC_PTR_MULNV   (ASMFunction)(uintptr_t)sj_bc_MULNV
#define SJ_BC_PTR_DIVNV   (ASMFunction)(uintptr_t)sj_bc_DIVNV
#define SJ_BC_PTR_MODNV   (ASMFunction)(uintptr_t)sj_bc_MODNV
#define SJ_BC_PTR_ADDVV   (ASMFunction)(uintptr_t)sj_bc_ADDVV
#define SJ_BC_PTR_SUBVV   (ASMFunction)(uintptr_t)sj_bc_SUBVV
#define SJ_BC_PTR_MULVV   (ASMFunction)(uintptr_t)sj_bc_MULVV
#define SJ_BC_PTR_DIVVV   (ASMFunction)(uintptr_t)sj_bc_DIVVV
#define SJ_BC_PTR_MODVV   (ASMFunction)(uintptr_t)sj_bc_MODVV
#define SJ_BC_PTR_POW     (ASMFunction)(uintptr_t)sj_bc_POW
#define SJ_BC_PTR_CAT     (ASMFunction)(uintptr_t)sj_bc_CAT
#define SJ_BC_PTR_KSTR    (ASMFunction)(uintptr_t)sj_bc_KSTR
#define SJ_BC_PTR_KCDATA  (ASMFunction)(uintptr_t)sj_bc_KCDATA
#define SJ_BC_PTR_KSHORT  (ASMFunction)(uintptr_t)sj_bc_KSHORT
#define SJ_BC_PTR_KNUM    (ASMFunction)(uintptr_t)sj_bc_KNUM
#define SJ_BC_PTR_KPRI    (ASMFunction)(uintptr_t)sj_bc_KPRI
#define SJ_BC_PTR_KNIL    (ASMFunction)(uintptr_t)sj_bc_KNIL
#define SJ_BC_PTR_UGET    (ASMFunction)(uintptr_t)sj_bc_UGET
#define SJ_BC_PTR_USETV   (ASMFunction)(uintptr_t)sj_bc_USETV
#define SJ_BC_PTR_USETS   (ASMFunction)(uintptr_t)sj_bc_USETS
#define SJ_BC_PTR_USETN   (ASMFunction)(uintptr_t)sj_bc_USETN
#define SJ_BC_PTR_USETP   (ASMFunction)(uintptr_t)sj_bc_USETP
#define SJ_BC_PTR_UCLO    (ASMFunction)(uintptr_t)sj_bc_UCLO
#define SJ_BC_PTR_FNEW    (ASMFunction)(uintptr_t)sj_bc_FNEW
#define SJ_BC_PTR_TNEW    (ASMFunction)(uintptr_t)sj_bc_TNEW
#define SJ_BC_PTR_TDUP    (ASMFunction)(uintptr_t)sj_bc_TDUP
#define SJ_BC_PTR_GGET    (ASMFunction)(uintptr_t)sj_bc_GGET
#define SJ_BC_PTR_GSET    (ASMFunction)(uintptr_t)sj_bc_GSET
#define SJ_BC_PTR_TGETV   (ASMFunction)(uintptr_t)sj_bc_TGETV
#define SJ_BC_PTR_TGETS   (ASMFunction)(uintptr_t)sj_bc_TGETS
#define SJ_BC_PTR_TGETB   (ASMFunction)(uintptr_t)sj_bc_TGETB
#define SJ_BC_PTR_TGETR   (ASMFunction)(uintptr_t)sj_bc_TGETR
#define SJ_BC_PTR_TSETV   (ASMFunction)(uintptr_t)sj_bc_TSETV
#define SJ_BC_PTR_TSETS   (ASMFunction)(uintptr_t)sj_bc_TSETS
#define SJ_BC_PTR_TSETB   (ASMFunction)(uintptr_t)sj_bc_TSETB
#define SJ_BC_PTR_TSETM   (ASMFunction)(uintptr_t)sj_bc_TSETM
#define SJ_BC_PTR_TSETR   (ASMFunction)(uintptr_t)sj_bc_TSETR
#define SJ_BC_PTR_CALLM   (ASMFunction)(uintptr_t)sj_bc_CALLM
#define SJ_BC_PTR_CALL    (ASMFunction)(uintptr_t)sj_bc_CALL
#define SJ_BC_PTR_CALLMT  (ASMFunction)(uintptr_t)sj_bc_CALLMT
#define SJ_BC_PTR_CALLT   (ASMFunction)(uintptr_t)sj_bc_CALLT
#define SJ_BC_PTR_ITERC   (ASMFunction)(uintptr_t)sj_bc_ITERC
#define SJ_BC_PTR_ITERN   (ASMFunction)(uintptr_t)sj_bc_ITERN
#define SJ_BC_PTR_VARG    (ASMFunction)(uintptr_t)sj_bc_VARG
#define SJ_BC_PTR_ISNEXT  (ASMFunction)(uintptr_t)sj_bc_ISNEXT
#define SJ_BC_PTR_RETM    (ASMFunction)(uintptr_t)sj_bc_RETM
#define SJ_BC_PTR_RET     (ASMFunction)(uintptr_t)sj_bc_RET
#define SJ_BC_PTR_RET0    (ASMFunction)(uintptr_t)sj_bc_RET0
#define SJ_BC_PTR_RET1    (ASMFunction)(uintptr_t)sj_bc_RET1
#define SJ_BC_PTR_FORI    (ASMFunction)(uintptr_t)sj_bc_FORI
#define SJ_BC_PTR_JFORI   (ASMFunction)(uintptr_t)sj_bc_JFORI
#define SJ_BC_PTR_FORL    (ASMFunction)(uintptr_t)sj_bc_FORL
#define SJ_BC_PTR_IFORL   (ASMFunction)(uintptr_t)sj_bc_IFORL
#define SJ_BC_PTR_JFORL   (ASMFunction)(uintptr_t)sj_bc_JFORL
#define SJ_BC_PTR_ITERL   (ASMFunction)(uintptr_t)sj_bc_ITERL
#define SJ_BC_PTR_IITERL  (ASMFunction)(uintptr_t)sj_bc_IITERL
#define SJ_BC_PTR_JITERL  (ASMFunction)(uintptr_t)sj_bc_JITERL
#define SJ_BC_PTR_LOOP    (ASMFunction)(uintptr_t)sj_bc_LOOP
#define SJ_BC_PTR_ILOOP   (ASMFunction)(uintptr_t)sj_bc_ILOOP
#define SJ_BC_PTR_JLOOP   (ASMFunction)(uintptr_t)sj_bc_JLOOP
#define SJ_BC_PTR_JMP     (ASMFunction)(uintptr_t)sj_bc_JMP
#define SJ_BC_PTR_BNOT    (ASMFunction)(uintptr_t)sj_bc_BNOT
#define SJ_BC_PTR_BAND    (ASMFunction)(uintptr_t)sj_bc_BAND
#define SJ_BC_PTR_BOR     (ASMFunction)(uintptr_t)sj_bc_BOR
#define SJ_BC_PTR_BXOR    (ASMFunction)(uintptr_t)sj_bc_BXOR
#define SJ_BC_PTR_BSHL    (ASMFunction)(uintptr_t)sj_bc_BSHL
#define SJ_BC_PTR_BSHR    (ASMFunction)(uintptr_t)sj_bc_BSHR
#define SJ_BC_PTR_BSAR    (ASMFunction)(uintptr_t)sj_bc_BSAR
#define SJ_BC_PTR_FR2     (ASMFunction)(uintptr_t)sj_bc_FR2
#define SJ_BC_PTR_FUNCF   (ASMFunction)(uintptr_t)sj_bc_FUNCF
#define SJ_BC_PTR_IFUNCF  (ASMFunction)(uintptr_t)sj_bc_IFUNCF
#define SJ_BC_PTR_JFUNCF  (ASMFunction)(uintptr_t)sj_bc_JFUNCF
#define SJ_BC_PTR_FUNCV   (ASMFunction)(uintptr_t)sj_bc_FUNCV
#define SJ_BC_PTR_IFUNCV  (ASMFunction)(uintptr_t)sj_bc_IFUNCV
#define SJ_BC_PTR_JFUNCV  (ASMFunction)(uintptr_t)sj_bc_JFUNCV
#define SJ_BC_PTR_FUNCC   (ASMFunction)(uintptr_t)sj_bc_FUNCC
#define SJ_BC_PTR_FUNCCW  (ASMFunction)(uintptr_t)sj_bc_FUNCCW

/* Exact 57 LJLIB_ASM / LJLIB_ASM_ fast functions in LJLIB_O buildvm order:
** lib_base.c (16) -> lib_math.c (25) -> lib_bit.c (11) -> lib_string.c (6) -> Wait: 16+24+11+6 = 57! */
#define SJ_FF_ASM_LIST(_) \
  /* lib_base.c (16) */ \
  _(assert) _(type) _(next) _(pairs) _(ipairs_aux) _(ipairs) \
  _(getmetatable) _(setmetatable) _(rawget) _(tonumber) _(tostring) \
  _(pcall) _(xpcall) _(coroutine_yield) _(coroutine_resume) _(coroutine_wrap_aux) \
  /* lib_math.c (24) */ \
  _(math_abs) _(math_floor) _(math_ceil) _(math_sqrt) \
  _(math_log10) _(math_exp) _(math_sin) _(math_cos) _(math_tan) \
  _(math_asin) _(math_acos) _(math_atan) _(math_sinh) _(math_cosh) _(math_tanh) \
  _(math_frexp) _(math_modf) _(math_log) _(math_atan2) _(math_pow) _(math_fmod) \
  _(math_ldexp) _(math_min) _(math_max) \
  /* lib_bit.c (11) */ \
  _(bit_tobit) _(bit_bnot) _(bit_bswap) \
  _(bit_lshift) _(bit_rshift) _(bit_arshift) _(bit_rol) _(bit_ror) \
  _(bit_band) _(bit_bor) _(bit_bxor) \
  /* lib_string.c (6) */ \
  _(string_byte) _(string_char) _(string_sub) \
  _(string_reverse) _(string_lower) _(string_upper)

enum {
#define SJ_FF_COUNT_ITEM(name) SJ_FF_CNT_##name,
  SJ_FF_ASM_LIST(SJ_FF_COUNT_ITEM)
#undef SJ_FF_COUNT_ITEM
  SJ_FF_ASM_TOTAL
};
LJ_STATIC_ASSERT(SJ_FF_ASM_TOTAL == GG_NUM_ASMFF);

LJ_DATADEF const ASMFunction sj_cvm_bc_ptr[BC__MAX + GG_NUM_ASMFF] = {
  BCDEF(SJ_BC_PTR_ENTRY)
#define SJ_FF_PTR_ITEM(name) (ASMFunction)(uintptr_t)sj_ff_##name,
  SJ_FF_ASM_LIST(SJ_FF_PTR_ITEM)
#undef SJ_FF_PTR_ITEM
};
