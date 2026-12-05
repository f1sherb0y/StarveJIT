/*
** StarveJIT C-API ABI & Embedding Verification Test (PR-7 / VER-1)
** Tests drop-in Lua 5.1 C API compatibility against libstarvejit.a / libstarvejit.so.
*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

typedef struct DumpAcc {
  char *buf;
  size_t len;
  size_t cap;
} DumpAcc;

static int dump_writer(lua_State *L, const void *p, size_t sz, void *ud)
{
  DumpAcc *a = (DumpAcc *)ud;
  (void)L;
  if (a->len + sz > a->cap) {
    size_t ncap = a->cap ? a->cap * 2 : 256;
    while (ncap < a->len + sz) ncap *= 2;
    a->buf = (char *)realloc(a->buf, ncap);
    a->cap = ncap;
  }
  memcpy(a->buf + a->len, p, sz);
  a->len += sz;
  return 0;
}

static int c_add(lua_State *L)
{
  lua_Number a = luaL_checknumber(L, 1);
  lua_Number b = luaL_checknumber(L, 2);
  lua_pushnumber(L, a + b);
  return 1;
}

int main(int argc, char **argv)
{
  lua_State *L = luaL_newstate();
  DumpAcc acc;
  assert(L != NULL);
  luaL_openlibs(L);

  /* 1. Verify FR-4 stealth from C API. */
  lua_getglobal(L, "jit");
  assert(lua_isnil(L, -1));
  lua_pop(L, 1);

  lua_getglobal(L, "ffi");
  assert(lua_isnil(L, -1));
  lua_pop(L, 1);

  lua_getglobal(L, "starvejit");
  assert(lua_istable(L, -1));
  lua_pop(L, 1);

  /* 2. Register C function and call via luaL_loadstring + lua_pcall. */
  lua_pushcfunction(L, c_add);
  lua_setglobal(L, "c_add");
  assert(luaL_loadstring(L, "return c_add(19, 23)") == 0);
  assert(lua_pcall(L, 0, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 42.0);
  lua_pop(L, 1);

  /* 3. Verify lua_dump() emits standard \x1bLuaQ and reloads via luaL_loadbuffer(). */
  assert(luaL_loadstring(L, "local a, b = ...; return a * 10 + b") == 0);
  memset(&acc, 0, sizeof(acc));
  assert(lua_dump(L, dump_writer, &acc) == 0);
  assert(acc.len >= 12 && memcmp(acc.buf, "\x1bLuaQ", 5) == 0);
  lua_pop(L, 1);

  assert(luaL_loadbuffer(L, acc.buf, acc.len, "=dumped") == 0);
  lua_pushnumber(L, 7);
  lua_pushnumber(L, 5);
  assert(lua_pcall(L, 2, 1, 0) == 0);
  assert(lua_tonumber(L, -1) == 75.0);
  lua_pop(L, 1);
  free(acc.buf);

  /* 4. If a .luac path was passed on argv[1], load & run it via luaL_loadfile(). */
  if (argc > 1) {
    assert(luaL_loadfile(L, argv[1]) == 0);
    assert(lua_pcall(L, 0, 1, 0) == 0);
    assert(lua_tonumber(L, -1) == 55.0);
    lua_pop(L, 1);
  }

  lua_close(L);
  printf("C_API_EMBED_OK\n");
  return 0;
}
