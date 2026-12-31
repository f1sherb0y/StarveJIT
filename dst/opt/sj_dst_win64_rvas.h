/*
** StarveJIT Dual-Profile Win64 DST Engine RVA Tables (Build 765779, PE64/MSVC)
**
** Unifies all Phases 1-4 C++ engine optimization RVAs for BOTH:
**   - dontstarve_dedicated_server_nullrenderer_x64.exe
**       TimeDateStamp 0x6b0f53a4, SizeOfImage 0x006d4000, EntryPoint 0x0043a0ac
**   - dontstarve_steam_x64.exe (client & single-process client-as-host / DSA)
**       TimeDateStamp 0x6b0f537a, SizeOfImage 0x00773000, EntryPoint 0x004acb7c
**
** All 230 per-method Luna<T>::RegType* RVAs are replaced by the 33
** NULL-terminated RegType[] table bases (18 proxy + 15 net_* classes)
** resolved at init time via sj_win64_find_luna_reg_rva().
**
** Verified 100% against both build 765779 EXEs by tools/verify_win64_rvas.py.
**
** Client-vs-Server behavioral differences the unified engine MUST respect:
**   1. NetworkProxy:IsDedicated & GetIsHosting:
**      Server folds both to constant 1 (0x024db0). On client, IsDedicated
**      (0x212050) returns 0 and GetIsHosting (0x212070) reads
**      (*(void **)(g_netmgr + 0x1a58) != NULL). Never bind const_true on client.
**   2. Unified Client Opt 2 / Server Opt 23 hook on rm3.set_vismask:
**      Both target the same function (cli 0x240b70 / srv 0x1f0bc0). Use one
**      hook: pure-client -> short-circuit; host -> ctzll + empty-slot elision.
**   3. RM3 Opt 14 & Opt 31: gate on !sj_is_pure_client() on client.
**   4. Client KLEI_ASSERT-expanded prologues (6 hooked/verified functions):
**      bullet.phys_set_cmask_cpp / direct.fn_phys_set_cmask (cli 0x0a5660),
**      bullet.phys_set_cgroup_cpp / direct.fn_phys_set_cgroup (cli 0x0a5790),
**      spatial.tagset_add_tag (cli 0x3d3760), and direct.fn_pf_add_wall
**      (cli 0x0bafb0) save extra callee-saved regs on client; use
**      profile-matched prologue signatures when detouring.
*/

#ifndef SJ_DST_WIN64_RVAS_H
#define SJ_DST_WIN64_RVAS_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../builds/active_meta.inc"

#define SJ_DST_WIN64_SRV_TS_ACTIVE      SJ_DST_WIN64_SRV_TS
#define SJ_DST_WIN64_CLI_TS_ACTIVE      SJ_DST_WIN64_CLI_TS
#define SJ_DST_WIN64_LUNA_PROXY_COUNT   18u
#define SJ_DST_WIN64_LUNA_NV_COUNT      15u
#define SJ_DST_WIN64_LUNA_NCLASSES      33u

/* Indices into SjWin64EngineRvas::luna[] */
enum SjWin64LunaClassIdx {
  SJ_WIN64_LUNA_ENTITY       =  0,
  SJ_WIN64_LUNA_TRANSFORM    =  1,
  SJ_WIN64_LUNA_PHYSICS      =  2,
  SJ_WIN64_LUNA_ANIMSTATE    =  3,
  SJ_WIN64_LUNA_NETWORK      =  4,
  SJ_WIN64_LUNA_MAP          =  5,
  SJ_WIN64_LUNA_SIM          =  6,
  SJ_WIN64_LUNA_SOUND        =  7,
  SJ_WIN64_LUNA_LIGHT        =  8,
  SJ_WIN64_LUNA_LIGHTW       =  9,
  SJ_WIN64_LUNA_DYNSHAD      = 10,
  SJ_WIN64_LUNA_MINIMAP      = 11,
  SJ_WIN64_LUNA_FOLLOWER     = 12,
  SJ_WIN64_LUNA_NETPROXY     = 13,
  SJ_WIN64_LUNA_PATHFINDER   = 14,
  SJ_WIN64_LUNA_GCREEP       = 15,
  SJ_WIN64_LUNA_GCREEPENT    = 16,
  SJ_WIN64_LUNA_ROADMGR      = 17,
  SJ_WIN64_LUNA_NV_FLOAT     = 18,
  SJ_WIN64_LUNA_NV_BYTE      = 19,
  SJ_WIN64_LUNA_NV_SHORTINT  = 20,
  SJ_WIN64_LUNA_NV_USHORTINT = 21,
  SJ_WIN64_LUNA_NV_INT       = 22,
  SJ_WIN64_LUNA_NV_UINT      = 23,
  SJ_WIN64_LUNA_NV_BOOL      = 24,
  SJ_WIN64_LUNA_NV_HASH      = 25,
  SJ_WIN64_LUNA_NV_STRING    = 26,
  SJ_WIN64_LUNA_NV_ENTITY    = 27,
  SJ_WIN64_LUNA_NV_BYTEARR   = 28,
  SJ_WIN64_LUNA_NV_TINYBYTE  = 29,
  SJ_WIN64_LUNA_NV_SMALLBYTE = 30,
  SJ_WIN64_LUNA_NV_SMBYTEARR = 31,
  SJ_WIN64_LUNA_NV_USHORTARR = 32,
};

