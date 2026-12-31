/*
** StarveJIT Track 1 C-API Regression Suite:
**   1. CL-4: lua_upvaluejoin immutable constification invalidation, mutable
**            closed-upvalue asm_uref Heap UAF prevention under GC + 48B slab
**            recycling, and re-entrant lua_upvaluejoin inside active JIT C calls.
**   2. lib_aux.c: Multi-state concurrent luaL_newstate() lifecycle + sizeof(GG_State)
**            allocation sweep under SJ_VERIFIER SJ_FORCE_HIGH_VA=1 & ASan/LSan.
**   3. Dynamic SJDirectTable growth: registering 640+ distinct direct C functions
**            via starvejit_register_direct_cfunc (past the old 384-entry hard cap),
**            plus in-place generation updates & lightuserdata uv0 specialization.
**   4. lua_setallocf safety: delegating OOM wrapper (unrestored at lua_close) and
**            foreign 16-byte-header canary allocator across slab/table/GC teardown.
**   5. Verifier #7 (SJ_VERIFIER): sj_bc_verify_proto_check recall on OOB BC_FNEW
**            child upvalue descriptors and non-proto KGC constants.
*/

#ifdef SJ_VERIFIER
#define LUA_CORE
#endif

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

#ifdef SJ_VERIFIER
#include "lj_obj.h"
#include "lj_bc.h"
#include "lj_parse.h"
#endif

/* -- 1. CL-4: lua_upvaluejoin vs Trace JIT & GC Slab Recycling ----------- */

static int c_upvaluejoin(lua_State *L)
{
  int n1 = luaL_checkint(L, 2);
  int n2 = luaL_checkint(L, 4);
  luaL_checktype(L, 1, LUA_TFUNCTION);
  luaL_checktype(L, 3, LUA_TFUNCTION);
  lua_upvaluejoin(L, 1, n1, 3, n2);
  assert(lua_upvalueid(L, 1, n1) == lua_upvalueid(L, 3, n2));
  return 0;
}

static int c_cond_upvaluejoin(lua_State *L)
{
  int trigger = lua_toboolean(L, 1);
  if (trigger) {
    luaL_checktype(L, 2, LUA_TFUNCTION);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_upvaluejoin(L, 2, 1, 3, 1);
    assert(lua_upvalueid(L, 2, 1) == lua_upvalueid(L, 3, 1));
  }
  lua_pushinteger(L, 1);
  return 1;
}

