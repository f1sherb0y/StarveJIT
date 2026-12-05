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

  lua_close(L);
  printf("DST_BINDINGS_OK\n");
  return 0;
}