typedef struct SjWin64LunaClassRva {
  const char *class_name;
  uintptr_t   thunk_rva;     /* Luna<T>::thunk (16B universal prologue) */
  uintptr_t   tag_rva;       /* Luna<T>::className tag slot in .data */
  uintptr_t   reg_table_rva; /* NULL-terminated 24B Luna<T>::RegType[] base */
  uintptr_t   vtbl_rva;      /* Concrete NetVar vtable RVA (0 if N/A) */
} SjWin64LunaClassRva;

/* Phase 1 — Opt 11: Mmap ZIP & Reusable LLP64 Zlib 1.2.3 */
typedef struct SjWin64Rvas_Zip {
  uintptr_t kleiloadlua;
  uintptr_t zlib_inflate_reset;
  uintptr_t zlib_inflate_init2;
  uintptr_t zlib_inflate;
  uintptr_t zlib_inflate_end;
} SjWin64Rvas_Zip;

/* Phase 1 — Opt 12: cAnimManager::FindBuild & FindAnim Caches */
typedef struct SjWin64Rvas_Anim {
  uintptr_t find_anim;
  uintptr_t find_build;
  uintptr_t get_facing;
} SjWin64Rvas_Anim;

/* Phase 1 — Opts 2/3/4/5/6/15/28/30/32: Core Loop, StringHash & EntityManager */
typedef struct SjWin64Rvas_Core {
  uintptr_t sim_update_gc;
  uintptr_t mat4_mul;
  uintptr_t mat4_transpose;
  uintptr_t string_hash;
  uintptr_t entmgr_postupdate;
  uintptr_t comp_postupdate_noop;
  uintptr_t vtbl_soundemitter;
  uintptr_t fn_soundemitter_pu;
  uintptr_t vtbl_follower;
  uintptr_t fn_follower_pu;
  uintptr_t entmgr_get_by_guid;
  uintptr_t em_update;
  uintptr_t em_wallupdate;
  uintptr_t em_flush_pending;
} SjWin64Rvas_Core;

/* Phase 2 — Opts 7/8/26/29: SpatialHash, cTagSet & FindEntities v5.5 */
typedef struct SjWin64Rvas_Spatial {
  uintptr_t query_cached;
  uintptr_t query_raw;
  uintptr_t cell_circle;
  uintptr_t vis_cached;
  uintptr_t vis_raw;
  uintptr_t sim_find_entities;
  uintptr_t em_find_entities;
  uintptr_t tagset_ctor;
  uintptr_t tagset_dtor;
  uintptr_t tagset_has_tag;
  uintptr_t tagset_add_tag;
  uintptr_t tagset_rem_tag;
  uintptr_t parse_tag_table;
  uintptr_t vec_reserve;
  uintptr_t vec_insert_n;
  uintptr_t klei_free;
  uintptr_t ent_upd_cached_pos;
  uintptr_t em_upd_ent_pos;
  uintptr_t sh_upd_ent_pos;
  uintptr_t query_cached_vis_call;
  uintptr_t query_raw_vis_call;
} SjWin64Rvas_Spatial;

