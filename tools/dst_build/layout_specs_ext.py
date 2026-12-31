"""Extended declarative Klei C++ struct layout specs for `tools/dst_build/layouts.py`.

Covers additional fields on existing engine/component/simulation classes plus
secondary Klei C++ engine, network, filesystem, and Win64 client renderer classes.
Frozen third-party middleware (Bullet 2.8x, RakNet, libzip) and GCC/MSVC STL ABI
constants remain separated in `dst/opt/sj_dst_abi.h` and middleware headers.
"""

from __future__ import annotations

from typing import Dict, Tuple

from .layouts import (
    FieldSpec,
    fn_callee,
    lin_rva,
    lin_vslot,
    luna_callee,
    luna_m,
    pic_jtbl_case,
    win_cli,
    win_prof,
    win_vslot,
)

EXTRA_LAYOUT_CLASS_PREFIXES: Dict[str, Tuple[str, int]] = {
    "cComponent": ("SJ_COMP", 2),
    "cComponentPool": ("SJ_CPOOL", 2),
    "cAnimManager": ("SJ_ANIMMGR", 3),
    "cPhysicsWaker": ("SJ_PHYS_WAKER", 2),
    "cPhysicsWorld": ("SJ_PHYS_WORLD", 2),
    "cPhysicsMotionState": ("SJ_PHYS_MSTATE", 2),
    "cDynamicShadowComponent": ("SJ_DYNSHADOW", 2),
    "cLightWatcherComponent": ("SJ_LIGHTWATCH", 2),
    "cMapExplorerComponent": ("SJ_MAPEXPL", 3),
    "cShardClientComponent": ("SJ_SHARDCLI", 2),
    "cMap": ("SJ_MAP", 3),
    "cMapGrid": ("SJ_MAPGRID", 2),
    "cPathfinder": ("SJ_PF", 2),
    "cGame": ("SJ_GAME", 3),
    "cNode": ("SJ_CNODE", 2),
    "cSceneNode": ("SJ_SCENENODE", 3),
    "cScene": ("SJ_SCENE", 3),
    "cNetworkManager": ("SJ_NETMGR", 4),
    "NetSession": ("SJ_NETSESS", 3),
    "NetClient": ("SJ_NETCLI", 3),
    "cNetworkTileChunk": ("SJ_TILECHUNK", 3),
    "cTileGrid": ("SJ_TILEGRID", 2),
    "cFile": ("SJ_CFILE", 3),
    "cZipFileSystem": ("SJ_ZIPFS", 3),
    "cDiskFileSystem": ("SJ_DISKFS", 3),
    "cWin64Renderer": ("SJ_WCREND", 3),
}

