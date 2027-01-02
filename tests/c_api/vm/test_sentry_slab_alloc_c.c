/*
** StarveJIT Track 4 (Carbon-VM-Slab-GC-Alloc) C-API & Verifier Regression Suite:
**   1. lj_tab_reasize / BC_TSETM on live SJShape tables (t->hmask == 0 before unshape).
**   2. Transactional lj_tab_resize OOM safety (zero oldnode/oldarray leaks, zero key
**      loss across separated/colocated array & hash grow/shrink) + under-sized hbits
**      promotion (zero nested rehashtab).
**   3. Direct-Bridge C-API fixes: starvejit_tab_can_setint_norehash /
**      starvejit_tab_setint_tab_norehash key <= 0 & shaped-table guards, and
**      starvejit_tab_setstr_udata_nothrow nil-hole unshaping parity.
**   4. lj_mem_grow 32-bit MSize shift/multiply overflow guard & sj_slab_trim
**      exhausted-bump pointer cleanup.
**   5. Real-time #ifdef SJ_VERIFIER recall self-tests (fork + SIGABRT) for
**      slab<->dlmalloc cross-routing, wrong slab size class, 48B double-free,
**      cyclic freelists at trim, and STARVEJIT-15W dlmalloc chunk corruption.
*/

#define LUA_CORE

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef STARVEJIT
#define STARVEJIT 1
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_str.h"
#include "lj_tab.h"
#include "lj_dispatch.h"
#include "lj_alloc.h"

/* -- 1. Shaped-table lj_tab_reasize & BC_TSETM regression ---------------- */

static int c_direct_reasize(lua_State *L)
{
  GCtab *t;
  uint32_t nasize = (uint32_t)luaL_checkinteger(L, 2);
  luaL_checktype(L, 1, LUA_TTABLE);
  t = tabV(L->base);
#if LJ_GC64
  lua_pushboolean(L, sj_tab_is_shaped(t) ? 1 : 0);
#else
  lua_pushboolean(L, 0);
#endif
  lj_tab_reasize(L, t, nasize);
  assert(t->asize >= nasize + 1u);
  assert(tvref(t->array) != NULL);
  return 1;
}

static void test_shaped_tab_reasize(void)
{
  lua_State *L = luaL_newstate();
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);
#if LJ_GC64
  G(L)->sj_tnew_presize = 1;
  G(L)->sj_no_shape = 0;
#endif
  lua_pushcfunction(L, c_direct_reasize);
  lua_setglobal(L, "c_direct_reasize");

  rc = luaL_dostring(L,
    "local function make_shaped(i)\n"
    "  local t = {}\n"
    "  t.alpha = i\n"
    "  t.beta = i * 10\n"
    "  return t\n"
    "end\n"
    "for i = 1, 16 do\n"
    "  local t = make_shaped(i)\n"
    "  assert(t.alpha == i and t.beta == i * 10)\n"
    "end\n"
    "local s = make_shaped(77)\n"
    "local was_shaped = c_direct_reasize(s, 8)\n"
    "assert(was_shaped == true, 'expected make_shaped site to produce SJShape table')\n"
    "s[1] = 101; s[8] = 808\n"
    "assert(s.alpha == 77 and s.beta == 770 and s[1] == 101 and s[8] == 808)\n"
    "\n"
    "local function tail_vals(on, x)\n"
    "  if on then return x + 1, x + 2, x + 3 end\n"
    "end\n"
    "local function make_tsetm(on, x)\n"
    "  return { p = x, q = x * 2, tail_vals(on, x) }\n"
    "end\n"
    "for i = 1, 4 do assert(make_tsetm(false, i).p == i) end\n"
    "for i = 5, 120 do\n"
    "  local t = make_tsetm(true, i)\n"
    "  assert(t.p == i and t.q == i * 2)\n"
    "  assert(t[1] == i + 1 and t[2] == i + 2 and t[3] == i + 3 and #t == 3)\n"
    "end\n"
  );
  if (rc != 0) {
    fprintf(stderr, "test_shaped_tab_reasize failed: %s\n", lua_tostring(L, -1));
    abort();
  }
#ifdef SJ_VERIFIER
  assert(sj_gc_verify_run(L, 0) == 0);
#endif
  lua_close(L);
}

/* -- 2. Transactional lj_tab_resize OOM & under-sized hbits -------------- */

typedef struct OOMAllocCtx {
  lua_Alloc orig_f;
  void *orig_ud;
  int64_t net_bytes;
  size_t fail_size;
  int fail_countdown; /* >0: decrement on new/grow alloc; fail when reaching 0 */
} OOMAllocCtx;

static void *oom_alloc_wrapper(void *ud, void *ptr, size_t osize, size_t nsize)
{
  OOMAllocCtx *ctx = (OOMAllocCtx *)ud;
  void *res;
  if (nsize > osize && ctx->fail_countdown > 0 &&
      (!ctx->fail_size || nsize == ctx->fail_size)) {
    ctx->fail_countdown--;
    if (ctx->fail_countdown == 0)
      return NULL;
  }
  res = ctx->orig_f(ctx->orig_ud, ptr, osize, nsize);
  if (nsize == 0) {
    if (ptr != NULL)
      ctx->net_bytes -= (int64_t)osize;
  } else if (res != NULL) {
    ctx->net_bytes += (int64_t)nsize - (int64_t)osize;
  }
  return res;
}

