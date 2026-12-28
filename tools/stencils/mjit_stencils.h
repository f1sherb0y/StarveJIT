/*
** StarveJIT Phase 1B: Build-time Pure-C Stencil Definitions Header.
** Compiled ahead-of-time by Clang 21 (`tools/stencils/gen_stencils.py`) for
** Linux SysV x86-64 (`x86_64-unknown-linux-gnu`) and Windows x64
** (`x86_64-w64-mingw32`) into zero-dependency checked-in C `.inc` tables.
*/

#ifndef _SJ_MJIT_STENCILS_H
#define _SJ_MJIT_STENCILS_H

#define LUA_CORE
#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_bc.h"
#include "lj_tab.h"
#include "lj_frame.h"
#include "lj_dispatch.h"
#if LJ_HASJIT
#include "lj_jit.h"
#endif
#include "lj_mjit.h"

#define SJ_CC      __attribute__((preserve_none))
#define SJ_FN_ABI  __attribute__((sysv_abi))
#define SJ_MT      [[clang::musttail]]
#define SJ_HIDDEN  __attribute__((visibility("hidden")))

/*
** Unified cross-platform `preserve_none` stencil continuation signature:
**   a0 = r12 = lua_State *L        (callee-saved across SysV & Win64 C calls!)
**   a1 = r13 = const TValue *kbase (callee-saved across SysV & Win64 C calls!)
**   a2 = r14 = void *dispatch      (callee-saved across SysV & Win64 C calls!)
**   a3 = r15 = TValue *base        (callee-saved across SysV & Win64 C calls!)
**   a4 = rdi = uint64_t acc        (1-slot TValue carry / OSR pc / packed ret)
*/
typedef uint64_t (SJ_CC *sj_stencil_fn)(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);

/* Internal compiled MJIT method calling convention (unified SysV ABI on both
** Linux and Win64 so rbx/rbp/r12..r15 are preserved and XMM0..15 stay volatile!). */
typedef uint64_t (SJ_FN_ABI *sj_method_fn)(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint32_t nargs1);

#define MJIT_INT_ENTRY_OFS   16u
#define MJIT_BODY_ENTRY_OFS  80u

/* Hidden external hole & continuation symbols (suppresses Win64 COFF `.refptr.`). */
SJ_HIDDEN extern void __sj_hole_u32_0(void);
SJ_HIDDEN extern void __sj_hole_u32_1(void);
SJ_HIDDEN extern void __sj_hole_u32_2(void);
SJ_HIDDEN extern void __sj_hole_u32_3(void);

SJ_HIDDEN extern void __sj_hole_u64_0(void);
SJ_HIDDEN extern void __sj_hole_u64_1(void);
SJ_HIDDEN extern void __sj_hole_u64_2(void);
SJ_HIDDEN extern void __sj_hole_u64_3(void);

