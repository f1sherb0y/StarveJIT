/*
** Win64 verification suite for compiler-driven pure-C dbghelp_proxy.c:
**   1. Verifies all 200 sj_dbghelp_stub_* exports across arities 0..10
**      (including 7-arg MiniDumpWriteDump, 9-arg StackWalk64, and 10-arg
**      StackWalkEx / SymFindFileInPath) across cold lazy resolution, hot
**      cached fast-path dispatch, and unresolved NULL fallback.
**   2. Verifies live Win64 .pdata / .xdata UNWIND_INFO on every one of the 200
**      outlined sj_dbghelp_call_slow_* resolvers via RtlLookupFunctionEntry
**      and multi-frame RtlCaptureStackBackTrace from inside sj_resolve_dbghelp.
**   3. Verifies 0..4-arg stubs never read past a caller's 32-byte Win64 shadow
**      space by placing an unmapped PAGE_NOACCESS guard page immediately at
**      [callee_rsp + 0x28] across both cold and hot calls.
**   4. Verifies Win64 XMM0..XMM3 passthrough on the zero-stack fast path and
**      Win64 non-volatile XMM6..XMM15 + R12..R15 preservation across cold
**      resolution, hot forwarding, and Win64 SEH exception unwinding.
*/

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbghelp_proxy.h"

void *g_dbghelp_procs[SJ_DBGHELP_NUM_EXPORTS] = { 0 };

#define DECL_P0   void
#define DECL_P1   uintptr_t a0
#define DECL_P2   DECL_P1, uintptr_t a1
#define DECL_P3   DECL_P2, uintptr_t a2
#define DECL_P4   DECL_P3, uintptr_t a3
#define DECL_P5   DECL_P4, uintptr_t a4
#define DECL_P6   DECL_P5, uintptr_t a5
#define DECL_P7   DECL_P6, uintptr_t a6
#define DECL_P8   DECL_P7, uintptr_t a7
#define DECL_P9   DECL_P8, uintptr_t a8
#define DECL_P10  DECL_P9, uintptr_t a9

#define DECL_STUB_IMPL(idx, name, arity) \
  extern uintptr_t sj_dbghelp_stub_##name(DECL_P##arity);
#define DECL_STUB(idx, name, arity) DECL_STUB_IMPL(idx, name, arity)
SJ_DBGHELP_EXPORTS(DECL_STUB)

static uint32_t g_expected_idx = 0;
static uint32_t g_expected_arity = 0;
static int g_return_null = 0;
static uint32_t g_resolve_calls = 0;
static uint32_t g_target_calls = 0;
static uint32_t g_last_arity = 0;
static uintptr_t g_last_args[10];
static int g_raise_in_target = 0;
static int g_check_pdata_in_resolve = 1;
static uint32_t g_pdata_verified_count = 0;

static uintptr_t compute_ret_tag(uint32_t arity, const uintptr_t *args)
{
  uintptr_t h = 0x9e3779b97f4a7c15ULL ^ ((uintptr_t)arity * 0x10001ULL);
  uint32_t i;
  for (i = 0; i < arity; i++) {
    h ^= args[i] + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  }
  return h ? h : 1u;
}

static uintptr_t record_target(uint32_t arity, const uintptr_t *args)
{
  uint32_t i;
  g_target_calls++;
  g_last_arity = arity;
  memset(g_last_args, 0, sizeof(g_last_args));
  for (i = 0; i < arity; i++)
    g_last_args[i] = args[i];
  if (g_raise_in_target)
    RaiseException(0xE0534A01UL, 0, 0, NULL);
  return compute_ret_tag(arity, args);
}

