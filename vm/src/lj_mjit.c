/*
** StarveJIT Phase 1B: Tier-1.5 Copy-and-Patch Pure-C Stencil Method JIT
** (x86-64 Linux SysV & Windows x64, LJ_GC64).
**
** Architecture:
**  - Ahead-of-time Clang 21 pure-C stencils (`tools/stencils/` -> checked-in
**    `vm/src/mjit/stencils/` headers; zero runtime LLVM/Clang dependency,
**    compiles with stock GCC / MinGW-w64 GCC, zero MinGW runtime DLL imports).
**  - Unified `preserve_none` intra-method continuation ABI (`r12=L`, `r13=kbase`,
**    `r14=dispatch`, `r15=base`, `rdi=acc`) + unified internal `sysv_abi` method
**    frame shell (`RBP`-anchored CFA; zero Win64 C-call adapter stub needed).
**  - Compiler-extracted DWARF `.eh_frame` (`__register_frame`) & Win64 SEH
**    `.pdata`/`.xdata` (`RtlAddFunctionTable`) unwind descriptors.
**  - Sub-50 us/proto single-pass Copy-and-Patch assembly (`memcpy` + integer
**    hole/relocation patching; zero raw x86-64 hex opcode emitters).
*/

#define lj_mjit_c
#define LUA_CORE

#include "lj_obj.h"
#include "sj_page_policy.h"
#include "lj_mjit.h"

#if SJ_HAS_MJIT

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#if !LJ_TARGET_WINDOWS
#include <sys/mman.h>
#include <time.h>
#endif

#include "lj_bc.h"
#include "lj_err.h"
#include "lj_gc.h"
#include "lj_func.h"
#include "lj_mcode.h"
#include "lj_tab.h"
#include "lj_str.h"
#include "lj_buf.h"
#include "lj_meta.h"
#include "lj_state.h"
#include "lj_frame.h"
#include "lj_dispatch.h"
#include "lj_ff.h"
#include "lj_ffrecord.h"
#include "lj_vm.h"
#include "lj_debug.h"
#if LJ_HASJIT
#include "lj_jit.h"
#include "lj_trace.h"
#include "lj_target.h"
#endif
#include "luajit.h"
#include "sj_profiler.h"
#if LJ_TARGET_WINDOWS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if defined(SJ_VERIFIER) && LJ_TARGET_X64 && LJ_HASJIT && !defined(SJ_MCODE_VERIFY_H)
/* MJIT needs the x64 decoder before lj_asm.c defines ASMState in ljamalg.c.
** Give the shared verifier a private view of the fields it reads. */
typedef struct {
  jit_State *J;
  GCtrace *T;
  GCtrace *parent;
  MCode *mcp;
  MCode *mctop;
  MCode *mctoporig;
  MCode *mcbot;
  MCode *sj_cold_base;
  MCode *sj_cold_cur;
} SJMCodeVerifyState;
#define ASMState SJMCodeVerifyState
#include "sj_mcode_verify.h"
#undef ASMState

#ifdef ljamalg_c
/* The later trace verifier call must read the real assembler's layout. */
#define sj_mcode_verify_trace(as) do { \
  const ASMState *src = (as); \
  SJMCodeVerifyState view = { \
    .J = src->J, .T = src->T, .parent = src->parent, \
    .mcp = src->mcp, .mctop = src->mctop, .mctoporig = src->mctoporig, \
    .mcbot = src->mcbot, .sj_cold_base = src->sj_cold_base, \
    .sj_cold_cur = src->sj_cold_cur \
  }; \
  sj_mcode_verify_trace(&view); \
} while (0)
#endif
#endif

#include "mjit/01_arena_unwind.inc"
#include "mjit/02_runtime_helpers.inc"
#include "mjit/03_fast_ic_helpers.inc"
#include "mjit/stencils/stencils_common.inc"
#include "mjit/stencils/stencils_linux_x64_1.inc"
#include "mjit/stencils/stencils_linux_x64_2.inc"
#include "mjit/stencils/stencils_win64_x64_1.inc"
#include "mjit/stencils/stencils_win64_x64_2.inc"
#include "mjit/04_copy_and_patch.inc"

#endif /* SJ_HAS_MJIT */