typedef struct ResizeCallArgs {
  GCtab *t;
  uint32_t asize;
  uint32_t hbits;
  OOMAllocCtx *ctx;
  int fail_k;
} ResizeCallArgs;

static int cp_tab_resize(lua_State *L)
{
  ResizeCallArgs *args = (ResizeCallArgs *)lua_touserdata(L, 1);
  if (args->ctx != NULL)
    args->ctx->fail_countdown = args->fail_k;
  lj_tab_resize(L, args->t, args->asize, args->hbits);
  return 0;
}

#if LJ_GC64
static void test_shaped_resize_rollback(void)
{
  lua_State *L = luaL_newstate();
  OOMAllocCtx ctx = {0};
  int i;
  assert(L);
  luaL_openlibs(L);
  G(L)->sj_tnew_presize = 1;
  G(L)->sj_no_shape = 0;
  /* The first table promotes from {}, later ones start with inline slots.
  ** Adding a third key splits the last one's slots from its header. */
  assert(luaL_dostring(L,
    "local function make(i) local t = {}; t.a=i; t.b=i+1; return t end\n"
    "local a = make(1); for i=2,12 do make(i) end\n"
    "local b, c = make(2), make(3); c.c = 4; c.b = nil\n"
    "return a,b,c") == 0);
  ctx.orig_f = lua_getallocf(L, &ctx.orig_ud);
  lua_setallocf(L, oom_alloc_wrapper, &ctx);
  lua_gc(L, LUA_GCSTOP, 0);
  for (i = 1; i <= 3; i++) {
    GCtab *t = tabV(L->base + i - 1);
    TValue *slots = tvref(t->array);
    SJShape *sh = sj_tab_shape(t);
    GCSize released, before;
    int rc;
    assert(sj_tab_is_shaped(t));
    assert((i == 1 && !t->colo) || (i == 2 && t->colo > 0) ||
           (i == 3 && t->colo < 0));
    released = sj_tab_shape_is_colo(t) ? 0 :
      sj_shape_caps[sj_tab_shape_capcls(t)] * sizeof(TValue);
    lua_pushcfunction(L, c_direct_reasize);
    lua_pushvalue(L, i);
    lua_pushinteger(L, 506);
    before = G(L)->gc.total;
    ctx.fail_size = 507u * sizeof(TValue);
    ctx.fail_countdown = 1;
    rc = lua_pcall(L, 2, 1, 0);
    assert(rc == LUA_ERRMEM && ctx.fail_countdown == 0);
    lua_pop(L, 1);
    assert(G(L)->gc.total == before);
    assert(sj_tab_is_shaped(t) && sj_tab_shape(t) == sh);
    assert(tvref(t->array) == slots && !t->asize && !t->hmask);

    /* Both live pairs fit in two nodes even with the deleted field. */
    before = G(L)->gc.total;
    lj_tab_resize(L, t, 507, 0);
    assert(t->asize == 507 && t->hmask == 1 && !sj_tab_is_shaped(t));
    assert(G(L)->gc.total == before - released +
           507u * sizeof(TValue) + 2u * sizeof(Node));
    lua_getfield(L, i, "a");
    lua_getfield(L, i, "b");
    lua_getfield(L, i, "c");
    assert(lua_tointeger(L, -3) == i);
    assert(i == 3 ? lua_isnil(L, -2) : lua_tointeger(L, -2) == i + 1);
    assert(i == 3 ? lua_tointeger(L, -1) == 4 : lua_isnil(L, -1));
    lua_pop(L, 3);
  }
  lua_close(L);
  assert(ctx.net_bytes == 0);
}
#endif

static void verify_oom_table_intact(lua_State *L, int tidx,
                                    int n_arr, int n_hash)
{
  int i;
  for (i = 1; i <= n_arr; i++) {
    lua_rawgeti(L, tidx, i);
    assert(lua_isnumber(L, -1) && (int)lua_tonumber(L, -1) == i * 10);
    lua_pop(L, 1);
  }
  for (i = 1; i <= n_hash; i++) {
    char kbuf[32];
    snprintf(kbuf, sizeof(kbuf), "hk_%d", i);
    lua_getfield(L, tidx, kbuf);
    assert(lua_isnumber(L, -1) && (int)lua_tonumber(L, -1) == i * 100);
    lua_pop(L, 1);
  }
}