static void test_cl4_upvaluejoin(void)
{
  lua_State *L = luaL_newstate();
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);
  lua_pushcfunction(L, c_upvaluejoin);
  lua_setglobal(L, "c_upvaluejoin");
  lua_pushcfunction(L, c_cond_upvaluejoin);
  lua_setglobal(L, "c_cond_upvaluejoin");

  rc = luaL_dostring(L,
    "-- Part A: Immutable upvalue constification invalidation\n"
    "local function make_imm(v)\n"
    "  return function() return v end\n"
    "end\n"
    "local f1 = make_imm(111)\n"
    "local f2 = make_imm(999)\n"
    "local function run_imm(n)\n"
    "  local s = 0\n"
    "  for i = 1, n do s = s + f1() end\n"
    "  return s\n"
    "end\n"
    "assert(run_imm(2000) == 2000 * 111)\n"
    "c_upvaluejoin(f1, 1, f2, 1)\n"
    "assert(run_imm(500) == 500 * 999)\n"
    "debug.setupvalue(f2, 1, 333)\n"
    "assert(run_imm(100) == 100 * 333)\n"
    "\n"
    "-- Part B: Mutable closed upvalue asm_uref raw-pointer bake + 48B slab UAF stress\n"
    "local function make_mut(init)\n"
    "  local x = init\n"
    "  return function(add)\n"
    "    x = x + add\n"
    "    return x\n"
    "  end\n"
    "end\n"
    "local m1 = make_mut(10)\n"
    "local m2 = make_mut(5000)\n"
    "local function run_mut(n)\n"
    "  local last = 0\n"
    "  for i = 1, n do last = m1(1) end\n"
    "  return last\n"
    "end\n"
    "assert(run_mut(2000) == 2010)\n"
    "c_upvaluejoin(m1, 1, m2, 1)\n"
    "collectgarbage('collect')\n"
    "collectgarbage('collect')\n"
    "local churn = {}\n"
    "for i = 1, 2500 do\n"
    "  churn[i] = make_mut(777777)\n"
    "end\n"
    "local got_mut = run_mut(10)\n"
    "assert(got_mut == 5010 and m2(0) == 5010,\n"
    "       'CL-4 mutable upvaluejoin UAF: got=' .. tostring(got_mut))\n"
    "for i = 1, 2500 do\n"
    "  assert(churn[i](0) == 777777, 'CL-4 slab UAF corrupted unrelated closure #' .. i)\n"
    "end\n"
    "\n"
    "-- Part C: Re-entrant lua_upvaluejoin inside active JIT-bridged C call\n"
    "local r1 = make_mut(100)\n"
    "local r2 = make_mut(8000)\n"
    "local function run_in_ccall(n, trig_at)\n"
    "  local acc = 0\n"
    "  for i = 1, n do\n"
    "    c_cond_upvaluejoin(i == trig_at, r1, r2)\n"
    "    acc = acc + r1(1)\n"
    "  end\n"
    "  return acc\n"
    "end\n"
    "assert(run_in_ccall(300, 0) == 300 * 100 + (300 * 301) / 2)\n"
    "-- Trigger upvaluejoin mid-loop while running compiled trace!\n"
    "local before_r1 = r1(0)\n"
    "assert(before_r1 == 400)\n"
    "local got_cc = run_in_ccall(10, 5)\n"
    "-- iters 1..4 use old r1 (401+402+403+404 = 1610); iter 5 joins r2 (8000) ->\n"
    "-- iters 5..10 (6 iters) produce 8001..8006 = 48021; total = 49631.\n"
    "assert(got_cc == 1610 + 48021, 'CL-4 in-ccall join mismatch: ' .. tostring(got_cc))\n"
    "assert(r1(0) == 8006 and r2(0) == 8006)\n");
  if (rc != 0) {
    fprintf(stderr, "test_cl4_upvaluejoin Lua error: %s\n", lua_tostring(L, -1));
    assert(rc == 0);
  }

  lua_close(L);
  printf("  [PASS] CL-4 lua_upvaluejoin (immutable + mutable GC slab UAF + in-ccall flush)\n");
}

/* -- 2. Multi-state luaL_newstate() + sizeof(GG_State) allocation sweep -- */

static void test_multistate_high_va_and_gg_sweep(void)
{
  lua_State *states[16];
  int i;
  for (i = 0; i < 16; i++) {
    states[i] = luaL_newstate();
    assert(states[i] != NULL);
    luaL_openlibs(states[i]);
    assert(luaL_dostring(states[i],
      "local sink = {}\n"
      "for len = 24000, 31000, 16 do\n"
      "  sink[1] = string.rep('X', len) .. '!'\n"
      "end\n"
      "local s = 0\n"
      "for k = 1, 500 do s = s + k end\n"
      "assert(s == 125250 and #sink[1] == 30993)\n"
      "sink[1] = nil\n"
      "collectgarbage('collect')\n"
      "collectgarbage('collect')\n") == 0);
  }
  /* Interleaved close + re-open to test high-VA sequence stepping & munmap */
  for (i = 0; i < 16; i += 2) {
    lua_close(states[i]);
    states[i] = NULL;
  }
  for (i = 1; i < 16; i += 2) {
    assert(luaL_dostring(states[i],
      "local t = {}; for k = 1, 200 do t[k] = string.rep('Y', 27100 + k) end\n"
      "t = nil; collectgarbage('collect')\n") == 0);
  }
  for (i = 0; i < 16; i += 2) {
    states[i] = luaL_newstate();
    assert(states[i] != NULL);
    luaL_openlibs(states[i]);
    assert(luaL_dostring(states[i], "local x = 0; for k = 1, 300 do x = x + k end; assert(x == 45150)") == 0);
  }
  for (i = 0; i < 16; i++) {
    lua_close(states[i]);
  }
  printf("  [PASS] Multi-state luaL_newstate() + sizeof(GG_State) allocation sweep\n");
}