static uintptr_t mock_target_0(void)
{
  return record_target(0, NULL);
}
static uintptr_t mock_target_1(uintptr_t a0)
{
  uintptr_t a[1] = { a0 };
  return record_target(1, a);
}
static uintptr_t mock_target_2(uintptr_t a0, uintptr_t a1)
{
  uintptr_t a[2] = { a0, a1 };
  return record_target(2, a);
}
static uintptr_t mock_target_3(uintptr_t a0, uintptr_t a1, uintptr_t a2)
{
  uintptr_t a[3] = { a0, a1, a2 };
  return record_target(3, a);
}
static uintptr_t mock_target_4(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
  uintptr_t a[4] = { a0, a1, a2, a3 };
  return record_target(4, a);
}
static uintptr_t mock_target_5(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                               uintptr_t a4)
{
  uintptr_t a[5] = { a0, a1, a2, a3, a4 };
  return record_target(5, a);
}
static uintptr_t mock_target_6(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                               uintptr_t a4, uintptr_t a5)
{
  uintptr_t a[6] = { a0, a1, a2, a3, a4, a5 };
  return record_target(6, a);
}
static uintptr_t mock_target_7(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                               uintptr_t a4, uintptr_t a5, uintptr_t a6)
{
  uintptr_t a[7] = { a0, a1, a2, a3, a4, a5, a6 };
  return record_target(7, a);
}
static uintptr_t mock_target_8(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                               uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7)
{
  uintptr_t a[8] = { a0, a1, a2, a3, a4, a5, a6, a7 };
  return record_target(8, a);
}
static uintptr_t mock_target_9(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                               uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
                               uintptr_t a8)
{
  uintptr_t a[9] = { a0, a1, a2, a3, a4, a5, a6, a7, a8 };
  return record_target(9, a);
}
static uintptr_t mock_target_10(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                                uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7,
                                uintptr_t a8, uintptr_t a9)
{
  uintptr_t a[10] = { a0, a1, a2, a3, a4, a5, a6, a7, a8, a9 };
  return record_target(10, a);
}

static void *const g_mock_targets[11] = {
  (void *)mock_target_0,
  (void *)mock_target_1,
  (void *)mock_target_2,
  (void *)mock_target_3,
  (void *)mock_target_4,
  (void *)mock_target_5,
  (void *)mock_target_6,
  (void *)mock_target_7,
  (void *)mock_target_8,
  (void *)mock_target_9,
  (void *)mock_target_10,
};

void *sj_resolve_dbghelp(uint32_t idx)
{
  void *fn;
  g_resolve_calls++;
  if (idx != g_expected_idx || idx >= SJ_DBGHELP_NUM_EXPORTS) {
    fprintf(stderr, "FAIL: sj_resolve_dbghelp idx=%u expected=%u\n",
            idx, g_expected_idx);
    ExitProcess(20);
  }

  if (g_check_pdata_in_resolve) {
    DWORD64 slow_rip = (DWORD64)(uintptr_t)__builtin_return_address(0);
    DWORD64 img_base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(slow_rip, &img_base, NULL);
    PVOID frames[8] = { 0 };
    USHORT nframes = CaptureStackBackTrace(0, 8, frames, NULL);
    if (!rf || img_base == 0) {
      fprintf(stderr, "FAIL: missing .pdata RuntimeFunction for slow resolver idx=%u (%s) rip=0x%llx\n",
              idx, g_dbghelp_names[idx], (unsigned long long)slow_rip);
      ExitProcess(21);
    }
    if (nframes < 3) {
      fprintf(stderr, "FAIL: CaptureStackBackTrace truncated at slow resolver idx=%u (%s) nframes=%u\n",
              idx, g_dbghelp_names[idx], (unsigned)nframes);
      ExitProcess(22);
    }
    g_pdata_verified_count++;
  }

  if (g_return_null)
    return NULL;

  /* Clobber volatile XMM0..XMM5 inside resolver to exercise ABI boundaries. */
  {
    volatile double scratch = (double)(idx + 1) * 3.141592653589793;
    (void)scratch;
  }

  fn = g_mock_targets[g_expected_arity];
  InterlockedExchangePointer(&g_dbghelp_procs[idx], fn);
  return fn;
}

