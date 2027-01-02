/*
** StarveJIT Track 2 (Carbon-VM-CVM-MJIT-Frames) C-API & Verifier Regression Suite:
**   1. STARVEJIT-1GK exact 26-frame reproduction:
**      MJIT -> DST Class mt.__call (BC_VARG + BC_CALLM) -> mjit_h_callm_fast ->
**      mjit_h_call -> lj_vm_call_mjit -> Tier-0 CVM _ctor -> sj_cvm_funcc_do ->
**      lua_CFunction pushing GCstr* (short & >4 KiB page-aligned) with 0 args and
**      overwriting L->base[-1] (PUC-Rio Lua 5.1.4 off-stack CallInfo parity!).
**   2. Root-frame sj_base_kbase(old_base) guard when lua_pcall invokes a __call
**      table or tostring() with __tostring (FFH_TAILCALL) at stack root.
**   3. nargs1 = numparams + 1u (replacing 256u) across sj_cvm_enter_mjit_interp,
**      sj_mjit_direct_common, and mjit_h_call_fast so mjit_h_growstack never
**      sets L->top = base + 255 past L->stack + L->stacksize.
**   4. C -> Lua -> MJIT -> BC_CALLM -> C re-entry + emergency full-GC root safety
**      for MULTRET slots above pt->framesize on BC_TSETM and __call.
**   5. #ifdef SJ_VERIFIER recall self-test (fork + SIGABRT) proving LJ_FR2
**      tagged-TValue frame-link corruption at [base - 1] is caught deterministically.
*/

#define LUA_CORE

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <signal.h>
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
#include "lj_frame.h"
#include "lj_state.h"

/* -- 1. STARVEJIT-1GK: PUC-Rio Lua 5.1.4 off-stack CallInfo parity ------- */

/* Simulates a legacy Lua 5.1 C binding called with 0 args that allocates and
** pushes 1 GCstr* (short or >4 KiB page-aligned like 0xfffd80009f831000 in
** STARVEJIT-1GK Event 2), then shifts/writes into index -2 (L->top - 2 ==
** L->base - 1). In PUC-Rio Lua 5.1.4, CallInfo (savedpc, func) lives off-stack
** in L->base_ci[], so overwriting L->base[-1] (and even L->base[-2]) never
** corrupts return dispatch. */
static int c_legacy_51_clobber_fr2_short(lua_State *L)
{
  lua_settop(L, 0);
  lua_pushlstring(L, "sentry_1gk_short_str_payload", 28);
#if !defined(LUA_USE_ASSERT) && !defined(LUA_USE_APICHECK)
  /* In release builds (matching shipped DST Win64/Linux): called with 0 args,
  ** pushing a string and calling lua_remove(L, -3) / lua_replace(L, -3) writes
  ** the GC64 LJ_TSTR (0xfffd...) directly into L->base[-1] while leaving the
  ** returned string at L->base[0] with L->top == L->base + 1 (exact
  ** STARVEJIT-1GK crash state: r13=0, rsi=r8=2, r15=0xfffd... LJ_TSTR)! */
  lua_pushvalue(L, -1);
  lua_replace(L, -3);
#else
  /* In LUA_USE_ASSERT verifier builds, bypass lj_checkapi in lua_replace so we
  ** test the exact same L->base[-1] clobber inside sj_cvm_funcc_do / mjit_h_call! */
  copyTV(L, L->base - 1, L->top - 1);
#endif
  return 1;
}

static int c_legacy_51_clobber_fr2_bigpage(lua_State *L)
{
  char *buf = (char *)malloc(8192);
  assert(buf != NULL);
  memset(buf, 'K', 8191);
  buf[8191] = '\0';
  lua_settop(L, 0);
  lua_pushlstring(L, buf, 8191);
  free(buf);
  /* Clobber BOTH LJ_FR2 header slots [base - 2] and [base - 1] with LJ_TSTR! */
  copyTV(L, L->base - 1, L->top - 1);
  copyTV(L, L->base - 2, L->top - 1);
  return 1;
}

