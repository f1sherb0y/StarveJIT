/*
** StarveJIT CVM — Protected C-to-VM Entry, Frame Chain & External Unwind Bridge.
**
** Every C -> Lua transition (lj_vm_call, lj_vm_call_api, lj_vm_call_mjit,
** lj_vm_pcall, lj_vm_cpcall, lj_vm_resume) enters through sj_cvm_enter_raw,
** which has 100% Clang-generated .eh_frame (Linux DWARF) and .pdata/.xdata
** (Win64 SEH) unwind metadata covering all SysV & Win64 non-volatile GPRs
** and XMM6..XMM15.
*/

#define sj_cvm_enter_c
#define LUA_CORE

#include "cvm_abi.h"

/* -- Per-thread SJCFrame chain for zero-scan personality lookup ---------- */

#if LJ_ABI_WIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Lock-free TEB-keyed per-thread SJCFrame head table (zero MinGW runtime DLL
** imports, zero TlsAlloc destructor leaks, safe across DLL attach/detach). */
#define SJ_CVM_THR_SLOTS	256u

typedef struct SJCvmThrSlot {
  volatile uintptr_t teb;
  SJCFrame *head;
} SJCvmThrSlot;

static SJCvmThrSlot sj_cvm_thr_map[SJ_CVM_THR_SLOTS];

static LJ_AINLINE uintptr_t sj_cur_teb(void)
{
  uintptr_t teb;
  __asm__("movq %%gs:0x30, %0" : "=r"(teb));
  return teb;
}

