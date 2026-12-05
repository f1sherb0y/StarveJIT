/*
** StarveJIT PR-7 DST Bindings & Sandboxing Test Suite
*/

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "luajit.h"
#include "sj_dst_bindings.h"

typedef struct CrashRecord {
  int called;
  char err[256];
  char tb[2048];
} CrashRecord;

/* Mock Klei engine error-flag state (mirrors DST's lua_geterror/lua_seterror
   + luaD_pcall/luaB_pcall/luaB_xpcall contract tested by crash.py). */
static char g_mock_errbuf[4096];
static const char *g_mock_errptr = NULL;

static int mock_pcall_checked(lua_State *L, int nargs, int nresults, int errfunc)
{
  int rc = lua_pcall(L, nargs, nresults, errfunc);
  if (rc == 0 && g_mock_errptr != NULL)
    rc = LUA_ERRRUN;
  /* Debug inspection must not mutate non-string stack slots (e.g. numbers). */
  if (rc != 0) {
    const char *msg = (lua_gettop(L) > 0 && lua_type(L, -1) == LUA_TSTRING)
                        ? lua_tostring(L, -1) : NULL;
    (void)msg;
  }
  return rc;
}

static int mock_lua_pcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 1);
  status = mock_pcall_checked(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
  lua_pushboolean(L, (status == 0));
  lua_insert(L, 1);
  return lua_gettop(L);
}

static int mock_lua_xpcall(lua_State *L)
{
  int status;
  luaL_checkany(L, 2);
  lua_settop(L, 2);
  lua_insert(L, 1);
  status = mock_pcall_checked(L, 0, LUA_MULTRET, 1);
  lua_pushboolean(L, (status == 0));
  lua_replace(L, 1);
  return lua_gettop(L);
}

static int mock_db_errorfb(lua_State *L)
{
  int arg = 0;
  lua_State *L1 = L;
  if (lua_type(L, 1) == LUA_TTHREAD) {
    L1 = lua_tothread(L, 1);
    arg = 1;
  }
  int level = (L1 == L) ? 1 : 0;
  if (lua_isnumber(L, arg + 2)) {
    level = (int)lua_tointeger(L, arg + 2);
    lua_pop(L, 1);
  }
  if (lua_gettop(L) == arg) {
    lua_pushliteral(L, "");
  } else if (!lua_isstring(L, arg + 1)) {
    return 1;
  } else {
    lua_pushliteral(L, "\n");
  }
  lua_pushliteral(L, "LUA ERROR stack traceback:");
  lua_Debug ar;
  int firstpart = 1;
  while (lua_getstack(L1, level++, &ar)) {
    if (level > 12 && firstpart) {
      if (!lua_getstack(L1, level + 10, &ar)) {
        level--;
      } else {
        lua_pushliteral(L, "\n\t...");
        while (lua_getstack(L1, level + 10, &ar)) level++;
      }
      firstpart = 0;
      continue;
    }
    lua_pushliteral(L, "\n        ");
    lua_getinfo(L1, "Snl", &ar);
    lua_pushfstring(L, "%s", ar.source[0] == '@' ? ar.source + 1 : ar.source);
    if (ar.currentline > 0) lua_pushfstring(L, "(%d,1)", ar.currentline);
    if (*ar.namewhat != '\0') lua_pushfstring(L, " in function '%s'", ar.name);
    else if (*ar.what == 'm') lua_pushliteral(L, " in main chunk");
    else if (*ar.what == 'C' || *ar.what == 't') lua_pushliteral(L, " ?");
    lua_concat(L, lua_gettop(L) - arg);
  }
  lua_concat(L, lua_gettop(L) - arg);
  if (g_mock_errptr == NULL) {
    const char *s = (lua_type(L, -1) == LUA_TSTRING)
                      ? lua_tostring(L, -1) : "(traceback did not produce a string)";
    snprintf(g_mock_errbuf, sizeof(g_mock_errbuf), "%s", s);
    g_mock_errptr = g_mock_errbuf;
  }
  return 1;
}

