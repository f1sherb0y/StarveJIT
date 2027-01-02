/*
** StarveJIT Compiler-Driven VM (CVM) — Pure-C Tier-0 & Runtime ABI.
**
** Replaces DynASM vm_x64.dasc with Clang [[clang::musttail]] +
** __attribute__((preserve_none)) zero-stack-growth bytecode/FF dispatch
** and 100% compiler-unwound (.eh_frame / Win64 .pdata) C/JIT boundaries.
*/

#ifndef _SJ_CVM_ABI_H
#define _SJ_CVM_ABI_H

#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_err.h"
#include "lj_buf.h"
#include "lj_str.h"
#include "lj_tab.h"
#include "lj_func.h"
#include "lj_udata.h"
#include "lj_meta.h"
#include "lj_debug.h"
#include "lj_state.h"
#include "lj_frame.h"
#include "lj_bc.h"
#include "lj_ff.h"
#include "lj_ir.h"
#include "lj_jit.h"
#include "lj_target.h"
#include "lj_trace.h"
#include "lj_dispatch.h"
#include "lj_vm.h"
#include "lj_strscan.h"
#include "lj_strfmt.h"
#include "lj_char.h"
#include "lj_lib.h"
#if LJ_HASFFI
#include "lj_ctype.h"
#include "lj_cdata.h"
#include "lj_cconv.h"
#include "lj_ccall.h"
#include "lj_ccallback.h"
#endif
#if LJ_HASPROFILE
#include "lj_profile.h"
#endif
#if defined(STARVEJIT)
#include "lj_mjit.h"
#include "sj_profiler.h"
#endif

#if !defined(__clang__)
#error "StarveJIT CVM (vm/src/cvm/*) must be compiled with Clang >= 19 (preserve_none + musttail)."
#elif __clang_major__ < 19 || !__has_attribute(preserve_none) || !__has_attribute(musttail)
#error "StarveJIT CVM requires Clang >= 19 with __attribute__((preserve_none)) and __attribute__((musttail)) (e.g. clang-21 from apt.llvm.org)."
#endif

/* -- Calling convention & tail-dispatch attributes ----------------------- */

#define SJ_CVM_CC	__attribute__((preserve_none))
#define SJ_MUSTTAIL	__attribute__((musttail))
#define SJ_NOINLINE	__attribute__((noinline))
#define SJ_COLD		__attribute__((noinline, cold))
#define SJ_NORET	__attribute__((noreturn))
#define SJ_USED		__attribute__((used))

#if LJ_ABI_WIN
#define SJ_CVM_HOT_SEC	__attribute__((section(".text$sj_cvm_b")))
#define SJ_CVM_SLOW_SEC	__attribute__((section(".text$sj_cvm_c")))
#define SJ_HIDDEN
#else
#define SJ_CVM_HOT_SEC	__attribute__((section(".text.sj_cvm")))
#define SJ_CVM_SLOW_SEC	__attribute__((section(".text.sj_cvm.slow")))
#define SJ_HIDDEN	__attribute__((visibility("hidden")))
#endif

/* Unified register-pinned Tier-0 & Fast-Function handler signature:
**   L        -> pinned GPR (r12)
**   kbase    -> pinned GPR (r13) : GCproto constant base (or NULL in FF/C)
**   dispatch -> pinned GPR (r14) : GG_State->dispatch[0]
**   pc       -> pinned GPR (r15) : points to NEXT BCIns (ins + 1)
**   base     -> pinned GPR (rdi) : current frame base (&base[0])
**   ins      -> pinned GPR (esi) : current 32-bit BCIns (or nargs+1 for FUNC/FF)
**
** Returns:
**   0 (LUA_OK)    when returning to outer C frame (sj_vm_enter)
**   LUA_YIELD (1) when yielding out of lj_vm_resume
*/
typedef int (SJ_CVM_CC *sj_cvm_fn)(
  lua_State *L,
  const TValue *kbase,
  ASMFunction *dispatch,
  const BCIns *pc,
  TValue *base,
  uint32_t ins);

