/* Native Win64 regression test for STARVEJIT-1C / STARVEJIT-16:
 * Verifies that lj_err_unwind_win() immediately returns ExceptionContinueSearch
 * for hardware exceptions (0xC0000005, 0xC00000FD, etc.) in BOTH search and
 * unwind passes without touching L->base / frame_pc, while still unwinding
 * normal Lua errors cleanly through lua_pcall / pcall / xpcall.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "lj_obj.h"

#ifdef _WIN32
extern int lj_err_unwind_win(EXCEPTION_RECORD *rec, void *f,
                             CONTEXT *ctx, void *dispatch);

static volatile LONG g_veh_av_count = 0;
static volatile uintptr_t g_first_fault_addr = 0;
static volatile uintptr_t g_second_fault_addr = 0;

static LONG CALLBACK veh_observer(EXCEPTION_POINTERS *ep)
{
  if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
    LONG n = InterlockedIncrement(&g_veh_av_count);
    uintptr_t addr = (uintptr_t)ep->ExceptionRecord->ExceptionInformation[1];
    if (n == 1) {
      g_first_fault_addr = addr;
    } else if (n == 2) {
      g_second_fault_addr = addr;
      fprintf(stderr,
              "FAIL: secondary AV inside SEH! count=%ld first=0x%llx second=0x%llx rip=0x%llx\n",
              (long)n,
              (unsigned long long)g_first_fault_addr,
              (unsigned long long)g_second_fault_addr,
              (unsigned long long)ep->ContextRecord->Rip);
      fflush(stderr);
      ExitProcess(42);
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI uef_handler(EXCEPTION_POINTERS *ep)
{
  DWORD code = ep->ExceptionRecord->ExceptionCode;
  uintptr_t addr = (uintptr_t)ep->ExceptionRecord->ExceptionInformation[1];
  if (code == EXCEPTION_ACCESS_VIOLATION &&
      g_veh_av_count == 1 &&
      addr == (uintptr_t)0x50ULL) {
    printf("UEF_CLEAN: code=0x%08lx fault=0x%llx veh_av_count=%ld\n",
           (unsigned long)code, (unsigned long long)addr, (long)g_veh_av_count);
    printf("WIN64_SEH_AV_OK\n");
    fflush(stdout);
    ExitProcess(0);
  }
  fprintf(stderr, "FAIL: unexpected UEF code=0x%08lx fault=0x%llx veh_av_count=%ld\n",
          (unsigned long)code, (unsigned long long)addr, (long)g_veh_av_count);
  fflush(stderr);
  ExitProcess(43);
}

static int c_corrupt_and_av(lua_State *L)
{
  /* Corrupt the caller Lua frame's PC slot to an unmapped canonical address
   * (simulating a hardware AV while L->base / frame_pc is corrupted, as in
   * STARVEJIT-1C), then trigger a real hardware 0xC0000005 access violation. */
  TValue *frame = L->base - 1;
  volatile uintptr_t bad_addr = (uintptr_t)0x50ULL;
  frame->u64 = 0x0000000000000010ULL; /* FRAME_LUA (low 3 bits 0), unmapped PC */
  *(volatile uint64_t *)bad_addr = 1;
  return 0;
}

/* STARVEJIT-VW regression: OOM thrown inside lj_trace_exit (stack growth outside
 * trace_exit_cp) MUST unwind cleanly via vm_trace_exit_call on Win64 SEH without
 * reading ExitState floats (0x3c88a62c3c88a62c) as lua_State* and while preserving
 * all Win64 non-volatile XMM6..XMM15 and R12..R15 registers! */
typedef struct WinTraceOomAlloc {
  int arm_oom;
  int oom_fired;
} WinTraceOomAlloc;

static void *win_trace_oom_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  WinTraceOomAlloc *oa = (WinTraceOomAlloc *)ud;
  if (nsize == 0) {
    free(ptr);
    return NULL;
  }
  if (oa->arm_oom && nsize > osize) {
    oa->oom_fired++;
    return NULL;
  }
  return realloc(ptr, nsize);
}

