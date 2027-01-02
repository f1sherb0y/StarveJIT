/*
** StarveJIT CVM Slice 05 — Tier-1.5 MJIT, Tier-2 Trace JIT, JIT C-Call
** (lj_vm_jit_ccall_c) & FFI Bridges.
**
** Key properties:
** 1. lj_vm_jit_ccall_c is 100% pure C with Clang-generated .eh_frame / Win64
**    .pdata (eliminating buildvm_peobj.c's brittle 14-byte prolog lockstep).
** 2. lj_trace_exit runs inside its own protected SJCFrame (sj_cvm_enter_raw),
**    making STARVEJIT-VW (OOM/throw during snapshot restore) impossible by
**    construction on both Linux DWARF and Win64 SEH.
** 3. Tier-1.5 MJIT OSR exit (lj_vm_mjit_osr_exit) restores exact bridge RSP
**    without C-stack leakage and resumes Tier-0 musttail dispatch.
*/

/* External StarveJIT JIT C-call helpers (lj_trace.c / lj_ffrecord.c). */
#if defined(STARVEJIT) && LJ_HASJIT
LJ_FUNCA int32_t sj_jit_ccall(lua_State *L, GCfunc *fn, uint32_t meta,
			      uint32_t type_sig, uint32_t arg_sig);
LJ_FUNCA int32_t sj_jit_ccall_post_slow(lua_State *L, uint32_t meta,
					uint32_t type_sig, int32_t nres,
					TValue *c_base, TValue *saved_top);
LJ_FUNCA void sj_trace_flush_deferred(lua_State *L, int32_t multres);
#endif

/* ======================================================================== */
/* == 1. Pure-C Tier-2 JIT Direct C-Call Trampoline (lj_vm_jit_ccall_c)  == */
/* ======================================================================== */

#if defined(STARVEJIT) && LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT

static LJ_AINLINE uint32_t sj_cvm_tv2irt(TValue tv)
{
  int32_t it = (int32_t)((int64_t)tv.u64 >> 47);
  return ((uint32_t)it <= (uint32_t)LJ_TISNUM) ? (uint32_t)IRT_NUM : (uint32_t)(~it);
}

int32_t lj_vm_jit_ccall_c(lua_State *L, GCfunc *fn, uint32_t meta,
			  uint32_t type_sig, uint32_t arg_sig)
{
  global_State *g = G(L);
  uint32_t nargs = meta & 0xfu;
  uint32_t nwant = (meta >> 4) & 0xfu;
  uint32_t safe_ofs = (meta >> 18) & 0xfffu;
  TValue *jit_base, *c_base, *saved_top;
  int32_t saved_vmstate, nres;
  uint32_t i;

  if (fn->c.ffid != FF_C || g->sj_ccall_depth != 0 ||
      nargs > 4u || (meta & (1u << 16)) != 0 || nwant > 1u)
    return sj_jit_ccall(L, fn, meta, type_sig, arg_sig);

  jit_base = tvref(g->jit_base);
  c_base = jit_base + safe_ofs + 2;
  if (LJ_UNLIKELY(c_base + nargs + LUA_MINSTACK >= tvref(L->maxstack)))
    return sj_jit_ccall(L, fn, meta, type_sig, arg_sig);

  saved_top = L->top;
  saved_vmstate = g->vmstate;

  /* Build valid FRAME_C at c_base[-2..-1]. */
  setfuncV(L, c_base - 2, fn);
  setframe_ftsz(c_base - 1, ((char *)c_base - (char *)jit_base) + FRAME_C);
  g->sj_saved_base = L->base;
  L->base = c_base;
  L->top = c_base + nargs;

  /* Box 0..4 raw arguments from g->sj_ccall_raw[] + arg_sig. */
  for (i = 0; i < nargs; i++) {
    uint32_t at = (arg_sig >> (i * 4u)) & 0xfu;
    uint64_t raw = g->sj_ccall_raw[i];
    if (at == IRT_NUM)
      c_base[i].u64 = raw;
    else if (at <= IRT_TRUE)
      c_base[i].u64 = ~((uint64_t)at << 47);
    else
      c_base[i].u64 = ((~(uint64_t)at) << 47) | raw;
  }

  /* Push depth-0 ccall guard state. */
  g->sj_saved_gc_threshold = g->gc.threshold;
  g->gc.threshold = LJ_MAX_MEM;
  g->sj_saved_stack = tvref(L->stack);
  g->sj_saved_jit_base = jit_base;
  g->sj_active_ccall_fn = fn;
  setgcref(g->sj_active_ccall_L, obj2gco(L));
  g->sj_ccall_force_exit = 0;
  g->sj_in_jit_ccall = 1;
  g->sj_ccall_depth = 1;

  nres = fn->c.f(L);

  /* Post-call safety checks. */
  if (LJ_UNLIKELY(tvref(L->stack) != g->sj_saved_stack ||
		  tvref(g->jit_base) != g->sj_saved_jit_base))
    return sj_jit_ccall_post_slow(L, meta, type_sig, nres, c_base, saved_top);

  if (LJ_UNLIKELY(g->vmstate != saved_vmstate)) {
    g->vmstate = saved_vmstate;
    g->sj_ccall_force_exit = 1;
    return sj_jit_ccall_post_slow(L, meta, type_sig, nres, c_base, saved_top);
  }

  if (LJ_UNLIKELY(g->sj_ccall_force_exit != 0 || g->sj_ccall_need_flush != 0 ||
		  g->sj_ccall_depth != 1))
    return sj_jit_ccall_post_slow(L, meta, type_sig, nres, c_base, saved_top);

  /* Fast-path depth 1 -> 0 pop. */
  g->sj_ccall_depth = 0;
  g->sj_ccall_prev = NULL;
  g->sj_in_jit_ccall = 0;
  g->sj_ccall_force_exit = 0;
  setgcrefnull(g->sj_active_ccall_L);
  g->gc.threshold = g->sj_saved_gc_threshold;
  L->base = g->sj_saved_base;

  if (nwant == 0) {
    L->top = saved_top;
    return 0;
  }

  /* Extract single result and verify expected IRT type. */
  {
    intptr_t avail = L->top - c_base;
    intptr_t clamped = (nres < 0) ? 0 : (intptr_t)nres;
    TValue rtv;
    uint32_t got, exp_t;
    if (clamped > avail)
      clamped = (avail < 0) ? 0 : avail;
    if (clamped == 0)
      setnilV(&rtv);
    else
      rtv = L->top[-clamped];
    got = sj_cvm_tv2irt(rtv);
    exp_t = type_sig & 0xfu;
    if (LJ_LIKELY(got == exp_t)) {
      if (exp_t == IRT_NUM)
	g->sj_ccall_raw[0] = rtv.u64;
      else if (exp_t > IRT_TRUE)
	g->sj_ccall_raw[0] = rtv.u64 & LJ_GCVMASK;
      L->top = saved_top;
      return 0;
    }
    if ((meta & (1u << 17)) != 0 && got == (type_sig >> 28)) {
      L->top = saved_top;
      return 2;
    }
    return sj_jit_ccall_post_slow(L, meta, type_sig, (int32_t)clamped,
				  c_base, saved_top);
  }
}