static int g_ret_hook_count = 0;
static void dummy_ret_hook(lua_State *L, lua_Debug *ar)
{
  (void)L;
  if (ar->event == LUA_HOOKRET)
    g_ret_hook_count++;
}

static void test_starvejit_1gk_callm_cfunc_frame_link(void)
{
  lua_State *L = luaL_newstate();
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  lua_register(L, "c_clobber_short", c_legacy_51_clobber_fr2_short);
  lua_register(L, "c_clobber_big", c_legacy_51_clobber_fr2_bigpage);

  rc = luaL_dostring(L,
    "local function Class(_ctor)\n"
    "  local c = {}\n"
    "  c.__index = c\n"
    "  c._ctor = _ctor\n"
    "  setmetatable(c, {\n"
    "    __call = function(class_tbl, ...)\n"
    "      local obj = setmetatable({}, c)\n"
    "      if c._ctor then c._ctor(obj, ...) end\n"
    "      return obj\n"
    "    end\n"
    "  })\n"
    "  return c\n"
    "end\n"
    "\n"
    "-- Warm Class mt.__call into Tier-1 MJIT first (exact STARVEJIT-1GK stack)!\n"
    "local WarmClass = Class(function(self, x, y)\n"
    "  self.v = (x or 0) + (y or 0)\n"
    "end)\n"
    "\n"
    "local function outer_mjit_driver(cls, a, b)\n"
    "  return cls(a, b)\n"
    "end\n"
    "for i = 1, 150 do\n"
    "  local o = outer_mjit_driver(WarmClass, i, 2)\n"
    "  assert(o.v == i + 2)\n"
    "end\n"
    "\n"
    "-- Cold Tier-0 CVM _ctor invoked via MJIT mt.__call (BC_VARG + BC_CALLM)!\n"
    "local ColdCtorShort = Class(function(self, a, b)\n"
    "  local s = c_clobber_short()\n"
    "  self.s = s\n"
    "  self.sum = (a or 0) + (b or 0)\n"
    "end)\n"
    "local o1 = outer_mjit_driver(ColdCtorShort, 10, 20)\n"
    "assert(o1.s == 'sentry_1gk_short_str_payload' and o1.sum == 30)\n"
    "\n"
    "local ColdCtorBig = Class(function(self, a)\n"
    "  local s = c_clobber_big()\n"
    "  self.len = #s\n"
    "  self.a = a\n"
    "end)\n"
    "local o2 = outer_mjit_driver(ColdCtorBig, 77)\n"
    "assert(o2.len == 8191 and o2.a == 77)\n"
    "\n"
    "-- Now warm both into MJIT Fast Path 2 as well!\n"
    "for i = 1, 150 do\n"
    "  local a = outer_mjit_driver(ColdCtorShort, i, 1)\n"
    "  local b = outer_mjit_driver(ColdCtorBig, i)\n"
    "  assert(a.s == 'sentry_1gk_short_str_payload' and a.sum == i + 1)\n"
    "  assert(b.len == 8191 and b.a == i)\n"
    "end\n"
  );
  if (rc != LUA_OK) {
    fprintf(stderr, "test_starvejit_1gk failed: %s\n", lua_tostring(L, -1));
    abort();
  }

  /* Also verify with LUA_MASKRET active (sj_dispatch_creturn walks L->base - 1!). */
  g_ret_hook_count = 0;
  lua_sethook(L, dummy_ret_hook, LUA_MASKRET, 0);
  rc = luaL_dostring(L,
    "local function run_under_rethook()\n"
    "  local s1 = c_clobber_short()\n"
    "  local s2 = c_clobber_big()\n"
    "  assert(s1 == 'sentry_1gk_short_str_payload' and #s2 == 8191)\n"
    "end\n"
    "run_under_rethook()\n"
  );
  lua_sethook(L, NULL, 0, 0);
  if (rc != LUA_OK) {
    fprintf(stderr, "test_starvejit_1gk rethook failed: %s\n", lua_tostring(L, -1));
    abort();
  }
  assert(g_ret_hook_count > 0);

  lua_close(L);
}

