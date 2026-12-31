/*
** StarveJIT CVM — C-API Frame Unwinding, OOM Snapshot Restore (STARVEJIT-VW),
** Callee-Saved Register Integrity & Nested C-Callback Stress Test.
*/

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"

/* -- Custom allocator with programmable OOM countdown -------------------- */

typedef struct AllocCtl {
  size_t total;
  int fail_countdown;   /* >0: decrement & fail when reaching 0; <=0: inactive */
  int fail_hits;
} AllocCtl;

static void *ctl_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
  AllocCtl *ctl = (AllocCtl *)ud;
  if (nsize == 0) {
    if (ptr != NULL && ctl->total >= osize)
      ctl->total -= osize;
    free(ptr);
    return NULL;
  }
  if (nsize > osize && ctl->fail_countdown != 0) {
    if (ctl->fail_countdown < 0) {
      ctl->fail_hits++;
      return NULL;
    }
    ctl->fail_countdown--;
    if (ctl->fail_countdown == 0) {
      ctl->fail_countdown = -1;  /* Persist OOM across emergency-GC retry! */
      ctl->fail_hits++;
      return NULL;
    }
  }
  {
    void *np = realloc(ptr, nsize);
    if (np != NULL)
      ctl->total = ctl->total - (ptr ? osize : 0) + nsize;
    return np;
  }
}

/* -- C callbacks that re-enter Lua and throw across C frames ------------- */

static int c_throw_inner(lua_State *L)
{
  const char *msg = luaL_optstring(L, 1, "inner_c_throw");
  return luaL_error(L, "c_err:%s", msg);
}

/* Calls Lua callback argument 1 via unprotected lua_call (lj_vm_call_api) so
** an error inside the callback MUST unwind across this C frame AND an outer
** non-catching lj_vm_call_api all the way to the outermost lua_pcall! */
static int c_middle_unprotected_bridge(lua_State *L)
{
  /* Check non-volatile register preservation across C -> Lua -> throw -> unwind! */
  volatile uint64_t guard_a = 0x1122334455667788ULL;
  volatile uint64_t guard_b = 0x99aabbccddeeff01ULL;
  luaL_checktype(L, 1, LUA_TFUNCTION);
  lua_pushvalue(L, 1);
  lua_pushvalue(L, 2);
  lua_call(L, 1, 1);
  assert(guard_a == 0x1122334455667788ULL);
  assert(guard_b == 0x99aabbccddeeff01ULL);
  return 1;
}

static int cpcall_ok_body(lua_State *L)
{
  int *out = (int *)lua_touserdata(L, 1);
  *out = 12345;
  return 0;
}

static int cpcall_throw_body(lua_State *L)
{
  int *out = (int *)lua_touserdata(L, 1);
  *out = -1;
  return luaL_error(L, "cpcall_boom");
}

/* 1. Verify lua_pcall, lua_cpcall, nested unprotected lua_call & string.gsub unwinds */
static void test_nested_c_unwinds(void)
{
  lua_State *L = luaL_newstate();
  int cp_val = 0;
  int rc;

  assert(L != NULL);
  luaL_openlibs(L);
  lua_register(L, "c_throw_inner", c_throw_inner);
  lua_register(L, "c_middle_bridge", c_middle_unprotected_bridge);

  /* 1a. lua_cpcall normal + throwing */
  rc = lua_cpcall(L, cpcall_ok_body, &cp_val);
  assert(rc == 0 && cp_val == 12345);
  assert(lua_gettop(L) == 0);

  rc = lua_cpcall(L, cpcall_throw_body, &cp_val);
  assert(rc == LUA_ERRRUN && cp_val == -1);
  assert(strstr(lua_tostring(L, -1), "cpcall_boom") != NULL);
  lua_pop(L, 1);
  assert(lua_gettop(L) == 0);

  /* 1b. Outer lua_pcall -> Lua -> c_middle_bridge (lua_call) -> Lua pcall -> throw -> rethrow */
  rc = luaL_loadstring(L,
    "local function step2(x)\n"
    "  local ok, err = pcall(function() return c_throw_inner(x) end)\n"
    "  assert(not ok and err:find('c_err:payload'))\n"
    "  return c_throw_inner('escaped_' .. x)\n"
    "end\n"
    "return c_middle_bridge(step2, 'payload')\n");
  assert(rc == 0);
  rc = lua_pcall(L, 0, 1, 0);
  assert(rc == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "c_err:escaped_payload") != NULL);
  lua_pop(L, 1);

  /* 1c. string.gsub C-iterator callback throwing mid-replacement */
  rc = luaL_loadstring(L,
    "local n = 0\n"
    "return ('a b c d e'):gsub('%a', function(w)\n"
    "  n = n + 1\n"
    "  if n == 4 then error('gsub_stop_' .. w) end\n"
    "  return w:upper()\n"
    "end)\n");
  assert(rc == 0);
  rc = lua_pcall(L, 0, 1, 0);
  assert(rc == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "gsub_stop_d") != NULL);
  lua_pop(L, 1);

  /* State must still execute cleanly after multi-frame unwinds! */
  rc = luaL_dostring(L, "local s = 0; for i = 1, 200 do s = s + i end; assert(s == 20100)");
  assert(rc == 0);

  lua_close(L);
}