/* -- 3. Dynamic SJDirectTable Growth (640+ Direct C Functions) ----------- */

static uint64_t g_direct_hits = 0;
static uint64_t g_fallback_hits = 0;

#define GEN_DIRECT_FN(H, T, U) \
  static double nat_df_##H##T##U(double x) { \
    g_direct_hits++; \
    return x * 2.0 + (double)(100 * (H) + 10 * (T) + (U)); \
  } \
  static int lua_df_##H##T##U(lua_State *L) { \
    double x = luaL_checknumber(L, 1); \
    g_fallback_hits++; \
    lua_pushnumber(L, x * 2.0 + (double)(100 * (H) + 10 * (T) + (U))); \
    return 1; \
  }

#define GEN_10(H, T) \
  GEN_DIRECT_FN(H, T, 0) GEN_DIRECT_FN(H, T, 1) GEN_DIRECT_FN(H, T, 2) \
  GEN_DIRECT_FN(H, T, 3) GEN_DIRECT_FN(H, T, 4) GEN_DIRECT_FN(H, T, 5) \
  GEN_DIRECT_FN(H, T, 6) GEN_DIRECT_FN(H, T, 7) GEN_DIRECT_FN(H, T, 8) \
  GEN_DIRECT_FN(H, T, 9)

#define GEN_100(H) \
  GEN_10(H, 0) GEN_10(H, 1) GEN_10(H, 2) GEN_10(H, 3) GEN_10(H, 4) \
  GEN_10(H, 5) GEN_10(H, 6) GEN_10(H, 7) GEN_10(H, 8) GEN_10(H, 9)

#define GEN_640() \
  GEN_100(0) GEN_100(1) GEN_100(2) GEN_100(3) GEN_100(4) GEN_100(5) \
  GEN_10(6, 0) GEN_10(6, 1) GEN_10(6, 2) GEN_10(6, 3)

GEN_640()

typedef struct DirectPair {
  lua_CFunction lfn;
  void *nfn;
} DirectPair;

#define PAIR_ONE(H, T, U) { lua_df_##H##T##U, (void *)nat_df_##H##T##U },
#define PAIR_10(H, T) \
  PAIR_ONE(H, T, 0) PAIR_ONE(H, T, 1) PAIR_ONE(H, T, 2) PAIR_ONE(H, T, 3) PAIR_ONE(H, T, 4) \
  PAIR_ONE(H, T, 5) PAIR_ONE(H, T, 6) PAIR_ONE(H, T, 7) PAIR_ONE(H, T, 8) PAIR_ONE(H, T, 9)
#define PAIR_100(H) \
  PAIR_10(H, 0) PAIR_10(H, 1) PAIR_10(H, 2) PAIR_10(H, 3) PAIR_10(H, 4) \
  PAIR_10(H, 5) PAIR_10(H, 6) PAIR_10(H, 7) PAIR_10(H, 8) PAIR_10(H, 9)

static const DirectPair kDirectPairs[640] = {
  PAIR_100(0) PAIR_100(1) PAIR_100(2) PAIR_100(3) PAIR_100(4) PAIR_100(5)
  PAIR_10(6, 0) PAIR_10(6, 1) PAIR_10(6, 2) PAIR_10(6, 3)
};

static int g_updatable_mode = 0;

static double nat_updatable_v1(double x)
{
  g_direct_hits++;
  return x * 2.0 + 400.0;
}

static double nat_updatable_v2(double x)
{
  g_direct_hits++;
  return x * 2.0 + 40000.0;
}

