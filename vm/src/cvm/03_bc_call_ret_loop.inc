/*
** StarveJIT CVM Slice 03 — Calls, Tail Calls, Continuations, Returns,
** Loops, Function Headers, Hooks & Recording Dispatch Targets.
**
** Every SJ_CVM_CC function in this slice has the exact 6-parameter sj_cvm_fn
** signature (lua_State *, const TValue *, ASMFunction *, const BCIns *,
** TValue *, uint32_t) so Clang's Sema musttail verifier accepts every
** zero-stack-growth tail jump at -O3.
*/

/* External StarveJIT helpers in lj_state.c / lj_tab.c. */
LJ_FUNCA void sj_refill_call_budget(lua_State *L);
LJ_FUNCA void sj_check_tailcall_depth(lua_State *L);
LJ_FUNCA void sj_tailcall_record(lua_State *L, TValue *base);
LJ_FUNCA void lj_tab_new_arg(lua_State *L);

/* -- Call dispatch & LUAI_MAXCALLS enforcement --------------------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_calldepth_refill(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *callee_base, uint32_t nargs1)
{
  GCfunc *fn;
  const BCIns *fpc;
  UNUSED(kbase); UNUSED(pc);
  L->base = callee_base;
  L->top = callee_base + (nargs1 - 1u);
  sj_refill_call_budget(L);
  callee_base = L->base;
  nargs1 = (uint32_t)(L->top - callee_base) + 1u;
  fn = funcV(callee_base - 2);
  fpc = isluafunc(fn) ? proto_bc(funcproto(fn)) : mref(fn->c.pc, const BCIns);
  kbase = isluafunc(fn) ? mref(funcproto(fn)->k, const TValue) : NULL;
  SJ_DISPATCH_FUNC(L, kbase, dispatch, fpc, callee_base, nargs1);
}

/* Push frame link at callee_base[-1] and musttail-enter callee_base[-2] (must be GCfunc!).
** Signature matches sj_cvm_fn 100%:
**   (L, caller_kbase, dispatch, link_pc, callee_base, nargs1) */
static LJ_AINLINE SJ_CVM_CC int sj_cvm_enter_func(
  lua_State *L, const TValue *caller_kbase, ASMFunction *dispatch,
  const BCIns *link_pc, TValue *callee_base, uint32_t nargs1)
{
  global_State *g = sj_disp2g(dispatch);
  GCfunc *fn;
#ifdef SJ_VERIFIER
  lj_assertL(tvisfunc(callee_base - 2), "CVM enter_func: [callee_base - 2] is not GCfunc");
#endif
  fn = funcV(callee_base - 2);
  setframe_pc(callee_base - 1, link_pc);
  SJ_CVM_VERIFY_FRAME_LINK(L, callee_base, link_pc);
  if (LJ_UNLIKELY(g->sj_deep_active != 0 && (L->stacksize & ~32767u) != 0)) {
    if (--L->sj_call_budget < 0) {
      SJ_MUSTTAIL return sj_cvm_calldepth_refill(
	L, caller_kbase, dispatch, link_pc, callee_base, nargs1);
    }
  }
  /* GCfuncHeader::pc sits at the same offset in GCfuncL (&pt->bc[0]) and
  ** GCfuncC (&bcff[ffid] / &bc_cfunc_*). Passing caller_kbase untouched keeps
  ** %r13 ready for fast-function return while Lua FUNCF/FUNCV loads pt->k. */
  SJ_DISPATCH_FUNC(L, caller_kbase, dispatch, mref(fn->c.pc, const BCIns),
		   callee_base, nargs1);
}

/* Re-enter callee_base[-2] on an already-linked frame (e.g. after stack grow or tailcall).
** Signature matches sj_cvm_fn 100%! */
static LJ_AINLINE SJ_CVM_CC int sj_cvm_reenter_func(
  lua_State *L, const TValue *caller_kbase, ASMFunction *dispatch,
  const BCIns *unused_pc, TValue *callee_base, uint32_t nargs1)
{
  GCfunc *fn;
  UNUSED(unused_pc);
#ifdef SJ_VERIFIER
  lj_assertL(tvisfunc(callee_base - 2), "CVM reenter_func: [callee_base - 2] is not GCfunc");
#endif
  SJ_CVM_VERIFY_FRAME_LINK(L, callee_base, frame_pc(callee_base - 1));
  fn = funcV(callee_base - 2);
  SJ_DISPATCH_FUNC(L, caller_kbase, dispatch, mref(fn->c.pc, const BCIns),
		   callee_base, nargs1);
}

/* -- __call metamethod resolution (incl. fast LJ_TTAB.__call probe) ------ */
/* Convention for sj_cvm_vmeta_call (exact 6-arg sj_cvm_fn signature!):
**   L          = current thread
**   kbase      = (const TValue *)old_base   (caller's base before this call!)
**   dispatch   = dispatch table
**   link_pc    = caller's return PC (or delta | ftype); bit 0 is NEVER set on
**                real BCIns* (4B aligned), and for tailcalls we pass is_tail=1
**                encoded in bit 31 of `packed_nargs`!
**   callee_base= new frame base (callable is at callee_base[-2])
**   packed     = nargs1 | (is_tail ? 0x80000000u : 0u) */

#define SJ_VMETA_ISTAIL_BIT	0x80000000u

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_vmeta_call(
  lua_State *L, const TValue *old_base_as_kbase, ASMFunction *dispatch,
  const BCIns *link_pc, TValue *callee_base, uint32_t packed_nargs);

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_callt_do(
  lua_State *L, const TValue *ra_base_as_kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1);