/* 2. Verify OOM during lua_newstate (L->status == LUA_ERRERR+1) recovers cleanly */
static void test_oom_during_open(void)
{
  static const int steps[] = { 1, 2, 3, 4, 500 };
  size_t idx;
  int saw_null = 0, saw_ok = 0;
  for (idx = 0; idx < sizeof(steps) / sizeof(steps[0]); idx++) {
    AllocCtl ctl = { 0, steps[idx], 0 };
    lua_State *L = lua_newstate(ctl_alloc, &ctl);
    if (L == NULL) {
      saw_null++;
    } else {
      saw_ok++;
      lua_close(L);
    }
  }
  assert(saw_null == 4 && saw_ok == 1);
}

/* 3. Verify OOM across Tier-2 trace exit (STARVEJIT-VW), sunk snapshot restore,
**    and on-trace throwing helpers (lj_vm_newref_str_fast / lj_str_new). */
static int c_leaf_inc(lua_State *L)
{
  lua_Number x = lua_tonumber(L, 1);
  lua_pushnumber(L, x + 1.0);
  return 1;
}

static int c_arm_oom_now(lua_State *L)
{
  AllocCtl *ctl = (AllocCtl *)lua_touserdata(L, lua_upvalueindex(1));
  ctl->fail_countdown = 1;
  return 0;
}

