/*
** StarveJIT Round 28A Part 0 C-API unit tests:
**  1. SJ_DARG_OPT_UDATA_THIS (valid udata, nil, absent, wrong MT, destroyed NULL this)
**  2. starvejit_tab_can_setstr_norehash / starvejit_tab_setstr_udata_norehash
**  3. starvejit_tab_new_1kv_nothrow
**  4. starvejit_tab_can_setint_norehash / starvejit_tab_setint_tab_norehash
**  5. GC write-barrier survival under forced full GC cycles.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#ifndef STARVEJIT
#define STARVEJIT 1
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_ir.h"
#include "lj_ircall.h"
#include "lj_dispatch.h"
#include "lj_mjit.h"

#ifndef STARVEJIT_HAS_R28_BRIDGE_HELPERS
#error "STARVEJIT_HAS_R28_BRIDGE_HELPERS must be defined"
#endif

static const char *const kMtName = "R28MockEnt";
static const char *const kOtherMtName = "R28OtherUD";
static int g_tag_sentinel = 42;

typedef struct MockEnt {
  int id;
  struct MockEnt *parent;
} MockEnt;

typedef struct MockProxy {
  void *tag;
  MockEnt *self;
} MockProxy;

static int g_direct_hits = 0;
static int g_lua_hits = 0;

static int32_t nat_set_parent(void *self_p, void *parent_p)
{
  MockEnt *e = (MockEnt *)self_p;
  MockEnt *p = (MockEnt *)parent_p;
  g_direct_hits++;
  e->parent = p;
  return 0;
}

static int lua_set_parent(lua_State *L)
{
  MockProxy *self = (MockProxy *)luaL_checkudata(L, 1, kMtName);
  MockEnt *parent = NULL;
  g_lua_hits++;
  if (!self->self) {
    lua_pushstring(L, "destroyed_self");
    return 1;
  }
  if (!lua_isnoneornil(L, 2)) {
    MockProxy *pp = (MockProxy *)lua_touserdata(L, 2);
    int ok = 0;
    if (pp && lua_objlen(L, 2) >= sizeof(MockProxy) && lua_getmetatable(L, 2)) {
      luaL_getmetatable(L, kMtName);
      ok = lua_rawequal(L, -1, -2);
      lua_pop(L, 2);
    }
    if (!ok || pp->tag != &g_tag_sentinel || pp->self == NULL) {
      lua_pushstring(L, "bad_parent");
      return 1;
    }
    parent = pp->self;
  }
  self->self->parent = parent;
  return 0;
}

static void push_mock_ent(lua_State *L, MockEnt *e)
{
  MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
  p->tag = &g_tag_sentinel;
  p->self = e;
  luaL_getmetatable(L, kMtName);
  lua_setmetatable(L, -2);
}

static void test_opt_udata_this(void)
{
  lua_State *L = luaL_newstate();
  MockEnt e1 = { 1, NULL }, e2 = { 2, NULL }, e3 = { 3, NULL };
  SJDirectCFuncDesc desc;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, kMtName);
  lua_pushvalue(L, -1);
  lua_setfield(L, -2, "__index");
  lua_pushcfunction(L, lua_set_parent);
  lua_setfield(L, -2, "SetParent");
  lua_pop(L, 1);

  luaL_newmetatable(L, kOtherMtName);
  lua_pop(L, 1);

  memset(&desc, 0, sizeof(desc));
  desc.lua_cfunc = lua_set_parent;
  desc.native_fn = (void *)nat_set_parent;
  desc.min_lua_args = 1;
  desc.nlua_args = 2;
  desc.nnative_args = 2;
  desc.arg_kinds[0] = SJ_DARG_SELF_THIS;
  desc.arg_kinds[1] = SJ_DARG_OPT_UDATA_THIS;
  desc.ret_kind = SJ_DRET_VOID;
  desc.flags = SJ_DCALL_NOFPRCLOBBER;
  desc.ud_mt_name = kMtName;
  desc.min_ud_len = (uint32_t)sizeof(MockProxy);
  desc.tag_ofs = 0;
  desc.this_ofs = (uint16_t)offsetof(MockProxy, self);
  desc.expected_tag = &g_tag_sentinel;
  rc = starvejit_register_direct_cfunc(L, &desc);
  assert(rc == 0);

  push_mock_ent(L, &e1); lua_setglobal(L, "e1");
  push_mock_ent(L, &e2); lua_setglobal(L, "e2");
  push_mock_ent(L, &e3); lua_setglobal(L, "e3");

  {
    MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    p->tag = &g_tag_sentinel;
    p->self = NULL;
    luaL_getmetatable(L, kMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "dead");
  }
  {
    MockProxy *p = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    p->tag = &g_tag_sentinel;
    p->self = &e3;
    luaL_getmetatable(L, kOtherMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "other");
  }

  /* 1. Valid parent userdata */
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent(e2) end");
  assert(rc == 0);
  assert(e1.parent == &e2);
  assert(g_direct_hits > 300);

  /* 2. Explicit nil parent */
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent(nil) end");
  assert(rc == 0);
  assert(e1.parent == NULL);
  assert(g_direct_hits > 300);

  /* 3. Absent parent arg (1-arg call) */
  e1.parent = &e2;
  g_direct_hits = 0; g_lua_hits = 0;
  rc = luaL_dostring(L, "for i = 1, 500 do e1:SetParent() end");
  assert(rc == 0);
  assert(e1.parent == NULL);
  assert(g_direct_hits > 300);

  /* 4. Side-exit on wrong MT / destroyed parent / number -> clean deopt */
  e1.parent = &e2;
  rc = luaL_dostring(L,
    "local function run(x) return e1:SetParent(x) end\n"
    "for i = 1, 300 do assert(run(e3) == nil) end\n"
    "assert(run(other) == 'bad_parent')\n"
    "assert(run(dead) == 'bad_parent')\n"
    "assert(run(123) == 'bad_parent')\n"
    "assert(run(nil) == nil)\n");
  assert(rc == 0);
  assert(e1.parent == NULL);

  lua_close(L);
  printf("  [PASS] SJ_DARG_OPT_UDATA_THIS\n");
}