static int c_win_leaf_inc(lua_State *L)
{
  lua_Number x = lua_tonumber(L, 1);
  lua_pushnumber(L, x + 1.0);
  return 1;
}

static int c_win_arm_exit_oom(lua_State *L)
{
  WinTraceOomAlloc *oa = (WinTraceOomAlloc *)lua_touserdata(L, lua_upvalueindex(1));
  oa->arm_oom = 1;
  return 0;
}

static __attribute__((noinline)) int call_pcall_with_win64_nonvol_sentinels(lua_State *L)
{
  uint64_t xmm_before[20];
  uint64_t xmm_after[20];
  uint64_t gpr_after[4];
  int rc, i;
  for (i = 0; i < 20; i++)
    xmm_before[i] = 0x3c88a62c3c88a62cULL ^ ((uint64_t)i * 0x0101010101010101ULL);

  __asm__ __volatile__(
    "movdqu 0*16(%[xb]), %%xmm6\n\t"
    "movdqu 1*16(%[xb]), %%xmm7\n\t"
    "movdqu 2*16(%[xb]), %%xmm8\n\t"
    "movdqu 3*16(%[xb]), %%xmm9\n\t"
    "movdqu 4*16(%[xb]), %%xmm10\n\t"
    "movdqu 5*16(%[xb]), %%xmm11\n\t"
    "movdqu 6*16(%[xb]), %%xmm12\n\t"
    "movdqu 7*16(%[xb]), %%xmm13\n\t"
    "movdqu 8*16(%[xb]), %%xmm14\n\t"
    "movdqu 9*16(%[xb]), %%xmm15\n\t"
    "movq $0x3c88a62c11111111, %%r12\n\t"
    "movq $0x3c88a62c22222222, %%r13\n\t"
    "movq $0x3c88a62c3c88a62c, %%r14\n\t"
    "movq $0x3c88a62c44444444, %%r15\n\t"
    "movq %[st], %%rcx\n\t"
    "xorl %%edx, %%edx\n\t"
    "movl $1, %%r8d\n\t"
    "xorl %%r9d, %%r9d\n\t"
    "subq $32, %%rsp\n\t"
    "call lua_pcall\n\t"
    "addq $32, %%rsp\n\t"
    "movl %%eax, %[rc]\n\t"
    "movq %%r12, 0*8(%[ga])\n\t"
    "movq %%r13, 1*8(%[ga])\n\t"
    "movq %%r14, 2*8(%[ga])\n\t"
    "movq %%r15, 3*8(%[ga])\n\t"
    "movdqu %%xmm6,  0*16(%[xa])\n\t"
    "movdqu %%xmm7,  1*16(%[xa])\n\t"
    "movdqu %%xmm8,  2*16(%[xa])\n\t"
    "movdqu %%xmm9,  3*16(%[xa])\n\t"
    "movdqu %%xmm10, 4*16(%[xa])\n\t"
    "movdqu %%xmm11, 5*16(%[xa])\n\t"
    "movdqu %%xmm12, 6*16(%[xa])\n\t"
    "movdqu %%xmm13, 7*16(%[xa])\n\t"
    "movdqu %%xmm14, 8*16(%[xa])\n\t"
    "movdqu %%xmm15, 9*16(%[xa])\n\t"
    : [rc] "=m" (rc)
    : [st] "r" (L), [xb] "r" (xmm_before), [xa] "r" (xmm_after), [ga] "r" (gpr_after)
    : "rax", "rcx", "rdx", "r8", "r9", "r10", "r11",
      "r12", "r13", "r14", "r15",
      "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5",
      "xmm6", "xmm7", "xmm8", "xmm9", "xmm10",
      "xmm11", "xmm12", "xmm13", "xmm14", "xmm15",
      "memory", "cc");

  if (gpr_after[0] != 0x3c88a62c11111111ULL ||
      gpr_after[1] != 0x3c88a62c22222222ULL ||
      gpr_after[2] != 0x3c88a62c3c88a62cULL ||
      gpr_after[3] != 0x3c88a62c44444444ULL ||
      memcmp(xmm_before, xmm_after, sizeof(xmm_before)) != 0) {
    fprintf(stderr, "FAIL STARVEJIT-VW: Win64 non-volatile GPR/XMM clobbered across trace-exit OOM unwind!\n");
    ExitProcess(44);
  }
  return rc;
}