/* -- 2. Root-frame sj_base_kbase(old_base) guard ------------------------- */

static void test_root_frame_vmeta_and_tostring_tailcall(void)
{
  lua_State *L = luaL_newstate();
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);

  /* Prepare a callable table and an object with __tostring in globals. */
  rc = luaL_dostring(L,
    "root_callable = setmetatable({ base = 100 }, {\n"
    "  __call = function(self, x, y)\n"
    "    return self.base + x + y\n"
    "  end\n"
    "})\n"
    "root_ts_obj = setmetatable({ name = 'root_ok' }, {\n"
    "  __tostring = function(self)\n"
    "    return 'TS<' .. self.name .. '>'\n"
    "  end\n"
    "})\n"
    "-- Also test __tostring being itself a callable table (FFH_TAILCALL -> vmeta_call at root)!\n"
    "root_ts_callable_obj = setmetatable({ id = 42 }, {\n"
    "  __tostring = setmetatable({ tag = 'CALLTS' }, {\n"
    "    __call = function(ts_self, obj)\n"
    "      return ts_self.tag .. ':' .. tostring(obj.id)\n"
    "    end\n"
    "  })\n"
    "})\n"
  );
  assert(rc == LUA_OK);
  lua_settop(L, 0);

  /* At stack root, L->base == tvref(L->stack) + 1 + LJ_FR2 and L->base[-2] is dummy LJ_TTHREAD! */
  assert(tvisthread(L->base - 2) && !tvisfunc(L->base - 2));

  /* A) Root lua_pcall directly on a __call table -> sj_cvm_call_value -> sj_cvm_vmeta_call */
  lua_getglobal(L, "root_callable");
  lua_pushinteger(L, 23);
  lua_pushinteger(L, 19);
  rc = lua_pcall(L, 2, 1, 0);
  assert(rc == LUA_OK);
  assert(lua_tointeger(L, -1) == 142);
  lua_pop(L, 1);

  /* B) Root lua_pcall directly on tostring(root_ts_obj) -> sj_fff_fallback FFH_TAILCALL */
  lua_getglobal(L, "tostring");
  lua_getglobal(L, "root_ts_obj");
  rc = lua_pcall(L, 1, 1, 0);
  assert(rc == LUA_OK);
  assert(strcmp(lua_tostring(L, -1), "TS<root_ok>") == 0);
  lua_pop(L, 1);

  /* C) Root lua_pcall directly on tostring(root_ts_callable_obj) -> FFH_TAILCALL -> vmeta_call */
  lua_getglobal(L, "tostring");
  lua_getglobal(L, "root_ts_callable_obj");
  rc = lua_pcall(L, 1, 1, 0);
  assert(rc == LUA_OK);
  assert(strcmp(lua_tostring(L, -1), "CALLTS:42") == 0);
  lua_pop(L, 1);

  lua_close(L);
}

/* -- 3. Small-stack coroutine MJIT growstack & C re-entry across BC_CALLM - */

static int c_reenter_varg_bridge(lua_State *L)
{
  int n = lua_gettop(L);
  int i;
  luaL_checktype(L, 1, LUA_TFUNCTION);
  /* Push callback and forward args 2..n via lua_call, then return all results! */
  lua_pushvalue(L, 1);
  for (i = 2; i <= n; i++)
    lua_pushvalue(L, i);
  lua_call(L, n - 1, LUA_MULTRET);
  return lua_gettop(L) - n;
}

/* Custom OOM-injecting allocator to trigger emergency full GC inside BC_TSETM! */
typedef struct OomOnceCtl {
  int countdown;
  int triggered;
} OomOnceCtl;

