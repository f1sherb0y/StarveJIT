/*
** Pure-C Win64 lazy-forwarding export proxy for dbghelp.dll.
**
** Replaces the former 2,228-line hand-written GAS assembly proxy with
** compiler-driven tail-call forwarders and outlined .pdata-unwound lazy
** resolvers across all 200 dbghelp.dll exports (zero inline assembly).
**
** Both the fast-path dispatch (g_dbghelp_procs[idx]) and the outlined
** noinline slow resolver share the exact Win64 C parameter signature of each
** export (0..10 scalar/pointer parameters):
**   1. Fast path compiles to a zero-stack-allocation indirect tail jump on
**      both MinGW-w64 GCC (-O2 -foptimize-sibling-calls) and Clang (musttail),
**      never reading past a caller's 32-byte Win64 shadow space.
**   2. Cold lazy resolution runs inside a compiler-emitted Win64 stack frame
**      with complete .pdata / .xdata UNWIND_INFO, preserving all register and
**      stack arguments (1..10) across LoadLibraryA / GetProcAddress.
*/

#include <stddef.h>
#include <stdint.h>

#define SJ_DBGHELP_PROXY_NO_NAMES 1
#include "dbghelp_proxy.h"

#if defined(__clang__) || (defined(__GNUC__) && __GNUC__ >= 15)
#define SJ_PROXY_MUSTTAIL __attribute__((musttail))
#else
#define SJ_PROXY_MUSTTAIL
#endif

#if defined(__GNUC__) || defined(__clang__)
#define SJ_PROXY_NOINLINE __attribute__((noinline))
#define SJ_PROXY_LIKELY(x) __builtin_expect(!!(x), 1)
#else
#define SJ_PROXY_NOINLINE
#define SJ_PROXY_LIKELY(x) (x)
#endif

/* Compile-time check that SJ_DBGHELP_EXPORTS indices are strictly 0..199. */
enum {
#define SJ_DBGHELP_AUTO_ENUM(idx, name, arity) SJ_DBGHELP_SEQ_##name,
  SJ_DBGHELP_EXPORTS(SJ_DBGHELP_AUTO_ENUM)
#undef SJ_DBGHELP_AUTO_ENUM
  SJ_DBGHELP_SEQ_COUNT
};

#define SJ_DBGHELP_CHECK_IDX(idx, name, arity) \
  _Static_assert((int)SJ_DBGHELP_SEQ_##name == (idx), \
                 "SJ_DBGHELP_EXPORTS index out of sequence: " #name);
SJ_DBGHELP_EXPORTS(SJ_DBGHELP_CHECK_IDX)
#undef SJ_DBGHELP_CHECK_IDX
_Static_assert((int)SJ_DBGHELP_SEQ_COUNT == SJ_DBGHELP_NUM_EXPORTS,
               "SJ_DBGHELP_EXPORTS count must equal SJ_DBGHELP_NUM_EXPORTS");

#define SJ_P0   void
#define SJ_P1   uintptr_t a0
#define SJ_P2   SJ_P1, uintptr_t a1
#define SJ_P3   SJ_P2, uintptr_t a2
#define SJ_P4   SJ_P3, uintptr_t a3
#define SJ_P5   SJ_P4, uintptr_t a4
#define SJ_P6   SJ_P5, uintptr_t a5
#define SJ_P7   SJ_P6, uintptr_t a6
#define SJ_P8   SJ_P7, uintptr_t a7
#define SJ_P9   SJ_P8, uintptr_t a8
#define SJ_P10  SJ_P9, uintptr_t a9

#define SJ_A0
#define SJ_A1   a0
#define SJ_A2   SJ_A1, a1
#define SJ_A3   SJ_A2, a2
#define SJ_A4   SJ_A3, a3
#define SJ_A5   SJ_A4, a4
#define SJ_A6   SJ_A5, a5
#define SJ_A7   SJ_A6, a6
#define SJ_A8   SJ_A7, a7
#define SJ_A9   SJ_A8, a8
#define SJ_A10  SJ_A9, a9

#define SJ_DEFINE_FN_TYPE(arity) \
  typedef uintptr_t (*sj_dbghelp_fn##arity##_t)(SJ_P##arity);

SJ_DEFINE_FN_TYPE(0)
SJ_DEFINE_FN_TYPE(1)
SJ_DEFINE_FN_TYPE(2)
SJ_DEFINE_FN_TYPE(3)
SJ_DEFINE_FN_TYPE(4)
SJ_DEFINE_FN_TYPE(5)
SJ_DEFINE_FN_TYPE(6)
SJ_DEFINE_FN_TYPE(7)
SJ_DEFINE_FN_TYPE(8)
SJ_DEFINE_FN_TYPE(9)
SJ_DEFINE_FN_TYPE(10)

#define SJ_DBGHELP_DEFINE_STUB_IMPL(idx, name, arity) \
  static SJ_PROXY_NOINLINE uintptr_t \
  sj_dbghelp_call_slow_##name(SJ_P##arity) \
  { \
    sj_dbghelp_fn##arity##_t fn = \
        (sj_dbghelp_fn##arity##_t)sj_resolve_dbghelp((uint32_t)(idx)); \
    if (fn != NULL) { \
      SJ_PROXY_MUSTTAIL return fn(SJ_A##arity); \
    } \
    return 0; \
  } \
  uintptr_t sj_dbghelp_stub_##name(SJ_P##arity); \
  uintptr_t sj_dbghelp_stub_##name(SJ_P##arity) \
  { \
    sj_dbghelp_fn##arity##_t fn = \
        (sj_dbghelp_fn##arity##_t)g_dbghelp_procs[(idx)]; \
    if (SJ_PROXY_LIKELY(fn != NULL)) { \
      SJ_PROXY_MUSTTAIL return fn(SJ_A##arity); \
    } \
    SJ_PROXY_MUSTTAIL return sj_dbghelp_call_slow_##name(SJ_A##arity); \
  }

#define SJ_DBGHELP_DEFINE_STUB(idx, name, arity) \
  SJ_DBGHELP_DEFINE_STUB_IMPL(idx, name, arity)

SJ_DBGHELP_EXPORTS(SJ_DBGHELP_DEFINE_STUB)