static void push_gctab(lua_State *L, void *tab_ptr)
{
  assert(lua_checkstack(L, 1));
  settabV(L, L->top, (GCtab *)tab_ptr);
  L->top++;
}

static GCstr *intern_and_root(lua_State *L, int tbl_idx, int slot, const char *s)
{
  GCstr *gs;
  lua_pushstring(L, s);
  gs = strV(L->top - 1);
  lua_rawseti(L, tbl_idx, slot);
  return gs;
}

static void test_norehash_table_helpers(void)
{
  lua_State *L = luaL_newstate();
  int mt_ref, i, rc;
  void *pay1 = NULL, *pay2 = NULL, *pay3 = NULL;
  void *ud1, *ud2, *ud3;
  GCstr *s_ent, *s_k1, *s_k2, *s_k3, *s_k4, *s_k5;
  void *t1kv, *t_empty, *t_hash4, *t_ents;

  assert(L != NULL);
  luaL_openlibs(L);

  luaL_newmetatable(L, "R28UD");
  mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);

  /* Keep strings rooted in a global table so GC won't collect them before insertion */
  lua_newtable(L);
  s_ent = intern_and_root(L, -2, 1, "entity");
  s_k1  = intern_and_root(L, -2, 2, "k_alpha");
  s_k2  = intern_and_root(L, -2, 3, "k_beta");
  s_k3  = intern_and_root(L, -2, 4, "k_gamma");
  s_k4  = intern_and_root(L, -2, 5, "k_delta");
  s_k5  = intern_and_root(L, -2, 6, "k_eps");
  lua_setglobal(L, "_str_roots");

  /* 1. starvejit_tab_new_1kv_nothrow */
  ud1 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay1);
  assert(ud1 && pay1);
  *(uint64_t *)pay1 = 0x1111222233334444ULL;
  t1kv = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud1);
  assert(t1kv != NULL);
  push_gctab(L, t1kv);
  lua_setglobal(L, "t1kv");

  /* Force full GC to verify t1kv + ud1 + s_ent are properly reachable & intact */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "assert(type(t1kv) == 'table')\n"
    "assert(type(t1kv.entity) == 'userdata')\n"
    "t1kv.extra = 99\n"
    "assert(t1kv.extra == 99 and type(t1kv.entity) == 'userdata')\n");
  assert(rc == 0);

  /* 2. Empty table -> can_setstr == 0 and setstr == 0 without mutating */
  lua_newtable(L);
  t_empty = (void *)lua_topointer(L, -1);
  assert(starvejit_tab_can_setstr_norehash(t_empty, (void *)s_k1) == 0);
  assert(starvejit_tab_setstr_udata_norehash(L, t_empty, (void *)s_k1, ud1) == 0);
  lua_setglobal(L, "t_empty");
  rc = luaL_dostring(L, "assert(next(t_empty) == nil)");
  assert(rc == 0);

  /* 3. Pre-sized hash table (4 hash slots): fill 4 keys (with collisions), overwrite, then bail on 5th */
  lua_createtable(L, 0, 4);
  t_hash4 = (void *)lua_topointer(L, -1);
  lua_setglobal(L, "t_hash4");
  /* Force GC so t_hash4 turns black/old, testing write barriers on subsequent white ud inserts! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  ud2 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay2);
  ud3 = starvejit_newuserdata_mt_nothrow(L, 16, mt_ref, &pay3);
  assert(ud2 && pay2 && ud3 && pay3);
  *(uint64_t *)pay2 = 0x5555666677778888ULL;
  *(uint64_t *)pay3 = 0x9999aaaabbbbccccULL;

  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k1) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k1, ud1) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k2) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k2, ud2) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k3) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k3, ud3) == 1);
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k4) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k4, ud2) == 1);
  /* Overwrite existing key when full must still succeed! */
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k2) == 1);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k2, ud3) == 1);
  /* 5th distinct key in 4-slot hash MUST fail without mutating */
  assert(starvejit_tab_can_setstr_norehash(t_hash4, (void *)s_k5) == 0);
  assert(starvejit_tab_setstr_udata_norehash(L, t_hash4, (void *)s_k5, ud1) == 0);

  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "assert(type(t_hash4.k_alpha) == 'userdata')\n"
    "assert(t_hash4.k_beta == t_hash4.k_gamma)\n"
    "assert(type(t_hash4.k_delta) == 'userdata')\n"
    "assert(t_hash4.k_eps == nil)\n");
  assert(rc == 0);

  /* 4. starvejit_tab_can_setint_norehash & starvejit_tab_setint_tab_norehash */
  lua_createtable(L, 8, 4);
  t_ents = (void *)lua_topointer(L, -1);
  lua_setglobal(L, "Ents");
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Array-part slots 1..4 */
  for (i = 1; i <= 4; i++) {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud1);
    assert(val_t != NULL);
    assert(starvejit_tab_can_setint_norehash(t_ents, i) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, i, val_t) == 1);
  }
  /* Hash-part integer keys (beyond asize=8): 4 keys fit, 5th bails */
  for (i = 0; i < 4; i++) {
    int32_t k = 10000 + i;
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud2);
    assert(val_t != NULL);
    assert(starvejit_tab_can_setint_norehash(t_ents, k) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, k, val_t) == 1);
  }
  /* Overwrite existing hash int key when full */
  {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud3);
    assert(starvejit_tab_can_setint_norehash(t_ents, 10002) == 1);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, 10002, val_t) == 1);
  }
  /* 5th hash int key must bail pre-mutation */
  {
    void *val_t = starvejit_tab_new_1kv_nothrow(L, (void *)s_ent, ud3);
    assert(starvejit_tab_can_setint_norehash(t_ents, 10099) == 0);
    assert(starvejit_tab_setint_tab_norehash(L, t_ents, 10099, val_t) == 0);
  }

  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  rc = luaL_dostring(L,
    "for i = 1, 4 do assert(type(Ents[i]) == 'table' and type(Ents[i].entity) == 'userdata') end\n"
    "for i = 0, 3 do assert(type(Ents[10000+i]) == 'table' and type(Ents[10000+i].entity) == 'userdata') end\n"
    "assert(Ents[10099] == nil)\n");
  assert(rc == 0);

  lua_close(L);
  printf("  [PASS] Zero-throw table helpers (str/1kv/int + GC barriers)\n");
}