#endif /* STARVEJIT && LJ_GC64 && LJ_TARGET_X64 && LJ_HASJIT */

/* ======================================================================== */
/* == 2. Tier-1.5 Method JIT Entry, Direct Call & OSR Exit Bridges       == */
/* ======================================================================== */

#if defined(STARVEJIT) && LJ_TARGET_X64 && LJ_GC64 && !LJ_DUALNUM

typedef struct SJMjitSlot {
  uintptr_t saved_rsp;   /* offset 0 */
  uintptr_t osr_ip;      /* offset 8 */
} SJMjitSlot;

typedef struct SJMjitOutcome {
  TValue *base;
  uintptr_t rc_or_pc;    /* resultofs (if !is_osr) or target BCIns* (if is_osr) */
  uint32_t nres1;
  uint32_t is_osr;
} SJMjitOutcome;

SJ_USED static SJMjitSlot *sj_cvm_get_mjit_slot(
  lua_State *L, TValue *base, const BCIns *osr_pc)
{
  SJCFrame *cf = (SJCFrame *)cframe_raw(L->cframe);
#ifdef SJ_VERIFIER
  GCproto *pt;
  lj_assertL(tvisfunc(base - 2) && isluafunc(funcV(base - 2)),
	     "lj_vm_mjit_osr_exit: [base - 2] is not GCfuncL");
  pt = funcproto(funcV(base - 2));
  lj_assertL(osr_pc >= proto_bc(pt) && osr_pc < proto_bc(pt) + pt->sizebc,
	     "lj_vm_mjit_osr_exit: osr_pc outside active GCproto");
  SJ_CVM_VERIFY_FRAME_LINK(L, base, frame_pc(base - 1));
#else
  UNUSED(base); UNUSED(osr_pc);
#endif
  return (SJMjitSlot *)cf->mjit_sp;
}

/* Global OSR exit target jumped to directly from MJIT compiled code with:
**   r14 = DISPATCH, r15 = L, rbx = BASE, rax = target const BCIns *pc.
** Restores exact RSP inside sj_cvm_mjit_invoke and resumes Tier-0 dispatch! */
#if LJ_ABI_WIN
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_mjit_osr_exit\n"
  "lj_vm_mjit_osr_exit:\n\t"
  "movq %rax, %r12\n\t"
  "andq $-16, %rsp\n\t"
  "subq $32, %rsp\n\t"
  "movq %r15, %rcx\n\t"
  "movq %rbx, %rdx\n\t"
  "movq %r12, %r8\n\t"
  "callq sj_cvm_get_mjit_slot\n\t"
  "movq 8(%rax), %r8\n\t"
  "movq 0(%rax), %rsp\n\t"
  "movq %r12, %rcx\n\t"
  "movl $1, %edx\n\t"
  "jmpq *%r8\n"
);
#else
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_mjit_osr_exit\n"
  ".hidden lj_vm_mjit_osr_exit\n"
  "lj_vm_mjit_osr_exit:\n\t"
  "movq %rax, %r12\n\t"
  "andq $-16, %rsp\n\t"
  "movq %r15, %rdi\n\t"
  "movq %rbx, %rsi\n\t"
  "movq %r12, %rdx\n\t"
  "callq sj_cvm_get_mjit_slot\n\t"
  "movq 8(%rax), %r8\n\t"
  "movq 0(%rax), %rsp\n\t"
  "movq %r12, %rcx\n\t"
  "movl $1, %edx\n\t"
  "jmpq *%r8\n"
);
#endif

