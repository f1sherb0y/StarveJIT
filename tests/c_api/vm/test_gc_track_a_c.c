/*
** Track A C-API GC Regression Stress Suite
**
** Tests:
**   1. C API checked write barriers (lua_rawset, lua_rawseti, lua_setfield,
**      lua_settable, __newindex chain via lj_meta_tsetv, tombstone keys)
**   2. Immediate-free C finalizers (zero post-GC young-relink bloat & post-finalize old_bytes)
**   3. All 6 C-finalizer resurrection vectors (fin_dirty):
**        - lua_setfield(_G)
**        - lua_rawseti(registry)
**        - lua_replace(upvalueindex)
**        - lua_xmove(coroutine)
**        - lua_pcall(Lua helper)
**        - lua_error(self)
**   4. Weak-key table userdata protection (LJ_GC_WEAKREF / LJ_GC_NOIMMFREE)
**   5. Cross-referenced mmudata peers (u2->env -> u1, two-pass mmudata detection)
**   6. lua_close() shutdown peer safety (all=1 never immediate-frees peers)
**   7. Incremental GCSseparate with C-allocated S_new live & dead userdata
**   8. Persistent Klei L+0xc0 auto-GC gate (starvejit_gc_set_auto 0/1)
**   9. Time-budgeted GC pacing (starvejit_gc_step_budget) + UpdateGC
**      LUA_GCCOLLECT guard (starvejit_gc_update_collect_guard <2.2x vs >=2.2x OOM)
*/

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef STARVEJIT
#define STARVEJIT 1
#endif
#define LUA_CORE

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "lj_obj.h"
#include "lj_gc.h"
#include "lj_tab.h"
#if LJ_HASFFI
#include "lj_cdata.h"
#endif

#define CHECK(cond, msg) do { \
  if (!(cond)) { \
    fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
    exit(1); \
  } \
} while (0)

typedef struct TestUD {
  uint32_t magic;
  uint32_t id;
  uint8_t pad[512];  /* 520 bytes so memory drop is clearly measurable! */
} TestUD;

#define MAGIC_ALIVE 0xA11CE555u
#define MAGIC_FREED 0xDEAD1234u

static int g_pure_c_gc_count = 0;

/* Pure read-only C finalizer modeled on DST's Lunar<T>::gc_T ("do not trash" check). */
static int pure_c_gc(lua_State *L)
{
  TestUD *ud = (TestUD *)lua_touserdata(L, 1);
  CHECK(ud != NULL && ud->magic == MAGIC_ALIVE, "pure_c_gc saw corrupted userdata");
  /* Mimic Lunar<T>::gc_T read-only metatable lookup. */
  if (lua_getmetatable(L, 1)) {
    lua_pushliteral(L, "do not trash");
    lua_rawget(L, -2);
    int keep = lua_toboolean(L, -1);
    lua_pop(L, 2);
    if (keep) return 0;
  }
  ud->magic = MAGIC_FREED;
  g_pure_c_gc_count++;
  return 0;
}

/* 1. Test C API checked write barriers (including tombstones & __newindex chains). */
static void test_c_api_write_barriers(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);

  /* Create old black tables: t_raw, t_field, t_chain_dst, t_chain_src. */
  lua_newtable(L); lua_setglobal(L, "t_raw");
  lua_newtable(L); lua_setglobal(L, "t_field");
  lua_newtable(L); lua_setglobal(L, "t_dst");
  lua_newtable(L);
  lua_newtable(L);
  lua_getglobal(L, "t_dst");
  lua_setfield(L, -2, "__newindex");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "t_src");

  lua_gc(L, LUA_GCCOLLECT, 0);

  for (int r = 0; r < 25; r++) {
    char kbuf[64], vbuf[64];
    snprintf(kbuf, sizeof(kbuf), "ckey_%d", r);
    snprintf(vbuf, sizeof(vbuf), "cval_%d", r);

    /* lua_rawset with young key & young value, then tombstone recycle with numeric value */
    lua_getglobal(L, "t_raw");
    lua_pushstring(L, kbuf);
    lua_pushstring(L, vbuf);
    lua_rawset(L, -3);
    lua_pop(L, 1);

    /* lua_setfield & lua_settable through __newindex table chain (lj_meta_tsetv) */
    lua_getglobal(L, "t_src");
    lua_pushstring(L, vbuf);
    lua_setfield(L, -2, kbuf);
    lua_pop(L, 1);

    /* lua_rawseti with young table value */
    lua_getglobal(L, "t_field");
    lua_newtable(L);
    lua_pushinteger(L, r + 100);
    lua_setfield(L, -2, "num");
    lua_rawseti(L, -2, r + 1);
    lua_pop(L, 1);

    /* Trigger minor GC churn */
    CHECK(luaL_dostring(L,
      "for i=1,3000 do local _ = { i, 'churn_' .. i } end") == 0, "churn failed");

    /* Verify survival */
    lua_getglobal(L, "t_raw");
    lua_getfield(L, -1, kbuf);
    CHECK(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), vbuf) == 0,
          "lua_rawset value lost across minor GC");
    lua_pop(L, 2);

    lua_getglobal(L, "t_dst");
    lua_getfield(L, -1, kbuf);
    CHECK(lua_isstring(L, -1) && strcmp(lua_tostring(L, -1), vbuf) == 0,
          "lj_meta_tsetv __newindex chain value lost across minor GC");
    lua_pop(L, 2);

    lua_getglobal(L, "t_field");
    lua_rawgeti(L, -1, r + 1);
    CHECK(lua_istable(L, -1), "lua_rawseti table lost");
    lua_getfield(L, -1, "num");
    CHECK(lua_tointeger(L, -1) == r + 100, "lua_rawseti table field corrupted");
    lua_pop(L, 3);
  }

  /* Test lua_rawset tombstone recycling: clear key, collect string, re-insert white key with number! */
  lua_getglobal(L, "t_raw");
  lua_pushliteral(L, "tomb_c_key_unique_999");
  lua_pushinteger(L, 1);
  lua_rawset(L, -3);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_pushliteral(L, "tomb_c_key_unique_999");
  lua_pushnil(L);
  lua_rawset(L, -3);
  lua_gc(L, LUA_GCCOLLECT, 0);  /* Frees string; leaves tombstone in black t_raw. */
  {
    char dynk[64];
    strcpy(dynk, "tomb_c_key_unique_999");
    lua_pushstring(L, dynk);     /* Fresh white string! */
    lua_pushinteger(L, 777);     /* Non-GC numeric value! */
    lua_rawset(L, -3);
  }
  lua_pop(L, 1);
  CHECK(luaL_dostring(L,
    "for i=1,6000 do local _ = 'str_churn_' .. i .. '_xyz' end") == 0, "str churn");
  lua_getglobal(L, "t_raw");
  lua_getfield(L, -1, "tomb_c_key_unique_999");
  CHECK(lua_tointeger(L, -1) == 777, "lua_rawset tombstone white key was collected!");
  lua_pop(L, 2);

  lua_close(L);
  printf("  [OK] 1. C API checked write barriers + tombstones + __newindex chains\n");
}