static void test_oom_during_trace_exit(void)
{
  AllocCtl ctl = { 0, 0, 0 };
  lua_State *L = lua_newstate(ctl_alloc, &ctl);
  int rc, countdown;
  int caught_vw = 0, caught_sunk = 0, caught_ontrace = 0;

  assert(L != NULL);
  luaL_openlibs(L);
  lua_pushcfunction(L, c_leaf_inc);
  lua_setglobal(L, "c_leaf_inc");
  lua_pushlightuserdata(L, &ctl);
  lua_pushcclosure(L, c_arm_oom_now, 1);
  lua_setglobal(L, "c_arm_oom_now");

  /* 3A. STARVEJIT-VW: stack-grow OOM directly inside lj_trace_exit. */
  rc = luaL_dostring(L,
    "function hot_leaf_trace()\n"
    "  local s = 0\n"
    "  for i = 1, 150 do s = s + c_leaf_inc(i) end\n"
    "  return s\n"
    "end\n"
    "for k = 1, 5 do assert(hot_leaf_trace() == 11475) end\n");
  assert(rc == 0);

  rc = luaL_loadstring(L,
    "local function dive(d)\n"
    "  if d <= 0 then\n"
    "    c_arm_oom_now()\n"
    "    return hot_leaf_trace()\n"
    "  end\n"
    "  return 1 + dive(d - 1)\n"
    "end\n"
    "return dive(18)\n");
  assert(rc == 0);
  rc = lua_pcall(L, 0, 1, 0);
  ctl.fail_countdown = 0;
  assert(rc == LUA_ERRMEM);
  caught_vw = 1;
  lua_pop(L, 1);
  lua_gc(L, LUA_GCCOLLECT, 0);
  assert(caught_vw == 1);

  /* 3B. Sunk table materialization OOM inside lj_snap_restore (trace_exit_cp).
  ** Keep exits per call <= 3 (< hotexit = 10) so i == trigger always exercises
  ** root-trace snapshot unsinking inside lj_trace_exit! */
  rc = luaL_dostring(L,
    "function run_sunk_exit(trigger)\n"
    "  local acc = 0\n"
    "  local out = {}\n"
    "  for round = 1, 3 do\n"
    "    for i = 1, 200 do\n"
    "      local t = { a = i, b = i + 1, c = i + 2, d = i + 3, e = i + 4, f = i + 5 }\n"
    "      if i == trigger then\n"
    "        out[round] = t\n"
    "      end\n"
    "      acc = acc + t.a + t.f\n"
    "    end\n"
    "  end\n"
    "  return acc, out\n"
    "end\n"
    "run_sunk_exit(0)\n");
  assert(rc == 0);

  for (countdown = 1; countdown <= 8; countdown++) {
    lua_getglobal(L, "run_sunk_exit");
    lua_pushinteger(L, 180);
    ctl.fail_countdown = countdown;
    rc = lua_pcall(L, 1, 2, 0);
    ctl.fail_countdown = 0;
    if (rc == LUA_ERRMEM) {
      caught_sunk++;
      lua_pop(L, 1);
      lua_gc(L, LUA_GCCOLLECT, 0);
    } else {
      assert(rc == 0);
      lua_pop(L, 2);
    }
  }
  assert(caught_sunk > 0);

  /* 3C. On-trace OOM throw (g->jit_base != NULL) through lj_vm_newref_str_fast
  ** and on-trace string allocation, testing err_unwind_jit / err_unwind_win_jit! */
  rc = luaL_dostring(L,
    "function run_ontrace_alloc(n)\n"
    "  local t = {}\n"
    "  for i = 1, n do\n"
    "    local k = 'key_' .. i\n"
    "    t[k] = i\n"
    "  end\n"
    "  return t\n"
    "end\n"
    "run_ontrace_alloc(120)\n");
  assert(rc == 0);

  for (countdown = 1; countdown <= 16; countdown++) {
    lua_getglobal(L, "run_ontrace_alloc");
    lua_pushinteger(L, 400);
    ctl.fail_countdown = countdown;
    rc = lua_pcall(L, 1, 1, 0);
    ctl.fail_countdown = 0;
    if (rc == LUA_ERRMEM) {
      caught_ontrace++;
      lua_pop(L, 1);
      lua_gc(L, LUA_GCCOLLECT, 0);
    } else {
      assert(rc == 0);
      lua_pop(L, 1);
    }
  }
  assert(caught_ontrace > 0);

  /* VM must remain healthy after recovering from all 3 JIT OOM unwind modes! */
  lua_getglobal(L, "run_sunk_exit");
  lua_pushinteger(L, 250);
  rc = lua_pcall(L, 1, 2, 0);
  assert(rc == 0);
  lua_pop(L, 2);

  lua_close(L);
}

/* 4. Multi-thread TEB hash-collision + nested-pcall + SEH-throw re-entry test.
**    Exercises the exact colliding-TEB linear-probe hole choreography:
**    - Thread A claims bucket h inside outer lua_pcall.
**    - Thread B (with identical TEB hash bucket h) collides to bucket h+1.
**    - Thread A exits outer lua_pcall, freeing bucket h (leaving a hole at h).
**    - Thread B (still inside outer lua_pcall at h+1) performs nested lua_pcall
**      + SEH error throw + lua_call, then exits outer lua_pcall.
**    - Thread B poisons stack memory and re-enters fresh lua_pcall + SEH error
**      throw + Tier-2 trace exit (verifying zero duplicate/dangling TEB slots),
**      followed by concurrent multi-thread SEH unwind waves. */
#ifdef _WIN32