static SJCvmThrSlot *sj_thr_slot(uintptr_t teb, int create)
{
  uint32_t h = (uint32_t)((teb >> 12) ^ (teb >> 20)) & (SJ_CVM_THR_SLOTS - 1u);
  uint32_t i;
  /* Pass 1: check the full probe ring for an existing slot owned by `teb`.
  ** Only the owning thread ever inserts or clears its own `teb`, so this scan
  ** is race-free and prevents duplicate TEB entries if an earlier probe slot
  ** was freed by another colliding thread while `teb` still holds a frame. */
  for (i = 0; i < SJ_CVM_THR_SLOTS; i++) {
    SJCvmThrSlot *s = &sj_cvm_thr_map[(h + i) & (SJ_CVM_THR_SLOTS - 1u)];
    if (__atomic_load_n(&s->teb, __ATOMIC_ACQUIRE) == teb)
      return s;
  }
  if (!create)
    return NULL;
  /* Pass 2: `teb` is absent from the entire table; CAS-claim an empty slot. */
  for (i = 0; i < SJ_CVM_THR_SLOTS; i++) {
    SJCvmThrSlot *s = &sj_cvm_thr_map[(h + i) & (SJ_CVM_THR_SLOTS - 1u)];
    if (__atomic_load_n(&s->teb, __ATOMIC_RELAXED) == 0) {
      uintptr_t expected = 0;
      if (__atomic_compare_exchange_n(&s->teb, &expected, teb, 0,
				      __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
	s->head = NULL;
	return s;
      }
    }
  }
  return NULL;
}

static LJ_AINLINE SJCFrame *sj_get_thr_cf(void)
{
  SJCvmThrSlot *s = sj_thr_slot(sj_cur_teb(), 0);
  return s ? s->head : NULL;
}

static LJ_AINLINE void sj_set_thr_cf(SJCFrame *cf)
{
  uintptr_t teb = sj_cur_teb();
  SJCvmThrSlot *s = sj_thr_slot(teb, cf != NULL);
  if (s) {
    s->head = cf;
    if (cf == NULL) {
      __atomic_store_n(&s->teb, 0, __ATOMIC_RELEASE);
    }
  }
}

SJCFrame *sj_cvm_find_cframe_win(uintptr_t establisher_sp)
{
  SJCFrame *c;
  for (c = sj_get_thr_cf(); c != NULL; c = c->thr_prev) {
    if (c->uw_sp == establisher_sp)
      return c;
  }
  return NULL;
}

#else

static __thread SJCFrame *sj_cvm_thr_head = NULL;

static LJ_AINLINE SJCFrame *sj_get_thr_cf(void)
{
  return sj_cvm_thr_head;
}

static LJ_AINLINE void sj_set_thr_cf(SJCFrame *cf)
{
  sj_cvm_thr_head = cf;
}

SJCFrame *sj_cvm_find_cframe_dwarf(uintptr_t cfa)
{
  SJCFrame *c;
  for (c = sj_cvm_thr_head; c != NULL; c = c->thr_prev) {
    if (c->uw_sp == cfa)
      return c;
  }
  return NULL;
}

/* Indirect personality reference for PIC/PIE DWARF .eh_frame. */
__asm__(
  ".section .data.rel.local.DW.ref.lj_err_unwind_dwarf,\"awG\",@progbits,DW.ref.lj_err_unwind_dwarf,comdat\n"
  ".align 8\n"
  ".hidden DW.ref.lj_err_unwind_dwarf\n"
  ".weak DW.ref.lj_err_unwind_dwarf\n"
  ".type DW.ref.lj_err_unwind_dwarf, @object\n"
  ".size DW.ref.lj_err_unwind_dwarf, 8\n"
  "DW.ref.lj_err_unwind_dwarf:\n"
  ".quad lj_err_unwind_dwarf\n"
  ".text\n"
);

#endif

/* -- Protected C -> preserve_none boundary ------------------------------- */

LJ_STATIC_ASSERT(offsetof(SJCFrame, uw_sp) == 40);
LJ_STATIC_ASSERT(offsetof(SJCFrame, eh_ip) == 56);

SJCFrame *sj_cvm_top_cframe(void)
{
  return sj_get_thr_cf();
}

void sj_cvm_push_thr_cf(SJCFrame *cf)
{
  cf->thr_prev = sj_get_thr_cf();
  sj_set_thr_cf(cf);
}

void sj_cvm_pop_thr_cf(SJCFrame *cf)
{
  SJCFrame *cur = sj_get_thr_cf();
  while (cur != NULL) {
    if (cur == cf) {
      sj_set_thr_cf(cf->thr_prev);
      return;
    }
    cur = cur->thr_prev;
  }
}

#if LJ_ABI_WIN
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_cvm_enter_raw\n"
  ".seh_proc sj_cvm_enter_raw\n"
  "sj_cvm_enter_raw:\n\t"
  ".seh_handler lj_err_unwind_win, @except, @unwind\n\t"
  "pushq %rbp\n\t"
  ".seh_pushreg %rbp\n\t"
  "pushq %r15\n\t"
  ".seh_pushreg %r15\n\t"
  "pushq %r14\n\t"
  ".seh_pushreg %r14\n\t"
  "pushq %r13\n\t"
  ".seh_pushreg %r13\n\t"
  "pushq %r12\n\t"
  ".seh_pushreg %r12\n\t"
  "pushq %rsi\n\t"
  ".seh_pushreg %rsi\n\t"
  "pushq %rdi\n\t"
  ".seh_pushreg %rdi\n\t"
  "pushq %rbx\n\t"
  ".seh_pushreg %rbx\n\t"
  "subq $216, %rsp\n\t"
  ".seh_stackalloc 216\n\t"
  "movaps %xmm6,   48(%rsp)\n\t"
  ".seh_savexmm %xmm6, 48\n\t"
  "movaps %xmm7,   64(%rsp)\n\t"
  ".seh_savexmm %xmm7, 64\n\t"
  "movaps %xmm8,   80(%rsp)\n\t"
  ".seh_savexmm %xmm8, 80\n\t"
  "movaps %xmm9,   96(%rsp)\n\t"
  ".seh_savexmm %xmm9, 96\n\t"
  "movaps %xmm10, 112(%rsp)\n\t"
  ".seh_savexmm %xmm10, 112\n\t"
  "movaps %xmm11, 128(%rsp)\n\t"
  ".seh_savexmm %xmm11, 128\n\t"
  "movaps %xmm12, 144(%rsp)\n\t"
  ".seh_savexmm %xmm12, 144\n\t"
  "movaps %xmm13, 160(%rsp)\n\t"
  ".seh_savexmm %xmm13, 160\n\t"
  "movaps %xmm14, 176(%rsp)\n\t"
  ".seh_savexmm %xmm14, 176\n\t"
  "movaps %xmm15, 192(%rsp)\n\t"
  ".seh_savexmm %xmm15, 192\n\t"
  ".seh_endprologue\n\t"
  "movq %rcx, %r12\n\t"
  "movq %rdx, %r13\n\t"
  "movq %r8,  %r14\n\t"
  "movq %r9,  %r15\n\t"
  "movq 344(%rsp), %rbx\n\t"
  "movq %rbx, %rcx\n\t"
  "callq sj_cvm_push_thr_cf\n\t"
  "movq %rsp, 40(%rbx)\n\t"
  "leaq 1f(%rip), %rdx\n\t"
  "movq %rdx, 56(%rbx)\n\t"
  "movq 320(%rsp), %rdi\n\t"
  "movl 328(%rsp), %esi\n\t"
  "movq 336(%rsp), %rax\n\t"
  "callq *%rax\n"
  "1:\n\t"
  "movl %eax, 32(%rsp)\n\t"
  "movq 344(%rsp), %rcx\n\t"
  "callq sj_cvm_pop_thr_cf\n\t"
  "movl 32(%rsp), %eax\n\t"
  "movaps  48(%rsp), %xmm6\n\t"
  "movaps  64(%rsp), %xmm7\n\t"
  "movaps  80(%rsp), %xmm8\n\t"
  "movaps  96(%rsp), %xmm9\n\t"
  "movaps 112(%rsp), %xmm10\n\t"
  "movaps 128(%rsp), %xmm11\n\t"
  "movaps 144(%rsp), %xmm12\n\t"
  "movaps 160(%rsp), %xmm13\n\t"
  "movaps 176(%rsp), %xmm14\n\t"
  "movaps 192(%rsp), %xmm15\n\t"
  ".seh_startepilogue\n\t"
  "addq $216, %rsp\n\t"
  "popq %rbx\n\t"
  "popq %rdi\n\t"
  "popq %rsi\n\t"
  "popq %r12\n\t"
  "popq %r13\n\t"
  "popq %r14\n\t"
  "popq %r15\n\t"
  "popq %rbp\n\t"
  ".seh_endepilogue\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);
#else
__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_cvm_enter_raw\n"
  ".hidden sj_cvm_enter_raw\n"
  ".type sj_cvm_enter_raw, @function\n"
  "sj_cvm_enter_raw:\n\t"
  ".cfi_startproc\n\t"
  ".cfi_personality 0x9b, DW.ref.lj_err_unwind_dwarf\n\t"
  "pushq %rbp\n\t"
  ".cfi_def_cfa_offset 16\n\t"
  ".cfi_offset %rbp, -16\n\t"
  "pushq %r15\n\t"
  ".cfi_def_cfa_offset 24\n\t"
  ".cfi_offset %r15, -24\n\t"
  "pushq %r14\n\t"
  ".cfi_def_cfa_offset 32\n\t"
  ".cfi_offset %r14, -32\n\t"
  "pushq %r13\n\t"
  ".cfi_def_cfa_offset 40\n\t"
  ".cfi_offset %r13, -40\n\t"
  "pushq %r12\n\t"
  ".cfi_def_cfa_offset 48\n\t"
  ".cfi_offset %r12, -48\n\t"
  "pushq %rbx\n\t"
  ".cfi_def_cfa_offset 56\n\t"
  ".cfi_offset %rbx, -56\n\t"
  "subq $40, %rsp\n\t"
  ".cfi_def_cfa_offset 96\n\t"
  "movq %rdi, %r12\n\t"
  "movq %rsi, %r13\n\t"
  "movq %rdx, %r14\n\t"
  "movq %rcx, %r15\n\t"
  "movq %r8,  0(%rsp)\n\t"
  "movl %r9d, 8(%rsp)\n\t"
  "movq 104(%rsp), %rbx\n\t"
  "movq %rbx, %rdi\n\t"
  "callq sj_cvm_push_thr_cf\n\t"
  "movq %rsp, 40(%rbx)\n\t"
  "leaq 1f(%rip), %rdx\n\t"
  "movq %rdx, 56(%rbx)\n\t"
  "movq 0(%rsp), %rdi\n\t"
  "movl 8(%rsp), %esi\n\t"
  "movq 96(%rsp), %rax\n\t"
  "callq *%rax\n"
  "1:\n\t"
  "movl %eax, 16(%rsp)\n\t"
  "movq 104(%rsp), %rdi\n\t"
  "callq sj_cvm_pop_thr_cf\n\t"
  "movl 16(%rsp), %eax\n\t"
  "addq $40, %rsp\n\t"
  ".cfi_def_cfa_offset 56\n\t"
  "popq %rbx\n\t"
  ".cfi_def_cfa_offset 48\n\t"
  "popq %r12\n\t"
  ".cfi_def_cfa_offset 40\n\t"
  "popq %r13\n\t"
  ".cfi_def_cfa_offset 32\n\t"
  "popq %r14\n\t"
  ".cfi_def_cfa_offset 24\n\t"
  "popq %r15\n\t"
  ".cfi_def_cfa_offset 16\n\t"
  "popq %rbp\n\t"
  ".cfi_def_cfa_offset 8\n\t"
  "retq\n\t"
  ".cfi_endproc\n\t"
  ".size sj_cvm_enter_raw, .-sj_cvm_enter_raw\n"
);
#endif