# Additional Klei C++ fields appended to existing 19 classes in `CLASS_FIELD_SPECS`
EXTRA_EXISTING_CLASS_FIELDS: Dict[str, Dict[str, Tuple[FieldSpec, ...]]] = {
    "cSimulation": {
        "linux_x64": (
            FieldSpec("step_once", lin_rva("DST_OFF_SIM_FIXED_UPDATE"), max_bytes=0x900),
            FieldSpec("pending_step_once", lin_rva("DST_OFF_SIM_FIXED_UPDATE"), max_bytes=0x900),
            FieldSpec("sim_subtick", lin_rva("DST_OFF_SIM_UPDATE"), max_bytes=0x900),
            FieldSpec("push_event_ref", lin_rva("DST_OFF_SIM_PUSH_EVENT"), max_bytes=0x350),
            FieldSpec("err_handler_ref", lin_rva("DST_OFF_SIM_CALL_LUA"), max_bytes=0x450),
            FieldSpec("ambient_rgba", luna_m("Sim", "SetAmbientColour"), max_bytes=0x350),
            FieldSpec("static_sim_acc", lin_rva("DST_OFF_SIM_FIXED_UPDATE"), max_bytes=0x900),
            FieldSpec("shutting_down", lin_rva("DST_OFF_SIM_UPDATE"), max_bytes=0x900),
        ),
        "win64_msvc": (
            FieldSpec("server_paused", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("debug_paused", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("pending_step_once", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("step_once", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("err_handler_ref", win_prof("direct", "fn_sim_call_lua"), max_bytes=0x350),
            FieldSpec("ambient_rgba", luna_m("Sim", "SetAmbientColour"), max_bytes=0x350),
            FieldSpec("static_sim_acc", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("shutting_down", win_cli("sim_update"), roles=("windows_client",), max_bytes=0x680),
        ),
    },
    "cEntity": {
        "linux_x64": (
            FieldSpec("followers_begin", lin_rva("DST_OFF_ENT_DTOR"), max_bytes=0x680),
            FieldSpec("followers_end", lin_rva("DST_OFF_ENT_DTOR"), max_bytes=0x680),
            FieldSpec("spawn_step", fn_callee(lin_rva("DST_OFF_EM_CREATE_ENTITY"), 1), max_bytes=0x280),
            FieldSpec("reg_tag_ids", fn_callee(lin_rva("DST_OFF_EM_CREATE_ENTITY"), 0), max_bytes=0x900),
            FieldSpec(
                "reg_tag_vals",
                fn_callee(lin_rva("DST_OFF_EM_CREATE_ENTITY"), 0),
                max_bytes=0x900,
                special="derived_delta",
                base_field="reg_tag_ids",
                delta=0x10,
                disp_bias=-0x10,
            ),
            FieldSpec("prev_ser_tags", lin_rva("DST_OFF_ENT_SERIALIZE_TAGS_FN"), max_bytes=0x450),
            FieldSpec("post_flushed", lin_rva("DST_OFF_ENT_POSTFLUSH"), max_bytes=0x350),
            FieldSpec("clickable", luna_m("Entity", "SetClickable"), max_bytes=0x280),
            FieldSpec("spatial_node", lin_rva("DST_OFF_EM_GET_LIGHT_AT_PT"), max_bytes=0x280),
            FieldSpec("sleep_check_state", lin_rva("DST_OFF_SERVER_SLEEP_CB"), max_bytes=0x680),
        ),
        "win64_msvc": (
            FieldSpec("followers_begin", win_prof("direct", "fn_ent_retire"), max_bytes=0x680),
            FieldSpec("followers_end", win_prof("direct", "fn_ent_retire"), max_bytes=0x680),
            FieldSpec("spawn_step", fn_callee(win_prof("direct", "fn_em_create_ent"), 0), max_bytes=0x280),
            FieldSpec("prev_ser_tags", win_prof("rm3", "ent_serialize_tags"), max_bytes=0x450),
            FieldSpec("clickable", luna_m("Entity", "SetClickable"), max_bytes=0x280),
            FieldSpec(
                "spatial_node",
                fn_callee(win_prof("spatial", "em_upd_ent_pos"), 3),
                max_bytes=0x900,
                alt_anchor=win_prof("spatial", "ent_upd_cached_pos"),
            ),
        ),
    },
    "cTransformComponent": {
        "linux_x64": (
            FieldSpec("physics_comp", lin_vslot("DST_OFF_VTBL_COMP_TRANSFORM", 0xA8), max_bytes=0x450),
            FieldSpec("world_pos_x", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec(
                "world_pos_y",
                lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"),
                max_bytes=0x680,
                special="derived_delta",
                base_field="world_pos_x",
                delta=0x04,
                disp_bias=-0x04,
            ),
            FieldSpec("world_pos_z", lin_rva("DST_OFF_DB_TRANSFORM_UPDATE_FN"), max_bytes=0x680),
            FieldSpec("facing_model", luna_callee("Transform", "SetTwoFaced"), max_bytes=0x350),
            FieldSpec("interp_q0", lin_rva("DST_OFF_DB_TRANSFORM_CLRHIST_FN"), max_bytes=0x350),
            FieldSpec(
                "interp_q1",
                lin_rva("DST_OFF_DB_TRANSFORM_CLRHIST_FN"),
                special="derived_delta",
                base_field="interp_q0",
                delta=0x08,
                disp_bias=-0x08,
            ),
        ),
        "win64_msvc": (
            FieldSpec("pos_provider_subobj", win_prof("bullet", "tr_set_listener"), max_bytes=0x350, allow_reg_add=True),
            FieldSpec("physics_comp", win_prof("bullet", "tr_set_listener"), max_bytes=0x350),
            FieldSpec("world_pos_x", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("world_pos_y", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("world_pos_z", win_prof("direct", "fn_tr_update"), max_bytes=0x680),
            FieldSpec("facing_model", win_prof("direct", "fn_tr_set_facingmodel"), max_bytes=0x350),
            FieldSpec("interp_q0", win_prof("direct", "fn_tr_clr_hist"), max_bytes=0x350),
            FieldSpec(
                "interp_q1",
                win_prof("direct", "fn_tr_clr_hist"),
                special="derived_delta",
                base_field="interp_q0",
                delta=0x08,
                disp_bias=-0x08,
            ),
        ),
    },
    "cAnimStateComponent": {
        "linux_x64": (
            FieldSpec("ovr_mult_colour", luna_callee("AnimState", "OverrideMultColour"), max_bytes=0x350),
        ),
        "win64_msvc": (
            FieldSpec("ovr_mult_colour", win_prof("direct", "fn_anim_ovr_multcol"), max_bytes=0x350),
        ),
    },
    "cSoundEmitterComponent": {
        "linux_x64": (
            FieldSpec("killq_begin", lin_rva("DST_OFF_SOUND_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("killq_end", lin_rva("DST_OFF_SOUND_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("named_tree", lin_rva("DST_OFF_DB_SOUND_PLAYING_FN"), max_bytes=0x450),
        ),
    },
    "cMiniMapEntityComponent": {
        "linux_x64": (
            FieldSpec("always_outside_vrs", luna_m("MiniMapEntity", "GetAlwaysOutsideVRS")),
        ),
        "win64_msvc": (
            FieldSpec("always_outside_vrs", luna_m("MiniMapEntity", "GetAlwaysOutsideVRS")),
        ),
    },
    "cNetworkComponent": {
        "linux_x64": (
            FieldSpec("net_flags", lin_rva("DST_OFF_NETCOMP_CTOR"), max_bytes=0x450),
            FieldSpec("cli_hidden_mask", fn_callee(lin_rva("DST_OFF_SERVER_SLEEP_PRED_FN"), 1), max_bytes=0x350),
            FieldSpec("client_sysaddr", lin_rva("DST_OFF_NETCOMP_CTOR"), max_bytes=0x450),
            FieldSpec("classify_addr", lin_rva("DST_OFF_NETCOMP_CTOR"), max_bytes=0x450),
        ),
    },
    "cEntityManager": {
        "linux_x64": (
            FieldSpec("comp_pools_vec", lin_rva("DST_OFF_EM_FLUSH_PENDING"), max_bytes=0x680),
            FieldSpec("pause_update_lists_begin", lin_rva("DST_OFF_EM_UPDATE"), max_bytes=0x900),
            FieldSpec("pause_update_lists_end", lin_rva("DST_OFF_EM_UPDATE"), max_bytes=0x900),
            FieldSpec("rem_ents_begin", lin_rva("DST_OFF_EM_FLUSH_PENDING"), max_bytes=0x680),
            FieldSpec("rem_ents_end", lin_rva("DST_OFF_EM_FLUSH_PENDING"), max_bytes=0x680),
        ),
        "win64_msvc": (
            FieldSpec("pause_update_lists_begin", win_prof("core", "em_wallupdate"), max_bytes=0x450),
            FieldSpec("pause_update_lists_end", win_prof("core", "em_wallupdate"), max_bytes=0x450),
        ),
    },
}

# Secondary Klei C++ engine, component, network, filesystem & Win64 client renderer classes
EXTRA_CLASS_FIELD_SPECS: Dict[str, Dict[str, Tuple[FieldSpec, ...]]] = {
    "cComponent": {
        "linux_x64": (
            FieldSpec("awake", lin_rva("DST_OFF_COMP_ADD_AWAKE")),
            FieldSpec("awake_vec", lin_rva("DST_OFF_COMP_ADD_AWAKE")),
            FieldSpec("owner_ent", lin_rva("DST_OFF_PHYS_UPDATE_ACTIVE")),
        ),
        "win64_msvc": (
            FieldSpec("owner_ent", win_prof("bullet", "phys_update_active")),
        ),
    },
    "cComponentPool": {
        "linux_x64": (
            FieldSpec("all_begin", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("all_end", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("awake_begin", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("awake_end", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x350),
            FieldSpec("batch_fn", lin_rva("DST_OFF_EM_WALL_UPDATE"), max_bytes=0x450),
            FieldSpec("is_split", lin_rva("DST_OFF_POSTUPDATE"), max_bytes=0x350),
        ),
        "win64_msvc": (
            FieldSpec("all_begin", win_prof("core", "entmgr_postupdate"), max_bytes=0x350),
            FieldSpec("all_end", win_prof("core", "entmgr_postupdate"), max_bytes=0x350),
            FieldSpec("awake_begin", win_prof("core", "entmgr_postupdate"), max_bytes=0x350),
            FieldSpec("awake_end", win_prof("core", "entmgr_postupdate"), max_bytes=0x350),
            FieldSpec("batch_fn", win_prof("core", "em_update"), max_bytes=0x450),
            FieldSpec("is_split", win_prof("core", "entmgr_postupdate"), max_bytes=0x350),
        ),
    },
    "cAnimManager": {
        "linux_x64": (
            FieldSpec("banks_begin", lin_rva("DST_OFF_ANIM_FIND_ANIM"), max_bytes=0x350),
            FieldSpec("banks_end", lin_rva("DST_OFF_ANIM_FIND_ANIM"), max_bytes=0x350),
            FieldSpec("builds_begin", lin_rva("DST_OFF_ANIM_FIND_BUILD"), max_bytes=0x350),
            FieldSpec("builds_end", lin_rva("DST_OFF_ANIM_FIND_BUILD"), max_bytes=0x350),
            FieldSpec("build_ptr", lin_rva("DST_OFF_ANIM_FIND_BUILD"), max_bytes=0x350),
            FieldSpec("bank_anims_begin", lin_rva("DST_OFF_ANIM_FIND_ANIM"), max_bytes=0x130),
            FieldSpec("bank_anims_end", lin_rva("DST_OFF_ANIM_FIND_ANIM"), max_bytes=0x130),
            FieldSpec("anim_def_data", pic_jtbl_case(lin_rva("DST_OFF_ANIM_FIND_ANIM"), 2), max_bytes=0x10),
        ),
        "win64_msvc": (
            FieldSpec("banks_begin", win_prof("anim", "find_anim"), max_bytes=0x350),
            FieldSpec("banks_end", win_prof("anim", "find_anim"), max_bytes=0x350),
            FieldSpec("builds_begin", win_prof("anim", "find_build"), max_bytes=0x350),
            FieldSpec("builds_end", win_prof("anim", "find_build"), max_bytes=0x350),
            FieldSpec("build_ptr", win_prof("anim", "find_build"), max_bytes=0x350),
            FieldSpec("bank_anims_begin", win_prof("anim", "find_anim"), max_bytes=0x350),
            FieldSpec("bank_anims_end", win_prof("anim", "find_anim"), max_bytes=0x350),
            FieldSpec("anim_def_data", win_prof("anim", "find_anim"), max_bytes=0x350),
        ),
    },
    "cPhysicsWaker": {
        "linux_x64": (
            FieldSpec("enabled", fn_callee(fn_callee(lin_rva("DST_OFF_DB_PHYSICS_SETMVEL_FN"), 0), 3)),
        ),
        "win64_msvc": (
            FieldSpec("enabled", fn_callee(fn_callee(win_prof("direct", "fn_phys_set_mvel"), 0), -1)),
        ),
    },
    "cPhysicsWorld": {
        "linux_x64": (
            FieldSpec("bt_world", lin_rva("DST_OFF_PHYS_ADD_TO_WORLD")),
            FieldSpec("sim", lin_rva("DST_OFF_PHYS_WORLD_UPDATE")),
        ),
        "win64_msvc": (
            FieldSpec("bt_world", win_prof("bullet", "phys_add_to_world")),
        ),
    },
    "cPhysicsMotionState": {
        "linux_x64": (
            FieldSpec("transform", lin_vslot("DST_OFF_PHYS_MOTION_VTBL", 0x18)),
        ),
        "win64_msvc": (
            FieldSpec("transform", win_vslot("bullet", "phys_motion_vtbl", 0x10)),
            FieldSpec("world_origin", win_vslot("bullet", "phys_motion_vtbl", 0x08)),
        ),
    },
    "cDynamicShadowComponent": {
        "linux_x64": (
            FieldSpec("size_w", luna_callee("DynamicShadow", "SetSize")),
            FieldSpec("size_h", luna_callee("DynamicShadow", "SetSize")),
            FieldSpec("enabled", luna_callee("DynamicShadow", "Enable")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_DYNSHADOW", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_DYNSHADOW", 0xB0)),
        ),
        "win64_msvc": (
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_dynshadow", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_dynshadow", 0xB0)),
        ),
    },
    "cLightWatcherComponent": {
        "linux_x64": (
            FieldSpec("in_light", luna_m("LightWatcher", "IsInLight")),
            FieldSpec("light_val", luna_m("LightWatcher", "GetLightValue")),
            FieldSpec("prior_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_NET7148", 0xB0)),
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_NET7148", 0xB0)),
        ),
        "win64_msvc": (
            FieldSpec("in_light", luna_m("LightWatcher", "IsInLight")),
            FieldSpec("prior_rep_flags", win_vslot("rm3", "vtbl_comp_lightwatch", 0xB0)),
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_lightwatch", 0xB0)),
        ),
    },
    "cMapExplorerComponent": {
        "linux_x64": (
            FieldSpec("dirty_rep_flags", lin_vslot("DST_OFF_VTBL_COMP_NET6C28", 0xA0)),
        ),
        "win64_msvc": (
            FieldSpec("dirty_rep_flags", win_vslot("rm3", "vtbl_comp_mapexpl", 0x98)),
        ),
    },
    "cShardClientComponent": {
        "linux_x64": (
            FieldSpec("dirty", lin_vslot("DST_OFF_VTBL_COMP_SHARDCLIENT", 0xA0)),
            FieldSpec("ready", lin_vslot("DST_OFF_VTBL_COMP_SHARDCLIENT", 0xA0)),
        ),
        "win64_msvc": (
            FieldSpec("dirty", win_vslot("rm3", "vtbl_comp_shardcli", 0xA8)),
            FieldSpec("ready", win_vslot("rm3", "vtbl_comp_shardcli", 0xA8)),
        ),
    },
    "cMap": {
        "linux_x64": (
            FieldSpec("grid_ptr", luna_callee("Map", "GetTile")),
        ),
        "win64_msvc": (
            FieldSpec("grid_ptr", win_prof("direct", "fn_map_get_tile")),
        ),
    },
    "cMapGrid": {
        "linux_x64": (
            FieldSpec("width", luna_callee("Map", "GetTile")),
            FieldSpec("height", luna_callee("Map", "GetTile")),
        ),
        "win64_msvc": (
            FieldSpec("width", win_prof("direct", "fn_map_get_tile_xy")),
            FieldSpec("height", win_prof("direct", "fn_map_get_tile_xy")),
        ),
    },
    "cPathfinder": {
        "linux_x64": (
            FieldSpec("world_grid", lin_rva("DST_OFF_DB_PF_GETSTATUS_FN")),
        ),
        "win64_msvc": (
            FieldSpec("world_grid", win_prof("direct", "fn_pf_get_status")),
        ),
    },
    "cGame": {
        "linux_x64": (
            FieldSpec("sim_state", lin_rva("DST_OFF_EM_WALL_UPDATE"), max_bytes=0x450),
            FieldSpec("sim", lin_rva("DST_OFF_EM_FLUSH_PENDING"), max_bytes=0x900),
            FieldSpec("netbook_30hz", luna_callee("Sim", "IsNetbookMode", 0)),
        ),
        "win64_msvc": (
            FieldSpec("sim_state", win_prof("core", "em_wallupdate"), max_bytes=0x450),
        ),
    },
    "cNode": {
        "linux_x64": (
            FieldSpec("hidden", lin_rva("DST_OFF_CNODE_INIT")),
            FieldSpec("layer", lin_rva("DST_OFF_CNODE_CTOR")),
            FieldSpec("children_begin", lin_rva("DST_OFF_CNODE_ADD_CHILD")),
            FieldSpec("parent", lin_rva("DST_OFF_CNODE_ADD_CHILD")),
        ),
    },
    "cSceneNode": {
        "linux_x64": (
            FieldSpec("qt_node", lin_rva("DST_OFF_TRANSFORM_UPD_MAT"), max_bytes=0x450),
            FieldSpec("dirty", lin_rva("DST_OFF_TRANSFORM_UPD_MAT"), max_bytes=0x450),
        ),
    },
    "cScene": {
        "linux_x64": (
            FieldSpec("root_node", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x680),
            FieldSpec("root_qt_node", lin_rva("DST_OFF_ENT_SETPARENT_FN"), max_bytes=0x680),
        ),
    },
    "cNetworkManager": {
        "linux_x64": (
            FieldSpec("replica_mgr", luna_callee("NetworkProxy", "Disconnect", 0), max_bytes=0x450),
            FieldSpec("is_client", luna_m("NetworkProxy", "GetIsClient")),
            FieldSpec("is_server", luna_m("NetworkProxy", "GetIsServer")),
            FieldSpec("game", luna_callee("NetworkProxy", "CallRPC", 0), max_bytes=0x450),
            FieldSpec("session", luna_callee("NetworkProxy", "GetServerMaxPlayers", -1)),
            FieldSpec("loading_map", luna_callee("NetworkProxy", "SetIsWorldSaving", 0), max_bytes=0x450),
        ),
        "win64_msvc": (
            FieldSpec("is_client", luna_m("NetworkProxy", "GetIsClient"), roles=("windows_client",)),
            FieldSpec("is_server", luna_m("NetworkProxy", "GetIsServer"), roles=("windows_client",)),
            FieldSpec("session", luna_callee("NetworkProxy", "GetServerMaxPlayers", -1)),
        ),
    },
    "NetSession": {
        "linux_x64": (
            FieldSpec("max_players", luna_m("NetworkProxy", "GetServerMaxPlayers"), disp_bias=-0x38),
            FieldSpec("is_dedicated", luna_m("NetworkProxy", "GetServerIsDedicated"), disp_bias=-0x38),
            FieldSpec("is_client_hosted", luna_m("NetworkProxy", "GetServerIsClientHosted"), disp_bias=-0x38),
            FieldSpec("pvp_enabled", luna_m("NetworkProxy", "GetPVPEnabled"), disp_bias=-0x38),
        ),
        "win64_msvc": (
            FieldSpec("max_players", luna_m("NetworkProxy", "GetServerMaxPlayers")),
            FieldSpec("is_dedicated", luna_m("NetworkProxy", "GetServerIsDedicated")),
            FieldSpec("is_client_hosted", luna_m("NetworkProxy", "GetServerIsClientHosted")),
            FieldSpec("pvp_enabled", luna_m("NetworkProxy", "GetPVPEnabled")),
        ),
    },
    "NetClient": {
        "linux_x64": (
            FieldSpec("slot_mask", lin_rva("DST_OFF_SERVER_SLEEP_PRED_FN"), max_bytes=0x680),
            FieldSpec("user_flags", luna_m("Network", "GetUserFlags")),
            FieldSpec("player_age", luna_m("Network", "GetPlayerAge")),
            FieldSpec("is_admin", luna_m("Network", "IsServerAdmin")),
            FieldSpec("is_consec_match", luna_m("Network", "IsConsecutiveMatch")),
            FieldSpec("is_friends", luna_m("Network", "IsPlayingWithFriends")),
        ),
        "win64_msvc": (
            FieldSpec("user_flags", luna_m("Network", "GetUserFlags")),
            FieldSpec("player_age", luna_m("Network", "GetPlayerAge")),
            FieldSpec("is_admin", luna_m("Network", "IsServerAdmin")),
            FieldSpec("is_consec_match", luna_m("Network", "IsConsecutiveMatch")),
            FieldSpec("is_friends", luna_m("Network", "IsPlayingWithFriends")),
        ),
    },
    "cNetworkTileChunk": {
        "linux_x64": (
            FieldSpec(
                "last_bs",
                lin_rva("DST_OFF_TC_SERIALIZE_FN"),
                special="derived_delta",
                base_field="cx",
                delta=-0x14C,
                disp_bias=0x14C,
            ),
            FieldSpec("cx", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("cy", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("grid", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("cached_tiles", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
        ),
    },
    "cTileGrid": {
        "linux_x64": (
            FieldSpec("chunk_w", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("chunk_h", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("grid_w", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
            FieldSpec("tiles", lin_rva("DST_OFF_TC_SERIALIZE_FN"), max_bytes=0x450),
        ),
    },
    "cFile": {
        "linux_x64": (
            FieldSpec("status", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("rel_path", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450, allow_reg_add=True),
            FieldSpec("mode", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("size", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("data", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("cb0", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("cb1", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
            FieldSpec("owns_data", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
        ),
    },
    "cZipFileSystem": {
        "linux_x64": (
            FieldSpec("archive", lin_rva("DST_OFF_ZIP_FS_OPEN_FILE"), max_bytes=0x450),
        ),
    },
    "cDiskFileSystem": {
        "linux_x64": (
            FieldSpec("base_str", lin_rva("DST_OFF_DISK_FS_OPEN_FILE"), max_bytes=0x450, allow_reg_add=True),
        ),
    },
    "cWin64Renderer": {
        "win64_msvc": (
            # cRenderer & embedded cRenderState
            FieldSpec("renderer_cur_vbo0", win_cli("mesh_bind_vertices"), roles=("windows_client",)),
            FieldSpec("renderer_render_state", win_cli("mesh_bind_vertices"), roles=("windows_client",)),
            FieldSpec("renderer_cur_vbo1", win_cli("mesh_bind_vertices"), roles=("windows_client",)),
            FieldSpec("renderer_cur_ibo", win_cli("set_render_target"), roles=("windows_client",)),
            FieldSpec("renderer_cur_shader_id", win_cli("mesh_bind_vertices"), roles=("windows_client",)),
            FieldSpec("renderer_stencil_test", win_cli("anim_render_ui"), roles=("windows_client",)),
            FieldSpec(
                "renderer_stencil_write",
                win_cli("anim_render_ui"),
                roles=("windows_client",),
                special="derived_delta",
                base_field="renderer_stencil_test",
                delta=0x01,
                disp_bias=-0x01,
            ),
            FieldSpec("renderer_stencil_func", win_cli("anim_render_ui"), roles=("windows_client",)),
            FieldSpec("renderer_depth_write", win_cli("mesh_depth_write"), roles=("windows_client",)),
            FieldSpec("renderer_blend_mode", win_cli("mesh_depth_write"), roles=("windows_client",)),
            FieldSpec("renderer_scissor_w", win_cli("mesh_stencil_operations"), roles=("windows_client",)),
            FieldSpec("renderer_scissor_h", win_cli("mesh_stencil_operations"), roles=("windows_client",)),
            FieldSpec("renderer_cull_mode", win_cli("mesh_stencil_operations"), roles=("windows_client",)),
            FieldSpec("renderer_res_mgr_upload", win_cli("mesh_bind_vertices"), roles=("windows_client",)),
            FieldSpec("renderer_res_mgr_draw", win_cli("mesh_shutdown"), roles=("windows_client",)),
            FieldSpec("rstate_applied_prog", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            FieldSpec("rstate_desired_prog", win_cli("shader_apply_uniforms"), roles=("windows_client",)),
            # cRenderAnimData
            FieldSpec("ranim_world_mat", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_bloom_intensity", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_anim_def", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_play_mode", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_raw_time", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_while_paused", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_bloom_handle", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_drawable_key", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x350),
            FieldSpec("ranim_depth_write", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_hidden_layers", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600, allow_reg_add=True),
            FieldSpec("ranim_float_guard_rel", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600, allow_reg_add=True),
            FieldSpec("ranim_has_bloom_flag", win_cli("render_anim_fn"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("ranim_bloom_syms", win_cli("does_anim_bloom"), roles=("windows_client",), max_bytes=0x350),
            # cVFXEffect, cVFXEffectDef, cImageDrawable & cImageDef
            FieldSpec("vfx_world_mat", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vfx_def_ptr", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vfx_particle_count", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vfx_positions_ptr", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vfxdef_local_space", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vfxdef_bloom", win_cli("vfx_effect_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("imgdraw_def_ptr", win_cli("image_drawable_fn"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("imgdef_bloom", win_cli("image_drawable_fn"), roles=("windows_client",), max_bytes=0x900),
            # cAnimDef, cAnimFrame, cAnimElement, cChildAnimAttachment, cAnimBuild, cAnimAsset & cVertexBuffer
            FieldSpec("adef_frames_begin", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("adef_fps", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("adef_num_frames", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aframe_elems_ptr", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aframe_elem_count", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aelem_layer_hash", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aelem_symbol_hash", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aelem_frame_num", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("aelem_affine_fp16", win_cli("mesh_matrix"), roles=("windows_client",), max_bytes=0x280),
            FieldSpec("canim_anim_def", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_build", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_play_mode", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_raw_time", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_colour_xf", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600, allow_reg_add=True),
            FieldSpec("canim_hidden_layers", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600, allow_reg_add=True),
            FieldSpec("canim_sub_begin", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec(
                "canim_sub_end",
                win_cli("draw_anim_frame"),
                roles=("windows_client",),
                max_bytes=0x1600,
                special="derived_delta",
                base_field="canim_sub_begin",
                delta=0x08,
                disp_bias=-0x08,
            ),
            FieldSpec("canim_ovr_map", win_cli("mesh_sibling_params"), roles=("windows_client",), max_bytes=0x350, disp_bias=-0x10, allow_reg_add=True),
            FieldSpec("canim_custom_ptr", win_cli("mesh_sibling_params"), roles=("windows_client",), max_bytes=0x350, disp_bias=-0x10, allow_reg_add=True),
            FieldSpec("canim_order0", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_order1", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_order2", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_order3", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_local_xy", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_spec_flag", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_frame_range", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("canim_nonplain_flag", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("build_tex_begin", win_cli("mesh_textures"), roles=("windows_client",), max_bytes=0x280),
            FieldSpec("build_tex_end", win_cli("mesh_textures"), roles=("windows_client",), max_bytes=0x280),
            FieldSpec("build_vbo_id", win_cli("mesh_upload"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("build_sec_vbo_id", win_cli("draw_anim_frame"), roles=("windows_client",), max_bytes=0x1600),
            FieldSpec("build_tex_ready", win_cli("mesh_textures"), roles=("windows_client",), max_bytes=0x280),
            FieldSpec("asset_build_ptr", win_cli("mesh_unload"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("vbuf_vert_count", win_cli("mesh_upload"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("vbuf_vert_stride", win_cli("mesh_upload"), roles=("windows_client",), max_bytes=0x680),
            FieldSpec("vbuf_vert_format", win_cli("mesh_upload"), roles=("windows_client",), max_bytes=0x680),
            # cShaderStage, cUniformStack, cUniformDef, cUniformBinding & cUniformBucketNode
            FieldSpec("stage_idx_begin", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("stage_idx_end", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("ustack_entries", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900, allow_reg_add=True),
            FieldSpec("ustack_depth", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("udef_type", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("udef_elems_begin", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("udef_elems_end", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("udef_binds_begin", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("udef_binds_end", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("ubind_hash", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("ubind_ver", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("ubind_gl_loc", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("unode_hash", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("unode_slot_idx", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
            FieldSpec("unode_next", win_cli("shader_apply_list"), roles=("windows_client",), max_bytes=0x900),
        ),
    },
}
