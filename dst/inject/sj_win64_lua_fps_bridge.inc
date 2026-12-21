/*
** Shared Lua C-API Bridge for Win64/Proton Client FPS & Animation Tweening
** (included by dst/inject/sj_dst_inject_win64.c and host C-API unit tests).
*/

static const char *sj_tween_mode_name(int mode)
{
  if (mode == 0) return "off";
  if (mode == 1) return "on";
  return "auto";
}

static int l_sj_client_set_target_fps(lua_State *L)
{
  int mode = SJ_FPS_MODE_STOCK;
  int ok = 0;
  SjWin64ClientFpsStatus st;

  if (lua_type(L, 1) == LUA_TNUMBER) {
    if (sj_fps_parse_number((double)lua_tonumber(L, 1), &mode))
      ok = sj_dst_opt_win64_set_target_fps(mode, 1);
  } else if (lua_type(L, 1) == LUA_TSTRING) {
    size_t len = 0;
    const char *s = lua_tolstring(L, 1, &len);
    if (s && strlen(s) == len && sj_fps_parse_mode(s, &mode))
      ok = sj_dst_opt_win64_set_target_fps(mode, 1);
  }
  sj_dst_opt_win64_get_fps_status(&st);
  lua_pushboolean(L, ok);
  lua_pushinteger(L, (lua_Integer)st.target_fps_mode);
  return 2;
}

static int l_sj_client_set_anim_tween(lua_State *L)
{
  int mode = -1;
  int parsed = 0;
  int ok = 0;
  SjWin64ClientFpsStatus st;

  if (lua_type(L, 1) == LUA_TBOOLEAN) {
    mode = lua_toboolean(L, 1) ? SJ_TWEEN_MODE_ON : SJ_TWEEN_MODE_OFF;
    parsed = 1;
  } else if (lua_type(L, 1) == LUA_TNUMBER) {
    parsed = sj_tween_parse_number((double)lua_tonumber(L, 1), &mode);
  } else if (lua_type(L, 1) == LUA_TSTRING) {
    size_t len = 0;
    const char *s = lua_tolstring(L, 1, &len);
    if (s && strlen(s) == len)
      parsed = sj_tween_parse_mode(s, &mode);
  }
  if (parsed)
    ok = sj_dst_opt_win64_set_anim_tween(mode, 1);
  sj_dst_opt_win64_get_fps_status(&st);
  lua_pushboolean(L, ok);
  lua_pushstring(L, sj_tween_mode_name(st.tween_mode));
  return 2;
}

static int l_sj_client_fps_status(lua_State *L)
{
  SjWin64ClientFpsStatus st;
  sj_dst_opt_win64_get_fps_status(&st);
  lua_createtable(L, 0, 18);
  lua_pushboolean(L, st.fps_installed != 0);   lua_setfield(L, -2, "fps_installed");
  lua_pushboolean(L, st.fps_env_locked != 0);  lua_setfield(L, -2, "fps_env_locked");
  lua_pushinteger(L, (lua_Integer)st.target_fps_mode); lua_setfield(L, -2, "target_fps");
  lua_pushinteger(L, (lua_Integer)st.monitor_hz);      lua_setfield(L, -2, "monitor_hz");
  lua_pushinteger(L, (lua_Integer)st.swap_interval);   lua_setfield(L, -2, "swap_interval");
  lua_pushinteger(L, (lua_Integer)st.applied_swap_interval); lua_setfield(L, -2, "applied_swap_interval");
  lua_pushboolean(L, st.swap_interval_failed != 0);    lua_setfield(L, -2, "swap_interval_failed");
  lua_pushboolean(L, st.is_netbook != 0);      lua_setfield(L, -2, "is_netbook");
  lua_pushboolean(L, st.is_minimized != 0);    lua_setfield(L, -2, "is_minimized");
  lua_pushnumber(L, (lua_Number)st.target_interval);   lua_setfield(L, -2, "target_interval");
  lua_pushnumber(L, (lua_Number)st.effective_fps);     lua_setfield(L, -2, "effective_fps");
  lua_pushnumber(L, (lua_Number)st.net_budget_ms);     lua_setfield(L, -2, "net_budget_ms");
  lua_pushnumber(L, (lua_Number)st.gc_budget_scale);   lua_setfield(L, -2, "gc_budget_scale");
  lua_pushboolean(L, st.tween_installed != 0); lua_setfield(L, -2, "tween_installed");
  lua_pushboolean(L, st.tween_env_locked != 0); lua_setfield(L, -2, "tween_env_locked");
  lua_pushboolean(L, st.tween_yielded != 0);   lua_setfield(L, -2, "tween_yielded");
  lua_pushstring(L, sj_tween_mode_name(st.tween_mode)); lua_setfield(L, -2, "tween_mode");
  lua_pushboolean(L, st.tween_active != 0);    lua_setfield(L, -2, "tween_active");
  return 1;
}