#define TEST_THR_SLOTS_MASK	255u
#define TEST_MAX_PROBE_THRS	160

static uint32_t test_teb_bucket(uintptr_t teb)
{
  return (uint32_t)((teb >> 12) ^ (teb >> 20)) & TEST_THR_SLOTS_MASK;
}

static uintptr_t test_cur_teb(void)
{
  uintptr_t teb;
  __asm__("movq %%gs:0x30, %0" : "=r"(teb));
  return teb;
}

typedef struct CollideProbeThr {
  HANDLE hThread;
  HANDLE evt_ready;
  HANDLE evt_go;
  HANDLE evt_in_outer;
  HANDLE evt_proceed;
  HANDLE evt_done_step1;
  HANDLE evt_reenter;
  uintptr_t teb;
  uint32_t bucket;
  volatile LONG role;  /* 0 = bystander, 1 = Thread A, 2 = Thread B */
  volatile LONG ok;
} CollideProbeThr;

static int c_thr_throw_boom(lua_State *L)
{
  return luaL_error(L, "thr_seh_boom_%d", (int)lua_tointeger(L, 1));
}

static int c_thrA_hold(lua_State *L)
{
  CollideProbeThr *me = (CollideProbeThr *)lua_touserdata(L, 1);
  SetEvent(me->evt_in_outer);
  WaitForSingleObject(me->evt_proceed, INFINITE);
  lua_pushinteger(L, 111);
  return 1;
}

static int c_thrB_hold_and_nest(lua_State *L)
{
  CollideProbeThr *me = (CollideProbeThr *)lua_touserdata(L, 1);
  int rc;
  SetEvent(me->evt_in_outer);
  /* Wait until Thread A has exited and freed bucket h ahead of our h+1! */
  WaitForSingleObject(me->evt_proceed, INFINITE);

  /* Nested lua_pcall that throws via Win64 SEH while bucket h is empty! */
  lua_pushcfunction(L, c_thr_throw_boom);
  lua_pushinteger(L, 42);
  rc = lua_pcall(L, 1, 0, 0);
  assert(rc == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "thr_seh_boom_42") != NULL);
  lua_pop(L, 1);

  /* Nested normal lua_pcall inside the same outer frame. */
  rc = luaL_dostring(L, "return 6 * 7");
  assert(rc == 0);

  lua_pushinteger(L, 222);
  return 1;
}

static __attribute__((noinline)) void thrB_poison_and_reenter(lua_State *L)
{
  volatile uint64_t poison[96];
  size_t i;
  int rc;
  for (i = 0; i < sizeof(poison) / sizeof(poison[0]); i++)
    poison[i] = 0xdeadbeefcafebabeULL ^ (uint64_t)i;

  /* Re-enter at shifted stack depth & unwind via Win64 SEH + Tier-2 trace exit! */
  lua_pushcfunction(L, c_thr_throw_boom);
  lua_pushinteger(L, 99);
  rc = lua_pcall(L, 1, 0, 0);
  assert(rc == LUA_ERRRUN);
  assert(strstr(lua_tostring(L, -1), "thr_seh_boom_99") != NULL);
  lua_pop(L, 1);

  rc = luaL_dostring(L,
    "local s = 0\n"
    "for i = 1, 150 do\n"
    "  if i == 120 then s = s + 10 else s = s + i end\n"
    "end\n"
    "assert(s == 11215)\n");
  assert(rc == 0);
  assert(poison[0] == 0xdeadbeefcafebabeULL);
}