/* -- FF pcall() error recovery helper ------------------------------------ */
/* After err_unwind catches at FRAME_PCALL / FRAME_PCALLH, L->base is the
** pcall frame base+1 (where [base] holds errmsg and [base-1] holds caller's
** frame link). Match vm_unwind_ff_eh: place false at [base-2], errmsg at
** [base-1], set L->top = base, and dispatch return of 2 results (nres1 = 3)
** from resultofs = -16 (base - 2) back into caller! */
static SJ_NOINLINE SJ_CVM_CC int sj_cvm_recover_ff_pcall(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  global_State *g = sj_disp2g(dispatch);
  const BCIns *ret_pc;
  UNUSED(kbase); UNUSED(pc); UNUSED(ins);
  setvmstate(g, INTERP);
  base = L->base;
  ret_pc = frame_pc(base - 1);
  setboolV(base - 2, 0);
  copyTV(L, base - 1, base);
  /* Pass result start via L->top (base - 2 + 2 = base) and ra_ofs = -16 in kbase! */
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)(intptr_t)(-2 * (intptr_t)sizeof(TValue)),
    dispatch, ret_pc, base, 1 + 2);
}

/* -- Resume-from-yield continuation helper ------------------------------- */
static SJ_NOINLINE SJ_CVM_CC int sj_cvm_resume_yielded(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *ybase, uint32_t nres1)
{
  TValue *base = L->base;
  ptrdiff_t ra_ofs = (char *)ybase - (char *)base;
  const BCIns *ret_pc = frame_pc(base - 1);
  UNUSED(kbase); UNUSED(pc);
  SJ_MUSTTAIL return sj_cvm_dispatch_return(
    L, (const TValue *)ra_ofs, dispatch, ret_pc, base, nres1);
}