#if defined(__x86_64__)
/* `movl $imm32, %r32` implicitly zero-extends into the full 64-bit register: tell Clang
** (`__builtin_assume`) so slot offsets feed `(%r15,%reg)` addressing directly without a
** redundant `mov %eXX, %eXX` zero-extension on every hot load/store dependency chain. */
#define SJ_HOLE_U32(idx) \
  ({ uint64_t _v; __asm__("movl $" "__sj_hole_u32_" #idx ", %k0" : "=r"(_v)); \
     __builtin_assume((_v >> 32) == 0); (uint32_t)_v; })
#define SJ_HOLE_U32_V(idx) \
  ({ uint64_t _v; __asm__ volatile("movl $" "__sj_hole_u32_" #idx ", %k0" : "=r"(_v)); \
     __builtin_assume((_v >> 32) == 0); (uint32_t)_v; })
#define SJ_HOLE_U64(idx) \
  ({ uint64_t _v; __asm__("movabsq $" "__sj_hole_u64_" #idx ", %0" : "=r"(_v)); _v; })
#define SJ_HOLE_U64_V(idx) \
  ({ uint64_t _v; __asm__ volatile("movabsq $" "__sj_hole_u64_" #idx ", %0" : "=r"(_v)); _v; })
#define SJ_SYM_ADDR(sym) \
  ({ uintptr_t _v; __asm__("movabsq $" #sym ", %0" : "=r"(_v)); _v; })
#else
#define SJ_HOLE_U32(idx) ((uint32_t)(uintptr_t)&__sj_hole_u32_##idx)
#define SJ_HOLE_U64(idx) ((uint64_t)(uintptr_t)&__sj_hole_u64_##idx)
#define SJ_SYM_ADDR(sym) ((uintptr_t)&(sym))
#endif

#define SJ_CALL_HELPER(ret_t, sig_t, sym, ...) \
  (((ret_t (*) sig_t)SJ_SYM_ADDR(sym))(__VA_ARGS__))

/* Intra-method & intra-arena `musttail` continuation targets (`jmp rel32`). */
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_next(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_target(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_target2(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_cold(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_cold2(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_cont_osr_exit(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);
SJ_HIDDEN extern SJ_CC uint64_t __sj_body_entry(
    lua_State *L, const TValue *kbase, void *dispatch, TValue *base, uint64_t acc);

/* External entry bridge continuation (`entry+0` -> `sj_arena_ext_bridge`). */
SJ_HIDDEN extern SJ_CC uint64_t __sj_arena_ext_bridge(
    uint64_t host_r12, uint64_t host_r13, void *disp, lua_State *L,
    uint64_t u_rdi, uint64_t u_rsi, uint64_t nargs1, uint64_t u_rcx,
    uint64_t pt_ptr);

/* NaN-boxing & GC64 helpers (bit-identical to `lj_obj.h` `itype`/`tvis*`). */
static LJ_AINLINE uint32_t sj_tv_itype(uint64_t u)
{
  return (uint32_t)((int64_t)u >> 47);
}

static LJ_AINLINE int sj_tv_isnum(uint64_t u)
{
  return sj_tv_itype(u) < LJ_TISNUM;
}

static LJ_AINLINE void *sj_tv_gcptr(uint64_t u)
{
  return (void *)(uintptr_t)(u & LJ_GCVMASK);
}

static LJ_AINLINE int sj_tv_isgcv(uint64_t u)
{
  return (uint32_t)(sj_tv_itype(u) - LJ_TISGCV) > (uint32_t)(LJ_TNUMX - LJ_TISGCV);
}

static LJ_AINLINE double sj_u64_to_num(uint64_t u)
{
  TValue tv;
  tv.u64 = u;
  return tv.n;
}

static LJ_AINLINE uint64_t sj_num_to_u64(double d)
{
  TValue tv;
  tv.n = d;
  return tv.u64;
}

static LJ_AINLINE global_State *sj_disp2g(void *dispatch)
{
  return (global_State *)((char *)dispatch + GG_DISP2G);
}

static LJ_AINLINE TValue *sj_slot(TValue *base, uint32_t byte_ofs)
{
  return (TValue *)((char *)base + byte_ofs);
}

static LJ_AINLINE const TValue *sj_kslot(const TValue *kbase, uint32_t byte_ofs)
{
  return (const TValue *)((const char *)kbase + byte_ofs);
}

/* External runtime C helpers resolved via `sj_mjit_sym_addrs[]` at patch time. */
SJ_HIDDEN extern uint64_t mjit_c_enter_root(
    lua_State *L, void *disp, uint32_t nargs1, GCproto *pt,
    uint64_t host_r12, uint64_t host_r13);
SJ_HIDDEN extern void mjit_c_pop_osr_regs(
    lua_State *L, uint64_t *out_r12_r13);

SJ_HIDDEN extern TValue *mjit_h_growstack(
    lua_State *L, TValue *base, uint32_t nargs1, uint32_t framesize, const BCIns *pc_first);
SJ_HIDDEN extern const BCIns *mjit_h_promote_t2(lua_State *L, TValue *base);
SJ_HIDDEN extern void mjit_h_prune_tc(lua_State *L, TValue *base);
SJ_HIDDEN extern void mjit_h_barrieruv(lua_State *L, TValue *tv);
SJ_HIDDEN extern void mjit_h_barriert(lua_State *L, GCtab *t, const TValue *val);
SJ_HIDDEN extern void mjit_h_anybarriert(lua_State *L, GCtab *t);
SJ_HIDDEN extern void mjit_h_fnew(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_tnew(
    lua_State *L, TValue *base, uint32_t ra, uint32_t d, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_tdup(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tgets(
    lua_State *L, TValue *base, uint32_t ra_rb_isgget, GCstr *key, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tgets_ic(
    lua_State *L, TValue *base, uint32_t ra_rb, GCstr *key, const BCIns *pc_next, SJMjitIC *ic);
SJ_HIDDEN extern const BCIns *mjit_h_gget_ic(
    lua_State *L, TValue *base, uint32_t ra, GCstr *key, const BCIns *pc_next, SJMjitGGetIC *ic);
SJ_HIDDEN extern const BCIns *mjit_h_tsets(
    lua_State *L, TValue *base, uint32_t ra_rb_isgset, GCstr *key, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tsets_ic(
    lua_State *L, TValue *base, uint32_t ra_rb, GCstr *key, const BCIns *pc_next, SJMjitIC *ic);
SJ_HIDDEN extern const BCIns *mjit_h_tget(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tgetv_fast(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tset(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_tsetv_fast(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_tsetm(
    lua_State *L, TValue *base, uint32_t ra, uint32_t d, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_arith(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_bitop(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_len(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_cat(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern uintptr_t mjit_h_equal_fast(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, uint32_t ne, const BCIns *pc_next);
SJ_HIDDEN extern uintptr_t mjit_h_equal_cd_fast(
    lua_State *L, TValue *base, uint32_t ins, const BCIns *pc_next);
SJ_HIDDEN extern uintptr_t mjit_h_comp_fast(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, uint32_t op, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_istype(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_fori(
    lua_State *L, TValue *base, uint32_t ra, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_varg(
    lua_State *L, TValue *base, uint32_t ra, uint32_t nres1, uint32_t numparams, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_call_fast(
    lua_State *L, TValue *base, uint32_t ra_nres1, uint32_t nargs1, const BCIns *pc_next, SJMjitCallIC *ic);
SJ_HIDDEN extern const BCIns *mjit_h_callm_fast(
    lua_State *L, TValue *base, uint32_t ra_nres1, uint32_t extra_nargs, const BCIns *pc_next);
SJ_HIDDEN extern const BCIns *mjit_h_iterc_fast(
    lua_State *L, TValue *base, uint32_t ra_nres1, const BCIns *pc_next);
SJ_HIDDEN extern int mjit_h_itern_fast(
    lua_State *L, TValue *base, uint32_t ra_nres1, const BCIns *pc_next, const BCIns **osr_out);
SJ_HIDDEN extern const BCIns *mjit_h_loop_t2(
    lua_State *L, TValue *base, const BCIns *pc_ptr, uint32_t orig_interp_ops);
SJ_HIDDEN extern const BCIns *mjit_h_predicate(
    lua_State *L, TValue *base, const BCIns *pc);
SJ_HIDDEN extern void mjit_h_closeuv_fast(lua_State *L, TValue *level);
SJ_HIDDEN extern void mjit_h_tailcall_rec(lua_State *L, TValue *base);
SJ_HIDDEN extern void mjit_h_fnew_fast(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_tnew_fast(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);
SJ_HIDDEN extern void mjit_h_tdup_fast(
    lua_State *L, TValue *base, uint32_t ra, uint32_t rd, const BCIns *pc_next);

#endif /* _SJ_MJIT_STENCILS_H */