static void test_transactional_tab_resize_oom(void)
{
  lua_State *L = luaL_newstate();
  OOMAllocCtx ctx;
  int k, mode;
  assert(L != NULL);
  luaL_openlibs(L);

  memset(&ctx, 0, sizeof(ctx));
  ctx.orig_f = lua_getallocf(L, &ctx.orig_ud);
  lua_setallocf(L, oom_alloc_wrapper, &ctx);

  /* Test modes:
  **   0 = colocated array (asize<=8) + separated hash -> grow both >1600B
  **   1 = separated large array (asize=300) + hash -> shrink both into >1600B
  **   2 = separated large array (asize=300) + hash -> grow both >1600B
  **   3 = colocated array logical shrink (asize=8 -> 2) with evicted items -> hash
  */
  for (mode = 0; mode < 4; mode++) {
    int n_arr = (mode == 0 || mode == 3) ? 6 : 260;
    int n_hash = 80;
    uint32_t target_asize = (mode == 1) ? 220u : (mode == 3 ? 3u : 520u);
    uint32_t target_hbits = 8u; /* 256 nodes * 24B = 6144B > SJ_SLAB_MAX_SIZE */
    int i, tidx;
    GCtab *t;

    lua_createtable(L, n_arr, n_hash);
    tidx = lua_gettop(L);
    for (i = 1; i <= n_arr; i++) {
      lua_pushinteger(L, i * 10);
      lua_rawseti(L, tidx, i);
    }
    for (i = 1; i <= n_hash; i++) {
      char kbuf[32];
      snprintf(kbuf, sizeof(kbuf), "hk_%d", i);
      lua_pushinteger(L, i * 100);
      lua_setfield(L, tidx, kbuf);
    }
    t = tabV(L->base + tidx - 1);

    /* Inject OOM at allocation #1 (newnode) and allocation #2 (newarray). */
    for (k = 1; k <= 2; k++) {
      ResizeCallArgs args;
      GCSize tot_before;
      int rc;
      if (mode == 3 && k == 2)
        continue; /* Colocated logical shrink only allocates newnode (#1). */
      args.t = t;
      args.asize = target_asize;
      args.hbits = target_hbits;
      args.ctx = &ctx;
      args.fail_k = k;
      lua_pushcfunction(L, cp_tab_resize);
      lua_pushlightuserdata(L, &args);
      tot_before = G(L)->gc.total;
      rc = lua_pcall(L, 1, 0, 0);
      ctx.fail_countdown = 0;
      assert(rc == LUA_ERRMEM);
      /* Pop pre-interned fixed memerr string ("not enough memory", 0 new bytes). */
      lua_pop(L, 1);

      /* g->gc.total must not have leaked oldnode/oldarray or partial allocs! */
      assert(G(L)->gc.total == tot_before);
      verify_oom_table_intact(L, tidx, n_arr, n_hash);
#ifdef SJ_VERIFIER
      assert(sj_gc_verify_run(L, 0) == 0);
#endif
    }

    /* Now let the resize succeed without OOM and verify every key survives. */
    {
      ResizeCallArgs args;
      args.t = t;
      args.asize = target_asize;
      args.hbits = target_hbits;
      args.ctx = NULL;
      args.fail_k = 0;
      lua_pushcfunction(L, cp_tab_resize);
      lua_pushlightuserdata(L, &args);
      assert(lua_pcall(L, 1, 0, 0) == 0);
      verify_oom_table_intact(L, tidx, n_arr, n_hash);
    }

    /* Test under-sized hbits (passing hbits=1 when 80+ keys must fit in hash!). */
    {
      ResizeCallArgs args;
      args.t = t;
      args.asize = 2u;
      args.hbits = 1u;
      args.ctx = NULL;
      args.fail_k = 0;
      lua_pushcfunction(L, cp_tab_resize);
      lua_pushlightuserdata(L, &args);
      assert(lua_pcall(L, 1, 0, 0) == 0);
      assert(t->asize == 2u);
      assert((t->hmask + 1u) >= (uint32_t)(n_hash + (n_arr - 1)));
      verify_oom_table_intact(L, tidx, n_arr, n_hash);
    }

    lua_pop(L, 1);
    lua_gc(L, LUA_GCCOLLECT, 0);
  }

#ifdef SJ_VERIFIER
  assert(sj_gc_verify_run(L, 0) == 0);
#endif
  /* The allocator bridge routes each free to the allocator that owns it. */
  lua_close(L);
  assert(ctx.net_bytes == 0);
}

static int cp_nan_key(lua_State *L)
{
  lua_pushnumber(L, NAN);
  lua_pushboolean(L, 1);
  lua_rawset(L, 1);
  return 0;
}