/* --- Part 3: SJ_DRET_UDATA NULL-deopt guard regression (lj_opt_fold.c CALLXS KNULL) --- */
static int g_ud_ret_mt_ref = LUA_NOREF;
static int g_ud_ret_native_ok = 0;
static int g_ud_ret_native_bail = 0;
static int g_ud_ret_fallback_calls = 0;

static int cf_make_udata_fallback(lua_State *L)
{
  int32_t k = (int32_t)luaL_checkinteger(L, 1);
  uint32_t *pay = (uint32_t *)lua_newuserdata(L, 16);
  g_ud_ret_fallback_calls++;
  pay[0] = (uint32_t)k;
  pay[1] = 0xfb000001u;
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_ud_ret_mt_ref);
  lua_setmetatable(L, -2);
  return 1;
}

static void *dir_make_udata_or_bail(lua_State *L, int32_t k)
{
  void *pay = NULL;
  void *ud;
  /* Return NULL on k == 100 and k == 150 inside hot compiled trace to test
     IRTG(IR_NE, IRT_UDATA), CALLXS, KNULL deopt guard (must NOT be folded away!). */
  if (k == 100 || k == 150) {
    g_ud_ret_native_bail++;
    return NULL;
  }
  ud = starvejit_newuserdata_mt_nothrow(L, 16, g_ud_ret_mt_ref, &pay);
  if (!ud || !pay)
    return NULL;
  ((uint32_t *)pay)[0] = (uint32_t)k;
  ((uint32_t *)pay)[1] = 0xda7a0001u;
  g_ud_ret_native_ok++;
  return ud;
}

static int cf_udata_get_id(lua_State *L)
{
  uint32_t *pay = (uint32_t *)lua_touserdata(L, 1);
  assert(pay != NULL);
  lua_pushinteger(L, (lua_Integer)pay[0]);
  return 1;
}

