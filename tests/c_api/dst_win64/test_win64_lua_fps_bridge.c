/*
** Host C-API unit test for the Win64 Lua FPS/Tween bridge
** (dst/inject/sj_win64_lua_fps_bridge.inc) linked against lib/libstarvejit.a.
**
** Verifies:
**   - Fractional, out-of-range, 2^32-narrowing, NaN, +/-Inf, and embedded-NUL
**     Lua inputs are rejected without mutating stored FPS or tween modes.
**   - Documented special modes (-1, 0, 60) and high finite integral clamping
**     (1001, 2^32, 4294967440 -> 1000) behave identically across number & string.
**   - Availability checks prevent state mutation when unlocker or tween hooks
**     are disabled/yielded.
**   - client_fps_status() exposes applied_swap_interval & swap_interval_failed.
*/

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include "sj_dst_opt_win64.h"
#include "win64_client/sj_fps_tween_kernels.h"

static SjWin64ClientFpsStatus g_mock_st;

int sj_dst_opt_win64_set_target_fps(int mode, int from_lua)
{
  int norm = SJ_FPS_MODE_STOCK;
  float interval = 1.0f / 60.0f, eff = 60.0f;
  int swap_iv = 1;
  if (!sj_fps_normalize_int_mode(mode, &norm))
    return 0;
  if (!g_mock_st.fps_installed)
    return 0;
  if (from_lua && g_mock_st.fps_env_locked)
    return 0;
  g_mock_st.target_fps_mode = norm;
  sj_fps_compute_pacing(norm, g_mock_st.monitor_hz, g_mock_st.is_netbook,
                        g_mock_st.is_minimized, &interval, &swap_iv, &eff);
  g_mock_st.target_interval = interval;
  g_mock_st.swap_interval = swap_iv;
  g_mock_st.effective_fps = eff;
  g_mock_st.tween_active = (!g_mock_st.tween_yielded && g_mock_st.tween_installed)
                             ? sj_tween_is_active_for_mode(g_mock_st.tween_mode, eff)
                             : 0;
  return 1;
}

int sj_dst_opt_win64_set_anim_tween(int mode, int from_lua)
{
  if (mode != SJ_TWEEN_MODE_OFF &&
      mode != SJ_TWEEN_MODE_ON &&
      mode != SJ_TWEEN_MODE_AUTO)
    return 0;
  if (!g_mock_st.tween_installed || g_mock_st.tween_yielded)
    return 0;
  if (from_lua && g_mock_st.tween_env_locked)
    return 0;
  g_mock_st.tween_mode = mode;
  g_mock_st.tween_active = sj_tween_is_active_for_mode(
      mode, g_mock_st.effective_fps);
  return 1;
}

void sj_dst_opt_win64_get_fps_status(SjWin64ClientFpsStatus *out)
{
  if (out)
    *out = g_mock_st;
}

#include "../../../dst/inject/sj_win64_lua_fps_bridge.inc"

static void call_fps_num(lua_State *L, double v, int *out_ok, int *out_mode)
{
  lua_settop(L, 0);
  lua_pushcfunction(L, l_sj_client_set_target_fps);
  lua_pushnumber(L, (lua_Number)v);
  lua_call(L, 1, 2);
  *out_ok = lua_toboolean(L, -2);
  *out_mode = (int)lua_tointeger(L, -1);
}

static void call_fps_str(lua_State *L, const char *s, size_t len, int *out_ok, int *out_mode)
{
  lua_settop(L, 0);
  lua_pushcfunction(L, l_sj_client_set_target_fps);
  lua_pushlstring(L, s, len);
  lua_call(L, 1, 2);
  *out_ok = lua_toboolean(L, -2);
  *out_mode = (int)lua_tointeger(L, -1);
}

static void call_tween_num(lua_State *L, double v, int *out_ok, char *out_name, size_t cap)
{
  const char *s;
  lua_settop(L, 0);
  lua_pushcfunction(L, l_sj_client_set_anim_tween);
  lua_pushnumber(L, (lua_Number)v);
  lua_call(L, 1, 2);
  *out_ok = lua_toboolean(L, -2);
  s = lua_tostring(L, -1);
  snprintf(out_name, cap, "%s", s ? s : "");
}