static void test_resize_keys_and_accounting(void)
{
  /* Exactly eight keys stay in the hash at asize 9. Index 8 is the
  ** ninth when asize drops to 8, crossing a power-of-two boundary. */
  static const lua_Number keys[] = {
    -0.0, INT_MIN, 0.5, 9, LJ_MAX_ASIZE, HUGE_VAL, -HUGE_VAL, 2147483648.0, 1, 8
  };
  lua_State *L = luaL_newstate();
  global_State *g;
  GCtab *t;
  GCSize base;
  GCRef link;
  unsigned i;
  assert(L);
  g = G(L);
  lua_createtable(L, 0, 16);
  t = tabV(L->base);
  assert(t->colo > 0 && (t->colo & SJ_TAB_COLO_HASH));
  for (i = 0; i < sizeof(keys)/sizeof(keys[0]); i++) {
    lua_pushnumber(L, keys[i]);
    lua_pushinteger(L, i + 1);
    lua_rawset(L, 1);
  }
  lua_pushcfunction(L, cp_nan_key);
  lua_pushvalue(L, 1);
  assert(lua_pcall(L, 1, 0, 0) == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "NaN"));
  lua_pop(L, 1);
  lua_pushcfunction(L, c_direct_reasize);
  lua_pushvalue(L, 1);
  lua_pushnumber(L, UINT32_MAX);
  assert(lua_pcall(L, 2, 0, 0) == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "table overflow"));
  lua_pop(L, 1);
  assert(!t->asize && t->hmask == 15 && t->colo > 0);

  lj_gc_fullgc(L);
  assert(isblack(obj2gco(t)));
  base = g->gc.total;
  lj_tab_resize(L, t, 9, 0);
  assert(isblack(obj2gco(t)) && t->asize == 9 && t->hmask == 7 && t->colo < 0);
  assert(g->gc.total == base + 9 * sizeof(TValue) + 8 * sizeof(Node));
  lj_tab_resize(L, t, 8, 1);
  assert(t->asize == 8 && t->hmask == 15);
  lj_tab_resize(L, t, 8, 0);
  assert(g->gc.total == base + 8 * sizeof(TValue) + 16 * sizeof(Node));
  for (i = 0; i < sizeof(keys)/sizeof(keys[0]); i++) {
    lua_pushnumber(L, keys[i]);
    lua_rawget(L, 1);
    assert(lua_tointeger(L, -1) == (lua_Integer)i + 1);
    lua_pop(L, 1);
  }
  lua_rawgeti(L, 1, 0);
  assert(lua_tointeger(L, -1) == 1 && tvisnil(arrayslot(t, 0)));
  lua_pop(L, 1);

  /* A new young value puts this table on grayagain. Move that value to
  ** hash and back before GC, keeping both the link and referent alive. */
  lua_newtable(L);
  lua_pushinteger(L, 42);
  lua_rawseti(L, -2, 1);
  lua_rawseti(L, 1, 1);
  assert(isgray(obj2gco(t)) && gcref(g->gc.grayagain) == obj2gco(t));
  link = t->gclist;
  base = g->gc.total - 8 * sizeof(TValue) - 16 * sizeof(Node);
  lj_tab_resize(L, t, 0, 0);
  assert(!tvref(t->array) && !t->asize && t->hmask == 15);
  assert(g->gc.total == base + 16 * sizeof(Node));
  lj_tab_resize(L, t, 10, 0);
  assert(isgray(obj2gco(t)) && gcref(g->gc.grayagain) == obj2gco(t));
  assert(gcref(t->gclist) == gcref(link));
  assert(g->gc.total == base + 10 * sizeof(TValue) + 8 * sizeof(Node));
  lj_gc_fullgc(L);
  lua_rawgeti(L, 1, 1);
  lua_rawgeti(L, -1, 1);
  assert(lua_tointeger(L, -1) == 42);
  lua_pop(L, 3);

  /* All keys migrate. Exercise array-only growth across slab, segment
  ** and direct mappings, then repeated shrink down to zero. */
  lua_createtable(L, 0, 2);
  t = tabV(L->base);
  lua_pushinteger(L, 123);
  lua_rawseti(L, 1, 1);
  base = g->gc.total;
  {
    static const uint32_t sizes[] = {2, 6, 200, 201, 507, 32769, 65537, 6, 6, 0};
    for (i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++) {
      if (!sizes[i]) {
        lua_pushnil(L);
        lua_rawseti(L, 1, 1);
      }
      lj_tab_resize(L, t, sizes[i], 0);
      assert(t->asize == sizes[i] && !t->hmask);
      assert(g->gc.total == base + sizes[i] * sizeof(TValue));
      if (sizes[i]) {
        lua_rawgeti(L, 1, 1);
        assert(lua_tointeger(L, -1) == 123);
        lua_pop(L, 1);
      }
    }
  }
  lua_close(L);
}

/* -- 3. Direct-Bridge setint key<=0 & shaped-hole setstr_udata_nothrow --- */