static int test_starvejit_vw_trace_exit_oom(int skip_direct)
{
  WinTraceOomAlloc oa;
  lua_State *Lo;
  int rc;

  /* Also verify lj_err_unwind_win rejects a non-CFRAME EstablisherFrame whose
   * SAVE_L slot contains packed FP32 0x3c88a62c3c88a62c (STARVEJIT-VW defense-in-depth). */
  if (!skip_direct) {
    uint64_t fake_cf[20];
    EXCEPTION_RECORD rec;
    int r_search, r_unw;
    memset(fake_cf, 0, sizeof(fake_cf));
    fake_cf[13] = 0x3c88a62c3c88a62cULL; /* SAVE_L offset on Win64 */
    memset(&rec, 0, sizeof(rec));
    rec.ExceptionCode = 0xe24c4a00U | (DWORD)LUA_ERRMEM;
    rec.ExceptionFlags = 0;
    r_search = lj_err_unwind_win(&rec, fake_cf, NULL, NULL);
    rec.ExceptionFlags = 2; /* EH_UNWINDING */
    r_unw = lj_err_unwind_win(&rec, fake_cf, NULL, NULL);
    if (r_search != 1 || r_unw != 1) {
      fprintf(stderr, "FAIL STARVEJIT-VW invalid SAVE_L guard: r_search=%d r_unw=%d\n",
              r_search, r_unw);
      return 1;
    }
  }

  memset(&oa, 0, sizeof(oa));
  Lo = lua_newstate(win_trace_oom_allocf, &oa);
  if (!Lo) return 1;
  luaL_openlibs(Lo);
  lua_pushcfunction(Lo, c_win_leaf_inc);
  lua_setglobal(Lo, "c_win_leaf_inc");
  lua_pushlightuserdata(Lo, &oa);
  lua_pushcclosure(Lo, c_win_arm_exit_oom, 1);
  lua_setglobal(Lo, "c_win_arm_exit_oom");
  if (luaL_dostring(Lo,
        "function hot_trace()\n"
        "  local s = 0\n"
        "  for i = 1, 150 do s = s + c_win_leaf_inc(i) end\n"
        "  return s\n"
        "end\n"
        "for k = 1, 5 do assert(hot_trace() == 11475) end\n") != 0) {
    lua_close(Lo);
    return 1;
  }
  if (luaL_loadstring(Lo,
        "local function dive(d)\n"
        "  if d <= 0 then\n"
        "    c_win_arm_exit_oom()\n"
        "    return hot_trace()\n"
        "  end\n"
        "  return 1 + dive(d - 1)\n"
        "end\n"
        "return dive(18)\n") != 0) {
    lua_close(Lo);
    return 1;
  }
  rc = call_pcall_with_win64_nonvol_sentinels(Lo);
  oa.arm_oom = 0;
  if (oa.oom_fired < 1 || rc != LUA_ERRMEM ||
      !lua_isstring(Lo, -1) || !strstr(lua_tostring(Lo, -1), "not enough memory")) {
    fprintf(stderr, "FAIL STARVEJIT-VW trace-exit OOM: fired=%d rc=%d err=%s\n",
            oa.oom_fired, rc, lua_tostring(Lo, -1));
    lua_close(Lo);
    return 1;
  }
  lua_pop(Lo, 1);
  if (luaL_dostring(Lo, "local s = 0; for i = 1, 50 do s = s + i end; assert(s == 1275)") != 0) {
    lua_close(Lo);
    return 1;
  }
  lua_close(Lo);
  printf("TRACE_EXIT_OOM_WIN64_UNWIND_OK\n");
  return 0;
}

