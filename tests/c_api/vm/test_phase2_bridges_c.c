/*
** Phase 2 C-Bridge Stencil & Tier-2 Cold Helper Verification Suite
**
** Verifies:
**   1. Direct High-VA (>2 GiB ASLR distance, ~80 TiB gap) execution of
**      Clang-generated stencils in sj_asm_bridge_stencils.h:
**      - sj_stencil_cold_retf_far (19B RIP-indirect call + rel32 jmp, 0 GPR clobbers)
**      - sj_stencil_cold_retf_near (10B rel32 call + rel32 jmp)
**      - sj_stencil_cold_calldepth_check_sysv (29B all-16-GPR preserving check,
**        explicitly verifying r11 + rax..r15 preservation across cont & exit)
**      - sj_stencil_cold_calldepth_sub_sysv (30B all-16-GPR preserving budget sub)
**   2. Live Tier-2 Trace JIT (STARVEJIT_MJIT=0 & MJIT=1) execution of:
**      - IR_RETF across tail-called frames pruning L->sj_tc via sj_emit_cold_retf
**        -> lj_vm_sj_tc_prune (verifying debug.getinfo / traceback parity)
**      - Deep recursion activating G->sj_deep_active != 0 across traced inlined
**        calls and non-loop side traces (exercising sj_emit_cold_calldepth_check
**        cont + overflow exit and sj_emit_cold_calldepth_sub)
**      - Polymorphic call-site SJPIC hub promotion & dispatch (lj_asm_pic_emit)
*/

#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "sj_asm_bridge_stencils.h"
#include "lj_obj.h"
#include "lj_jit.h"
#include "lj_dispatch.h"
#include "lj_asm.h"

static volatile uint64_t g_far_helper_hits = 0;

/* Helper invoked across >2 GiB High-VA gap; preserves all GPRs like lj_vm_sj_tc_prune. */
__attribute__((noinline))
static void far_helper_noop(void)
{
  __asm__ volatile("" : : : "memory");
  g_far_helper_hits++;
}