static void test_direct_bridge_setint_and_shaped_hole(void)
{
  lua_State *L = luaL_newstate();
  void *t_arr_only, *vt1, *vt2;
  GCtab *gt_arr;
  assert(L != NULL);
  luaL_openlibs(L);

  /* 3a. Pure-array table (asize = 5, hmask = 0): key 0 and negative keys
  ** MUST NOT hit arrayslot(t, 0) (Lua 5.1 routes k <= 0 exclusively to hash). */
  t_arr_only = starvejit_tab_new_array_nothrow(L, 4u);
  assert(t_arr_only != NULL);
  gt_arr = (GCtab *)t_arr_only;
  settabV(L, L->top, gt_arr);
  L->top++;
  vt1 = starvejit_tab_new_array_nothrow(L, 1u);
  assert(vt1 != NULL);
  settabV(L, L->top, (GCtab *)vt1);
  L->top++;
  vt2 = starvejit_tab_new_array_nothrow(L, 1u);
  assert(vt2 != NULL);
  settabV(L, L->top, (GCtab *)vt2);
  L->top++;

  assert(gt_arr->asize == 5u && gt_arr->hmask == 0u);
  assert(starvejit_tab_can_setint_norehash(t_arr_only, 0) == 0);
  assert(starvejit_tab_can_setint_norehash(t_arr_only, -1) == 0);
  assert(starvejit_tab_can_setint_norehash(t_arr_only, INT_MIN) == 0);
  assert(starvejit_tab_setint_tab_norehash(L, t_arr_only, 0, vt1) == 0);
  assert(starvejit_tab_setint_tab_norehash(L, t_arr_only, -1, vt1) == 0);
  assert(tvisnil(arrayslot(gt_arr, 0)));

  /* Valid 1-based array key 1..4 succeeds in-place. */
  assert(starvejit_tab_can_setint_norehash(t_arr_only, 1) == 1);
  assert(starvejit_tab_setint_tab_norehash(L, t_arr_only, 1, vt1) == 1);
  assert(starvejit_tab_can_setint_norehash(t_arr_only, 4) == 1);
  assert(starvejit_tab_setint_tab_norehash(L, t_arr_only, 4, vt2) == 1);
  assert(starvejit_tab_can_setint_norehash(t_arr_only, 5) == 0);

  /* Once t_arr_only has a hash part (nrec > 0), k == 0 MUST route to hash
  ** so lua_rawgeti(L, idx, 0) actually retrieves vt2! */
  lua_createtable(L, 4, 4);
  {
    int m_idx = lua_gettop(L);
    void *t_mixed = (void *)tabV(L->base + m_idx - 1);
    assert(starvejit_tab_can_setint_norehash(t_mixed, 0) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_mixed, 0, vt2) == 1);
    assert(tvisnil(arrayslot((GCtab *)t_mixed, 0)));
    lua_rawgeti(L, m_idx, 0);
    assert(lua_istable(L, -1) && (void *)tabV(L->top - 1) == vt2);
    lua_pop(L, 2); /* pop value + t_mixed */
  }
  lua_pop(L, 3); /* pop vt2, vt1, gt_arr */

#if LJ_GC64
  /* 3b. Shaped table with nil hole + starvejit_tab_setstr_udata_nothrow:
  ** must reject setint_norehash on shaped table, and MUST unshape instead of
  ** transitioning across a deleted nil hole! */
  G(L)->sj_tnew_presize = 1;
  G(L)->sj_no_shape = 0;
  assert(luaL_dostring(L,
    "local function make_sh(u1, u2, u3)\n"
    "  local t = {}\n"
    "  t.a = u1; t.b = u2; t.c = u3\n"
    "  return t\n"
    "end\n"
    "for i = 1, 12 do\n"
    "  local t = make_sh(i, i + 1, i + 2)\n"
    "  assert(t.a == i)\n"
    "end\n"
    "_G.make_sh_fn = make_sh\n") == 0);

  {
    void *ud1 = lua_newuserdata(L, 16);
    void *ud2 = lua_newuserdata(L, 16);
    void *ud3 = lua_newuserdata(L, 16);
    void *ud4 = lua_newuserdata(L, 16);
    GCudata *gud4 = udataV(L->top - 1);
    GCstr *s_d = lj_str_newlit(L, "d");
    GCtab *sh_tab;
    int sh_idx;

    assert(ud1 && ud2 && ud3 && ud4);
    lua_getglobal(L, "make_sh_fn");
    lua_pushvalue(L, -5); /* ud1 */
    lua_pushvalue(L, -5); /* ud2 */
    lua_pushvalue(L, -5); /* ud3 */
    assert(lua_pcall(L, 3, 1, 0) == 0);
    sh_idx = lua_gettop(L);
    sh_tab = tabV(L->base + sh_idx - 1);
    assert(sj_tab_is_shaped(sh_tab));

    /* setint_norehash must refuse shaped table cleanly. */
    assert(starvejit_tab_can_setint_norehash(sh_tab, 1) == 0);
    assert(starvejit_tab_setint_tab_norehash(L, sh_tab, 1, sh_tab) == 0);

    /* Create a nil hole by deleting field "b". */
    lua_pushnil(L);
    lua_setfield(L, sh_idx, "b");
    assert(sj_tab_is_shaped(sh_tab));

    /* Inserting new key "d" via starvejit_tab_setstr_udata_nothrow must detect
    ** the nil hole, unshape sh_tab, and insert "d" -> gud4 into the hash part! */
    assert(starvejit_tab_setstr_udata_nothrow(L, sh_tab, s_d, gud4) == 1);
    assert(!sj_tab_is_shaped(sh_tab));

    lua_getfield(L, sh_idx, "a");
    assert(lua_touserdata(L, -1) == ud1);
    lua_pop(L, 1);
    lua_getfield(L, sh_idx, "b");
    assert(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, sh_idx, "c");
    assert(lua_touserdata(L, -1) == ud3);
    lua_pop(L, 1);
    lua_getfield(L, sh_idx, "d");
    assert(lua_touserdata(L, -1) == ud4);
    lua_pop(L, 1);

    lua_pop(L, 5); /* sh_tab + ud1..ud4 */
  }