static SJ_NOINLINE void sj_cvm_mjit_invoke(
  lua_State *L, ASMFunction *dispatch, TValue *base,
  uint32_t nargs1, void *entry, SJMjitOutcome *out)
{
  SJCFrame *cf = (SJCFrame *)cframe_raw(L->cframe);
  uintptr_t prev_sp = cf->mjit_sp;
  SJMjitSlot slot;
  cf->mjit_sp = (uintptr_t)&slot;
  L->base = base;

  {
    register ASMFunction *r_disp __asm__("r14") = dispatch;
    register lua_State *r_L __asm__("r15") = L;
    register TValue *r_base __asm__("rbx") = base;
    register uint32_t r_edx __asm__("edx") = nargs1;
    register uintptr_t r_rax __asm__("rax") = (uintptr_t)entry;
    register uintptr_t r_rcx __asm__("rcx") = (uintptr_t)&slot;

    __asm__ volatile(
      "movq %%rsp, 0(%%rcx)\n\t"
      "leaq 2f(%%rip), %%r8\n\t"
      "movq %%r8, 8(%%rcx)\n\t"
      "callq *%%rax\n\t"
      "xorl %%edx, %%edx\n\t"
      "jmp 3f\n\t"
      "2:\n\t"
      "xorl %%eax, %%eax\n\t"
      "3:\n\t"
      : "+a"(r_rax), "+c"(r_rcx), "+d"(r_edx),
	"+b"(r_base), "+r"(r_disp), "+r"(r_L)
      :
      : "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13",
	"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
	"xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
	"memory", "cc"
    );

    out->base = r_base;
    out->rc_or_pc = r_rcx;
    out->nres1 = (uint32_t)r_rax;
    out->is_osr = r_edx;
  }

  cf->mjit_sp = prev_sp;
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_enter_mjit_interp(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  GCproto *pt = (GCproto *)((char *)(pc - 1) - (int)sizeof(GCproto));
  SJMjitOutcome out;
  UNUSED(ins);

  if (LJ_UNLIKELY(g->sj_mjit_cdepth >= 64u) || pt->sj_mjit_entry == NULL) {
    SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base);
  }

  sj_cvm_mjit_invoke(L, dispatch, base, (uint32_t)pt->numparams + 1u,
		     pt->sj_mjit_entry, &out);
  setgcref(g->cur_L, obj2gco(L));

  if (out.is_osr) {
    const BCIns *osr_pc = (const BCIns *)out.rc_or_pc;
    L->base = out.base;
    if (L->cframe)
      setcframe_pc(cframe_raw(L->cframe), NULL);
    setvmstate(g, INTERP);
    SJ_DISPATCH_NEXT(L, sj_base_kbase(out.base), dispatch, osr_pc, out.base);
  }

  /* Normal MJIT return: restore L->base to caller_base before BC_RET writes! */
  {
    const BCIns *ret_pc = frame_pc(out.base - 1);
    if (((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA)
      L->base = out.base - (2 + SJ_RA(ret_pc[-1]));
    else
      L->base = out.base;
    SJ_MUSTTAIL return sj_cvm_dispatch_return(
      L, (const TValue *)out.rc_or_pc, dispatch, ret_pc, out.base, out.nres1);
  }
}

typedef struct SJMjitDirectCtx {
  void *entry;
  uint32_t nargs1;
} SJMjitDirectCtx;

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_mjit_direct_body(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJMjitDirectCtx *dctx = (SJMjitDirectCtx *)(uintptr_t)kbase;
  global_State *g = sj_disp2g(dispatch);
  SJMjitOutcome out;
  UNUSED(pc); UNUSED(ins);

  sj_cvm_mjit_invoke(L, dispatch, base, dctx->nargs1, dctx->entry, &out);
  setgcref(g->cur_L, obj2gco(L));

  if (out.is_osr) {
    const BCIns *osr_pc = (const BCIns *)out.rc_or_pc;
    L->base = out.base;
    if (L->cframe)
      setcframe_pc(cframe_raw(L->cframe), NULL);
    setvmstate(g, INTERP);
    SJ_DISPATCH_NEXT(L, sj_base_kbase(out.base), dispatch, osr_pc, out.base);
  }

  L->base = out.base;
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)out.rc_or_pc, dispatch,
    frame_pc(out.base - 1), out.base, out.nres1);
}

static int sj_mjit_direct_common(lua_State *L, TValue *base, int nres1,
				 void *entry, int is_varg)
{
  SJCFrame cf;
  SJMjitDirectCtx dctx;
  global_State *g = G(L);
  ASMFunction *dispatch = G2GG(g)->dispatch;
  int rc;

  if (!is_varg) {
    setframe_ftsz(base - 1, ((char *)base - (char *)L->base) + FRAME_CP);
    dctx.nargs1 = (uint32_t)(L->top - base) + 1u;
  } else {
    dctx.nargs1 = (uint32_t)funcproto(funcV(base - 2))->numparams + 1u;
  }
  dctx.entry = entry;

  memset(&cf, 0, sizeof(cf));
  cf.errfunc = -1;
  cf.nres = nres1;
  cf.flags = SJ_CF_CATCH_C;
  setgcref(cf.L, obj2gco(L));
  setmref(cf.pc, L);
  cf.prev = L->cframe;
  L->cframe = &cf;

  setgcref(g->cur_L, obj2gco(L));
  setvmstate(g, INTERP);

  rc = sj_cvm_enter_raw(L, (const TValue *)(uintptr_t)&dctx, dispatch,
			NULL, base, 0, sj_cvm_mjit_direct_body, &cf);
  while (SJ_CVM_IS_FF_UNWIND(rc)) {
    /* In-VM pcall caught inside OSR-exited function: resume via lj_vm_pcall style! */
    const BCIns *ret_pc;
    TValue *ebase;
    setgcref(g->cur_L, obj2gco(L));
    setvmstate(g, INTERP);
    ebase = L->base;
    ret_pc = frame_pc(ebase - 1);
    setboolV(ebase - 2, 0);
    copyTV(L, ebase - 1, ebase);
    rc = sj_cvm_enter_raw(
      L, (const TValue *)(intptr_t)(-2 * (intptr_t)sizeof(TValue)),
      dispatch, ret_pc, ebase, 1 + 2, sj_cvm_dispatch_return, &cf);
  }

  g->vmstate = ~LJ_VMST_C;
  if (rc != 0)
    L->cframe = cf.prev;
  return rc;
}

int lj_vm_mjit_direct_call(lua_State *L, TValue *base, int nres1, void *entry)
{
  return sj_mjit_direct_common(L, base, nres1, entry, 0);
}

int lj_vm_mjit_direct_call_varg(lua_State *L, TValue *varg_base, int nres1, void *entry)
{
  return sj_mjit_direct_common(L, varg_base, nres1, entry, 1);
}

#endif /* STARVEJIT && LJ_TARGET_X64 && LJ_GC64 && !LJ_DUALNUM */