/* Entry from sj_cvm_enter.c: pc holds (const BCIns *)(intptr_t)(delta | ftype),
** base holds new callee_base, ins holds nargs1. */
SJ_HIDDEN SJ_CVM_CC int sj_cvm_call_value(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *link_pc, TValue *callee_base, uint32_t nargs1)
{
  if (LJ_LIKELY(tvisfunc(callee_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, kbase, dispatch, link_pc, callee_base, nargs1);
  }
  {
    ptrdiff_t delta = (intptr_t)link_pc & ~(intptr_t)FRAME_TYPEP;
    TValue *old_base = (TValue *)((char *)callee_base - delta);
    SJ_MUSTTAIL return sj_cvm_vmeta_call(
      L, (const TValue *)old_base, dispatch, link_pc, callee_base, nargs1);
  }
}

/* Binary/unary metamethod call helper (used by 01_bc_cmp_unary_arith.inc).
** 6th arg `mm_ofs` = (uint32_t)(mm_base - base). */
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_vmeta_binop(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  TValue *mm_base = base + mm_ofs;
  ptrdiff_t delta = (char *)mm_base - (char *)base;
  const BCIns *link_pc = (const BCIns *)(intptr_t)(delta | FRAME_CONT);
  setframe_pc(mm_base - 3, pc);
  if (LJ_LIKELY(tvisfunc(mm_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, kbase, dispatch, link_pc, mm_base, 2 + 1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, link_pc, mm_base, 2 + 1);
}

/* -- Metamethod & Hook Continuations (placed in SJ_CVM_HOT_SEC!) --------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_nop_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  UNUSED(mm_ofs);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_ra_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  UNUSED(mm_ofs);
  base[SJ_RA(pc[-1])] = *L->top;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_condt_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  uint32_t jmp_ins = *pc++;
  UNUSED(mm_ofs);
  if (tvistruecond(L->top))
    pc += SJ_SD(jmp_ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_condf_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  uint32_t jmp_ins = *pc++;
  UNUSED(mm_ofs);
  if (!tvistruecond(L->top))
    pc += SJ_SD(jmp_ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cont_cat_more(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t top_ofs)
{
  TValue *top_slot = base + top_ofs;
  uint32_t rb = SJ_RB(pc[-1]);
  int left = (int)(top_slot - &base[rb]);
  TValue *mm;
  sj_cvm_save_state(L, base, pc);
  mm = lj_meta_cat(L, top_slot, left);
  base = L->base;
  if (mm != NULL) {
    SJ_MUSTTAIL return sj_cvm_vmeta_binop(
      L, kbase, dispatch, pc, base, (uint32_t)(mm - base));
  }
  copyTV(L, &base[SJ_RA(pc[-1])], &base[rb]);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_cat_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  TValue *top_slot = (base + mm_ofs) - 4;
  uint32_t rb = SJ_RB(pc[-1]);
  *top_slot = *L->top;
  if (&base[rb] == top_slot) {
    base[SJ_RA(pc[-1])] = *top_slot;
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cont_cat_more(
    L, kbase, dispatch, pc, base, (uint32_t)(top_slot - base));
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_hook_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  TValue *mm_base = base + mm_ofs;
  pc++;
  cframe_multres(cframe_raw(L->cframe)) = (mm_base - 5)->u32.lo;
  SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, pc[-1]);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cont_stitch_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
#if LJ_HASJIT
  TValue *mm_base = base + mm_ofs;
  TValue *rc_res = L->top;
  GCtrace *T = (itype(mm_base - 5) == LJ_TTRACE)
	       ? (GCtrace *)(void *)gcval(mm_base - 5) : NULL;
  uint32_t nres1 = cframe_multres(cframe_raw(L->cframe));
  uint32_t call_ins = pc[-1];
  TValue *dst = &base[SJ_RA(call_ins)];
  TValue *want_end = base + (int)SJ_RA(call_ins) + (int)SJ_RB(call_ins) - 1;
  uint32_t i;
  for (i = 1; i < nres1; i++)
    *dst++ = *rc_res++;
  while (dst < want_end)
    setnilV(dst++);
  if (T != NULL) {
    uint32_t traceno = T->traceno;
    uint32_t link = T->link;
    if (link != traceno) {
      if (link != 0) {
	SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, link);
      }
      {
	jit_State *J = sj_disp2J(dispatch);
	J->exitno = traceno;
	J->L = L;
	sj_cvm_save_state(L, base, pc);
	lj_dispatch_stitch(J, pc);
	base = L->base;
      }
    }
  }
#else
  UNUSED(mm_ofs);
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_cont_stitch_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  SJ_MUSTTAIL return sj_cont_stitch_slow(L, kbase, dispatch, pc, base, mm_ofs);
}

#if LJ_ABI_WIN
#define SJ_EXPORT_CONT_ALIAS(pub, impl) \
  SJ_CVM_HOT_SEC SJ_CVM_CC int pub##_entry_( \
    lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
    const BCIns *pc, TValue *base, uint32_t mm_ofs) \
  { SJ_MUSTTAIL return impl(L, kbase, dispatch, pc, base, mm_ofs); } \
  __asm__(".globl " #pub "\n.set " #pub ", " #pub "_entry_\n");
#else
#define SJ_EXPORT_CONT_ALIAS(pub, impl) \
  SJ_CVM_HOT_SEC SJ_CVM_CC int pub##_entry_( \
    lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
    const BCIns *pc, TValue *base, uint32_t mm_ofs) \
  { SJ_MUSTTAIL return impl(L, kbase, dispatch, pc, base, mm_ofs); } \
  __asm__(".globl " #pub "\n.hidden " #pub "\n.set " #pub ", " #pub "_entry_\n");
#endif

SJ_EXPORT_CONT_ALIAS(lj_cont_cat,    sj_cont_cat_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_ra,     sj_cont_ra_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_nop,    sj_cont_nop_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_condt,  sj_cont_condt_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_condf,  sj_cont_condf_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_hook,   sj_cont_hook_impl)
SJ_EXPORT_CONT_ALIAS(lj_cont_stitch, sj_cont_stitch_impl)

#undef SJ_EXPORT_CONT_ALIAS

/* -- Tail-call & __call metamethod slow paths ---------------------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_vmeta_call(
  lua_State *L, const TValue *old_base_as_kbase, ASMFunction *dispatch,
  const BCIns *link_pc, TValue *callee_base, uint32_t packed_nargs)
{
  global_State *g = sj_disp2g(dispatch);
  TValue *old_base = (TValue *)(uintptr_t)old_base_as_kbase;
  int is_tail = (packed_nargs & SJ_VMETA_ISTAIL_BIT) != 0;
  uint32_t nargs1 = packed_nargs & ~SJ_VMETA_ISTAIL_BIT;
  cTValue *fv = callee_base - 2;

  if (LJ_UNLIKELY(nargs1 == 0u))
    nargs1 = 1u;

  /* StarveJIT fast LJ_TTAB.__call probe (avoids C lj_meta_call on callable tables). */
  if (tvistab(fv)) {
    GCtab *mt = tabref(tabV(fv)->metatable);
    if (mt != NULL && !sj_tab_is_shaped(mt) && mt->hmask != 0) {
      GCstr *mm_str = gco2str(gcref(g->gcroot[GCROOT_MMNAME + MM_call]));
      if ((mt->sj_str_bloom & (1u << (mm_str->sid & 31u))) != 0) {
	uint64_t key_tv = (uint64_t)(uintptr_t)mm_str | ((uint64_t)LJ_TSTR << 47);
	Node *n = &noderef(mt->node)[mm_str->sid & mt->hmask];
	do {
	  if (n->key.u64 == key_tv) {
	    if (tvisfunc(&n->val) && callee_base + nargs1 < tvref(L->maxstack)) {
	      TValue orig_obj = callee_base[-2];
	      TValue mm_fn = n->val;
	      TValue *p;
	      for (p = callee_base + nargs1 - 1u; p > callee_base; p--)
		p[0] = p[-1];
	      callee_base[0] = orig_obj;
	      callee_base[-2] = mm_fn;
	      nargs1++;
	      if (is_tail) {
		SJ_MUSTTAIL return sj_cvm_callt_do(
		  L, (const TValue *)callee_base, dispatch, link_pc, old_base, nargs1);
	      }
	      SJ_MUSTTAIL return sj_cvm_enter_func(
		L, sj_base_kbase(old_base), dispatch, link_pc, callee_base, nargs1);
	    }
	    break;
	  }
	  n = nextnode(n);
	} while (n != NULL);
      }
    }
  }

  /* Generic C lj_meta_call fallback (lj_err_optype_call expects link_pc in
  ** cframe_pc even when link_pc is delta|FRAME_CP or delta|FRAME_PCALL!). */
  {
    ptrdiff_t callee_ofs = callee_base - old_base;
    TValue *arg_top = callee_base + (nargs1 - 1u);
    TValue *min_top = (tvisfunc(old_base - 2) && isluafunc(funcV(old_base - 2)))
		      ? (old_base + funcproto(funcV(old_base - 2))->framesize)
		      : old_base;
    L->base = old_base;
    L->top = (arg_top > min_top) ? arg_top : min_top;
    if (L->cframe)
      setcframe_pc(cframe_raw(L->cframe), link_pc);
    if (LJ_UNLIKELY(arg_top >= tvref(L->maxstack))) {
      lj_state_growstack1(L);
      callee_base = L->base + callee_ofs;
    }
    lj_meta_call(L, callee_base - 2, callee_base + nargs1 - 1u);
    old_base = L->base;
    callee_base = old_base + callee_ofs;
    nargs1++;
    if (is_tail) {
      SJ_MUSTTAIL return sj_cvm_callt_do(
	L, (const TValue *)callee_base, dispatch, link_pc, old_base, nargs1);
    }
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, sj_base_kbase(old_base), dispatch, link_pc, callee_base, nargs1);
  }
}

/* Note: ra_base is passed in 2nd arg (ra_base_as_kbase) so signature is sj_cvm_fn! */
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_callt_do(
  lua_State *L, const TValue *ra_base_as_kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  global_State *g = sj_disp2g(dispatch);
  TValue *ra_base = (TValue *)(uintptr_t)ra_base_as_kbase;
  TValue fn_tv = ra_base[-2];
  GCfunc *fn = funcV(&fn_tv);
  const BCIns *ret_pc;

  /* StarveJIT Lua 5.1 parity: tail-calling a C or fast function MUST preserve
  ** the Lua caller frame on L->stack so debug.getinfo / error levels match! */
  if (!isluafunc(fn)) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, sj_base_kbase(base), dispatch, pc, ra_base, nargs1);
  }

  /* Deep stack (>=32K slots): Lua tail-call depth parity check. */
  if (LJ_UNLIKELY(g->sj_deep_active != 0 && (L->stacksize & ~32767u) != 0 &&
		  L->sj_call_budget <= 0)) {
    ptrdiff_t ra_ofs = (char *)ra_base - (char *)base;
    sj_cvm_save_state(L, base, pc);
    L->top = ra_base + nargs1 - 1u;
    sj_check_tailcall_depth(L);
    base = L->base;
    ra_base = (TValue *)((char *)base + ra_ofs);
    fn_tv = ra_base[-2];
  }

  /* Close caller open upvalues BEFORE collapsing caller frame! */
  if (gcref(L->openupval) != NULL &&
      uvval(gco2uv(gcref(L->openupval))) >= base) {
    ptrdiff_t ra_ofs = (char *)ra_base - (char *)base;
    L->base = base;
    lj_func_closeuv(L, base);
    base = L->base;
    ra_base = (TValue *)((char *)base + ra_ofs);
    fn_tv = ra_base[-2];
  }

  ret_pc = frame_pc(base - 1);
  if (((intptr_t)ret_pc & FRAME_TYPE) != 0) {
    ptrdiff_t vdelta = (intptr_t)ret_pc - FRAME_VARG;
    if ((vdelta & FRAME_TYPEP) == 0) {
      base = (TValue *)((char *)base - vdelta);
      ret_pc = frame_pc(base - 1);
    }
  }

  base[-2] = fn_tv;
  {
    uint32_t i, n = nargs1 - 1u;
    for (i = 0; i < n; i++)
      base[i] = ra_base[i];
  }

  sj_cvm_save_state(L, base, ret_pc);
  sj_tailcall_record(L, base);
  base = L->base;
  SJ_MUSTTAIL return sj_cvm_reenter_func(L, NULL, dispatch, NULL, base, nargs1);
}