static int lua_updatable_fn(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  g_fallback_hits++;
  lua_pushnumber(L, x * 2.0 + (g_updatable_mode ? 40000.0 : 400.0));
  return 1;
}

static int lua_uv_thunk(lua_State *L)
{
  double x = luaL_checknumber(L, 1);
  intptr_t tag = (intptr_t)lua_touserdata(L, lua_upvalueindex(1));
  g_fallback_hits++;
  lua_pushnumber(L, x + (double)tag);
  return 1;
}

static double nat_uv_thunk_a(double x) { g_direct_hits++; return x + 1001.0; }
static double nat_uv_thunk_b(double x) { g_direct_hits++; return x + 2002.0; }

static void test_direct_table_dynamic_growth(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  int i, rc;
  assert(L != NULL);
  luaL_openlibs(L);

  lua_createtable(L, 640, 0);
  /* Register first 40 entries (initial cap=64), compile traces baking &de->generation,
  ** then grow table across 64 -> 128 -> 256 -> 512 -> 1024 to prove zero UAF! */
  for (i = 0; i < 40; i++) {
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = kDirectPairs[i].lfn;
    d.native_fn = kDirectPairs[i].nfn;
    d.nlua_args = 1;
    d.min_lua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_NUM;
    d.arg_lua_pos[0] = 1;
    d.ret_kind = SJ_DRET_NUM;
    d.flags = SJ_DCALL_PURE_READ;
    rc = starvejit_register_direct_cfunc(L, &d);
    assert(rc == 0);

    lua_pushcfunction(L, kDirectPairs[i].lfn);
    lua_rawseti(L, -2, i + 1);
  }
  lua_setglobal(L, "DF");

  g_updatable_mode = 0;
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_updatable_fn;
  d.native_fn = (void *)nat_updatable_v1;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_NUM;
  d.ret_kind = SJ_DRET_NUM;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);
  lua_pushcfunction(L, lua_updatable_fn);
  lua_setglobal(L, "updatable_fn");

  /* Compile hot traces against cap=64 entries BEFORE growing to 1024! */
  assert(luaL_dostring(L,
    "function pre_grow_hot(n)\n"
    "  local f1 = DF[1]\n"
    "  local up = updatable_fn\n"
    "  local s = 0\n"
    "  for i = 1, n do s = s + f1(3) + up(3) end\n"
    "  return s\n"
    "end\n"
    "assert(pre_grow_hot(1500) == 1500 * (6 + 406))\n") == 0);

  /* Now register the remaining 600 direct functions (40..639), growing buckets to 1024! */
  lua_getglobal(L, "DF");
  for (i = 40; i < 640; i++) {
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = kDirectPairs[i].lfn;
    d.native_fn = kDirectPairs[i].nfn;
    d.nlua_args = 1;
    d.min_lua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_NUM;
    d.arg_lua_pos[0] = 1;
    d.ret_kind = SJ_DRET_NUM;
    d.flags = SJ_DCALL_PURE_READ;
    rc = starvejit_register_direct_cfunc(L, &d);
    assert(rc == 0);

    lua_pushcfunction(L, kDirectPairs[i].lfn);
    lua_rawseti(L, -2, i + 1);
  }
  lua_pop(L, 1);

  /* Execute already-compiled pre_grow_hot trace AFTER 4x table growth (proves &de->generation stability!) */
  assert(luaL_dostring(L, "assert(pre_grow_hot(500) == 500 * (6 + 406))") == 0);

  /* Also register two lightuserdata-specialized closures past index 640 */
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_uv_thunk;
  d.match_uv0_lud = 1;
  d.expected_uv0_lud = (void *)(intptr_t)1001;
  d.native_fn = (void *)nat_uv_thunk_a;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_NUM;
  d.ret_kind = SJ_DRET_NUM;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  d.expected_uv0_lud = (void *)(intptr_t)2002;
  d.native_fn = (void *)nat_uv_thunk_b;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushlightuserdata(L, (void *)(intptr_t)1001);
  lua_pushcclosure(L, lua_uv_thunk, 1);
  lua_setglobal(L, "uv_thunk_a");

  lua_pushlightuserdata(L, (void *)(intptr_t)2002);
  lua_pushcclosure(L, lua_uv_thunk, 1);
  lua_setglobal(L, "uv_thunk_b");

  g_direct_hits = 0;
  g_fallback_hits = 0;
  rc = luaL_dostring(L,
    "local f1   = DF[1]\n"
    "local f64  = DF[64]\n"
    "local f257 = DF[257]\n"
    "local f385 = DF[385]\n"
    "local f401 = DF[401]\n"
    "local f513 = DF[513]\n"
    "local f640 = DF[640]\n"
    "local ta, tb = uv_thunk_a, uv_thunk_b\n"
    "local s = 0\n"
    "for i = 1, 2000 do\n"
    "  s = s + f1(3) + f64(3) + f257(3) + f385(3) + f401(3) + f513(3) + f640(3)\n"
    "  s = s + ta(5) + tb(5)\n"
    "end\n"
    "-- Each f_{idx+1}(3) = 6 + idx: indices 0, 63, 256, 384, 400, 512, 639\n"
    "-- Sum of 7 calls = 7*6 + (0+63+256+384+400+512+639) = 42 + 2254 = 2296\n"
    "-- ta(5)+tb(5) = 1006 + 2007 = 3013 -> per iter = 5309\n"
    "assert(s == 2000 * 5309, 'direct 640 sum mismatch: ' .. tostring(s))\n");
  assert(rc == 0);
  if (!(getenv("STARVEJIT_TEST_JOFF"))) {
    assert(g_direct_hits > 10000);
  }

  /* Test in-place re-registration (generation update) on updatable_fn against
  ** the ALREADY-COMPILED pre_grow_hot trace after 4x table growth! */
  g_updatable_mode = 1;
  memset(&d, 0, sizeof(d));
  d.lua_cfunc = lua_updatable_fn;
  d.native_fn = (void *)nat_updatable_v2;
  d.nlua_args = 1;
  d.nnative_args = 1;
  d.arg_kinds[0] = SJ_DARG_NUM;
  d.ret_kind = SJ_DRET_NUM;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  rc = luaL_dostring(L,
    "local got = pre_grow_hot(1000)\n"
    "assert(got == 1000 * (6 + 40006), 're-registered updatable_fn mismatch: ' .. tostring(got))\n");
  assert(rc == 0);

  lua_close(L);
  printf("  [PASS] Dynamic SJDirectTable growth (642 direct C functions, generation update, uv0)\n");
}