/* Entry flags stored in SJCFrame::flags. */
#define SJ_CF_CATCH_C		0x01u  /* pcall / cpcall / resume catches to C */
#define SJ_CF_RESUME		0x02u  /* lj_vm_resume frame */
#define SJ_CF_CPCALL		0x04u  /* lj_vm_cpcall frame */
#define SJ_CF_CALL_API		0x08u  /* lj_vm_call_api (increments sj_nccalls) */

/* Sentinel returned by sj_cvm_protected_call when err_unwind catches at an
** in-VM FRAME_PCALL / FRAME_PCALLH inside this SJCFrame: -(errcode + 100). */
#define SJ_CVM_FF_UNWIND_BIAS	100
#define SJ_CVM_IS_FF_UNWIND(rc)	((rc) <= -SJ_CVM_FF_UNWIND_BIAS)
#define SJ_CVM_FF_ERRCODE(rc)	(-((rc) + SJ_CVM_FF_UNWIND_BIAS))

/* -- Global / GG_State recovery from dispatch pointer -------------------- */

static LJ_AINLINE GG_State *sj_disp2gg(ASMFunction *dispatch)
{
  return (GG_State *)((char *)dispatch - offsetof(GG_State, dispatch));
}

static LJ_AINLINE global_State *sj_disp2g(ASMFunction *dispatch)
{
  return &sj_disp2gg(dispatch)->g;
}

static LJ_AINLINE jit_State *sj_disp2J(ASMFunction *dispatch)
{
  return &sj_disp2gg(dispatch)->J;
}

/* -- Instruction decode & zero-stack-growth musttail dispatch ------------ */

#define SJ_OP(ins)	((BCOp)((ins) & 0xffu))
#define SJ_RA(ins)	(((ins) >> 8) & 0xffu)
#define SJ_RD(ins)	((ins) >> 16)
#define SJ_RC(ins)	(((ins) >> 16) & 0xffu)
#define SJ_RB(ins)	((ins) >> 24)
#define SJ_SD(ins)	((int32_t)(uint32_t)SJ_RD(ins) - BCBIAS_J)

/* Branch-not-select barrier for conditional bytecode jumps.
**
** Without it Clang if-converts `if (cond) pc += SJ_SD(jmp_ins);` into a
** CMOV (seen on BC_ISEQV/ISNEV/ISEQS/ISNES/ISEQP/ISNEP at -O3). A CMOV turns
** the *predictable* Lua branch into a true data dependency: the next BCIns
** fetch, the dispatch[op] load and the indirect jump then wait for the
** compared TValue load (often the result of the previous TGETV/TGETS store)
** and the whole compare chain, serializing every iteration (2.5x slowdown
** measured on `if tbl[i % 6 + 1] == "combat" then` loops). An empty
** non-volatile asm that "modifies" pc on the taken edge cannot be speculated,
** so Clang must keep a real (branch-predicted) conditional jump. It emits no
** instructions. */
#define SJ_PC_NOSELECT(pc)	__asm__("" : "+r"(pc))
#define SJ_PC_JUMP_IF(cond, pc, jmp_ins) \
  do { \
    if (cond) { \
      (pc) += SJ_SD(jmp_ins); \
      SJ_PC_NOSELECT(pc); \
    } \
  } while (0)

#define SJ_DISPATCH_INS(L, kbase, dispatch, pc, base, next_ins) \
  do { \
    sj_cvm_fn _next = (sj_cvm_fn)(uintptr_t)(dispatch)[SJ_OP(next_ins)]; \
    SJ_MUSTTAIL return _next((L), (kbase), (dispatch), (pc), (base), (next_ins)); \
  } while (0)