/* -- Return dispatch (shared by BC_RET*, BC_FUNCC*, FF, resume, FF pcall) - */

static SJ_NOINLINE int sj_cvm_return_c_grow(
  lua_State *L, TValue *res_end, uint32_t nres1, uint32_t want1)
{
  void *cf = cframe_raw(L->cframe);
  L->top = res_end;
  cframe_multres(cf) = nres1;
  lj_state_growstack(L, (int)want1);
  res_end = L->top;
  nres1 = cframe_multres(cf);
  while (nres1 < want1) {
    setnilV(res_end - 2);
    res_end++;
    nres1++;
  }
  L->top = res_end - 2;
  L->cframe = cframe_prev(cf);
  sj_disp2g(G2GG(G(L))->dispatch)->vmstate = ~LJ_VMST_C;
  return 0;
}

SJ_HIDDEN SJ_CVM_CC int sj_cvm_dispatch_return(
  lua_State *L, const TValue *ra_ofs_as_kbase, ASMFunction *dispatch,
  const BCIns *ret_pc, TValue *base, uint32_t nres1)
{
  ptrdiff_t ra_ofs = (intptr_t)ra_ofs_as_kbase;
  void *cf;

  if (LJ_UNLIKELY(nres1 == 0))
    return LUA_YIELD;

  for (;;) {
    intptr_t ft;
    sj_cvm_tc_prune(L, base);
    cf = cframe_raw(L->cframe);
    cframe_multres(cf) = nres1;
    ft = (intptr_t)ret_pc;
    SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc);

    if (LJ_LIKELY((ft & FRAME_TYPE) == FRAME_LUA)) {
      TValue *src = (TValue *)((char *)base + ra_ofs);
      TValue *dst = base - 2;
      uint32_t i, n = nres1 - 1u;
      uint32_t call_ins = ret_pc[-1];
      uint32_t want1 = SJ_RB(call_ins);
      TValue *caller_base;
      for (i = 0; i < n; i++)
	dst[i] = src[i];
      for (; n + 1u < want1; n++)
	setnilV(&dst[n]);
      caller_base = base - (2 + SJ_RA(call_ins));
      SJ_DISPATCH_NEXT(L, sj_lua_base_kbase(caller_base), dispatch, ret_pc, caller_base);
    }

    if (((ft - FRAME_VARG) & FRAME_TYPEP) == 0) {
      ptrdiff_t vdelta = ft - FRAME_VARG;
      base = (TValue *)((char *)base - vdelta);
      ra_ofs += vdelta;
      ret_pc = frame_pc(base - 1);
      continue;
    }

    if (((ft ^ FRAME_C) & FRAME_TYPE) == 0) {
      global_State *g = sj_disp2g(dispatch);
      ptrdiff_t delta = ft & ~(intptr_t)FRAME_TYPEP;
      TValue *prev_base = (TValue *)((char *)base - delta);
      TValue *src = (TValue *)((char *)base + ra_ofs);
      TValue *cur = base;
      uint32_t i, n = nres1 - 1u;
      int32_t want_nres1 = cframe_nres(cf);

      for (i = 0; i < n; i++) {
	cur[-2] = src[i];
	cur++;
      }
      L->base = prev_base;

      if (want_nres1 != (int32_t)nres1) {
	if ((uint32_t)want_nres1 > nres1) {
	  uint32_t uwant = (uint32_t)want_nres1;
	  while (nres1 < uwant) {
	    if (LJ_UNLIKELY(cur > tvref(L->maxstack)))
	      return sj_cvm_return_c_grow(L, cur, nres1, uwant);
	    setnilV(cur - 2);
	    cur++;
	    nres1++;
	  }
	} else if (want_nres1 != 0) {
	  cur += (want_nres1 - (int32_t)nres1);
	}
      }
      L->top = cur - 2;
      L->cframe = cframe_prev(cf);
      g->vmstate = ~LJ_VMST_C;
      return 0;
    }

    if ((ft & FRAME_P) != 0) {
      ptrdiff_t delta = ft & ~(intptr_t)FRAME_TYPEP;
      TValue *caller_base = (TValue *)((char *)base - delta);
      ret_pc = frame_pc(caller_base - 1);
      ra_ofs = ra_ofs + delta - (ptrdiff_t)sizeof(TValue);
      base = caller_base;
      setboolV((TValue *)((char *)base + ra_ofs), 1);
      nres1++;
      continue;
    }

    {
      ptrdiff_t delta = ft & ~(intptr_t)FRAME_TYPEP;
      TValue *mm_base = base;
      TValue *caller_base = (TValue *)((char *)mm_base - delta);
      TValue *rc_res = (TValue *)((char *)mm_base + ra_ofs);
      const BCIns *cont_pc = frame_contpc(mm_base - 1);
      uint64_t cont_v = frame_contv(mm_base - 1);

      if (nres1 == 1)
	setnilV(rc_res);

#if LJ_HASFFI
      if (cont_v <= 1u) {
	if (cont_v == LJ_CONT_FFI_CALLBACK) {
	  L->top = rc_res;
	  SJ_MUSTTAIL return sj_cvm_cont_ffi_callback(
	    L, NULL, dispatch, cont_pc, caller_base,
	    (uint32_t)(mm_base - caller_base));
	}
	{
	  uint32_t tc_nargs1 = (uint32_t)(mm_base - caller_base) - 3u;
	  TValue *prev_base;
	  const TValue *prev_kb;
	  if (((intptr_t)cont_pc & FRAME_TYPE) == FRAME_LUA) {
	    prev_base = caller_base - (2 + SJ_RA(cont_pc[-1]));
	    prev_kb = sj_base_kbase(prev_base);
	  } else {
	    prev_base = (TValue *)((char *)caller_base - ((intptr_t)cont_pc & ~(intptr_t)FRAME_TYPEP));
	    prev_kb = NULL;
	  }
	  if (tvisfunc(caller_base - 2)) {
	    SJ_MUSTTAIL return sj_cvm_enter_func(
	      L, prev_kb, dispatch, cont_pc, caller_base, tc_nargs1);
	  }
	  SJ_MUSTTAIL return sj_cvm_vmeta_call(
	    L, (const TValue *)prev_base, dispatch, cont_pc, caller_base, tc_nargs1);
	}
      }
#else
      if (cont_v == LJ_CONT_TAILCALL) {
	uint32_t tc_nargs1 = (uint32_t)(mm_base - caller_base) - 3u;
	TValue *prev_base;
	const TValue *prev_kb;
	if (((intptr_t)cont_pc & FRAME_TYPE) == FRAME_LUA) {
	  prev_base = caller_base - (2 + SJ_RA(cont_pc[-1]));
	  prev_kb = sj_base_kbase(prev_base);
	} else {
	  prev_base = (TValue *)((char *)caller_base - ((intptr_t)cont_pc & ~(intptr_t)FRAME_TYPEP));
	  prev_kb = NULL;
	}
	if (tvisfunc(caller_base - 2)) {
	  SJ_MUSTTAIL return sj_cvm_enter_func(
	    L, prev_kb, dispatch, cont_pc, caller_base, tc_nargs1);
	}
	SJ_MUSTTAIL return sj_cvm_vmeta_call(
	  L, (const TValue *)prev_base, dispatch, cont_pc, caller_base, tc_nargs1);
      }
#endif

      L->top = rc_res;
      {
	sj_cvm_fn cont_fn = (sj_cvm_fn)(uintptr_t)frame_contf(mm_base - 1);
	SJ_MUSTTAIL return cont_fn(
	  L, sj_base_kbase(caller_base), dispatch, cont_pc, caller_base,
	  (uint32_t)(mm_base - caller_base));
      }
    }
  }
}