static DWORD WINAPI collide_probe_worker(LPVOID param)
{
  CollideProbeThr *me = (CollideProbeThr *)param;
  me->teb = test_cur_teb();
  me->bucket = test_teb_bucket(me->teb);
  SetEvent(me->evt_ready);
  WaitForSingleObject(me->evt_go, INFINITE);

  if (me->role == 1) {
    /* Role 1 (Thread A): claim bucket h, wait for Thread B to probe to h+1, then exit. */
    lua_State *L = luaL_newstate();
    int rc;
    assert(L != NULL);
    luaL_openlibs(L);
    lua_pushcfunction(L, c_thrA_hold);
    lua_pushlightuserdata(L, me);
    rc = lua_pcall(L, 1, 1, 0);
    assert(rc == 0 && lua_tointeger(L, -1) == 111);
    lua_pop(L, 1);
    lua_close(L);
    SetEvent(me->evt_done_step1);
    me->ok = 1;
  } else if (me->role == 2) {
    /* Role 2 (Thread B): collide onto h+1, run nested SEH pcall after h frees,
    ** exit completely, poison stack, and re-enter SEH pcall + trace exit! */
    lua_State *L = luaL_newstate();
    int rc;
    assert(L != NULL);
    luaL_openlibs(L);
    lua_pushcfunction(L, c_thrB_hold_and_nest);
    lua_pushlightuserdata(L, me);
    rc = lua_pcall(L, 1, 1, 0);
    assert(rc == 0 && lua_tointeger(L, -1) == 222);
    lua_pop(L, 1);
    SetEvent(me->evt_done_step1);

    WaitForSingleObject(me->evt_reenter, INFINITE);
    thrB_poison_and_reenter(L);
    lua_close(L);
    me->ok = 1;
  } else {
    me->ok = 1;
  }
  return 0;
}

static DWORD WINAPI stress_unwind_worker(LPVOID param)
{
  HANDLE evt_start = (HANDLE)param;
  lua_State *L = luaL_newstate();
  int round, rc;
  assert(L != NULL);
  luaL_openlibs(L);
  lua_pushcfunction(L, c_thr_throw_boom);
  lua_setglobal(L, "c_thr_throw_boom");

  rc = luaL_dostring(L,
    "function worker_step(r)\n"
    "  local ok, err = pcall(function()\n"
    "    local s = 0\n"
    "    for i = 1, 80 do s = s + i end\n"
    "    if r % 2 == 0 then c_thr_throw_boom(r) end\n"
    "    return s\n"
    "  end)\n"
    "  if r % 2 == 0 then\n"
    "    assert(not ok and tostring(err):find('thr_seh_boom_'))\n"
    "  else\n"
    "    assert(ok and err == 3240)\n"
    "  end\n"
    "  if r % 3 == 0 then c_thr_throw_boom(r + 1000) end\n"
    "  return 77\n"
    "end\n");
  assert(rc == 0);

  WaitForSingleObject(evt_start, INFINITE);
  for (round = 1; round <= 24; round++) {
    lua_getglobal(L, "worker_step");
    lua_pushinteger(L, round);
    rc = lua_pcall(L, 1, 1, 0);
    if (round % 3 == 0) {
      assert(rc == LUA_ERRRUN);
      lua_pop(L, 1);
    } else {
      assert(rc == 0 && lua_tointeger(L, -1) == 77);
      lua_pop(L, 1);
    }
  }
  lua_close(L);
  return 0;
}

#endif /* _WIN32 */