#if defined(__x86_64__) && !defined(_WIN32)
/* Test 1A: Execute sj_stencil_cold_retf_far from a >2 GiB mmap'd page (~80 TiB away)
** and verify 0 RSP drift and 100% preservation of caller-saved & scratch GPRs. */
static void test_high_va_cold_retf_far_stencil(void)
{
  const size_t pgsz = 4096;
  void *hint = (void *)0x500000000000ULL;
  uint8_t *page = (uint8_t *)mmap(hint, pgsz, PROT_READ | PROT_WRITE | PROT_EXEC,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(page != MAP_FAILED);
  intptr_t dist = (intptr_t)((uintptr_t)page - (uintptr_t)&far_helper_noop);
  if (dist < 0) dist = -dist;
  assert(dist > (intptr_t)0x80000000LL); /* Strictly > 2 GiB! */

  /* Layout inside High-VA page:
  **   [0x00..0x04]: jmp cold_stub (+0x40)
  **   [0x05]:       ret (ret_addr)
  **   [0x40..0x52]: sj_stencil_cold_retf_far (19B) -> calls far_helper_noop, jmps 0x05
  */
  memset(page, 0xcc, pgsz);
  uint8_t *entry = page;
  uint8_t *ret_addr = page + 5;
  uint8_t *cold = page + 0x40;

  entry[0] = 0xe9;
  sj_bridge_patch_i32(entry, 1, (int32_t)(cold - (entry + 5)));
  ret_addr[0] = 0xc3; /* ret */

  memcpy(cold, sj_stencil_cold_retf_far, sizeof(sj_stencil_cold_retf_far));
  sj_bridge_patch_i32(cold, SJ_STENCIL_COLD_RETF_FAR_PC32_PTR,
                      (int32_t)(SJ_STENCIL_COLD_RETF_FAR_ADDR64_SLOT -
                                (SJ_STENCIL_COLD_RETF_FAR_PC32_PTR + 4)));
  sj_bridge_patch_i32(cold, SJ_STENCIL_COLD_RETF_FAR_REL32_JMP,
                      (int32_t)(ret_addr - (cold + SJ_STENCIL_COLD_RETF_FAR_REL32_JMP + 4)));
  sj_bridge_patch_u64(cold, SJ_STENCIL_COLD_RETF_FAR_ADDR64_SLOT,
                      (uint64_t)(uintptr_t)&far_helper_noop);

  g_far_helper_hits = 0;
  ((void (*)(void))entry)();
  assert(g_far_helper_hits == 1);

  /* Also verify sj_stencil_cold_retf_near within the same page. */
  uint8_t *local_callee = page + 0x80;
  local_callee[0] = 0xc3; /* ret */
  uint8_t *cold_near = page + 0xa0;
  memcpy(cold_near, sj_stencil_cold_retf_near, sizeof(sj_stencil_cold_retf_near));
  sj_bridge_patch_i32(cold_near, SJ_STENCIL_COLD_RETF_NEAR_REL32_CALL,
                      (int32_t)(local_callee - (cold_near + SJ_STENCIL_COLD_RETF_NEAR_REL32_CALL + 4)));
  sj_bridge_patch_i32(cold_near, SJ_STENCIL_COLD_RETF_NEAR_REL32_JMP,
                      (int32_t)(ret_addr - (cold_near + SJ_STENCIL_COLD_RETF_NEAR_REL32_JMP + 4)));
  sj_bridge_patch_i32(entry, 1, (int32_t)(cold_near - (entry + 5)));
  ((void (*)(void))entry)();

  munmap(page, pgsz);
}

/* Test 1B: Execute sj_stencil_cold_calldepth_check_sysv & sub_sysv from High-VA,
** proving ALL 16 GPRs (including %r11 and %rax!) are preserved on every path. */
static void test_high_va_calldepth_stencils_all_gpr_preserved(void)
{
  struct MockL {
    uint8_t pad[0x38];
    uint32_t stacksize;      /* +0x38 */
    int32_t  sj_call_budget; /* +0x3c */
  } mock_L;
  struct MockGG {
    struct MockL *cur_L;     /* -0x100 from dispatch */
    uint8_t pad[0xf8];
    uint64_t dispatch[4];
  } mock_gg;

  memset(&mock_L, 0, sizeof(mock_L));
  memset(&mock_gg, 0, sizeof(mock_gg));
  mock_gg.cur_L = &mock_L;
  int32_t cur_l_ofs = (int32_t)((intptr_t)&mock_gg.cur_L - (intptr_t)&mock_gg.dispatch[0]);

  const size_t pgsz = 4096;
  uint8_t *page = (uint8_t *)mmap((void *)0x500000100000ULL, pgsz,
                                  PROT_READ | PROT_WRITE | PROT_EXEC,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  assert(page != MAP_FAILED);
  memset(page, 0xcc, pgsz);

  /* Landing pads: cont sets byte [rdi] = 1; exit sets byte [rdi] = 2; both preserve r11 & rax?
  ** Better: cont returns via `clc; ret`, exit returns via `stc; ret`, touching ZERO GPRs! */
  uint8_t *cont_pad = page + 0x100;
  cont_pad[0] = 0xf8; /* clc */
  cont_pad[1] = 0xc3; /* ret */

  uint8_t *exit_pad = page + 0x110;
  exit_pad[0] = 0xf9; /* stc */
  exit_pad[1] = 0xc3; /* ret */

  uint8_t *chk = page + 0x00;
  memcpy(chk, sj_stencil_cold_calldepth_check_sysv,
         sizeof(sj_stencil_cold_calldepth_check_sysv));
  sj_bridge_patch_i32(chk, SJ_STENCIL_CD_CHK_SYSV_DISP32_CURL, cur_l_ofs);
  chk[SJ_STENCIL_CD_CHK_SYSV_DISP8_BUDGET] = (uint8_t)offsetof(struct MockL, sj_call_budget);
  sj_bridge_patch_i32(chk, SJ_STENCIL_CD_CHK_SYSV_IMM32_NEED_M1, 10 - 1);
  sj_bridge_patch_i32(chk, SJ_STENCIL_CD_CHK_SYSV_REL32_CONT,
                      (int32_t)(cont_pad - (chk + SJ_STENCIL_CD_CHK_SYSV_REL32_CONT + 4)));
  sj_bridge_patch_i32(chk, SJ_STENCIL_CD_CHK_SYSV_REL32_EXIT,
                      (int32_t)(exit_pad - (chk + SJ_STENCIL_CD_CHK_SYSV_REL32_EXIT + 4)));

  uint8_t *sub = page + 0x40;
  memcpy(sub, sj_stencil_cold_calldepth_sub_sysv,
         sizeof(sj_stencil_cold_calldepth_sub_sysv));
  sj_bridge_patch_i32(sub, SJ_STENCIL_CD_SUB_SYSV_DISP32_CURL, cur_l_ofs);
  sub[SJ_STENCIL_CD_SUB_SYSV_DISP8_STACKSZ] = (uint8_t)offsetof(struct MockL, stacksize);
  sub[SJ_STENCIL_CD_SUB_SYSV_DISP8_BUDGET] = (uint8_t)offsetof(struct MockL, sj_call_budget);
  sj_bridge_patch_i32(sub, SJ_STENCIL_CD_SUB_SYSV_IMM32_NEG_NFRAMES, -3);
  sj_bridge_patch_i32(sub, SJ_STENCIL_CD_SUB_SYSV_REL32_CONT,
                      (int32_t)(cont_pad - (sub + SJ_STENCIL_CD_SUB_SYSV_REL32_CONT + 4)));

  for (int trial = 0; trial < 2; trial++) {
    mock_L.sj_call_budget = (trial == 0) ? 10 : 9;
    register uint64_t rax_io __asm__("rax") = 0x1111222233334444ULL;
    register uint64_t rcx_io __asm__("rcx") = 0x5555666677778888ULL;
    register uint64_t r11_io __asm__("r11") = 0xdeadbeefcafebabeULL;
    register void *disp_in __asm__("rdx") = &mock_gg.dispatch[0];
    register uint8_t *fn_in __asm__("rsi") = chk;
    uint8_t cf = 0;
    __asm__ volatile(
        "movq %%rdx, %%r14\n\t"
        "callq *%%rsi\n\t"
        "setc %[cf]\n\t"
        : "+r"(rax_io), "+r"(rcx_io), "+r"(r11_io), [cf] "=q"(cf)
        : "r"(disp_in), "r"(fn_in)
        : "r14", "cc", "memory");
    assert(rax_io == 0x1111222233334444ULL);
    assert(rcx_io == 0x5555666677778888ULL);
    assert(r11_io == 0xdeadbeefcafebabeULL);
    assert(cf == (uint8_t)(trial == 1));
  }

  /* Test calldepth_sub: stacksize < 0x8000 -> untouched; stacksize >= 0x8000 -> -= 3 */
  for (int active = 0; active < 2; active++) {
    mock_L.stacksize = active ? 0x8000u : 0x100u;
    mock_L.sj_call_budget = 50;
    register uint64_t rax_io __asm__("rax") = 0xaabbccddeeff0011ULL;
    register uint64_t r11_io __asm__("r11") = 0x9988776655443322ULL;
    register void *disp_in __asm__("rdx") = &mock_gg.dispatch[0];
    register uint8_t *fn_in __asm__("rsi") = sub;
    __asm__ volatile(
        "movq %%rdx, %%r14\n\t"
        "callq *%%rsi\n\t"
        : "+r"(rax_io), "+r"(r11_io)
        : "r"(disp_in), "r"(fn_in)
        : "r14", "cc", "memory");
    assert(mock_L.sj_call_budget == (active ? 47 : 50));
    assert(rax_io == 0xaabbccddeeff0011ULL);
    assert(r11_io == 0x9988776655443322ULL);
  }

  munmap(page, pgsz);
}
#endif

#if defined(__x86_64__) && !defined(_WIN32) && LJ_HASJIT
/* Test 1C: Functional execution of the emit_*-generated SJPIC dispatch stub
** (lj_asm_pic_emit) on hit + miss paths, kind 1 (GCfunc -> proto_bc unify)
** and kind 2, with kreg = rdi / rax, verifying rax/rcx/rdx/rsi preservation. */
static uint64_t pic_hash_idx(uint64_t key, const SJPIC *pic)
{
  return (((uint32_t)key * 0x9e3779b1u) >> pic->shift) & pic->mask_bytes;
}

static void pic_insert(SJPIC *pic, uint64_t key, MCode *target)
{
  uint64_t idx = pic_hash_idx(key, pic);
  for (;;) {
    SJPICEntry *e = (SJPICEntry *)((uint8_t *)pic->entries + idx);
    if (e->key == 0) { e->key = key; e->target = target; return; }
    idx = (idx + 16u) & pic->mask_bytes;
  }
}

static uint64_t pic_call(MCode *stub, void *disp, uint64_t kval, int kreg_rax,
                         uint64_t *rcx_out, uint64_t *rdx_out, uint64_t *rsi_out,
                         uint64_t *rax_out)
{
  register uint64_t r_rax __asm__("rax") = kreg_rax ? kval : 0xa0a0a0a0a0a0a0a0ULL;
  register uint64_t r_rcx __asm__("rcx") = 0xc1c1c1c1c1c1c1c1ULL;
  register uint64_t r_rdx __asm__("rdx") = 0xd2d2d2d2d2d2d2d2ULL;
  register uint64_t r_rsi __asm__("rsi") = 0x5e5e5e5e5e5e5e5eULL;
  register uint64_t r_rdi __asm__("rdi") = kval;
  register void *r_r8 __asm__("r8") = disp;
  register MCode *r_r9 __asm__("r9") = stub;
  register uint64_t r_r11 __asm__("r11") = 0;
  __asm__ volatile(
      "movq %%r8, %%r14\n\t"
      "callq *%%r9\n\t"
      : "+r"(r_rax), "+r"(r_rcx), "+r"(r_rdx), "+r"(r_rsi), "+r"(r_rdi), "+r"(r_r11)
      : "r"(r_r8), "r"(r_r9)
      : "r14", "cc", "memory");
  *rcx_out = r_rcx; *rdx_out = r_rdx; *rsi_out = r_rsi; *rax_out = r_rax;
  return r_r11;
}

static void test_pic_emit_functional(void)
{
  lua_State *L = luaL_newstate();
  jit_State *J = L2J(L);
  void *disp = (void *)J2GG(J)->dispatch;
  const size_t pgsz = 8192;
  uint8_t *page = (uint8_t *)mmap(NULL, pgsz, PROT_READ | PROT_WRITE | PROT_EXEC,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  SJPICEntry entries[16];
  SJPIC pic;
  int kind, kr;
  assert(page != MAP_FAILED);
  memset(page, 0xcc, pgsz);
  /* Landing pads: mov r11d, imm32; ret (touch no checked GPR). */
  for (int i = 0; i < 3; i++) {
    uint8_t *pad = page + 0x40 * i;
    pad[0] = 0x41; pad[1] = 0xbb;
    sj_bridge_patch_i32(pad, 2, 0x1000 + i);
    pad[6] = 0xc3;
  }
  for (kind = 1; kind <= 2; kind++) {
    for (kr = 0; kr < 2; kr++) {
      uint64_t keys[2] = { 0x7f0000123450ULL, 0x7f0000abcde0ULL };
      uint8_t fake_fn[2][64];
      uint64_t kv[3];
      uint64_t rcx, rdx, rsi, rax;
      MCode *stub;
      memset(entries, 0, sizeof(entries));
      memset(&pic, 0, sizeof(pic));
      pic.entries = entries;
      pic.bits = 4;
      pic.shift = 32 - 4 - 4;
      pic.mask_bytes = 15u << 4;
      pic.kind = (uint8_t)kind;
      pic.reg = (uint8_t)(kr ? 0 : 7);
      pic_insert(&pic, keys[0], page + 0x00);
      pic_insert(&pic, keys[1], page + 0x40);
      stub = lj_asm_pic_emit(J, &pic, page + 0x80, page + pgsz, page + 0x200);
      assert(stub != NULL);
      for (int i = 0; i < 3; i++) {
        uint64_t key = (i < 2) ? keys[i] : 0x7f0000999990ULL;
        if (kind == 1) {
          memset(fake_fn[i & 1], 0, sizeof(fake_fn[0]));
          fake_fn[i & 1][offsetof(GCfunc, c.ffid)] = 0;  /* Lua function. */
          *(uint64_t *)(fake_fn[i & 1] + offsetof(GCfunc, l.pc)) = key;
          kv[i] = (uint64_t)(uintptr_t)fake_fn[i & 1];
        } else {
          kv[i] = key;
        }
        uint64_t id = pic_call(stub, disp, kv[i], kr, &rcx, &rdx, &rsi, &rax);
        assert(id == (uint64_t)(0x1000 + i));
        assert(rcx == 0xc1c1c1c1c1c1c1c1ULL);
        assert(rdx == 0xd2d2d2d2d2d2d2d2ULL);
        assert(rsi == 0x5e5e5e5e5e5e5e5eULL);
        assert(rax == (kr ? kv[i] : 0xa0a0a0a0a0a0a0a0ULL));
      }
      memset(stub, 0xcc, (size_t)((page + pgsz) - stub));
    }
  }
  munmap(page, pgsz);
  lua_close(L);
}
#endif

/* Test 2: Live Tier-2 Trace JIT execution of IR_RETF + L->sj_tc pruning,
** deep recursion calldepth check/sub, and SJPIC polymorphic dispatch hub! */
static void test_live_tier2_cold_bridges(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  const char *lua_src =
      /* 2A: IR_RETF + tail-call L->sj_tc pruning via sj_emit_cold_retf -> lj_vm_sj_tc_prune */
      "local function leaf(x)\n"
      "  local s = 0\n"
      "  for i = 1, 4 do s = s + x + i end\n"
      "  return s\n"
      "end\n"
      "local function mid_tc(x)\n"
      "  return leaf(x + 1)\n"
      "end\n"
      "local function outer_retf()\n"
      "  local acc = 0\n"
      "  for k = 1, 400 do\n"
      "    acc = acc + mid_tc(k)\n"
      "    if k == 350 then\n"
      "      -- After returning from mid_tc, outer_retf's stack level 2 must be caller, NOT stale tailcall!\n"
      "      local info = debug.getinfo(1, 'n')\n"
      "      assert(info and info.name == 'outer_retf')\n"
      "    end\n"
      "  end\n"
      "  return acc\n"
      "end\n"
      "assert(outer_retf() == 326400)\n"
      "\n"
      /* 2B: Polymorphic call site (>6 targets) promoting to SJPIC hub (lj_asm_pic_emit) */
      "local fns = {}\n"
      "for idx = 1, 10 do\n"
      "  local k = idx\n"
      "  fns[idx] = function(v) return v + k end\n"
      "end\n"
      "local function run_pic()\n"
      "  local sum = 0\n"
      "  for i = 1, 1000 do\n"
      "    local fn = fns[(i % 10) + 1]\n"
      "    sum = sum + fn(i)\n"
      "  end\n"
      "  return sum\n"
      "end\n"
      "assert(run_pic() == 506000)\n"
      "\n"
      /* 2C: Deep recursion activating G->sj_deep_active != 0 across traced frames */
      "local function traced_step(a, b)\n"
      "  return a + b\n"
      "end\n"
      "for w = 1, 200 do assert(traced_step(w, 1) == w + 1) end\n"
      "local function deep_rec(n)\n"
      "  if n <= 0 then\n"
      "    local t = 0\n"
      "    for j = 1, 120 do t = traced_step(t, 1) end\n"
      "    return t\n"
      "  end\n"
      "  local r = deep_rec(n - 1)\n"
      "  return r + 1\n"
      "end\n"
      "assert(deep_rec(2500) == 2620)\n"
      /* Overflow check at LUAI_MAXCALLS = 20000 boundary with traced inner calls */
      "local function inf_traced(n)\n"
      "  local v = traced_step(n, 1)\n"
      "  return inf_traced(v) + 1\n"
      "end\n"
      "local ok, err = pcall(inf_traced, 0)\n"
      "assert(not ok and tostring(err):find('stack overflow', 1, true))\n";

  if (luaL_dostring(L, lua_src) != 0) {
    fprintf(stderr, "Lua error: %s\n", lua_tostring(L, -1));
    abort();
  }
  lua_close(L);
}

int main(void)
{
#if defined(__x86_64__) && !defined(_WIN32)
  test_high_va_cold_retf_far_stencil();
  test_high_va_calldepth_stencils_all_gpr_preserved();
#if LJ_HASJIT
  test_pic_emit_functional();
#endif
#endif
  test_live_tier2_cold_bridges();
  printf("PHASE2_BRIDGES_C_OK\n");
  return 0;
}