/* ======================================================================== */
/* == 3. Tier-2 Trace JIT Entry & Protected Exit Bridges                 == */
/* ======================================================================== */

#if LJ_HASJIT

typedef struct SJTraceSlot {
  uintptr_t saved_rsp;   /* offset 0 */
  uintptr_t resume_ip;   /* offset 8 */
  TValue *out_base;
  const BCIns *out_pc;
  int32_t out_rc;
} SJTraceSlot;

typedef struct SJTraceExitCallCtx {
  jit_State *J;
  ExitState *ex;
  int32_t out_rc;
} SJTraceExitCallCtx;

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_run_trace_exit(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJTraceExitCallCtx *ectx = (SJTraceExitCallCtx *)(uintptr_t)kbase;
  UNUSED(L); UNUSED(dispatch); UNUSED(pc); UNUSED(base); UNUSED(ins);
  ectx->out_rc = lj_trace_exit(ectx->J, ectx->ex);
  return 0;
}

/* Called from lj_vm_exit_handler with 16B-aligned RSP and ExitState on stack.
** Executes lj_trace_exit inside its own protected SJCFrame (STARVEJIT-VW) so
** OOM / stack-overflow throws inside lj_snap_restore NEVER unwind across
** lj_vm_exit_handler or JIT MCode! */
SJ_USED static SJTraceSlot *sj_cvm_trace_exit_c(
  ASMFunction *dispatch, ExitState *ex, uint32_t exitno)
{
  GG_State *gg = sj_disp2gg(dispatch);
  global_State *g = &gg->g;
  jit_State *J = &gg->J;
  SJCFrame *outer_cf = sj_cvm_top_cframe();
  lua_State *L = cframe_L(outer_cf);
  void *orig_cframe = L->cframe;
  SJTraceSlot *slot = (SJTraceSlot *)outer_cf->mjit_sp;
  const BCIns *saved_pc = cframe_pc(outer_cf);
  SJCFrame exit_cf;
  SJTraceExitCallCtx ectx;
  int catch_rc;

  setgcref(g->cur_L, obj2gco(L));

  J->parent = (TraceNo)g->vmstate;
  g->vmstate = ~LJ_VMST_EXIT;
  J->exitno = exitno;
  L->base = tvref(g->jit_base);
  J->L = L;
  setmref(g->jit_base, NULL);

  memset(&exit_cf, 0, sizeof(exit_cf));
  exit_cf.errfunc = 0;
  exit_cf.nres = -2 * LUAI_MAXSTACK * (int)sizeof(TValue);
  exit_cf.flags = SJ_CF_CATCH_C;
  setgcref(exit_cf.L, obj2gco(L));
  setmref(exit_cf.pc, saved_pc);
  exit_cf.prev = orig_cframe;
  L->cframe = &exit_cf;

  ectx.J = J;
  ectx.ex = ex;
  ectx.out_rc = 0;

  catch_rc = sj_cvm_enter_raw(L, (const TValue *)(uintptr_t)&ectx, dispatch,
			      NULL, L->base, 0, sj_cvm_run_trace_exit, &exit_cf);

  setgcref(g->cur_L, obj2gco(L));
  if (catch_rc != 0) {
    /* lj_trace_exit threw an error (e.g. OOM in lj_snap_restore)!
    ** Restore outer_cf on L and return -errcode so sj_cvm_enter_trace
    ** rethrows cleanly from its compiler-unwound C frame! */
    int errcode = SJ_CVM_IS_FF_UNWIND(catch_rc) ? SJ_CVM_FF_ERRCODE(catch_rc) : catch_rc;
    L->cframe = orig_cframe;
    g->vmstate = ~LJ_VMST_C;
    slot->out_rc = -errcode;
    slot->out_base = L->base;
    slot->out_pc = cframe_pc(outer_cf);
    return slot;
  }

  /* Normal exit: propagate restored PC from exit_cf back to outer_cf! */
  {
    const BCIns *new_pc = cframe_pc(&exit_cf);
    void *cur_raw;
    L->cframe = exit_cf.prev;
    cur_raw = cframe_raw(L->cframe);
    setcframe_L(cur_raw, L);
    setcframe_pc(cur_raw, new_pc);
    g->vmstate = ~LJ_VMST_EXIT;
    slot->out_rc = ectx.out_rc;
    slot->out_base = L->base;
    slot->out_pc = new_pc;
    return slot;
  }
}

SJ_USED static SJTraceSlot *sj_cvm_finish_exit_interp(
  ASMFunction *dispatch, int32_t rc, TValue *base, const BCIns *pc)
{
  global_State *g = sj_disp2g(dispatch);
  SJCFrame *cf = sj_cvm_top_cframe();
  lua_State *L = cframe_L(cf);
  SJTraceSlot *slot = (SJTraceSlot *)cf->mjit_sp;
  setgcref(g->cur_L, obj2gco(L));
  slot->out_rc = rc;
  slot->out_base = base;
  slot->out_pc = pc;
  return slot;
}