/* Phase 2 — Opts 1A-1E & 17-22/25: Bullet Physics & Transform Sync */
typedef struct SjWin64Rvas_Bullet {
  uintptr_t cache_vtable;
  uintptr_t cache_dtor;
  uintptr_t cache_add;
  uintptr_t cache_remove;
  uintptr_t cache_rm_contain;
  uintptr_t cache_clean_pair;
  uintptr_t cache_clean_proxy;
  uintptr_t cache_find_pair;
  uintptr_t g_overlapping;
  uintptr_t dbvt_ctor_defer;
  uintptr_t dbvt_reset_defer;
  uintptr_t phys_deser_typo;
  uintptr_t ddw_vtable;
  uintptr_t step_sim;
  uintptr_t aligned_alloc_ptr;
  uintptr_t aligned_free_ptr;
  uintptr_t aligned_alloc_def;
  uintptr_t aligned_free_def;
  uintptr_t apply_damping;
  uintptr_t predict_integrated;
  uintptr_t create_pred_cont;
  uintptr_t uf_sort_islands;
  uintptr_t integ_transforms;
  uintptr_t proceed_to_tr;
  uintptr_t update_inertia;
  uintptr_t update_act_state;
  uintptr_t disable_deact_b;
  uintptr_t deact_time_f32;
  uintptr_t phys_setshape_dup;
  uintptr_t comp_shape_vtbl;
  uintptr_t comp_get_aabb;
  uintptr_t comp_calc_iner;
  uintptr_t comp_get_margin;
  uintptr_t pred_uncon;
  uintptr_t dbvt_clean_site;
  uintptr_t dbvt_clean_end;
  uintptr_t phys_set_cmask_cpp;
  uintptr_t phys_set_collides_cpp;
  uintptr_t phys_set_cgroup_cpp;
  uintptr_t phys_add_to_world;
  uintptr_t phys_rem_from_world;
  uintptr_t phys_update_active;
  uintptr_t dbvt_bp_vtbl;
  uintptr_t sync_motion_states;
  uintptr_t sync_single_motion;
  uintptr_t phys_motion_vtbl;
  uintptr_t phys_threaded_flag;
  uintptr_t tr_setpos_inner;
  uintptr_t tr_set_listener;
  uintptr_t build_and_proc_islands;
  uintptr_t disp_get_new_manifold;
} SjWin64Rvas_Bullet;

/* Phase 3 — Opt 16: Fast Scalar & net_string Lua set/set_local */
typedef struct SjWin64Rvas_Nv {
  uintptr_t set_local_thunk;
  uintptr_t set_thunk;
  uintptr_t mark_dirty;
  uintptr_t nm_get_ent_by_netid;
} SjWin64Rvas_Nv;

/* Phase 3 — Opt 13: Fast C++ Proxy Hot Paths */
typedef struct SjWin64Rvas_Proxies {
  uintptr_t ent_has_any_tag;
  uintptr_t ent_has_all_tags;
  uintptr_t phys_set_cmask_proxy;
  uintptr_t ent_set_parent_proxy;
  uintptr_t ent_set_parent_cpp;
  uintptr_t pf_is_clear_proxy;
  uintptr_t pf_world_to_tile;
  uintptr_t pf_is_clear_cpp;
  uintptr_t sim_find_ents_reg;
  uintptr_t em_find_ents_reg;
  uintptr_t map_get_tcoords_proxy;
  uintptr_t map_get_txy_proxy;
  uintptr_t lua_toarrayornil;
  uintptr_t lual_checkinteger;
} SjWin64Rvas_Proxies;

