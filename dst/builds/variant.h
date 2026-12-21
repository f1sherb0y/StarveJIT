/* Included by the build only for an additional supported DST version.
** Keep offsets, layouts and engine calls constant inside each version.
** The VM, plugin host, bindings and platform entry point remain shared. */
#ifndef SJ_DST_VARIANT_H
#define SJ_DST_VARIANT_H

#define SJ_VARIANT_STR_IMPL(s) #s
#define SJ_VARIANT_STR(s) SJ_VARIANT_STR_IMPL(s)
#define SJ_DST_VARIANT_FILE(file) SJ_VARIANT_STR(builds/SJ_DST_VARIANT/file)
#define SJ_VARIANT_JOIN(name, id) name ## _ ## id
#define SJ_VARIANT_EXPAND(name, id) SJ_VARIANT_JOIN(name, id)
#define SJ_VARIANT(name) SJ_VARIANT_EXPAND(name, SJ_DST_VARIANT)

#ifdef _WIN32
#define sj_dst_opt_win64_install SJ_VARIANT(sj_dst_opt_win64_install)
#define sj_dst_opt_win64_install_pe SJ_VARIANT(sj_dst_opt_win64_install_pe)
#define sj_dst_opt_win64_on_lua_close SJ_VARIANT(sj_dst_opt_win64_on_lua_close)
#define sj_dst_opt_win64_yield_draw_anim_frame SJ_VARIANT(sj_dst_opt_win64_yield_draw_anim_frame)
#define sj_dst_opt_win64_set_target_fps SJ_VARIANT(sj_dst_opt_win64_set_target_fps)
#define sj_dst_opt_win64_set_anim_tween SJ_VARIANT(sj_dst_opt_win64_set_anim_tween)
#define sj_dst_opt_win64_get_fps_status SJ_VARIANT(sj_dst_opt_win64_get_fps_status)
#define sj_dst_opt_win64_get_gc_budget_scale SJ_VARIANT(sj_dst_opt_win64_get_gc_budget_scale)
#define sj_dst_opt_win64_engine_init SJ_VARIANT(sj_dst_opt_win64_engine_init)
#define sj_dst_opt_win64_engine_init_pe SJ_VARIANT(sj_dst_opt_win64_engine_init_pe)
#define sj_dst_opt_win64_server_init SJ_VARIANT(sj_dst_opt_win64_server_init)
#define sj_dst_opt_win64_server_on_lua_close SJ_VARIANT(sj_dst_opt_win64_server_on_lua_close)
#define sj_dst_opt_win64_server_on_rm3_dtor SJ_VARIANT(sj_dst_opt_win64_server_on_rm3_dtor)
#define sj_dst_opt_win64_server_register_direct SJ_VARIANT(sj_dst_opt_win64_server_register_direct)
#define sj_dst_opt_win64_server_rm3_deref_hooks_active SJ_VARIANT(sj_dst_opt_win64_server_rm3_deref_hooks_active)
#define sj_dst_opt_win64_server_set_chunk_load_cb SJ_VARIANT(sj_dst_opt_win64_server_set_chunk_load_cb)
#define sj_dst_opt_win64_server_set_sim_gc_cb SJ_VARIANT(sj_dst_opt_win64_server_set_sim_gc_cb)
#else
#define sj_dst_opt_linux_init SJ_VARIANT(sj_dst_opt_linux_init)
#define sj_dst_opt_linux_register_direct SJ_VARIANT(sj_dst_opt_linux_register_direct)
#define sj_dst_opt_linux_summary SJ_VARIANT(sj_dst_opt_linux_summary)
#define sj_dst_opt_on_lua_close SJ_VARIANT(sj_dst_opt_on_lua_close)
#define sj_comp_remove_from_awake_hook SJ_VARIANT(sj_comp_remove_from_awake_hook)
#define sj_rm3_clear_preser_r34 SJ_VARIANT(sj_rm3_clear_preser_r34)
#endif

#endif
