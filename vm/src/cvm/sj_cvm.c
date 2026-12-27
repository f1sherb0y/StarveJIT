/*
** StarveJIT CVM — Unity Tier-0 Interpreter, Fast-Function & JIT/FFI Bridge TU.
**
** Places lj_vm_asm_begin at the start of a dedicated contiguous code section
** (.text.sj_cvm on ELF64, .text$sj_cvm_a/.text$sj_cvm_b on Win64 COFF64)
** followed immediately by lj_cont_* metamethod/hook/stitch continuations and
** all preserve_none + musttail Tier-0 bytecode & fast-function handlers.
*/

#define sj_cvm_c
#define LUA_CORE

#include "cvm_abi.h"

/* -- Start of contiguous VM section (lj_vm_asm_begin) -------------------- */

#if LJ_ABI_WIN
__asm__(
  ".section .text$sj_cvm_a,\"xr\"\n"
  ".p2align 4\n"
  ".globl lj_vm_asm_begin\n"
  "lj_vm_asm_begin:\n"
  "nop\n"
  ".text\n"
);
#else
__asm__(
  ".section .text.sj_cvm,\"ax\",@progbits\n"
  ".p2align 4\n"
  ".globl lj_vm_asm_begin\n"
  ".hidden lj_vm_asm_begin\n"
  "lj_vm_asm_begin:\n"
  "nop\n"
  ".text\n"
);
#endif

/* -- Forward declarations across modular .inc slices --------------------- */

#include <math.h>

/* Continuation targets (03_bc_call_ret_loop.inc / 05_jit_ffi_bridges.inc):
** Placed in SJ_CVM_HOT_SEC right after lj_vm_asm_begin so 32-bit offsets from
** lj_vm_asm_begin fit easily in int32_t if ever queried. */
SJ_CVM_HOT_SEC void lj_cont_cat(void);
SJ_CVM_HOT_SEC void lj_cont_ra(void);
SJ_CVM_HOT_SEC void lj_cont_nop(void);
SJ_CVM_HOT_SEC void lj_cont_condt(void);
SJ_CVM_HOT_SEC void lj_cont_condf(void);
SJ_CVM_HOT_SEC void lj_cont_hook(void);
SJ_CVM_HOT_SEC void lj_cont_stitch(void);

/* Shared metamethod call helper (03_bc_call_ret_loop.inc).
** 6th arg `mm_ofs` = (uint32_t)(mm_base - base) so signature matches sj_cvm_fn! */
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_vmeta_binop(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs);

/* JIT & FFI continuation helpers (05_jit_ffi_bridges.inc). */
#if LJ_HASJIT
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_enter_trace(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t traceno);
#endif
#if defined(STARVEJIT) && !LJ_DUALNUM
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_enter_mjit_interp(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t ins);
#endif
#if LJ_HASFFI
static SJ_NOINLINE SJ_CVM_CC SJ_CVM_SLOW_SEC int sj_cvm_cont_ffi_callback(
  lua_State *L, const TValue *kbase, ASMFunction *dispatch,
  const BCIns *pc, TValue *base, uint32_t mm_ofs);
#endif

/* Ordered modular CVM slices: */
#include "01_bc_cmp_unary_arith.inc"
#include "02_bc_table.inc"
#include "03_bc_call_ret_loop.inc"
#include "04_fastfuncs.inc"
#include "05_jit_ffi_bridges.inc"
#include "06_math_and_tier2_fast.inc"