#define SJ_DISPATCH_NEXT(L, kbase, dispatch, pc, base) \
  do { \
    uint32_t _ni = *(pc)++; \
    SJ_DISPATCH_INS((L), (kbase), (dispatch), (pc), (base), _ni); \
  } while (0)

/* Hoisted next-BCIns + dispatch[next_op] fetch.
** CVM compiles with -fno-strict-aliasing, so Clang cannot hoist `*pc` or
** `dispatch[op]` loads above stores to `base[ra]`. Fetching both BEFORE the
** handler's FP arithmetic and `base[ra]` store lets OoO overlap the next-PC
** and dispatch-table loads with `addsd`/`mulsd`/`divsd` and store retirement. */
#define SJ_DISPATCH_HOIST_BEGIN(dispatch, pc, next_ins, next_fn) \
  uint32_t next_ins = *(pc)++; \
  sj_cvm_fn next_fn = (sj_cvm_fn)(uintptr_t)(dispatch)[SJ_OP(next_ins)]

#define SJ_DISPATCH_HOIST_END(L, kbase, dispatch, pc, base, next_ins, next_fn) \
  SJ_MUSTTAIL return (next_fn)((L), (kbase), (dispatch), (pc), (base), (next_ins))

/* Dispatch to static dispatch table (bypasses dynamic hook/record slot). */
#define SJ_DISPATCH_STATIC(L, kbase, dispatch, pc, base, ins) \
  do { \
    sj_cvm_fn _next = (sj_cvm_fn)(uintptr_t)(dispatch)[GG_LEN_DDISP + SJ_OP(ins)]; \
    SJ_MUSTTAIL return _next((L), (kbase), (dispatch), (pc), (base), (ins)); \
  } while (0)

/* Jump via callee's BCIns header (e.g. BC_FUNCF / BC_FUNCC / BC__MAX+ffid).
** Note: pc points PAST the header instruction (callee_pc + 1), and ins holds
** nargs1 (nargs + 1), matching LuaJIT's function-prologue convention. */
#define SJ_DISPATCH_FUNC(L, kbase, dispatch, func_pc, base, nargs1) \
  do { \
    const BCIns *_fpc = (func_pc); \
    uint32_t _hdr = *_fpc++; \
    sj_cvm_fn _fn = (sj_cvm_fn)(uintptr_t)(dispatch)[SJ_OP(_hdr)]; \
    SJ_MUSTTAIL return _fn((L), (kbase), (dispatch), _fpc, (base), (nargs1)); \
  } while (0)

/* -- Sync VM state before calling any throwing or GC-triggering C helper - */

static LJ_AINLINE void sj_cvm_save_state(lua_State *L, TValue *base,
					 const BCIns *pc)
{
  L->base = base;
  if (L->cframe)
    setcframe_pc(cframe_raw(L->cframe), pc);
}

/* MULTRES counts the results plus one. A trace exit with no live results
** may leave zero, which must not underflow a count or a slot index. */
static LJ_AINLINE uint32_t sj_cvm_multres(lua_State *L)
{
  uint32_t mr = cframe_multres_n(cframe_raw(L->cframe));
  return mr ? mr : 1u;
}

static LJ_AINLINE const TValue *sj_base_kbase(TValue *base)
{
  if (LJ_LIKELY(tvisfunc(base - 2))) {
    GCfunc *fn = funcV(base - 2);
    return isluafunc(fn) ? mref(funcproto(fn)->k, const TValue) : NULL;
  }
  return NULL;
}

/* Fast kbase recovery when caller frame type is known to be FRAME_LUA
** (caller_base[-2] is guaranteed to be a Lua GCfuncL, matching vm_x64.dasc). */
static LJ_AINLINE const TValue *sj_lua_base_kbase(TValue *base)
{
  return mref(funcproto(frame_func(base - 1))->k, const TValue);
}