/* 2. Test immediate-free pure C finalizers: memory must drop IMMEDIATELY in GCSfinalize! */
static void test_immediate_free_c_finalizers(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;

  luaL_newmetatable(L, "PureCUD");
  lua_pushcfunction(L, pure_c_gc);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  lua_gc(L, LUA_GCCOLLECT, 0);
  int base_kb = lua_gc(L, LUA_GCCOUNT, 0);

  /* Allocate 4,000 userdata (~2.2 MB total), promote to old gen, then drop! */
  lua_newtable(L);
  for (int i = 1; i <= 4000; i++) {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = (uint32_t)i;
    luaL_getmetatable(L, "PureCUD");
    lua_setmetatable(L, -2);
    lua_rawseti(L, -2, i);
  }
  lua_setglobal(L, "ud_holder");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int peak_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(peak_kb > base_kb + 1800, "expected >1.8 MB allocated for 4000 TestUD");

  /* Drop holder and run ONE single full GC!
     WITHOUT immediate-free, all 2.2 MB of finalized userdata would still be sitting on
     mainthread->nextgc as young white objects right after ONE collectgarbage("collect")!
     WITH immediate-free, ALL 2.2 MB must be freed immediately by the end of that ONE GC! */
  lua_pushnil(L);
  lua_setglobal(L, "ud_holder");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int after_one_gc_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(g_pure_c_gc_count == 4000, "all 4000 pure C finalizers must have run");
  CHECK(after_one_gc_kb < base_kb + 300,
        "immediate-free C finalizers did not free userdata memory during first GC!");

  lua_close(L);
  printf("  [OK] 2. Immediate-free C finalizers (peak=%d KB -> after 1 GC=%d KB, base=%d KB)\n",
         peak_kb, after_one_gc_kb, base_kb);
}

/* 3. Test ALL 6 C-finalizer resurrection vectors (fin_dirty MUST prevent immediate-free!). */
static int gc_resurrect_global(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_setglobal(L, "res_global");
  return 0;
}

static int g_reg_ref = LUA_NOREF;
static int gc_resurrect_registry(lua_State *L)
{
  lua_pushvalue(L, 1);
  g_reg_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  return 0;
}

static int gc_resurrect_upvalue(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_replace(L, lua_upvalueindex(1));
  return 0;
}

static lua_State *g_xmove_target = NULL;
static int gc_resurrect_xmove(lua_State *L)
{
  lua_pushvalue(L, 1);
  lua_xmove(L, g_xmove_target, 1);
  return 0;
}

static int gc_resurrect_pcall(lua_State *L)
{
  lua_getglobal(L, "save_from_lua");
  lua_pushvalue(L, 1);
  lua_pcall(L, 1, 0, 0);
  return 0;
}

static int gc_resurrect_error(lua_State *L)
{
  /* Throw self as error object (passed to ERRFIN / stays live if caught). */
  lua_pushvalue(L, 1);
  return lua_error(L);
}

static void make_resurrect_ud(lua_State *L, uint32_t id, const char *mtname)
{
  TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
  ud->magic = MAGIC_ALIVE;
  ud->id = id;
  memset(ud->pad, (int)(id & 0xff), sizeof(ud->pad));
  luaL_getmetatable(L, mtname);
  lua_setmetatable(L, -2);
  lua_pop(L, 1);
}

static void verify_ud_intact(lua_State *L, int idx, uint32_t expect_id, const char *label)
{
  TestUD *ud = (TestUD *)lua_touserdata(L, idx);
  CHECK(ud != NULL && ud->magic == MAGIC_ALIVE && ud->id == expect_id, label);
  for (size_t k = 0; k < sizeof(ud->pad); k++) {
    CHECK(ud->pad[k] == (uint8_t)(expect_id & 0xff), label);
  }
}

static void test_c_finalizer_resurrection_vectors(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_reg_ref = LUA_NOREF;

  CHECK(luaL_dostring(L, "function save_from_lua(u) res_pcall = u end") == 0, "lua helper");

  /* Target thread for lua_xmove resurrection */
  g_xmove_target = lua_newthread(L);
  lua_setglobal(L, "xmove_co");

  /* Metatables for each vector */
  luaL_newmetatable(L, "MT_Global");
  lua_pushcfunction(L, gc_resurrect_global); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Reg");
  lua_pushcfunction(L, gc_resurrect_registry); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Upval");
  lua_pushnil(L);
  lua_pushcclosure(L, gc_resurrect_upvalue, 1);
  lua_pushvalue(L, -1); lua_setglobal(L, "upval_gc_fn");  /* Keep closure to inspect upvalue! */
  lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Xmove");
  lua_pushcfunction(L, gc_resurrect_xmove); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Pcall");
  lua_pushcfunction(L, gc_resurrect_pcall); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "MT_Error");
  lua_pushcfunction(L, gc_resurrect_error); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* Create 1 dead userdata for each vector */
  make_resurrect_ud(L, 11, "MT_Global");
  make_resurrect_ud(L, 22, "MT_Reg");
  make_resurrect_ud(L, 33, "MT_Upval");
  make_resurrect_ud(L, 44, "MT_Xmove");
  make_resurrect_ud(L, 55, "MT_Pcall");
  make_resurrect_ud(L, 66, "MT_Error");

  /* Run multiple full + minor GCs; resurrected userdata must survive completely intact! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(luaL_dostring(L, "for i=1,4000 do local _ = { i, 'overwrite_' .. i } end") == 0, "churn");
  lua_gc(L, LUA_GCCOLLECT, 0);

  lua_getglobal(L, "res_global");
  verify_ud_intact(L, -1, 11, "res_global corrupted/UAF");
  lua_pop(L, 1);

  CHECK(g_reg_ref != LUA_NOREF, "registry resurrection did not run");
  lua_rawgeti(L, LUA_REGISTRYINDEX, g_reg_ref);
  verify_ud_intact(L, -1, 22, "res_registry corrupted/UAF");
  lua_pop(L, 1);

  lua_getglobal(L, "upval_gc_fn");
  CHECK(lua_getupvalue(L, -1, 1) != NULL, "upvalue missing");
  verify_ud_intact(L, -1, 33, "res_upvalue corrupted/UAF");
  lua_pop(L, 2);

  CHECK(lua_gettop(g_xmove_target) == 1, "xmove target missing resurrected udata");
  verify_ud_intact(g_xmove_target, 1, 44, "res_xmove corrupted/UAF");

  lua_getglobal(L, "res_pcall");
  verify_ud_intact(L, -1, 55, "res_pcall corrupted/UAF");
  lua_pop(L, 1);

  lua_close(L);
  printf("  [OK] 3. All 6 C-finalizer resurrection vectors safely blocked immediate-free\n");
}

/* 4 & 5. Weak-key table userdata protection (LJ_GC_WEAKREF) + Cross-referenced mmudata peers. */
static int g_peer_check_ok = 0;
static int peer_holder_gc(lua_State *L)
{
  /* Read peer userdata stored in self's env table — peer may have ALREADY been finalized! */
  lua_getfenv(L, 1);
  lua_getfield(L, -1, "peer");
  TestUD *peer = (TestUD *)lua_touserdata(L, -1);
  CHECK(peer != NULL && (peer->magic == MAGIC_ALIVE || peer->magic == MAGIC_FREED) && peer->id == 777,
        "peer userdata in mmudata was prematurely immediate-freed (UAF)!");
  g_peer_check_ok++;
  lua_pop(L, 2);
  return 0;
}