/* Real Win64 SEH __try/__except wrapper using .seh_handler + RtlUnwindEx so
 * hardware 0xC0000005 access violations thrown inside lua_pcall genuinely run
 * the Win64 SEH unwind pass across sj_cvm_enter_raw / lj_err_unwind_win. */
#define TEST_SEH_CAUGHT_AV 0x5E40A7

extern int sj_test_seh_try_catch_av(int (*fn)(void *), void *arg);

int sj_test_seh_av_handler(EXCEPTION_RECORD *rec, void *establisher_frame,
                           CONTEXT *ctx, void *dispatch_raw)
{
  typedef struct TestDispCtx {
    ULONG64 ControlPc;
    ULONG64 ImageBase;
    PRUNTIME_FUNCTION FunctionEntry;
    ULONG64 EstablisherFrame;
    ULONG64 TargetIp;
    PCONTEXT ContextRecord;
    void (*LanguageHandler)(void);
    PVOID HandlerData;
    PUNWIND_HISTORY_TABLE HistoryTable;
    ULONG ScopeIndex;
    ULONG Fill0;
  } TestDispCtx;
  UNUSED(ctx);
  if (!(rec->ExceptionFlags & 6u) &&
      rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION &&
      dispatch_raw != NULL) {
    TestDispCtx *disp = (TestDispCtx *)dispatch_raw;
    void *landing_ip = *(void **)((char *)establisher_frame + 32);
    RtlUnwindEx(establisher_frame, landing_ip, rec,
                (PVOID)(intptr_t)TEST_SEH_CAUGHT_AV,
                disp->ContextRecord, disp->HistoryTable);
  }
  return 1; /* ExceptionContinueSearch */
}

__asm__(
  ".text\n"
  ".p2align 4\n"
  ".globl sj_test_seh_try_catch_av\n"
  ".seh_proc sj_test_seh_try_catch_av\n"
  "sj_test_seh_try_catch_av:\n\t"
  ".seh_handler sj_test_seh_av_handler, @except, @unwind\n\t"
  "pushq %rbp\n\t.seh_pushreg %rbp\n\t"
  "pushq %r15\n\t.seh_pushreg %r15\n\t"
  "pushq %r14\n\t.seh_pushreg %r14\n\t"
  "pushq %r13\n\t.seh_pushreg %r13\n\t"
  "pushq %r12\n\t.seh_pushreg %r12\n\t"
  "pushq %rsi\n\t.seh_pushreg %rsi\n\t"
  "pushq %rdi\n\t.seh_pushreg %rdi\n\t"
  "pushq %rbx\n\t.seh_pushreg %rbx\n\t"
  "subq $40, %rsp\n\t"
  ".seh_stackalloc 40\n\t"
  ".seh_endprologue\n\t"
  "leaq 1f(%rip), %rax\n\t"
  "movq %rax, 32(%rsp)\n\t"
  "movq %rcx, %rax\n\t"
  "movq %rdx, %rcx\n\t"
  "callq *%rax\n\t"
  "nop\n"
  "1:\n\t"
  "nop\n\t"
  "addq $40, %rsp\n\t"
  "popq %rbx\n\t"
  "popq %rdi\n\t"
  "popq %rsi\n\t"
  "popq %r12\n\t"
  "popq %r13\n\t"
  "popq %r14\n\t"
  "popq %r15\n\t"
  "popq %rbp\n\t"
  "retq\n\t"
  ".seh_endproc\n"
);

static int c_thr_lua_error(lua_State *L)
{
  int tid = (int)luaL_checkinteger(L, 1);
  return luaL_error(L, "thr_lua_err_%d", tid);
}

static int c_thr_trigger_av(lua_State *L)
{
  TValue *frame = L->base - 1;
  volatile uintptr_t bad_addr = (uintptr_t)0x58ULL;
  frame->u64 = 0x0000000000000010ULL;
  *(volatile uint64_t *)bad_addr = 1;
  return 0;
}