static void test_dret_udata_null_deopt(void)
{
  lua_State *L = luaL_newstate();
  SJDirectCFuncDesc d;
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  g_ud_ret_native_ok = 0;
  g_ud_ret_native_bail = 0;
  g_ud_ret_fallback_calls = 0;

  luaL_newmetatable(L, "SJTestUdataRetMT");
  lua_newtable(L);
  lua_pushcfunction(L, cf_udata_get_id);
  lua_setfield(L, -2, "GetId");
  lua_setfield(L, -2, "__index");
  g_ud_ret_mt_ref = luaL_ref(L, LUA_REGISTRYINDEX);

  memset(&d, 0, sizeof(d));
  d.lua_cfunc = cf_make_udata_fallback;
  d.match_uv0_lud = 0;
  d.native_fn = (void *)dir_make_udata_or_bail;
  d.nlua_args = 1;
  d.nnative_args = 2;
  d.arg_kinds[0] = SJ_DARG_LUA_STATE; d.arg_lua_pos[0] = 0;
  d.arg_kinds[1] = SJ_DARG_INT32;     d.arg_lua_pos[1] = 1;
  d.ret_kind = SJ_DRET_UDATA;
  assert(starvejit_register_direct_cfunc(L, &d) == 0);

  lua_pushcfunction(L, cf_make_udata_fallback);
  lua_setglobal(L, "make_udata");

  /* Hot loop dereferences returned userdata's metatable via u:GetId() on EVERY iter.
     Without LJFOLD(NE CALLXS KNULL), iter 100 would SIGSEGV dereferencing NULL->metatable! */
  rc = luaL_dostring(L,
    "local sum = 0\n"
    "for i = 1, 200 do\n"
    "  local u = make_udata(i)\n"
    "  assert(type(u) == 'userdata')\n"
    "  sum = sum + u:GetId()\n"
    "end\n"
    "assert(sum == 20100, 'bad sum: ' .. tostring(sum))\n");
  if (rc != 0) {
    fprintf(stderr, "test_dret_udata_null_deopt Lua error: %s\n", lua_tostring(L, -1));
    assert(0);
  }
  assert(g_ud_ret_native_ok > 50);
  assert(g_ud_ret_native_bail >= 2);
  assert(g_ud_ret_fallback_calls >= 2);

  lua_close(L);
  g_ud_ret_mt_ref = LUA_NOREF;
  printf("  [PASS] SJ_DRET_UDATA NULL-deopt guard (native_ok=%d, native_bail=%d, fallback=%d)\n",
         g_ud_ret_native_ok, g_ud_ret_native_bail, g_ud_ret_fallback_calls);
}

/* --- Part 4: Sentry Cluster 1 (STARVEJIT-SJ & STARVEJIT-RS) & Cluster 6 regressions --- */
static void sj_dummy_line_hook(lua_State *L, lua_Debug *ar)
{
  (void)L;
  (void)ar;
}

static int cf_sj_sethook_mid_stitch(lua_State *L)
{
  int i = (int)lua_tointeger(L, 1);
  /* Iteration 58 (MJIT=0) / 116 (MJIT=1): cont_stitch is actively recording T_2
     with J->parent == 0, J->exitno == 1. lua_sethook calls lj_trace_abort(g) +
     lj_trace_flushall(L), wiping J->trace[1] = NULL before trace_abort runs. */
  if (i == 58 || i == 116) {
    lua_sethook(L, sj_dummy_line_hook, LUA_MASKLINE, 0);
    lua_sethook(L, NULL, 0, 0);
  }
  return 0;
}

static int g_rs_imm_ref = LUA_NOREF;

static int cf_rs_setupval_mid_record(lua_State *L)
{
  int i = (int)lua_tointeger(L, 1);
  int trig = (int)lua_tointeger(L, 2);
  if (i == trig && g_rs_imm_ref != LUA_NOREF) {
    /* Mutate an immutable upvalue via C API lua_setupvalue, which calls
       lj_trace_flushall(L) WITHOUT calling lj_trace_abort(g). */
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_rs_imm_ref);
    lua_pushinteger(L, 777);
    assert(lua_setupvalue(L, -2, 1) != NULL);
    lua_pop(L, 1);
  }
  return 0;
}