#endif

  lua_gc(L, LUA_GCCOLLECT, 0);
#ifdef SJ_VERIFIER
  assert(sj_gc_verify_run(L, 0) == 0);
#endif
  lua_close(L);
}

/* -- 4. lj_mem_grow overflow boundary & sj_slab_trim exhausted bump ------ */

typedef struct GrowArgs {
  void *p;
  MSize sz;
  MSize lim;
  MSize esz;
} GrowArgs;

static int cp_mem_grow(lua_State *L)
{
  GrowArgs *g = (GrowArgs *)lua_touserdata(L, 1);
  g->p = lj_mem_grow(L, g->p, &g->sz, g->lim, g->esz);
  return 0;
}

static void test_mem_grow_and_slab_trim_bump(void)
{
  lua_State *L = luaL_newstate();
  GrowArgs ga;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  /* 4a. Grow from 0 -> LJ_MIN_VECSZ -> clamp at lim=12 -> throw LUA_ERRMEM atsz==lim. */
  memset(&ga, 0, sizeof(ga));
  ga.lim = 12u;
  ga.esz = (MSize)sizeof(TValue);
  lua_pushcfunction(L, cp_mem_grow);
  lua_pushlightuserdata(L, &ga);
  assert(lua_pcall(L, 1, 0, 0) == 0);
  assert(ga.p != NULL && ga.sz == LJ_MIN_VECSZ);

  lua_pushcfunction(L, cp_mem_grow);
  lua_pushlightuserdata(L, &ga);
  assert(lua_pcall(L, 1, 0, 0) == 0);
  assert(ga.p != NULL && ga.sz == 12u);

  /* Once sz == lim (12), lj_mem_grow MUST throw LUA_ERRMEM cleanly! */
  lua_pushcfunction(L, cp_mem_grow);
  lua_pushlightuserdata(L, &ga);
  rc = lua_pcall(L, 1, 0, 0);
  assert(rc == LUA_ERRMEM);
  lua_pop(L, 1);
  assert(ga.sz == 12u);

  /* Also verify high-bit lim boundary (sz = 0x80000000 >= lim = 0x80000000) throws
  ** LUA_ERRMEM without wrapping (sz << 1) to 0 -> LJ_MIN_VECSZ! */
  {
    GrowArgs hi;
    hi.p = NULL;
    hi.sz = 0x80000000u;
    hi.lim = 0x80000000u;
    hi.esz = 8u;
    lua_pushcfunction(L, cp_mem_grow);
    lua_pushlightuserdata(L, &hi);
    rc = lua_pcall(L, 1, 0, 0);
    assert(rc == LUA_ERRMEM);
    lua_pop(L, 1);
    assert(hi.sz == 0x80000000u);
  }

  lj_mem_free(G(L), ga.p, (size_t)ga.sz * sizeof(TValue));

#ifdef SJ_USE_SLAB
  /* Check every class, including a one-byte request in the 16B bin.
  ** Reallocating through the classes must preserve the first byte. */
  {
    global_State *g = G(L);
    GCSize before = g->gc.total;
    size_t old = 1;
    uint8_t *p = lj_mem_new_t(L, old, SJ_PROF_ALLOC_TAB_DATA);
    uint32_t cls;
    *p = 42;
    assert(sj_slab_cls2sz[0] == 16 && sj_slab_cls2sz[4] == 48);
    assert(lj_str_size(23) == 48);
    for (cls = 0; cls < SJ_SLAB_NCLASSES; cls++) {
      size_t sz = sj_slab_cls2sz[cls];
      assert(sz >= 2 * sizeof(uint64_t));
      assert(sj_slab_sz2cls[sj_slab_size_idx(sz)] == cls);
      p = lj_mem_realloc(L, p, old, sz);
      assert(*p == 42 && g->gc.total == before + sz);
      old = sz;
    }
    p = lj_mem_realloc(L, p, old, old + 1);
    assert(*p == 42 && g->gc.total == before + old + 1);
    p = lj_mem_realloc(L, p, old + 1, 8);
    assert(*p == 42 && g->gc.total == before + 8);
    lj_mem_free(g, p, 8);
    assert(g->gc.total == before);
  }

  /* 4b. Exhaust the 48B bump region and trim empty chunks between two
  ** survivors. Check the free slots are still in strict address order. */
  {
    global_State *g = G(L);
    SJSlabBin *bin4 = &g->sj_slab.bins[SJ_SLAB_CLS_UPVAL];
    enum { NSLOTS = 4500 };
    void **ptrs = (void **)malloc(NSLOTS * sizeof(void *));
    int i;
    assert(ptrs != NULL);
    for (i = 0; i < NSLOTS; i++) {
      ptrs[i] = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
      assert(ptrs[i] != NULL);
    }
    /* Exhaust any remaining unbumped slots in the active 48B chunk BEFORE
    ** freeing them (freeing inside the loop would push onto freelist and
    ** subsequent allocs would pop freelist instead of advancing bump!). */
    {
      enum { MAX_TAIL = 2048 };
      void *tail_ptrs[MAX_TAIL];
      int ntail = 0, ti;
      while (bin4->bump < bin4->bump_end) {
        assert(ntail < MAX_TAIL);
        tail_ptrs[ntail++] = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
      }
      assert(bin4->bump == bin4->bump_end);
      for (ti = 0; ti < ntail; ti++)
        lj_mem_free(g, tail_ptrs[ti], 48u);
    }
    assert(bin4->nchunks >= 3u);
    *(uint8_t *)ptrs[0] = 41;
    *(uint8_t *)ptrs[NSLOTS - 1] = 42;
    for (i = 1; i < NSLOTS - 1; i++)
      lj_mem_free(g, ptrs[i], 48u);

    {
      uint32_t chunks = bin4->nchunks;
      uint32_t seen = 0;
      void *p;
      sj_slab_trim(g);
      assert(bin4->nchunks >= 2u && bin4->nchunks < chunks);
      for (p = bin4->freelist; p; p = *(void **)p) {
        void *next = *(void **)p;
        assert(!next || (uintptr_t)p < (uintptr_t)next);
        assert(p != ptrs[0] && p != ptrs[NSLOTS - 1]);
        seen++;
      }
      assert(seen > 0 && seen == bin4->free_cnt);
    }
    assert(bin4->bump == NULL && bin4->bump_end == NULL);
    assert(*(uint8_t *)ptrs[0] == 41 && *(uint8_t *)ptrs[NSLOTS - 1] == 42);
    lj_mem_free(g, ptrs[0], 48u);
    lj_mem_free(g, ptrs[NSLOTS - 1], 48u);
    free(ptrs);
  }
#endif

#ifdef SJ_VERIFIER
  assert(sj_gc_verify_run(L, 0) == 0);
#endif
  lua_close(L);
}