/* Phase 3 — Opts 10/24/32: Direct-Bridge C++ Leaf Callees & Constants */
typedef struct SjWin64Rvas_Direct {
  uintptr_t fn_hs_intern;
  uintptr_t fn_hs_ctor;
  uintptr_t fn_color4_ctor;
  uintptr_t fn_ent_set_vis;
  uintptr_t fn_ent_set_aabb;
  uintptr_t fn_ent_set_prefab;
  uintptr_t fn_ent_add_tag;
  uintptr_t fn_ent_remove_tag;
  uintptr_t fn_ent_set_pristine;
  uintptr_t fn_ent_retire;
  uintptr_t fn_ent_can_pred_mvmt;
  uintptr_t fn_ent_on_spawned;
  uintptr_t fn_tr_set_pos;
  uintptr_t fn_tr_set_rot;
  uintptr_t fn_tr_set_scale;
  uintptr_t fn_tr_get_facingrot;
  uintptr_t fn_tr_set_facingmodel;
  uintptr_t fn_tr_clr_hist;
  uintptr_t fn_tr_update;
  uintptr_t fn_tr_set_on_plat;
  uintptr_t fn_phys_set_pos;
  uintptr_t fn_phys_set_vel;
  uintptr_t fn_phys_set_mvel;
  uintptr_t fn_phys_set_mvelovr;
  uintptr_t fn_phys_clr_mvelovr;
  uintptr_t fn_phys_stop;
  uintptr_t fn_phys_set_damp;
  uintptr_t fn_phys_set_cmask;
  uintptr_t fn_phys_set_cgroup;
  uintptr_t fn_phys_set_mass;
  uintptr_t fn_phys_set_tmass0;
  uintptr_t fn_phys_set_collides;
  uintptr_t fn_phys_set_active;
  uintptr_t fn_phys_set_dontrem;
  uintptr_t fn_phys_set_frict;
  uintptr_t fn_phys_set_restit;
  uintptr_t fn_phys_clr_hist;
  uintptr_t fn_phys_set_shape;
  uintptr_t fn_phys_get_vel;
  uintptr_t fn_phys_get_mspeed;
  uintptr_t fn_anim_play;
  uintptr_t fn_anim_push;
  uintptr_t fn_anim_set_build;
  uintptr_t fn_anim_buildhassym;
  uintptr_t fn_anim_set_bank;
  uintptr_t fn_anim_set_bankplay;
  uintptr_t fn_anim_set_layer;
  uintptr_t fn_anim_set_scale;
  uintptr_t fn_anim_set_dtest;
  uintptr_t fn_anim_set_dwrite;
  uintptr_t fn_anim_set_dbias;
  uintptr_t fn_anim_done;
  uintptr_t fn_anim_hide;
  uintptr_t fn_anim_show;
  uintptr_t fn_anim_hide_sym;
  uintptr_t fn_anim_show_sym;
  uintptr_t fn_anim_set_paused;
  uintptr_t fn_anim_set_pct;
  uintptr_t fn_anim_set_hue;
  uintptr_t fn_anim_set_sat;
  uintptr_t fn_anim_set_bri;
  uintptr_t fn_anim_set_time;
  uintptr_t fn_anim_set_frame;
  uintptr_t fn_anim_set_dtmult;
  uintptr_t fn_anim_set_raytest;
  uintptr_t fn_anim_clr_allsym;
  uintptr_t fn_anim_clr_sym;
  uintptr_t fn_anim_set_finoff;
  uintptr_t fn_anim_set_sortord;
  uintptr_t fn_anim_set_orient;
  uintptr_t fn_anim_set_bloom;
  uintptr_t fn_anim_set_haunted;
  uintptr_t fn_anim_set_lightovr;
  uintptr_t fn_anim_set_floatp;
  uintptr_t fn_anim_use_ptfilt;
  uintptr_t fn_anim_make_fdirty;
  uintptr_t fn_anim_get_len;
  uintptr_t fn_anim_get_time;
  uintptr_t fn_anim_get_nframes;
  uintptr_t fn_anim_get_frame;
  uintptr_t fn_anim_ovr_shade;
  uintptr_t fn_anim_set_erosion;
  uintptr_t fn_anim_set_hat_off;
  uintptr_t fn_anim_set_csbo;
  uintptr_t fn_anim_set_addcol;
  uintptr_t fn_anim_set_multcol;
  uintptr_t fn_anim_ovr_multcol;
  uintptr_t fn_net_get_client;
  uintptr_t fn_netmgr_listing;
  uintptr_t fn_map_get_tile_xy;
  uintptr_t fn_map_get_tile;
  uintptr_t fn_map_is_vground;
  uintptr_t fn_map_is_notvalid;
  uintptr_t fn_map_get_nodeid_pt;
  uintptr_t fn_map_get_tilenode;
  uintptr_t fn_map_get_tcenter3;
  uintptr_t fn_map_tile_visited;
  uintptr_t fn_map_get_tcoords;
  uintptr_t fn_map_get_txy;
  uintptr_t fn_light_enable;
  uintptr_t fn_light_set_rad;
  uintptr_t fn_light_set_falloff;
  uintptr_t fn_light_set_intens;
  uintptr_t fn_light_set_colour;
  uintptr_t fn_light_en_climod;
  uintptr_t fn_lw_time_in_light;
  uintptr_t fn_lw_time_in_dark;
  uintptr_t fn_lw_set_lthresh;
  uintptr_t fn_lw_set_mthresh;
  uintptr_t fn_lw_set_dthresh;
  uintptr_t fn_gc_on_creep;
  uintptr_t fn_rm_is_on_road;
  uintptr_t fn_pf_has_wall;
  uintptr_t fn_pf_get_status;
  uintptr_t fn_pf_kill_search;
  uintptr_t fn_pf_pos_to_cell;
  uintptr_t fn_pf_has_hoppable;
  uintptr_t fn_pf_add_wall;
  uintptr_t fn_pf_rem_wall;
  uintptr_t fn_ds_set_size;
  uintptr_t fn_ds_enable;
  uintptr_t fn_mm_set_icon;
  uintptr_t fn_mm_set_prio;
  uintptr_t fn_mm_set_enabled;
  uintptr_t fn_snd_kill;
  uintptr_t fn_snd_killall;
  uintptr_t fn_snd_play1;
  uintptr_t fn_snd_play2;
  uintptr_t fn_snd_set_vol;
  uintptr_t fn_snd_playing;
  uintptr_t fn_snd_set_mute;
  uintptr_t fn_snd_setparam;
  uintptr_t fn_fol_set_offset;
  uintptr_t fn_fol_stop;
  uintptr_t fn_fol_is_following;
  uintptr_t fn_em_create_ent;
  uintptr_t fn_klei_alloc;
  uintptr_t fn_ent_proxy_ctor;
  uintptr_t ent_proxy_ctr;
  uintptr_t fn_nm_reference;
  uintptr_t fn_sim_call_lua;
  uintptr_t const_deg2rad;
  uintptr_t const_ticktime;
  uintptr_t const_anim_noframe;
  uintptr_t g_empty_debug_str;
  uintptr_t iat_clock;
} SjWin64Rvas_Direct;