/* -- Protected cpcall wrapper executed inside sj_cvm_enter_raw ----------- */
typedef struct SJCpCallCtx {
  lua_CFunction func;
  void *ud;
  lua_CPFunction cp;
} SJCpCallCtx;

static SJ_NOINLINE SJ_CVM_CC int sj_cvm_run_cpcall(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins)
{
  SJCpCallCtx *ctx = (SJCpCallCtx *)(uintptr_t)kbase;
  TValue *new_base = ctx->cp(L, ctx->func, ctx->ud);
  UNUSED(pc); UNUSED(base); UNUSED(ins);
  if (new_base != NULL) {
    global_State *g = sj_disp2g(dispatch);
    ptrdiff_t delta = (char *)new_base - (char *)L->base;
    uint32_t nargs1 = (uint32_t)(L->top - new_base) + 1u;
    setvmstate(g, INTERP);
    SJ_MUSTTAIL return sj_cvm_call_value(
      L, NULL, dispatch, (const BCIns *)(intptr_t)(delta | FRAME_CP),
      new_base, nargs1);
  }
  return 0;
}

/* -- Core shared entry driver for call / pcall / resume / cpcall --------- */

static int sj_vm_enter_common(lua_State *L, TValue *base, int nres1,
			      int32_t errfunc, uint32_t ftype, uint32_t flags)
{
  SJCFrame cf;
  global_State *g = G(L);
  ASMFunction *dispatch = G2GG(g)->dispatch;
  int rc;

  memset(&cf, 0, sizeof(cf));
  cf.nres = nres1;
  cf.errfunc = errfunc;
  cf.flags = flags;
  setgcref(cf.L, obj2gco(L));
  setmref(cf.pc, L);  /* Non-bytecode sentinel matching vm_x64.dasc. */

  if ((flags & SJ_CF_RESUME)) {
    cf.prev = NULL;
    L->cframe = (void *)((intptr_t)&cf | CFRAME_RESUME);
  } else {
    cf.prev = L->cframe;
    L->cframe = &cf;
  }

  setgcref(g->cur_L, obj2gco(L));
  setvmstate(g, INTERP);

  if ((flags & SJ_CF_RESUME) && L->status != LUA_OK) {
    /* Resume after yield. */
    uint32_t y_nres1 = (uint32_t)(L->top - base) + 1u;
    L->status = LUA_OK;
    cf.multres = y_nres1;
    rc = sj_cvm_enter_raw(L, NULL, dispatch, NULL, base, y_nres1,
			  sj_cvm_resume_yielded, &cf);
  } else {
    /* Initial call / pcall / initial resume. */
    ptrdiff_t delta = (char *)base - (char *)L->base;
    uint32_t nargs1 = (uint32_t)(L->top - base) + 1u;
    rc = sj_cvm_enter_raw(L, NULL, dispatch,
			  (const BCIns *)(intptr_t)(delta | ftype),
			  base, nargs1, sj_cvm_call_value, &cf);
  }

  while (SJ_CVM_IS_FF_UNWIND(rc)) {
    setgcref(g->cur_L, obj2gco(L));
    rc = sj_cvm_enter_raw(L, NULL, dispatch, NULL, L->base, 0,
			  sj_cvm_recover_ff_pcall, &cf);
  }

  g->vmstate = ~LJ_VMST_C;
  /* Note: on normal return (rc == 0), vm_return already restored L->cframe;
  ** on unwind or LUA_YIELD, restore L->cframe (or leave NULL on resume err). */
  if (rc != 0) {
    if (!(flags & SJ_CF_RESUME))
      L->cframe = cf.prev;
    else if (rc == LUA_YIELD)
      L->cframe = NULL;
  }
  return rc;
}