/* -- 4. lua_setallocf Safety (Delegating Wrapper + Canary Foreign Alloc) - */

typedef struct DelegWrap {
  lua_Alloc orig_f;
  void *orig_ud;
  uint64_t calls;
} DelegWrap;

static void *deleg_wrap_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
  DelegWrap *w = (DelegWrap *)ud;
  w->calls++;
  return w->orig_f(w->orig_ud, ptr, osize, nsize);
}

#define CANARY_MAGIC UINT64_C(0x51a9c0de51a9c0de)

typedef struct CanaryHeader {
  uint64_t magic;
  size_t sz;
} CanaryHeader;

typedef struct CanaryStats {
  uint64_t total_allocs;
  uint64_t total_frees;
  uint64_t total_reallocs;
  int64_t live_allocs;
  uint64_t bad_canary;
} CanaryStats;

static void *canary_foreign_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
  CanaryStats *st = (CanaryStats *)ud;
  (void)osize;
  if (nsize == 0) {
    if (ptr != NULL) {
      CanaryHeader *hdr = ((CanaryHeader *)ptr) - 1;
      if (hdr->magic != CANARY_MAGIC) {
        st->bad_canary++;
        abort();
      }
      hdr->magic = 0;
      free(hdr);
      st->total_frees++;
      st->live_allocs--;
    }
    return NULL;
  }
  if (ptr == NULL) {
    CanaryHeader *hdr = (CanaryHeader *)malloc(sizeof(CanaryHeader) + nsize);
    if (!hdr) return NULL;
    hdr->magic = CANARY_MAGIC;
    hdr->sz = nsize;
    st->total_allocs++;
    st->live_allocs++;
    return (void *)(hdr + 1);
  } else {
    CanaryHeader *old_hdr = ((CanaryHeader *)ptr) - 1;
    CanaryHeader *new_hdr;
    if (old_hdr->magic != CANARY_MAGIC) {
      st->bad_canary++;
      abort();
    }
    old_hdr->magic = 0;
    new_hdr = (CanaryHeader *)realloc(old_hdr, sizeof(CanaryHeader) + nsize);
    if (!new_hdr) {
      old_hdr->magic = CANARY_MAGIC;
      return NULL;
    }
    new_hdr->magic = CANARY_MAGIC;
    new_hdr->sz = nsize;
    st->total_reallocs++;
    return (void *)(new_hdr + 1);
  }
}