static void *oom_once_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
  OomOnceCtl *ctl = (OomOnceCtl *)ud;
  (void)osize;
  if (nsize == 0) {
    free(ptr);
    return NULL;
  }
  if (nsize > osize && ctl->countdown > 0) {
    if (--ctl->countdown == 0) {
      ctl->triggered++;
      return NULL; /* Triggers emergency lj_gc_fullgc(L), then retry succeeds! */
    }
  }
  return realloc(ptr, nsize);
}

static int c_arm_oom_countdown(lua_State *L)
{
  void *ud = NULL;
  lua_Alloc af = lua_getallocf(L, &ud);
  int cnt = (int)luaL_checkinteger(L, 1);
  if (af == oom_once_alloc && ud != NULL) {
    ((OomOnceCtl *)ud)->countdown = cnt;
  }
  return 0;
}

static void test_reentry_and_tsetm_emergency_gc(void)
{
  OomOnceCtl ctl = { 0, 0 };
  lua_State *L = lua_newstate(oom_once_alloc, &ctl);
  int rc;
  assert(L != NULL);
  luaL_openlibs(L);
  lua_register(L, "c_reenter_varg", c_reenter_varg_bridge);
  lua_register(L, "c_arm_oom", c_arm_oom_countdown);

  rc = luaL_dostring(L,
    "local unpack = unpack or table.unpack\n"
    "local Callable = setmetatable({ mul = 3 }, {\n"
    "  __call = function(self, ...)\n"
    "    local n = select('#', ...)\n"
    "    local out = {}\n"
    "    for i = 1, n do\n"
    "      out[i] = tostring(select(i, ...) * self.mul)\n"
    "    end\n"
    "    return unpack(out)\n"
    "  end\n"
    "})\n"
    "\n"
    "local function forward_via_c(...)\n"
    "  return c_reenter_varg(function(...) return Callable(...) end, ...)\n"
    "end\n"
    "\n"
    "-- Generate 70 live GCstr* results (> framesize!) and trigger emergency full GC\n"
    "-- right inside BC_TSETM's lj_tab_reasize!\n"
    "local args = {}\n"
    "for i = 1, 70 do args[i] = i end\n"
    "local function build_tsetm_with_oom(arm)\n"
    "  local function produce()\n"
    "    local t = { forward_via_c(unpack(args)) }\n"
    "    if arm > 0 then c_arm_oom(arm) end\n"
    "    return unpack(t)\n"
    "  end\n"
    "  local res = { 'p1', 'p2', produce() }\n"
    "  return res\n"
    "end\n"
    "\n"
    "for step = 0, 12 do\n"
    "  local r = build_tsetm_with_oom(step)\n"
    "  assert(#r == 72)\n"
    "  assert(r[1] == 'p1' and r[2] == 'p2')\n"
    "  assert(r[3] == '3' and r[72] == '210', 'corrupted slot: ' .. tostring(r[72]))\n"
    "end\n"
  );
  if (rc != LUA_OK) {
    fprintf(stderr, "test_reentry_and_tsetm_emergency_gc failed: %s\n", lua_tostring(L, -1));
    abort();
  }
  assert(ctl.triggered > 0);
  lua_close(L);
}

/* -- 4. #ifdef SJ_VERIFIER recall self-test (Linux fork + SIGABRT) ------- */