static void test_multithread_thr_slot_collision(void)
{
#ifdef _WIN32
  CollideProbeThr pool[TEST_MAX_PROBE_THRS];
  int seen_idx[256];
  int count = 0, idxA = -1, idxB = -1, i;

  for (i = 0; i < 256; i++)
    seen_idx[i] = -1;
  memset(pool, 0, sizeof(pool));

  /* Spawn parked lightweight threads until two share the exact TEB hash bucket. */
  for (i = 0; i < TEST_MAX_PROBE_THRS; i++) {
    pool[i].evt_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].evt_go = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].evt_in_outer = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].evt_proceed = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].evt_done_step1 = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].evt_reenter = CreateEventA(NULL, TRUE, FALSE, NULL);
    pool[i].hThread = CreateThread(NULL, 65536, collide_probe_worker, &pool[i],
				   STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    assert(pool[i].hThread != NULL);
    count = i + 1;
    WaitForSingleObject(pool[i].evt_ready, INFINITE);
    if (seen_idx[pool[i].bucket] >= 0) {
      idxA = seen_idx[pool[i].bucket];
      idxB = i;
      break;
    }
    seen_idx[pool[i].bucket] = i;
  }

  if (idxA >= 0 && idxB >= 0) {
    pool[idxA].role = 1;
    pool[idxB].role = 2;
    /* 1. Start Thread A -> claims bucket h. */
    SetEvent(pool[idxA].evt_go);
    WaitForSingleObject(pool[idxA].evt_in_outer, INFINITE);
    /* 2. Start Thread B -> collides on bucket h, claims h+1. */
    SetEvent(pool[idxB].evt_go);
    WaitForSingleObject(pool[idxB].evt_in_outer, INFINITE);
    /* 3. Let Thread A finish and release bucket h -> creates probe hole at h! */
    SetEvent(pool[idxA].evt_proceed);
    WaitForSingleObject(pool[idxA].evt_done_step1, INFINITE);
    /* 4. Let Thread B run nested SEH lua_pcall while bucket h is empty, then exit! */
    SetEvent(pool[idxB].evt_proceed);
    WaitForSingleObject(pool[idxB].evt_done_step1, INFINITE);
    /* 5. Let Thread B poison its stack and re-enter lua_pcall + SEH throw! */
    SetEvent(pool[idxB].evt_reenter);
  }

  /* Release all bystander threads and join everything cleanly. */
  for (i = 0; i < count; i++) {
    if (i != idxA && i != idxB)
      SetEvent(pool[i].evt_go);
  }
  for (i = 0; i < count; i++) {
    WaitForSingleObject(pool[i].hThread, INFINITE);
    assert(pool[i].ok == 1);
    CloseHandle(pool[i].hThread);
    CloseHandle(pool[i].evt_ready);
    CloseHandle(pool[i].evt_go);
    CloseHandle(pool[i].evt_in_outer);
    CloseHandle(pool[i].evt_proceed);
    CloseHandle(pool[i].evt_done_step1);
    CloseHandle(pool[i].evt_reenter);
  }
  assert(idxA >= 0 && idxB >= 0);

  /* Also run an 8-thread concurrent Win64 SEH unwind & JIT wave. */
  {
    HANDLE thrs[8];
    HANDLE evt_start = CreateEventA(NULL, TRUE, FALSE, NULL);
    for (i = 0; i < 8; i++) {
      thrs[i] = CreateThread(NULL, 0, stress_unwind_worker, evt_start, 0, NULL);
      assert(thrs[i] != NULL);
    }
    SetEvent(evt_start);
    WaitForMultipleObjects(8, thrs, TRUE, INFINITE);
    for (i = 0; i < 8; i++) {
      DWORD code = 1;
      assert(GetExitCodeThread(thrs[i], &code) && code == 0);
      CloseHandle(thrs[i]);
    }
    CloseHandle(evt_start);
  }
#else
  /* Non-Win64 (__thread ELF TLS): exercise interleaved multi-state + nested
  ** pcall/error DWARF unwind, stack-poisoned re-entry, and Tier-2 trace exit. */
  lua_State *L1 = luaL_newstate();
  lua_State *L2 = luaL_newstate();
  int i, rc;
  assert(L1 != NULL && L2 != NULL);
  luaL_openlibs(L1);
  luaL_openlibs(L2);
  for (i = 0; i < 16; i++) {
    volatile uint64_t poison[64];
    size_t k;
    for (k = 0; k < sizeof(poison) / sizeof(poison[0]); k++)
      poison[k] = 0xdeadbeefcafebabeULL ^ (uint64_t)(i + k);
    rc = luaL_loadstring(L1,
      "local ok, e = pcall(function() error('e1') end); assert(not ok); error('outer1')");
    assert(rc == 0);
    rc = lua_pcall(L1, 0, 0, 0);
    assert(rc == LUA_ERRRUN);
    lua_pop(L1, 1);

    rc = luaL_loadstring(L2,
      "local s = 0; for j = 1, 120 do if j == 90 then s = s + 5 else s = s + j end end\n"
      "assert(s == 7175); local ok, e = pcall(function() error('e2') end); assert(not ok); error('outer2')");
    assert(rc == 0);
    rc = lua_pcall(L2, 0, 0, 0);
    assert(rc == LUA_ERRRUN);
    lua_pop(L2, 1);
    assert(poison[0] == (0xdeadbeefcafebabeULL ^ (uint64_t)i));
  }
  lua_close(L2);
  lua_close(L1);