/* Low-level trace exit stubs jumped to by Tier-2 MCode (lj_asm_x86.h):
** - lj_vm_exit_handler: side-exit stub pushed 2 bytes of exitno as two 8-byte
**   sign-extended imm8 values; builds ExitState below spill[] and calls
**   sj_cvm_trace_exit_c(DISPATCH, &ex, exitno).
** - lj_vm_exit_interp: tail of non-loop trace with eax=rc, rdx=base,
**   RID_LPC=pc (rbx on SysV / rsi on Win64), RID_DISPATCH=dispatch
**   (r14 on SysV / rbx on Win64). */
#if LJ_ABI_WIN
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_exit_handler\n"
  "lj_vm_exit_handler:\n\t"
  "pushq %r13; pushq %r12\n\t"
  "pushq %r11; pushq %r10; pushq %r9; pushq %r8\n\t"
  "pushq %rdi; pushq %rsi; pushq %rbp\n\t"
  "leaq 88(%rsp), %rbp\n\t"
  "pushq %rbp\n\t"
  "pushq %rbx; pushq %rdx; pushq %rcx; pushq %rax\n\t"
  "movzbl -8(%rbp), %eax\n\t"
  "movzbl -16(%rbp), %r8d\n\t"
  "shll $8, %r8d\n\t"
  "orl %eax, %r8d\n\t"
  "movq %r15, -8(%rbp)\n\t"
  "movq %r14, -16(%rbp)\n\t"
  "subq $160, %rsp\n\t"
  "addq $-128, %rbp\n\t"
  "movsd %xmm15, -8(%rbp);   movsd %xmm14, -16(%rbp)\n\t"
  "movsd %xmm13, -24(%rbp);  movsd %xmm12, -32(%rbp)\n\t"
  "movsd %xmm11, -40(%rbp);  movsd %xmm10, -48(%rbp)\n\t"
  "movsd %xmm9,  -56(%rbp);  movsd %xmm8,  -64(%rbp)\n\t"
  "movsd %xmm7,  -72(%rbp);  movsd %xmm6,  -80(%rbp)\n\t"
  "movsd %xmm5,  -88(%rbp);  movsd %xmm4,  -96(%rbp)\n\t"
  "movsd %xmm3,  -104(%rbp); movsd %xmm2,  -112(%rbp)\n\t"
  "movsd %xmm1,  -120(%rbp); movsd %xmm0,  -128(%rbp)\n\t"
  "movq %rbx, %rcx\n\t"        /* CARG1 = DISPATCH (rbx on Win64) */
  "leaq 32(%rsp), %rdx\n\t"    /* CARG2 = &ExitState */
                               /* CARG3 (r8d) = exitno */
  "callq sj_cvm_trace_exit_c\n\t"
  "movq 8(%rax), %rcx\n\t"
  "movq 0(%rax), %rsp\n\t"
  "jmpq *%rcx\n\t"

  ".p2align 4\n"
  ".globl lj_vm_exit_interp\n"
  "lj_vm_exit_interp:\n\t"
  "andq $-16, %rsp\n\t"
  "subq $32, %rsp\n\t"
  "movq %rbx, %rcx\n\t"        /* CARG1 = DISPATCH (rbx on Win64) */
  "movq %rdx, %r8\n\t"         /* CARG3 = BASE (rdx) */
  "movl %eax, %edx\n\t"        /* CARG2 = rc (eax) */
  "movq %rsi, %r9\n\t"         /* CARG4 = PC (RID_LPC = rsi on Win64) */
  "callq sj_cvm_finish_exit_interp\n\t"
  "movq 8(%rax), %rcx\n\t"
  "movq 0(%rax), %rsp\n\t"
  "jmpq *%rcx\n"
);
#else
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_exit_handler\n"
  ".hidden lj_vm_exit_handler\n"
  "lj_vm_exit_handler:\n\t"
  "pushq %r13; pushq %r12\n\t"
  "pushq %r11; pushq %r10; pushq %r9; pushq %r8\n\t"
  "pushq %rdi; pushq %rsi; pushq %rbp\n\t"
  "leaq 88(%rsp), %rbp\n\t"
  "pushq %rbp\n\t"
  "pushq %rbx; pushq %rdx; pushq %rcx; pushq %rax\n\t"
  "movzbl -8(%rbp), %edx\n\t"
  "movzbl -16(%rbp), %eax\n\t"
  "shll $8, %eax\n\t"
  "orl %eax, %edx\n\t"         /* CARG2_3 (edx) = exitno */
  "movq %r15, -8(%rbp)\n\t"
  "movq %r14, -16(%rbp)\n\t"
  "subq $128, %rsp\n\t"
  "addq $-128, %rbp\n\t"
  "movsd %xmm15, -8(%rbp);   movsd %xmm14, -16(%rbp)\n\t"
  "movsd %xmm13, -24(%rbp);  movsd %xmm12, -32(%rbp)\n\t"
  "movsd %xmm11, -40(%rbp);  movsd %xmm10, -48(%rbp)\n\t"
  "movsd %xmm9,  -56(%rbp);  movsd %xmm8,  -64(%rbp)\n\t"
  "movsd %xmm7,  -72(%rbp);  movsd %xmm6,  -80(%rbp)\n\t"
  "movsd %xmm5,  -88(%rbp);  movsd %xmm4,  -96(%rbp)\n\t"
  "movsd %xmm3,  -104(%rbp); movsd %xmm2,  -112(%rbp)\n\t"
  "movsd %xmm1,  -120(%rbp); movsd %xmm0,  -128(%rbp)\n\t"
  "movq %r14, %rdi\n\t"        /* CARG1 = DISPATCH (r14 on SysV) */
  "movq %rsp, %rsi\n\t"        /* CARG2 = &ExitState */
                               /* CARG3 (edx) = exitno */
  "callq sj_cvm_trace_exit_c\n\t"
  "movq 8(%rax), %rcx\n\t"
  "movq 0(%rax), %rsp\n\t"
  "jmpq *%rcx\n\t"

  ".p2align 4\n"
  ".globl lj_vm_exit_interp\n"
  ".hidden lj_vm_exit_interp\n"
  "lj_vm_exit_interp:\n\t"
  "andq $-16, %rsp\n\t"
  "movq %r14, %rdi\n\t"        /* CARG1 = DISPATCH (r14 on SysV) */
  "movl %eax, %esi\n\t"        /* CARG2 = rc (eax) */
                               /* CARG3 (rdx) = BASE (already in rdx!) */
  "movq %rbx, %rcx\n\t"        /* CARG4 = PC (RID_LPC = rbx on SysV) */
  "callq sj_cvm_finish_exit_interp\n\t"
  "movq 8(%rax), %rcx\n\t"
  "movq 0(%rax), %rsp\n\t"
  "jmpq *%rcx\n"
);
#endif