/* Phase 4 — Opts 14/23/31 (+ Unified Client Opt 2): Replication & RM3 */
typedef struct SjWin64Rvas_Rm3 {
  uintptr_t send_ser_if_chg;
  uintptr_t netcomp_serialize;
  uintptr_t netcomp_postser;
  uintptr_t ent_serialize_fn;
  uintptr_t ent_postser_fn;
  uintptr_t ent_serialize_tags;
  uintptr_t bs_write_bits;
  uintptr_t bs_reset;
  uintptr_t bs_add_bits_realloc;
  uintptr_t bs_write_bs;
  uintptr_t bs_netorder_guard;
  uintptr_t bs_netorder_flag;
  uintptr_t ssic_bsw_1;
  uintptr_t ssic_bsw_2;
  uintptr_t ssic_bsw_3;
  uintptr_t ssic_bsw_4;
  uintptr_t vtbl_netcomp_rm3;
  uintptr_t comp_getnet_this;
  uintptr_t comp_getnet_null;
  uintptr_t comp_uses32_false;
  uintptr_t comp_uses32_true;
  uintptr_t vtbl_comp_dynshadow;
  uintptr_t vtbl_comp_dynshadow2;
  uintptr_t vtbl_comp_follower;
  uintptr_t vtbl_comp_light;
  uintptr_t vtbl_comp_minimap;
  uintptr_t vtbl_comp_transform;
  uintptr_t vtbl_comp_soundemit;
  uintptr_t vtbl_comp_animstate;
  uintptr_t vtbl_comp_physics;
  uintptr_t vtbl_comp_shardcli;
  uintptr_t vtbl_comp_lightwatch;
  uintptr_t vtbl_comp_mapexpl;
  uintptr_t set_vismask;
  uintptr_t remove_all_maps;
  uintptr_t vis_remove;
  uintptr_t vis_insert;
  uintptr_t update_preser;
  uintptr_t dereference;
  uintptr_t dereference_list;
  uintptr_t nc_getnetid;
  uintptr_t nc_queryser;
} SjWin64Rvas_Rm3;