static void test_sentry_sj_and_rs_trace_null_slots(void)
{
  /* 1. STARVEJIT-SJ: lua_sethook during active stitched trace recording */
  {
    lua_State *L = luaL_newstate();
    int rc;
    assert(L != NULL);
    luaL_openlibs(L);
    lua_register(L, "c_sethook_trigger", cf_sj_sethook_mid_stitch);
    rc = luaL_dostring(L,
      "local s = 0\n"
      "for i = 1, 160 do\n"
      "  local x = tonumber('ff', 16)\n"
      "  c_sethook_trigger(i)\n"
      "  s = s + x + i\n"
      "end\n"
      "assert(s == 160 * 255 + (160 * 161) / 2)\n");
    assert(rc == 0);
    lua_close(L);
  }

  /* 2. STARVEJIT-RS (Path A): lua_setupvalue mid-recording across stitch, side-trace,
     and temporarily-unpatched BC_JFUNCF (J->patchpc != NULL) */
  {
    int trig;
    for (trig = 57; trig <= 60; trig++) {
      lua_State *L = luaL_newstate();
      int rc;
      assert(L != NULL);
      luaL_openlibs(L);
      lua_register(L, "c_setupval_trigger", cf_rs_setupval_mid_record);
      rc = luaL_dostring(L, "local uv = 10; return function() return uv end");
      assert(rc == 0);
      g_rs_imm_ref = luaL_ref(L, LUA_REGISTRYINDEX);

      lua_pushinteger(L, trig);
      lua_setglobal(L, "TRIG");
      rc = luaL_dostring(L,
        "local function hot_leaf(v) return v + 1 end\n"
        "for k = 1, 120 do hot_leaf(k) end\n"
        "local s = 0\n"
        "for i = 1, 150 do\n"
        "  local x = tonumber('ff', 16)\n"
        "  local y = hot_leaf(i)\n"
        "  if i >= 100 then\n"
        "    c_setupval_trigger(i, TRIG + 53)\n"
        "    s = s + x + y\n"
        "  else\n"
        "    c_setupval_trigger(i, TRIG)\n"
        "    s = s + x + y\n"
        "  end\n"
        "end\n"
        "assert(hot_leaf(41) == 42)\n");
      assert(rc == 0);
      g_rs_imm_ref = LUA_NOREF;
      lua_close(L);
    }
  }

#if LJ_HASJIT
  /* 3. STARVEJIT-RS (Path B): Direct whitebox test of trace_flushroot / lj_trace_flushall
     when a prototype's pt->trace -> nextroot chain contains a NULL J->trace[] slot
     (exact crash state of STARVEJIT-RS ev0/ev1: flushing lower root i=4/13 while
     pt->trace -> ... -> nextroot=1038/1129 points to J->trace[nextroot] == NULL). */
  {
    lua_State *L = luaL_newstate();
    jit_State *J;
    GCfunc *fn;
    GCproto *pt;
    TraceNo t1, t2, t3;
    GCtrace *tr2;
    int rc;
    assert(L != NULL);
    luaL_openlibs(L);
    rc = luaL_dostring(L,
      "function multi_root(m)\n"
      "  local s = 0\n"
      "  if m == 1 then for i = 1, 150 do s = s + i end\n"
      "  elseif m == 2 then for i = 1, 150 do s = s + i * 2 end\n"
      "  else for i = 1, 150 do s = s + i * 3 end end\n"
      "  return s\n"
      "end\n"
      "assert(multi_root(1) == 11325)\n"
      "assert(multi_root(2) == 22650)\n"
      "assert(multi_root(3) == 33975)\n");
    assert(rc == 0);

    J = L2J(L);
    if (J->flags & JIT_F_ON) {
      lua_getglobal(L, "multi_root");
      assert(lua_isfunction(L, -1));
      fn = funcV(L->top - 1);
      assert(isluafunc(fn));
      pt = funcproto(fn);
      lua_pop(L, 1);

      t1 = pt->trace;
      if (t1 > 0 && t1 < J->sizetrace && traceref(J, t1)) {
        t2 = traceref(J, t1)->nextroot;
        if (t2 > 0 && t2 < J->sizetrace && (tr2 = traceref(J, t2)) != NULL) {
          t3 = tr2->nextroot;
          if (t3 > 0 && t3 < J->sizetrace && traceref(J, t3) != NULL) {
            /* Unpatch tr2's own bytecode (as eviction did when freeing tr2),
               then null out middle slot J->trace[t2] while leaving
               t1->nextroot == t2 dangling at NULL and t3 still patched behind it!
               Pre-fix: lj_trace_flushall crashes in trace_flushroot dereferencing
               traceref(J, t2) == NULL, and even if t1 survived, t3 would be
               stranded with pt->trace == 0 and keep a dangling BC_JFORL! */
            BCIns *pc2 = mref(tr2->startpc, BCIns);
            if (pc2 && bc_op(tr2->startins) == BC_FORL && bc_op(*pc2) == BC_JFORL) {
              *pc2 = tr2->startins;
              if (bc_op(pc2[bc_j(tr2->startins)]) == BC_JFORI)
                setbc_op(&pc2[bc_j(tr2->startins)], BC_FORI);
            } else if (pc2 && (bc_op(*pc2) == BC_JLOOP || bc_op(*pc2) == BC_JITERL ||
                               bc_op(*pc2) == BC_JFUNCF)) {
              *pc2 = tr2->startins;
            }
            setgcrefnull(J->trace[t2]);
            /* Clear tr2->traceno so GC sweep frees tr2 cleanly (no leak). */
            tr2->traceno = 0;
            tr2->link = 0;
            tr2->nextroot = 0;
            luaJIT_setmode(L, 0, LUAJIT_MODE_FLUSH);
            assert(pt->trace == 0);
          }
        }
      }
      rc = luaL_dostring(L,
        "assert(multi_root(1) == 11325 and multi_root(2) == 22650 and multi_root(3) == 33975)");
      assert(rc == 0);
    }
    lua_close(L);
  }
#endif

  printf("  [PASS] STARVEJIT-SJ & STARVEJIT-RS NULL-slot & mid-record flush regressions\n");
}

static void test_sentry_flush_storm_mitigation(void)
{
  /* 1. Empty-cache lua_sethook + luaL_loadbuffer storm (workshop-3014076942 main_loader) */
  {
    lua_State *L = luaL_newstate();
    SJRuntimeSnapshot snap;
    int i, rc;
    assert(L != NULL);
    luaL_openlibs(L);

    for (i = 0; i < 10000; i++) {
      lua_sethook(L, sj_dummy_line_hook, LUA_MASKCALL, 0);
      rc = luaL_loadbuffer(L, "return 1", 8, "main_loader");
      assert(rc == 0);
      lua_pop(L, 1);
      lua_sethook(L, NULL, 0, 0);
    }
    assert(starvejit_get_runtime_snapshot(L, &snap) == 1);
    /* Empty-cache hook toggles must NOT inflate traces_flushed to 10,000! */
    assert(snap.traces_flushed <= 2);
    lua_close(L);
  }

  /* 2. Repeated non-empty compile + flush thrash storm -> progressive cooldown */
  {
    lua_State *L = luaL_newstate();
    SJRuntimeSnapshot snap;
    int rc;
    assert(L != NULL);
    luaL_openlibs(L);
    lua_register(L, "c_hook_toggle", cf_sj_sethook_mid_stitch);
    rc = luaL_dostring(L,
      "local function hook() end\n"
      "local total = 0\n"
      "for outer = 1, 300 do\n"
      "  local s = 0\n"
      "  for i = 1, 150 do s = s + i end\n"
      "  total = total + s\n"
      "  debug.sethook(hook, 'c')\n"
      "  debug.sethook()\n"
      "end\n"
      "assert(total == 300 * 11325)\n");
    assert(rc == 0);
    assert(starvejit_get_runtime_snapshot(L, &snap) == 1);
    /* Progressive hotloop cooldown caps non-empty flushes far below 300! */
    assert(snap.traces_flushed < 80);
    lua_close(L);
  }

  printf("  [PASS] Cluster 6 empty-cache sethook storm & flush-thrash backoff\n");
}