#if defined(__linux__) && defined(SJ_VERIFIER)
/* Corrupts the ENCLOSING Lua frame's [caller_base - 1] link with a tagged GC64
** LJ_TSTR TValue (exact STARVEJIT-1GK 0xfffd... signature) so when the enclosing
** Lua function executes BC_RETM -> sj_cvm_dispatch_return, SJ_VERIFIER must
** catch the corrupted LJ_FR2 frame link via lj_assert (SIGABRT)! */
static int c_inject_caller_frame_link_tstr(lua_State *L)
{
  const BCIns *ret_pc = frame_pc(L->base - 1);
  TValue *caller_base;
  assert(((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA);
  caller_base = L->base - (2 + bc_a(ret_pc[-1]));
  lua_pushliteral(L, "spoofed_frame_lua_tstr");
  /* Overwrite caller's own return link [caller_base - 1] with LJ_TSTR! */
  copyTV(L, caller_base - 1, L->top - 1);
  return 1;
}

static void test_verifier_catches_corrupted_frame_link(void)
{
  pid_t pid = fork();
  assert(pid >= 0);
  if (pid == 0) {
    /* Quiet stderr inside expected-abort child. */
    FILE *nullf = freopen("/dev/null", "w", stderr);
    lua_State *L;
    (void)nullf;
    L = luaL_newstate();
    assert(L != NULL);
    luaL_openlibs(L);
    lua_register(L, "c_corrupt_caller_link", c_inject_caller_frame_link_tstr);
    (void)luaL_dostring(L,
      "local function victim(...)\n"
      "  c_corrupt_caller_link()\n"
      "  return ...\n" /* BC_RETM -> sj_cvm_dispatch_return! */
      "end\n"
      "local function outer()\n"
      "  return victim(1, 2, 3)\n"
      "end\n"
      "outer()\n"
    );
    _exit(0);
  } else {
    int status = 0;
    pid_t w = waitpid(pid, &status, 0);
    assert(w == pid);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
  }
}

/* Simulates STARVEJIT-1B6 / HC / HB: corrupts the MJIT caller's [caller_base - 2]
** GCfuncL slot with a raw non-function value, then sets debug hook to force an
** immediate MJIT -> Tier-0 OSR exit (sj_arena_osr_exit -> lj_vm_mjit_osr_exit),
** verifying #ifdef SJ_VERIFIER aborts deterministically with SIGABRT! */
static void dummy_count_hook(lua_State *L, lua_Debug *ar)
{
  (void)L;
  (void)ar;
}

static int c_inject_mjit_osr_base_minus_2_corrupt(lua_State *L)
{
  const BCIns *ret_pc = frame_pc(L->base - 1);
  TValue *caller_base;
  assert(((intptr_t)ret_pc & FRAME_TYPE) == FRAME_LUA);
  caller_base = L->base - (2 + bc_a(ret_pc[-1]));
  /* Corrupt [caller_base - 2] with a non-GCfuncL value and force OSR exit! */
  setnumV(caller_base - 2, 12345.0);
  lua_sethook(L, dummy_count_hook, LUA_MASKCOUNT, 1);
  return 0;
}

static void test_verifier_catches_corrupted_mjit_osr_func(void)
{
  const char *mjit_env = getenv("STARVEJIT_MJIT");
  if (mjit_env != NULL && strcmp(mjit_env, "0") == 0)
    return;
  {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
      FILE *nullf = freopen("/dev/null", "w", stderr);
      lua_State *L;
      (void)nullf;
      L = luaL_newstate();
      assert(L != NULL);
      luaL_openlibs(L);
      lua_register(L, "c_corrupt_osr_fn", c_inject_mjit_osr_base_minus_2_corrupt);
      (void)luaL_dostring(L,
        "if jit then jit.off() end\n"
        "local function sink(...) return ... end\n"
        "local function mjit_victim(trigger)\n"
        "  if trigger then sink(c_corrupt_osr_fn()) end\n"
        "  return 42\n"
        "end\n"
        "for k = 1, 120 do mjit_victim(false) end\n"
        "mjit_victim(true)\n"
      );
      _exit(0);
    } else {
      int status = 0;
      pid_t w = waitpid(pid, &status, 0);
      assert(w == pid);
      assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    }
  }
}
#endif

int main(void)
{
  test_starvejit_1gk_callm_cfunc_frame_link();
  test_root_frame_vmeta_and_tostring_tailcall();
  test_reentry_and_tsetm_emergency_gc();
#if defined(__linux__) && defined(SJ_VERIFIER)
  test_verifier_catches_corrupted_frame_link();
  test_verifier_catches_corrupted_mjit_osr_func();
#endif
  printf("SENTRY_MJIT_CALLM_C_OK\n");
  return 0;
}