/* Klei Native Lua 5.1 Stdlib & VFS Entrypoints (used by sj_dst_inject_win64.c) */
typedef struct SjWin64Rvas_Stdlib {
  uintptr_t luaopen_io;
  uintptr_t luaopen_os;
  uintptr_t luaopen_package;
  uintptr_t db_errorfb;
  uintptr_t lua_geterror;
  uintptr_t lual_loadfile;
} SjWin64Rvas_Stdlib;

typedef struct SjWin64EngineRvas {
  uint32_t            timestamp;
  uint32_t            size_of_image;
  uintptr_t           entry_point;
  int                 is_client;
  uintptr_t           island_anchor;
  uintptr_t           g_netmgr;
  uintptr_t           np_is_dedicated;   /* srv: const 1; cli: const 0 */
  uintptr_t           np_get_is_hosting; /* srv: const 1; cli: [nm+0x1a58]!=0 */
  uintptr_t           np_is_hosting_off; /* 0 on srv, 0x1a58 on cli */
  SjWin64Rvas_Zip        zip;
  SjWin64Rvas_Anim       anim;
  SjWin64Rvas_Core       core;
  SjWin64Rvas_Spatial    spatial;
  SjWin64Rvas_Bullet     bullet;
  SjWin64Rvas_Nv         nv;
  SjWin64Rvas_Proxies    proxies;
  SjWin64Rvas_Direct     direct;
  SjWin64Rvas_Rm3        rm3;
  SjWin64Rvas_Stdlib     stdlib;
  SjWin64LunaClassRva luna[SJ_DST_WIN64_LUNA_NCLASSES];
} SjWin64EngineRvas;

#include "../builds/active_win64_rvas.inc"

/* Resolve a Luna<T>::RegType entry RVA by method name from a table base.
   Each MSVC Luna<T>::RegType entry is 24 bytes: { const char *name, mfunc, sfunc },
   terminated by a NULL name pointer. Returns 0 if not found. */
static inline uintptr_t sj_win64_find_luna_reg_rva(uintptr_t exe_base,
                                                   uintptr_t reg_table_rva,
                                                   const char *method_name)
{
  size_t i;
  if (!exe_base || !reg_table_rva || !method_name)
    return 0;
  for (i = 0; i < 512u; i++) {
    uintptr_t entry_rva = reg_table_rva + i * 24u;
    const char *const *name_slot = (const char *const *)(exe_base + entry_rva);
    const char *nm = *name_slot;
    if (!nm)
      break;
    if (strcmp(nm, method_name) == 0)
      return entry_rva;
  }
  return 0;
}

static inline const SjWin64EngineRvas *sj_dst_win64_rvas_for_pe(
    uint32_t timestamp, uint32_t size_of_image, uintptr_t entry_point,
    int is_client)
{
  if (!is_client &&
      timestamp == g_sj_win64_rvas_srv_active.timestamp &&
      size_of_image == g_sj_win64_rvas_srv_active.size_of_image &&
      entry_point == g_sj_win64_rvas_srv_active.entry_point)
    return &g_sj_win64_rvas_srv_active;
  if (is_client &&
      timestamp == g_sj_win64_rvas_cli_active.timestamp &&
      size_of_image == g_sj_win64_rvas_cli_active.size_of_image &&
      entry_point == g_sj_win64_rvas_cli_active.entry_point)
    return &g_sj_win64_rvas_cli_active;
  return NULL;
}

static inline const SjWin64EngineRvas *sj_dst_win64_rvas_for_timestamp(
    uint32_t timestamp, int is_client)
{
  if (!is_client && timestamp == g_sj_win64_rvas_srv_active.timestamp)
    return &g_sj_win64_rvas_srv_active;
  if (is_client && timestamp == g_sj_win64_rvas_cli_active.timestamp)
    return &g_sj_win64_rvas_cli_active;
  return NULL;
}

#endif /* SJ_DST_WIN64_RVAS_H */