#ifndef LUAJIT_USE_SYSMALLOC
static void test_dlmalloc_layouts(void)
{
  lua_State *L = luaL_newstate();
  enum { N = 320, BLOCK = 96 * 1024, DIRECT = 256 * 1024 };
  unsigned char *blocks[N][2], *big, *next;
  void *arenas[2];
  lua_Number *a;
  unsigned i, j;
  assert(L);
  for (j = 0; j < 2; j++) {
    arenas[j] = lj_alloc_create(&G(L)->prng);
    assert(arenas[j]);
    lj_alloc_setprng(arenas[j], &G(L)->prng);
  }
  /* A fresh arena supplies adjacent segment chunks. The previous allocation
  ** owns the last double until it is freed, even if its low bit is set. */
  a = lj_alloc_f(arenas[0], NULL, 0, 507 * sizeof(*a));
  next = lj_alloc_f(arenas[0], NULL, 0, 2048);
  assert(a && next && (uintptr_t)next - (uintptr_t)a == 4064);
  a[506] = 506.0;
  lj_alloc_f(arenas[0], next, 2048, 0);
  assert(a[506] == 506.0);
  next = lj_alloc_f(arenas[0], NULL, 0, 2048);
  assert(next);
  a[506] = 0x1.0000000000001p0;
  next = lj_alloc_f(arenas[0], next, 2048, 4096);
  assert(next && a[506] == 0x1.0000000000001p0);
  lj_alloc_f(arenas[0], a, 507 * sizeof(*a), 0);
  lj_alloc_f(arenas[0], next, 4096, 0);

  big = lj_alloc_f(arenas[0], NULL, 0, DIRECT);
  assert(big);
  big[0] = 41;
  big[DIRECT-1] = 42;
  big = lj_alloc_f(arenas[0], big, DIRECT, 2 * DIRECT);
  assert(big && big[0] == 41 && big[DIRECT-1] == 42);
  big = lj_alloc_f(arenas[0], big, 2 * DIRECT, DIRECT);
  assert(big && big[0] == 41 && big[DIRECT-1] == 42);

  /* Consecutive mappings allow prepend/append. Then interleave arenas
  ** to create separate segments beyond the 32 MiB warm retention limit. */
  for (j = 0; j < 2; j++)
    for (i = 0; i < 8; i++)
      blocks[i][j] = lj_alloc_f(arenas[j], NULL, 0, BLOCK);
  for (i = 8; i < N; i++)
    for (j = 0; j < 2; j++)
      blocks[i][j] = lj_alloc_f(arenas[j], NULL, 0, BLOCK);
  for (i = 0; i < N; i++)
    for (j = 0; j < 2; j++) {
      assert(blocks[i][j]);
      blocks[i][j][BLOCK-1] = (unsigned char)(i + j);
    }
  for (i = 0; i < N; i++)
    if (i % 64)
      for (j = 0; j < 2; j++)
        lj_alloc_f(arenas[j], blocks[i][j], BLOCK, 0);
  /* Release checks are spaced by the number of segments after the first
  ** scan. Drive another scan while every 64th block is still live. */
  for (i = 0; i < N; i++)
    for (j = 0; j < 2; j++) {
      void *p = lj_alloc_f(arenas[j], NULL, 0, BLOCK);
      assert(p);
      lj_alloc_f(arenas[j], p, BLOCK, 0);
    }
  for (i = 0; i < N; i += 64)
    for (j = 0; j < 2; j++) {
      assert(blocks[i][j][BLOCK-1] == (unsigned char)(i + j));
      lj_alloc_f(arenas[j], blocks[i][j], BLOCK, 0);
    }
  lj_alloc_f(arenas[0], big, DIRECT, 0);
  for (j = 0; j < 2; j++) lj_alloc_destroy(arenas[j]);
  lua_close(L);
}
#endif