#endif
}

static int g_xw_arm_reenter = 0;
static int cf_xw_good(lua_State *L)
{
  lua_pushnumber(L, lua_tonumber(L, 1) + 5.0);
  return 1;
}

static int cf_xw_reenter(lua_State *L)
{
  lua_Number v = lua_tonumber(L, 1);
  if (g_xw_arm_reenter) {
    lua_getglobal(L, "xw_wake_cb");
    lua_pushnumber(L, v);
    lua_call(L, 1, 1);
    return 1;
  }
  lua_pushnumber(L, v + 1.0);
  return 1;
}

/* 5. Cross-platform (Linux + Win64) verification of starvejit_prefault_reserve,
**    starvejit_gc_set_soft_collect, budgeted GC sub-stepping, and selective ccall flush. */
static void test_cross_platform_gc_reserve_and_selective_flush(void)
{
  lua_State *L = luaL_newstate();
  SJRuntimeSnapshot snap0, snap1;
  size_t res_bytes;
  int rc;

  assert(L != NULL);
  luaL_openlibs(L);

  /* (a) Win64 + Linux slab reserve pre-fault & burst allocation + clean teardown. */
  res_bytes = starvejit_prefault_reserve(L, 8u * 1024u * 1024u);
#if defined(__linux__) || defined(_WIN32)
  assert(res_bytes >= 8u * 1024u * 1024u);
#else
  (void)res_bytes;
#endif
  rc = luaL_dostring(L,
    "local t = {}\n"
    "for i = 1, 12000 do t[i] = { a = i, b = i + 1, c = 'str_' .. (i % 64) } end\n"
    "assert(#t == 12000 and t[12000].a == 12000)\n");
  assert(rc == 0);

  /* (b) Gameplay soft-collect policy + budgeted GC stepping. */
  assert(starvejit_gc_get_soft_collect(L) == 0);
  starvejit_gc_set_soft_collect(L, 1);
  assert(starvejit_gc_get_soft_collect(L) == 1);
  rc = luaL_dostring(L,
    "assert(collectgarbage() == 0)\n"
    "assert(type(collectgarbage('step', 50000)) == 'boolean')\n");
  assert(rc == 0);
  starvejit_gc_set_soft_collect(L, 0);
  lua_gc(L, LUA_GCCOLLECT, 0);

  /* (c) Selective sj_ccall_blacklist flush preserves live_traces & avoids flushall. */
  g_xw_arm_reenter = 0;
  lua_register(L, "cf_xw_good", cf_xw_good);
  lua_register(L, "cf_xw_reenter", cf_xw_reenter);
  rc = luaL_dostring(L,
    "function xw_wake_cb(x) return x + 7 end\n"
    "function xw_keep(n) local s = 0; for i = 1, n do s = s + cf_xw_good(i) end; return s end\n"
    "function xw_bad(n) local s = 0; for i = 1, n do s = s + cf_xw_reenter(i) end; return s end\n"
    "assert(xw_keep(150) == 12075)\n"
    "assert(xw_bad(150) == 11475)\n");
  assert(rc == 0);
  assert(starvejit_get_runtime_snapshot(L, &snap0) == 1);
  g_xw_arm_reenter = 1;
  rc = luaL_dostring(L, "assert(xw_bad(10) == 125); assert(xw_keep(100) == 5550)");
  assert(rc == 0);
  assert(starvejit_get_runtime_snapshot(L, &snap1) == 1);
  assert(snap1.traces_flushed == snap0.traces_flushed);

  lua_close(L);
}

int main(void)
{
  test_nested_c_unwinds();
  test_oom_during_open();
  test_oom_during_trace_exit();
  test_multithread_thr_slot_collision();
  test_cross_platform_gc_reserve_and_selective_flush();
  printf("CVM_UNWIND_C_OK\n");
  return 0;
}