/* --- Part 5: Selective sj_ccall_blacklist trace flush, Direct-Bridge bailout guard,
**             and Spawn hot-path empty-pairs / FNEW abort avoidance --- */
static int g_sel_reenter_arm = 0;
static int g_sel_reenter_hits = 0;

static int cf_sel_good_leaf(lua_State *L)
{
  lua_Number x = lua_tonumber(L, 1);
  lua_pushnumber(L, x + 2.0);
  return 1;
}

static int cf_sel_reenter_root(lua_State *L)
{
  lua_Number x = lua_tonumber(L, 1);
  if (g_sel_reenter_arm) {
    g_sel_reenter_hits++;
    lua_getglobal(L, "on_entity_wake_cb");
    lua_pushnumber(L, x);
    lua_call(L, 1, 1);
    return 1;
  }
  lua_pushnumber(L, x + 1.0);
  return 1;
}

static int cf_sel_reenter_side(lua_State *L)
{
  lua_Number x = lua_tonumber(L, 1);
  if (g_sel_reenter_arm == 2) {
    g_sel_reenter_hits++;
    lua_getglobal(L, "on_entity_wake_cb");
    lua_pushnumber(L, x);
    lua_call(L, 1, 1);
    return 1;
  }
  lua_pushnumber(L, x + 3.0);
  return 1;
}

static int32_t nat_direct_guard_bool(void *self_p)
{
  MockEnt *e = (MockEnt *)self_p;
  return e->id > 0 ? 1 : 0;
}

static int lua_direct_guard_bool(lua_State *L)
{
  if (lua_isuserdata(L, 1)) {
    MockProxy *p = (MockProxy *)lua_touserdata(L, 1);
    if (p && p->self) {
      lua_pushboolean(L, p->self->id > 0);
      return 1;
    }
  }
  lua_pushboolean(L, 0);
  return 1;
}

#if LJ_HASJIT
static GCproto *get_global_proto(lua_State *L, const char *name)
{
  GCfunc *fn;
  lua_getglobal(L, name);
  assert(lua_isfunction(L, -1));
  fn = funcV(L->top - 1);
  assert(isluafunc(fn));
  lua_pop(L, 1);
  return funcproto(fn);
}

static int any_trace_has_sj_ccall_to(jit_State *J, lua_CFunction target_cf)
{
  TraceNo i;
  for (i = 1; i < J->sizetrace; i++) {
    GCtrace *T = traceref(J, i);
    IRRef ref;
    if (!T || T == &J->cur || !T->ir) continue;
    for (ref = REF_FIRST; ref < T->nins; ref++) {
      const IRIns *ir = &T->ir[ref];
      if (ir->o == IR_CALLS && ir->op2 == IRCALL_sj_jit_ccall) {
        const IRIns *c3 = &T->ir[ir->op1];
        if (c3->o == IR_CARG) {
          const IRIns *c2 = &T->ir[c3->op1];
          if (c2->o == IR_CARG) {
            const IRIns *c1 = &T->ir[c2->op1];
            if (c1->o == IR_CARG) {
              const IRIns *fn_ir = &T->ir[c1->op1];
              if (fn_ir->o == IR_KGC && irt_type(fn_ir->t) == IRT_FUNC) {
                GCfunc *kfn = ir_kfunc(fn_ir);
                if (iscfunc(kfn) && kfn->c.f == target_cf)
                  return 1;
              }
            }
          }
        }
      }
    }
  }
  return 0;
}
#endif