#ifdef SJ_VERIFIER
/* Validate LJ_FR2 2-slot frame link `ret_pc` for frame `base` (ensures
** untagged frame metadata rather than a GC64 TValue). */
static LJ_AINLINE void sj_cvm_verify_frame_link(lua_State *L, TValue *base,
						const BCIns *ret_pc)
{
  TValue *bot = tvref(L->stack);
  intptr_t ft = (intptr_t)ret_pc;
  lj_assertL(base >= bot + 1 + LJ_FR2 &&
	     base <= tvref(L->maxstack) + LJ_STACK_EXTRA,
	     "CVM frame base out of stack bounds");
  lj_assertL(((uint64_t)(uintptr_t)ret_pc & ~LJ_GCVMASK) == 0,
	     "CVM LJ_FR2 frame link holds unexpected tagged TValue");
  if ((ft & FRAME_TYPE) == FRAME_LUA) {
    TValue *caller_base;
    GCproto *caller_pt;
    ptrdiff_t slots;
    lj_assertL(ret_pc != NULL && ((uintptr_t)ret_pc & 3u) == 0,
	       "CVM FRAME_LUA ret_pc misaligned or NULL");
    slots = 1 + LJ_FR2 + SJ_RA(ret_pc[-1]);
    lj_assertL(base - bot >= slots + 1 + LJ_FR2,
	       "CVM FRAME_LUA caller_base out of stack bounds");
    caller_base = base - slots;
    lj_assertL(tvisfunc(caller_base - 2) && isluafunc(funcV(caller_base - 2)),
	       "CVM FRAME_LUA caller slot is not GCfuncL");
    caller_pt = funcproto(funcV(caller_base - 2));
    lj_assertL(ret_pc > proto_bc(caller_pt) &&
	       ret_pc <= proto_bc(caller_pt) + caller_pt->sizebc,
	       "CVM FRAME_LUA ret_pc outside caller GCproto");
  } else {
    ptrdiff_t delta = ft & ~(intptr_t)FRAME_TYPEP;
    lj_assertL(delta >= (ptrdiff_t)((1 + LJ_FR2) * sizeof(TValue)) &&
	       delta <= savestack(L, base),
	       "CVM delta frame link out of stack bounds");
  }
}
#define SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc) \
  sj_cvm_verify_frame_link((L), (base), (ret_pc))
#else
#define SJ_CVM_VERIFY_FRAME_LINK(L, base, ret_pc) ((void)0)
#endif

/* -- StarveJIT Lua 5.1 Tail-Call Stack & LUAI_MAXCALLS Parity ------------ */

static LJ_AINLINE void sj_cvm_tc_prune(lua_State *L, TValue *ret_base)
{
  uint32_t len = L->sj_tc_len;
  if (LJ_UNLIKELY(len != 0) && L->sj_tc != NULL) {
    int32_t slot = (int32_t)((ret_base - 1) - tvref(L->stack));
    while (len > 0 && L->sj_tc[len - 1].frame_slot >= slot)
      len--;
    L->sj_tc_len = len;
    L->sj_tc_top = len ? (tvref(L->stack) + L->sj_tc[len - 1].frame_slot) : NULL;
  }
}

/* Return dispatch helper exported from 03_bc_call_ret_loop.inc for resume/FF unwind. */
SJ_HIDDEN SJ_CVM_CC int sj_cvm_dispatch_return(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nres1);
SJ_HIDDEN SJ_CVM_CC int sj_cvm_call_value(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t nargs1);

/* Protected CVM entry & per-thread SJCFrame lookup (sj_cvm_enter.c). */
LJ_FUNC SJCFrame *sj_cvm_top_cframe(void);
LJ_FUNC SJCFrame *sj_cvm_find_cframe_win(uintptr_t establisher_sp);
LJ_FUNC SJCFrame *sj_cvm_find_cframe_dwarf(uintptr_t cfa);
LJ_FUNC int sj_cvm_enter_raw(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins,
  sj_cvm_fn fn, SJCFrame *cf);

#endif /* _SJ_CVM_ABI_H */