/* -- Hot Bytecode Handlers: Calls, Varargs & Iterators ------------------- */

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FR2(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *p = &base[SJ_RA(ins)];
  uint32_t n = SJ_RD(ins) + sj_cvm_multres(L);
#pragma clang loop vectorize(disable) unroll(disable)
  while (--n > 0) {
    p[n].u64 = p[n - 1].u64;
    __asm__("" : "+r"(n));
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_CALL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  uint32_t nargs1 = SJ_RC(ins);
  TValue *callee_base = base + ra + 2;
  if (LJ_LIKELY(tvisfunc(callee_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, kbase, dispatch, pc, callee_base, nargs1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, pc, callee_base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_CALLM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  uint32_t nargs1 = SJ_RC(ins) + sj_cvm_multres(L);
  TValue *callee_base = base + ra + 2;
  if (LJ_LIKELY(tvisfunc(callee_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, kbase, dispatch, pc, callee_base, nargs1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, pc, callee_base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_CALLT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *ra_base = base + SJ_RA(ins) + 2;
  uint32_t nargs1 = SJ_RD(ins);
  UNUSED(kbase);
  if (LJ_LIKELY(tvisfunc(ra_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_callt_do(
      L, (const TValue *)ra_base, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, pc, ra_base, nargs1 | SJ_VMETA_ISTAIL_BIT);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_CALLMT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *ra_base = base + SJ_RA(ins) + 2;
  uint32_t nargs1 = SJ_RD(ins) + sj_cvm_multres(L);
  UNUSED(kbase);
  if (LJ_LIKELY(tvisfunc(ra_base - 2))) {
    SJ_MUSTTAIL return sj_cvm_callt_do(
      L, (const TValue *)ra_base, dispatch, pc, base, nargs1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, pc, ra_base, nargs1 | SJ_VMETA_ISTAIL_BIT);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ITERC(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *fb = base + SJ_RA(ins) + 2;
  fb[0] = fb[-4];
  fb[1] = fb[-3];
  fb[-2] = fb[-5];
  if (LJ_LIKELY(tvisfunc(fb - 2))) {
    SJ_MUSTTAIL return sj_cvm_enter_func(
      L, kbase, dispatch, pc, fb, 2 + 1);
  }
  SJ_MUSTTAIL return sj_cvm_vmeta_call(
    L, (const TValue *)base, dispatch, pc, fb, 2 + 1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_hotloop(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  UNUSED(ins);
#if LJ_HASJIT
  {
    GCproto *pt = funcproto(frame_func(base - 1));
    jit_State *J = sj_disp2J(dispatch);
    L->base = base;
    L->top = base + pt->framesize;
    J->L = L;
    setcframe_pc(cframe_raw(L->cframe), pc);
    lj_trace_hot(J, pc);
    base = L->base;
    kbase = sj_base_kbase(base);
  }
#endif
  SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, pc[-1]);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_itern_shaped(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  GCtab *t = tabV(&base[ra - 2]);
  uint32_t asize = t->asize;
  uint32_t idx = base[ra - 1].u32.lo - asize;
  TValue *arr = tvref(t->array);
  uint32_t iterl_ins = *pc++;
  SJShape *sh = (SJShape *)mref(t->node, void);
  uint32_t span = sh->span;
  for (; idx < span; idx++) {
    uint32_t slot = sh->order[idx];
    if (slot != 0xffu && !tvisnil(&arr[slot])) {
      base[ra + 1] = arr[slot];
      base[ra].u64 = (uint64_t)(uintptr_t)sh->keys[slot] | ((uint64_t)LJ_TSTR << 47);
      base[ra - 1].u32.lo = idx + asize + 1u;
      pc += SJ_SD(iterl_ins);
      SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
    }
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static LJ_AINLINE SJ_CVM_CC int sj_cvm_itern_body(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  GCtab *t = tabV(&base[ra - 2]);
  uint32_t idx = base[ra - 1].u32.lo;
  uint32_t asize = t->asize;

  if (idx < asize) {
    TValue *arr = tvref(t->array);
    do {
      if (!tvisnil(&arr[idx])) {
	TValue v = arr[idx];
	uint32_t iterl_ins = *pc++;
	pc += SJ_SD(iterl_ins);
	setnumV(&base[ra], (lua_Number)idx);
	base[ra + 1] = v;
	base[ra - 1].u32.lo = idx + 1u;
	SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
      }
    } while (++idx < asize);
  }

  if (sj_tab_is_shaped(t)) {
    base[ra - 1].u32.lo = idx;
    SJ_MUSTTAIL return sj_cvm_itern_shaped(L, kbase, dispatch, pc, base, ins);
  }

  {
    uint32_t hidx = idx - asize;
    uint32_t hmask = t->hmask;
    if (hidx <= hmask) {
      Node *n = &noderef(t->node)[hidx];
      Node *nend = &noderef(t->node)[hmask];
      do {
	if (!tvisnil(&n->val)) {
	  TValue k = n->key, v = n->val;
	  uint32_t next_idx = (uint32_t)(n - noderef(t->node)) + t->asize + 1u;
	  uint32_t iterl_ins = *pc++;
	  pc += SJ_SD(iterl_ins);
	  base[ra] = k;
	  base[ra + 1] = v;
	  base[ra - 1].u32.lo = next_idx;
	  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
	}
      } while (++n <= nend);
    }
  }
  pc++;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_IITERN_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_cvm_itern_body(L, kbase, dispatch, pc, base, ins);
}

#if LJ_ABI_WIN
SJ_CVM_HOT_SEC SJ_CVM_CC int lj_vm_IITERN_entry_(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{ SJ_MUSTTAIL return sj_vm_IITERN_impl(L, kbase, dispatch, pc, base, ins); }
__asm__(".globl lj_vm_IITERN\n.set lj_vm_IITERN, lj_vm_IITERN_entry_\n");
#else
SJ_CVM_HOT_SEC SJ_CVM_CC int lj_vm_IITERN_entry_(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{ SJ_MUSTTAIL return sj_vm_IITERN_impl(L, kbase, dispatch, pc, base, ins); }
__asm__(".globl lj_vm_IITERN\n.hidden lj_vm_IITERN\n.set lj_vm_IITERN, lj_vm_IITERN_entry_\n");
#endif

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ITERN(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  HotCount *hc = &sj_disp2gg(dispatch)->hotcount[((uintptr_t)pc >> 2) & (HOTCOUNT_SIZE - 1)];
  HotCount old_hc = *hc;
  *hc = (HotCount)(old_hc - HOTCOUNT_LOOP);
  if (LJ_UNLIKELY(old_hc < HOTCOUNT_LOOP)) {
    SJ_MUSTTAIL return sj_cvm_hotloop(L, kbase, dispatch, pc, base, ins);
  }
#endif
  SJ_MUSTTAIL return sj_cvm_itern_body(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ISNEXT(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  cTValue *fv = &base[ra - 3];
  if (LJ_LIKELY(tvisfunc(fv) && funcV(fv)->c.ffid == FF_next &&
		tvistab(&base[ra - 2]) && tvisnil(&base[ra - 1]))) {
    pc += SJ_SD(ins);
    base[ra - 1].u64 = ((uint64_t)(uint32_t)LJ_KEYINDEX << 32);
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  {
    BCIns *ins_p = (BCIns *)(uintptr_t)(pc - 1);
    BCIns *target_p;
    setbc_op(ins_p, BC_JMP);
    pc += SJ_SD(ins);
    target_p = (BCIns *)(uintptr_t)pc;
#if LJ_HASJIT
    if (bc_op(*target_p) != BC_ITERN) {
      jit_State *J = sj_disp2J(dispatch);
      GCtrace *T = traceref(J, bc_d(*target_p));
      BCIns orig = T->startins;
      setbc_op(&orig, BC_ITERC);
      *target_p = orig;
    } else
#endif
    {
      setbc_op(target_p, BC_ITERC);
    }
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_varg_grow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  uint32_t numparams = SJ_RC(ins);
  ptrdiff_t vframe = frame_ftsz(base - 1);
  TValue *tmpr = (TValue *)((char *)&base[numparams] + (2 * (ptrdiff_t)sizeof(TValue) + FRAME_VARG) - vframe);
  ptrdiff_t varg_ofs = (char *)tmpr - (char *)base;
  uint32_t nvarg = (uint32_t)(base - tmpr);
  TValue *dst, *src;
  uint32_t i;

  sj_cvm_save_state(L, base, pc);
  L->top = &base[ra];
  cframe_multres(cframe_raw(L->cframe)) = nvarg + 1u;
  lj_state_growstack(L, (int)nvarg);
  base = L->base;
  dst = L->top;
  src = (TValue *)((char *)base + varg_ofs) - 2;
  for (i = 0; i < nvarg; i++)
    dst[i] = src[i];
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_VARG(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t ra = SJ_RA(ins);
  uint32_t rb = SJ_RB(ins);
  uint32_t numparams = SJ_RC(ins);
  ptrdiff_t vframe = frame_ftsz(base - 1);
  TValue *tmpr = (TValue *)((char *)&base[numparams] + (2 * (ptrdiff_t)sizeof(TValue) + FRAME_VARG) - vframe);
  TValue *dst = &base[ra];

  if (rb != 0) {
    TValue *dst_end = dst + (rb - 1u);
    while (dst < dst_end && tmpr < base) {
      *dst++ = tmpr[-2];
      tmpr++;
    }
    while (dst < dst_end)
      setnilV(dst++);
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }

  if (tmpr >= base) {
    cframe_multres(cframe_raw(L->cframe)) = 1u;
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  {
    uint32_t nvarg = (uint32_t)(base - tmpr);
    cframe_multres(cframe_raw(L->cframe)) = nvarg + 1u;
    if (LJ_UNLIKELY(dst + nvarg > tvref(L->maxstack))) {
      SJ_MUSTTAIL return sj_cvm_varg_grow(L, kbase, dispatch, pc, base, ins);
    }
    while (tmpr < base) {
      *dst++ = tmpr[-2];
      tmpr++;
    }
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* -- Hot Bytecode Handlers: Returns -------------------------------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_retm_closeuv(
  lua_State *L, const TValue *ra_as_kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nres1)
{
  ptrdiff_t ra_ofs = (intptr_t)ra_as_kbase;
  UNUSED(pc);
  L->base = base;
  lj_func_closeuv(L, base);
  base = L->base;
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)ra_ofs, dispatch, frame_pc(base - 1), base, nres1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_RETM(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  uint32_t nres1 = SJ_RD(ins) + sj_cvm_multres(L);
  ptrdiff_t ra_ofs = (ptrdiff_t)SJ_RA(ins) * (ptrdiff_t)sizeof(TValue);
  UNUSED(kbase);
  if (LJ_UNLIKELY(gcref(L->openupval) != NULL &&
		  uvval(gco2uv(gcref(L->openupval))) >= base)) {
    SJ_MUSTTAIL return sj_cvm_retm_closeuv(
      L, (const TValue *)ra_ofs, dispatch, pc, base, nres1);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)ra_ofs, dispatch, frame_pc(base - 1), base, nres1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_RET(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  uint32_t nres1 = SJ_RD(ins);
  uint32_t ra = SJ_RA(ins);
  UNUSED(kbase); UNUSED(pc);
  SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc);
  if (LJ_LIKELY(L->sj_tc_len == 0 && ((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)) {
    TValue *src = &base[ra];
    TValue *dst = base - 2;
    uint32_t i, n = nres1 - 1u;
    uint32_t call_ins = ret_pc[-1];
    uint32_t want1 = SJ_RB(call_ins);
    TValue *caller_base;
    if (LJ_UNLIKELY(want1 == 0))
      cframe_multres(cframe_raw(L->cframe)) = nres1;
#pragma clang loop vectorize(disable) unroll(disable)
    for (i = 0; i < n; i++)
      dst[i] = src[i];
#pragma clang loop vectorize(disable) unroll(disable)
    for (; n + 1u < want1; n++)
      setnilV(&dst[n]);
    caller_base = base - (2 + SJ_RA(call_ins));
    SJ_DISPATCH_NEXT(L, sj_lua_base_kbase(caller_base), dispatch, ret_pc, caller_base);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)((intptr_t)ra * (intptr_t)sizeof(TValue)),
    dispatch, ret_pc, base, nres1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_RET0(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  UNUSED(kbase); UNUSED(pc); UNUSED(ins);
  SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc);
  if (LJ_LIKELY(L->sj_tc_len == 0 && ((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)) {
    uint32_t call_ins = ret_pc[-1];
    uint32_t want1 = SJ_RB(call_ins);
    TValue *caller_base = base - (2 + SJ_RA(call_ins));
    const TValue *caller_kb = sj_lua_base_kbase(caller_base);
    TValue *dst = base - 2;
    uint32_t n;
    SJ_DISPATCH_HOIST_BEGIN(dispatch, ret_pc, next_ins, next_fn);
    if (LJ_UNLIKELY(want1 == 0))
      cframe_multres(cframe_raw(L->cframe)) = 1u;
#pragma clang loop vectorize(disable) unroll(disable)
    for (n = 0; n + 1u < want1; n++)
      setnilV(&dst[n]);
    SJ_DISPATCH_HOIST_END(L, caller_kb, dispatch, ret_pc, caller_base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)0, dispatch, ret_pc, base, 1u);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_RET1(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  const BCIns *ret_pc = frame_pc(base - 1);
  uint32_t ra = SJ_RA(ins);
  UNUSED(kbase); UNUSED(pc);
  SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc);
  if (LJ_LIKELY(L->sj_tc_len == 0 && ((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)) {
    uint32_t call_ins = ret_pc[-1];
    uint32_t want1 = SJ_RB(call_ins);
    TValue res = base[ra];
    TValue *caller_base = base - (2 + SJ_RA(call_ins));
    const TValue *caller_kb = sj_lua_base_kbase(caller_base);
    TValue *dst = base - 2;
    uint32_t n;
    SJ_DISPATCH_HOIST_BEGIN(dispatch, ret_pc, next_ins, next_fn);
    if (LJ_UNLIKELY(want1 == 0))
      cframe_multres(cframe_raw(L->cframe)) = 2u;
    dst[0] = res;
#pragma clang loop vectorize(disable) unroll(disable)
    for (n = 1; n + 1u < want1; n++)
      setnilV(&dst[n]);
    SJ_DISPATCH_HOIST_END(L, caller_kb, dispatch, ret_pc, caller_base, next_ins, next_fn);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)((intptr_t)ra * (intptr_t)sizeof(TValue)),
    dispatch, ret_pc, base, 2u);
}

/* -- Hot Bytecode Handlers: Loops & Branches ----------------------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_for_coerce_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  sj_cvm_save_state(L, base, pc);
  lj_meta_for(L, &base[SJ_RA(ins)]);
  base = L->base;
  SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, pc[-1]);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FORI(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *ra = &base[SJ_RA(ins)];
  if (LJ_LIKELY(tvisnum(&ra[0]) && tvisnum(&ra[1]) && tvisnum(&ra[2]))) {
    double idx = numV(&ra[0]);
    double stop = numV(&ra[1]);
    int asc = ((int64_t)ra[2].u64 > 0);
    setnumV(&ra[3], idx);
    SJ_PC_JUMP_IF(!(asc ? (idx <= stop) : (idx >= stop)), pc, ins);
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_for_coerce_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JFORI(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  TValue *ra = &base[SJ_RA(ins)];
  if (LJ_LIKELY(tvisnum(&ra[0]) && tvisnum(&ra[1]) && tvisnum(&ra[2]))) {
    double idx = numV(&ra[0]);
    double stop = numV(&ra[1]);
    int asc = ((int64_t)ra[2].u64 > 0);
    setnumV(&ra[3], idx);
    pc += SJ_SD(ins);
    if (asc ? (idx <= stop) : (idx >= stop)) {
      uint32_t traceno = SJ_RD(pc[-1]);
      SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, traceno);
    }
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }
  SJ_MUSTTAIL return sj_cvm_for_coerce_slow(L, kbase, dispatch, pc, base, ins);
#else
  SJ_MUSTTAIL return sj_bc_FORI(L, kbase, dispatch, pc, base, ins);
#endif
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_IFORL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *ra = &base[SJ_RA(ins)];
  const BCIns *taken_pc = pc + SJ_SD(ins);
  uint32_t taken_ins = *taken_pc;
  sj_cvm_fn taken_fn = (sj_cvm_fn)(uintptr_t)dispatch[SJ_OP(taken_ins)];
  uint64_t step_u = ra[2].u64;
  union { uint64_t u; double d; } step_v;
  double idx, stop;
  step_v.u = step_u;
  idx = numV(&ra[0]) + step_v.d;
  stop = numV(&ra[1]);
  setnumV(&ra[0], idx);
  setnumV(&ra[3], idx);
  if (LJ_LIKELY((int64_t)step_u > 0)) {
    if (LJ_LIKELY(idx <= stop)) {
      SJ_MUSTTAIL return taken_fn(L, kbase, dispatch, taken_pc + 1, base, taken_ins);
    }
  } else {
    if (LJ_LIKELY(idx >= stop)) {
      SJ_MUSTTAIL return taken_fn(L, kbase, dispatch, taken_pc + 1, base, taken_ins);
    }
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FORL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  HotCount *hc = &sj_disp2gg(dispatch)->hotcount[((uintptr_t)pc >> 2) & (HOTCOUNT_SIZE - 1)];
  HotCount old_hc = *hc;
  *hc = (HotCount)(old_hc - HOTCOUNT_LOOP);
  if (LJ_UNLIKELY(old_hc < HOTCOUNT_LOOP)) {
    SJ_MUSTTAIL return sj_cvm_hotloop(L, kbase, dispatch, pc, base, ins);
  }
#endif
  SJ_MUSTTAIL return sj_bc_IFORL(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JFORL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  TValue *ra = &base[SJ_RA(ins)];
  double idx = numV(&ra[0]) + numV(&ra[2]);
  double stop = numV(&ra[1]);
  int asc = ((int64_t)ra[2].u64 > 0);
  setnumV(&ra[0], idx);
  setnumV(&ra[3], idx);
  if (asc ? (idx <= stop) : (idx >= stop)) {
    SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, SJ_RD(ins));
  }
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_IITERL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  TValue *ra = &base[SJ_RA(ins)];
  TValue v = ra[0];
  if (!tvisnil(&v)) {
    ra[-1] = v;
    pc += SJ_SD(ins);
    SJ_PC_NOSELECT(pc);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ITERL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  HotCount *hc = &sj_disp2gg(dispatch)->hotcount[((uintptr_t)pc >> 2) & (HOTCOUNT_SIZE - 1)];
  HotCount old_hc = *hc;
  *hc = (HotCount)(old_hc - HOTCOUNT_LOOP);
  if (LJ_UNLIKELY(old_hc < HOTCOUNT_LOOP)) {
    SJ_MUSTTAIL return sj_cvm_hotloop(L, kbase, dispatch, pc, base, ins);
  }
#endif
  SJ_MUSTTAIL return sj_bc_IITERL(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JITERL(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  TValue *ra = &base[SJ_RA(ins)];
  TValue v = ra[0];
  if (!tvisnil(&v)) {
    ra[-1] = v;
    SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, SJ_RD(ins));
  }
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_ILOOP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  UNUSED(ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_LOOP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  HotCount *hc = &sj_disp2gg(dispatch)->hotcount[((uintptr_t)pc >> 2) & (HOTCOUNT_SIZE - 1)];
  HotCount old_hc = *hc;
  *hc = (HotCount)(old_hc - HOTCOUNT_LOOP);
  if (LJ_UNLIKELY(old_hc < HOTCOUNT_LOOP)) {
    SJ_MUSTTAIL return sj_cvm_hotloop(L, kbase, dispatch, pc, base, ins);
  }
#endif
  UNUSED(ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JLOOP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, SJ_RD(ins));
#else
  UNUSED(ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
#endif
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JMP(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  pc += SJ_SD(ins);
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

/* -- Function Headers (BC_FUNCF .. BC_FUNCCW) ---------------------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_growstack_f(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  UNUSED(kbase);
  L->base = base;
  L->top = base + (nargs1 - 1u);
  setcframe_pc(cframe_raw(L->cframe), pc + 1);
  lj_state_growstack(L, pt->framesize);
  base = L->base;
  nargs1 = (uint32_t)(L->top - base) + 1u;
  SJ_MUSTTAIL return sj_cvm_reenter_func(L, NULL, dispatch, NULL, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_growstack_v(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *orig_base, uint32_t nargs1)
{
  uint32_t framesize = SJ_RA(pc[-1]);
  UNUSED(kbase);
  L->base = orig_base;
  L->top = orig_base + (nargs1 - 1u);
  setcframe_pc(cframe_raw(L->cframe), pc + 1);
  lj_state_growstack(L, (int)framesize);
  orig_base = L->base;
  nargs1 = (uint32_t)(L->top - orig_base) + 1u;
  SJ_MUSTTAIL return sj_cvm_reenter_func(L, NULL, dispatch, NULL, orig_base, nargs1);
}

#define SJ_HOTCALL_FLAG	0x80000000u

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_hotcall_or_hook(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t packed_nargs)
{
  int is_hot = (packed_nargs & SJ_HOTCALL_FLAG) != 0;
  uint32_t nargs1 = packed_nargs & ~SJ_HOTCALL_FLAG;
  const BCIns *call_pc = pc;
  ASMFunction target;
  setcframe_pc(cframe_raw(L->cframe), pc);
#if LJ_HASJIT
  if (is_hot)
    call_pc = (const BCIns *)((uintptr_t)pc | 1u);
#else
  UNUSED(is_hot);
#endif
  L->base = base;
  L->top = base + (nargs1 - 1u);
  target = lj_dispatch_call(L, call_pc);
  setcframe_pc(cframe_raw(L->cframe), NULL);
  base = L->base;
  nargs1 = (uint32_t)(L->top - base) + 1u;
  SJ_MUSTTAIL return ((sj_cvm_fn)(uintptr_t)target)(
    L, kbase, dispatch, pc, base, nargs1);
}

#if defined(STARVEJIT) && !LJ_DUALNUM
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_mjit_compile_and_enter(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  void *entry;
  UNUSED(ins);
  sj_cvm_save_state(L, base, pc);
  entry = lj_mjit_compile(L, pt);
  base = L->base;
  kbase = mref(pt->k, const TValue);
  if (entry != NULL) {
    SJ_MUSTTAIL return sj_cvm_enter_mjit_interp(L, kbase, dispatch, pc, base, 0);
  }
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}
#endif

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_IFUNCF(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  uint32_t framesize = SJ_RA(pc[-1]);
  uint32_t numparams;
  if (LJ_UNLIKELY(base + framesize > tvref(L->maxstack))) {
    SJ_MUSTTAIL return sj_cvm_growstack_f(L, kbase, dispatch, pc, base, nargs1);
  }
  kbase = mref(pt->k, const TValue);
  numparams = pt->numparams;
#pragma clang loop vectorize(disable) unroll(disable)
  while (nargs1 <= numparams) {
    setnilV(&base[nargs1 - 1u]);
    nargs1++;
  }
#if defined(STARVEJIT) && !LJ_DUALNUM
  {
    global_State *g = sj_disp2g(dispatch);
    if (g->sj_mjit_active) {
      if (pt->sj_mjit_entry != NULL) {
	SJ_MUSTTAIL return sj_cvm_enter_mjit_interp(L, kbase, dispatch, pc, base, 0);
      }
      if ((pt->sj_mjit_flags & 7u) == 0) {
	uint16_t calls = (uint16_t)(pt->sj_mjit_calls + 1u);
	pt->sj_mjit_calls = calls;
	if (LJ_UNLIKELY(calls >= g->sj_mjit_hotfunc)) {
	  SJ_MUSTTAIL return sj_cvm_mjit_compile_and_enter(L, kbase, dispatch, pc, base, 0);
	}
      }
    }
  }
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FUNCF(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
#if defined(STARVEJIT) && !LJ_DUALNUM
  if (sj_disp2g(dispatch)->sj_mjit_active) {
    SJ_MUSTTAIL return sj_bc_IFUNCF(L, kbase, dispatch, pc, base, nargs1);
  }
#endif
#if LJ_HASJIT
  {
    HotCount *hc = &sj_disp2gg(dispatch)->hotcount[((uintptr_t)pc >> 2) & (HOTCOUNT_SIZE - 1)];
    HotCount old_hc = *hc;
    *hc = (HotCount)(old_hc - HOTCOUNT_CALL);
    if (LJ_UNLIKELY(old_hc < HOTCOUNT_CALL)) {
      SJ_MUSTTAIL return sj_cvm_hotcall_or_hook(
	L, kbase, dispatch, pc, base, nargs1 | SJ_HOTCALL_FLAG);
    }
  }
#endif
  SJ_MUSTTAIL return sj_bc_IFUNCF(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JFUNCF(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
#if LJ_HASJIT
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  uint32_t func_ins = pc[-1];
  uint32_t framesize = SJ_RA(func_ins);
  uint32_t numparams;
  if (LJ_UNLIKELY(base + framesize > tvref(L->maxstack))) {
    SJ_MUSTTAIL return sj_cvm_growstack_f(L, kbase, dispatch, pc, base, nargs1);
  }
  kbase = mref(pt->k, const TValue);
  numparams = pt->numparams;
#pragma clang loop vectorize(disable) unroll(disable)
  while (nargs1 <= numparams) {
    setnilV(&base[nargs1 - 1u]);
    nargs1++;
  }
  SJ_MUSTTAIL return sj_cvm_enter_trace(L, kbase, dispatch, pc, base, SJ_RD(func_ins));
#else
  SJ_MUSTTAIL return sj_bc_IFUNCF(L, kbase, dispatch, pc, base, nargs1);
#endif
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_ifuncv_argtab(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  UNUSED(ins);
  sj_cvm_save_state(L, base, pc);
  lj_tab_new_arg(L);
  base = L->base;
  kbase = mref(pt->k, const TValue);
#if defined(STARVEJIT) && !LJ_DUALNUM
  {
    global_State *g = sj_disp2g(dispatch);
    if (g->sj_mjit_active) {
      if (pt->sj_mjit_entry != NULL) {
	SJ_MUSTTAIL return sj_cvm_enter_mjit_interp(L, kbase, dispatch, pc, base, 0);
      }
      if ((pt->sj_mjit_flags & 7u) == 0) {
	uint16_t calls = (uint16_t)(pt->sj_mjit_calls + 1u);
	pt->sj_mjit_calls = calls;
	if (LJ_UNLIKELY(calls >= g->sj_mjit_hotfunc)) {
	  SJ_MUSTTAIL return sj_cvm_mjit_compile_and_enter(L, kbase, dispatch, pc, base, 0);
	}
      }
    }
  }
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_IFUNCV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  uint32_t framesize = SJ_RA(pc[-1]);
  ptrdiff_t vdelta = (ptrdiff_t)(nargs1 * sizeof(TValue)) + FRAME_VARG + (ptrdiff_t)sizeof(TValue);
  TValue *new_base = base + nargs1 + 1u;
  uint32_t numparams;

  if (LJ_UNLIKELY(new_base + framesize > tvref(L->maxstack))) {
    SJ_MUSTTAIL return sj_cvm_growstack_v(L, kbase, dispatch, pc, base, nargs1);
  }
  new_base[-2] = base[-2];
  setframe_ftsz(new_base - 1, vdelta);

  numparams = pt->numparams;
  if (numparams != 0) {
    TValue *src = base;
    TValue *dst = new_base;
    while (numparams > 0 && src < new_base - 2) {
      *dst++ = *src;
      setnilV(src++);
      numparams--;
    }
    while (numparams > 0) {
      setnilV(dst++);
      numparams--;
    }
  }
  base = new_base;

  if (pt->sj_flags != 0) {
    if ((pt->sj_flags & SJ_PROTO_NEEDSARG) != 0) {
      SJ_MUSTTAIL return sj_cvm_ifuncv_argtab(L, kbase, dispatch, pc, base, 0);
    }
    setnilV(&base[pt->numparams]);
  }

  kbase = mref(pt->k, const TValue);
#if defined(STARVEJIT) && !LJ_DUALNUM
  {
    global_State *g = sj_disp2g(dispatch);
    if (g->sj_mjit_active) {
      if (pt->sj_mjit_entry != NULL) {
	SJ_MUSTTAIL return sj_cvm_enter_mjit_interp(L, kbase, dispatch, pc, base, 0);
      }
      if ((pt->sj_mjit_flags & 7u) == 0) {
	uint16_t calls = (uint16_t)(pt->sj_mjit_calls + 1u);
	pt->sj_mjit_calls = calls;
	if (LJ_UNLIKELY(calls >= g->sj_mjit_hotfunc)) {
	  SJ_MUSTTAIL return sj_cvm_mjit_compile_and_enter(L, kbase, dispatch, pc, base, 0);
	}
      }
    }
  }
#endif
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FUNCV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_bc_IFUNCV(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_JFUNCV(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_bc_IFUNCV(L, kbase, dispatch, pc, base, nargs1);
}

#define SJ_FUNCC_WRAP_FLAG	0x80000000u

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_funcc_do(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t packed_nargs)
{
  global_State *g = sj_disp2g(dispatch);
  int is_wrap = (packed_nargs & SJ_FUNCC_WRAP_FLAG) != 0;
  uint32_t nargs1 = packed_nargs & ~SJ_FUNCC_WRAP_FLAG;
  GCfuncC *fn = &funcV(base - 2)->c;
  TValue *top = base + (nargs1 - 1u);
  ptrdiff_t base_ofs;
  TValue saved_fn;
  int64_t saved_ftsz;
  int nres;
  ptrdiff_t ra_ofs;
  const BCIns *ret_pc;
  UNUSED(kbase); UNUSED(pc);

  L->base = base;
  L->top = top;
  if (LJ_UNLIKELY(top + LUA_MINSTACK > tvref(L->maxstack))) {
    lj_state_growstack(L, LUA_MINSTACK);
    base = L->base;
    fn = &funcV(base - 2)->c;
  }

  /* Keep the CallInfo equivalent off-stack across C re-entry (STARVEJIT-1GK). */
  base_ofs = savestack(L, base);
  saved_fn = base[-2];
  saved_ftsz = frame_ftsz(base - 1);

  g->vmstate = ~LJ_VMST_C;
  nres = is_wrap
    ? ((int (*)(lua_State *, lua_CFunction))(uintptr_t)g->wrapf)(L, fn->f)
    : fn->f(L);

  base = restorestack(L, base_ofs);
  if (LJ_LIKELY(base == L->base)) {
    base[-2] = saved_fn;
    setframe_ftsz(base - 1, saved_ftsz);
  } else {
    /* lj_meta_tailcall installed a new callable and a FRAME_CONT above it. */
    base = L->base;
  }

  if (LJ_UNLIKELY(nres < 0)) {
    /* lua_yield cleared L->cframe. Resume will use the restored frame link. */
    setgcref(g->cur_L, obj2gco(L));
    setvmstate(g, INTERP);
    return LUA_YIELD;
  }
  ret_pc = frame_pc(base - 1);
  if (LJ_UNLIKELY((g->hookmask & LUA_MASKRET) != 0)) {
    nres = sj_dispatch_creturn(L, nres);
    base = L->base;  /* The return hook may also have moved the stack. */
  }
  setgcref(g->cur_L, obj2gco(L));
  setvmstate(g, INTERP);
  ra_ofs = (char *)L->top - (char *)(base + nres);
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)ra_ofs, dispatch, ret_pc, base, (uint32_t)(nres + 1));
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FUNCC(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_cvm_funcc_do(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_bc_FUNCCW(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_cvm_funcc_do(
    L, kbase, dispatch, pc, base, nargs1 | SJ_FUNCC_WRAP_FLAG);
}

/* -- Special Dispatch Targets (recording, hooks, profiler) --------------- */

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_dispatch_ins_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  UNUSED(kbase); UNUSED(ins);
  L->base = base;
  lj_dispatch_ins(L, pc);
  base = L->base;
  SJ_DISPATCH_STATIC(L, sj_base_kbase(base), dispatch, pc, base, pc[-1]);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_record_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
#if LJ_HASJIT
  global_State *g = sj_disp2g(dispatch);
  uint8_t hm = g->hookmask;
  if (LJ_UNLIKELY((hm & HOOK_VMEVENT) != 0)) {
    SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, ins);
  }
  if (!(hm & HOOK_ACTIVE) && (hm & (LUA_MASKLINE | LUA_MASKCOUNT)))
    g->hookcount--;
  SJ_MUSTTAIL return sj_cvm_dispatch_ins_slow(L, kbase, dispatch, pc, base, ins);
#else
  SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, ins);
#endif
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_rethook_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  if ((g->hookmask & HOOK_ACTIVE) != 0) {
    SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, ins);
  }
  SJ_MUSTTAIL return sj_cvm_dispatch_ins_slow(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_inshook_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  uint8_t hm = g->hookmask;
  if (!(hm & HOOK_ACTIVE) && (hm & (LUA_MASKLINE | LUA_MASKCOUNT))) {
    if (--g->hookcount == 0 || (hm & LUA_MASKLINE) != 0) {
      SJ_MUSTTAIL return sj_cvm_dispatch_ins_slow(L, kbase, dispatch, pc, base, ins);
    }
  }
  SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, ins);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_callhook_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  SJ_MUSTTAIL return sj_cvm_hotcall_or_hook(L, kbase, dispatch, pc, base, nargs1);
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_vm_profhook_slow(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  UNUSED(ins);
#if LJ_HASPROFILE
  L->base = base;
  lj_dispatch_profile(L, pc);
  base = L->base;
  kbase = sj_base_kbase(base);
#endif
  pc--;
  SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
}

static SJ_CVM_HOT_SEC SJ_CVM_CC int sj_vm_profhook_impl(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJ_MUSTTAIL return sj_vm_profhook_slow(L, kbase, dispatch, pc, base, ins);
}

#if LJ_ABI_WIN
#define SJ_EXPORT_HOOK_ALIAS(pub, impl) \
  SJ_CVM_HOT_SEC SJ_CVM_CC int pub##_entry_( \
    lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
    const BCIns *pc, TValue *base, uint32_t ins) \
  { SJ_MUSTTAIL return impl(L, kbase, dispatch, pc, base, ins); } \
  __asm__(".globl " #pub "\n.set " #pub ", " #pub "_entry_\n");
#else
#define SJ_EXPORT_HOOK_ALIAS(pub, impl) \
  SJ_CVM_HOT_SEC SJ_CVM_CC int pub##_entry_( \
    lua_State *L, const TValue *kbase, ASMFunction *dispatch, \
    const BCIns *pc, TValue *base, uint32_t ins) \
  { SJ_MUSTTAIL return impl(L, kbase, dispatch, pc, base, ins); } \
  __asm__(".globl " #pub "\n.hidden " #pub "\n.set " #pub ", " #pub "_entry_\n");
#endif

SJ_EXPORT_HOOK_ALIAS(lj_vm_record,   sj_vm_record_impl)
SJ_EXPORT_HOOK_ALIAS(lj_vm_inshook,  sj_vm_inshook_impl)
SJ_EXPORT_HOOK_ALIAS(lj_vm_rethook,  sj_vm_rethook_impl)
SJ_EXPORT_HOOK_ALIAS(lj_vm_callhook, sj_vm_callhook_impl)
SJ_EXPORT_HOOK_ALIAS(lj_vm_profhook, sj_vm_profhook_impl)

#undef SJ_EXPORT_HOOK_ALIAS