static SJ_NOINLINE void sj_cvm_trace_invoke(
  ASMFunction *dispatch, TValue *base, void *mcode, SJTraceSlot *slot)
{
#if LJ_ABI_WIN
  register ASMFunction *r_disp __asm__("rbx") = dispatch;
#else
  register ASMFunction *r_disp __asm__("r14") = dispatch;
#endif
  register TValue *r_base __asm__("rdx") = base;
  register void *r_mc __asm__("rax") = mcode;
  register SJTraceSlot *r_slot __asm__("rcx") = slot;

  __asm__ volatile(
    "movq %%rsp, 0(%%rcx)\n\t"
    "leaq 2f(%%rip), %%r8\n\t"
    "movq %%r8, 8(%%rcx)\n\t"
    "subq $64, %%rsp\n\t"
    "andq $-16, %%rsp\n\t"
    "jmpq *%%rax\n\t"
    "2:\n\t"
    : "+a"(r_mc), "+c"(r_slot), "+d"(r_base), "+r"(r_disp)
    :
#if LJ_ABI_WIN
    : "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
#else
    : "rbx", "rbp", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r15",
#endif
      "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7",
      "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
      "memory", "cc"
  );
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_enter_trace(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t traceno)
{
  global_State *g = sj_disp2g(dispatch);
  jit_State *J = sj_disp2J(dispatch);
  GCtrace *T = traceref(J, traceno);
  SJCFrame *cf = (SJCFrame *)cframe_raw(L->cframe);
  uintptr_t prev_sp = cf->mjit_sp;
  SJTraceSlot slot;
  BCIns startins;
  int32_t rc, multres;
  UNUSED(kbase); UNUSED(pc);

  T->sj_epoch = J->sj_epoch;
  T->sj_hits++;
  setmref(g->jit_base, base);
  setmref(g->tmpbuf.L, L);

  memset(&slot, 0, sizeof(slot));
  cf->mjit_sp = (uintptr_t)&slot;

  sj_cvm_trace_invoke(dispatch, base, (void *)T->mcode, &slot);

  cf->mjit_sp = prev_sp;
  setgcref(g->cur_L, obj2gco(L));
  rc = slot.out_rc;
  base = slot.out_base;
  pc = slot.out_pc;

  if (LJ_UNLIKELY((uint32_t)rc >= (uint32_t)(-LUA_ERRERR))) {
    lj_err_trace(L, -rc);
  }

#ifdef SJ_VERIFIER
  /* Both exit bridges arrive here. A failed restore has no resumable PC. */
  lj_assertL(tvisfunc(base - 2) &&
	     (isluafunc(funcV(base - 2)) || bc_op(*pc) >= BC_FUNCC),
	     "trace exit: unexpected function at [base - 2]");
  SJ_CVM_VERIFY_FRAME_LINK(L, base, frame_pc(base - 1));
#endif
  multres = rc;
  if (LJ_UNLIKELY(rc == -17)) {
    /* Copy the original instruction before a deferred flush can unpatch
    ** BC_JLOOP and release its trace. The dispatch sentinel is not MULTRES. */
    startins = traceref(J, SJ_RD(*pc))->startins;
    multres = 0;
    if (SJ_OP(startins) == BC_RETM) {
      ptrdiff_t extra = L->top - base - SJ_RA(startins) - SJ_RD(startins);
      multres = extra > 0 ? (int32_t)extra + 1 : 1;
    }
  }
  cframe_multres(cframe_raw(L->cframe)) = (uint32_t)multres;
  L->base = base;
  setmref(g->jit_base, NULL);
  setvmstate(g, INTERP);

#ifdef STARVEJIT
  if (LJ_UNLIKELY(g->sj_ccall_need_flush != 0)) {
    setcframe_pc(cframe_raw(L->cframe), pc);
    sj_trace_flush_deferred(L, multres);
    base = L->base;
  }
#endif

  {
    uint32_t next_ins = *pc++;
    BCOp op;
    if (LJ_UNLIKELY(rc == -17)) {
      SJ_DISPATCH_STATIC(L, sj_base_kbase(base), dispatch, pc, base, startins);
    }
    op = SJ_OP(next_ins);
    if (op >= BC_FUNCF) {
      const TValue *kb = NULL;
      if (op >= BC_FUNCC + 2) {
	const BCIns *ret_pc = frame_pc(base - 1);
	if (((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA) {
	  TValue *below = base - (2 + SJ_RA(ret_pc[-1]));
	  kb = sj_base_kbase(below);
	}
      }
      SJ_MUSTTAIL return ((sj_cvm_fn)(uintptr_t)dispatch[op])(
	L, kb, dispatch, pc, base, (uint32_t)rc);
    }
    SJ_DISPATCH_INS(L, sj_base_kbase(base), dispatch, pc, base, next_ins);
  }
}

#endif /* LJ_HASJIT */

/* ======================================================================== */
/* == 4. FFI Call & Callback Bridges (lj_vm_ffi_call, lj_vm_ffi_callback)== */
/* ======================================================================== */

#if LJ_HASFFI

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_cont_ffi_callback(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs)
{
  global_State *g = sj_disp2g(dispatch);
  CTState *cts = ctype_ctsG(g);
  TValue *rc_res = L->top;
  TValue *mm_base = base + mm_ofs;
  UNUSED(kbase); UNUSED(pc);
  cts->L = L;
  L->base = base;
  L->top = mm_base;
  lj_ccallback_leave(cts, rc_res);
  return 0;
}

static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_ffi_cb_start(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1)
{
  UNUSED(kbase); UNUSED(pc);
  SJ_MUSTTAIL return sj_cvm_reenter_func(
    L, NULL, dispatch, NULL, base, nargs1);
}

SJ_USED static uint64_t sj_cvm_ffi_callback_c(
  global_State *g, uint32_t slot, const uint64_t *gprs,
  const double *fprs, void *stack_ptr, double *out_fpr0)
{
  CTState *cts = ctype_ctsG(g);
  ASMFunction *dispatch = G2GG(g)->dispatch;
  SJCFrame cf;
  lua_State *L;
  TValue *base;
  uint32_t nargs1, i;
  int rc;

  cts->cb.slot = slot;
  for (i = 0; i < CCALL_NARG_GPR; i++)
    cts->cb.gpr[i] = (GPRArg)gprs[i];
  for (i = 0; i < CCALL_NARG_FPR; i++)
    cts->cb.fpr[i].d = fprs[i];
  cts->cb.stack = stack_ptr;

  memset(&cf, 0, sizeof(cf));
  setmref(cf.pc, cts);
  L = lj_ccallback_enter(cts, &cf);
  setvmstate(g, INTERP);
  base = L->base;
  nargs1 = (uint32_t)(L->top - base) + 1u;

  rc = sj_cvm_enter_raw(L, NULL, dispatch, NULL, base, nargs1,
			sj_cvm_ffi_cb_start, &cf);
  while (SJ_CVM_IS_FF_UNWIND(rc)) {
    const BCIns *ret_pc;
    TValue *ebase;
    setgcref(g->cur_L, obj2gco(L));
    setvmstate(g, INTERP);
    ebase = L->base;
    ret_pc = frame_pc(ebase - 1);
    setboolV(ebase - 2, 0);
    copyTV(L, ebase - 1, ebase);
    rc = sj_cvm_enter_raw(
      L, (const TValue *)(intptr_t)(-2 * (intptr_t)sizeof(TValue)),
      dispatch, ret_pc, ebase, 1 + 2, sj_cvm_dispatch_return, &cf);
  }
  *out_fpr0 = cts->cb.fpr[0].d;
  return (uint64_t)cts->cb.gpr[0];
}

/* Note: callback_mcode_init in lj_ccallback.c already executed `push rbp`,
** placed 16-bit slot in `ax`, placed `global_State *g` in `rbp`, and jumped to
** lj_vm_ffi_callback (so entry_rsp % 16 == 0, [entry_rsp] == saved_rbp,
** [entry_rsp+8] == retaddr, [entry_rsp+16 (+32 Win64)] == stack args!). */
#if LJ_ABI_WIN
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_ffi_callback\n"
  ".seh_proc lj_vm_ffi_callback\n"
  "lj_vm_ffi_callback:\n\t"
  ".seh_pushreg %rbp\n\t"
  /* Frame: 32B shadow + 16B stack args 5&6 + 32B gprs[4] + 32B fprs[4] + 16B out_fpr0 = 128B! */
  "subq $128, %rsp\n\t"
  ".seh_stackalloc 128\n\t"
  ".seh_endprologue\n\t"
  "movq %rcx, 48(%rsp)\n\t"
  "movq %rdx, 56(%rsp)\n\t"
  "movq %r8,  64(%rsp)\n\t"
  "movq %r9,  72(%rsp)\n\t"
  "movsd %xmm0, 80(%rsp)\n\t"
  "movsd %xmm1, 88(%rsp)\n\t"
  "movsd %xmm2, 96(%rsp)\n\t"
  "movsd %xmm3, 104(%rsp)\n\t"
  "movq %rbp, %rcx\n\t"               /* arg1: g */
  "movzwl %ax, %edx\n\t"              /* arg2: slot */
  "leaq 48(%rsp), %r8\n\t"            /* arg3: gprs */
  "leaq 80(%rsp), %r9\n\t"            /* arg4: fprs */
  "leaq 176(%rsp), %rax\n\t"          /* entry_rsp(128) + saved_rbp(8) + retaddr(8) + shadow(32) = 176 */
  "movq %rax, 32(%rsp)\n\t"           /* arg5: stack_ptr */
  "leaq 112(%rsp), %rax\n\t"
  "movq %rax, 40(%rsp)\n\t"           /* arg6: &out_fpr0 */
  "callq sj_cvm_ffi_callback_c\n\t"
  "movsd 112(%rsp), %xmm0\n\t"
  "addq $128, %rsp\n\t"
  "popq %rbp\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);
#else
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_ffi_callback\n"
  ".hidden lj_vm_ffi_callback\n"
  "lj_vm_ffi_callback:\n\t"
  ".cfi_startproc\n\t"
  ".cfi_def_cfa_offset 16\n\t"
  ".cfi_offset %rbp, -16\n\t"
  /* Frame: 48B gprs[6] + 64B fprs[8] + 16B out_fpr0 = 128B (entry_rsp % 16 == 0 -> rsp % 16 == 0)! */
  "subq $128, %rsp\n\t"
  ".cfi_def_cfa_offset 144\n\t"
  "movq %rdi, 0(%rsp)\n\t"
  "movq %rsi, 8(%rsp)\n\t"
  "movq %rdx, 16(%rsp)\n\t"
  "movq %rcx, 24(%rsp)\n\t"
  "movq %r8,  32(%rsp)\n\t"
  "movq %r9,  40(%rsp)\n\t"
  "movsd %xmm0, 48(%rsp)\n\t"
  "movsd %xmm1, 56(%rsp)\n\t"
  "movsd %xmm2, 64(%rsp)\n\t"
  "movsd %xmm3, 72(%rsp)\n\t"
  "movsd %xmm4, 80(%rsp)\n\t"
  "movsd %xmm5, 88(%rsp)\n\t"
  "movsd %xmm6, 96(%rsp)\n\t"
  "movsd %xmm7, 104(%rsp)\n\t"
  "movq %rbp, %rdi\n\t"               /* arg1: g */
  "movzwl %ax, %esi\n\t"              /* arg2: slot */
  "leaq 0(%rsp), %rdx\n\t"            /* arg3: gprs */
  "leaq 48(%rsp), %rcx\n\t"           /* arg4: fprs */
  "leaq 144(%rsp), %r8\n\t"           /* arg5: stack_ptr = entry_rsp(128) + saved_rbp(8) + retaddr(8) */
  "leaq 112(%rsp), %r9\n\t"           /* arg6: &out_fpr0 */
  "callq sj_cvm_ffi_callback_c\n\t"
  "movsd 112(%rsp), %xmm0\n\t"
  "addq $128, %rsp\n\t"
  ".cfi_def_cfa_offset 16\n\t"
  "popq %rbp\n\t"
  ".cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n"
);
#endif

/* Compile-time layout assertions for CCallState (lj_ccall.h). */
LJ_STATIC_ASSERT(offsetof(CCallState, func) == 0);
LJ_STATIC_ASSERT(offsetof(CCallState, spadj) == 8);
LJ_STATIC_ASSERT(offsetof(CCallState, nsp) == 12);
LJ_STATIC_ASSERT(offsetof(CCallState, nfpr) == 15);
LJ_STATIC_ASSERT(offsetof(CCallState, fpr) == 16);
#if LJ_ABI_WIN
LJ_STATIC_ASSERT(offsetof(CCallState, gpr) == 80);
LJ_STATIC_ASSERT(offsetof(CCallState, stack) == 112);
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_ffi_call\n"
  ".seh_proc lj_vm_ffi_call\n"
  "lj_vm_ffi_call:\n\t"
  "pushq %rbp\n\t"
  ".seh_pushreg %rbp\n\t"
  "pushq %rbx\n\t"
  ".seh_pushreg %rbx\n\t"
  "movq %rsp, %rbp\n\t"
  ".seh_setframe %rbp, 0\n\t"
  ".seh_endprologue\n\t"
  "movq %rcx, %rbx\n\t"
  "movl 8(%rbx), %eax\n\t"
  "subq %rax, %rsp\n\t"
  "movzbl 12(%rbx), %ecx\n\t"
  "subl $8, %ecx\n\t"
  "js 2f\n\t"
  "1:\n\t"
  "movq 112(%rbx,%rcx), %rax\n\t"
  "movq %rax, 32(%rsp,%rcx)\n\t"
  "subl $8, %ecx\n\t"
  "jns 1b\n\t"
  "2:\n\t"
  "movzbl 15(%rbx), %eax\n\t"
  "movq 80(%rbx), %rcx\n\t"
  "movq 88(%rbx), %rdx\n\t"
  "movq 96(%rbx), %r8\n\t"
  "movq 104(%rbx), %r9\n\t"
  "testl %eax, %eax\n\t"
  "jz 5f\n\t"
  "movaps 16(%rbx), %xmm0\n\t"
  "movaps 32(%rbx), %xmm1\n\t"
  "movaps 48(%rbx), %xmm2\n\t"
  "movaps 64(%rbx), %xmm3\n\t"
  "5:\n\t"
  "callq *0(%rbx)\n\t"
  "movq %rax, 80(%rbx)\n\t"
  "movaps %xmm0, 16(%rbx)\n\t"
  "movq %rbp, %rsp\n\t"
  "popq %rbx\n\t"
  "popq %rbp\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);
#else
LJ_STATIC_ASSERT(offsetof(CCallState, gpr) == 144);
LJ_STATIC_ASSERT(offsetof(CCallState, stack) == 192);
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl lj_vm_ffi_call\n"
  ".hidden lj_vm_ffi_call\n"
  "lj_vm_ffi_call:\n\t"
  ".cfi_startproc\n\t"
  "pushq %rbp\n\t"
  ".cfi_def_cfa_offset 16\n\t"
  ".cfi_offset %rbp, -16\n\t"
  "movq %rsp, %rbp\n\t"
  ".cfi_def_cfa_register %rbp\n\t"
  "pushq %rbx\n\t"
  ".cfi_offset %rbx, -24\n\t"
  "movq %rdi, %rbx\n\t"
  "movl 8(%rbx), %eax\n\t"
  "subq %rax, %rsp\n\t"
  "movzbl 12(%rbx), %ecx\n\t"
  "subl $8, %ecx\n\t"
  "js 2f\n\t"
  "1:\n\t"
  "movq 192(%rbx,%rcx), %rax\n\t"
  "movq %rax, 0(%rsp,%rcx)\n\t"
  "subl $8, %ecx\n\t"
  "jns 1b\n\t"
  "2:\n\t"
  "movzbl 15(%rbx), %eax\n\t"
  "movq 144(%rbx), %rdi\n\t"
  "movq 152(%rbx), %rsi\n\t"
  "movq 160(%rbx), %rdx\n\t"
  "movq 168(%rbx), %rcx\n\t"
  "movq 176(%rbx), %r8\n\t"
  "movq 184(%rbx), %r9\n\t"
  "testl %eax, %eax\n\t"
  "jz 5f\n\t"
  "movaps 16(%rbx), %xmm0\n\t"
  "movaps 32(%rbx), %xmm1\n\t"
  "movaps 48(%rbx), %xmm2\n\t"
  "movaps 64(%rbx), %xmm3\n\t"
  "cmpl $4, %eax\n\t"
  "jbe 5f\n\t"
  "movaps 80(%rbx), %xmm4\n\t"
  "movaps 96(%rbx), %xmm5\n\t"
  "movaps 112(%rbx), %xmm6\n\t"
  "movaps 128(%rbx), %xmm7\n\t"
  "5:\n\t"
  "callq *0(%rbx)\n\t"
  "movq %rax, 144(%rbx)\n\t"
  "movq %rdx, 152(%rbx)\n\t"
  "movaps %xmm0, 16(%rbx)\n\t"
  "movaps %xmm1, 32(%rbx)\n\t"
  "movq -8(%rbp), %rbx\n\t"
  "leave\n\t"
  ".cfi_def_cfa %rsp, 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n"
);
#endif

#endif /* LJ_HASFFI */