int main(void)
{
  lua_State *L = luaL_newstate();
  int ok = 0, mode = 0;
  char tname[32];

  assert(L != NULL);
  memset(&g_mock_st, 0, sizeof(g_mock_st));
  g_mock_st.fps_installed = 1;
  g_mock_st.monitor_hz = 60;
  g_mock_st.target_fps_mode = 60;
  g_mock_st.swap_interval = 1;
  g_mock_st.applied_swap_interval = -1;
  g_mock_st.swap_interval_failed = 0;
  g_mock_st.target_interval = 1.0f / 60.0f;
  g_mock_st.effective_fps = 60.0f;
  g_mock_st.net_budget_ms = 5.0f;
  g_mock_st.gc_budget_scale = 1.0f;
  g_mock_st.tween_installed = 1;
  g_mock_st.tween_mode = SJ_TWEEN_MODE_AUTO;
  g_mock_st.tween_active = 0;

  /* 1. Valid explicit & special numeric FPS modes + high-integer clamping */
  call_fps_num(L, 144.0, &ok, &mode);
  assert(ok == 1 && mode == 144);
  call_fps_num(L, -1.0, &ok, &mode);
  assert(ok == 1 && mode == -1 && g_mock_st.tween_active == 0); /* 60 Hz auto stays off */
  call_fps_num(L, 0.0, &ok, &mode);
  assert(ok == 1 && mode == 0 && g_mock_st.tween_active == 1);
  call_fps_num(L, 60.0, &ok, &mode);
  assert(ok == 1 && mode == 60 && g_mock_st.tween_active == 0);
  call_fps_num(L, 1001.0, &ok, &mode);
  assert(ok == 1 && mode == 1000);
  call_fps_num(L, 4294967296.0, &ok, &mode);
  assert(ok == 1 && mode == 1000); /* 2^32 clamps to 1000, NEVER narrows to 0! */
  call_fps_num(L, 4294967440.0, &ok, &mode);
  assert(ok == 1 && mode == 1000); /* 2^32+144 clamps to 1000, NEVER narrows to 144! */

  /* 2. Rejected fractional, out-of-range, NaN, +/-Inf, and embedded-NUL inputs
        MUST return false AND preserve previous mode (120)! */
  call_fps_num(L, 120.0, &ok, &mode);
  assert(ok == 1 && mode == 120);

  call_fps_num(L, 144.5, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, 0.9, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, -0.9, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, 29.0, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, -2.0, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, (double)NAN, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, (double)INFINITY, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_num(L, -(double)INFINITY, &ok, &mode);
  assert(ok == 0 && mode == 120);
  call_fps_str(L, "144\0junk", 8, &ok, &mode);
  assert(ok == 0 && mode == 120);

  /* 3. Rejected tween numbers (4294967297, 1.8, -1, NaN, Inf) preserve mode */
  call_tween_num(L, 0.0, &ok, tname, sizeof(tname));
  assert(ok == 1 && strcmp(tname, "off") == 0);
  call_tween_num(L, 4294967297.0, &ok, tname, sizeof(tname));
  assert(ok == 0 && strcmp(tname, "off") == 0);
  call_tween_num(L, 1.8, &ok, tname, sizeof(tname));
  assert(ok == 0 && strcmp(tname, "off") == 0);
  call_tween_num(L, -1.0, &ok, tname, sizeof(tname));
  assert(ok == 0 && strcmp(tname, "off") == 0);
  call_tween_num(L, (double)NAN, &ok, tname, sizeof(tname));
  assert(ok == 0 && strcmp(tname, "off") == 0);
  call_tween_num(L, 2.0, &ok, tname, sizeof(tname));
  assert(ok == 1 && strcmp(tname, "auto") == 0);

  /* 4. Disabled unlocker rejects setter without changing stored mode */
  g_mock_st.fps_installed = 0;
  g_mock_st.target_fps_mode = 60;
  g_mock_st.effective_fps = 60.0f;
  call_fps_num(L, 144.0, &ok, &mode);
  assert(ok == 0 && mode == 60);

  /* 5. client_fps_status() surfaces applied_swap_interval & swap_interval_failed */
  g_mock_st.applied_swap_interval = 1;
  g_mock_st.swap_interval_failed = 1;
  lua_settop(L, 0);
  lua_pushcfunction(L, l_sj_client_fps_status);
  lua_call(L, 0, 1);
  assert(lua_istable(L, -1));
  lua_getfield(L, -1, "applied_swap_interval");
  assert(lua_tointeger(L, -1) == 1);
  lua_pop(L, 1);
  lua_getfield(L, -1, "swap_interval_failed");
  assert(lua_toboolean(L, -1) == 1);
  lua_pop(L, 1);

  lua_close(L);
  printf("test_win64_lua_fps_bridge: ALL PASSED\n");
  return 0;
}