static int run_lua_av_body(void *arg)
{
  lua_State *Lav = (lua_State *)arg;
  lua_pushcfunction(Lav, c_thr_trigger_av);
  lua_setglobal(Lav, "c_thr_trigger_av");
  if (luaL_loadstring(Lav, "local function f() return c_thr_trigger_av() end; return f()") != 0)
    return -1;
  return lua_pcall(Lav, 0, 0, 0);
}

typedef struct SeqThrCtx {
  int idx;
  int ok;
} SeqThrCtx;

static DWORD WINAPI seq_seh_thread_proc(LPVOID param)
{
  SeqThrCtx *ctx = (SeqThrCtx *)param;
  lua_State *L = luaL_newstate();
  lua_State *Lav = luaL_newstate();
  int rc;
  if (!L || !Lav) {
    if (L) lua_close(L);
    if (Lav) lua_close(Lav);
    return 10;
  }
  luaL_openlibs(L);

  /* 1. Catch a real Lua luaL_error via Win64 SEH lua_pcall + run a JIT loop. */
  lua_pushcfunction(L, c_thr_lua_error);
  lua_pushinteger(L, ctx->idx);
  rc = lua_pcall(L, 1, 0, 0);
  if (rc != LUA_ERRRUN || !lua_isstring(L, -1) ||
      !strstr(lua_tostring(L, -1), "thr_lua_err_")) {
    lua_close(L);
    return 11;
  }
  lua_pop(L, 1);

  if (luaL_dostring(L,
        "local s = 0\n"
        "for i = 1, 90 do if i == 70 then s = s + 3 else s = s + i end end\n"
        "assert(s == 4028)\n") != 0) {
    lua_close(L);
    return 12;
  }

  /* 2. Catch a real hardware 0xC0000005 AV inside lua_pcall via outer Win64 SEH
   *    RtlUnwindEx unwinding across sj_cvm_enter_raw / lj_err_unwind_win. */
  rc = sj_test_seh_try_catch_av(run_lua_av_body, Lav);
  if (rc != TEST_SEH_CAUGHT_AV) {
    lua_close(L);
    return 13;
  }

  /* 3. Verify the SAME OS thread still catches Lua errors & runs JIT traces
   *    cleanly after the hardware AV SEH unwind! */
  lua_pushcfunction(L, c_thr_lua_error);
  lua_pushinteger(L, ctx->idx + 1000);
  rc = lua_pcall(L, 1, 0, 0);
  if (rc != LUA_ERRRUN || !lua_isstring(L, -1) ||
      !strstr(lua_tostring(L, -1), "thr_lua_err_")) {
    lua_close(L);
    return 14;
  }
  lua_pop(L, 1);

  lua_close(L);
  ctx->ok = 1;
  return 0;
}

static int test_320_sequential_threads_seh(void)
{
  int i;
  for (i = 1; i <= 320; i++) {
    SeqThrCtx ctx;
    HANDLE h;
    DWORD exit_code = 99;
    ctx.idx = i;
    ctx.ok = 0;
    h = CreateThread(NULL, 131072, seq_seh_thread_proc, &ctx,
                     STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!h) {
      fprintf(stderr, "FAIL CreateThread at iter %d (err=%lu)\n",
              i, (unsigned long)GetLastError());
      return 1;
    }
    if (WaitForSingleObject(h, 30000) != WAIT_OBJECT_0 ||
        !GetExitCodeThread(h, &exit_code) ||
        exit_code != 0 || ctx.ok != 1) {
      fprintf(stderr, "FAIL 320-thread SEH at iter %d: code=%lu ok=%d\n",
              i, (unsigned long)exit_code, ctx.ok);
      CloseHandle(h);
      return 1;
    }
    CloseHandle(h);
  }
  printf("WIN64_320_THREADS_SEH_OK\n");
  return 0;
}