static void test_setallocf_safety(void)
{
  /* 4a. Delegating wrapper left installed all the way through lua_close(L) */
  {
    lua_State *L = luaL_newstate();
    DelegWrap w;
    void *got_ud = NULL;
    assert(L != NULL);
    luaL_openlibs(L);
    memset(&w, 0, sizeof(w));
    w.orig_f = lua_getallocf(L, &w.orig_ud);
    lua_setallocf(L, deleg_wrap_alloc, &w);
    assert(lua_getallocf(L, &got_ud) == deleg_wrap_alloc && got_ud == &w);
    assert(luaL_dostring(L,
      "local t = {}; for i = 1, 500 do t[i] = string.rep('D', i + 20) end\n"
      "collectgarbage('collect')\n") == 0);
    assert(w.calls > 0);
    /* Intentionally do NOT restore w.orig_f before lua_close(L)! */
    lua_close(L);
  }

  /* 4b. Foreign 16-byte-header canary allocator installed mid-run, mutating
  **     pre-existing boot tables + allocating new objects + switching back
  **     while canary-allocated objects remain live until lua_close(L)! */
  {
    lua_State *L = luaL_newstate();
    CanaryStats st;
    lua_Alloc orig_f;
    void *orig_ud = NULL;
    void *got_ud = NULL;
    assert(L != NULL);
    luaL_openlibs(L);

    /* Allocate pre-existing tables/strings on boot allocator (lj_alloc_f / high-VA mem_alloc) */
    assert(luaL_dostring(L,
      "pre_tab = {}\n"
      "for i = 1, 300 do pre_tab[i] = 'pre_' .. tostring(i) end\n") == 0);

    memset(&st, 0, sizeof(st));
    orig_f = lua_getallocf(L, &orig_ud);
    lua_setallocf(L, canary_foreign_alloc, &st);
    assert(lua_getallocf(L, &got_ud) == canary_foreign_alloc && got_ud == &st);

    /* Grow pre_tab (realloc/free of boot-allocated array/hash!), allocate big
    ** (>1600B non-slab) strings/tables on canary_foreign_alloc, and run GC. */
    assert(luaL_dostring(L,
      "for i = 301, 2000 do pre_tab[i] = string.rep('F', 2048) .. tostring(i) end\n"
      "keep_foreign = { big = string.rep('K', 8192) }\n"
      "for i = 1, 400 do keep_foreign[i] = i * 3 end\n"
      "pre_tab = nil\n"
      "collectgarbage('collect')\n"
      "collectgarbage('collect')\n") == 0);
    assert(st.total_allocs > 0 && st.bad_canary == 0);
    assert(st.live_allocs > 0); /* keep_foreign is still alive! */

    /* Restore orig_f while keep_foreign (allocated by canary_foreign_alloc) is STILL live! */
    lua_setallocf(L, orig_f, orig_ud);
    assert(lua_getallocf(L, &got_ud) == orig_f && got_ud == orig_ud);
    assert(luaL_dostring(L,
      "local more = {}; for i = 1, 300 do more[i] = string.rep('M', 2048) end\n"
      "assert(#keep_foreign.big == 8192 and keep_foreign[400] == 1200)\n") == 0);

    /* And install canary_foreign_alloc ONCE MORE before lua_close(L) without restoring! */
    lua_setallocf(L, canary_foreign_alloc, &st);
    lua_close(L);

    assert(st.bad_canary == 0);
    assert(st.live_allocs == 0);
  }

  printf("  [PASS] lua_setallocf safety (unrestored delegating wrapper + 16B-header canary foreign alloc)\n");
}