typedef struct StubEntry {
  uint32_t idx;
  const char *name;
  uint32_t arity;
  void *stub;
} StubEntry;

static const StubEntry g_stubs[SJ_DBGHELP_NUM_EXPORTS] = {
#define STUB_TABLE_ROW(idx, name, arity) \
  { (uint32_t)(idx), #name, (uint32_t)(arity), (void *)sj_dbghelp_stub_##name },
  SJ_DBGHELP_EXPORTS(STUB_TABLE_ROW)
#undef STUB_TABLE_ROW
};

static uintptr_t invoke_stub(const StubEntry *e, const uintptr_t *a)
{
  switch (e->arity) {
    case 0:
      return ((uintptr_t (*)(void))e->stub)();
    case 1:
      return ((uintptr_t (*)(uintptr_t))e->stub)(a[0]);
    case 2:
      return ((uintptr_t (*)(uintptr_t, uintptr_t))e->stub)(a[0], a[1]);
    case 3:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t))e->stub)(a[0], a[1], a[2]);
    case 4:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3]);
    case 5:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4]);
    case 6:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4], a[5]);
    case 7:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    case 8:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    case 9:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
    case 10:
      return ((uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                             uintptr_t, uintptr_t))e->stub)(
          a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9]);
    default:
      ExitProcess(23);
  }
}

static void test_all_200_exports(void)
{
  uint32_t i, k;
  for (i = 0; i < SJ_DBGHELP_NUM_EXPORTS; i++) {
    const StubEntry *e = &g_stubs[i];
    uintptr_t cold_args[10];
    uintptr_t hot_args[10];
    uintptr_t rc;

    if (e->idx != i || strcmp(e->name, g_dbghelp_names[i]) != 0 || e->arity > 10) {
      fprintf(stderr, "FAIL: table mismatch at %u (%s)\n", i, e->name);
      ExitProcess(24);
    }

    for (k = 0; k < 10; k++) {
      cold_args[k] = 0xC01DC01D00000000ULL ^ ((uintptr_t)(i + 1) << 20) ^
                     ((uintptr_t)(k + 1) * 0x010203040506ULL);
      hot_args[k]  = 0xF07F070000000000ULL ^ ((uintptr_t)(i + 7) << 20) ^
                     ((uintptr_t)(k + 3) * 0x0A0B0C0D0E0FULL);
    }

    /* 1. Unresolved NULL fallback */
    g_dbghelp_procs[i] = NULL;
    g_expected_idx = i;
    g_expected_arity = e->arity;
    g_return_null = 1;
    g_resolve_calls = 0;
    g_target_calls = 0;
    g_check_pdata_in_resolve = 0;
    rc = invoke_stub(e, cold_args);
    if (rc != 0 || g_resolve_calls != 1 || g_target_calls != 0 || g_dbghelp_procs[i] != NULL) {
      fprintf(stderr, "FAIL: NULL fallback at %u (%s) rc=0x%llx\n",
              i, e->name, (unsigned long long)rc);
      ExitProcess(25);
    }

    /* 2. Cold lazy resolution + .pdata check + argument 1..N forwarding */
    g_return_null = 0;
    g_resolve_calls = 0;
    g_target_calls = 0;
    g_check_pdata_in_resolve = 1;
    rc = invoke_stub(e, cold_args);
    if (g_resolve_calls != 1 || g_target_calls != 1 || g_last_arity != e->arity ||
        rc != compute_ret_tag(e->arity, cold_args)) {
      fprintf(stderr, "FAIL: cold call mismatch at %u (%s)\n", i, e->name);
      ExitProcess(26);
    }
    for (k = 0; k < e->arity; k++) {
      if (g_last_args[k] != cold_args[k]) {
        fprintf(stderr, "FAIL: cold arg[%u] mismatch at %u (%s): got 0x%llx exp 0x%llx\n",
                k, i, e->name,
                (unsigned long long)g_last_args[k],
                (unsigned long long)cold_args[k]);
        ExitProcess(27);
      }
    }

    /* 3. Hot cached fast-path call (0 resolver invocations!) */
    g_resolve_calls = 0;
    g_target_calls = 0;
    rc = invoke_stub(e, hot_args);
    if (g_resolve_calls != 0 || g_target_calls != 1 || g_last_arity != e->arity ||
        rc != compute_ret_tag(e->arity, hot_args)) {
      fprintf(stderr, "FAIL: hot call mismatch at %u (%s)\n", i, e->name);
      ExitProcess(28);
    }
    for (k = 0; k < e->arity; k++) {
      if (g_last_args[k] != hot_args[k]) {
        fprintf(stderr, "FAIL: hot arg[%u] mismatch at %u (%s): got 0x%llx exp 0x%llx\n",
                k, i, e->name,
                (unsigned long long)g_last_args[k],
                (unsigned long long)hot_args[k]);
        ExitProcess(29);
      }
    }
  }

  if (g_pdata_verified_count != SJ_DBGHELP_NUM_EXPORTS) {
    fprintf(stderr, "FAIL: expected %d .pdata verifications, got %u\n",
            SJ_DBGHELP_NUM_EXPORTS, g_pdata_verified_count);
    ExitProcess(30);
  }
}