static int mock_reset_error(lua_State *L)
{
  (void)L;
  g_mock_errptr = NULL;
  return 0;
}

static int mock_has_error(lua_State *L)
{
  lua_pushboolean(L, g_mock_errptr != NULL);
  return 1;
}

static void test_crash_cb(lua_State *L, const char *err_msg,
                          const char *traceback, void *ud)
{
  CrashRecord *rec = (CrashRecord *)ud;
  (void)L;
  rec->called++;
  snprintf(rec->err, sizeof(rec->err), "%s", err_msg ? err_msg : "");
  snprintf(rec->tb, sizeof(rec->tb), "%s", traceback ? traceback : "");
}

int main(int argc, char **argv)
{
  const char *data_root;
  const char *mods_root;
  lua_State *L;
  StarveJITDSTConfig cfg;
  CrashRecord crash;
  int rc;

  if (argc < 3) {
    fprintf(stderr, "Usage: %s <data_root> <mods_root>\n", argv[0]);
    return 2;
  }
  data_root = argv[1];
  mods_root = argv[2];

  L = luaL_newstate();
  assert(L != NULL);
  luaL_openlibs(L);

  memset(&crash, 0, sizeof(crash));
  memset(&cfg, 0, sizeof(cfg));
  cfg.data_root = data_root;
  cfg.mods_root = mods_root;
  cfg.sandbox_io_os = 1;
  cfg.crash_handler = test_crash_cb;
  cfg.crash_userdata = &crash;
  assert(starvejit_dst_open(L, &cfg) == 0);

  /* 1. Verify kleiloadlua (source + .luac + chunkname + missing + syntax err),
        kleifileexists, kleiregistermods, sandboxed io.open, restricted os.* */
  const char *lua_tests =
    "assert(kleifileexists('scripts/hello.lua') == true)\n"
    "assert(kleifileexists('scripts\\\\hello.lua') == true)\n"
    "assert(kleifileexists('scripts/nonexistent.lua') == false)\n"
    "assert(kleifileexists('../mods/testmod/modmain.lua') == true)\n"
    "assert(kleifileexists('/etc/passwd') == false)\n"
    "assert(kleifileexists('../outside.lua') == false)\n"
    "\n"
    "-- kleiloadlua on source .lua with chunkname override\n"
    "local fn1 = kleiloadlua('scripts/hello.lua', nil, 'scripts/custom_name.lua')\n"
    "assert(type(fn1) == 'function')\n"
    "assert(debug.getinfo(fn1, 'S').source == '@scripts/custom_name.lua')\n"
    "assert(fn1(20) == 62)\n"
    "\n"
    "-- kleiloadlua on compiled \\x1bLuaQ .luac modmain\n"
    "local fn2 = kleiloadlua('../mods/testmod/modmain.lua', 'testmod', 'mods/testmod/modmain.lua')\n"
    "assert(type(fn2) == 'function', 'expected function, got ' .. tostring(fn2))\n"
    "assert(debug.getinfo(fn2, 'S').source == '@mods/testmod/modmain.lua')\n"
    "assert(fn2(10, nil, 32) == 42)\n"
    "\n"
    "-- kleiloadlua missing file -> nil; syntax error -> string\n"
    "assert(kleiloadlua('scripts/does_not_exist.lua') == nil)\n"
    "local bad = kleiloadlua('scripts/bad_syntax.lua')\n"
    "assert(type(bad) == 'string')\n"
    "\n"
    "-- kleiregistermods\n"
    "kleiregistermods({ { modname = 'testmod' } })\n"
    "\n"
    "-- Sandboxed io.open (matching live DST error semantics)\n"
    "local ok_abs, err_abs = pcall(io.open, '/etc/passwd', 'r')\n"
    "assert(not ok_abs and tostring(err_abs):find('invalid filepath', 1, true))\n"
    "local ok_trav, err_trav = pcall(io.open, '../etc/passwd', 'r')\n"
    "assert(not ok_trav and tostring(err_trav):find('invalid filepath', 1, true))\n"
    "local ok_wbad, err_wbad = pcall(io.open, 'scripts/evil.txt', 'w')\n"
    "assert(not ok_wbad and tostring(err_wbad):find('invalid filepath', 1, true))\n"
    "\n"
    "-- Allowed read in data_root & allowed write in unsafedata/\n"
    "local rf = assert(io.open('scripts/hello.lua', 'r'))\n"
    "local content = rf:read('*a'); rf:close()\n"
    "assert(#content > 0)\n"
    "local wf = assert(io.open('unsafedata/test_out.txt', 'w'))\n"
    "wf:write('starvejit_ok'); wf:close()\n"
    "local wf2 = assert(io.open('unsafedata/test_out.txt', 'r'))\n"
    "assert(wf2:read('*a') == 'starvejit_ok'); wf2:close()\n"
    "\n"
    "-- Restricted io/os surface matching official DST\n"
    "assert(io.popen == nil and io.tmpfile == nil)\n"
    "assert(os.execute == nil and os.remove == nil and os.rename == nil and os.getenv == nil)\n"
    "assert(type(os.clock) == 'function' and type(os.time) == 'function' and type(os.date) == 'function')\n"
    "\n"
    "-- Stealth check\n"
    "assert(_G.jit == nil and _G.ffi == nil and package.loaded.jit == nil)\n"
    "assert(type(starvejit) == 'table')\n";

  rc = luaL_loadstring(L, lua_tests);
  if (rc != 0) {
    fprintf(stderr, "load failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  rc = starvejit_dst_pcall(L, 0, 0);
  if (rc != 0) {
    fprintf(stderr, "test script failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  assert(crash.called == 0);

  /* 2. Verify registered mods retrieval */
  starvejit_dst_get_registered_mods(L);
  assert(lua_istable(L, -1));
  lua_rawgeti(L, -1, 1);
  lua_getfield(L, -1, "modname");
  assert(strcmp(lua_tostring(L, -1), "testmod") == 0);
  lua_pop(L, 3);

  /* 3. Verify Klei checkboolean / optboolean helpers */
  lua_pushboolean(L, 1);
  assert(starvejit_dst_checkboolean(L, -1) == 1);
  assert(starvejit_dst_optboolean(L, -1, 0) == 1);
  lua_pop(L, 1);
  lua_pushnil(L);
  assert(starvejit_dst_optboolean(L, -1, 1) == 1);
  lua_pop(L, 1);

  /* 4. Verify crash-reporter debug.traceback integration (including tail call!) */
  const char *crash_lua =
    "local function boom() error('DST_CRASH_MARKER') end\n"
    "local function middle() return boom() end\n"
    "local function top() middle() end\n"
    "top()\n";
  assert(luaL_loadbuffer(L, crash_lua, strlen(crash_lua), "@crash_test.lua") == 0);
  rc = starvejit_dst_pcall(L, 0, 0);
  assert(rc != 0);
  assert(crash.called == 1);
  assert(strstr(crash.err, "DST_CRASH_MARKER") != NULL);
  assert(strstr(crash.tb, "stack traceback:") != NULL);
  assert(strstr(crash.tb, "(tail call)") != NULL);
  assert(strstr(crash.tb, "crash_test.lua") != NULL);
  lua_pop(L, 1);

  /* 5. Verify Klei debug.traceback error-flag & Lua 5.1 pcall/xpcall parity */
  lua_getglobal(L, "debug");
  lua_pushcfunction(L, mock_db_errorfb);
  lua_setfield(L, -2, "traceback");
  lua_pop(L, 1);
  lua_pushcfunction(L, mock_lua_pcall);
  lua_setglobal(L, "pcall");
  lua_pushcfunction(L, mock_lua_xpcall);
  lua_setglobal(L, "xpcall");
  lua_pushcfunction(L, mock_reset_error);
  lua_setglobal(L, "__mock_reset_err");
  lua_pushcfunction(L, mock_has_error);
  lua_setglobal(L, "__mock_has_err");

  const char *error_flag_tests =
    "-- Non-string error(42, 0) must preserve numeric type\n"
    "local ok_n, val_n = pcall(function() error(42, 0) end)\n"
    "assert(ok_n == false and type(val_n) == 'number' and val_n == 42)\n"
    "assert(__mock_has_err() == false)\n"
    "\n"
    "-- Non-string debug.traceback returns object unchanged without flagging error\n"
    "local tbl = { k = 1 }\n"
    "assert(debug.traceback(tbl) == tbl and __mock_has_err() == false)\n"
    "assert(debug.traceback(nil) == nil and __mock_has_err() == false)\n"
    "assert(debug.traceback(false) == false and __mock_has_err() == false)\n"
    "\n"
    "-- Unwinding Lua error thrown inside C debug.traceback('a', {}) does not flag error\n"
    "local ok_u, err_u = pcall(debug.traceback, 'a', {})\n"
    "assert(ok_u == false and tostring(err_u):find('concatenate', 1, true))\n"
    "assert(__mock_has_err() == false)\n"
    "\n"
    "-- Large multret (50 values) through C pcall & xpcall\n"
    "local big = {}\n"
    "for i = 1, 50 do big[i] = i end\n"
    "local r1 = { pcall(unpack, big) }\n"
    "assert(r1[1] == true and #r1 == 51 and r1[51] == 50)\n"
    "local r2 = { xpcall(function() return unpack(big) end, function(e) return e end) }\n"
    "assert(r2[1] == true and #r2 == 51 and r2[51] == 50)\n"
    "\n"
    "-- Lua 5.1 xpcall semantics: nil errfunc succeeds on ok, 'error in error handling' on err\n"
    "local ok_x1, v_x1 = xpcall(function() return 'ok' end, nil)\n"
    "assert(ok_x1 == true and v_x1 == 'ok')\n"
    "local ok_x2, v_x2 = xpcall(function() error('boom') end, nil)\n"
    "assert(ok_x2 == false and v_x2 == 'error in error handling')\n"
    "local ok_x3, v_x3 = xpcall(function(a) return a end, function(e) return e end, 99)\n"
    "assert(ok_x3 == true and v_x3 == nil)\n"
    "\n"
    "-- Caught debug.traceback flags engine error without invoking xpcall errhandler\n"
    "local eh_ran = false\n"
    "local ok_tb, val_tb = xpcall(function() return debug.traceback('caught_err') end,\n"
    "                             function(e) eh_ran = true; return 'MOD:' .. tostring(e) end)\n"
    "assert(ok_tb == false and eh_ran == false and __mock_has_err() == true)\n"
    "assert(tostring(val_tb):find('LUA ERROR stack traceback:', 1, true))\n"
    "__mock_reset_err()\n"
    "\n"
    "-- Returning number after debug.traceback preserves number type\n"
    "local ok_rn, val_rn = pcall(function() debug.traceback('num_after_tb'); return 99 end)\n"
    "assert(ok_rn == false and type(val_rn) == 'number' and val_rn == 99 and __mock_has_err() == true)\n"
    "__mock_reset_err()\n"
    "\n"
    "-- Deep 30-frame stack with tail calls triggers ellipsis cleanly\n"
    "local function deep(n)\n"
    "  if n <= 0 then return debug.traceback('deep_marker') end\n"
    "  local r = deep(n - 1)\n"
    "  return r\n"
    "end\n"
    "local ok_d, val_d = pcall(deep, 30)\n"
    "assert(ok_d == false and __mock_has_err() == true)\n"
    "assert(tostring(val_d):find('...', 1, true) and tostring(val_d):find('deep_marker', 1, true))\n"
    "__mock_reset_err()\n";

  assert(luaL_loadbuffer(L, error_flag_tests, strlen(error_flag_tests), "@error_flag_tests.lua") == 0);
  rc = mock_pcall_checked(L, 0, 0, 0);
  if (rc != 0) {
    fprintf(stderr, "error_flag_tests failed: %s\n", lua_tostring(L, -1));
    return 1;
  }
  assert(g_mock_errptr == NULL);

  lua_close(L);
  printf("DST_BINDINGS_OK\n");
  return 0;
}