/* -- 5. SJ_VERIFIER BC_FNEW Child Upvalue Verifier Recall Self-Test ------ */

#ifdef SJ_VERIFIER
static void test_bc_verify_fnew_recall(void)
{
  lua_State *L = luaL_newstate();
  GCfunc *fn;
  GCproto *pt, *cpt = NULL;
  BCIns *bc;
  MSize pc, fnew_pc = 0;
  BCReg kidx = 0;
  uint16_t *cuv;
  uint16_t saved_uv;
  GCRef *kr;
  GCobj *saved_kgc;

  assert(L != NULL);
  assert(luaL_loadstring(L,
    "local a = 10\n"
    "local function inner() return a end\n"
    "return inner\n") == 0);
  fn = funcV(L->top - 1);
  pt = funcproto(fn);
  bc = proto_bc(pt);
  assert(sj_bc_verify_proto_check(pt, 1) == 0);

  for (pc = 1; pc < pt->sizebc; pc++) {
    if (bc_op(bc[pc]) == BC_FNEW) {
      fnew_pc = pc;
      kidx = bc_d(bc[pc]);
      cpt = gco2pt(proto_kgc(pt, ~(ptrdiff_t)kidx));
      break;
    }
  }
  assert(fnew_pc > 0 && cpt != NULL && cpt->sizeuv == 1);
  cuv = proto_uv(cpt);
  saved_uv = cuv[0];

  /* 5a. Corrupt local slot >= pt->framesize -> must be caught */
  cuv[0] = (uint16_t)(PROTO_UV_LOCAL | pt->framesize);
  assert(sj_bc_verify_proto_check(pt, 1) >= 1);

  /* 5b. Corrupt non-local parent uv >= pt->sizeuv (pt->sizeuv == 0) -> must be caught */
  cuv[0] = 0u;
  assert(sj_bc_verify_proto_check(pt, 1) >= 1);

  /* 5c. Non-local parent uv with stray flag bit (e.g. PROTO_UV_IMMUTABLE) -> must be caught */
  cuv[0] = (uint16_t)PROTO_UV_IMMUTABLE;
  assert(sj_bc_verify_proto_check(pt, 1) >= 1);

  cuv[0] = saved_uv;
  assert(sj_bc_verify_proto_check(pt, 1) == 0);

  /* 5d. Corrupt BC_FNEW kgc slot to point to a string instead of GCproto -> must be caught */
  kr = &mref(pt->k, GCRef)[~(ptrdiff_t)kidx];
  saved_kgc = gcref(*kr);
  setgcref(*kr, obj2gco(proto_chunkname(pt)));
  assert(sj_bc_verify_proto_check(pt, 1) >= 1);
  setgcref(*kr, saved_kgc);
  assert(sj_bc_verify_proto_check(pt, 1) == 0);

  lua_close(L);
  printf("  [PASS] Verifier #7 (sj_bc_verify) BC_FNEW child proto & upvalue bounds recall\n");
}
#endif

int main(void)
{
  printf("=== StarveJIT Track 1 C-API Suite ===\n");
  test_cl4_upvaluejoin();
  test_multistate_high_va_and_gg_sweep();
  test_direct_table_dynamic_growth();
  test_setallocf_safety();
#ifdef SJ_VERIFIER
  test_bc_verify_fnew_recall();
#endif
  printf("UPVALUEJOIN_AND_DIRECT_GROW_OK\n");
  return 0;
}