/* -- Public lj_vm_* Entry Points (vm/src/lj_vm.h) ------------------------ */

void lj_vm_call(lua_State *L, TValue *base, int nres1)
{
  (void)sj_vm_enter_common(L, base, nres1, 0, FRAME_C, 0);
}

void lj_vm_call_api(lua_State *L, TValue *base, int nres1)
{
  (void)sj_vm_enter_common(L, base, nres1, 1, FRAME_C, SJ_CF_CALL_API);
}

void lj_vm_call_mjit(lua_State *L, TValue *base, int nres1)
{
  (void)sj_vm_enter_common(L, base, nres1, 2, FRAME_C, 0);
}

int lj_vm_pcall(lua_State *L, TValue *base, int nres1, ptrdiff_t ef)
{
  return sj_vm_enter_common(L, base, nres1, (int32_t)ef, FRAME_CP,
			    SJ_CF_CATCH_C);
}

int lj_vm_resume(lua_State *L, TValue *base, int nres1, ptrdiff_t ef)
{
  return sj_vm_enter_common(L, base, nres1, (int32_t)ef, FRAME_CP,
			    SJ_CF_CATCH_C | SJ_CF_RESUME);
}

int lj_vm_cpcall(lua_State *L, lua_CFunction func, void *ud, lua_CPFunction cp)
{
  SJCFrame cf;
  SJCpCallCtx ctx;
  global_State *g = G(L);
  ASMFunction *dispatch = G2GG(g)->dispatch;
  int rc;

  ctx.func = func;
  ctx.ud = ud;
  ctx.cp = cp;

  memset(&cf, 0, sizeof(cf));
  cf.errfunc = 0;
  cf.nres = -(int32_t)savestack(L, L->top);
  cf.flags = SJ_CF_CATCH_C | SJ_CF_CPCALL;
  setgcref(cf.L, obj2gco(L));
  setmref(cf.pc, L);
  cf.prev = L->cframe;
  L->cframe = &cf;
  setgcref(g->cur_L, obj2gco(L));

  rc = sj_cvm_enter_raw(L, (const TValue *)(uintptr_t)&ctx, dispatch,
			NULL, L->base, 0, sj_cvm_run_cpcall, &cf);
  while (SJ_CVM_IS_FF_UNWIND(rc)) {
    setgcref(g->cur_L, obj2gco(L));
    rc = sj_cvm_enter_raw(L, NULL, dispatch, NULL, L->base, 0,
			  sj_cvm_recover_ff_pcall, &cf);
  }

  g->vmstate = ~LJ_VMST_C;
  L->cframe = cf.prev;
  return rc;
}

/* Legacy unwind symbols declared in lj_vm.h (unused under CVM LJ_UNWIND_EXT,
** provided so linkers and symbol audits see complete lj_vm.h coverage). */
void LJ_FASTCALL lj_vm_unwind_c(void *cframe, int errcode)
{
  lua_State *L = cframe_L(cframe_raw(cframe));
  lj_err_throw(L, errcode);
}

void LJ_FASTCALL lj_vm_unwind_ff(void *cframe)
{
  lua_State *L = cframe_L(cframe_raw(cframe));
  lj_err_throw(L, LUA_ERRRUN);
}

void lj_vm_unwind_c_eh(void) {}
void lj_vm_unwind_ff_eh(void) {}
void lj_vm_unwind_rethrow(void) {}