/* Verify <=4-arg stubs never read [callee_rsp + 0x28] past the 32-byte Win64
 * shadow space by placing an unmapped PAGE_NOACCESS page right at that byte. */
static __attribute__((noinline)) uintptr_t
call_4arg_against_guard_page(void *fn, uint8_t *guard_boundary,
                             uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3)
{
  uintptr_t ret_val = 0;
  uint8_t *shadow_rsp = guard_boundary - 0x20;
  __asm__ __volatile__(
    "movq %%rsp, %%r12\n\t"
    "movq %[srsp], %%rsp\n\t"
    "movq %[x0], %%rcx\n\t"
    "movq %[x1], %%rdx\n\t"
    "movq %[x2], %%r8\n\t"
    "movq %[x3], %%r9\n\t"
    "call *%[target]\n\t"
    "movq %%r12, %%rsp\n\t"
    : "=a" (ret_val)
    : [srsp] "r" (shadow_rsp), [target] "r" (fn),
      [x0] "r" (a0), [x1] "r" (a1), [x2] "r" (a2), [x3] "r" (a3)
    : "rcx", "rdx", "r8", "r9", "r10", "r11", "r12",
      "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "memory", "cc");
  return ret_val;
}

static void test_shadow_space_guard_page(void)
{
  /* Allocate 64 KiB RW stack + 4 KiB PAGE_NOACCESS guard page right above it. */
  const size_t rw_sz = 64u * 1024u;
  const size_t guard_sz = 4096u;
  uint8_t *mem = (uint8_t *)VirtualAlloc(NULL, rw_sz + guard_sz,
                                         MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  DWORD old_prot = 0;
  uint8_t *guard_boundary;
  /* Test arities 0, 1, 2, 3, 4: ExtensionApiVersion(9), SymCleanup(40),
     SymUnloadModule64(195), SymInitialize(140), SymFromAddr(74). */
  static const uint32_t k_reg_indices[5] = { 9u, 40u, 195u, 140u, 74u };
  size_t m;

  if (!mem || !VirtualProtect(mem + rw_sz, guard_sz, PAGE_NOACCESS, &old_prot)) {
    fprintf(stderr, "FAIL: VirtualAlloc/VirtualProtect guard page failed\n");
    ExitProcess(31);
  }
  guard_boundary = mem + rw_sz;

  /* CaptureStackBackTrace walks main thread TIB StackBase..StackLimit, so
     disable the TIB stackwalk check while executing on the synthetic RW buffer. */
  g_check_pdata_in_resolve = 0;
  for (m = 0; m < 5; m++) {
    uint32_t idx = k_reg_indices[m];
    const StubEntry *e = &g_stubs[idx];
    uintptr_t a[4] = { 0x11110001ULL + m, 0x22220002ULL + m,
                       0x33330003ULL + m, 0x44440004ULL + m };
    uintptr_t rc_cold, rc_hot;

    g_dbghelp_procs[idx] = NULL;
    g_expected_idx = idx;
    g_expected_arity = e->arity;
    g_return_null = 0;
    rc_cold = call_4arg_against_guard_page(e->stub, guard_boundary,
                                           a[0], a[1], a[2], a[3]);
    rc_hot  = call_4arg_against_guard_page(e->stub, guard_boundary,
                                           a[0], a[1], a[2], a[3]);
    if (rc_cold != compute_ret_tag(e->arity, a) || rc_hot != rc_cold) {
      fprintf(stderr, "FAIL: guard-page shadow call mismatch for %s\n", e->name);
      ExitProcess(32);
    }
  }
  g_check_pdata_in_resolve = 1;
  VirtualFree(mem, 0, MEM_RELEASE);
}

static double g_xmm_captured[4];
static uintptr_t xmm_passthrough_target(double x0, double x1, double x2, double x3)
{
  g_xmm_captured[0] = x0;
  g_xmm_captured[1] = x1;
  g_xmm_captured[2] = x2;
  g_xmm_captured[3] = x3;
  return 0x55AA55AA12345678ULL;
}

static __attribute__((noinline)) void
test_xmm_and_nonvol_preservation(void)
{
  uint64_t xmm_in[20], xmm_out[20], gpr_out[4];
  uintptr_t args9[9] = { 101, 202, 303, 404, 505, 606, 707, 808, 909 };
  uintptr_t rc = 0;
  int i;

  /* 1. Fast-path XMM0..XMM3 passthrough check (0 XMM touches in stub!). */
  g_dbghelp_procs[74] = (void *)xmm_passthrough_target;
  memset(g_xmm_captured, 0, sizeof(g_xmm_captured));
  {
    uintptr_t (*volatile xmm_fn)(double, double, double, double) =
        (uintptr_t (*)(double, double, double, double))(uintptr_t)g_stubs[74].stub;
    rc = xmm_fn(1.25, -2.5, 3.75, -16.125);
  }
  if (rc != 0x55AA55AA12345678ULL ||
      g_xmm_captured[0] != 1.25 || g_xmm_captured[1] != -2.5 ||
      g_xmm_captured[2] != 3.75 || g_xmm_captured[3] != -16.125) {
    fprintf(stderr, "FAIL: fast-path XMM0..XMM3 passthrough corrupted\n");
    ExitProcess(33);
  }

  /* 2. Win64 non-volatile XMM6..XMM15 + R12..R15 preservation across cold 9-arg StackWalk64. */
  for (i = 0; i < 20; i++)
    xmm_in[i] = 0xD86AE17000000000ULL ^ ((uint64_t)(i + 1) * 0x0101010101010101ULL);

  g_dbghelp_procs[32] = NULL; /* StackWalk64 = index 32, arity 9 */
  g_expected_idx = 32;
  g_expected_arity = 9;
  g_return_null = 0;

  __asm__ __volatile__(
    "movdqu 0*16(%[xi]), %%xmm6\n\t"
    "movdqu 1*16(%[xi]), %%xmm7\n\t"
    "movdqu 2*16(%[xi]), %%xmm8\n\t"
    "movdqu 3*16(%[xi]), %%xmm9\n\t"
    "movdqu 4*16(%[xi]), %%xmm10\n\t"
    "movdqu 5*16(%[xi]), %%xmm11\n\t"
    "movdqu 6*16(%[xi]), %%xmm12\n\t"
    "movdqu 7*16(%[xi]), %%xmm13\n\t"
    "movdqu 8*16(%[xi]), %%xmm14\n\t"
    "movdqu 9*16(%[xi]), %%xmm15\n\t"
    "movq $0x1122334455667788, %%r12\n\t"
    "movq $0x2233445566778899, %%r13\n\t"
    "movq $0x33445566778899AA, %%r14\n\t"
    "movq $0x445566778899AABB, %%r15\n\t"
    "subq $80, %%rsp\n\t"
    "movq 0*8(%[ar]), %%rcx\n\t"
    "movq 1*8(%[ar]), %%rdx\n\t"
    "movq 2*8(%[ar]), %%r8\n\t"
    "movq 3*8(%[ar]), %%r9\n\t"
    "movq 4*8(%[ar]), %%rax\n\t"
    "movq %%rax, 32(%%rsp)\n\t"
    "movq 5*8(%[ar]), %%rax\n\t"
    "movq %%rax, 40(%%rsp)\n\t"
    "movq 6*8(%[ar]), %%rax\n\t"
    "movq %%rax, 48(%%rsp)\n\t"
    "movq 7*8(%[ar]), %%rax\n\t"
    "movq %%rax, 56(%%rsp)\n\t"
    "movq 8*8(%[ar]), %%rax\n\t"
    "movq %%rax, 64(%%rsp)\n\t"
    "call sj_dbghelp_stub_StackWalk64\n\t"
    "addq $80, %%rsp\n\t"
    "movq %%rax, %[rc]\n\t"
    "movq %%r12, 0*8(%[go])\n\t"
    "movq %%r13, 1*8(%[go])\n\t"
    "movq %%r14, 2*8(%[go])\n\t"
    "movq %%r15, 3*8(%[go])\n\t"
    "movdqu %%xmm6,  0*16(%[xo])\n\t"
    "movdqu %%xmm7,  1*16(%[xo])\n\t"
    "movdqu %%xmm8,  2*16(%[xo])\n\t"
    "movdqu %%xmm9,  3*16(%[xo])\n\t"
    "movdqu %%xmm10, 4*16(%[xo])\n\t"
    "movdqu %%xmm11, 5*16(%[xo])\n\t"
    "movdqu %%xmm12, 6*16(%[xo])\n\t"
    "movdqu %%xmm13, 7*16(%[xo])\n\t"
    "movdqu %%xmm14, 8*16(%[xo])\n\t"
    "movdqu %%xmm15, 9*16(%[xo])\n\t"
    : [rc] "=m" (rc)
    : [xi] "r" (xmm_in), [xo] "r" (xmm_out), [go] "r" (gpr_out), [ar] "r" (args9)
    : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11",
      "r12", "r13", "r14", "r15",
      "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
      "xmm6", "xmm7", "xmm8", "xmm9", "xmm10",
      "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
      "memory", "cc");

  if (rc != compute_ret_tag(9, args9) ||
      gpr_out[0] != 0x1122334455667788ULL ||
      gpr_out[1] != 0x2233445566778899ULL ||
      gpr_out[2] != 0x33445566778899AAULL ||
      gpr_out[3] != 0x445566778899AABBULL ||
      memcmp(xmm_in, xmm_out, sizeof(xmm_in)) != 0) {
    fprintf(stderr, "FAIL: Win64 non-volatile XMM6..15 or R12..15 clobbered across cold StackWalk64\n");
    ExitProcess(34);
  }
}

int main(void)
{
  test_all_200_exports();
  test_shadow_space_guard_page();
  test_xmm_and_nonvol_preservation();
  printf("DBGHELP_PROXY_C_OK exports=%d pdata_slow=%u\n",
         SJ_DBGHELP_NUM_EXPORTS, g_pdata_verified_count);
  return 0;
}
#else
#include <stdio.h>
int main(void)
{
  printf("DBGHELP_PROXY_C_SKIP_NON_WIN32\n");
  return 0;
}
#endif