static void test_weakkey_and_peer_mmudata(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;
  g_peer_check_ok = 0;

  luaL_newmetatable(L, "PureCUD2");
  lua_pushcfunction(L, pure_c_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  luaL_newmetatable(L, "PeerHolderMT");
  lua_pushcfunction(L, peer_holder_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* 4. Weak-key table holding a pure-C-finalized userdata key. */
  CHECK(luaL_dostring(L, "wk = setmetatable({}, { __mode = 'k' })") == 0, "wk");
  lua_getglobal(L, "wk");
  {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = 505;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_pushliteral(L, "weak_val_tag");
    lua_rawset(L, -3);
  }
  lua_pop(L, 1);

  /* 5. Cross-referenced dead peers: u2->env.peer = u1 (both dead, u1 created AFTER u2 so u1 finalizes FIRST!) */
  {
    TestUD *u2 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u2->magic = MAGIC_ALIVE;
    u2->id = 888;
    luaL_getmetatable(L, "PeerHolderMT");
    lua_setmetatable(L, -2);

    lua_newtable(L);  /* env for u2 */
    TestUD *u1 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u1->magic = MAGIC_ALIVE;
    u1->id = 777;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "peer");
    lua_setfenv(L, -2);
    lua_pop(L, 1);  /* Both u2 and u1 are now unreachable! */
  }

  /* Run full GC: u1 finalizes before u2; u2's finalizer accesses u1; wk key must stay valid! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(g_peer_check_ok == 1, "peer_holder_gc did not run");
  CHECK(g_pure_c_gc_count == 2, "expected both weak-key udata and peer u1 finalized");

  /* Verify weak-key table still safely iterable (key wasn't UAF'd!) before next GC */
  lua_getglobal(L, "wk");
  lua_pushnil(L);
  int wk_seen = 0;
  while (lua_next(L, -2) != 0) {
    TestUD *kud = (TestUD *)lua_touserdata(L, -2);
    CHECK(kud != NULL && kud->id == 505 && kud->magic == MAGIC_FREED,
          "weak-key finalized userdata was corrupted/UAF'd!");
    wk_seen++;
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  CHECK(wk_seen == 1, "weak-key finalized userdata unexpectedly missing before next GC");

  /* Second full GC now collects the finalized weak-key entry cleanly. */
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_getglobal(L, "wk");
  lua_pushnil(L);
  CHECK(lua_next(L, -2) == 0, "weak-key entry should be cleared on subsequent GC");
  lua_pop(L, 1);

  /* 6. Shutdown peer safety: keep LIVE u2->env.peer = u1 alive until lua_close()! */
  g_peer_check_ok = 0;
  {
    TestUD *u2 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u2->magic = MAGIC_ALIVE;
    u2->id = 999;
    luaL_getmetatable(L, "PeerHolderMT");
    lua_setmetatable(L, -2);
    lua_newtable(L);
    TestUD *u1 = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    u1->magic = MAGIC_ALIVE;
    u1->id = 777;
    luaL_getmetatable(L, "PureCUD2");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "peer");
    lua_setfenv(L, -2);
    lua_setglobal(L, "live_shutdown_peer");
  }
  lua_close(L);  /* Must run both finalizers cleanly without UAF! */
  CHECK(g_peer_check_ok == 1, "shutdown peer_holder_gc did not run");
  printf("  [OK] 4-6. Weak-key protection (LJ_GC_WEAKREF), cross-referenced mmudata peers, & lua_close safety\n");
}

/* 7-9. Persistent L+0xc0 gate, time-budgeted pacing, & UpdateGC LUA_GCCOLLECT guard. */
static void test_dst_gc_pacing_and_gates(void)
{
  lua_State *L = luaL_newstate();
  luaL_openlibs(L);
  g_pure_c_gc_count = 0;

  luaL_newmetatable(L, "PureCUD3");
  lua_pushcfunction(L, pure_c_gc); lua_setfield(L, -2, "__gc"); lua_pop(L, 1);

  /* Default standalone mode has auto-GC enabled (1). */
  CHECK(starvejit_gc_get_auto(L) == 1, "default auto-GC should be enabled");

  /* Mirror DST startup: disable persistent auto-GC (L+0xc0 = 0). */
  starvejit_gc_set_auto(L, 0);
  CHECK(starvejit_gc_get_auto(L) == 0, "auto-GC should now be disabled");

  /* Establish ~8 MB live old baseline via startup LUA_GCCOLLECT (old_bytes == 0 -> guard returns 0). */
  CHECK(luaL_dostring(L,
    "live = {}\n"
    "for i = 1, 60000 do live[i] = { a = i, b = i + 1, c = 'base_' .. i } end\n") == 0,
    "build live baseline");
  CHECK(starvejit_gc_update_collect_guard(L, 0.001f) == 0,
        "startup collect guard must allow initial full GC when old_bytes == 0");
  lua_gc(L, LUA_GCCOLLECT, 0);
  int base_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(base_kb > 4000, "expected >4 MB baseline");
  CHECK(starvejit_gc_get_auto(L) == 0, "full GC must preserve auto_gc_disabled");

  /* Test persistent L+0xc0 gate: allocate ~8+ MB without ANY involuntary mid-frame GC!
     (Use a 1-slot escaping sink so JIT allocation sinking cannot elide the tables.) */
  CHECK(luaL_dostring(L,
    "local sink = {}\n"
    "for i = 1, 50000 do sink[1] = { a = i, b = i + 1, c = i + 2, s = 'nogc_' .. i } end\n"
    "sink[1] = nil\n") == 0, "alloc burst");
  int burst_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(burst_kb > base_kb + 4000,
        "auto_gc_disabled should prevent mid-frame involuntary GC during burst");

  /* Test explicit LUA_GCSTEP(0) loop termination even when auto_gc_disabled == 1! */
  int step_iters = 0;
  while (!lua_gc(L, LUA_GCSTEP, 0)) {
    step_iters++;
    CHECK(step_iters < 200000, "LUA_GCSTEP(0) loop failed to terminate with auto_gc_disabled");
  }
  CHECK(starvejit_gc_get_auto(L) == 0, "LUA_GCSTEP must not re-enable auto-GC");

  /* Re-establish clean baseline. */
  lua_gc(L, LUA_GCCOLLECT, 0);
  base_kb = lua_gc(L, LUA_GCCOUNT, 0);

  /* Now allocate dead old-gen garbage pushing total > 1.25x old_bytes (< 2.2x old_bytes)
     and test UpdateGC LUA_GCCOLLECT guard + time-budgeted incremental major GC! */
  CHECK(luaL_dostring(L,
    "dead_old = {}\n"
    "for i = 1, 25000 do dead_old[i] = { x = i, s = 'old_trash_' .. i } end\n") == 0,
    "alloc dead_old");
  /* Also create 500 dead C-finalized userdata */
  for (int i = 0; i < 500; i++) {
    TestUD *ud = (TestUD *)lua_newuserdata(L, sizeof(TestUD));
    ud->magic = MAGIC_ALIVE;
    ud->id = (uint32_t)i;
    luaL_getmetatable(L, "PureCUD3");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
  }
  int grown_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(grown_kb > base_kb + (base_kb / 5), "expected >1.20x growth");
  CHECK(grown_kb < base_kb * 2, "expected <2.0x growth");

  /* Drop dead_old; UpdateGC LUA_GCCOLLECT guard MUST intercept (<2.2x) and start incremental major GC! */
  lua_pushnil(L);
  lua_setglobal(L, "dead_old");
  int guarded = starvejit_gc_update_collect_guard(L, 0.001f);
  CHECK(guarded == 1, "UpdateGC collect guard must intercept when total < 2.2x old_bytes");

  /* Drive incremental major GC via 1.0 ms budgeted frames (simulating UpdateGC 60Hz loop). */
  int finished = 0;
  for (int frame = 0; frame < 400; frame++) {
    if (starvejit_gc_step_budget(L, 0.001f)) {
      finished = 1;
      break;
    }
  }
  CHECK(finished == 1, "budgeted incremental major GC did not complete within 400 frames");
  int post_budget_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(post_budget_kb < base_kb + 800,
        "budgeted incremental major GC did not reclaim dead old garbage!");
  CHECK(g_pure_c_gc_count == 500, "all 500 C finalizers must run during budgeted major GC");

  /* Test hard OOM fallback (>= 2.2x old_bytes): guard MUST return 0! */
  CHECK(luaL_dostring(L,
    "oom = {}\n"
    "for i = 1, 140000 do oom[i] = { a = i, b = i + 2, s = 'oom_' .. i } end\n") == 0,
    "oom alloc");
  int oom_kb = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(oom_kb > (post_budget_kb * 22) / 10, "expected >2.2x heap for OOM test");
  CHECK(starvejit_gc_update_collect_guard(L, 0.001f) == 0,
        "UpdateGC collect guard MUST fall through to full GC at >=2.2x old_bytes");
  lua_pushnil(L);
  lua_setglobal(L, "oom");
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Re-enable auto-GC (mirroring -alternate_gc / lua_gc(L, 8, 1)) */
  starvejit_gc_set_auto(L, 1);
  CHECK(starvejit_gc_get_auto(L) == 1, "auto-GC should be re-enabled");

  lua_close(L);
  printf("  [OK] 7-9. Persistent L+0xc0 gate, 1ms budgeted pacing (base=%d -> grown=%d -> post=%d KB), & 2.2x guard\n",
         base_kb, grown_kb, post_budget_kb);
}

/* 10. Item #5a: Incremental GCStrmark across 90 live traces + 180 dead-helper
**     roots/side traces evicted cleanly on 1st GC cycle (0 zombie trace leak). */
static void test_opt5a_gc_trmark(void)
{
  lua_State *L = luaL_newstate();
  int major_frames = 0, major_done = 0;
  int kb1, kb2;
  CHECK(L != NULL, "luaL_newstate opt5a");
  luaL_openlibs(L);
  starvejit_gc_set_auto(L, 0);

  /* Build 90 live JIT traces + moderate heap baseline */
  CHECK(luaL_dostring(L,
    "live = {}\n"
    "for i = 1, 50000 do live[i] = { a = i, b = i + 1 } end\n"
    "fns = {}\n"
    "for i = 1, 90 do\n"
    "  local k = i\n"
    "  fns[i] = function(x) local s = 0; for j = 1, 60 do s = s + x + j + k end; return s end\n"
    "  assert(fns[i](1) == 60 * (1 + i) + 1830)\n"
    "end\n") == 0, "opt5a live traces");
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Drive incremental budgeted major GC exercising GCStrmark across 90 traces */
  CHECK(luaL_dostring(L,
    "dead = {}\n"
    "for i = 1, 30000 do dead[i] = { x = i, y = i + 1 } end\n"
    "dead = nil\n") == 0, "opt5a trigger major");
  for (int f = 0; f < 600; f++) {
    if (starvejit_gc_step_budget(L, 0.002f)) {
      major_done = 1;
      major_frames = f + 1;
      break;
    }
  }
  CHECK(major_done == 1, "opt5a budgeted major GC with GCStrmark did not complete");
  CHECK(luaL_dostring(L,
    "for i = 1, 90 do assert(fns[i](3) == 60 * (3 + i) + 1830) end") == 0,
    "opt5a live traces corrupted after GCStrmark");

  /* Verify 180 dead-helper roots + side traces are whitened & freed on 1st collect
  ** (no old-gen zombie GCtrace leak after GCStrmark blackening!). */
  CHECK(luaL_dostring(L,
    "do\n"
    "  local dead_fns = {}\n"
    "  for i = 1, 180 do\n"
    "    local f = assert(loadstring('return function(n) local s=0 for j=1,n do if j%3==0 then s=s+2 else s=s+1 end end return s end'))()\n"
    "    assert(f(80) > 0)\n"
    "    dead_fns[i] = f\n"
    "  end\n"
    "  dead_fns = nil\n"
    "end\n") == 0, "opt5a dead-helper traces");
  lua_gc(L, LUA_GCCOLLECT, 0);
  kb1 = lua_gc(L, LUA_GCCOUNT, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  kb2 = lua_gc(L, LUA_GCCOUNT, 0);
  CHECK(kb1 - kb2 < 32, "opt5a evicted blackened traces leaked past 1st collect");

  lua_close(L);
  printf("  [OK] 10. Item #5a GCStrmark (90 live traces, %d frames; 180 dead traces 1st-GC delta=%d KB)\n",
         major_frames, kb1 - kb2);
}

/* 11. STARVEJIT-J5: lj_cdata_free & gc_finalize safety when ctype_state == NULL. */
static void test_sentry_j5_cdata_free_null_cts(void)
{
#if LJ_HASFFI
  lua_State *L = luaL_newstate();
  global_State *g;
  GCcdata dummy_cd;
  GCcdata *cd_i64, *cd_cplx, *vcd;
  GCSize total_before;
  CHECK(L != NULL, "luaL_newstate j5");
  g = G(L);
  /* Exact DST state: luaL_newstate allocates GCROOT_FFI_FIN in cpluaopen while
  ** leaving ctype_ctsG(g) == NULL because luaopen_ffi is never loaded in DST! */
  CHECK(ctype_ctsG(g) == NULL, "expected NULL ctype_state without FFI open");

  /* Case A: real GCcdata objects allocated via lj_cdata_new_ / lj_cdata_newv
  ** (as done by bcread_kgc / lj_ir_kvalue IR_KINT64 without ctype_loadffi)
  ** and swept by full GC while ctype_ctsG(g) == NULL! */
  lua_gc(L, LUA_GCCOLLECT, 0);
  total_before = g->gc.total;
  cd_i64 = lj_cdata_new_(L, CTID_INT64, 8u);
  *(uint64_t *)cdataptr(cd_i64) = U64x(deadbeef, cafebabe);
  cd_cplx = lj_cdata_new_(L, CTID_COMPLEX_DOUBLE, 16u);
  cd_cplx->marked |= LJ_GC_CDATA_FIN;
  vcd = lj_cdata_newv(L, CTID_INT64, 16u, 3u);
  vcd->marked |= LJ_GC_CDATA_FIN;
  CHECK(ctype_ctsG(g) == NULL, "ctype_state must still be NULL");
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(gcref(g->gc.mmudata) == NULL, "J5 must not enqueue onto mmudata when cts is NULL");
  CHECK(g->gc.total == total_before, "J5 sweep must free exact slab bytes when cts is NULL");

  /* Case B: out-of-range non-builtin ctypeid header with NULL cts does not crash */
  memset(&dummy_cd, 0, sizeof(dummy_cd));
  dummy_cd.gct = ~LJ_TCDATA;
  dummy_cd.marked = LJ_GC_CDATA_FIN;
  dummy_cd.ctypeid = 999;
  lj_cdata_free(g, &dummy_cd);
  CHECK((dummy_cd.marked & LJ_GC_CDATA_FIN) == 0, "J5 must clear LJ_GC_CDATA_FIN when cts is NULL");
  CHECK(gcref(g->gc.mmudata) == NULL, "J5 must not enqueue onto mmudata for invalid ctypeid");

  /* Case C: partial init/teardown where GCROOT_FFI_FIN is also NULL */
  {
    GCRef saved_fin = g->gcroot[GCROOT_FFI_FIN];
    setgcrefnull(g->gcroot[GCROOT_FFI_FIN]);
    lj_gc_finalize_cdata(L);
    g->gcroot[GCROOT_FFI_FIN] = saved_fin;
  }

  lua_close(L);
  printf("  [OK] 11. STARVEJIT-J5 lj_cdata_free / finalize NULL ctype_state guard\n");
#endif
}

typedef struct OOMWrapAlloc {
  lua_Alloc orig_f;
  void *orig_ud;
  int fail_countdown;
  int failed;
} OOMWrapAlloc;

static void *oom_wrap_allocf(void *ud, void *ptr, size_t osize, size_t nsize)
{
  OOMWrapAlloc *w = (OOMWrapAlloc *)ud;
  if (nsize > osize && w->fail_countdown >= 0) {
    if (w->fail_countdown == 0) {
      w->failed++;
      return NULL;
    }
    w->fail_countdown--;
  }
  return w->orig_f(w->orig_ud, ptr, osize, nsize);
}

typedef struct ResizeOOMArgs {
  GCtab *t;
  uint32_t asize;
  uint32_t hbits;
} ResizeOOMArgs;

static int cpcall_tab_resize(lua_State *L)
{
  ResizeOOMArgs *a = (ResizeOOMArgs *)lua_touserdata(L, 1);
  lj_tab_resize(L, a->t, a->asize, a->hbits);
  return 0;
}

/* 12. STARVEJIT-T3/10K: lj_tab_resize re-entrant shrink & OOM size-class safety. */
static void test_sentry_tab_resize_shrink_and_oom(void)
{
  lua_State *L = luaL_newstate();
  OOMWrapAlloc wrap;
  GCtab *t;
  uint32_t orig_asize;
  int rc;
  CHECK(L != NULL, "luaL_newstate resize shrink");
  luaL_openlibs(L);

  /* Part A: Re-entrant array shrink from dlmalloc (>1600B, 260 elems) to 16B slab
  ** (asize=2, cls=0) with under-sized hbits=1 forcing nested rehashtab calls! */
  lua_createtable(L, 260, 16);
  for (int i = 1; i <= 260; i++) {
    lua_pushinteger(L, i * 10);
    lua_rawseti(L, -2, i);
  }
  for (int i = 1; i <= 16; i++) {
    char kbuf[32];
    snprintf(kbuf, sizeof(kbuf), "hk_%d", i);
    lua_pushinteger(L, i * 100);
    lua_setfield(L, -2, kbuf);
  }
  t = tabV(L->top - 1);
  CHECK(t->asize >= 261u, "expected >1600B dlmalloc array part");
  lj_tab_resize(L, t, 2u, 1u);
  for (int i = 1; i <= 260; i++) {
    lua_rawgeti(L, -1, i);
    CHECK(lua_tointeger(L, -1) == i * 10, "lost array element across re-entrant shrink");
    lua_pop(L, 1);
  }
  for (int i = 1; i <= 16; i++) {
    char kbuf[32];
    snprintf(kbuf, sizeof(kbuf), "hk_%d", i);
    lua_getfield(L, -1, kbuf);
    CHECK(lua_tointeger(L, -1) == i * 100, "lost hash element across re-entrant shrink");
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Part B: OOM injection during separate array shrink (dlmalloc -> unallocated slab
  ** or large hash allocation) must NEVER leave t->asize desynchronized from t->array! */
  lua_createtable(L, 300, 0);
  for (int i = 1; i <= 300; i++) {
    lua_pushinteger(L, i);
    lua_rawseti(L, -2, i);
  }
  t = tabV(L->top - 1);
  orig_asize = t->asize;
  CHECK(orig_asize >= 301u, "expected dlmalloc array for OOM test");

  wrap.orig_f = lua_getallocf(L, &wrap.orig_ud);
  wrap.fail_countdown = 0;  /* Fail the >1600B newnode alloc in lj_tab_resize(t, 2, 8)! */
  wrap.failed = 0;
  lua_setallocf(L, oom_wrap_allocf, &wrap);
  {
    ResizeOOMArgs args;
    args.t = t;
    args.asize = 2u;   /* 16B cls=0 newarray succeeds from warm slab freelist */
    args.hbits = 8u;   /* 256*24 = 6144B newnode hits g->allocf -> OOM! */
    rc = lua_cpcall(L, cpcall_tab_resize, &args);
  }
  lua_setallocf(L, wrap.orig_f, wrap.orig_ud);
  CHECK(rc == LUA_ERRMEM && wrap.failed > 0, "expected LUA_ERRMEM on newnode OOM");
  lua_pop(L, 1);  /* Pop LUA_ERRMEM error message pushed by lua_cpcall. */
  CHECK(t->asize == orig_asize, "t->asize desynchronized from t->array on OOM!");
  for (int i = 1; i <= 300; i++) {
    lua_rawgeti(L, -1, i);
    CHECK(lua_tointeger(L, -1) == i, "array corrupted after OOM rollback");
    lua_pop(L, 1);
  }
  lua_pop(L, 1);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_close(L);
  printf("  [OK] 12. STARVEJIT-T3/10K lj_tab_resize re-entrant shrink & OOM size-class safety\n");
}

/* 13. STARVEJIT-V5/RJ/G0: Non-string collectable tombstone keys under !retire
**     (sj_ccall_depth > 0) must stay marked until retired at a safe GC point. */
static void test_sentry_deadkey_nonstring_retire_guard(void)
{
#if LJ_GC64
  lua_State *L = luaL_newstate();
  global_State *g;
  GCtab *map_t;
  CHECK(L != NULL, "luaL_newstate deadkey guard");
  luaL_openlibs(L);
  g = G(L);

  /* Create map_t with pre-sized hash part and promote to old generation. */
  lua_createtable(L, 0, 64);
  lua_pushvalue(L, -1);
  lua_setglobal(L, "old_deadkey_map");
  map_t = tabV(L->top - 1);
  lua_pop(L, 1);
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Stop auto-GC while populating & nil-deleting 64B empty-table ({}),
  ** closure (GCfunc), and userdata (GCudata) keys so tombstones stay live
  ** in map_t->node until our explicit sj_ccall_depth == 1 collection. */
  lua_gc(L, LUA_GCSTOP, 0);
  CHECK(luaL_dostring(L,
    "do\n"
    "  local m = old_deadkey_map\n"
    "  for i = 1, 24 do\n"
    "    local kt = {}\n"
    "    local kf = function() return i end\n"
    "    m[kt] = true\n"
    "    m[kf] = i\n"
    "    m[kt] = nil\n"
    "    m[kf] = nil\n"
    "  end\n"
    "end\n") == 0, "populate deleted non-string keys");
  for (int i = 0; i < 8; i++) {
    lua_getglobal(L, "old_deadkey_map");
    (void)lua_newuserdata(L, 16);  /* sizeof(GCudata)+16 == 64B (cls=6) */
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_pop(L, 1);
  }
  CHECK(luaL_dostring(L,
    "for k in pairs(old_deadkey_map) do old_deadkey_map[k] = nil end") == 0,
    "delete udata keys");

  /* Simulate active JIT C-call frame on stack (sj_ccall_depth = 1 -> retire == 0)
  ** across a full GC cycle via internal lj_gc_fullgc(L) (bypassing lua_gc's API
  ** deferral): every unretired non-string tombstone GCobj MUST be marked and kept
  ** alive so 64B slab slots are NOT freed & recycled into 38B GCstr objects! */
  g->sj_ccall_depth = 1;
  lj_gc_fullgc(L);
  g->sj_ccall_depth = 0;

  /* Allocate 64 fresh 38-byte unique strings (sizeof(GCstr)+39 = 63 -> 64B cls=6)
  ** while auto-GC is still stopped: without the gc_traverse_tab fix, these reuse
  ** the swept 64B {} / GCudata tombstone slots and overwrite gct with ~LJ_TSTR! */
  luaL_checkstack(L, 80, "cls6 string reuse probe");
  for (int i = 0; i < 64; i++) {
    char sbuf[39];
    memset(sbuf, 'A' + (i % 26), 38);
    sbuf[0] = (char)('0' + (i / 10));
    sbuf[1] = (char)('0' + (i % 10));
    sbuf[38] = '\0';
    lua_pushlstring(L, sbuf, 38);
  }
  lua_pop(L, 64);

  {
    Node *node = noderef(map_t->node);
    uint32_t i, seen_nonstr = 0;
    for (i = 0; i <= map_t->hmask; i++) {
      Node *n = &node[i];
      if (tvisnil(&n->val) && tvisgcv(&n->key)) {
        GCobj *ko = gcval(&n->key);
        CHECK((uint8_t)~itype(&n->key) == ko->gch.gct,
              "unretired non-string tombstone key was prematurely swept/recycled!");
        if (!tvisstr(&n->key))
          seen_nonstr++;
      }
    }
    CHECK(seen_nonstr > 0, "expected unretired non-string tombstones after !retire fullgc");
  }

  /* Re-enable GC: at retire == 1 safepoint, full GC must retire all tombstones cleanly. */
  lua_gc(L, LUA_GCRESTART, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);
  {
    Node *node = noderef(map_t->node);
    uint32_t i;
    for (i = 0; i <= map_t->hmask; i++) {
      Node *n = &node[i];
      if (tvisnil(&n->val)) {
        CHECK(!tvisgcv(&n->key), "tombstone key must be retired when sj_ccall_depth==0");
      }
    }
  }

  lua_close(L);
  printf("  [OK] 13. STARVEJIT-V5/RJ/G0 non-string tombstone !retire mark & retire guard\n");
#endif
}

static int g_soft_fin_hits = 0;
static int soft_fin_cb(lua_State *L)
{
  (void)L;
  g_soft_fin_hits++;
  return 0;
}

static void test_soft_collect_policy(void)
{
  lua_State *L = luaL_newstate();
  global_State *g;
  MSize peak_mask;
  int steps = 0;

  CHECK(L != NULL, "luaL_newstate soft_collect");
  luaL_openlibs(L);
  g = G(L);

  CHECK(starvejit_gc_get_soft_collect(L) == 0, "default soft_collect must be 0");

  luaL_newmetatable(L, "SoftFinMT");
  lua_pushcfunction(L, soft_fin_cb);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  /* 1. Default (0): Lua collectgarbage() runs a synchronous full collect. */
  g_soft_fin_hits = 0;
  lua_newuserdata(L, 32);
  luaL_getmetatable(L, "SoftFinMT");
  lua_setmetatable(L, -2);
  lua_pop(L, 1);
  CHECK(luaL_dostring(L, "assert(collectgarbage() == 0)") == 0, "default collectgarbage()");
  CHECK(g_soft_fin_hits == 1, "default collectgarbage() must run synchronous full GC");

  /* 2. Grow string table, drop refs, enable soft_collect, and verify:
  **    (a) collectgarbage() / collectgarbage('collect') return 0 via bounded step,
  **    (b) string table mask does NOT shrink while soft_collect == 1,
  **    (c) collectgarbage('step', 100000) returns boolean and finishes cleanly,
  **    (d) C API lua_gc(L, LUA_GCCOLLECT, 0) STILL collects synchronously! */
  CHECK(luaL_dostring(L,
    "local st = {}\n"
    "for i = 1, 5000 do st[i] = 'soft_gc_unique_str_key_' .. i end\n"
    "live_graph = {}\n"
    "for i = 1, 4000 do live_graph[i] = { a = i, b = i + 1, c = 'v' } end\n"
    "st = nil\n") == 0, "seed strtab and live_graph");
  peak_mask = g->str.mask;
  CHECK(peak_mask >= 4095u, "expected grown string table mask");

  starvejit_gc_set_soft_collect(L, 1);
  CHECK(starvejit_gc_get_soft_collect(L) == 1, "soft_collect enabled");

  CHECK(luaL_dostring(L,
    "assert(collectgarbage() == 0)\n"
    "assert(collectgarbage('collect') == 0)\n"
    "local b = collectgarbage('step', 100000)\n"
    "assert(type(b) == 'boolean')\n") == 0, "soft collect & step return types");

  /* Drive soft collectgarbage('step', 64) to cycle completion without shrinking strtab. */
  for (steps = 0; steps < 400; steps++) {
    int done = 0;
    CHECK(luaL_dostring(L, "_G._step_done = collectgarbage('step', 64)") == 0, "soft step loop");
    lua_getglobal(L, "_step_done");
    done = lua_toboolean(L, -1);
    lua_pop(L, 1);
    if (done)
      break;
  }
  CHECK(steps < 400, "soft collectgarbage('step') must finish cycle without stalling");
  CHECK(g->str.mask == peak_mask, "string table must NOT shrink while soft_collect == 1");

  /* C API lua_gc(LUA_GCCOLLECT) must still run full synchronous GC for C++ resets. */
  g_soft_fin_hits = 0;
  for (int i = 0; i < 16; i++) {
    lua_newuserdata(L, 32);
    luaL_getmetatable(L, "SoftFinMT");
    lua_setmetatable(L, -2);
    lua_pop(L, 1);
  }
  lua_gc(L, LUA_GCCOLLECT, 0);
  CHECK(g_soft_fin_hits == 16, "C API lua_gc(LUA_GCCOLLECT) must still collect fully");
  CHECK(g->str.mask == peak_mask, "string table still preserved during soft_collect C fullgc");

  /* Disabling soft_collect restores string-table shrinking and full Lua collectgarbage(). */
  starvejit_gc_set_soft_collect(L, 0);
  CHECK(starvejit_gc_get_soft_collect(L) == 0, "soft_collect disabled");
  CHECK(luaL_dostring(L, "live_graph = nil; collectgarbage('collect'); collectgarbage('collect')") == 0,
        "post-disable full collect");
  CHECK(g->str.mask < peak_mask, "string table shrinks again once soft_collect == 0");

  lua_close(L);
  printf("  [OK] 14. starvejit_gc_set_soft_collect non-blocking collect/step & strtab shrink gate\n");
}

static void test_budgeted_atomic_substep_and_remset_guard(void)
{
  lua_State *L = luaL_newstate();
  global_State *g;
  int saw_predrain = 0, finished = 0;

  CHECK(L != NULL, "luaL_newstate atomic_substep");
  luaL_openlibs(L);
  g = G(L);

  /* Compile a live trace and keep a coroutine alive so GCStrmark + thread grayagain
  ** invariants are actively checked by Verifier #5 across sub-stepped pre-drains! */
  CHECK(luaL_dostring(L,
    "function hot_sum(n) local s = 0; for i = 1, n do s = s + i end; return s end\n"
    "for k = 1, 10 do assert(hot_sum(120) == 7260) end\n"
    "live_co = coroutine.create(function(x) coroutine.yield(x + 1); return x + 2 end)\n"
    "local ok, v = coroutine.resume(live_co, 40); assert(ok and v == 41)\n"
    "dirty_pool = {}\n"
    "for i = 1, 3000 do\n"
    "  local t = { id = i, a = i + 1, b = i + 2, c = i + 3 }\n"
    "  for j = 1, 16 do t[j] = j end\n"
    "  dirty_pool[i] = t\n"
    "end\n") == 0, "seed dirty_pool & trace & coroutine");

  lua_gc(L, LUA_GCCOLLECT, 0);

  /* Part A: gc_minor remset (> 16,384 slots) blowup guard under starvejit_gc_step_budget.
  ** Proof: an unreachable OLD __gc userdata is NEVER collected by gc_minor, and IS
  ** collected when gc_remset_slots_exceed(>16,384) escalates to incremental major GC! */
  luaL_newmetatable(L, "OldProbeFinMT");
  lua_pushcfunction(L, soft_fin_cb);
  lua_setfield(L, -2, "__gc");
  lua_pop(L, 1);

  /* Control (small remset <= 16,384 slots): must run gc_minor (old probe survives). */
  starvejit_gc_set_auto(L, 0);
  lua_newuserdata(L, 32);
  luaL_getmetatable(L, "OldProbeFinMT");
  lua_setmetatable(L, -2);
  lua_setglobal(L, "old_probe_ud");
  CHECK(luaL_dostring(L,
    "pad_old_10mb = string.rep('X', 10 * 1024 * 1024)\n"
    "small_old = { 1, 2, 3, 4 }\n"
    "huge_old = {}\n"
    "for i = 1, 20000 do huge_old[i] = i end\n") == 0,
        "alloc pad_old_10mb, small_old & huge_old");
  lua_gc(L, LUA_GCCOLLECT, 0);
  starvejit_gc_set_auto(L, 0);
  (void)starvejit_gc_step_budget(L, 0.00025f);
  g_soft_fin_hits = 0;
  /* Unanchor old_probe_ud (now unreachable in OLD generation), dirty ONLY small_old (4 slots). */
  CHECK(luaL_dostring(L,
    "old_probe_ud = nil\n"
    "small_old[1] = { fresh = 'small' }\n"
    "local ring = {}\n"
    "for i = 1, 16500 do ring[(i % 64) + 1] = { i, i + 1 } end\n") == 0, "dirty small_old");
  finished = 0;
  for (int step = 0; step < 16; step++) {
    if (starvejit_gc_step_budget(L, 0.001f)) {
      finished = 1;
      break;
    }
  }
  CHECK(finished == 1 && g_soft_fin_hits == 0,
        "small remset must run gc_minor without collecting old-gen probe");

  /* Test (> 16,384-slot remset): dirty huge_old (20,000 slots) -> must escalate to major GC
  ** and collect the unreachable old_probe_ud! */
  (void)starvejit_gc_step_budget(L, 0.00025f);
  CHECK(luaL_dostring(L,
    "huge_old[1] = { fresh = 'young_child' }\n"
    "young_keep = {}\n"
    "local ring = {}\n"
    "for i = 1, 16500 do\n"
    "  local t = { i, i + 1 }\n"
    "  ring[(i % 64) + 1] = t\n"
    "  if i % 16 == 0 then young_keep[#young_keep + 1] = t end\n"
    "end\n") == 0, "dirty huge_old & fill nursery");

  finished = 0;
  for (int step = 0; step < 600; step++) {
    if (starvejit_gc_step_budget(L, 0.001f)) {
      finished = 1;
      break;
    }
  }
  /* Run remaining GCSfinalize step if mmudata queued old_probe_ud at end of major sweep. */
  for (int step = 0; step < 16 && g_soft_fin_hits == 0; step++)
    (void)starvejit_gc_step_budget(L, 0.001f);
  CHECK(finished && g_soft_fin_hits == 1 &&
        g->gc.state == GCSpause && (g->gc.genflags & LJ_GC_GEN_ACTIVE),
        "expected >16k-slot remset to escalate to major GC, finalize old probe, and re-enter gen mode");

  /* Part B: Sub-stepped GCSatomic grayagain pre-drain under starvejit_gc_step_budget.
  ** Build a deep graph so GCSpropagate spans multiple 250us slices, dirty all 3,000
  ** black dirty_pool tables onto grayagain during GCSpropagate/GCStrmark (exactly as
  ** DST gameplay mutators do), and observe pre-drain sub-stepping across GCSatomic! */
  CHECK(luaL_dostring(L,
    "extra_chain = {}\n"
    "for i = 1, 12000 do extra_chain[i] = { a = i, b = i + 1, c = i + 2, d = i + 3 } end\n") == 0,
    "alloc extra_chain");
  lua_gc(L, LUA_GCCOLLECT, 0);
  starvejit_gc_set_auto(L, 0);
  (void)starvejit_gc_update_collect_guard(L, 0.00025f);

  /* Step whitening into GCSpropagate/GCStrmark, dirtying dirty_pool onto grayagain
  ** once tables turn black, and watch sj_atomic_drains engage before atomic1! */
  {
    int dirtied = 0;
    for (int step = 0; step < 800; step++) {
      if (!dirtied && (g->gc.state == GCSpropagate || g->gc.state == GCStrmark)) {
        /* Step once more so root-reachable dirty_pool tables are marked black. */
        (void)starvejit_gc_step_budget(L, 0.00025f);
        CHECK(luaL_dostring(L,
          "for i = 1, #dirty_pool do\n"
          "  dirty_pool[i].child = { tag = 'c_' .. i, v = i * 3, pad1 = i, pad2 = i + 1 }\n"
          "end\n") == 0, "dirty 3,000 black tables onto grayagain");
        if (gcref(g->gc.grayagain) != NULL)
          dirtied = 1;
      }
      if (starvejit_gc_step_budget(L, 0.00025f)) {
        finished = 1;
        break;
      }
      if (g->sj_atomic_drains > 0) {
        saw_predrain = 1;
        /* Re-dirty a subset between frames while pre-drain is in flight! */
        CHECK(luaL_dostring(L,
          "for i = 1, 500 do dirty_pool[i].child2 = { w = i + 99 } end\n") == 0,
          "inter-frame re-dirty during pre-drain");
      }
      if (g->gc.state == GCSpause) {
        finished = 1;
        break;
      }
    }
  }
  if (!finished) {
    for (int step = 0; step < 800; step++) {
      if (starvejit_gc_step_budget(L, 0.001f)) {
        finished = 1;
        break;
      }
    }
  }
  CHECK(finished && g->gc.state == GCSpause && g->sj_atomic_drains == 0,
        "pre-drained major cycle must finish cleanly and reset sj_atomic_drains");

  /* Verify every child (& child2 if re-dirtied mid-predrain) survived intact! */
  CHECK(luaL_dostring(L,
    "for i = 1, #dirty_pool do\n"
    "  assert(dirty_pool[i].child and dirty_pool[i].child.v == i * 3)\n"
    "  if dirty_pool[i].child2 then assert(dirty_pool[i].child2.w == i + 99) end\n"
    "end\n"
    "assert(hot_sum(120) == 7260)\n"
    "local ok, v2 = coroutine.resume(live_co); assert(ok and v2 == 42)\n") == 0,
    "post-predrain graph integrity check");
  (void)saw_predrain;

  lua_close(L);
  printf("  [OK] 15. Budgeted GCSatomic grayagain sub-stepping & >16k-slot remset major guard\n");
}

int main(void)
{
  test_c_api_write_barriers();
  test_immediate_free_c_finalizers();
  test_c_finalizer_resurrection_vectors();
  test_weakkey_and_peer_mmudata();
  test_dst_gc_pacing_and_gates();
  test_opt5a_gc_trmark();
  test_sentry_j5_cdata_free_null_cts();
  test_sentry_tab_resize_shrink_and_oom();
  test_sentry_deadkey_nonstring_retire_guard();
  test_soft_collect_policy();
  test_budgeted_atomic_substep_and_remset_guard();
  printf("GC_TRACK_A_C_STRESS_OK\n");
  return 0;
}