static void test_selective_ccall_flush_and_direct_bailout(void)
{
#if LJ_HASJIT
  /* 1. Selective per-function flush preserves unrelated compiled root & side traces. */
  {
    lua_State *L = luaL_newstate();
    jit_State *J;
    GCproto *pt_pure, *pt_good, *pt_bad, *pt_side;
    TraceNo tn_pure, tn_good, tn_bad, tn_side;
    SJRuntimeSnapshot snap0, snap1;
    int rc;

    assert(L != NULL);
    luaL_openlibs(L);
    J = L2J(L);
    g_sel_reenter_arm = 0;
    g_sel_reenter_hits = 0;

    lua_register(L, "cf_sel_good_leaf", cf_sel_good_leaf);
    lua_register(L, "cf_sel_reenter_root", cf_sel_reenter_root);
    lua_register(L, "cf_sel_reenter_side", cf_sel_reenter_side);

    rc = luaL_dostring(L,
      "function on_entity_wake_cb(x) return x + 10 end\n"
      "function loop_pure(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do s = s + i * 2 end\n"
      "  return s\n"
      "end\n"
      "function loop_good_ccall(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do s = s + cf_sel_good_leaf(i) end\n"
      "  return s\n"
      "end\n"
      "function loop_bad_ccall(n)\n"
      "  local s = 0\n"
      "  for i = 1, n do s = s + cf_sel_reenter_root(i) end\n"
      "  return s\n"
      "end\n"
      "function loop_side_ccall(n, take_side)\n"
      "  local s = 0\n"
      "  for i = 1, n do\n"
      "    if take_side then s = s + cf_sel_reenter_side(i) else s = s + i end\n"
      "  end\n"
      "  return s\n"
      "end\n"
      "assert(loop_pure(150) == 22650)\n"
      "assert(loop_good_ccall(150) == 11625)\n"
      "assert(loop_bad_ccall(150) == 11475)\n"
      "assert(loop_side_ccall(150, false) == 11325)\n"
      "assert(loop_side_ccall(150, true) == 11775)\n");
    assert(rc == 0);

    if (J->flags & JIT_F_ON) {
      pt_pure = get_global_proto(L, "loop_pure");
      pt_good = get_global_proto(L, "loop_good_ccall");
      pt_bad  = get_global_proto(L, "loop_bad_ccall");
      pt_side = get_global_proto(L, "loop_side_ccall");

      tn_pure = pt_pure->trace;
      tn_good = pt_good->trace;
      tn_bad  = pt_bad->trace;
      tn_side = pt_side->trace;
      assert(tn_pure != 0 && traceref(J, tn_pure) != NULL);
      assert(tn_good != 0 && traceref(J, tn_good) != NULL);
      assert(tn_bad  != 0 && traceref(J, tn_bad)  != NULL);
      assert(tn_side != 0 && traceref(J, tn_side) != NULL);
      assert(any_trace_has_sj_ccall_to(J, cf_sel_reenter_root) == 1);
      assert(any_trace_has_sj_ccall_to(J, cf_sel_reenter_side) == 1);

      assert(starvejit_get_runtime_snapshot(L, &snap0) == 1);

      /* Arm re-entry ONLY on cf_sel_reenter_root: must flush tn_bad ONLY! */
      g_sel_reenter_arm = 1;
      rc = luaL_dostring(L, "assert(loop_bad_ccall(20) == 410)");
      assert(rc == 0);
      assert(g_sel_reenter_hits == 20);

      assert(pt_bad->trace == 0 && traceref(J, tn_bad) == NULL);
      assert(any_trace_has_sj_ccall_to(J, cf_sel_reenter_root) == 0);
      /* Unrelated traces MUST survive untouched with zero full-cache flushall! */
      assert(pt_pure->trace == tn_pure && traceref(J, tn_pure) != NULL);
      assert(pt_good->trace == tn_good && traceref(J, tn_good) != NULL);
      assert(pt_side->trace == tn_side && traceref(J, tn_side) != NULL);
      assert(starvejit_get_runtime_snapshot(L, &snap1) == 1);
      assert(snap1.traces_flushed == snap0.traces_flushed);

      /* Now arm re-entry on cf_sel_reenter_side (called from a side trace of tn_side):
      ** must flush tn_side's root tree while STILL preserving tn_pure and tn_good! */
      g_sel_reenter_arm = 2;
      rc = luaL_dostring(L, "assert(loop_side_ccall(20, true) == 410)");
      assert(rc == 0);
      assert(pt_side->trace == 0 && traceref(J, tn_side) == NULL);
      assert(any_trace_has_sj_ccall_to(J, cf_sel_reenter_side) == 0);
      assert(pt_pure->trace == tn_pure && traceref(J, tn_pure) != NULL);
      assert(pt_good->trace == tn_good && traceref(J, tn_good) != NULL);

      /* Surviving traces must still execute accurately! */
      rc = luaL_dostring(L,
        "assert(loop_pure(100) == 10100)\n"
        "assert(loop_good_ccall(100) == 5250)\n");
      assert(rc == 0);
    }
    g_sel_reenter_arm = 0;
    lua_close(L);
  }

  /* 2. Direct-Bridge guard rejection / side-trace entry must NEVER fall through
  **    to unguarded sj_jit_ccall recording! */
  {
    lua_State *L = luaL_newstate();
    jit_State *J;
    SJDirectCFuncDesc d;
    MockEnt ent = { 7, NULL };
    MockProxy *prx;
    int rc;

    assert(L != NULL);
    luaL_openlibs(L);
    J = L2J(L);

    luaL_newmetatable(L, kMtName);
    lua_pop(L, 1);
    luaL_newmetatable(L, kOtherMtName);
    lua_pop(L, 1);

    lua_register(L, "direct_guard_bool", lua_direct_guard_bool);
    memset(&d, 0, sizeof(d));
    d.lua_cfunc = lua_direct_guard_bool;
    d.native_fn = (void *)nat_direct_guard_bool;
    d.nlua_args = 1;
    d.nnative_args = 1;
    d.arg_kinds[0] = SJ_DARG_SELF_THIS;
    d.ret_kind = SJ_DRET_BOOL;
    d.flags = SJ_DCALL_NOFPRCLOBBER | SJ_DCALL_PURE_READ;
    d.ud_mt_name = kMtName;
    d.min_ud_len = (uint32_t)sizeof(MockProxy);
    d.tag_ofs = (uint16_t)offsetof(MockProxy, tag);
    d.this_ofs = (uint16_t)offsetof(MockProxy, self);
    d.expected_tag = &g_tag_sentinel;
    assert(starvejit_register_direct_cfunc(L, &d) == 0);

    prx = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    prx->tag = &g_tag_sentinel;
    prx->self = &ent;
    luaL_getmetatable(L, kMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "good_ud");

    prx = (MockProxy *)lua_newuserdata(L, sizeof(MockProxy));
    prx->tag = &g_tag_sentinel;
    prx->self = &ent;
    luaL_getmetatable(L, kOtherMtName);
    lua_setmetatable(L, -2);
    lua_setglobal(L, "wrong_mt_ud");

    /* Compile parent trace on good_ud, then force side-trace deopt on wrong_mt_ud
    ** AND run a dedicated root loop passing non-userdata / wrong-MT args. */
    rc = luaL_dostring(L,
      "function test_db_loop(u)\n"
      "  local c = 0\n"
      "  for i = 1, 140 do if direct_guard_bool(u) then c = c + 1 end end\n"
      "  return c\n"
      "end\n"
      "assert(test_db_loop(good_ud) == 140)\n"
      "for k = 1, 20 do assert(test_db_loop(wrong_mt_ud) == 140) end\n"
      "local c2 = 0\n"
      "for i = 1, 150 do if direct_guard_bool(123) then c2 = c2 + 1 end end\n"
      "assert(c2 == 0)\n");
    assert(rc == 0);
    if (J->flags & JIT_F_ON) {
      assert(any_trace_has_sj_ccall_to(J, lua_direct_guard_bool) == 0);
    }
    lua_close(L);
  }

  /* 3. Spawn hot-path empty pairs({}) root-abort avoidance & BC_FNEW bridge pre-arm. */
  {
    lua_State *L = luaL_newstate();
    jit_State *J;
    SJRuntimeSnapshot s0, s1;
    GCproto *pt_ctor;
    int rc;

    assert(L != NULL);
    luaL_openlibs(L);
    J = L2J(L);

    rc = luaL_dostring(L,
      "local empty_postinit = {}\n"
      "function spawn_like(x, post)\n"
      "  local inst = { x = x }\n"
      "  for k, fn in pairs(post) do fn(inst, k) end\n"
      "  return inst.x\n"
      "end\n"
      "function replica_ctor_like(n)\n"
      "  local mut = n\n"
      "  local function bump(d) mut = mut + d; return mut end\n"
      "  return bump(1) + mut\n"
      "end\n");
    assert(rc == 0);
    assert(starvejit_get_runtime_snapshot(L, &s0) == 1);

    /* 300 C->Lua calls + 300 Lua-loop calls with empty_postinit must produce ZERO
    ** LLEAVE root trace aborts (both MJIT=1 and MJIT=0)! */
    lua_newtable(L);
    lua_setglobal(L, "empty_post_arg");
    for (int i = 1; i <= 300; i++) {
      lua_getglobal(L, "spawn_like");
      lua_pushinteger(L, i);
      lua_getglobal(L, "empty_post_arg");
      lua_call(L, 2, 1);
      assert(lua_tointeger(L, -1) == i);
      lua_pop(L, 1);
    }
    rc = luaL_dostring(L,
      "local acc = 0\n"
      "for i = 1, 300 do acc = acc + spawn_like(i, empty_post_arg) end\n"
      "assert(acc == 45150)\n");
    assert(rc == 0);
    assert(starvejit_get_runtime_snapshot(L, &s1) == 1);
    assert(s1.traces_aborted == s0.traces_aborted);

    /* Subsequent non-empty postinit table must still compile and execute accurately! */
    rc = luaL_dostring(L,
      "local non_empty = { a = function(inst) inst.x = inst.x + 1 end }\n"
      "for i = 1, 100 do assert(spawn_like(10, non_empty) == 11) end\n");
    assert(rc == 0);

    rc = luaL_dostring(L,
      "local tot = 0\n"
      "for i = 1, 250 do tot = tot + replica_ctor_like(i) end\n"
      "assert(tot == 63250)\n");
    assert(rc == 0);
    if ((J->flags & JIT_F_ON) && J2G(J)->sj_mjit_enabled) {
      pt_ctor = get_global_proto(L, "replica_ctor_like");
      assert((pt_ctor->sj_mjit_flags & SJ_MJIT_F_BRIDGE_ME) != 0);
    }
    lua_close(L);
  }
  printf("  [PASS] Selective ccall flush, Direct-Bridge bailout guard, & spawn pairs/FNEW\n");
#endif
}

int main(void)
{
  test_opt_udata_this();
  test_norehash_table_helpers();
  test_dret_udata_null_deopt();
  test_sentry_sj_and_rs_trace_null_slots();
  test_sentry_flush_storm_mitigation();
  test_selective_ccall_flush_and_direct_bailout();
  printf("test_r28_bridge_c: PASS\n");
  return 0;
}