int main(int argc, char **argv)
{
  int skip_direct = (argc > 1 && strcmp(argv[1], "--skip-direct") == 0);
  lua_State *L = luaL_newstate();
  if (!L) { fprintf(stderr, "luaL_newstate failed\n"); return 1; }
  luaL_openlibs(L);

  /* 1. Verify normal Lua error / pcall / xpcall unwinding still works on Win64. */
  if (luaL_dostring(L,
        "local ok, err = pcall(function() error('boom_pcall') end)\n"
        "assert(not ok and tostring(err):find('boom_pcall', 1, true))\n"
        "local ok2, err2 = xpcall(function() error('boom_xpcall') end, function(e) return 'caught:'..tostring(e) end)\n"
        "assert(not ok2 and tostring(err2):find('caught:', 1, true))\n"
        "local function f(n) if n == 0 then error('deep_err') end return 1 + f(n - 1) end\n"
        "local ok3, err3 = pcall(f, 50)\n"
        "assert(not ok3 and tostring(err3):find('deep_err', 1, true))\n") != 0) {
    fprintf(stderr, "FAIL Lua error test: %s\n", lua_tostring(L, -1));
    return 2;
  }
  /* Verify top-level lua_pcall catches Lua error cleanly. */
  luaL_loadstring(L, "error('top_err')");
  if (lua_pcall(L, 0, 0, 0) != LUA_ERRRUN ||
      !strstr(lua_tostring(L, -1), "top_err")) {
    fprintf(stderr, "FAIL top-level lua_pcall\n");
    return 3;
  }
  lua_pop(L, 1);
  printf("LUA_ERROR_UNWIND_OK\n");

  if (test_starvejit_vw_trace_exit_oom(skip_direct) != 0)
    return 6;

  if (test_320_sequential_threads_seh() != 0)
    return 7;

  /* 2. Directly verify lj_err_unwind_win unwind pass (EH_UNWINDING) returns
   *    ExceptionContinueSearch (1) for hardware exceptions without dereferencing cf/L. */
  if (!skip_direct) {
    EXCEPTION_RECORD rec;
    memset(&rec, 0, sizeof(rec));
    rec.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    rec.ExceptionFlags = 2; /* EH_UNWINDING */
    int r1 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    rec.ExceptionCode = EXCEPTION_STACK_OVERFLOW;
    rec.ExceptionFlags = 6; /* EH_UNWINDING | EH_EXIT_UNWIND */
    int r2 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    rec.ExceptionCode = EXCEPTION_INT_DIVIDE_BY_ZERO;
    rec.ExceptionFlags = 0; /* search pass */
    int r3 = lj_err_unwind_win(&rec, (void *)(uintptr_t)0xdead0000ULL, NULL, NULL);
    if (r1 != 1 || r2 != 1 || r3 != 1) {
      fprintf(stderr, "FAIL direct lj_err_unwind_win check: r1=%d r2=%d r3=%d\n", r1, r2, r3);
      return 4;
    }
    printf("DIRECT_UNWIND_PASS_OK\n");
  }

  /* 3. Live Win64 SEH dispatch test: trigger real 0xC0000005 inside lua_pcall
   *    with corrupted L->base[-1], verifying lj_err_unwind_win does NOT recurse
   *    and control reaches UEF with veh_av_count == 1 and exact original fault addr. */
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  AddVectoredExceptionHandler(1, veh_observer);
  SetUnhandledExceptionFilter(uef_handler);

  lua_pushcfunction(L, c_corrupt_and_av);
  lua_setglobal(L, "c_corrupt_and_av");
  luaL_loadstring(L, "local function wrap() return c_corrupt_and_av() end; return wrap()");
  (void)lua_pcall(L, 0, 0, 0);

  fprintf(stderr, "FAIL: expected AV to reach UEF\n");
  return 5;
}
#else
int main(void)
{
  printf("WIN64_SEH_AV_SKIP_NON_WIN32\n");
  return 0;
}
#endif