/* -- 5. Real-time #ifdef SJ_VERIFIER slab/dlmalloc recall self-tests ----- */

#if defined(SJ_VERIFIER) && defined(SJ_USE_SLAB) && defined(__linux__)
static void expect_abort_in_fork(void (*fn)(lua_State *L), lua_State *L)
{
  pid_t pid;
  int st = 0;
  fflush(stdout);
  fflush(stderr);
  pid = fork();
  assert(pid >= 0);
  if (pid == 0) {
    FILE *dn = freopen("/dev/null", "w", stderr);
    (void)dn;
    fn(L);
    _exit(0); /* Must never reach here! */
  }
  assert(waitpid(pid, &st, 0) == pid);
  assert(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT);
}

static void bad_free_slab_into_dlmalloc(lua_State *L)
{
  void *p48 = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
  /* Wrongly free 48B slab slot with osize=2048 (> SJ_SLAB_MAX_SIZE)! */
  lj_mem_free(G(L), p48, 2048u);
}

static void bad_free_dlmalloc_into_slab48(lua_State *L)
{
  void *p2048 = lj_mem_new_t(L, 2048u, SJ_PROF_ALLOC_TAB_DATA);
  /* Wrongly free 2048B dlmalloc block with osize=48 into sj_slab.bins[4]! */
  lj_mem_free(G(L), p2048, 48u);
}

static void bad_free_slab48_wrong_class(lua_State *L)
{
  void *p48 = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
  /* Wrongly free 48B slab slot (cls 4) as 96B (cls 10)! */
  lj_mem_free(G(L), p48, 96u);
}

static void bad_double_free_slab48(lua_State *L)
{
  void *p48 = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
  lj_mem_free(G(L), p48, 48u);
  lj_mem_free(G(L), p48, 48u);
}

static void bad_trim_freelist_cycle(lua_State *L)
{
  enum { NSLOTS = 32 };
  void *slots[NSLOTS];
  int i;
  for (i = 0; i < NSLOTS; i++)
    slots[i] = lj_mem_new_t(L, 48u, SJ_PROF_ALLOC_TAB_DATA);
  for (i = 0; i < NSLOTS; i++)
    lj_mem_free(G(L), slots[i], 48u);
  /* Corrupt a link after free so the cycle is first seen by the trim sort. */
  *(void **)slots[0] = slots[7];
  alarm(5);  /* SIGALRM fails the test if the sort hangs. */
  sj_slab_trim(G(L));
}

#ifndef LUAJIT_USE_SYSMALLOC
static void bad_dlmalloc_starvejit_15w_corrupt_head(lua_State *L)
{
  uint64_t *p = (uint64_t *)lj_mem_new_t(L, 2048u, SJ_PROF_ALLOC_TAB_DATA);
  /* Simulate STARVEJIT-15W: prev_foot = 506.0 (0x407fa00000000000), head = 0. */
  p[-2] = 0x407fa00000000000ULL;
  p[-1] = 0x0ULL;
  lj_mem_free(G(L), p, 2048u);
}
#endif

static void test_realtime_verifier_recall(void)
{
  lua_State *L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  expect_abort_in_fork(bad_free_slab_into_dlmalloc, L);
  expect_abort_in_fork(bad_free_dlmalloc_into_slab48, L);
  expect_abort_in_fork(bad_free_slab48_wrong_class, L);
  expect_abort_in_fork(bad_double_free_slab48, L);
  expect_abort_in_fork(bad_trim_freelist_cycle, L);
#ifndef LUAJIT_USE_SYSMALLOC
  expect_abort_in_fork(bad_dlmalloc_starvejit_15w_corrupt_head, L);
#endif

  assert(sj_gc_verify_run(L, 0) == 0);
  lua_close(L);
}
#endif

int main(void)
{
  test_shaped_tab_reasize();
#if LJ_GC64
  test_shaped_resize_rollback();
#endif
  test_transactional_tab_resize_oom();
  test_resize_keys_and_accounting();
  test_direct_bridge_setint_and_shaped_hole();
  test_mem_grow_and_slab_trim_bump();
#ifndef LUAJIT_USE_SYSMALLOC
  test_dlmalloc_layouts();
#endif
#if defined(SJ_VERIFIER) && defined(SJ_USE_SLAB) && defined(__linux__)
  test_realtime_verifier_recall();
#endif
  printf("SENTRY_SLAB_ALLOC_C_OK\n");
  return 0;
}
